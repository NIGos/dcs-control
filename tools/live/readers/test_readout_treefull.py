"""test_readout_treefull.py (2026-12-17): readout_treefull.py on made-up starts; the guard's own blocks are test_readout_treelow.py's. py -3 -I test_readout_treefull.py"""
import datetime as dt
import json
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_treefull as r  # noqa: E402

T0 = dt.datetime(2026, 12, 18, 5, 0, 0)


def lever(mode, cut, closed=0, checks=0, bad=0, refused=0, unknown=0):
    return ('tree cull lever window: v=1 mode=%d sec=1.0 dcs_frames=45 frames=45 gate_closed=%d tree_frames=45 cut_frames=%d cut_l=%d cut_r=%d timed_frames=3 price_ms=0.02 cut_ms=0.01 '
            'gpu_batches=90 gpu_refused=%d trees=100 kept=50 dropped_pct=50.00 unknown_shader=%d state_off=0 checks_l=%d checks_r=%d check_bad=%d controls=%d control_bad=0 check_unable=0'
            % (mode, closed, cut, cut, cut, refused, unknown, checks, checks, bad, checks))


def make(root, name, phases, yaw=40.0, proven=3, opens=20, early_cut=False, unproven=False, **kw):
    arm = os.path.join(root, name)
    os.makedirs(os.path.join(arm, 'tap'))
    t, marks, log, tap = T0, [], [], []
    put = lambda to, at, s: to.append(at.strftime('%H:%M:%S.') + '%03d ' % (at.microsecond // 1000) + s)
    for lab, sec in phases:
        marks.append('%s+01:00\t0\t%s' % (t.isoformat(), lab))
        for k in range(1, sec):
            at = t + dt.timedelta(seconds=k, milliseconds=300)
            if lab == 'lead':
                if k == 5:
                    put(log, at, 'tree cull gate: open (GPU minus render thread 5.00 ms, mean of 5 s)')
            elif lab.startswith('gate'):
                first = lab == 'gate f1'
                if first and k == proven + opens:
                    put(log, at - dt.timedelta(milliseconds=200), 'tree cull: pixel shader and input layout 1: 2 culled batches equal to the packed ones, culled from now on')
                if first and k == opens and opens:
                    put(log, at, 'tree cull gate: open (GPU minus render thread 3.00 ms, mean of 5 s)')
                op = opens and (not first or k >= proven + opens)
                put(log, at, lever(2, 45 if op or (early_cut and k == 5) else 0, 0 if op else 45))
            elif lab.startswith('prove'):
                put(log, at, lever(3, 45 if kw.get('proves', True) and k > 6 else 0, checks=2, bad=kw.get('first_bad', 0) if k == 9 else 0, unknown=kw.get('unknown', 0)))
                if k == 8:
                    put(log, at, 'tree cull status: ' + kw.get('status', 'culling'))
                if k == 6 and kw.get('proves', True):
                    put(log, at, 'tree cull: pixel shader and input layout 1: 2 culled batches equal to the packed ones, culled from now on')
            elif lab.startswith(('turn', 'ident')):
                put(log, at, lever(3, 45, checks=kw.get('checks', 2), bad=kw.get('bad', 0) if k == 9 else 0, unknown=kw.get('unknown', 0)))
                put(tap, at, 'SIMULATED HEAD ACTIVE: program #2 mode=targets base origin; views located 1; last yaw %.2f pitch 0.00 deg' % (yaw if k % 2 else -yaw))
        t += dt.timedelta(seconds=sec)
    marks.append('%s+01:00\t0\tend' % t.isoformat())
    if unproven:
        put(log, t, 'tree cull: pixel shader and input layout 2: not proven in 64 tries, its batches stay packed')
    for f, x in (('marks.tsv', ['time\tqpc\tlabel'] + marks), ('DcsQvCull.log', log), ('tap/rigtap.log', tap)):
        open(os.path.join(arm, f), 'w', encoding='utf-8').write('\n'.join(x) + '\n')
    json.dump({}, open(os.path.join(arm, 'run.json'), 'w'))
    return arm


def main():
    fails, tmp = 0, tempfile.mkdtemp(prefix='treefull-')
    r.v33.unproven = lambda *a, **k: ''
    r.low.judge = lambda *a, **k: dict(verdict=guard[0], why='made up')
    r.low.render = lambda *a: ''
    guard = ['PASS']
    P1, P2 = [('lead', 10), ('prove f1', 20), ('gate f1', 60), ('turn f1', 40), ('gate f2', 30)], [('prove f1', 20), ('ident f1', 40), ('to f2', 10), ('ident f2', 40)]
    try:
        def case(what, want, word='', low=None, other=None, g='PASS'):
            nonlocal fails
            guard[0] = g
            root = tempfile.mkdtemp(dir=tmp)
            arms = dict(low=make(root, 'low', P1, **(low or {})))
            if other is not False:
                arms['map'] = make(root, 'map', P2, **(other or {}))
            o = r.judge(arms)
            r.render(o)
            ok = o['verdict'] == want and word in o['why']
            fails += not ok
            print('PASS' if ok else 'FAIL', what, '' if ok else '| %s (%s)' % (o['verdict'], o['why']))
        case('all five parts', 'PASS')
        case('the gate never opens', 'NOT RESOLVED', 'never opened', low=dict(opens=0))
        case('planted: a differing bit in the first minute', 'STOP', 'differ in prove f1', low=dict(first_bad=1))
        case('planted: ... of the other map', 'STOP', 'differ in prove f1', other=dict(first_bad=1))
        case('culled with the gate shut', 'NOT RESOLVED', 'gate shut', low=dict(early_cut=True))
        case('culled before the proof', 'NOT RESOLVED', 'before the first proof', low=dict(early_cut=True, proves=False))
        case('a pair that was not proven', 'NOT RESOLVED', 'not proven', low=dict(unproven=True))
        case('the head did not turn', 'NOT RESOLVED', 'did not turn', low=dict(yaw=3.0))
        case('a differing bit while turning', 'STOP', 'differ in turn f1', low=dict(bad=1))
        case('a differing bit on the other map', 'STOP', 'differ in ident', other=dict(bad=1))
        case('trees of the other map unknown', 'NOT RESOLVED', 'unknown shader', other=dict(checks=0, unknown=9))
        case('the second start is missing', 'NOT RESOLVED', 'map: not flown', other=False)
        case('the guard says STOP', 'STOP', 'guard: STOP', g='STOP')
        guard[0] = 'PASS'
        r.low.early.fly_reached = lambda arm: True
        r.low.early.LOG_STALE_S = 1e9
        r.low.early.common = lambda *a, **k: ([], [])
        for what, want, kw in (('watchdog of the second start: goes on', 0, {}), ('... without large batches too', 0, dict(checks=0)), ('... a differing bit ends it', 3, dict(bad=1))):
            c = r.main(['--early', '--arm', make(tempfile.mkdtemp(dir=tmp), 'map', P2[:3], **kw), '--item', 'treefull'])
            fails += c != want
            print('PASS' if c == want else 'FAIL', what, '' if c == want else c)
        unk = 'NOT CULLING: the packing draws with a vertex shader the cull does not know'
        for what, arm, want, kw in (('first minute, low: a pair proven: goes on', 'low', 0, {}),
                                    ('planted, low: 20261217-1245, the shader not known: ends', 'low', 3, dict(proves=False, unknown=9, status=unk)),
                                    ('planted, low: nothing proven, no reason given: ends', 'low', 3, dict(proves=False, status='NOT CULLING YET: no pair proven')),
                                    ('planted, low: off for the session: ends', 'low', 3, dict(status='OFF for this session: x')),
                                    ('first minute, map: no large batch in the cockpit: goes on', 'map', 0, dict(proves=False, status='idle: no batch large enough')),
                                    ('planted, map: the shader not known: ends', 'map', 3, dict(proves=False, unknown=9, status=unk)),
                                    ('low: a pair proven, another shader not known: goes on', 'low', 0, dict(status=unk)),
                                    ('planted, low: a differing bit: ends, as an answer', 'low', 3, dict(first_bad=1)),
                                    ('planted, map: the lever cannot run: ends', 'map', 3, dict(proves=False, status='OFF: the lever cannot run (see above)')),
                                    ('planted, map: the packing has not settled: ends', 'map', 3, dict(proves=False, status='NOT CULLING: the packing has not settled which shader')),
                                    ('planted, map: a pair not proven: ends', 'map', 3, dict(proves=False, unproven=True, status='NOT CULLING YET: x'))):
            c = r.main(['--early', '--arm', make(tempfile.mkdtemp(dir=tmp), arm, P1[:2], **kw), '--item', 'treefull', '--arm-name', arm])
            fails += c != want
            print('PASS' if c == want else 'FAIL', what, '' if c == want else c)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print('%d failures' % fails)
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
