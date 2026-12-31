"""Check the status table of RtlNtStatusToDosError (task T-0173) against the public Windows mapping.

  python -I port/platform/core/system/tools/dos_errors.py

Windows only: each entry of dos_error_table.inc is compared with RtlNtStatusToDosError of the host's ntdll. An
entry marked Xbox must differ from it (the Xbox 360 kernel maps it otherwise); every other entry must be equal.
Exit code 0 when that holds. The comparison with ReXGlue's table is in tests/run.py.
"""
import ctypes
import os
import re
import sys

TABLE = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'dos_error_table.inc')


def entries():
    out = []
    for line in open(TABLE, encoding='utf-8'):
        m = re.match(r'\{0x([0-9A-F]{8}), 0x([0-9A-F]{8})\},(.*)', line)
        if m:
            out.append((int(m.group(1), 16), int(m.group(2), 16), 'Xbox' in m.group(3)))
    return out


def main():
    if os.name != 'nt':
        print('dos_errors: needs the ntdll of Windows; nothing checked')
        return 0
    nt = ctypes.WinDLL('ntdll')
    lookup = nt.RtlNtStatusToDosError
    lookup.argtypes = [ctypes.c_uint32]
    lookup.restype = ctypes.c_uint32
    bad = 0
    table = entries()
    if [s for s, _, _ in table] != sorted(set(s for s, _, _ in table)):
        print('the statuses are not sorted and unique')
        bad += 1
    for status, error, xbox in table:
        windows = lookup(status)
        if xbox == (windows == error):
            bad += 1
            print('0x%08X: table 0x%X, Windows 0x%X%s' % (status, error, windows, ' (marked Xbox)' if xbox else ''))
    print('dos_errors: %d entries, %d marked Xbox, %d wrong' % (len(table), sum(1 for e in table if e[2]), bad))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
