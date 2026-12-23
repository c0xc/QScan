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
** along with QScan.  If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/

#ifndef SCAN_DOCUMENT_SCAN_CONTROLLER_HPP
#define SCAN_DOCUMENT_SCAN_CONTROLLER_HPP

#include <QObject>
#include <QString>
#include <QImage>

#include "processing/scan_image.hpp"
#include "scan/scan_capabilities.hpp"
#include "scan/scan_page_info.hpp"

class Document;
class ScanSource;
class ScannedPage;

class DocumentScanController : public QObject
{
    Q_OBJECT

public:

    //DocumentScanController(source, document, parent)
    //Turns results of one source into pages of one document
    //Owns neither source nor document
    explicit
    DocumentScanController(ScanSource *source,
                           Document *document,
                           QObject *parent = 0);

    //document() -> document
    //Document that receives accepted results
    Document *
    document() const;

    //page(index) -> page|null
    //Accepted page at document index, null when index is out of range
    ScannedPage *
    page(int index) const;

    //requestScan(params) -> started
    //Starts one source operation with params
    //False when source is busy, unusable or refuses the request
    bool
    requestScan(const ScanParameters &params);

    //cancelScan() -> void
    //Requests cancellation; outcome arrives as a terminal signal
    void
    cancelScan();

    //acceptedPageCount() -> count
    //Results accepted during the active or most recent operation
    int
    acceptedPageCount() const;

    //requestedAreaMm() -> mm
    //Area of the active or most recent request; empty for the device default
    QSizeF
    requestedAreaMm() const;

    //requestedResolutionDpi() -> dpi
    //Resolution of the active or most recent request; 0 when unknown
    int
    requestedResolutionDpi() const;

    //isOperationActive() -> active
    //True between operationStarted and a terminal signal
    bool
    isOperationActive() const;

signals:

    void
    operationStarted();

    //document_index is the position of the appended page
    void
    pageAccepted(int document_index);

    void
    operationFinished(int accepted_pages);

    void
    operationCanceled(int accepted_pages);

    void
    operationFailed(const QString &message);

private slots:

    //Enters the active state once the source reports the operation running
    void
    onScanStarted();

    //Accepts one delivered result; page_number stays a backend detail
    void
    onPageScanned(const ScanImage &image,
                  int page_number,
                  const qscan::ScanPageInfo &page_info);

    //Ends the operation after its last result
    void
    onScanComplete();

    //Ends the operation without a result or after the last accepted one
    void
    onScanCanceled();

    //Ends the operation on a source fault
    void
    onScanError(const QString &message);

private:

    //Source whose results are accepted; not owned
    ScanSource *m_source;

    //Document receiving accepted results; not owned
    Document *m_document;

    //Settings of the requested operation, applied to its pages
    ScanParameters m_requested_params;

    //True while m_requested_params belongs to the current request
    bool m_params_valid;

    //Results accepted since the current request started
    int m_accepted_page_count;

    //True while the source reports the operation running
    bool m_operation_active;

    //appendAcceptedPage(image, info) -> document_index
    //Builds a page from one result and appends it; -1 when nothing was added
    int
    appendAcceptedPage(const ScanImage &image,
                       const qscan::ScanPageInfo &page_info);

    //applyReportedDocumentSize(page, info) -> void
    //Stores paper size reported by the result or by the source
    void
    applyReportedDocumentSize(ScannedPage &page,
                              const qscan::ScanPageInfo &page_info) const;
};

#endif //SCAN_DOCUMENT_SCAN_CONTROLLER_HPP
