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

class QImage;
class ScannedPage;

class PageRenderer
{
public:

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

};

#endif //PROCESSING_PAGE_RENDERER_HPP
