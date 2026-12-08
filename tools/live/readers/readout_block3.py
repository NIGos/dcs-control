"""Read-out of block 3 (2026-12-08), the refly block: vbpin (16 ABBA blocks per start), a2slots (A B B A, two matched
pairs; since the rig of 2026-12-08 six starts A1 B1 C1 C2 B2 A2, C mandatory; no a2c item), a1worker (2 starts, pooled with block 2's 4), a1live (DcsTransportWorker switched
live, ABBA in one start), optional emptyskip2 (after the watch fix), fardepth (shots + OpenXR captures), trim2 (trim at
FLY +180 s against a control start), exitcheck (DCS's exit). Read only; standard library; the helpers of
readout_block1.py (rb) and readout_block2.py (rb2), same folder.

  py -3 -I readout_block3.py --run <go-fgdiag runs\\<stamp> folder> [--repo <checkout>] [--plan plan3.json]
                             [--block2-run <block 2 round>] [--block1-run <block 1 round>] [--judder <judder.py>]
                             [--dcs-logs <Saved Games\\DCS\\Logs>] [--heavy-mission <.miz>] [--out <file.md>]

Verdicts as blocks 1-2 (PASS / KILL / REPORT / PILOT CHECK / NO DATA / NOT RESOLVED / INVALID / TOOL MISSING), plus
FAIL (exitcheck: DCS did not exit cleanly) and NOT FLOWN (an optional item with no arm folder).
Rules new in block 3 (block 2 verdicts and the review of blocks 1-2, 2026-12-08):
  exact levers (vbpin, emptyskip2, A1): the pilot's rule, they ship even when the gain is small: no "gain surely below
    X" kill, only "slower" (the 95 % interval above 0) or a worse GPU / hitch / defect kills; faster with the interval
    below 0 passes.
  A2: per matched pair (A1/B1, B2/A2); a criterion passes or kills only when both pairs say so, else NOT RESOLVED.
    Render thread B - A > +0.5 ms in both pairs kills; repeats / late ratios need >= A2_COUNT_FLOOR events; NO DATA
    without record 41 a=3 in a B start; step sd only against a flown C.
  A1 across starts: window 1 of each start dropped; launch-to-launch sd from the pooled starts (floor A1_SD_FLOOR while
    an arm has fewer than 5 starts); a watchdog "wait ended after >= 100 ms (worker idle)" is a defect (KILL).
  legs come from the FLY marks / run.json (rb.leg_starts); a perf-line gap no FLY explains is a hitch.
Measurement audit 2026-12-08 (I1-I6, M1-M12; the coordinator's foreground rules):
  primary criterion per item (M9); every other criterion is a guard that kills only at 99 % (or, where two matched
  pairs must both say so, at 97.5 % one-sided per pair: ~0.06 % jointly, stricter than 99 %):
    vbpin       render thread B - CP (ABBA, one start); guard GPU per pass.
    a2slots     step sd: the measured real-frame judder sd (41 a=1) of B against a flown C, clean windows of both (I4;
                judder.py's model of C covers C's whole log, it has no time range: report only). Without C: NOT
                RESOLVED. Guards: repeats / late (count floor), render thread B - A over 0.5 + 1.96 sqrt(2) sd_launch in
                both pairs (sd_launch = max(A1_SD_FLOOR, the sd measured between same-arm starts), I5). fps: report
                only (no launch term exists for fps, I5).
    a1worker    render thread ON - OFF, start means pooled over starts of one build (M12); guards: hitches (I6).
    a1live      render thread ON - OFF (ABBA, one start); guards GPU p90, hitches (>= 3 more merged events in ON and an
                exposure-weighted Poisson test at 95 %, I6), watchdog defects.
    emptyskip2  render thread ON - OFF; no skip or covered=0: INVALID first (I1).
    trim2       the +10 s change net of the control's change over the same FLY offsets (interpolated, M7).
    exitcheck   the exit itself.
  dirty windows: user activity (steps.log, 30 s lead before the mark, I2), other processes over the arm's baseline + 5
    points (M2), governor; arms flown with run.json keepDcsFront: DCS not in front > 10 % of a window's samples. Older
    arms: arms whose foreground differs (top process, or DCS-in-front share > 20 points apart) are not compared.
  A1 starts are left out only for an outside cause (foreground, every window dirty), never for their FG cadence: each
    start's cadence and the ON - OFF cadence shift are an outcome line.
  an aborted arm (run.json error): NO DATA (aborted), except exitcheck (I3).
Exit 0 when the summary was written.
"""
import argparse, datetime as dt, glob, json, math, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402

A2_COUNT_FLOOR = 20       # repeats / late events per start (A and B) before a ratio may pass or kill
A2_RT_KILL = 0.5          # B render thread more than +0.5 ms over A in both pairs: kill
A2_PIN_SHARE = 0.98       # one cadence in >= 98 % of the seconds of every start: the scene sits at a cap
A1_SD_FLOOR = 1.0         # ms: launch-to-launch sd floor for FG / pilot-mission starts (block 2: a1_on1 vs a1_on2 2.4 ms apart)
A1_SD_MIN_STARTS = 5      # below this many starts per arm the floor applies
A1_TARGET = 0.5           # ms: the gain the starts-needed estimate is for (PLAN's A1 pass)
A1_WATCHDOG_MS = 100.0    # "the render thread's wait ended after N ms (worker idle)" with N >= this: a defect
TRIM_AT_MIN = 150         # s after FLY: the trim must fire where the controls are flat
TRIM_PASS, TRIM_KILL = -100.0, -50.0
EXIT_GRACE_S = 180        # crash files up to 3 min after the arm's end
DCS_LOGS = os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs')
SETTLE = rb2.SETTLE
T975 = rb2.T975


def t975(df):
    return T975.get(df, 1.96 if df > 10 else 12.706)


def f3(v, p=3, sign=True):
    return rb2.f3(v, p, sign)


def fly_times(arm):
    return rb.leg_starts(arm)


# ---------------------------------------------------------------------------------------------------- vbpin, emptyskip2
def r_vbpin(c, it):
    return rb2.r_vbpin(c, it, exact=True)


def r_es2(c, it):
    st, notes, arms = rb2.r_es2(c, it, exact=True)
    if not arms:
        return st, notes, arms
    wl = [m for m in (rb2.WATCH_RX.search(l) for l in rb.lines(rb.qvlog(arms[0]))) if m]
    if wl and wl[-1].group(2) == '0':     # rb2.r_es2 already gave INVALID before any KILL (audit I1)
        notes.append('covered=0 is block 2\'s fault: the watch fix is not in this build')
    if not wl:
        notes.append('no "empty skip2 watch:" line: the watch fix cannot be confirmed')
    return st, notes, arms


# ---------------------------------------------------------------------------------------------------- A2 (A B B A)
def a2_start(arm, word):
    """rb2.a2_arm plus render thread, repeats per window and the cadence shares of one A2 start."""
    x = rb2.a2_arm(arm, word)
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    recs = rb2.records(arm)
    wins = [(s, e) for _, w, s, e, _ in rb.block_windows(rb.marks(arm), rf'^win \d+ a2 (?P<w>{word})$', SETTLE)]
    clean = [(s, e) for s, e in wins if not rb2.dirty(tl, s, e, arm)]
    rt_w = rt_f = 0.0
    for s, e in clean:
        r, f = rb2.rt_in(tl, s, e)
        if r is not None:
            rt_w += r * f; rt_f += f
    x['rt'] = rt_w / rt_f if rt_f else None
    per = []
    for k, (s, e) in enumerate(wins, 1):
        rep = sum(rb2.u16(a, 3) for t, op, r, a, b, c_ in recs if op == 'submission_timing' and r == 1 and s <= t <= e)
        per.append(f'w{k} {s:%H:%M} {rep}{"" if (s, e) in clean else " (dirty)"}')
    x['per_window'] = per
    cs = [(t, f) for t, f in rb.cadence_seconds(arm) if any(s <= t <= e for s, e in clean)]
    tot = [sum(f[i] for _, f in cs) for i in range(3)]
    n = sum(tot)
    x['share'] = [v / n for v in tot] if n else None
    x['start'] = wins[0][0] if wins else None
    x['a3'] = x['sd3'] is not None
    return x


A2_STARTS = (('a2_a1', 'a'), ('a2_b1', 'b'), ('a2_c1', 'c'), ('a2_c2', 'c'), ('a2_b2', 'b'), ('a2_a2', 'a'))
A2_PAIRS_A = (('A1/B1', 'a2_a1', 'a2_b1'), ('B2/A2', 'a2_a2', 'a2_b2'))     # B vs A, matched in clock time (guards)
A2_PAIRS_C = (('C1/B1', 'a2_c1', 'a2_b1'), ('C2/B2', 'a2_c2', 'a2_b2'))     # B vs C, adjacent starts (primary: step sd)


def a2_launch_sd(got):
    """(sd used, sd measured, df) of the launch-to-launch render-thread noise of A2: the sd between the two starts of each
    arm (A1/A2, B1/B2, C1/C2), pooled (df = number of arms with both starts), floored at A1_SD_FLOOR (audit I5)."""
    ss = df = 0
    for a, b in (('a2_a1', 'a2_a2'), ('a2_b1', 'a2_b2'), ('a2_c1', 'a2_c2')):
        x, y = (got.get(a) or {}).get('rt'), (got.get(b) or {}).get('rt')
        if x is not None and y is not None:
            ss += (x - y) ** 2 / 2.0; df += 1
    sm = math.sqrt(ss / df) if df else None
    return max(sm or 0.0, A1_SD_FLOOR), sm, df


def pair_crit(A, B, sd_launch=A1_SD_FLOOR):
    """Per matched pair: {criterion: (verdict, text)}. fps: 'report' (window-level noise only; no launch term exists for
    fps, audit I5). repeats / late: count-floor rule. render thread: a guard, kill only when B - A exceeds
    A2_RT_KILL + 1.96 sqrt(2) sd_launch (audit I5)."""
    out = {}
    if A['fps'] and B['fps']:
        d = 100.0 * (B['fps'] / A['fps'] - 1.0)
        se = math.sqrt(sum((statistics.stdev(x['fps_w']) / x['fps']) ** 2 / len(x['fps_w']) for x in (A, B) if len(x['fps_w']) > 1)) * 100.0
        out['fps'] = ('report', f'fps B vs A {d:+.2f} % (+-{1.96 * se:.2f} within the starts; launch noise not included)')
    if A['nsub'] and B['nsub'] and A['minutes'] and B['minutes']:
        rr = (B['rep'] / B['minutes']) / (A['rep'] / A['minutes']) if A['rep'] else None
        lr = (B['late'] / B['minutes']) / (A['late'] / A['minutes']) if A['late'] else None
        txt = f'repeats A {A["rep"]} / B {B["rep"]}, late A {A["late"]} / B {B["late"]}'
        if B['rep'] < A2_COUNT_FLOOR and B['late'] < A2_COUNT_FLOOR:
            v = 'pass'; txt += f' (B below the count floor {A2_COUNT_FLOOR}: no ratio, nothing to worsen)'
        elif A['rep'] < A2_COUNT_FLOOR or A['late'] < A2_COUNT_FLOOR or rr is None or lr is None:
            v = 'kill' if (rr is not None and A['rep'] >= A2_COUNT_FLOOR and rr > rb2.A2_REP_KILL) else 'open'
            txt += f' (A below the count floor {A2_COUNT_FLOOR}: ratio not used)' if v == 'open' else f', repeats B/A {rr:.2f} x'
        else:
            v = 'kill' if rr > rb2.A2_REP_KILL else 'pass' if lr <= rb2.A2_LATE_PASS and rr <= rb2.A2_LATE_PASS else 'open'
            txt += f', per min B/A: repeats {rr:.2f} x, late {lr:.2f} x'
        out['repeats'] = (v, txt)
    if A['rt'] is not None and B['rt'] is not None:
        d = B['rt'] - A['rt']
        lim = A2_RT_KILL + 1.96 * math.sqrt(2.0) * sd_launch
        out['render thread'] = ('kill' if d > lim else 'pass', f'render thread B - A {d:+.3f} ms (kill > {lim:.2f} ms)')
    return out


def agree(v1, v2):
    if v1 == v2:
        return v1
    if {v1, v2} == {'pass', 'kill'}:
        return 'disagree'
    return 'open'


def r_a2(c, it):
    """Six starts A1 B1 C1 C2 B2 A2 (free_cadence/slots 10 11 00 00 11 10, block 3 rig 2026-12-08). Primary: step sd, the
    measured real-frame judder sd (41 a=1) of B against C in the adjacent pairs C1/B1 and C2/B2 (clean windows). Guards
    (B against A in A1/B1 and B2/A2): repeats / late, render thread. A criterion passes or kills only when both of its
    pairs say so."""
    want = {'a': {40: True, 42: False}, 'b': {40: True, 42: True}, 'c': {40: False, 42: False}}
    got, used, notes = {}, [], []
    for n, w in A2_STARTS:
        arms = c.newest(it['name'], n)
        if arms:
            used += arms; got[n] = a2_start(arms[0], w)
    miss = [n for n, _ in A2_STARTS if n not in got]
    if miss:
        return 'NO DATA', [f'start(s) not flown: {", ".join(miss)}'], used
    for n, w in A2_STARTS:
        x = got[n]
        bad = [f'{k}={"present" if x["conf"][k] else "absent"}' for k, v in want[w].items() if x['conf'][k] != v]
        if not x['conf'][41]:
            bad.append('41 a=0 absent (frame_contract)')
        if bad:
            return 'NO DATA', [f'{n}: OFXR configured records do not match the start\'s keys (record {", ".join(bad)}): keys not confirmed'], used
    for n, w in A2_STARTS:
        x = got[n]
        sh = x['share']
        t0 = f'{x["start"]:%H:%M}' if x['start'] else '?'
        notes.append(f'{n} ({t0}): {x["clean"]}/{x["windows"]} clean windows, fps {f3(x["fps"], 2, False)}, '
                     f'RT {f3(x["rt"], 3, False)} ms, repeats {x["rep"]}, late {x["late"]}, cadence 1X/2X/3X '
                     + ('/'.join(f'{v:.2f}' for v in sh) if sh else '-') + f', judder sd (41 a=1) {f3(x["sd1"], 2, False)} ms'
                     + (f', step sd (41 a=3) {f3(x["sd3"], 2, False)} ms' if w == 'b' else '')
                     + (f', free cadence fell back {x["fell"]} time(s)' if w != 'c' else '')
                     + f'; {rb.fg_text(x["fg"])}' + (f'; dropped: {"; ".join(x["dropped"][:3])}' if x['dropped'] else ''))
        notes.append(f'{n} repeats per window (clock time): ' + ', '.join(x['per_window']))
    sdl, sdm, df = a2_launch_sd(got)
    notes.append(f'launch noise for the render-thread guard: measured sd between same-arm starts {f3(sdm, 3, False)} ms (df {df}), used {sdl:.3f} ms '
                 f'(floor {A1_SD_FLOOR} ms)')
    conf = [f'{lab}: {w}' for lab, a, b in A2_PAIRS_A + A2_PAIRS_C for w in [rb.fg_confound(got[a]['fg'], got[b]['fg'])] if w]
    pc = [(lab, pair_crit(got[a], got[b], sdl)) for lab, a, b in A2_PAIRS_A]
    crit = {}
    for k in ('fps', 'repeats', 'render thread'):
        vs = [p.get(k) for _, p in pc]
        if all(vs):
            if k != 'fps':
                crit[k] = agree(vs[0][0], vs[1][0])
            notes.append(f'{k} (B vs A): ' + '; '.join(f'{lab} {p[k][1]} -> {p[k][0]}' for lab, p in pc) + (f' => {crit[k].upper()}' if k in crit else ' (report)'))
        else:
            notes.append(f'{k} (B vs A): not measured in both pairs')
    nod = []
    if not all(got[n]['a3'] for n in ('a2_b1', 'a2_b2')):
        nod.append('no record 41 a=3 in ' + ', '.join(n for n in ('a2_b1', 'a2_b2') if not got[n]['a3']) + ' (frame_contract + slots): B\'s per-refresh step is not measured')
    # primary: step sd, B against C, measured 41 a=1 in the clean windows of both (audit I4)
    primary = None
    if any(got[n]['sd1'] is None for n in ('a2_b1', 'a2_b2', 'a2_c1', 'a2_c2')):
        nod.append('no record 41 a=1 in the clean windows of a B or C start (measured judder sd)')
    else:
        vs = []
        for lab, cn, bn in A2_PAIRS_C:
            r = got[bn]['sd1'] / got[cn]['sd1']
            vs.append('kill' if r >= 1.0 else 'pass' if r <= rb2.A2_SD_PASS else 'open')
            notes.append(f'step sd (primary, measured 41 a=1, clean windows) {lab}: B {got[bn]["sd1"]:.2f} ms ({got[bn]["n1"]} frames) vs C '
                         f'{got[cn]["sd1"]:.2f} ms ({got[cn]["n1"]} frames) = {r:.2f} x (pass <= {rb2.A2_SD_PASS}, kill >= 1.0) -> {vs[-1]}')
        primary = agree(*vs)
        crit['step sd'] = primary
        notes.append(f'step sd => {primary.upper()}')
    cl = [got[n]['log'] for n in ('a2_c1', 'a2_c2') if got[n]['log']]
    if cl:
        jout = os.path.join(c.out, 'a2slots-judder-c.json')
        code, out = c.run(it['name'], 'judder', [jout] + [f'C{k + 1}={l}' for k, l in enumerate(cl)] + ['--variants=today'], '-c')
        try:
            cref = json.load(open(jout, encoding='utf-8'))['table']['today']['step_sd'] if code is not None else None
        except Exception:
            cref = None
        if cref:
            notes.append('report: B per-refresh step sd (41 a=3) ' + ', '.join(f'{n} {got[n]["sd3"]:.2f}' for n in ('a2_b1', 'a2_b2') if got[n]['sd3'])
                         + f' ms vs judder.py today model of the whole C logs {cref:.2f} ms (judder.py has no time range: not judged)')
    shares = [got[n]['share'] for n, _ in A2_STARTS if got[n]['share']]
    pinned = bool(shares) and all(max(s) >= A2_PIN_SHARE for s in shares)
    if pinned:
        notes.append(f'every start sat at one cadence in >= {A2_PIN_SHARE:.0%} of its seconds: the scene does not exercise the free cadence')
    notes.append("PILOT CHECK (separate): the pilot's own judder verdict on B")
    if nod:
        k = [n for n, v in crit.items() if v == 'kill']
        return 'NO DATA', notes + ['missing: ' + '; '.join(nod)] + ([f'(both pairs would kill on: {", ".join(k)})'] if k else []), used
    if conf:
        return 'NOT RESOLVED', notes + ['starts not comparable (foreground differs): ' + '; '.join(conf)], used
    if any(v == 'kill' for v in crit.values()):
        return 'KILL', notes + ['kill (both pairs agree): ' + ', '.join(n for n, v in crit.items() if v == 'kill')], used
    if any(v == 'disagree' for v in crit.values()):
        return 'NOT RESOLVED', notes + ['the two pairs disagree in direction on: ' + ', '.join(n for n, v in crit.items() if v == 'disagree')
                                        + ' (clock-time drift or noise larger than the effect)'], used
    if primary == 'pass' and all(v == 'pass' for v in crit.values()) and not pinned:
        return 'PASS (+ PILOT CHECK)', notes, used
    return 'NOT RESOLVED', notes + ([f'primary (step sd) {primary}'] if primary != 'pass' else []), used


# ---------------------------------------------------------------------------------------------------- A1 across starts
WD_RX = re.compile(r"the render thread's wait ended after ([\d.]+) ms \((?:worker idle|the worker finished its queued work)\)")
TID_RX = re.compile(r'\[T(\d+)\]')
WORKER_TID_RX = re.compile(r'DCS transport worker engaged: .*?runs on thread (\d+)')
STARTS_RX = re.compile(r'DLSS 5 warm-up over after [\d.]+ ms; DLSS 5 starts')
CREATE_RX = re.compile(r'feature create|feature \d+ created')
NR_CREATED_RX = re.compile(r'DLSS-NR feature \d+ created')
WD_CONTEXT_S = 1.0        # a create / DLSS 5 start this close before the wait's end explains it


def tid(l):
    m = TID_RX.search(l)
    return m.group(1) if m else None


def watchdog_waits(ck):
    """Watchdog waits >= A1_WATCHDOG_MS from timed Cheeky lines, split (Cheeky 01e798a5, 2026-12-08): a wait with a
    "DLSS 5 starts" line or a feature create by the worker in the WD_CONTEXT_S before its end is the first DLSS 5 frame /
    a feature create running on the worker (the render thread spends that time itself with the worker off): reported,
    not judged. Any other long wait is a defect. Both wordings of the end line are read ("worker idle" before 01e798a5,
    "the worker finished its queued work" after). -> (at_create [(t, ms, why)], defects [(t, ms)])"""
    wt = {m.group(1) for _, l in ck for m in [WORKER_TID_RX.search(l)] if m}
    at, bad = [], []
    for t, l in ck:
        m = WD_RX.search(l)
        if not m or float(m.group(1)) < A1_WATCHDOG_MS:
            continue
        ms = float(m.group(1))
        near = [x for s, x in ck if t - dt.timedelta(seconds=WD_CONTEXT_S) <= s <= t]
        why = 'DLSS 5 starts' if any(STARTS_RX.search(x) for x in near) else ''
        if any(CREATE_RX.search(x) and (not wt or tid(x) in wt) for x in near):
            why = (why + ' + ' if why else '') + 'feature create on the worker'
        (at.append((t, ms, why)) if why else bad.append((t, ms)))
    return at, bad


def render_thread_create_stalls(ck, exclude_tids=()):
    """The OFF-side equivalent of a worker wait at a create: from a "DLSS 5 starts" line to the next "DLSS-NR feature
    created" on the same (render) thread within 2 s, in ms. With the worker off the render thread does that work itself."""
    out = []
    for i, (t, l) in enumerate(ck):
        if not STARTS_RX.search(l) or tid(l) in exclude_tids:
            continue
        th = tid(l)
        nxt = next(((s, x) for s, x in ck[i + 1:] if NR_CREATED_RX.search(x) and tid(x) == th and (s - t).total_seconds() <= 2.0), None)
        if nxt:
            out.append((t, (nxt[0] - t).total_seconds() * 1000.0))
    return out


def a1_start(arm, word):
    """rb2.a1_arm with window 1 dropped for the render thread and the cadence, plus the watchdog waits."""
    x = rb2.a1_arm(arm, word)
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    bl = rb.block_windows(rb.marks(arm), rf'^win \d+ a1 (?P<w>{word})$', SETTLE)
    wins = [(s, e) for lab, w, s, e, _ in bl if not re.match(r'^win 1 ', lab)]
    clean = [(s, e) for s, e in wins if not rb2.dirty(tl, s, e, arm)]
    rt_w = rt_f = 0.0
    for s, e in clean:
        r, f = rb2.rt_in(tl, s, e)
        if r is not None:
            rt_w += r * f; rt_f += f
    w1 = [rb2.rt_in(tl, s, e)[0] for lab, w, s, e, _ in bl if re.match(r'^win 1 ', lab)]
    x['rt_all'] = x['rt']; x['rt'] = rt_w / rt_f if rt_f else None; x['rt_w1'] = w1[0] if w1 else None
    x['cad'] = rb2.cadence_in(arm, clean)
    x['fg'] = rb.foreground(arm, clean) if clean else rb.foreground(arm, [])
    pf = rb.perf_p95(tl)
    x['hev'], _ = rb.hitch_events(pf, rb.leg_starts(arm), clean)
    x['mins'] = sum((e - s).total_seconds() for s, e in clean) / 60.0
    ck = cheeky_timed(arm)
    x['wd'] = [float(m.group(1)) for _, l in ck for m in [WD_RX.search(l)] if m]
    x['wd_create'], x['wd_defect'] = watchdog_waits(ck)
    x['stalls'] = render_thread_create_stalls(ck)
    return x


def create_wait_notes(got, isON):
    """Report lines: ON waits at a create (not judged) against the OFF side's render-thread time at the same event."""
    on = [(k, t, ms, why) for k, x in got.items() if isON(k) for t, ms, why in x['wd_create']]
    off = [(k, t, ms) for k, x in got.items() if not isON(k) for t, ms in x['stalls']]
    out = []
    if on:
        out.append('ON: render-thread waits at a feature create / the first DLSS 5 frame (reported, not judged): '
                   + ', '.join(f'{k} {t:%H:%M:%S} {ms:.0f} ms ({why})' for k, t, ms, why in on[:6]))
    if on or off:
        out.append('OFF, the same event on the render thread ("DLSS 5 starts" to its "DLSS-NR feature created"): '
                   + (', '.join(f'{k} {t:%H:%M:%S} {ms:.0f} ms' for k, t, ms in off[:6]) if off else
                      'no equivalent line in the OFF start(s): the ON waits have no OFF number to compare with'))
    return out


def find_arms(run, scenario, arm):
    rig = os.path.join(run, 'rig') if os.path.isdir(os.path.join(run, 'rig')) else run
    rx = re.compile(rf'^{re.escape(scenario)}_{re.escape(arm)}_\d{{4}}-\d{{4}}_(on|off)$')
    if not os.path.isdir(rig):
        return []
    return sorted((os.path.join(rig, d) for d in os.listdir(rig) if rx.match(d)), reverse=True)[:1]


def pooled(on, off):
    """(diff, half, sd used, sd measured, df) of ON - OFF start means, t interval, sd floored while starts are few."""
    n1, n0 = len(on), len(off)
    df = n1 + n0 - 2
    ss = (sum((x - statistics.fmean(on)) ** 2 for x in on) if n1 > 1 else 0.0) + (sum((x - statistics.fmean(off)) ** 2 for x in off) if n0 > 1 else 0.0)
    sm = math.sqrt(ss / df) if df > 0 and ss > 0 else None
    sd = max(sm or 0.0, A1_SD_FLOOR) if min(n1, n0) < A1_SD_MIN_STARTS else (sm or A1_SD_FLOOR)
    half = t975(max(1, df)) * sd * math.sqrt(1.0 / n1 + 1.0 / n0)
    return statistics.fmean(on) - statistics.fmean(off), half, sd, sm, df


def starts_needed(sd, target=A1_TARGET):
    return math.ceil(2.0 * (rb2.Z * sd / target) ** 2)


def r_a1(c, it):
    got, used, notes = {}, [], []
    for n in ('a1_on3', 'a1_off3'):
        arms = c.newest(it['name'], n)
        if arms:
            used += arms; got[n] = a1_start(arms[0], 'on' if '_on' in n else 'off')
    if c.a.block2_run:
        for n in ('a1_off1', 'a1_on1', 'a1_on2', 'a1_off2'):
            arms = find_arms(c.a.block2_run, 'a1worker', n)
            if arms:
                used += arms; got['b2:' + n] = a1_start(arms[0], 'on' if '_on' in n else 'off')
        notes.append(f'pooled with block 2 ({c.a.block2_run}): {sum(1 for k in got if k.startswith("b2:"))} start(s)')
    else:
        notes.append('block 2 not given (--block2-run): block 3\'s starts only')
    isON = lambda k: '_on' in k
    if not any(isON(k) for k in got) or not any(not isON(k) for k in got):
        return 'NO DATA', notes + [f'starts: {", ".join(got) or "none"} (an ON and an OFF start are needed)'], used
    for k, x in got.items():
        notes.append(f'{k}: key {x["key"] or "?"}, {x["clean"]}/{x["windows"]} clean windows, RT windows 2.. {f3(x["rt"], 3, False)} ms '
                     f'(window 1 {f3(x["rt_w1"], 3, False)}), GPU p90 {f3(x["gpu"], 2, False)} ms, cadence {f3(x["cad"], 3, False)}, '
                     f'perf spikes {f3(x["hitch"], 2, False)}/min' + (f', watchdog waits >= {A1_WATCHDOG_MS:.0f} ms: {len(x["wd_create"])} at a create / DLSS 5 start, '
                     f'{len(x["wd_defect"])} unexplained' if isON(k) else ''))
    notes += create_wait_notes(got, isON)
    kills = [f'{k}: {l}' for k, x in got.items() for l in x['stopped'] + x['gaveup']]
    wd = [(k, w) for k, x in got.items() if isON(k) for _, w in x['wd_defect']]
    bad = [f'{k}: flown ini DcsTransportWorker={x["key"]}' for k, x in got.items() if x['key'] not in (('1', 'true') if isON(k) else ('0', 'false'))]
    bad += [f'{k}: no "engaged" line' for k, x in got.items() if isON(k) and not x['engaged']]
    bad += [f'{k}: "engaged" in an OFF start' for k, x in got.items() if not isON(k) and x['engaged']]
    if kills:
        return 'KILL', notes + ['kill: ' + '; '.join(kills[:3])], used
    if wd:
        return 'KILL (defect)', notes + [f'the render thread waited for the worker with no create or DLSS 5 start in the {WD_CONTEXT_S:.0f} s before: '
                                         f'{len(wd)} wait(s) >= {A1_WATCHDOG_MS:.0f} ms ({", ".join(f"{k} {w:.0f} ms" for k, w in wd[:4])}): a defect to fix before A1 ships'], used
    if bad:
        return 'NO DATA', notes + ['key not confirmed: ' + '; '.join(bad)], used
    # M12: pool only starts of one build (preflight stamps + OFXR hash); the group of block 3's own starts, else the largest
    builds = {}
    for k, x in got.items():
        builds.setdefault(x.get('build'), []).append(k)
    if len(builds) > 1:
        own = [b for b, ks in builds.items() if any(not k.startswith('b2:') for k in ks)]
        keep_b = own[0] if own else max(builds, key=lambda b: len(builds[b]))
        notes.append('builds: ' + '; '.join(f'{b or "unknown"}: {", ".join(ks)}' for b, ks in builds.items())
                     + f'. Starts of different builds are not pooled: only build {keep_b or "unknown"} is compared')
        got = {k: x for k, x in got.items() if x.get('build') == keep_b}
    else:
        notes.append(f'build: {next(iter(builds)) or "unknown (no preflight.md / run.json hash)"} for every start')
    # outcome: FG cadence per start and the ON - OFF shift (never a reason to leave a start out: it may be the effect)
    cad_on = [x['cad'] for k, x in got.items() if isON(k) and x.get('cad')]; cad_off = [x['cad'] for k, x in got.items() if not isON(k) and x.get('cad')]
    notes.append('outcome, FG cadence (submissions per app frame, clean windows 2..): ' + ', '.join(f'{k} {f3(x.get("cad"), 3, False)}' for k, x in got.items())
                 + (f'; ON - OFF {statistics.fmean(cad_on) - statistics.fmean(cad_off):+.3f} ({100 * (statistics.fmean(cad_on) / statistics.fmean(cad_off) - 1):+.1f} %)'
                    if cad_on and cad_off else ''))
    # left out only for an outside cause: no clean window (user / other GPU load / governor / DCS not in front), or a
    # foreground unlike the reference (the most common top process; DCS-in-front share off the median by > 20 points)
    use, out = {}, {}
    for k, x in got.items():
        if x['rt'] is None:
            out[k] = 'no clean window (' + ('; '.join(x.get('dropped', [])[:2]) or 'no small exact2 line') + ')'
        else:
            use[k] = x
    fgs = {k: x['fg'] for k, x in use.items() if x.get('fg') and x['fg']['n'] and not x['fg'].get('keep')}
    if fgs:
        tops = [f['top'] for f in fgs.values()]
        ref_top = max(set(tops), key=lambda t: (tops.count(t), -tops.index(t)))
        ref = dict(n=1, top=ref_top, dcs=statistics.median(f['dcs'] for f in fgs.values()), keep=False)
        for k, f in fgs.items():
            w = rb.fg_confound(ref, f)
            if w:
                out[k] = f'foreground unlike the other starts ({w.replace("top process " + ref_top + " vs ", "top process ")}; reference {ref_top}, DCS in front median {ref["dcs"]:.0f} %)'
                use.pop(k)
    unknown = [k for k, x in use.items() if not x.get('fg')]
    if unknown:
        notes.append('foreground unknown (no foreground.tsv): ' + ', '.join(unknown) + ' (not excluded)')
    if out:
        notes.append('left out (outside cause): ' + '; '.join(f'{k}: {w}' for k, w in out.items()))
    on = [x['rt'] for k, x in use.items() if isON(k)]; off = [x['rt'] for k, x in use.items() if not isON(k)]
    for k in out:     # M10: the left-out start's own difference, for information only
        x = got[k]
        other = off if isON(k) else on
        if x['rt'] is not None and other:
            d1 = (x['rt'] - statistics.fmean(other)) * (1 if isON(k) else -1)
            notes.append(f'left out, for information: {k} gives ON - OFF {d1:+.3f} ms against the kept {"OFF" if isON(k) else "ON"} start(s)')
    if not on or not off:
        return 'NOT RESOLVED', notes + ['no ON / OFF start left after the outside-cause exclusions'], used
    d, half, sd, sm, df = pooled(on, off)
    notes.append(f'ON - OFF (primary; start means, windows 2..): {d:+.3f} ms, {len(on)} ON / {len(off)} OFF start(s), measured launch sd '
                 f'{f3(sm, 3, False)} ms (df {df}), used {sd:.3f} ms (floor {A1_SD_FLOOR} ms below {A1_SD_MIN_STARTS} starts per arm), 95 % +-{half:.3f} ms (t, df {max(1, df)})')
    notes.append(f'starts per arm for an MDE of {A1_TARGET} ms at sd {sd:.2f} ms: {starts_needed(sd)} (at the floor {A1_SD_FLOOR} ms: '
                 f'{starts_needed(A1_SD_FLOOR)}): across starts A1 cannot be decided; the in-start ABBA (a1live) decides')
    gp_on = [x['gpu'] for k, x in use.items() if isON(k) and x['gpu'] is not None]; gp_off = [x['gpu'] for k, x in use.items() if not isON(k) and x['gpu'] is not None]
    d_gpu = statistics.fmean(gp_on) - statistics.fmean(gp_off) if gp_on and gp_off else None
    notes.append(f'GPU p90 ON - OFF {f3(d_gpu, 3)} ms (report: across starts)')
    hk, htxt = rb.hitch_verdict([e for k, x in use.items() if isON(k) for e in x['hev']], sum(x['mins'] for k, x in use.items() if isON(k)),
                                [e for k, x in use.items() if not isON(k) for e in x['hev']], sum(x['mins'] for k, x in use.items() if not isON(k)))
    notes.append('guard: ' + htxt)
    if d - half > 0:
        return 'KILL', notes + ['ON slower than OFF (the interval above 0)'], used
    if hk:
        return 'KILL', notes + ['more hitches with the worker (guard)'], used
    if d + half < 0:
        return 'PASS (exact lever; a1live decides)', notes, used
    return 'NOT RESOLVED', notes, used


# ---------------------------------------------------------------------------------------------------- A1 live ABBA
RELOAD_RX = re.compile(r'DCS Control live reload: applied ([^;]*)')


def cheeky_timed(arm):
    """[(datetime, line)] of the arm's Cheeky lines (rb2.cheeky_lines: this start only) with an HH:MM:SS stamp."""
    mk = rb.marks(arm)
    if not mk:
        return []
    out = []
    for l in rb2.cheeky_lines(arm):
        m = rb2.CK_T.match(l)
        if m:
            out.append((rb.Clock(mk[0][0]).at(m.group(1), m.group(2), f'{m.group(3)}.{m.group(4) or 0}'), l))
    return out


def r_a1live(c, it):
    arms = c.newest(it['name'], 'a1live')
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    arm = arms[0]; notes = []
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    ck = cheeky_timed(arm)
    bl = rb.block_windows(rb.marks(arm), r'^block \d+ a1live (?P<w>on|off)$', SETTLE)
    if not bl:
        return 'NO DATA', ['no "block k a1live on/off" marks'], arms
    reloads = [(t, l) for t, l in ck if RELOAD_RX.search(l) and 'DcsTransportWorker' in RELOAD_RX.search(l).group(1)]
    staged = [l for _, l in ck if 'DCS Control live reload' in l and 'next start:' in l and 'DcsTransportWorker' in l.split('next start:')[1]]
    unconf = []
    prev = 'off'   # the start's key (cheekyIni DcsTransportWorker=0)
    for lab, w, s, e, mark in bl:
        if w != prev and not any(mark - dt.timedelta(seconds=3) <= t <= s for t, _ in reloads):
            unconf.append(f'{lab} at {mark:%H:%M:%S}')
        prev = w
    notes.append(f'Cheeky live reloads applying DcsTransportWorker: {len(reloads)}; switches in the schedule: '
                 f'{sum(1 for (a, b) in zip(["off"] + [x[1] for x in bl], [x[1] for x in bl]) if a != b)}')
    engaged = [t for t, l in ck if 'DCS transport worker engaged' in l]
    if staged:
        return 'NO DATA', notes + ['Cheeky staged DcsTransportWorker for the next start (not a live key in this build): ' + staged[0].strip()[:200]], arms
    if unconf:
        return 'NO DATA', notes + ['switch not confirmed by a "live reload: applied ... DcsTransportWorker" line within -3..+6 s: ' + ', '.join(unconf[:4])], arms
    if not engaged:
        return 'NO DATA', notes + ['no "DCS transport worker engaged" line: the worker never ran'], arms
    lines_ = [l for _, l in ck]
    gaveup = [l.strip()[:160] for l in lines_ if 'deferred done waiter gave up' in l or 'stopped for this session' in l]
    wd_at, wd = watchdog_waits(ck)
    wtid = {m.group(1) for _, l in ck for m in [WORKER_TID_RX.search(l)] if m}
    offst = [(t, ms) for t, ms in render_thread_create_stalls(ck, exclude_tids=wtid)
             if any(s <= t <= e for lab, w, s, e, _ in bl if w == 'off') or t < bl[0][2]]
    recs = rb2.records(arm)
    blocks = []
    for lab, w, s, e, mark in bl:
        r, f = rb2.rt_in(tl, s, e)
        g = [b / 1000.0 for t, op, rr, a, b, c_ in recs if op == 'adaptive_throughput' and rr == 1 and b > 0 and s <= t <= e]
        blocks.append((w, dict(rt=r, gpu=statistics.fmean(g) if g else None, dirty=rb2.dirty(tl, s, e, arm, mark), s=s, e=e)))
    pairs = [(a, b) for a, b in rb2.ab_pairs(blocks, 'off', 'on') if not a[1]['dirty'] and not b[1]['dirty']]
    dropped = len(rb2.ab_pairs(blocks, 'off', 'on')) - len(pairs)
    pr = rb2.paired([b[1]['rt'] - a[1]['rt'] for a, b in pairs if a[1]['rt'] is not None and b[1]['rt'] is not None])
    pg = rb2.paired([b[1]['gpu'] - a[1]['gpu'] for a, b in pairs if a[1]['gpu'] is not None and b[1]['gpu'] is not None])
    pf = rb.perf_p95(tl)
    legs = rb.leg_starts(arm)
    # hitches (audit I6): merged events in the blocks of the clean pairs, exposure-weighted
    span = {w: [(b['s'], b['e']) for pr_ in pairs for ww, b in pr_ if ww == w] for w in ('on', 'off')}
    hev = {w: rb.hitch_events(pf, legs, span[w])[0] for w in span}
    hmin = {w: sum((e - s).total_seconds() for s, e in span[w]) / 60.0 for w in span}
    hkill, htxt = rb.hitch_verdict(hev['on'], hmin['on'], hev['off'], hmin['off'])
    fon, foff = rb.foreground(arm, span['on']), rb.foreground(arm, span['off'])
    fconf = rb.fg_confound(foff, fon)
    notes.append(f'render thread ON - OFF: ' + (f'{pr["mean"]:+.3f} ms [CI {pr["mean"] - pr["half"]:+.3f}..{pr["mean"] + pr["half"]:+.3f}], MDE {pr["mde"]:.3f}, '
                                                f'{pr["n"]} clean pairs ({dropped} dropped: user / other processes / governor / DCS not in front)' if pr else 'fewer than 2 clean pairs'))
    notes += [f'{a[1]["s"]:%H:%M:%S} pair dropped: ' + '; '.join(a[1]['dirty'] + b[1]['dirty']) for a, b in rb2.ab_pairs(blocks, 'off', 'on')
              if a[1]['dirty'] or b[1]['dirty']][:8]
    notes.append('GPU p90 ON - OFF: ' + (f'{pg["mean"]:+.3f} ms [CI {pg["mean"] - pg["half"]:+.3f}..{pg["mean"] + pg["half"]:+.3f}]' if pg else 'not measured'))
    notes.append('guard: ' + htxt)
    notes.append(f'ON blocks: {rb.fg_text(fon)}; OFF blocks: {rb.fg_text(foff)}')
    notes += create_wait_notes({'on': dict(wd_create=wd_at, stalls=[]), 'off': dict(wd_create=[], stalls=offst)}, lambda k: k == 'on')
    if gaveup:
        return 'KILL', notes + ['kill: ' + gaveup[0]], arms
    if wd:
        return 'KILL (defect)', notes + [f'the render thread waited for the worker with no create or DLSS 5 start in the {WD_CONTEXT_S:.0f} s before: '
                                         f'{len(wd)} wait(s) >= {A1_WATCHDOG_MS:.0f} ms (max {max(w for _, w in wd):.0f} ms at {wd[0][0]:%H:%M:%S}): '
                                         f'a defect to fix before A1 ships'], arms
    if not pr:
        return 'NO DATA', notes + ['fewer than 2 clean pairs: nothing judged'], arms
    if fconf:
        return 'NOT RESOLVED', notes + [f'ON and OFF blocks not comparable (foreground differs: {fconf})'], arms
    lo, hi = pr['mean'] - pr['half'], pr['mean'] + pr['half']
    if lo > 0:
        return 'KILL', notes + ['the render thread is slower with the worker (CI above 0)'], arms
    if pg and pg['mean'] - pg['half'] > rb2.A1_GPU_MAX:
        return 'KILL', notes + [f'GPU p90 over +{rb2.A1_GPU_MAX} ms (CI above)'], arms
    if hkill:
        return 'KILL', notes + ['more hitches with the worker (guard)'], arms
    if hi < 0:
        return 'PASS (+ PILOT CHECK: focus view, DLSS 5 toggle)', notes + [f'exact lever: faster by {-pr["mean"]:.3f} ms (CI below 0); '
                                                                          + ('at or above' if pr['mean'] <= -rb2.A1_RT_PASS else 'below') + f' the PLAN\'s {rb2.A1_RT_PASS} ms'], arms
    return 'NOT RESOLVED', notes + ['the interval contains 0'], arms


# ---------------------------------------------------------------------------------------------------- far depth
def r_fardepth(c, it):
    st, notes, arms = rb.r_fardepth(c, it)
    if not arms:
        return st, notes, arms
    arm = arms[0]
    caps = []
    for k in (1, 2, 3):
        d = sorted(glob.glob(os.path.join(arm, 'tap', f'cap*_hud{k}')))
        if not d:
            caps.append((k, None, False, 0)); continue
        done = os.path.exists(os.path.join(d[-1], 'done.txt'))
        mb = sum(os.path.getsize(p) for p in glob.glob(os.path.join(d[-1], '*'))) / 1048576.0
        caps.append((k, d[-1], done, mb))
    notes.append('| shot | window shot | headset capture (tap\\capNN_hudK) | complete | MB |')
    notes.append('|---|---|---|---|---|')
    for k, d, done, mb in caps:
        png = os.path.join(arm, f'hud{k}.png')
        notes.append(f'| hud{k} | {os.path.basename(png) if os.path.exists(png) else "none"} | {os.path.relpath(d, arm) if d else "none"} | '
                     f'{"yes: " + rb.lines(os.path.join(d, "done.txt"))[0][:60] if done else "NO"} | {mb:.0f} |')
    rj = rb.run_json(arm).get('captures') or []
    notes.append(f'run.json captures: {len(rj)} ({", ".join(str(x.get("name")) + (" complete" if x.get("complete") else " NOT complete") for x in rj) or "none"})')
    oc = sorted(glob.glob(os.path.join(arm, 'ofxr-captures', '*')))
    notes.append(f'ofxr-captures\\: {len(oc)} file(s) (OFXR\'s own cursor / HUD captures, not the shots\' headset images)')
    n_ok = sum(1 for _, _, done, _ in caps if done)
    if st != 'PILOT CHECK':
        return st, notes, arms
    if n_ok == 0:
        return 'NO DATA (no headset capture)', notes + ['no complete OpenXR capture: the pilot would judge desktop shots only'], arms
    return ('PILOT CHECK' if n_ok == 3 else f'PILOT CHECK ({n_ok}/3 captures)'), notes + ['the pilot looks at the HUD in the headset captures (and the shots)'], arms


# ---------------------------------------------------------------------------------------------------- trim2
VRAM_RX = re.compile(r' vram: DCS uses (\d+) of (\d+) MB local budget')
FIRE_RX = re.compile(r'dxgi trim: #\d+ at flight \+(\d+) s: local usage (\d+) MB')
TRIM2_RX = re.compile(r'dxgi trim: #\d+ \+2 s: local usage [\d.]+ MB \(([+-]?[\d.]+) MB vs before')


def vram_at(tl, t, after=False):
    v = [(s, int(m.group(1))) for s, l in tl for m in [VRAM_RX.search(l)] if m]
    if after:
        x = [p for p in v if p[0] >= t]
        return x[0] if x else None
    x = [p for p in v if p[0] <= t]
    return x[-1] if x else None


def vram_interp(tl, t):
    """DCS's local VRAM use at t, linearly interpolated between the vram lines around it (audit M7: the control's window
    must be the treatment's n..n+10 s exactly). None outside the lines."""
    v = sorted((s, int(m.group(1))) for s, l in tl for m in [VRAM_RX.search(l)] if m)
    for (s0, v0), (s1, v1) in zip(v, v[1:]):
        if s0 <= t <= s1:
            f = (t - s0).total_seconds() / max(1e-9, (s1 - s0).total_seconds())
            return v0 + f * (v1 - v0)
    return None


def r_trim2(c, it):
    on = c.newest(it['name'], 'trim2_on'); ctl = c.newest(it['name'], 'trim2_ctl')
    used = on + ctl
    if not on:
        return 'NO DATA', ['trim2_on not flown'], used
    arm = on[0]
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    tr = [(t, l) for t, l in tl if 'dxgi trim:' in l]
    notes = [l.strip() for _, l in tr[-6:]]
    fire = next(((t, int(m.group(1))) for t, l in tr for m in [FIRE_RX.search(l)] if m), None)
    if not fire:
        return 'NO DATA', notes + ['no "dxgi trim: #k at flight +N s" line ([Dev] TrimAfterFlySec not applied?)'], used
    ft, n = fire
    if n < TRIM_AT_MIN:
        return 'NO DATA', notes + [f'the trim fired at FLY +{n} s, before +{TRIM_AT_MIN} s (DCS\'s own release window): not this design'], used
    d2 = next((float(m.group(1)) for _, l in tr for m in [TRIM2_RX.search(l)] if m), None)
    d10 = next((float(m.group(1)) for _, l in tr for m in [rb.TRIM10.search(l)] if m), None)
    legs = rb.leg_starts(arm)
    pf = rb.perf_p95(tl)
    h, mx, base = rb.hitch_at(pf, ft, legs) if pf else (False, None, None)
    if pf:
        notes.append(f'frame-time p95 within -{rb.HITCH_BEFORE}..+{rb.HITCH_AFTER} s of the trim: max {f3(mx, 1, False)} ms vs median {f3(base, 1, False)} '
                     f'(legs from {len(legs)} FLY time(s); an unmarked perf gap counts as a hitch)')
    # the control: the same FLY offset in the no-trim start
    dctl = None
    if ctl:
        cl = rb.timed(ctl[0], rb.lines(rb.qvlog(ctl[0])))
        cf = rb.leg_starts(ctl[0])
        if any('dxgi trim:' in l for _, l in cl):
            notes.append('control: has "dxgi trim:" lines (TrimAfterFlySec not 0 in the control?)')
        if cf:
            b = vram_interp(cl, cf[0] + dt.timedelta(seconds=n)); a = vram_interp(cl, cf[0] + dt.timedelta(seconds=n + 10))
            if a is not None and b is not None:
                dctl = round(a - b)
                a, b = (None, round(a)), (None, round(b))
                near = [int(m.group(1)) for s, l in cl for m in [VRAM_RX.search(l)] if m and cf[0] + dt.timedelta(seconds=n - 30) <= s <= cf[0] + dt.timedelta(seconds=n + 30)]
                notes.append(f'control at FLY +{n}..+{n + 10} s: {b[1]} -> {a[1]} MB ({dctl:+d} MB); range FLY +{n - 30}..+{n + 30} s: '
                             f'{min(near) if near else "-"}..{max(near) if near else "-"} MB')
        if dctl is None:
            notes.append('control: no FLY time or no vram lines around the matched window')
    else:
        notes.append('control start trim2_ctl not flown')
    fl = legs[0] if legs else None
    if fl:
        b = vram_at(tl, ft); a = vram_at(tl, ft + dt.timedelta(seconds=10), after=True)
        if a and b:
            notes.append(f'trim start, vram lines around the call: {b[1]} -> {a[1]} MB ({a[1] - b[1]:+d})')
    if h:
        return 'KILL', notes + ['a hitch at the trim'], used
    if d2 is None or d10 is None:
        return 'NO DATA', notes + ['no "+2 s" or "+10 s: local usage" line'], used
    if dctl is None:
        return 'NO DATA', notes + [f'+2 s {d2:+.0f} MB, +10 s {d10:+.0f} MB, but no matched control window'], used
    net = d10 - dctl
    notes.append(f'+2 s {d2:+.0f} MB; +10 s {d10:+.0f} MB; control {dctl:+d} MB; net {net:+.0f} MB (pass: +2 s and net <= {TRIM_PASS:.0f} MB)')
    if d2 <= TRIM_PASS and net <= TRIM_PASS:
        return 'PASS', notes, used
    if d2 > TRIM_KILL and net > TRIM_KILL:
        return 'KILL', notes + ['the trim frees nothing beyond what DCS does itself'], used
    return 'REPORT', notes, used


# ---------------------------------------------------------------------------------------------------- exits
def arm_end(arm):
    mk = rb.marks(arm)
    p = os.path.join(arm, 'dcs.log')
    t = [mk[-1][0]] if mk else []
    if os.path.exists(p):
        t.append(dt.datetime.fromtimestamp(os.path.getmtime(p)))
    return max(t) if t else None


def steps_notes(c, arm):
    p = os.path.join(c.rig, 'steps.log')
    name = os.path.basename(arm)
    keys = ('DCS did not close in 90 s: killed', 'DCS closed normally', 'DCS EXIT NOT CLEAN', 'DCS exit clean', 'DCS exit code', 'DCS CRASH file')
    return [l.strip() for l in rb.lines(p) if f' {name} ' in l and any(k in l for k in keys)]


def exit_state(c, arm):
    """dict: clean (dcs.log ends with '=== Log closed.'), last line, crash files in the window, killed, run.json flags,
    the Cheeky crash-log section of this process."""
    ls = [l for l in rb.lines(os.path.join(arm, 'dcs.log')) if l.strip()]
    rj = rb.run_json(arm)
    st = rj.get('started'); start = rb.naive(st) if st else None
    end = arm_end(arm)
    crash = []
    for d in (arm, c.a.dcs_logs):
        for pat in ('dcs*.crash', '*.dmp'):
            for p in glob.glob(os.path.join(d, pat)) + (glob.glob(os.path.join(d, '**', pat), recursive=True) if d == arm else []):
                m = dt.datetime.fromtimestamp(os.path.getmtime(p))
                if d == arm or (start and end and start <= m <= end + dt.timedelta(seconds=EXIT_GRACE_S)):
                    crash.append(f'{os.path.basename(p)} {m:%H:%M:%S}')
    crash = sorted(set(crash))
    sn = steps_notes(c, arm)
    killed = any('did not close in 90 s: killed' in l for l in sn) or rj.get('exitKilled') is True
    ck, other = None, []
    pid = rj.get('pid')
    for p in glob.glob(os.path.join(arm, 'cheeky', 'CheekyFoveatedDLSS_crash*.log')):
        sec, keep = [], False
        for l in rb.lines(p):
            if l.startswith('=== '):
                keep = pid is not None and f'process {pid} ' in l
                if keep:
                    sec = [l]
                continue
            if keep:
                sec.append(l)
        if sec:
            kinds = [l for l in sec[1:] if 'EXCEPTION' in l and ('first_chance' in l or 'second_chance' in l or 'unhandled' in l.lower())]
            other = [l for l in sec[1:] if re.search(r'second_chance|unhandled|crash', l, re.I)]
            ck = f'{sec[0].strip("= ")}: {sum(1 for l in kinds if "first_chance" in l)} first-chance exception(s)' + (f', {len(other)} other' if other else '')
    forgot = [l.strip()[:200] for l in rb2.cheeky_lines(arm) if 'DCS deferred DX11 DLSS shutdown1: forgot' in l]
    return dict(has_log=bool(ls), clean=bool(ls) and '=== Log closed' in ls[-1], last=(ls[-1].strip()[:160] if ls else ''), crash=crash, killed=killed,
                steps=sn, rj={k: rj.get(k) for k in ('exitCrash', 'exitKilled', 'exitCode', 'crash') if k in rj}, cheeky=ck, cheeky_bad=other,
                forgot=forgot)


def r_exit(c, it):
    """exit_1 .. exit_3 (block 3 rig): PASS needs every exit clean; any FAIL fails; a missing one: NO DATA. Older plans:
    the single arm 'exitcheck'."""
    names = [x['name'] for x in it.get('arms', [])] or ['exitcheck']
    arms = [y for n in names for y in c.newest(it['name'], n)]
    notes = []
    # every arm of the round, for the record
    if os.path.isdir(c.rig):
        notes += ['| arm | dcs.log end | rig | crash files |', '|---|---|---|---|']
        for d in sorted(x for x in os.listdir(c.rig) if os.path.isdir(os.path.join(c.rig, x)) and re.search(r'_\d{4}-\d{4}_(on|off)$', x)):
            x = exit_state(c, os.path.join(c.rig, d))
            notes.append(f'| {d} | {"closed" if x["clean"] else "NOT CLOSED: " + x["last"][-90:] if x["has_log"] else "no dcs.log"} | '
                         f'{"killed after 90 s" if x["killed"] else "closed" if x["steps"] else "-"} | {", ".join(x["crash"]) or "-"} |')
    if not arms:
        return 'NO DATA', ['no exitcheck arm folder'] + notes, []
    if len(arms) > 1:
        res = [(a_, r_exit_one(c, a_)) for a_ in arms]
        out = []
        for a_, (st, hd) in res:
            out.append(f'**{os.path.basename(a_)}: {st}**'); out += hd
        want = len(it.get('arms', [])) or len(arms)
        if any(st == 'FAIL' for _, (st, _) in res):
            return 'FAIL', out + [f'not clean: {", ".join(os.path.basename(a_) for a_, (st, _) in res if st == "FAIL")}'] + notes, arms
        if len(res) < want or any(st != 'PASS' for _, (st, _) in res):
            return 'NO DATA', out + [f'{sum(1 for _, (st, _) in res if st == "PASS")} of {want} exits clean and read: PASS needs all {want}'] + notes, arms
        return 'PASS', out + [f'all {want} exits clean'] + notes, arms
    st, hd = r_exit_one(c, arms[0])
    return st, hd + notes, arms


def r_exit_one(c, arm):
    """(PASS / FAIL / NO DATA, notes) of one exit."""
    notes = []
    x = exit_state(c, arm)
    head = [f'dcs.log last line: {x["last"] or "none"}', f'crash files ({os.path.basename(c.a.dcs_logs)} between the start and the end + {EXIT_GRACE_S // 60} min, '
            f'and the arm folder): {", ".join(x["crash"]) or "none"} (dcs.log-*.zip is written on every exit: not evidence)',
            f'rig notes: {" | ".join(x["steps"]) or "none"}', f'run.json: {x["rj"] or "no exit fields (runner before the block 3 edit)"}',
            f'Cheeky crash log, this process: {x["cheeky"] or "no section"} (a first-chance exception at exit is in every block 2 flight, clean exits too: '
            f'not crash evidence)']
    head.append('positive sign (not required): Cheeky forgot the DLSS features at shutdown1: ' + x['forgot'][-1] if x['forgot'] else
                'no "DCS deferred DX11 DLSS shutdown1: forgot" line in the Cheeky log of this start (not required)')
    if x['rj'].get('exitCrash') is not None and bool(x['rj']['exitCrash']) == x['clean']:
        head.append('CROSS-CHECK MISMATCH: run.json exitCrash disagrees with the dcs.log tail')
    if not x['has_log']:
        return 'NO DATA', head + ['no dcs.log in the arm folder'] + notes
    why = []
    if not x['clean']:
        why.append('dcs.log does not end with "=== Log closed." (an exit crash, typically "rendering thread is stopping unexpectedly long time")')
    if x['crash']:
        why.append('crash file(s): ' + ', '.join(x['crash']))
    if x['killed']:
        why.append('the rig killed DCS (did not close in 90 s)')
    if x['cheeky_bad']:
        why.append('Cheeky crash log: ' + x['cheeky_bad'][0][:120])
    if why:
        return 'FAIL', head + ['not clean: ' + '; '.join(why)] + notes
    return 'PASS', head + notes


# ---------------------------------------------------------------------------------------------------- main
LABEL = {'vbpin': 'VB pin at creation (2 starts, 8 pairs each)', 'a2slots': 'A2 free cadence slots (A B C C B A)', 'a2c': 'A2 C reference (old plans only)',
         'a1worker': 'A1 transport worker across starts (pooled)', 'a1live': 'A1 transport worker, live ABBA (1 start)',
         'emptyskip2': 'EmptySkip v2 after the watch fix (optional)', 'fardepth': 'D Far depth mask + OpenXR captures',
         'trim2': 'H Trim at FLY +180 s vs control', 'exitcheck': 'DCS exit (Shutdown1 fix), 3 exits'}
ON_HEAVY = ('vbpin', 'emptyskip2', 'a1worker', 'a1live')


def r_a2c(c, it):
    arms = c.newest(it['name'], 'a2_c')
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    return 'REPORT', ['the C reference start: read inside a2slots (step sd)'], arms


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ')
    ap.add_argument('--plan', default=os.path.join(HERE, 'plan3.json'))
    ap.add_argument('--block1-run', default='')
    ap.add_argument('--block2-run', default='')
    ap.add_argument('--judder', default='')
    ap.add_argument('--dcs-logs', default=DCS_LOGS)
    ap.add_argument('--substitute', default='')
    ap.add_argument('--heavy-mission', default='')
    ap.add_argument('--out', default='')
    a = ap.parse_args(argv)
    a.out = a.out or os.path.join(a.run, 'readout-block3.md')
    plan = json.load(open(a.plan, encoding='utf-8-sig'))
    c = rb2.Ctx2(a)
    fn = {'vbpin': r_vbpin, 'a2slots': r_a2, 'a2c': r_a2c, 'a1worker': r_a1, 'a1live': r_a1live, 'emptyskip2': r_es2,
          'fardepth': r_fardepth, 'trim2': r_trim2, 'exitcheck': r_exit}
    rows, body = [], []
    for it in plan['blocks']['block3']['items']:
        c.older = []
        own = [y for x in it.get('arms', []) for y in c.newest(it['name'], x['name'])] if not a.substitute else []
        if it.get('optional') and not own and not a.substitute:
            rows.append(f'| {it["name"]} | {LABEL.get(it["name"], "")} | NOT FLOWN (optional) | 0 |')
            continue
        try:
            st, notes, arms = fn[it['name']](c, it)
        except Exception as e:      # a read-out that breaks on odd data must not hide the others
            st, notes, arms = 'ERROR', [f'{type(e).__name__}: {e}'], []
        errs = rb.arm_errors(sorted(set(arms) | set(own)))
        for arm, e in errs:
            notes.insert(0, f'arm {os.path.basename(arm)} aborted by the rig: {e[:200]}')
        st = rb.aborted_status(st, errs, notes, judges_exit=(it['name'] == 'exitcheck'))
        notes += [rb.arm_info(x) + ' (whole arm)' for x in sorted(set(arms))]
        if a.heavy_mission and it['name'] in ON_HEAVY:
            for arm in sorted(set(own)):
                flown = next((m.group(1).strip() for l in rb.lines(os.path.join(arm, 'dcs.log')) for m in [re.search(r'Dispatcher \(Main\): loadMission (.+)$', l)] if m), '')
                if flown and os.path.basename(flown).lower() != os.path.basename(a.heavy_mission).lower():
                    notes.insert(0, f'{os.path.basename(arm)} flew {os.path.basename(flown)}, not the heavy mission'); st = 'NO DATA'
        notes += list(dict.fromkeys(c.older))
        rows.append(f'| {it["name"]} | {LABEL.get(it["name"], "")} | **{st}** | {len(set(arms))} |')
        body.append(f'### {it["name"]}: {LABEL.get(it["name"], "")} -> {st}\n')
        body.append(f'Arm folders: {", ".join(os.path.basename(x) for x in sorted(set(arms))) or "none"}\n')
        body += [('- ' + n) if not n.startswith('|') else n for n in notes]
        body.append('')
    md = [f'# Read-out block3: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_block3.py; tools of {a.repo}.' +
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
