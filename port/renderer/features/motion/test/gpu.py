"""Builds and runs the GPU test of the motion blur and the depth of field (gpu/test_effects.cpp): our passes against
NativeXRenderer 0.4.8.14's own motion_blur.cpp and dof.cpp (local/reborn-0814, never in the program), bit for bit.

Usage: python -I port/renderer/features/motion/test/gpu.py [--rounds N] [--seed N] [--times] [--no-validation] [--device N]
Exit code 0 when the build and every check passed. Everything goes to build/temporal/gpu.
"""
import importlib.util
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[4]
OUT = ROOT / 'build' / 'temporal' / 'gpu'
sys.path[:0] = [str(ROOT / 'scripts'), str(HERE.parents[1] / 'api' / 'test')]
import bflib  # noqa: E402
import full_power  # noqa: E402


def module(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    out = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(out)
    return out


def main():
    shaders = module(HERE.parent / 'shaders.py', 'motion_shaders')
    if subprocess.run([sys.executable, '-I', str(HERE.parent / 'shaders.py')]).returncode:
        return 1
    glslang = shaders.draw_test().glslang_validator()
    copy = Path(bflib.main_root()) / 'local' / 'reborn-0814'
    vulkan = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    nxr = copy / 'bf' / 'third_party' / 'native-x-renderer' / 'src'
    OUT.mkdir(parents=True, exist_ok=True)
    script = OUT / 'build.cmd'
    script.write_text('\r\n'.join([
        '@echo off', 'setlocal',
        'for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe" '
        '-latest -products * -property installationPath`) do set VSPATH=%%i',
        'call "%VSPATH%\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul || exit /b 1',
        'set PATH=%VSPATH%\\VC\\Tools\\Llvm\\x64\\bin;%PATH%',
        'cmake -G Ninja -S "{}" -B "{}" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++ '
        '-DBF_VULKAN_HEADERS="{}" -DBF_NXR="{}" || exit /b 1'.format(HERE / 'gpu', OUT / 'cmake', vulkan.as_posix(),
                                                                     nxr.as_posix()),
        'cmake --build "%s" -j 2 || exit /b 1' % (OUT / 'cmake'), '']), encoding='utf-8')
    built = subprocess.run(['cmd.exe', '/c', str(script)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                           encoding='utf-8', errors='replace', stdin=subprocess.DEVNULL)
    (OUT / 'build.log').write_text(built.stdout, encoding='utf-8')
    if built.returncode:
        lines = [l for l in built.stdout.splitlines() if 'error' in l or 'FAILED' in l] or built.stdout.splitlines()[-30:]
        print('\n'.join(lines[:40]))
        print('gpu.py: the build failed (log: %s)' % (OUT / 'build.log'))
        return 2
    (OUT / 'glsl').mkdir(exist_ok=True)
    program = OUT / 'cmake' / ('bf_motion_gpu_test' + ('.exe' if os.name == 'nt' else ''))
    return full_power.run([str(program), '--glslang', str(glslang), '--out', (OUT / 'glsl').as_posix()] + sys.argv[1:],
                          stdin=subprocess.DEVNULL).returncode


if __name__ == '__main__':
    sys.exit(main())
