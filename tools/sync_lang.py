#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 FourTimeStudio
"""Keeps lang/<code>.json in step with lang/en.json.

  python3 tools/sync_lang.py            add missing keys (English text as a placeholder), drop keys the code no longer uses
  python3 tools/sync_lang.py --check    only report: untranslated counts and placeholder mistakes (exit 1 on mistakes)
  python3 tools/sync_lang.py --new xx "Language name"   start a new language file

Run tools/extract_strings.py first so lang/en.json reflects the code."""
import glob, json, os, re, sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
lang = os.path.join(root, 'lang')
PH = re.compile(r'%[0-9]*z?[sd]')

def load(p):
    return json.load(open(p, encoding='utf-8'))

def save(p, d):
    json.dump(d, open(p, 'w', encoding='utf-8'), ensure_ascii=False, indent=2)
    open(p, 'a').write('\n')

en = load(os.path.join(lang, 'en.json'))
args = sys.argv[1:]

if args[:1] == ['--new']:
    code, name = args[1], args[2]
    d = dict(en); d['@language'] = name
    save(os.path.join(lang, code + '.json'), d)
    print('created', code); sys.exit(0)

check = '--check' in args
bad = 0
for f in sorted(glob.glob(os.path.join(lang, '*.json'))):
    code = os.path.basename(f)[:-5]
    if code == 'en':
        continue
    d = load(f)
    out = {'@language': d.get('@language', code)}
    added = removed = 0
    for k, v in en.items():
        if k == '@language':
            continue
        if k in d:
            out[k] = d[k]
        else:
            out[k] = v; added += 1
    removed = len([k for k in d if k not in en])
    translated = sum(1 for k in en if k != '@language' and out.get(k) != k)
    total = len(en) - 1
    for k, v in out.items():
        if k != '@language' and sorted(PH.findall(k)) != sorted(PH.findall(v)):
            print(f'  PLACEHOLDER MISMATCH in {code}: {k!r} -> {v!r}'); bad += 1
    print(f'{code:5} {translated:4}/{total} translated  (+{added} new, -{removed} obsolete)')
    if not check:
        save(f, out)
sys.exit(1 if bad else 0)
