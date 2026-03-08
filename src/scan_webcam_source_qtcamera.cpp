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

//Qt6 QCamera implementation for webcam capture
#ifdef USE_QTCAMERA

#include <memory>

#include <QCamera>
#include <QMediaCaptureSession>
#include <QVideoSink>
#include <QVideoFrame>
#include <QMediaDevices>
#include <QCameraDevice>
#include <QImage>
#include <QMetaObject>
#include <QVideoFrameFormat>
#include <QOffscreenSurface>
#include <QOpenGLContext>

#include "scan/webcam_backend.hpp"
#include "scan/scan_device_info.hpp"
#include "core/classlogger.hpp"

class QtCameraWebcamBackend : public WebcamBackend
{
public:

    QtCameraWebcamBackend()
    {
    }

    ~QtCameraWebcamBackend() override
    {
        //Stop stream before QObject teardown
        stopPreview();
    }

    bool
    initialize(const QString &device_id) override
    {
        //Parse device ID - strip protocol prefix
        QString raw_id = device_id;
        if (raw_id.startsWith(QStringLiteral("qcamera:")))
            raw_id = raw_id.mid(QStringLiteral("qcamera:").size());
        else if (raw_id.startsWith(QStringLiteral("qtcamera:")))
            raw_id = raw_id.mid(QStringLiteral("qtcamera:").size());

        //Find matching camera device
        QList<QCameraDevice> camera_devices = QMediaDevices::videoInputs();
        QCameraDevice selected_device;

        for (const QCameraDevice &cam_device : camera_devices)
        {
            if (QString::fromUtf8(cam_device.id()) == raw_id)
            {
                selected_device = cam_device;
                break;
            }
        }

        if (selected_device.isNull())
        {
            Debug(QS("FAILED to find camera device with id <%s> (raw=%s)", CSTR(device_id), CSTR(raw_id)));
            return false;
        }

        //Initialize backend state
        m_camera.reset();
        m_video_sink.reset();
        m_capture_session.reset();
        m_last_frame = QVideoFrame();
        m_frame_available = false;
        m_empty_frame_log_count = 0;
        m_device_id = device_id;

        m_camera.reset(new QCamera(selected_device));
        m_video_sink.reset(new QVideoSink());
        m_capture_session.reset(new QMediaCaptureSession());
        m_capture_session->setCamera(m_camera.get());
        m_capture_session->setVideoSink(m_video_sink.get());

        //Connect video frame capture callback
        QObject::connect(
            m_video_sink.get(),
            &QVideoSink::videoFrameChanged,
            [this](const QVideoFrame &frame)
            {
                if (!frame.isValid())
                    return;

                //Store frame - conversion to QImage deferred to calling thread
                //Avoids deadlock when Qt Multimedia lacks GL/RHI backend
                m_last_frame = frame;
                m_frame_available = true;
            }
        );

        //Connect camera state monitoring
        QObject::connect(
            m_camera.get(),
            &QCamera::activeChanged,
            [this](bool active)
            {
                Debug(QS("QtCamera activeChanged: active=%d for <%s>", active ? 1 : 0, CSTR(m_device_id)));
            }
        );

        //Connect error handling
        QObject::connect(
            m_camera.get(),
            &QCamera::errorOccurred,
            [this](QCamera::Error error, const QString &error_string)
            {
                Debug(QS("QtCamera errorOccurred: %d (%s) for <%s>", static_cast<int>(error), CSTR(error_string), CSTR(m_device_id)));
            }
        );

        Debug(QS("Successfully created Qt6 QCamera for <%s>", CSTR(device_id)));
        return true;
    }

    QImage
    captureFrame() override
    {
        //Check for available frame
        if (!m_frame_available)
        {
            m_empty_frame_log_count++;
            if (m_empty_frame_log_count <= 3 || (m_empty_frame_log_count % 30) == 0)
                Debug(QS("No valid video frame available (count=%d)", m_empty_frame_log_count));
            return QImage();
        }

        //Convert frame to QImage in calling thread (not GStreamer callback)
        //Prevents deadlock with broken Qt Multimedia conversion pipeline
        const QImage img = m_last_frame.toImage();
        if (img.isNull())
        {
            if (m_empty_frame_log_count < 10)
            {
                const QVideoFrameFormat fmt = m_last_frame.surfaceFormat();
                Debug(QS("QtCamera frame conversion failed: size=%dx%d pixel_format=%d",
                         fmt.frameWidth(),
                         fmt.frameHeight(),
                         static_cast<int>(fmt.pixelFormat())));
                m_empty_frame_log_count++;
            }
            return QImage();
        }

        m_empty_frame_log_count = 0;
        return img;
    }

    bool
    startPreview() override
    {
        if (!m_camera)
            return false;

        //Reset frame state
        m_last_frame = QVideoFrame();
        m_frame_available = false;
        m_empty_frame_log_count = 0;

        //Start camera via queued connection (thread-safe)
        Debug(QS("QtCamera start(): queueing start for <%s>", CSTR(m_device_id)));
        QMetaObject::invokeMethod(
            m_camera.get(),
            [this]()
            {
                if (m_camera)
                    m_camera->start();
            },
            Qt::QueuedConnection
        );
        return true;
    }

    void
    stopPreview() override
    {
        if (!m_camera)
            return;

        //Stop camera via queued connection (thread-safe)
        QMetaObject::invokeMethod(
            m_camera.get(),
            [this]()
            {
                if (m_camera)
                    m_camera->stop();
            },
            Qt::QueuedConnection
        );
    }

private:
    //Backend state - Qt objects auto-cleaned by unique_ptr
    QString m_device_id;
    std::unique_ptr<QCamera> m_camera;
    std::unique_ptr<QMediaCaptureSession> m_capture_session;
    std::unique_ptr<QVideoSink> m_video_sink;
    QVideoFrame m_last_frame;
    bool m_frame_available = false;
    int m_empty_frame_log_count = 0;

};

//Qt Multimedia functionality check
static bool
isQtMultimediaFunctional()
{
    //Test Qt Multimedia availability (not just headers/libraries present)
    QVideoSink sink_probe;
    QMediaCaptureSession session_probe;
    session_probe.setVideoSink(&sink_probe);

    QOffscreenSurface surface;
    surface.create();
    QOpenGLContext context;
    if (!context.create() || !context.makeCurrent(&surface))
        return false;

    QImage test_img(160, 120, QImage::Format_RGB32);
    test_img.fill(Qt::green);
    QVideoFrame test_frame(test_img);
    if (test_frame.toImage().isNull())
        return false;

    return true;
}

std::unique_ptr<WebcamBackend>
createWebcamBackend_QtCamera()
{
    return std::unique_ptr<WebcamBackend>(new QtCameraWebcamBackend());
}

//Device enumeration
bool
enumerateDevices_QtCamera(QList<ScanDeviceInfo> &devices)
{
    devices.clear();

    Debug(QS("Enumerating Qt6 QCamera devices..."));

    QList<QCameraDevice> camera_devices = QMediaDevices::videoInputs();

    Debug(QS("Found %lld camera device(s)", static_cast<long long>(camera_devices.size())));

    //Verify Qt Multimedia functionality if no cameras found
    if (camera_devices.isEmpty())
    {
        if (!isQtMultimediaFunctional())
        {
            Debug(QS("QtCamera enumeration likely failed due to RHI/GL issues"));
            return false;
        }
        Debug(QS("QtCamera enumeration successful: no cameras detected"));
        return true;
    }

    //Build device list
    for (int i = 0; i < camera_devices.size(); ++i)
    {
        const QCameraDevice &cam_device = camera_devices.at(i);
        const QString raw_id = QString::fromUtf8(cam_device.id());
        const QString identifier = QStringLiteral("qcamera:") + raw_id;
        QString desc = cam_device.description();

        const QString desc_norm = desc.trimmed().toLower();
        if (desc_norm.isEmpty() || desc_norm == QStringLiteral("v4l2"))
            desc = QString("Camera %1").arg(i + 1);

        Debug(QS("Found Qt6 camera [%d]: id=<%s>, description=<%s>",
                 i, CSTR(identifier), CSTR(desc)));

        ScanDeviceInfo info(identifier, desc, ScanDeviceType::CAMERA);
        devices.append(info);
    }

    Debug(QS("Enumeration complete, found %lld Qt6 webcam(s)", static_cast<long long>(devices.size())));

    return true;
}

QList<ScanDeviceInfo>
enumerateDevices_QtCamera()
{
    QList<ScanDeviceInfo> devices;
    enumerateDevices_QtCamera(devices);
    return devices;
}

#endif //USE_QTCAMERA
