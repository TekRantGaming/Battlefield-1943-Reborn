"""What a whole frame costs the graphics card with our features on, piece by piece, without the game (card_bench.cpp).

  python -I port/renderer/features/bench/card_bench.py run TAPE [--screens 1280x720,1920x1080,3200x1800]
         [--looks potato,low,medium,high,ultra] [--ratio 1.5] [--name NAME] [--source FOLDER] [--seconds N]
  python -I port/renderer/features/bench/card_bench.py turns TAPE A B [--looks high] [--rounds N] [...]
  python -I port/renderer/features/bench/card_bench.py table NAME [NAME ...] [--by half]
  python -I port/renderer/features/bench/card_bench.py pieces NAME --look high [--screen 3200x1800] [--tape wake]
  python -I port/renderer/features/bench/card_bench.py pictures TAPE --name NAME [--source FOLDER] [--loops N]
  python -I port/renderer/features/bench/card_bench.py compare NAME NAME

A tape is a recording of the game's calls and holds the game's memory: only under local/ (port/renderer/draw/src/tape.h).
The looks are the steps of ../api/test/effects/run.py: the menu's presets and each effect alone. --source names another
tree whose port/renderer is built in place of this one, for the numbers before a change. Results: build/bench/card/NAME.

run plays all looks by turns in one program for each screen. turns runs two builds one after the other, again and again,
and puts what each measured together: for a change without a switch. table gives the milliseconds of a frame by the
picture's parts, pieces each piece of it. A piece is a render pass, a dispatch, a copy, or what stands between two of
them. The table has a tenth, a quarter or half of the rounds: what other programs do to the card makes a piece longer and
never shorter, so on a busy PC the lower ones say more.

The card's clock follows its load. The program prints it, the table repeats it.

The bench draws as the program does, with pixel shaders that know their textures (docs/r2d/core.md), and its last line says
for how many draws that holds. With BF_RENDER_MATCH=0 it draws with the general ones, which cost more and which the game
hardly uses: table, compare and whoever asks sums() refuse such results, and those that do not say it. --general, or
BF_BENCH_GENERAL=1, takes them on purpose.
"""
import argparse
import importlib.util
import os
import platform
import re
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
RENDERER = ROOT / 'port' / 'renderer'
OUT = ROOT / 'build' / 'bench' / 'card'
sys.path[:0] = [str(RENDERER / 'features' / 'api' / 'test'), str(RENDERER / 'backend' / 'test'), str(ROOT / 'scripts'),
                str(ROOT / 'scripts' / 'r2d')]
import full_power  # noqa: E402
import quiet  # noqa: E402
FLAGS = ['-std=c++20', '-O2', '-DNDEBUG', '-Wall', '-Wextra', '-Wno-missing-field-initializers', '-gline-tables-only',
         '-D_CRT_SECURE_NO_WARNINGS']
SCREENS = '1280x720,1920x1080,3200x1800'
PRESETS = 'potato,low,medium,high,ultra'
# The last line of a result (Player::shaders_line).
KNOWN = re.compile(r'^# shaders that know their textures: ([\d.]+)% of', re.M)
# Reborn's settings that something in this program reads. The others belong to the game or to Reborn.
READ = ('native_', 'anisotropic_override')


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    made = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(made)
    return made


def looks(names):
    """--look for each name: a preset of the menu, or an effect of ../api/test/effects/run.py with the rest off."""
    effects = module('effects', RENDERER / 'features' / 'api' / 'test' / 'effects' / 'run.py')
    out = []
    for name in names:
        step = {'ultra': 'preset', 'none': None}.get(name, name)
        if step and step not in effects.EFFECTS:
            sys.exit('card_bench.py: no look %s' % name)
        settings = dict(effects.OFF, **(effects.EFFECTS[step] if step else {}))
        out += ['--look', name + ':' + ','.join('%s=%s' % (k, v) for k, v in settings.items() if k.startswith(READ))]
    return out


def nvidia():
    """NVIDIA's SDK as the program's own build finds it, for the films with DLSS."""
    sys.path[:0] = [str(ROOT / 'port' / 'app' / 'build')]
    import render_build
    return render_build.dlss()


def build(source, name):
    """The bench of a tree into build/bench/card/<name>. The bench itself is always this tree's."""
    draw = module('draw_test_run', RENDERER / 'draw' / 'test' / 'run.py')
    renderer, reborn = Path(source) / 'port' / 'renderer', Path(source) / 'port' / 'reborn'
    third = ROOT / 'port' / 'third_party'
    out = OUT / name
    out.mkdir(parents=True, exist_ok=True)
    features = renderer / 'features'
    # As that tree's own build lists them: another tree may have more of them.
    listed = (renderer / 'backend' / 'backend.cmake').read_text(encoding='utf-8')
    files = [renderer / 'backend' / n for n in re.findall(r'_bf_backend_dir\}/(\w+\.cpp)"', listed)]
    files += sorted((renderer / 'resources' / 'src').glob('*.cpp')) + sorted((renderer / 'draw' / 'src').glob('*.cpp'))
    files += [renderer / f.relative_to(RENDERER) for f in draw.shader_sources() if f.parent.name != 'translate']
    files += sorted((renderer / 'shaders' / 'translate').glob('*.cpp'))  # another tree may have more of them
    files += [features / 'frame' / 'frame_points.cpp', features / 'game' / 'frame.cpp', features / 'game' / 'kept_draws.cpp']
    files += [features / 'api' / n for n in ('api.cpp', 'settings.cpp')]
    files += [reborn / 'src' / n for n in ('settings.cpp', 'settings_registry.cpp', 'command_line.cpp')]
    files += [features / 'present' / 'src' / (n + '.cpp') for n in ('chain', 'passes', 'rules')]
    files += [renderer / 'sync' / 'src' / 'gamma.cpp']
    # The ground's marks and rings need the weather, which needs WeatherSphere: they stay out.
    lines = (features / 'api' / 'sources.txt').read_text(encoding='utf-8').splitlines()
    files += [renderer / n for n in lines if n.startswith('features/') and not n.startswith('features/ground/')]
    weather = features / 'weather'
    files += [weather / n for n in ('game/scene_masks.cpp', 'game/replays.cpp', 'gfx/gfx.cpp', 'gfx/gfx_ahead.cpp',
                                    'gfx/gfx_context.cpp')]
    # The bench beside the tree it is built with, so that its headers are that tree's.
    bench = features / 'bench'
    if bench.resolve() != HERE:
        bench.mkdir(exist_ok=True)
        for n in ('card_bench.cpp', 'fall.h', 'stamps.h'):
            if not (bench / n).exists() or (bench / n).read_bytes() != (HERE / n).read_bytes():
                shutil.copyfile(HERE / n, bench / n)
    files += [bench / 'card_bench.cpp']
    flags = FLAGS + ['-isystem', str(third / 'Vulkan-Headers' / 'include'), '-isystem', str(third / 'xxHash'),
                     '-I' + str(reborn / 'include')]
    # BF_LOCAL: where git's own link to the main checkout cannot be read (Linux beside Windows, docs/swap-linux.md).
    import bflib
    local = Path(os.environ.get('BF_LOCAL') or Path(bflib.main_root()) / 'local')
    sphere = local / 'reborn-0814' / 'bf' / 'third_party' / 'weathersphere'
    flags += ['-isystem', str(sphere / 'include'), '-isystem', str(sphere / 'crates' / 'weathersphere-ffi' / 'include')]
    ngx = nvidia() if os.name == 'nt' else None
    if ngx:
        flags += ['-fms-runtime-lib=dll']  # as NVIDIA's library has it
    objects = []
    for file in dict.fromkeys(files):
        obj = out / ('_'.join(file.relative_to(Path(source) / 'port').with_suffix('.o').parts))
        draw.compile_one(draw.clang(), file, obj, flags + (['-isystem', ngx[0]] if ngx and file.name == 'dlss.cpp' else []))
        objects.append(str(obj))
    exe = out / ('card_bench.exe' if os.name == 'nt' else 'card_bench')
    draw.link([draw.clang(), '-o', str(exe)] + objects +
              ([ngx[1], '-fms-runtime-lib=dll', '-luser32', '-ladvapi32'] if ngx else []) + (['-fuse-ld=lld', '-Wl,/debug'] if os.name == 'nt' else ['-ldl']))
    return exe


def program(a, name=None):
    name = name or a.name
    if a.no_build:
        return OUT / name / ('card_bench.exe' if os.name == 'nt' else 'card_bench')
    return build(a.source or ROOT, name)


def shader_list(a, folder):
    """The tape's draws name the game's shaders: a prepared set, or a copy of the program's own list of pipelines."""
    if a.list:
        return ['--list', a.list]
    return ['--set', a.set] if a.set else []


def started(command):
    """The bench with full power, and only while nobody plays here."""
    environment = {k: v for k, v in os.environ.items() if not k.startswith(('NXR_',))}
    quiet.wait()
    if 'microsoft' in platform.release().lower() and '/bf1943-' not in Path('/proc/self/cgroup').read_text():
        command = ['bash', str(ROOT / 'scripts' / 'r2d' / 'wsl_memory.sh'), '8'] + command  # the program itself insists on it
    result = full_power.run(command, env=environment, stdout=-1, stderr=-2, text=True)
    sys.stdout.write(result.stdout)
    if result.returncode:
        sys.exit('card_bench.py: the bench ended with %d' % result.returncode)
    return result.stdout


def measure(a, name, exe, screen, part=''):
    folder = OUT / name
    file = folder / ('%s_%s_%s%s.tsv' % (Path(a.tape).stem, screen, a.ratio, part))
    text = started([str(exe), a.tape, '--screen', screen, '--ratio', a.ratio, '--seconds', str(a.seconds), '--out',
                    str(file), '--frames', str(a.frames)] + ['--busy'] * a.busy + shader_list(a, folder) +
                   looks(a.looks.split(',')))
    file.with_suffix('.txt').write_text(text, encoding='utf-8')
    return file


# The parts of a frame, by the first rule that fits a piece: kinds of piece, stage of the frame, what it is.
PARTS = [
    ('occlusion', '', '', r'^ao GTAO'),
    ('light', '', '', r'^ao GI'),
    ('antialiasing', '', '', r'^aa '),
    ('shadow maps', '', '', r'^(clear )?depth (?!1280x720)\d+x\d+$|resolve depth (?!1280x720)'),
    ('resolves and copies', 'pc', '', r'^resolve|copy|blit|samples'),
    ('barriers, small copies', 'b', '', r''),
    ('ramp and enlarging', '', 'present', r''),
    ('small pictures before', '', 'before', r''),
    ('the world', '', 'view', r''),
    ('sky, water, smoke', '', 'view, late', r''),
    ('the HUD', '', 'after', r'colour 1280x720'),
    ('glow and tone', '', 'after', r''),
    ('the rest', '', '', r''),
]


def as_the_game(files):
    """Ends the program when one of these results was not drawn with the shaders of the game."""
    if os.environ.get('BF_BENCH_GENERAL') == '1':
        return
    for file in files:
        said = KNOWN.search(Path(file).read_text(encoding='utf-8'))
        if not said or float(said.group(1)) < 95.0:
            sys.exit('card_bench.py: nothing is compared. %s %s. --general or BF_BENCH_GENERAL=1 takes it all the same.' % (
                file, 'was drawn with general shaders, and the game does not draw like that' if said else
                'does not say with which shaders it was drawn (made before 25 Dec 2026)'))


def part_of(piece):
    for name, kinds, stage, what in PARTS:
        if (not kinds or piece['kind'] in kinds) and (not stage or piece['stage'] == stage) and re.search(what, piece['what']):
            return name


def read(file):
    lines = Path(file).read_text(encoding='utf-8').splitlines()
    head = lines[0].split('\t')
    out = []
    for line in lines[1:]:
        if line.startswith('#'):
            continue
        piece = dict(zip(head, line.split('\t')))
        for k in ('tenth', 'quarter', 'half'):
            piece[k] = float(piece[k])
        for k in ('frame', 'piece', 'width', 'height', 'draws', 'barriers', 'copies'):
            piece[k] = int(piece[k])
        out.append(piece)
    return out


def sums(files, by):
    """The milliseconds of a frame by part, for each look: {look: {part: ms}}. Several files of one build: the lower."""
    best = {}
    as_the_game(files)
    for file in files:
        frames, out = {}, {}
        for p in read(file):
            frames.setdefault(p['look'], set()).add(p['frame'])
            row = out.setdefault(p['look'], {})
            row[part_of(p)] = row.get(part_of(p), 0.0) + p[by]
        for look, row in out.items():
            row = {k: v / len(frames[look]) for k, v in row.items()}
            have = best.setdefault(look, row)
            for k, v in row.items():
                have[k] = min(have.get(k, v), v)
    return best


def table(a):
    names = a.names
    first = OUT / names[0]
    groups = sorted({re.sub(r'\.turn\d+$', '', f.stem) for f in first.glob('*.tsv')},
                    key=lambda n: (n.split('_')[0], int(re.search(r'_(\d+)x', n).group(1)), n))
    for group in groups:
        got = [sums(sorted((OUT / n).glob(group + '.tsv')) + sorted((OUT / n).glob(group + '.turn*.tsv')), a.by) for n in names]
        shown = [l for l in got[0] if not a.looks or l in a.looks.split(',')]
        print('\n%s, ms a frame, %s of the rounds' % (group, a.by))
        print('%-28s' % '' + ''.join('%*s' % (9 * len(names) + 1, l) for l in shown))
        rows = [p[0] for p in PARTS if any(p[0] in g.get(l, {}) for g in got for l in shown)]
        for row in rows + ['together']:
            text = '%-28s' % row
            for look in shown:
                text += ' '
                for g in got:
                    have = g.get(look, {})
                    v = sum(have.values()) if row == 'together' else have.get(row)
                    text += '%9s' % ('' if v is None else '%.3f' % v)
            print(text)
        for n in names:
            for f in sorted((OUT / n).glob(group + '*.txt')):
                clocks = re.findall(r'^(\S+) +ms a frame.*?; (\d+) MHz, memory (\d+) MHz', f.read_text(encoding='utf-8'), re.M)
                print('  %s: %s' % (f.relative_to(OUT), ', '.join('%s %s/%s MHz' % c for c in clocks)))


def pieces(a):
    for file in sorted((OUT / a.name).glob('*.tsv')):
        if (a.screen and '_%s_' % a.screen not in file.name) or (a.tape and not file.name.startswith(a.tape)):
            continue
        every = [p for p in read(file) if p['look'] == a.look]
        frame = a.frame or min((p['frame'] for p in every), default=0)
        print('\n%s, %s, frame %d: %.3f ms in %d pieces' % (
            file.stem, a.look, frame, sum(p[a.by] for p in every if p['frame'] == frame),
            sum(p['frame'] == frame for p in every)))
        for p in every:
            if p['frame'] == frame and p[a.by] >= a.least:
                print('%4d %s %-11s %7.4f  %-26s %-62s %5dx%-5d %4d draws %3d barriers %d copies' % (
                    p['piece'], p['kind'], p['stage'], p[a.by], part_of(p), p['what'][:62], p['width'], p['height'],
                    p['draws'], p['barriers'], p['copies']))


def pictures(a):
    exe = program(a)
    folder = OUT / 'pictures' / a.name
    if folder.exists():
        shutil.rmtree(folder)
    folder.mkdir(parents=True)
    screens = a.screens.split(',')
    for screen in screens:
        into = folder / ('%s_%s_%s' % (Path(a.tape).stem, screen, a.ratio))
        into.mkdir()
        started([str(exe), a.tape, '--screen', screen, '--ratio', a.ratio, '--pictures', str(into), '--loops',
                 str(a.loops), '--frames', str(a.frames)] + shader_list(a, folder) + looks(a.looks.split(',')))


def compare(a):
    """How many pictures of two sets are the same bit for bit, and how far apart the last frame's of each look are."""
    bench = module('draw_bench', RENDERER / 'draw' / 'tools' / 'bench.py')
    other = total = 0
    for one in sorted((OUT / 'pictures' / a.a).iterdir()):
        two = OUT / 'pictures' / a.b / one.name
        as_the_game(f / 'pictures.txt' for f in (one, two))
        left, right = [dict(l.split(': ', 1) for l in (f / 'pictures.txt').read_text().splitlines() if l[0] != '#')
                       for f in (one, two)]
        if left.keys() != right.keys():
            sys.exit('card_bench.py: %s: the two sets do not hold the same pictures' % one.name)
        total += len(left)
        for what in left:
            if left[what] == right[what]:
                continue
            other += 1
            files = [f / (what + '.raw') for f in (one, two)]
            if not all(f.exists() for f in files):
                continue
            import struct
            (p, top), (q, _) = [bench.channels(struct.unpack('<4I', f.read_bytes()[:16]), f.read_bytes()[16:]) for f in files]
            d = abs(p - q).max(axis=2)
            print('%s %s: %d of %d pixels differ, the most by %g of %g, mean %.5f; above 2%%: %d' % (
                one.name, what, int((d > 0).sum()), d.size, float(d.max()), top, float(d.mean()), int((d > top * 0.02).sum())))
    print('%d pictures, %d the same bit for bit' % (total, total - other))
    return 1 if other else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='what', required=True)
    for what in ('run', 'turns', 'pictures'):
        p = sub.add_parser(what)
        p.add_argument('tape')
        if what == 'turns':
            p.add_argument('names', nargs=2, help='two builds of run or pictures')
            p.add_argument('--rounds', type=int, default=3)
        else:
            p.add_argument('--name', default='now')
        p.add_argument('--source', help='another tree whose renderer is built')
        p.add_argument('--no-build', action='store_true')
        p.add_argument('--screens', default=SCREENS)
        p.add_argument('--looks', default=PRESETS)
        p.add_argument('--ratio', default='1.5', help="the window's size over the 3D view's, as the menu's upscaling has it")
        p.add_argument('--seconds', type=float, default=30)
        p.add_argument('--loops', type=int, default=4)
        p.add_argument('--busy', action='store_true', help='no rest between the frames, for a chip inside a processor')
        p.add_argument('--frames', type=int, default=1000, help='of the tape, from its first')
        p.add_argument('--set')
        p.add_argument('--list', help="a copy of the program's list of pipelines (a run adds to it)")
    p = sub.add_parser('table')
    p.add_argument('names', nargs='+')
    p.add_argument('--by', default='quarter', choices=('tenth', 'quarter', 'half'))
    p.add_argument('--looks')
    p.add_argument('--general', action='store_true', help='also results drawn with other shaders than the game has')
    p = sub.add_parser('pieces')
    p.add_argument('name')
    p.add_argument('--look', default='high')
    p.add_argument('--screen')
    p.add_argument('--tape')
    p.add_argument('--frame', type=int)
    p.add_argument('--least', type=float, default=0.0, help='only pieces of so many milliseconds')
    p.add_argument('--by', default='quarter', choices=('tenth', 'quarter', 'half'))
    p = sub.add_parser('compare')
    p.add_argument('a')
    p.add_argument('b')
    p.add_argument('--general', action='store_true', help='also pictures drawn with other shaders than the game has')
    p = sub.add_parser('build')
    p.add_argument('--name', default='now')
    p.add_argument('--source')
    a = parser.parse_args()
    if getattr(a, 'general', False):
        os.environ['BF_BENCH_GENERAL'] = '1'
    if a.what == 'build':
        print(build(a.source or ROOT, a.name))
    elif a.what == 'table':
        table(a)
    elif a.what == 'pieces':
        pieces(a)
    elif a.what == 'compare':
        return compare(a)
    elif a.what == 'pictures':
        pictures(a)
    elif a.what == 'turns':
        exes = [OUT / n / ('card_bench.exe' if os.name == 'nt' else 'card_bench') for n in a.names]
        for screen in a.screens.split(','):
            for turn in range(a.rounds):
                for name, exe in list(zip(a.names, exes))[::-1 if turn % 2 else 1]:
                    measure(a, name, exe, screen, '.turn%d' % turn)
        table(argparse.Namespace(names=a.names, by='quarter', looks=None))
    else:
        exe = program(a)
        for screen in a.screens.split(','):
            measure(a, a.name, exe, screen)
        table(argparse.Namespace(names=[a.name], by='quarter', looks=None))
    return 0


if __name__ == '__main__':
    sys.exit(main())
