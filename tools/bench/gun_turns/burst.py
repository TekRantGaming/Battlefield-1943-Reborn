"""Frame bursts (NXR_FRAME_DUMP <n>.bgra): contact sheet and the gun's shift on screen frame to frame.

  python -I burst.py sheet <dir> <out.png> [first] [count] [cols]
  python -I burst.py track <dir> [x0 y0 x1 y1 as fractions, default the lower right 0.45 0.55 1 1] [--out track.png]

track: for each pair of frames, phase correlation of the gun's region; the peak within 40 px of no shift is the gun
(the world behind moves by the view's turn). Prints per frame dx dy (pixels of the dump) and the world's shift (the
strongest peak anywhere), then the share of frames the gun moved over 1 / 3 px and how often it went back.
"""
import os
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw


def frames(d):
    names = sorted((n for n in os.listdir(d) if n.endswith('.bgra')), key=lambda n: int(n[:-5]))
    return [os.path.join(d, n) for n in names]


def load(path):
    with open(path, 'rb') as f:
        w, h = struct.unpack('<II', f.read(8))
        a = np.frombuffer(f.read(), dtype=np.uint8).reshape(h, w, 4)
    return a[:, :, 2::-1]


def sheet(d, out, first=0, count=32, cols=8):
    files = frames(d)[first:first + count]
    imgs = [Image.fromarray(np.ascontiguousarray(load(f))) for f in files]
    w, h = imgs[0].size
    tw = 400
    th = int(h * tw / w)
    rows = (len(imgs) + cols - 1) // cols
    s = Image.new('RGB', (tw * cols, (th + 14) * rows), 'white')
    dr = ImageDraw.Draw(s)
    for i, im in enumerate(imgs):
        x, y = (i % cols) * tw, (i // cols) * (th + 14)
        s.paste(im.resize((tw, th)), (x, y + 14))
        dr.text((x + 3, y + 1), f'frame {first + i}', fill='black')
        # a fixed cross at the same screen point in every frame: the gun should keep its place against it
        cx, cy = x + int(tw * 0.75), y + 14 + int(th * 0.80)
        dr.line([(cx - 6, cy), (cx + 6, cy)], fill=(255, 0, 0))
        dr.line([(cx, cy - 6), (cx, cy + 6)], fill=(255, 0, 0))
    s.save(out)
    print(out, len(imgs), 'frames', w, 'x', h)


def gray(a):
    return a.astype(np.float32) @ np.array([0.299, 0.587, 0.114], np.float32)


def corr(a, b):
    wy = np.hanning(a.shape[0])[:, None]
    wx = np.hanning(a.shape[1])[None, :]
    A = np.fft.fft2((a - a.mean()) * wy * wx)
    B = np.fft.fft2((b - b.mean()) * wy * wx)
    R = A.conj() * B
    R /= np.abs(R) + 1e-6
    return np.real(np.fft.ifft2(R))


def peak(r, near=None):
    h, w = r.shape
    rr = np.fft.fftshift(r)
    cy, cx = h // 2, w // 2
    if near is not None:
        m = np.full_like(rr, -1e9)
        m[cy - near:cy + near + 1, cx - near:cx + near + 1] = rr[cy - near:cy + near + 1, cx - near:cx + near + 1]
        rr = m
    y, x = np.unravel_index(np.argmax(rr), rr.shape)
    # sub-pixel: parabola on each axis
    def sub(c, l, r_):
        d = l - 2 * c + r_
        return 0.0 if d == 0 else 0.5 * (l - r_) / d
    fy = sub(rr[y, x], rr[y - 1, x], rr[(y + 1) % h, x]) if 0 < y < h - 1 else 0
    fx = sub(rr[y, x], rr[y, x - 1], rr[y, (x + 1) % w]) if 0 < x < w - 1 else 0
    return x - cx + fx, y - cy + fy, rr[y, x]


def track(d, box, out=None):
    files = frames(d)
    imgs = [gray(load(f)) for f in files]
    h, w = imgs[0].shape
    x0, y0, x1, y1 = int(box[0] * w), int(box[1] * h), int(box[2] * w), int(box[3] * h)
    res = []
    for i in range(1, len(imgs)):
        a, b = imgs[i - 1][y0:y1, x0:x1], imgs[i][y0:y1, x0:x1]
        r = corr(a, b)
        gx, gy, gp = peak(r, 40)
        wx, wy, wp = peak(corr(imgs[i - 1], imgs[i]))
        res.append((i, gx, gy, gp, wx, wy))
        print(f'{i:4d} gun {gx:+7.2f} {gy:+7.2f} (peak {gp:.3f})  world {wx:+7.1f} {wy:+7.1f}')
    g = np.array([(r[1], r[2]) for r in res])
    mag = np.hypot(g[:, 0], g[:, 1])
    back = sum(1 for i in range(1, len(g)) if abs(g[i, 0]) > 1 and abs(g[i - 1, 0]) > 1 and g[i, 0] * g[i - 1, 0] < 0)
    print(f'frames {len(g)}: gun moved over 1 px in {100 * np.mean(mag > 1):.1f}%, over 3 px in {100 * np.mean(mag > 3):.1f}%,'
          f' max {mag.max():.1f} px, back and forth {100 * back / len(g):.1f}%; world moved over 10 px in '
          f'{100 * np.mean(np.abs([r[4] for r in res]) > 10):.1f}%')
    if out:
        W, H = 1400, 300
        im = Image.new('RGB', (W, H), 'white')
        dr = ImageDraw.Draw(im)
        n = len(res)
        cum = np.cumsum(g[:, 0])
        lim = max(5.0, np.abs(cum).max() * 1.1, max(abs(r[4]) for r in res) / 10 * 1.05)
        px = lambda i: 50 + i / n * (W - 70)
        py = lambda v: H / 2 - v / lim * (H / 2 - 30)
        dr.line([(50, py(0)), (W - 20, py(0))], fill=(200, 200, 200))
        dr.line([(px(i), py(r[4] / 10)) for i, r in enumerate(res)], fill=(150, 150, 150))
        dr.line([(px(i), py(c)) for i, c in enumerate(cum)], fill=(20, 90, 210), width=2)
        dr.text((5, 5), f'{os.path.basename(d.rstrip(os.sep))}: gun place on screen, x px from frame 1 (blue); world shift per frame / 10 (grey); +-{lim:.0f}', fill='black')
        im.save(out)
        print(out)


if __name__ == '__main__':
    if sys.argv[1] == 'sheet':
        a = sys.argv[2:]
        sheet(a[0], a[1], *(int(x) for x in a[2:5]))
    else:
        args = [x for x in sys.argv[3:] if not x.startswith('--')]
        out = sys.argv[sys.argv.index('--out') + 1] if '--out' in sys.argv else None
        if out in args:
            args.remove(out)
        box = [float(x) for x in args] if args else [0.45, 0.55, 1.0, 1.0]
        track(sys.argv[2], box, out)
