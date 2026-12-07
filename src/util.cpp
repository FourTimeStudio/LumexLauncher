// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "util.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace ftl {

// ---------------- strings ----------------
std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
  return s;
}
std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}
std::string replace_all(std::string s, const std::string& from, const std::string& to) {
  if (from.empty()) return s;
  size_t pos = 0;
  while ((pos = s.find(from, pos)) != std::string::npos) {
    s.replace(pos, from.size(), to);
    pos += to.size();
  }
  return s;
}
std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : s) {
    if (c == sep) { out.push_back(cur); cur.clear(); }
    else cur += c;
  }
  out.push_back(cur);
  return out;
}
std::vector<std::string> split_args(const std::string& s) {
  std::vector<std::string> out;
  std::string cur;
  bool inq = false, any = false;
  char q = 0;
  for (size_t i = 0; i < s.size(); i++) {
    char c = s[i];
    if (inq) {
      if (c == q) inq = false;
      else cur += c;
    } else if (c == '"' || c == '\'') {
      inq = true; q = c; any = true;
    } else if (isspace((unsigned char)c)) {
      if (any || !cur.empty()) { out.push_back(cur); cur.clear(); any = false; }
    } else cur += c;
  }
  if (any || !cur.empty()) out.push_back(cur);
  return out;
}
std::string url_encode(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string o;
  for (unsigned char c : s) {
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
    else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
  }
  return o;
}
bool starts_with(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
bool ends_with(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }

// ---------------- SHA1 ----------------
namespace {
struct Sha1 {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  uint8_t buf[64];
  size_t blen = 0;
  uint64_t total = 0;
  static uint32_t rol(uint32_t v, int b) { return (v << b) | (v >> (32 - b)); }
  void block(const uint8_t* p) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | p[i * 4 + 1] << 16 | p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
      uint32_t f, k;
      if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
      else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
      else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
      else { f = b ^ c ^ d; k = 0xCA62C1D6; }
      uint32_t t = rol(a, 5) + f + e + k + w[i];
      e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
  }
  void update(const uint8_t* p, size_t n) {
    total += n;
    while (n) {
      size_t take = std::min(n, 64 - blen);
      memcpy(buf + blen, p, take);
      blen += take; p += take; n -= take;
      if (blen == 64) { block(buf); blen = 0; }
    }
  }
  std::string hex() {
    uint64_t bits = total * 8;
    uint8_t pad = 0x80;
    update(&pad, 1);
    uint8_t z = 0;
    while (blen != 56) update(&z, 1);
    uint8_t lenb[8];
    for (int i = 0; i < 8; i++) lenb[i] = (uint8_t)(bits >> (56 - 8 * i));
    update(lenb, 8);
    char out[41];
    for (int i = 0; i < 5; i++) snprintf(out + i * 8, 9, "%08x", h[i]);
    return out;
  }
};
}  // namespace

std::string sha1_hex(const std::string& data) {
  Sha1 s;
  s.update((const uint8_t*)data.data(), data.size());
  return s.hex();
}
std::string sha1_file(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return "";
  Sha1 s;
  char buf[65536];
  while (f.read(buf, sizeof buf) || f.gcount()) s.update((const uint8_t*)buf, (size_t)f.gcount());
  return s.hex();
}

// ---------------- MD5 (needed for offline UUIDs) ----------------
std::string md5_raw(const std::string& data) {
  static const uint32_t K[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
  static const int R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9,
                            14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                            4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
  uint32_t a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476;
  std::string m = data;
  m += (char)0x80;
  while (m.size() % 64 != 56) m += (char)0;
  uint64_t bits = (uint64_t)data.size() * 8;
  for (int i = 0; i < 8; i++) m += (char)((bits >> (8 * i)) & 0xff);
  for (size_t off = 0; off < m.size(); off += 64) {
    uint32_t M[16];
    for (int i = 0; i < 16; i++)
      M[i] = (uint8_t)m[off + i * 4] | (uint8_t)m[off + i * 4 + 1] << 8 | (uint8_t)m[off + i * 4 + 2] << 16 |
             (uint32_t)(uint8_t)m[off + i * 4 + 3] << 24;
    uint32_t A = a0, B = b0, C = c0, D = d0;
    for (int i = 0; i < 64; i++) {
      uint32_t F, g;
      if (i < 16) { F = (B & C) | (~B & D); g = i; }
      else if (i < 32) { F = (D & B) | (~D & C); g = (5 * i + 1) % 16; }
      else if (i < 48) { F = B ^ C ^ D; g = (3 * i + 5) % 16; }
      else { F = C ^ (B | ~D); g = (7 * i) % 16; }
      F = F + A + K[i] + M[g];
      A = D; D = C; C = B;
      B = B + ((F << R[i]) | (F >> (32 - R[i])));
    }
    a0 += A; b0 += B; c0 += C; d0 += D;
  }
  std::string out(16, 0);
  uint32_t v[4] = {a0, b0, c0, d0};
  for (int i = 0; i < 4; i++)
    for (int j = 0; j < 4; j++) out[i * 4 + j] = (char)((v[i] >> (8 * j)) & 0xff);
  return out;
}

std::string offline_uuid(const std::string& name) {
  std::string h = md5_raw("OfflinePlayer:" + name);
  h[6] = (char)((h[6] & 0x0f) | 0x30);  // version 3
  h[8] = (char)((h[8] & 0x3f) | 0x80);  // IETF variant
  static const char* hex = "0123456789abcdef";
  std::string o;
  for (unsigned char c : h) { o += hex[c >> 4]; o += hex[c & 15]; }
  return o;
}
std::string random_hex(size_t bytes) {
  static std::mutex m;
  static std::mt19937_64 rng{std::random_device{}() ^ (uint64_t)std::chrono::steady_clock::now().time_since_epoch().count()};
  std::lock_guard<std::mutex> l(m);
  static const char* hex = "0123456789abcdef";
  std::string o;
  for (size_t i = 0; i < bytes; i++) { unsigned v = (unsigned)(rng() & 0xff); o += hex[v >> 4]; o += hex[v & 15]; }
  return o;
}
std::string dash_uuid(const std::string& d) {
  if (d.size() != 32) return d;
  return d.substr(0, 8) + "-" + d.substr(8, 4) + "-" + d.substr(12, 4) + "-" + d.substr(16, 4) + "-" + d.substr(20);
}
std::string undash_uuid(std::string s) { return replace_all(s, "-", ""); }

// ---------------- files ----------------
bool read_file(const fs::path& p, std::string& out) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return false;
  std::ostringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}
bool write_file(const fs::path& p, const std::string& data) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  fs::path tmp = p;
  tmp += ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(data.data(), (std::streamsize)data.size());
    if (!f) return false;
  }
  fs::rename(tmp, p, ec);
  if (ec) { fs::remove(p, ec); fs::rename(tmp, p, ec); }
  return !ec;
}
json load_json(const fs::path& p, const json& fb) {
  std::string s;
  if (!read_file(p, s)) return fb;
  auto j = json::parse(s, nullptr, false);
  return j.is_discarded() ? fb : j;
}
bool save_json(const fs::path& p, const json& j) { return write_file(p, j.dump(2)); }

// ---------------- platform ----------------
std::string os_name() {
#if defined(_WIN32)
  return "windows";
#elif defined(__APPLE__)
  return "osx";
#else
  return "linux";
#endif
}
std::string os_arch() {
#if defined(__aarch64__) || defined(_M_ARM64)
  return "aarch64";
#elif defined(__x86_64__) || defined(_M_X64)
  return "x64";
#else
  return "x86";
#endif
}
char cp_sep() {
#ifdef _WIN32
  return ';';
#else
  return ':';
#endif
}
void open_url(const std::string& url) {
  if (!(starts_with(url, "https://") || starts_with(url, "http://"))) return;  // never hand arbitrary strings to the shell
#ifdef _WIN32
  ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
  std::string safe;
  for (char c : url) if (isalnum((unsigned char)c) || strchr(":/?&=%-_.~#+@", c)) safe += c;
#ifdef __APPLE__
  std::string cmd = "open '" + safe + "' >/dev/null 2>&1 &";
#else
  std::string cmd = "xdg-open '" + safe + "' >/dev/null 2>&1 &";
#endif
  int rc = std::system(cmd.c_str());
  (void)rc;
#endif
}
static fs::path data_root_for(const char* app) {
#ifdef _WIN32
  if (const char* a = getenv("APPDATA")) return fs::path(a) / app;
  return fs::path(".") / app;
#elif defined(__APPLE__)
  if (const char* h = getenv("HOME")) return fs::path(h) / "Library/Application Support" / app;
  return fs::path(".") / app;
#else
  if (const char* x = getenv("XDG_DATA_HOME")) if (*x) return fs::path(x) / app;
  if (const char* h = getenv("HOME")) return fs::path(h) / ".local/share" / app;
  return fs::path(".") / app;
#endif
}
std::string friendly_network_error(const std::string& raw) {
  std::string l = lower(raw);
  auto has = [&](const char* s) { return l.find(s) != std::string::npos; };
  if (starts_with(l, "http ")) {
    int code = atoi(raw.c_str() + 5);
    if (code == 429) return "The site is limiting requests. Wait a minute and try again.";
    if (code == 401 || code == 403) return "The site refused the request (access denied).";
    if (code == 404) return "Not found on the site.";
    if (code >= 500 && code < 600) return "The site has a problem right now. Try again later.";
    return "";
  }
  if (!starts_with(l, "network error")) return "";
  if (has("resolve")) return "Could not find the server. Check your internet connection.";
  if (has("timed out") || has("timeout")) return "The server took too long to answer. Try again.";
  if (has("ssl") || has("certificate") || has("tls")) return "A secure connection could not be made. Check the date and time on this computer.";
  return "Could not reach the server. Check your internet connection and try again.";
}

fs::path portable_root(const fs::path& exeDir) {
  std::error_code ec;
  if (exeDir.empty() || !fs::exists(exeDir / "portable.txt", ec)) return {};
  return exeDir / "data";
}

fs::path default_data_root() {
  fs::path nw = data_root_for(kAppName), old = data_root_for(kOldAppName);
  std::error_code ec;
  if (!fs::exists(nw, ec) && fs::exists(old, ec)) fs::rename(old, nw, ec);  // keep instances/accounts after the rename
  if (ec && !fs::exists(nw)) return old;
  return nw;
}
fs::path default_data_root_unused() {
#ifdef _WIN32
  if (const char* a = getenv("APPDATA")) return fs::path(a) / kAppName;
  return fs::path(".") / kAppName;
#elif defined(__APPLE__)
  if (const char* h = getenv("HOME")) return fs::path(h) / "Library/Application Support" / kAppName;
  return fs::path(".") / kAppName;
#else
  if (const char* x = getenv("XDG_DATA_HOME")) if (*x) return fs::path(x) / kAppName;
  if (const char* h = getenv("HOME")) return fs::path(h) / ".local/share" / kAppName;
  return fs::path(".") / kAppName;
#endif
}

// ---------------- log buffer ----------------
void LogBuffer::push(const std::string& line) {
  std::lock_guard<std::mutex> l(m_);
  lines_.push_back(line);
  while (lines_.size() > cap_) lines_.pop_front();
  ver_++;
}
void LogBuffer::clear() {
  std::lock_guard<std::mutex> l(m_);
  lines_.clear();
  ver_++;
}
std::vector<std::string> LogBuffer::snapshot() const {
  std::lock_guard<std::mutex> l(m_);
  return {lines_.begin(), lines_.end()};
}
size_t LogBuffer::size() const {
  std::lock_guard<std::mutex> l(m_);
  return lines_.size();
}
std::string LogBuffer::all() const {
  std::lock_guard<std::mutex> l(m_);
  std::string o;
  for (auto& s : lines_) { o += s; o += '\n'; }
  return o;
}
LogBuffer& launcher_log() {
  static LogBuffer b(5000);
  return b;
}
static void logline(const char* lvl, const std::string& s) {
  launcher_log().push(std::string("[") + lvl + "] " + s);
  fprintf(stderr, "[%s] %s\n", lvl, s.c_str());
}
void log_info(const std::string& s) { logline("INFO", s); }
void log_warn(const std::string& s) { logline("WARN", s); }
void log_error(const std::string& s) { logline("ERROR", s); }

// ---------------- jobs ----------------
namespace {
std::mutex g_jobs_m;
std::vector<JobPtr> g_jobs;
std::vector<std::thread> g_threads;
}  // namespace

JobPtr start_job(const std::string& title, std::function<void(Job&)> fn, std::function<void(Job&)> onFinish) {
  auto job = std::make_shared<Job>();
  job->title = title;
  job->onFinish = std::move(onFinish);
  {
    std::lock_guard<std::mutex> l(g_jobs_m);
    g_jobs.push_back(job);
    g_threads.emplace_back([job, fn]() {
      try {
        fn(*job);
      } catch (const std::exception& e) {
        job->set_error(e.what());
      } catch (...) {
        job->set_error("unknown error");
      }
      if (!job->get_error().empty()) log_error(job->title + ": " + job->get_error());
      job->done = true;
    });
  }
  return job;
}
void pump_jobs() {
  std::vector<JobPtr> finished;
  {
    std::lock_guard<std::mutex> l(g_jobs_m);
    for (auto it = g_jobs.begin(); it != g_jobs.end();) {
      if ((*it)->done) { finished.push_back(*it); it = g_jobs.erase(it); }
      else ++it;
    }
  }
  for (auto& j : finished) if (j->onFinish) j->onFinish(*j);
}
std::vector<JobPtr> active_jobs() {
  std::lock_guard<std::mutex> l(g_jobs_m);
  return g_jobs;
}
void join_all_jobs() {
  for (;;) {
    std::vector<std::thread> t;
    {
      std::lock_guard<std::mutex> l(g_jobs_m);
      t.swap(g_threads);
    }
    if (t.empty()) break;
    for (auto& th : t) if (th.joinable()) th.join();
  }
  pump_jobs();
}

// ---------------- paths ----------------
Paths& paths() {
  static Paths p;
  return p;
}
void init_paths(const fs::path& root) {
  paths().root = root;
  std::error_code ec;
  for (auto& d : {paths().instances(), paths().versions(), paths().libraries(), paths().assets(), paths().runtimes(),
                  paths().cache(), paths().skins()})
    fs::create_directories(d, ec);
}

}  // namespace ftl
