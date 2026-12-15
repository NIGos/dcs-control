"""payload_by_pass.py and hot_instr.py on synthetic stacks: py -3 -I tools\\etw\\test_payload_by_pass.py"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hot_instr as H
import payload_by_pass as P

# address space: dcs module 0x1000, payload 0x2000, d3d11 0x3000, kernel 0x4000, graphicscore 0x5000
IMAGES = [[0x1000, 0x2000, 'visualizer.dll', 0], [0x2000, 0x3000, 'active_1.dll', 0], [0x3000, 0x4000, 'd3d11.dll', 0],
          [0x4000, 0x5000, 'ntoskrnl.exe', 0], [0x5000, 0x6000, 'graphicscore.dll', 0], [0x6000, 0x7000, 'vcruntime140.dll', 0]]
FRAMES = ['2010|', '2020|', '3010|d3d11.dll!Draw', '4010|ntoskrnl.exe!KiPageFault', '5010|graphicscore.dll!render::BaseRenderingPass::execute',
          '1010|visualizer.dll!frame', '2030|', '5020|graphicscore.dll!sub_a95b0', '5030|graphicscore.dll!edtg41::TerrainRenderable::render',
          '6010|vcruntime140.dll!memcmp']
HOOK, GB, D3D, KERNEL, EXEC, VIS, LIBC, SIMPLE, TERR, CRT = range(10)
# a return address is looked up one byte back, a leaf at its own address
NAMES = {}
for rva, n in ((0x10, 'ns::Hook'), (0x20, 'gbpass::HookBody'), (0x30, 'memcmp')):
    NAMES[rva] = NAMES[rva - 1] = [[n, 'x.h', 1]]


class Table(unittest.TestCase):
    def setUp(self):
        self.f = P.Frames({'images': IMAGES, 'frames': FRAMES}, None, NAMES)

    def test_bucket(self):
        b = lambda *s: P.bucket(self.f, list(s))
        self.assertEqual(b(HOOK, GB, EXEC, VIS), 'gbuffer')
        self.assertEqual(b(HOOK, TERR, SIMPLE, EXEC, VIS), 'flat')
        self.assertEqual(b(HOOK, SIMPLE, EXEC, VIS), 'transparent')
        self.assertEqual(b(HOOK, VIS), 'outside')
        self.assertEqual(b(KERNEL), 'no stack')

    def test_charge(self):
        c = lambda *s: P.charge(self.f, list(s))
        self.assertEqual(c(HOOK, VIS), (0, 'own'))
        self.assertEqual(c(CRT, HOOK, VIS), (1, 'crt'))
        self.assertEqual(c(LIBC, HOOK, VIS), (1, 'crt'))        # the payload's static memcmp is its caller's
        self.assertEqual(c(D3D, HOOK, VIS), (1, 'd3d'))
        self.assertEqual(c(KERNEL, D3D, HOOK, VIS), (2, 'kernel'))
        self.assertEqual(c(TERR, HOOK, VIS), (None, 'dcs'))     # DCS below a hook is never the hook's
        self.assertEqual(c(D3D, TERR, HOOK), (None, 'd3d'))

    def test_table(self):
        rows, tot, leaf = P.table(self.f, [[0, 0, [HOOK, GB, EXEC, VIS]], [0, 0, [D3D, HOOK, GB, EXEC, VIS]], [0, 0, [VIS]]])
        self.assertEqual(dict(rows[('ns::Hook', 'gbuffer')]), {'own': 1, 'd3d': 1})
        self.assertEqual((tot['gbuffer'], tot['outside'], leaf['gbuffer']['d3d']), (2, 1, 1))


class Instructions(unittest.TestCase):
    # mov rax,[rcx] ; add rdx,1 ; add rdx,2 ; lock inc [rcx] ; nop ; ret
    CODE = bytes.fromhex('488b01' '4883c201' '4883c202' 'f0ff01' '90' 'c3')

    def test_classes(self):
        self.assertEqual(H.classify(H.decode(self.CODE, 0x100)), ['call', 'load', 'other', 'lock', 'lock', 'call'])

    def test_excess(self):
        self.assertEqual(H.excess(100, 50, 1, 2), 0)     # flat block: nothing piles up
        self.assertEqual(H.excess(100, 100, 1, 2), 100)  # all of it in the class
        self.assertEqual(H.excess(100, 100, 2, 2), 0)    # nothing to compare with

    def test_leaf_without_unwind_data(self):
        # unwind data for [0, 16) and [64, 80); between them two leaf functions, each padded with int3
        img = H.Image.__new__(H.Image)
        img.f, img.s = [(0, 16), (64, 80)], [0, 64]
        a, b = bytes.fromhex('488b01c3'), bytes.fromhex('4883c2014883c202c3')
        mem = bytes([0x90]) * 16 + a.ljust(16, bytes([0xcc])) + b.ljust(32, bytes([0xcc])) + bytes([0x90]) * 16
        img.code = lambda x, y: mem[x:y]
        self.assertEqual(img.leaf(19), (16, 20))
        self.assertEqual(img.leaf(36), (32, 41))
        self.assertIsNone(img.leaf(50))  # padding is no function


if __name__ == '__main__':
    unittest.main()
