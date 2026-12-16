# Sand drawing concepts for the Leotseil Easter egg (Wake Island, spot 1).
# Each design is centrelines (single strokes, like a finger or a stick), turned into grooves in sand: a rounded
# trough with the pushed-aside sand as low ridges, lit by a low sun. No colour: sand only.
import math, sys
import numpy as np, cv2
from PIL import Image, ImageDraw, ImageFont

W, H = 1600, 1000           # 1 px = 0.5 cm: 8 m x 5 m of beach
rng = np.random.default_rng(1943)
OUT = sys.argv[1] if len(sys.argv) > 1 else '.'


def smooth_noise(shape, scale, seed):
    r = np.random.default_rng(seed)
    small = r.standard_normal((max(2, shape[0] // scale + 3), max(2, shape[1] // scale + 3))).astype(np.float32)
    big = cv2.resize(small, (shape[1] + 3 * scale, shape[0] + 3 * scale), interpolation=cv2.INTER_CUBIC)
    return big[scale:scale + shape[0], scale:scale + shape[1]]


def wobble(img, amp=4.0, scale=120, seed=7):
    """A hand's unsteadiness: a smooth displacement of the whole drawing (a slow sway and a small tremor)."""
    dx = smooth_noise(img.shape, scale, seed) * amp * 1.6 + smooth_noise(img.shape, 30, seed + 5) * 1.6
    dy = smooth_noise(img.shape, scale, seed + 1) * amp * 1.6 + smooth_noise(img.shape, 30, seed + 6) * 1.6
    yy, xx = np.mgrid[0:img.shape[0], 0:img.shape[1]].astype(np.float32)
    return cv2.remap(img, xx + dx, yy + dy, cv2.INTER_LINEAR)


def sand_height():
    h = smooth_noise((H, W), 220, 11) * 1.0 + smooth_noise((H, W), 60, 12) * 0.4 + smooth_noise((H, W), 8, 14) * 0.35
    # wind ripples, faint
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    h += 0.35 * np.sin((xx * 0.6 + yy) / 26.0 + smooth_noise((H, W), 300, 13) * 3)
    h += rng.standard_normal((H, W)).astype(np.float32) * 0.55   # grains
    return cv2.GaussianBlur(h, (0, 0), 0.8)


def grooves(centre, radius=7.5, depth=6.0, ridge=2.6):
    """centre: uint8 image, 255 on the stroke centrelines. Height change of the drawn sand."""
    mask = (centre > 96).astype(np.uint8)
    d = cv2.distanceTransform(1 - mask, cv2.DIST_L2, 5).astype(np.float32)
    d = np.clip(d + smooth_noise((H, W), 5, 22) * 1.3 + smooth_noise((H, W), 25, 23) * 1.0, 0, None)  # ragged edges
    # the depth varies a little along the stroke (pressure)
    press = 0.8 + 0.25 * smooth_noise((H, W), 90, 21)
    t = np.clip(d / radius, 0, None)
    trough = np.where(t < 1, (1 - t * t), 0) * depth * press
    rim = np.exp(-((t - 1.25) / 0.35) ** 2) * ridge * press
    # crumbs of sand thrown beside the strokes
    crumbs = (rng.random((H, W)) < 0.03) & (t > 0.9) & (t < 2.6)
    rim = rim * (0.6 + 0.5 * np.abs(smooth_noise((H, W), 12, 24))) + cv2.GaussianBlur(crumbs.astype(np.float32), (0, 0), 1.0) * 7
    return -trough + rim, t


def shade(h, t):
    gy, gx = np.gradient(h)
    n = np.dstack([-gx, -gy, np.full_like(h, 2.2)])
    n /= np.linalg.norm(n, axis=2, keepdims=True)
    L = np.array([-0.62, -0.50, 0.60]); L /= np.linalg.norm(L)
    lit = np.clip((n * L).sum(2), 0, 1)
    base = np.array([214, 196, 156], np.float32) / 255     # dry sand
    damp = np.array([176, 155, 117], np.float32) / 255     # the darker sand turned up inside a groove
    inside = np.clip(1.15 - t, 0, 1)[..., None] * 0.55
    col = base * (1 - inside) + damp * inside
    mottle = (1 + 0.025 * smooth_noise((H, W), 160, 31))[..., None]
    img = col * mottle * (0.42 + 0.78 * lit[..., None])
    img += (rng.standard_normal((H, W, 1)) * 0.03).astype(np.float32)
    return (np.clip(img, 0, 1) * 255).astype(np.uint8)


# ---- strokes ------------------------------------------------------------------------------------------------
def poly(img, pts, closed=False, th=3):
    p = np.array(pts, np.float32)
    cv2.polylines(img, [np.round(p * 8).astype(np.int32)], closed, 255, th, cv2.LINE_AA, shift=3)


def rounded_plus(cx, cy, arm, half, r):
    """The d-pad's outline: a plus whose arms are `half` wide each side and reach `arm` from the centre."""
    pts = []
    def arc(px, py, a0, a1):
        for k in range(9):
            a = math.radians(a0 + (a1 - a0) * k / 8)
            pts.append((px + r * math.cos(a), py + r * math.sin(a)))
    # clockwise from the top arm's top left
    arc(cx - half + r, cy - arm + r, 180, 270); arc(cx + half - r, cy - arm + r, 270, 360)
    pts.append((cx + half, cy - half))
    arc(cx + arm - r, cy - half + r, 270, 360); arc(cx + arm - r, cy + half - r, 0, 90)
    pts.append((cx + half, cy + half))
    arc(cx + half - r, cy + arm - r, 0, 90); arc(cx - half + r, cy + arm - r, 90, 180)
    pts.append((cx - half, cy + half))
    arc(cx - arm + r, cy + half - r, 90, 180); arc(cx - arm + r, cy - half + r, 180, 270)
    pts.append((cx - half, cy - half))
    return pts


def logo(img, cx, cy, s):
    """Leotseil's mark: the d-pad, three arrows and the L in the top arm."""
    arm, half = 1.0 * s, 0.36 * s
    poly(img, rounded_plus(cx, cy, arm, half, 0.12 * s), closed=True)
    tri = 0.17 * s
    m = 0.66 * s   # arrows' centres from the middle
    poly(img, [(cx - m - tri * 0.8, cy), (cx - m + tri * 0.6, cy - tri), (cx - m + tri * 0.6, cy + tri)], True)
    poly(img, [(cx + m + tri * 0.8, cy), (cx + m - tri * 0.6, cy - tri), (cx + m - tri * 0.6, cy + tri)], True)
    poly(img, [(cx, cy + m + tri * 0.8), (cx - tri, cy + m - tri * 0.6), (cx + tri, cy + m - tri * 0.6)], True)
    # the L: down the top arm into the middle, its foot to the right
    lx = cx - 0.12 * s
    poly(img, [(lx, cy - 0.80 * s), (lx, cy + 0.14 * s), (cx + 0.24 * s, cy + 0.14 * s)])


def hershey(img, text, x, y, font, scale, th=3, italic=False):
    f = font | (cv2.FONT_ITALIC if italic else 0)
    cv2.putText(img, text, (int(x), int(y)), f, scale, 255, th, cv2.LINE_AA)


def text_size(text, font, scale, th=3):
    (w, h), _ = cv2.getTextSize(text, font, scale, th)
    return w, h


def arc_text(img, text, cx, cy, radius, start_deg, end_deg, font, scale):
    """Capitals on a circle, read along its top."""
    n = len(text)
    for i, ch in enumerate(text):
        a = math.radians(start_deg + (end_deg - start_deg) * (i + 0.5) / n)
        g = np.zeros((220, 220), np.uint8)
        font_text(g, ch, 'C:/Windows/Fonts/segoeprb.ttf', 120, 110, 110)
        rot = cv2.getRotationMatrix2D((110, 110), -math.degrees(a) - 90, 1.0)
        g = cv2.warpAffine(g, rot, (220, 220))
        px, py = int(cx + radius * math.cos(a)) - 110, int(cy + radius * math.sin(a)) - 110
        sub = img[py:py + 220, px:px + 220]
        np.maximum(sub, g[:sub.shape[0], :sub.shape[1]], out=sub)


def thin(mask):
    """Zhang-Suen thinning: a filled glyph down to its one pixel centreline."""
    img = (mask > 0).astype(np.uint8)
    img = np.pad(img, 1)
    changed = True
    while changed:
        changed = False
        for step in (0, 1):
            P = img
            p2, p3, p4 = P[:-2, 1:-1], P[:-2, 2:], P[1:-1, 2:]
            p5, p6, p7 = P[2:, 2:], P[2:, 1:-1], P[2:, :-2]
            p8, p9 = P[1:-1, :-2], P[:-2, :-2]
            nb = [p2, p3, p4, p5, p6, p7, p8, p9]
            B = sum(n.astype(np.int32) for n in nb)
            seq = nb + [p2]
            A = sum(((seq[k] == 0) & (seq[k + 1] == 1)).astype(np.int32) for k in range(8))
            if step == 0:
                c1, c2 = p2 * p4 * p6, p4 * p6 * p8
            else:
                c1, c2 = p2 * p4 * p8, p2 * p6 * p8
            core = P[1:-1, 1:-1]
            rm = (core == 1) & (B >= 2) & (B <= 6) & (A == 1) & (c1 == 0) & (c2 == 0)
            if rm.any():
                core[rm] = 0
                changed = True
    return img[1:-1, 1:-1]


def font_text(img, text, font_file, size, cx, cy, spacing=0):
    """The text in a font, centred on (cx, cy), thinned to single strokes, added to the centreline image."""
    f = ImageFont.truetype(font_file, size)
    l, t, r, b = f.getbbox(text)
    w = r - l + spacing * (len(text) - 1)
    pad = 40
    g = Image.new('L', (w + 2 * pad, b - t + 2 * pad), 0)
    d = ImageDraw.Draw(g)
    if spacing:
        x = pad
        for ch in text:
            d.text((x - l, pad - t), ch, font=f, fill=255)
            cl, _, cr, _ = f.getbbox(ch)
            x += (cr - cl) + spacing + (cl - l) * 0
    else:
        d.text((pad - l, pad - t), text, font=f, fill=255)
    sk = thin(np.array(g) > 127).astype(np.uint8) * 255
    sk = cv2.dilate(sk, np.ones((2, 2), np.uint8))
    x0, y0 = int(cx - sk.shape[1] / 2), int(cy - sk.shape[0] / 2)
    sub = img[y0:y0 + sk.shape[0], x0:x0 + sk.shape[1]]
    np.maximum(sub, sk[:sub.shape[0], :sub.shape[1]], out=sub)
    return w, b - t


# ---- the three designs --------------------------------------------------------------------------------------
def design_1():
    """Signature: the mark on the left, the name in joined handwriting, an underline swoosh."""
    c = np.zeros((H, W), np.uint8)
    logo(c, 330, 470, 230)
    w, h = font_text(c, 'Leotseil', 'C:/Windows/Fonts/Inkfree.ttf', 250, 1060, 480)
    w = 820
    xs = np.linspace(640, 640 + w + 20, 60)
    poly(c, [(x, 650 + 18 * math.sin((x - 640) / (w + 20) * math.pi) - 10 * (x - 640) / w) for x in xs])
    return wobble(c, 3.5, 140, 3)


def design_2():
    """Stacked: the mark above, the name in tall capitals beneath, a line either side."""
    c = np.zeros((H, W), np.uint8)
    logo(c, 800, 300, 190)
    w, h = font_text(c, 'LEOTSEIL', 'C:/Windows/Fonts/segoeprb.ttf', 230, 800, 770, spacing=20)
    x0 = 800 - w // 2
    poly(c, [(x0 + 60, 925), (x0 + w - 60, 925)])
    return wobble(c, 3.0, 160, 5)


def design_3():
    """Badge: the mark in a ring, the name around the ring's top, two stars below."""
    c = np.zeros((H, W), np.uint8)
    cx, cy = 800, 520
    logo(c, cx, cy, 190)
    poly(c, [(cx + 295 * math.cos(math.radians(a)), cy + 295 * math.sin(math.radians(a))) for a in range(0, 361, 4)])
    poly(c, [(cx + 465 * math.cos(math.radians(a)), cy + 450 * math.sin(math.radians(a))) for a in range(0, 361, 4)])
    arc_text(c, 'LEOTSEIL', cx, cy, 385, 200, 340, cv2.FONT_HERSHEY_SIMPLEX, 3.2)
    for sx in (cx - 250, cx + 250):
        a0 = -90
        star = [(sx + 30 * math.cos(math.radians(a0 + k * 144)), cy + 300 + 30 * math.sin(math.radians(a0 + k * 144)))
                for k in range(6)]
        poly(c, star)
    return wobble(c, 3.0, 170, 9)


def render(centre):
    big = cv2.resize(centre, (W, H))
    g, t = grooves(big)
    return shade(sand_height() + g, t)


if __name__ == '__main__':
    shots = []
    for i, fn in enumerate((design_1, design_2, design_3), 1):
        img = render(fn())
        Image.fromarray(img).save(f'{OUT}/design_{i}.png')
        shots.append(img)
        print('design', i)
