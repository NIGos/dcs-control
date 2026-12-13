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
        ok = len(legs) == 2 and all(x.get('fly') and x.get('awake') for x in legs)
        rows['legs'] = ('PASS' if ok else 'FAIL', f'{len(legs)} restart(s)')
        ref = [x for x in ql if rc.REFUSAL_RX.search(x)]
        rows['no_refusal'] = ('FAIL', ' || '.join(v33.short(x, 160) for x in ref[:3])) if ref else ('PASS', 'none')
        flt = [x for x in dl + ql if rc.FAULT_RX.search(x)]
        rows['no_fault'] = ('FAIL', ' || '.join(v33.short(x, 160) for x in flt[:3])) if flt else ('PASS', 'none')
        lb = rc.leg_bounds(arm)
        ct = rc.cheeky_timed(arm)
        proc = read_proc(a.proc or os.path.join(a.run, 'soak-proc.tsv'))
        wbad, vbad, hbad, fails = [], [], [], 0
        for n, s, e in lb:
            s2 = s + dt.timedelta(seconds=DROP_S)
            wk = [(int(m.group(1)), int(m.group(3))) for t, x in rc.in_leg(ct, s, e) for m in [rc.WORKER_RX.search(x)] if m]
            if not any(w[0] > 0 for w in wk):
                wbad.append(f'leg {n}: no evaluations')
            fails = max([fails] + [w[1] for w in wk])
            vr = [(t, int(m.group(1))) for t, x in qt for m in [VR_RX.search(x)] if m and s2 <= t <= e]
            sv = slope(vr)
            if sv is None or sv > 20:
                vbad.append(f'leg {n}: ' + (f'{sv:+.1f} MB/min' if sv is not None else f'{len(vr)} vram lines'))
            pf = [float(m.group(1)) for t, x in rc.in_leg(qt, s, e) for m in [rc.PERF_RX.search(x)] if m]
            hp = [(t, h) for t, h, _ in proc if s2 <= t <= e]
            sh = slope(hp)
            if proc and (sh is None or sh > 30):
                hbad.append(f'leg {n}: ' + (f'{sh:+.1f} handles/min' if sh is not None else f'{len(hp)} samples'))
            pp = [p for t, _, p in proc if s <= t <= e]
            notes.append(f'leg {n} ({s:%H:%M}-{e:%H:%M}): VRAM slope ' + (f'{sv:+.1f}' if sv is not None else 'n/a') + ' MB/min'
                         + (f' ({vr[0][1]} -> {vr[-1][1]} MB)' if vr else '') + ', handles slope ' + (f'{sh:+.1f}/min' if sh is not None else 'n/a')
                         + (f' ({hp[0][1]} -> {hp[-1][1]})' if hp else '') + (f', private {pp[0]} -> {pp[-1]} MB' if pp else '')
                         + f', fps median {statistics.median(pf) if pf else float("nan"):.1f}')
        if not lb:
            wbad.append('no legs'); vbad.append('no legs')
        rows['worker'] = ('FAIL', '; '.join(wbad + ([f'failures {fails}'] if fails else []))) if wbad or fails else ('PASS', f'evaluations in {len(lb)} legs, failures 0')
        rows['vram_flat'] = ('FAIL', '; '.join(vbad)) if vbad else ('PASS', '<= +20 MB/min in every leg')
        rows['handles_flat'] = ('NOT RESOLVED', 'no soak-proc.tsv') if not proc else (('FAIL', '; '.join(hbad)) if hbad else ('PASS', '<= +30 handles/min in every leg'))
        rows['exit'], en = v33.exit_row(arm, a.run, a.dcs_logs)
        notes += en
        req = ['flying', 'legs', 'no_refusal', 'no_fault', 'worker', 'exit', 'vram_flat', 'handles_flat']
        bad = [k for k in req if rows[k][0] == 'FAIL' or (k != 'handles_flat' and rows[k][0] != 'PASS')]
        verdict = 'SOAK FAIL' if bad else ('NOT RESOLVED (handles not read)' if rows['handles_flat'][0] != 'PASS' else 'SOAK PASS')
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
