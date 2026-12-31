"""Builds and runs the test program of the Vulkan backend core (task T-0153).

It configures test/CMakeLists.txt (which includes backend.cmake) with the compiler of Reborn's private build:
on Windows the clang of Visual Studio after vcvars64, with Ninja, as the bf-dev preset of the private copy builds;
on Linux clang++-20 in WSL (Ubuntu-24.04), as the linux presets do. The Vulkan headers are ours
(port/third_party). Everything goes to build/backend/.

Usage: python -I port/renderer/backend/test/run.py [--platform windows|linux|both] [--no-validation]
       [--no-window] [--fifo] [--device N]
Exit code 0 when the build and every check passed.
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.append(str(HERE))
import quiet  # noqa: E402

DISTRO = 'Ubuntu-24.04'


def headers():
    path = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    if not (path / 'vulkan' / 'vulkan_core.h').exists():
        sys.exit('run.py: no Vulkan headers at %s' % path)
    return path


def wsl_path(path):
    text = str(Path(path).resolve()).replace('\\', '/')
    if len(text) > 1 and text[1] == ':':
        return '/mnt/%s%s' % (text[0].lower(), text[2:])
    return text


def test_args(opts):
    args = []
    if opts.no_validation:
        args.append('--no-validation')
    if opts.no_window:
        args.append('--no-window')
    if opts.fifo:
        args.append('--fifo')
    if opts.device is not None:
        args += ['--device', str(opts.device)]
    return args


def run_logged(command, log, **kwargs):
    with open(log, 'w', encoding='utf-8', errors='replace') as f:
        p = quiet.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace', **kwargs)
        f.write(p.stdout)
    sys.stdout.write(p.stdout)
    return p.returncode


def windows(opts):
    out = ROOT / 'build' / 'backend' / 'windows'
    out.mkdir(parents=True, exist_ok=True)
    vswhere = Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')) / \
        'Microsoft Visual Studio' / 'Installer' / 'vswhere.exe'
    if not vswhere.exists():
        sys.exit('run.py: no vswhere.exe (Visual Studio is needed, as for the private build)')
    script = out / 'build.cmd'
    script.write_text('\r\n'.join([
        '@echo off', 'setlocal',
        'for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe" '
        '-latest -products * -property installationPath`) do set VSPATH=%%i',
        'call "%VSPATH%\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul || exit /b 1',
        'set PATH=%VSPATH%\\VC\\Tools\\Llvm\\x64\\bin;%PATH%',
        'cmake -G Ninja -S "%s" -B "%s" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++ '
        '-DBF_VULKAN_HEADERS="%s" || exit /b 1' % (HERE, out / 'cmake', headers().as_posix()),
        'cmake --build "%s" || exit /b 1' % (out / 'cmake'), '']), encoding='utf-8')
    print('== windows: build')
    if run_logged(['cmd.exe', '/c', str(script)], out / 'build.log'):
        print('run.py: the Windows build failed (log: %s)' % (out / 'build.log'))
        return 2
    program = out / 'cmake' / 'bf_render_backend_test.exe'
    print('== windows: run')
    return run_logged([str(program)] + test_args(opts), out / 'test.log')


def linux(opts):
    out = ROOT / 'build' / 'backend' / 'linux'
    out.mkdir(parents=True, exist_ok=True)
    build = out / 'cmake'
    args = ' '.join(test_args(opts))
    command = ' && '.join([
        'cmake -G Ninja -S "%s" -B "%s" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++-20 '
        '-DBF_VULKAN_HEADERS="%s"' % (wsl_path(HERE), wsl_path(build), wsl_path(headers())),
        'cmake --build "%s"' % wsl_path(build),
        'echo "== linux: run"',
        '"%s/bf_render_backend_test" %s' % (wsl_path(build), args)])
    print('== linux: build (WSL %s)' % DISTRO)
    return run_logged(['wsl', '-d', DISTRO, '--exec', 'bash', '-c', command], out / 'test.log')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--platform', choices=['windows', 'linux', 'both'], default='windows')
    ap.add_argument('--no-validation', action='store_true')
    ap.add_argument('--no-window', action='store_true')
    ap.add_argument('--fifo', action='store_true', help='present with FIFO (waits for the display)')
    ap.add_argument('--device', type=int)
    opts = ap.parse_args()
    code = 0
    if opts.platform in ('windows', 'both'):
        code = windows(opts) or code
    if opts.platform in ('linux', 'both'):
        code = linux(opts) or code
    return code


if __name__ == '__main__':
    sys.exit(main())
