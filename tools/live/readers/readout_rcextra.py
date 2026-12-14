"""readout_rcextra.py: two release-candidate smoke starts on trial-r12 (2026-12-11): D sharphud (fly-r12-sharphud.ps1) and
E nightrc (fly-r12-night.ps1). Read only; readout_block1 / readout_verify2933 / readout_rcsmoke / early helpers.

  py -3 -I readout_rcextra.py --item sharphud|nightrc --run <round>
  py -3 -I readout_rcextra.py --early --arm <run>\\early --item sharphud|nightrc --arm-name <arm>

PRE-REGISTERED (2026-12-11 02:15, before either start flew). Smoke verdicts: SMOKE PASS when every REQUIRED row passes,
else SMOKE FAIL naming the rows; REPORT rows never decide.
Common REQUIRED rows: flying ("rig autostart: flying"), perf (>= 20 "perf: fps=" lines while marked), no_refusal and no_fault
(readout_rcsmoke's patterns: resolver / scene / overlay refusals; EXCEPTION / access violation, Cheeky crash lines of this
start), exit (exitrule via readout_verify2933.exit_row).
D sharphud (Sharp HUD = FrameGenHudSymbology on the F-16, qvbench_i23_f16_ap_map.miz, pilot FG + DLSS 5, HoldPose):
  rp_hooked   "symbology: record render point hooked", and no "NOT hooked" line after it
  views       the last "symbology: N commits, views present V" line has N > 0 and V > 0 (the HUD was found in a view)
  ofxr_key    live/ofxr/ofxr_bridge.ini hud_symbology=1
  sym_fault   no "symbology: a fault" line
  REPORT      overflow, alpha valid / not, the cost figures of the last line, coverage alpha, OpenXR capture folders.
E nightrc (Kola F-14B night copy qvbench_v8_kolanight2.miz, pilot profile: FG + DLSS 5 + DLSS improvements):
  repair      a "dlss repair: parts running:" line, no "dlss repair: off for this session" and no "injection off for this
              session" line
  repair_ran  the last "dlss repair: applied N" line has N > 0 (the low-light repair evaluated at night)
  worker      Cheeky "DCS transport worker: N focus evaluations" with N > 0 at least once, failures 0
  REPORT      low light gate lines (open / closed / blind), [DLSS] ForceAutoExposure and EdgeRepair in the flown ini, Cheeky
              auto exposure lines, colour / vrfx lines (night colour), fps median per window.
--early ABORT: early.common, no flying line, a refusal line.

AMENDMENT 2026-12-14 (test audit; no threshold changed): the perf lines must cover the marked window (readout_rcsmoke.hole: no
stretch over 60 s without one), so a log that stops after 20 lines is not a pass.
"""
import argparse
import datetime as dt
import glob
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

ARMS = {'sharphud': 'shud', 'nightrc': 'night'}
SYM_RX = re.compile(r'symbology: (\d+) commits, views present (\d+) \(window (\d+), overflow (\d+)\), alpha valid (\d+) / not (\d+)')
APPLIED_RX = re.compile(r'dlss repair: applied (\d+), skipped (\d+), injected (\d+)')


def ini_val(path, key):
    for enc in ('utf-16', 'utf-8-sig', 'utf-8'):
        try:
            with open(path, encoding=enc) as fh:
                txt = fh.read()
            if '[' not in txt:
                continue
            m = re.findall(rf'(?im)^\s*{re.escape(key)}\s*=\s*(\S*)', txt)
            return m[-1] if m else None
        except (OSError, UnicodeError):
            continue
    return None


def common(arm, run, dcs_logs):
    r, notes = {}, []
    dl = rb.lines(os.path.join(arm, 'dcs.log'))
    ql = rb.lines(rb.qvlog(arm))
    l = v33.has(dl, 'DcsQvCull (Main): rig autostart: flying')
    r['flying'] = ('PASS', v33.short(l)) if l else ('FAIL', 'no "rig autostart: flying" line')
    qt = rb.timed(arm, ql)
    mk = rb.marks(arm)
    s0, e0 = (mk[0][0], mk[-1][0]) if mk else (None, None)
    pt = [(t, float(m.group(1))) for t, x in qt for m in [rc.PERF_RX.search(x)] if m and s0 and s0 <= t <= e0]
    pf = [v for _, v in pt]
    gap = rc.hole([t for t, _ in pt], s0, e0) if s0 else 'no marks'
    r['perf'] = ('PASS' if len(pf) >= 20 and not gap else 'FAIL', (gap + '; ' if gap else '') + f'{len(pf)} perf lines while marked, fps median {statistics.median(pf) if pf else float("nan"):.1f}, min {min(pf) if pf else float("nan"):.1f}')
    ref = [x for x in ql if rc.REFUSAL_RX.search(x)]
    r['no_refusal'] = ('FAIL', f'{len(ref)} line(s): ' + ' || '.join(v33.short(x, 160) for x in ref[:4])) if ref else ('PASS', 'no refusal line')
    flt = [x for x in dl + ql if rc.FAULT_RX.search(x)]
    crash = rc.cheeky_crash(arm)
    r['no_fault'] = ('FAIL', f'{len(flt)} fault line(s), {len(crash)} Cheeky crash line(s): ' + ' || '.join(v33.short(x, 160) for x in (flt + crash)[:4])) \
        if flt or crash else ('PASS', 'no EXCEPTION / access violation line, no Cheeky crash line this start')
    r['exit'], en = v33.exit_row(arm, run, dcs_logs)
    notes += en
    for lab, s, e in [(lab, s, e) for _, lab, s, e, _ in rb.block_windows(mk, r'^(?P<w>(night|hud) .+)$', 0)] if mk else []:
        f = [float(m.group(1)) for t, x in qt for m in [rc.PERF_RX.search(x)] if m and s <= t <= e]
        notes.append(f'window {lab}: fps median {statistics.median(f) if f else float("nan"):.1f} ({len(f)} lines)')
    return r, notes, ql


def sharphud(arm, run, dcs_logs):
    r, notes, ql = common(arm, run, dcs_logs)
    hk = [i for i, x in enumerate(ql) if 'symbology: record render point hooked' in x]
    nh = [i for i, x in enumerate(ql) if 'symbology: record render point NOT hooked' in x]
    r['rp_hooked'] = ('PASS', v33.short(ql[hk[0]], 160)) if hk and not any(i > hk[0] for i in nh) else \
        ('FAIL', (v33.short(ql[nh[-1]], 200) if nh else 'no "record render point hooked" line'))
    sl = [(x, m) for x in ql for m in [SYM_RX.search(x)] if m]
    if sl:
        x, m = sl[-1]
        c, v = int(m.group(1)), int(m.group(2))
        r['views'] = ('PASS' if c > 0 and v > 0 else 'FAIL', f'{len(sl)} lines; last: {c} commits, views present {v}')
        notes.append(f'REPORT symbology last line: window {m.group(3)}, overflow {m.group(4)}, alpha valid {m.group(5)} / not {m.group(6)}; '
                     + v33.short(x[x.find('cost GPU'):], 200))
    else:
        r['views'] = ('FAIL', 'no "symbology: N commits" line')
    hs = ini_val(os.path.join(arm, 'live', 'ofxr', 'ofxr_bridge.ini'), 'hud_symbology')
    r['ofxr_key'] = ('PASS' if hs == '1' else 'FAIL', f'hud_symbology={hs}')
    fl = [x for x in ql if 'symbology: a fault' in x]
    r['sym_fault'] = ('FAIL', v33.short(fl[0], 200)) if fl else ('PASS', 'no symbology fault line')
    caps = glob.glob(os.path.join(arm, 'tap', 'cap*'))
    notes.append(f'REPORT OpenXR capture folders: {len(caps)}')
    return r, notes, ['flying', 'rp_hooked', 'views', 'ofxr_key', 'sym_fault', 'perf', 'no_refusal', 'no_fault', 'exit']


def nightrc(arm, run, dcs_logs):
    r, notes, ql = common(arm, run, dcs_logs)
    pr = [x for x in ql if 'dlss repair: parts running:' in x]
    off = [x for x in ql if re.search(r'dlss repair: (injection )?off for this session', x)]
    r['repair'] = ('PASS' if pr and not off else 'FAIL', (v33.short(pr[-1], 200) if pr else 'no "parts running" line') + (f'; OFF: {v33.short(off[0], 200)}' if off else ''))
    ap = [int(m.group(1)) for x in ql for m in [APPLIED_RX.search(x)] if m]
    r['repair_ran'] = ('PASS' if ap and ap[-1] > 0 else 'FAIL', f'{len(ap)} "applied" lines; last applied {ap[-1] if ap else "n/a"}')
    ck = [x for x in rb.lines(os.path.join(arm, 'cheeky', 'CheekyFoveatedDLSS.log'))] if os.path.exists(os.path.join(arm, 'cheeky', 'CheekyFoveatedDLSS.log')) else []
    if not ck:
        ck = [x for p in glob.glob(os.path.join(arm, 'cheeky', '*.log')) for x in rb.lines(p)]
    wk = [(int(m.group(1)), int(m.group(3))) for x in ck for m in [rc.WORKER_RX.search(x)] if m]
    fails = max((w[1] for w in wk), default=0)
    r['worker'] = ('PASS' if any(w[0] > 0 for w in wk) and not fails else 'FAIL', f'{len(wk)} worker lines, max evaluations {max((w[0] for w in wk), default=0)}, failures {fails}')
    gate = [x for x in ql if 'low light gate' in x]
    notes.append(f'REPORT low light gate lines {len(gate)}' + (f'; first: {v33.short(gate[0], 160)}; last: {v33.short(gate[-1], 160)}' if gate else ''))
    ini = os.path.join(arm, 'engine-ini-flown.ini')
    notes.append(f'REPORT flown ini: [DLSS] ForceAutoExposure={ini_val(ini, "ForceAutoExposure")}, EdgeRepair={ini_val(ini, "EdgeRepair")}, [Color] Mode={ini_val(ini, "Mode")}')
    ae = [x for x in ck if 'exposure' in x.lower()]
    notes.append(f'REPORT Cheeky exposure lines {len(ae)}' + (f'; last: {v33.short(ae[-1], 160)}' if ae else ''))
    col = [x for x in ql if re.search(r'\bcolou?r\b|vrfx:', x, re.I)]
    notes.append(f'REPORT colour / vrfx lines {len(col)}' + (f'; last: {v33.short(col[-1], 160)}' if col else ''))
    return r, notes, ['flying', 'repair', 'repair_ran', 'worker', 'perf', 'no_refusal', 'no_fault', 'exit']


def early_check(argv):
    import early
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, need_marks=True)
    if not v33.has(rb.lines(os.path.join(a.arm, 'dcs.log')), 'DcsQvCull (Main): rig autostart: flying'):
        probs.append('flying: no "rig autostart: flying" line')
    ref = [x for x in rb.lines(rb.qvlog(a.arm)) if rc.REFUSAL_RX.search(x)]
    if ref:
        probs.append(f'no_refusal: {v33.short(ref[0], 200)}')
    return early.finish(probs, info)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser()
    ap.add_argument('--item', required=True, choices=sorted(ARMS))
    ap.add_argument('--run', required=True)
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(argv)
    arm, _ = v33.find_arm(a.run, a.item, ARMS[a.item])
    if not arm:
        rows, notes, req, verdict, bad = {}, ['no arm folder'], [], 'NO DATA', []
    else:
        rows, notes, req = (sharphud if a.item == 'sharphud' else nightrc)(arm, a.run, a.dcs_logs)
        bad = [k for k in req if rows.get(k, ('FAIL',))[0] != 'PASS']
        verdict = v33.outcome(arm, 'SMOKE PASS' if not bad else 'SMOKE FAIL')
        notes.append(rb.arm_info(arm))
    md = [f'# Read-out {a.item}: {os.path.basename(os.path.normpath(a.run))}', '', f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_rcextra.py (pre-registered in its docstring).', '',
          f'**Verdict: {verdict}**' + (f' (failing: {", ".join(bad)})' if bad else ''), '', '| row | state | detail |', '|---|---|---|']
    for k in req:
        s, d = rows.get(k, ('-', 'not read'))
        md.append(f'| {k} | {s} | {str(d).replace("|", "/")} |')
    md += [''] + [f'- {n}' for n in notes if n] + ['']
    with open(os.path.join(a.run, f'readout-{a.item}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(a.run, f'readout-{a.item}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': a.item, 'verdict': verdict, 'failing': bad, 'rows': {k: list(v) for k, v in rows.items()}}, fh, indent=1)
    print(f'VERDICT {a.item}: {verdict}' + (f' (failing: {", ".join(bad)})' if bad else ''))
    return 0


if __name__ == '__main__':
    sys.exit(main())
