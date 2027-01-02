"""The tests of Reborn's layer (task T-0100).

  python -I port/reborn/tests/run_tests.py [checks]

Run reborn_build.py compile --variant release first. No window is shown and no game is started. The test program links
our own build of SDL 3 (sdl_build.py), which is copied beside it. A program that cannot start fails with its exit code.
It runs twice, the second time with every thread 50 ms late (late_threads.py).

Until 23 December 2026 a second program was built on our layer and on ReXGlue's SDK 0.10 and had to give the same text
on both (layer_probe.cpp, last in commit 1ce68aca). SDK 0.12 has none of the names it read.
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), 'build'))
import reborn_build as build  # noqa: E402
import late_threads  # noqa: E402  (port/runtime/build, which reborn_build has put on the path)

OUT = os.path.join(build.OUT, 'tests')
WINDOWS_LIBRARIES = ['-l' + name for name in build.WINDOWS_LIBRARIES]


def compile_ours(source, name, extra=()):
    stage = os.path.join(build.OUT, 'stage')
    target = os.path.join(OUT, name + '.o')
    command = [build.runtime_build.tool('clang++')] + build.flags('release', stage, source) + list(extra)
    command += ['-I' + build.PORT, '-c', source, '-o', target]
    subprocess.run(command, check=True)
    return target


def layer_objects():
    """The layer without the program's entry and without what needs the game's code: the job poll, its spin lock,
    the search for what a view sees and what hides it (port/app/tests/host_test.cpp tests them), the care for the resources
    that the loader lets go, the view distance, what of the EXTRAS plays sound or reads the game's files, and the M-COM
    Stations of Rush (rush_station.py tests them)."""
    folder = os.path.join(build.OUT, 'release')
    out = []
    for source in build.layer_sources() + build.platform_sources():
        if os.path.basename(source) in ('main.cpp', 'job_poll.cpp', 'spin_lock.cpp', 'ending_sounds.cpp', 'visibility.cpp',
                                        'occluders.cpp', 'resource_release.cpp', 'interface_items.cpp', 'view_distance.cpp',
                                        'sound_filter.cpp', 'ctf_places.cpp', 'soldier_part.cpp', 'carried_models.cpp', 'held_flag.cpp',
                                        'wreck_lists.cpp', 'media_film.cpp', 'media_pictures.cpp', 'media_sound_out.cpp', 'media_tune.cpp',
                                        'seat_look.cpp', 'vehicle_guns.cpp', 'script_levels.cpp', 'rush_station.cpp', 'rush_station_level.cpp',
                                        'rush_station_pack.cpp', 'ring_letters.cpp', 'far_mountains.cpp'):
            continue
        out.append(build.object_path('release', source))
    runtime = [build.runtime_build.compile_file]  # the runtime's objects, as runtime_build compiles them
    cxx = build.runtime_build.tool('clang++')
    ours = os.path.join(build.runtime_build.OUT, 'ours')
    os.makedirs(ours, exist_ok=True)
    for source in build.runtime_build.runtime_sources():
        path, error = runtime[0](cxx, 'ours', source)
        if error:
            raise SystemExit('%s: %s' % (path, error))
        out.append(os.path.join(ours, os.path.splitext(os.path.basename(source))[0] + '.o'))
    if not os.path.isdir(folder):
        raise SystemExit('run reborn_build.py compile --variant release first')
    return out + build.library_objects()


def link(objects, name, libraries):
    target = os.path.join(OUT, name + ('.exe' if build.WINDOWS else ''))
    flags = WINDOWS_LIBRARIES if build.WINDOWS else ['-pthread', '-ldl', '-lm', '-Wl,-rpath,$ORIGIN']
    subprocess.run([build.runtime_build.tool('clang++'), '-fuse-ld=lld', '-o', target] + objects + libraries + flags,
                   check=True)
    build.copy_libraries(OUT, ('sdl3',))
    return target


def run_checks():
    objects = [compile_ours(os.path.join(HERE, 'layer_tests.cpp'), 'layer_tests')]
    # In the program it comes with the game's threads (port/loader/start).
    objects.append(compile_ours(os.path.join(build.PORT, 'platform', 'core', 'threads', 'host_sleep.cpp'), 'host_sleep'))
    memory = os.path.join(build.PORT, 'platform', 'core', 'memory')
    objects += [compile_ours(os.path.join(memory, *path), path[-1][:-4]) for path in
                (('native_heap.cpp',), ('native', 'mapped_space.cpp'), ('native', 'host_pages.cpp'))]
    split = os.path.join(build.PORT, 'platform', 'split')  # the program links them as well (port/app/build/app_build.py)
    objects += [compile_ours(os.path.join(split, name + '.cpp'), 'split_' + name) for name in ('link', 'screen', 'pads', 'scene')]
    objects += layer_objects()
    objects.append(compile_ours(late_threads.SOURCE, 'threads_late', late_threads.SWITCHES))
    objects.append(build.object_path('release', os.path.join(build.REBORN, 'third_party', 'miniz', 'miniz.c')))
    objects.append(build.object_path('release', os.path.join(build.OUT, 'stage', 'src', 'update_files.cpp')))
    objects.append(build.object_path('release', os.path.join(build.OUT, 'stage', 'src', 'level_build.cpp')))  # for sides.cpp
    program = link(objects, 'layer_tests', [build.sdl_library()])
    result = subprocess.run([program], cwd=OUT, timeout=120, capture_output=True, text=True, errors='replace')
    print(result.stdout.strip())
    if result.returncode:
        print('%s ended with exit code %d (0x%08X)' % (os.path.basename(program), result.returncode,
                                                       result.returncode & 0xFFFFFFFF))
        print(result.stderr[:3000])
        return 1
    return late_threads.again([program], cwd=OUT, timeout=240)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('what', nargs='?', choices=('checks',), default='checks')
    parser.parse_args()
    os.makedirs(OUT, exist_ok=True)
    return run_checks()


if __name__ == '__main__':
    sys.exit(main())
