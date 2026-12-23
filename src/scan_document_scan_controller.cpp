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

#include "scan/document_scan_controller.hpp"

#include <QDateTime>

#include "document/document.hpp"
#include "document/scannedpage.hpp"
#include "scan/scan_source.hpp"

DocumentScanController::DocumentScanController(ScanSource *source,
                                               Document *document,
                                               QObject *parent)
        : QObject(parent),
          m_source(source),
          m_document(document),
          m_requested_params(),
          m_params_valid(false),
          m_accepted_page_count(0),
          m_operation_active(false)
{
    if (!m_source)
        return;

    connect(m_source, &ScanSource::scanStarted,
            this, &DocumentScanController::onScanStarted);
    connect(m_source, &ScanSource::pageScanned,
            this, &DocumentScanController::onPageScanned);
    connect(m_source, &ScanSource::scanComplete,
            this, &DocumentScanController::onScanComplete);
    connect(m_source, &ScanSource::scanCanceled,
            this, &DocumentScanController::onScanCanceled);
    connect(m_source, &ScanSource::scanError,
            this, &DocumentScanController::onScanError);
}

Document *
DocumentScanController::document() const
{
    return m_document;
}

ScannedPage *
DocumentScanController::page(int index) const
{
    if (!m_document || index < 0 || index >= m_document->pageCount())
        return nullptr;

    return &m_document->page(index);
}

bool
DocumentScanController::requestScan(const ScanParameters &params)
{
    if (!m_source || m_operation_active)
        return false;

    m_requested_params = params;
    m_params_valid = true;
    m_accepted_page_count = 0;

    if (m_source->startScan(params))
        return true;

    m_params_valid = false;
    return false;
}

void
DocumentScanController::cancelScan()
{
    if (!m_source)
        return;

    m_source->cancelScan();
}

int
DocumentScanController::acceptedPageCount() const
{
    return m_accepted_page_count;
}

QSizeF
DocumentScanController::requestedAreaMm() const
{
    if (!m_params_valid)
        return QSizeF();

    return m_requested_params.scan_area;
}

int
DocumentScanController::requestedResolutionDpi() const
{
    return m_params_valid ? m_requested_params.resolution : 0;
}

bool
DocumentScanController::isOperationActive() const
{
    return m_operation_active;
}

void
DocumentScanController::onScanStarted()
{
    m_operation_active = true;
    m_accepted_page_count = 0;
    emit operationStarted();
}

void
DocumentScanController::onPageScanned(const ScanImage &image,
                                      int page_number,
                                      const qscan::ScanPageInfo &page_info)
{
    //The backend ordinal is not a document position
    Q_UNUSED(page_number);

    const int index = appendAcceptedPage(image, page_info);
    if (index < 0)
        return;

    ++m_accepted_page_count;
    emit pageAccepted(index);
}

void
DocumentScanController::onScanComplete()
{
    if (!m_operation_active && !m_params_valid)
        return;

    m_operation_active = false;
    m_params_valid = false;
    emit operationFinished(m_accepted_page_count);
}

void
DocumentScanController::onScanCanceled()
{
    if (!m_operation_active && !m_params_valid)
        return;

    m_operation_active = false;
    m_params_valid = false;
    emit operationCanceled(m_accepted_page_count);
}

void
DocumentScanController::onScanError(const QString &message)
{
    //Preview faults also arrive here, so an idle controller stays silent
    if (!m_operation_active && !m_params_valid)
        return;

    m_operation_active = false;
    m_params_valid = false;
    emit operationFailed(message);
}

int
DocumentScanController::appendAcceptedPage(const ScanImage &image,
                                           const qscan::ScanPageInfo &page_info)
{
    if (!m_document || image.isNull())
        return -1;

    ScannedPage page;
    page.setImage(image);
    page.setScanTime(QDateTime::currentDateTime());
    page.setAutoCropApplied(false);

    //Camera frames keep the untouched capture for warp control
    if (page_info.backend_kind == QStringLiteral("Webcam"))
    {
        page.setOriginalImage(image);
        page.clearCameraDocument();
    }

    page.setBackendKind(page_info.backend_kind);
    page.setBackendDetails(page_info.backend_details);
    if (page_info.has_effective_resolution_dpi)
        page.setEffectiveResolutionDpi(page_info.effective_resolution_dpi);
    if (page_info.has_effective_color_mode)
        page.setEffectiveColorMode(page_info.effective_color_mode);

    if (m_source)
    {
        page.setSourceName(m_source->deviceName());
        page.setSourceDescription(m_source->deviceDescription());
    }

    applyReportedDocumentSize(page, page_info);

    if (m_params_valid)
    {
        page.setScanResolutionDpi(m_requested_params.resolution);
        page.setScanColorMode(m_requested_params.color_mode);
        page.setScanBrightness(m_requested_params.brightness);
        page.setScanContrast(m_requested_params.contrast);
        page.setAutoPageSize(m_requested_params.auto_page_size);
        page.setDetectPageSize(m_requested_params.detect_page_size);
        page.setScanAreaMm(m_requested_params.scan_area);
        page.setUsedAdf(m_requested_params.use_adf);
        page.setUsedDuplex(m_requested_params.use_duplex);
    }

    m_document->addPage(page);
    return m_document->pageCount() - 1;
}

void
DocumentScanController::applyReportedDocumentSize(ScannedPage &page,
                                                  const qscan::ScanPageInfo &page_info) const
{
    if (page_info.has_reported_paper_size)
    {
        page.setReportedDocumentSizeMm(page_info.reported_paper_size_mm,
                                       page_info.reported_paper_name);
        return;
    }

    if (!m_source)
        return;

    const ScanSource::ReportedDocumentSize reported = m_source->reportedDocumentSize();
    if (reported.valid)
        page.setReportedDocumentSizeMm(reported.mm_size, reported.paper_name);
}
