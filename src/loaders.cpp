// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "loaders.hpp"

#include <algorithm>
#include <regex>
#include <set>

#include "http.hpp"
#include "mojang.hpp"
#include "process.hpp"

namespace ftl {

std::string neoforge_mc_version(const std::string& v) {
  auto parts = split(v.substr(0, v.find('-')), '.');
  if (parts.size() < 2) return "";
  int a = atoi(parts[0].c_str()), b = atoi(parts[1].c_str());
  if (a <= 0) return "";
  return "1." + std::to_string(a) + (b == 0 ? "" : "." + std::to_string(b));
}

// ---------------- version lists ----------------
static std::vector<std::string> fabric_versions(const std::string& mc) {
  json j = http_get_json("https://meta.fabricmc.net/v2/versions/loader/" + url_encode(mc));
  std::vector<std::string> out;
  for (auto& e : j) out.push_back(e["loader"].value("version", ""));
  return out;
}

static std::vector<std::string> quilt_versions(const std::string& mc) {
  json j = http_get_json("https://meta.quiltmc.org/v3/versions/loader/" + url_encode(mc));
  std::vector<std::string> out;
  for (auto& e : j) if (e.contains("loader")) out.push_back(e["loader"].value("version", ""));
  return out;
}

static std::vector<std::string> forge_versions(const std::string& mc) {
  HttpResp r = http_get("https://maven.minecraftforge.net/net/minecraftforge/forge/maven-metadata.xml");
  if (!r.ok()) throw std::runtime_error("cannot fetch Forge versions: " + (r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error));
  std::vector<std::string> out;
  std::regex re("<version>([^<]+)</version>");
  std::string prefix = mc + "-";
  for (std::sregex_iterator it(r.body.begin(), r.body.end(), re), end; it != end; ++it) {
    std::string v = (*it)[1];
    if (starts_with(v, prefix)) out.push_back(v.substr(prefix.size()));  // keep suffix (e.g. 47.3.0 or 10.13.4.1614-1.7.10)
  }
  std::reverse(out.begin(), out.end());
  return out;
}

static std::vector<std::string> neoforge_versions(const std::string& mc) {
  std::vector<std::string> out;
  json j = http_get_json("https://maven.neoforged.net/api/maven/versions/releases/net/neoforged/neoforge");
  for (auto& v : j.value("versions", json::array())) {
    std::string s = v.get<std::string>();
    if (neoforge_mc_version(s) == mc) out.push_back(s);
  }
  if (mc == "1.20.1") {  // early NeoForge shipped as net.neoforged:forge
    try {
      json k = http_get_json("https://maven.neoforged.net/api/maven/versions/releases/net/neoforged/forge");
      for (auto& v : k.value("versions", json::array())) {
        std::string s = v.get<std::string>();
        if (starts_with(s, "1.20.1-")) out.push_back("forge:" + s);
      }
    } catch (...) {}
  }
  std::reverse(out.begin(), out.end());
  return out;
}

std::vector<std::string> loader_versions(Loader l, const std::string& mc) {
  switch (l) {
    case Loader::Fabric: return fabric_versions(mc);
    case Loader::Quilt: return quilt_versions(mc);
    case Loader::Forge: return forge_versions(mc);
    case Loader::NeoForge: return neoforge_versions(mc);
    default: return {};
  }
}

// ---------------- install ----------------
static std::set<std::string> version_dirs() {
  std::set<std::string> s;
  std::error_code ec;
  for (auto& e : fs::directory_iterator(paths().versions(), ec))
    if (e.is_directory() && fs::exists(e.path() / (e.path().filename().string() + ".json"))) s.insert(e.path().filename().string());
  return s;
}

static std::string install_fabric_like(Loader l, const std::string& mc, const std::string& lv, Progress* p) {
  const char* label = loader_label(l);
  if (p) p->set_msg(std::string("Installing ") + label + " " + lv);
  std::string url = std::string(l == Loader::Quilt ? "https://meta.quiltmc.org/v3" : "https://meta.fabricmc.net/v2") + "/versions/loader/" + url_encode(mc) + "/" + url_encode(lv) + "/profile/json";
  HttpResp r = http_get(url);
  if (!r.ok()) throw std::runtime_error(std::string("cannot fetch ") + label + " profile (HTTP " + std::to_string(r.status) + ") " + r.error);
  json j = json::parse(r.body, nullptr, false);
  if (j.is_discarded() || !j.contains("id")) throw std::runtime_error(std::string("invalid ") + label + " profile");
  std::string id = j["id"].get<std::string>();
  if (id.find('/') != std::string::npos || id.find("..") != std::string::npos) throw std::runtime_error(std::string("bad ") + label + " id");
  write_file(paths().versions() / id / (id + ".json"), j.dump(2));
  return id;
}

static std::string install_with_installer(Loader l, const std::string& mc, const std::string& lv,
                                          const fs::path& javaExe, Progress* p) {
  std::string url, jarName;
  if (l == Loader::Forge) {
    std::string full = mc + "-" + lv;
    jarName = "forge-" + full + "-installer.jar";
    url = "https://maven.minecraftforge.net/net/minecraftforge/forge/" + full + "/" + jarName;
  } else {
    if (starts_with(lv, "forge:")) {  // legacy 1.20.1 NeoForge
      std::string full = lv.substr(6);
      jarName = "forge-" + full + "-installer.jar";
      url = "https://maven.neoforged.net/releases/net/neoforged/forge/" + full + "/" + jarName;
    } else {
      jarName = "neoforge-" + lv + "-installer.jar";
      url = "https://maven.neoforged.net/releases/net/neoforged/neoforge/" + lv + "/" + jarName;
    }
  }
  if (jarName.find('/') != std::string::npos || jarName.find("..") != std::string::npos) throw std::runtime_error("bad loader version");
  fs::path installer = paths().cache() / "installers" / jarName;
  if (p) p->set_msg(std::string("Downloading ") + loader_label(l) + " installer");
  std::string err;
  if (!http_download({url, installer.string(), "", 0}, &err, p)) throw std::runtime_error("installer download failed: " + err);

  // The installers expect a launcher_profiles.json next to versions/ and libraries/.
  fs::path prof = paths().root / "launcher_profiles.json";
  if (!fs::exists(prof)) write_file(prof, R"({"profiles":{},"version":3})");

  auto before = version_dirs();
  if (p) p->set_msg(std::string("Running ") + loader_label(l) + " installer (downloads libraries, can take a few minutes)");
  ProcSpec spec;
  spec.argv = {javaExe.string(), "-jar", installer.string(), "--installClient", paths().root.string()};
  spec.cwd = paths().root;
  std::string tail;
  int code = run_sync(spec, [&](const std::string& line) {
    launcher_log().push("[installer] " + line);
    tail += line + "\n";
    if (tail.size() > 4000) tail.erase(0, tail.size() - 4000);
  }, &err);
  if (code != 0) {
    // A failed run leaves a possibly corrupt jar; remove it so the next attempt re-downloads.
    std::error_code ec;
    fs::remove(installer, ec);
    throw std::runtime_error("installer failed (exit " + std::to_string(code) + ")" + (err.empty() ? "" : ": " + err) + "\n" + tail);
  }
  auto after = version_dirs();
  std::vector<std::string> fresh;
  for (auto& v : after) if (!before.count(v)) fresh.push_back(v);
  std::string needle = starts_with(lv, "forge:") ? lv.substr(6) : lv;
  std::string pick;
  for (auto& v : fresh) if (v.find(needle) != std::string::npos || fresh.size() == 1) pick = v;
  if (pick.empty()) {  // reinstall: version dir already existed
    for (auto& v : after) {
      json j = load_json(paths().versions() / v / (v + ".json"), json::object());
      if (j.value("inheritsFrom", "") == mc && v.find(needle) != std::string::npos) pick = v;
    }
  }
  if (pick.empty()) throw std::runtime_error("installer finished but no version was created");
  return pick;
}

std::string install_loader(Loader l, const std::string& mc, const std::string& lv, const fs::path& javaExe, Progress* p) {
  if (lv.empty()) throw std::runtime_error("no loader version selected");
  switch (l) {
    case Loader::Fabric:
    case Loader::Quilt: return install_fabric_like(l, mc, lv, p);
    case Loader::Forge:
    case Loader::NeoForge: return install_with_installer(l, mc, lv, javaExe, p);
    default: return mc;
  }
}

}  // namespace ftl
