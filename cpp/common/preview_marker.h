// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cerrno>
#include <cstring>
#include <string>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace dwarfsctl {
inline constexpr char previewMarkerName[] = ".dwarfsctl-preview-lease";
inline std::string previewMarkerContents(int directory)
{
    struct stat info {};
    if (::fstat(directory, &info) != 0 || !S_ISDIR(info.st_mode)) return {};
    // Locks on portal aliases and native paths need not share an inode. Bind
    // recovery to this view so another alias cannot reclaim a live preview.
    return "DwarFSctl preview lease v1\n"
        + std::to_string(static_cast<unsigned long long>(info.st_dev)) + ":"
        + std::to_string(static_cast<unsigned long long>(info.st_ino)) + "\n";
}

inline bool hasPreviewMarker(int directory)
{
    struct stat info {};
    return ::fstatat(directory, previewMarkerName, &info, AT_SYMLINK_NOFOLLOW) == 0
        || errno != ENOENT;
}

// Document portals can hide the sticky bit even after a successful fchmod.
// A private regular-file marker preserves provenance on those filesystems;
// the directory's shared/exclusive flock still protects live previews.
inline bool validPreviewMarker(int directory)
{
    const auto expected = previewMarkerContents(directory);
    if (expected.empty()) return false;
    const int fd = ::openat(directory, previewMarkerName, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat info {};
    char contents[128] {};
    const bool valid = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode)
        && info.st_uid == ::geteuid() && info.st_nlink == 1
        && (info.st_mode & 0777) == 0600
        && expected.size() <= sizeof(contents)
        && info.st_size == static_cast<off_t>(expected.size())
        && ::pread(fd, contents, sizeof(contents), 0) == static_cast<ssize_t>(expected.size())
        && std::memcmp(contents, expected.data(), expected.size()) == 0;
    ::close(fd);
    return valid;
}

inline bool createPreviewMarker(int directory)
{
    const auto contents = previewMarkerContents(directory);
    if (contents.empty()) return false;
    const int fd = ::openat(directory, previewMarkerName,
        O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    size_t written = 0;
    while (written < contents.size()) {
        const auto count = ::write(fd, contents.data() + written,
            contents.size() - written);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        written += static_cast<size_t>(count);
    }
    ::close(fd);
    return written == contents.size() && validPreviewMarker(directory);
}
}
