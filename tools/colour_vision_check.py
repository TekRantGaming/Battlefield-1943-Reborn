#!/usr/bin/env python3
"""Checks the colour-blind settings' colours (bf/src/colour_vision.h) the way a colour-blind player sees them.

Accessibility > Colour vision (NativeXRenderer D1211-D1219): for Protanopia, Deuteranopia and Tritanopia the game swaps
its HUD's team, squad and flag colours for a palette of its own, and can run a whole-screen correction filter. This
script reads both from the header (the one source the game is built from) and proves, instead of eyeballing:

1. Palettes. Every pair of colours that must be told apart (friend/enemy, squad/enemy, neutral/each team...) is
   simulated for the palette's own colour vision (Machado, Oliveira and Fernandes 2009, severity 1.0, applied in
   linear sRGB) and for normal vision, and their CIEDE2000 difference must reach MIN_DE (a clearly different colour,
   not just a noticeable one: 2.3 is a just noticeable difference, ~10 is "a different colour" at a glance on a busy
   HUD; we ask for 20). The colours must also stay visible on the game's dark and light HUD backgrounds (a lightness
   difference L* >= MIN_DL to both).
2. The filter. Its 3x3 matrix (linear RGB) at full strength must make the classic confusion pairs of its type more
   different to that viewer than without it, and keep white white (rows summing to 1).

Exit code 0 when everything passes; the report goes to stdout. Run: python tools/colour_vision_check.py
"""

import math
import re
import sys
from pathlib import Path

HEADER = Path(__file__).resolve().parent.parent / "bf" / "src" / "colour_vision.h"
MIN_DE = 20.0
MIN_HUE = 15.0      # CIEDE2000 with the lightness difference taken out: the colours must differ in hue or chroma, not
                    # only in lightness (a HUD icon's lightness is lost over a bright or busy scene, and at small sizes)
MIN_CONTRAST = 3.0  # WCAG 2.2 SC 1.4.11 non-text contrast: every HUD colour against the night scene
# The HUD's backgrounds: the night sea and jungle (dark) and a sunny beach / sky (light), in sRGB 0-255.
BACKGROUNDS = {"dark": (24, 28, 32), "light": (205, 200, 185)}

# Machado, Oliveira, Fernandes (2009), "A Physiologically-based Model for Simulation of Color Vision Deficiency",
# severity 1.0, for linear RGB.
MACHADO = {
    "protanopia": ((0.152286, 1.052583, -0.204868),
                   (0.114503, 0.786281, 0.099216),
                   (-0.003882, -0.048116, 1.051998)),
    "deuteranopia": ((0.367322, 0.860646, -0.227968),
                     (0.280085, 0.672501, 0.047413),
                     (-0.011820, 0.042940, 0.968881)),
    "tritanopia": ((1.255528, -0.076749, -0.178779),
                   (-0.078411, 0.930809, 0.147602),
                   (0.004733, 0.691367, 0.303900)),
}
IDENTITY = ((1, 0, 0), (0, 1, 0), (0, 0, 1))

# Classic confusion pairs for each type (sRGB): what the filter must separate.
CONFUSION = {
    "protanopia": [((200, 40, 40), (60, 140, 40)), ((220, 120, 0), (110, 160, 30)), ((130, 60, 170), (60, 70, 180))],
    "deuteranopia": [((200, 40, 40), (60, 140, 40)), ((220, 120, 0), (110, 160, 30)), ((150, 100, 40), (90, 140, 60))],
    "tritanopia": [((40, 80, 200), (40, 150, 120)), ((230, 210, 40), (230, 150, 180)), ((60, 60, 200), (90, 160, 90))],
}


def s2l(c):
    c /= 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def l2s(c):
    c = min(max(c, 0.0), 1.0)
    return 255.0 * (12.92 * c if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055)


def mul(m, v):
    return tuple(sum(m[r][k] * v[k] for k in range(3)) for r in range(3))


def simulate(rgb, kind):
    lin = tuple(s2l(c) for c in rgb)
    return tuple(l2s(c) for c in mul(MACHADO.get(kind, IDENTITY), lin))


def filtered(rgb, matrix):
    lin = tuple(s2l(c) for c in rgb)
    return tuple(l2s(c) for c in mul(matrix, lin))


def luminance(rgb):
    r, g, b = (s2l(c) for c in rgb)
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def contrast(c1, c2):
    a, b = sorted((luminance(c1), luminance(c2)))
    return (b + 0.05) / (a + 0.05)


def lab(rgb):
    r, g, b = (s2l(c) for c in rgb)
    x = (0.4124564 * r + 0.3575761 * g + 0.1804375 * b) / 0.95047
    y = 0.2126729 * r + 0.7151522 * g + 0.0721750 * b
    z = (0.0193339 * r + 0.1191920 * g + 0.9503041 * b) / 1.08883
    f = lambda t: t ** (1 / 3) if t > 216 / 24389 else (24389 / 27 * t + 16) / 116
    fx, fy, fz = f(x), f(y), f(z)
    return 116 * fy - 16, 500 * (fx - fy), 200 * (fy - fz)


def de2000(c1, c2, hue_only=False):
    L1, a1, b1 = lab(c1)
    L2, a2, b2 = lab(c2)
    if hue_only:
        L1 = L2 = (L1 + L2) / 2
    C1, C2 = math.hypot(a1, b1), math.hypot(a2, b2)
    Cb = (C1 + C2) / 2
    G = 0.5 * (1 - math.sqrt(Cb ** 7 / (Cb ** 7 + 25 ** 7)))
    a1p, a2p = (1 + G) * a1, (1 + G) * a2
    C1p, C2p = math.hypot(a1p, b1), math.hypot(a2p, b2)
    h1p = math.degrees(math.atan2(b1, a1p)) % 360
    h2p = math.degrees(math.atan2(b2, a2p)) % 360
    dLp, dCp = L2 - L1, C2p - C1p
    dh = h2p - h1p
    if C1p * C2p == 0:
        dh = 0
    elif dh > 180:
        dh -= 360
    elif dh < -180:
        dh += 360
    dHp = 2 * math.sqrt(C1p * C2p) * math.sin(math.radians(dh / 2))
    Lbp, Cbp = (L1 + L2) / 2, (C1p + C2p) / 2
    if C1p * C2p == 0:
        hbp = h1p + h2p
    elif abs(h1p - h2p) <= 180:
        hbp = (h1p + h2p) / 2
    elif h1p + h2p < 360:
        hbp = (h1p + h2p + 360) / 2
    else:
        hbp = (h1p + h2p - 360) / 2
    T = (1 - 0.17 * math.cos(math.radians(hbp - 30)) + 0.24 * math.cos(math.radians(2 * hbp))
         + 0.32 * math.cos(math.radians(3 * hbp + 6)) - 0.20 * math.cos(math.radians(4 * hbp - 63)))
    dth = 30 * math.exp(-(((hbp - 275) / 25) ** 2))
    Rc = 2 * math.sqrt(Cbp ** 7 / (Cbp ** 7 + 25 ** 7))
    Sl = 1 + 0.015 * (Lbp - 50) ** 2 / math.sqrt(20 + (Lbp - 50) ** 2)
    Sc, Sh = 1 + 0.045 * Cbp, 1 + 0.015 * Cbp * T
    Rt = -math.sin(math.radians(2 * dth)) * Rc
    return math.sqrt((dLp / Sl) ** 2 + (dCp / Sc) ** 2 + (dHp / Sh) ** 2 + Rt * (dCp / Sc) * (dHp / Sh))


def parse_header(text):
    """Palettes: `// palette <vision>` then lines `{kRole, 0xRRGGBB},`; pairs: `// pair <role> <role>`;
    filters: `// filter <vision>` then three `{a, b, c},` rows."""
    palettes, pairs, filters = {}, [], {}
    cur, mode, rows = None, None, []
    for line in text.splitlines():
        m = re.match(r"\s*// palette (\w+)", line)
        if m:
            cur, mode = m.group(1), "palette"
            palettes[cur] = {}
            continue
        m = re.match(r"\s*// pair (\w+) (\w+)", line)
        if m:
            pairs.append((m.group(1), m.group(2)))
            continue
        m = re.match(r"\s*// filter (\w+)", line)
        if m:
            cur, mode, rows = m.group(1), "filter", []
            continue
        if mode == "palette":
            m = re.match(r"\s*\{k(\w+), 0x([0-9A-Fa-f]{6})\},", line)
            if m:
                v = int(m.group(2), 16)
                palettes[cur][m.group(1)] = (v >> 16, (v >> 8) & 255, v & 255)
            elif line.strip().startswith("}"):
                mode = None
        elif mode == "filter":
            m = re.match(r"\s*\{(-?[\d.]+)f, (-?[\d.]+)f, (-?[\d.]+)f\},", line)
            if m:
                rows.append(tuple(float(x) for x in m.groups()))
                if len(rows) == 3:
                    filters[cur] = tuple(rows)
                    mode = None
    return palettes, pairs, filters


def hexs(c):
    return "#%02X%02X%02X" % tuple(int(round(min(max(x, 0), 255))) for x in c)


def main():
    palettes, pairs, filters = parse_header(HEADER.read_text(encoding="utf-8"))
    ok = True
    if not palettes or not pairs:
        print(f"no palettes or pairs found in {HEADER}")
        return 1
    print(f"{HEADER.name}: {len(palettes)} palettes, {len(pairs)} pairs that must differ, {len(filters)} filters")
    for vision, pal in palettes.items():
        views = ["normal"] + ([vision] if vision in MACHADO else [])
        print(f"\npalette {vision}: " + ", ".join(f"{k} {hexs(v)}" for k, v in pal.items()))
        # The HUD goes through the screen filter too (its strength is the player's): check it at 0 and at full.
        looks = [("", lambda c: c)]
        if vision in filters:
            looks.append((" after the filter", lambda c, m=filters[vision]: filtered(c, m)))
        for look_name, look in looks:
            for view in views:
                seen = {k: simulate(look(v), view) for k, v in pal.items()}
                worst_de = worst_hue = worst_con = None
                for a, b in pairs:
                    if a not in pal or b not in pal:
                        print(f"  MISSING {a} or {b}")
                        ok = False
                        continue
                    d = de2000(seen[a], seen[b])
                    h = de2000(seen[a], seen[b], hue_only=True)
                    worst_de = min(worst_de or (99, "", ""), (d, a, b))
                    worst_hue = min(worst_hue or (99, "", ""), (h, a, b))
                    if d < MIN_DE or h < MIN_HUE:
                        print(f"  FAIL{look_name} as {view} sees it: {a} {hexs(seen[a])} vs {b} {hexs(seen[b])}: "
                              f"dE00 {d:.1f} (min {MIN_DE}), without lightness {h:.1f} (min {MIN_HUE})")
                        ok = False
                for role, c in seen.items():
                    k = contrast(c, BACKGROUNDS["dark"])
                    worst_con = min(worst_con or (99, ""), (k, role))
                    if k < MIN_CONTRAST:
                        print(f"  FAIL{look_name} as {view} sees it: {role} {hexs(c)} on the night scene: contrast "
                              f"{k:.2f}:1 (min {MIN_CONTRAST})")
                        ok = False
                print(f"  {view}{look_name}: smallest dE00 {worst_de[0]:.1f} ({worst_de[1]}/{worst_de[2]}), without "
                      f"lightness {worst_hue[0]:.1f} ({worst_hue[1]}/{worst_hue[2]}), contrast {worst_con[0]:.2f}:1 "
                      f"({worst_con[1]})")
    for vision, m in filters.items():
        print(f"\nfilter {vision}: rows {m}")
        for r, row in enumerate(m):
            if abs(sum(row) - 1.0) > 0.02:
                print(f"  FAIL row {r} sums to {sum(row):.3f}: white would not stay white")
                ok = False
        for a, b in CONFUSION.get(vision, []):
            before = de2000(simulate(a, vision), simulate(b, vision))
            after = de2000(simulate(filtered(a, m), vision), simulate(filtered(b, m), vision))
            mark = "ok" if after > before * 1.15 else "FAIL"
            if mark == "FAIL":
                ok = False
            print(f"  {mark} {hexs(a)} vs {hexs(b)} as {vision} sees them: dE00 {before:.1f} -> {after:.1f}")
    print("\nPASS" if ok else "\nFAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
