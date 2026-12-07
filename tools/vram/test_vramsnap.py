"""Tests of vramsnap.py on synthetic vramsnap/1 samples.

  py -3 -I -m unittest discover -s tools\\vram -p "test_*.py"
"""
import json, os, sys, tempfile, unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vramsnap  # noqa: E402

MB = 1048576


def proc(pid, name, usage_mb, budget_mb=30000, nonlocal_mb=0):
    return {'pid': pid, 'name': name,
            'local': {'budget': budget_mb * MB, 'requested': usage_mb * MB, 'usage': usage_mb * MB, 'demoted': [0] * 7},
            'nonLocal': {'budget': 16000 * MB, 'requested': 0, 'usage': nonlocal_mb * MB, 'demoted': [0] * 7},
            'committedLocal': usage_mb * MB, 'committedAperture': 0}


def sample(seq, t, kind, procs, resident_mb, elevated=True, denied=0):
    charged = sum(p['local']['usage'] for p in procs)
    a = {'luid': '00000000:0000abcd', 'name': 'Test GPU', 'segments': [], 'dedicated': 32000 * MB,
         'localLimit': 32000 * MB, 'localCommitted': resident_mb * MB, 'localResident': resident_mb * MB,
         'apertureCommitted': 0, 'apertureResident': 0, 'dxgiSelf': None, 'scanned': len(procs) + denied,
         'denied': denied, 'procs': procs}
    if kind == 'full':
        a.update({'chargedLocal': charged, 'chargedNonLocal': 0, 'uncharged': resident_mb * MB - charged,
                  'deniedNames': ['x.exe'] * (1 if denied else 0)})
    return {'format': 'vramsnap/1', 't': t, 'qpc': seq, 'seq': seq, 'kind': kind, 'elevated': elevated,
            'debugPrivilege': elevated, 'adapters': [a], 'sampleMs': 4.0}


def write(lines):
    fd, p = tempfile.mkstemp(suffix='.jsonl')
    with os.fdopen(fd, 'w', encoding='utf-8') as fh:
        for x in lines:
            fh.write((x if isinstance(x, str) else json.dumps(x)) + '\n')
    return p


class VramSnapTests(unittest.TestCase):
    def setUp(self):
        T = '2026-12-07T10:00:{:02d}.000+01:00'
        self.lines = [
            sample(0, T.format(0), 'full', [proc(1, 'DCS.exe', 20000, 28400), proc(2, 'dwm.exe', 800),
                                            proc(3, 'msedge.exe', 600), proc(4, 'msedge.exe', 300)], 23000),
            sample(1, T.format(1), 'focus', [proc(1, 'DCS.exe', 27900, 28400)], 0),
            sample(2, T.format(2), 'focus', [proc(1, 'DCS.exe', 28600, 28400)], 0),
            sample(3, T.format(3), 'full', [proc(1, 'DCS.exe', 28700, 28400), proc(2, 'dwm.exe', 800),
                                            proc(3, 'msedge.exe', 600)], 32000),
            sample(4, T.format(4), 'full', [proc(1, 'DCS.exe', 24000, 29000), proc(2, 'dwm.exe', 800)], 27000),
            '{"format":"vramsnap/1","t":"2026-12-07T10:00:05',   # partial last line (the sampler writing)
        ]
        self.path = write(self.lines)

    def tearDown(self):
        os.remove(self.path)

    def test_load_skips_partial_line(self):
        s, bad = vramsnap.load(self.path)
        self.assertEqual(len(s), 5)
        self.assertEqual(bad, 1)

    def test_holders_sum_pids_of_one_name(self):
        a = vramsnap.adapter(json.loads(json.dumps(self.lines[0])))
        h = vramsnap.holders(a)
        self.assertAlmostEqual(h['msedge.exe']['usage'], 900.0)
        self.assertEqual(h['msedge.exe']['pids'], 2)

    def test_summary_uncharged_and_focus_headroom(self):
        s = vramsnap.summarize(vramsnap.load(self.path)[0])
        self.assertEqual(s['full'], 3)
        # 23000 - 21700, 32000 - 30100, 27000 - 24800
        self.assertEqual([round(x) for x in s['uncharged']], [1300, 1900, 2200])
        self.assertEqual(len(s['focus']), 5)
        self.assertEqual(min(r[3] for r in s['focus']), -300)       # 28400 - 28700 at sample 3
        self.assertIs(s['peakFull'][1]['seq'], 3)
        self.assertTrue(s['elevated'])

    def test_seconds_below(self):
        f = vramsnap.summarize(vramsnap.load(self.path)[0])['focus']
        # headroom 8400, 500, -200, -300, 5000 at 1 s steps: under 1 GB samples 1, 2, 3 -> 3 s; over budget 2, 3 -> 2 s
        self.assertEqual(vramsnap.seconds_below(f, 1024), 3.0)
        self.assertEqual(vramsnap.seconds_below(f, 0), 2.0)

    def test_report_text(self):
        text, _ = vramsnap.report(self.path, top=2)
        self.assertIn('uncharged resident over the file: min 1300, median 1900, max 2200 MB', text)
        self.assertIn('DCS.exe: usage max 28700 MB', text)
        self.assertIn('headroom (budget - usage) min -300 MB', text)
        self.assertIn('(1 more)', text)

    def test_not_elevated_is_said(self):
        p = write([sample(0, '2026-12-07T10:00:00.000+01:00', 'full', [proc(1, 'a.exe', 10)], 500, elevated=False,
                          denied=40)])
        try:
            text, s = vramsnap.report(p)
            self.assertFalse(s['elevated'])
            self.assertIn('not elevated', text)
            self.assertIn('at most 40 processes not readable', text)
            self.assertIn('DCS.exe: not in any sample', text)
        finally:
            os.remove(p)

    def test_main_json(self):
        import io, contextlib
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            vramsnap.main([self.path, '--json'])
        j = json.loads(buf.getvalue())
        self.assertEqual(j['focusMinHeadroomMb'], -300)
        self.assertEqual(j['focusSecOverBudget'], 2.0)


if __name__ == '__main__':
    unittest.main()
