"""test_readout_treelow.py (2026-12-17): readout_treelow.py on made-up low flights: the engine's line times (test_readout_treecull.block), the trees' time wandering
with the scene. py -3 -I test_readout_treelow.py"""
import datetime as dt
import json
import os
import random
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_treelow as r  # noqa: E402
import test_readout_treecull as t1  # noqa: E402


def make(root, saved=0.08, wander=0.11, seed=1, cut=60, bad=0, checks=70, refused=0, blocks=64, early=False, moves=0.0, jump=None):
    g = random.Random(seed)
    arm = os.path.join(root, 'rig', 'treelow_tcl_1217-0500_off')
    os.makedirs(arm, exist_ok=True)
    t, marks, log = t1.T0, [], []
    say = lambda at, s: log.append(at.strftime('%H:%M:%S.') + '%03d ' % (at.microsecond // 1000) + s)
    mark = lambda lab: marks.append('%s+01:00\t0\t%s' % (t.isoformat(), lab))
    for v in ('f2',):
        mark('ident ' + v)
        for k in range(2, 21, 2):
            at, c = t + dt.timedelta(seconds=k - 0.4), checks * k // 20
            say(at, t1.VB % (0, 68.0, 6.0, 0.4, 0.1))
            say(at, t1.PERF)
            for kind in ('window', 'total'):
                say(at, t1.LEVER % (kind, 2.0, 60, 60, cut, 0.02, refused, c, c, bad, c, 0, 0))
        t += dt.timedelta(seconds=20)
        mark('after')
        t += dt.timedelta(seconds=10)
    trees = 0.45
    if early:
        mark('early-now')
        blocks = 0
    for k in range(1, blocks + 1):
        on, was = k % 4 in (2, 3), k % 4 == 3
        mark('f2 block %d %s' % (k, 'on' if on else 'off'))
        sec = (10 if k % 4 == 2 else 8) + 0.2
        trees = min(1.0, max(0.15, trees + g.gauss(0, wander)))
        flat = max(0.01, (trees - 0.133 + g.gauss(0, 0.045)) / 2.61) + (moves if on else 0)
        t1.block(g, say, t, sec, 200 + k, on, was, saved, 0.018, 0.005, trees, cut, False, 1.0, flat)
        t += dt.timedelta(seconds=sec)
    mark('end')
    open(os.path.join(arm, 'marks.tsv'), 'w', encoding='utf-8').write('time\tqpc\tlabel\n' + '\n'.join(marks) + '\n')
    open(os.path.join(arm, 'DcsQvCull.log'), 'w', encoding='utf-8').write('\n'.join(log) + '\n')
    json.dump({}, open(os.path.join(arm, 'run.json'), 'w'))
    start = t1.T0 - dt.timedelta(seconds=100)
    open(os.path.join(arm, 'dcs.log'), 'w').write('%s INFO    DcsQvCull (Main): rig ext: orbit: clock real 50.000 model 1 seq 1 mode off rows 5\n' % (start + dt.timedelta(hours=-1, seconds=50)).strftime('%Y-%m-%d %H:%M:%S.000'))
    with open(os.path.join(arm, 'orbit.tsv'), 'w') as fh:
        fh.write('real\tmodel\tseq\tmode\tcmdAz\tcamAz\tcamEl\tcamDist\n')
        for k in range(int((t - start).total_seconds() * 4) + 8):
            fh.write('%.2f\t%.2f\t1\toff\t\t0\t0\t%.1f\n' % (k / 4, k / 4, 35.0 if jump is None or k / 4 < jump else 379468.0))
    return arm


def main():
    fails = 0
    r.v33.unproven = lambda *a, **k: ''
    tmp = tempfile.mkdtemp(prefix='treelow-')

    def say(ok, what, more=''):
        nonlocal fails
        fails += not ok
        print('PASS' if ok else 'FAIL', what, '' if ok else '| ' + more)
    try:
        def case(what, want, word='', **kw):
            o = r.judge(make(os.path.join(tmp, str(len(os.listdir(tmp)))), **kw))
            say(o['verdict'] == want and word in o['why'], what, '%s (%s)' % (o['verdict'], o['why']))
            return o
        o = case('saves 0.08 in a wandering scene: the guard holds', 'PASS')
        say(len(o['groups']) == 16 and abs(o['added'][0] + 0.08) < 0.05, '... 16 groups', str(o.get('added')))
        seen = [r.judge(make(os.path.join(tmp, 'z%d' % s), seed=s, saved=0.0)) for s in range(40)]
        sd = [r.statistics.stdev(g[k] for o in seen for g in o['groups']) for k in ('raw', 'added')]
        print('  made-up spread from group to group: %.3f ms, corrected %.3f (flight 0533: 0.072, 0.029)' % tuple(sd))
        say(0.06 < sd[0] < 0.14 and 0.025 < sd[1] < 0.045 and sum(o['verdict'] == 'PASS' for o in seen) >= 34, 'a cull that adds nothing passes', '%d of 40' % sum(o['verdict'] == 'PASS' for o in seen))
        n = lambda **kw: [r.judge(make(os.path.join(tmp, 's%s-%d' % (kw['saved'], s)), seed=s, **kw))['verdict'] for s in range(40)]
        good, worse = n(saved=0.08), n(saved=-0.10)
        print('  of 40 starts: saving 0.08: %d PASS, %d STOP; adding 0.10: %d PASS, %d STOP' % (good.count('PASS'), good.count('STOP'), worse.count('PASS'), worse.count('STOP')))
        say(good.count('PASS') >= 34 and not good.count('STOP') and worse.count('PASS') <= 2, '... the rule decides as it should in 40 starts each')
        case('adds 0.2: STOP', 'STOP', 'adds at least', saved=-0.2, wander=0.02)
        case('one differing batch: STOP', 'STOP', 'differ', bad=1)
        case('too few comparisons', 'NOT RESOLVED', 'wanted', checks=15)
        case('batches culled in few frames: the scene says nothing', 'NOT RESOLVED', 'says nothing', cut=12)
        case('cut short: groups missing', 'NOT RESOLVED', 'clean groups', blocks=40)
        case('the shadow pass itself moves with the lever: not believed', 'NOT RESOLVED', 'not believed', moves=0.05)
        case('refused batches are a report', 'PASS', refused=3)
        case('the camera goes elsewhere in block 2 (20261217-0901): nothing counts', 'NOT RESOLVED', 'clean groups', jump=145)
        o = case('... in the last group: one group lost', 'PASS', jump=100 + 30 + 63 * 8.7)
        say(len(o['lost']) == 1 and 'km from' in o['lost'][0], '... and named', str(o['lost']))
        r.early.fly_reached = lambda arm: True
        r.early.LOG_STALE_S = 1e9
        for what, want, kw in (('watchdog: goes on', 0, {}), ('watchdog: a differing bit', 3, dict(bad=1)), ('watchdog: too few comparisons', 3, dict(checks=10))):
            c = r.main(['--early', '--arm', make(os.path.join(tmp, str(len(os.listdir(tmp)))), early=True, **kw), '--item', 'treelow'])
            say(c == want, what, str(c))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print('%d failures' % fails)
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
