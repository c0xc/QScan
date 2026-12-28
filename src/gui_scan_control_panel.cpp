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

#include <QFormLayout>
#include <QCryptographicHash>
#include <QEvent>
#include <QHBoxLayout>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QLabel>
#include <QStandardItemModel>

#include "core/profilesettings.hpp"
#include "gui/scancontrolpanel.hpp"
#include "scan/document_size.hpp"
#include "scan/scan_device_info.hpp"

namespace
{

static int
clampAdjustmentValue(int value)
{
    return qBound(-1000, value, 1000);
}

//Identity of a page-size choice; empty name is the device-default entry
constexpr int PageSizeNameRole = Qt::UserRole + 1;

static QString
settingsKeyFor(const QString &identity, const char *group, const char *name)
{
    if (identity.trimmed().isEmpty())
        return QString();

    const QByteArray hash = QCryptographicHash::hash(identity.toUtf8(), QCryptographicHash::Sha1).toHex();
    return QStringLiteral("%1.%2.%3")
        .arg(QString::fromLatin1(group))
        .arg(QString::fromLatin1(hash))
        .arg(QString::fromLatin1(name));
}

static QString
deviceSettingsKey(const QString &device_name, const QString &description, const char *group, const char *name)
{
    return settingsKeyFor(deviceIdentity(device_name, description), group, name);
}

static QString
legacyDeviceSettingsKey(const QString &device_name, const char *group, const char *name)
{
    return settingsKeyFor(device_name, group, name);
}

} //namespace

ScanControlPanel::ScanControlPanel(QWidget *parent)
                : QWidget(parent),
                  m_advanced_visible(false),
                  m_crop_auto_reclick_pending(false),
                  m_auto_crop_level(0),
                  m_auto_crop_level_count(3),
                  m_auto_crop_warning_tooltip()
{
    setupUi();
}

bool
ScanControlPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_crop_auto_button && event && event->type() == QEvent::MouseButtonDblClick)
    {
        QMouseEvent *mouse_event = static_cast<QMouseEvent *>(event);
        if (mouse_event->button() == Qt::LeftButton && cropMode() == CropAuto)
        {
            m_crop_auto_reclick_pending = false;
            emit analyzeAutoCropRequested();
            return true;
        }
    }

    return QWidget::eventFilter(watched, event);
}

void
ScanControlPanel::onAdfToggled(bool enabled)
{
    //Duplex is only meaningful for feeder scans
    m_duplex_checkbox->setEnabled(enabled && m_capabilities.supports_duplex);
    if (!enabled)
        m_duplex_checkbox->setChecked(false);

    //Skip blank is only useful with ADF
    m_skip_blank_checkbox->setVisible(enabled && m_capabilities.supports_auto_feed);
}

void
ScanControlPanel::setCapabilities(const ScanCapabilities &caps)
{
    const ScanParameters previous_params = getScanParameters();

    m_capabilities = caps;

    QSignalBlocker resolution_blocker(m_resolution_combo);
    QSignalBlocker color_blocker(m_color_mode_combo);
    QSignalBlocker page_size_blocker(m_page_size_combo);
    QSignalBlocker adf_blocker(m_adf_checkbox);
    QSignalBlocker duplex_blocker(m_duplex_checkbox);
    QSignalBlocker depth_blocker(m_depth_combo);

    //Show/hide entire scan settings group based on capability
    m_scan_settings_group->setVisible(caps.supports_scan_settings);

    if (caps.supports_scan_settings)
    {
        //Update resolution combo
        populateResolutions();

        //Update color mode combo
        populateColorModes();

        //Update depth combo
        populateDepths();

        //Update page size combo
        populatePageSizes();

        //Show/hide ADF checkbox based on capability
        if (caps.supports_auto_feed)
        {
            m_adf_checkbox->setVisible(true);
            m_adf_checkbox->setEnabled(true);
        }
        else
        {
            m_adf_checkbox->setVisible(false);
            m_adf_checkbox->setChecked(false);
        }

        //Show/hide Duplex checkbox based on capability
        if (caps.supports_duplex)
        {
            m_duplex_checkbox->setVisible(true);
        }
        else
        {
            m_duplex_checkbox->setVisible(false);
            m_duplex_checkbox->setChecked(false);
        }

        setScanParameters(previous_params);

        //Restore the device's saved page size, resolution, color, ADF and duplex
        restorePageSizeSelection();
        restoreScanSettings();

        //Duplex only makes sense with ADF
        onAdfToggled(m_adf_checkbox->isChecked());
    }

    updateDepthVisibility();
}

ScanParameters
ScanControlPanel::getScanParameters() const
{
    ScanParameters params;

    //Resolution
    params.resolution = m_resolution_combo->currentData().toInt();

    //Color mode
    params.color_mode = m_color_mode_combo->currentText();

    //ADF
    params.use_adf = m_adf_checkbox->isChecked();

    //Duplex (only effective when ADF is enabled)
    params.use_duplex = m_duplex_checkbox->isChecked() && params.use_adf;

    //Blank page skipping (only effective when ADF is enabled)
    params.skip_blank_pages = m_skip_blank_checkbox->isChecked() && params.use_adf;

    //Configurable threshold: env var overrides profile setting
    double threshold = 0.5;
    ProfileSettings *cfg = ProfileSettings::useDefaultProfile();
    if (cfg)
        threshold = cfg->variant("blank_page.threshold_percent", 0.5).toDouble();
    const QByteArray env_val = qgetenv("QSCAN_BLANK_THRESHOLD_PERCENT");
    if (!env_val.isEmpty())
    {
        bool ok = false;
        const double env_threshold = env_val.toDouble(&ok);
        if (ok && env_threshold >= 0.0 && env_threshold <= 100.0)
            threshold = env_threshold;
    }
    params.blank_threshold_percent = threshold;

    //Page size
    //Maximum area and Auto-detect both carry an empty size; the name role
    //distinguishes Auto-detect (device detection) from Maximum (full window)
    const QString selected_name = m_page_size_combo->itemData(
        m_page_size_combo->currentIndex(), PageSizeNameRole).toString();
    const QSizeF selected_area = m_page_size_combo->currentData().toSizeF();

    params.detect_page_size = (selected_name == QStringLiteral("auto-detect"));
    if (params.detect_page_size)
    {
        params.auto_page_size = false;
        params.scan_area = QSizeF();
    }
    else if (m_capabilities.supports_auto_page_size && selected_area.isEmpty())
    {
        params.auto_page_size = true;
        params.scan_area = QSizeF();
    }
    else
    {
        params.auto_page_size = false;
        params.scan_area = selected_area;
    }

    params.brightness = brightnessAdjustment();
    params.contrast = contrastAdjustment();

    //Depth only applies to color and gray scans
    const int depth = m_depth_combo->currentData().toInt();
    params.depth = (params.color_mode != QStringLiteral("BW") && depth > 0) ? depth : 0;

    return params;
}

void
ScanControlPanel::setScanParameters(const ScanParameters &params)
{
    QSignalBlocker depth_blocker(m_depth_combo);

    const int resolution_index = m_resolution_combo->findData(params.resolution);
    if (resolution_index >= 0)
        m_resolution_combo->setCurrentIndex(resolution_index);

    int color_index = m_color_mode_combo->findText(params.color_mode);
    if (color_index < 0 && params.color_mode == QStringLiteral("BW"))
        color_index = m_color_mode_combo->findText(QStringLiteral("Lineart"));
    if (color_index < 0 && params.color_mode == QStringLiteral("Lineart"))
        color_index = m_color_mode_combo->findText(QStringLiteral("BW"));
    if (color_index >= 0)
        m_color_mode_combo->setCurrentIndex(color_index);

    const int depth_index = params.depth > 0 ? m_depth_combo->findData(params.depth) : 0;
    m_depth_combo->setCurrentIndex(depth_index >= 0 ? depth_index : 0);

    if (m_capabilities.supports_auto_feed)
        m_adf_checkbox->setChecked(params.use_adf);
    else
        m_adf_checkbox->setChecked(false);

    if (m_capabilities.supports_duplex)
        m_duplex_checkbox->setChecked(params.use_duplex && m_adf_checkbox->isChecked());
    else
        m_duplex_checkbox->setChecked(false);

    m_skip_blank_checkbox->setChecked(params.skip_blank_pages && m_adf_checkbox->isChecked());

    int page_size_index = -1;
    if (params.detect_page_size)
        page_size_index = pageSizeIndex(QStringLiteral("auto-detect"));
    else if (params.auto_page_size)
        page_size_index = pageSizeIndex(QString());
    else
    {
        for (int i = 0; i < m_page_size_combo->count(); ++i)
        {
            if (m_page_size_combo->itemData(i).toSizeF() == params.scan_area)
            {
                page_size_index = i;
                break;
            }
        }
    }
    if (page_size_index >= 0)
        m_page_size_combo->setCurrentIndex(page_size_index);

    {
        QSignalBlocker brightness_blocker(m_brightness_slider);
        QSignalBlocker contrast_blocker(m_contrast_slider);
        m_brightness_slider->setValue(clampAdjustmentValue(params.brightness));
        m_contrast_slider->setValue(clampAdjustmentValue(params.contrast));
    }
    updateAdjustmentLabels();
}

void
ScanControlPanel::setSettingsDeviceName(const QString &device_name, const QString &description)
{
    if (m_settings_device_name == device_name
        && m_settings_device_description == description)
        return;

    m_settings_device_name = device_name;
    m_settings_device_description = description;
    loadAdjustmentSettings();
}

int
ScanControlPanel::brightnessAdjustment() const
{
    return m_brightness_slider ? m_brightness_slider->value() : 0;
}

int
ScanControlPanel::contrastAdjustment() const
{
    return m_contrast_slider ? m_contrast_slider->value() : 0;
}

void
ScanControlPanel::setScanControlsEnabled(bool enabled)
{
    m_resolution_combo->setEnabled(enabled);
    m_adf_checkbox->setEnabled(enabled && m_capabilities.supports_auto_feed);
    m_duplex_checkbox->setEnabled(enabled && m_capabilities.supports_duplex && m_adf_checkbox->isChecked());
    m_color_mode_combo->setEnabled(enabled);
    m_depth_combo->setEnabled(enabled);
    m_advanced_button->setEnabled(enabled);
    m_page_size_combo->setEnabled(enabled);
    if (m_brightness_slider) m_brightness_slider->setEnabled(enabled);
    if (m_contrast_slider) m_contrast_slider->setEnabled(enabled);
    if (m_adjustments_reset_button) m_adjustments_reset_button->setEnabled(enabled);

    if (m_crop_off_button) m_crop_off_button->setEnabled(enabled);
    if (m_crop_auto_button) m_crop_auto_button->setEnabled(enabled);
    if (m_crop_manual_button) m_crop_manual_button->setEnabled(enabled);
}

void
ScanControlPanel::setCropMode(CropMode mode)
{
    if (!m_crop_mode_group)
        return;

    QAbstractButton *b = m_crop_mode_group->button((int)mode);
    if (!b)
        return;

    QSignalBlocker blocker(m_crop_mode_group);
    b->setChecked(true);
}

ScanControlPanel::CropMode
ScanControlPanel::cropMode() const
{
    if (!m_crop_mode_group)
        return CropOff;

    const int id = m_crop_mode_group->checkedId();
    if (id == (int)CropAuto) return CropAuto;
    if (id == (int)CropManual) return CropManual;
    return CropOff;
}

void
ScanControlPanel::setAutoCropWarning(const QString &tooltip, bool enabled)
{
    if (!m_crop_auto_button)
        return;

    m_crop_auto_button->setProperty("qscanAutoWarn", enabled);
    m_auto_crop_warning_tooltip = enabled ? tooltip : QString();

    QString level_suffix;
    if (m_auto_crop_level_count > 0)
    {
        level_suffix = tr("Sensitivity %1/%2").arg(m_auto_crop_level + 1).arg(m_auto_crop_level_count);
    }

    QString effective_tooltip;
    if (enabled && !tooltip.isEmpty())
        effective_tooltip = QStringLiteral("%1\n%2").arg(tooltip, level_suffix);
    else
        effective_tooltip = tr("Auto-crop (click again to increase sensitivity, double-click for analysis)\n%1").arg(level_suffix);

    m_crop_auto_button->setToolTip(effective_tooltip);
    m_crop_auto_button->style()->unpolish(m_crop_auto_button);
    m_crop_auto_button->style()->polish(m_crop_auto_button);
    m_crop_auto_button->update();
}

void
ScanControlPanel::setAutoCropSensitivityLevel(int level, int level_count)
{
    m_auto_crop_level = qMax(0, level);
    m_auto_crop_level_count = qMax(1, level_count);

    const bool warn = m_crop_auto_button && m_crop_auto_button->property("qscanAutoWarn").toBool();
    setAutoCropWarning(m_auto_crop_warning_tooltip, warn);
}

void
ScanControlPanel::onAdvancedToggled()
{
    m_advanced_visible = !m_advanced_visible;
    m_advanced_widget->setVisible(m_advanced_visible);

    if (m_advanced_visible)
    {
        m_advanced_button->setText(tr("Advanced") + QStringLiteral(" ▲"));
    }
    else
    {
        m_advanced_button->setText(tr("Advanced") + QStringLiteral(" ▼"));
    }
}

void
ScanControlPanel::onPageSizeChanged(int index)
{
    if (index < 0)
        return;

    saveScanSettings();
}

void
ScanControlPanel::setupUi()
{
    QVBoxLayout *main_layout = new QVBoxLayout(this);
    main_layout->setContentsMargins(8, 8, 8, 8);
    main_layout->setSpacing(12);

    //=== Scan Settings Group ===
    m_scan_settings_group = new QGroupBox(tr("Scan Settings"));
    QVBoxLayout *scan_layout = new QVBoxLayout(m_scan_settings_group);

    QFormLayout *form_layout = new QFormLayout;
    form_layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    //Resolution
    m_resolution_combo = new QComboBox;
    connect(m_resolution_combo, SIGNAL(currentIndexChanged(int)),
            this, SLOT(onScanSettingChanged()));
    form_layout->addRow(tr("Resolution:"), m_resolution_combo);

    //Color Mode
    m_color_mode_combo = new QComboBox;
    connect(m_color_mode_combo, SIGNAL(currentIndexChanged(int)),
            this, SLOT(onScanSettingChanged()));
    form_layout->addRow(tr("Color Mode:"), m_color_mode_combo);

    //ADF checkbox
    m_adf_checkbox = new QCheckBox(tr("Scan from feeder (ADF)"));
    m_adf_checkbox->setVisible(false); //hidden until capabilities set
    connect(m_adf_checkbox, SIGNAL(toggled(bool)),
            this, SIGNAL(adfModeChanged(bool)));
    connect(m_adf_checkbox, SIGNAL(toggled(bool)),
            this, SLOT(onAdfToggled(bool)));
    connect(m_adf_checkbox, SIGNAL(toggled(bool)),
            this, SLOT(onScanSettingChanged()));
    form_layout->addRow("", m_adf_checkbox);

    //Duplex checkbox
    m_duplex_checkbox = new QCheckBox(tr("Duplex (both sides)"));
    m_duplex_checkbox->setVisible(false); //hidden until capabilities set
    m_duplex_checkbox->setEnabled(false);
    connect(m_duplex_checkbox, SIGNAL(toggled(bool)),
            this, SLOT(onScanSettingChanged()));
    form_layout->addRow("", m_duplex_checkbox);

    //Skip blank pages checkbox
    m_skip_blank_checkbox = new QCheckBox(tr("Skip blank pages"));
    m_skip_blank_checkbox->setVisible(false);
    m_skip_blank_checkbox->setToolTip(tr("Automatically discard blank pages (useful for duplex ADF)"));
    form_layout->addRow("", m_skip_blank_checkbox);

    scan_layout->addLayout(form_layout);

    //Advanced button
    m_advanced_button = new QPushButton(tr("Advanced") + QStringLiteral(" ▼"));
    m_advanced_button->setFlat(true);
    connect(m_advanced_button, SIGNAL(clicked()),
            this, SLOT(onAdvancedToggled()));
    scan_layout->addWidget(m_advanced_button);

    //Advanced settings (hidden by default)
    m_advanced_widget = new QWidget;
    QFormLayout *advanced_layout = new QFormLayout(m_advanced_widget);

    m_page_size_combo = new QComboBox;
    connect(m_page_size_combo, SIGNAL(currentIndexChanged(int)),
            this, SLOT(onPageSizeChanged(int)));
    advanced_layout->addRow(tr("Page Size:"), m_page_size_combo);

    //Depth
    m_depth_combo = new QComboBox;
    connect(m_depth_combo, SIGNAL(currentIndexChanged(int)),
            this, SLOT(onScanSettingChanged()));
    m_depth_label = new QLabel(tr("Bit depth:"));
    advanced_layout->addRow(m_depth_label, m_depth_combo);
    m_depth_label->setVisible(false);
    m_depth_combo->setVisible(false);

    m_brightness_slider = new QSlider(Qt::Horizontal);
    m_brightness_slider->setRange(-1000, 1000);
    m_brightness_slider->setSingleStep(25);
    m_brightness_slider->setPageStep(100);
    m_brightness_value_label = new QLabel(QStringLiteral("0"));
    m_brightness_value_label->setMinimumWidth(40);
    QWidget *brightness_row = new QWidget(m_advanced_widget);
    QHBoxLayout *brightness_layout = new QHBoxLayout(brightness_row);
    brightness_layout->setContentsMargins(0, 0, 0, 0);
    brightness_layout->addWidget(m_brightness_slider, 1);
    brightness_layout->addWidget(m_brightness_value_label, 0);
    advanced_layout->addRow(tr("Brightness:"), brightness_row);

    m_contrast_slider = new QSlider(Qt::Horizontal);
    m_contrast_slider->setRange(-1000, 1000);
    m_contrast_slider->setSingleStep(25);
    m_contrast_slider->setPageStep(100);
    m_contrast_value_label = new QLabel(QStringLiteral("0"));
    m_contrast_value_label->setMinimumWidth(40);
    QWidget *contrast_row = new QWidget(m_advanced_widget);
    QHBoxLayout *contrast_layout = new QHBoxLayout(contrast_row);
    contrast_layout->setContentsMargins(0, 0, 0, 0);
    contrast_layout->addWidget(m_contrast_slider, 1);
    contrast_layout->addWidget(m_contrast_value_label, 0);
    advanced_layout->addRow(tr("Contrast:"), contrast_row);

    m_adjustments_reset_button = new QPushButton(tr("Reset Image Adjustments"));
    connect(m_adjustments_reset_button, &QPushButton::clicked, this, [this]()
    {
        m_brightness_slider->setValue(0);
        m_contrast_slider->setValue(0);
    });
    advanced_layout->addRow(QString(), m_adjustments_reset_button);

    connect(m_brightness_slider, &QSlider::valueChanged, this, [this](int)
    {
        updateAdjustmentLabels();
        saveScanSettings();
        emit imageAdjustmentsChanged();
    });
    connect(m_contrast_slider, &QSlider::valueChanged, this, [this](int)
    {
        updateAdjustmentLabels();
        saveScanSettings();
        emit imageAdjustmentsChanged();
    });
    updateAdjustmentLabels();

    m_advanced_widget->setVisible(false);
    scan_layout->addWidget(m_advanced_widget);

    main_layout->addWidget(m_scan_settings_group);

    //=== Crop Group ===
    QGroupBox *crop_group = new QGroupBox(tr("Crop"));
    QVBoxLayout *crop_group_layout = new QVBoxLayout(crop_group);

    //Crop mode selector (compact segmented control)
    QWidget *crop_row = new QWidget;
    QHBoxLayout *crop_layout = new QHBoxLayout(crop_row);
    crop_layout->setContentsMargins(0, 0, 0, 0);
    crop_layout->setSpacing(0);

    const auto apply_crop_segment_sizing = [](QToolButton *button)
    {
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        const QFontMetrics fm(button->font());
        button->setMinimumWidth(fm.horizontalAdvance(button->text()) + 30);
    };

    m_crop_mode_group = new QButtonGroup(this);
    m_crop_mode_group->setExclusive(true);

    m_crop_off_button = new QToolButton;
    m_crop_off_button->setText(tr("Off"));
    m_crop_off_button->setCheckable(true);
    m_crop_off_button->setProperty("qscanCropSeg", true);
    m_crop_off_button->setProperty("qscanCropFirst", true);
    apply_crop_segment_sizing(m_crop_off_button);
    m_crop_mode_group->addButton(m_crop_off_button, (int)CropOff);
    crop_layout->addWidget(m_crop_off_button);

    m_crop_auto_button = new QToolButton;
    m_crop_auto_button->setText(tr("Auto"));
    m_crop_auto_button->setCheckable(true);
    m_crop_auto_button->setProperty("qscanCropSeg", true);
    apply_crop_segment_sizing(m_crop_auto_button);
    m_crop_mode_group->addButton(m_crop_auto_button, (int)CropAuto);
    crop_layout->addWidget(m_crop_auto_button);

    m_crop_manual_button = new QToolButton;
    m_crop_manual_button->setText(tr("Manual"));
    m_crop_manual_button->setCheckable(true);
    m_crop_manual_button->setProperty("qscanCropSeg", true);
    m_crop_manual_button->setProperty("qscanCropLast", true);
    apply_crop_segment_sizing(m_crop_manual_button);
    m_crop_mode_group->addButton(m_crop_manual_button, (int)CropManual);
    crop_layout->addWidget(m_crop_manual_button);

    m_crop_auto_button->setToolTip(tr("Auto-crop (click again to increase sensitivity, double-click for analysis)"));
    m_crop_auto_button->installEventFilter(this);
    connect(m_crop_auto_button, &QToolButton::pressed, this, [this]()
    {
        m_crop_auto_reclick_pending = (cropMode() == CropAuto);
    });
    connect(m_crop_auto_button, &QToolButton::clicked, this, [this]()
    {
        if (m_crop_auto_reclick_pending)
            emit nextCropRequested();
    });

    crop_row->setStyleSheet(
        "QToolButton[qscanCropSeg=\"true\"] {"
        "  border: 1px solid palette(mid);"
        "  padding: 4px 10px;"
        "  margin: 0px;"
        "}"
        "QToolButton[qscanCropFirst=\"true\"] {"
        "  border-top-left-radius: 4px;"
        "  border-bottom-left-radius: 4px;"
        "  border-right: 0px;"
        "}"
        "QToolButton[qscanCropLast=\"true\"] {"
        "  border-top-right-radius: 4px;"
        "  border-bottom-right-radius: 4px;"
        "  border-left: 0px;"
        "}"
        "QToolButton[qscanCropSeg=\"true\"]:checked {"
        "  background-color: palette(highlight);"
        "  color: palette(highlighted-text);"
        "}"
        "QToolButton[qscanAutoWarn=\"true\"] {"
        "  border: 2px solid palette(highlight);"
        "  font-weight: bold;"
        "}"
    );

    connect(m_crop_mode_group, &QButtonGroup::idClicked, this, [this](int id)
    {
        if (id == (int)CropAuto && m_crop_auto_reclick_pending)
            return;
        emit cropModeChanged(id);
    });

    //Default selection
    m_crop_off_button->setChecked(true);
    setAutoCropWarning(QString(), false);

    crop_group_layout->addWidget(crop_row);

    main_layout->addWidget(crop_group);

    //=== Image Processing Group ===
    m_image_processing_group = new QGroupBox(tr("Image Processing"));
    QVBoxLayout *processing_layout = new QVBoxLayout(m_image_processing_group);

    //Rotation buttons
    QHBoxLayout *rotate_layout = new QHBoxLayout;
    m_rotate_left_button = new QPushButton(QStringLiteral("↺ ") + tr("Rotate Left"));
    m_rotate_right_button = new QPushButton(QStringLiteral("↻ ") + tr("Rotate Right"));
    connect(m_rotate_left_button, SIGNAL(clicked()),
            this, SIGNAL(rotateLeftRequested()));
    connect(m_rotate_right_button, SIGNAL(clicked()),
            this, SIGNAL(rotateRightRequested()));
    rotate_layout->addWidget(m_rotate_left_button);
    rotate_layout->addWidget(m_rotate_right_button);
    processing_layout->addLayout(rotate_layout);

    main_layout->addWidget(m_image_processing_group);

    //Add stretch to push everything to the top
    main_layout->addStretch();

    //Set minimum width
    setMinimumWidth(220);
}

void
ScanControlPanel::populateResolutions()
{
    m_resolution_combo->clear();

    if (m_capabilities.supported_resolutions.isEmpty())
    {
        //Default resolutions
        m_resolution_combo->addItem("75 DPI", 75);
        m_resolution_combo->addItem("150 DPI", 150);
        m_resolution_combo->addItem("300 DPI", 300);
        m_resolution_combo->addItem("600 DPI", 600);
        m_resolution_combo->setCurrentIndex(2); //300 DPI
    }
    else
    {
        foreach (int dpi, m_capabilities.supported_resolutions)
        {
            m_resolution_combo->addItem(QString("%1 DPI").arg(dpi), dpi);
            if (dpi == 300)
            {
                m_resolution_combo->setCurrentIndex(m_resolution_combo->count() - 1);
            }
        }
    }
}

void
ScanControlPanel::populateColorModes()
{
    m_color_mode_combo->clear();

    if (m_capabilities.supported_color_modes.isEmpty())
    {
        m_color_mode_combo->addItem("Color");
        m_color_mode_combo->addItem("Gray");
        m_color_mode_combo->addItem("BW");
    }
    else
    {
        foreach (const QString &mode, m_capabilities.supported_color_modes)
        {
            m_color_mode_combo->addItem(mode);
        }
    }

    //Default to Color
    int color_index = m_color_mode_combo->findText("Color");
    if (color_index >= 0)
    {
        m_color_mode_combo->setCurrentIndex(color_index);
    }
}

void
ScanControlPanel::populateDepths()
{
    m_depth_combo->clear();
    m_depth_combo->addItem(tr("Device default"), 0);
    foreach (int depth, m_capabilities.supported_depths)
        m_depth_combo->addItem(tr("%1 bit").arg(depth), depth);
}

void
ScanControlPanel::updateDepthVisibility()
{
    const bool show_depth = m_capabilities.supported_depths.size() > 1
        && m_color_mode_combo->currentText() != QStringLiteral("BW");
    m_depth_label->setVisible(show_depth);
    m_depth_combo->setVisible(show_depth);
}

void
ScanControlPanel::populatePageSizes()
{
    m_page_size_combo->clear();

    //Auto-detect: device reports the sheet size (ADF with ald + swcrop).
    //Shown disabled on devices that cannot detect.
    //: Page size option; a short form like "Auto" is also acceptable.
    m_page_size_combo->addItem(tr("Auto-detect"), QSizeF(0, 0));
    m_page_size_combo->setItemData(m_page_size_combo->count() - 1,
                                   QStringLiteral("auto-detect"), PageSizeNameRole);
    if (!m_capabilities.supports_page_size_detection)
    {
        QStandardItemModel *model = qobject_cast<QStandardItemModel *>(m_page_size_combo->model());
        QStandardItem *item = model ? model->item(m_page_size_combo->count() - 1) : nullptr;
        if (item)
            item->setEnabled(false);
    }

    //Populate manual sizes from the shared scan-domain catalog
    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    const bool show_non_iso = settings && settings->variant("ui.page_sizes.show_non_iso", false).toBool();
    const QList<DocumentSizePreset> &presets = documentSizePresets();
    for (const auto &preset : presets)
    {
        if (!preset.iso_216 && !show_non_iso)
            continue;

        m_page_size_combo->addItem(documentSizeDisplayText(preset.paper_name, preset.mm_size), preset.mm_size);
        m_page_size_combo->setItemData(m_page_size_combo->count() - 1,
                                       preset.paper_name, PageSizeNameRole);
    }

    //Maximum area last: a rarely-wanted full window, 5.5 m on long-document ADFs
    if (m_capabilities.supports_auto_page_size)
    {
        m_page_size_combo->addItem(tr("Maximum area"), QSizeF(0, 0));
        m_page_size_combo->setItemData(m_page_size_combo->count() - 1,
                                       QString(), PageSizeNameRole);
    }
}

void
ScanControlPanel::restorePageSizeSelection()
{
    QString selected_name;
    bool have_selected = false;

    const QVariant saved = deviceSetting("scanner_scan", "page_size");
    if (saved.isValid())
    {
        selected_name = saved.toString();
        have_selected = true;
    }

    int index = have_selected ? pageSizeIndex(selected_name) : -1;

    if (index < 0)
        index = pageSizeIndex(QStringLiteral("A4"));

    if (index < 0)
        index = 0;

    m_page_size_combo->setCurrentIndex(index);
}

int
ScanControlPanel::pageSizeIndex(const QString &paper_name) const
{
    for (int i = 0; i < m_page_size_combo->count(); ++i)
    {
        if (m_page_size_combo->itemData(i, PageSizeNameRole).toString() == paper_name)
            return i;
    }

    return -1;
}

void
ScanControlPanel::loadAdjustmentSettings()
{
    const int brightness = clampAdjustmentValue(deviceSetting("scanner_scan", "brightness", 0).toInt());
    const int contrast = clampAdjustmentValue(deviceSetting("scanner_scan", "contrast", 0).toInt());

    {
        QSignalBlocker brightness_blocker(m_brightness_slider);
        QSignalBlocker contrast_blocker(m_contrast_slider);
        m_brightness_slider->setValue(brightness);
        m_contrast_slider->setValue(contrast);
    }

    updateAdjustmentLabels();
}

void
ScanControlPanel::restoreScanSettings()
{
    if (m_settings_device_name.trimmed().isEmpty())
        return;

    const int saved_dpi = deviceSetting("scanner_scan", "resolution").toInt();
    const int res_index = m_resolution_combo->findData(saved_dpi);
    if (res_index >= 0)
        m_resolution_combo->setCurrentIndex(res_index);

    const QString saved_color = deviceSetting("scanner_scan", "color_mode").toString();
    const int color_index = m_color_mode_combo->findText(saved_color);
    if (color_index >= 0)
        m_color_mode_combo->setCurrentIndex(color_index);

    if (m_capabilities.supports_auto_feed)
        m_adf_checkbox->setChecked(deviceSetting("scanner_scan", "adf", false).toBool());

    if (m_capabilities.supports_duplex)
        m_duplex_checkbox->setChecked(deviceSetting("scanner_scan", "duplex", false).toBool());

    if (m_capabilities.supported_depths.size() > 1)
    {
        const int saved_depth = deviceSetting("scanner_scan", "depth", 0).toInt();
        const int depth_index = saved_depth > 0 ? m_depth_combo->findData(saved_depth) : -1;
        m_depth_combo->setCurrentIndex(depth_index >= 0 ? depth_index : 0);
    }
}

void
ScanControlPanel::saveScanSettings() const
{
    setDeviceSetting("scanner_scan", "resolution", m_resolution_combo->currentData().toInt());
    setDeviceSetting("scanner_scan", "color_mode", m_color_mode_combo->currentText());
    setDeviceSetting("scanner_scan", "adf", m_adf_checkbox->isChecked());
    setDeviceSetting("scanner_scan", "duplex", m_duplex_checkbox->isChecked());
    setDeviceSetting("scanner_scan", "depth", m_depth_combo->currentData().toInt());
    setDeviceSetting("scanner_scan", "page_size", m_page_size_combo->itemData(
        m_page_size_combo->currentIndex(), PageSizeNameRole).toString());
    setDeviceSetting("scanner_scan", "brightness", brightnessAdjustment());
    setDeviceSetting("scanner_scan", "contrast", contrastAdjustment());

    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    if (settings)
        settings->save();
}

void
ScanControlPanel::setDeviceSetting(const char *group, const char *name, const QVariant &value) const
{
    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    if (!settings)
        return;

    const QString key = deviceSettingsKey(m_settings_device_name, m_settings_device_description, group, name);
    if (key.isEmpty())
        return;

    settings->setVariant(key, value);
}

void
ScanControlPanel::onScanSettingChanged()
{
    updateDepthVisibility();
    saveScanSettings();
}

QVariant
ScanControlPanel::deviceSetting(const char *group, const char *name, const QVariant &default_value) const
{
    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    if (!settings)
        return default_value;

    QVariant value = settings->variant(deviceSettingsKey(m_settings_device_name, m_settings_device_description, group, name));
    if (!value.isValid())
        value = settings->variant(legacyDeviceSettingsKey(m_settings_device_name, group, name));

    return value.isValid() ? value : default_value;
}

void
ScanControlPanel::updateAdjustmentLabels()
{
    if (m_brightness_value_label)
        m_brightness_value_label->setText(QString::number(brightnessAdjustment()));
    if (m_contrast_value_label)
        m_contrast_value_label->setText(QString::number(contrastAdjustment()));
}
