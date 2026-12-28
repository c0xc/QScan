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
** along with QScan. If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/

#include "scan/mobile_source.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSysInfo>
#include <QTcpSocket>
#include <QUuid>
#include <QUrl>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <openssl/evp.h>
#include <openssl/pem.h>

#include "core/classlogger.hpp"
#include "core/profilesettings.hpp"

//QScan server
const QUrl MobileSource::SERVICE_URL = QUrl(QStringLiteral("https://anyscan.c0xc.net"));
//const QUrl MobileSource::SERVICE_URL = QUrl(QStringLiteral("https://127.0.0.1:8099")); //DEBUG: server-down test

//AnyScan SOAP contract namespaces
const QString MobileSource::SOAP_NS = QStringLiteral("https://anyscan.c0xc.net/soap/v1");
const QString MobileSource::SOAP_ENV_NS = QStringLiteral("http://www.w3.org/2003/05/soap-envelope");
const QString MobileSource::WSSE_NS = QStringLiteral("http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd");
const QString MobileSource::WSU_NS = QStringLiteral("http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd");
const QString MobileSource::WSSE_ENCODING_TYPE = QStringLiteral("http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-soap-message-security-1.0#Base64Binary");

bool
MobileSource::soapBool(const QString &text)
{
    const QString lowered = text.trimmed().toLower();
    return lowered == QStringLiteral("true") || lowered == QStringLiteral("1");
}

int
MobileSource::soapInt(const QString &text, int fallback)
{
    bool ok = false;
    const int value = text.trimmed().toInt(&ok);
    return ok ? value : fallback;
}

QByteArray
MobileSource::stripDataUrlPrefix(const QByteArray &value)
{
    const int comma = value.indexOf(',');
    if (value.startsWith("data:") && comma >= 0)
        return value.mid(comma + 1);
    return value;
}

bool
MobileSource::serviceReachable(int timeout_ms, bool check_available)
{
    QElapsedTimer elapsed;
    elapsed.start();

    //Check service reachable (network)
    QTcpSocket socket;
    socket.connectToHost(SERVICE_URL.host(), static_cast<quint16>(SERVICE_URL.port(443)));
    if (!socket.waitForConnected(timeout_ms))
        return false;
    if (!check_available)
        return true;

    QUrl health_url = SERVICE_URL;
    health_url.setPath(QStringLiteral("/health"));

    //Send health request, wait for answer within remaining budget
    const int remaining_ms = qMax(1, timeout_ms - static_cast<int>(elapsed.elapsed()));
    QNetworkAccessManager manager;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);

    QNetworkReply *reply = manager.get(QNetworkRequest(health_url));
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(remaining_ms);
    if (!reply->isFinished())
        loop.exec();

    //Accept HTTP 200 only, never an HTML page
    const bool is_html_answer = reply->header(QNetworkRequest::ContentTypeHeader)
        .toString().toLower().startsWith(QStringLiteral("text/html"));
    const bool ok = reply->isFinished()
        && reply->error() == QNetworkReply::NoError
        && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200
        && !is_html_answer;
    timer.stop();
    reply->abort();

    return ok;
}

QString
MobileSource::toServiceUrl(const QString &raw, const QString &scheme)
{
    const QString host = SERVICE_URL.host();
    QUrl url(raw.trimmed());

    if (url.host().isEmpty() && url.scheme().isEmpty())
    {
        //Without a scheme Qt parses a leading "host/path" into the path
        const QString path = url.path();
        QString remainder;
        if (path.compare(host, Qt::CaseInsensitive) == 0)
            remainder = QStringLiteral("/");
        else if (path.startsWith(host + QLatin1Char('/'), Qt::CaseInsensitive))
            remainder = path.mid(host.size());
        else if (path.startsWith(QLatin1Char('/')))
            remainder = path;
        else
            return QString();

        url.setScheme(scheme);
        url.setHost(host);
        url.setPath(remainder);
    }

    if (url.host().compare(host, Qt::CaseInsensitive) != 0)
        return QString();

    //The TLS scheme wins over a plain one on the same host
    if (url.scheme() != scheme)
        url.setScheme(scheme);

    return url.toString();
}

void
MobileSource::SoapResponse::setTransportFault(bool timed_out)
{
    if (isOk())
        return;

    //HTTP status decides the category; a server-provided SOAP code wins
    if (fault.code.isEmpty())
    {
        if (http_status == 429)
            fault.code = QStringLiteral("RATE_LIMIT_EXCEEDED");
        else if (http_status >= 500)
            fault.code = QStringLiteral("SERVICE_UNAVAILABLE");
    }

    if (!fault.reason.isEmpty())
        return;

    if (http_status >= 400)
    {
        fault.reason = QStringLiteral("HTTP %1").arg(http_status);
        return;
    }

    if (timed_out || network_error == QNetworkReply::TimeoutError)
    {
        fault.code = QStringLiteral("SERVICE_TIMEOUT");
        fault.reason = QObject::tr("The mobile scan service did not respond in time.");
        return;
    }

    if (network_error == QNetworkReply::ConnectionRefusedError
        || network_error == QNetworkReply::HostNotFoundError
        || network_error == QNetworkReply::TemporaryNetworkFailureError
        || network_error == QNetworkReply::NetworkSessionFailedError)
    {
        fault.code = QStringLiteral("SERVICE_UNREACHABLE");
        fault.reason = QObject::tr("The mobile scan service is not reachable.");
        return;
    }

    fault.code = QStringLiteral("TRANSPORT_ERROR");
    fault.reason = QObject::tr("Could not connect to the mobile scan service.");
}

MobileSource::MobileSource(const QString &device_identifier,
                           const QString &device_description,
                           QObject *parent)
            : ScanSource(parent),
              m_net(new QNetworkAccessManager(this)),
              m_websocket(new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this)),
              m_device_identifier(device_identifier),
              m_device_description(device_description),
              m_is_scanning(false),
              m_is_initialized(false),
              m_live_preview_active(false),
              m_heartbeat_active(false),
              m_service_ok(false),
              m_scan_request_pending(false),
              m_preview_request_pending(false),
              m_preview_stop_requested(false),
              m_heartbeat_timer(new QTimer(this)),
              m_session_generation(0)
{
    m_capabilities.preview_mode = PreviewMode::LiveStream;
    m_capabilities.supports_multi_page = false;
    m_capabilities.supports_auto_feed = false;
    m_capabilities.supports_scan_settings = false;

    //Single-shot: the reply handler schedules the next beat, so beats cannot overlap
    m_heartbeat_timer->setSingleShot(true);
    m_heartbeat_timer->setInterval(5000);
    connect(m_heartbeat_timer, &QTimer::timeout, this, &MobileSource::onHeartbeatTimer);

    connect(m_websocket, &QWebSocket::connected,
            this, &MobileSource::onWebSocketConnected);
    connect(m_websocket, &QWebSocket::disconnected,
            this, &MobileSource::onWebSocketDisconnected);
    connect(m_websocket, &QWebSocket::textMessageReceived,
            this, &MobileSource::onWebSocketTextMessage);
    connect(m_websocket, &QWebSocket::binaryMessageReceived,
            this, &MobileSource::onWebSocketBinaryMessage);

    loadAccountState();
}

MobileSource::~MobileSource()
{
    //No CloseSession here: after this destructor the network manager is
    //destroyed before anything runs again, so the request would never reach
    //the socket. The server ends the session from ExpiresAt once heartbeats
    //stop.
    disconnectWebSocket();
    updateHeartbeatState();
}

QList<ScanDeviceInfo>
MobileSource::enumerateDevices()
{
    QList<ScanDeviceInfo> devices;

    if (!serviceReachable(SERVICE_PROBE_TIMEOUT_MS))
    {
        Debug(QS("Mobile source unavailable: %s does not answer", CSTR(SERVICE_URL.toString())));
        return devices;
    }

    devices.append(ScanDeviceInfo(QStringLiteral("mobile:anyscan"),
                                  QObject::tr("Mobile phone (QR)"),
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
        return true;

    ensureClientUuid();
    ensureKeypair();
    loadAccountState();

    if (m_client_uuid.isEmpty() || m_private_key_pem.isEmpty() || m_public_key_pem.isEmpty())
    {
        setFault(QStringLiteral("INIT_FAILED"), tr("Could not set up mobile scanning."));
        Debug(QS("Mobile identity init failed: uuid=%d private_key=%d public_key=%d",
                 !m_client_uuid.isEmpty(), !m_private_key_pem.isEmpty(), !m_public_key_pem.isEmpty()));
        return false;
    }

    m_is_initialized = true;
    return true;
}

QByteArray
MobileSource::buildSoapEnvelope(const QString &operation,
                                const QByteArray &body_xml,
                                SoapAuthMode auth_mode,
                                const QString &token_override)
{
    QByteArray out;
    QXmlStreamWriter w(&out);
    w.setAutoFormatting(false);
    w.writeStartDocument();
    w.writeStartElement(SOAP_ENV_NS, QStringLiteral("Envelope"));
    w.writeNamespace(SOAP_NS, QStringLiteral("ans"));

    w.writeStartElement(SOAP_ENV_NS, QStringLiteral("Header"));
    if (auth_mode != SoapAuthNone)
    {
        w.writeStartElement(WSSE_NS, QStringLiteral("Security"));
        w.writeNamespace(WSU_NS, QStringLiteral("wsu"));

        if (auth_mode == SoapAuthSignedClient || auth_mode == SoapAuthSignedClientAndAccessToken)
        {
            const QString created = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
            const QString expires = QDateTime::currentDateTimeUtc().addSecs(300).toString(Qt::ISODate);

            QByteArray nonce_raw(16, '\0');
            for (int i = 0; i < nonce_raw.size(); ++i)
                nonce_raw[i] = static_cast<char>(QRandomGenerator::global()->bounded(256));
            const QString nonce_text = QString::fromLatin1(nonce_raw.toBase64());
            const QByteArray signature = signPayload((m_client_uuid + nonce_text + created).toUtf8());

            w.writeStartElement(WSU_NS, QStringLiteral("Timestamp"));
            w.writeTextElement(WSU_NS, QStringLiteral("Created"), created);
            w.writeTextElement(WSU_NS, QStringLiteral("Expires"), expires);
            w.writeEndElement();

            w.writeTextElement(SOAP_NS, QStringLiteral("ClientUuid"), m_client_uuid);

            w.writeStartElement(WSSE_NS, QStringLiteral("Nonce"));
            w.writeAttribute(QStringLiteral("EncodingType"), WSSE_ENCODING_TYPE);
            w.writeCharacters(nonce_text);
            w.writeEndElement();

            w.writeStartElement(WSSE_NS, QStringLiteral("BinarySecurityToken"));
            w.writeAttribute(QStringLiteral("ValueType"), QStringLiteral("ans:Ed25519Signature"));
            w.writeAttribute(QStringLiteral("EncodingType"), WSSE_ENCODING_TYPE);
            w.writeCharacters(QString::fromLatin1(signature));
            w.writeEndElement();
        }

        if (auth_mode == SoapAuthAccessToken || auth_mode == SoapAuthSignedClientAndAccessToken)
            w.writeTextElement(SOAP_NS, QStringLiteral("AccessToken"), m_access_token);

        if (auth_mode == SoapAuthDesktopSession)
            w.writeTextElement(SOAP_NS, QStringLiteral("DesktopSessionToken"), token_override.isEmpty() ? m_session_info.desktop_session_token : token_override);

        if (auth_mode == SoapAuthMobileSession)
            w.writeTextElement(SOAP_NS, QStringLiteral("MobileSessionToken"), token_override);

        w.writeEndElement();
    }
    w.writeEndElement();

    w.writeStartElement(SOAP_ENV_NS, QStringLiteral("Body"));
    w.writeStartElement(SOAP_NS, operation);
    w.writeCharacters(QStringLiteral(""));
    w.device()->write(body_xml);
    w.writeEndElement();
    w.writeEndElement();
    w.writeEndElement();
    w.writeEndDocument();
    return out;
}

void
MobileSource::soapCall(const QString &operation,
                       const QByteArray &body_xml,
                       SoapAuthMode auth_mode,
                       const std::function<void(const SoapResponse &)> &handler,
                       int timeout_ms,
                       const QString &token_override)
{
    const QByteArray envelope = buildSoapEnvelope(operation, body_xml, auth_mode, token_override);

    QUrl url = SERVICE_URL;
    url.setPath(QStringLiteral("/anyscan/v1"));
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/soap+xml; charset=utf-8"));
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("QScan"));
    req.setRawHeader("SOAPAction", (SOAP_NS + QStringLiteral("/") + operation).toUtf8());

    QNetworkReply *reply = m_net->post(req, envelope);

    QTimer *timeout = nullptr;
    if (timeout_ms > 0)
    {
        timeout = new QTimer(reply);
        timeout->setSingleShot(true);
        connect(timeout, &QTimer::timeout, reply, &QNetworkReply::abort);
        timeout->start(timeout_ms);
    }

    connect(reply, &QNetworkReply::finished, this,
        [this, reply, timeout, operation, handler]()
        {
            SoapResponse result;
            result.body = reply->readAll();
            result.http_status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            result.network_error = reply->error();

            //A one shot timer is spent once it has aborted the reply
            const bool timed_out = timeout && !timeout->isActive();
            if (timeout)
                timeout->stop();
            result.network_error_string = timed_out
                ? QStringLiteral("timed out after %1 ms").arg(timeout->interval())
                : reply->errorString();

            result.fault = parseSoapFault(result.body, result.http_status);
            reply->deleteLater();

            result.setTransportFault(timed_out);

            if (!result.isOk())
                Debug(QS("SOAP <%s> failed: http=%d network=%d (%s) fault=<%s> %s",
                         CSTR(operation), result.http_status, static_cast<int>(result.network_error),
                         CSTR(result.network_error_string),
                         CSTR(result.fault.code), CSTR(sanitizeServerText(result.fault.reason))));

            if (handler)
                handler(result);
        });
}

QByteArray
MobileSource::signPayload(const QByteArray &payload) const
{
    if (m_private_key_pem.isEmpty())
        return QByteArray();

    //Key material stays in memory: the private key never reaches a file
    BIO *key_bio = BIO_new_mem_buf(m_private_key_pem.constData(), m_private_key_pem.size());
    if (!key_bio)
        return QByteArray();

    EVP_PKEY *key = PEM_read_bio_PrivateKey(key_bio, nullptr, nullptr, nullptr);
    BIO_free(key_bio);
    if (!key)
        return QByteArray();

    const int key_size = EVP_PKEY_size(key);
    if (key_size <= 0)
    {
        EVP_PKEY_free(key);
        return QByteArray();
    }

    QByteArray signature(key_size, '\0');
    size_t signature_length = static_cast<size_t>(signature.size());

    EVP_MD_CTX *context = EVP_MD_CTX_new();
    const int context_ok = context
        && EVP_DigestSignInit(context, nullptr, nullptr, nullptr, key) == 1;
    const int sign_ok = context_ok
        && EVP_DigestSign(context,
                          reinterpret_cast<unsigned char *>(signature.data()),
                          &signature_length,
                          reinterpret_cast<const unsigned char *>(payload.constData()),
                          static_cast<size_t>(payload.size())) == 1;

    EVP_MD_CTX_free(context);
    EVP_PKEY_free(key);

    if (!sign_ok || signature_length == 0)
        return QByteArray();

    signature.truncate(static_cast<int>(signature_length));
    return signature.toBase64();
}

MobileSource::SoapFaultInfo
MobileSource::parseSoapFault(const QByteArray &xml, int http_status) const
{
    SoapFaultInfo fault;
    fault.http_status = http_status;
    fault.reason = findSoapText(xml, QStringLiteral("Text"));
    if (fault.reason.isEmpty())
        fault.reason = findSoapText(xml, QStringLiteral("faultstring"));
    fault.code = findSoapText(xml, QStringLiteral("ErrorCode"));
    return fault;
}

QString
MobileSource::findSoapText(const QByteArray &xml, const QString &name) const
{
    QXmlStreamReader reader(xml);
    while (!reader.atEnd())
    {
        reader.readNext();
        if (reader.isStartElement() && reader.name() == name)
            return reader.readElementText().trimmed();
    }
    return QString();
}

void
MobileSource::downloadScanImage(const QString &scan_id,
                                const std::function<void(const QImage &)> &handler,
                                int timeout_ms)
{
    //scan_id shape from the server Scan model; foreign values never reach the URL path
    static const QRegularExpression scan_id_shape(
        QStringLiteral("^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"));
    if (!scan_id_shape.match(scan_id).hasMatch() || !hasActiveSession())
    {
        handler(QImage());
        return;
    }

    QUrl url = SERVICE_URL;
    url.setPath(QStringLiteral("/api/scan/download/") + scan_id);
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("QScan"));
    req.setRawHeader("Authorization", QByteArray("Bearer ") + m_session_info.desktop_session_token.toUtf8());

    QNetworkReply *reply = m_net->get(req);

    QTimer *timeout = nullptr;
    if (timeout_ms > 0)
    {
        timeout = new QTimer(reply);
        timeout->setSingleShot(true);
        connect(timeout, &QTimer::timeout, reply, &QNetworkReply::abort);
        timeout->start(timeout_ms);
    }

    connect(reply, &QNetworkReply::finished, this,
        [this, reply, timeout, scan_id, handler]()
        {
            const QNetworkReply::NetworkError network_error = reply->error();
            const int http_status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QByteArray body = reply->readAll();
            const bool timed_out = timeout && !timeout->isActive();
            reply->deleteLater();

            QImage image;
            const bool ok = network_error == QNetworkReply::NoError && image.loadFromData(body, "JPEG");
            if (!ok)
                Debug(QS("Scan image download failed: <%s> network=%d http=%d%s",
                         CSTR(scan_id), static_cast<int>(network_error), http_status,
                         timed_out ? " (timed out)" : ""));

            handler(ok ? image : QImage());
        });
}

void
MobileSource::clearFault()
{
    m_last_fault_code.clear();
    m_last_fault_message.clear();
}

QString
MobileSource::sanitizeServerText(const QString &text)
{
    //Fault reasons carry raw server text; one line, bounded for dialogs and log lines
    return text.simplified().left(300);
}

void
MobileSource::setFault(const QString &code, const QString &message, int)
{
    m_last_fault_code = code.trimmed();
    m_last_fault_message = sanitizeServerText(message);
}

void
MobileSource::applyFault(const SoapFaultInfo &fault)
{
    m_last_fault_code = fault.code.trimmed();
    m_last_fault_message = sanitizeServerText(fault.reason);
}

bool
MobileSource::isTemporarilyUnavailable() const
{
    if (m_service_ok || m_last_fault_code.isEmpty())
        return false;

    //Server is up but refusing this client
    if (m_last_fault_code == QStringLiteral("RATE_LIMIT_EXCEEDED"))
        return true;

    //Service or its network path is not available
    return m_last_fault_code == QStringLiteral("SERVICE_UNAVAILABLE")
        || m_last_fault_code == QStringLiteral("SERVICE_UNREACHABLE")
        || m_last_fault_code == QStringLiteral("SERVICE_TIMEOUT")
        || m_last_fault_code == QStringLiteral("TRANSPORT_ERROR");
}

void
MobileSource::handleServiceFailure(const SoapResponse &response)
{
    applyFault(response.fault);
    m_service_ok = false;

    //Dependent state ends with the source, in the path that noticed the loss
    if (m_is_scanning)
    {
        m_is_scanning = false;
        m_pending_scan_id.clear();
        emit scanCanceled();
    }
    if (m_live_preview_active)
        setPreviewActive(false);

    emit sessionStateChanged();
}

void
MobileSource::loadAccountState()
{
    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    if (!settings)
        return;

    m_account_info.account_email = settings->variant("mobile.account_email").toString().trimmed();
    m_refresh_token = settings->variant("mobile.refresh_token").toString().trimmed();
    m_account_info.signed_in = !m_refresh_token.isEmpty();
    m_account_info.linked = m_account_info.signed_in;
}

void
MobileSource::saveAccountState() const
{
    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    if (!settings)
        return;

    settings->setVariant("mobile.account_email", m_account_info.account_email);
    settings->setVariant("mobile.refresh_token", m_refresh_token);
    settings->save();
}

void
MobileSource::updateAccountSummary(bool signed_in,
                                   const QString &email,
                                   bool demo_mode,
                                   int credits,
                                   const QString &plan_name)
{
    m_account_info.signed_in = signed_in;
    m_account_info.account_email = email.trimmed();
    m_account_info.demo_mode = demo_mode;
    m_account_info.credits = credits;
    m_account_info.plan_name = plan_name.trimmed();
    m_account_info.linked = signed_in;
    saveAccountState();
    emit accountStateChanged();
}

void
MobileSource::ensureClientUuid()
{
    if (!m_client_uuid.trimmed().isEmpty())
        return;

    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    if (!settings)
        return;

    m_client_uuid = settings->variant("mobile.client_uuid").toString().trimmed();
    if (!m_client_uuid.isEmpty())
        return;

    m_client_uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    settings->setVariant("mobile.client_uuid", m_client_uuid);
    settings->save();
}

void
MobileSource::ensureKeypair()
{
    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    if (!settings)
        return;

    const QString public_key = settings->variant("mobile.public_key").toString().trimmed();
    const QString private_key = settings->variant("mobile.private_key").toString().trimmed();

    if (!public_key.isEmpty() && !private_key.isEmpty())
    {
        m_public_key_pem = public_key.toUtf8();
        m_private_key_pem = private_key.toUtf8();
        return;
    }

    //Ed25519 keypair generated through libcrypto, no external program
    EVP_PKEY *key = nullptr;
    EVP_PKEY_CTX *context = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
    const int generated = context
        && EVP_PKEY_keygen_init(context) == 1
        && EVP_PKEY_keygen(context, &key) == 1;
    EVP_PKEY_CTX_free(context);
    if (!generated || !key)
    {
        Debug(QS("Ed25519 keypair generation failed"));
        return;
    }

    BIO *private_bio = BIO_new(BIO_s_mem());
    BIO *public_bio = BIO_new(BIO_s_mem());
    const int written = private_bio
        && public_bio
        && PEM_write_bio_PrivateKey(private_bio, key, nullptr, nullptr, 0, nullptr, nullptr) == 1
        && PEM_write_bio_PUBKEY(public_bio, key) == 1;

    char *private_data = nullptr;
    char *public_data = nullptr;
    const long private_length = written ? BIO_get_mem_data(private_bio, &private_data) : 0;
    const long public_length = written ? BIO_get_mem_data(public_bio, &public_data) : 0;

    if (private_length > 0 && public_length > 0)
    {
        m_private_key_pem = QByteArray(private_data, static_cast<int>(private_length));
        m_public_key_pem = QByteArray(public_data, static_cast<int>(public_length));
        settings->setVariant("mobile.public_key", QString::fromUtf8(m_public_key_pem));
        settings->setVariant("mobile.private_key", QString::fromUtf8(m_private_key_pem));
        settings->save();
        Debug(QS("Generated new Ed25519 keypair for client <%s>", CSTR(m_client_uuid)));
    }
    else
    {
        Debug(QS("Ed25519 PEM export failed"));
    }

    BIO_free_all(private_bio);
    BIO_free_all(public_bio);
    EVP_PKEY_free(key);
}

void
MobileSource::ensureFreshAccessToken(const std::function<void(bool)> &done)
{
    if (!m_account_info.signed_in || m_refresh_token.isEmpty())
    {
        done(false);
        return;
    }

    if (!m_access_token.isEmpty() && m_access_token_expires_at > QDateTime::currentDateTimeUtc().addSecs(20))
    {
        done(true);
        return;
    }

    clearFault();

    QByteArray body;
    QXmlStreamWriter writer(&body);
    writer.writeTextElement(SOAP_NS, QStringLiteral("RefreshToken"), m_refresh_token);

    soapCall(QStringLiteral("RefreshToken"), body, SoapAuthSignedClient,
        [this, done](const SoapResponse &response)
        {
            if (!response.isOk())
            {
                applyFault(response.fault);
                if (m_last_fault_code == QStringLiteral("TOKEN_EXPIRED")
                    || m_last_fault_code == QStringLiteral("TOKEN_REVOKED"))
                {
                    clearStoredAccountAuth();
                }
                done(false);
                return;
            }

            m_access_token = findSoapText(response.body, QStringLiteral("AccessToken"));
            const int expires_in = soapInt(findSoapText(response.body, QStringLiteral("AccessTokenExpiresIn")), 0);
            m_access_token_expires_at = QDateTime::currentDateTimeUtc().addSecs(expires_in > 0 ? expires_in : 900);
            done(!m_access_token.isEmpty());
        },
        15000);
}

void
MobileSource::linkAccount(const std::function<void(bool)> &done)
{
    clearFault();
    soapCall(QStringLiteral("LinkAccount"), QByteArray(), SoapAuthSignedClientAndAccessToken,
        [this, done](const SoapResponse &response)
        {
            if (!response.isOk())
            {
                applyFault(response.fault);
                done(false);
                return;
            }

            m_account_info.demo_mode = soapBool(findSoapText(response.body, QStringLiteral("DemoMode")));
            m_account_info.credits = soapInt(findSoapText(response.body, QStringLiteral("Credits")), m_account_info.credits);
            m_account_info.plan_name = findSoapText(response.body, QStringLiteral("PlanName"));
            m_account_info.linked = true;
            emit accountStateChanged();
            done(true);
        },
        15000);
}

void
MobileSource::ensureLinkedAccount(const std::function<void(bool)> &done)
{
    if (!m_account_info.signed_in)
    {
        done(false);
        return;
    }

    linkAccount(done);
}

MobileSource::SessionInfo
MobileSource::parseSessionInfo(const QByteArray &response_body) const
{
    SessionInfo info;
    info.session_id = findSoapText(response_body, QStringLiteral("SessionId"));
    info.desktop_session_token = findSoapText(response_body, QStringLiteral("DesktopSessionToken"));
    info.mobile_join_url = findSoapText(response_body, QStringLiteral("MobileJoinUrl"));
    info.websocket_url = findSoapText(response_body, QStringLiteral("WebsocketUrl"));
    info.expires_at = QDateTime::fromString(findSoapText(response_body, QStringLiteral("ExpiresAt")), Qt::ISODate);
    info.demo_mode = soapBool(findSoapText(response_body, QStringLiteral("DemoMode")));
    info.registered = soapBool(findSoapText(response_body, QStringLiteral("Registered")));
    info.scan_limit_remaining = soapInt(findSoapText(response_body, QStringLiteral("ScanLimitRemaining")), -1);

    const QByteArray qr_b64 = stripDataUrlPrefix(findSoapText(response_body, QStringLiteral("QrImagePng")).toLatin1());
    if (qr_b64.isEmpty())
        info.qr_image_png = QByteArray::fromBase64(stripDataUrlPrefix(findSoapText(response_body, QStringLiteral("QrImage")).toLatin1()));
    else
        info.qr_image_png = QByteArray::fromBase64(qr_b64);

    info.session_valid = info.isValid();
    updateSessionRuntime(&info, response_body);

    return info;
}

void
MobileSource::updateSessionRuntime(SessionInfo *info, const QByteArray &response_body) const
{
    if (!info)
        return;

    const QString expires_text = findSoapText(response_body, QStringLiteral("ExpiresAt"));
    if (!expires_text.isEmpty())
        info->expires_at = QDateTime::fromString(expires_text, Qt::ISODate);

    const QString mobile_connected = findSoapText(response_body, QStringLiteral("MobileConnected"));
    if (!mobile_connected.isEmpty())
    {
        info->mobile_connected = soapBool(mobile_connected);
    }

    const QString preview_active = findSoapText(response_body, QStringLiteral("PreviewActive"));
    if (!preview_active.isEmpty())
        info->preview_active = soapBool(preview_active);

    const QString scan_state = findSoapText(response_body, QStringLiteral("ScanState"));
    if (!scan_state.isEmpty())
        info->scan_state = scan_state;

    const QString last_scan_id = findSoapText(response_body, QStringLiteral("LastScanId"));
    if (!last_scan_id.isEmpty())
        info->last_scan_id = last_scan_id;

    const QString session_valid = findSoapText(response_body, QStringLiteral("SessionValid"));
    if (!session_valid.isEmpty())
        info->session_valid = soapBool(session_valid);

    info->mobile_status = findSoapText(response_body, QStringLiteral("MobileStatus"));
    info->mobile_status_detail = findSoapText(response_body, QStringLiteral("MobileStatusDetail"));
    info->mobile_last_error = findSoapText(response_body, QStringLiteral("MobileLastError"));

    const QString activity_text = findSoapText(response_body, QStringLiteral("MobileLastActivityAt"));
    if (!activity_text.isEmpty())
        info->mobile_last_activity_at = QDateTime::fromString(activity_text, Qt::ISODate);
}

void
MobileSource::applySessionInfo(const SessionInfo &info)
{
    m_session_info = info;
    setPreviewActive(info.preview_active);
    m_account_info.demo_mode = info.demo_mode;
    m_account_info.scan_limit_remaining = info.scan_limit_remaining;
    if (info.registered)
        m_account_info.linked = true;
    updateHeartbeatState();
    emit accountStateChanged();
    emit sessionStateChanged();
}

void
MobileSource::refreshSessionState()
{
    if (!hasActiveSession())
        return;

    const int generation = m_session_generation;

    soapCall(QStringLiteral("GetSessionState"), QByteArray(), SoapAuthDesktopSession,
        [this, generation](const SoapResponse &response)
        {
            //The session may have been replaced while this was on the wire
            if (generation != m_session_generation)
                return;

            if (!response.isOk())
            {
                applyFault(response.fault);
                m_service_ok = false;
                emit sessionStateChanged();
                if (m_last_fault_code == QStringLiteral("ACCOUNT_LOCKED") || m_last_fault_code == QStringLiteral("SESSION_EXPIRED"))
                {
                    m_account_info.locked = (m_last_fault_code == QStringLiteral("ACCOUNT_LOCKED"));
                    clearSessionInfo();
                    emit scanError(m_last_fault_message.isEmpty() ? tr("Mobile session expired.") : m_last_fault_message);
                    emit accountStateChanged();
                }
                return;
            }

            updateSessionRuntime(&m_session_info, response.body);
            setPreviewActive(m_session_info.preview_active);
            emit sessionStateChanged();
        },
        8000);
}

void
MobileSource::closeRemoteSession()
{
    const QString session_token = m_session_info.desktop_session_token.trimmed();
    if (session_token.isEmpty())
        return;

    //Fire and forget, the response is never used
    soapCall(QStringLiteral("CloseSession"), QByteArray(), SoapAuthDesktopSession, nullptr, 5000, session_token);
}

void
MobileSource::signIn(const QString &email, const QString &password, const std::function<void(bool)> &done)
{
    clearFault();
    if (!initialize())
    {
        done(false);
        return;
    }

    QByteArray body;
    QXmlStreamWriter writer(&body);
    writer.writeTextElement(SOAP_NS, QStringLiteral("Email"), email.trimmed());
    writer.writeTextElement(SOAP_NS, QStringLiteral("Password"), password);

    soapCall(QStringLiteral("Login"), body, SoapAuthNone,
        [this, email, done](const SoapResponse &response)
        {
            if (!response.isOk())
            {
                applyFault(response.fault);
                done(false);
                return;
            }

            const QString canonical_email = findSoapText(response.body, QStringLiteral("AccountEmail"));
            m_access_token = findSoapText(response.body, QStringLiteral("AccessToken"));
            m_refresh_token = findSoapText(response.body, QStringLiteral("RefreshToken"));
            m_access_token_expires_at = QDateTime::currentDateTimeUtc().addSecs(soapInt(findSoapText(response.body, QStringLiteral("AccessTokenExpiresIn")), 900));
            updateAccountSummary(true,
                canonical_email.isEmpty() ? email.trimmed() : canonical_email,
                soapBool(findSoapText(response.body, QStringLiteral("DemoMode"))),
                soapInt(findSoapText(response.body, QStringLiteral("Credits")), 0),
                findSoapText(response.body, QStringLiteral("PlanName")));

            ensureLinkedAccount(done);
        },
        15000);
}

void
MobileSource::createAccount(const QString &email,
                            const QString &password,
                            const QString &display_name,
                            const std::function<void(bool)> &done)
{
    clearFault();
    if (!initialize())
    {
        done(false);
        return;
    }

    QByteArray body;
    QXmlStreamWriter writer(&body);
    writer.writeTextElement(SOAP_NS, QStringLiteral("Email"), email.trimmed());
    writer.writeTextElement(SOAP_NS, QStringLiteral("Password"), password);
    if (!display_name.trimmed().isEmpty())
        writer.writeTextElement(SOAP_NS, QStringLiteral("DisplayName"), display_name.trimmed());

    soapCall(QStringLiteral("CreateAccount"), body, SoapAuthNone,
        [this, email, done](const SoapResponse &response)
        {
            if (!response.isOk())
            {
                applyFault(response.fault);
                done(false);
                return;
            }

            m_access_token = findSoapText(response.body, QStringLiteral("AccessToken"));
            m_refresh_token = findSoapText(response.body, QStringLiteral("RefreshToken"));
            m_access_token_expires_at = QDateTime::currentDateTimeUtc().addSecs(soapInt(findSoapText(response.body, QStringLiteral("AccessTokenExpiresIn")), 900));
            updateAccountSummary(true,
                email.trimmed(),
                soapBool(findSoapText(response.body, QStringLiteral("DemoMode"))),
                soapInt(findSoapText(response.body, QStringLiteral("Credits")), 0),
                QStringLiteral("demo"));

            ensureLinkedAccount(done);
        },
        15000);
}

void
MobileSource::logout(const std::function<void(bool)> &done)
{
    clearFault();
    if (!m_account_info.signed_in)
    {
        done(true);
        return;
    }

    ensureFreshAccessToken([this, done](bool token_ok)
    {
        if (!token_ok)
        {
            done(false);
            return;
        }

        soapCall(QStringLiteral("Logout"), QByteArray(), SoapAuthAccessToken,
            [this, done](const SoapResponse &response)
            {
                if (!response.isOk())
                {
                    applyFault(response.fault);
                    done(false);
                    return;
                }

                clearStoredAccountAuth();
                done(true);
            },
            10000);
    });
}

void
MobileSource::fetchAccountStatus(const std::function<void(bool)> &done)
{
    clearFault();
    if (!m_account_info.signed_in)
    {
        done(false);
        return;
    }

    ensureFreshAccessToken([this, done](bool token_ok)
    {
        if (!token_ok)
        {
            done(false);
            return;
        }

        soapCall(QStringLiteral("GetAccountStatus"), QByteArray(), SoapAuthAccessToken,
            [this, done](const SoapResponse &response)
            {
                if (!response.isOk())
                {
                    applyFault(response.fault);
                    if (m_last_fault_code == QStringLiteral("ACCOUNT_LOCKED"))
                        m_account_info.locked = true;
                    done(false);
                    return;
                }

                m_account_info.account_email = findSoapText(response.body, QStringLiteral("AccountEmail"));
                m_account_info.demo_mode = soapBool(findSoapText(response.body, QStringLiteral("DemoMode")));
                m_account_info.credits = soapInt(findSoapText(response.body, QStringLiteral("Credits")), m_account_info.credits);
                m_account_info.plan_name = findSoapText(response.body, QStringLiteral("PlanName"));
                m_account_info.locked = soapBool(findSoapText(response.body, QStringLiteral("Locked")));
                m_account_info.lock_message = findSoapText(response.body, QStringLiteral("LockMessage"));
                m_account_info.scan_limit_remaining = soapInt(findSoapText(response.body, QStringLiteral("ScanLimitRemaining")), -1);
                m_account_info.scans_today = soapInt(findSoapText(response.body, QStringLiteral("ScansToday")), 0);
                m_account_info.scan_limit_daily = soapInt(findSoapText(response.body, QStringLiteral("ScanLimitDaily")), -1);
                m_account_info.recharge_url = toServiceUrl(findSoapText(response.body, QStringLiteral("RechargeUrl")), QStringLiteral("https"));
                saveAccountState();
                emit accountStateChanged();
                done(true);
            },
            15000);
    });
}

void
MobileSource::createSession(const std::function<void(bool)> &done)
{
    clearFault();
    if (!initialize())
    {
        done(false);
        return;
    }

    if (hasActiveSession())
        closeRemoteSession();
    clearSessionInfo();

    if (m_account_info.signed_in)
    {
        ensureFreshAccessToken([this, done](bool token_ok)
        {
            if (!token_ok)
            {
                done(false);
                return;
            }

            ensureLinkedAccount([this, done](bool linked_ok)
            {
                if (!linked_ok)
                {
                    done(false);
                    return;
                }

                postCreateSession(done);
            });
        });
        return;
    }

    postCreateSession(done);
}

void
MobileSource::postCreateSession(const std::function<void(bool)> &done)
{
    //The account state, not the caller, decides which auth the request needs
    const SoapAuthMode auth_mode = m_account_info.signed_in
        ? SoapAuthSignedClientAndAccessToken
        : SoapAuthSignedClient;

    QByteArray body;
    QXmlStreamWriter writer(&body);
    writer.writeTextElement(SOAP_NS, QStringLiteral("PublicKey"), QString::fromUtf8(m_public_key_pem));
    writer.writeTextElement(SOAP_NS, QStringLiteral("ClientName"), QSysInfo::machineHostName());
    writer.writeTextElement(SOAP_NS, QStringLiteral("Platform"), QSysInfo::prettyProductName());

    soapCall(QStringLiteral("CreateSession"), body, auth_mode,
        [this, done](const SoapResponse &response)
        {
            if (!response.isOk())
            {
                applyFault(response.fault);
                m_service_ok = false;
                if (m_last_fault_code == QStringLiteral("ACCOUNT_LOCKED"))
                    m_account_info.locked = true;
                emit accountStateChanged();
                done(false);
                return;
            }

            const SessionInfo info = parseSessionInfo(response.body);
            if (!info.isValid())
            {
                setFault(QStringLiteral("INVALID_RESPONSE"), tr("No valid mobile session received."));
                Debug(QS("CreateSession returned no usable session"));
                done(false);
                return;
            }

            Debug(QS("Mobile session created: <%s>", CSTR(info.session_id)));
            m_service_ok = true;
            clearFault();
            applySessionInfo(info);
            connectWebSocket();
            emit scanStatusMessage(tr("Session ready. Scan the QR code with your phone."));
            done(true);
        },
        15000);
}

QImage
MobileSource::qrCodeImage() const
{
    if (m_session_info.qr_image_png.isEmpty())
        return QImage();

    QImage img;
    img.loadFromData(m_session_info.qr_image_png, "PNG");
    return img;
}

void
MobileSource::connectWebSocket()
{
    if (!hasActiveSession() || m_websocket->state() != QAbstractSocket::UnconnectedState)
        return;

    QString ws_url = toServiceUrl(m_session_info.websocket_url, QStringLiteral("wss"));
    if (ws_url.isEmpty())
    {
        //Session endpoint on the service origin
        ws_url = toServiceUrl(QStringLiteral("/ws/%1").arg(m_session_info.session_id), QStringLiteral("wss"));
    }

    m_websocket->open(QUrl(ws_url));
}

void
MobileSource::disconnectWebSocket()
{
    if (m_websocket->state() != QAbstractSocket::UnconnectedState)
        m_websocket->close();
}

void
MobileSource::onWebSocketConnected()
{
    if (!hasActiveSession())
        return;

    Debug(QS("Mobile control channel connected"));

    QJsonObject auth;
    auth[QStringLiteral("type")] = QStringLiteral("auth");
    auth[QStringLiteral("token")] = m_session_info.desktop_session_token;
    m_websocket->sendTextMessage(QString::fromUtf8(QJsonDocument(auth).toJson(QJsonDocument::Compact)));

    emit sessionStateChanged();
}

void
MobileSource::onWebSocketDisconnected()
{
    Debug(QS("Mobile control channel disconnected at %s, scan running=%d close=%d reason=<%s> error=<%s>",
             qPrintable(QDateTime::currentDateTime().toString(Qt::ISODate)),
             static_cast<int>(m_is_scanning),
             static_cast<int>(m_websocket->closeCode()),
             qPrintable(m_websocket->closeReason()),
             qPrintable(m_websocket->errorString())));
    m_service_ok = false;
    setPreviewActive(false);

    if (m_is_scanning)
    {
        m_is_scanning = false;
        m_pending_scan_id.clear();
        emit scanCanceled();
    }

    emit sessionStateChanged();
}

void
MobileSource::onWebSocketTextMessage(const QString &message)
{
    const QJsonObject msg = QJsonDocument::fromJson(message.toUtf8()).object();
    const QString type = msg.value(QStringLiteral("type")).toString();

    if (type == QStringLiteral("mobile_status"))
        Debug(QS("Mobile status payload: %s", qPrintable(message)));

    if (type == QStringLiteral("mobile_connected"))
    {
        m_session_info.mobile_connected = true;
        if (!m_live_preview_active && !m_preview_request_pending)
            startPreview();
        emit scanStatusMessage(tr("Phone connected."));
        emit sessionStateChanged();
        refreshSessionState();
        return;
    }

    if (type == QStringLiteral("mobile_disconnected"))
    {
        m_session_info.mobile_connected = false;
        if (isPreviewActive())
            stopPreview();
        emit scanStatusMessage(tr("Phone disconnected."));
        emit sessionStateChanged();
        refreshSessionState();
        return;
    }

    if (type == QStringLiteral("scan_completed"))
    {
        const QString scan_id = msg.value(QStringLiteral("scan_id")).toString().trimmed();
        Debug(QS("Scan completed on service: <%s>", CSTR(scan_id)));
        m_session_info.last_scan_id = scan_id;
        m_session_info.scan_state = QStringLiteral("completed");
        emit sessionStateChanged();
        refreshSessionState();
        handleScanCompleted(scan_id);
        return;
    }

    if (type == QStringLiteral("scan_aborted"))
    {
        m_is_scanning = false;
        m_pending_scan_id.clear();
        m_session_info.scan_state = QStringLiteral("aborted");
        emit scanCanceled();
        emit sessionStateChanged();
        refreshSessionState();
        return;
    }

    if (type == QStringLiteral("scan_state_changed"))
    {
        const QString state = msg.value(QStringLiteral("state")).toString().trimmed();
        const QString scan_id = msg.value(QStringLiteral("scan_id")).toString().trimmed();

        m_session_info.scan_state = state;
        if (!scan_id.isEmpty())
            m_session_info.last_scan_id = scan_id;

        if (state == QStringLiteral("proceeding"))
            beginActiveScan(scan_id);

        emit sessionStateChanged();
        refreshSessionState();

        if (m_session_info.scan_state == QStringLiteral("failed"))
        {
            m_is_scanning = false;
            m_pending_scan_id.clear();
            emit scanError(msg.value(QStringLiteral("message")).toString().trimmed().isEmpty()
                ? tr("Scan failed on phone side.")
                : msg.value(QStringLiteral("message")).toString().trimmed());
        }
        return;
    }

    if (type == QStringLiteral("error"))
    {
        refreshSessionState();
        const QString error_message = msg.value(QStringLiteral("message")).toString().trimmed();
        emit scanError(error_message.isEmpty() ? tr("The mobile scan service reported an error.") : error_message);
        return;
    }

    if (type == QStringLiteral("mobile_status"))
    {
        //Phone runtime phase; same three fields come back from GetSessionState
        const QString status = msg.value(QStringLiteral("status")).toString().trimmed();
        if (!status.isEmpty())
        {
            m_session_info.mobile_status = status;
            m_session_info.mobile_status_detail = msg.value(QStringLiteral("detail")).toString();
            m_session_info.mobile_last_error = msg.value(QStringLiteral("last_error")).toString();
            const QString activity = msg.value(QStringLiteral("last_activity_at")).toString();
            if (!activity.isEmpty())
                m_session_info.mobile_last_activity_at = QDateTime::fromString(activity, Qt::ISODate);
            emit sessionStateChanged();
        }
        return;
    }

    if (type == QStringLiteral("mobile_error"))
    {
        const QString phase = msg.value(QStringLiteral("phase")).toString().trimmed();
        const QString message = msg.value(QStringLiteral("message")).toString().trimmed();
        Debug(QS("Phone error <%s>: %s", CSTR(phase), CSTR(message)));
        emit scanStatusMessage(message.isEmpty()
            ? tr("Phone reported an error.")
            : tr("Phone: %1").arg(message));
        return;
    }

    if (type == QStringLiteral("session_expiring"))
        emit scanStatusMessage(tr("Session expiring in %1 seconds.").arg(msg.value(QStringLiteral("expires_in_seconds")).toInt()));
    else if (type != QStringLiteral("auth_success"))
        Debug(QS("Unhandled control message type <%s>", CSTR(type)));
}

void
MobileSource::onWebSocketBinaryMessage(const QByteArray &data)
{
    if (data.size() < 9)
        return;

    QImage frame;
    if (frame.loadFromData(data.mid(8), "JPEG"))
        emit previewFrameReady(frame);
}

bool
MobileSource::startScan(const ScanParameters &)
{
    clearFault();
    if (!hasActiveSession())
    {
        emit scanError(tr("No active mobile session. Create a session first."));
        return false;
    }

    if (!m_session_info.mobile_connected)
    {
        emit scanError(tr("Phone is not connected. Scan the QR code first."));
        return false;
    }

    //A scan is already requested or running; a second one would take the
    //pending id away from the first
    if (m_scan_request_pending || m_is_scanning)
        return false;

    QByteArray body;
    QXmlStreamWriter writer(&body);
    writer.writeTextElement(SOAP_NS, QStringLiteral("ColorMode"), QStringLiteral("Color"));
    writer.writeTextElement(SOAP_NS, QStringLiteral("Quality"), QStringLiteral("high"));
    writer.writeTextElement(SOAP_NS, QStringLiteral("Flash"), QStringLiteral("false"));

    const int generation = m_session_generation;
    m_scan_request_pending = true;
    soapCall(QStringLiteral("StartScan"), body, SoapAuthDesktopSession,
        [this, generation](const SoapResponse &response)
        {
            //A reply for a session that has since been replaced is stale; the
            //pending flag was reset together with that session
            if (generation != m_session_generation)
                return;

            m_scan_request_pending = false;

            if (!response.isOk())
            {
                applyFault(response.fault);
                emit scanError(m_last_fault_message.isEmpty() ? tr("Could not start scanning with the phone.") : m_last_fault_message);
                return;
            }

            const QString scan_id = findSoapText(response.body, QStringLiteral("ScanId"));
            if (scan_id.isEmpty())
            {
                emit scanError(tr("Could not start the scan on the phone."));
                return;
            }

            beginActiveScan(scan_id);
            emit sessionStateChanged();
            refreshSessionState();
        },
        15000);
    return true;
}

void
MobileSource::cancelScan()
{
    if (!m_is_scanning || m_pending_scan_id.isEmpty())
        return;

    QByteArray body;
    QXmlStreamWriter writer(&body);
    writer.writeTextElement(SOAP_NS, QStringLiteral("ScanId"), m_pending_scan_id);
    soapCall(QStringLiteral("CancelScan"), body, SoapAuthDesktopSession, nullptr, 5000);
    m_is_scanning = false;
    m_session_info.scan_state = QStringLiteral("aborted");
    m_pending_scan_id.clear();
    emit sessionStateChanged();
    refreshSessionState();
}

void
MobileSource::beginActiveScan(const QString &scan_id)
{
    const QString normalized_id = scan_id.trimmed();
    if (normalized_id.isEmpty())
        return;

    if (m_is_scanning && m_pending_scan_id == normalized_id)
        return;

    if (m_is_scanning)
    {
        Debug(QS("Ignoring scan <%s> while scan <%s> is active",
                 CSTR(normalized_id), CSTR(m_pending_scan_id)));
        return;
    }

    m_pending_scan_id = normalized_id;
    m_is_scanning = true;
    m_session_info.last_scan_id = normalized_id;
    m_session_info.scan_state = QStringLiteral("proceeding");
    emit scanStarted();
}

void
MobileSource::handleScanCompleted(const QString &scan_id)
{
    const int generation = m_session_generation;
    const QString session_id = m_session_info.session_id;

    downloadScanImage(scan_id, [this, generation, session_id, scan_id](const QImage &image)
    {
        //A page from a session that has since been replaced is dropped
        if (generation != m_session_generation)
            return;

        if (image.isNull())
        {
            Debug(QS("Scan image download failed or decoded empty: <%s>", CSTR(scan_id)));
            m_is_scanning = false;
            m_pending_scan_id.clear();
            emit scanError(tr("Could not download the scanned image."));
            return;
        }

        qscan::ScanPageInfo page_info;
        page_info.backend_kind = QStringLiteral("Mobile");
        page_info.backend_details[QStringLiteral("session_id")] = session_id;
        page_info.backend_details[QStringLiteral("scan_id")] = scan_id;

        m_is_scanning = false;
        m_pending_scan_id.clear();
        Debug(QS("Scan image ready: <%s> %dx%d", CSTR(scan_id), image.width(), image.height()));
        emit pageScanned(ScanImage::fromQImage(image), page_info);
        emit scanComplete();
    });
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
    clearFault();
    if (!hasActiveSession())
    {
        emit scanError(tr("Phone preview requires an active mobile session."));
        return false;
    }

    if (m_live_preview_active)
        return true;

    //A start is already on the wire and will announce itself
    if (m_preview_request_pending)
        return true;

    QByteArray body;
    QXmlStreamWriter writer(&body);
    writer.writeTextElement(SOAP_NS, QStringLiteral("Resolution"), QStringLiteral("low"));
    writer.writeTextElement(SOAP_NS, QStringLiteral("Fps"), QStringLiteral("10"));
    writer.writeTextElement(SOAP_NS, QStringLiteral("JpegQuality"), QStringLiteral("50"));

    const int generation = m_session_generation;
    m_preview_request_pending = true;
    m_preview_stop_requested = false;
    soapCall(QStringLiteral("StartPreview"), body, SoapAuthDesktopSession,
        [this, generation](const SoapResponse &response)
        {
            //A reply for a session that has since been replaced is stale
            if (generation != m_session_generation)
                return;

            m_preview_request_pending = false;

            //A stop was asked for while this was on the wire
            if (m_preview_stop_requested)
            {
                m_preview_stop_requested = false;
                soapCall(QStringLiteral("StopPreview"), QByteArray(), SoapAuthDesktopSession, nullptr, 5000);
                setPreviewActive(false);
                emit sessionStateChanged();
                return;
            }

            if (!response.isOk())
            {
                applyFault(response.fault);
                setPreviewActive(false);
                emit scanError(m_last_fault_message.isEmpty() ? tr("Failed to start preview.") : m_last_fault_message);
                return;
            }

            setPreviewActive(true);
            emit sessionStateChanged();
            refreshSessionState();
        },
        10000);
    return true;
}

void
MobileSource::stopPreview()
{
    //A start is in flight: it is undone as soon as it answers
    if (m_preview_request_pending)
    {
        m_preview_stop_requested = true;
        return;
    }

    if (!m_live_preview_active)
        return;

    soapCall(QStringLiteral("StopPreview"), QByteArray(), SoapAuthDesktopSession, nullptr, 5000);
    setPreviewActive(false);
    emit sessionStateChanged();
    refreshSessionState();
}

bool
MobileSource::isPreviewActive() const
{
    return m_live_preview_active;
}

void
MobileSource::onHeartbeatTimer()
{
    if (!hasActiveSession())
        return;

    const int generation = m_session_generation;

    soapCall(QStringLiteral("SessionHeartbeat"), QByteArray(), SoapAuthDesktopSession,
        [this, generation](const SoapResponse &response)
        {
            //The session may have been replaced while this was on the wire
            if (generation != m_session_generation)
                return;

            if (!response.isOk())
            {
                handleServiceFailure(response);
                if (m_last_fault_code == QStringLiteral("ACCOUNT_LOCKED") || m_last_fault_code == QStringLiteral("SESSION_EXPIRED"))
                {
                    m_account_info.locked = (m_last_fault_code == QStringLiteral("ACCOUNT_LOCKED"));
                    clearSessionInfo();
                    emit scanError(m_last_fault_message.isEmpty() ? tr("Mobile session expired.") : m_last_fault_message);
                    emit accountStateChanged();
                }
                if (hasActiveSession())
                {
                    const int next = qMin(m_heartbeat_timer->interval() * 2, 60000);
                    m_heartbeat_timer->setInterval(next);
                    m_heartbeat_timer->start();
                }
                return;
            }

            m_service_ok = true;
            clearFault();
            m_heartbeat_timer->setInterval(5000);
            connectWebSocket();   //retry the control channel if it dropped

            const QString expires_text = findSoapText(response.body, QStringLiteral("ExpiresAt"));
            if (!expires_text.isEmpty())
                m_session_info.expires_at = QDateTime::fromString(expires_text, Qt::ISODate);
            updateSessionRuntime(&m_session_info, response.body);
            setPreviewActive(m_session_info.preview_active);
            emit sessionStateChanged();
            if (hasActiveSession())
                m_heartbeat_timer->start();
        },
        8000);
}

QString
MobileSource::backendUrl() const
{
    return SERVICE_URL.toString();
}

QString
MobileSource::clientUuid() const
{
    return m_client_uuid;
}

MobileSource::AccountInfo
MobileSource::accountInfo() const
{
    return m_account_info;
}

MobileSource::SessionInfo
MobileSource::sessionInfo() const
{
    return m_session_info;
}

bool
MobileSource::hasActiveSession() const
{
    return m_session_info.isValid();
}

bool
MobileSource::isMobileConnected() const
{
    return hasActiveSession() && m_session_info.mobile_connected;
}

bool
MobileSource::isAvailableForScan() const
{
    return hasActiveSession()
        && !isAccountLocked()
        && m_session_info.mobile_connected
        && m_service_ok
        && m_websocket->state() == QAbstractSocket::ConnectedState;
}

bool
MobileSource::isServiceReachable() const
{
    return m_service_ok;
}

bool
MobileSource::hasStoredRefreshToken() const
{
    return !m_refresh_token.trimmed().isEmpty();
}

bool
MobileSource::isSignedIn() const
{
    return m_account_info.signed_in;
}

bool
MobileSource::isAccountLocked() const
{
    return m_account_info.locked;
}

void
MobileSource::clearSessionInfo()
{
    m_session_info = SessionInfo();
    setPreviewActive(false);
    m_is_scanning = false;
    m_service_ok = false;
    m_scan_request_pending = false;
    m_preview_request_pending = false;
    m_preview_stop_requested = false;
    m_pending_scan_id.clear();
    //Anything still on the wire belongs to the session that just ended
    ++m_session_generation;
    disconnectWebSocket();
    updateHeartbeatState();
    emit sessionStateChanged();
}

void
MobileSource::setPreviewActive(bool active)
{
    m_session_info.preview_active = active;
    if (m_live_preview_active == active)
        return;

    m_live_preview_active = active;
    emit previewStateChanged(active);
}

void
MobileSource::clearStoredAccountAuth()
{
    m_refresh_token.clear();
    m_access_token.clear();
    m_access_token_expires_at = QDateTime();
    m_account_info.account_email.clear();
    m_account_info.plan_name.clear();
    m_account_info.recharge_url.clear();
    m_account_info.lock_message.clear();
    m_account_info.credits = 0;
    m_account_info.scan_limit_remaining = -1;
    m_account_info.scans_today = 0;
    m_account_info.scan_limit_daily = -1;
    m_account_info.signed_in = false;
    m_account_info.linked = false;
    m_account_info.locked = false;
    saveAccountState();
    emit accountStateChanged();
}

void
MobileSource::resetIdentity()
{
    clearSessionInfo();
    clearStoredAccountAuth();
    m_client_uuid.clear();
    m_private_key_pem.clear();
    m_public_key_pem.clear();
    m_is_initialized = false;

    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    if (!settings)
        return;

    settings->setVariant("mobile.client_uuid", QString());
    settings->setVariant("mobile.public_key", QString());
    settings->setVariant("mobile.private_key", QString());
    settings->save();
}

bool
MobileSource::isHeartbeatActive() const
{
    return m_heartbeat_active;
}

QString
MobileSource::lastFaultCode() const
{
    return m_last_fault_code;
}

QString
MobileSource::lastFaultMessage() const
{
    return m_last_fault_message;
}

bool
MobileSource::hasIdentityMismatchFault() const
{
    //Server reports identity mismatch through fault codes only
    return m_last_fault_code == QStringLiteral("CLIENT_KEY_MISMATCH")
        || m_last_fault_code == QStringLiteral("DEVICE_KEY_MISMATCH");
}

bool
MobileSource::hasLinkedAccountRequirementFault() const
{
    //AUTH_FAILED covers every auth fault server-side; the reason text is the
    //only discriminator until the server gives this condition its own code
    return m_last_fault_code == QStringLiteral("AUTH_FAILED")
        && m_last_fault_message.compare(QStringLiteral("Access token required"), Qt::CaseInsensitive) == 0;
}

void
MobileSource::updateHeartbeatState()
{
    const bool should_run = hasActiveSession();
    if (should_run)
    {
        if (!m_heartbeat_timer->isActive())
        {
            m_heartbeat_timer->setInterval(5000);
            m_heartbeat_timer->start();
        }
        m_heartbeat_active = true;
        return;
    }

    if (m_heartbeat_timer->isActive())
        m_heartbeat_timer->stop();
    m_heartbeat_active = false;
}

int
runMobileSelfTest(QTextStream &out)
{
    MobileSource mobile_source(QStringLiteral("mobile:anyscan"), QStringLiteral("Mobile phone (QR)"));
    const bool init_ok = mobile_source.initialize();

    if (!init_ok)
    {
        out << "mobile_self_test: init=fail, session=fail\n";
        out << "fault_code=" << mobile_source.lastFaultCode() << "\n";
        out << "fault_message=" << mobile_source.lastFaultMessage() << "\n";
        out.flush();
        return 2;
    }

    int exit_code = -1;
    mobile_source.createSession([&out, &exit_code, &mobile_source](bool session_ok)
    {
        out << "mobile_self_test: init=ok, session=" << (session_ok ? "ok" : "fail") << "\n";

        if (!session_ok)
        {
            out << "fault_code=" << mobile_source.lastFaultCode() << "\n";
            out << "fault_message=" << mobile_source.lastFaultMessage() << "\n";
        }
        else
        {
            const MobileSource::SessionInfo info = mobile_source.sessionInfo();
            out << "session_id=" << info.session_id << "\n";
            out << "join_url=" << info.mobile_join_url << "\n";
        }

        out.flush();
        exit_code = session_ok ? 0 : 2;
        QCoreApplication::exit(exit_code);
    });

    if (exit_code < 0)
        exit_code = QCoreApplication::exec();

    return exit_code;
}
