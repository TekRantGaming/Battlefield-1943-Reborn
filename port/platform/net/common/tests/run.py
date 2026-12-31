"""Build and run the host tests of port/platform/net/common (task T-0018), without the game.

  python -I port/platform/net/common/tests/run.py [--cxx <compiler>]

Windows: clang++ (the llvm mingw toolchain, as scripts/ci/check_cpp.py finds it). Linux: g++, or clang++.
The program goes to build/net_common_tests/ under the repository (ignored by git). Exit code 0 when every
check passes.
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
COMMON = os.path.dirname(HERE)
ROOT = os.path.abspath(os.path.join(COMMON, '..', '..', '..', '..'))
KNOWN = [os.path.expanduser(r'~\.local\share\retcomm\toolchains\cmake-clang-v1\latest\bin\clang++.exe')]


def compiler(args):
    if '--cxx' in args:
        return args[args.index('--cxx') + 1]
    names = ['clang++'] if os.name == 'nt' else ['g++', 'clang++']
    for cand in [os.environ.get('CXX')] + [shutil.which(n) for n in names] + KNOWN:
        if cand and (os.path.exists(cand) or shutil.which(cand)):
            return cand
    raise SystemExit('no C++ compiler found: pass --cxx')


def main():
    cxx = compiler(sys.argv[1:])
    sources = sorted(os.path.join(COMMON, n) for n in os.listdir(COMMON) if n.endswith('.cpp'))
    sources.append(os.path.join(HERE, 'net_common_tests.cpp'))
    out_dir = os.path.join(ROOT, 'build', 'net_common_tests')
    os.makedirs(out_dir, exist_ok=True)
    exe = os.path.join(out_dir, 'net_common_tests' + ('.exe' if os.name == 'nt' else ''))
    cmd = [cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-o', exe] + sources
    if os.name != 'nt':
        cmd.append('-pthread')
    print(' '.join(cmd))
    build = subprocess.run(cmd)
    if build.returncode != 0:
        print('build failed')
        return 1
    return subprocess.run([exe]).returncode


if __name__ == '__main__':
    sys.exit(main())
