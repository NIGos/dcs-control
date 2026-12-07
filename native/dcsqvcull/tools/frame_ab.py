"""Verdict of a frame-block A/B run of the payload ([Bench] FrameAb, final audit T1 / T2, 2026-12-07). Read only.
Meant to sit next to ab_verdict.py in artifacts\\tools-validity (no import from it: it runs under py -I).

Usage:
  py -3 -I frame_ab.py <DcsQvCull.log | rig arm folder | frame_ab_*.tsv> [--metric rt|pass|ft] [--run N]
                       [--group K | --batch-sec 2] [--hitch 2.0] [--min 8] [--no-aa]

The payload alternates one lever every N frames (N ON, G guard, N OFF, G guard; the first arm alternates per cycle) and
logs one "frame ab pair:" line per cycle (DcsQvCull.log, the file the rig copies) and the same row in
frame_ab_<time>_run<N>.tsv. A run starts with "frame ab: start run=N lever=.. mode=A/B|A/A on=.. off=.. frames=..
guard=.. pass=on|off".

Metrics (ms per frame, lower is better):
  rt    the render thread's own CPU time per frame (QueryThreadCycleTime between frame boundaries)
  pass  the top-level render passes' time per frame (rdtsc around each top-level execute, payload callbacks included)
  ft    frame time (QPC between boundaries; a confirmation only, never the verdict metric: J 2)

Clean pairs: each arm has at least N/2 counted frames, no counted frame longer than --hitch x the run's median frame
time, and the metric was taken. d = ON - OFF per clean pair. Batch means of K consecutive clean pairs (--group K, or
--batch-sec s: K = round(s / cycle time), default ~2 s), so adjacent cycles' shared noise cannot narrow the CI.
On the batches: mean, sd, 95 % CI = mean +- t(0.975, n-1) sd / sqrt(n), MDE (80 % power) = (t(0.975) + t(0.80)) sd /
sqrt(n), sign count (ab_verdict.py's formulas and tables).

Verdicts:
  A/A run (mode A/A, both arms the same value: the mandatory control, T2)
    A/A PASS      the CI contains 0
    A/A FAIL      it does not: the instrument has a defect
  A/B run
    GO            the CI excludes 0 below (ON cheaper)
    NO-GO         the CI excludes 0 above
    NOT RESOLVED  the CI contains 0 (the MDE is given)
    A/A FAIL      an A/A run of the same input (same lever and block size) failed on this metric: no A/B verdict counts
    INVALID       fewer than --min batches, or no A/A run of the same lever and block size passed on this metric in
                  the same input (--no-aa reads it anyway, marked "no A/A control")
Exit code (the last A/B run, else the last A/A run; --run: that run): 0 GO or A/A PASS, 1 NO-GO, 2 NOT RESOLVED,
3 INVALID, 4 A/A FAIL.
"""
import argparse, math, os, re, statistics, sys

T975 = {1: 12.706, 2: 4.303, 3: 3.182, 4: 2.776, 5: 2.571, 6: 2.447, 7: 2.365, 8: 2.306, 9: 2.262, 10: 2.228, 11: 2.201,
        12: 2.179, 13: 2.160, 14: 2.145, 15: 2.131, 16: 2.120, 17: 2.110, 18: 2.101, 19: 2.093, 20: 2.086, 25: 2.060, 30: 2.042}
T80 = {1: 1.376, 2: 1.061, 3: 0.978, 4: 0.941, 5: 0.920, 6: 0.906, 7: 0.896, 8: 0.889, 9: 0.883, 10: 0.879, 11: 0.876,
       12: 0.873, 13: 0.870, 14: 0.868, 15: 0.866, 16: 0.865, 17: 0.863, 18: 0.862, 19: 0.861, 20: 0.860, 25: 0.856, 30: 0.854}


def tq(table, df, inf):
    if df in table:
        return table[df]
    if df > 30:
        return inf
    return table[max(k for k in table if k <= df)]


START = re.compile(r'frame ab: start run=(\d+) lever=(\S+) mode=(A/B|A/A) on=(\d+) off=(\d+) frames=(\d+) guard=(\d+) '
                   r'pass=(on|off)')
PAIR = re.compile(r'frame ab pair: run=(\d+) cycle=(\d+) first=(on|off) n=(\d+)/(\d+) bad=(\d+)/(\d+) '
                  r'rt_ms=([-\d.]+)/([-\d.]+) pass_ms=([-\d.]+)/([-\d.]+) ft_ms=([-\d.]+)/([-\d.]+) '
                  r'ftmax_ms=([-\d.]+)/([-\d.]+)')
TSV_HEAD = re.compile(r'^# frame ab run=(\d+) lever=(\S+) mode=(A/B|A/A) on=(\d+) off=(\d+) frames=(\d+) guard=(\d+) '
                      r'pass=(\d)')
EXIT = {'GO': 0, 'A/A PASS': 0, 'NO-GO': 1, 'NOT RESOLVED': 2, 'INVALID': 3, 'A/A FAIL': 4}


def read(path):
    return open(path, encoding='utf-8', errors='replace').read().splitlines()


def pair_from(m):
    g = [m.group(i) for i in range(1, 16)]
    return {'run': int(g[0]), 'cycle': int(g[1]), 'first': g[2], 'n': (int(g[3]), int(g[4])), 'bad': (int(g[5]), int(g[6])),
            'rt': (float(g[7]), float(g[8])), 'pass': (float(g[9]), float(g[10])), 'ft': (float(g[11]), float(g[12])),
            'ftmax': (float(g[13]), float(g[14]))}


def new_run(m, pass_on):
    return {'lever': m.group(2), 'mode': m.group(3), 'on': int(m.group(4)), 'off': int(m.group(5)),
            'frames': int(m.group(6)), 'guard': int(m.group(7)), 'pass': pass_on, 'pairs': []}


def load(path):
    """{run id: {'lever', 'mode', 'on', 'off', 'frames', 'guard', 'pass', 'pairs': [...]}} in order of appearance.
    A run id seen again (a new DCS start appended to the same log) replaces the earlier run of that id."""
    if os.path.isdir(path):
        path = os.path.join(path, 'DcsQvCull.log')
    runs = {}
    if path.lower().endswith('.tsv'):
        for l in read(path):
            m = TSV_HEAD.match(l)
            if m:
                runs[int(m.group(1))] = new_run(m, m.group(8) == '1')
                continue
            p = l.split('\t')
            if len(p) == 15 and p[0].isdigit() and int(p[0]) in runs:
                line = ('frame ab pair: run={} cycle={} first={} n={}/{} bad={}/{} rt_ms={}/{} pass_ms={}/{} ft_ms={}/{} '
                        'ftmax_ms={}/{}').format(*p)
                m = PAIR.search(line)
                if m:
                    runs[int(p[0])]['pairs'].append(pair_from(m))
        return runs
    for l in read(path):
        m = START.search(l)
        if m:
            runs.pop(int(m.group(1)), None)
            runs[int(m.group(1))] = new_run(m, m.group(8) == 'on')
            continue
        m = PAIR.search(l)
        if m and int(m.group(1)) in runs:
            runs[int(m.group(1))]['pairs'].append(pair_from(m))
    return runs


def summarize(d):
    n = len(d)
    mean = statistics.fmean(d) if n else 0.0
    sd = statistics.stdev(d) if n > 1 else 0.0
    t1, t2 = (tq(T975, n - 1, 1.960), tq(T80, n - 1, 0.842)) if n > 1 else (0.0, 0.0)
    se = sd / math.sqrt(n) if n > 1 else 0.0
    return {'n': n, 'mean': mean, 'sd': sd, 'lo': mean - t1 * se, 'hi': mean + t1 * se, 'mde': (t1 + t2) * se,
            'neg': sum(1 for x in d if x < 0), 'pos': sum(1 for x in d if x > 0)}


def batches(d, k):
    if k <= 1:
        return list(d)
    return [statistics.fmean(d[i:i + k]) for i in range(0, len(d) - k + 1, k)]


def group_for(batch_sec, cycle_frames, ft_ms):
    if batch_sec <= 0 or ft_ms <= 0 or cycle_frames <= 0:
        return 1
    k = batch_sec * 1000.0 / (cycle_frames * ft_ms)
    return 1 if k < 1.5 else int(k + 0.5)


def evaluate(run, metric, hitch, group, batch_sec, min_n):
    """(verdict, summary, details) of one run on one metric, before the A/A control is applied."""
    pairs = run['pairs']
    fts = [x for p in pairs for x in p['ft'] if x > 0]
    med = statistics.median(fts) if fts else 0.0
    d, drop = [], {}
    for p in pairs:
        why = None
        if p['n'][0] * 2 < run['frames'] or p['n'][1] * 2 < run['frames']:
            why = 'few frames'
        elif med > 0 and max(p['ftmax']) > hitch * med:
            why = 'hitch'
        elif p[metric][0] < 0 or p[metric][1] < 0:
            why = 'metric not taken'
        if why:
            drop[why] = drop.get(why, 0) + 1
            continue
        d.append(p[metric][0] - p[metric][1])
    k = group if group else group_for(batch_sec, 2 * (run['frames'] + run['guard']), med)
    s = summarize(batches(d, k))
    aa = run['mode'] == 'A/A'
    if s['n'] < max(2, min_n):
        v = 'INVALID'
    elif s['lo'] <= 0 <= s['hi']:
        v = 'A/A PASS' if aa else 'NOT RESOLVED'
    elif aa:
        v = 'A/A FAIL'
    else:
        v = 'GO' if s['hi'] < 0 else 'NO-GO'
    return v, s, {'pairs': len(pairs), 'clean': len(d), 'drop': drop, 'k': k, 'ft': med}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('input')
    ap.add_argument('--metric', choices=['rt', 'pass', 'ft'], default='rt')
    ap.add_argument('--run', type=int)
    ap.add_argument('--group', type=int, default=0, help='clean pairs per batch (default: from --batch-sec)')
    ap.add_argument('--batch-sec', type=float, default=2.0)
    ap.add_argument('--hitch', type=float, default=2.0)
    ap.add_argument('--min', type=int, default=8, help='fewest batches for a verdict (J 2: 8 for render-thread time)')
    ap.add_argument('--no-aa', action='store_true', help='read A/B runs without a passing A/A run in the same input')
    o = ap.parse_args(argv)
    if not os.path.exists(o.input):
        print(f'INVALID: {o.input} not found'); return 3
    runs = load(o.input)
    if not runs:
        print('INVALID: no "frame ab: start" line (or TSV header) in the input'); return 3
    if o.run is not None and o.run not in runs:
        print(f'INVALID: no run {o.run} (runs: {sorted(runs)})'); return 3
    res = {rid: evaluate(r, o.metric, o.hitch, o.group, o.batch_sec, o.min) for rid, r in runs.items()}

    def key(r):
        return (r['lever'], r['frames'], r['guard'])
    aa_pass = {key(runs[i]) for i, (v, _, _) in res.items() if runs[i]['mode'] == 'A/A' and v == 'A/A PASS'}
    aa_fail = {key(runs[i]) for i, (v, _, _) in res.items() if runs[i]['mode'] == 'A/A' and v == 'A/A FAIL'}
    last_ab = last_aa = None
    for rid in (list(runs) if o.run is None else [o.run]):
        r = runs[rid]
        v, s, det = res[rid]
        note = ''
        if r['mode'] == 'A/B' and v != 'INVALID':
            if key(r) in aa_fail:
                v, note = 'A/A FAIL', ' (an A/A run of this input failed: the instrument, not the lever)'
            elif key(r) not in aa_pass:
                if o.no_aa:
                    note = ' (no A/A control: the MDE is unverified)'
                else:
                    v, note = 'INVALID', (f' (no passing A/A run of {r["lever"]} {r["frames"]}/{r["guard"]} on {o.metric} '
                                          f'in this input; --no-aa reads it anyway)')
        if r['mode'] == 'A/B':
            last_ab = v
        else:
            last_aa = v
        drop = ', '.join(f'{n} {w}' for w, n in sorted(det['drop'].items())) or 'none'
        head = f'run {rid} {r["lever"]} {r["mode"]} on={r["on"]} off={r["off"]} {r["frames"]}/{r["guard"]} {o.metric}'
        if s['n'] == 0:
            print(f'{head}: 0 batches ({det["clean"]}/{det["pairs"]} clean pairs, dropped: {drop}) -> {v}{note}')
            continue
        tie = s['n'] - s['neg'] - s['pos']
        print(f'{head}: ON-OFF = {s["mean"]:+.4f} ms [CI 95 % {s["lo"]:+.4f}..{s["hi"]:+.4f}], {s["n"]} batches of '
              f'{det["k"]} pair(s), {det["clean"]}/{det["pairs"]} clean pairs (dropped: {drop}), sd {s["sd"]:.4f}, '
              f'MDE {s["mde"]:.4f}, sign {s["neg"]}-/{s["pos"]}+{f"/{tie}=" if tie else ""}, frame {det["ft"]:.2f} ms '
              f'-> {v}{note}')
    final = last_ab if last_ab is not None else last_aa
    return EXIT.get(final, 3)


if __name__ == '__main__':
    sys.exit(main())
