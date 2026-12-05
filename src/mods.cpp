// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "mods.hpp"

#include <algorithm>
#include <set>

#include "archive.hpp"
#include "http.hpp"

namespace ftl {

const char* content_dir(ContentType t) { return t == ContentType::ResourcePack ? "resourcepacks" : t == ContentType::Shader ? "shaderpacks" : "mods"; }

bool safe_mod_filename(const std::string& f, ContentType type) {
  if (f.empty() || f.size() > 200) return false;
  if (f.find('/') != std::string::npos || f.find('\\') != std::string::npos || f.find("..") != std::string::npos) return false;
  if (f[0] == '.') return false;
  return type == ContentType::Mod ? ends_with(lower(f), ".jar") : ends_with(lower(f), ".zip");
}

std::string modrinth_facets(const std::string& mc, Loader loader, ContentType type) {
  json f = json::array();
  f.push_back(json::array({std::string("project_type:") + (type == ContentType::ResourcePack ? "resourcepack" : type == ContentType::Shader ? "shader" : "mod")}));
  if (!mc.empty()) f.push_back(json::array({"versions:" + mc}));
if (type == ContentType::Mod && loader != Loader::Vanilla) {
    json any = json::array({std::string("categories:") + loader_name(loader)});
    if (loader == Loader::Quilt) any.push_back("categories:fabric");   // Quilt runs Fabric mods
    f.push_back(any);
  }
  return f.dump();
}
int curseforge_loader_id(Loader l) {
  switch (l) {
    case Loader::Forge: return 1;
    case Loader::Fabric: return 4;
    case Loader::Quilt: return 5;
    case Loader::NeoForge: return 6;
    default: return 0;
  }
}

// ---------------- Modrinth ----------------
static const char* kMR = "https://api.modrinth.com/v2";

SearchResult search_modrinth(const std::string& query, const std::string& mc, Loader loader, int offset, int limit, ModSort sort, ContentType type) {
  const char* idx = sort == ModSort::Downloads ? "downloads" : sort == ModSort::Updated ? "updated" : sort == ModSort::Newest ? "newest" : "relevance";
  std::string url = std::string(kMR) + "/search?query=" + url_encode(query) + "&facets=" + url_encode(modrinth_facets(mc, loader, type)) +
                    "&index=" + idx + "&offset=" + std::to_string(offset) + "&limit=" + std::to_string(limit);
  json j = http_get_json(url);
  SearchResult r;
  r.total = j.value("total_hits", 0);
  for (auto& h : j.value("hits", json::array())) {
    ModHit m;
    m.source = ModSource::Modrinth;
    m.id = h.value("project_id", "");
    m.slug = h.value("slug", "");
    m.title = h.value("title", m.slug);
    m.author = h.value("author", "");
    m.summary = h.value("description", "");
    m.iconUrl = h.value("icon_url", "");
    m.downloads = h.value("downloads", (int64_t)0);
    m.pageUrl = std::string("https://modrinth.com/") + (type == ContentType::ResourcePack ? "resourcepack" : type == ContentType::Shader ? "shader" : "mod") + "/" + m.slug;
    r.hits.push_back(m);
  }
  return r;
}

std::vector<ModVersion> parse_modrinth_versions(const json& vs, const std::string& pid, ContentType type) {
  std::vector<ModVersion> out;
  if (!vs.is_array()) return out;
  for (auto& v : vs) {
    const json* file = nullptr;
    if (v.contains("files") && v["files"].is_array()) {
      auto usable = [&](const json& f) { return safe_mod_filename(f.value("filename", ""), type) && !f.value("url", "").empty(); };
      for (auto& f : v["files"]) if (f.value("primary", false) && usable(f)) { file = &f; break; }
      if (!file) for (auto& f : v["files"]) if (usable(f)) { file = &f; break; }
    }
    if (!file) continue;
    ModVersion mv;
    mv.name = v.value("name", "");
    mv.number = v.value("version_number", "");
    mv.type = v.value("version_type", "release");
    mv.date = v.value("date_published", "").substr(0, 10);
    mv.file.url = file->value("url", "");
    mv.file.filename = file->value("filename", "");
    mv.file.sha1 = file->contains("hashes") ? (*file)["hashes"].value("sha1", "") : "";
    mv.file.versionName = mv.number;
    mv.file.projectId = pid;
    for (auto& d : v.value("dependencies", json::array()))
      if (type == ContentType::Mod && d.value("dependency_type", "") == "required" && d.contains("project_id") && d["project_id"].is_string())
        mv.file.requiredDeps.push_back(d["project_id"].get<std::string>());
    if (mv.file.url.empty() || !safe_mod_filename(mv.file.filename, type)) continue;
    out.push_back(mv);
  }
  return out;
}

static std::string modrinth_versions_url(const std::string& pid, const std::string& mc, Loader loader, ContentType type) {
  std::string url = std::string(kMR) + "/project/" + url_encode(pid) + "/version?";
if (type == ContentType::Mod && loader != Loader::Vanilla) {
    json ls = json::array({loader_name(loader)});
    if (loader == Loader::Quilt) ls.push_back("fabric");   // Quilt runs Fabric mods
    url += "loaders=" + url_encode(ls.dump()) + "&";
  }
  if (!mc.empty()) url += "game_versions=" + url_encode(json::array({mc}).dump());
  return url;
}

bool find_modrinth_file(const std::string& pid, const std::string& mc, Loader loader, ModFile& out, ContentType type) {
  auto vs = parse_modrinth_versions(http_get_json(modrinth_versions_url(pid, mc, loader, type)), pid, type);
  if (vs.empty()) return false;
  const ModVersion* pick = &vs[0];   // newest release first; fall back to anything
  for (auto& v : vs) if (v.type == "release") { pick = &v; break; }
  out = pick->file;
  return true;
}

// ---------------- CurseForge ----------------
static const char* kCF = "https://api.curseforge.com/v1";

static Headers cf_headers(const std::string& key) {
  if (key.empty()) throw std::runtime_error("CurseForge is not configured in this build.");
  return {"x-api-key: " + key, "Accept: application/json"};
}

SearchResult search_curseforge(const std::string& query, const std::string& mc, Loader loader, int offset, int limit,
                               ModSort sort, const std::string& apiKey, ContentType type) {
  int classId = type == ContentType::ResourcePack ? 12 : type == ContentType::Shader ? 6552 : 6;
  int sortField = sort == ModSort::Downloads ? 6 : sort == ModSort::Updated ? 3 : sort == ModSort::Newest ? 11 : 2;
  std::string url = std::string(kCF) + "/mods/search?gameId=432&classId=" + std::to_string(classId) + "&sortOrder=desc&sortField=" + std::to_string(sortField) +
                    "&index=" + std::to_string(offset) + "&pageSize=" + std::to_string(limit);
  if (!query.empty()) url += "&searchFilter=" + url_encode(query);
  if (!mc.empty()) url += "&gameVersion=" + url_encode(mc);
  int lid = type == ContentType::Mod ? curseforge_loader_id(loader) : 0;
  if (lid) url += "&modLoaderType=" + std::to_string(lid);
  json j = http_get_json(url, cf_headers(apiKey));
  SearchResult r;
  r.total = j.value("pagination", json::object()).value("totalCount", 0);
  for (auto& h : j.value("data", json::array())) {
    ModHit m;
    m.source = ModSource::CurseForge;
    m.id = std::to_string(h.value("id", 0));
    m.slug = h.value("slug", "");
    m.title = h.value("name", m.slug);
    m.summary = h.value("summary", "");
    m.downloads = (int64_t)h.value("downloadCount", 0.0);
    if (h.contains("logo") && h["logo"].is_object()) m.iconUrl = h["logo"].value("thumbnailUrl", "");
    if (h.contains("authors") && h["authors"].is_array() && !h["authors"].empty()) m.author = h["authors"][0].value("name", "");
    if (h.contains("links") && h["links"].is_object()) m.pageUrl = h["links"].value("websiteUrl", "");
    r.hits.push_back(m);
  }
  return r;
}

std::vector<ModVersion> parse_curseforge_files(const json& j, const std::string& modId, ContentType type) {
  std::vector<ModVersion> out;
  for (auto& f : j.value("data", json::array())) {
    ModVersion mv;
    mv.name = f.value("displayName", "");
    mv.number = f.value("fileName", "");
    int rt = f.value("releaseType", 1);
    mv.type = rt == 1 ? "release" : rt == 2 ? "beta" : "alpha";
    mv.date = f.value("fileDate", "").substr(0, 10);
    mv.file.filename = f.value("fileName", "");
    mv.file.versionName = mv.name;
    mv.file.projectId = modId;
    if (f.contains("downloadUrl") && f["downloadUrl"].is_string()) mv.file.url = f["downloadUrl"].get<std::string>();
    if (mv.file.url.empty()) {  // authors can disable API downloads; the CDN path is still deterministic
      int id = f.value("id", 0);
      mv.file.url = "https://edge.forgecdn.net/files/" + std::to_string(id / 1000) + "/" + std::to_string(id % 1000) + "/" + url_encode(mv.file.filename);
    }
    for (auto& h : f.value("hashes", json::array())) if (h.value("algo", 0) == 1) mv.file.sha1 = h.value("value", "");
    for (auto& d : f.value("dependencies", json::array()))
      if (type == ContentType::Mod && d.value("relationType", 0) == 3) mv.file.requiredDeps.push_back(std::to_string(d.value("modId", 0)));
    if (!safe_mod_filename(mv.file.filename, type)) continue;
    out.push_back(mv);
  }
  std::stable_sort(out.begin(), out.end(), [](const ModVersion& a, const ModVersion& b) { return a.date > b.date; });
  return out;
}

static json curseforge_files_json(const std::string& modId, const std::string& mc, Loader loader, const std::string& key, ContentType type) {
  std::string url = std::string(kCF) + "/mods/" + modId + "/files?pageSize=30";
  if (!mc.empty()) url += "&gameVersion=" + url_encode(mc);
  int lid = type == ContentType::Mod ? curseforge_loader_id(loader) : 0;
  if (lid) url += "&modLoaderType=" + std::to_string(lid);
  return http_get_json(url, cf_headers(key));
}

bool find_curseforge_file(const std::string& modId, const std::string& mc, Loader loader, const std::string& key, ModFile& out, ContentType type) {
  for (char c : modId) if (!isdigit((unsigned char)c)) return false;
  auto vs = parse_curseforge_files(curseforge_files_json(modId, mc, loader, key, type), modId, type);
  if (vs.empty()) return false;
  const ModVersion* pick = &vs[0];
  for (auto& v : vs) if (v.type == "release") { pick = &v; break; }
  out = pick->file;
  return true;
}

std::vector<ModVersion> list_mod_versions(const Instance& inst, ModSource src, const std::string& pid, const std::string& key, ContentType type) {
  if (src == ModSource::Modrinth)
    return parse_modrinth_versions(http_get_json(modrinth_versions_url(pid, inst.mcVersion, inst.loader, type)), pid, type);
  for (char c : pid) if (!isdigit((unsigned char)c)) return {};
  return parse_curseforge_files(curseforge_files_json(pid, inst.mcVersion, inst.loader, key, type), pid, type);
}

std::map<std::string, std::string> project_titles(ModSource src, const std::vector<std::string>& ids, const std::string& key) {
  std::map<std::string, std::string> out;
  if (ids.empty()) return out;
  try {
    if (src == ModSource::Modrinth) {
      json arr = json::array();
      for (auto& i : ids) arr.push_back(i);
      json r = http_get_json(std::string(kMR) + "/projects?ids=" + url_encode(arr.dump()));
      if (r.is_array()) for (auto& p : r) out[p.value("id", "")] = p.value("title", "");
    } else {
      int n = 0;
      for (auto& i : ids) {
        if (++n > 12) break;
        json r = http_get_json(std::string(kCF) + "/mods/" + i, cf_headers(key));
        out[i] = r.value("data", json::object()).value("name", "");
      }
    }
  } catch (const std::exception& e) { log_warn(std::string("could not resolve dependency names: ") + e.what()); }
  return out;
}

// ---------------- install ----------------
static fs::path meta_path(const Instance& i) { return i.dir() / "mods-meta.json"; }

std::set<std::string> installed_project_ids(const Instance& inst, ContentType type) {
  std::set<std::string> ids;
  fs::path dir = inst.gameDir() / content_dir(type);
  json meta = load_json(inst.dir() / "mods-meta.json", json::object());
  if (meta.is_object())
    for (auto& [k, v] : meta.items()) if (v.is_object() && v.contains("id") && v["id"].is_string() && fs::exists(dir / k)) ids.insert(v["id"].get<std::string>());
  return ids;
}

std::vector<std::string> install_mod(const Instance& inst, ModSource src, const std::string& projectId, const std::string& apiKey, Progress* p, ContentType type,
                                     const ModFile* chosen, bool withDeps) {
  std::vector<std::string> installed;
  std::set<std::string> seen;
  json meta = load_json(meta_path(inst), json::object());
  std::error_code ec;
  fs::path destDir = inst.gameDir() / content_dir(type);
  fs::create_directories(destDir, ec);

  std::function<void(const std::string&, int)> go = [&](const std::string& id, int depth) {
    if (depth > 4 || !seen.insert(id).second) return;
    ModFile f;
    bool ok = true;
    if (depth == 0 && chosen) f = *chosen;
    else ok = src == ModSource::Modrinth ? find_modrinth_file(id, inst.mcVersion, inst.loader, f, type)
                                         : find_curseforge_file(id, inst.mcVersion, inst.loader, apiKey, f, type);
    if (!ok) {
      if (depth == 0) throw std::runtime_error("no compatible file for " + inst.mcVersion + " / " + loader_label(inst.loader));
      log_warn("dependency " + id + " has no compatible file, skipping");
      return;
    }
    if (p) p->set_msg("Downloading " + f.filename);
    std::string err;
    fs::path dest = destDir / f.filename;
    if (!http_download({f.url, dest.string(), f.sha1, 0}, &err, p)) throw std::runtime_error("download failed: " + err);
    meta[f.filename] = {{"source", src == ModSource::Modrinth ? "Modrinth" : "CurseForge"}, {"id", id}, {"version", f.versionName}};
    installed.push_back(f.filename);
    if (withDeps) for (auto& d : f.requiredDeps) go(d, depth + 1);
  };
  go(projectId, 0);
  save_json(meta_path(inst), meta);
  if (p) p->frac = 1;
  return installed;
}

// ---------------- installed mods ----------------
static void fill_from_jar(const fs::path& jar, InstalledMod& m) {
  std::string txt;
  if (zip_read_entry(jar, "fabric.mod.json", txt)) {
    json j = json::parse(txt, nullptr, false);
    if (!j.is_discarded() && j.is_object()) {
      m.name = j.value("name", m.name);
      m.version = j.value("version", m.version);
      return;
    }
  }
  for (const char* tomlName : {"META-INF/neoforge.mods.toml", "META-INF/mods.toml"}) {
    if (!zip_read_entry(jar, tomlName, txt)) continue;
    auto grab = [&](const std::string& key) {
      size_t k = txt.find(key);
      while (k != std::string::npos) {
        size_t eq = txt.find('=', k);
        size_t nl = txt.find('\n', k);
        if (eq != std::string::npos && (nl == std::string::npos || eq < nl)) {
          size_t a = txt.find('"', eq), b = a == std::string::npos ? a : txt.find('"', a + 1);
          if (a != std::string::npos && b != std::string::npos && (nl == std::string::npos || a < nl)) return txt.substr(a + 1, b - a - 1);
        }
        k = txt.find(key, k + 1);
      }
      return std::string();
    };
    std::string n = grab("displayName"), v = grab("version");
    if (!n.empty()) m.name = n;
    if (!v.empty() && v.find("${") == std::string::npos) m.version = v;
    return;
  }
}

std::vector<InstalledMod> list_installed_mods(const Instance& inst) {
  std::vector<InstalledMod> out;
  json meta = load_json(meta_path(inst), json::object());
  std::error_code ec;
  for (auto& e : fs::directory_iterator(inst.modsDir(), ec)) {
    if (!e.is_regular_file()) continue;
    std::string fn = e.path().filename().string();
    bool disabled = ends_with(lower(fn), ".jar.disabled");
    if (!disabled && !ends_with(lower(fn), ".jar")) continue;
    InstalledMod m;
    m.file = fn;
    m.enabled = !disabled;
    m.size = (int64_t)e.file_size(ec);
    m.name = fn.substr(0, fn.find(".jar"));
    fill_from_jar(e.path(), m);
    std::string base = disabled ? fn.substr(0, fn.size() - 9) : fn;
    if (meta.contains(base)) m.source = meta[base].value("source", "");
    out.push_back(m);
  }
  std::sort(out.begin(), out.end(), [](const InstalledMod& a, const InstalledMod& b) { return lower(a.name) < lower(b.name); });
  return out;
}

bool installed_mod_matches(const InstalledMod& m, const std::string& q) {
  if (q.empty()) return true;
  for (const std::string* s : {&m.name, &m.file, &m.version, &m.source})
    if (lower(*s).find(q) != std::string::npos) return true;
  return false;
}

bool set_mod_enabled(const Instance& inst, const std::string& file, bool enabled) {
  if (file.find('/') != std::string::npos || file.find('\\') != std::string::npos || file.find("..") != std::string::npos) return false;
  fs::path from = inst.modsDir() / file, to;
  if (enabled) {
    if (!ends_with(file, ".disabled")) return true;
    to = inst.modsDir() / file.substr(0, file.size() - 9);
  } else {
    if (ends_with(file, ".disabled")) return true;
    to = inst.modsDir() / (file + ".disabled");
  }
  std::error_code ec;
  fs::rename(from, to, ec);
  return !ec;
}

bool delete_mod(const Instance& inst, const std::string& file) {
  if (file.find('/') != std::string::npos || file.find('\\') != std::string::npos || file.find("..") != std::string::npos || file.empty()) return false;
  std::error_code ec;
  return fs::remove(inst.modsDir() / file, ec);
}

// ---------------- updates ----------------
std::vector<ModUpdate> parse_modrinth_updates(const json& resp, const std::map<std::string, std::string>& hashToFile) {
  std::vector<ModUpdate> out;
  if (!resp.is_object()) return out;
  for (auto& [hash, ver] : resp.items()) {
    auto it = hashToFile.find(hash);
    if (it == hashToFile.end() || !ver.is_object()) continue;
    if (ver.value("version_type", "") != "release") continue;  // never move people to betas automatically
    const json* file = nullptr;
    if (ver.contains("files") && ver["files"].is_array()) {
      for (auto& f : ver["files"]) if (f.value("primary", false)) { file = &f; break; }
      if (!file && !ver["files"].empty()) file = &ver["files"][0];
    }
    if (!file) continue;
    std::string newSha = file->contains("hashes") ? (*file)["hashes"].value("sha1", "") : "";
    if (newSha.empty() || lower(newSha) == lower(hash)) continue;  // already the latest
    ModUpdate u;
    u.file = it->second;
    u.newFilename = file->value("filename", "");
    u.url = file->value("url", "");
    u.sha1 = newSha;
    u.versionName = ver.value("version_number", "");
    u.projectId = ver.value("project_id", "");
    if (u.url.empty() || !safe_mod_filename(u.newFilename)) continue;
    out.push_back(u);
  }
  return out;
}

std::vector<ModUpdate> check_mod_updates(const Instance& inst) {
  std::map<std::string, std::string> hashToFile;
  json hashes = json::array();
  std::error_code ec;
  for (auto& e : fs::directory_iterator(inst.modsDir(), ec)) {
    if (!e.is_regular_file()) continue;
    std::string fn = e.path().filename().string();
    std::string l = lower(fn);
    if (!ends_with(l, ".jar") && !ends_with(l, ".jar.disabled")) continue;
    std::string h = lower(sha1_file(e.path()));
    if (h.empty()) continue;
    hashToFile[h] = fn;
    hashes.push_back(h);
  }
  if (hashes.empty()) return {};
  json body = {{"hashes", hashes}, {"algorithm", "sha1"}, {"game_versions", json::array({inst.mcVersion})}};
  if (inst.loader != Loader::Vanilla) {
    body["loaders"] = json::array({loader_name(inst.loader)});
    if (inst.loader == Loader::Quilt) body["loaders"].push_back("fabric");
  }
  HttpResp r = http_post_json(std::string(kMR) + "/version_files/update", body);
  if (!r.ok()) throw std::runtime_error(r.error.empty() ? "Modrinth returned HTTP " + std::to_string(r.status) : r.error);
  json resp = json::parse(r.body, nullptr, false);
  if (resp.is_discarded()) throw std::runtime_error("invalid response from Modrinth");
  return parse_modrinth_updates(resp, hashToFile);
}

const ModVersion* pick_curseforge_update(const std::vector<ModVersion>& vs, const std::string& installed) {
  const ModVersion* cur = nullptr;
  for (auto& v : vs) if (v.file.filename == installed) { cur = &v; break; }
  if (!cur) return nullptr;                       // installed file is not a known release of this project for this instance
  for (auto& v : vs) {
    if (&v == cur) break;                         // everything after this point is older (or equal)
    if (v.date <= cur->date) continue;
    if (v.type != "release" && cur->type == "release") continue;
    return &v;
  }
  return nullptr;
}

std::vector<ModUpdate> check_curseforge_updates(const Instance& inst, const std::string& apiKey) {
  std::vector<ModUpdate> out;
  json meta = load_json(meta_path(inst), json::object());
  if (!meta.is_object() || apiKey.empty()) return out;
  for (auto& [base, v] : meta.items()) {
    if (!v.is_object() || v.value("source", "") != "CurseForge" || !v.contains("id") || !v["id"].is_string()) continue;
    std::string onDisk;
    for (const char* suffix : {"", ".disabled"}) if (fs::exists(inst.modsDir() / (base + suffix))) { onDisk = base + suffix; break; }
    if (onDisk.empty()) continue;
    std::vector<ModVersion> vs;
    try { vs = list_mod_versions(inst, ModSource::CurseForge, v["id"].get<std::string>(), apiKey, ContentType::Mod); }
    catch (const std::exception& e) { log_warn("CurseForge update check failed for " + base + ": " + e.what()); continue; }
    if (const ModVersion* n = pick_curseforge_update(vs, base)) {
      ModUpdate u;
      u.file = onDisk; u.newFilename = n->file.filename; u.url = n->file.url; u.sha1 = n->file.sha1;
      u.versionName = n->file.versionName; u.projectId = v["id"].get<std::string>(); u.source = "CurseForge";
      out.push_back(u);
    }
  }
  return out;
}

bool apply_mod_update(const Instance& inst, const ModUpdate& u, Progress* p, std::string* err) {
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  if (!safe_mod_filename(u.newFilename) || u.file.empty() || u.file.find('/') != std::string::npos || u.file.find('\\') != std::string::npos || u.file.find("..") != std::string::npos)
    return fail("unsafe file name");
  bool wasDisabled = ends_with(lower(u.file), ".disabled");
  fs::path dest = inst.modsDir() / (u.newFilename + (wasDisabled ? ".disabled" : ""));
  if (p) p->set_msg("Updating to " + u.newFilename);
  std::string e;
  if (!http_download({u.url, dest.string(), u.sha1, 0}, &e, p)) return fail("download failed: " + e);
  std::error_code ec;
  fs::path old = inst.modsDir() / u.file;
  if (old != dest) fs::remove(old, ec);
  json meta = load_json(meta_path(inst), json::object());
  std::string oldBase = wasDisabled ? u.file.substr(0, u.file.size() - 9) : u.file;
  meta.erase(oldBase);
  meta[u.newFilename] = {{"source", u.source}, {"id", u.projectId}, {"version", u.versionName}};
  save_json(meta_path(inst), meta);
  return true;
}

}  // namespace ftl
