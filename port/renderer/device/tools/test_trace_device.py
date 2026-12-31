"""The device tracer on made up functions. No game file is read.

    python -I port/renderer/device/tools/test_trace_device.py
"""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import trace_device  # noqa: E402

LIBRARY = (0x10000000, 0x10001000)
SETTER = 0x10000100
SAVE = 0x30000000
COPY = 0x30001000
F = 0x20000000
G = 0x20001000
H = 0x20002000
LOAD = ['lis r11,-32081', 'lwz r4,32000(r11)']


def trace(*bodies, seeds=(), getters=(), loads=()):
    functions = {}
    for function, lines in zip((F, G, H), bodies):
        functions[function] = [trace_device.parse(function + 4 * i, text) for i, text in enumerate(lines)]
    tracer = trace_device.Tracer(functions, LIBRARY, {SETTER}, {SAVE}, {COPY}, getters, loads)
    for seed in seeds:
        tracer.seed(*seed)
    return [(kind, address) for kind, _, address, _ in tracer.run(functions)]


class TraceTests(unittest.TestCase):
    def test_global(self):
        self.assertEqual(trace(LOAD + ['std r5,24(r4)', 'blr']), [('access', F + 8)])

    def test_global_through_its_address(self):
        code = ['lis r11,-32081', 'addi r11,r11,32000', 'lwz r4,0(r11)', 'ld r5,24(r4)']
        self.assertEqual(trace(code), [('access', F + 12)])

    def test_cache(self):
        code = ['lis r11,-32081', 'lwz r9,32004(r11)', 'stw r5,1632(r9)', 'lwz r4,0(r9)', 'stw r5,1164(r4)']
        self.assertEqual(trace(code), [('access', F + 16)])

    def test_renderer_and_672(self):
        code = ['lwz r4,44(r3)', 'stw r5,8(r4)', 'lwz r6,672(r7)', 'lwz r6,0(r6)', 'stw r5,16(r6)']
        self.assertEqual(trace(code, seeds=[(F, 'r3', 'R')]), [('access', F + 4), ('access', F + 16)])

    def test_indexed_and_interior(self):
        code = LOAD + ['stwx r5,r9,r4', 'add r10,r9,r4', 'lwz r5,1164(r10)', 'dcbf r0,r4']
        self.assertEqual(trace(code), [('access', F + 8), ('access', F + 16), ('access', F + 20)])

    def test_stack_slot(self):
        code = LOAD + ['stw r4,80(r1)', 'bl 0x20001000', 'lwz r30,80(r1)', 'stw r5,0(r30)']
        self.assertEqual(trace(code, ['blr']), [('access', F + 20)])

    def test_overwritten(self):
        self.assertEqual(trace(LOAD + ['li r4,0', 'stw r5,0(r4)']), [])

    def test_call_clobbers(self):
        self.assertEqual(trace(LOAD + ['bl 0x20001000', 'stw r5,0(r4)'], ['blr']), [])

    def test_callee_that_cannot_be_read(self):
        self.assertEqual(trace(LOAD + ['bl 0x40000000']), [('handed', F + 8)])

    def test_save_helper_does_not(self):
        self.assertEqual(trace(LOAD + ['bl 0x30000000', 'stw r5,0(r4)']), [('access', F + 12)])

    def test_branch_join(self):
        code = ['li r4,0', 'beq 0x20000010', 'lis r11,-32081', 'lwz r4,32000(r11)', 'stw r5,0(r4)']
        self.assertEqual(trace(code), [('access', F + 16)])

    def test_case_of_a_jump_table(self):
        self.assertEqual(trace(LOAD + ['bctr', 'stw r5,0(r4)']), [('access', F + 12)])

    def test_into_a_callee(self):
        self.assertEqual(trace(LOAD + ['bl 0x20001000'], ['stw r5,16(r4)', 'blr']), [('access', G)])

    def test_tail_call(self):
        self.assertEqual(trace(LOAD + ['b 0x20001000'], ['stw r5,16(r4)', 'blr']), [('access', G)])

    def test_back_from_a_getter(self):
        getter = ['lis r11,-32081', 'lwz r3,32000(r11)', 'blr']
        self.assertEqual(trace(['bl 0x20001000', 'stw r5,0(r3)'], getter, getters={G}), [('access', F + 4)])

    def test_handed_copied_and_kept(self):
        code = LOAD + ['stw r4,224(r25)', 'bctrl', 'lwz r4,32000(r29)']
        self.assertEqual(trace(code), [('kept', F + 8), ('handed', F + 12)])
        self.assertEqual(trace(LOAD + ['bl 0x30001000']), [('copy', F + 8)])

    def test_library_call(self):
        self.assertEqual(trace(['lwz r3,848(r31)', 'bl 0x10000100']), [('unknown', F + 4)])
        self.assertEqual(trace(['lwz r3,848(r31)', 'bl 0x10000100'], loads={F}), [])


if __name__ == '__main__':
    unittest.main()
