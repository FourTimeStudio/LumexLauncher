// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "packfiles.hpp"

#include <algorithm>

#include "worlds.hpp"

namespace ftl {

fs::path pack_folder(const Instance& inst, PackKind kind, const std::string& world) {
  switch (kind) {
    case PackKind::Resource: return inst.gameDir() / "resourcepacks";
    case PackKind::Shader: return inst.gameDir() / "shaderpacks";
    case PackKind::Data:
      if (!safe_entry_name(world)) return {};
      return inst.gameDir() / "saves" / fs::u8path(world) / "datapacks";
  }
  return {};
}

bool is_pack_entry_name(const std::string& name, bool isDir) {
  if (name.empty() || name[0] == '.') return false;
  return isDir || ends_with(lower(name), ".zip");
}

static int64_t tree_size(const fs::path& p) {
  std::error_code ec;
  int64_t n = 0;
  for (auto it = fs::recursive_directory_iterator(p, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
    if (it->is_regular_file(ec)) n += (int64_t)it->file_size(ec);
  return n;
}

static int64_t mtime_s(const fs::path& p) {
  std::error_code ec;
  auto t = fs::last_write_time(p, ec);
  if (ec) return 0;
  return std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch() - fs::file_time_type::clock::now().time_since_epoch() +
                                                          std::chrono::system_clock::now().time_since_epoch()).count();
}

std::vector<PackEntry> list_pack_entries(const Instance& inst, PackKind kind, const std::string& world) {
  std::vector<PackEntry> out;
  fs::path dir = pack_folder(inst, kind, world);
  std::error_code ec;
  if (dir.empty() || !fs::is_directory(dir, ec)) return out;
  for (auto& e : fs::directory_iterator(dir, ec)) {
    std::error_code ec2;
    bool isDir = e.is_directory(ec2);
    std::string name = e.path().filename().u8string();
    if (!is_pack_entry_name(name, isDir)) continue;
    PackEntry pe;
    pe.name = name;
    pe.isDir = isDir;
    pe.sizeBytes = isDir ? tree_size(e.path()) : (int64_t)e.file_size(ec2);
    pe.mtime = mtime_s(e.path());
    out.push_back(pe);
  }
  std::sort(out.begin(), out.end(), [](const PackEntry& a, const PackEntry& b) { return a.mtime != b.mtime ? a.mtime > b.mtime : a.name < b.name; });
  return out;
}

bool delete_pack_entry(const Instance& inst, PackKind kind, const std::string& name, const std::string& world) {
  if (!safe_entry_name(name)) return false;
  fs::path dir = pack_folder(inst, kind, world);
  if (dir.empty()) return false;
  fs::path target = dir / fs::u8path(name);
  std::error_code ec;
  if (!fs::exists(target, ec)) return false;
  fs::remove_all(target, ec);
  return !ec;
}

}  // namespace ftl
