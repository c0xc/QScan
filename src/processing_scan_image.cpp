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

#include <QColorSpace>
#include <QRect>

#include <cstring>
#include <vector>

#include "processing/scan_image.hpp"

ScanImage::ScanImage()
         : m_width(0),
           m_height(0),
           m_layout(Layout::Gray),
           m_bits_per_sample(8)
{
}

ScanImage
ScanImage::fromSamples(Layout layout,
                       int width,
                       int height,
                       int bits_per_sample,
                       const QByteArray &samples)
{
    ScanImage image;

    //Reject unsupported geometry, bit depth, or mismatched sample buffer
    if (width <= 0 || height <= 0)
        return image;
    if (bits_per_sample != 8 && bits_per_sample != 16)
        return image;

    const int channels = (layout == Layout::Gray) ? 1 : 3;
    const int bytes_per_sample = bits_per_sample / 8;
    const qint64 bytes_per_line = (qint64)width * channels * bytes_per_sample;
    const qint64 expected_size = bytes_per_line * height;
    if (bytes_per_line <= 0 || expected_size <= 0 || samples.size() != expected_size)
        return image;

    //Store validated geometry and packed sample buffer
    image.m_width = width;
    image.m_height = height;
    image.m_layout = layout;
    image.m_bits_per_sample = bits_per_sample;
    image.m_samples = samples;
    return image;
}

ScanImage
ScanImage::fromQImage(const QImage &image)
{
    ScanImage out;
    if (image.isNull())
        return out;

    //Carry QImage color-space bytes into ScanImage's own ICC storage
    if (image.colorSpace().isValid())
        out.m_icc_profile = image.colorSpace().iccProfile();

    //Gray8 rows copy directly into packed 8-bit samples
    if (image.format() == QImage::Format_Grayscale8)
    {
        out.m_width = image.width();
        out.m_height = image.height();
        out.m_layout = Layout::Gray;
        out.m_bits_per_sample = 8;
        out.m_samples.resize(out.m_width * out.m_height);
        for (int y = 0; y < out.m_height; ++y)
        {
            std::memcpy(out.m_samples.data() + y * out.m_width,
                        image.constScanLine(y),
                        (size_t)out.m_width);
        }
        return out;
    }

    //Gray16 rows retain host-endian 16-bit samples
    if (image.format() == QImage::Format_Grayscale16)
    {
        out.m_width = image.width();
        out.m_height = image.height();
        out.m_layout = Layout::Gray;
        out.m_bits_per_sample = 16;
        const int row_bytes = out.m_width * 2;
        out.m_samples.resize(row_bytes * out.m_height);
        for (int y = 0; y < out.m_height; ++y)
        {
            std::memcpy(out.m_samples.data() + y * row_bytes,
                        image.constScanLine(y),
                        (size_t)row_bytes);
        }
        return out;
    }

    //Other gray images without alpha reduce to 8-bit gray
    if (image.isGrayscale() && !image.hasAlphaChannel())
    {
        const QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
        ScanImage gray_out = fromQImage(gray);
        if (gray_out.m_icc_profile.isEmpty())
            gray_out.m_icc_profile = out.m_icc_profile;
        return gray_out;
    }

    //Everything else converts to packed RGB888
    const QImage rgb = image.convertToFormat(QImage::Format_RGB888);
    if (rgb.isNull())
        return out;

    out.m_width = rgb.width();
    out.m_height = rgb.height();
    out.m_layout = Layout::Rgb;
    out.m_bits_per_sample = 8;
    const int row_bytes = out.m_width * 3;
    out.m_samples.resize(row_bytes * out.m_height);
    for (int y = 0; y < out.m_height; ++y)
    {
        std::memcpy(out.m_samples.data() + y * row_bytes,
                    rgb.constScanLine(y),
                    (size_t)row_bytes);
    }
    return out;
}

bool
ScanImage::isNull() const
{
    return m_width <= 0 || m_height <= 0 || m_samples.isEmpty();
}

int
ScanImage::width() const
{
    return m_width;
}

int
ScanImage::height() const
{
    return m_height;
}

QSize
ScanImage::size() const
{
    return QSize(m_width, m_height);
}

ScanImage::Layout
ScanImage::layout() const
{
    return m_layout;
}

bool
ScanImage::isGrayscale() const
{
    return m_layout == Layout::Gray;
}

int
ScanImage::channelCount() const
{
    return (m_layout == Layout::Gray) ? 1 : 3;
}

int
ScanImage::bitsPerSample() const
{
    return m_bits_per_sample;
}

int
ScanImage::bytesPerSample() const
{
    return m_bits_per_sample / 8;
}

int
ScanImage::bytesPerLine() const
{
    return m_width * channelCount() * bytesPerSample();
}

const QByteArray &
ScanImage::samples() const
{
    return m_samples;
}

const uchar *
ScanImage::constScanLine(int y) const
{
    if (y < 0 || y >= m_height)
        return nullptr;

    return reinterpret_cast<const uchar *>(m_samples.constData()) + y * bytesPerLine();
}

const quint16 *
ScanImage::constScanLine16(int y) const
{
    if (m_bits_per_sample != 16)
        return nullptr;
    if (y < 0 || y >= m_height)
        return nullptr;

    return reinterpret_cast<const quint16 *>(m_samples.constData()) + y * m_width * channelCount();
}

bool
ScanImage::hasIccProfile() const
{
    return !m_icc_profile.isEmpty();
}

const QByteArray &
ScanImage::iccProfile() const
{
    return m_icc_profile;
}

void
ScanImage::setIccProfile(const QByteArray &icc_profile)
{
    m_icc_profile = icc_profile;
}

ScanImage
ScanImage::rotated90(int degrees) const
{
    if (isNull())
        return ScanImage();

    //Normalize rotation into 0/90/180/270 and swap dimensions for quarter turns
    int normalized = degrees % 360;
    if (normalized < 0)
        normalized += 360;
    if (normalized == 0)
        return *this;

    int dst_w = m_width;
    int dst_h = m_height;
    if (normalized == 90 || normalized == 270)
    {
        dst_w = m_height;
        dst_h = m_width;
    }

    //Map each source pixel to its rotated destination position
    const int bytes_per_pixel = channelCount() * bytesPerSample();
    QByteArray dst_data;
    dst_data.resize(dst_w * dst_h * bytes_per_pixel);

    for (int y = 0; y < m_height; ++y)
    {
        const uchar *src_line = constScanLine(y);
        for (int x = 0; x < m_width; ++x)
        {
            int dx = x;
            int dy = y;
            if (normalized == 90)
            {
                dx = m_height - 1 - y;
                dy = x;
            }
            else if (normalized == 180)
            {
                dx = m_width - 1 - x;
                dy = m_height - 1 - y;
            }
            else if (normalized == 270)
            {
                dx = y;
                dy = m_width - 1 - x;
            }
            std::memcpy(dst_data.data() + (dy * dst_w + dx) * bytes_per_pixel,
                        src_line + x * bytes_per_pixel,
                        (size_t)bytes_per_pixel);
        }
    }

    //Build validated output and carry the ICC profile
    ScanImage out = fromSamples(m_layout, dst_w, dst_h, m_bits_per_sample, dst_data);
    out.m_icc_profile = m_icc_profile;
    return out;
}

ScanImage
ScanImage::cropped(const QRect &pixel_rect) const
{
    if (isNull())
        return ScanImage();

    //Clip the requested rectangle to image bounds
    const QRect bounds(0, 0, m_width, m_height);
    const QRect rect = pixel_rect.intersected(bounds);
    if (!rect.isValid() || rect.isEmpty() || rect == bounds)
        return *this;

    //Copy each overlapping source row into a packed destination buffer
    const int bytes_per_pixel = channelCount() * bytesPerSample();
    const int src_row_bytes = bytesPerLine();
    const int dst_row_bytes = rect.width() * bytes_per_pixel;
    QByteArray dst_data;
    dst_data.resize(dst_row_bytes * rect.height());

    for (int y = 0; y < rect.height(); ++y)
    {
        const uchar *src_row = reinterpret_cast<const uchar *>(m_samples.constData())
            + (rect.y() + y) * src_row_bytes + rect.x() * bytes_per_pixel;
        std::memcpy(dst_data.data() + y * dst_row_bytes, src_row, (size_t)dst_row_bytes);
    }

    //Build validated output and carry the ICC profile
    ScanImage out = fromSamples(m_layout, rect.width(), rect.height(), m_bits_per_sample, dst_data);
    out.m_icc_profile = m_icc_profile;
    return out;
}

ScanImage
ScanImage::adjusted(int brightness, int contrast) const
{
    if (isNull())
        return ScanImage();

    //Clamp slider values and skip no-op adjustments
    const int b = qBound(-1000, brightness, 1000);
    const int c = qBound(-1000, contrast, 1000);
    if (b == 0 && c == 0)
        return *this;

    //Build a lookup table scaled to the stored sample depth
    const int max_value = (m_bits_per_sample == 16) ? 65535 : 255;
    const double brightness_offset = ((double)b / 1000.0) * (double)max_value;
    const double contrast_factor = qMax(0.0, 1.0 + ((double)c / 1000.0));

    std::vector<quint16> lut((size_t)max_value + 1);
    for (int i = 0; i <= max_value; ++i)
    {
        const double adjusted = (((double)i - ((double)max_value / 2.0)) * contrast_factor)
            + ((double)max_value / 2.0) + brightness_offset;
        const int rounded = qBound(0, (int)qRound(adjusted), max_value);
        lut[(size_t)i] = (quint16)rounded;
    }

    //Map source samples through the table at their native depth
    ScanImage out = *this;
    out.m_samples.resize(m_samples.size());

    if (m_bits_per_sample == 8)
    {
        const uchar *src = reinterpret_cast<const uchar *>(m_samples.constData());
        uchar *dst = reinterpret_cast<uchar *>(out.m_samples.data());
        for (int i = 0; i < m_samples.size(); ++i)
            dst[i] = (uchar)lut[(size_t)src[i]];
    }
    else
    {
        const int sample_count = m_samples.size() / 2;
        const quint16 *src = reinterpret_cast<const quint16 *>(m_samples.constData());
        quint16 *dst = reinterpret_cast<quint16 *>(out.m_samples.data());
        for (int i = 0; i < sample_count; ++i)
            dst[i] = lut[(size_t)src[i]];
    }

    return out;
}
