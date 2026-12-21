"""readout_fdmask.py: queue Q? (docs/MEASUREMENTS.md, "Far depth overlay mask, GPU A/B"; numbered at merge), audit
2026-12-14 PART2 F1: does Far depth's R8 overlay mask ([Perception] FarDepthOverlayMask=1, post read in place) shorten
DCS's GPU frame against the shipped HDR pair (0), under the pilot's FG regime, where the GPU limits? On DCS 2.9.33 and an
r12 package that carries Quad Views patch 0043 (the focus views wanted only while Far depth is on: without it nothing
changes here, Far depth stays on through the whole start).

  py -3 -I readout_fdmask.py --run <round> [--engine-dir <live folder>] [--repo <checkout>] [--dcs-logs <folder>]
  py -3 -I readout_fdmask.py --early --arm <run>\\early --item fdmask --arm-name fdm [--engine-dir <live folder>]

The windows are read with readout_refly.py's engine (read_arm, check_blocks, stats, diffs), imported unchanged from the
live folder, as readout_govfg.py does (its structure copied); the rule below is this reader's own: the engine's verdict is
on the frame interval, which frame generation caps. Writes <round>\\readout-fdmask.md / .json ({"item", "verdict",
"pairs", "gbusy", "vram"}). Exit 0 with any verdict, 2 on bad arguments.

PRE-REGISTERED (written 2026-12-14, before any flight of this item; not to be changed after a flight; amendments only as
dated paragraphs written before the flight they apply to).

Why: the mask passed live twice as a function (12-05 LIVE_CHECKS #7: 4289 / 4289 pushes, 0 differences, HUD sharp in the
captures; 12-09 fardepth start: runs 21856, failed 0, coverage 0.91 % = the pair's 0.91 %), never as a cost. The audit's
estimate is -0.08 to -0.25 ms of GPU per frame and about -105 MB of VRAM, worth something only where the GPU limits: the
pilot's FG regime (GPU about 95 %). The pilot's headset look at the HUD (queue Q18, "far depth PILOT CHECK") is NOT this
item: it stays with the pilot and this read-out does not replace it.

The lever: [Perception] FarDepthOverlayMask, read again on every ini reload (12-05: "ini reloaded ... FarDepthOverlayMask
0->1" -> "HDR copies remade: ... format 9 -> ... format 61"). ON 1, OFF 0. FarDepthMaskPostInPlace stays at its default 1.

The start (fly-r12-fdmask.ps1, arm folder rig\\fdmask_fdm_<MMdd-HHmm>_<on|off>): census_germany_low.miz (the F-16 HUD
scene of the 12-05 / 12-09 Far depth starts), the pilot's FG regime (OFXR adaptive, the pilot's DLSS / foveated DLSS),
Far depth on (the profile's quadFarDepth), simulated head and gaze fixed at the centre (the HUD in the focus views),
HoldPose, F2 15 s / F1 10 s lead, the start keys of block5\\cum_heavy.json, [Governor] Enabled 0 (no recorder stage
change inside the blocks), [Perception] FarDepthOverlayMask 0 at load (OFF). Settle 20 s; A/A "aa 1" / "aa 2" 2 x 45 s in
OFF; 24 x 40 s ABBA (off on on off on off off on, x3), the key written in one engineini step at every switch; OFF; "end".
12 pairs, ~25 min with load and exit.

Validity (INVALID on any; never a NO-GO):
  V1 FG regime: OFXR's cadence seconds (adaptive_throughput result=6) over the A/A show >= 0.80 of the frames at 2X or 3X;
     else "not in the FG regime". No cadence record: NO DATA (OFXR logging off).
  V2 A/A on the primary endpoint: |gbusy(aa 2) - gbusy(aa 1)| <= 0.50 ms; both A/A windows clean (rb2.dirty), >= 3 perf
     lines each.
  V3 switches: every switch has its "ini reloaded ... Perception.FarDepthOverlayMask a->b" line to the planned value
     within 10 s of its mark; the engine's engagement per window (the key's state at the window start, no change inside).
  V4 the mask ran: no "far depth: overlay mask unavailable" line; the last "far depth: overlay mask on|off: runs R, failed
     F, without its shader N" line after the first ON block has R > 0, F = 0, N = 0.
  V5 Far depth active: Quad Views' 30 s "DCSVR Far depth: N frames, W warped" lines inside the blocks: at least one, and W
     > 0 in every one (Far depth off, nothing to compare).
  V6 governor quiet: no "governor: on (", "-> stage", "governor: cadence ... ->" line after the load.
  V7 clean exit: the rig's steps.log says "<arm> DCS closed normally"; else NOT RESOLVED (exit not proven clean).
Exactness veto (NO-GO, read before the primary; never a GO by itself):
  X1 Quad Views' cumulative "coverage N" reject count (its 30 s line) rises between the first and the last line inside
     the blocks: NO-GO (a coverage the layer refused).
  X2 Over the 30 s Quad Views lines that lie wholly inside one same-state stretch of two blocks ("on on" / "off off",
     from the first mark + SETTLE_S to the second block's end), with >= 15 samples and the HUD in the focus view (>= 0.25 %
     in both states): |mean ON - mean OFF| of "% of the focus view drawn by overlays" > 0.15 points -> NO-GO (the
     limit of readout_block3's fdpair). Fewer than one such line per state: a note ("not compared"), no veto.
Pairs: the engine's (1,2), (3,4), ...; a pair counts when both windows are clean (rb2.dirty, >= 3 perf lines).
Primary endpoint: d = gbusy ON - OFF per clean pair (DCS GPU busy ms per frame, capcheck block_headroom), one-sided 95 %
t, at least 8 clean pairs:
  GO          upper < 0: "the mask shortens DCS's GPU frame by <mean> ms": FarDepthOverlayMask defaults to 1 wherever Far
              depth is on (module default and the app's writer), after the pilot's Q18 HUD look.
  PASS        upper < +NI_GBUSY_MS (0.10 ms) and the VRAM REPORT shows ON below OFF: non-inferior on GPU with the VRAM
              saving; the same default change (an exact lever ships, small exact fixes add up), after Q18.
  KILL        lower > 0: the mask costs GPU in this regime; the default stays 0.
  NOT RESOLVED (>= 8 pairs, else "too few pairs"): no default change on this start.
Secondary (REPORT, never a verdict): VRAM (the module's " vram: DCS uses X of Y MB" lines, mean over the clean ON / OFF
windows; VramIntervalSec 10), render thread ms/frame, ft p95, cadence 1X / 2X / 3X ON vs OFF, the frame interval
(capped: judges nothing).
AMENDMENT 2026-12-14 14:35 (before the re-flight it applies to): the first flight (20261214-1400) was INVALID by V2: the
A/A DCS GPU busy differed by 0.65 ms while OFXR moved between 2X (0.75) and 3X (0.25), and the GPU time per DCS frame
follows the cadence. The re-flight runs with FG OFF, uncapped (--regime fgoff; fly-r12-fdmask.ps1 -FgOff), which removes
that term: the mask's work is the engine's and Quad Views' own, the same with or without frame generation. V1 becomes: no
OFXR cadence record in the A/A, or 2X + 3X <= 0.02. Every other rule, limit and the primary endpoint are unchanged; a GO or
PASS names the regime. No pair of the INVALID flight was read (the reader stops before the pairs).
--early ABORTs (exit 3): the engine's early check (FLY, perf, closed blocks' confirmation), an "overlay mask unavailable"
or a governor stage line.

AMENDMENT 2026-12-14 evening (test audit; labelled; no limit changed): a verdict also needs the shared start proof
(readout_verify2933.unproven): flying, the planned mission in dcs.log, no rig error in run.json, exitrule clean / report.
Without it: NOT RESOLVED. --heavy-mission was accepted and never read.
X1: a coverage count that falls (Quad Views' log restarted) counts from 0 again, it is not "no rejects". V5: the 30 s lines
must cover at least half of the blocks' time, one line proved nothing about the rest.
"""
import argparse
import datetime as dt
import json
import os
import re
import statistics
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

HERE = os.path.dirname(os.path.abspath(__file__))
ITEM, ARM = 'fdmask', 'fdm'
ENGINE_REL = os.path.join('artifacts', 'fable-audit-2026-12-07', 'live')
KEY = 'FarDepthOverlayMask'
ON, OFF = 1, 0
FG_SHARE_MIN = 0.80
FG_OFF_MAX = 0.02
AA_LIMIT_GBUSY_MS = 0.50
NI_GBUSY_MS = 0.10
CONFIRM_S = 10.0
SETTLE_S = 8.0
COV_BAD = 0.15
COV_SAMPLES = 15
HUD_PCT = 0.25
QV_SPAN_S = 30.0
RELOAD_RX = re.compile(r'ini reloaded at [^,]*, keys changed(?: \(cont\.\))?: (.*)$')
KEYCH_RX = re.compile(r'\bPerception\.FarDepthOverlayMask (\S+)->(\S+?)(?=,| \(|$)')
GOV_RX = re.compile(r'governor: on \(|governor: .*-> stage \d|governor: cadence .*->')
UNAVAIL_RX = re.compile(r'far depth: overlay mask unavailable')
MASKSUM_RX = re.compile(r'far depth: overlay mask (?:on|off): runs (\d+), failed (\d+), without its shader (\d+)')
VRAM_RX = re.compile(r' vram: DCS uses (\d+) of (\d+) MB local budget')
QV_RX = re.compile(r'DCSVR Far depth: (\d+) frames, (\d+) warped .*? coverage (\d+); overlay coverage \d+ frames, '
                   r'([\d.]+)% of the focus view drawn by overlays \((\d+) samples')


def ival(x):
    try:
        return int(str(x).strip(), 0)
    except ValueError:
        return None


def key_state(tl, until):
    """The key's value after its last reload at or before until (OFF before any reload: the load value)."""
    st = OFF
    for t, l in tl:
        if t > until:
            break
        m = RELOAD_RX.search(l)
        if m:
            for _, b in KEYCH_RX.findall(m.group(1)):
                st = ival(b)
    return st


def eng(tl, s, e):
    """(engaged, evidence): ON held through [s, e] (no reload of the key inside)."""
    at = key_state(tl, s)
    inside = [l for t, l in tl if s < t <= e and RELOAD_RX.search(l) and KEYCH_RX.search(l)]
    return at == ON and not inside, '%s %s at the window start%s' % (KEY, at, '; changed inside' if inside else '')


def confirmed(tl, mark, want):
    lo, hi = mark - dt.timedelta(seconds=CONFIRM_S), mark + dt.timedelta(seconds=CONFIRM_S)
    for t, l in tl:
        if lo <= t <= hi:
            m = RELOAD_RX.search(l)
            if m and any(ival(b) == want for _, b in KEYCH_RX.findall(m.group(1))):
                return True
    return False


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
    rr.LEVERS[ARM] = dict(item=ITEM, section='Perception', key=KEY, on=str(ON), off=str(OFF), ini='engine', default='0',
                          verdict=False, cpu=False)
    rr.ARMS_OF[ITEM] = (ARM,)
    rr.START_KEYS[ARM] = dict(rr._PIN_SPREAD)
    if ITEM not in rr.ITEMS:
        rr.ITEMS = tuple(rr.ITEMS) + (ITEM,)
    if getattr(rr, '_fdmask_bound', False):
        return
    rr._fdmask_bound = True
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


def qv_lines(rb, arm):
    """[(t, frames, warped, coverage rejects, overlay pct, samples)] of Quad Views' 30 s Far depth lines."""
    import glob
    p = rb.first(os.path.join(arm, 'qv_Quad-Views-Foveated.log'),
                 *sorted(glob.glob(os.path.join(arm, '**', '*Quad-Views-Foveated*.log'), recursive=True)))
    out = []
    for l in rb.lines(p):
        m = QV_RX.search(l)
        if not m:
            continue
        try:
            t = dt.datetime.strptime(l[:25], '%Y-%m-%d %H:%M:%S %z').astimezone().replace(tzinfo=None)
        except ValueError:
            try:
                t = dt.datetime.strptime(l[:19], '%Y-%m-%d %H:%M:%S')
            except ValueError:
                continue
        out.append((t, int(m.group(1)), int(m.group(2)), int(m.group(3)), float(m.group(4)), int(m.group(5))))
    return out


def same_state_spans(blocks):
    """[(w, start, end)] of two consecutive blocks in the same state: the first mark + SETTLE_S to the second's end."""
    out = []
    for a, b in zip(blocks, blocks[1:]):
        if a[1] == b[1] and b[0] == a[0] + 1:
            out.append((a[1], a[4] + dt.timedelta(seconds=SETTLE_S), b[3]))
    return out


def vram_mean(tl, spans):
    v = [int(m.group(1)) for t, l in tl for m in [VRAM_RX.search(l)] if m and any(s <= t <= e for s, e in spans)]
    return (statistics.fmean(v), len(v)) if v else (None, 0)


def judge(rb, rb2, rr, cc, run, arm, regime='fg', mission='', dcs_logs=None):
    """(verdict, notes, numbers)."""
    notes, num = [], {}
    r = rr.read_arm(arm, ARM)
    tl = r['tl']
    secs = rb.cadence_seconds(arm)
    aa = rr.aa_spans(arm)
    if len(aa) < 2:
        return 'NO DATA', ['A/A windows missing'], num
    c = cc.cadence_share(arm, aa, secs)
    if not c and regime == 'fg':
        return 'NO DATA', ['V1: no OFXR cadence record (adaptive_throughput result=6) in the A/A: OFXR logging off?'], num
    c = c or {'1X': 1.0, '2X': 0.0, '3X': 0.0, 'n': 0}
    fg = c['2X'] + c['3X']
    if regime == 'fgoff':
        notes.append('V1 FG off: A/A cadence 2X + 3X %.2f (%d s of records; need <= %.2f)' % (fg, c['n'], FG_OFF_MAX))
    else:
        notes.append('V1 FG regime: A/A cadence 1X %.2f 2X %.2f 3X %.2f (%d s); 2X + 3X %.2f (need >= %.2f)'
                     % (c['1X'], c['2X'], c['3X'], c['n'], fg, FG_SHARE_MIN))
    problems = []
    if regime == 'fgoff' and fg > FG_OFF_MAX:
        problems.append('V1: frame generation ran in a FG-off start')
    if regime == 'fg' and fg < FG_SHARE_MIN:
        problems.append('V1: not in the FG regime')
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
    prev = 'off'
    for k, w, s, e, m in r['blocks']:
        if w != prev and not confirmed(tl, m, ON if w == 'on' else OFF):
            problems.append('V3: block %d: switch of %s not confirmed within %.0f s of %s' % (k, KEY, CONFIRM_S, m.strftime('%H:%M:%S')))
        prev = w
    bp, bn = rr.check_blocks(arm, ARM, tl, r['ck'], r['blocks'])
    problems += ['V3: ' + x for x in bp if 'engaged' in x]
    notes += bn
    un = next((l.strip() for t, l in tl if UNAVAIL_RX.search(l)), None)
    if un:
        problems.append('V4: %s' % un[:160])
    first_on = next((b[4] for b in r['blocks'] if b[1] == 'on'), None)
    sums = [(t, m) for t, l in tl for m in [MASKSUM_RX.search(l)] if m and first_on and t >= first_on]
    if not sums:
        problems.append('V4: no "far depth: overlay mask ...: runs" line after the first ON block')
    else:
        runs, failed, nocs = (int(x) for x in sums[-1][1].groups())
        notes.append('V4 overlay mask: runs %d, failed %d, without its shader %d (last line %s)' % (runs, failed, nocs, sums[-1][0].strftime('%H:%M:%S')))
        if runs <= 0 or failed or nocs:
            problems.append('V4: the mask did not run as switched (runs %d, failed %d, without its shader %d)' % (runs, failed, nocs))
    qv = qv_lines(rb, arm)
    if r['blocks']:
        b0, b1 = r['blocks'][0][4], max(b[3] for b in r['blocks'])
        inb = [x for x in qv if b0 <= x[0] - dt.timedelta(seconds=QV_SPAN_S) and x[0] <= b1]
    else:
        inb = []
    if not inb:
        problems.append('V5: no Quad Views Far depth line inside the blocks')
    elif len(inb) * QV_SPAN_S < 0.5 * (b1 - b0).total_seconds():
        problems.append('V5: %d Quad Views Far depth lines cover under half of the %.0f s of blocks' % (len(inb), (b1 - b0).total_seconds()))
    elif any(x[2] <= 0 for x in inb):
        problems.append('V5: Far depth not warping in %d of %d Quad Views lines inside the blocks' % (sum(1 for x in inb if x[2] <= 0), len(inb)))
    gv = next((l.strip() for t, l in tl if GOV_RX.search(l)), None)
    if gv:
        problems.append('V6: the governor acted (%s)' % gv[:140])
    if problems:
        return 'INVALID', notes + problems, num
    # exactness veto
    rej = sum(b[3] - a[3] if b[3] >= a[3] else b[3] for a, b in zip(inb, inb[1:]))   # a fall = the count restarted at 0
    notes.append('X1 Quad Views coverage rejects inside the blocks: %d -> %d' % (inb[0][3], inb[-1][3]))
    if rej > 0:
        return 'NO-GO (Quad Views refused %d coverage frame(s) inside the blocks)' % rej, notes, num
    cov = {'on': [], 'off': []}
    for w, s, e in same_state_spans(r['blocks']):
        for x in qv:
            if s <= x[0] - dt.timedelta(seconds=QV_SPAN_S) and x[0] <= e and x[5] >= COV_SAMPLES:
                cov[w].append(x[4])
    if cov['on'] and cov['off'] and min(cov['on'] + cov['off']) >= HUD_PCT:
        mo, mf = statistics.fmean(cov['on']), statistics.fmean(cov['off'])
        notes.append('X2 overlay coverage ON %.2f %% (%d lines) vs OFF %.2f %% (%d lines): %+.2f points (limit %.2f)'
                     % (mo, len(cov['on']), mf, len(cov['off']), mo - mf, COV_BAD))
        if abs(mo - mf) > COV_BAD:
            return 'NO-GO (overlay coverage with the mask differs from the HDR pair by %+.2f points)' % (mo - mf), notes, num
    else:
        notes.append('X2 not compared: Quad Views lines wholly inside a same-state stretch with the HUD in view: ON %d, OFF %d'
                     % (len(cov['on']), len(cov['off'])))
    # primary and REPORTs
    st = rr.stats(rr.diffs(r, 'gbusy'))
    num['gbusy'] = st
    notes.append('primary DCS GPU busy ms per frame ON - OFF: mean %s, one-sided 95 %% [%s, %s] (%d clean pairs)'
                 % (rr.f3(st['mean']), rr.f3(st['dn']), rr.f3(st['up']), st['n']))
    vs = {}
    for lab, w in (('ON', 'on'), ('OFF', 'off')):
        sp = [(x['s'], x['e']) for x in r['rows'].values() if x['w'] == w and not x['why']]
        vs[w] = vram_mean(tl, sp)
        cs = cc.cadence_share(arm, sp, secs)
        notes.append('REPORT cadence %s: %s' % (lab, '1X %.2f 2X %.2f 3X %.2f (%d s)' % (cs['1X'], cs['2X'], cs['3X'], cs['n']) if cs else 'no records'))
    von, voff = vs['on'][0], vs['off'][0]
    num['vram'] = {'on': von, 'off': voff}
    notes.append('REPORT VRAM (DCS local use, clean windows): ON %s MB (%d lines), OFF %s MB (%d lines)%s'
                 % ('%.0f' % von if von is not None else '-', vs['on'][1], '%.0f' % voff if voff is not None else '-', vs['off'][1],
                    ', ON - OFF %+.0f MB' % (von - voff) if von is not None and voff is not None else ''))
    for f, lab in (('rt', 'render thread ms/frame'), ('p95', 'ft p95 ms'), ('ft', 'frame interval ms (capped: judges nothing)')):
        s2 = rr.stats(rr.diffs(r, f))
        num[f] = s2
        notes.append('REPORT %s ON - OFF: mean %s [%s, %s] (%d pairs)' % (lab, rr.f3(s2['mean'], 2), rr.f3(s2['dn'], 2), rr.f3(s2['up'], 2), s2['n']))
    lab_fg = 'off' if regime == 'fgoff' else 'on'
    why = not_proven(run, arm, mission, dcs_logs)
    if why:
        return f'NOT RESOLVED ({why[:160]})', notes, num
    if st['n'] < rr.MIN_PAIRS:
        return 'NOT RESOLVED (too few pairs)', notes, num
    if st['dn'] is not None and st['dn'] > 0:
        return 'KILL (the mask lengthens DCS\'s GPU frame, FG %s; the default stays 0)' % lab_fg, notes, num
    if st['up'] is not None and st['up'] < 0:
        return 'GO (the mask shortens DCS\'s GPU frame, FG %s, by %.3f ms; default 1 where Far depth is on, after the pilot\'s Q18 HUD look)' % (lab_fg, -st['mean']), notes, num
    if st['up'] is not None and st['up'] < NI_GBUSY_MS and von is not None and voff is not None and von < voff:
        return 'PASS (non-inferior on GPU, VRAM %+.0f MB; default 1 where Far depth is on, after the pilot\'s Q18 HUD look)' % (von - voff), notes, num
    return 'NOT RESOLVED (no GPU or VRAM gain shown; the default stays 0)', notes, num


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
    ap.add_argument('--regime', choices=('fg', 'fgoff'), default='fg')
    ap.add_argument('--heavy-mission', default='census_germany_low.miz')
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
            verdict, notes, num = judge(rb, rb2, rr, cc, a.run, arm, a.regime, mission=a.heavy_mission, dcs_logs=a.dcs_logs)
        except Exception as x:   # a read that breaks is no verdict
            verdict, notes, num = 'NO DATA', ['read failed: %s: %s' % (type(x).__name__, x)], {}
    md = ['# Read-out Far depth overlay mask, GPU A/B, FG %s: %s' % ('off' if a.regime == 'fgoff' else 'on', os.path.basename(os.path.normpath(a.run))), '',
          'Written %s by readout_fdmask.py (criteria pre-registered in its docstring).' % dt.datetime.now().strftime('%Y-%m-%d %H:%M'),
          '', '**Verdict: %s**' % verdict, '', 'Arm: %s' % (os.path.basename(arm) if arm else 'none'), ''] + ['- %s' % n for n in notes]
    with open(os.path.join(a.run, 'readout-%s.md' % ITEM), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    g = num.get('gbusy') or {}
    with open(os.path.join(a.run, 'readout-%s.json' % ITEM), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': verdict, 'pairs': g.get('n'), 'gbusy': {k: g.get(k) for k in ('mean', 'dn', 'up')},
                   'vram': num.get('vram'), 'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print('VERDICT %s: %s' % (ITEM, verdict))
    return 0


def early_check(rb, rr, argv):
    import early
    a = early.args(argv)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    bad = [l.strip()[:160] for t, l in tl if GOV_RX.search(l) or UNAVAIL_RX.search(l)]
    if bad:
        return early.finish(['governor acted or the mask is unavailable: %s' % bad[0]], [])
    return rr.early_check(argv)


if __name__ == '__main__':
    sys.exit(main())
