// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Modrinth modpacks (.mrpack): import into a new instance, export an instance.
#pragma once
#include "http.hpp"
#include "instance.hpp"

namespace ftl {

struct MrpackInfo {
  std::string name, versionId, mcVersion, loaderVersion;
  Loader loader = Loader::Vanilla;
  std::vector<DlItem> files;   // path is relative to the game folder
};
// Pure parser (tested). Rejects unsafe paths and unsupported loaders.
bool parse_mrpack_index(const json& idx, MrpackInfo& out, std::string* err);
// True if `rel` is a safe relative path (no "..", not absolute, no drive letter).
bool safe_relative_path(const std::string& rel);

// Builds a new instance folder from a .mrpack (safe on a worker thread: it does NOT touch the
// instance list - call instances().adopt(out) on the UI thread afterwards). Cleans up on failure.
bool import_mrpack(const fs::path& pack, Progress* p, Instance& out, std::string* err);
// Writes a .mrpack containing the instance's mods, config and packs as overrides.
bool export_mrpack(const Instance& inst, const fs::path& out, Progress* p, std::string* err);
// Builds the modrinth.index.json for an instance (tested).
json build_mrpack_index(const Instance& inst);

}  // namespace ftl
