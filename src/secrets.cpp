// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "secrets.hpp"

#include <cstring>
#include <mutex>
#include <random>

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace ftl {

// ---------------- base64 ----------------
static const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64_encode(const std::string& d) {
  std::string o;
  size_t i = 0;
  for (; i + 2 < d.size(); i += 3) {
    uint32_t v = ((uint8_t)d[i] << 16) | ((uint8_t)d[i + 1] << 8) | (uint8_t)d[i + 2];
    o += kB64[v >> 18]; o += kB64[(v >> 12) & 63]; o += kB64[(v >> 6) & 63]; o += kB64[v & 63];
  }
  if (i + 1 == d.size()) {
    uint32_t v = (uint8_t)d[i] << 16;
    o += kB64[v >> 18]; o += kB64[(v >> 12) & 63]; o += "==";
  } else if (i + 2 == d.size()) {
    uint32_t v = ((uint8_t)d[i] << 16) | ((uint8_t)d[i + 1] << 8);
    o += kB64[v >> 18]; o += kB64[(v >> 12) & 63]; o += kB64[(v >> 6) & 63]; o += '=';
  }
  return o;
}

bool base64_decode(const std::string& t, std::string& out) {
  out.clear();
  if (t.size() % 4 != 0) return false;
  auto val = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  for (size_t i = 0; i < t.size(); i += 4) {
    int a = val(t[i]), b = val(t[i + 1]);
    int c = t[i + 2] == '=' ? -2 : val(t[i + 2]);
    int d = t[i + 3] == '=' ? -2 : val(t[i + 3]);
    if (a < 0 || b < 0 || c == -1 || d == -1) return false;
    if ((c == -2 || d == -2) && i + 4 != t.size()) return false;
    if (c == -2 && d != -2) return false;
    uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)(c < 0 ? 0 : c) << 6) | (uint32_t)(d < 0 ? 0 : d);
    out.push_back((char)(v >> 16));
    if (c != -2) out.push_back((char)((v >> 8) & 0xFF));
    if (d != -2) out.push_back((char)(v & 0xFF));
  }
  return true;
}

// ---------------- ChaCha20-Poly1305 (RFC 8439) ----------------
namespace {
inline uint32_t rotl(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }
inline uint32_t ld32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
inline void st32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

#define QR(a, b, c, d) a += b; d ^= a; d = rotl(d, 16); c += d; b ^= c; b = rotl(b, 12); a += b; d ^= a; d = rotl(d, 8); c += d; b ^= c; b = rotl(b, 7);

void chacha_block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64]) {
  uint32_t s[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574};
  for (int i = 0; i < 8; i++) s[4 + i] = ld32(key + 4 * i);
  s[12] = counter;
  for (int i = 0; i < 3; i++) s[13 + i] = ld32(nonce + 4 * i);
  uint32_t x[16];
  memcpy(x, s, sizeof x);
  for (int i = 0; i < 10; i++) {
    QR(x[0], x[4], x[8], x[12]) QR(x[1], x[5], x[9], x[13]) QR(x[2], x[6], x[10], x[14]) QR(x[3], x[7], x[11], x[15])
    QR(x[0], x[5], x[10], x[15]) QR(x[1], x[6], x[11], x[12]) QR(x[2], x[7], x[8], x[13]) QR(x[3], x[4], x[9], x[14])
  }
  for (int i = 0; i < 16; i++) st32(out + 4 * i, x[i] + s[i]);
}

void chacha_xor(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], const uint8_t* in, uint8_t* out, size_t n) {
  uint8_t block[64];
  for (size_t off = 0; off < n; off += 64, counter++) {
    chacha_block(key, counter, nonce, block);
    size_t m = std::min<size_t>(64, n - off);
    for (size_t i = 0; i < m; i++) out[off + i] = in[off + i] ^ block[i];
  }
}

// Poly1305 with 26-bit limbs (public-domain "donna" style)
struct Poly {
  uint32_t r[5], h[5], pad[4];
  uint8_t buf[16];
  size_t n = 0;
  Poly(const uint8_t k[32]) {
    r[0] = (ld32(k + 0)) & 0x3ffffff;
    r[1] = (ld32(k + 3) >> 2) & 0x3ffff03;
    r[2] = (ld32(k + 6) >> 4) & 0x3ffc0ff;
    r[3] = (ld32(k + 9) >> 6) & 0x3f03fff;
    r[4] = (ld32(k + 12) >> 8) & 0x00fffff;
    for (int i = 0; i < 5; i++) h[i] = 0;
    for (int i = 0; i < 4; i++) pad[i] = ld32(k + 16 + 4 * i);
  }
  void block(const uint8_t* m, uint32_t hibit) {
    uint32_t s1 = r[1] * 5, s2 = r[2] * 5, s3 = r[3] * 5, s4 = r[4] * 5;
    h[0] += (ld32(m + 0)) & 0x3ffffff;
    h[1] += (ld32(m + 3) >> 2) & 0x3ffffff;
    h[2] += (ld32(m + 6) >> 4) & 0x3ffffff;
    h[3] += (ld32(m + 9) >> 6) & 0x3ffffff;
    h[4] += (ld32(m + 12) >> 8) | hibit;
    uint64_t d0 = (uint64_t)h[0] * r[0] + (uint64_t)h[1] * s4 + (uint64_t)h[2] * s3 + (uint64_t)h[3] * s2 + (uint64_t)h[4] * s1;
    uint64_t d1 = (uint64_t)h[0] * r[1] + (uint64_t)h[1] * r[0] + (uint64_t)h[2] * s4 + (uint64_t)h[3] * s3 + (uint64_t)h[4] * s2;
    uint64_t d2 = (uint64_t)h[0] * r[2] + (uint64_t)h[1] * r[1] + (uint64_t)h[2] * r[0] + (uint64_t)h[3] * s4 + (uint64_t)h[4] * s3;
    uint64_t d3 = (uint64_t)h[0] * r[3] + (uint64_t)h[1] * r[2] + (uint64_t)h[2] * r[1] + (uint64_t)h[3] * r[0] + (uint64_t)h[4] * s4;
    uint64_t d4 = (uint64_t)h[0] * r[4] + (uint64_t)h[1] * r[3] + (uint64_t)h[2] * r[2] + (uint64_t)h[3] * r[1] + (uint64_t)h[4] * r[0];
    uint32_t c;
    c = (uint32_t)(d0 >> 26); h[0] = (uint32_t)d0 & 0x3ffffff;
    d1 += c; c = (uint32_t)(d1 >> 26); h[1] = (uint32_t)d1 & 0x3ffffff;
    d2 += c; c = (uint32_t)(d2 >> 26); h[2] = (uint32_t)d2 & 0x3ffffff;
    d3 += c; c = (uint32_t)(d3 >> 26); h[3] = (uint32_t)d3 & 0x3ffffff;
    d4 += c; c = (uint32_t)(d4 >> 26); h[4] = (uint32_t)d4 & 0x3ffffff;
    h[0] += c * 5; c = h[0] >> 26; h[0] &= 0x3ffffff;
    h[1] += c;
  }
  void update(const uint8_t* m, size_t len) {
    while (len) {
      size_t t = std::min(len, 16 - n);
      memcpy(buf + n, m, t); n += t; m += t; len -= t;
      if (n == 16) { block(buf, 1u << 24); n = 0; }
    }
  }
  void finish(uint8_t tag[16]) {
    if (n) {
      buf[n++] = 1;
      while (n < 16) buf[n++] = 0;
      block(buf, 0);
    }
    uint32_t c = h[1] >> 26; h[1] &= 0x3ffffff;
    h[2] += c; c = h[2] >> 26; h[2] &= 0x3ffffff;
    h[3] += c; c = h[3] >> 26; h[3] &= 0x3ffffff;
    h[4] += c; c = h[4] >> 26; h[4] &= 0x3ffffff;
    h[0] += c * 5; c = h[0] >> 26; h[0] &= 0x3ffffff;
    h[1] += c;
    uint32_t g[5];
    g[0] = h[0] + 5; c = g[0] >> 26; g[0] &= 0x3ffffff;
    g[1] = h[1] + c; c = g[1] >> 26; g[1] &= 0x3ffffff;
    g[2] = h[2] + c; c = g[2] >> 26; g[2] &= 0x3ffffff;
    g[3] = h[3] + c; c = g[3] >> 26; g[3] &= 0x3ffffff;
    g[4] = h[4] + c - (1u << 26);
    uint32_t mask = (g[4] >> 31) - 1;
    for (int i = 0; i < 5; i++) h[i] = (h[i] & ~mask) | (g[i] & mask);
    uint32_t f0 = (h[0] | (h[1] << 26));
    uint32_t f1 = ((h[1] >> 6) | (h[2] << 20));
    uint32_t f2 = ((h[2] >> 12) | (h[3] << 14));
    uint32_t f3 = ((h[3] >> 18) | (h[4] << 8));
    uint64_t f = (uint64_t)f0 + pad[0]; st32(tag + 0, (uint32_t)f);
    f = (uint64_t)f1 + pad[1] + (f >> 32); st32(tag + 4, (uint32_t)f);
    f = (uint64_t)f2 + pad[2] + (f >> 32); st32(tag + 8, (uint32_t)f);
    f = (uint64_t)f3 + pad[3] + (f >> 32); st32(tag + 12, (uint32_t)f);
  }
};

void aead_tag(const uint8_t key[32], const uint8_t nonce[12], const std::string& aad, const uint8_t* ct, size_t ctLen, uint8_t tag[16]) {
  uint8_t otk[64];
  chacha_block(key, 0, nonce, otk);
  Poly p(otk);
  static const uint8_t zeros[16] = {0};
  p.update((const uint8_t*)aad.data(), aad.size());
  if (aad.size() % 16) p.update(zeros, 16 - aad.size() % 16);
  p.update(ct, ctLen);
  if (ctLen % 16) p.update(zeros, 16 - ctLen % 16);
  uint8_t lens[16];
  uint64_t a = aad.size(), c = ctLen;
  for (int i = 0; i < 8; i++) { lens[i] = (uint8_t)(a >> (8 * i)); lens[8 + i] = (uint8_t)(c >> (8 * i)); }
  p.update(lens, 16);
  p.finish(tag);
}
}  // namespace

std::string chacha20poly1305_seal(const std::string& key, const std::string& nonce, const std::string& aad, const std::string& plain) {
  if (key.size() != 32 || nonce.size() != 12) return "";
  std::string out(plain.size() + 16, '\0');
  chacha_xor((const uint8_t*)key.data(), 1, (const uint8_t*)nonce.data(), (const uint8_t*)plain.data(), (uint8_t*)out.data(), plain.size());
  aead_tag((const uint8_t*)key.data(), (const uint8_t*)nonce.data(), aad, (const uint8_t*)out.data(), plain.size(), (uint8_t*)out.data() + plain.size());
  return out;
}

bool chacha20poly1305_open(const std::string& key, const std::string& nonce, const std::string& aad, const std::string& sealed, std::string& plain) {
  plain.clear();
  if (key.size() != 32 || nonce.size() != 12 || sealed.size() < 16) return false;
  size_t n = sealed.size() - 16;
  uint8_t tag[16];
  aead_tag((const uint8_t*)key.data(), (const uint8_t*)nonce.data(), aad, (const uint8_t*)sealed.data(), n, tag);
  uint8_t diff = 0;
  for (int i = 0; i < 16; i++) diff |= tag[i] ^ (uint8_t)sealed[n + i];
  if (diff) return false;
  plain.assign(n, '\0');
  chacha_xor((const uint8_t*)key.data(), 1, (const uint8_t*)nonce.data(), (const uint8_t*)sealed.data(), (uint8_t*)plain.data(), n);
  return true;
}

// ---------------- protect / unprotect ----------------
static const char* kPrefix = "enc1:";

bool secret_is_protected(const std::string& s) { return starts_with(s, kPrefix); }

#ifndef _WIN32
static std::string random_bytes(size_t n) {
  std::random_device rd;
  std::string o;
  while (o.size() < n) { uint32_t v = rd(); for (int i = 0; i < 4 && o.size() < n; i++) o.push_back((char)(v >> (8 * i))); }
  return o;
}

// ---- OS keystore (Linux: Secret Service via `secret-tool`, macOS: Keychain via `security`) ----
// The 32-byte master key lives in the keystore when one is usable; otherwise in <data>/.secret.key (0600).
// Runs a command, feeds it `input` on stdin and captures stdout. False if it cannot run or exits non-zero.
static bool run_capture(const std::vector<std::string>& args, const std::string& input, std::string& out) {
  out.clear();
  int in[2], op[2];
  if (pipe(in) != 0) return false;
  if (pipe(op) != 0) { close(in[0]); close(in[1]); return false; }
  std::vector<char*> argv;
  for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  pid_t pid = fork();
  if (pid < 0) { close(in[0]); close(in[1]); close(op[0]); close(op[1]); return false; }
  if (pid == 0) {
    dup2(in[0], 0); dup2(op[1], 1);
    int dn = open("/dev/null", O_WRONLY);
    if (dn >= 0) dup2(dn, 2);
    close(in[0]); close(in[1]); close(op[0]); close(op[1]);
    execvp(argv[0], argv.data());
    _exit(127);
  }
  close(in[0]); close(op[1]);
  signal(SIGPIPE, SIG_IGN);
  size_t off = 0;
  while (off < input.size()) { ssize_t n = write(in[1], input.data() + off, input.size() - off); if (n <= 0) break; off += (size_t)n; }
  close(in[1]);
  char buf[512];
  ssize_t n;
  while ((n = read(op[0], buf, sizeof buf)) > 0 && out.size() < 4096) out.append(buf, (size_t)n);
  close(op[0]);
  int st = 0;
  waitpid(pid, &st, 0);
  return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static std::string to_hex(const std::string& b) {
  static const char* h = "0123456789abcdef";
  std::string o;
  for (unsigned char c : b) { o += h[c >> 4]; o += h[c & 15]; }
  return o;
}
static bool from_hex(const std::string& t, std::string& out) {
  out.clear();
  if (t.size() != 64) return false;
  auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
  for (size_t i = 0; i < t.size(); i += 2) { int a = v(t[i]), b = v(t[i + 1]); if (a < 0 || b < 0) return false; out.push_back((char)(a * 16 + b)); }
  return true;
}

static bool keystore_disabled() { const char* e = getenv("LUMEX_NO_KEYSTORE"); return e && *e && *e != '0'; }

static bool keystore_get(std::string& key) {
  if (keystore_disabled()) return false;
  std::string out;
#ifdef __APPLE__
  bool ok = run_capture({"security", "find-generic-password", "-s", "lumex-launcher", "-a", "master-key", "-w"}, "", out);
#else
  bool ok = run_capture({"secret-tool", "lookup", "service", "lumex-launcher", "account", "master-key"}, "", out);
#endif
  if (!ok) return false;
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
  return from_hex(out, key);
}

static bool keystore_put(const std::string& key) {
  if (keystore_disabled()) return false;
  std::string out;
  std::string hex = to_hex(key);
#ifdef __APPLE__
  // `security` only takes the secret as an argument; it is visible in `ps` for a split second, once per install.
  return run_capture({"security", "add-generic-password", "-U", "-s", "lumex-launcher", "-a", "master-key", "-w", hex}, "", out);
#else
  return run_capture({"secret-tool", "store", "--label=Lumex Launcher", "service", "lumex-launcher", "account", "master-key"}, hex, out);
#endif
}

static std::mutex g_keyMutex;
static std::string g_keyCache, g_keyCacheFor;
static bool g_keyInStore = false;

void secret_reset_cache() { std::lock_guard<std::mutex> l(g_keyMutex); g_keyCache.clear(); g_keyCacheFor.clear(); g_keyInStore = false; }

// Master key: OS keystore first (an old key file is moved in there), key file as the fallback. "" if neither works.
static std::string master_key() {
  std::lock_guard<std::mutex> l(g_keyMutex);
  fs::path f = paths().root / ".secret.key";
  if (g_keyCacheFor == f.string() && !g_keyCache.empty()) return g_keyCache;
  std::string key, fileKey;
  std::error_code ec;
  if (fs::exists(f, ec)) { read_file(f, fileKey); if (fileKey.size() != 32) fileKey.clear(); }
  bool inStore = keystore_get(key);
  if (!inStore) {
    key = fileKey.empty() ? random_bytes(32) : fileKey;
    if (keystore_put(key)) {
      std::string check;
      inStore = keystore_get(check) && check == key;   // only trust the keystore once the key reads back
    }
  }
  if (inStore) {
    if (!fileKey.empty() && fileKey != key) { /* different key on disk: leave it, old tokens may still need it */ }
    else if (!fileKey.empty()) fs::remove(f, ec);      // moved: the plain key file is no longer needed
  } else if (fileKey.empty()) {
    fs::create_directories(f.parent_path(), ec);
    if (!write_file(f, key)) return "";
    fs::permissions(f, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
  }
  g_keyCacheFor = f.string(); g_keyCache = key; g_keyInStore = inStore;
  return key;
}
#endif

#ifdef _WIN32
void secret_reset_cache() {}
#endif

std::string secret_protect(const std::string& plain) {
  if (plain.empty() || secret_is_protected(plain)) return plain;
#ifdef _WIN32
  DATA_BLOB in{(DWORD)plain.size(), (BYTE*)plain.data()}, out{};
  if (!CryptProtectData(&in, L"Lumex Launcher", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return plain;
  std::string blob((const char*)out.pbData, out.cbData);
  LocalFree(out.pbData);
  return std::string(kPrefix) + "dpapi:" + base64_encode(blob);
#else
  std::string key = master_key();
  if (key.empty()) return plain;
  std::string nonce = random_bytes(12);
  std::string sealed = chacha20poly1305_seal(key, nonce, "lumex-token", plain);
  if (sealed.empty()) return plain;
  bool inStore; { std::lock_guard<std::mutex> l(g_keyMutex); inStore = g_keyInStore; }
  return std::string(kPrefix) + (inStore ? "kc:" : "key:") + base64_encode(nonce + sealed);
#endif
}

bool secret_unprotect(const std::string& stored, std::string& plain) {
  plain.clear();
  if (stored.empty()) return true;
  if (!secret_is_protected(stored)) { plain = stored; return true; }   // legacy plain text
  std::string rest = stored.substr(strlen(kPrefix));
  size_t c = rest.find(':');
  if (c == std::string::npos) return false;
  std::string method = rest.substr(0, c), blob;
  if (!base64_decode(rest.substr(c + 1), blob)) return false;
  if (method == "dpapi") {
#ifdef _WIN32
    DATA_BLOB in{(DWORD)blob.size(), (BYTE*)blob.data()}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return false;
    plain.assign((const char*)out.pbData, out.cbData);
    LocalFree(out.pbData);
    return true;
#else
    return false;
#endif
  }
  if (method == "key" || method == "kc") {
#ifndef _WIN32
    std::string key = master_key();
    if (key.size() != 32 || blob.size() < 12 + 16) return false;
    return chacha20poly1305_open(key, blob.substr(0, 12), "lumex-token", blob.substr(12), plain);
#else
    return false;
#endif
  }
  return false;
}

}  // namespace ftl
