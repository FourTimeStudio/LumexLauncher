// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Translations. English text is the key: tr("Install") returns the translation of "Install" for the active
// language, or the English text itself when there is none. Language files are flat JSON objects
// ({"English text": "translation"}) in <exe folder>/lang/<code>.json or <data folder>/lang/<code>.json,
// which is easy to edit by hand and to review in a pull request.
#pragma once
#include "util.hpp"

namespace ftl {

struct Language { std::string code, name; };

// Looks in the given folders for <code>.json files and returns them (plus built-in English).
std::vector<Language> i18n_available(const std::vector<fs::path>& dirs);
// Loads a language ("en" or empty = English). Returns false if the file is missing/invalid (English stays active).
bool i18n_set(const std::string& code, const std::vector<fs::path>& dirs);
// Parses a language file's content into the table (pure; tested). Non-string values and empty strings are ignored.
std::map<std::string, std::string> i18n_parse(const std::string& jsonText);
// <exe folder>/lang and <data folder>/lang.
std::vector<fs::path> i18n_dirs();
// Two-letter code of the user's system language ("ru", "en", ...), "en" if unknown.
std::string system_language();
// Pure helper (tested): "ru_RU.UTF-8" / "ru-RU" / "ru" -> "ru".
std::string language_code_from_locale(const std::string& locale);
const std::string& i18n_current();

// Translates `key`. Text after "##" (ImGui widget id) is kept untouched. The returned pointer stays valid
// for the whole run, so it is safe to hand to ImGui.
const char* tr(const char* key);
// Strings whose translation differs from the English key (pure; tested). Used to hide unfinished language stubs.
size_t i18n_translated_count(const std::map<std::string, std::string>& table);

}  // namespace ftl
