# fgmodel: A2 step 0 - replay an OFXR flight log's measured DCS work through three presenter schedules:
#   today  the integer cadence as flown (measured, not simulated: real frames, cadences, repeats from the log),
#          plus a simulated check of the late rule used below (calibrates the GPU tail),
#   free   (a) DCS unheld, one synthetic per refresh at the fraction of its content time,
#   short  (b) declared cadence per frame in {1, 2, 3, 4} (4 added), synthetics at k/N; no free running.
#
# Evidence per DCS frame (fgparse): its CPU time c_i (interval less the layer's holds), anchored per second to OFXR's
# own CPU p90 (adaptive_throughput result=1 a; fgparse leaves the layer's own CPU inside xrEndFrame out).
# GPU per frame is known only per second: the process's busiest-engine load x the mean frame interval (mean busy time
# per DCS frame, the layer's synthesis and copies included), or (pessimistic) OFXR's GPU p90 (result=1 b).
# The layer's GPU per DCS frame (result=2 b: synthesis shader work and copies) is moved from "per DCS frame" to
# "per refresh" in the free schedule; other processes' GPU (adapter load less the process's) stays per refresh.
#
# Free schedule, per frame:  T_i = max(c_i, Tgpu)   Tgpu = g_app * P / (P - s - other - margin)
#   g_app = G - L (DCS's own GPU per frame), s = L / (N - 1) (layer GPU per synthetic; all of L charged to synthesis,
#   which is pessimistic), other = (adapter load - process load) * P, margin = GPU headroom kept per refresh.
#   A frame with T_i <= P is shown at 1X (real every refresh) as today.
# Display of the free schedule: content time shown at refresh j is j*P - Lat; it interpolates real frames k, k+1 with
#   u_k <= j*P - Lat < u_{k+1}; refresh j is late if frame k+1 is not done (u_{k+1} + c_{k+1} + tail) by j*P - S.
#   Lat follows the need: raised at once to the window's p98 need, lowered after 2 s below it (each change = 1 step).
# Short schedule: N_i = the smallest of 1..4 with the predicted work (p90 over the last 0.5 s of max(c, Tgpu_today))
#   <= up * N * P; late if c_i + tail > N_i * P (then one slot lost, as today).
import bisect
import math
import statistics as st

TAIL_MS = 3.0        # GPU work after the CPU's last submit, plus hand-over; calibrated by today's late rule (calibrate())
SYNTH_MS = 2.0       # S: a synthetic must be ready this long before its refresh (synthesis + hand-over)
MARGIN_FRAC = 0.10   # GPU headroom kept per refresh for the compositor / synthesis jitter (free schedule)
SYNTH_WORK = 1.0     # synthesis GPU work under contention, x the measured (slots.py; 1: step 0 as built)
UP = 0.95
SCENE_GUARD_MS = 3000.0


def pctl(xs, q):
    if not xs:
        return None
    xs = sorted(xs)
    return xs[min(len(xs) - 1, max(0, int(math.ceil(q * len(xs))) - 1))]


def seconds_view(frames, seconds, meta):
    """Per usable second: its frames (anchored CPU), today's numbers and the GPU split."""
    P = meta['period']
    ts = [f['t'] for f in frames]
    gaps = meta['gaps']
    out = []
    prev_t = None
    for s in seconds:
        t = s['t']
        t0 = prev_t if prev_t is not None and t - prev_t < 1500 else t - 1000
        prev_t = t
        if not s.get('cpu90') or not s.get('gpu90') or s.get('load') is None or 'layer_gpu' not in s:
            continue
        if any(abs(t - g) < SCENE_GUARD_MS or (g > t0 - SCENE_GUARD_MS and g < t + SCENE_GUARD_MS) for g in gaps):
            continue
        i0 = bisect.bisect_right(ts, t0)
        i1 = bisect.bisect_right(ts, t)
        fs = [f for f in frames[i0:i1] if f['cpu'] is not None and f.get('iv', 1e9) < 250]
        if len(fs) < 5:
            continue
        span = (fs[-1]['t'] - frames[i0 - 1]['t']) if i0 > 0 else None
        if not span or span <= 0:
            continue
        r0 = 1000.0 * len(fs) / span                       # real frames per second today
        mine90 = pctl([f['cpu'] for f in fs], 0.9)
        shift = s['cpu90'] - mine90
        cpu = [max(0.0, f['cpu'] + shift) for f in fs]
        ns = [f['n'] for f in fs if f['n']]
        nbar = (sum(ns) / len(ns)) if ns else 2.0
        tmean = span / len(fs)
        G = s['load'] * tmean                              # mean busy time per DCS frame (process)
        L = s['layer_gpu']
        other = max(0.0, s.get('adapter_load', s['load']) - s['load']) * P
        out.append({'t': t, 'r0': r0, 'cpu': cpu, 'n': [f['n'] for f in fs], 'nbar': nbar, 'G': G, 'G90': s['gpu90'],
                    'L': L, 'other': other, 'sub': s.get('sub'), 'late': s.get('late'), 'lv': s.get('lv'),
                    'vram': s.get('vram'), 'cpu90': s['cpu90'], 'load': s['load'], 'adapter_load': s.get('adapter_load'),
                    'iv': [f['iv'] for f in fs]})
    return out


def synth_cost(view):
    """Layer GPU per synthetic (ms): median over seconds with synthesis of L / (N - 1)."""
    xs = [v['L'] / (v['nbar'] - 1.0) for v in view if v['nbar'] > 1.3 and v['L'] > 0]
    return st.median(xs) if xs else 0.4


GPU_JITTER = True
SERIAL = False      # frame period = max(c + tail, GPU) (frame start -> GPU end is the critical path) instead of max(c, GPU)   # per-frame GPU varies around the second's mean so that its p90 matches OFXR's GPU p90


def _lognormal_sigma(ratio):
    """sigma of a mean-1 lognormal whose p90 is `ratio` (>= 1)."""
    if ratio <= 1.0:
        return 0.0
    lo, hi = 0.0, 2.0
    for _ in range(50):
        mid = (lo + hi) / 2
        if math.exp(-mid * mid / 2 + 1.2816 * mid) < ratio:
            lo = mid
        else:
            hi = mid
    return lo


def free_frames(v, P, s_cost, use_p90=False, seed=0):
    """Frame times of the free schedule for one second's frames, and the second's mean GPU-bound time."""
    G = v['G90'] if use_p90 else v['G']
    g_app = max(0.0, G - v['L'])
    avail = P - s_cost * SYNTH_WORK - v['other'] - MARGIN_FRAC * P
    tgpu = g_app * P / avail if avail > 0.5 else float('inf')
    if not GPU_JITTER or use_p90 or not math.isfinite(tgpu):
        return [max(c + (TAIL_MS if SERIAL else 0.0), tgpu) for c in v['cpu']], tgpu
    sigma = _lognormal_sigma(min(2.0, v['G90'] / v['G'])) if v['G'] > 0 else 0.0
    rng = __import__('random').Random(int(v['t']) ^ seed)
    out = []
    for c in v['cpu']:
        r = math.exp(rng.gauss(-sigma * sigma / 2, sigma)) if sigma > 0 else 1.0
        out.append(max(c + (TAIL_MS if SERIAL else 0.0), tgpu * r))
    return out, tgpu


def free_second(v, P, s_cost, use_p90=False):
    T, tgpu = free_frames(v, P, s_cost, use_p90)
    tm = sum(T) / len(T)
    if tm <= P * 1.0:
        return 1000.0 / P, tgpu, T
    return 1000.0 / tm, tgpu, T


SLEW_UP = 1.0      # ms of latency added per refresh at most (the content clock runs 9 % slow while it rises)
SLEW_DOWN = 0.25   # ms taken off per refresh at most
LAT_WINDOW_MS = 4000.0
LAT_Q = 0.98


def simulate_free_display(T, cpu, P, tail=None, policy='slew'):
    """Display of the free schedule over one stretch of frames (T: frame times, cpu: their CPU times).

    The content time shown at refresh j is tau_j = j*P - lat. Frame k (started at u_k) is ready at
    done_k = u_k + cpu_k + tail. Refresh j interpolates frames k, k+1 around tau_j and is late when done_{k+1} >
    j*P - SYNTH_MS (it then shows the newest content it can: a repeat-like step). lat follows LAT_Q of the need
    (done_{k+1} - u_k + SYNTH_MS) over the frames completed in the last LAT_WINDOW_MS (causal: only frames already
    done are known). policy 'jump': lat moves at once (a content-time step per change); 'slew': lat moves at most
    SLEW_UP / SLEW_DOWN ms per refresh (no step; the content clock runs slightly slow or fast instead).
    Returns counts, the fraction histogram, latency percentiles and the sd of the content-time step per refresh."""
    tail = TAIL_MS if tail is None else tail
    u = [0.0]
    for x in T:
        u.append(u[-1] + x)
    n = len(T)
    done = [u[k] + cpu[min(k, n - 1)] + tail for k in range(n + 1)]
    need = [done[k + 1] - u[k] + SYNTH_MS for k in range(n)]
    lat = max(need[:min(n, 30)])
    lat_changes = 0
    hist = [0] * 10
    late = 0
    real_shown = 0
    refreshes = 0
    lat_hist = []
    steps = []
    j_time = u[0] + lat
    k = 0
    known = 0          # frames whose need is known (done_{k+1} <= now)
    prev_shown = None
    while True:
        while known < n and done[known + 1] <= j_time:
            known += 1
        w = [need[x] for x in range(known - 1, -1, -1) if j_time - done[x + 1] <= LAT_WINDOW_MS] if known else []
        want = pctl(w, LAT_Q) if len(w) >= 5 else lat
        if policy == 'jump':
            if abs(want - lat) > 0.5:
                lat_changes += 1
                lat = want
        else:
            if want > lat:
                lat = min(want, lat + SLEW_UP)
            elif want < lat - P / 2:
                lat = max(want, lat - SLEW_DOWN)
        tau = j_time - lat
        if tau >= u[n - 1]:
            break
        while k + 1 < n and u[k + 1] <= tau:
            k += 1
        while k > 0 and u[k] > tau:
            k -= 1
        refreshes += 1
        lat_hist.append(lat)
        if done[k + 1] > j_time - SYNTH_MS:
            late += 1
            # show the newest content possible: the last frame that is ready (held)
            kk = k
            while kk > 0 and done[kk] > j_time - SYNTH_MS:
                kk -= 1
            shown = u[kk]
        else:
            shown = tau
            f = (tau - u[k]) / (u[k + 1] - u[k]) if u[k + 1] > u[k] else 0.0
            if f < 0.05 or f > 0.95:
                real_shown += 1
            hist[min(9, int(f * 10))] += 1
        if prev_shown is not None:
            steps.append(max(0.0, shown - prev_shown))
        prev_shown = max(shown, prev_shown) if prev_shown is not None else shown
        j_time += P
    sd = None
    if len(steps) > 2:
        m = sum(steps) / len(steps)
        sd = (sum((x - m) ** 2 for x in steps) / (len(steps) - 1)) ** 0.5
    return {'refreshes': refreshes, 'late': late, 'real_shown': real_shown, 'hist': hist,
            'lat_changes': lat_changes, 'lat_p50': pctl(lat_hist, 0.5), 'lat_p95': pctl(lat_hist, 0.95),
            'step_sd': sd, 'steps': len(steps)}


def simulate_grid(T, P, tail=None, n_cap=4, hold_one=True, n_min=1, default_frames=3, trace=None, cap_ms=0.0,
                  gpu_ms=0.0, guard=False, today_levels=None, frames_out=None, fallback_late=0,
                  late_window_ms=2000.0, fallback_hold_ms=30000.0):
    return _grid(T, P, tail, n_cap, hold_one, n_min, default_frames, trace, cap_ms, gpu_ms, guard, today_levels,
                 frames_out, fallback_late, late_window_ms, fallback_hold_ms)


def _grid(T, P, tail, n_cap, hold_one, n_min, default_frames, trace, cap_ms=0.0, gpu_ms=0.0, guard=False,
          today_levels=None, frames_out=None, fallback_late=0, late_window_ms=2000.0, fallback_hold_ms=30000.0):
    """(a') Free running on the refresh grid - the rule of OFXR's free cadence (patch 0160, free_cadence.hpp), mirrored
    here line for line so that replay_free.cpp (the C++ planner on the same frames) gives the same decisions.

    DCS is released as soon as its frame ends (frame k starts - waits - at u_k, takes T_k, is ready at
    done_k = u_k + T_k + tail). Real frames are shown at their told refresh (their own content time), the N - 1
    refreshes between two told times show synthetics at k/N. The synthetics between frames k-1 and k need frame k and
    take the refreshes right after frame k-1's, so frame k is late when done_k > told_{k-1} + P - SYNTH_MS; the
    presenter then loses slots and everything told after shifts by them (as today).
    told_k (decided when frame k starts): lead = LAT_Q of (done_{j+1} - u_j - hold_{j+1}) over the samples known (done <= u_k) in
    the last LAT_WINDOW_MS, + SYNTH_MS - P; target = u_k + lead; N = ceil((target - told_{k-1}) / P) within
    [n_min, n_cap] (under n_min DCS waits told_{k-1} + n_min * P - target - P/2 if hold_one); told_k = told_{k-1} + N * P.
    With fewer than 5 samples: N = default_frames (adaptive cadence's own level in the layer).
    cap_ms (`[ofxr] max_extra_latency_ms`, 0 none): a planned frame whose told time lies more than cap_ms past
    adaptive cadence's own time for it, u_k + (default_frames - 1) * P + own_q + SYNTH_MS (own_q: the LAT_Q of the
    frames' own need, done - their own start; u_k before the planner's hold), is handed back: N = default_frames,
    told_{k-1} + N * P, and today's hold, modelled as a start no earlier than u_{k-1} + N * P.
    gpu_ms (GPU time of one synthetic): the n_{k-1} - 1 synthetics between frames k-1 and k are queued ahead of frame
    k+1's GPU work and delay its readiness by (n_{k-1} - 1) * gpu_ms (the physics, guard or not). guard (the planner's
    GPU-queue guard, `[ofxr] free_cadence_synthesis_us`): samples net of the synthesis queued ahead of their own frame,
    the lead adds back (N - 1) * gpu_ms for the N it picks (the smallest N that leaves room for it), own need adds the
    synthesis ahead of the frame itself.
    today_levels (one cadence per frame, the log's): today on the same physics - N = the frame's logged cadence (1..3),
    told_{k-1} + N * P, and adaptive cadence's hold (a start no earlier than u_{k-1} + N * P); no planner.
    step_sd: the sd of (u_k - u_{k-1}) - (told_k - told_{k-1}) in ms, the content time against the shown time per
    real frame (judder), same metric for every variant.
    fallback_late (`Config::fallback_late`, 0: none, the model's default): the planner's fallback. Each frame, before
    its decision at u_k (before any hold), the slots the frame before lost are noted as late at u_k - only while the
    planner is active (it was after the frame before's decision; DCS Control 0212: adaptive cadence's own late frames
    before it engages, and those while it is fallen back, never count). fallback_late or more within late_window_ms
    (at most the last 64): not active (default_frames) for fallback_hold_ms, late frames forgotten; then it resumes.
    Returns real frames, DCS's elapsed time (holds included; a late frame does not hold DCS), slots, the N histogram,
    late count, latency percentiles (frame start to told display). `trace` (a list) gets (N, late) per frame."""
    # Integer nanoseconds, as the planner: the decisions then match replay_free.exe exactly (float ms drift by
    # fractions of a nanosecond per period and flip ceilings on constant sequences).
    tail = TAIL_MS if tail is None else tail
    ns = lambda v: int(round(v * 1e6))
    P_ms = P
    P = ns(P); tail = ns(tail); S = ns(SYNTH_MS); W = ns(LAT_WINDOW_MS); cap = ns(cap_ms); G = ns(gpu_ms)
    Gp = G if guard else 0     # what the planner counts
    n_last = 0                 # N of the frame before (synthetics it queued ahead of this frame: n_last - 1)
    capped = 0
    T = [ns(t) for t in T]
    cdiv = lambda a, b: -((-a) // b)
    u = 0
    told_prev = None
    u_prev = None
    hist = {}
    late = 0
    slots = 0
    lats = []
    steps = []
    known = []    # (time the sample is known, sample = done_k - u_{k-1} - hold_k)
    FB_W = ns(late_window_ms); FB_H = ns(fallback_hold_ms)
    late_at = []          # the planner's late ring (0212: noted only while active), at most 64
    fb_until = 0          # fallen back until (0: not)
    fb_active = False     # the planner's active_ after the decision before
    lost_prev = 0         # the slots the frame before lost
    for t in T:
        w = [x for d, x, _ in known if d <= u and u - d <= W]
        planner_on = len(w) >= 5
        if fallback_late > 0:
            if lost_prev > 0 and fb_active:
                late_at.extend([u] * lost_prev)
                del late_at[:-64]
            late_n = sum(1 for x in late_at if x <= u and u - x <= FB_W)
            fallen = False
            if fb_until > u:
                fallen = True
            else:
                fb_until = 0
                if late_n >= fallback_late:
                    fb_until = u + FB_H
                    late_at = []
                    fallen = True
            planner_on = planner_on and not fallen
            fb_active = planner_on
        hold = 0
        ahead_real = G * max(0, n_last - 1)     # delays this frame's readiness
        ahead = Gp * max(0, n_last - 1)         # what the planner counts for it
        clampn = lambda v: min(max(v, n_min), n_cap)
        if today_levels is not None:
            lv = today_levels[len(lats)] if len(lats) < len(today_levels) else None
            n = min(max(int(lv), 1), 3) if lv else default_frames
            told = (told_prev + n * P) if told_prev is not None else u + n * P
            hold = max(0, u_prev + n * P - u) if u_prev is not None else 0
            u += hold
        elif planner_on:
            base = pctl(w, LAT_Q) + S - P
            frm = u if told_prev is None else told_prev
            n = cdiv(u + base - frm, P)
            if Gp > 0:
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
                if n < n_min:
                    if hold_one:
                        own_q = pctl([o for d, _, o in known if d <= u and u - d <= W], LAT_Q) + ahead
                        # half a period short of the edge, and never past this frame's own deadline
                        hold = max(0, min(told_prev + n_min * P - target - P // 2, told_prev + P - S - u - own_q))
                        u += hold
                    n = n_min
                n = min(n, n_cap)
                told = told_prev + n * P
            if cap > 0 and told - (u - hold) - (default_frames - 1) * P - ahead -                     pctl([o for d, _, o in known if d <= u - hold and u - hold - d <= W], LAT_Q) - S > cap:
                u -= hold
                n = default_frames
                told = (told_prev + n * P) if told_prev is not None else u + n * P
                hold = max(0, u_prev + n * P - u) if u_prev is not None else 0
                u += hold
                capped += 1
        else:
            n = default_frames
            told = (told_prev + n * P) if told_prev is not None else u + n * P
        if told_prev is not None:
            hist[n] = hist.get(n, 0) + 1
            slots += n
        done = u + t + tail + ahead_real
        n_last = n
        is_late = False
        lost_prev = 0
        if told_prev is not None:
            deadline = told_prev + P - S
            if done > deadline:
                is_late = True
                late += 1
                lost = cdiv(done - deadline, P)
                lost_prev = lost
                slots += lost
                told += lost * P
        if u_prev is not None:
            known.append((done, done - u_prev - hold - ahead, done - u - ahead))   # less the planner's own hold of this frame; own
            if len(known) > 600:
                del known[:100]
        if trace is not None:
            trace.append((n, 1 if is_late else 0))
        if frames_out is not None:   # contract_ct.py: frame start (content time), told display time, N, late (ms)
            frames_out.append((u / 1e6, told / 1e6, n, is_late))
        lats.append(told - u)
        if told_prev is not None:
            steps.append(((u - u_prev) - (told - told_prev)) / 1e6)
        told_prev = told
        u_prev = u
        u += t
    return {'frames': len(T), 'slots': slots, 'elapsed': u / 1e6, 'hist': hist, 'late': late, 'capped': capped,
            'lat_p50': pctl(lats, 0.5) / 1e6, 'lat_p95': pctl(lats, 0.95) / 1e6,
            'step_sd': st.pstdev(steps) if len(steps) > 1 else 0.0, 'steps': len(steps)}


def today_late_check(v, P, tail):
    """Today's late rule applied to the frames as flown: c_i + tail > n_i * P. (Calibration against the log.)"""
    late = 0
    for c, n in zip(v['cpu'], v['n']):
        if n and c + tail > n * P:
            late += 1
    return late


def today_second(v, P, tail=None):
    """Today's schedule re-timed from the evidence: each frame holds its logged cadence n_i, one slot more when late
    (c_i + tail > n_i * P). Real fps and late count; compared with the log (r0, adaptive_throughput 6 late)."""
    tail = TAIL_MS if tail is None else tail
    slots = 0
    late = 0
    for c, n in zip(v['cpu'], v['n']):
        n = n or 2
        if c + tail > n * P:
            late += 1
            slots += int(math.ceil((c + tail) / P))
        else:
            slots += n
    return 1000.0 * len(v['cpu']) / (slots * P), late


def short_second(v, P, history, tail=None, lookback=8):
    """(b) Declared 3/4: today's cadence per frame, but a frame of 3 is declared 4 when the work predicted for it (p90
    of the last `lookback` frames' c + tail) does not fit three periods. Late as today_second."""
    tail = TAIL_MS if tail is None else tail
    slots = 0
    late = 0
    ns = []
    for c, n in zip(v['cpu'], v['n']):
        n = n or 2
        if n == 3 and len(history) >= 4 and pctl(history[-lookback:], 0.9) > 3 * P:
            n = 4
        history.append(c + tail)
        if len(history) > 64:
            del history[0]
        ns.append(n)
        if c + tail > n * P:
            late += 1
            slots += int(math.ceil((c + tail) / P))
        else:
            slots += n
    return 1000.0 * len(v['cpu']) / (slots * P), late, ns


def analyse(frames, seconds, meta, use_p90=False):
    P = meta['period']
    view = seconds_view(frames, seconds, meta)
    if not view:
        return None
    s_cost = synth_cost(view)
    rows = []
    hist_short = []
    for v in view:
        f_fps, tgpu, T = free_second(v, P, s_cost, use_p90)
        s_fps, s_late, s_ns = short_second(v, P, hist_short)
        t_fps, t_late = today_second(v, P)
        rows.append({'t': v['t'], 'r0': v['r0'], 'free': max(f_fps, v['r0']) if v['r0'] > 80 else f_fps,
                     'free_raw': f_fps, 'tgpu': tgpu, 'cpu_mean': sum(v['cpu']) / len(v['cpu']),
                     'nbar': v['nbar'], 'short': s_fps, 'short_late': s_late, 'short_n': s_ns,
                     'today_model': t_fps, 'today_model_late': t_late,
                     'repeat': (v['sub'] or {}).get('repeat'), 'lv_late': (v['lv'] or {}).get('late'),
                     'gpu_load': v['load'], 'adapter_load': v['adapter_load'], 'G': v['G'], 'G90': v['G90'],
                     'L': v['L'], 'other': v['other'], 'vram': v['vram'], 'T': T, 'cpu': v['cpu'], 'n': v['n'],
                     'iv': v['iv']})
    return {'P': P, 's_cost': s_cost, 'rows': rows, 'path': meta['path']}


def calibrate(results, tails=(0.0, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 8.0)):
    """Tail that makes the late rule reproduce the logged late frames (adaptive_throughput 6 'late') best."""
    best = None
    for tail in tails:
        pred = 0
        logged = 0
        for r in results:
            for row in r['rows']:
                if row['lv_late'] is None:
                    continue
                v = {'cpu': row['cpu'], 'n': row['n']}
                pred += today_late_check(v, r['P'], tail)
                logged += row['lv_late']
        err = abs(pred - logged) / max(1, logged)
        if best is None or err < best[1]:
            best = (tail, err, pred, logged)
    return best
