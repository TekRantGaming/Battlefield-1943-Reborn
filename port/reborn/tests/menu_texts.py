"""Whether each text that we add to Reborn's menus, by a patch or in a page of our own (include/bf/reborn/menu), has its
translations. They stand in Reborn's own lang_strings.inc, put there by a patch.

  python -I port/reborn/tests/menu_texts.py

The English text is the key, so it has to be the same letter for letter. A text without a translation shows in English in
the middle of a menu in another language, and fails here. So does a translation with other {} fields than the English.
"""
import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
LAYER = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(LAYER, 'build'))
import reborn_build as build  # noqa: E402

LITERALS = r'((?:"(?:[^"\\]|\\.)*"\s*)+)'
MARK = re.compile(r'\b(?:TRF?|N_)\(\s*' + LITERALS)
ONE = re.compile(r'"((?:[^"\\]|\\.)*)"')
FIELD = re.compile(r'\{[^{}]*\}')


def words(literals):
    """The text of C++ literals that stand one behind the other, with its escapes read."""
    raw = b''
    for part in ONE.findall(literals):
        at = 0
        for escape in re.finditer(r'\\(x[0-9A-Fa-f]{2}|.)', part):
            raw += part[at:escape.start()].encode('utf-8')
            name = escape.group(1)
            raw += bytes([int(name[1:], 16)]) if len(name) > 1 else {'n': b'\n', 't': b'\t'}.get(name, name.encode('utf-8'))
            at = escape.end()
        raw += part[at:].encode('utf-8')
    return raw.decode('utf-8')


def entries(path):
    """English text -> its translations, of a file that lang_tool.py made or of ours."""
    with open(path, encoding='utf-8') as inp:
        return entries_in(inp.read())


def entries_in(text):
    text = re.sub(r'^\s*//.*$', '', text, flags=re.M)
    found = {}
    for entry in re.finditer(r'\{\s*' + LITERALS + r',\s*\{((?:' + LITERALS + r'|nullptr|,|\s)*)\}\s*\}', text):
        others = [None if one == 'nullptr' else words(one)
                  for one in re.findall(r'nullptr|' + LITERALS.replace('((?:', '(?:(?:', 1), entry.group(2))]
        found[words(entry.group(1))] = others
    return found


def added():
    """English text -> the patch or the page that adds it, and the entries that patches add to Reborn's own file of translations."""
    found, translated = {}, {}
    for path in sorted(glob.glob(os.path.join(LAYER, 'patches', '*.patch'))):
        with open(path, encoding='utf-8', newline='') as inp:
            lines = [line[1:] for line in inp.read().split('\n') if line.startswith('+') and not line.startswith('+++')]
        for literals in MARK.findall('\n'.join(lines)):
            found.setdefault(words(literals), os.path.basename(path))
        translated.update(entries_in('\n'.join(line for line in lines if re.match(r'\s*\{"', line))))
    pages = glob.glob(os.path.join(LAYER, 'include', 'bf', 'reborn', 'menu', '*.inc'))
    pages += glob.glob(os.path.join(LAYER, 'include', 'bf', 'reborn', 'game', 'rush_*.inc'))  # the mode Rush, on the picture
    for path in sorted(pages):
        if path.endswith('_words.inc'):  # translations of ours in a file of their own, which lang_strings.inc reads
            translated.update(entries(path))
            continue
        with open(path, encoding='utf-8') as inp:
            for literals in MARK.findall(inp.read()):
                found.setdefault(words(literals), os.path.basename(path))
    return found, translated


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    theirs = entries(os.path.join(build.REBORN, 'src', 'lang_strings.inc'))
    texts, ours = added()
    failed = 0
    if len(theirs) < 1000 or not ours:
        print('FAILED: %d translated texts of Reborn and %d of ours were read' % (len(theirs), len(ours)))
        failed += 1
    for english, others in ours.items():
        if len(others) != 5:
            print('FAILED: %d languages, not 5: %s' % (len(others), english[:90]))
            failed += 1
        for other in others:
            if other and sorted(FIELD.findall(other)) != sorted(FIELD.findall(english)):
                print('FAILED: other fields than in English: %s' % other[:90])
                failed += 1
    new = {english: patch for english, patch in texts.items() if english and english not in theirs}
    for english, patch in new.items():
        if english not in ours:
            print('FAILED: only in English (%s): %s' % (patch, english[:90]))
            failed += 1
    print('%d texts of ours in the menus, %d failed' % (len(new), failed))
    return failed != 0


if __name__ == '__main__':
    sys.exit(main())
