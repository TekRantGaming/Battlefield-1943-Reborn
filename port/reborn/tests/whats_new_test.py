"""The tests of the notes for "What's new" (port/reborn/build/whats_new.py), read by Reborn's own src/changelog.cpp.

  python -I port/reborn/tests/whats_new_test.py

All notes and numbers here are made up. No game is started.
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), 'build'))
import reborn_build as build  # noqa: E402
import whats_new  # noqa: E402

OUT = os.path.join(build.OUT, 'tests')
MADE_UP = '''# A head that no player sees

## 9.8.7.7 (3 March 2031): not out yet

- **Later.** Not in 9.8.7.6.

## 9.8.7.6 (2 March 2031): a made up version

A paragraph that goes on
in its second line.

**New**
- **Bold words:** and the rest, which goes on
  in the next line.
- No bold words here, caf\u00e9.

## 9.8.7.5 (28 February 2031): the one before

**Fixed**
- **A thing.**
'''
# What the box asks for after an update from 0.4.8.14, one line for each thing it draws.
SHOWN = '''9.8.7.6|2 March 2031|a made up version
text||A paragraph that goes on in its second line.
head||New
bullet|Bold words:|and the rest, which goes on in the next line.
bullet||No bold words here, caf\u00e9.
9.8.7.5|28 February 2031|the one before
head||Fixed
bullet|A thing.|
'''
MAIN = r'''
#include <cstdio>
#include <cstring>
#include "changelog.h"
#include "update.h"
namespace bf1943::update {
bool IsNewerVersion(const std::string& a, const std::string& b) {
  int x[4] = {}, y[4] = {};
  std::sscanf(a.c_str(), "%d.%d.%d.%d", x, x + 1, x + 2, x + 3);
  std::sscanf(b.c_str(), "%d.%d.%d.%d", y, y + 1, y + 2, y + 3);
  for (int i = 0; i < 4; ++i) if (x[i] != y[i]) return x[i] > y[i];
  return false;
}
}
int main(int, char** argv) {
  static const char* const kinds[] = {"head", "bullet", "text"};
  for (const auto* e : bf1943::ChangelogSince(argv[1], argv[2])) {
    std::printf("%s|%s|%s\n", e->version.c_str(), e->date.c_str(), e->title.c_str());
    for (const auto& l : bf1943::ChangelogLines(e->body)) std::printf("%s|%s|%s\n", kinds[l.kind], l.lead.c_str(), l.text.c_str());
  }
  std::printf("%zu versions\n", bf1943::Changelog().size());
}
'''
failed = done = 0


def check(what, good):
    global failed, done
    done += 1
    failed += not good
    print('%-7s%s' % ('ok' if good else 'FAILED', what))


def refused(what, ours, words, version='9.8.7.6'):
    try:
        whats_new.together(ours, REBORNS, version)
    except SystemExit as why:
        return check('refused: ' + what, words in str(why))
    check('refused: ' + what, False)


def program(name, text):
    """Reborn's reader with a text, made as the build makes it."""
    folder = os.path.join(OUT, 'whats_new')
    os.makedirs(folder, exist_ok=True)
    build.text_file(folder, 'changelog_text.cpp', 'kChangelogText', 'BFCHANGELOG', text)
    with open(os.path.join(folder, 'main.cpp'), 'w', encoding='utf-8') as out:
        out.write(MAIN)
    source = os.path.join(build.REBORN, 'src')
    target = os.path.join(folder, name + '.exe')
    subprocess.run([build.runtime_build.tool('clang++'), '-std=c++20', '-w', '-I' + source, os.path.join(folder, 'main.cpp'),
                    os.path.join(folder, 'changelog_text.cpp'), os.path.join(source, 'changelog.cpp'), '-o', target], check=True)
    return target


def shown(target, before, now):
    return subprocess.run([target, before, now], capture_output=True, check=True).stdout.decode('utf-8').replace('\r\n', '\n')


with open(os.path.join(build.REBORN, 'CHANGELOG.md'), encoding='utf-8') as inp:
    REBORNS = inp.read()
if os.path.exists(whats_new.OURS):  # the public project has our notes in bf/CHANGELOG.md
    with open(whats_new.OURS, encoding='utf-8') as inp:
        whats_new.entries(inp.read())
    check('our own file is in order', True)
for what, version in (("the build for the work, with Reborn's number", build.RELEASE), ('a number without notes', '9.8.7'),
                      ('a longer number', '9.8.7.61'), ('another one', '9.8.6.6')):
    check("Reborn's text alone: " + what, whats_new.together(MADE_UP, REBORNS, version) == REBORNS)
check("Reborn's text alone: no notes of ours at all", whats_new.together('', REBORNS, '9.8.7.6') == REBORNS)
text = whats_new.together(MADE_UP, REBORNS, '9.8.7.6')
check("ours stand in front, and nothing of Reborn's is lost", text.endswith(REBORNS[REBORNS.index('## '):]) and
      text.startswith(REBORNS[:REBORNS.index('## ')]) and '9.8.7.7' not in text and 'no player sees' not in text)
head = '## 9.8.7.6 (2 March 2031): made up\n'
refused('a day that is not one', '## 9.8.7.6 (day to come): made up\n- A.\n', 'is not a heading')
refused('no title', '## 9.8.7.6 (2 March 2031)\n- A.\n', 'is not a heading')
refused('no notes', head + '\n', 'has no notes')
refused('the older version first', '## 9.8.7.5 (1 March 2031): made up\n- A.\n' + head + '- B.\n', 'comes first')
refused('one version twice', (head + '- A.\n') * 2, 'comes first')
refused("a number that Reborn's notes have passed", head + '- A.\n## 0.4.8.14 (2 March 2026): made up\n- B.\n', 'is not above')

os.makedirs(OUT, exist_ok=True)
with_ours, without = program('with_ours', text), program('without', REBORNS)
out = shown(with_ours, '0.4.8.14', '9.8.7.6')
check("Reborn's reader shows both versions of ours after an update from 0.4.8.14", out.startswith(SHOWN) and out.count('\n') == SHOWN.count('\n') + 1)
check('and only the newest when the version before is not known', shown(with_ours, '', '9.8.7.6').startswith(SHOWN[:SHOWN.index('9.8.7.5')] + str(REBORNS.count('\n## ') + 2)))
check('without notes of ours it has nothing to show', shown(without, '0.4.8.14', '9.8.7.6') == '%d versions\n' % REBORNS.count('\n## '))
with open(with_ours, 'rb') as a, open(without, 'rb') as b:
    one, other = a.read(), b.read()
check('the finished program is seen to have notes for its number', whats_new.in_program(one, '9.8.7.6') and whats_new.in_program(other, '0.4.8.14'))
check('and one without is seen too', not whats_new.in_program(other, '9.8.7.6') and not whats_new.in_program(one, '9.8.7.7'))
print('%d checks, %d failed' % (done, failed))
sys.exit(1 if failed else 0)
