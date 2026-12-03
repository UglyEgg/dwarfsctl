// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QByteArray>
#include <QList>
#include <QString>
namespace dwarfsctl_tray {
struct ImagePlace {
    QString image;
    QString mountpoint;
    QString icon;
};
QString placesIconForImage(const QString &imagePath);
// GUI-thread bookmark transactions. Known image identities permit narrowly
// matching legacy entries; unrelated or user-customized bookmarks are retained.
bool reconcilePlacesEntries(const QList<ImagePlace> &mounted, const QList<ImagePlace> &known);
QByteArray finishPlacesUnmount(const QByteArray &result);
}
