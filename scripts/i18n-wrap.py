#!/usr/bin/env python3
"""One-off helper for localizing the apps: wraps the user-visible string literals in UI calls with TR().

scripts/i18n-wrap.py FILE...   (rewrites in place; prints what it wrapped per call name)

Inside the arguments of the calls listed below, every string literal with words in it is wrapped
(adjacent literals as one), ternary branches too. Left alone: literals already in TR/TRC/TRN, ImGui IDs
("##..."), format-only literals ("%s", "%d / %d"), raw strings (JSON commands), URLs and paths.
What it can't see (text built with snprintf, std::string pieces before the call) is done by hand; the
pseudo-language (OPENHOUSE_LANGUAGE=qps) shows what's left."""
import re
import sys
from collections import Counter

CALLS = [
    # ImGui
    'ImGui::Text', 'ImGui::TextUnformatted', 'ImGui::TextDisabled', 'ImGui::TextWrapped', 'ImGui::TextColored',
    'ImGui::BulletText', 'ImGui::LabelText', 'ImGui::Button', 'ImGui::SmallButton', 'ImGui::Checkbox',
    'ImGui::RadioButton', 'ImGui::SeparatorText', 'ImGui::Selectable', 'ImGui::MenuItem', 'ImGui::BeginMenu',
    'ImGui::CollapsingHeader', 'ImGui::TreeNode', 'ImGui::BeginCombo', 'ImGui::SliderInt', 'ImGui::SliderFloat',
    'ImGui::SetTooltip', 'ImGui::TableSetupColumn', 'ImGui::OpenPopup', 'ImGui::BeginPopupModal',
    'ImGui::BeginTabItem', 'ImGui::CalcTextSize', 'ImGui::InputText', 'ImGui::InputInt',
    # the apps' own helpers
    'BigButton', 'TintButton', 'Title', 'Row', 'Confirm', 'Tip', 'Toast', 'Section', 'Wrapped', 'Warning', 'Note',
    'Prompt', 'Fail', 'j.Fail', 'j.Status', 'InfoHover', 'Tile', 'Step', 'Notify', 'alerts_.push_back',
    'Report', 'Tiles',
]

CALL_RE = re.compile(r'(?<![\w.:>])(' + '|'.join(re.escape(c) for c in sorted(CALLS, key=len, reverse=True)) + r')\s*\(')
FMT_RE = re.compile(r'%[-+ #0-9.*]*(?:hh|h|ll|l|z|j|t|L)?[diouxXeEfgGcsp%]')


def literal_end(s, i):
    """s[i] == '"': index after the closing quote."""
    i += 1
    while i < len(s):
        if s[i] == '\\':
            i += 2
            continue
        if s[i] == '"':
            return i + 1
        i += 1
    return i


def wants(text):
    """The literal's content (between quotes, adjacent pieces joined) is user text."""
    if text.startswith('##') or not text.strip():
        return False
    if re.match(r'^[a-z]+://', text) or text.startswith('/') or text.startswith('\\\\'):
        return False
    words = FMT_RE.sub('', text.split('##')[0])
    return re.search(r'[A-Za-z]{2,}', words) is not None


def rewrite_args(s, a, b, counter, name, wrap='TR'):
    """Wraps literals in s[a:b]; returns the new text of that span."""
    out, i = [], a
    while i < b:
        c = s[i]
        if c == '/' and s.startswith('//', i):  # a comment inside the call
            j = s.find('\n', i)
            j = b if j < 0 or j > b else j
            out.append(s[i:j]); i = j; continue
        if c == '/' and s.startswith('/*', i):
            j = s.find('*/', i) + 2
            out.append(s[i:j]); i = j; continue
        if c == "'":
            j = i + 1
            while j < b and s[j] != "'":
                j += 2 if s[j] == '\\' else 1
            out.append(s[i:j + 1]); i = j + 1; continue
        if c == 'R' and s.startswith('R"', i):  # raw string: left alone
            m = re.match(r'R"([^(]*)\(', s[i:])
            end = s.find(')' + m.group(1) + '"', i) + len(m.group(1)) + 2
            out.append(s[i:end]); i = end; continue
        if c == '"':
            # adjacent literals ("a" "b") as one
            j = literal_end(s, i)
            pieces = [s[i:j]]
            k = j
            while True:
                m = re.match(r'\s*"', s[k:b])
                if not m:
                    break
                start = k + m.end() - 1
                k = literal_end(s, start)
                pieces.append(s[start:k])
            span = s[i:k]
            prev = ''.join(out).rstrip()
            already = re.search(r'\b(TR|TRC|TRN|Tr|TrC|TrN|NOTR)\s*\($', prev) or re.search(r'\b(TRC|TRN)\s*\([^()]*,\s*$', prev)
            content = ''.join(p[1:-1] for p in pieces)
            if not already and wants(content):
                out.append(wrap + '(' + span + ')')
                counter[name] += 1
            else:
                out.append(span)
            i = k
            continue
        out.append(c)
        i += 1
    return ''.join(out)


def matching_paren(s, i):
    """s[i] == '(': index of its ')'."""
    depth = 0
    while i < len(s):
        c = s[i]
        if c == '"':
            i = literal_end(s, i); continue
        if c == 'R' and s.startswith('R"', i):
            m = re.match(r'R"([^(]*)\(', s[i:])
            i = s.find(')' + m.group(1) + '"', i) + len(m.group(1)) + 2; continue
        if c == "'":
            j = i + 1
            while s[j] != "'":
                j += 2 if s[j] == '\\' else 1
            i = j + 1; continue
        if s.startswith('//', i):
            i = s.find('\n', i); continue
        if c == '(':
            depth += 1
        elif c == ')':
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def process(path, check=False, wrap='TR'):
    s = open(path, encoding='utf-8').read()
    counter = Counter()
    out, pos = [], 0
    for m in CALL_RE.finditer(s):
        if m.start() < pos:
            continue
        # not a definition ("void Title(const char*") and not in a comment line
        line_start = s.rfind('\n', 0, m.start()) + 1
        line = s[line_start:m.start()]
        if '//' in line or re.search(r'\b(void|bool|int|static|inline|auto|std::string|float)\s+$', line):
            continue
        open_i = m.end() - 1
        close_i = matching_paren(s, open_i)
        if close_i < 0:
            continue
        out.append(s[pos:open_i + 1])
        out.append(rewrite_args(s, open_i + 1, close_i, counter, m.group(1), wrap))
        pos = close_i
    out.append(s[pos:])
    new = ''.join(out)
    if check:
        if new != s:
            for k, v in counter.items():
                print(f'{path}: {v} untranslated string(s) in {k}()')
        return new == s
    if new != s:
        if '"common/i18n.hpp"' not in new:
            # after the first #include (later ones can be inside platform blocks)
            inc = re.search(r'^#include .*$', new, re.M)
            at = inc.end() if inc else 0
            new = new[:at] + '\n#include "common/i18n.hpp"' + new[at:]
        open(path, 'w', encoding='utf-8').write(new)
    print(f'{path}: {sum(counter.values())} wrapped', dict(counter.most_common(12)))


UI = ['apps/openhouse-overlay/ui.cpp', 'apps/openhouse-installer/ui.cpp', 'apps/openhouse-updater/ui.cpp',
      'apps/doorman-dongle-manager/ui.cpp']
if sys.argv[1:2] == ['--check']:
    # CI: every UI call's text goes through TR() (logs and the Debug page are English on purpose)
    sys.exit(0 if all([process(p, True) for p in UI]) else 1)
if sys.argv[1:2] == ['--notr']:   # marks what's left as English on purpose
    for p in sys.argv[2:]:
        process(p, wrap='NOTR')
    sys.exit(0)
for p in sys.argv[1:]:
    process(p)
