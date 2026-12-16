"""check_pinsafe.py (2026-12-16): the log check of the new tree pin in the smoke part of fly-r12l-queue.ps1 (takes the place of
check_treeswait.py, whose payload line "pinned past the 2 ms budget" the new pin no longer writes).

  py -3 -I check_pinsafe.py --run <rcsmoke round> | --selftest

Written before any start of cand-r12l. PASS needs all of, in the smoke's DcsQvCull.log:
  the pin        part A of readout_pinblock.py (hook in mode 1, coverage kept, 8192 places (512 until cand-r12l), no buffer on a slow address,
                 no places prepared between mission start and stop);
  rule on        "trees by limit: on ([D3D] TreesByLimit=3)";
  not waiting    at the end of no leg the rule's last state is "waiting".
Exit 0 PASS, 1 FAIL, 2 no data. Read only.
"""
import argparse
import datetime as dt
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb     # noqa: E402
import readout_pinblock as pb   # noqa: E402
import readout_rcsmoke as rs    # noqa: E402

ON, WAIT = 'trees by limit: on ([D3D] TreesByLimit=3)', 'trees by limit: waiting ('


def judge(tl, legs, load=None, flown=()):
    """tl = [(time, line)], legs = [(n, start, end)] -> (problems, notes)."""
    bad, notes, _ = pb.pin_rows(tl, load, flown)
    st = [(t, 'on' if ON in l else 'waiting', l) for t, l in tl if ON in l or WAIT in l]
    if not any(s == 'on' for _, s, _ in st):
        bad.append('the rule never came on (no "trees by limit: on ([D3D] TreesByLimit=3)")')
    if not legs:
        bad.append('no marks: legs unknown')
    for n, _, e in legs:
        last = next((x for x in reversed(st) if x[0] <= e), None)
        if last and last[1] == 'waiting':
            bad.append(f'leg {n}: still waiting at its end, since {last[0]:%H:%M:%S}: {last[2][last[2].find("waiting"):][:220]}')
    return bad, notes


def selftest():
    t0 = dt.datetime(2026, 12, 16, 10)
    at = lambda s: t0 + dt.timedelta(seconds=s)
    hook = (at(1), 'vb pin: CreateBuffer hook in at payload start, mode 1 (x)')
    prep = (at(2), 'vb pin: places prepared outside a mission load: 8192 fast ones free for DCS, 8191 slow ones parked (16383 made, 72.40 ms on the render thread, first query 0.8 ms)')
    load = lambda slow: (at(5), f'vb pin: load total: 9 billboard-size VBs (720 B IMMUTABLE), {9 - slow} pinned to a fast address, {slow} fallback (no fast address {slow}, '
                                'probe failed 0); 0 not checked yet, 0 on another device; 4 other buffers of 513-768 B; x')
    on, w = (at(6), ON + ': judged'), WAIT + '[D3D] TreesByLimit=3): 1 of 3 billboard VBs have no fast address; x'
    legs = [(1, at(10), at(100)), (2, at(110), at(200))]
    ok = [hook, prep, load(0)]
    cases = [(ok + [on], True), (ok + [(at(3), w), on], True), (ok + [on, (at(50), w), (at(60), on[1])], True), (ok, False), (ok + [on, (at(150), w)], False),
             (ok + [on, (at(50), w), (at(105), on[1])], False), ([hook, prep, load(1), on], False), ([prep, load(0), on], False), ([hook, load(0), on], False), ([], False)]
    wrong = [i for i, (tl, good) in enumerate(cases) if (not judge(sorted(tl), legs)[0]) != good]
    wrong += [] if judge(ok + [on], [])[0] else ['no legs']
    fl = [(at(8), at(100)), (at(108), None)]
    wrong += [f'mission {x}' for x, good in ((9, True), (50, False), (104, True), (109, True), (150, False)) if (not judge(sorted(ok + [on, (at(x), prep[1])]), legs, None, fl)[0]) != good]
    print('selftest', 'ok' if not wrong else f'WRONG {wrong}')
    return 1 if wrong else 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--run')
    ap.add_argument('--selftest', action='store_true')
    a = ap.parse_args()
    if a.selftest:
        return selftest()
    arm = rs.pick_arm(a.run or '')[0] if a.run else None
    log = rb.lines(rb.qvlog(arm)) if arm else []
    if not log:
        print(f'CHECK pinsafe: NO DATA ({a.run})')
        return 2
    bad, notes = judge(rb.timed(arm, log), rs.leg_bounds(arm), pb.load_begin(arm), pb.missions(arm))
    print(f'CHECK pinsafe: {"FAIL: " + "; ".join(bad) if bad else "PASS"} | {"; ".join(notes)}')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
