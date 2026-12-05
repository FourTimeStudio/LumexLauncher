// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Launcher themes: a few built-in ones plus user themes (JSON files in <data>/themes).
// A theme is three base colours (background, text, accent); every other colour of the interface is derived from
// them, and any single colour can be overridden.
#pragma once
#include "util.hpp"

namespace ftl {

struct Theme {
  std::string id;        // "dark", "light", "midnight", ... for built-in; "u:<file name>" for user themes
  std::string name;
  bool light = false;    // which built-in palette the derived colours are modelled on
  bool builtin = false;
  bool raw = false;      // the two original palettes: used exactly as they are
  uint32_t bg = 0x101010, text = 0xe8e8e8, accent = 0xececec;   // 0xRRGGBB
  std::map<std::string, uint32_t> over;   // slot name -> colour
};

size_t theme_slot_count();
const char* theme_slot_name(size_t i);   // "bg", "side", "panel", ...
int theme_slot_index(const std::string& name);   // -1 if unknown

// One colour per slot, in slot order.
std::vector<uint32_t> compute_palette(const Theme& t);
std::vector<uint32_t> base_palette(bool light);

std::vector<Theme> builtin_themes();   // dark, light, then colourful presets
std::vector<Theme> load_user_themes(const fs::path& dir);   // *.json, invalid files are skipped
std::string theme_slug(const std::string& name);            // "My Theme!" -> "my-theme"
// Writes <dir>/<slug>.json (the id of an existing user theme is kept). Returns the saved theme id or "" + err.
std::string save_user_theme(const fs::path& dir, const Theme& t, std::string* err);
bool delete_user_theme(const fs::path& dir, const std::string& id);

json theme_to_json(const Theme& t);
bool theme_from_json(const json& j, Theme& out, std::string* err);

bool parse_hex_color(const std::string& s, uint32_t& out);   // "#rrggbb", "rrggbb" or "#rgb"
std::string hex_color(uint32_t c);                          // "#rrggbb"
uint32_t mix_color(uint32_t a, uint32_t b, float t);
float color_luminance(uint32_t c);   // 0..1

}  // namespace ftl
