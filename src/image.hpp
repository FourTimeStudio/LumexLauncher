// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Image decoding (PNG, JPEG, GIF, BMP, TGA via stb_image; WebP when built with libwebp) and small helpers.
#pragma once
#include "util.hpp"

namespace ftl {

struct Image {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;  // w*h*4
  bool valid() const { return w > 0 && h > 0 && rgba.size() == (size_t)w * h * 4; }
};

// Rejects anything larger than 4096x4096 so a hostile image cannot exhaust memory.
bool decode_image(const std::string& bytes, Image& out, std::string* err = nullptr);
bool webp_supported();
// Scales to fit inside size x size (keeping aspect ratio, never upscaling beyond 2x) and centres it on a
// transparent square canvas. Box filter, good enough for 32..96 px icons.
Image fit_square(const Image& src, int size);

}  // namespace ftl
