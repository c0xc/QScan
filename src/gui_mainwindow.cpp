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

#include <QFileDialog>
#include <QMessageBox>
#include <QFileInfo>
#include <QFont>
#include <QLabel>
#include <QSizePolicy>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QWidget>
#include <QTimer>
#include <QVector>

#include "gui/mainwindow.hpp"
#include "core/profilesettings.hpp"
#include "scan/document_size.hpp"
#include "processing/page_renderer.hpp"

namespace
{

static QString
formatPx(const QSize &px)
{
    if (!px.isValid() || px.isEmpty())
        return QString();

    return QStringLiteral("%1×%2 px").arg(px.width()).arg(px.height());
}

static QString
formatMmCompact(const QSizeF &mm)
{
    if (mm.isEmpty())
        return QString();

    return QStringLiteral("%1×%2 mm")
        .arg(mm.width(), 0, 'f', 0)
        .arg(mm.height(), 0, 'f', 0);
}

static ScanParameters
computeSingleImagePreviewParams(ScanSource *source)
{
    ScanParameters preview_params;
    //Preview should be fast; prefer 75 DPI gray, but some devices expose a restricted set
    preview_params.resolution = 75;
    preview_params.color_mode = QStringLiteral("Gray");
    preview_params.auto_page_size = true;

    if (!source)
        return preview_params;

    const ScanCapabilities caps = source->capabilities();

    if (!caps.supported_resolutions.isEmpty())
    {
        int chosen_res = preview_params.resolution;
        if (!caps.supported_resolutions.contains(chosen_res))
        {
            //Prefer the smallest supported resolution for speed
            chosen_res = caps.supported_resolutions.first();
            for (int r : caps.supported_resolutions)
                chosen_res = (r < chosen_res ? r : chosen_res);
        }
        preview_params.resolution = chosen_res;
    }

    if (!caps.supported_color_modes.isEmpty() && !caps.supported_color_modes.contains(preview_params.color_mode))
    {
        //Prefer Gray if present, otherwise take first advertised mode
        QString chosen_mode = caps.supported_color_modes.first();
        if (caps.supported_color_modes.contains(QStringLiteral("Gray")))
            chosen_mode = QStringLiteral("Gray");
        preview_params.color_mode = chosen_mode;
    }

    return preview_params;
}

} //namespace

MainWindow::MainWindow(ScanSource *source, QWidget *parent)
          : QMainWindow(parent),
            m_scan_source(source),
            m_document(0),
            m_exporter(0),
                        m_scan_crop_detector(0),
                        m_camera_crop_detector(0),
            m_preview(0),
            m_page_list(0),
            m_control_panel(0),
            m_splitter(0),
            m_toolbar(0),
            m_status_bar(0),
            m_scanner_status_label(0),
            m_page_status_label(0),
            m_size_status_label(0),
            m_crop_mode(ScanControlPanel::CropOff),
            m_current_page_index(-1),
            m_auto_crop_tuning_level(0),
            m_last_preview_crop_rect_norm(QRectF(0.0, 0.0, 1.0, 1.0)),
            m_scan_session_base_index(0),
            m_scan_session_precreated_blank_index(-1),
            m_scan_session_has_received_page(false),
            m_scan_session_params(),
            m_scan_session_params_valid(false),
            m_branding_label(0)
{
    setWindowTitle(tr("QScan"));
    resize(1200, 700);

    //Create document
    m_document = new Document(this);

    //Create exporter
    m_exporter = new DocumentExporter;

    //Create processors
    m_scan_crop_detector = new ScanCropDetector;
    m_camera_crop_detector = new CameraCropDetector;
    m_auto_crop_base_config = m_scan_crop_detector->config();

    //Setup UI
    setupUi();
    createActions();
    createToolbar();

    //Update status bar
    updateStatusBar();

    //Connect scan source signals if available
    if (m_scan_source)
    {
        connect(m_scan_source, SIGNAL(pageScanned(const QImage&, int, const qscan::ScanPageInfo&)),
            this, SLOT(onPageScanned(const QImage&, int, const qscan::ScanPageInfo&)));
        connect(m_scan_source, &ScanSource::scanStarted, this, [this]()
        {
            if (m_act_scan) m_act_scan->setEnabled(false);
            if (m_act_preview) m_act_preview->setEnabled(false);
            if (m_act_cancel) m_act_cancel->setEnabled(true);

            if (m_scanner_status_label)
                m_scanner_status_label->setText(tr("\u231b Scanning..."));
        });
        connect(m_scan_source, SIGNAL(scanComplete()),
                this, SLOT(onScanComplete()));
        connect(m_scan_source, SIGNAL(scanCanceled()),
            this, SLOT(onScanCanceled()));
        connect(m_scan_source, SIGNAL(scanError(const QString&)),
                this, SLOT(onScanError(const QString&)));
        connect(m_scan_source, &ScanSource::scanCancelRequested, this, [this]()
        {
            if (m_act_cancel) m_act_cancel->setEnabled(false);
        });
        connect(m_scan_source, SIGNAL(scanStatusMessage(const QString&)),
            this, SLOT(onScanStatusMessage(const QString&)));
        connect(m_scan_source, SIGNAL(progressChanged(int)),
                this, SLOT(onProgressChanged(int)));
        connect(m_scan_source, SIGNAL(previewFrameReady(const QImage&)),
                this, SLOT(onPreviewFrameReady(const QImage&)));
    }
}

MainWindow::~MainWindow()
{
    //Stop live preview if active
    if (m_scan_source && m_scan_source->isPreviewActive())
    {
        m_scan_source->stopPreview();
    }

    delete m_exporter;
    delete m_scan_crop_detector;
    delete m_camera_crop_detector;
}

void
MainWindow::setupUi()
{
    //Create central layout
    QWidget *central = new QWidget(this);
    QHBoxLayout *layout = new QHBoxLayout(central);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    //Create main splitter
    m_splitter = new QSplitter(Qt::Horizontal, central);
    layout->addWidget(m_splitter);

    //Create page list
    m_page_list = new PageListWidget(m_document, m_splitter);
    m_page_list->setMinimumWidth(160);
    connect(m_page_list, SIGNAL(pageSelected(int)),
        this, SLOT(onPageSelected(int)));
    connect(m_page_list, SIGNAL(deletePageRequested(int)),
        this, SLOT(onDeletePageRequested(int)));

    //Create preview
    m_preview = new ScanPreviewWidget(m_splitter);
    m_preview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_preview->showPlaceholder();
    connect(m_preview, SIGNAL(cropRectEdited(const QRectF&)),
        this, SLOT(onPreviewCropRectEdited(const QRectF&)));
    connect(m_preview, SIGNAL(hintPointClicked(const QPointF&)),
        this, SLOT(onPreviewHintPointClicked(const QPointF&)));

    //Create right-side control panel and branding
    QWidget *right_panel = new QWidget(m_splitter);
    QVBoxLayout *right_layout = new QVBoxLayout(right_panel);
    right_layout->setContentsMargins(0, 0, 0, 0);
    right_layout->setSpacing(8);

    m_control_panel = new ScanControlPanel(right_panel);
    right_layout->addWidget(m_control_panel, 1);
    connect(m_control_panel, SIGNAL(rotateLeftRequested()),
        this, SLOT(onRotateLeftRequested()));
    connect(m_control_panel, SIGNAL(rotateRightRequested()),
        this, SLOT(onRotateRightRequested()));
    connect(m_control_panel, SIGNAL(cropModeChanged(int)),
        this, SLOT(onCropModeChanged(int)));
    connect(m_control_panel, SIGNAL(nextCropRequested()),
        this, SLOT(onNextCropRequested()));
    connect(m_control_panel, SIGNAL(adfModeChanged(bool)),
        this, SLOT(onAdfModeChanged(bool)));

    m_branding_label = new QLabel(tr("QScan"), right_panel);
    QFont branding_font = m_branding_label->font();
    branding_font.setBold(true);
    m_branding_label->setFont(branding_font);
    m_branding_label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    right_layout->addWidget(m_branding_label, 0);

    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setStretchFactor(2, 0);

    QList<int> initial_sizes;
    initial_sizes << 220 << 800 << 320;
    m_splitter->setSizes(initial_sizes);

    setCentralWidget(central);

    //Create status bar widgets
    m_status_bar = new QStatusBar(this);
    setStatusBar(m_status_bar);

    m_scanner_status_label = new QLabel(tr("Ready"), this);
    m_page_status_label = new QLabel(tr("No pages"), this);
    m_size_status_label = new QLabel(tr("Area: N/A"), this);

    m_status_bar->addWidget(m_scanner_status_label);
    m_status_bar->addPermanentWidget(m_page_status_label);
    m_status_bar->addPermanentWidget(m_size_status_label, 1);

    //Hide page list for single-page workflows
    hidePageList();
}

void
MainWindow::createActions()
{
    m_act_scan = new QAction(tr("&Scan"), this);
    connect(m_act_scan, SIGNAL(triggered()),
            this, SLOT(onScanClicked()));

    m_act_preview = new QAction(tr("&Preview"), this);
    m_act_preview->setCheckable(true);
    connect(m_act_preview, SIGNAL(triggered(bool)),
            this, SLOT(onPreviewToggled(bool)));

    m_act_cancel = new QAction(tr("&Cancel"), this);
    m_act_cancel->setEnabled(false);
    connect(m_act_cancel, &QAction::triggered, this, [this]()
    {
        if (!m_scan_source)
            return;
        m_scan_source->cancelScan();
        m_act_cancel->setEnabled(false);
    });

    m_act_save = new QAction(tr("&Save"), this);
    connect(m_act_save, SIGNAL(triggered()),
            this, SLOT(onSaveClicked()));

    m_act_quit = new QAction(tr("&Quit"), this);
    connect(m_act_quit, SIGNAL(triggered()),
            this, SLOT(onQuitClicked()));
}

void
MainWindow::createToolbar()
{
    m_toolbar = addToolBar(tr("Main"));
    if (!m_toolbar)
        return;

    m_toolbar->setMovable(false);
    m_toolbar->addAction(m_act_preview);
    m_toolbar->addAction(m_act_scan);
    m_toolbar->addAction(m_act_cancel);
    m_toolbar->addSeparator();
    m_toolbar->addAction(m_act_save);
    m_toolbar->addSeparator();
    m_toolbar->addAction(m_act_quit);
}

void
MainWindow::updateStatusBar()
{
    //Update scanner status text
    if (m_scanner_status_label)
    {
        if (m_scan_source && m_scan_source->isScanning())
            m_scanner_status_label->setText(tr("\u231b Scanning..."));
        else
            m_scanner_status_label->setText(tr("Ready"));
    }

    //Update page counter
    updatePageStatusLabel();

    //Update control panel state from backend capabilities and activity
    if (m_control_panel && m_scan_source)
    {
        m_control_panel->setCapabilities(m_scan_source->capabilities());
        m_control_panel->setScanControlsEnabled(!m_scan_source->isScanning());
    }
}

void
MainWindow::updatePageStatusLabel()
{
    //Handle empty document state
    if (!m_page_status_label)
        return;

    const int count = m_document ? m_document->pageCount() : 0;
    if (count <= 0)
    {
        m_page_status_label->setText(tr("No pages"));
        return;
    }

    //Show selected page index using 1-based numbering
    const int shown_index = (m_current_page_index >= 0 && m_current_page_index < count)
        ? m_current_page_index + 1
        : count;
    m_page_status_label->setText(tr("Page %1 / %2").arg(shown_index).arg(count));
}

void
MainWindow::selectPage(int index)
{
    if (!m_page_list)
        return;

    QSignalBlocker blocker(m_page_list);
    m_page_list->selectPageIndex(index);
    blocker.unblock();
    onPageSelected(index);
}

void
MainWindow::removePendingBlankPage(int index)
{
    //Validate index against current document
    if (!m_document)
        return;

    if (index < 0 || index >= m_document->pageCount())
        return;

    const ScannedPage &page = m_document->page(index);
    if (!page.rawImage().isNull())
        return;

    //Remove placeholder page and refresh page list
    m_document->removePage(index);
    if (m_page_list)
        m_page_list->refresh();

    //Rebase selected index after deletion
    if (m_current_page_index == index)
        m_current_page_index = -1;
    else if (m_current_page_index > index)
        --m_current_page_index;
}

void
MainWindow::showPageList()
{
    if (m_page_list)
        m_page_list->show();
}

void
MainWindow::hidePageList()
{
    if (m_page_list)
        m_page_list->hide();
}

void
MainWindow::applyRotation(int degrees)
{
    //Validate selected page
    if (!m_document || m_current_page_index < 0 || m_current_page_index >= m_document->pageCount())
        return;

    //Apply wrapped rotation in 90deg steps
    ScannedPage &page = m_document->page(m_current_page_index);
    const int current = page.rotation();
    int next = current + degrees;
    next %= 360;
    if (next < 0)
        next += 360;
    page.setRotation(next);

    //Refresh preview and thumbnail list
    showPreviewWithCrop(page.currentImage(), cropOverlayRectForPage(page));
    if (m_page_list)
        m_page_list->refresh();
}

void
MainWindow::setPreviewActionIdle()
{
    if (!m_act_preview)
        return;

    m_act_preview->setEnabled(true);
    m_act_preview->setChecked(false);
    m_act_preview->setText(tr("&Preview"));
}

void
MainWindow::setPreviewActionStreaming()
{
    if (!m_act_preview)
        return;

    m_act_preview->setEnabled(true);
    m_act_preview->setChecked(true);
    m_act_preview->setText(tr("Stop &Preview"));
}

void
MainWindow::setPreviewActionPending()
{
    if (!m_act_preview)
        return;

    //Pending single-frame preview request
    //Scanner preview is not a toggleable stream
    m_act_preview->setChecked(true);
    m_act_preview->setEnabled(false);
    m_act_preview->setText(tr("&Preview"));
}

void
MainWindow::onPreviewToggled(bool checked)
{
    //Validate backend
    if (!m_scan_source)
    {
        setPreviewActionIdle();
        return;
    }

    //Stop live preview
    if (!checked)
    {
        m_scan_source->stopPreview();
        setPreviewActionIdle();
        return;
    }

    //Start preview
    const bool ok = m_scan_source->startPreview();
    if (!ok)
    {
        setPreviewActionIdle();
        statusBar()->showMessage(tr("Preview failed to start"), 3000);
        return;
    }

    //Update action state
    if (m_scan_source->capabilities().hasLivePreview())
        setPreviewActionStreaming();
    else
        setPreviewActionPending();
}

void
MainWindow::onAdfModeChanged(bool enabled)
{
    Q_UNUSED(enabled);
    updateStatusBar();
}

void
MainWindow::onPreviewFrameReady(const QImage &image)
{
    if (image.isNull() || !m_preview)
        return;

    m_last_preview_image = image;

    const QRectF unit(0.0, 0.0, 1.0, 1.0);
    QRectF crop_norm = unit;

    if (m_crop_mode == ScanControlPanel::CropManual)
        crop_norm = m_last_preview_crop_rect_norm.isValid() ? m_last_preview_crop_rect_norm : unit;
    else if (m_crop_mode == ScanControlPanel::CropAuto && m_scan_source && !m_scan_source->capabilities().hasLivePreview())
        crop_norm = detectAutoCropRectNorm(image);

    m_last_preview_crop_rect_norm = crop_norm;
    showPreviewWithCrop(image, crop_norm);

    //For scanner single-image preview (not webcam live stream), reset button after receiving frame
    if (m_scan_source && !m_scan_source->capabilities().hasLivePreview())
        setPreviewActionIdle();
}

void
MainWindow::onPreviewClicked()
{
    //No dedicated click signal in ScanPreviewWidget currently
}

void
MainWindow::onPreviewCropRectEdited(const QRectF &normalized_rect)
{
    if (!m_preview)
        return;

    if (m_crop_mode == ScanControlPanel::CropOff)
        return;

    const QRectF unit(0.0, 0.0, 1.0, 1.0);
    QRectF crop = normalized_rect.isValid() ? normalized_rect : unit;
    crop = crop.intersected(unit);

    if (m_document && m_current_page_index >= 0 && m_current_page_index < m_document->pageCount())
    {
        ScannedPage &page = m_document->page(m_current_page_index);
        page.setCropRect(crop);
        page.setAutoCropApplied(false);
        if (m_page_list)
            m_page_list->refresh();
    }
    else
    {
        m_last_preview_crop_rect_norm = crop;
    }
}

bool
MainWindow::applyCameraAutoCrop(ScannedPage &page)
{
    if (!page.isCameraInput())
        return false;

    const QImage base = page.hasOriginalImage() ? page.originalImage() : page.rawImage();
    if (base.isNull())
        return false;

    if (!m_camera_crop_detector || !m_camera_crop_detector->isAvailable())
    {
        page.clearCameraDocument();
        return false;
    }

    const CameraCropDetector::DetectedDocument doc = m_camera_crop_detector->detectDocument(base);
    if (!doc.isValid())
    {
        page.clearCameraDocument();
        return false;
    }

    page.setCameraDocumentCorners(doc.corners, doc.confidence);
    return true;
}

void
MainWindow::applyReportedDocSize(ScannedPage &page, const qscan::ScanPageInfo &page_info)
{
    if (page_info.has_reported_paper_size)
    {
        page.setReportedDocumentSizeMm(page_info.reported_paper_size_mm, page_info.reported_paper_name);
        return;
    }

    if (!m_scan_source)
        return;

    const ScanSource::ReportedDocumentSize rep = m_scan_source->reportedDocumentSize();
    if (rep.valid)
        page.setReportedDocumentSizeMm(rep.mm_size, rep.paper_name);
}

bool
MainWindow::applyAutoCrop(ScannedPage &page, const std::optional<QRectF> &preferred_crop_norm)
{
    if (m_crop_mode != ScanControlPanel::CropAuto)
        return false;

    if (page.isCameraInput())
    {
        const bool available = m_camera_crop_detector && m_camera_crop_detector->isAvailable();
        const bool ok = applyCameraAutoCrop(page);
        if (ok)
        {
            if (m_control_panel)
                m_control_panel->setAutoCropWarning(QString(), false);
            return true;
        }

        if (!available)
        {
            if (m_control_panel)
                m_control_panel->setAutoCropWarning(tr("OpenCV not enabled"), true);
            statusBar()->showMessage(tr("Auto-crop unavailable (OpenCV not enabled)"), 3500);
            return false;
        }

        if (m_control_panel)
            m_control_panel->setAutoCropWarning(tr("No document detected"), true);
        statusBar()->showMessage(tr("Auto-crop: no document detected"), 3500);
        return false;
    }

    //Detect crop rect on the displayed image
    //Preferred crop is used as hint; if detection fails, it is used as fallback
    const QImage display = page.currentImage();
    std::optional<QPointF> hint = std::nullopt;
    const QRectF unit(0.0, 0.0, 1.0, 1.0);
    QRectF preferred = unit;

    if (preferred_crop_norm.has_value())
    {
        preferred = preferred_crop_norm.value().intersected(unit);
        if (preferred.isValid() && preferred != unit)
            hint = preferred.center();
    }

    const QRectF crop_norm = detectAutoCropRectNorm(display, hint);

    if (crop_norm != QRectF(0.0, 0.0, 1.0, 1.0))
    {
        page.setCropRect(crop_norm);

        if (m_control_panel)
            m_control_panel->setAutoCropWarning(QString(), false);

        return true;
    }

    //Fallback: keep the known-good preferred crop instead of dropping to full image
    if (preferred.isValid() && preferred != unit)
    {
        page.setCropRect(preferred);

        if (m_control_panel)
            m_control_panel->setAutoCropWarning(QString(), false);

        statusBar()->showMessage(tr("Auto-crop: using previous crop"), 2500);
        return true;
    }

    if (m_control_panel)
        m_control_panel->setAutoCropWarning(tr("No border detected"), true);

    static const int auto_crop_no_border_message_ms = 3500;
    statusBar()->showMessage(tr("Auto-crop: no border detected"), auto_crop_no_border_message_ms);
    return false;
}

QRectF
MainWindow::cropOverlayRectForPage(const ScannedPage &page) const
{
    const QRectF unit(0.0, 0.0, 1.0, 1.0);

    if (m_crop_mode == ScanControlPanel::CropOff)
        return unit;

    if (page.isCameraInput())
    {
        if (m_crop_mode == ScanControlPanel::CropAuto && page.autoCropApplied() && page.hasCameraDocument())
            return PageRenderer::suggestedCropRectNorm(page);
        return unit;
    }

    return page.cropRect().isValid() ? page.cropRect() : unit;
}

void
MainWindow::onScanClicked()
{
    if (!m_scan_source)
    {
        QMessageBox::warning(this, tr("No Scanner"),
            tr("No scanner connected."));
        return;
    }

    //Stop live preview before scanning and uncheck button
    if (m_scan_source->isPreviewActive())
    {
        m_scan_source->stopPreview();
        setPreviewActionIdle();
    }

    //Get scan parameters from control panel
    ScanParameters params = m_control_panel->getScanParameters();

    //Start a new scan session
    m_scan_session_params = params;
    m_scan_session_params_valid = true;
    m_scan_session_has_received_page = false;

    //Each manual (non-ADF) scan creates a new page immediately and selects it
    if (!params.use_adf)
    {
        ScannedPage placeholder;
        if (m_scan_source)
        {
            placeholder.setSourceName(m_scan_source->deviceName());
            placeholder.setSourceDescription(m_scan_source->deviceDescription());
        }
        placeholder.setScanResolutionDpi(params.resolution);
        placeholder.setScanColorMode(params.color_mode);
        placeholder.setAutoPageSize(params.auto_page_size);
        placeholder.setScanAreaMm(params.scan_area);
        placeholder.setUsedAdf(params.use_adf);
        placeholder.setUsedDuplex(params.use_duplex);

        m_document->addPage(placeholder);
        const int idx = m_document->pageCount() - 1;
        m_scan_session_base_index = idx;
        m_scan_session_precreated_blank_index = idx;

        selectPage(idx);
        m_preview->showPlaceholder();

        if (m_document->pageCount() >= 2)
            showPageList();
    }
    else
    {
        //ADF scan: pages will be appended as they arrive
        m_scan_session_base_index = m_document->pageCount();
        m_scan_session_precreated_blank_index = -1;
    }

    if (m_scanner_status_label)
        m_scanner_status_label->setText(tr("\u231b Scanning..."));
    else
        statusBar()->showMessage(tr("Scanning..."));

    const bool scan_started = m_scan_source->startScan(params);
    if (!scan_started)
    {
        if (m_scanner_status_label)
            m_scanner_status_label->setText(tr("Ready"));

        if (m_scan_session_precreated_blank_index >= 0 && !m_scan_session_has_received_page)
            removePendingBlankPage(m_scan_session_precreated_blank_index);

        m_scan_session_precreated_blank_index = -1;
        m_scan_session_has_received_page = false;
        m_scan_session_params_valid = false;

        if (m_act_cancel) m_act_cancel->setEnabled(false);
        if (m_act_scan) m_act_scan->setEnabled(true);
        setPreviewActionIdle();

        statusBar()->showMessage(tr("Scan failed to start"), 3000);
        updateStatusBar();
    }
}

void
MainWindow::onSaveClicked()
{
    if (m_document->pageCount() == 0)
    {
        QMessageBox::warning(this, tr("No Pages"),
            tr("No pages to save. Scan something first."));
        return;
    }

    //Pick output filename
    QString filename = QFileDialog::getSaveFileName(
        this,
        tr("Save Document"),
        QString(),
        tr("PDF Files (*.pdf);;JPEG Files (*.jpg *.jpeg)")
    );
    if (filename.isEmpty())
        return;

    //Default extension
    QString suffix = QFileInfo(filename).suffix().trimmed().toLower();
    if (suffix.isEmpty())
    {
        //Default to PDF
        if (filename.endsWith(QLatin1Char('.')))
            filename.chop(1);

        filename += QStringLiteral(".pdf");
        suffix = QStringLiteral("pdf");
    }

    //Select exporter module
    DocumentExporter::ExportFormat format;
    if (suffix == QStringLiteral("pdf"))
        format = DocumentExporter::PDF;
    else if (suffix == QStringLiteral("jpg") || suffix == QStringLiteral("jpeg"))
        format = DocumentExporter::JPG;
    else
    {
        QMessageBox::warning(this, tr("Save"),
            tr("Unsupported file type: %1").arg(suffix));
        return;
    }
    if (!m_exporter)
    {
        QMessageBox::critical(this, tr("Save"), tr("Exporter not available."));
        return;
    }

    //Call exporter - multipage (if supported) or current page
    bool ok = false;
    if (format == DocumentExporter::PDF)
    {
        ok = m_exporter->exportDocument(*m_document, filename, format);
    }
    else
    {
        int idx = m_current_page_index;
        if (idx < 0 && m_document->pageCount() > 0)
            idx = 0;

        if (idx < 0 || idx >= m_document->pageCount())
        {
            QMessageBox::warning(this, tr("Save"), tr("No page selected."));
            return;
        }

        ok = m_exporter->exportSingleImage(m_document->page(idx), filename, format);
    }

    //Export failure dialog
    if (!ok)
    {
        const QString err = m_exporter->lastError();
        QMessageBox::critical(this, tr("Save Failed"), err.isEmpty() ? tr("Unknown error") : err);
        return;
    }

    //Export success dialog
    QMessageBox::information(this, tr("Save"), tr("Saved successfully."));
}

void
MainWindow::onQuitClicked()
{
    close();
}

void
MainWindow::onPageScanned(const QImage &image, int page_number, const qscan::ScanPageInfo &page_info)
{
    m_scan_session_has_received_page = true;

    const int target_index = m_scan_session_base_index + page_number;

    //Ensure the target index exists (ADF pages arrive during a single scan)
    while (m_document->pageCount() <= target_index)
    {
        ScannedPage placeholder;
        if (m_scan_source)
        {
            placeholder.setSourceName(m_scan_source->deviceName());
            placeholder.setSourceDescription(m_scan_source->deviceDescription());
        }
        if (m_scan_session_params_valid)
        {
            placeholder.setScanResolutionDpi(m_scan_session_params.resolution);
            placeholder.setScanColorMode(m_scan_session_params.color_mode);
            placeholder.setAutoPageSize(m_scan_session_params.auto_page_size);
            placeholder.setScanAreaMm(m_scan_session_params.scan_area);
            placeholder.setUsedAdf(m_scan_session_params.use_adf);
            placeholder.setUsedDuplex(m_scan_session_params.use_duplex);
        }
        m_document->addPage(placeholder);
    }

    //Warp control: Store original camera frame
    ScannedPage &page = m_document->page(target_index);
    const bool is_webcam = (page_info.backend_kind == QStringLiteral("Webcam"));
    if (is_webcam)
    {
        page.setOriginalImage(image);
        page.clearCameraDocument();
    }

    //Store image in page object
    page.setImage(image);
    page.setScanTime(QDateTime::currentDateTime());
    page.setAutoCropApplied(false);
    page.setCropRect(QRectF(0.0, 0.0, 1.0, 1.0));

    //Store metadata
    page.setBackendKind(page_info.backend_kind);
    page.setBackendDetails(page_info.backend_details);
    if (page_info.has_effective_resolution_dpi)
        page.setEffectiveResolutionDpi(page_info.effective_resolution_dpi);
    if (page_info.has_effective_color_mode)
        page.setEffectiveColorMode(page_info.effective_color_mode);
    if (m_scan_source)
    {
        page.setSourceName(m_scan_source->deviceName());
        page.setSourceDescription(m_scan_source->deviceDescription());

        applyReportedDocSize(page, page_info);
    }
    if (m_scan_session_params_valid)
    {
        page.setScanResolutionDpi(m_scan_session_params.resolution);
        page.setScanColorMode(m_scan_session_params.color_mode);
        page.setAutoPageSize(m_scan_session_params.auto_page_size);
        page.setScanAreaMm(m_scan_session_params.scan_area);
        page.setUsedAdf(m_scan_session_params.use_adf);
        page.setUsedDuplex(m_scan_session_params.use_duplex);
    }

    std::optional<QRectF> preferred_crop = std::nullopt;
    const QRectF unit(0.0, 0.0, 1.0, 1.0);
    if (m_last_preview_crop_rect_norm.isValid() && m_last_preview_crop_rect_norm != unit)
        preferred_crop = m_last_preview_crop_rect_norm;

    const bool autocrop_was_applied = applyAutoCrop(page, preferred_crop);
    page.setAutoCropApplied(autocrop_was_applied);

    //Thumbnails and selection state
    m_page_list->refresh();
    selectPage(target_index);

    //Preview uses full image plus crop overlay
    showPreviewWithCrop(page.currentImage(), cropOverlayRectForPage(page));

    //Show page list (2+ pages)
    if (m_document->pageCount() >= 2)
    {
        showPageList();
    }

    //Update size label: show configured area + reported doc size (if any) + received image pixels
    if (m_size_status_label)
    {
        QStringList parts;

        QString area = tr("N/A");
        if (m_scan_source && m_scan_source->capabilities().supports_scan_settings)
        {
            const ScanParameters params = m_control_panel ? m_control_panel->getScanParameters() : ScanParameters();
            if (params.auto_page_size)
            {
                area = tr("Auto");
            }
            else if (!params.scan_area.isEmpty())
            {
                const QString paper = documentSizePaperNameForMm(params.scan_area);
                area = paper.isEmpty() ? formatMmCompact(params.scan_area) : paper;
            }
        }
        parts << tr("Area: %1").arg(area);

        QString doc = tr("N/A");
        if (m_scan_source)
        {
            const ScanSource::ReportedDocumentSize rep = m_scan_source->reportedDocumentSize();
            if (rep.valid && !rep.mm_size.isEmpty())
            {
                if (!rep.paper_name.isEmpty())
                    doc = tr("%1 (reported) %2").arg(rep.paper_name, formatMmCompact(rep.mm_size));
                else
                    doc = tr("%1 (reported)").arg(formatMmCompact(rep.mm_size));
            }
        }
        parts << tr("Doc: %1").arg(doc);

        parts << tr("Img: %1").arg(formatPx(image.size()));
        m_size_status_label->setText(parts.join(tr(" · ")));
    }

    statusBar()->showMessage(tr("Page %1 scanned").arg(target_index + 1), 3000);
    updatePageStatusLabel();
}

void
MainWindow::onScanComplete()
{
    statusBar()->showMessage(tr("Scan complete"), 3000);

    m_scan_session_precreated_blank_index = -1;
    m_scan_session_has_received_page = false;
    m_scan_session_params_valid = false;

    if (m_act_cancel) m_act_cancel->setEnabled(false);
    if (m_act_scan) m_act_scan->setEnabled(true);
    setPreviewActionIdle();

    updateStatusBar();
}

void
MainWindow::onScanCanceled()
{
    statusBar()->showMessage(tr("Scan canceled"), 3000);

    if (m_scan_session_precreated_blank_index >= 0 && !m_scan_session_has_received_page)
        removePendingBlankPage(m_scan_session_precreated_blank_index);

    m_scan_session_precreated_blank_index = -1;
    m_scan_session_has_received_page = false;
    m_scan_session_params_valid = false;

    if (m_act_cancel) m_act_cancel->setEnabled(false);
    if (m_act_scan) m_act_scan->setEnabled(true);
    setPreviewActionIdle();

    updateStatusBar();
}

void
MainWindow::onScanError(const QString &error)
{
    QMessageBox::critical(this, tr("Scan Error"), error);
    statusBar()->showMessage(tr("Scan failed"), 3000);

    //This slot is also used for async preview failures (ScannerSource emits scanError on preview failure)
    if (m_scan_session_precreated_blank_index >= 0 && !m_scan_session_has_received_page)
        removePendingBlankPage(m_scan_session_precreated_blank_index);

    m_scan_session_precreated_blank_index = -1;
    m_scan_session_has_received_page = false;
    m_scan_session_params_valid = false;

    if (m_act_cancel) m_act_cancel->setEnabled(false);
    if (m_act_scan) m_act_scan->setEnabled(true);
    setPreviewActionIdle();

    updateStatusBar();
}

void
MainWindow::onScanStatusMessage(const QString &message)
{
    if (m_scan_source && m_scan_source->isScanning() && m_scanner_status_label)
    {
        m_scanner_status_label->setText(tr("\u231b %1").arg(message));
        return;
    }

    statusBar()->showMessage(message);
}

void
MainWindow::onProgressChanged(int percent)
{
    //Progress percentages are not possible
    Q_UNUSED(percent);
}

void
MainWindow::onPageSelected(int index)
{
    if (index >= 0 && index < m_document->pageCount())
    {
        ScannedPage &page = m_document->page(index);
        m_current_page_index = index;

        if (m_crop_mode == ScanControlPanel::CropAuto && page.isCameraInput() && !page.hasCameraDocument())
        {
            const bool ok = applyCameraAutoCrop(page);
            page.setAutoCropApplied(ok);
        }
        const QImage img = page.currentImage();
        if (img.isNull())
            m_preview->showPlaceholder();
        else
            showPreviewWithCrop(img, cropOverlayRectForPage(page));

        updatePageStatusLabel();
    }
}

void
MainWindow::onDeletePageRequested(int index)
{
    m_document->removePage(index);

    //Adjust current page index
    if (m_current_page_index == index)
        m_current_page_index = -1;
    else if (m_current_page_index > index)
        m_current_page_index--;

    //Hide page list if <=1 page
    if (m_document->pageCount() <= 1)
    {
        hidePageList();
    }

    //Clear preview when empty
    if (m_document->pageCount() == 0)
    {
        m_current_page_index = -1;
        m_preview->showPlaceholder();
    }
    else if (m_document->pageCount() == 1)
    {
        selectPage(0);
    }
    else
    {
        //Select a valid page after deletion
        int next = m_current_page_index;
        if (next < 0)
            next = qMin(index, m_document->pageCount() - 1);
        next = qBound(0, next, m_document->pageCount() - 1);
        selectPage(next);
    }

    updatePageStatusLabel();
}

void
MainWindow::onRotateLeftRequested()
{
    applyRotation(-90);
}

void
MainWindow::onRotateRightRequested()
{
    applyRotation(90);
}

void
MainWindow::onNextCropRequested()
{
    //Cycle auto-crop sensitivity levels and re-run detection
    if (!m_preview || !m_scan_crop_detector || m_crop_mode != ScanControlPanel::CropAuto)
        return;

    m_auto_crop_tuning_level = nextAutoCropTuningLevel();
    applyAutoCropTuningLevel(m_auto_crop_tuning_level);
    if (m_control_panel)
        m_control_panel->setAutoCropSensitivityLevel(m_auto_crop_tuning_level, 3);

    const bool have_page = m_document && m_page_list
        && m_current_page_index >= 0
        && m_current_page_index < m_document->pageCount();

    if (have_page)
    {
        ScannedPage &page = m_document->page(m_current_page_index);
        if (!page.isCameraInput())
        {
            std::optional<QRectF> preferred = std::nullopt;
            const QRectF unit(0.0, 0.0, 1.0, 1.0);
            if (page.cropRect().isValid() && page.cropRect() != unit)
                preferred = page.cropRect();

            const bool ok = applyAutoCrop(page, preferred);
            page.setAutoCropApplied(ok);
            showPreviewWithCrop(page.currentImage(), cropOverlayRectForPage(page));
            m_page_list->refresh();
        }
    }
    else if (!m_last_preview_image.isNull())
    {
        std::optional<QPointF> hint = std::nullopt;
        const QRectF unit(0.0, 0.0, 1.0, 1.0);
        if (m_last_preview_crop_rect_norm.isValid() && m_last_preview_crop_rect_norm != unit)
            hint = m_last_preview_crop_rect_norm.center();

        QRectF crop_norm = detectAutoCropRectNorm(m_last_preview_image, hint);
        if (crop_norm == unit && m_last_preview_crop_rect_norm.isValid() && m_last_preview_crop_rect_norm != unit)
            crop_norm = m_last_preview_crop_rect_norm;

        m_last_preview_crop_rect_norm = crop_norm;
        showPreviewWithCrop(m_last_preview_image, crop_norm);
    }

    statusBar()->showMessage(tr("Auto-crop sensitivity level %1").arg(m_auto_crop_tuning_level + 1), 2200);
}

void
MainWindow::onCropModeChanged(int mode)
{
    //Normalize crop mode from UI
    if (mode == (int)ScanControlPanel::CropAuto)
        m_crop_mode = ScanControlPanel::CropAuto;
    else if (mode == (int)ScanControlPanel::CropManual)
        m_crop_mode = ScanControlPanel::CropManual;
    else
        m_crop_mode = ScanControlPanel::CropOff;

    //Clear previous crop warning
    if (m_control_panel)
        m_control_panel->setAutoCropWarning(QString(), false);

    //Reset auto-crop sensitivity whenever crop mode changes
    m_auto_crop_tuning_level = 0;
    applyAutoCropTuningLevel(m_auto_crop_tuning_level);
    if (m_control_panel)
        m_control_panel->setAutoCropSensitivityLevel(m_auto_crop_tuning_level, 3);

    //Camera sources: Auto vs Off only
    if (m_scan_source && m_scan_source->capabilities().hasLivePreview() && m_crop_mode == ScanControlPanel::CropManual)
    {
        m_crop_mode = ScanControlPanel::CropOff;
        if (m_control_panel)
            m_control_panel->setCropMode(ScanControlPanel::CropOff);
        statusBar()->showMessage(tr("Manual crop not available for camera input"), 3000);
    }

    //Persist only the requested scanner preference: Auto vs Off
    if (m_scan_source && !m_scan_source->capabilities().hasLivePreview())
    {
        if (m_crop_mode == ScanControlPanel::CropAuto || m_crop_mode == ScanControlPanel::CropOff)
        {
            ProfileSettings *settings = ProfileSettings::useDefaultProfile();
            if (settings)
            {
                settings->setVariant("ui.crop_mode.scanner", (int)m_crop_mode);
                settings->save();
            }
        }
    }

    //Always reflect crop overlay state immediately
    //Even if no page is currently selected and we return early later
    if (m_preview)
    {
        const bool overlay_enabled = (m_crop_mode != ScanControlPanel::CropOff);
        m_preview->setCropOverlayEnabled(overlay_enabled);

        if (!overlay_enabled)
        {
            //Reset to full-frame in normalized coordinates to clear the overlay
            m_preview->setCropRectNormalized(QRectF(0.0, 0.0, 1.0, 1.0));
        }
    }

    //If no document page is selected, re-apply crop overlay to the last preview image
    //This keeps Off/Auto/Manual meaningful in preview-only workflows
    if (!m_last_preview_image.isNull())
    {
        const bool have_page = m_document && m_current_page_index >= 0 && m_current_page_index < m_document->pageCount();
        if (!have_page)
        {
            const QRectF unit(0.0, 0.0, 1.0, 1.0);

            if (m_crop_mode == ScanControlPanel::CropOff)
            {
                m_last_preview_crop_rect_norm = unit;
                showPreviewWithCrop(m_last_preview_image, unit);
                statusBar()->showMessage(tr("Crop disabled"), 2000);
                return;
            }

            if (m_crop_mode == ScanControlPanel::CropAuto)
            {
                if (m_scan_source && m_scan_source->capabilities().hasLivePreview())
                {
                    m_last_preview_crop_rect_norm = unit;
                    showPreviewWithCrop(m_last_preview_image, unit);
                    statusBar()->showMessage(tr("Auto-crop will apply after capture"), 2000);
                    return;
                }

                const QRectF crop_norm = detectAutoCropRectNorm(m_last_preview_image);
                m_last_preview_crop_rect_norm = crop_norm;
                showPreviewWithCrop(m_last_preview_image, crop_norm);
                if (crop_norm == unit && m_control_panel)
                    m_control_panel->setAutoCropWarning(tr("No border detected"), true);
                statusBar()->showMessage(tr("Auto-crop updated"), 2000);
                return;
            }

            const QRectF crop_norm = m_last_preview_crop_rect_norm.isValid() ? m_last_preview_crop_rect_norm : unit;
            showPreviewWithCrop(m_last_preview_image, crop_norm);
            statusBar()->showMessage(tr("Manual crop: drag on image to set crop"), 3000);
            return;
        }
    }

    if (!m_document || !m_preview || !m_page_list)
        return;

    if (m_current_page_index < 0 || m_current_page_index >= m_document->pageCount())
        return;

    //Load display image used for crop computation/overlay
    ScannedPage &page = m_document->page(m_current_page_index);
    const QImage display = page.currentImage();
    if (display.isNull())
        return;

    if (m_crop_mode == ScanControlPanel::CropOff)
    {
        //Crop off: reset to full image
        page.setCropRect(QRectF(0.0, 0.0, 1.0, 1.0));
        page.setAutoCropApplied(false);
        showPreviewWithCrop(display, cropOverlayRectForPage(page));
        m_page_list->refresh();
        statusBar()->showMessage(tr("Crop disabled"), 2000);
        return;
    }

    if (m_crop_mode == ScanControlPanel::CropAuto)
    {
        std::optional<QRectF> preferred = std::nullopt;
        const QRectF unit(0.0, 0.0, 1.0, 1.0);
        if (page.cropRect().isValid() && page.cropRect() != unit)
            preferred = page.cropRect();

        const bool ok = applyAutoCrop(page, preferred);
        page.setAutoCropApplied(ok);
        showPreviewWithCrop(page.currentImage(), cropOverlayRectForPage(page));
        m_page_list->refresh();
        statusBar()->showMessage(ok ? tr("Auto-crop applied") : tr("Auto-crop updated"), 2000);
        return;
    }

    //Manual mode: keep current crop rect
    showPreviewWithCrop(display, cropOverlayRectForPage(page));
    m_page_list->refresh();
    statusBar()->showMessage(tr("Manual crop"), 2000);
}

void
MainWindow::applyAutoCropTuningLevel(int level)
{
    if (!m_scan_crop_detector)
        return;

    ScanCropDetector::Config cfg = m_auto_crop_base_config;

    if (level == 1)
    {
        cfg.confident_threshold = qMax(6, cfg.confident_threshold - 2);
        cfg.min_content_pixels = qMax(2, cfg.min_content_pixels - 1);
        cfg.min_content_ratio = qMax(0.03, cfg.min_content_ratio * 0.8);
    }
    else if (level >= 2)
    {
        cfg.confident_threshold = qMax(4, cfg.confident_threshold - 4);
        cfg.min_content_pixels = qMax(2, cfg.min_content_pixels - 1);
        cfg.min_content_ratio = qMax(0.02, cfg.min_content_ratio * 0.6);
    }

    m_scan_crop_detector->setConfig(cfg);
}

int
MainWindow::nextAutoCropTuningLevel() const
{
    return (m_auto_crop_tuning_level + 1) % 3;
}

//==============================================================================
// Detect auto-crop rectangle with optional hint
//==============================================================================
QRectF
MainWindow::detectAutoCropRectNorm(const QImage &image, const std::optional<QPointF> &hint) const
{
    if (!m_scan_crop_detector)
        return QRectF(0.0, 0.0, 1.0, 1.0);

    if (image.isNull() || image.width() <= 0 || image.height() <= 0)
        return QRectF(0.0, 0.0, 1.0, 1.0);

    const ScanCropDetector::DetectionResult r = m_scan_crop_detector->detectBorders(image, hint);
    if (!r.confident)
        return QRectF(0.0, 0.0, 1.0, 1.0);

    return ScanCropDetector::toNormalized(r.best, image);
}

void
MainWindow::showPreviewWithCrop(const QImage &image, const QRectF &crop_rect_norm)
{
    //Validate widget and image
    if (!m_preview)
        return;

    if (image.isNull())
    {
        m_preview->showPlaceholder();
        return;
    }

    //Show image and apply overlay
    m_preview->showImage(image);

    const bool overlay_enabled = (m_crop_mode != ScanControlPanel::CropOff);

    //Enable crop overlay for manual edits
    m_preview->setCropOverlayEnabled(overlay_enabled);
    m_preview->setCropRectNormalized(overlay_enabled ? crop_rect_norm : QRectF(0.0, 0.0, 1.0, 1.0));
}

void
MainWindow::onPreviewHintPointClicked(const QPointF &normalized_pos)
{
    if (!m_scan_crop_detector || !m_preview)
        return;

    if (m_crop_mode != ScanControlPanel::CropAuto)
    {
        statusBar()->showMessage(tr("Hint is available in Auto crop mode"), 2500);
        return;
    }

    const QRectF unit(0.0, 0.0, 1.0, 1.0);
    const bool have_page = m_document
        && m_current_page_index >= 0
        && m_current_page_index < m_document->pageCount();

    QImage display;
    ScannedPage *page_ptr = 0;

    if (have_page)
    {
        page_ptr = &m_document->page(m_current_page_index);
        if (page_ptr->isCameraInput())
        {
            statusBar()->showMessage(tr("Hint not available for camera input"), 2500);
            return;
        }
        display = page_ptr->currentImage();
    }
    else
    {
        display = m_last_preview_image;
    }

    if (display.isNull())
    {
        statusBar()->showMessage(tr("No image available"), 2500);
        return;
    }

    const QRectF crop_norm = detectAutoCropRectNorm(display, normalized_pos);
    if (crop_norm == unit)
    {
        if (m_control_panel)
            m_control_panel->setAutoCropWarning(tr("No border detected"), true);
        statusBar()->showMessage(tr("Hinted auto-crop found no border"), 2500);
        return;
    }

    if (page_ptr)
    {
        page_ptr->setCropRect(crop_norm);
        page_ptr->setAutoCropApplied(true);
        showPreviewWithCrop(display, crop_norm);
        if (m_page_list)
            m_page_list->refresh();
    }
    else
    {
        m_last_preview_crop_rect_norm = crop_norm;
        showPreviewWithCrop(display, crop_norm);
    }

    if (m_control_panel)
        m_control_panel->setAutoCropWarning(QString(), false);

    statusBar()->showMessage(tr("Hinted auto-crop applied"), 2500);
}
