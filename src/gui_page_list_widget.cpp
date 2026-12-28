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

#include <QAbstractItemModel>
#include <QAction>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDrag>
#include <QDropEvent>
#include <QEvent>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QScopedPointer>
#include <QSignalBlocker>
#include <QShortcut>
#include <QTemporaryDir>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

#include "core/profilesettings.hpp"
#include "document/documentexporter.hpp"
#include "document/pdf_importer.hpp"
#include "gui/imageviewwidget.hpp"
#include "gui/pagelistwidget.hpp"
#include "scan/document_size.hpp"

namespace {

//Private mime marker on our own drags: distinguishes a page reorder from an
//outside file drop without relying on QDropEvent::source(), which can be null
static const QString PAGE_DRAG_MIME = QStringLiteral("application/x-qscan-pages");

//comma-separated page ids for the mime marker
static QByteArray
dragIdsBytes(const QList<quint64> &ids)
{
    QByteArray data;
    for (int i = 0; i < ids.size(); ++i)
    {
        if (i > 0)
            data += ',';
        data += QByteArray::number(ids.at(i));
    }
    return data;
}

//ids parsed from the marker payload
static QList<quint64>
dragIdsFromBytes(const QByteArray &data)
{
    QList<quint64> ids;
    const QList<QByteArray> parts = data.split(',');
    for (const QByteArray &part : parts)
    {
        bool ok = false;
        const quint64 id = part.toULongLong(&ok);
        if (ok)
            ids << id;
    }
    return ids;
}

//Drag mime data for page thumbnails
//Advertises text/uri-list; page files are written only when a receiver asks
class PageDragMimeData : public QMimeData
{
public:

    PageDragMimeData(PageListWidget *owner,
                     const QList<quint64> &ids,
                     const QMimeData *item_model_data);

    QStringList
    formats() const override;

    bool
    hasFormat(const QString &mime_type) const override;

protected:

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QVariant
    retrieveData(const QString &mime_type, QMetaType type) const override;
#else
    QVariant
    retrieveData(const QString &mime_type, QVariant::Type type) const override;
#endif

private:

    //Runs the export once; later calls reuse the result
    void
    ensureFilesWritten() const;

    PageListWidget *m_owner;
    QList<quint64> m_ids;
    mutable bool m_files_written;
    mutable bool m_files_ok;
};

//List widget whose drags carry exported page files to file managers
class PageDragListWidget : public QListWidget
{
public:

    //eager: write drag files at drag start instead of on request
    PageDragListWidget(PageListWidget *owner, bool eager)
                      : m_owner(owner),
                        m_eager(eager),
                        m_drop_row(-1) {}

    //row a dropped page belongs before, count() at the end
    //One split rule feeds the drawn bar and the drop alike
    int
    insertionRow(const QPoint &pos) const
    {
        QListWidgetItem *item = itemAt(pos);
        if (!item)
        {
            //TopToBottom flow wraps items into column bands; the margin
            //right of an item is still that band. Find the band by y
            for (int r = 0; r < count(); ++r)
            {
                const QRect rect = visualItemRect(this->item(r));
                if (rect.isNull())
                    continue;
                if (pos.y() <= rect.bottom())
                {
                    item = this->item(r);
                    break;
                }
            }
        }
        if (!item)
            return count();

        const int row = this->row(item);
        const QRect rect = visualItemRect(item);
        return (pos.y() < rect.center().y()) ? row : row + 1;
    }

    //draws the bar at row, -1 hides it
    void
    showDropRow(int row)
    {
        if (m_drop_row == row)
            return;
        m_drop_row = row;
        viewport()->update();
    }

protected:

    void
    startDrag(Qt::DropActions supported_actions) override;

    void
    keyPressEvent(QKeyEvent *event) override;

    //Draws the drop bar; the style's primitive is unreliable across themes
    void
    paintEvent(QPaintEvent *event) override
    {
        QListWidget::paintEvent(event);
        if (m_drop_row < 0 || count() <= 0)
            return;

        const int last = count() - 1;
        int y = (m_drop_row < count())
            ? visualItemRect(item(m_drop_row)).top()
            : visualItemRect(item(last)).bottom() + 1;
        y = qBound(0, y, viewport()->height() - 1);

        QPainter painter(viewport());
        painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
        painter.drawLine(0, y, viewport()->width(), y);
    }

private:

    PageListWidget *m_owner;
    bool m_eager;
    int m_drop_row;
};

}

QString
exportErrorMessage(const DocumentExporter::Error &error)
{
    QString text;
    switch (error.cause)
    {
        case DocumentExporter::Error::Cause::None:
            text = QObject::tr("Unknown export error.");
            break;
        case DocumentExporter::Error::Cause::WrongMode:
            text = QObject::tr("Export mode does not match.");
            break;
        case DocumentExporter::Error::Cause::EmptyOutputPath:
            text = QObject::tr("Output path is empty.");
            break;
        case DocumentExporter::Error::Cause::EmptyImageFormat:
            text = QObject::tr("Image format is empty.");
            break;
        case DocumentExporter::Error::Cause::UnsupportedFormat:
            text = QObject::tr("Unsupported export format.");
            break;
        case DocumentExporter::Error::Cause::PageOutOfRange:
            text = QObject::tr("Page does not exist.");
            break;
        case DocumentExporter::Error::Cause::NoPages:
            text = QObject::tr("No pages to export.");
            break;
        case DocumentExporter::Error::Cause::NoImageData:
            text = error.page_index >= 0
                ? QObject::tr("Page %1 has no image data.").arg(error.page_index + 1)
                : QObject::tr("No image data.");
            break;
        case DocumentExporter::Error::Cause::UnsupportedPageLayout:
            text = QObject::tr("Page %1 uses an unsupported image format.")
                .arg(error.page_index + 1);
            break;
        case DocumentExporter::Error::Cause::OutputDirectoryMissing:
            text = QObject::tr("Output directory does not exist.");
            break;
        case DocumentExporter::Error::Cause::TemporaryFileFailed:
            text = QObject::tr("Could not create temporary file.");
            break;
        case DocumentExporter::Error::Cause::TemporaryDirUnavailable:
            text = QObject::tr("Temporary export directory is unavailable.");
            break;
        case DocumentExporter::Error::Cause::OutputOpenFailed:
            text = QObject::tr("Could not open output file.");
            break;
        case DocumentExporter::Error::Cause::OutputWriteFailed:
            text = QObject::tr("Could not write output file.");
            break;
        case DocumentExporter::Error::Cause::EncoderCreateFailed:
            text = QObject::tr("Could not start image encoding.");
            break;
        case DocumentExporter::Error::Cause::EncodeFailed:
            text = QObject::tr("Could not encode image.");
            break;
        case DocumentExporter::Error::Cause::FormatUnavailable:
            text = QObject::tr("Export format is unavailable.");
            break;
        case DocumentExporter::Error::Cause::LosslessPdfUnavailable:
            text = QObject::tr("Lossless PDF compression is unavailable.");
            break;
        case DocumentExporter::Error::Cause::PdfJpegUnavailable:
            text = QObject::tr("JPEG compression for PDF is not available.");
            break;
        case DocumentExporter::Error::Cause::QpdfFailed:
            text = QObject::tr("Creation of PDF failed.");
            break;
    }

    const QString detail = error.detail.trimmed();
    if (!detail.isEmpty())
        text += QStringLiteral("\n") + detail;
    return text;
}

QString
pdfImportErrorMessage(const PdfImporter::Error &error)
{
    switch (error.cause)
    {
        case PdfImporter::Error::Cause::None:
            return QObject::tr("Unknown PDF import error.");
        case PdfImporter::Error::Cause::Unavailable:
            return QObject::tr("PDF import is unavailable.");
        case PdfImporter::Error::Cause::InvalidDpi:
            return QObject::tr("Invalid DPI resolution.");
        case PdfImporter::Error::Cause::OpenFailed:
            return QObject::tr("Could not open PDF.");
        case PdfImporter::Error::Cause::NoPages:
            return QObject::tr("PDF has no pages.");
        case PdfImporter::Error::Cause::RenderFailed:
            return error.page_index >= 0
                ? QObject::tr("Could not render page %1.").arg(error.page_index + 1)
                : QObject::tr("Could not render PDF.");
    }
    return QObject::tr("Unknown PDF import error.");
}

PageListWidget::PageListWidget(Document *doc, QWidget *parent)
              : QWidget(parent),
                m_document(doc),
                m_ignore_document_reorder(false),
                m_ignore_list_rows_moved(false)
{
    setupUi();

    m_list->installEventFilter(this);
    m_list->viewport()->installEventFilter(this);

    //Connect document signals
    if (m_document)
    {
        connect(m_document, SIGNAL(pageAdded(int)),
                this, SLOT(onDocumentPageAdded(int)));
        connect(m_document, SIGNAL(pageRemoved(int)),
                this, SLOT(onDocumentPageRemoved(int)));
        connect(m_document, SIGNAL(pageModified(int)),
            this, SLOT(onDocumentPageModified(int)));
        connect(m_document, SIGNAL(pagesReordered()),
                this, SLOT(onDocumentPagesReordered()));
    }
}

QPoint
PageListWidget::viewportDropPos(QObject *obj, const QDropEvent *drop)
{
    QPoint raw;
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    raw = drop->position().toPoint();
#else
    raw = drop->pos();
#endif
    if (obj != m_list->viewport())
        raw = m_list->viewport()->mapFrom(static_cast<QWidget *>(obj), raw);
    return raw;
}

bool
PageListWidget::eventFilter(QObject *obj, QEvent *event)
{
    if (obj != m_list && obj != m_list->viewport())
        return QWidget::eventFilter(obj, event);

    if (event->type() == QEvent::ContextMenu)
    {
        QContextMenuEvent *context_event = static_cast<QContextMenuEvent*>(event);
        const QPoint viewport_pos = (obj == m_list)
            ? m_list->viewport()->mapFrom(m_list, context_event->pos())
            : context_event->pos();
        onListContextMenuRequested(viewport_pos);
        context_event->accept();
        return true;
    }

    if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove)
    {
        QDropEvent *drop = static_cast<QDropEvent*>(event);
        const QPoint pos = viewportDropPos(obj, drop);

        PageDragListWidget *list = static_cast<PageDragListWidget *>(m_list);

        //We own the bar and the landing row; the view's machinery shows
        //nothing here and answers to its own refusal rules
        if (isPageDrag(drop->mimeData()))
        {
            list->showDropRow(list->insertionRow(pos));
            drop->acceptProposedAction();
            return true;
        }

        if (drop->mimeData() && drop->mimeData()->hasUrls())
        {
            list->showDropRow(list->insertionRow(pos));
            drop->acceptProposedAction();
            return true;
        }

        return QWidget::eventFilter(obj, event);
    }

    if (event->type() == QEvent::DragLeave)
    {
        PageDragListWidget *list = static_cast<PageDragListWidget *>(m_list);
        list->showDropRow(-1);
        return QWidget::eventFilter(obj, event);
    }

    if (event->type() == QEvent::Drop)
    {
        QDropEvent *drop = static_cast<QDropEvent*>(event);

        //A page drag is ours even when its row no longer resolves, so it must
        //not reach the pdf importer, which would judge our exported files by suffix
        if (isPageDrag(drop->mimeData()))
        {
            const QPoint pos = viewportDropPos(obj, drop);
            quint64 anchor_id = 0;
            const QList<int> rows = draggedPageIndices(drop->mimeData(), &anchor_id);
            if (tryHandleInternalPageDrop(pos, rows, anchor_id))
                drop->acceptProposedAction();
            return true;
        }

        if (!drop->mimeData() || !drop->mimeData()->hasUrls())
            return QWidget::eventFilter(obj, event);

        const QPoint pos = viewportDropPos(obj, drop);

        const bool handled = tryImportDroppedFiles(drop->mimeData()->urls(), pos);
        if (handled)
            drop->acceptProposedAction();
        return handled;
    }

    return QWidget::eventFilter(obj, event);
}

bool
PageListWidget::tryHandleInternalPageDrop(const QPoint &pos, const QList<int> &rows,
                                          quint64 anchor_id)
{
    if (!m_document || rows.isEmpty())
        return false;

    //The bar and the drop share one row rule; clear the bar when the drag ends
    PageDragListWidget *view = static_cast<PageDragListWidget *>(m_list);
    view->showDropRow(-1);

    QList<int> sorted = rows;
    std::sort(sorted.begin(), sorted.end());

    //Ids outlive the move, rows do not
    const QList<quint64> ids = pageIds(sorted);

    m_document->movePages(sorted, view->insertionRow(pos));

    //The moved block stays selected
    const QList<int> moved_rows = pageRowsForIds(ids);

    int current = moved_rows.isEmpty() ? -1 : moved_rows.first();
    const int anchor = m_document->pageIndexForId(anchor_id);
    if (anchor >= 0)
        current = anchor;

    {
        QSignalBlocker blocker(m_list);
        m_list->clearSelection();
        for (int row : moved_rows)
        {
            QListWidgetItem *item = m_list->item(row);
            if (item)
                item->setSelected(true);
        }
        m_list->setCurrentRow(current);
        if (QListWidgetItem *item = m_list->item(current))
            m_list->scrollToItem(item);
    }

    if (current >= 0)
        emit pageSelected(current);
    return true;
}

bool
PageListWidget::tryImportDroppedFiles(const QList<QUrl> &urls, const QPoint &pos)
{
    if (!m_document)
        return false;

    for (const QUrl &url : urls)
    {
        if (!url.isLocalFile())
        {
            QMessageBox::critical(this, tr("Import Failed"),
                tr("Only local PDF, PNG and TIFF files can be imported."));
            return true;
        }

        const QString suffix = QFileInfo(url.toLocalFile()).suffix().toLower();
        if (suffix != QStringLiteral("pdf") && suffix != QStringLiteral("png")
            && suffix != QStringLiteral("tif") && suffix != QStringLiteral("tiff"))
        {
            QMessageBox::critical(this, tr("Import Failed"),
                tr("Only PDF, PNG and TIFF files can be imported."));
            return true;
        }
    }

    if (urls.isEmpty())
        return false;

    //Sane default
    const int dpi = 300;

    QVector<ScannedPage> imported;
    imported.reserve(16);

    for (const QUrl &url : urls)
    {
        const QString path = url.toLocalFile();
        const QString suffix = QFileInfo(path).suffix().toLower();

        if (suffix == QStringLiteral("pdf"))
        {
            QVector<ScannedPage> pages;
            const PdfImporter::Error error = PdfImporter::importPdf(path, dpi, pages);
            if (error.hasError())
            {
                QMessageBox::critical(this, tr("PDF Import Failed"),
                    pdfImportErrorMessage(error));
                return true;
            }
            for (const ScannedPage &p : pages)
                imported.push_back(p);
        }
        else
        {
            ScanImage::DecodeStatus status = ScanImage::DecodeStatus::OpenFailed;
            ScannedPage page = ScannedPage::fromImageFile(path, &status);
            if (page.rawScanImage().isNull())
            {
                QMessageBox::critical(this, tr("Image Import Failed"),
                    imageDecodeErrorText(status, path));
                return true;
            }
            imported.push_back(page);
        }
    }

    if (imported.isEmpty())
    {
        QMessageBox::critical(this, tr("Image Import Failed"), tr("No pages were imported."));
        return true;
    }

    //Same row rule as the drawn bar
    PageDragListWidget *view = static_cast<PageDragListWidget *>(m_list);
    view->showDropRow(-1);
    const int insert_at = qBound(0, view->insertionRow(pos), m_document->pageCount());

    //Insert pages
    m_list->setUpdatesEnabled(false);
    for (int i = 0; i < imported.size(); ++i)
        m_document->insertPage(insert_at + i, imported.at(i));
    m_list->setUpdatesEnabled(true);

    refresh();
    const int selected = insert_at + imported.size() - 1;
    selectPageIndex(selected);
    emit pageSelected(selected);
    return true;
}

void
PageListWidget::refresh()
{
    const int previous_current = selectedPageIndex();
    const QList<int> previous_selection = selectedPageIndices();

    QSignalBlocker blocker(m_list);
    m_list->clear();

    if (!m_document)
        return;

    for (int i = 0; i < m_document->pageCount(); ++i)
    {
        updateThumbnail(i);
    }

    if (m_document->pageCount() <= 0)
        return;

    int current = previous_current;
    if (current < 0 || current >= m_document->pageCount())
        current = m_document->pageCount() - 1;
    m_list->setCurrentRow(current);

    //Keep the multi-selection across a refresh
    for (int index : previous_selection)
    {
        if (index < 0 || index >= m_document->pageCount())
            continue;
        QListWidgetItem *item = m_list->item(index);
        if (item)
            item->setSelected(true);
    }
}

int
PageListWidget::selectedPageIndex() const
{
    QListWidgetItem *item = m_list->currentItem();
    if (!item)
        return -1;

    return m_list->row(item);
}

QList<int>
PageListWidget::selectedPageIndices() const
{
    QList<int> indexes;
    const QModelIndexList rows = m_list->selectionModel()->selectedRows();
    for (const QModelIndex &row : rows)
        indexes << row.row();

    std::sort(indexes.begin(), indexes.end());
    return indexes;
}

void
PageListWidget::selectPageIndex(int index)
{
    if (!m_document)
        return;

    QSignalBlocker blocker(m_list);

    if (index < 0 || index >= m_document->pageCount())
    {
        m_list->clearSelection();
        return;
    }

    m_list->clearSelection();
    m_list->setCurrentRow(index);
    QListWidgetItem *item = m_list->item(index);
    if (item)
        m_list->scrollToItem(item);
}

void
PageListWidget::clearPageSelection()
{
    if (!m_list)
        return;

    QSignalBlocker blocker(m_list);
    m_list->clearSelection();
    m_list->setCurrentItem(0);
    if (m_btn_delete)
        m_btn_delete->setEnabled(false);
}

void
PageListWidget::onItemSelectionChanged()
{
    int index = selectedPageIndex();
    if (index >= 0)
    {
        m_btn_delete->setEnabled(true);
        emit pageSelected(index);
    }
    else
    {
        m_btn_delete->setEnabled(false);
    }
}

void
PageListWidget::onDeletePageClicked()
{
    const QList<int> indexes = selectedPageIndices();
    if (!indexes.isEmpty())
    {
        emit deletePagesRequested(indexes);
    }
}

void
PageListWidget::showPageInfo(int index)
{
    if (!m_document || index < 0 || index >= m_document->pageCount())
        return;

    const ScannedPage &page = m_document->page(index);

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Page %1 of %2 - Page Info")
                              .arg(index + 1).arg(m_document->pageCount()));

    QVBoxLayout *layout = new QVBoxLayout(&dialog);

    QFormLayout *source_form = new QFormLayout;
    const QString source_name = page.sourceDescription().trimmed();

    QLabel *source_label = new QLabel(source_name.isEmpty()
        ? page.sourceName() : source_name);
    source_label->setWordWrap(true);
    source_form->addRow(tr("Source"), source_label);

    if (!source_name.isEmpty() && !page.sourceName().isEmpty())
        source_form->addRow(tr("Device"), new QLabel(page.sourceName()));

    if (!page.backendKind().trimmed().isEmpty())
        source_form->addRow(tr("Scanner interface"), new QLabel(page.backendKind()));

    if (page.scanTime().isValid())
        source_form->addRow(tr("Added"), new QLabel(
            page.scanTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))));

    layout->addLayout(source_form);

    if (page.hasRequest())
    {
        QGroupBox *request_group = new QGroupBox(tr("Scan settings"));
        QFormLayout *request_form = new QFormLayout(request_group);

        QString request_size;
        if (page.detectPageSize())
        {
            //: Page info value; a short form like "Auto" is also acceptable.
            request_size = tr("Auto-detect");
        }
        else if (page.autoPageSize())
        {
            request_size = tr("Maximum area");
        }
        else
        {
            const QSizeF mm = page.scanAreaMm();
            const QString paper = documentSizePaperNameForMm(mm);
            request_size = paper.isEmpty()
                ? tr("%1 x %2 mm").arg(mm.width(), 0, 'f', 0).arg(mm.height(), 0, 'f', 0)
                : tr("%1 (%2 x %3 mm)").arg(paper).arg(mm.width(), 0, 'f', 0).arg(mm.height(), 0, 'f', 0);
        }
        request_form->addRow(tr("Page size"), new QLabel(request_size));
        if (page.scanResolutionDpi() > 0)
            request_form->addRow(tr("Resolution"), new QLabel(tr("%1 dpi").arg(page.scanResolutionDpi())));
        if (!page.scanColorMode().isEmpty())
            request_form->addRow(tr("Color mode"), new QLabel(page.scanColorMode()));
        layout->addWidget(request_group);
    }

    QGroupBox *result_group = new QGroupBox(tr("Result"));
    QFormLayout *result_form = new QFormLayout(result_group);
    result_form->addRow(tr("Pixels"), new QLabel(tr("%1 x %2 px")
        .arg(page.pixelSize().width()).arg(page.pixelSize().height())));
    if (page.hasEffectiveResolutionDpi())
        result_form->addRow(tr("Resolution"), new QLabel(tr("%1 dpi").arg(page.effectiveResolutionDpi())));
    if (page.hasEffectiveColorMode())
        result_form->addRow(tr("Color mode"), new QLabel(page.effectiveColorMode()));
    const ScanImage &stored_image = page.rawScanImage();
    if (!stored_image.isNull())
    {
        result_form->addRow(tr("Image format"), new QLabel(page.imageFormatName()));
        result_form->addRow(tr("Bit depth"), new QLabel(tr("%1 bits/channel, %2 bits/pixel")
            .arg(stored_image.bitsPerSample()).arg(stored_image.depth())));

        const QString profile_text = imageColorProfileText(stored_image);
        if (!profile_text.isEmpty())
            result_form->addRow(tr("Color profile"), new QLabel(profile_text));
    }
    if (page.hasEffectiveResolutionDpi())
    {
        const QSizeF mm = page.physicalSizeMm(page.pixelSize());
        result_form->addRow(tr("Size"), new QLabel(tr("%1 x %2 mm")
            .arg(mm.width(), 0, 'f', 1).arg(mm.height(), 0, 'f', 1)));
    }
    if (page.hasReportedDocumentSize())
    {
        const QSizeF mm = page.reportedDocumentSizeMm();
        const QString paper = page.reportedPaperName();
        result_form->addRow(tr("Paper"), new QLabel(paper.isEmpty()
            ? tr("%1 x %2 mm").arg(mm.width(), 0, 'f', 1).arg(mm.height(), 0, 'f', 1)
            : tr("%1 (%2 x %3 mm)").arg(paper).arg(mm.width(), 0, 'f', 1).arg(mm.height(), 0, 'f', 1)));
    }
    layout->addWidget(result_group);

    QGroupBox *adjustments_group = new QGroupBox(tr("Image adjustments"));
    QFormLayout *adjustments_form = new QFormLayout(adjustments_group);
    adjustments_form->addRow(tr("Rotation"), new QLabel(QStringLiteral("%1\u00b0").arg(page.rotation())));

    QString crop_text = tr("Off");
    if (page.cropMode() == ScannedPage::CropAuto)
        crop_text = page.autoCropApplied() ? tr("Auto, applied") : tr("Auto");
    else if (page.cropMode() == ScannedPage::CropManual)
        crop_text = tr("Manual");
    adjustments_form->addRow(tr("Crop"), new QLabel(crop_text));

    if (page.scanBrightness() != 0)
        adjustments_form->addRow(tr("Brightness"), new QLabel(QString::number(page.scanBrightness())));
    if (page.scanContrast() != 0)
        adjustments_form->addRow(tr("Contrast"), new QLabel(QString::number(page.scanContrast())));

    const QImage output = page.processedImage();
    if (!output.isNull())
    {
        adjustments_form->addRow(tr("Output"), new QLabel(tr("%1 x %2 px")
            .arg(output.width()).arg(output.height())));
        if (page.hasEffectiveResolutionDpi())
        {
            const QSizeF mm = page.physicalSizeMm(output.size());
            adjustments_form->addRow(tr("Output size"), new QLabel(tr("%1 x %2 mm")
                .arg(mm.width(), 0, 'f', 1).arg(mm.height(), 0, 'f', 1)));
        }
    }
    layout->addWidget(adjustments_group);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    dialog.exec();
}

void
PageListWidget::onDocumentPageAdded(int index)
{
    if (!m_document)
        return;

    for (int i = index; i < m_document->pageCount(); ++i)
    {
        updateThumbnail(i);
    }
}

void
PageListWidget::onDocumentPageRemoved(int index)
{
    {
        //Row removal must not run selection callbacks into the main window
        QSignalBlocker blocker(m_list);
        delete m_list->takeItem(index);
    }

    if (!m_document)
        return;

    for (int i = index; i < m_document->pageCount(); ++i)
    {
        updateThumbnail(i);
    }
}

void
PageListWidget::onDocumentPageModified(int index)
{
    updateThumbnail(index);
}

void
PageListWidget::onDocumentPagesReordered()
{
    if (m_ignore_document_reorder)
        return;

    refresh();
}

void
PageListWidget::setupUi()
{
    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);

    //List widget
    //DEBUG: write page files at drag start instead of on request by the
    //receiver; lets the two strategies be compared without code changes
    bool drag_export_eager = false;
    if (ProfileSettings *settings = ProfileSettings::useDefaultProfile())
        drag_export_eager = settings->variant(QStringLiteral("debug.drag_export_eager"), false).toBool();

    m_list = new PageDragListWidget(this, drag_export_eager);
    m_list->setViewMode(QListWidget::IconMode);
    m_list->setFlow(QListView::TopToBottom);
    m_list->setWrapping(false);
    m_list->setIconSize(QSize(120, 170));
    m_list->setGridSize(QSize(132, 196));
    m_list->setResizeMode(QListWidget::Adjust);
    m_list->setMovement(QListWidget::Snap);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setDragEnabled(true);
    m_list->setAcceptDrops(true);
    m_list->setDropIndicatorShown(true);
    m_list->setDragDropMode(QAbstractItemView::DragDrop);
    m_list->setDefaultDropAction(Qt::MoveAction);
    m_list->setDragDropOverwriteMode(false);
    m_list->setContextMenuPolicy(Qt::DefaultContextMenu);
    m_list->viewport()->setContextMenuPolicy(Qt::DefaultContextMenu);
    layout->addWidget(m_list);

    connect(m_list, SIGNAL(itemSelectionChanged()),
            this, SLOT(onItemSelectionChanged()));

    connect(m_list->model(), SIGNAL(rowsMoved(QModelIndex,int,int,QModelIndex,int)),
            this, SLOT(onListRowsMoved(QModelIndex,int,int,QModelIndex,int)));

    //Delete button
    m_btn_delete = new QPushButton(tr("Delete Page"));
    m_btn_delete->setEnabled(false); //Disabled until selection
    m_btn_delete->setVisible(false);
    connect(m_btn_delete, SIGNAL(clicked()), this, SLOT(onDeletePageClicked()));
    layout->addWidget(m_btn_delete);

    //Delete key removes the selected page
    QShortcut *delete_shortcut = new QShortcut(QKeySequence(Qt::Key_Delete), this);
    delete_shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(delete_shortcut, SIGNAL(activated()), this, SLOT(onDeletePageClicked()));
}

void
PageListWidget::onListContextMenuRequested(const QPoint &pos)
{
    QListWidgetItem *item = m_list->itemAt(pos);
    if (!item)
        item = m_list->currentItem();
    if (!item)
        return;

    const int index = m_list->row(item);
    if (!m_document || index < 0 || index >= m_document->pageCount())
        return;

    if (!item->isSelected())
        m_list->setCurrentRow(index);

    QMenu menu(this);

    QAction *act_move_up = menu.addAction(tr("Move Up"));
    QAction *act_move_down = menu.addAction(tr("Move Down"));
    menu.addSeparator();
    QAction *act_view_image = menu.addAction(tr("View Image..."));
    QAction *act_info = menu.addAction(tr("Page Info..."));
    QAction *act_delete = menu.addAction(tr("Remove Page"));

    act_move_up->setEnabled(index > 0);
    act_move_down->setEnabled(index + 1 < m_document->pageCount());

    QAction *chosen = menu.exec(m_list->viewport()->mapToGlobal(pos));
    if (!chosen)
        return;

    if (chosen == act_view_image)
    {
        emit viewImageRequested(index);
        return;
    }

    if (chosen == act_info)
    {
        showPageInfo(index);
        return;
    }

    if (chosen == act_delete)
    {
        emit deletePageRequested(index);
        return;
    }

    int from = index;
    int to = index;
    if (chosen == act_move_up)
        to = index - 1;
    else if (chosen == act_move_down)
        to = index + 1;

    if (to == from)
        return;

    reorderPage(from, to);
}

void
PageListWidget::onListRowsMoved(const QModelIndex &sourceParent, int sourceStart, int sourceEnd,
const QModelIndex &destinationParent, int destinationRow)
{
    Q_UNUSED(sourceParent);
    Q_UNUSED(destinationParent);

    if (m_ignore_list_rows_moved)
        return;

    if (!m_document)
        return;

    if (sourceStart != sourceEnd)
        return;

    int from = sourceStart;
    int to = destinationRow;
    if (destinationRow > sourceStart)
        to -= 1;

    if (from == to)
        return;

    reorderPage(from, to);
}

void
PageListWidget::updateThumbnail(int index)
{
    if (!m_document || index < 0 || index >= m_document->pageCount())
        return;

    const ScannedPage &page = m_document->page(index);

    QListWidgetItem *item = m_list->item(index);
    if (!item)
    {
        item = new QListWidgetItem;
        m_list->insertItem(index, item);
    }

    Qt::ItemFlags flags = item->flags();
    flags |= Qt::ItemIsDragEnabled;
    flags &= ~Qt::ItemIsDropEnabled;
    item->setFlags(flags);

    item->setIcon(decoratedThumbnailIcon(page));
    item->setText(tr("Page %1").arg(index + 1));

    QStringList tips;
    if (page.hasHiddenExportModifications())
        tips << tr("This page has image modifications not shown in the page list.");

    tips << tr("%1 x %2 px")
                .arg(page.pixelSize().width())
                .arg(page.pixelSize().height());

    if (page.hasEffectiveResolutionDpi())
    {
        const QSizeF mm = page.physicalSizeMm(page.pixelSize());
        tips << tr("%1 x %2 mm at %3 dpi")
                    .arg(mm.width(), 0, 'f', 1)
                    .arg(mm.height(), 0, 'f', 1)
                    .arg(page.effectiveResolutionDpi());
    }

    if (page.hasEffectiveColorMode())
        tips << tr("Scanned: %1").arg(page.effectiveColorMode());

    if (page.hasReportedDocumentSize())
        tips << tr("Reported paper: %1").arg(page.reportedPaperName());

    item->setToolTip(tips.join(QLatin1Char('\n')));
}

QIcon
PageListWidget::decoratedThumbnailIcon(const ScannedPage &page) const
{
    QPixmap thumbnail = page.thumbnail(QSize(120, 170));
    if (thumbnail.isNull() || !page.hasHiddenExportModifications())
        return QIcon(thumbnail);

    QPixmap decorated = thumbnail;
    QPainter painter(&decorated);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const int badge_size = qMax(18, qMin(decorated.width(), decorated.height()) / 5);
    const QRect badge_rect(decorated.width() - badge_size - 6, 6, badge_size, badge_size);

    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(214, 129, 33));
    painter.drawEllipse(badge_rect);

    QFont font = painter.font();
    font.setBold(true);
    font.setPixelSize(qMax(11, badge_size - 6));
    painter.setFont(font);
    painter.setPen(Qt::white);
    painter.drawText(badge_rect, Qt::AlignCenter, QStringLiteral("*"));

    return QIcon(decorated);
}

void
PageListWidget::renumberListItems()
{
    for (int i = 0; i < m_list->count(); ++i)
    {
        QListWidgetItem *item = m_list->item(i);
        if (item)
            item->setText(tr("Page %1").arg(i + 1));
    }
}

void
PageListWidget::reorderPage(int from, int to)
{
    if (!m_document)
        return;

    if (from < 0 || from >= m_document->pageCount())
        return;

    if (to < 0 || to >= m_document->pageCount() || to == from)
        return;

    m_ignore_document_reorder = true;
    m_document->movePage(from, to);
    m_ignore_document_reorder = false;

    refresh();
    selectPageIndex(to);
    emit pageSelected(to);
}

void
PageDragListWidget::startDrag(Qt::DropActions supported_actions)
{
    Q_UNUSED(supported_actions); //in-list drops reorder, outside drops copy

    m_owner->clearDragExportError();

    const QModelIndexList indexes = selectionModel()->selectedRows();
    if (indexes.isEmpty())
        return;

    QList<int> pages;
    for (const QModelIndex &index : indexes)
        pages << index.row();

    //The tail lands as an ascending block; click order must not decide
    if (pages.size() > 1)
        std::sort(pages.begin() + 1, pages.end());

    //The grabbed page leads, so the marker resolves to it and not to the top
    //of a multi-selection
    const int anchor = currentRow();
    const int anchor_pos = pages.indexOf(anchor);
    if (anchor_pos > 0)
        pages.move(anchor_pos, 0);
    else if (anchor >= 0 && anchor_pos < 0)
        pages.prepend(anchor);

    const QList<quint64> ids = m_owner->pageIds(pages);
    if (ids.isEmpty())
        return;

    //Item model data keeps the page list accepting its own drags
    QScopedPointer<QMimeData> item_data(model()->mimeData(indexes));

    QMimeData *mime_data = 0;
    if (m_eager)
    {
        //DEBUG: files written before the drag starts
        const QList<QUrl> urls = m_owner->writeDragExportFiles(pages);
        if (urls.isEmpty())
        {
            QMessageBox::critical(m_owner, QObject::tr("Export Failed"),
                exportErrorMessage(m_owner->dragExportError()));
            return;
        }

        QMimeData *plain = new QMimeData;
        plain->setUrls(urls);
        plain->setData(PAGE_DRAG_MIME, dragIdsBytes(ids));
        const QStringList types = item_data->formats();
        for (const QString &type : types)
            plain->setData(type, item_data->data(type));
        mime_data = plain;
    }
    else
    {
        mime_data = new PageDragMimeData(m_owner, ids, item_data.data());
    }

    QDrag *drag = new QDrag(this);
    drag->setMimeData(mime_data);

    if (QListWidgetItem *first_item = item(pages.first()))
        drag->setPixmap(first_item->icon().pixmap(120, 170));

    drag->exec(Qt::CopyAction | Qt::MoveAction, Qt::MoveAction);
    showDropRow(-1);

    if (!m_eager)
    {
        const DocumentExporter::Error error = m_owner->dragExportError();
        if (error.hasError())
            QMessageBox::critical(m_owner, QObject::tr("Export Failed"),
                exportErrorMessage(error));
    }
}

//Shift+Up/Down moves pages; every other key keeps list behaviour
void
PageDragListWidget::keyPressEvent(QKeyEvent *event)
{
    if (event->modifiers() == Qt::ShiftModifier && event->key() == Qt::Key_Up)
    {
        m_owner->moveSelectedPages(-1);
        event->accept();
        return;
    }

    if (event->modifiers() == Qt::ShiftModifier && event->key() == Qt::Key_Down)
    {
        m_owner->moveSelectedPages(1);
        event->accept();
        return;
    }

    QListWidget::keyPressEvent(event);
}

PageDragMimeData::PageDragMimeData(PageListWidget *owner,
                                   const QList<quint64> &ids,
                                   const QMimeData *item_model_data)
                  : m_owner(owner),
                    m_ids(ids),
                    m_files_written(false),
                    m_files_ok(false)
{
    if (!item_model_data)
        return;

    const QStringList types = item_model_data->formats();
    for (const QString &type : types)
        setData(type, item_model_data->data(type));

    setData(PAGE_DRAG_MIME, dragIdsBytes(m_ids));
}

QStringList
PageDragMimeData::formats() const
{
    QStringList types = QMimeData::formats();
    if (!types.contains(QStringLiteral("text/uri-list")))
        types.prepend(QStringLiteral("text/uri-list"));
    return types;
}

bool
PageDragMimeData::hasFormat(const QString &mime_type) const
{
    if (mime_type == QStringLiteral("text/uri-list"))
    {
        ensureFilesWritten();
        return m_files_ok;
    }

    return QMimeData::hasFormat(mime_type);
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
QVariant
PageDragMimeData::retrieveData(const QString &mime_type, QMetaType type) const
#else
QVariant
PageDragMimeData::retrieveData(const QString &mime_type, QVariant::Type type) const
#endif
{
    if (mime_type == QStringLiteral("text/uri-list"))
        ensureFilesWritten();

    return QMimeData::retrieveData(mime_type, type);
}

void
PageDragMimeData::ensureFilesWritten() const
{
    if (m_files_written)
        return;

    //A failed export is not retried per query
    m_files_written = true;

    const QList<int> rows = m_owner->pageRowsForIds(m_ids);
    const QList<QUrl> urls = m_owner->writeDragExportFiles(rows);
    m_files_ok = !urls.isEmpty();

    if (m_files_ok)
    {
        //Also serves in-process receivers, which read urls() from the store
        const_cast<PageDragMimeData*>(this)->setUrls(urls);
    }
}

QList<QUrl>
PageListWidget::writeDragExportFiles(const QList<int> &pages)
{
    m_drag_export_error = {};

    if (!m_document || pages.isEmpty())
        return QList<QUrl>();

    if (!m_drag_export_dir.isValid())
    {
        m_drag_export_error =
            DocumentExporter::Error{DocumentExporter::Error::Cause::TemporaryDirUnavailable};
        return QList<QUrl>();
    }

    const QString base = m_drag_export_dir.filePath(QStringLiteral("scan_%1")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));

    DocumentExporter exporter(*m_document, base, DocumentExporter::MultiPage);
    const QList<DocumentExporter::PageExportTarget> targets =
        exporter.plannedPageTargets(DocumentExporter::PNG, pages);
    if (targets.isEmpty())
    {
        m_drag_export_error = DocumentExporter::Error{DocumentExporter::Error::Cause::NoPages};
        return QList<QUrl>();
    }
    if (!exporter.exportPagesToPNG(targets))
    {
        m_drag_export_error = exporter.lastError();
        return QList<QUrl>();
    }

    QList<QUrl> urls;
    const QStringList files = exporter.writtenFiles();
    for (const QString &path : files)
        urls << QUrl::fromLocalFile(path);

    return urls;
}

DocumentExporter::Error
PageListWidget::dragExportError() const
{
    return m_drag_export_error;
}

void
PageListWidget::clearDragExportError()
{
    m_drag_export_error = {};
}

QList<quint64>
PageListWidget::pageIds(const QList<int> &indexes) const
{
    QList<quint64> ids;
    if (!m_document)
        return ids;

    for (int index : indexes)
    {
        if (index >= 0 && index < m_document->pageCount())
            ids << m_document->page(index).id();
    }

    return ids;
}

QList<int>
PageListWidget::pageRowsForIds(const QList<quint64> &ids) const
{
    QList<int> rows;
    if (!m_document)
        return rows;

    for (quint64 id : ids)
    {
        const int row = m_document->pageIndexForId(id);
        if (row >= 0)
            rows << row;
    }

    return rows;
}

bool
PageListWidget::isPageDrag(const QMimeData *mime) const
{
    return mime && mime->hasFormat(PAGE_DRAG_MIME);
}

QList<int>
PageListWidget::draggedPageIndices(const QMimeData *mime, quint64 *anchor_id_out) const
{
    QList<int> rows;
    if (!mime || !m_document || !mime->hasFormat(PAGE_DRAG_MIME))
        return rows;

    const QList<quint64> ids = dragIdsFromBytes(mime->data(PAGE_DRAG_MIME));
    if (ids.isEmpty())
        return rows;

    //The payload leads with the grabbed page; it drives the post-drop cursor
    if (anchor_id_out)
        *anchor_id_out = ids.first();

    for (quint64 id : ids)
    {
        const int row = m_document->pageIndexForId(id);
        if (row >= 0 && !rows.contains(row))
            rows << row;
    }
    return rows;
}

void
PageListWidget::moveSelectedPages(int delta)
{
    if (!m_document || delta == 0 || m_document->pageCount() < 2)
        return;

    const int count = m_document->pageCount();
    const int anchor_row = selectedPageIndex();

    QList<int> rows = selectedPageIndices();
    if (rows.isEmpty() && anchor_row >= 0)
        rows << anchor_row;
    if (rows.isEmpty())
        return;

    //Ids outlive the move, rows do not
    const QList<quint64> ids = pageIds(rows);
    const quint64 anchor_id = (anchor_row >= 0 && anchor_row < count)
        ? m_document->page(anchor_row).id() : 0;

    //One row per step, upwards ascending and downwards descending, so the
    //pages still to move keep the rows taken here
    m_ignore_document_reorder = true;
    bool moved = false;
    if (delta < 0)
    {
        for (int row : rows)
        {
            if (row - 1 < 0)
                continue;
            m_document->movePage(row, row - 1);
            moved = true;
        }
    }
    else
    {
        for (int i = rows.size() - 1; i >= 0; --i)
        {
            const int row = rows.at(i);
            if (row + 1 >= count)
                continue;
            m_document->movePage(row, row + 1);
            moved = true;
        }
    }
    m_ignore_document_reorder = false;

    if (!moved)
        return;

    refresh();

    const QList<int> moved_rows = pageRowsForIds(ids);
    if (moved_rows.isEmpty())
        return;

    const int anchor = m_document->pageIndexForId(anchor_id);
    const int current = (anchor >= 0) ? anchor : moved_rows.last();

    //refresh() restores rows by index, which the move invalidated
    {
        QSignalBlocker blocker(m_list);
        m_list->clearSelection();
        for (int row : moved_rows)
        {
            QListWidgetItem *item = m_list->item(row);
            if (item)
                item->setSelected(true);
        }

        m_list->setCurrentRow(current);
        if (QListWidgetItem *item = m_list->item(current))
            m_list->scrollToItem(item);
    }

    emit pageSelected(current);
}
