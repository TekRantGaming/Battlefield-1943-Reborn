"""The notes for the box "What's new", which the menu shows once after an update, and for the list of all versions.

Reborn's CHANGELOG.md goes into the program as it is. For a release with a number of our own (BF_VERSION, reborn_build.py)
the notes in port/reborn/whats-new.md go in front of it, but only when that file has a heading for this very number. So a
build for the work, or one without notes, has Reborn's text alone, and the box stays shut after its update.
scripts/r2d/check_release.py refuses a release whose program has no notes for its number.

The form is that of Reborn's file, which its src/changelog.cpp reads: a heading, then paragraphs, bold lines as headings
of parts, and bullets. The heading is checked closely here, because a wrong one would show a player a wrong day or nothing.
"""
import os
import re

OURS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'whats-new.md')
MONTHS = 'January|February|March|April|May|June|July|August|September|October|November|December'
HEADING = r'## (%s) \(([1-9]|[12]\d|3[01]) (?:%s) 20\d\d\): (\S[^\n]*)'
ANY = r'\d+(?:\.\d+){2,3}'


def number(version):
    parts = [int(part) for part in version.split('.')]
    return parts + [0] * (4 - len(parts))


def entries(text):
    """Each version's notes in a text: (number, the notes with their heading). Stops at a heading that is not in order."""
    out = []
    for part in re.split(r'^(?=## )', text.replace('\r\n', '\n'), flags=re.M)[1:]:
        heading, _, body = part.partition('\n')
        found = re.fullmatch(HEADING % (ANY, MONTHS), heading)
        if not found:
            raise SystemExit('whats-new.md: "%s" is not a heading like "## 1.2.3.4 (5 January 2027): what it is about"' % heading)
        if not body.strip():
            raise SystemExit('whats-new.md: %s has no notes' % found.group(1))
        out.append((found.group(1), heading + '\n' + body.rstrip('\n') + '\n\n'))
    return out


def together(ours, reborns, version):
    """What goes into the program: Reborn's text, with ours in front when ours has notes for this version."""
    if not re.search(r'^## v?%s\b(?!\.\d)' % re.escape(version), ours, re.M):
        return reborns
    mine = entries(ours)
    numbers = [number(v) for v, _ in mine]
    if any(a <= b for a, b in zip(numbers, numbers[1:])):
        raise SystemExit('whats-new.md: the newest version comes first, and each one once')
    first = re.search(r'^## v?(%s)' % ANY, reborns, re.M)
    if not first or numbers[-1] <= number(first.group(1)):
        raise SystemExit("whats-new.md: %s is not above Reborn's own newest notes" % mine[-1][0])
    text = ''.join(notes for v, notes in mine if number(v) <= number(version))
    return reborns[:first.start()] + text + reborns[first.start():]


def in_program(data, version):
    """Whether a finished program holds notes for this version: their heading, in the text that the build put in."""
    return re.search((r'\n' + HEADING % (re.escape(version), MONTHS) + r'\n').encode(), data) is not None
