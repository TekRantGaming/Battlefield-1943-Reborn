"""The SPIR-V of the screen's comfort and of the marks on the ground (docs/r2d/hud.md).

  python -I port/renderer/features/hud/shaders.py            check: the committed files are what the sources give
  python -I port/renderer/features/hud/shaders.py --write    write them

The shaders are NativeXRenderer's, put together as its screen_comfort.cpp, ground_rings.cpp and ground_decal.cpp hand
them to CompileGlsl. They are taken from the text of Reborn 0.4.8.14 in the main checkout's local/reborn-0814 at this
script's run and compiled as features/extras/shaders.py does (its functions do the work).

One change: the constants of the comfort's three passes are push constants in place of a uniform buffer.

Written: comfort_spirv.inc here and ground_spirv.inc in ../ground. Nothing of local/ is committed but this compiled
form, with the notice.
"""
import argparse
import importlib.util
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]

spec = importlib.util.spec_from_file_location('extras_shaders', HERE.parent / 'extras' / 'shaders.py')
extras = importlib.util.module_from_spec(spec)
spec.loader.exec_module(extras)

RINGS_NOTICE = """// NativeXRenderer (%s): SPDX-License-Identifier: MIT OR Apache-2.0, Copyright (c) 2026 Bryan J. Amrein
// (ZALIAS). Taken under the MIT licence: permission is hereby granted, free of charge, to any person obtaining a copy of
// this software and associated documentation files, to deal in the Software without restriction, subject to the condition
// that the copyright notice and this permission notice are included in all copies or substantial portions of the
// Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND."""

# The modules of each source: (written file, source, what, notice, [(name, stage, the raw strings put together)]).
GROUPS = [
    ('hud/comfort_spirv.inc', 'screen_comfort.cpp', "the screen's comfort (comfort.cpp)", extras.NOTICE, [
        ('comfort_vs', 'vert', ['kVS']),
        ('comfort_tiles_ps', 'frag', ['kConstants', 'kTilesPS']),
        ('comfort_state_ps', 'frag', ['kConstants', 'kStatePS']),
        ('comfort_apply_ps', 'frag', ['kConstants', 'kApplyPS']),
    ]),
    ('ground/rings_spirv.inc', 'ground_rings.cpp', 'the rings on the ground (rings.cpp)', RINGS_NOTICE, [
        ('rings_vs', 'vert', ['kCommon', 'kVS']),
        ('rings_ps', 'frag', ['kCommon', 'kPS']),
    ]),
    ('ground/decal_spirv.inc', 'ground_decal.cpp', 'the drawing in the ground (decal.cpp)', extras.NOTICE, [
        ('decal_vs', 'vert', ['kCommon', 'kVS']),
        ('decal_ps', 'frag', ['kCommon', 'kPS']),
    ]),
]

PUSHED = ('layout(std140, set = 0, binding = 0) uniform ComfortConstants', 'layout(push_constant) uniform ComfortConstants')
CHANGES = {name: PUSHED for name in ('comfort_tiles_ps', 'comfort_state_ps', 'comfort_apply_ps')}


def raw_strings(text, where):
    """Every `constexpr const char* kName = R"(...)";` of a C++ file, with or without a delimiter, by name."""
    found = {m.group(1): m.group(3)
             for m in re.finditer(r'constexpr const char\* (k\w+) = R"(\w*)\((.*?)\)\2";', text, re.S)}
    if not found:
        sys.exit(f'shaders.py: no shader text in {where}')
    return found


def modules_of(folder, source, group):
    found = raw_strings((folder / source).read_text(encoding='utf-8'), source)
    out = []
    for name, stage, parts in group:
        text = ''.join(found[part] for part in parts).lstrip('\n')
        if name in CHANGES:
            old, new = CHANGES[name]
            if text.count(old) != 1:
                sys.exit(f'shaders.py: {source} {name}: "{old}" is not there once')
            text = text.replace(old, new)
        out.append((name, stage, text))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--write', action='store_true', help='write the files instead of checking them')
    args = ap.parse_args()
    root = extras.copy_root()
    validator = extras.draw_run().glslang_validator()
    bad = count = 0
    for out_name, source, what, notice, group in GROUPS:
        modules = modules_of(root / extras.NXR / 'src', source, group)
        words, flags = extras.compile_all(validator, modules, ROOT / 'build' / 'r2d-hud' / 'shaders')
        extras.NOTICE = notice
        text = extras.spirv_inc(what, source, modules, words, flags) + '\n'
        path = HERE.parent / out_name
        count += len(modules)
        if args.write:
            path.parent.mkdir(exist_ok=True)
            path.write_text(text, encoding='utf-8', newline='\n')
            print(f'{out_name}: written')
        elif not path.exists() or path.read_text(encoding='utf-8') != text:
            print(f'{out_name}: differs from what the sources give (run with --write)')
            bad += 1
        else:
            print(f'{out_name}: the same as the sources give')
    print(f'{count} modules')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
