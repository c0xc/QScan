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

#ifndef IMAGE_SCAN_IMAGE_HPP
#define IMAGE_SCAN_IMAGE_HPP

#include <QByteArray>
#include <QColorSpace>
#include <QImage>
#include <QMetaType>
#include <QRect>
#include <QSize>
#include <QString>

class ScanImage
{
public:

    //TODO add output JPEG compression

    enum FormatFlag
    {
        FormatGray = 0x01,
        FormatRgb = 0x02,
        FormatBits8 = 0x04,
        FormatBits16 = 0x08
    };
    Q_DECLARE_FLAGS(Format, FormatFlag)

    enum class DecodeStatus
    {
        Ok,
        OpenFailed,
        UnsupportedFormat,
        ReadFailed
    };

    ScanImage();

    static ScanImage
    fromSamples(Format format,
                int width,
                int height,
                const QByteArray &samples,
                const QByteArray &icc_profile = QByteArray(),
                int resolution_dpi = 0);

    static ScanImage
    fromQImage(const QImage &image);

    //PNG at stored depth; ICC from iCCP, resolution from pHYs; alpha dropped
    //path: local png file
    //status_out: failure category when null returned, may be null
    static ScanImage
    fromPNG(const QString &path,
            DecodeStatus *status_out = nullptr);

    //First TIFF directory at stored depth; ICC from ICCPROFILE, resolution from XRESOLUTION; alpha dropped
    //path: local tif/tiff with top-left contig integer gray/rgb strips
    //status_out: failure category when null returned, may be null
    static ScanImage
    fromTIF(const QString &path,
            DecodeStatus *status_out = nullptr);

    //Any Qt-readable file at 8-bit; EXIF orientation applied; ICC from QImage color space
    //path: local file in a QImageReader-supported format
    //status_out: failure category when null returned, may be null
    static ScanImage
    fromQtImageFile(const QString &path,
                    DecodeStatus *status_out = nullptr);

    //Suffix picks the decoder: png -> fromPNG, tif/tiff -> fromTIF, else fromQtImageFile
    //path: local image file
    //status_out: failure category when null returned, may be null
    static ScanImage
    fromImageFile(const QString &path,
                  DecodeStatus *status_out = nullptr);

    Format
    format() const;

    bool
    isNull() const;

    int
    width() const;

    int
    height() const;

    QSize
    size() const;

    bool
    isGrayscale() const;

    //Container stores no alpha; always false
    bool
    hasAlphaChannel() const;

    int
    channelCount() const;

    int
    bitsPerSample() const;

    int
    depth() const;

    int
    bytesPerSample() const;

    int
    bytesPerLine() const;

    //0 when the image carries no resolution
    int
    resolutionDpi() const;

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

    //Invalid when no stored profile or it does not parse
    QColorSpace
    colorSpace() const;

    ScanImage
    rotated90(int degrees) const;

    ScanImage
    cropped(const QRect &pixel_rect) const;

    ScanImage
    adjusted(int brightness, int contrast) const;

private:

    int m_width;
    int m_height;
    Format m_format;
    QByteArray m_samples;
    QByteArray m_icc_profile;
    int m_resolution_dpi;

};

Q_DECLARE_OPERATORS_FOR_FLAGS(ScanImage::Format)

Q_DECLARE_METATYPE(ScanImage)

#endif //IMAGE_SCAN_IMAGE_HPP
