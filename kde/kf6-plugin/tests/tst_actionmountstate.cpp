// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "traydbus.h"
#include <KAbstractFileItemActionPlugin>
#include <KFileItem>
#include <QAction>
#include <QApplication>
#include <KFileItemListProperties>
#include <KPluginFactory>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusVirtualObject>
#include <QDesktopServices>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QPluginLoader>
#include <QProcess>
#include <cstdio>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

class MountAuthority final : public QDBusVirtualObject
{
public:
    QJsonArray mounts;
    bool failNext = false;
    QString introspect(const QString &) const override
    {
        return QStringLiteral("<interface name='org.quest.entropy.dwarfsctl.Mounts1'>"
            "<method name='ListMounts'><arg type='s' direction='out'/></method>"
            "<signal name='MountsChanged'><arg type='s'/></signal></interface>");
    }
    bool handleMessage(const QDBusMessage &message, const QDBusConnection &bus) override
    {
        if (message.member() == QLatin1String("Acquire")) {
            auto connection = bus;
            return bus.send(message.createReply(connection.registerService(QString::fromLatin1(dwarfsplugin::kTrayDbusService))));
        }
        if (message.member() == QLatin1String("Release")) {
            auto connection = bus;
            return bus.send(message.createReply(connection.unregisterService(QString::fromLatin1(dwarfsplugin::kTrayDbusService))));
        }
        if (message.member() == QLatin1String("State")) {
            mounts = QJsonDocument::fromJson(message.arguments().at(0).toString().toUtf8()).array();
            failNext = message.arguments().at(1).toBool();
            return bus.send(message.createReply());
        }
        if (message.member() == QLatin1String("Announce")) {
            announce(bus);
            return bus.send(message.createReply());
        }
        if (message.member() != QLatin1String("ListMounts")) return false;
        const QJsonObject result{{QStringLiteral("ok"), !failNext},
            {QStringLiteral("details"), QJsonObject{{QStringLiteral("mounts"), mounts}}}};
        failNext = false;
        message.setDelayedReply(true);
        QTimer::singleShot(350, this, [message, bus, result] {
            bus.send(message.createReply(QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact))));
        });
        return true;
    }
    void announce(const QDBusConnection &bus)
    {
        auto signal = QDBusMessage::createSignal(QString::fromLatin1(dwarfsplugin::kMountsDbusPath),
            QString::fromLatin1(dwarfsplugin::kMountsDbusInterface), QStringLiteral("MountsChanged"));
        signal << QString::fromUtf8(QJsonDocument(mounts).toJson(QJsonDocument::Compact));
        bus.send(signal);
    }
};
class UrlRecorder final : public QObject
{
    Q_OBJECT
public:
    QUrl last;
public Q_SLOTS:
    void record(const QUrl &url) { last = url; }
};
class ActionMountStateTest final : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void heldMenuFollowsAuthorityRecovery()
    {
        QVERIFY(qEnvironmentVariable("DWARFSCTL_TEST_PRIVATE_BUS") == QLatin1String("1"));
        auto bus = QDBusConnection::sessionBus();
        QVERIFY(bus.isConnected());
        const QString service = QString::fromLatin1(dwarfsplugin::kTrayDbusService);
        QVERIFY(!bus.interface()->isServiceRegistered(service));
        QProcess server;
        server.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--authority")});
        QVERIFY(server.waitForStarted(3000));
        const auto cleanupServer = qScopeGuard([&] {
            server.terminate();
            if (!server.waitForFinished(3000)) { server.kill(); server.waitForFinished(1000); }
        });
        QVERIFY(server.waitForReadyRead(3000));
        const QString owner = QString::fromUtf8(server.readLine().trimmed());
        QVERIFY(owner.startsWith(QLatin1Char(':')));
        const auto control = [&](const QString &method, const QVariantList &args = {}) {
            auto request = QDBusMessage::createMethodCall(owner, QString::fromLatin1(dwarfsplugin::kMountsDbusPath),
                QString::fromLatin1(dwarfsplugin::kMountsDbusInterface), method);
            request.setArguments(args);
            return bus.call(request, QDBus::Block, 1000).type() != QDBusMessage::ErrorMessage;
        };
        const auto setState = [&](const QJsonArray &mounts, bool failNext = false) {
            return control(QStringLiteral("State"), {QString::fromUtf8(QJsonDocument(mounts).toJson(QJsonDocument::Compact)), failNext});
        };
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QFile backend(directory.filePath(QStringLiteral("backend")));
        QVERIFY(backend.open(QIODevice::WriteOnly));
        backend.write("#!/usr/bin/python3\nimport json\nprint(json.dumps(dict(ok=True,details=dict(tools=[]))))\n");
        backend.close();
        QVERIFY(backend.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        const auto oldBackend = qgetenv("DWARFSCTL_BIN");
        qputenv("DWARFSCTL_BIN", backend.fileName().toUtf8());
        const auto restore = qScopeGuard([oldBackend] {
            if (oldBackend.isNull()) qunsetenv("DWARFSCTL_BIN"); else qputenv("DWARFSCTL_BIN", oldBackend);
        });
        QFile image(directory.filePath(QStringLiteral("fixture.dwarfs")));
        QVERIFY(image.open(QIODevice::WriteOnly)); image.write("DWARFS"); image.close();
        QPluginLoader loader(QStringLiteral(DWARFSCTL_ACTION_PLUGIN));
        auto *factory = qobject_cast<KPluginFactory *>(loader.instance());
        QVERIFY2(factory, qPrintable(loader.errorString()));
        QWidget parent;
        auto *plugin = factory->create<KAbstractFileItemActionPlugin>(&parent);
        QVERIFY(plugin);
        const auto actions = plugin->actions(KFileItemListProperties(KFileItemList{
            KFileItem(QUrl::fromLocalFile(image.fileName()))}), &parent);
        QCOMPARE(actions.size(), 1);
        auto *menu = actions.first()->menu();
        QVERIFY(menu);
        auto *mount = menu->findChild<QAction *>(QStringLiteral("mountImageAction"));
        auto *open = menu->findChild<QAction *>(QStringLiteral("openMountedImageAction"));
        auto *unmount = menu->findChild<QAction *>(QStringLiteral("unmountImageAction"));
        auto *status = menu->findChild<QAction *>(QStringLiteral("mountStateStatus"));
        QVERIFY(mount && open && unmount && status);
        QVERIFY(status->isVisible()); QVERIFY(!status->isEnabled());
        QVERIFY(mount->isVisible() && !open->isVisible() && !unmount->isVisible());
        QCOMPARE(mount->text(), QStringLiteral("Open Image"));
        QVERIFY(setState(QJsonArray{QJsonObject{{QStringLiteral("image"), image.fileName()},
            {QStringLiteral("mountpoint"), QStringLiteral("/old-volume")}}}));
        QTRY_VERIFY_WITH_TIMEOUT(unmount->isVisible(), 3000);
        QVERIFY(open->isVisible() && !mount->isVisible() && !status->isVisible());
        QTRY_VERIFY(open->isEnabled());
        // Keep this exact menu alive while the authority disappears/restarts.
        QVERIFY(control(QStringLiteral("Release")));
        QTRY_VERIFY(status->isVisible());
        QVERIFY(mount->isVisible() && !open->isVisible() && !unmount->isVisible());
        QCOMPARE(mount->text(), QStringLiteral("Open Image"));
        QVERIFY(setState(QJsonArray{QJsonObject{{QStringLiteral("image"), image.fileName()},
            {QStringLiteral("mountpoint"), QStringLiteral("/new-volume")}}}, true));
        QVERIFY(control(QStringLiteral("Acquire")));
        QTRY_VERIFY_WITH_TIMEOUT(open->isVisible(), 3000);
        QVERIFY(unmount->isVisible() && !mount->isVisible() && !status->isVisible());
        UrlRecorder recorder;
        QDesktopServices::setUrlHandler(QStringLiteral("file"), &recorder, "record");
        const auto resetHandler = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("file")); });
        open->trigger();
        QCOMPARE(recorder.last, QUrl::fromLocalFile(QStringLiteral("/new-volume")));
        QVERIFY(setState({}));
        QVERIFY(control(QStringLiteral("Announce")));
        QTRY_VERIFY(mount->isVisible());
        QVERIFY(!open->isVisible() && !unmount->isVisible() && !status->isVisible());
        // An action host can clear a still-live menu before later signals.
        menu->clear();
        QVERIFY(setState(QJsonArray{QJsonObject{{QStringLiteral("image"), image.fileName()},
            {QStringLiteral("mountpoint"), QStringLiteral("/third-volume")}}}));
        QVERIFY(control(QStringLiteral("Announce")));
        QTest::qWait(100);
    }
};
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    if (app.arguments().contains(QStringLiteral("--authority"))) {
        MountAuthority authority;
        auto bus = QDBusConnection::sessionBus();
        if (!bus.registerVirtualObject(QString::fromLatin1(dwarfsplugin::kMountsDbusPath), &authority)
            || !bus.registerService(QString::fromLatin1(dwarfsplugin::kTrayDbusService))) return 2;
        std::printf("%s\n", qPrintable(bus.baseService()));
        std::fflush(stdout);
        return app.exec();
    }
    ActionMountStateTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_actionmountstate.moc"
