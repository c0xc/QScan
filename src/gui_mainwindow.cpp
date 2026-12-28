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

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QKeyEvent>
#include <QFileDialog>
#include <QIcon>
#include <QDir>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QFileInfo>
#include <QLabel>
#include <QAbstractSpinBox>
#include <QPushButton>
#include <QStyle>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTextEdit>
#include <QSizePolicy>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>
#include <QTimer>
#include <QVector>
#include <QStringList>
#include <QDebug>

#include <algorithm>
#include <functional>

#include "gui/mainwindow.hpp"
#include "core/buildinfo.hpp"
#include "core/profilesettings.hpp"
#include "document/pdf_importer.hpp"
#include "gui/imageviewwidget.hpp"
#include "gui/settingswindow.hpp"
#include "processing/page_renderer.hpp"

#if defined(QSCAN_ENABLE_MOBILE_SOURCE)
#include "gui/mobile_window_ui.hpp"
#include "scan/mobile_source.hpp"
#endif

namespace
{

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
                        m_scan_crop_detector(0),
                        m_camera_crop_detector(0),
            m_preview(0),
            m_page_list(0),
            m_control_panel(0),
            m_tabs(0),
            m_splitter(0),
            m_toolbar(0),
            m_status_bar(0),
            m_scanner_status_label(0),
            m_page_status_label(0),
            m_session_widget(0),
            m_crop_mode(ScanControlPanel::CropOff),
            m_current_page_index(-1),
            m_auto_crop_tuning_level(0),
            m_auto_crop_analysis_timer(0),
            m_auto_crop_analysis_steps(),
            m_auto_crop_analysis_step_index(0),
            m_last_preview_crop_rect_norm(QRectF(0.0, 0.0, 1.0, 1.0)),
            m_preview_crop_pending_for_scan(false),
            m_scan_session_has_received_page(false),
            m_scan_session_params(),
            m_scan_session_params_valid(false),
            m_job_request_pending(false),
            m_wait_cursor_active(false),
            m_act_reset(0),
            m_act_about(0),
            m_act_settings(0),
            m_act_open_image(0)
{
    resize(1200, 700);

    //Create document
    m_document = new Document(this);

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

    //Apply backend capabilities once; they do not change for the source's
    //lifetime. updateStatusBar() only refreshes labels and enabled state.
    if (m_control_panel && m_scan_source)
        m_control_panel->setCapabilities(m_scan_source->capabilities());

    //Update status bar
    updateStatusBar();

    //Connect scan source signals if available
    if (m_scan_source)
    {
        connect(m_scan_source, SIGNAL(pageScanned(const ScanImage&, const qscan::ScanPageInfo&)),
            this, SLOT(onPageScanned(const ScanImage&, const qscan::ScanPageInfo&)));
        connect(m_scan_source, &ScanSource::scanStarted, this, [this]()
        {
            setJobRequestPending(false);
            if (m_act_cancel) m_act_cancel->setEnabled(true);
            setScanningWaitCursor(true);

            if (m_scanner_status_label)
                m_scanner_status_label->setText(QStringLiteral("\u231b ") + tr("Scanning..."));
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

    setScanningWaitCursor(false);

    delete m_scan_crop_detector;
    delete m_camera_crop_detector;
}

void
MainWindow::setupUi()
{
    //Scanner identity: description is the human name, backend id as fallback
    QString device_text;
    if (m_scan_source)
        device_text = m_scan_source->deviceDescription().trimmed();
    if (device_text.isEmpty() && m_scan_source)
        device_text = m_scan_source->deviceName();
    setWindowTitle(device_text.isEmpty() ? tr("QScan") : tr("QScan - %1").arg(device_text));

    //Create central layout
    QWidget *central = new QWidget;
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
    connect(m_page_list, SIGNAL(deletePagesRequested(QList<int>)),
        this, SLOT(onDeletePagesRequested(QList<int>)));
    connect(m_page_list, SIGNAL(viewImageRequested(int)),
        this, SLOT(onViewImageRequested(int)));

    //Document changes reach buttons and status bar through the scan-event refresh
    connect(m_document, &Document::pageAdded, this, [this]() { updateStatusBar(); });
    connect(m_document, &Document::pageModified, this, [this]() { updateStatusBar(); });
    connect(m_document, &Document::pageRemoved, this, [this]() { updateStatusBar(); });

    //Create preview
    m_preview = new ScanPreviewWidget(m_splitter);
    m_preview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_preview->showPlaceholder();
    connect(m_preview, SIGNAL(cropRectEdited(const QRectF&)),
        this, SLOT(onPreviewCropRectEdited(const QRectF&)));
    connect(m_preview, SIGNAL(hintPointClicked(const QPointF&)),
        this, SLOT(onPreviewHintPointClicked(const QPointF&)));

    //Create right-side control panel
    QWidget *right_panel = new QWidget(m_splitter);
    QVBoxLayout *right_layout = new QVBoxLayout(right_panel);
    right_layout->setContentsMargins(0, 0, 0, 0);
    right_layout->setSpacing(8);

    m_control_panel = new ScanControlPanel(right_panel);
    right_layout->addWidget(m_control_panel, 1);
    if (m_scan_source)
        m_control_panel->setSettingsDeviceName(m_scan_source->deviceName(),
                                              m_scan_source->deviceDescription());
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

    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setStretchFactor(2, 0);

    QList<int> initial_sizes;
    initial_sizes << 220 << 800 << 320;
    m_splitter->setSizes(initial_sizes);

    m_tabs = new QTabWidget(this);
    m_tabs->setTabsClosable(true);
    m_tabs->setTabBarAutoHide(true);
    m_tabs->addTab(central, tr("Scan"));
    m_tabs->tabBar()->setTabButton(0, QTabBar::RightSide, nullptr);
    m_tabs->tabBar()->setTabButton(0, QTabBar::LeftSide, nullptr);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, [this](int index)
    {
        if (!m_tabs || index <= 0)
            return;
        QWidget *view = m_tabs->widget(index);
        m_tabs->removeTab(index);
        if (view)
            view->deleteLater();
    });
    setCentralWidget(m_tabs);

    //Create status bar widgets
    m_status_bar = new QStatusBar(this);
    setStatusBar(m_status_bar);

    m_scanner_status_label = new QLabel(tr("Ready"), this);
    m_page_status_label = new QLabel(tr("No pages"), this);

    m_status_bar->addWidget(m_scanner_status_label);
    //Permanent area keeps the device name clear of transient status messages
    m_status_bar->addPermanentWidget(new QLabel(device_text, this));
    m_status_bar->addPermanentWidget(m_page_status_label);

    //Page list stays visible; shrink-instead-of-hide is undecided
    //hidePageList();
}

void
MainWindow::createActions()
{
    m_act_scan = new QAction(tr("&Scan"), this);
    m_act_scan->setShortcut(QKeySequence(Qt::Key_F4));
    m_act_scan->setToolTip(tr("Scan [%1]")
        .arg(m_act_scan->shortcut().toString(QKeySequence::NativeText)));
    connect(m_act_scan, SIGNAL(triggered()),
            this, SLOT(onScanClicked()));

    m_act_preview = new QAction(tr("&Preview"), this);
    m_act_preview->setCheckable(true);
    m_act_preview->setShortcut(QKeySequence(Qt::Key_F1));
    m_act_preview->setToolTip(tr("Preview [%1]")
        .arg(m_act_preview->shortcut().toString(QKeySequence::NativeText)));
    connect(m_act_preview, SIGNAL(triggered(bool)),
            this, SLOT(onPreviewToggled(bool)));

    m_act_cancel = new QAction(tr("&Cancel"), this);
    m_act_cancel->setToolTip(tr("Cancel scan"));
    m_act_cancel->setEnabled(false);
    connect(m_act_cancel, &QAction::triggered, this, [this]()
    {
        if (!m_scan_source)
            return;
        m_scan_source->cancelScan();
        m_act_cancel->setEnabled(false);
    });

    m_act_save = new QAction(tr("&Save"), this);
    m_act_save->setShortcuts({QKeySequence(Qt::Key_F5),
                              QKeySequence(QKeySequence::Save)});
    m_act_save->setToolTip(tr("Save to file [%1]")
        .arg(m_act_save->shortcuts().at(0).toString(QKeySequence::NativeText)));
    connect(m_act_save, SIGNAL(triggered()),
            this, SLOT(onSaveClicked()));

    m_act_reset = new QAction(tr("&Reset Document"), this);
    m_act_reset->setShortcut(QKeySequence(QKeySequence::New));
    m_act_reset->setToolTip(tr("Reset document [%1]")
        .arg(m_act_reset->shortcut().toString(QKeySequence::NativeText)));
    connect(m_act_reset, SIGNAL(triggered()),
            this, SLOT(onResetDocumentRequested()));

    m_act_quit = new QAction(tr("&Quit"), this);
    m_act_quit->setToolTip(tr("Close QScan"));
    connect(m_act_quit, SIGNAL(triggered()),
            this, SLOT(onQuitClicked()));

    m_act_settings = new QAction(tr("&Settings..."), this);
    m_act_settings->setToolTip(tr("Application settings"));
    connect(m_act_settings, SIGNAL(triggered()),
            this, SLOT(onSettingsRequested()));

    m_act_about = new QAction(tr("&About QScan..."), this);
    m_act_about->setToolTip(tr("About QScan"));
    connect(m_act_about, SIGNAL(triggered()),
            this, SLOT(onAboutRequested()));

    m_act_open_image = new QAction(tr("&Open Image..."), this);
    m_act_open_image->setToolTip(tr("Open an image file in a separate tab"));
    connect(m_act_open_image, SIGNAL(triggered()),
        this, SLOT(onOpenImageRequested()));
}

void
MainWindow::createToolbar()
{
    m_toolbar = addToolBar(tr("Main"));
    if (!m_toolbar)
        return;

    m_toolbar->setMovable(false);
    m_toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_toolbar->setIconSize(QSize(24, 24));

    //Self-colored line art, so the role color shows on any color scheme
    m_act_preview->setIcon(QIcon(QStringLiteral(":/icons/icons/btn_preview.svg")));
    m_act_scan->setIcon(QIcon(QStringLiteral(":/icons/icons/btn_scan.svg")));
    m_act_cancel->setIcon(QIcon(QStringLiteral(":/icons/icons/btn_cancel.svg")));
    m_act_save->setIcon(QIcon(QStringLiteral(":/icons/icons/btn_save.svg")));
    m_act_quit->setIcon(QIcon(QStringLiteral(":/icons/icons/btn_quit.svg")));

    QToolButton *menu_button = new QToolButton(m_toolbar);
    menu_button->setObjectName(QStringLiteral("btn_menu"));
    menu_button->setText(QStringLiteral("\u2630"));
    menu_button->setToolTip(tr("Menu"));
    menu_button->setPopupMode(QToolButton::InstantPopup);
    QMenu *menu = new QMenu(menu_button);
    menu->addAction(m_act_preview);
    menu->addAction(m_act_scan);
    menu->addAction(m_act_cancel);
    menu->addSeparator();
    menu->addAction(m_act_open_image);
    menu->addSeparator();
    menu->addAction(m_act_save);
    menu->addAction(m_act_reset);
    menu->addSeparator();
    menu->addAction(m_act_settings);
    menu->addAction(m_act_about);
    menu->addSeparator();
    menu->addAction(m_act_quit);
    menu_button->setMenu(menu);
    m_toolbar->addWidget(menu_button);
    m_toolbar->addSeparator();

    m_toolbar->addAction(m_act_preview);
    m_toolbar->addAction(m_act_scan);
    m_toolbar->addAction(m_act_cancel);
    m_toolbar->addSeparator();
    m_toolbar->addAction(m_act_save);

    //Quit sits at the window edge, apart from the work steps
    QWidget *stretch = new QWidget(m_toolbar);
    stretch->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_toolbar->addWidget(stretch);
    m_toolbar->addAction(m_act_quit);

    m_toolbar->widgetForAction(m_act_preview)->setObjectName(QStringLiteral("btn_preview"));
    m_toolbar->widgetForAction(m_act_scan)->setObjectName(QStringLiteral("btn_scan"));
    m_toolbar->widgetForAction(m_act_cancel)->setObjectName(QStringLiteral("btn_cancel"));
    m_toolbar->widgetForAction(m_act_save)->setObjectName(QStringLiteral("btn_save"));
    m_toolbar->widgetForAction(m_act_quit)->setObjectName(QStringLiteral("btn_quit"));

    QColor window_text = palette().color(QPalette::WindowText);
    window_text.setAlphaF(0.5);
    const QString outline = QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(window_text.red()).arg(window_text.green())
        .arg(window_text.blue()).arg(window_text.alpha());
    m_toolbar->setStyleSheet(QStringLiteral(
        "QToolButton { border: 1px solid %1; border-radius: 3px;"
        "  padding: 3px 6px; }"
        "QToolButton:disabled:hover { background: transparent; }"
        "QToolButton#btn_preview:hover { background: rgba(59,110,165,0.14); }"
        "QToolButton#btn_scan:hover { background: rgba(60,141,79,0.14); }"
        "QToolButton#btn_cancel:hover { background: rgba(192,69,76,0.14); }"
        "QToolButton#btn_save:hover { background: rgba(176,122,47,0.14); }"
        "QToolButton#btn_quit:hover { background: rgba(107,114,128,0.14); }"
        "QToolButton#btn_menu:hover { background: rgba(107,114,128,0.14); }"
        "QToolButton#btn_preview:checked { background: rgba(59,110,165,0.18); }"
        "QToolButton#btn_scan[accent=\"true\"] { background: rgba(60,141,79,0.20); }"
        "QToolButton#btn_cancel[accent=\"true\"] { background: rgba(192,69,76,0.20); }"
        "QToolButton#btn_save[accent=\"true\"] { background: rgba(176,122,47,0.20); }")
        .arg(outline));
}

void
MainWindow::updateStatusBar()
{
    //Update scanner status text
    if (m_scanner_status_label)
    {
        if (m_scan_source && m_scan_source->isScanning())
            m_scanner_status_label->setText(QStringLiteral("\u231b ") + tr("Scanning..."));
#if defined(QSCAN_ENABLE_MOBILE_SOURCE)
        else if (m_session_widget && !m_session_widget->statusText().trimmed().isEmpty())
            m_scanner_status_label->setText(m_session_widget->statusText());
#endif
        else
            m_scanner_status_label->setText(tr("Ready"));
    }

    //Update page counter
    updatePageStatusLabel();

    //Refresh control panel enabled state from scan activity
    if (m_control_panel && m_scan_source)
    {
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
MainWindow::onOpenImageRequested()
{
    const QString image_filter = tr("Images")
        + QStringLiteral(" (*.png *.tif *.tiff *.jpg *.jpeg *.bmp *.gif *.webp);;")
        + tr("All Files") + QStringLiteral(" (*)");
    const QString path = QFileDialog::getOpenFileName(this, tr("Open Image"), QString(),
        image_filter);
    if (path.isEmpty())
        return;
    openImageFile(path);
}

void
MainWindow::onViewImageRequested(int index)
{
    if (!m_document || !m_tabs || index < 0 || index >= m_document->pageCount())
        return;

    const ScannedPage &page = m_document->page(index);
    const QString title = tr("Page %1").arg(index + 1);
    ImageViewWidget *view = new ImageViewWidget(page.processedScanImage(), title, m_tabs);
    const int tab_index = m_tabs->addTab(view, title);
    if (!page.sourceDescription().isEmpty())
        m_tabs->setTabToolTip(tab_index, page.sourceDescription());
    m_tabs->setCurrentIndex(tab_index);
}

void
MainWindow::openImageFile(const QString &path)
{
    ScanImage::DecodeStatus status = ScanImage::DecodeStatus::OpenFailed;
    const ScannedPage page = ScannedPage::fromImageFile(path, &status);
    if (page.rawScanImage().isNull())
    {
        QMessageBox::critical(this, tr("Open Image Failed"),
            imageDecodeErrorText(status, path));
        return;
    }
    if (!m_tabs)
        return;

    const QFileInfo info(path);
    ImageViewWidget *view = new ImageViewWidget(page.rawScanImage(), info.fileName(), m_tabs);
    view->setActionText(tr("Add as Page"));
    connect(view, &ImageViewWidget::actionRequested, this, [this, page]()
    {
        if (!m_document || !m_tabs)
            return;
        m_document->addPage(page);
        m_tabs->setCurrentIndex(0);
        selectPage(m_document->pageCount() - 1);
    });
    const int index = m_tabs->addTab(view, info.fileName());
    m_tabs->setTabToolTip(index, info.absoluteFilePath());
    m_tabs->setCurrentIndex(index);
}

void
MainWindow::removePendingBlankPage(int index) //NOTE obsolete unused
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

    const bool scan_enabled = !buttons_locked && !scan_blocked_by_preview && !mobile_blocked;

    if (m_act_scan)
        m_act_scan->setEnabled(scan_enabled);

    if (m_act_preview)
        m_act_preview->setEnabled(!buttons_locked && !adf_selected && !mobile_blocked);

    //Save waits for a first page
    if (m_act_save)
        m_act_save->setEnabled(m_document && m_document->pageCount() > 0);

    if (m_act_reset)
        m_act_reset->setEnabled(m_document && m_document->pageCount() > 0 && !buttons_locked);

    //Suggestion glow marks the next step; one button at a time
    if (m_toolbar)
    {
        QString accent;
        if (scanning)
            accent = QStringLiteral("cancel");
        else if (preview_active && scan_enabled)
            accent = QStringLiteral("scan");
        else if (m_document && m_document->hasUnsavedChanges())
            accent = QStringLiteral("save");
        else if (scan_enabled)
            accent = QStringLiteral("scan");

        const QList<QWidget*> buttons = {
            m_toolbar->widgetForAction(m_act_scan),
            m_toolbar->widgetForAction(m_act_cancel),
            m_toolbar->widgetForAction(m_act_save)};
        for (QWidget *button : buttons)
        {
            if (!button)
                continue;
            button->setProperty("accent", accent == button->objectName().mid(4));
            button->style()->unpolish(button);
            button->style()->polish(button);
        }
    }
}

void
MainWindow::setJobRequestPending(bool pending)
{
    m_job_request_pending = pending;
    updateActionButtons();
}

void
MainWindow::setScanningWaitCursor(bool active)
{
    if (active == m_wait_cursor_active)
        return;

    if (active)
        QApplication::setOverrideCursor(Qt::WaitCursor);
    else
        QApplication::restoreOverrideCursor();

    m_wait_cursor_active = active;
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
        showSelectedPageOrPlaceholder();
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

    //Preview takes over while a page was being reviewed
    if (m_document && m_current_page_index >= 0 && m_current_page_index < m_document->pageCount())
    {
        commitVisibleCrop();
        m_current_page_index = -1;
        if (m_page_list)
            m_page_list->clearPageSelection();
        if (m_preview)
            m_preview->showPlaceholder();
        updatePageStatusLabel();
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
    {
        setPreviewActionStreaming();
        return;
    }

    setPreviewActionIdle();
    showSelectedPageOrPlaceholder();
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

    //A selected page stays visible while live preview frames keep arriving
    if (!m_document || m_current_page_index < 0 || m_current_page_index >= m_document->pageCount())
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

    //Ignore repeated activations while a scan is already running or queued
    if (m_scan_source->isScanning() || m_job_request_pending)
    {
        statusBar()->showMessage(tr("Scan already in progress"), 2000);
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

    //Pages are appended when the source delivers them
    if (!params.use_adf)
        m_preview->showPlaceholder();

    if (m_scanner_status_label)
        m_scanner_status_label->setText(QStringLiteral("\u231b ") + tr("Scanning..."));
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
    saveDocument();
}

void
MainWindow::onResetDocumentRequested()
{
    if (!m_document || m_document->pageCount() == 0)
        return;

    if (m_document->hasUnsavedChanges())
    {
        const QMessageBox::StandardButton answer = QMessageBox::question(this,
            tr("Unsaved Changes"),
            tr("The document has unsaved changes.\nSave before resetting?"),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);

        if (answer == QMessageBox::Cancel)
            return;
        if (answer == QMessageBox::Save && !saveDocument())
            return;
    }
    else
    {
        const QMessageBox::StandardButton answer = QMessageBox::question(this,
            tr("Reset Document"),
            tr("Discard all pages and reset the document?"),
            QMessageBox::Yes | QMessageBox::Cancel);

        if (answer != QMessageBox::Yes)
            return;
    }

    m_document->clear();
    m_current_page_index = -1;
    m_crop_mode = ScanControlPanel::CropOff;

    if (m_control_panel)
        m_control_panel->setCropMode(m_crop_mode);
    if (m_page_list)
        m_page_list->refresh();
    if (m_preview)
        m_preview->showPlaceholder();

    updateStatusBar();
}

bool
MainWindow::saveDocument()
{
    //Validate document state
    if (m_document->pageCount() == 0)
    {
        QMessageBox::warning(this, tr("No Pages"),
            tr("No pages to save. Scan something first."));
        return false;
    }

    //Commit visible crop before export
    commitVisibleCrop();

    const QString pdf_filter = tr("PDF Document") + QStringLiteral(" (*.pdf)");
    const QString tiff_filter = tr("TIFF Document") + QStringLiteral(" (*.tif *.tiff)");
    const QString png_filter = tr("PNG Image") + QStringLiteral(" (*.png)");
    const QString jpeg_filter = tr("JPEG Image") + QStringLiteral(" (*.jpg *.jpeg)");

    QFileDialog dialog(this, tr("Save Document"), defaultSavePath());
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    QStringList filters;
    filters << pdf_filter;
    if (DocumentExporter::supportsFormat(DocumentExporter::TIFF))
        filters << tiff_filter;
    filters << png_filter << jpeg_filter;
    dialog.setNameFilters(filters);
    dialog.selectNameFilter(pdf_filter);

    if (dialog.exec() != QDialog::Accepted)
        return false;

    QString filename = dialog.selectedFiles().value(0);
    if (filename.isEmpty())
        return false;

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
        return false;
    }
    if (!DocumentExporter::supportsFormat(format))
    {
        QMessageBox::warning(this, tr("Save"),
            tr("Unsupported file type: %1").arg(suffix));
        return false;
    }
    //Call exporter - container (PDF/TIFF), or image file(s)
    QList<int> pages = m_page_list ? m_page_list->selectedPageIndices() : QList<int>();

    bool pdf_lossless = false;
    int pdf_jpeg_quality = DocumentExporter::jpegQualityDefault();
    if (format == DocumentExporter::PDF)
    {
        if (settings)
        {
            pdf_lossless = DocumentExporter::supportsLosslessPdfExport()
                && settings->variant("ui.pdf_lossless", false).toBool();
            if (DocumentExporter::supportsPdfJpegQuality())
                pdf_jpeg_quality = settings->variant(
                    "ui.pdf_jpeg_quality", DocumentExporter::jpegQualityDefault()).toInt();
        }

        const bool has_16bit = m_document->has16BitPages();
        const bool warning_dismissed = settings
            && settings->variant("ui.pdf_16bit_warning_dismissed", false).toBool();
        if (!pdf_lossless && has_16bit && !warning_dismissed)
        {
            QMessageBox warning_box(this);
            warning_box.setIcon(QMessageBox::Information);
            warning_box.setWindowTitle(tr("PDF Compression"));
            warning_box.setText(tr("16-bit pages will be saved as 8-bit JPEG."));
            QPushButton *save_button = warning_box.addButton(
                tr("Save"), QMessageBox::AcceptRole);
            warning_box.addButton(QMessageBox::Cancel);
            QCheckBox *dont_show_check = new QCheckBox(
                tr("Don't show this warning again"));
            warning_box.setCheckBox(dont_show_check);
            warning_box.exec();
            if (warning_box.clickedButton() != save_button)
                return false;
            if (dont_show_check->isChecked() && settings)
            {
                settings->setVariant("ui.pdf_16bit_warning_dismissed", true);
                settings->save();
            }
        }
    }

    //One or many files is the caller's decision, passed as the exporter mode
    const bool per_page = (format == DocumentExporter::PNG || format == DocumentExporter::JPG)
        && pages.size() > 1;
    DocumentExporter exporter(*m_document, filename,
        per_page ? DocumentExporter::MultiPage : DocumentExporter::SingleFile);

    bool ok = false;
    if (format == DocumentExporter::PDF)
    {
        if (DocumentExporter::supportsLosslessPdfExport())
            exporter.setPdfLossless(pdf_lossless);
        if (DocumentExporter::supportsPdfJpegQuality())
            exporter.setPdfJpegQuality(pdf_jpeg_quality);
        ok = exporter.exportToPDF();
    }
    else if (format == DocumentExporter::TIFF)
    {
        ok = exporter.exportToTIFF();
    }
    else if (pages.size() > 1)
    {
        //One file per selected page, named from the typed base name
        const QList<DocumentExporter::PageExportTarget> targets =
            exporter.plannedPageTargets(format, pages);
        QStringList conflicts;
        for (const DocumentExporter::PageExportTarget &target : targets)
        {
            if (QFileInfo::exists(target.path))
                conflicts << QFileInfo(target.path).fileName();
        }

        if (!conflicts.isEmpty())
        {
            const QMessageBox::StandardButton answer = QMessageBox::question(this, tr("Save"),
                tr("These files already exist:\n%1\n\nReplace them?").arg(conflicts.join(QLatin1Char('\n'))));
            if (answer != QMessageBox::Yes)
                return false;
        }

        ok = format == DocumentExporter::PNG
            ? exporter.exportPagesToPNG(targets)
            : exporter.exportPagesToJPG(targets);
    }
    else
    {
        int idx = pages.isEmpty() ? m_current_page_index : pages.first();
        if (idx < 0 && m_document->pageCount() > 0)
            idx = 0;

        if (idx < 0 || idx >= m_document->pageCount())
        {
            QMessageBox::warning(this, tr("Save"), tr("No page selected."));
            return false;
        }

        ok = format == DocumentExporter::PNG
            ? exporter.exportToPNG(idx)
            : exporter.exportToJPG(idx);
    }

    //Export failure dialog
    if (!ok)
    {
        QMessageBox::critical(this, tr("Save Failed"),
            exportErrorMessage(exporter.lastError()));
        return false;
    }

    //What the user chose to export settles the document
    m_document->markSaved();
    updateStatusBar();

    //Export success: brief status bar note, no dialog
    if (m_status_bar)
        m_status_bar->showMessage(tr("File saved!"), 3000);
    return true;
}

void
MainWindow::onQuitClicked()
{
    close();
}

void
MainWindow::onAboutRequested()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("About QScan"));

    QVBoxLayout *layout = new QVBoxLayout(&dialog);
    QFormLayout *fields = new QFormLayout;
    fields->setLabelAlignment(Qt::AlignRight);

    auto add_row = [fields](const QString &label, const QString &value)
    {
        if (value.trimmed().isEmpty())
            return;
        QLabel *value_label = new QLabel(value);
        value_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        fields->addRow(label, value_label);
    };

    add_row(tr("Version"), QCoreApplication::applicationVersion());
    // Technical field labels stay untranslated so build terms keep their meaning
    add_row(QStringLiteral("Qt compile"), QString::fromLatin1(QT_VERSION_STR));
    add_row(QStringLiteral("Qt runtime"), QString::fromLatin1(qVersion()));

    const QString build_info_path = QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("../share/qscan/buildinfo.txt"));
    qscan::BuildInfo build_info(build_info_path);
    const bool has_build_info = build_info.load();
    if (has_build_info)
    {
        add_row(QStringLiteral("Operating system"), build_info.buildOs());
        add_row(QStringLiteral("Compiler"), build_info.compiler());
    }

    QLabel *modules_heading = new QLabel(QStringLiteral("Enabled modules"));
    fields->addRow(modules_heading);
    auto add_module = [&add_row](const QString &label, bool enabled)
    {
        add_row(label, enabled ? QStringLiteral("ON") : QStringLiteral("OFF"));
    };
    add_module(QStringLiteral("PDF import (QtPdf)"), PdfImporter::isAvailable());
#if defined(QSCAN_HAVE_QTSVG)
    add_module(QStringLiteral("SVG icons (QtSvg)"), true);
#else
    add_module(QStringLiteral("SVG icons (QtSvg)"), false);
#endif
#if defined(USE_GSTREAMER)
    add_row(QStringLiteral("Webcam capture"), QStringLiteral("GStreamer"));
#elif defined(USE_QTCAMERA)
    add_row(QStringLiteral("Webcam capture"), QStringLiteral("Qt Multimedia"));
#else
    add_row(QStringLiteral("Webcam capture"), QStringLiteral("OFF"));
#endif
#if defined(HAVE_OPENCV)
    add_module(QStringLiteral("Auto-crop (OpenCV)"), true);
#else
    add_module(QStringLiteral("Auto-crop (OpenCV)"), false);
#endif
    add_module(QStringLiteral("PDF lossless (QPDF)"),
               DocumentExporter::supportsLosslessPdfExport());
    add_module(QStringLiteral("TIFF export (libtiff)"),
               DocumentExporter::supportsFormat(DocumentExporter::TIFF));
#if defined(QSCAN_ENABLE_MOBILE_SOURCE)
    add_module(QStringLiteral("Mobile source"), true);
#else
    add_module(QStringLiteral("Mobile source"), false);
#endif
#if defined(HAVE_PNG)
    add_module(QStringLiteral("PNG encoder (libpng)"), true);
#else
    add_module(QStringLiteral("PNG encoder (libpng)"), false);
#endif
#if defined(HAVE_JPEG)
    add_module(QStringLiteral("JPEG encoder (libjpeg)"), true);
#else
    add_module(QStringLiteral("JPEG encoder (libjpeg)"), false);
#endif
    if (has_build_info)
    {
        add_row(QStringLiteral("Commit"), build_info.commit());
        add_row(QStringLiteral("Date"), build_info.builtAt());
    }

    layout->addLayout(fields);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    layout->addWidget(buttons);

    dialog.exec();
}

void
MainWindow::onSettingsRequested()
{
    SettingsWindow window(this);
    window.exec();
}

void
MainWindow::closeEvent(QCloseEvent *event)
{
    if (!m_document || !m_document->hasUnsavedChanges())
    {
        event->accept();
        return;
    }

    const QMessageBox::StandardButton answer = QMessageBox::question(this,
        tr("Unsaved Changes"),
        tr("The document has unsaved changes.\nSave before closing?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);

    if (answer == QMessageBox::Discard)
        event->accept();
    else if (answer == QMessageBox::Save && saveDocument())
        event->accept();
    else
        event->ignore();
}

void
MainWindow::keyPressEvent(QKeyEvent *event)
{
    const bool enter = event->key() == Qt::Key_Return
        || event->key() == Qt::Key_Enter;
    const QWidget *focus = QApplication::focusWidget();
    const bool text_input = focus
        && (qobject_cast<const QLineEdit *>(focus)
            || qobject_cast<const QAbstractSpinBox *>(focus)
            || qobject_cast<const QComboBox *>(focus)
            || qobject_cast<const QTextEdit *>(focus));

    if (enter && !text_input && m_act_scan && m_act_scan->isEnabled())
    {
        onScanClicked();
        return;
    }

    QMainWindow::keyPressEvent(event);
}

void
MainWindow::onPageScanned(const ScanImage &image, const qscan::ScanPageInfo &page_info)
{
    m_scan_session_has_received_page = true;

    const int target_index = m_document->pageCount();
    ScannedPage page;

    //Warp control: Store original camera frame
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
        page.setDetectPageSize(m_scan_session_params.detect_page_size);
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

    m_document->addPage(page);

    //Thumbnails and selection state
    markPageModified(target_index);
    selectPage(target_index);

    //Preview uses full image plus crop overlay
    showPreviewWithCrop(pagePreviewDisplayImage(page), cropOverlayRectForPage(page));

    //Page list stays visible
    //if (m_document->pageCount() >= 2)
    //{
    //    showPageList();
    //}

    //TODO surface device-reported paper size when a backend reports one (Fujitsu)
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
    }
    else
    {
        statusBar()->showMessage(tr("Scan complete"), 3000);
    }

    m_scan_session_has_received_page = false;
    m_scan_session_params_valid = false;

    if (m_act_cancel) m_act_cancel->setEnabled(false);
    setScanningWaitCursor(false);

    updateStatusBar();
}

void
MainWindow::onScanCanceled()
{
    statusBar()->showMessage(tr("Scan canceled"), 3000);

    m_scan_session_has_received_page = false;
    m_scan_session_params_valid = false;

    if (m_act_cancel) m_act_cancel->setEnabled(false);
    setScanningWaitCursor(false);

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
    m_scan_session_has_received_page = false;
    m_scan_session_params_valid = false;
    setJobRequestPending(false);

    if (m_act_cancel) m_act_cancel->setEnabled(false);
    setScanningWaitCursor(false);
    if (!m_scan_source || !m_scan_source->isPreviewActive())
        setPreviewActionIdle();

    updateStatusBar();
}

void
MainWindow::onScanStatusMessage(const QString &message)
{
    if (m_scan_source && m_scan_source->isScanning() && m_scanner_status_label)
    {
        m_scanner_status_label->setText(QStringLiteral("\u231b ") + message);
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
    onDeletePagesRequested(QList<int>{ index });
}

void
MainWindow::onDeletePagesRequested(const QList<int> &indexes)
{
    if (!m_document || indexes.isEmpty())
        return;

    //Persist the current page crop before indices shift
    if (m_current_page_index >= 0 && m_current_page_index < m_document->pageCount())
        commitVisibleCrop();

    //Remove from the end so the remaining indexes stay valid
    QList<int> sorted = indexes;
    std::sort(sorted.begin(), sorted.end(), std::greater<int>());
    for (int index : sorted)
    {
        if (index >= 0 && index < m_document->pageCount())
            m_document->removePage(index);
    }

    if (m_page_list)
        m_page_list->refresh();

    const int first_removed = sorted.last();
    if (m_document->pageCount() == 0)
    {
        m_current_page_index = -1;
        m_preview->showPlaceholder();
    }
    else
    {
        selectPage(qBound(0, first_removed, m_document->pageCount() - 1));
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

void
MainWindow::showSelectedPageOrPlaceholder()
{
    if (!m_preview)
        return;

    if (m_document && m_current_page_index >= 0 && m_current_page_index < m_document->pageCount())
    {
        const ScannedPage &page = m_document->page(m_current_page_index);
        const QImage image = pagePreviewDisplayImage(page);
        if (!image.isNull())
        {
            showPreviewWithCrop(image, cropOverlayRectForPage(page));
            return;
        }
    }

    m_preview->showPlaceholder();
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
        statusBar()->showMessage(tr("Hint is available in Auto-crop mode"), 2500);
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
