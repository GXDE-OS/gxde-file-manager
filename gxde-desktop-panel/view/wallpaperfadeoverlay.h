/*
 * Copyright (C) 2026 GXDE Project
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
#ifndef WALLPAPERFADEOVERLAY_H
#define WALLPAPERFADEOVERLAY_H

#include <QPainter>
#include <QEasingCurve>
#include <QPixmap>
#include <QVariantAnimation>
#include <QWidget>

/**
 * @brief 壁纸交叉淡化的旧画面快照覆盖层
 *
 * 作为背景窗口的子控件铺满整屏，只绘制一份旧壁纸快照并按不透明度淡出。
 * 新壁纸（静态 QLabel 内容或视频呈现控件）始终绘制在它下面，因此
 * 视频切视频时不需要同时保留两个解码器。
 *
 * 该控件不拦截输入（WA_TransparentForMouseEvents），并由 BackgroundHelper
 * 把它压低到桌面图标、天气标签之下、视频呈现控件之上。
 *
 * 无 Q_OBJECT：内部只使用 QVariantAnimation 的 lambda 连接，避免给仅按
 * .cpp 方式编译本功能的其他构建（如壁纸选择器）增加 moc/构建配置负担。
 */
class WallpaperFadeOverlay : public QWidget
{
public:
    explicit WallpaperFadeOverlay(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAttribute(Qt::WA_TranslucentBackground, true);
        setFocusPolicy(Qt::NoFocus);
        setAutoFillBackground(false);
    }

    ~WallpaperFadeOverlay() override = default;

    void setSnapshot(const QPixmap &snapshot)
    {
        m_snapshot = snapshot;
        m_opacity = 1.0;
        update();
    }

    void startFade(int durationMs)
    {
        const QPixmap snapshot = m_snapshot;
        stopAnimation();
        m_snapshot = snapshot;
        if (m_snapshot.isNull())
            return;

        m_opacity = 1.0;
        auto *animation = new QVariantAnimation(this);
        animation->setDuration(qMax(1, durationMs));
        animation->setStartValue(1.0);
        animation->setEndValue(0.0);
        animation->setEasingCurve(QEasingCurve::OutCubic);
        connect(animation, &QVariantAnimation::valueChanged, this,
                [this](const QVariant &value) {
            m_opacity = value.toReal();
            update();
        });
        connect(animation, &QVariantAnimation::finished, this,
                [this, animation]() {
            m_opacity = 0.0;
            m_snapshot = QPixmap();
            hide();
            animation->deleteLater();
            if (m_animation == animation)
                m_animation = nullptr;
        });
        m_animation = animation;
        animation->start();
        update();
    }

    void stopAnimation()
    {
        if (m_animation) {
            m_animation->disconnect(this);
            m_animation->stop();
            m_animation->deleteLater();
            m_animation = nullptr;
        }
        m_opacity = 0.0;
        m_snapshot = QPixmap();
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event)
        if (m_snapshot.isNull() || m_opacity <= 0.0)
            return;

        QPainter painter(this);
        // 先清为透明（WA_NoSystemBackground 不会自动清底），避免居中/适应模式
        // 快照四周的透明区域在逐帧淡化时残留旧像素
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(rect(), Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setOpacity(m_opacity);
        const qreal dpr = m_snapshot.devicePixelRatio() > 0
            ? m_snapshot.devicePixelRatio() : 1.0;
        const QSize logicalSize(qRound(m_snapshot.width() / dpr),
                                qRound(m_snapshot.height() / dpr));
        if (logicalSize == size()) {
            painter.drawPixmap(0, 0, m_snapshot);
        } else {
            painter.drawPixmap(rect(), m_snapshot,
                               QRect(QPoint(0, 0), m_snapshot.size()));
        }
    }

private:
    QPixmap m_snapshot;
    QVariantAnimation *m_animation = nullptr;
    qreal m_opacity = 1.0;
};

#endif // WALLPAPERFADEOVERLAY_H
