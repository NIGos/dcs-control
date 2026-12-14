"""Reader of the payload's field instruments ([Diag] keys, Fable audit 2026-12-07). Read only; runs under py -3 -I.

Usage:
  py -3 -I diag_report.py blackbox <DcsQvCull.log> [--ofxr <OFXR flight log>] [--json]
  py -3 -I diag_report.py items    <DcsQvCull.log> [--json]
  py -3 -I diag_report.py phases   <DcsQvCull.log> [--json]
  py -3 -I diag_report.py marks    <frame_marks_*.tsv> [--json]
  py -3 -I diag_report.py budget   <DcsQvCull.log> [--json]

blackbox  G3 ([Diag] BlackBox): one "blackbox:" line per window (BlackBoxSec). Prints every window and the run's
          frame-weighted means: render-thread ms per pass bucket, GPU ms per bucket (sampled frames), frame time,
          cadence, and the instrument's own cost (self_us per frame) against the 0.02 ms ship-on threshold.
          GPU ms per bucket: from the bucket's first timestamp to the next bucket's, so GPU idle time and bubbles
          (waits for the CPU, queue drains) are charged to the bucket BEFORE the gap; a bucket's GPU ms is not its
          busy time, and the sum is the sampled frame's GPU span. gtog: polls whose GetData (DONOTFLUSH all the
          same) toggled DCS's context table, each put back at once by a private upload; gtogleft: polls after which
          the table still differed (expected 0).
          --ofxr: OFXR's copy_gpu records (OFXR patch 0156, `copy_timers=1`; tools\\rig\\copy_gpu.py's format) of the
          same flight, summed per kind and per OFXR frame over the whole log. The two logs have different clocks
          (DcsQvCull.log: wall time per line; OFXR: ms since its log opened), so the join is per run: DCS's GPU ms per
          frame by pass next to OFXR's copy GPU us per frame. Give --ofxr-from / --ofxr-to (s of the OFXR log) to cut
          the OFXR side to the same window when the flight had parts that are not wanted.
items     B1 ([Diag] TerrainItems): "terrain items:", "terrain items view:" and "terrain items B1:" lines. Prints the
          per-view table of the last window and the run's verdict recomputed from every window (item-weighted net
          us per item in the G-buffer; frame-weighted focus loop ms): G-buffer item >= 1.6 us -> recorder GO;
          focus views >= 3.0 ms per frame -> FocusTwin reopens. Empty items (Instancer2 items whose indirect draws all
          had 0 instances) per pass and view. Review 3: the focus loop is judged NET of the instrument's own per-item
          work (loop_net_ms: items x item_ovh_ns, measured at install; logs without it use loop_ms), and views are
          DCS's per-view depth textures (learnt from a clean four-view frame; "other" = not a learnt QV view), so a
          skipped view no longer shifts the focus pair.
phases    G6 ([Diag] TerrainPhases): "terrain phases:" / "terrain phases B:" lines; call-weighted means per phase and
          per layer over the run.
marks     G8b ([Diag] FrameMarks=2): the TSV the payload writes next to its log (the ETW events carry the same fields).
          Frames, frame-interval statistics from QPC, A/B blocks seen, gaps in the frame counter.
budget    T2 + T3 ([Log] FrameBudget, audit 2026-12-14): one "frame budget: v=1" line after each "perf:" line. Run
          means weighted by frames: render-thread ms per frame in 14 named buckets + unattr (they partition the
          frame interval ft; checked per line), the overlays (passes, top_passes, tupd = DCS terrain update timer,
          offcpu, rt_busy, gpu_dcs / gpu_all = GPU busy ms per frame; "na" lines left out of that mean) and the
          instrument's own cost self_us against the 20 us ship-on limit. Other format versions are skipped.
"""
import argparse
import json
import re
import statistics
import sys

BUCKETS = ['outside', 'gbuffer', 'cascades', 'flat', 'terrain', 'forward', 'transparent', 'post', 'dlss', 'other',
           'xr']
SHIP_ON_MS = 0.02
ITEM_US = 1.6
FOCUS_MS = 3.0
OFXR_KINDS = ['bridge', 'history', 'current', 'repeat', 'prime', 'hud', 'mask']
OFXR_RX = re.compile(r'ms=([\d.]+) .*?op=copy_gpu result=(\d+) dur_us=(\d+) a=(\d+) b=(\d+) c=(\d+)')
KV = re.compile(r'([A-Za-z_][\w\-]*)=([^\s|]+)')


def num(v):
    try:
        return float(v)
    except ValueError:
        m = re.match(r'([-\d.]+)\((\d+)\)$', v)  # "1.250(2)"
        if m:
            return (float(m.group(1)), int(m.group(2)))
        return v


def kv(text):
    return {k: num(v) for k, v in KV.findall(text)}


def read_lines(path):
    with open(path, encoding='utf-8', errors='replace') as f:
        return f.read().splitlines()


def payload_part(line, tag):
    i = line.find(tag)
    return None if i < 0 else line[i:]


# ---------------------------------------------------------------------------
# blackbox
# ---------------------------------------------------------------------------
def parse_blackbox(lines):
    out = []
    for line in lines:
        p = payload_part(line, 'blackbox: sec=')
        if p is None:
            continue
        parts = p.split('|')
        if len(parts) < 4:
            continue
        head = kv(parts[0])
        rt = kv(parts[1])
        gpu = kv(parts[2])
        tail = kv(parts[3])
        cad = str(head.get('cad', '0/0/0/0/0')).split('/')
        out.append(dict(sec=head['sec'], frames=int(head['frames']), fps=head['fps'], ft_p50=head['ft_p50'],
                        ft_p95=head['ft_p95'], rt_busy=head['rt_busy'], cad_hz=int(head['cad_hz']),
                        cad=[float(x) for x in cad], rt={b: rt.get(b, 0.0) for b in BUCKETS},
                        passes=rt.get('passes', 0.0), gpu_n=int(gpu.get('n', 0)),
                        gpu={b: gpu.get(b, 0.0) for b in BUCKETS}, gpu_sum=gpu.get('sum', 0.0),
                        self_us=tail.get('self_us', 0.0), drop=int(tail.get('drop', 0)),
                        gdrop=int(tail.get('gdrop', 0)), gtrunc=int(tail.get('gtrunc', 0)),
                        gdisj=int(tail.get('gdisj', 0)), gtog=int(tail.get('gtog', 0)),
                        gtogleft=int(tail.get('gtogleft', 0))))
    return out


def summarize_blackbox(wins):
    if not wins:
        return None
    f = sum(w['frames'] for w in wins)
    g = sum(w['gpu_n'] for w in wins)
    wmean = lambda key: sum(w[key] * w['frames'] for w in wins) / f
    s = dict(windows=len(wins), frames=f, sec=sum(w['sec'] for w in wins), gpu_frames=g,
             fps=f / sum(w['sec'] for w in wins) if sum(w['sec'] for w in wins) else 0.0,
             ft_p50_median=statistics.median(w['ft_p50'] for w in wins), ft_p95_max=max(w['ft_p95'] for w in wins),
             rt_busy=wmean('rt_busy'), passes=wmean('passes'),
             rt={b: sum(w['rt'][b] * w['frames'] for w in wins) / f for b in BUCKETS},
             gpu={b: (sum(w['gpu'][b] * w['gpu_n'] for w in wins) / g if g else 0.0) for b in BUCKETS},
             gpu_sum=(sum(w['gpu_sum'] * w['gpu_n'] for w in wins) / g if g else 0.0),
             self_us=wmean('self_us'), self_us_max=max(w['self_us'] for w in wins),
             drop=sum(w['drop'] for w in wins), gdrop=sum(w['gdrop'] for w in wins),
             gtrunc=sum(w['gtrunc'] for w in wins), gdisj=sum(w['gdisj'] for w in wins),
             gtog=sum(w['gtog'] for w in wins), gtogleft=sum(w['gtogleft'] for w in wins),
             cad_hz=statistics.mode(w['cad_hz'] for w in wins))
    s['cad'] = [sum(w['cad'][k] * w['frames'] for w in wins) / f for k in range(5)]
    s['ship_on'] = s['self_us'] / 1000.0 <= SHIP_ON_MS
    return s


def parse_ofxr(lines, t0=None, t1=None):
    recs = []
    for line in lines:
        if ' op=copy_gpu ' not in line:
            continue
        m = OFXR_RX.search(line)
        if not m:
            continue
        ms = float(m.group(1))
        if (t0 is not None and ms < t0 * 1000) or (t1 is not None and ms > t1 * 1000):
            continue
        c = int(m.group(6))
        recs.append(dict(ms=ms, kind=int(m.group(2)), us=int(m.group(3)), copies=int(m.group(4)),
                         bytes=int(m.group(5)), frame=c % (1 << 40), untimed=c >> 40))
    return recs


def summarize_ofxr(recs):
    if not recs:
        return None
    frames = max(r['frame'] for r in recs) - min(r['frame'] for r in recs) + 1
    kinds = {}
    for r in recs:
        name = OFXR_KINDS[r['kind']] if r['kind'] < len(OFXR_KINDS) else str(r['kind'])
        k = kinds.setdefault(name, dict(us=0, copies=0, bytes=0, untimed=0))
        k['us'] += r['us']
        k['copies'] += r['copies']
        k['bytes'] += r['bytes']
        k['untimed'] += r['untimed']
    for k in kinds.values():
        k['us_per_frame'] = k['us'] / frames
    return dict(frames=frames, kinds=kinds, us_per_frame=sum(k['us'] for k in kinds.values()) / frames,
                span_s=(max(r['ms'] for r in recs) - min(r['ms'] for r in recs)) / 1000.0)


def report_blackbox(wins, s, ofxr):
    out = []
    out.append('window   frames   fps  ft_p50 ft_p95 rt_busy passes  gpu_sum  self_us  cad(k1/k2/k3/k4/off)')
    for i, w in enumerate(wins):
        out.append('%6d %8d %5.1f %7.2f %6.2f %7.2f %6.2f %8.2f %8.2f  %d Hz %s' % (
            i, w['frames'], w['fps'], w['ft_p50'], w['ft_p95'], w['rt_busy'], w['passes'], w['gpu_sum'], w['self_us'],
            w['cad_hz'], '/'.join('%.0f' % x for x in w['cad'])))
    if not s:
        out.append('no blackbox lines')
        return out
    out.append('')
    out.append('run: %d windows, %d frames over %.0f s (%.1f fps), %d GPU-sampled frames; frame time p50 (median of '
               'windows) %.2f ms, worst p95 %.2f ms; cadence at %d Hz %s %%' % (
                   s['windows'], s['frames'], s['sec'], s['fps'], s['gpu_frames'], s['ft_p50_median'], s['ft_p95_max'],
                   s['cad_hz'], '/'.join('%.0f' % x for x in s['cad'])))
    out.append('%-12s %8s %8s' % ('bucket', 'rt ms', 'gpu ms'))
    for b in BUCKETS:
        out.append('%-12s %8.3f %8.3f' % (b, s['rt'][b], s['gpu'][b]))
    out.append('%-12s %8.3f %8.3f' % ('passes/sum', s['passes'], s['gpu_sum']))
    out.append('GPU ms per bucket include the idle gaps after the bucket (charged to the bucket before the gap)')
    out.append('render thread busy %.2f ms per frame' % s['rt_busy'])
    out.append('instrument cost: self %.2f us per frame (max window %.2f) -> %s (ship-on threshold %.3f ms); '
               'drops %d, GPU drops %d, truncated %d, disjoint %d, table toggles %d (put back), left toggled %d' % (
                   s['self_us'], s['self_us_max'], 'within' if s['ship_on'] else 'OVER', SHIP_ON_MS, s['drop'],
                   s['gdrop'], s['gtrunc'], s['gdisj'], s['gtog'], s['gtogleft']))
    if ofxr:
        out.append('')
        out.append('OFXR copies (copy_gpu, whole OFXR log or --ofxr-from/--ofxr-to; %d OFXR frames over %.0f s): '
                   '%.1f us GPU per OFXR frame' % (ofxr['frames'], ofxr['span_s'], ofxr['us_per_frame']))
        for name, k in sorted(ofxr['kinds'].items()):
            out.append('  %-8s %8.1f us/frame  copies %d  untimed %d  %.1f MB' % (
                name, k['us_per_frame'], k['copies'], k['untimed'], k['bytes'] / 1e6))
        out.append('joined per run: DCS passes %.3f ms GPU per DCS frame (black box) + OFXR copies %.3f ms GPU per '
                   'OFXR frame' % (s['gpu_sum'], ofxr['us_per_frame'] / 1000.0))
    return out


# ---------------------------------------------------------------------------
# items
# ---------------------------------------------------------------------------
def parse_items(lines):
    wins = []
    cur = None
    for line in lines:
        p = payload_part(line, 'terrain items')
        if p is None:
            continue
        if p.startswith('terrain items: sec='):
            cur = dict(head=kv(p), views=[], verdict=None)
            wins.append(cur)
        elif p.startswith('terrain items view:') and cur is not None:
            d = kv(p)
            m = re.search(r'view=(\d+)\(([^)]*)\)', p)
            d['view'] = int(m.group(1)) if m else 0
            d['view_name'] = m.group(2) if m else ''
            cur['views'].append(d)
        elif p.startswith('terrain items B1:') and cur is not None:
            cur['verdict'] = kv(p)
    return wins


def summarize_items(wins):
    """Recomputed over every window: G-buffer net us per item (item-weighted), focus loop ms (frame-weighted)."""
    if not wins:
        return None
    n = us = 0.0
    focus = frames = 0.0
    empties = {}
    for w in wins:
        f = w['head'].get('timed', 0) or 0
        frames += f
        for v in w['views']:
            key = (v['group'], v['view_name'])
            e = empties.setdefault(key, dict(items=0.0, drawn=0, empty=0, draws=0, empty_draws=0))
            e['items'] += v.get('inst_n', 0) + v.get('patch_n', 0)
            for c in ('inst', 'patch'):
                if v.get(c + '_drawn'):
                    e['drawn'] += v[c + '_drawn']
                    e['empty'] += v[c + '_drawn'] * v[c + '_empty_items_pct'] / 100.0
                    e['draws'] += v[c + '_draws']
                    e['empty_draws'] += v[c + '_draws'] * v[c + '_empty_draws_pct'] / 100.0
            if v['group'] != 'gbuffer':
                continue
            if v['view'] in (2, 3):
                focus += v.get('loop_net_ms', v['loop_ms']) * f
            for c in ('patch', 'inst'):
                k = v.get(c + '_n', 0) * f
                n += k
                us += k * v.get(c + '_us_net', 0)
    item_us = us / n if n else 0.0
    focus_ms = focus / frames if frames else 0.0
    return dict(windows=len(wins), timed_frames=frames, gbuffer_item_us=item_us, focus_loop_ms=focus_ms,
                recorder='GO' if item_us >= ITEM_US else 'NO-GO',
                focus_twin='REOPEN' if focus_ms >= FOCUS_MS else 'stays closed',
                empties={'%s/%s' % k: v for k, v in empties.items()})


def report_items(wins, s):
    if not s:
        return ['no terrain items lines']
    out = ['last window: ' + ' '.join('%s=%s' % kv_ for kv_ in wins[-1]['head'].items())]
    out.append('%-9s %-9s %6s %8s %7s %8s %7s %8s %7s' % ('group', 'view', 'calls', 'loop_ms', 'patch_n', 'patch_us',
                                                         'inst_n', 'inst_us', 'empty%'))
    for v in wins[-1]['views']:
        ep = v.get('inst_empty_items_pct', '')
        out.append('%-9s %-9s %6.2f %8.3f %7.1f %8.3f %7.1f %8.3f %7s' % (
            v['group'], v['view_name'], v['calls'], v['loop_ms'], v.get('patch_n', 0), v.get('patch_us_net', 0),
            v.get('inst_n', 0), v.get('inst_us_net', 0), ('%.1f' % ep) if ep != '' else '-'))
    out.append('')
    out.append('empty items over the run (sampled frames):')
    for k, e in sorted(s['empties'].items()):
        if e['drawn']:
            out.append('  %-20s drawn %d empty %.0f (%.1f %%), draws %d empty %.0f (%.1f %%)' % (
                k, e['drawn'], e['empty'], 100.0 * e['empty'] / e['drawn'], e['draws'], e['empty_draws'],
                100.0 * e['empty_draws'] / e['draws'] if e['draws'] else 0.0))
    out.append('')
    out.append('B1 verdict over %d windows (%d timed frames): G-buffer item %.3f us net -> recorder %s (threshold %.1f '
               'us); focus views %.3f ms per frame net -> FocusTwin %s (threshold %.1f ms)' % (
                   s['windows'], s['timed_frames'], s['gbuffer_item_us'], s['recorder'], ITEM_US, s['focus_loop_ms'],
                   s['focus_twin'], FOCUS_MS))
    return out


# ---------------------------------------------------------------------------
# phases
# ---------------------------------------------------------------------------
PHASES = ['total', 'A_setup', 'B_layers50', 'C_f58_50', 'D_f58_90', 'E_layers58', 'F_dispatch78', 'G_layers28']


def parse_phases(lines):
    wins = []
    for line in lines:
        p = payload_part(line, 'terrain phases')
        if p is None:
            continue
        if p.startswith('terrain phases: sec='):
            parts = p.split('|')
            d = kv(parts[0])
            wins.append(dict(head=d, mx=kv('|'.join(parts[1:])), layers={}))
        elif p.startswith('terrain phases B:') and wins:
            for m in re.finditer(r' (\d+):(\S+?)=([-\d.]+)\((\d+)\)', p):
                wins[-1]['layers'][(int(m.group(1)), m.group(2))] = (float(m.group(3)), int(m.group(4)))
    return wins


def summarize_phases(wins):
    if not wins:
        return None
    calls = sum(w['head'].get('calls', 0) for w in wins)
    ph = {}
    for name in PHASES:
        tot = n = 0.0
        for w in wins:
            v = w['head'].get(name)
            if isinstance(v, tuple):
                tot += v[0] * v[1]
                n += v[1]
        ph[name] = dict(ms=tot / n if n else 0.0, n=int(n))
    rest = [w['head'].get('rest', 0.0) for w in wins]
    layers = {}
    for w in wins:
        for key, (ms, n) in w['layers'].items():
            l = layers.setdefault(key, [0.0, 0])
            l[0] += ms * n
            l[1] += n
    return dict(windows=len(wins), calls=calls, phases=ph,
                rest_ms=statistics.mean(rest),
                max={name: max((w['mx'].get(name, 0.0) for w in wins), default=0.0) for name in PHASES},
                layers={'%d:%s' % k: dict(ms=v[0] / v[1] if v[1] else 0.0, n=v[1]) for k, v in sorted(layers.items())},
                read_fail=sum(int(w['mx'].get('read_fail', 0)) for w in wins))


def report_phases(s):
    if not s:
        return ['no terrain phases lines']
    out = ["terrain update: %d calls over %d windows (DCS's own phase timers, read only; B includes its zone check)" % (
        s['calls'], s['windows'])]
    out.append('%-14s %8s %8s %8s' % ('phase', 'ms', 'calls', 'max ms'))
    for name in PHASES:
        out.append('%-14s %8.3f %8d %8.3f' % (name, s['phases'][name]['ms'], s['phases'][name]['n'], s['max'][name]))
    out.append('%-14s %8.3f' % ('rest', s['rest_ms']))
    if s['layers']:
        out.append('phase B per layer:')
        for k, v in s['layers'].items():
            out.append('  %-30s %8.3f ms (%d calls)' % (k, v['ms'], v['n']))
    out.append('read failures: %d' % s['read_fail'])
    return out


# ---------------------------------------------------------------------------
# marks
# ---------------------------------------------------------------------------
def parse_marks(lines):
    meta = {}
    rows = []
    for line in lines:
        if line.startswith('#'):
            meta.update(kv(line))
            continue
        if not line or line.startswith('qpc'):
            continue
        f = line.split('\t')
        if len(f) < 9:
            continue
        rows.append(dict(qpc=int(f[0]), tsc=int(f[1]), frame=int(f[2]), quad=int(f[3]), run=int(f[4]),
                         cycle=int(f[5]), arm=int(f[6]), counted=f[7] == '1', block=f[8] == '1'))
    return meta, rows


def summarize_marks(meta, rows):
    if not rows:
        return None
    hz = meta.get('qpc_hz', 1e7) or 1e7
    iv = [(b['qpc'] - a['qpc']) * 1000.0 / hz for a, b in zip(rows, rows[1:])]
    gaps = sum(1 for a, b in zip(rows, rows[1:]) if b['frame'] != a['frame'] + 1)
    back = sum(1 for a, b in zip(rows, rows[1:]) if b['qpc'] <= a['qpc'])
    runs = sorted({r['run'] for r in rows if r['run']})
    return dict(marks=len(rows), frames=rows[-1]['frame'] - rows[0]['frame'] + 1, gaps=gaps, qpc_backwards=back,
                interval_ms_median=statistics.median(iv) if iv else 0.0,
                interval_ms_p95=sorted(iv)[int(0.95 * (len(iv) - 1))] if iv else 0.0,
                blocks=sum(1 for r in rows if r['block']), runs=runs,
                on=sum(1 for r in rows if r['arm'] == 0), off=sum(1 for r in rows if r['arm'] == 1))


def report_marks(s):
    if not s:
        return ['no marks']
    return ['%d marks over %d frames (%d gaps in the frame counter, %d QPC steps backwards); interval median %.2f ms, '
            'p95 %.2f ms; %d block starts, runs %s, ON marks %d, OFF marks %d' % (
                s['marks'], s['frames'], s['gaps'], s['qpc_backwards'], s['interval_ms_median'],
                s['interval_ms_p95'], s['blocks'], s['runs'] or '-', s['on'], s['off'])]


# ---------------------------------------------------------------------------
# budget ([Log] FrameBudget, audit 2026-12-14 T2 + T3; format v=1 in diag_kit.h fbud)
# ---------------------------------------------------------------------------
BUDGET_SLOTS = ['start', 'cull', 'topass', 'gbuffer', 'cascades', 'flat', 'terrain', 'forward', 'transparent', 'post',
                'dlss', 'other', 'between', 'xr', 'unattr']
BUDGET_OVERLAYS = ['passes', 'top_passes', 'tupd', 'tupd_n', 'offcpu', 'rt_busy', 'gpu_dcs', 'gpu_all']
BUDGET_SELF_US = 20.0


def parse_budget(lines):
    out = []
    for line in lines:
        p = payload_part(line, 'frame budget: v=')
        if p is None:
            continue
        parts = p.split('|')
        if len(parts) < 5:
            continue
        head, slots, over, gpu, tail = (kv(x) for x in parts[:5])
        if head.get('v') != 1.0:
            continue  # another format version: not read
        num_or_none = lambda d, k: d[k] if isinstance(d.get(k), float) else None  # "na" -> None
        merged = dict(over)
        merged.update(gpu)
        out.append(dict(sec=head['sec'], frames=int(head['frames']), fps=head['fps'], ft=head['ft'],
                        slots={k: slots.get(k, 0.0) for k in BUDGET_SLOTS},
                        overlays={k: num_or_none(merged, k) for k in BUDGET_OVERLAYS},
                        self_us=tail.get('self_us', 0.0), drop=int(tail.get('drop', 0)),
                        hooks=str(tail.get('hooks', 'none')),
                        # 2026-12-14: dpass first-sight classifications per frame (absent in the first v=1 build)
                        miss=tail['miss'] if isinstance(tail.get('miss'), float) else None))
    return out


def summarize_budget(wins):
    wins = [w for w in wins if w['frames'] > 0]
    if not wins:
        return None
    n = sum(w['frames'] for w in wins)
    mean = lambda f: sum(f(w) * w['frames'] for w in wins) / n
    ov = {}
    for k in BUDGET_OVERLAYS:
        have = [w for w in wins if w['overlays'][k] is not None]
        m = sum(w['frames'] for w in have)
        ov[k] = sum(w['overlays'][k] * w['frames'] for w in have) / m if m else None
    # Partition check per line: the 14 named buckets + unattr = ft (3 decimals each in the line).
    worst = max(abs(sum(w['slots'].values()) - w['ft']) for w in wins)
    self_us = mean(lambda w: w['self_us'])
    hooks = sorted(set(w['hooks'] for w in wins))
    hm = [w for w in wins if w.get('miss') is not None]
    miss = sum(w['miss'] * w['frames'] for w in hm) / sum(w['frames'] for w in hm) if hm else None
    return dict(windows=len(wins), frames=n, sec=sum(w['sec'] for w in wins), ft=mean(lambda w: w['ft']),
                slots={k: mean(lambda w, k=k: w['slots'][k]) for k in BUDGET_SLOTS}, overlays=ov,
                self_us=self_us, self_us_max=max(w['self_us'] for w in wins), drop=sum(w['drop'] for w in wins),
                partition_err_ms=worst, partition_ok=worst <= 0.0005 * (len(BUDGET_SLOTS) + 1) + 1e-9,
                hooks=hooks, ship_on=self_us <= BUDGET_SELF_US, miss=miss,
                self_us_median=statistics.median(w['self_us'] for w in wins))


def report_budget(wins, s):
    if not s:
        return ['no frame budget lines']
    out = ['run: %d lines, %d frames over %.0f s (%.1f fps); frame interval %.3f ms; hooks %s' % (
        s['windows'], s['frames'], s['sec'], s['frames'] / s['sec'] if s['sec'] else 0.0, s['ft'],
        ', '.join(s['hooks']))]
    out.append('%-12s %8s %6s' % ('bucket', 'ms', '%'))
    for k in BUDGET_SLOTS:
        out.append('%-12s %8.3f %6.1f' % (k, s['slots'][k], 100.0 * s['slots'][k] / s['ft'] if s['ft'] else 0.0))
    out.append('overlays (not in the sum): ' + ' '.join(
        '%s=%s' % (k, 'na' if v is None else '%.3f' % v) for k, v in s['overlays'].items()))
    out.append('partition: buckets + unattr = ft within %.4f ms -> %s' % (
        s['partition_err_ms'], 'ok' if s['partition_ok'] else 'BROKEN'))
    out.append('instrument cost: self %.2f us per frame (median line %.2f, max line %.2f) -> %s (ship-on limit %.0f us); '
               'drops %d; first-sight classifications %s per frame' % (
                   s['self_us'], s['self_us_median'], s['self_us_max'], 'within' if s['ship_on'] else 'OVER',
                   BUDGET_SELF_US, s['drop'], 'na' if s['miss'] is None else '%.2f' % s['miss']))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('what', choices=['blackbox', 'items', 'phases', 'marks', 'budget'])
    ap.add_argument('path')
    ap.add_argument('--ofxr')
    ap.add_argument('--ofxr-from', type=float)
    ap.add_argument('--ofxr-to', type=float)
    ap.add_argument('--json', action='store_true')
    a = ap.parse_args(argv)
    lines = read_lines(a.path)
    if a.what == 'blackbox':
        wins = parse_blackbox(lines)
        s = summarize_blackbox(wins)
        ofxr = summarize_ofxr(parse_ofxr(read_lines(a.ofxr), a.ofxr_from, a.ofxr_to)) if a.ofxr else None
        res, text = dict(windows=wins, summary=s, ofxr=ofxr), report_blackbox(wins, s, ofxr)
    elif a.what == 'budget':
        wins = parse_budget(lines)
        s = summarize_budget(wins)
        res, text = dict(windows=wins, summary=s), report_budget(wins, s)
    elif a.what == 'items':
        wins = parse_items(lines)
        s = summarize_items(wins)
        res, text = dict(windows=wins, summary=s), report_items(wins, s)
    elif a.what == 'phases':
        wins = parse_phases(lines)
        s = summarize_phases(wins)
        for w in wins:
            w['layers'] = {'%d:%s' % k: v for k, v in w['layers'].items()}
        res, text = dict(windows=wins, summary=s), report_phases(s)
    else:
        meta, rows = parse_marks(lines)
        s = summarize_marks(meta, rows)
        res, text = dict(meta=meta, summary=s), report_marks(s)
    if a.json:
        json.dump(res, sys.stdout, indent=1, default=str)
        print()
    else:
        print('\n'.join(text))
    return 0 if res.get('summary') else 1


if __name__ == '__main__':
    sys.exit(main())
