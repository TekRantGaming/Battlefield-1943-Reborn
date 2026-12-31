"""Tests of the choice of functions of the swap tool (task T-0134). No game files and no game run: the results
tables are made up in a folder under build/ and removed after.

    python -I port/swap/test_selection.py

What is tested: a pass in a unit table (data/verify/<unit>.tsv) is chosen; a later table whose row is no pass
takes it out; a pass in data/verify.tsv that no unit table repeats is chosen; a function with no row stays out;
a hooked function with a pass stays out; a list of addresses chooses only from the list; the counts by reason
add up. A function of data/stays_recompiled.tsv (T-0141) is skipped first with its own reason, in every set and in
a list, also with a tag and a pass row; the set of every pass names it even without a tag; the report counts it
apart from the work left. Last, on this checkout: the reader of the swap tool and the reader of the tracker see the
same passes, and every listed function is skipped with that reason.
"""
import os
import shutil
import sys
import tempfile
import types
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE))
import swap  # noqa: E402
import run_all  # noqa: E402  (scripts/verify, put on the path by swap)
import verification  # noqa: E402  (scripts/ci, put on the path by swap)
import bflib  # noqa: E402  (scripts, put on the path by swap)
import register_contracts  # noqa: E402  (scripts/verify, put on the path by swap)

FAILS = []
HEAD = '\t'.join(verification.FIELDS) + '\n'


def check(ok, what):
    print(('ok    ' if ok else 'FAIL  ') + what)
    if not ok:
        FAILS.append(what)


def row(address, result):
    return '\t'.join(['0x' + address, '1', '200', '190', '200', result, '', '2026-11-22']) + '\n'


def write_table(path, rows):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(HEAD + ''.join(row(a, r) for a, r in rows), encoding='utf-8')


def write_hooks(root, addresses):
    lines = ['address\tkind\tfile\tline\tfeature\tpurpose\n']
    lines += ['%s\thook\tbf/src/x.cpp\t1\tTST-001\tmade up\n' % a for a in addresses]
    lines.append('82000100\tmention\tbf/src/x.cpp\t2\tTST-002\ta mention is no hook\n')
    (root / 'data' / 'hooks.tsv').write_text(''.join(lines), encoding='utf-8')


# Made up functions, each with one story.
UNIT_PASS = '82000010'      # pass in data/verify/c0001.tsv only
LATER_FAIL = '82000020'     # pass in c0001, then fail in c0002
LATER_PARTIAL = '82000030'  # pass in data/verify.tsv, then partial in c0001
SPIKE_PASS = '82000040'     # pass in data/verify.tsv only
MISSING = '82000050'        # no row anywhere
HOOKED = '82000060'         # pass in c0001, but hooked by Reborn
LATER_PASS = '82000070'     # partial in c0001, then pass in c0002
MENTIONED = '82000100'      # pass in c0001; data/hooks.tsv only mentions it
STAYS_TAGGED = '82000080'   # pass in c0001 and a tag, but it stays recompiled code by a decision
STAYS_HOOKED = '82000090'   # stays recompiled code, no tag, and hooked: the decision is the reason given


def made_up_checkout(root):
    write_table(root / 'data' / 'verify.tsv', [(LATER_PARTIAL, 'pass'), (SPIKE_PASS, 'pass')])
    write_table(root / 'data' / 'verify' / 'c0001.tsv',
                [(UNIT_PASS, 'pass'), (LATER_FAIL, 'pass'), (LATER_PARTIAL, 'partial'), (HOOKED, 'pass'),
                 (LATER_PASS, 'partial'), (MENTIONED, 'pass'), (STAYS_TAGGED, 'pass')])
    write_table(root / 'data' / 'verify' / 'c0002.tsv', [(LATER_FAIL, 'fail'), (LATER_PASS, 'pass')])
    write_hooks(root, [HOOKED, STAYS_HOOKED])
    # A made up decision and list, read by the reader of the tools (unit.stays_recompiled of scripts/swarm/unit.py).
    (root / 'DECISIONS.md').write_text('# Decisions\n\n## 22 Nov 2026: made up functions stay recompiled code\n\n'
                                       '0x%s and 0x%s are made up for this test.\n' % (STAYS_TAGGED, STAYS_HOOKED),
                                       encoding='utf-8')
    (root / 'data' / 'stays_recompiled.tsv').write_text(
        'address\tunit\tdecision\treason\n' +
        ''.join('0x%s\tc0001\tDECISIONS.md 22 Nov 2026 made up functions stay recompiled code\tmade up\n' % a
                for a in (STAYS_TAGGED, STAYS_HOOKED)), encoding='utf-8')


def main():
    sources = {a: {'source': 'src/render/c0001/x.cpp'} for a in
               (UNIT_PASS, LATER_FAIL, LATER_PARTIAL, SPIKE_PASS, MISSING, HOOKED, LATER_PASS, MENTIONED,
                STAYS_TAGGED)}
    build = ROOT / 'build'
    build.mkdir(exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix='t0134_selection_', dir=str(build)))
    try:
        made_up_checkout(root)
        results = swap.verify_results(root)
        hooked = swap.hooked_addresses(root)
        stays = swap.stays_addresses(root)
        check(results.get(UNIT_PASS) == 'pass', 'a pass in a unit table is read')
        check(results.get(LATER_FAIL) == 'fail', 'a later unit table wins with a fail')
        check(results.get(LATER_PARTIAL) == 'partial', 'a unit table wins over data/verify.tsv')
        check(MISSING not in results, 'a function with no row has no result')
        check(hooked == {HOOKED, STAYS_HOOKED}, 'only hook and hook_raw rows count as hooked')
        check(stays == {STAYS_TAGGED, STAYS_HOOKED}, 'the list of functions that stay recompiled code is read')
        check(results.get(STAYS_TAGGED) == 'pass', 'a listed function with a pass row is read as a pass')

        opts = types.SimpleNamespace(list=None, set='pass')
        chosen, skipped = swap.selection(opts, sources, results, hooked, stays)
        check(UNIT_PASS in chosen, 'a pass in a unit table is chosen')
        check(SPIKE_PASS in chosen, 'a pass in data/verify.tsv alone is chosen')
        check(LATER_PASS in chosen, 'a later pass over a partial is chosen')
        check(MENTIONED in chosen, 'a mention in data/hooks.tsv keeps a pass in')
        check(LATER_FAIL not in chosen and skipped.get(LATER_FAIL) == 'Level 1 result is fail, not pass',
              'a later row that is no pass takes a pass out')
        check(LATER_PARTIAL not in chosen and skipped.get(LATER_PARTIAL) == 'Level 1 result is partial, not pass',
              'a later partial takes a pass of data/verify.tsv out')
        check(MISSING not in chosen and skipped.get(MISSING) == 'Level 1 result is missing, not pass',
              'a missing row stays out')
        check(HOOKED not in chosen and skipped.get(HOOKED) == 'Reborn hooks it by address',
              'a hooked function stays out although it passes')
        check(STAYS_TAGGED not in chosen and skipped.get(STAYS_TAGGED) == swap.STAYS_REASON,
              'a listed function with a tag and a pass stays out, for the decision')
        check(skipped.get(STAYS_HOOKED) == swap.STAYS_REASON,
              'the set of every pass names a listed function without a tag, for the decision before the hook')
        check(sorted(chosen) == sorted([UNIT_PASS, SPIKE_PASS, LATER_PASS, MENTIONED]),
              'nothing else is chosen')
        check(len(chosen) + len(skipped) == len(sources) + 1,
              'every wanted function is chosen or skipped (the tagged ones and the untagged listed one)')
        counts = dict(swap.reason_counts(skipped))
        check(counts == {'Level 1 result is fail, not pass': 1, 'Level 1 result is partial, not pass': 1,
                         'Level 1 result is missing, not pass': 1, 'Reborn hooks it by address': 1,
                         swap.STAYS_REASON: 2},
              'the counts by reason')
        check(dict(swap.reason_counts({'1': 'lowering: a: b', '2': 'lowering: c', '3': 'x'})) ==
              {'lowering': 2, 'x': 1}, 'a reason is cut at its first colon')

        spike = {a: {'source': 'src/spike/x.cpp'} for a in (UNIT_PASS, STAYS_TAGGED)}
        opts = types.SimpleNamespace(list=None, set='spike')
        chosen, skipped = swap.selection(opts, spike, results, hooked, stays)
        check(chosen == [UNIT_PASS] and skipped == {STAYS_TAGGED: swap.STAYS_REASON},
              'the spike set skips a listed function with a spike tag, for the decision')

        listed = root / 'list.txt'
        listed.write_text('0x%s\n0x%s\n%s\n0x82FFFFF0\n0x%s\n' % (UNIT_PASS, LATER_FAIL, MISSING, STAYS_TAGGED),
                          encoding='utf-8')
        opts = types.SimpleNamespace(list=str(listed), set='pass')
        chosen, skipped = swap.selection(opts, sources, results, hooked, stays)
        check(chosen == [UNIT_PASS], 'a list chooses only its passes')
        check(skipped.get('82FFFFF0') == 'no tagged source', 'a listed address with no source stays out')
        check(skipped.get(STAYS_TAGGED) == swap.STAYS_REASON,
              'a list that names a function that stays recompiled code skips it, for the decision')
        check(set(skipped) == {LATER_FAIL, MISSING, '82FFFFF0', STAYS_TAGGED}, 'a list skips only its own addresses')

        left = ['0x%s' % UNIT_PASS, '0x%s' % STAYS_HOOKED.lower(), '0x82FFFFF0']
        todo, kept = swap.split_work_left(left, stays)
        check(todo == ['0x%s' % UNIT_PASS, '0x82FFFFF0'] and kept == ['0x%s' % STAYS_HOOKED.lower()],
              'the work left counts a listed function apart, as code that stays by a decision')
    finally:
        shutil.rmtree(root, ignore_errors=True)

    # SDK 0.12 (T-0234): a contract that reads a non volatile register needs the function in share_registers.toml
    # when the copy keeps those registers in locals.
    reader = '825C34F8'
    rules_on = (True, {reader})
    check(swap.locals_refusal(reader, (64, 65), rules_on) is None, 'a reader in share_registers.toml is swapped')
    why = swap.locals_refusal('825C3368', (68, 69, 88, 89), rules_on)
    check(why is not None and 'v68,v69,v88,v89' in why, 'a reader outside share_registers.toml stays out')
    check(swap.locals_refusal('825C3368', (68,), (False, set())) is None,
          'without non_volatile_as_local the rule of SDK 0.10 holds')
    check(swap.locals_refusal('825C3A80', (), rules_on) is None, 'a setter reads nothing and is swapped')
    check(swap.locals_refusal('825C3368', (13,), rules_on) is None, 'v13 and below stay in the context')
    check(swap.locals_refusal('825C3368', (40,), rules_on) is None,
          'v32 to v63 are no non volatile registers (non_argument_as_local is another rule)')
    made = Path(tempfile.mkdtemp(prefix='t0234_rules_', dir=str(build)))
    try:
        (made / 'bf').mkdir()
        check(swap.codegen_rules(made) == (False, set()), 'a copy with no generated code has the rules of SDK 0.10')
        pch = made / 'bf' / 'generated' / 'default' / 'bf1943_pch.h'
        pch.parent.mkdir(parents=True)
        pch.write_text('#define REX_CONFIG_CR_AS_LOCAL\n#define REX_CONFIG_NON_VOLATILE_AS_LOCALX\n', encoding='utf-8')
        check(swap.codegen_rules(made) == (False, set()), 'generated code without the flag keeps the context')
        pch.write_text('#define REX_CONFIG_CR_AS_LOCAL\n#define REX_CONFIG_NON_VOLATILE_AS_LOCAL\n', encoding='utf-8')
        (made / 'bf' / 'share_registers.toml').write_text(
            '[functions]\n0x825c34f8 = { share_registers = true }\n0x82200798 = { share_registers = false }\n',
            encoding='utf-8')
        check(swap.codegen_rules(made) == (True, {'825C34F8'}), 'the flag and the shared functions are read')
        # The physical host offset (T-0234): SDK 0.10 adds it on Windows in code, SDK 0.12 only when the build
        # defines REX_PHYSICAL_OFFSET_IN_CODE=1 (an arm64 host); x86_64 Windows and Linux map it in memory.
        pch.write_text('#if REX_PLATFORM_WIN32 || (REX_PLATFORM_MAC && REX_ARCH_ARM64)\n'
                       '#define REX_PHYS_HOST_OFFSET(addr) 0x1000u\n#endif\n', encoding='utf-8')
        check(swap.physical_offset_in_code(made, 'windows') is True, 'SDK 0.10 adds the offset in code on Windows')
        check(swap.physical_offset_in_code(made, 'linux') is False, 'SDK 0.10 adds no offset on Linux')
        pch.write_text('#if REX_PHYSICAL_OFFSET_IN_CODE\n#define REX_PHYS_HOST_OFFSET(addr) 0x1000u\n#endif\n',
                       encoding='utf-8')
        check(swap.physical_offset_in_code(made, 'windows') is False,
              'SDK 0.12 with no build folder: x86_64 Windows maps the offset, the code adds none')
        ninja = made / 'bf' / 'out' / 'build' / 'bf-dev' / 'build.ninja'
        ninja.parent.mkdir(parents=True)
        ninja.write_text('DEFINES = -DREX_PHYSICAL_OFFSET_IN_CODE=0\n', encoding='utf-8')
        check(swap.physical_offset_in_code(made, 'windows') is False, 'a build with the define 0 adds none')
        ninja.write_text('DEFINES = -DREX_PHYSICAL_OFFSET_IN_CODE=1\n', encoding='utf-8')
        check(swap.physical_offset_in_code(made, 'windows') is True, 'a build with the define 1 adds it')
        check(swap.physical_offset_in_code(made, 'linux') is False, 'the Windows build folder says nothing of Linux')
        low = '  %a = getelementptr i8, ptr %__base, i64 %x\n'
        check('3758096384' in swap.adapt_module(low, True) and '3758096384' not in swap.adapt_module(low, False),
              'the lowering adds the offset only when the copy adds it')
    finally:
        shutil.rmtree(made, ignore_errors=True)
    copy = Path(bflib.local_dir()) / 'reborn'
    if (copy / 'bf' / 'share_registers.toml').exists():
        flag, shared = swap.codegen_rules(copy)
        readers = [a for a in register_contracts.CONTRACTS if register_contracts.reads(a)]
        check(flag and all(a in shared for a in readers),
              'the copy keeps registers in locals and shares every reader of a contract (%d readers)' % len(readers))
        check(not swap.physical_offset_in_code(copy, 'windows') and not swap.physical_offset_in_code(copy, 'linux'),
              'the copy (SDK 0.12) adds no physical offset in code on Windows or Linux')

    # The real tables of this checkout: the swap tool and the tracker see the same passes.
    tracker = {'%08X' % a for a, r in verification.load_verification(str(ROOT)).items() if r['result'] == 'pass'}
    ours = {a for a, r in swap.verify_results().items() if r == 'pass'}
    check(tracker == ours, 'the swap tool sees the passes the tracker sees (%d)' % len(ours))

    # The real list of this checkout: every listed function is skipped for the decision, by a list and in the set
    # of every pass.
    real = swap.stays_addresses()
    check('825A74E0' in real, 'this checkout lists 0x825A74E0 as recompiled code that stays (%d listed)' % len(real))
    want = {a: swap.STAYS_REASON for a in real}
    handle, name = tempfile.mkstemp(prefix='t0141_list_', suffix='.txt', dir=str(build))
    os.close(handle)
    listed = Path(name)
    try:
        listed.write_text(''.join('0x%s\n' % a for a in sorted(real)), encoding='utf-8')
        sources = run_all.source_index()
        chosen, skipped = swap.selection(types.SimpleNamespace(list=str(listed), set='pass'), sources)
    finally:
        listed.unlink()
    check(not chosen and skipped == want, 'a list of the listed functions of this checkout chooses none')
    chosen, skipped = swap.selection(types.SimpleNamespace(list=None, set='pass'), sources)
    check(all(a not in chosen and skipped.get(a) == swap.STAYS_REASON for a in real),
          'the set of every pass of this checkout names each listed function, for the decision')

    print('%d failed' % len(FAILS) if FAILS else 'all passed')
    return 1 if FAILS else 0


if __name__ == '__main__':
    sys.exit(main())
