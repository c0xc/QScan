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

#ifndef GUI_STARTUP_SPLASH_HPP
#define GUI_STARTUP_SPLASH_HPP

#include <QElapsedTimer>
#include <QString>
#include <QSplashScreen>

class QWidget;

class StartupSplash
{

public:

    StartupSplash();

    void
    show();

    void
    setMessage(const QString &message);

    void
    fadeOver(QWidget *owner);

    void
    finishFade();

    void
    hide();

    void
    syncWithSelectorScreen(QWidget *selector_widget);

private:

    static int
    splashMinVisibleMs();

    static int
    splashFadeMs();

    static QSize
    splashSize();

    static QPixmap
    buildSplashPixmap();

    void
    startFade();

    QSplashScreen m_splash;
    QElapsedTimer m_visible_timer;
    bool m_is_fading;
};

#endif //GUI_STARTUP_SPLASH_HPP
