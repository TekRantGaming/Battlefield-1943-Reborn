"""Writes pipeline_recipes.inc: the pipelines the program makes ahead for the weather (pipelines.h).

A game test's report (BF_DRAW_REPORT=<path> gives <path>.features.<process>.tsv) names each pipeline the weather asked
for in a line "weather recipe", and the sky test writes the same lines (run.py sky -- --recipes FILE): all of its cases
together ask for every whole program there is. This script takes the lines of the reports given, and of the list as it is
with --keep, each once: the whole programs first, then the variants (those with values of specialization constants).

Usage: python -I port/renderer/features/weather/recipes.py [--keep] REPORT [...]
"""
import argparse
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
LIST = HERE / 'pipeline_recipes.inc'
WIDTH = 112


def variant(recipe):
    """Whether the recipe has values of specialization constants (the order of the words: walk in gfx/gfx_ahead.cpp)."""
    words = recipe.split()
    at = 2 if words[0] == '1' else 3
    count = int(words[at])
    at += 1
    for _ in range(count):
        at += 3 if not int(words[at + 2]) >> 18 & 1 else 6
    return int(words[at]) > 0


def literal(recipe):
    """The recipe as C string literals, broken between words."""
    lines, line = [], ''
    for word in recipe.split():
        if len(line) + len(word) > WIDTH:
            lines.append(line)
            line = ''
        line += word + ' '
    lines.append(line.rstrip())
    return '\n'.join('"%s"' % each for each in lines) + ','


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('reports', nargs='+', type=Path)
    ap.add_argument('--keep', action='store_true', help='add to the list instead of beginning it anew')
    opts = ap.parse_args()
    found = {}
    if opts.keep and LIST.exists():
        text = re.sub(r'^//.*$', '', LIST.read_text(encoding='utf-8'), flags=re.M)
        for each in text.split(',\n'):
            recipe = ''.join(re.findall(r'"([^"]*)"', each))
            if recipe:
                found[recipe] = None
    for path in opts.reports:
        for line in path.read_text(encoding='utf-8').splitlines():
            if line.startswith('weather recipe\t') and ' test_' not in line:  # (not the test's own programs)
                found[line.split('\t', 1)[1]] = None
    if not found:
        sys.exit('recipes.py: no recipe in these reports')
    recipes = [r for r in found if not variant(r)] + [r for r in found if variant(r)]
    LIST.write_text('// Written by recipes.py from the reports of game tests. Not to be edited.\n' +
                    '\n'.join(literal(r) for r in recipes) + '\n', encoding='utf-8', newline='\n')
    print('recipes.py: %d pipelines, %d of them variants, %d KB' %
          (len(recipes), sum(map(variant, recipes)), LIST.stat().st_size // 1024))


if __name__ == '__main__':
    main()
