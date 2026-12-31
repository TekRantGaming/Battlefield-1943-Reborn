"""Swap harness (task T-0010): our functions inside the private Reborn build, in place of the generated ones.

Steps (docs/swap.md has the details):

  prepare   our C++ to lowered objects (the Level 1 build step of scripts/verify), plus the glue that makes each
            of our functions the strong definition of its sub_XXXXXXXX, so every direct call, every table call
            and every indirect call of the game reaches ours. The generated body stays as __imp__sub_XXXXXXXX.
  build     the private copy of Reborn (local/reborn, made by scripts/coverage/setup.py) in its own build folder
            out/build/bf-swap, with the swap objects linked in. The bf-dev build folder is not touched.
  run       one scenario of scripts/coverage/run.py with the bf-swap build: windows minimized at the back,
            loopback only. The counter files go to build/swap/runs/<name>/. The copy's script waits for a free
            seat of the game slot. --wait-all-games also waits until no game runs on the PC, as a copy without
            the slot always does (task T-0201).
  report    the counter files of a run as one table.
  half      splits a switch list in two, to find a bad function by halving.

Usage: python -I port/swap/swap.py prepare [--set spike|pass] [--list FILE]
       python -I port/swap/swap.py build
       python -I port/swap/swap.py run [--scenario wake_infantry] [--seconds N] [--list FILE] [--off]
                                       [--wait-all-games]
       python -I port/swap/swap.py report RUN_FOLDER
       python -I port/swap/swap.py half LIST OUT_A OUT_B
"""
import argparse
import csv
import datetime
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'scripts' / 'verify'))
sys.path.insert(0, str(ROOT / 'scripts' / 'coverage'))
sys.path.append(str(ROOT / 'scripts' / 'ci'))  # last, so it shadows no module of the folders above
import bflib  # noqa: E402
import bfverify  # noqa: E402
import call_contracts  # noqa: E402
import gen_harness  # noqa: E402
import register_contracts  # noqa: E402
import run_all  # noqa: E402
import verification  # noqa: E402

# scripts/swarm/unit.py reads the list of functions that stay recompiled code by a decision (T-0136). It puts its
# own folders first on the path when it loads, so the path is put back after it: a name such as merge is in both
# scripts/swarm and scripts/coverage.
_path = list(sys.path)
sys.path.insert(0, str(ROOT / 'scripts' / 'swarm'))
import unit as unit_tool  # noqa: E402
sys.path[:] = _path
del _path

PRESET = 'bf-swap'
CPP = gen_harness.CPP


def out_dir():
    return ROOT / 'build' / 'swap'


def platform_dir(platform):
    """Where prepare writes for one platform: build/swap for Windows, build/swap/linux for Linux."""
    return out_dir() / 'linux' if platform == 'linux' else out_dir()


def wsl_path(path):
    """A Windows path as WSL sees it (F:/a/b is /mnt/f/a/b). Other paths are kept."""
    text = Path(path).as_posix()
    m = re.match(r'^([A-Za-z]):/(.*)$', text)
    return '/mnt/%s/%s' % (m.group(1).lower(), m.group(2)) if m else text


def reborn_dir():
    return Path(bflib.local_dir()) / 'reborn'


def log(text):
    print(text, flush=True)


# ---------------------------------------------------------------------------------------------------------------
# Which functions are swapped

def verify_results(root=ROOT):
    """address (eight hex digits) -> Level 1 result of every results table of the checkout.

    The reader of the tracker (load_verification of scripts/ci/verification.py): data/verify.tsv, then each
    data/verify/<unit>.tsv in name order. A later table wins, also when its row is no pass. No row means no result.
    """
    return {'%08X' % address: row['result'] for address, row in verification.load_verification(str(root)).items()}


def hooked_addresses(root=ROOT):
    """The addresses that Reborn replaces itself (kind hook or hook_raw in data/hooks.tsv)."""
    hooked = set()
    with (Path(root) / 'data' / 'hooks.tsv').open(encoding='utf-8') as f:
        for row in csv.DictReader(f, delimiter='\t'):
            if row['kind'] in ('hook', 'hook_raw'):
                hooked.add(row['address'].upper())
    return hooked


def reason_counts(skipped):
    """(reason, count) pairs, the largest count first. A reason is cut at its first ': ', so the details of one
    function (a compiler message, a register name) do not make a line of their own."""
    counts = {}
    for why in skipped.values():
        kind = why.split(': ', 1)[0]
        counts[kind] = counts.get(kind, 0) + 1
    return sorted(counts.items(), key=lambda kv: (-kv[1], kv[0]))


STAYS_REASON = 'stays recompiled code by a decision (data/stays_recompiled.tsv)'


def stays_addresses(root=ROOT):
    """The addresses (eight hex digits) of data/stays_recompiled.tsv: functions that stay recompiled code by a dated
    decision of TekRantGaming (T-0136). The reader is unit.stays_recompiled, which stops on a row without one."""
    return {'%08X' % address for address in unit_tool.stays_recompiled(str(root))}


def selection(opts, sources, results=None, hooked=None, stays=None):
    """(chosen addresses, address -> reason skipped). Only a function with a Level 1 row that says pass is chosen.

    A function that stays recompiled code by a decision is skipped first, whatever its tag, result or hook. The
    set of every pass names each listed function among the skipped, so skipped.tsv always shows the list.
    """
    results = verify_results() if results is None else results
    stays = stays_addresses() if stays is None else stays
    if opts.list:
        wanted = {'%08X' % int(a, 16) for a in re.findall(r'(?:0x)?([0-9A-Fa-f]{8})', Path(opts.list).read_text())}
    elif opts.set == 'spike':
        # The spike functions: the tagged functions of src/spike itself, not of its folders.
        wanted = {a for a, s in sources.items() if re.fullmatch(r'src/spike/[^/]+\.cpp', s['source'])}
    else:
        wanted = set(sources) | set(stays)
    hooked = hooked_addresses() if hooked is None else hooked
    chosen, skipped = [], {}
    for address in sorted(wanted):
        if address in stays:
            # Reborn keeps the recompiled function, and the callers of our C++ call that one (DECISIONS.md).
            skipped[address] = STAYS_REASON
        elif address in hooked:
            # Reborn defines this sub_XXXXXXXX itself; the hook has to move into our code first (phase 6).
            skipped[address] = 'Reborn hooks it by address'
        elif address not in sources:
            skipped[address] = 'no tagged source'
        elif results.get(address) != 'pass':
            # Only a proven function goes into the game. A partial or unsupported one keeps the generated body.
            skipped[address] = 'Level 1 result is %s, not pass' % results.get(address, 'missing')
        else:
            chosen.append(address)
    return chosen, skipped


# SDK 0.12 (Reborn 0.4.8.7, task T-0234): with non_volatile_as_local in the manifest, a generated function keeps
# r14 to r31, f14 to f31, v14 to v31 and v64 to v127 in C++ locals, each set to zero on entry, and writes none of
# them to the context. Only a function of share_registers.toml keeps them in the context, and its direct callers
# copy their locals to it around the call (docs/swap.md, SDK 0.12 at the boundary).
NON_VOLATILE_VECTORS = set(range(14, 32)) | set(range(64, 128))


def codegen_rules(reborn):
    """(non_volatile_as_local, the share_registers addresses) of the copy. The flag is read where the generated
    code has it, the REX_CONFIG_NON_VOLATILE_AS_LOCAL line of bf1943_pch.h (codegen writes it from the
    [entrypoint] table of bf1943_manifest.toml). A copy before SDK 0.12 has neither: (False, empty set)."""
    import tomllib
    bf = reborn / 'bf'
    pch = bf / 'generated' / 'default' / 'bf1943_pch.h'
    flag = pch.exists() and re.search(r'^[ \t]*#[ \t]*define[ \t]+REX_CONFIG_NON_VOLATILE_AS_LOCAL(?!\w)',
                                      pch.read_text(encoding='utf-8', errors='replace'), re.M) is not None
    shared = set()
    path = bf / 'share_registers.toml'
    if path.exists():
        functions = tomllib.loads(path.read_text(encoding='utf-8')).get('functions', {})
        shared = {'%08X' % int(a, 16) for a, v in functions.items() if v.get('share_registers')}
    return flag, shared


def locals_refusal(address, reads, rules):
    """Why a function whose register contract reads `reads` cannot be swapped under these codegen rules, or None.

    Our code reads a contract register in the context. Under non_volatile_as_local the generated callers of a
    function outside share_registers.toml keep that register in a local and never write it to the context, so our
    code would read a stale value where the generated function reads its own zero."""
    flag, shared = rules
    late = sorted(set(reads) & NON_VOLATILE_VECTORS)
    if not flag or not late or address in shared:
        return None
    return ('its contract reads %s, which the generated callers keep in locals (non_volatile_as_local, not in '
            'share_registers.toml)' % register_contracts.names(late))


def generated_names(reborn):
    """Every sub_XXXXXXXX of the generated function table of the copy."""
    init = reborn / 'bf' / 'generated' / 'default' / 'bf1943_init.cpp'
    return set(re.findall(r'\{ 0x([0-9A-F]{8}), sub_\1 \}', init.read_text(encoding='utf-8')))


def runner_options(build):
    o = run_all.parser().parse_args(['--build', str(build)])
    o.clang = str(Path(o.clang).resolve())
    o.cxx = str(Path(o.cxx or bfverify.default_cxx(o.clang)).resolve())
    o.report = log
    return o


# ---------------------------------------------------------------------------------------------------------------
# Lowered modules

def host_address_rule(text):
    """A guest address at E0000000 or above lives 0x1000 further on in host memory, when the copy's generated code
    adds that in code (physical_offset_in_code: Windows under SDK 0.10, no x86_64 host under SDK 0.11 and later).

    The generated code does the same through REX_PHYS_HOST_OFFSET (bf1943_pch.h); the Level 1 harness maps no such
    page, so the lowering leaves it out.
    """
    def offset(m):
        indent, dst, value = m.group(1), m.group(2), m.group(3)
        key = dst[1:].replace('.', '_')
        return ('%s%%__phys_c_%s = icmp uge i64 %s, 3758096384\n'
                '%s%%__phys_o_%s = select i1 %%__phys_c_%s, i64 4096, i64 0\n'
                '%s%%__phys_a_%s = add i64 %s, %%__phys_o_%s\n'
                '%s%s = getelementptr i8, ptr %%__base, i64 %%__phys_a_%s'
                % (indent, key, value, indent, key, key, indent, key, value, key, indent, dst, key))
    return re.sub(r'^(\s*)(%[\w.]+) = getelementptr i8, ptr %__base, i64 (%[\w.]+)$', offset, text, flags=re.M)


def physical_offset_in_code(reborn, platform):
    """Whether the generated code of the copy adds 0x1000 to a guest address at E0000000 or above, for `platform`.

    SDK 0.10 (Reborn 0.4.8): bf1943_pch.h adds it on Windows (`#if REX_PLATFORM_WIN32 ...`), never on Linux.
    SDK 0.11 and later (Reborn 0.4.8.7 is on 0.12): bf1943_pch.h adds it only when the build defines
    REX_PHYSICAL_OFFSET_IN_CODE=1, which the SDK's cmake/rexglue_physical_offset.cmake sets on arm64 hosts with
    pages above 4 KiB only. Windows and Linux on x86_64 map the offset in memory instead, so the code adds nothing
    there (task T-0234). A build folder of the copy that names the define decides; else that rule of the SDK.
    """
    pch = reborn / 'bf' / 'generated' / 'default' / 'bf1943_pch.h'
    text = pch.read_text(encoding='utf-8', errors='replace') if pch.exists() else ''
    if 'REX_PHYSICAL_OFFSET_IN_CODE' not in text:
        return platform == 'windows'
    for folder in ('bf-swap', 'bf-dev'):
        ninja = reborn / 'bf' / 'out' / 'build' / folder / 'build.ninja'
        if platform == 'windows' and ninja.exists():
            values = set(re.findall(r'REX_PHYSICAL_OFFSET_IN_CODE=(\d)',
                                    ninja.read_text(encoding='utf-8', errors='replace')))
            if values:
                return values == {'1'}
    return False


def adapt_module(text, phys_offset):
    """The lowered IR of the harness, made fit for the game:

    - bf_sp is the guest stack pointer of the running thread, so it is thread local;
    - the block counter of the harness (bf_step) is a test budget only and goes;
    - every function gets unwind tables, so a guest fault that a guest handler above us catches can unwind
      through our frames (Windows structured exceptions);
    - the physical host offset, when the generated code of the copy adds it (host_address_rule,
      physical_offset_in_code).
    """
    text = text.replace('@bf_sp = external global i32', '@bf_sp = external thread_local global i32')
    text = re.sub(r'^\s*call void @bf_step\(\)\n', '', text, flags=re.M)
    text = text.replace('declare void @bf_step()\n', '')
    text = re.sub(r'^(define [^\n]*\)) \{$', r'\1 uwtable {', text, flags=re.M)
    if phys_offset:
        text = host_address_rule(text)
    return text


# ---------------------------------------------------------------------------------------------------------------
# Glue

def entry_glue(g, name, e, slot):
    """sub_XXXXXXXX for one of our functions: the switch, the counter, then the call into the lowered code.

    The argument reading follows guest_ of gen_harness.py (the Level 1 glue): the same call plan, the same
    aggregate and vector homes on the guest stack, the same result registers.
    """
    a = e['addr']
    specs = gen_harness.specs_of(e)
    cpp = ['uint8_t *'] + [CPP[k] for k in e['args']]
    g.append('extern "C" %s bf_%s(%s);\n' % (CPP[e['ret']], name, ', '.join(cpp)))
    g.append('extern "C" void __imp__sub_%s(PPCContext &, uint8_t *);\n' % a)
    g.append('extern "C" void sub_%s(PPCContext &ctx, uint8_t *base) {\n' % a)
    g.append('  if (!bf_swap_active[%d]) { __imp__sub_%s(ctx, base); return; }\n' % (slot, a))
    g.append('  __atomic_fetch_add(&bf_swap_ours[%d], 1, __ATOMIC_RELAXED);\n' % slot)
    g.append('  bf_swap_frame frame(ctx);\n  uint32_t caller_sp = ctx.r1.u32;\n')
    arguments = [None] * len(e['args'])
    for i, spec in enumerate(specs):
        if 'byval' in spec or gen_harness.vector_result(spec):
            size = spec.get('byval', spec.get('sret', 16))
            g.append('  bf_sp -= %d;\n  uint32_t aggregate_%d = bf_sp;\n' % ((size + 15) // 16 * 16, i))
            arguments[i] = 'aggregate_%d' % i
    for i, reg, kind, off, width in gen_harness.call_plan(e):
        if kind == 'vresult':
            continue
        if kind == 'vector':
            g.append('  bf_vector_to_memory(base, aggregate_%d, ctx.%s);\n' % (i, reg))
        elif kind == 'aggregate':
            value = 'ctx.%s.u64' % reg if reg.startswith('r') else 'REX_LOAD_U64(caller_sp + %s)' % reg[1:]
            g.append('  for (int byte = 0; byte < %d; byte++) REX_STORE_U8(aggregate_%d + %d + byte, '
                     'uint8_t(%s >> (56 - 8 * byte)));\n' % (width, i, off, value))
        else:
            arguments[i] = gen_harness.get_arg(reg, kind)
    sret = next((i for i, s in enumerate(specs) if 'sret' in s and not s.get('vector')), None)
    vresult = next((i for i, s in enumerate(specs) if gen_harness.vector_result(s)), None)
    if sret is not None:
        g.append('  uint32_t sret_result = %s;\n' % arguments[sret])
        arguments[sret] = 'sret_result'
    call = 'bf_%s(%s)' % (name, ', '.join(['base'] + arguments))
    if e['ret'] in ('float', 'double'):
        g.append('  ctx.f1.f64 = %s;\n' % (('bf_ppc_fpext(%s)' if e['ret'] == 'float' else '%s') % call))
    elif e['ret'] == 'void':
        g.append('  %s;\n' % call)
        if sret is not None:
            g.append('  ctx.r3.u64 = sret_result;\n')
        if vresult is not None:
            g.append('  bf_vector_from_memory(base, aggregate_%d, ctx.v1);\n' % vresult)
    else:
        g.append('  ctx.r3.u64 = %s;\n' % call)
    g.append('  ctx.r1.u64 = caller_sp;\n}\n')


def call_glue(g, t, header, target_call):
    """A call out of our lowered code into the game: arguments into the context, the guest stack pointer below
    our frame, the back chain word, then the call. As bf_thunk_ of gen_harness.py, with the real callee."""
    g.append(header)
    g.append('  PPCContext &ctx = *bf_ctx;\n  ctx.r1.u64 = bf_sp;\n  REX_STORE_U32(bf_sp, bf_swap_link);\n')
    gen_harness.put_call_args(g, t)
    g.append('  bf_sync_fpscr(ctx);\n  %s\n  bf_fpscr_flush_off(ctx.fpscr);\n' % target_call)
    gen_harness.call_return(g, t)
    g.append('}\n')


def write_glue(path, entries, thunks, indirect, known, sources):
    slots = sorted(entries, key=lambda n: entries[n]['addr'])
    g = ['// Generated by port/swap/swap.py prepare (task T-0010). Not tracked. Nothing from the game is in it.\n',
         '#include "bf1943_pch.h"\n', '#include "bf_swap_glue.h"\n\n',
         'extern "C" {\nthread_local uint32_t bf_sp;\nthread_local PPCContext *bf_ctx;\nthread_local uint32_t bf_swap_link;\n',
         'const int bf_swap_count = %d;\n' % len(slots),
         'const uint32_t bf_swap_addresses[%d] = {%s};\n' % (max(1, len(slots)), ','.join('0x%su' % entries[n]['addr'] for n in slots) or '0'),
         'unsigned char bf_swap_active[%d];\n' % max(1, len(slots)),
         'uint64_t bf_swap_ours[%d];\nuint64_t bf_swap_generated_on[%d];\nuint64_t bf_swap_generated_off[%d];\n' % ((max(1, len(slots)),) * 3),
         'const int bf_swap_source_count = %d;\n' % len(sources),
         'const uint32_t bf_swap_sources[%d] = {%s};\n}\n\n' % (max(1, len(sources)), ','.join('0x%su' % s for s in sources) or '0')]
    decls = set()
    for key, t in sorted(thunks.items()):
        address = t.get('addr', key[:8])
        params = ['uint8_t *base'] + ['%s a%d' % (CPP[k], i) for i, k in enumerate(t['args'])]
        header = 'extern "C" %s bf_thunk_%s(%s) {\n' % (CPP[t['ret']], key, ', '.join(params))
        if address in known:
            g.insert(4, 'extern "C" void sub_%s(PPCContext &, uint8_t *);\n' % address)
            call_glue(g, t, header, 'sub_%s(ctx, base);' % address)
        else:
            call_glue(g, t, header, 'REX_CALL_INDIRECT_FUNC(0x%su);' % address)
    for key, t in sorted(indirect.items()):
        params = ['uint8_t *base', 'uint32_t target'] + ['%s a%d' % (CPP[k], i) for i, k in enumerate(t['args'])]
        header = 'extern "C" %s bf_icall_%s(%s) {\n' % (CPP[t['ret']], key, ', '.join(params))
        call_glue(g, t, header, 'REX_CALL_INDIRECT_FUNC(target);')
    # Registers beyond v13 (register_contracts.py): our code reads and writes them in the context of the running
    # call, so a caller and a callee that are not swapped share them with ours, both ways.
    registers = {reg for name in slots for reg in register_contracts.declared(entries[name]['addr'])}
    if registers:
        g.append('// The register contracts of the swapped functions. Our code uses these registers of the context.\n')
        for name in slots:
            found = register_contracts.contract(entries[name]['addr'])
            if found:
                g.append('//   %s reads %s; sets %s\n' % (entries[name]['addr'],
                         register_contracts.names(found['reads']) or 'none',
                         register_contracts.names(found['sets']) or 'none'))
        g.append(register_contracts.accessors(registers))
    for slot, name in enumerate(slots):
        entry_glue(g, name, entries[name], slot)
    g[3:3] = sorted(decls)
    path.write_text(''.join(g), encoding='utf-8')


# ---------------------------------------------------------------------------------------------------------------
# prepare

def prepare(opts):
    platform = opts.platform if opts.platform != 'host' else ('windows' if os.name == 'nt' else 'linux')
    windows = platform == 'windows'
    # The paths of the cmake fragment: a Linux build made from this Windows checkout runs in WSL.
    cmake_path = wsl_path if (platform == 'linux' and os.name == 'nt') else (lambda x: Path(x).as_posix())
    build = platform_dir(platform)
    work = build / 'lower'
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    sources = run_all.source_index()
    chosen, skipped = selection(opts, sources)
    log('chose %d of %d functions, skipped %d' % (len(chosen), len(chosen) + len(skipped), len(skipped)))
    for why, count in reason_counts(skipped):
        log('  %6d  %s' % (count, why))
    if not chosen:
        raise SystemExit('nothing to swap: ' + json.dumps(skipped, indent=1))
    reborn = reborn_dir()
    known = generated_names(reborn)
    rules = codegen_rules(reborn)
    log('codegen: non volatile registers in locals %s, %d functions share registers' %
        ('on' if rules[0] else 'off', len(rules[1])))
    phys_offset = physical_offset_in_code(reborn, platform)
    log('codegen: 0x1000 added in code from E0000000 up: %s' % ('yes' if phys_offset else 'no'))
    o = runner_options(out_dir() / 'verify')
    runner = run_all.Runner(o, sources)
    rows = run_all.select_rows(sources, set(chosen))
    rows.sort(key=lambda r: int(r['address'], 16))
    for source in sorted({r['source'] for r in rows}):
        runner.ir[source] = runner.compile_source(source)[1]
    outputs, rejected = runner.lower(rows, work, '')
    for row, why in rejected:
        skipped[row['address'][2:].upper()] = 'lowering: ' + why.strip().splitlines()[-1][:300]
    entries, thunks, indirect, objects = {}, {}, {}, []
    program = register_contracts.Program(lambda keys: gen_harness.read_bodies(o.original, keys))
    for low, side, group in outputs:
        info = json.loads(side.read_text(encoding='utf-8'))
        wanted = {r['address'][2:].upper() for r in group}
        problem = None
        if info.get('data'):
            # Module data has a guest address of the harness (90000000 and up), which the game may use.
            problem = 'module data needs a guest home in the game (%d segments)' % len(info['data'])
        module_entries = {}
        for name, e in info['entries'].items():
            if e['addr'] not in wanted:
                continue
            if e.get('auxiliary') or 'guest_varargs' in e or e.get('stack_bias'):
                skipped[e['addr']] = 'swap glue for variadic or auxiliary entries is not written yet'
                continue
            # The register rules of Level 1. An entry that breaks one would leave registers stale for the game.
            broken = (register_contracts.undeclared(e['addr'], e.get('registers', ())) or
                      register_contracts.refusal(program, e['addr']) or
                      locals_refusal(e['addr'], register_contracts.reads(e['addr']), rules))
            if broken:
                # A lowered module that moves a register cannot link without its accessor, so it stays out whole.
                if e.get('registers'):
                    problem = broken
                skipped[e['addr']] = broken
                continue
            call_contracts.enrich(e)
            module_entries[name] = e
        if problem:
            for e in module_entries.values():
                skipped[e['addr']] = problem
            continue
        if not module_entries:
            continue
        text = adapt_module(low.read_text(encoding='utf-8'), phys_offset)
        fit = low.with_name(low.stem + '.swap.ll')
        fit.write_text(text, encoding='utf-8')
        obj = low.with_name(low.stem + ('.obj' if windows else '.o'))
        target = 'x86_64-pc-windows-msvc' if windows else 'x86_64-unknown-linux-gnu'
        args = [o.clang, '--target=' + target, '-O2', '-ffp-contract=off', '-Wno-override-module', '-c', str(fit),
                '-o', str(obj)]
        if not windows:
            args.insert(1, '-fPIC')
        p = subprocess.run(args, capture_output=True, text=True)
        if p.returncode != 0:
            for e in module_entries.values():
                skipped[e['addr']] = 'host compile of the lowered module failed: ' + p.stderr.strip()[-300:]
            continue
        objects.append(obj)
        entries.update(module_entries)
        for key, t in info['thunks'].items():
            call_contracts.enrich(t)
            thunks.setdefault(key, t)
        for key, t in info.get('indirect', {}).items():
            indirect.setdefault(key, t)
    glue = build / 'bf_swap_glue.cpp'
    write_glue(glue, entries, thunks, indirect, known, sorted(sources))
    swapped = sorted(e['addr'] for e in entries.values())
    (build / 'swapped.txt').write_text(''.join('0x%s\n' % a for a in swapped), encoding='utf-8')
    (build / 'skipped.tsv').write_text(''.join('0x%s\t%s\n' % (a, why) for a, why in sorted(skipped.items())),
                                       encoding='utf-8')
    cmake = build / 'swap.cmake'
    port = cmake_path(HERE)
    verify = cmake_path(ROOT / 'scripts' / 'verify')
    flags = '-ffp-contract=off;-msse4.1'
    lines = ['# Generated by port/swap/swap.py prepare (task T-0010) for %s. Not tracked.' % platform,
             'target_sources(bf1943 PRIVATE "%s" "%s/bf_swap_runtime.cpp"' % (cmake_path(glue), port)]
    lines += ['    "%s"' % cmake_path(obj) for obj in objects]
    lines += [')',
              'set_source_files_properties("%s" "%s/bf_swap_runtime.cpp" PROPERTIES COMPILE_OPTIONS "%s"'
              ' INCLUDE_DIRECTORIES "%s;%s")' % (cmake_path(glue), port, flags, port, verify),
              '# bf1943_recomp is the target of the recompiled code under SDK 0.10, bf1943_recompiled under 0.11 and',
              '# later (Reborn 0.4.8.7 is on 0.12).',
              'foreach(_bf_swap_target bf1943_recomp bf1943_recompiled)',
              '    if(TARGET ${_bf_swap_target})',
              '        target_precompile_headers(${_bf_swap_target} PRIVATE "%s/bf_swap_prologue.h")' % port,
              '    endif()',
              'endforeach()',
              'target_compile_definitions(bf1943 PRIVATE BF_SWAP=1)', '']
    cmake.write_text('\n'.join(lines), encoding='utf-8')
    manifest = {'made': datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds'), 'platform': platform,
                'swapped': swapped, 'skipped': skipped, 'objects': [str(x) for x in objects],
                'thunks': len(thunks), 'indirect': len(indirect), 'sources': len(sources)}
    (build / 'manifest.json').write_text(json.dumps(manifest, indent=1), encoding='utf-8')
    log('swapped %d, skipped %d, %d calls out, %d indirect call shapes, %d objects' %
        (len(swapped), len(skipped), len(thunks), len(indirect), len(objects)))
    for a, why in sorted(skipped.items()):
        log('  skipped 0x%s: %s' % (a, why))
    log('skipped by reason:')
    for why, count in reason_counts(skipped):
        log('  %6d  %s' % (count, why))
    log('cmake fragment: ' + str(cmake))


# ---------------------------------------------------------------------------------------------------------------
# build

LOCAL_CMAKE = '''# Added by port/swap/swap.py (task T-0010). It does nothing unless BF_SWAP_CMAKE is set, which only the
# bf-swap build folder sets. The bf-dev build of this copy is unchanged.
if(BF_SWAP_CMAKE)
    include("${BF_SWAP_CMAKE}")
endif()
'''


def build(opts):
    reborn = reborn_dir()
    bf = reborn / 'bf'
    if not (bf / 'build.bat').exists():
        raise SystemExit('no copy at %s: run scripts/coverage/setup.py first' % bf)
    cmake = out_dir() / 'swap.cmake'
    if not cmake.exists():
        raise SystemExit('run prepare first')
    local = bf / 'local.cmake'
    if local.exists() and local.read_text(encoding='utf-8') != LOCAL_CMAKE:
        raise SystemExit('%s exists with other content; not replaced' % local)
    local.write_text(LOCAL_CMAKE, encoding='utf-8', newline='\n')
    binary = bf / 'out' / 'build' / PRESET
    deps_keep = Path(bflib.local_dir()) / 'reborn-deps' / 'bf-dev'
    if not (binary / '_deps').exists() and deps_keep.exists():
        # The fetched dependencies of the first configure (scripts/coverage/setup.py keeps them), so this
        # configure fetches nothing.
        binary.mkdir(parents=True, exist_ok=True)
        shutil.copytree(deps_keep, binary / '_deps', symlinks=True)
        log('copied the kept dependencies to ' + str(binary / '_deps'))
    logs = out_dir() / 'build.log'
    script = out_dir() / 'build.cmd'
    script.write_text('\r\n'.join([
        '@echo off', 'setlocal',
        'for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe" '
        '-latest -products * -property installationPath`) do set VSPATH=%%i',
        'call "%VSPATH%\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul || exit /b 1',
        'set PATH=%VSPATH%\\VC\\Tools\\Llvm\\x64\\bin;%PATH%',
        'cd /d "%s"' % bf,
        'cmake --preset bf-dev -B "%s" -DBF_SWAP_CMAKE="%s" || exit /b 1' % (binary, cmake.as_posix()),
        'cmake --build "%s" || exit /b 1' % binary, '']), encoding='utf-8')
    t0 = time.time()
    with logs.open('w', encoding='utf-8', errors='replace') as f:
        code = subprocess.run(['cmd.exe', '/c', str(script)], stdout=f, stderr=subprocess.STDOUT).returncode
    tail = logs.read_text(encoding='utf-8', errors='replace').splitlines()[-15:]
    log('\n'.join(tail))
    if code != 0:
        raise SystemExit('build failed with code %d (log: %s)' % (code, logs))
    log('built %s in %d s' % (binary / 'bf1943.exe', time.time() - t0))


def linux_image(opts):
    """The file that holds the ext4 file system of the Linux build (port/swap/linux/build.sh), made sparse on
    Windows so that only what the build writes takes room on the disk."""
    path = Path(bflib.local_dir()) / 'linux' / 'work.ext4'
    if path.exists():
        log('%s exists (%d bytes); kept' % (path, path.stat().st_size))
        return 0
    if os.name != 'nt':
        raise SystemExit('linux-image runs on Windows (fsutil)')
    path.parent.mkdir(parents=True, exist_ok=True)
    path.touch()
    for args in (['fsutil', 'sparse', 'setflag', str(path)],
                 ['fsutil', 'file', 'seteof', str(path), str(opts.gigabytes * 1024 ** 3)]):
        p = subprocess.run(args, capture_output=True, text=True)
        if p.returncode != 0:
            path.unlink()
            raise SystemExit('%s failed: %s' % (' '.join(args[:3]), (p.stdout + p.stderr).strip()))
    log('made %s, sparse, %d GB' % (path, opts.gigabytes))
    return 0


# ---------------------------------------------------------------------------------------------------------------
# run

def run(opts):
    import run as coverage_run  # scripts/coverage/run.py
    scenarios = coverage_run.scenarios()
    if opts.scenario not in scenarios:
        raise SystemExit('unknown scenario %s (scripts/coverage/run.py --list)' % opts.scenario)
    sc = dict(scenarios[opts.scenario])
    if opts.seconds:
        sc['seconds'] = opts.seconds
    if opts.platform == 'linux':
        return run_linux(opts, sc)
    reborn = str(reborn_dir())
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime('%Y%m%dT%H%M%S')
    name = '%s_%s%s' % (opts.scenario, 'off' if opts.off else 'on', '_' + opts.tag if opts.tag else '')
    folder = out_dir() / 'runs' / ('%s_%s' % (name, stamp))
    folder.mkdir(parents=True)
    run_name = 'swap_%s_%s' % (name, stamp)
    script = os.path.join(reborn, 'tools', sc['script'])
    args = ['-Name', run_name, '-Seconds', str(sc['seconds']), '-Preset', PRESET]
    if sc['script'] == 'run_dedicated_test.ps1':
        server_args = '--bf_bots=%d %s' % (sc.get('bots', 0), sc.get('server_args', ''))
        args += ['-Level', sc['level'], '-ServerArgs', server_args.strip(), '-Launcher', '-DevPad', '', '-Shots', '']
        if sc.get('backend_host'):
            args += ['-BackendHost', sc['backend_host']]
        if sc.get('game_args'):
            args += ['-GameArgs'] + sc['game_args']
    args += sc.get('args', [])
    command = '& ' + coverage_run.ps_quote(script) + ' ' + ' '.join(
        a if re.fullmatch(r'-[A-Za-z]+', a) else coverage_run.ps_quote(a) for a in args)
    env = dict(os.environ)
    env.update(sc.get('env', {}))
    env['BF_COVERAGE_DIR'] = str(folder)
    env['BF_COVERAGE_FLUSH'] = '30'
    env['BF_SWAP_DIR'] = str(folder)
    env['BF_SWAP'] = 'off' if opts.off else 'on'
    if opts.list:
        env['BF_SWAP_LIST'] = str(Path(opts.list).resolve())
    env['BF_PYTHON'] = sys.executable
    # The copy's script waits for a free seat of the game slot by itself (docs/game-tests.md), as in
    # scripts/coverage/run.py since T-0177. The wait for every game of the PC only when asked, or when the copy's
    # scripts have no slot to wait in (task T-0201).
    wait_all_games = getattr(opts, 'wait_all_games', False)
    if wait_all_games or not coverage_run.has_game_slot(reborn):
        if not wait_all_games:
            log('%s has no game slot (tools/game_slot.ps1): waiting until no game runs' % reborn)
        wait_for_no_game(coverage_run)
    started = datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds')
    t0 = time.time()
    proc = subprocess.run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command', command], env=env,
                          cwd=reborn, capture_output=True, text=True, errors='replace')
    meta = {'scenario': opts.scenario, 'swap': env['BF_SWAP'], 'list': env.get('BF_SWAP_LIST'), 'run': run_name,
            'started': started, 'seconds': round(time.time() - t0), 'returncode': proc.returncode,
            'logs': os.path.join(reborn, 'runs', run_name), 'command': command,
            'tail': (proc.stdout + proc.stderr)[-3000:]}
    (folder / 'run.json').write_text(json.dumps(meta, indent=1), encoding='utf-8')
    log('%s: code %d, %d s, folder %s' % (run_name, proc.returncode, meta['seconds'], folder))
    report_folder(folder)


def wait_for_no_game(coverage_run):
    """The wait of before the seats: until no bf1943.exe runs on the PC, every 60 s, up to 120 times."""
    for _ in range(120):
        if coverage_run.other_games() == 0:
            return
        time.sleep(60)


def shell_quote(text):
    return "'" + str(text).replace("'", "'\\''") + "'"


def run_linux(opts, sc):
    """One scenario with the Linux bf-swap build, in WSL (port/swap/linux/match.sh). Only the dedicated server
    scenarios: a server with bots and one client that joins."""
    if sc['script'] != 'run_dedicated_test.ps1' or sc.get('args') or sc.get('game_args'):
        raise SystemExit('the Linux run takes a dedicated server scenario without extra script arguments')
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime('%Y%m%dT%H%M%S')
    name = 'linux_%s_%s%s' % (opts.scenario, 'off' if opts.off else 'on', '_' + opts.tag if opts.tag else '')
    folder = out_dir() / 'runs' / ('%s_%s' % (name, stamp))
    folder.mkdir(parents=True)
    run_name = 'swap_%s_%s' % (name, stamp)
    values = {'RUN_NAME': run_name, 'MATCH_SECONDS': sc['seconds'], 'LEVEL': sc['level'], 'BOTS': sc.get('bots', 0),
              'SERVER_ARGS': sc.get('server_args', ''), 'GAME_ARGS': '', 'BF_SWAP': 'off' if opts.off else 'on',
              'BF_LOCAL': wsl_path(bflib.local_dir())}
    if opts.build_dir != 'bf-swap':
        values['BUILD_DIR'] = opts.build_dir
    if opts.list:
        values['BF_SWAP_LIST'] = wsl_path(Path(opts.list).resolve())
    values.update(sc.get('env', {}))
    (folder / 'match.env').write_text(''.join('export %s=%s\n' % (k, shell_quote(v)) for k, v in values.items()),
                                      encoding='utf-8', newline='\n')
    script = wsl_path(HERE / 'linux' / 'match.sh') if os.name == 'nt' else str(HERE / 'linux' / 'match.sh')
    command = (['wsl', '-d', opts.distro, '--exec'] if os.name == 'nt' else []) + ['bash', script, wsl_path(folder)]
    started = datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds')
    t0 = time.time()
    proc = subprocess.run(command, capture_output=True, text=True, errors='replace')
    meta = {'platform': 'linux', 'scenario': opts.scenario, 'swap': values['BF_SWAP'],
            'list': values.get('BF_SWAP_LIST'), 'run': run_name, 'started': started,
            'seconds': round(time.time() - t0), 'returncode': proc.returncode,
            'logs': str(Path(bflib.local_dir()) / 'linux' / 'runs' / run_name), 'command': command,
            'tail': (proc.stdout + proc.stderr)[-3000:]}
    (folder / 'run.json').write_text(json.dumps(meta, indent=1), encoding='utf-8')
    log('%s: code %d, %d s, folder %s' % (run_name, proc.returncode, meta['seconds'], folder))
    return report_folder(folder)


# ---------------------------------------------------------------------------------------------------------------
# report

def read_counter_file(path):
    head, rows, left, callers = {}, [], [], []
    section = None
    for line in Path(path).read_text(encoding='utf-8').splitlines():
        if line.startswith('# '):
            parts = line[2:].split(None, 1)
            if parts[0] in ('swapped', 'work_left', 'generated_while_on_callers'):
                section = parts[0]
            elif len(parts) == 2:
                head[parts[0]] = parts[1]
            continue
        if not line.strip():
            continue
        if section == 'swapped' and not line.startswith('address'):
            a, state, ours, on, off = line.split('\t')
            rows.append({'address': a, 'state': state, 'ours': int(ours), 'generated_on': int(on),
                         'generated_off': int(off)})
        elif section == 'generated_while_on_callers' and not line.startswith('address'):
            callers.append(tuple(line.split('	')))
        elif section == 'work_left':
            left.append(line.strip())
    return head, rows, left, callers


def split_work_left(left, stays):
    """(still to decompile, stays recompiled code by a decision): the addresses under # work_left of a counter file,
    in their order. The runtime counts a listed function as one with no source, since it has no tag."""
    todo, kept = [], []
    for address in left:
        (kept if address[2:].upper() in stays else todo).append(address)
    return todo, kept


def report_folder(folder, stays=None):
    files = sorted(glob.glob(os.path.join(str(folder), 'swap_*.tsv')))
    if not files:
        log('no counter file in %s' % folder)
        return 1
    stays = stays_addresses() if stays is None else stays
    total = {}
    for path in files:
        head, rows, left, callers = read_counter_file(path)
        on = [r for r in rows if r['state'] == 'on']
        ran = [r for r in on if r['ours']]
        bad = sum(r['generated_on'] for r in rows)
        todo, kept = split_work_left(left, stays)
        log('%s: %s functions swapped on, %d of them ran ours (%d calls); generated bodies run while ours is on: %d; '
            'generated functions run: %s, with no source: %s, of them %d still to decompile and %d that stay '
            'recompiled code by a decision' %
            (os.path.basename(path), len(on), len(ran), sum(r['ours'] for r in on), bad,
             head.get('generated_run', '?'), head.get('no_source', '?'), len(todo), len(kept)))
        for address in kept:
            log('  %s ran as recompiled code, which it stays by a decision (data/stays_recompiled.tsv)' % address)
        for address, lr in callers:
            log('  generated body of %s ran while ours is on; guest link register %s' % (address, lr))
        for r in rows:
            t = total.setdefault(r['address'], {'ours': 0, 'generated_on': 0, 'generated_off': 0, 'state': r['state']})
            for k in ('ours', 'generated_on', 'generated_off'):
                t[k] += r[k]
    summary = folder / 'summary.tsv'
    with summary.open('w', encoding='utf-8', newline='\n') as f:
        f.write('address\tstate\tours_calls\tgenerated_while_ours\tgenerated_while_off\n')
        for a, t in sorted(total.items()):
            f.write('%s\t%s\t%d\t%d\t%d\n' % (a, t['state'], t['ours'], t['generated_on'], t['generated_off']))
    log('summary: ' + str(summary))
    return 0


def half(opts):
    addresses = re.findall(r'^\s*(0x[0-9A-Fa-f]{8})', Path(opts.list).read_text(), flags=re.M)
    middle = len(addresses) // 2
    Path(opts.out_a).write_text(''.join(a + '\n' for a in addresses[:middle]))
    Path(opts.out_b).write_text(''.join(a + '\n' for a in addresses[middle:]))
    log('%d and %d functions' % (middle, len(addresses) - middle))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='step', required=True)
    p = sub.add_parser('prepare')
    p.add_argument('--set', choices=['spike', 'pass'], default='spike')
    p.add_argument('--list')
    p.add_argument('--platform', choices=['host', 'windows', 'linux'], default='host',
                   help='linux on Windows: ELF objects and WSL paths for port/swap/linux/build.sh')
    sub.add_parser('build')
    p = sub.add_parser('linux-image', help='the sparse file of the Linux build (port/swap/linux/build.sh)')
    p.add_argument('--gigabytes', type=int, default=40)
    p = sub.add_parser('run')
    p.add_argument('--scenario', default='wake_infantry')
    p.add_argument('--seconds', type=int, default=0)
    p.add_argument('--list')
    p.add_argument('--off', action='store_true', help='every swap switched off (the baseline)')
    p.add_argument('--tag', default='')
    p.add_argument('--platform', choices=['windows', 'linux'], default='windows',
                   help='linux: the Linux build of port/swap/linux/build.sh, in WSL (port/swap/linux/match.sh)')
    p.add_argument('--distro', default='Ubuntu-24.04', help='the WSL distribution of the Linux run')
    p.add_argument('--build-dir', default='bf-swap',
                   help='linux: the build folder in the image (BF_BUILD_DIR of build.sh), bf-swap by default')
    p.add_argument('--wait-all-games', action='store_true',
                   help='also wait until no bf1943.exe runs on the PC, as before the seats (task T-0201)')
    p = sub.add_parser('report')
    p.add_argument('folder')
    p = sub.add_parser('half')
    p.add_argument('list')
    p.add_argument('out_a')
    p.add_argument('out_b')
    opts = ap.parse_args()
    if opts.step == 'prepare':
        prepare(opts)
    elif opts.step == 'build':
        build(opts)
    elif opts.step == 'linux-image':
        return linux_image(opts)
    elif opts.step == 'run':
        return run(opts) or 0
    elif opts.step == 'report':
        return report_folder(Path(opts.folder))
    elif opts.step == 'half':
        half(opts)
    return 0


if __name__ == '__main__':
    sys.exit(main())
