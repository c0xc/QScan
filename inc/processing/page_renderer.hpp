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

#ifndef PROCESSING_PAGE_RENDERER_HPP
#define PROCESSING_PAGE_RENDERER_HPP

#include <QRectF>

#include "image/scan_image.hpp"

class QImage;
class QColorSpace;
class ScannedPage;

class PageRenderer
{
public:

    static QImage
    displayImage(const ScanImage &image);

    static ScanImage
    renderEditScanImage(const ScannedPage &page);

    static ScanImage
    renderPreviewScanImage(const ScannedPage &page);

    static ScanImage
    renderProcessedScanImage(const ScannedPage &page);

    static QImage
    renderEditImage(const ScannedPage &page);

    static QImage
    renderPreviewImage(const ScannedPage &page);

    static QImage
    renderProcessedImage(const ScannedPage &page);

    static QImage
    renderThumbnailImage(const ScannedPage &page);

    static QImage
    applyImageAdjustments(const QImage &image, int brightness, int contrast);

    static QRectF
    suggestedCropRectNorm(const ScannedPage &page);

private:

    //Crop in normalized coords; invalid or full-unit crops return input unchanged
    static ScanImage
    applyCropNormScan(const ScanImage &input, const QRectF &crop_norm);

    //16-bit sample reduced to 8-bit display value, rounded
    static uchar
    sample16ToDisplay(quint16 value);

    //Applies space to image; no-op when space invalid or image null
    static void
    assignIccTag(QImage &image, const QColorSpace &space);

};

#endif //PROCESSING_PAGE_RENDERER_HPP
