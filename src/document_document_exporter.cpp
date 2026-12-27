/****************************************************************************
**
** Copyright (C) 2026 Philip Seeger (p@c0xc.net)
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

#include "document/documentexporter.hpp"
#include "core/classlogger.hpp"
#include "processing/page_renderer.hpp"

#include <cstdlib>
#include <cstring>
#include <setjmp.h>
#include <utility>
#include <vector>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QPainter>
#include <QPdfWriter>
#include <QStringList>
#include <QTemporaryFile>
#include <QtEndian>

#ifdef HAVE_PNG
extern "C" {
#include <png.h>
}

struct PngErrorContext
{
    char message[256] = {};
};

extern "C" void
pngErrorExit(png_structp png, png_const_charp message)
{
    PngErrorContext *context =
        static_cast<PngErrorContext *>(png_get_error_ptr(png));
    if (context)
    {
        std::strncpy(context->message, message ? message : "",
                     sizeof(context->message) - 1);
        context->message[sizeof(context->message) - 1] = '\0';
    }
    longjmp(png_jmpbuf(png), 1);
}
#endif

#ifdef HAVE_JPEG
extern "C" {
#include <jpeglib.h>
}
#endif

#if QT_VERSION >= QT_VERSION_CHECK(5, 3, 0)
#include <QPageLayout>
#include <QPageSize>
#endif

#ifdef HAVE_TIFF
#include <tiffio.h>
#endif

#ifdef HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFExc.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFWriter.hh>
#include <exception>
#include <string>
#endif

#ifdef HAVE_QPDF
//Compat wrapper: newUnicodeString() was added in qpdf 8.4.0.
//Older versions (Rocky 8: 7.1.1) only have newString(); encode as UTF-16BE with
//BOM so non-ASCII characters survive on both old and new qpdf.
static inline QPDFObjectHandle
pdfStr(const std::string &utf8)
{
#ifdef HAVE_QPDF_UNICODE_STRING
    return QPDFObjectHandle::newUnicodeString(utf8);
#else
    //Manual UTF-16BE with BOM for PDF Unicode string encoding (PDF spec §7.9.2.2)
    const QString qs = QString::fromUtf8(utf8.c_str());
    const QList<uint> ucs4 = qs.toUcs4();
    QByteArray raw;
    raw.reserve(2 + ucs4.size() * 2);
    raw.append('\xfe'); raw.append('\xff');
    for (uint cp : ucs4)
    {
        //Basic Multilingual Plane only; surrogate pairs not needed for metadata
        const ushort u = static_cast<ushort>(cp & 0xffff);
        raw.append(static_cast<char>((u >> 8) & 0xff));
        raw.append(static_cast<char>(u & 0xff));
    }
    return QPDFObjectHandle::newString(std::string(raw.data(), raw.size()));
#endif
}
#endif

namespace //TODO fix
{

static QString
lowerSuffix(const QString &path)
{
    const QString s = QFileInfo(path).suffix().trimmed().toLower();
    return s;
}

static QString
formatNameForExport(DocumentExporter::ExportFormat format)
{
    switch (format)
    {
        case DocumentExporter::JPG: return QStringLiteral("jpg");
        case DocumentExporter::PNG: return QStringLiteral("png");
        case DocumentExporter::TIFF: return QStringLiteral("tiff");
        default: break;
    }
    return QString();
}

//Sorted unique user-facing scanner labels from all pages
static QStringList
documentScannerLabels(const Document &doc)
{
    QStringList labels;
    for (const ScannedPage &page : doc.pages())
    {
        const QString description = page.sourceDescription().trimmed();
        if (!description.isEmpty() && !labels.contains(description))
            labels << description;
    }
    labels.sort();
    return labels;
}

//Sorted unique scan backends from all pages
static QStringList
documentScanBackends(const Document &doc)
{
    QStringList backends;
    for (const ScannedPage &page : doc.pages())
    {
        const QString backend = page.backendKind().trimmed();
        if (!backend.isEmpty() && !backends.contains(backend))
            backends << backend;
    }
    backends.sort();
    return backends;
}

//Keywords value from collected scan facts
static QString
keywordsValue(const QStringList &scanner_labels,
              const QStringList &scan_backends)
{
    QStringList keywords;
    keywords << QStringLiteral("QScan");
    if (!scanner_labels.isEmpty())
        keywords << QStringLiteral("scanner=%1").arg(scanner_labels.join(QStringLiteral("; ")));
    if (!scan_backends.isEmpty())
        keywords << QStringLiteral("backend=%1").arg(scan_backends.join(QStringLiteral("; ")));
    return keywords.join(QStringLiteral("; "));
}

static QString
formatPdfDateUtc(const QDateTime &dt)
{
    if (!dt.isValid())
        return QString();

    const QDateTime utc = dt.toUTC();
    return QStringLiteral("D:%1Z").arg(utc.toString(QStringLiteral("yyyyMMddHHmmss")));
}

#ifdef HAVE_QPDF
static DocumentExporter::Error
applyPdfMetadataWithQpdf(QPDF &pdf,
                         const Document &doc,
                         const QString &title,
                         const QString &author)
{
    try
    {
        //Drop Qt version from XMP metadata ("Qt 6.11.2")
        QPDFObjectHandle root = pdf.getRoot();
        root.removeKey("/Metadata");

        QPDFObjectHandle trailer = pdf.getTrailer();
        QPDFObjectHandle info = trailer.getKey("/Info");
        if (!info.isDictionary())
        {
            info = QPDFObjectHandle::newDictionary();
            trailer.replaceKey("/Info", info);
        }

        const QString program = doc.creatorProgram().trimmed();
        const QString creation_date = formatPdfDateUtc(doc.createdTime());
        const QString mod_date = formatPdfDateUtc(QDateTime::currentDateTime());
        const QString author_text = author.trimmed();

        if (!title.isEmpty())
            info.replaceKey("/Title", pdfStr(title.toUtf8().toStdString()));
        else
            info.removeKey("/Title");
        if (!program.isEmpty())
        {
            info.replaceKey("/Creator", pdfStr(program.toUtf8().toStdString()));
            info.replaceKey("/Producer", pdfStr(program.toUtf8().toStdString()));
        }
        else
        {
            info.removeKey("/Creator");
            info.removeKey("/Producer");
        }
        if (!author_text.isEmpty())
            info.replaceKey("/Author", pdfStr(author_text.toUtf8().toStdString()));
        else
            info.removeKey("/Author");
        if (!creation_date.isEmpty())
            info.replaceKey("/CreationDate", QPDFObjectHandle::newString(creation_date.toStdString()));
        if (!mod_date.isEmpty())
            info.replaceKey("/ModDate", QPDFObjectHandle::newString(mod_date.toStdString()));

        const QStringList scanner_labels = documentScannerLabels(doc);
        const QStringList scan_backends = documentScanBackends(doc);
        const QString scanner_labels_text = scanner_labels.join(QStringLiteral("; "));
        const QString scan_backends_text = scan_backends.join(QStringLiteral("; "));

        info.replaceKey("/Keywords", pdfStr(keywordsValue(scanner_labels, scan_backends).toStdString()));

        //Custom fields (exact values; may be ignored by some consumers)
        info.replaceKey("/QScanPageCount", pdfStr(QString::number(doc.pageCount()).toStdString()));
        if (!scanner_labels_text.isEmpty())
            info.replaceKey("/QScanScanners", pdfStr(scanner_labels_text.toUtf8().toStdString()));

        if (!scan_backends_text.isEmpty())
            info.replaceKey("/QScanScanBackends", pdfStr(scan_backends_text.toUtf8().toStdString()));

        //Per-page scan facts on each page dictionary
        const std::vector<QPDFObjectHandle> page_dicts = pdf.getAllPages();
        for (int i = 0; i < doc.pageCount() && i < (int)page_dicts.size(); ++i)
        {
            const ScannedPage &page = doc.page(i);
            QPDFObjectHandle page_dict = page_dicts[i];

            const QString source = page.sourceDescription().trimmed();
            if (!source.isEmpty())
                page_dict.replaceKey("/QScanSource", pdfStr(source.toUtf8().toStdString()));

            const QString scan_time = formatPdfDateUtc(page.scanTime());
            if (!scan_time.isEmpty())
                page_dict.replaceKey("/QScanScanTime", QPDFObjectHandle::newString(scan_time.toStdString()));

            const int dpi = page.hasEffectiveResolutionDpi()
                ? page.effectiveResolutionDpi()
                : page.scanResolutionDpi();
            if (dpi > 0)
                page_dict.replaceKey("/QScanResolutionDpi", pdfStr(QString::number(dpi).toStdString()));

            const QString color_mode = page.hasEffectiveColorMode()
                ? page.effectiveColorMode().trimmed()
                : page.scanColorMode().trimmed();
            if (!color_mode.isEmpty())
                page_dict.replaceKey("/QScanColorMode", pdfStr(color_mode.toUtf8().toStdString()));

            const QString paper = page.reportedPaperName().trimmed();
            if (page.hasReportedDocumentSize() && !paper.isEmpty())
                page_dict.replaceKey("/QScanPaper", pdfStr(paper.toUtf8().toStdString()));
        }

        return {};
    }
    catch (const QPDFExc &e)
    {
        return {DocumentExporter::Error::Cause::QpdfFailed, -1, {},
                QString::fromStdString(e.what())};
    }
    catch (const std::exception &e)
    {
        return {DocumentExporter::Error::Cause::QpdfFailed, -1, {},
                QString::fromStdString(e.what())};
    }
    catch (...)
    {
        return {DocumentExporter::Error::Cause::QpdfFailed, -1, {}, {}};
    }
}
#endif

}

DocumentExporter::DocumentExporter(const Document &document,
                                   const QString &output_path,
                                   ExportMode mode)
                : m_document(document),
                  m_output_path(output_path),
                  m_mode(mode),
                  m_auto_title(true),
                  m_pdf_lossless(false),
                  m_pdf_jpeg_quality(jpegQualityDefault())
{
}

void
DocumentExporter::setAuthor(const QString &author)
{
    m_author = author;
}

void
DocumentExporter::setTitle(const QString &title)
{
    m_title = title;
    m_auto_title = false;
}

void
DocumentExporter::setAutoTitle(bool auto_named)
{
    m_auto_title = auto_named;
}

bool
DocumentExporter::Error::hasError() const
{
    return cause != Cause::None;
}

DocumentExporter::Error::operator bool() const
{
    return !hasError();
}

bool
DocumentExporter::setPdfLossless(bool lossless)
{
    if (lossless && !supportsLosslessPdfExport())
        return false;
    m_pdf_lossless = lossless;
    return true;
}

bool
DocumentExporter::setPdfJpegQuality(int quality)
{
    if (!supportsPdfJpegQuality())
        return false;
    m_pdf_jpeg_quality = qBound(jpegQualityMin(), quality, jpegQualityMax());
    return true;
}

int
DocumentExporter::jpegQualityMin()
{
    return 10;
}

int
DocumentExporter::jpegQualityMax()
{
    return 100;
}

int
DocumentExporter::jpegQualityDefault()
{
    return 75;
}

bool
DocumentExporter::supportsFormat(ExportFormat format)
{
    switch (format)
    {
        case TIFF:
#ifdef HAVE_TIFF
            return true;
#else
            return false;
#endif
        case JPG:
        case PNG:
        case PDF:
            return true;
    }
    return false;
}

bool
DocumentExporter::supportsLosslessPdfExport()
{
#ifdef HAVE_QPDF
    return true;
#else
    return false;
#endif
}

bool
DocumentExporter::supportsPdfJpegQuality()
{
#ifdef HAVE_JPEG
    return supportsLosslessPdfExport();
#else
    return false;
#endif
}

QList<DocumentExporter::PageExportTarget>
DocumentExporter::plannedPageTargets(ExportFormat format,
                                     const QList<int> &page_indexes) const
{
    QList<PageExportTarget> targets;
    if (m_mode != MultiPage)
        return targets;

    //Selected format, string
    const QString suffix = formatNameForExport(format);
    if (suffix.isEmpty())
        return targets;

    //Each valid page, as target (PageExportTarget)
    for (int index : page_indexes)
    {
        if (index < 0 || index >= m_document.pageCount())
            continue;

        PageExportTarget target;
        target.page_index = index;
        target.path = pagedFileName(m_output_path, index, suffix);
        targets << target;
    }

    return targets;
}

QList<DocumentExporter::PageExportTarget>
DocumentExporter::allPageTargets(ExportFormat format) const
{
    QList<int> indexes;
    for (int i = 0; i < m_document.pageCount(); ++i)
        indexes << i;

    return plannedPageTargets(format, indexes);
}

bool
DocumentExporter::exportToPDF()
{
    if (!startExport(SingleFile))
        return false;

    if (!exportToPDF(m_output_path))
        return false;

    m_written_files << m_output_path;
    return true;
}

bool
DocumentExporter::exportToTIFF()
{
    if (!startExport(SingleFile))
        return false;

    if (!exportToTIFF(m_output_path))
        return false;

    m_written_files << m_output_path;
    return true;
}

bool
DocumentExporter::exportToPNG(int page_index)
{
    if (!startExport(SingleFile))
        return false;

    QList<PageExportTarget> targets;
    targets << PageExportTarget{page_index, m_output_path};
    return writePages(PNG, targets);
}

bool
DocumentExporter::exportToJPG(int page_index)
{
    if (!startExport(SingleFile))
        return false;

    QList<PageExportTarget> targets;
    targets << PageExportTarget{page_index, m_output_path};
    return writePages(JPG, targets);
}

bool
DocumentExporter::exportPagesToPNG(const QList<PageExportTarget> &targets)
{
    if (!startExport(MultiPage))
        return false;

    //No targets asks for the whole document
    return writePages(PNG, targets.isEmpty() ? allPageTargets(PNG) : targets);
}

bool
DocumentExporter::exportPagesToJPG(const QList<PageExportTarget> &targets)
{
    if (!startExport(MultiPage))
        return false;

    //No targets asks for the whole document
    return writePages(JPG, targets.isEmpty() ? allPageTargets(JPG) : targets);
}

QStringList
DocumentExporter::writtenFiles() const
{
    return m_written_files;
}

const DocumentExporter::Error &
DocumentExporter::lastError() const
{
    return m_last_error;
}

void
DocumentExporter::setError(Error::Cause cause,
                           int page_index,
                           const QString &path,
                           const QString &detail)
{
    m_last_error = Error{cause, page_index, path, detail};
}

bool
DocumentExporter::startExport(ExportMode mode)
{
    setError(Error::Cause::None);
    m_written_files.clear();

    if (m_mode != mode)
    {
        setError(Error::Cause::WrongMode);
        return false;
    }

    //Every export writes under output_path
    if (m_output_path.trimmed().isEmpty())
    {
        setError(Error::Cause::EmptyOutputPath);
        return false;
    }

    return true;
}

QString
DocumentExporter::pagedFileName(const QString &base_path,
                                int page_index_0,
                                const QString &suffix) const
{
    const QFileInfo info(base_path);

    QString base = info.completeBaseName();
    if (base.isEmpty())
        base = QStringLiteral("scan");

    const int digits = m_document.pageCount() >= 1000 ? 4 : 3;
    const QString page_text = QStringLiteral("%1").arg(page_index_0 + 1, digits, 10, QLatin1Char('0'));

    return QDir(info.absolutePath()).filePath(
        QStringLiteral("%1_%2.%3").arg(base, page_text, suffix));
}

bool
DocumentExporter::exportImage(const QImage &image,
                             const QString &path,
                             const QString &format,
                             const ScannedPage &page)
{
    setError(Error::Cause::None);

    if (path.trimmed().isEmpty())
    {
        setError(Error::Cause::EmptyOutputPath);
        return false;
    }

    if (image.isNull())
    {
        setError(Error::Cause::NoImageData);
        return false;
    }

    const QByteArray fmt = format.trimmed().toLower().toLatin1();
    if (fmt.isEmpty())
    {
        setError(Error::Cause::EmptyImageFormat);
        return false;
    }

    QImageWriter writer(path, fmt);
    writer.setText(QStringLiteral("Software"), m_document.creatorProgram());
    const QString source = page.sourceDescription().trimmed();
    if (!source.isEmpty())
        writer.setText(QStringLiteral("Scanner"), source);
    if (page.scanTime().isValid())
        writer.setText(QStringLiteral("ScanTime"), page.scanTime().toString(Qt::ISODate));

    if (!writer.write(image))
    {
        setError(Error::Cause::OutputWriteFailed, -1, path,
                 writer.errorString());
        return false;
    }

    return true;
}

#ifdef HAVE_PNG
bool
DocumentExporter::writePngFile(const ScanImage &image,
                               const ScannedPage &page,
                               const QString &path)
{
    PngErrorContext error_context{};
    FILE *fp = fopen(path.toLocal8Bit().constData(), "wb");
    if (!fp)
    {
        setError(Error::Cause::OutputOpenFailed, -1, path);
        return false;
    }

    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING,
                                               &error_context, pngErrorExit,
                                               nullptr);
    if (!png)
    {
        fclose(fp);
        setError(Error::Cause::EncoderCreateFailed, -1, path);
        return false;
    }

    //libpng reports encoder errors through longjmp after this point
    png_infop info = png_create_info_struct(png);
    if (!info || setjmp(png_jmpbuf(png)))
    {
        const QString detail = QString::fromLocal8Bit(error_context.message);
        png_destroy_write_struct(&png, info ? &info : nullptr);
        fclose(fp);
        setError(Error::Cause::EncodeFailed, -1, path, detail);
        return false;
    }

    //Header mirrors stored layout and bit depth; host 16-bit samples need swap
    const int color_type = image.isGrayscale() ? PNG_COLOR_TYPE_GRAY : PNG_COLOR_TYPE_RGB;
    png_init_io(png, fp);
    png_set_IHDR(png, info,
                 (png_uint_32)image.width(),
                 (png_uint_32)image.height(),
                 image.bitsPerSample(),
                 color_type,
                 PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT,
                 PNG_FILTER_TYPE_DEFAULT);

    //Text metadata and ICC travel inside the PNG chunks
    QByteArray software = m_document.creatorProgram().toUtf8();
    QByteArray scanner = page.sourceDescription().trimmed().toUtf8();
    QByteArray scan_time = page.scanTime().isValid()
        ? page.scanTime().toString(Qt::ISODate).toUtf8()
        : QByteArray();
    png_text text[3];
    std::memset(text, 0, sizeof(text));
    int text_count = 0;
    text[text_count].compression = PNG_TEXT_COMPRESSION_NONE;
    text[text_count].key = const_cast<char *>("Software");
    text[text_count].text = software.data();
    ++text_count;
    if (!scanner.isEmpty())
    {
        text[text_count].compression = PNG_TEXT_COMPRESSION_NONE;
        text[text_count].key = const_cast<char *>("Scanner");
        text[text_count].text = scanner.data();
        ++text_count;
    }
    if (!scan_time.isEmpty())
    {
        text[text_count].compression = PNG_TEXT_COMPRESSION_NONE;
        text[text_count].key = const_cast<char *>("ScanTime");
        text[text_count].text = scan_time.data();
        ++text_count;
    }
    png_set_text(png, info, text, text_count);
    if (image.hasIccProfile())
    {
        png_set_iCCP(png, info, "ICC profile", PNG_COMPRESSION_TYPE_BASE,
                     reinterpret_cast<png_const_bytep>(image.iccProfile().constData()),
                     (png_uint_32)image.iccProfile().size());
    }

    //Rows go straight from stored samples into the encoder
    png_write_info(png, info);
    if (image.bitsPerSample() == 16)
        png_set_swap(png);
    for (int y = 0; y < image.height(); ++y)
        png_write_row(png, const_cast<png_bytep>(image.constScanLine(y)));
    png_write_end(png, info);

    png_destroy_write_struct(&png, &info);
    fclose(fp);
    return true;
}
#endif

#ifdef HAVE_JPEG
DocumentExporter::Error
DocumentExporter::encodeJpegToByteArray(const ScanImage &image,
                                        int quality,
                                        QByteArray &out)
{
    out.clear();

    jmp_buf jump;
    struct jpeg_compress_struct cinfo;
    struct jpeg_error_mgr jerr;
    cinfo.err = jpeg_std_error(&jerr);
    jerr.error_exit = &DocumentExporter::jpegErrorExit;
    cinfo.client_data = &jump;
    unsigned char *buffer = nullptr;
    unsigned long buffer_size = 0;

    //libjpeg reports encoder errors through longjmp after this point
    if (setjmp(jump))
    {
        char message[JMSG_LENGTH_MAX] = {};
        (*cinfo.err->format_message)(
            reinterpret_cast<jpeg_common_struct *>(&cinfo), message);
        const QString detail = QString::fromLocal8Bit(message);
        jpeg_destroy_compress(&cinfo);
        if (buffer)
            free(buffer);
        return {Error::Cause::EncodeFailed, -1, {}, detail};
    }

    jpeg_create_compress(&cinfo);
    jpeg_mem_dest(&cinfo, &buffer, &buffer_size);

    //JPEG encoder accepts 8-bit gray or RGB input only
    cinfo.image_width = (JDIMENSION)image.width();
    cinfo.image_height = (JDIMENSION)image.height();
    cinfo.input_components = image.channelCount();
    cinfo.in_color_space = image.isGrayscale() ? JCS_GRAYSCALE : JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, qBound(jpegQualityMin(), quality, jpegQualityMax()), TRUE);
    jpeg_start_compress(&cinfo, TRUE);

    //16-bit scans reduce into one scanline buffer per row
    std::vector<JSAMPLE> row((size_t)image.width() * (size_t)cinfo.input_components);
    JSAMPROW row_pointer = row.data();
    for (int y = 0; y < image.height(); ++y)
    {
        if (image.bitsPerSample() == 8)
        {
            std::memcpy(row.data(), image.constScanLine(y), row.size());
        }
        else
        {
            const quint16 *src = image.constScanLine16(y);
            for (size_t i = 0; i < row.size(); ++i)
                row[i] = sample16To8Bit(src[i]);
        }
        jpeg_write_scanlines(&cinfo, &row_pointer, 1);
    }

    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    out = QByteArray(reinterpret_cast<const char *>(buffer), (int)buffer_size);
    free(buffer);
    return {};
}

bool
DocumentExporter::writeJpegFile(const ScanImage &image,
                                const ScannedPage &page,
                                const QString &path)
{
    FILE *fp = fopen(path.toLocal8Bit().constData(), "wb");
    if (!fp)
    {
        setError(Error::Cause::OutputOpenFailed, -1, path);
        return false;
    }

    jmp_buf jump;
    struct jpeg_compress_struct cinfo;
    struct jpeg_error_mgr jerr;
    cinfo.err = jpeg_std_error(&jerr);
    jerr.error_exit = &DocumentExporter::jpegErrorExit;
    cinfo.client_data = &jump;

    //libjpeg reports encoder errors through longjmp after this point
    if (setjmp(jump))
    {
        char message[JMSG_LENGTH_MAX] = {};
        (*cinfo.err->format_message)(
            reinterpret_cast<jpeg_common_struct *>(&cinfo), message);
        jpeg_destroy_compress(&cinfo);
        fclose(fp);
        setError(Error::Cause::EncodeFailed, -1, path,
                 QString::fromLocal8Bit(message));
        return false;
    }

    jpeg_create_compress(&cinfo);
    jpeg_stdio_dest(&cinfo, fp);

    //JPEG encoder accepts 8-bit gray or RGB input only
    cinfo.image_width = (JDIMENSION)image.width();
    cinfo.image_height = (JDIMENSION)image.height();
    cinfo.input_components = image.channelCount();
    cinfo.in_color_space = image.isGrayscale() ? JCS_GRAYSCALE : JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_start_compress(&cinfo, TRUE);

    //Comments carry software/scanner/time metadata; ICC goes in APP2
    QByteArray comment = QStringLiteral("Software: %1\nScanner: %2\nScanTime: %3")
        .arg(m_document.creatorProgram(),
             page.sourceDescription().trimmed(),
             page.scanTime().isValid() ? page.scanTime().toString(Qt::ISODate) : QString())
        .toUtf8();
    jpeg_write_marker(&cinfo, JPEG_COM, (const JOCTET *)comment.constData(),
                      (unsigned int)comment.size());
    if (image.hasIccProfile())
        writeJpegIcc(cinfo, image.iccProfile());

    //16-bit scans reduce into one scanline buffer per row
    std::vector<JSAMPLE> row((size_t)image.width() * (size_t)cinfo.input_components);
    JSAMPROW row_pointer = row.data();
    for (int y = 0; y < image.height(); ++y)
    {
        if (image.bitsPerSample() == 8)
        {
            std::memcpy(row.data(), image.constScanLine(y), row.size());
        }
        else
        {
            const quint16 *src = image.constScanLine16(y);
            for (size_t i = 0; i < row.size(); ++i)
                row[i] = sample16To8Bit(src[i]);
        }
        jpeg_write_scanlines(&cinfo, &row_pointer, 1);
    }

    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    fclose(fp);
    return true;
}

void
DocumentExporter::writeJpegIcc(jpeg_compress_struct &cinfo,
                               const QByteArray &icc)
{
    //ICC profile travels in APP2 ICC_PROFILE chunks, at most 65519 bytes each
    const int chunk_size = 65519;
    const int total = (int)icc.size();
    const int chunks = (total + chunk_size - 1) / chunk_size;

    for (int i = 0; i < chunks; ++i)
    {
        const int off = i * chunk_size;
        const int len = qMin(chunk_size, total - off);
        std::vector<JOCTET> marker((size_t)len + 14);
        std::memcpy(marker.data(), "ICC_PROFILE", 11);
        marker[11] = 0;
        marker[12] = (JOCTET)(i + 1);
        marker[13] = (JOCTET)chunks;
        std::memcpy(marker.data() + 14, icc.constData() + off, (size_t)len);
        jpeg_write_marker(&cinfo, JPEG_APP0 + 2, marker.data(), (unsigned int)(len + 14));
    }
}

void
DocumentExporter::jpegErrorExit(jpeg_common_struct *cinfo)
{
    jmp_buf *jump = reinterpret_cast<jmp_buf *>(cinfo->client_data);
    longjmp(*jump, 1);
}

uchar
DocumentExporter::sample16To8Bit(quint16 value)
{
    return (uchar)(((int)value + 128) / 257);
}
#endif

bool
DocumentExporter::hasDirectEncoder(ExportFormat format)
{
    //True when this build compiles a direct encoder for the format
    if (format == PNG)
    {
#ifdef HAVE_PNG
        return true;
#else
        return false;
#endif
    }
    if (format == JPG)
    {
#ifdef HAVE_JPEG
        return true;
#else
        return false;
#endif
    }
    return false;
}

bool
DocumentExporter::writePageImage(int page_index,
                                 const QString &path,
                                 ExportFormat format)
{
    setError(Error::Cause::None);

    if (format != PNG && format != JPG)
    {
        Q_ASSERT(false);
        setError(Error::Cause::UnsupportedFormat);
        return false;
    }

    if (page_index < 0 || page_index >= m_document.pageCount())
    {
        setError(Error::Cause::PageOutOfRange, page_index, path);
        return false;
    }

    if (path.trimmed().isEmpty())
    {
        setError(Error::Cause::EmptyOutputPath, page_index);
        return false;
    }

    //Fetch stored page image once for the selected format writer
    const ScannedPage &page = m_document.page(page_index);
    const ScanImage scan_image = page.processedScanImage();
    if (scan_image.isNull())
    {
        setError(Error::Cause::NoImageData, page_index, path);
        return false;
    }

    QString fmt = formatNameForExport(format);
    const QString suffix = lowerSuffix(path);
    if (!suffix.isEmpty())
        fmt = suffix;

    bool ok = false;
    if (hasDirectEncoder(format))
    {
#ifdef HAVE_PNG
        if (format == PNG)
            ok = writePngFile(scan_image, page, path);
#endif
#ifdef HAVE_JPEG
        if (format == JPG)
            ok = writeJpegFile(scan_image, page, path);
#endif
    }
    else
    {
        //Qt writer keeps PNG/JPEG available without the direct encoders
        ok = exportImage(PageRenderer::displayImage(scan_image), path, fmt, page);
    }
    if (!ok)
        return false;

    m_written_files << path;
    return true;
}

bool
DocumentExporter::exportToPDF(const QString &path)
{
    setError(Error::Cause::None);

    //Reject empty documents and missing first page before creating a writer
    if (m_document.pageCount() <= 0)
    {
        setError(Error::Cause::NoPages, -1, path);
        return false;
    }

    const ScannedPage &first_page = m_document.page(0);
    const ScanImage first_scan_image = first_page.processedScanImage();
    if (first_scan_image.isNull())
    {
        setError(Error::Cause::NoImageData, 0, path);
        return false;
    }

    QFileInfo out_info(path);
    const QDir out_dir(out_info.absolutePath());
    if (!out_dir.exists())
    {
        setError(Error::Cause::OutputDirectoryMissing, -1, path);
        return false;
    }

    //Temp file beside target so the final rename replaces it atomically
    QTemporaryFile tmp(out_dir.filePath(QStringLiteral("qscan_export_XXXXXX.pdf")));
    tmp.setAutoRemove(false);
    if (!tmp.open())
    {
        setError(Error::Cause::TemporaryFileFailed, -1, path);
        return false;
    }
    const QString tmp_path = tmp.fileName();
    tmp.close();

    const bool direct_available = supportsLosslessPdfExport();
    if (m_pdf_lossless && !direct_available)
    {
        setError(Error::Cause::LosslessPdfUnavailable, -1, path);
        QFile::remove(tmp_path);
        return false;
    }

    bool direct = direct_available;
    if (!m_pdf_lossless && !hasDirectEncoder(JPG))
        direct = false;
    bool ok = false;
    if (direct)
    {
        Debug(QS("PDF export: direct QPDF %s", m_pdf_lossless ? "lossless" : "JPEG"));
        ok = writePdfWithQpdf(tmp_path);
    }
    else
    {
        Debug(QS("PDF export: QPdfWriter 8-bit fallback"));
        ok = writePdfWithQt(tmp_path);
    }
    if (!ok)
    {
        QFile::remove(tmp_path);
        return false;
    }

    if (!QFile::remove(path))
    {
        //Ignore; rename below will fail if overwriting isn't possible
    }
    if (!QFile::rename(tmp_path, path))
    {
        setError(Error::Cause::OutputWriteFailed, -1, path);
        QFile::remove(tmp_path);
        return false;
    }
    return true;
}

bool
DocumentExporter::writePdfWithQt(const QString &path)
{
    const QFileInfo out_info(m_output_path);
    const QString title = m_auto_title ? out_info.completeBaseName() : m_title;
    const QString author = m_author.trimmed();

    QPdfWriter writer(path);
    writer.setCreator(m_document.creatorProgram());
    writer.setTitle(title);
    if (!author.isEmpty())
        writer.setAuthor(author);

    const ScannedPage &first_page = m_document.page(0);
    const QImage first_image = first_page.processedImage();
    if (first_image.isNull())
    {
        setError(Error::Cause::NoImageData, 0, path);
        return false;
    }

    //Qt applies the first page layout only when it is set before begin()
    //Calling setPageLayout() after begin() is only documented for the next newPage()
    const QSizeF first_page_mm = first_page.physicalSizeMm(first_image.size());
    const bool have_first_page_size = !first_page_mm.isEmpty();
#if QT_VERSION >= QT_VERSION_CHECK(5, 3, 0)
    if (have_first_page_size)
    {
        const QPageSize ps(first_page_mm, QPageSize::Millimeter);
        const QPageLayout layout(ps, QPageLayout::Portrait, QMarginsF(0, 0, 0, 0));
        writer.setPageLayout(layout);
    }
#endif

    QPainter painter;
    if (!painter.begin(&writer))
    {
        setError(Error::Cause::OutputWriteFailed, -1, path);
        return false;
    }

    bool first = true;

    //Draw each page centered on white at its own physical size
    for (int i = 0; i < m_document.pageCount(); i++)
    {
        const ScannedPage &page = m_document.page(i);
        const QImage image = first ? first_image : page.processedImage();
        if (image.isNull())
        {
            setError(Error::Cause::NoImageData, i, path);
            painter.end();
            return false;
        }

        const QSizeF page_mm = page.physicalSizeMm(image.size());
        const bool have_physical_size = !page_mm.isEmpty();

#if QT_VERSION >= QT_VERSION_CHECK(5, 3, 0)
        if (!first && have_physical_size)
        {
            const QPageSize ps(page_mm, QPageSize::Millimeter);
            const QPageLayout layout(ps, QPageLayout::Portrait, QMarginsF(0, 0, 0, 0));
            writer.setPageLayout(layout);
        }
#endif

        if (!first)
        {
            if (!writer.newPage())
            {
                setError(Error::Cause::OutputWriteFailed, i, path);
                painter.end();
                return false;
            }
        }
        first = false;

        const QRect page_rect(0, 0, writer.width(), writer.height());
        const QSize img_size = image.size();
        const QSize target_size = img_size.scaled(page_rect.size(), Qt::KeepAspectRatio);
        const int x = (page_rect.width() - target_size.width()) / 2;
        const int y = (page_rect.height() - target_size.height()) / 2;
        const QRect centered(page_rect.x() + x, page_rect.y() + y, target_size.width(), target_size.height());

        painter.fillRect(page_rect, Qt::white);
        painter.drawImage(centered, image);
    }

    painter.end();
    return true;
}

bool
DocumentExporter::writePdfWithQpdf(const QString &path)
{
#ifndef HAVE_QPDF
    Q_UNUSED(path);
    setError(Error::Cause::FormatUnavailable, -1, path);
    return false;
#else
    try
    {
        QPDF pdf;
        pdf.emptyPDF();

        QPDFObjectHandle root = pdf.getRoot();
        QPDFObjectHandle pages = pdf.makeIndirectObject(QPDFObjectHandle::newDictionary());
        pages.replaceKey("/Type", QPDFObjectHandle::newName("/Pages"));
        QPDFObjectHandle kids = QPDFObjectHandle::newArray();
        pages.replaceKey("/Kids", kids);
        root.replaceKey("/Pages", pages);

        for (int i = 0; i < m_document.pageCount(); ++i)
        {
            const ScannedPage &page = m_document.page(i);
            const ScanImage image = page.processedScanImage();
            if (image.isNull())
            {
                setError(Error::Cause::NoImageData, i, path);
                return false;
            }

            const int channels = image.channelCount();
            const int bits = image.bitsPerSample();
            if ((channels != 1 && channels != 3) || (bits != 8 && bits != 16))
            {
                setError(Error::Cause::UnsupportedPageLayout, i, path);
                return false;
            }

            QByteArray stream_data;
            int stream_bits = bits;
            if (m_pdf_lossless)
            {
                //PDF 16-bit image samples are big-endian; ScanImage stores host order
                stream_data = image.samples();
                if (bits == 16)
                {
                    quint16 *samples = reinterpret_cast<quint16 *>(stream_data.data());
                    const int sample_count = stream_data.size() / 2;
                    for (int i = 0; i < sample_count; ++i)
                        samples[i] = qToBigEndian(samples[i]);
                }
            }
            else
            {
#ifdef HAVE_JPEG
                Error jpeg_error =
                    encodeJpegToByteArray(image, m_pdf_jpeg_quality, stream_data);
                if (jpeg_error.hasError())
                {
                    jpeg_error.path = path;
                    m_last_error = jpeg_error;
                    return false;
                }
                stream_bits = 8;
#else
                setError(Error::Cause::PdfJpegUnavailable, -1, path);
                return false;
#endif
            }

            QPDFObjectHandle image_obj = pdf.makeIndirectObject(
                QPDFObjectHandle::newStream(&pdf, std::string(stream_data.constData(), stream_data.size())));
            QPDFObjectHandle image_dict = image_obj.getDict();
            image_dict.replaceKey("/Type", QPDFObjectHandle::newName("/XObject"));
            image_dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/Image"));
            image_dict.replaceKey("/Width", QPDFObjectHandle::newInteger(image.width()));
            image_dict.replaceKey("/Height", QPDFObjectHandle::newInteger(image.height()));
            image_dict.replaceKey("/BitsPerComponent", QPDFObjectHandle::newInteger(stream_bits));
            if (!m_pdf_lossless)
                image_dict.replaceKey("/Filter", QPDFObjectHandle::newName("/DCTDecode"));

            QPDFObjectHandle colorspace = QPDFObjectHandle::newName(
                channels == 1 ? "/DeviceGray" : "/DeviceRGB");
            if (image.hasIccProfile())
            {
                QPDFObjectHandle icc = pdf.makeIndirectObject(
                    QPDFObjectHandle::newStream(&pdf,
                        std::string(image.iccProfile().constData(), image.iccProfile().size())));
                QPDFObjectHandle icc_dict = icc.getDict();
                icc_dict.replaceKey("/N", QPDFObjectHandle::newInteger(channels));
                icc_dict.replaceKey("/Alternate", colorspace);
                QPDFObjectHandle icc_based = QPDFObjectHandle::newArray();
                icc_based.appendItem(QPDFObjectHandle::newName("/ICCBased"));
                icc_based.appendItem(icc);
                colorspace = icc_based;
            }
            image_dict.replaceKey("/ColorSpace", colorspace);

            //Page box from physical size; A4 fallback matches QPdfWriter default
            const QSizeF page_mm = page.physicalSizeMm(image.size());
            double page_w = 0;
            double page_h = 0;
            double draw_x = 0;
            double draw_y = 0;
            double draw_w = 0;
            double draw_h = 0;
            if (!page_mm.isEmpty())
            {
                page_w = page_mm.width() * 72.0 / 25.4;
                page_h = page_mm.height() * 72.0 / 25.4;
                draw_w = page_w;
                draw_h = page_h;
            }
            else
            {
#if QT_VERSION >= QT_VERSION_CHECK(5, 3, 0)
                const QSizeF a4 = QPageSize(QPageSize::A4).size(QPageSize::Point);
                page_w = a4.width();
                page_h = a4.height();
#else
                page_w = 595.0;
                page_h = 842.0;
#endif
                const double sx = page_w / image.width();
                const double sy = page_h / image.height();
                const double scale = qMin(sx, sy);
                draw_w = image.width() * scale;
                draw_h = image.height() * scale;
                draw_x = (page_w - draw_w) / 2.0;
                draw_y = (page_h - draw_h) / 2.0;
            }

            QPDFObjectHandle page_obj = pdf.makeIndirectObject(QPDFObjectHandle::newDictionary());
            page_obj.replaceKey("/Type", QPDFObjectHandle::newName("/Page"));
            page_obj.replaceKey("/Parent", pages);

            QPDFObjectHandle media_box = QPDFObjectHandle::newArray();
            media_box.appendItem(QPDFObjectHandle::newReal(
                QByteArray::number(0, 'f', 4).toStdString()));
            media_box.appendItem(QPDFObjectHandle::newReal(
                QByteArray::number(0, 'f', 4).toStdString()));
            media_box.appendItem(QPDFObjectHandle::newReal(
                QByteArray::number(page_w, 'f', 4).toStdString()));
            media_box.appendItem(QPDFObjectHandle::newReal(
                QByteArray::number(page_h, 'f', 4).toStdString()));
            page_obj.replaceKey("/MediaBox", media_box);

            QPDFObjectHandle resources = QPDFObjectHandle::newDictionary();
            QPDFObjectHandle xobjects = QPDFObjectHandle::newDictionary();
            xobjects.replaceKey("/Im0", image_obj);
            resources.replaceKey("/XObject", xobjects);
            page_obj.replaceKey("/Resources", resources);

            const QByteArray content =
                QByteArrayLiteral("q ") + QByteArray::number(draw_w, 'f', 4) + " 0 0 " +
                QByteArray::number(draw_h, 'f', 4) + " " +
                QByteArray::number(draw_x, 'f', 4) + " " +
                QByteArray::number(draw_y, 'f', 4) + " cm /Im0 Do Q\n";
            page_obj.replaceKey("/Contents", pdf.makeIndirectObject(
                QPDFObjectHandle::newStream(&pdf,
                    std::string(content.constData(), content.size()))));

            kids.appendItem(page_obj);
        }

        pages.replaceKey("/Count", QPDFObjectHandle::newInteger(kids.getArrayNItems()));

        const QFileInfo out_info(m_output_path);
        const QString title = m_auto_title ? out_info.completeBaseName() : m_title;
        const QString author = m_author.trimmed();
        Error metadata_error =
            applyPdfMetadataWithQpdf(pdf, m_document, title, author);
        if (metadata_error.hasError())
        {
            metadata_error.path = path;
            m_last_error = metadata_error;
            return false;
        }

        QPDFWriter writer(pdf, path.toLocal8Bit().constData());
        writer.setStaticID(true);
        writer.setCompressStreams(true);
        writer.setMinimumPDFVersion("1.4");
        writer.write();
        return true;
    }
    catch (const QPDFExc &e)
    {
        setError(Error::Cause::QpdfFailed, -1, path,
                 QString::fromStdString(e.what()));
        return false;
    }
    catch (const std::exception &e)
    {
        setError(Error::Cause::QpdfFailed, -1, path,
                 QString::fromStdString(e.what()));
        return false;
    }
    catch (...)
    {
        setError(Error::Cause::QpdfFailed, -1, path);
        return false;
    }
#endif
}

bool
DocumentExporter::exportToTIFF(const QString &path)
{
    setError(Error::Cause::None);

#ifndef HAVE_TIFF
    Q_UNUSED(path);
    setError(Error::Cause::FormatUnavailable, -1, path);
    return false;
#else
    if (m_document.pageCount() <= 0)
    {
        setError(Error::Cause::NoPages, -1, path);
        return false;
    }

    QFileInfo out_info(path);
    const QDir out_dir(out_info.absolutePath());
    if (!out_dir.exists())
    {
        setError(Error::Cause::OutputDirectoryMissing, -1, path);
        return false;
    }

    //Document-wide string tags repeat on every page IFD
    const QString title = m_auto_title ? out_info.completeBaseName() : m_title;
    const QString author = m_author.trimmed();
    const QString software = m_document.creatorProgram().trimmed();

    ::TIFF *tiff_file = TIFFOpen(path.toLocal8Bit().constData(), "w");
    if (!tiff_file)
    {
        setError(Error::Cause::OutputOpenFailed, -1, path);
        return false;
    }

    //Each page becomes one directory in the same TIFF file
    for (int i = 0; i < m_document.pageCount(); ++i)
    {
        const ScannedPage &page = m_document.page(i);
        const ScanImage image = page.processedScanImage();
        if (image.isNull())
        {
            setError(Error::Cause::NoImageData, i, path);
            TIFFClose(tiff_file);
            return false;
        }

        //Stored layout and depth go to the file unchanged
        const bool grayscale = image.isGrayscale();
        const uint32_t width = (uint32_t)image.width();
        const uint32_t height = (uint32_t)image.height();
        const uint16_t samples_per_pixel = (uint16_t)image.channelCount();
        const uint16_t bits_per_sample = (uint16_t)image.bitsPerSample();
        const uint16_t photometric = grayscale ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB;
        const int dpi = page.hasEffectiveResolutionDpi() ? page.effectiveResolutionDpi() : 0;

        TIFFSetField(tiff_file, TIFFTAG_IMAGEWIDTH, width);
        TIFFSetField(tiff_file, TIFFTAG_IMAGELENGTH, height);
        TIFFSetField(tiff_file, TIFFTAG_BITSPERSAMPLE, bits_per_sample);
        TIFFSetField(tiff_file, TIFFTAG_SAMPLESPERPIXEL, samples_per_pixel);

        if (image.hasIccProfile())
        {
            TIFFSetField(tiff_file, TIFFTAG_ICCPROFILE,
                         (uint32_t)image.iccProfile().size(),
                         image.iccProfile().constData());
        }
        TIFFSetField(tiff_file, TIFFTAG_PHOTOMETRIC, photometric);
        TIFFSetField(tiff_file, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
        TIFFSetField(tiff_file, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
        TIFFSetField(tiff_file, TIFFTAG_COMPRESSION, COMPRESSION_LZW);
        TIFFSetField(tiff_file, TIFFTAG_SUBFILETYPE, 0);
        TIFFSetField(tiff_file, TIFFTAG_PAGENUMBER, (uint16_t)i, (uint16_t)m_document.pageCount());

        //Document metadata on every page IFD; omit empty values
        if (!title.isEmpty())
        {
            const QByteArray title_text = title.toUtf8();
            TIFFSetField(tiff_file, TIFFTAG_DOCUMENTNAME, title_text.constData());
        }
        if (!author.isEmpty())
        {
            const QByteArray author_text = author.toUtf8();
            TIFFSetField(tiff_file, TIFFTAG_ARTIST, author_text.constData());
        }
        if (!software.isEmpty())
        {
            const QByteArray software_text = software.toUtf8();
            TIFFSetField(tiff_file, TIFFTAG_SOFTWARE, software_text.constData());
        }

        //Resolution tags carry the page's effective dpi
        if (dpi > 0)
        {
            TIFFSetField(tiff_file, TIFFTAG_RESOLUTIONUNIT, RESUNIT_INCH);
            TIFFSetField(tiff_file, TIFFTAG_XRESOLUTION, (float)dpi);
            TIFFSetField(tiff_file, TIFFTAG_YRESOLUTION, (float)dpi);
        }

        //Per-page scan time and user-facing scanner label
        if (page.scanTime().isValid())
        {
            const QByteArray timestamp = page.scanTime().toString(QStringLiteral("yyyy:MM:dd HH:mm:ss")).toLocal8Bit();
            TIFFSetField(tiff_file, TIFFTAG_DATETIME, timestamp.constData());
        }

        if (!page.sourceDescription().trimmed().isEmpty())
        {
            const QByteArray description = page.sourceDescription().trimmed().toUtf8();
            TIFFSetField(tiff_file, TIFFTAG_IMAGEDESCRIPTION, description.constData());
        }

        TIFFSetField(tiff_file, TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(tiff_file, image.bytesPerLine()));

        for (uint32_t row = 0; row < height; ++row)
        {
            uchar *row_data = const_cast<uchar *>(image.constScanLine((int)row));
            if (TIFFWriteScanline(tiff_file, row_data, row, 0) < 0)
            {
                setError(Error::Cause::OutputWriteFailed, i, path);
                TIFFClose(tiff_file);
                return false;
            }
        }

        if (i + 1 < m_document.pageCount())
            TIFFWriteDirectory(tiff_file);
    }

    TIFFClose(tiff_file);
    return true;
#endif
}

bool
DocumentExporter::writePages(ExportFormat format,
                             const QList<PageExportTarget> &targets)
{
    if (targets.isEmpty())
    {
        setError(Error::Cause::NoPages);
        return false;
    }

    //Stops at the first failure; files written before it stay recorded
    for (const PageExportTarget &target : targets)
    {
        if (!writePageImage(target.page_index, target.path, format))
            return false;
    }

    return true;
}

