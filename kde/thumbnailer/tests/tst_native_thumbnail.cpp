// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <KIO/ThumbnailCreator>
#include <KPluginFactory>
#include <QPluginLoader>
#include <QLibrary>
#include <QJsonObject>
#include <QJsonArray>
#include <memory>
#include <QtTest>

class NativeThumbnailTest final : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void metadataAndRendering()
    {
        QVERIFY2(QLibrary::isLibrary(QStringLiteral(DWARFSCTL_THUMBNAIL_PLUGIN)),
            "The native thumbnail provider must be a loadable module, not a static archive");
        QPluginLoader loader(QStringLiteral(DWARFSCTL_THUMBNAIL_PLUGIN));
        const auto metadata = loader.metaData().value(QStringLiteral("MetaData")).toObject();
        const auto types = metadata.value(QStringLiteral("KPlugin")).toObject()
            .value(QStringLiteral("MimeTypes")).toArray();
        QVERIFY(types.contains(QStringLiteral("application/x-dwarfs")));
        auto *factory = qobject_cast<KPluginFactory *>(loader.instance());
        QVERIFY2(factory, qPrintable(loader.errorString()));
        std::unique_ptr<KIO::ThumbnailCreator> creator(factory->create<KIO::ThumbnailCreator>());
        QVERIFY(creator);
        // This nonexistent path must not need image I/O or a mount agent.
        const QUrl image = QUrl::fromLocalFile(QStringLiteral("/not-present/image.dwarfs"));
        for (int edge : {32, 128, 512}) {
            const auto result = creator->create(KIO::ThumbnailRequest(image, QSize(edge, edge),
                QStringLiteral("application/x-dwarfs"), 1, 0));
            const auto rendered = result.image();
            QCOMPARE(rendered.size(), QSize(edge, edge));
            QVERIFY(rendered.hasAlphaChannel());
            QVERIFY(qAlpha(rendered.pixel(edge/2, edge/2)) > 0);
            QCOMPARE(qAlpha(rendered.pixel(0, 0)), 0);
        }
        QVERIFY(creator->create(KIO::ThumbnailRequest(image, QSize(0, 128), {}, 1, 0)).image().isNull());
        QVERIFY(creator->create(KIO::ThumbnailRequest(QUrl(QStringLiteral("https://example.invalid/a.dwarfs")),
            QSize(128, 128), {}, 1, 0)).image().isNull());
        QCOMPARE(creator->create(KIO::ThumbnailRequest(image, QSize(100000, 100000), {}, 1, 0)).image().size(), QSize(4096, 4096));
    }
};
QTEST_MAIN(NativeThumbnailTest)
#include "tst_native_thumbnail.moc"
