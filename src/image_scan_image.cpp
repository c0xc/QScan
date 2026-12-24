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

#include <QtGlobal>

#include <QColorSpace>
#include <QFileInfo>
#include <QImageReader>
#include <QRect>

#include <cstring>
#include <limits>
#include <vector>

#ifdef HAVE_PNG
extern "C" {
#include <png.h>
}
#endif

#ifdef HAVE_TIFF
#include <tiffio.h>
#endif

#include "image/scan_image.hpp"

enum class FileFormat
{
    Png,
    Tif,
    Other
};

static FileFormat
fileFormatForSuffix(const QString &suffix)
{
    const QString suffix_lower = suffix.toLower();
    if (suffix_lower == QStringLiteral("png"))
        return FileFormat::Png;
    if (suffix_lower == QStringLiteral("tif") || suffix_lower == QStringLiteral("tiff"))
        return FileFormat::Tif;
    return FileFormat::Other;
}

ScanImage::ScanImage()
         : m_width(0),
           m_height(0),
           m_format(Format()),
           m_resolution_dpi(0)
{
}

ScanImage
ScanImage::fromSamples(Format format,
                       int width,
                       int height,
                       const QByteArray &samples,
                       const QByteArray &icc_profile,
                       int resolution_dpi)
{
    ScanImage image;

    //Reject unsupported geometry, ambiguous or unknown format flags, mismatched buffer
    if (width <= 0 || height <= 0)
        return image;
    const bool is_gray = format.testFlag(FormatGray);
    const bool is_rgb = format.testFlag(FormatRgb);
    const bool is_8bit = format.testFlag(FormatBits8);
    const bool is_16bit = format.testFlag(FormatBits16);
    if (is_gray == is_rgb || is_8bit == is_16bit)
        return image;
    if (format & ~(FormatGray | FormatRgb | FormatBits8 | FormatBits16))
        return image;

    const int channels = is_gray ? 1 : 3;
    const int bits_per_sample = is_16bit ? 16 : 8;
    const int bytes_per_sample = bits_per_sample / 8;
    const qint64 bytes_per_line = (qint64)width * channels * bytes_per_sample;
    const qint64 expected_size = bytes_per_line * height;
    if (bytes_per_line <= 0 || expected_size <= 0 || samples.size() != expected_size)
        return image;

    image.m_width = width;
    image.m_height = height;
    image.m_format = format;
    image.m_samples = samples;
    image.m_icc_profile = icc_profile;
    image.m_resolution_dpi = qMax(0, resolution_dpi);
    return image;
}

ScanImage
ScanImage::fromQImage(const QImage &image)
{
    if (image.isNull())
        return ScanImage();

    //Pick a storable form: direct gray rows, else converted gray or RGB888
    const QImage *source = &image;
    QImage converted;
    Format format = Format();
    if (image.format() == QImage::Format_Grayscale8)
    {
        format = FormatGray | FormatBits8;
    }
    else if (image.format() == QImage::Format_Grayscale16)
    {
        format = FormatGray | FormatBits16;
    }
    else if (image.isGrayscale() && !image.hasAlphaChannel())
    {
        converted = image.convertToFormat(QImage::Format_Grayscale8);
        source = &converted;
        format = FormatGray | FormatBits8;
    }
    else
    {
        converted = image.convertToFormat(QImage::Format_RGB888);
        source = &converted;
        format = FormatRgb | FormatBits8;
    }
    if (source->isNull())
        return ScanImage();

    //Pack source rows as stored samples
    const int channels = format.testFlag(FormatRgb) ? 3 : 1;
    const int bits_per_sample = format.testFlag(FormatBits16) ? 16 : 8;
    const int row_bytes = source->width() * channels * (bits_per_sample / 8);
    QByteArray samples;
    samples.resize(row_bytes * source->height());
    for (int y = 0; y < source->height(); ++y)
    {
        std::memcpy(samples.data() + y * row_bytes,
                    source->constScanLine(y),
                    (size_t)row_bytes);
    }

    //Carry QImage color-space bytes into ScanImage's own ICC storage
    QByteArray icc_profile;
    if (image.colorSpace().isValid())
        icc_profile = image.colorSpace().iccProfile();
    const int resolution_dpi = image.dotsPerMeterX() > 0
        ? qRound((double)image.dotsPerMeterX() * 0.0254) : 0;
    return fromSamples(format, source->width(), source->height(),
                       samples, icc_profile, resolution_dpi);
}

ScanImage
ScanImage::fromPNG(const QString &path, DecodeStatus *status_out)
{
    QByteArray decoded_bytes;
    QByteArray icc_profile;
    Format format = Format();
    int width = 0;
    int height = 0;
    int resolution_dpi = 0;
    DecodeStatus status = DecodeStatus::UnsupportedFormat;

#ifdef HAVE_PNG
    status = [&]() -> DecodeStatus
    {
        FILE *fp = fopen(path.toLocal8Bit().constData(), "rb");
        if (!fp)
            return DecodeStatus::OpenFailed;

        png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
        if (!png)
        {
            fclose(fp);
            return DecodeStatus::ReadFailed;
        }

        //libpng reports decoder errors through longjmp after this point
        png_infop info = png_create_info_struct(png);
        if (!info || setjmp(png_jmpbuf(png)))
        {
            png_destroy_read_struct(&png, info ? &info : nullptr, nullptr);
            fclose(fp);
            return DecodeStatus::ReadFailed;
        }

        png_init_io(png, fp);
        png_read_info(png, info);

        const png_uint_32 png_width = png_get_image_width(png, info);
        const png_uint_32 png_height = png_get_image_height(png, info);
        const int png_bit_depth = png_get_bit_depth(png, info);
        const int color_type = png_get_color_type(png, info);

        //Ancillary chunks carry the ICC profile and the physical resolution
        png_charp icc_name = nullptr;
        int compression_type = 0;
        png_bytep icc_data = nullptr;
        png_uint_32 icc_size = 0;
        if (png_get_iCCP(png, info, &icc_name, &compression_type, &icc_data, &icc_size))
            icc_profile = QByteArray(reinterpret_cast<const char *>(icc_data), (int)icc_size);

        png_uint_32 pixels_per_meter_x = 0;
        png_uint_32 pixels_per_meter_y = 0;
        int phys_unit = 0;
        if (png_get_pHYs(png, info, &pixels_per_meter_x, &pixels_per_meter_y, &phys_unit)
            && phys_unit == PNG_RESOLUTION_METER)
            resolution_dpi = qRound((double)pixels_per_meter_x * 0.0254);

        //Palette and sub-byte gray expand to full samples; alpha stripped
        if (color_type == PNG_COLOR_TYPE_PALETTE)
            png_set_palette_to_rgb(png);
        if (color_type == PNG_COLOR_TYPE_GRAY && png_bit_depth < 8)
            png_set_expand_gray_1_2_4_to_8(png);
        if (png_get_valid(png, info, PNG_INFO_tRNS))
            png_set_tRNS_to_alpha(png);
        if ((color_type & PNG_COLOR_MASK_ALPHA) || png_get_valid(png, info, PNG_INFO_tRNS))
            png_set_strip_alpha(png);

        //File samples are big-endian; the container keeps host byte order
#if Q_BYTE_ORDER == Q_LITTLE_ENDIAN
        if (png_bit_depth == 16)
            png_set_swap(png);
#endif

        png_read_update_info(png, info);

        const int sample_bits = png_get_bit_depth(png, info);
        const int channels = png_get_channels(png, info);
        if ((sample_bits != 8 && sample_bits != 16) || (channels != 1 && channels != 3))
        {
            png_destroy_read_struct(&png, &info, nullptr);
            fclose(fp);
            return DecodeStatus::UnsupportedFormat;
        }

        const qint64 row_bytes = (qint64)png_width * channels * (sample_bits / 8);
        const qint64 total_bytes = row_bytes * (qint64)png_height;
        if (row_bytes <= 0 || total_bytes <= 0
            || total_bytes > (qint64)std::numeric_limits<int>::max())
        {
            png_destroy_read_struct(&png, &info, nullptr);
            fclose(fp);
            return DecodeStatus::UnsupportedFormat;
        }

        decoded_bytes.resize((int)total_bytes);

        //Interlaced PNGs deliver rows in several passes
        const int passes = png_set_interlace_handling(png);
        for (int pass = 0; pass < passes; ++pass)
        {
            for (int y = 0; y < (int)png_height; ++y)
            {
                png_read_row(png, reinterpret_cast<png_bytep>(
                    decoded_bytes.data() + (qint64)y * row_bytes), nullptr);
            }
        }
        png_read_end(png, info);
        png_destroy_read_struct(&png, &info, nullptr);
        fclose(fp);

        format = (channels == 1 ? FormatGray : FormatRgb)
            | (sample_bits == 16 ? FormatBits16 : FormatBits8);
        width = (int)png_width;
        height = (int)png_height;
        return DecodeStatus::Ok;
    }();
#else
    Q_UNUSED(path);
#endif

    if (status_out)
        *status_out = status;
    return fromSamples(format, width, height, decoded_bytes, icc_profile,
                       status == DecodeStatus::Ok ? resolution_dpi : 0);
}

ScanImage
ScanImage::fromTIF(const QString &path, DecodeStatus *status_out)
{
    QByteArray decoded_bytes;
    QByteArray icc_profile;
    Format format = Format();
    int width = 0;
    int height = 0;
    int resolution_dpi = 0;
    DecodeStatus status = DecodeStatus::UnsupportedFormat;

#ifdef HAVE_TIFF
    status = [&]() -> DecodeStatus
    {
        ::TIFF *tiff = TIFFOpen(path.toLocal8Bit().constData(), "r");
        if (!tiff)
            return DecodeStatus::OpenFailed;

        uint32_t pixel_width = 0;
        uint32_t pixel_height = 0;
        uint16_t stored_bits = 0;
        uint16_t samples_per_pixel = 1;
        uint16_t photometric = 0;
        uint16_t planar_config = PLANARCONFIG_CONTIG;
        uint16_t sample_format = SAMPLEFORMAT_UINT;
        uint16_t orientation = ORIENTATION_TOPLEFT;
        TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &pixel_width);
        TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &pixel_height);
        TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &stored_bits);
        TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples_per_pixel);
        TIFFGetField(tiff, TIFFTAG_PHOTOMETRIC, &photometric);
        TIFFGetFieldDefaulted(tiff, TIFFTAG_PLANARCONFIG, &planar_config);
        TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLEFORMAT, &sample_format);
        TIFFGetFieldDefaulted(tiff, TIFFTAG_ORIENTATION, &orientation);

        //Only packed integer gray/rgb scanlines match the container contract
        const bool grayscale = (photometric == PHOTOMETRIC_MINISBLACK);
        const bool rgb = (photometric == PHOTOMETRIC_RGB);
        const int channels = grayscale ? 1 : 3;
        if ((stored_bits != 8 && stored_bits != 16)
            || sample_format != SAMPLEFORMAT_UINT
            || (!grayscale && !rgb)
            || planar_config != PLANARCONFIG_CONTIG
            || samples_per_pixel < channels
            || pixel_width == 0 || pixel_height == 0
            || TIFFIsTiled(tiff)
            || orientation != ORIENTATION_TOPLEFT)
        {
            TIFFClose(tiff);
            return DecodeStatus::UnsupportedFormat;
        }

        const int bytes_per_sample = stored_bits / 8;
        const qint64 dst_row_bytes = (qint64)pixel_width * channels * bytes_per_sample;
        const qint64 total_bytes = dst_row_bytes * (qint64)pixel_height;
        const tmsize_t src_row_bytes = TIFFScanlineSize(tiff);
        if (dst_row_bytes <= 0 || total_bytes <= 0
            || total_bytes > (qint64)std::numeric_limits<int>::max()
            || src_row_bytes <= 0)
        {
            TIFFClose(tiff);
            return DecodeStatus::UnsupportedFormat;
        }

        decoded_bytes.resize((int)total_bytes);
        QByteArray row_buf;
        row_buf.resize((int)src_row_bytes);

        const bool drop_extra_samples = samples_per_pixel > channels;
        for (uint32_t y = 0; y < pixel_height; ++y)
        {
            if (TIFFReadScanline(tiff, row_buf.data(), y) < 0)
            {
                TIFFClose(tiff);
                return DecodeStatus::ReadFailed;
            }

            uchar *dst_row = reinterpret_cast<uchar *>(decoded_bytes.data())
                + (qint64)y * dst_row_bytes;
            const uchar *src_row = reinterpret_cast<const uchar *>(row_buf.constData());
            if (!drop_extra_samples)
            {
                std::memcpy(dst_row, src_row, (size_t)dst_row_bytes);
                continue;
            }

            //Extra channels beyond the color samples are dropped per pixel
            const int dst_pixel_bytes = channels * bytes_per_sample;
            const int src_pixel_bytes = (int)samples_per_pixel * bytes_per_sample;
            for (uint32_t x = 0; x < pixel_width; ++x)
            {
                std::memcpy(dst_row + (qint64)x * dst_pixel_bytes,
                            src_row + (qint64)x * src_pixel_bytes,
                            (size_t)dst_pixel_bytes);
            }
        }

        //ICC profile and resolution come from the first directory's tags
        void *icc_data = nullptr;
        uint32_t icc_size = 0;
        if (TIFFGetField(tiff, TIFFTAG_ICCPROFILE, &icc_size, &icc_data)
            && icc_data && icc_size > 0)
            icc_profile = QByteArray(static_cast<const char *>(icc_data), (int)icc_size);

        float x_resolution = 0.0f;
        uint16_t resolution_unit = RESUNIT_INCH;
        TIFFGetField(tiff, TIFFTAG_XRESOLUTION, &x_resolution);
        TIFFGetFieldDefaulted(tiff, TIFFTAG_RESOLUTIONUNIT, &resolution_unit);
        if (x_resolution > 0.0f)
        {
            if (resolution_unit == RESUNIT_INCH)
                resolution_dpi = qRound(x_resolution);
            else if (resolution_unit == RESUNIT_CENTIMETER)
                resolution_dpi = qRound(x_resolution * 2.54);
        }

        TIFFClose(tiff);

        format = (grayscale ? FormatGray : FormatRgb)
            | (stored_bits == 16 ? FormatBits16 : FormatBits8);
        width = (int)pixel_width;
        height = (int)pixel_height;
        return DecodeStatus::Ok;
    }();
#else
    Q_UNUSED(path);
#endif

    if (status_out)
        *status_out = status;
    return fromSamples(format, width, height, decoded_bytes, icc_profile,
                       status == DecodeStatus::Ok ? resolution_dpi : 0);
}

ScanImage
ScanImage::fromQtImageFile(const QString &path, DecodeStatus *status_out)
{
    DecodeStatus status = DecodeStatus::Ok;
    QImage image;

    QImageReader reader(path);
    reader.setAutoTransform(true);
    image = reader.read();
    if (image.isNull())
        status = (reader.error() == QImageReader::FileNotFoundError)
            ? DecodeStatus::OpenFailed : DecodeStatus::ReadFailed;

    if (status_out)
        *status_out = status;
    return (status == DecodeStatus::Ok) ? fromQImage(image) : ScanImage();
}

ScanImage
ScanImage::fromImageFile(const QString &path, DecodeStatus *status_out)
{
    switch (fileFormatForSuffix(QFileInfo(path).suffix()))
    {
    case FileFormat::Png:
        return fromPNG(path, status_out);
    case FileFormat::Tif:
        return fromTIF(path, status_out);
    case FileFormat::Other:
    default:
        return fromQtImageFile(path, status_out);
    }
}

ScanImage::Format
ScanImage::format() const
{
    return m_format;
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

bool
ScanImage::isGrayscale() const
{
    return m_format.testFlag(FormatGray);
}

bool
ScanImage::hasAlphaChannel() const
{
    return false;
}

int
ScanImage::channelCount() const
{
    if (m_format.testFlag(FormatGray))
        return 1;
    if (m_format.testFlag(FormatRgb))
        return 3;
    return 0;
}

int
ScanImage::bitsPerSample() const
{
    if (m_format.testFlag(FormatBits16))
        return 16;
    if (m_format.testFlag(FormatBits8))
        return 8;
    return 0;
}

int
ScanImage::depth() const
{
    return bitsPerSample() * channelCount();
}

int
ScanImage::bytesPerSample() const
{
    return bitsPerSample() / 8;
}

int
ScanImage::bytesPerLine() const
{
    return m_width * channelCount() * bytesPerSample();
}

int
ScanImage::resolutionDpi() const
{
    return m_resolution_dpi;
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
    if (!m_format.testFlag(FormatBits16))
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

QColorSpace
ScanImage::colorSpace() const
{
    if (m_icc_profile.isEmpty())
        return QColorSpace();

    return QColorSpace::fromIccProfile(m_icc_profile);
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

    //Build validated output carrying the ICC profile
    return fromSamples(m_format, dst_w, dst_h, dst_data, m_icc_profile, m_resolution_dpi);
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

    //Build validated output carrying the ICC profile
    return fromSamples(m_format, rect.width(), rect.height(), dst_data,
                       m_icc_profile, m_resolution_dpi);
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
    const int max_value = (bitsPerSample() == 16) ? 65535 : 255;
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

    //Map source samples through the table into a fresh buffer at native depth
    QByteArray dst_data;
    dst_data.resize(m_samples.size());

    if (bitsPerSample() == 8)
    {
        const uchar *src = reinterpret_cast<const uchar *>(m_samples.constData());
        uchar *dst = reinterpret_cast<uchar *>(dst_data.data());
        for (int i = 0; i < m_samples.size(); ++i)
            dst[i] = (uchar)lut[(size_t)src[i]];
    }
    else
    {
        const int sample_count = m_samples.size() / 2;
        const quint16 *src = reinterpret_cast<const quint16 *>(m_samples.constData());
        quint16 *dst = reinterpret_cast<quint16 *>(dst_data.data());
        for (int i = 0; i < sample_count; ++i)
            dst[i] = lut[(size_t)src[i]];
    }

    return fromSamples(m_format, m_width, m_height, dst_data, m_icc_profile, m_resolution_dpi);
}
