// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <QThread>
#include <QTimer>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace dwarfsctl_kde {
// Shared by native Utility and Dolphin. Store only the chosen parent, never
// an automatically generated output name or a portal document grant.
class ExtractionDestination {
    QSettings settings{QDir(QStandardPaths::writableLocation(QStandardPaths::ConfigLocation))
                           .filePath(QStringLiteral("dwarfsctl/extraction.ini")), QSettings::IniFormat};
public:
    bool enabled() const { return settings.value(QStringLiteral("remember"), false).toBool(); }
    bool setEnabled(bool on)
    {
        settings.setValue(QStringLiteral("remember"), on);
        if (!on) settings.remove(QStringLiteral("folder"));
        settings.sync();
        return settings.status() == QSettings::NoError;
    }
    QString remembered() const
    {
        return enabled() ? settings.value(QStringLiteral("folder")).toString() : QString();
    }

    // A remembered share can disappear. Never wait for its metadata on the
    // GUI thread or queue more probes behind a stalled filesystem call.
    static void resolve(QObject *owner, const QString &folder, const QString &fallback,
                        std::function<void(const QString &)> ready)
    {
        static std::atomic_flag probing = ATOMIC_FLAG_INIT;
        if (!QDir::isAbsolutePath(folder) || folder == fallback || probing.test_and_set()) {
            ready(fallback);
            return;
        }
        auto usable = std::make_shared<bool>(false);
        auto *worker = QThread::create([folder, usable] {
            const QFileInfo dir(folder);
            *usable = dir.isDir() && dir.isWritable();
            probing.clear();
        });
        auto *deadline = new QTimer(owner);
        deadline->setSingleShot(true);
        QObject::connect(deadline, &QTimer::timeout, deadline, [deadline, fallback, ready] {
            deadline->deleteLater();
            ready(fallback);
        });
        QObject::connect(worker, &QThread::finished, deadline, [=] {
            if (!deadline->isActive()) return;
            deadline->stop();
            deadline->deleteLater();
            ready(*usable ? folder : fallback);
        });
        QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
        deadline->start(250);
        worker->start();
    }

    void remember(const QString &parent)
    {
        if (enabled() && QDir::isAbsolutePath(parent)) settings.setValue(QStringLiteral("folder"), parent);
    }
};
}
