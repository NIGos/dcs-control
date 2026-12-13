"""Read-out of the water item (2026-12-09): F9 water sample merge ([Water] MergeWaterSample, branch perf/f9-water-merge, the
normal payload), one DCS start on the F-14B Afghanistan ground scene (gen-water.ps1). Read only; standard library; the
helpers of readout_block1.py (rb), readout_block2.py (rb2) and readout_block4.py (rb4: PNG / capture decoding) only.

  py -3 -I readout_water.py --run <go-fgdiag runs\\<stamp> folder> [--plan planWATER.json] [--out <file.md>] [--dcs-logs <dir>]

The start (arm folder rig\\water_water_<MMdd-HHmm>_<on|off>): marks "exact" (30 s, MergeWaterSample 3 = observe), "aa 1"
"aa 2" (A/A, key 0), "block k off|on" (on = MergeWaterSample 1), "img a1" (0) "img b" (1) "img a2" (0), "end".
The engine lines read (water_merge.h's formats):
  water frustum: f= qpc= v= main= water= sh= share= inside= clr_deg= clr_m= side_deg=h1,h2,v1,v2 near_eq= far=m/w ...
                 (the instrument, [Water] FrustumLogEvery: the collect hook's ClippingVolumes per HMD view)
  water merge:   mode= qpc= sec= parses= water= dcs_merged= engaged= merge_ok= merged= samples_saved= per_parse= kept:
                 no_main= differ= outside= decode= not_dry= no_view= fault= clr_deg_min= merged_drawn=
  water merge: hook in at Visualizer+0x<rva> (...)      water merge: not installed: ...
  logic wait: frames= waited= (p%) ms mean/p50/p95/max=a/b/c/d dcs calls= waits= total_ms= per_frame_ms= mean_all_ms=
The criterion, written BEFORE the flight (every threshold a named constant below):
  1. EXACTNESS first (nothing else is read when it fails):
     EXACT       the instrument has >= MIN_FRUSTUM lines for each of the 4 views, every one inside=1; and the "exact" segment's
                 window lines (observe) sum merge_ok > 0 with outside = decode = fault = differ = no_main = 0.
     NOT EXACT   any instrument line inside=0, or outside > 0 in the observe segment: the water frustum is not always inside
                 the main one -> item verdict NO-GO (mode 1 cannot be exact here; the fallback is mode 2, a separate item).
                 Also printed: per view the min clearance, the symmetric part (h1 + h2) / 2 (a field-of-view difference) and
                 the antisymmetric part (h1 - h2) / 2 with its sd over the lines (a jitter shift moves it frame to frame).
     INVALID     no instrument lines, no window lines in the observe segment, a "not installed" line, or differ / no_main /
                 decode / fault > 0 (the identity checks or the decoding failed: an instrument problem, never a NO-GO).
  2. PROTECTION: the hook lines name only Visualizer+0xcb6e0 (outside edterrainGraphics41 and every Visualizer excluded
     range: EXCLUDED below); protection-path changes = hook RVAs inside an excluded range + edterrainGraphics41 patches = 0.
     Anything else -> INVALID (the build is not the reviewed one).
  3. ENGAGEMENT: every B block's window lines (after the settle) sum merged > 0; every A block merged = 0. Else INVALID.
  4. TIMING (as lrp): A/A frame interval within AA_FT_MS (aa1 2026-12-09: validity on the primary metric only; the
     render-thread drift over AA_RT_MS is reported, rt_us/f labelled "noisy, not judged", never INVALID / ABORT); >= MIN_PAIRS clean pairs; endpoint the frame interval (1000 / fps of
     the perf lines), B - A per ABBA pair.
  5. IMAGE: the triple a1 (key 0), b (key 1), a2 (key 0), pose held: left-eye capture frames 0 and 1 (else the window shot).
     noise = max(MAD(a1, a2), MAD(frame 0, frame 1) of each capture); between = max(MAD(b, a1), MAD(b, a2)).
     IDENTICAL   between <= noise + IMG_ADD and no 8 x 8 tile of b vs a over max(TILE_K x its noise, noise + TILE_ADD).
     DIFFERS     between > max(IMG_NOGO_K x noise, noise + IMG_NOGO_ADD) or a tile hit in both comparisons.
     else UNCLEAR.
  GO        EXACT, protection 0, engaged, A/A ok, clean exit, image IDENTICAL, pair and quad contrasts agree in sign, and the
            frame interval B - A one-sided 95 % upper bound < GO_UP (0 ms).
  NO-GO     NOT EXACT; or the image DIFFERS; or the two-sided 95 % interval lies entirely above 0 (lo2 > 0: slower).
  KILL      bad exit (exit1 2026-12-09, changed after seeing data: exitrule.py): crash / dump / WER evidence, DCS killed at the
            exit, an exit hang, or dcs.log not closed with MergeWaterSample engaged at exit while the same-mission control arms
            close theirs; an open dcs.log alone is reported with its baseline. (Was: any dcs.log not closed.)
  rev2      (2026-12-09 evening, follows exitrule rev1; not changed after seeing a water exit): GO needs "clean exit", so an exit
            exitrule reads 'unresolved' (no evidence, but its absence is not shown: no rig "DCS closed normally" note, WER not
            readable, no run.json start time) caps a GO at NOT RESOLVED "exit not proven clean (reason)"; NO-GO / NOT RESOLVED /
            INVALID / NO DATA are left as they are (the note is printed).
  rev4      (2026-12-09 night, review 3; not changed after seeing a water exit): when the rig's only errors are "DCS crashed
            during the flight", "DCS exited during the mission load" or "not running at stop" (exitrule.split_rig_errors), or the
            mission line is missing / other, the exit is read (also when the read-out stopped before it); a KILL exit then
            stands: KILL over any outcome but KILL / NO-GO (the read-out's own verdict printed), no "aborted" NO DATA, no
            mission NO DATA (a crash before loadMission has no mission line). Other rig errors (VRAM gate, watchdog, ...) stay
            NO DATA.
  rev5      (2026-12-09 night, exitrule REVIEW 4; not changed after seeing a water exit): the rig's errors are split by
            exitrule.split_rig_errors(errs, dcs_logs) (+ "DCS is gone ..."; frozen / awake / VR start failed only with hard
            evidence). Before the lever (exitrule rev8 rule, crashed_before_lever; absent = 0): ONLY a KILL whose run.json
            error is "DCS exited during the mission load", with MergeWaterSample off in engine-ini-flown.ini and no
            live-writes.tsv line for the lever's ini, is NO DATA "crashed before the lever was switched" with the evidence
            printed; any other KILL stands. A read-out exception still collects the
            arm, so the rig error and the exit are not lost.
  NOT RESOLVED  anything else (UNCLEAR image, the bound not below 0 while the interval reaches below 0, drift, foreground).
  Also printed (no verdict): samples saved per parse in B, the logic wait per frame A vs B, ft p95 (application frame time), FG cadence.
  CAP GATE (cap1, 2026-12-09; capcheck.py): the start flies FG OFF (gen-water.ps1) so the frame interval can move; more than
            CAP_SHARE_MAX (50 %) of the A/A perf lines capped (module verdict capped, render thread under 90 % busy) -> INVALID
            "capped: frame interval cannot move" (the --early watchdog ABORTs with the same text): a capped start can only say
            NOT RESOLVED / NO-GO on this endpoint.
Exit 0 when the summary was written.
"""
import argparse, datetime as dt, glob, json, math, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
import readout_block4 as rb4  # noqa: E402
import capcheck as cc  # noqa: E402

SETTLE = 6.0
MIN_PAIRS = 6
AA_RT_MS, AA_FT_MS = 0.30, 0.50
MIN_FRUSTUM = 3                 # instrument lines per view (FrustumLogEvery 90 at ~45 fps: ~1 per 2 s, the start has hundreds)
GO_UP = 0.0                     # ms: the one-sided 95 % upper bound of B - A must be below this
NOGO_LO2 = 0.0                  # ms: two-sided interval entirely above this -> slower, NO-GO
IMG_ADD = 0.5                   # luma levels over the noise still IDENTICAL
IMG_NOGO_K, IMG_NOGO_ADD = 2.0, 2.0
TILE_K, TILE_ADD = 3.0, 3.0
SIGN_EPS = 0.05
MERGE_RVA = 0xcb6e0
EXCLUDED = [(0x973f0, 0x973f1), (0x199ef0, 0x19abd1), (0x1a3740, 0x1a3741), (0x1a3f50, 0x1a3f51), (0x1a4920, 0x1a4921), (0x1a77c0, 0x1a77c1)]
ITEM, ARM = 'water', 'water'
MISSION = 'fgday_afgh_f14bu_cold.miz'
RT_LABEL = 'render-thread cycles incl. barrier spin'

EXACT_RX = r'^(?P<w>exact)$'
AA_RX = r'^aa (?P<w>\d)$'
BLOCK_RX = r'^block \d+ (?P<w>on|off)$'
FRUSTUM_RX = re.compile(r'water frustum: f=(\d+) qpc=(-?\d+) v=(\d) main=(-?\d+) water=(-?\d+) sh=(\S+) share=(\d) inside=(\d) clr_deg=(\S+) '
                        r'clr_m=(\S+) side_deg=(\S+),(\S+),(\S+),(\S+) near_eq=(\d)')
WINDOW_RX = re.compile(r'water merge: mode=(\d) qpc=(-?\d+)\.\.(-?\d+) sec=(\S+) parses=(\d+) water=(\d+) dcs_merged=(\d+) engaged=(\d+) '
                       r'merge_ok=(\d+) merged=(\d+) samples_saved=(\d+) per_parse=(\S+) kept: no_main=(\d+) differ=(\d+) outside=(\d+) '
                       r'decode=(\d+) not_dry=(\d+) no_view=(\d+) fault=(\d+) clr_deg_min=(\S+)')
WKEYS = ['mode', 'q0', 'q1', 'sec', 'parses', 'water', 'dcs_merged', 'engaged', 'merge_ok', 'merged', 'saved', 'per_parse', 'no_main', 'differ',
         'outside', 'decode', 'not_dry', 'no_view', 'fault', 'clr']
HOOK_RX = re.compile(r'water merge: hook in at Visualizer\+0x([0-9a-fA-F]+)')
NOTINST_RX = re.compile(r'water merge: not installed: (.*)$')
LWAIT_RX = re.compile(r'logic wait: frames=(\d+) waited=(\d+) .*? per_frame_ms=(\S+)')
ETG_RX = re.compile(r'edterrainGraphics41[^\n]*\b(patched|hook in|detour)\b', re.I)
MISSION_RX = re.compile(r'Dispatcher \(Main\): loadMission (.+)$')
DCS_LOGS = os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs')
EXIT_GRACE_S = 180


def f3(v, p=3, sign=True):
    return rb2.f3(v, p, sign)


def t95(df):
    T = {1: 6.314, 2: 2.920, 3: 2.353, 4: 2.132, 5: 2.015, 6: 1.943, 7: 1.895, 8: 1.860, 9: 1.833, 10: 1.812, 11: 1.796, 12: 1.782, 13: 1.771,
         14: 1.761, 15: 1.753, 16: 1.746, 17: 1.740, 18: 1.734, 19: 1.729, 20: 1.725, 22: 1.717, 24: 1.711, 30: 1.697}
    return float('inf') if df < 1 else (T.get(df) or T[max(k for k in T if k <= df)])


def bounds(d):
    d = [x for x in d if x is not None]
    n = len(d)
    if n < 2:
        return None
    m, sd = statistics.fmean(d), statistics.stdev(d)
    h1 = t95(n - 1) * sd / math.sqrt(n)
    h2 = rb2.t975(n - 1) * sd / math.sqrt(n)        # review rev1 #18: exact to 30 df (was 2.042 for 11-29 df)
    return dict(mean=m, lo=m - h1, up=m + h1, lo2=m - h2, up2=m + h2, n=n, sd=sd)


def btxt(b):
    return (f'{b["mean"]:+.3f} ms, one-sided 95 % {b["lo"]:+.3f}..{b["up"]:+.3f}, two-sided {b["lo2"]:+.3f}..{b["up2"]:+.3f}, {b["n"]} pairs, pair sd {b["sd"]:.3f}'
            if b else 'fewer than 2 pairs')


def mean_or_none(v):
    v = [x for x in v if x is not None]
    return statistics.fmean(v) if v else None


# ---------------------------------------------------------------------------------------------------- engine lines
def frustum_lines(tl):
    out = []
    for t, l in tl:
        m = FRUSTUM_RX.search(l)
        if m:
            g = m.groups()
            out.append(dict(t=t, v=int(g[2]), inside=g[7] == '1', clr=float(g[8]), clr_m=float(g[9]), side=[float(x) for x in g[10:14]], near=g[14] == '1'))
    return out


def window_lines(tl):
    out = []
    for t, l in tl:
        m = WINDOW_RX.search(l)
        if m:
            x = dict(zip(WKEYS, m.groups()))
            x = {k: (float(v) if k in ('sec', 'per_parse', 'clr') else int(v)) for k, v in x.items()}
            x['t'] = t
            out.append(x)
    return out


def wsum(ws, s, e, key):
    return sum(x[key] for x in ws if s <= x['t'] <= e)


def exactness(tl, mk):
    """(state EXACT / NOT EXACT / INVALID, notes)."""
    notes = []
    fr = frustum_lines(tl)
    per = {v: [x for x in fr if x['v'] == v] for v in range(4)}
    for v in range(4):
        xs = per[v]
        if not xs:
            notes.append(f'view {v}: no instrument line'); continue
        sym = [(x['side'][0] + x['side'][1]) / 2 for x in xs]; asym = [(x['side'][0] - x['side'][1]) / 2 for x in xs]
        vsym = [(x['side'][2] + x['side'][3]) / 2 for x in xs]; vasym = [(x['side'][2] - x['side'][3]) / 2 for x in xs]
        sd = lambda a: statistics.stdev(a) if len(a) > 1 else 0.0  # noqa: E731
        notes.append(f'view {v}: {len(xs)} instrument lines, inside {sum(x["inside"] for x in xs)}, min clearance {min(x["clr"] for x in xs):.6f} deg '
                     f'({min(x["clr_m"] for x in xs):.4f} m), near plane shared {sum(x["near"] for x in xs)}/{len(xs)}; horizontal: FOV part {statistics.fmean(sym):.6f} deg, '
                     f'shift part {statistics.fmean(asym):+.6f} sd {sd(asym):.6f} deg; vertical: FOV part {statistics.fmean(vsym):.6f}, shift part {statistics.fmean(vasym):+.6f} sd {sd(vasym):.6f} deg'
                     + (' (the shift moves frame to frame: jitter)' if sd(asym) > 1e-6 or sd(vasym) > 1e-6 else ''))
    ws = window_lines(tl)
    ex = [(s, e) for _, _, s, e, _ in rb.block_windows(mk, EXACT_RX, 2.0)]
    obs = [x for x in ws if any(s <= x['t'] <= e for s, e in ex)]
    tot = {k: sum(x[k] for x in obs) for k in ('merge_ok', 'outside', 'decode', 'fault', 'differ', 'no_main', 'engaged')}
    notes.append(f'observe segment (mode 3): {len(obs)} window lines; ' + ', '.join(f'{k} {v}' for k, v in tot.items())
                 + (f'; min clearance of the walk\'s own cameras {min(x["clr"] for x in obs):.6f} deg' if obs else ''))
    ni = [l for _, l in tl if NOTINST_RX.search(l)]
    if ni:
        return 'INVALID', notes + [f'the hook was not installed: "{NOTINST_RX.search(ni[0]).group(1)[:160]}"']
    if any(not x['inside'] for x in fr) or tot['outside'] > 0:
        bad = sum(not x['inside'] for x in fr)
        return 'NOT EXACT', notes + [f'{bad} instrument line(s) with the water frustum not inside, outside {tot["outside"]} in the observe segment']
    if any(len(per[v]) < MIN_FRUSTUM for v in range(4)):
        return 'INVALID', notes + [f'fewer than {MIN_FRUSTUM} instrument lines for a view (the instrument did not run: never a verdict)']
    if not obs:
        return 'INVALID', notes + ['no "water merge:" window line in the observe segment']
    if tot['decode'] or tot['fault'] or tot['differ'] or tot['no_main']:
        return 'INVALID', notes + ['identity checks or decoding failed in the observe segment (differ / no_main / decode / fault): an instrument problem']
    if tot['merge_ok'] <= 0:
        return 'INVALID', notes + ['merge_ok 0 in the observe segment: nothing was decided']
    return 'EXACT', notes + ['every view\'s water frustum inside its main one (instrument and the walk\'s own cameras)']


def protection(tl):
    hooks = sorted({int(m.group(1), 16) for _, l in tl for m in [HOOK_RX.search(l)] if m})
    inside = [h for h in hooks if any(a <= h < b for a, b in EXCLUDED)]
    etg = [l for _, l in tl if 'water merge' in l and ETG_RX.search(l)]
    changes = len(inside) + len(etg)
    notes = [f'hook RVAs: {", ".join(hex(h) for h in hooks) or "none"}; inside the excluded ranges {len(inside)}; edterrainGraphics41 patches {len(etg)}; protection-path changes {changes}']
    if not hooks:
        return 'INVALID', notes + ['no "water merge: hook in at" line']
    if hooks != [MERGE_RVA] or changes:
        return 'INVALID', notes + ['the hook is not the reviewed one (Visualizer+0xcb6e0 only)']
    return 'OK', notes


# ---------------------------------------------------------------------------------------------------- per block
def block_stats(arm, tl, ev, ws, s, e, mark, writes=()):
    """audit1: the engagement counters (merged, saved, parses, outside) are summed over [s, rb.state_end] only (the next
    block's key is written, and may act, just before its mark); the endpoints over the whole window [s, e]."""
    se = rb.state_end(s, e, writes)
    p = rb2.perf_in(tl, s, e)
    rt, fr = rb2.rt_in(tl, s, e)
    ft = statistics.fmean(1000.0 / x['fps'] for x in p if x['fps'] > 0) if any(x['fps'] > 0 for x in p) else None
    lw = [float(m.group(3)) for t, l in tl if s <= t <= e for m in [LWAIT_RX.search(l)] if m]
    return dict(ft=ft, fps=(statistics.fmean(x['fps'] for x in p) if p else None), rt=rt, frames=fr, p95=(statistics.fmean(x['p95'] for x in p) if p else None),
                cad=(rb.subs_per_app(ev, [(s, e)]) if ev else None), dirty=rb2.dirty(tl, s, e, arm, mark), s=s, e=e, mark=mark, n=len(p),
                merged=wsum(ws, s, se, 'merged'), saved=wsum(ws, s, se, 'saved'), parses=wsum(ws, s, se, 'parses'), outside=wsum(ws, s, se, 'outside'),
                lwait=(statistics.fmean(lw) if lw else None))


def cause(why):
    return re.sub(r'\d+', 'N', why.split(' at ')[0].split('(')[0]).strip()[:40]


def segment(arm, tl, ev, ws):
    mk = rb.marks(arm)
    win = [(w, s, e, m) for _, w, s, e, m in rb.block_windows(mk, BLOCK_RX, SETTLE)]
    wr = rb.live_writes(arm)
    blocks = [(w, block_stats(arm, tl, ev, ws, s, e, m, wr)) for w, s, e, m in win]
    pairs_all = [(a[1], b[1]) for a, b in rb2.ab_pairs(blocks, 'off', 'on')]
    quads = []
    for i in range(0, len(blocks) - 3, 4):
        q = blocks[i:i + 4]
        A = [x[1] for x in q if x[0] == 'off']; B = [x[1] for x in q if x[0] == 'on']
        if len(A) == 2 and len(B) == 2 and not any(x['dirty'] for x in A + B):
            quads.append((A, B))
    clean = [(a, b) for a, b in pairs_all if not a['dirty'] and not b['dirty']]
    drop = {'off': {}, 'on': {}}
    for w, x in blocks:
        for why in x['dirty']:
            drop[w][cause(why)] = drop[w].get(cause(why), 0) + 1
    skew = [k for k in set(drop['off']) | set(drop['on']) if abs(drop['off'].get(k, 0) - drop['on'].get(k, 0)) >= 2]
    d = [b['ft'] - a['ft'] for a, b in clean if a['ft'] is not None and b['ft'] is not None]
    qd = []
    for A, B in quads:
        a = [x['ft'] for x in A if x['ft'] is not None]; b = [x['ft'] for x in B if x['ft'] is not None]
        if len(a) == 2 and len(b) == 2:
            qd.append(statistics.fmean(b) - statistics.fmean(a))
    bf = bounds(d)
    qfm = mean_or_none(qd)
    agree = qfm is None or bf is None or (bf['mean'] > 0) == (qfm > 0) or abs(bf['mean']) < SIGN_EPS or abs(qfm) < SIGN_EPS
    br = bounds([b['rt'] - a['rt'] for a, b in clean if a['rt'] is not None and b['rt'] is not None])
    return dict(win=win, blocks=blocks, clean=clean, pairs_all=pairs_all, quads=quads, drop=drop, skew=skew, bf=bf, br=br, qfm=qfm, agree=agree,
                A=[a for a, _ in clean], B=[b for _, b in clean])


def engagement(g):
    probs, rows = [], ['| block | state | merged | samples saved | parses | outside |', '|---|---|---|---|---|---|']
    for i, (w, x) in enumerate(g['blocks'], 1):
        rows.append(f'| block {i} | {w} | {x["merged"]} | {x["saved"]} | {x["parses"]} | {x["outside"]} |')
        if w == 'on' and x['merged'] <= 0:
            probs.append(f'block {i} on: nothing merged (the key did not switch on, or the hook was inert)')
        if w == 'off' and x['merged'] > 0:
            probs.append(f'block {i} off: {x["merged"]} merged in an A block (the key did not switch off)')
    return probs, rows


# ---------------------------------------------------------------------------------------------------- image
def triple(arm):
    """{name: dict(g0, g1, size, src)} for a1 / b / a2 (capture tap\\cap*_water_img_<n>, else the shot water_img_<n>.png)."""
    out = {}
    for n in ('a1', 'b', 'a2'):
        fr, src = [], ''
        for d in sorted(glob.glob(os.path.join(arm, 'tap', f'cap*_water_img_{n}'))):
            fr = rb4.capture_frames(d)
            if fr:
                src = 'capture'; break
        if not fr:
            p = os.path.join(arm, f'water_img_{n}.png')
            img = rb4.png_luma(p) if os.path.exists(p) else None
            fr, src = ([img], 'shot') if img else ([], '')
        if fr:
            out[n] = dict(g0=rb4.sample(fr[0]), g1=(rb4.sample(fr[1]) if len(fr) > 1 and fr[1][:2] == fr[0][:2] else None), size=fr[0][:2], src=src)
    return out


def image_state(arm):
    """(IDENTICAL / DIFFERS / UNCLEAR / NO DATA, notes)."""
    im = triple(arm)
    if set(im) != {'a1', 'b', 'a2'}:
        return 'NO DATA', [f'image triple incomplete: {sorted(im)}']
    if len({x['src'] for x in im.values()}) > 1 or len({x['size'] for x in im.values()}) > 1:
        return 'NO DATA', ['image sources or sizes differ within the triple']
    noise_l, tn = [], rb4.ZERO
    m, t = rb4.diff(im['a1']['g0'], im['a2']['g0']); noise_l.append(m); tn = rb4.tmax(tn, t)
    for x in im.values():
        if x['g1'] is not None:
            m, t = rb4.diff(x['g0'], x['g1']); noise_l.append(m); tn = rb4.tmax(tn, t)
    noise = max(noise_l)
    betw, hits = [], 0
    for a in ('a1', 'a2'):
        m, t = rb4.diff(im['b']['g0'], im[a]['g0']); betw.append(m)
        hot = [t[i][j] for i in range(rb4.GRID) for j in range(rb4.GRID) if t[i][j] > max(TILE_K * tn[i][j], tn[i][j] + TILE_ADD)]
        hits += bool(hot)
    between = max(betw)
    notes = [f'image triple ({im["b"]["src"]}): noise {noise:.2f} luma levels (a1 vs a2 and frame 0 vs 1), between b and a1 / a2 {betw[0]:.2f} / {betw[1]:.2f}, tile hits {hits}/2']
    if between > max(IMG_NOGO_K * noise, noise + IMG_NOGO_ADD) or hits == 2:
        return 'DIFFERS', notes
    if between <= noise + IMG_ADD and hits == 0:
        return 'IDENTICAL', notes
    return 'UNCLEAR', notes


# ---------------------------------------------------------------------------------------------------- exit, mission
def exit_notes(c, arm):
    """exit1 (2026-12-09): -> (kill reasons, report notes) of the shared exit rule (exitrule.judge, key [Water]
    MergeWaterSample off 0). The old body (any unclosed dcs.log = bad) is kept below as exit_notes_old for the record."""
    import exitrule as er
    # exitrule rev3: the lever spec (engine ini; absent = 0, the module default: perf/f9-water-merge config_load.inc)
    j = er.judge(arm, c.rig, c.a.dcs_logs, run=c.a.run, off={'Water.MergeWaterSample': dict(off='0', on='1', ini='engine', absent='0')})
    if j['verdict'] == 'kill' and j.get('before', (False,))[0]:     # rev5: the crash came before the lever was switched on
        c.exit_before = j['before'][1]
        return [], j['notes'], []
    return j['kill'], j['notes'], (j.get('unresolved') or ['exitrule: unresolved']) if j['verdict'] == 'unresolved' else []


def exit_notes_old(c, arm):
    ls = [l for l in rb.lines(os.path.join(arm, 'dcs.log')) if l.strip()]
    rj = rb.run_json(arm)
    st = rj.get('started'); start = rb.naive(st) if st else None
    mk = rb.marks(arm)
    end = mk[-1][0] if mk else None
    bad = []
    if not ls:
        bad.append('no dcs.log')
    elif '=== Log closed' not in ls[-1]:
        bad.append(f'dcs.log does not end with "=== Log closed." (last: {ls[-1].strip()[:120]})')
    crash = []
    for d in (arm, c.a.dcs_logs):
        if not d:
            continue
        for pat in ('dcs*.crash', '*.dmp'):
            for p in glob.glob(os.path.join(d, pat)):
                mt = dt.datetime.fromtimestamp(os.path.getmtime(p))
                if d == arm or (start and end and start <= mt <= end + dt.timedelta(seconds=EXIT_GRACE_S)):
                    crash.append(os.path.basename(p))
    if crash:
        bad.append('crash file(s): ' + ', '.join(sorted(set(crash))[:3]))
    steps = os.path.join(c.rig, 'steps.log'); name = os.path.basename(arm)
    if any(f' {name} ' in l and 'did not close in 90 s: killed' in l for l in rb.lines(steps)) or rj.get('exitKilled') is True:
        bad.append('the rig had to kill DCS at the exit')
    return bad


def mission_check(arm, mis):
    p = os.path.join(arm, 'dcs.log')
    flown = next((m.group(1).strip() for l in rb.lines(p) for m in [MISSION_RX.search(l)] if m), '') if os.path.exists(p) else ''
    if not flown:
        return f'{os.path.basename(arm)}: no "loadMission" line in dcs.log'
    if os.path.basename(flown.replace('\\', '/')).lower() != mis.lower():
        return f'{os.path.basename(arm)} flew {os.path.basename(flown)}, not {mis}'
    return ''


# ---------------------------------------------------------------------------------------------------- the item
def read_item(c):
    """-> (status, exactness state, notes, arms)."""
    arms = c.newest(ITEM, ARM)
    if not arms:
        return 'NO DATA', 'NO DATA', ['no arm folder (rig\\water_water_<MMdd-HHmm>_<on|off>)'], []
    arm = arms[0]
    notes = []
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    mk = rb.marks(arm)
    if not any(lab == 'exact' for _, lab in mk) or not any(re.match(BLOCK_RX, lab) for _, lab in mk):
        return 'NO DATA', 'NO DATA', ['no "exact" / "block k on|off" marks in marks.tsv'], arms
    # ---- 1. exactness, first
    xs, xn = exactness(tl, mk)
    notes += ['EXACTNESS: ' + xs] + xn
    if xs == 'NOT EXACT':
        return 'NO-GO', xs, notes + ['the water frustum is not always inside the main one: mode 1 cannot be exact on this scene (evidence from the instrument and the walk\'s own cameras); the fallback is mode 2 (dry views), its own item'], arms
    if xs != 'EXACT':
        return 'INVALID', xs, notes, arms
    # ---- 2. protection
    ps, pn = protection(tl)
    notes += pn
    if ps != 'OK':
        return 'INVALID', xs, notes, arms
    # ---- A/A
    ev = rb.present_events(arm)
    ws = window_lines(tl)
    aa = [(w, block_stats(arm, tl, ev, ws, s, e, m)) for _, w, s, e, m in rb.block_windows(mk, AA_RX, SETTLE)]
    if len(aa) < 2:
        return 'NO DATA', xs, notes + ['no "aa 1" / "aa 2" marks'], arms
    a1, a2 = aa[0][1], aa[1][1]
    if a1['dirty'] or a2['dirty'] or a1['ft'] is None or a2['ft'] is None:
        return 'INVALID', xs, notes + ['A/A preamble unusable: ' + '; '.join(a1['dirty'] + a2['dirty'] or ['no perf lines'])], arms
    # review rev1 #19: a missing render-thread value is missing, not 0.0 (here rt is secondary only: it never gates validity,
    # the frame interval is the primary; said as "not measured" instead of a fake +0.000)
    d_ft = a2['ft'] - a1['ft']; d_rt = (a2['rt'] - a1['rt']) if a1['rt'] is not None and a2['rt'] is not None else None
    notes.append(f'A/A (key 0): frame interval {a1["ft"]:.3f} vs {a2["ft"]:.3f} ms ({d_ft:+.3f}), render thread '
                 f'({f"{d_rt:+.3f}" if d_rt is not None else "not measured: no rt_us/f line in an A/A window"}); limits {AA_FT_MS} / {AA_RT_MS}')
    if abs(d_ft) > AA_FT_MS:
        return 'INVALID', xs, notes + [f'the A/A windows differ on the frame interval ({d_ft:+.3f} ms > {AA_FT_MS})'], arms
    if d_rt is not None and abs(d_rt) > AA_RT_MS:
        notes.append(f'{RT_LABEL} (secondary) NOISY, not judged: A/A drift {d_rt:+.3f} ms > {AA_RT_MS} (aa1: validity on the frame interval only)')
    cap_p, cap_i = cc.cap_check(arm, tl, AA_RX, SETTLE)
    notes.append(cap_i)
    if cap_p:
        return 'INVALID', xs, notes + [cap_p], arms
    # ---- 3. engagement
    g = segment(arm, tl, ev, ws)
    probs, rows = engagement(g)
    notes += rows
    if probs:
        return 'INVALID', xs, notes + ['the lever was inert or switched wrongly (never a NO-GO): ' + '; '.join(probs[:8])], arms
    bad_exit, exit_rep, exit_unres = exit_notes(c, arm)
    c.exit_kill = bool(bad_exit)                # rev4: main() reads it (crash errors, mission override)
    notes += exit_rep
    if bad_exit:
        return 'KILL', xs, notes + ['exit evidence (exit1 rule): ' + '; '.join(bad_exit)], arms
    if exit_unres:
        notes.append(f'exit not proven clean ({"; ".join(exit_unres)}): a GO is capped at NOT RESOLVED (rev2)')
    # ---- 4. timing
    bf = g['bf']
    notes.append(f'{len(g["clean"])} clean pairs of {len(g["pairs_all"])}; dropped per cause: off {g["drop"]["off"] or "none"}, on {g["drop"]["on"] or "none"}')
    notes.append('B - A frame interval: ' + btxt(bf))
    notes.append(f'B - A {RT_LABEL} (secondary): ' + btxt(g['br']))
    notes.append('quad contrast (drift-free): ' + (f'{g["qfm"]:+.3f} ms ({len(g["quads"])} quads)' if g['qfm'] is not None else 'n/a'))
    A, B = g['A'], g['B']
    sp = [x['saved'] / x['parses'] for x in B if x['parses']]
    notes.append(f'samples saved per parse in B {f3(mean_or_none(sp), 2, False)} (4 views x 4 levels of walks each); logic wait per frame A {f3(mean_or_none(x["lwait"] for x in A), 3, False)} ms, '
                 f'B {f3(mean_or_none(x["lwait"] for x in B), 3, False)} ms; GPU p95 A {f3(mean_or_none(x["p95"] for x in A), 2, False)} B {f3(mean_or_none(x["p95"] for x in B), 2, False)} ms')
    ca = [x['cad'] for x in A if x['cad']]; cb = [x['cad'] for x in B if x['cad']]
    if ca and cb:
        notes.append(f'FG cadence (subs per app frame) B / A {statistics.fmean(cb) / statistics.fmean(ca):.3f}')
    # ---- 5. image
    ist, inote = image_state(arm)
    notes += [f'IMAGE: {ist}'] + inote
    if ist == 'DIFFERS':
        return 'NO-GO', xs, notes + ['the picture with the merge differs from the stock one beyond the noise'], arms
    if len(g['clean']) < MIN_PAIRS or not bf:
        return 'NO DATA', xs, notes + [f'{len(g["clean"])} clean pairs: under the minimum {MIN_PAIRS}'], arms
    fga, fgb = rb.foreground(arm, [(x['s'], x['e']) for x in A]), rb.foreground(arm, [(x['s'], x['e']) for x in B])
    conf = rb.fg_confound(fga, fgb)
    if conf:
        return 'NOT RESOLVED', xs, notes + [f'A and B blocks not comparable (foreground differs: {conf})'], arms
    if g['skew']:
        return 'NOT RESOLVED', xs, notes + [f'drops of "{", ".join(g["skew"])}" differ by 2 or more between the states'], arms
    if not g['agree']:
        return 'NOT RESOLVED', xs, notes + ['the pair and quad contrasts disagree in sign: drift, no verdict'], arms
    if bf['lo2'] > NOGO_LO2:
        return 'NO-GO', xs, notes + [f'the two-sided 95 % interval {bf["lo2"]:+.3f}..{bf["up2"]:+.3f} ms lies entirely above {NOGO_LO2}: the merge makes the frame slower'], arms
    if bf['up'] < GO_UP and ist == 'IDENTICAL' and exit_unres:
        return 'NOT RESOLVED', xs, notes + [f'exit not proven clean ({"; ".join(exit_unres)}): the timing and image clear GO (upper bound {bf["up"]:+.3f} < {GO_UP} ms, '
                                            'image identical) but GO needs a clean exit (rev2; exitrule rev1: the "DCS closed normally" note of the rig, '
                                            'a readable WER log and the start time)'], arms
    if bf['up'] < GO_UP and ist == 'IDENTICAL':
        return 'GO', xs, notes + [f'exact, protection untouched, engaged in every B block, image identical, upper bound {bf["up"]:+.3f} < {GO_UP} ms'], arms
    why = []
    if not bf['up'] < GO_UP:
        why.append(f'the one-sided upper bound {bf["up"]:+.3f} is not below {GO_UP} ms')
    if ist != 'IDENTICAL':
        why.append(f'image {ist}')
    return 'NOT RESOLVED', xs, notes + ['; '.join(why)], arms


def early_check(argv):
    """--early (r9c): OK / ABORT from the start so far (early.py; the watchdog runs after the A/A and the first ABBA).
      common      FLY reached, measurement marks, perf lines fresh, fps median >= 16 since the first mark.
      exactness   once the "exact" segment closed: the final read's state; INVALID (no instrument lines, no observe window
                  line, "not installed", differ / no_main / decode / fault, merge_ok 0) aborts. NOT EXACT does not abort: it
                  is the item's answer (NO-GO), not a broken start.
      protection  the hook line names Visualizer+0xcb6e0 only, no edterrainGraphics41 patch (else INVALID: abort).
      A/A         both A/A windows closed: frame interval within AA_FT_MS (aa1 2026-12-09: render-thread drift reported, no abort).
      engagement  every closed B block merged > 0, every closed A block merged = 0.
      cap (cap1)  more than 50 % of the A/A perf lines capped (capcheck.cap_check) -> ABORT "capped: frame interval cannot move"."""
    import early
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    cap_p, cap_i = cc.cap_check(a.arm, tl, AA_RX, SETTLE)
    info.append(cap_i)
    if cap_p:
        probs.append(cap_p)
    mk = rb.marks(a.arm)
    if any(lab == 'exact' for _, lab in mk[:-1]):     # the exact segment is closed by a later mark
        xs, xn = exactness(tl, mk)
        info.append(f'exactness {xs}')
        if xs == 'INVALID':
            probs.append('exactness INVALID: ' + xn[-1])
    ps, pn = protection(tl)
    if ps != 'OK':
        probs.append('protection: ' + pn[-1])
    ev = rb.present_events(a.arm)
    ws = window_lines(tl)
    aa = [(w, block_stats(a.arm, tl, ev, ws, s, e, m)) for w, s, e, m in early.blocks_so_far(a.arm, AA_RX, SETTLE)]
    if len(aa) >= 2 and aa[0][1]['ft'] is not None and aa[1][1]['ft'] is not None:
        a1, a2 = aa[0][1], aa[1][1]
        d_ft = a2['ft'] - a1['ft']; d_rt = (a2['rt'] - a1['rt']) if a1['rt'] is not None and a2['rt'] is not None else None
        if abs(d_ft) > AA_FT_MS:
            probs.append(f'the A/A frame interval differs ({d_ft:+.3f} ms, limit {AA_FT_MS}): the start drifted')
        elif d_rt is not None and abs(d_rt) > AA_RT_MS:
            info.append(f'render-thread A/A drift {d_rt:+.3f} ms > {AA_RT_MS}: secondary noisy, not judged (no abort)')
    wr = rb.live_writes(a.arm)
    bl = [(w, block_stats(a.arm, tl, ev, ws, s, e, m, wr)) for w, s, e, m in early.blocks_so_far(a.arm, BLOCK_RX, SETTLE)]
    if bl:
        p, _ = engagement(dict(blocks=bl))
        if p:
            probs.append('engagement: ' + '; '.join(p[:3]))
        else:
            info.append(f'{len(bl)} block(s) closed, merged in every B, none in A')
    return early.finish(probs, info)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl')
    ap.add_argument('--plan', default=os.path.join(HERE, 'planWATER.json'))
    ap.add_argument('--substitute', default='')
    ap.add_argument('--dcs-logs', default=DCS_LOGS)
    ap.add_argument('--out', default='')
    a = ap.parse_args(argv)
    a.out = a.out or os.path.join(a.run, 'readout-water.md')
    plan = json.load(open(a.plan, encoding='utf-8-sig')) if os.path.exists(a.plan) else {}
    it = next((x for x in plan.get('blocks', {}).get('water', {}).get('items', []) if x.get('name') == ITEM), {})
    c = rb2.Ctx2(a)
    c.exit_kill = None
    c.exit_before = None
    try:
        st, xs, notes, arms = read_item(c)
    except Exception as e:      # a read-out that breaks on odd data says so
        st, xs, notes = 'ERROR', 'ERROR', [f'{type(e).__name__}: {e}']
        try:                    # rev5: still the arm, so the rig error / exit are not lost
            arms = c.newest(ITEM, ARM)
        except Exception:
            arms = []
    errs = rb.arm_errors(sorted(set(arms)))
    # rev4 (review 3 item 1): crash / not-running rig errors and a mission-line problem pass to the exit verdict (a KILL stands)
    # rev5: the same split with hard evidence for frozen / awake / VR start errors; a crash before the lever was switched on
    # (c.exit_before) reads NO DATA "crashed before the lever was switched"
    import exitrule as er
    block, passed = er.split_rig_errors(errs, c.a.dcs_logs)
    mis_why = [w for w in (mission_check(x, MISSION) for x in sorted(set(arms))) if w]
    kill = False
    if arms and not block and (passed or mis_why or st == 'ERROR'):
        if c.exit_kill is None and not c.exit_before:     # the read-out stopped before the exit: read it now
            try:
                bad, rep, _ = exit_notes(c, arms[0])
                c.exit_kill = bool(bad)
                if bad or c.exit_before:     # rev6: the exit evidence is printed with a crash before the lever too (as lrp / refly)
                    notes += rep + (['exit evidence (exit1 rule): ' + '; '.join(bad)] if bad else [])
            except Exception as e:  # the exit rule failing is no KILL
                notes.append(f'exit rule failed ({type(e).__name__}: {e}): the rig\'s errors keep their NO DATA')
                c.exit_kill = False
        kill = bool(c.exit_kill)
    before = bool(c.exit_before) and not block and not kill
    if kill and not (st.startswith('KILL') or st.startswith('NO-GO')):
        notes.append(f'bad exit: a crash, a kill or a hang at the exit is a KILL (rev4: read through the rig\'s crash error / the mission line); '
                     f'the read-out alone said {st}')
        st = 'KILL'
    through = (kill or before) and bool(passed)
    for arm, e in (passed + block if through else errs):
        notes.insert(0, f'arm {os.path.basename(arm)}: the rig reports "{e[:260]}": read through to its exit (rev4/rev5: a crash is judged, not NO DATA)'
                     if through else f'arm {os.path.basename(arm)} aborted by the rig: {e[:200]}')
    if not through:
        st = rb.aborted_status(st, errs, notes)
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
    label = 'F9 water sample merge, mode 1 vs 0 (exactness first, then frame interval and image)'
    rows = [f'| water | {label} | **{st}** | {len(set(arms))} |', f'| water-exact | the water frustum inside the main one (instrument + observe) | **{xs}** | {len(set(arms))} |']
    body = [f'### water: {label} -> {st}\n', f'Arm folders: {", ".join(os.path.basename(x) for x in sorted(set(arms))) or "none"}\n']
    body += [('- ' + n) if not n.startswith('|') else n for n in notes]
    md = [f'# Read-out water: {os.path.basename(os.path.normpath(a.run))}', '', f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_water.py'
          + (f' (plan: {it.get("blocks")} blocks x {it.get("blockSec")} s, {it.get("minutes")} min flight)' if it else '') + '.', '',
          '| item | what | verdict | arms |', '|---|---|---|---|'] + rows + ['', '## Items', ''] + body
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    print('\n'.join(rows))
    print('wrote', a.out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
