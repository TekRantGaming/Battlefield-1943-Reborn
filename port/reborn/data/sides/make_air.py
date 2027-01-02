"""What flies and floats on the Isle of Arran, packed for the program (docs/r2d/sides.md): the Spitfire, the Bf 109, what the two
carriers need to be HMS Illustrious and Graf Zeppelin, and the landing boats' signs.

    python make_air.py FOLDER      -> air.pack and air.h beside it, whose text changes with the pack, so the program is built again

FOLDER holds our maker's finished files (local/r2d/factions/work/air/made/pack, written by cook.py there). All of it is our own work,
in the game's own form: nothing of the game is in it. What is the game's, the ships' models, is read and given new places in our
pictures by the program.

    spit/lod0 to lod3, bf/lod0 to lod3      MeshData, a distance each
    spit/sizes, bf/sizes                    each distance: 6 floats box, u32 bytes, u32 pieces, 6 floats box of every piece
    spit/colour, normal, bf/colour, normal  XenonTexture
    ship/gb, ship/de                        XenonTexture: the colours of a carrier, 1024 x 1024 (the places: sides_air.h)
    tower/lod0 to lod2, ensign              u32 corners, 36 bytes each as the carriers have them, then the faces, 3 x u16
    boat/jack, boat/cross                   u16 width, u16 height, u8 4, u8 0, then the points: what the landing boats carry
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pack

NAMES = [v + '/' + n for v in ('spit', 'bf') for n in ('lod0', 'lod1', 'lod2', 'lod3', 'sizes', 'colour', 'normal')]
NAMES += ['ship/gb', 'ship/de', 'tower/lod0', 'tower/lod1', 'tower/lod2', 'ensign', 'boat/jack', 'boat/cross']

if __name__ == '__main__':
    files = {}
    for name in NAMES:
        with open(os.path.join(sys.argv[1], name.replace('/', '-')), 'rb') as f: files[name] = f.read()
    pack.write('air', files)
