// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "thumbnailrender.h"
#include <KIO/ThumbnailCreator>
#include <KPluginFactory>
#include <QUrl>

class DwarfsThumbnailCreator final : public KIO::ThumbnailCreator
{
    Q_OBJECT
public:
    DwarfsThumbnailCreator(QObject *parent, const QVariantList &args)
        : KIO::ThumbnailCreator(parent, args) {}

    KIO::ThumbnailResult create(const KIO::ThumbnailRequest &request) override
    {
        const QSize target = request.targetSize();
        if (!request.url().isLocalFile() || target.width() <= 0 || target.height() <= 0)
            return KIO::ThumbnailResult::fail();
        // A preview must not activate the tray or probe a potentially stalled
        // image. Render the shared, deterministic artwork directly in KIO's
        // thumbnail worker; transient mount state cannot live in its cache.
        const int size = qMin(4096, qMin(target.width(), target.height()));
        const QImage image = renderDwarfsThumbnail(size);
        return image.isNull() ? KIO::ThumbnailResult::fail() : KIO::ThumbnailResult::pass(image);
    }
};

K_PLUGIN_CLASS_WITH_JSON(DwarfsThumbnailCreator, DWARFSCTL_THUMBNAIL_METADATA_FILE)
#include "dwarfsthumbnail.moc"
