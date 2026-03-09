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

#ifndef SCAN_DOCUMENT_SIZE_HPP
#define SCAN_DOCUMENT_SIZE_HPP

#include <QList>
#include <QString>
#include <QSizeF>

struct DocumentSizePreset
{
    QString paper_name;
    QSizeF mm_size;
    bool iso_216;

    DocumentSizePreset()
        : iso_216(false)
    {
    }

    DocumentSizePreset(const QString &name, const QSizeF &size, bool is_iso_216)
        : paper_name(name)
        , mm_size(size)
        , iso_216(is_iso_216)
    {
    }
};

const QList<DocumentSizePreset> &
documentSizePresets();

QString
documentSizePaperNameForMm(const QSizeF &mm_size, qreal tolerance_mm = 2.0);

QString
documentSizeDisplayText(const QString &paper_name, const QSizeF &mm_size);

QString
documentSizeFormatMm(const QSizeF &mm_size);

#endif //SCAN_DOCUMENT_SIZE_HPP
