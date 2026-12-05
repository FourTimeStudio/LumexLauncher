// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Crash analyzer: reads crash reports / logs and explains the most likely cause in plain words.
#pragma once
#include "instance.hpp"
#include "util.hpp"

// Marks a string for translation without translating it here: the UI passes it through tr(). tools/extract_strings.py collects N_("...").
#define N_(s) s

namespace ftl {

struct CrashFinding {
  enum Level { Info = 0, Warning = 1, Error = 2 } level = Info;
  std::string id;      // stable key for tests and translations: "oom", "java-version", "missing-dep", ...
  std::string title;   // short English headline (translated through tr() by the UI)
  std::string detail;  // what was found in the log (mod names, versions, ...)
  std::string advice;  // what the player can do
};

// Pure and tested. `text` may be a crash report, latest.log, a JVM hs_err file or console output. Most useful findings first.
std::vector<CrashFinding> analyze_crash_text(const std::string& text);

// "class file version 65.0" -> Java 21. Returns 0 when it does not look like a class file version.
int java_for_class_version(int classFileMajor);

// Finds what to analyze for an instance: the newest crash report / JVM error file written at or after `since` (unix seconds),
// else the tail of logs/latest.log. Returns "" if nothing is there. `sourceOut` names the file that was used.
std::string gather_crash_text(const Instance& inst, int64_t since, std::string* sourceOut, fs::path* fileOut = nullptr);

// Removes things that should not be posted publicly (access tokens, the Windows/Linux user name in paths).
std::string redact_log(const std::string& text, const std::vector<std::string>& secrets);

// Uploads text to https://mclo.gs and returns the public link ("" + err on failure). Blocking.
std::string upload_log_mclogs(const std::string& text, std::string* err);

}  // namespace ftl
