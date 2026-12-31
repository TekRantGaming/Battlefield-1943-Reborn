"""Shared helpers for the Battlefield 1943 decomp tools.

Paths: every tool works from any checkout, the main one or an agent worktree under wt/. Data that is game
content (the image, the recompiler's C++, the Ghidra project) lives only in the main checkout's local/ folder,
which git ignores. BF_LOCAL overrides that folder.
"""
import csv
import functools
import os
import re
import stat
import struct

BASE = 0x82000000
TITLE_ID = '5841097E'
IMAGE_SHA256 = 'dd9e0619d61934bfbc61d9f4c6aac69b53db143cea86c0132a0a18bdfc82bad5'
XEX_SHA256 = '5d75898fe98f29279c6f2595bd405e9c9a240d96d5339dfd31c693c3020d3a37'

# Section table of default.xex as XEXLoaderWV maps it (docs/executable.md).
SECTIONS = [
    ('.rdata', 0x82000600, 0x001126BC),
    ('.pdata', 0x82112E00, 0x00040E70),
    ('BINKBSS', 0x82153E00, 0x000028F8),
    ('.text', 0x82160000, 0x0089BA48),
    ('ctr', 0x829FBC00, 0x0009DDA4),
    ('BINK', 0x82A99A00, 0x000107BC),
    ('.data', 0x82AB0000, 0x00276E0C),
    ('fieldinf', 0x82D27000, 0x0002BA40),
    ('typeinfo', 0x82D52C00, 0x0001EE5C),
    ('.tls', 0x82D71C00, 0x0000002D),
    ('.XBMOVIE', 0x82D71E00, 0x0000000C),
    ('BINKDATA', 0x82D72000, 0x00003D88),
    ('.edata', 0x82D80000, 0x00006C99),
    ('.idata', 0x82D90000, 0x000004FE),
    ('.XBLD', 0x82DA0000, 0x000000C0),
    ('.reloc', 0x82DA0200, 0x000A477C),
]
CODE_SECTIONS = ('.text', 'ctr', 'BINK')
DATA_SECTIONS = ('.rdata', '.data', 'fieldinf', 'typeinfo', 'BINKDATA')

FIELDS = ['address', 'size', 'name', 'system', 'chunk', 'status', 'owner']
STATUSES = ('unknown', 'named', 'decompiled', 'verified')

# Systems that are not DICE's own code. They are counted apart from the game percentage (docs/PLAN.md).
LIBRARY_SYSTEMS = ('xdk', 'imports', 'runtime')
# Decision of 21 Nov 2026: only the rendering pipeline is decompiled. These systems are its code: DICE's
# renderer, terrain and water, particles, weather rendering, decals, and the Xbox Direct3D library they draw
# through (D3D, D3DX, XGraphics). Every other system is parked: not decompiled (docs/PLAN.md).
RENDER_SYSTEMS = ('render', 'terrain', 'emitter', 'weather', 'd3d')
MIDDLEWARE_SYSTEMS = ('havok', 'granny', 'rwaudio', 'apt', 'lua', 'zlib', 'libpng', 'libjpeg', 'bink', 'ea',
                      'spread')
# Every other system name in data/systems.tsv is DICE's own code (game, core, render, physics glue, ...).
SPECIAL_SYSTEMS = ('init', 'online', 'unknown')


def in_scope(system):
    return system in RENDER_SYSTEMS


def is_dice(system):
    return system not in LIBRARY_SYSTEMS + MIDDLEWARE_SYSTEMS + SPECIAL_SYSTEMS


def repo_root():
    """The checkout this script file belongs to (the main checkout or a worktree)."""
    return os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


class MainRootError(RuntimeError):
    """The main checkout of a worktree cannot be worked out. The worktree is never the answer instead."""


def main_root():
    """The main checkout, also when called from a worktree: the parent of the shared .git folder.

    Read from git's own files with no process (T-0116), once in the life of the process. A folder with no .git
    belongs to the checkout around it, and is its own root when there is none. MainRootError when a link is
    broken or cannot be read. The path has forward slashes, as git writes it.
    """
    return _find_main(repo_root())


@functools.lru_cache(maxsize=None)
def _find_main(root):
    here = os.path.realpath(root)
    while True:
        dot = os.path.join(here, '.git')
        try:
            if stat.S_ISREG(os.stat(dot).st_mode):
                return _follow_link(dot) or root
            os.stat(os.path.join(dot, 'objects'))
            return here.replace(os.sep, '/')
        except FileNotFoundError:          # no .git here, or an empty folder of that name, which git passes over
            parent = os.path.dirname(here)
            if parent == here:
                return root
            here = parent
        except OSError as e:
            raise MainRootError('cannot read %s, so the main checkout is unknown: %s' % (dot, e)) from e


def _follow_link(dot):
    """The main checkout that a .git file leads to. None for a submodule, which is its own checkout."""
    def broken(why):
        return MainRootError('cannot work out the main checkout from %s: %s' % (dot, why))

    try:
        with open(dot, encoding='utf-8') as f:
            key, _, target = f.read().partition(':')
        target = target.strip()
        if key != 'gitdir' or not target:
            raise broken('it has no "gitdir: <path>" line')
        if os.name != 'nt' and re.match(r'[A-Za-z]:/', target):      # WSL reads a link that git for Windows wrote
            target = '/mnt/%s%s' % (target[0].lower(), target[2:])
        gitdir = os.path.realpath(os.path.join(os.path.dirname(dot), target))
        os.stat(gitdir)
        linked, common = True, gitdir
        try:
            with open(os.path.join(gitdir, 'commondir'), encoding='utf-8') as f:
                common = os.path.realpath(os.path.join(gitdir, f.read().strip()))
        except FileNotFoundError:
            linked = os.path.basename(os.path.dirname(gitdir)) == 'worktrees'
        if os.path.basename(common) == '.git':
            os.stat(os.path.join(common, 'objects'))
            return os.path.dirname(common).replace(os.sep, '/')
    except (OSError, ValueError) as e:
        raise broken(e) from e
    if linked:
        raise broken('%s is not the .git folder of a checkout' % common)
    return None


def local_dir():
    return os.environ.get('BF_LOCAL') or os.path.join(main_root(), 'local')


def cache_dir():
    path = os.path.join(local_dir(), 'cache')
    os.makedirs(path, exist_ok=True)
    return path


def generated_dir():
    return os.path.join(local_dir(), 'recomp', 'generated')


def section(name):
    for n, va, size in SECTIONS:
        if n == name:
            return va, va + size
    raise KeyError(name)


def section_of(addr):
    for n, va, size in SECTIONS:
        if va <= addr < va + size:
            return n
    return ''


def is_code(addr):
    return section_of(addr) in CODE_SECTIONS


class Image:
    """The decrypted memory image (local/image.bin): file offset = address minus 0x82000000, big endian."""

    def __init__(self, path=None):
        self.path = path or os.path.join(local_dir(), 'image.bin')
        with open(self.path, 'rb') as f:
            self.data = f.read()
        self.end = BASE + len(self.data)

    def has(self, addr, n=1):
        return BASE <= addr and addr + n <= self.end

    def u8(self, addr):
        return self.data[addr - BASE]

    def u16(self, addr):
        return struct.unpack_from('>H', self.data, addr - BASE)[0]

    def u32(self, addr):
        return struct.unpack_from('>I', self.data, addr - BASE)[0]

    def f32(self, addr):
        return struct.unpack_from('>f', self.data, addr - BASE)[0]

    def f64(self, addr):
        return struct.unpack_from('>d', self.data, addr - BASE)[0]

    def bytes(self, addr, n):
        return self.data[addr - BASE:addr - BASE + n]

    def cstr(self, addr, minlen=4, maxlen=400):
        """The printable NUL terminated string that starts at addr, or '' when there is none."""
        if not self.has(addr, minlen + 1):
            return ''
        o = addr - BASE
        end = self.data.find(b'\0', o, o + maxlen)
        if end < 0 or end - o < minlen:
            return ''
        raw = self.data[o:end]
        for c in raw:
            if c < 0x20 and c not in (9, 10, 13) or c >= 0x7F:
                return ''
        return raw.decode('latin1')

    def pdata(self):
        """Every .pdata entry as (start, end): the exact extent of each function that has unwind data."""
        lo, hi = section('.pdata')
        out = []
        for va in range(lo, hi - 7, 8):
            begin, packed = struct.unpack_from('>II', self.data, va - BASE)
            if begin:
                out.append((begin, begin + ((packed >> 8) & 0x3FFFFF) * 4))
        out.sort()
        return out


def read_functions(path=None):
    """functions.csv as a list of dict rows, in file order (sorted by address)."""
    path = path or os.path.join(repo_root(), 'functions.csv')
    with open(path, encoding='utf-8', newline='') as f:
        return list(csv.DictReader(f))


def write_functions(rows, path=None):
    path = path or os.path.join(repo_root(), 'functions.csv')
    with open(path, 'w', encoding='utf-8', newline='') as f:
        w = csv.DictWriter(f, fieldnames=FIELDS, lineterminator='\n')
        w.writeheader()
        w.writerows(rows)


def addr_text(addr):
    return '0x%08X' % addr


def parse_addr(text):
    text = text.strip()
    if text.lower().startswith('0x'):
        text = text[2:]
    return int(text, 16)


def recomp_table():
    """The recompiler's function table: [(address, symbol)], every function it translated plus the import thunks."""
    path = os.path.join(generated_dir(), 'bf1943_init.cpp')
    with open(path, encoding='utf-8', errors='replace') as f:
        text = f.read()
    return [(int(a, 16), s) for a, s in re.findall(r'\{ 0x([0-9A-F]{8}), (\w+) \}', text)]


def toml_function_ends():
    """Function ends the recomp project declared by hand (overrides.toml, missing_funcs.toml)."""
    ends = {}
    for name in ('overrides.toml', 'missing_funcs.toml'):
        path = os.path.join(local_dir(), 'recomp', name)
        if not os.path.exists(path):
            continue
        with open(path, encoding='utf-8') as f:
            for a, e in re.findall(r'0x([0-9A-Fa-f]{8})\s*=\s*\{\s*end\s*=\s*0x([0-9A-Fa-f]{8})', f.read()):
                ends[int(a, 16)] = int(e, 16)
    return ends
