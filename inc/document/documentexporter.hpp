/****************************************************************************
**
** Copyright (C) 2025 Philip Seeger (philip@c0xc.net)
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

    //Keeps a reference; the document must outlive the exporter
    DocumentExporter(const Document &document);

    //PDF and TIFF
    bool
    exportDocument(const QString &path,
                   ExportFormat format);

    //JPG and PNG
    bool
    exportSingleImage(int page_index,
                      const QString &path,
                      ExportFormat format);

    //JPG and PNG, one file per page index
    bool
    exportPagesAsImages(const QString &base_path,
                        ExportFormat format,
                        const QList<int> &page_indexes);

    //Paths this exporter wrote; empty before the first success
    QStringList
    writtenFiles() const;

    //Paths exportPagesAsImages would write; nothing is written
    QStringList
    plannedFiles(const QString &base_path,
                 ExportFormat format,
                 const QList<int> &page_indexes) const;

    //Why the last call failed; empty after success
    QString
    lastError() const;

private:

    const Document &m_document;
    QString m_last_error;
    QStringList m_written_files;

    bool
    exportToPDF(const QString &path);

    bool
    exportToTIFF(const QString &path);

    //Writes image; reads scanner name and scan time from page
    bool
    exportImage(const QImage &image,
                const QString &path,
                const QString &format,
                const ScannedPage &page);

    bool
    writePageImage(int page_index,
                   const QString &path,
                   ExportFormat format);

    //Returns <base>_NNN.<suffix> for the given page index.
    QString
    pagedFileName(const QString &base_path,
                  int page_index_0,
                  const QString &suffix) const;

};

#endif //DOCUMENT_DOCUMENTEXPORTER_HPP
