// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTimer>
#include <QSemaphore>
#include <memory>
#include <functional>
#include <utility>

// One immutable argument list per process, one request in flight. The caller coalesces navigation
// while the reader drains a superseded response. No paths are written by the helper.
class ReaderSession final : public QObject
{
public:
    enum class Status { Ready, Unavailable, Failed, TimedOut, Superseded };
    using Completion = std::function<void(Status, QByteArray)>;

    static bool enabled() { return qEnvironmentVariable("DWARFSCTL_READER_SESSION", QStringLiteral("1")) == QStringLiteral("1"); }

    ReaderSession()
    {
        timer.setTimerType(Qt::PreciseTimer);
        timer.setSingleShot(true);
        connect(&timer, &QTimer::timeout, this, [this] { fail(Status::TimedOut); });
    }
    ~ReaderSession() override { close(); }
    bool busy() const { return bool(pending); }

    // Preserve a warm reader for fast completions. A stalled obsolete read
    // must not hold the latest selection behind the full operation timeout.
    void supersede()
    {
        if (!pending || superseded) return;
        superseded = true;
        if (!timer.isActive() || timer.remainingTime() > 100) timer.start(100);
    }

    void close()
    {
        pending = {};
        retire();
    }

    void read(const QString &image, const QString &path, int limit, Completion done)
    {
        request({QStringLiteral("preview-session-v1"), image}, {path}, limit, 15000, std::move(done));
    }

    void request(const QStringList &arguments, QJsonArray fields, int limit, int timeout, Completion done)
    {
        if (busy()) {
            done(Status::Failed, {});
            return;
        }
        if (process && arguments != process->arguments()) retire();
        superseded = false;
        pending = std::move(done);
        maximum = limit;
        expected = -1;
        bytes.clear();
        fields.prepend(limit);
        fields.prepend(++sequence);
        const auto request = QJsonDocument(fields).toJson(QJsonDocument::Compact) + '\n';
        if (request.size() > 65536) return fail();
        // Stop the idle timer even when the configured operation has no deadline.
        timer.stop();
        if (timeout > 0) timer.start(timeout);
        if (!process) {
            // Count retiring children until they have actually exited.
            static const auto capacity = std::make_shared<QSemaphore>(3);
            if (!capacity->tryAcquire()) return fail();
            process = new QProcess(QCoreApplication::instance());
            connect(process, &QObject::destroyed, [permit = capacity] { permit->release(); });
            process->setStandardErrorFile(QProcess::nullDevice());
            connect(process, &QProcess::readyReadStandardOutput, this, [this] { consume(); });
            connect(process, &QProcess::finished, this, [this] { fail(); });
            connect(process, &QProcess::errorOccurred, this, [this] { fail(); });
            const auto engine = qEnvironmentVariable("DWARFSCTL_ENGINE",
                QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(QStringLiteral("../libexec/dwarfsctl-engine")));
            process->start(engine, arguments);
        }
        if (process && process->write(request) != request.size()) fail();
    }

private:
    void retire()
    {
        timer.stop();
        bytes = {};
        auto *child = std::exchange(process, nullptr);
        if (!child) return;
        child->disconnect(this);
        if (child->state() == QProcess::NotRunning) {
            child->deleteLater();
            return;
        }
        // Let the event loop reap the child without waiting in the dialog.
        connect(child, &QProcess::finished, child, &QObject::deleteLater);
        connect(child, &QProcess::started, child, &QProcess::kill);
        connect(child, &QProcess::errorOccurred, child, [child] {
            if (child->state() == QProcess::NotRunning) child->deleteLater();
        });
        child->kill();
    }

    void fail(Status reason = Status::Failed)
    {
        auto done = std::exchange(pending, {});
        retire();
        if (done) done(superseded ? Status::Superseded : reason, {});
    }

    void consume()
    {
        if (!pending || process->bytesAvailable() > maximum + 64 - bytes.size()) return fail();
        bytes += process->readAllStandardOutput();
        if (expected < 0) {
            auto end = bytes.indexOf('\n');
            if (end < 0 && bytes.size() <= 63) return;
            if (end < 0 || end > 63) return fail();
            const auto fields = bytes.left(end).split(' ');
            if (fields.size() != 2 || fields[0] != QByteArray::number(sequence)) return fail();
            bool ok = false;
            expected = fields[1].toInt(&ok);
            if (!ok || fields[1] != QByteArray::number(expected) || expected < -1 || expected > maximum) return fail();
            bytes.remove(0, end + 1);
        }
        if (bytes.size() > qMax(0, expected)) return fail();
        if (bytes.size() < expected) return;
        timer.start(process->arguments().first() == QLatin1String("compare-session-v1") ? 120000 : 30000);
        auto done = std::exchange(pending, {});
        done(expected < 0 ? Status::Unavailable : Status::Ready, std::move(bytes));
    }

    QProcess *process = nullptr;
    QTimer timer;
    Completion pending;
    QByteArray bytes;
    qint64 sequence = 0;
    int expected = -1;
    int maximum = 0;
    bool superseded = false;
};
