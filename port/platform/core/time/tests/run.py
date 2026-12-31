"""Build and run the host tests of the time group (tasks T-0034 and T-0085), without the game.

  python -I port/platform/core/time/tests/run.py [--cxx <compiler>] [--only time|timers]
          [--sanitize]

Windows: Visual Studio's clang (the private Reborn build's compiler, with Microsoft's C++ library, so the
reference calendar is the one ReXGlue runs with there). Linux (WSL): g++ with libstdc++, as Reborn's Linux build
links. The program goes to build/time_tests/ under the checkout (ignored by git). Exit code 0 when every check
passes. --sanitize (Linux only) builds with the address sanitizer, which sees a read of a closed timer. The
compiler's temporary files stay in build/time_tests/ too.
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
GROUP = os.path.dirname(HERE)
ROOT = os.path.abspath(os.path.join(GROUP, '..', '..', '..', '..'))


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
        cand = visual_studio_clang()
        if cand:
            return cand
        raise SystemExit("Visual Studio's clang++ not found: pass --cxx")
    for cand in [os.environ.get('CXX'), shutil.which('g++'), shutil.which('clang++')]:
        if cand:
            return cand
    raise SystemExit('no C++ compiler found: pass --cxx')


SYNC = os.path.join(os.path.dirname(GROUP), 'sync')

# Two programs: the clock and calendar (T-0034), and the timers on the sync group's object model (T-0085), which
# also builds the sync group's two core files.
PROGRAMS = {
    'time': [os.path.join(GROUP, 'time_core.cpp'), os.path.join(HERE, 'time_tests.cpp')],
    'timers': [os.path.join(GROUP, 'time_core.cpp'), os.path.join(GROUP, 'timer_core.cpp'),
               os.path.join(SYNC, 'sync_core.cpp'), os.path.join(SYNC, 'sync_entries.cpp'),
               os.path.join(HERE, 'timer_tests.cpp')],
}


def build_and_run(cxx, name, sources, out_dir, sanitize=False):
    exe = os.path.join(out_dir, name + '_tests' + ('.exe' if os.name == 'nt' else ''))
    # -fwrapv: the reference's signed overflows (as in ReXGlue's arithmetic) wrap instead of being undefined.
    cmd = [cxx, '-std=c++20', '-O1', '-fwrapv', '-Wall', '-Wextra', '-Werror', '-o', exe] + sources
    if os.name != 'nt':
        cmd.append('-pthread')
    env = dict(os.environ, TMPDIR=out_dir, TEMP=out_dir, TMP=out_dir)
    if sanitize:
        cmd += ['-g', '-fsanitize=address', '-fno-omit-frame-pointer']
        env['ASAN_OPTIONS'] = 'detect_leaks=0:disable_coredump=1'
    print(' '.join(cmd), flush=True)
    if subprocess.run(cmd, env=env).returncode != 0:
        print(name + ': build failed')
        return 1
    return subprocess.run([exe], env=env).returncode


def main():
    args = sys.argv[1:]
    cxx = compiler(args)
    names = list(PROGRAMS)
    if '--only' in args:
        names = [args[args.index('--only') + 1]]
    out_dir = os.path.join(ROOT, 'build', 'time_tests')
    os.makedirs(out_dir, exist_ok=True)
    sanitize = '--sanitize' in args
    if sanitize and os.name == 'nt':
        raise SystemExit('--sanitize: Linux only')
    failed = [n for n in names if build_and_run(cxx, n, PROGRAMS[n], out_dir, sanitize) != 0]
    print('failed: ' + ', '.join(failed) if failed else 'all passed: ' + ', '.join(names), flush=True)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
