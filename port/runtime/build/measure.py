"""Takes what the program that counts wrote in matches, for the compiler (docs/r2d/speed.md).

  python -I port/runtime/build/measure.py <folder with *.profraw> [--weight <word>=<n> ...]
  python -I port/runtime/build/measure.py <folder with *.profraw> --add

Writes beside this script:
  measured.profdata   how often each piece of code ran: which way a branch mostly goes, which calls are worth merging
  measured.txt        the game's functions that ran at all, first those that nearly all of the time went to. game_order.py
                      puts them together, so that the processor finds the code of a frame in a few places instead of
                      in 27 MB
Neither holds anything of the game but the addresses of its functions. A file whose name holds the word counts n times.

--add keeps the profile that is there and adds what it does not know: the functions of another system. C++ is named
otherwise on Linux, and there some functions have another shape. measured.txt stays as it is.
"""
import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import runtime_build as build  # noqa: E402

LIST = os.path.join(HERE, 'measured.txt')
HOT = 0.995  # of all that ran, by how often its pieces of code ran


def counted(path):
    """{function: how often its pieces of code ran, together} from a profile."""
    text = subprocess.run([build.tool('llvm-profdata'), 'merge', '--text', '-o', '-', path], capture_output=True,
                          text=True, check=True, errors='replace').stdout
    out = {}
    for block in re.split(r'\n\n+', text):
        lines = [line for line in block.split('\n') if line and not line.startswith((':', '#'))]
        # name, hash, how many counters, the counters; what follows are the targets of calls through pointers
        if len(lines) < 4 or not lines[2].isdigit():
            continue
        counts = [int(n) for n in lines[3:3 + int(lines[2])]]
        name = lines[0].split(';')[-1]
        out[name] = max(out.get(name, 0), sum(counts))
    return out


def records(*paths):
    """{(function, shape): (its counts, its lines)} of one profile or of several together. The shape is the compiler's hash
    of the function's jumps: counts fit a function only when both are the same."""
    text = subprocess.run([build.tool('llvm-profdata'), 'merge', '--text', '-o', '-', *paths], capture_output=True, check=True)
    out = {}
    for block in re.split(r'\n\n+', text.stdout.decode('utf-8', 'surrogateescape').replace('\r\n', '\n')):
        lines = [line for line in block.split('\n') if line and not line.startswith((':', '#'))]
        if len(lines) >= 4 and lines[2].isdigit():
            out[lines[0], lines[1]] = [int(n) for n in lines[3:3 + int(lines[2])]], lines
    return out


# The game's code and Reborn's copy are compiled by their whole path: such a name has a folder of the PC that measured in
# it, no build elsewhere has it, and with counts for it this PC would make another program than the next one.
WHOLE = re.compile(r'(/|[A-Za-z]:)[^;]*;')


def write_text(path, functions):
    with open(path, 'w', encoding='utf-8', errors='surrogateescape', newline='\n') as out:
        out.write(':ir\n' + ''.join('\n'.join(lines) + '\n\n' for lines in functions.values()))


def without_whole_names():
    """Takes the functions out of the profile that no other PC knows by that name (WHOLE)."""
    all_of_it = records(build.PROFILE)
    kept = {key: lines for key, (_, lines) in all_of_it.items() if not WHOLE.match(key[0])}
    if len(kept) < len(all_of_it):
        text = build.PROFILE + '.txt'
        write_text(text, kept)
        subprocess.run([build.tool('llvm-profdata'), 'merge', '-o', build.PROFILE, text], check=True)
        os.remove(text)
        print('%d functions left out, whose names hold a folder of this PC' % (len(all_of_it) - len(kept)))


def add(raw):
    """Add the functions of raw that the profile does not know. What it knows stays as it is, count for count."""
    old, new = records(build.PROFILE), records(*raw)
    # The matches of the two may be of another length, and more of them. What ran in both says how the counts compare.
    ratios = sorted(sum(old[key][0]) / sum(new[key][0]) for key in new if key in old and sum(old[key][0]) and sum(new[key][0]) > 1000)
    if not ratios:
        raise SystemExit('no function ran in both, so the counts cannot be compared')
    weight = max(1, round(ratios[len(ratios) // 2]))
    more = {key: lines for key, (_, lines) in new.items() if key not in old and not WHOLE.match(key[0])}
    part = build.PROFILE + '.part'
    write_text(part + '.txt', more)
    subprocess.run([build.tool('llvm-profdata'), 'merge', '-o', part, '--weighted-input=1,' + build.PROFILE,
                    '--weighted-input=%d,%s.txt' % (weight, part)], check=True)
    now = records(part)
    os.remove(part + '.txt')
    if any(now.get(key, (None,))[0] != counts for key, (counts, _) in old.items()):
        os.remove(part)
        raise SystemExit('a function that the profile knows would get other counts')
    os.replace(part, build.PROFILE)
    print('%d files. %d functions added to %d, each count times %d: the middle of %d functions that ran in both. %s: %.1f MB'
          % (len(raw), len(more), len(old), weight, len(ratios), os.path.basename(build.PROFILE), os.path.getsize(build.PROFILE) / 1e6))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('folder')
    ap.add_argument('--weight', action='append', default=[])
    ap.add_argument('--add', action='store_true')
    args = ap.parse_args()
    raw = sorted(os.path.join(args.folder, n) for n in os.listdir(args.folder) if n.endswith('.profraw'))
    if not raw:
        raise SystemExit('no *.profraw in %s' % args.folder)
    if args.add:
        return add(raw)
    weights = [w.split('=') for w in args.weight]
    command = [build.tool('llvm-profdata'), 'merge', '-o', build.PROFILE]
    for path in raw:
        n = max([int(n) for word, n in weights if word in os.path.basename(path)] or [1])
        command.append('--weighted-input=%d,%s' % (n, path))
    subprocess.run(command, check=True)
    without_whole_names()
    ran = counted(build.PROFILE)
    game = build.declared_functions()
    mine = {n[len('__imp__'):] if n.startswith('__imp__') else n: c for n, c in ran.items()}
    mine = {n: c for n, c in mine.items() if n in game}
    total, so_far, hot = sum(mine.values()), 0, []
    for name in sorted(mine, key=lambda n: (-mine[n], n)):
        if so_far >= HOT * total:
            break
        so_far += mine[name]
        hot.append(name)
    rest = sorted(n for n, c in mine.items() if c and n not in set(hot))
    with open(LIST, 'w', encoding='utf-8', newline='\n') as out:
        out.write('# What ran in matches (measure.py): first nearly all of the time, then the rest.\n')
        out.write('hot\n%s\nran\n%s\n' % ('\n'.join(sorted(hot)), '\n'.join(rest)))
    print('%d files. Of %d functions of the game %d ran, and %d of them make %.1f%% of it. The whole program: %d functions.'
          % (len(raw), len(game), sum(1 for c in mine.values() if c), len(hot), 100 * HOT, len(ran)))
    print('%s: %.1f MB, %s: %d KB' % (os.path.basename(build.PROFILE), os.path.getsize(build.PROFILE) / 1e6,
                                      os.path.basename(LIST), os.path.getsize(LIST) // 1000))


if __name__ == '__main__':
    main()
