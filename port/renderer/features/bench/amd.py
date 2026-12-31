"""What our shaders need of AMD's chips, without a card of AMD: Mesa's driver plays each chip on Linux (no_card.cpp).

  python -I port/renderer/features/bench/amd.py build [--name NAME] [--source FOLDER]
  python -I port/renderer/features/bench/amd.py run TAPE [--chips VANGOGH,POLARIS10] [--looks high] [--set FILE | --list FILE]
                                                    [--text] [--with NAME=VALUE ...] [--result NAME]
  python -I port/renderer/features/bench/amd.py table [NAME ...] [--chip VANGOGH] [--match TEXT]

On Windows everything runs in the Linux beside it (WSL, Ubuntu-24.04), which has the compiler and Mesa's drivers.
run plays the frames of a tape as that chip: the driver answers for the chip, compiles every pipeline for it and records
every command, and nothing is drawn. An error, a refused format or a fall of the driver shows here. table gives what the
driver's compiler says of each program: its instructions and the cycles that one wave of 32 or 64 pixels keeps the chip
busy. That is the compiler's reckoning and no measurement: it knows nothing of memory, and counts a loop by a guess.

VANGOGH is the Steam Deck, POLARIS10 the RX 470 to 590, RAVEN the graphics in the Ryzen processors of 2018, NAVI10 the
RX 5700, NAVI33 the RX 7600.
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
OUT = ROOT / 'build' / 'bench' / 'card'
DISTRIBUTION = 'Ubuntu-24.04'
CHIPS = 'VANGOGH,POLARIS10'
# What stands in the table, by the driver's names.
NUMBERS = (('Instructions', 'instr'), ('Inverse Throughput', 'cycles'), ('Latency', 'latency'), ('VGPRs', 'vgprs'),
           ('Subgroups per SIMD', 'waves'))


def linux(path):
    """A path of Windows as the Linux beside it names it."""
    path = str(path).replace('\\', '/')
    return '/mnt/%s%s' % (path[0].lower(), path[2:]) if path[1:2] == ':' else path


def linux_run(arguments, environment=None):
    if os.name == 'nt':
        words = ['env'] + ['%s=%s' % pair for pair in (environment or {}).items()] + [str(a) for a in arguments]
        return subprocess.run(['wsl.exe', '-d', DISTRIBUTION, '--exec'] + words).returncode
    return subprocess.run([str(a) for a in arguments], env=dict(os.environ, **(environment or {}))).returncode


def inside(a):
    """The build itself, in Linux: the bench of a tree, and the library that stands in front of the loader."""
    import bflib
    bflib.main_root = lambda: a.main  # git's link to the main checkout names a path of Windows. Others ask when imported.
    import card_bench
    folder = OUT / a.name
    folder.mkdir(parents=True, exist_ok=True)
    tools = folder / 'tools'
    tools.mkdir(exist_ok=True)
    compiler = next((c for c in ('/usr/bin/clang++-20', '/usr/bin/clang++') if os.path.exists(c)), None)
    if not compiler:
        sys.exit('amd.py: no clang++ in this Linux')
    (tools / 'clang++').write_text('#!/bin/sh\nexec %s "$@"\n' % compiler, newline='\n')
    os.chmod(tools / 'clang++', 0o755)
    os.environ['PATH'] = '%s:%s' % (tools, os.environ['PATH'])
    headers = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    made = subprocess.run([compiler, '-std=c++20', '-O2', '-Wall', '-Wextra', '-Wno-missing-field-initializers', '-shared', '-fPIC',
                           '-fvisibility=hidden', '-isystem', str(headers), str(HERE / 'no_card.cpp'), '-o',
                           str(folder / 'libvulkan.so.1'), '-ldl'])
    if made.returncode:
        return 1
    print(card_bench.build(Path(a.source) if a.source else ROOT, a.name))
    return 0


def build(a):
    sys.path.insert(0, str(ROOT / 'scripts'))
    import bflib
    main = bflib.main_root()
    words = ['python3', '-I', '-c', 'import sys; sys.path[:0] = [%r, %r]; sys.argv[0] = "amd.py"; import amd; sys.exit(amd.main())' % (
        linux(HERE), linux(ROOT / 'scripts')), 'inside', '--name', a.name, '--main', linux(main)]
    words += ['--source', linux(Path(a.source).resolve())] if a.source else []
    return linux_run(words, {'BF_JOBS': os.environ.get('BF_JOBS', '2'), 'PYTHONDONTWRITEBYTECODE': '1'})


def run(a):
    sys.path.insert(0, str(HERE))
    import card_bench
    folder = OUT / a.name
    failed = 0
    for chip in a.chips.split(','):
        (OUT / (a.result or a.name)).mkdir(parents=True, exist_ok=True)
        written = OUT / (a.result or a.name) / ('%s.stats' % chip)
        written.unlink(missing_ok=True)
        environment = {'RADV_FORCE_FAMILY': chip, 'VK_ICD_FILENAMES': '/usr/share/vulkan/icd.d/radeon_icd.json',
                       'LD_LIBRARY_PATH': linux(folder), 'BF_NO_CARD': linux(written), 'MESA_SHADER_CACHE_DISABLE': '1'}
        environment.update(word.split('=', 1) for word in a.more)
        if a.text:
            text = OUT / (a.result or a.name) / ('%s.text' % chip)
            text.mkdir(exist_ok=True)
            environment['BF_NO_CARD_TEXT'] = linux(text)
        words = [linux(folder / 'card_bench'), linux(Path(a.tape).resolve()), '--screen', a.screen, '--play', str(a.times),
                 '--frames', str(a.frames)] + card_bench.looks(a.looks.split(','))
        words += ['--set', linux(Path(a.set).resolve())] if a.set else []
        words += ['--list', linux(Path(a.list).resolve())] if a.list else []
        print('== %s' % chip, flush=True)
        code = linux_run(words, environment)
        print('%s: %s' % (chip, 'ended well' if not code else 'ENDED WITH %d' % code), flush=True)
        failed += bool(code)
    return 1 if failed else 0


def programs(file):
    """{name: {stage: {number: value}}} of a run's list. A program without a name has its pipeline's number."""
    stages, names = {}, {}
    for line in file.read_text(encoding='utf-8', errors='replace').splitlines():
        cells = line.split('\t')
        if cells[0] == 'name':
            names[cells[1]] = cells[2]
        elif cells[0] == 'stage':
            values = dict(c.split('=', 1) for c in cells[3:] if '=' in c)
            stages.setdefault(cells[1], {})[cells[2]] = {k: float(v) for k, v in values.items()}
    return {names.get(pipeline, '#' + pipeline): held for pipeline, held in stages.items()}


def table(a):
    names = a.names or ['linux']
    found = {name: programs(OUT / name / ('%s.stats' % a.chip)) for name in names}
    rows = sorted({(program, stage) for held in found.values() for program, stages in held.items() for stage in stages
                   if (program[0] != '#' or a.all) and a.match.lower() in program.lower()})
    print('%s%s' % (' ' * 44, ''.join('%-*s' % (8 * len(NUMBERS) + 2, name) for name in names)))
    print('%-44s%s' % (a.chip, ''.join(''.join('%8s' % short for _, short in NUMBERS) + '  ' for _ in names)))
    for program, stage in rows:
        cells = ''
        for name in names:
            held = found[name].get(program, {}).get(stage)
            cells += ''.join('%8.0f' % held.get(k, 0) if held else '%8s' % '' for k, _ in NUMBERS) + '  '
        print('%-44s%s' % (('%s, %s' % (program, stage))[:43], cells))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='command', required=True)
    for command, function in (('build', build), ('inside', inside), ('run', run), ('table', table)):
        p = sub.add_parser(command)
        p.set_defaults(function=function)
        if command != 'table':
            p.add_argument('--name', default='linux')
        if command in ('build', 'inside'):
            p.add_argument('--source')
        if command == 'inside':
            p.add_argument('--main', required=True)
        if command == 'run':
            p.add_argument('tape')
            p.add_argument('--chips', default=CHIPS)
            p.add_argument('--looks', default='high')
            p.add_argument('--screen', default='1920x1080')
            p.add_argument('--set')
            p.add_argument('--list')
            p.add_argument('--with', dest='more', action='append', default=[], metavar='NAME=VALUE')
            p.add_argument('--result', help='the folder for what was found, if not that of the program')
            p.add_argument('--text', action='store_true', help="the shaders' machine code too, in <name>/<chip>.text")
            p.add_argument('--times', type=int, default=3)
            p.add_argument('--frames', type=int, default=3)
        if command == 'table':
            p.add_argument('names', nargs='*')
            p.add_argument('--chip', default='VANGOGH')
            p.add_argument('--match', default='')
            p.add_argument('--all', action='store_true', help="the pipelines without a name, the game's, as well")
    a = ap.parse_args()
    return a.function(a)


if __name__ == '__main__':
    sys.exit(main())
