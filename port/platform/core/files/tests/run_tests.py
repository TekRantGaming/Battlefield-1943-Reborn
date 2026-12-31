"""Build and run the host tests of the files group (task T-0038) on Windows and on Linux in WSL.

  python -I port/platform/core/files/tests/run_tests.py            all three
  python -I port/platform/core/files/tests/run_tests.py windows    one of them
  python -I port/platform/core/files/tests/run_tests.py msvc
  python -I port/platform/core/files/tests/run_tests.py linux

windows uses clang++ (CLANGXX, else the one on PATH). msvc uses the clang of Visual Studio that the private
Reborn build uses, with Microsoft's standard library (BF_MSVC_CLANGXX to change it). linux uses g++ inside WSL
(BF_WSL_DISTRO, default Ubuntu-24.04). Started on Linux itself, it runs that one alone, without WSL. Everything
is built and run under build/T-0038-files/ of the checkout, which git ignores. The scratch folder of the Linux
run is /tmp/bf1943-T-0038-files, where names are case sensitive. BF_FILES_LINUX_SCRATCH gives it another one.
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FILES = os.path.dirname(HERE)
ROOT = os.path.abspath(os.path.join(FILES, '..', '..', '..', '..'))
OUT = os.path.join(ROOT, 'build', 'T-0038-files')
SOURCES = [os.path.join(FILES, n) for n in ('files.cpp', 'guest_path.cpp', 'host_fs.cpp', 'tree.cpp', 'wildcard.cpp')]
SOURCES.append(os.path.join(HERE, 'files_test.cpp'))
FLAGS = ['-std=c++20', '-O1', '-g', '-Wall', '-Wno-unused-function', '-Werror', '-D_CRT_SECURE_NO_WARNINGS']


def wsl_path(path):
    if os.name != 'nt':
        return path
    drive, rest = os.path.splitdrive(os.path.abspath(path))
    return '/mnt/' + drive.rstrip(':').lower() + rest.replace('\\', '/')


MSVC_CLANG = r'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\Llvm\x64\bin\clang++.exe'


def run_windows(name='windows'):
    if name == 'msvc':
        cxx = os.environ.get('BF_MSVC_CLANGXX') or MSVC_CLANG
    else:
        cxx = os.environ.get('CLANGXX') or shutil.which('clang++')
    if not cxx or not os.path.exists(cxx):
        print('%s: compiler not found' % name)
        return 1
    os.makedirs(OUT, exist_ok=True)
    exe = os.path.join(OUT, 'files_test_%s.exe' % name)
    r = subprocess.run([cxx] + FLAGS + SOURCES + ['-o', exe])
    if r.returncode:
        print('%s: build failed' % name)
        return 1
    return subprocess.run([exe, os.path.join(OUT, 'scratch-' + name)]).returncode


def run_linux():
    distro = os.environ.get('BF_WSL_DISTRO', 'Ubuntu-24.04')
    os.makedirs(OUT, exist_ok=True)
    exe = wsl_path(os.path.join(OUT, 'files_test_linux'))
    tmp = os.path.join(OUT, 'tmp-linux')
    os.makedirs(tmp, exist_ok=True)
    # The scratch folder lives in the Linux file system, where names are case sensitive, unless another is given.
    scratch = os.environ.get('BF_FILES_LINUX_SCRATCH') or '/tmp/bf1943-T-0038-files'
    # No shell and TMPDIR in build/, so that nothing is written outside the checkout.
    run = (['wsl.exe', '-d', distro, '--exec'] if os.name == 'nt' else []) + ['env', 'TMPDIR=' + wsl_path(tmp)]
    build = subprocess.run(run + ['g++'] + FLAGS + ['-pthread'] + [wsl_path(s) for s in SOURCES] + ['-o', exe])
    if build.returncode:
        print('linux: build failed')
        return 1
    return subprocess.run(run + [exe, scratch]).returncode


def main():
    which = sys.argv[1:] or (['windows', 'msvc', 'linux'] if os.name == 'nt' else ['linux'])
    bad = 0
    for name in which:
        code = run_linux() if name == 'linux' else run_windows(name)
        print('%s: %s' % (name, 'pass' if code == 0 else 'FAIL (%d)' % code))
        bad += code != 0
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
