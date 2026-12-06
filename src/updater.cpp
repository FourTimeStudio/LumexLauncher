// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "updater.hpp"
#include "archive.hpp"
#include "http.hpp"
#include <fstream>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#include <fcntl.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

namespace ftl {

// ---------- versions ----------
bool parse_version(const std::string& s0, std::vector<int>& out, bool* pre) {
  out.clear();
  if (pre) *pre = false;
  std::string s = trim(s0);
  if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
  size_t i = 0;
  while (i < s.size()) {
    if (!isdigit((unsigned char)s[i])) return false;
    long n = 0; size_t st = i;
    while (i < s.size() && isdigit((unsigned char)s[i])) { n = n * 10 + (s[i] - '0'); if (n > 1000000) return false; i++; }
    if (i == st) return false;
    out.push_back((int)n);
    if (i < s.size() && s[i] == '.') { i++; if (i >= s.size()) return false; continue; }
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) { if (pre && s[i] == '-') *pre = true; break; }
    if (i < s.size()) return false;
  }
  return !out.empty();
}

int compare_versions(const std::string& a, const std::string& b) {
  std::vector<int> x, y; bool px = false, py = false;
  bool oa = parse_version(a, x, &px), ob = parse_version(b, y, &py);
  if (!oa || !ob) return oa == ob ? 0 : (oa ? 1 : -1);
  size_t n = std::max(x.size(), y.size());
  for (size_t i = 0; i < n; i++) {
    int u = i < x.size() ? x[i] : 0, v = i < y.size() ? y[i] : 0;
    if (u != v) return u < v ? -1 : 1;
  }
  if (px != py) return px ? -1 : 1;
  return 0;
}

std::string update_asset_name() {
  std::string os = os_name(), arch = os_arch();
  if (os == "linux" && !appimage_path().empty()) return arch == "aarch64" ? "Lumex-Launcher-aarch64.AppImage" : "Lumex-Launcher-x86_64.AppImage";
  if (os == "windows") return "lumex-windows-x64.zip";
  if (os == "osx") return "lumex-macos.tar.gz";
  return arch == "aarch64" ? "lumex-linux-aarch64.tar.gz" : "lumex-linux-x86_64.tar.gz";
}

bool parse_release(const json& rel, const std::string& current, UpdateInfo& out) {
  out = UpdateInfo{};
  if (!rel.is_object() || !rel.contains("tag_name") || !rel["tag_name"].is_string()) return false;
  out.tag = rel["tag_name"].get<std::string>();
  std::vector<int> v;
  if (!parse_version(out.tag, v)) return false;
  out.version = out.tag[0] == 'v' || out.tag[0] == 'V' ? out.tag.substr(1) : out.tag;
  out.notes = rel.value("body", "");
  out.pageUrl = rel.value("html_url", std::string("https://github.com/") + kUpdateRepo + "/releases");
  if (rel.value("draft", false) || rel.value("prerelease", false)) return true;   // never offered
  std::string want = update_asset_name();
  if (rel.contains("assets") && rel["assets"].is_array())
    for (auto& a : rel["assets"]) {
      if (a.value("name", "") != want) continue;
      out.assetName = want;
      out.assetUrl = a.value("browser_download_url", "");
      out.assetSize = a.value("size", (int64_t)0);
      std::string d = a.value("digest", "");           // "sha256:<hex>"
      if (starts_with(d, "sha256:")) out.sha256 = lower(d.substr(7));
    }
  out.available = !out.assetUrl.empty() && compare_versions(out.version, current) > 0;
  return true;
}

bool check_for_update(UpdateInfo& info, std::string* err) {
  info = UpdateInfo{};
  HttpResp r = http_get(std::string("https://api.github.com/repos/") + kUpdateRepo + "/releases/latest",
                        {"Accept: application/vnd.github+json", "X-GitHub-Api-Version: 2022-11-28"}, 15);
  if (!r.error.empty()) { if (err) *err = r.error; return false; }
  if (r.status == 404) return true;   // no release yet: nothing to offer
  if (!r.ok()) { if (err) *err = "GitHub answered HTTP " + std::to_string(r.status); return false; }
  json j = json::parse(r.body, nullptr, false);
  if (j.is_discarded() || !parse_release(j, kAppVersion, info)) { if (err) *err = "unexpected answer from GitHub"; return false; }
  return true;
}

// ---------- SHA-256 ----------
namespace {
struct Sha256 {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  unsigned char buf[64]; size_t bl = 0; uint64_t total = 0;
  static uint32_t rr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
  void block(const unsigned char* p) {
    static const uint32_t K[64] = {
      0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
      0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
      0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
      0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i*4] << 24 | (uint32_t)p[i*4+1] << 16 | (uint32_t)p[i*4+2] << 8 | p[i*4+3];
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = rr(w[i-15], 7) ^ rr(w[i-15], 18) ^ (w[i-15] >> 3), s1 = rr(w[i-2], 17) ^ rr(w[i-2], 19) ^ (w[i-2] >> 10);
      w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t t1 = hh + (rr(e, 6) ^ rr(e, 11) ^ rr(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
      uint32_t t2 = (rr(a, 2) ^ rr(a, 13) ^ rr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
  void update(const void* data, size_t n) {
    const unsigned char* p = (const unsigned char*)data; total += n;
    while (n) { size_t k = std::min(n, 64 - bl); memcpy(buf + bl, p, k); bl += k; p += k; n -= k; if (bl == 64) { block(buf); bl = 0; } }
  }
  std::string finish() {
    uint64_t bits = total * 8; unsigned char pad = 0x80; update(&pad, 1);
    unsigned char z = 0; while (bl != 56) update(&z, 1);
    unsigned char len[8]; for (int i = 0; i < 8; i++) len[i] = (unsigned char)(bits >> (56 - 8 * i));
    update(len, 8);
    char out[65]; for (int i = 0; i < 8; i++) snprintf(out + i * 8, 9, "%08x", h[i]);
    return out;
  }
};
}  // namespace

std::string sha256_hex(const std::string& data) { Sha256 s; s.update(data.data(), data.size()); return s.finish(); }
std::string sha256_file(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return "";
  Sha256 s; std::vector<char> b(1 << 16);
  while (f) { f.read(b.data(), (std::streamsize)b.size()); s.update(b.data(), (size_t)f.gcount()); }
  return s.finish();
}

// ---------- download / stage / apply ----------
bool download_update(const UpdateInfo& info, fs::path& file, Progress* p, std::string* err) {
  if (info.assetUrl.empty()) { if (err) *err = "no package for this system"; return false; }
  if (!starts_with(info.assetUrl, "https://")) { if (err) *err = "refusing a non-HTTPS download"; return false; }
  fs::path dir = paths().root / "updates";
  std::error_code ec; fs::remove_all(dir, ec); fs::create_directories(dir, ec);
  file = dir / info.assetName;
  DlItem it; it.url = info.assetUrl; it.path = file.string(); it.size = info.assetSize;
  if (!http_download(it, err, p)) return false;
  if (!info.sha256.empty() && sha256_file(file) != info.sha256) {
    fs::remove(file, ec);
    if (err) *err = "the downloaded file does not match its checksum";
    return false;
  }
  return true;
}

bool stage_update(const fs::path& archive, const std::string& exeName, fs::path& stagedRoot, std::string* err) {
  fs::path dest = archive.parent_path() / "staged";
  std::error_code ec; fs::remove_all(dest, ec); fs::create_directories(dest, ec);
  bool ok = ends_with(lower(archive.string()), ".zip") ? unzip(archive, dest, err) : untargz(archive, dest, err);
  if (!ok) return false;
  for (fs::recursive_directory_iterator it(dest, ec), end; !ec && it != end; it.increment(ec))
    if (it->is_regular_file() && it->path().filename() == exeName) { stagedRoot = it->path().parent_path(); return true; }
  if (err) *err = "the package does not contain " + exeName;
  return false;
}

bool apply_update(const fs::path& stagedRoot, const fs::path& installDir, std::string* err) {
  struct Done { fs::path target, old; bool hadOld; };
  std::vector<Done> done;
  std::error_code ec;
  auto rollback = [&]() {
    for (auto it = done.rbegin(); it != done.rend(); ++it) {
      std::error_code e;
      fs::remove(it->target, e);
      if (it->hadOld) fs::rename(it->old, it->target, e);
    }
  };
  std::vector<fs::path> files;
  for (fs::recursive_directory_iterator it(stagedRoot, ec), end; !ec && it != end; it.increment(ec))
    if (it->is_regular_file()) files.push_back(it->path());
  if (files.empty()) { if (err) *err = "the package is empty"; return false; }
  for (auto& src : files) {
    fs::path rel = fs::relative(src, stagedRoot, ec);
    if (ec || rel.empty() || rel.string().find("..") != std::string::npos) { if (err) *err = "bad path in package"; rollback(); return false; }
    fs::path target = installDir / rel, old = target; old += ".old";
    fs::create_directories(target.parent_path(), ec);
    bool had = fs::exists(target, ec);
    if (had) {
      fs::remove(old, ec);
      fs::rename(target, old, ec);
      if (ec) { if (err) *err = "cannot replace " + target.filename().string() + ": " + ec.message(); rollback(); return false; }
    }
    done.push_back({target, old, had});
    fs::copy_file(src, target, fs::copy_options::overwrite_existing, ec);
    if (ec) { if (err) *err = "cannot write " + target.filename().string() + ": " + ec.message(); rollback(); return false; }
#ifndef _WIN32
    fs::permissions(target, fs::status(src).permissions(), fs::perm_options::replace, ec);
#endif
  }
  return true;
}

void cleanup_old_files(const fs::path& installDir) {
  std::error_code ec;
  std::vector<fs::path> olds;
  for (fs::recursive_directory_iterator it(installDir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
    if (it->is_regular_file() && ends_with(it->path().string(), ".old")) olds.push_back(it->path());
  for (auto& p : olds) fs::remove(p, ec);
}

// ---------- AppImage ----------
fs::path appimage_path() {
#ifdef _WIN32
  return {};
#else
  const char* a = getenv("APPIMAGE");
  if (!a || !*a) return {};
  std::error_code ec;
  fs::path p(a);
  return fs::is_regular_file(p, ec) ? p : fs::path();
#endif
}

bool apply_appimage_update(const fs::path& newFile, const fs::path& appimage, std::string* err) {
  std::error_code ec;
  if (!fs::is_regular_file(newFile, ec) || fs::file_size(newFile, ec) < 1024) { if (err) *err = "the downloaded AppImage is missing or empty"; return false; }
  fs::path old = appimage; old += ".old";
  fs::path stage = appimage; stage += ".new";
  fs::remove(stage, ec);
  fs::copy_file(newFile, stage, fs::copy_options::overwrite_existing, ec);   // copy: the download folder may be on another filesystem
  if (ec) { if (err) *err = "cannot write next to the AppImage (" + ec.message() + "). Move it to a folder you own."; return false; }
#ifndef _WIN32
  fs::permissions(stage, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec, fs::perm_options::replace, ec);
#endif
  fs::remove(old, ec);
  fs::rename(appimage, old, ec);      // the running image stays valid: its inode lives on
  if (ec) { fs::remove(stage, ec); if (err) *err = "cannot replace the AppImage: " + ec.message(); return false; }
  fs::rename(stage, appimage, ec);
  if (ec) {
    std::error_code e2;
    fs::rename(old, appimage, e2);   // put the old one back
    if (err) *err = "cannot put the new AppImage in place: " + ec.message();
    return false;
  }
  return true;
}

// ---------- process / install folder ----------
fs::path self_exe() {
#ifdef _WIN32
  wchar_t buf[MAX_PATH * 4];
  DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof buf / sizeof buf[0]));
  return (n > 0 && n < sizeof buf / sizeof buf[0]) ? fs::path(buf) : fs::path();
#elif defined(__APPLE__)
  char buf[4096]; uint32_t n = sizeof buf;
  if (_NSGetExecutablePath(buf, &n) != 0) return {};
  std::error_code ec; fs::path p = fs::canonical(buf, ec);
  return ec ? fs::path(buf) : p;
#else
  std::error_code ec;
  fs::path p = fs::read_symlink("/proc/self/exe", ec);
  return ec ? fs::path() : p;
#endif
}

bool dir_writable(const fs::path& dir) {
  std::error_code ec;
  fs::path t = dir / (".lumex-write-test-" + random_hex(4));
  std::ofstream f(t);
  bool ok = (bool)f;
  f.close();
  fs::remove(t, ec);
  return ok;
}

bool relaunch_self(const std::vector<std::string>& args) {
  fs::path exe = self_exe();
  if (fs::path ai = appimage_path(); !ai.empty()) exe = ai;   // start the (new) AppImage, not the program inside the old mount
  if (exe.empty()) return false;
#ifdef _WIN32
  std::wstring cmd = L"\"" + exe.wstring() + L"\"";
  for (auto& a : args) cmd += L" \"" + fs::path(a).wstring() + L"\"";
  STARTUPINFOW si{}; si.cb = sizeof si; PROCESS_INFORMATION pi{};
  std::wstring dir = exe.parent_path().wstring();
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr, dir.c_str(), &si, &pi)) return false;
  CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
  return true;
#else
  pid_t pid = fork();
  if (pid < 0) return false;
  if (pid == 0) {
    setsid();
    std::vector<std::string> a{exe.string()};
    a.insert(a.end(), args.begin(), args.end());
    std::vector<char*> av; for (auto& s : a) av.push_back(s.data()); av.push_back(nullptr);
    if (chdir(exe.parent_path().c_str()) != 0) {}
    execv(exe.c_str(), av.data());
    _exit(127);
  }
  return true;
#endif
}

}  // namespace ftl
