// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <dwarfs/reader/filesystem_v2.h>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/stat.h>

namespace comparison {
using Filesystem = dwarfs::reader::filesystem_v2;
using Inode = dwarfs::reader::inode_view;
using Json = nlohmann::json;

struct Identity {
  dev_t device;
  ino_t inode;
  off_t size;
  time_t seconds;
  long nanos;
  bool operator==(Identity const &) const = default;
};

inline Identity identity(char const *path) {
  struct stat st{};
  if (::stat(path, &st) || !S_ISREG(st.st_mode))
    throw std::invalid_argument("expected a regular image file");
  return {st.st_dev, st.st_ino, st.st_size, st.st_ctim.tv_sec,
          st.st_ctim.tv_nsec};
}

inline bool sameBytes(Filesystem const &left, Inode a, Filesystem const &right,
                      Inode b, uint64_t size) {
  std::array<char, 128 * 1024> x, y;
  for (uint64_t offset = 0; offset < size;) {
    auto count = std::min<uint64_t>(size - offset, x.size());
    auto fill = [&](Filesystem const &fs, Inode inode, char *buffer) {
      for (size_t done = 0; done < count;) {
        auto n = fs.read(inode.inode_num(), buffer + done, count - done,
                         offset + done);
        if (n <= 0 || static_cast<uint64_t>(n) > count - done)
          throw std::runtime_error("incomplete comparison read");
        done += n;
      }
    };
    fill(left, a, x.data());
    fill(right, b, y.data());
    if (!std::equal(x.begin(), x.begin() + count, y.begin()))
      return false;
    offset += count;
  }
  return true;
}

// Inode views borrow both open filesystems. Keep verification results only
// for the lifetime of this pair, independently of filters and page offsets.
class Index {
  Filesystem const &left;
  Filesystem const &right;
  bool verify;
  // Retain inode handles only while both readers live. Match exact stored
  // names.
  struct Match {
    std::array<std::optional<Inode>, 2> sides;
    std::optional<bool> equal;
  };
  std::map<std::string, Match> paths;

public:
  Index(Filesystem const &lhs, Filesystem const &rhs, bool content)
      : left(lhs), right(rhs), verify(content) {
    size_t pathBytes = 0;
    auto index = [&](Filesystem const &fs, size_t side) {
      auto visit = [&](auto entry) {
        auto path = entry.unix_path();
        if (path.empty() || path == "/")
          return;
        if (path.front() != '/')
          path.insert(0, 1, '/');
        if (path.size() > 65536 || path.find('\0') != std::string::npos)
          throw std::runtime_error("unsupported comparison path");
        (void)Json(path).dump(); // Reject non-UTF-8 even outside the result page.
        auto [it, inserted] = paths.try_emplace(path);
        if (inserted)
          pathBytes += path.size();
        if (paths.size() > 1000000 || pathBytes > 128 * 1024 * 1024)
          throw std::runtime_error("comparison index limit exceeded");
        auto &slot = it->second.sides[side];
        if (slot)
          throw std::runtime_error("duplicate image path");
        slot = entry.inode();
        if (!verify || side == 0)
          return;
        auto const &a = it->second.sides[0];
        if (a && a->is_regular_file() && slot->is_regular_file()) {
          auto size = left.getattr(*a).size();
          if (size >= 0 && size == right.getattr(*slot).size())
            it->second.equal = sameBytes(left, *a, right, *slot, size);
        }
      };
      // Read in physical order to avoid repeatedly decoding evicted blocks.
      // Report in path order independently of how each image was built.
      if (verify && side == 1)
        fs.walk_data_order(visit);
      else
        fs.walk(visit);
    };
    index(left, 0);
    index(right, 1);
  }

  Json page(size_t skip, std::string_view filter) const {
    size_t added = 0, removed = 0, changed = 0, unverified = 0, verified = 0,
           bytes = 0;
    Json rows = Json::array();
    bool truncated = false;
    for (auto const &[path, pair] : paths) {
      auto const &[a, b] = pair.sides;
      Json reasons = Json::array();
      if (!a)
        ++added;
      else if (!b)
        ++removed;
      else {
        auto x = left.getattr(*a), y = right.getattr(*b);
        if ((a->mode() & S_IFMT) != (b->mode() & S_IFMT))
          reasons.push_back("type");
        else if (a->is_regular_file()) {
          if (x.size() < 0 || y.size() < 0)
            throw std::runtime_error("invalid file size");
          if (x.size() != y.size())
            reasons.push_back("size");
          else if (!verify)
            ++unverified;
          else if (!pair.equal.value())
            reasons.push_back("content");
          else
            ++verified;
        } else if (a->is_symlink() && left.readlink(*a) != right.readlink(*b))
          reasons.push_back("target");
        else if ((S_ISBLK(a->mode()) || S_ISCHR(a->mode())) &&
                 x.rdev() != y.rdev())
          reasons.push_back("device");
        if ((a->mode() & 07777) != (b->mode() & 07777))
          reasons.push_back("permissions");
        if (x.uid() != y.uid() || x.gid() != y.gid())
          reasons.push_back("ownership");
        if (x.mtimespec() != y.mtimespec())
          reasons.push_back("mtime");
        if (reasons.empty())
          continue;
        ++changed;
      }
      const char *change = !a ? "added" : !b ? "removed" : "changed";
      if (filter != "all" && filter != change)
        continue;
      if (skip) {
        --skip;
        continue;
      }
      if (truncated)
        continue;
      auto kind = [](auto const &inode) {
        if (!inode)
          return "missing";
        if (inode->is_regular_file())
          return "file";
        if (inode->is_directory())
          return "directory";
        if (inode->is_symlink())
          return "link";
        return "special";
      };
      Json row = {{"path", path},
                  {"left", kind(a)},
                  {"right", kind(b)},
                  {"change", change},
                  {"reasons", reasons}};
      bytes += row.dump().size() + 1;
      if (rows.size() >= 500 || bytes > 2 * 1024 * 1024)
        truncated = true;
      else
        rows.push_back(std::move(row));
    }
    return {{"mode", verify ? "content" : "quick"},
            {"added", added},
            {"removed", removed},
            {"changed", changed},
            {"matching_entries", paths.size() - added - removed - changed},
            {"unverified_files", unverified},
            {"equal_content_files", verified},
            {"entries", std::move(rows)},
            {"truncated", truncated}};
  }
};

inline Json compare(Filesystem const &left, Filesystem const &right,
                    bool verify, size_t skip, std::string_view filter) {
  return Index(left, right, verify).page(skip, filter);

}
} // namespace comparison
