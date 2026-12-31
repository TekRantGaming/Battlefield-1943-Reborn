"""Follows the Direct3D device pointer through recompiled functions (task T-0040, docs/renderer-device.md).

It reads instructions only. A register, or a word of the stack frame, carries tags:

    D  the device                       d  an address worked out from the device
    W  the engine's state cache, whose word at +0 is the device          w  an address worked out from that
    P  a word loaded from +672 of an object: its +0 is the device and its +36 the cache
    R  the renderer: its +44 is the device and its +164 the cache
    G A B  steps on the way to the two globals

The tags go along branches, into callees through r3 to r10 and back through the getters it is given. They do not
go through memory other than the stack frame, nor into a call through a pointer, which is listed instead. So the
result is a lower bound. The write watch of T-0040 is the proof.
"""
import re
from collections import defaultdict

HEX = re.compile(r'0x([0-9a-fA-F]{8})$')
DISP = re.compile(r'^(-?\d+)\((r\d+)\)$')
GPR = re.compile(r'^r\d+$')
NONE = frozenset()
CLOBBERED = ['r0'] + ['r%d' % i for i in range(3, 13)]
NO_RESULT = ('b', 'cmp', 'mt', 'fcmp', 'dcb', 'nop', 'td', 'tw', 'sync', 'lwsync', 'eieio')
GLOBAL_HIGH = 0x82AF
DEVICE_GLOBAL = '32000'  # 0x82AF7D00
CACHE_GLOBAL = '32004'  # 0x82AF7D04
CALLS = ('bl', 'bctrl', 'blrl')


def parse(address, text):
    text = text.split(';')[0].strip()
    parts = text.split(None, 1)
    args = [a.strip() for a in parts[1].split(',')] if len(parts) > 1 else []
    return address, text, parts[0].rstrip('+-'), args


def target(text):
    found = HEX.search(text)
    return int(found[1], 16) if found else None


def interior(tags):
    return frozenset('d' if t in 'Dd' else 'w' for t in tags if t in 'DdWw')


class Tracer:
    """functions: address to parsed instructions. library: (low, high). first_is_device: the library entries
    whose r3 is the device. helpers: the register save and restore helpers. stop: callees the tags do not
    enter (memory copy and free). getters: callees whose result keeps its tags. device_loads: loads that are
    known to give the device."""

    def __init__(self, functions, library, first_is_device, helpers=(), stop=(), getters=(), device_loads=()):
        self.functions = functions
        self.low, self.high = library
        self.first_is_device = set(first_is_device)
        self.helpers = set(helpers)
        self.stop = set(stop)
        self.getters = set(getters)
        self.device_loads = set(device_loads)
        self.seeds = defaultdict(lambda: defaultdict(set))
        self.returns = {}
        self.found = {}
        self.callers = defaultdict(set)
        for function, code in functions.items():
            for _, text, op, _ in code:
                if op in ('bl', 'b'):
                    self.callers[target(text)].add(function)

    def seed(self, function, register, tags):
        self.seeds[function][register] |= set(tags)

    def step(self, instruction, state):
        address, text, op, args = instruction
        out = dict(state)

        def get(register):
            return state.get(register, NONE)

        if op in CALLS:
            callee = target(text) if op == 'bl' else None
            if callee in self.helpers:
                return out
            for register in CLOBBERED:
                out.pop(register, None)
            if self.returns.get(callee):
                out['r3'] = self.returns[callee]
            return out
        if op.startswith(NO_RESULT) or not args:
            return out
        disp = DISP.match(args[-1])
        if op.startswith('st'):
            if disp:
                offset, base = disp.groups()
                if base == 'r1' and op in ('stw', 'std'):
                    if get(args[0]):
                        out['s' + offset] = get(args[0])
                    else:
                        out.pop('s' + offset, None)
                if op.endswith('u') and base != 'r1' and get(base):
                    out[base] = interior(get(base))
            return out
        if not GPR.match(args[0]):
            return out
        tags = set()
        if op == 'mr':
            tags = set(get(args[1]))
        elif op == 'lis':
            if int(args[1]) & 0xFFFF == GLOBAL_HIGH:
                tags = {'G'}
        elif op in ('addi', 'addic', 'addic.'):
            base, value = get(args[1]), args[2]
            if value == '0':
                tags = set(base)
            else:
                if 'G' in base and value == DEVICE_GLOBAL:
                    tags.add('A')
                if 'G' in base and value == CACHE_GLOBAL:
                    tags.add('B')
                tags |= interior(base)
        elif disp and op in ('lwz', 'ld', 'lwzu'):
            offset, register = disp.groups()
            base = get(register)
            if register == 'r1':
                tags = set(state.get('s' + offset, NONE))
            else:
                if 'G' in base and offset == DEVICE_GLOBAL:
                    tags.add('D')
                if 'G' in base and offset == CACHE_GLOBAL:
                    tags.add('W')
                if offset == '0':
                    if base & {'A', 'W', 'P'}:
                        tags.add('D')
                    if 'B' in base:
                        tags.add('W')
                elif offset == '36' and 'P' in base:
                    tags.add('W')
                elif offset == '672':
                    tags.add('P')
                if 'R' in base and offset == '44':
                    tags.add('D')
                if 'R' in base and offset == '164':
                    tags.add('W')
                if address in self.device_loads:
                    tags.add('D')
        elif op.rstrip('.') in ('add', 'addc', 'or', 'subf', 'addis', 'ori', 'oris'):
            for register in (args[2:] if op.startswith('subf') else args[1:]):
                tags |= interior(get(register))
        if tags:
            out[args[0]] = frozenset(tags)
        else:
            out.pop(args[0], None)
        if disp and op.endswith('u') and get(disp[2]):
            out[disp[2]] = interior(get(disp[2]))
        return out

    def states(self, function):
        """The tags before each instruction. Code after a jump table starts from the state before the table."""
        code = self.functions[function]
        at = {instruction[0]: i for i, instruction in enumerate(code)}
        following = []
        for i, (_, text, op, _) in enumerate(code):
            after = [i + 1] if i + 1 < len(code) else []
            if op in ('blr', 'bctr'):
                after = []
            elif op.startswith('b') and op not in CALLS:
                where = target(text)
                taken = [at[where]] if where in at else []
                after = taken if op == 'b' else taken + after
            following.append(after)
        states = [None] * len(code)
        states[0] = {r: frozenset(t) for r, t in self.seeds[function].items()}
        work = [0]
        while True:
            while work:
                i = work.pop()
                out = self.step(code[i], states[i])
                for j in following[i]:
                    if states[j] is None:
                        states[j] = dict(out)
                        work.append(j)
                        continue
                    changed = False
                    for key, tags in out.items():
                        old = states[j].get(key, NONE)
                        if not tags <= old:
                            states[j][key] = old | tags
                            changed = True
                    if changed:
                        work.append(j)
            case = next((i for i in range(1, len(code)) if states[i] is None and code[i - 1][2] == 'bctr'), None)
            if case is None:
                return states
            before = case - 1
            while states[before] is None:
                before -= 1
            states[case] = dict(states[before])
            work = [case]

    def scan(self, function):
        """One function. Returns the functions that must be scanned again."""
        code = self.functions[function]
        inside = {instruction[0] for instruction in code}
        again, rows, returned = set(), [], set()
        for (address, text, op, args), state in zip(code, self.states(function)):
            if state is None:
                continue

            def get(register):
                return state.get(register, NONE)

            if op == 'blr':
                returned |= get('r3') & {'D', 'W'}
                continue
            if op in CALLS or op in ('b', 'bctr'):
                callee = target(text) if op in ('bl', 'b') else None
                if op == 'bctr' or (op == 'b' and callee in inside) or callee in self.helpers:
                    continue
                if callee in self.first_is_device and 'D' not in get('r3'):
                    rows.append(('unknown', address, text))
                if callee is not None and self.low <= callee < self.high:
                    continue
                for number in range(3, 11):
                    register = 'r%d' % number
                    tags = get(register) & {'D', 'd', 'W', 'w'}
                    if not tags:
                        continue
                    if callee in self.stop:
                        if tags & {'D', 'd'}:
                            rows.append(('copy', address, text))
                    elif callee in self.functions:
                        seeded = self.seeds[callee][register]
                        if not tags <= seeded:
                            seeded |= tags
                            again.add(callee)
                    elif tags & {'D', 'd'}:
                        rows.append(('handed', address, '%s with the device in %s' % (text, register)))
                continue
            if not args:
                continue
            disp = DISP.match(args[-1])
            bases = []
            if op.startswith('dcb'):
                bases = [a for a in args if GPR.match(a)]
            elif op.startswith(('l', 'st')):
                if disp:
                    bases = [disp[2]]
                elif len(args) >= 3:
                    bases = [a for a in args[1:3] if GPR.match(a)]
            if any(b != 'r1' and get(b) & {'D', 'd'} for b in bases):
                rows.append(('access', address, text))
            if op in ('stw', 'std', 'stwx', 'stwu') and bases != ['r1'] and 'D' in get(args[0]):
                rows.append(('kept', address, text))
        self.found[function] = rows
        if function in self.getters and not returned <= self.returns.get(function, NONE):
            self.returns[function] = self.returns.get(function, NONE) | frozenset(returned)
            again |= {c for c in self.callers[function] if c in self.functions}
        return again

    def run(self, start, limit=100000):
        """Scans until nothing changes. Returns (kind, function, address, text) rows in address order."""
        todo = set(start)
        for _ in range(limit):
            if not todo:
                return sorted(((kind, f, a, t) for f, rows in self.found.items() for kind, a, t in rows),
                              key=lambda row: (row[2], row[0], row[3]))
            todo |= self.scan(todo.pop())
        raise RuntimeError('the trace did not settle')
