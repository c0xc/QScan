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
** along with QScan. If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/

#ifndef DOCUMENT_DOCUMENTEXPORTER_HPP
#define DOCUMENT_DOCUMENTEXPORTER_HPP

#include <QString>
#include <QStringList>

#include "document/document.hpp"
#include "document/scannedpage.hpp"

#ifdef HAVE_JPEG
struct jpeg_common_struct;
struct jpeg_compress_struct;
#endif

/**
 * Handles exporting scanned documents to various formats.
 * Abstracts the export mechanism to allow swapping backends.
 */
class DocumentExporter
{
public:

    /**
     * Supported export formats.
     */
    enum ExportFormat
    {
        JPG,
        PNG,
        PDF,
        TIFF
    };

    //How output_path is used: destination file, or base name for per-page files
    enum ExportMode
    {
        SingleFile,
        MultiPage
    };

    struct PageExportTarget
    {
        int page_index;
        QString path;
    };

    //Keeps a reference; the document must outlive the exporter
    DocumentExporter(const Document &document,
                     const QString &output_path,
                     ExportMode mode);

    //Optional author for PDF metadata
    void
    setAuthor(const QString &author);

    //Fixed PDF title
    void
    setTitle(const QString &title);

    //Set auto-generated filename as PDF title
    void
    setAutoTitle(bool auto_named = true);

    struct Error
    {
        enum class Cause
        {
            None,
            WrongMode,
            EmptyOutputPath,
            EmptyImageFormat,
            UnsupportedFormat,
            PageOutOfRange,
            NoPages,
            NoImageData,
            UnsupportedPageLayout,
            OutputDirectoryMissing,
            TemporaryFileFailed,
            TemporaryDirUnavailable,
            OutputOpenFailed,
            OutputWriteFailed,
            EncoderCreateFailed,
            EncodeFailed,
            FormatUnavailable,
            LosslessPdfUnavailable,
            PdfJpegUnavailable,
            QpdfFailed
        };

        Cause cause = Cause::None;
        //0-based; -1 when not page-specific
        int page_index = -1;
        //Affected file when known
        QString path;
        //Raw Qt or library error text when available
        QString detail;

        //True when a failure is recorded
        bool
        hasError() const;

        //True when no failure is recorded
        explicit operator bool() const;
    };

    //PDF mode; false = JPEG compression, true = lossless stored depth/ICC
    //False when requested mode unavailable
    bool
    setPdfLossless(bool lossless);

    //PDF JPEG quality; clamped to jpegQualityMin()..jpegQualityMax()
    //False when PDF JPEG quality unavailable
    bool
    setPdfJpegQuality(int quality);

    //Lowest accepted JPEG encoder quality
    static int
    jpegQualityMin();

    //Highest accepted JPEG encoder quality
    static int
    jpegQualityMax();

    //Default JPEG quality for encoded output
    static int
    jpegQualityDefault();

    //List of planned pages and their filenames
    QList<PageExportTarget>
    plannedPageTargets(ExportFormat format,
                       const QList<int> &page_indexes) const;

    //Filenames for all pages
    QList<PageExportTarget>
    allPageTargets(ExportFormat format) const;

    //True when format is compiled into exporter
    static bool
    supportsFormat(ExportFormat format);

    //True when PDF export embeds stored scan samples with stored depth, channels and ICC
    static bool
    supportsLosslessPdfExport();

    //True when PDF JPEG quality can be configured
    static bool
    supportsPdfJpegQuality();

    //Whole document into output_path; SingleFile only
    bool
    exportToPDF();

    //Whole document into output_path; SingleFile only
    bool
    exportToTIFF();

    //One page into output_path; SingleFile only
    bool
    exportToPNG(int page_index);

    //One page into output_path; SingleFile only
    bool
    exportToJPG(int page_index);

    //One file per target; MultiPage only; empty targets means every page
    bool
    exportPagesToPNG(const QList<PageExportTarget> &targets = {});

    //One file per target; MultiPage only; empty targets means every page
    bool
    exportPagesToJPG(const QList<PageExportTarget> &targets = {});

    //Files written
    QStringList
    writtenFiles() const;

    //Failure from last export; cause None when none
    const Error &
    lastError() const;

private:

    const Document &m_document;
    QString m_output_path;
    ExportMode m_mode;
    QString m_author;
    QString m_title;
    bool m_auto_title;
    bool m_pdf_lossless;
    int m_pdf_jpeg_quality;
    Error m_last_error;
    QStringList m_written_files;

    void
    setError(Error::Cause cause,
             int page_index = -1,
             const QString &path = QString(),
             const QString &detail = QString());

    bool
    startExport(ExportMode mode);

    QString
    pagedFileName(const QString &base_path,
                  int page_index_0,
                  const QString &suffix) const;

    bool
    exportImage(const QImage &image,
                const QString &path,
                const QString &format,
                const ScannedPage &page);

#ifdef HAVE_PNG
    //Writes stored samples at their stored bit depth
    bool
    writePngFile(const ScanImage &image,
                 const ScannedPage &page,
                 const QString &path);
#endif

#ifdef HAVE_JPEG
    //Encodes 8-bit Gray/RGB JPEG bytes; 16-bit samples reduce per row
    static Error
    encodeJpegToByteArray(const ScanImage &image,
                          int quality,
                          QByteArray &out);

    //Baseline JPEG is 8-bit; 16-bit samples reduce per row
    bool
    writeJpegFile(const ScanImage &image,
                  const ScannedPage &page,
                  const QString &path);

    //ICC profile travels in APP2 ICC_PROFILE chunks
    static void
    writeJpegIcc(jpeg_compress_struct &cinfo,
                 const QByteArray &icc);

    //libjpeg error exit; longjmps back into writeJpegFile's setjmp
    static void
    jpegErrorExit(jpeg_common_struct *cinfo);

    static uchar
    sample16To8Bit(quint16 value);
#endif

    //True when this build compiles a direct encoder for the format
    static bool
    hasDirectEncoder(ExportFormat format);

    bool
    writePageImage(int page_index,
                   const QString &path,
                   ExportFormat format);

    bool
    exportToPDF(const QString &path);

    bool
    writePdfWithQt(const QString &path);

    //Writes direct image PDF to path
    bool
    writePdfWithQpdf(const QString &path);

    bool
    exportToTIFF(const QString &path);

    bool
    writePages(ExportFormat format,
               const QList<PageExportTarget> &targets);

};

#endif //DOCUMENT_DOCUMENTEXPORTER_HPP
