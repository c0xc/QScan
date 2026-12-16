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

#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include "core/buildinfo.hpp"

namespace qscan
{

BuildInfo::BuildInfo(const QString &file_path)
    : m_file_path(file_path),
      m_is_available(false)
{
}

bool
BuildInfo::load()
{
    m_is_available = false;
    m_build_os.clear();
    m_qt_version.clear();
    m_compiler.clear();
    m_gstreamer.clear();
    m_qpdf.clear();
    m_opencv.clear();
    m_tiff.clear();
    m_mobile_source.clear();
    m_commit.clear();
    m_built_at.clear();

    const QFileInfo info(m_file_path);
    if (!info.exists() || !info.isFile() || !info.isReadable())
        return false;

    QFile file(m_file_path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;

    const QByteArray data = file.read(64 * 1024);
    if (data.isEmpty())
        return false;

    const QStringList lines = QString::fromUtf8(data).split(QLatin1Char('\n'));
    for (const QString &raw_line : lines)
    {
        const QString line = raw_line.trimmed();
        const int colon = line.indexOf(QLatin1Char(':'));
        if (colon <= 0)
            continue;

        const QString key = line.left(colon).trimmed();
        const QString value = line.mid(colon + 1).trimmed();

        if (key == QStringLiteral("Build OS"))
            m_build_os = value;
        else if (key == QStringLiteral("Qt"))
            m_qt_version = value;
        else if (key == QStringLiteral("Compiler"))
            m_compiler = value;
        else if (key == QStringLiteral("GStreamer"))
            m_gstreamer = value;
        else if (key == QStringLiteral("QPDF"))
            m_qpdf = value;
        else if (key == QStringLiteral("OpenCV"))
            m_opencv = value;
        else if (key == QStringLiteral("TIFF"))
            m_tiff = value;
        else if (key == QStringLiteral("Mobile"))
            m_mobile_source = value;
        else if (key == QStringLiteral("Commit"))
            m_commit = value;
        else if (key == QStringLiteral("Built"))
            m_built_at = value;
        else
            continue;

        m_is_available = true;
    }

    return m_is_available;
}

bool
BuildInfo::isAvailable() const
{
    return m_is_available;
}

QString
BuildInfo::buildOs() const
{
    return m_build_os;
}

QString
BuildInfo::qtVersion() const
{
    return m_qt_version;
}

QString
BuildInfo::compiler() const
{
    return m_compiler;
}

QString
BuildInfo::gstreamer() const
{
    return m_gstreamer;
}

QString
BuildInfo::qpdf() const
{
    return m_qpdf;
}

QString
BuildInfo::opencv() const
{
    return m_opencv;
}

QString
BuildInfo::tiff() const
{
    return m_tiff;
}

QString
BuildInfo::mobileSource() const
{
    return m_mobile_source;
}

QString
BuildInfo::commit() const
{
    return m_commit;
}

QString
BuildInfo::builtAt() const
{
    return m_built_at;
}

} //namespace qscan
