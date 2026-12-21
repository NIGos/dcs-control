"""readout_govfg.py: queue Q35 (docs/MEASUREMENTS.md), "Governor stage 2 under FG": does the governor's stage 2 (both
recorders' helper lists off) give DCS's GPU a shorter frame where frame generation caps the frame rate? On DCS 2.9.33 and
the r12 package (cand-r12d or later).

  py -3 -I readout_govfg.py --run <round> [--engine-dir <live folder>] [--repo <checkout>] [--heavy-mission <name>]
                            [--dcs-logs <folder>]
  py -3 -I readout_govfg.py --early --arm <run>\\early --item govfg --arm-name gs2 [--engine-dir <live folder>]

The windows are read with readout_refly.py's engine (read_arm, check_blocks, stats), imported unchanged from the live
folder, as readout_pboost.py does; the rule below is this reader's own because the engine's verdict is on the frame
interval, which frame generation caps (MEASUREMENTS line 33: an FG-on flight judges margin and FG-specific checks only).
Writes <round>\\readout-govfg.md / .json ({"item", "verdict", "pairs", "gbusy"}). Exit 0 with any verdict, 2 on bad
arguments.

PRE-REGISTERED (written 2026-12-12, before any flight of this item; not to be changed after a flight; amendments only as
dated paragraphs written before the flight they apply to).

Why: the 12-03 / 12-06 evidence (perf-ground GROUND.md, final audit B4) met the pass rule (G-buffer + cascade GPU -0.295
+-0.062 ms, RT +1.9 ms) but never showed the effect on the frame, and the live governor oscillated 0 -> 1 -> 2 every
~45 s at 2X (fixed since by the reach check, gov.h kFar). Q35 asks the frame-level question with the stage FORCED, so the
governor's own dynamics cannot blur it.

The lever (gov.h ForStage, perf_mon.h SetStage): stage 2 = [Model] ShadowRecorderSplit 0 and GBufferRecorderHelpers 0
(the shipped stage 0: 0xf and 2). Both keys are read again on every ini reload and applied (config_load.inc ->
ApplyShadowRecorder / ApplyGBufferRecorder), so a live write reaches the same state the governor's SetStage does.

The start (rig script fly-r12-govfg.ps1, arm folder rig\\govfg_gs2_<MMdd-HHmm>_<on|off>): heavy_germany_f4.miz, the
pilot's FG regime (OFXR adaptive 2X / 3X, the pilot's DLSS 5 and foveated DLSS), HoldPose, F2 15 s / F1 10 s lead, the
start keys of block5\\cum_heavy.json, [Governor] Enabled 0 at load (the stage is forced, never governed), [Model]
ShadowRecorderSplit 0xf and GBufferRecorderHelpers 2 at load (OFF). Settle 20 s; A/A "aa 1" / "aa 2" 2 x 45 s in OFF;
24 x 40 s ABBA (off on on off on off off on, x3), both keys written in one engineini step at every switch (ON 0 / 0, OFF
0xf / 2); OFF; "end". 12 pairs. ~24 min with load and exit.

Validity (INVALID on any; never a NO-GO):
  V1 FG regime: OFXR's cadence seconds (adaptive_throughput result=6) over the A/A show >= 0.80 of the frames at 2X or
     3X; else "not in the FG regime". No cadence record at all: NO DATA (OFXR logging off).
  V2 A/A on the primary endpoint: |gbusy(aa 2) - gbusy(aa 1)| <= 0.50 ms (DCS GPU busy ms per frame, capcheck
     block_headroom); both A/A windows clean (rb2.dirty) with >= 3 perf lines.
  V3 switches: every switch has its "ini reloaded" line for BOTH keys within 10 s of its mark (Model.ShadowRecorderSplit
     and Model.GBufferRecorderHelpers to the planned values); block 1 included.
  V4 forced, not governed: no "governor: on (", "-> stage", "governor: cadence ... ->" line after the load (Enabled 0
     holds); a perf line with governor != 0 makes its window dirty (rb2.dirty, as in every ABBA).
  V5 no recorder latch inside the blocks ("shadow recorder: ... for this session", "gbuffer recorder: disabled for this
     session"): the ON state is then not stage 2; INVALID.
  V6 clean exit: the rig's steps.log says "<arm> DCS closed normally"; else NOT RESOLVED (exit not proven clean).
Pairs: the engine's (1,2), (3,4), ...; a pair counts when both windows are clean (rb2.dirty, >= 3 perf lines).
Primary endpoint: d = gbusy ON - OFF per clean pair (ms per DCS frame), one-sided 95 % t, at least 8 clean pairs:
  GPU GO       upper < 0: "stage 2 shortens DCS's GPU frame under FG by <mean> ms [CI]" (margin, not a frame-interval
               gain). Q35 closes; the governor's stage 2 keeps its place.
  GPU KILL     lower > 0: stage 2 lengthens the GPU frame under FG; proposing the cadence governor off (CadenceGpuPct 0)
               to the pilot. Q35 closes.
  NOT RESOLVED with >= 8 clean pairs: "no GPU saving shown at frame level under FG" (the pass-rule gain does not reach the
               frame); Q35 closes with the governor's cadence steps proposed off (no gain to trade for +RT).
  NOT RESOLVED (too few pairs), INVALID, NO DATA: no verdict, Q35 stays queued with the run folder.
Secondary (REPORT, never a verdict): render thread ms/frame ON - OFF (expected +, GROUND: +0.3..+1.9), ft p95, cadence
share 1X / 2X / 3X ON vs OFF, the frame interval (capped: judges nothing).
--early ABORTs (exit 3): the engine's early check (FLY, perf, closed blocks' confirmation of GBufferRecorderHelpers) plus
a governor stage line or a recorder latch.

AMENDMENT 2026-12-14 evening (test audit; labelled; no limit changed): a verdict also needs the shared start proof
(readout_verify2933.unproven): flying, the planned mission in dcs.log, no rig error in run.json, exitrule clean / report.
Without it: NOT RESOLVED. --heavy-mission was accepted and never read.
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
ITEM, ARM = 'govfg', 'gs2'
ENGINE_REL = os.path.join('artifacts', 'fable-audit-2026-12-07', 'live')
ON = {'ShadowRecorderSplit': 0x0, 'GBufferRecorderHelpers': 0}
OFF = {'ShadowRecorderSplit': 0xf, 'GBufferRecorderHelpers': 2}
FG_SHARE_MIN = 0.80
AA_LIMIT_GBUSY_MS = 0.50
CONFIRM_S = 10.0
RELOAD_RX = re.compile(r'ini reloaded at [^,]*, keys changed(?: \(cont\.\))?: (.*)$')
KEYCH_RX = re.compile(r'\bModel\.(ShadowRecorderSplit|GBufferRecorderHelpers) (\S+)->(\S+?)(?=,| \(|$)')
GOV_RX = re.compile(r'governor: on \(|governor: .*-> stage \d|governor: cadence .*->')
LATCH_RX = re.compile(r'shadow recorder: .*for this session|gbuffer recorder: disabled for this session')


def ival(x):
    try:
        return int(str(x).strip(), 0)
    except ValueError:
        return None


def key_state(tl, until):
    """{key: value} after the last reload of each key at or before until (the load values before any reload)."""
    st = dict(OFF)
    for t, l in tl:
        if t > until:
            break
        m = RELOAD_RX.search(l)
        if m:
            for k, _, b in KEYCH_RX.findall(m.group(1)):
                st[k] = ival(b)
    return st


def eng(tl, s, e):
    """(engaged, evidence): planned values held through [s, e] (no reload of the keys inside)."""
    at = key_state(tl, s)
    inside = [l for t, l in tl if s < t <= e and RELOAD_RX.search(l) and KEYCH_RX.search(l)]
    on = at == ON and not inside
    ev = 'ShadowRecorderSplit 0x%x, GBufferRecorderHelpers %s at the window start%s' % (
        at['ShadowRecorderSplit'] or 0, at['GBufferRecorderHelpers'], '; changed inside' if inside else '')
    return on, ev


def confirmed_both(tl, mark, want):
    """The keys of want without a reload line to their value within CONFIRM_S of mark (either side)."""
    lo, hi = mark - dt.timedelta(seconds=CONFIRM_S), mark + dt.timedelta(seconds=CONFIRM_S)
    seen = {}
    for t, l in tl:
        if lo <= t <= hi:
            m = RELOAD_RX.search(l)
            if m:
                for k, _, b in KEYCH_RX.findall(m.group(1)):
                    seen.setdefault(k, set()).add(ival(b))
    return [k for k, v in want.items() if v not in seen.get(k, set())]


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
    rr.LEVERS[ARM] = dict(item=ITEM, section='Model', key='GBufferRecorderHelpers', on='0', off='2', ini='engine',
                          default='2', verdict=False, cpu=False)
    rr.ARMS_OF[ITEM] = (ARM,)
    rr.START_KEYS[ARM] = dict(rr._PIN_SPREAD)
    if ITEM not in rr.ITEMS:
        rr.ITEMS = tuple(rr.ITEMS) + (ITEM,)
    if getattr(rr, '_govfg_bound', False):
        return
    rr._govfg_bound = True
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
    import readout_block2 as rb2  # noqa: E402
    import readout_refly as rr    # noqa: E402
    import capcheck as cc         # noqa: E402
    bind(rr)
    return rb, rb2, rr, cc


def arm_dir(run):
    rig = os.path.join(run, 'rig')
    rx = re.compile(rf'^{ITEM}_{ARM}_\d{{4}}-\d{{4}}_(on|off)$')
    f = sorted((os.path.join(rig, d) for d in (os.listdir(rig) if os.path.isdir(rig) else []) if rx.match(d)), reverse=True)
    return f[0] if f else None


def clean_exit(run, arm):
    p = os.path.join(run, 'rig', 'steps.log')
    if not os.path.isfile(p):
        return False
    name = os.path.basename(arm)
    with open(p, encoding='utf-8', errors='replace') as fh:
        return any(name in l and 'DCS closed normally' in l for l in fh)


def not_proven(run, arm, mission, dcs_logs):
    if not clean_exit(run, arm):
        return 'exit not proven clean'
    import readout_verify2933 as v33
    return v33.unproven(arm, run, dcs_logs, mission)


def judge(rb, rb2, rr, cc, run, arm, mission='', dcs_logs=None):
    """(verdict, notes, numbers)."""
    notes, num = [], {}
    r = rr.read_arm(arm, ARM)
    tl = r['tl']
    secs = rb.cadence_seconds(arm)
    aa = rr.aa_spans(arm)
    if len(aa) < 2:
        return 'NO DATA', ['A/A windows missing'], num
    # V1 FG regime
    c = cc.cadence_share(arm, aa, secs)
    if not c:
        return 'NO DATA', ['V1: no OFXR cadence record (adaptive_throughput result=6) in the A/A: OFXR logging off?'], num
    fg = c['2X'] + c['3X']
    notes.append('V1 FG regime: A/A cadence 1X %.2f 2X %.2f 3X %.2f (%d s); 2X + 3X %.2f (need >= %.2f)'
                 % (c['1X'], c['2X'], c['3X'], c['n'], fg, FG_SHARE_MIN))
    problems = []
    if fg < FG_SHARE_MIN:
        problems.append('V1: not in the FG regime')
    # V2 A/A on gbusy
    g = []
    for s, e in aa[:2]:
        hr = cc.block_headroom(tl, s, e)
        why = rb2.dirty(tl, s, e, arm, s)
        if why or hr['gbusy'] is None or hr['n'] < rr.MIN_PERF:
            problems.append('V2: A/A window not usable (%s)' % ('; '.join(why) if why else '%d perf lines' % hr['n']))
            break
        g.append(hr['gbusy'])
    if len(g) == 2:
        notes.append('V2 A/A DCS GPU busy %.2f / %.2f ms per frame (diff %+.2f, limit %.2f)' % (g[0], g[1], g[1] - g[0], AA_LIMIT_GBUSY_MS))
        if abs(g[1] - g[0]) > AA_LIMIT_GBUSY_MS:
            problems.append('V2: A/A disagrees on DCS GPU busy')
    # V3 switches (both keys), V5 latch
    prev = 'off'
    for k, w, s, e, m in r['blocks']:
        if w != prev:
            miss = confirmed_both(tl, m, ON if w == 'on' else OFF)
            if miss:
                problems.append('V3: block %d: switch of %s not confirmed within %.0f s of %s' % (k, ', '.join(miss), CONFIRM_S, m.strftime('%H:%M:%S')))
        prev = w
    bp, bn = rr.check_blocks(arm, ARM, tl, r['ck'], r['blocks'])
    problems += ['V3: ' + x for x in bp if 'not engaged' in x or 'engaged' in x]
    notes += bn
    if r['blocks']:
        s0, e0 = r['blocks'][0][4], max(b[3] for b in r['blocks'])
        lt = next(((t, l.strip()) for t, l in tl if s0 <= t <= e0 and LATCH_RX.search(l)), None)
        if lt:
            problems.append('V5: recorder latch inside the blocks (%s %s)' % (lt[0].strftime('%H:%M:%S'), lt[1][:140]))
    # V4 forced, not governed
    gv = next((l.strip() for t, l in tl if GOV_RX.search(l)), None)
    if gv:
        problems.append('V4: the governor acted (%s): the stage was not forced' % gv[:140])
    if problems:
        return 'INVALID', notes + problems, num
    # primary
    st = rr.stats(rr.diffs(r, 'gbusy'))
    num['gbusy'] = st
    notes.append('primary DCS GPU busy ms per frame ON - OFF: mean %s, one-sided 95 %% [%s, %s] (%d clean pairs)'
                 % (rr.f3(st['mean']), rr.f3(st['dn']), rr.f3(st['up']), st['n']))
    for f, lab in (('rt', 'render thread ms/frame'), ('p95', 'ft p95 ms'), ('ft', 'frame interval ms (capped: judges nothing)')):
        s2 = rr.stats(rr.diffs(r, f))
        num[f] = s2
        notes.append('REPORT %s ON - OFF: mean %s [%s, %s] (%d pairs)' % (lab, rr.f3(s2['mean'], 2), rr.f3(s2['dn'], 2), rr.f3(s2['up'], 2), s2['n']))
    for lab, w in (('ON', 'on'), ('OFF', 'off')):
        sp = [(x['s'], x['e']) for x in r['rows'].values() if x['w'] == w and not x['why']]
        cs = cc.cadence_share(arm, sp, secs)
        notes.append('REPORT cadence %s: %s' % (lab, '1X %.2f 2X %.2f 3X %.2f (%d s)' % (cs['1X'], cs['2X'], cs['3X'], cs['n']) if cs else 'no records'))
    why = not_proven(run, arm, mission, dcs_logs)
    if why:
        return f'NOT RESOLVED ({why[:160]})', notes, num
    if st['n'] < rr.MIN_PAIRS:
        return 'NOT RESOLVED (too few pairs)', notes, num
    if st['dn'] is not None and st['dn'] > 0:
        return 'GPU KILL (stage 2 lengthens the GPU frame under FG; propose the cadence governor off)', notes, num
    if st['up'] is not None and st['up'] < 0:
        return 'GPU GO (stage 2 shortens DCS\'s GPU frame under FG by %.3f ms; margin, not a frame-interval gain)' % -st['mean'], notes, num
    return 'NOT RESOLVED (no GPU saving shown at frame level under FG; Q35 closes, cadence steps proposed off)', notes, num


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    pre = argparse.ArgumentParser(add_help=False)
    pre.add_argument('--engine-dir', default='')
    p0, rest = pre.parse_known_args(argv)
    if '--early' in rest:
        rb, rb2, rr, cc = load_engine(p0.engine_dir)
        import early
        return early.guarded(lambda x: early_check(rb, rr, x), rest)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--repo', default='')
    ap.add_argument('--heavy-mission', default='heavy_germany_f4.miz')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(rest)
    if not os.path.isdir(a.run):
        print('no such folder: %s' % a.run)
        return 2
    rb, rb2, rr, cc = load_engine(p0.engine_dir)
    arm = arm_dir(a.run)
    if not arm:
        verdict, notes, num = 'NO DATA', ['no rig\\%s_%s_* arm folder' % (ITEM, ARM)], {}
    else:
        try:
            verdict, notes, num = judge(rb, rb2, rr, cc, a.run, arm, mission=a.heavy_mission, dcs_logs=a.dcs_logs)
        except Exception as x:   # a read that breaks is no verdict
            verdict, notes, num = 'NO DATA', ['read failed: %s: %s' % (type(x).__name__, x)], {}
    md = ['# Read-out Q35 governor stage 2 under FG: %s' % os.path.basename(os.path.normpath(a.run)), '',
          'Written %s by readout_govfg.py (criteria pre-registered in its docstring).' % dt.datetime.now().strftime('%Y-%m-%d %H:%M'),
          '', '**Verdict: %s**' % verdict, '', 'Arm: %s' % (os.path.basename(arm) if arm else 'none'), ''] + ['- %s' % n for n in notes]
    with open(os.path.join(a.run, 'readout-%s.md' % ITEM), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    g = num.get('gbusy') or {}
    with open(os.path.join(a.run, 'readout-%s.json' % ITEM), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': verdict, 'pairs': g.get('n'), 'gbusy': {k: g.get(k) for k in ('mean', 'dn', 'up')},
                   'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print('VERDICT %s: %s' % (ITEM, verdict))
    return 0


def early_check(rb, rr, argv):
    import early
    a = early.args(argv)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    bad = [l.strip()[:160] for t, l in tl if GOV_RX.search(l) or LATCH_RX.search(l)]
    if bad:
        return early.finish(['governor acted or a recorder latched: %s' % bad[0]], [])
    return rr.early_check(argv)


if __name__ == '__main__':
    sys.exit(main())
