"""The console's processor: what an instruction word is, its operands and its text.

`decode(word)` gives the row of instructions.txt and the operands, `text(word, address)` the line a disassembler writes.
Branches are worked out here; everything else stands in instructions.txt, with the C++ that translate.py writes for it.
Only the instructions that Battlefield 1943 uses are known: any other word gives None.
"""
import functools
import os
import re
from collections import namedtuple

HERE = os.path.dirname(os.path.abspath(__file__))

Row = namedtuple('Row', 'name match mask operands entry')


def signed(value, bits=32):
    value &= (1 << bits) - 1
    return value - (1 << bits) if value >> (bits - 1) else value


def at(shift, bits=5):
    return lambda w: w >> shift & (1 << bits) - 1


# An operand: how it is written (r, f, v: a register; 0: a register, or 0 for none; c: a field of the condition register;
# n: a number; d: a distance, the base register follows in brackets; same: only repeats the first one, not written), where
# it stands in the word, and whether it is left out when it and all after it are 0.
OPERANDS = {
    'RT': ('r', at(21)), 'RS': ('r', at(21)), 'RA': ('r', at(16)), 'RB': ('r', at(11)), 'RBS': ('same', at(11)),
    'RA0': ('0', at(16)), 'RAL': ('0', at(16)), 'RAS': ('0', at(16)),
    'FRT': ('f', at(21)), 'FRS': ('f', at(21)), 'FRA': ('f', at(16)), 'FRB': ('f', at(11)), 'FRC': ('f', at(6)),
    'VD': ('v', at(21)), 'VS': ('v', at(21)), 'VA': ('v', at(16)), 'VB': ('v', at(11)), 'VC': ('v', at(6)),
    'VD128': ('v', lambda w: w >> 21 & 31 | w << 3 & 0x60), 'VS128': ('v', lambda w: w >> 21 & 31 | w << 3 & 0x60),
    'VA128': ('v', lambda w: w >> 16 & 31 | w & 0x20 | w >> 4 & 0x40), 'VB128': ('v', lambda w: w >> 11 & 31 | w << 5 & 0x60),
    'VC128': ('v', at(6, 3)),
    'BF': ('c', at(23, 3)), 'OBF': ('c?', at(23, 3)),
    'SI': ('n', lambda w: signed(w, 16)), 'SISIGNOPT': ('n', lambda w: signed(w, 16)), 'UI': ('n', at(0, 16)),
    'D': ('d', lambda w: signed(w, 16)), 'DS': ('d', lambda w: signed(w & 0xFFFC, 16)),
    'SIMM': ('n', lambda w: signed(w >> 16, 5)), 'UIMM': ('n', at(16)), 'SHB': ('n', at(6, 4)),
    'VPERM128': ('n', lambda w: w >> 16 & 31 | w >> 1 & 0xE0), 'VD3D0': ('n', at(18, 3)), 'VD3D1': ('n', at(16, 2)),
    'VD3D2': ('n', at(6, 2)),
    'SH': ('n', at(11)), 'MB': ('n', at(6)), 'MBE': ('n', at(6)), 'ME': ('n', at(1)),
    'SH6': ('n', lambda w: w >> 11 & 31 | w << 4 & 0x20), 'MB6': ('n', lambda w: w >> 6 & 31 | w & 0x20),
    'ME6': ('n', lambda w: w >> 6 & 31 | w & 0x20),
    'TO': ('n', at(21)), 'FXM': ('n', at(12, 8)), 'FLM': ('n', at(17, 8)),
    'CT': ('n?', at(21)), 'L': ('n?', at(21, 1)), 'LS': ('n?', at(21, 2)), 'EH': ('n?', at(0, 1)), 'A_L': ('n?', at(16, 1)),
    'W': ('n?', at(16, 1)), 'XFL_L': ('n?', at(25, 1)),
    'TBR': ('n?', lambda w: 0 if w >> 16 & 31 | w >> 6 & 0x3E0 == 268 else w >> 16 & 31 | w >> 6 & 0x3E0),
}


class Entry:
    """One entry of instructions.txt: the C++ lines that its names share."""

    def __init__(self):
        self.lines = []


def read_table(path=os.path.join(HERE, 'instructions.txt')):
    """The rows by primary opcode. The one with the most fixed bits is asked first, then the one that comes first here."""
    rows, entry, heads = {}, None, False
    for line in open(path, encoding='utf-8'):
        line = line.rstrip('\n')
        if not line or line.startswith('#'):
            heads = False
            continue
        if line.startswith('\t'):
            entry.lines.append(line[1:])
            heads = False
            continue
        if not heads:
            entry, heads = Entry(), True
        name, match, mask, *operands = line.split()
        row = Row(name, int(match, 16), int(mask, 16), tuple(operands), entry)
        rows.setdefault(row.match >> 26, []).append(row)
    for same in rows.values():
        same.sort(key=lambda row: -bin(row.mask).count('1') - 5 * ('RBS' in row.operands))
    return rows


TABLE = read_table()

# Branches: the instruction's kind, for the field BO "how" and the bit BI of the condition register "on what".
CONDITION = ('lt', 'gt', 'eq', 'so')
IF_SET, IF_NOT = ('blt', 'bgt', 'beq', 'bso'), ('bge', 'ble', 'bne', 'bns')
Branch = namedtuple('Branch', 'name kind target field bit want count link')
# kind: 'to' an address, 'lr' to the link register, 'ctr' to the count register; want: True, False, or None for always;
# count: None, or '!=' / '==' for "count down, and go when the count is not / is 0"


@functools.lru_cache(maxsize=None)
def branch(word):
    """A branch word's Branch, with the target as a distance from the word's own address, or None."""
    primary = word >> 26
    if primary == 18:
        if word & 2:
            return None
        return Branch('bl' if word & 1 else 'b', 'to', signed(word & 0x3FFFFFC, 26), 0, None, None, None, bool(word & 1))
    if primary == 16 and not word & 3:
        kind, target, tail = 'to', signed(word & 0xFFFC, 16), ''
    elif primary == 19 and word >> 1 & 0x3FF in (16, 528) and not word >> 11 & 31:
        kind = 'lr' if word >> 1 & 0x3FF == 16 else 'ctr'
        target, tail = None, 'lr' if kind == 'lr' else 'ctr'
    else:
        return None
    link = bool(word & 1)
    how, what = word >> 21 & 31, word >> 16 & 31
    field, bit = what >> 2, CONDITION[what & 3]
    hint = ''
    if how == 20:
        if what:
            return None
        return Branch('b' + tail + ('l' if link else ''), kind, target, 0, None, None, None, link)
    if link:
        return None
    if how & 0x14 == 4:
        if how & 2:
            hint = '+' if how & 1 else '-'
        name = (IF_SET if how & 8 else IF_NOT)[what & 3] + tail + hint
        return Branch(name, kind, target, field, bit, bool(how & 8), None, False)
    zero = bool(how & 2)
    if how & 0x14 == 0x10:
        if what:
            return None
        if how & 8:
            hint = '+' if how & 1 else '-'
        return Branch(('bdz' if zero else 'bdnz') + tail + hint, kind, target, 0, None, None, '==' if zero else '!=', False)
    name = ('bdz' if zero else 'bdnz') + ('t' if how & 8 else 'f') + tail
    return Branch(name, kind, target, field, bit, bool(how & 8), '==' if zero else '!=', False)


@functools.lru_cache(maxsize=None)
def decode(word):
    """(row, operands) of a word that is no branch, or None."""
    for row in TABLE.get(word >> 26, ()):
        if word & row.mask == row.match:
            if 'RBS' in row.operands and word >> 21 & 31 != word >> 11 & 31:
                continue
            return row, [OPERANDS[name][1](word) for name in row.operands]
    return None


def written(row, values):
    """The operands as a disassembler writes them."""
    out, bracket = '', False
    for i, (name, value) in enumerate(zip(row.operands, values)):
        how = OPERANDS[name][0]
        if how == 'same':
            continue
        if how.endswith('?'):
            if not any(values[i:]) and all(OPERANDS[other][0].endswith('?') for other in row.operands[i + 1:]):
                break
            if not value and not any(v for v, other in zip(values, row.operands) if OPERANDS[other][0].endswith('?')):
                continue
        if out and not bracket:
            out += ','
        if how[0] in 'rfv' or how == '0' and value:
            out += ('r' if how == '0' else how[0]) + str(value)
        else:
            out += 'cr%d' % value if how[0] == 'c' else str(value)
        if bracket:
            out += ')'
        bracket = how == 'd'
        if bracket:
            out += '('
    return out


@functools.lru_cache(maxsize=None)
def _plain(word):
    found = decode(word)
    return None if found is None else found[0].name + ' ' + written(*found)


def text(word, address):
    """The instruction's name and operands, as in the comment above its C++."""
    b = branch(word)
    if b is None:
        return _plain(word)
    out = []
    if b.bit is not None and b.count is not None:
        out.append(('4*cr%d+' % b.field if b.field else '') + b.bit)
    elif b.bit is not None and b.field:
        out.append('cr%d' % b.field)
    if b.kind == 'to':
        out.append('0x%x' % (address + b.target))
    return b.name + ' ' + ','.join(out)


# --- which registers an instruction reads and writes ---

READS_ALL = ('st', 'cmp', 'fcmp', 'tw', 'td', 'mt', 'dcb')
KEEPS_REST = ('rlwimi', 'rldimi')  # they write a part of the first operand and keep the rest
CALL = (0, 0x1FF8, 0, 0x3FFF)  # a call may write r3 to r12 and f0 to f13

Effects = namedtuple('Effects', 'gpr_use gpr_def fpr_use fpr_def')


@functools.lru_cache(maxsize=None)
def effects(word):
    """The whole number and floating point registers that a word reads and writes, as bit masks."""
    b = branch(word)
    if b:
        return Effects(*CALL) if b.link else Effects(0, 0, 0, 0)
    found = decode(word)
    if found is None:
        return Effects(0, 0, 0, 0)
    row, values = found
    name = row.name.rstrip('.')
    moves_base = name.startswith(('l', 'st')) and name.endswith(('u', 'ux'))
    use, made = {'r': 0, 'f': 0, 'v': 0}, {'r': 0, 'f': 0, 'v': 0}
    first = True
    for operand, value in zip(row.operands, values):
        kind = OPERANDS[operand][0]
        if kind == '0' and value:
            kind = 'r'
        if kind not in use:
            continue
        bit = 1 << value
        if first and not name.startswith(READS_ALL):
            made[kind] |= bit
            if name in KEEPS_REST:
                use[kind] |= bit
        else:
            use[kind] |= bit
        if moves_base and operand in ('RAL', 'RAS'):
            made[kind] |= bit
        first = False
    return Effects(use['r'], made['r'], use['f'], made['f'])
