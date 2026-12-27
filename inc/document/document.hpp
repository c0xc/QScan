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

#ifndef DOCUMENT_DOCUMENT_HPP
#define DOCUMENT_DOCUMENT_HPP

#include <QObject>
#include <QList>
#include <QDateTime>

#include "document/scannedpage.hpp"

/**
 * Represents a multi-page scanned document.
 * Manages a collection of ScannedPage objects.
 */
class Document : public QObject
{
    Q_OBJECT

public:

    /**
     * @deprecated Scan modes are no longer used. UI adapts dynamically based on page count.
     */
    enum ScanMode
    {
        IMAGE_MODE,    //deprecated
        DOCUMENT_MODE  //deprecated
    };
    Q_ENUM(ScanMode)

    Document(QObject *parent = 0);

    void
    setCreatorProgram(const QString &name);

    QString
    creatorProgram() const;

    void
    setCreatorAuthor(const QString &author);

    QString
    creatorAuthor() const;

    QDateTime
    createdTime() const;

    /**
     * Add a page to the document.
     */
    void
    addPage(const ScannedPage &page);

    /**
     * Insert a page at specific position.
     */
    void
    insertPage(int index, const ScannedPage &page);

    /**
     * Remove a page by index.
     */
    void
    removePage(int index);

    /**
     * Move a page from one position to another.
     */
    void
    movePage(int from, int to);

    //rows: source rows, any order, out-of-range ignored; target: row before
    //which the block lands, counted against the untouched list
    void
    movePages(const QList<int> &rows, int target);

    //read-only page list in document order
    const QList<ScannedPage>&
    pages() const;

    /**
     * Get page by index.
     */
    ScannedPage&
    page(int index);

    /**
     * Get page by index (const).
     */
    const ScannedPage&
    page(int index) const;

    //row whose page has id, -1 when none
    int
    pageIndexForId(quint64 id) const;

    void
    markPageModified(int index);

    //true while content was added or edited since the last save and pages remain
    bool
    hasUnsavedChanges() const;

    //a completed save settles the document, whatever rows it wrote
    void
    markSaved();

    /**
     * Get number of pages.
     */
    int
    pageCount() const;

    //true when any page raw image stores 16-bit samples
    bool
    has16BitPages() const;

    //reset to an empty document: remove all pages and clear unsaved state
    void
    clear();

    /**
     * @deprecated Set scan mode. No longer used - kept for compatibility.
     */
    void
    setScanMode(ScanMode mode);

    /**
     * @deprecated Get scan mode. No longer used - kept for compatibility.
     */
    ScanMode
    scanMode() const;

signals:

    /**
     * Emitted when a page is added.
     */
    void
    pageAdded(int index);

    /**
     * Emitted when a page is removed.
     */
    void
    pageRemoved(int index);

    /**
     * Emitted when a page is modified.
     */
    void
    pageModified(int index);

    /**
     * Emitted when pages are reordered.
     */
    void
    pagesReordered();

private:

    QList<ScannedPage> m_pages;
    bool m_has_unsaved_changes;
    ScanMode m_mode;

    QString m_creator_program;
    QString m_creator_author;
    QDateTime m_created_time;

};

#endif //DOCUMENT_DOCUMENT_HPP
