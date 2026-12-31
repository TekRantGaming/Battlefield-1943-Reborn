"""Build and run the host tests of port/platform/net/sockets (task T-0049), without the game.

  python -I port/platform/net/sockets/tests/run.py [--cxx <compiler>]

Windows: clang++ (the llvm mingw toolchain, as scripts/ci/check_cpp.py finds it), linked with ws2_32. Linux (WSL
Ubuntu-24.04): g++, or clang++. The tests open loopback UDP and TCP sockets of this host and nothing else. The
program goes to build/net_sockets_tests/ under the repository (ignored by git). Exit code 0 when every check passes, in a
second run with every thread 50 ms late too (port/runtime/build/late_threads.py).
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SOCKETS = os.path.dirname(HERE)
COMMON = os.path.join(os.path.dirname(SOCKETS), 'common')
ROOT = os.path.abspath(os.path.join(SOCKETS, '..', '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'port', 'runtime', 'build'))
import late_threads  # noqa: E402
KNOWN = [os.path.expanduser(r'~\.local\share\retcomm\toolchains\cmake-clang-v1\latest\bin\clang++.exe')]
# The shared files the group uses.
COMMON_USED = ['overlapped.cpp', 'ports.cpp', 'sender_filter.cpp', 'sockaddr.cpp', 'wsa_error.cpp', 'wsa_wait.cpp']
OURS = ['host_net.cpp', 'socket_table.cpp', 'sockets.cpp']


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
    sources = [os.path.join(SOCKETS, n) for n in OURS] + [os.path.join(COMMON, n) for n in COMMON_USED]
    sources.append(os.path.join(HERE, 'sockets_tests.cpp'))
    out_dir = os.path.join(ROOT, 'build', 'net_sockets_tests')
    os.makedirs(out_dir, exist_ok=True)
    exe = os.path.join(out_dir, 'net_sockets_tests' + ('.exe' if os.name == 'nt' else ''))
    cmd = [cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-o', exe] + sources + [late_threads.compiled(cxx, out_dir)]
    cmd += ['-lws2_32'] if os.name == 'nt' else ['-pthread']
    print(' '.join(cmd))
    build = subprocess.run(cmd)
    if build.returncode != 0:
        print('build failed')
        return 1
    return subprocess.run([exe]).returncode or late_threads.again([exe])


if __name__ == '__main__':
    sys.exit(main())
