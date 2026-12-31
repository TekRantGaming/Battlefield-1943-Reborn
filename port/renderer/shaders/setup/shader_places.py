"""Where the shaders that runs of the game met lie in the player's own game files, for those that Reborn's list lacks.

  python -I port/renderer/shaders/setup/shader_places.py <game folder> <out> [--have <list>]... <a run's storage, or a folder>...

At a first start Reborn takes the code of each shader that it knows out of the player's files (bf/src/shader_prep.cpp), by
bf/data/shaders/bf1943-shaders.list: the shader's hash, the archive, the entry in it and the offset. A shader that this
list lacks is met in play: its translation and its pipeline are made while a draw waits for them. This writes the lines for
such shaders, in the same form, for ../data/5841097E.list. port/app/build/program_folder.py puts them behind Reborn's.

The runs' storages are <user>/cache/renderer/5841097E.pipelines. They hold the code of the shaders as the game's memory had
it, so they stay out of the repository. What is written here holds hashes and places, and nothing of the game itself.
`--drawn`: the list of pipelines that comes with the program (../data/5841097E.matched). Its records name their shaders by hash
alone, and a run that still has their code may be long gone. So these are looked for by hash: every shader of the files is
taken, a vertex shader once with each way that Direct3D wrote into the shaders of the lists (their <word>:<xor>).
`--have`: a list whose shaders are known (Reborn's own, and the one that is made anew when its lines shall stay).

The game's Direct3D writes the places of the vertices into a vertex shader when it is bound. Such words are given by what is
to be changed in them (<word>:<xor>). A shader that is found nowhere is told and left out: it was written by a build of ours
or of Reborn, or its place is in the program itself.
"""
import argparse
import os
import re
import struct
import sys
import zlib

KNOWN_ENDS = ('.fbrb',)
WITHOUT_SHADERS = ('/vo/', 'sounds-', 'logomusic', '/ui/')


def read_storage(path):
    """What a storage holds (../storage_reader.h): the shaders, (type, hash) -> their code, and the pipelines' records."""
    with open(path, 'rb') as file:
        data = file.read()
    shaders, pipelines, at = {}, [], 16
    while at < len(data):
        tag = data[at]
        at += 1
        if tag == ord('S'):
            if at + 13 > len(data):
                break
            words, name = struct.unpack_from('<IQ', data, at + 1)
            if at + 13 + words * 4 > len(data):
                break
            shaders[(data[at], name)] = data[at + 13:at + 13 + words * 4]
            at += 13 + words * 4
        elif tag == ord('T'):
            at += 17
        elif tag == ord('P') and at + 128 <= len(data):
            pipelines.append(data[at:at + 128])
            at += 128
        else:
            break
    return shaders, pipelines


def storages(names):
    for name in names:
        if os.path.isdir(name):
            for folder, _, files in os.walk(name):
                yield from (os.path.join(folder, each) for each in sorted(files) if each.endswith('.pipelines'))
        else:
            yield name


def known(path):
    with open(path, encoding='utf-8') as file:
        rows = [line.split() for line in file if line.strip() and not line.startswith('#')]
    return {(int(row[1] == 'p'), int(row[0], 16)) for row in rows}


def unpack(data):
    return zlib.decompressobj(31).decompress(data)


def entries(path):
    """The entries of a Frostbite 1 archive with a name: (name, bytes)."""
    with open(path, 'rb') as file:
        data = file.read()
    if data[:4] != b'FbRB':
        return
    size, = struct.unpack_from('>I', data, 4)
    head = unpack(data[8:8 + size])
    strings, = struct.unpack_from('>I', head, 4)
    table, rest = head[8:8 + strings], head[8 + strings:]
    raw = data[8 + size:]
    if raw[:2] == b'\x1f\x8b':
        raw = unpack(raw)
    for i in range(struct.unpack_from('>I', rest)[0]):
        name, _, at, length = struct.unpack_from('>4I', rest, 4 + i * 24)
        yield table[name:table.index(b'\0', name)].decode('latin-1'), raw[at:at + length]


def patched(code, data):
    """The places in `data` where this vertex shader stands but for the words that Direct3D writes: (offset, words). Its
    longest piece without a word of zeros is looked for, and then the whole is compared."""
    words = len(code) // 4
    best = (0, 0)
    for size in (12, 8, 6):
        for at in range(words - size, -1, -1):
            piece = code[at * 4:(at + size) * 4]
            if len({piece[i:i + 4] for i in range(0, len(piece), 4)}) == size:
                best = (at, size)
                break
        if best[1]:
            break
    if not best[1]:
        return
    piece, at = code[best[0] * 4:(best[0] + best[1]) * 4], -1
    while (at := data.find(piece, at + 1)) >= 0:
        start = at - best[0] * 4
        if start < 0 or start + len(code) > len(data):
            continue
        other = data[start:start + len(code)]
        changed = [(i, struct.unpack_from('<I', code, i * 4)[0] ^ struct.unpack_from('<I', other, i * 4)[0])
                   for i in range(words) if code[i * 4:i * 4 + 4] != other[i * 4:i * 4 + 4]]
        if len(changed) <= max(2, words // 8):
            yield start, changed


def drawn(path):
    """The shaders that the records of a list of pipelines name: (type, hash). None and all ones: no shader of the game."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from matched_lists import records, shaders_of
    pairs = [shaders_of(record) for record in records(path)]
    return {(kind, name) for pair in pairs for kind, name in enumerate(pair) if name not in (0, (1 << 64) - 1)}


def ways(lists):
    """How Direct3D wrote into the vertex shaders of the lists: ((word from the first fetch on, xor), ...)."""
    out = set()
    for path in lists:
        with open(path, encoding='utf-8') as file:
            for row in (line.split() for line in file if not line.startswith('#')):
                changed = [(int(word), int(xor, 16)) for word, xor in (each.split(':') for each in row[7:])]
                if changed:
                    first = changed[0][0] // 3 * 3
                    out.add(tuple((word - first, xor) for word, xor in changed))
    return sorted(out)


def codes(data):
    """The code of every shader in `data`: (type, offset, code). A shader's constants stand before its code, so each step of
    16 bytes is given."""
    for magic in re.finditer(rb'\x10\x2a\x11([\x00\x01])', data):
        at = magic.start()
        if at + 12 > len(data):
            continue
        head, size = struct.unpack_from('>2I', data, at + 4)
        if 24 <= head < 65536 and 12 < size < 65536 and at + head + size <= len(data):
            for skip in range(0, min(size - 12, 1025), 16):
                yield magic[1] == b'\0', at + head + skip, data[at + head + skip:at + head + size]


def by_hash(files, wanted, written):
    """The wanted shaders, key -> (place, code as it lies there, changed words)."""
    import xxhash
    found, seen = {}, set()
    for name, entry, data in files:
        for kind, at, code in codes(data):
            if (kind, code) in seen or len(found) == len(wanted):
                continue
            seen.add((kind, code))
            place = 'fbrb %s %s %d' % (name, entry.replace(' ', '%20'), at)
            if kind:
                key = (1, xxhash.xxh3_64_intdigest(code))
                if key in wanted and key not in found:
                    found[key] = (place, code, [])
                continue
            words = struct.unpack('<%dI' % (len(code) // 4), code)
            for first in range(0, min(len(words) - 3, 180), 3):
                if code[first * 4 + 3] & 31:  # no fetch: its opcode is not 0
                    continue
                for way in written:
                    if first + way[-1][0] >= len(words):
                        continue
                    other = list(words)
                    for word, xor in way:
                        other[first + word] ^= xor
                    key = (0, xxhash.xxh3_64_intdigest(struct.pack('<%dI' % len(other), *other)))
                    if key in wanted and key not in found:
                        found[key] = (place, code, [(first + word, xor) for word, xor in way])
    return found


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('game')
    ap.add_argument('out')
    ap.add_argument('storages', nargs='*')
    ap.add_argument('--drawn', default='')
    ap.add_argument('--have', action='append', default=[])
    args = ap.parse_args()
    have = set().union(*(known(path) for path in args.have)) if args.have else set()
    wanted = {}
    for path in storages(args.storages):
        wanted.update((key, code) for key, code in read_storage(path)[0].items() if key not in have)
    print('%d shaders that the lists lack' % len(wanted))
    found = {}
    archives = []
    for folder, _, files in os.walk(os.path.join(args.game, 'dist', 'xenon'), followlinks=True):
        archives += [os.path.join(folder, name) for name in sorted(files) if name.endswith(KNOWN_ENDS)]
    for path in sorted(archives):
        name = os.path.relpath(path, args.game).replace(os.sep, '/')
        if any(part in name for part in WITHOUT_SHADERS) or len(found) == len(wanted):
            continue
        for entry, data in entries(path):
            for key, code in wanted.items():
                if key in found and not found[key][2]:
                    continue
                at = data.find(code) if len(data) >= len(code) else -1
                places = [(at, [])] if at >= 0 else patched(code, data) if not key[0] else ()
                for at, changed in places:
                    if key not in found or len(changed) < len(found[key][2]):
                        found[key] = ('fbrb %s %s %d' % (name, entry.replace(' ', '%20'), at), len(code) // 4, changed)
    if args.drawn:
        named = drawn(args.drawn) - have - set(found)
        files = ((os.path.relpath(path, args.game).replace(os.sep, '/'), entry, data) for path in sorted(archives)
                 if not any(part in path.replace(os.sep, '/') for part in WITHOUT_SHADERS) for entry, data in entries(path))
        more = by_hash(files, named, ways(args.have)) if named else {}
        print('%d shaders of the pipelines that the lists lack, %d of them found by hash' % (len(named), len(more)))
        found.update((key, (place, len(code) // 4, changed)) for key, (place, code, changed) in more.items())
        for key in sorted(named - set(more)):
            print('  nowhere: %016x %s' % (key[1], 'p' if key[0] else 'v'))
    rows = ['%016x %s %d %s%s' % (key[1], 'p' if key[0] else 'v', words, place,
                                  ''.join(' %d:%08x' % change for change in changed))
            for key, (place, words, changed) in sorted(found.items(), key=lambda one: one[0][1])]
    with open(args.out, 'w', encoding='utf-8', newline='\n') as file:
        file.write('# Shaders that Reborn\'s list lacks, by place in the player\'s files (setup/shader_places.py): hash type '
                   'words source [word:xor ...]\n' + ''.join(row + '\n' for row in rows))
    print('%d of them found, %d with words that Direct3D writes' % (len(rows), sum(1 for f in found.values() if f[2])))
    for key in sorted(set(wanted) - set(found)):
        print('  nowhere: %016x %s, %d words' % (key[1], 'p' if key[0] else 'v', len(wanted[key]) // 4))
    return 0


if __name__ == '__main__':
    sys.exit(main())
