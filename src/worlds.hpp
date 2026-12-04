// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Worlds (saves) of an instance: listing, zip backups, restore, delete. Screenshots listing.
#pragma once
#include "instance.hpp"

namespace ftl {

struct WorldInfo {
  std::string name;      // folder name inside saves/
  int64_t sizeBytes = 0;
  int64_t mtime = 0;     // unix seconds of the newest file
};
struct BackupInfo {
  std::string file;      // file name inside backups/
  std::string world;
  int64_t sizeBytes = 0;
  int64_t mtime = 0;
};
struct ScreenshotInfo {
  fs::path path;
  int64_t mtime = 0;
};

bool safe_entry_name(const std::string& n);  // single path component, no separators / ".."

std::vector<WorldInfo> list_worlds(const Instance& inst);                 // newest first
std::vector<BackupInfo> list_backups(const Instance& inst);               // newest first
std::vector<ScreenshotInfo> list_screenshots(const Instance& inst);       // newest first
fs::path backups_dir(const Instance& inst);

bool backup_world(const Instance& inst, const std::string& world, Progress* p, std::string* err);
// Restores into saves/. Never overwrites: an existing world keeps its name and the copy gets "(restored)".
bool restore_backup(const Instance& inst, const std::string& backupFile, std::string* restoredAs, std::string* err);
bool delete_world(const Instance& inst, const std::string& world);
bool delete_backup(const Instance& inst, const std::string& backupFile);

}  // namespace ftl
