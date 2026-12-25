"""Synthetic tests of readout_nightgains.py: one start written with the engine's own line formats. No flight, no DCS.
  py -3 -I test_readout_nightgains.py"""
import datetime as dt
import json
import os
import random
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_nightgains as ng  # noqa: E402

T0 = dt.datetime(2026, 12, 21, 23, 50, 0)   # over midnight
CHECK = ('empty items skip: check phase=1 round=0 call=2 pass=c0 nth=0 depth=0:3 shading=20 items=288 left_out=68 late=0 cut=0 moved=0 both=220 places=68 tokens=7 cbytes=3 '
         'diff=%d order=0 blind=0 targets=1 size=4096x4096 bytes=3 rows_other=0 targets_blind=0 end_fixed=0 end_slots=0 end=- other=60 refused=217/0/0/0/0/0/3 first=-')


def write(root, ws=-0.4, wt=0.0, es=-1.0, diff=0, kill='', warm=38, water_on='3', fault=None, turn_guard=True, noise=0.05, cap=None, dips='', late_kill='', error=None, legs=(('ws', 4), ('wt', 3), ('es', 3))):
    rnd, marks, log, t = random.Random(7), [], [], 0.0
    state = dict(water=0, empties=0)
    n = dict(tested=0, skipped=0, guard=0)
    seg = []   # (t0, t1, leg, water, empties, list running since)

    def put(at, text):
        log.append((at, text))
    marks.append((0.0, 'settle'))
    t = 25.0
    for leg, cycles in legs:
        marks.append((t, leg + ' start'))
        t += 8
        k = 0
        for _ in range(cycles):
            for w in ('off', 'on', 'on', 'off'):
                k += 1
                on = w == 'on'
                key = 'empties' if leg == 'es' else 'water'
                since = seg[-1][5] if seg else None
                if on != bool(state[key]):
                    state[key] = int(on)
                    if leg != 'es':
                        put(t + 0.8, 'water skip: [Water] SkipHiddenWater=%s (%s)' % (water_on if on else '0', 'no-submit: x' if on else 'off'))
                    elif on:
                        put(t + 0.8, 'empty items lever: on, move=250 m flight=0 ahead=15 s build=x')
                        put(t + 30, CHECK % diff)
                        put(t + warm - 1, 'empty items skip: check done phase=1 calls=30 rounds=4 made=89 left_out=8620')
                        if kill:
                            put(t + warm, 'empty items skip: KILLED: ' + kill)
                        marks.append((t, 'es warm'))
                        since = None if kill else t + warm
                        seg.append((t, t + 50, leg, 0, 1, since))
                        t += 50
                    else:
                        put(t + 0.8, 'empty items lever: off')
                        since = None
                marks.append((t, '%s %d %s' % (leg, k, w)))
                seg.append((t, t + 20, leg, state['water'], state['empties'], since))
                t += 20.1
    marks += [(t, 'thold census'), (t + 120, 'end'), (t + 125, 'closed')]
    seg.append((t, t + 120, 'census', 0, 0, None))
    for a, b, leg, w, e, since in seg:
        x = a + 2
        while x <= b:
            v = 20.0 + rnd.gauss(0, noise) + (ws if leg == 'ws' else wt) * bool(w) + es * bool(since and x > since)
            f = 1000 / v if cap is None else cap - abs(rnd.gauss(0, 0.2))
            if leg == dips and (w or e) and int(x) % 8 < 2:
                f *= 0.94
            put(x, 'perf: fps=%.1f ft p50/p95=%.1f/22.0 ms render-thread busy=97%% gpu util=80%% (dcs 78%%) verdict=CPU (0 s GPU, 2 CPU, 0 capped, 0 mixed of 2) engine=on governor=0' % (f, 1000 / f))
            put(x, 'small exact2: 2.0 s block=0 master=on (PassInfoCache on) | frames=100 rt_us/f=%.1f | pass records' % (v * 1000))
            if since and x - 5 >= since and int(x) % 5 < 2:
                put(x, 'empty items skip: run frames=250 list=1 loop_ms=19.0 interval_ms=20.0000 calls=30.00 items=4400.0 left_out=2100.0 late=0.00 other=1.0 cut=0 reqs=1 missed=0')
            if w:
                g = leg == 'wt' and turn_guard
                n['guard'] += 100 * g
                n['tested'] += 25 * (not g)
                n['skipped'] += 75 * (not g)
                q = ' | '.join('v%d %d/%d/0/0/0' % (i, n['tested'], n['skipped']) for i in range(4))
                put(x, 'water skip: per view tested/skipped/kept/forced/stock | %s; forced: unknown draw 0, hook taken 0, pass order 0, start 0; start guard armed 0 (cut or pause); switches to stock 0 (water seen), to test 0' % q)
                put(x, 'water skip: spatial guard (slack 0.010 deg, proofs up to 8 frames old): view-frames drawn because the camera left the directions proven dry %s; proofs 1; frames' % '/'.join([str(n['guard'])] * 4))
            x += 2
    if fault is not None:
        put(next(a for a, lab in marks if lab == fault) + 3, 'EXCEPTION caught in a hook')
    if cap:
        put(0.5, 'perf: headset at 90 Hz (measured by DCS Control at launch)')
    if late_kill:
        put(t - 1, 'empty items skip: KILLED: ' + late_kill)
    at = lambda s: T0 + dt.timedelta(seconds=s)  # noqa: E731
    arm = os.path.join(root, 'rig', 'nightgains_ng_1221-2350_off')
    os.makedirs(arm)
    with open(os.path.join(arm, 'marks.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('time\tqpc\tlabel\n' + ''.join('%s\t0\t%s\n' % (at(a).isoformat(), lab) for a, lab in sorted(marks, key=lambda x: x[0])))
    with open(os.path.join(arm, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
        fh.write(''.join('%s %s\n' % (at(a).strftime('%H:%M:%S.%f')[:-3], l) for a, l in sorted(log, key=lambda x: x[0])))
    if error:
        with open(os.path.join(arm, 'run.json'), 'w', encoding='utf-8') as fh:
            json.dump(dict(error=error), fh)
    return arm


class T(unittest.TestCase):
    def read(self, **kw):
        with tempfile.TemporaryDirectory() as d:
            write(d, **kw)
            self.assertEqual(ng.main(['--run', d]), 0)
            return ng.read(ng.find_arm(d))

    def test_both_save(self):
        r = self.read()
        self.assertEqual({k: v[0] for k, v in r['verdicts'].items()}, {'empty items': 'GO', 'hidden water': 'GO'}, r['verdicts'])
        g = r['legs']
        self.assertEqual([(g[k]['rt']['n'], len(g[k]['pairs'])) for k in ('ws', 'wt', 'es')], [(8, 8), (6, 6), (6, 6)])
        self.assertAlmostEqual(g['es']['rt']['mean'], -1.0, delta=0.08)
        self.assertAlmostEqual(g['ws']['ft']['mean'], -0.4, delta=0.08)
        self.assertAlmostEqual(r['evidence']['es']['left_out'], 2100)
        w = r['evidence']
        self.assertAlmostEqual(w['ws']['skipped'] / w['ws']['views'], 0.75)
        self.assertEqual(w['wt']['guard'], w['wt']['views'])
        self.assertEqual(g['es']['cpu'], 1.0)

    def test_nothing_saved(self):
        r = self.read(ws=0.0, es=0.0, noise=0.02)
        self.assertEqual([v[0] for v in r['verdicts'].values()], ['NO-GO', 'NO-GO'], r['verdicts'])

    def test_identity_and_kill(self):
        self.assertIn('identity', self.read(diff=3)['verdicts']['empty items'][1])
        self.assertEqual(self.read(kill='the counts read back are not 0')['verdicts']['empty items'][0], 'NO-GO')
        self.assertEqual(self.read(kill='a vtable slot was taken by another part')['verdicts']['empty items'][0], 'OPEN')

    def test_late_list_is_not_counted(self):
        r = self.read(warm=62)     # starts inside the first ON block: only what is behind it counts
        p = r['legs']['es']['pairs']
        self.assertTrue(any(not x['clean'] for x in p) and any(x['clean'] for x in p), p)
        self.assertAlmostEqual(r['legs']['es']['rt']['mean'], -1.0, delta=0.1)
        self.assertEqual(self.read(warm=500)['legs']['es']['rt']['n'], 0)

    def test_turning_costs(self):
        self.assertEqual(self.read(wt=0.4)['verdicts']['hidden water'][0], 'NO-GO')

    def test_noise_leaves_it_open(self):
        self.assertEqual(self.read(ws=-0.2, noise=2.0)['verdicts']['hidden water'][0], 'OPEN')

    def test_key_not_taken(self):
        self.assertEqual(self.read(water_on='0')['legs']['ws']['rt']['n'], 0)

    def test_fault_in_its_leg(self):
        v = self.read(fault='wt 3 on')['verdicts']
        self.assertEqual((v['hidden water'][0], v['empty items'][0]), ('NO-GO', 'GO'))

    def test_one_turning_cycle_is_counted(self):
        one = (('wt', 1),)
        self.assertEqual({k: v[0] for k, v in self.read(legs=one)['verdicts'].items()}, {'hidden water, turning': 'COUNTED'})
        self.assertIn('75 % skipped', self.read(legs=one, turn_guard=False)['verdicts']['hidden water, turning'][1])
        self.assertEqual(self.read(legs=one, water_on='3', fault='wt 3 on')['verdicts']['hidden water, turning'][0], 'NO-GO')

    def test_at_the_cap_the_loop_decides_nothing(self):
        for kw in ({}, dict(ws=0.0, es=0.0, noise=0.02)):
            r = self.read(cap=90, **kw)
            self.assertEqual([v[0] for v in r['verdicts'].values()], ['OPEN', 'OPEN'], r['verdicts'])
            self.assertIn('scene capped: ', r['verdicts']['empty items'][1])

    def test_lost_frames_are_no_go(self):
        self.assertEqual({k: v[0] for k, v in self.read(dips='es')['verdicts'].items()}, {'empty items': 'NO-GO', 'hidden water': 'GO'})
        for leg in ('ws', 'wt'):
            v = self.read(dips=leg)['verdicts']
            self.assertEqual((v['hidden water'][0], v['empty items'][0]), ('NO-GO', 'GO'), v)
            self.assertIn('loses frames', v['hidden water'][1])

    def test_no_go_beside_a_kill_or_an_error(self):
        self.assertEqual(self.read(late_kill='a vtable slot was taken by another part')['verdicts']['empty items'][0], 'OPEN')
        v = self.read(error='the view is wrong')['verdicts']
        self.assertEqual([x[0] for x in v.values()], ['OPEN', 'OPEN'])
        self.assertIn('the view is wrong', v['hidden water'][1])

    def test_no_data(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(ng.main(['--run', d]), 0)


if __name__ == '__main__':
    unittest.main(buffer=True)
