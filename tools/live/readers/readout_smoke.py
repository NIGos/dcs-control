"""Read-out of the SMOKE start (r9c, 2026-12-09, gen-smoke.ps1): did every live key of the READY items engage, did FLY start, are
fps and cadence sane, are the logs written. Read only; standard library; the helpers of readout_block1.py (rb), readout_block3.py
(rb3: Cheeky lines) and readout_block5.py (r5: the submit / trees line formats).

  py -3 -I readout_smoke.py --run <go-fgdiag runs\\<stamp> folder> [--out <file.md>] [--dcs-logs <Saved Games\\DCS\\Logs>]
                                                                               (or --arm <the smoke_smoke_* folder>)

One row per check, PASS or FAIL; the verdict is SMOKE PASS only when every row passes (exit 0), else SMOKE FAIL with the list
(exit 2: run-session.ps1 stops the session). The proofs are the readers' own:
  fly        dcs.log "WWT (Main): <aircraft>", DCS's own first model-time line "WORLD (Main): ModelTimeQuantizer: ANTIFREEZE
             ENABLED" (2026-12-09: the WWT line is a third-party export's, absent at 17:46), or DcsQvCull "rig autostart: flying"
  logs       DcsQvCull perf lines over the schedule (one at least every 10 s), dcs.log, an OFXR flight log with records
  fps        median perf fps from "smoke aa" to "end" >= MIN_FPS
  cadence    the FG factor in "smoke aa" (FG 2X) within CAD_2X_LO..CAD_2X_HI: OFXR's presenter submissions by kind (c = 1 real,
             2 synthetic, 0 repeat; tools\\rig\\RIG.md), factor = (real + synthetic) / real. Repeats are NOT generation: when DCS
             runs below display / N (smoke 2026-12-09: 26.6 fps, 90 Hz, 2X) OFXR re-submits the last image, so the old "subs per
             app frame" read 90 / 26.6 = 3.4 for a correct 2X (real 394, synthetic 394, repeat 562). Shown beside it, not judged.
  ini        every engine key switch has its "config: ini reloaded ... Section.Key a->b" line within -2..+10 s of its mark
  submit     "d3d submit: ENGAGED"; a SWITCH state=ENGAGED in "smoke submit on", state=PAUSED in "smoke submit off"; an
             "mtlock probe:" line within PROBE_S of "smoke submit off" (MtLockBench, measure only)
  trees      a "vb spread:" line with stride > 0, spread > 0, packed > 0 between "smoke trees on" and "smoke trees off" + 5 s,
             no "OFF for this session" / refused / not applied line
  cheeky     Cheeky log lines; "live reload: applied ... DcsTransportWorker" within 10 s of "smoke cheeky on" and of "smoke cheeky
             off"; a FEATURE_VRAM / VRAM_STAGE line (the stereonr positive control's input)
  fg3x       the FG factor in "smoke tfg on" within CAD_3X_LO..CAD_3X_HI and > CAD_SWITCH x the "smoke aa" factor (OFXR
             triple_frame_gen live)
  passes     a "gpu passes:" pass table line between "smoke suite" and "end" (GpuPassTiming + the suite step)
  capture    tap\\cap*_smoke\\done.txt (the OpenXR capture layer works)
  exit       no rig error in run.json and no exit evidence by the shared exit1 rule (exitrule.py, 2026-12-09, changed after
             seeing data: crash / dump / WER, killed, exit hang; an open dcs.log alone is reported with its baseline). rev3: the
             crash files of the DCS log folder (--dcs-logs, default <user profile>\\Saved Games\\DCS\\Logs) are checked too.
             rev2 (2026-12-09 evening, follows exitrule rev1; not changed after seeing a smoke exit): the exit row is the exit
             itself, so an exit exitrule reads 'unresolved' (no evidence, but its absence is not shown: no rig "DCS closed
             normally" note, WER not readable, no run.json start time) is not a PASS: the row reads NOT RESOLVED "exit not
             proven clean (reason)". The verdict is still SMOKE PASS only when every row passes: with NOT RESOLVED rows and no
             FAIL row it reads SMOKE NOT RESOLVED (exit 2, the session stops as on SMOKE FAIL: the pilot decides).
"""
import argparse, datetime as dt, glob, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402
import readout_block5 as r5  # noqa: E402

MIN_FPS = 16.0
CAD_2X_LO, CAD_2X_HI = 1.8, 2.2
CAD_3X_LO, CAD_3X_HI = 2.7, 3.3
CAD_SWITCH = 1.2
SUB_RX = re.compile(r'^seq=\d+ ms=([\d.]+) \S+ phase=[IE] op=(presenter_submission|app_begin_frame) .*?\bc=(\d+)')
_KIND_CACHE = {}


def sub_kinds(arm):
    """[(t, kind)] of OFXR's flight log: kind 'real' / 'synth' / 'repeat' (presenter_submission c = 1 / 2 / 0) or 'app'
    (app_begin_frame), local time by the file stamp (rb.flight_logs). Cached per arm."""
    if arm in _KIND_CACHE:
        return _KIND_CACHE[arm]
    out, seen = [], set()
    for path, t0 in rb.flight_logs(arm):
        if not t0 or os.path.basename(path) in seen:
            continue
        seen.add(os.path.basename(path))
        for l in rb.lines(path):
            m = SUB_RX.match(l)
            if m:
                k = 'app' if m.group(2) == 'app_begin_frame' else {'1': 'real', '2': 'synth', '0': 'repeat'}.get(m.group(3), 'other')
                out.append((t0 + dt.timedelta(milliseconds=float(m.group(1))), k))
    _KIND_CACHE[arm] = out
    return out


def fg_factor(kinds, span):
    """(factor, counts) in span: factor = (real + synthetic) / real submissions (2.00 = FG 2X), None without a real one."""
    s, e = span
    c = {'real': 0, 'synth': 0, 'repeat': 0, 'app': 0, 'other': 0}
    for t, k in kinds:
        if s <= t <= e:
            c[k] += 1
    return ((c['real'] + c['synth']) / c['real'] if c['real'] else None), c


def fg_detail(f, c, label):
    if f is None:
        return f'no real OFXR submission (c=1) in "{label}"'
    allp = c['real'] + c['synth'] + c['repeat']
    return (f'FG factor {f:.2f} in "{label}" (real {c["real"]}, synthetic {c["synth"]}, repeats {c["repeat"]}; '
            f'{allp / c["app"] if c["app"] else 0:.2f} submissions per app frame with the repeats)')
SETTLE = 6.0
PROBE_S = 45.0
PERF_GAP_S = 10.0
CONFIRM_BEFORE_S, CONFIRM_AFTER_S = 2.0, 10.0
FLY_RX = re.compile(r'WWT \(Main\): (?!Wwt export|Export )\S+|rig autostart: flying|WORLD \(Main\): ModelTimeQuantizer: ANTIFREEZE ENABLED')   # 2026-12-09: WWT is a third-party export line (absent at 17:46); ANTIFREEZE is DCS's own first model-time line
PERF_RX = re.compile(r'perf: fps=([\d.]+)')
PASS_RX = re.compile(r'gpu passes: [\d.]+ ms/frame')
CK_RELOAD_RX = re.compile(r'live reload: applied [^;]*\bDcsTransportWorker\b')
CK_VRAM_RX = re.compile(r'\b(FEATURE_VRAM|VRAM_STAGE)\b.*?\bdelta_mb=')
# (mark, section, key, from, to): the engine switches of gen-smoke.ps1, in order
SWITCHES = [('smoke submit on', 'D3D', 'SubmitThreadPause', '1', '0'), ('smoke submit off', 'D3D', 'SubmitThreadPause', '0', '1'),
            ('smoke trees on', 'D3D', 'BillboardVbSpread', '0', '256'), ('smoke trees on', 'D3D', 'BillboardPack', '0', '272'),
            ('smoke trees off', 'D3D', 'BillboardVbSpread', '256', '0'), ('smoke trees off', 'D3D', 'BillboardPack', '272', '0'),
            ('smoke factorial on', 'RtMeasure', 'EmptySkip2', '0', '1'), ('smoke factorial on', 'D3D', 'BillboardPrefilterCache', '0', '1'),
            ('smoke factorial off', 'RtMeasure', 'EmptySkip2', '1', '0'), ('smoke factorial off', 'D3D', 'BillboardPrefilterCache', '1', '0')]


def find_arm(run):
    c = sorted(glob.glob(os.path.join(run, '**', 'smoke_smoke_*'), recursive=True), key=os.path.getmtime)
    c = [x for x in c if os.path.isdir(x)]
    return c[-1] if c else None


def window(mk, label, settle=0.0):
    """(start, end) of the mark's window: the mark (+ settle) to the next mark; None without the mark."""
    for i, (t, lab) in enumerate(mk):
        if lab == label:
            return t + dt.timedelta(seconds=settle), (mk[i + 1][0] if i + 1 < len(mk) else t + dt.timedelta(seconds=60))
    return None


def at(mk, label):
    return next((t for t, lab in mk if lab == label), None)


def check(arm, dcs_logs=None):
    """-> [(name, PASS / FAIL, detail)]."""
    rows = []

    def row(name, ok, detail):
        rows.append((name, 'PASS' if ok else 'FAIL', detail))
    mk = rb.marks(arm)
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    dl = rb.lines(os.path.join(arm, 'dcs.log'))
    if not mk:
        return [('marks', 'FAIL', 'no marks.tsv: the schedule did not run (DCS did not start or FLY failed)')]
    fly = any(FLY_RX.search(l) for l in dl) or any(FLY_RX.search(l) for _, l in tl)
    row('fly', fly, 'dcs.log aircraft / ANTIFREEZE line or rig autostart flying' if fly else
        'no "WWT (Main): <aircraft>" and no "ModelTimeQuantizer: ANTIFREEZE ENABLED" in dcs.log and no "rig autostart: flying": FLY not reached')
    t0, t1 = at(mk, 'smoke aa'), at(mk, 'end')
    perf = [(t, float(m.group(1))) for t, l in tl for m in [PERF_RX.search(l)] if m]
    span = [(t, f) for t, f in perf if t0 and t1 and t0 <= t <= t1]
    gaps = [(b[0] - a[0]).total_seconds() for a, b in zip(span, span[1:])]
    ev = rb.present_events(arm)
    lg = bool(span) and (max(gaps) if gaps else 0) <= PERF_GAP_S and bool(dl) and bool(ev)
    row('logs', lg, f'{len(span)} perf lines from "smoke aa" to "end", largest gap {max(gaps) if gaps else 0:.0f} s (<= {PERF_GAP_S:.0f}); dcs.log {len(dl)} lines; OFXR records {len(ev)}')
    med = statistics.median(f for _, f in span) if span else None
    row('fps', med is not None and med >= MIN_FPS, f'median {med:.1f} fps (>= {MIN_FPS:g})' if med is not None else 'no perf line')
    w = window(mk, 'smoke aa', SETTLE)
    kinds = sub_kinds(arm)
    c2, n2 = fg_factor(kinds, w) if w else (None, {})
    row('cadence', c2 is not None and CAD_2X_LO <= c2 <= CAD_2X_HI,
        (fg_detail(c2, n2, 'smoke aa') + f' (FG 2X: {CAD_2X_LO}-{CAD_2X_HI})') if w else 'no "smoke aa" mark')
    miss = []
    for label, sec, key, a, b in SWITCHES:
        t = at(mk, label)
        rx = re.compile(r'ini reloaded.*\b' + re.escape(f'{sec}.{key}') + r' ' + re.escape(a) + '->' + re.escape(b) + r'(?=,| \(|$)')
        if t is None or not any(t - dt.timedelta(seconds=CONFIRM_BEFORE_S) <= x <= t + dt.timedelta(seconds=CONFIRM_AFTER_S) and rx.search(l) for x, l in tl):
            miss.append(f'{sec}.{key} {a}->{b} at "{label}"')
    row('ini', not miss, f'{len(SWITCHES)} engine switches confirmed by "ini reloaded"' if not miss else 'not confirmed: ' + '; '.join(miss))
    sub = [m.group(1) for _, l in tl for m in [r5.SUBMIT_RX.search(l)] if m]
    sw = [(t, m.group(2)) for t, l in tl for m in [r5.SWITCH_RX.search(l)] if m]
    # audit1 (2026-12-09): the switch may be logged up to CONFIRM_BEFORE_S before its own mark (the key is written just
    # before the mark) and is looked for only up to rb.state_end (the NEXT window's key write / 2 s before the next mark)
    wr = rb.live_writes(arm)
    def swin(label):
        w = window(mk, label)
        return (w[0] - dt.timedelta(seconds=CONFIRM_BEFORE_S), rb.state_end(w[0], w[1], wr)) if w else None
    won, woff = swin('smoke submit on'), swin('smoke submit off')
    e_on = bool(won) and any(won[0] <= t <= won[1] and s == 'ENGAGED' for t, s in sw)
    e_off = bool(woff) and any(woff[0] <= t <= woff[1] and s == 'PAUSED' for t, s in sw)
    toff = at(mk, 'smoke submit off')
    probe = bool(toff) and any(toff <= t <= toff + dt.timedelta(seconds=PROBE_S) and r5.MTPROBE_RX.search(l) for t, l in tl)
    why = []
    if 'ENGAGED' not in sub:
        why.append('no "d3d submit: ENGAGED"' + (' (installed, then KILLED before its window ever opened)' if 'KILLED' in sub
                                                 else ' (SubmitThread=1 did not install it)') + (' ("not installed")' if 'not installed' in sub else ''))
    if 'KILLED' in sub:
        kl = next((f'{t:%H:%M:%S} {m.group(2).strip(": ").split(";")[0]}' for t, l in tl for m in [r5.SUBMIT_RX.search(l)] if m and m.group(1) == 'KILLED'), '')
        why.append(f'"d3d submit: KILLED" ({kl})')
    if not e_on:
        why.append('no SWITCH state=ENGAGED in "smoke submit on"')
    if not e_off:
        why.append('no SWITCH state=PAUSED in "smoke submit off"')
    if not probe:
        why.append(f'no "mtlock probe:" line within {PROBE_S:.0f} s of "smoke submit off"')
    row('submit', not why, 'ENGAGED, SWITCH ENGAGED / PAUSED, mtlock probe' if not why else '; '.join(why))
    ton, toff2 = at(mk, 'smoke trees on'), at(mk, 'smoke trees off')
    vb = [(t, int(m.group(1)), int(m.group(2)), int(m.group(4))) for t, l in tl for m in [r5.VB_RX.search(l)] if m]
    bad = [l.strip()[:120] for _, l in tl if r5.VB_BAD_RX.search(l)]
    eng = bool(ton and toff2) and any(ton < t <= toff2 + dt.timedelta(seconds=5) and s > 0 and sp > 0 and pk > 0 for t, s, sp, pk in vb)
    row('trees', eng and not bad, ('engaged: a "vb spread:" line with stride, spread and packed > 0' if eng else 'no "vb spread:" line with packed spread draws in "smoke trees on"') + (f'; BUT a refusal / fault line: {bad[0]}' if bad else ''))
    import readout_block3 as rb3
    ck = rb3.cheeky_timed(arm)      # THE shared cut (rb2.cheeky_cut, review rev1 #10): this DCS start's lines only
    ckp = rb3.rb2.cheeky_problem(arm)
    cw = []
    for label in ('smoke cheeky on', 'smoke cheeky off'):
        t = at(mk, label)
        if t is None or not any(t - dt.timedelta(seconds=CONFIRM_BEFORE_S) <= x <= t + dt.timedelta(seconds=CONFIRM_AFTER_S) and CK_RELOAD_RX.search(l) for x, l in ck):
            cw.append(f'no "live reload: applied ... DcsTransportWorker" within {CONFIRM_AFTER_S:.0f} s of "{label}"')
    if not any(CK_VRAM_RX.search(l) for _, l in ck):
        cw.append('no Cheeky FEATURE_VRAM / VRAM_STAGE line')
    row('cheeky', bool(ck) and not cw and not ckp, ckp if ckp else (f'{len(ck)} Cheeky lines; reloads and FEATURE_VRAM seen' if ck and not cw else ('no Cheeky log lines (Cheeky not loaded)' if not ck else '; '.join(cw))))
    w3 = window(mk, 'smoke tfg on', SETTLE)
    c3, n3 = fg_factor(kinds, w3) if w3 else (None, {})
    row('fg3x', bool(c2 and c3) and CAD_3X_LO <= c3 <= CAD_3X_HI and c3 > CAD_SWITCH * c2,
        (fg_detail(c3, n3, 'smoke tfg on') + f' vs {c2:.2f} in "smoke aa" (3X: {CAD_3X_LO}-{CAD_3X_HI} and > {CAD_SWITCH} x)')
        if (c2 and c3) else 'FG factor not readable in "smoke tfg on" / "smoke aa"')
    ts = at(mk, 'smoke suite')
    pt = bool(ts and t1) and any(ts <= t <= t1 + dt.timedelta(seconds=15) and PASS_RX.search(l) for t, l in tl)
    row('passes', pt, '"gpu passes:" table after the suite step' if pt else 'no "gpu passes:" line after "smoke suite" (GpuPassTiming / the suite step)')
    caps = [c for c in glob.glob(os.path.join(arm, 'tap', 'cap*_smoke*')) if os.path.exists(os.path.join(c, 'done.txt'))]
    row('capture', bool(caps), f'{os.path.basename(caps[0])} complete' if caps else 'no complete tap\\cap*_smoke capture (done.txt)')
    rj = rb.run_json(arm)
    errs = [str(rj.get(k)) for k in ('error', 'stopError', 'awakeAbort', 'crash') if rj.get(k)]
    # exit1 (2026-12-09, changed after seeing data): the shared exit rule (exitrule.judge); run.json exitCrash is only the rig's
    # reading of the dcs.log tail, not evidence; an open dcs.log without evidence is reported with its baseline (row passes)
    import exitrule as er
    rig_ = os.path.dirname(arm)
    j = er.judge(arm, rig_, dcs_logs or None, run=os.path.dirname(rig_))     # rev3: the DCS log folder's crash files are checked
    ok = not errs and j['verdict'] != 'kill'
    if ok and j['verdict'] == 'unresolved':      # rev2: no evidence, but its absence is not shown -> not a PASS
        rows.append(('exit', 'NOT RESOLVED', f'exit not proven clean ({"; ".join(j.get("unresolved") or ["exitrule: unresolved"])}): '
                                             'no PASS without the "DCS closed normally" note of the rig, a readable WER log and the start time (exitrule rev1)'))
    else:
        row('exit', ok, ('clean' if j['verdict'] == 'clean' else j['notes'][-1]) if ok else '; '.join(errs + j['kill']))
    return rows


def render(arm, rows):
    fails = [f'{n}: {d}' for n, st, d in rows if st != 'PASS']
    v = ('SMOKE PASS' if not fails else 'SMOKE NOT RESOLVED' if all(st == 'NOT RESOLVED' for n, st, d in rows if st != 'PASS')
         else 'SMOKE FAIL')
    md = [f'# Smoke start: {os.path.basename(arm) if arm else "none"}', '', f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_smoke.py.', '',
          f'**{v}**' + ('' if not fails else f' ({len(fails)}): ' + ' | '.join(fails)), '', '| check | state | detail |', '|---|---|---|']
    md += [f'| {n} | {st} | {d} |' for n, st, d in rows]
    return v, fails, '\n'.join(md) + '\n'


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', default='')
    ap.add_argument('--arm', default='')
    ap.add_argument('--out', default='')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(argv)
    arm = a.arm or (find_arm(a.run) if a.run else None)
    rows = check(arm, a.dcs_logs) if arm else [('arm', 'FAIL', f'no smoke_smoke_* folder in {a.run}')]
    v, fails, md = render(arm, rows)
    out = a.out or (os.path.join(a.run, 'readout-smoke.md') if a.run else '')
    if out:
        with open(out, 'w', encoding='utf-8') as fh:
            fh.write(md)
    sys.stdout.write(v + ('' if not fails else ': ' + ' | '.join(fails)) + '\n')
    return 0 if not fails else 2


if __name__ == '__main__':
    sys.exit(main())
