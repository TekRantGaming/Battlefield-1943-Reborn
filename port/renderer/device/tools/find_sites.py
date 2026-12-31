"""Every way the game reaches the Direct3D device or its library that the instructions show (task T-0040, point 4).

    python -I port/renderer/device/tools/find_sites.py [--check]

Writes port/renderer/device/sites.tsv. With --check it writes nothing and fails when the table differs.
It reads the reference in local/ and keeps no code of it: a row holds one instruction as text.

Kinds of rows:
    access     a load, store or cache line operation on the device outside the library
    write      a call that returns a pointer into the command buffer, which the caller then writes
    handed     the device given to a call the trace cannot enter (through a pointer, or to an import)
    copy       the device given to a memory copy or free
    kept       the device stored in memory
    unknown    a library call whose device the trace did not know (a gap of the trace)
    no_row     a library function called from outside that port/renderer/surface.tsv does not have
"""
import re
import sys
from collections import defaultdict
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(HERE))
import bflib  # noqa: E402
import fn  # noqa: E402
import trace_device  # noqa: E402

LIBRARY = (0x82160000, 0x821805F0)
OUT = HERE.parent / 'sites.tsv'
GPU_BEGIN = 0x82180220
BEGIN_COMMAND_BUFFER = 0x82177190
CREATE_COMMAND_BUFFER = 0x82177110
# calls of the library that take the device in r3 and are not in the groups state, sampler, target, draw, cmdbuf
MORE_DEVICE_FIRST = (
    0x82160848, 0x82160850, 0x82160FF0, 0x82162FB0, 0x82162FC0, 0x82163B88, 0x821644B0, 0x82165D60, 0x82165DE0,
    0x82165EA8, 0x8216BA28, 0x8216BA68, 0x8216BA78, 0x8216BB10, 0x8216BD20, 0x82172788, 0x821734E8, 0x8217AD60,
    0x8217AE38, 0x8217B198, 0x8217B540, 0x8217B710, 0x8217B898, 0x82180200, 0x82180220, 0x821802A8)
# free, its two callees and memcpy: the device pointer is data to them
MEMORY = (0x82624D90, 0x82623970, 0x826249F8, 0x827BE2D0)
# the two getters of the state cache
GETTERS = (0x82582BA0, 0x82582BB0)
# the renderer's methods take it in r3
RENDERER_METHODS = (0x82583500, 0x8258A000)
RENDERER_INIT = 0x825927C8
DRAW_LIST = (0x82598000, 0x825BB000)
# the state cache's own method
CACHE_RESET = 0x82598E30
# the uploads of the D3DX constant table: the table's target hands them the device in r3 (read)
D3DX_UPLOADS = (
    0x828106C0, 0x828106E8, 0x82810740, 0x828107A8, 0x82810800, 0x82810828, 0x82810878, 0x82810908, 0x82810990,
    0x828109E0, 0x82810A08, 0x82810A60, 0x82810AC8, 0x82810B20, 0x82810B48, 0x82810B98, 0x82810BE8, 0x82810C78)


def read_all(index):
    """address to parsed instructions, reading each generated file once (one function at a time takes hours)."""
    by_file = defaultdict(list)
    for address, (_, name, first, last, _) in index.items():
        by_file[name].append((first, last, address))
    label = re.compile(r'loc_([0-9A-F]{8}):')
    functions = {}
    # Asked once: bflib asks git each time, and gives the worktree's own folder when that git call fails.
    folder = Path(bflib.generated_dir())
    if not folder.is_dir():
        raise SystemExit('no reference at %s: run again, git may have been busy (bflib.main_root)' % folder)
    for name, wanted in by_file.items():
        lines = (folder / name).read_text(encoding='utf-8', errors='replace').split('\n')
        for first, last, address in wanted:
            code, now = [], address
            for line in lines[first - 1:last]:
                line = line.strip()
                found = label.match(line)
                if found:
                    now = int(found[1], 16)
                elif line.startswith('// '):
                    if line[3:].strip():
                        code.append(trace_device.parse(now, line[3:]))
                    now += 4
            if code:
                functions[address] = code
    return functions


def build():
    context = fn.Context()
    surface = fn.read_tsv(str(ROOT / 'port' / 'renderer' / 'surface.tsv'))
    in_surface = {int(r['address'], 16) for r in surface}
    first = set(MORE_DEVICE_FIRST) | {int(r['address'], 16) for r in surface
                                      if r['group'] in ('state', 'sampler', 'target', 'draw', 'cmdbuf')}
    first.discard(CREATE_COMMAND_BUFFER)
    everything = read_all(context.index)
    starts = {a for a in everything if LIBRARY[0] <= a < LIBRARY[1]}
    functions = {a: c for a, c in everything.items()
                 if not LIBRARY[0] <= a < LIBRARY[1] and a in context.by_addr}
    helpers = {a for a, r in context.by_addr.items() if r['name'].startswith(('__save', '__rest'))}

    start, loads, callers, rows = set(), set(), defaultdict(set), []
    for function, code in functions.items():
        for i, (address, text, op, args) in enumerate(code):
            if args and (args[-1].startswith(('32000(', '32004(', '672(')) or
                         (op == 'addi' and args[-1] in ('32000', '32004'))):
                start.add(function)
            if op not in ('bl', 'b'):
                continue
            callee = trace_device.target(text)
            if callee in starts:
                callers[callee].add(function)
            if callee not in first:
                continue
            start.add(function)
            if callee == GPU_BEGIN:
                rows.append(('write', function, address, text))
            # the load that puts r3 before such a call gives the device. BeginCommandBuffer's comes before a
            # branch over a block that fills the other arguments, so that one looks further back.
            back = 20 if callee == BEGIN_COMMAND_BUFFER else 14
            for load, _, before, operands in reversed(code[max(0, i - back):i]):
                if before in trace_device.CALLS:
                    break
                if operands and operands[0] == 'r3' and not before.startswith(('st', 'cmp', 'b', 'mt')):
                    if before == 'lwz' and not operands[1].endswith('(r1)'):
                        loads.add(load)
                    break

    tracer = trace_device.Tracer(functions, LIBRARY, first, helpers, MEMORY, GETTERS, loads)
    tracer.seed(CACHE_RESET, 'r3', 'W')
    for function in D3DX_UPLOADS:
        tracer.seed(function, 'r3', 'D')
        start.add(function)
    for function in functions:
        renderer = RENDERER_METHODS[0] <= function < RENDERER_METHODS[1] or function == RENDERER_INIT
        if renderer:
            tracer.seed(function, 'r3', 'R')
        if renderer or DRAW_LIST[0] <= function < DRAW_LIST[1]:
            start.add(function)
    rows += tracer.run(start)
    for callee in sorted(set(callers) - in_surface):
        for function in sorted(callers[callee]):
            rows.append(('no_row', function, callee, 'called by %08X' % function))

    lines = ['kind\taddress\tfunction\truns\tinstruction']
    for kind, function, address, text in sorted(set(rows), key=lambda r: (r[0], r[2], r[1], r[3])):
        runs = 'yes' if function in context.live else 'no'
        lines.append('%s\t0x%08X\t0x%08X\t%s\t%s' % (kind, address, function, runs, text))
    return '\n'.join(lines) + '\n'


def main(argv):
    table = build()
    if '--check' in argv:
        same = OUT.exists() and OUT.read_text(encoding='utf-8') == table
        print('sites.tsv is current' if same else 'sites.tsv differs from what the tool finds')
        return 0 if same else 1
    OUT.write_text(table, encoding='utf-8', newline='\n')
    counts = defaultdict(int)
    for line in table.splitlines()[1:]:
        counts[line.split('\t')[0]] += 1
    print('wrote %s: %s' % (OUT, ', '.join('%s %d' % c for c in sorted(counts.items()))))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
