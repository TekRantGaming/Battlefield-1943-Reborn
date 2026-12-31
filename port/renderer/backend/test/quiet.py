"""Nothing of ours takes the graphics card or starts a compiler while somebody plays on this PC, or while a test measures
one program by itself (scripts/r2d/game_test.py --alone). The rules are 15 and 16 of docs/recomp-into-decomp.md.

  import quiet
  quiet.wait()          until neither is so
  quiet.run(command)    subprocess.run after that wait. A program of ours that is at work when a player starts the game is
                        stopped, and it starts again once that game is over.
  python -I port/renderer/backend/test/quiet.py [<program> <arguments>]     the same for a script: the wait, and the program
"""
import ctypes
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'scripts' / 'r2d')]
import bflib  # noqa: E402

LOCAL = Path(bflib.main_root()) / 'local' / 'r2d'


def plays():
    """Whether somebody plays, or did within the last ten minutes: the tests' guard keeps the file new that long
    (scripts/r2d/memory_guard.py)."""
    try:
        return time.time() - (LOCAL / 'player').stat().st_mtime < 20
    except OSError:
        return False


def runs(line, script):
    """Whether this command line of a python runs that script itself. One that starts another python with it has its name
    in the line too, and stands beside it from the first minute in the line of the tests to the last."""
    words = re.findall(r'"[^"]*"|\S+', line or '')[1:]
    first = next((w.strip('"') for w in words if not w.startswith('-')), '')
    return re.split(r'[\\/]', first)[-1].lower() == script


def measured_alone():
    """Whether a test runs that wants the PC to itself. One that still stands in the line does not count."""
    if os.name != 'nt' or not (LOCAL / 'line').is_dir():
        return False
    import memory_guard as guard  # it knows how to read another program's command line
    from ctypes import wintypes as wt
    waiting = {n[:-5].split('-')[-1] for n in os.listdir(LOCAL / 'line') if n.endswith('.lock')}
    pids, used = (wt.DWORD * 8192)(), wt.DWORD()
    guard.k32.K32EnumProcesses(pids, ctypes.sizeof(pids), ctypes.byref(used))
    for pid in pids[:used.value // 4]:
        handle = guard.k32.OpenProcess(0x1000, False, pid)
        if not handle:
            continue
        try:
            path, size = ctypes.create_unicode_buffer(1024), wt.DWORD(1024)
            if not guard.k32.QueryFullProcessImageNameW(handle, 0, path, ctypes.byref(size)) or \
                    not os.path.basename(path.value).lower().startswith('python'):
                continue
            line = guard.command_line(handle)
            if runs(line, 'game_test.py') and '--alone' in line and str(pid) not in waiting:
                return True
        finally:
            guard.k32.CloseHandle(handle)
    return False


def wait():
    told = False
    while plays() or measured_alone():
        if not told:
            print('waits: somebody plays on this PC, or a test measures one program alone', file=sys.stderr, flush=True)
        told = True
        time.sleep(3)


def run(command, most=None, **more):
    """`most`: a program that is not through after so many seconds has failed, and it is left as it is. It should have ended itself
    before: one that did not may stand within the graphics driver, and Windows keeps such a one until the PC restarts."""
    if more.pop('capture_output', False):
        more['stdout'] = more['stderr'] = subprocess.PIPE
    while True:
        wait()
        program, begun = subprocess.Popen(command, **more), time.monotonic()
        while True:
            try:
                out, err = program.communicate(timeout=1)
                return subprocess.CompletedProcess(command, program.returncode, out, err)
            except subprocess.TimeoutExpired:
                if plays():
                    program.kill()
                    program.communicate()
                    break
                if most and time.monotonic() - begun > most:
                    print('quiet.py: process %d is not through after %d s, and it is left as it is' % (program.pid, most), file=sys.stderr)
                    return subprocess.CompletedProcess(command, 1, None, None)


if __name__ == '__main__':
    if len(sys.argv) > 1:
        sys.exit(run(sys.argv[1:]).returncode)
    wait()
