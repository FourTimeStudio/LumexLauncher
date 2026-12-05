# Translating Lumex Launcher

Strings live in `lang/en.json` (English text is the key) and `lang/<code>.json` (translations). The files are flat JSON.
A language appears in Settings > Language once at least a tenth of its strings differ from English, so empty stubs stay hidden.

## Add or improve a language

1. `python3 tools/sync_lang.py --new de "Deutsch"` creates `lang/de.json` with every key (English text as a placeholder).
2. Replace the values with your translation. `@language` is the name shown in the language list, written in that language.
3. `python3 tools/sync_lang.py --check` lists how much is translated and catches broken placeholders (`%s`, `%d`, `%zu`).
4. Open a pull request. Untranslated strings fall back to English, so a partial translation is fine.

Keep placeholders and their count unchanged (their order may change if the language needs it).
Users can also drop their own `<code>.json` into `<data folder>/lang/`.

## For developers

* Wrap visible text in `tr("...")` (or `trs("... %s ...", arg)` for text with arguments).
* After changing strings: `python3 tools/extract_strings.py` refreshes `lang/en.json`, then `python3 tools/sync_lang.py` adds the new keys to every language file and removes the ones no longer used.
