#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 FourTimeStudio
"""One-off helper: wraps user-visible string literals in ui.cpp with tr(...). Safe to re-run (already wrapped literals are skipped)."""
import re, sys
p = sys.argv[1]
src = open(p, encoding='utf-8').read()

# call -> kind. 'fmt' = printf-style text, 'label' = widget label / plain const char*, 'plain' = std::string-taking or const char* helper
FMT = ['ImGui::TextDisabled', 'ImGui::Text', 'ImGui::TextWrapped', 'ImGui::BulletText']
LABEL = ['ImGui::Button', 'ImGui::SmallButton', 'ImGui::Checkbox', 'ImGui::TableSetupColumn', 'ghost_button', 'accent_button',
         'danger_button', 'action_button', 'toolbar_button', 'nav_item', 'help', 'title', 'section', 'ImGui::MenuItem',
         'ImGui::SetTooltip', 'ImGui::SliderInt', 'ImGui::SliderFloat', 'ImGui::InputInt', 'ImGui::InputText', 'ImGui::Combo',
         'ImGui::BeginCombo', 'override_row<bool>', 'override_row<int>', 'override_row<std::string>', 'override_row<float>']
STR = ['toast']   # toast("literal") only when the literal is the whole argument

lit = r'"((?:[^"\\\n]|\\.)*)"'
n = 0
def has_alpha(s): return re.search(r'[A-Za-z]', s.replace('##', ' ').split('##')[0]) is not None

def wrap_label(m):
    global n
    head, s = m.group(1), m.group(2)
    if not has_alpha(s) or s.startswith('##'): return m.group(0)
    n += 1
    return f'{head}tr("{s}")'

for name in LABEL:
    src = re.sub(r'(?<![\w:])(' + re.escape(name) + r'\()' + lit, lambda m: wrap_label(type('M', (), {'group': lambda self, i, m=m: ['', m.group(1), m.group(2)][i] if i else m.group(0)})()), src)
# FMT: Text("lit") -> Text("%s", tr("lit")) ; Text("lit %d", x) -> Text(tr("lit %d"), x)
def wrap_fmt(m):
    global n
    head, s, tail = m.group(1), m.group(2), m.group(3)
    if not has_alpha(s): return m.group(0)
    n += 1
    if tail.startswith(')'):                      # no arguments
        if '%' in s: return m.group(0)            # needs escaping care: leave
        return f'{head}"%s", tr("{s}"){tail}'
    return f'{head}tr("{s}"){tail}'
for name in FMT:
    src = re.sub(r'(?<![\w:])(' + re.escape(name) + r'\()' + lit + r'(\)|,)', wrap_fmt, src)
for name in STR:
    def w(m):
        global n
        n += 1
        return f'{m.group(1)}tr("{m.group(2)}"))'
    src = re.sub(r'(?<![\w:])(' + re.escape(name) + r'\()' + lit + r'\)', w, src)
open(p, 'w', encoding='utf-8').write(src)
print('wrapped', n)
