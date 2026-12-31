"""Build Reborn's own source on our layer, with no ReXGlue header (task T-0100; Reborn 0.4.8.14 since
24 December 2026).

  python -I port/reborn/build/reborn_build.py compile [--variant release|dev|all] [--jobs N] [--only NAME ...]
  python -I port/reborn/build/reborn_build.py weathersphere-for-linux [--rust-std FOLDER]        # on Windows

port/app/build/app_build.py links the program: these objects, the game code on our runtime and the host.

The renderer's interface (native_x_renderer::X in Reborn's code) is our own, port/renderer/features/api: its include
folder is where NativeXRenderer's was, and its three files are compiled here with the layer's. No header or source of
NativeXRenderer is read. A file that reads one fails the build, as one that reads ReXGlue does.

compile takes the private copy of Reborn that source_pin.txt names (0.4.8.14: local/reborn-0814 of the main checkout, read
only), checks that it is the one the patches were made for, copies its src to build/reborn/, applies port/reborn/patches
and compiles each file and each file of the layer. The files every object read are checked: one
of ReXGlue fails the build. The variants: release is the players' build, dev is the developers' (BF_DEV_TOOLS), both
with Night Ops, which Reborn's CMakeLists.txt has on since 0.4.8. all adds each optional part (BF_SCOPE_PIP).

Reborn's src/compat files give SDK 0.10 names on top of SDK 0.12. port/reborn/src/compat_files.tsv says for each
one whether our own code answers its names (answered: the file is left out of the build) or the file builds on our
layer (built). A compat .cpp of Reborn's list with no row, or with another choice, fails the build with its name
(task T-0260). The table also names the other files of Reborn whose work the program's own code does.

Every file of the stage (build/reborn/<os>/stage) is Reborn's code, never ReXGlue's, though src/compat has a rex
folder: the stage holds only Reborn's src with our patches, Reborn's miniz and files this script writes. A file of
SDK 0.12 that one of them reads is outside the stage and is still found by its path.

prepare writes three headers into stage/include, which is on the include path before our layer and the runtime
(task T-0262). weathersphere_notice.h is WeatherSphere's NOTICE as its own build writes it. Reborn names the game's function table as SDK 0.12 does: the letter k, then the name of the
table the recompiler generates. stage/include/rex/ppc/recompiled_code.h declares PPCImageConfig and gives that name
as a constant initialized reference to PPCImageConfig.func_mappings. stage/include/rex/ppc/func.h includes the
runtime's rex/ppc/func.h by its path, then that header, since crash_report.cpp reaches the name through rex/ppc/func.h.
The name is read from the recompiler's generated headers (table_name), never written here: the game file check
(scripts/ci/check_game_files.py) refuses the generated table's name in any committed file. The stage is under the
ignored build folder, beside the recompiler's output that already holds the name, so neither header is committed.

Where the link's libraries come from (task T-0265). None is ReXGlue's code. Each has its own licence.
- SDL 3 and FFmpeg's sound decoders (LGPL 2.1): libraries of their own beside the program, built here from their sources
  in port/third_party (sdl_build.py, ffmpeg_build.py).
- Dear ImGui and xxHash: compiled with the program from port/third_party.
- Recast and Detour (recastnavigation, zlib licence) with the stage's src/bot_nav.cpp: Reborn's static library
  bf_recast, compiled here once from local/reborn-0814/bf/third_party/recastnavigation, on Windows and Linux.
- WeatherSphere (Bryan J. Amrein, MIT or Apache 2.0; its NOTICE goes with every copy, the program's folder included): its
  C++ face cpp/port is compiled with Reborn's code, and its Rust core is the static library that cargo builds from
  crates/weathersphere-ffi, into our build folder with the crates already on the PC (cargo's --offline), or the one
  Reborn's own private build made. A Linux without cargo takes the one that weathersphere-for-linux made on Windows.
- The system's libraries: WINDOWS_LIBRARIES, those of Reborn's CMakeLists.txt that the program takes something from
  (no Direct3D: patches/0006), and those that Rust's standard library needs.

The hooks: each game function that Reborn's objects define is a hook of Reborn's. hooks_missing reads them from the
objects of the variant itself, so no list has to follow Reborn's version.

Windows uses Visual Studio's clang, Linux uses clang++ 20. Output goes to build/reborn/, which is ignored.
"""
import argparse
import concurrent.futures
import glob
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
LAYER = os.path.dirname(HERE)
PORT = os.path.dirname(LAYER)
ROOT = os.path.dirname(PORT)
sys.path.insert(0, os.path.join(PORT, 'runtime', 'build'))
sys.path.insert(0, HERE)
import ffmpeg_build  # noqa: E402
import runtime_build  # noqa: E402
import sdl_build  # noqa: E402
import whats_new  # noqa: E402

WINDOWS = runtime_build.WINDOWS
LOCAL = runtime_build.bflib.local_dir()
RELEASE = '0.4.8.14'  # the release of Reborn that source_pin.txt names
# The program's own number: version.txt beside this script is the ONE place for it. Programs, packages, file names and the
# release scripts take it from here. BF_VERSION in the environment gives one build another number, for a test of an update.
with open(os.path.join(HERE, 'version.txt'), encoding='utf-8') as _inp:
    VERSION = os.environ.get('BF_VERSION') or _inp.read().strip()
if not re.fullmatch(r'\d+(\.\d+){2,3}', VERSION):
    raise SystemExit('the version is %s: three or four numbers with points between them are needed' % VERSION)
COMMIT = '7d2d6147b3'  # and its commit, ten digits as Reborn's CMakeLists.txt takes it
PIN = os.path.join(HERE, 'source_pin.txt')


def pinned_copy():
    """The private copy of Reborn that source_pin.txt and the patches are for. The pin's first line names the release, so
    another one is a change of the pin, RELEASE, COMMIT and the patches in one commit. prepare checks the copy itself."""
    if not os.path.exists(PIN):  # the public project has no pin
        return os.path.join(LOCAL, 'reborn-0814')
    with open(PIN, encoding='utf-8') as inp:
        release = re.search(r'v0\.4\.8\.(\d+)', inp.read())
    return os.path.join(LOCAL, 'reborn-08%s' % (release.group(1) if release else '14'))


# The public project (scripts/r2d/join_public.py) has Reborn's folders beside port, with every patch already in bf/src and
# no folder of patches: there Reborn's code is this checkout's own. In the private one it is the copy in local/, with
# port/reborn/patches put on it.
JOINED = os.path.isdir(os.path.join(ROOT, 'bf', 'src')) and not os.path.isdir(os.path.join(LAYER, 'patches'))
COPY = ROOT if JOINED else pinned_copy()
REBORN = os.path.join(COPY, 'bf')
THIRD = os.path.join(PORT, 'third_party')  # the libraries of others, as source: its README.md
NXR = os.path.join(REBORN, 'third_party', 'native-x-renderer')  # read by no build: the checks look for it
RENDER_API = os.path.join(PORT, 'renderer', 'features', 'api')  # our renderer's interface
WEATHERSPHERE = os.path.join(REBORN, 'third_party', 'weathersphere')
# The SHA256 of the permission line of WeatherSphere's NOTICE, from its cmake/WeatherSphereNotice.cmake: every build of it
# checks that the NOTICE is there and unchanged.
WEATHERSPHERE_PERMISSION = '7f3966d504880a7eb9cbdc4623714c2e3349e9fd192c54fffea428fb1326add2'
RUST_FOR_LINUX = 'x86_64-unknown-linux-gnu'  # what rustc calls the Linux that the program is built for
LINUX_CORE = COMMIT + ', without folders'  # what source.txt beside the library that Windows makes for Linux must say
OUT = os.path.join(ROOT, 'build', 'reborn', 'windows' if WINDOWS else 'linux')
COMPAT_FILES = os.path.join(LAYER, 'src', 'compat_files.tsv')  # task T-0243's choice for each compat file
# The one patch that may change files the build leaves out: it changes the same words in every file that has them.
ORIGINALS_BY_NAME = '0001-original-exports.patch'
COMPAT_CHOICES = ('answered', 'built')
VARIANTS = {'release': ['BF_NIGHT_OPS'], 'dev': ['BF_DEV_TOOLS', 'BF_NIGHT_OPS'],
            'all': ['BF_DEV_TOOLS', 'BF_NIGHT_OPS', 'BF_SCOPE_PIP']}

# The libraries of others that Reborn's code includes, in THIRD. There is no fmt: Reborn's src/compat/fmt maps it onto
# std::format (compat_root). CLI11 is not among them: only Reborn's src/compat/cvar.cpp reads it, and our settings answer
# that file (compat_files.tsv).
LIBRARY_INCLUDES = [('imgui',), ('sdl3', 'include'), ('Vulkan-Headers', 'include'), ('xxHash',),
                    ('tomlplusplus', 'include')]
# The folders single files of Reborn add, as its CMakeLists.txt does.
FILE_INCLUDES = {
    'game_music.cpp': [os.path.join(THIRD, 'FFmpeg')],
    'weather_audio.cpp': [os.path.join(THIRD, 'FFmpeg')],
    'voiceover_audio.cpp': [os.path.join(THIRD, 'FFmpeg')],
    'event_music.cpp': [os.path.join(THIRD, 'FFmpeg')],
    'xmas_sfx.cpp': [os.path.join(THIRD, 'FFmpeg')],
    'picture_decode.cpp': [os.path.join(THIRD, 'stb')],
    'news_video.cpp': [os.path.join(REBORN, 'third_party', 'webview2', 'include')],
    'report.cpp': [os.path.join(THIRD, 'stb')],
    'dev_renderdoc.cpp': [os.path.join(THIRD, 'renderdoc')],
    'image_decode.cpp': [os.path.join(THIRD, 'stb')],
}
WINDOWS_LIBRARIES = ['ws2_32', 'pdh', 'powrprof', 'dbghelp', 'winmm', 'bcrypt', 'ole32', 'oleaut32', 'comdlg32',
                     'winhttp', 'user32', 'gdi32', 'shell32', 'imm32', 'advapi32',
                     'kernel32', 'ntdll', 'userenv', 'synchronization']  # these four are Rust's (WeatherSphere)
# Reborn's own build folders, one for each CMake preset. They exist on TekRantGaming's PC alone.
REBORN_BUILDS = os.path.join(pinned_copy(), 'bf', 'out', 'build')
# Reborn's bf_recast (its CMakeLists.txt, lines 194 to 207).
RECAST = os.path.join(REBORN, 'third_party', 'recastnavigation')


def slashes(path):
    return path.replace('\\', '/')


def source_files():
    """The files of Reborn's src, subfolders included: paths from src with /, sorted."""
    folder = os.path.join(REBORN, 'src')
    out = []
    for at, _, files in os.walk(folder):
        out += [slashes(os.path.relpath(os.path.join(at, name), folder)) for name in files]
    return sorted(out)


def source_digest():
    """The SHA256 over the names and the text of Reborn's src, and the count of files.

    A file in a subfolder is named by its path from src with /. A src with no subfolder gives the digest it gave
    before subfolders were read.
    """
    folder = os.path.join(REBORN, 'src')
    names = source_files()
    digest = hashlib.sha256()
    for name in names:
        with open(os.path.join(folder, *name.split('/')), 'rb') as inp:
            data = inp.read().replace(b'\r\n', b'\n')
        digest.update(name.encode() + b'\0' + hashlib.sha256(data).digest())
    return digest.hexdigest(), len(names)


def table_name():
    """SDK 0.12's name of the game's function table: the letter k, then the name of the PPCFuncMapping array the
    recompiler declares. Read from its generated init header and the headers of its folder that it includes, in
    turn. Stops when no such array, or more than one, is found."""
    folder = runtime_build.generated_dir()
    declared = re.compile(r'\bPPCFuncMapping\s+(\w+)\s*\[')
    included = re.compile(r'^[ \t]*#[ \t]*include[ \t]+"([^"]+)"', re.M)
    names, seen, waiting = set(), set(), ['bf1943_init.h']
    while waiting:
        name = waiting.pop(0)
        path = os.path.normpath(os.path.join(folder, name))
        if path in seen or not os.path.isfile(path):
            continue
        seen.add(path)
        with open(path, encoding='utf-8', errors='replace') as inp:
            text = inp.read()
        names.update(declared.findall(text))
        waiting += included.findall(text)
    if len(names) != 1:
        raise SystemExit('the generated headers in %s declare %d function tables (PPCFuncMapping arrays), not one: '
                         'the stage cannot give the name Reborn reads' % (folder, len(names)))
    return 'k' + names.pop()


def stage_headers(stage):
    """stage/include/rex/ppc/recompiled_code.h and func.h, with the table name Reborn reads (see the top)."""
    folder = os.path.join(stage, 'include', 'rex', 'ppc')
    os.makedirs(folder, exist_ok=True)
    runtime = os.path.join(PORT, 'runtime', 'include', 'rex')
    note = ('// Written by port/reborn/build/reborn_build.py prepare (task T-0262). Not tracked: it names the\n'
            "// recompiler's function table, which no committed file may.\n")
    with open(os.path.join(folder, 'recompiled_code.h'), 'w', encoding='utf-8', newline='\n') as out:
        out.write(note + '#pragma once\n\n#include "%s"\n\n' % slashes(os.path.join(runtime, 'image_info.h')) +
                  'extern const rex::PPCImageInfo PPCImageConfig;\n'
                  'inline constinit const PPCFuncMapping *const &%s = PPCImageConfig.func_mappings;\n' % table_name())
    with open(os.path.join(folder, 'func.h'), 'w', encoding='utf-8', newline='\n') as out:
        out.write(note + '#pragma once\n\n#include "%s"\n#include "recompiled_code.h"\n'
                  % slashes(os.path.join(runtime, 'ppc', 'func.h')))


def text_file(stage, name, variable, mark, text):
    """One of the two texts Reborn's CMakeLists.txt builds into the program, as it writes the .cpp of each."""
    with open(os.path.join(stage, name), 'w', encoding='utf-8', newline='\n') as out:
        out.write('namespace bf1943 {\nextern const char* const %s;\nconst char* const %s = R"%s(%s)%s";\n}\n'
                  % (variable, variable, mark, text, mark))


def weathersphere_notice(target):
    """WeatherSphere's NOTICE as a header, the text its own cmake/WeatherSphereNotice.cmake writes. Stops when the
    NOTICE is missing or altered."""
    path = os.path.join(WEATHERSPHERE, 'NOTICE')
    broken = 'WeatherSphere: NOTICE missing or altered; see LICENSE (%s)' % path
    if not os.path.isfile(path):
        raise SystemExit(broken)
    with open(path, 'rb') as inp:
        data = inp.read()
    lines = data.decode('utf-8').replace('\r\n', '\n').split('\n')
    permission = next((line.rstrip(' \t') for line in lines if line.startswith('Permission: ')), '')
    digest = hashlib.sha256(permission.encode('utf-8')).hexdigest()
    if digest != WEATHERSPHERE_PERMISSION or not any(l.startswith('Copyright (c) 2026 Bryan J. Amrein') for l in lines):
        raise SystemExit(broken)
    notice = ''.join(' \\\n  "%s"' % ''.join('\\x%02x' % byte for byte in data[at:at + 32])
                     for at in range(0, len(data), 32))
    text = (
        "/* Generated from WeatherSphere's NOTICE by cmake/WeatherSphereNotice.cmake: do not edit. */\n"
        '/* WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS). MIT OR Apache-2.0. See LICENSE and NOTICE. */\n'
        '#ifndef WEATHERSPHERE_NOTICE_H\n#define WEATHERSPHERE_NOTICE_H\n\n'
        "/* The notice's ID: WS-NOTICE-BF1943-<the first 8 hex digits of the permission line's SHA-256>. */\n"
        '#define WEATHERSPHERE_NOTICE_ID "WS-NOTICE-BF1943-%s"\n'
        '/* The permission line, as NOTICE has it. */\n#define WEATHERSPHERE_NOTICE_LINE "%s"\n'
        '/* The whole NOTICE (UTF-8). */\n#define WEATHERSPHERE_NOTICE_TEXT%s\n\n'
        '/* A mark of the notice where a part of WeatherSphere is used, kept in the program by '
        'weathersphere_notice_keep. */\n'
        '#define WEATHERSPHERE_NOTICE_MARK(where) ("WeatherSphere " WEATHERSPHERE_NOTICE_ID " (" where ") - see NOTICE")'
        '\n\n'
        '/* Keeps a mark in the program: one store of its address, where a part starts (no effect, no cost to speak of). */\n'
        'static inline void weathersphere_notice_keep(const char* mark) {\n'
        '  static const char* volatile kept;\n  kept = mark;\n}\n\n#endif /* WEATHERSPHERE_NOTICE_H */\n'
        % (digest[:8], permission.replace('\\', '\\\\').replace('"', '\\"'), notice))
    with open(target, 'w', encoding='utf-8', newline='\n') as out:
        out.write(text)


def prepare():
    """Reborn's src with our patches, in build/reborn/<os>/stage. Returns the stage."""
    digest, count = source_digest()
    pinned = []
    if not JOINED:
        with open(PIN, encoding='utf-8') as inp:
            pinned = [line for line in inp.read().split('\n') if line and not line.startswith('#')]
    if not JOINED and pinned != ['%s %d' % (digest, count)]:
        raise SystemExit('%s is %s %d, not the copy of %s that the patches are for'
                         % (os.path.join(REBORN, 'src'), digest, count, PIN))
    stage = os.path.join(OUT, 'stage')
    folder = os.path.join(stage, 'src')
    os.makedirs(folder, exist_ok=True)
    for name in source_files():
        with open(os.path.join(REBORN, 'src', *name.split('/')), 'rb') as inp:
            data = inp.read().replace(b'\r\n', b'\n')
        target = os.path.join(folder, *name.split('/'))
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, 'wb') as out:
            out.write(data)
    patches = os.path.join(LAYER, 'patches')
    applied = 0
    environment = dict(os.environ, GIT_CEILING_DIRECTORIES=OUT, GIT_DIR=os.path.join(OUT, 'no_repository'))
    choices = compat_choices()
    for name in [] if JOINED else sorted(os.listdir(patches)):
        if not name.endswith('.patch'):
            continue
        with open(os.path.join(patches, name), encoding='utf-8', errors='replace') as inp:
            changed = re.findall(r'^\+\+\+ b/bf/src/(\S+)', inp.read(), re.M)
        unread = [n for n in changed if choices.get(n) == 'answered']
        if unread and name != ORIGINALS_BY_NAME:
            raise SystemExit('%s changes %s, which our own code answers (%s): nobody compiles the change, make it there'
                             % (name, ', '.join(unread), COMPAT_FILES))
        result = subprocess.run(['git', '-c', 'core.autocrlf=false', 'apply', '-p2', os.path.join(patches, name)],
                                cwd=stage, env=environment, capture_output=True, text=True)
        if result.returncode:
            raise SystemExit('%s does not apply:\n%s' % (name, result.stderr[:2000]))
        applied += 1
    third = os.path.join(stage, 'third_party')  # Reborn names miniz from src
    shutil.rmtree(third, ignore_errors=True)
    shutil.copytree(os.path.join(REBORN, 'third_party', 'miniz'), os.path.join(third, 'miniz'))
    shutil.copytree(os.path.join(WEATHERSPHERE, 'cpp', 'port'), os.path.join(third, 'weathersphere'))
    generated = os.path.join(stage, 'generated', 'default')
    os.makedirs(generated, exist_ok=True)
    with open(os.path.join(generated, 'bf1943_init.h'), 'w', encoding='utf-8', newline='\n') as out:
        out.write('#include "%s"\n' % slashes(os.path.join(runtime_build.generated_dir(), 'bf1943_init.h')))
    stage_headers(stage)
    weathersphere_notice(os.path.join(stage, 'include', 'weathersphere_notice.h'))
    texts = [os.path.join(REBORN, 'CHANGELOG.md'), os.path.join(REBORN, 'hardware', 'recommended-settings.txt')]
    if os.path.isfile(whats_new.OURS):
        texts.append(whats_new.OURS)
    for at, path in enumerate(texts):
        with open(path, encoding='utf-8') as inp:
            texts[at] = inp.read()
    text_file(stage, 'changelog_text.cpp', 'kChangelogText', 'BFCHANGELOG', whats_new.together(''.join(texts[2:]), texts[0], VERSION))
    text_file(stage, 'recommended_table.cpp', 'kRecommendedSettingsText', 'BFTABLE', texts[1])
    font = os.path.join(THIRD, 'imgui', 'misc', 'fonts', 'ProggyTiny.ttf')  # ImGui's, MIT
    with open(font, 'rb') as inp:
        data = inp.read()
    with open(os.path.join(stage, 'proggy_tiny_font.h'), 'w', encoding='utf-8', newline='\n') as out:
        out.write('#pragma once\ninline constexpr unsigned char kProggyTinyTtf[] = {\n')
        for at in range(0, len(data), 16):
            out.write(','.join(str(value) for value in data[at:at + 16]) + ',\n')
        out.write('};\n')
    print('Reborn: %d files of bf/src' % count if JOINED else 'Reborn: %d files of src as pinned, %d patches applied' % (count, applied))
    return stage


def compat_choices():
    """The rows of compat_files.tsv: path from src with / (compat/cvar.cpp) to its choice. Empty with no table.

    Lines that are empty or begin with # are comments. The first other line is the header, file and choice first.
    """
    if not os.path.exists(COMPAT_FILES):
        return {}
    with open(COMPAT_FILES, encoding='utf-8') as inp:
        lines = [line.rstrip('\r') for line in inp.read().split('\n')]
    rows = [line.split('\t') for line in lines if line.strip() and not line.startswith('#')]
    if not rows or rows[0][:2] != ['file', 'choice']:
        raise SystemExit('%s: the header line must begin with file and choice' % COMPAT_FILES)
    out = {}
    for part in rows[1:]:
        if len(part) < 2 or part[0] in out:
            raise SystemExit('%s: the row of %s has no choice or is there twice' % (COMPAT_FILES, part[0]))
        out[part[0].strip()] = part[1].strip()
    return out


def listed_sources():
    """The files of Reborn's src that the program is made of, in the order of the link: bf/sources.txt of the public project,
    which has no CMakeLists.txt of Reborn's any more, else the CMake list of the copy."""
    if JOINED:
        with open(os.path.join(REBORN, 'sources.txt'), encoding='utf-8') as inp:
            return [line.strip() for line in inp if line.strip() and not line.startswith('#')]
    with open(os.path.join(REBORN, 'CMakeLists.txt'), encoding='utf-8') as inp:
        text = inp.read()
    body = re.search(r'set\(BF1943_SOURCES(.*?)\n\)', text, re.S).group(1)
    names = re.findall(r'^\s+(src/\S+)', body, re.M)
    names += re.findall(r'^target_sources\(bf1943 PRIVATE (src/\S+\.cpp)\)', text, re.M)
    return names


def reborn_sources(stage, left_out=None):
    """The files of Reborn's CMake list (BF1943_SOURCES and the src files its target_sources lines add), in the
    stage, WeatherSphere's C++ face and the files this script adds.

    A file that compat_files.tsv calls answered is left out and added to left_out when that is a list. One of
    src/compat is in only when the table chooses built; without a row it fails the build with its name.
    """
    names = listed_sources()
    choices = compat_choices()
    files, unknown = [], []
    for name in names:
        path = os.path.join(stage, *name.split('/'))
        compat = name[len('src/'):]
        choice = choices.get(compat, 'no row' if compat.startswith('compat/') else 'built')
        if choice not in COMPAT_CHOICES:
            unknown.append('%s (%s)' % (compat, choice))
        elif choice == 'built':
            files.append(path)
        elif left_out is not None:
            left_out.append(path)
    if unknown:
        raise SystemExit('compat files of Reborn with no choice of %s in %s: %s'
                         % (' or '.join(COMPAT_CHOICES), COMPAT_FILES, ', '.join(unknown)))
    files.append(os.path.join(stage, 'changelog_text.cpp'))
    files.append(os.path.join(stage, 'recommended_table.cpp'))
    files.append(os.path.join(stage, 'third_party', 'miniz', 'miniz.c'))
    # The files that its own CMakeLists.txt puts into the library. A test program lies beside them.
    with open(os.path.join(WEATHERSPHERE, 'CMakeLists.txt'), encoding='utf-8') as inp:
        face = re.findall(r'/cpp/port/(\w+\.cpp)"', inp.read())
    if not face:
        raise SystemExit("WeatherSphere's CMakeLists.txt names no file of cpp/port")
    files += [os.path.join(stage, 'third_party', 'weathersphere', n) for n in sorted(set(face))]
    return files


def layer_sources():
    folder = os.path.join(LAYER, 'src')
    return [os.path.join(folder, n) for n in sorted(os.listdir(folder)) if n.endswith('.cpp')]


def renderer_sources():
    """Our renderer's interface: what Reborn's code tells the renderer, and NativeXRenderer's settings."""
    return [os.path.join(RENDER_API, n) for n in ('api.cpp', 'compat.cpp', 'settings.cpp')]


def platform_sources():
    """The platform's files that the layer calls directly. The rest comes in through the host."""
    return [os.path.join(PORT, 'platform', 'audio', 'output', 'thread_priority.cpp')]


def include_roots():
    roots = [os.path.join(LAYER, 'include'), os.path.join(PORT, 'runtime', 'include'),
             os.path.join(RENDER_API, 'include'), os.path.join(WEATHERSPHERE, 'cpp'),
             os.path.join(WEATHERSPHERE, 'crates', 'weathersphere-ffi', 'include')]
    return roots + [os.path.join(THIRD, *part) for part in LIBRARY_INCLUDES]


def compat_root(stage):
    """Reborn's src/compat in the stage. It is searched after every other root (-idirafter), not first as Reborn's
    CMakeLists.txt puts it: our layer answers the 0.10 names (rex/cvar.h, rex/logging.h), and compat fills only what
    the layer has not, today fmt/format.h. First, its rex headers would hide the layer's and need SDK 0.12's."""
    return os.path.join(stage, 'src', 'compat')


def flags(variant, stage, source):
    ours = os.path.dirname(source) in (os.path.join(LAYER, 'src'), RENDER_API)
    # The lines go into the PDB on Windows, and a package for Linux is without them: they are for who reads a player's
    # crash report (scripts/r2d/read_crash.py). The code is the same with them and without.
    out = ['-O2', '-DNDEBUG', '-msse4.1', '-DBF_REBORN_LAYER=1', '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN', '-gline-tables-only']
    if WINDOWS:
        out += ['-Xclang', '-gcodeview', '-D_DLL', '-D_MT', '-Xclang', '--dependent-lib=msvcrt', '-D_CRT_SECURE_NO_WARNINGS']
    out += runtime_build.split_flags() + runtime_build.profile_flags() + ['-D%s=1' % name for name in VARIANTS[variant]]
    if os.path.basename(source) == 'miniz.c':  # its quick way for level 1, and our checksum (src/checksum.cpp)
        out += ['-DUSE_EXTERNAL_MZCRC', '-DMINIZ_USE_UNALIGNED_LOADS_AND_STORES=1', '-DMINIZ_UNALIGNED_USE_MEMCPY']
    if source.endswith('.c'):
        return out
    out.append('-std=gnu++23')
    if ours:
        out += ['-Wall', '-Werror', '-Wno-unused-function', '-I' + PORT]
    out += ['-I' + stage, '-I' + os.path.join(stage, 'src'), '-I' + os.path.join(stage, 'include')]
    for folder in include_roots() + FILE_INCLUDES.get(os.path.basename(source), []):
        theirs = slashes(folder).startswith((slashes(LOCAL) + '/', slashes(THIRD) + '/', slashes(REBORN) + '/third_party/'))
        out += ['-isystem', folder] if theirs else ['-I' + folder]
    out += ['-isystem', runtime_build.generated_dir()]
    out += ['-idirafter', compat_root(stage)]
    if os.path.basename(source) == 'pipeline_upload.cpp':
        out.append('-DBF_VERSION_STRING="%s"' % VERSION)
    if os.path.basename(source) == 'diagnostics_extra.cpp':  # Reborn on our runtime is Reborn with local changes
        out += ['-DBF_GIT_COMMIT="%s"' % COMMIT, '-DBF_GIT_DIRTY=1']
    return out + ffmpeg_build.switches(source)


def rexglue_files(dependencies):
    """The files of ReXGlue and of NativeXRenderer among those a compile read.

    Every file of the stage (build/reborn/<os>/stage) is Reborn's own code, not ReXGlue's, though its src/compat
    has a rex folder: it is passed like our layer. The stage holds no file of SDK 0.12 (prepare: Reborn's src with
    our patches, Reborn's miniz, and files written here). A file of SDK 0.12 a stage file reads is outside the stage
    and still found, by its path. The libraries that lie in the SDK's folder count as the SDK's: ours are in THIRD.
    """
    ours = [slashes(os.path.join(LAYER, 'include')).lower() + '/',
            slashes(os.path.join(PORT, 'runtime', 'include')).lower() + '/',
            slashes(os.path.join(OUT, 'stage')).lower() + '/']
    theirs = [slashes(path).lower() + '/' for path in (os.path.join(COPY, 'sdk'), os.path.join(LOCAL, 'sdk'), NXR)]
    found = []
    for name in dependencies:
        path = slashes(os.path.normpath(os.path.join(ROOT, name))).lower()
        if any(path.startswith(root) for root in ours):
            continue
        if '/rex/' in path or path.startswith(tuple(theirs)):
            found.append(name)
    return found


def object_path(variant, source):
    folder = os.path.dirname(source)
    kind = {os.path.join(LAYER, 'src'): 'layer', RENDER_API: 'layer_render'}.get(folder, 'reborn')
    return os.path.join(OUT, variant, '%s_%s.o' % (kind, os.path.splitext(os.path.basename(source))[0]))


def compile_file(tool, variant, stage, source):
    target = object_path(variant, source)
    command = [tool['c' if source.endswith('.c') else 'cxx']] + flags(variant, stage, source)
    command += ['-MD', '-MF', target + '.d', '-c', source, '-o', target]
    result = runtime_build.compiled(command, target, ROOT)
    if result and result.returncode:
        lines = [l for l in result.stderr.split('\n') if ': error:' in l or 'fatal error' in l]
        # A compiler that was stopped (the memory guard) leaves no word: an empty message counted as a file that
        # compiled, and the link failed later with its names open (build 5 of 23 December, game_menu.cpp).
        said = '\n'.join(lines[:12]) or result.stderr[:2000] or 'the compiler ended without a word (%d): build again' % result.returncode
        return source, said, []
    read = runtime_build.read_dependencies(target + '.d')
    found = rexglue_files(read)
    return source, ('reads ReXGlue or NativeXRenderer: %s' % ', '.join(sorted(set(found))[:5])) if found else None, read


def remove_others(folder, kept):
    """Removes the objects that no source of today makes: link takes every one in the folder, so the object of a deleted
    or answered file would stay in the program."""
    for name in os.listdir(folder):
        obj = re.match(r'(?:reborn|layer)_.*?\.o(?=\.|$)', name)
        if obj and obj.group() not in kept:
            os.remove(os.path.join(folder, name))


def command_compile(args):
    stage = prepare()
    tool = {'cxx': runtime_build.tool('clang++'), 'c': runtime_build.tool('clang')}
    failed = 0
    for variant in [args.variant] if args.variant else list(VARIANTS):
        os.makedirs(os.path.join(OUT, variant), exist_ok=True)
        left_out = []
        files = reborn_sources(stage, left_out) + layer_sources() + renderer_sources() + platform_sources()
        remove_others(os.path.join(OUT, variant), {os.path.basename(object_path(variant, f)) for f in files})
        if left_out:
            print('left out, our layer answers them: %s'
                  % ', '.join(slashes(os.path.relpath(f, os.path.join(stage, 'src'))) for f in left_out))
        if args.only:
            files = [f for f in files if os.path.basename(f) in args.only]
        began, before = time.time(), (len(runtime_build.RAN), len(runtime_build.BORROWED))
        bad, read = 0, set()
        with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
            for source, error, names in pool.map(lambda s: compile_file(tool, variant, stage, s),
                                                    runtime_build.own_order(files)):
                read.update(names)
                if error:
                    bad += 1
                    print('FAILED %s\n%s' % (os.path.basename(source), error))
        if not args.only:
            with open(os.path.join(OUT, variant, 'compile.json'), 'w', encoding='utf-8') as out:
                json.dump({'files': len(files), 'failed': bad, 'read': sorted(read)}, out, indent=1)
        print('compile %s: %d of %d files ok, %d of them compiled now, %d taken from another checkout, %d files read, '
              'none of ReXGlue or NativeXRenderer unless named above, %.0f s'
              % (variant, len(files) - bad, len(files), len(runtime_build.RAN) - before[0],
                 len(runtime_build.BORROWED) - before[1], len(read), time.time() - began))
        failed += bad
    return 1 if failed else 0


def library_object(command, source, target):
    """One object of a library, with the list of the files it read beside it (target.d)."""
    command = command + runtime_build.split_flags() + ['-MD', '-MF', target + '.d', '-c', source, '-o', target]
    result = runtime_build.compiled(command, target)
    if result and result.returncode:
        raise SystemExit('%s: %s' % (source, (result.stderr or result.stdout)[:4000]))
    return target


def library_objects():
    """ImGui without its demo window, and xxHash, from their own sources. No fmt: Reborn has none (src/compat maps it)."""
    folder = os.path.join(OUT, 'libraries')
    os.makedirs(folder, exist_ok=True)
    sources = [os.path.join(THIRD, 'imgui', n) for n in
               ('imgui.cpp', 'imgui_draw.cpp', 'imgui_tables.cpp', 'imgui_widgets.cpp')]
    sources += [os.path.join(THIRD, 'xxHash', 'xxhash.c')]
    objects = []
    for source in sources:
        command = [runtime_build.tool('clang' if source.endswith('.c') else 'clang++'), '-O2', '-DNDEBUG', '-msse4.1']
        if WINDOWS:
            command += ['-D_DLL', '-D_MT', '-Xclang', '--dependent-lib=msvcrt']
        else:
            command += ['-fPIC']
        if not source.endswith('.c'):
            command += ['-std=gnu++23', '-I' + os.path.join(THIRD, 'imgui')]
        objects.append(library_object(command, source, os.path.join(folder, os.path.basename(source) + '.o')))
    return objects


def recast_objects():
    """Reborn's bf_recast: the sources of recastnavigation's Recast/Source and Detour/Source without the heightfield's
    layers, which bot_nav does not use, and the stage's src/bot_nav.cpp (run compile first).

    As Reborn's CMakeLists.txt builds it: DT_POLYREF64 and DT_VIRTUAL_QUERYFILTER, src and the two Include folders on
    the include path, none of the game's own defines (BF_DEV_TOOLS is set on bf1943 only), so one set serves every
    variant. Its cxx_std_20 is a least standard: the CMAKE_CXX_STANDARD 23 of the file gives the target C++23, with
    CMake's default extensions, so gnu++23 as the other libraries here.
    """
    stage = os.path.join(OUT, 'stage')
    nav = os.path.join(stage, 'src', 'bot_nav.cpp')
    if not os.path.isfile(nav):
        raise SystemExit('%s is missing: run reborn_build.py compile first' % nav)
    sources = []
    for part in ('Recast', 'Detour'):
        folder = os.path.join(RECAST, part, 'Source')
        sources += [os.path.join(folder, n) for n in sorted(os.listdir(folder))
                    if n.endswith('.cpp') and n != 'RecastLayers.cpp']
    sources.append(nav)
    folder = os.path.join(OUT, 'libraries', 'recast')
    os.makedirs(folder, exist_ok=True)
    command = [runtime_build.tool('clang++'), '-O2', '-DNDEBUG', '-msse4.1', '-std=gnu++23', '-DDT_POLYREF64',
               '-DDT_VIRTUAL_QUERYFILTER', '-I' + os.path.join(stage, 'src'),
               '-I' + os.path.join(RECAST, 'Recast', 'Include'), '-I' + os.path.join(RECAST, 'Detour', 'Include')]
    if WINDOWS:
        command += ['-D_DLL', '-D_MT', '-Xclang', '--dependent-lib=msvcrt', '-D_CRT_SECURE_NO_WARNINGS']
    else:
        command += ['-fPIC']
    return [library_object(command, source, os.path.join(folder, os.path.basename(source) + '.o'))
            for source in sources]


def cargo():
    """rustup's cargo: on PATH, or in the folder rustup puts it in. None when the PC has none."""
    name = 'cargo.exe' if WINDOWS else 'cargo'
    folder = os.environ.get('CARGO_HOME') or os.path.join(os.path.expanduser('~'), '.cargo')
    found = os.path.join(folder, 'bin', name)
    return shutil.which('cargo') or (found if os.path.isfile(found) else None)


def cargo_weathersphere(program, folder, target='', rust_flags=()):
    """(the static library cargo makes of WeatherSphere's core in this folder, None) or (None, what went wrong). target:
    another system than the one cargo runs on. First with the crates already on the PC (--offline). A PC that does not
    have them yet fetches them once (seven, each checked against Cargo.lock). Its names of files begin in the checkout,
    or in cargo's own folder, and the same library comes out of every folder (runtime_build.nowhere)."""
    home = os.environ.get('CARGO_HOME') or os.path.join(os.path.expanduser('~'), '.cargo')
    names = ((WEATHERSPHERE, 'weathersphere'), (folder, 'build'), (home, 'cargo'))
    words = ['--remap-path-prefix=%s=%s' % (os.path.normpath(path), name) for path, name in names]
    environment = dict(os.environ, CARGO_ENCODED_RUSTFLAGS='\x1f'.join(words + list(rust_flags)))
    path = os.path.join(folder, target, 'release', 'weathersphere_ffi.lib' if WINDOWS and not target else 'libweathersphere_ffi.a')
    why = ''
    for internet in (['--offline'], []):
        result = subprocess.run([program, 'build', '--release', '--locked'] + internet + ['-p', 'weathersphere-ffi',
                                 '--manifest-path', os.path.join(WEATHERSPHERE, 'Cargo.toml'), '--target-dir', folder] +
                                (['--target', target] if target else []), cwd=WEATHERSPHERE, env=environment,
                                capture_output=True, text=True, errors='replace', **runtime_build.QUIETLY)
        if result.returncode == 0 and os.path.isfile(path):
            return path, None
        why = 'cargo says: %s' % result.stderr.strip()[-600:]
    return None, why


def weathersphere_library():
    """WeatherSphere's Rust core as a static library: built by cargo in our build folder, as its own CMakeLists.txt
    builds it. On a Linux without cargo the one that this script made on Windows (command_weathersphere_for_linux).
    Where that is not possible, the one Reborn's own private build made. Stops when there is none of them."""
    name = 'weathersphere_ffi.lib' if WINDOWS else 'libweathersphere_ffi.a'
    folder = os.path.join(OUT, 'libraries', 'weathersphere')
    program, why = cargo(), 'there is no cargo'
    if program:
        path, why = cargo_weathersphere(program, folder)
        if path:
            return path
    if not WINDOWS:
        made = os.path.join(folder, RUST_FOR_LINUX, 'release')
        try:
            with open(os.path.join(made, 'source.txt'), encoding='utf-8') as inp:
                made_from = inp.read().strip()
            if made_from == LINUX_CORE and os.path.isfile(os.path.join(made, name)):
                return os.path.join(made, name)
            why += ', the one made on Windows is of another source or an older one (%s)' % made_from
        except OSError:
            why += ' and none was made on Windows'
        why += '. On Windows: python -I port/reborn/build/reborn_build.py weathersphere-for-linux'
    presets = sorted(os.listdir(REBORN_BUILDS)) if os.path.isdir(REBORN_BUILDS) else []
    for preset in presets:
        path = os.path.join(REBORN_BUILDS, preset, 'third_party', 'weathersphere', 'cargo', 'release', name)
        if os.path.isfile(path):
            return path
    raise SystemExit('no %s: %s. No folder of %s has it either' % (name, why, REBORN_BUILDS))


def command_weathersphere_for_linux(args):
    """WeatherSphere's core for the Linux build of this checkout, made on Windows: a WSL needs no Rust of its own then. No
    linker is needed for a static library, only Rust's standard library for Linux."""
    program = cargo()
    if not WINDOWS or not program:
        raise SystemExit('this makes it on a Windows with cargo. A Linux with cargo makes its own at the link')
    unpacked = sorted(glob.glob(os.path.join(LOCAL, 'r2d', 'rust-linux', 'unpacked', '*', 'rust-std-' + RUST_FOR_LINUX)))
    std = args.rust_std or (unpacked[-1] if unpacked else '')
    rust_flags = ['--sysroot=' + os.path.abspath(std)] if std else []
    folder = os.path.join(ROOT, 'build', 'reborn', 'linux', 'libraries', 'weathersphere')
    path, why = cargo_weathersphere(program, folder, RUST_FOR_LINUX, rust_flags)
    if not path:
        raise SystemExit("%s\nIt needs Rust's standard library for Linux, of the version that rustc --version says: rustup "
                         'target add %s, or its archive rust-std from static.rust-lang.org, unpacked, with --rust-std FOLDER '
                         '(the one that has lib/rustlib in it)' % (why, RUST_FOR_LINUX))
    with open(os.path.join(os.path.dirname(path), 'source.txt'), 'w', encoding='utf-8', newline='\n') as out:
        out.write(LINUX_CORE + '\n')
    print('%s: %.1f MB, of Reborn %s' % (path, os.path.getsize(path) / 1e6, COMMIT[:12]))
    return 0


def ffmpeg_library():
    """What the program's link takes of FFmpeg's library, which is built first when it changed (ffmpeg_build.py). Run
    compile before it."""
    vorbis_dsp = os.path.join(OUT, 'stage', 'src', 'vorbis_dsp.c')
    if not os.path.isfile(vorbis_dsp):
        raise SystemExit('%s is missing: run reborn_build.py compile first' % vorbis_dsp)
    folder = os.path.join(OUT, 'libraries', 'ffmpeg')
    os.makedirs(folder, exist_ok=True)
    return ffmpeg_build.library(os.path.join(THIRD, 'FFmpeg'), vorbis_dsp, folder)


def sdl_library():
    """What the program's link takes of SDL 3's library, which is built first when it changed (sdl_build.py)."""
    return sdl_build.library(os.path.join(THIRD, 'sdl3'), os.path.join(OUT, 'libraries', 'sdl3'))


def copy_libraries(folder, parts=('ffmpeg', 'sdl3')):
    """The libraries that a program linked in folder cannot start without, beside it. An older one is taken away first: a
    copy of the folder for a test (local/r2d/snap.sh) may share the file."""
    for part in parts:
        name = {'ffmpeg': ffmpeg_build, 'sdl3': sdl_build}[part].NAME
        source, target = os.path.join(OUT, 'libraries', part, name), os.path.join(folder, name)
        if not os.path.isfile(source):
            raise SystemExit('%s is missing: link the program first' % source)
        with open(source, 'rb') as inp:
            wanted = inp.read()
        if os.path.isfile(target):
            with open(target, 'rb') as inp:
                if inp.read() == wanted:
                    continue
            os.remove(target)
        shutil.copy2(source, target)


def link_options(map_file):
    """The system's libraries, SDL 3, FFmpeg's and WeatherSphere's core. No library of ReXGlue."""
    if WINDOWS:
        out = [weathersphere_library(), sdl_library(), ffmpeg_library()]
        out += ['-l' + name for name in WINDOWS_LIBRARIES]
        return out + ['-Xlinker', '/subsystem:windows', '-Xlinker', '/errorlimit:0', '-Xlinker', '/demangle:no',
                      '-Xlinker', '/map:%s' % map_file]
    # The C++ library goes into the program: an older Linux has an older one (src/older_glibc.cpp has the rest). So the
    # program must not export its names (-rdynamic): a graphics driver brings a C++ library of its own.
    # Rust's library takes two names of glibc 2.39 where they exist (to start other programs): here they do not.
    # Its own folder comes before LD_LIBRARY_PATH (that is the old kind of tag): Steam puts its own folder in there for what it
    # starts, and another SDL 3 lies in it.
    out = [weathersphere_library(), sdl_library(), ffmpeg_library(), '-Wl,--disable-new-dtags', '-Wl,-rpath,$ORIGIN', '-pthread', '-ldl', '-lm',
           '-static-libstdc++', '-static-libgcc', '-Wl,--defsym=pidfd_spawnp=0', '-Wl,--defsym=pidfd_getpid=0',
           '-Wl,--error-limit=0', '-Wl,--no-demangle']
    if runtime_build.linux_has('order'):
        # The functions stay in the order of the objects, as on Windows. lld sorts whole files by the profile otherwise, and put
        # files that never run between those that a frame needs: 5.6 MB of the game's busiest code lay in 10 (docs/r2d/linux-speed.md).
        out.append('-Wl,--call-graph-profile-sort=none')
    if runtime_build.linux_has('sections'):
        # What nothing reaches stays out, and what matches run often lies together, apart from what they never do.
        out += ['-Wl,--gc-sections', '-Wl,-z,keep-text-section-prefix']
    return out


def game_imports():
    names = set()
    folder = runtime_build.generated_dir()
    for name in os.listdir(folder):
        if name.endswith('.h') and '_funcs' in name:
            with open(os.path.join(folder, name), encoding='utf-8') as inp:
                names.update(re.findall(r'\((__imp__[A-Za-z0-9_]+)\);', inp.read()))
    return {name for name in names if not name.startswith('__imp__sub_')}


def reborn_hooks(variant):
    """The game functions that Reborn's objects of a variant define in place of the game's: its hooks, by address.

    Read from the objects, so a hook that a macro makes and one that only the developers' build has are right."""
    folder = os.path.join(OUT, variant)
    response = os.path.join(folder, 'hooks.rsp')
    with open(response, 'w', encoding='utf-8') as out:
        out.write('\n'.join('"%s"' % slashes(os.path.join(folder, n)) for n in sorted(os.listdir(folder))
                            if n.startswith('reborn_') and n.endswith('.o')))
    result = subprocess.run([runtime_build.tool('llvm-nm'), '--extern-only', '--defined-only', '@' + response],
                            capture_output=True, text=True, check=True)
    return sorted(set(re.findall(r'\s_?sub_([0-9A-F]{8})$', result.stdout, re.M)))


def hooks_missing(variant, map_file):
    """The hooks of reborn_hooks that the link did not put over the game's function, and the count of all."""
    wanted = reborn_hooks(variant)
    hook_from, original_from = {}, {}
    with open(map_file, encoding='utf-8', errors='replace') as inp:
        for line in inp:
            part = line.split()
            if len(part) < 4:
                continue
            found = re.fullmatch(r'(__imp__)?sub_([0-9A-F]{8})', part[1])
            if found:
                (original_from if found.group(1) else hook_from)[found.group(2)] = part[-1]
    of_game = runtime_build.GAME_OBJECT.search
    missing = [a for a in wanted if a not in hook_from or of_game(hook_from[a]) or not of_game(original_from.get(a, ''))]
    return missing, len(wanted)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    one = sub.add_parser('compile')
    one.add_argument('--variant', choices=tuple(VARIANTS))
    one.add_argument('--jobs', type=int, default=max(2, (os.cpu_count() or 8) // 2 - 2))
    one.add_argument('--only', nargs='*')
    one.set_defaults(run=command_compile)
    one = sub.add_parser('weathersphere-for-linux')
    one.add_argument('--rust-std', default='', metavar='FOLDER', help="Rust's standard library for Linux, unpacked")
    one.set_defaults(run=command_weathersphere_for_linux)
    args = parser.parse_args()
    with runtime_build.alone():
        return args.run(args)


if __name__ == '__main__':
    sys.exit(main())
