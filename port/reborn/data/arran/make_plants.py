"""The trees, the bushes and the undergrowth of the Isle of Arran, packed for the program (docs/r2d/arran.md).

  python -I port/reborn/data/arran/make_plants.py FOLDER [folder to write into]

FOLDER holds our maker of plants (local/r2d/arran/work/plants): ready/NAME.plant, one file for each plant that its cook.py has finished.
Everything in them is our own work: shapes that our own code grows, twigs that Blender draws from shapes of ours, bark that is painted by
numbers. What a level needs besides is the game's (the partitions, the collision of the trunk, the way a tree falls, the programs of bark
and leaves) and is taken from the player's own files when the level is made: game/arran_plants.h. Nothing of the game goes in.

It writes plants.pack (gzip) and plants.h, whose text changes with the pack, so the program is built again. The same files give the same bytes.

The pack: u32 'PLNT', u32 1, u32 number of files, then each: name, 0, type, 0, u32 size, its bytes. The first file is the recipe, a text:
  plant NAME LIKE OBJECT MESH FALLEN FAR CROWN     ours, the game's object that it follows, names of ours, the effect when the crown goes (- for none)
  surface NAME SHADER                              of the plant above
  form PART CORNER                                 how the corners of a mesh part are kept
  look SURFACE LIKE [PICTURE OURS]...              which surface of the game's gives the programs, and the pictures in the place of its own
  own BRIGHT                                       the look above keeps the colours of its picture, so many thousandths of them, in the place of the
                                                   ground's (undergrowth)
  behind PART                                      the look above, a far picture, takes the light as the near tree does, and so many thousandths of
                                                   the light that falls on the tree from behind
  sun PART                                         how many thousandths of the sun that far picture takes: what the shade of its own crown leaves
  wear PUT PLANT FOLDER KIND FROM COUNT            which trees of the game's levels become ours, and what a layout calls them (COUNT 0: all the others)
"""
import gzip
import hashlib
import os
import pickle
import struct
import sys
import time

TREES = ('pine_01', 'pine_02', 'pine_03', 'gorse_01', 'gorse_02', 'birch_01', 'burnt_01', 'burnt_02', 'burnt_03', 'stump_01', 'hawthorn_01', 'rowan_01',
         'birch_02', 'spruce_02', 'rhododendron_01', 'oak_01', 'ivy_01', 'reed_01', 'stump_02', 'snag_01')
UNDERGROWTH = ('heather_01', 'heather_02', 'bracken_01', 'moor_grass_01', 'moor_grass_02', 'rush_01', 'thistle_01', 'foxglove_01', 'cotton_grass_01')

NEEDLES = 'effects/destruction/specific/vegetation/trees/firtree/effect_firtree_explosion_01'
WOOD = 'effects/destruction/generic/vegetation/tree/effect_destruction_tree_01'
CROWN = dict(pine_01=NEEDLES, pine_02=NEEDLES, pine_03=NEEDLES, spruce_02=NEEDLES, burnt_01=WOOD, burnt_02=WOOD, burnt_03=WOOD, stump_01=WOOD,
             stump_02=WOOD, snag_01=WOOD)

WAKE, TRAINING, GUADALCANAL, IWO_JIMA = 'wake_island_s', 'wake_island_tutorial', 'guadal_canal', 'iwo_jima_s'
WEAR = (
    # 783 tall pines
    ('pine_tall', 'pine_01', WAKE, 'palmtree_01', 0, 0), ('pine_tall', 'pine_01', TRAINING, 'palmtree_01', 0, 0),
    ('pine_tall', 'pine_01', GUADALCANAL, 'palmtree_01', 0, 0), ('pine_tall', 'pine_01', IWO_JIMA, 'palmtree_01', 0, 0),
    ('pine_tall', 'pine_03', WAKE, 'palmtree_03', 0, 0), ('pine_tall', 'pine_03', TRAINING, 'palmtree_03', 0, 0),
    ('pine_tall', 'pine_03', GUADALCANAL, 'palmtree_03', 0, 60),
    # 220 burnt: 95 tall poles, 15 short ones, 50 oaks, 60 stumps; 30 trunks that a shell broke at 4 m (a layout puts them at -2.6)
    ('pine_dead', 'burnt_01', GUADALCANAL, 'palmtree_03', 60, 0), ('pine_dead', 'burnt_01', IWO_JIMA, 'palmtree_03', 0, 0),
    ('pine_dead', 'burnt_03', GUADALCANAL, 'palmtree_02', 0, 15), ('snag', 'snag_01', GUADALCANAL, 'palmtree_02', 15, 30),
    ('pine_dead', 'burnt_02', GUADALCANAL, 'palmtree_02', 45, 0),
    ('pine_dead', 'stump_01', WAKE, 'palmtreesmall_01', 0, 60),
    # 432 that lean
    ('pine_bent', 'pine_02', WAKE, 'palmtree_02', 0, 0), ('pine_bent', 'pine_02', TRAINING, 'palmtree_02', 0, 0),
    ('pine_bent', 'pine_02', IWO_JIMA, 'palmtree_02', 0, 0),
    # 362 birches, 1,264 gorse bushes, 120 burnt ones for the front
    ('birch', 'birch_01', GUADALCANAL, 'beech_01', 0, 0), ('birch', 'birch_01', IWO_JIMA, 'beech_01', 0, 90),
    ('gorse', 'gorse_01', WAKE, 'mebush_01', 0, 0), ('gorse_dead', 'gorse_02', TRAINING, 'mebush_01', 0, 120),
    ('gorse', 'gorse_01', TRAINING, 'mebush_01', 120, 0),
    # 670 hawthorns and small round birches stand under the name that the game's own tree had
    ('acacia_01', 'hawthorn_01', WAKE, 'acacia_01', 0, 0), ('acacia_01', 'birch_02', TRAINING, 'acacia_01', 0, 0),
    ('acacia_01', 'hawthorn_01', IWO_JIMA, 'acacia_01', 60, 0),
    # 219 rowans
    ('rowan', 'rowan_01', GUADALCANAL, 'acacia_01', 0, 0), ('rowan', 'rowan_01', IWO_JIMA, 'acacia_01', 0, 60),
    # 143 young spruces, 60 low stumps (a layout puts them at -1.35)
    ('spruce', 'spruce_02', WAKE, 'palmtreesmall_01', 60, 0), ('stump', 'stump_02', TRAINING, 'palmtreesmall_01', 0, 60),
    ('spruce', 'spruce_02', TRAINING, 'palmtreesmall_01', 60, 0),
    ('spruce', 'spruce_02', GUADALCANAL, 'palmtreesmall_01', 0, 0), ('spruce', 'spruce_02', IWO_JIMA, 'palmtreesmall_01', 0, 0),
    # 353 rhododendrons for the castle's gardens, 120 ivies for walls, 247 reeds for the river
    ('rhododendron', 'rhododendron_01', GUADALCANAL, 'mebush_01', 0, 0),
    ('ivy', 'ivy_01', IWO_JIMA, 'mebush_01', 0, 120), ('reed', 'reed_01', IWO_JIMA, 'mebush_01', 120, 0),
    # 113 oaks, also under the old name
    ('beech_01', 'oak_01', IWO_JIMA, 'beech_01', 90, 0),
)


# a far picture shows so many thousandths of the light that falls on its tree from behind, and so many of the sun (1,000 where nothing stands):
# a near tree shades its own crown, a flat picture cannot. Measured in the game, tree by tree, near against far
BEHIND = 60
SUN = dict(pine_01=300, pine_02=300, pine_03=300, birch_01=450, birch_02=250, hawthorn_01=500, rowan_01=580, spruce_02=400, oak_01=520)


def pack(plants):
    """the whole file, not yet pressed together. plants: the .plant files' contents in order"""
    lines, files, looks, had, suns = [], [], [], set(), {}
    for p in plants:
        if p['under']:
            lines.append('# %s %s' % (p['name'], p['mesh']))
        else:
            lines.append(' '.join(['plant', p['name'], p['like'], p['object'], p['mesh'], p['fallen'] or '-', p['far'] or '-', CROWN.get(p['name'], '-')]))
            lines += ['surface %s %s' % q for q in p['surfaces']]
        lines += ['form %s %s' % q for q in p['forms']]
        looks += p['looks']
        suns[p['far']] = SUN.get(p['name'], 1000)
        for name, kind, data in p['files']:
            if name not in had:
                had.add(name)
                files.append((name, kind, data))
    for surface, like, pictures, own in looks:
        lines.append(' '.join(['look', surface, like] + [x for q in pictures for x in q]))
        if own:
            lines.append('own %d' % own)
        if '/Billboard_' in surface:
            lines.append('behind %d' % BEHIND)
            if suns.get(surface, 1000) != 1000:
                lines.append('sun %d' % suns[surface])
    names = {p['name'] for p in plants}
    lines += [' '.join(map(str, ('wear',) + w)) for w in WEAR if w[1] in names]
    assert len({n.lower() for n in had}) == len(files), 'two files of one name'
    files.insert(0, ('recipe', 'recipe', ('\n'.join(lines) + '\n').encode('ascii')))
    return struct.pack('>III', 0x504C4E54, 1, len(files)) + b''.join(
        n.encode('ascii') + b'\0' + t.encode('ascii') + b'\0' + struct.pack('>I', len(b)) + b for n, t, b in files)


def put(folder, name, data):
    """a whole new file, moved into its place: a compiler may have the old one open"""
    with open(os.path.join(folder, name + '.new'), 'wb') as f:
        f.write(data)
    for wait in range(40):
        try:
            return os.replace(os.path.join(folder, name + '.new'), os.path.join(folder, name))
        except PermissionError:
            time.sleep(.5)
    raise SystemExit('%s is held open by another program, the new one lies beside it as .new' % name)


def main():
    folder = sys.argv[1]
    to = sys.argv[2] if len(sys.argv) > 2 else os.path.dirname(os.path.abspath(__file__))
    plants = []
    for name in TREES + UNDERGROWTH:
        with open(os.path.join(folder, 'ready', name + '.plant'), 'rb') as f:
            plants.append(pickle.load(f))
    raw = pack(plants)
    made = hashlib.sha256(raw).hexdigest()[:16]
    pressed = gzip.compress(raw, 9, mtime=0)
    put(to, 'plants.pack', pressed)
    put(to, 'plants.h', ('// Written by make_plants.py with plants.pack: the program is built again when the pack changes.\n#pragma once\n'
                         '#define BF_ARRAN_PLANTS_MADE "%s"\n' % made).encode('ascii'))
    print('plants.pack', len(pressed), 'bytes, unpacked', len(raw), made, '|', ', '.join('%s %d' % (p['name'], sum(len(b) for _, _, b in p['files'])) for p in plants))


if __name__ == '__main__':
    main()
