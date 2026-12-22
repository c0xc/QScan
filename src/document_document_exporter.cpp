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

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QPainter>
#include <QPdfWriter>
#include <QStringList>
#include <QTemporaryFile>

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
    for (int i = 0; i < doc.pageCount(); ++i)
    {
        const QString description = doc.page(i).sourceDescription().trimmed();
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
    for (int i = 0; i < doc.pageCount(); ++i)
    {
        const QString backend = doc.page(i).backendKind().trimmed();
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
static bool
injectPdfMetadataWithQpdf(const Document &doc,
                          const QString &in_pdf,
                          const QString &out_pdf,
                          const QString &title,
                          const QString &author,
                          QString &error_out)
{
    error_out.clear();

    try
    {
        QPDF pdf;
        pdf.processFile(in_pdf.toStdString().c_str());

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

        QPDFWriter writer(pdf, out_pdf.toStdString().c_str());
        writer.setStaticID(true);
        writer.write();
        return true;
    }
    catch (const QPDFExc &e)
    {
        error_out = QString::fromStdString(e.what());
        return false;
    }
    catch (const std::exception &e)
    {
        error_out = QString::fromStdString(e.what());
        return false;
    }
    catch (...)
    {
        error_out = QStringLiteral("Unknown QPDF error");
        return false;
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
                  m_auto_title(true)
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

QString
DocumentExporter::lastError() const
{
    return m_last_error;
}

bool
DocumentExporter::startExport(ExportMode mode)
{
    m_last_error.clear();
    m_written_files.clear();

    if (m_mode != mode)
    {
        m_last_error = QStringLiteral("Export needs a differently configured exporter"); //TODO fix error handling
        return false;
    }

    //Every export writes under output_path
    if (m_output_path.trimmed().isEmpty())
    {
        m_last_error = QStringLiteral("Empty output path"); //TODO fix errors!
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
    m_last_error.clear();

    if (path.trimmed().isEmpty())
    {
        m_last_error = QStringLiteral("Empty output path");
        return false;
    }

    if (image.isNull())
    {
        m_last_error = QStringLiteral("No image data");
        return false;
    }

    const QByteArray fmt = format.trimmed().toLower().toLatin1();
    if (fmt.isEmpty())
    {
        m_last_error = QStringLiteral("Empty image format");
        return false;
    }

    QImageWriter writer(path, fmt);
    writer.setText(QStringLiteral("Software"), m_document.creatorProgram());
    if (!page.sourceName().isEmpty())
        writer.setText(QStringLiteral("Scanner"), page.sourceName());
    if (page.scanTime().isValid())
        writer.setText(QStringLiteral("ScanTime"), page.scanTime().toString(Qt::ISODate));

    if (!writer.write(image))
    {
        m_last_error = writer.errorString();
        return false;
    }

    return true;
}

bool
DocumentExporter::writePageImage(int page_index,
                                 const QString &path,
                                 ExportFormat format)
{
    m_last_error.clear();

    if (format != PNG && format != JPG)
    {
        Q_ASSERT(false);
        m_last_error = QStringLiteral("Unsupported export format");
        return false;
    }

    if (page_index < 0 || page_index >= m_document.pageCount())
    {
        m_last_error = QStringLiteral("No such page");
        return false;
    }

    if (path.trimmed().isEmpty())
    {
        m_last_error = QStringLiteral("Empty output path");
        return false;
    }

    const ScannedPage &page = m_document.page(page_index);
    const QImage image = page.processedImage();
    if (image.isNull())
    {
        m_last_error = QStringLiteral("No image data");
        return false;
    }

    QString fmt = formatNameForExport(format);
    const QString suffix = lowerSuffix(path);
    if (!suffix.isEmpty())
        fmt = suffix;

    if (!exportImage(image, path, fmt, page))
        return false;

    m_written_files << path;
    return true;
}

bool
DocumentExporter::exportToPDF(const QString &path)
{
    m_last_error.clear();

    //Reject empty documents and missing first page before creating a writer
    if (m_document.pageCount() <= 0)
    {
        m_last_error = QStringLiteral("No pages to export");
        return false;
    }

    const ScannedPage &first_page = m_document.page(0);
    const QImage first_image = first_page.processedImage();
    if (first_image.isNull())
    {
        m_last_error = QStringLiteral("Page 1 has no image data");
        return false;
    }

    QFileInfo out_info(path);
    const QDir out_dir(out_info.absolutePath());
    if (!out_dir.exists())
    {
        m_last_error = QStringLiteral("Output directory does not exist");
        return false;
    }

    //Temp file beside target so the final rename replaces it atomically
    QTemporaryFile tmp(out_dir.filePath(QStringLiteral("qscan_export_XXXXXX.pdf")));
    tmp.setAutoRemove(false);
    if (!tmp.open())
    {
        m_last_error = QStringLiteral("Failed to create temporary PDF");
        return false;
    }
    const QString tmp_path = tmp.fileName();
    tmp.close();

    QPdfWriter writer(tmp_path);

    //Title from filename or fixed setter; author only when set
    const QString title = m_auto_title ? out_info.completeBaseName() : m_title;
    const QString author = m_author.trimmed();
    writer.setCreator(m_document.creatorProgram());
    writer.setTitle(title);
    if (!author.isEmpty())
        writer.setAuthor(author);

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
        m_last_error = QStringLiteral("Failed to create PDF");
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
            m_last_error = QStringLiteral("Page %1 has no image data").arg(i + 1);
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
                m_last_error = QStringLiteral("Failed to create new PDF page");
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

    //QPDF injects extra metadata; on failure keep the QPdfWriter output
#ifdef HAVE_QPDF
    {
        QString qpdf_err;
        const bool ok = injectPdfMetadataWithQpdf(m_document, tmp_path, path,
            title, author, qpdf_err);
        if (ok)
        {
            QFile::remove(tmp_path);
            return true;
        }
        Debug(QS("PDF metadata: QPDF injection failed: %s; QPdfWriter metadata kept", CSTR(qpdf_err)));
        //Fallback: keep the Qt-generated PDF if QPDF is unavailable/broken
        if (!QFile::remove(path))
        {
            //Ignore; rename below will fail if overwriting isn't possible
        }
        if (!QFile::rename(tmp_path, path))
        {
            m_last_error = qpdf_err.isEmpty()
                ? QStringLiteral("Failed to write output PDF")
                : QStringLiteral("QPDF metadata injection failed: %1").arg(qpdf_err);
            QFile::remove(tmp_path);
            return false;
        }
        return true;
    }
#else
    Debug(QS("PDF metadata: QPDF support not compiled in; QPdfWriter metadata kept"));
    if (!QFile::remove(path))
    {
        //Ignore; rename below will fail if overwriting isn't possible
    }
    if (!QFile::rename(tmp_path, path))
    {
        m_last_error = QStringLiteral("Failed to write output PDF");
        QFile::remove(tmp_path);
        return false;
    }
    return true;
#endif
}

bool
DocumentExporter::exportToTIFF(const QString &path)
{
    m_last_error.clear();

#ifndef HAVE_TIFF
    Q_UNUSED(path);
    m_last_error = QStringLiteral("TIFF export is not available in this version");
    return false;
#else
    if (m_document.pageCount() <= 0)
    {
        m_last_error = QStringLiteral("No pages to export");
        return false;
    }

    QFileInfo out_info(path);
    const QDir out_dir(out_info.absolutePath());
    if (!out_dir.exists())
    {
        m_last_error = QStringLiteral("Output directory does not exist");
        return false;
    }

    //Document-wide string tags repeat on every page IFD
    const QString title = m_auto_title ? out_info.completeBaseName() : m_title;
    const QString author = m_author.trimmed();
    const QString software = m_document.creatorProgram().trimmed();

    ::TIFF *tiff_file = TIFFOpen(path.toLocal8Bit().constData(), "w");
    if (!tiff_file)
    {
        m_last_error = QStringLiteral("Failed to create TIFF file");
        return false;
    }

    //Each page becomes one directory in the same TIFF file
    for (int i = 0; i < m_document.pageCount(); ++i)
    {
        const ScannedPage &page = m_document.page(i);
        const QImage source = page.processedImage();
        if (source.isNull())
        {
            m_last_error = QStringLiteral("Page %1 has no image data").arg(i + 1);
            TIFFClose(tiff_file);
            return false;
        }

        const bool grayscale = source.isGrayscale();
        const QImage image = grayscale
            ? source.convertToFormat(QImage::Format_Grayscale8)
            : source.convertToFormat(QImage::Format_RGB888);

        if (image.isNull())
        {
            m_last_error = QStringLiteral("Failed to convert page %1 for TIFF export").arg(i + 1);
            TIFFClose(tiff_file);
            return false;
        }

        //One IFD per page with 8-bit gray or RGB LZW samples
        const uint32_t width = (uint32_t)image.width();
        const uint32_t height = (uint32_t)image.height();
        const uint16_t samples_per_pixel = grayscale ? 1 : 3;
        const uint16_t photometric = grayscale ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB;
        const int dpi = page.hasEffectiveResolutionDpi() ? page.effectiveResolutionDpi() : 0;

        TIFFSetField(tiff_file, TIFFTAG_IMAGEWIDTH, width);
        TIFFSetField(tiff_file, TIFFTAG_IMAGELENGTH, height);
        TIFFSetField(tiff_file, TIFFTAG_BITSPERSAMPLE, 8);
        TIFFSetField(tiff_file, TIFFTAG_SAMPLESPERPIXEL, samples_per_pixel);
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
                m_last_error = QStringLiteral("Failed to write TIFF page %1").arg(i + 1);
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
        m_last_error = QStringLiteral("No pages to export");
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

