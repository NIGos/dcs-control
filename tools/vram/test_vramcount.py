"""Tests of vramcount.py on a synthetic DcsQvCull log written with vram_count.h's and perf_mon.h's format strings."""
import io, json, os, sys, contextlib, tempfile, unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vramcount  # noqa: E402

SEC = ("  %3d s: local %.2f / %.2f GB (%.1f%%), avail %.2f, reserved %.2f | non-local %.2f / %.2f GB%s | %.1f fps, "
       "longest frame %.1f ms%s")


def sec_line(ts, s, usage, budget, created=None, gpu=None, freed=None):
    nv = ' | GPU used %.2f of %.1f GB' % gpu if gpu else ''
    cr = ' | created %d tex %.1f MB, %d buf %.1f MB' % created if created else ''
    if freed:  # G4 (vram_count.h): freed tex/buf and the tracked creates still alive
        cr += ' | freed %d tex %.1f MB, %d buf %.1f MB | tracked alive %.1f MB' % freed
    return ts + ' ' + SEC % (s, usage, budget, 100.0 * usage / budget, budget - usage, 0.0, 0.3, 16.0, nv, 45.0, 30.5, cr)


LOG = [
    '09:00:00.000 vram: DCS uses 20000 of 29000 MB local budget (69%), non-local 300 MB',
    '09:00:59.000 something else',
    "09:01:00.000 -- video memory: DXGI budget and usage per second, DcsQvCull's own buffers, model-data pages, the "
    "recorders' texture tables (stale and orphaned views), DCS's buffer/texture creates (4 s) --",
    sec_line('09:01:01.000', 1, 20.00, 28.00, (10, 100.0, 5, 28.0), (24.5, 31.8)),
    sec_line('09:01:02.000', 2, 20.25, 28.00, (20, 512.0, 0, 0.0), (24.7, 31.8)),   # +256 MB, 512 created: 256 freed
    sec_line('09:01:03.000', 3, 20.00, 27.50, (0, 0.0, 0, 0.0), (24.5, 31.8)),     # -256 MB, nothing created: 256 freed
    sec_line('09:01:04.000', 4, 21.00, 27.50, (4, 1024.0, 0, 0.0), (25.5, 31.8)),  # +1024, 1024 created: 0 freed
    '09:01:05.000   vram summary (4 s): local mean 20.31 GB, max 21.00 GB, smallest budget 27.50 GB, max 76.4% of the '
    'budget (0 s at >= 90%, 0 s at >= 100%), change over the phase +1024 MB; non-local mean 0.30 GB, max 0.30 GB',
    '09:01:05.001   hitches: longest frame per second median 30.5 ms, max 30.5 ms; 0 s with a frame > 2x the median '
    '(0 of them with > 64 MB created, 0 at >= 95% of the budget)',
    "09:01:05.002   creates on DCS's device during the phase: 34 textures 1636.0 MB, 5 buffers 28.0 MB, 0 failed; same "
    "description and first 4 KB of initial data as an earlier create: 3, 12.5 MB",
    '09:01:05.003     tex2d fmt 28 usage 0 bind 0x28                     30 creates    1500.0 MB',
    '09:01:05.004     buffer fmt 0 usage 0 bind 0x8                       5 creates      28.0 MB',
    '09:02:00.000 vram: DCS uses 26000 of 28400 MB local budget (92%), non-local 330 MB   <-- near the budget (textures may be demoted or paged)',
    '09:03:00.000 vram: DCS uses 26100 of 25000 MB local budget (104%), non-local 330 MB   <-- near the budget (textures may be demoted or paged)',
]


# G4 (f7 vram-engine-2): a phase across a mission load, in vram_count.h's format strings.
LOG_G4 = [
    "10:00:00.000 -- video memory: DXGI budget and usage per second, DcsQvCull's own buffers, model-data pages, the "
    "recorders' texture tables (stale and orphaned views), DCS's buffer/texture creates (5 s) --",
    sec_line('10:00:01.000', 1, 20.00, 28.00, (2, 10.0, 0, 0.0), None, (0, 0.0, 0, 0.0, 10.0)),
    '10:00:01.500   vram load: mission load begins at phase +1.5 s (second 2)',
    sec_line('10:00:02.000', 2, 16.00, 28.00, (0, 0.0, 0, 0.0), None, (1, 5.0, 0, 0.0, 5.0)),
    sec_line('10:00:03.000', 3, 23.00, 28.00, (900, 3000.0, 50, 100.0), None, (10, 40.0, 3, 2.0, 3063.0)),
    '10:00:03.900   vram load: first world frame 2.4 s after the load began (phase +3.9 s)',
    sec_line('10:00:04.000', 4, 24.00, 28.00, (10, 50.0, 0, 0.0), None, (0, 0.0, 0, 0.0, 3113.0)),
    sec_line('10:00:05.000', 5, 21.50, 28.00, (0, 0.0, 0, 0.0), None, (400, 1500.0, 20, 13.0, 1600.0)),
    "10:00:05.002   creates on DCS's device during the phase: 912 textures 3060.0 MB, 50 buffers 100.0 MB, 0 failed; same "
    "description and first 4 KB of initial data as an earlier create: 0, 0.0 MB",
    '10:00:05.003     tex2d fmt 98 usage 0 bind 0x8                     800 creates    2800.0 MB',
    "10:00:05.004   destroyed during the phase (sentinels on its creates): 411 textures 1545.0 MB, 23 buffers 15.0 MB; "
    "still alive at the end 1600.0 MB; sentinels 962, not attached 0",
    '10:00:05.005   freed by lifetime: < 1 s 20 1.0 MB, 1-10 s 414 1559.0 MB, 10-60 s 0 0.0 MB, >= 60 s 0 0.0 MB',
    '10:00:05.006   post-load split: usage peak 24576 MB at second 4 (2 s after the load began), end 22016 MB: peak - end '
    '2560 MB; tracked creates alive at the peak 3113 MB, at the end 1600 MB: peak - end 1513 MB; the rest 1047 MB is not '
    "this device's tracked creates (older resources, other devices, the driver)",
    '10:00:05.007     split tex2d fmt 98 usage 0 bind 0x8                  alive at the peak    2850.0 MB, at the end    '
    '1400.0 MB, peak - end    1450.0 MB (created 800 2800.0 MB, freed 390 1400.0 MB)',
    '10:00:05.008     split buffer fmt 0 usage 0 bind 0x8                  alive at the peak      90.0 MB, at the end    '
    '  27.0 MB, peak - end      63.0 MB (created 50 100.0 MB, freed 23 15.0 MB)',
]
LOG_G4_NOLOAD = [
    "11:00:00.000 -- video memory: DXGI budget and usage per second, DcsQvCull's own buffers, model-data pages, the "
    "recorders' texture tables (stale and orphaned views), DCS's buffer/texture creates (1 s) --",
    sec_line('11:00:01.000', 1, 20.00, 28.00, (2, 10.0, 0, 0.0), None, (1, 4.0, 0, 0.0, 6.0)),
    "11:00:01.004   destroyed during the phase (sentinels on its creates): 1 textures 4.0 MB, 0 buffers 0.0 MB; "
    "still alive at the end 6.0 MB; sentinels 2, not attached 0",
    '11:00:01.005   freed by lifetime: < 1 s 1 4.0 MB, 1-10 s 0 0.0 MB, 10-60 s 0 0.0 MB, >= 60 s 0 0.0 MB',
    '11:00:01.006   post-load split: no mission load began during the phase',
    '11:00:01.007     freed tex2d fmt 10 usage 0 bind 0x28                    1 of       2 creates,       4.0 of      '
    '10.0 MB, alive at the end       6.0 MB',
]


class VramCountG4Tests(unittest.TestCase):
    def setUp(self):
        self.p = vramcount.parse(LOG_G4)['phases'][0]

    def test_seconds_freed_tracked(self):
        s = self.p['seconds']
        self.assertEqual(len(s), 5)
        self.assertAlmostEqual(s[2]['freedMb'], 42.0)
        self.assertEqual(s[4]['frees'], 420)
        self.assertAlmostEqual(s[3]['trackedAliveMb'], 3113.0)
        self.assertAlmostEqual(s[2]['createdMb'], 3100.0)  # the created part still parses with the G4 tail
        self.assertAlmostEqual(self.p['derived']['measuredFreedMb'], 5 + 42 + 1513)

    def test_load_destroyed_lifetime(self):
        self.assertEqual(self.p['load'], {'beginPhaseS': 1.5, 'second': 2, 'firstFrameAfterS': 2.4})
        d = self.p['destroyed']
        self.assertEqual((d['textures'], d['buffers'], d['sentinels'], d['notAttached']), (411, 23, 962, 0))
        self.assertAlmostEqual(d['aliveMb'], 1600.0)
        self.assertEqual([b['n'] for b in self.p['lifetime']], [20, 414, 0, 0])

    def test_split_rows_not_census_rows(self):
        x = self.p['split']
        self.assertEqual((x['peakSecond'], x['afterLoadS']), (4, 2))
        self.assertAlmostEqual(x['dropMb'], 2560)
        self.assertAlmostEqual(x['trackedDropMb'], 1513)
        self.assertAlmostEqual(x['untrackedDropMb'], 1047)
        self.assertEqual([r['desc'] for r in self.p['splitRows']],
                         ['tex2d fmt 98 usage 0 bind 0x8', 'buffer fmt 0 usage 0 bind 0x8'])
        self.assertAlmostEqual(self.p['splitRows'][0]['dropMb'], 1450.0)
        self.assertEqual([r['desc'] for r in self.p['rows']], ['tex2d fmt 98 usage 0 bind 0x8'])  # census rows only

    def test_report_g4(self):
        text = vramcount.report(vramcount.parse(LOG_G4))
        self.assertIn('mission load began at phase +1.5 s (second 2); first world frame after 2.4 s', text)
        self.assertIn('tracked creates 1513 MB of it, untracked 1047 MB', text)
        self.assertIn('freed by lifetime: < 1 s 1.0 MB (20)', text)

    def test_no_load(self):
        p = vramcount.parse(LOG_G4_NOLOAD)['phases'][0]
        self.assertIs(p['split'], False)
        self.assertEqual(p['freedRows'][0]['frees'], 1)
        self.assertAlmostEqual(p['freedRows'][0]['aliveMb'], 6.0)
        self.assertEqual(p['rows'], [])
        self.assertIn('no mission load during the phase', vramcount.report({'phases': [p], 'periodic': []}))


class VramCountTests(unittest.TestCase):
    def setUp(self):
        self.res = vramcount.parse(LOG)

    def test_phase_seconds(self):
        p = self.res['phases']
        self.assertEqual(len(p), 1)
        s = p[0]['seconds']
        self.assertEqual([d['s'] for d in s], [1, 2, 3, 4])
        self.assertAlmostEqual(s[0]['createdMb'], 128.0)
        self.assertAlmostEqual(s[1]['deltaMb'], 256.0)
        self.assertEqual([round(d['impliedFreedMb']) if d['impliedFreedMb'] is not None else None for d in s],
                         [None, 256, 256, 0])
        # second 3: usage -256 with nothing created -> created - delta = +256 freed
        self.assertAlmostEqual(s[2]['deltaMb'], -256.0)

    def test_implied_freed_counts_drops(self):
        s = self.res['phases'][0]['seconds']
        self.assertAlmostEqual(s[2]['createdMb'] - s[2]['deltaMb'], 256.0)

    def test_derived(self):
        d = self.res['phases'][0]['derived']
        self.assertEqual(d['n'], 4)
        self.assertEqual(d['peakAt'], 4)
        self.assertAlmostEqual(d['netMb'], 1024.0)
        self.assertAlmostEqual(d['createdMb'], 512.0 + 0 + 1024.0)
        self.assertAlmostEqual(d['impliedFreedMb'], 256.0 + 256.0 + 0.0)
        self.assertAlmostEqual(d['minHeadroomMb'], (27.5 - 21.0) * 1024)

    def test_summary_creates_rows(self):
        p = self.res['phases'][0]
        self.assertEqual(p['summary']['s100'], 0)
        self.assertEqual(p['summary']['growth'], 1024)
        self.assertEqual(p['creates']['textures'], 34)
        self.assertEqual(p['creates']['dupCreates'], 3)
        self.assertEqual([r['desc'] for r in p['rows']], ['tex2d fmt 28 usage 0 bind 0x28', 'buffer fmt 0 usage 0 bind 0x8'])

    def test_periodic_and_steps(self):
        per = self.res['periodic']
        self.assertEqual([r['usage'] for r in per], [20000, 26000, 26100])
        st = vramcount.steps(per, 256)
        self.assertEqual(len(st), 2)
        self.assertEqual(st[0]['usageDeltaMb'], 6000)
        self.assertEqual(st[1]['budgetDeltaMb'], -3400)

    def test_report(self):
        text = vramcount.report(self.res)
        self.assertIn('VramCount phase 1 at 09:01:00.000: 4 s', text)
        self.assertIn('headroom min -1100 MB at 09:03:00.000; 1 line(s) over the budget', text)
        self.assertIn('possible duplicate uploads', text)

    def test_empty(self):
        self.assertIn('no VramCount phase', vramcount.report(vramcount.parse(['09:00:00.000 nothing'])))

    def test_main_json_file(self):
        fd, p = tempfile.mkstemp(suffix='.log')
        with os.fdopen(fd, 'w', encoding='utf-8') as fh:
            fh.write('\n'.join(LOG) + '\n')
        try:
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                vramcount.main([p, '--json'])
            j = json.loads(buf.getvalue())
            self.assertEqual(len(j['steps']), 2)
            self.assertEqual(len(j['phases'][0]['seconds']), 4)
        finally:
            os.remove(p)


if __name__ == '__main__':
    unittest.main()
