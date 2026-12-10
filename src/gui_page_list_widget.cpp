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
#include <QDialog>
#include <QDialogButtonBox>
#include <QDropEvent>
#include <QEvent>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QSignalBlocker>
#include <QShortcut>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

#include "document/pdf_importer.hpp"
#include "gui/pagelistwidget.hpp"
#include "scan/document_size.hpp"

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
        if (drop->mimeData() && drop->mimeData()->hasUrls())
        {
            drop->acceptProposedAction();
            return true;
        }

        return QWidget::eventFilter(obj, event);
    }

    if (event->type() == QEvent::Drop)
    {
        QDropEvent *drop = static_cast<QDropEvent*>(event);
        if (drop->source() == m_list && tryHandleInternalPageDrop(drop))
        {
            drop->acceptProposedAction();
            return true;
        }

        if (!drop->mimeData() || !drop->mimeData()->hasUrls())
            return QWidget::eventFilter(obj, event);

        QPoint pos;
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        pos = drop->position().toPoint();
#else
        pos = drop->pos();
#endif

        const bool handled = tryImportDroppedPdfs(drop->mimeData()->urls(), pos);
        if (handled)
            drop->acceptProposedAction();
        return handled;
    }

    return QWidget::eventFilter(obj, event);
}

bool
PageListWidget::tryHandleInternalPageDrop(QDropEvent *drop)
{
    if (!m_document)
        return false;

    QPoint pos;
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    pos = drop->position().toPoint();
#else
    pos = drop->pos();
#endif

    const int from = selectedPageIndex();
    if (from < 0 || from >= m_document->pageCount())
        return false;

    const int insert_row = insertionRowForPosition(pos);
    int to = insert_row;
    if (insert_row > from)
        to -= 1;

    to = qBound(0, to, m_document->pageCount() - 1);
    if (to == from)
        return true;

    reorderPage(from, to);
    return true;
}

bool
PageListWidget::tryImportDroppedPdfs(const QList<QUrl> &urls, const QPoint &pos)
{
    if (!m_document)
        return false;

    QStringList pdf_paths;
    for (const QUrl &url : urls)
    {
        if (!url.isLocalFile())
        {
            QMessageBox::critical(this, tr("PDF Import Failed"), tr("Only local PDF files can be imported."));
            return true;
        }

        const QString path = url.toLocalFile();
        const QFileInfo fi(path);
        if (fi.suffix().compare(QStringLiteral("pdf"), Qt::CaseInsensitive) != 0)
        {
            QMessageBox::critical(this, tr("PDF Import Failed"), tr("Only PDF files can be imported."));
            return true;
        }

        pdf_paths.push_back(path);
    }

    if (pdf_paths.isEmpty())
        return false;

    bool ok = false;
    const QString dpi_text = QInputDialog::getText(this,
        tr("Import PDF"),
        tr("Render DPI:"),
        QLineEdit::Normal,
        QString(),
        &ok);

    if (!ok)
        return true;

    bool dpi_ok = false;
    const int dpi = dpi_text.trimmed().toInt(&dpi_ok);
    if (!dpi_ok || dpi <= 0)
    {
        QMessageBox::critical(this, tr("PDF Import Failed"), tr("DPI must be a positive integer."));
        return true;
    }

    QVector<ScannedPage> imported;
    imported.reserve(16);

    for (const QString &path : pdf_paths)
    {
        QVector<ScannedPage> pages;
        QString error;
        if (!PdfImporter::importPdf(path, dpi, pages, error))
        {
            const QString msg = error.isEmpty() ? tr("Failed to import PDF.") : error;
            QMessageBox::critical(this, tr("PDF Import Failed"), msg);
            return true;
        }

        for (const ScannedPage &p : pages)
            imported.push_back(p);
    }

    if (imported.isEmpty())
    {
        QMessageBox::critical(this, tr("PDF Import Failed"), tr("No pages were imported."));
        return true;
    }

    //Determine insertion index from drop position
    int insert_at = m_document->pageCount();
    if (QListWidgetItem *item = m_list->itemAt(pos))
        insert_at = m_list->row(item);
    insert_at = qBound(0, insert_at, m_document->pageCount());

    //Insert pages
    m_list->setUpdatesEnabled(false);
    for (int i = 0; i < imported.size(); ++i)
        m_document->insertPage(insert_at + i, imported.at(i));
    m_list->setUpdatesEnabled(true);

    refresh();
    selectPageIndex(insert_at + imported.size() - 1);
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
    source_form->addRow(tr("Source"), new QLabel(source_name.isEmpty()
        ? page.sourceName() : source_name));
    if (!source_name.isEmpty() && !page.sourceName().isEmpty())
        source_form->addRow(tr("Device"), new QLabel(page.sourceName()));
    source_form->addRow(tr("Backend"), new QLabel(page.backendKind()));
    source_form->addRow(tr("Scanned"), new QLabel(
        page.scanTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))));
    layout->addLayout(source_form);

    QGroupBox *request_group = new QGroupBox(tr("Request"));
    QFormLayout *request_form = new QFormLayout(request_group);

    QString request_size;
    if (page.detectPageSize())
    {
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
        request_form->addRow(tr("Mode"), new QLabel(page.scanColorMode()));
    layout->addWidget(request_group);

    QGroupBox *result_group = new QGroupBox(tr("Result"));
    QFormLayout *result_form = new QFormLayout(result_group);
    result_form->addRow(tr("Pixels"), new QLabel(tr("%1 x %2 px")
        .arg(page.pixelSize().width()).arg(page.pixelSize().height())));
    if (page.hasEffectiveResolutionDpi())
        result_form->addRow(tr("Resolution"), new QLabel(tr("%1 dpi").arg(page.effectiveResolutionDpi())));
    if (page.hasEffectiveColorMode())
        result_form->addRow(tr("Mode"), new QLabel(page.effectiveColorMode()));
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
    adjustments_form->addRow(tr("Rotation"), new QLabel(tr("%1\u00b0").arg(page.rotation())));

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
    m_list = new QListWidget;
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
    QAction *act_info = menu.addAction(tr("Page Info..."));
    QAction *act_delete = menu.addAction(tr("Remove Page"));

    act_move_up->setEnabled(index > 0);
    act_move_down->setEnabled(index + 1 < m_document->pageCount());

    QAction *chosen = menu.exec(m_list->viewport()->mapToGlobal(pos));
    if (!chosen)
        return;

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

    if (page.detectPageSize())
        tips << tr("Requested: auto-detect");
    else if (page.autoPageSize())
        tips << tr("Requested: maximum area");
    else if (!page.scanAreaMm().isEmpty())
        tips << tr("Requested: %1 x %2 mm")
                    .arg(page.scanAreaMm().width(), 0, 'f', 0)
                    .arg(page.scanAreaMm().height(), 0, 'f', 0);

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

int
PageListWidget::insertionRowForPosition(const QPoint &pos) const
{
    QListWidgetItem *item = m_list->itemAt(pos);
    if (!item)
        return m_list->count();

    const int row = m_list->row(item);
    const QRect rect = m_list->visualItemRect(item);
    if (pos.y() < rect.center().y())
        return row;

    return row + 1;
}
