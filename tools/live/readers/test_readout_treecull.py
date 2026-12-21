"""test_readout_treecull.py (2026-12-16): readout_treecull.py on made-up starts laid out by the starter's plan, with planted faults.
  py -3 -I test_readout_treecull.py"""
import datetime as dt
import json
import os
import random
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_treecull as r  # noqa: E402

T0 = dt.datetime(2026, 12, 16, 23, 57, 0)   # over midnight
VB = ('vb spread: 2.0 s block=%d stride=256 passes=0x5 timing=35 | frames=60 | draws seen=4080 (%.1f/f) spread=0 stock=0 near-miss=0 | gpu frames=60 dropped=0 disjoint=0 '
      'gbuffer_ms=%.4f (12.00 passes/f) billboard_ms=%.4f (68.0 draws/f) cascade_ms=0.0000 (0.00 passes/f) | flat_ms=0.6000 (5.50 passes/f) flat_billboard_ms=%.4f (56.0 draws/f)')
LEVER = ('tree cull lever %s: v=1 mode=3 sec=%.1f dcs_frames=60 frames=%d gate_closed=0 tree_frames=%d cut_frames=%d cut_l=60 cut_r=60 timed_frames=4 price_ms=%.5f cut_ms=0.01 '
         'gpu_batches=120 gpu_refused=%d trees=1000 kept=200 dropped_pct=80.00 unknown_shader=0 state_off=0 checks_l=%d checks_r=%d check_bad=%d controls=%d control_bad=%d check_unable=%d latch=-')
PERF = 'perf: fps=30.0 ft p50/p95=33.4/34.2 ms render-thread busy=59% gpu util=74% (dcs 71%) verdict=capped governor=0'


def block(g, say, t, sec, tag, on, was_on, saved, price, noise, trees0, cut, off_cuts, gb, flat=0.3):
    """One block's lines at the times of round 20261217-0227: the file is read up to 1.02 s late, a new clock line begins then, the lever culls 2.1 s after it was
    switched on and its first line comes 2 to 4 s after that moment."""
    tick = 1.013
    r = g.uniform(0.01, 1.02)
    at = lambda s: t + dt.timedelta(seconds=s)
    share = lambda a, b: 0.0 if not on else 1.0 if was_on else max(0.0, min(1.0, (b - (r + 2.1)) / (b - a)))
    out = []
    a = r
    while a + 2 * tick < sec:
        b = a + 2 * tick
        s = share(a, b) * saved
        out.append((b, VB % (tag, 68.0, 6.5 - gb * s + g.gauss(0, 0.01), trees0 - s + g.gauss(0, noise), flat)))
        out.append((b, PERF))
        a = b
    if on or off_cuts:
        a, b = (r, r + g.choice((2, 3, 4)) * tick) if not was_on else (r - 2 * tick, r)
        while b < sec:
            if b > 0:
                out.append((b, LEVER % ('window', b - a, 60, 60, int(cut * (share(a, b) if on else 1)), price + g.gauss(0, 0.0005), 0, 0, 0, 0, 0, 0, 0)))
            a, b = b, b + 2 * tick
    for s, l in sorted(out):
        say(at(s), l)


def make(root, saved=(0.28, 0.18), price=(0.012, 0.010), noise=0.004, bad=0, control_bad=0, checks=70, refused=0, cut=60, off_cuts=False, spoil=0, gb=1.0, early=False, seed=1, unable=0, seconds=(8, 10)):
    g = random.Random(seed)
    arm = os.path.join(root, 'rig', 'treecull_tc_1216-2357_off')
    os.makedirs(arm, exist_ok=True)
    t, marks, log = T0, [], []
    say = lambda at, s: log.append(at.strftime('%H:%M:%S.') + '%03d ' % (at.microsecond // 1000) + s)

    def mark(lab):
        marks.append('%s+01:00\t0\t%s' % (t.isoformat(), lab))

    def phase(view, sec, tag, on, ident=False):
        nonlocal t
        n = 0
        for k in range(2, sec + 1, 2):
            at = t + dt.timedelta(seconds=k - 0.4)
            i = 0 if view == 'f1' else 1
            noisy = g.gauss(0, noise)
            trees = (0.9, 0.7)[i] - (saved[i] if on else 0) + noisy
            say(at, VB % (tag, 68.0, 6.5 - (gb * saved[i] if on else 0) + g.gauss(0, 0.01), trees, 0.3))
            say(at, PERF)
            if on or off_cuts:
                n += 1
                c = checks * k // sec if ident else 0
                for kind in ('window', 'total'):
                    say(at, LEVER % (kind, 2.0, 60, 60, cut, price[i] + g.gauss(0, 0.0005), refused, c, c, bad if ident else 0, c, control_bad if ident else 0, unable if ident else 0))
        t += dt.timedelta(seconds=sec)

    for view in ('f1', 'f2'):
        mark('ident ' + view)
        phase(view, 40, 0, True, True)
        mark('after')
        t += dt.timedelta(seconds=10)
    if early:
        mark('early-now')
    else:
        for view, base in (('f2', 200), ('f1', 100)):
            for k in range(1, 17):
                on = k % 4 in (2, 3)
                mark('%s block %d %s' % (view, k, 'on' if on else 'off'))
                i, was_on, sec = 0 if view == 'f1' else 1, k % 4 == 3, seconds[1 if k % 4 == 2 else 0] + 0.2
                block(g, say, t, sec, base + k if k > 2 * spoil else 0, on, was_on, saved[i], price[i], noise, (0.9, 0.7)[i], cut, off_cuts, gb)
                t += dt.timedelta(seconds=sec)
            mark('to f1' if view == 'f2' else 'end')
    open(os.path.join(arm, 'marks.tsv'), 'w', encoding='utf-8').write('time\tqpc\tlabel\n' + '\n'.join(marks) + '\n')
    open(os.path.join(arm, 'DcsQvCull.log'), 'w', encoding='utf-8').write('\n'.join(log) + '\n')
    json.dump({}, open(os.path.join(arm, 'run.json'), 'w'))
    return arm


def main():
    fails = 0
    r.v33.unproven = lambda *a, **k: ''       # the proof of a start has its own tests
    tmp = tempfile.mkdtemp(prefix='treecull-')
    try:
        def case(what, want, word='', **kw):
            nonlocal fails
            d = os.path.join(tmp, str(len(os.listdir(tmp))))
            o = r.judge(make(d, **kw))
            ok = o['verdict'] == want and word in o['why']
            fails += not ok
            print('PASS' if ok else 'FAIL', what, '' if ok else '| %s (%s)' % (o['verdict'], o['why']))
            return o
        o = case('the price run\'s figures: GO, over midnight', 'GO')
        ok = all(len(v['pairs']) == 8 and abs(v['saved'][0] - w) < 0.005 and v['saved'][2] - v['saved'][1] < 0.02 for v, w in zip(o['views'], (0.28, 0.18)))
        fails += not ok
        print('PASS' if ok else 'FAIL', '... 8 pairs a view, the planted saving read back')
        full = 0
        for seed in range(40):
            o = r.judge(make(os.path.join(tmp, 's%d' % seed), seed=seed))
            full += o['verdict'] == 'GO' and all(len(v['pairs']) == 8 and abs(v['saved'][0] - w) < 0.006 for v, w in zip(o['views'], (0.28, 0.18)))
        fails += full != 40
        print('PASS' if full == 40 else 'FAIL', '... the file read 0 to 1 s late: 8 pairs a view and the whole saving in %d of 40 starts' % full)
        o = r.judge(make(os.path.join(tmp, 'short'), seconds=(8, 8)))
        ok = any(len(v['pairs']) < 8 for v in o['views'])
        fails += not ok
        print('PASS' if ok else 'FAIL', 'planted: 8 s where the lever is switched on are too short: pairs lost, no GO')
        case('one frame in hundreds not compared: goes on', 'GO', unable=2)
        case('ten times the spread: still resolved', 'GO', noise=0.04)
        case('F2 saves 0.05: KILL', 'KILL', 'f2 saves at most', saved=(0.28, 0.05))
        case('F2 around the limit, loud: not resolved', 'NOT RESOLVED', 'f2: lower bound', saved=(0.28, 0.11), noise=0.08)
        case('the price over a fifth: KILL', 'KILL', 'f2 costs', price=(0.012, 0.045))
        case('one differing batch: KILL', 'KILL', 'differ', bad=1)
        case('the control differs: never a GO', 'NOT RESOLVED', 'control', control_bad=1)
        case('too few comparisons', 'NOT RESOLVED', 'wanted', checks=20)
        case('batches the shaders refused', 'NOT RESOLVED', 'refused', refused=3)
        case('the check could not compare (flight 20261217-0227)', 'NOT RESOLVED', 'could not compare 1058', checks=0, unable=1058)
        case('ON did not cull', 'NOT RESOLVED', 'f1: 0 clean pairs', cut=0)
        case('OFF culled', 'NOT RESOLVED', 'clean pairs', off_cuts=True)
        case('two pairs lost: no GO', 'NOT RESOLVED', '6 of 8', spoil=2)
        case('the passes got slower: the clock is not believed', 'NOT RESOLVED', 'not believed', gb=-1.0)
        r.early.fly_reached = lambda arm: True
        r.early.LOG_STALE_S = 1e9
        for what, want, kw in (('watchdog: goes on', 0, {}), ('watchdog: a differing bit ends the start as planned', 3, dict(bad=1)), ('watchdog: the lever does not cull', 3, dict(cut=0))):
            arm = make(os.path.join(tmp, str(len(os.listdir(tmp)))), early=True, **kw)
            c = r.main(['--early', '--arm', arm, '--item', 'treecull'])
            fails += c != want
            print('PASS' if c == want else 'FAIL', what, c)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print('%d failures' % fails)
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
