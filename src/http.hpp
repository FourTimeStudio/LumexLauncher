// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// libcurl wrapper: GET/POST, verified downloads, parallel download pool.
#pragma once
#include "util.hpp"

namespace ftl {

struct HttpResp {
  long status = 0;
  std::string body;
  std::string error;  // transport error, empty if the request completed
  bool ok() const { return error.empty() && status >= 200 && status < 300; }
};
using Headers = std::vector<std::string>;  // "Name: value"

HttpResp http_get(const std::string& url, const Headers& h = {}, int timeoutSec = 30);
HttpResp http_post(const std::string& url, const std::string& body, const std::string& contentType,
                   const Headers& h = {}, int timeoutSec = 30);
HttpResp http_delete(const std::string& url, const Headers& h = {}, int timeoutSec = 30);
HttpResp http_post_json(const std::string& url, const json& body, const Headers& h = {});
HttpResp http_post_form(const std::string& url, const std::map<std::string, std::string>& form);
// GET + JSON parse. Throws std::runtime_error with a readable message on failure.
json http_get_json(const std::string& url, const Headers& h = {});

struct DlItem {
  std::string url, path, sha1;
  int64_t size = 0;
  bool trustSize = false;  // existing file with identical size counts as valid (fast path for assets)
};
// Downloads one file (skips if already present with matching sha1/size). Returns false + err on failure.
bool http_download(const DlItem& it, std::string* err = nullptr, Progress* p = nullptr);
// Parallel downloads; progress.frac goes 0..1. Returns false if any failed (err has first error).
bool download_all(const std::vector<DlItem>& items, int threads, Progress* p, std::string* err);

const char* user_agent();

}  // namespace ftl
