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

#include "gui/mobile_window_ui.hpp"

#include <QFont>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

#include <QColor>

#include "scan/mobile_source.hpp"

QString
MobileSessionWidget::faultStatusLine(const QString &code)
{
    if (code == QLatin1String("ACCOUNT_LOCKED"))
        return MobileSessionWidget::tr("Account locked");
    if (code == QLatin1String("SERVICE_UNREACHABLE"))
        return MobileSessionWidget::tr("Mobile scanning unreachable");
    if (code == QLatin1String("SERVICE_TIMEOUT"))
        return MobileSessionWidget::tr("Mobile scanning not responding");
    return MobileSessionWidget::tr("Pairing failed");
}

QPixmap
MobileSessionWidget::qrErrorPixmap()
{
    return framePixmap(QColor(192, 32, 32), true);
}

QPixmap
MobileSessionWidget::qrPlaceholderPixmap()
{
    return framePixmap(QColor(150, 150, 150), false);
}

QPixmap
MobileSessionWidget::qrBusyPixmap()
{
    QPixmap pixmap(THUMBNAIL_SIDE, THUMBNAIL_SIDE);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor(160, 110, 30), 3, Qt::DashLine));
    painter.drawRoundedRect(4, 4, THUMBNAIL_SIDE - 9, THUMBNAIL_SIDE - 9, 10, 10);
    return pixmap;
}

QPixmap
MobileSessionWidget::framePixmap(const QColor &edge, bool crossed)
{
    QPixmap pixmap(THUMBNAIL_SIDE, THUMBNAIL_SIDE);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(edge, 3));
    painter.drawRect(2, 2, THUMBNAIL_SIDE - 5, THUMBNAIL_SIDE - 5);
    if (crossed)
    {
        painter.drawLine(2, 2, THUMBNAIL_SIDE - 3, THUMBNAIL_SIDE - 3);
        painter.drawLine(THUMBNAIL_SIDE - 3, 2, 2, THUMBNAIL_SIDE - 3);
    }

    return pixmap;
}

MobileSessionWidget *
MobileSessionWidget::create(ScanSource *source, QWidget *parent)
{
    MobileSource *mobile = qobject_cast<MobileSource*>(source);
    if (!mobile)
        return 0;

    return new MobileSessionWidget(mobile, parent);
}

MobileSessionWidget::MobileSessionWidget(MobileSource *source, QWidget *parent)
             : QFrame(parent),
               m_source(source),
               m_qr_label(0),
               m_status_label(0),
               m_pair_button(0)
{
    setFrameShape(QFrame::StyledPanel);

    QVBoxLayout *layout = new QVBoxLayout(this);

    QLabel *title = new QLabel(tr("Mobile camera"), this);
    QFont title_font = title->font();
    title_font.setBold(true);
    title->setFont(title_font);
    layout->addWidget(title);

    m_qr_label = new QLabel(this);
    m_qr_label->setAlignment(Qt::AlignCenter);
    m_qr_label->setMinimumSize(THUMBNAIL_SIDE, THUMBNAIL_SIDE);
    layout->addWidget(m_qr_label);

    m_status_label = new QLabel(this);
    m_status_label->setWordWrap(true);
    m_status_label->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_status_label);

    m_pair_button = new QPushButton(tr("Pair"), this);
    layout->addWidget(m_pair_button);
    connect(m_pair_button, &QPushButton::clicked,
            this, &MobileSessionWidget::onPairClicked);

    connect(m_source, &MobileSource::accountStateChanged,
            this, &MobileSessionWidget::refresh);
    connect(m_source, &MobileSource::sessionStateChanged,
            this, &MobileSessionWidget::refresh);
    connect(m_source, &ScanSource::previewFrameReady,
            this, &MobileSessionWidget::onPreviewFrameReady);

    refresh();
    onPairClicked();
}

void
MobileSessionWidget::refresh()
{
    const MobileSource::SessionInfo session = m_source->sessionInfo();

    if (m_source->isTemporarilyUnavailable())
    {
        m_camera_frame = QImage();
        m_qr_label->setText(QString());
        m_qr_label->setPixmap(qrBusyPixmap());
        m_status_label->setText(session.isValid()
            ? tr("Temporarily unavailable.\nRetrying automatically.")
            : tr("Temporarily unavailable.\nTry again shortly."));
        m_status_label->setStyleSheet(QStringLiteral("color:#a06000; font-weight:bold;"));
        m_pair_button->setVisible(!session.isValid());
        m_pair_button->setEnabled(true);
        emit stateChanged();
        return;
    }

    if (!session.isValid())
    {
        m_camera_frame = QImage();
        m_qr_label->setText(QString());
        m_status_label->setStyleSheet(QString());

        //Kept while a pairing attempt is in flight, replaced by a fault once
        //one is reported
        const QString fault_code = m_source->lastFaultCode().trimmed();
        m_qr_label->setPixmap(fault_code.isEmpty()
            ? qrPlaceholderPixmap()
            : qrErrorPixmap());
        if (!fault_code.isEmpty())
            m_status_label->setText(faultStatusLine(fault_code));

        m_pair_button->show();
        emit stateChanged();
        return;
    }

    m_pair_button->hide();

    if (m_source->isMobileConnected())
    {
        m_qr_label->setText(QString());
        if (m_camera_frame.isNull())
            m_qr_label->setPixmap(qrPlaceholderPixmap());
        else
            m_qr_label->setPixmap(QPixmap::fromImage(m_camera_frame).scaled(
                THUMBNAIL_SIDE, THUMBNAIL_SIDE,
                Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
    else
    {
        m_camera_frame = QImage();
        m_thumbnail_timer.invalidate();
        const QImage qr = m_source->qrCodeImage();
        m_qr_label->setText(QString());
        m_qr_label->setPixmap(qr.isNull()
            ? qrErrorPixmap()
            : QPixmap::fromImage(qr).scaled(
                  THUMBNAIL_SIDE, THUMBNAIL_SIDE,
                  Qt::KeepAspectRatio, Qt::FastTransformation));
    }

    m_status_label->setText(statusText());
    m_status_label->setStyleSheet(session.mobile_connected
        ? QStringLiteral("color: #2e7d32; font-weight: bold;")
        : QString());

    emit stateChanged();
}

void
MobileSessionWidget::onPreviewFrameReady(const QImage &image)
{
    if (image.isNull() || !m_source->isMobileConnected())
        return;

    if (m_source->isTemporarilyUnavailable())
        return;

    if (m_thumbnail_timer.isValid()
        && m_thumbnail_timer.elapsed() < THUMBNAIL_REFRESH_MS)
        return;

    m_thumbnail_timer.restart();
    m_camera_frame = image;
    m_qr_label->setText(QString());
    m_qr_label->setPixmap(QPixmap::fromImage(image).scaled(
        THUMBNAIL_SIDE, THUMBNAIL_SIDE,
        Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

QString
MobileSessionWidget::statusText() const
{
    const MobileSource::SessionInfo session = m_source->sessionInfo();
    if (!session.isValid())
        return tr("Phone not paired");

    if (!m_source->isServiceReachable())
        return tr("Mobile scanning unavailable");

    if (session.mobile_connected)
        return tr("Phone connected");

    return tr("Waiting for phone");
}

void
MobileSessionWidget::onPairClicked()
{
    if (!m_pair_button->isEnabled())
        return;

    m_pair_button->setEnabled(false);
    m_status_label->setText(tr("Connecting..."));

    QPointer<MobileSessionWidget> self(this);
    m_source->createSession([self](bool ok)
    {
        if (self)
            self->onSessionCreateFinished(ok);
    });
}

void
MobileSessionWidget::onSessionCreateFinished(bool ok)
{
    refresh();

    if (!ok && !m_source->isTemporarilyUnavailable())
    {
        const QString message = m_source->lastFaultMessage().trimmed();
        m_status_label->setText(message.isEmpty() ? tr("Pairing failed") : message);
    }

    m_pair_button->setEnabled(true);
}

bool
MobileSessionWidget::readyToScan() const
{
    return m_source->isAvailableForScan();
}
