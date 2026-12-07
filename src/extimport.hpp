// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Import instances from other launchers: the official/TLauncher .minecraft folder and Prism/MultiMC instance folders.
#pragma once
#include "instance.hpp"

namespace ftl {

struct ExtCandidate {
  std::string source;      // "Minecraft folder", "Prism Launcher", "MultiMC", "Folder"
  std::string name;        // suggested instance name
  std::string mcVersion;
  Loader loader = Loader::Vanilla;
  std::string loaderVersion;
  fs::path gameDir;        // folder to copy mods / config / saves from
  bool sharedRoot = false; // a .minecraft shared by all of its versions: mods/config only copied for modded entries
};

struct ExtVersion { std::string mc; Loader loader = Loader::Vanilla; std::string lv; bool ok = false; };

// Parses a .minecraft/versions/<id> folder name (+ optional "inheritsFrom" from its json) into mc / loader / loader version.
// Handles vanilla, snapshots, fabric-loader-L-MC, quilt-loader-L-MC, MC-forge-L, MC-forgeMC-L (TLauncher), neoforge-L.
ExtVersion parse_version_id(const std::string& id, const std::string& inheritsFrom = "");

// A .minecraft style folder: one candidate per versions/<id>/<id>.json.
std::vector<ExtCandidate> scan_minecraft_dir(const fs::path& root, const std::string& source = "Minecraft folder");
// A MultiMC / Prism "instances" folder (or a single instance folder).
std::vector<ExtCandidate> scan_mmc_instances(const fs::path& instancesDir, const std::string& source);
// Looks at the usual places on this system. Optional `extra` is a user-chosen folder (either kind).
std::vector<ExtCandidate> detect_external(const fs::path& extra = {});

struct ExtCopyOptions { bool worlds = true; };
// Copies mods/config/packs/options/servers (+ saves) into `destGameDir`. Returns the number of files copied.
int copy_external(const ExtCandidate& c, const fs::path& destGameDir, const ExtCopyOptions& o, Progress* p = nullptr);

}  // namespace ftl
