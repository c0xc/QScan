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

#ifndef SCAN_SCAN_DEVICE_INFO_HPP
#define SCAN_SCAN_DEVICE_INFO_HPP

//#include <QObject> //only needed for tr() of type strings
#include <QString>
#include <QUrl>

enum class ScanDeviceType
{
    UNKNOWN,
    SCANNER,
    CAMERA,
    MOBILE
};

//deviceIdentity(name, description) -> name without the parts that change
//between runs: the airscan eN: index, an escl scheme, a libusb bus:addr
inline QString
deviceIdentity(const QString &name, const QString &description = QString())
{
    if (name.startsWith(QStringLiteral("airscan:")))
    {
        const int second = name.indexOf(':', name.indexOf(':') + 1);
        if (second > 0)
            return QStringLiteral("airscan:") + name.mid(second + 1);
        return name;
    }

    if (name.startsWith(QStringLiteral("escl:")))
    {
        const QUrl url(name.mid(5));
        if (!url.isValid() || url.host().isEmpty())
            return name;

        QString id = QStringLiteral("escl:") + url.host().toLower();
        const int port = url.port(-1);
        //http and https name one device here, so default ports are no port
        if (port > 0 && port != 80 && port != 443)
            id += QStringLiteral(":%1").arg(port);
        return id + url.path();
    }

    if (name.contains(QStringLiteral(":libusb:")))
    {
        const QString model = description.trimmed();
        if (!model.isEmpty())
            return name.section(':', 0, 0) + QStringLiteral(":") + model;
    }

    return name;
}

struct ScanDeviceInfo
{
    QString name;
    QString description;
    ScanDeviceType type;
    bool selectable;

    ScanDeviceInfo()
        : type(ScanDeviceType::UNKNOWN),
          selectable(true)
    {
    }

    ScanDeviceInfo(const QString &n, const QString &d, ScanDeviceType t, bool is_selectable = true)
        : name(n), description(d), type(t), selectable(is_selectable)
    {
    }

    QString typeString() const
    {
        switch (type)
        {
            case ScanDeviceType::SCANNER: return QStringLiteral("Scanner");
            case ScanDeviceType::CAMERA:  return QStringLiteral("Camera");
            case ScanDeviceType::MOBILE:  return QStringLiteral("Mobile");
            default:                      return QStringLiteral("Unknown");
        }
    }
};

#endif //SCAN_SCAN_DEVICE_INFO_HPP
