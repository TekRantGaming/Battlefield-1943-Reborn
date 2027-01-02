"""The M-COM Stations without the game: their pack (port/reborn/data/rush), and what is put into a level
(port/reborn/src/rush_station_level.cpp). Each of the three islands gets stations, is written, read back and looked at.
A build has to be there: the builder of levels is taken from its stage. Without the game's files only the pack is looked at.

  python -I port/reborn/tests/rush_station.py
"""
import concurrent.futures
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), 'build'))
import reborn_build as build  # noqa: E402

LEVELS = ('wake_island_s', 'guadal_canal', 'iwo_jima_s')


def main():
    folder, stage = os.path.join(build.OUT, 'tests'), os.path.join(build.OUT, 'stage')
    os.makedirs(folder, exist_ok=True)
    if not os.path.exists(os.path.join(stage, 'src', 'level_build.cpp')):
        raise SystemExit('no stage at %s: build first' % stage)
    ours = [os.path.join(HERE, 'rush_station_test.cpp')]
    ours += [os.path.join(build.LAYER, 'src', name + '.cpp') for name in ('rush_station_level', 'rush_station_pack', 'unpack', 'large_reads', 'disk_turn')]
    theirs = [os.path.join(stage, 'src', 'level_build.cpp'), os.path.join(stage, 'third_party', 'miniz', 'miniz.c')]
    flags = ['-O2', '-DNDEBUG', '-msse4.1', '-DBF_REBORN_LAYER=1', '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN', '-D_CRT_SECURE_NO_WARNINGS']
    if os.environ.get('BF_RUSH_LAYOUT'):  # other places than ours, as a developer's build takes them
        flags.append('-DBF_DEV_TOOLS')
    roots = [os.path.join(stage, 'src'), os.path.join(build.LAYER, 'include'), os.path.join(build.PORT, 'runtime', 'include'), build.PORT]

    def compiled(source):
        out = os.path.join(folder, 'rush_station_' + os.path.basename(source) + '.o')
        more = ['-w'] if source.endswith('.c') else ['-std=gnu++23'] + (['-Wall', '-Werror'] if source in ours else ['-w'])
        subprocess.run([build.runtime_build.tool('clang' if source.endswith('.c') else 'clang++')] + flags + more + ['-I' + root for root in roots] +
                       ['-c', source, '-o', out], check=True, cwd=build.ROOT)  # the pack is found from there
        return out

    with concurrent.futures.ThreadPoolExecutor() as pool:
        objects = list(pool.map(compiled, ours + theirs))
    program = os.path.join(folder, 'rush_station' + ('.exe' if build.WINDOWS else ''))
    libraries = ['-luser32', '-ladvapi32'] if build.WINDOWS else ['-lpthread']
    subprocess.run([build.runtime_build.tool('clang++')] + objects + libraries + ['-o', program], check=True)
    bad = subprocess.run([program], timeout=60).returncode != 0
    game = os.path.join(build.LOCAL, 'game-pkg', 'dist', 'xenon', 'levels')
    there = [level for level in LEVELS if os.path.exists(os.path.join(game, level))]
    for level in sorted(set(LEVELS) - set(there)):
        print('no %s here: not looked at' % os.path.join(game, level))

    def looked(level):
        made = os.path.join(folder, 'rush_station_%s.fbrb' % level)
        base = os.path.join(game, level)
        run = [program, os.path.join(game, 'levels-common-00.fbrb'), os.path.join(base, 'terrain-00.fbrb'), os.path.join(base, 'reduced-level-00.fbrb'), made]
        try:
            return subprocess.run(run, timeout=120, capture_output=True, text=True, errors='replace')
        finally:
            if os.path.exists(made):
                os.remove(made)  # a file of the game with ours in it stays nowhere

    with concurrent.futures.ThreadPoolExecutor() as pool:
        for level, result in zip(there, pool.map(looked, there)):
            print(level + '\n' + (result.stdout + result.stderr).rstrip())
            bad += result.returncode != 0
    return bad


if __name__ == '__main__':
    sys.exit(1 if main() else 0)
