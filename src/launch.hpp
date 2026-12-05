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
// "host", "host:port" or "[v6]:port" -> address (port defaults to 25565). valid() is false for empty / malformed text.
struct ServerAddress {
  std::string host;
  int port = 25565;
  bool valid() const { return !host.empty(); }
};
ServerAddress parse_server_address(const std::string& text);

// "-javaagent:<jar>=<Ely.by authlib-injector url>": makes the game ask Ely.by for skins and sessions.
std::string authlib_injector_arg(const fs::path& jar);
// Newest "authlib-injector-<version>.jar" in a folder (empty if none). Pure file lookup, tested.
fs::path find_authlib_jar(const fs::path& dir);
// Picks the jar download from a GitHub "latest release" answer; empty if there is none. Pure, tested.
std::string authlib_asset_url(const json& release, std::string* sha256 = nullptr);
// Returns the cached authlib-injector jar, downloading it from GitHub on first use. Throws on failure.
fs::path ensure_authlib_injector(Progress* p);

// `authlibJar` is used for Ely.by accounts (-javaagent is added before the other JVM arguments).
LaunchPlan build_launch(const Instance& inst, const GlobalSettings& eff, const Account& acc, const json& merged,
                        const fs::path& javaExe, const fs::path& nativesDir, const fs::path& authlibJar = {});

// "KEY=VALUE" lines -> map
std::map<std::string, std::string> parse_env(const std::string& text);

}  // namespace ftl
