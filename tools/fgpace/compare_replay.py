# compare_replay: the C++ free cadence planner (replay_free.exe) against the step-0 model (fgmodel.simulate_grid) on
# the same frame sequences: the stretches step0 builds from OFXR flight logs, and synthetic sequences.
# Usage: py -I compare_replay.py <replay_free.exe> [--tail=MS] [--margin=F] <label=flight log>|@<list> ...
#        py -I compare_replay.py <replay_free.exe> --synthetic
# Prints per sequence set: frames, decisions (N) that agree, late flags that agree. Exit 1 under 99.5 % agreement.
import os
import random
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fgparse  # noqa: E402
import fgmodel  # noqa: E402

# (n_min, n_cap, default_frames, cap_ms: max_extra_latency, 0 none)
# (n_min, n_cap, default_frames, cap_ms, gpu_ms per synthetic, GPU-queue guard)
CASES = ((1, 3, 3, 0.0, 0.0, False), (2, 3, 3, 0.0, 0.0, False), (1, 4, 3, 0.0, 0.0, False), (1, 3, 3, 10.0, 0.0, False),
         (1, 3, 3, 25.0, 0.0, False), (1, 4, 3, 0.0, 0.8, False), (1, 4, 3, 0.0, 0.8, True), (1, 3, 3, 0.0, 0.8, True),
         (1, 4, 3, 10.0, 0.8, True), (2, 4, 3, 0.0, 1.5, True))


def stretches_from_log(path, use_p90=False):
    fr, se, me = fgparse.parse(path)
    res = fgmodel.analyse(fr, se, me, use_p90)
    if not res:
        return None, []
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
    for n_min, n_cap, dflt, cap, gpu, guard in CASES:
        lines, py = [], []
        for seq in seqs:
            trace = []
            fgmodel.simulate_grid(seq, P, tail, n_cap=n_cap, n_min=n_min, default_frames=dflt, trace=trace, cap_ms=cap,
                                  gpu_ms=gpu, guard=guard)
            py.append(trace)
            lines.append(' '.join([repr(P), repr(tail), repr(fgmodel.SYNTH_MS), str(n_min), str(n_cap), str(dflt),
                                   repr(cap), repr(gpu), '1' if guard else '0'] +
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


def main(argv):
    exe = argv[0]
    tail = fgmodel.TAIL_MS
    seq_sets = []
    for a in argv[1:]:
        if a.startswith('--tail='):
            tail = float(a.split('=', 1)[1])
        elif a.startswith('--margin='):
            fgmodel.MARGIN_FRAC = float(a.split('=', 1)[1])
    fgmodel.TAIL_MS = tail
    if '--synthetic' in argv:
        seq_sets.append(('synthetic',) + synthetic())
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
            P, seqs = stretches_from_log(path)
            if seqs:
                seq_sets.append((label, P, seqs))
    worst = 1.0
    for label, P, seqs in seq_sets:
        total, an, al = run(exe, P, seqs, tail)
        fn, fl = an / total, al / total
        worst = min(worst, fn, fl)
        print(f'{label}: {total} frame decisions over {len(seqs)} stretches x {len(CASES)} cases: N agree {100 * fn:.3f} %, '
              f'late agree {100 * fl:.3f} %')
    if worst < 0.995:
        print('FAIL: under 99.5 % agreement')
        return 1
    print('PASS')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
