// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "image.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_FAILURE_STRINGS
#include <stb/stb_image.h>

#ifdef FTL_HAVE_WEBP
#include <webp/decode.h>
#endif

namespace ftl {

bool webp_supported() {
#ifdef FTL_HAVE_WEBP
  return true;
#else
  return false;
#endif
}

static bool is_webp(const std::string& b) { return b.size() > 12 && !memcmp(b.data(), "RIFF", 4) && !memcmp(b.data() + 8, "WEBP", 4); }

bool decode_image(const std::string& bytes, Image& out, std::string* err) {
  constexpr int kMax = 4096;
  out = Image();
  if (bytes.size() < 8) { if (err) *err = "empty image"; return false; }
  if (is_webp(bytes)) {
#ifdef FTL_HAVE_WEBP
    int w = 0, h = 0;
    if (!WebPGetInfo((const uint8_t*)bytes.data(), bytes.size(), &w, &h) || w <= 0 || h <= 0 || w > kMax || h > kMax) {
      if (err) *err = "bad WebP";
      return false;
    }
    uint8_t* px = WebPDecodeRGBA((const uint8_t*)bytes.data(), bytes.size(), &w, &h);
    if (!px) { if (err) *err = "WebP decode failed"; return false; }
    out.w = w;
    out.h = h;
    out.rgba.assign(px, px + (size_t)w * h * 4);
    WebPFree(px);
    return true;
#else
    if (err) *err = "WebP not supported in this build";
    return false;
#endif
  }
  int w = 0, h = 0, n = 0;
  if (!stbi_info_from_memory((const unsigned char*)bytes.data(), (int)bytes.size(), &w, &h, &n) || w <= 0 || h <= 0 || w > kMax || h > kMax) {
    if (err) *err = "unsupported or oversized image";
    return false;
  }
  unsigned char* px = stbi_load_from_memory((const unsigned char*)bytes.data(), (int)bytes.size(), &w, &h, &n, 4);
  if (!px) { if (err) *err = "image decode failed"; return false; }
  out.w = w;
  out.h = h;
  out.rgba.assign(px, px + (size_t)w * h * 4);
  stbi_image_free(px);
  return true;
}

Image fit_square(const Image& src, int size) {
  Image out;
  out.w = out.h = size;
  out.rgba.assign((size_t)size * size * 4, 0);
  if (!src.valid() || size < 1) return out;
  float scale = std::min((float)size / src.w, (float)size / src.h);
  scale = std::min(scale, 2.0f);
  int dw = std::max(1, (int)std::lround(src.w * scale)), dh = std::max(1, (int)std::lround(src.h * scale));
  int ox = (size - dw) / 2, oy = (size - dh) / 2;
  for (int y = 0; y < dh; y++) {
    // source footprint of this destination pixel (box filter; bilinear-ish when upscaling)
    float sy0 = y / scale, sy1 = (y + 1) / scale;
    int iy0 = std::clamp((int)std::floor(sy0), 0, src.h - 1), iy1 = std::clamp((int)std::ceil(sy1) - 1, iy0, src.h - 1);
    for (int x = 0; x < dw; x++) {
      float sx0 = x / scale, sx1 = (x + 1) / scale;
      int ix0 = std::clamp((int)std::floor(sx0), 0, src.w - 1), ix1 = std::clamp((int)std::ceil(sx1) - 1, ix0, src.w - 1);
      float r = 0, g = 0, b = 0, a = 0;
      int cnt = 0;
      for (int yy = iy0; yy <= iy1; yy++)
        for (int xx = ix0; xx <= ix1; xx++) {
          const uint8_t* p = &src.rgba[((size_t)yy * src.w + xx) * 4];
          float pa = p[3] / 255.f;
          r += p[0] * pa; g += p[1] * pa; b += p[2] * pa; a += pa;  // premultiplied average
          cnt++;
        }
      uint8_t* o = &out.rgba[((size_t)(y + oy) * size + (x + ox)) * 4];
      if (a > 0) {
        o[0] = (uint8_t)std::clamp(r / a, 0.f, 255.f);
        o[1] = (uint8_t)std::clamp(g / a, 0.f, 255.f);
        o[2] = (uint8_t)std::clamp(b / a, 0.f, 255.f);
        o[3] = (uint8_t)std::clamp(a / cnt * 255.f, 0.f, 255.f);
      }
    }
  }
  return out;
}

}  // namespace ftl
