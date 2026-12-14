"""Synthetic tests of readout_gpumap.py (no flight needed): DcsQvCull.log windows written with the engine's format
strings (native/dcsqvcull/src/gpu_pass_timing.h Report / ReportStats) and the rig's marks.tsv.
  py -3 -I tools/live/readers/test_readout_gpumap.py"""
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_gpumap as gm  # noqa: E402

KINDS = [  # name, GPU ms, calls / frame
    ('GBufferPassData', 6.0, 12.0), ('PassData', 5.6, 20.0), ('CascadeShadowPassData (shadow)', 3.7, 4.0),
    ('SimplePassData', 2.3, 52.0), ('TerrainModule', 0.77, 5.0), ('LightingPassData', 0.26, 4.0)]


def window(ts, frames=215, gb=(1.9, 1.9, 1.15, 1.1), dlss=(0.16, 0.17, 2.33, 2.34), px=(1.14, 1.15, 3.76, 3.76),
           scale=1.0, unnamed=(), drop_rows=0):
    """One suite report's tables, as the engine logs them (each line after an HH:MM:SS.mmm stamp). unnamed: rows with a
    blank name column, (position among the per-kind rows, GPU ms, calls / frame), as 2.9.33 logs them (2026-12-12/14:
    first row blank, 7.8-17.9 ms); drop_rows: leave the last N per-kind rows out (announced total and count kept)."""
    rows = [(n, ms * scale, c) for n, ms, c in KINDS]
    for pos, ms, c in sorted(unnamed, key=lambda x: -x[0]):
        rows.insert(pos, ('', ms * scale, c))
    L = []
    L.append('  gpu passes: %d frames read of %d measured (disjoint 0, truncated 0, dropped unread 0, missing 0), '
             'unmatched pass events 0, passes on other threads 0' % (frames, frames + 2))
    L.append('  gpu passes: render-thread cost of the queries and boundary hooks 0.824 ms/frame; d3d11 context-table '
             'rewrites taken back 150.1/frame at boundaries, 1.6/frame after a call; xrEndFrame calls 1.00/frame (0 '
             'inside a pass)')
    L.append('  gpu frame: period %.2f ms (p95 23.91), passes span 22.88 ms (p95 23.46), of which between top-level '
             'passes 2.038 ms (p95 2.482, GPU idle or work issued outside passes)' % (23.3 * scale))
    L.append('  gpu frame: last pass end -> xrEndFrame 0.000 ms, xrEndFrame wrapper (QVFR + runtime) 0.367 ms (p95 '
             '0.560), xrEndFrame end -> next frame\'s first pass 0.076 ms (p95 0.032)')
    total = sum(r[1] for r in rows)
    L.append('  gpu passes: %.2f ms/frame exclusive GPU time in passes, %d kinds (CPU: pass_timing, render thread, '
             'measured with these hooks on)' % (total, len(rows)))
    L.append('    %-44s %8s %7s %8s %7s %8s %8s' % ('pass kind', 'GPU ms', 'p95', 'incl', 'calls', 'ms/call', 'CPU ms'))
    for n, ms, c in rows[:len(rows) - drop_rows]:
        L.append('    %-44.44s %8.3f %7.3f %8.3f %7.1f %8.4f %8.3f' % (n, ms, ms * 1.1, ms, c, ms / c,
                                                                     0.6 * ms if not n else 0.5))
    L.append('  gpu passes by call order within the frame (exclusive GPU ms per frame; kinds with several calls, '
             '>= 0.05 ms):')
    for _ in unnamed:
        L.append('    %-36.36s%s' % ('', ''.join(' #%d %.3f*' % (i, 0.01) for i in range(24))))
    g =''.join(' #%d %.3f' % (i, (gb[i // 3] if i % 3 == 1 else 0.05) * scale) for i in range(12))
    L.append('    %-36.36s%s' % ('GBufferPassData', g))
    L.append('    %-36.36s%s' % ('LightingPassData', ''.join(' #%d %.3f' % (i, 0.065 * scale) for i in range(4))))
    L.append('    %-36.36s%s' % ('CascadeShadowPassData (shadow)', ' #0 1.052 #1 0.690 #2 0.876 #3 1.107'))
    L.append('    (* = that call happened in fewer than 90% of the frames)')
    L.append('  PassData calls >= 0.02 ms: full RTTI name, then image pointers in the pass object (+offset=module+RVA; '
             '+offset->: the vtable of an object it points to):')
    for v in range(4):
        L.append('    #%-2d %.3f ms: .?AV?$TBaseRenderingPassWithData@UPassData@?1??addDLSSPass@@ name "DLSSPass" '
                 '+0x0=SceneRenderer.dll+0x51f48' % (v * 5 + 3, dlss[v] * scale))
    L.append('  SimplePassData calls >= 0.02 ms: full RTTI name, then image pointers in the pass object '
             '(+offset=module+RVA; +offset->: the vtable of an object it points to):')
    for v in range(4):
        L.append('    #%-2d %.3f ms: .?AV?$TBaseRenderingPassWithData@USimplePassData@@ name "TransparentPass" '
                 '+0x0=SceneRenderer.dll+0x1' % (v * 9 + 19, 0.2 * scale))
    L.append('  pipeline statistics: %d frames (0 late, 0 passes over the 256-pair limit); outermost passes, '
             'millions per frame (samples = depth/stencil-passing samples, all bound targets):' % frames)
    L.append('    %-44s %9s %9s %9s %9s %9s %9s' % ('pass kind', 'IA prims', 'VS inv', 'raster', 'PS inv', 'samples',
                                                    'CS inv'))
    for _ in unnamed:
        L.append('    %-44.44s %9.3f %9.3f %9.3f %9.3f %9.3f %9.3f' % ('', 49.372, 88.163, 33.474, 105.009, 97.006, 36.297))
    L.append('    %-44.44s %9.3f %9.3f %9.3f %9.3f %9.3f %9.3f' % ('GBufferPassData', 37.7, 67.9, 25.2, 8.4, 6.4, 0.8))
    L.append('  pipeline statistics per call (millions per call; kinds with several calls and >= 0.1 M PS or samples):')
    for v in range(4):
        L.append('    %-30.30s #%-2d IA %8.3f VS %8.3f raster %8.3f PS %8.3f samples %8.3f'
                 % ('PassData', v * 5 + 2, 0.0, 0.0, 0.0, px[v], px[v]))
    return ['%s %s' % (ts, x) for x in L]


def mark(t, label):
    return '2026-12-12T%s\t1\t%s\n' % (t, label)


class GpuMapTest(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = self._tmp.name

    def arm(self, wins, marks, name='gpumap_map_1212-1000_off'):
        d = os.path.join(self.root, 'run', 'rig', name)
        os.makedirs(d)
        with open(os.path.join(d, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
            fh.write('10:00:00.000 DcsQvCull loader started\n')
            for w in wins:
                fh.write('\n'.join(w) + '\n10:59:00.000 ==== suite finished ====\n')
        with open(os.path.join(d, 'marks.tsv'), 'w', encoding='utf-8') as fh:
            fh.write('time\tqpc\tlabel\n' + ''.join(mark(t, lab) for t, lab in marks))
        return d

    def read(self, *extra):
        out = os.path.join(self.root, 'out')
        rc = gm.main(['--run', os.path.join(self.root, 'run'), '--out', out] + list(extra))
        self.assertEqual(rc, 0)
        with open(os.path.join(out, 'readout-gpumap.json'), encoding='utf-8') as fh:
            doc = json.load(fh)
        with open(os.path.join(out, 'readout-gpumap.md'), encoding='utf-8') as fh:
            return doc, fh.read()

    MARKS = [('10:01:00.000', 'map f1'), ('10:03:00.000', 'map f1'), ('10:05:00.000', 'map f2')]

    def test_complete_map_views_and_groups(self):
        self.arm([window('10:01:30.000'), window('10:03:30.000', scale=1.02), window('10:05:30.000', scale=0.8)],
                 self.MARKS)
        doc, md = self.read()
        self.assertEqual(doc['verdict'], 'COMPLETE')
        f1 = doc['names']['map f1']
        self.assertEqual(f1['focus'], [2, 3])
        self.assertTrue(any('pair within 10 %: yes' in c for c in f1['checks']), f1['checks'])
        self.assertAlmostEqual(f1['groups']['DLSS (DLSSPass calls)'], (0.16 + 0.17 + 2.33 + 2.34) * 1.01, places=3)  # mean of 1.00, 1.02
        self.assertAlmostEqual(f1['groups']['G-buffer'], 6.0 * 1.01, places=3)
        # per view: G-buffer calls 3 per view, DLSS and TransparentPass by name; cascades stay shared
        self.assertAlmostEqual(f1['per_view']['2']['PassData "DLSSPass"'], 2.33, places=3)
        self.assertAlmostEqual(f1['per_view']['0']['GBufferPassData'], 1.9 + 0.1, places=3)
        self.assertNotIn('CascadeShadowPassData (shadow)', f1['per_view']['0'])
        self.assertIn('| 2 focus L |', md)
        self.assertIn('map f2', doc['names'])

    def test_one_window_per_name_is_partial(self):
        self.arm([window('10:01:30.000'), window('10:05:30.000')], [self.MARKS[0], self.MARKS[2]])
        self.assertEqual(self.read()[0]['verdict'], 'PARTIAL')

    def test_spread_over_5_percent_is_partial(self):
        self.arm([window('10:01:30.000'), window('10:01:40.000', scale=1.2)], self.MARKS[:1])
        self.assertEqual(self.read()[0]['verdict'], 'PARTIAL')

    def test_short_window_is_not_usable(self):
        self.arm([window('10:01:30.000'), window('10:03:30.000', frames=40)], self.MARKS)
        doc, md = self.read()
        self.assertEqual(doc['verdict'], 'PARTIAL')
        self.assertIn('no: 40 frames read (need 100)', md)
        self.assertEqual(doc['names']['map f1']['windows'], 1)

    def test_unpaired_views_not_confirmed(self):
        self.arm([window('10:01:30.000', px=(1.14, 2.0, 3.76, 3.76))], self.MARKS[:1])
        doc, _ = self.read()
        self.assertIn('view order not confirmed', doc['names']['map f1']['checks'])

    def test_focus_by_pixels_without_dlss(self):
        self.arm([window('10:01:30.000', dlss=(0, 0, 0, 0))], self.MARKS[:1])
        doc, _ = self.read()
        self.assertEqual(doc['names']['map f1']['focus'], [2, 3])

    def test_no_tables_is_no_data(self):
        self.arm([['10:01:30.000 perf: fps=45.0']], self.MARKS[:1])
        self.assertEqual(self.read()[0]['verdict'], 'NO DATA')

    def test_base_delta(self):
        self.arm([window('10:01:30.000'), window('10:03:30.000')], self.MARKS)
        bdir = os.path.join(self.root, 'base')
        os.makedirs(bdir)
        with open(os.path.join(bdir, 'report_timing1.txt'), 'w', encoding='utf-8') as fh:
            fh.write('suite label: nov timing1\n' + '\n'.join(x[13:] for x in window('00:00:00.000', scale=0.9)) + '\n')
        doc, md = self.read('--base', bdir)
        self.assertAlmostEqual(doc['names']['map f1']['base_groups']['G-buffer'], 5.4, places=3)
        self.assertIn('| G-buffer | 6.000 | 5.400 | 0.600 |', md)

    # ---- blank name column (amended 2026-12-14) ----

    def test_blank_first_row_is_parsed_and_refuses_complete(self):
        blank = [(0, 17.85, 158.8)]  # 20261212-0756 first window: 17.850 ms GPU, 158.8 calls, blank name
        w = gm.parse(window('10:01:30.000', unnamed=blank), 'x')[0]
        self.assertEqual(set(w['kinds']), {gm.UNNAMED} | {k[0] for k in KINDS})  # the table did not end at the blank row
        self.assertAlmostEqual(w['kinds'][gm.UNNAMED]['gpu'], 17.85, places=3)
        self.assertIn(gm.UNNAMED, w['order'])
        self.assertIn(gm.UNNAMED, w['stats'])
        self.assertIn('GBufferPassData', w['stats'])
        at = gm.attribution(w)
        self.assertAlmostEqual(at['gpu_share'], 17.85 / (17.85 + 18.63), places=3)
        self.assertAlmostEqual(at['cpu_share'], 10.71 / (10.71 + 3.0), places=3)
        self.assertTrue(at['sum_ok'], at['checks'])
        # two same-name windows within 5 %: COMPLETE before the amendment, now refused (46 % unnamed > 10 %)
        self.arm([window('10:01:30.000', unnamed=blank), window('10:03:30.000', unnamed=blank, scale=1.04)], self.MARKS)
        doc, md = self.read()
        self.assertEqual(doc['verdict'], 'PARTIAL')
        self.assertTrue(all(x['usable'] for x in doc['windows']))
        self.assertEqual(len(doc['attribution_refused']), 1)
        self.assertIn('attribution incomplete: "map f1"', md)
        self.assertIn('| (unnamed) | 18.207 |', md)  # mean of 17.850 and 18.564
        self.assertNotIn(gm.UNNAMED, doc['names']['map f1']['per_view']['0'])

    def test_several_blank_rows_accumulate(self):
        blank = [(0, 1.0, 10.0), (3, 0.5, 5.0)]
        w = gm.parse(window('10:01:30.000', unnamed=blank), 'x')[0]
        u = w['kinds'][gm.UNNAMED]
        self.assertEqual((w['unnamed_rows'], w['kind_rows'], w['kinds_announced']), (2, 8, 8))
        self.assertAlmostEqual(u['gpu'], 1.5, places=3)
        self.assertAlmostEqual(u['calls'], 15.0, places=3)
        self.assertAlmostEqual(u['cpu'], 0.9, places=3)
        self.assertAlmostEqual(u['per_call'], 0.1, places=4)
        self.assertEqual(len(w['order'][gm.UNNAMED]), 48)
        self.assertAlmostEqual(w['stats'][gm.UNNAMED]['ia'], 2 * 49.372, places=3)
        self.assertIn('LightingPassData', w['kinds'])
        at = gm.attribution(w)
        self.assertTrue(at['sum_ok'], at['checks'])
        # 1.5 of 20.13 ms = 7.5 % unnamed: under the 10 % gate, so COMPLETE stands
        self.arm([window('10:01:30.000', unnamed=blank), window('10:03:30.000', unnamed=blank, scale=1.02)], self.MARKS)
        doc, md = self.read()
        self.assertEqual(doc['verdict'], 'COMPLETE')
        self.assertEqual(doc['attribution_refused'], [])
        self.assertIn('7.5 %, 2 rows', md)

    def test_table_without_blanks_unchanged(self):
        lines = window('10:01:30.000')
        w = gm.parse(lines, 'x')[0]
        self.assertNotIn(gm.UNNAMED, w['kinds'])
        self.assertNotIn(gm.UNNAMED, w['order'])
        self.assertNotIn(gm.UNNAMED, w['stats'])
        self.assertEqual(set(w['kinds']), {k[0] for k in KINDS})
        self.assertEqual(set(w['order']), {'GBufferPassData', 'LightingPassData', 'CascadeShadowPassData (shadow)'})
        at = gm.attribution(w)
        self.assertEqual((at['unnamed_rows'], at['gpu_share'], at['cpu_share']), (0, 0.0, 0.0))
        self.assertEqual(at['checks'], ['rows sum 18.630 vs announced 18.63 ms: ok', 'rows 6 vs announced 6 kinds: ok'])
        self.arm([window('10:01:30.000'), window('10:03:30.000', scale=1.02), window('10:05:30.000', scale=0.8)],
                 self.MARKS)
        doc, md = self.read()
        self.assertEqual(doc['verdict'], 'COMPLETE')
        self.assertEqual(doc['attribution_refused'], [])
        self.assertIn('| 0.000 (0.0 %) | 0.000 (0.0 %) | rows sum', md)

    def test_rows_mismatch_reported_not_gated(self):
        self.arm([window('10:01:30.000', drop_rows=1), window('10:03:30.000', drop_rows=1)], self.MARKS)
        doc, md = self.read()
        self.assertEqual(doc['verdict'], 'COMPLETE')
        self.assertIn('rows sum 18.370 vs announced 18.63 ms: MISMATCH; rows 5 vs announced 6 kinds: MISMATCH', md)

    def test_bad_arguments(self):
        self.assertEqual(gm.main(['--run', os.path.join(self.root, 'nothing-here')]), 2)


if __name__ == '__main__':
    unittest.main()
