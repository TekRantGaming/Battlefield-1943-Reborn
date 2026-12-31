"""The tests of our runtime that need no game code (task T-0098).

  python -I port/runtime/tests/run_tests.py [runtime] [newer] [helpers] [--jobs N]

runtime needs a compiler only, on Windows or Linux. The other two compare with an SDK of the private Reborn builds on
Windows: newer with SDK 0.12 of 0.4.8.12 (what the game's code of the form locals calls), helpers with SDK 0.10 of
0.4.8 (the form context, and the marshalling of the hooks). helpers is skipped where SDK 0.10 is not built. What is left
for the form context there is differential_run.py --forms, which compares it with the form locals.
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), 'build'))
import runtime_build as build  # noqa: E402


def compile_objects(folder, files):
    cxx = build.tool('clang++')
    out = []
    for name, extra in files:
        obj = os.path.join(folder, os.path.splitext(os.path.basename(name))[0] + '.o')
        subprocess.run([cxx] + build.common_flags() + extra + ['-c', name, '-o', obj], check=True)
        out.append(obj)
    return out


def link(target, parts):
    args = [build.tool('clang++'), '-fuse-ld=lld', '-o', target] + parts
    if build.WINDOWS:
        args += ['-nostdlib', '-nostartfiles', '-lmsvcrt', '-lucrt', '-lvcruntime', '-lmsvcprt', '-lkernel32',
                 '-loldnames', '-Xlinker', '/subsystem:console']
    else:
        args += ['-lm', '-lpthread']
    subprocess.run(args, check=True)


def test_runtime(folder, _args):
    ours = ['-I' + build.INCLUDE]
    files = [(s, ours) for s in build.runtime_sources()]
    files += [(os.path.join(HERE, n), ours) for n in ('runtime_test.cpp', 'runtime_test_original.cpp')]
    target = os.path.join(folder, 'runtime_test' + ('.exe' if build.WINDOWS else ''))
    link(target, compile_objects(folder, files))
    return subprocess.run([target]).returncode


def test_newer(folder, args):
    if not build.WINDOWS:
        print('newer: skipped, the reference SDK here is the Windows one')
        return 0
    os.environ['BF_GAME_CODE'] = 'locals'
    ours = ['-I' + build.INCLUDE]
    files = [(os.path.join(HERE, 'newer_test.cpp'), ours),
             (os.path.join(HERE, 'newer_ours.cpp'), ours),
             (os.path.join(HERE, 'newer_sdk.cc'), build.side_flags('sdk'))]
    files += [(s, ours) for s in build.runtime_sources()]
    target = os.path.join(folder, 'newer_test.exe')
    link(target, compile_objects(folder, files))
    return subprocess.run([target, str(args.jobs)]).returncode


def test_helpers(folder, args):
    if not build.WINDOWS:
        print('helpers: skipped, the reference SDK here is the Windows one')
        return 0
    os.environ['BF_GAME_CODE'] = 'context'
    lib = os.path.join(os.path.dirname(build.sdk_include()), 'lib')
    if not os.path.exists(os.path.join(lib, 'rexruntime.lib')):
        print('helpers: skipped, SDK 0.10 has no library in %s' % lib)
        return 0
    ours = ['-I' + build.INCLUDE, '-DBF_RUNTIME_SDK_0_10']
    files = [(os.path.join(HERE, 'helpers_test.cpp'), ours),
             (os.path.join(HERE, 'helpers_ours.cpp'), ours),
             (os.path.join(HERE, 'helpers_sdk.cpp'), build.side_flags('sdk'))]
    files += [(s, ours) for s in build.runtime_sources()]
    target = os.path.join(folder, 'helpers_test.exe')
    parts = compile_objects(folder, files)
    link(target, parts + [os.path.join(lib, n) for n in ('rexruntime.lib', 'spdlog.lib', 'fmt.lib')])
    env = dict(os.environ)
    env['PATH'] = os.path.join(os.path.dirname(build.sdk_include()), 'bin') + os.pathsep + env['PATH']
    return subprocess.run([target, str(args.jobs)], env=env).returncode


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('tests', nargs='*', default=['runtime', 'newer', 'helpers'])
    parser.add_argument('--jobs', type=int, default=6)
    args = parser.parse_args()
    failed = 0
    for name, run in (('runtime', test_runtime), ('newer', test_newer), ('helpers', test_helpers)):
        if name in args.tests:
            folder = os.path.join(build.OUT, 'tests', name)
            os.makedirs(folder, exist_ok=True)
            failed |= run(folder, args)
    return failed


if __name__ == '__main__':
    sys.exit(main())
