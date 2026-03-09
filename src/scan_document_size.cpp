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

#include "scan/document_size.hpp"

#include <QtMath>

namespace
{

struct PaperSize
{
    const char *name;
    qreal w_mm;
    qreal h_mm;
    bool iso_216;
};

static const PaperSize kPaperSizes[] =
{
    {"A4", 210.0, 297.0, true},
    {"A5", 148.0, 210.0, true},
    {"A6", 105.0, 148.0, true},
    {"A3", 297.0, 420.0, true},
    {"A2", 420.0, 594.0, true},
    {"A1", 594.0, 841.0, true},
    {"A0", 841.0, 1189.0, true},
    {"B5", 176.0, 250.0, false},
    {"C6", 114.0, 162.0, false},
    {"C5", 162.0, 229.0, false},
    {"DL", 110.0, 220.0, false},
    {"C4", 229.0, 324.0, false},
    {"Letter", 216.0, 279.0, false},
    {"Legal", 216.0, 356.0, false},
    {"Executive", 184.0, 267.0, false},
    {"Tabloid", 279.0, 432.0, false},
    {"Ledger", 432.0, 279.0, false},
};

static bool
matchesPaperSize(const QSizeF &mm, qreal w, qreal h, qreal tol)
{
    if (mm.isEmpty())
        return false;

    const qreal a = mm.width();
    const qreal b = mm.height();

    const bool direct = (qAbs(a - w) <= tol) && (qAbs(b - h) <= tol);
    const bool swapped = (qAbs(a - h) <= tol) && (qAbs(b - w) <= tol);
    return direct || swapped;
}

} //namespace

const QList<DocumentSizePreset> &
documentSizePresets()
{
    static const QList<DocumentSizePreset> presets = []()
    {
        QList<DocumentSizePreset> result;

        for (const auto &size : kPaperSizes)
        {
            result.append(DocumentSizePreset(QString::fromLatin1(size.name), QSizeF(size.w_mm, size.h_mm), size.iso_216));
        }

        return result;
    }();

    return presets;
}

QString
documentSizePaperNameForMm(const QSizeF &mm_size, qreal tolerance_mm)
{
    for (const auto &size : kPaperSizes)
    {
        if (matchesPaperSize(mm_size, size.w_mm, size.h_mm, tolerance_mm))
            return QString::fromLatin1(size.name);
    }
    return QString();
}

QString
documentSizeDisplayText(const QString &paper_name, const QSizeF &mm_size)
{
    if (paper_name.isEmpty() || mm_size.isEmpty())
        return QString();

    return QStringLiteral("%1 (%2×%3 mm)")
        .arg(paper_name)
        .arg(mm_size.width(), 0, 'f', 0)
        .arg(mm_size.height(), 0, 'f', 0);
}

QString
documentSizeFormatMm(const QSizeF &mm_size)
{
    if (mm_size.isEmpty())
        return QString();

    return QString("%1 x %2 mm")
        .arg(mm_size.width(), 0, 'f', 1)
        .arg(mm_size.height(), 0, 'f', 1);
}

