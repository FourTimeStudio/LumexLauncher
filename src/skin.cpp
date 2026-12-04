// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "skin.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "http.hpp"
#include "util.hpp"
#include "image.hpp"

namespace ftl {

// ============================================================ decoding
static void copy_rect(SkinImage& s, int sx, int sy, int dx, int dy, int w, int h, bool flipX) {
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      int sxx = flipX ? sx + (w - 1 - x) : sx + x;
      memcpy(&s.rgba[((size_t)(dy + y) * 64 + (dx + x)) * 4], &s.rgba[((size_t)(sy + y) * 64 + sxx) * 4], 4);
    }
}
// Legacy skins only have the right arm/leg; the left ones are mirrored copies.
static void mirror_limb(SkinImage& s, int x0, int y0, int dx, int dy) {
  copy_rect(s, x0 + 4, y0, dx + 4, dy, 4, 4, true);        // top
  copy_rect(s, x0 + 8, y0, dx + 8, dy, 4, 4, true);        // bottom
  copy_rect(s, x0 + 8, y0 + 4, dx, dy + 4, 4, 12, true);   // left face -> right face
  copy_rect(s, x0 + 4, y0 + 4, dx + 4, dy + 4, 4, 12, true);   // front
  copy_rect(s, x0, y0 + 4, dx + 8, dy + 4, 4, 12, true);   // right face -> left face
  copy_rect(s, x0 + 12, y0 + 4, dx + 12, dy + 4, 4, 12, true); // back
}

bool decode_skin_png(const std::string& bytes, SkinImage& out, std::string* err) {
  Image img;
  if (!decode_image(bytes, img, nullptr)) { if (err) *err = "not a valid image"; return false; }
  const int w = img.w, h = img.h;
  const unsigned char* px = img.rgba.data();
  if (w < 64 || w > 1024 || w % 64 != 0 || (h != w && h != w / 2)) { if (err) *err = "unsupported skin size " + std::to_string(w) + "x" + std::to_string(h); return false; }
  int k = w / 64;
  bool legacy = (h == w / 2);
  out.w = out.h = 64;
  out.rgba.assign(64 * 64 * 4, 0);
  int rows = legacy ? 32 : 64;
  for (int y = 0; y < rows; y++)
    for (int x = 0; x < 64; x++) memcpy(&out.rgba[((size_t)y * 64 + x) * 4], px + ((size_t)(y * k) * w + (size_t)x * k) * 4, 4);
  if (legacy) {
    mirror_limb(out, 0, 16, 16, 48);   // right leg -> left leg
    mirror_limb(out, 40, 16, 32, 48);  // right arm -> left arm
  }
  // Slim model is detected the way the game does it for unknown skins: the last arm column is transparent.
  out.slim = out.rgba[((size_t)(20 * 64 + 55)) * 4 + 3] == 0 && out.rgba[((size_t)(31 * 64 + 55)) * 4 + 3] == 0;
  return true;
}

// ============================================================ default skin
static void px_set(SkinImage& s, int x, int y, uint32_t rgb) {
  uint8_t* p = &s.rgba[((size_t)y * 64 + x) * 4];
  p[0] = (rgb >> 16) & 255; p[1] = (rgb >> 8) & 255; p[2] = rgb & 255; p[3] = 255;
}
static void fill(SkinImage& s, int x, int y, int w, int h, uint32_t rgb) {
  for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) px_set(s, x + i, y + j, rgb);
}
static void paint_box(SkinImage& s, int u, int v, int w, int h, int d, uint32_t c) {
  fill(s, u + d, v, w * 2, d, c);              // top + bottom strip
  fill(s, u, v + d, d * 2 + w * 2, h, c);      // four sides
}

SkinImage default_skin(bool slim) {
  SkinImage s;
  s.slim = slim;
  s.rgba.assign(64 * 64 * 4, 0);
  const uint32_t skin = slim ? 0xC98E6B : 0xD6A27E, hair = slim ? 0x5A3A1E : 0x3B2A1A;
  const uint32_t shirt = slim ? 0x7A4FA3 : 0x00A8A8, pants = slim ? 0x3B3B6B : 0x3B3FA0, shoes = 0x55555C;
  int aw = slim ? 3 : 4;
  paint_box(s, 0, 0, 8, 8, 8, skin);
  fill(s, 8, 8, 8, 2, hair);                    // fringe on the front
  fill(s, 8, 0, 8, 8, hair);                    // top + bottom of head
  fill(s, 0, 8, 8, 4, hair); fill(s, 16, 8, 8, 4, hair); fill(s, 24, 8, 8, 8, hair);  // sides + back
  fill(s, 9, 12, 2, 1, 0xFFFFFF); fill(s, 13, 12, 2, 1, 0xFFFFFF);                      // eyes
  fill(s, 11 - 0, 12, 1, 1, 0x3A5FCD); fill(s, 13, 12, 1, 1, 0x3A5FCD);
  fill(s, 11, 14, 2, 1, 0x8A5A44);                                                       // mouth
  paint_box(s, 16, 16, 8, 12, 4, shirt);
  paint_box(s, 40, 16, aw, 12, 4, shirt); fill(s, 40, 16 + 4 + 8, 16, 4, skin);          // right arm (hands)
  paint_box(s, 32, 48, aw, 12, 4, shirt); fill(s, 32, 48 + 4 + 8, 16, 4, skin);          // left arm
  paint_box(s, 0, 16, 4, 12, 4, pants);  fill(s, 0, 16 + 4 + 9, 16, 3, shoes);
  paint_box(s, 16, 48, 4, 12, 4, pants); fill(s, 16, 48 + 4 + 9, 16, 3, shoes);
  return s;
}

// ============================================================ fetching
static std::string cache_file(const std::string& key) {
  std::string safe;
  for (char c : key) safe += (isalnum((unsigned char)c) || c == '_' || c == '-') ? c : '_';
  return (paths().skins() / (safe + ".png")).string();
}

static bool fetch_png(const std::string& url, const std::string& cachePath, SkinImage& out, std::string* err) {
  HttpResp r = http_get(url);
  if (!r.ok()) { if (err) *err = r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error; return false; }
  if (!decode_skin_png(r.body, out, err)) return false;
  write_file(cachePath, r.body);
  return true;
}

bool elyby_fetch(const std::string& nick, SkinImage& out, std::string* err) {
  if (!AccountStore::valid_offline_name(nick)) { if (err) *err = "invalid nickname"; return false; }
  std::string cp = cache_file("ely_" + lower(nick));
  // 1) textures endpoint: JSON with skin url + model
  HttpResp r = http_get("https://skinsystem.ely.by/textures/" + url_encode(nick));
  if (r.ok()) {
    json j = json::parse(r.body, nullptr, false);
    if (!j.is_discarded() && j.contains("SKIN") && j["SKIN"].contains("url")) {
      std::string url = j["SKIN"]["url"].get<std::string>();
      if (starts_with(url, "http://")) url = "https://" + url.substr(7);
      if (fetch_png(url, cp, out, err)) {
        if (j["SKIN"].contains("metadata")) out.slim = j["SKIN"]["metadata"].value("model", "default") == "slim";
        return true;
      }
      return false;
    }
  }
  if (r.status == 404 || r.status == 204) { if (err) *err = "no skin set on Ely.by for " + nick; return false; }
  // 2) direct PNG endpoint
  if (fetch_png("https://skinsystem.ely.by/skins/" + url_encode(nick) + ".png", cp, out, err)) return true;
  return false;
}

SkinLookup load_skin_for_account(const Account& acc, bool elyEnabled) {
  SkinLookup res;
  std::string err;
  if (acc.is_ms()) {
    if (!acc.skinUrl.empty()) {
      std::string cp = cache_file("ms_" + acc.uuid);
      if (fetch_png(acc.skinUrl, cp, res.image, &err)) {
        res.image.slim = acc.skinModel == "slim";
        res.source = "Mojang";
        return res;
      }
      std::string bytes;
      if (read_file(cp, bytes) && decode_skin_png(bytes, res.image)) {
        res.image.slim = acc.skinModel == "slim";
        res.source = "Mojang (cached)";
        res.note = err;
        return res;
      }
      res.note = "skin download failed: " + err;
    } else {
      res.note = "account has no custom skin";
    }
  } else if (elyEnabled && acc.elyBySkin) {
    if (elyby_fetch(acc.name, res.image, &err)) { res.source = "Ely.by"; return res; }
    std::string bytes;
    if (read_file(cache_file("ely_" + lower(acc.name)), bytes) && decode_skin_png(bytes, res.image) && err.find("no skin") == std::string::npos) {
      res.source = "Ely.by (cached)";
      res.note = err;
      return res;
    }
    res.note = err;
  }
  bool slim = !acc.uuid.empty() && (acc.uuid.back() - '0') % 2 == 1;
  res.image = default_skin(slim);
  res.source = "Default";
  return res;
}

// ============================================================ renderer
namespace {
struct V3 { float x, y, z; };
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 norm(V3 a) { float l = std::sqrt(dot(a, a)); return l > 0 ? V3{a.x / l, a.y / l, a.z / l} : a; }

struct Part {
  int w, h, d, u, v;         // box size and uv origin
  float cx, cy, cz;          // centre
  float px, py, pz;          // pivot for limb swing
  float swing;               // multiplier of the swing angle (0 = static)
  float inflate;             // overlay grows by this many pixels
  bool overlay;
};

struct Quad { V3 c[4]; int rx, ry, rw, rh; };

void build_quads(const Part& p, float angle, std::vector<Quad>& out) {
  float hx = p.w / 2.f + p.inflate, hy = p.h / 2.f + p.inflate, hz = p.d / 2.f + p.inflate;
  auto T = [&](float x, float y, float z) {
    V3 v{p.cx + x, p.cy + y, p.cz + z};
    if (angle != 0) {
      float dy = v.y - p.py, dz = v.z - p.pz, c = std::cos(angle), s = std::sin(angle);
      v.y = p.py + dy * c - dz * s;
      v.z = p.pz + dy * s + dz * c;
    }
    return v;
  };
  int u = p.u, v = p.v, w = p.w, h = p.h, d = p.d;
  out.push_back({{T(-hx, hy, hz), T(hx, hy, hz), T(hx, -hy, hz), T(-hx, -hy, hz)}, u + d, v + d, w, h});           // front
  out.push_back({{T(hx, hy, -hz), T(-hx, hy, -hz), T(-hx, -hy, -hz), T(hx, -hy, -hz)}, u + d + w + d, v + d, w, h});  // back
  out.push_back({{T(-hx, hy, -hz), T(-hx, hy, hz), T(-hx, -hy, hz), T(-hx, -hy, -hz)}, u, v + d, d, h});           // right side (x-)
  out.push_back({{T(hx, hy, hz), T(hx, hy, -hz), T(hx, -hy, -hz), T(hx, -hy, hz)}, u + d + w, v + d, d, h});       // left side (x+)
  out.push_back({{T(-hx, hy, -hz), T(hx, hy, -hz), T(hx, hy, hz), T(-hx, hy, hz)}, u + d, v, w, d});               // top
  out.push_back({{T(-hx, -hy, hz), T(hx, -hy, hz), T(hx, -hy, -hz), T(-hx, -hy, -hz)}, u + d + w, v, w, d});       // bottom
}

struct SV { float sx, sy, iz, uz, vz; };  // screen x/y, 1/depth, u/depth, v/depth

void raster_tri(const SV& a, const SV& b, const SV& c, const SkinImage& skin, float shade, int W, int H,
                std::vector<float>& zbuf, std::vector<uint8_t>& out, float depthBias = 0.f) {
  float minx = std::min({a.sx, b.sx, c.sx}), maxx = std::max({a.sx, b.sx, c.sx});
  float miny = std::min({a.sy, b.sy, c.sy}), maxy = std::max({a.sy, b.sy, c.sy});
  int x0 = std::max(0, (int)std::floor(minx)), x1 = std::min(W - 1, (int)std::ceil(maxx));
  int y0 = std::max(0, (int)std::floor(miny)), y1 = std::min(H - 1, (int)std::ceil(maxy));
  float den = (b.sy - c.sy) * (a.sx - c.sx) + (c.sx - b.sx) * (a.sy - c.sy);
  if (std::fabs(den) < 1e-9f) return;
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float px = x + 0.5f, py = y + 0.5f;
      float l0 = ((b.sy - c.sy) * (px - c.sx) + (c.sx - b.sx) * (py - c.sy)) / den;
      float l1 = ((c.sy - a.sy) * (px - c.sx) + (a.sx - c.sx) * (py - c.sy)) / den;
      float l2 = 1 - l0 - l1;
      const float eps = -1e-4f;
      if (l0 < eps || l1 < eps || l2 < eps) continue;
      float iz_raw = l0 * a.iz + l1 * b.iz + l2 * c.iz;
      float iz = iz_raw + depthBias;
      size_t zi = (size_t)y * W + x;
      if (iz <= zbuf[zi]) continue;
      float u = (l0 * a.uz + l1 * b.uz + l2 * c.uz) / iz_raw, v = (l0 * a.vz + l1 * b.vz + l2 * c.vz) / iz_raw;
      int tx = std::clamp((int)std::floor(u), 0, 63), ty = std::clamp((int)std::floor(v), 0, 63);
      const uint8_t* t = &skin.rgba[((size_t)ty * 64 + tx) * 4];
      if (t[3] < 16) continue;  // transparent texel: leave what is behind
      zbuf[zi] = iz;
      uint8_t* o = &out[zi * 4];
      if (t[3] >= 250) {
        o[0] = (uint8_t)std::min(255.f, t[0] * shade);
        o[1] = (uint8_t)std::min(255.f, t[1] * shade);
        o[2] = (uint8_t)std::min(255.f, t[2] * shade);
        o[3] = 255;
      } else {
        // Semi-transparent overlay: blend source-over with what is already there.
        const float sa = t[3] / 255.f, da = o[3] / 255.f, inv = da * (1.f - sa), oa = sa + inv;
        if (oa > 0.001f) {
          o[0] = (uint8_t)std::min(255.f, (t[0] * shade * sa + o[0] * inv) / oa);
          o[1] = (uint8_t)std::min(255.f, (t[1] * shade * sa + o[1] * inv) / oa);
          o[2] = (uint8_t)std::min(255.f, (t[2] * shade * sa + o[2] * inv) / oa);
          o[3] = (uint8_t)std::min(255.f, oa * 255.f);
        }
      }
    }
}
}  // namespace

void render_skin(const SkinImage& skin, const SkinView& view, int W, int H, std::vector<uint8_t>& out) {
  out.assign((size_t)W * H * 4, 0);
  if (!skin.valid() || W < 8 || H < 8) return;
  std::vector<float> zbuf((size_t)W * H, 0.f);
  const int aw = skin.slim ? 3 : 4;
  const float armX = 4.f + aw / 2.f;
  const float sw = view.swing * std::sin(view.walkPhase) * 0.75f;  // radians

  // base layer then overlays (overlay quads are inflated copies drawn from the second skin layer)
  std::vector<Part> parts = {
      {8, 8, 8, 0, 0, 0, 28, 0, 0, 0, 0, 0, 0, false},
      {8, 12, 4, 16, 16, 0, 18, 0, 0, 0, 0, 0, 0, false},
      {aw, 12, 4, 40, 16, -armX, 18, 0, -armX, 22, 0, -1, 0, false},
      {aw, 12, 4, 32, 48, armX, 18, 0, armX, 22, 0, 1, 0, false},
      {4, 12, 4, 0, 16, -2, 6, 0, -2, 12, 0, 1, 0, false},
      {4, 12, 4, 16, 48, 2, 6, 0, 2, 12, 0, -1, 0, false},
  };
  if (view.overlays) {
    parts.push_back({8, 8, 8, 32, 0, 0, 28, 0, 0, 0, 0, 0, 0.5f, true});
    parts.push_back({8, 12, 4, 16, 32, 0, 18, 0, 0, 0, 0, 0, 0.25f, true});
    parts.push_back({aw, 12, 4, 40, 32, -armX, 18, 0, -armX, 22, 0, -1, 0.25f, true});
    parts.push_back({aw, 12, 4, 48, 48, armX, 18, 0, armX, 22, 0, 1, 0.25f, true});
    parts.push_back({4, 12, 4, 0, 32, -2, 6, 0, -2, 12, 0, 1, 0.25f, true});
    parts.push_back({4, 12, 4, 0, 48, 2, 6, 0, 2, 12, 0, -1, 0.25f, true});
  }

  const float D = 70.f;
  const float f = 0.86f * H * D / 32.f * view.zoom;
  const float cyaw = std::cos(view.yaw), syaw = std::sin(view.yaw);
  const float cp = std::cos(view.pitch), sp = std::sin(view.pitch);
  const V3 light = norm({0.35f, 0.75f, 0.6f});

  auto camera = [&](V3 p) {  // model -> camera space (camera on +z looking at the model centre)
    p.y -= 16.f;
    V3 r{p.x * cyaw + p.z * syaw, p.y, -p.x * syaw + p.z * cyaw};  // yaw
    V3 q{r.x, r.y * cp - r.z * sp, r.y * sp + r.z * cp};          // pitch
    return q;
  };

  for (const Part& part : parts) {
    std::vector<Quad> quads;
    build_quads(part, part.swing * sw, quads);
    // Overlay boxes are inflated slightly; a tiny depth bias keeps them in front of the base
    // layer instead of z-fighting with it at grazing angles.
    const float depthBias = part.overlay ? 3e-5f : 0.f;
    for (const Quad& q : quads) {
      V3 cam[4];
      SV sv[4];
      bool behind = false;
      const float us[4] = {(float)q.rx, (float)q.rx + q.rw, (float)q.rx + q.rw, (float)q.rx};
      const float vs[4] = {(float)q.ry, (float)q.ry, (float)q.ry + q.rh, (float)q.ry + q.rh};
      for (int i = 0; i < 4; i++) {
        cam[i] = camera(q.c[i]);
        float depth = D - cam[i].z;
        if (depth < 1.f) { behind = true; break; }
        sv[i] = {W / 2.f + f * cam[i].x / depth, H / 2.f - f * cam[i].y / depth, 1.f / depth, us[i] / depth, vs[i] / depth};
      }
      if (behind) continue;
      V3 n = norm(cross(cam[3] - cam[0], cam[1] - cam[0]));  // outward normal in camera space
      if (n.z <= 0) continue;                                 // back-face
      // light comes from camera-ish direction so the model reads well while rotating
      float shade = 0.58f + 0.42f * std::max(0.f, dot(n, light));
      float area = (sv[1].sx - sv[0].sx) * (sv[2].sy - sv[0].sy) - (sv[2].sx - sv[0].sx) * (sv[1].sy - sv[0].sy);
      if (area <= 0) continue;
      raster_tri(sv[0], sv[1], sv[2], skin, shade, W, H, zbuf, out, depthBias);
      raster_tri(sv[0], sv[2], sv[3], skin, shade, W, H, zbuf, out, depthBias);
    }
  }
}

bool validate_skin_png(const std::string& bytes, std::string* err) {
  if (bytes.size() < 8 || bytes.compare(0, 4, "\x89PNG") != 0) { if (err) *err = "not a PNG file"; return false; }
  if (bytes.size() > 1024 * 1024) { if (err) *err = "file is too large for a skin"; return false; }
  Image im;
  std::string e;
  if (!decode_image(bytes, im, &e)) { if (err) *err = "cannot read the image: " + e; return false; }
  if (!((im.w == 64 && im.h == 64) || (im.w == 64 && im.h == 32))) {
    if (err) *err = "skin must be 64x64 (or old 64x32), this one is " + std::to_string(im.w) + "x" + std::to_string(im.h);
    return false;
  }
  return true;
}

std::string build_multipart(const std::string& b, const std::vector<std::pair<std::string, std::string>>& fields, const std::string& ff,
                            const std::string& fn, const std::string& ft, const std::string& data) {
  std::string o;
  for (auto& [k, v] : fields) o += "--" + b + "\r\nContent-Disposition: form-data; name=\"" + k + "\"\r\n\r\n" + v + "\r\n";
  o += "--" + b + "\r\nContent-Disposition: form-data; name=\"" + ff + "\"; filename=\"" + fn + "\"\r\nContent-Type: " + ft + "\r\n\r\n" + data + "\r\n";
  o += "--" + b + "--\r\n";
  return o;
}

static std::string mc_error(const HttpResp& r) {
  if (!r.error.empty()) return "network error: " + r.error;
  json j = json::parse(r.body, nullptr, false);
  std::string m = j.is_object() ? j.value("errorMessage", j.value("error", "")) : "";
  if (r.status == 401) return "sign-in expired, add the account again (HTTP 401)";
  if (r.status == 403) return "Mojang refused the request (HTTP 403)" + (m.empty() ? "" : ": " + m);
  if (r.status == 429) return "too many requests, try again in a minute";
  return "HTTP " + std::to_string(r.status) + (m.empty() ? "" : ": " + m);
}

bool upload_skin_ms(Account& acc, const std::string& clientId, const std::string& png, bool slim, std::string* err) {
  if (!acc.is_ms()) { if (err) *err = "only Microsoft accounts can upload skins to Minecraft"; return false; }
  if (!validate_skin_png(png, err)) return false;
  std::string e;
  if (!ms_refresh_if_needed(acc, clientId, &e)) { if (err) *err = e; return false; }
  std::string boundary = "----lumex" + std::to_string((long long)std::chrono::steady_clock::now().time_since_epoch().count());
  std::string body = build_multipart(boundary, {{"variant", slim ? "slim" : "classic"}}, "file", "skin.png", "image/png", png);
  HttpResp r = http_post("https://api.minecraftservices.com/minecraft/profile/skins", body, "multipart/form-data; boundary=" + boundary,
                         {"Authorization: Bearer " + acc.accessToken, "Accept: application/json"}, 60);
  if (!r.ok()) { if (err) *err = mc_error(r); return false; }
  acc.skinModel = slim ? "slim" : "classic";
  return true;
}

bool reset_skin_ms(Account& acc, const std::string& clientId, std::string* err) {
  if (!acc.is_ms()) { if (err) *err = "only Microsoft accounts have a Minecraft skin to reset"; return false; }
  std::string e;
  if (!ms_refresh_if_needed(acc, clientId, &e)) { if (err) *err = e; return false; }
  HttpResp r = http_delete("https://api.minecraftservices.com/minecraft/profile/skins/active", {"Authorization: Bearer " + acc.accessToken});
  if (!r.ok()) { if (err) *err = mc_error(r); return false; }
  return true;
}

}  // namespace ftl
