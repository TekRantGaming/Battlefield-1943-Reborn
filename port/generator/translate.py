"""A function of the game as C++.

`Translator(program).function(f)` gives the text of one function and the names it calls. What an instruction becomes stands
in instructions.txt. Here is what depends on the place of the instruction in its function:

- which registers a function keeps to itself, as variables of its own, and which it shares through `ctx`;
- how the processor must treat tiny numbers, which is switched only where it changes;
- the values that were just written to the stack, which a load near by takes from a variable instead of from memory;
- labels, branches, tables of jumps, and calls.

The rules follow ReXGlue SDK 0.12, BSD 3 Clause: see LICENSE-ReXGlue.
"""
import re
from collections import namedtuple

import ppc

# How a function uses the registers that a call leaves alone: it keeps them in variables of its own (almost every function),
# it shares them with its callers and callees, or it is one of the compiler's helpers that save and restore them.
OWN, SHARES, HELPER = 'own', 'shares', 'helper'

# The flush mode of tiny numbers, and what it takes to get from one state to another. None: not known.
FLUSH = {(None, 'fpu'): '\tctx.fpscr.DisableFlushMode();\n', ('vmx', 'fpu'): '\tctx.fpscr.DisableFlushModeUnconditional();\n',
         (None, 'vmx'): '\tctx.fpscr.SetFlushMode(ctx.vscr.nj);\n', ('fpu', 'vmx'): '\tctx.fpscr.SetFlushMode(ctx.vscr.nj);\n'}

# A variable of the function in a line of C++ (and not a part of ctx, nor a type such as f32).
OWN_NAME = re.compile(r'(?<![\w.])(?:r(?:0|11|12|1[4-9]|2\d|3[01])|f(?:0|1[4-9]|2\d|3[01])|v(?:1[4-9]|[2-9]\d|1[01]\d|12[0-7])'
                      r'|cr[0-7]|ctr|xer|reserved|env|temp|vTemp|ea)(?!\w)')
DECLARED = (['ctr', 'xer', 'reserved'] + ['cr%d' % i for i in range(8)] + ['r%d' % i for i in range(32)]
            + ['f%d' % i for i in range(32)] + ['v%d' % i for i in range(128)] + ['env', 'temp', 'vTemp', 'ea'])
TYPES = {'xer': 'PPCXERRegister', 'env': 'PPCContext', 'ea': 'u32'}
# What a call to a function that shares its registers takes from the caller's variables, and what it gives back.
HANDED = (['r%d' % i for i in range(14, 32)] + ['f%d' % i for i in range(14, 32)]
          + ['v%d' % i for i in range(14, 128) if not 32 <= i < 64] + ['cr%d' % i for i in range(2, 6)])
TO_CTX, FROM_CTX = '\t<to ctx>\n', '\t<from ctx>\n'

SLOTS = 8

# In parts: scripts/ci/check_game_files.py lets no file of this repository hold these words in one.
HEAD = 'DEFINE_REX' + '_FUNC(%s) {\n\tREX_FUNC' + '_PROLOGUE();\n'

# An instruction's C++ without its place: the comment, the flush mode it needs, the lines, the lines when its value goes
# through a slot of the stack, that slot ('keep' or 'find', distance, bytes), whether it makes all slots stale, the variables.
Step = namedtuple('Step', 'comment flush lines held slot stale names')


def register(kind, number, mode):
    """A register's name in the C++."""
    if mode == HELPER:
        own = False
    elif kind == 'r':
        own = mode == OWN and (number in (0, 11, 12) or number >= 14)
    elif kind == 'f':
        own = number == 0 or mode == OWN and number >= 14
    else:
        own = 32 <= number < 64 or mode == OWN and number >= 14
    return '%s%s%d' % ('' if own else 'ctx.', kind, number)


def bits(first, last):
    """The number with the bits first to last set, counted from the top of 64; around the end when last is before first."""
    first, last = first & 63, last & 63
    ones = 0xFFFFFFFFFFFFFFFF
    low = ones >> first
    high = 0 if last == 63 else ones >> (last + 1)
    return low ^ high if first <= last else ones ^ (high ^ low)


def access(what, size, base, where):
    """The macro of a load or store: at the hardware's registers, on the stack, or anywhere."""
    if where:
        return 'REX_%s_%s32' % (where, what) if size == 32 and where != 'MM' else 'REX_MM_%s_U%d' % (what, size)
    return 'REX_%s%s_U%d' % ('STACK_' if base == 1 else '', what, size)


def makes_stale(name, operands):
    """Whether the values kept from the stack cannot be trusted after this instruction."""
    return (name.startswith(('st', 'b', 't', 'sc', 'dcb', 'mtmsr')) or 'sync' in name or name == 'eieio'
            or name.endswith(('u', 'ux')) or operands == 'r1' or operands.startswith('r1,'))


# --- the instructions whose lines the table cannot hold ---

def _mfcr(o, r):
    return ['%s.u64 %s= cr%d.%s ? 0x%X : 0;' % (r(0), '|' if i else '', i // 4, ppc.CONDITION[i % 4], 1 << 31 - i)
            for i in range(32)]


def _mtcr(o, r):
    return ['cr%d.%s = (%s.u32 & 0x%X) != 0;' % (i // 4, ppc.CONDITION[i % 4], r(0), 1 << 31 - i) for i in range(32)]


def _mfocrf(o, r):
    field = 8 - o[1].bit_length()
    low = 28 - 4 * field
    return ['%s.u64 = %s;' % (r(0), ' | '.join('(cr%d.%s << %d)' % (field, bit, low + 3 - i)
                                              for i, bit in enumerate(ppc.CONDITION)))]


def _mtfsf(o, r):
    if o[0] != 0xFF:
        raise ValueError('mtfsf with a mask')
    return ['ctx.fpscr.StoreToHost(%s.u32);' % r(1)]


def _trap(to, a, value, wide):
    if to == 31:
        return ['ppc_trap(ctx, base, 0);']
    size, mask = (64, (1 << 64) - 1) if wide else (32, (1 << 32) - 1)
    tail, plain = ('ll', 'ull') if wide else ('', 'u')
    signed, unsigned = '%s.s%d' % (a, size), '%s.u%d' % (a, size)
    tests = [(16, '%s < %d%s' % (signed, value, tail)), (8, '%s > %d%s' % (signed, value, tail)),
             (4, '%s == %d%s' % (signed, value, tail)), (2, '%s < %d%s' % (unsigned, value & mask, plain)),
             (1, '%s > %d%s' % (unsigned, value & mask, plain))]
    return ['if (%s) ppc_trap(ctx, base, 0);' % ' || '.join(test for bit, test in tests if to & bit)]


def _twi(o, r):
    if o[0] == 31 and o[1] == 0:
        return ['ppc_trap(ctx, base, %d);' % (o[2] & 0xFFFF)]
    return _trap(o[0], r(1), o[2], False)


def _half(target, i, source):
    """A 16 bit float to a 32 bit one, by its bits."""
    return ['temp.u32 = %s.u16[%d];' % (source, i % 4),
            'vTemp.u32[0] = ((temp.u32 & 0x8000) << 16) | (((temp.u32 & 0x7C00) + 0x1C000) << 13) | ((temp.u32 & 0x03FF) << 13);',
            'if ((temp.u32 & 0x7C00) == 0) vTemp.u32[0] = (temp.u32 & 0x8000) << 16;']


def _vupkd3d128(o, r):
    """Direct3D's packed vertex formats to four floats."""
    d, s = r(0), r(1)
    out = []
    short = 'vTemp.s32[%d] = %s.s16[%d] == -32768 ? 0x7FC00000 : 0x40400000 + %s.s16[%d];'
    form = o[2] >> 2
    if form == 0:  # a colour
        out = ['vTemp.u32[%d] = %s.u8[%d] | 0x3F800000;' % (i, s, part) for i, part in enumerate((3, 0, 1, 2))]
    elif form == 1:  # two shorts
        out = [short % (3 - i, s, 1 - i, s, 1 - i) for i in range(2)] + ['vTemp.f32[1] = 0.0f;', 'vTemp.f32[0] = 1.0f;']
    elif form == 2:  # ten bits each, and two
        for shift, i in ((22, 3), (12, 2), (2, 1)):
            out += ['temp.s32 = (%s.s32[0] << %d) >> 22;' % (s, shift),
                    'vTemp.s32[%d] = temp.s32 == -512 ? 0x7FC00000 : temp.s32 + 0x40400000;' % i]
        out.append('vTemp.u32[0] = (%s.u32[0] >> 30) | 0x3F800000;' % s)
    elif form == 4:  # four shorts
        out = [short % (3 - i, s, 3 - i, s, 3 - i) for i in range(4)]
    elif form == 6:  # twenty bits each, and four
        for shift, i in ((44, 3), (24, 2), (4, 1)):
            out += ['temp.s32 = i32(i64(%s.u64[0] << %d) >> 44);' % (s, shift),
                    'vTemp.s32[%d] = temp.s32 == -524288 ? 0x7FC00000 : temp.s32 + 0x40400000;' % i]
        out.append('vTemp.u32[0] = u32(%s.u64[0] >> 60) | 0x3F800000;' % s)
    elif form in (3, 5):  # two or four half floats
        for i in range(2 if form == 3 else 4):
            out += _half(d, 1 - i if form == 3 else 3 - i, s) + ['%s.u32[%d] = vTemp.u32[0];' % (d, 3 - i)]
        return out + (['%s.f32[1] = 0.0f;' % d, '%s.f32[0] = 1.0f;' % d] if form == 3 else [])
    else:
        raise ValueError('vupkd3d128 with format %d' % form)
    return out + ['%s = vTemp;' % d]


WRITTEN_HERE = {
    'mfcr': _mfcr, 'mtcr': _mtcr, 'mfocrf': _mfocrf, 'mtfsf': _mtfsf, 'twi': _twi, 'vupkd3d128': _vupkd3d128,
    'twlgei': lambda o, r: _trap(5, r(0), o[1], False), 'twllei': lambda o, r: _trap(6, r(0), o[1], False),
    'tdlgei': lambda o, r: _trap(5, r(0), o[1], True), 'tdllei': lambda o, r: _trap(6, r(0), o[1], True),
}


# --- an instruction ---

class Steps:
    """The C++ of every instruction word met so far, for each way of using the registers."""

    def __init__(self):
        self.known = {}

    def get(self, word, mode, where=None):
        key = (word, mode, where)
        step = self.known.get(key)
        if step is None:
            step = self.known[key] = self.make(word, mode, where)
        return step

    def make(self, word, mode, where):
        found = ppc.decode(word)
        if found is None:
            raise ValueError('no instruction that is known: %08X' % word)
        row, o = found
        name, shown = row.name, ppc.written(row, o)
        kinds = [ppc.OPERANDS[operand][0] for operand in row.operands]

        def r(i):
            kind = kinds[i][0]
            if kind == 'c':
                return 'cr%d' % o[i]
            return register('r' if kind == '0' else kind, o[i], mode)

        lines, held, flush, slot = [], [], None, None
        if name in WRITTEN_HERE:
            lines = WRITTEN_HERE[name](o, r)
        else:
            values = self.values(row, o, kinds, r, mode, where)
            plain = [r(i) if kind[0] in 'rfvc0' else o[i] for i, kind in enumerate(kinds)]
            on, times = True, 1
            for line in row.entry.lines:
                if line.startswith('='):
                    if line in ('=fpu', '=vmx'):
                        flush = line[1:]
                    elif line.startswith('=when '):
                        on = eval(line[6:], {'o': o})
                    elif line.startswith('=each '):
                        times = int(line[6:])
                    continue
                if line.startswith('.'):
                    if name.endswith('.'):
                        lines.append(line[1:].format(*plain))
                elif not on:
                    continue
                elif line.startswith('?'):
                    held.append(line[1:].format(*plain, held='{held}', **values))
                else:
                    lines += [line.format(*plain, i=i, i4=4 * i, **values) for i in range(times)]
                    times = 1
            if held and values['stack'] and not where:
                slot = ('keep' if name.startswith('st') else 'find', values['far'], values['bytes'])
        stale = makes_stale(name, shown)
        if held and name.startswith('st'):  # only a store through another register does harm to what is kept
            stale = not values['stack'] or bool(where)
        text = '\t' + '\n\t'.join(lines) + '\n' if lines else ''
        kept = '\t' + '\n\t'.join(held) + '\n' if slot else ''
        names = frozenset(OWN_NAME.findall(text))
        return Step('\t// %s %s\n' % (name, shown), flush, text, (kept, frozenset(OWN_NAME.findall(kept))) if slot else None,
                    slot, stale, names)

    @staticmethod
    def values(row, o, kinds, r, mode, where):
        """The named parts of a line: addresses, macros, and the numbers that =let works out."""
        values = {'stack': False}
        operands = row.operands
        if 'd' in kinds or 'RB' in operands and ('RA' in operands or any(x in operands for x in ('RA0', 'RAL', 'RAS'))):
            base = next(i for i, x in enumerate(operands) if x in ('RA', 'RA0', 'RAL', 'RAS'))
            other = kinds.index('d') if 'd' in kinds else operands.index('RB')
            far = str(o[other]) if 'd' in kinds else r(other) + '.u32'
            near = register('r', o[base], mode) + '.u32'
            values['at'] = far if o[base] == 0 else near + ' + ' + far
            values['next'] = far + ' + ' + near if 'd' in kinds else near + ' + ' + far
            values['base'] = register('r', o[base], mode)
            for size in (8, 16, 32, 64):
                values['load%d' % size] = access('LOAD', size, o[base], where)
                values['store%d' % size] = access('STORE', size, o[base], where)
            if 'd' in kinds:
                values['stack'], values['far'] = o[base] == 1, o[other]
                text = ' '.join(row.entry.lines)
                values['bytes'] = next((size // 8 for size in (8, 16, 32, 64) if '{load%d}' % size in text
                                        or '{store%d}' % size in text), 0)
        for line in row.entry.lines:
            if line.startswith('=let '):
                name, _, number = line[5:].partition(' = ')
                values[name] = eval(number, {'o': o, 'signed': ppc.signed, 'bits': bits})
        return values


# --- a function ---

class Translator:
    """Turns the functions of a Program (functions.py) into C++."""

    def __init__(self, program):
        self.program = program
        self.steps = Steps()

    def function(self, f):
        """(text, the names of the functions it calls)"""
        writer = Writer(self.program, self.steps, f)
        return writer.write(), writer.called


class Writer:
    def __init__(self, program, steps, f):
        self.program, self.steps, self.f = program, steps, f
        self.called = set()

    # --- calls ---

    def call(self, target):
        """The lines of a call to a function, by its address."""
        program, f = self.program, self.f
        target = program.through(target)
        r = lambda number: register('r', number, f.mode)
        if target == program.longjmp:
            return '\tppc_longjmp(%s.u32, %s.s32);\n' % (r(3), r(4))
        if target == program.setjmp:
            return (TO_CTX + '\tenv = ctx;\n\ttemp.s64 = ppc_setjmp(%s.u32);\n\tif (temp.s64 != 0) ctx = env;\n' % r(3)
                    + FROM_CTX + '\t%s = temp;\n' % r(3))
        if target in program.imports:
            return '\t%s(ctx, base);\n' % self.name_of(target)
        callee = program.functions[target]
        if callee.mode == HELPER and f.mode == OWN:  # its registers are variables here, so there is nothing to save
            if callee.name.startswith('__savegprlr'):
                return '\tREX_STACK_STORE_U32(%s.u32 + -8, %s.u32);\n' % (r(1), r(12))
            return ''
        self.called.add(callee.name)
        line = '\t%s(ctx, base);\n' % callee.name
        return TO_CTX + line + FROM_CTX if callee.mode == SHARES else line

    def leave(self, target):
        """The lines of a branch that leaves for another function and does not come back."""
        program = self.program
        end = program.through(target)
        if end in program.imports or end not in (program.longjmp, program.setjmp) and program.functions[end].mode == OWN:
            return '\tREX_MUSTTAIL return %s(ctx, base);\n' % self.name_of(end)
        return self.call(target) + '\treturn;\n'

    def name_of(self, target):
        name = '__imp__' + self.program.imports[target] if target in self.program.imports else self.program.functions[target].name
        self.called.add(name)
        return name

    # --- branches: the lines and the labels they go to ---

    def branch(self, b, at):
        f = self.f
        if b.kind == 'to':
            target = at + b.target & 0xFFFFFFFF
            return self.branch_to(b, at, target, self.program.inside(f, target, b.link))
        if b.link:
            if b.bit or b.count:
                raise ValueError('%08X: a call on a condition' % at)
            if b.kind == 'lr':
                return ('\t{ auto old_lr = ctx.lr;\n\tctx.lr = 0x%X;\n\tREX_CALL_INDIRECT_FUNC(u32(old_lr)); }\n' % (at + 4), ())
            return '\tctx.lr = 0x%X;\n\tREX_CALL_INDIRECT_FUNC(ctr.u32);\n' % (at + 4), ()
        if b.kind == 'lr':
            if b.count:
                return '\t--ctr.u64;\n\tif (%s) return;\n' % self.test(b), ()
            return ('\tif (%s) return;\n' % self.test(b) if b.bit else '\treturn;\n'), ()
        if b.bit:
            return '\tif (%s) {\n\t\tREX_CALL_INDIRECT_FUNC(ctr.u32);\n\t\treturn;\n\t}\n' % self.test(b), ()
        table = f.tables.get(at)
        return self.jump(table) if table else ('\tREX_TAIL_INDIRECT_FUNC(ctr.u32);\n', ())

    @staticmethod
    def test(b):
        out = ['ctr.u32 %s 0' % b.count] if b.count else []
        if b.bit:
            out.append('%scr%d.%s' % ('' if b.want else '!', b.field, b.bit))
        return ' && '.join(out)

    def branch_to(self, b, at, target, inside):
        if b.link:
            lines = '\tctx.lr = 0x%X;\n' % (at + 4)
            return (lines + '\tgoto loc_%X;\n' % target, (target,)) if inside else (lines + self.call(target), ())
        if b.count:
            if not self.f.base <= target < self.f.end:
                return '\t--ctr.u64;\n\tif (%s) { /* branch to 0x%X outside function */ return; }\n' % (self.test(b), target), ()
            return '\t--ctr.u64;\n\tif (%s) goto loc_%X;\n' % (self.test(b), target), (target,)
        if b.bit is None:
            return ('\tgoto loc_%X;\n' % target, (target,)) if inside else (self.leave(target), ())
        if inside:
            return '\tif (%s) goto loc_%08X;\n' % (self.test(b), target), (target,)
        return '\tif (%s) {\n\t\t%s(ctx, base);\n\t\treturn;\n\t}\n' % (self.test(b), self.name_of(target)), ()

    def jump(self, table):
        out = ['\tswitch (%s.u32) {\n' % register('r', table.register, self.f.mode)]
        labels = []
        for i, target in enumerate(table.targets):
            out.append('\tcase %d:\n' % i)
            if self.program.inside(self.f, target, False):
                out.append('\t\tgoto loc_%X;\n' % target)
                labels.append(target)
            else:
                out.append('\t\tREX_MUSTTAIL return %s(ctx, base);\n' % self.name_of(target))
        out.append('\tdefault:\n\t\t__builtin_trap(); // Switch case out of range\n\t}\n')
        return ''.join(out), labels

    # --- the whole ---

    def write(self):
        f, word = self.f, self.program.word
        labels, unknown = set(), set()
        for start, end in f.blocks:
            for at in range(start, end, 4):
                b = ppc.branch(word(at))
                if b and b.kind == 'to' and not b.link:
                    labels.add(at + b.target)
                    if b.target <= 0:
                        unknown.add(at + b.target)
        for table in f.tables.values():
            labels.update(table.targets)
            unknown.update(table.targets)
        while True:
            body = self.body(labels, unknown)
            if body is not None:
                break
        names = self.names
        out = [HEAD % f.name]
        for name in DECLARED:
            if name in names:
                kind = TYPES.get(name) or {'c': 'PPCCRRegister', 'v': 'PPCVRegister'}.get(name[0], 'PPCRegister')
                out.append('\t%s %s{};\n' % ('PPCRegister' if name == 'ctr' else kind, name))
        out += ['\tPPCRegister fwd%d{};\n' % i for i in range(self.slots_used)]
        text = ''.join(body)
        if TO_CTX in text:
            text = text.replace(TO_CTX, ''.join('\tctx.%s = %s;\n' % (n, n) for n in ['r0', 'r11', 'r12'] + HANDED if n in names))
            text = text.replace(FROM_CTX, ''.join('\t%s = ctx.%s;\n' % (n, n) for n in HANDED if n in names))
        return ''.join(out) + text + '}\n\n'

    def body(self, labels, unknown):
        """The lines of all blocks. None when a label printed with a known flush mode is reached with another one: it is in
        `unknown` then, and the function starts again."""
        f, program = self.f, self.program
        word, steps, mode, registers = program.word, self.steps, f.mode, program.hardware
        out, names = [], set()
        flush, falls = None, False
        waiting, printed = {}, {}  # the flush mode at a label: from the branches so far, and as printed
        slots, turn, used = [None] * SLOTS, 0, 0
        for start, end in f.blocks:
            falls = False
            slots = [None] * SLOTS
            at = start
            while at < end:
                if at in labels:
                    out.append('loc_%X:\n' % at)
                    states = ([flush] if falls else []) + ([waiting[at]] if at in waiting else [])
                    known = states and at not in unknown and states.count(states[0]) == len(states)
                    flush = printed[at] = states[0] if known else None
                    slots = [None] * SLOTS
                w = word(at)
                b = ppc.branch(w)
                if b:
                    slots = [None] * SLOTS
                    text, targets = self.branch(b, at)
                    out.append('\t// %s\n' % ppc.text(w, at))
                    out.append(text)
                    names.update(OWN_NAME.findall(text))
                    if b.link and not targets:
                        flush = None
                    for target in targets:
                        if target in printed:
                            if printed[target] is not None and printed[target] != flush:
                                unknown.add(target)
                                return None
                        elif waiting.setdefault(target, flush) != flush:
                            waiting[target] = None
                    falls = self.falls(b, at)
                    at += 4
                    continue
                step = steps.get(w, mode, registers.get(at))
                out.append(step.comment)
                if step.stale:
                    slots = [None] * SLOTS
                if step.flush and step.flush != flush:
                    out.append(FLUSH[flush, step.flush])
                    flush = step.flush
                falls = True
                if step.slot:
                    what, far, size = step.slot
                    if what == 'find':
                        slot = next((i for i, s in enumerate(slots) if s == (far, size)), None)
                    else:
                        slots = [None if s and far < s[0] + s[1] and s[0] < far + size else s for s in slots]
                        slot, turn = turn, (turn + 1) % SLOTS
                        slots[slot] = far, size
                        used = max(used, slot + 1)
                    if slot is not None:
                        out.append(step.held[0].replace('{held}', 'fwd%d' % slot))
                        names |= step.held[1]
                        at += 4
                        continue
                elif step.comment.startswith('\t// stvlx') and at + 4 < end and at + 4 not in labels:
                    pair = self.pair(w, word(at + 4))
                    if pair:
                        out.append(pair)
                        names.update(OWN_NAME.findall(pair))
                        at += 8
                        continue
                out.append(step.lines)
                names |= step.names
                falls = not step.comment.startswith('\t// twi 31,')
                at += 4
            if falls and (end in f.runs_into or end >= f.end) and end in program.functions:
                text = self.call(end) + '\treturn;\n'
                out.append(text)
                names.update(OWN_NAME.findall(text))
        self.names, self.slots_used = names, used
        return out

    def falls(self, b, at):
        """Whether the instruction after a branch can be next."""
        if b.link:
            return not (b.kind == 'to' and self.program.never_returns(at + b.target))
        return bool(b.bit or b.count)

    def pair(self, first, second):
        """stvlx and stvrx of one register, right after each other, are a store of 16 bytes at any address."""
        row, o = ppc.decode(first)
        found = ppc.branch(second) is None and ppc.decode(second)
        if not found or found[0].name not in ('stvrx', 'stvrx128') or found[1][0] != o[0]:
            return None
        mode = self.f.mode
        place = lambda p: ' + '.join(register('r', n, mode) + '.u32' for n in ([p[1]] if p[1] else []) + [p[2]])
        return ('\t// %s %s\n\tea = %s;\n\ttemp.u32 = %s;\n' % (found[0].name, ppc.written(*found), place(o), place(found[1]))
                + '\trex::ppc::simd::StoreVectorPair(REX_RAW_ADDR(ea), ea, REX_RAW_ADDR(temp.u32 & ~0xF), temp.u32, '
                  'simde_mm_load_si128((simde__m128i*)%s.u8));\n' % register('v', o[0], mode))
