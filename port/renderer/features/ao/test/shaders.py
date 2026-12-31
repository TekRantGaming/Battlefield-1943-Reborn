"""The SPIR-V of the ambient occlusion and the global illumination (task T-0212), and its check.

  python -I port/renderer/features/ao/test/shaders.py [--take] [--write]

Each program is put together as NativeXRenderer puts it together (gtao.cpp and ssgi.cpp, Initialize and
CreateComputePass): "#version 450", the program's defines, the common part, then the pass's own part, from the files
in ../shaders. They are compiled with our glslang (port/third_party/glslang, the version NativeXRenderer compiles with)
for Vulkan 1.1 (SPIR-V 1.3, as its CompileGlsl).

Checks, each a failure when it does not hold:
  1. ../src/gtao_spirv.inc, ../src/ssgi_spirv.inc, ../src/first_spirv.inc, ../src/keepout_spirv.inc are what the files
     compile to (--write writes them; several files to keep each under the repository's size limit).
  2. Every program put together from NativeXRenderer's own strings (gtao_shaders.h and ssgi_shaders.h in the main
     checkout's local/reborn-0814, read at run time and never committed) compiles to the same words as ours. Not
     keep_out_ps, which is ours: NativeXRenderer's pixel shader for its mask is a part of its draw path. Nor those of
     FIRST: another form of the same reckoning, which ../game/test/test_programs.cpp compares by its numbers.
What CHANGED says of a part is done to both texts before they are compiled: it is all that ours has otherwise.
--take writes ../shaders again from those strings first (for a new version of Reborn).
"""
import argparse
import importlib.util
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
AO = HERE.parent
ROOT = HERE.parents[4]
sys.path.insert(0, str(ROOT / 'scripts'))
import bflib  # noqa: E402

NXR = 'bf/third_party/native-x-renderer/src'
SLICES = '#define GTAO_SLICES %d\n#define GTAO_STEPS %d\n'

# (array name, stage, defines, [parts]): a part is a file of ../shaders without its extension; NativeXRenderer's
# raw strings have the same names (gtao_common is gtao_shaders.h's kCommon, and so on).
PROGRAMS = [
    ('kGtaoPrepare', 'comp', '', ['gtao_common', 'gtao_prepare']),
    ('kGtaoPrefilter', 'comp', '', ['gtao_common', 'gtao_prefilter']),
    ('kGtaoNormals', 'comp', '', ['gtao_common', 'gtao_normals']),
    ('kGtaoSmoothH', 'comp', '#define GTAO_SMOOTH_DIR ivec2(1, 0)\n', ['gtao_common', 'gtao_smooth']),
    ('kGtaoSmoothV', 'comp', '#define GTAO_SMOOTH_DIR ivec2(0, 1)\n', ['gtao_common', 'gtao_smooth']),
    ('kGtaoMainLow', 'comp', SLICES % (2, 2), ['gtao_common', 'gtao_main']),
    ('kGtaoMainMedium', 'comp', SLICES % (3, 3), ['gtao_common', 'gtao_main']),
    ('kGtaoMainHigh', 'comp', SLICES % (9, 3), ['gtao_common', 'gtao_main']),
    ('kGtaoDenoise', 'comp', '#define GTAO_DENOISE_FINAL 0\n', ['gtao_common', 'gtao_denoise']),
    ('kGtaoDenoiseLast', 'comp', '#define GTAO_DENOISE_FINAL 1\n', ['gtao_common', 'gtao_denoise']),
    ('kGtaoOutput', 'comp', '', ['gtao_common', 'gtao_output']),
    ('kGtaoTemporal', 'comp', '', ['gtao_common', 'gtao_temporal']),
    ('kGtaoApplyVs', 'vert', None, ['gtao_apply_vs']),
    ('kGtaoApplyPs', 'frag', '', ['gtao_common', 'gtao_apply_ps']),
    ('kSsgiPrepare', 'comp', '', ['ssgi_common', 'ssgi_prepare']),
    ('kSsgiPrefilter', 'comp', '', ['ssgi_common', 'ssgi_prefilter']),
    ('kSsgiNormals', 'comp', '', ['ssgi_common', 'ssgi_normals']),
    ('kSsgiRadiance', 'comp', '', ['ssgi_common', 'ssgi_radiance']),
    ('kSsgiGather', 'comp', '', ['ssgi_common', 'ssgi_gather']),
    ('kSsgiTemporal', 'comp', '', ['ssgi_common', 'ssgi_temporal']),
    ('kSsgiDenoise', 'comp', '', ['ssgi_common', 'ssgi_denoise']),
    ('kSsgiCompositeVs', 'vert', None, ['ssgi_composite_vs']),
    ('kSsgiCompositePs', 'frag', '', ['ssgi_common', 'ssgi_composite_ps']),
]
# Programs of our own: no string of NativeXRenderer's to compare with.
OWN = [
    ('kKeepOutPs', 'frag', '', ['keep_out_ps']),
]
# Our own form of some of them, that a card can work through faster: the reads that need not wait for each other come
# first, and the compiler knows the loops' ends. The same numbers (../game/test/test_programs.cpp compares them with
# NativeXRenderer's on a card). (name, stage, defines, parts, the program it stands for, the constants it is made for as
# ":step" or ":step:quality", 0: any)
COUNTS = '#define SSGI_SLICES %du\n#define SSGI_STEPS %du\n'  # of Ssgi::level_for
UNROLL = '#extension GL_EXT_control_flow_attributes : require\n'
FIRST = [
    ('kSsgiRadianceStep1', 'comp', UNROLL + '#define SSGI_STEP 1\n', ['ssgi_common', 'ssgi_radiance_first'],
     'kSsgiRadiance', ':1'),
    ('kSsgiRadianceStep2', 'comp', UNROLL + '#define SSGI_STEP 2\n', ['ssgi_common', 'ssgi_radiance_first'],
     'kSsgiRadiance', ':2'),
    ('kSsgiGatherLow', 'comp', COUNTS % (1, 5), ['ssgi_common', 'ssgi_gather_first'], 'kSsgiGather', ':0:1'),
    ('kSsgiGatherMedium', 'comp', COUNTS % (2, 6), ['ssgi_common', 'ssgi_gather_first'], 'kSsgiGather', ':0:2'),
    ('kSsgiGatherHigh', 'comp', COUNTS % (4, 10), ['ssgi_common', 'ssgi_gather_first'], 'kSsgiGather', ':0:3'),
    ('kSsgiDenoise3', 'comp', UNROLL, ['ssgi_common', 'ssgi_denoise_first'], 'kSsgiDenoise', ':0:1'),
    ('kSsgiDenoise5', 'comp', UNROLL, ['ssgi_common', 'ssgi_denoise_shared'], 'kSsgiDenoise', ':0:3'),
]
FIRST_AO = [
    ('kGtaoPrefilterFirst', 'comp', '', ['gtao_common', 'gtao_stored', 'gtao_prefilter_first'], 'kGtaoPrefilter', None),
    ('kGtaoNormalsFirst', 'comp', '', ['gtao_common', 'gtao_stored', 'gtao_normals_first'], 'kGtaoNormals', None),
    ('kGtaoSmoothHFirst', 'comp', UNROLL + '#define GTAO_SMOOTH_DIR ivec2(1, 0)\n', ['gtao_common', 'gtao_smooth_first'],
     'kGtaoSmoothH', ''),
    ('kGtaoSmoothVFirst', 'comp', UNROLL + '#define GTAO_SMOOTH_DIR ivec2(0, 1)\n', ['gtao_common', 'gtao_smooth_first'],
     'kGtaoSmoothV', ''),
    ('kGtaoSmoothHRow', 'comp', UNROLL + '#define GTAO_SMOOTH_ALONG 0\n', ['gtao_common', 'gtao_smooth_row'],
     'kGtaoSmoothH', ''),
    ('kGtaoSmoothVRow', 'comp', UNROLL + '#define GTAO_SMOOTH_ALONG 1\n', ['gtao_common', 'gtao_smooth_row'],
     'kGtaoSmoothV', ''),
    ('kGtaoMainLowFirst', 'comp', UNROLL + SLICES % (2, 2), ['gtao_common', 'gtao_main_first'], 'kGtaoMainLow', ''),
    ('kGtaoMainMediumFirst', 'comp', UNROLL + SLICES % (3, 3), ['gtao_common', 'gtao_main_first'], 'kGtaoMainMedium',
     ''),
    ('kGtaoMainHighFirst', 'comp', UNROLL + SLICES % (9, 3), ['gtao_common', 'gtao_main_first'], 'kGtaoMainHigh', ''),
    ('kGtaoDenoiseFirst', 'comp', '#define GTAO_DENOISE_FINAL 0\n', ['gtao_common', 'gtao_denoise_8'], 'kGtaoDenoise',
     ''),
    ('kGtaoDenoiseLastFirst', 'comp', '#define GTAO_DENOISE_FINAL 1\n', ['gtao_common', 'gtao_denoise_16'],
     'kGtaoDenoiseLast', ''),
    ('kGtaoOutputFirst', 'comp', '', ['gtao_common', 'gtao_output_16'], 'kGtaoOutput', ''),
    # The last blur and the output at full size in one: no twin among NativeXRenderer's, test_effects.cpp looks at it.
    ('kGtaoDenoiseOutput', 'comp', '#define GTAO_DENOISE_FINAL 1\n', ['gtao_common', 'gtao_stored',
                                                                       'gtao_denoise_output'], None, None),
]
ALSO = ['kSsgiDenoise=kSsgiDenoise3:0:2']  # more constants that one of them is made for
# And the light's last pass for a target that goes on with another image (Targets::pass_beside): it writes every pixel, as
# NativeXRenderer's does with kk_Extra.x at 1, and reads a picture that nobody writes meanwhile.
BESIDE = [
    ('kSsgiCompositeBeside', 'frag', '', ['ssgi_common', 'ssgi_composite_beside']),
]
# Parts that are another one with other words, each word for word: {part: (the other, [(its words, ours)])}.
DERIVED = {
    # The scene's depth is read where it is, not out of a copy (gtao_stored).
    'gtao_prefilter_first': ('gtao_prefilter', [
        ('layout(set = 0, binding = 1) uniform sampler2D g_srcRawDepth;\n', ''),
        ('vec4 depths4 = textureGatherOffset(g_srcRawDepth, vec2(pixCoord) * consts.ViewportPixelSize, ivec2(1, 1));',
         'ivec2 at = ivec2(pixCoord);\n'
         '  vec4 depths4 = vec4(Stored(at + ivec2(0, 1)), Stored(at + ivec2(1, 1)), Stored(at + ivec2(1, 0)), Stored(at));'),
    ]),
    'gtao_normals_first': ('gtao_normals', [
        ('layout(set = 0, binding = 1) uniform sampler2D g_srcRawDepth;\n', ''),
        ('vec4 valuesUL = textureGather(g_srcRawDepth, vec2(pixCoord) * consts.ViewportPixelSize);\n'
         '  vec4 valuesBR = textureGatherOffset(g_srcRawDepth, vec2(pixCoord) * consts.ViewportPixelSize, ivec2(1, 1));',
         'ivec2 at = ivec2(pixCoord);\n'
         '  vec3 valuesUL = vec3(Stored(at - ivec2(1, 0)), Stored(at), Stored(at - ivec2(0, 1)));\n'
         '  vec3 valuesBR = vec3(Stored(at + ivec2(0, 1)), 0.0, Stored(at + ivec2(1, 0)));'),
    ]),
    # Pictures of 8 and 16 bits for numbers that fit.
    'gtao_denoise_8': ('gtao_denoise', [('layout(set = 0, binding = 3, r32ui)', 'layout(set = 0, binding = 3, r8ui)')]),
    'gtao_denoise_16': ('gtao_denoise', [('layout(set = 0, binding = 3, r32ui)', 'layout(set = 0, binding = 3, r16ui)')]),
    'gtao_output_16': ('gtao_output', [('layout(set = 0, binding = 4, r32f)', 'layout(set = 0, binding = 4, r16)')]),
    'gtao_denoise_output': ('gtao_denoise', [
        ('layout(set = 0, binding = 1) uniform usampler2D g_srcWorkingAOTerm;',
         'layout(set = 0, binding = 2) uniform usampler2D g_srcWorkingAOTerm;'),
        ('layout(set = 0, binding = 2) uniform sampler2D g_srcWorkingEdges;',
         'layout(set = 0, binding = 3) uniform sampler2D g_srcWorkingEdges;'),
        ('layout(set = 0, binding = 3, r32ui) uniform writeonly uimage2D g_outFinalAOTerm;',
         'layout(set = 0, binding = 4, r16) uniform writeonly image2D g_outOcclusion;'),
        ('imageStore(g_outFinalAOTerm, ivec2(pixCoord), uvec4(uint(outputValue * 255.0 + 0.5)));',
         '// gtao_output.glsl at full size.\n'
         '  ivec2 id = ivec2(pixCoord);\n'
         '  if (any(greaterThanEqual(id, kk_Source.zw))) return;\n'
         '  float stored = texelFetch(g_srcSceneDepth, kk_Source.xy + id, 0).x;\n'
         '  float ao = 1.0;\n'
         '  if (!IsSky(stored)) {\n'
         '    ao = float(uint(outputValue * 255.0 + 0.5)) / 255.0;\n'
         '    if (kk_Fade.x > 0.0) {\n'
         '      ao = mix(1.0, ao, clamp(1.0 - XeGTAO_ScreenSpaceToViewSpaceDepth(stored, g_GTAOConsts) / kk_Fade.x, 0.0, 1.0));\n'
         '    }\n'
         '  }\n'
         '  imageStore(g_outOcclusion, id, vec4(clamp(ao, 0.0, 1.0)));'),
    ]),
    'ssgi_gather_first': ('ssgi_gather', [
        ('slice < sliceCount;', 'slice < SSGI_SLICES;'),
        ('s < stepCount;', 's < SSGI_STEPS;'),
        # The light there is read together with the normal, not after it.
        ('        vec3 Ns = LoadNormalAt(ivec2(sp));\n',
         '        float spacing = 2.0 * sqrt(offsetLength * radiusPx) / float(stepCount);\n'
         '        float rmip = clamp(log2(max(spacing * 0.5, 1.0)), 0.0, maxMip);\n'
         '        vec3 seen = textureLod(g_srcRadiance, suv, rmip).rgb;\n'
         '        vec3 Ns = LoadNormalAt(ivec2(sp));\n'),
        ('spacing there, so a far sample stands for the surfaces around it.\n'
         '        float spacing = 2.0 * sqrt(offsetLength * radiusPx) / float(stepCount);\n'
         '        float rmip = clamp(log2(max(spacing * 0.5, 1.0)), 0.0, maxMip);\n'
         '        vec3 L = SsgiFinite(vec4(textureLod(g_srcRadiance, suv, rmip).rgb, 0.0)).rgb;\n',
         'spacing there, so a far sample stands for the surfaces around it.\n'
         '        vec3 L = SsgiFinite(vec4(seen, 0.0)).rgb;\n'),
    ]),
    'ssgi_composite_beside': ('ssgi_composite_ps', [  # the words of CHANGED back again
        ('layout(input_attachment_index = 0, set = 0, binding = 1) uniform subpassInput g_srcSceneCopy;',
         'layout(set = 0, binding = 1) uniform sampler2D g_srcSceneCopy;'),
        ('subpassLoad(g_srcSceneCopy)', 'texelFetch(g_srcSceneCopy, p, 0)'),
        ('bool rewrite = (int(kk_Extra.x + 0.5) & 1) != 0;', 'const bool rewrite = true;'),
    ]),
}
# The parts that we compile with other words, each word for word: {part: [(NativeXRenderer's, ours)]}.
CHANGED = {
    # The scene's colour is the target that the pass draws into. NativeXRenderer copies the whole picture and reads the
    # copy; ours reads the pixel itself before it writes it (Slot::kInput).
    'ssgi_composite_ps': [
        ('layout(set = 0, binding = 1) uniform sampler2D g_srcSceneCopy;',
         'layout(input_attachment_index = 0, set = 0, binding = 1) uniform subpassInput g_srcSceneCopy;'),
        ('texelFetch(g_srcSceneCopy, p, 0)', 'subpassLoad(g_srcSceneCopy)'),
    ],
}
GLSLANG_FLAGS = ['-V', '--target-env', 'vulkan1.1']


def draw_test():
    spec = importlib.util.spec_from_file_location('draw_test_run', ROOT / 'port' / 'renderer' / 'draw' / 'test' /
                                                  'run.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def source(defines, parts, text_of):
    """The program as NativeXRenderer's Initialize puts it together; a vertex shader carries its own version."""
    body = ''
    for part in parts:
        base, words = DERIVED.get(part, (part, []))
        text = text_of(base)
        for theirs, ours in CHANGED.get(base, []) + words:
            if theirs not in text:
                sys.exit('shaders.py: %s no longer holds "%s"' % (part, theirs))
            text = text.replace(theirs, ours)
        body += text
    return body if defines is None else '#version 450\n' + defines + body


def compile_all(validator, out, text_of, tag, programs):
    import subprocess
    words = {}
    folder = out / tag
    folder.mkdir(parents=True, exist_ok=True)
    for name, stage, defines, parts in programs:
        glsl = folder / ('%s.%s' % (name, stage))
        glsl.write_text(source(defines, parts, text_of), encoding='utf-8', newline='\n')
        spv = folder / (name + '.spv')
        result = subprocess.run([str(validator)] + GLSLANG_FLAGS + ['-o', str(spv), str(glsl)], capture_output=True,
                                text=True)
        if result.returncode:
            sys.stderr.write(result.stdout + result.stderr)
            sys.exit('shaders.py: %s did not compile (%s)' % (name, tag))
        data = spv.read_bytes()
        words[name] = [int.from_bytes(data[i:i + 4], 'little') for i in range(0, len(data), 4)]
    return words


# The files of ../src: what is in it, whose it is, its programs.
FILES = {
    'gtao_spirv.inc': ('the ambient occlusion programs', 'gtao', [r for r in PROGRAMS if r[0].startswith('kGtao')]),
    'ssgi_spirv.inc': ('the global illumination programs', 'ssgi', [r for r in PROGRAMS if r[0].startswith('kSsgi')]),
    'first_spirv.inc': ('our own form of some global illumination programs', 'ssgi', [r[:4] for r in FIRST] + BESIDE),
    'gtao_first_spirv.inc': ('our own form of some ambient occlusion programs', 'gtao', [r[:4] for r in FIRST_AO]),
    'keepout_spirv.inc': ('the keep out mask programs', 'keep_out', OWN),
}


def inc_text(words, what, code, programs):
    lines = ['// The SPIR-V of %s (../shaders), for %s.cpp.' % (what, code),
             '// Written by test/shaders.py --write with our glslang (glslangValidator %s). Not edited by'
             % ' '.join(GLSLANG_FLAGS),
             '// hand: shaders.py fails when it differs from what the shaders compile to.']
    for name, stage, defines, parts in programs:
        w = words[name]
        lines.append('')
        lines.append('// %s: %s' % (stage, ' + '.join(parts)))
        lines.append('const uint32_t %s[] = {' % name)
        for i in range(0, len(w), 8):
            lines.append('    ' + ', '.join('0x%08X' % v for v in w[i:i + 8]) + ',')
        lines.append('};')
    return '\n'.join(lines) + '\n'


def nxr_strings():
    """NativeXRenderer's raw strings, by our file names."""
    src = Path(bflib.main_root()) / 'local' / 'reborn-0814' / NXR
    strings = {}
    for prefix, header in (('gtao', 'gtao_shaders.h'), ('ssgi', 'ssgi_shaders.h')):
        text = (src / header).read_text(encoding='utf-8')
        for m in re.finditer(r'constexpr const char\* k(\w+) = R"GLSL\((.*?)\)GLSL";', text, re.S):
            name = re.sub(r'(?<!^)([A-Z])', r'_\1', m.group(1)).lower()
            name = {'apply_v_s': 'apply_vs', 'apply_p_s': 'apply_ps', 'composite_v_s': 'composite_vs',
                    'composite_p_s': 'composite_ps'}.get(name, name)
            strings['%s_%s' % (prefix, name)] = m.group(2)
    return strings


def both_forms():
    """For ../game/test: the folder with the SPIR-V of both (nxr/, ours/), and each program of FIRST with its twin."""
    strings = nxr_strings()
    validator = draw_test().glslang_validator()
    out = ROOT / 'build' / 'T-0212' / 'shaders'
    compile_all(validator, out, own_text, 'ours', [row[:4] for row in FIRST + FIRST_AO])
    compile_all(validator, out, lambda p: strings[p], 'nxr', [row for row in PROGRAMS if row[1] == 'comp'])
    return out, ['%s=%s%s' % (theirs, name, made_for) for name, _, _, _, theirs, made_for in FIRST + FIRST_AO
                 if made_for is not None] + ALSO


def own_text(part):
    return (AO / 'shaders' / (part + '.glsl')).read_text(encoding='utf-8')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--write', action='store_true', help='write the files of ../src')
    ap.add_argument('--take', action='store_true', help='write ../shaders from NativeXRenderer\'s strings first')
    args = ap.parse_args()
    strings = nxr_strings()
    if args.take:
        for part in sorted({p for _, _, _, parts in PROGRAMS for p in parts}):
            path = AO / 'shaders' / (part + '.glsl')
            if path.read_text(encoding='utf-8') != strings[part]:
                path.write_text(strings[part], encoding='utf-8', newline='\n')
                print('shaders.py: took %s' % path.name)
    run = draw_test()
    validator = run.glslang_validator()
    out = ROOT / 'build' / 'T-0212' / 'shaders'
    ours = compile_all(validator, out, own_text, 'ours', PROGRAMS + OWN + [row[:4] for row in FIRST + FIRST_AO] + BESIDE)
    failed = 0
    for file, (what, code, programs) in FILES.items():
        path = AO / 'src' / file
        text = inc_text(ours, what, code, programs)
        same = path.exists() and path.read_text(encoding='utf-8') == text
        if args.write and not same:
            path.write_text(text, encoding='utf-8', newline='\n')
            print('shaders.py: wrote %s' % path.name)
            continue
        print('ao shaders: %s' % ('src/%s is what the shaders compile to' % path.name if same else
                                  'FAIL src/%s differs (shaders.py --write)' % path.name))
        failed += not same
    missing = sorted({p for _, _, _, parts in PROGRAMS for p in parts} - set(strings))
    if missing:
        print('FAIL NativeXRenderer has no string for: %s' % ', '.join(missing))
        return 1
    theirs = compile_all(validator, out, lambda p: strings[p], 'nxr', PROGRAMS)
    parts_of = {name: parts for name, _, _, parts in PROGRAMS}
    for name, _, _, _ in PROGRAMS:
        equal = ours[name] == theirs[name]
        failed += not equal
        changed = ' but for what CHANGED says' if any(p in CHANGED for p in parts_of[name]) else ''
        print('%s: %d words, %s%s' % (name, len(ours[name]), 'the same as NativeXRenderer\'s' if equal else
                                       'FAIL not the same as NativeXRenderer\'s', changed))
    print('ao shaders: %s' % ('pass' if not failed else 'FAIL %d' % failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
