"""readout_rtfi.py: queue Q11 (docs/MEASUREMENTS.md), the frame-interval read of the render-thread-only exact levers, FG off
and uncapped, on the CPU-bound heavy start, on DCS 2.9.33 and the r12 candidate package (cand-r12d or later).

  py -3 -I readout_rtfi.py --run <round> [--arm set|memo|lean|small|sr2|iapf|b3] [--engine-dir <live folder>]
                           [--repo <checkout>] [--heavy-mission <name>] [--dcs-logs <folder>]
  py -3 -I readout_rtfi.py --early --arm <run>\\early --item rtfi --arm-name <arm> [--engine-dir <live folder>]

The ABBA of each arm is read by readout_refly.py's engine, imported unchanged from the round's live folder (the folder of
this file; else --engine-dir, DCSC_LIVE_ENGINE, or the first artifacts\\fable-audit-2026-12-07\\live found above this file),
as readout_srvtrim.py does. Writes <round>\\readout-rtfi.md and <round>\\readout-rtfi.json ({"item", "verdict", "arms":
{arm: {"verdict", "engine", "pairs"}}}), one engine read-out per arm (<round>\\readout-rtfi-<arm>.abba.md). Exit 0 with any
verdict, 2 on bad arguments.

PRE-REGISTERED (written 2026-12-11 night, before any flight of this item; not to be changed after a flight; amendments only
as dated paragraphs written before the flight they apply to).

Why: six exact render-thread levers ship on render-thread time alone ("render-thread cycles only", MEASUREMENTS.md line 26:
reclassified 2026-12-11 by rule); their frame interval was never read where the render thread limits. Rows: recorder probe
memo, RtLean (ownship prefetch, DrawPre masks only), Small RT fixes, Small RT 2, B3 cockpit recorder, IA prefilter.

The levers and their switches (native\\dcsqvcull\\src\\main\\config.inc; a set RtLeanOff bit holds that lever off, live; the
shipped value is 512 = only the off-thread command-list release held off, which is NOT one of these levers and stays 512 in
every arm and state):
  arm    lever (row)                         ON (shipped)                  OFF (the old code)
  memo   recorder probe memo                 RtLeanOff 512                 RtLeanOff 540   (512 | 4 | 8 | 16)
  lean   RtLean ownship prefetch / DrawPre   RtLeanOff 512                 RtLeanOff 515   (512 | 1 | 2)
  small  Small RT fixes                      RtLeanOff 512                 RtLeanOff 992   (512 | 480)
  sr2    Small RT 2                          RtLeanOff 512                 RtLeanOff 7680  (512 | 1024 | 2048 | 4096)
  iapf   IA prefilter (size cache)           RtLeanOff 512                 RtLeanOff 33280 (512 | 32768)
  b3     B3 cockpit recorder                 [Model] GBufferRecorderCockpit 1   GBufferRecorderCockpit 0
  set    all six together (STAGE 1)          RtLeanOff 512 + cockpit 1     RtLeanOff 40959 (512 | 1..256 | 1024..4096 | 32768)
                                                                           + GBufferRecorderCockpit 0
  Bits 8192 (mask replay reuse) and 16384 (log writer kick) are not Q11 levers: they stay 0 (on) in every arm and state.

STAGE 1 is ONE start of arm "set" (the combined read). STAGE 2 (one start per lever arm) is flown ONLY when stage 1 reads KILL
(to find which lever costs), or when the pilot asks for a per-lever attribution. Why one start may carry all six: the rule is
an ABBA on the frame interval of ONE switch; the set is one switch (two ini keys written together at every block boundary,
each confirmed and each engaged, below), so the pair difference is the set's effect, and every rule (A/A, CPU-bound gate,
clean pairs, engagement, exit) applies to it unchanged. What the set cannot give is a per-lever share; the row texts below
say so.

The start (arm folder rig\\rtfi_<arm>_<MMdd-HHmm>_<on|off>, the rig script fly-r12-rtfi.ps1): heavy_germany_f4.miz, FG OFF,
DLSS 5 OFF (neuralRendering false), foveated DLSS off, uncapped (no fps cap anywhere), HoldPose, the F2 15 s / F1 10 s lead
(F1 = cockpit: the cockpit recorder has cockpit items), the start keys of block5\\cum_heavy.json (BillboardPack 272,
BillboardPinAtCreation 1, BillboardPrefilterCache 1, BillboardVbSpread 256, SubmitThread 0, TreesByLimit 0 + parameters,
[RtMeasure] EmptySkip2 0 LogSec 5), [Log] PerfIntervalSec 2, RecorderDetail 0 (the G-buffer recorder's 10 s summary line,
which carries the cockpit item count), StatsIntervalSec 10. At load: RtLeanOff = the arm's OFF value (pure live bits, nothing
installed at load), GBufferRecorderCockpit = 1 (the recorder shapes its worker pool at install from this key: a start loaded
with 0 has no cockpit slots, so the ON state could not be reached live; b3 and set switch it to 0 live before the A/A).
Schedule: the lead, then the arm's OFF state written (b3 / set: the cockpit key 0); settle 20 s; A/A "aa 1" / "aa 2" 2 x 45 s in the OFF
state; 24 x 40 s ABBA (off on on off on off off on, x3), every key of the arm written live at each switch (one ini write per
key); then the OFF state; "end". 12 pairs. Duration ~19 min in DCS, ~24 min with load and exit.

Rules (readout_refly.py's engine, unchanged: SETTLE_S 8, MIN_PERF 3, MIN_PAIRS 8 of the 12 flown, AA_LIMIT 0.50 ms on the
frame interval, capcheck (an A/A capped -> INVALID), CPU-bound gate CPU share >= 0.60 of the A/A perf verdict seconds, the
switch confirmation "ini reloaded ... D3D.RtLeanOff a->b" (or Model.GBufferRecorderCockpit for b3) within 10 s of the mark,
the engagement per block below, rb2.dirty clean windows, the exit rule (exitrule.judge with the arm's lever spec; before the
lever = the load, with the OFF value: a load crash is NO DATA "crashed before the lever"), rig errors, START_KEYS = the
engine's _PIN_SPREAD as readout_srvtrim). d = frame interval ON - OFF (ms) per pair, one-sided 95 % t:
  GO       upper bound < 0.
  PASS     upper bound < +0.15 ms (non-inferior).
  KILL     lower bound > 0, or the exit rule's kill.
  NOT RESOLVED / INVALID / NO DATA as the engine says.
Reader-own rules on top of the engine (the second key of "set"):
  C1  set: every switch of the cockpit key confirmed ("ini reloaded ... Model.GBufferRecorderCockpit a->b" within 10 s of the
      block's mark; the first OFF write, during the lead, before "aa 1"); a switch not confirmed -> INVALID (a KILL stands).
  C2  engagement of set = BOTH parts in the planned state (one part not as planned = ON not engaged / OFF engaged -> INVALID
      through the engine's rule).
Engagement (the reader's own, through the log):
  RtLeanOff part: the "rt lean: RtLeanOff=N (...)" line the module writes at every change of the key. The planned state of a
  window is the target of the last "ini reloaded ... D3D.RtLeanOff a->b" at or before the window's start (before any reload:
  the first "rt lean:" value). Planned ON: engaged when the state at the window start has none of the arm's bits set and no
  "rt lean:" line inside the window changes that. Planned OFF: engaged (a fault) when the state at the window start or any
  "rt lean:" line inside the window has one of the arm's bits clear. No "rt lean:" line at all -> not engaged.
  Cockpit part (b3, set): the G-buffer recorder's 10 s summary line "gbuffer recorder 10 s cockpit items: X/frame", counted
  for a window [s, e] when its time t is in [s + 3 s, e] (the line covers the 10 s before t, so all of it after the switch:
  s = mark + 8 s). The line is written only when cockpit items were recorded (gb_rec.h LogSummary, items counted only in
  cockpit jobs, j.cockpit). Planned ON: engaged when at least one counted line has X > 0. Planned OFF: engaged (a fault)
  when a counted line has X > 0. The planned state from the last "Model.GBufferRecorderCockpit a->b" reload at or before s
  (before any reload: 1, the load value).
Verdicts and what each writes in the rows (the rule "small exact levers ship" stands: none of these turns a lever off by
itself, except KILL):
  STAGE 1 (arm set):
    GO            the set shortens the frame. Every Q11 row: "FI GO as the Q11 set (<date>, 2.9.33, CI); no per-lever share".
                  Q11 closes.
    PASS          the set is non-inferior. Every Q11 row: "FI PASS non-inferior as the Q11 set (CI)". Q11 closes.
    NOT RESOLVED with at least MIN_PAIRS clean pairs and a clean exit: "FI not shown either way as the Q11 set (CI)". Q11
                  closes; the levers stay (exact; no loss shown: a loss needs lower > 0).
    KILL          the set lengthens the frame: STAGE 2 is owed (the six lever arms, one start each, same rules); Q11 stays
                  open with this run; no row changes until stage 2 reads.
    INVALID / NO DATA / NOT RESOLVED (too few pairs, exit not proven clean, exit rule failed): no verdict; Q11 stays queued
                  with the run folder added.
  STAGE 2 (one lever arm): its row gets the engine's verdict for that lever alone (GO / PASS / NOT RESOLVED with the CI;
                  KILL -> the lever's default is proposed to the pilot as off). INVALID / NO DATA: stays queued.
--early ABORTs (exit 3): readout_refly's early check for the arm (FLY, fps floor, capped / not CPU-bound A/A, |aa2 - aa1| >
0.50 ms, switch confirmations and engagement of the closed blocks through the reader's engagement above), plus for set: a
cockpit-key switch not confirmed in a closed block.
"""
import argparse
import datetime as dt
import json
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

HERE = os.path.dirname(os.path.abspath(__file__))
ITEM = 'rtfi'
ENGINE_REL = os.path.join('artifacts', 'fable-audit-2026-12-07', 'live')
SHIPPED = 512                                   # kRtLeanOffDefault: only bit 512 held off
MASKS = {'memo': 4 | 8 | 16, 'lean': 1 | 2, 'small': 32 | 64 | 128 | 256, 'sr2': 1024 | 2048 | 4096, 'iapf': 32768}
SET_MASK = MASKS['memo'] | MASKS['lean'] | MASKS['small'] | MASKS['sr2'] | MASKS['iapf']     # 40447; OFF value 40959
COCKPIT_ARMS = ('set', 'b3')
ARMS = ('set', 'memo', 'lean', 'small', 'sr2', 'iapf', 'b3')
ROWS = {'memo': 'recorder probe memo', 'lean': 'RtLean (ownship prefetch, DrawPre masks only)', 'small': 'Small RT fixes',
        'sr2': 'Small RT 2', 'iapf': 'IA prefilter', 'b3': 'B3 cockpit recorder', 'set': 'the Q11 set (all six)'}
CK_LAG_S = 3.0
CONFIRM_BEFORE_S, CONFIRM_AFTER_S = 2.0, 10.0

RTL_RX = re.compile(r'rt lean: RtLeanOff=(\d+) \(')
RTL_RELOAD_RX = re.compile(r'ini reloaded.*\bD3D\.RtLeanOff \S+->(\d+)(?=,| \(|$)')
CK_RELOAD_RX = re.compile(r'ini reloaded.*\bModel\.GBufferRecorderCockpit \S+->(\d)(?=,| \(|$)')
CK_RX = re.compile(r'gbuffer recorder 10 s cockpit items: ([\d.]+)/frame')


def rtl_mask(arm):
    return SET_MASK if arm == 'set' else MASKS.get(arm, 0)


def off_value(arm):
    return SHIPPED | rtl_mask(arm)


def lever_spec(arm):
    """The engine's LEVERS entry of an arm (the primary key; set's second key is the reader's own C1 / C2)."""
    if arm == 'b3':
        return dict(item=ITEM, section='Model', key='GBufferRecorderCockpit', on='1', off='0', ini='engine', default='1',
                    verdict=True, cpu=True)
    return dict(item=ITEM, section='D3D', key='RtLeanOff', on=str(SHIPPED), off=str(off_value(arm)), ini='engine',
                default=str(SHIPPED), verdict=True, cpu=True)


# ---------------------------------------------------------------------------------------------------- engagement
def planned(tl, s, rx, initial):
    """The planned value at s: the target of the last reload line matching rx at or before s, else `initial`."""
    want = initial
    for t, l in tl:
        if t > s:
            break
        m = rx.search(l)
        if m:
            want = m.group(1)
    return want


def rtl_part(tl, s, e, mask, want_on):
    """(engaged, evidence) of the RtLeanOff part. want_on: ON planned (engaged = fully on through the window); else OFF
    planned (engaged = a lever bit clear at the start or inside: a fault)."""
    at_s, inside = None, []
    for t, l in tl:
        if t > e:
            break
        m = RTL_RX.search(l)
        if not m:
            continue
        v = int(m.group(1))
        if t <= s:
            at_s = v
        else:
            inside.append(v)
    if at_s is None and not inside:
        return False, 'no "rt lean:" line up to the window end'
    vals = ([at_s] if at_s is not None else []) + inside
    if want_on:
        ok = at_s is not None and (at_s & mask) == 0 and all((v & mask) == 0 for v in inside)
        return ok, f'RtLeanOff at start {at_s}, changes {inside or "none"} (arm bits {mask})'
    bad = [v for v in vals if (v & mask) != mask]
    return bool(bad), f'RtLeanOff at start {at_s}, changes {inside or "none"} (arm bits {mask}' + \
        (f'; a lever bit clear: {bad[0]})' if bad else ')')


def ck_part(tl, s, e, want_on):
    xs = [float(m.group(1)) for t, l in tl if s + dt.timedelta(seconds=CK_LAG_S) <= t <= e for m in [CK_RX.search(l)] if m]
    on = any(x > 0 for x in xs)
    ev = f'cockpit items lines {len(xs)} ({", ".join(f"{x:.0f}" for x in xs) or "none"}/frame)'
    return on, ev


def engaged_arm(arm, tl, s, e):
    """(engaged, evidence) of one window for the engine: planned ON -> True only when every part is on; planned OFF -> True
    (a fault) when any part is on. The planned state is read from the reload lines (both parts of set are written together)."""
    parts, want_on = [], None
    if arm != 'b3':
        w = planned(tl, s, RTL_RELOAD_RX, None)
        if w is None:
            first = next((m.group(1) for _, l in tl for m in [RTL_RX.search(l)] if m), None)
            w = first
        want_on = w is not None and (int(w) & rtl_mask(arm)) == 0
    if arm in COCKPIT_ARMS:
        wck = planned(tl, s, CK_RELOAD_RX, '1') == '1'
        want_on = wck if want_on is None else want_on
        if arm == 'set' and wck != want_on:
            return (not want_on), f'set keys disagree at {s:%H:%M:%S}: RtLeanOff planned {"on" if want_on else "off"}, ' \
                                  f'cockpit planned {"on" if wck else "off"}'
    if arm != 'b3':
        parts.append(rtl_part(tl, s, e, rtl_mask(arm), want_on))
    if arm in COCKPIT_ARMS:
        parts.append(ck_part(tl, s, e, want_on))
    ev = '; '.join(p[1] for p in parts)
    if want_on:
        return all(p[0] for p in parts), f'planned ON: {ev}'
    return any(p[0] for p in parts), f'planned OFF: {ev}'


def ck_confirm(tl, marks_):
    """C1 (set): problems of the cockpit key's switches: every block whose planned state differs from the previous one, and
    the first OFF write before "aa 1"."""
    probs = []
    prev = None
    for t, lab in marks_:
        m = re.match(r'^block (\d+) (on|off)$', lab)
        if lab == 'aa 1':
            tgt, prev_now = '0', 'off'
        elif m:
            tgt, prev_now = ('1' if m.group(2) == 'on' else '0'), m.group(2)
        else:
            continue
        if prev_now != prev:
            lo = t - dt.timedelta(seconds=(CONFIRM_AFTER_S if lab == 'aa 1' else CONFIRM_BEFORE_S))
            hi = t + dt.timedelta(seconds=(0 if lab == 'aa 1' else CONFIRM_AFTER_S))
            if lab == 'aa 1':      # the OFF write comes during the settle: anywhere before "aa 1"
                lo = dt.datetime.min
            hit = any(lo <= tt <= hi and (mm := CK_RELOAD_RX.search(l)) and mm.group(1) == tgt for tt, l in tl)
            if not hit:
                probs.append(f'{lab}: switch Model.GBufferRecorderCockpit -> {tgt} not confirmed (no "ini reloaded" line)')
        prev = prev_now
    return probs


# ---------------------------------------------------------------------------------------------------- engine binding
def engine_dir(given=''):
    cands = [given, os.environ.get('DCSC_LIVE_ENGINE', ''), HERE]
    d = HERE
    for _ in range(8):
        d = os.path.dirname(d)
        cands.append(os.path.join(d, ENGINE_REL))
    for c in cands:
        if c and os.path.isfile(os.path.join(c, 'readout_refly.py')):
            return c
    return None


def bind(rr):
    """Registers the rtfi arms in readout_refly's tables (the ABBA engine is reused unchanged)."""
    for a in ARMS:
        rr.LEVERS[a] = lever_spec(a)
        rr.START_KEYS[a] = dict(rr._PIN_SPREAD)
    rr.ARMS_OF[ITEM] = ARMS[:1]
    rr.HEAVY_ARMS = tuple(rr.HEAVY_ARMS) + tuple(a for a in ARMS if a not in rr.HEAVY_ARMS)
    if ITEM not in rr.ITEMS:
        rr.ITEMS = tuple(rr.ITEMS) + (ITEM,)
    prev = rr.engaged

    def engaged(arm_name, tl, ck, s, e):
        if arm_name in ARMS and rr.LEVERS.get(arm_name, {}).get('item') == ITEM:
            return engaged_arm(arm_name, tl, s, e)
        return prev(arm_name, tl, ck, s, e)

    rr.engaged = engaged


def load_engine(given=''):
    d = engine_dir(given)
    if not d:
        raise SystemExit('readout_refly.py not found: pass --engine-dir <the round\'s live folder>')
    if d not in sys.path:
        sys.path.insert(0, d)
    import readout_block1 as rb   # noqa: E402
    import readout_refly as rr    # noqa: E402
    bind(rr)
    return rb, rr


# ---------------------------------------------------------------------------------------------------- verdicts
def stage1(engine_verdict, n_pairs, min_pairs):
    a = engine_verdict or 'NO DATA'
    if a.startswith('GO'):
        return 'GO (set)'
    if a.startswith('PASS'):
        return 'PASS (set, non-inferior)'
    if a.startswith('KILL'):
        return 'KILL (set): stage 2 owed (one start per lever arm)'
    if a == 'NOT RESOLVED' and n_pairs is not None and n_pairs >= min_pairs:
        return 'NOT RESOLVED (set: no frame-interval effect shown either way; levers stay, Q11 closes)'
    return a


def arm_dirs(run):
    rig = os.path.join(run, 'rig')
    out = {}
    names = os.listdir(rig) if os.path.isdir(rig) else []
    for a in ARMS:
        rx = re.compile(rf'^{ITEM}_{a}_\d{{4}}-\d{{4}}_(on|off)$')
        f = sorted((os.path.join(rig, d) for d in names if rx.match(d)), reverse=True)
        if f:
            out[a] = f[0]
    return out


def read_one(rb, rr, run, arm, folder, a):
    rr.ARMS_OF[ITEM] = (arm,)
    base = os.path.join(run, f'readout-{ITEM}-{arm}.abba.md')
    args = ['--run', run, '--item', ITEM, '--repo', a.repo, '--dcs-logs', a.dcs_logs, '--out', base]
    if a.heavy_mission:
        args += ['--heavy-mission', a.heavy_mission]
    import contextlib
    import io
    with contextlib.redirect_stdout(io.StringIO()):
        rr.main(args)
    with open(os.path.join(run, f'readout-refly-{ITEM}.json'), encoding='utf-8') as fh:
        eng = json.load(fh)['verdict']
    with open(base, encoding='utf-8') as fh:
        md = fh.read()
    m = re.search(r'frame interval ON - OFF: (\d+) clean pairs', md)
    n = int(m.group(1)) if m else None
    notes = []
    v = eng
    if arm == 'set':
        tl = rb.timed(folder, rb.lines(rb.qvlog(folder)))
        probs = ck_confirm(tl, rb.marks(folder))
        notes += [f'C1: {p}' for p in probs] or ['C1: every cockpit-key switch confirmed']
        if probs and not v.startswith('KILL'):
            v = 'INVALID'
        v = stage1(v, n, rr.MIN_PAIRS)
    elif v == 'NOT RESOLVED' and n is not None and n >= rr.MIN_PAIRS:
        v = 'NOT RESOLVED (no frame-interval effect shown either way)'
    return dict(verdict=v, engine=eng, pairs=n, notes=notes, md=md)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    pre = argparse.ArgumentParser(add_help=False)
    pre.add_argument('--engine-dir', default='')
    p0, rest = pre.parse_known_args(argv)
    if '--early' in rest:
        rb, rr = load_engine(p0.engine_dir)
        import early
        return early.guarded(lambda x: early_check(rb, rr, x), rest)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--arm', default='', choices=('',) + ARMS)
    ap.add_argument('--repo', default=os.path.dirname(os.path.dirname(os.path.dirname(HERE))))
    ap.add_argument('--heavy-mission', default='heavy_germany_f4.miz')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(rest)
    rb, rr = load_engine(p0.engine_dir)
    found = arm_dirs(a.run)
    want = [a.arm] if a.arm else [x for x in ARMS if x in found]
    res = {}
    for arm in want:
        if arm not in found:
            res[arm] = dict(verdict='NO DATA', engine='NO DATA', pairs=None, notes=[f'no rig\\{ITEM}_{arm}_* arm folder'], md='')
            continue
        res[arm] = read_one(rb, rr, a.run, arm, found[arm], a)
    if not res:
        st = 'NO DATA (no rtfi arm folder)'
    elif 'set' in res:
        st = res['set']['verdict']
    else:
        st = '; '.join(f'{k}: {v["verdict"]}' for k, v in res.items())
    md = [f'# Read-out Q11 rtfi: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_rtfi.py (criteria pre-registered in its docstring).', '',
          f'**Verdict: {st}**', '']
    for arm, r in res.items():
        md += [f'## {arm} ({ROWS[arm]}): {r["verdict"]}', f'- engine verdict: {r["engine"]}; clean pairs: '
               f'{r["pairs"] if r["pairs"] is not None else "n/a"} (minimum {rr.MIN_PAIRS})'] + [f'- {n}' for n in r['notes']] + \
              ['', r['md'].replace(f'# Read-out refly {ITEM}', '### Engine read-out'), '']
    out = os.path.join(a.run, f'readout-{ITEM}.md')
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': st, 'arms': {k: {x: v[x] for x in ('verdict', 'engine', 'pairs')} for k, v in res.items()},
                   'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print(f'VERDICT {ITEM}: {st}')
    print('wrote', out)
    return 0


def early_check(rb, rr, argv):
    import early
    a = early.args(argv)
    if a.arm_name == 'set':
        tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
        mk = [(t, lab) for t, lab in rb.marks(a.arm)]
        closed = []
        for i, (t, lab) in enumerate(mk):
            if i + 1 < len(mk) and (mk[i + 1][0] - t).total_seconds() >= early.MIN_WIN_S:
                closed.append((t, lab))
        probs = ck_confirm(tl, closed)
        if probs:
            return early.finish(probs, [])
    return rr.early_check(argv)


if __name__ == '__main__':
    sys.exit(main())
