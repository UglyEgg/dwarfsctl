// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "fileidentity.h"
#include "imagehistory.h"
#include <algorithm>
#include <utility>
#include <QEventLoopLocker>
#include <QDateTime>
#include <QJsonArray>

namespace dwarfsctl_kde {
struct IntegrityHistory {
    QString path, identity, generation, token;
    bool enabled = false;
    QJsonArray records;
};

inline QString integrityIdentity(const QString &path)
{
    const auto f = fileIdentity(path);
    if (!f) return {};
    return QStringLiteral("%1:%2:%3:%4:%5:%6:%7").arg(f->device).arg(f->inode).arg(f->size)
        .arg(f->mtimeSeconds).arg(f->mtimeNanoseconds).arg(f->ctimeSeconds).arg(f->ctimeNanoseconds);
}

inline QJsonArray orderedChecks(QList<QJsonValue> records)
{
    // Keep five completed checks and at most one interrupted attempt.
    int completed = 0;
    bool interrupted = false;
    // Completion order can differ from lock acquisition order. For equal
    // millisecond timestamps prefer a failure over a pass.
    std::stable_sort(records.begin(), records.end(), [](const auto &a, const auto &b) {
        const auto key = [](const QJsonObject &r) {
            return std::pair{r.value(QStringLiteral("time")).toString(),
                             r.value(QStringLiteral("result")) == QLatin1String("failed")};
        };
        return key(a.toObject()) > key(b.toObject());
    });
    QJsonArray kept;
    for (const auto &entry : std::as_const(records)) {
        const auto result = entry.toObject().value(QStringLiteral("result")).toString();
        if (result == QLatin1String("passed") || result == QLatin1String("failed")) {
            if (++completed > 5) continue;
        } else if (std::exchange(interrupted, true)) continue;
        kept.append(entry);
    }
    return kept;
}

inline IntegrityHistory readIntegrityHistory(const QString &path)
{
    using namespace image_history_detail;
    IntegrityHistory h;
    h.path = canonicalImagePath(path);
    h.identity = integrityIdentity(h.path);
    FreshSettings fresh(imageHistoryPath());
    if (!fresh.get() || !limit(*fresh.get())) return h;
    h.enabled = true;
    h.generation = fresh.get()->value(QLatin1String(generationKey)).toString();
    h.token = fresh.get()->value(QLatin1String(imageTokensKey)).toMap().value(h.path).toString();
    const auto data = fresh.get()->value(QLatin1String(checksKey)).toByteArray();
    const auto rows = QJsonDocument::fromJson(data).object().value(h.path).toArray();
    h.records = orderedChecks(QList<QJsonValue>(rows.cbegin(), rows.cend()));
    return h;
}

// Register a first check from Dolphin even if Utility has never opened it.
inline IntegrityHistory beginIntegrityCheck(const QString &path)
{
    using namespace image_history_detail;
    auto h = readIntegrityHistory(path);
    if (!h.enabled || h.identity.isEmpty() || !h.token.isEmpty()) return h;
    const bool registered = edit([&](SettingsValues &settings) {
        if (!limit(settings) || settings.value(QLatin1String(generationKey)).toString() != h.generation) return;
        auto images = settings.value(QLatin1String(imagesKey)).toStringList();
        images.prepend(h.path);
        writeImages(settings, normalized(images, limit(settings)));
        auto tokens = settings.value(QLatin1String(imageTokensKey)).toMap();
        h.token = tokens.value(h.path).toString();
        if (h.token.isEmpty()) {
            h.token = QUuid::createUuid().toString();
            tokens.insert(h.path, h.token);
            settings.setValue(QLatin1String(imageTokensKey), tokens);
        }
    });
    h.enabled = registered && !h.token.isEmpty();
    return h;
}

inline bool recordIntegrityCheck(const IntegrityHistory &start, const QString &outcome, const QDateTime &finished)
{
    using namespace image_history_detail;
    if (!start.enabled || start.identity.isEmpty() || start.token.isEmpty()) return false;
    bool saved = false;
    const bool ok = edit([&](SettingsValues &settings) {
        if (!limit(settings) || settings.value(QLatin1String(generationKey)).toString() != start.generation) return;
        if (settings.value(QLatin1String(imageTokensKey)).toMap().value(start.path).toString() != start.token) return;
        auto images = settings.value(QLatin1String(imagesKey)).toStringList();
        images.prepend(start.path);
        writeImages(settings, normalized(images, limit(settings)));
        auto checks = QJsonDocument::fromJson(settings.value(QLatin1String(checksKey)).toByteArray()).object();
        QList<QJsonValue> records;
        records.append(QJsonObject{{QStringLiteral("identity"), start.identity},
                                   {QStringLiteral("result"), outcome},
                                   {QStringLiteral("time"), finished.toUTC().toString(Qt::ISODateWithMs)}});
        const auto previous = checks.value(start.path).toArray();
        for (const auto &old : previous) records.append(old);
        const auto kept = orderedChecks(std::move(records));
        checks.insert(start.path, kept);
        settings.setValue(QLatin1String(checksKey), QJsonDocument(checks).toJson(QJsonDocument::Compact));
        saved = true;
    });
    return ok && saved;
}

template<class Work, class Done>
void historyTask(QObject *owner, Work work, Done done, bool writing = false)
{
    auto value = std::make_shared<decltype(work())>();
    auto guard = writing ? std::make_shared<QEventLoopLocker>() : nullptr;
    auto *thread = QThread::create([value, work, guard] { *value = work(); });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    QObject::connect(thread, &QThread::finished, owner, [value, done] { done(*value); });
    thread->start();
}
}
