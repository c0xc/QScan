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

#include <QFileInfo>

#include "document/scannedpage.hpp"
#include "processing/blank_page_detector.hpp"
#include "processing/page_renderer.hpp"

static quint64
nextPageId()
{
    static quint64 counter = 1;
    return counter++;
}

ScannedPage::ScannedPage()
           : ScannedPage(ScanImage())
{
}

quint64
ScannedPage::id() const
{
    return m_id;
}

ScannedPage::ScannedPage(const QImage &img)
           : ScannedPage(ScanImage::fromQImage(img))
{
}

ScannedPage::ScannedPage(const ScanImage &img)
           : m_id(nextPageId()),
             m_image(img),
             m_camera_document_confidence(0.0),
             m_rotation(0),
             m_crop_rect(0.0, 0.0, 1.0, 1.0),
             m_crop_mode(CropOff),
             m_has_pending_crop(false),
             m_pending_crop_rect(0.0, 0.0, 1.0, 1.0),
             m_lock_pending_crop(false),
             m_auto_crop_applied(false),
             m_scan_resolution_dpi(0),
             m_scan_brightness(0),
             m_scan_contrast(0),
             m_scan_area_mm(),
             m_auto_page_size(false),
             m_detect_page_size(false),
             m_used_adf(false),
             m_used_duplex(false),
             m_reported_document_size_valid(false),
             m_reported_document_size_mm(),
             m_reported_paper_name(),
             m_backend_kind(),
             m_backend_details(),
             m_effective_resolution_valid(false),
             m_effective_resolution_dpi(0),
             m_effective_color_mode_valid(false),
             m_effective_color_mode()
{
    m_scan_time = QDateTime::currentDateTime();
}

ScannedPage
ScannedPage::fromImageFile(const QString &path, ScanImage::DecodeStatus *status_out)
{
    const ScanImage image = ScanImage::fromImageFile(path, status_out);
    if (image.isNull())
        return ScannedPage();

    ScannedPage page(image);
    page.setSourceDescription(QStringLiteral("Image: %1")
        .arg(QFileInfo(path).absoluteFilePath()));
    if (image.resolutionDpi() > 0)
        page.setEffectiveResolutionDpi(image.resolutionDpi());
    return page;
}

void
ScannedPage::setAutoCropApplied(bool applied)
{
    m_auto_crop_applied = applied;
}

bool
ScannedPage::autoCropApplied() const
{
    return m_auto_crop_applied;
}

void
ScannedPage::setImage(const QImage &img)
{
    m_image = ScanImage::fromQImage(img);
}

void
ScannedPage::setImage(const ScanImage &img)
{
    m_image = img;
}

void
ScannedPage::setOriginalImage(const QImage &img)
{
    m_original_image = ScanImage::fromQImage(img);
}

void
ScannedPage::setOriginalImage(const ScanImage &img)
{
    m_original_image = img;
}

bool
ScannedPage::hasOriginalImage() const
{
    return !m_original_image.isNull();
}

QImage
ScannedPage::originalImage() const
{
    return PageRenderer::displayImage(m_original_image);
}

const ScanImage &
ScannedPage::originalScanImage() const
{
    return m_original_image;
}

const ScanImage &
ScannedPage::rawScanImage() const
{
    return m_image;
}

QImage
ScannedPage::rawImage() const
{
    return PageRenderer::displayImage(m_image);
}

ScanImage
ScannedPage::processedScanImage() const
{
    return PageRenderer::renderProcessedScanImage(*this);
}

QImage
ScannedPage::processedImage() const
{
    return PageRenderer::renderProcessedImage(*this);
}

QImage
ScannedPage::previewImage() const
{
    return PageRenderer::renderPreviewImage(*this);
}

QImage
ScannedPage::rotatedImage() const
{
    return currentImage();
}

bool
ScannedPage::isCameraInput() const
{
    return m_backend_kind == QStringLiteral("Webcam");
}

QImage
ScannedPage::currentImage() const
{
    return PageRenderer::renderEditImage(*this);
}

void
ScannedPage::setCameraDocumentCorners(const QPolygonF &corners, double confidence)
{
    m_camera_document_corners = corners;
    m_camera_document_confidence = confidence;
}

void
ScannedPage::clearCameraDocument()
{
    m_camera_document_corners.clear();
    m_camera_document_confidence = 0.0;
}

bool
ScannedPage::hasCameraDocument() const
{
    return m_camera_document_confidence > 0.0 && m_camera_document_corners.size() == 4;
}

QPolygonF
ScannedPage::cameraDocumentCorners() const
{
    return m_camera_document_corners;
}

double
ScannedPage::cameraDocumentConfidence() const
{
    return m_camera_document_confidence;
}

QSize
ScannedPage::pixelSize() const
{
    return m_image.size();
}

int
ScannedPage::imageDepthBits() const
{
    return m_image.depth();
}

int
ScannedPage::bytesPerLine() const
{
    return m_image.bytesPerLine();
}

bool
ScannedPage::hasAlphaChannel() const
{
    return false;
}

bool
ScannedPage::isGrayscale() const
{
    return m_image.isGrayscale();
}

int
ScannedPage::imageFormat() const
{
    return (int)PageRenderer::displayImage(m_image).format();
}

QString
ScannedPage::imageFormatName() const
{
    if (m_image.isNull())
        return QStringLiteral("Invalid");

    QString name = m_image.isGrayscale() ? QStringLiteral("Gray") : QStringLiteral("RGB");
    name += QString::number(m_image.bitsPerSample());
    return name;
}

QString
ScannedPage::imageColorSummary() const
{
    const QString cs = m_image.hasIccProfile()
        ? QStringLiteral("embedded-%1-bytes").arg(m_image.iccProfile().size())
        : QStringLiteral("N/A");

    return QStringLiteral("%1×%2 px · %3 bits/sample · %4 channels · %5 · icc:%6")
        .arg(m_image.width())
        .arg(m_image.height())
        .arg(m_image.bitsPerSample())
        .arg(m_image.channelCount())
        .arg(imageFormatName())
        .arg(cs);
}

void
ScannedPage::setRotation(int degrees)
{
    m_rotation = degrees;
}

int
ScannedPage::rotation() const
{
    return m_rotation;
}

void
ScannedPage::setCropRect(const QRectF &rect)
{
    m_crop_rect = rect;
}

QRectF
ScannedPage::cropRect() const
{
    return m_crop_rect;
}

void
ScannedPage::setCropMode(CropMode mode)
{
    m_crop_mode = mode;
}

ScannedPage::CropMode
ScannedPage::cropMode() const
{
    return m_crop_mode;
}

void
ScannedPage::setPendingCrop(const QRectF &rect, bool lock_next_auto_crop)
{
    const QRectF unit(0.0, 0.0, 1.0, 1.0);
    const QRectF clamped = rect.intersected(unit);
    if (!clamped.isValid() || clamped == unit)
    {
        clearPendingCrop();
        return;
    }

    m_pending_crop_rect = clamped;
    m_has_pending_crop = true;
    m_lock_pending_crop = lock_next_auto_crop;
}

void
ScannedPage::clearPendingCrop()
{
    m_has_pending_crop = false;
    m_pending_crop_rect = QRectF(0.0, 0.0, 1.0, 1.0);
    m_lock_pending_crop = false;
}

bool
ScannedPage::hasPendingCrop() const
{
    return m_has_pending_crop;
}

QRectF
ScannedPage::pendingCrop() const
{
    return m_pending_crop_rect;
}

bool
ScannedPage::lockPendingCrop() const
{
    return m_lock_pending_crop;
}

bool
ScannedPage::hasHiddenExportModifications() const
{
    const QRectF unit(0.0, 0.0, 1.0, 1.0);

    if (m_scan_brightness != 0 || m_scan_contrast != 0)
        return true;

    if (isCameraInput())
        return m_crop_mode != CropOff && m_auto_crop_applied && hasCameraDocument();

    return m_crop_mode != CropOff && m_crop_rect.isValid() && m_crop_rect != unit;
}

QPixmap
ScannedPage::thumbnail(const QSize &size) const
{
    QImage img = PageRenderer::renderThumbnailImage(*this);
    if (img.isNull())
        return QPixmap();

    return QPixmap::fromImage(img.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

void
ScannedPage::setScanTime(const QDateTime &time)
{
    m_scan_time = time;
}

QDateTime
ScannedPage::scanTime() const
{
    return m_scan_time;
}

void
ScannedPage::setSourceName(const QString &name)
{
    m_source_name = name;
}

QString
ScannedPage::sourceName() const
{
    return m_source_name;
}

void
ScannedPage::setSourceDescription(const QString &description)
{
    m_source_description = description;
}

QString
ScannedPage::sourceDescription() const
{
    return m_source_description;
}

void
ScannedPage::setScanResolutionDpi(int dpi)
{
    m_scan_resolution_dpi = dpi;
}

int
ScannedPage::scanResolutionDpi() const
{
    return m_scan_resolution_dpi;
}

void
ScannedPage::setScanColorMode(const QString &mode)
{
    m_scan_color_mode = mode;
}

QString
ScannedPage::scanColorMode() const
{
    return m_scan_color_mode;
}

void
ScannedPage::setScanBrightness(int value)
{
    m_scan_brightness = value;
}

int
ScannedPage::scanBrightness() const
{
    return m_scan_brightness;
}

void
ScannedPage::setScanContrast(int value)
{
    m_scan_contrast = value;
}

int
ScannedPage::scanContrast() const
{
    return m_scan_contrast;
}

void
ScannedPage::setScanAreaMm(const QSizeF &mm_size)
{
    m_scan_area_mm = mm_size;
}

QSizeF
ScannedPage::scanAreaMm() const
{
    return m_scan_area_mm;
}

void
ScannedPage::setAutoPageSize(bool enabled)
{
    m_auto_page_size = enabled;
}

bool
ScannedPage::autoPageSize() const
{
    return m_auto_page_size;
}

void
ScannedPage::setDetectPageSize(bool enabled)
{
    m_detect_page_size = enabled;
}

bool
ScannedPage::detectPageSize() const
{
    return m_detect_page_size;
}

bool
ScannedPage::hasRequest() const
{
    return m_detect_page_size || m_auto_page_size || !m_scan_area_mm.isEmpty()
        || m_scan_resolution_dpi > 0 || !m_scan_color_mode.isEmpty();
}

void
ScannedPage::setUsedAdf(bool enabled)
{
    m_used_adf = enabled;
}

bool
ScannedPage::usedAdf() const
{
    return m_used_adf;
}

void
ScannedPage::setUsedDuplex(bool enabled)
{
    m_used_duplex = enabled;
}

bool
ScannedPage::usedDuplex() const
{
    return m_used_duplex;
}

void
ScannedPage::setReportedDocumentSizeMm(const QSizeF &mm_size, const QString &paper_name)
{
    m_reported_document_size_valid = !mm_size.isEmpty();
    m_reported_document_size_mm = mm_size;
    m_reported_paper_name = paper_name;
}

bool
ScannedPage::hasReportedDocumentSize() const
{
    return m_reported_document_size_valid;
}

QSizeF
ScannedPage::reportedDocumentSizeMm() const
{
    return m_reported_document_size_mm;
}

QString
ScannedPage::reportedPaperName() const
{
    return m_reported_paper_name;
}

void
ScannedPage::setBackendKind(const QString &kind)
{
    m_backend_kind = kind;
}

QString
ScannedPage::backendKind() const
{
    return m_backend_kind;
}

void
ScannedPage::setBackendDetails(const QVariantMap &details)
{
    m_backend_details = details;
}

QVariantMap
ScannedPage::backendDetails() const
{
    return m_backend_details;
}

void
ScannedPage::setEffectiveResolutionDpi(int dpi)
{
    m_effective_resolution_valid = (dpi > 0);
    m_effective_resolution_dpi = dpi;
}

bool
ScannedPage::hasEffectiveResolutionDpi() const
{
    return m_effective_resolution_valid;
}

int
ScannedPage::effectiveResolutionDpi() const
{
    return m_effective_resolution_dpi;
}

QSizeF
ScannedPage::physicalSizeMm(const QSize &pixel_size) const
{
    if (!hasEffectiveResolutionDpi() || pixel_size.isEmpty())
        return QSizeF();

    const qreal dpi = effectiveResolutionDpi();
    return QSizeF(pixel_size.width() * 25.4 / dpi,
                  pixel_size.height() * 25.4 / dpi);
}

void
ScannedPage::setEffectiveColorMode(const QString &mode)
{
    m_effective_color_mode_valid = !mode.isEmpty();
    m_effective_color_mode = mode;
}

bool
ScannedPage::hasEffectiveColorMode() const
{
    return m_effective_color_mode_valid;
}

QString
ScannedPage::effectiveColorMode() const
{
    return m_effective_color_mode;
}

bool
ScannedPage::isBlank(double threshold_percent, int brightness_cutoff) const
{
    return isBlankPage(rawImage(), threshold_percent, brightness_cutoff);
}
