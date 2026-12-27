/****************************************************************************
**
** Copyright (C) 2026 Philip Seeger (p@c0xc.net)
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

#include <QDialogButtonBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "core/profilesettings.hpp"
#include "document/documentexporter.hpp"
#include "gui/settingswindow.hpp"

SettingsWindow::SettingsWindow(QWidget *parent)
             : QDialog(parent),
               m_lossless_available(DocumentExporter::supportsLosslessPdfExport())
{
    setupUi();
}

void
SettingsWindow::setupUi()
{
    setWindowTitle(tr("Settings"));
    QVBoxLayout *main_layout = new QVBoxLayout(this);

    QGroupBox *pdf_group = new QGroupBox(tr("PDF Export"), this);
    QVBoxLayout *pdf_layout = new QVBoxLayout(pdf_group);
    main_layout->addWidget(pdf_group);

    QLabel *compression_label = new QLabel(tr("PDF compression:"), pdf_group);
    pdf_layout->addWidget(compression_label);

    m_controls.jpeg_radio = new QRadioButton(tr("JPEG compression"), pdf_group);
    pdf_layout->addWidget(m_controls.jpeg_radio);

    QWidget *quality_row = new QWidget(pdf_group);
    quality_row->setVisible(DocumentExporter::supportsPdfJpegQuality());
    QHBoxLayout *quality_layout = new QHBoxLayout(quality_row);
    quality_layout->setContentsMargins(24, 0, 0, 0);
    m_controls.quality_label = new QLabel(tr("JPEG quality:"), quality_row);
    m_controls.quality_spin = new QSpinBox(quality_row);
    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    m_controls.quality_spin->setRange(
        DocumentExporter::jpegQualityMin(), DocumentExporter::jpegQualityMax());
    m_controls.quality_spin->setValue(settings
        ? settings->variant("ui.pdf_jpeg_quality",
              DocumentExporter::jpegQualityDefault()).toInt()
        : DocumentExporter::jpegQualityDefault());
    quality_layout->addWidget(m_controls.quality_label);
    quality_layout->addWidget(m_controls.quality_spin);
    quality_layout->addStretch();
    pdf_layout->addWidget(quality_row);

    m_controls.lossless_radio = new QRadioButton(tr("Lossless compression"), pdf_group);
    m_controls.lossless_radio->setEnabled(m_lossless_available);
    pdf_layout->addWidget(m_controls.lossless_radio);

    if (!m_lossless_available)
    {
        QWidget *unavailable_row = new QWidget(pdf_group);
        QHBoxLayout *unavailable_layout = new QHBoxLayout(unavailable_row);
        unavailable_layout->setContentsMargins(24, 0, 0, 0);
        QLabel *unavailable_label = new QLabel(
            tr("Lossless compression unavailable."), unavailable_row);
        unavailable_layout->addWidget(unavailable_label);
        unavailable_layout->addStretch();
        pdf_layout->addWidget(unavailable_row);
    }

    if (settings && settings->variant("ui.pdf_lossless", false).toBool()
        && m_lossless_available)
        m_controls.lossless_radio->setChecked(true);
    else
        m_controls.jpeg_radio->setChecked(true);

    connect(m_controls.jpeg_radio, &QRadioButton::toggled, this,
            [this](bool) { updatePdfControls(); });
    connect(m_controls.lossless_radio, &QRadioButton::toggled, this,
            [this](bool) { updatePdfControls(); });
    updatePdfControls();

    QDialogButtonBox *button_box = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QPushButton *restore_button = button_box->addButton(
        QDialogButtonBox::RestoreDefaults);
    restore_button->setText(tr("Restore Defaults"));
    main_layout->addWidget(button_box);

    connect(restore_button, &QPushButton::clicked, this,
            [this]() { restorePdfDefaults(); });
    connect(button_box, &QDialogButtonBox::accepted, this,
            [this]() { saveAndAccept(); });
    connect(button_box, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void
SettingsWindow::updatePdfControls()
{
    const bool use_lossless = m_controls.lossless_radio->isChecked();
    const bool quality_enabled = DocumentExporter::supportsPdfJpegQuality()
        && !use_lossless;
    m_controls.quality_label->setEnabled(quality_enabled);
    m_controls.quality_spin->setEnabled(quality_enabled);
}

void
SettingsWindow::restorePdfDefaults()
{
    m_controls.jpeg_radio->setChecked(true);
    if (DocumentExporter::supportsPdfJpegQuality())
        m_controls.quality_spin->setValue(DocumentExporter::jpegQualityDefault());
    updatePdfControls();
}

void
SettingsWindow::saveAndAccept()
{
    ProfileSettings *settings = ProfileSettings::useDefaultProfile();
    if (settings)
    {
        if (m_lossless_available)
            settings->setVariant("ui.pdf_lossless",
                m_controls.lossless_radio->isChecked());
        if (DocumentExporter::supportsPdfJpegQuality())
            settings->setVariant("ui.pdf_jpeg_quality",
                m_controls.quality_spin->value());
        if (!settings->save())
        {
            QMessageBox::warning(this, tr("Settings"), tr("Failed to save settings."));
            return;
        }
    }
    accept();
}
