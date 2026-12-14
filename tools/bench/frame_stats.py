"""The pictures of several runs side by side in numbers: RADV (the ROG Ally), llvmpipe (Mesa's reference Vulkan on the
CPU) and NVIDIA, from NXR_FRAME_DUMP's <n>.bgra files (tools/linux/ally/render_check.sh, winlike runs).

    python -I tools/bench/frame_stats.py <name>=<dump dir> [<name>=<dump dir> ...] [--sheet out.png]

The views of two matches are never the same frame for frame (bots, spawns, the frame rate), so whole runs are compared:
per band of the picture (the top fifth: sky; the middle; the bottom fifth: ground and the first person gun) the mean
of each channel, the share of near black (every channel under 18, band_scan.py's) and of near white (every channel over
240) pixels, averaged over the run's frames. Drivers that draw the same thing agree within a few units; a channel or a
share far off on one of them is a picture difference to look at (the sheet: the run's frames at its quarter points, one
row a run). No numpy: a channel's mean from a byte histogram (bytes.count is C speed). Prints a table.
"""
import os
import struct
import sys

BANDS = (('top', 0.0, 0.2), ('middle', 0.4, 0.6), ('bottom', 0.8, 1.0))
DARK = bytes(1 if v < 18 else 0 for v in range(256))
LIGHT = bytes(1 if v > 240 else 0 for v in range(256))


def frames(d):
    return sorted((n for n in os.listdir(d) if n.endswith('.bgra')), key=lambda n: int(n[:-5]))


def band_stats(data, w, y0, y1):
    part = data[y0 * w * 4:y1 * w * 4]
    n = len(part) // 4
    if not n:
        return None
    out = []
    for c in (2, 1, 0):  # R, G, B
        ch = part[c::4]
        out.append(sum(v * ch.count(bytes((v,))) for v in range(256) if v) / n)
    b, g, r = (part[c::4] for c in (0, 1, 2))
    dark = (int.from_bytes(b.translate(DARK), 'little') & int.from_bytes(g.translate(DARK), 'little') &
            int.from_bytes(r.translate(DARK), 'little')).bit_count() / n
    light = (int.from_bytes(b.translate(LIGHT), 'little') & int.from_bytes(g.translate(LIGHT), 'little') &
             int.from_bytes(r.translate(LIGHT), 'little')).bit_count() / n
    return out + [dark, light]


def run_stats(d, most=120):
    names = frames(d)
    if len(names) > most:  # evenly spread
        names = [names[int(i * len(names) / most)] for i in range(most)]
    sums = {b[0]: [0.0] * 5 for b in BANDS}
    used = 0
    size = None
    for n in names:
        with open(os.path.join(d, n), 'rb') as f:
            w, h = struct.unpack('<II', f.read(8))
            data = f.read(w * h * 4)
        if len(data) < w * h * 4:
            continue
        size = (w, h)
        used += 1
        for name, a, b in BANDS:
            s = band_stats(data, w, int(h * a), int(h * b))
            for i, v in enumerate(s):
                sums[name][i] += v
    return used, size, {k: [v / max(used, 1) for v in s] for k, s in sums.items()}, names


def sheet(runs, out):
    from PIL import Image
    tw, th = 320, 180
    img = Image.new('RGB', (tw * 4, th * len(runs)))
    for row, (name, d, names) in enumerate(runs):
        for col in range(4):
            if not names:
                break
            n = names[min(len(names) - 1, int((col + 0.5) * len(names) / 4))]
            with open(os.path.join(d, n), 'rb') as f:
                w, h = struct.unpack('<II', f.read(8))
                im = Image.frombytes('RGBA', (w, h), f.read(w * h * 4), 'raw', 'BGRA').convert('RGB')
            img.paste(im.resize((tw, th)), (col * tw, row * th))
    img.save(out)
    print('sheet', out, '(rows: %s)' % ', '.join(r[0] for r in runs))


def main():
    a = sys.argv[1:]
    out = None
    if '--sheet' in a:
        i = a.index('--sheet')
        out = a[i + 1]
        del a[i:i + 2]
    runs = []
    print('%-12s %6s %-9s %-7s %6s %6s %6s %7s %7s' % ('run', 'frames', 'size', 'band', 'R', 'G', 'B', 'black%', 'white%'))
    for spec in a:
        name, d = spec.split('=', 1)
        used, size, st, names = run_stats(d)
        runs.append((name, d, names))
        for band, s in st.items():
            print('%-12s %6d %-9s %-7s %6.1f %6.1f %6.1f %7.2f %7.2f' % (
                name, used, '%dx%d' % size if size else '-', band, s[0], s[1], s[2], s[3] * 100, s[4] * 100))
    if out:
        sheet(runs, out)


if __name__ == '__main__':
    main()
