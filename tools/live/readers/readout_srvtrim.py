"""readout_srvtrim.py: read-out of W-18, the setShaderResources identical-tail trim ([Model] SrvTailTrim), on DCS 2.9.33:
its verify phase and its ABBA, flown in ONE start of the -SrvTrim developer payload (perf/w18-srv-tail-trim).

  py -3 -I readout_srvtrim.py --run <round> [--engine-dir <live folder>] [--repo <checkout>] [--heavy-mission <name>]
  py -3 -I readout_srvtrim.py --early --arm <run>\\early --item srvtrim --arm-name stv [--engine-dir <live folder>]

The ABBA is read by readout_refly.py's engine, imported unchanged from the round's live folder (the folder of this file
when it is copied there; else --engine-dir, DCSC_LIVE_ENGINE, or the first artifacts\\fable-audit-2026-12-07\\live found
above this file). Writes <round>\\readout-srvtrim.md and <round>\\readout-srvtrim.json ({"item", "verdict", "verify",
"abba"}). Exit 0 with any verdict, 2 on bad arguments.

PRE-REGISTERED (written 2026-12-11 before any flight of this item, committed with the payload; not to be changed after a
flight; amendments only as dated paragraphs written before the flight they apply to):

Why: the tail suite of round 20261211-0405 (readout-reopen-sfilt.md, R3 / N5 rule share >= 0.30 -> OPEN) read 72953 slots
bound per frame with an identical tail of 31306 (share 0.429) in the CPU-bound heavy start; cost model 9.48 ns/slot ->
estimate 0.2-0.6 ms/frame, not measured. This start measures it.

Payload: scripts\\build-dcsqvcull.ps1 -SrvTrim (DCSQV_DEV_SRVTRIM=1), deployed as the module for this start only. Its
log must show the trim compiled in: a "srv tail trim: not in this build" line anywhere -> INVALID (the shipped payload
flew). The call sites are found by content (srvspan::ResolveDcs, the resolve manifest's kLeverSrvSites): a
"srv tail trim: <reason>; off" refusal -> NOT RESOLVED (instrument), never a NO-GO.

The start (arm folder rig\\srvtrim_stv_<MMdd-HHmm>_<on|off>): heavy_germany_f4.miz, FG OFF, DLSS 5 OFF (neuralRendering
false), uncapped (no fps cap anywhere), HoldPose, the F2 15 s / F1 10 s lead, the start keys of block5\\cum_heavy.json
(BillboardPack 272, BillboardPinAtCreation 1, BillboardPrefilterCache 1, BillboardVbSpread 256, SubmitThread 0,
TreesByLimit 0 + its parameters, [RtMeasure] EmptySkip2 0 LogSec 5): the scene that read CPU share 1.00 in 20261210-1426
and 0.429 identical tail in 20261211-0405. [Model] SrvTailTrim 0 at the start (the shipped state: default 0). Suite keys
in the start ini: [Suite] SrvTailTrimVerify 1, SrvTailTrimVerifySec 120, every other suite item 0 (BenchEngine 0,
GpuPassTiming 0, FrameStartGap 0, SrvSpanCount 0, BenchSrvTailTrim 0).
Schedule: settle 20 s; mark "verify suite", one suite run (run_suite.flag): the verify phase, 120 s; wait for its
"verify:" line (at most 180 s after the mark); then A/A "aa 1" / "aa 2" 2 x 45 s at key 0; then 24 x 40 s ABBA
(off on on off on off off on, x3) with on = [Model] SrvTailTrim 1, off = 0, switched live (one ini write per switch; the
module reloads it: "ini reloaded ... Model.SrvTailTrim a->b") = 12 pairs; then key 0, "end".

Rules, in this order:
  V  VERIFY (the verify phase, from the mark "verify suite" to the next mark), read from the two
     "srv tail trim (verify):" counter lines and the "verify:" line the suite writes:
       KILL (NOT EXACT)  mismatches > 0, or "verify: mismatches found", or "srv tail trim: off for this session" anywhere
                         in the start. The trim left a slot bound differently from stock's call; the lever is not exact.
                         The ABBA is not read for a verdict (reported only).
       PASS              "verify: 0 mismatches", mismatches 0, trimmed calls > 0 per frame, verified = trimmed
                         (unverified 0: every trimmed call compared on d3d11), at least VERIFY_MIN_FRAMES frames.
       NOT RESOLVED (instrument)  anything else: no verify lines, "srv tail trim not available", a refusal, unverified > 0,
                         no trimmed call, too few frames. The item's verdict is then NOT RESOLVED whatever the ABBA says.
     REPORT: slots bound per frame stock vs trim (% fewer), bind calls per frame, calls outside the analysed shape, slots
     where stock's own result differs from the cache (d3d11 refused or unbound a view).
  A  ABBA (only after V = PASS): readout_refly.py's engine unchanged (SETTLE_S, MIN_PAIRS 8 of the 12 flown, AA_LIMIT
     0.50 ms, capcheck, the CPU-bound gate CPU share >= 0.60 of the A/A perf verdict seconds, the switch confirmations
     "ini reloaded ... Model.SrvTailTrim a->b", engagement per block below, the exit rule, rig errors, START_KEYS =
     readout_refly's _PIN_SPREAD as reopen sfv's amendment A2), d = frame interval ON - OFF (ms), t95 one-sided:
       GO            upper bound mean + t95 se < 0: the trim makes the frame shorter. Next step: the default stays 0 (dev
                     key) until a second verify in other content (cockpit close-up, F10 map round trip, mission restart)
                     reads 0 mismatches; only then is shipping it proposed to the pilot.
       KILL          lower bound > 0 (slower), the exit rule's kill, or a latch line inside the blocks.
       NO-GO (no gain shown)  the engine's PASS or NOT RESOLVED with at least MIN_PAIRS clean pairs: 12 pairs did not put
                     the upper bound below 0. The lever stays a dev key at 0; W-18 closes with this evidence (the interval
                     is printed); the estimate 0.2-0.6 ms was not confirmed.
       INVALID / NOT RESOLVED (too few pairs) / NO DATA  as the engine says; never a closure.
     Engagement (the reader's own): the trim's state through the log from the start: "ini reloaded ...
     Model.SrvTailTrim x->1" = pending, then "srv tail trim: on" = on; "ini reloaded ... x->0" then "srv tail trim: off"
     = off (the "off" line is new in this payload: a switch to 0 without it, while the state was on, reads failed);
     "srv tail trim: off for this session" / "could not patch" / "a call site changed" / "WARNING could not restore" /
     "srv tail trim: ...; off" = failed. ON block engaged = state on at the window start and no change inside; OFF block
     engaged (a fault) = state on at any point inside the window. The verify phase writes no on / off line (Attach(true)
     and its Detach are silent; the key stays 0).
--early ABORTs (exit 3): readout_refly's early check for the arm (FLY, fps, capped / not CPU-bound A/A, switch
confirmations, engagement of the closed blocks), plus: a "not in this build" line; a refusal line; a verify mismatch (the
verdict is KILL already); no "verify:" line VERIFY_WAIT_S after the mark "verify suite".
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
ITEM, ARM = 'srvtrim', 'stv'
VERIFY_MIN_FRAMES = 3000        # 120 s at the heavy start's ~45-60 fps gives 5400-7200; 3000 = at least ~50 s counted
VERIFY_WAIT_S = 180.0
VERIFY_MARK = 'verify suite'
ENGINE_REL = os.path.join('artifacts', 'fable-audit-2026-12-07', 'live')

# ---- log lines (srv_tail_trim.h LogCounters, suite.inc, wiring.inc ApplySrvTailTrim) --------------------------------
VCOUNT_RX = re.compile(r'srv tail trim \(verify\): ([\d.]+) frames; ([\d.]+) calls/frame \(([\d.]+) outside the analysed '
                       r'shape, stock\), ([\d.]+) bind calls/frame; stock binds ([\d.]+) slots/frame, trim ([\d.]+) '
                       r'\(([\d.]+)% fewer\); ([\d.]+) trimmed calls/frame, ([\d.]+) verified \((\d+) unverified')
VMIS_RX = re.compile(r'srv tail trim \(verify\): mismatches (\d+) calls \((\d+) slots\); slots where stock\'s own result '
                     r'differs from the cache ([\d.]+)/frame')
VOK_RX = re.compile(r'(?:^|\s)verify: 0 mismatches\s*$')
VBAD_RX = re.compile(r'verify: mismatches found -> srv tail trim NOT SAFE')
SAMPLE_RX = re.compile(r'(?:^|\s)mismatch: stage \d+ \(')
NOTBUILT_RX = re.compile(r'srv tail trim: not in this build')
UNAVAIL_RX = re.compile(r'srv tail trim not available|srv tail trim is latched off')
RELOAD_RX = re.compile(r'ini reloaded.*\bModel\.SrvTailTrim \S+->(\d)(?=,| \(|$)')
ON_RX = re.compile(r'srv tail trim: on\s*$')
OFF_RX = re.compile(r'srv tail trim: off\s*$')
LATCH_RX = re.compile(r'srv tail trim: off for this session')
FAIL_RX = re.compile(r'srv tail trim: (off for this session|could not patch|a call site changed|WARNING could not restore'
                     r'|[^;]*; off\s*$|no memory within reach)')
CHECKED_RX = re.compile(r'srv tail trim: setShaderResources and its 2 call sites checked')
REFUSED_RX = re.compile(r'srv tail trim: (?!off for this session)[^;]*; off\s*$')


# ---------------------------------------------------------------------------------------------------- verify (rule V)
def verify_rule(ls, whole=()):
    """-> (status, notes) of rule V from the lines of the verify window `ls`; `whole` = every line of the start."""
    notes = []
    everything = list(whole) or list(ls)
    if any(NOTBUILT_RX.search(l) for l in everything):
        return 'INVALID (not the -SrvTrim payload)', ['"srv tail trim: not in this build": the shipped payload flew']
    latch = next((l.strip() for l in everything if LATCH_RX.search(l)), None)
    counts = [m for l in ls for m in [VCOUNT_RX.search(l)] if m]
    mis = [m for l in ls for m in [VMIS_RX.search(l)] if m]
    ok_line = any(VOK_RX.search(l) for l in ls)
    bad_line = any(VBAD_RX.search(l) for l in ls)
    samples = [l.strip() for l in ls if SAMPLE_RX.search(l)]
    if counts:
        c = counts[-1]
        frames, calls, guarded, binds = (float(c.group(i)) for i in (1, 2, 3, 4))
        stock, trim, fewer, trimmed, verified = (float(c.group(i)) for i in (5, 6, 7, 8, 9))
        unverified = int(c.group(10))
        notes.append(f'REPORT verify: {frames:.0f} frames, {calls:.0f} calls/frame ({guarded:.0f} outside the analysed shape), '
                     f'{binds:.0f} bind calls/frame; slots bound stock {stock:.0f}/frame, trim {trim:.0f} ({fewer:.1f} % fewer); '
                     f'{trimmed:.0f} trimmed calls/frame, {verified:.0f} verified, {unverified} unverified')
    if mis:
        notes.append(f'REPORT verify: mismatches {mis[-1].group(1)} calls ({mis[-1].group(2)} slots); stock vs cache '
                     f'{float(mis[-1].group(3)):.1f} slots/frame')
    notes += [f'mismatch sample: {s[:200]}' for s in samples[:3]]
    if bad_line or (mis and int(mis[-1].group(1)) > 0) or latch:
        why = latch or ('verify: mismatches found' if bad_line else f'mismatches {mis[-1].group(1)}')
        return 'KILL (NOT EXACT)', notes + [f'kill: {why[:200]}']
    refusal = next((l.strip() for l in everything if REFUSED_RX.search(l) or UNAVAIL_RX.search(l)), None)
    if refusal:
        return 'NOT RESOLVED (instrument)', notes + [f'the trim did not install: {refusal[:200]}']
    if not counts or not mis or not ok_line:
        return 'NOT RESOLVED (instrument)', notes + ['no complete verify read-out (counter lines and "verify: 0 mismatches") '
                                                      'in the verify window']
    if frames < VERIFY_MIN_FRAMES:
        return 'NOT RESOLVED (instrument)', notes + [f'{frames:.0f} frames counted < {VERIFY_MIN_FRAMES}']
    if trimmed <= 0:
        return 'NOT RESOLVED (instrument)', notes + ['no trimmed call in the window: nothing was verified']
    if unverified > 0:
        return 'NOT RESOLVED (instrument)', notes + [f'{unverified} trimmed calls not verified (setter not a known thunk)']
    return 'PASS', notes + ['verify: 0 mismatches, every trimmed call compared with stock\'s call on d3d11']


# ---------------------------------------------------------------------------------------------------- engagement (rule A)
def states(tl, until=None):
    """[(t, state)] of the trim through the log: 'pending' (switched to 1), 'on', 'off', 'failed'."""
    out, want, cur = [], None, None
    for t, l in tl:
        if until is not None and t > until:
            break
        m = RELOAD_RX.search(l)
        if m:
            want = m.group(1)
            if want == '1' and cur != 'on':
                out.append((t, 'pending'))
                cur = 'pending'
            continue
        if FAIL_RX.search(l):
            out.append((t, 'failed'))
            cur = 'failed'
            continue
        if ON_RX.search(l) and want in (None, '1'):
            out.append((t, 'on'))
            cur = 'on'
        elif OFF_RX.search(l) and want == '0':
            out.append((t, 'off'))
            cur = 'off'
    return out


def eng(tl, s, e):
    """(engaged, evidence) for a window [s, e]: on at s and no change through e -> True; on anywhere inside -> True."""
    st = states(tl, e)
    at_s = next((x for t, x in reversed(st) if t <= s), None)
    inside = [x for t, x in st if s < t <= e]
    if at_s == 'on' and not inside:
        return True, 'srv tail trim on (state on through the window)'
    if 'on' in inside or at_s == 'on':
        return True, f'srv tail trim on for part of the window (at start {at_s}, changes {inside})'
    return False, f'srv tail trim state at start {at_s or "unknown (never switched on)"}, changes {inside or "none"}'


# ---------------------------------------------------------------------------------------------------- the item's verdict
def combine(v_status, abba_status, n_pairs, min_pairs):
    """-> the item's verdict from rule V's status and the engine's ABBA verdict."""
    if v_status.startswith('INVALID'):
        return v_status
    if v_status.startswith('KILL'):
        return 'KILL (NOT EXACT: verify mismatch)'
    if v_status != 'PASS':
        return f'NOT RESOLVED (verify: {v_status})'
    a = abba_status or 'NO DATA'
    if a.startswith('GO'):
        return 'GO'
    if a.startswith('KILL'):
        return a
    if a.startswith('PASS') or (a.startswith('NOT RESOLVED') and 'too few pairs' not in a and 'exit' not in a
                                and n_pairs is not None and n_pairs >= min_pairs):
        return 'NO-GO (no gain shown)'
    return a


# ---------------------------------------------------------------------------------------------------- engine binding
def engine_dir(given=''):
    """The round's live folder that holds readout_refly.py; None when not found."""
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
    """Registers the srvtrim arm in readout_refly's tables (the ABBA engine is reused unchanged)."""
    rr.LEVERS[ARM] = dict(item=ITEM, section='Model', key='SrvTailTrim', on='1', off='0', ini='engine', default='0',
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


# ---------------------------------------------------------------------------------------------------- main
def after_mark(rb, arm, label):
    mk = rb.marks(arm)
    for i, (t, lab) in enumerate(mk):
        if lab == label:
            return t, (mk[i + 1][0] if i + 1 < len(mk) else None)
    return None, None


def verify_of(rb, arm):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    s, e = after_mark(rb, arm, VERIFY_MARK)
    if s is None:
        return 'NOT RESOLVED (instrument)', [f'no "{VERIFY_MARK}" mark: the verify phase did not run'], tl
    ls = [l for t, l in tl if t >= s and (e is None or t <= e)]
    st, notes = verify_rule(ls, [l for _, l in tl])
    return st, notes, tl


def arm_dir(run):
    rig = os.path.join(run, 'rig')
    rx = re.compile(rf'^{ITEM}_{ARM}_\d{{4}}-\d{{4}}_(on|off)$')
    found = sorted((os.path.join(rig, d) for d in (os.listdir(rig) if os.path.isdir(rig) else []) if rx.match(d)), reverse=True)
    return found[0] if found else None


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    pre = argparse.ArgumentParser(add_help=False)
    pre.add_argument('--engine-dir', default='')
    p0, rest = pre.parse_known_args(argv)
    if '--early' in rest:
        rb, rr = load_engine(p0.engine_dir)
        import early
        return early.guarded(lambda a: early_check(rb, rr, a), rest)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--repo', default=os.path.dirname(os.path.dirname(os.path.dirname(HERE))))
    ap.add_argument('--heavy-mission', default='heavy_germany_f4.miz')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(rest)
    rb, rr = load_engine(p0.engine_dir)
    arm = arm_dir(a.run)
    if not arm:
        v_st, v_notes = 'NO DATA', [f'no rig\\{ITEM}_{ARM}_* arm folder']
        tl = []
    else:
        v_st, v_notes, tl = verify_of(rb, arm)
    base = os.path.join(a.run, 'readout-srvtrim.abba.md')
    rr.main(['--run', a.run, '--item', ITEM, '--repo', a.repo, '--dcs-logs', a.dcs_logs, '--out', base,
             '--heavy-mission', a.heavy_mission])
    with open(os.path.join(a.run, f'readout-refly-{ITEM}.json'), encoding='utf-8') as fh:
        abba = json.load(fh)['verdict']
    with open(base, encoding='utf-8') as fh:
        abba_md = fh.read()
    m = re.search(r'frame interval ON - OFF: (\d+) clean pairs', abba_md)
    n_pairs = int(m.group(1)) if m else None
    latch = [(t, l.strip()) for t, l in tl if LATCH_RX.search(l)]
    st = 'NO DATA' if v_st == 'NO DATA' else combine(v_st, abba, n_pairs, rr.MIN_PAIRS)
    if latch and not st.startswith('KILL') and not st.startswith('INVALID'):
        st = 'KILL (NOT EXACT: the trim latched off)'
    md = [f'# Read-out W-18 srv tail trim: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_srvtrim.py (criteria pre-registered in its docstring).', '',
          f'**Verdict: {st}**', '', f'## Verify (rule V): {v_st}'] + [f'- {n}' for n in v_notes] + \
         ['', f'## ABBA (rule A, readout_refly engine): {abba}' + ('' if v_st == 'PASS' else ' (REPORT only: verify did not pass)'),
          f'- clean pairs: {n_pairs if n_pairs is not None else "n/a"} (minimum {rr.MIN_PAIRS})',
          f'- latch lines: {latch[0][1][:160] if latch else "none"}', '',
          abba_md.replace('# Read-out refly srvtrim', '### Engine read-out')]
    out = os.path.join(a.run, 'readout-srvtrim.md')
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, 'readout-srvtrim.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': st, 'verify': v_st, 'abba': abba,
                   'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print(f'VERDICT {ITEM}: {st}')
    print('wrote', out)
    return 0


def early_check(rb, rr, argv):
    import early
    a = early.args(argv)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    ls = [l for _, l in tl]
    if any(NOTBUILT_RX.search(l) for l in ls):
        return early.finish(['"srv tail trim: not in this build": the shipped payload is deployed, not -SrvTrim'], [])
    ref = next((l.strip() for l in ls if REFUSED_RX.search(l) or UNAVAIL_RX.search(l)), None)
    if ref:
        return early.finish([f'the trim did not install on this DCS build: {ref[:160]}'], [])
    if any(VBAD_RX.search(l) or LATCH_RX.search(l) for l in ls):
        return early.finish(['verify mismatch: the verdict is KILL (NOT EXACT) already'], [])
    s, _ = after_mark(rb, a.arm, VERIFY_MARK)
    if s is not None and tl and (tl[-1][0] - s).total_seconds() > VERIFY_WAIT_S and \
            not any(VOK_RX.search(l) for t, l in tl if t >= s):
        return early.finish([f'no "verify:" line {VERIFY_WAIT_S:.0f} s after the mark "{VERIFY_MARK}"'], [])
    return rr.early_check(argv)


if __name__ == '__main__':
    sys.exit(main())
