"""Rush without the game: its rules (port/reborn/include/bf/reborn/rush_rules.h), its maps (rush_layout.h), the state that goes
from a server to its players (rush_state.h), what its stations sound like (rush_sound.h), and our words in the game's own coding
(game_letters.h). Also the places of the Isle of Arran in its two Conquests (arran_layout.h).

  python -I port/reborn/tests/rush_rules.py
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), 'build'))
import reborn_build as build  # noqa: E402


def main():
    folder = os.path.join(build.OUT, 'tests')
    os.makedirs(folder, exist_ok=True)
    bad = 0
    for name in ('rush_rules', 'rush_layout', 'rush_sound', 'game_letters', 'arran_layout'):
        program = os.path.join(folder, name + ('.exe' if build.WINDOWS else ''))
        subprocess.run([build.runtime_build.tool('clang++'), '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-deprecated-declarations',
                        '-Wno-missing-field-initializers', '-I' + os.path.join(build.LAYER, 'include'), os.path.join(HERE, name + '_test.cpp'), '-o', program], check=True)
        bad += subprocess.run([program], timeout=60).returncode != 0
    return bad


if __name__ == '__main__':
    sys.exit(main())
