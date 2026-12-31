"""The SPIR-V of the picture in picture sniper scope and of the weapon skins on our layer (task T-0214).

  python -I port/renderer/features/extras/shaders.py            check: the committed files are what the sources give
  python -I port/renderer/features/extras/shaders.py --write    write them

The shaders are NativeXRenderer's (MIT, Copyright (c) 2026 Gustavo Garcia), put together as its scope.h and
weapon_skin.cpp hand them to CompileGlsl (each is a whole shader with its own #version line; the skin's copy pass is
kPSHead, kStorm and kPS). They are taken from the text of Reborn 0.4.8.14 (7d2d6147) in the main checkout's
local/reborn-0814 at this script's run and compiled with our glslang (port/third_party/glslang, the version
NativeXRenderer links) for Vulkan 1.1, as NativeXRenderer's CompileGlsl does.

One change to the skin's copy pass: its srcTex is read as a 2D array at layer 0 (CHANGES below), since our draw's view of
the gun's texture is a 2D array of one layer, where NativeXRenderer makes a 2D view of the same texture. The same texels
are read with the same filter, at the same levels. And one to its mesh pass (kOverPS): its uniform block and skinTex are
at set 3 in place of set 0, the set HostDraws::draw_over gives a feature. The copy by a table of hashes
(shaders/skin_cells.frag, shaders/skin_copy.frag) is ours, with kStorm's noises put in where a line says //@noise.

Written: scope_spirv.inc, skin_spirv.inc, overlay_spirv.inc and mesh_spirv.inc. Nothing of local/ is committed but this
compiled form, with the notice.
"""
import argparse
import importlib.util
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
DRAW_RUN = ROOT / 'port' / 'renderer' / 'draw' / 'test' / 'run.py'
NXR = Path('bf') / 'third_party' / 'native-x-renderer'

NOTICE = """// NativeXRenderer (%s): MIT, Copyright (c) 2026 Gustavo Garcia. Permission is hereby granted, free of
// charge, to any person obtaining a copy of this software and associated documentation files, to deal in the Software
// without restriction, subject to the condition that the copyright notice and this permission notice are included in
// all copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND."""


def main_root():
    sys.path.insert(0, str(ROOT / 'scripts'))
    import bflib  # noqa: E402
    return Path(bflib.main_root())


REBORN = 'reborn-0814'  # under local/: Reborn 0.4.8.14


def copy_root():
    """The folder of local/ that holds bf/third_party/native-x-renderer."""
    local = main_root() / 'local' / REBORN
    if not (local / NXR / 'src' / 'scope.h').exists():
        sys.exit(f'shaders.py: no NativeXRenderer at {local / NXR}')
    return local


def draw_run():
    spec = importlib.util.spec_from_file_location('draw_test_run', DRAW_RUN)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def raw_strings(text, where):
    """Every `static constexpr const char* kName = R"(...)";` of a C++ file, by name."""
    found = {}
    for m in re.finditer(r'constexpr const char\* (k\w+) = R"\((.*?)\)";', text, re.S):
        found[m.group(1)] = m.group(2)
    if not found:
        sys.exit(f'shaders.py: no shader text in {where}')
    return found


# The modules of each file: (written file, source, what, [(name, stage, the raw strings put together)]).
GROUPS = [
    # PassFor and RememberPassFor.
    ('scope_spirv.inc', 'scope.h', 'the picture in picture scope (scope.cpp)', [
        ('scope_vs', 'vert', ['kVertex']),
        ('scope_ps', 'frag', ['kPixel']),
        ('remember_ps', 'frag', ['kRememberPixel']),
    ]),
    # Ready.
    ('skin_spirv.inc', 'weapon_skin.cpp', "the weapon skin's copy pass (skin.cpp)", [
        ('skin_vs', 'vert', ['kVS']),
        ('skin_ps', 'frag', ['kPSHead', 'kStorm', 'kPS']),
        ('skin_cells', 'frag', 'skin_cells.frag'),
        ('skin_copy', 'frag', 'skin_copy.frag'),
    ]),
    # WeaponSkinBloom and MakeFx (overlay.cpp): kVS for the extract and the anchor, kBloomCommon before each pass's text,
    # and kVortex after the declarations of the passes that place the gun (ApplyPsSource, FxSource, ParticleVsSource,
    # BoltVsSource).
    ('overlay_spirv.inc', 'weapon_skin.cpp', "the weapon skin's overlay (overlay.cpp)", [
        ('overlay_vs', 'vert', ['kVS']),
        ('overlay_extract_ps', 'frag', ['kBloomCommon', 'kBloomExtractPS']),
        ('overlay_anchor_ps', 'frag', ['kBloomCommon', 'kAnchorPS']),
        ('overlay_area_vs', 'vert', ['kBloomCommon', 'kAreaVS']),
        ('overlay_apply_ps', 'frag', ['kBloomCommon', 'kBloomApplyPS', 'kVortex', 'kBloomApplyPSMain']),
        ('overlay_fx_cs', 'comp', ['kBloomCommon', 'kFxCS', 'kVortex', 'kFxCSMain']),
        ('overlay_particle_vs', 'vert', ['kBloomCommon', 'kParticleVS', 'kVortex', 'kParticleVSMain']),
        ('overlay_particle_ps', 'frag', ['kBloomCommon', 'kParticlePS']),
        ('overlay_bolt_vs', 'vert', ['kBloomCommon', 'kBoltVS', 'kVortex', 'kBoltVSMain']),
        ('overlay_bolt_ps', 'frag', ['kBloomCommon', 'kBoltPS']),
    ]),
    # The mesh pass (CreateWeaponSkinOverShader), drawn on the gun's kept draws by HostDraws::draw_over (mesh.cpp).
    ('mesh_spirv.inc', 'weapon_skin.cpp', "the weapon skin's mesh pass (mesh.cpp)", [
        ('mesh_over_ps', 'frag', ['kOverPSHead', 'kStorm', 'kOverPS']),
    ]),
]

# The changes (above): (module, text, replacement), each found exactly once.
CHANGES = [
    ('skin_ps', 'uniform sampler2D srcTex;', 'uniform sampler2DArray srcTex;'),
    ('skin_ps', 'texture(srcTex, v_uv)', 'texture(srcTex, vec3(v_uv, 0.0))'),
    ('skin_ps', 'textureLod(srcTex, v_uv, 1.0)', 'textureLod(srcTex, vec3(v_uv, 0.0), 1.0)'),
    ('skin_ps', 'textureLod(srcTex, v_uv, 4.0)', 'textureLod(srcTex, vec3(v_uv, 0.0), 4.0)'),
    # The set HostDraws::draw_over binds a feature's resources at (set 0 is the translated shaders' guest memory there).
    ('mesh_over_ps', 'layout(set = 0, binding = 0) uniform XeMotionConstants',
     'layout(set = 3, binding = 0) uniform XeMotionConstants'),
    ('mesh_over_ps', 'layout(set = 0, binding = 1) uniform sampler2D skinTex',
     'layout(set = 3, binding = 1) uniform sampler2D skinTex'),
]


def sources(reborn, source, modules):
    """The modules NativeXRenderer compiles from one file: (name, stage, GLSL text)."""
    found = raw_strings((reborn / NXR / 'src' / source).read_text(encoding='utf-8'), source)
    out = []
    for name, stage, parts in modules:
        if isinstance(parts, str):  # a file of shaders/, with the noises of kStorm
            text = (HERE / 'shaders' / parts).read_text(encoding='utf-8')
            if text.count('\n//@noise\n') != 1 or found['kStorm'].count('struct Storm') != 1:
                sys.exit(f'shaders.py: {parts}: no place for the noises, or none in {source}')
            out.append((name, stage, text.replace('//@noise\n', found['kStorm'].partition('struct Storm')[0].lstrip())))
            continue
        for part in parts:
            if part not in found:
                sys.exit(f'shaders.py: {source} has no {part}')
        text = ''.join(found[part] for part in parts)
        for module, old, new in CHANGES:
            if module != name:
                continue
            if text.count(old) != 1:
                sys.exit(f'shaders.py: {source} {name}: "{old}" is not there once')
            text = text.replace(old, new)
        out.append((name, stage, text))
    return out


def compile_all(validator, modules, work):
    work.mkdir(parents=True, exist_ok=True)
    words = {}
    flags = draw_run().GLSLANG_FLAGS
    for name, stage, text in modules:
        source = work / f'{name}.{stage}'
        source.write_text(text, encoding='utf-8')
        spv = work / f'{name}.spv'
        result = subprocess.run([str(validator)] + flags + ['-o', str(spv), str(source)], capture_output=True,
                                text=True)
        if result.returncode:
            sys.stderr.write(result.stdout + result.stderr)
            sys.exit(f'shaders.py: {name} did not compile')
        data = spv.read_bytes()
        words[name] = [int.from_bytes(data[i:i + 4], 'little') for i in range(0, len(data), 4)]
    return words, flags


def spirv_inc(what, source, modules, words, flags):
    lines = [f'// The SPIR-V of {what}. Written by shaders.py with our glslang',
             '// (glslangValidator %s) from NativeXRenderer\'s shader text in local/%s. Not edited by hand:' % (' '.join(flags), REBORN),
             '// shaders.py fails when it differs from what the sources compile to.',
             NOTICE % source, '']
    for name, stage, _ in modules:
        lines.append(f'// {name} ({stage})')
        lines.append(f'const uint32_t kSpv_{name}[] = {{')
        w = words[name]
        for i in range(0, len(w), 8):
            lines.append('    ' + ', '.join('0x%08X' % x for x in w[i:i + 8]) + ',')
        lines.append('};')
        lines.append('')
    return '\n'.join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--write', action='store_true', help='write the file instead of checking it')
    args = ap.parse_args()
    root = copy_root()
    validator = draw_run().glslang_validator()
    bad = 0
    count = 0
    for out_name, source, what, group in GROUPS:
        modules = sources(root, source, group)
        words, flags = compile_all(validator, modules, ROOT / 'build' / 'T-0214' / 'shaders')
        path = HERE / out_name
        text = spirv_inc(what, source, modules, words, flags) + '\n'
        count += len(modules)
        if args.write:
            path.write_text(text, encoding='utf-8', newline='\n')
            print(f'{path.name}: written')
        elif not path.exists() or path.read_text(encoding='utf-8') != text:
            print(f'{path.name}: differs from what the sources give (run with --write)')
            bad += 1
        else:
            print(f'{path.name}: the same as the sources give')
    print(f'{count} modules')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
