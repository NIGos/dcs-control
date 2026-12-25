"""Tests for tools/check_text.py. Run: py -3 -I tools/test_check_text.py"""
import importlib.util
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location('check_text', os.path.join(HERE, 'check_text.py'))
check_text = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(check_text)


class CheckText(unittest.TestCase):
    def found(self, name, text):
        with tempfile.TemporaryDirectory() as root:
            with open(os.path.join(root, name), 'w', encoding='utf-8', newline='\n') as f:
                f.write(text)
            return list(check_text.problems(root, [name]))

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
        self.assertEqual(self.found('a.md', 'x\n[gone](no/such.md#a)\n'), ['a.md:2: link to no/such.md: no such file'])

    def test_conflict_marker(self):
        self.assertEqual(self.found('a.txt', '=======\nheading\n'), [])
        self.assertEqual(self.found('a.cs', 'x\n' + '<' * 7 + ' HEAD\n'), ['a.cs:2: merge conflict marker'])


if __name__ == '__main__':
    unittest.main()
