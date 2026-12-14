"""The ROG Ally's rendering check (RELEASES.md item 10, tools/linux/ally/render_check.sh): find frames with the black
band (dark screen-aligned slabs over sky and far sea, horizon-0486) in NXR_FRAME_DUMP's <n>.bgra files.
No numpy (the Ally has none): each channel's bytes mapped to 1 (dark, under DARK) or 0, the three ANDed as big
integers, the dark pixels counted with bit_count.

  python3 -I band_scan.py <dump dir> [--top FRACTION of the height scanned, default 0.55] [--min SHARE, default 0.04]
                          [--sheet out.png]   (PIL: the flagged frames side by side, at most 24)
Prints one line per flagged frame (its number, the dark share of the top part) and a summary line.
"""
import os
import struct
import sys

DARK = 18


def args():
    a = sys.argv[1:]
    d = a[0]
    top, least, sheet = 0.55, 0.04, None
    i = 1
    while i < len(a):
        if a[i] == '--top':
            top = float(a[i + 1]); i += 2
        elif a[i] == '--min':
            least = float(a[i + 1]); i += 2
        elif a[i] == '--sheet':
            sheet = a[i + 1]; i += 2
        else:
            sys.exit('? ' + a[i])
    return d, top, least, sheet


TABLE = bytes(1 if v < DARK else 0 for v in range(256))


def dark_share(path, top):
    with open(path, 'rb') as f:
        w, h = struct.unpack('<II', f.read(8))
        rows = max(1, int(h * top))
        data = f.read(w * rows * 4)
    if len(data) < w * rows * 4:
        return None, w, h
    b = data[0::4].translate(TABLE)
    g = data[1::4].translate(TABLE)
    r = data[2::4].translate(TABLE)
    both = int.from_bytes(b, 'little') & int.from_bytes(g, 'little') & int.from_bytes(r, 'little')
    return both.bit_count() / (w * rows), w, h


def main():
    d, top, least, sheet = args()
    names = sorted((n for n in os.listdir(d) if n.endswith('.bgra')), key=lambda n: int(n[:-5]))
    flagged = []
    shares = []
    for n in names:
        s, w, h = dark_share(os.path.join(d, n), top)
        if s is None:
            continue
        shares.append(s)
        if s >= least:
            flagged.append((int(n[:-5]), s))
            print(f'band? frame {n[:-5]}: {s * 100:.1f}% of the top {top * 100:.0f}% dark')
    med = sorted(shares)[len(shares) // 2] if shares else 0
    print(f'SUMMARY {d}: {len(flagged)} of {len(shares)} frames flagged (dark share >= {least * 100:.0f}%); '
          f'median dark share {med * 100:.2f}%')
    if sheet and flagged:
        from PIL import Image
        pick = sorted(flagged, key=lambda x: -x[1])[:24]
        imgs = []
        for k, _ in sorted(pick):
            with open(os.path.join(d, f'{k}.bgra'), 'rb') as f:
                w, h = struct.unpack('<II', f.read(8))
                im = Image.frombytes('RGBA', (w, h), f.read(w * h * 4), 'raw', 'BGRA').convert('RGB')
            imgs.append(im.resize((320, int(h * 320 / w))))
        cols = 6
        rows = (len(imgs) + cols - 1) // cols
        th = imgs[0].size[1]
        out = Image.new('RGB', (320 * cols, th * rows), 'white')
        for i, im in enumerate(imgs):
            out.paste(im, ((i % cols) * 320, (i // cols) * th))
        out.save(sheet)
        print('sheet', sheet)


if __name__ == '__main__':
    main()
