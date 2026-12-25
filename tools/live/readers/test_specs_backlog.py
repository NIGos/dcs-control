"""Synthetic tests of the Backlog logcheck spec (2026-12-12) specs/q14_gbrec_verify.json, read by readout_logcheck.py
on logs written with the engine's format strings (gb_rec.h's verify report lines and Disable). No flight needed.
  py -3 -I tools/live/readers/test_specs_backlog.py"""
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_logcheck as lc  # noqa: E402

SPECS = os.path.join(HERE, 'specs')
DCS_FLY = '2026-12-12 10:00:51.875 INFO    DcsQvCull (Main): rig autostart: flying (model time 3.0 s)\n'


Q14_GOOD = '\n'.join([
    '10:01:20.000   gbuffer recorder suite world verify: stock vs stock 3 (0 differ), stock vs recorded 9 (0 differ), '
    '0 of 18874368 texels/samples differ; 0 not compared, 0 errors; state after Execute differs 0 of 12',
    '10:01:20.000   gbuffer recorder suite world verify control: same-frame stock control 9 (1 differ, 120 pixels); '
    'stock vs recorded before it 1 differ (120 texels), inside stock\'s own variation 120 texels (matching neither '
    'stock run 0); unexplained compares in a row max 0 (latch at 3)',
    '10:02:20.000   gbuffer recorder suite cockpit verify: stock vs stock 3 (0 differ), stock vs recorded 6 (0 '
    'differ), 0 of 9437184 texels/samples differ; 0 not compared, 0 errors; state after Execute differs 0 of 8', ''])


class Case(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = self._tmp.name

    def read(self, spec, arm, files):
        d = os.path.join(self.root, 'run', 'rig', arm)
        os.makedirs(d)
        for rel, text in files.items():
            with open(os.path.join(d, rel), 'w', encoding='utf-8', newline='') as fh:
                fh.write(text)
        out = os.path.join(self.root, 'out')
        os.makedirs(out, exist_ok=True)
        self.assertEqual(lc.main(['--spec', os.path.join(SPECS, spec), '--run', os.path.join(self.root, 'run'),
                                  '--out', out]), 0)
        name = spec[:-5]
        with open(os.path.join(out, 'readout-logcheck-%s.json' % name), encoding='utf-8') as fh:
            return json.load(fh)

    @staticmethod
    def states(doc):
        return {a['id']: a['state'] for a in doc['assertions']}


class Q14Test(Case):
    def q14(self, mod, dcs=DCS_FLY):
        return self.read('q14_gbrec_verify.json', 'q14_gbv_1212-1000', {'DcsQvCull.log': mod, 'dcs.log': dcs})

    def test_pass(self):
        doc = self.q14(Q14_GOOD)
        self.assertEqual(doc['verdict'], 'PASS', doc['assertions'])

    def test_recorded_difference_fails(self):
        st = self.states(self.q14(Q14_GOOD.replace('stock vs recorded 6 (0 differ)', 'stock vs recorded 6 (2 differ)')))
        self.assertEqual(st['recorded_exact'], 'FAIL')

    def test_latch_and_state_fail(self):
        mod = Q14_GOOD.replace('state after Execute differs 0 of 8', 'state after Execute differs 1 of 8') + \
            '10:03:00.000 gbuffer recorder: disabled for this session (verify: unexplained differences in 3 compares)\n'
        st = self.states(self.q14(mod))
        self.assertEqual((st['state_after_execute'], st['no_latch']), ('FAIL', 'FAIL'))

    def test_no_compare_fails(self):
        mod = Q14_GOOD.replace('stock vs recorded 9 (0', 'stock vs recorded 0 (0').replace('stock vs recorded 6 (0',
                                                                                            'stock vs recorded 0 (0')
        self.assertEqual(self.states(self.q14(mod))['verify_compared'], 'FAIL')

    def test_stock_variation_is_report(self):
        doc = self.q14(Q14_GOOD.replace('stock vs stock 3 (0 differ)', 'stock vs stock 3 (1 differ)'))
        self.assertEqual(doc['verdict'], 'PASS')
        self.assertEqual(self.states(doc)['stock_reproducible'], 'FAIL')

    def test_not_flown_is_no_data(self):
        self.assertEqual(self.q14(Q14_GOOD, dcs='menu\n')['verdict'], 'NO DATA')


if __name__ == '__main__':
    unittest.main()
