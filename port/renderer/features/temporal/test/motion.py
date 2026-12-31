"""How sharp a temporal upscaler's picture is in motion, frame by frame, against the same frames drawn whole (docs/r2d/temporal.md).

  python -I port/renderer/features/temporal/test/motion.py TAPE --list FILE.pipelines --ways dlss_balanced,fsr_quality
         [--screen 3840x2160] [--skip 20] [--frames N] [--env NAME=VALUE ...] [--keep FOLDER] [--at 40,60] [--box x,y,w,h]

TAPE is a recording of the game's calls over one motion (BF_DRAW_TAPE with BF_DRAW_TAPE_SMALL=1, port/renderer/draw/src/tape.h),
so each way draws the very same frames. ../../bench/card_bench.py builds the program (its folder: --bench). The frames to hold
them against are drawn at twice the screen's size without an upscaler, and four of their pixels become one.

A way is a word of BF_TEMPORAL, with settings behind it: dlss_balanced@BF_TEMPORAL_MASK=0. "whole" is the screen's own size
without an upscaler and without smoothing, "fsr1" the view at 1 / 1.5 enlarged by AMD FSR 1.

For each frame and way:

  near    how near it is to the whole picture, in dB
  sharp   the energy of its finest lines (the difference to the mean of 3 x 3 pixels) as a part of the whole picture's. 1: as
          sharp. Taken in squares of 60 pixels, the middle one of those that have fine lines in the whole picture
  away    how far the picture lies from its place, in pixels of the screen: the middle one of the squares of 240 pixels, and
          what a tenth of them are beyond. An upscaler that is told a wrong way of what moves drags its picture behind

The lines at the end: the middle, the worst twentieth, and the frames that fall off from their neighbours. --keep writes the
pictures of the frames --at as PNG, and all numbers.
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[5]
GREY = np.array([77, 150, 29], np.uint16)  # of red, green and blue, in 256


def blur(p):
    """The mean of 3 x 3 pixels, without the edge."""
    s = p[:-2] + p[1:-1] + p[2:]
    return (s[:, :-2] + s[:, 1:-1] + s[:, 2:]) / 9.0


def fine(grey):
    """The energy of the finest lines in each square of 60 pixels."""
    d = grey[1:-1, 1:-1] - blur(grey)
    d *= d
    h, w = d.shape[0] // 60, d.shape[1] // 60
    return d[:h * 60, :w * 60].reshape(h, 60, w, 60).mean(axis=(1, 3))


def places(grey, held):
    """How far each square of 240 pixels lies from its place in the whole picture, in pixels: to the right, down."""
    right, down = (held[1:-1, 2:] - held[1:-1, :-2]) / 2, (held[2:, 1:-1] - held[:-2, 1:-1]) / 2
    apart = (grey - held)[1:-1, 1:-1]
    known = np.abs(apart) < 40
    h, w = apart.shape[0] // 240, apart.shape[1] // 240

    def sums(p):
        return (p * known)[:h * 240, :w * 240].reshape(h, 240, w, 240).sum(axis=(1, 3))
    xx, xy, yy, xd, yd = sums(right * right), sums(right * down), sums(down * down), sums(right * apart), sums(down * apart)
    of = xx * yy - xy * xy
    good = (of > 0.02 * xx * yy) & (np.minimum(xx, yy) > 240 * 240 * 4)
    of = np.where(good, of, 1.0)
    return np.stack([-(yy * xd - xy * yd) / of, -(xx * yd - xy * xd) / of], axis=2)[good]


def frames(a, way, whole=False):
    """The pictures of one way, one after the other, as they come out of the bench."""
    word, *more = way.split('@')
    environment = {k: v for k, v in os.environ.items() if not k.startswith('BF_TEMPORAL')}
    environment['BF_TEMPORAL_LIBRARIES'] = str(a.libraries)
    settings = []
    for one in list(a.env) + more:
        if one.startswith('native_'):
            settings.append(one)
        else:
            environment.__setitem__(*one.split('=', 1))
    w, h = a.size
    sys.path[:0] = [str(ROOT / 'port' / 'renderer' / 'features' / 'bench')]
    import card_bench
    look = card_bench.looks([a.look])
    command = [str(a.bench / 'card_bench.exe'), a.tape, '--film', '--loops', str(a.loops), '--list', a.list]
    if whole:
        command += ['--screen', '%dx%d' % (2 * w, 2 * h), '--ratio', '1', '--shrink', '2']
    elif word == 'whole':
        command += ['--screen', '%dx%d' % (w, h), '--ratio', '1']
    elif word == 'fsr1':
        command += ['--screen', '%dx%d' % (w, h), '--ratio', '1.5']
    else:
        steps = {'native': 1.0, 'quality': 1.5, 'balanced': 1.7, 'performance': 2.0}
        environment['BF_TEMPORAL'] = word
        environment['BF_TEMPORAL_LOG'] = str(a.keep / (way.replace('=', '-').replace('@', '+') + '.tsv'))
        command += ['--screen', '%dx%d' % (w, h), '--upscaled', str(1.0 if word == 'dlaa' else steps[word.split('_')[1]])]
    if a.frames:
        command += ['--frames', str(a.frames)]
    look[1] = ','.join([look[1]] + settings)
    said = open(a.keep / ('%s.log' % way.replace('=', '-').replace('@', '+')), 'wb')
    program = subprocess.Popen(command + look, env=environment, stdout=subprocess.PIPE, stderr=said)
    while True:
        data = bytearray()
        while len(data) < w * h * 4:
            part = program.stdout.read(w * h * 4 - len(data))
            if not part:
                if program.wait():
                    sys.exit('motion.py: the bench ended with %d, see %s' % (program.returncode, said.name))
                return
            data += part
        yield np.frombuffer(data, np.uint8).reshape(h, w, 4)[:, :, :3]


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('tape')
    p.add_argument('--list', required=True)
    p.add_argument('--ways', required=True)
    p.add_argument('--screen', default='3840x2160')
    p.add_argument('--skip', type=int, default=20, help='frames in which the history fills')
    p.add_argument('--frames', type=int, default=0)
    p.add_argument('--loops', type=int, default=3, help='times through the tape; the last one counts')
    p.add_argument('--look', default='ultra')
    p.add_argument('--env', action='append', default=[])
    p.add_argument('--keep', type=Path, default=ROOT / 'build' / 'bench' / 'motion')
    p.add_argument('--at', default='')
    p.add_argument('--box', default='')
    p.add_argument('--bench', type=Path, default=ROOT / 'build' / 'bench' / 'card' / 'film')
    p.add_argument('--libraries', type=Path, default=ROOT.parents[1] / 'local' / 'r2d' / 'vendor' / 'upscalers')
    a = p.parse_args()
    a.size = tuple(int(x) for x in a.screen.split('x'))
    a.keep.mkdir(parents=True, exist_ok=True)
    at = [int(x) for x in a.at.split(',') if x]
    box = [int(x) for x in a.box.split(',')] if a.box else [0, 0, *a.size]

    def seen(i, picture, name):
        if i in at:
            from PIL import Image
            x, y, w, h = box
            Image.fromarray(picture[y:y + h, x:x + w]).save(a.keep / ('%03d-%s.png' % (i, name)), compress_level=1)
        return ((picture.astype(np.uint16) * GREY).sum(axis=2, dtype=np.uint16) >> 8).astype(np.uint8)

    held = [seen(i, f, 'held') for i, f in enumerate(frames(a, 'held', True))]
    lines = [fine(g.astype(np.float32)) for g in held]
    print('%d frames' % len(held), flush=True)
    rows = {}
    for way in a.ways.split(','):
        name = way.replace('=', '-').replace('@', '+')
        out = []
        for i, f in enumerate(frames(a, way)):
            grey = seen(i, f, name).astype(np.float32)
            apart = grey - held[i]
            has = lines[i] > 4.0
            part = np.sqrt(fine(grey) / np.maximum(lines[i], 1e-3))[has]
            out.append((10 * np.log10(255.0 ** 2 / max(1e-6, float((apart * apart).mean()))),
                        float(np.median(part)), float(np.percentile(part, 10)),
                        *np.percentile(np.hypot(*places(grey, held[i].astype(np.float32)).T), [50, 90])))
        rows[way] = np.array(out)
        np.save(a.keep / (name + '.npy'), rows[way])
        r = rows[way][a.skip:]
        print('%-44s near %.2f dB (worst twentieth %.2f)  sharp %.3f (worst twentieth %.3f), its dullest tenth %.3f  away %.2f px, a tenth %.2f' % (
            way, np.median(r[:, 0]), np.percentile(r[:, 0], 5), np.median(r[:, 1]), np.percentile(r[:, 1], 5),
            np.median(r[:, 2]), np.median(r[:, 3]), np.median(r[:, 4])), flush=True)
        around = np.array([np.median(r[max(0, i - 4):i + 5, 1]) for i in range(len(r))])
        off = np.where(r[:, 1] < 0.93 * around)[0]
        if len(off):
            print('    falls off at', ', '.join('%d (%.2f, around %.2f)' % (i + a.skip, r[i, 1], around[i]) for i in off[:12]))


main()
