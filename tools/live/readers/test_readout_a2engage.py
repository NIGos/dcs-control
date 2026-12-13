"""Synthetic test of readout_a2engage.py's arm choice (READER FIX 2026-12-11 night: the newest evaluable start, or --arm).
Only the choice is tested (the rule is unchanged). No flight.
  py -3 -I test_readout_a2engage.py"""
import json, os, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_a2engage as ra  # noqa: E402

fails = passes = 0


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + str(detail) if detail else ''))


def arm(rig, stamp, fly=True, win=True, error=None):
    d = os.path.join(rig, f'a2engage_a2e_b_{stamp}_off'); os.makedirs(d)
    rj = {'started': '2026-12-12T11:06:54'}
    if fly:
        rj['fly'] = '2026-12-12T11:08:30'
    if error:
        rj['error'] = error
    with open(os.path.join(d, 'run.json'), 'w', encoding='utf-8') as fh:
        json.dump(rj, fh)
    if fly:
        with open(os.path.join(d, 'marks.tsv'), 'w', encoding='utf-8') as fh:
            fh.write('time\tqpc\tlabel\n2026-12-12T11:09:00\t1\tsettle\n')
            if win:
                fh.write('2026-12-12T11:09:30\t2\twin 1 a2 b\n')
    return d


run = tempfile.mkdtemp(prefix='a2e-'); rig = os.path.join(run, 'rig'); os.makedirs(rig)
good = arm(rig, '1211-1106')
arm(rig, '1211-1206', fly=False, error='rig autostart did not start the flight in 45 s')
a, notes = ra.pick_arm(run)
check(a == good and any('passed over a2engage_a2e_b_1211-1206_off' in n for n in notes),
      'stalled newest start passed over, the 11:06 start read (round 20261211-1025 case)', (a, notes))

run = tempfile.mkdtemp(prefix='a2e-'); rig = os.path.join(run, 'rig'); os.makedirs(rig)
arm(rig, '1211-1106')
cut = arm(rig, '1211-1206', error='watchdog ABORT (INVALID): fps under the floor')
a, notes = ra.pick_arm(run)
check(a == cut and not notes, 'a newer start that flew and was then cut is still read (the rule decides it)', (a, notes))

run = tempfile.mkdtemp(prefix='a2e-'); rig = os.path.join(run, 'rig'); os.makedirs(rig)
arm(rig, '1211-1106', fly=False)
newest = arm(rig, '1211-1206', fly=False)
a, notes = ra.pick_arm(run)
check(a == newest and any('no evaluable start' in n for n in notes), 'no evaluable start: the newest folder is read', (a, notes))

run = tempfile.mkdtemp(prefix='a2e-'); rig = os.path.join(run, 'rig'); os.makedirs(rig)
arm(rig, '1211-1106')
pinned = arm(rig, '1211-1206', fly=False)
a, notes = ra.pick_arm(run, 'a2engage_a2e_b_1211-1206_off')
check(a == pinned and 'pinned' in notes[0], '--arm pins the arm by name', (a, notes))
a, notes = ra.pick_arm(run, 'nope')
check(a is None and 'no such folder' in notes[0], '--arm with a missing folder -> no arm', (a, notes))

run = tempfile.mkdtemp(prefix='a2e-'); rig = os.path.join(run, 'rig'); os.makedirs(rig)
a, notes = ra.pick_arm(run)
check(a is None, 'no arm folder at all -> None', (a, notes))

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
