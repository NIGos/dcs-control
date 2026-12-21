"""Tests of readout_fgprio.py on a made-up round: the verdicts, and the pairs of the plan."""
import datetime as dt
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_fgprio as fp

T0 = dt.datetime(2026, 12, 22, 1, 0, 0)


def flight(late=(20, 10), loop=(12.0, 12.0), took=2, tail=()):
    """One round: late submissions a second of 90 and loop ms, each (at 0, at 2)."""
    d = tempfile.mkdtemp()
    arm = os.path.join(d, 'rig', 'fgoffset_fgn_1222-0100_off')
    os.makedirs(arm)
    lines, qv, marks, prev, ms = [], [], [], 0, lambda s: 1000.0 * s
    rec = lambda s, op, r, a, b, c: lines.append((ms(s), 'seq=1 ms=%.3f tid=1 phase=I op=%s result=%d dur_us=0 a=%d b=%d c=%d' % (ms(s), op, r, a, b, c)))
    rec(1, 'adaptive_switch', 228, 3, 0, 0)
    for i, v in enumerate(fp.PLAN + [0]):
        t = 10 + 20 * i
        if v != prev:
            rec(t, 'live_settings', 262, v, prev, 0)
            rec(t + 0.01, 'presenter_transition', 961, v, took if v else 0, 0)
        prev = v
        marks.append((T0 + dt.timedelta(seconds=t), 'prio %d %s' % (i + 1, 'on' if v else 'off') if i < 12 else 'prio end'))
        for s in range(20 if i < 12 else 0):
            wob = (i * 7 + s) % 3
            rec(t + s + 0.5, 'submission_timing', 1, 45 | 45 << 16, late[v // 2] + wob, 0)
            if s % 2:
                at = (T0 + dt.timedelta(seconds=t + s)).strftime('%H:%M:%S.000')
                qv.append('%s perf: fps=30.0 ft p50/p95=33.3/34.5 ms render-thread busy=59%% gpu util=74%% (dcs 71%%) verdict=CPU-bound engine=on governor=0' % at)
                qv.append('%s small exact2: 2.0 s block=0 master=on | frames=60 rt_us/f=%.1f | x' % (at, 1000 * loop[v // 2] + 10 * wob))
    for x in tail:
        rec(*x)
    with open(os.path.join(arm, 'ofxr-bridge-flight-1.log'), 'w') as fh:
        fh.write('\n'.join(l for _, l in sorted(lines)) + '\n')
    with open(os.path.join(arm, 'DcsQvCull.log'), 'w') as fh:
        fh.write('\n'.join(qv) + '\n')
    with open(os.path.join(arm, 'marks.tsv'), 'w') as fh:
        fh.write('time\tqpc\tlabel\n' + ''.join('%s+01:00\t0\t%s\n' % (t.strftime('%Y-%m-%dT%H:%M:%S.%f'), lab) for t, lab in marks))
    return d


def verdict(**k):
    import json
    d = flight(**k)
    assert fp.main(['--run', d]) == 0
    return json.load(open(os.path.join(d, 'readout-fgprio.json'), encoding='utf-8'))


def test_all():
    assert verdict()['verdict'] == 'GO'
    assert verdict(late=(20, 20))['verdict'] == 'NOT RESOLVED'
    assert verdict(late=(10, 20))['verdict'] == 'NO-GO'
    x = verdict(loop=(12.0, 12.3))
    assert x['verdict'] == 'NO-GO' and 'render thread pays' in x['why']
    x = verdict(took=0)
    assert x['verdict'] == 'INVALID' and 'did not take' in x['why']
    assert verdict(tail=[(100, 'adaptive_switch', 228, 2, 3, 0)])['verdict'] == 'INVALID'
    assert verdict(tail=[(300, 'live_settings', 262, 2, 0, 0)])['verdict'] == 'INVALID'


if __name__ == '__main__':
    test_all()
    print('ok test_all')
