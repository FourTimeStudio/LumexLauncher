// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Global settings + per-instance overrides.
#pragma once
#include "util.hpp"

namespace ftl {

struct GlobalSettings {
  // Java
  bool autoJava = true;         // download/manage the right Java automatically
  std::string javaPath;         // used when autoJava is false (or as fallback)
  // Memory
  int minMemMB = 512;
  int maxMemMB = 4096;
  // Arguments
  std::string jvmArgs;          // extra JVM args
  std::string gameArgs;         // extra game args
  // Window
  int width = 854;
  int height = 480;
  bool fullscreen = false;
  // Hooks / env
  std::string wrapper;          // e.g. "gamemoderun" or "mangohud"
  std::string preLaunch;        // shell command run in the game dir before launch
  std::string postExit;         // shell command run after the game exits
  std::string envVars;          // KEY=VALUE per line
  // Launcher behaviour
  bool showConsoleOnLaunch = true;
  bool minimizeOnLaunch = false;
  int downloadThreads = 8;
  bool verifyHashes = true;
  bool showSnapshots = false;
  bool showOldVersions = false;
  std::string language;         // "" = follow the system language, otherwise a code like "en" / "ru"
  // Services
  std::string curseforgeKey;    // CurseForge API key (https://console.curseforge.com)
  std::string msClientId = kDefaultMsClientId;  // Azure app (client) id for Microsoft login
  // UI
  float uiScale = 1.0f;
  std::string theme = "dark";   // dark | light
  bool discordPresence = true;    // show "Playing Minecraft" in Discord (only if a Discord application id is configured)
  bool discordShowInstance = true;   // include the instance name and version in that status
  std::string discordClientId;    // overrides the id baked into the build
  bool checkUpdates = true;       // look for a new launcher release on start
  std::string skippedUpdate;      // version the user chose to ignore
  bool autoInstallDeps = true;  // install required dependencies without asking
  bool animations = true;       // hover / page / theme transitions
  std::string selectedAccount;
  std::string lastInstance;
  bool firstRunDone = false;      // the welcome wizard was shown (or the user already had data)

  json to_json() const;
  static GlobalSettings from_json(const json& j);
  void load();
  void save() const;
};

// Each field set => overrides the global value for that instance.
struct InstanceSettings {
  std::optional<bool> autoJava;
  std::optional<std::string> javaPath;
  std::optional<int> minMemMB, maxMemMB;
  std::optional<std::string> jvmArgs, gameArgs;
  std::string joinServer;   // "host[:port]": connect to this server right after the game starts (not an override)
  std::optional<int> width, height;
  std::optional<bool> fullscreen;
  std::optional<std::string> wrapper, preLaunch, postExit, envVars;
  std::optional<bool> showConsoleOnLaunch;
  std::string accountId;  // "" = use global selected account

  json to_json() const;
  static InstanceSettings from_json(const json& j);
};

GlobalSettings& global_settings();
// Global merged with instance overrides.
GlobalSettings effective(const GlobalSettings& g, const InstanceSettings& i);

}  // namespace ftl
