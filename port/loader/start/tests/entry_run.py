"""Build and run start_entry: the title's start on our kernel state with the recompiled game code (task T-0165).

  python -I port/runtime/build/runtime_build.py compile        # the game code on our runtime, once
  python -I port/loader/start/tests/entry_run.py build
  python -I port/loader/start/tests/entry_run.py run [default.xex]

build compiles the kernel state, the loader and start_entry.cpp with the flags of the game code, writes a stub for
every kernel and XAM import the game code calls (the first stub called ends the thread), and links one program
with the game objects of runtime_build.py. No ReXGlue header or library: the include path has only our folders,
and the files each object read are checked as runtime_build.py checks them. Output goes to build/T-0165/entry/.
Windows (Visual Studio's clang) and Linux (clang++).
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
START = os.path.dirname(HERE)
PORT = os.path.dirname(os.path.dirname(START))
ROOT = os.path.dirname(PORT)
sys.path.insert(0, os.path.join(PORT, 'runtime', 'build'))
import runtime_build as rb  # noqa: E402

OUT = os.path.join(ROOT, 'build', 'T-0165', 'entry', 'windows' if rb.WINDOWS else 'linux')
EXE = os.path.join(OUT, 'start_entry' + ('.exe' if rb.WINDOWS else ''))

SOURCES = [
    os.path.join(HERE, 'start_entry.cpp'),
    os.path.join(START, 'src', 'kernel_state.cpp'),
    os.path.join(START, 'src', 'guest_thread.cpp'),
    os.path.join(PORT, 'platform', 'core', 'threads', 'threads_entries.cpp'),
    os.path.join(PORT, 'platform', 'core', 'threads', 'host_sleep.cpp'),
    os.path.join(PORT, 'platform', 'core', 'sync', 'sync_core.cpp'),
    os.path.join(PORT, 'platform', 'core', 'time', 'time_core.cpp'),
    os.path.join(PORT, 'loader', 'src', 'crypto.cpp'),
    os.path.join(PORT, 'loader', 'src', 'lzx.cpp'),
    os.path.join(PORT, 'loader', 'src', 'xex.cpp'),
    os.path.join(PORT, 'loader', 'src', 'load.cpp'),
    os.path.join(PORT, 'platform', 'core', 'memory', 'native', 'host_pages.cpp'),
    os.path.join(PORT, 'platform', 'core', 'memory', 'native', 'mapped_space.cpp'),
    os.path.join(PORT, 'platform', 'core', 'memory', 'kernel_memory.cpp'),
    os.path.join(PORT, 'platform', 'core', 'memory', 'native_heap.cpp'),
]
INCLUDES = [PORT, os.path.join(PORT, 'loader', 'include'), os.path.join(START, 'include'),
            os.path.join(PORT, 'runtime', 'include')]


def compile_one(cxx, source, obj):
    dep = obj + '.d'
    args = [cxx] + rb.common_flags() + ['-std=gnu++23'] + ['-I' + i for i in INCLUDES] + \
        ['-MD', '-MF', dep, '-c', source, '-o', obj]
    r = subprocess.run(args, capture_output=True, text=True, errors='replace')
    if r.returncode:
        return (r.stderr or r.stdout)[:4000]
    found = rb.foreign_files(rb.read_dependencies(dep))
    if found:
        return 'reads a file of an SDK: %s' % ', '.join(sorted(set(found))[:5])
    return None


def write_stubs(names):
    path = os.path.join(OUT, 'import_stubs.cpp')
    with open(path, 'w', encoding='utf-8', newline='\n') as out:
        out.write('// Written by entry_run.py: every import ends in bf_start_entry_import.\n')
        out.write('#include <cstdint>\nstruct PPCContext;\n')
        out.write('extern "C" void bf_start_entry_import(const char *name, PPCContext &ctx);\n')
        for name in names:
            out.write('extern "C" void %s(PPCContext &ctx, std::uint8_t *) { bf_start_entry_import("%s", ctx); }\n'
                      % (name, name[len('__imp__'):]))
    return path


def command_build(_args):
    game = rb.objects('ours')
    missing = [p for p in game if not os.path.exists(p)]
    if missing:
        print('the game code is not compiled (%d objects missing, first %s): run runtime_build.py compile'
              % (len(missing), missing[0]))
        return 1
    os.makedirs(OUT, exist_ok=True)
    cxx = rb.tool('clang++')
    ours = []
    for source in SOURCES:
        obj = os.path.join(OUT, os.path.splitext(os.path.basename(source))[0] + '.o')
        error = compile_one(cxx, source, obj)
        if error:
            print('FAILED %s\n%s' % (os.path.basename(source), error))
            return 1
        ours.append(obj)
    names = rb.import_names(game + ours)
    stubs = write_stubs(names)
    stub_obj = os.path.join(OUT, 'import_stubs.o')
    error = compile_one(cxx, stubs, stub_obj)
    if error:
        print('FAILED import_stubs.cpp\n%s' % error)
        return 1
    response = os.path.join(OUT, 'link.rsp')
    with open(response, 'w', encoding='utf-8') as out:
        out.write('\n'.join('"%s"' % p.replace('\\', '/') for p in game + ours + [stub_obj]))
    args = [cxx, '-fuse-ld=lld', '-o', EXE, '@' + response]
    if rb.WINDOWS:
        args += ['-lkernel32', '-Xlinker', '/STACK:0x1000000']
    else:
        args += ['-lm', '-lpthread']
    r = subprocess.run(args, capture_output=True, text=True, errors='replace')
    if r.returncode:
        print((r.stderr or r.stdout)[:8000])
        return 1
    print('built %s: %d game objects, %d of ours, %d import stubs' % (EXE, len(game), len(ours), len(names)))
    return 0


def command_run(args):
    xex = args.xex or os.path.join(rb.bflib.local_dir(), 'pkg', 'default.xex')
    r = subprocess.run([EXE, xex], timeout=120)
    return r.returncode


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='command', required=True)
    sub.add_parser('build')
    run = sub.add_parser('run')
    run.add_argument('xex', nargs='?')
    args = p.parse_args()
    return command_build(args) if args.command == 'build' else command_run(args)


if __name__ == '__main__':
    sys.exit(main())
