"""Compare the kernel state of ReXGlue and ours after the main thread is prepared (task T-0165).

  python -I port/loader/start/tests/compare_dumps.py REX_DUMP OUR_DUMP

The files come from rex/start_dump_rex.cpp and start_tests --dump (dump.h). Every region must be in both, with
the same size and the same bytes, with these rules, each written in docs/loader-start.md:

- A region's address may differ. A 4 byte word that differs is still equal when both words are addresses at the
  same offset of the same region (or range) of their own file. Such words are counted and listed by region.
- The regions of the heaps over the ranges of dump.h must be the same list.
- The documented differences are skipped: the create time of a thread block (+0x130 of the object, 8 bytes, the
  clock), the host address of the context in a processor control region (+0x38, 8 bytes, a host pointer) and the
  uptime word of KeTimeStampBundle (+16 of var_00AD).

It prints each difference and a line for each region, and ends with the count. Exit 1 on any difference.
"""
import sys

OBJECT_HEADER = 0x18
SKIPS = {
    # region prefix: [(offset, size, why)]
    'object_': [(OBJECT_HEADER + 0x130, 8, 'create time (the clock)')],
    'pcr_': [(0x38, 8, 'host address of the context')],
    'var_00AD': [(16, 4, 'uptime in ms')],
}


def read(path):
    regions, ranges = {}, {}
    heaps = []
    with open(path, encoding='utf-8') as inp:
        for line in inp:
            part = line.split()
            if not part:
                continue
            if part[0] == 'region':
                regions[part[1]] = (int(part[2], 16), int(part[3], 16), bytes.fromhex(part[4]) if len(part) > 4
                                    else b'')
            elif part[0] == 'range':
                ranges[part[1]] = (int(part[2], 16), int(part[3], 16))
            elif part[0] == 'heap':
                heaps.append(' '.join(part[1:]))
    return regions, ranges, heaps


def symbol(address, regions, ranges):
    for name, (start, size, _) in regions.items():
        if start <= address < start + size:
            return name, address - start
    for name, (start, size) in ranges.items():
        if start <= address < start + size:
            return name, address - start
    return None


def skipped(name, offset):
    for prefix, rules in SKIPS.items():
        if name.startswith(prefix):
            for start, size, why in rules:
                if start <= offset < start + size:
                    return why
    return None


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    rex_regions, rex_ranges, rex_heaps = read(sys.argv[1])
    our_regions, our_ranges, our_heaps = read(sys.argv[2])
    differences = 0
    for name in sorted(set(rex_regions) | set(our_regions)):
        if name not in rex_regions or name not in our_regions:
            print('DIFF %s: only in %s' % (name, 'ReXGlue' if name in rex_regions else 'ours'))
            differences += 1
            continue
        ra, rsize, rb = rex_regions[name]
        oa, osize, ob = our_regions[name]
        if rsize != osize:
            print('DIFF %s: size %X against %X' % (name, rsize, osize))
            differences += 1
            continue
        pointers, skips, diffs = 0, set(), 0
        offset = 0
        while offset < rsize:
            if rb[offset] == ob[offset]:
                offset += 1
                continue
            why = skipped(name, offset)
            if why:
                skips.add(why)
                offset += 1
                continue
            word = offset & ~3
            if word + 4 <= rsize and not skipped(name, word):
                rv = int.from_bytes(rb[word:word + 4], 'big')
                ov = int.from_bytes(ob[word:word + 4], 'big')
                rs = symbol(rv, rex_regions, rex_ranges)
                os_ = symbol(ov, our_regions, our_ranges)
                if rs and rs == os_:
                    pointers += 1
                    offset = word + 4
                    continue
                print('DIFF %s+%X: %08X against %08X (%s, %s)' % (name, word, rv, ov, rs, os_))
            else:
                print('DIFF %s+%X: byte %02X against %02X' % (name, offset, rb[offset], ob[offset]))
            diffs += 1
            offset = word + 4
        differences += diffs
        note = ''
        if ra != oa:
            note += ' at %08X against %08X' % (ra, oa)
        if pointers:
            note += ', %d addresses of the same place' % pointers
        if skips:
            note += ', skipped: %s' % '; '.join(sorted(skips))
        print('%s %s: %X bytes%s' % ('same' if not diffs else 'DIFF', name, rsize, note))
    for name in sorted(set(rex_ranges) | set(our_ranges)):
        if rex_ranges.get(name, (None, None))[1] != our_ranges.get(name, (None, None))[1]:
            print('DIFF range %s: %s against %s' % (name, rex_ranges.get(name), our_ranges.get(name)))
            differences += 1
    # The heaps' regions over the ranges of dump.h: base, allocation base and protection, sizes, state, protection.
    if rex_heaps != our_heaps:
        for i in range(max(len(rex_heaps), len(our_heaps))):
            a = rex_heaps[i] if i < len(rex_heaps) else '(none)'
            b = our_heaps[i] if i < len(our_heaps) else '(none)'
            if a != b:
                print('DIFF heap region %d: %s against %s' % (i, a, b))
                differences += 1
    else:
        print('same heap regions: %d' % len(rex_heaps))
    print('%d regions, %d differences' % (len(rex_regions), differences))
    return 1 if differences else 0


if __name__ == '__main__':
    sys.exit(main())
