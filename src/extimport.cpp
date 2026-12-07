// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "extimport.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <regex>
#include <set>

#include "loaders.hpp"

namespace ftl {

static bool is_release_id(const std::string& s) { return std::regex_match(s, std::regex(R"(\d+\.\d+(\.\d+)?)")); }
static bool is_vanilla_id(const std::string& s) {
  return is_release_id(s) || std::regex_match(s, std::regex(R"(\d\dw\d\d[a-z])")) || std::regex_match(s, std::regex(R"(\d+\.\d+(\.\d+)?-(pre|rc)\d+)"));
}

ExtVersion parse_version_id(const std::string& id, const std::string& inh) {
  ExtVersion v;
  std::smatch m;
  if (std::regex_match(id, m, std::regex(R"(fabric-loader-(.+)-(\d+\.\d+(?:\.\d+)?|\d\dw\d\d[a-z]))"))) { v.loader = Loader::Fabric; v.lv = m[1]; v.mc = m[2]; v.ok = true; return v; }
  if (std::regex_match(id, m, std::regex(R"(quilt-loader-(.+)-(\d+\.\d+(?:\.\d+)?|\d\dw\d\d[a-z]))"))) { v.loader = Loader::Quilt; v.lv = m[1]; v.mc = m[2]; v.ok = true; return v; }
  if (std::regex_match(id, m, std::regex(R"(neoforge-(\d+\.\d+\.\d+.*))", std::regex::icase))) {
    v.loader = Loader::NeoForge; v.lv = m[1]; v.mc = neoforge_mc_version(v.lv); v.ok = !v.mc.empty(); return v;
  }
  // 1.20.1-forge-47.2.0   and   TLauncher's 1.12.2-forge1.12.2-14.23.5.2860
  if (std::regex_match(id, m, std::regex(R"((\d+\.\d+(?:\.\d+)?)-forge-?(?:\d+\.\d+(?:\.\d+)?-)?(.+))", std::regex::icase))) {
    v.loader = Loader::Forge; v.mc = m[1]; v.lv = m[2]; v.ok = true; return v;
  }
  if (is_vanilla_id(id)) { v.mc = id; v.ok = true; return v; }
  if (!inh.empty() && is_vanilla_id(inh) && id != inh) {   // custom-named version built on a vanilla one: keep it vanilla
    v.mc = inh; v.ok = true;
  }
  return v;
}

static std::string read_text(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::vector<ExtCandidate> scan_minecraft_dir(const fs::path& root, const std::string& source) {
  std::vector<ExtCandidate> out;
  std::error_code ec;
  fs::path vdir = root / "versions";
  if (!fs::is_directory(vdir, ec)) return out;
  std::vector<std::string> ids;
  for (auto& e : fs::directory_iterator(vdir, ec)) {
    if (!e.is_directory(ec)) continue;
    std::string id = e.path().filename().u8string();
    if (fs::exists(e.path() / (id + ".json"), ec)) ids.push_back(id);
  }
  std::sort(ids.begin(), ids.end());
  for (auto& id : ids) {
    std::string inh;
    try { inh = json::parse(read_text(vdir / fs::u8path(id) / fs::u8path(id + ".json")), nullptr, false).value("inheritsFrom", ""); } catch (...) {}
    ExtVersion v = parse_version_id(id, inh);
    if (!v.ok) continue;
    ExtCandidate c;
    c.source = source; c.name = id; c.mcVersion = v.mc; c.loader = v.loader; c.loaderVersion = v.lv;
    c.gameDir = root; c.sharedRoot = true;
    out.push_back(c);
  }
  return out;
}

static std::map<std::string, std::string> parse_cfg(const std::string& txt) {
  std::map<std::string, std::string> m;
  size_t pos = 0;
  while (pos < txt.size()) {
    size_t e = txt.find('\n', pos);
    std::string line = txt.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
    pos = e == std::string::npos ? txt.size() : e + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    size_t eq = line.find('=');
    if (eq != std::string::npos) m[line.substr(0, eq)] = line.substr(eq + 1);
  }
  return m;
}

static bool read_mmc_instance(const fs::path& dir, const std::string& source, ExtCandidate& c) {
  std::error_code ec;
  json pack = json::parse(read_text(dir / "mmc-pack.json"), nullptr, false);
  if (pack.is_discarded() || !pack.contains("components")) return false;
  c = ExtCandidate();
  c.source = source;
  for (auto& comp : pack["components"]) {
    std::string uid = comp.value("uid", ""), ver = comp.value("version", "");
    if (uid == "net.minecraft") c.mcVersion = ver;
    else if (uid == "net.fabricmc.fabric-loader") { c.loader = Loader::Fabric; c.loaderVersion = ver; }
    else if (uid == "org.quiltmc.quilt-loader") { c.loader = Loader::Quilt; c.loaderVersion = ver; }
    else if (uid == "net.minecraftforge") { c.loader = Loader::Forge; c.loaderVersion = ver; }
    else if (uid == "net.neoforged") { c.loader = Loader::NeoForge; c.loaderVersion = ver; }
  }
  if (c.mcVersion.empty()) return false;
  auto cfg = parse_cfg(read_text(dir / "instance.cfg"));
  c.name = cfg.count("name") && !cfg["name"].empty() ? cfg["name"] : dir.filename().u8string();
  c.gameDir = fs::is_directory(dir / "minecraft", ec) ? dir / "minecraft" : dir / ".minecraft";
  return true;
}

std::vector<ExtCandidate> scan_mmc_instances(const fs::path& d, const std::string& source) {
  std::vector<ExtCandidate> out;
  std::error_code ec;
  ExtCandidate c;
  if (fs::exists(d / "mmc-pack.json", ec)) { if (read_mmc_instance(d, source, c)) out.push_back(c); return out; }   // a single instance
  if (!fs::is_directory(d, ec)) return out;
  std::vector<fs::path> dirs;
  for (auto& e : fs::directory_iterator(d, ec)) if (e.is_directory(ec)) dirs.push_back(e.path());
  std::sort(dirs.begin(), dirs.end());
  for (auto& p : dirs) if (fs::exists(p / "mmc-pack.json", ec) && read_mmc_instance(p, source, c)) out.push_back(c);
  return out;
}

static std::string env_or(const char* k) { const char* v = getenv(k); return v ? v : ""; }

std::vector<ExtCandidate> detect_external(const fs::path& extra) {
  std::vector<ExtCandidate> out;
  std::set<std::string> seen;
  auto add = [&](std::vector<ExtCandidate> v) {
    for (auto& c : v) {
      std::string key = c.source + "|" + c.gameDir.u8string() + "|" + c.name;
      if (seen.insert(key).second) out.push_back(std::move(c));
    }
  };
  std::vector<fs::path> mc, prism, multimc;
#ifdef _WIN32
  fs::path ad = env_or("APPDATA");
  if (!ad.empty()) { mc.push_back(ad / ".minecraft"); prism.push_back(ad / "PrismLauncher" / "instances"); prism.push_back(ad / "PolyMC" / "instances"); multimc.push_back(ad / "MultiMC" / "instances"); }
#elif defined(__APPLE__)
  fs::path h = env_or("HOME");
  if (!h.empty()) { mc.push_back(h / "Library/Application Support/minecraft"); prism.push_back(h / "Library/Application Support/PrismLauncher/instances"); }
#else
  fs::path h = env_or("HOME");
  if (!h.empty()) {
    mc.push_back(h / ".minecraft");
    prism.push_back(h / ".local/share/PrismLauncher/instances");
    prism.push_back(h / ".var/app/org.prismlauncher.PrismLauncher/data/PrismLauncher/instances");
    multimc.push_back(h / ".local/share/multimc/instances");
  }
#endif
  for (auto& p : mc) add(scan_minecraft_dir(p));
  for (auto& p : prism) add(scan_mmc_instances(p, "Prism Launcher"));
  for (auto& p : multimc) add(scan_mmc_instances(p, "MultiMC"));
  if (!extra.empty()) {
    auto a = scan_minecraft_dir(extra, "Folder");
    if (a.empty() && fs::is_directory(extra / ".minecraft")) a = scan_minecraft_dir(extra / ".minecraft", "Folder");
    if (a.empty()) a = scan_mmc_instances(extra, "Folder");
    add(a);
  }
  return out;
}

static int copy_tree(const fs::path& from, const fs::path& to, Progress* p) {
  std::error_code ec;
  if (!fs::exists(from, ec)) return 0;
  int n = 0;
  if (fs::is_regular_file(from, ec)) {
    fs::create_directories(to.parent_path(), ec);
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    return ec ? 0 : 1;
  }
  fs::create_directories(to, ec);
  for (auto it = fs::recursive_directory_iterator(from, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    fs::path rel = fs::relative(it->path(), from, ec);
    if (it->is_directory(ec)) { fs::create_directories(to / rel, ec); continue; }
    if (!it->is_regular_file(ec)) continue;
    fs::create_directories((to / rel).parent_path(), ec);
    fs::copy_file(it->path(), to / rel, fs::copy_options::overwrite_existing, ec);
    if (!ec && ++n % 25 == 0 && p) p->set_msg("Copying files (" + std::to_string(n) + ")");
  }
  return n;
}

int copy_external(const ExtCandidate& c, const fs::path& dest, const ExtCopyOptions& o, Progress* p) {
  int n = 0;
  bool modded = c.loader != Loader::Vanilla;
  std::vector<std::string> items = {"resourcepacks", "shaderpacks", "options.txt", "optionsof.txt", "servers.dat"};
  if (modded || !c.sharedRoot) { items.push_back("mods"); items.push_back("config"); }
  if (o.worlds) items.push_back("saves");
  for (auto& it : items) {
    if (p) p->set_msg("Copying " + it);
    n += copy_tree(c.gameDir / it, dest / it, p);
  }
  return n;
}

}  // namespace ftl
