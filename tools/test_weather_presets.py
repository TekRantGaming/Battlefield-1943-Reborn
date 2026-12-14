#!/usr/bin/env python3
"""The weather's presets by category, storm and intensity (13 Dec 2026): WeatherSphere's C++ table
(bf/third_party/weathersphere/cpp/port/weather_presets.cpp kLines, kValues) and the server's (server/gmhost.py
WEATHER_LINES, WEATHER_VALUES) hold the same lines and values in the same order (their numbers are on the wire); the
preset ids go both ways; an old setting maps onto a preset.

    python -X utf8 tools/test_weather_presets.py
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'server'))
import gmhost  # noqa: E402

CPP = os.path.join(ROOT, 'bf', 'third_party', 'weathersphere', 'cpp', 'port', 'weather_presets.cpp')
CATEGORY = {'kCategoryClear': 'clear', 'kCategoryRain': 'rain', 'kCategorySnow': 'snow', 'kCategoryDust': 'dust'}
LINE = re.compile(r'\{"(\w+)",\s*"[^"]*",\s*(kCategory\w+),\s*(\d)\}')
VALUE = re.compile(r'\{([-\d.]+f(?:,\s*[-\d.]+f){5})\}')


def main():
    fails = []
    src = open(CPP, encoding='utf-8').read()
    lines = [(m.group(1), CATEGORY[m.group(2)], int(m.group(3))) for m in LINE.finditer(src)]
    if lines != list(gmhost.WEATHER_LINES):
        fails.append('lines: C++ %r, gmhost.py %r' % (lines, gmhost.WEATHER_LINES))
    table = src[src.index('kValues[kLineCount][5]'):src.index('bool IsStorm(')]
    # One block per line, in order: its rows up to the next line's first.
    blocks = [b for b in re.split(r'\n\s*\{\{', table)[1:]]
    if len(blocks) != len(gmhost.WEATHER_VALUES):
        fails.append('%d C++ lines of values, %d in gmhost.py' % (len(blocks), len(gmhost.WEATHER_VALUES)))
    for i, (b, py) in enumerate(zip(blocks, gmhost.WEATHER_VALUES)):
        rows = [tuple(float(x.strip().rstrip('f')) for x in m.group(1).split(',')) for m in VALUE.finditer('{' + b)]
        rows = rows[:5]
        if len(rows) != len(py) or any(abs(a - c) > 1e-6 for r, q in zip(rows, py) for a, c in zip(r, q)):
            fails.append('line %d values: C++ %r, gmhost.py %r' % (i, rows, py))
    # Ids both ways.
    for line in range(len(gmhost.WEATHER_LINES)):
        for level in list(range(len(gmhost.WEATHER_VALUES[line]))) + [gmhost.LEVEL_CUSTOM]:
            if gmhost.is_storm(line) and level == 0:
                continue
            name = gmhost.preset_id(line, level)
            if gmhost.preset_from_id(name) != (line, level):
                fails.append('preset_from_id(%r) = %r, want %r' % (name, gmhost.preset_from_id(name), (line, level)))
    named = {'clear': (0, 0), 'rain': (1, 0), 'thunderstorm': (2, 4), 'thunderstorm_light': (2, 1),
             'hurricane_full': (3, 4), 'snow_custom': (4, 255), 'blizzard_medium': (5, 2), 'sandstorm': (7, 4),
             'rain_moderate': (1, 0), 'snow_light': (4, 0), 'rain_heavy_x': None, 'tornado': None, 'rain_light': (1, 0)}
    for name, want in named.items():
        if gmhost.preset_from_id(name) != want:
            fails.append('preset_from_id(%r) = %r, want %r' % (name, gmhost.preset_from_id(name), want))
    # An old setting's preset (weather 0 to 1, storm type), as PresetFromOld.
    cases = {(0.0, 0): 'clear', (0.5, 0): 'clear', (0.6, 0): 'thunderstorm_light', (0.8, 0): 'thunderstorm_light', (0.83, 0): 'thunderstorm_light',
             (0.85, 0): 'thunderstorm_medium', (0.9, 0): 'thunderstorm_heavy', (1.0, 0): 'thunderstorm_full',
             (1.0, 1): 'hurricane_full'}
    for (w, t), want in cases.items():
        if gmhost.preset_from_old(w, t) != want:
            fails.append('preset_from_old(%s, %s) = %s, want %s' % (w, t, gmhost.preset_from_old(w, t), want))
    for f in fails:
        print('FAIL', f)
    n = sum(len(v) for v in gmhost.WEATHER_VALUES)
    print('OK (%d lines, %d rows)' % (len(lines), n) if not fails else '%d failure(s)' % len(fails))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
