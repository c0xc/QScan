/****************************************************************************
**
** Copyright (C) 2025 Philip Seeger (p@c0xc.net)
** This file is part of QScan.
**
** QScan is free software: you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation, either version 3 of the License, or
** (at your option) any later version.
**
** QScan is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with QScan. If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/

#include <QAbstractAnimation>
#include <QColor>
#include <QCoreApplication>
#include <QCursor>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QLinearGradient>
#include <QObject>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPoint>
#include <QPropertyAnimation>
#include <QRect>
#include <QScreen>
#include <QSize>
#include <QTimer>
#include <QWidget>
#include <QWindow>

#include "gui/startup_splash.hpp"

int
StartupSplash::splashMinVisibleMs()
{
    return 3000;
}

int
StartupSplash::splashFadeMs()
{
    return 550;
}

QSize
StartupSplash::splashSize()
{
    return QSize(720, 420);
}

QPixmap
StartupSplash::buildSplashPixmap()
{
    const QSize splash_size = splashSize();
    QPixmap splash(splash_size);
    splash.fill(Qt::transparent);

    QPainter painter(&splash);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    //Paper-like base and subtle scan-line texture
    QLinearGradient bg(0.0, 0.0, 0.0, static_cast<qreal>(splash_size.height()));
    bg.setColorAt(0.0, QColor(247, 244, 235));
    bg.setColorAt(1.0, QColor(233, 226, 210));
    painter.fillRect(splash.rect(), bg);

    painter.setPen(QPen(QColor(120, 112, 96, 22), 1));
    for (int y = 26; y < splash_size.height(); y += 12)
        painter.drawLine(0, y, splash_size.width(), y);

    painter.fillRect(QRect(0, splash_size.height() - 40, splash_size.width(), 40), QColor(141, 149, 155, 36));

    //Mascot and text composition
    const QPixmap mascot(QStringLiteral(":/icons/QScan_17719790191e44_1.png"));
    if (!mascot.isNull())
    {
        const QSize target_size(290, 290);
        const QPixmap scaled = mascot.scaled(target_size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        const QPoint top_left(56, 68);
        //Shadow keeps the mascot's alpha shape, so nothing shows in its
        //transparent parts
        QPixmap shadow(scaled.size());
        shadow.fill(Qt::transparent);
        QPainter shadow_painter(&shadow);
        shadow_painter.drawPixmap(0, 0, scaled);
        shadow_painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        shadow_painter.fillRect(shadow.rect(), QColor(0, 0, 0, 20));
        shadow_painter.end();
        painter.drawPixmap(top_left + QPoint(10, 12), shadow);
        painter.drawPixmap(top_left, scaled);
    }

    painter.setPen(QColor(68, 66, 60));
    QFont title_font(QStringLiteral("Inconsolata"), 30, QFont::Bold);
    painter.setFont(title_font);
    painter.drawText(QRect(355, 106, 325, 58), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("QScan"));

    painter.setPen(QColor(82, 79, 71, 200));
    QFont subtitle_font(QStringLiteral("Roboto"), 12);
    const QString subtitle = QObject::tr("Preparing scanner backends");
    const QRect subtitle_rect(357, 162, splash_size.width() - 357 - 24, 30);
    const int subtitle_width = QFontMetrics(subtitle_font).horizontalAdvance(subtitle);
    if (subtitle_width > subtitle_rect.width())
    {
        const qreal scale = static_cast<qreal>(subtitle_rect.width()) / subtitle_width;
        subtitle_font.setPointSizeF(qMax<qreal>(8.0, subtitle_font.pointSizeF() * scale));
    }
    painter.setFont(subtitle_font);
    painter.drawText(subtitle_rect, Qt::AlignLeft | Qt::AlignVCenter, subtitle);

    painter.setPen(QColor(40, 40, 40, 58));
    QFont watermark_font(QStringLiteral("Inconsolata"), 14, QFont::DemiBold);
    painter.setFont(watermark_font);
    painter.drawText(QRect(543, 320, 150, 30), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("c0xc"));

    painter.setPen(QColor(40, 40, 40, 42));
    QFont handle_font(QStringLiteral("Inconsolata"), 10);
    painter.setFont(handle_font);
    painter.drawText(QRect(527, 344, 166, 24), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("@PingIT"));

    return splash;
}

StartupSplash::StartupSplash()
    : m_splash(buildSplashPixmap(), Qt::SplashScreen | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
      m_is_fading(false)
{
}

void
StartupSplash::show()
{
    //Center on primary screen for initial placement
    QScreen *screen = QGuiApplication::primaryScreen();
    if (screen)
    {
        const QRect screen_geo = screen->availableGeometry();
        const QSize sz = splashSize();
        m_splash.move(screen_geo.center() - QPoint(sz.width() / 2, sz.height() / 2));
    }

    m_splash.showMessage(QObject::tr("Starting QScan..."), Qt::AlignBottom | Qt::AlignHCenter, QColor(76, 73, 65));
    m_splash.show();
    //Synchronous paint flush even without event loop running
    m_splash.repaint();
    //"When the window is not exposed, it is shown by the application but it
    //is still not showing in the windowing system, so the application should
    //minimize animations and other graphical activities."
    //https://doc.qt.io/qt-6/qwindow.html#isExposed
    //
    //Qt5 documents the same call with the same wording:
    //https://doc.qt.io/qt-5/qwindow.html#isExposed
    //Platforms without exposure notifications report the same value as visible().
    //Bounded, so a compositor that never exposes cannot hold up startup.
    const int expose_wait_ms = 250;
    QWindow *window = m_splash.windowHandle();
    QElapsedTimer expose_timer;
    expose_timer.start();
    while (window && !window->isExposed() && expose_timer.elapsed() < expose_wait_ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    //Minimum-visible time starts once the splash is on screen, not when asked
    m_visible_timer.start();
    QCoreApplication::processEvents();
}

void
StartupSplash::syncWithSelectorScreen(QWidget *selector_widget)
{
    if (!selector_widget)
        return;

    //Detect which screen the selector widget is on and move splash there
    QScreen *selector_screen = selector_widget->screen();
    if (!selector_screen)
        selector_screen = QGuiApplication::primaryScreen();

    if (selector_screen)
    {
        const QRect screen_geo = selector_screen->availableGeometry();
        const QSize sz = splashSize();
        m_splash.move(screen_geo.center() - QPoint(sz.width() / 2, sz.height() / 2));
        m_splash.repaint();
    }
}

void
StartupSplash::setMessage(const QString &message)
{
    if (!m_splash.isVisible())
        return;

    m_splash.showMessage(message, Qt::AlignBottom | Qt::AlignHCenter, QColor(76, 73, 65));
    QCoreApplication::processEvents();
}

void
StartupSplash::fadeOver(QWidget *owner)
{
    if (!owner)
        return;

    //Ensure the splash stays visible for a minimum startup duration
    int remaining_ms = splashMinVisibleMs() - static_cast<int>(m_visible_timer.elapsed());
    if (remaining_ms < 0)
        remaining_ms = 0;

    QTimer::singleShot(remaining_ms, owner, [this]()
    {
        startFade();
    });
}

void
StartupSplash::finishFade()
{
    if (!m_splash.isVisible())
        return;

    const int min_wait_ms = splashMinVisibleMs() - static_cast<int>(m_visible_timer.elapsed());
    if (min_wait_ms > 0)
    {
        QEventLoop wait_loop;
        QTimer::singleShot(min_wait_ms, &wait_loop, &QEventLoop::quit);
        wait_loop.exec();
    }

    startFade();
    QCoreApplication::processEvents();
}

void
StartupSplash::hide()
{
    m_splash.hide();
}

void
StartupSplash::startFade()
{
    if (!m_splash.isVisible())
        return;

    if (m_is_fading)
        return;

    m_is_fading = true;

    //Fade the splash while selector is already interactive underneath
    QPropertyAnimation *fade = new QPropertyAnimation(&m_splash, "windowOpacity", &m_splash);
    fade->setDuration(splashFadeMs());
    fade->setStartValue(1.0);
    fade->setEndValue(0.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(fade, &QPropertyAnimation::finished, &m_splash, [this]()
    {
        m_splash.hide();
        m_splash.setWindowOpacity(1.0);
        m_is_fading = false;
    });
    fade->start(QAbstractAnimation::DeleteWhenStopped);
}
