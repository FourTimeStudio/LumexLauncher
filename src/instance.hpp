// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Instances: one folder per game setup (version + loader + mods + saves + settings).
#pragma once
#include "settings.hpp"

namespace ftl {

enum class Loader { Vanilla, Fabric, Forge, NeoForge, Quilt };
const char* loader_name(Loader l);      // "vanilla" ...
const char* loader_label(Loader l);     // "Vanilla" ...
Loader loader_from_string(const std::string& s);

struct Instance {
  std::string id;              // folder name
  std::string name;
  std::string mcVersion;
  Loader loader = Loader::Vanilla;
  std::string loaderVersion;   // "" for vanilla
  std::string versionId;       // launcher version id once installed (e.g. fabric-loader-0.16.0-1.21.1)
  std::string notes;
  std::string group;           // "" = ungrouped (MultiMC-style groups)
  int icon = -1;               // index into the launcher icon set, -1 = automatic
  int64_t lastPlayed = 0;      // unix seconds
  int64_t playTimeSec = 0;
  InstanceSettings settings;

  fs::path dir() const { return paths().instances() / id; }
  fs::path gameDir() const { return dir() / ".minecraft"; }
  fs::path modsDir() const { return gameDir() / "mods"; }
  json to_json() const;
  static Instance from_json(const json& j, const std::string& id);
  bool save() const;
};

class InstanceManager {
 public:
  void load();
  std::vector<Instance>& all() { return list_; }
  Instance* find(const std::string& id);
  // Creates folder + instance.json. Returns the new id.
  std::string create(const std::string& name, const std::string& mc, Loader l, const std::string& lv);
  std::string duplicate(const std::string& id);
  bool remove(const std::string& id);
  // Registers an instance whose folder was already created (e.g. by a background import). UI thread only.
  void adopt(const Instance& i) { list_.push_back(i); }
  static std::string make_id(const std::string& name);
 private:
  std::vector<Instance> list_;
};
InstanceManager& instances();

}  // namespace ftl
