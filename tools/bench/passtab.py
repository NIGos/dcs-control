"""G13: per-pass GPU / CPU tables of two groups of flights (e.g. OFXR forced cadence 2 vs 3). Read only, stdlib.

Usage:
  py -3 -I passtab.py --a <arm> [<arm> ...] --b <arm> [<arm> ...] [--names x2 x3] [--skip 60] [--min-ms 0.05] [--tsv F]
  py -3 -I passtab.py <arm or DcsQvCull.log>            one flight's mean table

Input: the engine module's "gpu passes:" tables ([Suite] GpuPassTiming=1, one table every PassTimelineSec / the suite's
interval) in each arm folder's DcsQvCull.log:
  "  gpu passes: <x> ms/frame exclusive GPU time in passes, <n> kinds ..."
  "    <kind>  <GPU ms> <p95> <incl> <calls> <ms/call> <CPU ms>"
  "  gpu frame: period <p> ms (p95 ..), passes span <s> ms (p95 ..), of which between top-level passes <g> ms ..."
Tables written in the first --skip seconds of the log's flight time (from the first table) are left out (load, F2).
Per group: the mean over its tables of every column, per kind; the B - A difference per kind, with the per-flight
means of each group (so a single flight that differs shows). The B - A of a kind is "consistent" when every B flight's
mean is on the same side of every A flight's mean (with 2 + 2 ABBA launches, the strongest statement 4 flights allow).
Exit 0, 3 when a group has no table.
"""
import argparse, collections, os, re, statistics, sys

TS = r'^(\d\d):(\d\d):(\d\d\.\d+) '
HEAD = re.compile(TS + r'\s*gpu passes: ([\d.]+) ms/frame exclusive GPU time in passes')
ROW = re.compile(TS + r'\s{3,}(\S.*?)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s*$')
FRAME = re.compile(TS + r'\s*gpu frame: period ([\d.]+) ms .*?passes span ([\d.]+) ms .*?between top-level passes ([\d.]+) ms')
COLS = ['GPU ms', 'p95', 'incl', 'calls', 'ms/call', 'CPU ms']


def secs(m):
    return int(m.group(1)) * 3600 + int(m.group(2)) * 60 + float(m.group(3))


def tables(path, skip):
    """[{kind: [6 values], '_total': x, '_period': p, '_span': s, '_between': g}] of one log."""
    if os.path.isdir(path):
        path = os.path.join(path, 'DcsQvCull.log')
    out, cur, t0, last_frame = [], None, None, None
    try:
        fh = open(path, encoding='utf-8', errors='replace')
    except OSError:
        return []
    with fh:
        for l in fh:
            m = FRAME.match(l)
            if m:
                last_frame = (float(m.group(4)), float(m.group(5)), float(m.group(6)))
                continue
            m = HEAD.match(l)
            if m:
                t = secs(m)
                if t0 is None:
                    t0 = t
                dt = (t - t0) % 86400
                cur = {'_total': float(m.group(4)), '_t': dt}
                if last_frame:
                    cur['_period'], cur['_span'], cur['_between'] = last_frame
                if dt >= skip:
                    out.append(cur)
                continue
            if cur is not None:
                m = ROW.match(l)
                if m and 'pass kind' not in l:
                    cur[m.group(4).strip()] = [float(m.group(i)) for i in range(5, 11)]
                elif 'gpu passes by call order' in l or not l[13:].startswith('  '):
                    cur = None
    return out


def mean_table(ts):
    kinds = collections.defaultdict(list)
    for t in ts:
        for k, v in t.items():
            if not k.startswith('_'):
                kinds[k].append(v)
    res = {k: [statistics.fmean(x[i] for x in v) * len(v) / len(ts) for i in range(6)] for k, v in kinds.items()}  # absent = 0
    for k in ('_total', '_period', '_span', '_between'):
        xs = [t[k] for t in ts if k in t]
        res[k] = statistics.fmean(xs) if xs else None
    return res


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('one', nargs='?')
    ap.add_argument('--a', nargs='*', default=[])
    ap.add_argument('--b', nargs='*', default=[])
    ap.add_argument('--names', nargs=2, default=['A', 'B'])
    ap.add_argument('--skip', type=float, default=60.0)
    ap.add_argument('--min-ms', type=float, default=0.05)
    ap.add_argument('--tsv', default='')
    o = ap.parse_args(argv)
    if o.one:
        ts = tables(o.one, o.skip)
        if not ts:
            print(f'INVALID: no "gpu passes:" table in {o.one}'); return 3
        mt = mean_table(ts)
        print(f'== {o.one}: {len(ts)} tables, {mt["_total"]:.3f} ms/frame in passes, period {mt["_period"] or 0:.2f} ms')
        print(f'  {"pass kind":44s}' + ''.join(f'{c:>9s}' for c in COLS))
        for k, v in sorted(((k, v) for k, v in mt.items() if not k.startswith('_')), key=lambda kv: -kv[1][0]):
            if v[0] >= o.min_ms:
                print(f'  {k[:44]:44s}' + ''.join(f'{x:9.3f}' for x in v))
        return 0
    ga = [(a, tables(a, o.skip)) for a in o.a]
    gb = [(b, tables(b, o.skip)) for b in o.b]
    ga = [(a, t) for a, t in ga if t]; gb = [(b, t) for b, t in gb if t]
    if not ga or not gb:
        print(f'INVALID: a group without any "gpu passes:" table ({len(ga)} {o.names[0]} / {len(gb)} {o.names[1]} flights with tables)'); return 3
    fa = [mean_table(t) for _, t in ga]; fb = [mean_table(t) for _, t in gb]
    A = mean_table([x for _, t in ga for x in t]); B = mean_table([x for _, t in gb for x in t])
    na, nb = o.names
    print(f'== passes: {nb} - {na}; {na}: {len(ga)} flights / {sum(len(t) for _, t in ga)} tables, {nb}: {len(gb)} / {sum(len(t) for _, t in gb)}')
    for lab, k in (('in passes ms/frame', '_total'), ('frame period ms', '_period'), ('passes span ms', '_span'), ('between passes ms', '_between')):
        if A[k] is not None and B[k] is not None:
            print(f'  {lab:22s} {na} {A[k]:8.3f}  {nb} {B[k]:8.3f}  {nb}-{na} {B[k] - A[k]:+8.3f}   per flight {na}: '
                  f'{", ".join(f"{f[k]:.2f}" for f in fa if f[k] is not None)} | {nb}: {", ".join(f"{f[k]:.2f}" for f in fb if f[k] is not None)}')
    print(f'  {"pass kind":40s} {na + " GPU":>9s} {nb + " GPU":>9s} {"d GPU":>8s} {na + " CPU":>9s} {nb + " CPU":>9s} {"d CPU":>8s} {"calls":>11s}  consistent')
    kinds = sorted(set(k for k in list(A) + list(B) if not k.startswith('_')), key=lambda k: -max(A.get(k, [0])[0], B.get(k, [0])[0]))
    rows = []
    for k in kinds:
        a = A.get(k, [0.0] * 6); b = B.get(k, [0.0] * 6)
        if max(a[0], b[0], a[5], b[5]) < o.min_ms:
            continue
        pa = [f.get(k, [0.0] * 6)[0] for f in fa]; pb = [f.get(k, [0.0] * 6)[0] for f in fb]
        cons = ('B higher' if min(pb) > max(pa) else 'B lower' if max(pb) < min(pa) else 'no') if pa and pb else '-'
        print(f'  {k[:40]:40s} {a[0]:9.3f} {b[0]:9.3f} {b[0] - a[0]:+8.3f} {a[5]:9.3f} {b[5]:9.3f} {b[5] - a[5]:+8.3f} {a[3]:5.1f}/{b[3]:<5.1f}  {cons}')
        rows.append((k, a, b, cons))
    if o.tsv:
        with open(o.tsv, 'w', encoding='utf-8') as fh:
            fh.write(f'kind\t{na}_gpu\t{nb}_gpu\td_gpu\t{na}_cpu\t{nb}_cpu\td_cpu\t{na}_calls\t{nb}_calls\tconsistent\n')
            for k, a, b, c in rows:
                fh.write(f'{k}\t{a[0]:.4f}\t{b[0]:.4f}\t{b[0] - a[0]:.4f}\t{a[5]:.4f}\t{b[5]:.4f}\t{b[5] - a[5]:.4f}\t{a[3]:.2f}\t{b[3]:.2f}\t{c}\n')
    return 0


if __name__ == '__main__':
    sys.exit(main())
