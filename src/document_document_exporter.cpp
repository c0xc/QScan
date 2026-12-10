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

#include "document/documentexporter.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QPainter>
#include <QPdfWriter>
#include <QSet>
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

namespace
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
                          QString &error_out)
{
    error_out.clear();

    try
    {
        QPDF pdf;
        pdf.processFile(in_pdf.toStdString().c_str());

        QPDFObjectHandle trailer = pdf.getTrailer();
        QPDFObjectHandle info = trailer.getKey("/Info");
        if (!info.isDictionary())
        {
            info = QPDFObjectHandle::newDictionary();
            trailer.replaceKey("/Info", info);
        }

        const QString creator = QStringLiteral("%1 (%2)").arg(doc.creatorProgram(), doc.creatorAuthor());
        const QString author = doc.creatorAuthor();
        const QString creation_date = formatPdfDateUtc(doc.createdTime());

        if (!title.isEmpty())
            info.replaceKey("/Title", pdfStr(title.toUtf8().toStdString()));
        if (!creator.isEmpty())
            info.replaceKey("/Creator", pdfStr(creator.toUtf8().toStdString()));
        if (!author.isEmpty())
            info.replaceKey("/Author", pdfStr(author.toUtf8().toStdString()));
        if (!creation_date.isEmpty())
        {
            info.replaceKey("/CreationDate", QPDFObjectHandle::newString(creation_date.toStdString()));
            info.replaceKey("/ModDate", QPDFObjectHandle::newString(creation_date.toStdString()));
        }

        QSet<QString> scanner_names;
        QSet<QString> scanner_descriptions;
        QSet<QString> backend_kinds;
        for (int i = 0; i < doc.pageCount(); i++)
        {
            const ScannedPage &p = doc.page(i);
            if (!p.sourceName().trimmed().isEmpty())
                scanner_names.insert(p.sourceName().trimmed());
            if (!p.sourceDescription().trimmed().isEmpty())
                scanner_descriptions.insert(p.sourceDescription().trimmed());
            if (!p.backendKind().trimmed().isEmpty())
                backend_kinds.insert(p.backendKind().trimmed());
        }

        QStringList scanner_names_list = scanner_names.values();
        scanner_names_list.sort();
        QStringList backend_kinds_list = backend_kinds.values();
        backend_kinds_list.sort();

        const QString scanner_names_text = scanner_names_list.join(QStringLiteral("; "));
        const QString backend_kinds_text = backend_kinds_list.join(QStringLiteral("; "));

        //Standard-ish place: keywords (best effort; limited structure)
        QStringList keywords;
        keywords << QStringLiteral("QScan");
        if (!scanner_names_list.isEmpty())
            keywords << QStringLiteral("scanner=%1").arg(scanner_names_text);
        if (!backend_kinds_list.isEmpty())
            keywords << QStringLiteral("backend=%1").arg(backend_kinds_text);

        info.replaceKey("/Keywords", pdfStr(keywords.join(QStringLiteral("; ")).toStdString()));

        //Custom fields (exact values; may be ignored by some consumers)
        info.replaceKey("/QScanPageCount", pdfStr(QString::number(doc.pageCount()).toStdString()));
        if (!scanner_names_text.isEmpty())
            info.replaceKey("/QScanScannerNames", pdfStr(scanner_names_text.toUtf8().toStdString()));

        if (!scanner_descriptions.isEmpty())
        {
            QStringList desc_list = scanner_descriptions.values();
            desc_list.sort();
            info.replaceKey("/QScanScannerDescriptions", pdfStr(desc_list.join(QStringLiteral("; ")).toUtf8().toStdString()));
        }

        if (!backend_kinds_text.isEmpty())
            info.replaceKey("/QScanBackendKinds", pdfStr(backend_kinds_text.toUtf8().toStdString()));

        if (!doc.creatorProgram().trimmed().isEmpty())
            info.replaceKey("/QScanCreatorApp", pdfStr(doc.creatorProgram().trimmed().toUtf8().toStdString()));
        if (!doc.creatorAuthor().trimmed().isEmpty())
            info.replaceKey("/QScanCreatorAuthor", pdfStr(doc.creatorAuthor().trimmed().toUtf8().toStdString()));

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

DocumentExporter::DocumentExporter(const Document &document)
              : m_document(document)
{
}

bool
DocumentExporter::exportDocument(const QString &path,
                                 ExportFormat format)
{
    m_last_error.clear();
    m_written_files.clear();

    if (m_document.pageCount() <= 0)
    {
        m_last_error = QStringLiteral("No pages to export");
        return false;
    }

    if (path.trimmed().isEmpty())
    {
        m_last_error = QStringLiteral("Empty output path");
        return false;
    }

    bool ok = false;
    if (format == PDF)
        ok = exportToPDF(path);
    else if (format == TIFF)
        ok = exportToTIFF(path);
    else
    {
        Q_ASSERT(false);
        m_last_error = QStringLiteral("Unsupported export format");
        return false;
    }

    if (ok)
        m_written_files << path;

    return ok;
}

bool
DocumentExporter::exportSingleImage(int page_index,
                                   const QString &path,
                                   ExportFormat format)
{
    m_last_error.clear();
    m_written_files.clear();

    return writePageImage(page_index, path, format);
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

QString
DocumentExporter::lastError() const
{
    return m_last_error;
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

QStringList
DocumentExporter::plannedFiles(const QString &base_path,
                               ExportFormat format,
                               const QList<int> &page_indexes) const
{
    QStringList paths;
    const QString suffix = formatNameForExport(format);
    if (suffix.isEmpty())
        return paths;

    for (int index : page_indexes)
        paths << pagedFileName(base_path, index, suffix);

    return paths;
}

QStringList
DocumentExporter::writtenFiles() const
{
    return m_written_files;
}

bool
DocumentExporter::exportPagesAsImages(const QString &base_path,
                                      ExportFormat format,
                                      const QList<int> &page_indexes)
{
    m_last_error.clear();
    m_written_files.clear();

    QList<int> valid;
    for (int index : page_indexes)
    {
        if (index >= 0 && index < m_document.pageCount())
            valid << index;
    }

    if (valid.isEmpty())
    {
        m_last_error = QStringLiteral("No pages to export");
        return false;
    }

    const QStringList targets = plannedFiles(base_path, format, valid);
    if (targets.size() != valid.size())
    {
        Q_ASSERT(false);
        m_last_error = QStringLiteral("Unsupported export format");
        return false;
    }

    for (int i = 0; i < valid.size(); ++i)
    {
        if (!writePageImage(valid.at(i), targets.at(i), format))
            return false;
    }

    return true;
}

bool
DocumentExporter::exportToPDF(const QString &path)
{
    m_last_error.clear();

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
    const QString creator = QStringLiteral("%1 (%2)").arg(m_document.creatorProgram(), m_document.creatorAuthor());
    writer.setCreator(creator);
    writer.setTitle(out_info.completeBaseName());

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

#ifdef HAVE_QPDF
    {
        QString qpdf_err;
        const bool ok = injectPdfMetadataWithQpdf(m_document, tmp_path, path, out_info.completeBaseName(), qpdf_err);
        if (ok)
        {
            QFile::remove(tmp_path);
            return true;
        }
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

    ::TIFF *tiff_file = TIFFOpen(path.toLocal8Bit().constData(), "w");
    if (!tiff_file)
    {
        m_last_error = QStringLiteral("Failed to create TIFF file");
        return false;
    }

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
        TIFFSetField(tiff_file, TIFFTAG_SOFTWARE, "QScan");
        TIFFSetField(tiff_file, TIFFTAG_SUBFILETYPE, 0);
        TIFFSetField(tiff_file, TIFFTAG_PAGENUMBER, (uint16_t)i, (uint16_t)m_document.pageCount());

        if (dpi > 0)
        {
            TIFFSetField(tiff_file, TIFFTAG_RESOLUTIONUNIT, RESUNIT_INCH);
            TIFFSetField(tiff_file, TIFFTAG_XRESOLUTION, (float)dpi);
            TIFFSetField(tiff_file, TIFFTAG_YRESOLUTION, (float)dpi);
        }

        if (page.scanTime().isValid())
        {
            const QByteArray timestamp = page.scanTime().toString(QStringLiteral("yyyy:MM:dd HH:mm:ss")).toLocal8Bit();
            TIFFSetField(tiff_file, TIFFTAG_DATETIME, timestamp.constData());
        }

        if (!page.sourceName().trimmed().isEmpty())
        {
            const QByteArray description = page.sourceName().trimmed().toLocal8Bit();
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
