// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "java.hpp"

#include <algorithm>
#include <cstdio>
#include <set>
#include <cstdlib>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "archive.hpp"
#include "http.hpp"

#ifdef _WIN32
#define EXE_NAME_JAVA "java.exe"
#else
#define EXE_NAME_JAVA "java"
#endif

namespace ftl {

static fs::path find_java_in(const fs::path& root) {
  std::error_code ec;
  if (!fs::exists(root, ec)) return {};
#ifdef _WIN32
  const char* exe = "java.exe";
#else
  const char* exe = "java";
#endif
  fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    if (it.depth() > 5) { it.disable_recursion_pending(); continue; }
    if (it->path().filename() == exe && it->path().parent_path().filename() == "bin" && !it->is_directory()) return it->path();
  }
  return {};
}

fs::path managed_java(int major) { return find_java_in(paths().runtimes() / ("java-" + std::to_string(major))); }

std::string adoptium_url(int major) {
  std::string os = os_name() == "osx" ? "mac" : os_name();
  return "https://api.adoptium.net/v3/binary/latest/" + std::to_string(major) + "/ga/" + os + "/" + os_arch() +
         "/jre/hotspot/normal/eclipse";
}

fs::path ensure_java(int major, Progress* p) {
  if (major < 8) major = 8;
  fs::path have = managed_java(major);
  if (!have.empty()) return have;

  if (p) p->set_msg("Downloading Java " + std::to_string(major));
  bool zip = os_name() == "windows";
  fs::path archive = paths().cache() / ("java-" + std::to_string(major) + (zip ? ".zip" : ".tar.gz"));
  std::string err;
  DlItem it{adoptium_url(major), archive.string(), "", 0};
  std::error_code ec;
  fs::remove(archive, ec);  // never trust a stale partial
  if (!http_download(it, &err, p)) throw std::runtime_error("Java download failed: " + err);

  if (p) p->set_msg("Extracting Java " + std::to_string(major));
  fs::path tmp = paths().runtimes() / ("java-" + std::to_string(major) + ".tmp");
  fs::remove_all(tmp, ec);
  bool ok = zip ? unzip(archive, tmp, &err) : untargz(archive, tmp, &err);
  if (!ok) { fs::remove_all(tmp, ec); throw std::runtime_error("Java extraction failed: " + err); }
  fs::path dest = paths().runtimes() / ("java-" + std::to_string(major));
  fs::remove_all(dest, ec);
  fs::rename(tmp, dest, ec);
  if (ec) throw std::runtime_error("cannot install Java: " + ec.message());
  fs::remove(archive, ec);
  fs::path j = managed_java(major);
  if (j.empty()) throw std::runtime_error("Java archive did not contain bin/java");
#ifndef _WIN32
  fs::permissions(j, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add, ec);
#endif
  log_info("Installed Java " + std::to_string(major) + " at " + j.string());
  return j;
}

int detect_java_major(const fs::path& javaExe) {
#ifdef _WIN32
  std::string cmd = "\"\"" + javaExe.string() + "\" -version 2>&1\"";  // outer quotes: cmd /c keeps paths with spaces intact
  FILE* f = _popen(cmd.c_str(), "r");
#else
  // single-quote escape the path
  std::string q = "'";
  for (char c : javaExe.string()) { if (c == '\'') q += "'\\''"; else q += c; }
  q += "'";
  std::string cmd = q + " -version 2>&1";
  FILE* f = popen(cmd.c_str(), "r");
#endif
  if (!f) return 0;
  std::string out;
  char buf[256];
  while (fgets(buf, sizeof buf, f)) out += buf;
#ifdef _WIN32
  _pclose(f);
#else
  pclose(f);
#endif
  return parse_java_major(out);
}

int parse_java_major(const std::string& out) {
  size_t a = out.find('"');
  if (a == std::string::npos) return 0;
  size_t b = out.find('"', a + 1);
  if (b == std::string::npos) return 0;
  std::string v = out.substr(a + 1, b - a - 1);  // 1.8.0_392 | 17.0.9 | 21 | 25-ea
  auto parts = split(v, '.');
  if (parts.empty()) return 0;
  int first = atoi(parts[0].c_str());   // atoi stops at "-ea" / "+"
  if (first == 1 && parts.size() > 1) return atoi(parts[1].c_str());
  return first > 0 ? first : 0;
}

int system_ram_mb() {
#ifdef _WIN32
  MEMORYSTATUSEX m; m.dwLength = sizeof m;
  if (GlobalMemoryStatusEx(&m)) return (int)(m.ullTotalPhys / (1024 * 1024));
  return 0;
#else
  FILE* f = fopen("/proc/meminfo", "r");
  if (!f) return 0;
  char line[256]; long long kb = 0;
  while (fgets(line, sizeof line, f)) if (sscanf(line, "MemTotal: %lld kB", &kb) == 1) break;
  fclose(f);
  return (int)(kb / 1024);
#endif
}

int suggested_max_mem_mb(int ram) {
  if (ram <= 0) return 4096;
  int v = ram / 4;
  v = std::clamp(v, 2048, 8192);
  return v / 256 * 256;
}

std::vector<JavaInstall> find_installed_javas() {
  std::vector<fs::path> roots, exes;
  auto env = [](const char* k) { const char* v = getenv(k); return v ? std::string(v) : std::string(); };
  std::string home = env("JAVA_HOME");
  if (!home.empty()) exes.push_back(fs::path(home) / "bin" / EXE_NAME_JAVA);
#ifdef _WIN32
  const char sep = ';';
  for (const char* pf : {"ProgramFiles", "ProgramFiles(x86)", "LocalAppData"}) {
    std::string base = env(pf);
    if (base.empty()) continue;
    for (const char* v : {"Java", "Eclipse Adoptium", "Microsoft", "Zulu", "BellSoft", "Amazon Corretto", "Semeru", "AdoptOpenJDK", "Programs\\Eclipse Adoptium"})
      roots.push_back(fs::path(base) / v);
  }
  std::string appdata = env("APPDATA");
  if (!appdata.empty()) roots.push_back(fs::path(appdata) / ".minecraft" / "runtime");
#else
  const char sep = ':';
  for (const char* r : {"/usr/lib/jvm", "/usr/java", "/opt/java", "/Library/Java/JavaVirtualMachines"}) roots.push_back(r);
  std::string h = env("HOME");
  if (!h.empty()) { roots.push_back(fs::path(h) / ".sdkman/candidates/java"); roots.push_back(fs::path(h) / ".jdks"); }
#endif
  for (auto& p : split(env("PATH"), sep)) if (!p.empty()) exes.push_back(fs::path(p) / EXE_NAME_JAVA);
  std::error_code ec;
  for (auto& r : roots) {
    if (!fs::is_directory(r, ec)) continue;
    for (auto& e : fs::directory_iterator(r, ec)) {
      if (!e.is_directory(ec)) continue;
      for (const char* sub : {"bin", "Contents/Home/bin", "jre/bin"}) exes.push_back(e.path() / sub / EXE_NAME_JAVA);
      // .minecraft/runtime/<name>/<platform>/<name>/bin
      if (fs::is_directory(e.path(), ec))
        for (auto& e2 : fs::directory_iterator(e.path(), ec))
          if (e2.is_directory(ec)) { exes.push_back(e2.path() / "bin" / EXE_NAME_JAVA); for (auto& e3 : fs::directory_iterator(e2.path(), ec)) if (e3.is_directory(ec)) exes.push_back(e3.path() / "bin" / EXE_NAME_JAVA); }
    }
  }
  for (int m : {8, 11, 16, 17, 21, 25}) { fs::path mj = managed_java(m); if (!mj.empty()) exes.push_back(mj); }
  std::vector<JavaInstall> out;
  std::set<std::string> seen;
  for (auto& x : exes) {
    if (!fs::is_regular_file(x, ec)) continue;
    std::string key = fs::weakly_canonical(x, ec).string();
    if (!seen.insert(key).second) continue;
    int major = detect_java_major(x);
    if (major <= 0) continue;
    out.push_back({x, major, starts_with(key, paths().root.string()) ? "managed by Lumex" : "system"});
  }
  std::sort(out.begin(), out.end(), [](const JavaInstall& a, const JavaInstall& b) { return a.major != b.major ? a.major > b.major : a.exe < b.exe; });
  return out;
}

int required_java_major(const json& v) {
  if (v.contains("javaVersion") && v["javaVersion"].contains("majorVersion")) return v["javaVersion"].value("majorVersion", 8);
  return 8;
}

}  // namespace ftl
