// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Automatic Java runtime management (Eclipse Temurin JRE via the Adoptium API).
#pragma once
#include "util.hpp"

namespace ftl {

// Path to bin/java inside a managed runtime, or empty if not installed.
fs::path managed_java(int major);
// Downloads + extracts the JRE if needed. Throws std::runtime_error on failure.
fs::path ensure_java(int major, Progress* p);
// Adoptium download URL for this platform.
std::string adoptium_url(int major);
// Runs "java -version" and returns the major version (8, 17, 21...), or 0 if it can't be determined.
int detect_java_major(const fs::path& javaExe);
// Major version from `java -version` output (pure; tested): "1.8.0_392" -> 8, "17.0.9" -> 17, "21" -> 21; 0 if unknown.
int parse_java_major(const std::string& versionOutput);
struct JavaInstall { fs::path exe; int major = 0; std::string source; };
// Looks for installed Javas (JAVA_HOME, PATH, common vendor folders, launcher-managed runtimes). Runs `java -version`, so call off the UI thread.
std::vector<JavaInstall> find_installed_javas();
// Physical RAM in MB, 0 if unknown; and a sensible default max heap for it (25% of RAM, clamped to 2..8 GB).
int system_ram_mb();
int suggested_max_mem_mb(int ramMB);
// Which Java a Minecraft version wants (from version json "javaVersion").
int required_java_major(const json& versionJson);

}  // namespace ftl
