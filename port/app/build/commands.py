"""Write build/compile_commands.json: how every file of the program is compiled. An editor with clangd finds it there by itself
and knows each header and switch from then on, and clang-tidy takes it with -p build.

  python -I port/app/build/commands.py [--variant dev|release] [--jobs N]

Run it after a build. A file that was never compiled in this checkout is compiled on the way, no other. The code that is
generated from the game stays out: nobody writes in it, and an editor would read its hundreds of files for hours.
"""
import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(os.path.dirname(HERE))
ROOT = os.path.dirname(PORT)
sys.path.insert(0, os.path.join(PORT, 'runtime', 'build'))
import runtime_build  # noqa: E402


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--variant', choices=('dev', 'release'), default='dev')
    parser.add_argument('--jobs', type=int, default=3)
    args = parser.parse_args()
    notes = os.path.join(ROOT, 'build', 'commands.jsonl')
    os.makedirs(os.path.dirname(notes), exist_ok=True)
    open(notes, 'w').close()
    own = [os.path.basename(s) for s in runtime_build.runtime_sources()]
    for step in (['runtime/build/runtime_build.py', 'compile', '--only'] + own,
                 ['reborn/build/reborn_build.py', 'compile', '--variant', args.variant],
                 ['app/build/app_build.py', 'compile']):
        command = [sys.executable, '-I', os.path.join(PORT, *step[0].split('/'))] + step[1:]
        done = subprocess.run(command + ['--jobs', str(args.jobs)], env=dict(os.environ, BF_COMMANDS=notes), cwd=ROOT)
        if done.returncode:
            return done.returncode
    with open(notes, encoding='utf-8') as inp:
        entries = {e['output']: e for e in map(json.loads, inp)}  # one that is asked for twice counts once
    entries = [e for e in entries.values() if not runtime_build.is_game_code(e['file'])]
    os.remove(notes)
    path = os.path.join(ROOT, 'build', 'compile_commands.json')
    with open(path, 'w', encoding='utf-8') as out:
        json.dump(sorted(entries, key=lambda e: e['file']), out, indent=0)
    print('%d files: %s' % (len(entries), path))
    return 0


if __name__ == '__main__':
    sys.exit(main())
