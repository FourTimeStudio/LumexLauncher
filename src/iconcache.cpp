// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "iconcache.hpp"

#include <condition_variable>
#include <deque>
#include <set>

#include "archive.hpp"
#include "http.hpp"

namespace ftl {

struct IconCache::Impl {
  struct Job { std::string key, source; int kind; };  // 0 url, 1 jar, 2 image file
  std::mutex m;
  std::condition_variable cv;
  std::deque<Job> queue;
  std::set<std::string> seen;
  std::deque<Ready> ready;
  std::vector<std::thread> workers;
  bool stop = false;
  size_t inflight = 0;

  void worker() {
    for (;;) {
      Job j;
      {
        std::unique_lock<std::mutex> l(m);
        cv.wait(l, [&] { return stop || !queue.empty(); });
        if (stop) return;
        j = queue.front();
        queue.pop_front();
        inflight++;
      }
      Ready r;
      r.key = j.key;
      try {
        r.ok = j.kind == 1 ? load_jar(j.source, r.img) : j.kind == 2 ? load_file(j.source, r.img, r.srcW, r.srcH) : load_url(j.source, r.img);
      } catch (...) { r.ok = false; }
      std::lock_guard<std::mutex> l(m);
      inflight--;
      ready.push_back(std::move(r));
    }
  }

  static bool load_url(const std::string& url, Image& out) {
    if (!(starts_with(url, "https://") || starts_with(url, "http://"))) return false;
    fs::path cf = paths().cache() / "icons" / (sha1_hex(url) + ".img");
    std::string bytes;
    if (!read_file(cf, bytes) || bytes.empty()) {
      HttpResp r = http_get(url, {}, 20);
      if (!r.ok() || r.body.empty() || r.body.size() > 4 * 1024 * 1024) return false;
      bytes = std::move(r.body);
      Image probe;
      if (!decode_image(bytes, probe)) return false;  // don't cache junk
      write_file(cf, bytes);
      out = fit_square(probe, kIconPx);
      return out.valid();
    }
    Image img;
    if (!decode_image(bytes, img)) return false;
    out = fit_square(img, kIconPx);
    return out.valid();
  }

  static bool load_file(const std::string& path, Image& out, int& sw, int& sh) {
    std::string bytes;
    std::error_code ec;
    if (fs::file_size(path, ec) > 24u * 1024 * 1024 || !read_file(path, bytes)) return false;
    Image img;
    if (!decode_image(bytes, img)) return false;
    sw = img.w; sh = img.h;
    out = fit_square(img, kThumbPx);
    return out.valid();
  }

  static bool load_jar(const std::string& jarPath, Image& out) {
    std::string entry = IconCache::jar_icon_entry(jarPath);
    std::string bytes;
    for (const std::string& name : {entry, std::string("pack.png"), std::string("icon.png"), std::string("logo.png")}) {
      if (name.empty()) continue;
      if (zip_read_entry(jarPath, name, bytes)) {
        Image img;
        if (decode_image(bytes, img)) { out = fit_square(img, kIconPx); return out.valid(); }
      }
    }
    return false;
  }
};

IconCache::IconCache() : d_(new Impl) {
  for (int i = 0; i < 4; i++) d_->workers.emplace_back([this] { d_->worker(); });
}
IconCache::~IconCache() {
  shutdown();
  delete d_;
}
void IconCache::shutdown() {
  {
    std::lock_guard<std::mutex> l(d_->m);
    if (d_->stop) return;
    d_->stop = true;
  }
  d_->cv.notify_all();
  for (auto& t : d_->workers) if (t.joinable()) t.join();
}
IconCache& IconCache::get() {
  static IconCache c;
  return c;
}

std::string IconCache::request_url(const std::string& url) {
  std::string key = "u:" + url;
  if (url.empty()) return key;
  std::lock_guard<std::mutex> l(d_->m);
  if (d_->seen.insert(key).second) {
    d_->queue.push_back({key, url, 0});
    d_->cv.notify_one();
  }
  return key;
}
std::string IconCache::request_jar(const fs::path& jar) {
  std::string key = "j:" + jar.string();
  std::lock_guard<std::mutex> l(d_->m);
  if (d_->seen.insert(key).second) {
    d_->queue.push_back({key, jar.string(), 1});
    d_->cv.notify_one();
  }
  return key;
}
std::string IconCache::request_file(const fs::path& image) {
  std::string key = "f:" + image.string();
  std::lock_guard<std::mutex> l(d_->m);
  if (d_->seen.insert(key).second) {
    d_->queue.push_back({key, image.string(), 2});
    d_->cv.notify_one();
  }
  return key;
}
std::vector<IconCache::Ready> IconCache::take_ready(size_t max) {
  std::vector<Ready> out;
  std::lock_guard<std::mutex> l(d_->m);
  while (!d_->ready.empty() && out.size() < max) {
    out.push_back(std::move(d_->ready.front()));
    d_->ready.pop_front();
  }
  return out;
}
size_t IconCache::pending() const {
  std::lock_guard<std::mutex> l(d_->m);
  return d_->queue.size() + d_->inflight + d_->ready.size();
}

std::string IconCache::jar_icon_entry(const fs::path& jar) {
  std::string txt;
  if (zip_read_entry(jar, "fabric.mod.json", txt) || zip_read_entry(jar, "quilt.mod.json", txt)) {
    json j = json::parse(txt, nullptr, false);
    if (j.is_discarded()) return "";
    if (j.contains("quilt_loader") && j["quilt_loader"].contains("metadata")) j = j["quilt_loader"]["metadata"];
    if (j.contains("icon")) {
      const json& ic = j["icon"];
      if (ic.is_string()) return ic.get<std::string>();
      if (ic.is_object()) {  // {"16": "a.png", "128": "b.png"}: biggest one
        int best = -1;
        std::string path;
        for (auto it = ic.begin(); it != ic.end(); ++it) {
          int sz = atoi(it.key().c_str());
          if (it.value().is_string() && sz > best) { best = sz; path = it.value().get<std::string>(); }
        }
        return path;
      }
    }
    return "";
  }
  for (const char* tomlName : {"META-INF/neoforge.mods.toml", "META-INF/mods.toml"}) {
    if (!zip_read_entry(jar, tomlName, txt)) continue;
    size_t k = txt.find("logoFile");
    if (k == std::string::npos) return "";
    size_t eq = txt.find('=', k), a = txt.find('"', eq), b = a == std::string::npos ? a : txt.find('"', a + 1);
    if (eq == std::string::npos || a == std::string::npos || b == std::string::npos) return "";
    return txt.substr(a + 1, b - a - 1);
  }
  return "";
}

}  // namespace ftl
