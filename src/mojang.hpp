// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Mojang metadata: version manifest, version json (with inheritsFrom merge), libraries, assets.
#pragma once
#include "util.hpp"

namespace ftl {

struct McVersion {
  std::string id, type, url, sha1, releaseTime;  // type: release | snapshot | old_beta | old_alpha
};

// Cached for the process lifetime unless force=true. Falls back to the on-disk copy when offline.
std::vector<McVersion> fetch_manifest(bool force = false);

// Ensures versions/<id>/<id>.json exists (downloading from the manifest if needed) and returns it
// merged with its inheritsFrom chain (Fabric/Forge profiles inherit the vanilla json).
json resolve_version(const std::string& id, bool allowDownload = true);

// Downloads client jar, libraries (+ extracts legacy natives), asset index + objects, log config.
// Returns the natives directory for this version.
fs::path install_game_files(const json& merged, const std::string& versionId, int threads, Progress* p);

// Rule evaluation (os / arch / features) used for libraries and arguments.
struct Features {
  bool has_custom_resolution = false;
  bool is_demo_user = false;
  bool is_quick_play_multiplayer = false;
};
bool rules_allow(const json& rules, const Features& f);
// "net.fabricmc:fabric-loader:0.16.0" -> "net/fabricmc/fabric-loader/0.16.0/fabric-loader-0.16.0.jar"
std::string maven_path(const std::string& coord);
// Libraries that apply to this OS, deduplicated by group:artifact[:classifier] (later entries win).
std::vector<json> active_libraries(const json& merged, const Features& f);
fs::path library_file(const json& lib);  // absolute path of the main artifact
fs::path client_jar_path(const std::string& versionId);

}  // namespace ftl
