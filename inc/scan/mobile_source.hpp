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

#ifndef SCAN_MOBILE_SOURCE_HPP
#define SCAN_MOBILE_SOURCE_HPP

#include <QByteArray>
#include <QDateTime>
#include <QImage>
#include <QNetworkReply>
#include <QTimer>
#include <QUrl>
#include <QWebSocket>

#include <functional>

#include "scan/scan_device_info.hpp"
#include "scan/scan_source.hpp"

class QNetworkAccessManager;
class QTextStream;

class MobileSource : public ScanSource
{
    Q_OBJECT

public:

    struct AccountInfo
    {
        QString account_email;
        QString plan_name;
        QString recharge_url;
        QString lock_message;
        int credits;
        int scan_limit_remaining;
        int scans_today;
        int scan_limit_daily;
        bool signed_in;
        bool demo_mode;
        bool locked;
        bool linked;

        AccountInfo()
            : credits(0),
              scan_limit_remaining(-1),
              scans_today(0),
              scan_limit_daily(-1),
              signed_in(false),
              demo_mode(true),
              locked(false),
              linked(false)
        {
        }
    };

    struct SessionInfo
    {
        QString session_id;
        QString desktop_session_token;
        QString mobile_join_url;
        QByteArray qr_image_png;
        QString websocket_url;
        QString last_scan_id;
        QString scan_state;
        QString mobile_status;
        QString mobile_status_detail;
        QString mobile_last_error;
        QDateTime expires_at;
        QDateTime mobile_last_activity_at;
        int scan_limit_remaining;
        bool demo_mode;
        bool registered;
        bool mobile_connected;
        bool preview_active;
        bool session_valid;

        SessionInfo()
            : scan_limit_remaining(-1),
              demo_mode(true),
              registered(false),
              mobile_connected(false),
              preview_active(false),
              session_valid(false)
        {
        }

        bool
        isValid() const
        {
            return !session_id.trimmed().isEmpty() && !desktop_session_token.trimmed().isEmpty();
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

    //Starts a scan. Returns true when the request was accepted for sending;
    //the outcome arrives later through scanStarted or scanError.
    bool
    startScan(const ScanParameters &params) override;

    void
    cancelScan() override;

    bool
    isScanning() const override;

    bool
    isOpen() const override;

    //Starts live preview. Returns true when the request was accepted for
    //sending; a failure arrives later through scanError.
    bool
    startPreview() override;

    void
    stopPreview() override;

    bool
    isPreviewActive() const override;

    //Service answered the last session request
    bool
    isServiceReachable() const;

    //isTemporarilyUnavailable() -> bool
    //Last service answer was a temporary refusal or loss
    //False for account, session and auth faults
    bool
    isTemporarilyUnavailable() const;

    QString
    backendUrl() const;

    QString
    clientUuid() const;

    AccountInfo
    accountInfo() const;

    SessionInfo
    sessionInfo() const;

    bool
    hasActiveSession() const;

    //Phone connection from latest server session state
    bool
    isMobileConnected() const;

    //True when the service session can start a scan: valid session, phone
    //connected, control channel up and the last heartbeat accepted.
    bool
    isAvailableForScan() const;

    bool
    hasStoredRefreshToken() const;

    bool
    isSignedIn() const;

    bool
    isAccountLocked() const;

    void
    clearSessionInfo();

    void
    clearStoredAccountAuth();

    void
    resetIdentity();

    bool
    isHeartbeatActive() const;

    QString
    lastFaultCode() const;

    QString
    lastFaultMessage() const;

    bool
    hasIdentityMismatchFault() const;

    bool
    hasLinkedAccountRequirementFault() const;

    //Signs in with email and password. done is called once with the result,
    //and may be called before this returns when there is nothing to send.
    //A done that belongs to a widget must capture a QPointer.
    void
    signIn(const QString &email,
           const QString &password,
           const std::function<void(bool)> &done = {});

    //Creates an account and links it. done behaves as in signIn().
    void
    createAccount(const QString &email,
                  const QString &password,
                  const QString &display_name = QString(),
                  const std::function<void(bool)> &done = {});

    //Ends the account session. done behaves as in signIn().
    void
    logout(const std::function<void(bool)> &done = {});

    //Fetches account limits, credits and lock state. done behaves as in
    //signIn().
    void
    fetchAccountStatus(const std::function<void(bool)> &done = {});

    //Requests a pairing session without blocking. done is called once with
    //the result, and may be called before this returns when the device
    //identity cannot be prepared.
    void
    createSession(const std::function<void(bool)> &done = {});

    QImage
    qrCodeImage() const;

signals:

    void
    accountStateChanged();

    void
    sessionStateChanged();

private slots:

    void
    onHeartbeatTimer();

    void
    onWebSocketConnected();

    void
    onWebSocketDisconnected();

    void
    onWebSocketTextMessage(const QString &message);

    void
    onWebSocketBinaryMessage(const QByteArray &data);

private:

    static const QUrl SERVICE_URL;
    static constexpr int SERVICE_PROBE_TIMEOUT_MS = 1500;
    static const QString SOAP_NS;
    static const QString SOAP_ENV_NS;
    static const QString WSSE_NS;
    static const QString WSU_NS;
    static const QString WSSE_ENCODING_TYPE;

    //soapBool(text) -> bool
    //SOAP lexical bool, true for "true" or "1"
    static bool
    soapBool(const QString &text);

    //soapInt(text, fallback) -> int
    //SOAP integer, fallback for invalid text
    static int
    soapInt(const QString &text, int fallback = 0);

    //stripDataUrlPrefix(value) -> QByteArray
    //Base64 payload without optional data URL prefix
    static QByteArray
    stripDataUrlPrefix(const QByteArray &value);

    //Probes the service within the budget and reports whether it answers
    //check_available: HTTP GET /health must answer 200 with a non-HTML payload
    //without it: TCP connect to the service host only
    static bool
    serviceReachable(int timeout_ms, bool check_available = true);

    //toServiceUrl(raw, scheme) -> QString
    //raw pinned to the service host under the given TLS scheme
    //relative paths get the service origin prepended
    //foreign hosts and unparseable input give an empty string
    static QString
    toServiceUrl(const QString &raw, const QString &scheme);

    enum SoapAuthMode
    {
        SoapAuthNone,
        SoapAuthSignedClient,
        SoapAuthAccessToken,
        SoapAuthSignedClientAndAccessToken,
        SoapAuthDesktopSession,
        SoapAuthMobileSession,
    };

    struct SoapFaultInfo
    {
        QString code;
        QString reason;
        int http_status;

        SoapFaultInfo()
            : http_status(0)
        {
        }

        bool
        isValid() const
        {
            return !code.isEmpty() || !reason.isEmpty() || http_status >= 400;
        }
    };

    struct SoapResponse
    {
        QByteArray body;
        int http_status;
        QNetworkReply::NetworkError network_error;
        QString network_error_string;
        SoapFaultInfo fault;

        SoapResponse()
            : http_status(0),
              network_error(QNetworkReply::NoError)
        {
        }

        bool
        isOk() const
        {
            return !fault.isValid()
                && network_error == QNetworkReply::NoError
                && http_status >= 200
                && http_status < 300;
        }

        //setTransportFault(timed_out) -> void
        //Stable fallback fault for transport or HTTP failure without reason
        void
        setTransportFault(bool timed_out);
    };

    QByteArray
    buildSoapEnvelope(const QString &operation,
                      const QByteArray &body_xml,
                      SoapAuthMode auth_mode,
                      const QString &token_override = QString());

    //Posts one SOAP request and returns immediately. handler receives the
    //response when it arrives or when timeout_ms expires; the reference is
    //only valid for the duration of the call. An empty handler means the
    //response is ignored. timeout_ms <= 0 disables the timeout.
    void
    soapCall(const QString &operation,
             const QByteArray &body_xml,
             SoapAuthMode auth_mode,
             const std::function<void(const SoapResponse &)> &handler,
             int timeout_ms = 15000,
             const QString &token_override = QString());

    QByteArray
    signPayload(const QByteArray &payload) const;

    SoapFaultInfo
    parseSoapFault(const QByteArray &xml, int http_status) const;

    QString
    findSoapText(const QByteArray &xml, const QString &name) const;

    //Downloads one scan image without blocking. handler receives the image,
    //or a null image when the download or the decode fails, and may be called
    //before this returns when there is no session to download from.
    void
    downloadScanImage(const QString &scan_id,
                      const std::function<void(const QImage &)> &handler,
                      int timeout_ms = 30000);

    void
    clearFault();

    //sanitizeServerText(text) -> QString
    //Display form of server-supplied text: one line, length capped
    static QString
    sanitizeServerText(const QString &text);

    void
    setFault(const QString &code, const QString &message, int http_status = 0);

    void
    applyFault(const SoapFaultInfo &fault);

    //handleServiceFailure(response) -> void
    //Applies response fault and leaves scan and preview stopped
    void
    handleServiceFailure(const SoapResponse &response);

    void
    loadAccountState();

    void
    saveAccountState() const;

    void
    updateAccountSummary(bool signed_in,
                         const QString &email,
                         bool demo_mode,
                         int credits,
                         const QString &plan_name);

    //Calls done with true when a usable access token is in place, refreshing
    //the stored refresh token over the wire when the cached one expired.
    //done may answer before this returns when no refresh is needed.
    void
    ensureFreshAccessToken(const std::function<void(bool)> &done);

    //Calls done with true when the account is linked to this client. done may
    //answer before this returns when there is no signed-in account.
    void
    ensureLinkedAccount(const std::function<void(bool)> &done);

    //Links the signed-in account to this client. done answers with the result.
    void
    linkAccount(const std::function<void(bool)> &done);

    SessionInfo
    parseSessionInfo(const QByteArray &response_body) const;

    void
    updateSessionRuntime(SessionInfo *info,
                         const QByteArray &response_body) const;

    void
    applySessionInfo(const SessionInfo &info);

    //Sends CreateSession for the account state this source is in and reports
    //the result through done.
    void
    postCreateSession(const std::function<void(bool)> &done);

    //Refreshes the local session state from the server, ignoring the result.
    void
    refreshSessionState();

    //Tells the server the current session ended. Reads the token it owns.
    void
    closeRemoteSession();

    void
    ensureClientUuid();

    void
    ensureKeypair();

    void
    connectWebSocket();

    void
    disconnectWebSocket();

    void
    updateHeartbeatState();

    //Current preview state, emitted when changed
    void
    setPreviewActive(bool active);

    void
    handleScanCompleted(const QString &scan_id);

    //beginActiveScan(scan_id) -> void
    //Enters the scan operation once, whatever requested it
    void
    beginActiveScan(const QString &scan_id);

    QNetworkAccessManager *m_net;
    QWebSocket *m_websocket;

    QString m_device_identifier;
    QString m_device_description;
    ScanCapabilities m_capabilities;
    bool m_is_scanning;
    bool m_is_initialized;
    bool m_live_preview_active;
    bool m_heartbeat_active;
    bool m_service_ok;
    //Set while a StartScan request is on the wire and before m_is_scanning
    bool m_scan_request_pending;
    //Set while a StartPreview request is on the wire
    bool m_preview_request_pending;
    //Set when preview must be stopped as soon as a pending start answers
    bool m_preview_stop_requested;

    QTimer *m_heartbeat_timer;

    QString m_client_uuid;
    QString m_refresh_token;
    QString m_access_token;
    QString m_last_fault_code;
    QString m_last_fault_message;
    QDateTime m_access_token_expires_at;
    AccountInfo m_account_info;
    SessionInfo m_session_info;
    //Incremented whenever the session is cleared. A completion carrying an
    //older value belongs to a session that no longer exists and is dropped.
    int m_session_generation;

    QByteArray m_private_key_pem;
    QByteArray m_public_key_pem;

    QString m_pending_scan_id;
};

//Runs the auth and session check without a GUI. Returns the process exit code.
int
runMobileSelfTest(QTextStream &out);

#endif //SCAN_MOBILE_SOURCE_HPP
