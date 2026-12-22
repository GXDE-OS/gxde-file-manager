/*
 * Copyright (C) 2017 ~ 2019 Deepin Technology Co., Ltd.
 *
 * Author:     zccrs <zccrs@live.com>
 *
 * Maintainer: zccrs <zhangjide@deepin.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#include "backgroundhelper.h"
#include "videowallpaperplayer.h"
#include "wallpaperfadeoverlay.h"
#include "util/xcb/xcb.h"
#include "util/wayland/layershellhelper.h"
#include "waylandutils.h"
#include "wallpaperutils.h"
#include "../presenter/display.h"

#include <QNetworkReply>
#include <QPushButton>
#include <QGridLayout>
#include <dapplication.h>
#include <QPointer>
#include <QEvent>
#include <QScreen>
#include <QGuiApplication>
#include <QDBusMessage>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QPainter>
#include <QStyle>
#include <QUrl>
#include <QtMath>
BackgroundHelper *BackgroundHelper::desktop_instance = nullptr;

namespace {

constexpr int kWallpaperFadeDurationMs = 300;

QSize pixelSize(const QSize& logicalSize, qreal pixelRatio) {
    return QSize(qRound(logicalSize.width() * pixelRatio),
        qRound(logicalSize.height() * pixelRatio));
}

QRect pixelRect(const QRect& logicalRect, const QPoint& logicalOrigin,
        qreal pixelRatio) {
    return QRect(QPoint(qRound((logicalRect.x() - logicalOrigin.x()) * pixelRatio),
        qRound((logicalRect.y() - logicalOrigin.y()) * pixelRatio)),
            pixelSize(logicalRect.size(), pixelRatio));
}

// 把背景 QLabel 当前显示的静态壁纸复刻成一张与窗口同尺寸、同 DPR 的快照，
// 保留 QLabel 的对齐方式（居中/适应/拉伸/跨屏裁剪后的结果都在 pixmap 里）。
QPixmap composeStaticSnapshot(QLabel *label)
{
    if (!label)
        return QPixmap();

    const QPixmap current = label->pixmap();
    if (current.isNull() || label->size().isEmpty())
        return QPixmap();

    const qreal dpr = label->devicePixelRatioF() > 0
        ? label->devicePixelRatioF() : 1.0;
    QPixmap snapshot(pixelSize(label->size(), dpr));
    if (snapshot.isNull())
        return QPixmap();

    snapshot.setDevicePixelRatio(dpr);
    snapshot.fill(Qt::transparent);

    QPainter painter(&snapshot);
    const qreal pixmapDpr = current.devicePixelRatio() > 0
        ? current.devicePixelRatio() : 1.0;
    const QSize logicalPixmapSize(qRound(current.width() / pixmapDpr),
                                  qRound(current.height() / pixmapDpr));
    Qt::Alignment alignment = label->alignment();
    if (alignment == 0)
        alignment = Qt::AlignLeft | Qt::AlignVCenter;
    const QRect targetRect(QPoint(0, 0), label->size());
    const QRect aligned = QStyle::alignedRect(label->layoutDirection(),
                                              alignment,
                                              logicalPixmapSize,
                                              targetRect);
    painter.drawPixmap(aligned.topLeft(), current);
    return snapshot;
}

// 尽力通知 com.deepin.wm 切换当前工作区背景，供 X11 等由 WM 绘制壁纸的会话使用。
// 不依赖 wmInter 是否已创建（X11 下桌面面板背景可能未启用）；flakewm 等未实现
// 该方法的 WM 会返回 UnknownMethod，按“尽力而为”忽略；使用带超时的同步调用，
// 避免 WM 无响应时长时间阻塞面板。
void syncWMCurrentWorkspaceBackground(const QString &uri)
{
    QDBusConnectionInterface *bus = QDBusConnection::sessionBus().interface();
    if (!bus || !bus->isServiceRegistered(QStringLiteral("com.deepin.wm")))
        return;

    QDBusMessage message = QDBusMessage::createMethodCall(
        QStringLiteral("com.deepin.wm"),
        QStringLiteral("/com/deepin/wm"),
        QStringLiteral("com.deepin.wm"),
        QStringLiteral("SetCurrentWorkspaceBackground"));
    message << uri;

    const QDBusMessage reply = QDBusConnection::sessionBus().call(message, QDBus::Block, 500);
    if (reply.type() != QDBusMessage::ReplyMessage) {
        qDebug() << "(Desktop Panel) com.deepin.wm SetCurrentWorkspaceBackground failed (ignored):"
                 << reply.errorMessage();
    }
}

}

BackgroundHelper::BackgroundHelper(bool preview, QObject* parent)
        : QObject(parent), m_previuew(preview)
            , windowManagerHelper(DWindowManagerHelper::instance()) {
    if (!preview) {
        connect(windowManagerHelper, &DWindowManagerHelper::windowManagerChanged,
                this, &BackgroundHelper::onWMChanged);
        connect(windowManagerHelper, &DWindowManagerHelper::hasCompositeChanged,
                this, &BackgroundHelper::onWMChanged);
        desktop_instance = this;
    }

    onWMChanged();
    // 启动阶段（包括随后的首次预览设置）的首次媒体应用不触发淡化
    suppressTransitionsTemporarily();

    m_weatherTimer.setInterval(30 * 60 * 1000);
    connect(&m_weatherTimer, &QTimer::timeout, this, &BackgroundHelper::startDownloadWeatherImage);
    connect(&m_networkManager, &QNetworkAccessManager::finished,
            this, &BackgroundHelper::downloadWeatherImageFinished);
    if (m_isLoadWeatherReport) {
        m_weatherTimer.start();
        startDownloadWeatherImage();
    }

    connect(this, &BackgroundHelper::onScreenChanged, this, &BackgroundHelper::calculateAllScreenSize);

    // QScreen notifications can be missing or delayed while a VM guest output
    // is resized.  A Wayland layer surface still receives a configure/resize,
    // so coalesce that event and repaint every background from the effective
    // surface geometry.
    m_surfaceGeometryRefreshTimer.setSingleShot(true);
    connect(&m_surfaceGeometryRefreshTimer, &QTimer::timeout, this, [this] {
        calculateAllScreenSize();
        for (QLabel *background : backgroundMap) {
            Q_EMIT backgroundGeometryChanged(background);
        }
    });

    // 用于动态检测配置文件
    QFileSystemWatcher* fileWatcher = new QFileSystemWatcher(this);
    fileWatcher->addPath(QDir::homePath() + "/.config/GXDE/dde-file-manager/wallpaperDisplayMethod");
    connect(fileWatcher, &QFileSystemWatcher::fileChanged, this, &BackgroundHelper::refreshBackground);
}

BackgroundHelper::~BackgroundHelper() {
    if (desktop_instance == this) {
        desktop_instance = nullptr;
    }

    for (QLabel *l : backgroundMap) {
        l->hide();
        l->deleteLater();
    }
}

bool BackgroundHelper::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Resize) {
        QLabel *background = qobject_cast<QLabel *>(watched);
        if (background && backgroundMap.values().contains(background)) {
            // 几何变化不触发壁纸切换淡化；若恰好有旧快照在淡出，
            // 快照尺寸已不匹配，直接结束它并显示当前背景
            removeFadeOverlay(background);
            m_surfaceGeometryRefreshTimer.start();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            // 视频呈现控件铺满背景窗口并跟随其尺寸
            if (VideoPresentationWidget *presentation = m_videoWidgets.value(background)) {
                presentation->setGeometry(0, 0,
                                          background->width(), background->height());
            }
#endif
        }
    }

    return QObject::eventFilter(watched, event);
}

BackgroundHelper* BackgroundHelper::getDesktopInstance()
{
    return desktop_instance;
}

bool BackgroundHelper::isEnabled() const
{
    //不绘制壁纸
    if(!m_backgroundEnable)
    {
        return false;
    }

    // Wayland
    if (Wayland::LayerShellHelper::isWayland()) {
        return true;
    }

    // 只支持kwin，或未开启混成的桌面环境
    return windowManagerHelper->windowManagerName() == DWindowManagerHelper::KWinWM ||
        !windowManagerHelper->hasComposite();
}

void BackgroundHelper::setEnabled(bool enabled)
{
    m_backgroundEnable = enabled;
}

QLabel *BackgroundHelper::backgroundForScreen(QScreen *screen) const
{
    return backgroundMap.value(screen);
}

QList<QLabel *> BackgroundHelper::allBackgrounds() const
{
    return backgroundMap.values();
}

void BackgroundHelper::setBackground(const QString &path)
{
    qInfo() << "path:" << path;

    const QString newWallpaper = path.startsWith("file:") ? QUrl(path).toLocalFile() : path;

    // 桌面模式下，只有换到不同的静态壁纸时动态壁纸才让位并被移除
    //（保持原语义）；预览模式下切回静态预览则总是停止视频预览，
    // 但不能动持久化配置，也不能发 DBus 变更信号。
    const bool stopDynamic = m_previuew
        ? (m_mediaKind == WallpaperMediaKind::Video)
        : (!currentWallpaper.isEmpty() && newWallpaper != currentWallpaper);

    if ((m_mediaKind == WallpaperMediaKind::Video) && !stopDynamic) {
        // 视频仍在显示（例如重复刷新同路径静态壁纸）：只更新下层静态图，
        // 可见媒体不变，不触发过渡
        currentWallpaper = newWallpaper;
        backgroundPixmap = QPixmap(currentWallpaper);
        refreshBackgroundState();
        return;
    }

    const bool sameImage = (m_mediaKind == WallpaperMediaKind::Image)
        && (m_mediaPath == newWallpaper)
        && (currentWallpaper == newWallpaper)
        && !backgroundPixmap.isNull();
    if (sameImage && !stopDynamic) {
        // 同一路径的重复 refresh：不改动画面，也不淡化
        return;
    }

    const bool mediaChanged = !sameImage || stopDynamic;
    const bool animate = mediaChanged && !m_suppressWallpaperTransition;
    QHash<QLabel *, QPixmap> snapshots;
    if (mediaChanged) {
        if (animate) {
            cancelWallpaperTransitions();
            // 必须在停旧视频/改静态图之前抓取旧画面
            snapshots = captureScreenSnapshots();
        } else {
            cancelWallpaperTransitions();
        }
    }

    bool notifyDynamicStopped = false;
    if (stopDynamic) {
        // 预览模式只停播放，绝不能清持久化配置或发变更信号
        const bool hadDynamic = !m_previuew && !m_dynamicWallpaper.isEmpty();
        stopVideoPlayback();
        m_videoFailed = false;
        if (hadDynamic) {
            m_dynamicWallpaper.clear();
            QFile::remove(dynamicWallpaperConfigPath());
            notifyDynamicStopped = true;
        }
    } else if (m_previuew && m_videoPlayer) {
        // 与旧行为保持一致：预览模式切静态总停掉视频预览（无可见视频时为空操作）
        stopVideoPlayback();
        m_videoFailed = false;
    }

    currentWallpaper = newWallpaper;
    backgroundPixmap = QPixmap(currentWallpaper);
    m_mediaKind = WallpaperMediaKind::Image;
    m_mediaPath = newWallpaper;

    if (notifyDynamicStopped)
        Q_EMIT dynamicWallpaperChanged(QString());

    // 只刷新一轮（静态壁纸 + 天气/显示方式状态），避免旧实现先停视频刷新一次、
    // 再设置新静态图刷新一次造成两次淡化/两次重绘
    refreshBackgroundState();
    if (animate && !snapshots.isEmpty())
        presentWallpaperTransition(snapshots, false);
}

void BackgroundHelper::setVisible(bool visible)
{
    m_visible = visible;

    if (!visible)
        cancelWallpaperTransitions();

    for (QLabel *l : backgroundMap) {
        l->setVisible(visible);
    }
}

bool BackgroundHelper::isKWin() const
{
    return windowManagerHelper->windowManagerName() == DWindowManagerHelper::KWinWM;
}

bool BackgroundHelper::isDeepinWM() const
{
    return windowManagerHelper->windowManagerName() == DWindowManagerHelper::DeepinWM;
}

static bool wmDBusIsValid()
{
    return QDBusConnection::sessionBus().interface()->isServiceRegistered("com.deepin.wm");
}

void BackgroundHelper::onWMChanged()
{
    if (m_previuew || isEnabled()) {
        if (wmInter) {
            return;
        }

        // 初始化/重新启用背景时先恢复静态图再恢复动态壁纸，
        // 这两步都属于"启动"，不应产生交叉淡化
        suppressTransitionsTemporarily();

        wmInter = new WMInter("com.deepin.wm", "/com/deepin/wm", QDBusConnection::sessionBus(), this);
        gsettings = new QGSettings("com.deepin.dde.appearance", "", this);

        if (!m_previuew) {
            connect(wmInter, &WMInter::WorkspaceSwitched, this, [this] (int, int to) {
                currentWorkspaceIndex = to;
                updateBackground();
            });

            connect(gsettings, &QGSettings::changed, this, [this] (const QString &key) {
                if (key == "backgroundUris") {
                    if (m_ignoreBackgroundUrisChange)
                        return;
                    updateBackground();
                }
            });
        }

        connect(qApp, &QGuiApplication::screenAdded, this, &BackgroundHelper::onScreenAdded);
        connect(qApp, &QGuiApplication::screenRemoved, this, &BackgroundHelper::onScreenRemoved);

        // 初始化窗口
        for (QScreen *s : qApp->screens()) {
            onScreenAdded(s);
        }

        // 初始化背景图
        updateBackground();

        // 恢复上次的视频动态壁纸（持久化在用户配置里）
        const QString savedDynamicWallpaper = readDynamicWallpaperConfig();
        if (!savedDynamicWallpaper.isEmpty()) {
            qInfo() << "(Desktop Panel) restoring dynamic wallpaper:" << savedDynamicWallpaper;
            m_dynamicWallpaper = savedDynamicWallpaper;
            m_videoFailed = false;
            if (!m_previuew)
                startVideoPlayback();
        }
    } else {
        if (!wmInter) {
            return;
        }

        // 清理数据
        if(gsettings)
        {
            gsettings->deleteLater();
            gsettings = nullptr;
        }

        if (wmInter) {
            wmInter->deleteLater();
            wmInter = nullptr;
        }

        currentWallpaper.clear();
        currentWorkspaceIndex = 0;
        backgroundPixmap = QPixmap();
        cancelWallpaperTransitions();
        m_mediaKind = WallpaperMediaKind::None;
        m_mediaPath.clear();

        // 停止视频动态壁纸（保留配置文件，重新启用后仍可恢复）
        stopVideoPlayback();
        m_dynamicWallpaper.clear();
        m_videoFailed = false;

        disconnect(qApp, &QGuiApplication::screenAdded, this, &BackgroundHelper::onScreenAdded);
        disconnect(qApp, &QGuiApplication::screenRemoved, this, &BackgroundHelper::onScreenRemoved);

        // 销毁窗口
        for (QScreen *s : backgroundMap.keys()) {
            onScreenRemoved(s);
        }
    }

    Q_EMIT enableChanged();
}

void BackgroundHelper::updateBackground(QLabel *l)
{
    if (!l || backgroundPixmap.isNull()) {
        return;
    }

    // 动态壁纸正常播放时背景由视频帧绘制(paintVideoFrame)，
    // 跳过静态壁纸的重绘以省 CPU；播放失败后会自动回退到这里
    if (m_videoPlayer && m_videoPlayer->isPlaying() && !m_videoFailed)
        return;

    QScreen* s = backgroundMap.key(l, nullptr);
    if (!s) {
        qWarning() << "(Desktop Panel) MultiScr: Cannot find the screen for background" << l;
        return;
    }

    const qreal pixelRatio = s->devicePixelRatio();
    // A layer surface anchored to all four edges is resized by the compositor.
    // In VirtualBox/VMware that configure can arrive before Qt refreshes the
    // corresponding QScreen geometry, so use the surface's effective size for
    // painting instead of scaling the wallpaper to a stale screen size.
    const QSize logicalTargetSize = l->size().isEmpty()
        ? s->geometry().size() : l->size();
    const QSize targetPixelSize = pixelSize(logicalTargetSize, pixelRatio);
    if (targetPixelSize.isEmpty() || pixelRatio <= 0)
        return;

    QPixmap pix = backgroundPixmap;

    if (m_wallpaperDisplayMethods == WallpaperDisplayMethods::BackgroundSpanned) {
        qreal canvasPixelRatio = 1.0;
        for (QScreen* screen : QGuiApplication::screens()) {
            if (screen) {
                canvasPixelRatio = qMax(canvasPixelRatio, screen->devicePixelRatio());
            }
        }

        const QSize canvasPixelSize = pixelSize(m_screenGeometry.size(), canvasPixelRatio);
        if (canvasPixelSize.isEmpty()) {
            return;
        }

        pix = pix.scaled(canvasPixelSize, Qt::KeepAspectRatioByExpanding,
            Qt::SmoothTransformation);
        if (pix.width() > canvasPixelSize.width() || pix.height() > canvasPixelSize.height()) {
            pix = pix.copy(QRect((pix.width() - canvasPixelSize.width()) / 2,
                (pix.height() - canvasPixelSize.height()) / 2,
                canvasPixelSize.width(), canvasPixelSize.height()));
        }

        const QRect logicalGeometry = l->geometry().isValid()
            ? l->geometry() : s->geometry();
        pix = pix.copy(pixelRect(logicalGeometry, m_screenGeometry.topLeft(),
            canvasPixelRatio));
        if (pix.size() != targetPixelSize) {
            pix = pix.scaled(targetPixelSize, Qt::IgnoreAspectRatio,
                Qt::SmoothTransformation);
        }
    } else if (m_wallpaperDisplayMethods != WallpaperDisplayMethods::Center) {
        pix = pix.scaled(targetPixelSize,
                         wallpaperDisplayMethods2PictureRatioMode(m_wallpaperDisplayMethods),
                         Qt::SmoothTransformation);
    }

    if (m_wallpaperDisplayMethods != WallpaperDisplayMethods::BackgroundSpanned
            && (pix.width() > targetPixelSize.width()
                || pix.height() > targetPixelSize.height())) {
        pix = pix.copy(QRect((pix.width() - targetPixelSize.width()) / 2.0,
                (pix.height() - targetPixelSize.height()) / 2.0,
                targetPixelSize.width(),
                targetPixelSize.height()));
    }
    // 只有在 KeepAspectRatio 模式（居中）下的背景才设置居中
    if (m_wallpaperDisplayMethods == WallpaperDisplayMethods::KeepAspectRatio ||
        m_wallpaperDisplayMethods == WallpaperDisplayMethods::Center) {
        l->setAlignment(Qt::AlignCenter);
    }
    else {
        l->setAlignment(Qt::AlignLeft);
    }

    pix.setDevicePixelRatio(pixelRatio);
    l->setPixmap(pix);

    qInfo() << s << currentWallpaper << pix;
}

void BackgroundHelper::updateBackground()
{
    QString path = wmDBusIsValid() ? wmInter->GetCurrentWorkspaceBackground() : QString();

    if (path.isEmpty()
            // 调用失败时会返回 "The name com.deepin.wm was not provided by any .service files"
            // 此时 wmInter->isValid() = true, 且 dubs last error type 为 NoError
            || (!path.startsWith("/") && !path.startsWith("file:"))) {
        path = gsettings->get("background-uris").toStringList().value(currentWorkspaceIndex);

        if (path.isEmpty())
            return;
    }

    setBackground(path);
}

void BackgroundHelper::startDownloadWeatherImage()
{
    QNetworkRequest request;
    request.setUrl(QUrl("https://wttr.in/~.png?lang=zh&transparency=200&tqnp"));
    m_networkManager.get(request);
}

void BackgroundHelper::downloadWeatherImageFinished(QNetworkReply *reply)
{
    QByteArray bytes = reply->readAll();
    QPixmap pixmap;
    pixmap.loadFromData(bytes);
    m_weatherImage = pixmap;
    emit weatherImageChanged(m_weatherImage);
}

void BackgroundHelper::onScreenAdded(QScreen* screen) {
    if (!screen || backgroundMap.contains(screen)) {
        return;
    }

    QLabel *l = new QLabel();
    QLabel *weather = new QLabel();
    QPointer<QScreen> screenGuard(screen);
    connect(this, &BackgroundHelper::weatherImageChanged, weather, [weather, this, screenGuard](){
        weather->setVisible(m_isLoadWeatherReport);
        if (!screenGuard)
            return;

        const QRect rect = screenGuard->geometry();
        // 在壁纸跨屏模式下，天气预报只显示在最右上角的屏幕
        if (m_wallpaperDisplayMethods == WallpaperDisplayMethods::BackgroundSpanned) {
            if (rect.top() != m_screenGeometry.top()
                    || rect.right() != m_screenGeometry.right()) {
                weather->clear();
                return;
            }
        }
        weather->setPixmap(m_weatherImage);
    });
    weather->setAlignment(Qt::AlignRight);
    weather->setPixmap(m_weatherImage);
    QVBoxLayout *layout = new QVBoxLayout;
    layout->addWidget(weather);
    layout->addStretch();

    l->setLayout(layout);

    backgroundMap[screen] = l;
    l->installEventFilter(this);

    l->createWinId();
    l->windowHandle()->setScreen(screen);
    l->setGeometry(screen->geometry());
    l->setStyleSheet("background: transparent;");
    l->setAlignment(Qt::AlignCenter);

    QPointer<QLabel> labelGuard(l);

    if (m_previuew) {
        Qt::WindowFlags flags =
            l->windowFlags() | Qt::BypassWindowManagerHint;
        // Wayland下预览背景需要接受鼠标点击 (点击空白处关闭选择器),
        // 所以不设WindowDoesNotAcceptFocus
        if (!WaylandUtils::isWaylandSession()) {
            flags |= Qt::WindowDoesNotAcceptFocus;
        }
        l->setWindowFlags(flags);
    } else {
        if (!WaylandUtils::isWaylandSession()) {
            Xcb::XcbMisc::instance().set_window_type(l->winId(), Xcb::XcbMisc::Desktop);
        }
    }

    // Wayland补丁
    if (Wayland::LayerShellHelper::isWayland()) {
        // 理论上layer-shell会处理好窗口边框的事，但Wayland合成器实现众多...
        // 为了防止谁阴我一手，主动开FramelessWindowHint
        l->setWindowFlag(Qt::FramelessWindowHint, true);

        if (m_previuew) {
            // 预览背景: 必须置于桌面壁纸)之上才可见,
            // 且需要接受鼠标点击 (点击空白处关闭选择器)
            l->setAttribute(Qt::WA_ShowWithoutActivating, false);
            Wayland::LayerShellHelper::setPreviewBackdropRole(
                l, screen, QStringLiteral("wallpaper-chooser-backdrop"));
        } else {
            l->setAttribute(Qt::WA_ShowWithoutActivating, true);

            // Treeland支持
            Wayland::LayerShellHelper::setDesktopRole(
                l, screen, QStringLiteral("dde-shell/desktop"));
        }
    }

    if (m_visible)
        l->show();
    else
        qDebug() << "Disable show the background widget, of screen:" << screen << screen->geometry();

    const auto refreshScreenGeometry = [labelGuard, screenGuard, this] {
        if (!labelGuard || !screenGuard)
            return;

        qDebug() << "(Panel) MultiScr: screen geometry changed:" << screenGuard << screenGuard->geometry();

        removeFadeOverlay(labelGuard.data());
        labelGuard->setGeometry(screenGuard->geometry());

        calculateAllScreenSize();
        Q_EMIT backgroundGeometryChanged(labelGuard);
    };
    connect(screen, &QScreen::geometryChanged, l, [refreshScreenGeometry] {
        refreshScreenGeometry();
    });
    connect(screen, &QScreen::logicalDotsPerInchChanged, l, [refreshScreenGeometry] {
        refreshScreenGeometry();
    });
    connect(DesktopDisplay::instance(), &DesktopDisplay::primaryScreenChanged,
            l, [this, labelGuard, screenGuard](QScreen *primary) {
        if (!labelGuard || !screenGuard || primary != screenGuard) {
            return;
        }

        const QRect geometry = DesktopDisplay::instance()->primaryGeometry();
        if (!geometry.isEmpty()) {
            removeFadeOverlay(labelGuard.data());
            labelGuard->setGeometry(geometry);
        }
        calculateAllScreenSize();
        Q_EMIT backgroundGeometryChanged(labelGuard);
    });

    // 可能是由QGuiApplication引发的新屏幕添加，此处应该为新对象添加背景图
    updateBackground(l);

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // 动态壁纸（含暂停态）补挂新屏的呈现控件；暂停时呈现控件会用
    // 最后一帧初始化，不会黑屏
    if (m_videoPlayer && hasDynamicWallpaper())
        attachVideoWidget(l);
#endif

    Q_EMIT backgroundGeometryChanged(l);
    Q_EMIT backgroundAdded(l);

    qInfo() << screen << screen->geometry();

    Q_EMIT onScreenChanged();
}

void BackgroundHelper::calculateAllScreenSize()
{
    QRect geometry;
    for (QScreen* screen : QGuiApplication::screens()) {
        if (!screen) {
            continue;
        }

        QLabel *background = backgroundMap.value(screen, nullptr);
        // Prefer the layer surface geometry after a compositor configure.  It
        // is the authoritative size while QScreen catches up with a VM resize.
        const QRect screenGeometry = background && background->geometry().isValid()
            ? background->geometry() : screen->geometry();
        geometry = geometry.isNull() ? screenGeometry : geometry.united(screenGeometry);
    }

    m_screenGeometry = geometry;
    for (QLabel *l: backgroundMap) {
        updateBackground(l);
    }
}

void BackgroundHelper::onScreenRemoved(QScreen *screen)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // 先归还该屏的视频呈现控件再销毁背景窗口
    if (QLabel *background = backgroundMap.value(screen)) {
        removeFadeOverlay(background);
        detachVideoWidget(background);
    }
#endif

    if (QLabel *l = backgroundMap.take(screen)) {
        removeFadeOverlay(l);
        Q_EMIT aboutDestoryBackground(l);

        l->deleteLater();
    }

    qInfo() << screen;

    Q_EMIT onScreenChanged();
}

void BackgroundHelper::refreshBackground()
{
    // 显示方式、配置文件等外部刷新：直接结束可能存在的交叉淡化，
    // 不把它当成一次壁纸切换
    cancelWallpaperTransitions();
    refreshBackgroundState();
}

void BackgroundHelper::refreshBackgroundState()
{
    m_isLoadWeatherReport = QFile::exists(QDir::homePath() + "/.config/GXDE/dde-file-manager/weatherReport");
    m_wallpaperDisplayMethods = getWallpaperDisplayMethodsConfigData();
    if (m_isLoadWeatherReport) {
        m_weatherTimer.start();
        startDownloadWeatherImage();
    }
    else {
        m_weatherTimer.stop();
        emit weatherImageChanged(QPixmap());
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // 显示方式变更跟随到视频呈现控件
    if (m_videoPlayer && !m_videoWidgets.isEmpty())
        m_videoPlayer->setAspectRatioMode(videoAspectRatioMode());
#endif
    calculateAllScreenSize();
}

void BackgroundHelper::suppressTransitionsTemporarily()
{
    m_suppressWallpaperTransition = true;
    const int generation = ++m_suppressTransitionGeneration;
    QTimer::singleShot(0, this, [this, generation] {
        if (generation == m_suppressTransitionGeneration)
            m_suppressWallpaperTransition = false;
    });
}

QHash<QLabel *, QPixmap> BackgroundHelper::captureScreenSnapshots()
{
    QHash<QLabel *, QPixmap> snapshots;
    for (QLabel *background : backgroundMap) {
        if (!background || !background->isVisible() || background->size().isEmpty())
            continue;

        QPixmap snapshot;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        // 视频优先：抓取当前可见帧的光栅结果（含黑边/填充方式），
        // 无需保留/复制解码器
        if (VideoPresentationWidget *presentation = m_videoWidgets.value(background)) {
            if (presentation->isVisible())
                snapshot = presentation->snapshot();
        }
#endif
        if (snapshot.isNull())
            snapshot = composeStaticSnapshot(background);
        if (!snapshot.isNull())
            snapshots.insert(background, snapshot);
    }
    return snapshots;
}

void BackgroundHelper::presentWallpaperTransition(
        const QHash<QLabel *, QPixmap> &snapshots, bool waitForVideoFrame)
{
    if (snapshots.isEmpty())
        return;

    for (auto it = snapshots.constBegin(); it != snapshots.constEnd(); ++it) {
        QLabel *background = it.key();
        if (!background || !backgroundMap.values().contains(background)
                || !background->isVisible())
            continue;

        const QPixmap &snapshot = it.value();
        if (snapshot.isNull())
            continue;

        auto *overlay = new WallpaperFadeOverlay(background);
        overlay->setGeometry(background->rect());
        overlay->setSnapshot(snapshot);
        overlay->show();
        // 压低到图标/天气层之下：先降到底，再让视频呈现控件降到快照下面，
        // 得到 背景/视频 -> 旧快照 -> 天气/桌面图标的栈序
        overlay->lower();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        if (VideoPresentationWidget *presentation = m_videoWidgets.value(background))
            presentation->lower();
#endif
        m_fadeOverlays.insert(background, overlay);
    }

    if (m_fadeOverlays.isEmpty())
        return;

    m_fadeAwaitingVideoFrame = waitForVideoFrame;
    if (!waitForVideoFrame) {
        startFadeAnimations();
        return;
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // 新视频首帧可能已在 play() 内同步就绪，也可能稍后才到达
    if (m_videoPlayer && m_videoPlayer->hasFrameForCurrentPlayback())
        startFadeAnimations();
#endif
}

void BackgroundHelper::startFadeAnimations()
{
    m_fadeAwaitingVideoFrame = false;
    for (auto it = m_fadeOverlays.constBegin(); it != m_fadeOverlays.constEnd(); ++it) {
        auto *overlay = static_cast<WallpaperFadeOverlay *>(it.value().data());
        if (overlay)
            overlay->startFade(kWallpaperFadeDurationMs);
    }
}

void BackgroundHelper::cancelWallpaperTransitions()
{
    m_fadeAwaitingVideoFrame = false;
    for (auto it = m_fadeOverlays.begin(); it != m_fadeOverlays.end(); ++it) {
        QWidget *overlay = it.value();
        if (!overlay)
            continue;
        overlay->hide();
        overlay->deleteLater();
    }
    m_fadeOverlays.clear();
}

void BackgroundHelper::removeFadeOverlay(QLabel *background)
{
    const QPointer<QWidget> overlay = m_fadeOverlays.take(background);
    if (overlay) {
        overlay->hide();
        overlay->deleteLater();
    }
    if (m_fadeOverlays.isEmpty())
        m_fadeAwaitingVideoFrame = false;
}

void BackgroundHelper::setWallpaperDisplayMethods(WallpaperDisplayMethods method)
{
    m_wallpaperDisplayMethods = method;

    if (!QFile::exists(QDir::homePath() + "/.config/GXDE/dde-file-manager/")) {
        QDir dir(QDir::homePath() + "/.config/GXDE/dde-file-manager/");
        dir.mkpath(QDir::homePath() + "/.config/GXDE/dde-file-manager/");
    }
    QFile file(QDir::homePath() + "/.config/GXDE/dde-file-manager/wallpaperDisplayMethod");
    file.open(QFile::WriteOnly);
    file.write(QString::number(method).toUtf8());
    file.close();

    refreshBackground();
}

BackgroundHelper::WallpaperDisplayMethods BackgroundHelper::getWallpaperDisplayMethods() const {
    return m_wallpaperDisplayMethods;
}

Qt::AspectRatioMode BackgroundHelper::wallpaperDisplayMethods2PictureRatioMode
    (BackgroundHelper::WallpaperDisplayMethods method)
{
    switch (method) {
    case BackgroundHelper::KeepAspectRatioByExpanding:
    case BackgroundHelper::BackgroundSpanned:
        return Qt::AspectRatioMode::KeepAspectRatioByExpanding;
        break;
    case BackgroundHelper::IgnoreAspectRatio:
        return Qt::AspectRatioMode::IgnoreAspectRatio;
    case BackgroundHelper::KeepAspectRatio:
        return Qt::AspectRatioMode::KeepAspectRatio;
    default:
        return Qt::AspectRatioMode::KeepAspectRatioByExpanding;
        break;
    }
}

BackgroundHelper::WallpaperDisplayMethods BackgroundHelper::getWallpaperDisplayMethodsConfigData()
{
    QFile file(QDir::homePath() + "/.config/GXDE/dde-file-manager/wallpaperDisplayMethod");
    if (!file.exists()) {
        return BackgroundHelper::WallpaperDisplayMethods::KeepAspectRatioByExpanding;
    }
    file.open(QFile::ReadOnly);
    QString data = file.readAll();
    file.close();
    return static_cast<BackgroundHelper::WallpaperDisplayMethods>(data.toInt());
}

QString BackgroundHelper::dynamicWallpaperConfigPath()
{
    return QDir::homePath() + "/.config/GXDE/dde-file-manager/dynamicWallpaper";
}

QString BackgroundHelper::readDynamicWallpaperConfig() const
{
    QFile file(dynamicWallpaperConfigPath());
    if (!file.exists() || !file.open(QFile::ReadOnly))
        return QString();

    const QString path = QString::fromUtf8(file.readAll()).trimmed();
    file.close();

    // 配置指向的文件已被删除（例如移动设备拔出）时视为没有动态壁纸
    if (path.isEmpty() || !QFile::exists(path))
        return QString();

    return path;
}

bool BackgroundHelper::setDynamicWallpaper(const QString &pathOrUrl)
{
    QString path = pathOrUrl.startsWith("file:") ? QUrl(pathOrUrl).toLocalFile() : pathOrUrl;
    path = path.trimmed();

    // 空路径 = 停用动态壁纸
    if (path.isEmpty()) {
        stopDynamicWallpaper();
        return true;
    }

    const QFileInfo info(path);
    if (!info.isFile() || !info.isReadable()) {
        qWarning() << "(Desktop Panel) dynamic wallpaper file is not readable:" << path;
        return false;
    }

    if (!WallpaperUtils::isVideoFile(path)) {
        qWarning() << "(Desktop Panel) dynamic wallpaper is not a video file:" << path;
        return false;
    }

    // 记录手动设置的原始视频路径标记（供轮播插件方案 A 使用）：在 persist 前记录，
    // 避免变成 custom-wallpapers 库内路径；大文件/库内复用同样记录原始 canonical 路径。
    WallpaperUtils::recordManualWallpaperSource(path, QStringLiteral("video"));

    // <100 MiB 拷贝到壁纸库，避免视频来自可移动设备、拔出后壁纸丢失；
    // >=100 MiB 不复制，persist 直接返回原路径，后续写原路径配置并直接播放原视频
    //（不经过 deepin-daemon，旧 daemon 也不会被请求拷贝）
    const QString persisted = WallpaperUtils::persistWallpaperToLibrary(path);
    m_dynamicWallpaper = persisted;
    m_videoFailed = false;

    // 持久化，面板重启后自动恢复
    QDir configDir = QDir(QDir::homePath() + "/.config/GXDE/dde-file-manager");
    if (!configDir.exists())
        configDir.mkpath(".");
    QFile file(dynamicWallpaperConfigPath());
    if (file.open(QFile::WriteOnly | QFile::Truncate)) {
        file.write(persisted.toUtf8());
        file.close();
    } else {
        qWarning() << "(Desktop Panel) failed to save dynamic wallpaper config:"
                   << dynamicWallpaperConfigPath() << file.errorString();
    }

    // 只有实际拷入壁纸库（<100 MiB）时才按统一保留策略清理 custom-wallpapers
    // （保留当前视频与最近 10 个受管理媒体文件；失败只告警不阻断）；
    // >=100 MiB 的大视频直接引用原文件，不拷贝也不触发清理
    if (WallpaperUtils::isInWallpaperLibrary(persisted))
        WallpaperUtils::pruneWallpaperLibrary(QStringList() << persisted);

    if (!m_previuew && isEnabled())
        startVideoPlayback();

    Q_EMIT dynamicWallpaperChanged(persisted);
    return true;
}

bool BackgroundHelper::setWallpaperTransient(const QString &pathOrUrl)
{
    // 非持久化静态壁纸：只引用原文件，绝不调用 persistWallpaperToLibrary，
    // 不向 custom-wallpapers 写入任何文件。
    const QString localPath = WallpaperUtils::localPathOf(pathOrUrl.trimmed());
    const QFileInfo info(localPath);
    if (localPath.isEmpty() || !info.exists() || !info.isFile() || !info.isReadable()) {
        qWarning() << "(Desktop Panel) SetWallpaperTransient: not a readable file:" << pathOrUrl;
        return false;
    }

    const QString canonicalPath = info.canonicalFilePath();
    if (canonicalPath.isEmpty()) {
        qWarning() << "(Desktop Panel) SetWallpaperTransient: cannot resolve canonical path:" << pathOrUrl;
        return false;
    }

    // 按文件内容校验 MIME，拒绝视频/非图片以及伪装扩展名的文件
    const QMimeType mime = QMimeDatabase().mimeTypeForFile(
        canonicalPath, QMimeDatabase::MatchContent);
    if (!mime.name().startsWith(QLatin1String("image/"))) {
        qWarning() << "(Desktop Panel) SetWallpaperTransient: not an image file:"
                   << pathOrUrl << "mime:" << mime.name();
        return false;
    }

    // gsettings 是面板刷新与持久化的主路径；schema 缺失时按失败处理，
    // 不修改当前壁纸/显示状态
    if (!QGSettings::isSchemaInstalled("com.deepin.dde.appearance")) {
        qWarning() << "(Desktop Panel) SetWallpaperTransient: schema com.deepin.dde.appearance not installed";
        return false;
    }

    const QString uri = QUrl::fromLocalFile(canonicalPath).toString();

    // 先尝试写 gsettings（schema 缺失已在前面返回），保留其它工作区项。
    // 只有写入成功后才停用动态壁纸/同步 WM/更新显示，确保 trySet 失败时
    // 不改动任何现有状态（视频继续播放、WM 与面板显示保持原状）。
    QGSettings settings("com.deepin.dde.appearance", "");
    QStringList uris = settings.get("background-uris").toStringList();
    if (uris.isEmpty())
        uris << uri;
    else
        uris[0] = uri;
    // 屏蔽本次写入自身触发的 changed→updateBackground()，由下方一次性应用状态，
    // 避免一次切换触发两轮刷新/两次淡化
    m_ignoreBackgroundUrisChange = true;
    const bool wrote = settings.trySet("backgroundUris", uris);
    m_ignoreBackgroundUrisChange = false;
    if (!wrote) {
        qWarning() << "(Desktop Panel) SetWallpaperTransient: failed to write gsettings background-uris:" << uri;
        return false;
    }

    const bool sameImage = (m_mediaKind == WallpaperMediaKind::Image)
        && (m_mediaPath == canonicalPath)
        && (currentWallpaper == canonicalPath)
        && !backgroundPixmap.isNull();
    const bool mediaChanged = !sameImage;
    const bool animate = mediaChanged && !m_suppressWallpaperTransition;
    QHash<QLabel *, QPixmap> snapshots;
    if (mediaChanged) {
        if (animate) {
            cancelWallpaperTransitions();
            // 在停旧视频/换静态图之前抓取旧画面（视频则冻结当前帧）
            snapshots = captureScreenSnapshots();
        } else {
            cancelWallpaperTransitions();
        }
    }

    // 停用当前动态壁纸（不单独刷新，静态图与状态在下方统一应用一次）：
    // 即使当前静态图与新图相同，只要视频仍在播放或还有动态壁纸配置，
    // 也要停止播放并清除配置，避免视频盖住新设置的静态图
    const bool hadDynamic = !m_dynamicWallpaper.isEmpty();
    stopVideoPlayback();
    m_videoFailed = false;
    if (hadDynamic) {
        m_dynamicWallpaper.clear();
        QFile::remove(dynamicWallpaperConfigPath());
    }
    // 兜底清除残留配置，确保面板重启后不会恢复旧的动态壁纸
    if (QFile::exists(dynamicWallpaperConfigPath()))
        QFile::remove(dynamicWallpaperConfigPath());

    // X11 兼容：尽力同步给 WM（flakewm 等不支持时忽略）。gsettings changed
    // 触发的 updateBackground() 可能在 WM 同步前读到旧值，但下方会立即用
    // 新图覆盖内部状态并刷新；不调用 deepin-daemon Appearance.Set，避免
    // Prepare 复制壁纸。
    syncWMCurrentWorkspaceBackground(uri);

    // 立即更新内部状态并刷新：background-uris 值未变化（例如视频刚停在同图）
    // 时 QGSettings 不一定会发出 changed，必须主动更新一次
    currentWallpaper = canonicalPath;
    backgroundPixmap = QPixmap(canonicalPath);
    m_mediaKind = WallpaperMediaKind::Image;
    m_mediaPath = canonicalPath;
    if (hadDynamic)
        Q_EMIT dynamicWallpaperChanged(QString());

    refreshBackgroundState();
    if (animate && !snapshots.isEmpty())
        presentWallpaperTransition(snapshots, false);

    qInfo() << "(Desktop Panel) SetWallpaperTransient done (no library copy):" << canonicalPath;
    return true;
}

bool BackgroundHelper::setDynamicWallpaperTransient(const QString &pathOrUrl)
{
    const QString localPath = WallpaperUtils::localPathOf(pathOrUrl.trimmed());

    // 空路径 = 停用动态壁纸，与持久化版本语义保持一致（不会拷贝文件）
    if (localPath.isEmpty()) {
        stopDynamicWallpaper();
        return true;
    }

    const QFileInfo info(localPath);
    if (!info.exists() || !info.isFile() || !info.isReadable()) {
        qWarning() << "(Desktop Panel) SetDynamicWallpaperTransient: not a readable file:" << pathOrUrl;
        return false;
    }

    const QString canonicalPath = info.canonicalFilePath();
    if (canonicalPath.isEmpty()) {
        qWarning() << "(Desktop Panel) SetDynamicWallpaperTransient: cannot resolve canonical path:" << pathOrUrl;
        return false;
    }

    // 复用按内容 MIME 校验，拒绝非视频/伪装扩展名
    if (!WallpaperUtils::isVideoFile(canonicalPath)) {
        qWarning() << "(Desktop Panel) SetDynamicWallpaperTransient: not a video file:" << pathOrUrl;
        return false;
    }

    // 与持久化版本不同：这里不调用 persistWallpaperToLibrary，
    // m_dynamicWallpaper 直接使用原文件 canonical 路径
    m_dynamicWallpaper = canonicalPath;
    m_videoFailed = false;

    // 仍记录当前视频配置（原路径），面板重启后自动恢复
    QDir configDir = QDir(QDir::homePath() + "/.config/GXDE/dde-file-manager");
    if (!configDir.exists())
        configDir.mkpath(".");
    QFile file(dynamicWallpaperConfigPath());
    if (file.open(QFile::WriteOnly | QFile::Truncate)) {
        file.write(canonicalPath.toUtf8());
        file.close();
    } else {
        qWarning() << "(Desktop Panel) failed to save dynamic wallpaper config:"
                   << dynamicWallpaperConfigPath() << file.errorString();
    }

    if (!m_previuew && isEnabled())
        startVideoPlayback();

    Q_EMIT dynamicWallpaperChanged(canonicalPath);
    qInfo() << "(Desktop Panel) SetDynamicWallpaperTransient done (no library copy):" << canonicalPath;
    return true;
}

bool BackgroundHelper::previewDynamicWallpaper(const QString &pathOrUrl)
{
    const QString path = WallpaperUtils::localPathOf(pathOrUrl.trimmed());
    if (!WallpaperUtils::isVideoFile(path)) {
        qWarning() << "(Desktop Panel) dynamic wallpaper preview is not a video file:" << path;
        return false;
    }

    m_dynamicWallpaper = path;
    m_videoFailed = false;

    if (isEnabled())
        startVideoPlayback();

    return true;
}

void BackgroundHelper::stopVideoPreview()
{
    const bool videoVisible = (m_mediaKind == WallpaperMediaKind::Video);
    const bool canRevealStatic = !currentWallpaper.isEmpty() && !backgroundPixmap.isNull();
    const bool animate = videoVisible && canRevealStatic
        && !m_suppressWallpaperTransition;
    QHash<QLabel *, QPixmap> snapshots;
    if (videoVisible) {
        if (animate) {
            cancelWallpaperTransitions();
            // 停旧播放器前先冻结当前可见帧
            snapshots = captureScreenSnapshots();
        } else {
            cancelWallpaperTransitions();
        }
    }

    stopVideoPlayback();
    m_videoFailed = false;

    if (videoVisible) {
        m_mediaKind = currentWallpaper.isEmpty()
            ? WallpaperMediaKind::None : WallpaperMediaKind::Image;
        m_mediaPath = currentWallpaper;
        refreshBackgroundState();
        if (animate && !snapshots.isEmpty())
            presentWallpaperTransition(snapshots, false);
    }
}

void BackgroundHelper::stopDynamicWallpaper()
{
    const bool videoVisible = (m_mediaKind == WallpaperMediaKind::Video);
    const bool canRevealStatic = !currentWallpaper.isEmpty() && !backgroundPixmap.isNull();
    const bool animate = videoVisible && canRevealStatic
        && !m_suppressWallpaperTransition;
    QHash<QLabel *, QPixmap> snapshots;
    if (videoVisible) {
        if (animate) {
            cancelWallpaperTransitions();
            snapshots = captureScreenSnapshots();
        } else {
            cancelWallpaperTransitions();
        }
    }

    stopVideoPlayback();
    m_videoFailed = false;

    if (m_dynamicWallpaper.isEmpty()) {
        if (videoVisible) {
            m_mediaKind = currentWallpaper.isEmpty()
                ? WallpaperMediaKind::None : WallpaperMediaKind::Image;
            m_mediaPath = currentWallpaper;
            refreshBackgroundState();
            if (animate && !snapshots.isEmpty())
                presentWallpaperTransition(snapshots, false);
        }
        return;
    }

    m_dynamicWallpaper.clear();
    QFile::remove(dynamicWallpaperConfigPath());
    m_mediaKind = currentWallpaper.isEmpty()
        ? WallpaperMediaKind::None : WallpaperMediaKind::Image;
    m_mediaPath = currentWallpaper;

    // 恢复静态壁纸
    refreshBackgroundState();
    if (animate && !snapshots.isEmpty())
        presentWallpaperTransition(snapshots, false);
    Q_EMIT dynamicWallpaperChanged(QString());
}

QString BackgroundHelper::dynamicWallpaperPath() const
{
    return m_dynamicWallpaper;
}

bool BackgroundHelper::isDynamicWallpaperActive() const
{
    return m_videoPlayer && m_videoPlayer->isPlaying();
}

bool BackgroundHelper::hasDynamicWallpaper() const
{
    // 视频文件存在（未卸载）且未因解码失败回退；暂停态也算"生效"
    return !m_dynamicWallpaper.isEmpty() && !m_videoFailed;
}

bool BackgroundHelper::isDynamicWallpaperPaused() const
{
    return m_dynamicPaused;
}

void BackgroundHelper::pauseDynamicWallpaper()
{
    if (!hasDynamicWallpaper() || m_dynamicPaused)
        return;

    if (m_videoPlayer && m_videoPlayer->pause()) {
        m_dynamicPaused = true;
        Q_EMIT dynamicWallpaperPausedChanged(true);
    }
}

void BackgroundHelper::resumeDynamicWallpaper()
{
    if (!hasDynamicWallpaper() || !m_dynamicPaused)
        return;

    if (m_videoPlayer && m_videoPlayer->resume()) {
        m_dynamicPaused = false;
        Q_EMIT dynamicWallpaperPausedChanged(false);
    }
}

void BackgroundHelper::startVideoPlayback()
{
    if (m_dynamicWallpaper.isEmpty())
        return;

    const bool mediaChanged = (m_mediaKind != WallpaperMediaKind::Video)
        || (m_mediaPath != m_dynamicWallpaper);
    const bool animate = mediaChanged && !m_suppressWallpaperTransition;
    QHash<QLabel *, QPixmap> snapshots;
    if (mediaChanged) {
        if (animate) {
            cancelWallpaperTransitions();
            // 视频切视频/静态时，先冻结当前画面，再让 VideoWallpaperPlayer
            // 停止旧解码器并启动新解码器
            snapshots = captureScreenSnapshots();
        } else {
            cancelWallpaperTransitions();
        }
    }

    if (!m_videoPlayer) {
        m_videoPlayer = new VideoWallpaperPlayer(this);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        // Qt6：呈现控件路径，不取帧（无 frameReady）
        connect(m_videoPlayer, &VideoWallpaperPlayer::frameAvailable,
                this, [this] {
            if (m_fadeAwaitingVideoFrame)
                startFadeAnimations();
        });
#else
        connect(m_videoPlayer, &VideoWallpaperPlayer::frameReady,
                this, &BackgroundHelper::paintVideoFrame);
#endif
        connect(m_videoPlayer, &VideoWallpaperPlayer::errorOccurred,
                this, [this](const QString &reason) {
            // 文件损坏/缺少解码器等异步解码错误：
            // 停止播放并回退到静态壁纸（保留配置，下次启动重试）
            qWarning() << "(Desktop Panel) dynamic wallpaper falls back to static:" << reason;
            const bool transitionPending = m_fadeAwaitingVideoFrame
                && !m_fadeOverlays.isEmpty();
            m_videoFailed = true;
            stopVideoPlayback();
            m_mediaKind = currentWallpaper.isEmpty()
                ? WallpaperMediaKind::None : WallpaperMediaKind::Image;
            m_mediaPath = currentWallpaper;
            // 不取消已有快照：若正在等新视频首帧，让它淡出到静态回退画面；
            // 若已有淡出动画，也让它继续完成
            refreshBackgroundState();
            if (transitionPending)
                startFadeAnimations();
        });
    }

    m_videoFailed = false;

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    m_videoPlayer->setAspectRatioMode(videoAspectRatioMode());
#endif

    if (m_videoPlayer->play(m_dynamicWallpaper)) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        // 为现有背景窗口挂呈现控件（后加入的屏在 onScreenAdded 里补挂）
        for (QLabel *background : backgroundMap)
            attachVideoWidget(background);
#endif
        m_mediaKind = WallpaperMediaKind::Video;
        m_mediaPath = m_dynamicWallpaper;
        if (animate)
            presentWallpaperTransition(snapshots, true);
    } else if (animate) {
        // 启动失败：旧画面没有发生变化，丢弃快照即可
        cancelWallpaperTransitions();
    }
}

void BackgroundHelper::stopVideoPlayback()
{
    m_dynamicPaused = false;
    if (m_videoPlayer)
        m_videoPlayer->stop();

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    for (auto it = m_videoWidgets.constBegin(); it != m_videoWidgets.constEnd(); ++it) {
        // 先断开帧转发并释放帧引用（尽快归还解码器 surface），再删控件
        m_videoPlayer->detachPresentation(it.value());
        // 立即隐藏，避免 deleteLater 生效前的下一个绘制帧盖住新壁纸/过渡层
        it.value()->hide();
        it.value()->deleteLater();
    }
    m_videoWidgets.clear();
#endif
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)

Qt::AspectRatioMode BackgroundHelper::videoAspectRatioMode() const
{
    switch (m_wallpaperDisplayMethods) {
    case WallpaperDisplayMethods::IgnoreAspectRatio:
        return Qt::IgnoreAspectRatio;
    case WallpaperDisplayMethods::KeepAspectRatio:
    case WallpaperDisplayMethods::Center:
        return Qt::KeepAspectRatio;
    case WallpaperDisplayMethods::KeepAspectRatioByExpanding:
    case WallpaperDisplayMethods::BackgroundSpanned:
    default:
        // 跨屏的逐屏画布裁剪不适用于视频呈现控件，按单屏填充近似
        return Qt::KeepAspectRatioByExpanding;
    }
}

void BackgroundHelper::attachVideoWidget(QLabel *background)
{
    if (!m_videoPlayer || !background || m_videoWidgets.contains(background))
        return;

    auto *presentation = qobject_cast<VideoPresentationWidget *>(
        m_videoPlayer->createPresentation(background));
    if (!presentation)
        return;
    m_videoWidgets.insert(background, presentation);

    // 铺满背景窗口；lower() 置底——桌面图标层(X11下是背景窗口的子控件)
    // 与天气预报标签保持在视频之上
    presentation->setGeometry(0, 0, background->width(), background->height());
    presentation->lower();
    presentation->setVisible(background->isVisible());
}

void BackgroundHelper::detachVideoWidget(QLabel *background)
{
    if (VideoPresentationWidget *presentation = m_videoWidgets.take(background)) {
        m_videoPlayer->detachPresentation(presentation);
        presentation->deleteLater();
    }
}

#else

// Qt5 路径：逐帧绘制到各屏背景窗口
void BackgroundHelper::paintVideoFrame(const QImage &frame)
{
    if (frame.isNull() || !m_visible || m_dynamicWallpaper.isEmpty())
        return;

    for (auto it = backgroundMap.constBegin(); it != backgroundMap.constEnd(); ++it) {
        QScreen *s = it.key();
        QLabel *l = it.value();
        if (!s || !l)
            continue;

        const qreal pixelRatio = s->devicePixelRatio();
        const QSize logicalTargetSize = l->size().isEmpty()
            ? s->geometry().size() : l->size();
        const QSize targetPixelSize = pixelSize(logicalTargetSize, pixelRatio);
        if (targetPixelSize.isEmpty() || pixelRatio <= 0)
            continue;

        QImage img = frame;
        if (m_wallpaperDisplayMethods == WallpaperDisplayMethods::IgnoreAspectRatio) {
            // 拉伸
            img = img.scaled(targetPixelSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            l->setAlignment(Qt::AlignLeft);
        } else if (m_wallpaperDisplayMethods == WallpaperDisplayMethods::KeepAspectRatio
                   || m_wallpaperDisplayMethods == WallpaperDisplayMethods::Center) {
            // 适应居中/居中：不裁剪，QLabel 按对齐方式居中显示
            if (m_wallpaperDisplayMethods == WallpaperDisplayMethods::KeepAspectRatio) {
                img = img.scaled(targetPixelSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }
            l->setAlignment(Qt::AlignCenter);
        } else {
            // 适应屏幕(默认)/跨屏：铺满屏幕并居中裁剪
            img = img.scaled(targetPixelSize, Qt::KeepAspectRatioByExpanding,
                             Qt::SmoothTransformation);
            if (img.width() > targetPixelSize.width()
                    || img.height() > targetPixelSize.height()) {
                img = img.copy(QRect((img.width() - targetPixelSize.width()) / 2,
                        (img.height() - targetPixelSize.height()) / 2,
                        targetPixelSize.width(),
                        targetPixelSize.height()));
            }
            l->setAlignment(Qt::AlignLeft);
        }

        QPixmap pix = QPixmap::fromImage(img);
        pix.setDevicePixelRatio(pixelRatio);
        l->setPixmap(pix);
    }

    // 新视频首帧已经画到背景窗口，旧快照现在可以开始淡出
    if (m_fadeAwaitingVideoFrame)
        startFadeAnimations();
}

#endif
