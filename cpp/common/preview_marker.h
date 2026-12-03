// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace dwarfsctl {
inline constexpr char previewMarkerName[] = ".dwarfsctl-preview-lease";
inline constexpr char previewMarkerContents[] = "DwarFSctl preview lease v1\n";

// Document portals can hide the sticky bit even after a successful fchmod.
// A private regular-file marker preserves provenance on those filesystems;
// the directory's shared/exclusive flock still protects live previews.
inline bool validPreviewMarker(int directory)
{
    const int fd = ::openat(directory, previewMarkerName, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat info {};
    char contents[sizeof(previewMarkerContents)] {};
    const bool valid = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode)
        && info.st_uid == ::geteuid() && info.st_nlink == 1
        && (info.st_mode & 0777) == 0600
        && info.st_size == sizeof(previewMarkerContents) - 1
        && ::pread(fd, contents, sizeof(contents), 0) == sizeof(previewMarkerContents) - 1
        && std::memcmp(contents, previewMarkerContents, sizeof(previewMarkerContents) - 1) == 0;
    ::close(fd);
    return valid;
}

inline bool createPreviewMarker(int directory)
{
    const int fd = ::openat(directory, previewMarkerName,
        O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    size_t written = 0;
    while (written < sizeof(previewMarkerContents) - 1) {
        const auto count = ::write(fd, previewMarkerContents + written,
            sizeof(previewMarkerContents) - 1 - written);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        written += static_cast<size_t>(count);
    }
    ::close(fd);
    return written == sizeof(previewMarkerContents) - 1 && validPreviewMarker(directory);
}
}
