// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "fileidentity.h"
#include <QSemaphore>
#include <QThread>
#include <QTimer>
#include <array>
#include <functional>
#include <memory>

namespace dwarfsctl_kde {
using ImagePair = std::array<QString, 2>;
using IdentityPair = std::array<std::optional<FileIdentity>, 2>;

// A stalled filesystem may outlive its dialog. Never join a blocked stat on
// the GUI thread or queue unlimited work behind it. Only the timer's owner
// may receive the result, and only while the deadline is active.
inline void probeImages(QObject *owner, ImagePair images, std::function<void(IdentityPair)> done,
                        std::function<void()> beforeProbe = {})
{
    static const auto capacity = std::make_shared<QSemaphore>(4);
    if (!capacity->tryAcquire()) {
        QTimer::singleShot(0, owner, [done] { done({}); });
        return;
    }
    auto *timer = new QTimer(owner);
    timer->setSingleShot(true);
    auto result = std::make_shared<IdentityPair>();
    auto *thread = QThread::create([images, result, beforeProbe, permit = capacity] {
        QSemaphoreReleaser release(*permit);
        if (beforeProbe) beforeProbe();
        for (size_t i = 0; i < images.size(); ++i)
            if (!images[i].isEmpty()) (*result)[i] = fileIdentity(images[i]);
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    QObject::connect(timer, &QTimer::timeout, timer, [timer, done] {
        timer->deleteLater();
        done({});
    });
    QObject::connect(thread, &QThread::finished, timer, [timer, result, done] {
        if (!timer->isActive()) return;
        timer->stop();
        timer->deleteLater();
        done(*result);
    });
    timer->start(5000);
    thread->start();
}
}
