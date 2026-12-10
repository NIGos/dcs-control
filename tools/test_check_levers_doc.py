"""Tests for tools/check_levers_doc.py. Run: py -3 -I tools/test_check_levers_doc.py"""

import importlib.util
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location('check_levers_doc', os.path.join(HERE, 'check_levers_doc.py'))
cld = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cld)


class DocumentedTest(unittest.TestCase):
    def test_section_keys_in_one_cell(self):
        pairs, words = cld.documented('| x | [Model] ShadowRecorder, ShadowRecorderScope; [Suite] BenchShadow | 1 |')
        self.assertIn(('model', 'shadowrecorder'), pairs)
        self.assertIn(('model', 'shadowrecorderscope'), pairs)
        self.assertIn(('suite', 'benchshadow'), pairs)
        self.assertNotIn(('model', 'benchshadow'), pairs)
        self.assertIn('benchshadow', words)

    def test_section_does_not_leak_across_cells(self):
        pairs, _ = cld.documented('| [Model] GBufferRecorder | Records the G-buffer |')
        self.assertNotIn(('model', 'records'), pairs)

    def test_dotted_form(self):
        pairs, _ = cld.documented('See Water.SkipHiddenWater for details.')
        self.assertIn(('water', 'skiphiddenwater'), pairs)


class MissingTest(unittest.TestCase):
    def _run(self, keys, doc):
        saved = cld.all_keys
        cld.all_keys = lambda root: keys
        try:
            with tempfile.TemporaryDirectory() as d:
                path = os.path.join(d, 'LEVERS.md')
                with open(path, 'w', encoding='utf-8') as f:
                    f.write(doc)
                return cld.missing_keys(d, path)
        finally:
            cld.all_keys = saved

    def test_qualified_key_needs_its_section(self):
        keys = {('DcsQvCull', 'Model', 'PassFlush', True)}
        self.assertEqual(self._run(keys, '| [Suite] PassFlush |'), [('DcsQvCull', 'Model', 'PassFlush', True)])
        self.assertEqual(self._run(keys, '| [Model] PassFlush |'), [])

    def test_name_only_key(self):
        keys = {('Ofxr', 'ofxr', 'busy_wait_us', False)}
        self.assertEqual(len(self._run(keys, 'nothing here')), 1)
        self.assertEqual(self._run(keys, '| busy_wait_us |'), [])

    def test_ignore_list(self):
        keys = {('Cheeky', 'Cheeky', 'SchemaVersion', True), ('AudioTest', 'AudioTest', 'Seed', True)}
        self.assertEqual(self._run(keys, ''), [])
        for reason in cld.IGNORED.values():
            self.assertTrue(reason.strip(), 'every ignored key needs a reason')

    def test_duplicates_collapse(self):
        keys = {('DcsQvCull', 'Model', 'X', True), ('App', 'Model', 'X', True)}
        self.assertEqual(len(self._run(keys, '')), 1)


class LinkTest(unittest.TestCase):
    MEAS = '# Ledger\n\n## Shipped GO\n\n| <a id="split-filter"></a>Split filter | x |\n'

    def test_row_and_heading_anchors_resolve(self):
        doc = '[a](MEASUREMENTS.md#split-filter) [b](MEASUREMENTS.md#shipped-go)'
        self.assertEqual(cld.broken_links(doc, self.MEAS), [])

    def test_unknown_anchor_is_reported_once(self):
        doc = '[a](MEASUREMENTS.md#gone) [b](MEASUREMENTS.md#gone) [c](MEASUREMENTS.md#split-filter)'
        self.assertEqual(cld.broken_links(doc, self.MEAS), ['gone'])

    def test_heading_anchor(self):
        self.assertEqual(cld.heading_anchor(' Not resolved / parked / invalid'), 'not-resolved--parked--invalid')
        self.assertEqual(cld.heading_anchor(' NO-GO (strong evidence)'), 'no-go-strong-evidence')


class RepoTest(unittest.TestCase):
    def test_extractors_find_keys(self):
        comps = {c for c, _, _, _ in cld.all_keys(cld.ROOT)}
        for c in ('DcsQvCull', 'Ofxr', 'Cheeky', 'QuadViews', 'PupilShift', 'CpuOpt'):
            self.assertIn(c, comps)

    def test_levers_doc_is_complete(self):
        doc = os.path.join(cld.ROOT, 'docs', 'LEVERS.md')
        self.assertEqual(cld.missing_keys(cld.ROOT, doc), [])

    def test_levers_verdict_links_resolve(self):
        docs = os.path.join(cld.ROOT, 'docs')
        self.assertEqual(cld.broken_links(cld.read(os.path.join(docs, 'LEVERS.md')),
                                          cld.read(os.path.join(docs, 'MEASUREMENTS.md'))), [])


if __name__ == '__main__':
    unittest.main()
