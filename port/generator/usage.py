"""Which of its arguments each function reads.

The runtime asks this when code of the host calls the game: a register that the called function does not read need not be
filled. A function reads a register when some way from its entry comes to a read of it before a write. A call reads what
the called function reads, so the answers go round until none changes.

The rules follow ReXGlue SDK 0.12, BSD 3 Clause: see LICENSE-ReXGlue.
"""
from collections import deque

import ppc
from translate import HELPER

ARGUMENTS = 0x7F8 | 0x3FFE << 32  # r3 to r10, and f1 to f13 above them
STORES = (36, 38, 44, 52, 54)     # stw, stb, sth, stfs, stfd; std is 62


def makes_frame(w):
    """stwu or stdu of r1 through r1."""
    return w >> 16 & 31 == 1 and (w >> 26 == 37 or w >> 26 == 62 and w & 3 == 1)


def saves_argument(w):
    """A store above the stack pointer: where the caller has left room for the arguments."""
    if w >> 16 & 31 != 1:
        return False
    if w >> 26 == 62:
        return w & 3 == 0 and ppc.signed(w & 0xFFFC, 16) > 0
    return w >> 26 in STORES and ppc.signed(w, 16) > 0


class Flow:
    """A function cut at its branches: for each piece what it reads first, what it writes, whom it calls, what comes next."""

    def __init__(self, program, f):
        word = program.word
        places = [(at, word(at)) for start, end in f.blocks for at in range(start, end, 4)]
        frame = next((at for at, w in places if makes_frame(w)), 0xFFFFFFFF)
        cuts, calls, goes = {start for start, _ in f.blocks}, {}, {}
        for at, w in places:
            b = ppc.branch(w)
            if not b:
                continue
            cuts.update((at, at + 4))
            next_ = [at + 4] if b.link or b.bit or b.count else []
            if b.kind == 'to':
                target = at + b.target
                own = f.base <= target < f.end
                helper = target in program.functions and program.functions[target].mode == HELPER
                if not own and not helper:
                    calls[at] = target
                if own or not b.link:
                    next_.append(target)
                cuts.add(target)
                goes[at] = next_, b.link and not own and not helper
            else:
                if b.kind == 'ctr' and not b.link and at in f.tables:
                    next_ += f.tables[at].targets
                    cuts.update(f.tables[at].targets)
                goes[at] = next_, b.link
        self.use, self.made, self.calls, self.next = [], [], {}, []
        index, starts = {}, []
        for at, w in places:
            if at in cuts:
                index[at] = len(starts)
                starts.append(at)
                self.use.append(0)
                self.made.append(0)
                self.next.append([at + 4])
            i = len(starts) - 1
            self.next[i] = [at + 4]
            if at in goes:
                self.next[i], is_call = goes[at]
                e = ppc.CALL if is_call else (0, 0, 0, 0)
                if at in calls:
                    self.calls[i] = calls[at]
            elif at < frame and saves_argument(w):
                continue
            else:
                e = ppc.effects(w)
            self.use[i] |= (e[0] | e[2] << 32) & ~self.made[i]
            self.made[i] |= e[1] | e[3] << 32
        self.next = [[index[at] for at in after if at in index] for after in self.next]
        self.entry = index[f.base]

    def reads(self, known):
        """The registers read from the entry on, with what is known of the called functions."""
        use, made, after = self.use, self.made, self.next
        if self.calls:
            use = list(use)
            for i, target in self.calls.items():
                use[i] |= known.get(target, 0)
        live = list(use)
        changed = True
        while changed:
            changed = False
            for i in range(len(use) - 1, -1, -1):
                out = 0
                for j in after[i]:
                    out |= live[j]
                new = use[i] | out & ~made[i]
                if new != live[i]:
                    live[i] = new
                    changed = True
        return live[self.entry] & ARGUMENTS


def usage(program):
    """{address: (r3 to r10 as eight bits, f1 to f13 as thirteen)} of the functions that read any."""
    flows = {at: Flow(program, program.functions[at]) for at in program.order}
    callers = {}
    for at, flow in flows.items():
        for target in set(flow.calls.values()):
            callers.setdefault(target, []).append(at)
    known, waiting, todo = {}, set(program.order), deque(program.order)
    while todo:
        at = todo.popleft()
        waiting.discard(at)
        reads = flows[at].reads(known)
        if reads != known.get(at, 0):
            known[at] = reads
            for caller in callers.get(at, ()):
                if caller not in waiting:
                    waiting.add(caller)
                    todo.append(caller)
    return {at: (reads >> 3 & 0xFF, reads >> 33 & 0x1FFF) for at, reads in sorted(known.items()) if reads}
