"""Synthetic test of readout_rcsmoke.py's arm choice (READER FIX 2026-12-11 night: the newest evaluable start of either
naming, rcsmoke_rcs_* or cand_<prefix>_f10NN_*, or --arm). Only the choice is tested (the rows are unchanged). No flight.
  py -3 -I test_readout_rcsmoke.py"""
import json, os, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_rcsmoke as rr  # noqa: E402

fails = passes = 0


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + str(detail) if detail else ''))


def arm(rig, name, fly=True, leg=True, error=None):
    d = os.path.join(rig, name); os.makedirs(d)
    rj = {'started': '2026-12-12T11:14:38'}
    if fly:
        rj['fly'] = '2026-12-12T11:15:43'
    if error:
        rj['error'] = error
    with open(os.path.join(d, 'run.json'), 'w', encoding='utf-8') as fh:
        json.dump(rj, fh)
    if fly:
        with open(os.path.join(d, 'marks.tsv'), 'w', encoding='utf-8') as fh:
            fh.write('time\tqpc\tlabel\n2026-12-12T11:16:02\t1\torbit seq 1 F2\n')
            if leg:
                fh.write('2026-12-12T11:16:28\t2\tleg 1\n')
    return d


def new_round():
    run = tempfile.mkdtemp(prefix='rcs-'); rig = os.path.join(run, 'rig'); os.makedirs(rig)
    return run, rig


# The F10 start of fly-cand-stall.ps1 is found (it was not: only rcsmoke_rcs_* was looked for); other cand_ kinds are not.
run, rig = new_round()
f10 = arm(rig, 'cand_D_f1001_1212-1114_off')
arm(rig, 'cand_D_std04_1212-1157_off')
a, notes = rr.pick_arm(run)
check(a == f10 and not notes, 'cand_D_f1001_* read; a newer non-F10 cand_ start is not this item', (a, notes))

# Either naming: the newest by the start stamp, not by the folder name (cand_ sorts before rcsmoke_).
run, rig = new_round()
arm(rig, 'rcsmoke_rcs_1212-0232_off')
f10 = arm(rig, 'cand_K_f1006_1212-1114_off')
a, notes = rr.pick_arm(run)
check(a == f10, 'the newer start stamp wins across the two namings', (a, notes))
run, rig = new_round()
rcs = arm(rig, 'rcsmoke_rcs_1212-1232_off')
arm(rig, 'cand_K_f1006_1212-1114_off')
a, notes = rr.pick_arm(run)
check(a == rcs, 'an rcsmoke_rcs_* start is still read when it is the newest', (a, notes))

# A newest start that never flew is passed over and named.
run, rig = new_round()
good = arm(rig, 'cand_D_f1001_1212-1114_off')
arm(rig, 'cand_D_f1002_1212-1206_off', fly=False, error='rig autostart did not start the flight in 45 s')
a, notes = rr.pick_arm(run)
check(a == good and any('passed over cand_D_f1002_1212-1206_off' in n and 'rig error' in n for n in notes),
      'stalled newest start passed over, the earlier F10 start read', (a, notes))

# A start that flew but has no "leg 1" mark is not evaluable either.
run, rig = new_round()
good = arm(rig, 'rcsmoke_rcs_1212-0225_off')
arm(rig, 'rcsmoke_rcs_1212-0232_off', leg=False)
a, notes = rr.pick_arm(run)
check(a == good and any('passed over rcsmoke_rcs_1212-0232_off' in n for n in notes), 'flew without a "leg 1" mark: passed over', (a, notes))

# A newer start that flew and was then cut is still read (the rows decide it).
run, rig = new_round()
arm(rig, 'cand_D_f1001_1212-1114_off')
cut = arm(rig, 'cand_D_f1003_1212-1206_off', error='DCS frozen: arm aborted')
a, notes = rr.pick_arm(run)
check(a == cut and not notes, 'a newer start that flew and was then cut is read', (a, notes))

# No evaluable start: the newest folder, as before.
run, rig = new_round()
arm(rig, 'rcsmoke_rcs_1212-1106_off', fly=False)
newest = arm(rig, 'cand_D_f1001_1212-1206_off', fly=False)
a, notes = rr.pick_arm(run)
check(a == newest and any('no evaluable start' in n for n in notes), 'no evaluable start: the newest folder is read', (a, notes))

# --arm pins by name or by path; a missing one gives no arm.
run, rig = new_round()
arm(rig, 'cand_D_f1001_1212-1114_off')
pinned = arm(rig, 'rcsmoke_rcs_1212-1206_off', fly=False)
a, notes = rr.pick_arm(run, 'rcsmoke_rcs_1212-1206_off')
check(a == pinned and 'pinned' in notes[0], '--arm pins the arm by name', (a, notes))
a, notes = rr.pick_arm(run, pinned)
check(a == pinned, '--arm pins the arm by path', (a, notes))
a, notes = rr.pick_arm(run, 'nope')
check(a is None and 'no such folder' in notes[0], '--arm with a missing folder -> no arm', (a, notes))

# No arm folder at all; and main() with no arm writes NO DATA (exit 0).
run, rig = new_round()
a, notes = rr.pick_arm(run)
check(a is None, 'no arm folder at all -> None', (a, notes))
rc = rr.main(['--run', run])
with open(os.path.join(run, 'readout-rcsmoke.json'), encoding='utf-8') as fh:
    out = json.load(fh)
check(rc == 0 and out['verdict'] == 'NO DATA', 'main() without an arm: NO DATA, exit 0', (rc, out))

# REPORT 2026-12-16: D3D12Core.dll's address and Cheeky's lines about it; no row reads them.
def cheeky(*ls):
    run, rig = new_round(); d = arm(rig, 'rcsmoke_rcs_1216-1500_off'); os.makedirs(os.path.join(d, 'cheeky'))
    with open(os.path.join(d, 'cheeky', 'CheekyFoveatedDLSS-Standalone.log'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(ls) + '\n')
    return rr.d3d12_notes(d)


LOAD = '13:31:42.117 [T28436] HOOKDBG DLL LOAD seq=21 name=D3D12Core.dll base=%s size=3469312'
READY = '13:32:44.146 [T29036] D3D12 observer family ready methods=5 execute=0000029AE6769820'
n = cheeky(LOAD % '0000029AE6730000', '13:31:42.120 [T1] D3D12Core.dll is loaded at 0000029AE6730000, outside the usual DLL range: 2 of 2 address blocks of 64 KB kept near it for the D3D12 observer',
           '13:32:44.140 [T29036] D3D12 observer: 1 kept address block(s) given back for the hook at 0000029AE6769820', READY)
check(len(n) == 4 and 'OUTSIDE 7FF' in n[0] and '2 of 2 address blocks' in n[1] and 'given back' in n[2] and 'family ready' in n[3], 'low address with blocks: all reported', n)
n = cheeky(LOAD % '00007FFE88E20000', READY)
check(len(n) == 3 and 'usual range' in n[0] and n[2] == 'Cheeky: no line about address blocks', 'usual address: reported', n)
n = cheeky(LOAD % '0000029AE6730000', *[f'13:32:{i}.146 [T29036] [1] Could not install all D3D12 observer methods for this object family' for i in range(10, 50)])
check(len(n) == 3 and '(x40)' in n[1], 'forty equal failures: one line with the count', n)
run, rig = new_round()
check(rr.d3d12_notes(arm(rig, 'rcsmoke_rcs_1216-1501_off'))[0].endswith('no load line in the Cheeky log'), 'no Cheeky log: said, no error')

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
