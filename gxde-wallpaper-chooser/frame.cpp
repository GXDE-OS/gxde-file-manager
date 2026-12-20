/*
 * Copyright (C) 2016 ~ 2018 Deepin Technology Co., Ltd.
 *               2016 ~ 2018 dragondjf
 *
 * Author:     dragondjf<dingjiangfeng@deepin.com>
 *
 * Maintainer: dragondjf<dingjiangfeng@deepin.com>
 *             zccrs<zhangjide@deepin.com>
 *             Tangtong<tangtong@deepin.com>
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

#include <QDir>

#include "frame.h"
#include "constants.h"
#include "wallpaperlist.h"
#include "wallpaperitem.h"
#include "dbus/deepin_wm.h"
#include "thumbnailmanager.h"
#include "appearance_interface.h"
#include "backgroundhelper.h"

#ifndef DISABLE_SCREENSAVER
#include "screensaver_interface.h"
#endif

#include <DThemeManager>
#include <dsegmentedcontrol.h>
#include <DWindowManagerHelper>
#include <dapplication.h>

#include "waylandutils.h"
#include "wallpaperutils.h"

#include <QApplication>
#include <QDirIterator>
#include <QScreen>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QUrl>
#include <QKeyEvent>
#include <QDebug>
#include <QPainter>
#include <QScrollBar>
#include <QSet>
#include <QScreen>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QMenu>

#define DESKTOP_BUTTON_ID "desktop"
#define LOCK_SCREEN_BUTTON_ID "lock-screen"
#define SCREENSAVER_BUTTON_ID "screensaver"

static void setGxdeLockWallpaperOverride(const QString &wallpaper) {
    if (wallpaper.isEmpty()) {
        return;
    }

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }

    QDBusConnectionInterface *dbus_interface = bus.interface();
    if (!dbus_interface)
        return;

    const QUrl url(wallpaper);
    const QString path = url.isLocalFile() ? url.toLocalFile() : wallpaper;
    if (!path.startsWith('/'))
        return;

    // gxde-lock 2.x 的 top.gxde.Lock 同时保存用户锁屏封面并转发 gxdm；
    // 仅当它不可用时回退旧 gxdm 的 top.gxde.DisplayManager。
    QString service;
    QString objectPath;
    QString iface;
    if (dbus_interface->isServiceRegistered(QStringLiteral("top.gxde.Lock")).value()) {
        service = QStringLiteral("top.gxde.Lock");
        objectPath = QStringLiteral("/top/gxde/Lock");
        iface = QStringLiteral("top.gxde.Lock");
    } else if (dbus_interface->isServiceRegistered(GxdeDisplayManagerServ).value()) {
        service = GxdeDisplayManagerServ;
        objectPath = GxdeDisplayManagerPath;
        iface = GxdeDisplayManagerIface;
    } else {
        return;
    }

    QDBusMessage call = QDBusMessage::createMethodCall(service,
        objectPath, iface,
        "SetLockWallpaperOverride");
    call << path;
    bus.call(call, QDBus::NoBlock);
}

static bool previewBackground()
{
    if (DWindowManagerHelper::instance()->windowManagerName() == DWindowManagerHelper::DeepinWM)
        return false;

    return DWindowManagerHelper::instance()->windowManagerName() == DWindowManagerHelper::KWinWM
            || !DWindowManagerHelper::instance()->hasBlurWindow();
}

Frame::Frame(QFrame *parent, QScreen *targetScreen)
    : DBlurEffectWidget(parent),
      m_wallpaperList(new WallpaperList(this)),
      m_closeButton(new DImageButton(":/images/close_round_normal.svg",
                                 ":/images/close_round_hover.svg",
                                 ":/images/close_round_press.svg", this)),
      m_dbusAppearance(new ComDeepinDaemonAppearanceInterface(AppearanceServ,
                                                              AppearancePath,
                                                              QDBusConnection::sessionBus(),
                                                              this)),
      m_mouseArea(new DRegionMonitor(this))
{
    // 截止到dtkwidget 2.0.10版本，在多个屏幕设置不同缩放比时
    // DRegionMonitor 计算的缩放后的坐标可能是错误的
    m_mouseArea->setCoordinateType(DRegionMonitor::Original);

    setFocusPolicy(Qt::StrongFocus);
    setWindowFlags(Qt::BypassWindowManagerHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_TranslucentBackground);
    if (DApplication::isWayland()) {
        setWindowFlag(Qt::FramelessWindowHint, 1);
    }

    setBlendMode(DBlurEffectWidget::BehindWindowBlend);
    setMaskColor(DBlurEffectWidget::DarkColor);

    m_gsettings = new QGSettings("com.deepin.dde.appearance", "", this);

    m_targetScreen = targetScreen ? targetScreen : qApp->primaryScreen();

    // 目标屏幕被拔掉后QScreen会被销毁，留着就是野指针，回落到主屏
    connect(qApp, &QGuiApplication::screenRemoved, this, [this](QScreen *screen) {
        if (m_targetScreen == screen)
            m_targetScreen = qApp->primaryScreen();
    });

    initUI();
    initSize();

    connect(m_mouseArea, &DRegionMonitor::buttonPress, [this](const QPoint &p, const int button){
        if (button == 4) {
            m_wallpaperList->prevPage();
        } else if (button == 5) {
            m_wallpaperList->nextPage();
        } else {
            qDebug() << "button pressed on blank area, quit.";

            qreal scale = devicePixelRatioF();
            const QRect sRect = this->windowHandle()->screen()->geometry();
            QRect nativeRect = geometry();

            // 获取窗口真实的geometry
            nativeRect.moveTopLeft((nativeRect.topLeft() - sRect.topLeft()) * scale + sRect.topLeft());
            nativeRect.setSize(nativeRect.size() * scale);

            if (!nativeRect.contains(p)) {
                hide();
            }
        }
    });

    m_closeButton->hide();
    connect(m_wallpaperList, &WallpaperList::mouseOverItemChanged,
            this, &Frame::handleNeedCloseButton);
    connect(m_wallpaperList, &WallpaperList::itemPressed,
            this, &Frame::onItemPressed);

    QTimer::singleShot(0, this, &Frame::initListView);
}

Frame::~Frame()
{

}

void Frame::show()
{
    if (previewBackground()) {
        if (m_dbusDeepinWM) {
            // 销毁不需要的资源
            m_dbusDeepinWM->deleteLater();
            m_dbusDeepinWM = nullptr;
        }

        if (!m_backgroundHelper) {
            m_backgroundHelper = new BackgroundHelper(true, this);
            // 防止壁纸设置窗口被背景窗口覆盖
            connect(m_backgroundHelper, &BackgroundHelper::backgroundAdded, this, &Frame::activateWindow);

            // 桌面正播放视频动态壁纸时, 预览层同步播放, 否则预览层
            // 会用静态壁纸把桌面上正在播放的动态壁纸盖住
            const QString currentDynamic = currentDynamicWallpaper();
            if (!currentDynamic.isEmpty())
                m_backgroundHelper->previewDynamicWallpaper(currentDynamic);
        }
    } else if (!m_dbusDeepinWM) {
        if (m_backgroundHelper) {
            // 销毁不需要的资源
            m_backgroundHelper->deleteLater();
            m_backgroundHelper = nullptr;
        }

        m_dbusDeepinWM = new DeepinWM(DeepinWMServ,
                                      DeepinWMPath,
                                      QDBusConnection::sessionBus(),
                                      this);
    }

    if (m_dbusDeepinWM)
        m_dbusDeepinWM->RequestHideWindows();

    // DRegionMonitor走com.deepin.api.XEventMonitor(X11专用)，Wayland下该服务不存在，
    // registerRegion()的RegisterFullScreen调用会阻塞到DBus默认25s超时(表现为选择器
    // 拉起要十几秒)。Wayland下点击外部关闭已由main.cpp的OutsideClickCloser接管，
    // 这里直接跳过注册。
    if (!WaylandUtils::isWaylandPlatform())
        m_mouseArea->registerRegion();
    auto actionList = m_wallpaperDisplayMethodChooserActionGroup->actions();
    BackgroundHelper* backgroundHelper = m_backgroundHelper
        ? m_backgroundHelper : BackgroundHelper::getDesktopInstance();
    if (backgroundHelper) {
        auto method = backgroundHelper->getWallpaperDisplayMethods();
        if (method >= 0 && actionList.count() > method) {
            actionList.at(method)->setChecked(true);
        }
    }
    DBlurEffectWidget::show();
}

void Frame::hide()
{
    emit aboutHide();

    DBlurEffectWidget::hide();
}

QString Frame::desktopBackground() const
{
    return m_desktopWallpaper;
}

QScreen *Frame::targetScreen() const
{
    return m_targetScreen ? m_targetScreen : qApp->primaryScreen();
}

void Frame::handleNeedCloseButton(QString path, QPoint pos)
{
    if (!path.isEmpty()) {
        m_closeButton->adjustSize();
        m_closeButton->move(pos.x() - 10, pos.y() - 10);
        m_closeButton->show();
        m_closeButton->disconnect();

        connect(m_closeButton, &DImageButton::clicked, this, [this, path] {
            if (WallpaperUtils::isVideoFile(path)) {
                // 视频动态壁纸不在Appearance守护进程的管辖内, 直接删文件;
                // 若删的正是桌面正在用的动态壁纸, 让面板一并停掉
                const QString localPath = WallpaperUtils::localPathOf(path);
                if (localPath == currentDynamicWallpaper()) {
                    QDBusInterface desktop("com.deepin.dde.desktop",
                                           "/com/deepin/dde/desktop",
                                           "com.deepin.dde.desktop",
                                           QDBusConnection::sessionBus());
                    if (desktop.isValid())
                        desktop.call("SetDynamicWallpaper", QString());
                }
                QFile::remove(localPath);
            } else {
                m_dbusAppearance->Delete("background", path);
            }
            m_wallpaperList->removeWallpaper(path);
            m_closeButton->hide();
        }, Qt::UniqueConnection);
    } else {
        m_closeButton->hide();
    }
}

void Frame::showEvent(QShowEvent * event)
{
#ifndef DISABLE_SCREENSAVER
    m_switchModeControl->adjustSize();
#endif

    activateWindow();

    QTimer::singleShot(1, this, &Frame::refreshList);

    DBlurEffectWidget::showEvent(event);
}

void Frame::hideEvent(QHideEvent *event)
{
    DBlurEffectWidget::hideEvent(event);

    if (m_dbusDeepinWM)
        m_dbusDeepinWM->CancelHideWindows();
    if (!WaylandUtils::isWaylandPlatform())
        m_mouseArea->unregisterRegion();

    if (m_mode == WallpaperMode) {
        QDBusConnectionInterface* dbus_interface =
            QDBusConnection::sessionBus().interface();
        const bool appearanceAvailable = dbus_interface
            && dbus_interface->isServiceRegistered(AppearanceServ).value();

        if (!m_desktopWallpaper.isEmpty()) {
            if (WallpaperUtils::isVideoFile(m_desktopWallpaper)) {
                // 视频动态壁纸: 不写background-uris/Appearance守护进程(那是
                // 静态壁纸语义), 走面板DBus提交(内部完成拷贝入库与持久化)
                commitDynamicWallpaper(m_desktopWallpaper);
            } else {
                QString wallpaper = m_desktopWallpaper;

                if (WaylandUtils::isWaylandPlatform()) {
                    wallpaper = QUrl::fromLocalFile(
                        WallpaperUtils::persistWallpaperToLibrary(m_desktopWallpaper))
                        .toString();
                }

                m_dbusAppearance->Set("background", wallpaper);

                // Also ensure GSettings
                Q_UNUSED(appearanceAvailable);
                if (m_gsettings) {
                    QStringList uris =
                        m_gsettings->get("backgroundUris").toStringList();
                    if (uris.isEmpty()) {
                        uris << wallpaper;
                    } else {
                        uris[0] = wallpaper;
                    }
                    m_gsettings->set("backgroundUris", uris);
                }
            }
        } else if (m_dbusDeepinWM) {
            m_dbusDeepinWM->SetTransientBackground("");
        }

        if (!m_lockWallpaper.isEmpty()) {
            QString wallpaper = m_lockWallpaper;
            if (WaylandUtils::isWaylandPlatform()) {
                wallpaper = WallpaperUtils::persistWallpaperToLibrary(m_lockWallpaper);
            }

            m_dbusAppearance->Set("greeterbackground", wallpaper);
            setGxdeLockWallpaperOverride(wallpaper);
        }

        ThumbnailManager *manager = ThumbnailManager::instance(devicePixelRatioF());
        manager->stop();
    }
#ifndef DISABLE_SCREENSAVER
    else if (m_mode == ScreenSaverMode) {
        m_dbusScreenSaver->Stop();
    }
#endif

    // 销毁资源
    if (m_dbusDeepinWM) {
        m_dbusDeepinWM->deleteLater();
        m_dbusDeepinWM = nullptr;
    }

    if (m_backgroundHelper) {
        m_backgroundHelper->deleteLater();
        m_backgroundHelper = nullptr;
    }

    emit done();
}

void Frame::keyPressEvent(QKeyEvent * event)
{
    if (event->key() == Qt::Key_Escape) {
        qDebug() << "escape key pressed, quit.";
        hide();
    }

    DBlurEffectWidget::keyPressEvent(event);
}

void Frame::paintEvent(QPaintEvent *event)
{
    DBlurEffectWidget::paintEvent(event);

    QPainter pa(this);

    pa.setCompositionMode(QPainter::CompositionMode_SourceOut);
    pa.setPen(QPen(QColor(255, 255, 255, 20), 1));
    pa.drawLine(QPoint(0, 0), QPoint(width(), 0));
}

bool Frame::event(QEvent *event)
{
#ifndef DISABLE_SCREENSAVER
    if (event->type() == QEvent::LayoutRequest
            || event->type() == QEvent::Resize) {
        adjustModeSwitcherPoint();
    }
#endif

    return DBlurEffectWidget::event(event);
}

#ifndef DISABLE_SCREENSAVER
void Frame::setMode(int mode)
{
    if (m_mode == mode)
        return;

    if (m_mode == ScreenSaverMode) {
        if (m_backgroundHelper) {
            m_backgroundHelper->setVisible(true);
            // 若列表里还挂着视频壁纸预览, 先停掉, 避免屏保预览底下还在播
            m_backgroundHelper->stopVideoPreview();
        }

        m_dbusScreenSaver->Stop();
    }

    m_mode = Mode(mode);

    reLayoutTools();
    refreshList();
}

void Frame::reLayoutTools()
{
    if (m_mode == ScreenSaverMode) {
        m_waitControlLabel->show();
        m_waitControl->show();
        m_lockScreenBox->show();
#ifndef DISABLE_WALLPAPER_CAROUSEL
        m_wallpaperCarouselCheckBox->hide();
        m_wallpaperCarouselControl->hide();
        m_wallpaperDisplayMethodChooser->hide();
        //m_wallpaperShowWeatherReport->hide();
        layout()->removeItem(m_wallpaperCarouselLayout);
        static_cast<QBoxLayout*>(layout())->insertLayout(0, m_toolLayout);
#endif
    } else {
        m_waitControlLabel->hide();
        m_waitControl->hide();
        m_lockScreenBox->hide();
#ifndef DISABLE_WALLPAPER_CAROUSEL
        m_wallpaperCarouselCheckBox->show();
        m_wallpaperCarouselControl->setVisible(m_wallpaperCarouselCheckBox->isChecked());
        m_wallpaperDisplayMethodChooser->show();
        //m_wallpaperShowWeatherReport->show();
        layout()->removeItem(m_toolLayout);
        static_cast<QBoxLayout*>(layout())->insertLayout(0, m_wallpaperCarouselLayout);
#endif
    }
}
#endif

#if !defined(DISABLE_SCREENSAVER) || !defined(DISABLE_WALLPAPER_CAROUSEL)
void Frame::adjustModeSwitcherPoint()
{
    // 调整模式切换控件的位置
    m_switchModeControl->adjustSize();

    // 自己计算宽度，当控件未显示时无法使用layout的sizeHint
    int tools_width = 0;

#ifndef DISABLE_SCREENSAVER
    {
        auto tools_layout_margins = m_toolLayout->contentsMargins();
        int width = m_waitControlLabel->sizeHint().width() +
                    m_waitControl->sizeHint().width() +
                    m_lockScreenBox->sizeHint().width();

        tools_width = tools_layout_margins.left() + width +
                      m_toolLayout->count() * m_toolLayout->spacing();
    }
#endif

#ifndef DISABLE_WALLPAPER_CAROUSEL
    {
        int width = m_wallpaperCarouselCheckBox->sizeHint().width() +
                    m_wallpaperCarouselControl->sizeHint().width() +
                    m_wallpaperCarouselLayout->contentsMargins().left() +
                    m_wallpaperCarouselControl->count() * m_wallpaperCarouselLayout->spacing() +
                    //m_wallpaperShowWeatherReport->sizeHint().width() +
                    m_wallpaperDisplayMethodChooser->sizeHint().width();


        if (width > tools_width) {
            tools_width = width;
        }
    }
#endif

    // 防止在低分辨率情况下切换控件和左边的工具栏重叠
    if (width() / 2 < tools_width) {
        m_switchModeControl->move(width() - m_switchModeControl->width() - 10,
                                  (m_wallpaperList->y() - m_switchModeControl->height()) / 2);
    } else {
        m_switchModeControl->move((width() - m_switchModeControl->width()) / 2,
                                  (m_wallpaperList->y() - m_switchModeControl->height()) / 2);
    }
}
#endif

static QString timeFormat(int second)
{
    quint8 s = second % 60;
    quint8 m = second / 60;
    quint8 h = m / 60;
    quint8 d = h / 24;

    m = m % 60;
    h = h % 24;

    QString time_string;

    if (d > 0) {
        time_string.append(QString::number(d)).append("d");
    }

    if (h > 0) {
        if (!time_string.isEmpty()) {
            time_string.append(' ');
        }

        time_string.append(QString::number(h)).append("h");
    }

    if (m > 0) {
        if (!time_string.isEmpty()) {
            time_string.append(' ');
        }

        time_string.append(QString::number(m)).append("m");
    }

    if (s > 0 || time_string.isEmpty()) {
        if (!time_string.isEmpty()) {
            time_string.append(' ');
        }

        time_string.append(QString::number(s)).append("s");
    }

    return time_string;
}

void Frame::initUI()
{
    QVBoxLayout *layout = new QVBoxLayout(this);

    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    DThemeManager::instance()->setTheme(this, "dark");

#ifndef DISABLE_WALLPAPER_CAROUSEL
    m_wallpaperCarouselLayout = new QHBoxLayout;
    m_wallpaperCarouselCheckBox = new QCheckBox(tr("Wallpaper Slideshow"), this);
    m_wallpaperCarouselCheckBox->setChecked(true);
    m_wallpaperCarouselControl = new DSegmentedControl(this);
    m_wallpaperDisplayMethodChooser = new QPushButton(tr("Display Mode"));
    m_wallpaperShowWeatherReport = new QCheckBox(tr("Show weather report"), this);
    m_wallpaperShowWeatherReport->setChecked(QFile::exists(QDir::homePath() + "/.config/GXDE/dde-file-manager/"));
    m_wallpaperShowWeatherReport->setVisible(false);

    QByteArrayList array_policy {"30", "60", "300", "600", "900", "1800", "3600", "login", "wakeup"};

    {
        const bool isWayland = WaylandUtils::isWaylandPlatform();
        const QString currentPolicy = isWayland
            ? m_gsettings->get("wallpaperSlideshow").toString()
            : m_dbusAppearance->wallpaperSlideShow();
        int current_policy_index = array_policy.indexOf(currentPolicy.toLatin1());

        // 当值不存在此列表时插入此值
        if (current_policy_index < 0) {
            const QString &policy = currentPolicy;

            if (!policy.isEmpty()) {
                array_policy.prepend(policy.toLatin1());
            } else {
                m_wallpaperCarouselCheckBox->setChecked(false);
            }

            current_policy_index = 0;
        }

        for (const QByteArray &time : array_policy) {
            int index = 0;

            if (time == "login") {
                index = m_wallpaperCarouselControl->addSegmented(tr("When login"));
            } else if (time == "wakeup") {
                index = m_wallpaperCarouselControl->addSegmented(tr("When wakeup"));
            } else {
                bool ok = false;
                int t = time.toInt(&ok);
                index = ok ? m_wallpaperCarouselControl->addSegmented(timeFormat(t)) : m_wallpaperCarouselControl->addSegmented(time);
            }

            m_wallpaperCarouselControl->at(index)->setMinimumWidth(40);
        }

        m_wallpaperCarouselControl->setCurrentIndex(current_policy_index);
        m_wallpaperCarouselControl->setVisible(m_wallpaperCarouselCheckBox->isChecked());
    }

    // 因为 QCombobox 的下拉框会超出壁纸选择 Widget 的范围导致被错误识别为点击空白地区导致退出
    // 于是使用 QMenu 自行实现类似效果以避免下拉框超出范围
    m_wallpaperDisplayMethodChooserActionGroup = new QActionGroup(this);
    QMenu *menu = new QMenu();
    menu->addAction(new QAction(tr("Keep Aspect Ratio By Expanding"), m_wallpaperDisplayMethodChooserActionGroup));
    menu->addAction(new QAction(tr("Ignore Aspect Ratio"), m_wallpaperDisplayMethodChooserActionGroup));
    menu->addAction(new QAction(tr("Keep Aspect Ratio"), m_wallpaperDisplayMethodChooserActionGroup));
    menu->addAction(new QAction(tr("Center"), m_wallpaperDisplayMethodChooserActionGroup));
    menu->addAction(new QAction(tr("Background Spanned"), m_wallpaperDisplayMethodChooserActionGroup));
    for (auto i: m_wallpaperDisplayMethodChooserActionGroup->actions()) {
        i->setCheckable(true);
    }

    m_wallpaperCarouselLayout->setSpacing(10);
    m_wallpaperCarouselLayout->setContentsMargins(20, 10, 20, 10);
    m_wallpaperCarouselLayout->addWidget(m_wallpaperCarouselCheckBox);
    m_wallpaperCarouselLayout->addWidget(m_wallpaperCarouselControl);
    m_wallpaperCarouselLayout->addWidget(m_wallpaperDisplayMethodChooser);
    m_wallpaperCarouselLayout->addWidget(m_wallpaperShowWeatherReport);
    m_wallpaperCarouselLayout->addStretch();


    layout->addLayout(m_wallpaperCarouselLayout);

    connect(m_wallpaperCarouselCheckBox, &QCheckBox::clicked, this, [this, array_policy] (bool checked) {
        m_wallpaperCarouselControl->setVisible(checked);

        QString policy;
        if (!checked) {
            policy.clear();
        } else if (m_wallpaperCarouselControl->currentIndex() >= 0) {
            policy = array_policy.at(m_wallpaperCarouselControl->currentIndex());
        }

        if (WaylandUtils::isWaylandPlatform())
            m_gsettings->set("wallpaperSlideshow", policy);
        else
            m_dbusAppearance->setWallpaperSlideShow(policy);
    });
    connect(m_wallpaperCarouselControl, &DSegmentedControl::currentChanged, this, [this, array_policy] (int index) {
        const QString policy = array_policy.at(index);
        if (WaylandUtils::isWaylandPlatform())
            m_gsettings->set("wallpaperSlideshow", policy);
        else
            m_dbusAppearance->setWallpaperSlideShow(policy);
    });
    connect(m_wallpaperDisplayMethodChooser, &QPushButton::clicked, this, [this, menu](){
        menu->exec(QPoint(QCursor::pos().x() - menu->sizeHint().width(),
                          QCursor::pos().y() + menu->sizeHint().height()));
    });
    connect(m_wallpaperDisplayMethodChooserActionGroup, &QActionGroup::triggered, this, [this](QAction *action){
        int index = m_wallpaperDisplayMethodChooserActionGroup->actions().indexOf(action);
        BackgroundHelper::WallpaperDisplayMethods choose = static_cast<BackgroundHelper::WallpaperDisplayMethods>(index);
        BackgroundHelper* backgroundHelper = m_backgroundHelper
            ? m_backgroundHelper : BackgroundHelper::getDesktopInstance();
        if (backgroundHelper)
            backgroundHelper->setWallpaperDisplayMethods(choose);
    });
    connect(m_wallpaperShowWeatherReport, &QCheckBox::clicked, this, [this] (bool checked) {
        QFile file(QDir::homePath() + "/.config/GXDE/dde-file-manager/weatherReport");
        if (!checked) {
            file.remove();
        }
        else {
            if (!QFile::exists(QDir::homePath() + "/.config/GXDE/dde-file-manager/")) {
                QDir dir(QDir::homePath() + "/.config/GXDE/dde-file-manager/");
                dir.mkpath(QDir::homePath() + "/.config/GXDE/dde-file-manager/");
            }
            file.open(QFile::WriteOnly);
            file.write("1");
            file.close();
        }
        BackgroundHelper* backgroundHelper = m_backgroundHelper
            ? m_backgroundHelper : BackgroundHelper::getDesktopInstance();
        if (backgroundHelper) {
            backgroundHelper->refreshBackground();
        }

        if (m_dbusDeepinWM) {
            m_dbusDeepinWM->SetTransientBackground(desktopBackground());
        }
    });
#endif

#ifndef DISABLE_SCREENSAVER
    m_toolLayout = new QHBoxLayout;

    m_waitControl = new DSegmentedControl(this);
    m_lockScreenBox = new QCheckBox(tr("Require a password on wakeup"), this);

    QVector<int> time_array {60, 300, 600, 900, 1800, 3600, 0};

    if (!m_dbusScreenSaver) {
        m_dbusScreenSaver = new ComDeepinScreenSaverInterface("com.deepin.ScreenSaver", "/com/deepin/ScreenSaver",
                                                              QDBusConnection::sessionBus(), this);
    }

    int current_wait_time_index = time_array.indexOf(m_dbusScreenSaver->linePowerScreenSaverTimeout());

    // 当值不存在此列表时插入此值
    if (current_wait_time_index < 0) {
        int timeout = m_dbusScreenSaver->linePowerScreenSaverTimeout();
        time_array.prepend(timeout);
        current_wait_time_index = 0;
    }

    for (const int time : time_array) {
        if (time > 0) {
            int index = m_waitControl->addSegmented(timeFormat(time));
            m_waitControl->at(index)->setMinimumWidth(40);
        }
    }

    m_waitControl->addSegmented(tr("Never"));
    m_waitControlLabel = new  QLabel(tr("Wait:"), this);
    m_waitControl->setCurrentIndex(current_wait_time_index);
    m_lockScreenBox->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_lockScreenBox->setChecked(m_dbusScreenSaver->lockScreenAtAwake());

    m_toolLayout->setSpacing(10);
    m_toolLayout->setContentsMargins(20, 10, 20, 10);
    m_toolLayout->addWidget(m_waitControlLabel);
    m_toolLayout->addWidget(m_waitControl);
    m_toolLayout->addSpacing(10);
    m_toolLayout->addWidget(m_lockScreenBox, 1, Qt::AlignLeft);

#ifdef DISABLE_WALLPAPER_CAROUSEL
    // 在布局中占位，保证布局的高度
    QWidget *fake_layout = new QWidget(this);

    fake_layout->setFixedHeight(m_waitControl->height());
    fake_layout->setWindowFlags(Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus);
    fake_layout->lower();
    m_toolLayout->addWidget(fake_layout);
#endif

    layout->addLayout(m_toolLayout);
    layout->addWidget(m_wallpaperList);

    //###(zccrs): 直接把switModeControl放到布局中始终无法在两种mos模式下都居中
    // 使用anchors使此控件居中
    m_switchModeControl = new DSegmentedControl(this);
    m_switchModeControl->addSegmented({tr("Wallpaper"), tr("Screensaver")});
    m_switchModeControl->at(0)->setMinimumWidth(40);
    m_switchModeControl->at(1)->setMinimumWidth(40);
    m_switchModeControl->setCurrentIndex(m_mode == WallpaperMode ? 0 : 1);

    connect(m_waitControl, &DSegmentedControl::currentChanged, this, [this, time_array] (int index) {
        m_dbusScreenSaver->setBatteryScreenSaverTimeout(time_array[index]);
        m_dbusScreenSaver->setLinePowerScreenSaverTimeout(time_array[index]);
    });

    connect(m_switchModeControl, &DSegmentedControl::currentChanged, this, &Frame::setMode);
    connect(m_lockScreenBox, &QCheckBox::toggled, m_dbusScreenSaver, &ComDeepinScreenSaverInterface::setLockScreenAtAwake);

    reLayoutTools();
#elif !defined(DISABLE_WALLPAPER_CAROUSEL)
    layout->addWidget(m_wallpaperList);
#endif

    layout->addStretch();
}

void Frame::initSize()
{
    QScreen *screen = m_targetScreen ? m_targetScreen : qApp->primaryScreen();
    if (!screen)
        return;

    const QRect primaryRect = screen->geometry();

#if defined(DISABLE_SCREENSAVER) && defined(DISABLE_WALLPAPER_CAROUSEL)
    setFixedSize(primaryRect.width(), FrameHeight);
#else
    setFixedSize(primaryRect.width(), FrameHeight + 35);
#endif
    qDebug() << "move befor: " << this->geometry() << m_wallpaperList->geometry();
    move(primaryRect.x(), primaryRect.y() + primaryRect.height() - height());
    qDebug() << "this move : " << this->geometry() << m_wallpaperList->geometry();
    m_wallpaperList->setFixedSize(primaryRect.width(), ListHeight);
    m_wallpaperList->move(0, (FrameHeight - ListHeight) / 2);
    qDebug() << "m_wallpaperList move: " << this->geometry() << m_wallpaperList->geometry();
}

void Frame::initListView()
{

}

QStringList Frame::localWallpaperPaths() const {
    QStringList result;
    QSet<QString> knownPaths;

    const auto appendFile = [&result, &knownPaths](const QString &pathOrUrl) {
        const QUrl url(pathOrUrl);
        const QString localPath = url.isLocalFile() ? url.toLocalFile() : pathOrUrl;
        const QFileInfo info(localPath);
        if (!info.isFile() || !info.isReadable())
            return;

        const QString canonicalPath = info.canonicalFilePath();
        if (canonicalPath.isEmpty() || knownPaths.contains(canonicalPath))
            return;

        knownPaths.insert(canonicalPath);
        result.append(QUrl::fromLocalFile(canonicalPath).toString());
    };

    if (m_gsettings) {
        const QStringList configured =
            m_gsettings->get("backgroundUris").toStringList()
            + m_gsettings->get("extraPictureUris").toStringList();
        for (const QString &path : configured)
            appendFile(path);
    }

    const QString genericData =
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    const QStringList roots {
        QStringLiteral("/usr/share/wallpapers"),
        QStringLiteral("/usr/local/share/wallpapers"),
        QStringLiteral("/usr/share/backgrounds"),
        QStringLiteral("/usr/local/share/backgrounds"),
        genericData + QStringLiteral("/wallpapers"),
        genericData + QStringLiteral("/backgrounds"),
        WallpaperUtils::wallpaperLibraryDir()
    };
    const QStringList filters {
        QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"),
        QStringLiteral("*.png"), QStringLiteral("*.bmp"),
        QStringLiteral("*.tiff"), QStringLiteral("*.tif"),
        QStringLiteral("*.gif")
    };

    QStringList scannedFiles;
    for (const QString &root : roots) {
        if (!QDir(root).exists())
            continue;

        QDirIterator it(root, filters, QDir::Files | QDir::Readable,
                        QDirIterator::Subdirectories);
        while (it.hasNext())
            scannedFiles.append(it.next());
    }
    scannedFiles.sort(Qt::CaseInsensitive);
    for (const QString &path : scannedFiles)
        appendFile(path);

    return result;
}

// 视频动态壁纸的本地扫描, 目录与localWallpaperPaths()一致
QStringList Frame::localVideoPaths() const {
    QStringList result;
    QSet<QString> knownPaths;

    const auto appendFile = [&result, &knownPaths](const QString &pathOrUrl) {
        const QUrl url(pathOrUrl);
        const QString localPath = url.isLocalFile() ? url.toLocalFile() : pathOrUrl;
        const QFileInfo info(localPath);
        if (!info.isFile() || !info.isReadable())
            return;

        const QString canonicalPath = info.canonicalFilePath();
        if (canonicalPath.isEmpty() || knownPaths.contains(canonicalPath))
            return;

        knownPaths.insert(canonicalPath);
        result.append(QUrl::fromLocalFile(canonicalPath).toString());
    };

    const QString genericData =
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    const QStringList roots {
        QStringLiteral("/usr/share/wallpapers"),
        QStringLiteral("/usr/local/share/wallpapers"),
        QStringLiteral("/usr/share/backgrounds"),
        QStringLiteral("/usr/local/share/backgrounds"),
        genericData + QStringLiteral("/wallpapers"),
        genericData + QStringLiteral("/backgrounds"),
        WallpaperUtils::wallpaperLibraryDir()
    };
    const QStringList filters {
        QStringLiteral("*.mp4"), QStringLiteral("*.mkv"), QStringLiteral("*.webm"),
        QStringLiteral("*.avi"), QStringLiteral("*.mov"), QStringLiteral("*.m4v"),
        QStringLiteral("*.mpg"), QStringLiteral("*.mpeg"), QStringLiteral("*.wmv"),
        QStringLiteral("*.flv"), QStringLiteral("*.ts"), QStringLiteral("*.3gp"),
        QStringLiteral("*.ogv")
    };

    QStringList scannedFiles;
    for (const QString &root : roots) {
        if (!QDir(root).exists())
            continue;

        QDirIterator it(root, filters, QDir::Files | QDir::Readable,
                        QDirIterator::Subdirectories);
        while (it.hasNext())
            scannedFiles.append(it.next());
    }
    scannedFiles.sort(Qt::CaseInsensitive);
    for (const QString &path : scannedFiles)
        appendFile(path);

    return result;
}

// 视频动态壁纸提交：优先走桌面面板DBus(面板内完成拷贝入库与持久化)，
// 面板不可用时写其恢复配置兜底, 面板下次启动会自动恢复播放
bool Frame::commitDynamicWallpaper(const QString &videoPath) const
{
    QDBusInterface desktop("com.deepin.dde.desktop", "/com/deepin/dde/desktop",
                           "com.deepin.dde.desktop", QDBusConnection::sessionBus());
    if (desktop.isValid()) {
        QDBusReply<bool> reply = desktop.call("SetDynamicWallpaper", videoPath);
        if (reply.isValid() && reply.value())
            return true;

        qWarning() << "(WallpaperChooser) SetDynamicWallpaper failed:"
                   << reply.error().message();
    } else {
        qWarning() << "(WallpaperChooser) com.deepin.dde.desktop is not available,"
                      " falling back to writing the restore config directly";
    }

    const QString persisted = WallpaperUtils::persistWallpaperToLibrary(
        WallpaperUtils::localPathOf(videoPath));
    const QString configDir = QDir::homePath() + "/.config/GXDE/dde-file-manager";
    if (!QDir().mkpath(configDir))
        return false;

    QFile file(configDir + "/dynamicWallpaper");
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;

    file.write(persisted.toUtf8());
    file.close();
    return true;
}

// 查询桌面当前生效的动态壁纸: 优先问面板, 兜底读面板的恢复配置
QString Frame::currentDynamicWallpaper() const
{
    QDBusInterface desktop("com.deepin.dde.desktop", "/com/deepin/dde/desktop",
                           "com.deepin.dde.desktop", QDBusConnection::sessionBus());
    if (desktop.isValid()) {
        QDBusReply<QString> reply = desktop.call("DynamicWallpaper");
        if (reply.isValid())
            return reply.value();
    }

    QFile file(QDir::homePath() + "/.config/GXDE/dde-file-manager/dynamicWallpaper");
    if (file.exists() && file.open(QIODevice::ReadOnly)) {
        const QString path = QString::fromUtf8(file.readAll()).trimmed();
        file.close();
        if (!path.isEmpty() && QFile::exists(path))
            return path;
    }

    return QString();
}

void Frame::populateWallpaperList(const QStringList &paths) {
    for (const QString &path : paths) {
        WallpaperItem *item = m_wallpaperList->addWallpaper(path);
        item->setData(item->getPath());
        item->setDeletable(m_deletableInfo.value(path));
        item->addButton(DESKTOP_BUTTON_ID, tr("Only desktop"));
        // 锁屏壁纸不支持视频
        if (!WallpaperUtils::isVideoFile(item->getPath()))
            item->addButton(LOCK_SCREEN_BUTTON_ID, tr("Only lock screen"));
        item->show();

        connect(item, &WallpaperItem::buttonClicked,
            this, &Frame::onItemButtonClicked);
    }

    m_wallpaperList->setFixedWidth(width());
    m_wallpaperList->updateItemThumb();
    m_wallpaperList->show();
}

void Frame::refreshList()
{
    m_wallpaperList->clear();

    if (m_mode == WallpaperMode) {
        // The Appearance daemon is an X11-era dependency.  In a Wayland
        // session it may own its D-Bus name without replying, making List()
        // wait for the default D-Bus timeout and leaving the chooser empty.
        if (WaylandUtils::isWaylandPlatform()) {
            const QStringList paths = localWallpaperPaths() + localVideoPaths();

            // daemon 的 List("background") 会对自定义壁纸标记 Deletable=true，
            // 选择器据此显示删除按钮。Wayland 下我们自行扫描，需要手动补上这个标记。
            m_deletableInfo.clear();
            for (const QString &path : paths) {
                m_deletableInfo[path] = WallpaperUtils::isInWallpaperLibrary(path);
            }

            populateWallpaperList(paths);
            return;
        }

        QDBusPendingCall call = m_dbusAppearance->List("background");
        QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(call, this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, call] {
            // 壁纸数组
            QStringList strings;

            if (call.isError()) {
                qWarning() << "failed to get all backgrounds: " << call.error().message();
                
                // 据我所知，Treeland下dde-session-daemon未运行/可能会崩溃 会导致壁纸获取的D-Bus不可用
                // 这时候使用备选方案：按dde-session-daemon中appearance/background.List()
                // 的逻辑直接扫描壁纸
                static const char* wallpaper_dirs[] = {
                    "/usr/share/wallpapers/deepin",
                    "/usr/share/wallpapers/gxde"
                };

                // 扫描如下拓展名的图像
                QStringList wallpaper_ext_name_filters;
                wallpaper_ext_name_filters << "*.jpg" << "*.jpeg" << "*.png"
                    << "*.bmp" << "*.tiff" << "*.tif" << "*.gif";

                // 从目标目录获取壁纸路径
                for (const char* current_dir_raw : wallpaper_dirs) {
                    QDir current_dir(current_dir_raw);
                    if (!current_dir.exists()) {
                        continue;
                    }

                    const QStringList files = current_dir.entryList(
                        wallpaper_ext_name_filters, QDir::Files);

                    for (const QString& file : files) {
                        strings << QUrl::fromLocalFile(
                            current_dir.absoluteFilePath(file)).toString();
                    }
                }
            } else {
                QDBusReply<QString> reply = call.reply();
                QString value = reply.value();
                strings = processListReply(value);
            }

            // 守护进程的List不含视频动态壁纸, 本地扫描补充(排在图片后面),
            // 并自行标记删除属性(守护进程不管视频文件)
            const QStringList videoPaths = localVideoPaths();
            qInfo() << "(WallpaperChooser) local video wallpapers:" << videoPaths;
            for (const QString &video : videoPaths)
                m_deletableInfo[video] = WallpaperUtils::isInWallpaperLibrary(video);
            strings += videoPaths;

            populateWallpaperList(strings);
        });
    }
#ifndef DISABLE_SCREENSAVER
    else if (m_mode == ScreenSaverMode) {
        if (!m_dbusScreenSaver) {
            m_dbusScreenSaver = new ComDeepinScreenSaverInterface("com.deepin.ScreenSaver", "/com/deepin/ScreenSaver",
                                                                  QDBusConnection::sessionBus(), this);
        }

        const QStringList &saver_name_list = m_dbusScreenSaver->allScreenSaver();

        for (const QString &name : saver_name_list) {
            const QString &cover_path = m_dbusScreenSaver->GetScreenSaverCover(name);

            WallpaperItem *item = m_wallpaperList->addWallpaper(cover_path);
            item->setData(name);
            item->setUseThumbnailManager(false);
            item->setDeletable(false);
            item->addButton(SCREENSAVER_BUTTON_ID, tr("Apply"));
            item->show();

            connect(item, &WallpaperItem::buttonClicked, this, &Frame::onItemButtonClicked);
        }

        m_wallpaperList->setFixedWidth(width());
        m_wallpaperList->updateItemThumb();
        m_wallpaperList->show();
    }
#endif
}

void Frame::onItemPressed(const QString &data)
{
    if (m_mode == WallpaperMode) {
        if (WallpaperUtils::isVideoFile(data)) {
            // 视频: deepin-wm的暂态壁纸只认图片, 视频预览统一走本地
            // 预览背景层(必要时懒创建), 不影响静态壁纸的提交流程
            if (!m_backgroundHelper) {
                m_backgroundHelper = new BackgroundHelper(true, this);
                // 防止壁纸设置窗口被背景窗口覆盖
                connect(m_backgroundHelper, &BackgroundHelper::backgroundAdded,
                        this, &Frame::activateWindow);
            }

            m_backgroundHelper->previewDynamicWallpaper(data);
            m_desktopWallpaper = data;
            // 锁屏壁纸不支持视频
            m_lockWallpaper.clear();
            return;
        }

        if (m_dbusDeepinWM)
            m_dbusDeepinWM->SetTransientBackground(data);

        if (m_backgroundHelper)
            m_backgroundHelper->setBackground(data);

        m_desktopWallpaper = data;
        m_lockWallpaper = data;
    }
#ifndef DISABLE_SCREENSAVER
    else if (m_mode == ScreenSaverMode) {
        // 防止壁纸背景盖住屏保预览窗口
        if (m_backgroundHelper) {
            m_backgroundHelper->setVisible(false);
        }

        m_dbusScreenSaver->Preview(data, 1);
    }
#endif
}

void Frame::onItemButtonClicked(const QString &buttonID)
{
    WallpaperItem *item = qobject_cast<WallpaperItem*>(sender());

    if (!item)
        return;

    if (buttonID == DESKTOP_BUTTON_ID) {
        m_lockWallpaper.clear();
    } else if (buttonID == LOCK_SCREEN_BUTTON_ID) {
        m_desktopWallpaper.clear();
    }
#ifndef DISABLE_SCREENSAVER
    else if (buttonID == SCREENSAVER_BUTTON_ID) {
        m_dbusScreenSaver->setCurrentScreenSaver(item->data());
    }
#endif

    hide();
}

QStringList Frame::processListReply(const QString &reply)
{
    QStringList result;

    QJsonDocument doc = QJsonDocument::fromJson(reply.toUtf8());
    if (doc.isArray()) {
        QJsonArray arr = doc.array();
        foreach (QJsonValue val, arr) {
            QJsonObject obj = val.toObject();
            QString id = obj["Id"].toString();
            result.append(id);
            m_deletableInfo[id] = obj["Deletable"].toBool();
        }
    }

    return result;
}
