"""Synthetic tests of readout_ccull.py and its shipped spec (no flight needed).
  py -3 -I tools/live/readers/test_readout_ccull.py"""
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_ccull as rc  # noqa: E402
import readout_logcheck as lc  # noqa: E402

SPEC = os.path.join(HERE, 'specs', 'ccull_observer.json')
DCS = ('2026-12-16 10:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\%s\n'
       '2026-12-16 10:00:20.000 INFO    Dispatcher (Main): loadMission Done: Control passed to the player\n'
       '2026-12-16 10:00:21.000 INFO    DcsQvCull (Main): rig autostart: flying (model time 3.0 s)\n')


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf-8', newline='') as fh:
        fh.write(text)


class Case(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = self._tmp.name

    def start(self, run, cost='0.0180', cover='93.10', timed=300, changed=0, unseen='0.00', moved=0, mis='low.miz'):
        # compute_cull_observe.h Format: the last 'total' lines decide, an early one does not
        line = ('10:0%d:00.000 compute cull total: v=1 sec=200.0 frames=6000 qv_frames=6000 heavy_frames=5000 timed_heavy=%d '
                'cost_heavy_ms=%s cost_ms=0.0150 cost_max_ms=0.0400 calls=900 coverage_pct=79.80 deep_windows=180 other_pass=12000 '
                'taken=0 taken_by=0/0/0/0 lost=0 stale=0 stand_down=0 unseen_pct=%s deep_lost_pct=0.00 owners=0/9/9 checks=200 '
                'bad_b0=0 bad_srv=0 bad_ib=0 main_pct=%s main_share_pct=80.10 skipped=48000\n'
                '10:0%d:00.001 compute cull total pool: patches=300 pool_mb=60.0 out_mb=80.0 max_mb=140.0 new_per_s=1.20 '
                'filled_per_s=1.10 fill_tris_per_frame=900 died_per_s=0.10 evicted=3 refused=0 notice_fail=0 vb_reads=90 '
                'vb_changed=%d vb_too_big=0 vb_other_usage=0\n'
                '10:0%d:00.002 compute cull total state: reads=24000 moved=%d topology=0 hull=0 domain=0 geometry=0 fill=0 '
                'conservative=0 samples=0 viewport=0 frame=0 camera_mappable=0 last: topo=4 viewport=624x616@0,0 target=624x616 samples=1\n')
        mod = ('10:00:00.000 compute cull: observer on (lines every 10 s; nothing is drawn differently; timer floor 7.5 ns, '
               'forwarded call 2.1 ns; pool cap 192 MB)\n') + line % (1, 5, '0.0900', '0.00', '10.00', 1, 0, 1, 0) + \
            line % (4, timed, cost, unseen, cover, 4, changed, 4, moved)
        d = os.path.join(self.root, run)
        write(os.path.join(d, 'rig', 'ccull_1216-1000', 'DcsQvCull.log'), mod)
        write(os.path.join(d, 'rig', 'ccull_1216-1000', 'dcs.log'), DCS % mis if mis else DCS.split('\n', 1)[1])
        return d

    def read(self, run, first='', code=0):
        self.assertEqual(rc.main(['--spec', SPEC, '--run', run] + (['--first', first] if first else [])), code)
        with open(os.path.join(run, 'readout-logcheck-ccull_observer.json'), encoding='utf-8') as fh:
            return json.load(fh)

    def one(self, **k):
        return self.read(self.start('a', **k))

    def two(self, a, b, **k):
        return self.read(self.start('b', cost=b, **k), self.start('a', cost=a))

    def state(self, doc, i):
        return {a['id']: a['state'] for a in doc['assertions']}[i]


class OneStart(Case):
    def test_band(self):
        for cost, want in (('0.0180', 'PASS'), ('0.0239', 'PASS'), ('0.0240', 'UNDECIDED'), ('0.0320', 'UNDECIDED'),
                           ('0.0321', 'UNDECIDED'), ('0.0400', 'UNDECIDED'), ('0.0401', 'FAIL'), ('-1.0000', 'FAIL')):
            self.assertEqual(self.one(cost=cost)['verdict'], want, cost)

    def test_reads_the_last_total_and_keeps_the_reading(self):
        doc = self.one(cost='0.0300')
        self.assertEqual((doc['readings'], doc['mission'], doc['spec_sha16']), ([0.03], 'low.miz', lc.sha16(SPEC)))
        self.assertEqual(self.state(doc, 'clock_floor'), 'PASS')

    def test_another_rule_fails_inside_the_band_too(self):
        for k, i in (({'cover': '79.90'}, 'coverage'), ({'changed': 1}, 'vb_changed'), ({'moved': 1}, 'state_moved')):
            for cost in ('0.0180', '0.0300'):
                doc = self.one(cost=cost, **k)
                self.assertEqual((doc['verdict'], self.state(doc, i)), ('FAIL', 'FAIL'), i)

    def test_too_little_seen_is_no_data(self):
        for k in ({'timed': 20}, {'unseen': '3.00'}):
            self.assertEqual(self.one(cost='0.0300', **k)['verdict'], 'NO DATA')


class TwoStarts(Case):
    def test_mean_of_two_undecided(self):
        for a, b, want in (('0.0300', '0.0340', 'PASS'), ('0.0300', '0.0342', 'FAIL'), ('0.0240', '0.0400', 'PASS'), ('0.0399', '0.0242', 'FAIL')):
            doc = self.two(a, b)
            self.assertEqual((doc['verdict'], doc['readings']), (want, [float(a), float(b)]), (a, b))

    def test_a_decided_second_start_decides(self):
        self.assertEqual(self.two('0.0390', '0.0239')['verdict'], 'PASS')
        self.assertEqual(self.two('0.0240', '0.0401')['verdict'], 'FAIL')

    def test_the_second_start_must_pass_the_rest(self):
        self.assertEqual(self.two('0.0300', '0.0300', cover='79.90')['verdict'], 'FAIL')
        self.assertEqual(self.two('0.0300', '0.0300', timed=20)['verdict'], 'NO DATA')

    def test_only_an_undecided_start_is_repeated(self):
        for a in ('0.0180', '0.0410'):
            self.assertEqual(self.two(a, '0.0180')['verdict'], 'NO DATA', a)

    def test_same_start_or_other_mission_is_refused(self):
        d = self.start('a', cost='0.0300')
        self.assertEqual(self.read(d, d)['verdict'], 'NO DATA')
        for mis in ('heavy.miz', ''):
            self.assertEqual(self.two('0.0300', '0.0250', mis=mis)['verdict'], 'NO DATA', mis)


class Spec(Case):
    def test_shipped(self):
        spec, band = rc.load(SPEC)
        self.assertEqual((spec['name'], band), ('ccull_observer', {'id': 'cost_heavy', 'from': 0.024, 'to': 0.04, 'limit': 0.032}))

    def test_the_generic_reader_refuses_it(self):
        with self.assertRaisesRegex(lc.SpecError, 'undecided'):
            lc.load_spec(SPEC)

    def test_bad_bands(self):
        with open(SPEC, encoding='utf-8') as fh:
            good = json.load(fh)
        for k, v in (('id', 'coverage'), ('id', 'cost_all'), ('from', 0.033), ('to', 0.05), ('limit', 0.041), ('undecided', None)):
            doc = json.loads(json.dumps(good))
            if k == 'undecided':
                del doc[k]
            else:
                doc['undecided'][k] = v
            p = os.path.join(self.root, 's.json')
            write(p, json.dumps(doc))
            with self.assertRaises(lc.SpecError, msg=(k, v)):
                rc.load(p)
            self.assertEqual(rc.main(['--spec', p, '--run', self.root]), 2)


SPEC2 = os.path.join(HERE, 'specs', 'ccull_observer_20261221.json')


class SkipRule(Case):
    """The rule of 2026-12-21 (observer with the small-draw skip): the old rule unchanged, plus the skip's own checks."""

    def start2(self, run, cost='0.0180', fast='38.5', odd=0, vs=0, view=True, **k):
        d = self.start(run, cost=cost, **k)
        p = os.path.join(d, 'rig', 'ccull_1216-1000', 'DcsQvCull.log')
        with open(p, encoding='utf-8') as fh:
            text = fh.read()
        # the new fields at the end of the 'total' line, and the view line with the skip's counts
        text = text.replace(' skipped=48000\n', ' skipped=48000 retakes=0 by_list=0 b0_reads=0 small_odd=%d small_miss=0 bad_vs=%d\n' % (odd, vs))
        if view:
            text += ('10:09:00.003 compute cull total view: view=0 windows=3000 surf=177.1 surf_tris=2826199 foreign=0.8 '
                     'foreign_run=3 waste_tris=0 deep_unmatched_tris_pct=27.56 late_tris_pct=26.33 fast_main=%s '
                     'fast_main_tris=5500 fast_other=0.3 ok=77.2 ok_tris=2732497 small=80.6 small_tris=11654\n' % fast)
        write(p, text)
        return d

    def read2(self, run, spec=SPEC2, first=''):
        self.assertEqual(rc.main(['--spec', spec, '--run', run] + (['--first', first] if first else [])), 0)
        name = os.path.splitext(os.path.basename(spec))[0]
        with open(os.path.join(run, 'readout-logcheck-%s.json' % name), encoding='utf-8') as fh:
            return json.load(fh)

    def test_same_limits_and_band_as_the_old_rule(self):
        old, band = rc.load(SPEC)
        new, band2 = rc.load(SPEC2)
        self.assertEqual((new['name'], band2), ('ccull_observer_20261221', band))
        o = {a['id']: (a.get('regex'), a.get('value'), a.get('report', False)) for a in old['assertions'] + old['preconditions']}
        n = {a['id']: (a.get('regex'), a.get('value'), a.get('report', False)) for a in new['assertions'] + new['preconditions']}
        self.assertEqual({i: n[i] for i in o}, o)
        self.assertEqual(sorted(set(n) - set(o)), ['shadow_vs', 'skip_engaged', 'small_miss', 'small_odd', 'small_skipped'])

    def test_band_reads_as_before(self):
        for cost, want in (('0.0180', 'PASS'), ('0.0300', 'UNDECIDED'), ('0.0401', 'FAIL')):
            self.assertEqual(self.read2(self.start2('a' + cost, cost=cost))['verdict'], want, cost)

    def test_the_skip_must_have_run_and_match(self):
        for k in ({'fast': '0.0'}, {'view': False}, {'odd': 1}):
            self.assertEqual(self.read2(self.start2('n%d' % len(os.listdir(self.root)), **k))['verdict'], 'NO DATA', k)

    def test_a_wrong_shader_note_fails(self):
        doc = self.read2(self.start2('v', vs=1))
        self.assertEqual((doc['verdict'], self.state(doc, 'shadow_vs')), ('FAIL', 'FAIL'))

    def test_the_old_rule_reads_the_new_lines(self):
        self.assertEqual(self.read2(self.start2('o'), spec=SPEC)['verdict'], 'PASS')

    def test_two_undecided_starts(self):
        a = self.start2('a2', cost='0.0300')
        b = self.start2('b2', cost='0.0340')
        doc = self.read2(b, first=a)
        self.assertEqual((doc['verdict'], doc['readings']), ('PASS', [0.03, 0.034]))


SPEC3 = os.path.join(HERE, 'specs', 'ccull_lever_20261221.json')


class LeverRule(Case):
    """The lever's own start (fly-r12-ccull.ps1 -Lever): its line as compute_cull_lever.h LeverLine writes it."""

    def lever(self, draws='96.4', cost='0.0410', checks=720, bad=0, controls=240, cbad=0, gaps=1, killed=False, ready=True):
        d = self.start('l%d' % len(os.listdir(self.root)))
        p = os.path.join(d, 'rig', 'ccull_1216-1000', 'DcsQvCull.log')
        with open(p, encoding='utf-8') as fh:
            text = fh.read()
        if ready:
            text += '10:00:01.000 compute cull lever: ready after 41 ms (192 MB of video memory at most)\n'
        text += ('10:09:00.004 compute cull lever total: v=1 mode=3 sec=200.0 frames=6000 seen_tris=5600000 offered_tris=5400000 '
                 'culled_list_tris=5300000 replaced_draws=%s replaced_tris=5200000 left_pct=20.3 cost_ms=%s cost_max_ms=0.2000 culls=11900 '
                 'under_floor=0 core_refused=0 builds=900 build_tris=9000000 bad_patches=0 no_room=0 dropped=300 writes=0 gaps=%d '
                 'watched_calls=8000 checks=%d check_bad=%d controls=%d control_bad=%d check_unable=0 left_to_dcs: boxes=900\n'
                 % (draws, cost, gaps, checks, bad, controls, cbad))
        if killed:
            text += '10:09:01.000 compute cull: KILLED: 12 samples differ between a culled draw and DCS\'s own; DCS\'s own draws for the rest of this session\n'
        write(p, text)
        self.assertEqual(lc.main(['--spec', SPEC3, '--run', d]), 0)
        with open(os.path.join(d, 'readout-logcheck-ccull_lever_20261221.json'), encoding='utf-8') as fh:
            return json.load(fh)['verdict']

    def test_verdicts(self):
        self.assertEqual(self.lever(), 'PASS')
        for k in ({'killed': True}, {'bad': 1}, {'cbad': 2}, {'cost': '0.0610'}, {'cost': '-1.0000'}, {'gaps': 21}):
            self.assertEqual(self.lever(**k), 'FAIL', k)
        for k in ({'draws': '0.0'}, {'checks': 99}, {'controls': 0}, {'ready': False}):
            self.assertEqual(self.lever(**k), 'NO DATA', k)


if __name__ == '__main__':
    unittest.main()
