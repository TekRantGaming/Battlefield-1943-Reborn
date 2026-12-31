"""T-0020: engine functions that may read or write the Direct3D device's memory themselves, without a call.

    python -I port/renderer/tools/d3d_engine_access.py [out.tsv]

A native renderer that answers the library's calls must also answer what the engine does to the device's
memory directly. This scan lists candidates: functions outside the library (0x82160000 to 0x821805F0) that call
a library entry point of data/platform.tsv (group d3d) and, in the same function, load or store at an offset that
is a device field of d3d_touches.py's table at 1152 or more (fetch constants and up), or use a 64 bit load or
store at 0 to 40 (the dirty masks). Bases set by lis (globals and constants) are left out. The base register is
not followed further, so a hit is a candidate, not a proof: an engine object with a field at the same offset
gives a false hit. Read each one before relying on it.

Output columns: address, name, sites (instructions that hit), fields (the device fields the offsets name).
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'scripts'))
sys.path.insert(0, HERE)
import fn  # noqa: E402
import d3d_touches as t  # noqa: E402

LIB_LO, LIB_HI = 0x82160000, 0x821805F0
MEM = re.compile(r'^(\w+)\s+(?:r|f|v)\d+,(-?\d+)\((r\d+)\)')
WIDE = re.compile(r'^(ld|std|ldu|stdu)$')
BL = re.compile(r'^bl\s+0x([0-9a-fA-F]{8})')
STRONG_FROM = 1152


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, '..', 'engine_access.tsv')
    t.load_register_names()
    ctx = fn.Context()
    entries = {int(r['address'], 16) for r in fn.read_tsv(os.path.join(ROOT, 'data', 'platform.tsv'))
               if r['group'] == 'd3d' and r['kind'] == 'library'}
    callers = set()
    for e in entries:
        for c in ctx.callers(e):
            if not LIB_LO <= c < LIB_HI:
                callers.add(c)
    rows = []
    for a in sorted(callers):
        if a not in ctx.index:
            continue
        hits = []
        fields = []
        glob = set()
        for ea, text in fn.instructions(ctx, a):
            ins = text.split(';')[0].strip()
            op0 = ins.split()[0] if ins else ''
            dest = ins[len(op0):].strip().split(',')[0].strip() if ins else ''
            m = MEM.match(ins)
            if op0 == 'lis':
                glob.add(dest)
            elif op0 == 'addi' and ins.split(',')[1].strip() == dest and dest in glob:
                pass
            elif m is None and re.match(r'^r\d+$', dest) and not op0.startswith(('st', 'cmp', 'b')):
                glob.discard(dest)
            if not m:
                continue
            op, off = m.group(1), int(m.group(2))
            base_is_global = m.group(3) in glob
            if not op.startswith('st'):
                glob.discard(dest)
            if m.group(3) == 'r1' or base_is_global:
                continue
            name = None
            if WIDE.match(op) and 0 <= off <= 40 and off % 8 == 0:
                name = t.field(off)
            elif STRONG_FROM <= off < 24064:
                f = t.field(off)
                if not f.startswith('+'):
                    name = f
            if name:
                hits.append('%08X:%s' % (ea, op))
                if name not in fields:
                    fields.append(name)
        if hits:
            rows.append((a, ctx.name(a) or 'fn_%08X' % a, hits, fields))
    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        f.write('address\tname\tsites\tfields\n')
        for a, name, hits, fields in rows:
            f.write('%08X\t%s\t%s\t%s\n' % (a, name, ' '.join(hits), ' '.join(fields)))
    print('candidates', len(rows), 'of', len(callers), 'engine functions that call the library; wrote', out)


if __name__ == '__main__':
    main()
