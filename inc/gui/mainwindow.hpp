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

#ifndef GUI_MAINWINDOW_HPP
#define GUI_MAINWINDOW_HPP

#include <QMainWindow>
#include <QToolBar>
#include <QStatusBar>
#include <QLabel>
#include <QAction>
#include <QSplitter>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QVector>

#include <optional>

#include "scan/scan_source.hpp"
#include "scan/scan_manager.hpp"
#include "document/document.hpp"
#include "document/documentexporter.hpp"
#include "processing/scan_crop_detector.hpp"
#include "processing/camera_crop_detector.hpp"
#include "gui/scanpreviewwidget.hpp"
#include "gui/pagelistwidget.hpp"
#include "gui/scancontrolpanel.hpp"

class QTimer;
class QCloseEvent;
class QKeyEvent;
class QTabWidget;
class MobileSessionWidget;

/**
 * Main scanning window.
 * NO direct SANE or OpenCV calls - uses abstraction layers.
 */
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:

    MainWindow(ScanSource *source,
               QWidget *parent = 0);

    ~MainWindow() override;

private slots:

    void
    onScanClicked();

    void
    onSaveClicked();

    void
    onResetDocumentRequested();

    void
    onQuitClicked();

    //Show version, runtime Qt and buildinfo fields in About dialog
    void
    onAboutRequested();

    void
    onPageScanned(const ScanImage &image, const qscan::ScanPageInfo &page_info);

    void
    onScanComplete();

    void
    onScanCanceled();

    void
    onScanError(const QString &error);

    void
    onScanStatusMessage(const QString &message);

    void
    onProgressChanged(int percent);

    void
    onPageSelected(int index);

    void
    onOpenImageRequested();

    void
    onViewImageRequested(int index);

    void
    onDeletePageRequested(int index);

    void
    onDeletePagesRequested(const QList<int> &indexes);

    void
    onRotateLeftRequested();

    void
    onRotateRightRequested();

    void
    onCropModeChanged(int mode);

    void
    onNextCropRequested();

    void
    onAutoCropAnalysisRequested();

    void
    onAdfModeChanged(bool enabled);

    void
    onImageAdjustmentsChanged();

    void
    onPreviewFrameReady(const QImage &image);

    void
    onPreviewStateChanged(bool active);

    void
    onPreviewClicked();

    void
    onPreviewToggled(bool checked);

    void
    onPreviewCropRectEdited(const QRectF &normalized_rect);

    void
    onPreviewHintPointClicked(const QPointF &normalized_pos);

    void
    onAutoCropAnalysisStep();

private:

    //Backend components
    ScanSource *m_scan_source;
    Document *m_document;
    
    //Processing components
    ScanCropDetector *m_scan_crop_detector;
    CameraCropDetector *m_camera_crop_detector;

    //GUI components
    ScanPreviewWidget *m_preview;
    PageListWidget *m_page_list;
    ScanControlPanel *m_control_panel;
    QTabWidget *m_tabs;
    QSplitter *m_splitter;
    QToolBar *m_toolbar;
    QStatusBar *m_status_bar;
    QLabel *m_scanner_status_label;
    QLabel *m_page_status_label;
    MobileSessionWidget *m_session_widget;
    
    //State
    ScanControlPanel::CropMode m_crop_mode;
    int m_current_page_index;
    int m_auto_crop_tuning_level;
    ScanCropDetector::Config m_auto_crop_base_config;
    QTimer *m_auto_crop_analysis_timer;
    QVector<ScanCropDetector::DetectOptions::PresentationStep> m_auto_crop_analysis_steps;
    int m_auto_crop_analysis_step_index;

    //Preview state (for sources where no document page exists yet)
    QImage m_last_preview_image;
    QRectF m_last_preview_crop_rect_norm;
    bool m_preview_crop_pending_for_scan;

    //Scan-session state: requested settings for results of the active operation
    bool m_scan_session_has_received_page;
    ScanParameters m_scan_session_params;
    bool m_scan_session_params_valid;
    bool m_job_request_pending;
    bool m_wait_cursor_active;

    //Actions
    QAction *m_act_preview;
    QAction *m_act_scan;
    QAction *m_act_cancel;
    QAction *m_act_save;
    QAction *m_act_reset;
    QAction *m_act_quit;
    QAction *m_act_about;
    QAction *m_act_open_image;

    //refuses the close while unsaved changes remain and the user cancels
    void
    closeEvent(QCloseEvent *event) override;

    //enter scans only when no value input owns the focus
    void
    keyPressEvent(QKeyEvent *event) override;

    //true after a successful export, even when only selected rows were written
    bool
    saveDocument();

    void
    setupUi();

    void
    createActions();

    void
    createToolbar();

    void
    updateStatusBar();

    void
    updatePageStatusLabel();

    void
    selectPage(int index);

    void
    removePendingBlankPage(int index); //NOTE obsolete unused

    void
    showPageList();

    void
    hidePageList();

    void
    applyRotation(int degrees);

    QRectF
    detectAutoCropRectNorm(const QImage &image, const std::optional<QPointF> &hint = std::nullopt) const;

    ScanCropDetector::DetectionResult
    detectAutoCropResult(const QImage &image,
                         const std::optional<QPointF> &hint = std::nullopt,
                         QVector<ScanCropDetector::DetectOptions::PresentationStep> *presentation_steps = 0,
                         int forced_delta = 0) const;

    QRectF
    normalizedCropFromResult(const ScanCropDetector::DetectionResult &result,
                             const QImage &image,
                             bool *used_low_confidence = 0) const;

    bool
    applyCameraAutoCrop(ScannedPage &page);

    void
    applyReportedDocSize(ScannedPage &page, const qscan::ScanPageInfo &page_info);

    bool
    applyAutoCrop(ScannedPage &page, const std::optional<QRectF> &preferred_crop_norm = std::nullopt);

    QRectF
    cropOverlayRectForPage(const ScannedPage &page) const;

    void
    commitVisibleCrop();

    void
    showPreviewWithCrop(const QImage &image, const QRectF &crop_rect_norm);

    //Shows selected page when valid, otherwise placeholder
    void
    showSelectedPageOrPlaceholder();

    QImage
    pagePreviewDisplayImage(const ScannedPage &page) const;

    void
    openImageFile(const QString &path);

    QImage
    livePreviewDisplayImage(const QImage &image) const;

    void
    startAutoCropAnalysisPlayback(const QVector<ScanCropDetector::DetectOptions::PresentationStep> &steps);

    void
    stopAutoCropAnalysisPlayback();

    void
    setPreviewActionIdle();

    void
    setPreviewActionStreaming();

    void
    setPreviewActionPending();

    void
    updateActionButtons();

    void
    setJobRequestPending(bool pending);

    void
    setScanningWaitCursor(bool active);

    void
    markPageModified(int index);

    void
    applyAutoCropTuningLevel(int level);

    int
    nextAutoCropTuningLevel() const;

};

#endif //GUI_MAINWINDOW_HPP
