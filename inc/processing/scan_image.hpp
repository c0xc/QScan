/****************************************************************************
**
** Copyright (C) 2026 Philip Seeger (philip@c0xc.net)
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
** along with QScan.  If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/

#ifndef PROCESSING_SCAN_IMAGE_HPP
#define PROCESSING_SCAN_IMAGE_HPP

#include <QByteArray>
#include <QImage>
#include <QMetaType>
#include <QRect>
#include <QSize>

class ScanImage
{
public:

    enum class Layout
    {
        Gray,
        Rgb
    };

    ScanImage();

    static ScanImage
    fromSamples(Layout layout,
                int width,
                int height,
                int bits_per_sample,
                const QByteArray &samples);

    static ScanImage
    fromQImage(const QImage &image);

    bool
    isNull() const;

    int
    width() const;

    int
    height() const;

    QSize
    size() const;

    Layout
    layout() const;

    bool
    isGrayscale() const;

    int
    channelCount() const;

    int
    bitsPerSample() const;

    int
    bytesPerSample() const;

    int
    bytesPerLine() const;

    const QByteArray &
    samples() const;

    const uchar *
    constScanLine(int y) const;

    const quint16 *
    constScanLine16(int y) const;

    bool
    hasIccProfile() const;

    const QByteArray &
    iccProfile() const;

    void
    setIccProfile(const QByteArray &icc_profile);

    ScanImage
    rotated90(int degrees) const;

    ScanImage
    cropped(const QRect &pixel_rect) const;

    ScanImage
    adjusted(int brightness, int contrast) const;

private:

    int m_width;
    int m_height;
    Layout m_layout;
    int m_bits_per_sample;
    QByteArray m_samples;
    QByteArray m_icc_profile;

};

Q_DECLARE_METATYPE(ScanImage)

#endif //PROCESSING_SCAN_IMAGE_HPP
