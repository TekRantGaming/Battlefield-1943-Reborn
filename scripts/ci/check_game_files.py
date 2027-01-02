"""Fail if any file of the game slipped into the repository.

Checks every tracked file (or the files given on the command line): forbidden names and extensions, file
magics of game files (XEX2, STFS packages, FbRB archives, PE executables, RIFF and XMA audio, DDS textures, Bink
video, Flash), the recompiler's generated C++, and size (game data is large; our files are small).

Run: python -I scripts/ci/check_game_files.py [--include-untracked] [files...]
     python -I scripts/ci/check_game_files.py --self-test   (the tests of the one allowed table name, T-0259)
"""
import os
import re
import subprocess
import sys

FORBIDDEN_EXT = {'.xex', '.xbe', '.fbrb', '.zz', '.xpr', '.xma', '.xwb', '.xsb', '.xgs', '.bik', '.wmv', '.iso',
                 '.exe', '.dll', '.bin', '.wav', '.dds', '.tga', '.zip', '.7z', '.rar', '.swf', '.res', '.dbx',
                 '.bfmusic', '.gpr', '.pdb', '.lib', '.obj', '.o', '.a', '.so'}
FORBIDDEN_NAME = re.compile(r'(?i)^(default\.xex|image\.bin|bf1943.*\.exe|bf1943_recomp\..*|bf1943_funcs\..*|'
                            r'bf1943_init\..*|[0-9A-F]{40,42})$')
MAGICS = [(b'XEX2', 'Xbox 360 executable'), (b'LIVE', 'Xbox 360 package'), (b'PIRS', 'Xbox 360 package'),
          (b'CON ', 'Xbox 360 package'), (b'FbRB', 'Frostbite archive'), (b'MZ', 'PE executable'),
          (b'RIFF', 'RIFF audio'), (b'DDS ', 'DDS texture'), (b'BIK', 'Bink video'), (b'FWS', 'Flash file'),
          (b'CWS', 'Flash file'), (b'\x10\x2a\x11\x00', 'Xbox 360 shader'), (b'\x10\x2a\x11\x01', 'Xbox 360 shader')]
# Built from pieces so that this file does not match itself.
TABLE_NAME = b'PPCFunc' + b'Mappings'
GENERATED = [b'DEFINE_REX' + b'_FUNC(', b'REX_FUNC' + b'_PROLOGUE()', TABLE_NAME]
# SDK 0.12 names the function table with the letter k before the table name of SDK 0.10. Reborn 0.4.8.7 reads that
# name, so exactly one header of our layer may declare it, from the table the generated init file hands over in
# PPCImageConfig (task T-0259). That header may hold no table: a row such as `{ 0x82160000, ...` in it fails. The
# name still fails in every other file, and the name of SDK 0.10 fails everywhere.
K_NAME_PATH = 'port/reborn/include/rex/ppc/recompiled_code.h'
K_NAME_SOURCE = b'PPCImageConfig.func_mappings'
TABLE_ROW = re.compile(rb'\{\s*0[xX][0-9A-Fa-f]')
IDENTIFIER_CHAR = re.compile(rb'[A-Za-z0-9_]')
MAX_SIZE = 1_000_000
SIZE_ALLOWED = {'functions.csv', 'progress/history.csv', 'data/names.tsv', 'data/verify.tsv', 'data/coverage.tsv',
                'port/third_party/Vulkan-Headers/include/vulkan/vulkan_core.h',
                'port/third_party/sdl3/src/video/khronos/vulkan/vulkan_core.h',
                # The M-COM Station of the mode Rush: our own model and pictures, made from nothing (port/reborn/data/rush/make_station.py).
                'port/reborn/data/rush/station.pack',
                # The land of the Isle of Arran: our own heights and colours, from free measurements (port/reborn/data/arran/make_land.py).
                'port/reborn/data/arran/land.pack',
                # Its plants and its houses: our own models and pictures, made from nothing (make_plants.py, make_models.py beside them).
                'port/reborn/data/arran/plants.pack', 'port/reborn/data/arran/models.pack',
                # The British and the Germans there: our own guns, planes, tank and car (make_guns.py, make_air.py, make_land.py beside them).
                'port/reborn/data/sides/guns.pack', 'port/reborn/data/sides/air.pack', 'port/reborn/data/sides/land.pack',
                # Their sounds, all out of free recordings (port/reborn/data/sides/make_sounds.py, port/app/notices/arran_sounds.txt).
                'port/reborn/data/sides/sounds.pack'}
# How often each branch of the game's code was taken in our test matches, for the compiler (docs/r2d/speed.md): names of
# functions and numbers, no code. It is large, and it may only be what LLVM writes.
PROFILE_PATH = 'port/runtime/build/measured.profdata'
PROFILE_MAGIC = b'\xfflprofi\x81'
TEXT_ONLY_MAGIC = ('.md', '.txt', '.tsv', '.csv', '.yaml', '.yml', '.toml', '.json')


def repo_path(path):
    """The path relative to the folder the check runs in (the top of the tree), with forward slashes."""
    try:
        path = os.path.relpath(os.path.abspath(path))
    except ValueError:  # on another drive: never the allowed path
        pass
    return path.replace('\\', '/')


def k_name_allowed(path, data, start, end):
    """True only for SDK 0.12's name of the table (the letter k, then the table name, as one whole name) in the
    one header that may declare it, when that header holds no table row and takes the name from PPCImageConfig."""
    return (repo_path(path) == K_NAME_PATH
            and start >= 1 and data[start - 1:start] == b'k'
            and not IDENTIFIER_CHAR.fullmatch(data[max(start - 2, 0):start - 1] or b' ')
            and not IDENTIFIER_CHAR.fullmatch(data[end:end + 1] or b' ')
            and K_NAME_SOURCE in data
            and not TABLE_ROW.search(data))


def generated_problems(path, data):
    """The markers of the recompiler's generated code in the bytes of one file."""
    problems = []
    for marker in GENERATED:
        for match in re.finditer(re.escape(marker), data):
            # The harness defines these macros itself. Their use in a function body is still forbidden.
            if re.fullmatch(rb'[ \t]*#[ \t]*define[ \t]+',
                            data[data.rfind(b'\n', 0, match.start()) + 1:match.start()]):
                continue
            if marker == TABLE_NAME and k_name_allowed(path, data, match.start(), match.end()):
                continue
            problems.append("contains the recompiler's generated code (%s)" % marker.decode())
            break
    return problems


def tracked(include_untracked=False):
    args = ['git', 'ls-files', '-z']
    if include_untracked:
        args += ['--cached', '--others', '--exclude-standard']
    out = subprocess.run(args, capture_output=True, check=True).stdout
    return [p for p in out.decode().split('\0') if p]


def check(path):
    problems = []
    name = os.path.basename(path)
    ext = os.path.splitext(name)[1].lower()
    if ext in FORBIDDEN_EXT:
        problems.append('forbidden file type %s' % ext)
    if FORBIDDEN_NAME.match(name):
        problems.append('forbidden file name')
    if not os.path.isfile(path):
        return problems
    size = os.path.getsize(path)
    is_profile = repo_path(path) == PROFILE_PATH
    if size > MAX_SIZE and path.replace('\\', '/') not in SIZE_ALLOWED and not is_profile:
        problems.append('file is %d bytes (limit %d; game data is large)' % (size, MAX_SIZE))
    with open(path, 'rb') as f:
        head = f.read(4096)
        f.seek(0)
        data = f.read(min(size, 4_000_000))
    if is_profile and not head.startswith(PROFILE_MAGIC):
        problems.append('is not a profile that LLVM wrote')
    for magic, what in MAGICS:
        if head.startswith(magic) and not path.lower().endswith(TEXT_ONLY_MAGIC):
            problems.append('starts like a %s' % what)
    problems += generated_problems(path, data)
    return problems


def self_test():
    """Tests of the one place where SDK 0.12's table name may stand (task T-0259). In memory: no file is written."""
    name = b'k' + TABLE_NAME
    header = (b'#pragma once\nextern const rex::PPCImageInfo PPCImageConfig;\n'
              b'inline constinit const PPCFuncMapping *const &' + name + b' = ' + K_NAME_SOURCE + b';\n')
    table = (b'const PPCFuncMapping ' + name + b'[] = {\n    { 0x82160000, sub_82160000 },\n'
             b'    { 0, nullptr },\n};\n')
    table_010 = table.replace(name, TABLE_NAME)
    cases = [
        ('the header passes in the allowed path', K_NAME_PATH, header, True),
        ('the header fails in another path', 'port/reborn/include/rex/ppc/func.h', header, False),
        ('the header fails in a folder that ends like the allowed path',
         'src/x/' + K_NAME_PATH, header, False),
        ('the name fails in a source file', 'port/reborn/src/crash_report.cpp', b'auto *m = ' + name + b';\n',
         False),
        ('a table of SDK 0.12 fails in the allowed path', K_NAME_PATH, table, False),
        ('the header with a table of SDK 0.12 fails in the allowed path', K_NAME_PATH, header + table, False),
        ('a table row without spaces fails in the allowed path', K_NAME_PATH,
         header + b'{0x82160000,sub_82160000},\n', False),
        ('a table of SDK 0.10 fails in the allowed path', K_NAME_PATH, header + table_010, False),
        ('a table of SDK 0.10 fails in another path', 'port/x.cpp', table_010, False),
        ('the name of SDK 0.10 fails in the allowed path', K_NAME_PATH, header.replace(name, TABLE_NAME), False),
        ('a longer name that ends in the k name fails', K_NAME_PATH, header.replace(name, b'x' + name), False),
        ('a longer name that starts with the k name fails', K_NAME_PATH, header.replace(name, name + b'2'), False),
        ('the k name not taken from PPCImageConfig fails', K_NAME_PATH,
         header.replace(K_NAME_SOURCE, b'other_table'), False),
        ('the other markers still fail in the allowed path', K_NAME_PATH,
         header + b'DEFINE_REX' + b'_FUNC(sub_82160000) {}\n', False),
    ]
    bad = 0
    for what, path, data, passes in cases:
        ok = (not generated_problems(path, data)) == passes
        print(('ok    ' if ok else 'FAIL  ') + what)
        bad += not ok
    print('self test: %d of %d ok' % (len(cases) - bad, len(cases)))
    return 1 if bad else 0


def main():
    args = sys.argv[1:]
    if args == ['--self-test']:
        return self_test()
    files = [arg for arg in args if arg != '--include-untracked'] or tracked('--include-untracked' in args)
    bad = 0
    for p in files:
        for problem in check(p):
            print('GAME FILE CHECK FAILED: %s: %s' % (p, problem))
            bad += 1
    if bad:
        print("\nThis repository must not contain any file of the game (see README, 'No game files').")
        return 1
    print('game file check: %d files ok' % len(files))
    return 0


if __name__ == '__main__':
    sys.exit(main())
