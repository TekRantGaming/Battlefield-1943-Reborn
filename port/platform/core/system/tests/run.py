"""Build and run the host tests of the platform's system group (task T-0173), without the game.

  python -I port/platform/core/system/tests/run.py [--cxx <compiler>] [--rex <sdk src folder>]

Windows: Visual Studio's clang, else clang++. Linux (WSL): g++, else clang++. The program goes to
build/system_tests/ under the checkout (ignored by git). Exit code 0 when every check passes.

When the SDK copy of ReXGlue is there (local/reborn-0814/sdk/src-bf/src of the main checkout, else local/reborn's, read
only, or --rex),
the error tables of its base/status.cpp (SDK 0.12) or xboxkrnl_error.cpp (before) are read into
build/system_tests/rex_dos_errors.txt, and the test checks
RtlNtStatusToDosError against them for every status they list. Nothing of it is copied into the repository.
"""
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
GROUP = os.path.dirname(HERE)
ROOT = os.path.abspath(os.path.join(GROUP, '..', '..', '..', '..'))


def visual_studio_clang():
    vswhere = os.path.join(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
                           'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    if not os.path.exists(vswhere):
        return None
    path = subprocess.run([vswhere, '-latest', '-products', '*', '-property', 'installationPath'],
                          capture_output=True, text=True).stdout.strip()
    cand = os.path.join(path, 'VC', 'Tools', 'Llvm', 'x64', 'bin', 'clang++.exe')
    return cand if os.path.exists(cand) else None


def compiler(args):
    if '--cxx' in args:
        return args[args.index('--cxx') + 1]
    if os.name == 'nt':
        found = visual_studio_clang() or shutil.which('clang++')
    else:
        found = os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
    if not found:
        raise SystemExit('no C++ compiler found: pass --cxx')
    return found


def rex_source(args):
    """The SDK copy's src folder: --rex, else local/ of this checkout or of the main checkout above wt/."""
    if '--rex' in args:
        return args[args.index('--rex') + 1]
    here = ROOT
    for _ in range(3):
        for copy in ('reborn-0814', 'reborn'):
            cand = os.path.join(here, 'local', copy, 'sdk', 'src-bf', 'src')
            if os.path.isdir(cand):
                return cand
        here = os.path.dirname(here)
    return None


def write_rex_tables(src, path):
    """Each of ReXGlue's error tables as one line: its base, then its entries, in hex."""
    text = ''
    for name in (('base', 'status.cpp'), ('kernel', 'xboxkrnl', 'xboxkrnl_error.cpp')):
        name = os.path.join(src, *name)
        if os.path.exists(name) and 'error_table_0x' not in text:
            with open(name, encoding='utf-8') as inp:
                text = inp.read()
    lines = []
    for m in re.finditer(r'(?:const uint32_t|constexpr u32) error_table_0x([0-9A-Fa-f]+)\[\] = \{(.*?)\};', text, re.S):
        values = re.findall(r'(0x[0-9A-Fa-f]+|\b0\b),', m.group(2))
        lines.append(' '.join(['%X' % int(m.group(1), 16)] + ['%X' % int(v, 0) for v in values]))
    order = re.search(r'(?:error_tables|kErrorTables)\[\] = \{(.*?)\{0, 0, nullptr\}', text, re.S)
    bases = [int(b, 16) for b in re.findall(r'ENTRY\(0x([0-9A-Fa-f]+)\)', order.group(1))]
    by_base = {int(line.split()[0], 16): line for line in lines}
    with open(path, 'w', encoding='utf-8') as f:
        for b in bases:
            f.write(by_base[b] + '\n')
    return len(bases)


def main():
    cxx = compiler(sys.argv[1:])
    out = os.path.join(ROOT, 'build', 'system_tests')
    os.makedirs(out, exist_ok=True)
    tables = os.path.join(out, 'rex_dos_errors.txt')
    if os.path.exists(tables):
        os.remove(tables)
    src = rex_source(sys.argv[1:])
    if src:
        print('ReXGlue tables: %d from %s' % (write_rex_tables(src, tables), src), flush=True)
    else:
        print('ReXGlue tables: no SDK copy here; RtlNtStatusToDosError is checked on fixed cases only', flush=True)
    exe = os.path.join(out, 'system_tests' + ('.exe' if os.name == 'nt' else ''))
    port = os.path.join(ROOT, 'port')
    # The files group's path helpers and the loader's SHA1, which system_core.cpp uses (both pure, no ReXGlue).
    cmd = [cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-I' + port, '-o', exe,
           os.path.join(GROUP, 'system_core.cpp'), os.path.join(port, 'platform', 'core', 'files', 'guest_path.cpp'),
           os.path.join(port, 'loader', 'src', 'crypto.cpp'), os.path.join(HERE, 'system_tests.cpp')]
    print(' '.join(cmd), flush=True)
    if subprocess.run(cmd).returncode != 0:
        print('build failed')
        return 1
    return subprocess.run([exe] + ([tables] if src else [])).returncode


if __name__ == '__main__':
    sys.exit(main())
