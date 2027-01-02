"""The packs of the two sides on the Isle of Arran (docs/r2d/sides.md): what is ours, by name. Read by include/bf/reborn/game/sides_files.h.

    import pack
    pack.write('guns', {'mp40/lod0': bytes, ...})      -> guns.pack, and guns.h with its sum, so that the program is compiled again
    pack.colours(array)                                -> bytes of a Map (h x w x channels, 0 to 255) for sides_picture.h

Nothing of the game goes into a pack: no picture, no model, and nothing that holds one.
"""
import gzip, hashlib, os, struct
HERE = os.path.dirname(os.path.abspath(__file__))


def write(part, files):
    raw = b'SIDE' + struct.pack('>I', len(files))
    for name in sorted(files):
        raw += name.encode('ascii') + b'\0' + struct.pack('>I', len(files[name])) + bytes(files[name])
    made = hashlib.sha256(raw).hexdigest()[:16]
    packed = gzip.compress(raw, 9, mtime=0)
    packed = packed[:9] + b'\xff' + packed[10:]       # the byte that says on which system it was packed
    with open(os.path.join(HERE, part + '.pack'), 'wb') as f: f.write(packed)
    with open(os.path.join(HERE, part + '.h'), 'w', encoding='ascii', newline='\n') as f:
        f.write('// Made by make_%s.py beside it: the sum of %s.pack.\n#pragma once\n#define BF_SIDES_%s_MADE "%s"\n' % (part, part, part.upper(), made))
    print('%s.pack: %d files, %.2f MB, packed %.2f MB, %s' % (part, len(files), len(raw) / 1e6, len(packed) / 1e6, made))
    return made


def read(part):
    with open(os.path.join(HERE, part + '.pack'), 'rb') as f: raw = gzip.decompress(f.read())
    at, out = 8, {}
    for _ in range(struct.unpack_from('>I', raw, 4)[0]):
        end = raw.index(b'\0', at); size = struct.unpack_from('>I', raw, end + 1)[0]
        out[raw[at:end].decode()] = raw[end + 5:end + 5 + size]; at = end + 5 + size
    return out


def colours(a):
    h, w, c = a.shape
    return struct.pack('>HHBB', w, h, c, 0) + a.astype('uint8').tobytes()
