// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "settings.hpp"

namespace ftl {

template <class T>
static void get(const json& j, const char* k, T& v) {
  if (j.contains(k)) { try { v = j.at(k).get<T>(); } catch (...) {} }
}
template <class T>
static void get_opt(const json& j, const char* k, std::optional<T>& v) {
  if (j.contains(k) && !j.at(k).is_null()) { try { v = j.at(k).get<T>(); } catch (...) {} }
}
template <class T>
static void put_opt(json& j, const char* k, const std::optional<T>& v) {
  if (v) j[k] = *v;
}

json GlobalSettings::to_json() const {
  json j;
  j["autoJava"] = autoJava; j["javaPath"] = javaPath;
  j["minMemMB"] = minMemMB; j["maxMemMB"] = maxMemMB;
  j["jvmArgs"] = jvmArgs; j["gameArgs"] = gameArgs;
  j["width"] = width; j["height"] = height; j["fullscreen"] = fullscreen;
  j["wrapper"] = wrapper; j["preLaunch"] = preLaunch; j["postExit"] = postExit; j["envVars"] = envVars;
  j["showConsoleOnLaunch"] = showConsoleOnLaunch; j["minimizeOnLaunch"] = minimizeOnLaunch;
  j["downloadThreads"] = downloadThreads; j["verifyHashes"] = verifyHashes;
  j["showSnapshots"] = showSnapshots; j["showOldVersions"] = showOldVersions; j["language"] = language;
  j["curseforgeKey"] = curseforgeKey; j["msClientId"] = msClientId;
  j["uiScale"] = uiScale; j["theme"] = theme; j["animations"] = animations; j["autoInstallDeps"] = autoInstallDeps; j["checkUpdates"] = checkUpdates; j["discordPresence"] = discordPresence; j["discordShowInstance"] = discordShowInstance; if (!discordClientId.empty()) j["discordClientId"] = discordClientId; j["skippedUpdate"] = skippedUpdate;
  j["firstRunDone"] = firstRunDone; j["selectedAccount"] = selectedAccount; j["lastInstance"] = lastInstance;
  return j;
}
GlobalSettings GlobalSettings::from_json(const json& j) {
  GlobalSettings s;
  get(j, "autoJava", s.autoJava); get(j, "javaPath", s.javaPath);
  get(j, "minMemMB", s.minMemMB); get(j, "maxMemMB", s.maxMemMB);
  get(j, "jvmArgs", s.jvmArgs); get(j, "gameArgs", s.gameArgs);
  get(j, "width", s.width); get(j, "height", s.height); get(j, "fullscreen", s.fullscreen);
  get(j, "wrapper", s.wrapper); get(j, "preLaunch", s.preLaunch); get(j, "postExit", s.postExit);
  get(j, "envVars", s.envVars);
  get(j, "showConsoleOnLaunch", s.showConsoleOnLaunch); get(j, "minimizeOnLaunch", s.minimizeOnLaunch);
  get(j, "downloadThreads", s.downloadThreads); get(j, "verifyHashes", s.verifyHashes);
  get(j, "showSnapshots", s.showSnapshots); get(j, "showOldVersions", s.showOldVersions); get(j, "language", s.language);
  get(j, "curseforgeKey", s.curseforgeKey);
#ifdef LUMEX_CF_KEY
  if (s.curseforgeKey.empty()) s.curseforgeKey = LUMEX_CF_KEY;   // build-time default
#endif
  get(j, "msClientId", s.msClientId); if (s.msClientId.empty()) s.msClientId = kDefaultMsClientId;
  get(j, "uiScale", s.uiScale); get(j, "theme", s.theme); get(j, "animations", s.animations); get(j, "autoInstallDeps", s.autoInstallDeps); get(j, "checkUpdates", s.checkUpdates); get(j, "discordPresence", s.discordPresence); get(j, "discordShowInstance", s.discordShowInstance); get(j, "discordClientId", s.discordClientId); get(j, "skippedUpdate", s.skippedUpdate); get(j, "firstRunDone", s.firstRunDone);
  get(j, "selectedAccount", s.selectedAccount); get(j, "lastInstance", s.lastInstance);
  if (s.maxMemMB < 256) s.maxMemMB = 256;
  if (s.minMemMB < 64) s.minMemMB = 64;
  if (s.uiScale < 0.5f || s.uiScale > 3.f) s.uiScale = 1.f;
  return s;
}
void GlobalSettings::load() { *this = from_json(load_json(paths().config())); }
void GlobalSettings::save() const { save_json(paths().config(), to_json()); }

json InstanceSettings::to_json() const {
  json j = json::object();
  put_opt(j, "autoJava", autoJava); put_opt(j, "javaPath", javaPath);
  put_opt(j, "minMemMB", minMemMB); put_opt(j, "maxMemMB", maxMemMB);
  put_opt(j, "jvmArgs", jvmArgs); put_opt(j, "gameArgs", gameArgs);
  if (!joinServer.empty()) j["joinServer"] = joinServer;
  put_opt(j, "width", width); put_opt(j, "height", height); put_opt(j, "fullscreen", fullscreen);
  put_opt(j, "wrapper", wrapper); put_opt(j, "preLaunch", preLaunch); put_opt(j, "postExit", postExit);
  put_opt(j, "envVars", envVars); put_opt(j, "showConsoleOnLaunch", showConsoleOnLaunch);
  if (!accountId.empty()) j["accountId"] = accountId;
  return j;
}
InstanceSettings InstanceSettings::from_json(const json& j) {
  InstanceSettings s;
  get_opt(j, "autoJava", s.autoJava); get_opt(j, "javaPath", s.javaPath);
  get_opt(j, "minMemMB", s.minMemMB); get_opt(j, "maxMemMB", s.maxMemMB);
  get_opt(j, "jvmArgs", s.jvmArgs); get_opt(j, "gameArgs", s.gameArgs);
  s.joinServer = j.value("joinServer", "");
  get_opt(j, "width", s.width); get_opt(j, "height", s.height); get_opt(j, "fullscreen", s.fullscreen);
  get_opt(j, "wrapper", s.wrapper); get_opt(j, "preLaunch", s.preLaunch); get_opt(j, "postExit", s.postExit);
  get_opt(j, "envVars", s.envVars); get_opt(j, "showConsoleOnLaunch", s.showConsoleOnLaunch);
  get(j, "accountId", s.accountId);
  return s;
}

GlobalSettings& global_settings() {
  static GlobalSettings g;
  return g;
}

GlobalSettings effective(const GlobalSettings& g, const InstanceSettings& i) {
  GlobalSettings e = g;
  if (i.autoJava) e.autoJava = *i.autoJava;
  if (i.javaPath) e.javaPath = *i.javaPath;
  if (i.minMemMB) e.minMemMB = *i.minMemMB;
  if (i.maxMemMB) e.maxMemMB = *i.maxMemMB;
  if (i.jvmArgs) e.jvmArgs = *i.jvmArgs;
  if (i.gameArgs) e.gameArgs = *i.gameArgs;
  if (i.width) e.width = *i.width;
  if (i.height) e.height = *i.height;
  if (i.fullscreen) e.fullscreen = *i.fullscreen;
  if (i.wrapper) e.wrapper = *i.wrapper;
  if (i.preLaunch) e.preLaunch = *i.preLaunch;
  if (i.postExit) e.postExit = *i.postExit;
  if (i.envVars) e.envVars = *i.envVars;
  if (i.showConsoleOnLaunch) e.showConsoleOnLaunch = *i.showConsoleOnLaunch;
  return e;
}

}  // namespace ftl
