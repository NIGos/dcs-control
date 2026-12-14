"""test_readout_r12f.py: synthetic checks of readout_r12f.py's own rows (fg_windows, rearm) and of the three specs (they load;
srvnight's kill-switch anchors and verify rows judge a synthetic log as written). py -3 -I test_readout_r12f.py"""
import datetime as dt
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_r12f as r  # noqa: E402

FAILS = []


def check(name, cond, detail=''):
    print(('ok   ' if cond else 'FAIL ') + name + ('' if cond else ': ' + str(detail)))
    if not cond:
        FAILS.append(name)


def write(p, lines):
    with open(p, 'w', encoding='utf-8', newline='\n') as fh:
        fh.write('\n'.join(lines) + '\n')


def make_arm(root, pairs_per_s=45, gap=None, rearm_ok=True, mismatch=0):
    arm = os.path.join(root, 'rig', 'srvnight_srn_1213-2200_off')
    os.makedirs(arm)
    t0 = dt.datetime(2026, 12, 13, 22, 0, 0)
    labels = [('night 1', 30), ('verify 1', 30), ('pre kill', 20), ('kill off', 2), ('engine off', 45), ('kill on', 2),
              ('engine on', 45), ('verify 2', 30), ('verify 3 ext', 30), ('night end', 20), ('end', 1)]
    marks, t = ['time\tqpc\tlabel'], t0 + dt.timedelta(seconds=10)
    spans = {}
    for lab, d in labels:
        marks.append('%s+01:00\t0\t%s' % (t.isoformat(), lab))
        spans[lab] = (t, t + dt.timedelta(seconds=d))
        t += dt.timedelta(seconds=d)
    write(os.path.join(arm, 'marks.tsv'), marks)
    of, seq = [], 0
    s = 0.0
    end = (t - t0).total_seconds()
    while s < end:
        ts = t0 + dt.timedelta(seconds=s)
        if not (gap and spans[gap][0] <= ts < spans[gap][1]):
            seq += 1
            of.append('seq=%d ms=%.3f tid=1 phase=B op=synthesis_pair result=0 dur_us=0 a=1 b=4 c=0' % (seq, s * 1000))
        s += 1.0 / pairs_per_s
    write(os.path.join(arm, 'ofxr-bridge-flight-20261213-220000-pid1.log'), of)

    def hms(lab, plus=0.0):
        return (spans[lab][0] + dt.timedelta(seconds=plus)).strftime('%H:%M:%S.%f')[:-3]
    ql = ['%s srv tail trim: on' % hms('night 1'),
          '%s -- setShaderResources identical-tail trim (R15 F2): every trimmed call checked against stock\'s call on d3d11 (10 s) --' % hms('verify 1'),
          '%s   srv tail trim (verify): 600 frames; 900 calls/frame (10 outside the analysed shape, stock), 900 bind calls/frame; stock binds 7000 slots/frame, trim 4000 (42.9%% fewer); 300 trimmed calls/frame, 300 verified (0 unverified' % hms('verify 1', 11),
          '%s   srv tail trim (verify): mismatches %d calls (0 slots); slots where stock\'s own result differs from the cache 0.0/frame' % (hms('verify 1', 11), mismatch),
          '%s   verify: 0 mismatches' % hms('verify 1', 11), '%s srv tail trim: on' % hms('verify 1', 11),
          '%s billboard spread status: on' % hms('night 1'), '%s chain fast status: on' % hms('night 1'),
          '%s srv tail trim: off' % hms('kill off'), '%s hotkey: engine optimizations OFF' % hms('kill off', 0.1),
          '%s billboard spread status: disabled' % hms('kill off', 1), '%s chain fast status: disabled' % hms('kill off', 1),
          '%s srv tail trim: on' % hms('kill on'), '%s hotkey: engine optimizations ON' % hms('kill on', 0.1),
          '%s billboard spread status: on' % hms('kill on', 1)]
    if rearm_ok:
        ql.append('%s chain fast status: on' % hms('kill on', 2))
    ql.append('%s features: 18 of 18 configured on; AllocSlabs=on' % hms('engine on', 10))
    write(os.path.join(arm, 'DcsQvCull.log'), ql)
    return arm


def main():
    root = tempfile.mkdtemp(prefix='r12f_')
    try:
        arm = make_arm(os.path.join(root, 'a'))
        st, det, _ = r.fg_windows(arm)
        check('fg_windows PASS at 45 pairs/s', st == 'PASS', det)
        st, det, counted = r.rearm(arm)
        check('rearm PASS when every disabled part comes back', st == 'PASS' and counted, det)
        arm = make_arm(os.path.join(root, 'b'), gap='engine off', rearm_ok=False)
        st, det, _ = r.fg_windows(arm)
        check('fg_windows FAIL with no pairs while the engine is off', st == 'FAIL' and 'engine off' in det, det)
        st, det, _ = r.rearm(arm)
        check('rearm FAIL names chain fast', st == 'FAIL' and 'chain fast' in det, det)
        lc = r.load_logcheck(r.REPO_DEFAULT)
        for it in r.ITEMS:
            try:
                lc.load_spec(os.path.join(HERE, 'specs', it + '.json'))
                check('spec %s loads' % it, True)
            except lc.SpecError as e:
                check('spec %s loads' % it, False, e)
        spec = lc.load_spec(os.path.join(HERE, 'specs', 'srvnight.json'))
        arm = make_arm(os.path.join(root, 'c'))
        logs = lc.read_logs(arm, spec)
        want = {'trim_on_at_start': 'PASS', 'trim_off_at_kill': 'PASS', 'trim_rearmed': 'PASS', 'kill_off_once': 'PASS',
                'kill_on_once': 'PASS', 'features_rearmed': 'PASS', 'verify_mismatches': 'PASS', 'verify_unverified': 'PASS',
                'verify_trimmed': 'PASS', 'no_latch_lines': 'PASS'}
        got = {a['id']: lc.judge(a, logs)[0] for a in spec['assertions'] if a['id'] in want}
        check('srvnight anchors judge the synthetic log', got == want, got)
        arm = make_arm(os.path.join(root, 'd'), mismatch=2)
        got = {a['id']: lc.judge(a, lc.read_logs(arm, spec))[0] for a in spec['assertions'] if a['id'] == 'verify_mismatches'}
        check('srvnight verify_mismatches FAIL on 2', got == {'verify_mismatches': 'FAIL'}, got)
        a = next(x for x in spec['assertions'] if x['id'] == 'no_latch_lines')
        for line, bad in (('12:00:00.000 hotkey: engine optimizations stay OFF (the ini reload changed no engine key)', False),
                          ('12:00:00.000 bb pack: OFF for this session (a fault in its draw hook)', True),
                          ('12:00:00.000 cockpit mask: ... flips 0, latched off for this generation; recent', False),
                          ('12:00:00.000 payload: the worker thread died; status words detached, engine optimizations latched OFF for this session', True)):
            check('no_latch_lines %s: %s' % ('matches' if bad else 'ignores', line[13:60]), bool(a['rx'].search(line)) == bad)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print('%d failure(s)' % len(FAILS))
    return 1 if FAILS else 0


if __name__ == '__main__':
    sys.exit(main())
