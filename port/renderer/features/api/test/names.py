"""Lists every name of NativeXRenderer that Reborn's own code uses and our API does not have (track api).

  python -I port/renderer/features/api/test/names.py [--src FOLDER]

It reads the .cpp, .h and .inc files of Reborn 0.4.8.14's bf/src (local/reborn-0814 of the main checkout, read only, or
the folder given) with comments left out, and takes from them:
- the names: native_x_renderer::X, also through an alias (namespace nxr = native_x_renderer), each compiled as a using
  declaration against our include folder, so the compiler says which are missing;
- the headers: #include <native_x_renderer/...>, each of which must be in our include folder;
- the settings: native_x_renderer*, native_ao_*, native_gi_*, read, set, declared or named in a string, each of which
  must be in ../settings.cpp or defined by Reborn itself.
What is left out on purpose is in NOT_OURS, with why. Exit code 1 when a name is missing.

It also lists the functions of the other side, by which the renderer reads what Reborn told and gives Reborn its answers
(api.h from "Feature side" on), that no file of the program names: then Reborn is told nothing, or what it says is lost.
Those known are in NOT_YET, with whose they are. That list is for reading and does not change the exit code.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
API = HERE.parent
ROOT = HERE.parents[4]
sys.path.insert(0, str(ROOT / 'scripts'))
import bflib  # noqa: E402

NOT_OURS = {
    'MacVulkanLoader': 'macOS only',
    'g_shot_sink': 'macOS only',
    'detail': 'a namespace of its hooks',
}
# Functions of the other side that the program does not name yet, or never will.
NOT_YET = {
    'set_temporal_support': 'the temporal track: which temporal upscalers run on this card, for the launcher',
    'main_camera_eye': "the event's track: the camera of the Christmas pieces in a picture with no ground (D605)",
    'take_view_events': 'nobody needs it: Reborn does not tell its views, the frame finds them by the draws',
    'repatch_reason': "nobody needs it: a word in NativeXRenderer's log",
    'game_aspect_box': 'nobody needs it: Reborn never calls SetGameAspectBox',
}
EVENT = ('boss_', 'event_snow', 'frozen_ice', 'ground_decal_set', 'note_bombers_drawn', 'present_round')
# Settings Reborn only names to drop them from an old settings file, or by their first part.
SETTINGS_NOT_OURS = re.compile(r'native_grass\w*$')
COMMENTS = re.compile(r'"(?:[^"\\\n]|\\.)*"|//[^\n]*|/\*.*?\*/', re.S)


def code(path):
    """The file with its comments blanked, its strings kept."""
    text = path.read_text(encoding='utf-8', errors='replace')
    return COMMENTS.sub(lambda m: m.group(0) if m.group(0).startswith('"') else ' ', text)


def used(src):
    names, headers, settings, defined = {}, {}, {}, set()
    files = [p for p in sorted(src.rglob('*')) if p.suffix in ('.cpp', '.h', '.inc', '.mm')]
    for path in files:
        text = code(path)
        for m in re.finditer(r'REXCVAR_DEFINE_\w+\(\s*(\w+)', text):
            defined.add(m.group(1))
        for m in re.finditer(r'#include\s*[<"](native_x_renderer/[^>"]+)[>"]', text):
            headers.setdefault(m.group(1), set()).add(path.name)
        for m in re.finditer(r'\b(native_(?:x_renderer|ao|gi|grass)\w*)\b(?!::|/|\.\w)', text):
            settings.setdefault(m.group(1), set()).add(path.name)
        spaces = ['native_x_renderer'] + re.findall(r'namespace\s+(\w+)\s*=\s*(?:::)?native_x_renderer\s*;', text)
        for space in spaces:
            for m in re.finditer(r'(?<![\w:])(?:::)?%s::(\w+)' % space, text):
                names.setdefault(m.group(1), set()).add(path.name)
    return len(files), names, headers, settings, defined


def missing_names(names):
    """The names our API does not have, by the compiler."""
    wanted = sorted(n for n in names if n not in NOT_OURS)
    lines = ['#include <native_x_renderer/native_x_renderer.h>']
    lines += ['namespace use_%d { using ::native_x_renderer::%s; }' % (i, n) for i, n in enumerate(wanted)]
    out = ROOT / 'build' / 'api_names'
    out.mkdir(parents=True, exist_ok=True)
    source = out / 'names.cpp'
    source.write_text('\n'.join(lines) + '\n', encoding='utf-8')
    cxx = shutil.which('clang++') if os.name == 'nt' else shutil.which('clang++-20') or shutil.which('clang++')
    if not cxx:
        sys.exit('names.py: clang++ not found')
    result = subprocess.run([cxx, '-std=c++20', '-fsyntax-only', '-ferror-limit=0', '-I' + str(API / 'include'),
                             str(source)], capture_output=True, text=True)
    missing = []
    for m in re.finditer(r'names\.cpp:(\d+):\d+: error: ([^\n]*)', result.stderr):
        line = int(m.group(1))
        if line < 2:
            sys.exit('names.py: our header does not compile:\n%s' % result.stderr[:2000])
        missing.append(wanted[line - 2])
    if result.returncode and not missing:
        sys.exit('names.py: the compiler failed:\n%s' % result.stderr[:2000])
    return sorted(set(missing))


def unnamed():
    """The functions of api.h's other side that no file of port/ but the interface's own and the tests' names."""
    text = (API / 'api.h').read_text(encoding='utf-8')
    text = re.sub(r'//[^\n]*', '', text[text.index('// ---- Feature side'):])
    wanted = set(re.findall(r'^(?!using|struct|constexpr|inline|class|enum|namespace)[A-Za-z_][\w:<>, *&]*?\b(\w+)'
                            r'\([^;{}]*\);', text, re.M))
    port = API.parents[2]
    said = set()
    for folder in ('app', 'reborn', 'renderer'):
        for path in (port / folder).rglob('*'):
            if path.suffix not in ('.cpp', '.h', '.inc') or 'test' in path.parts or path.parent.name == 'native_x_renderer':
                continue
            if path.parent == API and path.stem in ('api', 'settings'):
                continue
            said |= wanted & set(re.findall(r'\w+', code(path)))
    return sorted(n for n in wanted - said if not n.endswith('_for_test'))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--src', default=os.path.join(bflib.local_dir(), 'reborn-0814', 'bf', 'src'))
    args = parser.parse_args()
    src = Path(args.src)
    if not src.is_dir():
        sys.exit('names.py: no Reborn source at %s' % src)
    count, names, headers, settings, defined = used(src)
    ours = set(re.findall(r'^REXCVAR_DEFINE_\w+\((\w+)', (API / 'settings.cpp').read_text(encoding='utf-8'), re.M))
    bad = []
    for name in missing_names(names):
        bad.append('name %s (%s)' % (name, ', '.join(sorted(names[name])[:4])))
    for header in sorted(headers):
        if not (API / 'include' / header).is_file():
            bad.append('header %s (%s)' % (header, ', '.join(sorted(headers[header])[:4])))
    known = ours | defined
    for name in sorted(settings):
        if name in known or name.endswith('_') or SETTINGS_NOT_OURS.match(name):
            continue
        bad.append('setting %s (%s)' % (name, ', '.join(sorted(settings[name])[:4])))
    for line in bad:
        print('MISSING ' + line)
    left_out = sorted(n for n in names if n in NOT_OURS)
    for name in unnamed():
        why = 'the event' if name.startswith(EVENT) else NOT_YET.get(name, 'UNKNOWN: not in NOT_YET')
        print('not named by the program yet: %-26s %s' % (name, why))
    print('names.py: %d files of Reborn\'s src: %d names, %d headers, %d settings used; %d missing (left out on '
          'purpose: %s)' % (count, len(names), len(headers), len(settings), len(bad), ', '.join(left_out) or 'none'))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
