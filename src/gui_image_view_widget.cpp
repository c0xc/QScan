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
** along with QScan.  If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/

//#include <QCheckBox>
#include <QColorSpace>
#include <QCoreApplication>
#include <QFont>
#include <QFormLayout>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "gui/imageviewwidget.hpp"
#include "processing/page_renderer.hpp"

class ImageCanvas : public QGraphicsView
{
public:

    explicit
    ImageCanvas(QWidget *parent)
             : QGraphicsView(parent),
               m_scene(new QGraphicsScene(this)),
               m_item(nullptr)
    {
        setScene(m_scene);
        setDragMode(QGraphicsView::ScrollHandDrag);
        setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
        setRenderHint(QPainter::Antialiasing);
        setRenderHint(QPainter::SmoothPixmapTransform);
        setBackgroundBrush(palette().color(QPalette::Mid));
    }

    void
    setImage(const QImage &image)
    {
        m_item = nullptr;
        m_scene->clear();
        if (image.isNull())
            return;
        m_item = m_scene->addPixmap(QPixmap::fromImage(image));
        m_scene->setSceneRect(m_scene->itemsBoundingRect());
        fitImage();
    }

protected:

    void
    resizeEvent(QResizeEvent *event) override
    {
        QGraphicsView::resizeEvent(event);
        fitImage();
    }

    void
    wheelEvent(QWheelEvent *event) override
    {
        if (!m_item || !event)
        {
            QGraphicsView::wheelEvent(event);
            return;
        }
        const double factor = event->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15;
        scale(factor, factor);
        event->accept();
    }

private:

    void
    fitImage()
    {
        if (m_item && !m_scene->sceneRect().isEmpty())
            fitInView(m_scene->sceneRect(), Qt::KeepAspectRatio);
    }

    QGraphicsScene *m_scene;
    QGraphicsPixmapItem *m_item;

};

QString
imageDecodeErrorText(ScanImage::DecodeStatus status, const QString &path)
{
    switch (status)
    {
    case ScanImage::DecodeStatus::OpenFailed:
        return QCoreApplication::translate("ImageImport", "Failed to open image file: %1").arg(path);
    case ScanImage::DecodeStatus::UnsupportedFormat:
        return QCoreApplication::translate("ImageImport", "Unsupported image format: %1").arg(path);
    case ScanImage::DecodeStatus::ReadFailed:
        return QCoreApplication::translate("ImageImport", "Failed to read image data: %1").arg(path);
    case ScanImage::DecodeStatus::Ok:
        break;
    }
    return QCoreApplication::translate("ImageImport", "Failed to import image: %1").arg(path);
}

QString
imageColorProfileText(const ScanImage &image)
{
    if (!image.hasIccProfile())
        return QString();

    const QColorSpace space = image.colorSpace();
    QString name;
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
    if (space.isValid())
        name = space.description();
#endif
    const int bytes = image.iccProfile().size();
    if (!name.isEmpty())
        return QCoreApplication::translate("ImageImport", "%1 (embedded, %2 bytes)")
            .arg(name).arg(bytes);
    if (space.isValid())
        return QCoreApplication::translate("ImageImport", "Embedded color profile (%1 bytes)")
            .arg(bytes);
    return QCoreApplication::translate("ImageImport",
        "Embedded color profile, not recognized (%1 bytes)").arg(bytes);
}

ImageViewWidget::ImageViewWidget(const ScanImage &image,
                                 const QString &title,
                                 QWidget *parent)
              : QWidget(parent),
                m_image(image),
                m_view(nullptr),
                //m_color_managed(nullptr),
                m_action_button(nullptr)
{
    QHBoxLayout *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    m_view = new ImageCanvas(this);
    m_view->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    layout->addWidget(m_view, 1);

    QWidget *details_panel = new QWidget(this);
    details_panel->setMinimumWidth(240);
    details_panel->setMaximumWidth(320);
    QVBoxLayout *details_layout = new QVBoxLayout(details_panel);
    details_layout->setContentsMargins(8, 8, 8, 8);

    QLabel *title_label = new QLabel(title, details_panel);
    QFont title_font = title_label->font();
    title_font.setBold(true);
    title_label->setFont(title_font);
    title_label->setWordWrap(true);
    details_layout->addWidget(title_label);

    QFormLayout *form = new QFormLayout;
    form->addRow(tr("Pixels"), new QLabel(tr("%1 x %2 px")
        .arg(m_image.width()).arg(m_image.height()), details_panel));
    form->addRow(tr("Color"), new QLabel(m_image.isGrayscale()
        ? tr("Grayscale") : tr("RGB"), details_panel));
    form->addRow(tr("Bit depth"), new QLabel(tr("%1 bits/channel, %2 bits/pixel")
        .arg(m_image.bitsPerSample()).arg(m_image.depth()), details_panel));
    if (m_image.resolutionDpi() > 0)
    {
        form->addRow(tr("Resolution"), new QLabel(tr("%1 dpi")
            .arg(m_image.resolutionDpi()), details_panel));
        const double mm_w = m_image.width() * 25.4 / m_image.resolutionDpi();
        const double mm_h = m_image.height() * 25.4 / m_image.resolutionDpi();
        form->addRow(tr("Size"), new QLabel(tr("%1 x %2 mm")
            .arg(mm_w, 0, 'f', 1).arg(mm_h, 0, 'f', 1), details_panel));
    }
    const QString profile = imageColorProfileText(m_image);
    if (!profile.isEmpty())
    {
        QLabel *profile_label = new QLabel(profile, details_panel);
        profile_label->setWordWrap(true);
        form->addRow(tr("Profile"), profile_label);
    }
    details_layout->addLayout(form);

    /*
    if (m_image.colorSpace().isValid())
    {
        m_color_managed = new QCheckBox(tr("Convert to sRGB for display"), details_panel);
        m_color_managed->setChecked(true);
        connect(m_color_managed, &QCheckBox::toggled, this, [this](bool)
        {
            updateDisplay();
        });
        details_layout->addWidget(m_color_managed);
    }
    */

    m_action_button = new QPushButton(details_panel);
    m_action_button->setVisible(false);
    connect(m_action_button, &QPushButton::clicked, this, [this]()
    {
        m_action_button->setEnabled(false);
        emit actionRequested();
    });
    details_layout->addWidget(m_action_button);

    details_layout->addStretch(1);
    layout->addWidget(details_panel);
    updateDisplay();
}

void
ImageViewWidget::setActionText(const QString &text)
{
    m_action_button->setText(text);
    m_action_button->setVisible(!text.isEmpty());
}

void
ImageViewWidget::updateDisplay()
{
    QImage display = PageRenderer::displayImage(m_image);
    /*
    if (m_color_managed && m_color_managed->isChecked())
    {
        const QColorSpace space = display.colorSpace();
        if (space.isValid() && space != QColorSpace(QColorSpace::SRgb))
        {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            const QImage converted = display.convertedToColorSpace(QColorSpace(QColorSpace::SRgb));
            if (!converted.isNull())
                display = converted;
#endif
        }
    }
    */
    static_cast<ImageCanvas *>(m_view)->setImage(display);
}
