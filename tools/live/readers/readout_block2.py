"""Read-out of LIVE_PLAN's second live block (2026-12-08): VB pin, EmptySkip v2, A2 free cadence slots, A1 Cheeky
transport worker. Read only; standard library; the block 1 read-out's helpers (readout_block1.py, same folder).

  py -3 -I readout_block2.py --run <go-fgdiag runs\\<stamp> folder> [--repo <checkout>] [--plan plan2.json]
                             [--block1-run <block 1 round>] [--judder <judder.py>] [--substitute <arm folder>]
                             [--out <file.md>]

Verdicts as block 1: PASS / KILL (PLAN's thresholds), REPORT, PILOT CHECK, NO DATA (no such record, a key not confirmed
by the logs, the rig's VRAM gate refused the arm), NOT RESOLVED (the noise is larger than the decision: MDE / CI rule),
TOOL MISSING. Every key is confirmed from the flight's own logs before a number is used:
  live keys (EmptySkip2, BillboardPack): ab_verdict's "config: ini reloaded ... keys changed" rule (else NO DATA);
  BillboardPinAtCreation: vb pin's hook line (mode 1 / 2) before any mission; OFXR's free_cadence / free_cadence_slots /
  frame_contract: their "configured" records (adaptive_switch 40 / 42 / 41 with a=0); Cheeky's DcsTransportWorker: the
  flown ini copy (cheeky-ini-flown.ini) and Cheeky's own engaged / not used line.
Cross-launch comparisons (A2, A1, VB pin's check against S1) use G11's launch-to-launch variance from block 1's
readout\\live1_aa-launchvar.txt (--block1-run, else the newest round that has it): MDE = (z.975 + z.80) x
sqrt(2 (s_between^2 + s_within^2 / m) / n). In-launch ABBA uses ab_verdict (t-based CI and MDE on the clean pairs).
A decision passes only when the 95 % interval is on the right side of the threshold that matters; when it straddles it:
NOT RESOLVED. Exit 0 when the summary was written.

Measurement audit 2026-12-08 (fixes I1-I6, M1-M12):
  primary criterion per item (M9; the others are guards, which kill only at 99 % where they carry an interval):
    vbpin       render thread B - CP (ABBA in one start); guard: GPU per pass.
    emptyskip2  render thread ON - OFF (ABBA in one start); guards: GPU read-back cost, latch. No skip counted or the
                watch not covering the filter (covered=0): INVALID first, nothing judged (I1).
    a2slots     superseded here (one start per arm, order-confounded): readout_block3.py's rules decide; this reader
                prints NOT RESOLVED with the reasons (M5).
    a1worker    routed through readout_block3.py's pooled rule (M5).
  dirty windows (A1 / A2 / a1live / the ABBA cadence table): the user active from 30 s before the window's mark to its end
    (steps.log, ab_verdict's rule, I2), other processes over the arm's own baseline + 5 points (M2), a governor stage.
  ABBA items: FG cadence (submissions per app frame) per block; a pair whose blocks differ by > 3 % is dropped (M1).
  foreground: every arm's foreground share is printed; arms (or ON / OFF blocks) with a different top process or a
    DCS-in-front share > 20 points apart are not compared (NOT RESOLVED). Unknown (no foreground.tsv): said, not excluded.
  an aborted arm (run.json error): NO DATA (aborted) whatever the reader said (I3).
rev16 (2026-12-10, the user's decisions on review 14): ONE device-lost DLSS 5 latch rule for block5 cum_*, block3 a1live /
  a1worker and refly a1live (a1v and a1fg), here: the block spans (block_spans / open_block_stop, moved from readout_block5:
  an open last block of a cut start ends at the watchdog / rig stop) are what nr_latch_in reads; a device-lost KILL survives
  the rig's / watchdog's errors only when the latch came before the error (nr_keep_through: the earliest of the rig's
  FAILED line, run.json watchdog "at" of an abort, the snapshot's "early-now" of an abort, a crash file, the rig's "closing
  DCS" note; none -> run.json closeStarted); a VRAM gate / guard error is never overridden (the latch is named in a note).
  cheeky_cut decodes BOM-aware (rb.lines_bom: CheekyFoveatedDLSS-Loader.log is UTF-16 LE). a1_arm's nr_kept leaves out
  window 1 (the warm-up readout_block3 drops).
rev17 (2026-12-10, the user's decisions on review 16): the rig's FAILED line has whole-second precision (the 4 real aborts of
  2026-12-09: FAILED in the mark's second, early-now 120-250 ms after the mark), so open_block_stop / arm_error_time take the
  sub-second sources first (early-now, watchdog "at"; arm_error_time also a crash file) and the FAILED line only when none
  exists, then as the END of its second (+0.999 s); nr_keep_through judges each device-lost latch on its own arm (the KILL
  stands when any latch's arm has no error or the latch came before its arm's error time; a VRAM gate / guard error of any arm
  still vetoes) and its note names the latch judged; steps_lines falls back as exitrule.steps_lines (arm-local steps.log,
  then the rig's steps.log, then the run folder's runner-*.txt); run.json "crash" (a bare file name: the rig's
  <SavedGamesDcs>\\Logs\\dcs.*.crash) is resolved in the DCS Logs folder (exitrule.DCS_LOGS, the rig's default).
rev18 (2026-12-10, the user's decisions on review 17): arm_error_time's close candidate is run.json closeStarted (sub-second);
  the rig's "closing DCS (rig close starts)" note (read through steps_lines(arm), as FAILED) only when closeStarted is missing,
  then as the END of its second (+0.999 s); open_block_stop takes early-now and watchdog "at" only when run.json watchdog exit
  is 3 (an abort); nr_kill_through passes the reader's --dcs-logs to nr_keep_through (readout_block2 has --dcs-logs too).
rev19 (2026-12-10, the user's decisions): the rig (rev11) stamps run.json failedAt (sub-second) in the per-arm catch before
  its FAILED note, and closeStarted also in the finally's cleanup close (when Stop-RigFlight did not): open_block_stop /
  arm_error_time take run.json failedAt where they took the FAILED line (rig_failed_at), the FAILED line (+0.999 s) only
  for old runs without failedAt; rig_close_start reads closeStarted as before (now also the cleanup's). arm_error_time takes
  early-now only when run.json watchdog exit is 3 (as open_block_stop). cheeky_cut ends at max(last mark + CK_TAIL_S,
  open_block_stop) (an open last block whose stop lies past the tail keeps its lines).

AMENDMENT 2026-12-14 evening (test audit; labelled; no limit changed): vbpin B also needs pinned = seen > 0 (0 seen, 0 fallback passed).
"""
import argparse, datetime as dt, glob, json, math, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402
import cheeky_lines as cl  # noqa: E402     rev13: the shared worker-failure / DLSS 5 latch patterns

rb.TOOLS['judder'] = 'tools/fgpace/judder.py'
rb.TOOLS['step0'] = 'tools/fgpace/step0.py'      # fable 2026-12-09: the a2 scout's free-cadence model (readout_block3.r_a2scout)
JUDDER_ALT = r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ\tools\fgpace\judder.py'

# PLAN thresholds (block 2 brief, 2026-12-08)
VB_RT_GAIN = 0.3          # VB pin: B render thread below C by >= 0.3 ms
VB_GPU_MAX = 0.03         # ... with GPU within +0.03 ms per pass (per view)
ES_RT_GAIN = 0.2          # EmptySkip2: render-thread gain >= 0.2 ms
ES_GPU_MAX = 0.05         # ... GPU read-back cost <= 0.05 ms per frame
A2_FPS_PASS, A2_FPS_KILL = -2.0, -3.0      # B fps vs A, %
A2_SD_PASS = 0.9          # B step sd <= 0.9 x C; kill: >= C
A2_LATE_PASS, A2_REP_KILL = 1.1, 1.25      # B late and repeats <= 1.1 x A; kill: repeats > 1.25 x A
A1_RT_PASS, A1_RT_KILL = 0.5, 0.3          # A1: render thread -0.5 ms or better; kill: gain < 0.3 ms
A1_GPU_MAX = 0.2          # GPU frame time <= +0.2 ms
A1_HITCH_TOL = 0.25       # retired by the audit (2026-12-08, I6): hitches are judged by rb.hitch_verdict (merged events, Poisson)
A1_CAD_TOL = 0.03         # retired as an exclusion (2026-12-08): a start is never left out for its FG cadence (it may be the effect);
                          # kept for the old block 2 note (a1_on1 at 1.37 vs 1.50; its foreground was DCRealistic)
SETTLE = 6.0
Z = 1.960 + 0.842

# two-sided 95 % Student t, exact to 30 df (review rev1 #18: the table stopped at 10 df and its users fell back to 1.96 / 2.042;
# the values are readout_factorial.T975's)
T975 = {1: 12.706, 2: 4.303, 3: 3.182, 4: 2.776, 5: 2.571, 6: 2.447, 7: 2.365, 8: 2.306, 9: 2.262, 10: 2.228, 11: 2.201, 12: 2.179,
        13: 2.160, 14: 2.145, 15: 2.131, 16: 2.120, 17: 2.110, 18: 2.101, 19: 2.093, 20: 2.086, 21: 2.080, 22: 2.074, 23: 2.069,
        24: 2.064, 25: 2.060, 26: 2.056, 27: 2.052, 28: 2.048, 29: 2.045, 30: 2.042}


def t975(df):
    """Two-sided 95 % t quantile (readout_factorial.tq): exact to 30 df, then linear in 1/df to z = 1.95996."""
    df = max(1, int(df))
    if df <= 30:
        return T975[df]
    return 1.95996 + (T975[30] - 1.95996) * 30.0 / df
T80 = {1: 1.376, 2: 1.061, 3: 0.978, 4: 0.941, 5: 0.920, 6: 0.906, 7: 0.896, 8: 0.889, 9: 0.883, 10: 0.879}


def paired(d):
    """mean, sd, n, 95 % half-width, MDE of paired differences (None below 2)."""
    d = [x for x in d if x is not None]
    n = len(d)
    if n < 2:
        return None
    sd = statistics.stdev(d)
    t1, t2 = t975(n - 1), T80.get(n - 1, 0.842)
    return dict(mean=statistics.fmean(d), sd=sd, n=n, half=t1 * sd / math.sqrt(n), mde=(t1 + t2) * sd / math.sqrt(n))


class Ctx2(rb.Ctx):
    def tool(self, name):
        """judder.py: --judder first, then the repo's tools\\fgpace, then the a2 worktree (not merged everywhere)."""
        if name == 'step0':     # fable 2026-12-09: --step0 first, then next to --judder, the repo, the a2 worktree
            jd = os.path.dirname(getattr(self.a, 'judder', '') or '')
            for q in (getattr(self.a, 'step0', ''), os.path.join(jd, 'step0.py') if jd else '', super().tool(name),
                      os.path.join(os.path.dirname(JUDDER_ALT), 'step0.py')):
                if q and os.path.exists(q):
                    return q
            return None
        if name != 'judder':
            return super().tool(name)
        for q in (self.a.judder, super().tool(name), JUDDER_ALT):
            if q and os.path.exists(q):
                return q
        return None


# ---------------------------------------------------------------------------------------------------- shared readers
SE_RX = re.compile(r'small exact2: ([\d.]+) s .*?frames=(\d+) rt_us/f=([\d.]+)')
PERF_RX = re.compile(r'perf: fps=([\d.]+) ft p50/p95=([\d.]+)/([\d.]+) ms')
UTIL_RX = re.compile(r'gpu util=(\d+)% \(dcs (\d+)%\)')
GOV_RX = re.compile(r'governor=(\d+)')
REC_RX = re.compile(r'^seq=\d+ ms=([\d.]+) tid=\d+ phase=\w op=(\w+) result=(-?\d+) dur_us=-?\d+ a=(\d+) b=(\d+) c=(\d+)')
VB_RX = re.compile(r'vb spread: ([\d.]+) s(?P<partial> \(partial[^)]*\))? block=(-?\d+).*?gbuffer_ms=([\d.]+) \(([\d.]+) passes/f\)'
                   r'.*?cascade_ms=([\d.]+) \(([\d.]+) passes/f\)')
FLAT_RX = re.compile(r'flat_ms=([\d.]+) \(([\d.]+) passes/f\)')


def u16(x, i):
    return (x >> (16 * i)) & 0xFFFF


def within(t, dur, s, e):
    return t - dt.timedelta(seconds=dur) >= s - dt.timedelta(seconds=0.05) and t <= e + dt.timedelta(seconds=0.05)


def rt_in(tl, s, e):
    """(frame-weighted render-thread ms/frame, frames) of the small exact2 lines whose interval lies in [s, e]."""
    w = f = 0.0
    for t, l in tl:
        m = SE_RX.search(l)
        if m and int(m.group(2)) > 0 and within(t, float(m.group(1)), s, e):
            w += int(m.group(2)) * float(m.group(3)); f += int(m.group(2))
    return (w / f / 1000.0 if f else None), int(f)


def perf_in(tl, s, e):
    out = []
    for t, l in tl:
        m = PERF_RX.search(l)
        if m and s <= t <= e:
            u = UTIL_RX.search(l); g = GOV_RX.search(l)
            out.append(dict(t=t, fps=float(m.group(1)), p95=float(m.group(3)), others=(int(u.group(1)) - int(u.group(2))) if u else 0,
                            dcs=int(u.group(2)) if u else None, gov=int(g.group(1)) if g else 0))
    return out


OTHERS_OVER = 5          # points over the arm's own baseline of other processes' GPU use (audit M2)
OTHERS_FIXED = 10        # the old fixed rule (ab_verdict), used only without an arm baseline
_BASE = {}


def others_base(tl):
    """The arm's baseline of other processes' GPU use: the median (gpu util - dcs) over all its perf lines."""
    k = (id(tl), len(tl))
    if k not in _BASE:
        v = [x['others'] for x in perf_in(tl, dt.datetime.min, dt.datetime.max)]
        _BASE[k] = statistics.median(v) if v else None
    return _BASE[k]


def stalls_in(arm, s, e):
    """Rule of 2026-12-16 (TEST-METHOD.md 3.5, #7), before any flight it applies to: a window that holds a stand-still of DCS is dirty, and
    its pair drops out. The stand-stills are the rig's (run.json hitches: no new perf line for three of its intervals, then frames again within 60 s;
    longer = a hang, the arm ends); each from its last perf line to the moment DCS went on."""
    out = []
    for h in rb.run_json(arm).get('hitches') or []:
        if not isinstance(h, dict) or not h.get('seen'):
            continue
        seen = rb.naive(h['seen'])
        m = re.search(r'newest perf line (\d+) s old', str(h.get('why') or ''))
        a, z = seen - dt.timedelta(seconds=int(m.group(1)) if m else 10), seen + dt.timedelta(seconds=float(h.get('goesOnAfterSec') or 0))
        if a <= e and z >= s:
            out.append(f'DCS stood still {(z - a).total_seconds():.0f} s at {a:%H:%M:%S}')
    return out


def dirty(tl, s, e, arm=None, mark=None):
    """The window's outside causes, [] when clean:
      - the user active from rb.USER_LEAD_S (30 s) before the window's mark (default: s - SETTLE) to its end (steps.log
        "note: the user was active N s ago", ab_verdict's rule; needs arm) (audit I2);
      - other processes over the arm's baseline + OTHERS_OVER points in a perf line (audit M2; without a baseline:
        >= OTHERS_FIXED %);
      - a perf line with governor != 0;
      - a stand-still of DCS in it (stalls_in, 2026-12-16)."""
    why = []
    if arm:
        u = rb.user_in(arm, mark if mark is not None else s - dt.timedelta(seconds=SETTLE), e)
        if u:
            why.append('user active at ' + ', '.join(f'{a:%H:%M:%S}' for a in u[:4]) + (' ...' if len(u) > 4 else ''))
    p = perf_in(tl, s, e)
    b = others_base(tl)
    lim = (b + OTHERS_OVER) if b is not None else OTHERS_FIXED
    hot = [x['others'] for x in p if x['others'] > lim] if b is not None else [x['others'] for x in p if x['others'] >= lim]
    if hot:
        why.append(f'other processes {max(hot)} % of the GPU (baseline {f3(b, 0, False)} + {OTHERS_OVER})' if b is not None
                   else f'other processes {max(hot)} % of the GPU')
    if any(x['gov'] for x in p):
        why.append('governor stage in the window')
    if arm:
        nf = rb.dcs_not_front(arm, s, e)
        if nf:
            why.append(nf)
        why += stalls_in(arm, mark if mark is not None else s, e)
    return why


def records(arm):
    """[(t, op, result, a, b, c)] of the arm's OFXR flight log(s) (one file per name), local time by the file stamp."""
    out, seen = [], set()
    for path, t0 in rb.flight_logs(arm):
        if not t0 or os.path.basename(path) in seen:
            continue
        seen.add(os.path.basename(path))
        for l in rb.lines(path):
            m = REC_RX.match(l)
            if m:
                out.append((t0 + dt.timedelta(milliseconds=float(m.group(1))), m.group(2), int(m.group(3)), int(m.group(4)),
                            int(m.group(5)), int(m.group(6))))
    return out


def windows(arm, rx):
    """[(word, start, end)] of the arm's marks matching rx (group w), settle applied, end = the next mark."""
    return [(w, s, e) for _, w, s, e, _ in rb.block_windows(rb.marks(arm), rx, SETTLE)]


def vb_blocks(tl, bl):
    """Per block (word, {gbuffer, cascade, flat: (ms per frame, passes per frame, ms per pass)}) from the full (not
    partial) vb spread lines inside the block's window (their own interval inside it)."""
    out = []
    for w, s, e in bl:
        acc = {'gbuffer': [], 'cascade': [], 'flat': []}
        for t, l in tl:
            m = VB_RX.search(l)
            if not m or m.group('partial') or not within(t, float(m.group(1)), s, e):
                continue
            acc['gbuffer'].append((float(m.group(4)), float(m.group(5))))
            acc['cascade'].append((float(m.group(6)), float(m.group(7))))
            f = FLAT_RX.search(l)
            if f:
                acc['flat'].append((float(f.group(1)), float(f.group(2))))
        res = {}
        for k, v in acc.items():
            if len(v) >= 2:
                ms = statistics.fmean(x for x, _ in v); ps = statistics.fmean(p for _, p in v)
                res[k] = (ms, ps, ms / ps if ps > 0 else None)
        out.append((w, res))
    return out


def ab_pairs(blocks, a, b):
    """Blocks of word a and b paired in order of appearance (ab_verdict's rule)."""
    A = [x for x in blocks if x[0] == a]; B = [x for x in blocks if x[0] == b]
    return list(zip(A, B))


CAD_TOL = 0.03           # an ABBA pair whose two blocks' FG cadence differs by more than this is dropped (audit M1)
PAIR_RX = re.compile(r'^\s+(\d+)/(\d+)\s+([\d.]+)\s+\|\s+([\d.]+)\s+\|\s+([+-][\d.]+)\s+\|\s+\S+\s+\|\s+(.*)$', re.M)


def abba_check(arm, tl, rx, a_word, b_word, ab_out, better='lower'):
    """The reader's own look at an in-start ABBA after ab_verdict (audit M1 + the foreground rule):
    per pair (ab_verdict's table: block numbers, values, clean / DROPPED) the FG cadence of both blocks; a clean pair
    whose blocks differ by > CAD_TOL is dropped too, and the verdict is recomputed on the rest (t interval, as
    ab_verdict). The foreground of the A and B blocks of the kept pairs is compared (fg_confound).
    -> (notes, v or None (ab_verdict's line stands), confound reason or '')"""
    bl = {int(re.match(r'^block (\d+)', lab).group(1)): (s, e) for lab, w, s, e, _ in rb.block_windows(rb.marks(arm), rx, SETTLE)}
    ev = rb.present_events(arm)
    rows = PAIR_RX.findall(ab_out or '')
    if not rows or not bl:
        return ['ABBA cadence table: no pair table in the ab_verdict output'], None, ''
    notes = [f'| pair ({a_word}/{b_word} block) | {b_word} - {a_word} ms | cadence {a_word} | cadence {b_word} | ab_verdict | reader |', '|---|---|---|---|---|---|']
    kept, cad_drop = [], 0
    for ka, kb, va, vb, d, status in rows:
        ka, kb = int(ka), int(kb)
        ca = rb.subs_per_app(ev, [bl[ka]]) if ka in bl else None
        cb = rb.subs_per_app(ev, [bl[kb]]) if kb in bl else None
        clean = status.strip().startswith('clean')
        cad_bad = ca is not None and cb is not None and abs(cb / ca - 1) > CAD_TOL
        nf = '; '.join(x for k in (ka, kb) if k in bl for x in [rb.dcs_not_front(arm, *bl[k])] if x)
        reader = 'kept' if clean and not cad_bad and not nf else             (('DROPPED: cadence ' + f'{ca:.3f} vs {cb:.3f}') if cad_bad else 'DROPPED: ' + nf) if clean else 'dropped'
        cad_bad = cad_bad or bool(nf)
        if clean and cad_bad:
            cad_drop += 1
        if clean and not cad_bad:
            kept.append((ka, kb, float(d)))
        notes.append(f'| {ka}/{kb} | {d} | {f3(ca, 3, False)} | {f3(cb, 3, False)} | {status.strip()[:60]} | {reader} |')
    fa = rb.foreground(arm, [bl[ka] for ka, _, _ in kept if ka in bl]) if kept else None
    fb = rb.foreground(arm, [bl[kb] for _, kb, _ in kept if kb in bl]) if kept else None
    notes.append(f'{a_word} blocks (kept pairs): {rb.fg_text(fa)}; {b_word} blocks: {rb.fg_text(fb)}')
    conf = rb.fg_confound(fa, fb)
    v = None
    if cad_drop:
        p = paired([d for _, _, d in kept])
        if not p or p['n'] < 3:
            v = (p['mean'] if p else 0.0, float('-inf'), float('inf'), float('inf'), 'INVALID')
            notes.append(f'{cad_drop} clean pair(s) dropped for a cadence difference > {CAD_TOL:.0%} or DCS not in front: {len(kept)} pair(s) left (minimum 3) -> INVALID')
        else:
            lo, hi = p['mean'] - p['half'], p['mean'] + p['half']
            good = hi < 0 if better == 'lower' else lo > 0
            bad = lo > 0 if better == 'lower' else hi < 0
            v = (p['mean'], lo, hi, p['mde'], 'GO' if good else 'NO-GO' if bad else 'NOT RESOLVED')
            notes.append(f'{cad_drop} clean pair(s) dropped for a cadence difference > {CAD_TOL:.0%} or DCS not in front; recomputed on {p["n"]} pairs: '
                         f'{p["mean"]:+.3f} ms [CI {lo:+.3f}..{hi:+.3f}], MDE {p["mde"]:.3f}, {v[4]}')
    else:
        notes.append(f'every clean pair at the same FG cadence (within {CAD_TOL:.0%}): ab_verdict\'s verdict stands')
    return notes, v, conf


def g11(c):
    """G11's launch-to-launch variance: (dict sw, sb, m, source) from block 1's launchvar output, or (None, why)."""
    cands = []
    if c.a.block1_run:
        cands.append(os.path.join(c.a.block1_run, 'readout', 'live1_aa-launchvar.txt'))
    else:
        runs = os.path.dirname(os.path.normpath(c.a.run))
        if os.path.isdir(runs):
            for d in sorted(os.listdir(runs), reverse=True):
                cands.append(os.path.join(runs, d, 'readout', 'live1_aa-launchvar.txt'))
    for p in cands:
        txt = '\n'.join(rb.lines(p))
        m = re.search(r'within-launch sd ([\d.]+) .*?between-launch sd ([\d.]+)', txt)
        if m:
            wins = [int(x) for x in re.findall(r'^\s{2}\S.*?\s(\d+)\s+[\d.]+\s+[\d.]+\s*$', txt, re.M)]
            return dict(sw=float(m.group(1)), sb=float(m.group(2)), m=(statistics.median(wins) if wins else 6), src=p, k=len(wins) or None), ''
    return None, ('no readout\\live1_aa-launchvar.txt in ' + (c.a.block1_run if c.a.block1_run else 'any round next to this one')
                  + ' (block 1 G11 not read out)')


def g11_df(g):
    """'df k-1' of G11's between-launch sd (audit M6: block 1 had 3 launches, 2 df: a rough estimate)."""
    return f'between-launch sd {g["sb"]:.3f} ms from {g["k"]} launches, df {g["k"] - 1}' if g.get('k') else f'between-launch sd {g["sb"]:.3f} ms (launch count unknown)'


def mde_launch(g, n, m):
    """MDE (normal approx., G11 variances) of a launch-vs-launch difference, n launches per arm, m windows each."""
    return Z * math.sqrt(2.0 * (g['sb'] ** 2 + g['sw'] ** 2 / max(1, m)) / n)


def f3(v, p=3, sign=True):
    return '-' if v is None else (f'{v:+.{p}f}' if sign else f'{v:.{p}f}')


# ---------------------------------------------------------------------------------------------------- VB pin
HOOK = 'vb pin: CreateBuffer hook in'
LOAD_RX = re.compile(r'vb pin: load total: (\d+) billboard-size VBs .*?, (\d+) pinned to a fast address, (\d+) fallback (\([^)]*\))')
OBS_RX = re.compile(r'vb pin: load total \(observe\): (\d+) billboard-size VBs .*?stock address fast (\d+), slow (\d+), probe failed (\d+)')


def gpu_pairs(blocks, a, b, kinds, per='view'):
    """{kind: paired stats of b - a} per pass (per='view') or per frame."""
    out = {}
    for k in kinds:
        d = []
        for (wa, ra), (wb, rb_) in ab_pairs(blocks, a, b):
            if k in ra and k in rb_:
                va, vb = (ra[k][2], rb_[k][2]) if per == 'view' else (ra[k][0], rb_[k][0])
                if va is not None and vb is not None:
                    d.append(vb - va)
        out[k] = paired(d)
    return out


ONE_SIDED = 0.84   # one-sided 95 % half-width from a two-sided 95 % one: t95/t975 is 0.74-0.84 for df >= 3; 0.84 is the widest


def r_vbpin(c, it, exact=False, ni_margin=None):
    """exact (block 3, the pilot's rule for exact levers): no "gain surely below 0.3 ms" kill; only slower (the CI above 0)
    or GPU worse kills; faster with the CI below 0 passes whatever the size; otherwise NOT RESOLVED.
    ni_margin (live-ready review I6, stated before the flight): non-inferiority instead. PASS when the one-sided 95 % upper
    bound of B - CP is below +ni_margin ms; KILL when the one-sided 95 % lower bound is above 0 (slower for sure)."""
    s1 = c.newest(it['name'], 'vbpin_c'); s2 = c.newest(it['name'], 'vbpin_b')
    used = s1 + s2; notes = []
    if not s2:
        return 'NO DATA', ['no vbpin_b arm folder (B not flown)'], used
    arm = s2[0]
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    ls = [l for _, l in tl]
    if any('vb pin: OFF for this session' in l for l in ls):
        return 'KILL', ['B: "vb pin: OFF for this session" (a fault inside the CreateBuffer hook)'], used
    hook = [l for l in ls if HOOK in l]
    if not hook:
        return 'NO DATA', ['B: no "vb pin: CreateBuffer hook in" line ([D3D] BillboardPinAtCreation not in the build or not applied)'], used
    notes.append('B hook: ' + hook[0].strip()[:200])
    if 'mode 1' not in hook[0]:
        return 'NO DATA', notes + ['B: the hook is not in pin mode 1: key not confirmed'], used
    late = [l for l in ls if 'a mission began before it' in l or 'created while the hook forwarded' in l]
    if late:
        return 'NO DATA', notes + ['B: the hook came after a mission began (' + late[0].strip()[:160] + '): the spread keeps its hook, B not measured'], used
    loads = [LOAD_RX.search(l) for l in ls]
    loads = [m for m in loads if m]
    if not loads:
        return 'NO DATA', notes + ['B: no "vb pin: load total:" line'], used
    seen = sum(int(m.group(1)) for m in loads); pin = sum(int(m.group(2)) for m in loads); fb = sum(int(m.group(3)) for m in loads)
    notes.append(f'B loads: {len(loads)} line(s), {seen} billboard VBs, {pin} pinned, {fb} fallback ' + '; '.join(m.group(4) for m in loads if int(m.group(3))))
    warn = [l.strip()[:160] for l in ls if 'vb pin: WARNING' in l]
    notes += ['B: ' + w for w in warn]
    if not seen or pin < seen:
        return 'NO DATA', notes + [f'B: {pin} of {seen} billboard VBs pinned: not every one (precondition)'], used
    if fb:
        return 'NO DATA', notes + ['B: fallbacks > 0: not every billboard VB pinned, the spread stays in (precondition)'], used
    if not any('spread per-draw hook out' in l for l in ls):
        return 'NO DATA', notes + ['B: no "spread per-draw hook out" line: B never ran without the spread'], used
    # the bypass state at each RT block's window start must follow BillboardPack (b: out, cp: back in)
    trans = [(t, 'hook out' in l) for t, l in tl if 'vb pin: spread per-draw hook ' in l]
    rt_bl = windows(arm, r'^block \d+ vbrt (?P<w>b|cp)$')
    bad = []
    for w, s, e in rt_bl:
        st = [o for t, o in trans if t <= s]
        if not st or st[-1] != (w == 'b'):
            bad.append(f'{w} block at {s:%H:%M:%S}')
    if bad:
        return 'NO DATA', notes + ['B: spread hook state did not follow BillboardPack in: ' + ', '.join(bad[:4])], used
    notes.append(f'B: spread hook out in all {sum(1 for w, _, _ in rt_bl if w == "b")} b blocks, back in in all cp blocks')
    # render thread, inside S2: B - CP (one launch)
    code, out = c.run(it['name'], 'ab_verdict', [arm, '--a', 'cp', '--b', 'b', '--group', 'vbrt', '--metric', 'rt', '--key', 'BillboardPack'], '-rt-b-cp')
    if code is None:
        return 'TOOL MISSING', ['ab_verdict.py'], used
    v = rb.vline(out)
    if code == 3 or not v:
        return 'NO DATA', notes + ['render thread B - CP: ' + ' | '.join(rb.tail(out, 2))], used
    diff, lo, hi, mde, verd = v
    notes.append(f'render thread B - CP (S2, ABBA in one launch, ab_verdict): {diff:+.3f} ms [CI {lo:+.3f}..{hi:+.3f}], MDE {mde:.3f}, {verd}')
    an, v2, conf = abba_check(arm, tl, r'^block \d+ vbrt (?P<w>b|cp)$', 'cp', 'b', out)
    notes += an
    if v2:
        if v2[4] == 'INVALID':
            return 'NO DATA', notes + ['render thread: fewer than 3 clean pairs at the same FG cadence'], used
        diff, lo, hi, mde, verd = v2
    if conf:
        return 'NOT RESOLVED', notes + [f'B and CP blocks not comparable (foreground differs: {conf})'], used
    rt_ok = verd == 'GO' and diff <= -VB_RT_GAIN
    rt_kill = verd == 'NO-GO' or lo > -VB_RT_GAIN
    if exact:
        rt_ok = hi < 0
        rt_kill = lo > 0
        if ni_margin is not None:
            h1 = ONE_SIDED * (hi - lo) / 2.0; up, dn = diff + h1, diff - h1
            rt_ok = up < ni_margin; rt_kill = dn > 0
            notes.append(f'non-inferiority (margin +{ni_margin} ms, stated before the flight): B - CP {diff:+.3f} ms, one-sided 95 % '
                         f'{dn:+.3f}..{up:+.3f} ms')
    # GPU per pass (per view), S2 GPU blocks, B - CP
    gb = vb_blocks(tl, windows(arm, r'^block \d+ vbgpu (?P<w>b|cp)$'))
    gp = gpu_pairs(gb, 'cp', 'b', ('gbuffer', 'flat', 'cascade'))
    g_missing = [k for k, v in gp.items() if not v]
    g_bad = [k for k, v in gp.items() if v and v['mean'] - v['half'] > VB_GPU_MAX]
    g_over = [k for k, v in gp.items() if v and v['mean'] > VB_GPU_MAX]
    notes += ['| GPU per pass, B - CP (S2) | ms | 95 % CI | pairs |', '|---|---|---|---|']
    notes += [f'| {k} | {f3(v["mean"], 4) if v else "-"} | {f3(v["mean"] - v["half"], 4) + ".." + f3(v["mean"] + v["half"], 4) if v else "-"} | {v["n"] if v else 0} |' for k, v in gp.items()]
    # S1: the observe-mode load, A - C inside S1, C's GPU, and the cross-launch checks
    if s1:
        a1 = s1[0]; tl1 = rb.timed(a1, rb.lines(rb.qvlog(a1))); ls1 = [l for _, l in tl1]
        h1 = [l for l in ls1 if HOOK in l]
        notes.append('S1 hook: ' + (h1[0].strip()[:160] if h1 else 'none (observe mode not confirmed)'))
        ob = [m for m in (OBS_RX.search(l) for l in ls1) if m]
        notes.append('S1 observe load(s): ' + ('; '.join(f'{m.group(1)} VBs, stock fast {m.group(2)}, slow {m.group(3)}, probe failed {m.group(4)}' for m in ob) if ob else 'no "load total (observe)" line'))
        code, out = c.run(it['name'], 'ab_verdict', [a1, '--a', 'c', '--b', 'a', '--group', 'vbrt', '--metric', 'rt', '--key', 'BillboardPack'], '-rt-a-c')
        v1 = rb.vline(out) if code is not None else None
        notes.append('render thread A - C (S1, report: the packing off): ' + (f'{v1[0]:+.3f} ms [CI {v1[1]:+.3f}..{v1[2]:+.3f}], {v1[4]}' if v1 else ' | '.join(rb.tail(out, 1))))
        bl1 = windows(a1, r'^block \d+ vbrt (?P<w>c|a)$')
        c_rt = [rt_in(tl1, s, e)[0] for w, s, e in bl1 if w == 'c']
        b_rt = [rt_in(tl, s, e)[0] for w, s, e in rt_bl if w == 'b']
        cp_rt = [rt_in(tl, s, e)[0] for w, s, e in rt_bl if w == 'cp']
        c_rt, b_rt, cp_rt = ([x for x in v if x is not None] for v in (c_rt, b_rt, cp_rt))
        g, why = g11(c)
        if c_rt and b_rt:
            mz = mde_launch(g, 1, len(b_rt)) if g else None
            notes.append(f'cross-launch check B(S2) - C(S1): {statistics.fmean(b_rt) - statistics.fmean(c_rt):+.3f} ms; CP(S2) - C(S1) '
                         f'(the pin build with today\'s path vs today): {statistics.fmean(cp_rt) - statistics.fmean(c_rt) if cp_rt else float("nan"):+.3f} ms; '
                         + (f'G11 lab estimate of the launch noise (FG off, {g11_df(g)}; not an MDE for FG starts) {mz:.3f} ms' if mz else f'no MDE: {why}'))
        g1 = gpu_pairs(vb_blocks(tl1, windows(a1, r'^block \d+ vbgpu (?P<w>c|a)$')), 'c', 'a', ('gbuffer', 'flat', 'cascade'))
        notes.append('GPU per pass A - C (S1, report): ' + ', '.join(f'{k} {f3(v["mean"], 4) if v else "-"}' for k, v in g1.items()))
    else:
        notes.append('S1 (vbpin_c) not flown: no observe-mode load, no cross-launch check')
    if rt_kill or g_bad:
        why = (['render thread: ' + ('slower' if verd == 'NO-GO' or exact else f'gain surely below {VB_RT_GAIN} ms (CI low end {lo:+.3f})')] if rt_kill else []) + \
              ([f'GPU per pass over +{VB_GPU_MAX} ms (CI above): ' + ', '.join(g_bad)] if g_bad else [])
        return 'KILL', notes + ['kill: ' + '; '.join(why)], used
    if g_missing:
        return 'NO DATA', notes + ['GPU per pass not measured for: ' + ', '.join(g_missing) + ' (no full vb spread line in a GPU block)'], used
    if rt_ok and not g_over and exact and ni_margin is not None:
        return 'PASS', notes + [f'non-inferior: the one-sided 95 % upper bound is under +{ni_margin} ms ({"faster" if hi < 0 else "faster not shown"}; '
                                f'the gain itself is judged in the cumulative A/B)'], used
    if rt_ok and not g_over:
        return 'PASS', notes + ([f'exact lever: faster by {-diff:.3f} ms (CI below 0); ' + ('at or above' if diff <= -VB_RT_GAIN else 'below')
                                 + f' the {VB_RT_GAIN} ms of the PLAN, ships by the pilot\'s rule'] if exact else []), used
    if exact and ni_margin is not None:
        return 'NOT RESOLVED', notes + [f'non-inferiority not shown: the one-sided 95 % upper bound is not under +{ni_margin} ms and the lower is not above 0; '
                                        f'GPU over +{VB_GPU_MAX} ms (point): {", ".join(g_over) or "none"}'], used
    if exact:
        return 'NOT RESOLVED', notes + [f'exact lever: render thread CI {lo:+.3f}..{hi:+.3f} ms contains 0 (neither faster nor slower shown, MDE {mde:.3f}); '
                                        f'GPU over +{VB_GPU_MAX} ms (point): {", ".join(g_over) or "none"}'], used
    return 'NOT RESOLVED', notes + [f'render thread {"ok" if rt_ok else "not shown below -" + str(VB_RT_GAIN) + " ms"}; GPU over +{VB_GPU_MAX} ms (point): {", ".join(g_over) or "none"}'], used


# ---------------------------------------------------------------------------------------------------- EmptySkip2
ES2_RX = re.compile(r'empty skip2: callers .*?skipped=(\d+) .*?copies=(\d+) bytes=(\d+)')
WATCH_RX = re.compile(r'empty skip2 watch: live=(\d) covered=(\d) epoch=\d+ gaps=(\d+) \(last: ([^)]*)\)')


def r_es2(c, it, exact=False):
    """exact (block 3): no "gain surely below 0.2 ms" kill, only slower; faster with the CI below 0 passes."""
    arms = c.newest(it['name'], 'emptyskip2')
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    arm = arms[0]; notes = []
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm))); ls = [l for _, l in tl]
    na = [l for l in ls if 'empty skip2: not available' in l]
    if na:
        return 'NO DATA', [na[0].strip()[:200]], arms
    if not any('empty skip2: on (' in l for l in ls):
        return 'NO DATA', ['no "empty skip2: on" line ([RtMeasure] EmptySkip2 not in the build or never applied)'], arms
    inst = [l for l in ls if 'empty skip2: vt[8]' in l]
    if not inst:
        return 'NO DATA', ['no "empty skip2: vt[8]" line: v2 never installed'], arms
    notes.append(inst[0].strip()[:200])
    latch = [l.strip()[:220] for l in ls if 'empty skip2: latched off' in l or (re.search(r'empty skip: asked=.*latched=1', l))]
    # render thread ABBA, one launch
    code, out = c.run(it['name'], 'ab_verdict', [arm, '--a', 'off', '--b', 'on', '--group', 'es2rt', '--metric', 'rt', '--key', 'EmptySkip2'], '-rt')
    if code is None:
        return 'TOOL MISSING', ['ab_verdict.py'], arms
    v = rb.vline(out)
    # per frame: skips, read-back copies and bytes in the ON windows (the 5 s counter lines inside them / the small
    # exact2 frames there)
    on = [(s, e) for w, s, e in windows(arm, r'^block \d+ es2rt (?P<w>on|off)$') if w == 'on']
    sk = cp = by = 0; fr = 0
    for s, e in on:
        fr += rt_in(tl, s, e)[1]
        for t, l in tl:
            m = ES2_RX.search(l)
            if m and s + dt.timedelta(seconds=5) <= t <= e:
                sk += int(m.group(1)); cp += int(m.group(2)); by += int(m.group(3))
    notes.append(f'ON windows: {sk} skips, {cp} read-back copies, {by} bytes over {fr} frames -> '
                 + (f'{sk / fr:.1f} skips/frame, {cp / fr:.2f} copies/frame, {by / fr:.0f} B/frame' if fr else 'no frames counted'))
    wl = [m for m in (WATCH_RX.search(l) for l in ls) if m]
    if wl:
        notes.append(f'watch (cumulative, last line): live={wl[-1].group(1)} covered={wl[-1].group(2)} gaps={wl[-1].group(3)} (last: {wl[-1].group(4)[:80]})'
                     f'; gaps grew in {sum(1 for p, q in zip(wl, wl[1:]) if int(q.group(3)) > int(p.group(3)))} of {max(0, len(wl) - 1)} intervals')
    else:
        notes.append('no "empty skip2 watch:" line')
    # GPU: cascade ms per frame, GPU blocks off/on (the read-back copies are recorded inside the cascade passes)
    gb = vb_blocks(tl, windows(arm, r'^block \d+ es2gpu (?P<w>on|off)$'))
    gp = gpu_pairs(gb, 'off', 'on', ('cascade',), per='frame')['cascade']
    notes.append('GPU cascade ms/frame ON - OFF: ' + (f'{gp["mean"]:+.4f} [CI {gp["mean"] - gp["half"]:+.4f}..{gp["mean"] + gp["half"]:+.4f}], {gp["n"]} pairs '
                                                       '(skipped draws are empty, so this is the read-back cost net of nothing)' if gp else 'not measured'))
    # the restart with the skip on: skips again, no latch after the load
    fly2 = next((t for t, lab in rb.marks(arm) if lab.startswith('leg 2 FLY')), None)
    if fly2:
        after = [(t, l) for t, l in tl if t >= fly2]
        sk2 = sum(int(m.group(1)) for _, l in after for m in [ES2_RX.search(l)] if m)
        la2 = [l for _, l in after if 'empty skip2: latched off' in l]
        notes.append(f'after the mission restart (leg 2 FLY {fly2:%H:%M:%S}): {sk2} skips, {len(la2)} latch line(s)')
    else:
        notes.append('no leg 2 FLY mark: the restart with the skip on was not flown')
    shots = sorted(glob.glob(os.path.join(arm, 'pilot_es2_*.png')))
    notes.append('shots for the pilot (image difference = kill): ' + (', '.join(os.path.basename(x) for x in shots) or 'none'))
    if latch:
        return 'KILL', notes + ['latch (false empty): ' + latch[0]], arms
    # audit I1: a KILL needs the lever to have run. No skip in the ON windows, or the watch not covering the split filter
    # (covered=0: the skip cannot run), is an inert lever: INVALID before any render-thread or GPU rule
    inert = []
    if fr == 0 or sk == 0:
        inert.append(f'no skip counted in the ON windows ({sk} skips over {fr} frames): nothing was skipped')
    if wl and wl[-1].group(2) == '0':
        inert.append(f'watch live={wl[-1].group(1)} covered=0 in the last watch line: the write watch does not cover the split filter, '
                     'so the skip never runs')
    if inert:
        rtn = (f'render thread ON - OFF (not judged): {v[0]:+.3f} ms [CI {v[1]:+.3f}..{v[2]:+.3f}], {v[4]}: the read-back / watch cost of an inert lever'
               if v else 'render thread: no ab_verdict line')
        return 'INVALID', notes + inert + [rtn], arms
    if code == 3 or not v:
        return 'NO DATA', notes + ['render thread: ' + ' | '.join(rb.tail(out, 2))], arms
    diff, lo, hi, mde, verd = v
    notes.insert(0, f'render thread ON - OFF (ab_verdict): {diff:+.3f} ms [CI {lo:+.3f}..{hi:+.3f}], MDE {mde:.3f}, {verd}')
    an, v2, conf = abba_check(arm, tl, r'^block \d+ es2rt (?P<w>on|off)$', 'off', 'on', out)
    notes += an
    if v2:
        if v2[4] == 'INVALID':
            return 'NO DATA', notes + ['render thread: fewer than 3 clean pairs at the same FG cadence'], arms
        diff, lo, hi, mde, verd = v2
    if conf:
        return 'NOT RESOLVED', notes + [f'ON and OFF blocks not comparable (foreground differs: {conf})'], arms
    if verd == 'NO-GO':
        return 'KILL', notes + ['the render thread is slower with the skip'], arms
    if exact and lo > 0:
        return 'KILL', notes + ['exact lever: the render thread is slower with the skip (CI above 0)'], arms
    if lo > -ES_RT_GAIN and not exact:
        return 'KILL', notes + [f'gain surely below {ES_RT_GAIN} ms (CI low end {lo:+.3f})'], arms
    if gp and gp['mean'] - gp['half'] > ES_GPU_MAX:
        return 'KILL', notes + [f'GPU read-back cost over {ES_GPU_MAX} ms (CI above)'], arms
    if not gp:
        return 'NO DATA', notes + ['GPU read-back cost not measured (no full vb spread line with cascade_ms in the GPU blocks)'], arms
    if verd == 'GO' and diff <= -ES_RT_GAIN and gp['mean'] <= ES_GPU_MAX:
        return 'PASS (+ PILOT CHECK: shots)', notes, arms
    if exact and hi < 0 and gp['mean'] <= ES_GPU_MAX:
        return 'PASS (+ PILOT CHECK: shots)', notes + [f'exact lever: faster by {-diff:.3f} ms (CI below 0), below the {ES_RT_GAIN} ms of the PLAN: ships by the pilot\'s rule'], arms
    return 'NOT RESOLVED', notes, arms


# ---------------------------------------------------------------------------------------------------- A2 slots
def a2_arm(arm, word):
    """Numbers of one A2 arm over its clean windows."""
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    recs = records(arm)
    wins = [(s, e) for w, s, e in windows(arm, rf'^win \d+ a2 (?P<w>{word})$')]
    clean, drop = [], []
    for s, e in wins:
        d = dirty(tl, s, e, arm)
        (drop if d else clean).append((s, e, d))
    inw = lambda t: any(s <= t <= e for s, e, _ in clean)
    conf = {k: any(op == 'adaptive_switch' and r == k and a == 0 for _, op, r, a, _, _ in recs) for k in (40, 41, 42)}
    fell = sum(1 for _, op, r, a, _, _ in recs if op == 'adaptive_switch' and r == 40 and a == 2)
    fps_w = []
    for s, e, _ in clean:
        p = perf_in(tl, s, e)
        if p:
            fps_w.append(statistics.fmean(x['fps'] for x in p))
    secs = sum((e - s).total_seconds() for s, e, _ in clean)
    late = rep = 0; nsub = 0
    a1 = [0.0, 0]; a3 = [0.0, 0]; a2 = [0.0, 0]
    for t, op, r, a, b, c_ in recs:
        if not inw(t):
            continue
        if op == 'submission_timing' and r == 1:
            nsub += 1; rep += u16(a, 3); late += sum(u16(b, i) for i in range(4))
        elif op == 'adaptive_switch' and r == 41 and a in (1, 2, 3):
            n = u16(b, 0); sd = (c_ & 0xFFFFFFFF) / 1000.0
            tgt = {1: a1, 2: a2, 3: a3}[a]
            if n:
                tgt[0] += n * sd * sd; tgt[1] += n
    pool = lambda x: math.sqrt(x[0] / x[1]) if x[1] else None
    return dict(windows=len(wins), clean=len(clean), dropped=[f'{s:%H:%M:%S}: {"; ".join(d)}' for s, e, d in drop], conf=conf, fell=fell,
                fps=statistics.fmean(fps_w) if fps_w else None, fps_w=fps_w, minutes=secs / 60.0, late=late, rep=rep, nsub=nsub,
                sd1=pool(a1), sd2=pool(a2), sd3=pool(a3), log=rb.flightlog(arm), n1=a1[1],
                fg=rb.foreground(arm, [(s, e) for s, e, _ in clean]) if clean else rb.foreground(arm, []))


def r_a2(c, it):
    want = {'a': {40: True, 42: False}, 'b': {40: True, 42: True}, 'c': {40: False, 42: False}}
    got, used, notes = {}, [], []
    for w in 'abc':
        arms = c.newest(it['name'], f'a2_{w}')
        if arms:
            used += arms; got[w] = a2_arm(arms[0], w)
    miss = [w.upper() for w in 'abc' if w not in got]
    if miss:
        return 'NO DATA', [f'arm(s) not flown: {", ".join(miss)}'], used
    for w, x in got.items():
        bad = [f'{k}={"present" if x["conf"][k] else "absent"}' for k, v in want[w].items() if x['conf'][k] != v]
        if not x['conf'][41]:
            bad.append('41 a=0 absent (frame_contract)')
        if bad:
            return 'NO DATA', [f'{w.upper()}: OFXR configured records do not match the arm\'s keys (record {", ".join(bad)}): keys not confirmed'], used
        notes.append(f'{w.upper()}: {x["clean"]}/{x["windows"]} clean windows ({x["minutes"]:.1f} min), fps {f3(x["fps"], 2, False)}, late {x["late"]}, '
                     f'repeats {x["rep"]} ({x["nsub"]} s of submission records), real-frame judder sd (41 a=1) {f3(x["sd1"], 2, False)} ms'
                     + (f', per-refresh step sd by release (a=2) {f3(x["sd2"], 2, False)}, by content time (a=3) {f3(x["sd3"], 2, False)} ms' if w == 'b' else '')
                     + (f', free cadence fell back {x["fell"]} time(s)' if w != 'c' else '')
                     + (f'; dropped: {"; ".join(x["dropped"][:3])}' if x['dropped'] else ''))
    A, B, C = got['a'], got['b'], got['c']
    nod = []
    if A['fps'] is None or B['fps'] is None:
        nod.append('no perf line in the windows (fps)')
    if not A['nsub'] or not B['nsub']:
        nod.append('no submission_timing record (late / repeats)')
    if B['sd3'] is None:
        nod.append('no record 41 a=3 in B (frame_contract + slots)')
    # C's reference: judder.py's model of C's own log, today variant (C has no per-refresh record)
    cref = None
    if C['log']:
        jout = os.path.join(c.out, 'a2slots-judder-c.json')
        code, out = c.run(it['name'], 'judder', [jout, f'C={C["log"]}', '--variants=today'], '-c')
        if code is None:
            notes.append('report: judder.py not found (no C model)')
        else:
            try:
                cref = json.load(open(jout, encoding='utf-8'))['table']['today']['step_sd']
            except Exception:
                notes.append('report: judder.py gave no today step_sd for C: ' + ' | '.join(rb.tail(out, 1)))
    else:
        nod.append('no OFXR flight log in C')
    for w, x in got.items():
        notes.append(f'{w.upper()}: {rb.fg_text(x["fg"])} (clean windows)')
    if A['fps'] and B['fps']:
        d = 100.0 * (B['fps'] / A['fps'] - 1.0)
        se = math.sqrt(sum((statistics.stdev(x['fps_w']) / x['fps']) ** 2 / len(x['fps_w']) for x in (A, B) if len(x['fps_w']) > 1)) * 100.0
        notes.append(f'fps B vs A: {d:+.2f} % (window-level +-{1.96 * se:.2f} %, within one start: no launch term; report)')
    # step sd (audit I4): like for like, the measured real-frame sd (41 a=1) in the clean windows of both arms; the
    # judder.py model of C is a report: it reads C's whole flight log (judder.py has no time range)
    if B['sd1'] is not None and C['sd1'] is not None:
        notes.append(f'measured real-frame judder sd (41 a=1, clean windows): B {B["sd1"]:.2f} ms ({B["n1"]} frames) vs C {C["sd1"]:.2f} ms '
                     f'({C["n1"]} frames) = {B["sd1"] / C["sd1"]:.2f} x (pass <= {A2_SD_PASS}, kill >= 1.0)')
    else:
        nod.append('no record 41 a=1 in the clean windows of B or C (measured judder sd)')
    if B['sd3'] is not None and cref:
        notes.append(f'report: B per-refresh step sd (41 a=3) {B["sd3"]:.2f} ms vs judder.py today model of the whole C log {cref:.2f} ms = '
                     f'{B["sd3"] / cref:.2f} x (a model over another time range: not judged)')
    if A['nsub'] and B['nsub']:
        lr = (B['late'] / B['minutes']) / max(1e-9, A['late'] / A['minutes']) if A['late'] else (0.0 if not B['late'] else float('inf'))
        rr = (B['rep'] / B['minutes']) / max(1e-9, A['rep'] / A['minutes']) if A['rep'] else (0.0 if not B['rep'] else float('inf'))
        notes.append(f'late per min B/A {lr:.2f} x, repeats per min B/A {rr:.2f} x (report: one start per arm, flown A -> B -> C)')
    conf = [f'{p} vs {q}: {w}' for p, q in (('A', 'B'), ('B', 'C')) for w in [rb.fg_confound(got[p.lower()]['fg'], got[q.lower()]['fg'])] if w]
    notes.append("PILOT CHECK (separate): the pilot's own judder verdict on B")
    sup = ('superseded by readout_block3 rules (see PLAN.md, block 2 review): one start per arm flown A -> B -> C, so every '
           'ratio is order-confounded (repeats rise with clock time in all arms); block 3 flies A B B A')
    if nod:
        return 'NO DATA', notes + ['missing: ' + '; '.join(nod), sup], used
    if conf:
        return 'NOT RESOLVED', notes + ['arms not comparable (foreground differs): ' + '; '.join(conf), sup], used
    return 'NOT RESOLVED', notes + [sup], used


# ---------------------------------------------------------------------------------------------------- A1 worker
CK_EVAL = re.compile(r'DCS transport worker: (\d+) focus evaluations off the render thread in ([\d.]+) s \(inline (\d+)')


CK_T = re.compile(r'^(\d\d):(\d\d):(\d\d)(?:\.(\d+))?')
CK_LEAD_S, CK_TAIL_S = 240, 180     # CK_LEAD_S: no longer a cut (review rev1 #10), kept for old importers
CK_OPEN_RX = r'^(?:block|win) \d+ '      # rev19: the block / window marks of every latch reader (block5, a1live, a1 windows, refly; block4 snr/fsr only through aborted_status)
CK_INIT_RX = re.compile(r'Cheeky \S+ Standalone initializing')
CK_NO_START = ('run.json has no "started": this start\'s Cheeky lines cannot be told from an earlier start\'s '
               '(the Cheeky logs are appended across starts)')


def arm_started(arm):
    """run.json "started" (the rig's DCS start) as a naive local datetime, or None."""
    st = rb.run_json(arm).get('started')
    try:
        return rb.naive(st) if st else None
    except (ValueError, TypeError, AttributeError):
        return None


def cheeky_cut(arm):
    """-> ([(datetime, line)], problem or None): THE cut of the arm's Cheeky lines to this DCS start (review rev1 #10; every
    reader uses it). Cheeky's logs are appended across DCS starts and the rig copies them even with an old LastWriteTime, so
    a copied log holds earlier starts' lines (a1fg 20261209-1528 holds a1v's lines from 15:31 to 15:52). Per file:
      the last unbroken run (rb.last_run: no line of another day at the same time of day, review rev1 #12);
      lines at / after run.json "started" only (no time lead; a back-to-back start is closer than any lead);
      from the FIRST "Cheeky <v> Standalone initializing" line at / after "started" when the file has one: that is this
        process's Cheeky coming up. NOT the last one: Cheeky logs that line again in a burst from other threads / modules
        ~100 s later (a1fg 15:53:10 then 15:54:50-15:54:51), and this process's "interception armed" line (15:53:29) lies
        between: the last would drop it;
      up to CK_TAIL_S after the last mark (the exit lines); rev19: or up to open_block_stop when that is later (an open last
        block read up to the rig's / watchdog's stop keeps its lines).
    Lines with no time stamp follow the last stamped line (its time); those before the file's first stamp are dropped.
    No "started" -> ([], CK_NO_START): the readers make that INVALID / a problem, never a read of mixed starts."""
    st = arm_started(arm)
    if st is None:
        return [], CK_NO_START
    mk = rb.marks(arm)
    hi = mk[-1][0] + dt.timedelta(seconds=CK_TAIL_S) if mk else None
    if mk:      # rev19: never before the open last block's stop (open_block_stop of any reader's block / window marks)
        stop = open_block_stop(arm, mk, CK_OPEN_RX)[0]
        if stop is not None and stop > hi:
            hi = stop
    clock = rb.Clock(st)
    out = []
    for p in sorted(glob.glob(os.path.join(arm, 'cheeky', 'CheekyFoveatedDLSS*.log'))):
        blocks = []
        for l in rb.lines_bom(p):      # rev16: BOM-aware (CheekyFoveatedDLSS-Loader.log is UTF-16 LE; the others UTF-8)
            m = CK_T.match(l)
            if m:
                blocks.append((clock.at(m.group(1), m.group(2), f'{m.group(3)}.{m.group(4) or 0}'), [l]))
            elif blocks:
                blocks[-1][1].append(l)
        blocks = [b for b in rb.last_run(blocks) if b[0] >= st]
        init = next((i for i, b in enumerate(blocks) if CK_INIT_RX.search(b[1][0])), None)
        if init:
            blocks = blocks[init:]
        for t, ls in blocks:
            if hi is None or t <= hi:
                out += [(t, l) for l in ls]
    return out, None


def cheeky_lines(arm):
    """The lines of cheeky_cut (this DCS start only); [] without run.json "started" (cheeky_problem says why)."""
    return [l for _, l in cheeky_cut(arm)[0]]


def cheeky_problem(arm):
    """CK_NO_START when the arm's Cheeky lines cannot be cut to this start (no run.json "started"), else None."""
    return CK_NO_START if arm_started(arm) is None else None


def cadence_in(arm, clean):
    """FG cadence in the clean windows: rb.subs_per_app (the one definition, audit C1)."""
    return rb.subs_per_app(rb.present_events(arm), clean)


BLOCK_ONOFF_RX = r'^block \d+ (?P<w>on|off)$'      # readout_block5's block marks (the default of block_spans / open_block_stop)
STEPS_FAILED_RX = re.compile(r'^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d) (\S+) FAILED: ')
CK_PREFIX_RX = re.compile(r'^\d\d:\d\d:\d\d(?:\.\d+)? \[T\d+\] ')     # Cheeky's "HH:MM:SS.mmm [Tn] " line prefix
VRAM_ERR_RX = re.compile(r'VRAM (?:gate|guard)', re.I)


FAILED_END_OF_SECOND = dt.timedelta(seconds=0.999)     # rev17: the FAILED line's whole second, read as its end


def steps_lines(arm):
    """The rig's notes for one arm: the arm-local steps.log when it has lines, else exitrule.steps_lines of the rig folder (its
    steps.log; when that is missing or empty, the run folder's runner-*.txt). rev17: was steps.log only (no runner fallback)."""
    ls = rb.lines(os.path.join(arm, 'steps.log'))
    if ls:
        return ls
    import exitrule as er
    return er.steps_lines(os.path.dirname(os.path.normpath(arm)))


def rig_failed_times(arm):
    """[datetime] of the rig's "<arm> FAILED: ..." lines naming this arm (steps_lines). rev17: the line has whole-second
    precision, so each is the END of its second (+0.999 s): an event of that second is never placed after it."""
    name = os.path.basename(os.path.normpath(arm))
    return [dt.datetime.strptime(m.group(1), '%Y-%m-%d %H:%M:%S') + FAILED_END_OF_SECOND for l in steps_lines(arm)
            for m in [STEPS_FAILED_RX.match(l)] if m and m.group(2) == name]


FAILED_LINE_SRC = 'the rig\'s FAILED line (steps.log, end of its second)'


def rig_failed_at(arm, rj=None):
    """rev19 -> [(time, source)] of the rig's failure of one arm: run.json failedAt (the rig's sub-second stamp, rev11 of
    run-scenario-fgdiag.ps1, taken in the per-arm catch just before its FAILED note; rb.naive); only when it is missing or
    unreadable (runs before 2026-12-10), the FAILED lines as the end of their second (rig_failed_times)."""
    rj = rb.run_json(arm) if rj is None else rj
    try:
        if rj.get('failedAt'):
            return [(rb.naive(str(rj['failedAt'])), 'run.json failedAt')]
    except (ValueError, TypeError, AttributeError):
        pass
    return [(t, FAILED_LINE_SRC) for t in rig_failed_times(arm)]


def _watchdog_at(rj):
    """[(time, source)] of run.json watchdog "at" of an abort (exit 3)."""
    wd = rj.get('watchdog')
    if isinstance(wd, dict) and wd.get('at') and str(wd.get('exit')) == '3':
        try:
            return [(rb.naive(str(wd['at'])), 'run.json watchdog "at" (abort)')]
        except (ValueError, TypeError):
            pass
    return []


def _early_now(arm):
    return [(t, 'the watchdog snapshot\'s "early-now" (early\\marks.tsv)') for t, lab in rb.marks(os.path.join(arm, 'early'))
            if lab == 'early-now']


def open_block_stop(arm, mk=None, rx=BLOCK_ONOFF_RX):
    """rev13 (readout_block5, review 12 #1; rev16: shared here, every latch reader) -> (time, source) where an OPEN last block
    ends (its mark, matching rx, is the arm's last mark: the start was cut inside it, e.g. by a watchdog abort), or (None, '').
    The earliest after the block's mark of the sub-second sources: the watchdog snapshot's "early-now"
    (<arm>\\early\\marks.tsv), run.json "watchdog" "at" of an abort (exit 3); rev18: both only when run.json watchdog exit is 3
    (a watchdog that did not abort stopped nothing). rev17: only when neither lies after the mark, the
    rig's "<arm> FAILED: ..." line (steps_lines), as the end of its whole second (rig_failed_times); rev19: run.json failedAt
    (sub-second) in its place when the rig stamped it (rig_failed_at). None found -> (None, ''): open (the Cheeky cut ends
    at the last mark + CK_TAIL_S)."""
    mk = rb.marks(arm) if mk is None else mk
    if not mk or not re.match(rx, mk[-1][1]):
        return None, ''
    s = mk[-1][0]
    rj = rb.run_json(arm)
    wd = rj.get('watchdog')
    aborted = isinstance(wd, dict) and str(wd.get('exit')) == '3'      # rev18: early-now / "at" only of an abort (exit 3)
    cand = sorted(x for x in (_early_now(arm) + _watchdog_at(rj) if aborted else []) if x[0] > s)
    if not cand:
        cand = sorted(x for x in rig_failed_at(arm, rj) if x[0] > s)     # rev19: failedAt, else the FAILED line
    return cand[0] if cand else (None, '')


def block_spans(mk, stop=None, rx=BLOCK_ONOFF_RX):
    """rev12 (readout_block5; rev16: shared here): [(label, start mark, end or None)] of the marks matching rx: end = the next
    mark of any label ("post off", "end", ...); for the last mark: `stop` (open_block_stop, the watchdog / rig stop time), else
    None (open to the end of the log)."""
    out = []
    for i, (t, lab) in enumerate(mk):
        if re.match(rx, lab):
            out.append((lab, t, mk[i + 1][0] if i + 1 < len(mk) else stop))
    return out


def arm_block_spans(arm, rx, mk=None):
    """rev16: block_spans of the arm's marks matching rx, an open last block ended at open_block_stop -> (spans, stop, source)."""
    mk = rb.marks(arm) if mk is None else mk
    stop, src = open_block_stop(arm, mk, rx)
    return block_spans(mk, stop, rx), stop, src


def nr_latch_in(ck, spans):
    """rev15 (readout_block5's DLSS 5 latch rule, cum_nr_latch / _read_item, for a1live, a1worker and refly a1live): the first
    DLSS 5 (DLSS-NR) latch line (cheeky_lines.nr_latch) inside the measured blocks. ck = [(datetime, line)] of this start's
    Cheeky lines (cheeky_cut); spans = [(label, mark, end)] of the blocks / windows (inside = from the first mark to the last
    end). -> None, or dict(t, line, text, where, cut, device_lost, codes): where = the block it fell in (else 'between the
    blocks'); cut = that block's mark (between the blocks: the line's time); text = the line without Cheeky's time / thread
    prefix. Only the blocks whose mark lies before cut are judged (A and B from the latch's block on run without DLSS 5); a
    device-lost code -> KILL whatever the blocks before show (block5 rev14).
    rev16: spans come from block_spans (every reader): the last block of a cut start (its mark the arm's last mark) ends at
    open_block_stop, or is open (end None: to the end of this start's Cheeky lines); block_windows dropped it, so a latch
    inside the block the start was cut in was never seen."""
    sp = sorted((x for x in spans if x[1] is not None), key=lambda x: x[1])
    if not sp:
        return None
    hi = sp[-1][2]
    for t, l in ck:
        if t < sp[0][1] or (hi is not None and t >= hi):
            continue
        info = cl.nr_latch(l)
        if not info:
            continue
        cur = next((x for x in sp if x[1] <= t and (x[2] is None or t < x[2])), None)
        return dict(t=t, line=l.strip()[:220], text=CK_PREFIX_RX.sub('', l.strip())[:220], where=cur[0] if cur else 'between the blocks',
                    cut=cur[1] if cur else t, **info)
    return None


def rig_crash_file(arm, dcs_logs=None):
    """rev17 -> the path of run.json "crash" or None. The rig (run-scenario-fgdiag.ps1) stores the bare NAME of the first
    <SavedGamesDcs>\\Logs\\dcs.*.crash written after the flight's start (SavedGamesDcs: DCSC_SAVED_GAMES_DCS, default
    %USERPROFILE%\\Saved Games\\DCS; not recorded in run.json), so it is resolved in dcs_logs (default exitrule.DCS_LOGS, the
    rig's default and the readers' --dcs-logs default); an absolute path is taken as is. Kept only when the file exists and was
    written at / after run.json "started" (when known): a later DCS run does not reuse an older crash file's time."""
    import exitrule as er
    rj = rb.run_json(arm)
    c = rj.get('crash')
    if not c:
        return None
    p = str(c) if os.path.isabs(str(c)) else os.path.join(dcs_logs or er.DCS_LOGS, os.path.basename(str(c)))
    if not os.path.isfile(p):
        return None
    st = arm_started(arm)
    try:
        if st is not None and dt.datetime.fromtimestamp(os.path.getmtime(p)) < st:
            return None
    except OSError:
        return None
    return p


def arm_error_time(arm, dcs_logs=None):
    """rev16 (the user's rule) -> (time, source) of the rig's / watchdog's error of one arm, or (None, ''): the EARLIEST of
    run.json watchdog "at" of an abort (exit 3), the watchdog snapshot's "early-now" (early\\marks.tsv, only when the watchdog
    aborted the start: rev19, run.json watchdog exit 3 only, as open_block_stop; was also a watchdog tag in run.json error), a crash file (its time: dcs*.crash / *.dmp in the arm folder; rev17: run.json "crash" resolved in the
    DCS Logs folder, rig_crash_file), the rig's close start (rev18: run.json closeStarted, sub-second; the "closing DCS (rig
    close starts)" note only when closeStarted is missing, read through steps_lines(arm) and taken as the end of its second,
    rig_close_start); rev17: the rig's "<arm> FAILED: ..." line (whole seconds) only when none of the sub-second sources
    (watchdog "at", early-now, crash file) exists, and then as the end of its second (rig_failed_times); rev19: in that place
    run.json failedAt (sub-second) when the rig stamped it, the FAILED line only for old runs (rig_failed_at)."""
    rj = rb.run_json(arm)
    wd = rj.get('watchdog')
    aborted = isinstance(wd, dict) and str(wd.get('exit')) == '3'
    cand = list(_watchdog_at(rj))
    if aborted:         # rev19: early-now only of an abort (exit 3), as open_block_stop
        cand += _early_now(arm)
    crash = glob.glob(os.path.join(arm, '**', 'dcs*.crash'), recursive=True) + glob.glob(os.path.join(arm, '**', '*.dmp'), recursive=True)
    rc = rig_crash_file(arm, dcs_logs)
    if rc:
        crash.append(rc)
    for p in crash:
        try:
            cand.append((dt.datetime.fromtimestamp(os.path.getmtime(p)), f'the crash file {os.path.basename(p)}'))
        except OSError:
            pass
    if not cand:        # rev17: no sub-second source: the FAILED line, at the end of its second (rev19: run.json failedAt first)
        cand = rig_failed_at(arm, rj)
    cand += rig_close_start(arm, rj)
    if cand:
        return min(cand, key=lambda x: x[0])
    return None, ''


def rig_close_start(arm, rj=None):
    """rev18 -> [(time, source)] of the rig's close start of one arm: run.json closeStarted (the rig's sub-second stamp, rb.naive);
    only when it is missing or unreadable, the rig's "closing DCS (rig close starts)" note (exitrule.rig_close_facts on
    steps_lines(arm), the same notes as the FAILED line) as the END of its whole second (+0.999 s); none -> []. rev19: the rig
    (rev11) also stamps closeStarted when its finally's cleanup closes DCS (an aborted arm: Stop-RigFlight never ran)."""
    rj = rb.run_json(arm) if rj is None else rj
    try:
        if rj.get('closeStarted'):
            return [(rb.naive(str(rj['closeStarted'])), 'run.json closeStarted')]
    except (ValueError, TypeError):
        pass
    import exitrule as er
    try:
        cs = er.rig_close_facts(os.path.normpath(arm), steps_lines(arm))['start']
    except Exception:       # the rig's notes are optional evidence here
        cs = None
    return [(cs + FAILED_END_OF_SECOND, 'the rig\'s "closing DCS" note (steps.log, end of its second)')] if cs else []


def _hms(t):
    return f'{t:%H:%M:%S}.{t.microsecond // 1000:03d}'


def nr_keep_through(errs, lost, dcs_logs=None):
    """rev16 (the user's rule, ONE for block5 cum_*, block3 a1live / a1worker, refly a1live): does a device-lost DLSS 5 latch
    KILL stand through the rig's / watchdog's errors? errs = [(arm, error)] (rb.arm_errors); lost = [(arm, nr)] (nr_latch_in
    results with a device-lost code that made the KILL). -> (keep, notes).
      a VRAM gate / guard error of ANY arm: never overridden (the reader's NO DATA (VRAM) / aborted stands; the earliest latch
        is named);
      rev17: each latch is judged on its OWN arm (earliest latch first): the KILL stands when any latch's arm has no error, or
        the latch came before its arm's error time (arm_error_time); a latch whose arm has an error with no time at all, or
        whose latch is not before it, does not keep the KILL by itself; another arm's error never undoes a latch read from
        its own start. The note names the latch judged (the one that keeps the KILL, else every one that failed)."""
    if not lost:
        return False, []
    if not errs:
        return True, []
    nm = lambda a: os.path.basename(os.path.normpath(a))
    key = lambda a: os.path.normcase(os.path.abspath(a))
    lat = lambda a, n: (f'the device-lost DLSS 5 (DLSS-NR) latch at {_hms(n["t"])} in {n["where"]} of {nm(a)} '
                        f'({", ".join(n.get("codes") or [])}: {n.get("text") or n.get("line")})')
    order = sorted(lost, key=lambda x: x[1]['t'])
    vr = [(a, e) for a, e in errs if VRAM_ERR_RX.search(e or '')]
    if vr:
        return False, [f'{lat(*order[0])}: not read over the rig\'s VRAM error of {nm(vr[0][0])} ("{vr[0][1][:160]}"): a VRAM gate / guard '
                       'error stands (rev16), the KILL is not given']
    by_arm = {}
    for a, e in errs:
        by_arm.setdefault(key(a), []).append(e)
    lost_keys = {key(a) for a, _ in lost}
    other = [f'{nm(a)} (another start, not a latch\'s): "{e[:120]}"' for a, e in errs if key(a) not in lost_keys]
    oth = f'; the rig also reports {"; ".join(other)}' if other else ''
    why = []
    for a, nr in order:
        mine = by_arm.get(key(a), [])
        es = '; '.join(f'"{e[:160]}"' for e in mine)
        if not mine:
            return True, [f'{lat(a, nr)}: its own start ({nm(a)}) has no rig / watchdog error{oth}: the KILL stands (rev15/rev16/rev17: '
                          'each latch is judged on its own arm; a device loss read from the logs is not hidden as NO DATA / INVALID)']
        te, src = arm_error_time(a, dcs_logs)
        if te is None:
            why.append(f'{lat(a, nr)}: the rig\'s error of {nm(a)} ({es}) has no time (no watchdog "at", early-now, crash file, FAILED '
                       'line, "closing DCS" note or closeStarted): the latch is not shown before it')
            continue
        if nr['t'] < te:
            return True, [f'the rig reports {nm(a)}: {es} at {_hms(te)} ({src}){oth}; {lat(a, nr)} came before it: the KILL stands '
                          '(rev15/rev16: a device loss read from the logs before the error is not hidden as NO DATA / INVALID (watchdog); '
                          'rev17: judged on its own arm)']
        why.append(f'{lat(a, nr)}: not before the rig\'s error of {nm(a)} at {_hms(te)} ({src}: {es})')
    return False, [f'{w}: the error stands, the KILL is not given (rev16/rev17)' for w in why]


def nr_kill_through(st, errs, notes, lost, dcs_logs=None):
    """rev16: a reader's main(): True when st is a device-lost latch KILL that stands through errs (nr_keep_through; its note
    first in notes); False otherwise (any note of the latch first in notes; the caller's rb.aborted_status follows). rev18:
    dcs_logs = the reader's --dcs-logs (run.json "crash" is resolved there, rig_crash_file)."""
    if not lost or not errs or not str(st).startswith('KILL'):
        return False
    keep, kn = nr_keep_through(errs, lost, dcs_logs)
    notes[0:0] = kn
    return keep


def nr_kill_note(nr):
    """rev15: the KILL note of a device-lost DLSS 5 latch inside the blocks (block5 rev14 wording)."""
    return (f'DLSS 5 (DLSS-NR) latch inside the blocks at {nr["t"]:%H:%M:%S} in {nr["where"]} (device lost: {", ".join(nr["codes"])}): KILL, '
            f'the latch says the device was lost while the lever was measured; a KILL whatever the blocks before it show (block5 rev14 rule): {nr["line"]}')


def nr_cut_note(nr, kept):
    """rev15: the note of a DLSS 5 latch (no device-lost code) inside the blocks: only the blocks before its block are judged."""
    return (f'DLSS 5 (DLSS-NR) latch inside the blocks at {nr["t"]:%H:%M:%S} in {nr["where"]}: the blocks from its block on run without '
            f'DLSS 5, A and B alike; only the {kept} block(s) fully before it are judged (block5 rule): {nr["line"]}')


def ck_timed(arm):
    """[(datetime, line)] of the arm's Cheeky lines with an HH:MM:SS stamp, cut to this DCS start (cheeky_cut)."""
    return [(t, l) for t, l in cheeky_cut(arm)[0] if CK_T.match(l)]


def a1_arm(arm, word):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    recs = records(arm)
    # rev15: block5's DLSS 5 latch rule: the windows from the latch's window on are not read (a device loss: the reader KILLs)
    wrx = rf'^win \d+ a1 (?P<w>{word})$'
    bw = rb.block_windows(rb.marks(arm), wrx, SETTLE)
    # rev16: the shared spans (an open last window of a cut start included, rb2.block_spans / open_block_stop)
    nr = nr_latch_in(ck_timed(arm), arm_block_spans(arm, wrx)[0]) if not cheeky_problem(arm) else None
    wins = [(s, e) for lab, w, s, e, m in bw if not nr or m < nr['cut']]
    # rev16: the windows kept before the latch that readout_block3 reads: window 1 (the warm-up) is never read there
    nr_kept = sum(1 for lab, w, s, e, m in bw if (not nr or m < nr['cut']) and not re.match(r'^win 1 ', lab))
    dirt = [(s, e, dirty(tl, s, e, arm)) for s, e in wins]
    clean = [(s, e) for s, e, d in dirt if not d]
    rt_w = rt_f = 0.0
    for s, e in clean:
        r, f = rt_in(tl, s, e)
        if r is not None:
            rt_w += r * f; rt_f += f
    gpu = [b / 1000.0 for t, op, r, a, b, c_ in recs if op == 'adaptive_throughput' and r == 1 and b > 0 and any(s <= t <= e for s, e in clean)]
    pf = rb.perf_p95(tl)
    inw = [(t, f, p) for t, f, p in pf if any(s <= t <= e for s, e in clean)]
    hev, _ = rb.hitch_events(pf, rb.leg_starts(arm), clean)     # merged events (audit I6)
    mins = sum((e - s).total_seconds() for s, e in clean) / 60.0
    util = [x['dcs'] for s, e in clean for x in perf_in(tl, s, e) if x['dcs'] is not None]
    ck = cheeky_lines(arm)
    import exitrule as er
    ini = er.ini_text(os.path.join(arm, 'cheeky-ini-flown.ini')) or ''     # rev15: BOM-aware (a UTF-16 copy read as UTF-8 had no key)
    key = re.search(r'(?mi)^\s*DcsTransportWorker\s*=\s*(\S+)', ini)
    ev = [(int(m.group(1)), int(m.group(3))) for l in ck for m in [CK_EVAL.search(l)] if m]
    return dict(rt=rt_w / rt_f if rt_f else None, gpu=statistics.fmean(gpu) if gpu else None, fps=statistics.fmean(f for _, f, _ in inw) if inw else None,
                hitch=len(hev) / mins if mins else None, hev=hev, mins=mins, util=statistics.fmean(util) if util else None, windows=len(wins), clean=len(clean),
                engaged=[l.strip()[:160] for l in ck if 'DCS transport worker engaged' in l], notused=[l.strip()[:160] for l in ck if 'DCS transport worker not used' in l],
                # rev13: the worker's own failure lines only (cheeky_lines; was 'stopped for this session' anywhere, which also
                # matched Cheeky's DLSS 5 latch "DLSS-NR stopped for this session ..."): stopped = the failures other than a give-up
                stopped=[l.strip()[:160] for l in ck if cl.worker_failure(l) and cl.gaveup_after_s(l) is None],
                gaveup=[l.strip()[:160] for l in ck if cl.gaveup_after_s(l) is not None],
                nrlatch=[l.strip()[:160] for l in ck if cl.nr_latch(l)], nr=nr, nr_kept=nr_kept, arm=arm,
                watchdog=sum(1 for l in ck if 'transport worker watchdog: the render thread has waited' in l), ck=len(ck),
                key=key.group(1).strip().lower() if key else None, off=sum(o for o, _ in ev), inline=sum(i for _, i in ev),
                leg2=any(lab.startswith('leg 2 FLY') for _, lab in rb.marks(arm)), cad=cadence_in(arm, clean),
                dropped=[f'{s:%H:%M:%S}: {"; ".join(d)}' for s, e, d in dirt if d], fg=rb.foreground(arm, clean) if clean else rb.foreground(arm, []),
                build=rb.build_id(arm))


def r_a1(c, it):
    """Audit M5: block 2's own cross-start rule (G11's lab sd, the FG-cadence exclusion) is superseded; the four starts
    are read with readout_block3.py's pooled rule (window 1 dropped, launch sd floor, outside-cause exclusions only)."""
    import readout_block3 as rb3
    if not getattr(c.a, 'block2_run', ''):
        c.a.block2_run = c.a.run
    st, notes, used = rb3.r_a1(c, it)
    notes.append('DLSS 5 toggle (LIVE_PLAN): not scripted (no verified live path); the pilot does it in the confirmation flight')
    return st, ['read with readout_block3 rules (the block 2 A1 rule superseded; see PLAN.md, block 2 review)'] + notes, used


# ---------------------------------------------------------------------------------------------------- main
LABEL = {'vbpin': 'VB pin at creation (2 starts)', 'emptyskip2': 'EmptySkip v2 (1 start)', 'a2slots': 'A2 free cadence slots (3 starts)',
         'a1worker': 'A1 Cheeky transport worker (4 starts)'}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ')
    ap.add_argument('--plan', default=os.path.join(HERE, 'plan2.json'))
    ap.add_argument('--block1-run', default='')
    ap.add_argument('--judder', default='')
    ap.add_argument('--substitute', default='')
    ap.add_argument('--heavy-mission', default='')
    ap.add_argument('--dcs-logs', default='')     # rev18: the DCS Logs folder for run.json "crash" (default exitrule.DCS_LOGS)
    ap.add_argument('--out', default='')
    a = ap.parse_args(argv)
    a.out = a.out or os.path.join(a.run, 'readout-block2.md')
    plan = json.load(open(a.plan, encoding='utf-8-sig'))
    c = Ctx2(a)
    fn = {'vbpin': r_vbpin, 'emptyskip2': r_es2, 'a2slots': r_a2, 'a1worker': r_a1}
    rows, body = [], []
    for it in plan['blocks']['block2']['items']:
        c.older = []
        c.nr_lost = []          # rev16: [(arm, latch)] of a device-lost DLSS 5 latch KILL (a1worker via readout_block3.r_a1)
        try:
            st, notes, arms = fn[it['name']](c, it)
        except Exception as e:      # a read-out that breaks on odd data must not hide the others
            st, notes, arms = 'ERROR', [f'{type(e).__name__}: {e}'], []
        own = [y for x in it.get('arms', []) for y in c.newest(it['name'], x['name'])] if not a.substitute else []
        errs = rb.arm_errors(sorted(set(arms) | set(own)))
        for arm, e in errs:
            notes.insert(0, f'arm {os.path.basename(arm)} aborted by the rig: {e[:200]}')
        if not nr_kill_through(st, errs, notes, c.nr_lost, a.dcs_logs or None):     # rev16: the shared device-lost latch rule (rev18: --dcs-logs)
            st = rb.aborted_status(st, errs, notes)
        notes += [rb.arm_info(x) + ' (whole arm)' for x in sorted(set(arms))]
        if a.heavy_mission:
            for arm in sorted(set(arms)):
                flown = next((m.group(1).strip() for l in rb.lines(os.path.join(arm, 'dcs.log')) for m in [re.search(r'Dispatcher \(Main\): loadMission (.+)$', l)] if m), '')
                if flown and os.path.basename(flown).lower() != os.path.basename(a.heavy_mission).lower():
                    notes.insert(0, f'{os.path.basename(arm)} flew {os.path.basename(flown)}, not the heavy mission'); st = 'NO DATA'
        notes += list(dict.fromkeys(c.older))
        rows.append(f'| {it["name"]} | {LABEL.get(it["name"], "")} | **{st}** | {len(set(arms))} |')
        body.append(f'### {it["name"]}: {LABEL.get(it["name"], "")} -> {st}\n')
        body.append(f'Arm folders: {", ".join(os.path.basename(x) for x in sorted(set(arms))) or "none"}\n')
        body += [('- ' + n) if not n.startswith('|') else n for n in notes]
        body.append('')
    md = [f'# Read-out block2: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_block2.py; tools of {a.repo}.' +
          (f' DRY RUN: every arm read from {a.substitute}.' if a.substitute else ''), '',
          '| item | what | verdict | arms |', '|---|---|---|---|'] + rows + ['', '## Items', ''] + body + \
         ['## Commands run', ''] + ['- ' + x for x in c.cmds] + ['']
    with open(a.out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    print('\n'.join(rows))
    print('wrote', a.out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
