"""Build and run the host tests of the platform audio output (task T-0056), without the game.

  python -I port/platform/audio/output/tests/run.py [--cxx <compiler>]

Windows: clang++ (the llvm mingw toolchain, as scripts/ci/check_cpp.py finds it). Linux (WSL): g++, or clang++.
The programs go to build/audio_output_tests/ under the repository (ignored by git):

  audio_output_tests  the entries, the clients, the worker, the first downmix. Its reference is conversion.h of SDK
                      0.10, from the private copy of Reborn 0.4.8 in local/reborn-048 (C++23 and SSE 4.1, as the SDK
                      builds it).
  audio_mix_tests     the mix and the output system of SDK 0.12. Its reference is src/apu/mix.cpp of the private copy
                      of Reborn 0.4.8.14 in local/reborn-0814.

  played_sound_tests  our SDL3 device with SDL's own code on sound devices that the test plays: every rate and
                      layout, none at all, devices that go, come back, refuse to open or take the default's place.

Without a copy the comparison is left out and the program says so. Exit code 0 when every check passes.
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUTPUT = os.path.dirname(HERE)
ROOT = os.path.abspath(os.path.join(OUTPUT, '..', '..', '..', '..'))
KNOWN = [os.path.expanduser(r'~\.local\share\retcomm\toolchains\cmake-clang-v1\latest\bin\clang++.exe')]


def compiler(args):
    if '--cxx' in args:
        return args[args.index('--cxx') + 1]
    names = ['clang++'] if os.name == 'nt' else ['g++', 'clang++']
    for cand in [os.environ.get('CXX')] + [shutil.which(n) for n in names] + KNOWN:
        if cand and (os.path.exists(cand) or shutil.which(cand)):
            return cand
    raise SystemExit('no C++ compiler found: pass --cxx')


def sdk_include():
    # The main checkout's local/ when run from a worktree (wt/<unit>), else this tree's. local/reborn is Reborn
    # 0.4.8.7 on SDK 0.12 since T-0233, which has no conversion.h; the SDK 0.10 copy is local/reborn-048.
    for root in (ROOT, os.path.dirname(os.path.dirname(ROOT))):
        for copy in ('reborn', 'reborn-048'):
            inc = os.path.join(root, 'local', copy, 'sdk', 'src-bf', 'include')
            if os.path.exists(os.path.join(inc, 'rex', 'audio', 'conversion.h')):
                return inc
    return None


def sdk12_source():
    """The SDK source tree of Reborn 0.4.8.14 (local/reborn-0814), else the one of 0.4.8.7, which has no mono fold."""
    for root in (ROOT, os.path.dirname(os.path.dirname(ROOT))):
        sdk = os.path.join(root, 'local', 'reborn-0814', 'sdk', 'src-bf')
        if os.path.exists(os.path.join(sdk, 'src', 'apu', 'mix.cpp')):
            return sdk
    return None


def run(cmd):
    print(' '.join(cmd), flush=True)
    return subprocess.run(cmd).returncode


def build(cxx, out_dir, name, objects_of, extra_link):
    """Compile each (source, flags) of objects_of and link them to a program. Returns its path or None."""
    objects = []
    for src, flags in objects_of:
        obj = os.path.join(out_dir, os.path.basename(src) + '.o')
        if run([cxx] + flags + ['-c', src, '-o', obj]):
            print('build failed')
            return None
        objects.append(obj)
    exe = os.path.join(out_dir, name + ('.exe' if os.name == 'nt' else ''))
    if run([cxx] + objects + ['-o', exe] + extra_link):
        print('link failed')
        return None
    return exe


def system_diff(sdk, out_dir):
    """Our output system against the SDK's own AudioSystem, both in one program (rex/sdk12_system_diff.cpp), and our SDL3
    device on SDL's own test drivers (sdl3_tests.cpp). Windows only, with Visual Studio's clang and the built SDK of
    Reborn 0.4.8.14: its headers need Microsoft's library and its rexbase.dll and SDL3.dll."""
    install = os.path.join(sdk, 'out', 'install', 'win-amd64')
    if not os.path.exists(os.path.join(install, 'lib', 'rexbase.lib')):
        print('note: the SDK of local/reborn-0814 is not built; the output system is not compared with its own')
        return 0
    sys.path.insert(0, os.path.join(ROOT, 'scripts', 'ci'))
    import check_cpp
    cxx, why = check_cpp.find_msvc_clang()
    if not cxx:
        print('note: %s; the output system is not compared with the SDK' % why)
        return 0
    os.makedirs(out_dir, exist_ok=True)
    base = ['-march=x86-64-v2', '-O2', '-DNDEBUG', '-std=c++23', '-D_DLL', '-D_MT', '-Xclang', '--dependent-lib=msvcrt',
            '-ffp-model=strict', '-fno-strict-aliasing', '-fno-char8_t', '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN',
            '-D_CRT_SECURE_NO_WARNINGS']
    ours = base + ['-Wall', '-Wextra', '-Werror', '-Wno-overriding-option', '-I' + OUTPUT]
    # The flags the SDK's own build gives these files (its compile_commands.json).
    theirs = base + ['-w', '-DREX_BUILDING_APU', '-I' + sdk, '-I' + os.path.join(sdk, 'src'),
                     '-I' + os.path.join(sdk, 'include'),
                     '-I' + os.path.join(sdk, 'out', 'build', 'win-amd64-bf', 'include')]
    core = [(os.path.join(OUTPUT, n), ours) for n in ('downmix.cpp', 'output_core.cpp', 'output_system.cpp')]
    env = dict(os.environ, PATH=os.path.join(install, 'bin') + os.pathsep + os.environ.get('PATH', ''))
    diff = build(cxx, out_dir, 'sdk12_system_diff',
                 core + [(os.path.join(HERE, 'rex', 'sdk12_system_diff.cpp'), theirs + ['-I' + OUTPUT]),
                         (os.path.join(sdk, 'src', 'apu', 'audio_system.cpp'), theirs),
                         (os.path.join(sdk, 'src', 'apu', 'mix.cpp'), theirs),
                         # Memory goes between this program and rexbase.dll, which has its own new and delete.
                         (os.path.join(sdk, 'cmake', 'rexglue_host_alloc_stub.cpp'), theirs)],
                 ['-fuse-ld=lld', os.path.join(install, 'lib', 'rexbase.lib')])
    sdl = ['-DBF_HAVE_SDL3', '-isystem', os.path.join(install, 'include')]
    device = build(cxx, out_dir, 'sdl3_tests',
                   core + [(os.path.join(OUTPUT, 'sdl3_device.cpp'), ours + sdl),
                           (os.path.join(HERE, 'sdl3_tests.cpp'), ours + sdl)],
                   ['-fuse-ld=lld', os.path.join(install, 'lib', 'SDL3.lib')])
    if not diff or not device:
        return 1
    failed = 0
    for command in ([diff], [device, out_dir]):
        code = subprocess.run(command, env=env).returncode
        if code:
            print('%s ended with %d' % (os.path.basename(command[0]), code))
            failed = 1
    return failed


def played_devices(out_dir):
    """Our SDL3 device on sound devices that a test plays (played_sound_tests.cpp): SDL's own code from our own build of
    it, with a sound driver of ours in the place that SDL keeps for one. Windows only, as our build of SDL is made with
    Visual Studio's clang there."""
    port = os.path.join(ROOT, 'port')
    sys.path[:0] = [os.path.join(port, 'reborn', 'build'), os.path.join(port, 'runtime', 'build')]
    import library_build
    import runtime_build
    import sdl_build
    sdl, folder = os.path.join(port, 'third_party', 'sdl3'), os.path.join(ROOT, 'build', 'reborn', 'windows', 'libraries', 'sdl3')
    sdl_build.library(sdl, folder)
    os.makedirs(out_dir, exist_ok=True)
    c = library_build.flags() + ['-DUSING_GENERATED_CONFIG_H', '-DSDL_AUDIO_DRIVER_PRIVATE=1', '-I' + HERE] + \
        ['-I' + p for p in (os.path.join(folder, 'config'), os.path.join(sdl, 'include'), os.path.join(sdl, 'src'))]
    ours = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-msse4.1', '-D_DLL', '-D_MT', '-Xclang',
            '--dependent-lib=msvcrt', '-DNOMINMAX', '-D_CRT_SECURE_NO_WARNINGS', '-DBF_HAVE_SDL3', '-I' + OUTPUT,
            '-I' + HERE, '-isystem', os.path.join(sdl, 'include')]
    parts = []
    for source, flags in [(os.path.join(sdl, 'src', 'audio', 'SDL_audio.c'), c), (os.path.join(HERE, 'played_sound.c'), c),
                          (os.path.join(HERE, 'played_sound_tests.cpp'), ours)] + \
                         [(os.path.join(OUTPUT, n), ours)
                          for n in ('downmix.cpp', 'output_core.cpp', 'output_system.cpp', 'sdl3_device.cpp')]:
        target = os.path.join(out_dir, os.path.basename(source) + '.o')
        tool = runtime_build.tool('clang++' if source.endswith('.cpp') else 'clang')
        if run([tool] + flags + ['-c', source, '-o', target]):
            print('build failed')
            return 1
        parts.append(target)
    with open(os.path.join(folder, 'link.rsp'), encoding='utf-8') as inp:
        parts += [os.path.join(ROOT, p) for p in inp.read().replace('"', '').splitlines()
                  if p and not p.endswith('/audio_SDL_audio.o')]
    response = os.path.join(out_dir, 'link.rsp')
    with open(response, 'w', encoding='utf-8') as out:
        out.write('\n'.join('"%s"' % p.replace('\\', '/') for p in parts))
    exe = os.path.join(out_dir, 'played_sound_tests.exe')
    if run([runtime_build.tool('clang++'), '-fuse-ld=lld', '-o', exe, '@' + response] +
           ['-l' + n for n in sdl_build.WINDOWS_LIBRARIES]):
        print('link failed')
        return 1
    return subprocess.run([exe]).returncode


def main():
    cxx = compiler(sys.argv[1:])
    out_dir = os.path.join(ROOT, 'build', 'audio_output_tests')
    os.makedirs(out_dir, exist_ok=True)
    common = ['-O2', '-Wall', '-Wextra', '-Werror', '-msse4.1']
    if os.name != 'nt':
        common.append('-pthread')
    ours = ['-std=c++20'] + common + ['-I' + OUTPUT]
    threads = [] if os.name == 'nt' else ['-pthread']
    core = [(os.path.join(OUTPUT, n), ours) for n in ('downmix.cpp', 'output_core.cpp', 'thread_priority.cpp')]

    ref = ['-std=c++23'] + common
    inc = sdk_include()
    if inc:
        ref += ['-DBF_HAVE_REXGLUE_SDK', '-I' + inc]
    else:
        print('note: no copy of SDK 0.10 found; the downmix is not compared with conversion.h')
    first = build(cxx, out_dir, 'audio_output_tests',
                  core + [(os.path.join(HERE, 'output_tests.cpp'), ours),
                          (os.path.join(HERE, 'rexglue_reference.cpp'), ref)], threads)

    # -w: the SDK's own headers are not ours to warn about.
    ref12 = ['-std=c++23', '-O2', '-march=x86-64-v2', '-w', '-I' + HERE]
    sdk = sdk12_source()
    if sdk:
        ref12 += ['-DBF_HAVE_SDK12', '-I' + os.path.join(sdk, 'src'), '-I' + os.path.join(sdk, 'include')]
    else:
        print('note: no copy of Reborn 0.4.8.14 found; the mix is not compared with its mix.cpp')
    second = build(cxx, out_dir, 'audio_mix_tests',
                   core + [(os.path.join(OUTPUT, 'output_system.cpp'), ours),
                           (os.path.join(HERE, 'mix_tests.cpp'), ours),
                           (os.path.join(HERE, 'sdk12_reference.cpp'), ref12)], threads)
    if not first or not second:
        return 1
    results = [subprocess.run([exe]).returncode for exe in (first, second)]
    if sdk and os.name == 'nt':
        results.append(system_diff(sdk, os.path.join(out_dir, 'msvc')))
    if os.name == 'nt':
        results.append(played_devices(os.path.join(out_dir, 'played')))
    return 1 if any(results) else 0


if __name__ == '__main__':
    sys.exit(main())
