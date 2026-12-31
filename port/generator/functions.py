"""The game's program as the generator sees it.

A Program holds the words of the game's image, its functions, and what the text of a function depends on: the pieces of
code that its entry really reaches, its tables of jumps, and which functions never come back to their caller.

The functions with their sizes and names stand in functions.csv of this repository. What that list does not say stands in
facts.txt, with a word on each kind.
"""
import array
import bisect
import csv
import functools
import os
import sys
from collections import namedtuple

import ppc
from translate import HELPER, OWN, SHARES

HERE = os.path.dirname(os.path.abspath(__file__))
START = 0x82000000  # where the image stands in the console's memory
FAR_BACK = 64       # instructions that the search for a table goes back
MOST_JUMPS = 512    # in a table whose size no comparison tells

Table = namedtuple('Table', 'register targets')


class Function:
    __slots__ = ('base', 'end', 'name', 'mode', 'blocks', 'tables', 'runs_into')

    def __init__(self, base, name, mode):
        self.base, self.name, self.mode = base, name, mode
        self.blocks = None     # [(start, end)] of the code that its entry reaches
        self.end = None        # of the last of them
        self.tables = {}       # the address of a `bctr` -> its Table
        self.runs_into = set()  # other functions that its code runs into, without a branch

    def holds(self, at):
        return any(start <= at < end for start, end in self.blocks)


class Program:
    def __init__(self, data, listed, facts=os.path.join(HERE, 'facts.txt')):
        self.words = array.array('I', data[:len(data) & ~3])
        if sys.byteorder == 'little':
            self.words.byteswap()
        self.data = data
        facts = read_facts(facts)
        self.code_start, self.code_end = facts['code']
        (self.setjmp,), (self.longjmp,) = facts['setjmp'], facts['longjmp']
        self.hardware = {at: name for name in ('GPU', 'APU', 'MM') for at in facts[name]}
        shares = set(facts['shares'])
        self.imports, self.functions = {}, {}
        with open(listed, encoding='utf-8') as file:
            for row in csv.DictReader(file):
                at, name = int(row['address'], 16), row['name']
                if row['system'] == 'imports':
                    self.imports[at] = name
                elif at not in facts['not']:
                    helper = name.startswith(('__save', '__rest'))
                    self.add(at, name if helper or name == 'xstart' else None,
                             HELPER if helper else SHARES if at in shares else OWN)
        for at in facts['function']:
            self.add(at, None, OWN)
        self.order = sorted(self.functions)
        # Where code that runs on belongs to another function. The helpers are not among them: each is an entry into one
        # long run that ends in one return.
        self.entries = {at for at, f in self.functions.items() if f.mode != HELPER} | set(self.imports)
        for f in self.functions.values():
            self.explore(f)

    def add(self, at, name, mode):
        self.functions[at] = Function(at, name or 'sub_%08X' % at, mode)

    def word(self, at):
        return self.words[at - START >> 2]

    # --- the code of a function ---

    def explore(self, f):
        """Follows the branches and tables from the entry. What nothing reaches is not the function's: tables, code that
        the compiler left behind. The code ends where another function starts, and at the zeros between functions."""
        word, seen, todo = self.word, set(), [f.base]
        while todo:
            at = todo.pop()
            while at not in seen:
                w = word(at)
                if not w:
                    break
                seen.add(at)
                b = ppc.branch(w)
                if b and not b.link:
                    if b.kind == 'to' and self.inside(f, at + b.target, False):
                        todo.append(at + b.target)
                    elif b.kind == 'ctr' and not b.bit:
                        table = self.table(f, at)
                        if table:
                            f.tables[at] = table
                            todo += [target for target in table.targets if self.inside(f, target, False)]
                    if not (b.bit or b.count):
                        break
                at += 4
                if at in self.entries:
                    f.runs_into.add(at)
                    break
        f.blocks = []
        for at in sorted(seen):
            if f.blocks and f.blocks[-1][1] == at:
                f.blocks[-1][1] = at + 4
            else:
                f.blocks.append([at, at + 4])
        f.end = f.blocks[-1][1]

    def inside(self, f, target, call):
        """Whether a branch stays in its function."""
        return not call if target == f.base else target not in self.functions and target not in self.imports

    # --- tables of jumps ---

    def made(self, register, before, first):
        """The last instruction that wrote a register: (address, name, operands)."""
        for at in range(before - 4, first - 4, -4):
            if ppc.branch(self.word(at)) is None and ppc.effects(self.word(at)).gpr_def >> register & 1:
                found = ppc.decode(self.word(at))
                return at, found[0].name, found[1]
        return first, None, None

    def number(self, register, before, first):
        """The number that the instructions put in a register, or None."""
        at, name, o = self.made(register, before, first)
        if name == 'lis':
            return o[1] << 16 & 0xFFFFFFFF
        if name in ('addi', 'ori'):
            low = self.number(o[1], at, first)
            return None if low is None else low + o[2] & 0xFFFFFFFF if name == 'addi' else low | o[2]
        return None

    def table(self, f, at):
        """The table behind a `bctr`: the register that chooses, and the places to go to. None when it is a call through a
        pointer. The entries are addresses, or distances of 8 or 16 bits from a place, some counted in instructions."""
        first = at
        while first > f.base and at - first < 4 * FAR_BACK:
            b = ppc.branch(self.word(first - 4))
            if b and (b.link or not (b.bit or b.count)):
                break
            first -= 4
        x, name, o = self.made_ctr(at, first)
        if name is None:
            return None
        start, shift = 0, 0
        x, name, o = self.made(o[0], x, first)
        if name == 'add':
            numbers = [self.number(r, x, first) for r in o[1:3]]
            if (numbers[0] is None) == (numbers[1] is None):
                return None
            start = numbers[0] if numbers[1] is None else numbers[1]
            x, name, o = self.made(o[1] if numbers[0] is None else o[2], x, first)
            if name == 'rlwinm':
                shift = o[2]
                x, name, o = self.made(o[1], x, first)
        size = {'lwzx': 4, 'lhzx': 2, 'lbzx': 1}.get(name)
        if not size:
            return None
        place = self.number(o[1], x, first)
        if place is None:
            return None
        register = o[2]
        x, name, o = self.made(register, x, first)
        if name == 'rlwinm' and o[3] == 0 and o[4] == 31 - o[2]:
            register = o[1]
        many, limit = self.most(register, at, first), self.code_end
        if many is None:  # no comparison tells: as far as the entries lead into this function
            many, limit = MOST_JUMPS, self.order[bisect.bisect_right(self.order, f.base)]
        targets = []
        for i in range(many):
            entry = place + i * size - START
            target = start + (int.from_bytes(self.data[entry:entry + size], 'big') << shift)
            if target & 3 or not f.base <= target < limit:
                break
            targets.append(target)
        return Table(register, targets) if targets else None

    def made_ctr(self, before, first):
        for at in range(before - 4, first - 4, -4):
            found = ppc.branch(self.word(at)) is None and ppc.decode(self.word(at))
            if found and found[0].name == 'mtctr':
                return at, 'mtctr', found[1]
        return first, None, None

    def most(self, register, before, first):
        """How many places a table has, from the comparison before it."""
        for at in range(before - 4, first - 4, -4):
            found = ppc.branch(self.word(at)) is None and ppc.decode(self.word(at))
            if found:
                name, o = found[0].name, found[1]
                if name in ('cmplwi', 'cmpwi') and o[1] == register:
                    return o[2] + 1
                if name == 'clrlwi' and o[0] == register:
                    return 1 << 32 - o[2]
        return None

    # --- calls ---

    def through(self, target):
        """setjmp or longjmp for a function that only branches there, else the target itself."""
        f = self.functions.get(target)
        if f and f.blocks == [[target, target + 4]]:
            b = ppc.branch(self.word(target))
            if b and b.name == 'b' and target + b.target in (self.setjmp, self.longjmp):
                return target + b.target
        return target

    def never_returns(self, target):
        return target in self.never

    @functools.cached_property
    def never(self):
        """The functions that never come back: some calls into the console's system, longjmp, and all that ends in them."""
        never = {at for at, name in self.imports.items() if name in SYSTEM_NEVER_RETURNS} | {self.longjmp}
        todo = self.functions.values()
        while True:
            new = {f.base for f in todo if f.base not in never and not self.may_return(f, never)}
            if not new:
                return never
            never |= new
            todo = [f for f in self.functions.values() if self.goes_to(f) & new]

    def goes_to(self, f):
        """The functions that a function calls or branches to."""
        out = set(f.runs_into)
        for start, end in f.blocks:
            for at in range(start, end, 4):
                b = ppc.branch(self.word(at))
                if b and b.kind == 'to':
                    out.add(at + b.target)
        return out

    def may_return(self, f, never):
        seen, todo = set(), [f.base]
        while todo:
            at = todo.pop()
            if at in seen:
                continue
            seen.add(at)
            w = self.word(at)
            b = ppc.branch(w)
            goes = [at + 4]
            if b is None:
                if w >> 16 & 0xFFE0 == 0x0FE0:  # a trap that always stops
                    continue
            elif b.link:
                if b.kind == 'to' and (at + b.target in never or not f.holds(at + 4) and at + 4 not in self.functions):
                    continue
            elif b.kind == 'lr' or b.kind == 'ctr' and (b.bit or at not in f.tables):
                return True
            elif b.kind == 'ctr':
                goes = f.tables[at].targets
            else:
                goes = [at + b.target] + (goes if b.bit or b.count else [])
            for target in goes:
                if target in never:
                    continue
                if target != f.base and (target in self.functions or target in self.imports) or not f.holds(target):
                    return True
                todo.append(target)
        return False


SYSTEM_NEVER_RETURNS = {'KeBugCheck', 'KeBugCheckEx', 'ExTerminateThread', 'HalReturnToFirmware', 'XamLoaderLaunchTitle',
                        'XamLoaderTerminateTitle'}


def read_facts(path):
    """facts.txt: a word that names the kind, then addresses."""
    facts = {kind: [] for kind in ('code', 'setjmp', 'longjmp', 'GPU', 'APU', 'MM', 'shares', 'not', 'function')}
    with open(path, encoding='utf-8') as file:
        kind = None
        for line in file:
            line = line.partition('#')[0]
            parts = line.split()
            if parts and not line[0].isspace():
                kind = parts.pop(0)
            facts.get(kind, []).extend(int(part, 16) for part in parts)
    return facts
