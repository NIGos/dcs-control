"""readout_refly.py: read-out of the fair re-flights (gen-refly.ps1, run-refly.ps1), one item per call.

  py -3 -I readout_refly.py --run <round> --item a1live|vbpin|prefilter|fardepth|a2scout|a2slots [--heavy-mission <name>]
  py -3 -I readout_refly.py --early --arm <run>\\early --item <item> --arm-name <arm>        (the rig's watchdog step)

Writes <round>\\readout-refly-<item>.md and <round>\\readout-refly-<item>.json ({"item", "verdict"}; fly-r9-refly.ps1 reads
the a2scout verdict from it). Exit 0 (a verdict, any verdict); 2 on bad arguments.

PRE-REGISTERED (written 2026-12-09 before any of these starts flew; not to be changed after a flight):
  ABBA items (a1live arm a1v, vbpin arm vbpin_p, prefilter): marks "aa 1" / "aa 2" and "block k off|on"; SETTLE_S dropped at
  the head of every window; a window is clean when rb2.dirty finds nothing (user, other processes, governor, DCS not in front)
  and it has >= MIN_PERF perf lines. Pairs (1,2) (3,4) ...: d = frame interval ON - OFF (ms, mean of 1000/fps of the perf
  lines), both windows clean. n = clean pairs, t95 one-sided (readout_factorial.T95).
    INVALID   A/A missing or unclean, or |aa2 - aa1| > AA_LIMIT_FT_MS (the frame interval: A/A validity is judged on the
              primary metric only); the A/A capped (capcheck.cap_check); vbpin / prefilter: the A/A perf verdict seconds CPU
              share < CPU_SHARE_MIN ("not CPU-bound"); a key switch not confirmed (engine "ini reloaded ... a->b", Cheeky "live
              reload: applied ... DcsTransportWorker"); a clean ON window not engaged or a clean OFF window engaged.
    NOT RESOLVED (too few pairs)   n < MIN_PAIRS.
    KILL      lower bound mean - t95 se > 0 (slower), a1live: a "deferred done waiter gave up" / worker stopped line in THIS
              start's Cheeky lines (rb2.cheeky_cut, review rev1 #10: at / after run.json "started"); or the exit rule
              (exitrule.judge; rev3: with the DCS log folder, --dcs-logs, default <user profile>\\Saved Games\\DCS\\Logs, and
              the lever spec of LEVERS: ini file, on / off, absent default) says kill. rev3: an arm without dcs.log reads
              'unresolved' (was 'nolog', silently clean). Its notes are printed; an exception in it -> NOT RESOLVED with the message (rev1 #14).
              rev2 (2026-12-09 evening, follows exitrule rev1; not changed after seeing data): the exit rule is part of the
              verdict, so an exit it reads 'unresolved' (no evidence, but its absence is not shown: no rig "DCS closed
              normally" note, WER not readable, no run.json start time) caps a GO / PASS at NOT RESOLVED "exit not proven
              clean (reason)", as an exit rule that failed does; KILL / INVALID / NOT RESOLVED stay.
              a1live without run.json "started" -> INVALID (its Cheeky lines cannot be cut to the start).
              A REPORT arm (a1fg, vbpin_u) the rig aborted drops its report section only (rev1 #13).
              rev4 (2026-12-09 night, review 3; not changed after seeing a re-flight exit): when the verdict arm's only rig
              errors are "DCS crashed during the flight", "DCS exited during the mission load" or "not running at stop"
              (exitrule.split_rig_errors), or it flew another mission than --heavy-mission, its exit is read (also when the
              read-out stopped before it) and a KILL exit stands: KILL over any other outcome (the read-out's own verdict
              printed), no "aborted" NO DATA, no mission NO DATA. Other rig errors (VRAM gate, watchdog, ...) stay NO DATA.
              rev5 (2026-12-09 night, exitrule REVIEW 4; not changed after seeing a re-flight exit): the rig's errors are split
              by exitrule.split_rig_errors(errs, dcs_logs) (+ "DCS is gone ..."; frozen / awake / VR start failed only with hard
              evidence). Before the lever (exitrule rev8 rule, crashed_before_lever): ONLY a KILL whose run.json error is "DCS
              exited during the mission load", with every lever key off in the flown ini (LEVERS default as 'absent') and no
              live-writes.tsv line for the lever's ini, is NO DATA "crashed before the lever was switched" (evidence printed);
              any other KILL stands. rev9: the lever of that check adds the arm's start-only keys (START_KEYS: vbpin_p /
              prefilter BillboardPinAtCreation and BillboardVbSpread, which act during the load), so a load crash with them
              on keeps the KILL; lever_at_exit and the baseline still use the lever key alone. With --heavy-mission, a
              heavy arm without a "loadMission" line in dcs.log is noted (NO DATA unless the exit decides) like block5 / water.
    GO        upper bound mean + t95 se < 0 (faster: superiority).
    PASS      upper bound < +NI_MARGIN_MS (non-inferior: an exact lever ships).
    else NOT RESOLVED.
  REPORT arms (no verdict): a1fg (pilot FG: headroom per pair as lrpfg: render-thread ms, busy %, DCS GPU busy ms per frame,
  ft p95, 1X/2X/3X cadence share), vbpin_u (spread-only - S1 unpinned; the pin S2 - S1 across starts; the difference of the
  two in-start effects). vbpin and prefilter also report the DCS GPU use change per pair.
  a1live adds PILOT CHECK: the shots / captures after "post 0" and "post 1" (same offsets), and the worker's waits in ON.
  rev15 (2026-12-10, the user's decision: block5's DLSS 5 latch rule for a1live): a DLSS 5 (DLSS-NR) latch line inside the
  blocks of a1v (rb2.nr_latch_in): a device-lost code -> KILL, read before the A/A and the pairs; otherwise only the blocks
  before the latch's block are judged, fewer than MIN_PAIRS clean pairs -> "NOT RESOLVED (too few pairs before the DLSS 5
  latch)". A worker stop / give-up line keeps its own KILL.
  rev16 (2026-12-10, the user's decisions on review 14; ONE rule with block5 / block3): the latch is read on rb2.block_spans
  (the block a cut start ended in, up to the watchdog / rig stop); the device-lost KILL names the latch line ("kill: <line>");
  the REPORT arm a1fg reads the same rule (the lever is on there too): its blocks from the latch's block on are cut and the
  latch named; a device-lost latch -> KILL for a1live (also when the rig aborted a1fg, under the keep rule). main(): a
  device-lost KILL stands through the rig's errors only when the latch came before the error time (rb2.nr_keep_through);
  never over a VRAM gate / guard error (NO DATA (VRAM) stands, the latch named).
  q13 (AMENDMENT 2026-12-13, labelled, written before any Q13 flight; NO rule, threshold, window, gate or pattern changed):
  queue Q13 re-flies a1live on DCS 2.9.33 with an r12 package (pre-flight on cand-r12e 99d8c97d, flight on the next
  candidate) through fly-r12-q13.ps1 (fly-r12-lib.ps1): refly\a1live.json's a1v arm as flown on 12-09 (A/A 2 x 45 s, 24 x
  40 s ABBA, post 0 / post 1), heavy_germany_f4.miz, FG off, DLSS 5 on (neuralRendering true: the worker exists only with
  DLSS 5), freeVram / lowerMonitor false, cheekyIni DcsTransportWorker 0 at the start; a1fg (REPORT) only with -WithA1fg
  (a1fg absent: its section is simply not printed, as before). Checked against the r12/integ 99d8c97d sources
  (patches/cheeky/dcs_transport_worker.inc, dcs_live_reload.hpp) and the cand-r12e Cheeky log of round 20261213-1432:
  CK_WORKER_RX, WAIT_RX, the "live reload: applied" confirmation (DcsTransportWorker is a live key), cheeky_lines'
  WORKER_FAIL_RX / NR_LATCH_RX and the mission name all still match; nothing forced a change. Facts of the r12 regime, read
  as such (no rule): (1) the r12 app writes DcsTransportWorker=1 whenever DLSS 5 is on; the rig's cheekyIni edits the
  deployed Cheeky ini after the apply, so the start and the A/A are OFF as on 12-09. (2) The warm-start gate (3639a84e;
  120 inline frames and >= 5000 ms, gap 1000 ms) counts only worker-route frames, so after every OFF block (> 1 s with no
  such frame) a view runs inline again for >= 5 s after the switch to ON; SETTLE_S (8 s) covers it when the live reload
  lands within ~3 s of the mark; frames still warming after the settle run inline inside an ON window and pull ON - OFF
  toward 0 (both directions), never past a threshold by themselves; the per-window worker lines (engagement) are read as
  before. File history: the prefix registered for this rule, c172cf1908c09f6a, became d87c77d5efcd222b on 2026-12-13
  10:42 by the --repo default path only (r12 commit 7d268840, no rule change); this note is the only other change.
  fardepth: rb3.r_fardepth unchanged (PILOT CHECK when the HUD was in a focus view in >= 2 of 3 complete captures). Post-hoc
  "fdpair" (2026-12-09 night, CHANGED AFTER SEEING DATA; rev14 2026-12-10): with --fdref <a mask-off fardepth start of the same
  plan> it may only VETO (NO-GO) or add notes, never make a GO (readout_block3.fd_pair); run-refly.ps1 passes --fdref when the
  plan's fardepth item has a reference arm ("reference": true).
  a2scout / a2slots: rb3.r_a2scout / rb3.r_a2 unchanged here; rb3.r_a2scout itself got the post-hoc "scout2" on 2026-12-09
  night (CHANGED AFTER SEEING DATA, readout_block3.py docstring): a pinned arm C is judged by the free-cadence planner model on
  its own log, "GO (model scout, unvalidated: ...)". a2slots (rev14, pre-registered): the scout's model gain next to B's
  measured gain (rb3.a2_model_check; --scout-run <the a2scout round>, run-refly.ps1 passes refly\\last-a2scout.json's round).
  a2c (AMENDMENT 2026-12-10, in rb3, read here unchanged): scout2's model GO needs gain >= +5 % and second cadence >= 0.05 of
  the time, central and p90 (was >= 0.15 of the time: the same gain asked +15 % of a 2X-base scene, +7.5 % of a 3X-base one);
  a2slots is NOT RESOLVED when B gains under +2.5 % real frames over C in both pairs (pre-registered before any a2slots start).
  rev14: when scout2 or fdpair decides the verdict, the read-out's header says "post-hoc rule: <name>" under the verdict.
  --early ABORTs (exit 3): FLY / marks / fresh perf / fps floor (early.common); verdict arms: A/A capped, not CPU-bound
  (vbpin / prefilter), |aa2 - aa1| > AA_LIMIT_FT_MS; every closed block: switch confirmed and engagement as planned;
  fardepth: no mask line, frames 0, capture 1 not complete, or Quad Views' first coverage line after capture 1 (within
  QV_WAIT_S) missing or under FD_ABORT_PCT % of the focus view drawn by overlays; a2*: rb3.early_check.
"""
import argparse
import datetime as dt
import glob
import json
import math
import os
import re
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb     # noqa: E402
import readout_block2 as rb2    # noqa: E402
import capcheck as cc           # noqa: E402

SETTLE_S = 8.0
MIN_PERF = 3
MIN_PAIRS = 8
AA_LIMIT_FT_MS = 0.50
NI_MARGIN_MS = 0.15
CPU_SHARE_MIN = 0.60
FD_ABORT_PCT = 0.25
QV_WAIT_S = 35.0
BLOCK_RX = r'^block (?P<k>\d+) (?P<w>on|off)$'
AA_RX = r'^aa (?P<w>\d)$'
ITEMS = ('a1live', 'vbpin', 'prefilter', 'fardepth', 'a2scout', 'a2slots')
HEAVY_ARMS = ('a1v', 'vbpin_p', 'vbpin_u', 'prefilter')
ENG = dict(section='D3D')
# rev3 (review 2 item 9): ini = the file the key lives in, default = its value when absent from that ini (the module / add-on
# default), both for the exit rule's lever state when the rig wrote no key (exitrule.lever_spec): DcsTransportWorker lives in the
# Cheeky ini (default 0, native/cheeky/source/src/settings.hpp); BillboardPack absent = 0 (bb_pack.h: nothing installed) = ON for vbpin (inverted lever);
# BillboardPrefilterCache absent = 0 (config_load.inc).
LEVERS = {
    'a1v': dict(item='a1live', section='CheekyFoveatedDLSS', key='DcsTransportWorker', on='1', off='0', ini='cheeky', default='0', confirm='cheeky', verdict=True, cpu=False),
    'a1fg': dict(item='a1live', section='CheekyFoveatedDLSS', key='DcsTransportWorker', on='1', off='0', ini='cheeky', default='0', confirm='cheeky', verdict=False, cpu=False),
    'vbpin_p': dict(item='vbpin', section='D3D', key='BillboardPack', on='0', off='272', ini='engine', default='0', verdict=True, cpu=True),
    'vbpin_u': dict(item='vbpin', section='D3D', key='BillboardPack', on='0', off='272', ini='engine', default='0', verdict=False, cpu=True),
    'prefilter': dict(item='prefilter', section='D3D', key='BillboardPrefilterCache', on='1', off='0', ini='engine', default='0', verdict=True, cpu=True),
}


def exit_lever(lv):
    """rev3: the exitrule lever spec of a LEVERS entry ({'Section.Key': dict(off, on, ini, absent)})."""
    return {f'{lv["section"]}.{lv["key"]}': dict(off=lv['off'], on=lv['on'], ini=lv.get('ini', 'engine'), absent=lv.get('default'))}


# rev9 (2026-12-09 late night, review of rev8; not changed after seeing a re-flight exit): start-only keys of each arm that its
# lever mechanism depends on, set by the scenario before DCS starts (refly\<item>.json engineIniPre / cheekyIni, top level and
# per arm) and never written live. They join the lever ONLY in the before-lever check (exitrule.judge lever=, used only by
# crashed_before_lever); lever_at_exit and the baseline keep exit_lever (off=). Off = '0' with the module default (absent) 0:
#   vbpin_p, prefilter  [D3D] BillboardPinAtCreation=1 (vb_pin.h: acts in CreateBuffer DURING the mission load, default 0 =
#                       nothing installed) and BillboardVbSpread=256 (vb_spread.h: the hook the pin bypasses and BillboardPack /
#                       the prefilter cache ride on, in place before any mission began; config_load.inc default 0). A crash in
#                       the mission load with these on is not "before the lever": the KILL stands.
#   vbpin_u (REPORT)    the same keys (PinAtCreation=2 observe also hooks CreateBuffer at load); a REPORT arm is not exit-judged,
#                       listed for completeness.
#   a1v, a1fg           none: their only pre-set start key is the lever itself (cheekyIni DcsTransportWorker=0).
#   fardepth, a2*       not lever items (rb3 read-outs, no before-lever check).
# Not listed: BillboardPack=272 at the prefilter start (the regime, the shipped app default with the option on; the pack itself
# is the vbpin lever) and the logging / measurement keys (SmallExactLogSec, BillboardVbSpreadTiming / LogSec, RtMeasure, Log,
# Suite HoldPose, General Beeps).
_PIN_SPREAD = {'D3D.BillboardPinAtCreation': dict(off='0', absent='0', ini='engine'),
               'D3D.BillboardVbSpread': dict(off='0', absent='0', ini='engine')}
START_KEYS = {'vbpin_p': _PIN_SPREAD, 'vbpin_u': _PIN_SPREAD, 'prefilter': _PIN_SPREAD, 'a1v': {}, 'a1fg': {}}


def before_lever(name):
    """rev9: the before-lever check's lever spec of an arm: its exit lever plus its START_KEYS."""
    return exit_lever(LEVERS[name]) | START_KEYS.get(name, {})
ARMS_OF = {'a1live': ('a1v', 'a1fg'), 'vbpin': ('vbpin_p', 'vbpin_u'), 'prefilter': ('prefilter',)}
WAIT_RX = re.compile(r'render thread waited for the worker (\d+) times, (\d+) us in all, longest (\d+) us')
SPREAD_RX = re.compile(r'vb spread: [\d.]+ s .*?\bspread=(\d+)')
PACKED_RX = re.compile(r'\bpack K=\d+ packed=(\d+)')


def _rf():
    import readout_factorial as rf
    return rf


def _rb3():
    import readout_block3 as rb3
    return rb3


def t95(df):
    T = _rf().T95
    return T[df] if 0 < df < len(T) else 1.645


# ---------------------------------------------------------------------------------------------------- engagement
def eng_pack_off(tl, ck, s, e):
    """vbpin_u ON (BillboardPack 0, not pinned): the spread hook runs (spread windows) and packs nothing."""
    win = [(int(m.group(1)), int(p.group(1)) if p else 0) for t, l in tl if s <= t <= e for m in [SPREAD_RX.search(l)] if m
           for p in [PACKED_RX.search(l)]]
    if not win:
        return False, 'no "vb spread:" window line in the window (the spread hook is not logging)'
    packed = sum(x[1] for x in win)
    if packed == 0:
        return True, f'{len(win)} spread window(s), {sum(x[0] for x in win)} draws spread, 0 packed (spread only)'
    return False, f'{len(win)} spread window(s), {packed} draws packed (the pack is on)'


def engaged(arm_name, tl, ck, s, e):
    rf = _rf()
    if arm_name in ('a1v', 'a1fg'):
        return rf.eng_a1live(tl, ck, s, e)
    if arm_name == 'vbpin_p':
        return rf.eng_vbpin(tl, ck, s, e)
    if arm_name == 'vbpin_u':
        return eng_pack_off(tl, ck, s, e)
    if arm_name == 'prefilter':
        return rf.eng_prefilter(tl, ck, s, e)
    return None, 'no engagement proof for this arm'


def cheeky(arm, name):
    return _rb3().cheeky_timed(arm) if LEVERS.get(name, {}).get('confirm') == 'cheeky' else []


def check_blocks(arm, name, tl, ck, blocks):
    """(problems, notes) of the switch confirmations and the engagement of the given blocks [(k, w, s, e, mark)]."""
    lv = LEVERS[name]
    rf = _rf()
    writes = rb.live_writes(arm)
    probs, notes = [], []
    prev = 'off'
    for k, w, s, e, m in sorted(blocks):
        if w != prev:
            tgt = lv['on'] if w == 'on' else lv['off']
            if not rf.confirmed(lv, tgt, m, tl, ck):
                probs.append(f'block {k}: switch {lv["key"]} -> {tgt} not confirmed ('
                             + ('no Cheeky "live reload: applied" line' if lv.get('confirm') == 'cheeky' else 'no "ini reloaded" line')
                             + f' within {rf.CONFIRM_AFTER_S:.0f} s of {m:%H:%M:%S})')
        prev = w
        act, ev = engaged(name, tl, ck, s, rb.state_end(s, e, writes))
        if act is None:
            continue
        if w == 'on' and not act:
            probs.append(f'block {k} ON not engaged: {ev}')
        elif w == 'off' and act:
            probs.append(f'block {k} OFF engaged: {ev}')
        elif len(notes) < 2 and w == 'on':
            notes.append(f'block {k} ON: {ev}')
    return probs, notes


def cpu_share(tl, spans):
    """(CPU share of the perf verdict seconds in the spans or None, seconds counted)."""
    cpu = n = 0
    for t, l in tl:
        if not any(s <= t <= e for s, e in spans):
            continue
        m = cc.VERDICT_RX.search(l)
        if m and m.group(9) and 'perf: fps=' in l:
            cpu += int(m.group(6)); n += int(m.group(9))
    return (cpu / n if n else None), n


def ft_of(tl, s, e):
    p = cc.perf_lines(tl, s, e)
    v = [x['ft'] for x in p if x['ft']]
    return (statistics.fmean(v) if v else None), len(v)


def aa_check(arm, tl, closed_only=False):
    """(problem or None, info, (ft1, ft2))."""
    w = {int(x[1]): (x[2], x[3], x[4]) for x in rb.block_windows(rb.marks(arm), AA_RX, SETTLE_S)}
    if closed_only:
        w = {k: v for k, v in w.items() if (v[1] - v[0]).total_seconds() >= 15}
    if 1 not in w or 2 not in w:
        return ('A/A windows missing' if not closed_only else None), 'A/A not closed yet', (None, None)
    fts = []
    for k in (1, 2):
        s, e, m = w[k]
        why = rb2.dirty(tl, s, e, arm, m)
        f, n = ft_of(tl, s, e)
        if why or f is None or n < MIN_PERF:
            return f'A/A window {k} not usable ({"; ".join(why) if why else f"{n} perf lines"})', '', (None, None)
        fts.append(f)
    d = fts[1] - fts[0]
    info = f'A/A frame interval {fts[0]:.2f} / {fts[1]:.2f} ms (diff {d:+.2f}, limit {AA_LIMIT_FT_MS:.2f})'
    if abs(d) > AA_LIMIT_FT_MS:
        return f'A/A disagrees: {info}', info, tuple(fts)
    return None, info, tuple(fts)


def aa_spans(arm):
    return [(x[2], x[3]) for x in rb.block_windows(rb.marks(arm), AA_RX, SETTLE_S)]


# ---------------------------------------------------------------------------------------------------- per-arm read
def blocks_of(arm):
    out = []
    for lab, w, s, e, m in rb.block_windows(rb.marks(arm), BLOCK_RX, SETTLE_S):
        out.append((int(re.match(BLOCK_RX, lab).group('k')), w, s, e, m))
    return sorted(out)


def read_arm(arm, name):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    ck = cheeky(arm, name)
    bl = blocks_of(arm)
    rows = {}
    for k, w, s, e, m in bl:
        why = list(rb2.dirty(tl, s, e, arm, m))
        f, n = ft_of(tl, s, e)
        if f is None or n < MIN_PERF:
            why.append(f'{n} perf lines (need {MIN_PERF})')
        rt, frames = rb2.rt_in(tl, s, e)
        hr = cc.block_headroom(tl, s, e)
        rows[k] = dict(k=k, w=w, s=s, e=e, m=m, ft=f, rt=rt, frames=frames, dcs=hr['dcs'], busy=hr['busy'], gbusy=hr['gbusy'], p95=hr['p95'], why=why)
    pairs = []
    for p in range(1, len(bl) // 2 + 1):
        a, b = rows.get(2 * p - 1), rows.get(2 * p)
        if not a or not b or a['w'] == b['w']:
            continue
        on, off = (a, b) if a['w'] == 'on' else (b, a)
        pairs.append(dict(p=p, on=on, off=off, clean=not on['why'] and not off['why']))
    return dict(tl=tl, ck=ck, blocks=bl, rows=rows, pairs=pairs)


def stats(d):
    n = len(d)
    if n < 2:
        return dict(n=n, mean=(d[0] if d else None), sd=None, up=None, dn=None)
    mu = statistics.fmean(d); sd = statistics.stdev(d); se = sd / math.sqrt(n); t = t95(n - 1)
    return dict(n=n, mean=mu, sd=sd, up=mu + t * se, dn=mu - t * se)


def diffs(r, f, clean=True):
    return [p['on'][f] - p['off'][f] for p in r['pairs'] if (p['clean'] or not clean) and p['on'][f] is not None and p['off'][f] is not None]


def f3(x, n=3, sign=True):
    return 'n/a' if x is None else (f'{x:+.{n}f}' if sign else f'{x:.{n}f}')


def verdict_from(st, kill_extra=()):
    if st['n'] < MIN_PAIRS:
        return 'NOT RESOLVED (too few pairs)'
    if st['dn'] is not None and st['dn'] > 0 or kill_extra:
        return 'KILL'
    if st['up'] is not None and st['up'] < 0:
        return 'GO'
    if st['up'] is not None and st['up'] < NI_MARGIN_MS:
        return 'PASS (non-inferior)'
    return 'NOT RESOLVED'


def latch_of(arm, name, r=None):
    """rev15/rev16: the first DLSS 5 (DLSS-NR) latch inside the blocks of a Cheeky-lever arm (a1v, a1fg) or None: rb2.nr_latch_in
    on the shared spans (rb2.block_spans: the block a cut start ended in reaches the watchdog / rig stop). r: read_arm's result
    (its Cheeky lines), else read here."""
    if LEVERS.get(name, {}).get('confirm') != 'cheeky' or rb2.cheeky_problem(arm):
        return None
    ck = r['ck'] if r is not None else cheeky(arm, name)
    return rb2.nr_latch_in(ck, rb2.arm_block_spans(arm, BLOCK_RX)[0])


def cut_at_latch(r, notes, prefix=''):
    """rev15: a latch without a device-lost code: the blocks from its block on are not read (A and B alike)."""
    nr = r['nr']
    r['blocks'] = [b for b in r['blocks'] if b[4] < nr['cut']]
    r['rows'] = {k: x for k, x in r['rows'].items() if x['m'] < nr['cut']}
    r['pairs'] = [p for p in r['pairs'] if p['on']['m'] < nr['cut'] and p['off']['m'] < nr['cut']]
    notes.append(prefix + rb2.nr_cut_note(nr, len(r['blocks'])))


def judge_verdict_arm(arm, name, notes):
    """(status, stats, read) of a verdict arm."""
    lv = LEVERS[name]
    r = read_arm(arm, name)
    tl = r['tl']
    invalid = []
    # rev15 (block5's DLSS 5 latch rule, the user's decision 2026-12-10): a DLSS 5 (DLSS-NR) latch line inside the blocks of a
    # Cheeky-lever arm (a1v): a device-lost code -> KILL, read before the A/A and the pairs; any other latch -> only the blocks
    # before the latch's block are judged (fewer pairs than MIN_PAIRS: NOT RESOLVED naming the latch, r_abba)
    r['nr'] = latch_of(arm, name, r)
    if r['nr'] and r['nr']['device_lost']:
        notes += [rb2.nr_kill_note(r['nr']), 'kill: ' + r['nr']['text']]      # rev16: the KILL names the latch line
        return 'KILL', stats([]), r, []
    if r['nr']:
        cut_at_latch(r, notes)
    p, info, _ = aa_check(arm, tl)
    notes.append(info or (p or ''))
    if p:
        invalid.append(p)
    cp, ci = cc.cap_check(arm, tl)
    notes.append(ci)
    if cp:
        invalid.append(cp)
    if lv.get('confirm') == 'cheeky' and rb2.cheeky_problem(arm):
        invalid.append(rb2.cheeky_problem(arm))
    if lv['cpu']:
        sh, n = cpu_share(tl, aa_spans(arm))
        notes.append(f'CPU-bound gate: CPU share {f3(sh, 2, False)} of {n} A/A perf verdict seconds (need >= {CPU_SHARE_MIN:.2f})')
        if sh is None or sh < CPU_SHARE_MIN:
            invalid.append(f'not CPU-bound (CPU share {f3(sh, 2, False)} of {n} s)')
    clean_blocks = [(k, w, s, e, m) for k, w, s, e, m in r['blocks'] if not r['rows'][k]['why']]
    bp, bn = check_blocks(arm, name, tl, r['ck'], r['blocks'])
    # an engagement problem of an unclean block does not invalidate (the block is dropped); a switch never confirmed does
    ck_clean = {k for k, *_ in clean_blocks}
    bp = [x for x in bp if 'not confirmed' in x or int(re.match(r'block (\d+)', x).group(1)) in ck_clean]
    notes += bn
    invalid += bp
    d = diffs(r, 'ft')
    st = stats(d)
    notes.append(f'frame interval ON - OFF: {st["n"]} clean pairs of {len(r["pairs"])}, mean {f3(st["mean"])} ms, sd {f3(st["sd"], 3, False)}, '
                 f'one-sided 95 % [{f3(st["dn"])}, {f3(st["up"])}] (GO upper < 0, PASS upper < +{NI_MARGIN_MS}, KILL lower > 0)')
    for f, lab in (('rt', 'render thread ms/frame'), ('dcs', 'DCS GPU use %'), ('busy', 'render-thread busy %')):
        s2 = stats(diffs(r, f))
        notes.append(f'{lab} ON - OFF: mean {f3(s2["mean"], 2)}, 95 % one-sided [{f3(s2["dn"], 2)}, {f3(s2["up"], 2)}] ({s2["n"]} pairs)')
    dropped = [f'block {k}: {"; ".join(x["why"])}' for k, x in sorted(r['rows'].items()) if x['why']]
    if dropped:
        notes.append(f'{len(dropped)} window(s) dropped: ' + ' | '.join(dropped[:6]) + (' ...' if len(dropped) > 6 else ''))
    if invalid:
        return 'INVALID', st, r, invalid
    return None, st, r, []


def report_headroom(arm, name, notes):
    r = read_arm(arm, name)
    # rev16 (the user's decision on review 14): a1fg reads block5's DLSS 5 latch rule as a1v does (the lever is on there too):
    # a device-lost latch -> no headroom read, r['nr'] carries it (r_abba makes it the item's KILL); any other latch: the
    # blocks from its block on are cut, the latch named
    r['nr'] = latch_of(arm, name, r)
    if r['nr'] and r['nr']['device_lost']:
        notes += [f'(report arm {name}) ' + rb2.nr_kill_note(r['nr']), f'kill ({name}): ' + r['nr']['text']]
        return r
    if r['nr']:
        cut_at_latch(r, notes, f'(report arm {name}) ')
    p, info, _ = aa_check(arm, r['tl'])
    notes.append(info or (p or ''))
    bp, bn = check_blocks(arm, name, r['tl'], r['ck'], r['blocks'])
    notes += [f'(report arm) {x}' for x in bp] + bn
    for f, lab in (('rt', 'render thread ms/frame'), ('busy', 'render-thread busy %'), ('gbusy', 'DCS GPU busy ms per frame'), ('p95', 'ft p95 ms'), ('ft', 'frame interval ms (capped: judges nothing)')):
        s2 = stats(diffs(r, f))
        notes.append(f'{lab} ON - OFF: mean {f3(s2["mean"], 2)}, 95 % one-sided [{f3(s2["dn"], 2)}, {f3(s2["up"], 2)}] ({s2["n"]} clean pairs)')
    on = [(x['s'], x['e']) for x in r['rows'].values() if x['w'] == 'on' and not x['why']]
    off = [(x['s'], x['e']) for x in r['rows'].values() if x['w'] == 'off' and not x['why']]
    secs = rb.cadence_seconds(arm)
    for lab, sp in (('ON', on), ('OFF', off)):
        c = cc.cadence_share(arm, sp, secs)
        notes.append(f'cadence {lab}: ' + (f'1X {c["1X"]:.2f} 2X {c["2X"]:.2f} 3X {c["3X"]:.2f} ({c["n"]} s)' if c else 'no OFXR cadence seconds'))
    return r


# ---------------------------------------------------------------------------------------------------- items
def r_abba(c, item, notes):
    names = ARMS_OF[item]
    arms = {n: (c.newest(item, n) or [None])[0] for n in names}
    used = [a for a in arms.values() if a]
    vname = names[0]
    if not arms[vname]:
        return 'NO DATA', used
    st, s, r, inval = judge_verdict_arm(arms[vname], vname, notes)
    if r.get('nr') and r['nr']['device_lost']:
        c.nr_lost.append((arms[vname], r['nr']))      # rev16: main() keeps the KILL through errors under rb2.nr_keep_through
    kill_extra = []
    if item == 'a1live':
        stop = [l.strip()[:140] for t, l in r['ck'] if _rf().CK_STOP_RX.search(l)]
        if stop:
            kill_extra.append(stop[0]); notes.append(f'worker stop / waiter gave up: {stop[0]}')
        on = [(x['s'], x['e']) for x in r['rows'].values() if x['w'] == 'on']
        w = [tuple(int(g) for g in m.groups()) for t, l in r['ck'] if any(a <= t <= b for a, b in on) for m in [WAIT_RX.search(l)] if m]
        if w:
            notes.append(f'latency sanity (ON windows): the render thread waited for the worker {sum(x[0] for x in w)} times, '
                         f'{sum(x[1] for x in w) / 1000.0:.1f} ms in all over {len(w)} s, longest {max(x[2] for x in w) / 1000.0:.1f} ms')
        else:
            notes.append('latency sanity: no worker wait line in the ON windows')
        arm = arms[vname]
        for v in ('0', '1'):
            png = os.path.join(arm, f'a1live_post_{v}.png')
            cap = [d for d in glob.glob(os.path.join(arm, 'tap', f'cap*_a1live_post_{v}')) if os.path.exists(os.path.join(d, 'done.txt'))]
            notes.append(f'post {v}: shot {"yes" if os.path.exists(png) else "MISSING"}, headset capture {"complete" if cap else "MISSING"}')
    ex, ex_notes, ex_err, ex_unres = exit_kill(c, arms[vname], vname)
    c.exit_kill = bool(ex)                      # rev4: main() reads it (crash errors, mission override)
    notes += [f'exit ({vname}): {x}' for x in ex_notes]      # review rev1 #14: the exit rule's notes are part of the read-out
    if ex:
        kill_extra.append(ex)
    if st is None:
        st = verdict_from(s, kill_extra)
        if r.get('nr') and st.startswith('NOT RESOLVED (too few pairs'):     # rev15: the DLSS 5 latch cut the start (block5 rule)
            st = 'NOT RESOLVED (too few pairs before the DLSS 5 latch)'
            notes.append(f'{s["n"]} clean pairs before the DLSS 5 latch at {r["nr"]["t"]:%H:%M:%S} ({r["nr"]["where"]}): under the minimum {MIN_PAIRS}: '
                         'NOT RESOLVED, the DLSS 5 latch cut the start')
        if ex_err and st != 'KILL':     # review rev1 #14: an exit rule that failed is no clean exit: not a GO / PASS
            notes.append(f'NOT RESOLVED: the exit rule (exitrule.judge) failed: {ex_err}; the statistics alone said {st}')
            st = f'NOT RESOLVED (exit rule failed: {ex_err[:80]})'
        elif ex_unres and st != 'KILL':
            why = '; '.join(ex_unres)
            notes.append(f'exit ({vname}) not proven clean ({why})' + (f': the statistics alone said {st}; capped at NOT RESOLVED (rev2: the exit rule is part of '
                                                                      'the verdict; exitrule rev1: the "DCS closed normally" note of the rig, a readable WER log '
                                                                      'and the start time)' if not st.startswith('NOT RESOLVED') else ''))
            if not st.startswith('NOT RESOLVED'):
                st = f'NOT RESOLVED (exit not proven clean: {why[:80]})'
    # review rev1 #13: a REPORT arm the rig aborted drops its report section only; the verdict arm stands on its own
    rep_bad = {n: e for n in names[1:] if arms.get(n) for _, e in rb.arm_errors([arms[n]])}
    for n, e in rep_bad.items():
        notes.append(f'--- {n} (REPORT): aborted by the rig ({e[:160]}): report section dropped, the {vname} verdict is unaffected ---')
    if item == 'a1live':
        # rev16 (the user's decision on review 14): the REPORT arm a1fg reads the DLSS 5 latch rule too (the lever is on there):
        # a device-lost latch inside its blocks is a KILL for a1live; when the rig aborted a1fg (its section dropped) the latch
        # is still read, and kept only under rb2.nr_keep_through (latch before the error, never over a VRAM error)
        fg, fname, fg_nr = (arms.get(names[1]), names[1], None) if len(names) > 1 else (None, None, None)
        if fg and fname in rep_bad:
            x = latch_of(fg, fname)
            if x and x['device_lost']:
                keep, kn = rb2.nr_keep_through(rb.arm_errors([fg]), [(fg, x)], c.a.dcs_logs or None)     # rev18: --dcs-logs
                notes += kn
                if keep:
                    fg_nr = x
                    notes += [f'(report arm {fname}, aborted) ' + rb2.nr_kill_note(x), f'kill ({fname}): ' + x['text']]
        elif fg:
            notes.append(f'--- {fname} (REPORT, pilot FG regime: headroom only) ---')
            x = report_headroom(fg, fname, notes)['nr']
            fg_nr = x if x and x['device_lost'] else None
        if fg_nr:
            c.nr_lost.append((fg, fg_nr))
            if not st.startswith('KILL'):
                notes.append(f'{fname}: the device-lost DLSS 5 latch inside its blocks is a KILL for {item} (the lever is on in {fname} too; '
                             f'rev16); the {vname} read-out alone said {st}')
                st = 'KILL'
        st += ' + PILOT CHECK (the pilot looks at a1live_post_0 / _1: shots and headset captures, same offsets)'
    if item == 'vbpin' and arms.get('vbpin_u') and 'vbpin_u' not in rep_bad:
        notes.append('--- vbpin_u (REPORT: not pinned; ON = spread only, OFF = S1 pack 272) ---')
        ru = report_headroom(arms['vbpin_u'], 'vbpin_u', notes)
        du = stats(diffs(ru, 'ft'))
        s1 = [x['ft'] for x in ru['rows'].values() if x['w'] == 'off' and not x['why'] and x['ft']]
        s2 = [x['ft'] for x in r['rows'].values() if x['w'] == 'off' and not x['why'] and x['ft']]
        if s1 and s2:
            notes.append(f'the pin alone (S2 pinned + pack - S1 unpinned + pack, ACROSS STARTS: launch variance not removed): '
                         f'{statistics.fmean(s2) - statistics.fmean(s1):+.3f} ms frame interval ({len(s2)} / {len(s1)} OFF windows)')
        if s['mean'] is not None and du['mean'] is not None:
            notes.append(f'difference of the in-start effects (pinned hook-out - unpinned spread-only): {s["mean"] - du["mean"]:+.3f} ms (REPORT)')
    if inval:
        notes += [f'INVALID: {x}' for x in inval]
    return st, used


def exit_kill(c, arm, name):
    """-> (kill reason or None, the exit rule's notes, error or None, unresolved reasons (rev2) or []). Review rev1 #14: the notes are kept in the read-out
    (the a1v open-log note was lost), and an exception in exitrule.judge is surfaced (the caller makes it NOT RESOLVED)
    instead of passing as a clean exit. rev9: name = the arm name (LEVERS); off = its exit lever (lever_at_exit, baseline),
    lever = the exit lever + its START_KEYS (before_lever: the before-lever check only)."""
    try:
        import exitrule
        j = exitrule.judge(arm, None, c.a.dcs_logs or None, run=c.a.run, off=exit_lever(LEVERS[name]),     # rev3: the DCS log folder is checked
                           lever=before_lever(name))
    except Exception as e:  # the exit rule is shared code under edit elsewhere: never let it break the read-out, but say it
        return None, [], f'{type(e).__name__}: {e}', []
    if j.get('verdict') == 'kill' and j.get('before', (False,))[0]:     # rev5: the crash came before the lever was switched on
        c.exit_before = j['before'][1]
        return None, [str(x) for x in (j.get('notes') or [])], None, []
    kill = ('exit rule: ' + '; '.join(j.get('kill') or [])[:200]) if j.get('verdict') == 'kill' else None
    unres = [str(x) for x in (j.get('unresolved') or ['exitrule: unresolved'])] if j.get('verdict') == 'unresolved' else []
    return kill, [str(x) for x in (j.get('notes') or [])], None, unres


def r_wrap(c, item, notes):
    rb3 = _rb3()
    if item == 'fardepth':
        it = {'name': 'fardepth', 'arms': [{'name': 'fardepth'}]}
        st, n, arms = rb3.r_fardepth(c, it)
    elif item == 'a2scout':
        it = {'name': 'a2scout', 'arms': [{'name': 'a2_scout'}]}
        st, n, arms = rb3.r_a2scout(c, it)
    else:
        it = {'name': 'a2slots', 'arms': [{'name': x} for x in ('a2_c1', 'a2_b1', 'a2_b2', 'a2_c2')]}
        st, n, arms = rb3.r_a2(c, it)
    notes += n
    return st, arms


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--item', required=True, choices=ITEMS)
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ')
    ap.add_argument('--plan', default=os.path.join(HERE, 'planREFLY.json'))
    ap.add_argument('--heavy-mission', default='')
    ap.add_argument('--judder', default='')
    ap.add_argument('--step0', default='')     # fable 2026-12-09: a2scout's free-cadence model (rb3.a2_scout_model)
    ap.add_argument('--fdref', default='')     # fable 2026-12-09: fardepth's mask-off reference start (rb3.fd_pair, "fdpair", veto only)
    ap.add_argument('--scout-run', default='')  # rev14: a2slots' model check reads the a2scout start of this round
    ap.add_argument('--substitute', default='')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))   # rev3: passed to exitrule
    ap.add_argument('--out', default='')
    a = ap.parse_args(argv)
    a.out = a.out or os.path.join(a.run, f'readout-refly-{a.item}.md')
    c = rb2.Ctx2(a)
    c.exit_kill = None
    c.exit_before = None
    c.posthoc = None            # rev14: rb3 sets 'scout2' / 'fdpair' when that post-hoc rule decided the verdict
    c.nr_lost = []              # rev16: [(arm, latch)] of a device-lost DLSS 5 latch KILL (a1v, a1fg)
    notes = []
    try:
        if a.item in ARMS_OF:
            st, arms = r_abba(c, a.item, notes)
        else:
            st, arms = r_wrap(c, a.item, notes)
        st_rule = st                # rev14: the post-hoc rule is named only while its verdict stands
    except Exception as e:      # odd data must still give a file
        st, arms = 'ERROR', []
        c.posthoc = None
        notes.append(f'{type(e).__name__}: {e}')
    own = [y for n in ARMS_OF.get(a.item, ()) for y in c.newest(a.item, n)]
    # review rev1 #13: only a VERDICT arm's abort decides the status; a REPORT arm's abort (a1fg, vbpin_u) drops its report
    # section (r_abba) and is listed here
    report = {y for n in ARMS_OF.get(a.item, ()) if not LEVERS[n]['verdict'] for y in c.newest(a.item, n)}
    errs = rb.arm_errors(sorted(set(arms) | set(own)))
    verr = [x for x in errs if x[0] not in report]
    mis_why = []
    if a.heavy_mission:
        for arm in sorted(set(arms) | set(own)):
            if not any(os.path.basename(arm).startswith(f'{a.item}_{h}_') for h in HEAVY_ARMS):
                continue
            flown = next((m.group(1).strip() for l in rb.lines(os.path.join(arm, 'dcs.log')) for m in [re.search(r'Dispatcher \(Main\): loadMission (.+)$', l)] if m), '')
            if not flown:           # rev5 (item 6): as block5 / water (r4.mission_check): no mission line is no proof of the mission
                mis_why.append(f'{os.path.basename(arm)}: no "loadMission" line in dcs.log' if os.path.exists(os.path.join(arm, 'dcs.log'))
                               else f'{os.path.basename(arm)}: no dcs.log')
            elif os.path.basename(flown).lower() != os.path.basename(a.heavy_mission).lower():
                mis_why.append(f'{os.path.basename(arm)} flew {os.path.basename(flown)}, not the heavy mission')
    # rev4 (review 3 item 1): the verdict arm's crash / not-running rig errors and a mission mismatch pass to its exit verdict
    import exitrule as er
    block, passed = er.split_rig_errors(verr, c.a.dcs_logs or None)
    kill = False
    varm = (c.newest(a.item, ARMS_OF[a.item][0]) or [None])[0] if a.item in ARMS_OF else None
    if varm and not block and (passed or mis_why):
        if c.exit_kill is None and not c.exit_before:     # the read-out stopped before the exit: read it now
            kx, kn, ke, _ = exit_kill(c, varm, ARMS_OF[a.item][0])
            c.exit_kill = bool(kx)
            if kx:
                notes += [f'exit ({ARMS_OF[a.item][0]}): {x}' for x in kn] + [kx]
            elif c.exit_before:
                notes += [f'exit ({ARMS_OF[a.item][0]}): {x}' for x in kn]
            elif ke:
                notes.append(f'exit rule failed ({ke}): the rig\'s errors keep their NO DATA')
        kill = bool(c.exit_kill)
    before = bool(c.exit_before) and not block and not kill
    if kill and not st.startswith('KILL'):
        notes.append(f'bad exit: the exit rule says kill (rev4: read through the rig\'s crash error / the mission line); the read-out alone said {st}')
        st = 'KILL'
    through = (kill or before) and bool(passed)
    shown = dict(passed + block) if through else {}
    for arm, e in errs:
        if arm in report:
            notes.insert(0, f'arm {os.path.basename(arm)} aborted by the rig: {e[:200]} (REPORT arm: its section dropped, the verdict stands)')
        else:
            notes.insert(0, f'arm {os.path.basename(arm)}: the rig reports "{shown.get(arm, e)[:260]}": read through to its exit (rev4/rev5: a crash is judged, not NO DATA)'
                         if through else f'arm {os.path.basename(arm)} aborted by the rig: {e[:200]}')
    # rev16: a device-lost DLSS 5 latch KILL stands through the verdict arm's errors only under rb2.nr_keep_through
    if not through and not rb2.nr_kill_through(st, verr, notes, c.nr_lost, c.a.dcs_logs or None):     # rev18: --dcs-logs
        st = rb.aborted_status(st, verr, notes)
        for arm, e in block:
            if '[rev5: no hard evidence' in e:
                notes.insert(0, f'arm {os.path.basename(arm)}: {e[e.index("[rev5"):][:200]}')
    for why in mis_why:
        if kill:
            notes.insert(0, why + ' (not applied: the exit verdict is a KILL, rev4)')
        elif before:
            notes.insert(0, why + ' (not applied: crashed before the lever was switched, rev5)')
        else:
            notes.insert(0, why); st = 'NO DATA'
    if before:
        notes.insert(0, er.before_note(c.exit_before))
        st = er.BEFORE_STATUS
    notes += [rb.arm_info(x) + ' (whole arm)' for x in sorted(set(arms))]
    notes += list(dict.fromkeys(c.older))
    if c.posthoc and st != locals().get('st_rule'):
        notes.append(f'post-hoc rule {c.posthoc} gave {locals().get("st_rule")}; the final verdict {st} comes from the rules after it')
        c.posthoc = None
    md = [f'# Read-out refly {a.item}: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_refly.py (criteria pre-registered in its docstring).', '',
          f'**Verdict: {st}**', ''] + ([f'post-hoc rule: {c.posthoc}', ''] if c.posthoc else []) + [f'Arm folders: {", ".join(os.path.basename(x) for x in sorted(set(arms))) or "none"}', '']
    md += [('- ' + n) if not str(n).startswith('|') else n for n in notes if n] + ['']
    with open(a.out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(os.path.dirname(a.out), f'readout-refly-{a.item}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': a.item, 'verdict': st, **({'posthoc': c.posthoc} if c.posthoc else {}), 'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print(f'VERDICT {a.item}: {st}')
    print('wrote', a.out)
    return 0


# ---------------------------------------------------------------------------------------------------- --early
def early_check(argv):
    import early
    a = early.args(argv)
    if a.item in ('a2scout', 'a2slots'):
        return _rb3().early_check(argv)
    arm, name, item = a.arm, a.arm_name, a.item
    probs, info = early.common(arm, a.min_fps)
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    if item == 'fardepth':
        return early.finish(probs + fd_early(arm, tl, info), info)
    if name not in LEVERS or LEVERS[name]['item'] != item:
        return early.finish(probs + [f'arm name {name!r} is not an arm of {item}'], info)
    lv = LEVERS[name]
    if lv['verdict']:
        cp, ci = cc.cap_check(arm, tl)
        info.append(ci)
        if cp:
            probs.append(cp)
        p, i2, _ = aa_check(arm, tl, closed_only=True)
        info.append(i2)
        if p:
            probs.append(p)
    if lv['cpu']:
        sp = [(s, e) for s, e in aa_spans(arm) if (e - s).total_seconds() >= 15]
        sh, n = cpu_share(tl, sp)
        if sh is not None and n >= cc.MIN_LINES and sh < CPU_SHARE_MIN:
            probs.append(f'not CPU-bound: the CPU share of the A/A perf verdict seconds is {sh:.2f} of {n} s (need >= {CPU_SHARE_MIN:.2f}): '
                         'the CPU lever cannot show in this regime')
        else:
            info.append(f'CPU share {f3(sh, 2, False)} of {n} A/A s')
    ck = cheeky(arm, name)
    bl = [b for b in blocks_of(arm) if (b[3] - b[2]).total_seconds() >= early.MIN_WIN_S]   # closed by the snapshot ("early-now")
    if not bl:
        probs.append('no closed "block k" window yet: the switches cannot be checked')
    bp, bn = check_blocks(arm, name, tl, ck, bl)
    probs += bp
    info += bn + [f'{len(bl)} closed block(s) checked']
    return early.finish(probs, info)


def fd_early(arm, tl, info):
    rb3 = _rb3()
    probs = []
    ls = [l for _, l in tl if 'far depth:' in l]
    if not any('far depth: overlay mask on (FarDepthOverlayMask=1)' in l for l in ls):
        probs.append('no "far depth: overlay mask on (FarDepthOverlayMask=1)" line: the mask is not on')
    fr = [int(m.group(1)) for l in ls for m in [re.search(r'far depth: frames (\d+)', l)] if m]
    if fr and max(fr) == 0:
        probs.append('Far depth idle (frames 0): the mask is not exercised')
    import early
    run = early.run_dir(arm)
    caps = [d for d in sorted(glob.glob(os.path.join(run, 'tap', 'cap*_hud1'))) if os.path.exists(os.path.join(d, 'done.txt'))]
    if not caps:
        return probs + ['capture 1 (hud1) has no complete headset capture (tap\\capNN_hud1\\done.txt)']
    at = dt.datetime.fromtimestamp(os.path.getmtime(os.path.join(caps[-1], 'done.txt')))
    cov = rb3.qv_coverage(arm)
    line = next(((t, pct, n) for t, pct, n in cov if at <= t <= at + dt.timedelta(seconds=QV_WAIT_S)), None)
    if line is None:
        probs.append(f'no Quad Views overlay coverage line within {QV_WAIT_S:.0f} s after capture 1 ({at:%H:%M:%S}; '
                     f'{len(cov)} line(s) in {os.path.basename(rb3.qv_log(arm) or "no qv log")}): whether the HUD is in a focus view cannot be read')
    elif line[2] <= 0 or line[1] < FD_ABORT_PCT:
        probs.append(f'HUD not in a focus view at capture 1: overlays drew {line[1]:.2f} % of the focus view ({line[2]} samples, line {line[0]:%H:%M:%S}; '
                     f'need >= {FD_ABORT_PCT} %): the captures cannot show the mask on the HUD')
    else:
        info.append(f'capture 1 at {at:%H:%M:%S}: overlays {line[1]:.2f} % of the focus view (HUD in focus)')
    return probs


if __name__ == '__main__':
    sys.exit(main())
