# judder: A2 free cadence - variants between today's full hold and free cadence (OFXR 0160), scored on real fps, late
# frames, latency and world-motion judder. Model only, read only (writes only <out.json> and the parse cache).
#
# py -3 -I judder.py <out.json> <label=OFXR flight log>|@<list file> ... [--margin=F] [--serial] [--jobs=N]
#                    [--cache=DIR] [--variants=a,b,...]
#
# Physics and stretches are step0.py's (fgmodel.analyse, the stretches of contract_ct.stretches); every variant runs on
# the same frame times T (DCS's own work per frame), with the synthesis queued ahead of the next frame (gpu_ms per
# synthetic, the log's). Variants (`sim_plan` mirrors fgmodel._grid's planner line for line, guard on, N 1..3, and
# adds the knobs; with every knob off it gives _grid's 'g3' frames exactly - checked by --selftest):
#   today      adaptive cadence as flown (the log's cadence per frame) on the same physics: fgmodel 't'
#   free       0160 as built ('g3')
#   (a) hold h  partial hold: once N and the told time are settled, hold the frame's start by up to h ms toward the
#              planner's own lead (told - start -> lead: the content step then equals the display step), never past
#              the frame's own deadline. 'clamp' holds min(want, h); 'snap' holds want only when want <= h.
#   (b) dwell D  N only drops after D frames in a row want less (rises at once), the start held toward the lead
#              (no limit): today's level with the planner's prediction.
#   (c) pace q  start pacing: a frame starts no earlier than the one before + the q-quantile of the last 45 frame
#              times (the predicted real-frame interval, not a whole number of periods).
#   (d) ct eps  content-clock display: refresh j shows content j*P - L (L: the 0.98 quantile of the frames' need over
#              4 s, slewed +1 / -0.25 ms per refresh); a real frame is shown as is when it lies within eps ms of that
#              instant, otherwise a synthetic at that instant (one more synthesis per real frame on the GPU queue).
#              Needs a presenter change (arbitrary fraction, a synthetic in a real frame's slot), not the planner alone.
# Metrics, per variant, pooled over stretches (weights: frames / refreshes):
#   fps        real frames per second over the stretches; gain_pct model vs model (variant / today) over the whole
#              log, seconds outside the stretches (1X, short) counted as today in both
#   late       late real frames / min (told variants); repeated refreshes / min (all: lost slots, or ct late refreshes)
#   lat        told - start per real frame p50 / p95 (told variants; ct: L); rlat: display - shown content per refresh
#   frame_sd   sd of (content step - display step) per real frame: fgmodel's step_sd (told variants)
#   step_sd    sd of the shown content's step per refresh; pos_rms: RMS off the running constant-latency line (91
#              refreshes), contract_ct's metrics - the judder of world motion
#   real_share refreshes that show a real frame as is
import json
import math
import os
import pickle
import statistics as st
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fgmodel  # noqa: E402
import fgparse  # noqa: E402
import contract_ct  # noqa: E402

PACE_W = 45


def sim_plan(T, P, tail, gpu_ms, hold_h=0.0, hold_kind='clamp', dwell=0, pace_q=None, extra=0, n_min=1, n_cap=3,
             frames_out=None, hold_ref='lead', today_levels=None):
    """fgmodel._grid's planner (guard on, no cap, hold_one) with the judder knobs. frames_out gets
    (u, told, n, late, done, hold) per frame in ms. hold_ref: what the judder hold aligns to - 'lead' (the planner's
    lead: told - start -> lead) or 'prev' (the frame before's told - start: content step = display step, today's hold
    with the planner's N). today_levels: today's cadence per frame instead of the planner (fgmodel 't')."""
    tail = fgmodel.TAIL_MS if tail is None else tail
    ns = lambda v: int(round(v * 1e6))
    P = ns(P); tail = ns(tail); S = ns(fgmodel.SYNTH_MS); W = ns(fgmodel.LAT_WINDOW_MS); G = ns(gpu_ms)
    Gp = G
    H = ns(hold_h) if hold_h is not None and math.isfinite(hold_h) else (1 << 62)
    pctl = fgmodel.pctl
    cdiv = lambda a, b: -((-a) // b)
    clampn = lambda v: min(max(v, n_min), n_cap)
    Tn = [ns(t) for t in T]
    n_last = 0
    u = 0
    told_prev = None
    u_prev = None
    late = 0
    slots = 0
    lats = []
    steps = []
    known = []
    level = None
    down = 0
    held = 0
    recent = []
    for t in Tn:
        hold = 0
        if pace_q is not None and u_prev is not None and len(recent) >= 5:
            M = pctl(recent[-PACE_W:], pace_q)
            ph = max(0, u_prev + M - u)
            hold += ph
            u += ph
        w = [x for d, x, _ in known if d <= u and u - d <= W]
        q_ahead = max(0, n_last - 1) + (extra if n_last else 0)
        ahead_real = G * q_ahead
        ahead = Gp * q_ahead
        if today_levels is not None:
            lv = today_levels[len(lats)] if len(lats) < len(today_levels) else None
            n = min(max(int(lv), 1), 3) if lv else 3
            told = (told_prev + n * P) if told_prev is not None else u + n * P
            th = max(0, u_prev + n * P - u) if u_prev is not None else 0
            hold += th
            u += th
        elif len(w) >= 5:
            base = pctl(w, fgmodel.LAT_Q) + S - P
            frm = u if told_prev is None else told_prev
            n = cdiv(u + base - frm, P)
            for _ in range(n_cap):
                grown = cdiv(u + base + Gp * (clampn(n) - 1) - frm, P)
                if grown <= n:
                    break
                n = grown
            if told_prev is None:
                n = clampn(n)
                told = u + n * P
            else:
                target = u + base + Gp * (clampn(n) - 1)
                own_q = None
                if n < n_min:
                    own_q = pctl([o for d, _, o in known if d <= u and u - d <= W], fgmodel.LAT_Q) + ahead
                    h1 = max(0, min(told_prev + n_min * P - target - P // 2, told_prev + P - S - u - own_q))
                    hold += h1
                    u += h1
                    n = n_min
                n = min(n, n_cap)
                want_hold = H > 0 or dwell > 0
                if dwell > 0:
                    if level is None or n > level:
                        level = n
                        down = 0
                    elif n < level:
                        down += 1
                        if down >= dwell:
                            level = n
                            down = 0
                    else:
                        down = 0
                    n = level
                told = told_prev + n * P
                if want_hold:
                    if hold_ref == 'prev':
                        want = (u_prev + (told - told_prev)) - u
                    else:
                        want = told - u - (base + Gp * (n - 1))
                    if want > 0:
                        if own_q is None:
                            own_q = pctl([o for d, _, o in known if d <= u and u - d <= W], fgmodel.LAT_Q) + ahead
                        room = told_prev + P - S - u - own_q
                        lim = H if dwell == 0 else (1 << 62)
                        if hold_kind == 'snap' and dwell == 0:
                            x = want if want <= lim else 0
                        else:
                            x = min(want, lim)
                        x = max(0, min(x, room))
                        hold += x
                        u += x
        else:
            n = 3
            told = (told_prev + n * P) if told_prev is not None else u + n * P
        if told_prev is not None:
            slots += n
        done = u + t + tail + ahead_real
        n_last = n
        is_late = False
        if told_prev is not None:
            deadline = told_prev + P - S
            if done > deadline:
                is_late = True
                late += 1
                lost = cdiv(done - deadline, P)
                slots += lost
                told += lost * P
        if u_prev is not None:
            known.append((done, done - u_prev - hold - ahead, done - u - ahead))
            if len(known) > 600:
                del known[:100]
        if frames_out is not None:
            frames_out.append((u / 1e6, told / 1e6, n, is_late, done / 1e6, hold / 1e6))
        lats.append(told - u)
        if told_prev is not None:
            steps.append(((u - u_prev) - (told - told_prev)) / 1e6)
        held += hold
        recent.append(t)
        if len(recent) > 200:
            del recent[:100]
        told_prev = told
        u_prev = u
        u += t
    return {'frames': len(Tn), 'slots': slots, 'elapsed': u / 1e6, 'late': late, 'held': held / 1e6,
            'lat_p50': pctl(lats, 0.5) / 1e6, 'lat_p95': pctl(lats, 0.95) / 1e6,
            'step_sd': st.pstdev(steps) if len(steps) > 1 else 0.0, 'steps': len(steps)}


def display_told(frames, P, place='kN', lq=1.0, lwin=2000.0, eps=0.0):
    """Refreshes of a told schedule, the presenter's slots: the slots i = 1..N' from told_{k-1} + P to told_k (N' with
    a late frame's lost slots) come from the pair (k-1, k).
      kN  slot i shows content u_{k-1} + i / N' (u_k - u_{k-1}): the real frame k at told_k (what OFXR does).
      ct  slot i shows content told_{k-1} + i P - L (content clock), clamped to the pair [u_{k-1}, u_k]; shown as the
          real frame when within eps ms of either end. L: the lq-quantile of the frames' told - start over the last
          lwin ms (known when each frame starts), slewed +SLEW_UP / -SLEW_DOWN ms per refresh. Frame k+1 is never
          needed: the slot at told_k is a synthetic of (k-1, k) close to k, so readiness stays the told chain's.
    A slot whose content lies past u_{k-1} while frame k is not ready (done_k > slot - SYNTH_MS) repeats u_{k-1}.
    Returns (refresh sequence [(display, content)], repeats, real frames shown as is, latency per refresh)."""
    S = fgmodel.SYNTH_MS
    seq = [(frames[0][1], frames[0][0])]
    rep = 0
    real = 1
    L = None
    hist = []
    for k in range(1, len(frames)):
        u0, t0 = frames[k - 1][0], frames[k - 1][1]
        u1, t1, _, _, done1 = frames[k][:5]
        slots = max(1, int(round((t1 - t0) / P)))
        hist.append((u1, t1 - u1))
        if len(hist) > 400:
            del hist[:200]
        if place == 'ct':
            tgt = fgmodel.pctl([lt for uu, lt in hist if u1 - uu <= lwin], lq)
        if place == 'band':
            # the pair's band [lat_k, lat_{k-1} + P], intersected with the next pair's where they overlap (frame k+1
            # has started - its told time is decided - before this pair's first slot is shown)
            lo, hi = t1 - u1, t0 + P - u0
            if k + 1 < len(frames):
                lo2, hi2 = frames[k + 1][1] - frames[k + 1][0], t1 + P - u1
                if max(lo, lo2) <= min(hi, hi2):
                    lo, hi = max(lo, lo2), min(hi, hi2)
            if L is None:
                L = (lo + hi) / 2
            margin = min(lq, (hi - lo) / 2) if hi > lo else 0.0
            tgt = min(max(L, lo + margin), hi - margin) if hi >= lo else (lo + hi) / 2
        for i in range(1, slots + 1):
            d = t0 + i * P
            if place == 'band':
                if tgt > L:
                    L = min(tgt, L + lwin)
                elif tgt < L:
                    L = max(tgt, L - lwin)
                # hard limit of the slot: its content inside the pair
                L = min(max(L, d - u1), d - u0)
                x = d - L
            elif place == 'ct':
                if L is None:
                    L = tgt
                elif tgt > L:
                    L = min(tgt, L + fgmodel.SLEW_UP)
                elif tgt < L:
                    L = max(tgt, L - fgmodel.SLEW_DOWN)
                x = d - L
            else:
                x = u0 + (i / slots) * (u1 - u0)
            if done1 is not None and done1 > d - S and x > u0:
                x = u0
                rep += 1
            else:
                x = min(u1, max(u0, x))
                if x >= u1 - eps:
                    x = u1
                    real += 1
                elif x <= u0 + eps:
                    x = u0
                    real += 1
            seq.append((d, x))
    return seq, rep, real


def display_ct(frames, P, eps, tail=None):
    """Content-clock display over a schedule's frame starts u_k and readiness done_k (fgmodel.simulate_free_display's
    latency rule, slewed), with real frames shown as is within eps ms."""
    S = fgmodel.SYNTH_MS
    u = [f[0] for f in frames]
    done = [f[4] for f in frames]
    n = len(u) - 1
    need = [done[k + 1] - u[k] + S for k in range(n)]
    lat = max(need[:min(n, 30)])
    seq = []
    lats = []
    late = 0
    real = 0
    j_time = u[0] + lat
    k = 0
    known = 0
    prev = None
    while True:
        while known < n and done[known + 1] <= j_time:
            known += 1
        w = [need[x] for x in range(known - 1, -1, -1) if j_time - done[x + 1] <= fgmodel.LAT_WINDOW_MS] if known else []
        want = fgmodel.pctl(w, fgmodel.LAT_Q) if len(w) >= 5 else lat
        if want > lat:
            lat = min(want, lat + fgmodel.SLEW_UP)
        elif want < lat - P / 2:
            lat = max(want, lat - fgmodel.SLEW_DOWN)
        tau = j_time - lat
        if tau >= u[n - 1]:
            break
        while k + 1 < n and u[k + 1] <= tau:
            k += 1
        while k > 0 and u[k] > tau:
            k -= 1
        ready = j_time - S
        if done[k + 1] > ready:
            late += 1
            kk = k
            while kk > 0 and done[kk] > ready:
                kk -= 1
            shown = u[kk]
        elif tau - u[k] <= eps and done[k] <= ready:
            shown = u[k]
            real += 1
        elif u[k + 1] - tau <= eps:
            shown = u[k + 1]
            real += 1
        else:
            shown = tau
        if prev is not None:
            shown = max(shown, prev)
        seq.append((j_time, shown))
        lats.append(lat)
        prev = shown
        j_time += P
    return seq, late, real, lats


VARIANTS = {}


def _v(name, **kw):
    VARIANTS[name] = kw


INF = float('inf')
_v('today', kind='today')
_v('free', kind='plan')
# (a) partial hold toward the planner's lead (first pass) and toward the frame before's latency ('p': today's hold)
for _h in (2, 4, 8):
    _v('a%d' % _h, kind='plan', hold_h=float(_h))
for _h in (1, 2, 3, 4, 6, 8, INF):
    _v('p%g' % _h, kind='plan', hold_h=float(_h), hold_ref='prev')
_v('p3s', kind='plan', hold_h=3.0, hold_ref='prev', hold_kind='snap')
_v('p6s', kind='plan', hold_h=6.0, hold_ref='prev', hold_kind='snap')
# (b) N dwell, full hold to the frame before's latency
for _d in (4, 16, 45):
    _v('b%d' % _d, kind='plan', dwell=_d, hold_ref='prev')
# (c) start pacing, OFXR's k/N display
_v('c0.75', kind='plan', pace_q=0.75)
# (d) free content clock (simulate_free_display's rule: frame k+1 needed, all refreshes on the clock)
for _e in (0.0, 1.0):
    _v('d%g' % _e, kind='plan', display='free', eps=_e, extra=1)
_v('cd1', kind='plan', display='free', eps=1.0, extra=1, pace_q=0.75)
# (e) content clock inside the told chain (slot i of a pair shows told_{k-1} + i P - L)
for _q in (1.0, 0.95, 0.8, 0.5):
    for _e in (0.0, 1.0):
        _v('e%g_%g' % (_q, _e), kind='plan', display='ct', lq=_q, eps=_e, extra=1)
_v('e1_0w4', kind='plan', display='ct', lq=1.0, lwin=4000.0, eps=0.0, extra=1)
_v('e1_0w1', kind='plan', display='ct', lq=1.0, lwin=1000.0, eps=0.0, extra=1)
_v('e1_0nq', kind='plan', display='ct', lq=1.0, eps=0.0, extra=0)
for _h in (2, 4):
    _v('e1_0p%d' % _h, kind='plan', display='ct', lq=1.0, eps=0.0, extra=1, hold_h=float(_h), hold_ref='prev')
_v('e1_0kN_today', kind='today', display='ct', lq=1.0, eps=0.0)
# (f) content clock inside the told chain, band controller: L kept inside [lat_k, lat_{k-1} + P] (and the next
# pair's band), moved only when forced, at most `rate` ms per refresh, `bm` ms inside the band's edges
for _r in (0.25, 0.5, 1.0, 2.0):
    for _m in (0.0, 1.0, 2.0):
        _v('f%g_%g' % (_r, _m), kind='plan', display='band', rate=_r, bm=_m, extra=1)
_v('f0.5_1e1', kind='plan', display='band', rate=0.5, bm=1.0, eps=1.0, extra=1)
for _h in (1, 2, 3, 4):
    _v('f0.5_1p%d' % _h, kind='plan', display='band', rate=0.5, bm=1.0, extra=1, hold_h=float(_h), hold_ref='prev')
_v('f0.5_1today', kind='today', display='band', rate=0.5, bm=1.0)


def run_variant(name, T, n_log, P, tail, gpu):
    spec = VARIANTS[name]
    frames = []
    g = sim_plan(T, P, tail, gpu, hold_h=spec.get('hold_h', 0.0), hold_kind=spec.get('hold_kind', 'clamp'),
                 dwell=spec.get('dwell', 0), pace_q=spec.get('pace_q'), extra=spec.get('extra', 0),
                 frames_out=frames, hold_ref=spec.get('hold_ref', 'lead'),
                 today_levels=n_log if spec['kind'] == 'today' else None)
    out = {'frames': g['frames'], 'elapsed': g['elapsed'], 'late': g['late'], 'steps': g['steps']}
    if spec.get('display') == 'free':
        seq, late_r, real, lats = display_ct(frames, P, spec['eps'])
        out.update({'repeat': late_r, 'real': real, 'lat_list': lats, 'frame_sd': None, 'told': False})
    else:
        place = spec.get('display', 'kN')
        if place == 'band':
            seq, rep, real = display_told(frames, P, 'band', spec['bm'], spec['rate'], spec.get('eps', 0.0))
        else:
            seq, rep, real = display_told(frames, P, place, spec.get('lq', 1.0), spec.get('lwin', 2000.0),
                                          spec.get('eps', 0.0))
        out.update({'repeat': rep, 'real': real, 'lat_list': [f[1] - f[0] for f in frames],
                    'frame_sd': g['step_sd'] if place == 'kN' else None, 'told': True})
    steps, dev = contract_ct.metrics(seq)
    out['refreshes'] = len(seq)
    out['rlat'] = [d - x for d, x in seq]
    out['steps_list'] = steps
    out['dev'] = dev
    return out


class Pool_:
    """Pooled metrics of one variant."""

    def __init__(self):
        self.frames = 0; self.elapsed = 0.0; self.late = 0; self.repeat = 0; self.real = 0; self.refreshes = 0
        self.fsd = [0.0, 0]; self.ssq = [0.0, 0]; self.psq = [0.0, 0]; self.lat = []; self.rlat = []

    def add(self, r):
        self.frames += r['frames']; self.elapsed += r['elapsed']; self.late += r['late'] if r['told'] else 0
        self.repeat += r['repeat']; self.real += r['real']; self.refreshes += r['refreshes']
        if r['frame_sd'] is not None:
            self.fsd[0] += r['frame_sd'] ** 2 * r['steps']; self.fsd[1] += r['steps']
        s = r['steps_list']
        if len(s) > 1:
            m = sum(s) / len(s)
            self.ssq[0] += sum((x - m) ** 2 for x in s); self.ssq[1] += len(s)
        self.psq[0] += sum(x * x for x in r['dev']); self.psq[1] += len(r['dev'])
        # latency samples thinned to every 4th (memory)
        self.lat.extend(r['lat_list'][::4]); self.rlat.extend(r['rlat'][::4])


def per_log(args):
    label, path, cache, margin, serial, names = args
    fgmodel.MARGIN_FRAC = margin
    fgmodel.SERIAL = serial
    parsed = None
    cp = None
    if cache:
        cp = os.path.join(cache, label.replace('/', '_') + '.pkl')
        if os.path.exists(cp):
            with open(cp, 'rb') as fh:
                parsed = pickle.load(fh)
    if parsed is None:
        parsed = fgparse.parse(path)
        if cp:
            with open(cp, 'wb') as fh:
                pickle.dump(parsed, fh)
    res = fgmodel.analyse(*parsed)
    if not res or len(res['rows']) < 20:
        return label, None
    P = res['P']
    secs_total = len(res['rows'])
    # seconds and today's real frames inside / outside the stretches (step0's split)
    stretch_list = contract_ct.stretches(res)
    in_secs = 0
    in_r0 = 0.0
    prev_t = None
    cur = []
    groups = []
    for r in res['rows']:
        if prev_t is not None and r['t'] - prev_t > 1500:
            groups.append(cur); cur = []
        prev_t = r['t']
        if r['free_raw'] >= 1000.0 / P - 0.5:
            groups.append(cur); cur = []
            continue
        cur.append(r)
    groups.append(cur)
    for g in groups:
        if sum(len(r['T']) for r in g) > 40:
            in_secs += len(g); in_r0 += sum(r['r0'] for r in g)
    out_r0 = sum(r['r0'] for r in res['rows']) - in_r0
    out_secs = secs_total - in_secs
    pools = {}
    for name in names:
        pl = Pool_()
        for T, n in stretch_list:
            pl.add(run_variant(name, T, n, P, fgmodel.TAIL_MS, res['s_cost']))
        pools[name] = pl
    return label, {'P': P, 'secs': secs_total, 'in_secs': in_secs, 'out_r0': out_r0, 'out_secs': out_secs,
                   'pools': pools}


def summarise(results, names):
    table = {}
    secs = sum(r['secs'] for r in results)
    for name in names:
        fps_var = 0.0; fps_today = 0.0
        tot = Pool_()
        for r in results:
            pv = r['pools'][name]; pt = r['pools']['today']
            if pv.elapsed <= 0 or pt.elapsed <= 0:
                continue
            fv = 1000.0 * pv.frames / pv.elapsed; ft = 1000.0 * pt.frames / pt.elapsed
            fps_var += fv * r['in_secs'] + r['out_r0']; fps_today += ft * r['in_secs'] + r['out_r0']
            tot.frames += pv.frames; tot.elapsed += pv.elapsed; tot.late += pv.late; tot.repeat += pv.repeat
            tot.real += pv.real; tot.refreshes += pv.refreshes
            for a, b in ((tot.fsd, pv.fsd), (tot.ssq, pv.ssq), (tot.psq, pv.psq)):
                a[0] += b[0]; a[1] += b[1]
            tot.lat.extend(pv.lat); tot.rlat.extend(pv.rlat)
        told = VARIANTS[name].get('display') != 'free'
        table[name] = {
            'gain_pct': 100.0 * (fps_var / fps_today - 1.0) if fps_today else None,
            'fps_stretch': 1000.0 * tot.frames / tot.elapsed if tot.elapsed else None,
            'late_per_min': 60.0 * tot.late / secs if told else None,
            'repeat_per_min': 60.0 * tot.repeat / secs,
            'lat_p50': fgmodel.pctl(tot.lat, 0.5), 'lat_p95': fgmodel.pctl(tot.lat, 0.95),
            'rlat_p50': fgmodel.pctl(tot.rlat, 0.5), 'rlat_p95': fgmodel.pctl(tot.rlat, 0.95),
            'frame_sd': (tot.fsd[0] / tot.fsd[1]) ** 0.5 if tot.fsd[1] else None,
            'step_sd': (tot.ssq[0] / tot.ssq[1]) ** 0.5 if tot.ssq[1] else None,
            'pos_rms': (tot.psq[0] / tot.psq[1]) ** 0.5 if tot.psq[1] else None,
            'real_share': tot.real / tot.refreshes if tot.refreshes else None,
        }
    return table


def pareto(table, x='gain_pct', ys=('step_sd', 'pos_rms')):
    """Variants no other variant beats on gain (higher) and on every judder metric (lower)."""
    front = []
    for a, ta in table.items():
        dominated = False
        for b, tb in table.items():
            if a == b:
                continue
            ge = tb[x] >= ta[x] and all(tb[y] <= ta[y] for y in ys)
            gt = tb[x] > ta[x] or any(tb[y] < ta[y] for y in ys)
            if ge and gt:
                dominated = True
                break
        if not dominated:
            front.append(a)
    return front


def selftest(path_items):
    """sim_plan with every knob off against fgmodel._grid 'g3' (guard, N <= 3) on every stretch: identical frames."""
    bad = total = 0
    for label, path in path_items:
        res = fgmodel.analyse(*fgparse.parse(path))
        if not res:
            continue
        for T, n in contract_ct.stretches(res):
            a, b = [], []
            fgmodel.simulate_grid(T, res['P'], None, n_cap=3, gpu_ms=res['s_cost'], guard=True, frames_out=a)
            sim_plan(T, res['P'], None, res['s_cost'], frames_out=b)
            c, d = [], []
            fgmodel.simulate_grid(T, res['P'], None, gpu_ms=res['s_cost'], today_levels=n, frames_out=c)
            sim_plan(T, res['P'], None, res['s_cost'], frames_out=d, today_levels=n)
            total += len(a) + len(c)
            bad += sum(1 for x, y in zip(a, b) if x != y[:4]) + abs(len(a) - len(b))
            bad += sum(1 for x, y in zip(c, d) if x != y[:4]) + abs(len(c) - len(d))
    print(f'selftest: {total} frames, {bad} differ from fgmodel g3 / t')
    return bad == 0


def main(argv):
    out_path = argv[0]
    margin = fgmodel.MARGIN_FRAC
    serial = False
    jobs = 1
    cache = None
    names = list(VARIANTS)
    items = []
    for a in argv[1:]:
        if a.startswith('--margin='):
            margin = float(a.split('=', 1)[1])
        elif a == '--serial':
            serial = True
        elif a.startswith('--jobs='):
            jobs = int(a.split('=', 1)[1])
        elif a.startswith('--cache='):
            cache = a.split('=', 1)[1]
        elif a.startswith('--variants='):
            names = ['today'] + [x for x in a.split('=', 1)[1].split(',') if x and x != 'today']
        elif a.startswith('@'):
            with open(a[1:], encoding='utf-8') as fh:
                items += [ln.strip().split('=', 1) for ln in fh if '=' in ln and not ln.startswith('#')]
        elif a == '--selftest':
            pass
        else:
            items.append(a.split('=', 1))
    if '--selftest' in argv:
        fgmodel.MARGIN_FRAC = margin
        return 0 if selftest(items) else 1
    if cache:
        os.makedirs(cache, exist_ok=True)
    work = [(lab, p, cache, margin, serial, names) for lab, p in items]
    if jobs > 1:
        import multiprocessing as mp
        with mp.Pool(jobs) as pool:
            outs = pool.map(per_log, work, chunksize=1)
    else:
        outs = [per_log(w) for w in work]
    results = [r for _, r in outs if r]
    table = summarise(results, names)
    front = pareto(table)
    t0 = table['today']
    print(f"{len(results)} logs, {sum(r['secs'] for r in results)} s, margin {margin}, serial {serial}")
    print(f"{'variant':10s} {'gain%':>6s} {'late/m':>6s} {'rep/m':>6s} {'lat50':>6s} {'lat95':>6s} {'rlat50':>6s} "
          f"{'rlat95':>6s} {'frmSD':>6s} {'stepSD':>6s} {'posRMS':>6s} {'real':>5s}")
    f = lambda v, w=6, p=1: (f'{v:{w}.{p}f}' if v is not None else ' ' * (w - 1) + '-')
    for name, t in table.items():
        print(f"{name:10s} {f(t['gain_pct'])} {f(t['late_per_min'])} {f(t['repeat_per_min'])} {f(t['lat_p50'])} "
              f"{f(t['lat_p95'])} {f(t['rlat_p50'])} {f(t['rlat_p95'])} {f(t['frame_sd'], p=2)} {f(t['step_sd'], p=2)} "
              f"{f(t['pos_rms'], p=2)} {f(t['real_share'], 5, 2)}{'  *' if name in front else ''}")
    print('* Pareto front (gain vs step_sd and pos_rms); today: step_sd %.2f pos_rms %.2f frame_sd %.2f' %
          (t0['step_sd'], t0['pos_rms'], t0['frame_sd']))
    with open(out_path, 'w', encoding='utf-8') as fh:
        json.dump({'margin': margin, 'serial': serial, 'logs': [lab for lab, r in outs if r], 'table': table,
                   'pareto': front}, fh, indent=1)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
