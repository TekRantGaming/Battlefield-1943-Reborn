"""Build the recompiled game code against our runtime (task T-0098, docs/runtime.md).

  python -I port/runtime/build/runtime_build.py compile [--side ours|compare|sdk] [--jobs N] [--only NAME ...]
  python -I port/runtime/build/runtime_build.py link    [--side ours|sdk]

The game's code comes in two forms, and BF_GAME_CODE chooses the one that every script builds and links:

  locals   (the default) SDK 0.12's generator, as Reborn 0.4.8.12 is built: the registers a function only works with are
           variables of the C++ function. local/recomp/generated-0.4.8.12
  context  SDK 0.10's generator: every register is a place in the context. local/recomp/generated

compile reads the frozen copy of the form in the main checkout. It never runs a recompiler. With --side ours no SDK
folder is on the include path, and the files each object really read are checked: one from an SDK folder fails the
build. --side sdk builds the same sources on the SDK's headers, and --side compare on ours with the one constant of
context.h put back, both for tests/compare_code.py only.

link makes a shared library of all of the game code and the runtime, with no library of the SDK. The kernel
and XAM imports are the platform tasks' work, so here each of them is a stub that stops.

Everything goes to build/runtime/, which is ignored. Windows uses Visual Studio's clang, Linux uses clang++.
"""
import argparse
import concurrent.futures
import contextlib
import ctypes
import errno
import functools
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
RUNTIME = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(RUNTIME))
sys.path[:0] = [os.path.join(ROOT, 'scripts'), HERE]
import bflib  # noqa: E402
import game_order  # noqa: E402

WINDOWS = os.name == 'nt'
OUT = os.path.join(ROOT, 'build', 'runtime', 'windows' if WINDOWS else 'linux')
INCLUDE = os.path.join(RUNTIME, 'include')
# A dependency with one of these in its path is an SDK or a library the SDK brought.
FOREIGN = re.compile(r'(?i)[/\\](sdk|src-bf|simde|spdlog|fmt|tracy|rexglue[^/\\]*)[/\\]')


# Form: (the folder of its sources in local/recomp, the Reborn build in local/ whose SDK it was made for).
FORMS = {'locals': ('generated-0.4.8.12', 'reborn-0814'), 'context': ('generated', 'reborn-048')}


def form():
    name = os.environ.get('BF_GAME_CODE') or 'locals'
    if name not in FORMS:
        raise SystemExit('BF_GAME_CODE is %r, not one of: %s' % (name, ', '.join(FORMS)))
    return name


def code_dir():
    """The generated sources of the chosen form. BF_GAME_CODE_FOLDER names another folder beside them, for a test
    (scripts/r2d/frame_fill.py)."""
    return os.path.join(bflib.local_dir(), 'recomp', os.environ.get('BF_GAME_CODE_FOLDER') or FORMS[form()][0])


def write_changed(path, text):
    data = text.encode('utf-8')
    if os.path.exists(path):
        with open(path, 'rb') as inp:
            if inp.read() == data:
                return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as out:
        out.write(data)


def generated_names():
    """SDK 0.12's names of the image description and of the function table, or none for SDK 0.10's code. The program
    knows both by the older names, which have no k at the front. No committed file may hold the table's name, so they
    are read from the generated header."""
    with open(os.path.join(code_dir(), 'bf1943_pch.h'), encoding='utf-8') as inp:
        text = inp.read()
    return re.findall(r'^extern const (?:rex::ppc::PPCImage|PPCFuncMapping) (k\w+)', text, re.M)


# SDK 0.10's code adds this to an address in every load and store on Windows. Our mapping needs no such page
# (port/platform/core/memory/native/README.md), so the build gives the macro its value of the other systems.
NO_OFFSET = '#undef REX_PHYS_HOST_OFFSET\n#define REX_PHYS_HOST_OFFSET(addr) 0u\n'
_headers = []


def generated_dir():
    """The generated headers for the code that hooks the game (port/reborn, port/app): copies in the build folder that
    suit our runtime, so that such code is the same for both forms. One folder: the last form asked for is in it."""
    if not _headers:
        folder = os.path.join(OUT, 'headers')
        for name in ('bf1943_init.h', 'bf1943_pch.h', 'bf1943_funcs.h'):
            with open(os.path.join(code_dir(), name), encoding='utf-8') as inp:
                text = inp.read()
            if name == 'bf1943_pch.h':
                for word in generated_names():
                    text = re.sub(r'\b%s\b' % word, word[1:], text)
                if form() == 'context':
                    text += '\n' + NO_OFFSET
            write_changed(os.path.join(folder, name), text)
        _headers.append(folder)
    return _headers[0]


def sdk_include():
    return os.path.join(bflib.local_dir(), FORMS[form()][1], 'sdk', 'src-bf', 'out', 'install', 'win-amd64', 'include')


def llvm_bin():
    if not WINDOWS:
        return None
    ci = os.path.join(ROOT, 'scripts', 'ci')
    if ci not in sys.path:
        sys.path.insert(0, ci)
    import check_cpp  # noqa: E402
    clang, why = check_cpp.find_msvc_clang()
    if not clang:
        raise SystemExit(why)
    return os.path.dirname(clang)


def tool(name):
    if WINDOWS:
        return os.path.join(llvm_bin(), name + '.exe')
    for cand in (os.environ.get('BF_RUNTIME_' + name.replace('-', '_').replace('+', 'X').upper()),
                 shutil.which(name + '-20'), shutil.which(name)):
        if cand:
            return cand
    raise SystemExit('%s is not on PATH' % name)


_sources = {}


def by_address():
    """Whether the game's code is built by its addresses (game_order.py), or as the generator dealt it out."""
    return form() == 'locals' and os.environ.get('BF_GAME_ORDER') != 'generator'


def generated_sources():
    """The files of the game's code."""
    kind = form(), by_address()
    if kind not in _sources:
        with open(os.path.join(code_dir(), 'sources.cmake'), encoding='utf-8') as inp:
            names = re.findall(r'\$\{CMAKE_CURRENT_LIST_DIR\}/(\S+\.cpp)', inp.read())
        _sources[kind] = [os.path.join(code_dir(), n) for n in names if not (kind[1] and '_recomp.' in n)]
        if kind[1]:
            _sources[kind] += game_order.ordered(code_dir())
    return list(_sources[kind])


def runtime_sources():
    folder = os.path.join(RUNTIME, 'src')
    return [os.path.join(folder, n) for n in sorted(os.listdir(folder)) if n.endswith('.cpp')]


def common_flags(game=False):
    # The options Reborn's build gives the recompiled code. No AVX and no FMA: both change results.
    flags = ['-O2', '-DNDEBUG', '-std=gnu++23', '-msse4.1', '-gline-tables-only']
    if WINDOWS:
        flags += ['-D_DLL', '-D_MT', '-Xclang', '--dependent-lib=msvcrt', '-g', '-Xclang', '-gcodeview',
                  '-fasync-exceptions', '-gline-tables-only', '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN']
    else:
        flags += ['-fPIC']
    return flags + profile_flags(game)


PROFILE = os.path.join(HERE, 'measured.profdata')


_one_at_a_time = threading.Lock()


def profile_flags(game=False):
    """What the players' program did in matches, for the compiler: which way each branch mostly goes, which calls are
    worth merging, which functions run at all (docs/r2d/speed.md). It changes the order and the size
    of the code, never what it computes. BF_PROFILE=make makes the program that counts, BF_PROFILE=make-ours one that counts
    everything but the game's own code (game), BF_PROFILE=none one without a profile, and BF_PROFILE=<file> takes another
    profile than measured.profdata beside this script."""
    want = os.environ.get('BF_PROFILE') or PROFILE
    if want == 'make-ours':
        want = PROFILE if game else 'make'
    if want == 'make':
        # On Linux profile_counts.cpp writes the counts itself. It writes no targets of calls and no sizes of copies, and
        # the names as they are, because not every llvm-profdata can read packed ones.
        own = [] if WINDOWS else ['-mllvm', '-disable-vp=true', '-mllvm', '-enable-name-compression=false']
        return ['-fprofile-generate', '-DBF_PROFILE_COUNTS'] + own
    if want == 'none' or not os.path.isfile(want):
        return []
    # The name of the copy says what is in it, so that another profile has everything compiled again. Code that no
    # match has run stays fast code (pgso), and code that has changed since the profile is compiled without it.
    copy = os.path.join(OUT, 'profile', _content(want)[0][:16] + '.profdata')
    with _one_at_a_time:  # every thread that compiles asks
        if not os.path.isfile(copy):
            os.makedirs(os.path.dirname(copy), exist_ok=True)
            shutil.copyfile(want, copy + '.%d' % os.getpid())
            os.replace(copy + '.%d' % os.getpid(), copy)
    said = ['-Wno-error=backend-plugin']  # _note_fit reads it
    return ['-fprofile-use=' + copy, '-Wno-profile-instr-unprofiled', '-Wno-profile-instr-out-of-date'] + said + [
        '-mllvm', '-pgso=false']


CHANGED = re.compile(r'function control flow change detected \(hash mismatch\) (\S+) Hash = \d+ up to (\d+) count discarded')


def _note_fit(target, said):
    """Which functions of an object have changed since the profile was made, and how often the lines of each ran then: their counts
    are left aside. Into target.fit."""
    found = sorted({(int(count), name) for name, count in CHANGED.findall(said)}, reverse=True)
    if found:
        with open(target + '.fit', 'w', encoding='utf-8') as out:
            out.write(''.join('%d %s\n' % one for one in found))


def profile_fit(objects):
    """A line for the log of a link: what of these objects was compiled without its counts, the busiest first."""
    lost = set()
    for target in objects:
        if os.path.isfile(target + '.fit'):
            with open(target + '.fit', encoding='utf-8') as inp:
                lost |= {(int(line.split()[0]), line.split()[1]) for line in inp}
    busy = sorted((one for one in lost if one[0] >= 1000000), reverse=True)
    return 'profile: %d functions have changed since it was made and have no counts, %d of them busy%s' % (
        len(lost), len(busy), ': ' + ', '.join('%s (%d million)' % (name[:80], count // 1000000) for count, name in busy[:8]) if busy else '')


def split_flags():
    """What every file but the game's own code is compiled with: each function and each table in a section of its own. The
    program's link then leaves out what nothing reaches (app_build.py, /opt:ref, on Linux --gc-sections)."""
    return ['-ffunction-sections', '-fdata-sections'] if WINDOWS or linux_has('sections') else []


def linux_has(step):
    """Whether the Linux build takes one of the steps of docs/r2d/linux-speed.md. BF_LINUX_WITHOUT=order,sections builds without
    those two, to compare both ways. Each step is on, but for that. Windows never asks."""
    return not WINDOWS and step not in os.environ.get('BF_LINUX_WITHOUT', '').split(',')


def side_flags(side):
    if side == 'ours':
        return ['-I' + INCLUDE]
    if side == 'compare':
        return ['-I' + INCLUDE, '-DBF_RUNTIME_COMPARE_CODE']
    flags = ['-DSPDLOG_COMPILED_LIB', '-DSPDLOG_FMT_EXTERNAL', '-isystem', sdk_include()]
    if form() == 'locals':
        # The SDK's functions are in its libraries. Called without the import table, as ours are, the code of both
        # sides can be compared, and the test can answer them in the SDK's place.
        direct = os.path.join(OUT, 'locals_sdk', 'direct_calls.h')
        write_changed(direct, '#include <rex/platform.h>\n#undef REX_API\n#define REX_API\n'
                              '#undef REX_PPC_API\n#define REX_PPC_API\n')
        flags += ['-DREX_PHYSICAL_OFFSET_IN_CODE=0', '-include', direct]
    return flags


# The objects of the game's code, as the map of a link names them: by address, and as the generator dealt it out.
GAME_OBJECT = re.compile(r'bf1943_(?:code|recomp)\.')


def is_game_code(source):
    folder = os.path.normcase(os.path.dirname(source))
    return folder == os.path.normcase(code_dir()) or folder == os.path.normcase(os.path.dirname(generated_sources()[-1]))


# ---- the game's functions that a hook replaces ----
#
# The generator makes every function of the game replaceable, and what may be replaced cannot be merged into its callers.
# hooked.txt names those that a hook of Reborn's or ours really replaces, or whose own body one of them calls by the
# name __imp__sub_X. All others are plain functions (rex/ppc/recompiled_code.h). The link knows better than the list:
# add_hooked takes what is new into it, and the files that hold those functions are compiled again.

HOOKED = os.path.join(HERE, 'hooked.txt')


def hooked_names():
    with open(HOOKED, encoding='utf-8') as inp:
        return set(inp.read().split())


def add_hooked(names):
    """Writes the names that the list lacks into it and gives them back."""
    new = sorted(set(names) - hooked_names())
    if new:
        write_changed(HOOKED, '\n'.join(sorted(hooked_names() | set(new))) + '\n')
    return new


def declared_functions():
    """The names of all functions of the game, from the generated headers."""
    names = set()
    for name in os.listdir(code_dir()):
        if name.endswith('.h'):
            with open(os.path.join(code_dir(), name), encoding='utf-8') as inp:
                names.update(re.findall(r'DECLARE_REX_FUNC\((\w+)\)', inp.read()))
    return {name for name in names if not name.startswith('__imp__')}


def held_in(source):
    """The functions of the game whose body a file of its code holds: those it defines, and the copies of others."""
    with open(source, encoding='utf-8') as inp:
        return re.findall(r'^(?:DEFINE|COPY)_REX_FUNC\((\w+)\)', inp.read(), re.M)


def hooks_header(source):
    """The header with the hooked functions of a file of the game's code. It says nothing of others, so that a new hook
    has only the files compiled again that hold the function."""
    name = os.path.splitext(os.path.basename(source))[0]
    path = os.path.join(OUT, form(), 'hooks', name + '.h')
    hooked = hooked_names()
    write_changed(path, ''.join('#define BF_HOOKED_%s ~, 1\n' % n for n in held_in(source) if n in hooked))
    return path


def game_flags(side):
    """What only the game's own code is compiled with."""
    if form() == 'context':
        if side == 'sdk':
            return []
        prefix = os.path.join(OUT, 'context', 'no_offset.h')
        pch = os.path.join(code_dir(), 'bf1943_pch.h').replace('\\', '/')
        write_changed(prefix, '#include "%s"\n%s' % (pch, NO_OFFSET))
        return ['-include', prefix]
    # Each load and store of the game is volatile, and with Microsoft's volatile, clang's default on Windows, each load
    # also holds back every access after it and each store every access before it. The game has barriers of its own, and
    # the processor keeps loads and stores in order. Reborn 0.4.8.12 compiles its code so too: 5% fewer instructions.
    flags = ['-I' + code_dir()] + (['-fno-ms-volatile'] if WINDOWS else [])
    return flags + ([] if side == 'sdk' else ['-D%s=%s' % (word, word[1:]) for word in generated_names()])


def object_path(side, source):
    """build/runtime/<system>/ours has the runtime's own objects, and the game's lie in a folder for each form."""
    folder = 'ours'
    if is_game_code(source):
        folder = form() if side == 'ours' else '%s_%s' % (form(), side)
    return os.path.join(OUT, folder, os.path.splitext(os.path.basename(source))[0] + '.o')


def read_dependencies(path, tree=None):
    """The files that a .d file names, as whole paths. compiled gives a source as a path in its checkout, tree."""
    with open(path, encoding='utf-8', errors='replace') as inp:
        text = inp.read().replace('\\\n', ' ')
    text = text[text.index(': ') + 2:]
    parts = [part.replace('\\ ', ' ') for part in re.split(r'(?<!\\)\s+', text.strip())]
    return [part if os.path.isabs(part) else os.path.normpath(os.path.join(tree or ROOT, part)) for part in parts]


# ---- only what changed is compiled ----

RAN = []  # the objects that this run of a script has compiled
BORROWED = []  # and those it took from another checkout
_contents = {}


def _content(path):
    """(digest, date) of a file, read once in a run of a script, or None for a file that is not there."""
    path = os.path.normcase(os.path.abspath(path))
    if path not in _contents:
        try:
            date = os.path.getmtime(path)
            with open(path, 'rb') as inp:
                _contents[path] = hashlib.sha256(inp.read()).hexdigest(), date
        except OSError:
            _contents[path] = None
    return _contents[path]


def _made_from(target, command, tree=None):
    """(digest, newest date) of what target was made from: the command, the compiler and the content of every file in its
    .d file. None when one of them is not there."""
    program = shutil.which(command[0]) or command[0]
    try:
        names = sorted(set(read_dependencies(target + '.d', tree)))
        digest = hashlib.sha256(('%d %d' % (os.path.getsize(program), os.path.getmtime(program))).encode())
    except (OSError, ValueError):
        return None
    digest.update('\0'.join(command).encode('utf-8', 'replace'))
    more = os.environ.get('CCC_OVERRIDE_OPTIONS')  # Clang takes further options out of it (local/r2d/asan.sh): a part of
    if more:                                       # the command, or such an object would go to another checkout
        digest.update(('\0CCC_OVERRIDE_OPTIONS ' + more).encode('utf-8', 'replace'))
    newest = 0
    for name in names:
        known = _content(name)
        if known is None:
            return None
        digest.update(('\0%s\0%s' % (name, known[0])).encode('utf-8', 'replace'))
        newest = max(newest, known[1])
    return digest.hexdigest(), newest


def _trees():
    """The other checkouts of this repository that have a build folder: the main one and wt/r2d-*."""
    main = os.path.normpath(str(bflib.main_root()))
    work = os.path.join(main, 'wt')
    names = sorted(os.listdir(work)) if os.path.isdir(work) else []
    found = [main] + [os.path.join(work, name) for name in names if name.startswith('r2d-')]
    return [t for t in found if os.path.normcase(t) != os.path.normcase(ROOT) and os.path.isdir(os.path.join(t, 'build'))]


def _moved(text, old, new):
    """text with the paths under old/port, old/build and old/scripts put under new: both kinds of slash, and spaces as
    a .d file writes them."""
    for part in ('port', 'build', 'scripts'):
        for a, b in ((old, new), (old.replace(' ', '\\ '), new.replace(' ', '\\ '))):
            text = text.replace(a + '\\' + part + '\\', b + '\\' + part + '\\')
        a, b = old.replace('\\', '/'), new.replace('\\', '/')
        for a, b in ((a, b), (a.replace(' ', '\\ '), b.replace(' ', '\\ '))):
            text = text.replace(a + '/' + part + '/', b + '/' + part + '/')
    return text


def _borrow(command, target):
    """Whether target is now a copy of another checkout's object: the same command made it there, its note still holds,
    and every file it was made from has the same content here (the track sky's borrow.py)."""
    target = os.path.abspath(target)
    if not os.path.normcase(target).startswith(os.path.normcase(ROOT)):
        return False
    for tree in _trees():
        there = _moved(target, ROOT, tree)
        if there == target:
            continue
        try:
            with open(there + '.made', encoding='utf-8') as inp:
                note = inp.read()
            made = _made_from(there, [_moved(part, ROOT, tree) for part in command], tree)
            if not made or made[0] != note:
                continue
            pairs = [(_content(name), _content(_moved(name, tree, ROOT))) for name in read_dependencies(there + '.d', tree)]
            if any(one is None or other is None or one[0] != other[0] for one, other in pairs):
                continue
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with open(there + '.d', encoding='utf-8', errors='replace') as inp:
                text = _moved(inp.read(), tree, ROOT)
            shutil.copyfile(there, target)
            if os.path.exists(there + '.fit'):
                shutil.copyfile(there + '.fit', target + '.fit')
            with open(target + '.d', 'w', encoding='utf-8', newline='') as out:
                out.write(text)
            with open(there + '.made', encoding='utf-8') as inp:  # compiled takes the note away before it writes
                if inp.read() != note:
                    raise OSError('compiled again there during the copy')
            mine = _made_from(target, command)
            if not mine:
                raise OSError('a file of it is not here')
            with open(target + '.made', 'w', encoding='utf-8') as out:
                out.write(mine[0])
        except OSError:
            for old in (target + '.made', target):
                if os.path.exists(old):
                    os.remove(old)
            continue
        BORROWED.append(target)
        return True
    return False


class _Slot:
    """One of SLOTS places for a compiler on this PC, shared by every checkout, so that the tracks' builds together
    leave room for the game tests. Windows frees a place when its process ends, however it ends."""
    SLOTS = 10

    def __enter__(self):
        self.file = None
        if not WINDOWS:
            return
        import msvcrt
        folder = os.path.join(str(bflib.main_root()), 'local', 'r2d', 'compile')
        os.makedirs(folder, exist_ok=True)
        while True:
            for n in range(self.SLOTS):
                file = open(os.path.join(folder, 'slot%d.lock' % n), 'a+')
                file.seek(0)
                try:
                    msvcrt.locking(file.fileno(), msvcrt.LK_NBLCK, 1)
                    self.file = file
                    return
                except OSError:
                    file.close()
            time.sleep(0.2)

    def __exit__(self, *_):
        if self.file:
            self.file.close()


class _Same:
    """Held while one checkout compiles a file: another that needs the very same object waits for it and takes it. The
    same means the same command and the same content of the source and of what the last compile here read. `waited`
    says that somebody else had it first."""

    def __init__(self, command, target):
        self.file, self.waited, self.target, self.command = None, False, os.path.abspath(target), command

    def place(self):
        digest = hashlib.sha256('\0'.join(_moved(part, ROOT, '*') for part in self.command).encode('utf-8', 'replace'))
        try:
            names = sorted(set(read_dependencies(self.target + '.d')))
        except (OSError, ValueError):
            names = [os.path.normpath(os.path.join(ROOT, part)) for part in self.command if part.endswith(('.cpp', '.cc', '.c'))]
        for name in names:
            digest.update(('\0%s\0%s' % (_moved(name, ROOT, '*'), (_content(name) or ('',))[0])).encode('utf-8', 'replace'))
        return int.from_bytes(digest.digest()[:4], 'little') & 0x7FFFFFFF

    def __enter__(self):
        if not WINDOWS or not os.path.normcase(self.target).startswith(os.path.normcase(ROOT)):
            return self
        import msvcrt
        folder = os.path.join(str(bflib.main_root()), 'local', 'r2d', 'compile')
        os.makedirs(folder, exist_ok=True)
        self.file, place = open(os.path.join(folder, 'same.lock'), 'a+'), self.place()  # one byte of it for each file
        while True:
            self.file.seek(place)
            try:
                msvcrt.locking(self.file.fileno(), msvcrt.LK_NBLCK, 1)
                return self
            except OSError:
                self.waited = True
                time.sleep(0.3)

    def __exit__(self, *_):
        if self.file:
            self.file.close()


def own_order(items):
    """The list from a place of this checkout's own: checkouts that build the same files at the same time then begin with
    different ones and take each other's."""
    items = list(items)
    first = int.from_bytes(hashlib.sha256(os.path.normcase(ROOT).encode('utf-8')).digest()[:4], 'little')
    first = first % len(items) if items else 0
    return items[first:] + items[:first]


def free_memory():
    """The bytes Windows can still promise to programs, the memory and the page file together. None on another system."""
    if os.name != 'nt':
        return None

    class Status(ctypes.Structure):
        _fields_ = [('length', ctypes.c_ulong), ('load', ctypes.c_ulong)] + [(n, ctypes.c_ulonglong) for n in (
            'memory', 'memory_free', 'promised', 'free', 'address', 'address_free', 'extended')]
    status = Status(length=ctypes.sizeof(Status))
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status))
    return status.free


def wait_for_memory(least=10 << 30, longest=1200):
    """Before a compiler starts. With nothing left to promise any program of the PC can die, and on 23 December 2026 the
    desktop did (scripts/r2d/memory_guard.py)."""
    end = time.time() + longest
    while (free_memory() or least) < least and time.time() < end:
        time.sleep(2)


def wait_for_player(longest=3 * 3600):
    """Before a compiler starts: not while TekRantGaming plays on this PC (the tests' guard sees it and keeps the file
    player new, scripts/r2d/memory_guard.py), and not while a test measures what needs a quiet PC (scripts/r2d/weak.py
    keeps the file measuring new, some minutes each time). BF_TEST_BESIDE_PLAYER=1: beside a player too, on their word
    of 31 December 2026, with few jobs. BF_BUILD_WAITS=0 is for a build that others wait for, with few
    jobs: it starts compilers beside a measurement as well."""
    global _notes
    _notes = _notes or os.path.join(str(bflib.main_root()), 'local', 'r2d')
    for name, most in (('player', longest), ('measuring', int(os.environ.get('BF_BUILD_WAITS', 900)))):
        if name == 'player' and os.environ.get('BF_TEST_BESIDE_PLAYER') == '1':
            continue
        end = time.time() + most
        while time.time() < end:
            try:
                if time.time() - os.path.getmtime(os.path.join(_notes, name)) > 20:
                    break
            except OSError:
                break
            time.sleep(3)


_notes = ''
# Compilers and links stand below every other program of the PC: those of its user, and the games that a test measures.
# BF_BUILD_PRIORITY=normal is for one build that cannot wait for a quiet PC.
QUIETLY = {}
if WINDOWS and os.environ.get('BF_BUILD_PRIORITY') != 'normal':  # Python on Linux does not know the name of the class
    QUIETLY = {'creationflags': subprocess.BELOW_NORMAL_PRIORITY_CLASS}


def _takes(lock):
    """Whether this program has the file's lock now. The system takes it back when the program ends, however it does."""
    try:
        if WINDOWS:
            import msvcrt
            lock.seek(0)
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError as e:
        return e.errno not in (errno.EACCES, errno.EAGAIN, errno.EDEADLK)  # a disk that knows no locks holds nobody up
    return True


@contextlib.contextmanager
def alone(folder=os.path.join(ROOT, 'build')):
    """One build at a time in a checkout, for the main function of each build script. Two of them write the same sources
    into build/, and one compiles what the other has only half written. The second waits here."""
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, 'one-build-%s.lock' % ('windows' if WINDOWS else 'linux')), 'a') as lock:
        if not _takes(lock):
            print('another build works in this checkout, and this one waits for its end', flush=True)
            while not _takes(lock):
                time.sleep(0.5)
        yield


_commands = threading.Lock()


def _tell(command, target, cwd):
    """For port/app/build/commands.py: a line with the command into the file BF_COMMANDS. True: it need not run."""
    path = os.environ.get('BF_COMMANDS')
    if not path:
        return False
    with _commands, open(path, 'a', encoding='utf-8') as out:
        out.write(json.dumps({'directory': cwd or os.getcwd(), 'file': command[command.index('-c') + 1], 'output': target,
                              'arguments': command}) + '\n')
    return os.path.exists(target + '.d')


@functools.lru_cache(maxsize=None)
def _folder(path):
    """A pattern for a folder at the start of a path, with both kinds of slash, and for the whole word or a slash behind."""
    parts = [re.escape(part) for part in re.split(r'[\\/]+', os.path.normpath(path))]
    return re.compile(r'[\\/]+'.join(parts) + r'(?:[\\/]+|(?=["\']|$))', re.I if WINDOWS else 0)


def from_here(word):
    """A word of a command for the compiler or the linker that runs in the checkout: names under it without its own folder,
    and with / on every system. What lies in local/, the game's code and Reborn's copy, keeps its whole name wherever that
    is: the worktrees share the main checkout's, and Clang writes a name that nowhere() cuts otherwise than a short one."""
    if _folder(bflib.local_dir()).search(word):
        return word.replace('\\', '/')
    here = _folder(ROOT)
    if not here.search(word):
        return word
    word = here.sub('', word).replace('\\', '/') or '.'
    return word + '.' if word in ('-I', '-isystem') else word


def nowhere():
    """What a compiler gets so that an object says nothing of the folder it was made in: the names in it for a crash
    report, for the profiler and of __FILE__ begin in the checkout. So two checkouts make the same program and the same
    PDB, and a second person can prove a release (docs/r2d/speed.md)."""
    return ['-fdebug-compilation-dir=.', '-ffile-reproducible',
            '-ffile-prefix-map=%s=local' % bflib.local_dir().replace('\\', '/')] + (
                ['-Xclang', '-gno-codeview-command-line'] if WINDOWS else [])


def _from_the_root(command, cwd):
    """(the command, its folder) without the checkout's own folder. Clang puts the source's path, as the command has it,
    into the name of each function that a file keeps for itself, and the profile finds a function by that name. With whole
    paths those of our own code had counts in the one checkout that had measured alone."""
    at = command.index('-c') + 1 if '-c' in command else 0
    source = os.path.normpath(command[at])
    if not at or not (_folder(ROOT).match(source) or _folder(bflib.local_dir()).match(source)) or (cwd or ROOT) != ROOT:
        return command, cwd
    command = command[:1] + [from_here(word) for word in command[1:at] + [source] + command[at + 1:]] + nowhere()
    if WINDOWS and '-o' in command:
        command += ['-Xclang', '-object-file-name=' + command[command.index('-o') + 1]]
    return command, ROOT


def compiled(command, target, cwd=None):
    """Run a compile command that writes target and target.d. Nothing runs, and None comes back, when the same command
    made target and no file it read has another content since, or when another checkout has such an object: it is
    copied. Dates do not count: the stage is written anew each time. The note of it is target.made.
    BF_COMPILE_ALL=1 compiles every file."""
    if _tell(command, target, cwd):
        return None
    command, cwd = _from_the_root(command, cwd)
    note = target + '.made'
    if os.environ.get('BF_COMPILE_ALL') != '1':
        if os.path.exists(target) and os.path.exists(note):
            now = _made_from(target, command)
            with open(note, encoding='utf-8') as inp:
                if now and inp.read() == now[0]:
                    return None
        if _borrow(command, target):
            return None
    with _Same(command, target) as same:
        if same.waited and os.environ.get('BF_COMPILE_ALL') != '1' and _borrow(command, target):
            return None
        for old in (note, target, target + '.fit'):
            if os.path.exists(old):
                os.remove(old)
        for _ in range(3):
            with _Slot():
                wait_for_player()
                wait_for_memory()
                with open(target + '.d', 'w'):  # the disk's clock, not ours: WSL's was a second behind it, and no object got a note
                    pass
                began = os.path.getmtime(target + '.d')
                result = subprocess.run(command, capture_output=True, text=True, errors='replace', cwd=cwd, **QUIETLY)
            said = result.stderr + result.stdout
            # Again only without memory, or when the guard of the memory stopped it, which leaves no error, at most warnings.
            if not result.returncode or ('error:' in said and 'out of memory' not in said):
                break
        if result.returncode and 'error:' not in said:  # an empty message must never pass for a file that compiled
            result.stderr = 'the compiler ended without a word of an error (%d), three times: build again\n%s' % (
                result.returncode, result.stderr)
        RAN.append(target)
        if not result.returncode:
            _note_fit(target, said)
            now = _made_from(target, command)
            if now and now[1] < began - 0.05:  # a file written during the compile: no note, so the next run compiles again
                with open(note, 'w', encoding='utf-8') as out:
                    out.write(now[0])
    return result


def foreign_files(deps):
    return [d for d in deps if FOREIGN.search(d) and not d.replace('\\', '/').startswith(INCLUDE.replace('\\', '/'))]


def compile_file(cxx, side, source):
    obj = object_path(side, source)
    os.makedirs(os.path.dirname(obj), exist_ok=True)
    dep = obj + '.d'
    args = [cxx] + common_flags(is_game_code(source)) + side_flags(side) + (game_flags(side) if is_game_code(source) else split_flags())
    if is_game_code(source) and side == 'ours' and by_address():
        args += ['-DBF_HOOKED_ONLY', '-include', hooks_header(source)]
    r = compiled(args + ['-MD', '-MF', dep, '-c', source, '-o', obj], obj)
    if r and r.returncode:
        return source, (r.stderr or r.stdout)[:4000]
    if side != 'sdk':
        found = foreign_files(read_dependencies(dep))
        if found:
            return source, 'reads a file of the SDK: %s' % ', '.join(sorted(set(found))[:5])
    return source, None


def command_compile(args):
    sources = generated_sources() + (runtime_sources() if args.side == 'ours' else [])
    if args.only:
        sources = [s for s in sources if os.path.basename(s) in args.only]
    cxx = tool('clang++')
    side_flags(args.side), game_flags(args.side)  # these write the header the compiles share, before they start
    if args.side == 'ours' and by_address():  # and these one for each file: an object newer than all it read counts as made
        for source in sources:
            if is_game_code(source):
                hooks_header(source)
    began = time.time()
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for source, error in pool.map(lambda s: compile_file(cxx, args.side, s), own_order(sources)):
            if error:
                failed += 1
                print('FAILED %s\n%s' % (os.path.basename(source), error))
    print('compile %s, the form %s: %d of %d files ok, %d of them compiled now, %d taken from another checkout, %.0f s'
          % (args.side, form(), len(sources) - failed, len(sources), len(RAN), len(BORROWED), time.time() - began))
    return 1 if failed else 0


def objects(side):
    return [object_path(side, s) for s in generated_sources() + (runtime_sources() if side == 'ours' else [])]


def import_names(paths):
    """The kernel and XAM imports: declared by the generated headers, and defined by no object."""
    declared = set()
    for name in os.listdir(code_dir()):
        if name.endswith('.h') and '_funcs' in name:
            with open(os.path.join(code_dir(), name), encoding='utf-8') as inp:
                declared.update(re.findall(r'\((__imp__[A-Za-z0-9_]+)\);', inp.read()))
    undefined, defined = set(), set()
    response = os.path.join(OUT, 'nm.rsp')
    with open(response, 'w', encoding='utf-8') as out:
        out.write('\n'.join('"%s"' % p.replace('\\', '/') for p in paths))
    r = subprocess.run([tool('llvm-nm'), '--extern-only', '@' + response], capture_output=True, text=True,
                       check=True)
    for line in r.stdout.splitlines():
        part = line.split()
        if len(part) >= 2 and not line.rstrip().endswith(':'):
            (undefined if part[-2] in ('U', 'u') else defined).add(part[-1])
    return sorted((undefined - defined) & declared)


def write_imports(side, names):
    path = os.path.join(OUT, side, 'imports.cpp')
    with open(path, 'w', encoding='utf-8', newline='\n') as out:
        out.write('#include <cstdint>\n#include <cstdio>\n#include <cstdlib>\nstruct PPCContext;\n')
        for name in names:
            out.write('extern "C" void %s(PPCContext &, std::uint8_t *) '
                      '{ std::fputs("import not bound: %s\\n", stderr); std::abort(); }\n' % (name, name))
    return path


def link_shared(side, target, extra_sources, extra_flags=()):
    """One shared library of all the game code of a side, and the sources given."""
    parts = objects(side)
    extras = []
    cxx = tool('clang++')
    for source in extra_sources:
        obj = os.path.join(OUT, side, 'extra_%s.o' % os.path.splitext(os.path.basename(source))[0])
        flags = common_flags() + side_flags(side) + ['-I' + generated_dir(), '-Wno-return-type-c-linkage']
        subprocess.run([cxx] + flags + list(extra_flags) + ['-c', source, '-o', obj], check=True)
        extras.append(obj)
    response = os.path.join(OUT, side, os.path.basename(target) + '.rsp')
    with open(response, 'w', encoding='utf-8') as out:
        out.write('\n'.join('"%s"' % p.replace('\\', '/') for p in parts + extras))
    args = [cxx, '-shared', '-fuse-ld=lld', '-o', target, '@' + response]
    if WINDOWS:
        args += ['-nostdlib', '-nostartfiles', '-lmsvcrt', '-lucrt', '-lvcruntime', '-lmsvcprt', '-lkernel32',
                 '-loldnames', '-Xlinker', '/pdb:' + os.path.splitext(target)[0] + '.pdb']
    else:
        args += ['-Wl,-z,defs', '-Wl,-Bsymbolic', '-lm', '-lpthread']
    r = subprocess.run(args, capture_output=True, text=True, errors='replace', **QUIETLY)
    if r.returncode:
        print((r.stderr or r.stdout)[:8000])
    return r.returncode


def command_link(args):
    names = import_names(objects(args.side))
    imports = write_imports(args.side, names)
    target = os.path.join(OUT, 'bf1943_code_%s%s' % (args.side, '.dll' if WINDOWS else '.so'))
    code = link_shared(args.side, target, [imports])
    if code == 0:
        with open(os.path.join(OUT, 'link_%s.json' % args.side), 'w', encoding='utf-8') as out:
            json.dump({'imports': names}, out, indent=1)
        print('link %s: ok, %d imports to bind, %d bytes: %s' % (args.side, len(names), os.path.getsize(target),
                                                                 target))
    return code


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    for name, run in (('compile', command_compile), ('link', command_link)):
        p = sub.add_parser(name)
        p.add_argument('--side', choices=('ours', 'compare', 'sdk') if name == 'compile' else ('ours', 'sdk'),
                       default='ours')
        p.add_argument('--jobs', type=int, default=max(2, (os.cpu_count() or 8) // 2 - 2))
        p.add_argument('--only', nargs='*')
        p.set_defaults(run=run)
    args = parser.parse_args()
    with alone():
        return args.run(args)


if __name__ == '__main__':
    sys.exit(main())
