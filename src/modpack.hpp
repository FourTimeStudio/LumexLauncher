// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Modrinth modpacks (.mrpack): import into a new instance, export an instance.
#pragma once
#include <map>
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

// ---- CurseForge modpacks (.zip with manifest.json) ----
struct CfPackFile { int64_t projectId = 0, fileId = 0; bool required = true; };
struct CfPackInfo {
  std::string name, version, author, mcVersion, loaderVersion, overrides = "overrides";
  Loader loader = Loader::Vanilla;
  std::vector<CfPackFile> files;
};
// Pure parser (tested): minecraft.version, modLoaders ("forge-47.2.0", "fabric-0.15.7", ...), files, overrides folder.
bool parse_curseforge_manifest(const json& manifest, CfPackInfo& out, std::string* err);
// Game sub-folder for a CurseForge class id: 6 mods, 12 resource packs, 6552 shaders, anything else "mods".
std::string cf_class_folder(int classId);
// CDN address used when the API gives no downloadUrl (the author disabled third-party downloads).
std::string cf_cdn_url(int64_t fileId, const std::string& fileName);
// Pure (tested): joins the API answers for POST /mods/files and POST /mods into download items
// (path relative to the game folder). Files the API did not return are listed in `missing` (as ids).
bool resolve_cf_files(const CfPackInfo& info, const json& filesData, const json& modsData,
                      std::vector<DlItem>& items, std::vector<std::string>& missing, std::string* err);
// Imports a .mrpack or a CurseForge pack (detected by the file inside). `cfKey` is only needed for CurseForge packs.
bool import_modpack(const fs::path& pack, const std::string& cfKey, Progress* p, Instance& out, std::string* err);

// Builds a new instance folder from a .mrpack (safe on a worker thread: it does NOT touch the
// instance list - call instances().adopt(out) on the UI thread afterwards). Cleans up on failure.
bool import_mrpack(const fs::path& pack, Progress* p, Instance& out, std::string* err);
// Writes a .mrpack containing the instance's mods, config and packs as overrides.
bool export_mrpack(const Instance& inst, const fs::path& out, Progress* p, std::string* err);
// Builds the modrinth.index.json for an instance (tested).
json build_mrpack_index(const Instance& inst);

// ---- what a modpack put into an instance (for updating it later) ----
// Stored as <instance>/pack.json. `files` maps a path relative to the game folder to the sha1 the pack delivered
// (empty for files in mods/, resourcepacks/ and shaderpacks/, which an update always replaces).
struct PackState {
  std::string source;          // "modrinth" | "curseforge" | "" (imported from a file: no update source)
  std::string projectId, versionName, versionNumber, date;
  std::map<std::string, std::string> files;
  bool updatable() const { return !source.empty() && !projectId.empty(); }
};
bool load_pack_state(const Instance& inst, PackState& out);
bool save_pack_state(const Instance& inst, const PackState& st);
bool pack_state_to_json_roundtrip_ok(const PackState& st);   // test helper
json pack_state_to_json(const PackState& st);
PackState pack_state_from_json(const json& j);

// Pure planning (tested; reads the game folder to detect user edits). Paths are relative to the game folder.
struct PackUpdatePlan {
  std::vector<std::string> remove;   // old pack files the new version no longer has
  std::vector<std::string> write;    // new / changed files to copy in (destination may get ".disabled", see apply)
  std::vector<std::string> keep;     // pack files the user changed: left alone
};
PackUpdatePlan plan_pack_update(const PackState& oldSt, const PackState& newSt, const fs::path& gameDir);

}  // namespace ftl
