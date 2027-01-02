"""The houses, walls, bridges and small things of the Isle of Arran, packed for the program (docs/r2d/arran.md).

  python port/reborn/data/arran/make_models.py FOLDER [folder to write into]

FOLDER holds our maker of buildings (local/r2d/arran/work/buildings): cooked/NAME.cooked, one file for each thing that maker/cook.py has
finished, maker/edges.cooked with the loose stones that lie at the edge of a hole (maker/edges.py), and maker/pictures.pack with the
pictures that all of them share. Everything in them is our own work: meshes, pictures, shapes
and the trees over them. What a level needs besides is the game's (the patterns of the partitions, the frame of a collision file, the
programs of the surfaces), and is taken from the player's own files when the level is made: arran_models.h. Nothing of the game goes in.

It writes models.pack (gzip) and models.h, whose text changes with the pack, so the program is built again. The same files give the same bytes.

The pack, all numbers with the high byte first, a text is u8 length and its letters, a blob u32 size and its bytes:
  u32 'MODL', u32 version
  u32 pictures: text name, blob file
  u32 surfaces: text name, text the game's surface that it is drawn as, u8 places: u8 sampler, text picture ('*' is the thing's own path)
  u32 things: text name, 6 floats its box, text its set of surfaces, text its steps of detail, text the surface of its far mesh,
      u8 near surfaces: u16 number (the first one also draws the depth); u8 1: glass far away too
      u16 draws: text name, u8 corner (0 near, 1 far, 2 depth)
      u8 materials of the collision: text; u8 the main one
      u16 parts: text name, u8 kind, u8 1: stands for ever, float health, text made of, u8 its number of the materials, 6 floats box,
          u16 links: u16 part
      u8 kinds of loose stones that it uses: u8 number
      u16 links that have loose stones: u16 larger part, u16 smaller part, u16 stones: u8 which of these kinds, 15 floats: right, up, out, place, normal
      u8 bodies: u8 letter, 3 floats where its tree begins, float the tree's scale, blob tree, u16 pieces: u16 part, u8 material, u32 points,
          3 floats each, u32 triangles, 3 u16 each
      u8 files: text name behind the thing's path, text type, blob
  the surface of the loose stones, as above
  u8 kinds of loose stones: text name, text its set of surfaces, u8 draws: text name, u8 corner (3 one alone, 4 many at once, 5 and 6 the same for the depth),
      u8 files: text name behind its path, text type, blob
"""
import hashlib
import os
import pickle
import struct
import sys
import zlib

VERSION = 2
KINDS = ('wall', 'gable', 'stone', 'chimney', 'roof', 'floor', 'wood', 'glass', 'cloth')  # the order of arran_models.h
FORM = {'near': 0, 'far': 1, 'depth': 2, 'solid': 3, 'many': 4, 'deep': 5, 'deep many': 6}


def u8(v): return struct.pack('>B', v)
def u16(v): return struct.pack('>H', v)
def u32(v): return struct.pack('>I', v)
def floats(*v): return struct.pack('>%df' % len(v), *map(float, v))
def text(s): b = s.encode('ascii'); assert len(b) < 256, s; return u8(len(b)) + b
def blob(b): return u32(len(b)) + bytes(b)


def thing(c, surface, game_name, kinds_of_stones):
    path = c['object']
    out = [text(c['name']), floats(*c['box'][0], *c['box'][1]), text(c['set']), text(c['lod'][0]), text(c['far_surface'])]
    near = [c['first']] + [k for k in c['near'] if k != c['first']]
    assert near == list(c['near']), 'the first surface is not the first one'
    out += [u8(len(near)), *(u16(surface[k]) for k in near), u8(c['far_glass'])]
    draws = [('%s_lod%d/%s/Standard' % (c['mesh'], n, x), 'depth' if x.endswith('_ZOnly') else 'far' if n else 'near') for n, names in enumerate(c['draws']) for x in names]
    out += [u16(len(draws)), *(text(n) + u8(FORM[f]) for n, f in draws)]
    q = c['shape']
    kinds = [game_name.get(x, x).lower() for x in q['kinds']]
    made_of = [game_name.get(x.lower(), x) for x in c['strength']]
    number = [kinds.index(x.lower()) for x in made_of]
    main = kinds.index(kinds[max(set(number), key=number.count)])
    out += [u8(len(kinds)), *map(text, kinds), u8(main)]
    out.append(u16(len(c['parts'])))
    for p, m, n, b in zip(c['parts'], made_of, number, q['boxes']):
        out += [text(p['name']), u8(KINDS.index(p['kind'])), u8(bool(p.get('supported'))), floats(0. if p.get('supported') else p['health']), text(m), u8(n), floats(*b), u16(len(p['links'])), *map(u16, p['links'])]
    edges = sorted((c.get('edges') or {}).items())
    mine = c.get('bunches') or []
    out += [u8(len(mine)), *(u8(kinds_of_stones.index(n)) for n in mine), u16(len(edges))]
    for (a, b), stones in edges:
        out += [u16(a), u16(b), u16(len(stones)), *(u8(m) + floats(*x, *y, *z, *at, *n) for m, x, y, z, at, n in stones)]
    out.append(u8(len(q['bodies'])))
    for letter, subs, (at, scale, tree) in q['bodies']:
        out += [u8(ord(letter)), floats(*at, scale), blob(tree), u16(len(subs))]
        for piece, material, points, faces in subs:
            out += [u16(piece), u8(material), u32(len(points)), points.astype('>f4').tobytes(), u32(len(faces)), faces.astype('>u2').tobytes()]
    files = [(n[len(path):], t, b) for n, (t, b) in c['files'].items()]
    assert all(n.startswith(path) for n in c['files'])
    out += [u8(len(files)), *(text(n) + text(t) + blob(b) for n, t, b in files)]
    return b''.join(out)


def main():
    folder = sys.argv[1]
    to = sys.argv[2] if len(sys.argv) > 2 else os.path.dirname(os.path.abspath(__file__))
    sys.path[:0] = [os.path.join(folder, 'maker'), folder]
    import edges
    import materials as M
    import place
    things = []
    for n in sorted(os.listdir(os.path.join(folder, 'cooked'))):
        if n.endswith('.cooked'):
            with open(os.path.join(folder, 'cooked', n), 'rb') as f:
                things.append(pickle.load(f))
    with open(os.path.join(folder, 'maker', 'pictures.pack'), 'rb') as f:
        pictures = pickle.load(f)
    with open(edges.PACK, 'rb') as f:
        stones = pickle.load(f)
    used = sorted({k for c in things for k in c['near']})
    surface = {k: n for n, k in enumerate(used + ['far'])}
    shared = sorted({*M.used(used), *edges.SLOTS.values()})
    out = [b'MODL', u32(VERSION), u32(len(shared))]
    out += [text(M.TEX + n) + blob(pictures[n]) for n in shared]
    own = {'occlusion': '*_Occlusion', 'far occlusion': '*_Far_Occlusion', 'far colour': '*_Far'}
    out.append(u32(len(surface)))
    for k in surface:
        like, slots = M.PROGRAM['far' if k == 'far' else M.MATERIAL[k]['program']]
        what = own if k == 'far' else {**own, **{w: M.TEX + n for w, n in M.MATERIAL[k]['pictures'].items()}}
        L = [(n, what[w]) for n, w in slots.items() if what.get(w)]
        out += [text('' if k == 'far' else M.SURF + k.title().replace('_', '')), text(like), u8(len(L)), *(u8(n) + text(p) for n, p in L)]
    sizes = {}
    out.append(u32(len(things)))
    for c in things:
        b = thing(c, surface, place.GAME_NAME, [f['name'] for f in stones])
        sizes[c['name']] = len(b)
        out.append(b)
    out += [text(edges.SURFACE), text(edges.LIKE), u8(len(edges.SLOTS)), *(u8(n) + text(M.TEX + w) for n, w in edges.SLOTS.items()), u8(len(stones))]
    for f in stones:
        path = edges.PATH + f['name'] + '/' + f['name']
        assert all(n.startswith(path) for n in f['files'])
        out += [text(f['name']), text(f['set']), u8(len(f['draws'])), *(text(n) + u8(FORM[k]) for n, k in f['draws'])]
        out += [u8(len(f['files'])), *(text(n[len(path):]) + text(t) + blob(b) for n, (t, b) in f['files'].items())]
    raw = b''.join(out)
    z = zlib.compressobj(9, zlib.DEFLATED, -15)
    body = z.compress(raw) + z.flush()
    pack = b'\x1f\x8b\x08\0\0\0\0\0\x02\xff' + body + struct.pack('<II', zlib.crc32(raw), len(raw) & 0xffffffff)
    with open(os.path.join(to, 'models.pack'), 'wb') as f:
        f.write(pack)
    with open(os.path.join(to, 'models.h'), 'w', encoding='ascii', newline='\n') as f:
        f.write('// Written by make_models.py with models.pack: the program is built again when the pack changes.\n#pragma once\n#define BF_ARRAN_MODELS_MADE "%s"\n' % hashlib.sha256(pack).hexdigest()[:16])
    print('models.pack', len(pack), 'bytes, unpacked', len(raw), '|', len(shared), 'pictures', sum(len(pictures[n]) for n in shared), '|', ', '.join('%s %d' % kv for kv in sizes.items()))


if __name__ == '__main__':
    main()
