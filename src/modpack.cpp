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

static bool is_replaced_dir(const std::string& rel) {
  return starts_with(rel, "mods/") || starts_with(rel, "resourcepacks/") || starts_with(rel, "shaderpacks/");
}

static void list_tree_rel(const fs::path& root, std::vector<std::string>& out) {
  std::error_code ec;
  if (!fs::exists(root, ec)) return;
  for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
    if (it->is_regular_file()) out.push_back(fs::relative(it->path(), root, ec).generic_string());
}

// Remembers which files a pack delivered. `overrideRels` are paths inside the unpacked overrides folders.
static void record_pack_files(const Instance& inst, const std::vector<std::string>& downloadedRels, const std::vector<std::string>& overrideRels) {
  PackState st;
  auto add = [&](const std::string& rel) {
    if (!safe_relative_path(rel)) return;
    st.files[rel] = is_replaced_dir(rel) ? std::string() : sha1_file(inst.gameDir() / fs::u8path(rel));
  };
  for (auto& r : overrideRels) add(r);
  for (auto& r : downloadedRels) add(r);
  save_pack_state(inst, st);
}

json pack_state_to_json(const PackState& st) {
  json j;
  j["source"] = st.source; j["projectId"] = st.projectId; j["versionName"] = st.versionName;
  j["versionNumber"] = st.versionNumber; j["date"] = st.date;
  j["files"] = json::object();
  for (auto& [k, v] : st.files) j["files"][k] = v;
  return j;
}

PackState pack_state_from_json(const json& j) {
  PackState st;
  if (!j.is_object()) return st;
  st.source = j.value("source", ""); st.projectId = j.value("projectId", "");
  st.versionName = j.value("versionName", ""); st.versionNumber = j.value("versionNumber", ""); st.date = j.value("date", "");
  if (j.contains("files") && j["files"].is_object())
    for (auto it = j["files"].begin(); it != j["files"].end(); ++it)
      if (it.value().is_string() && safe_relative_path(it.key())) st.files[it.key()] = it.value().get<std::string>();
  return st;
}

bool pack_state_to_json_roundtrip_ok(const PackState& st) {
  PackState b = pack_state_from_json(pack_state_to_json(st));
  return b.source == st.source && b.projectId == st.projectId && b.versionName == st.versionName && b.files == st.files;
}

bool load_pack_state(const Instance& inst, PackState& out) {
  std::error_code ec;
  fs::path f = inst.dir() / "pack.json";
  if (!fs::exists(f, ec)) return false;
  out = pack_state_from_json(load_json(f));
  return !out.files.empty() || out.updatable();
}

bool save_pack_state(const Instance& inst, const PackState& st) { return save_json(inst.dir() / "pack.json", pack_state_to_json(st)); }

PackUpdatePlan plan_pack_update(const PackState& oldSt, const PackState& newSt, const fs::path& gameDir) {
  PackUpdatePlan p;
  for (auto& [rel, h] : oldSt.files) if (!newSt.files.count(rel)) p.remove.push_back(rel);
  std::error_code ec;
  for (auto& [rel, newHash] : newSt.files) {
    if (is_replaced_dir(rel)) { p.write.push_back(rel); continue; }
    fs::path dest = gameDir / fs::u8path(rel);
    if (!fs::exists(dest, ec)) { p.write.push_back(rel); continue; }
    auto o = oldSt.files.find(rel);
    if (o != oldSt.files.end() && !o->second.empty() && sha1_file(dest) == o->second) { p.write.push_back(rel); continue; }   // user never touched it
    if (!newHash.empty() && sha1_file(dest) == newHash) continue;   // already identical
    p.keep.push_back(rel);
  }
  return p;
}

bool parse_curseforge_manifest(const json& m, CfPackInfo& out, std::string* err) {
  auto fail = [&](const std::string& s) { if (err) *err = s; return false; };
  out = CfPackInfo();
  if (!m.is_object() || !m.contains("minecraft") || !m["minecraft"].is_object()) return fail("not a CurseForge modpack (manifest.json has no minecraft section)");
  const json& mc = m["minecraft"];
  out.mcVersion = mc.value("version", "");
  if (out.mcVersion.empty()) return fail("modpack does not specify a Minecraft version");
  out.name = m.value("name", "");
  out.version = m.value("version", "");
  out.author = m.value("author", "");
  out.overrides = m.value("overrides", "overrides");
  if (!out.overrides.empty() && !safe_relative_path(out.overrides)) return fail("modpack has an unsafe overrides folder: " + out.overrides);
  std::string pick;
  if (mc.contains("modLoaders") && mc["modLoaders"].is_array())
    for (auto& l : mc["modLoaders"]) {
      std::string id = l.value("id", "");
      if (id.empty()) continue;
      if (pick.empty() || l.value("primary", false)) pick = id;
    }
  if (!pick.empty()) {
    size_t d = pick.find('-');
    std::string kind = lower(pick.substr(0, d)), ver = d == std::string::npos ? "" : pick.substr(d + 1);
    if (kind == "forge") out.loader = Loader::Forge;
    else if (kind == "fabric") out.loader = Loader::Fabric;
    else if (kind == "neoforge") out.loader = Loader::NeoForge;
    else if (kind == "quilt") out.loader = Loader::Quilt;
    else return fail("unsupported mod loader in this modpack: " + pick);
    if (ver.empty()) return fail("modpack does not specify the loader version: " + pick);
    out.loaderVersion = ver;
  }
  if (m.contains("files") && m["files"].is_array())
    for (auto& f : m["files"]) {
      if (!f.is_object() || !f.contains("projectID") || !f.contains("fileID") || !f["projectID"].is_number_integer() || !f["fileID"].is_number_integer()) return fail("modpack has a malformed file entry");
      out.files.push_back({f["projectID"].get<int64_t>(), f["fileID"].get<int64_t>(), f.value("required", true)});
    }
  return true;
}

std::string cf_class_folder(int classId) {
  return classId == 12 ? "resourcepacks" : classId == 6552 ? "shaderpacks" : "mods";
}

std::string cf_cdn_url(int64_t fileId, const std::string& fileName) {
  return "https://edge.forgecdn.net/files/" + std::to_string(fileId / 1000) + "/" + std::to_string(fileId % 1000) + "/" + url_encode(fileName);
}

bool resolve_cf_files(const CfPackInfo& info, const json& filesData, const json& modsData,
                      std::vector<DlItem>& items, std::vector<std::string>& missing, std::string* err) {
  items.clear(); missing.clear();
  std::map<int64_t, const json*> byFile;
  if (filesData.is_array()) for (auto& f : filesData) if (f.is_object() && f.contains("id")) byFile[f["id"].get<int64_t>()] = &f;
  std::map<int64_t, int> classOf;
  if (modsData.is_array()) for (auto& m : modsData) if (m.is_object() && m.contains("id")) classOf[m["id"].get<int64_t>()] = m.value("classId", 6);
  for (auto& cf : info.files) {
    auto it = byFile.find(cf.fileId);
    if (it == byFile.end()) { missing.push_back(std::to_string(cf.projectId) + "/" + std::to_string(cf.fileId)); continue; }
    const json& f = *it->second;
    std::string name = f.value("fileName", "");
    if (name.empty() || name.find_first_of("/\\") != std::string::npos || !safe_relative_path(name)) {
      if (err) *err = "modpack contains an unsafe file name: " + name;
      return false;
    }
    DlItem d;
    if (f.contains("downloadUrl") && f["downloadUrl"].is_string()) d.url = f["downloadUrl"].get<std::string>();
    if (d.url.empty()) d.url = cf_cdn_url(cf.fileId, name);
    if (!starts_with(d.url, "https://")) { if (err) *err = "refusing a non-HTTPS download for " + name; return false; }
    d.size = f.value("fileLength", (int64_t)0);
    if (f.contains("hashes") && f["hashes"].is_array())
      for (auto& h : f["hashes"]) if (h.value("algo", 0) == 1) d.sha1 = lower(h.value("value", ""));
    auto c = classOf.find(cf.projectId);
    d.path = cf_class_folder(c == classOf.end() ? 6 : c->second) + "/" + name;
    items.push_back(d);
  }
  return true;
}

static bool import_curseforge(const fs::path& pack, const std::string& txt, const std::string& cfKey, Progress* p, Instance& out, std::string* err) {
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  json mf = json::parse(txt, nullptr, false);
  CfPackInfo info; std::string e;
  if (mf.is_discarded() || !parse_curseforge_manifest(mf, info, &e)) return fail(e.empty() ? "invalid modpack manifest" : e);
  if (!info.files.empty() && cfKey.empty()) return fail("CurseForge needs a free API key to import this pack: Settings > Services.");

  std::vector<DlItem> items;
  std::vector<std::string> missing;
  if (!info.files.empty()) {
    if (p) p->set_msg("Asking CurseForge about " + std::to_string(info.files.size()) + " files");
    Headers h = {"x-api-key: " + cfKey, "Accept: application/json"};
    json filesData = json::array(), modsData = json::array();
    const size_t chunk = 200;
    for (size_t i = 0; i < info.files.size(); i += chunk) {
      json fids = json::array(), mids = json::array();
      for (size_t k = i; k < std::min(info.files.size(), i + chunk); k++) { fids.push_back(info.files[k].fileId); mids.push_back(info.files[k].projectId); }
      HttpResp r = http_post_json("https://api.curseforge.com/v1/mods/files", json{{"fileIds", fids}}, h);
      if (!r.ok()) return fail("CurseForge: " + (r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error));
      json j = json::parse(r.body, nullptr, false);
      if (j.is_discarded() || !j.contains("data") || !j["data"].is_array()) return fail("CurseForge answered with something unexpected");
      for (auto& x : j["data"]) filesData.push_back(x);
      r = http_post_json("https://api.curseforge.com/v1/mods", json{{"modIds", mids}}, h);
      if (r.ok()) {
        json m = json::parse(r.body, nullptr, false);
        if (!m.is_discarded() && m.contains("data") && m["data"].is_array()) for (auto& x : m["data"]) modsData.push_back(x);
      }   // without class ids everything goes to mods/, which is right for most packs
    }
    if (!resolve_cf_files(info, filesData, modsData, items, missing, &e)) return fail(e);
    if (!missing.empty()) {
      std::string list;
      for (size_t i = 0; i < missing.size() && i < 5; i++) list += (i ? ", " : "") + missing[i];
      return fail(std::to_string(missing.size()) + " file(s) are no longer on CurseForge (project/file ids: " + list + (missing.size() > 5 ? ", ..." : "") + ")");
    }
  }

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
  if (p) p->set_msg("Unpacking " + inst.name);
  fs::path tmp = paths().root / "tmp" / ("cfpack-" + inst.id);
  fs::remove_all(tmp, ec);
  if (!unzip(pack, tmp, &e)) return rollback(e);
  fs::path game = inst.gameDir();
  std::vector<std::string> ovr, dlRels;
  if (!info.overrides.empty()) { copy_tree(tmp / info.overrides, game); list_tree_rel(tmp / info.overrides, ovr); }
  fs::remove_all(tmp, ec);
  for (auto& it : items) { dlRels.push_back(it.path); it.path = (game / it.path).string(); }
  if (p) p->set_msg("Downloading " + std::to_string(items.size()) + " files");
  if (!download_all(items, 6, p, &e)) return rollback("download failed: " + e);
  inst.save();
  record_pack_files(inst, dlRels, ovr);
  out = inst;
  launcher_log().push("[modpack] imported CurseForge pack " + inst.name + " (" + std::to_string(items.size()) + " files)");
  return true;
}

bool import_modpack(const fs::path& pack, const std::string& cfKey, Progress* p, Instance& out, std::string* err) {
  std::string txt;
  if (zip_read_entry(pack, "modrinth.index.json", txt)) return import_mrpack(pack, p, out, err);
  if (zip_read_entry(pack, "manifest.json", txt)) return import_curseforge(pack, txt, cfKey, p, out, err);
  if (err) *err = "this file is neither a Modrinth (.mrpack) nor a CurseForge modpack";
  return false;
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
  std::vector<std::string> ovr, dlRels;
  list_tree_rel(tmp / "overrides", ovr);
  list_tree_rel(tmp / "client-overrides", ovr);
  fs::remove_all(tmp, ec);

  std::vector<DlItem> items = info.files;
  for (auto& it : items) { dlRels.push_back(it.path); it.path = (game / it.path).string(); }
  if (p) p->set_msg("Downloading " + std::to_string(items.size()) + " files");
  if (!download_all(items, 6, p, &e)) return rollback("download failed: " + e);
  inst.save();
  record_pack_files(inst, dlRels, ovr);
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
