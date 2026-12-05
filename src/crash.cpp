// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "crash.hpp"

#include <algorithm>
#include <ctime>
#include <set>

#include "http.hpp"

namespace ftl {

int java_for_class_version(int major) {
  if (major < 45 || major > 100) return 0;
  int j = major - 44;          // 52 -> 8, 61 -> 17, 65 -> 21
  return j >= 1 ? j : 0;
}

namespace {

std::vector<std::string> lines_of(const std::string& t) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i <= t.size()) {
    size_t e = t.find('\n', i);
    if (e == std::string::npos) e = t.size();
    std::string l = t.substr(i, e - i);
    if (!l.empty() && l.back() == '\r') l.pop_back();
    out.push_back(std::move(l));
    i = e + 1;
  }
  return out;
}

bool has(const std::string& s, const char* needle) { return s.find(needle) != std::string::npos; }

// text between the first pair of quotes (' or ") after `from`
std::string quoted(const std::string& s, size_t from = 0) {
  size_t a = s.find_first_of("'\"", from);
  if (a == std::string::npos) return "";
  size_t b = s.find(s[a], a + 1);
  if (b == std::string::npos) return "";
  return s.substr(a + 1, b - a - 1);
}

int number_after(const std::string& s, const std::string& key) {
  size_t p = s.find(key);
  if (p == std::string::npos) return 0;
  p += key.size();
  while (p < s.size() && !isdigit((unsigned char)s[p])) p++;
  return atoi(s.c_str() + p);
}

void add_unique(std::vector<std::string>& v, const std::string& s) {
  if (!s.empty() && std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s);
}

std::string join(const std::vector<std::string>& v, size_t maxItems = 6) {
  std::string out;
  for (size_t i = 0; i < v.size() && i < maxItems; i++) out += (i ? "; " : "") + v[i];
  if (v.size() > maxItems) out += "; +" + std::to_string(v.size() - maxItems) + " more";
  return out;
}

}  // namespace

std::vector<CrashFinding> analyze_crash_text(const std::string& text) {
  std::vector<CrashFinding> out;
  auto lines = lines_of(text);
  auto add = [&](CrashFinding::Level lv, const char* id, const char* title, const std::string& detail, const std::string& advice) {
    for (auto& f : out) if (f.id == id) return;
    out.push_back({lv, id, title, detail, advice});
  };

  std::vector<std::string> missingDeps, mixinMods, suspected, duplicates, missingClasses;
  bool fabricApiMissing = false;
  int needJava = 0, haveJava = 0;
  bool oom = false, heapReserve = false, glDriver = false, jvmCrash = false;
  std::string frame, noSuchMethod, javaVersionInfo;
  bool inForgeDeps = false, inSuspect = false, inFabricProblems = false;

  for (size_t i = 0; i < lines.size(); i++) {
    const std::string& l = lines[i];
    std::string t = l;
    t.erase(0, t.find_first_not_of(" \t"));

    if (has(l, "java.lang.OutOfMemoryError")) oom = true;
    if (has(l, "Could not reserve enough space") || has(l, "Invalid maximum heap size") || has(l, "Initial heap size set to a larger value")) heapReserve = true;

    // "class file version 65.0 ... up to 61.0"
    if (has(l, "UnsupportedClassVersionError") || has(l, "more recent version of the Java Runtime")) {
      int need = number_after(l, "class file version ");
      int up = number_after(l, "up to ");
      if (need) needJava = java_for_class_version(need);
      if (up) haveJava = java_for_class_version(up);
    }
    if (has(l, "Unsupported class file major version")) needJava = std::max(needJava, java_for_class_version(number_after(l, "major version ")));
    if (has(l, "requires java") || has(l, "Requires Java")) {   // Fabric / NeoForge: "requires Java 21 or higher"
      int j = number_after(l, "ava ");
      if (j >= 8 && j <= 30) needJava = std::max(needJava, j);
    }

    // Fabric
    if (has(l, "Incompatible mod set") || has(l, "Mod resolution failed")) inFabricProblems = true;
    if (inFabricProblems || has(l, "requires ") ) {
      if ((has(l, " requires ") || has(l, "depends on")) && (has(l, "which is missing") || has(l, "missing!") || has(l, "is missing") || has(l, "Missing or unsupported") || has(l, "any version of") || has(l, "version "))
          && (has(l, "Mod '") || has(l, "Mod \"") || has(l, "mod '"))) {
        add_unique(missingDeps, t.substr(0, 200));
        if (has(l, "fabric-api") || has(l, "fabric api") || has(l, "Fabric API")) fabricApiMissing = true;
      }
    }
    if (inFabricProblems && !t.empty() && t[0] == '-' && has(t, "requires")) add_unique(missingDeps, t.substr(0, 200));
    if (inFabricProblems && t.empty() && i > 0 && !lines[i - 1].empty() && !has(lines[i - 1], "Incompatible")) inFabricProblems = false;

    // Forge / NeoForge
    if (has(l, "Missing or unsupported mandatory dependencies")) { inForgeDeps = true; continue; }
    if (inForgeDeps) {
      if (has(t, "Mod ID:")) {
        std::string id = quoted(t, t.find("Mod ID:"));
        std::string by = has(t, "Requested by:") ? quoted(t, t.find("Requested by:")) : "";
        std::string range = has(t, "Expected range:") ? quoted(t, t.find("Expected range:")) : "";
        std::string actual = has(t, "Actual version:") ? quoted(t, t.find("Actual version:")) : "";
        std::string s = id + (by.empty() ? "" : " (needed by " + by + ")") + (range.empty() ? "" : ", wanted " + range) + (actual.empty() ? "" : ", found " + actual);
        add_unique(missingDeps, s);
      } else if (t.empty() || !(t[0] == '\t' || l[0] == ' ' || l[0] == '\t')) inForgeDeps = false;
    }
    if (has(l, "Mod loading error") || has(l, "Mod loading issue") || has(l, "ModLoadingException")) {
      // NeoForge: "- Mod X requires Y 1.2 or above"
      for (size_t k = i; k < lines.size() && k < i + 12; k++)
        if (has(lines[k], "requires") && has(lines[k], "Mod ")) { std::string x = lines[k]; x.erase(0, x.find_first_not_of(" \t-")); add_unique(missingDeps, x.substr(0, 200)); }
    }

    // duplicates
    if (has(l, "Duplicate mod") || has(l, "Found duplicate mods") || has(l, "duplicate mods")) add_unique(duplicates, t.substr(0, 200));
    if (has(l, "DuplicateModsFoundException")) add_unique(duplicates, "two copies of the same mod are installed");
    if (has(l, "Duplicate") && has(l, ".jar") && has(l, "mods/")) add_unique(duplicates, t.substr(0, 200));

    // Mixins: "Mixin apply for mod sodium failed sodium.mixins.json:..." / "[xyz.mixins.json]"
    if (has(l, "Mixin apply") || has(l, "InvalidMixinException") || has(l, "MixinApplyError") || has(l, "Mixin transformation") || has(l, "MixinTransformerError")) {
      size_t p = l.find("for mod ");
      if (p != std::string::npos) {
        size_t e = l.find_first_of(" :", p + 8);
        add_unique(mixinMods, l.substr(p + 8, e == std::string::npos ? std::string::npos : e - p - 8));
      }
      size_t m = l.find(".mixins.json");
      if (m == std::string::npos) m = l.find(".mixin.json");
      if (m != std::string::npos) {
        size_t s = l.find_last_of(" [:{(@", m);
        add_unique(mixinMods, l.substr(s == std::string::npos ? 0 : s + 1, m - (s == std::string::npos ? 0 : s + 1)));
      }
      if (mixinMods.empty()) add_unique(mixinMods, "(mod not named in this line)");
    }

    // crash-report "Suspected Mod" sections
    if (has(l, "Suspected Mod")) {
      inSuspect = true;
      if (has(l, "Suspected Mod: ")) add_unique(suspected, t.substr(t.find("Suspected Mod: ") + 15));
      if (has(l, "None")) inSuspect = false;
      continue;
    }
    if (inSuspect) {
      if (t.empty() || t.rfind("--", 0) == 0 || t.rfind("Stacktrace", 0) == 0) inSuspect = false;
      else if (l[0] == '\t' || l[0] == ' ') {
        if (!has(t, "Mod File:") && !has(t, "Failure message") && !has(t, "Mod Version") && !has(t, "Mod Issue URL") && !has(t, "Exception message") && t[0] != '\xc2' && t.rfind("java.", 0) != 0 && t.rfind("at ", 0) != 0 && t.find('(') != std::string::npos)
          add_unique(suspected, t.substr(0, 120));
      }
    }

    // classes that vanished / changed signature
    if (has(l, "NoClassDefFoundError") || has(l, "ClassNotFoundException") || has(l, "NoSuchMethodError") || has(l, "NoSuchFieldError") || has(l, "AbstractMethodError")) {
      std::string x = t;
      size_t p = x.find("Error:"); if (p == std::string::npos) p = x.find("Exception:");
      if (p != std::string::npos) x = x.substr(p + 6);
      x.erase(0, x.find_first_not_of(" "));
      add_unique(missingClasses, x.substr(0, 160));
    }

    // graphics
    if (has(l, "GLFW error 65542") || has(l, "WGL: The driver does not appear to support OpenGL") || has(l, "Pixel format not accelerated") || has(l, "GLX: Failed to create context") ||
        has(l, "OpenGL 3.2") || has(l, "GLFW error 65543") || has(l, "failed to create window") )
      glDriver = true;

    // JVM crash (hs_err)
    if (has(l, "A fatal error has been detected by the Java Runtime Environment")) jvmCrash = true;
    if (t.rfind("# Problematic frame:", 0) == 0 && i + 1 < lines.size()) frame = lines[i + 1];
    if (has(l, "EXCEPTION_ACCESS_VIOLATION") || has(l, "SIGSEGV")) jvmCrash = true;
    if (has(l, "Java Version:") && javaVersionInfo.empty()) javaVersionInfo = t;
  }

  if (oom)
    add(CrashFinding::Error, "oom", N_("Not enough memory"), N_("The game ran out of Java heap memory (OutOfMemoryError)."),
        N_("Give the game more memory in Settings > Memory (for example 4-6 GB for a modpack) and close other programs. Remove heavy mods or shaders if it keeps happening."));
  if (heapReserve)
    add(CrashFinding::Error, "heap-reserve", N_("The memory setting is too large"), N_("Java could not reserve the requested memory."),
        N_("Lower the maximum memory in Settings > Memory. It must be less than the free RAM of this computer."));
  if (needJava)
    add(CrashFinding::Error, "java-version", N_("Wrong Java version"),
        "A mod or the game needs Java " + std::to_string(needJava) + (haveJava ? ", but Java " + std::to_string(haveJava) + " is running." : "."),
        "Turn on automatic Java in Settings > Java, or pick a Java " + std::to_string(needJava) + " installation with the Detect button.");
  if (!missingDeps.empty()) {
    add(CrashFinding::Error, "missing-dep", N_("A mod is missing a required mod or has the wrong version"), join(missingDeps),
        fabricApiMissing ? N_("Install Fabric API (Download mods > search \"Fabric API\") and make sure the other versions match your Minecraft version.")
                         : N_("Install the missing mod, or update/replace the one that asks for it. Use Download mods > Versions... to pick a matching version."));
  }
  if (!duplicates.empty())
    add(CrashFinding::Error, "duplicate-mod", N_("The same mod is installed twice"), join(duplicates, 3),
        N_("Open the Mods tab (or the mods folder) and delete one of the duplicate files."));
  if (!mixinMods.empty())
    add(CrashFinding::Error, "mixin", N_("A mod failed to patch the game (mixin error)"), join(mixinMods),
        N_("That mod does not match this game or another mod. Update it, remove it, or check that it supports your Minecraft version and loader."));
  if (!suspected.empty())
    add(CrashFinding::Warning, "suspected", N_("Mods named in the crash report"), join(suspected),
        N_("Try updating or temporarily disabling these mods first (untick them in the Mods tab)."));
  if (!missingClasses.empty())
    add(CrashFinding::Warning, "class-error", N_("A mod uses code that is not there"), join(missingClasses, 3),
        N_("This usually means mods built for different Minecraft versions or loaders are mixed. Check that every mod supports your Minecraft version and loader."));
  if (glDriver)
    add(CrashFinding::Error, "opengl", N_("The graphics driver does not support the game"),
        N_("The window or OpenGL context could not be created."),
        N_("Update your graphics driver. On laptops make sure the game uses the dedicated GPU. In a virtual machine use a build with 3D acceleration."));
  if (jvmCrash) {
    std::string d = frame.empty() ? N_("The Java virtual machine itself crashed.") : "The Java virtual machine crashed. Problem frame: " + frame.substr(0, 160);
    bool gpu = has(frame, "nvoglv") || has(frame, "atio6axx") || has(frame, "ig9icd") || has(frame, "igxelpicd") || has(frame, "amdxx") || has(frame, "libGL") || has(frame, "nvoglv64") || has(frame, "ig7icd") || has(frame, "atig6pxx");
    add(CrashFinding::Error, gpu ? "jvm-gpu" : "jvm-crash", gpu ? N_("Graphics driver crash") : N_("Java crashed"), d,
        gpu ? N_("Update your graphics driver; if it continues, try turning off shaders and lowering render distance.")
            : N_("Try another Java version (Settings > Java), remove recently added mods, and check the file hs_err_pid*.log in the instance folder."));
  }
  std::stable_sort(out.begin(), out.end(), [](const CrashFinding& a, const CrashFinding& b) { return a.level > b.level; });
  return out;
}

std::string gather_crash_text(const Instance& inst, int64_t since, std::string* sourceOut, fs::path* fileOut) {
  std::error_code ec;
  auto newest = [&](const fs::path& dir, const std::string& prefix, const std::string& ext) {
    fs::path best; fs::file_time_type bt{};
    for (auto& e : fs::directory_iterator(dir, ec)) {
      if (!e.is_regular_file()) continue;
      std::string n = e.path().filename().string();
      if (n.rfind(prefix, 0) != 0 || e.path().extension() != ext) continue;
      auto t = fs::last_write_time(e.path(), ec);
      if (best.empty() || t > bt) { best = e.path(); bt = t; }
    }
    if (!best.empty()) {   // must be from this run
      auto age = std::chrono::duration_cast<std::chrono::seconds>(fs::file_time_type::clock::now() - bt).count();
      int64_t written = (int64_t)time(nullptr) - age;
      if (written + 5 < since) best.clear();
    }
    return best;
  };
  fs::path f = newest(inst.gameDir() / "crash-reports", "crash-", ".txt");
  std::string label = "crash report";
  if (f.empty()) { f = newest(inst.gameDir(), "hs_err_pid", ".log"); label = "Java error file"; }
  if (f.empty()) { f = inst.gameDir() / "logs" / "latest.log"; label = "latest.log"; }
  std::string text;
  if (!fs::is_regular_file(f, ec) || !read_file(f, text)) return "";
  if (text.size() > 600 * 1024) text = text.substr(text.size() - 600 * 1024);   // the end of a log is where the error is
  if (sourceOut) *sourceOut = label + " (" + f.filename().string() + ")";
  if (fileOut) *fileOut = f;
  return text;
}

std::string redact_log(const std::string& text, const std::vector<std::string>& secrets) {
  std::string out = text;
  for (auto& s : secrets)
    if (s.size() >= 8) out = replace_all(out, s, "<hidden>");
  // user name inside home paths: C:\Users\Name\ , /home/name/ , /Users/name/
  for (const char* base : {"\\Users\\", "/home/", "/Users/"}) {
    size_t pos = 0;
    std::string b = base;
    while ((pos = out.find(b, pos)) != std::string::npos) {
      size_t s = pos + b.size();
      size_t e = out.find_first_of("\\/ \t\r\n\"'", s);
      if (e == std::string::npos) e = out.size();
      if (e > s) out.replace(s, e - s, "<user>");
      pos = s + 6;
    }
  }
  return out;
}

std::string upload_log_mclogs(const std::string& text, std::string* err) {
  // mclo.gs accepts up to 10 MB / 25 000 lines: keep the end.
  std::string body = text;
  size_t nl = 0, cut = body.size();
  for (size_t i = body.size(); i > 0; i--) if (body[i - 1] == '\n' && ++nl > 24000) { cut = i; break; }
  if (nl > 24000) body = body.substr(cut);
  HttpResp r = http_post("https://api.mclo.gs/1/log", "content=" + url_encode(body), "application/x-www-form-urlencoded", {"Accept: application/json"}, 60);
  if (!r.ok()) { if (err) *err = r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error; return ""; }
  json j = json::parse(r.body, nullptr, false);
  if (!j.is_object() || !j.value("success", false) || !j.contains("url") || !j["url"].is_string()) {
    if (err) *err = j.is_object() ? j.value("error", "unexpected answer from mclo.gs") : "unexpected answer from mclo.gs";
    return "";
  }
  return j["url"].get<std::string>();
}

}  // namespace ftl
