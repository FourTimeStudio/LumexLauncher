// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Minimal archive readers built on zlib: .zip / .jar and .tar.gz
#pragma once
#include "util.hpp"

namespace ftl {

// Extracts a zip. `skipPrefixes` entries starting with any of them are skipped (e.g. "META-INF/").
// Protects against path traversal. Returns false + err on failure.
bool unzip(const fs::path& zip, const fs::path& dest, std::string* err,
           const std::vector<std::string>& skipPrefixes = {});
bool untargz(const fs::path& tgz, const fs::path& dest, std::string* err);
// Reads a single file from a zip into memory (e.g. fabric.mod.json from a jar).
bool zip_read_entry(const fs::path& zip, const std::string& name, std::string& out);

// Writes a zip (deflate). Entries are either in-memory data or a file on disk (read whole; no zip64).
struct ZipItem {
  std::string name;   // path inside the zip, '/' separators
  std::string data;   // used when file is empty
  fs::path file;
};
bool zip_create(const fs::path& zip, const std::vector<ZipItem>& items, std::string* err);

}  // namespace ftl
