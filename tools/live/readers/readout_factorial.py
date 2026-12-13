"""readout_factorial.py: reader of the factorial live start (gen-factorial.ps1; audit 2026-12-09 method.md items 2, 9, 10).
  py -3 -I readout_factorial.py --arm <the start's folder> --plan <factorial\\factorial.json> [--out f.md] [--json f.json]
                                [--rules plan|r1|r2] [--reread "<why>"]

CHANGES 2026-12-09 (fact2, after the first factorial flight, run 20261209-0958; its first read-out readout-factorial.md stays
as it was written, the re-read under these rules is readout-factorial.r2.md and is PROVISIONAL: the rules changed after the
data were seen, the next flight confirms them):
  (a) ENGAGEMENT. The first read judged emptyskip2 KILL (+2.26 ms) while the log shows it never engaged (every "empty skip:"
      line skipped=0 armed=0, "not armed: ... no proof", the skip2 watch gapped every frame, then "watch taken out, the skip
      stays off for this session"). A lever that is on but inert is now INERT: its effect is the cost of the machinery
      switched on while it does nothing, labelled as such, and the lever is not judged (the plan's rule: INVALID when inert,
      never NO-GO / KILL). Per lever, per cell, a proof from the logs (ENGAGE, below); reported as "engaged in X of Y on-cells".
      PARTIAL (engaged in some on-cells only) and LEAK (active in off-cells) are not judged either; the cumulative is judged
      only when every lever engaged in all its clean on-cells. The same proofs run in --early (an inert or leaking lever
      aborts the start: INVALID-class, early.py).
  (b) GATES PER METRIC. The first read was INVALID only through the secondary metric (rt_us/f: A/A drift -0.430 > 0.30, cell
      sd 0.324 > 0.25) while the primary frame interval was inside its gate (A/A -0.393, limit 0.50). The gates are now
      explicit per metric (plan "gates", else GATES_R2 here): the PRIMARY gates decide validity; the secondary gates only
      mark the secondary table "noisy, not judged" (no secondary line next to the verdicts, no RENDER-THREAD CYCLES ONLY,
      no cycles flags). --rules r1 reads with the old gates (both metrics decide validity).

One DCS start cycles a two-level factorial of live keys, each cell for cellSec seconds, after an A/A preamble (two windows,
every lever off). This reader:
  - aligns the samples to the cells by the rig's marks ("aa 1", "aa 2", "cell <k> r<rep> <bits>") and the engine log's
    "config: ini reloaded ... Section.Key old->new" lines (Cheeky keys: "DCS Control live reload: applied ... Key");
  - drops the first settleSec of every cell, and every dirty window (rb2.dirty: user input from 30 s before the mark,
    other processes' GPU use over the arm's baseline + 5 points, a governor stage, DCS not in front > 10 % of the
    foreground samples) and every cell with too few samples;
  - two endpoints per cell, both reported:
      (1) PRIMARY: the mean frame interval (mean of 1000/fps over the "perf:" lines);
      (2) secondary: render-thread cycles per frame INCLUDING the barrier spin (rt_us/f of the payload's "small exact2"
          line). rt_us/f is QueryThreadCycleTime of the render thread (native/dcsqvcull small_exact.h:105): it counts every
          cycle the thread burns, including its spin in the logic / render barrier (Visualizer FUN_1800babc0, ~19 % of the
          thread's samples, recovery-claims.md 2.4). It is NOT the thread's own work and not a bound test: a lever that
          frees render-thread work while the logic thread bounds the frame turns the freed time into spin, and the
          cycles do not fall. It is printed, never the verdict;
  - fits y = b0 + sum_j b_j x_j [+ sum_ij g_ij x_i x_j] + replicate blocks + a linear drift by least squares on the
    cell means (x = -0.5 off / +0.5 on, so b_j = on minus off, in ms; negative = faster), per endpoint;
  - reports per lever the effect, its 95 % CI, the cumulative (all on minus all off = sum of the b_j) and leave-one-out
    (all on except one, minus all off), the criteria below, and cells where the render-thread cycles fall but the frame
    interval does not follow (readout_block5.NOT_A_WIN: no effect on the frame, or logic / GPU bound; not a win).

Criteria (one-sided 95 %, in ms, positive = slower), on the FRAME INTERVAL (primary):
  lever      KILL when its lower bound is above 0; PASS (non-inferior) when its upper bound is under +NI_MARGIN (0.15);
             else NOT RESOLVED. "faster" only when the interval's upper bound is under 0. The render-thread cycles are a
             secondary line: cycles higher with confidence, or cycles lower while the interval does not follow, are said
             next to the verdict and do not change it.
  cumulative GO (superiority) when the interval's upper bound is under 0; NO-GO when its lower bound is above 0;
             RENDER-THREAD CYCLES ONLY (readout_block5.CYCLES_ONLY) when only the cycles' upper bound is under 0 (not a
             win); else NOT RESOLVED.
INVALID (nothing is judged) when:
  - a switch is not confirmed by its log line within CONFIRM_AFTER_S (10 s) after its mark (from CONFIRM_BEFORE_S before it);
  - a PRIMARY gate fails (rules r2): the A/A preamble windows differ by more than 0.50 ms in the frame interval, or one of
    them is dirty / has too few samples; the frame interval has no cell-sd gate (its own noise widens its CI);
  - fewer than MIN_CLEAN_FRAC (75 %) of the planned cells are clean, a lever level has under MIN_LEVEL_CELLS (3) clean
    cells, or the design cannot be fitted.
SECONDARY gates (rules r2: label only, "noisy, not judged"): A/A drift of the render-thread cycles above 0.30 ms (1.8 sd of
the difference of two windows at the lab's block sd 0.118 ms), cell sd of the cycles above 0.25 ms (the lab regime's
instrument check, measured on rt_us/f). Under rules r1 (the first read of 2026-12-09) these made the start INVALID.
A clean cell: render-thread frames >= MIN_FRAMES (300) and >= MIN_PERF (3) perf lines in its window.

ENGAGEMENT proofs (fact2), per cell, over its measured window (after the settle, minus the last ENG_END_MARGIN_S = 2 s: the
next cell's key is written ~0.3 s before its mark), from DcsQvCull.log / the Cheeky log:
  vbpin       ([D3D] BillboardPack, on = 0): the last "vb pin: spread per-draw hook out|back in" line is "out" (every
              billboard VB pinned, DCS's binding) and no "vb spread: <n> s" window in the cell has spread > 0 or packed > 0.
  emptyskip2  ([RtMeasure] EmptySkip2): an "empty skip2: callers ...; skipped=N" or "empty skip: asked=.. skipped=N" line
              with N > 0, or the cumulative "cN armed=" chains grew in the window (counters: empty_skip_live.h Tick).
  prefilter   ([D3D] BillboardPrefilterCache): the size cache is "4-way" (last "vb spread prefilter: size cache" line), a
              "prefilter passed on ... (size cache 4-way)" line and a "vb spread prefilter: ... by size N" line with N > 0
              (the size cache's hits) in the window. The prefilter runs inside the spread per-draw hook (vb_spread.h
              DrawPre): with vbpin on (hook out) it cannot act, and the log has no prefilter line.
  a1live      (Cheeky DcsTransportWorker): a Cheeky "DCS transport worker: N focus evaluations off the render thread" line
              with N > 0 in the window.
  Off-cells: the same proof must be false (else LEAK). A lever whose key has no proof here is "no proof" (judged as before).
"""
import argparse, datetime as dt, json, math, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
import cheeky_lines as cl  # noqa: E402     rev13: the shared worker-failure / DLSS 5 latch patterns
from readout_block5 import CYCLES_ONLY, NOT_A_WIN, RT_LABEL  # noqa: E402  (one wording for both readers)

NI_MARGIN = 0.15
AA_LIMIT_RT_MS = 0.30
AA_LIMIT_FT_MS = 0.50
BLOCK_SD_MAX_MS = 0.25
CONFIRM_BEFORE_S = 2.0
CONFIRM_AFTER_S = 10.0
MIN_FRAMES = 300
MIN_PERF = 3
MIN_CLEAN_FRAC = 0.75
MIN_LEVEL_CELLS = 3
FLAG_RT_DROP = 0.15       # a cell is flagged when its render-thread cycles are this far under the all-off cells' ...
FLAG_FT_MIN = 0.05        # ... and the frame interval fell by less than max(this, a third of that drop)

CELL_RX = re.compile(r'^cell (\d+) r(\d+) ([01]+)$')
AA_RX = re.compile(r'^aa (\d+)$')

# ---------------------------------------------------------------------------------------------------- gates per metric (fact2)
# role "validity": a failed gate makes the start INVALID; role "label": the metric's table is "noisy, not judged".
GATES_R1 = dict(rules='r1', changed='2026-12-09 (first read)', why='both metrics decide validity',
                primary=dict(aaDriftMaxMs=AA_LIMIT_FT_MS, cellSdMaxMs=None, role='validity'),
                secondary=dict(aaDriftMaxMs=AA_LIMIT_RT_MS, cellSdMaxMs=BLOCK_SD_MAX_MS, role='validity'))
GATES_R2 = dict(rules='r2', changed='2026-12-09 (fact2, after run 20261209-0958)',
                why='the primary frame interval decides validity; the secondary rt_us/f (incl. barrier spin) only labels its own table',
                primary=dict(aaDriftMaxMs=AA_LIMIT_FT_MS, cellSdMaxMs=None, role='validity'),
                secondary=dict(aaDriftMaxMs=AA_LIMIT_RT_MS, cellSdMaxMs=BLOCK_SD_MAX_MS, role='label'))


def gates_of(plan, rules='plan'):
    """The gates: --rules r1 / r2 force them; 'plan' takes the plan's "gates" (else r2)."""
    if rules == 'r1':
        return GATES_R1
    if rules == 'r2':
        return GATES_R2
    g = plan.get('gates')
    if not g:
        return GATES_R2
    out = dict(GATES_R2)
    out.update({k: g[k] for k in ('rules', 'changed', 'why') if k in g})
    for m in ('primary', 'secondary'):
        if m in g:
            out[m] = dict(GATES_R2[m], **{k: g[m][k] for k in ('aaDriftMaxMs', 'cellSdMaxMs', 'role') if k in g[m]})
    return out


# ---------------------------------------------------------------------------------------------------- engagement (fact2)
VBPIN_STATE_RX = re.compile(r'vb pin: spread per-draw hook (out|back in)')
SPREAD_WIN_RX = re.compile(r'vb spread: [\d.]+ s .*?\bspread=(\d+)')
PACKED_RX = re.compile(r'\bpack K=\d+ packed=(\d+)')
ES2_RX = re.compile(r'empty skip2: callers .*?; skipped=(\d+)')
ES_RX = re.compile(r'empty skip: asked=\d+ skipped=(\d+) .*?c0 armed=(\d+) .*?c1 armed=(\d+) .*?c2 armed=(\d+)')
ES_NOTARMED_RX = re.compile(r'empty skip: not armed:(.*?); args')
ES_WATCH_RX = re.compile(r'empty skip2 watch: live=(\d+) gaveUp=(\d+) covered=\d+ epoch=\d+ gaps=(\d+)')
ES_GIVEUP_RX = re.compile(r'empty skip2[^:]*: (.*)stays off for this session')
PF_STATE_RX = re.compile(r'vb spread prefilter: size cache (4-way|direct-mapped)')
PF_LINE_RX = re.compile(r'vb spread prefilter: block=\d+ (on|OFF)\b.*? by size (\d+) \(([\d.]+)/f')
PF_PASS_RX = re.compile(r'vb spread prefilter passed on: .*\(size cache (4-way|direct-mapped)')
CK_WORKER_RX = re.compile(r'DCS transport worker: (\d+) focus evaluations off the render thread')
CK_STOP_RX = cl.WORKER_FAIL_RX      # rev13: the shared worker-failure pattern (readout_refly a1live uses it too); never the DLSS 5 latch


def _in(lines, s, e):
    return [(t, l) for t, l in lines if s <= t <= e]


def _last_state(lines, rx, upto):
    st = None
    for t, l in lines:
        if t > upto:
            break
        m = rx.search(l)
        if m:
            st = (t, m.group(1))
    return st


def eng_vbpin(tl, ck, s, e):
    st = _last_state(tl, VBPIN_STATE_RX, e)
    flips = [l for t, l in _in(tl, s, e) if VBPIN_STATE_RX.search(l)]
    sp = [(int(m.group(1)), int(p.group(1)) if p else 0) for t, l in _in(tl, s, e) for m in [SPREAD_WIN_RX.search(l)] if m
          for p in [PACKED_RX.search(l)]]
    busy = [x for x in sp if x[0] > 0 or x[1] > 0]
    out = st is not None and st[1] == 'out' and not flips
    if out and not busy:
        return True, f'spread per-draw hook out since {st[0]:%H:%M:%S} (every billboard VB pinned), no spread window in the cell'
    if out:
        return False, f'hook "out" but {len(busy)} spread window(s) still spread / packed draws'
    return False, ('spread per-draw hook in (' + (f'"{st[1]}" at {st[0]:%H:%M:%S}' if st else 'never taken out') + ')'
                   + (f', {len(busy)} spread window(s) with draws spread / packed' if busy else ''))


def eng_emptyskip2(tl, ck, s, e):
    def armed(l):
        m = ES_RX.search(l)
        return sum(int(m.group(i)) for i in (2, 3, 4)) if m else None
    before = [a for t, l in tl if t < s for a in [armed(l)] if a is not None]
    base = before[-1] if before else 0
    win = _in(tl, s, e)
    sk2 = [int(m.group(1)) for t, l in win for m in [ES2_RX.search(l)] if m]
    sk = [int(m.group(1)) for t, l in win for m in [ES_RX.search(l)] if m]
    arm = [a for t, l in win for a in [armed(l)] if a is not None]
    grown = max(arm) - base if arm else 0
    if sum(sk2) + sum(sk) > 0 or grown > 0:
        return True, f'skipped {sum(sk2) + sum(sk)} draws, chains armed +{grown} in the window'
    if not (sk2 or sk):
        return False, 'no "empty skip" line in the window (the skip is not running)'
    why = [m.group(1).strip() for t, l in win for m in [ES_NOTARMED_RX.search(l)] if m]
    w = [m for t, l in win for m in [ES_WATCH_RX.search(l)] if m]
    gu = [(t, m.group(1).strip(' :')) for t, l in tl if t <= e for m in [ES_GIVEUP_RX.search(l)] if m]
    txt = f'{len(sk) or len(sk2)} "empty skip" line(s): skipped 0, chains armed +0'
    if why:
        txt += f'; not armed: {why[-1][:120]}'
    if w:
        txt += f'; skip2 watch live={w[-1].group(1)} gaveUp={w[-1].group(2)} gaps={w[-1].group(3)}'
    if gu:
        txt += f'; given up at {gu[0][0]:%H:%M:%S} ("{gu[0][1][:110]}... stays off for this session")'
    return False, txt


def eng_prefilter(tl, ck, s, e):
    st = _last_state(tl, PF_STATE_RX, e)
    win = _in(tl, s, e)
    pas = [m.group(1) for t, l in win for m in [PF_PASS_RX.search(l)] if m]
    hits = [(m.group(1), int(m.group(2)), float(m.group(3))) for t, l in win for m in [PF_LINE_RX.search(l)] if m]
    four = st is not None and st[1] == '4-way'
    if four and '4-way' in pas and any(o == 'on' and n > 0 for o, n, _ in hits):
        per = statistics.fmean(f for _, _, f in hits)
        return True, f'size cache 4-way, {len(hits)} prefilter window(s), size-cache hits {per:.0f}/f'
    if not hits and not pas:
        return False, ('no "vb spread prefilter" line in the window: the spread per-draw hook (where the prefilter runs) '
                       'is not running (vbpin on: hook out)') + ('' if four else '; size cache not 4-way')
    return False, f'size cache {st[1] if st else "direct-mapped (never switched)"}' + (', no size-cache hit' if not any(n > 0 for _, n, _ in hits) else '')


def eng_a1live(tl, ck, s, e):
    win = _in(ck, s, e)
    ev = [int(m.group(1)) for t, l in win for m in [CK_WORKER_RX.search(l)] if m]
    stop = [l.strip()[:120] for t, l in ck if t <= e and CK_STOP_RX.search(l)]
    if sum(ev) > 0:
        return True, f'{len(ev)} worker line(s), {sum(ev)} focus evaluations off the render thread' + (f'; but: {stop[0]}' if stop else '')
    return False, (f'{len(ev)} worker line(s) with 0 evaluations' if ev else 'no "DCS transport worker:" line in the window') + (f'; {stop[0]}' if stop else '')


ENGAGE = {'BillboardPack': eng_vbpin, 'EmptySkip2': eng_emptyskip2, 'BillboardPrefilterCache': eng_prefilter,
          'DcsTransportWorker': eng_a1live}


ENG_END_MARGIN_S = CONFIRM_BEFORE_S   # the next cell's key is written ~0.3 s before its mark: the proof window ends this much earlier


def engagement(lever, tl, ck, s, e):
    """(active, evidence) of the lever over [s, e - ENG_END_MARGIN_S]; (None, ...) when no proof is defined for its key."""
    fn = ENGAGE.get(lever.get('key'))
    if fn is None:
        return None, 'no engagement proof defined for this key'
    return fn(tl, ck, s, max(s, e - dt.timedelta(seconds=ENG_END_MARGIN_S)))


def lever_engagement(j, lever, names, cells):
    """Per lever over the cells (each with 'eng'): status ENGAGED / INERT / PARTIAL / LEAK / NO PROOF and the counts."""
    on = [c for c in cells if c['bits'][j] == '1' and c.get('eng')]
    off = [c for c in cells if c['bits'][j] == '0' and c.get('eng')]
    con = [c for c in on if not c['why']]
    coff = [c for c in off if not c['why']]
    if any(c['eng'][j][0] is None for c in on + off):
        return dict(status='NO PROOF', on=len(on), on_eng=0, clean_on=len(con), clean_eng=0, leak=0, pattern='', pat=None, evidence=[])
    eng = [c for c in con if c['eng'][j][0]]
    ineng = [c for c in con if not c['eng'][j][0]]
    leak = [c for c in coff if c['eng'][j][0]]
    pattern, pat = '', None
    if eng and ineng:
        for i, nm in enumerate(names):
            if i == j:
                continue
            a = {c['bits'][i] for c in eng}
            b = {c['bits'][i] for c in ineng}
            if len(a) == 1 and len(b) == 1 and a != b:
                pattern = f'engaged only with {nm} {"on" if a == {"1"} else "off"}'
                pat = (i, next(iter(a)))
                break
    if leak:
        status = 'LEAK'
    elif not con:
        status = 'NO DATA'
    elif not eng:
        status = 'INERT'
    elif ineng:
        status = 'PARTIAL'
    else:
        status = 'ENGAGED'
    ev = []
    for c in (ineng[:1] + eng[:1] if status in ('INERT', 'PARTIAL') else (leak[:1] if leak else eng[:1])):
        ev.append(f'cell {c["k"]} {c["bits"]}: {c["eng"][j][1]}')
    return dict(status=status, on=len(on), on_eng=sum(1 for c in on if c['eng'][j][0]), clean_on=len(con), clean_eng=len(eng),
                leak=len(leak), pattern=pattern, pat=pat, evidence=ev)

T975 = [None, 12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228, 2.201, 2.179, 2.160, 2.145, 2.131,
        2.120, 2.110, 2.101, 2.093, 2.086, 2.080, 2.074, 2.069, 2.064, 2.060, 2.056, 2.052, 2.048, 2.045, 2.042]
T95 = [None, 6.314, 2.920, 2.353, 2.132, 2.015, 1.943, 1.895, 1.860, 1.833, 1.812, 1.796, 1.782, 1.771, 1.761, 1.753,
       1.746, 1.740, 1.734, 1.729, 1.725, 1.721, 1.717, 1.714, 1.711, 1.708, 1.706, 1.703, 1.701, 1.699, 1.697]


def tq(df, two_sided=True):
    """Student t quantile: 0.975 (two-sided 95 %) or 0.95 (one-sided 95 %); exact table to 30 df, then linear in 1/df to z."""
    tab, z = (T975, 1.95996) if two_sided else (T95, 1.64485)
    df = max(1, int(df))
    if df <= 30:
        return tab[df]
    return z + (tab[30] - z) * (1.0 / df) / (1.0 / 30)


# ---------------------------------------------------------------------------------------------------- small linear algebra
class Singular(Exception):
    pass


def inv(m):
    n = len(m)
    a = [list(map(float, r)) + [1.0 if i == j else 0.0 for j in range(n)] for i, r in enumerate(m)]
    for c in range(n):
        p = max(range(c, n), key=lambda r: abs(a[r][c]))
        if abs(a[p][c]) < 1e-9:
            raise Singular(f'column {c}')
        a[c], a[p] = a[p], a[c]
        d = a[c][c]
        a[c] = [v / d for v in a[c]]
        for r in range(n):
            if r != c and a[r][c] != 0.0:
                f = a[r][c]
                a[r] = [v - f * w for v, w in zip(a[r], a[c])]
    return [r[n:] for r in a]


def fit_ls(X, y):
    """Least squares: (beta, V = (X'X)^-1, rss, df)."""
    n, p = len(X), len(X[0])
    if n <= p:
        raise Singular('no residual degrees of freedom')
    xtx = [[sum(X[k][i] * X[k][j] for k in range(n)) for j in range(p)] for i in range(p)]
    v = inv(xtx)
    xty = [sum(X[k][i] * y[k] for k in range(n)) for i in range(p)]
    beta = [sum(v[i][j] * xty[j] for j in range(p)) for i in range(p)]
    rss = sum((y[k] - sum(X[k][i] * beta[i] for i in range(p))) ** 2 for k in range(n))
    return beta, v, rss, n - p


def contrast(beta, v, s2, c):
    est = sum(ci * bi for ci, bi in zip(c, beta))
    var = s2 * sum(c[i] * v[i][j] * c[j] for i in range(len(c)) for j in range(len(c)))
    return est, math.sqrt(max(var, 0.0))


# ---------------------------------------------------------------------------------------------------- plan and samples
def load_plan(path):
    with open(path, encoding='utf-8-sig') as fh:
        d = json.load(fh)
    return d.get('factorial', d)


def mark_windows(arm, settle):
    """[(label, mark, start, end)]: start = mark + settle, end = the next mark (the last mark ends nothing)."""
    mk = sorted(rb.marks(arm), key=lambda x: x[0])
    out = []
    for i, (t, lab) in enumerate(mk):
        if i + 1 < len(mk):
            out.append((lab, t, t + dt.timedelta(seconds=settle), mk[i + 1][0]))
    return out


def endpoints(tl, s, e):
    rt, frames = rb2.rt_in(tl, s, e)
    perf = rb2.perf_in(tl, s, e)
    ivs = [1000.0 / p['fps'] for p in perf if p['fps'] > 0]
    return dict(rt=rt, frames=frames, ft=statistics.fmean(ivs) if ivs else None, nperf=len(ivs))


def window_why(tl, arm, s, e, mark, ep, dirty_fn):
    why = list(dirty_fn(tl, s, e, arm, mark))
    if ep['rt'] is None or ep['frames'] < MIN_FRAMES:
        why.append(f'too few samples (render thread {ep["frames"]} frames, need {MIN_FRAMES})')
    if ep['ft'] is None or ep['nperf'] < MIN_PERF:
        why.append(f'too few samples (frame interval {ep["nperf"]} perf lines, need {MIN_PERF})')
    return why


def cheeky_default(arm):
    try:
        import readout_block3 as rb3
        return rb3.cheeky_timed(arm)
    except Exception:
        return []


def confirmed(lever, target, mark, tl, ck):
    """True when the switch of lever to target has its log line from CONFIRM_BEFORE_S before the mark to CONFIRM_AFTER_S after."""
    lo = mark - dt.timedelta(seconds=CONFIRM_BEFORE_S)
    hi = mark + dt.timedelta(seconds=CONFIRM_AFTER_S)
    if lever.get('confirm') == 'cheeky':
        key = re.compile(r'live reload: applied [^;]*\b' + re.escape(lever['key']) + r'\b')
        return any(lo <= t <= hi and key.search(l) for t, l in ck)
    rx = re.compile(r'ini reloaded.*\b' + re.escape(lever['section'] + '.' + lever['key']) + r' \S+->' + re.escape(str(target)) + r'(?=,| \(|$)')
    return any(lo <= t <= hi and rx.search(l) for t, l in tl)


def collect(arm, plan, settle=None, dirty_fn=None, ck=None):
    """Everything read from the start: aa windows, cells (with why-dropped), switch confirmations."""
    dirty_fn = dirty_fn or rb2.dirty
    settle = plan.get('settleSec', 8) if settle is None else settle
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    if ck is None:
        ck = cheeky_default(arm) if any(l.get('confirm') == 'cheeky' for l in plan['levers']) else []
    wins = mark_windows(arm, settle)
    levers = plan['levers']
    byk = {}
    aa = {}
    for lab, mark, s, e in wins:
        m = CELL_RX.match(lab)
        a = AA_RX.match(lab)
        if m:
            byk[int(m.group(1))] = (m.group(3), mark, s, e)
        elif a:
            aa[int(a.group(1))] = (mark, s, e)
    cells, unconfirmed = [], []
    prev = '0' * len(levers)
    for c in plan['cells']:
        k, bits = int(c['k']), c['bits']
        rec = dict(k=k, rep=int(c['rep']), bits=bits, why=[], rt=None, ft=None, frames=0, nperf=0)
        changed = [j for j in range(len(levers)) if bits[j] != prev[j]]
        if k not in byk:
            rec['why'].append('no mark')
            if changed:
                unconfirmed.append(f'cell {k}: no mark ({", ".join(levers[j]["name"] for j in changed)})')
        else:
            sb, mark, s, e = byk[k]
            if sb != bits:
                rec['why'].append(f'mark bits {sb} differ from the plan {bits}')
            ep = endpoints(tl, s, e)
            rec.update(rt=ep['rt'], ft=ep['ft'], frames=ep['frames'], nperf=ep['nperf'], mark=mark)
            rec['why'] += window_why(tl, arm, s, e, mark, ep, dirty_fn)
            rec['eng'] = [engagement(lv, tl, ck, s, e) for lv in levers]   # fact2
            for j in changed:
                tgt = levers[j]['on'] if bits[j] == '1' else levers[j]['off']
                if not confirmed(levers[j], tgt, mark, tl, ck):
                    unconfirmed.append(f'cell {k} {levers[j]["name"]} -> {tgt} (no "{ "live reload: applied" if levers[j].get("confirm") == "cheeky" else "ini reloaded" }" line within {CONFIRM_AFTER_S:.0f} s of {mark:%H:%M:%S})')
        prev = bits
        cells.append(rec)
    aaw = []
    for w in (1, 2):
        if w not in aa:
            aaw.append(dict(w=w, why=['no mark'], rt=None, ft=None))
            continue
        mark, s, e = aa[w]
        ep = endpoints(tl, s, e)
        aaw.append(dict(w=w, rt=ep['rt'], ft=ep['ft'], why=window_why(tl, arm, s, e, mark, ep, dirty_fn)))
    return dict(cells=cells, aa=aaw, unconfirmed=unconfirmed, settle=settle)


# ---------------------------------------------------------------------------------------------------- the fit
def design_row(bits, rep, tpos, k, reps, inter, drift, block):
    x = [int(b) - 0.5 for b in bits]
    row = [1.0] + x
    if inter:
        row += [x[i] * x[j] for i in range(k) for j in range(i + 1, k)]
    if block:
        row += [1.0 if rep == r else 0.0 for r in reps[1:]]
    if drift:
        row.append(tpos)
    return row


def stat_of(fit, c, k):
    """Contrast c (one weight per lever) of a fit: estimate, se, two-sided 95 % and one-sided 95 % bounds."""
    t2, t1 = tq(fit['df']), tq(fit['df'], False)
    est, se = contrast(fit['beta'], fit['v'], fit['s2'], [0.0] + list(c) + [0.0] * (len(fit['beta']) - 1 - k))
    return dict(est=est, se=se, lo=est - t2 * se, hi=est + t2 * se, lo_os=est - t1 * se, hi_os=est + t1 * se)


def simple_effect(fit, k, j, i, level):
    """Effect of lever j with lever i at level ('0' / '1'), from the two-way interaction fit: b_j + g_ij x_i (x = +-0.5)."""
    f = fit.get('ifit')
    if not f:
        return None
    c = [0.0] * len(f['beta'])
    c[1 + j] = 1.0
    idx = 1 + k
    for a in range(k):
        for b in range(a + 1, k):
            if {a, b} == {i, j}:
                c[idx] = 0.5 if level == '1' else -0.5
            idx += 1
    est = sum(ci * bi for ci, bi in zip(c, f['beta']))
    se = math.sqrt(max(f['s2'] * sum(c[x] * f['v'][x][y] * c[y] for x in range(len(c)) for y in range(len(c))), 0.0))
    t2, t1 = tq(f['df']), tq(f['df'], False)
    return dict(est=est, se=se, lo=est - t2 * se, hi=est + t2 * se, lo_os=est - t1 * se, hi_os=est + t1 * se)


def fit_endpoint(rows, key, k, names):
    """rows: clean cells. Tries (interactions only reported), blocks + drift, then fewer terms. Returns dict or None."""
    n_all = max(r['k'] for r in rows)
    tmean = statistics.fmean(r['k'] for r in rows)
    reps = sorted({r['rep'] for r in rows})
    y = [r[key] for r in rows]
    out = None
    for block, drift in ((True, True), (False, True), (True, False), (False, False)):
        try:
            X = [design_row(r['bits'], r['rep'], (r['k'] - tmean) / n_all, k, reps, False, drift, block) for r in rows]
            beta, v, rss, df = fit_ls(X, y)
        except Singular:
            continue
        s2 = rss / df
        out = dict(beta=beta, v=v, s2=s2, s=math.sqrt(s2), df=df, block=block, drift=drift, reps=reps)
        out['trend'] = beta[-1] if drift else 0.0
        out['trend_se'] = math.sqrt(s2 * v[-1][-1]) if drift else None
        break
    if out is None:
        return None

    def stat(c):
        return stat_of(out, c, k)

    def unit(j):
        c = [0.0] * k
        c[j] = 1.0
        return c
    out['lever'] = {names[j]: stat(unit(j)) for j in range(k)}
    out['cum'] = stat([1.0] * k)
    out['loo'] = {names[j]: stat([0.0 if i == j else 1.0 for i in range(k)]) for j in range(k)}
    # two-way interactions (separate fit; only when the design can estimate them with residual df left)
    out['inter'] = None
    try:
        X = [design_row(r['bits'], r['rep'], (r['k'] - tmean) / n_all, k, reps, True, out['drift'], out['block']) for r in rows]
        b2, v2, rss2, df2 = fit_ls(X, y)
        if df2 >= 4:
            s22 = rss2 / df2
            tt = tq(df2)
            res = {}
            idx = 1 + k
            for i in range(k):
                for j in range(i + 1, k):
                    se = math.sqrt(s22 * v2[idx][idx])
                    res[f'{names[i]} x {names[j]}'] = dict(est=b2[idx], se=se, lo=b2[idx] - tt * se, hi=b2[idx] + tt * se)
                    idx += 1
            out['inter'] = res
            out['ifit'] = dict(beta=b2, v=v2, s2=s22, df=df2)   # fact2: simple effects of a lever at another's level
    except Singular:
        pass
    return out


def lever_verdict(st):
    if st['lo_os'] > 0:
        return 'KILL'
    if st['hi_os'] < NI_MARGIN:
        return 'PASS'
    return 'NOT RESOLVED'


def secondary(rt, ft, noisy=False):
    """The render-thread cycles line next to a verdict (never the verdict); nothing when its gates marked it noisy."""
    if noisy:
        return ''
    if rt['lo_os'] > 0:
        return f'secondary: {RT_LABEL} higher ({rt["est"]:+.3f} ms, one-sided lower bound {rt["lo_os"]:+.3f} > 0): reported, not judged'
    if rt['hi_os'] < 0 and not ft['hi_os'] < 0:
        return f'secondary: {RT_LABEL} lower ({rt["est"]:+.3f} ms), {NOT_A_WIN}'
    return ''


def combine_lever(rt, ft, noisy=False):
    """Verdict on the frame interval (primary); the render-thread cycles only add a secondary line."""
    v = lever_verdict(ft)
    sec = secondary(rt, ft, noisy)
    tail = ('; ' + sec) if sec else ''
    if v == 'KILL':
        return 'KILL', f'frame interval slower with 95 % one-sided confidence (lower bound {ft["lo_os"]:+.3f} > 0)' + tail
    if v == 'PASS':
        if ft['hi_os'] < 0:
            return 'PASS', f'faster: frame interval upper bound {ft["hi_os"]:+.3f} < 0' + tail
        return 'PASS', f'frame interval not slower by {NI_MARGIN} ms (non-inferior, upper bound {ft["hi_os"]:+.3f})' + tail
    return 'NOT RESOLVED', f'frame interval upper bound {ft["hi_os"]:+.3f} >= {NI_MARGIN}' + tail


def combine_cum(rt, ft, noisy=False):
    """Superiority on the frame interval (primary); CYCLES_ONLY when only the render-thread cycles fall (not when noisy)."""
    sec = secondary(rt, ft, noisy)
    tail = ('; ' + sec) if sec and not (rt['hi_os'] < 0 and not ft['hi_os'] < 0) else ''
    if ft['lo_os'] > 0:
        return 'NO-GO', f'frame interval slower with 95 % one-sided confidence (lower bound {ft["lo_os"]:+.3f} > 0)' + tail
    if ft['hi_os'] < 0:
        return 'GO', f'frame interval lower (upper bound {ft["hi_os"]:+.3f} < 0)' + tail
    if rt['hi_os'] < 0 and not noisy:
        return CYCLES_ONLY, f'{RT_LABEL} lower, {NOT_A_WIN}'
    return 'NOT RESOLVED', 'superiority of the frame interval not shown' + tail


def cell_flags(clean):
    base = [r for r in clean if set(r['bits']) == {'0'}]
    if not base:
        return []
    brt = statistics.fmean(r['rt'] for r in base)
    bft = statistics.fmean(r['ft'] for r in base)
    out = []
    for r in clean:
        if set(r['bits']) == {'0'}:
            continue
        drop, fdrop = brt - r['rt'], bft - r['ft']
        if drop >= FLAG_RT_DROP and fdrop < max(FLAG_FT_MIN, drop / 3.0):
            out.append((r, drop, fdrop))
    return out


def analyze(arm, plan, settle=None, dirty_fn=None, ck=None, rules='plan'):
    names = [l['name'] for l in plan['levers']]
    k = len(names)
    g = gates_of(plan, rules)
    gp, gs = g['primary'], g['secondary']
    d = collect(arm, plan, settle, dirty_fn, ck)
    cells, invalid, noisy = d['cells'], [], []

    def gate(role, txt):   # fact2: a failed gate makes the start INVALID (role validity) or labels its metric (role label)
        (invalid if role == 'validity' else noisy).append(txt)
    for _, e in rb.arm_errors([arm]):
        if rb.WATCHDOG_TAG in e:     # r9c: the in-flight watchdog stopped the start
            invalid.append('the in-flight watchdog stopped the start: ' + e.split(rb.WATCHDOG_TAG, 1)[1].strip(' :')[:160])
    for u in d['unconfirmed']:
        invalid.append('switch not confirmed: ' + u)
    if any(l.get('confirm') == 'cheeky' for l in plan['levers']) and rb2.cheeky_problem(arm):
        invalid.append(rb2.cheeky_problem(arm))     # review rev1 #10/#11: no mixed-start Cheeky lines
    # A/A preamble
    a1, a2 = d['aa']
    aa = dict(w1=a1, w2=a2, drift_rt=None, drift_ft=None)
    if a1['why'] or a2['why']:
        invalid.append('A/A preamble unusable: ' + '; '.join(f'aa {a["w"]}: {", ".join(a["why"])}' for a in (a1, a2) if a['why']))
    else:
        aa['drift_rt'], aa['drift_ft'] = a2['rt'] - a1['rt'], a2['ft'] - a1['ft']
        if gs.get('aaDriftMaxMs') is not None and abs(aa['drift_rt']) > gs['aaDriftMaxMs']:
            gate(gs['role'], f'A/A drift {aa["drift_rt"]:+.3f} ms in the {RT_LABEL} (limit {gs["aaDriftMaxMs"]})')
        if gp.get('aaDriftMaxMs') is not None and abs(aa['drift_ft']) > gp['aaDriftMaxMs']:
            gate(gp['role'], f'A/A drift {aa["drift_ft"]:+.3f} ms in the frame interval (limit {gp["aaDriftMaxMs"]})')
    clean = [c for c in cells if not c['why']]
    planned = len(cells)
    if planned == 0 or len(clean) < MIN_CLEAN_FRAC * planned:
        invalid.append(f'too few clean cells: {len(clean)} of {planned} (need {MIN_CLEAN_FRAC * 100:.0f} %)')
    for j, nm in enumerate(names):
        for lvl in '01':
            n = sum(1 for c in clean if c['bits'][j] == lvl)
            if n < MIN_LEVEL_CELLS:
                invalid.append(f'too few clean cells with {nm} {"on" if lvl == "1" else "off"}: {n} (need {MIN_LEVEL_CELLS})')
    fits = {}
    if clean and not any(s.startswith('too few clean cells with') for s in invalid):
        for key in ('rt', 'ft'):
            fits[key] = fit_endpoint(clean, key, k, names)
        if not fits['rt'] or not fits['ft']:
            invalid.append('the design cannot be fitted (singular after the dropped cells)')
            fits = {}
    if fits and gs.get('cellSdMaxMs') is not None and fits['rt']['s'] > gs['cellSdMaxMs']:
        gate(gs['role'], f'cell sd {fits["rt"]["s"]:.3f} ms in the {RT_LABEL} above the limit {gs["cellSdMaxMs"]}')
    if fits and gp.get('cellSdMaxMs') is not None and fits['ft']['s'] > gp['cellSdMaxMs']:
        gate(gp['role'], f'cell sd {fits["ft"]["s"]:.3f} ms in the frame interval above the limit {gp["cellSdMaxMs"]}')
    # fact2: engagement per lever (the proofs of every marked cell; the clean on-cells decide)
    eng = {nm: lever_engagement(j, plan['levers'][j], names, cells) for j, nm in enumerate(names)}
    res = dict(names=names, planned=planned, clean=len(clean), cells=cells, aa=aa, fits=fits, invalid=invalid, settle=d['settle'],
               gates=g, noisy=noisy, engagement=eng)
    res['status'] = 'INVALID' if invalid else 'VALID'
    if fits:
        rt, ft = fits['rt'], fits['ft']
        nz = bool(noisy)
        res['levers'] = {}
        for nm in names:
            v, why = combine_lever(rt['lever'][nm], ft['lever'][nm], nz)
            st = eng[nm]
            s_ = ft['lever'][nm]
            eff = f'{s_["est"]:+.3f} ms [95 % CI {s_["lo"]:+.3f}, {s_["hi"]:+.3f}]'
            if st['status'] == 'INERT':
                v, why = 'INERT', (f'on but never engaged (0 of {st["clean_on"]} clean on-cells): its frame-interval effect {eff} is the cost of the '
                                   f'machinery switched on while it does nothing, NOT the lever\'s effect; not judged (INVALID for this lever, never KILL / NO-GO); '
                                   f'without the engagement proof these numbers would read {lever_verdict(s_)}')
            elif st['status'] == 'PARTIAL':
                v, why = 'PARTIAL', (f'engaged in {st["clean_eng"]} of {st["clean_on"]} clean on-cells' + (f' ({st["pattern"]})' if st['pattern'] else '')
                                     + f': the effect {eff} mixes engaged and inert cells; not judged')
                se_ = simple_effect(ft, k, names.index(nm), st['pat'][0], st['pat'][1]) if st.get('pat') else None
                if se_:
                    st['simple'] = se_
                    why += (f'. Information only (not a verdict): its effect in the cells where it can act ({st["pattern"][len("engaged only with "):]}, '
                            f'two-way interaction fit) is {se_["est"]:+.3f} ms [95 % CI {se_["lo"]:+.3f}, {se_["hi"]:+.3f}], one-sided upper {se_["hi_os"]:+.3f}')
            elif st['status'] == 'LEAK':
                v, why = 'LEAK', f'active in {st["leak"]} clean off-cells: the off level is not off; not judged (effect {eff})'
            elif st['status'] == 'NO DATA':
                v, why = 'NO DATA', 'no clean on-cell with an engagement proof; not judged'
            elif st['status'] == 'NO PROOF':
                why += '; engagement not proven (no proof defined for this key)'
            res['levers'][nm] = dict(verdict=v, why=why)
        bad = [f'{nm} {eng[nm]["status"]}' for nm in names if eng[nm]['status'] not in ('ENGAGED', 'NO PROOF')]
        cv, cw = combine_cum(rt['cum'], ft['cum'], nz)
        if bad:
            cv, cw = 'NOT JUDGED', (f'all-on is not the candidate state ({", ".join(bad)}); without the engagement proof these numbers would read {cv}')
            okj = [j for j, nm in enumerate(names) if eng[nm]['status'] in ('ENGAGED', 'NO PROOF')]
            if okj:
                c = [1.0 if j in okj else 0.0 for j in range(k)]
                res['cum_engaged'] = dict(levers=[names[j] for j in okj], ft=stat_of(ft, c, k), rt=stat_of(rt, c, k))
        res['cum'] = dict(verdict=cv, why=cw)
        res['flags'] = [] if nz else [(r['k'], r['bits'], dr, fd) for r, dr, fd in cell_flags(clean)]
        on = [c for c in clean if set(c['bits']) == {'1'}]
        off = [c for c in clean if set(c['bits']) == {'0'}]
        res['direct'] = dict(n_on=len(on), n_off=len(off),
                             rt=(statistics.fmean(c['rt'] for c in on) - statistics.fmean(c['rt'] for c in off)) if on and off else None,
                             ft=(statistics.fmean(c['ft'] for c in on) - statistics.fmean(c['ft'] for c in off)) if on and off else None)
    return res


# ---------------------------------------------------------------------------------------------------- report
def f3(x, w=7):
    return 'n/a'.rjust(w) if x is None else f'{x:+.3f}'.rjust(w)


def render(res, reread=None):
    g = res.get('gates') or GATES_R1
    eng = res.get('engagement') or {}
    notj = [nm for nm in res['names'] if nm in eng and eng[nm]['status'] not in ('ENGAGED', 'NO PROOF')]
    head = f'# Factorial live start: {res["status"]} (rules {g["rules"]})'
    if res['status'] == 'VALID' and notj:
        head += ' - levers not judged: ' + ', '.join(f'{nm} ({eng[nm]["status"]})' for nm in notj)
    L = [head, '']
    if reread:
        L += ['**RE-READ, PROVISIONAL.** ' + reread, '']
    L += [f'Rules {g["rules"]} ({g["changed"]}): {g["why"]}. Gates: frame interval (primary, {g["primary"]["role"]}) A/A drift '
          f'<= {g["primary"]["aaDriftMaxMs"]} ms, cell sd ' + (f'<= {g["primary"]["cellSdMaxMs"]} ms' if g['primary']['cellSdMaxMs'] is not None else 'no gate (its noise widens the CI)')
          + f'; {RT_LABEL} (secondary, {g["secondary"]["role"]}) A/A drift <= {g["secondary"]["aaDriftMaxMs"]} ms, cell sd <= {g["secondary"]["cellSdMaxMs"]} ms.', '']
    if res['invalid']:
        L += ['INVALID, nothing is judged:'] + [f'- {x}' for x in res['invalid']] + ['']
    if res.get('noisy'):
        L += [f'Secondary metric ({RT_LABEL}) NOISY, not judged (its gates only label it, rules {g["rules"]}):'] + [f'- {x}' for x in res['noisy']] + ['']
    L += [f'Cells: {res["clean"]} clean of {res["planned"]} planned (settle {res["settle"]:g} s dropped per cell).']
    dropped = [c for c in res['cells'] if c['why']]
    for c in dropped[:12]:
        L.append(f'- cell {c["k"]} r{c["rep"]} {c["bits"]} dropped: ' + '; '.join(c['why']))
    if len(dropped) > 12:
        L.append(f'- ... and {len(dropped) - 12} more')
    aa = res['aa']
    L += ['', f'A/A preamble drift (window 2 - window 1): frame interval {f3(aa["drift_ft"]).strip()} ms (limit {g["primary"]["aaDriftMaxMs"]}, primary), '
          f'{RT_LABEL} {f3(aa["drift_rt"]).strip()} ms (limit {g["secondary"]["aaDriftMaxMs"]}, secondary).']
    if eng:
        L += ['', '## Engagement (proof from the logs, per on-cell window after the settle)',
              '| lever | status | engaged in on-cells (all marked) | engaged in clean on-cells | active in clean off-cells | evidence |', '|---|---|---|---|---|---|']
        for nm in res['names']:
            e = eng[nm]
            L.append(f'| {nm} | {e["status"]} | {e["on_eng"]} of {e["on"]} | {e["clean_eng"]} of {e["clean_on"]} | {e["leak"]} | '
                     + ('; '.join(e['evidence']) + (f' ({e["pattern"]})' if e['pattern'] else '')).replace('|', '/') + ' |')
    fits = res['fits']
    if not fits:
        return '\n'.join(L) + '\n'
    L.append('')
    nz = bool(res.get('noisy'))
    for key, title in (('ft', 'frame interval (mean of 1000/fps): PRIMARY, the verdicts stand on it'),
                       ('rt', f'{RT_LABEL} per frame (payload rt_us/f = QueryThreadCycleTime): secondary, not own work, not a bound test'
                        + (': NOISY, NOT JUDGED' if nz else ''))):
        f = fits[key]
        L += [f'## {title}', f'cell sd {f["s"]:.3f} ms, {f["df"]} df, blocks per replicate {"yes" if f["block"] else "no"}, '
              'drift term ' + (('yes: %+.3f ms over the start (se %.3f)' % (f['trend'], f['trend_se'])) if f['drift'] else 'no'), '',
              '| term (on - off, ms) | effect | se | 95 % CI | 1-sided 95 % upper | verdict |', '|---|---|---|---|---|---|']
        for nm in res['names']:
            s = f['lever'][nm]
            if key == 'rt' and nz:
                v = 'noisy, not judged'
            elif key == 'ft' and nm in res.get('levers', {}) and res['levers'][nm]['verdict'] in ('INERT', 'PARTIAL', 'LEAK', 'NO DATA'):
                v = res['levers'][nm]['verdict'] + (' (machinery cost)' if res['levers'][nm]['verdict'] == 'INERT' else ', not judged')
            else:
                v = lever_verdict(s)
            L.append(f'| {nm} | {s["est"]:+.3f} | {s["se"]:.3f} | [{s["lo"]:+.3f}, {s["hi"]:+.3f}] | {s["hi_os"]:+.3f} | {v} |')
        s = f['cum']
        L.append(f'| **cumulative (all on - all off)** | {s["est"]:+.3f} | {s["se"]:.3f} | [{s["lo"]:+.3f}, {s["hi"]:+.3f}] | {s["hi_os"]:+.3f} | '
                 + ('noisy, not judged' if key == 'rt' and nz else f'{"superior" if s["hi_os"] < 0 else ("slower" if s["lo_os"] > 0 else "not shown")}') + ' |')
        for nm in res['names']:
            s = f['loo'][nm]
            L.append(f'| all on except {nm} | {s["est"]:+.3f} | {s["se"]:.3f} | [{s["lo"]:+.3f}, {s["hi"]:+.3f}] | {s["hi_os"]:+.3f} | |')
        ce = res.get('cum_engaged')
        if ce:
            s = ce[key]
            L.append(f'| engaged levers only ({" + ".join(ce["levers"])}; information, not a verdict) | {s["est"]:+.3f} | {s["se"]:.3f} | '
                     f'[{s["lo"]:+.3f}, {s["hi"]:+.3f}] | {s["hi_os"]:+.3f} | |')
        L.append('')
        if f['inter']:
            big = {k: v for k, v in f['inter'].items() if v['lo'] > 0 or v['hi'] < 0}
            L.append(f'Two-way interactions (change of one lever\'s effect between the other on and off): {len(f["inter"])} fitted, '
                     f'{len(big)} with a 95 % CI excluding 0' + (': ' + ', '.join(f'{k} {v["est"]:+.3f} [{v["lo"]:+.3f}, {v["hi"]:+.3f}]' for k, v in big.items()) if big else '') + '.')
            L.append('')
    d = res['direct']
    L += ['## Direct contrast of the cells that were all on / all off', f'{d["n_on"]} all-on and {d["n_off"]} all-off clean cells: frame interval {f3(d["ft"]).strip()} ms, '
          f'{RT_LABEL} {f3(d["rt"]).strip()} ms (cross-check of the cumulative; few cells).', '']
    L += ['## Verdicts (frame interval, primary: non-inferiority +%.2f ms one-sided 95 %%; cumulative superiority; render-thread cycles secondary)' % NI_MARGIN
          + (' - NOT JUDGED: the start is INVALID, shown for the record' if res['status'] == 'INVALID' else '')]
    for nm in res['names']:
        L.append(f'- {nm}: **{res["levers"][nm]["verdict"]}** ({res["levers"][nm]["why"]})')
    L.append(f'- cumulative: **{res["cum"]["verdict"]}** ({res["cum"]["why"]})')
    if res['flags']:
        L += ['', f'Cells where the {RT_LABEL} fell but {NOT_A_WIN}: '
              + ', '.join(f'cell {k} {b} (cycles {-dr:+.2f}, interval {-fd:+.2f} ms)' for k, b, dr, fd in res['flags'][:10])
              + (f' ... {len(res["flags"])} in all' if len(res['flags']) > 10 else '')]
    return '\n'.join(L) + '\n'


def early_check(argv):
    """--early (r9c): OK / ABORT from the start so far (early.py; the watchdog runs after the A/A and the first cells).
      common      FLY reached, measurement marks, perf lines fresh, fps median >= 16 since the first mark.
      switches    every lever change of every cell whose mark is at least CONFIRM_AFTER_S old has its confirmation line
                  (engine: "ini reloaded ... Section.Key a->b"; Cheeky: "live reload: applied ... Key"), as the final read.
      Cheeky      with a Cheeky lever in the plan: Cheeky log lines present (DLSS 5 on, the Cheeky lever can act).
      marks       the cell marks so far follow the plan's bit strings.
      engagement  (fact2, 2026-12-09) the reader's proofs (ENGAGE) over every cell window closed by the snapshot (at least
                  early.MIN_WIN_S after the settle): a lever on in >= 1 checked cell and engaged in none is INERT -> ABORT;
                  a lever active in an off-cell is LEAK -> ABORT (INVALID-class, early.py); engaged in some only: info."""
    import early
    a = early.args(argv)
    plan = load_plan(a.plan or os.path.join(HERE, 'factorial', 'factorial.json'))
    probs, info = early.common(a.arm, a.min_fps)
    now = early.now_of(a.arm)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    levers = plan['levers']
    has_ck = any(l.get('confirm') == 'cheeky' for l in levers)
    ck = cheeky_default(a.arm) if has_ck else []
    if has_ck and rb2.cheeky_problem(a.arm):
        probs.append(rb2.cheeky_problem(a.arm))
    elif has_ck and not ck:
        probs.append('no Cheeky log lines: Cheeky is not loaded (DLSS 5 off?), the Cheeky lever is inert')
    bymark = {}
    for t, lab in rb.marks(a.arm):
        m = CELL_RX.match(lab)
        if m:
            bymark[int(m.group(1))] = (m.group(3), t)
    prev, seen, bad, wrong = '0' * len(levers), 0, [], []
    for c in plan['cells']:
        k, bits = int(c['k']), c['bits']
        if k not in bymark:
            break
        sb, mark = bymark[k]
        if sb != bits:
            wrong.append(f'cell {k}: mark bits {sb}, plan {bits}')
        if now is None or (now - mark).total_seconds() >= CONFIRM_AFTER_S:
            seen += 1
            for j in range(len(levers)):
                if bits[j] != prev[j]:
                    tgt = levers[j]['on'] if bits[j] == '1' else levers[j]['off']
                    if not confirmed(levers[j], tgt, mark, tl, ck):
                        bad.append(f'cell {k} {levers[j]["name"]} -> {tgt}')
        prev = bits
    if wrong:
        probs.append('cell marks differ from the plan: ' + '; '.join(wrong[:3]))
    # fact2: engagement proofs over the closed cell windows
    import early as _e
    st = {j: dict(on=0, eng=0, leak=[], ev='') for j in range(len(levers))}
    for lab, mark, s_, e_ in mark_windows(a.arm, plan.get('settleSec', 8)):
        m = CELL_RX.match(lab)
        if not m or (e_ - s_).total_seconds() < _e.MIN_WIN_S:
            continue
        bits = m.group(3)
        for j, lv in enumerate(levers):
            act, ev = engagement(lv, tl, ck, s_, e_)
            if act is None:
                continue
            if bits[j] == '1':
                st[j]['on'] += 1
                st[j]['eng'] += 1 if act else 0
                if not act and not st[j]['ev']:
                    st[j]['ev'] = f'cell {m.group(1)}: {ev}'
            elif act:
                st[j]['leak'].append(f'cell {m.group(1)}: {ev}')
    for j, lv in enumerate(levers):
        x = st[j]
        if x['on'] and not x['eng']:
            probs.append(f'{lv["name"]} INERT: on in {x["on"]} checked cell(s), engaged in none ({x["ev"][:300]})')
        elif x['on']:
            info.append(f'{lv["name"]} engaged in {x["eng"]} of {x["on"]} checked on-cell(s)' + (f' (not in: {x["ev"][:160]})' if x['eng'] < x['on'] else ''))
        if x['leak']:
            probs.append(f'{lv["name"]} LEAK: active in {len(x["leak"])} off-cell(s) ({x["leak"][0][:200]})')
    if bad:
        probs.append(f'{len(bad)} lever switch(es) not confirmed within {CONFIRM_AFTER_S:.0f} s (key change not seen): ' + ', '.join(bad[:4]))
    elif seen:
        info.append(f'{seen} cell(s): every lever switch confirmed')
    return early.finish(probs, info)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--arm', required=True)
    ap.add_argument('--plan', required=True)
    ap.add_argument('--settle', type=float)
    ap.add_argument('--out')
    ap.add_argument('--json')
    ap.add_argument('--rules', choices=('plan', 'r1', 'r2'), default='plan', help='gates: from the plan (default), r1 (first read) or r2 (fact2)')
    ap.add_argument('--reread', help='a re-read under rules changed after the data were seen: the banner text (PROVISIONAL)')
    a = ap.parse_args(argv)
    res = analyze(a.arm, load_plan(a.plan), a.settle, rules=a.rules)
    text = render(res, a.reread)
    if a.out:
        with open(a.out, 'w', encoding='utf-8') as fh:
            fh.write(text)
    if a.json:
        with open(a.json, 'w', encoding='utf-8') as fh:
            json.dump(res, fh, default=str, indent=1)
    sys.stdout.write(text)
    return 0 if res['status'] == 'VALID' else 2


if __name__ == '__main__':
    sys.exit(main())
