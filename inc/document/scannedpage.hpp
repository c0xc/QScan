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

#ifndef DOCUMENT_SCANNEDPAGE_HPP
#define DOCUMENT_SCANNEDPAGE_HPP

#include <QImage>
#include <QPixmap>
#include <QDateTime>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVariantMap>
#include <QPolygonF>

#include "image/scan_image.hpp"

/**
 * Represents a single scanned page with its image and metadata.
 * Stores the raw image plus transformation info (rotation, crop, scan adjustments).
 * Some of those attributes may be unused, unnecessary or bogus.
 */
class ScannedPage
{
public:

    enum CropMode
    {
        CropOff = 0,
        CropAuto = 1,
        CropManual = 2
    };

    ScannedPage();

    ScannedPage(const QImage &img);

    ScannedPage(const ScanImage &img);

    //Local image file decoded at stored depth/ICC, resolution from file
    //status_out: failure category when empty page returned, may be null
    static ScannedPage
    fromImageFile(const QString &path,
                  ScanImage::DecodeStatus *status_out = nullptr);

    //stable id, assigned once at creation
    quint64
    id() const;

    void
    setAutoCropApplied(bool applied);

    bool
    autoCropApplied() const;

    /**
     * Set the raw scanned image.
     */
    void
    setImage(const QImage &img);

    void
    setImage(const ScanImage &img);

    //Optional: keep an unmodified original image for camera input
    //This is stored to avoid throwing away raw data too early
    void
    setOriginalImage(const QImage &img);

    void
    setOriginalImage(const ScanImage &img);

    bool
    hasOriginalImage() const;

    QImage
    originalImage() const;

    //Full-depth stored original; empty when absent
    const ScanImage &
    originalScanImage() const;

    //Full-depth stored page image
    const ScanImage &
    rawScanImage() const;

    //Full-depth page with rotation, adjustments, crop
    ScanImage
    processedScanImage() const;

    void
    setCameraDocumentCorners(const QPolygonF &corners, double confidence);

    void
    clearCameraDocument();

    bool
    hasCameraDocument() const;

    QPolygonF
    cameraDocumentCorners() const;

    double
    cameraDocumentConfidence() const;

    /**
     * Get the raw scanned image (without transformations).
     */
    QImage
    rawImage() const;

    /**
     * Get the processed image with rotation and crop applied.
     */
    QImage
    processedImage() const;

    /**
     * Get the image shown in the main preview.
     * Rotation and scan-time adjustments are applied, crop is not.
     */
    QImage
    previewImage() const;

    /**
    * Get the image in edit space.
    * Rotation applied, crop and scan-time adjustments not applied.
    * Used for preview and crop overlay editing.
    * 
    * The caller should not need to know which transforms exist.
     */
    QImage
    currentImage() const;

    /**
    * Compatibility alias for currentImage.
    */
    QImage
    rotatedImage() const;

    bool
    isCameraInput() const;

    QSize
    pixelSize() const;

    int
    imageDepthBits() const;

    int
    bytesPerLine() const;

    bool
    hasAlphaChannel() const;

    bool
    isGrayscale() const;

    int
    imageFormat() const;

    QString
    imageFormatName() const; //TODO

    QString
    imageColorSummary() const; //TODO

    /**
     * Set rotation angle in degrees (0, 90, 180, 270).
     */
    void
    setRotation(int degrees);

    /**
     * Get rotation angle.
     */
    int
    rotation() const;

    /**
     * Set crop rectangle in normalized coordinates (0.0-1.0).
     */
    void
    setCropRect(const QRectF &rect);

    /**
     * Get crop rectangle.
     */
    QRectF
    cropRect() const;

    void
    setCropMode(CropMode mode);

    CropMode
    cropMode() const;

    void
    setPendingCrop(const QRectF &rect, bool lock_next_auto_crop);

    void
    clearPendingCrop();

    bool
    hasPendingCrop() const;

    QRectF
    pendingCrop() const;

    bool
    lockPendingCrop() const;

    bool
    hasHiddenExportModifications() const;

    /**
        * Generate a thumbnail of the original page image.
     */
    QPixmap
    thumbnail(const QSize &size) const;

    /**
     * Set scan timestamp.
     */
    void
    setScanTime(const QDateTime &time);

    /**
     * Get scan timestamp.
     */
    QDateTime
    scanTime() const;

    /**
     * Set source scanner name.
     */
    void
    setSourceName(const QString &name);

    /**
     * Get source scanner name.
     */
    QString
    sourceName() const;

    void
    setSourceDescription(const QString &description);

    QString
    sourceDescription() const;

    void
    setScanResolutionDpi(int dpi);

    int
    scanResolutionDpi() const;

    void
    setScanColorMode(const QString &mode);

    QString
    scanColorMode() const;

    void
    setScanBrightness(int value);

    int
    scanBrightness() const;

    void
    setScanContrast(int value);

    int
    scanContrast() const;

    void
    setScanAreaMm(const QSizeF &mm_size);

    QSizeF
    scanAreaMm() const;

    void
    setAutoPageSize(bool enabled);

    bool
    autoPageSize() const;

    void
    setDetectPageSize(bool enabled);

    bool
    detectPageSize() const;

    //True when scan-request page size, resolution or mode is set
    bool
    hasRequest() const;

    void
    setUsedAdf(bool enabled);

    bool
    usedAdf() const;

    void
    setUsedDuplex(bool enabled);

    bool
    usedDuplex() const;

    void
    setReportedDocumentSizeMm(const QSizeF &mm_size, const QString &paper_name);

    bool
    hasReportedDocumentSize() const;

    QSizeF
    reportedDocumentSizeMm() const;

    QString
    reportedPaperName() const;

    void
    setBackendKind(const QString &kind);

    QString
    backendKind() const;

    void
    setBackendDetails(const QVariantMap &details);

    QVariantMap
    backendDetails() const;

    void
    setEffectiveResolutionDpi(int dpi);

    bool
    hasEffectiveResolutionDpi() const;

    int
    effectiveResolutionDpi() const;

    //physicalSizeMm(pixel_size) -> mm
    //Pixel dimensions at the backend-reported dpi
    //e.g. QSize(2480,3508) at 300 dpi -> QSizeF(210.0,297.0)
    //Empty when the backend reported no dpi
    QSizeF
    physicalSizeMm(const QSize &pixel_size) const;

    void
    setEffectiveColorMode(const QString &mode);

    bool
    hasEffectiveColorMode() const;

    QString
    effectiveColorMode() const;

    //Convenience wrapper: delegates to isBlankPage() from blank_page_detector.hpp
    bool
    isBlank(double threshold_percent = 0.5, int brightness_cutoff = 240) const;

private:

    quint64 m_id; //TODO uuid
    ScanImage m_image;
    ScanImage m_original_image;
    QPolygonF m_camera_document_corners;
    double m_camera_document_confidence;
    int m_rotation;         //0, 90, 180, 270
    QRectF m_crop_rect;     //normalized (0.0-1.0)
    CropMode m_crop_mode;
    bool m_has_pending_crop;
    QRectF m_pending_crop_rect;
    bool m_lock_pending_crop;
    QDateTime m_scan_time;
    QString m_source_name;
    QString m_source_description;

    bool m_auto_crop_applied;

    int m_scan_resolution_dpi;
    QString m_scan_color_mode;
    int m_scan_brightness;
    int m_scan_contrast;
    QSizeF m_scan_area_mm;
    bool m_auto_page_size;
    bool m_detect_page_size;
    bool m_used_adf;
    bool m_used_duplex;

    bool m_reported_document_size_valid;
    QSizeF m_reported_document_size_mm;
    QString m_reported_paper_name;

    QString m_backend_kind;
    QVariantMap m_backend_details;

    bool m_effective_resolution_valid;
    int m_effective_resolution_dpi;

    bool m_effective_color_mode_valid;
    QString m_effective_color_mode;

};

#endif //DOCUMENT_SCANNEDPAGE_HPP
