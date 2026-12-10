// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "dwarfsctl_ls.h"
#include "dwarfsctl_exec.h"
#include "fileidentity.h"

#include <QDateTime>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QProcess>
#include <QStandardPaths>

namespace DwarfsKio {

namespace {

// File metadata is a change detector, not a content hash. Inode and nanosecond
// change time distinguish ordinary atomic replacements with preserved mtime.
struct CacheKey {
    QString path;
    std::optional<dwarfsctl_kde::FileIdentity> identity;
    bool operator==(const CacheKey &) const = default;
};
size_t qHash(const CacheKey &key, size_t seed = 0)
{
    if (!key.identity) return qHashMulti(seed, key.path, -1);
    const auto &id = *key.identity;
    return qHashMulti(seed, key.path, id.device, id.inode, id.size,
        id.mtimeSeconds, id.mtimeNanoseconds, id.ctimeSeconds, id.ctimeNanoseconds);
}

/// One cached listing, with the entry paths indexed for lookup.
struct CachedListing {
    QString directory; // Empty only for a complete image listing.
    QVector<ListedEntry> entries;
    /// path -> index into `entries`. Built once when the listing is cached, so a
    /// `stat()` after a `listDir()` is a hash lookup rather than a scan.
    QHash<QString, int> byPath;
};

QHash<CacheKey, CachedListing> &listingCache()
{
    static QHash<CacheKey, CachedListing> cache;
    return cache;
}

/// The cache key for an image path, or a key that can never match when the file
/// cannot be stat'ed (in which case not caching is the honest behaviour).
CacheKey keyFor(const QString &imagePath)
{
    return {imagePath, dwarfsctl_kde::fileIdentity(imagePath)};
}

CachedListing *cachedListingFor(const QString &imagePath)
{
    const CacheKey key = keyFor(imagePath);
    if (!key.identity) {
        return nullptr;
    }
    auto it = listingCache().find(key);
    if (it == listingCache().end()) {
        return nullptr;
    }
    return &it.value();
}

void remember(const CacheKey &key, const QVector<ListedEntry> &entries, const QString &directory = {})
{
    if (!key.identity) {
        return; // unreadable: do not cache a listing we could not attribute
    }
    auto &cache = listingCache();
    cache.clear();
    // One active image, with an estimated retained entry/index budget. Larger
    // listings still succeed; exact entry queries remain available uncached.
    constexpr qsizetype maximumBytes = 32 * 1024 * 1024;
    qsizetype bytes = 0;
    for (const auto &entry : entries) {
        bytes += sizeof(ListedEntry) + 64 + 2 * (entry.name.size() + 2 * entry.path.size());
        if (bytes > maximumBytes) return;
    }
    CachedListing cached;
    cached.directory = directory;
    cached.entries = entries;
    cached.byPath.reserve(entries.size());
    for (int i = 0; i < entries.size(); ++i) {
        cached.byPath.insert(entries.at(i).path, i);
    }
    cache.insert(key, cached);
}

/// Parse the `entries` array of a successful envelope into `out`.
///
/// Shared by `listImage` and `lookupEntry` so the two can never disagree about
/// what a valid entry looks like.
bool parseEntries(const QJsonObject &envelope, ListResult *out)
{
    const QJsonValue details = envelope.value(QStringLiteral("details"));
    if (!details.isObject()) {
        out->errorKind = QStringLiteral("MalformedEnvelope");
        out->error = QStringLiteral("dwarfsctl envelope has no details object");
        return false;
    }

    const QJsonValue entriesValue = details.toObject().value(QStringLiteral("entries"));
    if (!entriesValue.isArray()) {
        out->errorKind = QStringLiteral("MalformedEnvelope");
        out->error = QStringLiteral("dwarfsctl envelope has no entries array");
        return false;
    }

    const QJsonArray entries = entriesValue.toArray();
    out->entries.reserve(entries.size());
    for (const QJsonValue &value : entries) {
        const QJsonObject obj = value.toObject();

        ListedEntry entry;
        entry.name = obj.value(QStringLiteral("name")).toString();
        entry.path = obj.value(QStringLiteral("path")).toString();
        entry.isDir = obj.value(QStringLiteral("is_dir")).toBool(false);

        // Absent and zero are different facts. A directory has no size; a
        // zero-byte file has a size of zero. Collapsing them would make an empty
        // file indistinguishable from a directory.
        const QJsonValue size = obj.value(QStringLiteral("size"));
        if (const qint64 bytes = size.toInteger(-1); bytes >= 0) {
            entry.hasSize = true;
            entry.size = static_cast<quint64>(bytes);
        }

        const QJsonValue mode = obj.value(QStringLiteral("mode"));
        if (const qint64 bits = mode.toInteger(-1); bits >= 0 && bits <= 0xffffffffLL) {
            entry.hasMode = true;
            entry.mode = static_cast<quint32>(bits);
        }

        out->entries.append(entry);
    }

    out->ok = true;
    return true;
}

/// Run one argv-only dwarfsctl invocation and capture its streams.
///
/// The single place a backend process is launched from this module, so the
/// timeout, kill and exit-code handling exist once.
ListResult runDwarfsctl(const QStringList &args, int timeoutMs)
{
    ListResult out;

    const QString program = dwarfsctl_kde::dwarfsctlExe();

    QProcess process;
    process.setProgram(program);
    process.setArguments(args);
    process.start();

    if (!process.waitForStarted(10000)) {
        out.errorKind = QStringLiteral("DependencyMissing");
        out.error = QStringLiteral("could not start %1: %2")
                        .arg(program, process.errorString());
        return out;
    }

    const bool finished = process.waitForFinished(timeoutMs);
    if (!finished) {
        process.kill();
        process.waitForFinished(5000);
        out.errorKind = QStringLiteral("Timeout");
        out.error = QStringLiteral("dwarfsctl did not finish within %1 ms").arg(timeoutMs);
        return out;
    }

    const QByteArray stdoutBytes = process.readAllStandardOutput();
    const QByteArray stderrBytes = process.readAllStandardError();
    const int exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;

    return parseEnvelope(stdoutBytes, exitCode, stderrBytes);
}

} // namespace

ListResult parseEnvelope(const QByteArray &stdoutBytes, int exitCode, const QByteArray &stderrBytes)
{
    ListResult out;

    const QByteArray trimmed = stdoutBytes.trimmed();

    // A non-zero exit is a failure regardless of what was printed. Checking this
    // FIRST matters: if the exit status were ignored and the (possibly empty)
    // stdout parsed instead, a broken backend would look like an image with no
    // contents.
    if (exitCode != 0) {
        out.errorKind = QStringLiteral("BackendFailed");

        // Prefer the backend's own explanation when it gave one. The envelope is
        // JSON on stdout even for failures, so try that before falling back to
        // stderr, which is diagnostics rather than contract.
        const QJsonObject envelope = QJsonDocument::fromJson(trimmed).object();
        const QJsonObject error = envelope.value(QStringLiteral("error")).toObject();
        if (!error.isEmpty()) {
            out.errorKind = error.value(QStringLiteral("kind")).toString(out.errorKind);
            const QString message = error.value(QStringLiteral("message")).toString();
            if (!message.isEmpty()) {
                out.error = message;
            }
        }
        if (out.error.isEmpty()) {
            const QString err = QString::fromUtf8(stderrBytes).trimmed();
            if (!err.isEmpty()) {
                out.error = err;
            }
        }
        if (out.error.isEmpty())
            out.error = QStringLiteral("dwarfsctl ls failed (exit code %1)").arg(exitCode);
        return out;
    }

    if (trimmed.isEmpty()) {
        out.errorKind = QStringLiteral("EmptyOutput");
        out.error = QStringLiteral("dwarfsctl ls exited 0 but produced no output; "
                                   "the listing could not be read");
        return out;
    }

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        out.errorKind = QStringLiteral("MalformedEnvelope");
        out.error = QStringLiteral("could not parse the dwarfsctl envelope: %1")
                        .arg(parseError.errorString());
        return out;
    }

    const QJsonObject envelope = doc.object();

    // `ok:false` with exit 0 would be contradictory; trust the flag and report the
    // backend's message rather than treating the payload as a listing.
    if (!envelope.value(QStringLiteral("ok")).toBool(false)) {
        const QJsonObject error = envelope.value(QStringLiteral("error")).toObject();
        out.errorKind = error.value(QStringLiteral("kind")).toString(QStringLiteral("BackendError"));
        out.error = error.value(QStringLiteral("message"))
                        .toString(QStringLiteral("dwarfsctl reported an error"));
        return out;
    }

    const QJsonValue details = envelope.value(QStringLiteral("details"));
    if (!details.isObject()) {
        // parseEntries reports the same condition for the lookup path; keep the
        // wording identical so callers see one contract, not two.
        out.errorKind = QStringLiteral("MalformedEnvelope");
        out.error = QStringLiteral("dwarfsctl envelope has no details object");
        return out;
    }

    if (!parseEntries(envelope, &out)) {
        return out;
    }

    return out;
}

ListResult listImage(const QString &imagePath, int timeoutMs)
{
    // A cached listing for an unchanged image is served outright: this is what
    // makes a directory browse one call instead of one call plus one per entry.
    if (const CachedListing *cached = cachedListingFor(imagePath); cached && cached->directory.isEmpty()) {
        ListResult out;
        out.ok = true;
        out.entries = cached->entries;
        return out;
    }

    const CacheKey before = keyFor(imagePath);
    ListResult out = runDwarfsctl({QStringLiteral("ls"), imagePath}, timeoutMs);
    if (!(before == keyFor(imagePath))) {
        out.ok = false;
        out.entries.clear();
        out.errorKind = QStringLiteral("SourceChanged");
        out.error = QStringLiteral("The image changed while its contents were being read. Try again.");
        return out;
    }
    if (out.ok) remember(before, out.entries);
    return out;
}

ListResult listDirectory(const QString &imagePath, const QString &innerPath, int timeoutMs)
{
    const QString directory = innerPath.isEmpty() ? QStringLiteral("/") : innerPath;
    if (const CachedListing *cached = cachedListingFor(imagePath);
        cached && cached->directory == directory) {
        ListResult result;
        result.ok = true;
        result.entries = cached->entries;
        return result;
    }
    const CacheKey before = keyFor(imagePath);
    auto result = runDwarfsctl({QStringLiteral("ls"), QStringLiteral("--path"), directory,
                               QStringLiteral("--children-only"), imagePath}, timeoutMs);
    if (!(before == keyFor(imagePath))) {
        result.ok = false;
        result.entries.clear();
        result.errorKind = QStringLiteral("SourceChanged");
        result.error = QStringLiteral("The image changed while its contents were being read. Try again.");
    }
    if (result.ok) remember(before, result.entries, directory);
    return result;
}

ListResult lookupEntry(const QString &imagePath, const QString &innerPath, int timeoutMs)
{
    const QString want = innerPath.isEmpty() ? QStringLiteral("/") : innerPath;

    // A directory-scoped cache can confirm a hit, but a miss may refer to
    // an entry outside that directory and needs an exact lookup.
    if (const CachedListing *cached = cachedListingFor(imagePath)) {
        const int index = cached->byPath.value(want, -1);
        if (index >= 0 || cached->directory.isEmpty()) {
            ListResult out;
            if (index < 0) {
                out.errorKind = QStringLiteral("InvalidPath");
                out.error = QStringLiteral("no such path in image: %1").arg(want);
            } else {
                out.ok = true;
                out.entries.append(cached->entries.at(index));
            }
            return out;
        }
    }

    // Cold path: narrow the listing to the one entry instead of the whole tree.
    const CacheKey before = keyFor(imagePath);
    ListResult out = runDwarfsctl({QStringLiteral("ls"), QStringLiteral("--path"), want,
        QStringLiteral("--entry-only"), imagePath}, timeoutMs);
    if (!(before == keyFor(imagePath))) {
        out.ok = false;
        out.entries.clear();
        out.errorKind = QStringLiteral("SourceChanged");
        out.error = QStringLiteral("The image changed while its contents were being read. Try again.");
    }
    return out;
}

void clearListingCache()
{
    listingCache().clear();
}

QVector<ListedEntry> childrenOf(const QVector<ListedEntry> &entries, const QString &innerPath)
{
    const QString prefix = (innerPath == QLatin1String("/") || innerPath.isEmpty())
        ? QStringLiteral("/")
        : innerPath + QLatin1Char('/');

    QVector<ListedEntry> out;
    for (const ListedEntry &entry : entries) {
        if (entry.path == QLatin1String("/")) {
            continue; // the root is never its own child
        }
        if (!entry.path.startsWith(prefix)) {
            continue;
        }
        // Direct children only: nothing after the prefix may be a separator.
        if (entry.path.indexOf(QLatin1Char('/'), prefix.size()) != -1) {
            continue;
        }
        out.append(entry);
    }
    return out;
}

const ListedEntry *entryAt(const QVector<ListedEntry> &entries, const QString &innerPath)
{
    const QString want = innerPath.isEmpty() ? QStringLiteral("/") : innerPath;
    for (const ListedEntry &entry : entries) {
        if (entry.path == want) {
            return &entry;
        }
    }
    return nullptr;
}

} // namespace DwarfsKio
