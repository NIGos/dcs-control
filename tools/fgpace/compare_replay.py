# compare_replay: the C++ free cadence planner (replay_free.exe) against the step-0 model (fgmodel.simulate_grid) on
# the same frame sequences: the stretches step0 builds from OFXR flight logs, and synthetic sequences.
# Usage: py -I compare_replay.py <replay_free.exe> [--tail=MS] [--margin=F] <label=flight log>|@<list> ...
#        py -I compare_replay.py <replay_free.exe> --synthetic
# Prints per sequence set: frames, decisions (N) that agree, late flags that agree. Exit 1 under 99.5 % agreement.
# DCS Control (0210): and free cadence's slots (slots.py against replay_free's `slots` lines: the planner with
# Config::slot_synthetic and queued(), xrfg/free_slots.hpp's controller, the expected skip, the throttle): every frame's
# N, late flag, lost and skipped slots and each slot's kind and content time must agree (exit 1 on any difference).
# [--cache=DIR] (judder.py's parse cache) [--slots-only | --planner-only]
# 2026-12-14 (test audit Codex A13): FAIL also when a requested log gives no usable stretch, when nothing was requested, or when a
# selected comparison made no decision (0 of 0 agreed and passed).
import os
import pickle
import random
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fgparse  # noqa: E402
import fgmodel  # noqa: E402
import slots  # noqa: E402

STRETCH_GPU = [0.8]   # the last log's synthesis cost (s_cost), for the slot cases

# (n_min, n_cap, default_frames, cap_ms: max_extra_latency, 0 none)
# (n_min, n_cap, default_frames, cap_ms, gpu_ms per synthetic, GPU-queue guard)
# DCS Control (0212): and the planner's fallback, (fallback_late, late_window_ms, fallback_hold_ms); fallback_late 0:
# none (the model's default). The hold is short here so a sequence also sees the planner resume.
NO_FALLBACK = (0, 2000.0, 30000.0)
CASES = tuple(c + NO_FALLBACK for c in (
    (1, 3, 3, 0.0, 0.0, False), (2, 3, 3, 0.0, 0.0, False), (1, 4, 3, 0.0, 0.0, False), (1, 3, 3, 10.0, 0.0, False),
    (1, 3, 3, 25.0, 0.0, False), (1, 4, 3, 0.0, 0.8, False), (1, 4, 3, 0.0, 0.8, True), (1, 3, 3, 0.0, 0.8, True),
    (1, 4, 3, 10.0, 0.8, True), (2, 4, 3, 0.0, 1.5, True))) + (
    (1, 3, 3, 0.0, 0.0, False, 3, 2000.0, 3000.0), (1, 3, 3, 0.0, 0.8, True, 5, 2000.0, 3000.0),
    (2, 3, 3, 10.0, 0.0, False, 2, 1000.0, 1500.0))


def stretches_from_log(path, use_p90=False, cached=None):
    parsed = None
    if cached and os.path.exists(cached):
        with open(cached, 'rb') as fh:
            parsed = pickle.load(fh)
    fr, se, me = parsed or fgparse.parse(path)
    res = fgmodel.analyse(fr, se, me, use_p90)
    if not res:
        return None, []
    STRETCH_GPU[0] = res['s_cost']
    P = res['P']
    out, cur, prev_t = [], [], None
    for r in res['rows']:
        if (prev_t is not None and r['t'] - prev_t > 1500) or r['free_raw'] >= 1000.0 / P - 0.5:
            if len(cur) > 40:
                out.append(cur)
            cur = []
            prev_t = r['t']
            if r['free_raw'] >= 1000.0 / P - 0.5:
                continue
        prev_t = r['t']
        cur.extend(r['T'])
    if len(cur) > 40:
        out.append(cur)
    return P, out


def synthetic():
    rng = random.Random(7)
    P = 1000.0 / 90.0
    seqs = []
    for base in (14.0, 19.0, 21.5, 24.0, 27.0, 29.5, 31.5, 34.0, 38.0):
        for sd in (0.3, 1.5, 4.0):
            seqs.append([max(5.0, rng.gauss(base, sd)) for _ in range(900)])
    # steps and spikes: a load change, a hitch
    seqs.append([18.0] * 300 + [29.0] * 300 + [18.0] * 300)
    seqs.append([25.0] * 200 + [120.0] + [25.0] * 400)
    return P, seqs


def run(exe, P, seqs, tail):
    total = agree_n = agree_late = 0
    for n_min, n_cap, dflt, cap, gpu, guard, fb, fb_window, fb_hold in CASES:
        lines, py = [], []
        for seq in seqs:
            trace = []
            fgmodel.simulate_grid(seq, P, tail, n_cap=n_cap, n_min=n_min, default_frames=dflt, trace=trace, cap_ms=cap,
                                  gpu_ms=gpu, guard=guard, fallback_late=fb, late_window_ms=fb_window,
                                  fallback_hold_ms=fb_hold)
            py.append(trace)
            lines.append(' '.join([repr(P), repr(tail), repr(fgmodel.SYNTH_MS), str(n_min), str(n_cap), str(dflt),
                                   repr(cap), repr(gpu), '1' if guard else '0', str(fb), repr(fb_window),
                                   repr(fb_hold)] +
                                  [repr(x) for x in seq]))
        proc = subprocess.run([exe], input='\n'.join(lines) + '\n', capture_output=True, text=True, check=True)
        outs = [ln.split() for ln in proc.stdout.splitlines()]
        if len(outs) != len(seqs):
            raise SystemExit(f'replay_free gave {len(outs)} lines for {len(seqs)} sequences')
        for trace, out in zip(py, outs):
            cc = [tuple(int(v) for v in x.split(':')) for x in out]
            if len(cc) != len(trace):
                raise SystemExit('length mismatch')
            for (pn, pl), (cn, cl) in zip(trace, cc):
                total += 1
                agree_n += pn == cn
                agree_late += pl == cl
    return total, agree_n, agree_late


# DCS Control (0210): free cadence's slots (slots.py sim_slots vs replay_free's `slots` lines, xrfg/free_slots.hpp).
# The winner (slots_search.py; xrfg/free_slots.hpp Config's and 0210's ini defaults).
WINNER = (0.5, 0.0, 1.0, 0.0, 10.0, None, 3.0, True, 2, 1.0, 1.0, 0.0, True)   # g0.5_0_e1_c10_t3_o
# (rate, margin, eps, eps_previous, cap, pull, pred_tail, hold_pair, throttle, span, work, jit, shape), ms (None: off).
SLOT_CASES = (
    WINNER,                                                                    # 0210's defaults
    WINNER[:9] + (2.0, 1.5, 1.0, True),                                        # under contention and tail jitter
    (0.5, 1.0, 0.0, 0.0, None, None, None, True, 0, 1.0, 1.0, 0.0, True),      # no expected skip, no throttle
    (0.25, 0.0, 1.0, 1.0, 8.0, None, 4.0, False, 2, 1.0, 1.0, 1.0, False),     # cap, eps_previous, no pair hold, no shape
    (1.0, 2.0, 0.5, 0.0, None, 2.0, 3.0, True, 2, 1.5, 1.0, 0.5, False),       # pull, no shape
)


def slot_tokens(T, P, gpu, case, tail):
    rate, margin, eps, eps_prev, cap, pull, pt, hold_pair, throttle, span, work, jit, shape = case
    ms = lambda v: int(round(v * 1e6))
    ctl = slots.Controller(ms(rate), ms(margin), ms(eps), None if cap is None else ms(cap),
                           None if pull is None else ms(pull), eps_prev=ms(eps_prev), shape=shape)
    fr, pairs, tails = [], [], []
    slots.sim_slots(T, P, tail, gpu, ctl=ctl, span=span, work=work, throttle=throttle, pred_tail=pt, jit=jit,
                    hold_pair=hold_pair, frames_out=fr, pairs_out=pairs, tails_out=tails)
    toks = []
    for i, f in enumerate(fr):
        tok = '%d:%d' % (f[2], 1 if f[3] else 0)
        if i > 0:
            u0, t0, u1, n, lost, sl, skip = pairs[i - 1]
            tok += ':%d:%d:' % (lost, skip) + ','.join('%d/%d' % (k, x) for _, x, k in sl)
        toks.append(tok)
    S = ms(fgmodel.SYNTH_MS)
    line = ['slots', ms(P), S, ms(gpu), ms(gpu * work), S + max(0, ms(gpu * (span * work - 1.0))), throttle,
            -1 if pt is None else ms(pt), 1 if hold_pair else 0, ms(rate), ms(margin), ms(eps), ms(eps_prev),
            -1 if cap is None else ms(cap), -1 if pull is None else ms(pull), 1 if shape else 0]
    line += ['%d@%d' % (ms(t), tl) for t, tl in zip(T, tails)]
    return toks, ' '.join(str(x) for x in line)


def run_slots(exe, P, seqs, tail, gpu):
    total = agree = 0
    for case in SLOT_CASES:
        py, lines = [], []
        for seq in seqs:
            toks, line = slot_tokens(seq, P, gpu, case, tail)
            py.append(toks)
            lines.append(line)
        proc = subprocess.run([exe], input='\n'.join(lines) + '\n', capture_output=True, text=True, check=True)
        outs = [ln.split() for ln in proc.stdout.splitlines()]
        if len(outs) != len(seqs):
            raise SystemExit(f'replay_free gave {len(outs)} lines for {len(seqs)} slot sequences')
        for a, b in zip(py, outs):
            if len(a) != len(b):
                raise SystemExit('slots: length mismatch')
            for x, y in zip(a, b):
                total += 1
                agree += x == y
    return total, agree


def main(argv):
    exe = argv[0]
    tail = fgmodel.TAIL_MS
    seq_sets = []
    empty = []
    cache = None
    mode = 'both'   # --slots-only / --planner-only
    for a in argv[1:]:
        if a.startswith('--tail='):
            tail = float(a.split('=', 1)[1])
        elif a.startswith('--margin='):
            fgmodel.MARGIN_FRAC = float(a.split('=', 1)[1])
        elif a.startswith('--cache='):
            cache = a.split('=', 1)[1]
        elif a == '--slots-only':
            mode = 'slots'
        elif a == '--planner-only':
            mode = 'planner'
    fgmodel.TAIL_MS = tail
    if '--synthetic' in argv:
        seq_sets.append(('synthetic',) + synthetic() + (0.8,))
    for a in argv[1:]:
        if a.startswith('--'):
            continue
        items = []
        if a.startswith('@'):
            with open(a[1:], encoding='utf-8') as fh:
                items = [ln.strip() for ln in fh if '=' in ln]
        else:
            items = [a]
        for it in items:
            label, path = it.split('=', 1)
            cached = os.path.join(cache, label.replace('/', '_') + '.pkl') if cache else None
            P, seqs = stretches_from_log(path, cached=cached)
            if seqs:
                seq_sets.append((label, P, seqs, STRETCH_GPU[0]))
            else:
                empty.append(label)
    worst = 1.0
    planned = slot_total = slot_agree = 0
    for label, P, seqs, gpu in seq_sets:
        if mode != 'slots':
            total, an, al = run(exe, P, seqs, tail)
            planned += total
            fn, fl = an / max(1, total), al / max(1, total)
            worst = min(worst, fn, fl)
            print(f'{label}: {total} frame decisions over {len(seqs)} stretches x {len(CASES)} cases: N agree '
                  f'{100 * fn:.3f} %, late agree {100 * fl:.3f} %')
        if mode != 'planner':
            st, sa = run_slots(exe, P, seqs, tail, gpu)
            slot_total += st
            slot_agree += sa
            print(f'{label}: slots: {st} frames (N, late, lost, skip and every slot\'s kind and content) over '
                  f'{len(seqs)} stretches x {len(SLOT_CASES)} cases: agree {100 * sa / max(1, st):.3f} %')
    if slot_total:
        print(f'slots total: {slot_agree} of {slot_total} frames agree ({100 * slot_agree / slot_total:.3f} %)')
    if empty or (mode != 'slots' and not planned) or (mode != 'planner' and not slot_total):
        print('FAIL: nothing compared: ' + (f'no usable stretch in {", ".join(empty)}' if empty else 'no decisions'))
        return 1
    if worst < 0.995 or slot_agree != slot_total:
        print('FAIL: under 99.5 % agreement (planner) or any slot decision differing')
        return 1
    print('PASS')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
