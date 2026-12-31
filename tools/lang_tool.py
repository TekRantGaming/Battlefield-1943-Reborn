#!/usr/bin/env python3
"""Our menus' string table (bf/src/lang.h).

Every player-facing string of ours is written in English in bf/src inside TR("..."), TRF("...", ...) or N_("...").
The English text is the key; bf/lang/<code>.json holds each language's text for every key.

  python tools/lang_tool.py extract   list the keys (bf/lang/keys.json: key -> where it is used)
  python tools/lang_tool.py check     every key translated in fr/de/it/es/ja, the same {} fields, no stale keys
                                      (exit 1 on a problem; --stale-ok keeps keys no longer used)
  python tools/lang_tool.py gen       write bf/src/lang_strings.inc from the JSON files (what the exe holds)
  python tools/lang_tool.py todo <code>   the keys still without <code> text, as JSON (for translating)

Keys are compared as the bytes the program sees: C escapes (\\xC2\\xB7, \\", \\n) are decoded, adjacent literals joined.
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'bf', 'src')
LANG_DIR = os.path.join(ROOT, 'bf', 'lang')
OUT_INC = os.path.join(SRC, 'lang_strings.inc')
# Texts of ours outside bf/src: the menus that came with 0.4.9.
MORE = [os.path.join(ROOT, 'port', 'reborn', *p) for p in (('include', 'bf', 'reborn', 'menu'), ('include', 'bf', 'reborn'), ('src',))]
CODES = ['fr', 'de', 'it', 'es', 'ja']
MACRO = re.compile(r'\b(TRF|TR|N_)\s*\(')
FIELD = re.compile(r'\{(\d*)(:[^{}]*)?\}')


def decode_literal(body):
    """A C string literal's body (between the quotes) as the bytes the compiler makes, then as UTF-8 text."""
    out = bytearray()
    i = 0
    while i < len(body):
        c = body[i]
        if c != '\\':
            out += c.encode('utf-8')
            i += 1
            continue
        n = body[i + 1]
        if n == 'x':
            j = i + 2
            while j < len(body) and body[j] in '0123456789abcdefABCDEF':
                j += 1
            out.append(int(body[i + 2:j], 16) & 0xFF)
            i = j
            continue
        if n in '01234567':
            j = i + 1
            while j < len(body) and j < i + 4 and body[j] in '01234567':
                j += 1
            out.append(int(body[i + 1:j], 8) & 0xFF)
            i = j
            continue
        out += {'n': b'\n', 't': b'\t', 'r': b'\r', '"': b'"', "'": b"'", '\\': b'\\', '?': b'?', '0': b'\0'}.get(n, n.encode())
        i += 2
    return out.decode('utf-8')


def literals_at(text, pos):
    """The string literals (joined) starting at pos, skipping whitespace and comments; None if none is there."""
    parts = []
    i = pos
    while True:
        while i < len(text):
            if text[i].isspace():
                i += 1
            elif text.startswith('//', i):
                i = text.index('\n', i)
            elif text.startswith('/*', i):
                i = text.index('*/', i) + 2
            else:
                break
        if i < len(text) and text[i] == '"':
            j = i + 1
            while text[j] != '"':
                j += 2 if text[j] == '\\' else 1
            parts.append(decode_literal(text[i + 1:j]))
            i = j + 1
            continue
        break
    if not parts:
        return None, i
    return ''.join(parts), i


def extract():
    keys = {}
    for folder, name in [(f, n) for f in [SRC] + MORE for n in sorted(os.listdir(f))]:
        if not name.endswith(('.cpp', '.inc', '.h')) or name in ('lang_strings.inc', 'lang.h', 'lang.cpp'):
            continue
        text = open(os.path.join(folder, name), encoding='utf-8', errors='replace').read()
        for m in MACRO.finditer(text):
            # skip the macros' own definitions and comments' mentions
            line_start = text.rfind('\n', 0, m.start()) + 1
            line = text[line_start:m.start()]
            if line.lstrip().startswith(('//', '#define', '*')) or '//' in line:
                continue
            key, end = literals_at(text, m.end())
            if key is None:
                continue
            if text[end:end + 1] not in (')', ','):
                continue  # a literal followed by something else (an expression): not a key
            lineno = text.count('\n', 0, m.start()) + 1
            keys.setdefault(key, []).append(f'{name}:{lineno}')
    return keys


def fields(s):
    # The fields' format parts and count ({} and {0} alike: a translation may number them to reorder).
    s = s.replace('{{', '').replace('}}', '')
    return sorted(m.group(2) or '' for m in FIELD.finditer(s))


def load(code):
    p = os.path.join(LANG_DIR, f'{code}.json')
    if not os.path.exists(p):
        return {}
    return json.load(open(p, encoding='utf-8'))


def c_literal(s):
    """s as a C literal: UTF-8 written as it is (the file is UTF-8; Clang reads sources as UTF-8), only the quote,
    the backslash and control characters escaped (as \\x bytes, a literal closed after one that a hex digit would
    continue)."""
    out = ['"']
    prev_hex = False
    for ch in s:
        if prev_hex and ch in '0123456789abcdefABCDEF':
            out.append('" "')
        prev_hex = False
        if ch == '"':
            out.append('\\"')
        elif ch == '\\':
            out.append('\\\\')
        elif ch == '\n':
            out.append('\\n')
        elif ord(ch) < 32 or ord(ch) == 127:
            out.append(f'\\x{ord(ch):02X}')
            prev_hex = True
        else:
            out.append(ch)
    out.append('"')
    return ''.join(out)


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else 'check'
    keys = extract()
    if cmd == 'extract':
        os.makedirs(LANG_DIR, exist_ok=True)
        json.dump(keys, open(os.path.join(LANG_DIR, 'keys.json'), 'w', encoding='utf-8'), ensure_ascii=False, indent=1, sort_keys=True)
        print(f'{len(keys)} keys -> bf/lang/keys.json')
        return 0
    if cmd == 'todo':
        code = sys.argv[2]
        have = load(code)
        todo = {k: keys[k][0] for k in sorted(keys) if not have.get(k)}
        json.dump(todo, sys.stdout, ensure_ascii=False, indent=1)
        return 0
    if cmd == 'check':
        bad = 0
        stale_ok = '--stale-ok' in sys.argv
        for code in CODES:
            t = load(code)
            missing = [k for k in keys if not t.get(k)]
            wrong = [k for k in keys if t.get(k) and fields(t[k]) != fields(k)]
            stale = [k for k in t if k not in keys]
            print(f'{code}: {len(keys) - len(missing)}/{len(keys)} translated, {len(wrong)} with other {{}} fields, {len(stale)} stale')
            for k in missing[:15]:
                print(f'   missing: {k!r} ({keys[k][0]})')
            for k in wrong[:15]:
                print(f'   fields: {k!r} -> {t[k]!r}')
            for k in stale[:5]:
                print(f'   stale: {k!r}')
            bad += len(missing) + len(wrong) + (0 if stale_ok else len(stale))
        return 1 if bad else 0
    if cmd == 'gen':
        tables = {c: load(c) for c in CODES}
        lines = ['// Made by tools/lang_tool.py gen from bf/lang/<code>.json (lang.cpp includes it): never edit by hand.',
                 '// Each entry: the English text (the key, as written in TR/TRF/N_), then French, German, Italian,',
                 '// Spanish and Japanese (nullptr: not translated yet, shown in English).',
                 'const Entry kStrings[] = {']
        for k in sorted(keys):
            vals = []
            for c in CODES:
                v = tables[c].get(k)
                vals.append(c_literal(v) if v and fields(v) == fields(k) else 'nullptr')
            lines.append(f'    {{{c_literal(k)}, {{{", ".join(vals)}}}}},')
        if not keys:
            lines.append('    {"", {nullptr, nullptr, nullptr, nullptr, nullptr}},')
        lines.append('};')
        open(OUT_INC, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines) + '\n')
        print(f'{len(keys)} keys -> bf/src/lang_strings.inc')
        return 0
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main())
