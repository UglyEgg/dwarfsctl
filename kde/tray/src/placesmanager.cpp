// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "placesmanager.h"
#include "mount_liveness.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QUrl>
#include <QVector>

#include <KFilePlacesModel>
#include <KBookmark>
#include <KBookmarkManager>
#include <QDir>
#include <QMap>
#include <QSet>
#include <QStandardPaths>
#include <QUuid>
#include <QXmlStreamReader>
#include <KLocalizedString>

namespace dwarfsctl_tray {

namespace {

QString labelForImage(const QString &imagePath, const QString &mountpoint)
{
    QFileInfo image(imagePath);
    QString label = image.completeBaseName();
    if (label.isEmpty()) {
        label = image.fileName();
    }
    if (label.isEmpty()) {
        label = QFileInfo(mountpoint).fileName();
    }
    if (label.isEmpty()) {
        label = QStringLiteral("DwarFS");
    }
    return label;
}

} // namespace

QString placesIconForImage(const QString &imagePath)
{
    const QString fallback = QStringLiteral("dwarfsctl-volume");
    const auto bytes = boundedRegularFileRead(imagePath + QStringLiteral(".meta.json"));
    if (bytes.isEmpty()) return fallback;
    QJsonParseError error {};
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()
        || document.object().value(QStringLiteral("version")).toInt() != 1) {
        return fallback;
    }

    const QString icon = document.object()
                             .value(QStringLiteral("places"))
                             .toObject()
                             .value(QStringLiteral("icon"))
                             .toString();
    static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9._-]{1,64}$"));
    if (!valid.match(icon).hasMatch()
        || icon == QLatin1String("folder-linux")
        || icon == QLatin1String("drive-removable-media")) {
        return fallback;
    }
    return icon;
}


namespace {
const QString ownerKey = QStringLiteral("dwarfsctl-managed");
const QString imageKey = QStringLiteral("dwarfsctl-image");
const QString pointKey = QStringLiteral("dwarfsctl-mountpoint");

bool readPlaces(const QString &path, QByteArray &bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    constexpr qint64 maximum = 4 * 1024 * 1024;
    bytes = file.read(maximum + 1);
    return file.error() == QFile::NoError && bytes.size() <= maximum;
}

bool owned(const KBookmark &bookmark)
{
    return bookmark.metaDataItem(ownerKey) == QLatin1String("1")
        && !bookmark.metaDataItem(imageKey).isEmpty()
        && bookmark.url().isLocalFile()
        && bookmark.url().toLocalFile() == bookmark.metaDataItem(pointKey);
}

bool legacy(const KBookmark &bookmark, const ImagePlace &place)
{
    return bookmark.metaDataItem(ownerKey).isEmpty()
        && bookmark.metaDataItem(QStringLiteral("OnlyInApp")).isEmpty()
        && bookmark.url() == QUrl::fromLocalFile(place.mountpoint)
        && bookmark.fullText() == labelForImage(place.image, place.mountpoint)
        && bookmark.icon() == place.icon;
}

void identify(KBookmark &bookmark, const ImagePlace &place)
{
    bookmark.setMetaDataItem(ownerKey, QStringLiteral("1"));
    bookmark.setMetaDataItem(imageKey, place.image);
    bookmark.setMetaDataItem(pointKey, place.mountpoint);
}

// A bookmark and its ownership marker are saved together. Model addPlace()
// followed by a later marker save would leave another crash window.
bool editPlaces(const QList<ImagePlace> &mounted, const QList<ImagePlace> &known,
                bool complete, const QSet<QString> &removed = {})
{
    const QString path = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
        + QStringLiteral("/user-places.xbel");
    if (!QFileInfo::exists(path)) {
        if (mounted.isEmpty()) return true;
        KFilePlacesModel initializeDefaults;
    }
    QByteArray original;
    if (!readPlaces(path, original)) return false;
    QXmlStreamReader xml(original);
    if (!xml.readNextStartElement() || xml.name() != QLatin1String("xbel")) return false;
    while (!xml.atEnd()) xml.readNext();
    if (xml.hasError()) return false;
    KBookmarkManager manager(path);
    auto root = manager.root();
    QMap<QString, ImagePlace> active, candidates;
    for (auto place : known) {
        if (place.image.isEmpty() || !QDir::isAbsolutePath(place.mountpoint)) continue;
        if (place.icon.isEmpty()) place.icon = QStringLiteral("dwarfsctl-volume");
        candidates.insert(place.mountpoint, place);
    }
    for (auto place : mounted) {
        if (place.image.isEmpty() || !QDir::isAbsolutePath(place.mountpoint)) continue;
        if (place.icon.isEmpty()) place.icon = QStringLiteral("dwarfsctl-volume");
        active.insert(place.mountpoint, place);
        candidates.insert(place.mountpoint, place);
    }
    QSet<QString> retained;
    bool changed = false;
    for (auto bookmark = root.first(); !bookmark.isNull();) {
        const auto next = root.next(bookmark);
        const QString point = bookmark.url().toLocalFile();
        const bool managed = owned(bookmark);
        const bool old = candidates.contains(point) && legacy(bookmark, candidates.value(point));
        if (managed || old) {
            if ((complete && !active.contains(point)) || removed.contains(point)
                || (complete && retained.contains(point))) {
                root.deleteBookmark(bookmark);
                changed = true;
            } else if (active.contains(point)) {
                const auto place = active.value(point);
                if (old || bookmark.metaDataItem(imageKey) != place.image
                    || bookmark.fullText() != labelForImage(place.image, point)
                    || bookmark.icon() != place.icon) {
                    identify(bookmark, place);
                    bookmark.setFullText(labelForImage(place.image, point));
                    bookmark.setIcon(place.icon);
                    changed = true;
                }
                retained.insert(point);
            }
        }
        bookmark = next;
    }
    for (auto it = active.cbegin(); it != active.cend(); ++it) {
        if (retained.contains(it.key())) continue;
        auto bookmark = root.addBookmark(labelForImage(it->image, it.key()), QUrl::fromLocalFile(it.key()), it->icon);
        identify(bookmark, it.value());
        bookmark.setMetaDataItem(QStringLiteral("ID"), QUuid::createUuid().toString(QUuid::WithoutBraces));
        changed = true;
    }
    if (!changed) return true;
    // Check persistence before acknowledging the operation. emitChanged also
    // notifies Dolphin and other Places models through the framework.
    QByteArray current;
    if (!readPlaces(path, current) || current != original) return false;
    if (!manager.save()) return false;
    manager.emitChanged(root);
    return true;
}
}

bool reconcilePlacesEntries(const QList<ImagePlace> &mounted, const QList<ImagePlace> &known)
{
    return editPlaces(mounted, known, true);
}

QByteArray finishPlacesUnmount(const QByteArray &result)
{
    auto envelope = QJsonDocument::fromJson(result).object();
    const QString command = envelope.value(QStringLiteral("command")).toString();
    if (command != QLatin1String("unmount") && command != QLatin1String("unmount_all")
        && command != QLatin1String("unmount_last")) return result;
    QSet<QString> removed;
    QList<ImagePlace> known;
    const auto collect = [&](const QJsonObject &row) {
        const auto details = row.value(QStringLiteral("details")).toObject();
        const QString point = details.value(QStringLiteral("mountpoint")).toString();
        if (row.value(QStringLiteral("ok")).toBool() && details.value(QStringLiteral("mounted")).isBool()
            && !details.value(QStringLiteral("mounted")).toBool() && QDir::isAbsolutePath(point)) {
            removed.insert(point);
            known.append({row.value(QStringLiteral("image")).toString(), point, QStringLiteral("dwarfsctl-volume")});
        }
    };
    collect(envelope);
    for (const auto &row : envelope.value(QStringLiteral("details")).toObject().value(QStringLiteral("results")).toArray())
        collect(row.toObject());
    if (removed.isEmpty() || editPlaces({}, known, false, removed)) return result;
    envelope.insert(QStringLiteral("ok"), false);
    envelope.insert(QStringLiteral("error"), QJsonObject{
        {QStringLiteral("code"), 1}, {QStringLiteral("kind"), QStringLiteral("DesktopIntegration")},
        {QStringLiteral("message"), i18n("The volume was unmounted, but its Places entry could not be saved. Check that your home folder is writable, then restart DwarFSctl.")}});
    return QJsonDocument(envelope).toJson(QJsonDocument::Compact);
}
} // namespace dwarfsctl_tray
