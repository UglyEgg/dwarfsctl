// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core.h"
#include <algorithm>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <zstd.h>

namespace ctl {
// An opt-in probe of compressibility, independent of the selected build
// profile. Keep the paths and file contents in this process only.
class CompressionSample {
  struct Member {
    fs::path path;
    uint64_t start;
    uint64_t size;
  };
  std::vector<Member> members;
  uint64_t total = 0;
  size_t pathBytes = 0;
  bool incomplete = false;

  struct Descriptor {
    int fd;
    explicit Descriptor(int value) : fd(value) {}
    Descriptor(Descriptor const &) = delete;
    Descriptor &operator=(Descriptor const &) = delete;
    ~Descriptor() {
      if (fd >= 0)
        ::close(fd);
    }
  };

  Descriptor dir;

  static bool readWindow(int dir, Member const &file, uint64_t offset,
                         char *buffer, size_t length) {
    // A directory or file may have been replaced since the metadata scan.
    // Never follow a link or wait on a FIFO when opening sampled content.
    open_how how{};
    how.flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW | O_NOCTTY;
    how.resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS;
    Descriptor input{static_cast<int>(
        ::syscall(SYS_openat2, dir, file.path.c_str(), &how, sizeof(how)))};
    struct stat before{}, after{};
    if (input.fd < 0 || fstat(input.fd, &before) || !S_ISREG(before.st_mode) ||
        before.st_size < 0 || uint64_t(before.st_size) != file.size)
      return false;
    size_t done = 0;
    while (done < length) {
      cancellation_point();
      auto n = pread(input.fd, buffer + done, length - done, offset + done);
      if (n <= 0)
        return false;
      done += n;
    }
    return !fstat(input.fd, &after) && before.st_size == after.st_size &&
           before.st_ctim.tv_sec == after.st_ctim.tv_sec &&
           before.st_ctim.tv_nsec == after.st_ctim.tv_nsec;
  }

public:
  explicit CompressionSample(fs::path const &root)
      : dir(::open(root.c_str(),
                   O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW | O_PATH)) {
    if (dir.fd < 0)
      throw Error(4, "cannot open source folder");
  }

  void include(fs::path path, uint64_t size) {
    if (incomplete || pathBytes + path.native().size() > 8 * 1024 * 1024 ||
        size > UINT64_MAX - total) {
      incomplete = true;
      return;
    }
    pathBytes += path.native().size();
    members.push_back({std::move(path), total, size});
    total += size;
  }
  bool limited() const { return incomplete; }

  J measure() {
    constexpr size_t capacity = 128 * 1024;
    constexpr uint64_t windows = 64;
    std::vector<char> data(capacity), output(ZSTD_compressBound(capacity));
    uint64_t sampled = 0, fast = 0, balanced = 0, files = 0;
    auto file = members.begin();
    auto last = members.end();
    // Divide the logical byte stream into equal strata, without multiplying
    // total by the index. Sample the middle file of each stratum, avoiding
    // overlap even for one large file. No file data is written to disk.
    const uint64_t stride =
        std::max<uint64_t>(1, total / windows + (total % windows != 0));
    for (uint64_t i = 0; i < windows && i <= total / stride; ++i) {
      cancellation_point();
      const auto begin = i * stride;
      if (begin >= total)
        break;
      const auto end = begin + std::min(stride, total - begin);
      const auto midpoint = begin + (end - begin) / 2;
      while (file != members.end() && file->start + file->size <= midpoint)
        ++file;
      if (file == members.end())
        break;
      const auto first = std::max(begin, file->start);
      const auto limit = std::min(end, file->start + file->size);
      const auto length = std::min<uint64_t>(capacity, limit - first);
      const auto offset = first + (limit - first - length) / 2 - file->start;
      if (!readWindow(dir.fd, *file, offset, data.data(), length)) {
        incomplete = true;
        continue;
      }
      auto probe = [&](int level) {
        auto size = ZSTD_compress(output.data(), output.size(), data.data(),
                                  length, level);
        if (ZSTD_isError(size))
          throw Error(9, "compression test failed");
        return std::min<uint64_t>(size, length);
      };
      fast += probe(1);
      balanced += probe(6);
      sampled += length;
      if (last != file)
        ++files;
      last = file;
    }
    cancellation_point();
    return {{"sampled_bytes", sampled},
            {"sampled_files", files},
            {"fast_bytes", fast},
            {"balanced_bytes", balanced}};
  }
};
} // namespace ctl
