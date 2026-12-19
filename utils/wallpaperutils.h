/*
 * Copyright (C) 2026 CharOfString <root@charofstring.cc>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef UTILS_WALLPAPERUTILS_H_
#define UTILS_WALLPAPERUTILS_H_

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGSettings>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLatin1Char>
#include <QLatin1String>
#include <QMimeDatabase>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <algorithm>

namespace WallpaperUtils {

inline QString wallpaperLibraryDir() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/deepin/dde-daemon/appearance/custom-wallpapers");
}

inline QString localPathOf(const QString &pathOrUrl) {
    const QUrl url(pathOrUrl);
    return url.isLocalFile() ? url.toLocalFile() : pathOrUrl;
}

// 按文件内容(MIME sniffing)判断是否为视频文件，
// 扩展名伪装的普通文件不会被误判
inline bool isVideoFile(const QString &pathOrUrl) {
    const QString localPath = localPathOf(pathOrUrl);
    if (!QFileInfo(localPath).isFile())
        return false;

    return QMimeDatabase().mimeTypeForFile(localPath, QMimeDatabase::MatchContent)
        .name().startsWith(QLatin1String("video/"));
}

// 判断壁纸是否位于自定义壁纸库中。daemon 的 List("background") 对这类壁纸
// 返回 Deletable=true，选择器据此显示删除按钮。
inline bool isInWallpaperLibrary(const QString &pathOrUrl) {
    const QString localPath = localPathOf(pathOrUrl);
    const QFileInfo info(localPath);
    const QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty())
        return false;

    const QString libraryCanonical = QDir(wallpaperLibraryDir()).canonicalPath();
    return !libraryCanonical.isEmpty()
        && canonical.startsWith(libraryCanonical + QLatin1Char('/'));
}

inline QString fileMd5(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QString();

    QCryptographicHash hash(QCryptographicHash::Md5);
    hash.addData(&file);
    file.close();

    return QString::fromLatin1(hash.result().toHex());
}

// custom-wallpapers 保留策略（Custom wallpapers retention v1）：
// 顶层受管理媒体文件（仅白名单内的图片/视频扩展名，不含目录/符号链接/未知文件）
// 合计最多保留 wallpaperLibraryMaxManagedFiles 个；pinned 路径永不自动删除，
// 其余按 mtime LRU 删除最旧的。清理失败只告警，不阻断调用方。
inline constexpr int wallpaperLibraryMaxManagedFiles = 10;
// 低于 100 MiB 的文件才复制进 custom-wallpapers；>=100 MiB 的大文件直接引用原路径，
// 不复制、不占用自定义壁纸库空间（库内已有文件不受此阈值影响）。
inline constexpr qint64 wallpaperLibraryCopyLimitBytes = 100LL * 1024 * 1024;

inline const QStringList &managedWallpaperExtensions()
{
    static const QStringList extensions = {
        QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("png"),
        QStringLiteral("bmp"), QStringLiteral("tiff"), QStringLiteral("tif"),
        QStringLiteral("gif"),
        QStringLiteral("mp4"), QStringLiteral("mkv"), QStringLiteral("webm"),
        QStringLiteral("avi"), QStringLiteral("mov"), QStringLiteral("m4v"),
        QStringLiteral("mpg"), QStringLiteral("mpeg"), QStringLiteral("wmv"),
        QStringLiteral("flv"), QStringLiteral("ts"), QStringLiteral("3gp"),
        QStringLiteral("ogv"),
    };
    return extensions;
}

// 仅接受本地路径或 file:// URL；其它 scheme（solidcolor:、http: 等）返回空串
inline QString localWallpaperPath(const QString &pathOrUrl)
{
    const QString trimmed = pathOrUrl.trimmed();
    if (trimmed.isEmpty())
        return QString();

    const QUrl url(trimmed);
    if (url.isLocalFile())
        return url.toLocalFile();
    if (!url.scheme().isEmpty())
        return QString();
    return trimmed;
}

inline QString normalizedWallpaperPath(const QString &pathOrUrl)
{
    const QString local = localWallpaperPath(pathOrUrl);
    if (local.isEmpty())
        return QString();

    const QFileInfo info(local);
    const QString canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
}

inline bool isPathInDirectory(const QString &path, const QString &dir)
{
    if (path.isEmpty() || dir.isEmpty())
        return false;
    const QString prefix = dir.endsWith(QLatin1Char('/'))
        ? dir : dir + QLatin1Char('/');
    return path.startsWith(prefix);
}

inline bool isManagedWallpaperLibraryFile(const QFileInfo &info)
{
    if (!info.exists() || !info.isFile() || info.isSymLink())
        return false;
    return managedWallpaperExtensions().contains(info.suffix().toLower());
}

// 手动设置的壁纸原始路径标记（供壁纸轮播插件方案 A 自动加入分类/文件夹与软链接用）。
// 固定写入 $HOME/.config/GXDE/dde-file-manager/lastWallpaperSource.json（不放 XDG，
// 与 dynamicWallpaper 同目录），便于插件反查用户手动选择的原始文件，而不是
// custom-wallpapers 中的 md5 缓存文件。
inline QString manualWallpaperSourceFilePath()
{
    return QDir::homePath()
        + QStringLiteral("/.config/GXDE/dde-file-manager/lastWallpaperSource.json");
}

// kind 仅接受 "image" / "video"；originalPath 需为有效常规文件，写入其 canonical
// 绝对路径。覆盖写（最近一次手动设置生效）并原子提交；失败只告警并返回 false。
// transient 接口（轮播/临时切换）不调用此函数，锁屏/屏保也不写。
inline bool recordManualWallpaperSource(const QString &originalPath, const QString &kind)
{
    const QString normalizedKind = kind.trimmed().toLower();
    if (normalizedKind != QLatin1String("image") && normalizedKind != QLatin1String("video")) {
        qWarning() << "(WallpaperUtils) invalid manual wallpaper source kind:" << kind;
        return false;
    }

    const QString localPath = localWallpaperPath(originalPath);
    const QFileInfo info(localPath);
    if (localPath.isEmpty() || !info.exists() || !info.isFile() || !info.isReadable()) {
        qWarning() << "(WallpaperUtils) manual wallpaper source is not a readable file:" << originalPath;
        return false;
    }

    const QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty()) {
        qWarning() << "(WallpaperUtils) cannot resolve manual wallpaper source canonical path:" << originalPath;
        return false;
    }

    const QString markerPath = manualWallpaperSourceFilePath();
    if (!QDir().mkpath(QFileInfo(markerPath).absolutePath())) {
        qWarning() << "(WallpaperUtils) failed to create manual wallpaper source dir:" << markerPath;
        return false;
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("path"), canonical);
    root.insert(QStringLiteral("kind"), normalizedKind);
    root.insert(QStringLiteral("updated"), QDateTime::currentMSecsSinceEpoch());

    QSaveFile file(markerPath);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "(WallpaperUtils) failed to open manual wallpaper source marker:"
                   << markerPath << file.errorString();
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    if (!file.commit()) {
        qWarning() << "(WallpaperUtils) failed to commit manual wallpaper source marker:"
                   << markerPath << file.errorString();
        return false;
    }
    return true;
}

// 复用壁纸库中的已有文件时刷新 mtime，使最近使用的文件不会被 LRU 淘汰
inline void updateWallpaperFileModTime(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite)) {
        qWarning() << "(WallpaperUtils) failed to open custom wallpaper for mtime update:"
                   << path << file.errorString();
        return;
    }
    if (!file.setFileTime(QDateTime::currentDateTime(),
                          QFileDevice::FileModificationTime)) {
        qWarning() << "(WallpaperUtils) failed to update custom wallpaper mtime:"
                   << path << file.errorString();
    }
}

inline QStringList wallpaperConfigFileCandidates(const QString &relativePath)
{
    QStringList result;
    const QString configDir = QStandardPaths::writableLocation(
        QStandardPaths::GenericConfigLocation);
    if (!configDir.isEmpty())
        result << QDir(configDir).filePath(relativePath);
    const QString homeConfig = QDir(QDir::homePath()).filePath(
        QStringLiteral(".config/") + relativePath);
    if (!result.contains(homeConfig))
        result << homeConfig;
    return result;
}

inline void addPinnedWallpaperPath(QSet<QString> &pinned, const QString &pathOrUrl)
{
    const QString canonical = normalizedWallpaperPath(pathOrUrl);
    if (!canonical.isEmpty())
        pinned.insert(canonical);
}

inline void addPinnedGSettingsPaths(QSet<QString> &pinned)
{
    static const QByteArray schema("com.deepin.dde.appearance");
    if (!QGSettings::isSchemaInstalled(schema))
        return;

    QGSettings settings(schema, "");
    const QStringList uris = settings.get("background-uris").toStringList();
    for (const QString &uri : uris)
        addPinnedWallpaperPath(pinned, uri);
}

inline void addPinnedDynamicWallpaperPath(QSet<QString> &pinned)
{
    const QStringList candidates = wallpaperConfigFileCandidates(
        QStringLiteral("GXDE/dde-file-manager/dynamicWallpaper"));
    for (const QString &configPath : candidates) {
        QFile file(configPath);
        if (!file.exists() || !file.open(QIODevice::ReadOnly))
            continue;
        const QString path = QString::fromUtf8(file.readAll()).trimmed();
        file.close();
        if (path.isEmpty())
            continue;
        const QString local = localWallpaperPath(path);
        if (local.isEmpty())
            continue;
        const QFileInfo info(local);
        if (!info.exists())
            continue;
        addPinnedWallpaperPath(pinned, local);
    }
}

inline void addPinnedCategoryPaths(QSet<QString> &pinned,
                                   const QString &libraryCanonical)
{
    if (libraryCanonical.isEmpty())
        return;

    const QStringList candidates = wallpaperConfigFileCandidates(
        QStringLiteral("GXDE/gxde-wallpaper-chooser/categories.json"));
    for (const QString &configPath : candidates) {
        QFile file(configPath);
        if (!file.exists() || !file.open(QIODevice::ReadOnly))
            continue;
        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
        file.close();
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            qWarning() << "(WallpaperUtils) failed to parse wallpaper categories:"
                       << configPath << parseError.errorString();
            continue;
        }

        const QJsonArray categories = doc.object()
            .value(QLatin1String("categories")).toArray();
        for (const QJsonValue &categoryValue : categories) {
            const QJsonArray paths = categoryValue.toObject()
                .value(QLatin1String("paths")).toArray();
            for (const QJsonValue &pathValue : paths) {
                const QString local = localWallpaperPath(pathValue.toString());
                if (local.isEmpty() || !QFileInfo(local).isAbsolute())
                    continue;
                const QString canonical = normalizedWallpaperPath(local);
                // 仅保护位于壁纸库内的分类路径
                if (isPathInDirectory(canonical, libraryCanonical))
                    pinned.insert(canonical);
            }
        }
    }
}

// pinned 来源：
// 1. gsettings com.deepin.dde.appearance background-uris 中所有本地路径
// 2. ~/.config/GXDE/dde-file-manager/dynamicWallpaper 指向的当前视频（存在时）
// 3. ~/.config/GXDE/gxde-wallpaper-chooser/categories.json 中位于壁纸库内的路径
// 4. 调用方传入的 keepPaths（本次新持久化/新引用的文件）
// 返回成功删除的文件数；任何删除失败只记录 warning，不抛出/不阻断。
inline int pruneWallpaperLibrary(const QStringList &keepPaths = QStringList())
{
    const QString libraryDir = wallpaperLibraryDir();
    const QDir dir(libraryDir);
    if (!dir.exists())
        return 0;

    const QString libraryCanonical = dir.canonicalPath();
    if (libraryCanonical.isEmpty())
        return 0;

    QSet<QString> pinned;
    addPinnedGSettingsPaths(pinned);
    addPinnedDynamicWallpaperPath(pinned);
    addPinnedCategoryPaths(pinned, libraryCanonical);
    for (const QString &keep : keepPaths)
        addPinnedWallpaperPath(pinned, keep);

    struct ManagedFile {
        QFileInfo info;
        QString canonical;
        qint64 mtimeMs = 0;
        bool pinned = false;
    };

    QList<ManagedFile> unpinned;
    int pinnedCount = 0;
    const QFileInfoList entries = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name);
    for (const QFileInfo &entry : entries) {
        if (!isManagedWallpaperLibraryFile(entry))
            continue;
        const QString canonical = entry.canonicalFilePath();
        if (canonical.isEmpty())
            continue;

        ManagedFile file;
        file.info = entry;
        file.canonical = canonical;
        file.mtimeMs = entry.lastModified().toMSecsSinceEpoch();
        file.pinned = pinned.contains(canonical);
        if (file.pinned)
            ++pinnedCount;
        else
            unpinned.append(file);
    }

    // pinned 数量达到上限时不再保留任何非 pinned；否则只保留最新的剩余名额
    const int allowedUnpinned = qMax(0, wallpaperLibraryMaxManagedFiles - pinnedCount);
    if (unpinned.size() <= allowedUnpinned)
        return 0;

    std::sort(unpinned.begin(), unpinned.end(),
              [](const ManagedFile &a, const ManagedFile &b) {
                  if (a.mtimeMs != b.mtimeMs)
                      return a.mtimeMs < b.mtimeMs;
                  return a.info.fileName() < b.info.fileName();
              });

    int removed = 0;
    const int deleteCount = unpinned.size() - allowedUnpinned;
    for (int i = 0; i < deleteCount; ++i) {
        const QString path = unpinned.at(i).info.absoluteFilePath();
        if (QFile::remove(path)) {
            ++removed;
            qInfo() << "(WallpaperUtils) pruned old custom wallpaper:" << path;
        } else if (!QFileInfo::exists(path)) {
            ++removed; // 已被其它路径删除，视为成功
        } else {
            qWarning() << "(WallpaperUtils) failed to prune old custom wallpaper:" << path;
        }
    }

    return removed;
}

inline QString persistWallpaperToLibrary(const QString &pathOrUrl) {
    const QString localPath = localPathOf(pathOrUrl);
    const QFileInfo info(localPath);
    if (!info.isFile() || !info.isReadable())
        return localPath;

    const QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty())
        return localPath;

    const QString libraryDir = wallpaperLibraryDir();
    const QString libraryCanonical = QDir(libraryDir).canonicalPath();
    if (!libraryCanonical.isEmpty()
            && canonical.startsWith(libraryCanonical + QLatin1Char('/'))) {
        // 复用壁纸库中已有文件：刷新 mtime，并按保留策略清理旧文件
        updateWallpaperFileModTime(canonical);
        pruneWallpaperLibrary(QStringList() << canonical);
        return canonical;
    }

    // 大文件（>=100 MiB）不复制，直接引用原文件，避免占用 custom-wallpapers 空间；
    // 库内已有路径已在上面直接返回（不受阈值影响）。
    if (info.size() >= wallpaperLibraryCopyLimitBytes) {
        qInfo() << "(WallpaperUtils) wallpaper is >= 100 MiB, referencing original without copying:"
                << canonical << info.size();
        return canonical;
    }

    static const char *systemDirs[] = {
        "/usr/share/wallpapers",
        "/usr/local/share/wallpapers",
        "/usr/share/backgrounds",
        "/usr/local/share/backgrounds",
    };
    for (const char *dir : systemDirs) {
        const QString systemCanonical = QDir(QLatin1String(dir)).canonicalPath();
        if (!systemCanonical.isEmpty()
                && canonical.startsWith(systemCanonical + QLatin1Char('/'))) {
            return canonical;
        }
    }

    const QString md5 = fileMd5(canonical);
    if (md5.isEmpty()) {
        return canonical;
    }

    if (!QDir().mkpath(libraryDir))
        return canonical;

    const QString ext = info.suffix().isEmpty()
        ? QString() : QLatin1Char('.') + info.suffix();
    const QString dest = libraryDir + QLatin1Char('/') + md5 + ext;

    if (QFileInfo::exists(dest)) {
        // 内容相同、复用到已有文件：刷新 mtime 并触发清理
        updateWallpaperFileModTime(dest);
        pruneWallpaperLibrary(QStringList() << dest);
        return dest;
    }

    if (QFile::copy(canonical, dest)) {
        pruneWallpaperLibrary(QStringList() << dest);
        return dest;
    }

    return canonical;
}

}  // namespace WallpaperUtils

#endif  // UTILS_WALLPAPERUTILS_H_
