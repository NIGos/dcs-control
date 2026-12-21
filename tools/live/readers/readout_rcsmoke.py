"""readout_rcsmoke.py: read-out of the r12 release-candidate robustness smoke (fly-r12-rcsmoke.ps1, 2026-12-11).

  py -3 -I readout_rcsmoke.py --run <round> [--dcs-logs <dir>] [--arm <arm folder name or path>]
  py -3 -I readout_rcsmoke.py --early --arm <run>\\early --item rcsmoke --arm-name rcs      (the rig's watchdog)

Writes <round>\\readout-rcsmoke.md / .json. Exit 0 (any verdict). Read only; standard library + readout_block1 / exitrule /
readout_verify2933 (dcs rows) / early.

The start: trial-r12 (r12/integ bc02bccf), the pilot profile with the test flags (freeVram=false, lowerMonitor=false,
keepDcsFront=true), FG / DLSS 5 / 3D audio as the pilot has them (FG on, DLSS 5 on -> Cheeky DcsTransportWorker=1 written by
the app), mission qvbench_i23_f16_ap_map.miz (F-16 on autopilot from the mission triggers; the mission itself opens the F10 map
at mission time 60-87 s and closes it, in every leg). Three legs in one DCS start: leg 1, then the rig's 'restart' step twice
(iCommandMissionRestart through the rig extension; the hook's autostart presses FLY again), each leg ~110 s after its FLY
(the map visit inside), F2 / F1 views at the start of leg 1 and at the end of leg 3, then the rig's normal close.

PRE-REGISTERED (2026-12-11 01:30, before the start flew). Required rows (all PASS = SMOKE PASS):
  flying        dcs.log "DcsQvCull (Main): rig autostart: flying" (leg 1).
  legs          run.json legs[] has 2 restarts, each with a new FLY and awake = true (3 legs flown).
  perf          DcsQvCull "perf:" lines in every leg (from its FLY to the next leg's FLY / the "end" mark): >= 10 per leg.
  worker        Cheeky "DCS transport worker: N focus evaluations off the render thread" with N > 0 in EVERY leg, and no such
                line with "failures F" F > 0. (A1 worker across mission loads; the longest render-thread wait is REPORTED.)
  no_refusal    no lever refusal in DcsQvCull.log: "resolve: <lever> off:", "scene: ...; view classification, culling and the
                collection readers off", "cockpit ipd overlays (cpu): ...; the cockpit symbology stays at DCS's camera", any
                "for this session" disable line ("disabled for this session", "off for this session", "OFF for this session").
  no_fault      no "EXCEPTION" / "Access violation" / "access violation" line in dcs.log or DcsQvCull.log, no
                "CheekyFoveatedDLSS_crash" content written during the start (the crash log's lines after the start time).
  exit          no rig error in run.json and exitrule.judge 'clean' or 'report'; 'kill' / 'unresolved' = FAIL.
REPORT rows (print only): map visit per leg (perf fps minimum in the leg's FLY +55..+95 s vs the leg median), VRAM per leg
(DcsQvCull "vram" lines, first / last), OFXR cadence / synthetic submissions per leg, the worker's longest wait per leg.
--early ABORT: early.common (FLY, perf fresh, fps floor) + the dcs flying row + no_refusal so far.

AMENDMENT 2026-12-11 20:1x (labelled; coordinator / pilot; written before the cand-r12c F10 start flew). The perf row's
fixed 10 lines per leg cannot be met on the F10 start kind (PerfIntervalSec=20, ~160 s legs, <= 8 lines). Perf row for
this start kind: lines per leg >= 0.8 x (leg seconds / PerfIntervalSec), and at least 5. All other rows unchanged.
Implementation: the start kind is told by run.json perfIntervalSec (the F10 kind flies 20 s for the whole arm); with
perfIntervalSec > 2 the amended threshold applies per leg, otherwise the original >= 10.

CORRECTION 2026-12-11 20:5x (labelled; coordinator; replaces the 20:1x threshold; still written before the cand-r12c F10
start flew). The 20:1x floor of 5 failed the F10 kind's third leg by construction (short by design, ~50 s). Perf row for
the F10 start kind: each leg needs at least 0.8 x (leg seconds / PerfIntervalSec) lines, rounded down, and at least 1.
The floor of 5 applies only to legs of 120 s or more. (The K_f1006 re-read under 20:1x was a reader check, not a verdict:
cand-r12, worker off.)

REPORT ADDED (2026-12-16, before any start of cand-r12o; NO RULE CHANGED): where Windows put D3D12Core.dll in this start (inside
or outside 7FF...), and Cheeky's own lines about it: address blocks kept or given back, the D3D12 observer ready or not hooked.
Told, never judged: whether DLSS 5 worked is the worker row's question.

READER FIX (2026-12-11 night, labelled; written before the next rcsmoke / Q3 read; NO RULE CHANGED: the rows, the
thresholds, the amendment 20:1x and the correction 20:5x above are untouched, only WHICH start of a round is read). Before:
only the newest rcsmoke_rcs_* folder of the round, so the F10 start of fly-cand-stall.ps1 (named cand_<prefix>_f10NN_*,
e.g. cand_D_f1001_*) was not found and Q3 had to be read with the arm pinned by a wrapper (as the K_f1006 re-read). Now,
as readout_a2engage.py's reader fix: the newest EVALUABLE start of either naming (rcsmoke_rcs_<MMDD-HHMM>_on|off or
cand_<prefix>_f10NN_<MMDD-HHMM>_on|off; newest by the start stamp in the name), i.e. an arm folder whose run.json records
the flight's start ("fly") and whose marks.tsv holds a "leg 1" mark. A newer start that flew and was then cut (watchdog,
crash) is still evaluable and is read (the rows decide it); only starts that never flew are passed over, and the read-out
names each one passed over. No evaluable start -> the newest folder is read as before. --arm <name or path> pins the arm
explicitly (a folder name under <round>\\rig, or a path).

AMENDMENT 2026-12-13 evening (labelled; r12f prep; written before any start of cand-r12f flew; also read by readout_soak.py,
which uses REFUSAL_RX). Engine commit c42bbcf1 and GitHub #73 added refusal lines the no_refusal row did not see. no_refusal
now also counts: "not retried this session" (C5: a failed fixation-depth compile latched for the session); a part status
"status: off (unknown build" / "status: off (safety" (part_status.h: the Engine page's warning); a "parts off: 0x<non-zero>"
line WITHOUT the "[Dev] OffPartsTest set" note (DcsQvCull_OffParts named a part that turned itself off). Benign lines stay
out ("disabled" status = off in the ini; "parts off: 0x0 (none)"). No other row or threshold changed. 2026-12-08..13 flights
(2.9.33): 0 such lines.

AMENDMENT 2026-12-14 (test audit Codex A6; labelled; also read by readout_soak.py). Only what counts as proof changed, no
threshold: legs needs the marks of legs 1, 2, 3 and "end" (a missing mark pooled two legs into one window that passed); perf
and worker lines must cover each leg to its end (its 'restart' mark, the next FLY or "end"): no hole over 60 s + the perf
interval (HOLE_S). The map visit and a restart are shorter.
"""
import argparse
import datetime as dt
import json
import math
import os
import re
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb       # noqa: E402
import readout_verify2933 as v33  # noqa: E402

ITEM, ARM = 'rcsmoke', 'rcs'
# READER FIX 2026-12-11: the two namings of this start (the r12 RC smoke, and fly-cand-stall.ps1's F10 kind).
ARM_DIR_RX = re.compile(r'^(?:rcsmoke_rcs|cand_[A-Za-z0-9]+_f10\d\d)_(?P<stamp>\d{4}-\d{4})_(?:on|off)$')
WORKER_RX = re.compile(r'DCS transport worker: (\d+) focus evaluations off the render thread.*?longest (\d+) us; since start: failures (\d+)')
REFUSAL_RX = re.compile(r"resolve: .+? off: |scene: .*; view classification, culling and the collection readers off|"
                        r"cockpit ipd overlays \(cpu\): .*; the cockpit symbology stays at DCS's camera|for this session|"
                        # AMENDMENT 2026-12-13 (c42bbcf1 C5, part_status.h, #73 OffParts):
                        r"not retried this session|status: off \((?:unknown build|safety)|"
                        r"parts off: 0x0*[1-9a-f][0-9a-f]* \([^)]*\)\s*$", re.I)
FAULT_RX = re.compile(r'EXCEPTION|access violation', re.I)
PERF_RX = re.compile(r'\bperf: fps=([\d.]+)')
VRAM_RX = re.compile(r'\bvram\b.*?(\d+(?:\.\d+)?) ?(MB|GB)', re.I)


def leg_bounds(arm):
    """[(leg, start, end)] from marks.tsv: leg 1 from the first mark, leg N from "leg N FLY", the last to "end" (or +200 s)."""
    mk = rb.marks(arm)
    if not mk:
        return []
    starts = [(1, mk[0][0])] + [(int(m.group(1)), t) for t, l in mk for m in [re.match(r'leg (\d+) FLY', l)] if m]
    end = next((t for t, l in mk if l == 'end'), None)
    out = []
    for i, (n, s) in enumerate(starts):
        e = starts[i + 1][1] if i + 1 < len(starts) else (end or s + dt.timedelta(seconds=200))
        out.append((n, s, e))
    return out


HOLE_S = 60


def legs_marked(arm):
    """'' or why the marks do not prove three legs (AMENDMENT 2026-12-14)."""
    got = [n for n, _, _ in leg_bounds(arm)]
    end = any(l == 'end' for _, l in rb.marks(arm))
    return '' if got == [1, 2, 3] and end else f'marks: legs {got}{"" if end else ", no end mark"} (need 1, 2, 3, end)'


def leg_end(arm, s, e):
    """The last flown moment of a leg: its 'restart' mark when there is one, else e."""
    return next((t for t, l in rb.marks(arm) if s < t < e and ' restart ' in f' {l} '), e)


def hole(ts, s, e, limit=HOLE_S):
    """'' or the longest stretch of [s, e] without a sample when it is over the limit (AMENDMENT 2026-12-14)."""
    p = [s] + sorted(t for t in ts if s <= t <= e) + [e]
    g, at = max(((b - a).total_seconds(), a) for a, b in zip(p, p[1:]))
    return f'no sample for {g:.0f} s from {at:%H:%M:%S} (limit {limit:.0f} s)' if g > limit else ''


def cheeky_crash(arm):
    """This start's lines of Cheeky's crash log (from 6 min before the first mark; every line without marks)."""
    ls = rb.lines(os.path.join(arm, 'cheeky', 'CheekyFoveatedDLSS_crash.log'))
    mk = rb.marks(arm)
    if not mk:
        return [x for x in ls if x.strip()]
    return [x for t, x in rb.timed(arm, ls) if t >= mk[0][0] - dt.timedelta(minutes=6)]


D3D12_RX = re.compile(r'D3D12Core\.dll base=([0-9A-Fa-f]+)')
NEAR_RX = re.compile(r'address block|D3D12 observer|Could not install all D3D12 observer')


def d3d12_notes(arm):
    """REPORT 2026-12-16: D3D12Core.dll's address and what Cheeky's log says about it; repeats are counted, at most 8 kinds."""
    ls = rb.lines(os.path.join(arm, 'cheeky', 'CheekyFoveatedDLSS-Standalone.log'))
    m = next((m for m in map(D3D12_RX.search, ls) if m), None)
    out = ['D3D12Core.dll: no load line in the Cheeky log'] if not m else [
        f'D3D12Core.dll at {m.group(1)}, ' + ('OUTSIDE 7FF (the case of 20261216-1330)' if int(m.group(1), 16) < 0x7FF000000000 else 'the usual range')]
    seen = {}
    for x in ls:
        if NEAR_RX.search(x):
            k = re.sub(r'^[\d:.]+\s*(\[T\d+\]\s*)?(\[\d\]\s*)?', '', x.strip())
            seen.setdefault(k, [0, x.strip()[:12]])[0] += 1
    out += [f'Cheeky {t}: {k[:240]}' + (f' (x{n})' if n > 1 else '') for k, (n, t) in list(seen.items())[:8]]
    if not any('address block' in k for k in seen):
        out.append('Cheeky: no line about address blocks')
    return out


def in_leg(tl, s, e):
    return [(t, l) for t, l in tl if s <= t < e]


def evaluable(arm):
    """READER FIX 2026-12-11: the start flew (run.json "fly") and its marks hold a "leg 1" mark."""
    if not rb.run_json(arm).get('fly'):
        return False
    return any(re.match(r'^leg 1\b', lab) for _, lab in rb.marks(arm))


def arm_folders(run):
    """Arm folders of either naming in the round, newest start stamp first (then the name, for a stable order)."""
    rig = os.path.join(run, 'rig') if os.path.isdir(os.path.join(run, 'rig')) else run
    if not os.path.isdir(rig):
        return []
    found = [(m.group('stamp'), d) for d in os.listdir(rig) for m in [ARM_DIR_RX.match(d)] if m and os.path.isdir(os.path.join(rig, d))]
    return [os.path.join(rig, d) for _, d in sorted(found, reverse=True)]


def pick_arm(run, pinned=''):
    """-> (arm folder or None, notes). READER FIX 2026-12-11: the newest evaluable start of either naming, or the pinned one."""
    if pinned:
        cand = pinned if os.path.isdir(pinned) else os.path.join(run, 'rig', pinned)
        if not os.path.isdir(cand):
            cand = os.path.join(run, pinned)
        if os.path.isdir(cand):
            return cand, [f'arm pinned with --arm: {os.path.basename(os.path.normpath(cand))}']
        return None, [f'--arm {pinned}: no such folder']
    allf = arm_folders(run)
    if not allf:
        return None, []
    notes = []
    for f in allf:
        if evaluable(f):
            return f, notes + ([f'read {os.path.basename(f)} (the newest evaluable start)'] if notes else [])
        err = rb.run_json(f).get('error')
        notes.append(f'passed over {os.path.basename(f)}: never flew (no run.json "fly" or no "leg 1" mark)'
                     + (f'; rig error: {str(err)[:120]}' if err else ''))
    return allf[0], notes + ['no evaluable start in the round: the newest folder is read']


def cheeky_timed(arm):
    out = []
    cdir = os.path.join(arm, 'cheeky')
    if os.path.isdir(cdir):
        for n in sorted(os.listdir(cdir)):
            if n.lower().endswith('.log') and 'crash' not in n.lower():
                out += rb.timed(arm, rb.lines(os.path.join(cdir, n)))
    return out


def read(arm, run, dcs_logs):
    r, notes = {}, []
    dl = rb.lines(os.path.join(arm, 'dcs.log'))
    ql = rb.lines(rb.qvlog(arm))
    qt = rb.timed(arm, ql)
    l = v33.has(dl, 'DcsQvCull (Main): rig autostart: flying')
    r['flying'] = ('PASS', v33.short(l)) if l else ('FAIL', 'no "rig autostart: flying" line')
    legs = rb.run_json(arm).get('legs') or []
    nomark = legs_marked(arm)
    ok = len(legs) == 2 and all(x.get('fly') and x.get('awake') for x in legs) and not nomark
    r['legs'] = ('PASS' if ok else 'FAIL', (nomark + '; ' if nomark else '') + f'{len(legs)} restart(s): ' + '; '.join(f'leg {x.get("leg")} gap {x.get("gapSec")} s awake {x.get("awake")} via {x.get("via")}' for x in legs))
    lb = leg_bounds(arm)
    ct = cheeky_timed(arm)
    perf_bad, work_bad, fails = [], [], 0
    piv = float(rb.run_json(arm).get('perfIntervalSec') or 2.0)   # amendment 2026-12-11 20:1x (F10 start kind)
    perf_need = []
    for n, s, e in lb:
        pf = [(t, float(m.group(1))) for t, x in in_leg(qt, s, e) for m in [PERF_RX.search(x)] if m]
        legs_s = (e - s).total_seconds()   # correction 20:5x: floor(0.8 x s / interval), >= 1; >= 5 only for legs >= 120 s
        need = max(5 if legs_s >= 120 else 1, math.floor(0.8 * legs_s / piv + 1e-9)) if piv > 2 else 10
        perf_need.append(need)
        if len(pf) < need:
            perf_bad.append(f'leg {n}: {len(pf)} perf lines (need {need})')
        le = leg_end(arm, s, e)
        h = hole([t for t, _ in pf], s, le, HOLE_S + piv)
        if h:
            perf_bad.append(f'leg {n}: {h}')
        wt = [(t, m) for t, x in in_leg(ct, s, e) for m in [WORKER_RX.search(x)] if m]
        wk = [(int(m.group(1)), int(m.group(2)), int(m.group(3))) for _, m in wt]
        if not any(w[0] > 0 for w in wk):
            work_bad.append(f'leg {n}: {len(wk)} worker line(s), none with evaluations > 0')
        h = hole([t for (t, _), w in zip(wt, wk) if w[0] > 0], s, le)
        if h:
            work_bad.append(f'leg {n}: evaluations > 0: {h}')
        fails = max([fails] + [w[2] for w in wk])
        fps = [f for _, f in pf]
        win = [f for t, f in pf if 55 <= (t - s).total_seconds() <= 95]
        notes.append(f'leg {n} ({s:%H:%M:%S}-{e:%H:%M:%S}): perf lines {len(pf)}, fps median {statistics.median(fps) if fps else float("nan"):.1f}, '
                     f'min in FLY+55..95 s {min(win) if win else float("nan"):.1f} (map visit REPORT); worker lines {len(wk)}, '
                     f'max evaluations {max((w[0] for w in wk), default=0)}/s, longest wait {max((w[1] for w in wk), default=0)} us')
    if not lb:
        perf_bad.append('no marks: legs unknown')
        work_bad.append('no marks: legs unknown')
    r['perf'] = (('FAIL', '; '.join(perf_bad)) if perf_bad else
                 ('PASS', (f'>= 10 perf lines in each of {len(lb)} legs' if piv <= 2 else
                           f'perf interval {piv:g} s (correction 20:5x): lines >= {perf_need} per leg met in {len(lb)} legs')))
    if work_bad or fails:
        r['worker'] = ('FAIL', '; '.join(work_bad + ([f'failures {fails}'] if fails else [])))
    else:
        r['worker'] = ('PASS', f'evaluations > 0 in each of {len(lb)} legs, failures 0')
    ref = [x for x in ql if REFUSAL_RX.search(x)]
    r['no_refusal'] = ('FAIL', f'{len(ref)} line(s): ' + ' || '.join(v33.short(x, 160) for x in ref[:4])) if ref else ('PASS', 'no refusal line')
    flt = [x for x in dl + ql if FAULT_RX.search(x)]
    crash = cheeky_crash(arm)
    r['no_fault'] = ('FAIL', f'{len(flt)} fault line(s), {len(crash)} Cheeky crash line(s): ' + ' || '.join(v33.short(x, 160) for x in (flt + crash)[:4])) \
        if flt or crash else ('PASS', 'no EXCEPTION / access violation line, no Cheeky crash line this start')
    r['exit'], en = v33.exit_row(arm, run, dcs_logs)
    notes += en
    notes += d3d12_notes(arm)
    vr = [x for x in ql if 'vram' in x.lower()]
    if vr:
        notes.append(f'VRAM lines {len(vr)}; first: {v33.short(vr[0], 160)}; last: {v33.short(vr[-1], 160)}')
    return r, notes


REQ = ['flying', 'legs', 'perf', 'worker', 'no_refusal', 'no_fault', 'exit']


def early_check(argv):
    import early
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, need_marks=True)
    dl = rb.lines(os.path.join(a.arm, 'dcs.log'))
    if not v33.has(dl, 'DcsQvCull (Main): rig autostart: flying'):
        probs.append('flying: no "rig autostart: flying" line')
    ref = [x for x in rb.lines(rb.qvlog(a.arm)) if REFUSAL_RX.search(x)]
    if ref:
        probs.append(f'no_refusal: {v33.short(ref[0], 200)}')
    info.append('rcsmoke early: flying + no_refusal checked')
    return early.finish(probs, info)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    ap.add_argument('--arm', default='', help='READER FIX 2026-12-11: pin the arm folder (name under <round>\\rig, or a path)')
    a = ap.parse_args(argv)
    arm, pick_notes = pick_arm(a.run, a.arm)
    if not arm:
        rows, notes, verdict, bad = {}, pick_notes + [f'no arm folder {ITEM}_{ARM}_* or cand_*_f10NN_*'], 'NO DATA', []
    else:
        rows, notes = read(arm, a.run, a.dcs_logs)
        notes = pick_notes + notes
        bad = [k for k in REQ if rows.get(k, ('FAIL',))[0] != 'PASS']
        verdict = v33.outcome(arm, 'SMOKE PASS' if not bad else 'SMOKE FAIL')
        notes.append(rb.arm_info(arm) + ' (whole arm)')
        if rb.bgrule.record(arm):
            notes.insert(0, rb.bgrule.NOTE)
    md = [f'# Read-out rcsmoke (r12 RC robustness): {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_rcsmoke.py (criteria pre-registered in its docstring).', '',
          f'**Verdict: {verdict}**' + (f' (failing: {", ".join(bad)})' if bad else ''), '',
          f'Arm folder: {os.path.basename(arm) if arm else "none"}', '', '| row | state | detail |', '|---|---|---|']
    for k in REQ:
        s, d = rows.get(k, ('-', 'not read'))
        md.append(f'| {k} | {s} | {str(d).replace("|", "/")} |')
    md += [''] + [f'- {n}' for n in notes if n] + ['']
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': verdict, 'failing': bad, 'rows': {k: list(v) for k, v in rows.items()},
                   'd3d12': d3d12_notes(arm) if arm else [],
                   'written': dt.datetime.now().isoformat(timespec='seconds')}, fh, indent=1)
    print(f'VERDICT {ITEM}: {verdict}' + (f' (failing: {", ".join(bad)})' if bad else ''))
    for n in (d3d12_notes(arm) if arm else []):
        print('REPORT ' + n)
    return 0


if __name__ == '__main__':
    sys.exit(main())
