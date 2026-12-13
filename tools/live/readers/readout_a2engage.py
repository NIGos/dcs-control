"""readout_a2engage.py: OFXR 0219 free cadence, the 3-minute engage check (fly-r12-ofxr.ps1 phase 1, 2026-12-11) before the
pre-registered C B B C A/B (readout_block3.py a2slots, a2c + a2d amendments). One start of arm B (free_cadence=1,
free_cadence_slots=1) on the a2slots v2 scene (census_germany_low, F1, simulated head cockpit <-> sky), 3 x 50 s windows
"win k a2 b". Read only; readout_block1 / readout_block2 / readout_verify2933 / early helpers.

  py -3 -I readout_a2engage.py --run <round> [--arm <arm folder name or path>]
  py -3 -I readout_a2engage.py --early --arm <run>\\early --item a2engage --arm-name a2e_b

PRE-REGISTERED (2026-12-11 02:05, before the check flew). Reference: the same scene and arm on trial-r10 (OFXR before 0219),
20261210-1040: B locked at 3X (cadence 3X share 1.00, 30.0 fps), C (today's adaptive) 2X 0.99-1.00 at 44.8-44.9 fps.
  NO DATA     fewer than 2 clean windows, or no OFXR configured record 41 a=0 / 40 a=0 / 42 a=0 (the free cadence keys
              did not reach the layer).
  LOCKED      3X share of the clean seconds >= 0.90 AND fps <= 36: 0219 did not remove the 1040 lock (OFXR defect, not a
              DCS result): the A/B is NOT flown; the item is NOT RESOLVED with this cause.
  GO (fly the A/B)  3X share < 0.50 AND fps >= 40 AND fall-backs (40 a=2) inside the clean windows <= 1 AND record 41 a=3
              present (the slots controller ran).
  otherwise   NOT RESOLVED (the free cadence behaves differently from both the lock and the fix): no A/B on this build.
--early ABORT: early.common only.

READER FIX (2026-12-11 night, labelled; written before the next a2engage read; NO RULE CHANGED: the thresholds, the windows,
the clean-window test and the records above are untouched, only WHICH start of a round is read). Before: the newest
a2engage_a2e_b_* folder of the round, even a start that never flew (round 20261211-1025: the 12:06 start stalled in the
autostart, so the default read gave NO DATA; the clean 11:06 start was read by pinning the arm with a wrapper). Now: the
newest EVALUABLE start, i.e. the newest arm folder whose run.json records the flight's start ("fly") and whose marks.tsv
holds at least one "win k a2 b" mark. A newer start that flew and was then cut (watchdog, crash) is still evaluable and is
read (the rule decides it, NO DATA under 2 clean windows); only starts that never flew are passed over, and the read-out
names each one passed over. No evaluable start -> the newest folder is read as before (NO DATA). --arm <name or path> pins
the arm explicitly (the wrapper of the 11:06 read, now built in).
"""
import argparse
import datetime as dt
import json
import re
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb       # noqa: E402
import readout_block2 as rb2      # noqa: E402
import readout_verify2933 as v33  # noqa: E402

ITEM, ARM = 'a2engage', 'a2e_b'


WIN_RX = r'^win \d+ a2 b$'


def evaluable(arm):
    """True when the start flew (run.json "fly") and its marks hold at least one "win k a2 b" window mark."""
    if not rb.run_json(arm).get('fly'):
        return False
    return any(re.match(WIN_RX, lab) for _, lab in rb.marks(arm))


def pick_arm(run, pinned=''):
    """-> (arm folder or None, notes). READER FIX 2026-12-11: the newest evaluable start, or the pinned one."""
    if pinned:
        cand = pinned if os.path.isdir(pinned) else os.path.join(run, 'rig', pinned)
        if not os.path.isdir(cand):
            cand = os.path.join(run, pinned)
        return (cand, [f'arm pinned with --arm: {os.path.basename(os.path.normpath(cand))}']) if os.path.isdir(cand) else             (None, [f'--arm {pinned}: no such folder'])
    newest, older = v33.find_arm(run, ITEM, ARM)
    if not newest:
        return None, []
    allf = [newest] + list(older)
    notes = []
    for f in allf:
        if evaluable(f):
            return f, notes + ([f'read {os.path.basename(f)} (the newest evaluable start)'] if notes else [])
        notes.append(f'passed over {os.path.basename(f)}: never flew (no run.json "fly" or no "win k a2 b" mark)'
                     + (f'; rig error: {str(rb.run_json(f).get("error"))[:120]}' if rb.run_json(f).get('error') else ''))
    return newest, notes + ['no evaluable start in the round: the newest folder is read']


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(lambda av: early.finish(*early.common(early.args(av).arm, early.args(av).min_fps, need_marks=True)), argv)
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    ap.add_argument('--arm', default='', help='pin the arm folder (name under <round>\rig, or a path)')
    a = ap.parse_args(argv)
    arm, pick_notes = pick_arm(a.run, a.arm)
    lines = list(pick_notes)
    if not arm:
        verdict = 'NO DATA (no arm folder)'
    else:
        x = rb2.a2_arm(arm, 'b')
        tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
        wins = [(s, e) for w, s, e in rb2.windows(arm, r'^win \d+ a2 (?P<w>b)$')]
        clean = [(s, e) for s, e in wins if not rb2.dirty(tl, s, e, arm)]
        recs = rb2.records(arm)
        fell_clean = sum(1 for t, op, r, aa, b, c in recs if op == 'adaptive_switch' and r == 40 and aa == 2 and any(s <= t <= e for s, e in clean))
        cs = [(t, f) for t, f in rb.cadence_seconds(arm) if any(s <= t <= e for s, e in clean)]
        tot = [sum(f[i] for _, f in cs) for i in range(3)]
        n = sum(tot)
        share = [v / n for v in tot] if n else None
        fps = x['fps']
        lines.append(f'windows {x["windows"]}, clean {len(clean)}; dropped: {x["dropped"] or "none"}')
        lines.append(f'configured records (a=0): 40 {x["conf"][40]}, 41 {x["conf"][41]}, 42 {x["conf"][42]}; 41 a=3 step sd {x["sd3"]}')
        lines.append('fps ' + (f'{fps:.2f}' if fps else 'n/a') + ', cadence 1X/2X/3X ' + ('/'.join(f'{v:.2f}' for v in share) if share else 'n/a')
                     + f', fall-backs inside clean windows {fell_clean} (all {x["fell"]}), repeats {x["rep"]}, late {x["late"]}')
        lines.append(f'reference r10 1040 (pre-0219): B 3X 1.00 at 30.0 fps; C 2X at 44.8-44.9 fps')
        if len(clean) < 2 or not (x['conf'][40] and x['conf'][41] and x['conf'][42]):
            verdict = 'NO DATA'
        elif share and share[2] >= 0.90 and fps is not None and fps <= 36:
            verdict = 'LOCKED (0219 still locks at 3X: A/B not flown)'
        elif share and share[2] < 0.50 and fps is not None and fps >= 40 and fell_clean <= 1 and x['sd3'] is not None:
            verdict = 'GO (fly the A/B)'
        else:
            verdict = 'NOT RESOLVED'
        lines.append(rb.arm_info(arm))
    md = [f'# Read-out a2engage: {os.path.basename(os.path.normpath(a.run))}', '', f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_a2engage.py (pre-registered in its docstring).',
          '', f'**Verdict: {verdict}**', ''] + [f'- {l}' for l in lines] + ['']
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': verdict, 'lines': lines}, fh, indent=1)
    print(f'VERDICT {ITEM}: {verdict}')
    for l in lines:
        print(' ', l)
    return 0


if __name__ == '__main__':
    sys.exit(main())
