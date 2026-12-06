// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Modpack discovery: search Modrinth / CurseForge for modpacks, list their releases, download and import one.
#pragma once
#include "mods.hpp"
#include "modpack.hpp"

namespace ftl {

struct PackVersion {
  ModSource source = ModSource::Modrinth;
  std::string projectId, name, number, type, date;   // type: "release" | "beta" | "alpha"
  std::string filename, url, sha1;                    // the .mrpack (Modrinth) or client .zip (CurseForge)
  std::vector<std::string> gameVersions;              // Minecraft versions it supports
  std::vector<std::string> loaders;                   // lower-case: "fabric", "forge", ...
};

// Pure helpers (tested)
std::string modrinth_pack_facets(const std::string& mc);
// Newest first; versions without a usable file are dropped. Server packs are skipped.
std::vector<PackVersion> parse_modrinth_pack_versions(const json& versions, const std::string& projectId);
std::vector<PackVersion> parse_curseforge_pack_files(const json& response, const std::string& modId);
// Index of the version to install by default: the newest release (else newest of anything); -1 if empty.
int pick_default_pack_version(const std::vector<PackVersion>& v);
// "1.20.1, 1.20" / "1.20.1 +3" style summary for a version row.
std::string pack_versions_label(const PackVersion& v);

// Network (throw std::runtime_error with readable text)
SearchResult search_modpacks(ModSource src, const std::string& query, const std::string& mc, int offset, int limit,
                             ModSort sort, const std::string& curseforgeKey);
std::vector<PackVersion> list_pack_versions(ModSource src, const std::string& projectId, const std::string& mc, const std::string& curseforgeKey);

// Downloads the pack to the cache folder, imports it as a new instance (not touching the instance list:
// call instances().adopt(out) on the UI thread) and removes the download. Safe on a worker thread.
bool install_pack(const PackVersion& v, const std::string& curseforgeKey, Progress* p, Instance& out, std::string* err);

// ---- updating an installed modpack ----
// Pure (tested). Index of the installed release in a version list (by version number / name), -1 if unknown.
int find_installed_pack_version(const std::vector<PackVersion>& v, const PackState& st);
// Pure (tested). Newer than the installed one: a later publish date (ISO yyyy-mm-dd compares as text).
bool pack_version_newer(const PackVersion& v, const PackState& st);
// Pure (tested). Index of the newest release (else newest) that is newer than the installed one; -1 if none.
int pick_pack_update(const std::vector<PackVersion>& v, const PackState& st);

struct PackUpdateReport { int removed = 0, written = 0, kept = 0; bool mcChanged = false; };
// Blocking; safe on a worker thread (does not touch the instance list). Installs `v` over `inst` and returns the changed
// copy in `out` - the caller stores it with `*instances().find(id) = out` on the UI thread. Files the pack did not
// deliver (your own mods, worlds, options) are never touched; pack files you edited are kept.
bool update_pack(const Instance& inst, const PackVersion& v, const std::string& curseforgeKey, Progress* p,
                 Instance& out, PackUpdateReport* report, std::string* err);

}  // namespace ftl
