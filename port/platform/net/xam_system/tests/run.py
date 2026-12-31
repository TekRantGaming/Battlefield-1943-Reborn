"""Build and run the host tests of the XAM system group (task T-0052), without the game.

  python -I port/platform/net/xam_system/tests/run.py [--cxx <compiler>]

On Windows with Visual Studio's clang, else clang++, on Linux with g++, else clang++. Everything built or written goes
to build/xam_system_tests/ under the checkout (ignored by git). Exit code 0 when every check passes.
"""
import argparse
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
GROUP = os.path.dirname(HERE)
NET = os.path.dirname(GROUP)
ROOT = os.path.abspath(os.path.join(GROUP, '..', '..', '..', '..'))
OUT = os.path.join(ROOT, 'build', 'xam_system_tests')
CORE = [os.path.join(GROUP, n) for n in ('xam_system_core.cpp', 'content_store.cpp', 'enumerators.cpp')]
# The files group, which holds the open packages with its switch on (task T-0107).
FILES = [os.path.join(os.path.dirname(NET), 'core', 'files', n)
         for n in ('files.cpp', 'guest_path.cpp', 'host_fs.cpp', 'tree.cpp', 'wildcard.cpp')]


def visual_studio_clang():
    vswhere = os.path.join(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
                           'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    if not os.path.exists(vswhere):
        return None
    path = subprocess.run([vswhere, '-latest', '-products', '*', '-property', 'installationPath'],
                          capture_output=True, text=True).stdout.strip()
    cand = os.path.join(path, 'VC', 'Tools', 'Llvm', 'x64', 'bin', 'clang++.exe')
    return cand if os.path.exists(cand) else None


def compiler(given):
    if given:
        return given
    if os.name == 'nt':
        found = visual_studio_clang() or shutil.which('clang++')
    else:
        found = os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
    if not found:
        raise SystemExit('no C++ compiler found: pass --cxx')
    return found


def host_tests(cxx):
    exe = os.path.join(OUT, 'xam_system_tests' + ('.exe' if os.name == 'nt' else ''))
    cmd = [cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-D_CRT_SECURE_NO_WARNINGS', '-I' + NET, '-I' + GROUP, '-o', exe,
           os.path.join(HERE, 'xam_system_tests.cpp')] + CORE + FILES
    if os.name != 'nt':
        cmd.append('-pthread')
    if subprocess.run(cmd).returncode != 0:
        print('build failed')
        return False
    temp = os.path.join(OUT, 'tmp')  # the tests make their content roots in the temporary folder
    os.makedirs(temp, exist_ok=True)
    return subprocess.run([exe], env={**os.environ, 'TMP': temp, 'TEMP': temp, 'TMPDIR': temp}).returncode == 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cxx')
    args = ap.parse_args()
    os.makedirs(OUT, exist_ok=True)
    return 0 if host_tests(compiler(args.cxx)) else 1


if __name__ == '__main__':
    sys.exit(main())
