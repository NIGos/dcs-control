"""Tests for tools/ratchet.py, on small made-up repositories. Run: py -3 -I tools/test_ratchet.py"""
import contextlib
import importlib.util
import io
import os
import re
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
| Other words | F | [flown 2026-12-01: arms, does nothing](M.md#f) | dev-only |
| Said why | G | [flown 2026-12-01: arms, does nothing](M.md#g) | dev-only: Q9 flies it again |
| Not flown | H | - | dev-only |
| Instrument | I | [0.2 ms a copy](M.md#i) | diagnostic |
| An option | E | [KILL 2026-12-01](M.md#e) | shipped (option, off; off is stock) |
"""


class Ratchet(unittest.TestCase):
    def setUp(self):
        self._dir = tempfile.TemporaryDirectory()
        self.root = self._dir.name
        self.addCleanup(self._dir.cleanup)
        subprocess.run(['git', 'init', '-q', self.root], check=True)
        self.write('docs/LEVERS.md', '')
        self.write(ratchet.MODULE + 'CMakeLists.txt', 'add_library(P src/main.cpp)  # not src/old.cpp\nadd_executable(T test/test_main.cpp test/part_${part}.cpp)\n')
        self.write(ratchet.ENGINE + 'main.cpp', '#include "sub/used.h"\n')
        self.write(ratchet.ENGINE_TESTS + 'test_main.cpp', '#include "../src/main.cpp"\n')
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
        limit, slack = ratchet.SIZE_LIMIT, ratchet.SIZE_SLACK
        self.write('src/big.cs', 'x\n' * (limit + slack))
        self.assertEqual(self.run_it()[0], 0, 'a fix does not wait for a split')
        self.write('src/big.cs', 'x\n' * (limit + 200))
        code, out = self.run_it()
        self.assertEqual(code, 1)
        self.assertIn('src/big.cs', out)
        self.assertEqual(self.run_it('--accept', 'size', 'src/big.cs', 'one table')[0], 0)
        self.write('src/big.cs', 'x\n' * (limit + 200 + slack))
        self.assertEqual(self.run_it()[0], 0, 'a small growth passes')
        self.assertEqual(self.run_it('--update')[0], 0)
        self.assertEqual(ratchet.load(self.root)[('size', 'src/big.cs')], (limit + 200, 'one table'), 'the record never rises by itself')
        self.write('src/big.cs', 'x\n' * (limit + 201 + slack))
        self.assertEqual(self.run_it()[0], 1)
        self.write('src/big.cs', 'x\n')
        self.assertEqual(self.run_it('--update')[0], 0)
        self.assertNotIn(('size', 'src/big.cs'), ratchet.load(self.root), 'a split file leaves the record')

    def test_not_ours_has_no_size(self):
        self.write('native/a/third_party/lib.c', 'x\n' * 9000)
        self.assertEqual(self.run_it()[0], 0)

    def test_upstream_files(self):
        self.write('native/ofxr/source/a.cpp', 'x\n' * 9000)
        self.write('native/ofxr/source/b/c.cpp', 'x\n' * 9000)
        self.write('native/ofxr/source/small.cpp', 'x\n')
        self.assertIn('a file of its own', self.run_it()[1])
        self.assertEqual(self.run_it('--accept', 'size', 'native/ofxr/source/*', 'upstream file, changed')[0], 0)
        self.assertEqual(sorted(i for r, i in ratchet.load(self.root)), ['native/ofxr/source/a.cpp', 'native/ofxr/source/b/c.cpp'])
        self.assertEqual(self.run_it()[0], 0)

    def test_rejected(self):
        self.write('docs/LEVERS.md', LEVERS)
        code, out = self.run_it()
        self.assertEqual(code, 1)
        found = {name for name in re.findall(r'^\| ([^|]+) \|', LEVERS, re.M) if ' %s (1)' % name in out}
        self.assertEqual(found, {'Peer one', 'Rejected one', 'Other words'})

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
        self.write(ratchet.ENGINE + 'old.cpp', '')
        self.write(ratchet.ENGINE_TESTS + 'part_one.cpp', '#include "one_test.h"\n#include "lost.h"\n')
        self.write(ratchet.ENGINE_TESTS + 'one_test.h', '')
        self.write(ratchet.ENGINE_TESTS + 'forgotten_test.h', '')
        code, out = self.run_it()
        self.assertEqual(code, 1)
        found = [l.split()[2].rpartition('/')[2] for l in out.splitlines() if l.startswith('WORSE')]
        self.assertEqual(found, ['lost.h', 'old.cpp', 'forgotten_test.h'], 'a test includes lost.h, the module does not')

    def test_staged(self):
        def git(*args):
            subprocess.run(['git', '-C', self.root, '-c', 'user.name=t', '-c', 'user.email=t', *args], check=True, capture_output=True)
        big = 'x\n' * 2000
        self.write('src/old.cs', big)
        self.write('src/a.cs', 'x\n')
        git('add', '.')
        git('commit', '-qm', 'one')
        self.write('src/untracked.cs', big)
        self.write('src/a.cs', 'x\nx\n')
        git('add', 'src/a.cs')
        self.assertEqual(self.run_it('--staged')[0], 0, "someone's new file and what was too big before do not stop this commit")
        self.assertEqual(self.run_it()[0], 1)
        self.write('src/a.cs', big)
        self.assertEqual(self.run_it('--staged')[0], 0, 'big on disk, not in the commit')
        git('add', 'src/a.cs')
        self.write('src/a.cs', 'x\n')
        code, out = self.run_it('--staged')
        self.assertEqual((code, out.count('WORSE')), (1, 1))
        self.assertIn('src/a.cs', out)

    def test_record(self):
        self.assertEqual(self.run_it('--start')[0], 2, 'only once')
        self.assertEqual(self.run_it('--accept', 'size', 'no/such.cs', 'x')[0], 2)
        self.write('src/big.cs', 'x\n' * 2000)
        self.assertEqual(self.run_it('--accept', 'size', 'src/big.cs', ' ')[0], 2, 'a reason is asked')
        self.write('tools/ratchet.txt', 'size\tsrc/big.cs\t1900\tone table\nsize\tsrc/big.cs\t1700\n')
        self.assertEqual(ratchet.load(self.root)[('size', 'src/big.cs')], (1900, 'one table'), 'two branches changed the line')
        self.write('tools/ratchet.txt', 'size\tx\tmany\n')
        with self.assertRaises(ValueError):
            self.run_it()


if __name__ == '__main__':
    unittest.main()
