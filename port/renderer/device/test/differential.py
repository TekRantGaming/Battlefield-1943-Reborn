"""The differential test of the native device (task T-0040).

It takes the recompiler's bodies, with the NaN rules of Level 1 (scripts/verify/nan_model.py), of the original functions from local/ into the ignored build folder, builds
differential.cpp next to them with the native device, and runs it.

Usage: python -I port/renderer/device/test/differential.py [--rounds N] [--seed N ...]
"""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'scripts' / 'verify'))
import bflib  # noqa: E402
import bfverify  # noqa: E402
import index_recomp  # noqa: E402
import nan_model  # noqa: E402

# What the test answers itself (differential.cpp): the runtime library, the allocator, the packets that have no
# stores of their own in the device, the vertex patcher, the parts of T-0044, and the start and end of the graphics chip.
STUBS = [0x827BE2D0, 0x827BEE30, 0x82377B80, 0x82377CB8, 0x827D81E0, 0x829FA7FC, 0x829FAA7C, 0x82164B58, 0x82178310, 0x821658B0,
         0x821611B0, 0x8217B898, 0x8216C468, 0x8216C6D0, 0x821647F8, 0x82179A08, 0x82179CA8, 0x82178D98,
         0x82178C40, 0x82178AC0, 0x82178A00, 0x821F8D10]
DRAW = 0x8217F868
SURFACES = [0x821723C8, 0x821724E8, 0x82176440]  # CreateTexture, CreateSurface, Release: our start and end call them


def entry_addresses():
    text = ''.join((HERE.parent / 'src' / name).read_text(encoding='utf-8')
                   for name in ('entries.h', 'render_states.h', 'samplers.h'))
    return sorted({int(a, 16) for a in re.findall(r'\b(?:0x)?(821[0-9A-F]{5})\b', text)})


def original_source(roots):
    index = index_recomp.load()
    table = bflib.recomp_table()
    by_symbol = {symbol: address for address, symbol in table}
    symbol_of = {address: symbol for address, symbol in table}
    bodies, todo, stubbed = {}, list(roots), set()
    while todo:
        address = todo.pop()
        if address in bodies or address in stubbed:
            continue
        if address in STUBS or address not in index:
            stubbed.add(address)
            continue
        body = '\n'.join(index_recomp.read_function(address, index))
        bodies[address] = nan_model.rewrite_reference(body + '\n')
        for name in re.findall(r'\b(\w+)\(ctx, base\)', body):
            if name in by_symbol:
                todo.append(by_symbol[name])
    stubbed.update(STUBS)

    lines = ['#include "rexmin.h"', 'using GuestFunction = void (*)(PPCContext&, uint8_t*);',
             'struct Original { uint32_t address; GuestFunction run; };',
             'extern "C" void bf_test_stub(uint32_t, PPCContext&, uint8_t*);',
             'extern "C" void bf_test_indirect(uint32_t, PPCContext&, uint8_t*);',
             '#undef REX_CALL_INDIRECT_FUNC',
             '#define REX_CALL_INDIRECT_FUNC(x) bf_test_indirect(uint32_t(x), ctx, base)']
    known = sorted(set(bodies) | stubbed)
    for address in known:
        symbol = symbol_of.get(address, 'sub_%08X' % address)
        lines.append('extern "C" void %s(PPCContext &ctx, uint8_t *base);' % symbol)
    for address in sorted(stubbed):
        symbol = symbol_of.get(address, 'sub_%08X' % address)
        lines.append('extern "C" void %s(PPCContext &ctx, uint8_t *base) { bf_test_stub(0x%08Xu, ctx, base); }'
                     % (symbol, address))
    for address in sorted(bodies):
        lines.append(bodies[address])
    lines.append('extern const Original g_originals[] = {')
    for address in known:
        lines.append('    {0x%08Xu, %s},' % (address, symbol_of.get(address, 'sub_%08X' % address)))
    lines += ['};', 'extern const unsigned g_original_count = %d;' % len(known), '']
    return '\n'.join(lines)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--rounds', type=int, default=2000)
    parser.add_argument('--seed', type=int, nargs='+', default=[1, 2, 3])
    opts = parser.parse_args()
    out = ROOT / 'build' / 'device'
    out.mkdir(parents=True, exist_ok=True)
    originals = out / 'originals.cpp'
    originals.write_text(original_source(entry_addresses() + [DRAW] + SURFACES), encoding='utf-8', newline='\n')
    program = out / ('differential.exe' if os.name == 'nt' else 'differential')
    sources = sorted((HERE.parent / 'src').glob('*.cpp')) + [HERE / 'differential.cpp', originals]
    command = [bfverify.default_cxx()] + bfverify.cxx_flags() + ['-DBF_DEVICE_COMPARED', '-o', str(program)]
    command += [str(s) for s in sources]
    build = subprocess.run(command, capture_output=True, text=True, errors='replace')
    if build.returncode:
        print('\n'.join(build.stderr.splitlines()[:60]))
        return 2
    worst = 0
    for seed in opts.seed:
        result = subprocess.run([str(program), str(bfverify.image_path()), str(opts.rounds), str(seed)])
        worst = max(worst, result.returncode if result.returncode >= 0 else 2)
        if result.returncode:
            print('seed %d: exit code %d' % (seed, result.returncode))
    return worst


if __name__ == '__main__':
    sys.exit(main())
