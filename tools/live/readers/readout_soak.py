"""readout_soak.py: the r12 release-candidate soak (fly-r12-soak.ps1, coordinator addition F, 2026-12-11), R87-style. One start,
qvbench_i23_f16_ap_map.miz, pilot profile (FG, DLSS 5 + worker), three legs of ~15 min joined by two mission restarts, the
mission's own F10 map visit in every leg, F2 / F1 every 5 min. Read only; readout_block1 / readout_verify2933 / readout_rcsmoke.

  py -3 -I readout_soak.py --run <round> [--proc <soak-proc.tsv>]
  py -3 -I readout_soak.py --early --arm <run>\\early --item soak --arm-name soak

PRE-REGISTERED (2026-12-11 02:20, before the soak flew):
  REQUIRED  flying; legs (2 restarts, both awake); no_refusal, no_fault (readout_rcsmoke patterns, Cheeky crash lines of this
            start); worker (Cheeky evaluations > 0 in every leg, failures 0); exit (exitrule);
            vram_flat: the in-process DXGI "vram: DCS uses N MB" least-squares slope over each leg, its first 180 s dropped,
            <= +20 MB/min in every leg (R87: DXGI flat within a mission; a restart's step is DCS's, not counted);
            handles_flat: the DCS process handle count (soak-proc.tsv, sampled every 30 s from outside by fly-r12-soak.ps1)
            least-squares slope over each leg, first 180 s dropped, <= +30 handles/min in every leg. No proc file: that row
            NOT RESOLVED (the verdict then says so; it is not a FAIL of DCS Control).
  REPORT    private bytes per leg (start / end), VRAM per leg (start / end), fps median per leg.
  Verdict   SOAK PASS (all required rows PASS), SOAK FAIL (a row FAILS), NOT RESOLVED (only handles_flat not read).

AMENDMENT 2026-12-14 (test audit Codex A6 / A7, Claude A1; labelled; the limits +20 MB/min and +30 handles/min are unchanged).
  The slope over a leg mixed two things with a leak: after a mission start VRAM falls by 1-2 GB and the F2 view holds 1 GB more
  than F1. Both recorded soaks read -13 .. -76 MB/min, so a leak of 30-90 MB/min passed. Now equal views, early and late:
  vram_flat     per leg the F1 window after the first F2 visit (early) against the one after the second (late), both LegWaitSec
                long: each late sample minus the early sample at the same time since its F1 (+-6 s); rate = median difference /
                time between the windows, <= +20 MB/min. Also leg 3 against leg 2 (same windows, same mission time; a leak that
                outlives the restart), <= +20 MB/min.
  handles_flat  the same two comparisons on soak-proc.tsv (+-16 s), <= +30 handles/min.
  Each row prints the rate and the smallest leak it would have failed (limit - rate). A negative rate hides that much leak: it is
  printed, not judged. Windows missing, under 80 % paired, or samples with a hole (60 s; proc 90 s) before the leg's end = FAIL.
  legs, worker: readout_rcsmoke's amendment of the same day (marks of legs 1-3 and "end"; evaluations to the end of every leg);
  perf (new required row): "perf: fps=" lines over every leg without a 60 s hole. no_fault also reads Cheeky's crash log, as the
  text above always said. The old slopes stay in the notes as REPORT.

ADDITION 2026-12-16 (before the soak of cand-r12p; a report, no rule, pattern or limit above is changed): the flight sets
  [Log] RecorderDetail=1 (release default 0), and one row "texture tables" says what the two recorders' texture tables did: per
  leg the highest number of live entries, evictions and wipes (G-buffer recorder; the shadow recorder prints neither), "table
  full" and faults summed over the 10 s blocks, and the times of the wipes in mid-leg (a block that begins 60 s or more after the
  leg's start and ends before its restart; the others belong to a mission start). Without the lines: NO DATA. The row is never
  judged. The log's size is printed beside it: the module stops logging at about 32 MB.
"""
import argparse
import csv
import datetime as dt
import json
import os
import re
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb       # noqa: E402
import readout_verify2933 as v33  # noqa: E402
import readout_rcsmoke as rc      # noqa: E402

ITEM, ARM = 'soak', 'soak'
ROOM_MB = 1024   # background: DCS closer than this to its GPU budget may have been made to give memory back, which hides a leak
VR_RX = re.compile(r'vram: DCS uses (\d+) of (\d+) MB')
DROP_S = 180


def slope(pts):
    """least-squares slope per minute of [(datetime, value)]."""
    if len(pts) < 4:
        return None
    t0 = pts[0][0]
    xs = [(t - t0).total_seconds() / 60.0 for t, _ in pts]
    ys = [v for _, v in pts]
    mx, my = statistics.fmean(xs), statistics.fmean(ys)
    d = sum((x - mx) ** 2 for x in xs)
    return sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / d if d else None


TEX_RX = re.compile(r'(gbuffer|shadow) recorder 10 s texture table: (\d+) entries live\b')
TEX_N = {k: re.compile(r'(\d+) ' + k + r'\b') for k in ('evicted', 'wipes', 'table full')}
TEX_FAULT_RX = re.compile(r', fault (\d+)')
TABLE, MID_S = 8192, 60


def tables(arm, qt, lb):
    """REPORT (ADDITION 2026-12-16): (state, text) of the recorders' texture tables; never judged."""
    def num(rx, x):
        m = rx.search(x)
        return int(m.group(1)) if m else None
    ev = [(t, m.group(1), int(m.group(2)), {k: num(r, x) for k, r in TEX_N.items()}, num(TEX_FAULT_RX, x) or 0)
          for t, x in qt for m in [TEX_RX.search(x)] if m]
    log = rb.qvlog(arm)
    size = f'log {os.path.getsize(log) / 1e6:.1f} MB (the module stops at about 32)' if log and os.path.exists(log) else 'no log'
    if not ev:
        return 'NO DATA', f'no "texture table" lines; {size}'
    out, was = [], None
    wiped = []   # (time, how many): the counter runs on; a smaller value is a new count
    for t, who, _, n, _ in ev:
        if who == 'gbuffer' and n['wipes'] is not None:
            d = n['wipes'] - (was or 0) if was is None or n['wipes'] >= was else n['wipes']
            was = n['wipes']
            if d:
                wiped.append((t, d))
    for n, s, e in lb:
        le = rc.leg_end(arm, s, e)
        v = [x for x in ev if s <= x[0] < e]
        g = [x for x in v if x[1] == 'gbuffer']
        if not v:
            out.append(f'leg {n}: NO DATA'); continue
        top = {w: max([x[2] for x in v if x[1] == w], default=None) for w in ('gbuffer', 'shadow')}
        mine = [x for x in wiped if s <= x[0] < e]
        mid = [x for x in mine if (x[0] - s).total_seconds() - 10 >= MID_S and x[0] <= le]
        evi = f'evicted {g[0][3]["evicted"]} -> {g[-1][3]["evicted"]}, ' if g else ''
        out.append(f'leg {n}: most live {top["gbuffer"]} G-buffer / {top["shadow"]} shadow of {TABLE}, {evi}wipes {sum(d for _, d in mine)}, in mid-leg {sum(d for _, d in mid)}'
                   + (' (' + ', '.join(f'{t:%H:%M:%S}' for t, _ in mid[:8]) + ')' if mid else '')
                   + f', table full {sum(x[3]["table full"] or 0 for x in v)}, faults {sum(x[4] for x in v)}')
    if not lb:
        out.append(f'no legs; most live {max(x[2] for x in ev)} of {TABLE}')
    return 'REPORT', '; '.join(out) + f'; {size}'


WIN_RX = re.compile(r'(F[12]) leg (\d+)b? (\d+)$')


def f1_windows(arm):
    """{leg: [(start, end) of the F1 view after its k-th F2 visit]}, closed by the next F2 only (so both are LegWaitSec long)."""
    ev = [(t, m.group(1), int(m.group(2)), int(m.group(3))) for t, l in rb.marks(arm) for m in [WIN_RX.search(l)] if m]
    at = {(w, n, k): t for t, w, n, k in ev}
    return {n: [(at[('F1', n, k)], at[('F2', n, k + 1)]) for k in range(9) if ('F1', n, k) in at and ('F2', n, k + 1) in at]
            for n in sorted({x[2] for x in ev})}


def equal_views(pts, early, late, tol, step):
    """(rate per minute, pairs) of late - early at the same time since the window's start; (None, pairs) under 80 % paired."""
    a = [((t - early[0]).total_seconds(), v) for t, v in pts if early[0] <= t <= early[1]]
    d = []
    for t, v in pts:
        if late[0] <= t <= late[1] and a:
            ph = (t - late[0]).total_seconds()
            p0, v0 = min(a, key=lambda x: abs(x[0] - ph))
            if abs(p0 - ph) <= tol:
                d.append(v - v0)
    if len(d) < max(5, 0.8 * (late[1] - late[0]).total_seconds() / step):
        return None, len(d)
    return statistics.median(d) / ((late[0] - early[0]).total_seconds() / 60.0), len(d)


def flat(pts, win, tol, step, limit, unit):
    """(failures, notes) of the two equal-view comparisons."""
    cmp_ = [(f'leg {n} early vs late', (w[0], w[1]) if len(w) >= 2 else None) for n, w in ((n, win.get(n, [])) for n in (1, 2, 3))]
    for k in (0, 1):
        ok = len(win.get(2, [])) > k and len(win.get(3, [])) > k
        cmp_.append((f'leg 2 vs leg 3, window {k + 1}', (win[2][k], win[3][k]) if ok else None))
    bad, notes = [], []
    for lab, w in cmp_:
        if not w:
            bad.append(f'{lab}: view windows missing'); continue
        r, n = equal_views(pts, w[0], w[1], tol, step)
        if r is None:
            bad.append(f'{lab}: {n} paired samples'); continue
        notes.append(f'{lab}: {r:+.1f} {unit}/min ({n} pairs; would fail a leak over {limit - r:.0f})')
        if r > limit:
            bad.append(f'{lab}: {r:+.1f} {unit}/min')
    return bad, notes


def read_proc(path):
    out = []
    if not path or not os.path.exists(path):
        return out
    with open(path, encoding='utf-8') as fh:
        for row in csv.DictReader(fh, delimiter='\t'):
            try:
                out.append((dt.datetime.fromisoformat(row['time']), int(row['handles']), int(row['private_mb'])))
            except (KeyError, ValueError):
                continue
    return out


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(rc.early_check, argv)
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    ap.add_argument('--proc', default='')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(argv)
    arm, _ = v33.find_arm(a.run, ITEM, ARM)
    rows, notes = {}, []
    if not arm:
        verdict, bad = 'NO DATA', []
    else:
        dl = rb.lines(os.path.join(arm, 'dcs.log'))
        ql = rb.lines(rb.qvlog(arm))
        qt = rb.timed(arm, ql)
        l = v33.has(dl, 'DcsQvCull (Main): rig autostart: flying')
        rows['flying'] = ('PASS', v33.short(l)) if l else ('FAIL', 'no "rig autostart: flying" line')
        legs = rb.run_json(arm).get('legs') or []
        nomark = rc.legs_marked(arm)
        ok = len(legs) == 2 and all(x.get('fly') and x.get('awake') for x in legs) and not nomark
        rows['legs'] = ('PASS' if ok else 'FAIL', (nomark + '; ' if nomark else '') + f'{len(legs)} restart(s)')
        ref = [x for x in ql if rc.REFUSAL_RX.search(x)]
        rows['no_refusal'] = ('FAIL', ' || '.join(v33.short(x, 160) for x in ref[:3])) if ref else ('PASS', 'none')
        flt = [x for x in dl + ql if rc.FAULT_RX.search(x)] + rc.cheeky_crash(arm)
        rows['no_fault'] = ('FAIL', ' || '.join(v33.short(x, 160) for x in flt[:3])) if flt else ('PASS', 'none')
        lb = rc.leg_bounds(arm)
        ct = rc.cheeky_timed(arm)
        proc = read_proc(a.proc or os.path.join(a.run, 'soak-proc.tsv'))
        va = [(t, int(m.group(1))) for t, x in qt for m in [VR_RX.search(x)] if m]
        win = f1_windows(arm)
        wbad, vbad, hbad, pbad, fails = [], [], [], [], 0
        for n, s, e in lb:
            s2 = s + dt.timedelta(seconds=DROP_S)
            le = rc.leg_end(arm, s, e)
            wt = [(t, int(m.group(1)), int(m.group(3))) for t, x in rc.in_leg(ct, s, e) for m in [rc.WORKER_RX.search(x)] if m]
            wk = [w[1:] for w in wt]
            h = rc.hole([w[0] for w in wt if w[1] > 0], s, le)
            if not any(w[0] > 0 for w in wk):
                wbad.append(f'leg {n}: no evaluations')
            elif h:
                wbad.append(f'leg {n}: evaluations > 0: {h}')
            fails = max([fails] + [w[1] for w in wk])
            vr = [(t, v) for t, v in va if s2 <= t <= e]
            sv = slope(vr)
            h = rc.hole([t for t, _ in va], s, le)
            if h:
                vbad.append(f'leg {n}: {h}')
            pt = [(t, float(m.group(1))) for t, x in rc.in_leg(qt, s, e) for m in [rc.PERF_RX.search(x)] if m]
            pf = [v for _, v in pt]
            h = rc.hole([t for t, _ in pt], s, le)
            if h:
                pbad.append(f'leg {n}: {h}')
            hp = [(t, h) for t, h, _ in proc if s2 <= t <= e]
            sh = slope(hp)
            h = rc.hole([t for t, _, _ in proc], s, le, 90)
            if proc and h:
                hbad.append(f'leg {n}: {h}')
            pp = [p for t, _, p in proc if s <= t <= e]
            notes.append(f'leg {n} ({s:%H:%M}-{e:%H:%M}): REPORT old VRAM slope ' + (f'{sv:+.1f}' if sv is not None else 'n/a') + ' MB/min'
                         + (f' ({vr[0][1]} -> {vr[-1][1]} MB)' if vr else '') + ', handles slope ' + (f'{sh:+.1f}/min' if sh is not None else 'n/a')
                         + (f' ({hp[0][1]} -> {hp[-1][1]})' if hp else '') + (f', private {pp[0]} -> {pp[-1]} MB' if pp else '')
                         + f', fps median {statistics.median(pf) if pf else float("nan"):.1f}')
        if not lb:
            wbad.append('no legs'); vbad.append('no legs'); pbad.append('no legs')
        b, vn = flat(va, win, 6, 10, 20, 'MB')
        vbad += b
        hn = []
        if proc:
            b, hn = flat([(t, h) for t, h, _ in proc], win, 16, 30, 30, 'handles')
            hbad += b
        rows['perf'] = ('FAIL', '; '.join(pbad)) if pbad else ('PASS', f'perf lines to the end of {len(lb)} legs')
        rows['worker'] = ('FAIL', '; '.join(wbad + ([f'failures {fails}'] if fails else []))) if wbad or fails else ('PASS', f'evaluations in {len(lb)} legs, failures 0')
        rows['vram_flat'] = ('FAIL', '; '.join(vbad)) if vbad else ('PASS', '; '.join(vn))
        tight = [(int(m.group(2)) - int(m.group(1)), t) for t, x in qt for m in [VR_RX.search(x)] if m]
        if rb.bgrule.record(arm):
            notes.append(rb.bgrule.NOTE)
            if tight:
                notes.append(f'background: DCS stayed at least {min(tight)[0]} MB under its GPU budget (under {ROOM_MB} the memory row says nothing)')
            if not vbad and (not tight or min(tight)[0] < ROOM_MB):
                rows['vram_flat'] = ('NOT RESOLVED', "DCS came close to its GPU budget beside the pilot's programs: a leak could hide")
        rows['handles_flat'] = ('NOT RESOLVED', 'no soak-proc.tsv') if not proc else (('FAIL', '; '.join(hbad)) if hbad else ('PASS', '; '.join(hn)))
        rows['texture tables'] = tables(arm, qt, lb)
        if rows['texture tables'][0] == 'REPORT':
            notes.append('[Log] RecorderDetail=1 in this flight, the release default is 0: more log text than a user has, its cost not measured. No frame time of this flight proves a gain.')
        rows['exit'], en = v33.exit_row(arm, a.run, a.dcs_logs)
        notes += en
        req = ['flying', 'legs', 'perf', 'no_refusal', 'no_fault', 'worker', 'exit', 'vram_flat', 'handles_flat']
        bad = [k for k in req if rows[k][0] == 'FAIL' or (k not in ('handles_flat', 'vram_flat') and rows[k][0] != 'PASS')]
        verdict = ('SOAK FAIL' if bad else 'NOT RESOLVED (handles not read)' if rows['handles_flat'][0] != 'PASS' else
                   'NOT RESOLVED (GPU memory too tight)' if rows['vram_flat'][0] != 'PASS' else 'SOAK PASS')
        verdict = v33.outcome(arm, verdict)
        notes.append(rb.arm_info(arm))
    md = [f'# Read-out soak: {os.path.basename(os.path.normpath(a.run))}', '', f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_soak.py (pre-registered).', '',
          f'**Verdict: {verdict}**' + (f' (failing: {", ".join(bad)})' if bad else ''), '', '| row | state | detail |', '|---|---|---|']
    md += [f'| {k} | {s} | {str(d).replace("|", "/")} |' for k, (s, d) in rows.items()] + [''] + [f'- {n}' for n in notes] + ['']
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': verdict, 'failing': bad, 'rows': {k: list(v) for k, v in rows.items()}}, fh, indent=1)
    print(f'VERDICT {ITEM}: {verdict}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
