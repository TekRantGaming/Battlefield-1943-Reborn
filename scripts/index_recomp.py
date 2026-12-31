"""Index the recompiler's C++ (local/recomp/generated) so one function can be read without loading 177 MB.

Writes local/cache/fnindex.tsv: address, symbol, file, first line, last line, instruction count.
The generated C++ is a mechanical copy of the game's code. It is a local reference only and is never committed.

    python -I scripts/index_recomp.py
"""
import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bflib  # noqa: E402

DEFINE = re.compile(r'^DEFINE_REX_FUNC\((\w+)\)')
SUB = re.compile(r'^sub_([0-9A-F]{8})$')


def index_path():
    return os.path.join(bflib.cache_dir(), 'fnindex.tsv')


def build():
    gen = bflib.generated_dir()
    files = sorted(glob.glob(os.path.join(gen, 'bf1943_recomp.*.cpp')),
                   key=lambda p: int(os.path.basename(p).split('.')[1]))
    if not files:
        raise SystemExit('no generated C++ in %s (see docs/setup.md)' % gen)
    by_symbol = {s: a for a, s in bflib.recomp_table()}
    rows = []
    for path in files:
        name = os.path.basename(path)
        cur = None
        with open(path, encoding='utf-8', errors='replace') as f:
            for n, line in enumerate(f, 1):
                if cur is None:
                    m = DEFINE.match(line)
                    if m:
                        cur = [m.group(1), n, 0]
                    continue
                s = line.lstrip()
                if s.startswith('// '):
                    cur[2] += 1
                elif line.startswith('}'):
                    sym = cur[0]
                    m = SUB.match(sym)
                    addr = int(m.group(1), 16) if m else by_symbol.get(sym)
                    if addr is not None:
                        rows.append((addr, sym, name, cur[1], n, cur[2]))
                    cur = None
    rows.sort()
    with open(index_path(), 'w', encoding='utf-8', newline='\n') as f:
        f.write('address\tsymbol\tfile\tfirst\tlast\tinstructions\n')
        for r in rows:
            f.write('%08X\t%s\t%s\t%d\t%d\t%d\n' % r)
    return rows


def load():
    """address -> (symbol, file, first line, last line, instruction count). Builds the index when it is missing."""
    path = index_path()
    if not os.path.exists(path):
        build()
    out = {}
    with open(path, encoding='utf-8') as f:
        next(f)
        for line in f:
            a, sym, name, first, last, count = line.rstrip('\n').split('\t')
            out[int(a, 16)] = (sym, name, int(first), int(last), int(count))
    return out


def read_function(addr, index=None):
    """The generated C++ of one function as a list of lines (local reference, never copy it into the repo)."""
    index = index or load()
    sym, name, first, last, _ = index[addr]
    out = []
    with open(os.path.join(bflib.generated_dir(), name), encoding='utf-8', errors='replace') as f:
        for n, line in enumerate(f, 1):
            if n > last:
                break
            if n >= first:
                out.append(line.rstrip('\n'))
    return out


if __name__ == '__main__':
    rows = build()
    print('indexed %d functions, %d instructions, into %s' % (len(rows), sum(r[5] for r in rows), index_path()))
