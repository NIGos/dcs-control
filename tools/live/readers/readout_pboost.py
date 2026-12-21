"""readout_pboost.py: queue Q12 (docs/MEASUREMENTS.md), the frame-interval read of the culling partition boost ([Scene]
PartitionBoost), FG off and uncapped, on the CPU-bound heavy start, on DCS 2.9.33 and the r12 candidate package (cand-r12d
or later).

  py -3 -I readout_pboost.py --run <round> [--engine-dir <live folder>] [--repo <checkout>] [--heavy-mission <name>]
                             [--dcs-logs <folder>]
  py -3 -I readout_pboost.py --early --arm <run>\\early --item pboost --arm-name pb [--engine-dir <live folder>]

The ABBA is read by readout_refly.py's engine, imported unchanged from the round's live folder (the folder of this file;
else --engine-dir, DCSC_LIVE_ENGINE, or the first artifacts\\fable-audit-2026-12-07\\live found above this file), as
readout_srvtrim.py does. Writes <round>\\readout-pboost.md and <round>\\readout-pboost.json ({"item", "verdict", "engine",
"pairs"}) and the engine's read-out <round>\\readout-pboost.abba.md. Exit 0 with any verdict, 2 on bad arguments.

PRE-REGISTERED (written 2026-12-11 night, before any flight of this item; not to be changed after a flight; amendments only
as dated paragraphs written before the flight they apply to).

Why: the boost ships on (the app writes 1). Its 2.9.32 NO-GO (2026-12-05) read only collect ms per quad, a secondary
endpoint (3.007 vs 2.974); 2.9.30 measured +2 % fps across starts; the frame interval was never read in-start.

The lever (native\\dcsqvcull\\src\\main\\wiring.inc HookCollect, config_load.inc): on = every collect call raises DCS's
collect thread cap (DCSScene+0x40 to at least 8, the call's argument to at least 7); off = the field goes back to DCS's own
value at the next call. Per call, nothing at load (with [Scene] CollectThreadsMax absent / 0, as shipped), so a live switch
reaches the same state as a start loaded with the key. Live: "ini reloaded ... Scene.PartitionBoost a->b".

The start (arm folder rig\\pboost_pb_<MMdd-HHmm>_<on|off>, the rig script fly-r12-pboost.ps1): heavy_germany_f4.miz, FG OFF,
DLSS 5 OFF (neuralRendering false), foveated DLSS off, uncapped (no fps cap anywhere), HoldPose, the F2 15 s / F1 10 s lead,
the start keys of block5\\cum_heavy.json (BillboardPack 272, BillboardPinAtCreation 1, BillboardPrefilterCache 1,
BillboardVbSpread 256, SubmitThread 0, TreesByLimit 0 + parameters, [RtMeasure] EmptySkip2 0 LogSec 5), [Log]
PerfIntervalSec 2, StatsIntervalSec 10, [Scene] PartitionBoost 0 at load (OFF), CollectThreadsMax absent. Schedule: settle
20 s; A/A "aa 1" / "aa 2" 2 x 45 s at 0; 24 x 40 s ABBA (off on on off on off off on, x3), [Scene] PartitionBoost 1 / 0
written live at each switch; then 0; "end". 12 pairs. ~19 min in DCS, ~24 min with load and exit.

Rules (readout_refly.py's engine, unchanged: SETTLE_S 8, MIN_PERF 3, MIN_PAIRS 8 of the 12 flown, AA_LIMIT 0.50 ms on the
frame interval, capcheck (an A/A capped -> INVALID), CPU-bound gate CPU share >= 0.60 of the A/A perf verdict seconds, the
switch confirmation "ini reloaded ... Scene.PartitionBoost a->b" within 10 s of the mark, the engagement per block below,
rb2.dirty clean windows, the exit rule (exitrule.judge, lever Scene.PartitionBoost on 1 / off 0, absent 0; the load is
before the lever: a load crash is NO DATA "crashed before the lever"), rig errors, START_KEYS = the engine's _PIN_SPREAD as
readout_srvtrim). d = frame interval ON - OFF (ms) per pair, one-sided 95 % t:
  GO       upper bound < 0: the row gets "FI GO (<date>, 2.9.33, CI)"; the NO-GO on collect ms is superseded by the primary
           endpoint. Q12 closes.
  PASS     upper bound < +0.15 ms: "FI PASS non-inferior (CI)"; the boost stays on. Q12 closes.
  NOT RESOLVED with at least MIN_PAIRS clean pairs and a clean exit: "FI not shown either way (CI)"; the boost stays on (no
           loss shown: a loss needs lower > 0). Q12 closes.
  KILL     lower bound > 0, or the exit rule's kill: the boost makes the frame longer on 2.9.33: turning its app default off
           is proposed to the pilot. Q12 closes with the KILL.
  INVALID / NO DATA / NOT RESOLVED (too few pairs, exit not proven clean, exit rule failed): no verdict; Q12 stays queued
           with the run folder added.
Engagement (the reader's own, through the log): the worker's "stats: ... boost=on|off" line (every StatsIntervalSec = 10 s;
"on" = HookCollect's own condition: key on, Scene.dll layout verified, a plausible stock thread limit; the line states the
current state, not a span). The planned state of a window = the target of the last "ini reloaded ... Scene.PartitionBoost
a->b" at or before the window start (before any reload: 0, the load value). Planned ON: engaged when the window [s, e]
holds at least one stats line and every one says boost=on. Planned OFF: engaged (a fault) when a stats line inside says
boost=on. A "partition boost: unexpected scene layout" line anywhere in the start is reported (the ON blocks then read not
engaged: INVALID, never a NO-GO).
--early ABORTs (exit 3): readout_refly's early check for the arm (FLY, fps floor, capped / not CPU-bound A/A, |aa2 - aa1| >
0.50 ms, switch confirmations and engagement of the closed blocks), plus: a "partition boost: unexpected scene layout" line.
"""
import argparse
import contextlib
import datetime as dt
import io
import json
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

HERE = os.path.dirname(os.path.abspath(__file__))
ITEM, ARM = 'pboost', 'pb'
ENGINE_REL = os.path.join('artifacts', 'fable-audit-2026-12-07', 'live')

STATS_RX = re.compile(r'stats: \S+(?: FAULTED)? boost=(on|off)\b')
RELOAD_RX = re.compile(r'ini reloaded.*\bScene\.PartitionBoost \S+->(\d)(?=,| \(|$)')
LAYOUT_RX = re.compile(r'partition boost: unexpected scene layout')


def eng(tl, s, e):
    """(engaged, evidence) of one window: planned ON -> every stats line on (at least one); planned OFF -> any line on."""
    want = '0'
    for t, l in tl:
        if t > s:
            break
        m = RELOAD_RX.search(l)
        if m:
            want = m.group(1)
    xs = [m.group(1) for t, l in tl if s <= t <= e for m in [STATS_RX.search(l)] if m]
    ev = f'planned {"ON" if want == "1" else "OFF"}: stats lines {len(xs)} (boost={"/".join(xs) or "none"})'
    if want == '1':
        return bool(xs) and all(x == 'on' for x in xs), ev
    return any(x == 'on' for x in xs), ev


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
    """Registers the pboost arm in readout_refly's tables (the ABBA engine is reused unchanged)."""
    rr.LEVERS[ARM] = dict(item=ITEM, section='Scene', key='PartitionBoost', on='1', off='0', ini='engine', default='0',
                          verdict=True, cpu=True)
    rr.ARMS_OF[ITEM] = (ARM,)
    rr.START_KEYS[ARM] = dict(rr._PIN_SPREAD)
    if ARM not in rr.HEAVY_ARMS:
        rr.HEAVY_ARMS = tuple(rr.HEAVY_ARMS) + (ARM,)
    if ITEM not in rr.ITEMS:
        rr.ITEMS = tuple(rr.ITEMS) + (ITEM,)
    prev = rr.engaged

    def engaged(arm_name, tl, ck, s, e):
        if arm_name == ARM:
            return eng(tl, s, e)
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


def verdict_of(engine_verdict, n_pairs, min_pairs):
    a = engine_verdict or 'NO DATA'
    if a == 'NOT RESOLVED' and n_pairs is not None and n_pairs >= min_pairs:
        return 'NOT RESOLVED (no frame-interval effect shown either way; the boost stays on, Q12 closes)'
    if a.startswith('KILL'):
        return a + ' (propose the app default off to the pilot)'
    return a


def arm_dir(run):
    rig = os.path.join(run, 'rig')
    rx = re.compile(rf'^{ITEM}_{ARM}_\d{{4}}-\d{{4}}_(on|off)$')
    f = sorted((os.path.join(rig, d) for d in (os.listdir(rig) if os.path.isdir(rig) else []) if rx.match(d)), reverse=True)
    return f[0] if f else None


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
    ap.add_argument('--repo', default=os.path.dirname(os.path.dirname(os.path.dirname(HERE))))
    ap.add_argument('--heavy-mission', default='heavy_germany_f4.miz')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(rest)
    rb, rr = load_engine(p0.engine_dir)
    arm = arm_dir(a.run)
    notes = []
    if arm:
        lay = next((l.strip() for l in rb.lines(rb.qvlog(arm)) if LAYOUT_RX.search(l)), None)
        if lay:
            notes.append(f'REPORT: {lay[:200]} (the boost cannot engage on this Scene.dll: ON blocks not engaged)')
    base = os.path.join(a.run, f'readout-{ITEM}.abba.md')
    args = ['--run', a.run, '--item', ITEM, '--repo', a.repo, '--dcs-logs', a.dcs_logs, '--out', base]
    if a.heavy_mission:
        args += ['--heavy-mission', a.heavy_mission]
    with contextlib.redirect_stdout(io.StringIO()):
        rr.main(args)
    with open(os.path.join(a.run, f'readout-refly-{ITEM}.json'), encoding='utf-8') as fh:
        engv = json.load(fh)['verdict']
    with open(base, encoding='utf-8') as fh:
        abba_md = fh.read()
    m = re.search(r'frame interval ON - OFF: (\d+) clean pairs', abba_md)
    n = int(m.group(1)) if m else None
    st = verdict_of(engv, n, rr.MIN_PAIRS) if arm else 'NO DATA'
    md = [f'# Read-out Q12 partition boost: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_pboost.py (criteria pre-registered in its docstring).', '',
          f'**Verdict: {st}**', '', f'- engine verdict: {engv}; clean pairs: {n if n is not None else "n/a"} (minimum {rr.MIN_PAIRS})'] + \
         [f'- {x}' for x in notes] + ['', abba_md.replace(f'# Read-out refly {ITEM}', '### Engine read-out')]
    out = os.path.join(a.run, f'readout-{ITEM}.md')
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': st, 'engine': engv, 'pairs': n, 'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print(f'VERDICT {ITEM}: {st}')
    print('wrote', out)
    return 0


def early_check(rb, rr, argv):
    import early
    a = early.args(argv)
    lay = next((l.strip() for l in rb.lines(rb.qvlog(a.arm)) if LAYOUT_RX.search(l)), None)
    if lay:
        return early.finish([f'the boost cannot engage on this Scene.dll: {lay[:160]}'], [])
    return rr.early_check(argv)


if __name__ == '__main__':
    sys.exit(main())
