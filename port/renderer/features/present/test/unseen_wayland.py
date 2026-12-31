"""A window on a Wayland desktop that holds its images back: builds unseen_wayland.cpp in WSL and runs it there on Mesa's
software card. Nothing is shown on any screen. Usage: python -I port/renderer/features/present/test/unseen_wayland.py
[--seconds 20]. It needs clang++-20, libwayland-dev and mesa-vulkan-drivers in Ubuntu-24.04."""
import argparse
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run  # noqa: E402


def wsl(path):
    path = Path(path).resolve()
    return '/mnt/%s/%s' % (path.drive[0].lower(), path.as_posix()[3:])


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--seconds', type=float, default=20)
    ap.add_argument('--jobs', type=int, default=2)
    a = ap.parse_args()
    out = run.ROOT / 'build' / 'T-0210' / 'present' / 'wayland'
    out.mkdir(parents=True, exist_ok=True)
    port = run.ROOT / 'port' / 'renderer'
    sources = [port / 'backend' / n for n in run.BACKEND]
    sources += [run.PRESENT / 'src' / n for n in ('rules.cpp', 'presenter.cpp')] + [run.HERE / 'unseen_wayland.cpp']
    vulkan = run.ROOT / 'port' / 'third_party' / 'Vulkan-Headers' / 'include'
    lines = ['set -e', 'cd "%s"' % wsl(out)]
    for s in sources:
        lines.append('echo "%s"' % s.name)
        lines.append('nice clang++-20 -std=c++20 -O2 -Wall -Wextra -Werror -Wno-missing-field-initializers -I"%s" -c "%s" -o %s'
                     % (wsl(vulkan), wsl(s), re.sub(r'\.cpp$', '.o', s.name)))
    lines += ['clang++-20 -o unseen_wayland *.o -lwayland-server -lwayland-client -ldl -lpthread',
              'VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json nice ./unseen_wayland %g' % a.seconds]
    script = out / 'run.sh'
    script.write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')
    return subprocess.run(['wsl', '-d', 'Ubuntu-24.04', '--exec', 'bash', wsl(script)]).returncode


if __name__ == '__main__':
    sys.exit(main())
