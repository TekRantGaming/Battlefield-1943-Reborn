"""The sky, the weather and the night in the host program: their files, what is made before they compile, their flags.

port/app/build/render_build.py asks this file for them. Nothing here runs by itself.

The files are those of sources.txt, every .cpp of game/ and the two that shaders.py writes into the build folder: the
shader programs and the pictures of WeatherSphere, which are not in this repository (NOTICE).
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FEATURES = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(FEATURES)))
MADE = os.path.join(ROOT, 'build', 'app', 'windows' if sys.platform == 'win32' else 'linux', 'weather')
WRITTEN = [os.path.join(MADE, name) for name in ('weather_shaders.cpp', 'weather_pictures.cpp')]
RELEASE = 'reborn-0814'  # the copy of Reborn whose sky this is
_DONE = []


def of_the_drawing(third_party):
    """The folder of WeatherSphere and NativeXRenderer that the drawing is made of. The program gives the one Reborn's
    own code is compiled from (reborn_build.REBORN), which is a release before ours until its patches are moved: that
    WeatherSphere has no night sky (data/sky, 0.4.8.14) and a shorter block. Then it is 0.4.8.14's, which lies beside it.
    Its Rust core has the same functions in both, so the program still links the one it builds."""
    if os.path.isdir(os.path.join(third_party, 'weathersphere', 'data', 'sky')):
        return third_party
    local = os.path.dirname(os.path.dirname(os.path.dirname(third_party)))
    ours = os.path.join(local, RELEASE, 'bf', 'third_party')
    if not os.path.isdir(os.path.join(ours, 'weathersphere', 'data', 'sky')):
        raise SystemExit('program_build.py: no WeatherSphere of 0.4.8.14 at %s' % ours)
    return ours


def listed():
    with open(os.path.join(HERE, 'sources.txt'), encoding='utf-8') as inp:
        return [os.path.join(FEATURES, *line.split('/')) for line in inp.read().split('\n') if line and line[0] != '#']


def _newest(folders):
    newest = 0.0
    for folder in folders:
        for at, _, names in os.walk(folder):
            for name in names:
                newest = max(newest, os.path.getmtime(os.path.join(at, name)))
    return newest


def prepare(third_party):
    """Runs shaders.py when something it reads is newer than what it wrote. Once a process."""
    if _DONE:
        return
    third_party = of_the_drawing(third_party)
    stamp = os.path.join(MADE, 'made.stamp')
    read = max(_newest([os.path.join(HERE, 'shaders'), os.path.join(FEATURES, 'night', 'shaders'),
                        os.path.join(FEATURES, 'event', 'shaders'),
                        os.path.join(third_party, 'weathersphere', 'shaders'),
                        os.path.join(third_party, 'weathersphere', 'data')]),
               os.path.getmtime(os.path.join(HERE, 'shaders.py')))
    said = 'shaders.py ran for %s\n' % third_party  # (another copy: made again)
    known = os.path.exists(stamp) and open(stamp, encoding='utf-8').read() == said
    if not known or not all(os.path.exists(name) for name in WRITTEN) or os.path.getmtime(stamp) < read:
        subprocess.run([sys.executable, '-I', os.path.join(HERE, 'shaders.py'), '--out', MADE,
                        '--third-party', third_party, '--short-names'], check=True)
        with open(stamp, 'w', encoding='utf-8') as out:
            out.write(said)
    _DONE.append(True)


def sources(third_party):
    prepare(third_party)
    game = os.path.join(HERE, 'game')
    event = [os.path.join(FEATURES, 'event', part) for part in ('', 'game')]
    own = [os.path.join(d, n) for d in [game] + event for n in sorted(os.listdir(d)) if n.endswith('.cpp')]
    return listed() + own + WRITTEN


def is_ours(source):
    path = os.path.normcase(os.path.abspath(source))
    return any(path.startswith(os.path.normcase(folder) + os.sep)
               for folder in (HERE, os.path.join(FEATURES, 'sky'), os.path.join(FEATURES, 'night'),
                              os.path.join(FEATURES, 'event'), MADE))


def flags(weathersphere, stage, third):
    """The folders a file of the weather reads over the renderer's: WeatherSphere's headers, its notice as a header
    (reborn_build.py writes it to its stage), stb_image, and for the two made sources those of the files they take in."""
    weathersphere = os.path.join(of_the_drawing(os.path.dirname(weathersphere)), 'weathersphere')
    return ['-I' + os.path.join(weathersphere, 'include'), '-I' + os.path.join(weathersphere, 'cpp'),
            '-I' + os.path.join(weathersphere, 'crates', 'weathersphere-ffi', 'include'),
            '-I' + os.path.join(stage, 'include'), '-isystem', os.path.join(third, 'stb'),
            '-iquote', MADE, '-iquote', os.path.join(weathersphere, 'data')]
