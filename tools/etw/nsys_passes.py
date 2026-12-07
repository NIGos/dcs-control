"""G2 / G4: NVIDIA GPU metrics (Nsight Systems sqlite export) per DCS pass. Read only; standard library.

Usage:
  py -3 -I nsys_passes.py <gpumetrics.sqlite> --passes gap_passes.csv [--shift-search-ms 2] [--metrics REGEX] [--min-ms 0.1]
  py -3 -I nsys_passes.py <gpumetrics.sqlite> --list           the metric names in the file

Inputs: the export of nsys-gpumetrics.ps1, and the payload's pass intervals on the QPC clock (gap_attrib's CSV
"serial,kind,depth,start_qpc_ns,end_qpc_ns", depth 0 rows; "calibration" rows are the drained-GPU markers).
Schema read: TARGET_INFO_GPU_METRICS (metricId, metricName) and GPU_METRICS (timestamp ns, metricId, value). R26 9.3
found the timestamps on the QPC clock (ns) with a residual shift of -0.2 ms; the script searches the shift in
+-shift-search-ms (0.05 ms steps) that minimises GR Active inside the calibration rows (the GPU is drained there),
else maximises GR Active inside the passes, and prints it.
Report per pass kind (mean over its samples; only kinds whose mean span is >= --min-ms, the 100 us sample period):
GR Active, SMs Active, SM Issue, vertex / pixel / compute warps, DRAM read %, any metric matching --metrics.
Verdict line per pass: "geometry front-end bound" when SMs Active < 75 % with GR Active > 95 %.
Validity: >= 200 samples inside passes, the shift found inside the search range (not at its edge), else INVALID.
Exit 0 ok, 3 INVALID.
"""
import argparse, bisect, collections, csv, re, sqlite3, statistics, sys

WANT = [('GR Active', r'^GR Active'), ('SMs Active', r'SMs? Active'), ('SM Issue', r'SM Issue'),
        ('Vtx warps', r'Vertex.*Warps|Warps.*Vertex'), ('Pix warps', r'Pixel.*Warps|Warps.*Pixel'),
        ('CS warps', r'Compute.*Warps|Warps.*Compute'), ('DRAM rd', r'DRAM Read')]


def load(db):
    con = sqlite3.connect(f'file:{db}?mode=ro', uri=True)
    names = {mid: n for mid, n in con.execute('SELECT metricId, metricName FROM TARGET_INFO_GPU_METRICS')}
    rows = collections.defaultdict(list)
    for ts, mid, val in con.execute('SELECT timestamp, metricId, value FROM GPU_METRICS ORDER BY timestamp'):
        rows[mid].append((ts, val))
    con.close()
    return names, rows


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('db')
    ap.add_argument('--passes')
    ap.add_argument('--list', action='store_true')
    ap.add_argument('--shift-search-ms', type=float, default=2.0)
    ap.add_argument('--metrics', default='')
    ap.add_argument('--min-ms', type=float, default=0.1)
    o = ap.parse_args(argv)
    try:
        names, rows = load(o.db)
    except sqlite3.Error as e:
        print(f'INVALID: {o.db}: {e} (an nsys sqlite export with GPU metrics?)'); return 3
    if o.list:
        for mid, n in sorted(names.items()):
            print(f'{mid:4d} {n} ({len(rows.get(mid, []))} samples)')
        return 0
    if not o.passes:
        print('INVALID: --passes is needed'); return 3
    cols = []
    for label, rx in WANT + ([('match', o.metrics)] if o.metrics else []):
        mids = [m for m, n in names.items() if re.search(rx, n, re.I)]
        if label == 'match':
            cols += [(names[m], m) for m in mids]
        elif mids:
            cols.append((label, mids[0]))
    gr = next((m for l, m in cols if l == 'GR Active'), None)
    if gr is None or not rows.get(gr):
        print(f'INVALID: no GR Active metric ({len(names)} metrics in the file)'); return 3
    passes, cal = [], []
    with open(o.passes, encoding='utf-8', errors='replace') as fh:
        for r in csv.DictReader(fh):
            try:
                if int(r['depth']) != 0:
                    continue
                a, b = int(r['start_qpc_ns']), int(r['end_qpc_ns'])
            except (KeyError, ValueError):
                continue
            if b <= a:
                continue
            (cal if r['kind'] == 'calibration' else passes).append((a, b, re.sub(r'#\d+$', '', r['kind']), r['serial']))
    grs = rows[gr]
    gts = [t for t, v in grs]
    tsmap = {m: [t for t, _ in v] for m, v in rows.items()}

    def mean_in(ivs, shift, series, ts):
        tot = n = 0
        for a, b, *_ in ivs:
            i = bisect.bisect_left(ts, a + shift)
            while i < len(ts) and ts[i] < b + shift:
                tot += series[i][1]; n += 1; i += 1
        return tot / n if n else None, n
    steps = int(o.shift_search_ms / 0.05)
    best = None
    scores = []
    for k in range(-steps, steps + 1):
        sh = int(k * 50_000)
        if cal:
            m, n = mean_in(cal, sh, grs, gts)
            score = -m if m is not None else None
        else:
            m, n = mean_in(passes, sh, grs, gts)
            score = m
        if score is not None:
            scores.append((score, sh, k))
            if best is None or score > best[0]:
                best = (score, sh, k)
    if best is None:
        print('INVALID: no GPU metric sample falls in any pass (clock?)'); return 3
    plateau = [x for x in scores if x[0] >= best[0] - 1e-9]       # the middle of an equal-score plateau
    _, shift, k = plateau[len(plateau) // 2]
    edge = abs(k) == steps
    print(f'== {o.db}: {len(names)} metrics, {len(grs)} GR samples; {len(passes)} pass rows, {len(cal)} calibration rows; '
          f'shift {shift / 1e6:+.2f} ms ({"calibration" if cal else "max GR in passes"}){"  AT THE SEARCH EDGE" if edge else ""}')
    kinds = collections.defaultdict(list)
    for a, b, kind, serial in passes:
        kinds[kind].append((a, b))
    frames = len({p[3] for p in passes}) or 1
    hdr = ''.join(f'{l[:10]:>11s}' for l, _ in cols)
    print(f'  {"pass kind":36s} {"ms/frame":>8s}{hdr}')
    inside = 0
    for kind, ivs in sorted(kinds.items(), key=lambda kv: -sum(b - a for a, b in kv[1])):
        span = sum(b - a for a, b in ivs) / 1e6 / frames
        if span < o.min_ms:
            continue
        vals = []
        for l, m in cols:
            s = rows.get(m, [])
            v, n = mean_in(ivs, shift, s, tsmap.get(m, []))
            if l == 'GR Active':
                inside += n
            vals.append(v)
        line = ''.join(f'{v:11.1f}' if v is not None else f'{"-":>11s}' for v in vals)
        verdict = ''
        d = dict(zip([l for l, _ in cols], vals))
        if d.get('GR Active') and d.get('SMs Active') is not None and d['GR Active'] > 95 and d['SMs Active'] < 75:
            verdict = '  geometry front-end bound'
        print(f'  {kind[:36]:36s} {span:8.3f}{line}{verdict}')
    if inside < 200 or edge:
        print(f'INVALID: {inside} GR samples inside passes (minimum 200){"; shift at the search edge" if edge else ""}')
        return 3
    return 0


if __name__ == '__main__':
    sys.exit(main())
