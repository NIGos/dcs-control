"""readout_sfiltgpu.py: queue Q43 (docs/MEASUREMENTS.md), "Split filter in the GPU-limited regime and by op family":
[D3D] SplitFilter / SplitFilterOps on DCS 2.9.33, flown by fly-r12-sfiltgpu.ps1 (one start per call, arms sgx, sgv, sgf,
sgs). Offline plan and family estimate: artifacts\\fable-audit-2026-12-07\\live\\sfilt-families.md.

  py -3 -I readout_sfiltgpu.py --run <round> [--arm sgx|sgv|sgf|sgs] [--engine-dir <live folder>] [--repo <checkout>]
                               [--heavy-mission <name>] [--dcs-logs <folder>]
  py -3 -I readout_sfiltgpu.py --early --arm <run>\\early --item sfiltgpu --arm-name <arm> [--engine-dir <live folder>]

Writes <round>\\readout-sfiltgpu.md and <round>\\readout-sfiltgpu.json ({"item", "verdict", "arms": {arm: {...}}}); sgv
also the engine read-out <round>\\readout-sfiltgpu-sgv.abba.md. Exit 0 with any verdict, 2 on bad arguments. The ABBA of sgv
is read by readout_refly.py's engine, imported unchanged from the round's live folder (this file's folder; else
--engine-dir, DCSC_LIVE_ENGINE, or the first artifacts\\fable-audit-2026-12-07\\live above this file), as readout_pboost.py.

PRE-REGISTERED (written 2026-12-11, before any flight of this item; not to be changed after a flight; amendments only as
dated paragraphs written before the flight they apply to). The same rule is in MEASUREMENTS.md, "GPU-limited regime".

WHY. Row split-filter-net-effect-w3 (12-11, 2.9.33, CPU-bound, FG off, 12/12 pairs): FI ON - OFF +0.076 ms [-0.046,
+0.198], NOT RESOLVED; DCS GPU use -9.64 points (about -2.0 ms of GPU per frame at 20.7 ms). FG arm (REPORT): GPU busy
-1.88 ms/frame. Hypothesis H1: the filter is mainly a GPU (driver / front-end) lever whose gain shows as frame interval only
where the GPU limits. Found offline (sfilt-families.md): SplitFilter=0 also takes away what other shipped levers get from
the filter's hooks: ChainFast and ShaderFast re-arm their CSSetShader / dispatch hooks only from its table re-hook
(g_afterRewrite; without it "partial (re-armed once per second only)", seen in every OFF block of 20261211-0405), and the
hot-air (heat pass) skip of early_shaders.h watches ExecuteCommandList through its hook. ChainFast measured -0.42 ms/frame
(R34) and ShaderFast -0.23 (R36), both GPU. So part of the -2.0 ms may be these couplings, not the skipped calls. Every arm
below with the key at 1 keeps the couplings (the context hooks are installed for any op mask; the re-hook runs at every
site call of a filtered op); only OFF drops them.

THE OP MASKS ([D3D] SplitFilterOps, bit 1 << Op: VS 1, PS 2, VS CB 4, PS CB 8, VS samp 16, PS samp 32, layout 64,
topology 128, blend 256, depth 512, raster 1024; blend and depth stay off in every arm, as shipped):
  F  0x4ff  shipped, all nine filtered families
  C  0x480  "carrier": topology + raster only (the two cheapest state words; their sites, one per draw and one per pass
            apply, keep the re-hook and so the couplings as in F)
  S  0x48f  C + VS / PS shaders + VS / PS constant buffers
  T  0x4f0  C + VS / PS samplers + input layout
  OFF       [D3D] SplitFilter 0 (stock: no site, no hook; couplings gone)
Every switch is live (config_load.inc ApplySplitFilter on every reload: a changed mask detaches and attaches again; the
attach logs "split filter: DCS context ..., table ... hooked; filtered ops 0x..."). The rig writes SplitFilterOps and
SplitFilter in ONE ini write per switch (an OFF switch writes SplitFilter 0 only).

THE REGIME (every start but sgx): heavy_germany_f4.miz, F2 15 s / F1 10 s lead, HoldPose, FG OFF, DLSS 5 OFF
(neuralRendering false), foveated DLSS off, no binding cap, the start keys of block5\\cum_heavy.json (as readout_pboost),
[Governor] Enabled 0 (the GPU-bound governor would step the recorders down: other work, and every window dirty), [Log]
PerfIntervalSec 2, StatsIntervalSec 10. Forced GPU-limited by resolution only: the profile's Quad Views focus scale
(quadFocusScale, written as focus_multiplier) raised from the pilot's 1.125 by a pre-registered ladder: rung 1 = 1.50,
rung 2 = 1.75, rung 3 = 1.75 with peripheralScale 0.30 (pilot 0.19). Every start begins at rung 1; a start INVALID only by
"not GPU-limited" moves the next start of the same arm one rung up (no other change); the rung is in the arm's profile.
CORRECTION 2026-12-16: those two profile keys do nothing while the focus area comes from Pimax Play (the pilot's profile). All 11
starts of 12-12 and 12-14, whatever their rung, ran at the pilot's own resolution (Quad Views log: focus 1952x1928, density
1.200; periphery 1074x1060, 0.198). The gate and the verdicts are measured and stand, for that resolution only. Since this date
the rungs are written into the run's Quad Views settings (focus_multiplier, peripheral_multiplier).

THE REGIME GATE (each of sgv, sgf, sgs; the A/A "aa 1" / "aa 2" 2 x 45 s is flown at F, the shipped state and the lighter
GPU load of the two sgv states): over the A/A perf lines (SETTLE_S dropped) the module's per-second verdict counts give
  GPU share = GPU seconds / verdict seconds, CPU share likewise, n = verdict seconds (need n >= MIN_REGIME_S).
  GPU-limited  GPU share >= GPU_SHARE_MIN (0.60)                     -> the start is in the regime
  CPU-bound    CPU share >= 0.60                                      -> INVALID "not GPU-limited (CPU-bound)"
  mixed        neither                                                -> INVALID "not GPU-limited (mixed)"
  capped (capcheck, > 50 % of the A/A lines)                          -> INVALID (the engine's rule)
The mean "gpu util" and render-thread busy % of the A/A lines and the GPU share of every arm's clean blocks are REPORTed.
A start INVALID on the regime never counts toward a verdict or a stop rule (MEASUREMENTS "NO-GO needs evidence").

ARM sgx (exactness on 2.9.33 and the per-op counters; one start, about 10 min, the pilot's FG regime so the rig's capture
layer has pixels (D3D12 bridge session; FG off has none), same mission and lead, HoldPose, the pilot's resolution):
  [Suite] SplitFilterVerify 1, every other suite item 0. Schedule: settle 20 s; "verify suite 1" (ops 0x4ff) suite run;
  "pause" (VK_PAUSE), 10 s; captures (4 submissions, crop 0.25,0.25,0.75,0.75) tagged img_f_a, img_f_b (F), img_c (C),
  img_f_c (F), img_off (OFF), each after its switch and 10 s; key back to F; "unpause"; then SplitFilterOps 0x7ff and
  "verify suite 2"; ops back to 0x4ff; "end".
  V1 verify (VERDICT): the suite's "split filter (verify): ops 0x4ff, N frames ... verify mismatches M" with N >= 100,
     skipped > 0 per frame, M = 0, and its "verify: 0 mismatches" line; no "split filter: off for this session" line.
     M > 0 or the latch line -> FAIL. No 0x4ff verify line -> NO DATA (suite did not run, or the filter refused).
  V2 images (VERDICT part): per capture the set of submission signatures (the SHA-256 of every projection view's pixel
     file, in layer and view order). A/A: sig(img_f_a) == sig(img_f_b), not empty -> deterministic; else NOT RESOLVED
     (instrument: paused frames not reproducible, e.g. DLSS jitter) and the image part decides nothing. Deterministic:
     the filtering of the eight non-carrier families is EXACT on the real GPU when sig(img_c) == sig(img_f_b) ==
     sig(img_f_c); DIFFERS when sig(img_c) shares no signature with sig(img_f_b) while sig(img_f_c) == sig(img_f_b);
     anything else NOT RESOLVED (drift). F against C, not against OFF: OFF also drops the couplings (ChainFast, ShaderFast,
     heat-pass skip), which have their own exactness proofs; img_off vs F is REPORT. No pixels (noPixels, a D3D11
     session) -> NOT RESOLVED (instrument).
  Counters (REPORT): the "5 s filtered" table of each suite run (no verify cost): per op site calls/frame, skip %, and the
     CPU model of sfilt-families.md (net = calls x ((1 - skip) x c - skip x (stock ns - c)), c = 2.5 and 3.0 ns, stock ns
     = split_filter.h kNsPerSkip). Suite 2 (0x7ff) adds blend and depth; its verify line is REPORT.
  sgx verdict: FAIL (V1 FAIL or V2 DIFFERS) / EXACT (verify + GPU images) / EXACT (verify only; GPU image check NOT
  RESOLVED: why) / NO DATA.

ARM sgv (VERDICT, the Q43 primary; about 24 min): F vs OFF. A/A at F; 24 x 40 s ABBA (off on on off on off off on, x3)
  with [D3D] SplitFilter 0 / 1 written live (ops stay 0x4ff); then 1; "end". readout_refly's engine unchanged (SETTLE_S 8,
  MIN_PERF 3, MIN_PAIRS 8 of 12, AA_LIMIT 0.50 ms on the frame interval, capcheck, the switch confirmation "ini reloaded
  ... D3D.SplitFilter a->b" within 10 s, rb2.dirty clean windows, the exit rule with lever D3D.SplitFilter (absent = 1),
  rig errors, START_KEYS = _PIN_SPREAD), its CPU gate OFF and THE REGIME GATE above instead. The A/A is ON, so block 1's
  switch 1 -> 0 is confirmed like every other switch (as readout_reopen.py's amendment A1). Engagement per block (the
  reader's own): ON = "hooked; filtered ops 0x4ff" state at the window start and no state change inside; OFF = no on
  state at any point of the window. Any hooked line with other ops in sgv, or "split filter: off for this session"
  inside the blocks -> INVALID / KILL as readout_reopen (a latch is a KILL: exactness).
  d = frame interval ON - OFF (ms) per clean pair, one-sided 95 % t:
    GO     upper < 0: "GPU-limited GO": the filter shortens the frame where the GPU limits (H1 holds).
    PASS   upper < +0.15 ms (non-inferior).
    NOT RESOLVED with >= MIN_PAIRS clean pairs and a clean exit: "no FI effect shown in the GPU-limited regime".
    KILL   lower > 0 (or the exit rule's kill, which stands over the regime gate).
    INVALID / NO DATA / NOT RESOLVED (too few pairs, exit not proven clean): no verdict, Q43 stays queued.
  Secondary (REPORT, never a verdict): DCS GPU busy ms per frame (dcs % x frame interval, capcheck.block_headroom) ON - OFF,
  render-thread ms ON - OFF, DCS GPU use % ON - OFF.

ARMS sgf (REPORT with pre-registered labels; about 28 min) and sgs (same rules; flown only when sgf asks for it):
  A/A at F, then 32 x 40 s blocks: sgf "off c c f f c c off" x 4, sgs "c s s c c t t c" x 4. Pairs = blocks (1,2) (3,4)
  ...: each pair holds two arms and gives one contrast, d = X - reference: C-OFF (couplings + topology + raster),
  F-C (the six other families), S-C (shaders + constant buffers), T-C (samplers + input layout). 8 pairs per contrast,
  both orders equally often. INVALID (whole start): the regime gate, A/A frame interval > 0.50 ms or unusable, a switch not
  confirmed (each changed key: "ini reloaded ... D3D.SplitFilter a->b" / "D3D.SplitFilterOps a->b" within 10 s), a clean
  block whose state is not its arm's (on with the arm's mask through the window; OFF: never on), a latch line. A dirty
  block (rb2.dirty, < MIN_PERF perf lines) only drops its pair. Per contrast with n >= MIN_PAIRS_F (6) clean pairs,
  one-sided 95 % t on the frame interval and on DCS GPU busy ms per frame:
    FI     "faster" upper < 0; "slower" lower > 0; else "n.s."
    GPU    "saves" upper < 0; "costs" lower > 0; else "n.s."
    n < 6: "too few pairs".
  sgf conclusion: COUPLINGS (C-OFF GPU saves, F-C GPU n.s.), FILTERING (F-C saves, C-OFF n.s.), BOTH, NEITHER; with any
  contrast at "too few pairs" -> NOT RESOLVED. sgs is OWED when sgf is valid and F-C reads GPU saves, FI faster or FI
  slower (something to attribute to families); otherwise it is not flown and Q43 closes without it.
  sgs: per family the two labels. A family with FI "slower" and GPU "n.s." or "costs" is a CANDIDATE TO DROP from the
  default mask: proposed to the pilot as a new SplitFilterOps default only after its own pre-registered ABBA (never from
  this read). A family with GPU "saves" is KEEP. REPORT: (S-C) + (T-C) against sgf's F-C (across starts: additivity, weak).
  Ways the factorial can mislead, named in its read-out: C's sites re-hook later than F's after a table rewrite (fewer
  sites), so a coupling that needs the re-hook before a compute dispatch can be partly lost in C and show as F-C; S and T
  share C's carrier, so their sum need not equal F-C.

Q43 closes when sgx and sgv have verdicts (EXACT / FAIL; GO / PASS / NOT RESOLVED with >= 8 clean pairs / KILL), sgf is
valid and sgs is flown or not owed. Default changes are proposals to the pilot only: sgx FAIL -> SplitFilter 0 at once (and
ChainFast / ShaderFast lose their re-arm: their own rows reopen); sgv KILL -> read with Q10's CPU-bound pairs.
--early ABORTs (exit 3): no "split filter: ... checked" line (the filter refused on this build); sgv: readout_refly's early
check (FLY, fps floor, capped / disagreeing A/A, switches and engagement of the closed blocks) plus the regime gate once
the A/A closed with >= MIN_REGIME_S verdict seconds ("not GPU-limited: fly the next rung"); sgf / sgs: early.common, the
A/A, the regime gate, switches and states of the closed blocks; sgx: early.common and the checked line.

AMENDMENT 2026-12-14 evening (test audit; labelled; no limit changed): sgx, sgf and sgs said EXACT / a conclusion without looking at
the start: a crash with enough pairs still concluded. They now need the shared start proof (readout_verify2933.unproven):
flying, the planned mission, no rig error, exit clean / report; else NOT RESOLVED. sgv has the engine's own exit rule.
"""
import argparse
import contextlib
import datetime as dt
import hashlib
import io
import json
import math
import os
import re
import statistics
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

HERE = os.path.dirname(os.path.abspath(__file__))
ITEM = 'sfiltgpu'
ARMS = ('sgx', 'sgv', 'sgf', 'sgs')
ENGINE_REL = os.path.join('artifacts', 'fable-audit-2026-12-07', 'live')

GPU_SHARE_MIN = 0.60
CPU_SHARE_MIN = 0.60
MIN_REGIME_S = 30
MIN_PAIRS_F = 6
VERIFY_MIN_FRAMES = 100
MASK = {'f': 0x4ff, 'c': 0x480, 's': 0x48f, 't': 0x4f0}
CONTRASTS = {frozenset(('c', 'off')): ('C-OFF', 'c', 'off'), frozenset(('f', 'c')): ('F-C', 'f', 'c'),
             frozenset(('s', 'c')): ('S-C', 's', 'c'), frozenset(('t', 'c')): ('T-C', 't', 'c')}
OF_ARM = {'sgf': ('C-OFF', 'F-C'), 'sgs': ('S-C', 'T-C')}
BLOCK_RX_F = r'^block (?P<k>\d+) (?P<w>off|c|f|s|t)$'
IMG_TAGS = ('img_f_a', 'img_f_b', 'img_c', 'img_f_c', 'img_off')
OPS = ('VS', 'PS', 'VS CB', 'PS CB', 'VS samp', 'PS samp', 'layout', 'topo', 'blend', 'depth', 'raster')
NS_STOCK = dict(zip(OPS, (3.7, 3.7, 6.3, 7.1, 3.7, 3.7, 3.7, 3.6, 1.8, 1.1, 4.6)))      # split_filter.h kNsPerSkip
NS_FILTER = (2.5, 3.0)                                                                   # test/split_filter_test.h, filtered call

RELOAD_RX = re.compile(r'ini reloaded at [^,]*, keys changed(?: \(cont\.\))?: (.*)$')
KEYCH_RX = re.compile(r'\bD3D\.(SplitFilterOps|SplitFilter) (\S+)->(\S+?)(?=,| \(|$)')
HOOK_RX = re.compile(r'split filter: DCS context \S+, table \S+ hooked; filtered ops (0x[0-9a-fA-F]+)')
FAIL_RX = re.compile(r'split filter: (off for this session|could not patch|could not hook|WARNING could not restore)')
LATCH_RX = re.compile(r'split filter: off for this session')
CHECKED_RX = re.compile(r'split filter: \d+ call sites and \d+ FX call-table entries checked')
HDR_RX = re.compile(r'split filter \((verify|5 s filtered)\): ops (0x[0-9a-fA-F]+), (\d+) frames, (live|not live)(, DISABLED)?; '
                    r'site calls (\d+)/frame, skipped (\d+)/frame \(([\d.]+)%\).*verify mismatches (\d+)')
OP_RX = re.compile(r'\b(VS CB|PS CB|VS samp|PS samp|VS|PS|layout|topo|blend|depth|raster)\s+site calls/frame\s+(\d+)\s+skipped\s+'
                   r'([\d.]+)%\s+foreign calls/frame\s+(\d+)\s+mismatches (\d+)')
VERIFY_OK_RX = re.compile(r'verify: 0 mismatches')
VERIFY_BAD_RX = re.compile(r'verify: mismatches found')


def ival(x):
    try:
        return int(str(x).strip(), 0)
    except ValueError:
        return None


# ---------------------------------------------------------------------------------------------------- engine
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


def load_engine(given=''):
    d = engine_dir(given)
    if not d:
        raise SystemExit('readout_refly.py not found: pass --engine-dir <the round\'s live folder>')
    if d not in sys.path:
        sys.path.insert(0, d)
    import readout_block1 as rb   # noqa: E402
    import readout_block2 as rb2  # noqa: E402
    import readout_refly as rr    # noqa: E402
    import capcheck as cc         # noqa: E402
    bind(rr)
    return rb, rb2, rr, cc


# ---------------------------------------------------------------------------------------------------- filter state
def sf_states(tl, until=None):
    """[(t, (state, ops))] of the split filter through the log: ('on', mask) at a hooked line, ('off', None) at a reload to
    SplitFilter 0, ('pending', ops) at another reload of its keys (until the attach line), ('failed', None)."""
    out, key, ops = [], None, None
    for t, l in tl:
        if until is not None and t > until:
            break
        m = RELOAD_RX.search(l)
        if m:
            ch = KEYCH_RX.findall(m.group(1))
            if ch:
                for k, _, b in ch:
                    if k == 'SplitFilter':
                        key = b
                    else:
                        ops = ival(b)
                out.append((t, ('off', None) if key == '0' else ('pending', ops)))
            continue
        if FAIL_RX.search(l):
            out.append((t, ('failed', None)))
            continue
        m = HOOK_RX.search(l)
        if m and key in (None, '1'):
            out.append((t, ('on', int(m.group(1), 16))))
    return out


def window_state(tl, s, e, want):
    """(as planned, evidence). want None = OFF (never on in [s, e]); else the mask on at s and no change inside."""
    st = sf_states(tl, e)
    at_s = next((x for t, x in reversed(st) if t <= s), None)
    inside = [x for t, x in st if s < t <= e]
    fmt = lambda x: 'unknown' if x is None else (f'on 0x{x[1]:x}' if x[0] == 'on' else x[0])
    ev = f'state at start {fmt(at_s)}, changes [{", ".join(fmt(x) for x in inside) or "none"}]'
    if want is None:
        return not ((at_s and at_s[0] == 'on') or any(x[0] == 'on' for x in inside)), ev
    return at_s == ('on', want) and not inside, ev


def confirmed_keys(tl, mark, changes, before_s, after_s):
    """The changed keys {name: target} without a matching reload line in [mark - before_s, mark + after_s]."""
    lo, hi = mark - dt.timedelta(seconds=before_s), mark + dt.timedelta(seconds=after_s)
    seen = {}
    for t, l in tl:
        if lo <= t <= hi:
            m = RELOAD_RX.search(l)
            if m:
                for k, _, b in KEYCH_RX.findall(m.group(1)):
                    seen.setdefault(k, set()).add(ival(b))
    return {k: v for k, v in changes.items() if ival(v) not in seen.get(k, set())}


# ---------------------------------------------------------------------------------------------------- regime gate
def regime(cc, tl, spans):
    g = c = n = 0
    util, busy = [], []
    for t, l in tl:
        if 'perf: fps=' not in l or not any(s <= t <= e for s, e in spans):
            continue
        m = cc.VERDICT_RX.search(l)
        if m and m.group(9):
            g += int(m.group(5)); c += int(m.group(6)); n += int(m.group(9))
        u = cc.UTIL_RX.search(l)
        if u:
            util.append(int(u.group(1)))
        b = cc.BUSY_RX.search(l)
        if b:
            busy.append(int(b.group(1)))
    r = dict(gpu=(g / n if n else None), cpu=(c / n if n else None), n=n, util=(statistics.fmean(util) if util else None),
             busy=(statistics.fmean(busy) if busy else None))
    if n < MIN_REGIME_S:
        r['cls'] = 'no data'
    elif r['gpu'] >= GPU_SHARE_MIN:
        r['cls'] = 'GPU-limited'
    elif r['cpu'] >= CPU_SHARE_MIN:
        r['cls'] = 'CPU-bound'
    else:
        r['cls'] = 'mixed'
    return r


def regime_text(r):
    f = lambda x, p=2: 'n/a' if x is None else f'{x:.{p}f}'
    return (f'regime gate: {r["cls"]} (GPU share {f(r["gpu"])}, CPU share {f(r["cpu"])} of {r["n"]} A/A verdict s; need GPU share '
            f'>= {GPU_SHARE_MIN:.2f} over >= {MIN_REGIME_S} s); A/A mean gpu util {f(r["util"], 0)} %, render-thread busy {f(r["busy"], 0)} %')


def regime_problem(r):
    if r['cls'] == 'GPU-limited':
        return None
    if r['cls'] == 'no data':
        return f'regime gate: {r["n"]} A/A verdict seconds (need {MIN_REGIME_S})'
    return f'not GPU-limited ({r["cls"]}): fly the next rung of the resolution ladder'


# ---------------------------------------------------------------------------------------------------- sgv (engine)
def bind(rr):
    """Registers sgv in readout_refly's tables (the ABBA engine is reused unchanged; its CPU gate is off for sgv)."""
    rr.LEVERS['sgv'] = dict(item=ITEM, section='D3D', key='SplitFilter', on='1', off='0', ini='engine', default='1', verdict=True, cpu=False)
    rr.ARMS_OF[ITEM] = ('sgv',)
    rr.START_KEYS['sgv'] = dict(rr._PIN_SPREAD)
    if 'sgv' not in rr.HEAVY_ARMS:
        rr.HEAVY_ARMS = tuple(rr.HEAVY_ARMS) + ('sgv',)
    if ITEM not in rr.ITEMS:
        rr.ITEMS = tuple(rr.ITEMS) + (ITEM,)
    if getattr(rr, '_sfiltgpu_bound', False):
        return
    rr._sfiltgpu_bound = True
    prev_eng, prev_check = rr.engaged, rr.check_blocks

    def engaged(arm_name, tl, ck, s, e):
        if arm_name != 'sgv':
            return prev_eng(arm_name, tl, ck, s, e)
        on, ev = window_state(tl, s, e, MASK['f'])
        if on:
            return True, 'split filter hooked, ops 0x4ff, through the window'
        off, ev2 = window_state(tl, s, e, None)
        return (not off), ev2       # on at any point (any mask) reads engaged: a fault in an OFF window, partial in ON

    def check_blocks(arm, name, tl, ck, blocks):
        probs, notes = prev_check(arm, name, tl, ck, blocks)
        if name != 'sgv' or not blocks:
            return probs, notes
        k, w, s, e, m = sorted(blocks)[0]
        if w == 'off':      # the A/A is ON: block 1's switch 1 -> 0 is confirmed too (readout_reopen amendment A1)
            lv = rr.LEVERS[name]
            rf = rr._rf()
            if not rf.confirmed(lv, lv['off'], m, tl, ck):
                probs.append(f'block {k}: switch {lv["key"]} -> {lv["off"]} not confirmed (no "ini reloaded" line within '
                             f'{rf.CONFIRM_AFTER_S:.0f} s of {m:%H:%M:%S})')
        return probs, notes

    rr.engaged = engaged
    rr.check_blocks = check_blocks


def read_sgv(rb, rb2, rr, cc, run, a, notes):
    arm = newest(rb, run, 'sgv')
    if not arm:
        return 'NO DATA', {}
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    base = os.path.join(run, f'readout-{ITEM}-sgv.abba.md')
    args = ['--run', run, '--item', ITEM, '--repo', a.repo, '--dcs-logs', a.dcs_logs, '--out', base]
    if a.heavy_mission:
        args += ['--heavy-mission', a.heavy_mission]
    with contextlib.redirect_stdout(io.StringIO()):
        rr.main(args)
    with open(os.path.join(run, f'readout-refly-{ITEM}.json'), encoding='utf-8') as fh:
        engv = json.load(fh)['verdict']
    with open(base, encoding='utf-8') as fh:
        abba = fh.read()
    m = re.search(r'frame interval ON - OFF: (\d+) clean pairs', abba)
    n = int(m.group(1)) if m else None
    reg = regime(cc, tl, rr.aa_spans(arm))
    notes.append(regime_text(reg))
    extra = {}
    st = engv
    exit_kill = engv.startswith('KILL') and ('exit rule' in abba or 'bad exit' in abba)
    rp = regime_problem(reg)
    if rp and not exit_kill and not engv.startswith('NO DATA'):
        notes.append(f'INVALID: {rp} (the engine alone said {engv})')
        st = 'INVALID'
    bad_ops = sorted({x[1] for _, x in sf_states(tl) if x[0] == 'on' and x[1] != MASK['f']})
    if bad_ops and st not in ('INVALID',) and not st.startswith('KILL'):
        notes.append('INVALID: hooked with ops ' + ', '.join(f'0x{x:x}' for x in bad_ops) + ' in sgv (the ops must stay 0x4ff)')
        st = 'INVALID'
    bl = rr.blocks_of(arm)
    if bl:
        s0, e0 = bl[0][4], max(b[3] for b in bl)
        lt = next(((t, l.strip()) for t, l in tl if s0 <= t <= e0 and LATCH_RX.search(l)), None)
        if lt and not st.startswith('KILL'):
            notes.append(f'KILL: the split filter latched off inside the blocks ({lt[0]:%H:%M:%S} {lt[1][:160]}); before: {st}')
            st = 'KILL'
    if st == 'GO':
        st = 'GO (GPU-limited: the filter shortens the frame where the GPU limits)'
    elif st == 'NOT RESOLVED' and n is not None and n >= rr.MIN_PAIRS:
        st = 'NOT RESOLVED (no frame-interval effect shown in the GPU-limited regime)'
    try:
        r = rr.read_arm(arm, 'sgv')
        for f, lab in (('gbusy', 'DCS GPU busy ms/frame'), ('rt', 'render thread ms/frame'), ('dcs', 'DCS GPU use %')):
            s2 = rr.stats(rr.diffs(r, f))
            extra[f] = s2
            notes.append(f'secondary {lab} ON - OFF: mean {rr.f3(s2["mean"], 2)}, one-sided 95 % [{rr.f3(s2["dn"], 2)}, {rr.f3(s2["up"], 2)}] '
                         f'({s2["n"]} clean pairs; REPORT)')
        for w in ('on', 'off'):
            sp = [(x['s'], x['e']) for x in r['rows'].values() if x['w'] == w and not x['why']]
            rg = regime(cc, r['tl'], sp)
            notes.append(f'blocks {w.upper()}: GPU share {rr.f3(rg["gpu"], 2, False)}, CPU share {rr.f3(rg["cpu"], 2, False)} of {rg["n"]} s (REPORT)')
    except Exception as x:      # the secondary read must never break the verdict
        notes.append(f'secondary read failed: {type(x).__name__}: {x}')
    notes.append(f'engine verdict {engv}; clean pairs {n if n is not None else "n/a"} (minimum {rr.MIN_PAIRS})')
    notes.append('')
    notes.append(abba.replace(f'# Read-out refly {ITEM}', '### Engine read-out (sgv)'))
    return st, dict(engine=engv, pairs=n, regime=reg['cls'], gbusy=extra.get('gbusy', {}).get('mean'))


# ---------------------------------------------------------------------------------------------------- sgf / sgs
def newest(rb, run, arm):
    rig = os.path.join(run, 'rig')
    rx = re.compile(rf'^{ITEM}_{arm}_\d{{4}}-\d{{4}}_(on|off)$')
    f = sorted((os.path.join(rig, d) for d in (os.listdir(rig) if os.path.isdir(rig) else []) if rx.match(d)), reverse=True)
    return f[0] if f else None


def target_of(w, ops):
    """(SplitFilter, SplitFilterOps) the rig leaves in the ini for arm word w (OFF keeps the ops it had)."""
    return ('0', ops) if w == 'off' else ('1', MASK[w])


def factorial_blocks(rb, rr, arm):
    return [(int(re.match(BLOCK_RX_F, lab).group('k')), w, s, e, m) for lab, w, s, e, m in rb.block_windows(rb.marks(arm), BLOCK_RX_F, rr.SETTLE_S)]


def check_factorial(rb, rr, arm, tl, blocks):
    """(problems, notes) of the switches and the states of the blocks (state window: readout_block1.state_end, audit1 F5)."""
    rf = rr._rf()
    writes = rb.live_writes(arm)
    probs, notes = [], []
    key, ops = '1', MASK['f']       # the A/A state
    for k, w, s, e, m in sorted(blocks):
        nk, nops = target_of(w, ops)
        ch = {}
        if nk != key:
            ch['SplitFilter'] = nk
        if nops != ops:
            ch['SplitFilterOps'] = str(nops)
        if ch:
            miss = confirmed_keys(tl, m, ch, rf.CONFIRM_BEFORE_S, rf.CONFIRM_AFTER_S)
            for kk, v in miss.items():
                probs.append(f'block {k} ({w}): switch {kk} -> {v} not confirmed (no "ini reloaded" line within {rf.CONFIRM_AFTER_S:.0f} s of {m:%H:%M:%S})')
        key, ops = nk, nops
        ok, ev = window_state(tl, s, rb.state_end(s, e, writes), None if w == 'off' else MASK[w])
        if not ok:
            probs.append(f'block {k} ({w}) not in its state: {ev}')
        elif len(notes) < 3 and w != 'off':
            notes.append(f'block {k} ({w}): {ev}')
    return probs, notes


def t95(rr, df):
    return rr.t95(df)


def label(st, kind):
    if st['n'] < MIN_PAIRS_F:
        return 'too few pairs'
    if kind == 'ft':
        return 'faster' if st['up'] < 0 else ('slower' if st['dn'] > 0 else 'n.s.')
    return 'saves' if st['up'] < 0 else ('costs' if st['dn'] > 0 else 'n.s.')


def read_factorial(rb, rb2, rr, cc, arm, name, notes):
    """-> (status, {contrast: {n, ft, gpu, rt, label_ft, label_gpu}})."""
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    invalid = []
    p, info, _ = rr.aa_check(arm, tl)
    notes.append(info or (p or ''))
    if p:
        invalid.append(p)
    cp, ci = cc.cap_check(arm, tl)
    notes.append(ci)
    if cp:
        invalid.append(cp)
    reg = regime(cc, tl, rr.aa_spans(arm))
    notes.append(regime_text(reg))
    rp = regime_problem(reg)
    if rp:
        invalid.append(rp)
    if not any(CHECKED_RX.search(l) for _, l in tl):
        invalid.append('no "split filter: ... checked" line (the filter refused on this build)')
    bl = factorial_blocks(rb, rr, arm)
    rows = {}
    for k, w, s, e, m in bl:
        why = list(rb2.dirty(tl, s, e, arm, m))
        f, n = rr.ft_of(tl, s, e)
        if f is None or n < rr.MIN_PERF:
            why.append(f'{n} perf lines (need {rr.MIN_PERF})')
        rt, _ = rb2.rt_in(tl, s, e)
        hr = cc.block_headroom(tl, s, e)
        rows[k] = dict(k=k, w=w, s=s, e=e, m=m, ft=f, rt=rt, gbusy=hr['gbusy'], why=why)
    bp, bn = check_factorial(rb, rr, arm, tl, bl)
    clean = {k for k, x in rows.items() if not x['why']}
    bp = [x for x in bp if 'not confirmed' in x or int(re.match(r'block (\d+)', x).group(1)) in clean]
    invalid += bp
    notes += bn
    if bl:
        s0, e0 = bl[0][4], max(b[3] for b in bl)
        lt = next(((t, l.strip()) for t, l in tl if s0 <= t <= e0 and LATCH_RX.search(l)), None)
        if lt:
            invalid.append(f'the split filter latched off inside the blocks ({lt[0]:%H:%M:%S}): exactness, see sgx')
    res = {}
    for c in OF_ARM[name]:
        res[c] = dict(ft=[], gpu=[], rt=[])
    for p_ in range(1, len(bl) // 2 + 1):
        a_, b_ = rows.get(2 * p_ - 1), rows.get(2 * p_)
        if not a_ or not b_ or a_['why'] or b_['why']:
            continue
        cdef = CONTRASTS.get(frozenset((a_['w'], b_['w'])))
        if not cdef or cdef[0] not in res:
            continue
        x, ref = (a_, b_) if a_['w'] == cdef[1] else (b_, a_)
        for f, key in (('ft', 'ft'), ('gpu', 'gbusy'), ('rt', 'rt')):
            if x[key] is not None and ref[key] is not None:
                res[cdef[0]][f].append(x[key] - ref[key])
    out = {}
    for c, d in res.items():
        sf, sg, sr = rr.stats(d['ft']), rr.stats(d['gpu']), rr.stats(d['rt'])
        out[c] = dict(n=sf['n'], ft=sf, gpu=sg, rt=sr, label_ft=label(sf, 'ft'), label_gpu=label(sg, 'gpu') if sg['n'] >= MIN_PAIRS_F else 'too few pairs')
        notes.append(f'{c}: {sf["n"]} clean pairs; frame interval mean {rr.f3(sf["mean"])} ms [{rr.f3(sf["dn"])}, {rr.f3(sf["up"])}] -> FI {out[c]["label_ft"]}; '
                     f'DCS GPU busy mean {rr.f3(sg["mean"], 2)} ms/frame [{rr.f3(sg["dn"], 2)}, {rr.f3(sg["up"], 2)}] -> GPU {out[c]["label_gpu"]}; '
                     f'render thread mean {rr.f3(sr["mean"], 2)} ms')
    dropped = [f'block {k}: {"; ".join(x["why"])}' for k, x in sorted(rows.items()) if x['why']]
    if dropped:
        notes.append(f'{len(dropped)} window(s) dropped: ' + ' | '.join(dropped[:6]) + (' ...' if len(dropped) > 6 else ''))
    errs = rb.arm_errors([arm])
    if errs:
        notes.insert(0, f'the rig reports: {errs[0][1][:200]}')
    if invalid:
        notes += [f'INVALID: {x}' for x in invalid]
        return 'INVALID', out
    if errs and any(v['n'] < MIN_PAIRS_F for v in out.values()):
        return 'NO DATA (aborted by the rig)', out
    return None, out


def sgf_conclusion(out):
    if any(out[c]['label_ft'] == 'too few pairs' or out[c]['label_gpu'] == 'too few pairs' for c in out):
        return 'NOT RESOLVED (too few pairs)'
    co, fc = out['C-OFF']['label_gpu'] == 'saves', out['F-C']['label_gpu'] == 'saves'
    w = 'BOTH' if co and fc else 'COUPLINGS' if co else 'FILTERING' if fc else 'NEITHER'
    return w


def sgs_owed(out):
    fc = out.get('F-C')
    return bool(fc) and (fc['label_gpu'] == 'saves' or fc['label_ft'] in ('faster', 'slower'))


def sgs_conclusion(out):
    parts = []
    for c, fam in (('S-C', 'shaders + constant buffers'), ('T-C', 'samplers + input layout')):
        x = out[c]
        if x['label_ft'] == 'too few pairs':
            parts.append(f'{c} ({fam}): too few pairs')
        elif x['label_ft'] == 'slower' and x['label_gpu'] in ('n.s.', 'costs'):
            parts.append(f'{c} ({fam}): CANDIDATE TO DROP (FI slower, GPU {x["label_gpu"]}; own pre-registered ABBA before any default change)')
        elif x['label_gpu'] == 'saves':
            parts.append(f'{c} ({fam}): KEEP (GPU saves, FI {x["label_ft"]})')
        else:
            parts.append(f'{c} ({fam}): FI {x["label_ft"]}, GPU {x["label_gpu"]}')
    return '; '.join(parts)


# ---------------------------------------------------------------------------------------------------- sgx
def suite_tables(tl):
    """[{kind, ops, frames, live, disabled, calls, skipped, pct, mism, per_op: {op: (calls, skip %, foreign, mism)}}] in log order."""
    out, cur = [], None
    for t, l in tl:
        m = HDR_RX.search(l)
        if m:
            cur = dict(t=t, kind=m.group(1), ops=int(m.group(2), 16), frames=int(m.group(3)), live=m.group(4) == 'live', disabled=bool(m.group(5)),
                       calls=int(m.group(6)), skipped=int(m.group(7)), pct=float(m.group(8)), mism=int(m.group(9)), per_op={})
            out.append(cur)
            continue
        m = OP_RX.search(l)
        if m and cur is not None:
            cur['per_op'][m.group(1)] = (int(m.group(2)), float(m.group(3)), int(m.group(4)), int(m.group(5)))
            continue
        if cur is not None and 'per site calls/frame' not in l and 'estimate at the offline' not in l:
            cur = None
    return out


def cpu_model(per_op):
    """{op: (net ms/frame at c = 2.5, at c = 3.0)}: net = calls x ((1 - r) x c - r x (stock - c)); negative = saves CPU."""
    out = {}
    for op, (calls, pct, _, _) in per_op.items():
        r = pct / 100.0
        out[op] = tuple(calls * ((1 - r) * c - r * (NS_STOCK[op] - c)) * 1e-6 for c in NS_FILTER)
    return out


def captures(arm):
    """{tag: capture folder} of the complete captures (done.txt), newest per tag."""
    tap = os.path.join(arm, 'tap')
    got = {}
    for d in sorted(os.listdir(tap)) if os.path.isdir(tap) else []:
        m = re.match(r'^cap\d+_(.+)$', d)
        if m and os.path.exists(os.path.join(tap, d, 'done.txt')):
            got[m.group(1)] = os.path.join(tap, d)
    return got


def signatures(cap):
    """(set of submission signatures, submissions, reason or None): a signature = the SHA-256 of every projection view's
    pixel file, in layer and view order."""
    path = os.path.join(cap, 'capture.jsonl')
    if not os.path.exists(path):
        return set(), 0, 'no capture.jsonl'
    sigs, n, nopix = set(), 0, False
    with open(path, encoding='utf-8') as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            o = json.loads(line)
            if 'header' in o or 'end' in o:
                if o.get('noPixels') or (o.get('header') and isinstance(o.get('header'), dict) and o['header'].get('noPixels')):
                    nopix = True
                continue
            hs = []
            for ly in o.get('layers', []):
                if ly.get('type') != 'projection':
                    continue
                for v in ly.get('views', []):
                    f = v.get('file')
                    p = os.path.join(cap, f) if f else None
                    if not p or not os.path.exists(p):
                        continue
                    with open(p, 'rb') as fp:
                        hs.append(hashlib.sha256(fp.read()).hexdigest())
            if hs:
                sigs.add(tuple(hs)); n += 1
    if not sigs:
        return sigs, 0, 'no pixels (noPixels: a D3D11 session)' if nopix else 'no pixel files'
    return sigs, n, None


def image_rule(arm):
    """-> (status, notes): EXACT / DIFFERS / NOT RESOLVED (...)."""
    cap = captures(arm)
    miss = [t for t in IMG_TAGS[:4] if t not in cap]
    if miss:
        return 'NOT RESOLVED (instrument: captures missing ' + ', '.join(miss) + ')', []
    sg = {t: signatures(cap[t]) for t in IMG_TAGS if t in cap}
    bad = [f'{t}: {sg[t][2]}' for t in IMG_TAGS[:4] if sg[t][2]]
    if bad:
        return 'NOT RESOLVED (instrument: ' + '; '.join(bad) + ')', []
    A, B, C, Fc = (sg[t][0] for t in IMG_TAGS[:4])
    notes = [f'{t}: {sg[t][1]} submissions, {len(sg[t][0])} distinct images' for t in IMG_TAGS if t in sg]
    if A != B:
        return 'NOT RESOLVED (instrument: paused frames not reproducible: the A/A captures F / F differ)', notes
    if 'img_off' in sg and not sg['img_off'][2]:
        notes.append('img_off vs F (REPORT, couplings included): ' + ('equal' if sg['img_off'][0] == B else 'differ'))
    if C == B and Fc == B:
        return 'EXACT', notes
    if C.isdisjoint(B) and Fc == B:
        return 'DIFFERS', notes
    return 'NOT RESOLVED (drift: the F capture after C does not reproduce the A/A)', notes


def read_sgx(rb, arm, notes):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    tabs = suite_tables(tl)
    v1 = next((x for x in tabs if x['kind'] == 'verify' and x['ops'] == MASK['f']), None)
    v2 = next((x for x in tabs if x['kind'] == 'verify' and x['ops'] != MASK['f']), None)
    # a latch counts against the shipped mask unless it comes with suite 2 (0x7ff: blend / depth, REPORT)
    latch = [(t, l.strip()) for t, l in tl if LATCH_RX.search(l) and not (v2 and v2['t'] - dt.timedelta(seconds=15) <= t)]
    ok_line = any(VERIFY_OK_RX.search(l) for t, l in tl if v1 and t >= v1['t'] and (not v2 or t < v2['t']))
    if v1 is None:
        st1 = 'NO DATA'
        notes.append('V1: no "split filter (verify): ops 0x4ff" line (the suite did not run, or the filter refused)')
    elif v1['mism'] > 0 or latch:
        st1 = 'FAIL'
        notes.append(f'V1 FAIL: {v1["mism"]} verify mismatches over {v1["frames"]} frames'
                     + (f'; latch line at {latch[0][0]:%H:%M:%S}: {latch[0][1][:120]}' if latch else ''))
    elif v1['frames'] >= VERIFY_MIN_FRAMES and v1['skipped'] > 0 and ok_line:
        st1 = 'PASS'
        notes.append(f'V1 PASS: ops 0x4ff, {v1["frames"]} frames, {v1["calls"]} site calls and {v1["skipped"]} skips per frame, 0 mismatches')
    else:
        st1 = 'NO DATA'
        notes.append(f'V1: verify line without opportunities or frames ({v1["frames"]} frames, {v1["skipped"]} skips/frame, '
                     f'"verify: 0 mismatches" line {"present" if ok_line else "missing"})')
    img, inotes = image_rule(arm)
    notes.append(f'V2 GPU images: {img}')
    notes += [f'  {x}' for x in inotes]
    for x in tabs:
        if x['kind'] != '5 s filtered':
            if x['ops'] != MASK['f']:
                notes.append(f'verify at ops 0x{x["ops"]:x} (REPORT): {x["frames"]} frames, mismatches {x["mism"]}')
            continue
        notes.append(f'counters, ops 0x{x["ops"]:x}, 5 s filtered: {x["calls"]} site calls/frame, {x["skipped"]} skipped ({x["pct"]:.1f} %)')
        cm = cpu_model(x['per_op'])
        notes.append('| op | site calls/frame | skipped % | net CPU ms/frame (c 2.5 / 3.0 ns; < 0 saves) |')
        notes.append('|---|---|---|---|')
        for op in OPS:
            if op in x['per_op']:
                c_, p_, _, _ = x['per_op'][op]
                notes.append(f'| {op} | {c_} | {p_:.1f} | {cm[op][0]:+.3f} / {cm[op][1]:+.3f} |')
        tot = [sum(v[i] for v in cm.values()) for i in (0, 1)]
        notes.append(f'model total {tot[0]:+.3f} / {tot[1]:+.3f} ms/frame (REPORT; the live own cost was 0.30-0.33 ms on 12-06)')
    if st1 == 'FAIL' or img == 'DIFFERS':
        st = 'FAIL'
    elif st1 == 'PASS':
        st = 'EXACT (verify + GPU images)' if img == 'EXACT' else f'EXACT (verify only; GPU image check {img})'
    else:
        st = 'NO DATA'
    return st, dict(verify=st1, images=img)


# ---------------------------------------------------------------------------------------------------- main
def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    pre = argparse.ArgumentParser(add_help=False)
    pre.add_argument('--engine-dir', default='')
    p0, rest = pre.parse_known_args(argv)
    if '--early' in rest:
        rb, rb2, rr, cc = load_engine(p0.engine_dir)
        import early
        return early.guarded(lambda x: early_check(rb, rb2, rr, cc, x), rest)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--arm', default='', choices=('',) + ARMS)
    ap.add_argument('--repo', default=os.path.dirname(os.path.dirname(os.path.dirname(HERE))))
    ap.add_argument('--heavy-mission', default='heavy_germany_f4.miz')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(rest)
    rb, rb2, rr, cc = load_engine(p0.engine_dir)
    which = [a.arm] if a.arm else [x for x in ARMS if newest(rb, a.run, x)]
    res, md = {}, [f'# Read-out Q43 split filter, GPU-limited regime and op families: {os.path.basename(os.path.normpath(a.run))}', '',
                   f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_sfiltgpu.py (criteria pre-registered in its docstring).', '']
    for name in which:
        notes = []
        arm = newest(rb, a.run, name)
        try:
            if not arm:
                st, extra = 'NO DATA', {}
                notes.append(f'no rig\\{ITEM}_{name}_* arm folder')
            elif name == 'sgx':
                st, extra = read_sgx(rb, arm, notes)
            elif name == 'sgv':
                st, extra = read_sgv(rb, rb2, rr, cc, a.run, a, notes)
            else:
                st0, out = read_factorial(rb, rb2, rr, cc, arm, name, notes)
                if st0:
                    st, extra = st0, {}
                elif name == 'sgf':
                    st = sgf_conclusion(out)
                    extra = dict(contrasts={k: dict(n=v['n'], ft=v['label_ft'], gpu=v['label_gpu']) for k, v in out.items()},
                                 sgs_owed=(sgs_owed(out) and not st.startswith('NOT RESOLVED')), fc_mean=out['F-C']['ft']['mean'])
                    notes.append('sgs (families) ' + ('OWED: F-C has something to attribute' if extra['sgs_owed'] else 'not owed'))
                    notes.append('caveat: C re-hooks at fewer sites than F; a coupling lost in C would read as F-C')
                else:
                    st = sgs_conclusion(out)
                    extra = dict(contrasts={k: dict(n=v['n'], ft=v['label_ft'], gpu=v['label_gpu']) for k, v in out.items()})
                    fc = res['sgf'].get('fc_mean') if 'sgf' in res else _sgf_fc(a.run)
                    if fc is not None and all(out[c]['ft']['mean'] is not None for c in ('S-C', 'T-C')):
                        notes.append(f'additivity (REPORT, across starts): (S-C) + (T-C) = {out["S-C"]["ft"]["mean"] + out["T-C"]["ft"]["mean"]:+.3f} ms '
                                     f'against sgf F-C {fc:+.3f} ms')
                if arm:
                    notes.append(rb.arm_info(arm) + ' (whole arm)')
            if name != 'sgv' and arm and not st.startswith(('NO DATA', 'INVALID', 'NOT RESOLVED', 'FAIL')):
                import readout_verify2933 as v33
                why = v33.unproven(arm, a.run, a.dcs_logs, a.heavy_mission)
                if why:
                    notes.append(f'NOT RESOLVED: {why}; the data alone said {st}')
                    st, extra = f'NOT RESOLVED (start not proven: {why[:120]})', dict(extra, sgs_owed=False)
        except Exception as x:      # odd data must still give a file
            st, extra = 'ERROR', {}
            notes.append(f'{type(x).__name__}: {x}')
        res[name] = dict(verdict=st, **extra)
        md += [f'## {name}', '', f'**Verdict: {st}**', ''] + [('- ' + n) if n and not n.startswith(('|', '#')) else n for n in notes] + ['']
    overall = summary(res)
    md[4:4] = [f'**Q43: {overall}**', '']
    out = os.path.join(a.run, f'readout-{ITEM}.md')
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': overall, 'arms': res, 'written': dt.datetime.now().isoformat(timespec='seconds')}, fh, default=str)
    print(f'VERDICT {ITEM}: {overall}')
    print('wrote', out)
    return 0


def _sgf_fc(run):
    p = os.path.join(run, f'readout-{ITEM}.json')
    try:
        with open(p, encoding='utf-8') as fh:
            j = json.load(fh)
        return j['arms']['sgf'].get('fc_mean')
    except (OSError, KeyError, ValueError, TypeError):
        return None


def summary(res):
    """Q43 state from the arms read: closes / open, with what is missing."""
    have = {k: v['verdict'] for k, v in res.items()}
    open_ = []
    x = have.get('sgx', 'not flown')
    if not (x.startswith('EXACT') or x == 'FAIL'):
        open_.append(f'sgx {x}')
    v = have.get('sgv', 'not flown')
    if not (v.startswith(('GO', 'PASS', 'KILL')) or v.startswith('NOT RESOLVED (no frame-interval')):
        open_.append(f'sgv {v}')
    f = have.get('sgf', 'not flown')
    if f not in ('COUPLINGS', 'FILTERING', 'BOTH', 'NEITHER'):
        open_.append(f'sgf {f}')
    if res.get('sgf', {}).get('sgs_owed') and 'sgs' not in have:
        open_.append('sgs owed, not flown')
    parts = [f'{k} {have[k]}' for k in ARMS if k in have]
    return ('closes: ' if not open_ else 'stays queued (' + '; '.join(open_) + '): ') + ' | '.join(parts)


# ---------------------------------------------------------------------------------------------------- --early
def early_check(rb, rb2, rr, cc, argv):
    import early
    a = early.args(argv)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    if not any(CHECKED_RX.search(l) for _, l in tl):
        return early.finish(['no "split filter: ... checked" line: the filter refused on this DCS build (nothing to measure)'], [])
    name = a.arm_name
    if name == 'sgx':
        probs, info = early.common(a.arm, a.min_fps, need_marks=False)
        return early.finish(probs, info)
    if name == 'sgv':
        sp = [(s, e) for s, e in rr.aa_spans(a.arm) if (e - s).total_seconds() >= 15]
        probs = []
        if len(sp) >= 2:
            r = regime(cc, tl, sp)
            p = regime_problem(r)
            if p and r['cls'] != 'no data':
                probs.append(p)
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            code = rr.early_check(argv)
        out = buf.getvalue().strip()
        if probs:
            return early.finish(probs + ([out.replace('EARLY ABORT: ', '')] if code == 3 else []), [])
        sys.stdout.write(out + '\n')
        return code
    probs, info = early.common(a.arm, a.min_fps)
    p, i2, _ = rr.aa_check(a.arm, tl, closed_only=True)
    info.append(i2)
    if p:
        probs.append(p)
    cp, ci = cc.cap_check(a.arm, tl)
    info.append(ci)
    if cp:
        probs.append(cp)
    sp = [(s, e) for s, e in rr.aa_spans(a.arm) if (e - s).total_seconds() >= 15]
    if len(sp) >= 2:
        r = regime(cc, tl, sp)
        info.append(regime_text(r))
        rp = regime_problem(r)
        if rp and r['cls'] != 'no data':
            probs.append(rp)
    bl = [b for b in factorial_blocks(rb, rr, a.arm) if (b[3] - b[2]).total_seconds() >= early.MIN_WIN_S]
    if not bl:
        probs.append('no closed "block k" window yet: the switches cannot be checked')
    bp, bn = check_factorial(rb, rr, a.arm, tl, bl)
    probs += bp
    info += bn + [f'{len(bl)} closed block(s) checked']
    return early.finish(probs, info)


if __name__ == '__main__':
    sys.exit(main())
