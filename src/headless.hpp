// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// "lumlauncher --launch <instance>": start the game without opening the launcher window (for shortcuts).
#pragma once
#include <string>
#include <vector>
#include "util.hpp"

namespace ftl {

struct HeadlessArgs {
  bool launch = false;        // --launch was given
  std::string instance;       // instance id or exact name
  std::string account;        // optional: --account NAME
};

// Pure parser (tested). Recognises: --launch <instance>, --account <name>. --root is handled by the caller.
HeadlessArgs parse_headless_args(const std::vector<std::string>& args);

// Finds an instance by id, then by exact (case-insensitive) name. Returns "" when missing or ambiguous.
std::string find_instance_id(const std::string& idOrName);

// Runs to completion (until the game exits). Returns a process exit code. Errors are shown to the user
// (message box on Windows, stderr elsewhere) and logged to <root>/last-launch.log.
int run_headless_launch(const HeadlessArgs& a);

// Creates a desktop shortcut that launches the instance without the launcher window
// (.lnk on Windows, .desktop elsewhere). Returns the shortcut path, or "" and fills err.
std::string create_desktop_shortcut(const std::string& instanceId, const std::string& displayName, std::string* err);

}  // namespace ftl
