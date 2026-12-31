"""Run every recompiled function on both runtimes and compare (task T-0098, differential_host.cpp).

  python -I port/runtime/tests/differential_run.py build [--forms | --orders]
  python -I port/runtime/tests/differential_run.py run [--forms | --orders] [--runs N] [--jobs N] [--seed N] [--planted]
                                                       [--only FILE]

Both sides must be compiled first (runtime_build.py compile, and the same with --side sdk). BF_GAME_CODE says which form
of the game's code. run writes build/runtime/windows/differential_<form>.tsv: address, returned equal, faulted equal,
different, what differs, loops without an end, only another NaN.
--forms compares the two forms of the game's code with each other, both on our runtime: compile first with
BF_GAME_CODE=locals and with BF_GAME_CODE=context. Then only what a caller may see counts (differential_host.cpp).
--orders compares the code as the program has it, by address, with functions merged into their callers and with the
measured profile, with the generator's own files and no profile (runtime_build.py compile, once as it is and once with
BF_GAME_ORDER=generator BF_PROFILE=none). Both are on our runtime: only what a caller may see counts here too.
--planted changes our side's memory on purpose. That run must find differences.
"""
import argparse
import collections
import concurrent.futures
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), 'build'))
import runtime_build as build  # noqa: E402

HOST = os.path.join(build.OUT, 'differential_host.exe')
EXIT_FIRST_HUNG, EXIT_SECOND_HUNG = 3, 4
ANOTHER_PLACE = 64  # differential_host.cpp, kPlace
# Functions of a form that may differ from the reference, and why.
KNOWN = {'locals': {
    # Three vector loads. With two bad addresses the compiler's order of the loads says which one faults.
    '828AD178': 8,
}}


def side_library(form, side):
    return os.path.join(build.OUT, 'test_%s_%s%s.dll' % (form, side, '' if build.by_address() else '_generator'))


def take_order(args, side_number):
    """Sets which order and profile of the game's code the next steps mean."""
    if args.orders:
        for name, value in (('BF_GAME_ORDER', 'generator'), ('BF_PROFILE', 'none')):
            os.environ.pop(name, None)
            if side_number:
                os.environ[name] = value


def side_folder(side):
    folder = os.path.join(build.OUT, 'tests', 'differential_%s_%s' % (build.form(), side))
    os.makedirs(folder, exist_ok=True)
    return folder


def pair(args):
    """(form, side) of the side that is tested, and of its reference."""
    if args.orders:
        return [('locals', 'ours'), ('locals', 'ours')]
    return [('locals', 'ours'), ('context', 'ours')] if args.forms else [(build.form(), 'ours'), (build.form(), 'sdk')]


def libraries(args):
    """The two libraries of pair."""
    out = []
    for number, (form, side) in enumerate(pair(args)):
        take_order(args, number)
        out.append(side_library(form, side))
    take_order(args, 0)
    return out


def command_build(args):
    if not build.WINDOWS:
        raise SystemExit('this test is Windows only')
    names = None
    for number, (form, side) in enumerate(pair(args)):
        os.environ['BF_GAME_CODE'] = form
        take_order(args, number)
        found = build.import_names(build.objects(side))
        if names is not None and names != found:
            print('the two sides import different names')
            return 1
        names = found
        imports = os.path.join(side_folder(side), 'test_imports.cpp')
        with open(imports, 'w', encoding='utf-8', newline='\n') as out:
            out.write('#include <cstdint>\nstruct PPCContext;\n'
                      'extern "C" void bf_test_import(std::uint32_t, PPCContext &, std::uint8_t *);\n')
            for index, name in enumerate(names):
                out.write('extern "C" void %s(PPCContext &c, std::uint8_t *b) { bf_test_import(%d, c, b); }\n'
                          % (name, index))
        reference = 'side_sdk_newer.cc' if form == 'locals' else 'side_sdk.cpp'
        extra = [imports, os.path.join(HERE, reference if side == 'sdk' else 'side_ours.cpp')]
        if side == 'sdk':
            code = link_reference(extra)
        else:
            code = build.link_shared(side, side_library(form, side), extra, ['-I' + HERE])
        if code:
            return code
        print('built %s' % side_library(form, side))
    args = [build.tool('clang++'), '-O1', '-std=gnu++23', '-msse4.1', '-fms-extensions', '-D_DLL', '-D_MT',
            '-Xclang', '--dependent-lib=msvcrt', '-D_CRT_SECURE_NO_WARNINGS', '-I' + build.INCLUDE, '-fuse-ld=lld',
            '-nostdlib', '-nostartfiles', os.path.join(HERE, 'differential_host.cpp'), '-o', HOST, '-lmsvcrt',
            '-lucrt', '-lvcruntime', '-lmsvcprt', '-lkernel32', '-Xlinker', '/STACK:67108864',
            '-Xlinker', '/subsystem:console']
    subprocess.run(args, check=True)
    print('built %s' % HOST)
    return 0


def link_reference(extra):
    """SDK 0.10's side also needs fmt and spdlog: its logging macros are inline in its headers."""
    cxx = build.tool('clang++')
    made = []
    for source in extra:
        obj = os.path.join(side_folder('sdk'), 'extra_%s.o' % os.path.splitext(os.path.basename(source))[0])
        subprocess.run([cxx] + build.common_flags() + build.side_flags('sdk') + ['-I' + HERE, '-c', source,
                                                                                 '-o', obj], check=True)
        made.append(obj)
    response = os.path.join(side_folder('sdk'), 'test.rsp')
    with open(response, 'w', encoding='utf-8') as out:
        out.write('\n'.join('"%s"' % p.replace('\\', '/') for p in build.objects('sdk') + made))
    lib = os.path.join(os.path.dirname(build.sdk_include()), 'lib')
    logging = [os.path.join(lib, n) for n in ('spdlog.lib', 'fmt.lib')] if build.form() == 'context' else []
    args = [cxx, '-shared', '-fuse-ld=lld', '-nostdlib', '-nostartfiles', '-o', side_library(build.form(), 'sdk'),
            '@' + response] + logging + ['-lmsvcrt', '-lucrt', '-lvcruntime', '-lmsvcprt', '-lkernel32', '-loldnames']
    r = subprocess.run(args, capture_output=True, text=True, errors='replace')
    if r.returncode:
        print((r.stderr or r.stdout)[:6000])
    return r.returncode


def run_shard(args, shard):
    """One shard, started again behind each function that hung or took the process down."""
    path = os.path.join(build.OUT, 'differential_%d.part' % shard)
    open(path, 'w').close()
    image = os.path.join(build.bflib.local_dir(), 'image.bin')
    first_side, second_side = args.libraries
    environment = dict(os.environ, BF_TEST_FORMS='1' if args.forms or args.orders else '0',
                       BF_TEST_ORDERS='1' if args.orders else '0')
    rows, stopped, first = {}, [], 0
    while True:
        try:
            code = subprocess.run(
                [HOST, first_side, second_side, image, str(shard), str(args.jobs), str(first),
                 str(args.runs), str(args.seed), '1' if args.planted else '0', path]
                + ([os.path.abspath(args.only)] if args.only else []),
                capture_output=True, timeout=args.shard_timeout, creationflags=subprocess.CREATE_NO_WINDOW,
                cwd=build.OUT, env=environment).returncode
        except subprocess.TimeoutExpired:
            code = -1
        last, ended = None, False
        with open(path, encoding='ascii') as inp:
            for line in inp:
                part = line.split()
                if part[0] == 'start':
                    last = (int(part[1]), part[2])
                elif part[0] == 'done':
                    rows[part[2]] = [int(v) for v in part[3:]]
                    last = None
                elif part[0] == 'end':
                    ended = True
        if ended:
            return rows, stopped, None
        if last is None:
            return rows, stopped, 'shard %d ended with %d and no function running' % (shard, code)
        stopped.append((last[1], code))
        first = last[0] + 1


def command_run(args):
    began = time.time()
    args.libraries = libraries(args)
    rows, stopped, broken = {}, [], []
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for part_rows, part_stopped, problem in pool.map(lambda s: run_shard(args, s), range(args.jobs)):
            rows.update(part_rows)
            stopped += part_stopped
            if problem:
                broken.append(problem)
    name = 'differential_%s%s.tsv' % ('forms' if args.forms else 'orders' if args.orders else build.form(),
                                      '_planted' if args.planted else '_only' if args.only else '')
    with open(os.path.join(build.OUT, name), 'w', encoding='utf-8', newline='\n') as out:
        for address, values in sorted(rows.items()):
            out.write('%s\t%s\n' % (address, '\t'.join(map(str, values))))
        for address, code in sorted(stopped):
            out.write('%s\tstopped\t%d\n' % (address, code))
    known = {} if args.forms or args.orders or args.planted else KNOWN.get(build.form(), {})
    place = [a for a, v in rows.items() if v[2] and v[3] == ANOTHER_PLACE]
    different = [a for a, v in rows.items() if v[2] and known.get(a) != v[3] and a not in place]
    codes = collections.Counter(code for _, code in stopped)
    print('%d functions compared in %.0f s, %d runs each' % (len(rows), time.time() - began, args.runs))
    print('  runs that returned the same: %d' % sum(v[0] for v in rows.values()))
    print('  runs that faulted the same:  %d' % sum(v[1] for v in rows.values()))
    print('  runs that differ:            %d, in %d functions' % (sum(v[2] for v in rows.values()), len(different)))
    print('  runs with another NaN only:  %d, in %d functions' % (sum(v[5] for v in rows.values()),
                                                                 sum(1 for v in rows.values() if v[5])))
    if args.orders:
        print('  functions with two bad addresses that stopped at the other one: %s' % (' '.join(sorted(place)) or 'none'))
    print('  functions that may differ (KNOWN): %s' % (', '.join(a for a in known if rows.get(a, [0] * 3)[2]) or 'none'))
    print('  functions with a run that returned: %d' % sum(1 for v in rows.values() if v[0]))
    print('  runs left out, no end in the reference: %d' % sum(v[4] for v in rows.values()))
    print('  stopped: %d by a hang of the reference, %d by a hang of ours only, %d by the process ending'
          % (codes[EXIT_FIRST_HUNG], codes[EXIT_SECOND_HUNG],
             len(stopped) - codes[EXIT_FIRST_HUNG] - codes[EXIT_SECOND_HUNG]))
    for address in sorted(different)[:40]:
        print('  differs: %s %s' % (address, rows[address]))
    for problem in broken:
        print('  ' + problem)
    bad = broken or codes[EXIT_SECOND_HUNG] or different
    if args.planted:
        return 0 if different else 1
    return 1 if bad else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    make = sub.add_parser('build')
    run = sub.add_parser('run')
    for one in (make, run):
        one.add_argument('--forms', action='store_true', help='the two forms of the code, both on our runtime')
        one.add_argument('--orders', action='store_true', help='the code as the program has it, against the plain one')
    run.add_argument('--runs', type=int, default=16, dest='runs')
    run.add_argument('--jobs', type=int, default=4)
    run.add_argument('--seed', type=int, default=1943)
    run.add_argument('--planted', action='store_true')
    run.add_argument('--only', help='a file of addresses in hex, one a line')
    run.add_argument('--shard-timeout', type=int, default=3000)
    run.set_defaults(handler=command_run)
    args = parser.parse_args()
    if args.orders and args.command == 'build':  # both have the names of the imports from the same headers
        os.environ['BF_GAME_CODE'] = 'locals'
    return (args.handler if args.command == 'run' else command_build)(args)


if __name__ == '__main__':
    sys.exit(main())
