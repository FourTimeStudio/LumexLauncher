// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Self-update from GitHub Releases: check the latest release, download the archive for this OS,
// verify it, swap the files in the install folder and restart.
#pragma once
#include "util.hpp"

namespace ftl {

constexpr const char* kUpdateRepo = "FourTimeStudio/LumexLauncher";

struct UpdateInfo {
  bool available = false;     // a newer release with a package for this OS exists
  std::string version;        // "0.2.0" (no leading v)
  std::string tag;            // "v0.2.0"
  std::string notes;          // release notes (markdown, as written on GitHub)
  std::string pageUrl;        // release page
  std::string assetName, assetUrl, sha256;  // package for this OS; sha256 may be empty
  int64_t assetSize = 0;
};

// "v1.2.3" / "1.2" / "1.2.3-beta.1" -> numbers. False if it does not look like a version.
// `pre` is set for a pre-release suffix ("-beta"), which sorts below the plain release.
bool parse_version(const std::string& s, std::vector<int>& out, bool* pre = nullptr);
int compare_versions(const std::string& a, const std::string& b);   // <0, 0, >0

// Package name expected in the release for this OS ("lumex-windows-x64.zip", "lumex-linux-x86_64.tar.gz", ...).
// When running as an AppImage: "Lumex-Launcher-x86_64.AppImage" (or aarch64).
std::string update_asset_name();
// Pure: reads the GitHub "latest release" JSON. Returns false if it is malformed.
bool parse_release(const json& rel, const std::string& current, UpdateInfo& out);
// Network: asks GitHub. False + err on failure; info.available says whether to offer an update.
bool check_for_update(UpdateInfo& info, std::string* err);

std::string sha256_hex(const std::string& data);
std::string sha256_file(const fs::path& p);   // "" on error

// Downloads and verifies the package into <paths().root>/updates. Returns the file.
bool download_update(const UpdateInfo& info, fs::path& file, Progress* p, std::string* err);
// Extracts the package and returns the folder that contains `exeName` (the new program files).
bool stage_update(const fs::path& archive, const std::string& exeName, fs::path& stagedRoot, std::string* err);
// Copies the staged files over `installDir`. A file that is in use is renamed to "<name>.old" first
// (works for a running .exe on Windows too). On failure everything touched is put back.
bool apply_update(const fs::path& stagedRoot, const fs::path& installDir, std::string* err);
void cleanup_old_files(const fs::path& installDir);   // removes "*.old" left by an earlier update

// Linux AppImage: the path of the .AppImage file we run from ($APPIMAGE), or empty. The program itself lives inside a
// read-only mount, so an update replaces this one file instead of the install folder.
fs::path appimage_path();
// Replaces `appimage` with the downloaded `newFile` (old one kept as "<name>.old" until the next start; rolled back on error).
bool apply_appimage_update(const fs::path& newFile, const fs::path& appimage, std::string* err);

fs::path self_exe();
bool dir_writable(const fs::path& dir);
bool relaunch_self(const std::vector<std::string>& args);   // starts a detached copy; caller then exits

}  // namespace ftl
