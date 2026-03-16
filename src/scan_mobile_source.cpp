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

#include "scan/mobile_source.hpp"
#include "core/classlogger.hpp"
#include "core/profilesettings.hpp"

#include <QUuid>

MobileSource::SessionInfo MobileSource::s_shared_session_info;
QString MobileSource::s_shared_client_uuid;

MobileSource::MobileSource(const QString &device_identifier,
                          const QString &device_description,
                          QObject *parent)
            : ScanSource(parent),
              m_device_identifier(device_identifier),
              m_device_description(device_description),
              m_is_scanning(false),
              m_is_initialized(false),
              m_live_preview_active(false),
              m_heartbeat_active(false),
              m_heartbeat_timer(new QTimer(this)),
              m_backend_url(QStringLiteral("https://anyscan.c0xc.net"))
{
    //Mobile camera streams live preview like webcam, no hardware feed/settings
    m_capabilities.preview_mode = PreviewMode::LiveStream;
    m_capabilities.supports_multi_page = false;
    m_capabilities.supports_auto_feed = false;
    m_capabilities.supports_scan_settings = false;

    m_heartbeat_timer->setInterval(10000);
    connect(m_heartbeat_timer, SIGNAL(timeout()), this, SLOT(onHeartbeatTimer()));
}

MobileSource::~MobileSource()
{
    if (m_live_preview_active)
    {
        stopPreview();
    }

    updateHeartbeatState();
}

QList<ScanDeviceInfo>
MobileSource::enumerateDevices()
{
    QList<ScanDeviceInfo> devices;
    devices.append(ScanDeviceInfo(QStringLiteral("mobile:anyscan"),
                                  QObject::tr("AnyScan Mobile (QR)"),
                                  ScanDeviceType::MOBILE));
    return devices;
}

ScanCapabilities
MobileSource::capabilities() const
{
    return m_capabilities;
}

QString
MobileSource::deviceName() const
{
    return m_device_identifier;
}

QString
MobileSource::deviceDescription() const
{
    return m_device_description;
}

bool
MobileSource::initialize()
{
    if (m_is_initialized)
    {
        Debug(QS("<%s> already initialized", CSTR(m_device_identifier)));
        return true;
    }

    ensureClientUuid();

    Debug(QS("Initializing mobile device <%s>...", CSTR(m_device_identifier)));

    m_is_initialized = true;
    updateHeartbeatState();
    return true;
}

bool
MobileSource::startScan(const ScanParameters &params)
{
    Q_UNUSED(params)

    if (!hasActiveSession())
    {
        emit scanError(tr("Phone input is not connected. Open the session QR link first."));
        return false;
    }

    //Transport and capture flow are intentionally deferred to the API implementation phase
    emit scanError(tr("Phone input backend is not implemented yet."));
    return false;
}

void
MobileSource::cancelScan()
{
    m_is_scanning = false;
}

bool
MobileSource::isScanning() const
{
    return m_is_scanning;
}

bool
MobileSource::isOpen() const
{
    return m_is_initialized;
}

bool
MobileSource::startPreview()
{
    if (!initialize())
        return false;

    if (m_live_preview_active)
        return true;

    if (!hasActiveSession())
    {
        emit scanError(tr("Phone preview requires an active mobile session."));
        return false;
    }

    m_live_preview_active = true;
    updateHeartbeatState();
    return true;
}

void
MobileSource::stopPreview()
{
    m_live_preview_active = false;
    updateHeartbeatState();
}

bool
MobileSource::isPreviewActive() const
{
    return m_live_preview_active;
}

void
MobileSource::onHeartbeatTimer()
{
    if (!m_is_initialized || !hasActiveSession())
        return;

    //Heartbeat wiring is isolated to the mobile backend and will call the server API here
    Debug(QS("Mobile heartbeat pending implementation for session <%s>", CSTR(s_shared_session_info.session_id)));
}

QString
MobileSource::backendUrl() const
{
    return m_backend_url;
}

QString
MobileSource::clientUuid() const
{
    return s_shared_client_uuid;
}

MobileSource::SessionInfo
MobileSource::sessionInfo() const
{
    return s_shared_session_info;
}

bool
MobileSource::hasActiveSession() const
{
    return s_shared_session_info.isValid();
}

void
MobileSource::setSessionInfo(const SessionInfo &session_info)
{
    s_shared_session_info = session_info;
    updateHeartbeatState();
}

void
MobileSource::clearSessionInfo()
{
    s_shared_session_info = SessionInfo();
    updateHeartbeatState();
}

bool
MobileSource::isHeartbeatActive() const
{
    return m_heartbeat_active;
}

void
MobileSource::ensureClientUuid()
{
    if (!s_shared_client_uuid.trimmed().isEmpty())
        return;

    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    QString client_uuid = settings ? settings->variant("mobile.client_uuid").toString().trimmed() : QString();

    if (client_uuid.isEmpty())
    {
        client_uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (settings)
        {
            settings->setVariant("mobile.client_uuid", client_uuid);
            settings->save();
        }
    }

    s_shared_client_uuid = client_uuid;
}

void
MobileSource::updateHeartbeatState()
{
    const bool should_run = m_is_initialized && hasActiveSession() && (m_live_preview_active || m_is_scanning);

    if (should_run)
    {
        if (!m_heartbeat_timer->isActive())
            m_heartbeat_timer->start();
        m_heartbeat_active = true;
        return;
    }

    if (m_heartbeat_timer->isActive())
        m_heartbeat_timer->stop();
    m_heartbeat_active = false;
}
