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

#include <QImage>

#include "processing/blank_page_detector.hpp"

bool
isBlankPage(const QImage &image, double threshold_percent, int brightness_cutoff)
{
    //Guard: null or zero-size images are treated as blank
    if (image.isNull())
        return true;

    //Grayscale conversion
    //Format_Grayscale8 gives one byte per pixel, direct scanline access below
    const QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
    const int w = gray.width();
    const int h = gray.height();
    const qint64 total = (qint64)w * h;
    if (total == 0)
        return true;

    //Count non-white pixels
    //A pixel is "white" if its grayscale value >= brightness_cutoff (default 240)
    //Anything darker is content
    qint64 non_white = 0;
    for (int y = 0; y < h; ++y)
    {
        const uchar *row = gray.constScanLine(y);
        for (int x = 0; x < w; ++x)
        {
            if (row[x] < brightness_cutoff)
                ++non_white;
        }
    }

    //Threshold check
    //ratio is the percentage of non-white pixels (0.0 = fully white, 100.0 = fully dark)
    //Page is blank if content coverage does not exceed threshold_percent
    const double ratio = 100.0 * (double)non_white / (double)total;
    return ratio <= threshold_percent;
}
