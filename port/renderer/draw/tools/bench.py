"""The draw path alone on a tape of the game's calls: what it costs, and whether it still draws the same.

  python -I port/renderer/draw/tools/bench.py run TAPE [--seconds N] [--source FOLDER] [--name NAME] [...]
  python -I port/renderer/draw/tools/bench.py pictures TAPE --name before [--source FOLDER] [--loops N]
  python -I port/renderer/draw/tools/bench.py compare before after
  python -I port/renderer/draw/tools/bench.py show NAME

A tape is made by the program: BF_DRAW_TAPE=<file>,<first frame>,<frames> (../src/tape.h). It holds the game's memory:
keep it in local/, never in git. The bench is built with the program's own flags into build/bench/<name>. --source names
another tree (a worktree or a copy) whose port/renderer is built instead of this one, for the numbers before a change. It draws as the program does, with pixel shaders that know their textures, and its last line says
for how many draws that held. BF_RENDER_MATCH=0 draws with the general ones: a time of the card is then not the game's.
pictures reads back what every resolve of the tape's frames made, the shadow maps, the scene's colour and depth and each
step after them, and the front buffers, into build/bench/pictures/<name>. It fails when a frame has no picture of a
scene. compare says which pictures of two such sets are the same, bit for bit, and for the first frame how far apart the
others are, in levels of the format's channels. show writes the first frame's as small PNG files, to look at.
"""
import argparse
import os
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
OUT = ROOT / 'build' / 'bench'
sys.path.insert(0, str(HERE.parent / 'test'))
sys.path.append(str(HERE.parents[1] / 'backend' / 'test'))
import quiet  # noqa: E402
FLAGS = ['-O2', '-DNDEBUG', '-std=gnu++23', '-msse4.1', '-gline-tables-only', '-D_CRT_SECURE_NO_WARNINGS']


def build(source, name, window=False):
    import run as tests  # ../test/run.py: its compile with dependency files, and its list of sources
    renderer = Path(source) / 'port' / 'renderer'
    vulkan = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    out = OUT / name
    out.mkdir(parents=True, exist_ok=True)
    files = [renderer / 'backend' / n for n in tests.BACKEND]
    files += sorted((renderer / 'draw' / 'src').glob('*.cpp')) + sorted((renderer / 'resources' / 'src').glob('*.cpp'))
    # The shaders made in the program, as far as the tree has them.
    files += [renderer / n.relative_to(tests.ROOT / 'port' / 'renderer') for n in tests.shader_sources()]
    files = [f for f in files if f.exists()]
    files += [renderer / 'draw' / 'tools' / 'bench.cpp']
    flags = FLAGS
    if window:  # the frames shown as the program shows them (bench_window.h)
        present = renderer / 'features' / 'present' / 'src'
        files += [present / (n + '.cpp') for n in ('chain', 'passes', 'presenter', 'rules')]
        flags = FLAGS + ['-DBENCH_WINDOW']
    objects = []
    for file in files:
        obj = out / (file.parent.name + '_' + file.parent.parent.name + '_' + file.stem + '.o')
        tests.compile_one(tests.clang(), file, obj, flags + ['-I' + str(vulkan), '-I' + str(tests.shader_setup().xxhash())])
        objects.append(str(obj))
    exe = out / ('bench.exe' if os.name == 'nt' else 'bench')
    pdb = ['-fuse-ld=lld', '-Wl,/debug'] if os.name == 'nt' else ['-ldl']
    tests.link([tests.clang(), '-o', str(exe)] + objects + pdb)
    return exe


def picture_list(name):
    """The lines of a set's pictures.txt: what the picture is, then what it holds."""
    file = OUT / 'pictures' / name / 'pictures.txt'
    if not file.exists():
        sys.exit('bench.py: no pictures of ' + name)
    out = {}
    for line in file.read_text(encoding='utf-8').splitlines():
        what, holds = line.split(': ', 1)
        out[what] = holds
    return out


def raw_picture(name, what):
    file = OUT / 'pictures' / name / (what.split()[0] + '.raw')
    if not file.exists():
        return None
    data = file.read_bytes()
    return struct.unpack('<4I', data[:16]), data[16:]


# VkFormat: the type of a component and how many there are.
FORMATS = {9: ('u1', 1), 16: ('u1', 2), 37: ('u1', 4), 44: ('u1', 4), 70: ('<u2', 1), 76: ('<f2', 1), 77: ('<u2', 2),
           83: ('<f2', 2), 91: ('<u2', 4), 97: ('<f2', 4), 100: ('<f4', 1), 103: ('<f4', 2), 109: ('<f4', 4)}


def channels(head, data):
    """The components as numbers (alpha too), and the largest level: 1.0 for a format of floats."""
    import numpy
    width, height, texel, fmt = head
    if fmt in (58, 64):  # A2R10G10B10 and A2B10G10R10
        words = numpy.frombuffer(data, dtype='<u4').reshape(height, width)
        return numpy.stack([(words >> s) & 0x3FF for s in (0, 10, 20)], axis=2).astype(numpy.int64), 1023
    if fmt == 122:  # B10G11R11 as floats: the words' fields rise with their value
        words = numpy.frombuffer(data, dtype='<u4').reshape(height, width)
        return numpy.stack([words & 0x7FF, (words >> 11) & 0x7FF, (words >> 22) << 1], axis=2).astype(numpy.int64), 2047
    if fmt not in FORMATS:
        sys.exit('bench.py: no channels for format %d of %d bytes' % (fmt, texel))
    kind, count = FORMATS[fmt]
    values = numpy.frombuffer(data, dtype=kind).reshape(height, width, count)
    if 'f' in kind:
        return numpy.nan_to_num(values.astype(numpy.float64), nan=-1.0, posinf=1e9, neginf=-1e9), 1.0
    return values.astype(numpy.int64), 255 if kind == 'u1' else 65535


def compare(a, b):
    left, right = picture_list(a), picture_list(b)
    if not left or left.keys() != right.keys():
        sys.exit('bench.py: the two sets do not hold the same pictures')
    other = [what for what in left if left[what] != right[what]]
    colours = [int(h.split('colours ')[1].split()[0]) for h in left.values() if 'colours ' in h]
    print('%d pictures, %d the same bit for bit; %d of the first set hold 256 colours or more, %d one alone' %
          (len(left), len(left) - len(other), sum(c >= 256 for c in colours), sum(c < 2 for c in colours)))
    for what in other:
        x, y = raw_picture(a, what), raw_picture(b, what)
        if not x or not y or x[0] != y[0]:
            print('%s: %s, then %s' % (what, left[what], right[what]))
            continue
        (p, top), (q, _) = channels(*x), channels(*y)
        d = abs(p - q).max(axis=2)
        print('%s: %d of %d pixels differ, the most by %g of %g, mean %.5f; above 2%%: %d' %
              (what, int((d > 0).sum()), d.size, float(d.max()), top, float(d.mean()), int((d > top * 0.02).sum())))
    return len(other)


def show(name):
    """The first frame's pictures as PNG files, at most 1100 texels wide, each stretched over what it holds. The front
    buffers have the guest's order of components: red and blue look swapped."""
    import numpy
    from PIL import Image
    for what, holds in picture_list(name).items():
        picture = raw_picture(name, what)
        if not picture:
            continue
        values, top = channels(*picture)
        step = max(1, values.shape[1] // 960)
        small = values[::step, ::step, :3].astype(numpy.float64)
        if top == 1.0:
            low, high = numpy.percentile(small, 1), numpy.percentile(small, 99)
        else:
            low, high = 0, top
        small = numpy.clip((small - low) / max(high - low, 1e-9), 0, 1) * 255
        if small.shape[2] == 2:
            small = numpy.concatenate([small, small[:, :, :1] * 0], axis=2)
        image = small.astype(numpy.uint8)
        file = OUT / 'pictures' / name / (what.split()[0] + '.png')
        Image.fromarray(image[:, :, 0] if image.shape[2] == 1 else image).save(file)
        print('%s: %s, shown from %g to %g' % (file, holds, low, high))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='what', required=True)
    for what in ('run', 'pictures'):
        p = sub.add_parser(what)
        p.add_argument('tape')
        p.add_argument('--name', default='now')
        p.add_argument('--source', default=str(ROOT))
        p.add_argument('--set')
        p.add_argument('--scale', type=float)
        p.add_argument('--seconds', type=float, default=10)
        p.add_argument('--loops', type=int)
        p.add_argument('--list', help="a copy of Reborn's storage of pipelines, opened as the program does")
        p.add_argument('--ask', action='store_true', help='the draws of a frame ask ahead for their pipelines')
        p.add_argument('--dry', action='store_true', help="nothing for the GPU, for the processor's part alone")
        p.add_argument('--changes', action='store_true', help='each draw says what changed since the one before it')
        p.add_argument('--check', action='store_true', help='these promises are compared with the state')
        p.add_argument('--announced', action='store_true', help='the vertices that come with a draw are announced')
        p.add_argument('--calls', action='store_true', help="the driver's calls a frame and what each costs")
        p.add_argument('--binds', action='store_true', help='what changes from one pipeline of a frame to the next')
        p.add_argument('--cold', action='store_true', help='the first frame alone, with no texture loaded before it')
        p.add_argument('--load-workers', type=int, help='threads that read the textures')
        p.add_argument('--in-order', action='store_true', help='the copies of the vertices between the draws, not first')
        p.add_argument('--gpu', action='store_true', help="the graphics card's time a frame, both ways by turns")
        p.add_argument('--passes', type=int, help="the graphics card's time of each render pass of this frame")
        p.add_argument('--draws', type=int, help='with --passes: also of each draw of this pass of the frame')
        p.add_argument('--shaders', help="with --draws: a folder in build/ for the dearest draws' shaders (SPIR-V)")
        p.add_argument('--submits', help="A,B: a submit after A draws, or up to B while the card is busy, not the tape's")
        p.add_argument('--places', action='store_true', help="what we hold in the card's memory, and where it lies")
        p.add_argument('--every', action='store_true', help='with --places: every block of memory')
        p.add_argument('--window', help='WxH: the frames are shown in a window, as the program shows them')
        p.add_argument('--hidden', action='store_true', help='with --window: it is never on the screen')
        p.add_argument('--images', type=int, help='with --window: so many images in its swap chain (3)')
        p.add_argument('--show-when', type=int, default=0, help='with --window: when a picture goes to the driver, 0 to 3')
        p.add_argument('--vsync', action='store_true', help='with --window')
        p.add_argument('--seen', action='store_true', help='with --window: when each picture is on the screen')
        p.add_argument('--ways', default='', help='with --window: such numbers of --show-when take turns, for example 0321 (4 to 7: the old word for a free image)')
        p.add_argument('--anisotropy', type=int, help="the filter the setting forces, 0 to 5 (-1: the game's own)")
        p.add_argument('--replace', action='store_true', help="other pictures in place of many of the game's textures")
        p.add_argument('--keep', help='pictures: WxH, the resolves of this size as raw files in every frame')
        p.add_argument('--no-build', action='store_true')
    p = sub.add_parser('compare')
    p.add_argument('a')
    p.add_argument('b')
    p = sub.add_parser('show')
    p.add_argument('name')
    a = parser.parse_args()
    if a.what == 'compare':
        return 1 if compare(a.a, a.b) else 0
    if a.what == 'show':
        show(a.name)
        return 0
    exe = OUT / a.name / ('bench.exe' if os.name == 'nt' else 'bench') if a.no_build else build(a.source, a.name, bool(a.window))
    command = [str(exe), a.tape, '--seconds', str(a.seconds)]
    command += ['--set', a.set] if a.set else []
    command += ['--scale', str(a.scale)] if a.scale else []
    command += ['--loops', str(a.loops)] if a.loops else []
    command += ['--list', a.list] if a.list else []
    command += ['--ask'] if a.ask else []
    command += ['--dry'] if a.dry else []
    command += ['--changes'] if a.changes else []
    command += ['--check'] if a.check else []
    command += ['--announced'] if a.announced else []
    command += ['--calls'] if a.calls else []
    command += ['--binds'] if a.binds else []
    command += ['--cold'] if a.cold else []
    command += ['--load-workers', str(a.load_workers)] if a.load_workers else []
    command += ['--in-order'] if a.in_order else []
    command += ['--gpu'] if a.gpu else []
    command += ['--passes', str(a.passes)] if a.passes is not None else []
    command += ['--draws', str(a.draws)] if a.draws is not None else []
    if a.shaders:
        Path(a.shaders).mkdir(parents=True, exist_ok=True)
        command += ['--shaders', a.shaders]
    command += ['--submits', a.submits] if a.submits else []
    command += ['--places'] if a.places else []
    command += ['--every'] if a.every else []
    command += ['--window', a.window] if a.window else []
    command += ['--hidden'] if a.hidden else []
    command += ['--images', str(a.images)] if a.images else []
    command += ['--show-when', str(a.show_when)] if a.show_when else []
    command += ['--vsync'] if a.vsync else []
    command += ['--ways', a.ways] if a.ways else []
    command += ['--seen'] if a.seen else []
    command += ['--anisotropy', str(a.anisotropy)] if a.anisotropy is not None else []
    command += ['--replace'] if a.replace else []
    if a.what == 'pictures':
        folder = OUT / 'pictures' / a.name
        folder.mkdir(parents=True, exist_ok=True)
        command += ['--pictures', str(folder)]
        command += ['--keep', a.keep] if a.keep else []
    return quiet.run(command).returncode


if __name__ == '__main__':
    sys.exit(main())
