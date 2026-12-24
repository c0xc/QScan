/****************************************************************************
**
** Copyright (C) 2026 Philip Seeger (philip@c0xc.net)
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

#ifndef GUI_IMAGEVIEWWIDGET_HPP
#define GUI_IMAGEVIEWWIDGET_HPP

#include <QWidget>

#include "image/scan_image.hpp"

//class QCheckBox;
class QGraphicsView;
class QPushButton;

QString
imageDecodeErrorText(ScanImage::DecodeStatus status, const QString &path);

//Empty when image has no ICC profile
QString
imageColorProfileText(const ScanImage &image);

class ImageViewWidget : public QWidget
{
    Q_OBJECT

public:

    ImageViewWidget(const ScanImage &image,
                    const QString &title,
                    QWidget *parent = nullptr);

    //Empty hides the action button
    void
    setActionText(const QString &text);

signals:

    void
    actionRequested();

private:

    void
    updateDisplay();

    ScanImage m_image;
    QGraphicsView *m_view;
    //QCheckBox *m_color_managed;
    QPushButton *m_action_button;

};

#endif //GUI_IMAGEVIEWWIDGET_HPP
