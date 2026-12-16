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
** along with QScan. If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/

#ifndef CORE_BUILDINFO_HPP
#define CORE_BUILDINFO_HPP

#include <QString>

namespace qscan
{

// Build report fields read from buildinfo.txt; empty when unavailable
class BuildInfo
{
public:

    // file_path: path to buildinfo.txt
    explicit BuildInfo(const QString &file_path);

    // Reload file into fields; false leaves unavailable state
    bool
    load();

    // True when last load() found at least one known field
    bool
    isAvailable() const;

    QString
    buildOs() const;

    QString
    qtVersion() const;

    QString
    compiler() const;

    QString
    gstreamer() const;

    QString
    qpdf() const;

    QString
    opencv() const;

    QString
    tiff() const;

    QString
    mobileSource() const;

    QString
    commit() const;

    QString
    builtAt() const;

private:

    // Source file path
    QString m_file_path;

    // True after a load() that parsed a known field
    bool m_is_available;

    QString m_build_os;
    QString m_qt_version;
    QString m_compiler;
    QString m_gstreamer;
    QString m_qpdf;
    QString m_opencv;
    QString m_tiff;
    QString m_mobile_source;
    QString m_commit;
    QString m_built_at;
};

} //namespace qscan

#endif //CORE_BUILDINFO_HPP
