"""Writes or checks light_constants.inc: where each shader of the game keeps the constants of the outdoor light.

NativeXRenderer's table (src/bf_lights.inc, MIT, made by its own tool from the game's shader constant tables) has a row
for each shader. This copies every row from the private copy of Reborn 0.4.8.14 in the main checkout's
local/reborn-0814. --check fails when the two lists differ (a new Reborn release changed it).

Usage: python -I port/renderer/features/weather/light_list.py [--check] [--nxr FILE]
"""
import argparse
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.insert(0, str(ROOT / 'scripts'))
import bflib  # noqa: E402

OUT = HERE / 'light_constants.inc'
ROW = re.compile(r'^\{0x([0-9A-Fa-f]{16})(?:ull|ULL), ([01]), ((?:\d+, ){8})([01])\},', re.M)
HEADER = '''\
// {the hash of a shader's microcode, 1 pixel or 0 vertex shader, the float constant of: outdoorLightDir,
// outdoorLightHemisphereDir, outdoorLightTopColor, outdoorLightBottomColor, outdoorLightKeyColor,
// outdoorLightKeySpecularColorAndHemisphereVisibility, cameraPos, outdoorLightShadowTransform0 (three rows; the second
// and the third cascades' at +4 and +8) (255: the shader has none), then 1 if it samples outdoorLightReflectionEnvmap}.
// Sorted by hash. Written by light_list.py from NativeXRenderer's src/bf_lights.inc (Reborn 0.4.8.14; MIT, Copyright (c)
// 2026 Gustavo Garcia): do not edit.
'''


def rows(path):
    out = []
    for m in ROW.finditer(Path(path).read_text(encoding='utf-8')):
        registers = [int(x) for x in m.group(3).split(', ')[:8]]
        out.append((int(m.group(1), 16), int(m.group(2)), *registers, int(m.group(4))))
    return out


def text(table):
    return HEADER + ''.join('{0x%016XULL, %s},\n' % (row[0], ', '.join(str(v) for v in row[1:])) for row in table)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--nxr', type=Path)
    args = ap.parse_args()
    source = args.nxr or (Path(bflib.main_root()) / 'local' / 'reborn-0814' / 'bf' / 'third_party' / 'native-x-renderer' /
                          'src' / 'bf_lights.inc')
    table = rows(source)
    if len(table) < 1000 or [r[0] for r in table] != sorted(r[0] for r in table):
        sys.exit(f'light_list.py: {len(table)} rows in {source}, or not sorted by hash')
    if args.check:
        same = OUT.read_text(encoding='utf-8') == text(table)
        print(f'light_list.py: {len(table)} rows, {"the same" if same else "DIFFERENT"}')
        return 0 if same else 1
    OUT.write_text(text(table), encoding='utf-8', newline='\n')
    print(f'light_list.py: {len(table)} rows written')
    return 0


if __name__ == '__main__':
    sys.exit(main())
