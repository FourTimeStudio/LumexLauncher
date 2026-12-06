// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "packs.hpp"

#include <algorithm>

#include "modpack.hpp"

namespace ftl {

static const char* kModrinth = "https://api.modrinth.com/v2";
static const char* kCurse = "https://api.curseforge.com/v1";
static const int kCfModpackClass = 4471;

static Headers cf_hdrs(const std::string& key) {
  if (key.empty()) throw std::runtime_error("CurseForge is not configured in this build.");
  return {"x-api-key: " + key, "Accept: application/json"};
}

static bool plain_file_name(const std::string& f, const char* ext) {
  if (f.empty() || f.size() > 200) return false;
  for (char c : f) if (c == '/' || c == '\\' || c == ':' || (unsigned char)c < 32) return false;
  if (f == "." || f == ".." || f.find("..") != std::string::npos) return false;
  return ends_with(lower(f), ext);
}

std::string modrinth_pack_facets(const std::string& mc) {
  json f = json::array();
  f.push_back(json::array({"project_type:modpack"}));
  if (!mc.empty()) f.push_back(json::array({"versions:" + mc}));
  return f.dump();
}

std::vector<PackVersion> parse_modrinth_pack_versions(const json& vs, const std::string& pid) {
  std::vector<PackVersion> out;
  if (!vs.is_array()) return out;
  for (auto& v : vs) {
    if (!v.is_object() || !v.contains("files") || !v["files"].is_array()) continue;
    const json* file = nullptr;
    auto usable = [](const json& f) { return plain_file_name(f.value("filename", ""), ".mrpack") && !f.value("url", "").empty(); };
    for (auto& f : v["files"]) if (f.value("primary", false) && usable(f)) { file = &f; break; }
    if (!file) for (auto& f : v["files"]) if (usable(f)) { file = &f; break; }
    if (!file) continue;
    PackVersion pv;
    pv.source = ModSource::Modrinth;
    pv.projectId = pid;
    pv.name = v.value("name", "");
    pv.number = v.value("version_number", "");
    pv.type = v.value("version_type", "release");
    pv.date = v.value("date_published", "").substr(0, 10);
    pv.filename = file->value("filename", "");
    pv.url = file->value("url", "");
    if (file->contains("hashes") && (*file)["hashes"].is_object()) pv.sha1 = (*file)["hashes"].value("sha1", "");
    for (auto& g : v.value("game_versions", json::array())) if (g.is_string()) pv.gameVersions.push_back(g.get<std::string>());
    for (auto& l : v.value("loaders", json::array())) if (l.is_string()) pv.loaders.push_back(lower(l.get<std::string>()));
    out.push_back(pv);
  }
  std::stable_sort(out.begin(), out.end(), [](const PackVersion& a, const PackVersion& b) { return a.date > b.date; });
  return out;
}

std::vector<PackVersion> parse_curseforge_pack_files(const json& j, const std::string& modId) {
  std::vector<PackVersion> out;
  for (auto& f : j.value("data", json::array())) {
    if (f.value("isServerPack", false)) continue;
    PackVersion pv;
    pv.source = ModSource::CurseForge;
    pv.projectId = modId;
    pv.name = f.value("displayName", "");
    pv.filename = f.value("fileName", "");
    pv.number = pv.name;
    int rt = f.value("releaseType", 1);
    pv.type = rt == 1 ? "release" : rt == 2 ? "beta" : "alpha";
    pv.date = f.value("fileDate", "").substr(0, 10);
    if (!plain_file_name(pv.filename, ".zip")) continue;
    if (f.contains("downloadUrl") && f["downloadUrl"].is_string()) pv.url = f["downloadUrl"].get<std::string>();
    int64_t id = f.value("id", (int64_t)0);
    if (pv.url.empty() && id > 0) pv.url = cf_cdn_url(id, pv.filename);
    if (pv.url.empty()) continue;
    for (auto& h : f.value("hashes", json::array())) if (h.value("algo", 0) == 1) pv.sha1 = h.value("value", "");
    static const char* kLoaderNames[] = {"forge", "fabric", "quilt", "neoforge"};
    for (auto& g : f.value("gameVersions", json::array())) {
      if (!g.is_string()) continue;
      std::string s = g.get<std::string>(), ls = lower(s);
      bool isLoader = false;
      for (const char* n : kLoaderNames) if (ls == n) { isLoader = true; pv.loaders.push_back(ls); }
      if (!isLoader && !s.empty() && isdigit((unsigned char)s[0])) pv.gameVersions.push_back(s);
    }
    out.push_back(pv);
  }
  std::stable_sort(out.begin(), out.end(), [](const PackVersion& a, const PackVersion& b) { return a.date > b.date; });
  return out;
}

int pick_default_pack_version(const std::vector<PackVersion>& v) {
  if (v.empty()) return -1;
  for (size_t i = 0; i < v.size(); i++) if (v[i].type == "release") return (int)i;
  return 0;
}

std::string pack_versions_label(const PackVersion& v) {
  if (v.gameVersions.empty()) return "";
  std::string s = v.gameVersions[0];
  if (v.gameVersions.size() > 1) s += " +" + std::to_string(v.gameVersions.size() - 1);
  return s;
}

SearchResult search_modpacks(ModSource src, const std::string& query, const std::string& mc, int offset, int limit,
                             ModSort sort, const std::string& key) {
  SearchResult r;
  if (src == ModSource::Modrinth) {
    const char* idx = sort == ModSort::Downloads ? "downloads" : sort == ModSort::Updated ? "updated" : sort == ModSort::Newest ? "newest" : "relevance";
    std::string url = std::string(kModrinth) + "/search?query=" + url_encode(query) + "&facets=" + url_encode(modrinth_pack_facets(mc)) +
                      "&index=" + idx + "&offset=" + std::to_string(offset) + "&limit=" + std::to_string(limit);
    json j = http_get_json(url);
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
      m.pageUrl = "https://modrinth.com/modpack/" + m.slug;
      if (!m.id.empty()) r.hits.push_back(m);
    }
    return r;
  }
  int sortField = sort == ModSort::Downloads ? 6 : sort == ModSort::Updated ? 3 : sort == ModSort::Newest ? 11 : 2;
  std::string url = std::string(kCurse) + "/mods/search?gameId=432&classId=" + std::to_string(kCfModpackClass) + "&sortOrder=desc&sortField=" +
                    std::to_string(sortField) + "&index=" + std::to_string(offset) + "&pageSize=" + std::to_string(limit);
  if (!query.empty()) url += "&searchFilter=" + url_encode(query);
  if (!mc.empty()) url += "&gameVersion=" + url_encode(mc);
  json j = http_get_json(url, cf_hdrs(key));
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

std::vector<PackVersion> list_pack_versions(ModSource src, const std::string& pid, const std::string& mc, const std::string& key) {
  if (src == ModSource::Modrinth) {
    std::string url = std::string(kModrinth) + "/project/" + url_encode(pid) + "/version";
    if (!mc.empty()) url += "?game_versions=" + url_encode(json::array({mc}).dump());
    return parse_modrinth_pack_versions(http_get_json(url), pid);
  }
  for (char c : pid) if (!isdigit((unsigned char)c)) return {};
  std::string url = std::string(kCurse) + "/mods/" + pid + "/files?pageSize=50";
  if (!mc.empty()) url += "&gameVersion=" + url_encode(mc);
  return parse_curseforge_pack_files(http_get_json(url, cf_hdrs(key)), pid);
}

bool install_pack(const PackVersion& v, const std::string& key, Progress* p, Instance& out, std::string* err) {
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  const char* ext = v.source == ModSource::Modrinth ? ".mrpack" : ".zip";
  if (!plain_file_name(v.filename, ext) || v.url.empty()) return fail("This modpack has no downloadable file.");
  fs::path dir = paths().cache() / "packs";
  std::error_code ec;
  fs::create_directories(dir, ec);
  fs::path dest = dir / (random_hex(4) + "-" + v.filename);
  if (p) p->set_msg("Downloading " + v.filename);
  std::string e;
  if (!http_download({v.url, dest.string(), v.sha1, 0}, &e, p)) { fs::remove(dest, ec); return fail("download failed: " + e); }
  bool ok = import_modpack(dest, key, p, out, err);
  fs::remove(dest, ec);
  if (ok) {   // remember where it came from so it can be updated later
    PackState st;
    load_pack_state(out, st);
    st.source = v.source == ModSource::Modrinth ? "modrinth" : "curseforge";
    st.projectId = v.projectId;
    st.versionName = v.name;
    st.versionNumber = v.number;
    st.date = v.date;
    save_pack_state(out, st);
  }
  return ok;
}

int find_installed_pack_version(const std::vector<PackVersion>& v, const PackState& st) {
  for (size_t i = 0; i < v.size(); i++)
    if (!st.versionNumber.empty() ? (v[i].number == st.versionNumber && v[i].name == st.versionName) : (!st.versionName.empty() && v[i].name == st.versionName)) return (int)i;
  return -1;
}

bool pack_version_newer(const PackVersion& v, const PackState& st) {
  if (st.date.empty() || v.date.empty()) return false;
  if (v.date != st.date) return v.date > st.date;
  return v.name != st.versionName || v.number != st.versionNumber;   // same day, different release
}

int pick_pack_update(const std::vector<PackVersion>& v, const PackState& st) {
  int best = -1;
  for (size_t i = 0; i < v.size(); i++) {
    if (!pack_version_newer(v[i], st)) continue;
    if (v[i].type == "release") return (int)i;   // list is newest first
    if (best < 0) best = (int)i;
  }
  return best;
}

bool update_pack(const Instance& inst, const PackVersion& v, const std::string& key, Progress* p, Instance& out, PackUpdateReport* rep, std::string* err) {
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  PackState oldSt;
  if (!load_pack_state(inst, oldSt) || !oldSt.updatable()) return fail("This instance was not installed from an online modpack.");
  Instance tmp;
  if (!install_pack(v, key, p, tmp, err)) return false;   // full copy of the new version in a temporary instance
  std::error_code ec;
  auto cleanup = [&] { fs::remove_all(tmp.dir(), ec); };
  PackState newSt;
  load_pack_state(tmp, newSt);

  PackUpdateReport r;
  PackUpdatePlan plan = plan_pack_update(oldSt, newSt, inst.gameDir());
  if (p) p->set_msg("Applying the update");
  for (auto& rel : plan.remove) {
    fs::path f = inst.gameDir() / fs::u8path(rel);
    fs::remove(f, ec); fs::remove(fs::path(f.string() + ".disabled"), ec);
    r.removed++;
  }
  for (auto& rel : plan.write) {
    fs::path from = tmp.gameDir() / fs::u8path(rel), to = inst.gameDir() / fs::u8path(rel);
    if (!fs::exists(from, ec)) continue;
    fs::path disabled(to.string() + ".disabled");
    if (fs::exists(disabled, ec) && !fs::exists(to, ec)) to = disabled;   // the user had switched this file off: keep it off
    fs::create_directories(to.parent_path(), ec);
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    if (ec) { cleanup(); return fail("could not write " + rel + ": " + ec.message()); }
    r.written++;
  }
  r.kept = (int)plan.keep.size();

  out = inst;
  r.mcChanged = tmp.mcVersion != inst.mcVersion;
  const bool loaderChanged = r.mcChanged || tmp.loader != inst.loader || tmp.loaderVersion != inst.loaderVersion;
  out.mcVersion = tmp.mcVersion;
  out.loader = tmp.loader;
  out.loaderVersion = tmp.loaderVersion;
  if (loaderChanged) out.versionId.clear();   // reinstall the loader on the next launch
  out.save();
  // The state keeps the hash of what the PACK delivered (not of the user's edited file) for kept files.
  PackState st = newSt;
  st.source = oldSt.source; st.projectId = oldSt.projectId;
  st.versionName = v.name; st.versionNumber = v.number; st.date = v.date;
  save_pack_state(out, st);
  cleanup();
  if (rep) *rep = r;
  return true;
}

}  // namespace ftl
