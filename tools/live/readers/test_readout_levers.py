"""Synthetic tests of readout_levers.py: lost frames, the headset's frame cap, a KILLED line and an error of the rig beside the gain.
No flight, no DCS.   py -3 -I test_readout_levers.py"""
import datetime as dt
import json
import os
import random
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import capcheck as cc  # noqa: E402
import readout_levers as rl  # noqa: E402

T0 = dt.datetime(2026, 12, 22, 12, 0, 0)
LEVER = dict(name='test', off={'D3D/TestKey': '0'}, on={'D3D/TestKey': '1'}, minutes=8)


def write(root, save=0.5, cap=None, dips_on=0, dips_off=0, kill=False, error=None, gb=None):
    """One start, 6 cycles off on on off. save: ms of loop; cap: the headset's Hz (the interval stays there); dips: every n-th 2 s window 6 % slower; gb: ms saved of G-buffer GPU."""
    rnd, log, marks, t, on, n = random.Random(3), [(0.0, 'perf: headset at 90 Hz (measured by DCS Control at launch)')], [(0.0, 'settle'), (20.0, 'test start')], 28.0, False, 0
    for k, w in enumerate(('off', 'on', 'on', 'off') * 6, 1):
        if (w == 'on') != on:
            on = not on
            log.append((t - 0.3, 'config: ini reloaded at 1, keys changed: D3D.TestKey %d->%d' % (not on, on)))
        marks.append((t, 'test %d %s' % (k, w)))
        for x in range(2, 21, 2):
            n += 1
            loop = 18.0 - save * on + rnd.gauss(0, 0.03)
            fps = cap - abs(rnd.gauss(0, 0.2)) if cap else 1000 / loop
            every = dips_on if on else dips_off
            if every and n % every == 0:
                fps *= 0.94
            log.append((t + x, 'perf: fps=%.1f ft p50/p95=%.1f/22.0 ms render-thread busy=95%% gpu util=80%% (dcs 78%%) verdict=CPU (0 s GPU, 2 CPU, 0 capped, 0 mixed of 2) engine=on governor=0' % (fps, 1000 / fps)))
            log.append((t + x, 'small exact2: 2.0 s block=0 master=on (PassInfoCache on) | frames=100 rt_us/f=%.1f | pass records' % (loop * 1000)))
            if gb is not None:
                log.append((t + x, 'vb spread: 2.0 s x gpu frames=100 x gbuffer_ms=%.3f' % (3.0 - gb * on + rnd.gauss(0, 0.02))))
        t += 20.7
    if kill:
        log.append((100.0, 'empty items skip: KILLED: a check'))
    marks.append((t, 'end'))
    at = lambda s: T0 + dt.timedelta(seconds=s)  # noqa: E731
    arm = os.path.join(root, 'rig', 'levers-heavy_lv_1222-1200_off')
    os.makedirs(arm)
    with open(os.path.join(arm, 'marks.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('time\tqpc\tlabel\n' + ''.join('%s\t0\t%s\n' % (at(a).isoformat(), lab) for a, lab in marks))
    with open(os.path.join(arm, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
        fh.write(''.join('%s %s\n' % (at(a).strftime('%H:%M:%S.%f')[:-3], l) for a, l in sorted(log, key=lambda x: x[0])))
    with open(os.path.join(arm, 'run.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(error=error), fh)


class T(unittest.TestCase):
    def read(self, judge=None, **kw):
        with tempfile.TemporaryDirectory() as d:
            write(d, **kw)
            plan = os.path.join(d, 'plan.json')
            with open(plan, 'w', encoding='utf-8') as fh:
                json.dump([dict(LEVER, judge=judge)], fh)
            self.assertEqual(rl.main(['--run', d, '--plan', plan]), 0)
            with open(os.path.join(d, 'readout-levers.json'), encoding='utf-8') as fh:
                g = json.load(fh)['levers'][0]
            with open(os.path.join(d, 'readout-levers.md'), encoding='utf-8') as fh:
                return g['verdict'], g['why'], fh.read()

    def test_saves(self):
        v, why, md = self.read()
        self.assertEqual(v, 'GO', why)
        self.assertIn('0 % on, 0 % off', md)

    def test_nothing_saved(self):
        self.assertEqual(self.read(save=0.0)[0], 'NO-GO')

    def test_at_the_cap_the_loop_decides_nothing(self):
        for save in (0.5, 0.0):
            v, why, md = self.read(save=save, cap=90)
            self.assertEqual(v, 'OPEN', why)
            self.assertIn('scene capped', why)
            self.assertIn('at 90 Hz', md)

    def test_gpu_time_speaks_at_the_cap(self):
        v, why, _ = self.read(judge='gbuffer', cap=90, gb=0.3)
        self.assertEqual(v, 'GO', why)

    def test_lost_frames_are_no_go(self):
        for judge, gb in ((None, None), ('gbuffer', 0.3)):
            v, why, md = self.read(judge=judge, gb=gb, dips_on=4)
            self.assertEqual(v, 'NO-GO', why)
            self.assertIn('loses frames', why)
            self.assertRegex(md, r'2\d % on, 0 % off')

    def test_the_same_lost_frames_with_dcs_alone(self):
        self.assertEqual(self.read(dips_on=5, dips_off=5)[0], 'GO')

    def test_killed(self):
        v, why, _ = self.read(kill=True)
        self.assertEqual(v, 'NO-GO')
        self.assertIn('KILLED', why)

    def test_error_of_the_rig(self):
        v, why, md = self.read(error='the view is wrong')
        self.assertEqual(v, 'OPEN')
        self.assertIn('the view is wrong', why)
        self.assertIn('The rig says: the view is wrong', md)
        self.assertEqual(self.read(save=0.0, error='the view is wrong')[0], 'NO-GO')

    def test_counting(self):
        # round 20261222-1215: 3 of 70 windows off, 16 of 71 on
        def tl(n, slow):
            return ['perf: fps=%.1f ft p50/p95=11.1/12.0 ms' % (80 if i < slow else 90) for i in range(n)]
        s = lambda x: T0 + dt.timedelta(seconds=x)  # noqa: E731
        lines = [(s(i), l) for i, l in enumerate(tl(70, 3))] + [(s(1000 + i), l) for i, l in enumerate(tl(71, 16))]
        r = cc.lost_frames(lines, [(False, s(0), s(100)), (True, s(1000), s(1100))])
        self.assertEqual((r['n_off'], r['n_on'], r['text'], r['clear']), (70, 71, '23 % on, 4 % off', True))
        # round 20261222-0352, itemsview: 14 of 71 off, 16 of 71 on
        lines = [(s(i), l) for i, l in enumerate(tl(71, 14))] + [(s(1000 + i), l) for i, l in enumerate(tl(71, 16))]
        self.assertFalse(cc.lost_frames(lines, [(False, s(0), s(100)), (True, s(1000), s(1100))])['clear'])


if __name__ == '__main__':
    unittest.main(buffer=True)
