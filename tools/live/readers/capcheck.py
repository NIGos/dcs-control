"""Frame-rate cap check (cap1, 2026-12-09), shared by every reader whose endpoint is the FRAME INTERVAL. Read only; standard
library; readout_block1.py (rb) helpers. A new module (early.py untouched: the running watchdogs of parts C / D import it).

WHY. The lrp start 20261209-1159 flew the pilot FG regime (adaptive cadence): every perf line said "verdict=capped 30.0 fps =
90/3", render thread ~65 % busy, GPU ~67 %. Under such a cap the frame interval is the cadence (33.3 ms), it cannot fall, and a
GO that needs "frame interval B - A <= -x ms" is unreachable by construction (only NOT RESOLVED / NO-GO can come out). Same
trap as k2trees (moved to render-thread cycles). Under adaptive FG the application is paced at refresh / N whenever it is
faster than refresh / 3, so ANY FG-on start is capped unless DCS runs below 30 fps.

A perf line counts as CAPPED when the module's own verdict says so (perf_mon.h: "verdict=capped[ F fps = H/N] (g s GPU, c CPU,
k capped, m mixed of n)"): the per-second counts give k >= n / 2 (the headline word when the counts are missing) AND the render
thread is below CAP_RT_BUSY_MAX % busy. The busy filter removes the detector's false positive of a render-bound start that
happens to run near refresh / N (submit 1038, FG off: "capped 45.0 fps = 90/2" with the render thread 97 % busy = CPU-bound at
~45 fps, the interval free to move).

cap_check(arm, tl): the share of capped lines in the closed A/A windows ("aa k" marks, settle dropped); before the A/A closes:
all lines since the first measurement mark. More than CAP_SHARE_MAX (50 %) of at least MIN_LINES lines -> the problem text
CAP_WHY + detail (the watchdog ABORTs on it, the final read is INVALID). Lines without a verdict (old logs, synthetic tests) are
not counted; none counted -> no decision (None).

Headroom metrics that DO move under a cap (REPORT in an FG regime): block_headroom() per window: render-thread busy %, DCS GPU
use %, DCS GPU busy ms per frame (= DCS GPU use x frame interval: the GPU time DCS's work takes per app frame; there is no DCS GPU
frame-time line: the perf "ft p50/p95" is the APPLICATION frame time, capped, and OFXR's nvidia_gpu_total is the FG synthesis
span), ft p95 (missed slots), the capped share, and the OFXR adaptive-cadence share of 1X / 2X / 3X seconds (op=adaptive_throughput
result=6, rb.cadence_seconds) when the cadence is adaptive.

2026-12-22, for the readers that judge a lever by on / off blocks: at_cap() finds a scene at the headset's full refresh rate, which the
module's own verdict does not call capped while the render thread is busy (1215: 90 fps at 90 Hz, 94 % busy, 0 % capped), and lost_frames()
the 2 s windows in which the lever loses frames (1215: 4 % off, 23 % on, with the loop's mean unchanged).
"""
import datetime as dt, math, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402

CAP_SHARE_MAX = 0.50        # more than this share of A/A perf lines capped -> the frame interval cannot move
CAP_RT_BUSY_MAX = 90        # %: a line with the render thread at or above this is render-bound, not capped (submit 1038)
MIN_LINES = 8               # perf lines with a verdict needed before the check decides (16 s at the 2 s perf interval)
CAP_WHY = 'capped: frame interval cannot move'
AA_RX = r'^aa (?P<w>\d)$'

PERF_RX = re.compile(r'perf: fps=([\d.]+) ft p50/p95=([\d.]+)/([\d.]+) ms')
VERDICT_RX = re.compile(r'verdict=(\w+)(?: ([\d.]+) fps = (\d+)/(\d+))?(?: \((\d+) s GPU, (\d+) CPU, (\d+) capped, (\d+) mixed of (\d+)\))?')
BUSY_RX = re.compile(r'render-thread busy=(\d+)%')
UTIL_RX = re.compile(r'gpu util=(\d+)% \(dcs (\d+)%\)')
HZ_RX = re.compile(r'perf: headset at ([\d.]+) Hz')
AT_REFRESH = 0.98           # a median fps at or above this share of the refresh rate is the headset's frame cap
DIP = 0.98                  # a window under this share of its block's median fps lost frames
LOST_POINTS, LOST_P = 5.0, 0.05   # clearly more: this many points more windows with the lever on, and no chance find (Fisher, one-sided)


def perf_lines(tl, s=None, e=None):
    """[dict(t, fps, ft, p50, p95, verdict, capped (True / False / None = no verdict), cap ('30.0 fps = 90/3' or ''), busy, gpu,
    dcs)] of the "perf:" lines in [s, e]."""
    out = []
    for t, l in tl:
        m = PERF_RX.search(l)
        if not m or (s is not None and t < s) or (e is not None and t > e):
            continue
        fps = float(m.group(1))
        v = VERDICT_RX.search(l); b = BUSY_RX.search(l); u = UTIL_RX.search(l)
        busy = int(b.group(1)) if b else None
        capped, cap, word = None, '', None
        if v:
            word = v.group(1)
            if v.group(9) is not None and int(v.group(9)) > 0:
                capped = int(v.group(7)) * 2 >= int(v.group(9))
            else:
                capped = word == 'capped'
            if capped and busy is not None and busy >= CAP_RT_BUSY_MAX:
                capped = False
            if v.group(2):
                cap = f'{float(v.group(2)):.1f} fps = {v.group(3)}/{v.group(4)}'
        out.append(dict(t=t, fps=fps, ft=(1000.0 / fps if fps > 0 else None), p50=float(m.group(2)), p95=float(m.group(3)), verdict=word,
                        capped=capped, cap=cap, busy=busy, gpu=(int(u.group(1)) if u else None), dcs=(int(u.group(2)) if u else None)))
    return out


def cap_share(lines):
    """(share of capped lines among those with a verdict or None, lines with a verdict, the most frequent cap text)."""
    k = [x for x in lines if x['capped'] is not None]
    if not k:
        return None, 0, ''
    caps = [x['cap'] for x in k if x['capped'] and x['cap']]
    top = max(set(caps), key=caps.count) if caps else ''
    return sum(1 for x in k if x['capped']) / len(k), len(k), top


def at_cap(tl, spans):
    """The text when these windows (the blocks without the lever) sit at a frame cap, else ''."""
    p = spans_lines(tl, spans)
    if not p:
        return ''
    fps = statistics.median(x['fps'] for x in p)
    hz = [float(m.group(1)) for _, l in tl for m in [HZ_RX.search(l)] if m][-1:]
    if not hz:      # not measured at launch: the rates the module's own cap lines name
        hz = [float(m.group(3)) for _, l in tl for m in [VERDICT_RX.search(l)] if m and m.group(3)]
    share, _, top = cap_share(p)
    for h in sorted(set(hz)):
        if AT_REFRESH * h <= fps <= h / AT_REFRESH:
            return 'scene capped: %.1f fps at %.0f Hz' % (fps, h)
    return 'scene capped: %s' % (top or '%.1f fps' % fps) if share is not None and share > CAP_SHARE_MAX else ''


def lost_frames(tl, blocks):
    """blocks [(on, start, end)] -> dict(on, off: share of the windows more than 2 % under their own block's median fps, or None;
    n_on, n_off; p; clear: the lever loses clearly more frames than DCS alone; text)."""
    n, k = {True: 0, False: 0}, {True: 0, False: 0}
    for on, s, e in blocks:
        v = [x['fps'] for x in perf_lines(tl, s, e)]
        if v:
            md = statistics.median(v)
            n[on] += len(v)
            k[on] += sum(x < DIP * md for x in v)
    r = dict(n_on=n[True], n_off=n[False], on=k[True] / n[True] if n[True] else None, off=k[False] / n[False] if n[False] else None, p=None, clear=False, text='n/a')
    if n[True] and n[False]:
        a, m, t = k[True], k[True] + k[False], n[True] + n[False]
        r['p'] = sum(math.comb(n[True], i) * math.comb(n[False], m - i) for i in range(a, min(m, n[True]) + 1) if m - i <= n[False]) / math.comb(t, m)
        r['clear'] = 100 * (r['on'] - r['off']) >= LOST_POINTS and r['p'] < LOST_P
        r['text'] = '%.0f %% on, %.0f %% off' % (100 * r['on'], 100 * r['off'])
    return r


def spans_lines(tl, spans):
    out = []
    for s, e in spans:
        out += perf_lines(tl, s, e)
    return out


def aa_spans(arm, rx=AA_RX, settle=6.0, min_sec=15.0):
    """[(start, end)] of the closed A/A windows (settle dropped; a window cut shorter than min_sec is left out)."""
    return [(s, e) for _, _, s, e, _ in rb.block_windows(rb.marks(arm), rx, settle) if (e - s).total_seconds() >= min_sec]


def first_mark(arm, rx=r'^(aa|block|win|cell|wblock|exact|smoke) '):
    mk = [(t, lab) for t, lab in rb.marks(arm) if lab != 'early-now']
    m = [t for t, lab in mk if re.match(rx, lab + ' ')]
    return m[0] if m else None


def cap_check(arm, tl, aa_rx=AA_RX, settle=6.0, max_share=CAP_SHARE_MAX, min_lines=MIN_LINES):
    """-> (problem text or None, info text). The A/A windows when at least one closed, else every line since the first mark."""
    sp = aa_spans(arm, aa_rx, settle)
    if sp:
        ls, where = spans_lines(tl, sp), f'{len(sp)} A/A window(s)'
    else:
        t0 = first_mark(arm)
        ls, where = (perf_lines(tl, t0, None) if t0 else []), 'the lines since the first mark'
    share, n, top = cap_share(ls)
    if share is None or n < min_lines:
        return None, f'cap check: {n} perf line(s) with a verdict in {where} (< {min_lines}): not decided'
    info = f'cap check: {100 * share:.0f} % of {n} perf lines capped in {where}' + (f' ({top})' if top else '') + f'; limit {100 * max_share:.0f} %'
    if share > max_share:
        return (f'{CAP_WHY} ({100 * share:.0f} % of {n} perf lines in {where} say capped{" " + top if top else ""}, render thread under '
                f'{CAP_RT_BUSY_MAX} % busy: the app is paced at refresh / N, a frame-interval endpoint can only return NOT RESOLVED / NO-GO; '
                f'fly an uncapped regime)'), info
    return None, info


def cadence_share(arm, spans, secs=None):
    """{'1X', '2X', '3X': share of the OFXR adaptive-cadence frames in the spans, 'n': seconds} or None (no result=6 records)."""
    secs = rb.cadence_seconds(arm) if secs is None else secs
    tot = [0, 0, 0]; n = 0
    for t, fr in secs:
        if any(s <= t <= e for s, e in spans):
            n += 1
            for i in range(3):
                tot[i] += fr[i]
    sm = sum(tot)
    if not sm:
        return None
    return {'1X': tot[0] / sm, '2X': tot[1] / sm, '3X': tot[2] / sm, 'n': n}


def block_headroom(tl, s, e):
    """Headroom metrics of one window (they move under a cap): mean render-thread busy %, DCS GPU use %, DCS GPU busy ms per app
    frame (dcs % x frame interval), ft p95, capped share. None where the lines lack the field."""
    p = perf_lines(tl, s, e)
    def mean(v):
        v = [x for x in v if x is not None]
        return statistics.fmean(v) if v else None
    share, _, _ = cap_share(p)
    return dict(busy=mean(x['busy'] for x in p), dcs=mean(x['dcs'] for x in p),
                gbusy=mean((x['dcs'] / 100.0 * x['ft']) if x['dcs'] is not None and x['ft'] else None for x in p),
                p95=mean(x['p95'] for x in p), capped=share, n=len(p))
