// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Skins: fetching (Mojang / Ely.by / generated default) and a small software 3D renderer for the preview.
#pragma once
#include "auth.hpp"

namespace ftl {

struct SkinImage {
  int w = 64, h = 64;
  std::vector<uint8_t> rgba;  // always 64x64 after decode_skin_png
  bool slim = false;
  bool valid() const { return (int)rgba.size() == w * h * 4 && w > 0; }
};

// PNG bytes -> normalized 64x64 skin. Accepts legacy 64x32 and HD (128x128 etc., downsampled).
bool decode_skin_png(const std::string& bytes, SkinImage& out, std::string* err = nullptr);
// Procedurally painted Steve/Alex-like skin so the viewer works fully offline.
SkinImage default_skin(bool slim);

struct SkinLookup {
  SkinImage image;
  std::string source;  // "Mojang", "Ely.by", "Ely.by (cached)", "Default"
  std::string note;    // why we fell back, if we did
};
// Network (blocking). Never throws; falls back to cache, then to the default skin.
SkinLookup load_skin_for_account(const Account& acc);   // Microsoft: Mojang skin, Ely.by: Ely.by skin, offline: default
// Ely.by skin-system lookup for a nickname. Returns false if the player has no skin there.
bool elyby_fetch(const std::string& nick, SkinImage& out, std::string* err);

// ---- uploading ----
// Mojang accepts only 64x64 or 64x32 PNGs. Returns false + reason otherwise.
bool validate_skin_png(const std::string& bytes, std::string* err);
// multipart/form-data body (pure; tested). Fields first, then one file part.
std::string build_multipart(const std::string& boundary, const std::vector<std::pair<std::string, std::string>>& fields,
                            const std::string& fileField, const std::string& fileName, const std::string& fileType, const std::string& fileData);
// Microsoft accounts only: PUT the skin on the Minecraft profile. Refreshes the token first. Blocking.
bool upload_skin_ms(Account& acc, const std::string& clientId, const std::string& png, bool slim, std::string* err);
// Removes the custom skin (back to Steve/Alex).
bool reset_skin_ms(Account& acc, const std::string& clientId, std::string* err);

struct SkinView {
  float yaw = 0.5f;     // radians, rotate around the vertical axis
  float pitch = 0.15f;  // radians
  float zoom = 1.0f;
  float walkPhase = 0;  // radians; 0 = idle pose
  float swing = 0;      // 0..1 amplitude of limb swing
  bool overlays = true; // hat / jacket / sleeves / pants
};
// Renders into a W*H RGBA buffer (transparent background).
void render_skin(const SkinImage& skin, const SkinView& view, int W, int H, std::vector<uint8_t>& out);

}  // namespace ftl
