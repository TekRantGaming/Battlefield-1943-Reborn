"""Build and run the host tests of the XAM users group (tasks T-0051, T-0102, T-0170), without the game: four programs.

  python -I port/platform/net/xam_user/tests/run.py [--cxx <compiler>]

Windows: Visual Studio's clang (the private Reborn build's compiler), else clang++ of the llvm mingw toolchain.
Linux (WSL): g++, or clang++. The program goes to build/xam_user_tests/ under the checkout (ignored by git).
Exit code 0 when every check passes.
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
GROUP = os.path.dirname(HERE)
NET = os.path.dirname(GROUP)
ROOT = os.path.abspath(os.path.join(GROUP, '..', '..', '..', '..'))
KNOWN = [os.path.expanduser(r'~\.local\share\retcomm\toolchains\cmake-clang-v1\latest\bin\clang++.exe')]


def visual_studio_clang():
    vswhere = os.path.join(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
                           'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    if not os.path.exists(vswhere):
        return None
    path = subprocess.run([vswhere, '-latest', '-products', '*', '-property', 'installationPath'],
                          capture_output=True, text=True).stdout.strip()
    cand = os.path.join(path, 'VC', 'Tools', 'Llvm', 'x64', 'bin', 'clang++.exe')
    return cand if os.path.exists(cand) else None


def compiler(args):
    if '--cxx' in args:
        return args[args.index('--cxx') + 1]
    if os.name == 'nt':
        for cand in [visual_studio_clang(), shutil.which('clang++')] + KNOWN:
            if cand and os.path.exists(cand):
                return cand
        raise SystemExit('no clang++ found: pass --cxx')
    for cand in [os.environ.get('CXX'), shutil.which('g++'), shutil.which('clang++')]:
        if cand:
            return cand
    raise SystemExit('no C++ compiler found: pass --cxx')


def main():
    cxx = compiler(sys.argv[1:])
    sources = [os.path.join(GROUP, 'xam_user_core.cpp'), os.path.join(HERE, 'xam_user_tests.cpp')]
    out_dir = os.path.join(ROOT, 'build', 'xam_user_tests')
    os.makedirs(out_dir, exist_ok=True)
    exe = os.path.join(out_dir, 'xam_user_tests' + ('.exe' if os.name == 'nt' else ''))
    cmd = [cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-I' + NET, '-o', exe] + sources
    if os.name != 'nt':
        cmd.append('-pthread')
    print(' '.join(cmd), flush=True)
    if subprocess.run(cmd).returncode != 0:
        print('build failed')
        return 1
    code = subprocess.run([exe]).returncode
    # Our notification listeners (task T-0102), a program of their own.
    notify = os.path.join(out_dir, 'notify_tests' + ('.exe' if os.name == 'nt' else ''))
    cmd = [cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-I' + NET, '-o', notify,
           os.path.join(GROUP, 'notify_core.cpp'), os.path.join(HERE, 'notify_tests.cpp')]
    if os.name != 'nt':
        cmd.append('-pthread')
    print(' '.join(cmd), flush=True)
    if subprocess.run(cmd).returncode != 0:
        print('build failed')
        return 1
    code = subprocess.run([notify]).returncode or code
    # Our own objects (task T-0102): the listeners on the sync group's dispatcher, the completions.
    own = os.path.join(out_dir, 'own_objects_tests' + ('.exe' if os.name == 'nt' else ''))
    sync_core = os.path.join(NET, '..', 'core', 'sync', 'sync_core.cpp')
    cmd = [cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-I' + NET, '-o', own,
           os.path.join(GROUP, 'notify_core.cpp'), os.path.join(GROUP, 'notify_sync.cpp'),
           os.path.join(GROUP, 'overlapped_core.cpp'), os.path.normpath(sync_core),
           os.path.join(HERE, 'own_objects_tests.cpp')]
    if os.name != 'nt':
        cmd.append('-pthread')
    print(' '.join(cmd), flush=True)
    if subprocess.run(cmd).returncode != 0:
        print('build failed')
        return 1
    code = subprocess.run([own]).returncode or code
    # With the system group (task T-0170): the achievement enumerator as its object, its notices to our hub.
    link = os.path.join(out_dir, 'system_link_tests' + ('.exe' if os.name == 'nt' else ''))
    system = os.path.join(NET, 'xam_system')
    cmd = [cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-I' + NET, '-o', link,
           os.path.join(GROUP, 'xam_user_core.cpp'), os.path.join(GROUP, 'notify_core.cpp'),
           os.path.join(system, 'xam_system_core.cpp'), os.path.join(system, 'content_store.cpp'),
           os.path.join(system, 'enumerators.cpp'), os.path.join(HERE, 'system_link_tests.cpp')]
    if os.name != 'nt':
        cmd.append('-pthread')
    print(' '.join(cmd), flush=True)
    if subprocess.run(cmd).returncode != 0:
        print('build failed')
        return 1
    return subprocess.run([link]).returncode or code


if __name__ == '__main__':
    sys.exit(main())
