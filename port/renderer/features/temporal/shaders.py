"""The shaders of the temporal upscalers' own passes, compiled, and their check.

  python -I port/renderer/features/temporal/shaders.py            check that the .inc files are what they compile to
  python -I port/renderer/features/temporal/shaders.py --write    write them

With our glslang and its flags, as ../motion/shaders.py.
"""
import importlib.util
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
FILES = {'temporal_spirv.inc': [('kViewPs', ['view_constants', 'half', 'view_ps']), ('kWeaponPs', ['weapon_ps']),
                                ('kMovedPs', ['version', 'half', 'moved_ps']),
                                ('kShowPs', ['show_ps'])],
         'reactive_spirv.inc': [('kReactivePs', ['reactive_ps']), ('kReactiveShowPs', ['reactive_show_ps'])]}


def main():
    spec = importlib.util.spec_from_file_location('motion_shaders', HERE.parent / 'motion' / 'shaders.py')
    motion = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(motion)
    run = motion.draw_test()
    validator, flags = run.glslang_validator(), run.GLSLANG_FLAGS
    out = motion.ROOT / 'build' / 'temporal' / 'shaders'
    out.mkdir(parents=True, exist_ok=True)
    return max(one(motion, validator, flags, out, name, programs) for name, programs in FILES.items())


def one(motion, validator, flags, out, file, programs):
    lines = ['// The SPIR-V of shaders/, written by shaders.py --write with our glslang (glslangValidator %s).' % ' '.join(flags),
             '// Not edited by hand: the script fails when it differs from what the shaders compile to.']
    for name, parts in programs:
        text = ''.join((HERE / 'shaders' / (p + '.glsl')).read_text(encoding='utf-8') for p in parts)
        words = motion.compile_program(validator, flags, out, name, 'frag', text)
        lines += ['', '// ' + ' + '.join(parts), 'const uint32_t %s[] = {' % name]
        lines += ['    ' + ', '.join('0x%08X' % v for v in words[i:i + 8]) + ',' for i in range(0, len(words), 8)]
        lines.append('};')
    text, path = '\n'.join(lines) + '\n', HERE / file
    if '--write' in sys.argv:
        path.write_text(text, encoding='utf-8', newline='\n')
        print('shaders.py: wrote', path.name)
        return 0
    same = path.exists() and path.read_text(encoding='utf-8') == text
    print('shaders.py: %s' % ('pass' if same else 'FAIL %s is not what the shaders compile to (--write)' % file))
    return 0 if same else 1


if __name__ == '__main__':
    sys.exit(main())
