"""Tests for tools/ratchet.py, on small made-up repositories. Run: py -3 -I tools/test_ratchet.py"""
import contextlib
import importlib.util
import io
import os
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location('ratchet', os.path.join(HERE, 'ratchet.py'))
ratchet = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ratchet)

LEVERS = """# Levers
| Lever | Keys | Verdict | Status |
|---|---|---|---|
| Kept one | A | [NO-GO 2026-12-01: +0.1 ms](M.md#a) | dev-only; kept: another lever reads it |
| Rejected one | B | [NO-GO 2026-12-01: +0.1 ms](M.md#b) | dev-only |
| Peer one | C | [peer: exact, no gain (2.9.30)](M.md#c) | dev-only |
| Won | D | [GO 2026-12-01: before NO-GO](M.md#d) | dev-only: waits |
| An option | E | [KILL 2026-12-01](M.md#e) | shipped (option, off; off is stock) |
"""


class Ratchet(unittest.TestCase):
    def setUp(self):
        self._dir = tempfile.TemporaryDirectory()
        self.root = self._dir.name
        self.addCleanup(self._dir.cleanup)
        subprocess.run(['git', 'init', '-q', self.root], check=True)
        self.write('docs/LEVERS.md', '')
        for unit in ratchet.ENGINE_UNITS:
            self.write(ratchet.ENGINE + unit, '#include "sub/used.h"\n')
        self.write(ratchet.ENGINE + 'sub/used.h', '#include "beside.h"\n')
        self.write(ratchet.ENGINE + 'sub/beside.h', '')
        self.assertEqual(self.run_it('--start')[0], 0)
        self.assertEqual(self.run_it()[0], 0)

    def write(self, path, text):
        full = os.path.join(self.root, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)

    def run_it(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = ratchet.main(['--root', self.root, *args])
        return code, out.getvalue()

    def test_size(self):
        self.write('src/big.cs', 'x\n' * (ratchet.SIZE_LIMIT + 1))
        code, out = self.run_it()
        self.assertEqual(code, 1)
        self.assertIn('src/big.cs', out)
        self.assertEqual(self.run_it('--accept', 'size', 'src/big.cs', 'one table')[0], 0)
        self.write('src/big.cs', 'x\n' * (ratchet.SIZE_LIMIT + 1 + ratchet.SIZE_SLACK))
        self.assertEqual(self.run_it()[0], 0, 'a small growth passes')
        self.assertEqual(self.run_it('--update')[0], 0)
        self.assertEqual(ratchet.load(self.root)[('size', 'src/big.cs')], (ratchet.SIZE_LIMIT + 1, 'one table'), 'the record never rises by itself')
        self.write('src/big.cs', 'x\n' * (ratchet.SIZE_LIMIT + 2 + ratchet.SIZE_SLACK))
        self.assertEqual(self.run_it()[0], 1)
        self.write('src/big.cs', 'x\n')
        self.assertEqual(self.run_it('--update')[0], 0)
        self.assertNotIn(('size', 'src/big.cs'), ratchet.load(self.root), 'a split file leaves the record')

    def test_not_ours_has_no_size(self):
        self.write('native/a/third_party/lib.c', 'x\n' * 9000)
        self.write('patches/cheeky/x.cpp', 'x\n' * 9000)
        self.assertEqual(self.run_it()[0], 0)

    def test_rejected(self):
        self.write('docs/LEVERS.md', LEVERS)
        code, out = self.run_it()
        self.assertEqual(code, 1)
        self.assertEqual(sorted(l.split('  ')[0][15:].split(' (')[0].strip() for l in out.splitlines() if l.startswith('WORSE')), ['Peer one', 'Rejected one'])

    def test_unused(self):
        self.write('tools/a/one.py', '')
        self.write('tools/a/two.py', 'import one\n')
        self.write('tools/a/README.md', 'Run `two.py`.\n')
        self.write('tools/a/prog.cpp', '')
        self.write('tools/a/build.ps1', "foreach ($n in 'prog') { }\n")
        self.write('tools/a/test_two.py', '')
        self.write('tools/live/rig/flights/fly.ps1', '')
        code, out = self.run_it()
        self.assertEqual([l for l in out.splitlines() if l.startswith('WORSE') and 'build.ps1' not in l], [])
        self.write('tools/a/lost.py', '# lost.py names itself\n')
        self.assertIn('tools/a/lost.py', self.run_it()[1])

    def test_unbuilt(self):
        self.write(ratchet.ENGINE + 'lost.h', '')
        code, out = self.run_it()
        self.assertEqual(code, 1)
        self.assertIn('lost.h', out)
        self.assertNotIn('beside.h', out)

    def test_patches(self):
        for n in range(ratchet.PATCH_SLACK):
            self.write('patches/quadviews/%04d-x.patch' % n, '')
        self.assertEqual(self.run_it()[0], 0)
        self.write('patches/quadviews/9999-x.patch', '')
        self.assertEqual(self.run_it()[0], 1)

    def test_record(self):
        self.assertEqual(self.run_it('--start')[0], 2, 'only once')
        self.assertEqual(self.run_it('--accept', 'size', 'no/such.cs', 'x')[0], 2)
        self.assertEqual(self.run_it('--accept', 'patches', 'patches/quadviews/', ' ')[0], 2)
        self.write('tools/ratchet.txt', 'size\tx\tmany\n')
        with self.assertRaises(ValueError):
            self.run_it()


if __name__ == '__main__':
    unittest.main()
