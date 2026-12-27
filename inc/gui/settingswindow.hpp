/****************************************************************************
**
** Copyright (C) 2026 Philip Seeger (p@c0xc.net)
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
** along with QScan.  If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/

#ifndef GUI_SETTINGSWINDOW_HPP
#define GUI_SETTINGSWINDOW_HPP

#include <QDialog>

class QLabel;
class QRadioButton;
class QSpinBox;

class SettingsWindow : public QDialog
{
    Q_OBJECT

public:

    explicit
    SettingsWindow(QWidget *parent = 0);

private:

    struct Controls
    {
        QRadioButton *jpeg_radio;
        QRadioButton *lossless_radio;
        QLabel *quality_label;
        QSpinBox *quality_spin;
    };

    bool m_lossless_available;
    Controls m_controls{};

    void
    setupUi();

    void
    updatePdfControls();

    void
    restorePdfDefaults();

    void
    saveAndAccept();

};

#endif //GUI_SETTINGSWINDOW_HPP
