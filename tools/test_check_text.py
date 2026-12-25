"""Tests for tools/check_text.py. Run: py -3 -I tools/test_check_text.py"""
import contextlib
import importlib.util
import io
import os
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location('check_text', os.path.join(HERE, 'check_text.py'))
check_text = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(check_text)


class CheckText(unittest.TestCase):
    def found(self, name, text):
        with tempfile.TemporaryDirectory() as root:
            with open(os.path.join(root, 'file'), 'w', encoding='utf-8', newline='\n') as f:
                f.write(text)
            on_disk = os.path.join(root, 'file' + os.path.splitext(name)[1])
            os.replace(os.path.join(root, 'file'), on_disk)
            return list(check_text.problems({name: on_disk}, check_text.with_folders([name, 'docs/b.md'])))

    def test_python(self):
        self.assertEqual(self.found('a.py', 'x = 1\n'), [])
        self.assertIn('a.py:2:', self.found('a.py', 'x = 1\nif x\n')[0])

    def test_json(self):
        self.assertEqual(self.found('a.json', '\ufeff{"a": 1}'), [])
        self.assertEqual(len(self.found('a.json', '{"a": 1,}')), 1)

    def test_powershell(self):
        self.assertEqual(self.found('a.ps1', "if (1) { 'x' }\n"), [])
        self.assertIn('a.ps1:1', self.found('a.ps1', "if (1) { 'x'\n")[0])

    def test_links(self):
        self.assertEqual(self.found('a.md', '[self](a.md#top) [web](https://example.org/x) [part](#top) `[code](no.md)`\n'), [])
        self.assertEqual(self.found('docs/a.md', '[beside](b.md) [folder](../docs) [up](../docs/b.md#x)\n'), [])
        self.assertEqual(self.found('a.md', 'x\n[gone](no/such.md#a)\n'), ['a.md:2: link to no/such.md: no such file in the repository'])

    def test_conflict_marker(self):
        self.assertEqual(self.found('a.txt', '=======\nheading\n'), [])
        for name in 'a.cs', 'a.rs', 'CMakeLists.txt', 'native/ofxr/source/a.md':
            self.assertEqual(self.found(name, 'x\n' + '<' * 7 + ' HEAD\n[gone](no.md)\n')[0], name + ':2: merge conflict marker')
        self.assertEqual(self.found('native/ofxr/source/a.md', '[gone](no.md)\n'), [], 'upstream files are not ours to mend')

    def test_javascript(self):
        self.assertEqual(self.found('a.js', 'const a = 1;\n'), [])
        if check_text.shutil.which('node'):
            self.assertIn('a.js:2: SyntaxError', self.found('a.js', 'const a = 1;\nconst = 2;\n')[0])


class Staged(unittest.TestCase):
    """What the commit will hold is checked, not what lies on disk."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = folder.name
        self.git('init', '-q')
        self.write('b.md', 'b\n')
        self.write('a.md', '[b](b.md)\n')
        self.git('add', '.')
        self.git('-c', 'user.name=t', '-c', 'user.email=t', 'commit', '-qm', 'first')

    def git(self, *args):
        subprocess.run(['git', '-C', self.root, '-c', 'core.autocrlf=false', *args], check=True, capture_output=True)

    def write(self, name, text):
        with open(os.path.join(self.root, name), 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)

    def staged(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = check_text.main(['--root', self.root, '--staged'])
        return code, out.getvalue()

    def test_index_not_disk(self):
        self.write('a.py', 'if x\n')
        self.git('add', 'a.py')
        self.write('a.py', 'x = 1\n')
        self.assertIn('a.py:1:', self.staged()[1], 'mended on disk, broken in the commit')
        self.git('add', 'a.py')
        self.write('a.py', 'if x\n')
        self.assertEqual(self.staged()[0], 0, 'broken on disk, fine in the commit')

    def test_moved_page(self):
        self.write('c.py', 'x = 1\n')
        self.git('add', 'c.py')
        self.assertEqual(self.staged()[0], 0)
        self.git('mv', 'b.md', 'd.md')
        self.assertIn('a.md:1: link to b.md', self.staged()[1])


if __name__ == '__main__':
    unittest.main()
