// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Background loading of small icons (mod icons from Modrinth/CurseForge URLs, or from inside a mod .jar).
// Network, disk and decoding happen on worker threads; the UI thread only uploads finished pixels.
#pragma once
#include "image.hpp"

namespace ftl {

constexpr int kIconPx = 64;
constexpr int kThumbPx = 192;   // screenshots

class IconCache {
 public:
  struct Ready {
    std::string key;
    Image img;     // kIconPx x kIconPx when ok
    bool ok = false;
    int srcW = 0, srcH = 0;   // original size (for letterbox-aware drawing)
  };
  static IconCache& get();

  // Idempotent: a key is fetched at most once per session (failures are remembered, not retried).
  // Returns the key to look the texture up with.
  std::string request_url(const std::string& url);
  std::string request_jar(const fs::path& jar);
  std::string request_file(const fs::path& image);   // screenshot thumbnail (kThumbPx)
  // UI thread: finished icons since the last call (at most `max`).
  std::vector<Ready> take_ready(size_t max = 8);
  size_t pending() const;
  void shutdown();

  // Pure helper (unit-tested): the icon entry name a mod jar declares, or "" if none.
  static std::string jar_icon_entry(const fs::path& jar);

 private:
  IconCache();
  ~IconCache();
  struct Impl;
  Impl* d_;
};

}  // namespace ftl
