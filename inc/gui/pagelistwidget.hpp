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

#ifndef GUI_PAGELISTWIDGET_HPP
#define GUI_PAGELISTWIDGET_HPP

#include <QWidget>
#include <QListWidget>
#include <QPushButton>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QModelIndex>
#include <QPoint>
#include <QUrl>

class QEvent;
class QDropEvent;

#include "document/document.hpp"
#include "document/documentexporter.hpp"
#include "document/pdf_importer.hpp"

/**
 * Widget displaying thumbnails of scanned pages.
 * Allows reordering, deleting, and adding pages.
 */
class PageListWidget : public QWidget
{
    Q_OBJECT

public:

    explicit
    PageListWidget(Document *doc, QWidget *parent = 0);

    /**
     * Refresh the list from the document.
     */
    void
    refresh();

    /**
     * Get currently selected page index.
     * Returns -1 if no selection.
     */
    int
    selectedPageIndex() const;

    QList<int>
    selectedPageIndices() const;

    //Local urls of the listed pages as image files in the session drag
    //directory; empty when one write failed
    QList<QUrl>
    writeDragExportFiles(const QList<int> &pages);

    //Failure from last drag export; cause None when fine
    DocumentExporter::Error
    dragExportError() const;

    //Drops the drag export error, so an aborted drag shows no stale message
    void
    clearDragExportError();

    //stable ids of the given rows
    QList<quint64>
    pageIds(const QList<int> &indexes) const;

    //current rows for ids; missing ids dropped
    QList<int>
    pageRowsForIds(const QList<quint64> &ids) const;

    //true when we started this drag
    bool
    isPageDrag(const QMimeData *mime) const;

    //rows of the dragged pages, empty when not a page drag; anchor_id_out
    //receives the grabbed page's id (payload leads with it)
    QList<int>
    draggedPageIndices(const QMimeData *mime, quint64 *anchor_id_out) const;

    //shifts every selected page by delta rows, keeps the moved pages selected
    //and the focused one current
    void
    moveSelectedPages(int delta);

    void
    selectPageIndex(int index);

    //Clears current row and selection silently; next page click emits pageSelected
    void
    clearPageSelection();

signals:

    /**
     * Emitted when a page is selected.
     */
    void
    pageSelected(int index);

    /**
     * Emitted when user requests to delete a page.
     */
    void
    deletePageRequested(int index);

    /**
     * Emitted when user requests to delete one or more pages.
     */
    void
    deletePagesRequested(const QList<int> &indexes);

    void
    viewImageRequested(int index);

private slots:

    void
    onItemSelectionChanged();

    void
    onDeletePageClicked();

    void
    onDocumentPageAdded(int index);

    void
    onDocumentPageRemoved(int index);

    void
    onDocumentPageModified(int index);

    void
    onDocumentPagesReordered();

    void
    onListContextMenuRequested(const QPoint &pos);

    void
    onListRowsMoved(const QModelIndex &sourceParent, int sourceStart, int sourceEnd,
                    const QModelIndex &destinationParent, int destinationRow);

protected:

    bool
    eventFilter(QObject *obj, QEvent *event) override;

private:

    Document *m_document;
    QListWidget *m_list;
    QPushButton *m_btn_delete;

    QTemporaryDir m_drag_export_dir;
    DocumentExporter::Error m_drag_export_error;

    bool m_ignore_document_reorder;
    bool m_ignore_list_rows_moved;

    void
    setupUi();

    void
    updateThumbnail(int index);

    void
    renumberListItems();

    void
    showPageInfo(int index);

    void
    reorderPage(int from, int to);

    QIcon
    decoratedThumbnailIcon(const ScannedPage &page) const;

    bool
    tryImportDroppedFiles(const QList<QUrl> &urls, const QPoint &pos);

    bool
    tryHandleInternalPageDrop(const QPoint &pos, const QList<int> &rows,
                              quint64 anchor_id);

    //Drop positions arrive in the receiving object's coordinates; the drag
    //event can hit the frame or the viewport. itemAt wants viewport
    QPoint
    viewportDropPos(QObject *obj, const QDropEvent *drop);

};

//Localized message for failed export
QString
exportErrorMessage(const DocumentExporter::Error &error);

//Localized message for failed PDF import
QString
pdfImportErrorMessage(const PdfImporter::Error &error);

#endif //GUI_PAGELISTWIDGET_HPP
