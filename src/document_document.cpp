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

#include "document/document.hpp"
#include <algorithm>

Document::Document(QObject *parent)
        : QObject(parent),
          m_has_unsaved_changes(false),
          m_mode(IMAGE_MODE),
          m_creator_program(QStringLiteral("QScan")),
          m_creator_author(QStringLiteral("c0xc")),
          m_created_time(QDateTime::currentDateTime())
{
}

void
Document::setCreatorProgram(const QString &name)
{
    m_creator_program = name;
}

QString
Document::creatorProgram() const
{
    return m_creator_program;
}

void
Document::setCreatorAuthor(const QString &author)
{
    m_creator_author = author;
}

QString
Document::creatorAuthor() const
{
    return m_creator_author;
}

QDateTime
Document::createdTime() const
{
    return m_created_time;
}

void
Document::addPage(const ScannedPage &page)
{
    insertPage(m_pages.size(), page);
}

void
Document::insertPage(int index, const ScannedPage &page)
{
    m_has_unsaved_changes = true;
    m_pages.insert(index, page);
    emit pageAdded(index);
}

void
Document::removePage(int index)
{
    if (index >= 0 && index < m_pages.size())
    {
        m_pages.removeAt(index);
        emit pageRemoved(index);
    }
}

void
Document::movePage(int from, int to)
{
    if (from >= 0 && from < m_pages.size() && to >= 0 && to < m_pages.size())
    {
        m_pages.move(from, to);
        emit pagesReordered();
    }
}

void
Document::movePages(const QList<int> &rows, int target)
{
    QList<int> from = rows;
    std::sort(from.begin(), from.end());
    if (from.isEmpty())
        return;

    //Already a contiguous block landing at its own first row: nothing to do
    bool in_place = (target == from.first());
    for (int i = 1; in_place && i < from.size(); ++i)
        in_place = (from.at(i) == from.first() + i);
    if (in_place)
        return;

    QList<ScannedPage> moving;
    for (int i = from.size() - 1; i >= 0; --i)
    {
        const int row = from.at(i);
        if (row < 0 || row >= m_pages.size())
            continue;
        moving.prepend(m_pages.takeAt(row));
    }

    if (moving.isEmpty())
        return;

    //Rows before the target left the list, so the target shifts up by them
    int to = target;
    for (int row : from)
        if (row < target)
            --to;
    to = qBound(0, to, m_pages.size());

    for (int i = 0; i < moving.size(); ++i)
        m_pages.insert(to + i, moving.at(i));

    emit pagesReordered();
}

const QList<ScannedPage>&
Document::pages() const
{
    return m_pages;
}

ScannedPage&
Document::page(int index)
{
    return m_pages[index];
}

const ScannedPage&
Document::page(int index) const
{
    return m_pages[index];
}

int
Document::pageIndexForId(quint64 id) const
{
    for (int i = 0; i < m_pages.size(); ++i)
        if (m_pages.at(i).id() == id)
            return i;

    return -1;
}

void
Document::markPageModified(int index)
{
    if (index >= 0 && index < m_pages.size())
    {
        m_has_unsaved_changes = true;
        emit pageModified(index);
    }
}

bool
Document::hasUnsavedChanges() const
{
    //An empty document holds no work to lose, after clear() or delete-to-empty
    return m_has_unsaved_changes && !m_pages.isEmpty();
}

void
Document::markSaved()
{
    m_has_unsaved_changes = false;
}

int
Document::pageCount() const
{
    return m_pages.size();
}

bool
Document::has16BitPages() const
{
    for (const ScannedPage &page : m_pages)
    {
        if (page.rawScanImage().bitsPerSample() == 16)
            return true;
    }
    return false;
}

void
Document::clear()
{
    //Remove from the end so each emitted row index is still valid
    while (!m_pages.isEmpty())
    {
        const int index = m_pages.size() - 1;
        m_pages.removeAt(index);
        emit pageRemoved(index);
    }

    m_has_unsaved_changes = false;
    m_created_time = QDateTime::currentDateTime();
}

void
Document::setScanMode(ScanMode mode)
{
    m_mode = mode;
}

Document::ScanMode
Document::scanMode() const
{
    return m_mode;
}
