"""Starts a test program that measures time, with full power.

Windows 11 takes a program with no window in front for one that may be slow. Beside other programs that keep the card
busy it then gets hardly anything of it: beside two games a frame of the renderer's bench took 400 ms without this and 9
with it (found by the renderer's track, `ask_for_full_power` in port/renderer/draw/tools/bench.cpp). The game asks for
itself. A program does not take the wish over from the one that starts it, so `run`, in all else subprocess.run, asks in
its place right after the start. So the original's own classes in a test of ours get it too.
"""
import ctypes
import os
import subprocess
import sys


class State(ctypes.Structure):  # PROCESS_POWER_THROTTLING_STATE
    _fields_ = [('version', ctypes.c_ulong), ('control', ctypes.c_ulong), ('state', ctypes.c_ulong)]


def ask(process):
    """The speed and the timer are the program's to set (control), and neither is held back (state)."""
    if os.name != 'nt':
        return
    call = ctypes.WinDLL('kernel32', use_last_error=True).SetProcessInformation
    call.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_ulong]
    state = State(1, 5, 0)
    if not call(int(process._handle), 4, ctypes.byref(state), ctypes.sizeof(state)):  # 4: ProcessPowerThrottling
        print('full_power.py: Windows says no, error %d' % ctypes.get_last_error(), file=sys.stderr)


def run(command, **more):
    with subprocess.Popen(command, **more) as process:
        ask(process)
        out, err = process.communicate()
    return subprocess.CompletedProcess(command, process.returncode, out, err)
