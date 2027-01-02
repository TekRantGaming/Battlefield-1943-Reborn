"""What drives on the Isle of Arran, packed for the program (docs/r2d/sides.md): the Panzer IV, the Kuebelwagen, and what the Sherman
and the Willys need to be British.

    python make_land.py FOLDER      -> land.pack and land.h beside it, whose text changes with the pack, so the program is built again

FOLDER holds our maker's finished files (local/r2d/factions/work/land/made/cooked, written by cook.py there). The two German vehicles
are our own models and pictures, in the game's own form: nothing of the game is in them. The British ones are painted by the program
from the player's own pictures; here are only our numbers for it.

    panzer/lod0 to lod3, kubel/lod0 to lod3    MeshData, a distance each
    panzer/sizes, kubel/sizes                  u32 distances, each: 6 floats box, u32 bytes, u32 pieces, 6 floats box of every piece
    panzer/colour, normal, kubel/colour, normal     XenonTexture
    sherman/patches, willys/patches            a Map with 1 number: how much of the dark brown lies there
    sherman/sign, willys/sign                  u16 x, u16 y, a Map with 4 numbers: the sign that is painted there
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pack

NAMES = [v + '/' + n for v in ('panzer', 'kubel') for n in ('lod0', 'lod1', 'lod2', 'lod3', 'sizes', 'colour', 'normal')] + [v + '/' + n for v in ('sherman', 'willys') for n in ('patches', 'sign')]
PIECES = {'panzer': 29, 'kubel': 11}

if __name__ == '__main__':
    files = {}
    for name in NAMES:
        with open(os.path.join(sys.argv[1], name.replace('/', '-')), 'rb') as f: files[name] = f.read()
    for name, pieces in PIECES.items():
        assert len(files[name + '/sizes']) == 4 + 4 * (32 + 24 * pieces), name + ' has another count of pieces'
        for k in range(4):
            model = files['%s/lod%d' % (name, k)]
            size = struct.unpack_from('>I', files[name + '/sizes'], 4 + k * (32 + 24 * pieces) + 24)[0]
            assert model[:4] == b'\0\0\0\2' and b'lod%d|' % k in model[:40] and size < len(model), name + ' is not as the program wants it'
    pack.write('land', files)
