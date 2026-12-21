"""Synthetic test of readout_owncockpit.py (Q64, the cockpit price). No flight, no DCS.
py -3 -I test_readout_owncockpit.py"""
import datetime as dt
import json, os, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_readout_towncensus as tt    # noqa: E402  (its window() writes the census's own lines)
import readout_owncockpit as oc         # noqa: E402

T = dt.datetime(2026, 12, 17, 2, 0, 0)
fails = 0


def check(ok, what, detail=''):
    global fails
    print(('ok   ' if ok else 'FAIL ') + what + ('' if ok else ' | ' + str(detail)[:500]))
    fails += not ok


def bench(path, at, copied=520.0, live=570.0, aa=0.0, skip=None, code=0):
    out = [f'session of {at:%Y-%m-%d %H:%M}']
    for s in oc.SCENES:
        up = 20 if s == 's3a_f2_ramp' else 0
        for a in ('copied', 'live', 'again', 'again', 'live', 'copied'):
            if (s, a) == skip:
                continue
            v = {'copied': copied, 'live': live, 'again': live + aa}[a] + up
            out += [f'== {s}.own {a} exit {code} ==', '  left to DCS  0 %:   1.0 +- 8.4  (59 of ours)', f'  left to DCS  5 %:   {v:.1f} +- 8.7  (15.1 of ours a run)', '  left to DCS 10 %:   9.0 +- 1']
    with open(path, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(out))


def fly(w1=None, w2=None, n2=15, b1=None, b2=None, cam=None, others=(('RazerAppEngine', 0.25),), log=True, marks=None, orbit=True, at1=-20, at2=12):
    run = tempfile.mkdtemp(prefix='ownc')
    d = os.path.join(run, 'rig', 'owncockpit_cock_1217-0155_off')
    os.makedirs(d)
    base = dict(items=1479, refused=283, us=0.95)           # 4 views: 5,916 items, 1,132 left
    ws = [tt.window(1, **{**base, **(w1 or {})}) for _ in range(15)] + [tt.window(1, last=1, **{**base, **(w1 or {})})] + [tt.window(2, **{**base, **(w2 or {})}) for _ in range(n2)]
    with open(os.path.join(d, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
        fh.write(''.join(f'02:00:00.000 {l}\n' for l in ['own census: on, measure only', tt.PASSED] + [l for w in ws for l in w] + ['own census: off']))
    iso = lambda s: (T + dt.timedelta(seconds=s)).isoformat() + '.1234567+01:00'
    with open(os.path.join(d, 'marks.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t1\t{l}\n' for s, l in (marks or ((-25, 'orbit seq 1 F1'), (-20, 'settle'), (0, 'block 1'), (150, 'block 2'), (300, 'end')))))
    if orbit:
        with open(os.path.join(d, 'orbit.tsv'), 'w', encoding='utf-8') as fh:
            fh.write('real\tmodel\tseq\tmode\tcmdAz\tcamAz\tcamEl\tcamDist\tlookAz\townHdg\townAlt\townSpeed\tleg\n')
            for s in range(0, 370):
                m, dist, leg = s, 40.5 if 15 <= s < 21 else 5.3, 1
                m, dist, leg = cam(s, m, dist, leg) if cam else (m, dist, leg)
                fh.write(f'{100 + s}\t{m}\t{1 if s >= 20 else -1}\toff\t\t0\t9\t{dist}\t0\t190\t247\t0\t{leg}\n')
    if log:
        with open(os.path.join(d, 'load.tsv'), 'w', encoding='utf-8') as fh:
            fh.write('time\tcores\tpid\tprocess\n' + ''.join(f'{iso(s)}\t{c}\t7\t{p}\n' for s in range(-60, 330, 10) for p, c in (('DCS', 4.2), ('pi_server', 0.8), ('pwsh', 0.4)) + tuple(others)))
        with open(os.path.join(d, 'cpuperf.tsv'), 'w', encoding='utf-8') as fh:
            fh.write('time\tcpu0\tcpu1\n' + ''.join(f'{iso(s)}\t100\t110\n' for s in range(0, 300, 10)))
    if b1 is not False:
        bench(os.path.join(run, 'own-bench-before.txt'), T + dt.timedelta(minutes=at1), **(b1 or {}))
    if b2 is not False:
        bench(os.path.join(run, 'own-bench-after.txt'), T + dt.timedelta(minutes=at2), **(b2 or {}))
    return run


def read(run):
    sys.stdout, keep = open(os.devnull, 'w'), sys.stdout
    try:
        oc.main(['--run', run])
    finally:
        sys.stdout.close()
        sys.stdout = keep
    with open(os.path.join(run, 'readout-owncockpit.json'), encoding='utf-8') as fh:
        return json.load(fh)


def is_(what, want, run, said=''):
    v = read(run)
    check(v['verdict'].startswith(want) and said in v['verdict'] + ' '.join(v['lines']), f'{what} -> {want}', v)
    return v


def main():
    # by hand: 4784 ours, 1132 left, 0.95 us, price 0.540 + 0.025: 4784 * 0.965 * 0.385 - (1132 + 167.4) * 0.24 - 30 = 1435 us
    v = is_('0.95 us on a quiet PC', 'PARKED (shader reload not seen)', fly(w1=dict(ev=dict(shaders_seen=0)), w2=dict(ev=dict(shaders_seen=0))))
    check('net 1.44 ms' in v['lines'][0] and any('own price 0.540 us (copied, s3a_f2_ramp: before 540, after 540 ns)' in l for l in v['lines']), 'the numbers, the dearest scene and the two extras', v['lines'])
    check(any('110 % of its nominal' in l for l in v['lines']) and any('pi_server 0.80' in l for l in v['lines']), 'clock and programs are named', v['lines'])
    is_('1.00 us', 'PROTOTYPE', fly(dict(us=1.0), dict(us=1.0)))
    is_('0.82 us', 'CLOSED', fly(dict(us=0.82), dict(us=0.82)))
    v = is_('the lower block counts', 'PARKED', fly(dict(us=1.0), dict(us=0.96)))
    is_('blocks too far apart', 'INVALID', fly(dict(us=1.0), dict(us=0.94)), 'moved')
    is_('a dearer price of ours that day', 'CLOSED', fly(b1=dict(copied=650.0), b2=dict(copied=650.0)))
    is_('a short block', 'INVALID', fly(n2=11))
    is_('a changed value with no event', 'KILL', fly(w2=dict(none=[0, 0, 0, 0, 1, 0])))
    is_('a buffer nothing told of: the live price', 'PARKED', fly(dict(us=1.0), dict(us=1.0, bufs=(9, 1))), '(live, s3a_f2_ramp: before 590')
    is_('another scene', 'INVALID', fly(dict(items=1300), dict(items=1300)), 'another scene')
    is_('an item that was ours is refused', 'NO VERDICT', fly(w2=dict(turned=[0] * 8 + [1] + [0] * 3)))

    # the view
    is_('no camera log', 'INVALID', fly(orbit=False), 'no camera log')
    is_('outside for ten seconds of block 2', 'INVALID', fly(cam=lambda s, m, d, l: (m, 40.5 if 250 <= s < 260 else d, l)), 'outside the cockpit in 3 %')
    is_('outside before the blocks and after them', 'PARKED', fly(cam=lambda s, m, d, l: (m, 40.5 if s < 40 or s > 355 else d, l)))
    is_('a restart inside the blocks', 'INVALID', fly(cam=lambda s, m, d, l: (m, d, l) if s < 200 else (s - 200, d, 2)), 'restarted')
    is_('a camera log that cannot be placed', 'INVALID', fly(marks=((0, 'block 1'), (150, 'block 2'), (300, 'end'))), 'placed in time')
    is_('a long lead: outside at the end of block 2', 'INVALID', fly(cam=lambda s, m, d, l: (m + 40, 40.5 if 335 <= s < 344 else d, l)), 'outside the cockpit')
    is_('marks missing', 'INVALID', fly(marks=((0, 'block 1'), (300, 'end'))), 'marks')

    # the PC
    is_('Tobii GameHub runs', 'NO VERDICT (a busy PC: TobiiGameHub 1.1 cores; it would be PARKED)', fly(others=(('TobiiGameHub', 1.1),)))
    is_('closed all the same', 'CLOSED', fly(dict(us=0.82), dict(us=0.82), others=(('TobiiGameHub', 1.1),)))
    is_('no load log', 'NO VERDICT (the load of other programs is not known', fly(log=False))

    # the bench
    for what, kw in (('no bench after', dict(b2=False)), ('equal arms apart', dict(b1=dict(aa=31.0))), ('it moved', dict(b2=dict(copied=571.0))), ('a run missing', dict(b1=dict(skip=('s2b_low_f2', 'again')))),
                     ('a run failed', dict(b1=dict(code=3))), ('too early', dict(at1=-61)), ('too late', dict(at2=70)), ('before and after swapped', dict(at1=12, at2=-20))):
        is_(f'bench, {what}: near a limit', 'OPEN', fly(dict(us=0.97), dict(us=0.97), **kw), 'the old mean')
    is_('no bench, far from a limit', 'CLOSED', fly(dict(us=0.75), dict(us=0.75), b1=False, b2=False))
    at, mean, bad = oc.bench(SESSION3) if os.path.isfile(SESSION3) else (1, {'copied': {'s3a_f2_ramp': 550}}, [])
    check(not bad and abs(mean['copied']['s3a_f2_ramp'] - 550) < 1, 'a real session reads as it was read by hand', (at, bad))

    import early
    for what, cam, want in (('in the cockpit', None, 0), ('outside', lambda s, m, d, l: (m, 40.5, l), 3)):
        d = os.path.join(fly(cam=cam), 'rig', 'owncockpit_cock_1217-0155_off')
        sys.stdout, keep = open(os.devnull, 'w'), sys.stdout
        try:
            rc = oc.main(['--early', '--arm', d, '--item', 'owncockpit', '--arm-name', 'cock'])
        except SystemExit as e:
            rc = e.code
        finally:
            sys.stdout.close()
            sys.stdout = keep
        check(rc == want, f'early: {what} -> exit {want}', rc)
    print(f'{fails} failed')
    return 1 if fails else 0


SESSION3 = os.environ.get('OWN_BENCH_SESSION', '')
if __name__ == '__main__':
    sys.exit(main())
