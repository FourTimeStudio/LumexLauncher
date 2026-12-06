// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Resource packs, shader packs and data packs of an instance: list and delete.
#pragma once
#include "instance.hpp"

namespace ftl {

enum class PackKind { Resource, Shader, Data };

struct PackEntry {
  std::string name;      // file or folder name
  bool isDir = false;
  int64_t sizeBytes = 0;
  int64_t mtime = 0;     // unix seconds
};

// Folder holding the packs: resourcepacks/, shaderpacks/ or saves/<world>/datapacks/. Empty path for an unsafe world name.
fs::path pack_folder(const Instance& inst, PackKind kind, const std::string& world = "");
// True for things the game would show as a pack: .zip files and folders (data packs: also .zip only / folders).
bool is_pack_entry_name(const std::string& name, bool isDir);
// Newest first. Missing folder = empty list.
std::vector<PackEntry> list_pack_entries(const Instance& inst, PackKind kind, const std::string& world = "");
// Deletes one entry (zip or folder). Refuses names with separators / "..".
bool delete_pack_entry(const Instance& inst, PackKind kind, const std::string& name, const std::string& world = "");

}  // namespace ftl
