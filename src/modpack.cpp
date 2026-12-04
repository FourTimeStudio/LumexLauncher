// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "modpack.hpp"

#include "archive.hpp"

namespace ftl {

bool safe_relative_path(const std::string& rel) {
  if (rel.empty() || rel[0] == '/' || rel[0] == '\\') return false;
  if (rel.size() > 1 && rel[1] == ':') return false;
  size_t i = 0;
  while (i <= rel.size()) {
    size_t j = rel.find_first_of("/\\", i);
    if (j == std::string::npos) j = rel.size();
    if (rel.substr(i, j - i) == "..") return false;
    i = j + 1;
  }
  return true;
}

bool parse_mrpack_index(const json& idx, MrpackInfo& out, std::string* err) {
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  if (!idx.is_object() || idx.value("game", "") != "minecraft") return fail("not a Minecraft modpack");
  out = MrpackInfo();
  out.name = idx.value("name", "Modpack");
  out.versionId = idx.value("versionId", "");
  const json deps = idx.value("dependencies", json::object());
  if (!deps.is_object() || !deps.contains("minecraft")) return fail("modpack does not specify a Minecraft version");
  out.mcVersion = deps["minecraft"].get<std::string>();
  int loaders = 0;
  for (auto& [k, v] : deps.items()) {
    if (k == "minecraft") continue;
    if (k == "fabric-loader") out.loader = Loader::Fabric;
    else if (k == "quilt-loader") out.loader = Loader::Quilt;
    else if (k == "forge") out.loader = Loader::Forge;
    else if (k == "neoforge") out.loader = Loader::NeoForge;
    else return fail("unsupported mod loader in this modpack: " + k);
    out.loaderVersion = v.get<std::string>();
    loaders++;
  }
  if (loaders > 1) return fail("modpack lists more than one mod loader");
  for (auto& f : idx.value("files", json::array())) {
    std::string path = f.value("path", "");
    if (!safe_relative_path(path)) return fail("modpack contains an unsafe file path: " + path);
    if (f.contains("env") && f["env"].is_object() && f["env"].value("client", "required") == "unsupported") continue;
    DlItem d;
    d.path = path;
    for (auto& u : f.value("downloads", json::array())) { d.url = u.get<std::string>(); break; }
    if (d.url.rfind("https://", 0) != 0 && d.url.rfind("http://", 0) != 0) return fail("file without a download link: " + path);
    d.sha1 = f.value("hashes", json::object()).value("sha1", "");
    d.size = f.value("fileSize", (int64_t)0);
    out.files.push_back(d);
  }
  return true;
}

static void copy_tree(const fs::path& from, const fs::path& to) {
  std::error_code ec;
  if (!fs::exists(from, ec)) return;
  fs::create_directories(to, ec);
  fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
}

bool import_mrpack(const fs::path& pack, Progress* p, Instance& out, std::string* err) {
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  std::string txt;
  if (!zip_read_entry(pack, "modrinth.index.json", txt)) return fail("modrinth.index.json not found - is this a .mrpack?");
  json idx = json::parse(txt, nullptr, false);
  MrpackInfo info;
  std::string e;
  if (idx.is_discarded() || !parse_mrpack_index(idx, info, &e)) return fail(e.empty() ? "invalid modpack index" : e);

  Instance inst;
  inst.name = info.name.empty() ? info.mcVersion : info.name;
  inst.id = InstanceManager::make_id(inst.name);
  inst.mcVersion = info.mcVersion;
  inst.loader = info.loader;
  inst.loaderVersion = info.loaderVersion;
  std::error_code ec;
  fs::create_directories(inst.modsDir(), ec);
  auto rollback = [&](const std::string& m) {
    std::error_code ec2;
    if (inst.dir().parent_path() == paths().instances()) fs::remove_all(inst.dir(), ec2);
    return fail(m);
  };

  if (p) p->set_msg("Unpacking " + info.name);
  fs::path tmp = paths().root / "tmp" / ("mrpack-" + inst.id);
  fs::remove_all(tmp, ec);
  if (!unzip(pack, tmp, &e)) return rollback(e);
  fs::path game = inst.gameDir();
  copy_tree(tmp / "overrides", game);
  copy_tree(tmp / "client-overrides", game);
  fs::remove_all(tmp, ec);

  std::vector<DlItem> items = info.files;
  for (auto& it : items) it.path = (game / it.path).string();
  if (p) p->set_msg("Downloading " + std::to_string(items.size()) + " files");
  if (!download_all(items, 6, p, &e)) return rollback("download failed: " + e);
  inst.save();
  out = inst;
  launcher_log().push("[modpack] imported " + info.name + " (" + std::to_string(items.size()) + " files)");
  return true;
}

json build_mrpack_index(const Instance& inst) {
  json j;
  j["formatVersion"] = 1;
  j["game"] = "minecraft";
  j["versionId"] = "1.0.0";
  j["name"] = inst.name;
  j["summary"] = "Exported from Lumex Launcher";
  j["files"] = json::array();
  json deps;
  deps["minecraft"] = inst.mcVersion;
  if (inst.loader == Loader::Fabric) deps["fabric-loader"] = inst.loaderVersion;
  else if (inst.loader == Loader::Quilt) deps["quilt-loader"] = inst.loaderVersion;
  else if (inst.loader == Loader::Forge) deps["forge"] = inst.loaderVersion;
  else if (inst.loader == Loader::NeoForge) deps["neoforge"] = inst.loaderVersion;
  j["dependencies"] = deps;
  return j;
}

bool export_mrpack(const Instance& inst, const fs::path& out, Progress* p, std::string* err) {
  std::vector<ZipItem> items;
  items.push_back({"modrinth.index.json", build_mrpack_index(inst).dump(2), {}});
  fs::path game = inst.gameDir();
  std::error_code ec;
  const char* dirs[] = {"mods", "config", "resourcepacks", "shaderpacks"};
  for (const char* d : dirs) {
    fs::path root = game / d;
    if (!fs::exists(root, ec)) continue;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (!it->is_regular_file()) continue;
      std::string rel = fs::relative(it->path(), game, ec).generic_string();
      if (ends_with(lower(rel), ".disabled")) continue;  // disabled mods are not part of the pack
      items.push_back({"overrides/" + rel, "", it->path()});
    }
  }
  for (const char* f : {"options.txt", "servers.dat"})
    if (fs::exists(game / f, ec)) items.push_back({std::string("overrides/") + f, "", game / f});
  if (p) { p->set_msg("Writing " + out.filename().string()); p->frac = 0.5f; }
  bool ok = zip_create(out, items, err);
  if (ok && p) p->frac = 1;
  return ok;
}

}  // namespace ftl
