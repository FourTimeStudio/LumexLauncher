// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "i18n.hpp"

#include <algorithm>
#include <mutex>
#include <set>
#include <unordered_map>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace ftl {

namespace {
std::mutex g_m;
std::string g_code = "en";
std::map<std::string, std::string> g_table;
std::unordered_map<std::string, std::string> g_cache;                           // key text -> final text
std::vector<std::unordered_map<std::string, std::string>> g_retired;             // keeps old pointers valid after a switch
}  // namespace

std::map<std::string, std::string> i18n_parse(const std::string& text) {
  std::map<std::string, std::string> out;
  json j = json::parse(text, nullptr, false);
  if (!j.is_object()) return out;
  for (auto& [k, v] : j.items())
    if (v.is_string() && !v.get<std::string>().empty()) out[k] = v.get<std::string>();
  return out;
}

static fs::path find_file(const std::string& code, const std::vector<fs::path>& dirs) {
  for (auto& d : dirs) {
    fs::path p = d / (code + ".json");
    std::error_code ec;
    if (fs::is_regular_file(p, ec)) return p;
  }
  return {};
}

size_t i18n_translated_count(const std::map<std::string, std::string>& table) {
  size_t n = 0;
  for (auto& [k, v] : table) if (k != "@language" && k != v) n++;
  return n;
}

std::vector<Language> i18n_available(const std::vector<fs::path>& dirs) {
  std::vector<Language> out{{"en", "English"}};
  std::set<std::string> seen{"en"};
  for (auto& d : dirs) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator(d, ec)) {
      if (e.path().extension() != ".json") continue;
      std::string code = e.path().stem().string();
      if (code.empty() || code.size() > 12 || !seen.insert(code).second) continue;
      std::string name = code;
      std::string txt; read_file(e.path(), txt);
      json j = json::parse(txt, nullptr, false);
      if (!j.is_object() || i18n_translated_count(i18n_parse(txt)) * 10 < j.size()) continue;   // unfinished stub: hide it
      if (j.is_object() && j.contains("@language") && j["@language"].is_string()) name = j["@language"].get<std::string>();   // optional display name
      out.push_back({code, name});
    }
  }
  std::sort(out.begin() + 1, out.end(), [](const Language& a, const Language& b) { return a.code < b.code; });
  return out;
}

bool i18n_set(const std::string& code, const std::vector<fs::path>& dirs) {
  std::map<std::string, std::string> table;
  bool ok = true;
  std::string use = code.empty() ? "en" : code;
  if (use != "en") {
    fs::path f = find_file(use, dirs);
    if (f.empty()) { ok = false; use = "en"; }
    else {
      std::string txt; read_file(f, txt);
      table = i18n_parse(txt);
      table.erase("@language");
      if (table.empty()) { ok = false; use = "en"; }
    }
  }
  std::lock_guard<std::mutex> l(g_m);
  g_retired.push_back(std::move(g_cache));
  g_cache.clear();
  g_table = std::move(table);
  g_code = use;
  return ok;
}

std::vector<fs::path> i18n_dirs() {
  std::vector<fs::path> d;
  std::error_code ec;
#ifdef _WIN32
  wchar_t buf[MAX_PATH * 4];
  DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof buf / sizeof buf[0]));
  if (n > 0 && n < sizeof buf / sizeof buf[0]) d.push_back(fs::path(buf).parent_path() / "lang");
#else
  fs::path exe = fs::read_symlink("/proc/self/exe", ec);
  if (!ec) d.push_back(exe.parent_path() / "lang");
#endif
  d.push_back(paths().root / "lang");   // users can drop their own translations here
  return d;
}

std::string language_code_from_locale(const std::string& l) {
  std::string c;
  for (char ch : l) { if (ch == '_' || ch == '-' || ch == '.' || ch == '@' || ch == ':') break; c += (char)tolower((unsigned char)ch); }
  return (c.empty() || c == "c" || c == "posix") ? "en" : c;
}

std::string system_language() {
#ifdef _WIN32
  wchar_t buf[LOCALE_NAME_MAX_LENGTH];
  if (GetUserDefaultLocaleName(buf, LOCALE_NAME_MAX_LENGTH) > 0) {
    std::string s;
    for (wchar_t* p = buf; *p; ++p) s += (char)(*p < 128 ? *p : '?');
    return language_code_from_locale(s);
  }
  return "en";
#else
  for (const char* k : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
    const char* v = getenv(k);
    if (v && *v) return language_code_from_locale(v);
  }
  return "en";
#endif
}

const std::string& i18n_current() { return g_code; }

const char* tr(const char* key) {
  if (!key) return "";
  std::lock_guard<std::mutex> l(g_m);
  if (g_table.empty()) return key;                       // English: the literal itself
  auto c = g_cache.find(key);
  if (c != g_cache.end()) return c->second.c_str();
  std::string k = key, id;
  size_t h = k.find("##");
  if (h != std::string::npos) { id = k.substr(h); k.resize(h); }
  auto it = g_table.find(k);
  std::string val = (it == g_table.end() ? k : it->second) + id;
  return g_cache.emplace(key, std::move(val)).first->second.c_str();
}

}  // namespace ftl
