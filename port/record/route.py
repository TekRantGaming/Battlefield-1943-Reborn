"""The build of the fixed route of Level 3 (task T-0011, docs/verify/levels.md).

  python -I port/record/route.py prepare [--set spike|pass] [--list FILE]
  python -I port/record/route.py build [--folder bf-route]

Then scripts/verify/level3/play.py plays a route once.

prepare: the swap objects of port/swap/swap.py, and what makes a route repeat:
  - a guest clock that moves with the frames and random bytes from a counter (bf_route.h, forced onto the
    recompiled code as one more precompiled header);
  - a copy of Reborn's bots.cpp in build/route with that clock, fixed seeds, the level scan on the server's thread
    and bots that play with no human on the server. The private copy's own file is not changed. The copy is in the
    ignored build folder and never committed.
  - a copy of Reborn's dev_pad.cpp (BF_DEV_TOOLS builds) whose script reads the same clock, so a press comes at a
    frame, not at a second of the PC's clock (task T-0137, the client route). A build without the file adds none.
  - a copy of Reborn's native_x_renderer_bf1943.cpp that includes bf_route_render.h before its list of hooks, so the
    client route hashes what the renderer is given (task T-0137).

build: the private copy (local/reborn, or the one BF_ROUTE_REBORN names) in a build folder of its own, bf-route by
default, through the cmake hook of swap.py. --folder names another one, so that two tasks do not build into one
folder.
"""
import argparse
import os
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'port' / 'swap'))
import swap  # noqa: E402

PRESET = 'bf-route'
OUT = ROOT / 'build' / 'route'

CLOCK = '''int64_t bf_route_nanoseconds();
struct RouteClock {
  using duration = std::chrono::steady_clock::duration;
  using rep = duration::rep;
  using period = duration::period;
  using time_point = std::chrono::steady_clock::time_point;
  static time_point now() {
    return time_point(std::chrono::duration_cast<duration>(std::chrono::nanoseconds(::bf_route_nanoseconds())));
  }
};
'''

# What changes in the copy of bots.cpp: the text, what takes its place, and how often it must be there.
BOTS = (
    ('namespace bf1943 {\nstd::string CurrentMapTitle();',
     CLOCK + 'namespace bf1943 {\nstd::string CurrentMapTitle();', 1),
    ('using Clock = std::chrono::steady_clock;', 'using Clock = RouteClock;', 1),
    ('std::random_device{}()', '1943u', 2),
    ('const bool pause = g.humans == 0;', 'const bool pause = false;', 1),
    ('      std::thread([base, s = scan] {\n', '      ([base, s = scan] {\n', 1),
    ('      }).detach();\n    }\n    if (!scan->done) return;', '      })();\n    }\n    if (!scan->done) return;', 1),
)

# The same for the bots.cpp of Reborn 0.4.8.7 (task T-0240). Its pause also reads a setting and a cvar, so the
# route sets it false the same way. Its knife at a fence reads the PC's clock itself, not Clock, so that read takes
# the guest clock too (the rest of the file compares it with times of the guest clock).
BOTS_0487 = BOTS[:3] + (
    ('const bool pause = g.humans == 0 && !alone_env && !REXCVAR_GET(bf_bots_play_alone);',
     'const bool pause = false;', 1),
) + BOTS[4:] + (
    ('if (std::chrono::steady_clock::now() < bot.melee_until', 'if (RouteClock::now() < bot.melee_until', 1),
)

# Each Reborn whose bots.cpp the route knows: the first whose texts are all there as often as expected is used.
BOTS_VERSIONS = (('0.4.8 testing', BOTS), ('0.4.8.7', BOTS_0487))


# What changes in the copy of dev_pad.cpp: its one read of the PC's clock reads the guest clock.
PAD = (
    ('namespace bf1943 {\nnamespace {', CLOCK + 'namespace bf1943 {\nnamespace {', 1),
    ('std::chrono::steady_clock::now()', 'RouteClock::now()', 1),
)


# What changes in the copy of native_x_renderer_bf1943.cpp: the hooks tell the route of each call first.
RENDER = (
    ('#include "native_x_renderer_bf1943_hooks.inc"',
     '#include "bf_route_render.h"\n#include "native_x_renderer_bf1943_hooks.inc"', 1),
)


def route_render(text):
    """The route's native_x_renderer_bf1943.cpp from Reborn's. A text not there as often as expected stops the build."""
    for old, new, count in RENDER:
        if text.count(old) != count:
            raise SystemExit('native_x_renderer_bf1943.cpp of the copy changed: %r is there %d times, not %d' %
                             (old[:60], text.count(old), count))
        text = text.replace(old, new)
    return text


def route_pad(text):
    """The route's dev_pad.cpp from Reborn's. A text that is not there as often as expected stops the build."""
    for old, new, count in PAD:
        if text.count(old) != count:
            raise SystemExit('dev_pad.cpp of the copy changed: %r is there %d times, not %d' %
                             (old[:60], text.count(old), count))
        text = text.replace(old, new)
    return text


def route_bots(text):
    """The route's bots.cpp from Reborn's, by the changes of the first version in BOTS_VERSIONS whose texts are all
    there as often as expected. When no version fits, the build stops and names what each one misses."""
    misses = []
    for version, changes in BOTS_VERSIONS:
        wrong = ['%r is there %d times, not %d' % (old[:60], text.count(old), count)
                 for old, _, count in changes if text.count(old) != count]
        if wrong:
            misses.append('%s: %s' % (version, '; '.join(wrong)))
            continue
        for old, new, _ in changes:
            text = text.replace(old, new)
        return text + '\n#include "bf_route_state.inc"\n'
    raise SystemExit('bots.cpp of the copy changed, no known version fits. ' + ' | '.join(misses))


# Imports bf_route.h already gives other bodies to.
OWN_IMPORTS = ('NetDll_XNetRandom', 'KeQuerySystemTime')


def import_names(generated):
    """The imports the generated code calls (__imp__<name>(ctx, base)), in order of name."""
    names = set()
    pattern = re.compile(r'\b__imp__([A-Za-z_][A-Za-z0-9_]*)\(ctx, base\)')
    for path in sorted(generated.glob('*_recomp.*.cpp')):
        for name in pattern.findall(path.read_text(encoding='utf-8', errors='replace')):
            if not name.startswith('sub_') and name not in OWN_IMPORTS:
                names.add(name)
    return sorted(names)


def trace_files(names):
    """bf_route_imports.h, forced onto the generated code after bf_route.h, gives each import call of the generated
    code a body that tells bf_route.cpp of the call before (bf_route_import_enter, which may make the call itself)
    and after (bf_route_import). bf_route_imports.cpp has those bodies, the names of the imports and the imports
    themselves by number. The client route's detail table hashes what the main loop's imports answered in each
    frame, BF_ROUTE_TRACE lists each call, to see where two runs part, and BF_ROUTE_NET_REPLAY gives the main loop's
    network calls the answers of an earlier run."""
    header = ['// Made by port/record/route.py. Not tracked.', '#pragma once']
    # SDK 0.10 (0.4.8 testing) has rex/ppc.h; SDK 0.12 (Reborn 0.4.8.7) has only the headers of rex/ppc/ (T-0240).
    body = ['// Made by port/record/route.py. Not tracked.', '#if __has_include(<rex/ppc.h>)', '#include <rex/ppc.h>',
            '#else', '#include <rex/ppc/context.h>', '#include <rex/ppc/recompiled_code.h>', '#endif', '',
            'extern "C" bool bf_route_import_enter(int id, PPCContext &ctx, uint8_t *base);',
            'extern "C" void bf_route_import(int id, PPCContext &ctx);',
            'extern "C" const char *const bf_route_import_names[] = {']
    body += ['    "%s",' % name for name in names] + ['    nullptr,', '};', '']
    for name in names:
        body.append('REX_EXTERN(__imp__%s);' % name)
    body += ['', 'extern "C" void (*const bf_route_import_calls[])(PPCContext &, uint8_t *) = {']
    body += ['    __imp__%s,' % name for name in names] + ['    nullptr,', '};', '']
    for i, name in enumerate(names):
        header.append('REX_EXTERN(bf_route_imp_%s);' % name)
        header.append('#define __imp__%s bf_route_imp_%s' % (name, name))
        body.append('REX_EXTERN(bf_route_imp_%s)' % name)
        body.append('{')
        body.append('    if (!bf_route_import_enter(%d, ctx, base))' % i)
        body.append('        __imp__%s(ctx, base);' % name)
        body.append('    bf_route_import(%d, ctx);' % i)
        body.append('}')
    return '\n'.join(header) + '\n', '\n'.join(body) + '\n'


def fragment(swap_cmake, bots, pad=None, render=None, imports=None):
    here, port = HERE.as_posix(), (ROOT / 'port' / 'swap').as_posix()
    runtime = here + '/bf_route.cpp'
    copy = bots.as_posix()
    pad_lines = []
    if pad:
        # Only a build that has dev_pad.cpp (BF_DEV_TOOLS) gets the copy in its place.
        pad_lines = [
            'list(FIND bf_route_sources "src/dev_pad.cpp" bf_route_pad)',
            'if(NOT bf_route_pad EQUAL -1)',
            '    list(REMOVE_ITEM bf_route_sources "src/dev_pad.cpp")',
            '    list(APPEND bf_route_sources "%s")' % pad.as_posix(),
            '    set_source_files_properties("%s" PROPERTIES SKIP_PRECOMPILE_HEADERS ON' % pad.as_posix(),
            '        INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/src")',
            'endif()',
        ]
    if render:
        # The renderer's hooks of the game, with the route's call first (bf_route_render.h).
        pad_lines += [
            'list(FIND bf_route_sources "src/native_x_renderer_bf1943.cpp" bf_route_render)',
            'if(bf_route_render EQUAL -1)',
            '    message(FATAL_ERROR "bf_route: src/native_x_renderer_bf1943.cpp is not a source of bf1943")',
            'endif()',
            'list(REMOVE_ITEM bf_route_sources "src/native_x_renderer_bf1943.cpp")',
            'list(APPEND bf_route_sources "%s")' % render.as_posix(),
            'set_source_files_properties("%s" PROPERTIES SKIP_PRECOMPILE_HEADERS ON' % render.as_posix(),
            '    INCLUDE_DIRECTORIES "%s;${CMAKE_CURRENT_SOURCE_DIR}/src")' % here,
        ]
    includes = '%s;%s;${CMAKE_CURRENT_SOURCE_DIR}/src;${CMAKE_CURRENT_SOURCE_DIR}/generated/default' % (here, port)
    trace_lines = []
    if imports:
        # The import bodies of the trace, and their header after bf_route.h on the generated code.
        trace_lines = [
            'target_sources(bf1943 PRIVATE "%s/bf_route_imports.cpp")' % imports.as_posix(),
            'set_source_files_properties("%s/bf_route_imports.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON' %
            imports.as_posix(),
            '    INCLUDE_DIRECTORIES "%s")' % includes,
            'target_precompile_headers(${bf_route_recomp} PRIVATE "%s/bf_route_imports.h")' % imports.as_posix(),
        ]
    return '\n'.join([
        '# Made by port/record/route.py. Not tracked.',
        'include("%s")' % swap_cmake.as_posix(),
        # The generated code's target: bf1943_recompiled under SDK 0.12 (Reborn 0.4.8.7), bf1943_recomp under SDK
        # 0.10 (0.4.8 testing). Task T-0240.
        'if(TARGET bf1943_recompiled)',
        '    set(bf_route_recomp bf1943_recompiled)',
        'elseif(TARGET bf1943_recomp)',
        '    set(bf_route_recomp bf1943_recomp)',
        'else()',
        '    message(FATAL_ERROR "bf_route: no target bf1943_recompiled (SDK 0.12) or bf1943_recomp (SDK 0.10)")',
        'endif()',
        'get_target_property(bf_route_sources bf1943 SOURCES)',
        'list(FILTER bf_route_sources EXCLUDE REGEX "(^|/)src/bots\\\\.cpp$")',
        *pad_lines,
        'set_property(TARGET bf1943 PROPERTY SOURCES ${bf_route_sources})',
        'target_sources(bf1943 PRIVATE "%s" "%s")' % (runtime, copy),
        'set_source_files_properties("%s" "%s" PROPERTIES SKIP_PRECOMPILE_HEADERS ON' % (runtime, copy),
        '    INCLUDE_DIRECTORIES "%s")' % includes,
        'target_precompile_headers(${bf_route_recomp} PRIVATE "%s/bf_route.h")' % here,
        *trace_lines,
        ''])


def write_if_changed(path, text):
    if not path.exists() or path.read_text(encoding='utf-8') != text:
        path.write_text(text, encoding='utf-8', newline='\n')


def prepare(opts):
    opts.platform = 'windows'
    swap.out_dir = lambda: OUT / 'swap'
    swap.prepare(opts)
    source = (swap.reborn_dir() / 'bf' / 'src' / 'bots.cpp').read_text(encoding='utf-8')
    bots = OUT / 'route_bots.cpp'
    write_if_changed(bots, route_bots(source))
    pad = None
    pad_source = swap.reborn_dir() / 'bf' / 'src' / 'dev_pad.cpp'
    if pad_source.exists():
        pad = OUT / 'route_pad.cpp'
        write_if_changed(pad, route_pad(pad_source.read_text(encoding='utf-8')))
    render = OUT / 'route_render.cpp'
    render_source = swap.reborn_dir() / 'bf' / 'src' / 'native_x_renderer_bf1943.cpp'
    write_if_changed(render, route_render(render_source.read_text(encoding='utf-8')))
    names = import_names(swap.reborn_dir() / 'bf' / 'generated' / 'default')
    if not names:
        raise SystemExit('no import calls found in the generated code of the copy')
    header, body = trace_files(names)
    write_if_changed(OUT / 'bf_route_imports.h', header)
    write_if_changed(OUT / 'bf_route_imports.cpp', body)
    write_if_changed(OUT / 'swap.cmake', fragment(OUT / 'swap' / 'swap.cmake', bots, pad, render, OUT))
    print('prepared: %s' % (OUT / 'swap.cmake'))


def build(opts):
    swap.PRESET = opts.folder
    swap.out_dir = lambda: OUT
    swap.build(opts)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('prepare')
    p.add_argument('--set', choices=('spike', 'pass'), default='spike')
    p.add_argument('--list')
    p = sub.add_parser('build')
    p.add_argument('--folder', default=PRESET,
                   help='the build folder under bf/out/build of the copy (bf-route-client: the client route)')
    opts = ap.parse_args()
    if os.environ.get('BF_ROUTE_REBORN'):
        # Another private copy than local/reborn (play.py reads the same setting).
        swap.reborn_dir = lambda: Path(os.environ['BF_ROUTE_REBORN'])
    {'prepare': prepare, 'build': build}[opts.cmd](opts)


if __name__ == '__main__':
    main()
