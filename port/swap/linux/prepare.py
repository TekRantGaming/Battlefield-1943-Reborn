#!/usr/bin/env python3
"""Swap harness, Linux (task T-0080): the prepare step of port/swap/swap.py, run inside WSL.

    wsl -d Ubuntu-24.04 --exec python3 -I "<checkout, as WSL names it>/port/swap/linux/prepare.py" [--set pass]

It takes the arguments of `swap.py prepare` and writes the same files, build/swap/linux of this checkout, with the
Linux clang. Then port/swap/linux/build.sh links them into the Linux game.

Why it exists: the runner of scripts/verify compiles its test program (harness.cpp) as soon as it is made, and that
program is written for Windows only (windows.h). prepare uses the runner to compile and lower our sources and never
links that program. So this script answers that one compile with success and leaves every other command alone. No
Level 1 test can run through it: the test program does not exist afterwards.

Every file it writes is in build/swap of this checkout, its temporary files too. No bytecode is written into the
checkout.
"""
import os
import sys
from pathlib import Path

sys.dont_write_bytecode = True

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent.parent

# The Ubuntu package puts clang and clang++ side by side here. /usr/bin has only the names with a version, and
# run_all takes clang++ from the folder of clang.
CLANG = '/usr/lib/llvm-20/bin/clang'


def local_dir():
    """local/ of the main checkout. A worktree under wt/ cannot ask git for it here: its .git file holds a Windows
    path."""
    main = ROOT.parent.parent if ROOT.parent.name == 'wt' else ROOT
    return main / 'local'


def skip_harness_build(run_all):
    """Make run_all's command answer the compile of harness.cpp without running it."""
    harness = run_all.HERE / 'harness.cpp'
    real = run_all.command

    def command(args, log, timeout=180):
        if harness in args:
            log.write_text('not built: prepare does not link the Level 1 test program\n', encoding='utf-8')
            return True, ''
        return real(args, log, timeout)

    run_all.command = command


def main():
    if os.name == 'nt':
        raise SystemExit('run this in WSL. On Windows: python -I port/swap/swap.py prepare --platform linux')
    os.environ.setdefault('BF_LOCAL', str(local_dir()))
    os.environ.setdefault('BF_CLANG', CLANG)
    temp = ROOT / 'build' / 'swap' / 'tmp'
    temp.mkdir(parents=True, exist_ok=True)
    os.environ['TMPDIR'] = str(temp)

    sys.path.insert(0, str(HERE.parent))
    import swap

    skip_harness_build(swap.run_all)
    sys.argv = [sys.argv[0], 'prepare', '--platform', 'linux'] + sys.argv[1:]
    return swap.main()


if __name__ == '__main__':
    sys.exit(main())
