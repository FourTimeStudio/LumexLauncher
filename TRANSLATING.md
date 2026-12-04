# Translating system for Lumex Launcher
This doc for who wants to fork and do the same with translations

Strings live in `lang/en.json` (source, English text is the key) and `lang/<code>.json` (translations).
The files are flat JSON, which Crowdin reads directly; `crowdin.yml` is already configured.

* `@language` is the name shown in Settings > Language (translate it, e.g. "Русский").
* Keep placeholders (`%s`, `%d`, `%zu`) and their order count; keep text after `##` unchanged (none appears in keys).
* After adding `tr("...")` calls in the code, run `python3 tools/extract_strings.py` to refresh `lang/en.json`, then push it to Crowdin.
* Users can also drop their own `<code>.json` into `<data folder>/lang/`.
* Untranslated keys fall back to English, so a partial translation is fine.

Crowdin setup: create a project with source language English, connect this repository (or upload `lang/en.json`), and set
`CROWDIN_PROJECT_ID` / `CROWDIN_PERSONAL_TOKEN` for the CLI (`crowdin upload sources`, `crowdin download`).
