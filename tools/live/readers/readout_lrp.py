"""Read-out of the lrp item (2026-12-09): the left+right periphery one-pass CEILING ([Views] LrPeriphery, research payload of
branch perf/f9-lr-periphery), step 0 of the "pair the periphery views" lever. One DCS start (gen-lrp.ps1, run-lrp.ps1). Read
only; standard library; the helpers of readout_block1.py (rb) and readout_block2.py (rb2) only (t95 and the mission check are
copied here so a concurrent edit of readout_block3/4 cannot break this reader; since exit1 the exit state is exitrule.py's).

  py -3 -I readout_lrp.py --run <go-fgdiag runs\\<stamp> folder> [--plan planLRP.json] [--out <file.md>] [--dcs-logs <dir>]
                          [--heavy-mission heavy_germany_f4.miz]
  py -3 -I readout_lrp.py --exit-check --run <round of run-lrpexit.ps1> [--out readout-lrpexit.md]     (exit1: the exit check)
  py -3 -I readout_lrp.py --exit-check3 --run <round of run-lrpexit3.ps1> [--out readout-lrpexit3.md]  (lx3: exit check v3)

EXIT CHECK v3 (lx3), PRE-REGISTERED 2026-12-09, written BEFORE its flight (gen-lrpexit3.ps1 / run-lrpexit3.ps1, row lrp-exit3):
why: the exit check flew twice (20261209-1444 heavy_germany_f4, 20261209-1729 census_f4_germany_f2, FG off, ~60-70 s flights): all
arms "DCS closed normally" ~28 s after the last mark, no evidence, but every dcs.log open (last line "render thread has stopped"),
the control x0 too; x0 is no real control (the lever was engaged earlier in that start). The long-flight arms on census of
2026-12-08/09 all closed. Candidate causes: (a) the research payload loaded / the lever ever engaged, (b) the short shape, (c) FG off.
v3 = three starts, same mission, FG off, short shape (F1 5 s, "settle" 5 s, key, mark, 35 s, "end"), research payload in all:
  n0, n0b  the real controls: key 0 the whole start ("hold" mark), never engaged; x2 key 2 from "engaged" through the close.
  Fly order n0, x2, n0b. Exit facts per arm: exitrule.arm_exit (unchanged; evidence = crash file / dump, WER / Application Error
  event for DCS.exe, the rig's kill, exit hang: the hang line or > EXIT_HANG_S 60 s from the last mark to the rig's close note).
  NO DATA       an arm folder missing, or an arm aborted by the rig.
  INVALID       an arm not flown as designed (never a KILL): FG on, wrong mission, no dcs.log; n0 / n0b: the research payload not
                loaded ("loader: payload source ...\\engine-lrp\\payload\\..." + "payload: started"), "three views: not in this
                build", any engaged line ("lr periphery: ENGAGED", "mode N ENGAGED", "three views: ENGAGED"), any LrPeriphery
                write other than 0, the flown / end engine ini not 0, marks "hold" / "end" missing; x2: the exit1 x2a checks (>= 2
                "mode 2 ENGAGED" status lines, the ENGAGED mode 2 line, no "not engaged (", key 2 at exit, no "off (" before
                "end") and the end engine ini, when present, LrPeriphery 2.
  KILL          exit evidence in x2 (with clean controls; evidence in a control too is printed and stays a KILL, as exitrule:
                evidence in an exit with the lever engaged is a KILL).
  PASS          x2 dcs.log closed, no evidence (controls printed); or x2 open with no evidence while n0 AND n0b also leave
                dcs.log open with no evidence: "open log is the shape/mission baseline, not the lever: exit check PASS (report-only
                open log)" - (a) is ruled out as the cause of the open log, (b) / (c) are not separated by this check.
  NOT RESOLVED  x2 open, no evidence, n0 AND n0b closed with no evidence: "lever-linked open log: NOT RESOLVED -> investigate (no
                KILL without evidence per exitrule)"; x2 open and the controls split (one open, one closed) or a control with
                evidence: the baseline cannot be read, fly again / investigate. The lever verdict is unchanged by NOT RESOLVED.

REVIEW 1 (2026-12-09 evening, an independent review; CHANGED AFTER the 1729 / 1834 reads, each item checked against the code; the
re-reads of 1307 / 1729 / 1834 are in readout-*.rev1.md next to the originals):
  aborted    v1 / v3: an arm whose only rig errors are "DCS crashed during the flight" / "not running at stop" is no longer NO DATA:
             its exit evidence is read (exit_errors; like readout_block3's aborted_status(judges_exit=True)); evidence in the engaged
             arm of such a start is a KILL even when the crash also broke the arm's design checks (they are printed). Other rig
             errors (VRAM gate / guard, watchdog, awake) stay NO DATA.
  PASS       v1 / v3 and the lrp verdict: a PASS / GO-TO-BUILD needs every arm it relies on with the rig's "closed normally" note,
             a readable WER log and a start time (exitrule rev1 "unresolved"); otherwise NOT RESOLVED. Exit hang, exit code, WER,
             lever-from-ini and baseline changes: exitrule.py "REVIEW 1".
  cockpit    every exit arm flown so far (1444, 1729 x2a / x2b, 1834 x2) logged "cockpit kept 0 culled 0": the cockpit half of mode
             2 never ran at a checked exit (1307's B blocks culled ~60k). The read-out says so ("cockpit culling not active at exit:
             the exit check covers the strip volumes only") and a PASS is scoped to the strip volumes. Not faked, not a gate.
  controls   v3 n0 / n0b: live-writes.tsv without an LrPeriphery write, or engine-ini-flown.ini / engine-ini-end.ini missing or
             without the key -> INVALID for that arm (the key 0 is not shown).

REV5 (2026-12-09 night, exitrule REVIEW 4: one crash-classification rule for every reader; not changed after seeing an lrp exit):
  errors     the main lrp verdict splits the rig's errors with exitrule.split_rig_errors(errs, dcs_logs) like readout_block5 (it
             marked any rig error NO DATA (aborted)): crash / mission-load exit / not running at stop / "DCS is gone ..." pass to
             the exit verdict, frozen / awake / VR start failed only with hard evidence; a KILL exit then stands over the read-out
             (its own verdict printed) and over the mission check (the note printed, "not applied"). exit_errors (v1 / v3) is the
             same split (anchored; "DCS exited during the mission load" included; it was an unanchored search of two strings).
  before     exitrule rev8 rule (crashed_before_lever, absent = 0): ONLY a KILL whose run.json error is "DCS exited during the
             mission load", with LrPeriphery off in engine-ini-flown.ini and no live-writes.tsv line for the lever's ini, is
             NO DATA "crashed before the lever was switched" with the evidence printed (main verdict; and an engaged
             exit-check arm whose evidence is such a crash is not a KILL); any other KILL stands.

cap1 (2026-12-09, after the 1159 start: every perf line "capped 30.0 fps = 90/3" in the pilot FG regime, so the frame interval
could not fall and GO-TO-BUILD was unreachable by construction). TWO arms now (gen-lrp.ps1):
  lrp     THE VERDICT, uncapped regime: FG off, DLSS as the pilot has it, the heavy mission (MISSION_HEAVY, --heavy-mission).
          Everything below applies to it, plus the CAP GATE (capcheck.py): more than CAP_SHARE_MAX (50 %) of the A/A perf lines
          capped (module verdict "capped", render thread under 90 % busy) -> INVALID "capped: frame interval cannot move" (and the
          watchdog ABORTs the start with the same text). The frame interval of a capped start can only say NOT RESOLVED / NO-GO.
  lrpfg   REPORT in the pilot FG regime (auto factor, adaptive cadence, DLSS 5) on the ramp (MISSION): A/A + 8 blocks
          "block k off|on" of LrPeriphery 2 vs 0, same engagement rules. Under the FG cap the frame interval cannot move, so the
          read is the HEADROOM, B - A with bounds: render-thread cycles (RT_LABEL), render-thread busy %, DCS GPU busy ms per app
          frame (DCS GPU use x frame interval; there is no DCS GPU frame-time line: perf "ft p50/p95" is the application frame
          time and OFXR's nvidia_gpu_total is the FG synthesis span), ft p95 (missed slots), the 1X / 2X / 3X share of the OFXR
          adaptive-cadence seconds and subs per app frame; the capped share per state. Row lrp-fg: REPORT / INVALID / NO DATA.
The verdict start (arm folder rig\\lrp_lrp_<MMdd-HHmm>_<on|off>): marks "aa 1" "aa 2" (A/A preamble, key 0), "block k off|on" (the
VERDICT segment: on = LrPeriphery 2, world AND cockpit of the right periphery culled to its outer strip), "wblock k off|on"
(REPORT segment: on = LrPeriphery 1, world only), "post 0" / "post 2" (pictures + WPR), "end". Blocks in the order off on on off
on off off on. Per block window (mark + SETTLE s to the next mark):
  frame interval   THE endpoint: mean of 1000 / fps over the "perf:" lines of the block;
  render thread    secondary, RT_LABEL: rt_us/f of the payload's "small exact2" lines = QueryThreadCycleTime of the render
                   thread, INCLUDING its spin in the logic / render barrier: not "own work", not a bound test;
  ft p95           "ft p95" of the perf lines (the application frame time, NOT a GPU time; cap1); DCS GPU busy ms per frame
                   = DCS GPU use x frame interval (capcheck.block_headroom); FG cadence = OFXR presenter submissions per app frame
                   (rb.subs_per_app; none in the FG-off arm: not held against the lever).
Engagement (the engine log, lines "lr periphery: ..."):
  status line every 10 s while the key is non-zero: "lr periphery: mode N ENGAGED|off; strip volumes X, refused Y, cockpit
  kept K culled C; terrain chain patches P (not matched M, kernel ok|FAILED|not built)" (cumulative counters; growth inside a
  window = the sum of the positive steps between consecutive lines, a fall is read as a reset). Judged on the block window
  after the settle, with the window's first line as the base (a 1-line lag at a block edge is tolerated):
    every B block: >= 2 status lines, X grows, the last line says mode <on value> ENGAGED; mode 2: C grows; mode 1: C does not;
    every A block: X (and C) do not grow;
    no "lr periphery: not engaged (" line between a B block's mark and its end;
    "ENGAGED mode 2" (segment block) / "ENGAGED mode 1" (segment wblock) seen at least once;
    no "kernel FAILED" in any status line; terrain chain patches P grow over the segment's B windows (0 growth: the GPU-culled
      forest / buildings were not narrowed, the ceiling is not a ceiling).
  Any of these failing -> INVALID (the lever was inert or partly inert: never a NO-GO). A payload without the research build
  ("three views: not in this build") -> INVALID.
Rules of the verdict segment (block, mode 2 vs 0); every threshold below is a named constant, written before the flight:
  NO DATA       no arm, no marks, fewer than MIN_PAIRS (6) clean ABBA pairs.
  INVALID       the A/A windows differ by more than AA_FT_MS (0.50 ms) frame interval (aa1 2026-12-09: the primary metric only;
                the render-thread A/A drift over AA_RT_MS 0.30 is reported and labels rt_us/f "noisy, not judged"), or
                one of them is dirty (user active, other processes on the GPU, governor, DCS not in front: rb2.dirty); or the
                engagement rules above fail.
  KILL          bad exit (exit1, 2026-12-09, CHANGED AFTER SEEING DATA: see below and exitrule.py): exit evidence (a crash file
                or dump, a WER / Application Error event for DCS.exe in the exit window, DCS killed by the rig, an exit hang), or
                dcs.log not closed with LrPeriphery engaged at exit while the same-mission / same-regime control arms close
                theirs. Any other unclosed dcs.log is reported with its baseline and changes nothing. (Was: any dcs.log not
                ending with "=== Log closed." -> KILL.)
  NOT RESOLVED  A and B foreground not comparable (rb.fg_confound); drops of one cause that differ by DROP_DIFF (2) or more
                between the states (the lever causes them); pair contrast and quad contrast (4 consecutive blocks) disagree in
                sign (drift); or none of GO-TO-BUILD / NO-GO holds (the next step is then the real pairing build, flown against
                the pilot's criterion directly).
  GO-TO-BUILD   mean B - A interval <= LRP_GO_MEAN (-1.25 ms) AND one-sided 95 % upper bound < LRP_GO_UP (-0.75 ms) AND A/A ok
                AND engaged AND clean exit AND FG cadence not lower (subs per app frame B >= A x (1 - CAD_GUARD), 3 %).
                Reason: the pilot's criterion is a frame-interval gain >= PILOT_GAIN (1.0 ms) with the one-sided bound below
                PILOT_UP (-0.5 ms); this ceiling does not include the pairing's own render-thread cost, budgeted at
                PAIR_RT_COST (0.25 ms), so the ceiling must clear the criterion by that margin.
  NO-GO         the two-sided 95 % interval lies entirely above -PILOT_GAIN (lo2 > -1.0 ms): even the ceiling cannot deliver
                1.0 ms, so no pairing can (evidence, not an instrument failure: the engagement rules passed).
  Also printed: ft p95 A / B, DCS GPU busy ms A / B and the GPU headroom: B's DCS GPU busy ms + PAIR_GPU_COST (0.8 ms, the
  pairing's GPU cost upper estimate) against B's frame interval -> whether the GPU would bind after the pairing (cap1: it used
  the ft p95, an application frame time, which is above the mean interval by definition).
The wblock segment (mode 1 vs 0): REPORT only: B - A interval and render thread with bounds, the world-only share (its mean gain /
the mode-2 mean gain), the same engagement rules with "cockpit culled must not grow". Its own row: REPORT / INVALID / NO DATA.
Post: the shots and captures of states 0 and 2 are named for a human look (no image verdict: state 2 is wrong on purpose); the
WPR captures (etw-wpr-*) are named (read by wpr-readout.ps1).
exit1 (2026-12-09, a rule changed AFTER seeing the data of run 20261209-1307): that start passed GO-TO-BUILD on timing (frame
interval -1.440 ms, one-sided upper -1.290) and was read KILL only because dcs.log ends at "render thread has stopped" without
"=== Log closed.". Evidence that the old rule was a false positive there: the key was written back to 0 at the "end" mark
(13:34:13, live-writes.tsv) before the close; the rig noted "DCS closed normally" 27 s later; no crash file in Saved Games\\DCS\\Logs,
no CrashDumps entry, no WER / Application Error event; DcsQvCull.log quiesced cleanly at 13:34:36; and the same open log happens
without the lever (factorial_factorial_1209-0959, same heavy mission, FG off, no lrp key). Baseline over the 38 arm folders of
fg-diag\\runs\\20261208-* / 20261209-*: 21 open, of which 18 are the 2026-12-08 exit hang killed by the rig (evidence) and 1 a VR
start failure; the 2 open logs without evidence are both heavy_germany_f4.miz with FG off (2 of the 3 such arms). The shared rule
is exitrule.py (also readout_block3/5, readout_water, readout_smoke); RUNNER_PLAN.md has the record. Any lrp verdict read under
it is PROVISIONAL until the exit check (--exit-check, gen-lrpexit.ps1) has flown the lever engaged at exit.
Exit 0 when the summary was written.
"""
import argparse, datetime as dt, glob, json, math, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
import capcheck as cc  # noqa: E402
import exitrule as er  # noqa: E402

SETTLE = 6.0
MIN_PAIRS = 6
AA_RT_MS, AA_FT_MS = 0.30, 0.50
DROP_DIFF = 2
CAD_GUARD = 0.03
PILOT_GAIN, PILOT_UP = 1.0, -0.5          # the pilot's criterion for the pairing: gain >= 1.0 ms, one-sided bound < -0.5 ms
PAIR_RT_COST = 0.25                       # ms: the pairing's own render-thread cost, not in this ceiling
LRP_GO_MEAN = -(PILOT_GAIN + PAIR_RT_COST)   # -1.25 ms
LRP_GO_UP = PILOT_UP - PAIR_RT_COST          # -0.75 ms
LRP_NOGO_LO2 = -PILOT_GAIN                   # -1.0 ms
PAIR_GPU_COST = 0.8                       # ms: the pairing's GPU cost, upper estimate (GPU headroom line)
SIGN_EPS = 0.05                           # ms: pair / quad means smaller than this are not a sign disagreement
ITEM, ARM, ARM_FG = 'lrp', 'lrp', 'lrpfg'
MISSION = 'census_f4_germany_f2.miz'      # the FG report arm (lrpfg)
MISSION_HEAVY = 'heavy_germany_f4.miz'    # the verdict arm (lrp), --heavy-mission overrides
MIN_PAIRS_FG = 3                          # lrpfg: 8 blocks = 4 pairs; a REPORT needs 3 clean
SEC_KEY = ('Views', 'LrPeriphery')                      # the lever's engine key (exit1: engaged at exit)
# exitrule rev3: the lever spec of the exit rule (engine ini; LrPeriphery absent = 0, the module default: perf/f9-lr-periphery
# config_load.inc GetPrivateProfileIntW(L"Views", L"LrPeriphery", 0))
LRP_LEVER = {f'{SEC_KEY[0]}.{SEC_KEY[1]}': dict(off='0', on='2', ini='engine', absent='0')}
RT_LABEL = 'render-thread cycles incl. barrier spin'     # block 5's wording (readout_block5.RT_LABEL)

AA_RX = r'^aa (?P<w>\d)$'
BLOCK_RX = r'^block \d+ (?P<w>on|off)$'
WBLOCK_RX = r'^wblock \d+ (?P<w>on|off)$'
STATUS_RX = re.compile(r'lr periphery: mode (\d+) (ENGAGED|off); strip volumes (\d+), refused (\d+), cockpit kept (\d+) culled (\d+); '
                       r'terrain chain patches (\d+) \(not matched (\d+), kernel ([^)]*)\)')
ENGAGED_RX = re.compile(r'lr periphery: ENGAGED mode (\d+)')
MODECHG_RX = re.compile(r'lr periphery: mode (\d+) \(')
OFF_RX = re.compile(r'lr periphery: off \(')
NOTENG_RX = re.compile(r'lr periphery: not engaged \(([^)]*)\)?')
NOTBUILD = 'three views: not in this build'
MISSION_RX = re.compile(r'Dispatcher \(Main\): loadMission (.+)$')
DCS_LOGS = os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs')
EXIT_GRACE_S = 180
T95 = {1: 6.314, 2: 2.920, 3: 2.353, 4: 2.132, 5: 2.015, 6: 1.943, 7: 1.895, 8: 1.860, 9: 1.833, 10: 1.812, 11: 1.796, 12: 1.782, 13: 1.771,
       14: 1.761, 15: 1.753, 16: 1.746, 17: 1.740, 18: 1.734, 19: 1.729, 20: 1.725, 22: 1.717, 24: 1.711, 30: 1.697}


def t95(df):
    if df < 1:
        return float('inf')
    return T95.get(df) or T95[max(k for k in T95 if k <= df)]


def f3(v, p=3, sign=True):
    return rb2.f3(v, p, sign)


def bounds(d):
    """One-sided 95 % (mean, lower, upper), two-sided 95 % (lo2, up2), n, sd of paired differences; None below 2."""
    d = [x for x in d if x is not None]
    n = len(d)
    if n < 2:
        return None
    m, sd = statistics.fmean(d), statistics.stdev(d)
    h1 = t95(n - 1) * sd / math.sqrt(n)
    h2 = rb2.t975(n - 1) * sd / math.sqrt(n)     # rev2: the shared t quantile (exact to 30 df, then linear in 1/df)
    return dict(mean=m, lo=m - h1, up=m + h1, lo2=m - h2, up2=m + h2, n=n, sd=sd)


def btxt(b):
    return (f'{b["mean"]:+.3f} ms, one-sided 95 % {b["lo"]:+.3f}..{b["up"]:+.3f}, two-sided {b["lo2"]:+.3f}..{b["up2"]:+.3f}, {b["n"]} pairs, pair sd {b["sd"]:.3f}'
            if b else 'fewer than 2 pairs')


def mean_or_none(v):
    v = [x for x in v if x is not None]
    return statistics.fmean(v) if v else None


# ---------------------------------------------------------------------------------------------------- per block
def block_stats(arm, tl, ev, s, e, mark):
    p = rb2.perf_in(tl, s, e)
    rt, fr = rb2.rt_in(tl, s, e)
    ft = statistics.fmean(1000.0 / x['fps'] for x in p if x['fps'] > 0) if any(x['fps'] > 0 for x in p) else None
    fps = statistics.fmean(x['fps'] for x in p) if p else None
    dcs = [x['dcs'] for x in p if x['dcs'] is not None]
    cad = rb.subs_per_app(ev, [(s, e)]) if ev else None
    h = cc.block_headroom(tl, s, e)
    return dict(ft=ft, fps=fps, rt=rt, frames=fr, gpu=(statistics.fmean(dcs) if dcs else None), p95=(statistics.fmean(x['p95'] for x in p) if p else None),
                cad=cad, dirty=rb2.dirty(tl, s, e, arm, mark), s=s, e=e, mark=mark, n=len(p),
                busy=h['busy'], gbusy=h['gbusy'], capped=h['capped'])


def cause(why):
    return re.sub(r'\d+', 'N', why.split(' at ')[0].split('(')[0]).strip()[:40]


def ab_series(blocks):
    """(pairs [(a, b)] in order of appearance, quads [(A, B)] of 4 consecutive blocks with 2 A + 2 B, all clean)."""
    pairs = [(a[1], b[1]) for a, b in rb2.ab_pairs(blocks, 'off', 'on')]
    quads = []
    for i in range(0, len(blocks) - 3, 4):
        q = blocks[i:i + 4]
        A = [x[1] for x in q if x[0] == 'off']; B = [x[1] for x in q if x[0] == 'on']
        if len(A) == 2 and len(B) == 2 and not any(x['dirty'] for x in A + B):
            quads.append((A, B))
    return pairs, quads


def diffs(pairs, key):
    return [b[key] - a[key] for a, b in pairs if a[key] is not None and b[key] is not None]


def quad_diffs(quads, key):
    out = []
    for A, B in quads:
        a = [x[key] for x in A if x[key] is not None]; b = [x[key] for x in B if x[key] is not None]
        if len(a) == 2 and len(b) == 2:
            out.append(statistics.fmean(b) - statistics.fmean(a))
    return out


# ---------------------------------------------------------------------------------------------------- engagement
def status_lines(tl):
    out = []
    for t, l in tl:
        m = STATUS_RX.search(l)
        if m:
            out.append(dict(t=t, mode=int(m.group(1)), eng=(m.group(2) == 'ENGAGED'), X=int(m.group(3)), Y=int(m.group(4)), K=int(m.group(5)),
                            C=int(m.group(6)), P=int(m.group(7)), M=int(m.group(8)), kernel=m.group(9).strip()))
    return out


def growth(seq, key):
    """Sum of the positive steps of a cumulative counter over consecutive lines (a fall = a reset: the new value counts)."""
    g = 0
    for a, b in zip(seq, seq[1:]):
        d = b[key] - a[key]
        g += d if d >= 0 else b[key]
    return g


def engagement(tl, st, windows, on_mode, seg, writes=()):
    """windows: [(word, start, end, mark)] of one segment. -> (problems [], table rows [], totals {X, C, P}).
    audit1: each block is judged over [start, rb.state_end] (the next block's key is written just before its mark)."""
    probs, rows = [], ['| block | state | status lines | strip volumes + | cockpit culled + | chain patches + | last line |', '|---|---|---|---|---|---|---|']
    tot = dict(X=0, C=0, P=0)
    noteng = [(t, l) for t, l in tl if NOTENG_RX.search(l)]
    for i, (w, s, e0, mark) in enumerate(windows, 1):
        e = rb.state_end(s, e0, writes)
        ln = [x for x in st if s <= x['t'] <= e]
        gx, gc, gp = growth(ln, 'X'), growth(ln, 'C'), growth(ln, 'P')
        last = ln[-1] if ln else None
        lt = f'mode {last["mode"]} {"ENGAGED" if last["eng"] else "off"}' if last else '-'
        rows.append(f'| {seg} {i} | {w} | {len(ln)} | {gx} | {gc} | {gp} | {lt} |')
        if w == 'on':
            tot['X'] += gx; tot['C'] += gc; tot['P'] += gp
            if len(ln) < 2:
                probs.append(f'{seg} {i} on: {len(ln)} status line(s) in the window (>= 2 needed: the key was not on, or the engine did not re-read its ini)')
                continue
            if gx <= 0:
                probs.append(f'{seg} {i} on: strip volumes did not grow')
            if not (last['eng'] and last['mode'] == on_mode):
                probs.append(f'{seg} {i} on: the last status line says {lt}, not mode {on_mode} ENGAGED')
            if on_mode == 2 and gc <= 0:
                probs.append(f'{seg} {i} on (mode 2): cockpit culled did not grow')
            if on_mode == 1 and gc > 0:
                probs.append(f'{seg} {i} on (mode 1): cockpit culled grew by {gc} (mode 1 keeps the cockpit)')
            ne = [l for t, l in noteng if mark <= t <= e]
            if ne:
                m = NOTENG_RX.search(ne[0])
                probs.append(f'{seg} {i} on: "not engaged ({m.group(1)[:100]})"')
        else:
            if gx > 0 or gc > 0:
                probs.append(f'{seg} {i} off: strip volumes +{gx}, cockpit culled +{gc} in an A block (the key did not switch off)')
    return probs, rows, tot


def global_engagement(tl, st, on_mode):
    probs = []
    eng = [int(m.group(1)) for _, l in tl for m in [ENGAGED_RX.search(l)] if m]
    chg = [int(m.group(1)) for _, l in tl for m in [MODECHG_RX.search(l)] if m]
    if on_mode not in eng:
        probs.append(f'no "lr periphery: ENGAGED mode {on_mode}" line' + (f' (a "mode {on_mode} (" change line was seen)' if on_mode in chg else ''))
    bad = [x for x in st if 'FAILED' in x['kernel']]
    if bad:
        probs.append(f'kernel FAILED in {len(bad)} status line(s) (first {bad[0]["t"]:%H:%M:%S})')
    return probs


# ---------------------------------------------------------------------------------------------------- one segment
def segment(arm, tl, ev, rx):
    mk = rb.marks(arm)
    win = [(w, s, e, m) for _, w, s, e, m in rb.block_windows(mk, rx, SETTLE)]
    blocks = [(w, block_stats(arm, tl, ev, s, e, m)) for w, s, e, m in win]
    pairs_all, quads = ab_series(blocks)
    clean = [(a, b) for a, b in pairs_all if not a['dirty'] and not b['dirty']]
    drop = {'off': {}, 'on': {}}
    for w, x in blocks:
        for why in x['dirty']:
            drop[w][cause(why)] = drop[w].get(cause(why), 0) + 1
    skew = [k for k in set(drop['off']) | set(drop['on']) if abs(drop['off'].get(k, 0) - drop['on'].get(k, 0)) >= DROP_DIFF]
    bf, br = bounds(diffs(clean, 'ft')), bounds(diffs(clean, 'rt'))
    qf, qr = bounds(quad_diffs(quads, 'ft')), bounds(quad_diffs(quads, 'rt'))
    qfm = mean_or_none(quad_diffs(quads, 'ft'))
    agree = qfm is None or bf is None or (bf['mean'] > 0) == (qfm > 0) or abs(bf['mean']) < SIGN_EPS or abs(qfm) < SIGN_EPS
    A = [a for a, _ in clean]; B = [b for _, b in clean]
    return dict(win=win, blocks=blocks, pairs_all=pairs_all, clean=clean, quads=quads, drop=drop, skew=skew, bf=bf, br=br, qf=qf, qr=qr, qfm=qfm,
                qrm=mean_or_none(quad_diffs(quads, 'rt')), agree=agree, A=A, B=B)


def seg_notes(g, label):
    n = [f'{label}: {len(g["clean"])} clean pairs of {len(g["pairs_all"])}; dropped blocks per cause: off {g["drop"]["off"] or "none"}, on {g["drop"]["on"] or "none"}',
         f'{label}: B - A frame interval: ' + btxt(g['bf']),
         f'{label}: B - A {RT_LABEL} (secondary): ' + btxt(g['br']),
         f'{label}: quad contrast (4 consecutive blocks, drift-free): frame interval ' + (f'{g["qfm"]:+.3f} ms ({len(g["quads"])} quads)' if g['qfm'] is not None else 'n/a')
         + ', render thread ' + (f'{g["qrm"]:+.3f} ms' if g['qrm'] is not None else 'n/a')]
    return n


# ---------------------------------------------------------------------------------------------------- exit, mission (copied)
def arm_end(arm):
    mk = rb.marks(arm)
    p = os.path.join(arm, 'dcs.log')
    t = [mk[-1][0]] if mk else []
    if os.path.exists(p):
        t.append(dt.datetime.fromtimestamp(os.path.getmtime(p)))
    return max(t) if t else None


def exit_state(c, arm):
    """exit1 (2026-12-09): the shared exit rule (exitrule.judge) on the lrp key: KILL only on evidence (crash file / dump / WER
    event, the rig's kill, an exit hang) or on an open dcs.log with LrPeriphery engaged at exit while the same-mission /
    same-regime control arms close theirs; any other open log is reported with its baseline, no verdict change."""
    return er.judge(arm, c.rig, c.a.dcs_logs, run=c.a.run, off=LRP_LEVER)


def exit_notes(c, arm):
    """-> (kill reasons, report notes, unresolved reasons). rev1: unresolved = no evidence, but its absence is not shown (no
    "closed normally" note, WER not readable, no start time): a GO-TO-BUILD then reads NOT RESOLVED."""
    j = exit_state(c, arm)
    if j['verdict'] == 'kill' and j.get('before', (False,))[0]:     # rev5: the crash came before the lever was switched on
        c.exit_before = j['before'][1]
        return [], j['notes'], []
    return j['kill'], j['notes'], j.get('unresolved', [])


def mission_check(arm, mis):
    p = os.path.join(arm, 'dcs.log')
    if not os.path.exists(p):
        return f'{os.path.basename(arm)}: no dcs.log'
    flown = next((m.group(1).strip() for l in rb.lines(p) for m in [MISSION_RX.search(l)] if m), '')
    if not flown:
        return f'{os.path.basename(arm)}: no "loadMission" line in dcs.log'
    if mis and os.path.basename(flown.replace('\\', '/')).lower() != mis.lower():
        return f'{os.path.basename(arm)} flew {os.path.basename(flown)}, not {mis}'
    return ''


def post_files(arm):
    shots = sorted(glob.glob(os.path.join(arm, 'lrp_post_*.png')))
    caps = sorted(glob.glob(os.path.join(arm, 'tap', 'cap*_lrp_post_*')))
    wpr = sorted(glob.glob(os.path.join(arm, 'etw-wpr-*')))
    return shots, caps, wpr


# ---------------------------------------------------------------------------------------------------- the item
def read_item(c):
    """-> (status, world status, notes, world notes, arms)."""
    arms = c.newest(ITEM, ARM)
    if not arms:
        return 'NO DATA', 'NO DATA', ['no arm folder (rig\\lrp_lrp_<MMdd-HHmm>_<on|off>)'], [], []
    arm = arms[0]
    notes, wn = [], []
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    nb = [l for _, l in tl if NOTBUILD in l]
    if nb:
        return 'INVALID', 'INVALID', [f'the payload is not the research build: "{nb[0].strip()[-120:]}" ([Views] LrPeriphery ignored): fly the DCSQV_DEV_RESEARCH payload (run-lrp.ps1 -Payload)'], [], arms
    ev = rb.present_events(arm)
    mk = rb.marks(arm)
    aa = [(w, block_stats(arm, tl, ev, s, e, m)) for _, w, s, e, m in rb.block_windows(mk, AA_RX, SETTLE)]
    if len(aa) < 2 or not any(re.match(BLOCK_RX, l) for _, l in mk):
        return 'NO DATA', 'NO DATA', ['no "aa k" / "block k on|off" marks in marks.tsv'], [], arms
    # ---- A/A preamble
    a1, a2 = aa[0][1], aa[1][1]
    if a1['dirty'] or a2['dirty'] or a1['ft'] is None or a2['ft'] is None:
        return 'INVALID', 'INVALID', ['A/A preamble unusable: ' + '; '.join(a1['dirty'] + a2['dirty'] or ['no perf lines'])], [], arms
    d_ft = a2['ft'] - a1['ft']; d_rt = (a2['rt'] - a1['rt']) if a1['rt'] is not None and a2['rt'] is not None else 0.0
    notes.append(f'A/A preamble (90 s, key 0): frame interval {a1["ft"]:.3f} vs {a2["ft"]:.3f} ms ({d_ft:+.3f}), render thread {f3(a1["rt"], 3, False)} vs {f3(a2["rt"], 3, False)} ms ({d_rt:+.3f}); limits {AA_FT_MS} / {AA_RT_MS}')
    if abs(d_ft) > AA_FT_MS:
        return 'INVALID', 'INVALID', notes + [f'the A/A windows differ on the frame interval ({d_ft:+.3f} ms > {AA_FT_MS}): the start drifted before any switch, nothing is judged'], [], arms
    if abs(d_rt) > AA_RT_MS:
        notes.append(f'{RT_LABEL} (secondary) NOISY, not judged: A/A drift {d_rt:+.3f} ms > {AA_RT_MS} (aa1: validity on the frame interval only)')
    cap_p, cap_i = cc.cap_check(arm, tl, AA_RX, SETTLE)
    notes.append(cap_i)
    if cap_p:
        return 'INVALID', 'INVALID', notes + [cap_p + ' (cap1: the verdict arm must fly uncapped: FG off)'], [], arms
    st = status_lines(tl)
    notes.append(f'lr periphery lines: {len(st)} status, ENGAGED {sum(1 for _, l in tl if ENGAGED_RX.search(l))}, off {sum(1 for _, l in tl if OFF_RX.search(l))}, '
                 f'not engaged {sum(1 for _, l in tl if NOTENG_RX.search(l))}; kernel states seen: {sorted({x["kernel"] for x in st}) or "none"}')
    bad_exit, exit_rep, exit_unres = exit_notes(c, arm)
    c.exit_kill = bool(bad_exit)                # rev5: main() reads it (crash errors, mission override)
    notes += exit_rep
    # ---- the world-only segment (REPORT), read first so the main verdict can name its share
    wseg = segment(arm, tl, ev, WBLOCK_RX)
    main = segment(arm, tl, ev, BLOCK_RX)
    if wseg['win']:
        wp, wrows, wtot = engagement(tl, st, wseg['win'], 1, 'wblock', rb.live_writes(arm))
        wp = global_engagement(tl, st, 1) + wp
        wn += wrows
        if wp:
            wst = 'INVALID'
            wn += ['world-only segment not engaged: ' + '; '.join(wp[:8])]
        elif len(wseg['clean']) < 2:
            wst = 'NO DATA'
            wn += [f'{len(wseg["clean"])} clean pairs: under 2']
        else:
            wst = 'REPORT'
            wn += seg_notes(wseg, 'world only (mode 1)')
            if main['bf'] and abs(main['bf']['mean']) > 1e-9:
                share = wseg['bf']['mean'] / main['bf']['mean']
                wn.append(f'world-only share: {100 * share:.0f} % of the mode-2 gain ({wseg["bf"]["mean"]:+.3f} / {main["bf"]["mean"]:+.3f} ms); the cockpit part is the rest')
            if not wseg['agree']:
                wn.append('the pair and quad contrasts disagree in sign: drift inside the segment (no number)')
                wst = 'REPORT (pairs and quads disagree)'
    else:
        wst = 'NO DATA'; wn.append('no "wblock k on|off" marks')
    # ---- the verdict segment: engagement
    probs, rows, tot = engagement(tl, st, main['win'], 2, 'block', rb.live_writes(arm))
    probs = global_engagement(tl, st, 2) + probs
    notes += rows
    notes.append(f'segment totals over the B windows: strip volumes +{tot["X"]}, cockpit culled +{tot["C"]}, terrain chain patches +{tot["P"]}')
    if tot['P'] <= 0 and not any('status line' in p for p in probs):
        probs.append('terrain chain patches did not grow in the B windows: the GPU-culled forest / buildings were not narrowed (the ceiling is not a ceiling)')
    if probs:
        return 'INVALID', wst, notes + ['the lever was inert or partly inert (never a NO-GO): ' + '; '.join(probs[:10])], wn, arms
    # ---- pairs
    notes += seg_notes(main, 'mode 2')
    need = MIN_PAIRS
    if bad_exit:
        return 'KILL', wst, notes + ['bad exit (exit1 rule): ' + '; '.join(bad_exit)], wn, arms
    if len(main['clean']) < need:
        return 'NO DATA', wst, notes + [f'{len(main["clean"])} clean pairs: under the minimum {need}'], wn, arms
    bf = main['bf']; A, B = main['A'], main['B']
    fa = mean_or_none(x['fps'] for x in A); fb = mean_or_none(x['fps'] for x in B)
    pa = mean_or_none(x['p95'] for x in A); pb = mean_or_none(x['p95'] for x in B)
    ia = mean_or_none(x['ft'] for x in A); ib = mean_or_none(x['ft'] for x in B)
    ga = mean_or_none(x['gbusy'] for x in A); gb = mean_or_none(x['gbusy'] for x in B)
    notes.append(f'fps A {f3(fa, 2, False)}, B {f3(fb, 2, False)}; frame interval A {f3(ia, 3, False)} ms, B {f3(ib, 3, False)} ms; ft p95 (application frame time) A {f3(pa, 2, False)} ms, B {f3(pb, 2, False)} ms; '
                 f'DCS GPU busy per frame (GPU use x interval) A {f3(ga, 2, False)} ms, B {f3(gb, 2, False)} ms')
    if gb is not None and ib is not None:
        after = gb + PAIR_GPU_COST
        notes.append(f'GPU headroom: B DCS GPU busy {gb:.2f} + {PAIR_GPU_COST} ms (the pairing\'s GPU cost, upper estimate) = {after:.2f} ms against B\'s frame interval {ib:.2f} ms: '
                     + ('the GPU WOULD BIND after the pairing (the gain would be capped by the GPU)' if after >= ib else f'the GPU would not bind ({ib - after:.2f} ms to spare)'))
    ca = [x['cad'] for x in A if x['cad']]; cb = [x['cad'] for x in B if x['cad']]
    cad_ratio = (statistics.fmean(cb) / statistics.fmean(ca)) if ca and cb else None
    cad_ok = cad_ratio is None or cad_ratio >= 1.0 - CAD_GUARD
    notes.append(f'FG cadence (subs per app frame) B / A: {f3(cad_ratio, 3, False)}' + (' (no OFXR flight log: not measured, not held against the lever)' if cad_ratio is None else ''))
    fga, fgb = rb.foreground(arm, [(x['s'], x['e']) for x in A]), rb.foreground(arm, [(x['s'], x['e']) for x in B])
    notes.append(f'A blocks: {rb.fg_text(fga)}; B blocks: {rb.fg_text(fgb)}')
    conf = rb.fg_confound(fga, fgb)
    if conf:
        return 'NOT RESOLVED', wst, notes + [f'A and B blocks not comparable (foreground differs: {conf})'], wn, arms
    if main['skew']:
        return 'NOT RESOLVED', wst, notes + [f'drops of "{", ".join(main["skew"])}" differ by {DROP_DIFF} or more between the states: the lever causes them'], wn, arms
    if not bf:
        return 'NO DATA', wst, notes + ['no frame interval data'], wn, arms
    if not main['agree']:
        return 'NOT RESOLVED', wst, notes + [f'the pair ({bf["mean"]:+.3f} ms) and quad ({f3(main["qfm"])} ms) contrasts disagree in sign: drift inside the start, no verdict'], wn, arms
    why_go = (f'the pilot\'s criterion is a frame-interval gain >= {PILOT_GAIN} ms with the one-sided bound < {PILOT_UP} ms; the ceiling does not include the pairing\'s '
              f'own render-thread cost ({PAIR_RT_COST} ms), so it must clear the criterion by that margin: mean <= {LRP_GO_MEAN} ms and bound < {LRP_GO_UP} ms')
    notes.append('criterion: ' + why_go)
    if bf['mean'] <= LRP_GO_MEAN and bf['up'] < LRP_GO_UP and cad_ok and exit_unres:
        return 'NOT RESOLVED', wst, notes + [f'the timing clears the criterion (mean {bf["mean"]:+.3f} <= {LRP_GO_MEAN}, upper bound {bf["up"]:+.3f} < {LRP_GO_UP}) but the clean exit '
                                             f'is not shown: {"; ".join(exit_unres)} (exitrule rev1: GO-TO-BUILD needs a normal close note and a readable WER log)'], wn, arms
    if bf['mean'] <= LRP_GO_MEAN and bf['up'] < LRP_GO_UP and cad_ok:
        return 'GO-TO-BUILD', wst, notes + [f'the ceiling clears the criterion: mean {bf["mean"]:+.3f} <= {LRP_GO_MEAN}, upper bound {bf["up"]:+.3f} < {LRP_GO_UP}, A/A ok, engaged in every B block, no exit evidence (exit1 rule), FG cadence not lower: build the real pairing'], wn, arms
    if bf['lo2'] > LRP_NOGO_LO2:
        return 'NO-GO', wst, notes + [f'the two-sided 95 % interval {bf["lo2"]:+.3f}..{bf["up2"]:+.3f} ms lies entirely above {LRP_NOGO_LO2}: even the ceiling (engaged in every B block) cannot deliver {PILOT_GAIN} ms, so no pairing can'], wn, arms
    why = []
    if not (bf['mean'] <= LRP_GO_MEAN and bf['up'] < LRP_GO_UP):
        why.append(f'GO-TO-BUILD not shown (mean {bf["mean"]:+.3f}, upper bound {bf["up"]:+.3f}; needs <= {LRP_GO_MEAN} and < {LRP_GO_UP})')
    if not cad_ok:
        why.append(f'FG cadence lower in B ({cad_ratio:.3f} < {1 - CAD_GUARD:.2f})')
    return 'NOT RESOLVED', wst, notes + ['; '.join(why) + '; NO-GO not shown either (the interval reaches below -1.0 ms): the next step is the real pairing build, flown against the pilot\'s criterion directly'], wn, arms


def hx(pairs, key):
    """Bounds of B - A of one headroom key over the clean pairs (None below 2)."""
    return bounds(diffs(pairs, key))


def read_fg(c):
    """The FG report arm (lrpfg, cap1): -> (status REPORT / INVALID / NO DATA, notes, arms). Headroom only: under the FG cap
    the frame interval is the cadence and judges nothing."""
    arms = c.newest(ITEM, ARM_FG)
    if not arms:
        return 'NO DATA', ['no arm folder (rig\\lrp_lrpfg_<MMdd-HHmm>_<on|off>)'], []
    arm = arms[0]
    notes = []
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    nb = [l for _, l in tl if NOTBUILD in l]
    if nb:
        return 'INVALID', ['the payload is not the research build ([Views] LrPeriphery ignored)'], arms
    ev = rb.present_events(arm)
    mk = rb.marks(arm)
    aa = [(w, block_stats(arm, tl, ev, s, e, m)) for _, w, s, e, m in rb.block_windows(mk, AA_RX, SETTLE)]
    if len(aa) < 2 or not any(re.match(BLOCK_RX, l) for _, l in mk):
        return 'NO DATA', ['no "aa k" / "block k on|off" marks in marks.tsv'], arms
    a1, a2 = aa[0][1], aa[1][1]
    if a1['dirty'] or a2['dirty']:
        return 'INVALID', ['A/A preamble unusable: ' + '; '.join(a1['dirty'] + a2['dirty'])], arms
    d_rt = (a2['rt'] - a1['rt']) if a1['rt'] is not None and a2['rt'] is not None else None
    d_ft = (a2['ft'] - a1['ft']) if a1['ft'] is not None and a2['ft'] is not None else None
    _, cap_i = cc.cap_check(arm, tl, AA_RX, SETTLE)
    notes.append(f'A/A (90 s, key 0): frame interval {f3(d_ft)} ms, {RT_LABEL} {f3(d_rt)} ms (REPORT arm: the A/A labels the headroom numbers, it invalidates nothing); {cap_i} '
                 '(expected here: the FG regime paces the app at refresh / N)')
    st = status_lines(tl)
    seg = segment(arm, tl, ev, BLOCK_RX)
    probs, rows, tot = engagement(tl, st, seg['win'], 2, 'block', rb.live_writes(arm))
    probs = global_engagement(tl, st, 2) + probs
    notes += rows
    if tot['P'] <= 0 and not any('status line' in p for p in probs):
        probs.append('terrain chain patches did not grow in the B windows')
    if probs:
        return 'INVALID', notes + ['the lever was inert or partly inert: ' + '; '.join(probs[:8])], arms
    clean = seg['clean']
    if len(clean) < MIN_PAIRS_FG:
        return 'NO DATA', notes + [f'{len(clean)} clean pairs: under {MIN_PAIRS_FG}'], arms
    A = [a for a, _ in clean]; B = [b for _, b in clean]
    tab = ['| metric (pilot FG regime, mode 2 vs 0) | A | B | B - A (one-sided / two-sided 95 %) |', '|---|---|---|---|']
    for key, name in (('rt', f'{RT_LABEL} (ms/frame)'), ('busy', 'render-thread busy (%)'), ('gbusy', 'DCS GPU busy per app frame (ms, GPU use x interval)'),
                      ('gpu', 'DCS GPU use (%)'), ('p95', 'ft p95 (ms, missed slots)'), ('cad', 'subs per app frame'), ('capped', 'capped share of perf lines'),
                      ('ft', 'frame interval (ms, the cadence: judges nothing)')):
        b = hx(clean, key)
        tab.append(f'| {name} | {f3(mean_or_none(x[key] for x in A), 3, False)} | {f3(mean_or_none(x[key] for x in B), 3, False)} | '
                   + (f'{b["mean"]:+.3f} ({b["lo"]:+.3f}..{b["up"]:+.3f} / {b["lo2"]:+.3f}..{b["up2"]:+.3f}), {b["n"]} pairs' if b else 'fewer than 2 pairs') + ' |')
    notes += tab
    secs = rb.cadence_seconds(arm)
    ca, cb = cc.cadence_share(arm, [(x['s'], x['e']) for x in A], secs), cc.cadence_share(arm, [(x['s'], x['e']) for x in B], secs)
    fmt = lambda c_: (f'1X {100 * c_["1X"]:.0f} %, 2X {100 * c_["2X"]:.0f} %, 3X {100 * c_["3X"]:.0f} % ({c_["n"]} s)' if c_ else 'no OFXR cadence records')
    notes.append(f'adaptive cadence share: A {fmt(ca)}; B {fmt(cb)}' + (f'; 3X share B - A {100 * (cb["3X"] - ca["3X"]):+.0f} points (a lower 3X share is a real frame-interval gain under adaptive FG)' if ca and cb else ''))
    br = hx(clean, 'rt'); bg = hx(clean, 'gbusy')
    if br and bg:
        notes.append(f'headroom summary: render thread {br["mean"]:+.3f} ms (upper bound {br["up"]:+.3f}), DCS GPU busy {bg["mean"]:+.3f} ms (upper bound {bg["up"]:+.3f}): '
                     + ('both lower: headroom the cadence can turn into 2X time' if br['up'] < 0 and bg['up'] < 0 else 'not both lower with 95 % confidence'))
    if not seg['agree']:
        notes.append('the pair and quad contrasts of the frame interval disagree in sign (drift)')
    return 'REPORT', notes, arms


def early_check(argv):
    """--early (r9c): OK / ABORT from the start so far (early.py; the watchdog runs after the A/A and the first ABBA).
      common      FLY reached, measurement marks, perf lines fresh, fps median >= 16 since the first mark.
      build       no "three views: not in this build" line (the research payload is flown).
      A/A         both A/A windows closed: frame interval within AA_FT_MS (as the final read; aa1 2026-12-09: the render-thread
                  drift is only reported in the info line, never an ABORT).
      engagement  over the closed block windows (>= 25 s after the settle), the final read's rules: B blocks >= 2 status lines,
                  strip volumes and cockpit culled grow, the last line "mode 2 ENGAGED", no "not engaged"; A blocks no growth;
                  once a B block closed: an "ENGAGED mode 2" line, no FAILED kernel, terrain chain patches grew.
      cap (cap1)  verdict arm (--arm-name lrp or none): more than 50 % of the A/A perf lines capped (capcheck.cap_check) ->
                  ABORT "capped: frame interval cannot move". The FG report arm (--arm-name lrpfg) is capped by design: the cap
                  share is only reported there, and its A/A is not a gate (REPORT arm)."""
    import early
    a = early.args(argv)
    fg_arm = (a.arm_name or '').lower() == ARM_FG
    probs, info = early.common(a.arm, a.min_fps)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    nb = [l for _, l in tl if NOTBUILD in l]
    if nb:
        probs.append('the payload is not the research build ("three views: not in this build"): [Views] LrPeriphery is ignored')
        return early.finish(probs, info)
    cap_p, cap_i = cc.cap_check(a.arm, tl, AA_RX, SETTLE)
    info.append(cap_i + (' (FG report arm: capped by design, no abort)' if fg_arm else ''))
    if cap_p and not fg_arm:
        probs.append(cap_p)
    ev = rb.present_events(a.arm)
    aa = [(w, block_stats(a.arm, tl, ev, s, e, m)) for w, s, e, m in early.blocks_so_far(a.arm, AA_RX, SETTLE)]
    if fg_arm:
        aa = []      # REPORT arm: no A/A gate
    if len(aa) >= 2 and aa[0][1]['ft'] is not None and aa[1][1]['ft'] is not None:
        a1, a2 = aa[0][1], aa[1][1]
        d_ft = a2['ft'] - a1['ft']; d_rt = (a2['rt'] - a1['rt']) if a1['rt'] is not None and a2['rt'] is not None else 0.0
        info.append(f'A/A {d_ft:+.3f} ms frame interval, {d_rt:+.3f} ms render thread')
        if abs(d_ft) > AA_FT_MS:
            probs.append(f'the A/A frame interval differs ({d_ft:+.3f} ms, limit {AA_FT_MS}): the start drifted, the final read is INVALID')
        elif abs(d_rt) > AA_RT_MS:
            info.append(f'render-thread A/A drift {d_rt:+.3f} ms > {AA_RT_MS}: secondary noisy, not judged (no abort)')
    win = early.blocks_so_far(a.arm, BLOCK_RX, SETTLE, 25.0)
    if win:
        st = status_lines(tl)
        p, _, tot = engagement(tl, st, win, 2, 'block', rb.live_writes(a.arm))
        if any(w == 'on' for w, _, _, _ in win):
            p = global_engagement(tl, st, 2) + p
            if tot['P'] <= 0 and not any('status line' in x for x in p):
                p.append('terrain chain patches did not grow in the B windows')
        if p:
            probs.append('lever inert or partly inert: ' + '; '.join(p[:4]))
        else:
            info.append(f'{len(win)} block(s) closed, engaged in every B (strip +{tot["X"]}, cockpit culled +{tot["C"]}, patches +{tot["P"]})')
    return early.finish(probs, info)


# ---------------------------------------------------------------------------------------------------- exit check (exit1)
# --exit-check (exit1, 2026-12-09; rules written BEFORE the flight): the lrpexit scenario (gen-lrpexit.ps1, run-lrpexit.ps1):
# three DCS starts on the heavy mission, FG off, research payload, each its own close:
#   x2a, x2b  LrPeriphery 2 from the "engaged" mark to the close (marks "settle", "engaged", "end"): the lever ENGAGED at exit;
#   x0        the control: LrPeriphery 2 from "engaged" for the same time, then 0 at "released", then "end": the same history,
#             the lever OFF at exit. Fly order x2a, x0, x2b (the control between the two engaged exits).
# Per arm: INVALID when the arm did not do what it was meant to (rig abort, wrong mission, FG on, the research build missing,
#   fewer than XC_MIN_STATUS "mode 2 ENGAGED" status lines in [engaged + SETTLE, end], no "lr periphery: ENGAGED mode 2" line,
#   a "not engaged (" line; x2: the key not 2 at exit by live-writes.tsv or a "lr periphery: off (" line after "engaged";
#   x0: the key not 0 at exit, or no "lr periphery: off (" line after "released").
# The exit facts are exitrule.arm_exit's (evidence: crash file / dump, WER / Application Error event for DCS.exe, killed, exit
# hang; dcs.log closed or not). Verdict (row lrp-exit):
#   KILL          exit evidence in an engaged arm (x2a or x2b); or both engaged arms with dcs.log open while the control x0 closed
#                 its log with no evidence (the open log follows the lever).
#   PASS          both engaged arms: dcs.log closed and no evidence (the lever engaged at exit closes DCS cleanly). The control's
#                 state is printed; an open control log does not undo a PASS.
#                 Exit evidence in the control only is printed with the PASS (DCS / payload at exit, not the lever).
#   NOT RESOLVED  anything else: an engaged arm open with exit evidence in the control (not the lever); an engaged arm open while the
#                 control is open too (the mission's own baseline: the lever cannot be separated); one engaged arm open, the
#                 other closed. Next step: fly the exit check again (XC_ARMS order), do not change the lever verdict.
#   NO DATA       an arm missing or aborted.
XC_SCEN = 'lrpexit'
XC_ARMS = ('x2a', 'x0', 'x2b')
XC_ENGAGED = ('x2a', 'x2b')
XC_MIN_STATUS = 2
EXIT_ERR_RX = er.CRASH_ERR_RX      # rev5: exitrule's anchored rule (was: an unanchored search of two strings)
COCKPIT_OFF_NOTE = 'cockpit culling not active at exit: the exit check covers the strip volumes only'   # review 1 item 7
COCKPIT_SCOPE = (' Scope: the strip-volume (world) half of mode 2 only; the cockpit half was not active at the checked exit, so an exit '
                 'with cockpit culling engaged is not covered by this check.')


def xc_arm(c, arm, name, heavy, engaged=None):
    """-> (problems, notes, exit facts) of one exit-check arm. engaged: the arm's role (None = by name: XC_ENGAGED engaged,
    else the released control x0); lx3 passes True for its x2."""
    is_eng = (name in XC_ENGAGED) if engaged is None else bool(engaged)
    probs, notes = [], []
    rj = rb.run_json(arm)
    if er.regime(rj) != 'FG off':
        probs.append(f'regime {er.regime(rj)} (the exit check flies FG off)')
    why = mission_check(arm, heavy)
    if why:
        probs.append(why)
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    if any(NOTBUILD in l for _, l in tl):
        probs.append('the payload is not the research build ([Views] LrPeriphery ignored)')
    mk = rb.marks(arm)
    at = {l: t for t, l in mk}
    t_eng, t_end, t_rel = at.get('engaged'), at.get('end'), at.get('released')
    if not t_eng or not t_end or (not is_eng and not t_rel):
        probs.append('marks missing ("engaged", "end"' + (', "released"' if not is_eng else '') + ')')
        x = er.arm_exit(arm, c.rig, c.a.dcs_logs)
        notes.append(f'{name}: ' + er.exit_text(x))
        return probs, notes, x
    on_end = t_rel if not is_eng else t_end
    st = [x for x in status_lines(tl) if t_eng + dt.timedelta(seconds=SETTLE) <= x['t'] <= on_end]
    eng = [x for x in st if x['mode'] == 2 and x['eng']]
    notes.append(f'{name}: {len(eng)} "mode 2 ENGAGED" status line(s) in [engaged + {SETTLE:g} s, {"released" if not is_eng else "end"}]'
                 + (f', strip volumes +{growth(eng, "X")}, cockpit culled +{growth(eng, "C")}' if eng else ''))
    ck_grow = growth(eng, 'C') if eng else 0
    ck_kept = max((x['K'] for x in eng), default=0)
    if is_eng and eng and ck_grow <= 0 and ck_kept <= 0:
        notes.append(f'{name}: {COCKPIT_OFF_NOTE} (every status line "cockpit kept 0 culled 0")')
    if len(eng) < XC_MIN_STATUS or (st and not (st[-1]['mode'] == 2 and st[-1]['eng'])):
        probs.append(f'the lever was not engaged from "engaged" on ({len(eng)} engaged status lines, needs {XC_MIN_STATUS}, the last one engaged)')
    if not any(ENGAGED_RX.search(l) and ENGAGED_RX.search(l).group(1) == '2' for t, l in tl if t >= t_eng - dt.timedelta(seconds=2)):
        probs.append('no "lr periphery: ENGAGED mode 2" line after "engaged"')
    if any(NOTENG_RX.search(l) for t, l in tl if t >= t_eng):
        probs.append('a "lr periphery: not engaged (" line after "engaged"')
    offs = [t for t, l in tl if OFF_RX.search(l) and t >= t_eng]
    lev = er.lever_at_exit(arm, LRP_LEVER)        # rev4 (review 3 item 3): the full spec (engine ini, absent = 0), as judge()
    notes.append(f'{name}: lever at exit {lev[0]} ({lev[1]})')
    if is_eng:
        if lev[0] != 'engaged' or not lev[1].startswith(f'{SEC_KEY[0]}.{SEC_KEY[1]}=2 '):
            probs.append(f'the key was not 2 at exit ({lev[1]})')
        on_off = [t for t in offs if t <= t_end]      # an off line while DCS closes (after "end") is not held against the arm
        if on_off:
            probs.append(f'"lr periphery: off (" at {on_off[0]:%H:%M:%S} between "engaged" and "end": the lever was not on at the close')
        last = [x for x in status_lines(tl) if x['t'] > t_end]
        notes.append(f'{name}: status lines after "end" (DCS closing): {len(last)}' + (f', the last mode {last[-1]["mode"]} {"ENGAGED" if last[-1]["eng"] else "off"} at {last[-1]["t"]:%H:%M:%S}' if last else ''))
    else:
        if lev[0] != 'off':
            probs.append(f'the control\'s key was not 0 at exit ({lev[1]})')
        if not any(t >= t_rel - dt.timedelta(seconds=2) for t in offs):
            probs.append('no "lr periphery: off (" line after "released"')
        late = [x for x in status_lines(tl) if x['t'] > t_rel + dt.timedelta(seconds=SETTLE) and x['eng']]
        if late:
            probs.append(f'an ENGAGED status line {late[0]["t"]:%H:%M:%S} after "released" + {SETTLE:g} s')
    x = er.arm_exit(arm, c.rig, c.a.dcs_logs)
    x['cockpit_off'] = bool(is_eng and eng and ck_grow <= 0 and ck_kept <= 0)
    notes.append(f'{name}: ' + er.exit_text(x))
    return probs, notes, x


def exit_errors(arms, dcs_logs=None):
    """review 1 item 1: the rig's errors split into (blocking [(arm, error)], passed [(arm, error)]). An arm whose only errors are
    "DCS crashed during the flight" / "not running at stop" is NOT NO DATA: its exit evidence is read (as readout_block3's
    aborted_status(judges_exit=True)); any other error (VRAM gate / guard, watchdog, awake, ...) still makes it NO DATA.
    rev5: exitrule.split_rig_errors (the one rule: anchored, + "DCS exited during the mission load", "DCS is gone ...", and
    frozen / awake / VR start failed with hard evidence)."""
    return er.split_rig_errors(rb.arm_errors(arms), dcs_logs)


def before_split(arms, names):
    """rev5: the engaged exit-check arms (names) whose exit evidence is a crash before the lever was switched on
    (exitrule.crashed_before_lever, rev8 rule): (kept names, notes)."""
    keep, notes = [], []
    for n in names:
        b = er.crashed_before_lever(arms[n], LRP_LEVER)
        if b[0]:
            notes.append(f'{n}: ' + er.before_note(b[1]))
        else:
            keep.append(n)
    return keep, notes


def cockpit_line(res, names):
    """review 1 item 7: the exit check's lever coverage, said explicitly."""
    off = [n for n in names if res.get(n, {}).get('cockpit_off')]
    return (f'{COCKPIT_OFF_NOTE} ({", ".join(off)}: every engaged status line "cockpit kept 0 culled 0"; 20261209-1307 culled ~60k in its '
            'B blocks)') if off else ''


def read_exit_check(c, heavy):
    """-> (status, notes, arms) of the lrpexit scenario (rules above, written before the flight)."""
    arms, notes, res = {}, [], {}
    for n in XC_ARMS:
        a = c.newest(XC_SCEN, n)
        if not a:
            return 'NO DATA', [f'no arm folder rig\\{XC_SCEN}_{n}_<MMdd-HHmm>_<on|off>'], list(arms.values())
        arms[n] = a[0]
    block, passed = exit_errors(list(arms.values()), c.a.dcs_logs)
    if block:
        return 'NO DATA (aborted)', [f'arm {os.path.basename(a)} aborted by the rig: {e[:260]}' for a, e in block], list(arms.values())
    passed_arms = {a for a, _ in passed}
    notes += [f'arm {os.path.basename(a)}: the rig reports "{e[:260]}": read through to its exit evidence (review 1: a crash is judged, not NO DATA)' for a, e in passed]
    probs = []
    for n in XC_ARMS:
        p, nn, x = xc_arm(c, arms[n], n, heavy)
        notes += nn; res[n] = x
        probs += [f'{n}: {q}' for q in p]
    j = er.judge(arms['x2a'], c.rig, c.a.dcs_logs, run=c.a.run, off=LRP_LEVER)
    if j['base'] is not None:
        notes.append('outside baseline (exitrule, x2a): ' + er.baseline_note(j))     # rev6: by prefix (judge may append the before-lever note)
    ck = cockpit_line(res, XC_ENGAGED)
    if ck:
        notes.append(ck)
    e_eng = [n for n in XC_ENGAGED if res[n]['evidence']]
    e_eng, bnotes = before_split(arms, e_eng)          # rev5: a crash before the lever was switched on is no evidence against it
    notes += bnotes
    if bnotes and not e_eng:
        return er.BEFORE_STATUS, notes, list(arms.values())
    crash_eng = [n for n in e_eng if arms[n] in passed_arms]
    if probs and not crash_eng:
        return 'INVALID', notes + ['an arm did not fly as designed (never a KILL): ' + '; '.join(probs[:8])], list(arms.values())
    open_eng = [n for n in XC_ENGAGED if not res[n]['closed']]
    ctl = res['x0']
    if e_eng:
        return 'KILL', notes + [f'exit evidence with the lever engaged at exit: {", ".join(e_eng)}'
                                + (f' (the rig stopped {", ".join(crash_eng)} on a crash; arm problems printed, not an INVALID: ' + '; '.join(probs[:4]) + ')' if probs else '')], list(arms.values())
    un = {n: res[n]['unresolved'] for n in XC_ARMS if res[n]['unresolved']}
    un_txt = '; '.join(f'{n}: ' + '; '.join(u) for n, u in un.items())
    if len(open_eng) == len(XC_ENGAGED) and ctl['closed'] and not ctl['evidence']:
        if 'x0' in un:
            return 'NOT RESOLVED', notes + [f'both engaged exits left dcs.log open while the control closed it, but the control\'s clean exit is not shown ({un_txt}): '
                                            'fly the exit check again; the lever verdict is unchanged'], list(arms.values())
        return 'KILL', notes + ['both engaged exits left dcs.log open while the control (lever 0 at exit, same history) closed it: the open log follows the lever'], list(arms.values())
    if not open_eng:
        if any(n in un for n in XC_ENGAGED):
            return 'NOT RESOLVED', notes + [f'both engaged exits closed dcs.log with no exit evidence, but its absence is not shown ({un_txt}; exitrule rev1: PASS needs the rig\'s '
                                            '"closed normally" note and a readable WER log): the lever verdict is unchanged'], list(arms.values())
        return 'PASS', notes + ['both exits with LrPeriphery 2 engaged closed dcs.log with no exit evidence' + ('' if ctl['closed'] else ' (the control x0 left its log open: the mission\'s own baseline, reported)')
                                + ('; the control had exit evidence of its own: ' + '; '.join(ctl['evidence']) if ctl['evidence'] else '')
                                + (f'; {COCKPIT_OFF_NOTE}' if ck else '')], list(arms.values())
    why = ('exit evidence in the control only (not the lever): ' + '; '.join(ctl['evidence'])) if ctl['evidence'] else \
        (f'engaged arm(s) {", ".join(open_eng)} open while the control is open too: the mission\'s baseline, the lever cannot be separated' if not ctl['closed'] else
         f'one engaged arm open ({", ".join(open_eng)}), the other closed, the control closed')
    return 'NOT RESOLVED', notes + [why + ': fly the exit check again; the lever verdict is unchanged'], list(arms.values())


def main_exit_check(argv):
    ap = argparse.ArgumentParser(description='lrp exit check (exit1): ' + __doc__.split('\n')[0])
    ap.add_argument('--exit-check', action='store_true')
    ap.add_argument('--run', required=True)
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ')
    ap.add_argument('--plan', default=os.path.join(HERE, 'planLRPEXIT.json'))
    ap.add_argument('--substitute', default='')
    ap.add_argument('--dcs-logs', default=DCS_LOGS)
    ap.add_argument('--out', default='')
    ap.add_argument('--heavy-mission', default=MISSION_HEAVY)
    a = ap.parse_args(argv)
    a.out = a.out or os.path.join(a.run, 'readout-lrpexit.md')
    heavy = os.path.basename(a.heavy_mission.replace('\\', '/'))
    c = rb2.Ctx2(a)
    try:
        st, notes, arms = read_exit_check(c, heavy)
    except Exception as e:
        st, notes, arms = 'ERROR', [f'{type(e).__name__}: {e}'], []
    for arm in arms:
        notes.append(rb.arm_info(arm) + ' (whole arm)')
    row = f'| lrp-exit | LrPeriphery 2 engaged at exit (x2a, x2b) vs the control 0 at exit (x0), heavy mission, FG off | **{st}** | {len(arms)} |'
    md = [f'# Read-out lrp exit check: {os.path.basename(os.path.normpath(a.run))}', '', f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_lrp.py --exit-check '
          '(exit1 rules, written 2026-12-09 before the flight).', '', '| item | what | verdict | arms |', '|---|---|---|---|', row, '', f'### lrp-exit -> {st}', '',
          f'Arm folders: {", ".join(os.path.basename(x) for x in arms) or "none"}', ''] + [('- ' + n) for n in notes]
    if st == 'PASS':
        md += ['', 'The lrp GO-TO-BUILD of 20261209-1307 (readout-lrp.r2.md, provisional) is confirmed on the exit: write that in RUNNER_PLAN.md.'
               + (COCKPIT_SCOPE if any(COCKPIT_OFF_NOTE in n for n in notes) else '')]
    elif st == 'KILL':
        md += ['', 'The lever fails at exit: the lrp verdict becomes KILL (bad exit with the lever engaged), whatever the timing said.']
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    print(row)
    print('wrote', a.out)
    return 0


# ---------------------------------------------------------------------------------------------------- exit check v3 (lx3)
# --exit-check3 (lx3): rules PRE-REGISTERED 2026-12-09 in the module docstring ("EXIT CHECK v3"), written before the flight.
XC3_SCEN = 'lrpexit3'
XC3_ARMS = ('n0', 'x2', 'n0b')
XC3_ENGAGED = 'x2'
XC3_CONTROLS = ('n0', 'n0b')
XC3_PAYLOAD_DIR = '\\engine-lrp\\payload\\'           # run-lrpexit3.ps1 deploys the research payload there (all three starts)
PAYLOAD_SRC_RX = re.compile(r'loader: payload source (.+)$')
ANY_ENGAGED_RX = re.compile(r'lr periphery: ENGAGED mode [1-9]|lr periphery: mode [1-9] ENGAGED|three views: ENGAGED')
LRP_KEY = f'{SEC_KEY[0]}.{SEC_KEY[1]}'


def xc3_payload(tl):
    """'' when the research (developer) payload was loaded, else the reason."""
    src = [m.group(1).strip() for _, l in tl for m in [PAYLOAD_SRC_RX.search(l)] if m]
    if not src:
        return 'no "loader: payload source" line in the engine log'
    if not any(XC3_PAYLOAD_DIR.lower() in s.replace('/', '\\').lower() for s in src):
        return f'payload source {src[-1]} is not the deployed research payload (...{XC3_PAYLOAD_DIR}...)'
    if not any('payload: started' in l for _, l in tl):
        return 'no "payload: started" line in the engine log'
    return ''


def xc3_ini_key(arm, fname):
    return er.ini_values(os.path.join(arm, fname)).get(LRP_KEY)


def xc3_control(c, arm, name, heavy):
    """-> (problems, notes, exit facts) of a never-engaged control (n0 / n0b)."""
    probs, notes = [], []
    rj = rb.run_json(arm)
    if er.regime(rj) != 'FG off':
        probs.append(f'regime {er.regime(rj)} (the exit check flies FG off)')
    why = mission_check(arm, heavy)
    if why:
        probs.append(why)
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    pw = xc3_payload(tl)
    if pw:
        probs.append('the research payload was not loaded: ' + pw)
    if any(NOTBUILD in l for _, l in tl):
        probs.append('the payload is not the research build ("three views: not in this build")')
    at = {l: t for t, l in rb.marks(arm)}
    if not at.get('hold') or not at.get('end'):
        probs.append('marks missing ("hold", "end")')
    if at.get('engaged'):
        probs.append('an "engaged" mark in a control')
    eng = [(t, l) for t, l in tl if ANY_ENGAGED_RX.search(l)]
    if eng:
        probs.append(f'the lever engaged in a control ({eng[0][0]:%H:%M:%S} "{eng[0][1].strip()[:100]}")')
    w = [x for x in er.key_writes(arm) if x[1] == LRP_KEY]
    non0 = [x for x in w if x[2] != '0']
    if not os.path.exists(os.path.join(arm, 'live-writes.tsv')):
        probs.append('no live-writes.tsv: the control\'s key 0 is not shown (review 1 item 8)')
    elif not w:
        probs.append('no LrPeriphery write in live-writes.tsv: the control\'s "hold" key 0 is not shown (review 1 item 8)')
    if non0:
        probs.append(f'LrPeriphery={non0[0][2]} written at {non0[0][0]:%H:%M:%S} (a control writes 0 only)')
    for f in ('engine-ini-flown.ini', 'engine-ini-end.ini'):
        v = xc3_ini_key(arm, f)
        if not os.path.exists(os.path.join(arm, f)):
            probs.append(f'no {f}: the control\'s key is not shown 0 (review 1 item 8)')
        elif v is None:
            probs.append(f'{f} has no [Views] LrPeriphery: the control\'s key is not shown 0 (review 1 item 8)')
        elif v != '0':
            probs.append(f'{f}: LrPeriphery={v} (want 0)')
    notes.append(f'{name}: research payload {"loaded" if not pw else "NOT loaded"}; {len(w)} LrPeriphery write(s), all 0' if not non0 else
                 f'{name}: LrPeriphery writes {", ".join(x[2] for x in w)}')
    x = er.arm_exit(arm, c.rig, c.a.dcs_logs)
    notes.append(f'{name}: ' + er.exit_text(x))
    return probs, notes, x


def read_exit_check3(c, heavy):
    """-> (status, notes, arms) of the lrpexit3 scenario (rules pre-registered 2026-12-09, module docstring "EXIT CHECK v3")."""
    arms, notes, res = {}, [], {}
    for n in XC3_ARMS:
        a = c.newest(XC3_SCEN, n)
        if not a:
            return 'NO DATA', [f'no arm folder rig\\{XC3_SCEN}_{n}_<MMdd-HHmm>_<on|off>'], list(arms.values())
        arms[n] = a[0]
    block, passed = exit_errors(list(arms.values()), c.a.dcs_logs)
    if block:
        return 'NO DATA (aborted)', [f'arm {os.path.basename(a)} aborted by the rig: {e[:260]}' for a, e in block], list(arms.values())
    passed_arms = {a for a, _ in passed}
    notes += [f'arm {os.path.basename(a)}: the rig reports "{e[:260]}": read through to its exit evidence (review 1: a crash is judged, not NO DATA)' for a, e in passed]
    probs = []
    for n in XC3_ARMS:
        if n == XC3_ENGAGED:
            p, nn, x = xc_arm(c, arms[n], n, heavy, engaged=True)
            v = xc3_ini_key(arms[n], 'engine-ini-end.ini')
            if v is not None and v != '2':
                p.append(f'engine-ini-end.ini: LrPeriphery={v} (want 2 at the close)')
        else:
            p, nn, x = xc3_control(c, arms[n], n, heavy)
        notes += nn; res[n] = x
        probs += [f'{n}: {q}' for q in p]
    j = er.judge(arms[XC3_ENGAGED], c.rig, c.a.dcs_logs, run=c.a.run, off=LRP_LEVER)
    if j['base'] is not None:
        notes.append(f'outside baseline (exitrule, {XC3_ENGAGED}; printed only, the v3 verdict is the pre-registered rule below'
                     + (': exitrule\'s baseline KILL without evidence reads NOT RESOLVED here' if j['verdict'] == 'kill' else '') + '): ' + er.baseline_note(j))     # rev6: by prefix, not notes[-1]
    ck = cockpit_line(res, (XC3_ENGAGED,))
    if ck:
        notes.append(ck)
    x2 = res[XC3_ENGAGED]
    if x2['evidence']:
        kept, bnotes = before_split(arms, [XC3_ENGAGED])      # rev5: a crash before the lever was switched on is no evidence against it
        if bnotes:
            return er.BEFORE_STATUS, notes + bnotes, list(arms.values())
    crash_x2 = bool(x2['evidence']) and arms[XC3_ENGAGED] in passed_arms
    if probs and not crash_x2:
        return 'INVALID', notes + ['an arm did not fly as designed (never a KILL): ' + '; '.join(probs[:8])], list(arms.values())
    c_ev = [n for n in XC3_CONTROLS if res[n]['evidence']]
    c_open = [n for n in XC3_CONTROLS if not res[n]['evidence'] and not res[n]['closed']]
    c_closed = [n for n in XC3_CONTROLS if not res[n]['evidence'] and res[n]['closed']]
    ctl_txt = '; '.join(f'{n} ' + ('evidence: ' + '; '.join(res[n]['evidence']) if res[n]['evidence'] else 'closed' if res[n]['closed'] else 'open, no evidence')
                        for n in XC3_CONTROLS)
    if x2['evidence']:
        return 'KILL', notes + [f'exit evidence in x2 with the lever engaged at exit: {"; ".join(x2["evidence"])}'
                                + ('; the never-engaged controls are clean' if not c_ev else
                                   f'; the controls had evidence too ({", ".join(c_ev)}): printed, still a KILL (exitrule: evidence in an engaged exit)')
                                + (f' (the rig stopped x2 on a crash; arm problems printed, not an INVALID: {"; ".join(probs[:4])})' if probs else '')], list(arms.values())
    un = {n: res[n]['unresolved'] for n in XC3_ARMS if res[n]['unresolved']}
    un_txt = '; '.join(f'{n}: ' + '; '.join(u) for n, u in un.items())
    scope = f'; {COCKPIT_OFF_NOTE}' if ck else ''
    if x2['closed']:
        if XC3_ENGAGED in un:
            return 'NOT RESOLVED', notes + [f'x2 closed dcs.log with no exit evidence, but its absence is not shown ({un_txt}; exitrule rev1: PASS needs the rig\'s '
                                            '"closed normally" note and a readable WER log): the lever verdict is unchanged'], list(arms.values())
        return 'PASS', notes + [f'x2 (LrPeriphery 2 engaged at exit) closed dcs.log with no exit evidence (controls: {ctl_txt}){scope}'], list(arms.values())
    if len(c_open) == len(XC3_CONTROLS):
        if un:
            return 'NOT RESOLVED', notes + [f'x2, n0 and n0b all open with no evidence found, but the absence of evidence is not shown ({un_txt}; exitrule rev1): '
                                            'the baseline PASS needs every arm\'s "closed normally" note and a readable WER log; the lever verdict is unchanged'], list(arms.values())
        return 'PASS', notes + ['open log is the shape/mission baseline, not the lever: exit check PASS (report-only open log); n0 and n0b (research payload '
                                'loaded, lever never engaged, same shape, mission and regime) leave dcs.log open too with no evidence, x2 open with no evidence: '
                                'cause (a) "lever ever engaged / research payload" is ruled out for the open log; (b) short shape and (c) FG off are not '
                                'separated by this check' + scope], list(arms.values())
    if len(c_closed) == len(XC3_CONTROLS):
        return 'NOT RESOLVED', notes + ['lever-linked open log: NOT RESOLVED -> investigate (no KILL without evidence per exitrule); n0 and n0b closed '
                                        'dcs.log cleanly, x2 (lever engaged at exit) left it open with no evidence'], list(arms.values())
    why = (f'a control has exit evidence of its own ({ctl_txt}): DCS / payload at exit, the baseline cannot be read' if c_ev else
           f'the controls split ({ctl_txt}): the open log is intermittent on this shape, the lever cannot be separated')
    return 'NOT RESOLVED', notes + [f'x2 open with no evidence; {why}: investigate / fly the exit check v3 again; the lever verdict is unchanged'], list(arms.values())


def main_exit_check3(argv):
    ap = argparse.ArgumentParser(description='lrp exit check v3 (lx3): ' + __doc__.split('\n')[0])
    ap.add_argument('--exit-check3', action='store_true')
    ap.add_argument('--run', required=True)
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ')
    ap.add_argument('--plan', default=os.path.join(HERE, 'planLRPEXIT3.json'))
    ap.add_argument('--substitute', default='')
    ap.add_argument('--dcs-logs', default=DCS_LOGS)
    ap.add_argument('--out', default='')
    ap.add_argument('--heavy-mission', default=MISSION)
    a = ap.parse_args(argv)
    a.out = a.out or os.path.join(a.run, 'readout-lrpexit3.md')
    heavy = os.path.basename(a.heavy_mission.replace('\\', '/'))
    c = rb2.Ctx2(a)
    try:
        st, notes, arms = read_exit_check3(c, heavy)
    except Exception as e:
        st, notes, arms = 'ERROR', [f'{type(e).__name__}: {e}'], []
    for arm in arms:
        notes.append(rb.arm_info(arm) + ' (whole arm)')
    row = (f'| lrp-exit3 | LrPeriphery 2 engaged at exit (x2) vs the research payload never engaged (n0, n0b), {heavy}, FG off, short shape '
           f'| **{st}** | {len(arms)} |')
    md = [f'# Read-out lrp exit check v3: {os.path.basename(os.path.normpath(a.run))}', '', f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_lrp.py --exit-check3 '
          '(lx3 rules, pre-registered 2026-12-09 before the flight).', '', '| item | what | verdict | arms |', '|---|---|---|---|', row, '', f'### lrp-exit3 -> {st}', '',
          f'Arm folders: {", ".join(os.path.basename(x) for x in arms) or "none"}', ''] + [('- ' + n) for n in notes]
    if st == 'PASS':
        md += ['', 'The lrp GO-TO-BUILD of 20261209-1307 (readout-lrp.r2.md, provisional) is confirmed on the exit (exit check v3): write that in RUNNER_PLAN.md.'
               + (COCKPIT_SCOPE if any(COCKPIT_OFF_NOTE in n for n in notes) else '')]
    elif st == 'KILL':
        md += ['', 'The lever fails at exit: the lrp verdict becomes KILL (exit evidence with the lever engaged), whatever the timing said.']
    elif st == 'NOT RESOLVED':
        md += ['', 'No KILL without evidence (exitrule): the lrp verdict stays PROVISIONAL; investigate the open log before the build.']
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    print(row)
    print('wrote', a.out)
    return 0


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    if '--exit-check3' in argv:
        return main_exit_check3(argv)
    if '--exit-check' in argv:
        return main_exit_check(argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ')
    ap.add_argument('--plan', default=os.path.join(HERE, 'planLRP.json'))
    ap.add_argument('--substitute', default='')
    ap.add_argument('--dcs-logs', default=DCS_LOGS)
    ap.add_argument('--out', default='')
    ap.add_argument('--heavy-mission', default=MISSION_HEAVY, help='file name (or path) of the verdict arm\'s mission')
    a = ap.parse_args(argv)
    a.out = a.out or os.path.join(a.run, 'readout-lrp.md')
    heavy = os.path.basename(a.heavy_mission.replace('\\', '/'))
    plan = json.load(open(a.plan, encoding='utf-8-sig')) if os.path.exists(a.plan) else {}
    it = next((x for x in plan.get('blocks', {}).get('lrp', {}).get('items', []) if x.get('name') == ITEM), {})
    c = rb2.Ctx2(a)
    c.exit_kill = None
    c.exit_before = None
    try:
        st, wst, notes, wn, arms = read_item(c)
    except Exception as e:      # a read-out that breaks on odd data says so
        st, wst, notes, wn = 'ERROR', 'ERROR', [f'{type(e).__name__}: {e}'], []
        try:                    # rev5: still the arm, so the rig error / exit are not lost
            arms = c.newest(ITEM, ARM)
        except Exception:
            arms = []
    try:
        fst, fn, farms = read_fg(c)
    except Exception as e:
        fst, fn, farms = 'ERROR', [f'{type(e).__name__}: {e}'], []
    errs = rb.arm_errors(sorted(set(arms)))
    # rev5 (exitrule REVIEW 4): the main verdict splits the rig's errors like readout_block5 (crash / mission-load exit / not
    # running / "DCS is gone ..." pass; frozen / awake / VR start failed with hard evidence); a KILL exit stands, a crash before
    # the lever was switched on reads NO DATA "crashed before the lever was switched"
    block, passed = er.split_rig_errors(errs, c.a.dcs_logs)
    mis_why = [w for w in (mission_check(x, heavy) for x in sorted(set(arms))) if w]
    kill = False
    if arms and not block and (passed or mis_why or st == 'ERROR'):
        if c.exit_kill is None and not c.exit_before:     # the read-out stopped before the exit: read it now
            try:
                bad, rep, _ = exit_notes(c, arms[0])
                c.exit_kill = bool(bad)
                if bad or c.exit_before:
                    notes += rep + (['bad exit (exit1 rule): ' + '; '.join(bad)] if bad else [])
            except Exception as e:  # the exit rule failing is no KILL
                notes.append(f'exit rule failed ({type(e).__name__}: {e}): the rig\'s errors keep their NO DATA')
                c.exit_kill = False
        kill = bool(c.exit_kill)
    before = bool(c.exit_before) and not block and not kill
    if kill and not st.startswith('KILL'):
        notes.append(f'bad exit: a crash, a kill or a hang at the exit is a KILL (rev5: read through the rig\'s crash error / the mission line); '
                     f'the read-out alone said {st}')
        st = 'KILL'
    through = (kill or before) and bool(passed)
    for arm, e in (passed + block if through else errs):
        notes.insert(0, f'arm {os.path.basename(arm)}: the rig reports "{e[:260]}": read through to its exit (rev5: a crash is judged, not NO DATA)'
                     if through else f'arm {os.path.basename(arm)} aborted by the rig: {e[:200]}')
    if not through:
        st = rb.aborted_status(st, errs, notes)
        for arm, e in block:
            if '[rev5: no hard evidence' in e:
                notes.insert(0, f'arm {os.path.basename(arm)}: {e[e.index("[rev5"):][:200]}')
        if errs:
            wst = 'NO DATA (aborted)'
    elif errs:
        wst = 'NO DATA (aborted)'
    ferrs = rb.arm_errors(sorted(set(farms)))
    for arm, e in ferrs:
        fn.insert(0, f'arm {os.path.basename(arm)} aborted by the rig: {e[:200]}')
    if ferrs:
        fst = 'NO DATA (aborted)'
    for why in mis_why:
        if kill:
            notes.insert(0, why + ' (not applied: the exit verdict is a KILL, rev5)'); wst = 'NO DATA'
        elif before:
            notes.insert(0, why + ' (not applied: crashed before the lever was switched, rev5)'); wst = 'NO DATA'
        else:
            notes.insert(0, why); st = 'NO DATA'; wst = 'NO DATA'
    if before:
        notes.insert(0, er.before_note(c.exit_before))
        st = er.BEFORE_STATUS
    for arm in sorted(set(farms)):
        why = mission_check(arm, MISSION)
        if why:
            fn.insert(0, why); fst = 'NO DATA'
    post = []
    for arm in sorted(set(arms)):
        shots, caps, wpr = post_files(arm)
        post.append('post pictures (a human look; no image verdict: state 2 is wrong on purpose): shots ' + (', '.join(shots) if shots else 'none')
                    + '; captures ' + (', '.join(caps) if caps else 'none'))
        post.append('WPR captures: ' + (', '.join(os.path.basename(p) for p in wpr) if wpr else 'none') + ' -> wpr-readout.ps1 (render thread, barrier spin excluded)')
        post.append(rb.arm_info(arm) + ' (whole arm)')
    if c.older:
        post += c.older
    for arm in sorted(set(farms)):
        fn.append(rb.arm_info(arm) + ' (whole arm)')
    label = 'left+right periphery one-pass ceiling, mode 2 vs 0 (frame interval, FG off, uncapped)'
    flabel = 'pilot FG regime, mode 2 vs 0: headroom under the cap (report)'
    rows = [f'| lrp | {label} | **{st}** | {len(set(arms))} |', f'| lrp-world | world only, mode 1 vs 0 (report) | **{wst}** | {len(set(arms))} |',
            f'| lrp-fg | {flabel} | **{fst}** | {len(set(farms))} |']
    body = [f'### lrp: {label} -> {st}\n', f'Arm folders: {", ".join(os.path.basename(x) for x in sorted(set(arms))) or "none"}\n']
    body += [('- ' + n) if not n.startswith('|') else n for n in notes + post]
    body += ['', f'### lrp-world: world only (mode 1 vs 0) -> {wst}\n'] + [('- ' + n) if not n.startswith('|') else n for n in wn]
    body += ['', f'### lrp-fg: {flabel} -> {fst}\n', f'Arm folders: {", ".join(os.path.basename(x) for x in sorted(set(farms))) or "none"}\n']
    body += [('- ' + n) if not n.startswith('|') else n for n in fn]
    md = [f'# Read-out lrp: {os.path.basename(os.path.normpath(a.run))}', '', f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_lrp.py'
          + (f' (plan: {it.get("blocks")} + {it.get("wblocks")} blocks x {it.get("blockSec")} s)' if it else '') + '.', '',
          '| item | what | verdict | arms |', '|---|---|---|---|'] + rows + ['', '## Items', ''] + body
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    print('\n'.join(rows))
    print('wrote', a.out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
