"""Paths, tools and the reference reader shared by the Level 1 harness.

Every path comes from scripts/bflib.py, so the tools work from the main checkout and from a worktree under wt/.
The C sources, headers and functions.csv belong to the checkout the script runs from. The image, the SDK
headers and the recompiler's C++ live only in the main checkout's local/ folder. Generated code goes to build/.
"""
import functools
import hashlib
import os
from pathlib import Path
import re
import shutil
import sys
import threading

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import bflib  # noqa: E402
import index_recomp  # noqa: E402

# BF_VERIFY_ROOT moves the tree of src/, include/ and functions.csv. The unit tests use it for synthetic
# trees under build/. Local inputs still come from bflib.
ROOT = Path(os.environ.get('BF_VERIFY_ROOT') or bflib.repo_root())
SOURCE_DIRS = ('src',)
# The name of the vector type of include/bf/vmx.h in LLVM IR.
VECTOR_TYPE = '%union.v128'


def root():
    return ROOT


def functions_csv():
    return ROOT / 'functions.csv'


def include_dir():
    return ROOT / 'include'


def local_dir():
    return Path(bflib.local_dir())


def image_path():
    return local_dir() / 'image.bin'


def sdk_dir():
    return local_dir() / 'sdk' / 'include'


def generated_dir():
    return Path(bflib.generated_dir())


def build_dir():
    return ROOT / 'build' / 'verify'


def shim_dir():
    return HERE / 'shim'


def default_clang():
    """BF_CLANG, then the local toolchain pack, then the first clang on PATH."""
    if os.environ.get('BF_CLANG'):
        return os.environ['BF_CLANG']
    pack = Path.home() / '.local/share/retcomm/toolchains/cmake-clang-v1/latest/bin/clang.exe'
    if pack.exists():
        return str(pack)
    return shutil.which('clang.exe') or shutil.which('clang') or 'clang'


def default_cxx(clang=None):
    clang = Path(clang or default_clang())
    name = 'clang++' + clang.suffix
    return str(clang.with_name(name))


def cxx_flags(sdk=None):
    """Flags for the copied reference functions, the glue and harness.cpp.

    The SDK headers come first. They need simde, which the local SDK copy does not hold, so the shim folder
    follows: it maps each simde name to the x86 intrinsic of the same name (shim/simde/x86/sse.h).
    """
    return ['-DBF_VERIFY_HARNESS', '-DBF_EXTERNAL_INDIRECT', '-std=c++23', '-O1', '-mavx2', '-mfma',
            '-ffp-contract=off', '-w', '-I' + str(sdk or sdk_dir()), '-I' + str(shim_dir()), '-I' + str(HERE)]


def sections():
    """Image sections as (name, start, end, writable), from the table in bflib.

    The image has no PE header, so the write flag is a list of names here. It follows the store instructions
    with a constant address in the game's code: about 3,800 into .data, 70 into typeinfo, 27 into BINKDATA
    and 2 into .XBMOVIE, none into fieldinf (docs/verify/phase0-report.md). The two zero filled Bink and
    thread sections are data too. A section that is not listed keeps the image's bytes in every input.
    Writes to it are still compared.
    """
    writable = {'.data', 'BINKBSS', 'BINKDATA', '.tls', 'typeinfo', '.XBMOVIE'}
    return [(name, start, start + size, name in writable) for name, start, size in bflib.SECTIONS]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def tree_identity(folder, pattern):
    """Names, sizes and times of a folder's files: cheap identity of a large local input."""
    rows = []
    for entry in sorted(os.scandir(folder), key=lambda e: e.name):
        if entry.is_file() and re.fullmatch(pattern, entry.name):
            stat = entry.stat()
            rows.append('%s %d %d' % (entry.name, stat.st_size, stat.st_mtime_ns))
    return digest('\n'.join(rows).encode())


def reference_identity(source):
    """What a saved result rests on: the reference, and the register contracts that say how it is compared."""
    source = Path(source)
    contracts = digest((HERE / 'register_contracts.py').read_bytes())
    if source.is_dir():
        return [str(source.resolve()), tree_identity(source, r'bf1943_recomp\.\d+\.cpp'), contracts]
    stat = source.stat()
    return [str(source.resolve()), stat.st_size, stat.st_mtime_ns, contracts]


def file_identity(path):
    stat = Path(path).stat()
    return [str(Path(path).resolve()), stat.st_size, stat.st_mtime_ns]


def image_sha256(path=None):
    with open(path or image_path(), 'rb') as source:
        return digest(source.read())


# The marker is built from pieces so that this file does not look like recompiler output to the checks.
DEFINE = 'DEFINE_REX' + '_FUNC'
START = re.compile('^' + DEFINE + r'\((?:sub_([0-9A-F]{8})|(__\w+))\) \{')


class Reference:
    """The recompiler's C++ as a source of single functions.

    A folder is the real output: 161 files, read through scripts/index_recomp.py (address, file, lines).
    A single file is a synthetic fixture of the unit tests and is scanned once. Keys are eight hex digits
    for sub_XXXXXXXX or the name of a compiler helper such as __savegprlr_28.

    One object is shared by every job thread of run_all.py, since reference() below is cached. The index, the
    scan and the file cache are each built into a local value under the lock and published in one step, so no
    thread reads a half built table. A half built index made a body look missing, and the test of its caller
    then ran the real body of a selected callee in place of a stub (task T-0032).
    """

    def __init__(self, source):
        self.source = Path(source)
        self.folder = self.source.is_dir()
        self.files = {}
        self.single = None
        self.by_key = None
        self.lock = threading.RLock()

    def index(self):
        by_key = self.by_key
        if by_key is not None:
            return by_key
        with self.lock:
            if self.by_key is None:
                if Path(bflib.generated_dir()).resolve() != self.source.resolve():
                    raise SystemExit('the reference folder must be %s (set BF_LOCAL to move it)' % bflib.generated_dir())
                by_key = {}
                for address, (symbol, name, first, last, _) in index_recomp.load().items():
                    match = re.fullmatch(r'sub_([0-9A-F]{8})', symbol)
                    by_key[match[1] if match else symbol] = (symbol, name, first, last)
                self.by_key = by_key
            return self.by_key

    def lines(self, name):
        with self.lock:
            lines = self.files.get(name)
            if lines is None:
                if len(self.files) >= 12:
                    self.files.pop(next(iter(self.files)))
                with open(self.source / name, encoding='utf-8', errors='replace') as source:
                    lines = source.read().split('\n')
                self.files[name] = lines
            return lines

    def scan(self):
        single = self.single
        if single is not None:
            return single
        with self.lock:
            if self.single is None:
                single, current, buffer = {}, None, []
                with open(self.source, encoding='utf-8', errors='replace') as source:
                    for line in source:
                        match = START.match(line)
                        if match:
                            current, buffer = (match[1] or match[2]), [line]
                            continue
                        if current:
                            buffer.append(line)
                            if line.startswith('}'):
                                single[current] = buffer
                                current = None
                self.single = single
            return self.single

    def body(self, key):
        """The lines of one function, each ending in a newline, or None."""
        if not self.folder:
            return self.scan().get(key)
        for attempt in range(2):
            by_key = self.index()
            entry = by_key.get(key)
            if not entry:
                return None
            symbol, name, first, last = entry
            lines = self.lines(name)[first - 1:last]
            if lines and lines[0].startswith('%s(%s)' % (DEFINE, symbol)) and lines[-1].startswith('}'):
                return [line + '\n' for line in lines]
            if attempt:
                break
            # The index is older than the generated files. Build it again once. When another thread has done
            # that already, the next attempt reads the index it built.
            with self.lock:
                if self.by_key is by_key:
                    index_recomp.build()
                    self.by_key, self.files = None, {}
        raise SystemExit('the reference index does not match the generated files: ' + key)

    def bodies(self, keys):
        result = {}
        for key in keys:
            body = self.body(key)
            if body:
                result[key] = body
        return result


@functools.lru_cache(maxsize=4)
def reference(source):
    return Reference(source)
