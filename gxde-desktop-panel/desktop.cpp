/**
 * Copyright (C) 2016 Deepin Technology Co., Ltd.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 **/

#include "desktop.h"

#include <QDebug>
#include <QApplication>
#include <QStandardPaths>
#include <QStyleOptionViewItem>
#include <QDir>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QProcess>
#include <QCursor>
#include <QScreen>
#include <QStringList>
#include <QFileInfo>
#include <QUrl>
#include <QGSettings>

#include <durl.h>
#include "view/canvasgridview.h"
#include "view/desktopitemdelegate.h"
#include "view/backgroundhelper.h"
#include "presenter/apppresenter.h"
#include "presenter/display.h"
#include "wallpaperutils.h"

#ifndef DISABLE_ZONE
#include "../gxde-zone/mainwindow.h"
#endif

#include "util/xcb/xcb.h"
#include "util/wayland/layershellhelper.h"
#include "util/wayland/backdroporigin.h"
#include "waylandutils.h"

#ifndef DISABLE_ZONE
using ZoneSettings = ZoneMainWindow;
#endif

class DesktopPrivate
{
public:
    CanvasGridView      screenFrame;
    BackgroundHelper *background = nullptr;

#ifndef DISABLE_ZONE
    ZoneSettings *zoneSettings { nullptr };
#endif
};

Desktop::Desktop()
    : d(new DesktopPrivate)
{
    d->background = new BackgroundHelper();

    connect(d->background, &BackgroundHelper::enableChanged, this, &Desktop::onBackgroundEnableChanged);
    connect(qGuiApp, &QGuiApplication::primaryScreenChanged, this, &Desktop::onBackgroundEnableChanged);
    connect(d->background, &BackgroundHelper::aboutDestoryBackground, this, [this] (QLabel *l) {
        if (l == d->screenFrame.parent()) {
            d->screenFrame.setParent(nullptr);
        }
    }, Qt::DirectConnection);
    // 任意控件改变位置都可能会引起主窗口被其它屏幕上的窗口所遮挡
    connect(d->background, &BackgroundHelper::backgroundGeometryChanged, this, &Desktop::onBackgroundGeometryChanged);

    // DBus 信号转发：动态壁纸变更通知
    connect(d->background, &BackgroundHelper::dynamicWallpaperChanged,
            this, &Desktop::DynamicWallpaperChanged);
    // DBus 信号转发：动态壁纸暂停状态变化
    connect(d->background, &BackgroundHelper::dynamicWallpaperPausedChanged,
            this, &Desktop::DynamicWallpaperPausedChanged);
    onBackgroundEnableChanged();
}

Desktop::~Desktop()
{

}

static void setWindowFlag(QWidget *w, Qt::WindowType flag, bool on)
{
#if QT_VERSION < QT_VERSION_CHECK(5, 9, 0)
    if (on) {
        w->setWindowFlags(w->windowFlags() | flag);
    } else {
        w->setWindowFlags(w->windowFlags() & ~flag);
    }
#else
    w->setWindowFlag(flag, on);
#endif
}
#include <QPainter>
void Desktop::onBackgroundEnableChanged()
{
    qInfo() << "Primary Screen:" << qApp->primaryScreen();
    qInfo() << "Background enabled:" << d->background->isEnabled();

    if (d->background->isEnabled()) {
        QLabel *background = d->background->backgroundForScreen(qApp->primaryScreen());
        d->screenFrame.itemDelegate()->setExpandedItemBackdropSource(background);
        d->screenFrame.itemDelegate()->setExpandedItemBackdropOriginProvider({});

        if (Wayland::LayerShellHelper::isWayland()) {
            d->screenFrame.itemDelegate()->setExpandedItemBackdropOriginProvider(
                [this, source = QPointer<QLabel>(background)] {
                    if (!source || !source->screen())
                        return QPoint();
                    const QRect output(source->screen()->geometry().topLeft(), source->size());
                    const QPoint fallback = source->mapFromGlobal(
                        d->screenFrame.mapToGlobal(QPoint()));
                    QRect available = source->screen()->availableGeometry();
                    if (available.size() != d->screenFrame.size())
                        available = Wayland::XwaylandWorkArea(source->screen()->name(), output);
                    const QPoint origin = Wayland::BackdropOrigin(output, d->screenFrame.size(),
                        available, fallback);
                    if (qEnvironmentVariableIsSet("GXDE_BLUR_TRACE"))
                        qInfo() << "Backdrop coordinates: output" << output
                                << "surface" << d->screenFrame.size()
                                << "workArea" << available << "origin" << origin
                                << "surfaceDpr" << d->screenFrame.devicePixelRatioF()
                                << "wallpaperDpr" << source->devicePixelRatioF();
                    return origin;
                });
            // So under Wayland, there are two steps:
            // One, wallpaper shall ignore the layershell exclusive zones, so
            // we ensure that wallpaper lays behind top-panel & dock.
            // Two, desktop icons shall respect exclusive zones, so that those
            // icons are not overflowing to panel & dock zones.
            // To do this we need to separete the wallpaper layer into two
            // components: one for wallpaper, and one for desktop icons.
            d->screenFrame.setParent(nullptr);
            d->screenFrame.QWidget::setGeometry(
                DesktopDisplay::instance()->primaryGeometry());
            Wayland::LayerShellHelper::setDesktopIconsRole(
                &d->screenFrame, qApp->primaryScreen(),
                QStringLiteral("dde-shell/desktop-icons"));

            // We must respect exclusive zones, and after that the mouse event
            // will be received by wallpaper layer. We forward them to icon layer.
            if (background && !background->property("_gxde_canvas_input_filter").toBool()) {
                background->installEventFilter(&d->screenFrame);
                background->setProperty("_gxde_canvas_input_filter", true);
            }
        } else {
            d->screenFrame.setAttribute(Qt::WA_NativeWindow, false);
            d->screenFrame.setParent(background);
            d->screenFrame.move(0, 0);
        }

        // 桌面图标区域也收到鼠标事件后会触发activateOnMousePress
        // 这会间接激活其父窗口，也就是壁纸，需要设置WA_ShowWithoutActivating
        d->screenFrame.setAttribute(Qt::WA_ShowWithoutActivating, true);
        d->screenFrame.show();

        // 防止复制模式下主屏窗口被遮挡
        // 目前只给X11用，Wayland下走layer-shell-qt5管理
        // 在Wayland上手动把界面提到前面会让壁纸层被提到其它程序窗口的前面
        if (!WaylandUtils::isWaylandSession()) {
            background->activateWindow();
            QMetaObject::invokeMethod(background, "raise", Qt::QueuedConnection);
        }

        // 隐藏完全重叠的窗口
        if (!WaylandUtils::isWaylandSession()) {
            for (QLabel *l : d->background->allBackgrounds()) {
                if (l != background) {
                    Xcb::XcbMisc::instance().set_window_transparent_input(l->winId(), true);
                    l->setVisible(!background->geometry().contains(l->geometry()));
                } else {
                    Xcb::XcbMisc::instance().set_window_transparent_input(l->winId(), false);
                    l->show();
                }
            }
        }
    } else {
        d->screenFrame.itemDelegate()->setExpandedItemBackdropSource(nullptr);
        d->screenFrame.setParent(nullptr);
        setWindowFlag(&d->screenFrame, Qt::FramelessWindowHint, true);
        d->screenFrame.QWidget::setGeometry(
            DesktopDisplay::instance()->primaryGeometry());

        // 无壁纸模式：screenFrame 自身作为 LayerBackground 窗口，
        // 需要阻止鼠标点击触发窗口激活，免得窗口被点击后被带到窗口前面
        d->screenFrame.setAttribute(Qt::WA_ShowWithoutActivating, true);
        if (Wayland::LayerShellHelper::isWayland()) {
            // Treelan的Wayland会话支持
            Wayland::LayerShellHelper::setDesktopIconsRole(
                &d->screenFrame, qApp->primaryScreen(),
                QStringLiteral("dde-shell/desktop-icons"));
        } else {
            // 传统X11会话支持
            Xcb::XcbMisc::instance().set_window_type(d->screenFrame.winId(), Xcb::XcbMisc::Desktop);
        }

        if (QWindow* window = d->screenFrame.windowHandle()) {
            window->setOpacity(0.99);
        }
        d->screenFrame.show();
    }
}

void Desktop::onBackgroundGeometryChanged(QWidget *l)
{
    QWidget *primaryBackground = d->screenFrame.parentWidget();

    if (!primaryBackground) {
        return;
    }

    qInfo() << "primaryBackground widget geometry: " << primaryBackground->geometry()
            << "changedBackground widget geometry:" << l->geometry();

    if (!WaylandUtils::isWaylandSession()) {
        // 仅在传统X11会话下允许主动把窗体raise到前面
        // 原因请阅读Desktop::onBackgroundEnableChanged()函数的注释
        primaryBackground->activateWindow();
        QMetaObject::invokeMethod(primaryBackground, "raise", Qt::QueuedConnection);
    }

    if (l != primaryBackground && primaryBackground->geometry().contains(l->geometry())) {
        l->hide();
    } else {
        l->show();
    }
}

void Desktop::loadData()
{
    Presenter::instance()->init();
}

void Desktop::loadView()
{
    d->screenFrame.initRootUrl();
}

void Desktop::showWallpaperSettings()
{
    // 选择器落在鼠标所在的屏幕上。本进程持有pointer focus, QCursor::pos()可信;
    // 选择器是新起的进程, 它自己问到的光标位置是原点, 所以必须由这里算好传过去。
    QScreen *cursorScreen = QGuiApplication::screenAt(QCursor::pos());
    if (!cursorScreen)
        cursorScreen = qApp->primaryScreen();

    QStringList args;
    if (cursorScreen)
        args << QStringLiteral("--screen") << cursorScreen->name();

    // X11 会把选择器(Frame)直接内嵌到本进程, 而 Frame 内部用
    // DRegionMonitor 监听全局鼠标点击来关闭自己。DRegionMonitor 会在本进程
    // 创建一个 com.deepin.api.XEventMonitor 的 D-Bus 代理, 关闭选择器、销毁
    // 该代理(QDBusAbstractInterface 析构)时, 在 X11 会话下会触发 __XEventMonitor
    // 析构崩溃, 连带使 gxde-desktop-panel 进程崩溃，该选择器能在 x11 使用，所以干脆就直接
    // 启动独立进程了，wayland 和 x11 用同个选择器，不再直接内嵌到进程里
    if (!QProcess::startDetached(QStringLiteral("/usr/bin/gxde-wallpaper-chooser"), args))
        qWarning() << "failed to launch /usr/bin/gxde-wallpaper-chooser";
}

#ifndef DISABLE_ZONE
void Desktop::showZoneSettings()
{
    if (d->zoneSettings) {
        d->zoneSettings->deleteLater();
        d->zoneSettings = nullptr;
    }

    d->zoneSettings = new ZoneSettings;
    connect(d->zoneSettings, &ZoneMainWindow::finished, this, [ = ] {
        d->zoneSettings->deleteLater();
        d->zoneSettings = nullptr;
    });

    d->zoneSettings->show();
    d->zoneSettings->grabKeyboard();
}
#endif

void Desktop::initDebugDBus(QDBusConnection &conn)
{
    if (!conn.registerObject(DesktopCanvasPath, &d->screenFrame,
                             QDBusConnection::ExportScriptableSlots)) {
        qDebug() << "registerObject Failed" << conn.lastError();
        exit(0x0004);
    }
}

CanvasGridView *Desktop::getView()
{
    return (&(d->screenFrame));
}

void Desktop::Show()
{
    d->screenFrame.show();
}

void Desktop::EnableBackground(bool v)
{
    if (d && d->background) {
        d->background->setEnabled(v);
        d->background->onWMChanged();
    }
}

bool Desktop::SetDynamicWallpaper(const QString &path)
{
    if (!d || !d->background) {
        return false;
    }

    return d->background->setDynamicWallpaper(path);
}

bool Desktop::SetDynamicWallpaperTransient(const QString &path)
{
    if (!d || !d->background) {
        return false;
    }

    // 非持久化接口：只引用原视频文件，不拷入 custom-wallpapers；
    // 供轮播/临时切换使用，手动设置仍走 SetDynamicWallpaper。
    return d->background->setDynamicWallpaperTransient(path);
}

QString Desktop::DynamicWallpaper() const
{
    return (d && d->background) ? d->background->dynamicWallpaperPath() : QString();
}

void Desktop::SetDynamicWallpaperPaused(bool paused)
{
    if (!d || !d->background) {
        return;
    }

    if (paused)
        d->background->pauseDynamicWallpaper();
    else
        d->background->resumeDynamicWallpaper();
}

bool Desktop::DynamicWallpaperPaused() const
{
    return (d && d->background) ? d->background->isDynamicWallpaperPaused() : false;
}

bool Desktop::DynamicWallpaperPlaying() const
{
    return (d && d->background) ? d->background->isDynamicWallpaperActive() : false;
}

bool Desktop::SetWallpaper(const QString &path)
{
    QString localPath = path.startsWith("file:") ? QUrl(path).toLocalFile() : path;
    localPath = localPath.trimmed();
    if (localPath.isEmpty() || !QFileInfo(localPath).isFile()) {
        qWarning() << "(Desktop Panel) SetWallpaper: not a file:" << path;
        return false;
    }

    // 记录手动设置的原始路径标记（供轮播插件方案 A 自动加入分类/文件夹/软链接）：
    // 必须在 persist 前记录，避免变成 custom-wallpapers 库内路径；大文件分支同样记录。
    WallpaperUtils::recordManualWallpaperSource(localPath, QStringLiteral("image"));

    // 与 gxde-wallpaper-chooser 的提交逻辑保持一致：
    // 拷入壁纸库(避免移动设备拔出后失效)，再同时写 Appearance 守护进程与 GSettings
    const QString persisted = WallpaperUtils::persistWallpaperToLibrary(localPath);

    // >=100 MiB 的大文件不复制，也不走 deepin-daemon Appearance.Set
    // （旧版 daemon 的 Prepare 仍会把它拷入 custom-wallpapers）：直接复用
    // transient 的静态应用逻辑（停用动态壁纸、写 background-uris[0]、
    // 尽力同步 WM 并立即刷新面板），语义等同 transient——只引用原文件，
    // 不承诺源文件移动/删除后仍有效。小文件仍走下方持久化流程。
    if (QFileInfo(persisted).size() >= WallpaperUtils::wallpaperLibraryCopyLimitBytes) {
        if (!d || !d->background) {
            qWarning() << "(Desktop Panel) SetWallpaper: background helper unavailable for large file:" << localPath;
            return false;
        }
        const bool ok = d->background->setWallpaperTransient(persisted);
        qInfo() << "(Desktop Panel) SetWallpaper large file (>=100 MiB) applied via transient path"
                << "(no copy, no daemon Set):" << persisted << ok;
        return ok;
    }

    const QString uri = QUrl::fromLocalFile(persisted).toString();

    bool daemonOk = false;
    QDBusInterface appearance("com.deepin.daemon.Appearance",
                              "/com/deepin/daemon/Appearance",
                              "com.deepin.daemon.Appearance",
                              QDBusConnection::sessionBus());
    if (appearance.isValid()) {
        QDBusMessage reply = appearance.call("Set", "background", uri);
        daemonOk = (reply.type() == QDBusMessage::ReplyMessage);
        if (!daemonOk)
            qWarning() << "(Desktop Panel) Appearance.Set failed:" << reply.errorMessage();
    }

    // GSettings 兜底；面板监听 backgroundUris 变化会立即刷新壁纸，
    // 设置新的静态壁纸同时也会自动停用动态壁纸
    bool gsettingsOk = false;
    if (QGSettings::isSchemaInstalled("com.deepin.dde.appearance")) {
        QGSettings gsettings("com.deepin.dde.appearance", "");
        QStringList uris = gsettings.get("backgroundUris").toStringList();
        if (uris.isEmpty())
            uris << uri;
        else
            uris[0] = uri;
        gsettings.set("backgroundUris", uris);
        gsettingsOk = true;
        qInfo() << "(Desktop Panel) SetWallpaper gsettings written:" << uri;
    } else {
        qWarning() << "(Desktop Panel) SetWallpaper: schema com.deepin.dde.appearance not installed";
    }

    if (!daemonOk && !gsettingsOk)
        qWarning() << "(Desktop Panel) SetWallpaper failed: neither Appearance daemon nor GSettings is available";
    else
        qInfo() << "(Desktop Panel) SetWallpaper done, daemon:" << daemonOk << "gsettings:" << gsettingsOk;

    if ((daemonOk || gsettingsOk) && WallpaperUtils::isInWallpaperLibrary(persisted)) {
        // 持久化新静态壁纸后按统一保留策略清理 custom-wallpapers
        // （保留当前引用与最近 10 个受管理媒体文件；失败只告警不阻断）；
        // 大文件（>=100 MiB）或系统壁纸不拷入库，直接引用原文件，不触发清理
        WallpaperUtils::pruneWallpaperLibrary(QStringList() << persisted);
    }

    return daemonOk || gsettingsOk;
}

bool Desktop::SetWallpaperTransient(const QString &path)
{
    if (!d || !d->background) {
        return false;
    }

    // 非持久化接口：只引用原图片文件，不拷入 custom-wallpapers，
    // 不调用 deepin-daemon Appearance.Set；供轮播/临时切换使用，
    // 手动设置仍走 SetWallpaper。
    return d->background->setWallpaperTransient(path);
}
