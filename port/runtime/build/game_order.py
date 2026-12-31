"""The game's code in an order that suits the processor and the compiler.

  python -I port/runtime/build/game_order.py [--numbers]

The generator deals the functions of the game out over 161 files like cards: the next one goes to the shortest file.
Functions that stand side by side in the game's program, and mostly work together, then lie all over ours, and only 1%
of the direct calls stay within one file, where the compiler can merge the called function into its caller.

This writes the same functions once more: by their address, in files of the same size, with copies of the small
functions of other files that a file calls before its own (COPY_REX_FUNC in rex/ppc/recompiled_code.h). The copies are
there for the compiler to merge into their callers and never become code of their own. --numbers says how many calls
that reaches.

Two things that no function needs any more are left out (without_idle_work): r14 to r31 and f14 to f31 are values of
each function's own here, so what a function takes back of its caller's before it returns is read by nobody. And the
return address in lr is read only at a function's beginning, so what a function puts back there before it returns is read
by nobody either, but for a hook that looks at it: a hooked function still does it (ONLY_FOR_HOOK). The return address in
the console's stack stays: reports of a crash walk along it.

What a function saves of its caller's stays too, though it is only the zero that its own registers begin with. Until 25
December 2026 it was left out. But the game reads places of its stack that it never set, and those zeros are what it
finds there in Reborn, as on the console, where they are the upper halves of saved addresses. Without them the map of
the deploy screen took an old value for its flag "does not fade" and stood there at full strength at once.

With measured.txt beside this script (measure.py) the functions that nearly all of the time of a match goes to come
first, by address, then those that ran at all, then the others, and a file gets copies of longer functions too when
matches run them. So the code of a frame lies in a few places instead of in 27 MB.

The files are game code: they lie in local/recomp/ordered-<digest> and go into no repository. They are written once,
for every checkout, and again when the generated code, the measurement or this script changes. BF_GAME_ORDER=generator builds the
generator's own files, for a comparison.
"""
import argparse
import collections
import hashlib
import os
import re
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
MEASURED = os.path.join(HERE, 'measured.txt')
FILE_BYTES = 1 << 20    # of functions in one file, like the generator
SMALL = 32              # instructions of the console: what a compiler merges into a caller without a measured profile
SMALL_MEASURED = 160    # with one, of a function that matches run
DEEP = 3                # a copy may call another small function, and so on, this far
MACRO = 'DEFINE_REX' + '_FUNC'  # in two pieces, so that scripts/ci/check_game_files.py does not take this script for game code
HEAD = '''// The game's code by address. Made by port/runtime/build/game_order.py. It goes into no repository.
#include "bf1943_funcs.h"

'''
COPIES = '''#ifdef BF_HOOKED_ONLY  // small functions of other files, only to be merged into their callers
%s#endif

'''


def functions(folder):
    """{name: its text from the opening brace on} of every function in the generator's files."""
    found = {}
    for name in sorted(os.listdir(folder)):
        if re.fullmatch(r'bf1943_recomp\.\d+\.cpp', name):
            with open(os.path.join(folder, name), encoding='utf-8') as inp:
                parts = re.split(r'(?m)^' + MACRO + r'\((\w+)\)', inp.read())
            if '(ctx' in parts[0]:
                raise SystemExit('%s begins with something else than an include' % name)
            for i in range(1, len(parts), 2):
                if found.setdefault(parts[i], parts[i + 1]) is not parts[i + 1]:
                    raise SystemExit('%s is defined twice' % parts[i])
    return found


def addresses(folder):
    """{name: address} from the table of the game's functions."""
    with open(os.path.join(folder, 'bf1943_init.cpp'), encoding='utf-8') as inp:
        return {name: int(at, 16) for at, name in re.findall(r'(?m)^\s*\{ 0x([0-9A-F]{8}), (\w+) \},', inp.read())}


def measured():
    """[the functions that nearly all of the time goes to, those that ran at all]. Empty without a measurement."""
    if not os.path.isfile(MEASURED):
        return [set(), set()]
    with open(MEASURED, encoding='utf-8') as inp:
        words = [line.strip() for line in inp if not line.startswith('#')]
    return [set(words[words.index('hot') + 1:words.index('ran')]), set(words[words.index('ran') + 1:])]


KEPT = r'[rf](?:1[4-9]|2\d|3[01])'  # what the console's functions give back to their callers as it was
WORD = re.compile(r'\b%s\b' % KEPT)
DECLARED = re.compile(r'\t(?:PPC\w+|u32|u64|s64|simde\w*|REX_FUNC_PROLOGUE)\b')
HELD = re.compile(r'\t(fwd\d+)\.u64 = (%s)\.u64;' % KEPT)
SAVE = re.compile(r'\tREX_STACK_STORE_U64\(ctx\.r1\.u32 \+ (-\d+), (fwd\d+)\.u64\);')
RESTORE = re.compile(r'\t(%s)\.u64 = REX_STACK_LOAD_U64\(ctx\.r1\.u32 \+ (-?\d+)\);' % KEPT)
FRAME = re.compile(r'\tea = (-\d+) \+ ctx\.r1\.u32;')
RELEASE = re.compile(r'\tctx\.r1\.s64 = ctx\.r1\.s64 \+ \d+;')
LEAVES = re.compile(r'\t(?:return;|REX_TAIL_INDIRECT_FUNC|REX_MUSTTAIL return )')
RETURN_READ = '\tr12.u64 = REX_STACK_LOAD_U32(ctx.r1.u32 + -8);'
RETURN_BACK = '\tctx.lr = r12.u64;'


def silent(line):
    """A line that does nothing: a comment or a label."""
    return line.startswith(('\t//', 'loc_'))


def idle_saves(lines):
    """The numbers of the lines that restore a register of the caller. One goes only when every word that reads its place
    again is a restore of that register on the way out."""
    held, used, places, frames = {}, set(), {}, set()  # {fwd: register}, ..., {place: (register, line)}
    for k, line in enumerate(lines):
        if silent(line) or DECLARED.match(line):
            continue
        m = HELD.fullmatch(line)
        if m and m.group(2) not in used:
            held[m.group(1)] = m.group(2)
            continue
        m = SAVE.fullmatch(line)
        if m and m.group(2) in held and int(m.group(1)) not in places:
            places[int(m.group(1))] = (held[m.group(2)], k)
            continue
        m = FRAME.fullmatch(line)
        if m:
            frames.add(int(m.group(1)))
        if not RESTORE.fullmatch(line):
            used.update(WORD.findall(line))
    gone, stay = [], set()
    for k, line in enumerate(lines if places else ()):
        m = RESTORE.fullmatch(line)
        if not m:
            # Another word at the place of a save, seen from before the frame or from inside it.
            for n in re.findall(r'REX_STACK_LOAD_U\d+\(ctx\.r1\.u32 \+ (-?\d+)\)', line):
                stay.update(p for p in places for f in [0, *frames] if p <= int(n) + f < p + 8)
            continue
        register, at = m.group(1), int(m.group(2))
        if at not in places or places[at][0] != register:
            stay.update(p for p in places for f in [0, *frames] if p <= at + f < p + 8)
            continue
        for after in lines[k + 1:]:
            if silent(after):
                continue
            if LEAVES.match(after):
                gone.append((at, k))
                break
            if 'goto' in after or re.search(r'\b%s\b' % register, after) and not RESTORE.fullmatch(after):
                stay.add(at)
                break
        else:
            stay.add(at)
    return {k for at, k in gone if at not in stay}


def idle_return(lines):
    """The numbers of the lines that put the return address back into lr before a plain return."""
    out = set()
    for k, line in enumerate(lines):
        if line != RETURN_BACK:
            continue
        after = next((a for a in lines[k + 1:] if not (silent(a) or RESTORE.fullmatch(a) or RELEASE.fullmatch(a))), '')
        if after != '\treturn;':
            continue
        out.add(k)
        for j in range(k - 1, 0, -1):
            if lines[j] == RETURN_READ:
                out.add(j)
            if not (lines[j].startswith('\t//') or RESTORE.fullmatch(lines[j]) or RELEASE.fullmatch(lines[j])):
                break
    return out


def without_idle_work(name, body):
    """(a function without what nobody reads, how many lines that are)."""
    if 'ppc_setjmp' in body or 'ppc_longjmp' in body:
        return body, 0
    lines = body.split('\n')
    saves, back = idle_saves(lines), idle_return(lines)
    for k in back:
        lines[k] = '\tONLY_FOR_HOOK(%s, %s)' % (name, lines[k].strip())
    return '\n'.join(line for k, line in enumerate(lines) if k not in saves), len(saves) + len(back)


def shared_out(text, at):
    """The names of the functions of each file: the measured ones first, each kind by address, in files of about
    FILE_BYTES."""
    hot, ran = measured()
    files = []
    for kind in (hot, ran, set(text) - hot - ran):
        size = FILE_BYTES + 1
        for name in sorted(kind & set(text), key=lambda n: at[n]):
            if size + len(text[name]) > FILE_BYTES:
                files.append([])
                size = 0
            files[-1].append(name)
            size += len(text[name])
    return files


def small_calls(text):
    """{name: the small functions it calls}. How long a function is, its comments say: one for each instruction."""
    runs = set().union(*measured())
    small = {name for name, body in text.items()
             if body.count('\n\t// ') <= (SMALL_MEASURED if name in runs else SMALL) and 'ppc_setjmp' not in body}
    call = re.compile(r'\b(\w+)\(ctx, base\);')
    return {name: {n for n in set(call.findall(body)) if n in small and n != name} for name, body in text.items()}


def copies(inside, calls):
    """The small functions that these reach within DEEP calls and that are not among them."""
    here, found, edge = set(inside), set(), set(inside)
    for _ in range(DEEP):
        edge = set().union(*(calls[name] for name in edge)) - here - found
        found |= edge
    return found


def write(folder, target):
    text, at = functions(folder), addresses(folder)
    calls, files = small_calls(text), shared_out(text, at)
    text = {name: without_idle_work(name, body)[0] for name, body in text.items()}
    for number, inside in enumerate(files):
        extra = sorted(copies(inside, calls), key=lambda name: at[name])
        with open(os.path.join(target, 'bf1943_code.%03d.cpp' % number), 'w', encoding='utf-8', newline='\n') as out:
            out.write(HEAD)
            if extra:
                out.write(COPIES % ''.join('COPY_REX_FUNC(%s)%s' % (name, text[name]) for name in extra))
            out.write(''.join('%s(%s)%s' % (MACRO, name, text[name]) for name in inside))


def made_of(folder):
    """A name for what the ordered files are made of: the generated files, this script and the measurement."""
    digest = hashlib.sha256()
    for path in (os.path.abspath(__file__), MEASURED):
        if os.path.isfile(path):
            with open(path, 'rb') as inp:
                digest.update(inp.read())
    for name in sorted(os.listdir(folder)):
        state = os.stat(os.path.join(folder, name))
        digest.update(('\0%s %d %d' % (name, state.st_size, state.st_mtime_ns)).encode('utf-8'))
    return digest.hexdigest()


def content(folder):
    """The digest of the files in a folder."""
    digest = hashlib.sha256()
    for name in sorted(os.listdir(folder)):
        with open(os.path.join(folder, name), 'rb') as inp:
            digest.update(('\0%s\0' % name).encode('utf-8') + hashlib.sha256(inp.read()).digest())
    return digest.hexdigest()


def ordered(folder):
    """The ordered files of the generated code in this folder, written first if they are not there yet. A change of this
    script that writes the same files leaves the folder with them, and so every object made of them, as they are."""
    beside, made = os.path.dirname(folder), made_of(folder)
    known = os.path.join(beside, 'ordered.txt')  # lines: made of, the folder with the files
    places = {}
    if os.path.isfile(known):
        with open(known, encoding='utf-8') as inp:
            places = dict(line.split() for line in inp if len(line.split()) == 2)
    target = os.path.join(beside, places[made]) if made in places else ''
    if not os.path.isdir(target):
        making = os.path.join(beside, 'ordering-%d' % os.getpid())
        os.makedirs(making)
        write(folder, making)
        target = os.path.join(beside, 'ordered-' + content(making)[:12])
        try:
            os.rename(making, target)
        except OSError:  # the same files are there already
            shutil.rmtree(making)
            if not os.path.isdir(target):
                raise
        with open(known, 'a', encoding='utf-8', newline='\n') as out:
            out.write('%s %s\n' % (made, os.path.basename(target)))
        print('the game\'s code by address: %s' % target)
    return [os.path.join(target, name) for name in sorted(os.listdir(target)) if name.endswith('.cpp')]


def numbers(folder):
    text, at = functions(folder), addresses(folder)
    calls = small_calls(text)
    call = re.compile(r'\b(\w+)\(ctx, base\);')
    made = {name: collections.Counter(n for n in call.findall(body) if n in text) for name, body in text.items()}
    total = sum(sum(c.values()) for c in made.values())
    same = near = added = 0
    files = shared_out(text, at)
    for inside in files:
        here, extra = set(inside), copies(inside, calls)
        added += sum(len(text[name]) for name in extra)
        for name in inside:
            same += sum(k for n, k in made[name].items() if n in here)
            near += sum(k for n, k in made[name].items() if n in extra)
    print('%d functions in %d files. Of %d direct calls %.1f%% stay in their file, and %.1f%% more find a copy there. '
          'The copies are %.1f%% more text.' % (len(text), len(files), total, 100 * same / total, 100 * near / total,
                                                100 * added / sum(map(len, text.values()))))
    print('%d lines are left out because nobody reads what they write.' %
          sum(without_idle_work(name, body)[1] for name, body in text.items()))


def main():
    sys.path.insert(0, HERE)
    import runtime_build as build
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--numbers', action='store_true', help='how many calls the compiler can see through')
    if ap.parse_args().numbers:
        numbers(build.code_dir())
    files = ordered(build.code_dir())
    print('%d files in %s' % (len(files), os.path.dirname(files[0])))


if __name__ == '__main__':
    main()
