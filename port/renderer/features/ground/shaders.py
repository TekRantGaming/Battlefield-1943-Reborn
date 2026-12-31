"""The shaders of the painted sign (shaders/, for sign.cpp), compiled, and their check.

  python -I port/renderer/features/ground/shaders.py            check: sign_spirv.inc is what the shaders compile to
  python -I port/renderer/features/ground/shaders.py --write    write it

Compiled with our glslang as the motion blur's are. The folder's other two .inc files are NativeXRenderer's as they came.
"""
import importlib.util
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def main():
    spec = importlib.util.spec_from_file_location('motion_shaders', HERE.parent / 'motion' / 'shaders.py')
    motion = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(motion)
    run = motion.draw_test()
    out = motion.ROOT / 'build' / 'ground' / 'shaders'
    out.mkdir(parents=True, exist_ok=True)
    lines = ['// The SPIR-V of the painted sign (shaders/), for sign.cpp. Written by features/ground/shaders.py --write. Not edited',
             '// by hand: the script fails when it differs from what the shaders compile to.']
    for name, stage, file in (('kSignVs', 'vert', 'sign_vs'), ('kSignPs', 'frag', 'sign_ps')):
        text = (HERE / 'shaders' / (file + '.glsl')).read_text(encoding='utf-8')
        words = motion.compile_program(run.glslang_validator(), run.GLSLANG_FLAGS, out, name, stage, text)
        lines += ['', 'const uint32_t %s[] = {' % name]
        lines += ['    ' + ', '.join('0x%08X' % v for v in words[i:i + 8]) + ',' for i in range(0, len(words), 8)]
        lines.append('};')
    text, path = '\n'.join(lines) + '\n', HERE / 'sign_spirv.inc'
    if '--write' in sys.argv:
        path.write_text(text, encoding='utf-8', newline='\n')
        print('shaders.py: wrote', path.name)
    elif not path.exists() or path.read_text(encoding='utf-8') != text:
        sys.exit('shaders.py: FAIL sign_spirv.inc is not what the shaders compile to (--write)')
    else:
        print('shaders.py: pass')


if __name__ == '__main__':
    main()
