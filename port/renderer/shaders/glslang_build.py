"""The compiler of our shaders: glslangValidator, built here from glslang's own sources (port/third_party/glslang).

validator() gives its path and builds it first when it is not there or something of it changed. It runs while the program
is built (the weather's shaders) and when a file of our shaders' SPIR-V is written again. It is no part of the program.

glslang 11.0 is the version whose SPIR-V the committed files hold (port/renderer/**/*_spirv.inc): another version writes
other bytes for the same shader.

VERIFIED on 23 December 2026 beside the one that glslang's own CMake build made: the same SPIR-V, byte for byte, for the
82 programs of the weather and the 27 shader files of the renderer.
"""
import concurrent.futures
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(os.path.dirname(HERE))
ROOT = os.path.dirname(PORT)
sys.path.insert(0, os.path.join(PORT, 'runtime', 'build'))
import runtime_build  # noqa: E402

WINDOWS = runtime_build.WINDOWS
GLSLANG = os.path.join(PORT, 'third_party', 'glslang')
OUT = os.path.join(ROOT, 'build', 'glslang', 'windows' if WINDOWS else 'linux')
VERSION = (11, 0, 0)
SOURCES = {
    'glslang/GenericCodeGen': 'CodeGen Link',
    'glslang/MachineIndependent': '''glslang_tab attribute Constant iomapper InfoSink Initialize IntermTraverse
        Intermediate ParseContextBase ParseHelper PoolAlloc RemoveTree Scan ShaderLang SymbolTable Versions intermOut
        limits linkValidate parseConst reflection propagateNoContraction preprocessor/Pp preprocessor/PpAtom
        preprocessor/PpContext preprocessor/PpScanner preprocessor/PpTokens''',
    'glslang/OSDependent/Windows' if WINDOWS else 'glslang/OSDependent/Unix': 'ossource',
    'OGLCompilersDLL': 'InitializeDll',
    'SPIRV': 'GlslangToSpv InReadableOrder Logger SpvBuilder SpvPostProcess doc SpvTools disassemble',
    'StandAlone': 'ResourceLimits StandAlone',
}


def build_info():
    """glslang's build_info.h, which its own build writes from the first version in CHANGES.md."""
    lines = ['// glslang\'s version, in place of the file that its build_info.py writes. BSD 3 clause, as glslang.', '#pragma once']
    lines += ['#define GLSLANG_VERSION_%s %d' % item for item in zip(('MAJOR', 'MINOR', 'PATCH'), VERSION)]
    runtime_build.write_changed(os.path.join(OUT, 'include', 'glslang', 'build_info.h'),
                                '\n'.join(lines + ['#define GLSLANG_VERSION_FLAVOR ""', '']))


def validator():
    # It is a tool of the build. What the environment makes Clang add to the program, such as its checks for wrong memory use,
    # is not for it: with them it would not link.
    added = os.environ.pop('CCC_OVERRIDE_OPTIONS', None)
    try:
        with runtime_build.alone(OUT):  # several tests ask for it at once, and one linked what the other still compiled
            return made()
    finally:
        if added is not None:
            os.environ['CCC_OVERRIDE_OPTIONS'] = added


def made():
    target = os.path.join(OUT, 'glslangValidator' + ('.exe' if WINDOWS else ''))
    build_info()
    options = [runtime_build.tool('clang++'), '-O2', '-DNDEBUG', '-std=c++17', '-w', '-fno-rtti', '-fno-exceptions',
               '-DENABLE_OPT=0', '-DGLSLANG_OSINCLUDE_%s' % ('WIN32' if WINDOWS else 'UNIX'),
               '-I' + os.path.join(OUT, 'include'), '-I' + GLSLANG]
    if WINDOWS:
        options += ['-D_DLL', '-D_MT', '-Xclang', '--dependent-lib=msvcrt', '-D_CRT_SECURE_NO_WARNINGS']

    def one(item):
        part, name = item
        source = os.path.join(GLSLANG, *part.split('/'), *(name + '.cpp').split('/'))
        obj = os.path.join(OUT, '%s_%s.o' % (part.split('/')[-1], name.replace('/', '_')))
        result = runtime_build.compiled(options + ['-MD', '-MF', obj + '.d', '-c', source, '-o', obj], obj)
        return obj, result.stderr or result.stdout if result and result.returncode else ''

    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        done = list(pool.map(one, [(part, name) for part, names in SOURCES.items() for name in names.split()]))
    faults = [text for _, text in done if text]
    if faults:
        raise SystemExit('glslang does not compile: %s' % faults[0][:3000])
    objects = [obj for obj, _ in done]
    if not os.path.isfile(target) or os.path.getmtime(target) < max(map(os.path.getmtime, objects)):
        command = [options[0], '-fuse-ld=lld', '-o', target] + objects + ([] if WINDOWS else ['-pthread'])
        result = subprocess.run(command, capture_output=True, text=True, errors='replace')
        if result.returncode:
            raise SystemExit('glslang does not link: %s' % (result.stderr or result.stdout)[:3000])
    return target


if __name__ == '__main__':
    print(validator())
