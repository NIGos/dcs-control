# contract_ct: does a frame's TRUE content time make free cadence (A2, OFXR 0160) smoother? Model only, read only.
#
# py -3 -I contract_ct.py <out.json> <label=OFXR flight log>|@<list file> ... [--margin=F] [--serial]
#
# Built on the A2 model (fgmodel.py, fgparse.py; the same stretches as step0.py): each stretch of a flight log is run
# through the planner of the built free cadence (N <= 3, synthesis queued, GPU-queue guard: step0's 'g3') and through
# today's integer cadence on the same physics (step0's 't'); fgmodel._grid's frames_out gives every real frame's start
# u_k (when DCS sampled its frame) and its told display time t_k. Then the refreshes are laid out: the real frame k at
# t_k, the N - 1 synthetics between frames k-1 and k at t_{k-1} + i P, each showing content at
#   x = c_{k-1} + f * (c_k - c_{k-1})
# with f from one of three placements:
#   kN      f = i / N: what OFXR does today (0057: by the display times; on the refresh grid that is i / N)
#   ct      0039's rule on a content clock (`[ofxr] slot_content_time`, removed in 0057): target = t_{k-1} + i P - L,
#           L the median of (t - c) over the last 32 real frames, f = (target - c_{k-1}) / (c_k - c_{k-1}) held to
#           i / N +- 0.5 / N, rejected (-> i / N) beyond +- 1 / N
#   ct_free the same target, f only clamped to [0, 1] (no band)
# Content clocks:
#   pose    c_k = u_k: poseQpc (R74a: DCS's xrLocateViews, the head-pose clock; live 0.01-0.23 ms from the true pose
#           interval). This is what the model's u_k is.
#   sim     DCS's model time (World.dll wTime::modelTime): R74 measured that its steps "behave like the previous frame's
#           dt" and scatter 2-4 ms (sd) around the pose clock's. Modelled as s_k = s_{k-1} + (u_{k-1} - u_{k-2}),
#           floored to 1 ms. NOT proven to be the world-motion clock (kSimProven false): a what-if.
# A placement uses a clock it KNOWS; the shown content is measured on the TRUE clock. "sim by pose" = the world
# moves by model time, the synthesizer places by poseQpc (what OFXR could do without the contract's simTime); "sim by
# sim" = the frame contract hands it the model time.
# Metrics (ms, over every refresh of every stretch, weighted by refreshes):
#   frame_sd    sd over real frames of (c_k - c_{k-1}) - (t_k - t_{k-1}): fgmodel's step_sd (placement-independent)
#   step_sd     sd of the shown content's step per refresh (x_j - x_{j-1}); constant motion is 0
#   pos_rms     RMS of the shown content against the constant-latency line (x_j - (d_j - L_j), L_j the running mean
#               of d - x over the surrounding second), i.e. how far each refresh sits off smooth motion
# Late frames: t_k is the told time with the lost slots added (as _grid); the refreshes between are interpolated
# over the wider gap (the presenter repeats there in reality): an approximation for both variants alike.
import json
import math
import os
import statistics as st
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fgmodel  # noqa: E402
import fgparse  # noqa: E402

LAT_FRAMES = 32
SMOOTH_REFRESHES = 91


def stretches(res):
    """The step0.py stretches of one analysed log: (T, n) lists, > 40 frames, 1X seconds and > 1.5 s gaps cut."""
    P = res['P']
    out, T, n = [], [], []
    prev_t = None
    for r in res['rows']:
        if prev_t is not None and r['t'] - prev_t > 1500:
            if len(T) > 40:
                out.append((T, n))
            T, n = [], []
        prev_t = r['t']
        if r['free_raw'] >= 1000.0 / P - 0.5:
            if len(T) > 40:
                out.append((T, n))
            T, n = [], []
            continue
        T = T + r['T']
        n = n + r['n']
    if len(T) > 40:
        out.append((T, n))
    return out


def sim_clock(u):
    """R74's model time: each step is the previous frame's interval, 1 ms quantum."""
    s = [u[0]]
    for k in range(1, len(u)):
        step = (u[k - 1] - u[k - 2]) if k >= 2 else (u[1] - u[0])
        s.append(s[-1] + step)
    return [math.floor(x) for x in s]


def place(kind, i, N, t_prev, c_prev, c_cur, P, L):
    """Fraction of synthetic i (1..N-1) between real frames k-1 and k."""
    base = i / N
    if kind == 'kN' or L is None or c_cur <= c_prev:
        return base
    target = t_prev + i * P - L
    f = (target - c_prev) / (c_cur - c_prev)
    if kind == 'ct_free':
        return min(1.0, max(0.0, f))
    band = 0.5 / N
    if not (base - 2 * band <= f <= base + 2 * band):
        return base
    return min(base + band, max(base - band, f))


def refreshes(frames, true_c, known_c, P, kind):
    """(display time, shown content) per refresh of one stretch."""
    out = []
    lat = []
    for k in range(len(frames)):
        t = frames[k][1]
        if k > 0:
            t_prev = frames[k - 1][1]
            N = int(round((t - t_prev) / P))
            L = st.median(lat[-LAT_FRAMES:]) if len(lat) >= 5 else None
            for i in range(1, max(1, N)):
                f = place(kind, i, N, t_prev, known_c[k - 1], known_c[k], P, L)
                out.append((t_prev + i * P, true_c[k - 1] + f * (true_c[k] - true_c[k - 1])))
        out.append((t, true_c[k]))
        lat.append(t - known_c[k])
    return out


def metrics(seq):
    """step sd and position RMS against the running constant-latency line of one refresh sequence."""
    steps = [b[1] - a[1] for a, b in zip(seq, seq[1:])]
    lag = [d - x for d, x in seq]
    h = SMOOTH_REFRESHES // 2
    dev = []
    pre = [0.0]
    for v in lag:
        pre.append(pre[-1] + v)
    for j in range(len(lag)):
        a, b = max(0, j - h), min(len(lag), j + h + 1)
        dev.append(lag[j] - (pre[b] - pre[a]) / (b - a))
    return steps, dev


def frame_steps(frames, c):
    return [(c[k] - c[k - 1]) - (frames[k][1] - frames[k - 1][1]) for k in range(1, len(frames))]


class Acc:
    def __init__(self):
        self.sq = {}
        self.n = {}

    def add(self, key, xs, centre=True):
        if len(xs) < 2:
            return
        m = sum(xs) / len(xs) if centre else 0.0
        self.sq[key] = self.sq.get(key, 0.0) + sum((x - m) ** 2 for x in xs)
        self.n[key] = self.n.get(key, 0) + len(xs)

    def get(self, key):
        return math.sqrt(self.sq[key] / self.n[key]) if self.n.get(key) else None


CASES = [  # (label, true clock, known clock, placement)
    ('pose kN', 'pose', 'pose', 'kN'),
    ('pose ct', 'pose', 'pose', 'ct'),
    ('pose ct_free', 'pose', 'pose', 'ct_free'),
    ('sim by pose kN', 'sim', 'pose', 'kN'),
    ('sim by pose ct', 'sim', 'pose', 'ct'),
    ('sim by sim ct', 'sim', 'sim', 'ct'),
    ('sim by sim ct_free', 'sim', 'sim', 'ct_free'),
]


def run_log(res, acc, tail):
    P = res['P']
    for T, n in stretches(res):
        for sched, kw in (('today', {'today_levels': n}), ('free', {'n_cap': 3, 'guard': True})):
            frames = []
            fgmodel.simulate_grid(T, P, tail, gpu_ms=res['s_cost'], frames_out=frames, **kw)
            u = [f[0] for f in frames]
            clocks = {'pose': u, 'sim': sim_clock(u)}
            for clock in ('pose', 'sim'):
                acc.add((sched, 'frame', clock), frame_steps(frames, clocks[clock]))
            for label, tc, kc, kind in CASES:
                seq = refreshes(frames, clocks[tc], clocks[kc], P, kind)
                steps, dev = metrics(seq)
                acc.add((sched, 'step', label), steps)
                acc.add((sched, 'pos', label), dev, centre=False)


def main(argv):
    out_path = argv[0]
    tail = fgmodel.TAIL_MS
    for a in argv:
        if a.startswith('--margin='):
            fgmodel.MARGIN_FRAC = float(a.split('=', 1)[1])
        if a == '--serial':
            fgmodel.SERIAL = True
    logs = []
    for a in argv[1:]:
        if a.startswith('@'):
            with open(a[1:], encoding='utf-8') as fh:
                logs += [ln.strip() for ln in fh if '=' in ln and not ln.startswith('#')]
        elif not a.startswith('--'):
            logs.append(a)
    acc = Acc()
    used = []
    for item in logs:
        label, path = item.split('=', 1)
        fr, se, me = fgparse.parse(path)
        res = fgmodel.analyse(fr, se, me)
        if not res or len(res['rows']) < 20:
            print(f'{label}: too few usable seconds, skipped')
            continue
        run_log(res, acc, tail)
        used.append(label)
        print(f'{label}: done')
    table = {}
    for sched in ('today', 'free'):
        table[sched] = {
            'frame_sd': {c: acc.get((sched, 'frame', c)) for c in ('pose', 'sim')},
            'step_sd': {lab: acc.get((sched, 'step', lab)) for lab, _, _, _ in CASES},
            'pos_rms': {lab: acc.get((sched, 'pos', lab)) for lab, _, _, _ in CASES},
        }
        t = table[sched]
        print(f"{sched}: per real frame sd(dc - dt): pose {t['frame_sd']['pose']:.2f} ms, sim {t['frame_sd']['sim']:.2f} ms")
        for lab, _, _, _ in CASES:
            print(f"    {lab:20s} per refresh step sd {t['step_sd'][lab]:.2f} ms   pos rms {t['pos_rms'][lab]:.2f} ms")
    with open(out_path, 'w', encoding='utf-8') as fh:
        json.dump({'logs': used, 'margin': fgmodel.MARGIN_FRAC, 'serial': fgmodel.SERIAL, 'table': table}, fh, indent=1)


if __name__ == '__main__':
    main(sys.argv[1:])
