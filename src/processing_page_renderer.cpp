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

#include <QColorSpace>
#include <QtMath>

#include <QImage>
#include <QPolygonF>
#include <QRgb>
#include <QTransform>
#include <cstring>

#include "document/scannedpage.hpp"
#include "processing/page_renderer.hpp"

namespace
{

static QTransform
rotationAround(const QPointF &center, qreal deg)
{
    QTransform t;
    t.translate(center.x(), center.y());
    t.rotate(deg);
    t.translate(-center.x(), -center.y());
    return t;
}

struct MappedGeometry
{
    QTransform map_to_output;
    QSize output_size;
};

static MappedGeometry
mapToOutputGeometry(const QSize &input_size, const QTransform &t)
{
    const QRectF src_rect(QPointF(0.0, 0.0), QSizeF(input_size));
    const QRectF mapped = t.mapRect(src_rect);
    const QPointF offset(-mapped.left(), -mapped.top());

    MappedGeometry out;
    out.map_to_output = QTransform::fromTranslate(offset.x(), offset.y()) * t;
    out.output_size = QSize((int)qCeil(mapped.width()), (int)qCeil(mapped.height()));
    return out;
}

static qreal
quadAngleDeg(const QPolygonF &quad)
{
    if (quad.size() != 4)
        return 0.0;

    const QPointF tl = quad[0];
    const QPointF tr = quad[1];
    const QPointF d = tr - tl;
    if (qFuzzyIsNull(d.x()) && qFuzzyIsNull(d.y()))
        return 0.0;

    return qRadiansToDegrees(qAtan2(d.y(), d.x()));
}

static QRectF
unitRect()
{
    return QRectF(0.0, 0.0, 1.0, 1.0);
}

static QRectF
cropRectNormClamped(const QRectF &r)
{
    const QRectF u = unitRect();
    const QRectF out = r.intersected(u);
    if (!out.isValid() || out.isNull())
        return u;
    return out;
}

static QPolygonF
mapPolygonRotate90(const QSize &input_size, const QPolygonF &poly, int degrees, QSize *out_size)
{
    if (!input_size.isValid() || input_size.isEmpty())
    {
        if (out_size)
            *out_size = QSize();
        return QPolygonF();
    }

    if (degrees == 0)
    {
        if (out_size)
            *out_size = input_size;
        return poly;
    }

    QTransform t;
    t.rotate(degrees);
    const MappedGeometry g = mapToOutputGeometry(input_size, t);
    if (out_size)
        *out_size = g.output_size;
    return g.map_to_output.map(poly);
}

static QRectF
mapQuadToSuggestedCropNorm(const QSize &base_size, const QPolygonF &quad)
{
    if (!base_size.isValid() || base_size.isEmpty())
        return unitRect();
    if (quad.size() != 4)
        return unitRect();

    const qreal angle = quadAngleDeg(quad);
    const QPointF center((qreal)base_size.width() / 2.0, (qreal)base_size.height() / 2.0);
    const QTransform t = rotationAround(center, -angle);
    const MappedGeometry g = mapToOutputGeometry(base_size, t);
    if (!g.output_size.isValid() || g.output_size.isEmpty())
        return unitRect();

    const QPolygonF quad_out = g.map_to_output.map(quad);
    QRectF bounds = quad_out.boundingRect();
    const QRectF full(QPointF(0.0, 0.0), QSizeF(g.output_size));
    bounds = bounds.intersected(full);
    if (!bounds.isValid() || bounds.isNull())
        return unitRect();

    QRectF norm;
    norm.setX(bounds.x() / (qreal)g.output_size.width());
    norm.setY(bounds.y() / (qreal)g.output_size.height());
    norm.setWidth(bounds.width() / (qreal)g.output_size.width());
    norm.setHeight(bounds.height() / (qreal)g.output_size.height());
    return cropRectNormClamped(norm);
}

static QImage
applyRotation90(const QImage &input, int degrees)
{
    if (input.isNull())
        return QImage();
    if (degrees == 0)
        return input;

    QTransform t;
    t.rotate(degrees);
    return input.transformed(t);
}

static QImage
applyCameraDeskew(const QImage &input, const QPolygonF &quad)
{
    if (input.isNull())
        return QImage();
    if (quad.size() != 4)
        return input;

    const qreal angle = quadAngleDeg(quad);
    if (qFuzzyIsNull(angle))
        return input;

    const QPointF center((qreal)input.width() / 2.0, (qreal)input.height() / 2.0);
    const QTransform t = rotationAround(center, -angle);
    return input.transformed(t);
}

static QImage
applyCropNorm(const QImage &input, const QRectF &crop_norm)
{
    if (input.isNull())
        return QImage();

    const QRectF u = unitRect();
    if (!crop_norm.isValid() || crop_norm.isNull() || crop_norm == u)
        return input;

    const QRectF clamped = cropRectNormClamped(crop_norm);
    if (clamped == u)
        return input;

    const int x = (int)qRound(clamped.x() * (qreal)input.width());
    const int y = (int)qRound(clamped.y() * (qreal)input.height());
    const int w = (int)qRound(clamped.width() * (qreal)input.width());
    const int h = (int)qRound(clamped.height() * (qreal)input.height());

    const QRect r = QRect(x, y, w, h).intersected(input.rect());
    if (!r.isValid() || r.isNull())
        return input;

    return input.copy(r);
}

static int
clampAdjustmentValue(int value)
{
    return qBound(-1000, value, 1000);
}

static QImage
baseImageForThumbnail(const ScannedPage &page)
{
    const ScanImage &base = page.hasOriginalImage()
        ? page.originalScanImage()
        : page.rawScanImage();
    return PageRenderer::displayImage(base);
}

} //namespace

ScanImage
PageRenderer::applyCropNormScan(const ScanImage &input, const QRectF &crop_norm)
{
    if (input.isNull())
        return ScanImage();

    const QRectF u = unitRect();
    if (!crop_norm.isValid() || crop_norm.isNull() || crop_norm == u)
        return input;

    const QRectF clamped = cropRectNormClamped(crop_norm);
    if (clamped == u)
        return input;

    const int x = (int)qRound(clamped.x() * (qreal)input.width());
    const int y = (int)qRound(clamped.y() * (qreal)input.height());
    const int w = (int)qRound(clamped.width() * (qreal)input.width());
    const int h = (int)qRound(clamped.height() * (qreal)input.height());

    const QRect r = QRect(x, y, w, h).intersected(QRect(0, 0, input.width(), input.height()));
    if (!r.isValid() || r.isNull())
        return input;

    return input.cropped(r);
}

uchar
PageRenderer::sample16ToDisplay(quint16 value)
{
    return (uchar)(((int)value + 128) / 257);
}

void
PageRenderer::assignIccTag(QImage &image, const QByteArray &icc)
{
    if (icc.isEmpty() || image.isNull())
        return;

    const QColorSpace space = QColorSpace::fromIccProfile(icc);
    if (space.isValid())
        image.setColorSpace(space);
}

QImage
PageRenderer::displayImage(const ScanImage &image)
{
    if (image.isNull())
        return QImage();

    const int channels = image.channelCount();
    const QImage::Format format = image.isGrayscale()
        ? QImage::Format_Grayscale8
        : QImage::Format_RGB888;
    QImage out(image.width(), image.height(), format);
    if (out.isNull())
        return QImage();

    const int row_bytes = image.width() * channels;
    if (image.bitsPerSample() == 8)
    {
        for (int y = 0; y < image.height(); ++y)
            std::memcpy(out.scanLine(y), image.constScanLine(y), (size_t)row_bytes);
    }
    else
    {
        for (int y = 0; y < image.height(); ++y)
        {
            const quint16 *src = image.constScanLine16(y);
            uchar *dst = out.scanLine(y);
            const int samples = image.width() * channels;
            for (int i = 0; i < samples; ++i)
                dst[i] = sample16ToDisplay(src[i]);
        }
    }

    assignIccTag(out, image.iccProfile());
    return out;
}

ScanImage
PageRenderer::renderEditScanImage(const ScannedPage &page)
{
    const ScanImage &base = page.hasOriginalImage() ? page.originalScanImage() : page.rawScanImage();
    if (base.isNull())
        return ScanImage();

    ScanImage img = base.rotated90(page.rotation());

    if (page.isCameraInput() && page.autoCropApplied() && page.hasCameraDocument())
    {
        QSize rotated_size;
        const QPolygonF quad = mapPolygonRotate90(base.size(), page.cameraDocumentCorners(), page.rotation(), &rotated_size);
        Q_UNUSED(rotated_size);
        QImage display = displayImage(img);
        display = applyCameraDeskew(display, quad);
        img = ScanImage::fromQImage(display);
    }

    return img;
}

ScanImage
PageRenderer::renderPreviewScanImage(const ScannedPage &page)
{
    ScanImage img = renderEditScanImage(page);
    if (img.isNull())
        return img;

    return img.adjusted(page.scanBrightness(), page.scanContrast());
}

ScanImage
PageRenderer::renderProcessedScanImage(const ScannedPage &page)
{
    ScanImage img = renderPreviewScanImage(page);
    if (img.isNull())
        return img;

    if (page.cropMode() == ScannedPage::CropOff)
        return img;

    if (page.isCameraInput() && page.autoCropApplied() && page.hasCameraDocument())
        return applyCropNormScan(img, suggestedCropRectNorm(page));

    return applyCropNormScan(img, page.cropRect());
}

QImage
PageRenderer::renderEditImage(const ScannedPage &page)
{
    return displayImage(renderEditScanImage(page));
}

QImage
PageRenderer::renderPreviewImage(const ScannedPage &page)
{
    return displayImage(renderPreviewScanImage(page));
}

QImage
PageRenderer::renderProcessedImage(const ScannedPage &page)
{
    return displayImage(renderProcessedScanImage(page));
}

QImage
PageRenderer::renderThumbnailImage(const ScannedPage &page)
{
    return baseImageForThumbnail(page);
}

QImage
PageRenderer::applyImageAdjustments(const QImage &image, int brightness, int contrast)
{
    if (image.isNull())
        return QImage();

    const int clamped_brightness = clampAdjustmentValue(brightness);
    const int clamped_contrast = clampAdjustmentValue(contrast);
    if (clamped_brightness == 0 && clamped_contrast == 0)
        return image;

    const double brightness_offset = ((double)clamped_brightness / 1000.0) * 255.0;
    const double contrast_factor = qMax(0.0, 1.0 + ((double)clamped_contrast / 1000.0));

    uchar lut[256];
    for (int i = 0; i < 256; ++i)
    {
        const double adjusted = (((double)i - 127.5) * contrast_factor) + 127.5 + brightness_offset;
        lut[i] = (uchar)qBound(0, qRound(adjusted), 255);
    }

    if (image.isGrayscale() && !image.hasAlphaChannel())
    {
        QImage out = image.convertToFormat(QImage::Format_Grayscale8);
        for (int y = 0; y < out.height(); ++y)
        {
            uchar *line = out.scanLine(y);
            for (int x = 0; x < out.width(); ++x)
                line[x] = lut[line[x]];
        }

        return out;
    }

    QImage out = image.convertToFormat(image.hasAlphaChannel() ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    for (int y = 0; y < out.height(); ++y)
    {
        QRgb *line = reinterpret_cast<QRgb *>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x)
        {
            const QRgb pixel = line[x];
            line[x] = qRgba(lut[qRed(pixel)], lut[qGreen(pixel)], lut[qBlue(pixel)], qAlpha(pixel));
        }
    }

    return out;
}

QRectF
PageRenderer::suggestedCropRectNorm(const ScannedPage &page)
{
    if (!page.isCameraInput())
        return page.cropRect();
    if (!page.hasCameraDocument())
        return unitRect();

    const ScanImage &base = page.hasOriginalImage()
        ? page.originalScanImage()
        : page.rawScanImage();
    const QImage display = displayImage(base);
    if (display.isNull())
        return unitRect();

    QSize rotated_size;
    const QPolygonF quad = mapPolygonRotate90(display.size(), page.cameraDocumentCorners(), page.rotation(), &rotated_size);
    return mapQuadToSuggestedCropNorm(rotated_size, quad);
}
