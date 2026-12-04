// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "archive.hpp"

#include <zlib.h>

#include <cstring>
#include <fstream>

namespace ftl {
namespace {

uint16_t rd16(const unsigned char* p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t rd32(const unsigned char* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

struct ZipEntry {
  std::string name;
  uint16_t method;
  uint32_t csize, usize, localOff;
};

bool read_central(const std::string& data, std::vector<ZipEntry>& out, std::string* err) {
  const unsigned char* d = (const unsigned char*)data.data();
  if (data.size() < 22) { if (err) *err = "not a zip file"; return false; }
  size_t eocd = std::string::npos;
  size_t lo = data.size() > 65557 ? data.size() - 65557 : 0;
  for (size_t i = data.size() - 22 + 1; i-- > lo;)
    if (rd32(d + i) == 0x06054b50) { eocd = i; break; }
  if (eocd == std::string::npos) { if (err) *err = "zip end record not found"; return false; }
  uint16_t n = rd16(d + eocd + 10);
  uint32_t off = rd32(d + eocd + 16);
  for (uint16_t i = 0; i < n; i++) {
    if ((size_t)off + 46 > data.size() || rd32(d + off) != 0x02014b50) { if (err) *err = "corrupt zip directory"; return false; }
    ZipEntry e;
    e.method = rd16(d + off + 10);
    e.csize = rd32(d + off + 20);
    e.usize = rd32(d + off + 24);
    uint16_t nl = rd16(d + off + 28), xl = rd16(d + off + 30), cl = rd16(d + off + 32);
    e.localOff = rd32(d + off + 42);
    if ((size_t)off + 46 + nl > data.size()) { if (err) *err = "corrupt zip directory"; return false; }
    e.name.assign((const char*)d + off + 46, nl);
    out.push_back(e);
    off += 46 + nl + xl + cl;
  }
  return true;
}

bool inflate_entry(const std::string& data, const ZipEntry& e, std::string& out, std::string* err) {
  const unsigned char* d = (const unsigned char*)data.data();
  if ((size_t)e.localOff + 30 > data.size() || rd32(d + e.localOff) != 0x04034b50) { if (err) *err = "bad local header"; return false; }
  size_t start = e.localOff + 30 + rd16(d + e.localOff + 26) + rd16(d + e.localOff + 28);
  if (start + e.csize > data.size()) { if (err) *err = "truncated zip entry"; return false; }
  if (e.method == 0) { out.assign((const char*)d + start, e.csize); return true; }
  if (e.method != 8) { if (err) *err = "unsupported zip compression"; return false; }
  out.resize(e.usize);
  z_stream zs{};
  if (inflateInit2(&zs, -15) != Z_OK) { if (err) *err = "inflateInit failed"; return false; }
  zs.next_in = (Bytef*)d + start;
  zs.avail_in = e.csize;
  zs.next_out = (Bytef*)out.data();
  zs.avail_out = e.usize;
  int rc = inflate(&zs, Z_FINISH);
  inflateEnd(&zs);
  if (rc != Z_STREAM_END && !(rc == Z_OK && zs.avail_out == 0)) { if (err) *err = "inflate failed"; return false; }
  return true;
}

// Resolves dest/rel and refuses anything that escapes dest.
bool safe_join(const fs::path& dest, const std::string& rel, fs::path& out) {
  fs::path p = (dest / rel).lexically_normal();
  fs::path base = dest.lexically_normal();
  auto b = base.begin();
  auto q = p.begin();
  for (; b != base.end(); ++b, ++q) {
    if (b->empty()) continue;
    if (q == p.end() || *q != *b) return false;
  }
  out = p;
  return true;
}
}  // namespace

bool unzip(const fs::path& zip, const fs::path& dest, std::string* err, const std::vector<std::string>& skip) {
  std::string data;
  if (!read_file(zip, data)) { if (err) *err = "cannot read " + zip.string(); return false; }
  std::vector<ZipEntry> es;
  if (!read_central(data, es, err)) return false;
  std::error_code ec;
  fs::create_directories(dest, ec);
  for (auto& e : es) {
    bool skipIt = false;
    for (auto& s : skip) if (starts_with(e.name, s)) skipIt = true;
    if (skipIt) continue;
    fs::path out;
    if (!safe_join(dest, e.name, out)) { if (err) *err = "unsafe path in archive: " + e.name; return false; }
    if (!e.name.empty() && e.name.back() == '/') { fs::create_directories(out, ec); continue; }
    std::string content;
    if (!inflate_entry(data, e, content, err)) return false;
    fs::create_directories(out.parent_path(), ec);
    std::ofstream f(out, std::ios::binary | std::ios::trunc);
    if (!f) { if (err) *err = "cannot write " + out.string(); return false; }
    f.write(content.data(), (std::streamsize)content.size());
  }
  return true;
}

bool zip_read_entry(const fs::path& zip, const std::string& name, std::string& out) {
  std::string data;
  if (!read_file(zip, data)) return false;
  std::vector<ZipEntry> es;
  if (!read_central(data, es, nullptr)) return false;
  for (auto& e : es) if (e.name == name) return inflate_entry(data, e, out, nullptr);
  return false;
}

bool untargz(const fs::path& tgz, const fs::path& dest, std::string* err) {
  gzFile gz = gzopen(tgz.string().c_str(), "rb");
  if (!gz) { if (err) *err = "cannot open " + tgz.string(); return false; }
  std::error_code ec;
  fs::create_directories(dest, ec);
  auto readn = [&](char* buf, size_t n) {
    size_t got = 0;
    while (got < n) {
      int r = gzread(gz, buf + got, (unsigned)(n - got));
      if (r <= 0) break;
      got += (size_t)r;
    }
    return got;
  };
  auto octal = [](const char* p, size_t n) {
    uint64_t v = 0;
    for (size_t i = 0; i < n && p[i] >= '0' && p[i] <= '7'; i++) v = v * 8 + (uint64_t)(p[i] - '0');
    return v;
  };
  std::string longName, paxPath;
  bool ok = true;
  char hdr[512];
  while (readn(hdr, 512) == 512) {
    if (hdr[0] == 0) break;  // end of archive
    std::string name(hdr, strnlen(hdr, 100));
    if (strncmp(hdr + 257, "ustar", 5) == 0 && hdr[345]) name = std::string(hdr + 345, strnlen(hdr + 345, 155)) + "/" + name;
    uint64_t size = octal(hdr + 124, 12);
    uint32_t mode = (uint32_t)octal(hdr + 100, 8);
    char type = hdr[156];
    std::string link(hdr + 157, strnlen(hdr + 157, 100));
    size_t padded = (size + 511) / 512 * 512;

    auto slurp = [&](std::string& s) {
      s.resize(padded);
      if (readn(s.data(), padded) != padded) return false;
      s.resize(size);
      return true;
    };
    if (type == 'L') {  // GNU long name
      if (!slurp(longName)) { ok = false; break; }
      longName = longName.substr(0, longName.find('\0'));
      continue;
    }
    if (type == 'x') {  // pax header: look for path=
      std::string px;
      if (!slurp(px)) { ok = false; break; }
      size_t pos = 0;
      while (pos < px.size()) {
        size_t sp = px.find(' ', pos);
        if (sp == std::string::npos) break;
        size_t len = (size_t)atoi(px.substr(pos, sp - pos).c_str());
        if (len == 0 || pos + len > px.size()) break;
        std::string rec = px.substr(sp + 1, pos + len - sp - 2);
        if (starts_with(rec, "path=")) paxPath = rec.substr(5);
        pos += len;
      }
      continue;
    }
    if (type == 'g') {  // global pax header: skip
      std::string tmp;
      if (!slurp(tmp)) { ok = false; break; }
      continue;
    }
    if (!longName.empty()) { name = longName; longName.clear(); }
    if (!paxPath.empty()) { name = paxPath; paxPath.clear(); }

    fs::path out;
    if (!safe_join(dest, name, out)) { if (err) *err = "unsafe path in archive: " + name; ok = false; break; }
    if (type == '5') {
      fs::create_directories(out, ec);
    } else if (type == '2') {  // symlink: only allow if it stays inside dest
      fs::path target;
      if (link.empty() || link[0] == '/' || !safe_join(out.parent_path(), link, target) ||
          !safe_join(dest, fs::relative(target, dest).string(), target)) {
        std::string skipbuf;  // silently skip suspicious links
      } else {
        fs::create_directories(out.parent_path(), ec);
        fs::remove(out, ec);
        fs::create_symlink(link, out, ec);
      }
    } else if (type == '0' || type == 0 || type == '7') {
      fs::create_directories(out.parent_path(), ec);
      std::ofstream f(out, std::ios::binary | std::ios::trunc);
      if (!f) { if (err) *err = "cannot write " + out.string(); ok = false; break; }
      uint64_t left = size;
      char buf[512];
      while (left > 0) {
        if (readn(buf, 512) != 512) { ok = false; break; }
        size_t take = (size_t)std::min<uint64_t>(left, 512);
        f.write(buf, (std::streamsize)take);
        left -= take;
      }
      f.close();
      if (!ok) { if (err) *err = "truncated tar"; break; }
#ifndef _WIN32
      fs::permissions(out, (fs::perms)(mode & 0777), fs::perm_options::replace, ec);
#endif
    } else {  // hard links, devices, etc.: skip data
      std::string tmp;
      if (padded && !slurp(tmp)) { ok = false; break; }
    }
  }
  gzclose(gz);
  if (!ok && err && err->empty()) *err = "corrupt or truncated archive";
  return ok;
}

namespace {
void put16(std::string& s, uint16_t v) { s.push_back((char)(v & 255)); s.push_back((char)(v >> 8)); }
void put32(std::string& s, uint32_t v) { for (int i = 0; i < 4; i++) s.push_back((char)((v >> (8 * i)) & 255)); }
}  // namespace

bool zip_create(const fs::path& zip, const std::vector<ZipItem>& items, std::string* err) {
  if (items.size() > 65000) { if (err) *err = "too many files for a zip"; return false; }
  fs::path tmp = zip.string() + ".tmp";
  std::error_code ec;
  fs::create_directories(zip.parent_path(), ec);
  std::ofstream out(tmp, std::ios::binary);
  if (!out) { if (err) *err = "cannot write " + tmp.string(); return false; }
  std::string central;
  uint64_t off = 0;
  for (auto& it : items) {
    std::string raw = it.data;
    if (!it.file.empty() && !read_file(it.file, raw)) { if (err) *err = "cannot read " + it.file.string(); return false; }
    if (raw.size() > 0x7fffffffu || off > 0x7fffffffu) { if (err) *err = "file too large for a zip"; return false; }
    uint32_t crc = (uint32_t)crc32(0, (const Bytef*)raw.data(), (uInt)raw.size());
    std::string comp;
    uint16_t method = 8;
    {
      z_stream zs{};
      deflateInit2(&zs, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
      comp.resize(deflateBound(&zs, (uLong)raw.size()) + 16);
      zs.next_in = (Bytef*)raw.data(); zs.avail_in = (uInt)raw.size();
      zs.next_out = (Bytef*)comp.data(); zs.avail_out = (uInt)comp.size();
      deflate(&zs, Z_FINISH);
      comp.resize(zs.total_out);
      deflateEnd(&zs);
      if (comp.size() >= raw.size()) { comp = raw; method = 0; }
    }
    std::string lh;
    put32(lh, 0x04034b50); put16(lh, 20); put16(lh, 0x0800); put16(lh, method); put16(lh, 0); put16(lh, 0x21);
    put32(lh, crc); put32(lh, (uint32_t)comp.size()); put32(lh, (uint32_t)raw.size());
    put16(lh, (uint16_t)it.name.size()); put16(lh, 0);
    lh += it.name;
    out.write(lh.data(), (std::streamsize)lh.size());
    out.write(comp.data(), (std::streamsize)comp.size());
    put32(central, 0x02014b50); put16(central, 20); put16(central, 20); put16(central, 0x0800); put16(central, method);
    put16(central, 0); put16(central, 0x21); put32(central, crc); put32(central, (uint32_t)comp.size()); put32(central, (uint32_t)raw.size());
    put16(central, (uint16_t)it.name.size()); put16(central, 0); put16(central, 0); put16(central, 0); put16(central, 0);
    put32(central, 0); put32(central, (uint32_t)off);
    central += it.name;
    off += lh.size() + comp.size();
  }
  std::string end;
  put32(end, 0x06054b50); put16(end, 0); put16(end, 0); put16(end, (uint16_t)items.size()); put16(end, (uint16_t)items.size());
  put32(end, (uint32_t)central.size()); put32(end, (uint32_t)off); put16(end, 0);
  out.write(central.data(), (std::streamsize)central.size());
  out.write(end.data(), (std::streamsize)end.size());
  out.close();
  if (!out) { fs::remove(tmp, ec); if (err) *err = "write failed"; return false; }
  fs::rename(tmp, zip, ec);
  if (ec) { if (err) *err = ec.message(); return false; }
  return true;
}

}  // namespace ftl
