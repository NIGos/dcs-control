"""Offline tests of readout_water_heavy.py's own rules (6: found by content, 7: the CPU-bound gate and its precedence); the
water engine is readout_water.py's. Run only in a lane gap (no quiet.lock, DCS closed):
  py -3 -I test_readout_water_heavy.py   (from this folder)"""
import datetime as dt
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_water_heavy as wh  # noqa: E402

T0 = dt.datetime(2026, 12, 10, 21, 0, 0)


def at(s):
    return T0 + dt.timedelta(seconds=s)


HOOK = ('water merge: hook in at Visualizer+0xcb6e0 (patched; found by content: TerrainParser add +0x12cd80, 2 calls, camera '
        'layout learnt)')
OLD_HOOK = 'water merge: hook in at Visualizer+0xcb6e0 (patched; DCS 2.9.32.30490 checked byte for byte)'


def perf(cpu, n=2):
    return f'perf: fps=44.1 verdict=CPU 44.1 fps = 88/2 ({n - cpu} s GPU, {cpu} CPU, 0 capped, 0 mixed of {n})'


class Content(unittest.TestCase):
    def test_found_by_content(self):
        p, i = wh.content_check([(at(0), HOOK)])
        self.assertEqual(p, [])
        self.assertTrue(i)

    def test_old_stamp_payload(self):
        p, _ = wh.content_check([(at(0), OLD_HOOK)])
        self.assertTrue(p and 'found by content' in p[0])

    def test_refused(self):
        p, _ = wh.content_check([(at(0), 'resolve: water merge off: vis.terrainParser.sampleAdd Changed: hash (Visualizer.dll 0x6b127d20)')])
        self.assertTrue(p and 'refused' in p[0])


class Share(unittest.TestCase):
    def test_share(self):
        tl = [(at(k * 2), perf(2 if k < 15 else 0)) for k in range(20)]
        sh, n = wh.cpu_share(tl, [(at(0), at(38))])
        self.assertEqual(n, 40)
        self.assertAlmostEqual(sh, 0.75)

    def test_outside_spans_ignored(self):
        sh, n = wh.cpu_share([(at(100), perf(2))], [(at(0), at(50))])
        self.assertIsNone(sh)
        self.assertEqual(n, 0)


class Precedence(unittest.TestCase):
    """Rule 7's precedence: a gate failure turns GO / NOT RESOLVED / a timing NO-GO into INVALID; KILL, NOT EXACT and an
    image NO-GO stand."""

    def run_with(self, st, xs, notes, gate_problem=True):
        saved = (wh._read_item, wh.rb.timed, wh.rb.lines, wh.rb.qvlog, wh.rb.marks, wh.rb.block_windows, wh.aa_gate)
        try:
            wh._read_item = lambda c: (st, xs, list(notes), ['arm'])
            wh.rb.qvlog = lambda arm: ''
            wh.rb.lines = lambda p: []
            wh.rb.timed = lambda arm, ls: [(at(0), HOOK)]
            wh.rb.marks = lambda arm: []
            wh.rb.block_windows = lambda mk, rx, settle: ([('aa 1', '1', at(0), at(40), at(0)), ('aa 2', '2', at(45), at(85), at(45))]
                                                          if rx == wh.rw.AA_RX else [])
            wh.aa_gate = lambda arm, tl, spans: ((['not CPU-bound: CPU share 0.40 of 40 A/A perf verdict seconds'], [])
                                                 if gate_problem else ([], ['ok']))
            return wh.read_item(None)[0]
        finally:
            (wh._read_item, wh.rb.timed, wh.rb.lines, wh.rb.qvlog, wh.rb.marks, wh.rb.block_windows, wh.aa_gate) = saved

    def test_go_needs_the_gate(self):
        self.assertEqual(self.run_with('GO', 'EXACT', []), 'INVALID')
        self.assertEqual(self.run_with('GO', 'EXACT', [], gate_problem=False), 'GO')

    def test_timing_nogo_needs_the_gate(self):
        self.assertEqual(self.run_with('NO-GO', 'EXACT', ['the merge makes the frame slower']), 'INVALID')

    def test_correctness_and_exit_stand(self):
        self.assertEqual(self.run_with('NO-GO', 'NOT EXACT', []), 'NO-GO')
        self.assertEqual(self.run_with('NO-GO', 'EXACT', ['the picture with the merge differs from the stock one beyond the noise']), 'NO-GO')
        self.assertEqual(self.run_with('KILL', 'EXACT', []), 'KILL')


class Wiring(unittest.TestCase):
    def test_engine_patched(self):
        self.assertEqual((wh.rw.ITEM, wh.rw.ARM, wh.rw.MISSION, wh.rw.MIN_PAIRS), ('wmheavy', 'wmh', 'heavy_germany_f4.miz', 8))
        self.assertIs(wh.rw.read_item, wh.read_item)


if __name__ == '__main__':
    unittest.main(verbosity=2)
