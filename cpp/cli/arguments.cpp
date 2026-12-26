// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.h"
#include <set>
#include <charconv>
namespace ctl {
struct CommandSpec {
  int min, max;
  std::set<std::string> values, flags, repeats;
};
static const std::map<std::string, CommandSpec> commands{
    {"build",
     {1,
      1,
      {"output", "compression", "mkdwarfs-arg", "preview-stage", "publish-preview", "expected-size"},
      {"force", "overwrite-output", "yes", "dry-run", "preview"},
      {"mkdwarfs-arg"}}},
    {"ls", {1, 1, {"path"}, {"children-only", "entry-only"}, {}}},
    {"cat", {3, 3, {"output-mode", "max-bytes"}, {"force"}, {}}},
    {"find", {1, 1, {"name", "offset", "type"}, {}, {}}},
    {"peek", {1, 1, {}, {}, {}}},
    {"usage", {1, 1, {}, {}, {}}},
    {"extract", {2, 2, {"arg", "path"}, {}, {"arg", "path"}}},
    {"fsck", {1, 1, {"arg"}, {}, {"arg"}}},
    {"doctor", {0, 0, {}, {}, {}}},
    {"status", {0, 1, {}, {}, {}}},
    {"mount", {1, 1, {}, {}, {}}},
    {"mount list", {0, 0, {}, {}, {}}},
    {"mount status", {1, 1, {}, {}, {}}},
    {"mount registry-path", {0, 0, {}, {}, {}}},
    {"unmount", {0, 1, {"mountpoint", "image"}, {}, {}}},
    {"unmount all", {0, 0, {}, {}, {}}},
    {"unmount last", {0, 0, {}, {}, {}}},
    {"checksum export", {1, 1, {"algo", "output"}, {}, {}}},
    {"checksum verify", {1, 1, {"algo", "input", "dir"}, {}, {}}},
    {"config show", {0, 0, {"section"}, {}, {}}},
    {"config set", {2, 14, {}, {}, {}}},
    {"config mkdwarfs-profiles list", {0, 0, {}, {"all"}, {}}},
    {"config mkdwarfs-profiles get", {1, 1, {}, {}, {}}},
    {"config mkdwarfs-profiles set", {1, 1, {"arg"}, {}, {"arg"}}},
    {"config mkdwarfs-profiles delete", {1, 1, {}, {}, {}}},
    {"config mkdwarfs-profiles validate", {0, 0, {"arg"}, {}, {"arg"}}},
    {"mkdwarfs schema", {0, 0, {}, {"include-long-help"}, {}}},
    {"mkdwarfs estimate", {1, 1, {}, {}, {}}},
    {"mkdwarfs recommend", {1, 1, {"goal", "cache"}, {}, {}}},
    {"tools schema", {0, 0, {}, {}, {}}}};
std::vector<std::string> command_paths() {
  std::vector<std::string> out;
  for (auto const &[c, s] : commands)
    out.push_back(c);
  return out;
}
Input parse(QStringList const &raw) {
  Input in;
  std::vector<std::string> tokens;
  // Consume global options while respecting pass-through values beginning '-'.
  std::set<std::string> valued{"--compress"};
  for (const auto &[name, spec] : commands)
    for (const auto &value : spec.values)
      valued.insert("--" + value);
  bool literal = false;
  for (int i = 0; i < raw.size(); ++i) {
    auto t = str(raw[i]);
    if (t == "--")
      literal = true;
    if (literal) {
      tokens.push_back(t);
      continue;
    }
    if (t == "--version" || t == "-V") {
      in.meta = MetaCommand::Version;
      return in;
    }
    if (t == "--help" || t == "-h") {
      in.meta = MetaCommand::Help;
      return in;
    }
    auto eq = t.find('=');
    auto k = t.substr(0, eq);
    if (k == "--config") {
      if (in.has("config"))
        throw Error(2, "duplicate option --config");
      auto v = eq != std::string::npos
                   ? t.substr(eq + 1)
                   : (i + 1 < raw.size()
                          ? str(raw[++i])
                          : throw Error(2, "--config requires a value"));
      in.options["config"] = {v};
    } else if (t == "--verbose")
      in.options["verbose"] = {"true"};
    else {
      tokens.push_back(t);
      if (valued.contains(k) && eq == std::string::npos && i + 1 < raw.size())
        tokens.push_back(str(raw[++i]));
    }
  }
  if (tokens.empty())
    throw Error(2, "expected a command; use --help");
  size_t count = 0;
  for (auto const &[name, spec] : commands) {
    std::string joined;
    for (size_t n = 0; n < std::min<size_t>(3, tokens.size()); ++n) {
      if (n)
        joined += ' ';
      joined += tokens[n];
      if (joined == name && n + 1 > count) {
        in.command = name;
        count = n + 1;
      }
    }
  }
  if (!count)
    throw Error(2, "unknown or incomplete command: " + tokens[0]);
  auto const &spec = commands.at(in.command);
  bool positional = false;
  for (size_t i = count; i < tokens.size(); ++i) {
    auto t = tokens[i];
    if (!positional && t == "--") {
      positional = true;
      continue;
    }
    if (!positional && t.starts_with('-')) {
      auto eq = t.find('=');
      auto key = t.substr(0, eq);
      if (!key.starts_with("--"))
        throw Error(2, "unknown option: " + key);
      key.erase(0, 2);
      if (key == "compress")
        key = "compression";
      if (!spec.values.contains(key) && !spec.flags.contains(key))
        throw Error(2, "unknown option --" + key);
      if (in.has(key) && !spec.repeats.contains(key))
        throw Error(2, "duplicate option --" + key);
      if (spec.flags.contains(key)) {
        if (eq != std::string::npos)
          throw Error(2, "flag takes no value: " + key);
        in.options[key] = {"true"};
      } else {
        auto value = eq != std::string::npos
                         ? t.substr(eq + 1)
                         : (i + 1 < tokens.size()
                                ? tokens[++i]
                                : throw Error(2, "missing value for --" + key));
        in.options[key].push_back(value);
      }
    } else
      in.positions.push_back(t);
  }
  if (in.positions.size() < static_cast<size_t>(spec.min) ||
      in.positions.size() > static_cast<size_t>(spec.max))
    throw Error(2, "wrong number of arguments for " + in.command);
  if (in.command == "find") {
    const auto type = in.get("type", "all");
    if (type != "all" && type != "file" && type != "folder")
      throw Error(2, "--type must be all, file or folder");
    const auto offset = in.get("offset", "0");
    size_t start{};
    const auto end = offset.data() + offset.size();
    const auto parsed = std::from_chars(offset.data(), end, start);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
      throw Error(2, "--offset must be a non-negative integer");
    const auto name = in.get("name");
    if (name.size() > 4096 || name.find('/') != std::string::npos || qs(name).trimmed().isEmpty())
      throw Error(2, "--name requires a filename search term without slashes (up to 4096 UTF-8 bytes)");
  }
  if (in.command == "extract" && in.has("path") && in.has("arg"))
    throw Error(2, "--path cannot be combined with --arg");
  if (in.command == "config set" && in.positions.size() % 2 != 0)
    throw Error(2, "config set requires KEY VALUE pairs");
  if (in.command == "build" && !in.has("output"))
    throw Error(2, "--output is required");
  if (in.command == "build" && in.has("preview") && in.has("dry-run"))
    throw Error(2, "--preview cannot be combined with --dry-run");
  if (in.command == "build" && in.has("preview-stage") && !in.has("preview"))
    throw Error(2, "--preview-stage requires --preview");
  if (in.command == "build" && in.has("publish-preview") &&
      (in.has("preview") || in.has("dry-run") || !in.has("expected-size")))
    throw Error(2, "--publish-preview requires --expected-size and cannot be combined with preview or dry-run");
  if (in.command == "build" && in.has("expected-size") && !in.has("publish-preview"))
    throw Error(2, "--expected-size requires --publish-preview");
  if (in.command.starts_with("checksum") && !in.has("algo"))
    throw Error(2, "--algo is required");
  if (in.command == "checksum verify" && !in.has("input"))
    throw Error(2, "--input is required");
  if (in.has("entry-only") && (!in.has("path") || in.has("children-only")))
    throw Error(
        2, "--entry-only requires --path and conflicts with --children-only");
  if (in.command == "unmount" &&
      in.positions.size() + in.has("image") + in.has("mountpoint") != 1)
    throw Error(2, "specify one unmount target");
  return in;
}
} // namespace ctl
