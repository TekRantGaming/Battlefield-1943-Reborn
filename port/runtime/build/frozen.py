"""The frozen copies of the recompiled game code (task T-0098, point 4; port/runtime/README.md).

  python -I port/runtime/build/frozen.py [folder] [--take]

Checks a folder of the code generator's output (the one of the form BF_GAME_CODE names, runtime_build.py) against the
digest of the copy that our runtime was tested with. With --take the folder's generated files are then copied to where
the build reads them. The build never runs a code generator. Run this once after you made the copy from your own
default.xex. No file of the game and no text of the generated code is kept here: only the count of its files and one
SHA256 over their names and hashes.
"""
import argparse
import hashlib
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import runtime_build as build  # noqa: E402

# context: made on 22 Nov 2026 from local/recomp/generated. A run of SDK 0.10's generator on default.xex gave the same.
# locals: made on 22 Dec 2026 from what SDK 0.12's generator wrote for the build of Reborn 0.4.8.12.
FROZEN = {
    'context': (328, '17e3406a5c1bc5875cd2e5a47052019da3b67f0e58d55744be5cde76fe7dd2cc'),
    'locals': (328, 'beed347b743810120532d442c48ead434a2675d8d9b36b47855e40dd7f80b912'),
}


def generated(folder):
    """The names of the generated sources and headers, in order. The generator's own notes are not among them."""
    return sorted(n for n in os.listdir(folder) if n.endswith(('.cpp', '.h', '.cmake')))


def tree_digest(folder):
    """The count of the generated sources and headers, and the SHA256 of their names and hashes in name order."""
    names = generated(folder)
    total = hashlib.sha256()
    for name in names:
        with open(os.path.join(folder, name), 'rb') as inp:
            total.update(('%s %s\n' % (hashlib.sha256(inp.read()).hexdigest(), name)).encode('utf-8'))
    return len(names), total.hexdigest()


def check(folder):
    if not os.path.isdir(folder):
        print('no folder %s: port/runtime/README.md says how to make it' % folder)
        return False
    found, expected = tree_digest(folder), FROZEN[build.form()]
    if found == expected:
        print('frozen, the form %s: %d files, %s' % ((build.form(),) + found))
        return True
    print('not the frozen copy of the form %s: %d files with %s, expected %d with %s'
          % ((build.form(),) + found + expected))
    return False


def use(folder, take):
    """Checks the folder. With take its files then go to the folder the build reads."""
    if not check(folder):
        return False
    if not take:
        return True
    os.makedirs(build.code_dir(), exist_ok=True)
    for name in generated(folder):
        shutil.copy2(os.path.join(folder, name), os.path.join(build.code_dir(), name))
    print('copied to %s' % build.code_dir())
    return check(build.code_dir())  # a file of an older copy may be left in it


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('folder', nargs='?', default=build.code_dir(), help='default: the folder the build reads')
    ap.add_argument('--take', action='store_true', help='then copy its files to the folder the build reads')
    args = ap.parse_args()
    return 0 if use(args.folder, args.take) else 1


if __name__ == '__main__':
    sys.exit(main())
