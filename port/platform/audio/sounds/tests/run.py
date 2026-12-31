"""Build and run the host tests of the game's sound decoder (port/platform/audio/sounds), without the game.

  python -I port/platform/audio/sounds/tests/run.py [--cxx <compiler>] [--capture <file>]

  sound_tests  the reader of the frames and the decoder on made up data, any C++20 compiler, Windows and Linux
  replay       only with --capture: the decoder with FFmpeg on what the game asked of its decoder in a run
               (BF_DEV_SOUND_CAPTURE, port/app/src/sound_capture.h), every sample compared with what the run got. It
               takes FFmpeg from the build of this checkout (port/reborn/build/reborn_build.py)

The programs go to build/sound_tests/ (ignored by git). Exit code 0 when every check passes.
"""
import argparse
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SOUNDS = os.path.dirname(HERE)
ROOT = os.path.abspath(os.path.join(SOUNDS, '..', '..', '..', '..'))
KNOWN = [os.path.expanduser(r'~\.local\share\retcomm\toolchains\cmake-clang-v1\latest\bin\clang++.exe')]


def compiler(wanted):
    if wanted:
        return wanted
    for cand in [os.environ.get('CXX')] + [shutil.which(n) for n in ('clang++', 'g++')] + KNOWN:
        if cand and (os.path.exists(cand) or shutil.which(cand)):
            return cand
    raise SystemExit('no C++ compiler found: pass --cxx')


def build(cxx, out, name, sources, options):
    exe = os.path.join(out, name + ('.exe' if os.name == 'nt' else ''))
    command = [cxx, '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror'] + sources + ['-o', exe] + options
    if subprocess.run(command).returncode:
        raise SystemExit('%s does not build' % name)
    return exe


def ffmpeg():
    """(the library a link takes, its folder) from this checkout's build."""
    wanted = 'bf1943_ffmpeg.lib' if os.name == 'nt' else 'libbf1943_ffmpeg.so'
    for folder, _, names in os.walk(os.path.join(ROOT, 'build', 'reborn')):
        if wanted in names:
            return os.path.join(folder, wanted), folder
    raise SystemExit('no FFmpeg here: run port/reborn/build/reborn_build.py compile first')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cxx')
    parser.add_argument('--capture')
    parser.add_argument('--describe', default='20')
    args = parser.parse_args()
    cxx = compiler(args.cxx)
    out = os.path.join(ROOT, 'build', 'sound_tests')
    os.makedirs(out, exist_ok=True)
    threads = [] if os.name == 'nt' else ['-pthread']
    core = [os.path.join(SOUNDS, n) for n in ('frame_reader.cpp', 'frames_ahead.cpp', 'sound_decoder.cpp')]
    code = subprocess.run([build(cxx, out, 'sound_tests', [os.path.join(HERE, 'sound_tests.cpp')] + core, threads)]).returncode
    if args.capture:
        library, folder = ffmpeg()
        shared = os.path.join(folder, os.path.splitext(os.path.basename(library))[0] + '.dll')
        if os.name == 'nt':
            shutil.copy2(shared, out)
        sources = [os.path.join(HERE, 'replay.cpp'), os.path.join(SOUNDS, 'ffmpeg', 'ffmpeg_decoder.cpp')]
        options = ['-DBF_SOUND_FFMPEG=1', '-isystem', os.path.join(ROOT, 'port', 'third_party', 'FFmpeg'), library] + threads
        if os.name != 'nt':
            options.append('-Wl,-rpath,' + folder)
        replay = build(cxx, out, 'replay', sources + core, options)
        for way in ('due', 'ahead'):  # every frame when it is due, and the next one by the thread beside
            code = subprocess.run([replay, args.capture, args.describe, way]).returncode or code
    return code


if __name__ == '__main__':
    sys.exit(main())
