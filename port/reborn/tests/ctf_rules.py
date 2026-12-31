"""Capture the Flag's rules without the game: Reborn's own test of them and ours, both on the patched rules.

  python -I port/reborn/tests/ctf_rules.py

The rules are bf/src/ctf_rules.h of Reborn with our patches (reborn_build.prepare puts them in build/reborn/<os>/stage).
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), 'build'))
import reborn_build as build  # noqa: E402

OUT = os.path.join(build.OUT, 'tests')


def main():
    stage = build.prepare()
    os.makedirs(OUT, exist_ok=True)
    failed = 0
    for source in (os.path.join(os.path.dirname(build.REBORN), 'tools', 'ctf_rules_test.cpp'),
                   os.path.join(HERE, 'ctf_rules_test.cpp')):
        ours = source.startswith(HERE)
        program = os.path.join(OUT, 'ctf_rules_' + ('ours' if ours else 'reborn') + ('.exe' if build.WINDOWS else ''))
        subprocess.run([build.runtime_build.tool('clang++'), '-std=c++20', '-O1', '-Wall', '-Werror',
                        '-Wno-deprecated-declarations', '-Wno-missing-field-initializers', '-Wno-missing-designated-field-initializers',
                        '-I' + os.path.join(stage, 'src'), source, '-o', program], check=True)
        result = subprocess.run([program], capture_output=True, text=True, timeout=60)
        lines = result.stdout.strip().split('\n')
        bad = [line for line in lines if line.startswith('FAIL')]
        if not ours:
            print("Reborn's own test of the rules: %d checks, %d failed" % (sum(line.startswith(('ok', 'FAIL')) for line in lines), len(bad)))
        print('\n'.join(bad if not ours else lines))
        failed += result.returncode != 0
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
