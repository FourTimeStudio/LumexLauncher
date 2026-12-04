// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Mod loader support: Fabric, Quilt, Forge, NeoForge.
#pragma once
#include "instance.hpp"

namespace ftl {

// Loader versions for a Minecraft version, newest first. Empty if unsupported. Throws on network failure.
std::vector<std::string> loader_versions(Loader l, const std::string& mc);
// Installs the loader into the shared versions/libraries folders and returns the launcher version id.
// Vanilla files for `mc` must already be installed. `javaExe` runs the Forge/NeoForge installers.
std::string install_loader(Loader l, const std::string& mc, const std::string& loaderVersion,
                           const fs::path& javaExe, Progress* p);

// "21.1.172" -> "1.21.1", "20.4.237" -> "1.20.4", "21.0.5-beta" -> "1.21"
std::string neoforge_mc_version(const std::string& neoVersion);

}  // namespace ftl
