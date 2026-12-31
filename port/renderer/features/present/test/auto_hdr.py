"""Whether Windows' Auto HDR reaches the pictures of our presenter: builds auto_hdr.cpp and runs it, on the PC's own screen.

  python -I port/renderer/features/present/test/auto_hdr.py --out folder [--build-only] [options of auto_hdr.cpp]

It covers the screen for some seconds. So it stands in no list of tests, and is run by hand when nobody uses the PC."""
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run  # noqa: E402


def build(out):
    port = run.ROOT / 'port' / 'renderer'
    sources = [port / 'backend' / n for n in run.BACKEND]
    sources += [run.PRESENT / 'src' / n for n in ('rules.cpp', 'presenter.cpp')] + [run.HERE / 'auto_hdr.cpp']
    args = ['-std=c++20', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers', '-D_WIN32_WINNT=0x0A00',
            '-DNTDDI_VERSION=0x0A00000B', '-isystem', str(run.ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include')]
    newest = max(p.stat().st_mtime for f in ('backend', 'features/present/src') for p in (port / f).glob('*.h'))
    objects = [out / (s.stem + '.o') for s in sources]
    cxx = run.clang()
    todo = [(s, o) for s, o in zip(sources, objects) if not o.exists() or o.stat().st_mtime < max(newest, s.stat().st_mtime)]
    for source, made in todo:
        run.compile_one(cxx, source, made, args)
    exe = out / 'bf_auto_hdr_test.exe'
    if todo or not exe.exists():
        subprocess.run([cxx, '-g', '-static', '-o', str(exe)] + [str(o) for o in objects] +
                       ['-luser32', '-ladvapi32', '-ldxgi', '-ld3d11'], check=True)
    return exe


def main():
    args = sys.argv[1:]
    if '--out' not in args:
        sys.exit(__doc__)
    at = args.index('--out')
    out = Path(args[at + 1]).resolve()
    del args[at:at + 2]
    out.mkdir(parents=True, exist_ok=True)
    exe = build(out)
    if '--build-only' in args:
        return 0
    try:
        return subprocess.run([str(exe)] + args, cwd=out).returncode
    finally:
        for left in out.glob('*.hive*'):  # its registry
            left.unlink(missing_ok=True)


if __name__ == '__main__':
    sys.exit(main())
