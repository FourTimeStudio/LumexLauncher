// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "http.hpp"

#include <set>

#include <chrono>

#include <curl/curl.h>

#include <fstream>

namespace ftl {

const char* user_agent() { return "FourTimeStudio/LumexLauncher/0.1.0 (launcher; fourtimestudio.com)"; }

namespace {
std::once_flag g_curl_once;
void curl_init() { std::call_once(g_curl_once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); }); }

size_t write_str(char* p, size_t s, size_t n, void* u) {
  static_cast<std::string*>(u)->append(p, s * n);
  return s * n;
}

struct Easy {
  CURL* c;
  curl_slist* hl = nullptr;
  Easy() { curl_init(); c = curl_easy_init(); }
  ~Easy() { if (hl) curl_slist_free_all(hl); curl_easy_cleanup(c); }
  void common(const std::string& url, const Headers& h, int timeout) {
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_USERAGENT, user_agent());
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 8L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, (long)timeout);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    for (auto& s : h) hl = curl_slist_append(hl, s.c_str());
    if (hl) curl_easy_setopt(c, CURLOPT_HTTPHEADER, hl);
  }
};

HttpResp perform(Easy& e, std::string& body) {
  HttpResp r;
  curl_easy_setopt(e.c, CURLOPT_WRITEFUNCTION, write_str);
  curl_easy_setopt(e.c, CURLOPT_WRITEDATA, &body);
  CURLcode rc = curl_easy_perform(e.c);
  if (rc != CURLE_OK) r.error = curl_easy_strerror(rc);
  curl_easy_getinfo(e.c, CURLINFO_RESPONSE_CODE, &r.status);
  r.body = std::move(body);
  return r;
}
}  // namespace

HttpResp http_get(const std::string& url, const Headers& h, int timeout) {
  Easy e;
  e.common(url, h, timeout);
  std::string body;
  return perform(e, body);
}

HttpResp http_post(const std::string& url, const std::string& data, const std::string& ct, const Headers& h, int timeout) {
  Easy e;
  Headers hh = h;
  hh.push_back("Content-Type: " + ct);
  e.common(url, hh, timeout);
  curl_easy_setopt(e.c, CURLOPT_POST, 1L);
  curl_easy_setopt(e.c, CURLOPT_POSTFIELDSIZE, (long)data.size());
  curl_easy_setopt(e.c, CURLOPT_COPYPOSTFIELDS, data.c_str());
  std::string body;
  return perform(e, body);
}

HttpResp http_delete(const std::string& url, const Headers& h, int timeout) {
  Easy e;
  e.common(url, h, timeout);
  curl_easy_setopt(e.c, CURLOPT_CUSTOMREQUEST, "DELETE");
  std::string body;
  return perform(e, body);
}

HttpResp http_post_json(const std::string& url, const json& b, const Headers& h) {
  Headers hh = h;
  hh.push_back("Accept: application/json");
  return http_post(url, b.dump(), "application/json", hh);
}

HttpResp http_post_form(const std::string& url, const std::map<std::string, std::string>& form) {
  std::string body;
  for (auto& [k, v] : form) {
    if (!body.empty()) body += '&';
    body += url_encode(k) + "=" + url_encode(v);
  }
  return http_post(url, body, "application/x-www-form-urlencoded", {"Accept: application/json"});
}

json http_get_json(const std::string& url, const Headers& h) {
  HttpResp r = http_get(url, h);
  if (!r.error.empty()) throw std::runtime_error("network error for " + url + ": " + r.error);
  if (r.status < 200 || r.status >= 300) throw std::runtime_error("HTTP " + std::to_string(r.status) + " from " + url);
  json j = json::parse(r.body, nullptr, false);
  if (j.is_discarded()) throw std::runtime_error("invalid JSON from " + url);
  return j;
}

static bool file_matches(const DlItem& it) {
  std::error_code ec;
  if (!fs::is_regular_file(it.path, ec)) return false;
  if (it.size > 0 && (int64_t)fs::file_size(it.path, ec) != it.size) return false;
  if (it.trustSize && it.size > 0) return true;
  if (!it.sha1.empty() && lower(sha1_file(it.path)) != lower(it.sha1)) return false;
  return true;
}

bool http_download(const DlItem& it, std::string* err, Progress* p) {
  if (file_matches(it)) return true;
  std::error_code ec;
  fs::create_directories(fs::path(it.path).parent_path(), ec);
  std::string last;
  for (int attempt = 0; attempt < 3; attempt++) {
    if (p && p->cancel) { if (err) *err = "cancelled"; return false; }
    // unique per attempt/thread: two downloads of the same target must never share a temp file
    fs::path tmp = it.path + "." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()) % 100000) + ".part";
    FILE* f = fopen(tmp.string().c_str(), "wb");
    if (!f) { last = "cannot write " + tmp.string(); break; }
    Easy e;
    e.common(it.url, {}, 600);
    curl_easy_setopt(e.c, CURLOPT_WRITEFUNCTION, nullptr);  // default fwrite
    curl_easy_setopt(e.c, CURLOPT_WRITEDATA, f);
    curl_easy_setopt(e.c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(e.c, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(e.c, CURLOPT_LOW_SPEED_TIME, 30L);
    CURLcode rc = curl_easy_perform(e.c);
    fclose(f);
    if (rc != CURLE_OK) {
      last = std::string(curl_easy_strerror(rc)) + " (" + it.url + ")";
      fs::remove(tmp, ec);
      if (attempt < 2) std::this_thread::sleep_for(std::chrono::milliseconds(700 << attempt));  // back off before retrying
      continue;
    }
    if (!it.sha1.empty() && lower(sha1_file(tmp)) != lower(it.sha1)) {
      last = "checksum mismatch for " + it.url;
      fs::remove(tmp, ec);
      continue;
    }
    // On Windows an antivirus scanner or another thread can hold the file for a moment: retry the rename.
    for (int r = 0; r < 12; r++) {
      fs::rename(tmp, it.path, ec);
      if (!ec) break;
      if (fs::exists(it.path) && (it.sha1.empty() || lower(sha1_file(it.path)) == lower(it.sha1))) { fs::remove(tmp, ec); ec.clear(); break; }  // someone else already put the same file there
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
    if (ec) { fs::remove(tmp, ec); last = "rename failed: " + ec.message(); break; }
    return true;
  }
  if (err) *err = last;
  return false;
}

bool download_all(const std::vector<DlItem>& items, int threads, Progress* p, std::string* err) {
  if (items.empty()) { if (p) p->frac = 1; return true; }
  // The same target can appear many times (identical assets share a hash): download each file once.
  std::vector<DlItem> unique;
  {
    std::set<std::string> seen;
    for (auto& i : items) if (seen.insert(i.path).second) unique.push_back(i);
    if (unique.size() != items.size()) return download_all(unique, threads, p, err);
  }
  threads = std::max(1, std::min(threads, 32));
  std::atomic<size_t> next{0}, done{0};
  std::atomic<bool> failed{false};
  std::mutex em;
  std::string firstErr;
  auto worker = [&]() {
    for (;;) {
      size_t i = next++;
      if (i >= items.size() || failed) return;
      std::string e;
      if (!http_download(items[i], &e, p)) {
        std::lock_guard<std::mutex> l(em);
        if (!failed) { failed = true; firstErr = e; }
        return;
      }
      size_t d = ++done;
      if (p) p->frac = (float)d / (float)items.size();
    }
  };
  std::vector<std::thread> ts;
  for (int i = 0; i < threads; i++) ts.emplace_back(worker);
  for (auto& t : ts) t.join();
  if (failed && err) *err = firstErr;
  return !failed;
}

}  // namespace ftl
