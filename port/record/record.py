"""The recorder of Level 2 (task T-0011, docs/verify/levels.md): calls of the game as files the harness replays.

  python -I port/record/record.py prepare [--list FILE | --needed]
  python -I port/record/record.py build
  python -I port/record/record.py run [--scenario wake_infantry] [--seconds N] [--tag T]
  python -I scripts/verify/level2/replay.py <calls folder of the run>

prepare: the spike set of the swap harness, or with --list each listed function that has a tagged source. With
--needed the list is the needed functions that are not a Level 1 pass (scripts/verify/level2/targets.py, the rules of
scripts/ci/progress.py), written to build/record/targets.txt. A recorded call is the original's, so a listed function
needs no Level 1 result. For each chosen function it takes the generated body from the private copy (local/reborn)
and writes a glue unit into build/record, which is ignored and never committed. In the glue each memory access of the
body keeps the bytes it finds before it runs, and each call out (direct, through a pointer, a tail call, an import)
is recorded with its target, its reply and the bytes it wrote that the function sees (bf_record.h, task T-0179). A
function with a call the glue cannot see, an access it does not know, the time base or a hook of Reborn is skipped
with the reason (build/record/functions.tsv).

build: the private copy in a build folder of its own (bf-record), through the cmake hook of port/swap/swap.py.
No function of ours is swapped in: the game runs its generated code.

run: one scenario of scripts/coverage/run.py through the copy's own run script and its game slot, windows hidden.
The files go to local/record/runs/<run>/calls of the main checkout (runs_dir()), also when the run starts in a
worktree, so they stay when the merger removes the worktree (T-0191). The folder of the swap run (run.json) goes
beside them. They are game memory: local/ is ignored and they are never committed.
"""
import argparse
import csv
import datetime
import os
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'port' / 'swap'))
import swap  # noqa: E402  (it puts scripts, scripts/verify and scripts/coverage on the path)
import bflib  # noqa: E402
import run_all  # noqa: E402

PRESET = 'bf-record'
OUT = ROOT / 'build' / 'record'
# The accesses the glue knows: the name of the macro and the bytes it touches.
LOADS = {'REX_LOAD_U8': 1, 'REX_LOAD_U16': 2, 'REX_LOAD_U32': 4, 'REX_LOAD_U64': 8}
STORES = {'REX_STORE_U8': 1, 'REX_STORE_U16': 2, 'REX_STORE_U32': 4, 'REX_STORE_U64': 8}
# Device register accesses: a plain access unless the address is a device register, which drops the file.
MM_LOADS = {'REX_MM_LOAD_U8': 1, 'REX_MM_LOAD_U16': 2, 'REX_MM_LOAD_U32': 4, 'REX_MM_LOAD_U64': 8}
MM_STORES = {'REX_MM_STORE_U8': 1, 'REX_MM_STORE_U16': 2, 'REX_MM_STORE_U32': 4, 'REX_MM_STORE_U64': 8}
# The interrupt lock touches no guest memory. The harness keeps the same depth (scripts/verify/rexmin.h).
LOCKS = {'REX_ENTER_GLOBAL_LOCK', 'REX_LEAVE_GLOBAL_LOCK', 'REX_CHECK_GLOBAL_LOCK'}
KNOWN = set(LOADS) | set(STORES) | set(MM_LOADS) | set(MM_STORES) | LOCKS | {'REX_RAW_ADDR', 'REX_CALL_INDIRECT_FUNC'}
# A call that is left after the rewrite of rewrite(): it leaves the function and the file would not show it.
CALL_OUT = re.compile(r'\bsub_[0-9A-F]{8}\s*\(|\b__imp__\w+\s*\(|\bREX_CALL_FUNC\b|setjmp|longjmp')
# The save and restore helpers of the compiler are no call out (docs/verify/README.md, "A recorded call"), by
# name or by address.
HELPER = re.compile(r'\b__(?:save|rest)(?:gpr|gprlr|fpr|vmx)_\d+\(ctx, base\)')
DIRECT = re.compile(r'\b(sub_([0-9A-F]{8})|__imp__\w+)\(ctx, base\)')
CALLED = re.compile(r'\b(\w+)\(ctx, base\)')
# dcbz and dcbzl: a block of zeros at a cache line.
ZERO_LINE = re.compile(r'memset\(\(void\*\)REX_RAW_ADDR\(([^()]*)\), 0, (\d+)\)')
PCR_STACK_TOP, PCR_STACK_END = 0x70, 0x74


def generated_bodies(folder, wanted):
    """address -> the lines between the braces of its generated definition."""
    names = {'DEFINE_REX' + '_FUNC(sub_%s) {' % a: a for a in wanted}
    found = {}
    for path in sorted(folder.glob('bf1943_recomp.*.cpp')):
        text = path.read_text(encoding='utf-8', errors='replace')
        if not any(a in text for a in wanted if a not in found):
            continue
        lines = text.split('\n')
        at = 0
        while at < len(lines):
            address = names.get(lines[at].rstrip())
            if address is None:
                at += 1
                continue
            end = at + 1
            while end < len(lines) and lines[end].rstrip() != '}':
                end += 1
            found[address] = [line.rstrip() for line in lines[at + 1:end]]
            at = end
    return found


def call_names():
    """(import name -> address, address of a save or restore helper -> name), as the harness reads them."""
    import reference_abi  # scripts/verify, put on the path by swap
    return reference_abi.imports(), reference_abi.helpers()


def rewrite(body, names=None):
    """(lines, called, reason) of one generated body for the glue. Each call out goes through bf_call, so the file
    gets its target, its reply and what it wrote. called is every function the body calls by name, call out or
    helper, for the declarations. reason is empty when the body can be recorded, else why not."""
    if body is None:
        return [], set(), 'no generated definition in the copy'
    imports, helpers = names or call_names()
    called, problems = set(), []

    def call(match):
        name, address = match[1], match[2]
        if address is None:
            address = imports.get(name)
            if address is None:
                problems.append('an import without an address in functions.csv: ' + name)
                return match[0]
        elif address in helpers:
            return match[0]
        return 'bf_call(bf_rec, ctx, base, 0x%su, %s)' % (address, name)

    lines = []
    for line in body:
        if 'REX_FUNC' + '_PROLOGUE' in line:
            continue
        if not line.lstrip().startswith('//'):
            called.update(CALLED.findall(line))
            line = DIRECT.sub(call, line)
            line = ZERO_LINE.sub(lambda m: 'memset((void*)bf_block(bf_rec, base, (u32)(%s), %s), 0, %s)'
                                 % (m[1], m[2], m[2]), line)
        lines.append(line)
    code = HELPER.sub('', '\n'.join(line for line in lines if not line.lstrip().startswith('//')))
    code = re.sub(r'\bsub_([0-9A-F]{8})\(ctx, base\)', lambda m: '' if m[1] in helpers else m[0], code)
    found = CALL_OUT.search(code)
    reason = ''
    if problems:
        reason = problems[0]
    elif found:
        reason = 'a call the glue cannot see: ' + found[0].strip()
    elif 'memset' in code.replace('memset((void*)bf_block', '') or 'memcpy' in code:
        reason = 'a block access the glue does not know'
    elif 'REX_QUERY_TIMEBASE' in code:
        reason = 'it reads the time base, which the harness does not model'
    else:
        unknown = sorted(set(re.findall(r'\bREX_[A-Z0-9_]+', code)) - KNOWN)
        if unknown:
            reason = 'an access the glue does not know: ' + ', '.join(unknown)
    return lines, called, reason


def why_not(body, names=None):
    return rewrite(body, names)[2]


def glue_head(pch='bf1943_pch.h'):
    out = ['// Made by port/record/record.py. It holds recompiler output: never committed.',
           '#include "%s"' % pch, '#include "bf_record.h"', '#include <atomic>', '',
           'namespace {',
           'const uint8_t *guest_byte(uint8_t *base, uint32_t address) {',
           '  return base + address + REX_PHYS_HOST_OFFSET(address);',
           '}',
           'inline bool bf_device(u32 a) { return a >= 0x7F000000u && a < 0x80000000u; }',
           '// The accesses as the copy makes them, taken before the macros are replaced below.',
           'inline void bf_dispatch(PPCContext &ctx, uint8_t *base, u32 target) {',
           '  REX_CALL_INDIRECT_FUNC(target);',
           '}']
    for width in (8, 16, 32, 64):
        out += ['inline u%d bf_mm_real_load%d(uint8_t *base, u32 a) { return REX_MM_LOAD_U%d(a); }'
                % (width, width, width),
                'inline void bf_mm_real_store%d(uint8_t *base, u32 a, u%d value) { REX_MM_STORE_U%d(a, value); }'
                % (width, width, width)]
    for width in (8, 16, 32, 64):
        swapped = '*(volatile u8 *)p' if width == 8 else '__builtin_bswap%d(*(volatile u%d *)p)' % (width, width)
        value = 'value' if width == 8 else '__builtin_bswap%d(value)' % width
        out += ['inline u%d bf_load%d(bf_record::Call &rec, uint8_t *base, u32 a) {' % (width, width),
                '  rec.touch(a, %d);' % (width // 8),
                '  uint8_t *p = base + a + REX_PHYS_HOST_OFFSET(a);',
                '  return %s;' % swapped, '}',
                'inline void bf_store%d(bf_record::Call &rec, uint8_t *base, u32 a, u%d value) {' % (width, width),
                '  rec.touch(a, %d, true);' % (width // 8),
                '  uint8_t *p = base + a + REX_PHYS_HOST_OFFSET(a);',
                '  *(volatile u%d *)p = %s;' % (width, value), '}',
                'inline u%d bf_mm_load%d(bf_record::Call &rec, uint8_t *base, u32 a) {' % (width, width),
                '  if (bf_device(a)) rec.drop(); else rec.touch(a, %d);' % (width // 8),
                '  return bf_mm_real_load%d(base, a);' % width, '}',
                'inline void bf_mm_store%d(bf_record::Call &rec, uint8_t *base, u32 a, u%d value) {' % (width, width),
                '  if (bf_device(a)) rec.drop(); else rec.touch(a, %d, true);' % (width // 8),
                '  bf_mm_real_store%d(base, a, value);' % width, '}']
    out += ['// A vector access: the whole aligned vectors under 16 bytes from the address.',
            'inline uint8_t *bf_raw(bf_record::Call &rec, uint8_t *base, u32 a) {',
            '  const u32 first = a & ~15u;',
            '  rec.touch(first, ((a + 15u) | 15u) + 1 - first);',
            '  return base + a + REX_PHYS_HOST_OFFSET(a);',
            '}',
            '// dcbz and dcbzl: the block they clear.',
            'inline uint8_t *bf_block(bf_record::Call &rec, uint8_t *base, u32 a, u32 size) {',
            '  rec.touch(a, size, true);',
            '  return base + a + REX_PHYS_HOST_OFFSET(a);',
            '}',
            '// A call out: its target, r1 and r3 to r10 before it, its reply in r3, f1 and v1 after it.',
            'template <typename F>',
            'inline void bf_call(bf_record::Call &rec, PPCContext &ctx, uint8_t *base, u32 target, F &&callee) {',
            '  const uint32_t args[8] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,',
            '                            ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32};',
            '  rec.before(target, ctx.r1.u32, args);',
            '  callee(ctx, base);',
            '  uint8_t v1[16];',
            '  for (int b = 0; b < 16; b++) v1[b] = ctx.v1.u8[15 - b];',
            '  rec.after(ctx.r3.u64, ctx.f1.u64, v1);',
            '}',
            'inline void bf_indirect(bf_record::Call &rec, PPCContext &ctx, uint8_t *base, u32 target) {',
            '  bf_call(rec, ctx, base, target, [target](PPCContext &c, uint8_t *b) { bf_dispatch(c, b, target); });',
            '}',
            'u32 bf_word(uint8_t *base, u32 a) {',
            '  return __builtin_bswap32(*(volatile u32 *)guest_byte(base, a));',
            '}',
            'void bf_entry(bf_record::Entry &e, PPCContext &ctx, uint8_t *base, u32 function) {',
            '  e.function = function;',
            '  e.lr = ctx.lr;']
    out += ['  e.r[%d] = ctx.r%d.u64;' % (i, i) for i in range(32)]
    out += ['  e.f[%d] = ctx.f%d.u64;' % (i, i) for i in range(32)]
    out += ['  for (int b = 0; b < 16; b++) e.v[%d][b] = ctx.v%d.u8[15 - b];' % (i, i) for i in range(128)]
    out += ['  if (ctx.r13.u32) {',
            '    e.stack = bf_word(base, ctx.r13.u32 + 0x%X) & ~0xFFFu;' % PCR_STACK_END,
            '    e.stack_top = bf_word(base, ctx.r13.u32 + 0x%X);' % PCR_STACK_TOP,
            '  }',
            '}',
            '}  // namespace', '']
    for name, size in list(LOADS.items()) + list(MM_LOADS.items()):
        helper = 'bf_mm_load' if name in MM_LOADS else 'bf_load'
        out += ['#undef ' + name, '#define %s(x) %s%d(bf_rec, base, (u32)(x))' % (name, helper, 8 * size)]
    for name, size in list(STORES.items()) + list(MM_STORES.items()):
        helper = 'bf_mm_store' if name in MM_STORES else 'bf_store'
        out += ['#undef ' + name,
                '#define %s(x, y) %s%d(bf_rec, base, (u32)(x), (u%d)(y))' % (name, helper, 8 * size, 8 * size)]
    out += ['#undef REX_RAW_ADDR', '#define REX_RAW_ADDR(x) bf_raw(bf_rec, base, (u32)(x))',
            '#undef REX_CALL_INDIRECT_FUNC', '#define REX_CALL_INDIRECT_FUNC(x) bf_indirect(bf_rec, ctx, base, (u32)(x))',
            '']
    return out


def glue_function(slot, address, lines, called):
    out = ['extern "C" void __imp__sub_%s(PPCContext &, uint8_t *);' % address]
    out += ['extern "C" void %s(PPCContext &, uint8_t *);' % name for name in sorted(called)
            if name != 'sub_' + address]
    out += ['extern "C" void sub_%s(PPCContext &, uint8_t *);' % address,
            'static void recorded_%s(PPCContext &__restrict ctx, uint8_t *base, bf_record::Call &bf_rec) {' % address]
    out += lines
    out += ['}',
            'extern "C" void sub_%s(PPCContext &ctx, uint8_t *base) {' % address,
            '  static std::atomic<uint64_t> seen{0};',
            '  char path[1024];',
            '  if (!bf_record::sampled(seen.fetch_add(1, std::memory_order_relaxed)) ||',
            '      !bf_record::next_file(%d, 0x%su, path, sizeof path)) {' % (slot, address),
            '    __imp__sub_%s(ctx, base);' % address,
            '    return;',
            '  }',
            '  bf_record::Call bf_rec(base, guest_byte);',
            '  bf_entry(bf_rec.entry, ctx, base, 0x%su);' % address,
            '  recorded_%s(ctx, base, bf_rec);' % address,
            '  bf_rec.write(path);',
            '}', '']
    return out


def selection(opts, sources):
    if not opts.list:
        return swap.selection(opts, sources)
    with (ROOT / 'data' / 'hooks.tsv').open(encoding='utf-8') as f:
        hooked = {r['address'][-8:].upper() for r in csv.DictReader(f, delimiter='\t')
                  if r['kind'] in ('hook', 'hook_raw')}
    chosen, skipped = [], {}
    for found in sorted(set(re.findall(r'(?:0x)?([0-9A-Fa-f]{8})', Path(opts.list).read_text()))):
        address = found.upper()
        if address not in sources:
            skipped[address] = 'no tagged source'
        elif address in hooked:
            skipped[address] = 'Reborn hooks it by address'
        else:
            chosen.append(address)
    return chosen, skipped


def prepare(opts):
    if opts.needed:
        # The needed functions that are not a Level 1 pass, by the rules of the progress page (T-0179).
        sys.path.insert(0, str(ROOT / 'scripts' / 'verify' / 'level2'))
        import targets
        opts.list = str(OUT / 'targets.txt')
        targets.main(['--quiet', '--output', opts.list])
    sources = run_all.source_index()
    chosen, skipped = selection(opts, sources)
    bodies = generated_bodies(swap.reborn_dir() / 'bf' / 'generated' / 'default', set(chosen))
    names = call_names()
    taken, glued = [], {}
    for address in chosen:
        lines, called, reason = rewrite(bodies.get(address), names)
        if reason:
            skipped[address] = reason
        else:
            taken.append(address)
            glued[address] = (lines, called)
    if not taken:
        raise SystemExit('nothing to record: %r' % skipped)
    OUT.mkdir(parents=True, exist_ok=True)
    lines = glue_head()
    for slot, address in enumerate(taken):
        lines += glue_function(slot, address, *glued[address])
    glue = OUT / 'record_glue.cpp'
    glue.write_text('\n'.join(lines), encoding='utf-8')
    here = HERE.as_posix()
    cmake = ['# Made by port/record/record.py.',
             'target_sources(bf1943 PRIVATE "%s" "%s/bf_record.cpp")' % (glue.as_posix(), here),
             'set_source_files_properties("%s" "%s/bf_record.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON'
             % (glue.as_posix(), here),
             '    INCLUDE_DIRECTORIES "%s;${CMAKE_CURRENT_SOURCE_DIR}/generated/default")' % here, '']
    (OUT / 'swap.cmake').write_text('\n'.join(cmake), encoding='utf-8')
    with (OUT / 'functions.tsv').open('w', encoding='utf-8', newline='') as f:
        table = csv.writer(f, delimiter='\t', lineterminator='\n')
        table.writerow(['address', 'recorded', 'reason'])
        for address in taken:
            table.writerow(['0x' + address, 'yes', ''])
        for address in sorted(skipped):
            table.writerow(['0x' + address, 'no', skipped[address]])
    print('%d to record, %d skipped (%s)' % (len(taken), len(skipped), OUT / 'functions.tsv'))


def with_our_folder():
    """swap.py's build and run, with our preset and our out folder."""
    swap.PRESET = PRESET
    swap.out_dir = lambda: OUT
    swap.report_folder = lambda folder: None  # no counter file: nothing is swapped


def build(opts):
    with_our_folder()
    swap.build(opts)


def runs_dir():
    """Where the recorded runs go: local/record/runs of the main checkout (bflib.local_dir(), which BF_LOCAL moves).

    Not build/record of this tree: a worktree and its ignored files are removed when its unit merges (T-0191).
    """
    return Path(bflib.local_dir()) / 'record' / 'runs'


def run(opts):
    with_our_folder()
    runs = runs_dir()
    swap.out_dir = lambda: runs.parent  # the swap run's own folder (run.json) goes beside the calls, not in build
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime('%Y%m%dT%H%M%S')
    calls = runs / ('%s_%s%s' % (opts.scenario, stamp, '_' + opts.tag if opts.tag else '')) / 'calls'
    calls.mkdir(parents=True)
    os.environ['BF_RECORD_DIR'] = str(calls)
    opts.off, opts.list, opts.platform = False, None, 'windows'
    swap.run(opts)
    files = list(calls.glob('*.txt'))
    print('%d calls of %d functions in %s' % (len(files), len({p.name[:8] for p in files}), calls))


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('prepare')
    p.add_argument('--list', help='a file of addresses to record')
    p.add_argument('--needed', action='store_true',
                   help='the needed functions that are not a Level 1 pass (scripts/verify/level2/targets.py)')
    p.set_defaults(set='spike')
    sub.add_parser('build')
    p = sub.add_parser('run')
    p.add_argument('--scenario', default='wake_infantry')
    p.add_argument('--seconds', type=int, default=0)
    p.add_argument('--tag', default='')
    opts = ap.parse_args()
    {'prepare': prepare, 'build': build, 'run': run}[opts.cmd](opts)


if __name__ == '__main__':
    main()
