"""The shaders of the motion blur and of the depth of field while aiming, compiled, and their check.

  python -I port/renderer/features/motion/shaders.py            check (below)
  python -I port/renderer/features/motion/shaders.py --write    write the two compiled files
  python -I port/renderer/features/motion/shaders.py --take     write the shaders from NativeXRenderer's text first

The shaders are in shaders/ here and in ../dof/shaders. They are NativeXRenderer's (motion_blur.cpp, dof.cpp and draw.cpp
of 0.4.8.14, MIT, Copyright (c) 2026 Gustavo Garcia) with one change: the constants come as push constants, not as a
uniform buffer, so a pass needs no buffer. depth_copy_ps is ours. They are compiled with our glslang
(port/third_party/glslang, the version NativeXRenderer compiles with), for Vulkan 1.1 as its CompileGlsl does.

The check fails when
  1. motion_spirv.inc or ../dof/dof_spirv.inc is not what the shaders compile to, or
  2. a shader is not what NativeXRenderer's own text gives with that change (local/reborn-0814, never committed).
"""
import argparse
import importlib.util
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
DOF = HERE.parent / 'dof'
ROOT = HERE.parents[3]
sys.path.insert(0, str(ROOT / 'scripts'))
import bflib  # noqa: E402

NXR = Path(bflib.main_root()) / 'local' / 'reborn-0814' / 'bf' / 'third_party' / 'native-x-renderer' / 'src'

# (array, stage, the files it is put together from), for each compiled file.
FILES = [
    (HERE / 'motion_spirv.inc', 'the motion blur (shaders/), for motion_blur.cpp and screen_passes.cpp', HERE / 'shaders', [
        ('kScreenVs', 'vert', ['screen_vs']),
        ('kVelocityPs', 'frag', ['blur_constants', 'velocity_ps']),
        ('kBlurPs', 'frag', ['blur_constants', 'blur_ps']),
        ('kMovedPs', 'frag', ['moved_ps']),
        ('kDepthCopyPs', 'frag', ['depth_copy_ps']),
    ]),
    (DOF / 'dof_spirv.inc', 'the depth of field while aiming (shaders/), for depth_of_field.cpp', DOF / 'shaders', [
        ('kDofHalfPs', 'frag', ['dof_common', 'half_ps']),
        ('kDofGatherPs', 'frag', ['dof_common', 'gather_ps']),
        ('kDofFillPs', 'frag', ['dof_common', 'fill_ps']),
        ('kDofCompositePs', 'frag', ['dof_common', 'composite_ps']),
    ]),
]
OWN = {'depth_copy_ps'}  # not NativeXRenderer's


def draw_test():
    path = ROOT / 'port' / 'renderer' / 'draw' / 'test' / 'run.py'
    spec = importlib.util.spec_from_file_location('draw_test_run', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def push(text, block):
    """The constant block as push constants."""
    head = 'layout(std140, set = 0, binding = 0) uniform ' + block
    if text.count(head) != 1:
        sys.exit('shaders.py: no "%s" in NativeXRenderer\'s text' % head)
    return text.replace(head, 'layout(push_constant, std140) uniform ' + block)


def reference():
    """Our shader files as NativeXRenderer's text gives them."""
    strings = {}
    for name in ('motion_blur.cpp', 'dof.cpp'):
        text = (NXR / name).read_text(encoding='utf-8')
        found = dict(re.findall(r'constexpr const char\* (k\w+) = R"\((.*?)\)";', text, re.S))
        strings[name] = found
    blur, dof = strings['motion_blur.cpp'], strings['dof.cpp']
    if blur['kVS'] != dof['kVS']:
        sys.exit('shaders.py: the two vertex shaders of NativeXRenderer differ now')
    if blur['kVelocityPS1'] != blur['kBlurPS1']:
        sys.exit('shaders.py: the heads of the two blur shaders differ now')
    draw = (NXR / 'draw.cpp').read_text(encoding='utf-8')
    at = draw.index('RefCntAutoPtr<IShader> CreateMotionPixelShader(IRenderDevice* device) {')
    moved = draw[draw.index('"#version 450', at):draw.index(';\n  RefCntAutoPtr<IShader> shader;', at)]
    moved = moved.replace('std::to_string(ShaderCache::kMotionPreviousLocation)', '"24"')
    moved = moved.replace('std::to_string(ShaderCache::kMotionCurrentLocation)', '"25"')
    moved = ''.join(re.findall(r'"((?:[^"\\]|\\.)*)"', moved)).replace('\\n', '\n')
    head = 'layout(set = 0, binding = 0) uniform XeMotionConstants'
    if moved.count(head) != 1:
        sys.exit('shaders.py: the motion pixel shader has another constant block now')
    return {
        'screen_vs': blur['kVS'],
        'blur_constants': push(blur['kBlurPS1'] + blur['kConstants'], 'BlurConstants'),
        'velocity_ps': blur['kVelocityPS2'],
        'blur_ps': blur['kBlurPS2'],
        'moved_ps': moved.replace(head, 'layout(push_constant, std140) uniform XeMotionConstants'),
        'dof_common': push(dof['kConstants'], 'DofConstants'),
        'half_ps': dof['kPrepPS'],
        'gather_ps': dof['kGatherPS'],
        'fill_ps': dof['kFillPS'],
        'composite_ps': dof['kCompositePS'],
    }


def compile_program(validator, flags, out, name, stage, text):
    glsl = out / ('%s.%s' % (name, stage))
    glsl.write_text(text, encoding='utf-8', newline='\n')
    spv = out / (name + '.spv')
    result = subprocess.run([str(validator)] + flags + ['-o', str(spv), str(glsl)], capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        sys.exit('shaders.py: %s did not compile' % name)
    data = spv.read_bytes()
    return [int.from_bytes(data[i:i + 4], 'little') for i in range(0, len(data), 4)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--write', action='store_true', help='write the compiled files')
    ap.add_argument('--take', action='store_true', help='write the shaders from NativeXRenderer\'s text first')
    args = ap.parse_args()
    want = reference()
    failed = 0
    run = draw_test()
    validator, flags = run.glslang_validator(), run.GLSLANG_FLAGS
    out = ROOT / 'build' / 'temporal' / 'shaders'
    out.mkdir(parents=True, exist_ok=True)
    for path, what, folder, programs in FILES:
        lines = ['// The SPIR-V of %s.' % what,
                 '// Written by features/motion/shaders.py --write with our glslang (glslangValidator %s). Not edited'
                 % ' '.join(flags),
                 '// by hand: the script fails when it differs from what the shaders compile to. NativeXRenderer (MIT),',
                 '// Copyright (c) 2026 Gustavo Garcia: ../motion/LICENSE-NativeXRenderer.' if folder != HERE / 'shaders' else
                 '// Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer.']
        for name, stage, parts in programs:
            text = ''
            for part in parts:
                file = folder / (part + '.glsl')
                if part not in OWN:
                    if args.take:
                        file.parent.mkdir(parents=True, exist_ok=True)
                        file.write_text(want[part], encoding='utf-8', newline='\n')
                    same = file.exists() and file.read_text(encoding='utf-8') == want[part]
                    if not same:
                        print('shaders.py: FAIL %s is not what NativeXRenderer\'s text gives (--take)' % file.name)
                        failed += 1
                text += file.read_text(encoding='utf-8')
            words = compile_program(validator, flags, out, name, stage, text)
            lines += ['', '// %s: %s' % (stage, ' + '.join(parts)), 'const uint32_t %s[] = {' % name]
            lines += ['    ' + ', '.join('0x%08X' % v for v in words[i:i + 8]) + ',' for i in range(0, len(words), 8)]
            lines.append('};')
        text = '\n'.join(lines) + '\n'
        if args.write:
            path.write_text(text, encoding='utf-8', newline='\n')
            print('shaders.py: wrote %s' % path.name)
        elif not path.exists() or path.read_text(encoding='utf-8') != text:
            print('shaders.py: FAIL %s is not what the shaders compile to (--write)' % path.name)
            failed += 1
        else:
            print('shaders.py: %s is what the shaders compile to, %d programs' % (path.name, len(programs)))
    print('shaders.py: %s' % ('pass' if not failed else '%d failed' % failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
