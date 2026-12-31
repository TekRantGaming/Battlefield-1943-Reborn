"""Compile and link our programs of this folder with any C++20 compiler (docs/renderer-shaders.md): our setup tool and
the tests. No SDK. Used by reference.py and test/run.py.

  python -I port/renderer/shaders/setup/our_build.py        builds bf_make_set and prints its path

xxHash is one header, our own copy in port/third_party.
"""
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
SHADERS = os.path.dirname(HERE)
ROOT = os.path.abspath(os.path.join(SHADERS, '..', '..', '..'))
OUT = os.path.join(ROOT, 'build', 'shaders')
KNOWN = [os.path.expanduser(r'~\.local\share\retcomm\toolchains\cmake-clang-v1\latest\bin\clang++.exe')]
OURS = ['-Wall', '-Wextra', '-Werror']


def main_root():
    """The folder whose local/ has the private copy of Reborn 0.4.8.14: this tree, or the one its worktree is in."""
    for root in (ROOT, os.path.dirname(os.path.dirname(ROOT))):
        if os.path.exists(os.path.join(root, 'local', 'reborn-0814')):
            return root
    return ROOT


def compiler():
    names = ['clang++'] if os.name == 'nt' else ['clang++', 'g++']
    for cand in [os.environ.get('CXX')] + [shutil.which(n) for n in names] + KNOWN:
        if cand and (os.path.exists(cand) or shutil.which(cand)):
            return cand
    raise SystemExit('no C++ compiler found: set CXX')


def xxhash():
    """The folder of xxhash.h, or None."""
    folder = os.path.join(ROOT, 'port', 'third_party', 'xxHash')
    return folder if os.path.exists(os.path.join(folder, 'xxhash.h')) else None


def translator():
    """The sources of our translator."""
    folder = os.path.join(SHADERS, 'translate')
    return [os.path.join(folder, n) for n in sorted(os.listdir(folder)) if n.endswith('.cpp')]


def maker():
    """Everything that makes shaders from the game's microcode: what a program needs that draws with no set file."""
    names = ('prepared_set.cpp', 'storage_reader.cpp', 'shader_list.cpp', 'shader_maker.cpp')
    return translator() + [os.path.join(SHADERS, n) for n in names]


def build(name, sources, out=OUT):
    """`sources`: files, or (file, flags) for one with other flags than ours. The program's path, or None."""
    cxx = compiler()
    os.makedirs(out, exist_ok=True)
    hash_folder = xxhash()
    common = ['-std=c++20', '-O2'] + (['-isystem', hash_folder] if hash_folder else [])
    if os.name == 'nt':
        common.append('-D_CRT_SECURE_NO_WARNINGS')  # Visual Studio's headers call _wfopen and others deprecated

    def one(item):
        source, flags = item if isinstance(item, tuple) else (item, OURS)
        obj = os.path.join(out, name + '_' + os.path.splitext(os.path.basename(source))[0] + '.o')
        code = subprocess.run([cxx] + common + list(flags) + ['-c', source, '-o', obj]).returncode
        return obj if code == 0 else None

    with ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(one, sources))
    if None in objects:
        return None
    exe = os.path.join(out, name + ('.exe' if os.name == 'nt' else ''))
    threads = [] if os.name == 'nt' else ['-pthread']
    return exe if subprocess.run([cxx] + objects + ['-o', exe] + threads).returncode == 0 else None


def make_set():
    """Our setup tool."""
    if not xxhash():
        print('no xxhash.h in port/third_party')
        return None
    return build('bf_make_set', maker() + [os.path.join(HERE, 'make_set.cpp')])


if __name__ == '__main__':
    tool = make_set()
    print(tool or 'FAILED')
    sys.exit(0 if tool else 1)
