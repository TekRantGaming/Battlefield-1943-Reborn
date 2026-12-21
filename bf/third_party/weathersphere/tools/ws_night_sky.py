# SPDX-License-Identifier: MIT OR Apache-2.0
# WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
"""Pack the equatorial star map and sky textures offline.

Shader lookup for an equatorial unit vector v:
    v /= abs(v.x) + abs(v.y) + abs(v.z)
    p = v.xy
    if v.z < 0: p = (1 - abs(v.yx)) * sign_not_zero(v.xy)
    uv = p * 0.5 + 0.5
sign_not_zero returns +1 for zero. Rows increase with uv.y, columns with uv.x.
stars.bin is little endian: WSS2, uint32 grid size (256), uint32 occupied count,
then one 8-byte record per occupied cell: uint8 column, row, x and y (fractional
cell positions scaled to 0..255), float16 magnitude-zero flux ratio and B-V.
"""

import argparse
import math
from pathlib import Path
import struct
import tempfile

import numpy as np
from PIL import Image


SIZE = 256


def star_map(path):
    records = {}
    magnitudes = np.full((SIZE, SIZE), np.inf)
    lost = 0
    brightest_lost = math.inf
    with path.open(encoding='ascii') as source:
        for number, line in enumerate(source, 1):
            line = line.rstrip('\r\n')
            fields = [line[75:77], line[77:79], line[79:83], line[83:84],
                      line[84:86], line[86:88], line[88:90]]
            if any(not field.strip() for field in fields):
                continue
            try:
                h, m, s = int(fields[0]), int(fields[1]), float(fields[2])
                d, dm, ds = map(int, fields[4:])
                mag = float(line[102:107])
                bv = float(line[109:114].strip() or '0.6')
                if not (0 <= h < 24 and 0 <= m < 60 and 0 <= s < 60 and
                        fields[3] in ('+', '-') and 0 <= d <= 90 and
                        0 <= dm < 60 and 0 <= ds < 60 and
                        (d < 90 or dm == ds == 0) and math.isfinite(mag) and
                        math.isfinite(bv) and abs(bv) <= 65504):
                    raise ValueError('invalid coordinates or photometry')
                flux = 10.0 ** (-0.4 * mag)
                if not 2.0 ** -24 <= flux <= 65504:
                    raise ValueError('flux outside float16 range')
            except (ValueError, OverflowError) as error:
                raise ValueError(f'{path}:{number}: {error}') from error

            ra = math.radians(15 * (h + m / 60 + s / 3600))
            dec = math.radians(d + dm / 60 + ds / 3600)
            if fields[3] == '-':
                dec = -dec
            x, y = math.cos(dec) * math.cos(ra), math.cos(dec) * math.sin(ra)
            z = math.sin(dec)
            scale = abs(x) + abs(y) + abs(z)
            x, y = x / scale, y / scale
            if z < 0:
                x, y = ((1 - abs(y)) * (-1 if x < 0 else 1),
                        (1 - abs(x)) * (-1 if y < 0 else 1))
            u, v = (x + 1) * (SIZE / 2), (y + 1) * (SIZE / 2)
            # The closed upper edge belongs to the last cell.
            col, row = min(int(u), SIZE - 1), min(int(v), SIZE - 1)
            old = magnitudes[row, col]
            if math.isfinite(old):
                lost += 1
                brightest_lost = min(brightest_lost, max(old, mag))
                if old <= mag:
                    continue
            magnitudes[row, col] = mag
            records[row, col] = struct.pack('<4Bee', col, row, round((u - col) * 255),
                                            round((v - row) * 255), flux, bv)

    kept = len(records)
    if not kept:
        raise ValueError(f'{path}: no stars with positions')
    brightest = f'{brightest_lost:.2f}' if lost else 'none'
    print(f'Stars kept {kept}, lost {lost}, brightest lost magnitude {brightest}')
    return struct.pack('<4sII', b'WSS2', SIZE, kept) + b''.join(records.values())


def main():
    parser = argparse.ArgumentParser(description='Pack the night sky assets.')
    for name in ('stars', 'moon', 'out'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    for path in (args.stars, args.moon):
        if not path.is_file():
            parser.error(f'input file not found: {path}')
    try:
        stars = star_map(args.stars)
        with Image.open(args.moon) as source:
            # Keep the source centre at the sub-Earth point.
            moon = source.convert('RGB').resize((1024, 512), Image.Resampling.LANCZOS)
        args.out.mkdir(parents=True, exist_ok=True)
        # Stage both files on the destination filesystem before replacing any file.
        with tempfile.TemporaryDirectory(dir=args.out) as folder:
            stage = Path(folder)
            (stage / 'stars.bin').write_bytes(stars)
            moon.save(stage / 'moon.jpg', quality=90)
            for name in ('stars.bin', 'moon.jpg'):
                (stage / name).replace(args.out / name)
    except (OSError, ValueError, Image.DecompressionBombError) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
