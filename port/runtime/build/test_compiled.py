"""runtime_build.compiled compiles a file again when it must, and only then: python -I port/runtime/build/test_compiled.py"""
import os
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import runtime_build as rb  # noqa: E402

failed = 0


def check(what, holds):
    global failed
    failed += not holds
    print('%s %s' % ('ok    ' if holds else 'FAILED', what))


def write(path, text):
    with open(path, 'w', encoding='utf-8', newline='') as out:
        out.write(text)


def stopped_compiler():
    """A compiler that the memory's guard stopped says nothing, or had warnings to say: it runs again. One that names a
    fault does not."""
    with tempfile.TemporaryDirectory() as folder:
        for i, (word, runs) in enumerate((('', 2), ('a.cpp:1:1: warning: unused', 2), ('a.cpp:1:1: error: no such name', 1))):
            target, mark = os.path.join(folder, 'a%d.o' % i), os.path.join(folder, 'runs%d' % i)
            code = ('import os, sys\nopen(%r, "a").write("x")\nif os.path.getsize(%r) == 1:\n    sys.stderr.write(%r)\n'
                    '    sys.exit(1)\nopen(%r, "w").close()\nopen(%r, "w").write("a.o:\\n")\n'
                    % (mark, mark, word, target, target + '.d'))
            result = rb.compiled([sys.executable, '-I', '-c', code], target)
            check(('a compiler stopped after its warnings runs again' if word else 'a compiler stopped without a word runs again')
                  if runs == 2 else 'a fault of the source is told at once',
                  os.path.getsize(mark) == runs and (result.returncode == 0) == (runs == 2))
        target = os.path.join(folder, 'never.o')
        result = rb.compiled([sys.executable, '-I', '-c', 'import sys; sys.exit(1)'], target)
        check('one that is stopped every time leaves a message, so that it never passes for compiled',
              result.returncode == 1 and 'without a word' in result.stderr)
    check('Windows says how much memory it can still promise', os.name != 'nt' or rb.free_memory() > 0)


def two_checkouts():
    """An object goes from one checkout to the other only when everything it was made from is the same there."""
    trees, root = rb._trees, rb.ROOT
    with tempfile.TemporaryDirectory() as folder:
        folder = os.path.realpath(folder)
        one, two = (os.path.join(folder, n) for n in ('check out', 'other one'))
        for tree in (one, two):
            os.makedirs(os.path.join(tree, 'port'))
            os.makedirs(os.path.join(tree, 'build'))
            write(os.path.join(tree, 'port', 'c.h'), 'inline int value() { return 1; }\n')
            write(os.path.join(tree, 'port', 'a.cpp'), '#include "c.h"\nint answer() { return value(); }\n')
            write(os.path.join(tree, 'port', 'own.cpp'), 'namespace { __attribute__((noinline)) int own(int a) { return a * 7; } }\n'
                                                         'int ask(int a) { return own(a); }\n')

        def run(tree, *more):
            """compiled, taken or nothing: what a run of a script in this checkout does."""
            rb._contents.clear()
            time.sleep(0.1)
            rb.ROOT, rb._trees = tree, lambda: [t for t in (one, two) if t != tree]
            ran, borrowed = len(rb.RAN), len(rb.BORROWED)
            target = os.path.join(tree, 'build', 'a.o')
            result = rb.compiled([rb.tool('clang++'), *more, '-MD', '-MF', target + '.d', '-c',
                                  os.path.join(tree, 'port', 'a.cpp'), '-o', target], target)
            if result is not None and result.returncode:
                return 'error'
            return 'compiled' if len(rb.RAN) > ran else 'taken' if len(rb.BORROWED) > borrowed else 'nothing'

        try:
            check('the first checkout compiles', run(one) == 'compiled')
            check('the other one takes its object', run(two) == 'taken')
            with open(os.path.join(two, 'build', 'a.o.d'), encoding='utf-8') as inp:
                check('its list names its own files', 'check' not in inp.read())
            check('and then has nothing to do', run(two) == 'nothing')
            write(os.path.join(two, 'port', 'c.h'), 'inline int value() { return 2; }\n')
            check('another header there: it compiles', run(two) == 'compiled')
            check('the first one keeps its own', run(one) == 'nothing')
            check('other flags: compiled', run(one, '-DOTHER=1') == 'compiled')
            write(os.path.join(one, 'port', 'c.h'), 'inline int value() { return 2; }\n')
            check('the header the same again: taken back', run(one) == 'taken')
            os.remove(os.path.join(two, 'build', 'a.o.made'))
            os.remove(os.path.join(one, 'build', 'a.o'))
            check('an object with no note is not taken', run(one) == 'compiled')
            made = []
            for tree in (one, two):  # each compiles for itself, as text
                rb.ROOT, target = tree, os.path.join(tree, 'build', 'own.o')
                os.environ['BF_COMPILE_ALL'] = '1'
                rb.compiled([rb.tool('clang++'), '-O1', '-S', '-emit-llvm', '-MD', '-MF', target + '.d', '-c',
                             os.path.join(tree, 'port', 'own.cpp'), '-o', target], target)
                del os.environ['BF_COMPILE_ALL']
                with open(target, encoding='utf-8') as inp:
                    made.append(inp.read())
                check('the list of what it read has whole paths', all(map(os.path.isfile, rb.read_dependencies(target + '.d'))))
            check('a source is named as a path in its checkout', 'source_filename = "port/own.cpp"' in made[0])
            check('so a function has the same name in every checkout', ('A0x' in made[0] or 'GLOBAL__N_1' in made[0]) and made[0] == made[1])
        finally:
            rb._trees, rb.ROOT = trees, root


def without_a_folder():
    """Two checkouts make the same object, one with a space in its path and the local folder inside, one without a space
    and the local folder elsewhere. Nothing in it names a folder: not the lines for a crash report, not __FILE__."""
    with tempfile.TemporaryDirectory() as folder:
        folder = os.path.realpath(folder)
        trees, root, before = [os.path.join(folder, n) for n in ('one', 'a longer name')], rb.ROOT, os.environ.get('BF_LOCAL')
        locals_ = [os.path.join(folder, 'shared', 'local'), os.path.join(trees[1], 'local')]
        made = {}
        try:
            for tree, local in zip(trees, locals_):
                rb.ROOT, os.environ['BF_LOCAL'] = tree, local
                for name in (os.path.join(tree, 'port'), os.path.join(tree, 'build'), local):
                    os.makedirs(name)
                write(os.path.join(tree, 'port', 'c.h'), 'void say(const char *, int);\ntemplate <class T> void with(T what)'
                      ' { what(__FILE__); }\n')
                text = '#include <c.h>\nvoid %s(int n) { with([n](const char *file) { say(file, n); say(__FILE__, 1); }); }\n'
                write(os.path.join(tree, 'port', 'own.cpp'), text % 'own')
                write(os.path.join(local, 'game.cpp'), text % 'game')
                for source in (os.path.join(tree, 'port', 'own.cpp'), os.path.join(local, 'game.cpp')):
                    target = os.path.join(tree, 'build', os.path.basename(source) + '.o')
                    flags = ['-O1', '-g'] + (['-gcodeview'] if rb.WINDOWS else []) + ['-I' + os.path.join(tree, 'port')]
                    result = rb.compiled([rb.tool('clang++'), *flags, '-MD', '-MF', target + '.d', '-c', source, '-o', target], target)
                    if result is None or result.returncode:
                        print(result and result.stderr)
                    with open(target, 'rb') as inp:
                        data = inp.read()
                    # a COFF object has the time of its compile in its head; the program does not take it over
                    made.setdefault(os.path.basename(source), []).append(data[:4] + bytes(4) + data[8:] if rb.WINDOWS else data)
        finally:
            rb.ROOT = root
            os.environ.pop('BF_LOCAL')
            if before is not None:
                os.environ['BF_LOCAL'] = before
        word = os.path.basename(folder).encode()
        for name, (one, other) in made.items():
            check('%s: the same object in two folders' % name, one == other)
            check('%s: and no folder in it' % name, word not in one and b'longer name' not in other and b'c.h' in one)


ONE_OF_TWO = '''import os, sys, time
sys.path.insert(0, sys.argv[1])
import runtime_build as rb
trees, cxx = sys.argv[2:4], rb.tool('clang++')
rb.ROOT, rb._trees = trees[0], lambda: trees[1:]
target = os.path.join(rb.ROOT, 'build', 'slow.o')
time.sleep(max(0.0, float(sys.argv[4]) - time.time()))
rb.compiled([cxx, '-std=c++20', '-MD', '-MF', target + '.d', '-c', os.path.join(rb.ROOT, 'port', 'slow.cpp'),
             '-o', target], target)
print('compiled' if rb.RAN else 'taken' if rb.BORROWED else 'nothing')
'''


def at_the_same_time():
    """Two checkouts that need the same object at the same moment: one compiles, the other waits and takes it."""
    with tempfile.TemporaryDirectory() as folder:
        folder = os.path.realpath(folder)
        trees = [os.path.join(folder, n) for n in ('check out', 'other one')]
        for tree in trees:
            os.makedirs(os.path.join(tree, 'port'))
            os.makedirs(os.path.join(tree, 'build'))
            write(os.path.join(tree, 'port', 'slow.cpp'), '#include <map>\n#include <regex>\n#include <string>\n'
                  'std::map<std::string, std::regex> all;\nint count() { return int(all.size()); }\n')
        start = str(time.time() + 1.5)
        both = [subprocess.Popen([sys.executable, '-c', ONE_OF_TWO, HERE, a, b, start], stdout=subprocess.PIPE, text=True)
                for a, b in (trees, trees[::-1])]
        said = sorted(p.communicate()[0].strip() for p in both)
        check('two at the same moment: one compiles, the other takes it (%s)' % ', '.join(said),
              said == ['compiled', 'taken'])
        check('both have the same object', len({open(os.path.join(t, 'build', 'slow.o'), 'rb').read() for t in trees}) == 1)
    items = list(range(10))
    check('own_order keeps every file', sorted(rb.own_order(items)) == items and rb.own_order([]) == [])


IN_LINE = '''import os, sys, time
sys.path.insert(0, sys.argv[1])
import runtime_build as rb
with rb.alone(sys.argv[2]):
    with open(os.path.join(sys.argv[2], 'who'), 'a') as out:
        out.write('in ')
    time.sleep(float(sys.argv[3]))
    with open(os.path.join(sys.argv[2], 'who'), 'a') as out:
        out.write('out ')
'''


def one_build_at_a_time():
    """Two builds in one checkout go one after the other, and one that was stopped holds nobody up."""
    with tempfile.TemporaryDirectory() as folder:
        def start(seconds):
            return subprocess.Popen([sys.executable, '-c', IN_LINE, HERE, folder, str(seconds)], stdout=subprocess.PIPE, text=True)

        def who():
            path = os.path.join(folder, 'who')
            return open(path).read().split() if os.path.exists(path) else []

        said = [p.communicate()[0] for p in [start(0.6), start(0.6)]]
        check('two builds in one checkout: the second waits, and says so',
              who() == ['in', 'out', 'in', 'out'] and sum('waits' in s for s in said) == 1)
        stopped, end = start(60), time.time() + 20
        while len(who()) < 5 and time.time() < end:
            time.sleep(0.05)
        stopped.kill()
        stopped.communicate()
        began = time.time()
        start(0).communicate()
        check('one that was stopped holds nobody up', who()[4:] == ['in', 'in', 'out'] and time.time() - began < 10)


def main():
    with tempfile.TemporaryDirectory() as folder:
        source, header, target = (os.path.join(folder, n) for n in ('a b.cpp', 'c.h', 'a b.o'))

        def run(*more):
            """Whether the compiler ran: each call is a new run of a script, which reads every file anew."""
            rb._contents.clear()
            time.sleep(0.1)
            command = [rb.tool('clang++'), *more, '-MD', '-MF', target + '.d', '-c', source, '-o', target]
            result = rb.compiled(command, target)
            return result if result is None else result.returncode

        write(header, 'inline int value() { return 1; }\n')
        write(source, '#include "c.h"\nint answer() { return value(); }\n')
        check('the first run compiles', run() == 0 and os.path.exists(target))
        check('nothing changed: no compile', run() is None)
        write(header, 'inline int value() { return 1; }\n')
        check('the header written again with the same content: no compile', run() is None)
        write(header, 'inline int value() { return 2; }\n')
        check('the header changed: compile', run() == 0)
        check('and then not again', run() is None)
        write(source, '#include "c.h"\nint answer() { return value() + 1; }\n')
        check('the source changed: compile', run() == 0)
        check('another flag: compile', run('-DOTHER=1') == 0)
        check('the first flags again: compile', run() == 0)
        os.environ['CCC_OVERRIDE_OPTIONS'] = '# +-DOTHER=1'
        check('further options out of the environment: compile', run() == 0)
        check('and then not again', run() is None)
        del os.environ['CCC_OVERRIDE_OPTIONS']
        check('without them again: compile', run() == 0)
        os.remove(target)
        check('the object is gone: compile', run() == 0 and os.path.exists(target))
        os.environ['BF_COMPILE_ALL'] = '1'
        check('BF_COMPILE_ALL=1: compile', run() == 0)
        del os.environ['BF_COMPILE_ALL']
        write(source, 'int answer() { return nothing; }\n')
        check('an error comes back', run() not in (0, None))
        check('and leaves no object', not os.path.exists(target))
        check('the error comes back each time', run() not in (0, None))
        write(source, '#include "c.h"\nint answer() { return value(); }\n')
        check('the error put right: compile', run() == 0)
        os.remove(header)
        check('a header that is gone: the compiler runs and says so', run() not in (0, None))
        write(header, 'inline int value() { return 3; }\n')
        ahead = time.time() + 60
        os.utime(header, (ahead, ahead))
        check('a header written during the compile: compile', run() == 0)
        os.utime(header)
        check('and once more in the next run, since the object may be older', run() == 0)
        check('then not again', run() is None)
    two_checkouts()
    without_a_folder()
    stopped_compiler()
    if rb.WINDOWS:
        at_the_same_time()
    one_build_at_a_time()
    print('%d failed' % failed)
    return 1 if failed else 0


if __name__ == '__main__':
    raise SystemExit(main())
