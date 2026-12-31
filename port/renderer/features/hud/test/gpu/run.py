"""Builds and runs the GPU tests of the screen's comfort and of the marks on the ground (docs/r2d/hud.md).

The reference runs first when its files are not there yet: NativeXRenderer's own screen_comfort.cpp, ground_rings.cpp and
ground_decal.cpp on DiligentCore out of the finished build of Reborn 0.4.8.14 (reference.cpp, with that build's own flags
and libraries). Then our passes draw the same frames and every texel is compared to the bit. With --times both draw 200
frames of each case and the times stand side by side.

Everything goes to build/r2d-hud/gpu/. At most four compile jobs. Each step waits until nobody plays on this PC and no
test measures one program by itself (../../../weather/test/run.py).

Usage: python -I port/renderer/features/hud/test/gpu/run.py [--times] [--pictures] [--no-validation] [--device N]
           [--build-only]
Exit code 0 when the build and every check passed.
"""
import argparse
import hashlib
import importlib.util
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[5]
WEATHER = ROOT / 'port' / 'renderer' / 'features' / 'weather'
OUT = ROOT / 'build' / 'r2d-hud' / 'gpu'
sys.path[:0] = [str(ROOT / 'scripts'), str(HERE.parents[2] / 'api' / 'test')]
import bflib  # noqa: E402
import full_power  # noqa: E402

spec = importlib.util.spec_from_file_location('weather_test_run', WEATHER / 'test' / 'run.py')
weather_run = importlib.util.module_from_spec(spec)
spec.loader.exec_module(weather_run)

ENVIRONMENT = ['@echo off', 'setlocal',
               'for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe" '
               '-latest -products * -property installationPath`) do set VSPATH=%%i',
               'call "%VSPATH%\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul || exit /b 1',
               'set PATH=%VSPATH%\\VC\\Tools\\Llvm\\x64\\bin;%PATH%']


def run_logged(command, log, env=None):
    weather_run.wait_for_pc()
    p = full_power.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding='utf-8',
                       errors='replace', env=env)
    log.write_text(p.stdout, encoding='utf-8')
    print('\n'.join(p.stdout.splitlines()[:400]))
    return p.returncode


def main_local():
    return Path(bflib.main_root()) / 'local'


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    made = OUT / 'shaders'
    if subprocess.run([sys.executable, '-I', str(WEATHER / 'shaders.py'), '--out', str(made), '--extra',
                       str(HERE / 'shaders')]).returncode:
        sys.exit('run.py: the shaders did not compile')
    script = OUT / 'build.cmd'
    cmake = OUT / 'cmake'
    script.write_text('\r\n'.join(ENVIRONMENT + [
        'cmake -G Ninja -S "{}" -B "{}" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++ '
        '-DBF_VULKAN_HEADERS="{}" -DBF_EXTRA_SHADERS="{}" || exit /b 1'.format(
            HERE, cmake, weather_run.headers().as_posix(), made.as_posix()),
        'cmake --build "%s" -j 2 || exit /b 1' % cmake, '']), encoding='utf-8')
    print('== build')
    if weather_run.build_logged(script, OUT / 'build.log'):
        sys.exit('run.py: the build failed (log: %s)' % (OUT / 'build.log'))
    return cmake / 'bf_hud_gpu_test.exe'


def reference_program():
    """Compiles and links reference.cpp as NativeXRenderer's sky.cpp is compiled, against that build's libraries."""
    made = main_local() / 'reborn-0814' / 'bf' / 'out' / 'build' / 'bf-dev'
    if not (made / 'build.ninja').exists():
        sys.exit('run.py: no finished build of Reborn 0.4.8.14 at %s' % made)
    folder = OUT / 'reference'
    folder.mkdir(parents=True, exist_ok=True)
    program = folder / 'bf_hud_reference.exe'
    sources = [HERE / 'reference.cpp', WEATHER / 'test' / 'reference_clock.cpp']
    key = hashlib.sha256(b''.join(p.read_bytes() for p in sources + [HERE / 'runs.h'] +
                                  sorted((HERE / 'shaders').glob('*.glsl')))).hexdigest()
    stamp = folder / 'made.txt'
    if program.exists() and stamp.exists() and stamp.read_text() == key:
        return program, made, key
    ninja = (made / 'build.ninja').read_text(encoding='utf-8')
    compile_ = weather_run.edge(ninja, 'build third_party/native-x-renderer/CMakeFiles/native_x_renderer.dir/src/sky.cpp.obj:')
    link = weather_run.edge(ninja, 'build bf1943.exe')
    own = made.parents[2] / 'third_party' / 'native-x-renderer' / 'src'
    libraries = [item if item.startswith('-') else '"%s"' % (made / item).as_posix()
                 for item in link['LINK_LIBRARIES'].split()]
    flags = compile_['FLAGS'].replace('-g -Xclang -gcodeview', '')
    backends = own.parents[1] / 'weathersphere' / 'backends' / 'diligent'
    (folder / 'compile.rsp').write_text(' '.join([
        compile_['DEFINES'], flags, '-I"%s"' % own.as_posix(), compile_['INCLUDES'], '-I"%s"' % backends.as_posix(),
        '-Wno-deprecated-declarations']), encoding='utf-8')
    compat = made / 'CMakeFiles' / 'bf1943.dir' / 'src' / 'compat'
    objects = [folder / (s.stem + '.obj') for s in sources] + [compat / n for n in ('cvar.cpp.obj', 'cvar_bridge.cpp.obj')]
    (folder / 'link.rsp').write_text(' '.join(
        ['"%s"' % p.as_posix() for p in objects] +
        ['-o "%s"' % program.as_posix(), '--no-default-config -D_DLL -D_MT -Xclang --dependent-lib=msvcrt',
         '-Xlinker /subsystem:console -fuse-ld=lld'] + libraries), encoding='utf-8')
    script = folder / 'build.cmd'
    script.write_text('\r\n'.join(
        ENVIRONMENT +
        ['clang++ @"%s" -c "%s" -o "%s" || exit /b 1' % ((folder / 'compile.rsp').as_posix(), p.as_posix(),
                                                        (folder / (p.stem + '.obj')).as_posix()) for p in sources] +
        ['clang++ @"%s" || exit /b 1' % (folder / 'link.rsp').as_posix(), '']), encoding='utf-8')
    print('== build the reference')
    if weather_run.build_logged(script, folder / 'build.log'):
        sys.exit('run.py: the reference did not build (log: %s)' % (folder / 'build.log'))
    stamp.write_text(key)
    return program, made, key


def reference(times):
    """Runs the reference when its files are not there. Returns their folder."""
    program, made, key = reference_program()
    folder = OUT / 'reference' / ('times' if times else 'pictures')
    folder.mkdir(parents=True, exist_ok=True)
    stamp = folder / 'done.txt'
    if times or not (stamp.exists() and stamp.read_text() == key):
        print('== run the reference')
        env = dict(os.environ, PATH='%s;%s' % (made, os.environ['PATH']))
        code = run_logged([str(program), '--out', str(folder), '--shaders', str(HERE / 'shaders')] +
                          (['--times'] if times else []), folder / 'reference.log', env)
        if code:
            sys.exit('run.py: the reference ended with %s' % code)
        stamp.write_text(key)
    return folder


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--times', action='store_true')
    ap.add_argument('--pictures', action='store_true', help='the marks as PPM files, ours and the original')
    ap.add_argument('--no-validation', action='store_true')
    ap.add_argument('--device', type=int)
    ap.add_argument('--build-only', action='store_true')
    opts = ap.parse_args()
    program = build()
    if opts.build_only:
        reference_program()
        return 0
    pictures = reference(False)
    folder = pictures
    args = ['--no-validation'] if opts.no_validation or opts.times else []
    if opts.device is not None:
        args += ['--device', str(opts.device)]
    if opts.times:
        folder = reference(True)
        (folder / 'marks_light.txt').write_bytes((pictures / 'marks_light.txt').read_bytes())
        args += ['--times']
    if opts.pictures:
        (OUT / 'pictures').mkdir(exist_ok=True)
        args += ['--pictures', str(OUT / 'pictures')]
    print('== run')
    code = run_logged([str(program), '--reference', str(folder)] + args, OUT / 'test.log')
    return 1 if code else 0


if __name__ == '__main__':
    sys.exit(main())
