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
#include <QDir>
#include <QMessageBox>
#include <QFileInfo>
#include <QFont>
#include <QLabel>
#include <QStandardPaths>
#include <QSizePolicy>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QWidget>
#include <QTimer>
#include <QVector>
#include <QDebug>

#include "gui/mainwindow.hpp"
#include "core/profilesettings.hpp"
#include "scan/document_size.hpp"
#include "processing/page_renderer.hpp"

#if defined(QSCAN_ENABLE_MOBILE_SOURCE)
#include "gui/mobile_window_ui.hpp"
#include "scan/mobile_source.hpp"
#endif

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

static QString
defaultSavePath()
{
    QString dir;
    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    if (settings)
        dir = settings->variant("ui.last_save_dir").toString().trimmed();

    if (dir.isEmpty())
        dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();

    const QString base = QStringLiteral("scan_%1")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    return QDir(dir).filePath(base);
}

static QString
suffixFromNameFilter(const QString &filter)
{
    if (filter.contains(QStringLiteral("*.tif"), Qt::CaseInsensitive)
        || filter.contains(QStringLiteral("*.tiff"), Qt::CaseInsensitive))
        return QStringLiteral("tiff");
    if (filter.contains(QStringLiteral("*.png"), Qt::CaseInsensitive))
        return QStringLiteral("png");
    if (filter.contains(QStringLiteral("*.jpg"), Qt::CaseInsensitive)
        || filter.contains(QStringLiteral("*.jpeg"), Qt::CaseInsensitive))
        return QStringLiteral("jpg");
    if (filter.contains(QStringLiteral("*.pdf"), Qt::CaseInsensitive))
        return QStringLiteral("pdf");

    return QString();
}

static bool
formatFromSuffix(const QString &suffix, DocumentExporter::ExportFormat &format)
{
    if (suffix == QStringLiteral("pdf"))
    {
        format = DocumentExporter::PDF;
        return true;
    }

    if (suffix == QStringLiteral("png"))
    {
        format = DocumentExporter::PNG;
        return true;
    }

    if (suffix == QStringLiteral("tif") || suffix == QStringLiteral("tiff"))
    {
        format = DocumentExporter::TIFF;
        return true;
    }

    if (suffix == QStringLiteral("jpg") || suffix == QStringLiteral("jpeg"))
    {
        format = DocumentExporter::JPG;
        return true;
    }

    return false;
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
            m_session_widget(0),
            m_crop_mode(ScanControlPanel::CropOff),
            m_current_page_index(-1),
            m_auto_crop_tuning_level(0),
            m_auto_crop_analysis_timer(0),
            m_auto_crop_analysis_steps(),
            m_auto_crop_analysis_step_index(0),
            m_last_preview_crop_rect_norm(QRectF(0.0, 0.0, 1.0, 1.0)),
            m_preview_crop_pending_for_scan(false),
            m_scan_session_base_index(0),
            m_scan_session_precreated_blank_index(-1),
            m_scan_session_has_received_page(false),
            m_scan_session_params(),
            m_scan_session_params_valid(false),
            m_job_request_pending(false),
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
    m_auto_crop_analysis_timer = new QTimer(this);
    m_auto_crop_analysis_timer->setInterval(45);
    connect(m_auto_crop_analysis_timer, SIGNAL(timeout()), this, SLOT(onAutoCropAnalysisStep()));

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
            setJobRequestPending(false);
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
        connect(m_scan_source, SIGNAL(previewStateChanged(bool)),
                this, SLOT(onPreviewStateChanged(bool)));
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
    if (m_scan_source)
        m_control_panel->setSettingsDeviceName(m_scan_source->deviceName());
    connect(m_control_panel, SIGNAL(rotateLeftRequested()),
        this, SLOT(onRotateLeftRequested()));
    connect(m_control_panel, SIGNAL(rotateRightRequested()),
        this, SLOT(onRotateRightRequested()));
    connect(m_control_panel, SIGNAL(cropModeChanged(int)),
        this, SLOT(onCropModeChanged(int)));
    connect(m_control_panel, SIGNAL(nextCropRequested()),
        this, SLOT(onNextCropRequested()));
    connect(m_control_panel, SIGNAL(analyzeAutoCropRequested()),
        this, SLOT(onAutoCropAnalysisRequested()));
    connect(m_control_panel, SIGNAL(adfModeChanged(bool)),
        this, SLOT(onAdfModeChanged(bool)));
    connect(m_control_panel, SIGNAL(imageAdjustmentsChanged()),
        this, SLOT(onImageAdjustmentsChanged()));

#if defined(QSCAN_ENABLE_MOBILE_SOURCE)
    m_session_widget = MobileSessionWidget::create(m_scan_source, right_panel);
    if (m_session_widget)
    {
        right_layout->addWidget(m_session_widget, 0);
        connect(m_session_widget, &MobileSessionWidget::stateChanged, this, [this]()
        {
            updateStatusBar();
        });
    }
#endif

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
#if defined(QSCAN_ENABLE_MOBILE_SOURCE)
        else if (m_session_widget && !m_session_widget->statusText().trimmed().isEmpty())
            m_scanner_status_label->setText(m_session_widget->statusText());
#endif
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

    updateActionButtons();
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
    showPreviewWithCrop(pagePreviewDisplayImage(page), cropOverlayRectForPage(page));
    markPageModified(m_current_page_index);
}

void
MainWindow::setPreviewActionIdle()
{
    if (!m_act_preview)
        return;

    m_act_preview->setChecked(false);
    m_act_preview->setText(tr("&Preview"));
    updateActionButtons();
}

void
MainWindow::setPreviewActionStreaming()
{
    if (!m_act_preview)
        return;

    m_act_preview->setChecked(true);
    m_act_preview->setText(tr("Stop &Preview"));
    updateActionButtons();
}

void
MainWindow::setPreviewActionPending()
{
    if (!m_act_preview)
        return;

    //Pending single-frame preview request
    //Scanner preview is not a toggleable stream
    m_act_preview->setChecked(true);
    m_act_preview->setText(tr("&Preview"));
    updateActionButtons();
}

void
MainWindow::updateActionButtons()
{
    const bool scanning = m_scan_source && m_scan_source->isScanning();
    const bool preview_active = m_scan_source && m_scan_source->isPreviewActive();
    const bool live_preview_source = m_scan_source && m_scan_source->capabilities().hasLivePreview();
    const bool buttons_locked = m_job_request_pending || scanning;
    const bool adf_selected = m_control_panel && m_control_panel->getScanParameters().use_adf;

    //Allow scan while live-stream preview is active so Scan can pull a still capture
    const bool scan_blocked_by_preview = preview_active && !live_preview_source;
    bool mobile_blocked = false;

#if defined(QSCAN_ENABLE_MOBILE_SOURCE)
    mobile_blocked = m_session_widget && !m_session_widget->readyToScan();
#endif

    if (m_act_scan)
        m_act_scan->setEnabled(!buttons_locked && !scan_blocked_by_preview && !mobile_blocked);

    if (m_act_preview)
        m_act_preview->setEnabled(!buttons_locked && !adf_selected && !mobile_blocked);
}

void
MainWindow::setJobRequestPending(bool pending)
{
    m_job_request_pending = pending;
    updateActionButtons();
}

void
MainWindow::markPageModified(int index)
{
    if (m_document)
        m_document->markPageModified(index);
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

    if (checked && m_control_panel && m_control_panel->getScanParameters().use_adf)
    {
        setPreviewActionIdle();
        statusBar()->showMessage(tr("Preview is not available while ADF is enabled"), 3000);
        return;
    }

    setJobRequestPending(true);

    //Stop live preview
    if (!checked)
    {
        m_scan_source->stopPreview();
        setJobRequestPending(false);
        setPreviewActionIdle();
        return;
    }

    //Start preview
    const bool ok = m_scan_source->startPreview();
    if (!ok)
    {
        setJobRequestPending(false);
        setPreviewActionIdle();
        statusBar()->showMessage(tr("Preview failed to start"), 3000);
        return;
    }

    setJobRequestPending(false);

    //Update action state
    if (m_scan_source->capabilities().hasLivePreview() && m_scan_source->isPreviewActive())
        setPreviewActionStreaming();
    else
        setPreviewActionPending();
}

void
MainWindow::onPreviewStateChanged(bool active)
{
    if (active)
        setPreviewActionStreaming();
    else
        setPreviewActionIdle();
}

void
MainWindow::onAdfModeChanged(bool enabled)
{
    if (enabled && m_scan_source && m_scan_source->isPreviewActive())
    {
        m_scan_source->stopPreview();
        setPreviewActionIdle();
    }

    updateStatusBar();
}

void
MainWindow::onImageAdjustmentsChanged()
{
    if (!m_preview || m_current_page_index >= 0)
        return;

    if (m_last_preview_image.isNull())
        return;

    const QRectF unit(0.0, 0.0, 1.0, 1.0);
    const QRectF crop_norm = m_last_preview_crop_rect_norm.isValid() ? m_last_preview_crop_rect_norm : unit;
    showPreviewWithCrop(livePreviewDisplayImage(m_last_preview_image), crop_norm);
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
    m_preview_crop_pending_for_scan = true;
    showPreviewWithCrop(livePreviewDisplayImage(image), crop_norm);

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
        page.setCropMode(ScannedPage::CropManual);
        page.setAutoCropApplied(false);
        markPageModified(m_current_page_index);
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
MainWindow::applyAutoCrop(ScannedPage &page,
                          const std::optional<QRectF> &preferred_crop_norm)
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
    //Preferred crop may be locked directly, otherwise it acts as hint/fallback
    const QImage display = page.currentImage();
    std::optional<QPointF> hint = std::nullopt;
    const QRectF unit(0.0, 0.0, 1.0, 1.0);
    QRectF preferred = unit;
    const bool lock_preferred_crop = page.lockPendingCrop();

    if (preferred_crop_norm.has_value())
    {
        preferred = preferred_crop_norm.value().intersected(unit);
        if (preferred.isValid() && preferred != unit)
            hint = preferred.center();
    }
    else if (page.hasPendingCrop())
    {
        preferred = page.pendingCrop().intersected(unit);
        if (preferred.isValid() && preferred != unit)
            hint = preferred.center();
    }

    qInfo().noquote()
        << QStringLiteral("[AutoCrop] mode=auto backend=%1 image=%2x%3 hasPreferredArg=%4 hasPending=%5 lockPending=%6 hint=%7")
            .arg(page.backendKind())
            .arg(display.width())
            .arg(display.height())
            .arg(preferred_crop_norm.has_value() ? QStringLiteral("yes") : QStringLiteral("no"))
            .arg(page.hasPendingCrop() ? QStringLiteral("yes") : QStringLiteral("no"))
            .arg(lock_preferred_crop ? QStringLiteral("yes") : QStringLiteral("no"))
            .arg(hint.has_value()
                ? QStringLiteral("(%1,%2)").arg(hint->x(), 0, 'f', 3).arg(hint->y(), 0, 'f', 3)
                : QStringLiteral("none"));

    //Wenn der Nutzer zuerst Preview macht, erwartet er denselben Ausschnitt auch fuer den Scan
    //Darum wird die bereits verifizierte Preview-Erkennung hier unveraendert uebernommen
    if (lock_preferred_crop && preferred.isValid() && preferred != unit)
    {
        //Debug-only: still run detection once to compare scan-time result vs locked preview crop
        const QRectF shadow_detected = detectAutoCropRectNorm(display, hint);
        qInfo().noquote()
            << QStringLiteral("[AutoCrop] lock path shadow detector rect=(%1,%2,%3,%4) (ignored, preview crop kept)")
                .arg(shadow_detected.x(), 0, 'f', 4)
                .arg(shadow_detected.y(), 0, 'f', 4)
                .arg(shadow_detected.width(), 0, 'f', 4)
                .arg(shadow_detected.height(), 0, 'f', 4);

        qInfo().noquote()
            << QStringLiteral("[AutoCrop] using locked pending crop rect=(%1,%2,%3,%4)")
                .arg(preferred.x(), 0, 'f', 4)
                .arg(preferred.y(), 0, 'f', 4)
                .arg(preferred.width(), 0, 'f', 4)
                .arg(preferred.height(), 0, 'f', 4);

        page.setCropRect(preferred);
        page.setCropMode(ScannedPage::CropAuto);
        page.clearPendingCrop();

        if (m_control_panel)
            m_control_panel->setAutoCropWarning(QString(), false);

        statusBar()->showMessage(tr("Auto-crop: using preview crop"), 2500);
        return true;
    }

    const QRectF crop_norm = detectAutoCropRectNorm(display, hint);
    qInfo().noquote()
        << QStringLiteral("[AutoCrop] detector returned rect=(%1,%2,%3,%4)")
            .arg(crop_norm.x(), 0, 'f', 4)
            .arg(crop_norm.y(), 0, 'f', 4)
            .arg(crop_norm.width(), 0, 'f', 4)
            .arg(crop_norm.height(), 0, 'f', 4);

    if (crop_norm != QRectF(0.0, 0.0, 1.0, 1.0))
    {
        page.setCropRect(crop_norm);
        page.setCropMode(ScannedPage::CropAuto);
        page.clearPendingCrop();

        if (m_control_panel)
            m_control_panel->setAutoCropWarning(QString(), false);

        return true;
    }

    //Fallback: keep the known-good preferred crop instead of dropping to full image
    if (preferred.isValid() && preferred != unit)
    {
        page.setCropRect(preferred);
        page.setCropMode(ScannedPage::CropAuto);
        page.clearPendingCrop();

        if (m_control_panel)
            m_control_panel->setAutoCropWarning(QString(), false);

        statusBar()->showMessage(tr("Auto-crop: using previous crop"), 2500);
        return true;
    }

    if (m_control_panel)
        m_control_panel->setAutoCropWarning(tr("No border detected"), true);

    page.clearPendingCrop();

    static const int auto_crop_no_border_message_ms = 3500;
    statusBar()->showMessage(tr("Auto-crop: no border detected"), auto_crop_no_border_message_ms);
    return false;
}

QRectF
MainWindow::cropOverlayRectForPage(const ScannedPage &page) const
{
    const QRectF unit(0.0, 0.0, 1.0, 1.0);

    if (page.cropMode() == ScannedPage::CropOff)
        return unit;

    if (page.isCameraInput())
    {
        if (page.cropMode() == ScannedPage::CropAuto && page.autoCropApplied() && page.hasCameraDocument())
            return PageRenderer::suggestedCropRectNorm(page);
        return unit;
    }

    return page.cropRect().isValid() ? page.cropRect() : unit;
}

void
MainWindow::commitVisibleCrop()
{
    //Commit visible scanner crop
    if (!m_preview || !m_document)
        return;

    if (m_current_page_index < 0 || m_current_page_index >= m_document->pageCount())
        return;

    ScannedPage &page = m_document->page(m_current_page_index);

    //Keep camera crop flow separate
    if (page.isCameraInput())
        return;

    const QRectF unit(0.0, 0.0, 1.0, 1.0);
    QRectF crop = m_preview->cropRectNormalized();
    if (!crop.isValid() || crop.isNull())
        crop = unit;
    else
        crop = crop.intersected(unit);

    if (!crop.isValid() || crop.isNull())
        crop = unit;

    if (page.cropMode() == ScannedPage::CropOff)
    {
        page.setCropRect(unit);
        page.setAutoCropApplied(false);
        return;
    }

    if (page.cropMode() == ScannedPage::CropAuto)
    {
        if (!page.cropRect().isValid() || page.cropRect().isNull())
            page.setCropRect(crop);
        return;
    }

    page.setCropRect(crop);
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
        placeholder.setScanBrightness(params.brightness);
        placeholder.setScanContrast(params.contrast);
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

    //Cleared again by scanStarted or scanError, so the buttons stay locked
    //while the request is on the wire
    setJobRequestPending(true);
    const bool scan_started = m_scan_source->startScan(params);
    if (!scan_started)
    {
        setJobRequestPending(false);
        if (m_scanner_status_label)
            m_scanner_status_label->setText(tr("Ready"));

        if (m_scan_session_precreated_blank_index >= 0 && !m_scan_session_has_received_page)
            removePendingBlankPage(m_scan_session_precreated_blank_index);

        m_scan_session_precreated_blank_index = -1;
        m_scan_session_has_received_page = false;
        m_scan_session_params_valid = false;

        if (m_act_cancel) m_act_cancel->setEnabled(false);
        setPreviewActionIdle();

        statusBar()->showMessage(tr("Scan failed to start"), 3000);
        updateStatusBar();
        return;
    }
}

void
MainWindow::onSaveClicked()
{
    //Validate document state
    if (m_document->pageCount() == 0)
    {
        QMessageBox::warning(this, tr("No Pages"),
            tr("No pages to save. Scan something first."));
        return;
    }

    //Commit visible crop before export
    commitVisibleCrop();

    const QString pdf_filter = tr("PDF Document (*.pdf)");
    const QString tiff_filter = tr("TIFF Document (*.tif *.tiff)");
    const QString png_filter = tr("PNG Image (*.png)");
    const QString jpeg_filter = tr("JPEG Image (*.jpg *.jpeg)");

    QFileDialog dialog(this, tr("Save Document"), defaultSavePath());
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setNameFilters(QStringList() << pdf_filter << tiff_filter << png_filter << jpeg_filter);
    dialog.selectNameFilter(pdf_filter);

    if (dialog.exec() != QDialog::Accepted)
        return;

    QString filename = dialog.selectedFiles().value(0);
    if (filename.isEmpty())
        return;

    QFileInfo selected_info(filename);
    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    if (settings)
    {
        settings->setVariant("ui.last_save_dir", selected_info.absolutePath());
        settings->save();
    }

    //Resolve extension from typed suffix or selected file type
    QString suffix = QFileInfo(filename).suffix().trimmed().toLower();
    if (suffix.isEmpty())
    {
        suffix = suffixFromNameFilter(dialog.selectedNameFilter());
        if (suffix.isEmpty())
            suffix = QStringLiteral("pdf");

        if (filename.endsWith(QLatin1Char('.')))
            filename.chop(1);

        filename += QStringLiteral(".") + suffix;
    }

    //Select exporter module
    DocumentExporter::ExportFormat format;
    if (!formatFromSuffix(suffix, format))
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
    if (format == DocumentExporter::PDF || format == DocumentExporter::TIFF)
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
            placeholder.setScanBrightness(m_scan_session_params.brightness);
            placeholder.setScanContrast(m_scan_session_params.contrast);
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
    page.setCropMode((m_crop_mode == ScanControlPanel::CropAuto)
        ? ScannedPage::CropAuto
        : (m_crop_mode == ScanControlPanel::CropManual)
            ? ScannedPage::CropManual
            : ScannedPage::CropOff);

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
        page.setScanBrightness(m_scan_session_params.brightness);
        page.setScanContrast(m_scan_session_params.contrast);
        page.setAutoPageSize(m_scan_session_params.auto_page_size);
        page.setScanAreaMm(m_scan_session_params.scan_area);
        page.setUsedAdf(m_scan_session_params.use_adf);
        page.setUsedDuplex(m_scan_session_params.use_duplex);
    }

    const QRectF unit(0.0, 0.0, 1.0, 1.0);
    if (m_preview_crop_pending_for_scan && m_last_preview_crop_rect_norm.isValid() && m_last_preview_crop_rect_norm != unit)
    {
        page.setPendingCrop(m_last_preview_crop_rect_norm, true);
        qInfo().noquote()
            << QStringLiteral("[AutoCrop] queued preview crop for scanned page index=%1 rect=(%2,%3,%4,%5)")
                .arg(target_index)
                .arg(m_last_preview_crop_rect_norm.x(), 0, 'f', 4)
                .arg(m_last_preview_crop_rect_norm.y(), 0, 'f', 4)
                .arg(m_last_preview_crop_rect_norm.width(), 0, 'f', 4)
                .arg(m_last_preview_crop_rect_norm.height(), 0, 'f', 4);
    }
    else
    {
        qInfo().noquote()
            << QStringLiteral("[AutoCrop] no queued preview crop for scanned page index=%1")
                .arg(target_index);
    }

    const bool autocrop_was_applied = applyAutoCrop(page);
    page.setAutoCropApplied(autocrop_was_applied);
    m_preview_crop_pending_for_scan = false;

    //Thumbnails and selection state
    markPageModified(target_index);
    selectPage(target_index);

    //Preview uses full image plus crop overlay
    showPreviewWithCrop(pagePreviewDisplayImage(page), cropOverlayRectForPage(page));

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

        if (page.hasReportedDocumentSize())
        {
            QString doc;
            if (!page.reportedPaperName().isEmpty())
                doc = tr("%1 (reported) %2").arg(page.reportedPaperName(), formatMmCompact(page.reportedDocumentSizeMm()));
            else
                doc = tr("%1 (reported)").arg(formatMmCompact(page.reportedDocumentSizeMm()));

            parts << tr("Doc: %1").arg(doc);
        }

        parts << tr("Img: %1").arg(formatPx(image.size()));
        m_size_status_label->setText(parts.join(tr(" · ")));
    }

    statusBar()->showMessage(tr("Page %1 scanned").arg(target_index + 1), 3000);
    updatePageStatusLabel();
}

void
MainWindow::onScanComplete()
{
    if (!m_scan_session_has_received_page)
    {
        //ADF empty or no document on flatbed — no pages were delivered
        statusBar()->showMessage(tr("No pages scanned (document feeder empty?)"), 5000);

        if (m_scan_session_precreated_blank_index >= 0)
            removePendingBlankPage(m_scan_session_precreated_blank_index);
    }
    else
    {
        statusBar()->showMessage(tr("Scan complete"), 3000);
    }

    m_scan_session_precreated_blank_index = -1;
    m_scan_session_has_received_page = false;
    m_scan_session_params_valid = false;

    if (m_act_cancel) m_act_cancel->setEnabled(false);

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

    updateStatusBar();
}

void
MainWindow::onScanError(const QString &error)
{
#if defined(QSCAN_ENABLE_MOBILE_SOURCE)
    if (!qobject_cast<MobileSource *>(m_scan_source))
#endif
    QMessageBox::critical(this, tr("Scan Error"), error);
    statusBar()->showMessage(tr("Scan failed"), 3000);

    //This slot is also used for async preview failures (ScannerSource emits scanError on preview failure)
    if (m_scan_session_precreated_blank_index >= 0 && !m_scan_session_has_received_page)
        removePendingBlankPage(m_scan_session_precreated_blank_index);

    m_scan_session_precreated_blank_index = -1;
    m_scan_session_has_received_page = false;
    m_scan_session_params_valid = false;
    setJobRequestPending(false);

    if (m_act_cancel) m_act_cancel->setEnabled(false);
    if (!m_scan_source || !m_scan_source->isPreviewActive())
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
        //Persist the currently visible crop before switching to another page
        if (m_document && m_current_page_index >= 0 && m_current_page_index < m_document->pageCount()
            && m_current_page_index != index)
        {
            commitVisibleCrop();
            if (m_page_list)
                m_page_list->refresh();
        }

        ScannedPage &page = m_document->page(index);
        m_current_page_index = index;
        m_crop_mode = (page.cropMode() == ScannedPage::CropAuto)
            ? ScanControlPanel::CropAuto
            : (page.cropMode() == ScannedPage::CropManual)
                ? ScanControlPanel::CropManual
                : ScanControlPanel::CropOff;

        if (m_control_panel)
            m_control_panel->setCropMode(m_crop_mode);

        if (m_crop_mode == ScanControlPanel::CropAuto && page.isCameraInput() && !page.hasCameraDocument())
        {
            const bool ok = applyCameraAutoCrop(page);
            page.setAutoCropApplied(ok);
            markPageModified(index);
        }
        const QImage img = pagePreviewDisplayImage(page);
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
    if (!m_document)
        return;

    if (index < 0 || index >= m_document->pageCount())
        return;

    //Persist the current page crop before indices shift
    if (m_current_page_index >= 0 && m_current_page_index < m_document->pageCount())
        commitVisibleCrop();

    m_document->removePage(index);
    if (m_page_list)
        m_page_list->refresh();

    //Adjust current page index
    if (m_current_page_index == index)
        m_current_page_index = -1;
    else if (m_current_page_index > index)
        --m_current_page_index;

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
            showPreviewWithCrop(pagePreviewDisplayImage(page), cropOverlayRectForPage(page));
            markPageModified(m_current_page_index);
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
        showPreviewWithCrop(livePreviewDisplayImage(m_last_preview_image), crop_norm);
    }

    statusBar()->showMessage(tr("Auto-crop sensitivity level %1").arg(m_auto_crop_tuning_level + 1), 2200);
}

void
MainWindow::onAutoCropAnalysisRequested()
{
    if (!m_scan_crop_detector || !m_preview || m_crop_mode != ScanControlPanel::CropAuto)
        return;

    const QRectF unit(0.0, 0.0, 1.0, 1.0);
    const bool have_page = m_document
        && m_current_page_index >= 0
        && m_current_page_index < m_document->pageCount();

    QImage display;
    QRectF preferred_crop = unit;

    if (have_page)
    {
        const ScannedPage &page = m_document->page(m_current_page_index);
        if (page.isCameraInput())
        {
            statusBar()->showMessage(tr("Auto-crop analysis not available for camera input"), 2500);
            return;
        }

        display = page.currentImage();
        if (page.cropRect().isValid() && page.cropRect() != unit)
            preferred_crop = page.cropRect();
    }
    else
    {
        display = m_last_preview_image;
        if (m_last_preview_crop_rect_norm.isValid() && m_last_preview_crop_rect_norm != unit)
            preferred_crop = m_last_preview_crop_rect_norm;
    }

    if (display.isNull())
    {
        statusBar()->showMessage(tr("No image available for auto-crop analysis"), 2500);
        return;
    }

    std::optional<QPointF> hint = std::nullopt;
    if (preferred_crop.isValid() && preferred_crop != unit)
        hint = preferred_crop.center();

    const ScanCropDetector::DetectionResult summary = detectAutoCropResult(display, hint);
    int analysis_delta = summary.best_delta;
    if (analysis_delta <= 0)
        analysis_delta = m_scan_crop_detector->config().confident_threshold;

    QVector<ScanCropDetector::DetectOptions::PresentationStep> steps;
    const ScanCropDetector::DetectionResult analysis = detectAutoCropResult(display, hint, &steps, analysis_delta);
    const QRectF crop_norm = normalizedCropFromResult(analysis, display);

    if (have_page)
    {
        ScannedPage &page = m_document->page(m_current_page_index);
        if (crop_norm != unit)
        {
            page.setCropRect(crop_norm);
            page.setAutoCropApplied(true);
            markPageModified(m_current_page_index);
        }
        showPreviewWithCrop(pagePreviewDisplayImage(page), crop_norm != unit ? crop_norm : cropOverlayRectForPage(page));
    }
    else
    {
        if (crop_norm != unit)
            m_last_preview_crop_rect_norm = crop_norm;
        showPreviewWithCrop(livePreviewDisplayImage(display), crop_norm != unit ? crop_norm : m_last_preview_crop_rect_norm);
    }

    startAutoCropAnalysisPlayback(steps);
    statusBar()->showMessage(tr("Auto-crop analysis at threshold %1").arg(analysis_delta), 2500);
}

void
MainWindow::startAutoCropAnalysisPlayback(const QVector<ScanCropDetector::DetectOptions::PresentationStep> &steps)
{
    stopAutoCropAnalysisPlayback();

    const int max_steps = 90;
    const int accepted_hold_frames = 2;
    QVector<ScanCropDetector::DetectOptions::PresentationStep> filtered_steps;
    if (steps.size() > max_steps)
    {
        const int stride = qMax(1, steps.size() / max_steps);
        for (int i = 0; i < steps.size(); ++i)
        {
            if ((i % stride) == 0 || steps[i].stopped)
                filtered_steps.push_back(steps[i]);
        }
    }
    else
    {
        filtered_steps = steps;
    }

    m_auto_crop_analysis_steps.reserve(filtered_steps.size() * accepted_hold_frames);
    for (const auto &step : filtered_steps)
    {
        m_auto_crop_analysis_steps.push_back(step);
        if (step.stopped)
        {
            for (int i = 1; i < accepted_hold_frames; ++i)
                m_auto_crop_analysis_steps.push_back(step);
        }
    }

    if (m_auto_crop_analysis_timer)
    {
        const int target_total_ms = 2600;
        const int frame_count = qMax(1, m_auto_crop_analysis_steps.size());
        const int interval_ms = qBound(28, target_total_ms / frame_count, 70);
        m_auto_crop_analysis_timer->setInterval(interval_ms);
    }

    m_auto_crop_analysis_step_index = 0;
    if (m_auto_crop_analysis_timer && !m_auto_crop_analysis_steps.isEmpty())
        m_auto_crop_analysis_timer->start();
}

void
MainWindow::stopAutoCropAnalysisPlayback()
{
    if (m_auto_crop_analysis_timer)
        m_auto_crop_analysis_timer->stop();

    m_auto_crop_analysis_steps.clear();
    m_auto_crop_analysis_step_index = 0;

    if (m_preview)
        m_preview->clearAnalysisBand();
}

void
MainWindow::onAutoCropAnalysisStep()
{
    if (!m_preview || m_auto_crop_analysis_step_index >= m_auto_crop_analysis_steps.size())
    {
        if (m_preview)
            m_preview->clearAnalysisBand();
        if (m_auto_crop_analysis_timer)
            m_auto_crop_analysis_timer->stop();
        m_auto_crop_analysis_steps.clear();
        m_auto_crop_analysis_step_index = 0;
        stopAutoCropAnalysisPlayback();
        return;
    }

    const ScanCropDetector::DetectOptions::PresentationStep step = m_auto_crop_analysis_steps[m_auto_crop_analysis_step_index++];
    const bool have_page = m_document
        && m_current_page_index >= 0
        && m_current_page_index < m_document->pageCount();
    const QImage display = have_page ? m_document->page(m_current_page_index).currentImage() : m_last_preview_image;
    if (display.isNull() || display.width() <= 0 || display.height() <= 0)
    {
        stopAutoCropAnalysisPlayback();
        return;
    }

    QRectF band_norm;
    band_norm.setX((qreal)step.band_rect.x() / (qreal)display.width());
    band_norm.setY((qreal)step.band_rect.y() / (qreal)display.height());
    band_norm.setWidth((qreal)step.band_rect.width() / (qreal)display.width());
    band_norm.setHeight((qreal)step.band_rect.height() / (qreal)display.height());
    band_norm = band_norm.intersected(QRectF(0.0, 0.0, 1.0, 1.0));

    m_preview->setAnalysisBandNormalized(band_norm,
        step.stopped ? ScanPreviewWidget::AnalysisBandAccepted : ScanPreviewWidget::AnalysisBandScanning);

    if (step.stopped)
    {
        statusBar()->showMessage(
            tr("Auto-crop accepted this scan band: %1 of %2 sample points active")
                .arg(step.detected_points)
                .arg(step.sampled_points),
            1200);
    }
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
                showPreviewWithCrop(livePreviewDisplayImage(m_last_preview_image), unit);
                statusBar()->showMessage(tr("Crop disabled"), 2000);
                return;
            }

            if (m_crop_mode == ScanControlPanel::CropAuto)
            {
                if (m_scan_source && m_scan_source->capabilities().hasLivePreview())
                {
                    m_last_preview_crop_rect_norm = unit;
                    showPreviewWithCrop(livePreviewDisplayImage(m_last_preview_image), unit);
                    statusBar()->showMessage(tr("Auto-crop will apply after capture"), 2000);
                    return;
                }

                const QRectF crop_norm = detectAutoCropRectNorm(m_last_preview_image);
                m_last_preview_crop_rect_norm = crop_norm;
                showPreviewWithCrop(livePreviewDisplayImage(m_last_preview_image), crop_norm);
                if (crop_norm == unit && m_control_panel)
                    m_control_panel->setAutoCropWarning(tr("No border detected"), true);
                statusBar()->showMessage(tr("Auto-crop updated"), 2000);
                return;
            }

            const QRectF crop_norm = m_last_preview_crop_rect_norm.isValid() ? m_last_preview_crop_rect_norm : unit;
            showPreviewWithCrop(livePreviewDisplayImage(m_last_preview_image), crop_norm);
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
        page.setCropMode(ScannedPage::CropOff);
        page.setAutoCropApplied(false);
        showPreviewWithCrop(pagePreviewDisplayImage(page), cropOverlayRectForPage(page));
        markPageModified(m_current_page_index);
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
        page.setCropMode(ScannedPage::CropAuto);
        page.setAutoCropApplied(ok);
        showPreviewWithCrop(pagePreviewDisplayImage(page), cropOverlayRectForPage(page));
        markPageModified(m_current_page_index);
        statusBar()->showMessage(ok ? tr("Auto-crop applied") : tr("Auto-crop updated"), 2000);
        return;
    }

    //Manual mode: keep current crop rect
    page.setCropMode(ScannedPage::CropManual);
    showPreviewWithCrop(pagePreviewDisplayImage(page), cropOverlayRectForPage(page));
    markPageModified(m_current_page_index);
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

    const ScanCropDetector::DetectionResult r = detectAutoCropResult(image, hint);
    bool used_low_confidence = false;
    qInfo().noquote()
        << QStringLiteral("[AutoCrop] detectBorders status=%1 confident=%2 bestDelta=%3 best=(%4,%5,%6,%7) hint=%8")
            .arg((int)r.status)
            .arg(r.confident ? QStringLiteral("yes") : QStringLiteral("no"))
            .arg(r.best_delta)
            .arg(r.best.x())
            .arg(r.best.y())
            .arg(r.best.width())
            .arg(r.best.height())
            .arg(hint.has_value()
                ? QStringLiteral("(%1,%2)").arg(hint->x(), 0, 'f', 3).arg(hint->y(), 0, 'f', 3)
                : QStringLiteral("none"));

    const QRectF crop = normalizedCropFromResult(r, image, &used_low_confidence);
    if (used_low_confidence)
    {
        qInfo().noquote()
            << QStringLiteral("[AutoCrop] using low-confidence candidate at sensitivity level %1")
                .arg(m_auto_crop_tuning_level + 1);
    }

    return crop;
}

ScanCropDetector::DetectionResult
MainWindow::detectAutoCropResult(const QImage &image,
                                 const std::optional<QPointF> &hint,
                                 QVector<ScanCropDetector::DetectOptions::PresentationStep> *presentation_steps,
                                 int forced_delta) const
{
    ScanCropDetector::DetectOptions options;
    options.hint = hint;

    if (forced_delta > 0)
    {
        ScanCropDetector::Config cfg = m_scan_crop_detector->config();
        cfg.delta_levels = {forced_delta};
        cfg.confident_threshold = forced_delta;
        options.config_override = cfg;
    }

    if (presentation_steps)
    {
        presentation_steps->clear();
        options.presentation_callback = [presentation_steps](const ScanCropDetector::DetectOptions::PresentationStep &step)
        {
            presentation_steps->push_back(step);
        };
    }

    return m_scan_crop_detector->detect(image, options);
}

QRectF
MainWindow::normalizedCropFromResult(const ScanCropDetector::DetectionResult &result,
                                     const QImage &image,
                                     bool *used_low_confidence) const
{
    const QRectF unit(0.0, 0.0, 1.0, 1.0);
    if (used_low_confidence)
        *used_low_confidence = false;

    if (result.status != ScanCropDetector::DetectionStatus::CandidateDetected)
        return unit;

    if (result.confident)
        return ScanCropDetector::toNormalized(result.best, image);

    if (m_auto_crop_tuning_level >= 1)
    {
        if (used_low_confidence)
            *used_low_confidence = true;
        return ScanCropDetector::toNormalized(result.best, image);
    }

    return unit;
}

void
MainWindow::showPreviewWithCrop(const QImage &image, const QRectF &crop_rect_norm)
{
    //Validate widget and image
    if (!m_preview)
        return;

    if (m_auto_crop_analysis_timer && m_auto_crop_analysis_timer->isActive())
        stopAutoCropAnalysisPlayback();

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

    if (!m_auto_crop_analysis_timer || !m_auto_crop_analysis_timer->isActive())
        m_preview->clearAnalysisBand();
}

QImage
MainWindow::pagePreviewDisplayImage(const ScannedPage &page) const
{
    return page.previewImage();
}

QImage
MainWindow::livePreviewDisplayImage(const QImage &image) const
{
    if (image.isNull() || !m_control_panel)
        return image;

    return PageRenderer::applyImageAdjustments(
        image,
        m_control_panel->brightnessAdjustment(),
        m_control_panel->contrastAdjustment());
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
        showPreviewWithCrop(pagePreviewDisplayImage(*page_ptr), crop_norm);
        markPageModified(m_current_page_index);
    }
    else
    {
        m_last_preview_crop_rect_norm = crop_norm;
        showPreviewWithCrop(livePreviewDisplayImage(display), crop_norm);
    }

    if (m_control_panel)
        m_control_panel->setAutoCropWarning(QString(), false);

    statusBar()->showMessage(tr("Hinted auto-crop applied"), 2500);
}
