# slots: A2 free cadence with per-slot content placement (OFXR 0210, `[ofxr] free_cadence_slots`), the model.
#
# The slot controller is xrfg/free_slots.hpp line for line, in integer nanoseconds (replay_free.cpp runs the C++ one
# on the same frames and compare_replay.py checks both decide the same, slot for slot). sim_slots is free cadence's
# planner (fgmodel._grid's 'g3' with the guard; judder.sim_plan with every knob off) on step 0's physics, with:
#   - the controller in the loop: when frame k is ready (OFXR: its xrEndFrame, where the pair is prepared) the pair
#     (k-1, k) gets its n_k slots, each a content time x = d - L (d: the slot's display time, L: the controller's
#     latency), shown as the real frame k (x within eps of u_k), the real frame k-1 again (within eps of u_{k-1}) or
#     a synthetic of the pair at f = (x - u_{k-1}) / (u_k - u_{k-1}). The slot at told_k is one of them: a synthetic
#     there costs one synthesis more than today's pair (n_k - 1 synthetics and the real frame).
#   - the synthetics a pair really queues (not n - 1) ahead of the next frame's GPU work, and the planner's guard
#     counting n - 1 + 1 for its own frame (Config::slot_synthetic): the real slot may be a synthetic;
#   - GPU contention (REVIEW-3 2): synthesis runs inside DCS's rendering. `work` multiplies the GPU time of one
#     synthetic (queued ahead of the next frame, and the per-refresh GPU budget step 0's frame times are made with:
#     fgmodel.SYNTH_WORK); `span` stretches its wall time, so a frame must be ready (span * work - 1) * synthesis
#     earlier for its first synthetic to make its slot (the late rule's margin S grows by that). The planner is not
#     told (its margin and Config::synthesis stay the measured ones): contention shows as late frames and repeats.
#   - the GPU queue throttle (`throttle`, Config::throttle_depth): frame k starts no earlier than frame k - depth is
#     ready on the GPU (done_{k-depth}); counted as a layer hold (taken off the planner's sample as OFXR's blocked
#     time is). Step 0's physics already keep at most one frame ahead of the GPU (frames start back to back on the
#     slower of CPU and GPU), so at depth 2 it binds only where synthesis queued ahead outgrows a frame; in DCS
#     it is what keeps those physics true (without it DCS's CPU can queue frames ahead of a busy GPU, and the lead,
#     measured to the frame's own end, grows with every frame queued).
# Late frames: the presenter repeats the real frame k-1 in the lost slots, then shows the pair's n_k slots, decided
# (as OFXR decides them, at the frame's end, before it knows it is late) for the slots' nominal times t_{k-1} + i P.
import math

import fgmodel

REPEAT, SYN, REAL_PREV, REAL_CUR = 0, 1, 2, 3


def half(v):
    """floor(v / 2) for any sign (C++: free_slots::half)."""
    return v // 2


class Controller:
    """xrfg::latency::free_slots::Controller. Times in ns. rate: the most L moves per slot; margin: how far inside the
    pair's band L is kept where the band allows; eps: a slot within eps of a real frame shows that real frame; cap:
    the band's top at most cap above its bottom (L - lat_k <= cap: latency bound), None none; pull: L's target is
    the band's bottom + pull (None: L stays where it is while the band allows)."""

    HIST = 64

    def __init__(self, rate, margin, eps, cap=None, pull=None, nexthi=False, q=None, eps_prev=None, shape=False):
        self.rate, self.margin, self.eps, self.cap, self.pull = rate, margin, eps, cap, pull
        self.eps_prev = eps if eps_prev is None else eps_prev
        self.nexthi, self.q = nexthi, q
        self.shape = shape   # OFXR's shape (Config::ofxr_shape): see pair()
        self.L = None
        self.hist = []

    def reset(self):
        self.L = None
        self.hist = []

    def pair(self, u0, t0, u1, n, P, shown=None):
        """The n slots of the pair (u0 at t0, u1 at t0 + n P): [(d, x, kind)]. shape (OFXR's): of the last `shown`
        slots, only the last can be a real frame as is (the presenter shows a pair's slots as its synthetics and then
        its current image): a real frame decided for an earlier slot, or the real frame k-1 for the last, is drawn as
        a synthetic at fraction 0 or 1 (kind SYN, content u0 or u1: the same picture, one synthesis more); a pair of
        one slot is always its synthetic (OFXR presents it alone, the current image unshown)."""
        t1 = t0 + n * P
        lo = t1 - u1
        hi = t0 + P - u0
        # the next pair's band, as far as it is known at this frame's end: its top is lat_k + P (known); its bottom,
        # lat_{k+1}, is predicted by the q-quantile of the last HIST pairs' lat
        if self.nexthi:
            hi2 = lo + P
            lo2 = lo
            if self.q is not None and len(self.hist) >= 5:
                hs = sorted(self.hist)
                lo2 = hs[min(len(hs), max(1, math.ceil(self.q * len(hs)))) - 1]
            if max(lo, lo2) <= min(hi, hi2):
                lo, hi = max(lo, lo2), min(hi, hi2)
        self.hist.append(t1 - u1)
        if len(self.hist) > self.HIST:
            del self.hist[0]
        if self.cap is not None:
            hi = min(hi, lo + self.cap)
        if self.L is None:
            self.L = lo + half(hi - lo)
        if hi >= lo:
            m = min(self.margin, half(hi - lo))
            base = self.L if self.pull is None else lo + self.pull
            tgt = min(max(base, lo + m), hi - m)
        else:
            tgt = lo + half(hi - lo)
        out = []
        L = self.L
        for i in range(1, n + 1):
            d = t0 + i * P
            if tgt > L:
                L = min(tgt, L + self.rate)
            elif tgt < L:
                L = max(tgt, L - self.rate)
            L = min(max(L, d - u1), d - u0)
            x = d - L
            if x >= u1 - self.eps:
                out.append((d, u1, REAL_CUR))
            elif x <= u0 + self.eps_prev:
                out.append((d, u0, REAL_PREV))
            else:
                out.append((d, x, SYN))
        self.L = L
        if self.shape:
            shown = n if shown is None else shown
            for i in range(n - shown, n):
                d, x, kind = out[i]
                if kind != SYN and not (i == n - 1 and kind == REAL_CUR and shown > 1):
                    out[i] = (d, x, SYN)
        return out


def synthetics(slots):
    return sum(1 for _, _, k in slots if k == SYN)


def sim_slots(T, P, tail, gpu_ms, ctl=None, today_levels=None, span=1.0, work=1.0, throttle=0, n_min=1, n_cap=3,
              frames_out=None, pairs_out=None, late_aware=False, pred_tail=None, jit=0.0, hold_pair=True,
              tails_out=None):
    """Free cadence's planner (guard on) with the slot controller `ctl` (None: 0160's pairs, n - 1 synthetics) on step
    0's physics; today_levels: today's cadence per frame instead (fgmodel 't'). frames_out gets (u, told, n, late, done,
    hold, lost) per frame (ms); pairs_out (u0, t0, u1, n, lost, slots) per pair in ns. Returns counts."""
    tail = fgmodel.TAIL_MS if tail is None else tail
    ns = lambda v: int(round(v * 1e6))
    Pn = ns(P); tailn = ns(tail); S = ns(fgmodel.SYNTH_MS); W = ns(fgmodel.LAT_WINDOW_MS)
    Gp = ns(gpu_ms)                       # the planner's Config::synthesis (measured, contention not known)
    G = ns(gpu_ms * work)                 # one synthetic's real GPU work
    S_late = S + max(0, ns(gpu_ms * (span * work - 1.0)))   # first synthetic's readiness margin under contention
    pt = None if pred_tail is None else ns(pred_tail)   # OFXR's estimate of a frame's GPU tail
    xs = 1 if ctl is not None else 0      # the planner counts the real slot's synthetic for its own frame
    pctl = fgmodel.pctl
    cdiv = lambda a, b: -((-a) // b)
    clampn = lambda v: min(max(v, n_min), n_cap)
    Tn = [ns(t) for t in T]
    # tail jitter (stress only; 0: step 0's constant tail): per frame, seeded by the stretch, the same in every variant
    if jit > 0:
        rng = __import__('random').Random(len(Tn) * 7919 + Tn[0])
        tails = [max(ns(0.5), tailn + ns(rng.gauss(0.0, jit))) for _ in Tn]
    else:
        tails = [tailn] * len(Tn)
    if tails_out is not None:
        tails_out.extend(tails)
    u = 0
    told_prev = None
    u_prev = None
    q_prev = 0            # synthetics the pair before queued ahead of this frame (counted by the planner too)
    late = 0
    lats = []
    known = []
    dones = []
    binds = 0
    held_thr = 0
    if ctl is not None:
        ctl.reset()
    for fi, t in enumerate(Tn):
        hold = 0
        if throttle and len(dones) >= throttle:
            h = max(0, dones[-throttle] - u)
            if h > 0:
                binds += 1
                held_thr += h
                hold += h
                u += h
        w = [x for d, x, _ in known if d <= u and u - d <= W]
        ahead_real = G * q_prev
        ahead = Gp * q_prev
        if today_levels is not None:
            lv = today_levels[len(lats)] if len(lats) < len(today_levels) else None
            n = min(max(int(lv), 1), 3) if lv else 3
            told = (told_prev + n * Pn) if told_prev is not None else u + n * Pn
            th = max(0, u_prev + n * Pn - u) if u_prev is not None else 0
            hold += th
            u += th
        elif len(w) >= 5:
            base = pctl(w, fgmodel.LAT_Q) + S - Pn
            frm = u if told_prev is None else told_prev
            n = cdiv(u + base - frm, Pn)
            if Gp > 0:
                for _ in range(n_cap):
                    grown = cdiv(u + base + Gp * (clampn(n) - 1 + xs) - frm, Pn)
                    if grown <= n:
                        break
                    n = grown
            if told_prev is None:
                n = clampn(n)
                told = u + n * Pn
            else:
                target = u + base + Gp * (clampn(n) - 1 + xs)
                if n < n_min:
                    own_q = pctl([o for d, _, o in known if d <= u and u - d <= W], fgmodel.LAT_Q) + ahead
                    h1 = max(0, min(told_prev + n_min * Pn - target - Pn // 2, told_prev + Pn - S - u - own_q))
                    hold += h1
                    u += h1
                    n = n_min
                n = min(n, n_cap)
                told = told_prev + n * Pn
        else:
            n = 3
            told = (told_prev + n * Pn) if told_prev is not None else u + n * Pn
        done = u + t + tails[fi] + ahead_real
        is_late = False
        lost = 0
        skip = 0
        if told_prev is not None:
            deadline = told_prev + Pn - S_late
            if done > deadline:
                lost = cdiv(done - deadline, Pn)
            if ctl is not None and pt is not None:
                # OFXR at the frame's end (u + t): when it expects the frame ready (its own tail estimate and the
                # synthesis it counted ahead), the slots it expects lost. The presenter holds the pair to them: the
                # frame is shown no earlier than planned, later when it is later still.
                pred = u + t + pt + ahead
                skip = cdiv(pred - (told_prev + Pn - S), Pn) if pred > told_prev + Pn - S else 0
                if hold_pair:
                    lost = max(lost, skip)
            elif late_aware:
                skip = lost
            if lost:
                is_late = True
                late += 1
                told += lost * Pn
        if u_prev is not None:
            known.append((done, done - u_prev - hold - ahead, done - u - ahead))
            if len(known) > 600:
                del known[:100]
        # the pair (k-1, k): decided at this frame's end; its synthetics are queued ahead of the next frame
        if told_prev is not None:
            if ctl is not None:
                sl = ctl.pair(u_prev, told_prev, u, n + skip, Pn, shown=n)[skip:]
                q_prev = synthetics(sl)
            else:
                sl = None
                q_prev = max(0, n - 1)
            if pairs_out is not None:
                pairs_out.append((u_prev, told_prev, u, n, lost, sl, skip))
        else:
            # no pair yet; fgmodel._grid counts the first frame's n - 1 anyway (kept: the selftest's 'g3' identity)
            q_prev = max(0, n - 1) if ctl is None else 0
        dones.append(done)
        if len(dones) > 8:
            del dones[0]
        if frames_out is not None:
            frames_out.append((u / 1e6, told / 1e6, n, is_late, done / 1e6, hold / 1e6, lost))
        lats.append(told - u)
        told_prev = told
        u_prev = u
        u += t
    return {'frames': len(Tn), 'elapsed': u / 1e6, 'late': late, 'binds': binds, 'held_thr': held_thr / 1e6}


def display_pairs(pairs, first, P):
    """Refreshes of a slot-controlled schedule: (display, content) per refresh (ms), repeats, real, synthetics."""
    Pn = int(round(P * 1e6))
    seq = [(first[1], first[0])]
    rep = real = syn = 0
    real += 1
    for u0, t0, u1, n, lost, sl, *_ in pairs:
        for j in range(1, lost + 1):
            seq.append(((t0 + j * Pn) / 1e6, u0 / 1e6))
            rep += 1
        for i, (d, x, kind) in enumerate(sl, start=1):
            seq.append(((t0 + (lost + i) * Pn) / 1e6, x / 1e6))
            if kind == SYN:
                syn += 1
            else:
                real += 1
    return seq, rep, real, syn


def selftest_plain(T, P, gpu_ms):
    """sim_slots without a controller = fgmodel._grid 'g3' (guard, N <= 3) frame for frame."""
    a, b = [], []
    fgmodel.simulate_grid(T, P, None, n_cap=3, gpu_ms=gpu_ms, guard=True, frames_out=a)
    sim_slots(T, P, None, gpu_ms, frames_out=b)
    return sum(1 for x, y in zip(a, b) if x != y[:4]) + abs(len(a) - len(b)), len(a)


def frac(u0, u1, x):
    """The pair fraction of a content time (for logs and the C++ check)."""
    return (x - u0) / (u1 - u0) if u1 > u0 else 1.0


assert math  # (kept for callers' convenience)
