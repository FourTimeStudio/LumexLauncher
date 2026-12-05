// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "theme.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>

namespace ftl {

namespace {
struct SlotDef { const char* name; uint32_t dark, light; };
// Order matters: the UI binds its colour variables to these indexes.
const SlotDef kSlots[] = {
    {"bg", 0x101010, 0xf3f3f3},        {"side", 0x151515, 0xe9e9e9},       {"panel", 0x1a1a1a, 0xfbfbfb},
    {"panel2", 0x222222, 0xe4e4e4},    {"panel3", 0x2c2c2c, 0xd9d9d9},     {"border", 0x363636, 0xc6c6c6},
    {"text", 0xe8e8e8, 0x1c1c1c},      {"dim", 0x8e8e8e, 0x707070},        {"accent", 0xececec, 0x232323},
    {"accentHi", 0xffffff, 0x000000},  {"accentLo", 0xc4c4c4, 0x4a4a4a},   {"danger", 0xdcdcdc, 0x2a2a2a},
    {"warn", 0xd0d0d0, 0x3a3a3a},      {"blue", 0xa6a6a6, 0x5a5a5a},       {"ink", 0x101010, 0xf3f3f3},
    {"mute", 0xbcbcbc, 0x555555},      {"soft", 0xb4b4b4, 0x5e5e5e},       {"faint", 0x4a4a4a, 0xc2c2c2},
    {"mid", 0x6a6a6a, 0x9c9c9c},       {"strong", 0x8a8a8a, 0x7c7c7c},     {"disabled", 0x5a5a5a, 0xa6a6a6},
    {"hoverBtn", 0x363636, 0xd0d0d0},  {"activeBtn", 0x424242, 0xc4c4c4},  {"frameActive", 0x343434, 0xd4d4d4},
    {"scrollHover", 0x444444, 0xbababa}, {"plot", 0xd8d8d8, 0x303030},     {"glyphBright", 0xd0d0d0, 0x303030},
    {"glyphMid", 0xc8c8c8, 0x3a3a3a},  {"glyph90", 0x909090, 0x727272},    {"ov", 0xffffff, 0x000000}};
constexpr size_t kN = sizeof(kSlots) / sizeof(kSlots[0]);
enum { S_BG = 0, S_TEXT = 6, S_ACCENT = 8, S_ACCENT_HI = 9, S_ACCENT_LO = 10, S_INK = 14 };

int ch(uint32_t c, int sh) { return (int)((c >> sh) & 255); }
uint32_t pack(float r, float g, float b) {
  auto q = [](float v) { return (uint32_t)std::clamp((int)std::lround(v), 0, 255); };
  return (q(r) << 16) | (q(g) << 8) | q(b);
}
}  // namespace

size_t theme_slot_count() { return kN; }
const char* theme_slot_name(size_t i) { return i < kN ? kSlots[i].name : ""; }
int theme_slot_index(const std::string& n) {
  for (size_t i = 0; i < kN; i++) if (n == kSlots[i].name) return (int)i;
  return -1;
}

uint32_t mix_color(uint32_t a, uint32_t b, float t) {
  return pack(ch(a, 16) + (ch(b, 16) - ch(a, 16)) * t, ch(a, 8) + (ch(b, 8) - ch(a, 8)) * t, ch(a, 0) + (ch(b, 0) - ch(a, 0)) * t);
}
float color_luminance(uint32_t c) {
  auto lin = [](int v) { float x = v / 255.f; return x <= 0.03928f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f); };
  return 0.2126f * lin(ch(c, 16)) + 0.7152f * lin(ch(c, 8)) + 0.0722f * lin(ch(c, 0));
}

std::vector<uint32_t> base_palette(bool light) {
  std::vector<uint32_t> p(kN);
  for (size_t i = 0; i < kN; i++) p[i] = light ? kSlots[i].light : kSlots[i].dark;
  return p;
}

std::vector<uint32_t> compute_palette(const Theme& t) {
  std::vector<uint32_t> base = base_palette(t.light), out(kN);
  if (t.raw && t.over.empty()) return base;
  const float b0 = (float)ch(base[S_BG], 16), t0 = (float)ch(base[S_TEXT], 16);
  for (size_t i = 0; i < kN; i++) {
    // Every grey of the original palette sits somewhere between its background and its text colour:
    // keep that position, but run it between the theme's own background and text.
    float pos = (t0 == b0) ? 0.f : ((float)ch(base[i], 16) - b0) / (t0 - b0);
    out[i] = pack(ch(t.bg, 16) + (ch(t.text, 16) - ch(t.bg, 16)) * pos, ch(t.bg, 8) + (ch(t.text, 8) - ch(t.bg, 8)) * pos,
                  ch(t.bg, 0) + (ch(t.text, 0) - ch(t.bg, 0)) * pos);
  }
  out[S_BG] = t.bg;
  out[S_TEXT] = t.text;
  out[S_ACCENT] = t.accent;
  out[S_ACCENT_HI] = mix_color(t.accent, t.light ? 0x000000 : 0xffffff, 0.35f);
  out[S_ACCENT_LO] = mix_color(t.accent, t.bg, 0.35f);
  out[S_INK] = color_luminance(t.accent) > 0.4f ? 0x101010 : 0xf4f4f4;   // text on accent buttons
  for (auto& [name, c] : t.over) { int i = theme_slot_index(name); if (i >= 0) out[i] = c; }
  return out;
}

std::vector<Theme> builtin_themes() {
  std::vector<Theme> v;
  auto add = [&](const char* id, const char* name, bool light, uint32_t bg, uint32_t text, uint32_t accent, bool raw = false) {
    Theme t; t.id = id; t.name = name; t.light = light; t.builtin = true; t.raw = raw; t.bg = bg; t.text = text; t.accent = accent;
    v.push_back(t);
  };
  add("dark", "Dark", false, 0x101010, 0xe8e8e8, 0xececec, true);
  add("light", "Light", true, 0xf3f3f3, 0x1c1c1c, 0x232323, true);
  add("midnight", "Midnight", false, 0x0d1117, 0xe6edf3, 0x58a6ff);
  add("ocean", "Ocean", false, 0x0b1e2d, 0xd7e6f0, 0x2ec4b6);
  add("forest", "Forest", false, 0x101a14, 0xdcebdc, 0x6fcf7f);
  add("rose", "Rose", false, 0x1a1015, 0xf2dfe6, 0xf2668b);
  add("amber", "Amber", false, 0x17130c, 0xefe6d2, 0xf0a22b);
  add("violet", "Violet", false, 0x14111f, 0xe5e0f5, 0xa78bfa);
  add("paper", "Paper", true, 0xf6f1e7, 0x2b2620, 0xb5651d);
  add("snow", "Snow", true, 0xeef3f8, 0x1b2733, 0x2b6cb0);
  return v;
}

bool parse_hex_color(const std::string& s0, uint32_t& out) {
  std::string s = trim(s0);
  if (!s.empty() && s[0] == '#') s.erase(0, 1);
  if (s.size() == 3) s = std::string{s[0], s[0], s[1], s[1], s[2], s[2]};
  if (s.size() != 6) return false;
  for (char c : s) if (!isxdigit((unsigned char)c)) return false;
  out = (uint32_t)std::stoul(s, nullptr, 16);
  return true;
}
std::string hex_color(uint32_t c) {
  char b[10];
  snprintf(b, sizeof b, "#%06x", (unsigned)(c & 0xffffff));
  return b;
}

std::string theme_slug(const std::string& name) {
  std::string s;
  for (unsigned char c : name) {
    if (isalnum(c) && c < 128) s += (char)tolower(c);
    else if (!s.empty() && s.back() != '-') s += '-';
  }
  while (!s.empty() && s.back() == '-') s.pop_back();
  if (s.size() > 40) s.resize(40);
  return s.empty() ? "theme" : s;
}

json theme_to_json(const Theme& t) {
  json j;
  j["name"] = t.name;
  j["base"] = t.light ? "light" : "dark";
  j["background"] = hex_color(t.bg);
  j["text"] = hex_color(t.text);
  j["accent"] = hex_color(t.accent);
  j["colors"] = json::object();
  for (auto& [k, c] : t.over) j["colors"][k] = hex_color(c);
  return j;
}

bool theme_from_json(const json& j, Theme& out, std::string* err) {
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  if (!j.is_object()) return fail("a theme must be a JSON object");
  Theme t;
  t.name = trim(j.value("name", ""));
  if (t.name.empty() || t.name.size() > 60) return fail("the theme needs a name (up to 60 characters)");
  std::string base = j.value("base", "dark");
  if (base != "dark" && base != "light") return fail("\"base\" must be \"dark\" or \"light\"");
  t.light = base == "light";
  t.bg = t.light ? 0xf3f3f3 : 0x101010; t.text = t.light ? 0x1c1c1c : 0xe8e8e8; t.accent = t.light ? 0x232323 : 0xececec;
  struct F { const char* key; uint32_t* dst; } fields[] = {{"background", &t.bg}, {"text", &t.text}, {"accent", &t.accent}};
  for (auto& f : fields)
    if (j.contains(f.key)) {
      if (!j[f.key].is_string() || !parse_hex_color(j[f.key].get<std::string>(), *f.dst)) return fail(std::string("bad colour for \"") + f.key + "\" (use #rrggbb)");
    }
  if (j.contains("colors")) {
    if (!j["colors"].is_object()) return fail("\"colors\" must be an object");
    for (auto it = j["colors"].begin(); it != j["colors"].end(); ++it) {
      uint32_t c;
      if (theme_slot_index(it.key()) < 0) return fail("unknown colour name: " + it.key());
      if (!it.value().is_string() || !parse_hex_color(it.value().get<std::string>(), c)) return fail("bad colour for \"" + it.key() + "\" (use #rrggbb)");
      t.over[it.key()] = c;
    }
  }
  out = t;
  return true;
}

std::vector<Theme> load_user_themes(const fs::path& dir) {
  std::vector<Theme> v;
  std::error_code ec;
  std::vector<fs::path> files;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    if (it->is_regular_file() && lower(it->path().extension().string()) == ".json") files.push_back(it->path());
  std::sort(files.begin(), files.end());
  for (auto& f : files) {
    std::string txt;
    if (!read_file(f, txt)) continue;
    json j = json::parse(txt, nullptr, false);
    Theme t;
    if (j.is_discarded() || !theme_from_json(j, t, nullptr)) { log_warn("theme file skipped: " + f.filename().string()); continue; }
    t.id = "u:" + f.stem().string();
    v.push_back(t);
  }
  return v;
}

std::string save_user_theme(const fs::path& dir, const Theme& t, std::string* err) {
  std::string stem = starts_with(t.id, "u:") ? t.id.substr(2) : theme_slug(t.name);
  if (!starts_with(t.id, "u:")) {   // a new theme must not overwrite another one
    std::error_code ec;
    std::string base = stem;
    for (int n = 2; fs::exists(dir / (stem + ".json"), ec) && n < 1000; n++) stem = base + "-" + std::to_string(n);
  }
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (!write_file(dir / (stem + ".json"), theme_to_json(t).dump(2) + "\n")) { if (err) *err = "cannot write " + (dir / (stem + ".json")).string(); return ""; }
  return "u:" + stem;
}

bool delete_user_theme(const fs::path& dir, const std::string& id) {
  if (!starts_with(id, "u:")) return false;
  std::string stem = id.substr(2);
  if (stem.empty() || stem.find_first_of("/\\") != std::string::npos || stem.find("..") != std::string::npos) return false;
  std::error_code ec;
  return fs::remove(dir / (stem + ".json"), ec);
}

}  // namespace ftl
