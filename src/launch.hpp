// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Turns an instance + account into a command line (installing whatever is missing first).
#pragma once
#include "auth.hpp"
#include "instance.hpp"

namespace ftl {

struct LaunchPlan {
  std::vector<std::string> argv;   // [wrapper...] java ... mainClass args
  fs::path cwd;                    // game directory
  std::map<std::string, std::string> env;
  std::string preLaunch, postExit; // shell hooks
  std::string javaPath;
  bool showConsole = true;
  bool minimize = false;
};

// Blocking: installs vanilla files, loader, libraries, assets and Java as needed, updates inst.versionId.
// Throws std::runtime_error with a user-readable message.
LaunchPlan prepare_launch(Instance& inst, const Account& acc, const GlobalSettings& global, Progress* p);

// Pure function (no I/O except reading nothing): builds the command line. Exposed for tests.
LaunchPlan build_launch(const Instance& inst, const GlobalSettings& eff, const Account& acc, const json& merged,
                        const fs::path& javaExe, const fs::path& nativesDir);

// "KEY=VALUE" lines -> map
std::map<std::string, std::string> parse_env(const std::string& text);

}  // namespace ftl
