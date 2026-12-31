"""Build the host of Reborn's layer and link the private build with no ReXGlue library (task T-0166).

  python -I port/runtime/build/runtime_build.py compile            # the game code on our runtime, once
  python -I port/reborn/build/reborn_build.py compile --variant release
  python -I port/app/build/app_build.py compile
  python -I port/app/build/app_build.py link [--variant release|dev|all]
  python -I port/app/build/app_build.py folder [--variant release|dev|all]
  python -I port/app/build/app_build.py test [default.xex folder]

compile builds port/app/src and the platform's own files the host stands on (the loader, the kernel state, the
guest space and the groups' entries), with the flags of the game code. No file of an SDK may be read.

link is reborn_build.py's link with the host and the bindings added. Each import of the title that a group
answers natively is a function bf_app_imp_<Name>. A glue file written here defines __imp__<Name> for each one
Reborn's code does not define, registers every one by name for Reborn's own definitions (original_export), and
lists the names Reborn's code looks up, which create_host checks at the start. A name that nothing defines fails the
link.

The linked program is in build/app/<os>/<variant>/ with everything it needs beside it: scripts/r2d/game_test.py takes
that folder with --build. folder fills it again without a link, after a change of the data (program_folder.py says
what goes in). What the link writes for itself (the glue, the lists, the stubs) is in build/app/<os>/link/<variant>/.

test builds and runs port/app/tests/host_test.cpp: create_host, setup, load_image and prepare_main_thread on the
player's default.xex, the mounts and the bound imports. Nothing else is started.

Output goes to build/app/<os>/. Windows uses Visual Studio's clang, Linux clang++ 20.
"""
import argparse
import concurrent.futures
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.dirname(HERE)
PORT = os.path.dirname(APP)
ROOT = os.path.dirname(PORT)
sys.path.insert(0, os.path.join(PORT, 'runtime', 'build'))
sys.path.insert(0, os.path.join(PORT, 'reborn', 'build'))
sys.path.insert(0, HERE)
import late_threads  # noqa: E402
import program_folder  # noqa: E402
import reborn_build  # noqa: E402
import fsr3_build  # noqa: E402
import render_build  # noqa: E402
import runtime_build as rb  # noqa: E402

WINDOWS = rb.WINDOWS
OUT = os.path.join(ROOT, 'build', 'app', 'windows' if WINDOWS else 'linux')
OBJECTS = os.path.join(OUT, 'objects')
OLDEST_GLIBC = (2, 35)  # the program for Linux starts from here on: Ubuntu 22.04, Debian 12, SteamOS 3.5

# The platform's files the host links. Each needs no ReXGlue header.
PLATFORM = [
    'loader/src/crypto.cpp', 'loader/src/lzx.cpp', 'loader/src/xex.cpp', 'loader/src/load.cpp',
    'loader/start/src/kernel_state.cpp', 'loader/start/src/guest_thread.cpp',
    'platform/core/memory/native/host_pages.cpp', 'platform/core/memory/native/mapped_space.cpp',
    'platform/core/memory/kernel_memory.cpp', 'platform/core/memory/native_heap.cpp',
    'platform/core/threads/threads_entries.cpp', 'platform/core/threads/host_sleep.cpp',
    'platform/core/time/time_core.cpp', 'platform/core/time/timer_core.cpp',
    'platform/core/sync/sync_core.cpp', 'platform/core/sync/sync_entries.cpp',
    'platform/core/files/files.cpp', 'platform/core/files/guest_path.cpp', 'platform/core/files/host_fs.cpp',
    'platform/core/files/wildcard.cpp', 'platform/core/files/tree.cpp',
    'platform/core/system/system_core.cpp', 'platform/core/system/app_binding.cpp',
    'platform/net/common/overlapped.cpp', 'platform/net/common/ports.cpp', 'platform/net/common/sender_filter.cpp',
    'platform/net/common/sockaddr.cpp', 'platform/net/common/wsa_error.cpp', 'platform/net/common/wsa_wait.cpp',
    'platform/net/sockets/host_net.cpp', 'platform/net/sockets/socket_table.cpp', 'platform/net/sockets/sockets.cpp',
    'platform/net/common/online_answers.cpp', 'platform/net/common/secure_address.cpp',
    'platform/net/xnet/online_config.cpp', 'platform/net/xnet/xmsg_apps.cpp', 'platform/net/xnet/xnet_core.cpp',
    'platform/net/xam_user/notify_core.cpp', 'platform/net/xam_user/notify_sync.cpp',
    'platform/net/xam_user/overlapped_core.cpp', 'platform/net/xam_user/xam_user_core.cpp',
    'platform/net/xam_system/content_store.cpp', 'platform/net/xam_system/enumerators.cpp',
    'platform/net/xam_system/xam_system_core.cpp',
    'platform/audio/output/downmix.cpp', 'platform/audio/output/output_core.cpp',
    'platform/audio/output/output_system.cpp',
    'platform/audio/sounds/frame_reader.cpp', 'platform/audio/sounds/frames_ahead.cpp',
    'platform/audio/sounds/sound_decoder.cpp',
    'platform/split/link.cpp', 'platform/split/screen.cpp', 'platform/split/scene.cpp',
]
# The platform's files that need Reborn's libraries (FFmpeg, SDL3): compiled like port/app/reborn_side, with the
# folders and the switches they take.
REBORN_SIDE_PLATFORM = {'platform/audio/sounds/ffmpeg/ffmpeg_decoder.cpp': ([('FFmpeg',)], ['-DBF_SOUND_FFMPEG=1']),
                        'platform/audio/output/sdl3_device.cpp': ([], ['-DBF_HAVE_SDL3=1']),
                        'platform/split/pads.cpp': ([], [])}
# Linked only with Reborn's code, compiled for each variant: what its files that the groups bound here answer
# (port/reborn/src/compat_files.tsv: the sockets, the online services) gave the rest of Reborn.
REBORN_SIDE = os.path.join(APP, 'reborn_side')
# The programs of port/app/tests, in the order they run.
TESTS = ('host_test', 'render_test')
# In the layer's objects already (reborn_build.platform_sources); the test adds it.
TEST_ONLY = ['platform/audio/output/thread_priority.cpp']
# The layer's settings, its log and its count of page changes: the system group's binding reads the setting
# user_language and defines user_country. And the renderer's side of its interface to Reborn's code, which the draws
# and the features read, with its settings. The link has them in Reborn's objects; the test, which links no other code
# of Reborn, adds them. The game's job poll, its spin lock and the search for what a view sees, which are tested against
# the game's own.
TEST_REBORN = ['reborn/src/settings.cpp', 'reborn/src/shared_settings.cpp', 'reborn/src/command_line.cpp',
               'reborn/src/log.cpp', 'reborn/src/memory.cpp', 'reborn/src/job_poll.cpp', 'reborn/src/spin_lock.cpp',
               'reborn/src/visibility.cpp', 'reborn/src/occluders.cpp', 'reborn/src/disk_turn.cpp',
               'reborn/src/interface_items.cpp', 'reborn/src/sound_filter.cpp',
               'renderer/features/api/api.cpp', 'renderer/features/api/settings.cpp']
INCLUDES = [PORT, os.path.join(APP, 'include'), os.path.join(PORT, 'loader', 'include'),
            os.path.join(PORT, 'loader', 'start', 'include'), os.path.join(PORT, 'reborn', 'include'),
            os.path.join(PORT, 'runtime', 'include'),
            os.path.join(PORT, 'platform', 'net')]  # the XAM groups name "common/guest.h" from there


def slashes(path):
    return path.replace('\\', '/')


def app_sources():
    folder = os.path.join(APP, 'src')
    return [os.path.join(folder, n) for n in sorted(os.listdir(folder)) if n.endswith('.cpp')]


def object_of(source):
    relative = os.path.relpath(source, PORT).replace('\\', '/')
    return os.path.join(OBJECTS, relative.replace('/', '_')[:-4] + '.o')


def compile_one(cxx, source, extra=()):
    obj = object_of(source)
    os.makedirs(os.path.dirname(obj), exist_ok=True)
    dep = obj + '.d'
    flags = rb.common_flags() + rb.split_flags() + ['-I' + i for i in INCLUDES] + list(extra) + render_build.flags(source)
    if os.path.dirname(source) in (os.path.join(APP, 'src'), os.path.join(APP, 'tests')):
        flags += ['-Wall', '-Werror', '-Wno-unused-function']
    r = rb.compiled([cxx] + flags + ['-MD', '-MF', dep, '-c', source, '-o', obj], obj)
    if r and r.returncode:
        return source, (r.stderr or r.stdout)[:4000] or 'the compiler ended without a word (%d): build again' % r.returncode
    ours = render_build.is_renderer(source) or render_build.holds_renderer(source)
    found = (render_build if ours else rb).foreign_files(rb.read_dependencies(dep))
    if found:
        return source, 'reads a file of an SDK: %s' % ', '.join(sorted(set(found))[:5])
    return source, None


def command_compile(args):
    cxx = rb.tool('clang++')
    sources = app_sources() + [os.path.join(PORT, *p.split('/')) for p in PLATFORM + TEST_ONLY + TEST_REBORN]
    sources += render_build.sources()
    if args.only:
        sources = [s for s in sources if os.path.basename(s) in args.only]
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for source, error in pool.map(lambda s: compile_one(cxx, s), rb.own_order(sources)):
            if error:
                failed += 1
                print('FAILED %s\n%s' % (os.path.relpath(source, ROOT), error))
    print('compile: %d of %d files ok, %d of them compiled now, %d taken from another checkout, none of an SDK read'
          % (len(sources) - failed, len(sources), len(rb.RAN), len(rb.BORROWED)))
    return 1 if failed else 0


def host_objects():
    return ([object_of(s) for s in app_sources()] + [object_of(os.path.join(PORT, *p.split('/'))) for p in PLATFORM] +
            [object_of(s) for s in render_build.sources()])


def nm_symbols(paths):
    """(defined, undefined) external names of the objects."""
    response = os.path.join(OUT, 'nm.rsp')
    with open(response, 'w', encoding='utf-8') as out:
        out.write('\n'.join('"%s"' % slashes(p) for p in paths))
    r = subprocess.run([rb.tool('llvm-nm'), '--extern-only', '@' + response], capture_output=True, text=True,
                       check=True)
    defined, undefined = set(), set()
    for line in r.stdout.splitlines():
        part = line.split()
        if len(part) >= 2 and not line.rstrip().endswith(':'):
            (undefined if part[-2] in ('U', 'u') else defined).add(part[-1])
    return defined, undefined


def bound_imports():
    defined, _ = nm_symbols(host_objects())
    return sorted(name[len('bf_app_imp_'):] for name in defined if name.startswith('bf_app_imp_'))


def write_glue(folder, bound, reborn_defined, reborn_lookups):
    """The glue of one build (module docstring)."""
    path = os.path.join(folder, 'import_glue.cpp')
    with open(path, 'w', encoding='utf-8', newline='\n') as out:
        out.write('// Written by port/app/build/app_build.py for this build. Not game code.\n')
        out.write('#include <cstdint>\n#include <bf/runtime/hook.h>\n\n')
        for name in bound:
            out.write('extern "C" void bf_app_imp_%s(PPCContext &, std::uint8_t *);\n' % name)
        out.write('\n')
        for name in bound:
            if name not in reborn_defined:
                out.write('extern "C" void __imp__%s(PPCContext &ctx, std::uint8_t *base) '
                          '{ bf_app_imp_%s(ctx, base); }\n' % (name, name))
        out.write('\nnamespace {\n')
        for name in bound:
            out.write('const bf::runtime::NamedFunctionEntry g_%s("__imp__%s", bf_app_imp_%s);\n'
                      % (name, name, name))
        out.write('} // namespace\n\nnamespace bf::app {\nconst char *const *reborn_imports()\n{\n'
                  '    static const char *const names[] = {\n')
        for name in sorted(reborn_lookups):
            out.write('        "__imp__%s",\n' % name)
        out.write('        nullptr};\n    return names;\n}\n} // namespace bf::app\n')
    return path


def compile_glue(path):
    obj = path[:-4] + '.o'
    r = rb.compiled([rb.tool('clang++')] + rb.common_flags() + rb.split_flags() + ['-I' + i for i in INCLUDES] +
                    ['-MD', '-MF', obj + '.d', '-c', path, '-o', obj], obj)
    if r and r.returncode:
        raise SystemExit('the glue does not compile:\n%s' % r.stderr[:3000])
    return obj


def compile_reborn_side(cxx, variant, folder):
    """The objects of port/app/reborn_side for one variant, with the flags of Reborn's code (reborn_build.flags),
    or None when one does not compile or reads a file of ReXGlue."""
    out = []
    stage = os.path.join(reborn_build.OUT, 'stage')
    sources = [(os.path.join(REBORN_SIDE, n), [], []) for n in sorted(os.listdir(REBORN_SIDE)) if n.endswith('.cpp')]
    sources += [(os.path.join(PORT, *p.split('/')), [os.path.join(reborn_build.THIRD, *f) for f in folders], switches)
                for p, (folders, switches) in sorted(REBORN_SIDE_PLATFORM.items())]
    for source, folders, switches in sources:
        name = os.path.basename(source)
        obj = os.path.join(folder, 'side_' + name[:-4] + '.o')
        dep = obj + '.d'
        flags = reborn_build.flags(variant, stage, source) + ['-I' + PORT] + ['-isystem' + f for f in folders]
        flags += switches
        if os.path.dirname(source) == REBORN_SIDE:
            flags += ['-Wall', '-Werror', '-Wno-unused-function']
        r = rb.compiled([cxx] + flags + ['-MD', '-MF', dep, '-c', source, '-o', obj], obj, ROOT)
        if r and r.returncode:
            print('FAILED %s' % os.path.relpath(source, ROOT))
            print((r.stderr or r.stdout)[:4000])
            return None
        found = reborn_build.rexglue_files(rb.read_dependencies(dep))
        if found:
            print('%s reads ReXGlue: %s' % (name, ', '.join(sorted(set(found))[:5])))
            return None
        out.append(obj)
    return out


def hooks_known(cxx, parts):
    """Every function of the game that these objects replace, or whose own body they call, must be a replaceable one
    (runtime_build.hooked_names). Those that the list lacks go into it, and the files that hold them are compiled again."""
    defined, undefined = nm_symbols(parts)
    game = rb.declared_functions()
    bodies = {name[len('__imp__'):] for name in defined | undefined if name.startswith('__imp__')}
    new = set(rb.add_hooked((defined | bodies) & game))
    if not new:
        return True
    print('hooked.txt: %d new, their files are compiled again: %s' % (len(new), ' '.join(sorted(new)[:20])), flush=True)
    held = [source for source in rb.generated_sources() if new & set(rb.held_in(source))]
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        failed = [(source, error) for source, error in pool.map(lambda s: rb.compile_file(cxx, 'ours', s), held) if error]
    for source, error in failed:
        print('FAILED %s\n%s' % (os.path.basename(source), error))
    return not failed


def command_link(args):
    failed = 0
    bound = bound_imports()
    imports = {name[len('__imp__'):] for name in reborn_build.game_imports()}
    stray = [n for n in bound if n not in imports]
    if stray:
        raise SystemExit('bound but not imported by the title: %s' % ' '.join(stray))
    libraries = reborn_build.library_objects() + reborn_build.recast_objects()
    cxx = rb.tool('clang++')
    for variant in [args.variant] if args.variant else list(reborn_build.VARIANTS):
        layer = os.path.join(reborn_build.OUT, variant)
        with open(os.path.join(layer, 'compile.json'), encoding='utf-8') as inp:
            if json.load(inp)['failed']:
                raise SystemExit('compile %s of reborn_build.py first' % variant)
        reborn_parts = sorted(os.path.join(layer, n) for n in os.listdir(layer)
                              if n.endswith('.o') and n.startswith(('reborn_', 'layer_')))
        defined, undefined = nm_symbols(reborn_parts)
        reborn_defined = {n[len('__imp__'):] for n in defined if n.startswith('__imp__')} & imports
        # Reborn's code looks an import up by name where it defines it; the layer registers the XamInput ones.
        lookups = reborn_defined
        folder = os.path.join(OUT, 'link', variant)
        program = os.path.join(OUT, variant)
        os.makedirs(folder, exist_ok=True)
        os.makedirs(program, exist_ok=True)
        glue = compile_glue(write_glue(folder, bound, reborn_defined, lookups))
        side = compile_reborn_side(cxx, variant, folder)
        if side is None:
            failed += 1
            continue
        reborn_parts = render_build.shared_hooks(reborn_parts, folder)
        # The loader fills the function table from bf1943_init.cpp; bf1943_register.cpp does it for the runtime's tests.
        game = [o for o in rb.objects('ours') if not os.path.basename(o).startswith('bf1943_register.')]
        if not hooks_known(cxx, reborn_parts + libraries + host_objects() + side + [glue]):
            failed += 1
            continue
        parts = reborn_parts + game + libraries + host_objects() + side + [glue]
        if WINDOWS:
            parts.append(program_folder.resources(folder))
            parts += render_build.dlss_library(folder)
        else:
            parts += fsr3_build.objects()
        target = os.path.join(program, 'bf1943.exe' if WINDOWS else 'bf1943')
        map_file = os.path.join(program, 'bf1943.map')

        response = os.path.join(folder, 'link.rsp')
        with open(response, 'w', encoding='utf-8') as out:
            out.write('\n'.join('"%s"' % rb.from_here(part) for part in parts))
        options = reborn_build.link_options(map_file)
        if WINDOWS:
            # Reborn's own manifest is in the resources. The two exported names need no import library beside it.
            options += ['-Xlinker', '/MANIFEST:NO', '-Xlinker', '/implib:%s' % os.path.join(folder, 'bf1943.lib')]
            # What nothing reaches stays out, but for the game's own code (runtime_build.split_flags). Two functions
            # with the same code stay two: some are told apart by their address.
            options += ['-Xlinker', '/opt:ref,noicf']
            # The same objects give the same program: without this it carries the time of its link. So a release can be
            # made again out of its source and compared, and the file that Microsoft has seen stays the one that it knows.
            # The linker's own order by the profile goes by the names of functions, and where several share one (stb_image
            # is in six files) chance decides: 12 of 112,645 functions stood elsewhere after each link.
            options += ['-Xlinker', '/Brepro', '-Xlinker', '/call-graph-profile-sort:no']
            if args.pdb:  # for a profile (BF_DEV_PROFILE of the dev variant) or a debugger
                # The program names the file alone: a player's copy says nothing of the folders of who built it.
                # The names in the PDB begin in the checkout as well (runtime_build.nowhere).
                options += ['-Xlinker', '/debug', '-Xlinker', '/pdb:%s' % (target[:-4] + '.pdb'),
                            '-Xlinker', '/pdbaltpath:bf1943.pdb', '-Xlinker', '/pdbsourcepath:.']
        if rb.WINDOWS and os.environ.get('BF_PROFILE') in ('make', 'make-ours'):  # the program that counts (runtime_build.profile_flags)
            options.append('-fprofile-generate')
        # The old ones go first: a kept copy of the folder may share them (hard links, local/r2d/snap.sh). The linker makes a new
        # program and a new PDB by itself, but it writes the map into the old file, and so does stamp_map.
        for old in (target, os.path.splitext(target)[0] + '.pdb', map_file):
            if os.path.lexists(old):
                os.remove(old)
        result = subprocess.run([cxx] + [rb.from_here(word) for word in ['-fuse-ld=lld', '-o', target, '@' + response] + options],
                                capture_output=True, text=True, errors='replace', cwd=ROOT, **rb.QUIETLY)
        if result.returncode:
            failed += 1
            print('link %s failed:\n%s' % (variant, result.stderr[:3000]))
            continue
        if WINDOWS:
            stamp_map(target, map_file)
        problem = check_linked(variant, target, map_file)
        if problem:
            failed += 1
            print('link %s: %s' % (variant, problem))
            continue
        program_folder.fill(program)
        problem = None if WINDOWS else linux_problem(program)
        if problem:
            failed += 1
            print('link %s: %s' % (variant, problem))
            continue
        print('link %s: ok, no library of ReXGlue; %d imports bound here, %d defined by Reborn and looked up by '
              'name: %s' % (variant, len(bound), len(reborn_defined), target))
        print(rb.profile_fit(parts))
        with open(os.path.join(folder, 'link.json'), 'w', encoding='utf-8') as out:
            json.dump({'bound': bound, 'reborn_defined': sorted(reborn_defined)}, out, indent=1)
    return 1 if failed else 0


def stamp_map(target, map_file):
    """The program's number into its map. With /Brepro the linker leaves it out there, and the profiler of the dev variant
    (port/app/src/bind_render_profile.cpp) takes a map for the program's own by it."""
    with open(target, 'rb') as inp:
        head = inp.read(4096)
    at = int.from_bytes(head[60:64], 'little')
    number = b' Timestamp is %08x' % int.from_bytes(head[at + 8:at + 12], 'little')
    with open(map_file, 'r+b') as both:
        start = both.read(4096)
        found = re.search(rb'^ Timestamp is [0-9a-f]{8}', start, re.M)
        if not found:
            raise SystemExit('%s names no program' % map_file)
        both.seek(found.start())
        both.write(number)


def needed_libraries(target):
    """The shared libraries that the program's own import table names, sorted, in lower case on Windows."""
    if WINDOWS:
        result = subprocess.run([rb.tool('llvm-readobj'), '--coff-imports', target], capture_output=True, text=True,
                                check=True)
        return sorted({name.lower() for name in re.findall(r'^\s*Name:\s*(\S+)$', result.stdout, re.M)})
    result = subprocess.run([rb.tool('llvm-objdump'), '-p', target], capture_output=True, text=True, check=True)
    return sorted(set(re.findall(r'NEEDED\s+(\S+)', result.stdout)))


def linux_problem(folder):
    """Why the program in this folder does not start on every Linux that it is for, or None: it and the libraries beside
    it may name glibc and each other alone, and glibc of OLDEST_GLIBC alone (port/reborn/src/older_glibc.cpp)."""
    ours = ['bf1943', reborn_build.sdl_build.NAME, reborn_build.ffmpeg_build.NAME]
    for name in ours:
        path = os.path.join(folder, name)
        text = subprocess.run([rb.tool('llvm-objdump'), '-p', path], capture_output=True, text=True, check=True).stdout
        if name == 'bf1943' and not re.search(r'\bRPATH\s+\$ORIGIN', text):
            return '%s takes a library of LD_LIBRARY_PATH before the one beside it' % name
        for library in needed_libraries(path):
            if library not in ours + ['libc.so.6', 'libm.so.6', 'ld-linux-x86-64.so.2']:
                return '%s names %s, which not every Linux has' % (name, library)
        newest = max((int(a), int(b)) for a, b in re.findall(r'GLIBC_(\d+)\.(\d+)', text))
        if newest > OLDEST_GLIBC:
            return '%s asks for glibc %d.%d' % ((name,) + newest)
    return None


def check_linked(variant, target, map_file):
    """No library of ReXGlue or NativeXRenderer, and Reborn's hooks over the game functions. None when both hold."""
    foreign = [name for name in needed_libraries(target) if re.search(r'rex|native.?x|diligent', name, re.I)]
    if foreign:
        return 'needs %s' % ', '.join(foreign)
    if not WINDOWS:
        return None
    with open(target, 'rb') as inp:
        program = inp.read()
    found = re.findall(rb'rex(?:runtime|gpu-[a-z]+)\.dll\x00', program)  # a lookup by name
    with open(map_file, encoding='utf-8', errors='replace') as inp:
        # FFmpeg is LGPL: nothing of it may be in the program itself (ffmpeg_build.py).
        others = re.search(r'\b(?:rexruntime|spdlog|native_x_renderer\.lib|libav(?:codec|util)\w*|vorbisdec|wmaprodec)[:.]',
                           inp.read())
    if others:
        return 'the map has %s' % others.group(0)
    missing, count = reborn_build.hooks_missing(variant, map_file)
    if missing or not count:
        return '%d of %d hooks are not over the game function: %s' % (len(missing), count, ' '.join(missing[:12]))
    if found:
        return 'names %s' % sorted(set(found))
    print('  %d hooks of Reborn each over the game function' % count)
    return None


def command_folder(args):
    for variant in [args.variant] if args.variant else list(reborn_build.VARIANTS):
        folder = os.path.join(OUT, variant)
        if not os.path.isfile(os.path.join(folder, 'bf1943.exe' if WINDOWS else 'bf1943')):
            if args.variant:
                raise SystemExit('link --variant %s first' % variant)
            continue
        print('folder %s: %d files copied: %s' % (variant, program_folder.fill(folder), folder))
    return 0


def command_test(args):
    """The tests of port/app/tests, each a program of its own with the game code and the host's objects."""
    cxx = rb.tool('clang++')
    names = [args.only] if args.only else list(TESTS)
    # The program's own objects first: a test that takes them as they lie there may test the code of another commit.
    if command_compile(argparse.Namespace(jobs=args.jobs, only=None)):
        return 1
    for name in names:
        _, error = compile_one(cxx, os.path.join(APP, 'tests', name + '.cpp'))
        if error:
            print('FAILED %s.cpp\n%s' % (name, error))
            return 1
    own = [object_of(os.path.join(PORT, *p.split('/'))) for p in TEST_ONLY + TEST_REBORN]
    tests = {name: object_of(os.path.join(APP, 'tests', name + '.cpp')) for name in names}
    if not hooks_known(cxx, own + list(tests.values())):
        return 1
    bound = bound_imports()
    folder = os.path.join(OUT, 'test')
    os.makedirs(folder, exist_ok=True)
    glue = compile_glue(write_glue(folder, bound, set(), set()))
    # Every other import of the game code stops with its name, as runtime_build.py's link does.
    game = rb.objects('ours')
    imports = rb.import_names(game + host_objects() + [glue])
    stubs = os.path.join(folder, 'import_stubs.cpp')
    with open(stubs, 'w', encoding='utf-8', newline='\n') as out:
        out.write('#include <cstdint>\n#include <cstdio>\n#include <cstdlib>\nstruct PPCContext;\n')
        for name in imports:
            out.write('extern "C" void %s(PPCContext &, std::uint8_t *) '
                      '{ std::fputs("import not bound: %s\\n", stderr); std::abort(); }\n' % (name, name))
    stub_object = stubs[:-4] + '.o'
    subprocess.run([cxx] + rb.common_flags() + ['-c', stubs, '-o', stub_object], check=True)
    late = late_threads.compiled(cxx, folder, rb.common_flags())
    game_root = args.game or os.path.join(rb.bflib.local_dir(), 'pkg')
    failed = 0
    for name in names:
        parts = game + host_objects() + own + [tests[name], glue, stub_object, late]
        parts += [p for p in reborn_build.library_objects() if os.path.basename(p).startswith('xxhash')]
        parts += [render_build.dlss()[1]] if render_build.dlss() else []
        exe = os.path.join(folder, name + ('.exe' if WINDOWS else ''))
        response = os.path.join(folder, 'link.rsp')
        with open(response, 'w', encoding='utf-8') as out:
            out.write('\n'.join('"%s"' % slashes(p) for p in parts))
        # The renderer's weather calls WeatherSphere's library.
        options = [reborn_build.weathersphere_library(), '-pthread', '-ldl', '-lm']
        if WINDOWS:
            options = [options[0]] + ['-l' + library for library in reborn_build.WINDOWS_LIBRARIES]
            options += ['-Xlinker', '/STACK:0x1000000', '-Xlinker', '/MAP:' + slashes(exe[:-4] + '.map')]
        r = subprocess.run([cxx, '-fuse-ld=lld', '-o', exe, '@' + response] + options, capture_output=True, text=True,
                           errors='replace', **rb.QUIETLY)
        if r.returncode:
            print('%s does not link:\n%s' % (name, r.stderr[:4000]))
            failed += 1
            continue
        print('%s: %d imports bound, %d stubbed; running on %s' % (name, len(bound), len(imports), game_root),
              flush=True)
        failed += 1 if subprocess.run([exe, game_root]).returncode or (
            name == 'host_test' and late_threads.again([exe, game_root])) else 0
    return 1 if failed else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    one = sub.add_parser('compile')
    one.add_argument('--jobs', type=int, default=6)
    one.add_argument('--only', nargs='*')
    one.set_defaults(run=command_compile)
    one = sub.add_parser('link')
    one.add_argument('--variant', choices=tuple(reborn_build.VARIANTS))
    one.add_argument('--pdb', action='store_true', help='write bf1943.pdb too (Windows), for a profile or a debugger')
    one.set_defaults(run=command_link)
    one = sub.add_parser('folder')
    one.add_argument('--variant', choices=tuple(reborn_build.VARIANTS))
    one.set_defaults(run=command_folder)
    one = sub.add_parser('test')
    one.add_argument('game', nargs='?')
    one.add_argument('--only', choices=TESTS)
    one.add_argument('--jobs', type=int, default=3)
    one.set_defaults(run=command_test)
    args = parser.parse_args()
    with rb.alone():
        return args.run(args)


if __name__ == '__main__':
    sys.exit(main())
