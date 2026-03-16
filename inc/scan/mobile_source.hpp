/****************************************************************************
**
** Copyright (C) 2025 Philip Seeger (philip@c0xc.net)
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

#ifndef SCAN_MOBILE_SOURCE_HPP
#define SCAN_MOBILE_SOURCE_HPP

#include <QDateTime>
#include <QTimer>

#include "scan/scan_source.hpp"
#include "scan/scan_device_info.hpp"

class MobileSource : public ScanSource
{
    Q_OBJECT

public:

    struct SessionInfo
    {
        QString session_id;
        QString session_token;
        QString mobile_join_url;
        QString qr_payload;
        QDateTime expires_at;
        bool mobile_connected;

        SessionInfo()
            : mobile_connected(false)
        {
        }

        bool
        isValid() const
        {
            return !session_id.trimmed().isEmpty() && !session_token.trimmed().isEmpty();
        }
    };

    static QList<ScanDeviceInfo>
    enumerateDevices();

    MobileSource(const QString &device_identifier,
                 const QString &device_description,
                 QObject *parent = 0);

    ~MobileSource() override;

    ScanCapabilities
    capabilities() const override;

    QString
    deviceName() const override;

    QString
    deviceDescription() const override;

    bool
    initialize() override;

    bool
    startScan(const ScanParameters &params) override;

    void
    cancelScan() override;

    bool
    isScanning() const override;

    bool
    isOpen() const override;

    bool
    startPreview() override;

    void
    stopPreview() override;

    bool
    isPreviewActive() const override;

    QString
    backendUrl() const;

    QString
    clientUuid() const;

    SessionInfo
    sessionInfo() const;

    bool
    hasActiveSession() const;

    void
    setSessionInfo(const SessionInfo &session_info);

    void
    clearSessionInfo();

    bool
    isHeartbeatActive() const;

private slots:

    void
    onHeartbeatTimer();

private:

    void
    ensureClientUuid();

    void
    updateHeartbeatState();

    static SessionInfo s_shared_session_info;
    static QString s_shared_client_uuid;

    QString m_device_identifier;
    QString m_device_description;
    ScanCapabilities m_capabilities;
    bool m_is_scanning;
    bool m_is_initialized;
    bool m_live_preview_active;
    bool m_heartbeat_active;

    QTimer *m_heartbeat_timer;

    QString m_backend_url;

};

#endif //SCAN_MOBILE_SOURCE_HPP
