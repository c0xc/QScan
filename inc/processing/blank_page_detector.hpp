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

#ifndef PROCESSING_BLANK_PAGE_DETECTOR_HPP
#define PROCESSING_BLANK_PAGE_DETECTOR_HPP

class QImage;

//Returns true if the image is considered blank (e.g. back side of a duplex ADF page)
//threshold_percent: maximum non-white pixel ratio (0.0-100.0) to still count as blank
//brightness_cutoff: grayscale value above which a pixel counts as white (0-255)
bool isBlankPage(const QImage &image, double threshold_percent = 0.5, int brightness_cutoff = 240);

#endif //PROCESSING_BLANK_PAGE_DETECTOR_HPP
