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

#include <QtMath>

#include <QDebug>
#include <QImage>
#include <QPolygonF>
#include <QTransform>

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

} //namespace

QImage
PageRenderer::renderEditImage(const ScannedPage &page)
{
    const QImage base = page.hasOriginalImage() ? page.originalImage() : page.rawImage();
    if (base.isNull())
        return QImage();

    QImage img = applyRotation90(base, page.rotation());

    if (page.isCameraInput() && page.autoCropApplied() && page.hasCameraDocument())
    {
        QSize rotated_size;
        const QPolygonF quad = mapPolygonRotate90(base.size(), page.cameraDocumentCorners(), page.rotation(), &rotated_size);
        Q_UNUSED(rotated_size);
        img = applyCameraDeskew(img, quad);
    }

    return img;
}

QImage
PageRenderer::renderProcessedImage(const ScannedPage &page)
{
    QImage img = renderEditImage(page);
    if (img.isNull())
    {
        qInfo().noquote()
            << QStringLiteral("[ExportRender] backend=%1 cropMode=%2 cropRect=(%3,%4,%5,%6) edit=null -> processed=null")
                .arg(page.backendKind())
                .arg((int)page.cropMode())
                .arg(page.cropRect().x(), 0, 'f', 4)
                .arg(page.cropRect().y(), 0, 'f', 4)
                .arg(page.cropRect().width(), 0, 'f', 4)
                .arg(page.cropRect().height(), 0, 'f', 4);
        return img;
    }

    if (page.cropMode() == ScannedPage::CropOff)
    {
        qInfo().noquote()
            << QStringLiteral("[ExportRender] backend=%1 cropMode=%2 cropRect=(%3,%4,%5,%6) edit=%7x%8 -> processed=%7x%8 uncropped=crop-off")
                .arg(page.backendKind())
                .arg((int)page.cropMode())
                .arg(page.cropRect().x(), 0, 'f', 4)
                .arg(page.cropRect().y(), 0, 'f', 4)
                .arg(page.cropRect().width(), 0, 'f', 4)
                .arg(page.cropRect().height(), 0, 'f', 4)
                .arg(img.width())
                .arg(img.height());
        return img;
    }

    if (page.isCameraInput() && page.autoCropApplied() && page.hasCameraDocument())
    {
        const QRectF cam_crop = suggestedCropRectNorm(page);
        const QImage cropped = applyCropNorm(img, cam_crop);
        qInfo().noquote()
            << QStringLiteral("[ExportRender] backend=%1 cropMode=%2 cropRect=(%3,%4,%5,%6) camCrop=(%7,%8,%9,%10) edit=%11x%12 -> processed=%13x%14 camera=%15")
                .arg(page.backendKind())
                .arg((int)page.cropMode())
                .arg(page.cropRect().x(), 0, 'f', 4)
                .arg(page.cropRect().y(), 0, 'f', 4)
                .arg(page.cropRect().width(), 0, 'f', 4)
                .arg(page.cropRect().height(), 0, 'f', 4)
                .arg(cam_crop.x(), 0, 'f', 4)
                .arg(cam_crop.y(), 0, 'f', 4)
                .arg(cam_crop.width(), 0, 'f', 4)
                .arg(cam_crop.height(), 0, 'f', 4)
                .arg(img.width())
                .arg(img.height())
                .arg(cropped.width())
                .arg(cropped.height())
                .arg(page.autoCropApplied() ? QStringLiteral("yes") : QStringLiteral("no"));
        return cropped;
    }

    const QImage cropped = applyCropNorm(img, page.cropRect());
    qInfo().noquote()
        << QStringLiteral("[ExportRender] backend=%1 cropMode=%2 cropRect=(%3,%4,%5,%6) edit=%7x%8 -> processed=%9x%10")
            .arg(page.backendKind())
            .arg((int)page.cropMode())
            .arg(page.cropRect().x(), 0, 'f', 4)
            .arg(page.cropRect().y(), 0, 'f', 4)
            .arg(page.cropRect().width(), 0, 'f', 4)
            .arg(page.cropRect().height(), 0, 'f', 4)
            .arg(img.width())
            .arg(img.height())
            .arg(cropped.width())
            .arg(cropped.height());
    return cropped;
}

QRectF
PageRenderer::suggestedCropRectNorm(const ScannedPage &page)
{
    if (!page.isCameraInput())
        return page.cropRect();
    if (!page.hasCameraDocument())
        return unitRect();

    const QImage base = page.hasOriginalImage() ? page.originalImage() : page.rawImage();
    if (base.isNull())
        return unitRect();

    QSize rotated_size;
    const QPolygonF quad = mapPolygonRotate90(base.size(), page.cameraDocumentCorners(), page.rotation(), &rotated_size);
    return mapQuadToSuggestedCropNorm(rotated_size, quad);
}
