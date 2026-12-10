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
** along with QScan. If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/

#ifndef GUI_MOBILE_WINDOW_UI_HPP
#define GUI_MOBILE_WINDOW_UI_HPP

#include <QElapsedTimer>
#include <QFrame>
#include <QImage>
#include <QString>

class QColor;
class QLabel;
class QPushButton;
class MobileSource;
class ScanSource;

class MobileSessionWidget : public QFrame
{
    Q_OBJECT

public:

    //Returns 0 when source is not a mobile source
    static MobileSessionWidget *
    create(ScanSource *source, QWidget *parent = 0);

    MobileSessionWidget(MobileSource *source, QWidget *parent = 0);

    //Update the card from the current session state
    void
    refresh();

    //Status line for the main window
    QString
    statusText() const;

    //False while account/session is not ready for scanning
    bool
    readyToScan() const;

signals:

    void
    stateChanged();

private slots:

    //Latest frame from the mobile preview stream
    void
    onPreviewFrameReady(const QImage &image);

    //Starts a session for the source and refreshes the panel.
    void
    onPairClicked();

    //Renders the outcome of the pairing request started by onPairClicked
    void
    onSessionCreateFinished(bool ok);

private:

    //Compact still-image presentation in the mobile status widget
    static constexpr int THUMBNAIL_SIDE = 180;
    static constexpr int THUMBNAIL_REFRESH_MS = 3000;

    //faultStatusLine(code) -> QString
    //Short panel text for service fault code
    static QString
    faultStatusLine(const QString &code);

    //Placeholder shown when the server sent no QR code
    static QPixmap
    qrErrorPixmap();

    //Neutral frame while no image exists yet and nothing failed
    static QPixmap
    qrPlaceholderPixmap();

    //Neutral dashed frame while the service is temporarily unavailable
    static QPixmap
    qrBusyPixmap();

    //Draws the frame at THUMBNAIL_SIDE, optionally with the error cross
    static QPixmap
    framePixmap(const QColor &edge, bool crossed);

    MobileSource *m_source;
    QLabel *m_qr_label;
    QLabel *m_status_label;
    QPushButton *m_pair_button;
    QImage m_camera_frame;
    QElapsedTimer m_thumbnail_timer;
};

#endif //GUI_MOBILE_WINDOW_UI_HPP
