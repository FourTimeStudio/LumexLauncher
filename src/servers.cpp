// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "servers.hpp"

#include <chrono>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
static void sock_close(sock_t s) { closesocket(s); }
#else
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
typedef int sock_t;
#define INVALID_SOCKET (-1)
static void sock_close(sock_t s) { close(s); }
#endif

namespace ftl {

// ---------------- NBT ----------------
Nbt* Nbt::find(const std::string& k) { for (auto& f : fields) if (f.first == k) return &f.second; return nullptr; }
const Nbt* Nbt::find(const std::string& k) const { for (auto& f : fields) if (f.first == k) return &f.second; return nullptr; }

namespace {
struct Reader {
  const std::string& d;
  size_t p = 0;
  bool ok = true;
  int depth = 0;
  explicit Reader(const std::string& s) : d(s) {}
  bool need(size_t n) { if (!ok || n > d.size() - p) { ok = false; return false; } return true; }
  uint64_t be(int n) { if (!need((size_t)n)) return 0; uint64_t v = 0; for (int i = 0; i < n; i++) v = (v << 8) | (uint8_t)d[p++]; return v; }
  std::string str16() { size_t n = (size_t)be(2); if (!need(n)) return ""; std::string s = d.substr(p, n); p += n; return s; }
};

bool read_payload(Reader& r, Nbt::Type t, Nbt& out) {
  out = Nbt();
  out.type = t;
  if (++r.depth > 64) { r.ok = false; return false; }
  struct Guard { Reader& r; ~Guard() { r.depth--; } } g{r};
  switch (t) {
    case Nbt::Byte: out.num = (int8_t)r.be(1); break;
    case Nbt::Short: out.num = (int16_t)r.be(2); break;
    case Nbt::Int: out.num = (int32_t)r.be(4); break;
    case Nbt::Long: out.num = (int64_t)r.be(8); break;
    case Nbt::Float: { uint32_t v = (uint32_t)r.be(4); float f; memcpy(&f, &v, 4); out.real = f; break; }
    case Nbt::Double: { uint64_t v = r.be(8); double f; memcpy(&f, &v, 8); out.real = f; break; }
    case Nbt::String: out.str = r.str16(); break;
    case Nbt::ByteArray: case Nbt::IntArray: case Nbt::LongArray: {
      size_t start = r.p;
      uint32_t n = (uint32_t)r.be(4);
      size_t elem = t == Nbt::ByteArray ? 1 : t == Nbt::IntArray ? 4 : 8;
      if (!r.ok || (uint64_t)n * elem > r.d.size() - r.p) { r.ok = false; return false; }
      r.p += (size_t)n * elem;
      out.str = r.d.substr(start, r.p - start);
      break;
    }
    case Nbt::List: {
      out.elemType = (Nbt::Type)r.be(1);
      uint32_t n = (uint32_t)r.be(4);
      if (!r.ok || n > r.d.size()) { r.ok = false; return false; }   // every element takes at least a byte unless End
      if (out.elemType == Nbt::End && n > 0) { r.ok = false; return false; }
      for (uint32_t i = 0; i < n && r.ok; i++) { Nbt c; if (!read_payload(r, out.elemType, c)) return false; out.items.push_back(std::move(c)); }
      break;
    }
    case Nbt::Compound:
      for (;;) {
        if (!r.need(1)) return false;
        Nbt::Type ct = (Nbt::Type)(uint8_t)r.d[r.p++];
        if (ct == Nbt::End) break;
        if (ct > Nbt::LongArray) { r.ok = false; return false; }
        std::string name = r.str16();
        Nbt c;
        if (!read_payload(r, ct, c)) return false;
        out.fields.emplace_back(std::move(name), std::move(c));
      }
      break;
    default: r.ok = false; return false;
  }
  return r.ok;
}

void put_be(std::string& o, uint64_t v, int n) { for (int i = n - 1; i >= 0; i--) o.push_back((char)((v >> (8 * i)) & 0xFF)); }
void put_str16(std::string& o, const std::string& s) { put_be(o, s.size() > 65535 ? 65535 : s.size(), 2); o.append(s, 0, 65535); }

void write_payload(std::string& o, const Nbt& n) {
  switch (n.type) {
    case Nbt::Byte: put_be(o, (uint64_t)n.num, 1); break;
    case Nbt::Short: put_be(o, (uint64_t)n.num, 2); break;
    case Nbt::Int: put_be(o, (uint64_t)n.num, 4); break;
    case Nbt::Long: put_be(o, (uint64_t)n.num, 8); break;
    case Nbt::Float: { float f = (float)n.real; uint32_t v; memcpy(&v, &f, 4); put_be(o, v, 4); break; }
    case Nbt::Double: { uint64_t v; memcpy(&v, &n.real, 8); put_be(o, v, 8); break; }
    case Nbt::String: put_str16(o, n.str); break;
    case Nbt::ByteArray: case Nbt::IntArray: case Nbt::LongArray: o += n.str; break;
    case Nbt::List:
      put_be(o, n.items.empty() ? 0 : n.elemType, 1);
      put_be(o, n.items.size(), 4);
      for (auto& c : n.items) write_payload(o, c);
      break;
    case Nbt::Compound:
      for (auto& f : n.fields) { put_be(o, f.second.type, 1); put_str16(o, f.first); write_payload(o, f.second); }
      o.push_back(0);
      break;
    default: break;
  }
}
}  // namespace

bool nbt_parse(const std::string& data, Nbt& root, std::string* rootName) {
  Reader r(data);
  if (!r.need(1) || (uint8_t)data[0] != Nbt::Compound) return false;
  r.p = 1;
  std::string name = r.str16();
  if (!r.ok || !read_payload(r, Nbt::Compound, root)) return false;
  if (rootName) *rootName = name;
  return true;
}

std::string nbt_serialize(const Nbt& root, const std::string& rootName) {
  std::string o;
  o.push_back((char)Nbt::Compound);
  put_str16(o, rootName);
  write_payload(o, root);
  return o;
}

// ---------------- servers.dat ----------------
std::vector<ServerEntry> parse_servers_dat(const std::string& data) {
  std::vector<ServerEntry> out;
  Nbt root;
  if (!nbt_parse(data, root)) return out;
  const Nbt* list = root.find("servers");
  if (!list || list->type != Nbt::List || list->elemType != Nbt::Compound) return out;
  for (auto& c : list->items) {
    ServerEntry e;
    if (auto* n = c.find("name")) if (n->type == Nbt::String) e.name = n->str;
    if (auto* n = c.find("ip")) if (n->type == Nbt::String) e.ip = n->str;
    if (auto* n = c.find("hidden")) e.hidden = n->num != 0;
    e.raw = c;
    out.push_back(std::move(e));
  }
  return out;
}

static void set_string(Nbt& comp, const std::string& key, const std::string& v) {
  if (Nbt* n = comp.find(key)) { n->type = Nbt::String; n->str = v; return; }
  Nbt n; n.type = Nbt::String; n.str = v;
  comp.fields.emplace_back(key, std::move(n));
}

std::string serialize_servers_dat(const std::vector<ServerEntry>& servers) {
  Nbt root; root.type = Nbt::Compound;
  Nbt list; list.type = Nbt::List; list.elemType = Nbt::Compound;
  for (auto& s : servers) {
    Nbt c = s.raw.type == Nbt::Compound ? s.raw : Nbt();
    c.type = Nbt::Compound;
    set_string(c, "name", s.name);
    set_string(c, "ip", s.ip);
    if (Nbt* h = c.find("hidden")) h->num = s.hidden;
    else if (s.hidden) { Nbt h2; h2.type = Nbt::Byte; h2.num = 1; c.fields.emplace_back("hidden", h2); }
    list.items.push_back(std::move(c));
  }
  root.fields.emplace_back("servers", std::move(list));
  return nbt_serialize(root);
}

fs::path servers_dat_path(const Instance& inst) { return inst.gameDir() / "servers.dat"; }

std::vector<ServerEntry> read_servers(const Instance& inst) {
  std::error_code ec;
  fs::path f = servers_dat_path(inst);
  if (!fs::exists(f, ec)) return {};
  std::string data;
  if (!read_file(f, data)) return {};
  return parse_servers_dat(data);
}

bool write_servers(const Instance& inst, const std::vector<ServerEntry>& servers) {
  fs::path f = servers_dat_path(inst);
  std::error_code ec;
  fs::create_directories(f.parent_path(), ec);
  if (fs::exists(f, ec)) fs::copy_file(f, fs::path(f.string() + "_old"), fs::copy_options::overwrite_existing, ec);
  return write_file(f, serialize_servers_dat(servers));
}

// ---------------- status ping ----------------
static std::string strip_codes(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); i++) {
    if ((unsigned char)s[i] == 0xC2 && i + 1 < s.size() && (unsigned char)s[i + 1] == 0xA7) {   // "§" in UTF-8
      i += 2;   // skip the colour/format letter as well
      continue;
    }
    o.push_back(s[i]);
  }
  return o;
}

static void motd_walk(const json& c, std::string& out) {
  if (c.is_string()) { out += c.get<std::string>(); return; }
  if (c.is_array()) { for (auto& x : c) motd_walk(x, out); return; }
  if (!c.is_object()) return;
  if (c.contains("text") && c["text"].is_string()) out += c["text"].get<std::string>();
  if (c.contains("extra")) motd_walk(c["extra"], out);
}

std::string motd_plain_text(const json& d) {
  std::string s;
  motd_walk(d, s);
  s = strip_codes(s);
  for (auto& ch : s) if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
  return trim(s);
}

ServerStatus parse_status_json(const std::string& text) {
  ServerStatus st;
  json j = json::parse(text, nullptr, false);
  if (!j.is_object()) { st.error = "unreadable server answer"; return st; }
  st.ok = true;
  if (j.contains("description")) st.motd = motd_plain_text(j["description"]);
  if (j.contains("players") && j["players"].is_object()) { st.online = j["players"].value("online", 0); st.max = j["players"].value("max", 0); }
  if (j.contains("version") && j["version"].is_object()) st.version = strip_codes(j["version"].value("name", ""));
  return st;
}

static void put_varint(std::string& o, uint32_t v) {
  do { uint8_t b = v & 0x7F; v >>= 7; if (v) b |= 0x80; o.push_back((char)b); } while (v);
}

static std::string packet(const std::string& body) { std::string o; put_varint(o, (uint32_t)body.size()); return o + body; }

std::string status_request_packets(const std::string& host, int port) {
  std::string hs;
  put_varint(hs, 0x00);
  put_varint(hs, 765);              // protocol number: servers answer status requests for any value
  put_varint(hs, (uint32_t)host.size());
  hs += host;
  hs.push_back((char)((port >> 8) & 0xFF));
  hs.push_back((char)(port & 0xFF));
  put_varint(hs, 1);                // next state: status
  std::string req;
  put_varint(req, 0x00);
  return packet(hs) + packet(req);
}

namespace {
struct Sock {
  sock_t s = INVALID_SOCKET;
  ~Sock() { if (s != INVALID_SOCKET) sock_close(s); }
};

bool send_all(sock_t s, const std::string& d) {
  size_t off = 0;
  while (off < d.size()) {
    int n = (int)send(s, d.data() + off, (int)(d.size() - off), 0);
    if (n <= 0) return false;
    off += (size_t)n;
  }
  return true;
}
bool recv_exact(sock_t s, char* buf, size_t n) {
  size_t off = 0;
  while (off < n) {
    int r = (int)recv(s, buf + off, (int)(n - off), 0);
    if (r <= 0) return false;
    off += (size_t)r;
  }
  return true;
}
bool read_varint(sock_t s, uint32_t& v) {
  v = 0;
  for (int i = 0; i < 5; i++) {
    char b;
    if (!recv_exact(s, &b, 1)) return false;
    v |= (uint32_t)(b & 0x7F) << (7 * i);
    if (!(b & 0x80)) return true;
  }
  return false;
}
}  // namespace

ServerStatus ping_server(const std::string& host, int port, int timeoutMs) {
  ServerStatus st;
#ifdef _WIN32
  static std::once_flag once;
  std::call_once(once, [] { WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); });
#endif
  addrinfo hints{}, *res = nullptr;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_family = AF_UNSPEC;
  if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) { st.error = "unknown host"; return st; }
  Sock sk;
  for (addrinfo* a = res; a; a = a->ai_next) {
    sock_t s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (s == INVALID_SOCKET) continue;
#ifdef _WIN32
    DWORD tv = (DWORD)timeoutMs;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof tv);
#else
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#endif
    if (connect(s, a->ai_addr, (int)a->ai_addrlen) == 0) { sk.s = s; break; }
    sock_close(s);
  }
  freeaddrinfo(res);
  if (sk.s == INVALID_SOCKET) { st.error = "could not connect"; return st; }
  if (!send_all(sk.s, status_request_packets(host, port))) { st.error = "connection lost"; return st; }
  uint32_t len = 0, id = 0;
  if (!read_varint(sk.s, len) || len < 2 || len > 1u << 20) { st.error = "no answer"; return st; }
  std::string body(len, '\0');
  if (!recv_exact(sk.s, body.data(), len)) { st.error = "no answer"; return st; }
  size_t p = 0;
  auto vi = [&](uint32_t& v) { v = 0; for (int i = 0; i < 5 && p < body.size(); i++) { uint8_t b = (uint8_t)body[p++]; v |= (uint32_t)(b & 0x7F) << (7 * i); if (!(b & 0x80)) return true; } return false; };
  uint32_t jl = 0;
  if (!vi(id) || id != 0 || !vi(jl) || jl > body.size() - p) { st.error = "unexpected answer"; return st; }
  st = parse_status_json(body.substr(p, jl));
  if (!st.ok) return st;
  // latency: ping packet (id 1, 8 byte payload) and wait for the echo
  std::string pg;
  put_varint(pg, 0x01);
  for (int i = 0; i < 8; i++) pg.push_back((char)i);
  auto t0 = std::chrono::steady_clock::now();
  if (send_all(sk.s, packet(pg))) {
    uint32_t pl = 0;
    char buf[16];
    if (read_varint(sk.s, pl) && pl == 9 && recv_exact(sk.s, buf, 9))
      st.latencyMs = (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  }
  return st;
}

}  // namespace ftl
