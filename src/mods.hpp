// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Mod browser: Modrinth + CurseForge, plus management of the installed mods folder.
#pragma once
#include <map>
#include <set>
#include "instance.hpp"

namespace ftl {

enum class ModSource { Modrinth, CurseForge };
enum class ContentType { Mod, ResourcePack, Shader };
const char* content_dir(ContentType t);   // "mods" | "resourcepacks" | "shaderpacks"

struct ModHit {
  ModSource source = ModSource::Modrinth;
  std::string id;           // Modrinth project id / CurseForge mod id
  std::string slug, title, author, summary, iconUrl, pageUrl;
  int64_t downloads = 0;
};
struct SearchResult {
  std::vector<ModHit> hits;
  int total = 0;
};
struct ModFile {
  std::string url, filename, sha1, versionName, projectId;
  std::vector<std::string> requiredDeps;  // project / mod ids
};

// One downloadable release of a project (for the "choose a version" dialog).
struct ModVersion {
  std::string name, number, type, date;   // type: "release" | "beta" | "alpha"
  ModFile file;
};
enum class ModSort { Relevance, Downloads, Updated, Newest };

// Throw std::runtime_error with readable messages on failure.
SearchResult search_modrinth(const std::string& query, const std::string& mc, Loader loader, int offset, int limit, ModSort sort, ContentType type = ContentType::Mod);
SearchResult search_curseforge(const std::string& query, const std::string& mc, Loader loader, int offset, int limit,
                               ModSort sort, const std::string& apiKey, ContentType type = ContentType::Mod);

bool find_modrinth_file(const std::string& projectId, const std::string& mc, Loader loader, ModFile& out, ContentType type = ContentType::Mod);
bool find_curseforge_file(const std::string& modId, const std::string& mc, Loader loader, const std::string& apiKey, ModFile& out, ContentType type = ContentType::Mod);

// Downloads the mod (and required dependencies) into the instance's mods folder; returns installed file names.
std::vector<std::string> install_mod(const Instance& inst, ModSource src, const std::string& projectId,
                                     const std::string& apiKey, Progress* p, ContentType type = ContentType::Mod,
                                     const ModFile* chosen = nullptr, bool withDeps = true);   // chosen: a specific version from list_mod_versions

struct InstalledMod {
  std::string file;      // file name inside mods/
  std::string name;      // best-effort display name
  std::string version;
  bool enabled = true;
  int64_t size = 0;
  std::string source;    // "Modrinth" | "CurseForge" | ""
};
std::vector<InstalledMod> list_installed_mods(const Instance& inst);
// Search box match (pure; tested): case-insensitive substring of the name, file name, version or source. `lowerQuery` is already lower-case.
bool installed_mod_matches(const InstalledMod& m, const std::string& lowerQuery);
bool set_mod_enabled(const Instance& inst, const std::string& file, bool enabled);
bool delete_mod(const Instance& inst, const std::string& file);

// Pure helpers (tested)
std::string modrinth_facets(const std::string& mc, Loader loader, ContentType type = ContentType::Mod);
int curseforge_loader_id(Loader l);
bool safe_mod_filename(const std::string& f, ContentType type = ContentType::Mod);

// ---- versions & dependencies ----
// Pure parsers (tested). Newest first; files that cannot be installed (bad name / no url) are dropped.
std::vector<ModVersion> parse_modrinth_versions(const json& versions, const std::string& projectId, ContentType type);
std::vector<ModVersion> parse_curseforge_files(const json& response, const std::string& modId, ContentType type);
// Network: every compatible release of a project for this instance.
std::vector<ModVersion> list_mod_versions(const Instance& inst, ModSource src, const std::string& projectId, const std::string& apiKey, ContentType type);
// Network: project id -> display name (best effort; unknown ids are simply missing).
std::map<std::string, std::string> project_titles(ModSource src, const std::vector<std::string>& ids, const std::string& apiKey);
// Project ids already installed in this instance through the launcher (mods-meta.json).
std::set<std::string> installed_project_ids(const Instance& inst, ContentType type = ContentType::Mod);

// ---- updates (Modrinth, matched by file hash) ----
struct ModUpdate {
  std::string file;         // current file name in mods/
  std::string newFilename, url, sha1, versionName, projectId;
  std::string source = "Modrinth";   // "Modrinth" | "CurseForge": recorded in mods-meta.json after the update
};
// Pure (tested): response of POST /version_files/update, keyed by the sha1 of the installed file.
std::vector<ModUpdate> parse_modrinth_updates(const json& resp, const std::map<std::string, std::string>& hashToFile);
// Network: asks Modrinth whether newer releases exist for the installed jars of this instance.
std::vector<ModUpdate> check_mod_updates(const Instance& inst);
// Pure (tested): the newest release (versions are newest first) that is newer than `installedFilename`, or nullptr.
// Pre-releases are only offered when the installed file is itself a pre-release.
const ModVersion* pick_curseforge_update(const std::vector<ModVersion>& versions, const std::string& installedFilename);
// Network: CurseForge mods installed through the launcher (mods-meta.json) with a newer release. Needs an API key.
std::vector<ModUpdate> check_curseforge_updates(const Instance& inst, const std::string& apiKey);
// Downloads the new file, keeps the enabled/disabled state, removes the old file.
bool apply_mod_update(const Instance& inst, const ModUpdate& u, Progress* p, std::string* err);

}  // namespace ftl
