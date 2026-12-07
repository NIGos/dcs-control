"""Tests of tools\\shaders (dxbc.py, costjoin.py, catalog.py) on synthetic inputs only: our own HLSL compiled with
Windows' d3dcompiler_47, and made-up gap / census / black-box files. No ED material.

    py -3 -I tools\\shaders\\test_catalog.py
"""
import csv
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import catalog  # noqa: E402
import costjoin  # noqa: E402
import dxbc  # noqa: E402

PS_SRC = r'''
cbuffer Params : register(b2) { float4 tint; float cutoff; float3 pad; };
Texture2D<float4> albedo : register(t3);
SamplerState lin : register(s1);
struct In { float4 pos : SV_Position; float2 uv : TEXCOORD0; float fade : TEXCOORD1; };
float4 main(In i) : SV_Target0 {
  float4 c = albedo.Sample(lin, i.uv) * tint;
  if (c.a < cutoff * i.fade) discard;
  return c;
}
'''
CS_SRC = r'''
RWBuffer<uint> outBuf : register(u0);
[numthreads(64, 1, 1)] void main(uint3 t : SV_DispatchThreadID) { outBuf[t.x] = t.x * 3u; }
'''


class DxbcTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ps, _ = dxbc.compile_hlsl(PS_SRC, 'main', 'ps_5_0')
        cls.cs, _ = dxbc.compile_hlsl(CS_SRC, 'main', 'cs_5_0')

    def test_parse_ps(self):
        i = dxbc.parse(self.ps)
        self.assertEqual(i['stage'], 'ps')
        self.assertEqual(i['sm'], '5.0')
        self.assertEqual(i['id'], self.ps[4:20].hex())
        self.assertEqual(i['bytes'], len(self.ps))
        cb = [c for c in i['rdef']['cbuffers'] if c['name'] == 'Params']
        self.assertEqual(len(cb), 1)
        self.assertEqual([v['name'] for v in cb[0]['variables']], ['tint', 'cutoff', 'pad'])
        self.assertEqual([v['offset'] for v in cb[0]['variables']], [0, 16, 20])
        self.assertTrue(cb[0]['variables'][0]['used'])
        self.assertFalse(cb[0]['variables'][2]['used'])
        res = {r['name']: r for r in i['rdef']['resources']}
        self.assertEqual((res['albedo']['kind'], res['albedo']['dim'], res['albedo']['bind']), ('texture', 'tex2d', 3))
        self.assertEqual((res['lin']['kind'], res['lin']['bind']), ('sampler', 1))
        self.assertEqual((res['Params']['kind'], res['Params']['bind']), ('cbuffer', 2))
        self.assertEqual([e['semantic'] for e in i['inputs']], ['SV_Position', 'TEXCOORD', 'TEXCOORD'])
        self.assertEqual([e['index'] for e in i['inputs']], [0, 0, 1])
        self.assertEqual([(e['semantic'], e['type']) for e in i['outputs']], [('SV_Target', 'float')])

    def test_stat_matches_disassembly(self):
        i = dxbc.parse(self.ps)
        asm = dxbc.disassemble(self.ps)
        self.assertIn('Approximately %d instruction slots used' % i['stat']['instr'], asm)
        st = dxbc.asm_stats(asm)
        self.assertEqual(st['samples'], 1)
        self.assertEqual(st['discards'], 1)
        self.assertEqual(st['asm_ops'], i['stat']['instr'])

    def test_shex_fnv_is_the_payload_hash(self):
        ch = dxbc.chunks(self.cs)
        code = dxbc.code_chunk(ch)
        h = 0xcbf29ce484222325
        for b in code:
            h = ((h ^ b) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
        i = dxbc.parse(self.cs)
        self.assertEqual(i['shex_fnv'], '%016x' % h)
        self.assertEqual(i['stage'], 'cs')
        self.assertEqual(i['rdef']['resources'][0]['kind'], 'uav_rwtyped')

    def test_rejects_garbage(self):
        with self.assertRaises(dxbc.DxbcError):
            dxbc.parse(b'DXBC' + b'\0' * 10)
        with self.assertRaises(dxbc.DxbcError):
            dxbc.parse(b'NOPE' + b'\0' * 40)
        bad = bytearray(self.ps)
        bad[32:36] = (len(bad) + 100).to_bytes(4, 'little')  # first chunk offset out of range
        with self.assertRaises(dxbc.DxbcError):
            dxbc.chunks(bytes(bad))


PLAN = '''frames 40 settle 4 rounds 6
step K1 k:1
step k1_trees c:1+c:2
step k1_trees~nops c:1:nops+c:2:nops
step k1_ground c:3
step S_big c:1+c:2+c:3
run
'''
REPORT = [
    # step, d_all, se_all, kind_name, d_kind
    ('K1', -5.0, 0.1, 'GBufferPassData', -5.0),
    ('k1_trees', -2.0, 0.05, 'GBufferPassData', -2.0),
    ('k1_trees~nops', -0.5, 0.04, 'GBufferPassData', -0.5),
    ('k1_ground', -1.0, 0.03, 'GBufferPassData', -1.0),
    ('S_big', -4.0, 0.1, 'GBufferPassData', -4.0),
]
CLASSES = [
    # id, vs_id, ps_id, draws, indices
    (1, 'a' * 32, 'b' * 32, 10, 3000),
    (2, 'a' * 32, 'c' * 32, 10, 1000),
    (3, 'd' * 32, '', 5, 6000),   # PS created before the hook: no id
]


def report_rows():
    return [{'step': s, 'd_all_passes_ms': str(a), 'se_all': str(se), 'kind_name': k, 'd_kind_ms': str(d)}
            for s, a, se, k, d in REPORT]


def class_rows():
    return [{'id': str(i), 'kind_name': 'GBufferPassData', 'vs_id': v, 'ps_id': p, 'draws_per_frame': str(d),
             'indices_per_frame': str(n)} for i, v, p, d, n in CLASSES]


class CostJoinTest(unittest.TestCase):
    def setUp(self):
        self.rows = costjoin.attribute(costjoin.read_plan(PLAN), costjoin.read_report(report_rows()),
                                       costjoin.read_classes(class_rows()), 'scene/precise')

    def test_plan_skips_kind_steps(self):
        p = costjoin.read_plan(PLAN)
        self.assertNotIn('K1', p)
        self.assertEqual(p['k1_trees~nops'], [(1, 'nops'), (2, 'nops')])

    def test_split_by_indices(self):
        ms = {(r['family'], r['mode'], r['id'], r['stage']): r['ms'] for r in self.rows}
        self.assertAlmostEqual(ms[('k1_trees', 'cull', 'a' * 32, 'vs')], 2.0)
        self.assertAlmostEqual(ms[('k1_trees', 'cull', 'b' * 32, 'ps')], 1.5)
        self.assertAlmostEqual(ms[('k1_trees', 'cull', 'c' * 32, 'ps')], 0.5)
        self.assertAlmostEqual(ms[('k1_trees', 'nops', 'b' * 32, 'ps')], 0.375)
        self.assertAlmostEqual(ms[('k1_ground', 'cull', 'unidentified', 'ps')], 1.0)

    def test_summary_prefers_family_steps(self):
        s = costjoin.summarize(self.rows)
        self.assertAlmostEqual(s['b' * 32]['cull_ms'], 1.5)       # family step, not the S_big share (1.2)
        self.assertEqual(s['b' * 32]['basis'], 'family')
        self.assertAlmostEqual(s['b' * 32]['nops_ms'], 0.375)
        self.assertAlmostEqual(s['d' * 32]['cull_ms'], 1.0)
        self.assertNotIn('unidentified', s)

    def test_unidentified_share(self):
        u = costjoin.unidentified_share(self.rows)
        # PS rows of cull steps: k1_trees 1.5 + 0.5, k1_ground 1.0 (unidentified), S_big 0.4+1.2+... (2.4 unid.)
        self.assertGreater(u['scene/precise'], 0.4)
        self.assertLess(u['scene/precise'], 0.7)

    def test_census_calibration_and_rank(self):
        census = costjoin.read_census([
            {'scene': 's1', 'hash': 'b' * 32, 'stage': 'PS', 'passes': 'GBufferPass', 'est_gpu_ms_per_frame': '3.0',
             'effect': 'x'},
            {'scene': 's1', 'hash': 'e' * 32, 'stage': 'PS', 'passes': 'GBufferPass', 'est_gpu_ms_per_frame': '2.0',
             'effect': 'y'},
            {'scene': 's1', 'hash': 'ptr:0000018280026AF8', 'stage': 'PS', 'passes': 'GBufferPass',
             'est_gpu_ms_per_frame': '9.0', 'effect': ''},
        ])
        self.assertNotIn('ptr:0000018280026af8', census)
        measured = costjoin.summarize(self.rows)
        f, n = costjoin.calibrate(measured, census)
        self.assertEqual(n, 1)
        self.assertAlmostEqual(f, 0.5)
        r = costjoin.rank(measured, census, f, {})
        top = {x['id']: x for x in r}
        self.assertEqual(top['e' * 32]['tag'], 'E')
        self.assertAlmostEqual(top['e' * 32]['ms'], 1.0)
        self.assertEqual(top['b' * 32]['tag'], 'M')
        self.assertEqual(r[0]['id'], 'a' * 32)

    def test_blackbox(self):
        lines = [
            '12:00:00 blackbox: sec=10.0 frames=900 fps=90.0 ft_p50=11.1 ft_p95=12.0 rt_busy=8.0 cad_hz=90 '
            'cad=100/0/0/0/0 | rt outside=1.000 gbuffer=2.000 passes=5.000 | gpu n=56 outside=0.100 gbuffer=6.000 '
            'cascades=2.000 sum=8.100 | self_us=3.00 drop=0 gdrop=0 gtrunc=0 gdisj=0 gtog=0 gtogleft=0',
            '12:00:10 blackbox: sec=10.0 frames=300 fps=30.0 ft_p50=33.0 ft_p95=34.0 rt_busy=8.0 cad_hz=90 '
            'cad=0/0/100/0/0 | rt outside=1.000 passes=5.000 | gpu n=19 outside=0.100 gbuffer=10.000 '
            'cascades=2.000 sum=12.100 | self_us=3.00',
            'unrelated line',
        ]
        bb = costjoin.read_blackbox(lines)
        self.assertAlmostEqual(bb['gbuffer'], 7.0)
        self.assertAlmostEqual(bb['cascades'], 2.0)
        self.assertEqual(costjoin.read_blackbox(['nothing']), {})


class CatalogBuildTest(unittest.TestCase):
    def test_build_end_to_end(self):
        ps, _ = dxbc.compile_hlsl(PS_SRC, 'main', 'ps_5_0')
        cs, _ = dxbc.compile_hlsl(CS_SRC, 'main', 'cs_5_0')
        with tempfile.TemporaryDirectory() as root:  # outside any git repo: the ignore guard lets it write
            src = os.path.join(root, 'cap')
            os.makedirs(src)
            for b in (ps, cs, ps):
                with open(os.path.join(src, b[4:20].hex() + '.dxbc'), 'wb') as f:
                    f.write(b)
            with open(os.path.join(src, 'junk.dxbc'), 'wb') as f:
                f.write(b'not a shader')
            run = os.path.join(root, 'run1')
            os.makedirs(os.path.join(run, 'precise'))
            ps_id = ps[4:20].hex()
            with open(os.path.join(run, 'precise', 'plan.txt'), 'w') as f:
                f.write('step k1_mine c:1\nrun\n')
            with open(os.path.join(run, 'precise', 'report.csv'), 'w', newline='') as f:
                w = csv.writer(f)
                w.writerow(['step', 'd_all_passes_ms', 'se_all', 'kind_name', 'd_kind_ms'])
                w.writerow(['k1_mine', '-0.8', '0.02', 'GBufferPassData', '-0.8'])
            with open(os.path.join(run, 'precise', 'classes.csv'), 'w', newline='') as f:
                w = csv.writer(f)
                w.writerow(['id', 'kind_name', 'vs_id', 'ps_id', 'draws_per_frame', 'indices_per_frame'])
                w.writerow(['1', 'GBufferPassData', '', ps_id, '4', '400'])
            out = os.path.join(root, 'out')
            catalog.main(['build', '--root', root, '--src', src, '--gap-run', run, '--census',
                          os.path.join(root, 'none.csv'), '--names', os.path.join(root, 'none.csv'), '--out', out])
            cat = costjoin.load_csv(os.path.join(out, 'catalog.csv'))
            self.assertEqual(sorted(r['stage'] for r in cat), ['cs', 'ps'])
            self.assertTrue(os.path.isfile(os.path.join(out, 'asm', ps_id + '.asm')))
            self.assertTrue(os.path.isfile(os.path.join(out, 'refl', ps_id + '.json')))
            rank = costjoin.load_csv(os.path.join(out, 'ranking.csv'))
            self.assertEqual(rank[0]['id'], ps_id)
            self.assertAlmostEqual(float(rank[0]['ms']), 0.8)
            self.assertEqual(rank[0]['have_bytes'], 'yes')
            md = open(os.path.join(out, 'ranking.md'), encoding='utf-8').read()
            self.assertIn('unreadable files: 1', md)


if __name__ == '__main__':
    unittest.main(verbosity=1)
