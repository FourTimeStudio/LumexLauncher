// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "instance.hpp"

#include <algorithm>

namespace ftl {

const char* loader_name(Loader l) {
  switch (l) {
    case Loader::Fabric: return "fabric";
    case Loader::Forge: return "forge";
    case Loader::Quilt: return "quilt";
    case Loader::NeoForge: return "neoforge";
    default: return "vanilla";
  }
}
const char* loader_label(Loader l) {
  switch (l) {
    case Loader::Fabric: return "Fabric";
    case Loader::Forge: return "Forge";
    case Loader::Quilt: return "Quilt";
    case Loader::NeoForge: return "NeoForge";
    default: return "Vanilla";
  }
}
Loader loader_from_string(const std::string& s) {
  std::string l = lower(s);
  if (l == "fabric") return Loader::Fabric;
  if (l == "forge") return Loader::Forge;
  if (l == "quilt") return Loader::Quilt;
  if (l == "neoforge") return Loader::NeoForge;
  return Loader::Vanilla;
}

json Instance::to_json() const {
  json j;
  j["name"] = name; j["mcVersion"] = mcVersion; j["loader"] = loader_name(loader);
  j["loaderVersion"] = loaderVersion; j["versionId"] = versionId; j["notes"] = notes;
  j["group"] = group; j["icon"] = icon;
  j["lastPlayed"] = lastPlayed; j["playTimeSec"] = playTimeSec;
  j["settings"] = settings.to_json();
  return j;
}
Instance Instance::from_json(const json& j, const std::string& id) {
  Instance i;
  i.id = id;
  i.name = j.value("name", id);
  i.mcVersion = j.value("mcVersion", "");
  i.loader = loader_from_string(j.value("loader", "vanilla"));
  i.loaderVersion = j.value("loaderVersion", "");
  i.versionId = j.value("versionId", "");
  i.notes = j.value("notes", "");
  i.group = j.value("group", "");
  i.icon = j.value("icon", -1);
  i.lastPlayed = j.value("lastPlayed", (int64_t)0);
  i.playTimeSec = j.value("playTimeSec", (int64_t)0);
  i.settings = InstanceSettings::from_json(j.value("settings", json::object()));
  return i;
}
bool Instance::save() const { return save_json(dir() / "instance.json", to_json()); }

std::string InstanceManager::make_id(const std::string& name) {
  std::string id;
  for (unsigned char c : name) {
    if (isalnum(c)) id += (char)tolower(c);
    else if (c == ' ' || c == '-' || c == '_' || c == '.') id += '-';
  }
  while (!id.empty() && id.back() == '-') id.pop_back();
  if (id.empty()) id = "instance";
  std::string base = id;
  for (int n = 2; fs::exists(paths().instances() / id); n++) id = base + "-" + std::to_string(n);
  return id;
}

void InstanceManager::load() {
  list_.clear();
  std::error_code ec;
  for (auto& e : fs::directory_iterator(paths().instances(), ec)) {
    if (!e.is_directory()) continue;
    fs::path f = e.path() / "instance.json";
    if (!fs::exists(f)) continue;
    list_.push_back(Instance::from_json(load_json(f), e.path().filename().string()));
  }
  std::sort(list_.begin(), list_.end(), [](const Instance& a, const Instance& b) {
    if (a.lastPlayed != b.lastPlayed) return a.lastPlayed > b.lastPlayed;
    return lower(a.name) < lower(b.name);
  });
}
Instance* InstanceManager::find(const std::string& id) {
  for (auto& i : list_) if (i.id == id) return &i;
  return nullptr;
}
std::string InstanceManager::create(const std::string& name, const std::string& mc, Loader l, const std::string& lv) {
  Instance i;
  i.name = name.empty() ? mc : name;
  i.id = make_id(i.name);
  i.mcVersion = mc;
  i.loader = l;
  i.loaderVersion = lv;
  std::error_code ec;
  fs::create_directories(i.modsDir(), ec);
  i.save();
  list_.push_back(i);
  return i.id;
}
std::string InstanceManager::duplicate(const std::string& id) {
  Instance* src = find(id);
  if (!src) return "";
  Instance c = *src;
  c.name += " (copy)";
  c.id = make_id(c.name);
  c.lastPlayed = 0;
  c.playTimeSec = 0;
  std::error_code ec;
  fs::copy(src->dir(), c.dir(), fs::copy_options::recursive, ec);
  if (ec) { log_error("duplicate failed: " + ec.message()); return ""; }
  c.save();
  list_.push_back(c);
  return c.id;
}
bool InstanceManager::remove(const std::string& id) {
  Instance* i = find(id);
  if (!i) return false;
  // Safety: only ever delete a direct child of the instances folder.
  fs::path d = i->dir();
  if (d.parent_path() != paths().instances() || id.empty() || id.find('/') != std::string::npos ||
      id.find('\\') != std::string::npos || id == "." || id == "..")
    return false;
  std::error_code ec;
  fs::remove_all(d, ec);
  if (ec) { log_error("delete failed: " + ec.message()); return false; }
  list_.erase(std::remove_if(list_.begin(), list_.end(), [&](const Instance& x) { return x.id == id; }), list_.end());
  return true;
}
InstanceManager& instances() {
  static InstanceManager m;
  return m;
}

}  // namespace ftl
