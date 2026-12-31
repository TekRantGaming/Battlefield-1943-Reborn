"""A test program once more, with every thread that it makes 50 ms late, as on a PC that is full.

Code that takes for granted that a thread runs at once works for years on a quiet PC. The switch is that of the developers'
build (port/app/reborn_side/threads_late.cpp), linked into the test program too. It does nothing until its variable is set.
"""
import os
import subprocess
import time

SOURCE = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'app', 'reborn_side',
                      'threads_late.cpp')
SWITCHES = ['-DBF_REBORN_LAYER=1', '-DBF_DEV_TOOLS=1']
VARIABLE = 'BF_DEV_THREADS_LATE'


def compiled(cxx, folder, flags=()):
    """The object to link. flags: those of the program that it goes into."""
    target = os.path.join(folder, 'threads_late.o')
    subprocess.run([cxx, '-O2'] + list(flags) + SWITCHES + ['-std=gnu++23', '-c', SOURCE, '-o', target], check=True)
    return target


def again(command, **how):
    """0 when the program is good with late threads as well, and when any thread was late at all."""
    late = os.environ.get(VARIABLE) or '50'
    log = os.path.splitext(command[0])[0] + '-late.txt'  # a line for each thread, also of the programs that this one starts
    if os.path.exists(log):
        os.remove(log)
    began = time.time()
    result = subprocess.run(command, env=dict(os.environ, **{VARIABLE: late, VARIABLE + '_LOG': log}), capture_output=True,
                            text=True, errors='replace', **how)
    held = 0
    if os.path.exists(log):
        with open(log, encoding='utf-8', errors='replace') as lines:
            held = sum(1 for _ in lines)
    good = result.returncode == 0 and held > 0
    how_it_ended = 'good' if good else 'FAILED, exit code %d (0x%08X)' % (result.returncode, result.returncode & 0xFFFFFFFF)
    print('once more with threads %s ms late: %s, %d threads were late, %d s' % (late, how_it_ended, held, time.time() - began))
    if not good:
        print('\n'.join(line for line in result.stdout.splitlines() if 'FAIL' in line)[:3000])
        print(result.stderr[-3000:])
    return 0 if good else 1
