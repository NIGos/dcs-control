# A2 step 0 driver: py -I step0.py <out.json> <label=flight log>|@<list file> ... [--p90] [--tail=MS] [--margin=F]
# Parses each OFXR flight log (fgparse), runs fgmodel, prints one block per log and a pooled summary, and writes the
# numbers to <out.json>. Reads only; writes only <out.json>.
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fgparse  # noqa: E402
import fgmodel  # noqa: E402

POLICY = 'slew'
# `[ofxr] max_extra_latency_ms` caps modelled beside the uncapped grid (N 1..3): grid key 'c<ms>' (--caps=10,20).
CAPS = (10.0, 20.0)


def variants():
    """(key, n_cap, n_min, cap_ms, gpu) of the grid variants: N<=3, N<=4, N in 2..3, and N<=3 under each cap, with no
    synthesis queue (gpu None); then N<=3 / N<=4 with the synthesis queued ahead of the next frame delaying it (the
    log's GPU time per synthetic): 'q' without the planner's GPU-queue guard, 'g' with it."""
    return [(3, 3, 1, 0.0, None), (4, 4, 1, 0.0, None), (23, 3, 2, 0.0, None)] +         [('c%g' % c, 3, 1, c, None) for c in CAPS] +         [('q3', 3, 1, 0.0, 'q'), ('g3', 3, 1, 0.0, 'g'), ('q4', 4, 1, 0.0, 'q'), ('g4', 4, 1, 0.0, 'g'),
         ('t', 3, 1, 0.0, 't')]


def variant_name(key):
    if key == 23:
        return 'N 2..3'
    if isinstance(key, str) and key[0] == 'c':
        return 'N<=3 cap ' + key[1:] + ' ms'
    if key == 't':
        return 'today (model, logged cadence, queue)'
    if isinstance(key, str):
        return 'N<=' + key[1:] + (' queue, guard' if key[0] == 'g' else ' queue, no guard')
    return 'N<=' + str(key)


def summarise(label, res, tail):
    P = res['P']
    rows = res['rows']
    secs = len(rows)
    real_today = sum(r['r0'] for r in rows)
    real_free = sum(r['free'] for r in rows)
    real_short = sum(r['short'] for r in rows)
    # per regime today (dominant cadence of the second)
    def regime(r):
        nb = r['nbar']
        return '1X' if nb < 1.5 else ('2' if nb < 2.5 else '3')
    by = {}
    for r in rows:
        k = regime(r)
        d = by.setdefault(k, [0, 0.0, 0.0, 0.0])
        d[0] += 1; d[1] += r['r0']; d[2] += r['free']; d[3] += r['short']
    # free display simulation over contiguous stretches of seconds (break at > 1.5 s gaps)
    disp = {'refreshes': 0, 'late': 0, 'real_shown': 0, 'hist': [0] * 10, 'lat_changes': 0, 'sdw': 0.0, 'sdn': 0}
    lat50 = []
    stretch_T, stretch_c = [], []
    stretch_r0 = []          # today's real frames of the seconds in the stretch
    unsim = [0.0, 0]         # today's real frames and seconds left out of every stretch (1X, short stretches)
    prev_t = None
    grid = {k: {'frames': 0, 'slots': 0, 'late': 0, 'hist': {}, 'lat': [], 'capped': 0, 'sd': [0.0, 0]}
            for k, _, _, _, _ in variants()}
    stretch_n = []           # today's cadence per frame (the log's)
    def flush():
        if len(stretch_T) <= 40:
            unsim[0] += sum(stretch_r0); unsim[1] += len(stretch_r0)
        if len(stretch_T) > 40:
            for cap, _, _, _, _ in variants():
                grid[cap]['today'] = grid[cap].get('today', 0.0) + sum(stretch_r0)
                grid[cap]['secs'] = grid[cap].get('secs', 0) + len(stretch_r0)
            for cap, n_cap, n_min, cap_ms, gq in variants():
                g = fgmodel.simulate_grid(stretch_T, P, tail, n_cap=n_cap, n_min=n_min, cap_ms=cap_ms,
                                          gpu_ms=res['s_cost'] if gq else 0.0, guard=gq == 'g',
                                          today_levels=stretch_n if gq == 't' else None)
                G = grid[cap]
                G['frames'] += g['frames']; G['slots'] += g['slots']; G['late'] += g['late']; G['capped'] += g['capped']
                G['elapsed'] = G.get('elapsed', 0.0) + g['elapsed']
                for k, x in g['hist'].items():
                    G['hist'][k] = G['hist'].get(k, 0) + x
                G['lat'].append((g['lat_p50'], g['lat_p95'], g['frames']))
                G['sd'][0] += g['step_sd'] ** 2 * g['steps']; G['sd'][1] += g['steps']
            d = fgmodel.simulate_free_display(stretch_T, stretch_c, P, tail, POLICY)
            if d['step_sd'] is not None:
                disp['sdw'] += d['step_sd'] ** 2 * d['steps']; disp['sdn'] += d['steps']
            for k in ('refreshes', 'late', 'real_shown', 'lat_changes'):
                disp[k] += d[k]
            disp['hist'] = [a + b for a, b in zip(disp['hist'], d['hist'])]
            lat50.append((d['lat_p50'], d['lat_p95'], d['refreshes']))
    for r in rows:
        if prev_t is not None and r['t'] - prev_t > 1500:
            flush(); stretch_T.clear(); stretch_c.clear(); stretch_r0.clear(); stretch_n.clear()
        prev_t = r['t']
        if r['free_raw'] >= 1000.0 / P - 0.5:   # 1X: real every refresh, nothing to interpolate
            flush(); stretch_T.clear(); stretch_c.clear(); stretch_r0.clear(); stretch_n.clear()
            unsim[0] += r['r0']; unsim[1] += 1
            continue
        stretch_r0.append(r['r0']); stretch_T.extend(r['T']); stretch_c.extend(r['T']); stretch_n.extend(r['n'])   # ready when its own time (CPU or GPU) is done
    flush()
    # today's display: repeats (slots that showed nothing new), synthetic share, real interval jitter
    rep = sum((r['repeat'] or 0) for r in rows)
    lv_late = sum((r['lv_late'] or 0) for r in rows)
    synth_today = sum(max(0.0, 1000.0 / P - r['r0']) for r in rows) / (secs * 1000.0 / P)
    iv_today = [x for r in rows if r['nbar'] >= 1.5 for x in r['iv']]
    T_free = [x for r in rows if r['free_raw'] < 1000.0 / P - 0.5 for x in r['T']]
    def sd(xs):
        if len(xs) < 2:
            return None
        m = sum(xs) / len(xs)
        return (sum((x - m) ** 2 for x in xs) / (len(xs) - 1)) ** 0.5
    # GPU: free schedule load needed (DCS GPU per frame / frame time) and how often the GPU is the free limiter
    gpu_lim = sum(1 for r in rows if r['tgpu'] >= r['cpu_mean'] and r['free_raw'] < 1000.0 / P - 0.5)
    gpu_need = []
    for r in rows:
        if r['free_raw'] < 1000.0 / P - 0.5:
            g_app = max(0.0, r['G'] - r['L'])
            per_ref = res['s_cost'] + r['other']
            gpu_need.append(min(9.99, (g_app * (r['free_raw'] / 1000.0) * P + per_ref) / P))
    gpu_need.sort()
    short_late = sum(r['short_late'] for r in rows)
    model_today = sum(r['today_model'] for r in rows) / secs
    model_today_late = sum(r['today_model_late'] for r in rows)
    n4 = sum(1 for r in rows for n in r['short_n'] if n == 4)
    nall = sum(len(r['short_n']) for r in rows)
    vr = [r['vram'] for r in rows if r['vram']]
    grid_out = {}
    for cap, G in grid.items():
        if G['slots']:
            fps_stretch = 1000.0 * G['frames'] / G['elapsed']
            today_stretch = G['today'] / G['secs']
            # the whole log: stretches at the grid rate, the rest (1X, short stretches) as today
            fps_all = (fps_stretch * G['secs'] + unsim[0]) / (G['secs'] + unsim[1])
            w = sum(x[2] for x in G['lat'])
            grid_out[cap] = {'fps_all': fps_all, 'fps_stretch': fps_stretch, 'today_stretch': today_stretch,
                             'gain_pct': 100.0 * (fps_all / ((G['today'] + unsim[0]) / (G['secs'] + unsim[1])) - 1.0),
                             'late_per_min': 60.0 * G['late'] / secs, 'capped_share': G['capped'] / max(1, G['frames']),
                             'n_hist': {str(k): v for k, v in sorted(G['hist'].items())},
                             'lat_p50': sum(x[0] * x[2] for x in G['lat']) / w, 'lat_p95': sum(x[1] * x[2] for x in G['lat']) / w,
                             'step_sd': (G['sd'][0] / G['sd'][1]) ** 0.5 if G['sd'][1] else None, 'late': G['late'],
                             'frames': G['frames']}
    out = {
        'grid': grid_out,
        'label': label, 'seconds': secs, 'period_ms': P, 'synth_gpu_ms': res['s_cost'],
        'real_fps_today': real_today / secs, 'real_fps_free': real_free / secs, 'real_fps_short': real_short / secs,
        'gain_free_pct': 100.0 * (real_free / real_today - 1.0), 'gain_short_pct': 100.0 * (real_short / real_today - 1.0),
        'by_regime': {k: {'seconds': d[0], 'today': d[1] / d[0], 'free': d[2] / d[0], 'short': d[3] / d[0],
                          'gain_free_pct': 100.0 * (d[2] / d[1] - 1.0)} for k, d in sorted(by.items())},
        'today_repeats_per_min': 60.0 * rep / secs, 'today_late_frames_per_min': 60.0 * lv_late / secs,
        'today_synth_share': synth_today,
        'free_late_per_min': 60.0 * disp['late'] / secs,
        'free_step_sd_ms': (disp['sdw'] / disp['sdn']) ** 0.5 if disp['sdn'] else None,
        'today_step_sd_ms': P * (2.0 * rep / max(1.0, secs * 1000.0 / P)) ** 0.5, 'free_lat_changes_per_min': 60.0 * disp['lat_changes'] / secs,
        'free_synth_share': (1.0 - disp['real_shown'] / disp['refreshes']) if disp['refreshes'] else None,
        'free_fraction_hist': disp['hist'], 'free_latency_ms': lat50,
        'short_late_per_min': 60.0 * short_late / secs, 'short_share_4': n4 / max(1, nall),
        'model_today_fps': model_today, 'model_today_late_per_min': 60.0 * model_today_late / secs,
        'jitter_sd_ms_today_real_interval': sd(iv_today), 'jitter_sd_ms_free_real_interval': sd(T_free),
        'free_gpu_limited_share': gpu_lim / secs,
        'free_gpu_busy_need_p50': fgmodel.pctl(gpu_need, 0.5), 'free_gpu_busy_need_p90': fgmodel.pctl(gpu_need, 0.9),
        'vram_process_mib_p95': fgmodel.pctl([v[0] for v in vr], 0.95) if vr else None,
        'vram_adapter_mib_p95': fgmodel.pctl([v[2] for v in vr], 0.95) if vr else None,
        'vram_adapter_size_mib': vr[0][3] if vr else None,
    }
    return out


def main(argv):
    global POLICY, CAPS
    out_path = argv[0]
    use_p90 = '--p90' in argv
    tail = fgmodel.TAIL_MS
    for a in argv:
        if a.startswith('--tail='):
            tail = float(a.split('=', 1)[1])
        if a.startswith('--policy='):
            POLICY = a.split('=', 1)[1]
        if a == '--serial':
            fgmodel.SERIAL = True
        if a.startswith('--caps='):
            CAPS = tuple(float(x) for x in a.split('=', 1)[1].split(',') if x)
        if a.startswith('--margin='):
            fgmodel.MARGIN_FRAC = float(a.split('=', 1)[1])
        if a.startswith('--synth='):     # S, synthesis + hand-over before a refresh (GPU contention: 3-4 ms)
            fgmodel.SYNTH_MS = float(a.split('=', 1)[1])
    fgmodel.TAIL_MS = tail
    logs = []
    for a in argv[1:]:
        if a.startswith('@'):   # a list file: one label=path per line
            with open(a[1:], encoding='utf-8') as fh:
                logs += [ln.strip() for ln in fh if '=' in ln and not ln.startswith('#')]
        elif not a.startswith('--'):
            logs.append(a)
    results = []
    summaries = []
    for item in logs:
        label, path = item.split('=', 1)
        fr, se, me = fgparse.parse(path)
        res = fgmodel.analyse(fr, se, me, use_p90)
        if not res or len(res['rows']) < 20:
            print(f'{label}: too few usable seconds, skipped')
            continue
        results.append(res)
        s = summarise(label, res, tail)
        summaries.append(s)
        print(f"{label}: {s['seconds']} s  real fps today {s['real_fps_today']:.1f}  free {s['real_fps_free']:.1f} "
              f"({s['gain_free_pct']:+.1f} %)  short {s['real_fps_short']:.1f} ({s['gain_short_pct']:+.1f} %)  "
              f"repeats/min today {s['today_repeats_per_min']:.1f}  late/min free {s['free_late_per_min']:.1f} "
              f"short {s['short_late_per_min']:.1f} (4s {s['short_share_4']:.2f})  model-today fps {s['model_today_fps']:.1f} "
              f"late/min logged {s['today_late_frames_per_min']:.1f} model {s['model_today_late_per_min']:.1f}  synth share today {s['today_synth_share']:.2f} free "
              f"{(s['free_synth_share'] or 0):.2f}  GPU-limited (free) {s['free_gpu_limited_share']:.2f}")
        for cap, g in s['grid'].items():
            name = variant_name(cap)
            print(f"    grid {name}: real fps {g['fps_all']:.1f} ({g['gain_pct']:+.1f} %)  late/min {g['late_per_min']:.1f}  N {g['n_hist']}"
                  f"  latency p50 {g['lat_p50']:.1f} p95 {g['lat_p95']:.1f} ms  capped {100 * g['capped_share']:.1f} %")
        for k, d in s['by_regime'].items():
            print(f"    today {k:>2}: {d['seconds']:4d} s  {d['today']:.1f} -> free {d['free']:.1f} ({d['gain_free_pct']:+.1f} %)"
                  f"  short {d['short']:.1f}")
    cal = fgmodel.calibrate(results) if results else None
    pooled = None
    if summaries:
        secs = sum(s['seconds'] for s in summaries)
        pooled = {
            'seconds': secs,
            'gain_free_pct': 100.0 * (sum(s['real_fps_free'] * s['seconds'] for s in summaries) /
                                      sum(s['real_fps_today'] * s['seconds'] for s in summaries) - 1.0),
            'gain_short_pct': 100.0 * (sum(s['real_fps_short'] * s['seconds'] for s in summaries) /
                                       sum(s['real_fps_today'] * s['seconds'] for s in summaries) - 1.0),
        }
        for cap, _, _, _, _ in variants():
            gs = [s for s in summaries if cap in s['grid']]
            if gs:
                tot_t = sum(s['real_fps_today'] * s['seconds'] for s in gs)
                tot_g = sum(s['grid'][cap]['fps_all'] * s['seconds'] for s in gs)
                pooled[f'gain_grid{cap}_pct'] = 100.0 * (tot_g / tot_t - 1.0)
                pooled[f'grid{cap}_late_per_min'] = sum(s['grid'][cap]['late_per_min'] * s['seconds'] for s in gs) / sum(s['seconds'] for s in gs)
        pooled['today_late_logged_per_min'] = sum(s['today_late_frames_per_min'] * s['seconds'] for s in summaries) / secs
        pooled['short_late_per_min'] = sum(s['short_late_per_min'] * s['seconds'] for s in summaries) / secs
        print(f"POOLED {secs} s: grid N<=3 {pooled.get('gain_grid3_pct', 0):+.1f} % ({pooled.get('grid3_late_per_min', 0):.1f} late/min)"
              f"  grid N<=4 {pooled.get('gain_grid4_pct', 0):+.1f} % ({pooled.get('grid4_late_per_min', 0):.1f} late/min)"
              f"  grid N in 2..3 {pooled.get('gain_grid23_pct', 0):+.1f} % ({pooled.get('grid23_late_per_min', 0):.1f} late/min)"
              f"  today late/min {pooled['today_late_logged_per_min']:.1f}  short late/min {pooled['short_late_per_min']:.1f}")
        for c in CAPS:
            k = 'c%g' % c
            print(f"POOLED {secs} s: grid N<=3 cap {c:g} ms {pooled.get(f'gain_grid{k}_pct', 0):+.1f} %"
                  f" ({pooled.get(f'grid{k}_late_per_min', 0):.1f} late/min)")
        for k in ('q3', 'g3', 'q4', 'g4', 't'):
            gs = [x for x in summaries if k in x['grid']]
            w = sum(x['grid'][k]['frames'] for x in gs) or 1
            sdw = sum((x['grid'][k]['step_sd'] or 0) ** 2 * x['grid'][k]['frames'] for x in gs)
            print(f"POOLED {secs} s: grid {variant_name(k)} {pooled.get(f'gain_grid{k}_pct', 0):+.1f} %"
                  f" ({pooled.get(f'grid{k}_late_per_min', 0):.1f} late/min)"
                  f"  latency p50 {sum(x['grid'][k]['lat_p50'] * x['grid'][k]['frames'] for x in gs) / w:.1f}"
                  f" p95 {sum(x['grid'][k]['lat_p95'] * x['grid'][k]['frames'] for x in gs) / w:.1f} ms"
                  f"  content step sd {(sdw / w) ** 0.5:.2f} ms")
        print(f"POOLED {secs} s: free {pooled['gain_free_pct']:+.1f} %  short {pooled['gain_short_pct']:+.1f} %"
              f"  (late-rule calibration: tail {cal[0]} ms, predicted {cal[2]} vs logged {cal[3]} late)")
    with open(out_path, 'w', encoding='utf-8') as fh:
        json.dump({'tail_ms': tail, 'p90': use_p90, 'margin': fgmodel.MARGIN_FRAC, 'policy': POLICY, 'serial': fgmodel.SERIAL, 'calibration': cal, 'pooled': pooled, 'logs': summaries}, fh, indent=1)


if __name__ == '__main__':
    main(sys.argv[1:])
