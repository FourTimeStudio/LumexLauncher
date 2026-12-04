// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "worlds.hpp"

#include <algorithm>
#include <ctime>

#include "archive.hpp"

namespace ftl {

bool safe_entry_name(const std::string& n) {
  if (n.empty() || n.size() > 200 || n == "." || n == "..") return false;
  if (n.find_first_of("/\\") != std::string::npos || n.find("..") != std::string::npos) return false;
  return n.find(':') == std::string::npos;
}

fs::path backups_dir(const Instance& inst) { return inst.dir() / "backups"; }

static int64_t to_unix(const fs::file_time_type& t) {
  using namespace std::chrono;
  auto s = time_point_cast<system_clock::duration>(t - fs::file_time_type::clock::now() + system_clock::now());
  return duration_cast<seconds>(s.time_since_epoch()).count();
}

std::vector<WorldInfo> list_worlds(const Instance& inst) {
  std::vector<WorldInfo> out;
  std::error_code ec;
  fs::path saves = inst.gameDir() / "saves";
  for (auto& e : fs::directory_iterator(saves, ec)) {
    if (!e.is_directory(ec) || !fs::exists(e.path() / "level.dat", ec)) continue;
    WorldInfo w;
    w.name = e.path().filename().string();
    int64_t newest = 0;
    for (auto it = fs::recursive_directory_iterator(e.path(), ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (!it->is_regular_file(ec)) continue;
      w.sizeBytes += (int64_t)it->file_size(ec);
      newest = std::max(newest, to_unix(it->last_write_time(ec)));
    }
    ec.clear();
    w.mtime = newest;
    out.push_back(w);
  }
  std::sort(out.begin(), out.end(), [](const WorldInfo& a, const WorldInfo& b) { return a.mtime > b.mtime; });
  return out;
}

std::vector<BackupInfo> list_backups(const Instance& inst) {
  std::vector<BackupInfo> out;
  std::error_code ec;
  for (auto& e : fs::directory_iterator(backups_dir(inst), ec)) {
    if (!e.is_regular_file(ec) || !ends_with(lower(e.path().filename().string()), ".zip")) continue;
    BackupInfo b;
    b.file = e.path().filename().string();
    b.world = b.file.substr(0, b.file.size() - 4);
    size_t dash = b.world.rfind('-');          // name-YYYYmmdd-HHMMSS
    if (dash != std::string::npos) { dash = b.world.rfind('-', dash - 1); if (dash != std::string::npos) b.world = b.world.substr(0, dash); }
    b.sizeBytes = (int64_t)e.file_size(ec);
    b.mtime = to_unix(e.last_write_time(ec));
    out.push_back(b);
  }
  std::sort(out.begin(), out.end(), [](const BackupInfo& a, const BackupInfo& b) { return a.mtime > b.mtime; });
  return out;
}

std::vector<ScreenshotInfo> list_screenshots(const Instance& inst) {
  std::vector<ScreenshotInfo> out;
  std::error_code ec;
  for (auto& e : fs::directory_iterator(inst.gameDir() / "screenshots", ec)) {
    if (!e.is_regular_file(ec)) continue;
    std::string l = lower(e.path().filename().string());
    if (!ends_with(l, ".png") && !ends_with(l, ".jpg") && !ends_with(l, ".jpeg")) continue;
    out.push_back({e.path(), to_unix(e.last_write_time(ec))});
  }
  std::sort(out.begin(), out.end(), [](const ScreenshotInfo& a, const ScreenshotInfo& b) { return a.mtime > b.mtime; });
  return out;
}

bool backup_world(const Instance& inst, const std::string& world, Progress* p, std::string* err) {
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  if (!safe_entry_name(world)) return fail("bad world name");
  fs::path src = inst.gameDir() / "saves" / world;
  std::error_code ec;
  if (!fs::is_directory(src, ec)) return fail("world not found");
  std::vector<ZipItem> items;
  for (auto it = fs::recursive_directory_iterator(src, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (!it->is_regular_file(ec)) continue;
    if (it->path().filename() == "session.lock") continue;  // held open by the game
    items.push_back({world + "/" + fs::relative(it->path(), src, ec).generic_string(), "", it->path()});
  }
  if (items.empty()) return fail("world is empty");
  std::time_t t = std::time(nullptr);
  char stamp[32];
  std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", std::localtime(&t));
  fs::path out = backups_dir(inst) / (world + "-" + stamp + ".zip");
  if (p) p->set_msg("Backing up " + world);
  bool ok = zip_create(out, items, err);
  if (ok && p) p->frac = 1;
  return ok;
}

bool restore_backup(const Instance& inst, const std::string& backupFile, std::string* restoredAs, std::string* err) {
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  if (!safe_entry_name(backupFile)) return fail("bad backup name");
  fs::path zip = backups_dir(inst) / backupFile;
  fs::path tmp = inst.dir() / "tmp-restore";
  std::error_code ec;
  fs::remove_all(tmp, ec);
  std::string e;
  if (!unzip(zip, tmp, &e)) return fail(e);
  bool any = false;
  for (auto& d : fs::directory_iterator(tmp, ec)) {
    if (!d.is_directory(ec)) continue;
    std::string name = d.path().filename().string();
    if (!safe_entry_name(name)) continue;
    fs::path dest = inst.gameDir() / "saves" / name;
    std::string finalName = name;
    for (int n = 1; fs::exists(dest, ec); n++) {
      finalName = name + " (restored" + (n > 1 ? " " + std::to_string(n) : "") + ")";
      dest = inst.gameDir() / "saves" / finalName;
    }
    fs::create_directories(dest.parent_path(), ec);
    fs::rename(d.path(), dest, ec);
    if (ec) { fs::copy(d.path(), dest, fs::copy_options::recursive, ec); }
    if (ec) { fs::remove_all(tmp, ec); return fail("cannot restore: " + ec.message()); }
    if (restoredAs) *restoredAs = finalName;
    any = true;
  }
  fs::remove_all(tmp, ec);
  return any ? true : fail("backup contains no world");
}

bool delete_world(const Instance& inst, const std::string& world) {
  if (!safe_entry_name(world)) return false;
  std::error_code ec;
  fs::path d = inst.gameDir() / "saves" / world;
  if (!fs::is_directory(d, ec)) return false;
  fs::remove_all(d, ec);
  return !ec;
}
bool delete_backup(const Instance& inst, const std::string& backupFile) {
  if (!safe_entry_name(backupFile) || !ends_with(lower(backupFile), ".zip")) return false;
  std::error_code ec;
  return fs::remove(backups_dir(inst) / backupFile, ec);
}

}  // namespace ftl
