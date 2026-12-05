// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "mojang.hpp"

#include <regex>

#include "archive.hpp"
#include "http.hpp"
#include "java.hpp"

namespace ftl {

static const char* kManifestUrl = "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json";

std::vector<McVersion> fetch_manifest(bool force) {
  static std::mutex m;
  static std::vector<McVersion> cache;
  std::lock_guard<std::mutex> l(m);
  if (!cache.empty() && !force) return cache;
  fs::path f = paths().cache() / "version_manifest_v2.json";
  json j;
  HttpResp r = http_get(kManifestUrl);
  if (r.ok()) {
    j = json::parse(r.body, nullptr, false);
    if (!j.is_discarded()) write_file(f, r.body);
  }
  if (j.is_discarded() || j.is_null()) {
    j = load_json(f, json());
    if (j.is_null()) throw std::runtime_error("cannot fetch the Minecraft version list (offline?)");
    log_warn("using cached version list");
  }
  cache.clear();
  for (auto& v : j.value("versions", json::array())) {
    McVersion mv;
    mv.id = v.value("id", ""); mv.type = v.value("type", ""); mv.url = v.value("url", "");
    mv.sha1 = v.value("sha1", ""); mv.releaseTime = v.value("releaseTime", "");
    if (!mv.id.empty()) cache.push_back(mv);
  }
  return cache;
}

static json merge_versions(const json& parent, const json& child) {
  json r = parent;
  for (auto it = child.begin(); it != child.end(); ++it) {
    const std::string& k = it.key();
    if (k == "libraries") {
      json libs = parent.value("libraries", json::array());
      for (auto& l : it.value()) libs.push_back(l);
      r["libraries"] = libs;
    } else if (k == "arguments") {
      json a = parent.value("arguments", json::object());
      for (const char* sec : {"game", "jvm"}) {
        json merged = a.value(sec, json::array());
        for (auto& x : it.value().value(sec, json::array())) merged.push_back(x);
        a[sec] = merged;
      }
      r["arguments"] = a;
    } else {
      r[k] = it.value();
    }
  }
  return r;
}

json resolve_version(const std::string& id, bool allowDownload) {
  if (id.empty() || id.find('/') != std::string::npos || id.find('\\') != std::string::npos || id.find("..") != std::string::npos)
    throw std::runtime_error("invalid version id: " + id);
  fs::path f = paths().versions() / id / (id + ".json");
  if (!fs::exists(f)) {
    if (!allowDownload) throw std::runtime_error("version not installed: " + id);
    bool found = false;
    for (auto& v : fetch_manifest()) {
      if (v.id != id) continue;
      std::string err;
      if (!http_download({v.url, f.string(), v.sha1, 0}, &err)) throw std::runtime_error("cannot download " + id + ".json: " + err);
      found = true;
      break;
    }
    if (!found) throw std::runtime_error("unknown Minecraft version: " + id);
  }
  json j = load_json(f, json());
  if (j.is_null() || !j.is_object()) throw std::runtime_error("corrupt version json: " + id);
  if (j.contains("inheritsFrom")) {
    std::string pid = j["inheritsFrom"].get<std::string>();
    json parent = resolve_version(pid, allowDownload);
    std::string root = parent.value("_vanillaId", pid);
    json m = merge_versions(parent, j);
    m["_vanillaId"] = root;
    m["id"] = id;
    return m;
  }
  j["_vanillaId"] = id;
  return j;
}

// ---------------- rules ----------------
bool rules_allow(const json& rules, const Features& f) {
  if (!rules.is_array() || rules.empty()) return true;
  bool allowed = false;
  for (auto& r : rules) {
    bool match = true;
    if (r.contains("os")) {
      const json& os = r["os"];
      if (os.contains("name") && os["name"].get<std::string>() != os_name()) match = false;
      if (os.contains("arch")) {
        std::string a = os["arch"].get<std::string>();
        std::string mine = os_arch();
        bool am = (a == "x86" && mine == "x86") || (a == "arm64" && mine == "aarch64") || (a == "x86_64" && mine == "x64");
        if (!am) match = false;
      }
      if (os.contains("version")) match = false;  // OS version hacks (e.g. Windows 10 workaround) are not needed
    }
    if (r.contains("features")) {
      for (auto it = r["features"].begin(); it != r["features"].end(); ++it) {
        bool want = it.value().get<bool>();
        bool have = (it.key() == "has_custom_resolution") ? f.has_custom_resolution
                    : (it.key() == "is_demo_user")         ? f.is_demo_user
                    : (it.key() == "is_quick_play_multiplayer") ? f.is_quick_play_multiplayer
                                                            : false;
        if (want != have) match = false;
      }
    }
    if (match) allowed = r.value("action", "allow") == "allow";
  }
  return allowed;
}

std::string maven_path(const std::string& coord) {
  std::string c = coord, ext = "jar";
  size_t at = c.find('@');
  if (at != std::string::npos) { ext = c.substr(at + 1); c = c.substr(0, at); }
  auto p = split(c, ':');
  if (p.size() < 3) return "";
  std::string g = replace_all(p[0], ".", "/");
  std::string file = p[1] + "-" + p[2];
  if (p.size() > 3) file += "-" + p[3];
  return g + "/" + p[1] + "/" + p[2] + "/" + file + "." + ext;
}

static std::string lib_key(const std::string& name) {
  auto p = split(name, ':');
  if (p.size() < 3) return name;
  std::string k = p[0] + ":" + p[1];
  if (p.size() > 3) k += ":" + p[3];
  return k;
}

std::vector<json> active_libraries(const json& merged, const Features& f) {
  std::vector<json> out;
  std::map<std::string, size_t> idx;
  for (auto& lib : merged.value("libraries", json::array())) {
    if (!rules_allow(lib.value("rules", json::array()), f)) continue;
    std::string key = lib_key(lib.value("name", ""));
    auto it = idx.find(key);
    if (it != idx.end()) out[it->second] = lib;
    else { idx[key] = out.size(); out.push_back(lib); }
  }
  return out;
}

fs::path library_file(const json& lib) {
  std::string path;
  if (lib.contains("downloads") && lib["downloads"].contains("artifact")) path = lib["downloads"]["artifact"].value("path", "");
  if (path.empty()) path = maven_path(lib.value("name", ""));
  return paths().libraries() / path;
}
fs::path client_jar_path(const std::string& id) { return paths().versions() / id / (id + ".jar"); }

// ---------------- install ----------------
fs::path install_game_files(const json& merged, const std::string& versionId, int threads, Progress* p) {
  auto say = [&](const std::string& s) { if (p) p->set_msg(s); log_info(s); };
  auto frac = [&](float v) { if (p) p->frac = v; };
  std::string err;
  std::error_code ec;
  const std::string vanilla = merged.value("_vanillaId", versionId);

  // --- client jar ---
  say("Downloading client " + vanilla);
  if (merged.contains("downloads") && merged["downloads"].contains("client")) {
    auto& c = merged["downloads"]["client"];
    DlItem it{c.value("url", ""), client_jar_path(vanilla).string(), c.value("sha1", ""), c.value("size", (int64_t)0)};
    if (!http_download(it, &err, p)) throw std::runtime_error("client download failed: " + err);
  } else if (!fs::exists(client_jar_path(vanilla))) {
    throw std::runtime_error("no client jar available for " + vanilla);
  }
  if (versionId != vanilla) {
    fs::path own = client_jar_path(versionId);
    if (!fs::exists(own)) {
      fs::create_directories(own.parent_path(), ec);
      fs::copy_file(client_jar_path(vanilla), own, ec);
    }
  }
  frac(0.05f);

  // --- libraries ---
  Features feat;
  std::vector<DlItem> items;
  struct Native { fs::path jar; std::vector<std::string> exclude; };
  std::vector<Native> natives;
  std::vector<std::string> missingNoUrl;
  for (auto& lib : active_libraries(merged, feat)) {
    const std::string name = lib.value("name", "");
    const json dl = lib.value("downloads", json::object());
    // main artifact
    if (!(lib.contains("natives") && !dl.contains("artifact"))) {
      DlItem it;
      if (dl.contains("artifact")) {
        auto& a = dl["artifact"];
        it.url = a.value("url", "");
        it.sha1 = a.value("sha1", "");
        it.size = a.value("size", (int64_t)0);
        it.path = library_file(lib).string();
      } else {
        std::string base = lib.value("url", "https://libraries.minecraft.net/");
        if (!ends_with(base, "/")) base += "/";
        std::string mp = maven_path(name);
        it.url = base + mp;
        it.sha1 = lib.value("sha1", "");
        it.path = (paths().libraries() / mp).string();
      }
      if (it.url.empty()) {
        if (!fs::exists(it.path)) missingNoUrl.push_back(name);
      } else {
        items.push_back(it);
      }
    }
    // legacy natives (classifier jars that get extracted)
    if (lib.contains("natives") && lib["natives"].contains(os_name())) {
      std::string cls = lib["natives"][os_name()].get<std::string>();
      cls = replace_all(cls, "${arch}", os_arch() == "x86" ? "32" : "64");
      if (dl.contains("classifiers") && dl["classifiers"].contains(cls)) {
        auto& a = dl["classifiers"][cls];
        DlItem it{a.value("url", ""), (paths().libraries() / a.value("path", maven_path(name) + "-" + cls)).string(),
                  a.value("sha1", ""), a.value("size", (int64_t)0)};
        items.push_back(it);
        Native n;
        n.jar = it.path;
        n.exclude.push_back("META-INF/");
        for (auto& e : lib.value("extract", json::object()).value("exclude", json::array())) n.exclude.push_back(e.get<std::string>());
        natives.push_back(n);
      }
    }
  }
  if (!missingNoUrl.empty()) {
    std::string s;
    for (auto& n : missingNoUrl) s += "\n  " + n;
    throw std::runtime_error("libraries missing and no download URL (loader install incomplete?):" + s);
  }
  say("Downloading " + std::to_string(items.size()) + " libraries");
  {
    Progress sub;
    std::atomic<bool> stop{false};
    std::thread watcher([&] {  // map sub-progress into 5%..35%
      while (!stop) { frac(0.05f + 0.30f * sub.frac); std::this_thread::sleep_for(std::chrono::milliseconds(100)); }
    });
    bool ok = download_all(items, threads, p ? &sub : &sub, &err);
    stop = true;
    watcher.join();
    if (!ok) throw std::runtime_error("library download failed: " + err);
  }
  frac(0.35f);

  // --- natives ---
  fs::path nativesDir = paths().versions() / versionId / "natives";
  if (!natives.empty()) {
    fs::path marker = nativesDir / ".extracted";
    if (!fs::exists(marker)) {
      fs::remove_all(nativesDir, ec);
      for (auto& n : natives)
        if (!unzip(n.jar, nativesDir, &err, n.exclude)) throw std::runtime_error("natives extraction failed: " + err);
      write_file(marker, "ok");
    }
  } else {
    fs::create_directories(nativesDir, ec);
  }

  // --- logging config ---
  if (merged.contains("logging") && merged["logging"].contains("client")) {
    auto& f = merged["logging"]["client"]["file"];
    if (f.contains("url")) {
      DlItem it{f.value("url", ""), (paths().assets() / "log_configs" / f.value("id", "client-log.xml")).string(), f.value("sha1", ""), 0};
      std::string e2;
      if (!http_download(it, &e2, p)) log_warn("log config download failed: " + e2);
    }
  }

  // --- assets ---
  if (merged.contains("assetIndex")) {
    auto& ai = merged["assetIndex"];
    std::string aid = ai.value("id", "legacy");
    fs::path idxPath = paths().assets() / "indexes" / (aid + ".json");
    say("Downloading asset index " + aid);
    if (!http_download({ai.value("url", ""), idxPath.string(), ai.value("sha1", ""), 0}, &err, p))
      throw std::runtime_error("asset index download failed: " + err);
    json idx = load_json(idxPath, json());
    std::vector<DlItem> assets;
    bool isVirtual = idx.value("virtual", false);
    std::string assetBase = "https://resources.download.minecraft.net/";
    if (const char* ab = getenv("FTL_ASSET_BASE")) if (*ab) assetBase = ab;   // mirror / offline testing
    const json objs = idx.value("objects", json::object());   // one container: begin() and end() must come from the same object
    for (auto it = objs.begin(); it != objs.end(); ++it) {
      std::string h = it.value().value("hash", "");
      if (h.size() < 2) continue;
      DlItem d{assetBase + h.substr(0, 2) + "/" + h,
               (paths().assets() / "objects" / h.substr(0, 2) / h).string(), h, it.value().value("size", (int64_t)0)};
      d.trustSize = true;
      assets.push_back(d);
    }
    say("Checking " + std::to_string(assets.size()) + " assets");
    Progress sub;
    std::atomic<bool> stop{false};
    std::thread watcher([&] {
      while (!stop) { frac(0.35f + 0.60f * sub.frac); std::this_thread::sleep_for(std::chrono::milliseconds(100)); }
    });
    sub.cancel = p ? p->cancel.load() : false;
    bool ok = download_all(assets, std::max(threads, 8), &sub, &err);
    stop = true;
    watcher.join();
    if (!ok) throw std::runtime_error("asset download failed: " + err);
    if (isVirtual) {  // pre-1.7 layout: assets/virtual/legacy/<name>
      for (auto it = objs.begin(); it != objs.end(); ++it) {
        std::string h = it.value().value("hash", "");
        if (h.size() < 2) continue;
        fs::path src = paths().assets() / "objects" / h.substr(0, 2) / h;
        fs::path dst = paths().assets() / "virtual" / "legacy" / it.key();
        if (fs::exists(dst)) continue;
        if (fs::path(it.key()).is_absolute() || it.key().find("..") != std::string::npos) continue;
        fs::create_directories(dst.parent_path(), ec);
        fs::copy_file(src, dst, ec);
      }
    }
  }
  frac(1.0f);
  return nativesDir;
}

}  // namespace ftl
