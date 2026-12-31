"""The list that comes with the program of what the game is drawn with (../matched_list.h): the pipelines whose shaders
know their textures, and those of the game's own that are drawn with as they are. Put together from the lists that runs
of the game left: with BF_RENDER_MATCH_USED=<folder> one for each place of a run, <place>-<process>.matched, the place
being "menu", "loading-<level's folder>" (from a join or the end of a round to the deploy screen; without the folder
as long as nobody knows it) or the level's folder.

  python -I port/renderer/shaders/setup/matched_lists.py join [--keep-menu] <out> <a run's list, a folder of them, or a
                                                              run's folder, or a storage>...
  python -I port/renderer/shaders/setup/matched_lists.py tell <list or folder>...

`join` writes every record once: what the menu is drawn with, then the levels' first pictures, then the rest, of each
kind what most places need first. A record is marked with its places: the menu, the maps, and the maps whose first
pictures need it. The order that the pipelines are made in comes from these marks (MatchedPipelines::open), and a join
waits for the first pictures' alone. The same runs give the same file. A record
holds hashes of shaders, render state and formats, and nothing of the game itself. The program checks each record's own
hash when it reads them. One card and one MSAA setting are enough: the program brings the records to those it runs with
(ForRun in ../stored_pipeline.cpp, AddKnown in ../matched_list.cpp).

A run's folder is one of a test (bf1943.log, and user beside it). Its own list, user/cache/renderer/5841097E.matched, holds
what the program's list lacked, and no marks. The maps are those that its log says it played. So the list grows by what
later runs met, and none of them has to be told. A run of the original program (0.4.8.14) serves too: it leaves no list,
but its storage beside that place has the pipelines that it was drawn with. What all storages of the runs have came with
the program. What one has beyond that goes into the list as it is, unless a run of ours says more of it. Python's module
xxhash is needed for these. A log also names the shaders of each pipeline that came late, and the map it was on: that map
is marked in all records of these shaders, and what the list has not got at all of them is taken from the storages. With
--keep-menu only what the first list marks for the menu is the menu's: a run whose place was not known in time has a
whole match in its list of the menu, and the shader page waits for everything that has this mark.

The program's list is ../data/5841097E.matched. It is made anew when the game is drawn with other pipelines than before:
after a change of the renderer that changes the pipelines' state, or with a new version of the storage. A record that
fits nothing any more is passed over, and what is missing is made as it was before there was a list: after the others.
"""
import functools
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from shader_places import read_storage  # noqa: E402

HEAD = 152  # the pipeline's record and the state (matched_list.cpp: Head)
HEADER = struct.pack('<4sIII', b'BFMP', 2, HEAD, 0)
FLAGS = HEAD - 24       # behind the pipeline's record: the flags, four numbers of the state, the textures
GENERAL = 1 << 31       # of the flags: the record is the pipeline itself
MENU = 1 << 30          # the menu is drawn with it. This, the maps and FIRST are not part of the record's hash
MAPS = {'wake': 1 << 26, 'guadal': 1 << 27, 'iwo': 1 << 28, 'coral': 1 << 29, 'tutorial': 1 << 25}  # matched_list.h: MapBit
FIRST = {name: 1 << (4 + bit) for bit, name in enumerate(MAPS)}  # and a map's first pictures
LARGE = 1 << 9          # nor this: the draws had numbers that are not small (matched_list.h: MatchedPipeline::large)
DRAWN_LARGER = 1 << 29  # of a texture's facts (matched.h: kDrawnLarger)
OF_LARGER = 1 << 10     # nor this: a run that draws larger than on the console was drawn with it (... of_larger)
PLACES = MENU | sum(MAPS.values()) | sum(FIRST.values()) | LARGE | OF_LARGER
SAMPLES = 59            # of the pipeline's record: records that differ in it alone are the same draw
OWN = os.path.join('user', 'cache', 'renderer', '5841097E.matched')
STORAGE = OWN.replace('.matched', '.pipelines')


def records(path):
    with open(path, 'rb') as file:
        data = file.read()
    if data[:len(HEADER)] != HEADER:
        raise SystemExit('%s: not a list of this version' % path)
    out, at = [], len(HEADER)
    while at < len(data):
        textures = struct.unpack_from('<I', data, at + HEAD - 4)[0] if at + HEAD <= len(data) else 0
        end = at + HEAD + 4 * bin(textures).count('1') + 8
        if end > len(data):
            raise SystemExit('%s: cut short at byte %d' % (path, at))
        out.append(data[at:end])
        at = end
    return out


def flags(record):
    return struct.unpack_from('<I', record, FLAGS)[0]


def marked(record, places):
    """The record with these bits of PLACES and no others."""
    return record[:FLAGS] + struct.pack('<I', flags(record) & ~PLACES | places) + record[FLAGS + 4:]


def maps_in(place):
    """The level of the tutorial is "wake_island_tutorial"."""
    return ['tutorial'] if 'tutorial' in place else [name for name in MAPS if name in place]


def bits_of(place, maps):
    """The marks of a place. `maps`: those that its run played, for a load that does not say."""
    if place == 'menu':
        return MENU
    names = maps_in(place) or ([*maps] if place == 'loading' and len(maps) == 1 else [])
    return sum(MAPS[name] | (FIRST[name] if place.startswith('loading') else 0) for name in names)


def tell(name, found):
    each, general = {}, 0
    for record in found:
        if flags(record) & GENERAL:
            general += 1
        else:
            each[record[:FLAGS]] = each.get(record[:FLAGS], 0) + 1
    marks = [flags(record) for record in found]
    print('%s: %d shaders that know their textures, of %d pipelines, at most %d of one; %d pipelines as they are; %d for '
          'the menu%s' % (
              name, len(found) - general, len(each), max(each.values(), default=0), general,
              sum(1 for f in marks if f & MENU),
              ''.join(', %d for %s and %d of them for its first pictures' % (
                  sum(1 for f in marks if f & MAPS[at]), at, sum(1 for f in marks if f & FIRST[at])) for at in MAPS)))


SAID = re.compile(rb'loadTexture \(0,Levels/([^/\n]+)/UI/Load_Image|BF scene: now (?:playing|deploy screen) \(([^)\n]*)\)|'
                  rb'slow pipeline in play: [^(\n]*\(VS ([0-9A-F]{16}), PS ([0-9A-F]{16})\)')


@functools.lru_cache(None)
def log_of(run):
    """Of a test's run, by its log: the maps it played, and the shaders of the pipelines that came late -> the maps.
    The picture of the loading screen says which one. The scene's own line goes by the names of the flags, and those of Iwo
    Jima do not say it: it then has the map of the server's list, in most runs Wake Island."""
    with open(os.path.join(run, 'bf1943.log'), 'rb') as file:
        text = file.read().replace(b'\0', b'')
    played, late, here, level = set(), {}, [], []
    for loads, place, vertex, pixel in SAID.findall(text):
        if loads:
            here = level = maps_in(loads.decode('utf-8', 'replace').lower())
        elif place:
            here = level or maps_in(place.decode('utf-8', 'replace').lower())
            played.update(here)
        else:
            late.setdefault((int(vertex, 16), int(pixel, 16)), set()).update(here)
    return played, late


def played_by(run):
    return log_of(run)[0]


def shaders_of(record):
    return struct.unpack_from('<Q', record, 0)[0], struct.unpack_from('<Q', record, 16)[0]


def is_run(name):
    return os.path.isfile(os.path.join(name, 'bf1943.log'))


def draw_of(record):
    """What two records of the same draw have in common, whatever the MSAA setting of their runs was."""
    return record[:SAMPLES] + b'\1' + record[SAMPLES + 1:HEAD - 24]


def as_they_are(names, late):
    """The pipelines that runs met and the program did not come with, and those it did that came late all the same:
    record -> the marks of the maps, and whether it came with the program."""
    met = {}
    for name in names:
        path = name if name.endswith('.pipelines') else os.path.join(name, STORAGE) if is_run(name) else ''
        if os.path.isfile(path):
            met[name] = set(read_storage(path)[1])
    if len(met) < 2:
        return {}
    import xxhash
    came, out = set.intersection(*met.values()), {}
    for name, pipelines in met.items():
        maps = sum(MAPS[each] for each in played_by(name)) if is_run(name) else 0
        for pipeline in pipelines:
            if pipeline in came and shaders_of(pipeline) not in late:
                continue
            head = pipeline + struct.pack('<I', GENERAL) + bytes(20)
            record = head + struct.pack('<Q', xxhash.xxh3_64_intdigest(head))
            out[record] = out.get(record, (0, True))[0] | (0 if pipeline in came else maps), pipeline in came
    return out


def lists(names):
    for name in names:
        if is_run(name):
            if os.path.isfile(os.path.join(name, OWN)):
                yield os.path.join(name, OWN)
        elif name.endswith('.pipelines'):
            continue
        elif os.path.isdir(name):
            yield from (os.path.join(name, each) for each in sorted(os.listdir(name)) if each.endswith('.matched'))
        else:
            yield name


def place_and_run(path):
    name = os.path.basename(path)
    return name.rsplit('-', 1) if '-' in name else (path, '')


def fold_scales(marks):
    """The records that differ only in which textures were drawn larger than on the console get each other's places, and one
    that no start needs goes, as the program does it for itself (KeepForScale): a start in the console's size takes them as
    one, and a larger start leaves out what is there with more such textures. How many went."""
    alike = {}
    for plain in marks:
        facts = struct.unpack('<%dI' % ((len(plain) - HEAD - 8) // 4), plain[HEAD:-8])
        larger = sum(1 << i for i, fact in enumerate(facts) if fact & DRAWN_LARGER)
        alike.setdefault((plain[:HEAD], tuple(fact & ~DRAWN_LARGER for fact in facts)), []).append((larger, plain))
    before = len(marks)
    for several in alike.values():
        every = 0
        for _, plain in several:
            every |= marks[plain] & ~OF_LARGER
        for _, plain in several:
            marks[plain] |= every
        for larger, plain in several:
            if not marks[plain] & OF_LARGER and any(other != larger and not larger & ~other for other, _ in several):
                del marks[plain]
    return before - len(marks)


def join(out, names, keep_menu):
    places = {}  # record without its marks: the places that are drawn with it
    marks = {}   # and the bits of these
    paths = list(lists(names))
    played = {}  # of each run: the maps
    for path in paths:
        place, run = place_and_run(path)
        played.setdefault(run, set()).update(maps_in(place) if run else ())
    for path in paths:
        place, run = place_and_run(path)
        for record in records(path):
            plain, draws = marked(record, 0), flags(record) & (LARGE | OF_LARGER)
            own = flags(record) & PLACES & ~(LARGE | OF_LARGER)
            if path.endswith(OWN):
                run = path[:-len(OWN)]
                own = sum(MAPS[name] for name in played_by(run)) if is_run(run) else 0
            elif not own:
                own = bits_of(place, played[run])
            if keep_menu and path != paths[0]:
                own &= ~MENU
            marks[plain] = marks.get(plain, 0) | own | draws
            places.setdefault(plain, set()).add('menu' if own & MENU else place)
    late = {}
    for name in filter(is_run, names):
        for pair, maps in log_of(name)[1].items():
            late.setdefault(pair, set()).update(maps)
    drawn, pairs = {draw_of(plain) for plain in marks}, {shaders_of(plain) for plain in marks}
    for plain, (maps, came) in as_they_are(names, late).items():
        if draw_of(plain) not in drawn and not (came and shaders_of(plain) in pairs):
            marks[plain] = maps
            places[plain] = {'a storage'}
    for plain in marks:
        marks[plain] |= sum(MAPS[name] for name in late.get(shaders_of(plain), ()))
    # What was drawn with MSAA in one run and without in another needs the same marks: the program brings both to its own.
    same = {}
    for plain in marks:
        same.setdefault((draw_of(plain), plain[HEAD - 24:-8]), []).append(plain)
    for several in same.values():
        every = 0
        for plain in several:
            every |= marks[plain]
        for plain in several:
            marks[plain] = every
    dropped = fold_scales(marks)
    places = {plain: places[plain] for plain in marks}
    first = sum(FIRST.values())
    order = sorted(places, key=lambda record: (not marks[record] & MENU, not marks[record] & first, -len(places[record]),
                                               record))
    every = [marked(record, marks[record]) for record in order]
    with open(out, 'wb') as file:
        file.write(HEADER + b''.join(every))
    tell(out, every)
    pairs = {shaders_of(plain) for plain in marks}
    print('  %d records, %d draws of their own; %d of the %d pairs of shaders that came late in a run are in it; %d left out '
          'that are there with more textures drawn larger' % (len(every), len(same), len(pairs & set(late)), len(late), dropped))


def main():
    arguments = sys.argv[1:]
    keep_menu = '--keep-menu' in arguments
    arguments = [one for one in arguments if one != '--keep-menu']
    if len(arguments) < 2 or arguments[0] not in ('join', 'tell') or (arguments[0] == 'join' and len(arguments) < 3):
        raise SystemExit(__doc__)
    if arguments[0] == 'join':
        join(arguments[1], arguments[2:], keep_menu)
    else:
        for path in lists(arguments[1:]):
            tell(path, records(path))


if __name__ == '__main__':
    main()
