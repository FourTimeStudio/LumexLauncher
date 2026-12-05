#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 FourTimeStudio
"""Collects every tr("...") key from src/*.cpp into lang/en.json (the English source file).
Keys keep their order of first appearance; existing translations in other lang/*.json files are not touched."""
import glob, json, re, os
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
keys = {}
for f in sorted(glob.glob(os.path.join(root, 'src', '*.cpp'))):
    for m in re.finditer(r'(?<![\w])(?:trs?|N_)\("((?:[^"\\\n]|\\.)*)"[,)]', open(f, encoding='utf-8').read()):
        s = json.loads('"' + m.group(1) + '"')
        k = s.split('##')[0]
        if re.search(r'[A-Za-z]{2}', k): keys.setdefault(k, None)
out = {"@language": "English"}
out.update({k: k for k in keys})
json.dump(out, open(os.path.join(root, 'lang', 'en.json'), 'w', encoding='utf-8'), ensure_ascii=False, indent=2)
print(len(keys), 'strings')
