"""Where each of the game's vertex shaders takes its camera matrix from: the float constant registers of
worldViewProjMatrix or viewProjMatrix, worldMatrix and boneMatrices, by shader hash, from the shaders' own constant
tables. Ours: hashes and register numbers, no shader code.

    python -I tools/matrix_constants.py --game bf/assets --out bf/third_party/native-x-renderer/src/bf_matrices.inc \
        --storage "runs/*/user/cache/native_x_renderer/*.pipelines"

The renderer used to find a draw's camera matrix by its values alone (CameraVote::FindMatrix: the first four
consecutive registers that look like a perspective). The game names it: every vertex shader's Direct3D constant table
(see tools/light_constants.py for the container and the table) says which registers hold which constant. Read on
5 Dec 2026 from the 254 vertex shaders of bf/data/shaders/bf1943-shaders.list: 149 take worldViewProjMatrix (4
registers), 94 viewProjMatrix (4; their world matrix is applied first, worldMatrix's 3 registers or the bones'), none
both, 11 neither (the post process's full screen passes and a few screen space ones of the levels'). Every one of these
matrices is declared column major (class 3: each register a column of the matrix as the shader's mul(position, M)
sees it); the outdoor light's shadow transforms are 4x4 too but only their first 3 registers are set.

A shader in the table with 255 as its camera register has no camera matrix: the renderer looks no further. A shader
not in the table is left to the guess.

Vertex shaders' runtime names cannot be made from the files (their vertex fetch fields are filled in at bind time):
the list has the names test runs recorded, and --storage adds those of NativeXRenderer's shader storages by matching
their microcode to the files' containers of the same size, as tools/light_constants.py does.
"""
import argparse
import glob
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fbrb_extract  # noqa: E402
from light_constants import storage_shaders, vertex_shaders  # noqa: E402

CAMERA = (('worldViewProjMatrix', 1), ('viewProjMatrix', 2))


def constant_table(blob, at):
    """{name: (register set, register, count, class)} of the vertex shader container that holds the microcode at
    `at`, or None. The class is the type information's first half word: 2 a row major matrix, 3 a column major one."""
    start = blob.rfind(b'\x10\x2a\x11\x01', 0, at)
    if start < 0:
        return None
    v = blob.find(b'\xff\xfe\x03\x00', start, at)
    if v < 8:
        return None
    t = v - 8
    size, _, _, count, info = struct.unpack_from('>5I', blob, t)
    if size != 0x1c or count > 300:
        return None
    out = {}
    for i in range(count):
        n, rset, reg, cnt, _, type_info = struct.unpack_from('>IHHHHI', blob, t + info + i * 20)
        cls = struct.unpack_from('>H', blob, t + type_info)[0]
        out[blob[t + n:blob.find(b'\0', t + n)].decode('latin-1')] = (rset, reg, cnt, cls)
    return out


def row(table, h):
    """(hash, camera register, kind, world register, bones register); 255 where the shader has none."""
    def reg(name, count):
        rset, r, cnt, cls = table.get(name, (0, 255, 0, 0))
        if rset != 2 or r >= 255:
            return 255
        if cnt != count or cls != 3:
            print('%016x: %s in %d registers, class %d: left out' % (h, name, cnt, cls), file=sys.stderr)
            return 255
        return r
    camera, kind = 255, 0
    for name, k in CAMERA:
        r = reg(name, 4)
        if r == 255:
            continue
        if camera != 255:
            print('%016x: two camera matrices, left to the guess' % h, file=sys.stderr)
            return None
        camera, kind = r, k
    bones = 255
    if 'boneMatrices' in table and table['boneMatrices'][0] == 2:
        bones = table['boneMatrices'][1]
    return (h, camera, kind, reg('worldMatrix', 3), bones)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--game', required=True, help='the game folder (dist)')
    ap.add_argument('--list', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'bf', 'data',
                                                   'shaders', 'bf1943-shaders.list'))
    ap.add_argument('--out', required=True)
    ap.add_argument('--storage', nargs='*', default=[], help="NativeXRenderer's shader storages (globs) from runs")
    a = ap.parse_args()
    archives = {}
    rows = {}
    for line in open(a.list):
        p = line.split()
        if len(p) < 7 or p[0].startswith('#') or p[3] != 'fbrb' or p[1] != 'v':
            continue
        if p[4] not in archives:
            _, entries, data = fbrb_extract.read(os.path.join(a.game, p[4]))
            archives[p[4]] = ({e['name']: e for e in entries}, data)
        entries, data = archives[p[4]]
        e = entries[p[5]]
        table = constant_table(data[e['offset']:e['offset'] + e['size']], int(p[6]))
        if table is None:
            print('no constant table:', line.strip(), file=sys.stderr)
            continue
        r = row(table, int(p[0], 16))
        if r:
            rows[r[0]] = r
    listed = len(rows)
    # Vertex shaders the runtime saw that the list lacks: matched to the files' containers of their size.
    seen = {}
    for pattern in a.storage:
        for path in glob.glob(pattern, recursive=True):
            for h, (kind, code) in storage_shaders(path).items():
                if kind == 0 and h not in rows:
                    seen.setdefault(h, code)
    added = 0
    if seen:
        containers = {}  # microcode size: [(entry, place)]
        for root, _, files in os.walk(os.path.join(a.game, 'dist')):
            for name in sorted(files):
                if not name.endswith('.fbrb'):
                    continue
                try:
                    _, entries, data = fbrb_extract.read(os.path.join(root, name))
                except (ValueError, OSError, EOFError) as e:
                    print('not read:', name, e, file=sys.stderr)
                    continue
                for e in entries:
                    blob = data[e['offset']:e['offset'] + e['size']]
                    for at, size in vertex_shaders(blob):
                        containers.setdefault(size, []).append((blob, at))
        for h, code in sorted(seen.items()):
            found = set()
            for blob, at in containers.get(len(code), []):
                mine = blob[at:at + len(code)]
                differ = sum(1 for i in range(0, len(code), 4) if mine[i:i + 4] != code[i:i + 4])
                if differ <= max(8, len(code) // 32):  # an eighth of the dwords at most: the fetch fields
                    table = constant_table(blob, at)
                    if table is not None:
                        found.add(row(table, h))
            if len(found) != 1 or None in found:
                print('vertex shader %016x: %d different readings of the files' % (h, len(found)), file=sys.stderr)
                continue
            rows[h] = found.pop()
            added += 1
    out = sorted(rows.values())
    with open(a.out, 'w', newline='\n') as f:
        f.write('// Generated by tools/matrix_constants.py from the game\'s vertex shader constant tables: do not edit.\n')
        f.write('// {vertex shader hash, the first float constant of its camera matrix (4 registers, column major; 255:\n')
        f.write('// none), 1 worldViewProjMatrix / 2 viewProjMatrix / 0 none, worldMatrix\'s (3 registers),\n')
        f.write('// boneMatrices\'}. Sorted by hash.\n')
        for h, camera, kind, world, bones in out:
            f.write('{0x%016Xull, %d, %d, %d, %d},\n' % (h, camera, kind, world, bones))
    kinds = [sum(1 for r in out if r[2] == k) for k in (1, 2, 0)]
    print('%d vertex shaders from the list, %d more from %d in the storages -> %s: %d worldViewProjMatrix, '
          '%d viewProjMatrix, %d neither' % (listed, added, len(seen), a.out, *kinds))


if __name__ == '__main__':
    main()
