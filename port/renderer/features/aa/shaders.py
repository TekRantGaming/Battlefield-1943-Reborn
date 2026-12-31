"""The SPIR-V and the lookup textures of the post antialiasing on our layer (task T-0211).

  python -I port/renderer/features/aa/shaders.py            check: the committed files are what the sources give
  python -I port/renderer/features/aa/shaders.py --write    write them

The shaders are NativeXRenderer's (Reborn v0.4.8.14 in the main checkout's local/reborn-0814, MIT, Copyright (c) 2026
Gustavo Garcia), put together as its aa.cpp puts them together at its start (SmaaShader, FxaaShader, CreateCompute,
OutputPass), with its third party code: SMAA (thirdparty/smaa, MIT style, Jorge Jimenez and others) and its GLSL port
of Intel's CMAA 2 (src/cmaa_shaders.h, Apache 2.0, Copyright (c) 2018 Intel Corporation). They are taken from the text
in local/ at this script's run and compiled with our glslang (port/third_party/glslang, the version NativeXRenderer
links) for Vulkan 1.1, as NativeXRenderer's CompileGlsl does.

Written: aa_spirv.inc (every distinct module once) and smaa_lookup.inc (SMAA's area and search textures, from its
AreaTex.h and SearchTex.h). Nothing of local/ is committed but these compiled forms, with the notices.
"""
import argparse
import hashlib
import importlib.util
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
DRAW_RUN = ROOT / 'port' / 'renderer' / 'draw' / 'test' / 'run.py'
NXR = Path('bf') / 'third_party' / 'native-x-renderer'
PRESETS = ['LOW', 'MEDIUM', 'HIGH', 'ULTRA']

NOTICE = """// SMAA (thirdparty/smaa of NativeXRenderer): Copyright (C) 2013 Jorge Jimenez, Jose I. Echevarria, Belen Masia,
// Fernando Navarro and Diego Gutierrez. Its licence (MIT style) is kept in full in
// port/renderer/features/aa/LICENSE-SMAA.txt.
// CMAA 2: Copyright (c) 2018 Intel Corporation (Filip Strugar), Apache License 2.0
// (https://www.apache.org/licenses/LICENSE-2.0); the GLSL port is NativeXRenderer's (src/cmaa_shaders.h).
// NativeXRenderer: MIT, Copyright (c) 2026 Gustavo Garcia."""


def main_root():
    sys.path.insert(0, str(ROOT / 'scripts'))
    import bflib  # noqa: E402
    return Path(bflib.main_root())


def draw_run():
    spec = importlib.util.spec_from_file_location('draw_test_run', DRAW_RUN)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def raw_strings(text, where):
    """Every `constexpr const char* kName = R"(...)";` of a C++ file, by name."""
    found = {}
    for m in re.finditer(r'constexpr const char\* (k\w+) = R"\((.*?)\)";', text, re.S):
        found[m.group(1)] = m.group(2)
    if not found:
        sys.exit(f'shaders.py: no shader text in {where}')
    return found


def sources(reborn):
    """The modules NativeXRenderer compiles: (name, stage, GLSL text)."""
    nxr = reborn / NXR
    aa = raw_strings((nxr / 'src' / 'aa.cpp').read_text(encoding='utf-8'), 'aa.cpp')
    cmaa = raw_strings((nxr / 'src' / 'cmaa_shaders.h').read_text(encoding='utf-8'), 'cmaa_shaders.h')
    # Its bytes as they are (a comment has a byte that is not UTF-8), as CMake's file(READ) takes them for NativeXRenderer.
    smaa = (nxr / 'thirdparty' / 'smaa' / 'SMAA.hlsl').read_text(encoding='latin-1')
    need = ['kFullScreen', 'kConstants', 'kSmaaEdgesVS', 'kSmaaEdgesPS', 'kSmaaWeightsVS', 'kSmaaWeightsPS',
            'kSmaaBlendVS', 'kSmaaBlendPS', 'kFxaaVS', 'kFxaaPS']
    for name in need:
        if name not in aa:
            sys.exit(f'shaders.py: aa.cpp has no {name}')
    for name in ['kCmaaCommon', 'kCmaaEdgesCS', 'kCmaaArgsCS', 'kCmaaProcessCS', 'kCmaaApplyCS', 'kCmaaOutputPS']:
        if name not in cmaa:
            sys.exit(f'shaders.py: cmaa_shaders.h has no {name}')

    # aa.cpp SmaaShader: the preset, the half of SMAA.hlsl, the constants, the source, the full screen triangle.
    def smaa_shader(preset, vertex, body):
        text = ('#version 450\n#define SMAA_GLSL_4\n#define SMAA_PRESET_' + preset +
                '\n#define SMAA_RT_METRICS rt_metrics\n')
        text += '#define SMAA_INCLUDE_PS 0\n' if vertex else '#define SMAA_INCLUDE_VS 0\n'
        text += aa['kConstants'] + smaa + '\n'
        if vertex:
            text += aa['kFullScreen']
        return text + body

    # aa.cpp FxaaShader.
    def fxaa_shader(vertex):
        text = '#version 450\n' + aa['kConstants']
        return text + (aa['kFullScreen'] + aa['kFxaaVS'] if vertex else aa['kFxaaPS'])

    out = []
    for preset in PRESETS:
        p = preset.lower()
        out += [(f'smaa_{p}_edges_vs', 'vert', smaa_shader(preset, True, aa['kSmaaEdgesVS'])),
                (f'smaa_{p}_edges_ps', 'frag', smaa_shader(preset, False, aa['kSmaaEdgesPS'])),
                (f'smaa_{p}_weights_vs', 'vert', smaa_shader(preset, True, aa['kSmaaWeightsVS'])),
                (f'smaa_{p}_weights_ps', 'frag', smaa_shader(preset, False, aa['kSmaaWeightsPS'])),
                (f'smaa_{p}_blend_vs', 'vert', smaa_shader(preset, True, aa['kSmaaBlendVS'])),
                (f'smaa_{p}_blend_ps', 'frag', smaa_shader(preset, False, aa['kSmaaBlendPS']))]
    out += [('fxaa_vs', 'vert', fxaa_shader(True)), ('fxaa_ps', 'frag', fxaa_shader(False))]
    # CreateCompute: the common part before each body. OutputPass: FXAA's vertex shader and the output pixel shader.
    for name, key in (('cmaa_edges_cs', 'kCmaaEdgesCS'), ('cmaa_args_cs', 'kCmaaArgsCS'),
                      ('cmaa_process_cs', 'kCmaaProcessCS'), ('cmaa_apply_cs', 'kCmaaApplyCS')):
        out.append((name, 'comp', cmaa['kCmaaCommon'] + cmaa[key]))
    out.append(('cmaa_output_ps', 'frag', '#version 450\n' + cmaa['kCmaaOutputPS']))
    return out


def compile_all(validator, modules, work):
    work.mkdir(parents=True, exist_ok=True)
    words = {}
    flags = draw_run().GLSLANG_FLAGS
    for name, stage, text in modules:
        source = work / f'{name}.{stage}'
        source.write_text(text, encoding='latin-1')
        spv = work / f'{name}.spv'
        result = subprocess.run([str(validator)] + flags + ['-o', str(spv), str(source)], capture_output=True,
                                text=True)
        if result.returncode:
            sys.stderr.write(result.stdout + result.stderr)
            sys.exit(f'shaders.py: {name} did not compile')
        data = spv.read_bytes()
        words[name] = [int.from_bytes(data[i:i + 4], 'little') for i in range(0, len(data), 4)]
    return words, flags


def spirv_inc(modules, words, flags):
    lines = ['// The SPIR-V of the post antialiasing (aa.cpp). Written by shaders.py with our glslang',
             '// (glslangValidator %s) from NativeXRenderer\'s shader text in local/reborn-0814. Not edited by hand:' % ' '.join(flags),
             '// shaders.py fails when it differs from what the sources compile to.',
             NOTICE, '']
    # Each distinct module once; a name that compiles to words already written points at them.
    first = {}
    for name, stage, _ in modules:
        digest = hashlib.sha256(bytes(str(words[name]), 'ascii')).hexdigest()
        if digest in first:
            lines.append(f'// {name}: the same words as {first[digest]}')
            lines.append(f'#define kSpv_{name} kSpv_{first[digest]}')
            lines.append('')
            continue
        first[digest] = name
        lines.append(f'// {name} ({stage})')
        lines.append(f'const uint32_t kSpv_{name}[] = {{')
        w = words[name]
        for i in range(0, len(w), 8):
            lines.append('    ' + ', '.join('0x%08X' % x for x in w[i:i + 8]) + ',')
        lines.append('};')
        lines.append('')
    return '\n'.join(lines)


def byte_array(path, name):
    text = path.read_text(encoding='utf-8')
    m = re.search(r'static const unsigned char ' + name + r'\[\] = \{(.*?)\};', text, re.S)
    if not m:
        sys.exit(f'shaders.py: no {name} in {path.name}')
    return bytes(int(v, 16) for v in re.findall(r'0x([0-9A-Fa-f]{2})', m.group(1)))


def define(path, name):
    m = re.search(r'#define ' + name + r' (\d+)', path.read_text(encoding='utf-8'))
    if not m:
        sys.exit(f'shaders.py: no {name} in {path.name}')
    return int(m.group(1))


def lookup_inc(reborn):
    smaa = reborn / NXR / 'thirdparty' / 'smaa'
    area = byte_array(smaa / 'AreaTex.h', 'areaTexBytes')
    search = byte_array(smaa / 'SearchTex.h', 'searchTexBytes')
    aw, ah = define(smaa / 'AreaTex.h', 'AREATEX_WIDTH'), define(smaa / 'AreaTex.h', 'AREATEX_HEIGHT')
    sw, sh = define(smaa / 'SearchTex.h', 'SEARCHTEX_WIDTH'), define(smaa / 'SearchTex.h', 'SEARCHTEX_HEIGHT')
    if len(area) != aw * ah * 2 or len(search) != sw * sh:
        sys.exit('shaders.py: the lookup textures are not of their stated sizes')
    lines = ['// SMAA\'s area texture (RG8, rows top first) and search texture (R8), from its AreaTex.h and SearchTex.h',
             '// in NativeXRenderer\'s thirdparty/smaa. Written by shaders.py. Not edited by hand.',
             NOTICE, '',
             f'constexpr uint32_t kSmaaAreaWidth = {aw}, kSmaaAreaHeight = {ah};',
             f'constexpr uint32_t kSmaaSearchWidth = {sw}, kSmaaSearchHeight = {sh};', '']

    def array(name, data):
        out = [f'const uint8_t {name}[] = {{']
        for i in range(0, len(data), 24):
            out.append('    ' + ','.join('%d' % b for b in data[i:i + 24]) + ',')
        out.append('};')
        return out

    lines += array('kSmaaArea', area) + [''] + array('kSmaaSearch', search) + ['']
    return '\n'.join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--write', action='store_true', help='write the files instead of checking them')
    args = ap.parse_args()
    reborn = main_root() / 'local' / 'reborn-0814'
    if not (reborn / NXR / 'src' / 'aa.cpp').exists():
        sys.exit(f'shaders.py: no NativeXRenderer at {reborn / NXR}')
    validator = draw_run().glslang_validator()
    modules = sources(reborn)
    words, flags = compile_all(validator, modules, ROOT / 'build' / 'T-0211' / 'shaders')
    wanted = {HERE / 'aa_spirv.inc': spirv_inc(modules, words, flags) + '\n',
              HERE / 'smaa_lookup.inc': lookup_inc(reborn) + '\n'}
    bad = 0
    for path, text in wanted.items():
        if args.write:
            path.write_text(text, encoding='utf-8', newline='\n')
            print(f'{path.name}: written')
        elif not path.exists() or path.read_text(encoding='utf-8') != text:
            print(f'{path.name}: differs from what the sources give (run with --write)')
            bad += 1
        else:
            print(f'{path.name}: the same as the sources give')
    print(f'{len(modules)} modules, {len(set(str(w) for w in words.values()))} distinct')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
