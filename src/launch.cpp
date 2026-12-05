// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "launch.hpp"

#include "http.hpp"
#include "java.hpp"
#include "loaders.hpp"
#include "mojang.hpp"
#include "updater.hpp"

namespace ftl {

std::map<std::string, std::string> parse_env(const std::string& text) {
  std::map<std::string, std::string> m;
  for (auto& line : split(text, '\n')) {
    std::string l = trim(line);
    if (l.empty() || l[0] == '#') continue;
    size_t eq = l.find('=');
    if (eq == std::string::npos || eq == 0) continue;
    m[trim(l.substr(0, eq))] = trim(l.substr(eq + 1));
  }
  return m;
}

static std::string subst(std::string s, const std::map<std::string, std::string>& vars) {
  for (auto& [k, v] : vars) s = replace_all(s, "${" + k + "}", v);
  return s;
}

// Expands an "arguments" array (strings or {rules, value}) into plain strings.
static void expand_args(const json& arr, const Features& f, const std::map<std::string, std::string>& vars, std::vector<std::string>& out) {
  for (auto& a : arr) {
    if (a.is_string()) { out.push_back(subst(a.get<std::string>(), vars)); continue; }
    if (!a.is_object() || !rules_allow(a.value("rules", json::array()), f)) continue;
    const json& v = a["value"];
    if (v.is_string()) out.push_back(subst(v.get<std::string>(), vars));
    else if (v.is_array()) for (auto& s : v) out.push_back(subst(s.get<std::string>(), vars));
  }
}

ServerAddress parse_server_address(const std::string& text) {
  ServerAddress a;
  std::string s = trim(text);
  if (s.empty()) return a;
  std::string host = s;
  int port = 25565;
  if (s.front() == '[') {                       // [::1]:25565
    size_t e = s.find(']');
    if (e == std::string::npos) return a;
    host = s.substr(1, e - 1);
    if (e + 1 < s.size()) {
      if (s[e + 1] != ':') return a;
      s = s.substr(e + 2);
      if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos || s.size() > 5) return a;
      port = atoi(s.c_str());
    }
  } else if (std::count(s.begin(), s.end(), ':') > 1) {
    return a;                                   // bare IPv6 is ambiguous: use [addr]:port
  } else if (std::count(s.begin(), s.end(), ':') == 1) {
    size_t c = s.find(':');
    host = s.substr(0, c);
    std::string p = s.substr(c + 1);
    if (p.empty() || p.find_first_not_of("0123456789") != std::string::npos || p.size() > 5) return a;
    port = atoi(p.c_str());
  }
  if (host.empty() || port < 1 || port > 65535) return a;
  for (char ch : host) if (!(isalnum((unsigned char)ch) || ch == '.' || ch == '-' || ch == '_' || ch == ':')) return a;
  a.host = host; a.port = port;
  return a;
}

std::string authlib_injector_arg(const fs::path& jar) {
  return "-javaagent:" + jar.string() + "=" + kElyInjectorUrl;
}

fs::path find_authlib_jar(const fs::path& dir) {
  std::error_code ec;
  std::string best;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    std::string n = it->path().filename().string();
    if (!starts_with(n, "authlib-injector-") || !ends_with(n, ".jar")) continue;
    if (best.empty() || n > best) best = n;   // same-length versions sort right; good enough for 1.2.x
  }
  return best.empty() ? fs::path() : dir / best;
}

std::string authlib_asset_url(const json& rel, std::string* sha256) {
  if (!rel.is_object() || !rel.contains("assets") || !rel["assets"].is_array()) return "";
  for (auto& a : rel["assets"]) {
    std::string n = a.value("name", "");
    if (!starts_with(n, "authlib-injector-") || !ends_with(n, ".jar") || n.find("sources") != std::string::npos) continue;
    std::string u = a.value("browser_download_url", "");
    if (!starts_with(u, "https://")) continue;
    if (sha256) { std::string d = a.value("digest", ""); *sha256 = starts_with(d, "sha256:") ? lower(d.substr(7)) : ""; }
    return u;
  }
  return "";
}

fs::path ensure_authlib_injector(Progress* p) {
  fs::path dir = paths().root / "authlib";
  fs::path have = find_authlib_jar(dir);
  if (!have.empty()) return have;
  if (p) p->set_msg("Downloading authlib-injector");
  std::string url = "https://github.com/yushijinhun/authlib-injector/releases/download/v1.2.5/authlib-injector-1.2.5.jar", sha;
  HttpResp r = http_get("https://api.github.com/repos/yushijinhun/authlib-injector/releases/latest",
                        {"Accept: application/vnd.github+json"}, 15);
  if (r.ok()) {
    json j = json::parse(r.body, nullptr, false);
    std::string u = j.is_discarded() ? "" : authlib_asset_url(j, &sha);
    if (!u.empty()) url = u; else sha.clear();
  }
  std::error_code ec;
  fs::create_directories(dir, ec);
  DlItem it; it.url = url; it.path = (dir / url.substr(url.rfind('/') + 1)).string();
  std::string err;
  if (!http_download(it, &err, p)) throw std::runtime_error("cannot download authlib-injector (needed for Ely.by): " + err);
  fs::path jar = it.path;
  if (!sha.empty()) {
    std::string got = sha256_file(jar);
    if (got != sha) { fs::remove(jar, ec); throw std::runtime_error("authlib-injector download is corrupt (checksum mismatch)"); }
  }
  return jar;
}

LaunchPlan build_launch(const Instance& inst, const GlobalSettings& eff, const Account& acc, const json& merged,
                        const fs::path& javaExe, const fs::path& nativesDir, const fs::path& authlibJar) {
  LaunchPlan plan;
  const std::string versionId = inst.versionId.empty() ? inst.mcVersion : inst.versionId;
  Features feat;
  feat.has_custom_resolution = !eff.fullscreen;
  const ServerAddress server = parse_server_address(inst.settings.joinServer);
  feat.is_quick_play_multiplayer = server.valid();

  // classpath
  std::string cp;
  for (auto& lib : active_libraries(merged, feat)) {
    bool hasArtifact = lib.contains("downloads") && lib["downloads"].contains("artifact");
    if (lib.contains("natives") && !hasArtifact) continue;  // extracted natives are not on the classpath
    if (!cp.empty()) cp += cp_sep();
    cp += library_file(lib).string();
  }
  if (!cp.empty()) cp += cp_sep();
  cp += client_jar_path(versionId).string();

  std::string assetsId = merged.contains("assetIndex") ? merged["assetIndex"].value("id", "legacy") : "legacy";
  fs::path assetsRoot = paths().assets();
  fs::path gameAssets = assetsRoot;
  json idx = load_json(assetsRoot / "indexes" / (assetsId + ".json"), json::object());
  if (idx.value("virtual", false)) gameAssets = assetsRoot / "virtual" / "legacy";
  if (idx.value("map_to_resources", false)) gameAssets = inst.gameDir() / "resources";

  std::map<std::string, std::string> vars = {
      {"auth_player_name", acc.name},
      {"version_name", versionId},
      {"game_directory", inst.gameDir().string()},
      {"assets_root", assetsRoot.string()},
      {"assets_index_name", assetsId},
      {"auth_uuid", acc.uuid},
      {"auth_access_token", acc.launch_token()},
      {"auth_session", "token:" + acc.launch_token() + ":" + acc.uuid},
      {"clientid", ""},
      {"auth_xuid", ""},
      {"user_type", acc.user_type()},
      {"version_type", merged.value("type", "release")},
      {"user_properties", "{}"},
      {"resolution_width", std::to_string(eff.width)},
      {"resolution_height", std::to_string(eff.height)},
      {"natives_directory", nativesDir.string()},
      {"launcher_name", kAppName},
      {"launcher_version", kAppVersion},
      {"classpath", cp},
      {"library_directory", paths().libraries().string()},
      {"classpath_separator", std::string(1, cp_sep())},
      {"game_assets", gameAssets.string()},
      {"quickPlayMultiplayer", server.host.empty() ? "" : (server.host.find(':') != std::string::npos ? "[" + server.host + "]" : server.host) + ":" + std::to_string(server.port)},
  };

  // wrapper (e.g. gamemoderun)
  for (auto& w : split_args(eff.wrapper)) plan.argv.push_back(w);
  plan.argv.push_back(javaExe.string());
  plan.argv.push_back("-Xms" + std::to_string(eff.minMemMB) + "M");
  plan.argv.push_back("-Xmx" + std::to_string(std::max(eff.maxMemMB, eff.minMemMB)) + "M");
  if (acc.is_ely() && !authlibJar.empty()) plan.argv.push_back(authlib_injector_arg(authlibJar));
  for (auto& a : split_args(eff.jvmArgs)) plan.argv.push_back(a);

  // vanilla log4j config (fixes the log4shell-era versions and quiets the console)
  if (merged.contains("logging") && merged["logging"].contains("client")) {
    auto& c = merged["logging"]["client"];
    fs::path cfg = assetsRoot / "log_configs" / c["file"].value("id", "client-log.xml");
    if (fs::exists(cfg) && c.contains("argument")) plan.argv.push_back(replace_all(c["argument"].get<std::string>(), "${path}", cfg.string()));
  }

  bool modernArgs = merged.contains("arguments");
  if (modernArgs && merged["arguments"].contains("jvm")) {
    expand_args(merged["arguments"]["jvm"], feat, vars, plan.argv);
  } else {  // legacy versions have no jvm section
    plan.argv.push_back("-Djava.library.path=" + nativesDir.string());
    plan.argv.push_back("-cp");
    plan.argv.push_back(cp);
  }
  plan.argv.push_back(merged.value("mainClass", "net.minecraft.client.main.Main"));

  if (modernArgs && merged["arguments"].contains("game")) {
    expand_args(merged["arguments"]["game"], feat, vars, plan.argv);
  } else {
    for (auto& a : split(merged.value("minecraftArguments", ""), ' '))
      if (!a.empty()) plan.argv.push_back(subst(a, vars));
    if (!eff.fullscreen) {
      plan.argv.push_back("--width"); plan.argv.push_back(std::to_string(eff.width));
      plan.argv.push_back("--height"); plan.argv.push_back(std::to_string(eff.height));
    }
  }
  if (server.valid()) {
    // 1.20+ describes --quickPlayMultiplayer in the version json; older versions take --server/--port.
    const bool hasQuickPlay = modernArgs && merged["arguments"].contains("game") && merged["arguments"]["game"].dump().find("quickPlayMultiplayer") != std::string::npos;
    if (!hasQuickPlay) {
      plan.argv.push_back("--server"); plan.argv.push_back(server.host);
      plan.argv.push_back("--port"); plan.argv.push_back(std::to_string(server.port));
    }
  }
  if (eff.fullscreen) plan.argv.push_back("--fullscreen");
  for (auto& a : split_args(eff.gameArgs)) plan.argv.push_back(a);

  plan.cwd = inst.gameDir();
  plan.env = parse_env(eff.envVars);
  plan.preLaunch = eff.preLaunch;
  plan.postExit = eff.postExit;
  plan.javaPath = javaExe.string();
  plan.showConsole = eff.showConsoleOnLaunch;
  plan.minimize = eff.minimizeOnLaunch;
  return plan;
}

LaunchPlan prepare_launch(Instance& inst, const Account& acc, const GlobalSettings& global, Progress* p) {
  GlobalSettings eff = effective(global, inst.settings);
  if (inst.mcVersion.empty()) throw std::runtime_error("instance has no Minecraft version");
  if (acc.name.empty()) throw std::runtime_error("no account selected");
  if (acc.has_token() && acc.accessToken.empty()) throw std::runtime_error(std::string(acc.type_label()) + " account is not signed in");

  std::error_code ec;
  fs::create_directories(inst.gameDir(), ec);

  // 1. vanilla
  if (p) p->set_msg("Resolving Minecraft " + inst.mcVersion);
  json vanilla = resolve_version(inst.mcVersion);
  install_game_files(vanilla, inst.mcVersion, eff.downloadThreads, p);

  auto java_for = [&](const json& v) -> fs::path {
    int major = required_java_major(v);
    if (!eff.autoJava && !eff.javaPath.empty()) {
      fs::path custom = eff.javaPath;
      if (!fs::exists(custom)) throw std::runtime_error("Java path does not exist: " + eff.javaPath);
      int have = detect_java_major(custom);
      if (have && have < major) log_warn("Java " + std::to_string(have) + " is older than the required Java " + std::to_string(major));
      return custom;
    }
    return ensure_java(major, p);
  };

  // 2. loader
  if (inst.loader != Loader::Vanilla) {
    bool installed = !inst.versionId.empty() && fs::exists(paths().versions() / inst.versionId / (inst.versionId + ".json"));
    if (!installed) {
      fs::path java = java_for(vanilla);
      inst.versionId = install_loader(inst.loader, inst.mcVersion, inst.loaderVersion, java, p);
      inst.save();
    }
  } else if (inst.versionId != inst.mcVersion) {
    inst.versionId = inst.mcVersion;
    inst.save();
  }

  const std::string versionId = inst.versionId.empty() ? inst.mcVersion : inst.versionId;
  json merged = resolve_version(versionId, false);
  fs::path natives = install_game_files(merged, versionId, eff.downloadThreads, p);

  // legacy "map_to_resources" asset layout: copy objects into <game>/resources
  if (merged.contains("assetIndex")) {
    json idx = load_json(paths().assets() / "indexes" / (merged["assetIndex"].value("id", "legacy") + ".json"), json::object());
    if (idx.value("map_to_resources", false)) {
      const json objs = idx.value("objects", json::object());
      for (auto it = objs.begin(); it != objs.end(); ++it) {
        std::string h = it.value().value("hash", "");
        if (h.size() < 2 || it.key().find("..") != std::string::npos || fs::path(it.key()).is_absolute()) continue;
        fs::path dst = inst.gameDir() / "resources" / it.key();
        if (fs::exists(dst)) continue;
        fs::create_directories(dst.parent_path(), ec);
        fs::copy_file(paths().assets() / "objects" / h.substr(0, 2) / h, dst, ec);
      }
    }
  }

  fs::path java = java_for(merged);
  fs::path authlib;
  if (acc.is_ely()) authlib = ensure_authlib_injector(p);
  if (p) { p->set_msg("Ready to launch"); p->frac = 1; }
  return build_launch(inst, eff, acc, merged, java, natives, authlib);
}

}  // namespace ftl
