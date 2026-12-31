"""Builds and runs the tests of the sky, the weather and the night (docs/r2d/sky.md).

The test "sky" first runs the reference: NativeXRenderer's own sky on DiligentCore out of the finished build of Reborn
0.4.8.14 (reference.cpp, with that build's own flags and libraries), when its pictures are not there yet.

It makes the shader programs (../shaders.py), configures test/CMakeLists.txt with the compiler of Reborn's private
build, as the other features' tests do (on Windows the clang of Visual Studio after vcvars64, with Ninja), builds with
two jobs and runs the programs asked for. Everything goes to build/r2d-sky/. Each step waits until nobody plays on this
PC and it has 10 GB of memory to promise, and a build goes on where the guard of that memory stopped a compiler (rules
15 and 16 in docs/recomp-into-decomp.md). On Windows it stands back for the rest of the PC: all that it starts runs one step
below normal priority and on eight processors at most.

With --rules the tests run under the checking layer of ../../api/test/rules: it says where a pass counts on what this PC's
card forgives and another maker's need not. --rules 1 and --rules 2 paint the texels that nobody has written, loud or as
no number, so that a pass that reads them shows it in the pictures. What it found goes to build/r2d-sky/rules/.

With --turns N the test "sky" measures only: what each pass takes of the card and of the processor at 2560 x 1440, in both
programs, case by case in turns. Of N rounds the least counts, so that other programs of the PC do not.

Usage: python -I port/renderer/features/weather/test/run.py [gfx ...] [--no-validation] [--device N] [--build-only]
           [--rules 0|1|2] [-- arguments of the test]
       python -I port/renderer/features/weather/test/run.py sky --turns N [CASE ...]
       python -I port/renderer/features/weather/test/run.py sky --linux    (only builds, for a card of another maker)
Exit code 0 when the build and every check passed.
"""
import argparse
import ctypes
import hashlib
import importlib.util
import inspect
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[4]
OUT = ROOT / 'build' / 'r2d-sky'
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'port' / 'renderer' / 'backend' / 'test')]
import bflib  # noqa: E402
import quiet  # noqa: E402

spec = importlib.util.spec_from_file_location('runtime_build', ROOT / 'port' / 'runtime' / 'build' / 'runtime_build.py')
runtime_build = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runtime_build)

TESTS = {'gfx': 'bf_weather_gfx_test', 'library': 'bf_render_weather', 'lamps': 'bf_weather_lamps_test',
         'event_view': 'bf_event_view_test', 'event_bulbs': 'bf_event_bulbs_test', 'event_mips': 'bf_event_mips_test',
         'event_things': 'bf_event_things_test', 'event_draws': 'bf_event_draws_test', 'event_heads': 'bf_event_heads_test',
         'sky': 'bf_weather_sky_test'}
BUILD_ONLY = {'library'}  # no program: it only has to compile


def headers():
    path = ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    if not (path / 'vulkan' / 'vulkan_core.h').exists():
        sys.exit('run.py: no Vulkan headers at %s' % path)
    return path


def stand_back(most=8):
    """One step below normal, and on the last MOST of the processors that this program may use: what it starts takes over
    both. (On all sixteen the sky's test gave matches that ran beside it frames of more than 50 ms.)"""
    if sys.platform != 'win32':
        return
    k = ctypes.WinDLL('kernel32')
    k.GetCurrentProcess.restype = ctypes.c_void_p
    k.SetPriorityClass.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    k.GetProcessAffinityMask.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.POINTER(ctypes.c_size_t)]
    k.SetProcessAffinityMask.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
    me, mine, there = k.GetCurrentProcess(), ctypes.c_size_t(), ctypes.c_size_t()
    k.SetPriorityClass(me, subprocess.BELOW_NORMAL_PRIORITY_CLASS)
    if k.GetProcessAffinityMask(me, ctypes.byref(mine), ctypes.byref(there)):
        bits = [1 << i for i in range(64) if mine.value >> i & 1]
        k.SetProcessAffinityMask(me, sum(bits[-most:]))


def wait_for_pc():
    """Until nobody plays on this PC, it has memory to promise (rules 15 and 16 in docs/recomp-into-decomp.md), and no test
    measures with the PC to itself (game_test.py --alone): these programs take the card. One that still stands in the line
    does not count, for the line can be an hour long."""
    quiet.wait()
    runtime_build.wait_for_player()
    runtime_build.wait_for_memory()


def run_logged(command, log, tail=0, env=None):
    # (Stopped when somebody starts to play, and begun again once that game is over.)
    p = quiet.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding='utf-8', errors='replace',
                  env=env)
    log.write_text(p.stdout, encoding='utf-8')
    lines = [x for x in p.stdout.splitlines() if '[native_x_renderer]' not in x]  # (the log has them)
    print('\n'.join(lines[-tail:] if tail and not p.returncode else lines[:400] + lines[400:][-3:]))  # (the last ones say how it went)
    return p.returncode


def build_logged(script, log):
    """A build, again as long as it was only stopped: a compiler that dies without a word was ended by the PC's guard."""
    for _ in range(8):
        wait_for_pc()
        code = run_logged(['cmd.exe', '/c', str(script)], log, 3)
        if not code or 'error:' in log.read_text(encoding='utf-8'):
            break
    return code


def shaders(out, extra=None):
    command = [sys.executable, '-I', str(HERE.parent / 'shaders.py'), '--out', str(out)]
    if extra:
        command += ['--extra', str(extra)]
    if subprocess.run(command).returncode:
        sys.exit('run.py: the shaders did not compile')


# The sums of a program that stand for themselves (SPIR-V's NoContraction), for the programs that have some. The word
# "precise" on one number of a text gives it to all that the number is made of, through every function and the program's
# output: once one word did that to 1,673 sums of the haze, and the rain's rings and the snow lay elsewhere on every card.
EXACT = {'sky_fog_ps': 2, 'sky_fog_lean_ps': 2, 'sky_fog_snow_read_ps': 2}  # (the haze's last sum, CutSum)


def exact_sums(out):
    """Counts them in the programs that shaders.py has just listed and ends the test when a number is not the one above."""
    counts = {}
    for name in sorted(set(re.findall(r'\b(\w+)\.spv\b', (out / 'weather_shaders.cpp').read_text(encoding='utf-8')))):
        data = (out / (name + '.spv')).read_bytes()
        words, at, n = struct.unpack('<%dI' % (len(data) // 4), data), 5, 0
        while at < len(words):
            n += words[at] & 0xFFFF == 71 and words[at + 2] == 42  # OpDecorate, NoContraction
            at += words[at] >> 16
        counts[name] = n
    wrong = ['%s has %d, not %d' % (k, n, EXACT.get(k, 0)) for k, n in counts.items() if n != EXACT.get(k, 0)]
    if wrong or not counts:
        sys.exit('run.py: the sums that stand for themselves: %s (EXACT)' % ('; '.join(wrong) or 'no program was found'))


def build(targets):
    OUT.mkdir(parents=True, exist_ok=True)
    shaders(OUT / 'shaders')
    exact_sums(OUT / 'shaders')
    shaders(OUT / 'test_shaders', HERE / 'shaders')
    script = OUT / 'build.cmd'
    cmake = OUT / 'cmake'
    # Without debug data, 22 MB for each program and build; BF_TEST_PDB=1 has it, for the lines of a crash.
    flags = '-O2 -DNDEBUG' + (' -g -Xclang -gcodeview' if os.environ.get('BF_TEST_PDB') == '1' else '')
    script.write_text('\r\n'.join([
        '@echo off', 'setlocal',
        'for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe" '
        '-latest -products * -property installationPath`) do set VSPATH=%%i',
        'call "%VSPATH%\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul || exit /b 1',
        'set PATH=%VSPATH%\\VC\\Tools\\Llvm\\x64\\bin;%PATH%',
        'cmake -G Ninja -S "{}" -B "{}" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++ '
        '-DCMAKE_CXX_FLAGS_RELWITHDEBINFO="{}" -DBF_VULKAN_HEADERS="{}" -DBF_WEATHER_SHADERS="{}" -DBF_EXTRA_SHADERS="{}" -DBF_LOCAL="{}" || exit /b 1'.format(
            HERE, cmake, flags, headers().as_posix(), (OUT / 'shaders').as_posix(), (OUT / 'test_shaders').as_posix(),
            (Path(bflib.main_root()) / 'local').as_posix()),
        'cmake --build "%s" -j 2 --target %s || exit /b 1' % (cmake, ' '.join(targets)), '']), encoding='utf-8')
    print('== build')
    if build_logged(script, OUT / 'build.log'):
        print('run.py: the build failed (log: %s)' % (OUT / 'build.log'))
        sys.exit(2)


def build_for_linux(targets):
    """The same programs for Linux, by the clang of the WSL of this PC. Theirs is the folder build/r2d-sky/linux."""
    core = ROOT / 'build' / 'reborn' / 'linux' / 'libraries' / 'weathersphere' / 'x86_64-unknown-linux-gnu' / 'release'
    core = core / 'libweathersphere_ffi.a'
    if not core.exists():
        sys.exit("run.py: no core of WeatherSphere's for Linux: python -I port/reborn/build/reborn_build.py weathersphere-for-linux")
    shaders(OUT / 'shaders')
    exact_sums(OUT / 'shaders')
    shaders(OUT / 'test_shaders', HERE / 'shaders')

    def there(path):
        path = Path(path)
        return '/mnt/%s%s' % (path.drive[0].lower(), path.as_posix()[2:])

    # The files that shaders.py writes name a header, the programs and the pictures by their paths, which are others there.
    for made_here in sorted(OUT.glob('shaders/*.cpp')) + sorted(OUT.glob('test_shaders/*.cpp')):
        text = re.sub(r'(?<=")[A-Z]:/[^"]*(?=")', lambda m: there(m.group()), made_here.read_text(encoding='utf-8'))
        to = OUT / 'linux' / made_here.parent.name / made_here.name
        to.parent.mkdir(parents=True, exist_ok=True)
        if not to.exists() or to.read_text(encoding='utf-8') != text:
            to.write_text(text, encoding='utf-8', newline='\n')
    given = {'CMAKE_BUILD_TYPE': 'Release', 'CMAKE_CXX_COMPILER': 'clang++-20', 'BF_VULKAN_HEADERS': there(headers()),
             'BF_WEATHER_SHADERS': there(OUT / 'linux' / 'shaders'), 'BF_EXTRA_SHADERS': there(OUT / 'linux' / 'test_shaders'),
             'BF_WEATHER_CORE': there(core), 'BF_LOCAL': there(Path(bflib.main_root()) / 'local')}
    made = there(OUT / 'linux')
    commands = ['cmake -G Ninja -S "%s" -B "%s" %s' % (there(HERE), made, ' '.join('"-D%s=%s"' % x for x in given.items())),
                'cmake --build "%s" -j 2 --target %s' % (made, ' '.join(targets))]
    print('== build for Linux')
    wait_for_pc()
    if run_logged(['wsl.exe', '-d', 'Ubuntu-24.04', '--exec', 'bash', '-c', ' && '.join(commands)], OUT / 'build_linux.log', 3):
        print('run.py: the build for Linux failed (log: %s)' % (OUT / 'build_linux.log'))
        sys.exit(2)


def edge(text, start):
    """The variables of one build edge of a Ninja file."""
    at = text.index(start)
    block = text[at:text.index('\n\n', at)]
    return {m.group(1): m.group(2) for m in re.finditer(r'^  (\w+) = (.*)$', block, re.M)}


def reference_program():
    """Compiles and links reference.cpp as NativeXRenderer's sky.cpp is compiled, against that build's libraries."""
    made = Path(bflib.main_root()) / 'local' / 'reborn-0814' / 'bf' / 'out' / 'build' / 'bf-dev'
    if not (made / 'build.ninja').exists():
        sys.exit('run.py: no finished build of Reborn 0.4.8.14 at %s' % made)
    folder = OUT / 'reference'
    folder.mkdir(parents=True, exist_ok=True)
    program = folder / 'bf_weather_reference.exe'
    sources = [HERE / n for n in ('reference.cpp', 'reference_clock.cpp', 'scene.cpp')] + [HERE.parent / 'weather_emitters.cpp']
    also = [HERE / n for n in ('sky_run.h', 'weather_parts.h', 'scene.h', 'full_power.h')]
    also += [HERE.parent / 'weather_emitters.h'] + sorted((HERE / 'shaders').glob('test_*'))
    key = hashlib.sha256(b''.join(p.read_bytes() for p in sources + also)
                         + inspect.getsource(reference_program).encode()).hexdigest()
    stamp = folder / 'made.txt'
    if program.exists() and stamp.exists() and stamp.read_text() == key:
        return program, made, key
    ninja = (made / 'build.ninja').read_text(encoding='utf-8')
    compile_ = edge(ninja, 'build third_party/native-x-renderer/CMakeFiles/native_x_renderer.dir/src/sky.cpp.obj:')
    link = edge(ninja, 'build bf1943.exe')
    own = made.parents[2] / 'third_party' / 'native-x-renderer' / 'src'
    libraries = []
    for item in link['LINK_LIBRARIES'].split():
        libraries.append(item if item.startswith('-') else '"%s"' % (made / item).as_posix())
    # Everything goes through response files: the lines are long.
    flags = compile_['FLAGS'].replace('-g -Xclang -gcodeview', '')
    (folder / 'compile.rsp').write_text(' '.join([compile_['DEFINES'], flags,
                                                  '-I"%s"' % own.as_posix(), compile_['INCLUDES'],
                                                  '-I"%s"' % (own.parents[1] / 'weathersphere' / 'backends' / 'diligent').as_posix(),
                                                  '-Wno-deprecated-declarations']), encoding='utf-8')
    (folder / 'link.rsp').write_text(' '.join(
        ['"%s"' % p.as_posix() for p in [folder / (s.stem + '.obj') for s in sources] +
         [made / 'CMakeFiles' / 'bf1943.dir' / 'src' / 'compat' / n for n in ('cvar.cpp.obj', 'cvar_bridge.cpp.obj')]] +
        ['-o "%s"' % program.as_posix(), '--no-default-config -D_DLL -D_MT -Xclang --dependent-lib=msvcrt',
         '-Xlinker /subsystem:console -fuse-ld=lld'] + libraries), encoding='utf-8')
    script = folder / 'build.cmd'
    script.write_text('\r\n'.join([
        '@echo off', 'setlocal',
        'for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe" '
        '-latest -products * -property installationPath`) do set VSPATH=%%i',
        'call "%VSPATH%\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul || exit /b 1',
        'set PATH=%VSPATH%\\VC\\Tools\\Llvm\\x64\\bin;%PATH%'] +
        ['clang++ @"%s" -c "%s" -o "%s" || exit /b 1' % ((folder / 'compile.rsp').as_posix(), p.as_posix(),
                                                        (folder / (p.stem + '.obj')).as_posix()) for p in sources] +
        ['clang++ @"%s" || exit /b 1' % (folder / 'link.rsp').as_posix(), '']), encoding='utf-8')
    print('== build the reference')
    if build_logged(script, folder / 'build.log'):
        sys.exit('run.py: the reference did not build (log: %s)' % (folder / 'build.log'))
    stamp.write_text(key)
    return program, made, key


def rules(name, paint):
    """What a test needs in its environment to run under the checking layer, and what shows the layer's findings then."""
    where = HERE.parents[1] / 'api' / 'test' / 'rules' / 'run.py'
    spec = importlib.util.spec_from_file_location('rules_run', where)
    layer = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(layer)
    folder = OUT / 'rules'
    folder.mkdir(parents=True, exist_ok=True)
    for old in folder.glob(name + '.*'):
        old.unlink()

    def findings():
        out = subprocess.run([sys.executable, '-I', str(where), 'show', *map(str, folder.glob(name + '.*.tsv')), '--program',
                              str(OUT / 'cmake')], capture_output=True, text=True, encoding='utf-8', errors='replace').stdout
        (folder / (name + '.txt')).write_text(out, encoding='utf-8')
        kinds = [x for x in out.splitlines() if x and not x.startswith((' ', '['))]
        print('\n'.join(['the checking layer, all of it in %s:' % (folder / (name + '.txt'))] + kinds))

    return dict(layer.environment(str(folder / name)), **({'BF_RULES_PAINT': str(paint)} if paint else {})), findings


# The wet copies of 0.4.8.14 are made with controls read through a pointer to a variable that is gone, which can end its
# program: that case runs apart, up to four times.
CRASHES = 'models'


# NativeXRenderer's side gives a case's memory back only at its end. All cases in one run no longer fit into a card of 12 GB:
# on 27 December 2026 "strike" found none left, twice, with nothing else at work. So the later ones are a run of their own.
LATER = ('stars,moon_half,moon_full,june_dawn,december_noon,song,neon,show_lights,show_club,show_storm,show_christmas,wakes,'
         'flight,flight_storm,respawn,larger,next_round,after_snow,strike,strike_reduced,strike_minimal,strike_off')


def parts(args):
    if '--case' in args:
        return [args]
    return [args + ['--not', CRASHES + ',' + LATER], args + ['--case', LATER], args + ['--case', CRASHES]]


def each_case(args):
    """The arguments with one case each, when they name several. A frame's number and the noise's step go on from case to
    case, so the pictures of a case after another are not those of the case alone: on 26 December 2026 the reference wrote
    2.9 GB for 16 mixtures of 20 cases. Alone, each case is drawn once and kept for all who ask for it."""
    if '--case' not in args:
        return [args]
    at = args.index('--case') + 1
    return [args[:at] + [case] + args[at + 1:] for case in args[at].split(',')]


def reference(args, name):
    """The folder with the reference's files for these arguments. The checkouts of one PC share them, each under the mark of what
    made it: the same sources make the same pictures, and they take minutes, 7 GB of memory and 5 GB of the drive."""
    program, made, key = reference_program()
    shared = Path(bflib.main_root()) / 'local' / 'r2d' / 'sky-reference'
    folder = shared / key[:16] / name
    stamp = folder / 'done.txt'
    want = key + ' '.join(args)
    if not (stamp.exists() and stamp.read_text() == want):
        print('== run the reference (%s)' % name)
        # In a folder of its own until all of it is there: another checkout may be at the same pictures.
        own = shared / key[:16] / ('%s.%d' % (name, os.getpid()))
        own.mkdir(parents=True)
        env = dict(os.environ, PATH='%s;%s' % (made, os.environ['PATH']))
        for part in parts(args):
            for _ in range(4 if CRASHES in part and '--not' not in part else 1):
                wait_for_pc()
                code = run_logged([str(program), '--out', str(own), '--shaders', str(HERE / 'shaders')] + part,
                                  own / 'reference.log', env=env)
                if not code:
                    break
            if code:
                sys.exit('run.py: the reference ended with %s (log: %s)' % (code, own / 'reference.log'))
        (own / 'done.txt').write_text(want)
        if not (stamp.exists() and stamp.read_text() == want):
            shutil.rmtree(folder, ignore_errors=True)
            own.rename(folder)
        else:
            shutil.rmtree(own, ignore_errors=True)
    os.utime(stamp)
    for old in shared.glob('*/*'):  # what no test has asked for in three days
        if old != folder and time.time() - max(p.stat().st_mtime for p in (old, old / 'done.txt') if p.exists()) > 3 * 86400:
            shutil.rmtree(old, ignore_errors=True)
    return folder


TIMED = 'day noon_broken dusk night lamps fires fog in_clouds storm hurricane rain_cover wet_ground snow sea panes'.split()


def turns(rounds, cases):
    """The times of the passes: the original, ours, the original, ours and so on, each case for itself."""
    program, made, _ = reference_program()
    folder = OUT / 'reference' / 'turns'
    folder.mkdir(parents=True, exist_ok=True)
    (folder / 'reference_times.txt').unlink(missing_ok=True)  # the reference writes behind what is there
    env = dict(os.environ, PATH='%s;%s' % (made, os.environ['PATH']))
    least = {}  # (case, pass): [ours on the card, there, ours on the processor, there]

    def note(what, at, ms):
        row = least.setdefault(what, [1e9] * 4)
        row[at] = min(row[at], ms)

    for number in range(rounds):
        for case in cases:
            wait_for_pc()
            args = ['--times', '--size', '2560', '1440', '--case', case]
            code = run_quiet([str(program), '--out', str(folder), '--shaders', str(HERE / 'shaders')] + args, env)[0]
            if code:
                sys.exit('run.py: the reference ended with %s' % code)
            for line in (folder / 'reference_times.txt').read_text().splitlines():
                name, part, gpu, cpu = line.split()
                note((name, part), 1, float(gpu)), note((name, part), 3, float(cpu))
            _, out = run_quiet([str(OUT / 'cmake' / (TESTS['sky'] + '.exe')), '--reference', str(folder)] + args)
            for m in re.finditer(r'^(\S+) (\S+)\s+gpu\s+([\d.]+) ms, reference.*cpu\s+([\d.]+) ms, reference', out, re.M):
                note((m[1], m[2]), 0, float(m[3])), note((m[1], m[2]), 2, float(m[4]))
        rows = {k: v for k, v in least.items() if max(v) < 1e9}
        text = ['%-14s %-9s card %7.3f here %7.3f there   processor %6.3f here %6.3f there' % (*k, *v) for k, v in rows.items()]
        text.append('all of it: card %.2f here %.2f there, processor %.2f here %.2f there' % tuple(map(sum, zip(*rows.values()))))
        (OUT / 'turns.txt').write_text('\n'.join(text) + '\n', encoding='utf-8')
        print('%s: round %d of %d' % (time.strftime('%H:%M:%S', time.gmtime()), number + 1, rounds), flush=True)
    print('\n'.join(text))
    return 0


def run_quiet(command, env=None):
    p = subprocess.run(command, capture_output=True, text=True, encoding='utf-8', errors='replace', env=env)
    return p.returncode, p.stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('tests', nargs='*', help='%s (default: all)' % ', '.join(TESTS))
    ap.add_argument('--no-validation', action='store_true')
    ap.add_argument('--device', type=int)
    ap.add_argument('--build-only', action='store_true')
    ap.add_argument('--rules', type=int, choices=(0, 1, 2))
    ap.add_argument('--turns', type=int)
    ap.add_argument('--linux', action='store_true')
    argv, rest = sys.argv[1:], []
    if '--' in argv:
        argv, rest = argv[:argv.index('--')], argv[argv.index('--') + 1:]
    opts = ap.parse_args(argv)
    stand_back()
    names = opts.tests or list(TESTS)
    if opts.turns:
        build([TESTS['sky']])
        return turns(opts.turns, names[1:] or TIMED)
    for name in names:
        if name not in TESTS:
            sys.exit('run.py: no test %s' % name)
    if opts.linux:
        build_for_linux([TESTS[n] for n in names])
        return 0
    build([TESTS[n] for n in names])
    if opts.build_only:
        return 0
    args = rest + (['--no-validation'] if opts.no_validation else [])
    if opts.device is not None:
        args += ['--device', str(opts.device)]
    failed = 0
    # (without the reference's pictures)
    alone = any(a in rest for a in ('--pipelines', '--stop', '--snow-comes', '--reach', '--lean', '--lens', '--kinds', '--points',
                                    '--half', '--mirror', '--beside', '--air', '--volume', '--by-turns', '--parts', '--low-sun'))
    alone = alone or '--refuse' in rest
    for name in [n for n in names if n not in BUILD_ONLY]:
        env, findings = rules(name, opts.rules) if opts.rules is not None else ({}, lambda: None)
        compared = name == 'sky' and not alone
        for asked in each_case(args) if compared else [args]:
            extra = []
            if compared:
                # The reference takes the arguments that change what is drawn.
                keep, i = [], 0
                while i < len(asked):
                    count = {'--case': 2, '--size': 3, '--times': 1, '--variants': 1}.get(asked[i], 0)
                    keep += asked[i:i + count]
                    i += max(count, 1)
                folder = '_'.join(['sky'] + [a.strip('-') for a in keep])
                if len(folder) > 60:  # (a path of Windows has 260 letters)
                    folder = folder[:50] + '_' + hashlib.sha256(folder.encode()).hexdigest()[:8]
                extra = ['--reference', str(reference(keep, folder))]
            # In the reference's parts: a frame's number and the noise's step go on from case to case.
            for part in parts(asked) if compared else [asked]:
                print('== run %s' % ' '.join([name] + part))
                wait_for_pc()
                code = run_logged([str(OUT / 'cmake' / (TESTS[name] + '.exe'))] + extra + part, OUT / ('%s.log' % name),
                                  env=dict(os.environ, **env))
                if code:
                    print('run.py: %s ended with %s' % (name, code))
                failed |= code != 0
        findings()
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
