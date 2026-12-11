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
           scale=1.0):
    """One suite report's tables, as the engine logs them (each line after an HH:MM:SS.mmm stamp)."""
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
    total = sum(k[1] for k in KINDS) * scale
    L.append('  gpu passes: %.2f ms/frame exclusive GPU time in passes, %d kinds (CPU: pass_timing, render thread, '
             'measured with these hooks on)' % (total, len(KINDS)))
    L.append('    %-44s %8s %7s %8s %7s %8s %8s' % ('pass kind', 'GPU ms', 'p95', 'incl', 'calls', 'ms/call', 'CPU ms'))
    for n, ms, c in KINDS:
        ms *= scale
        L.append('    %-44.44s %8.3f %7.3f %8.3f %7.1f %8.4f %8.3f' % (n, ms, ms * 1.1, ms, c, ms / c, 0.5))
    L.append('  gpu passes by call order within the frame (exclusive GPU ms per frame; kinds with several calls, '
             '>= 0.05 ms):')
    g = ''.join(' #%d %.3f' % (i, (gb[i // 3] if i % 3 == 1 else 0.05) * scale) for i in range(12))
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

    def test_bad_arguments(self):
        self.assertEqual(gm.main(['--run', os.path.join(self.root, 'nothing-here')]), 2)


if __name__ == '__main__':
    unittest.main()
