"""Report of a [GapDev] GPU map run (gap_ablate.h / gap_run.h) and of the [Suite] GapAttrib dump (gap_attrib.h).

Usage (py -3 -I gap_report.py <command> ...):
  blocks <blocks.csv> [--min 0.03] [--csv out.csv]
      Per step: ON block minus the mean of its neighbouring OFF blocks, averaged over the rounds, with the standard
      error over the pairs. Rows: frame period (kind -1), passes span (-2), all passes (sum of the kinds), each pass
      kind (its occ -1 row) whose |delta| >= --min, GPU ms inside copies/clears/dispatches (occ 200 + op) and the
      pipeline statistics of the kind that moved most. Draws not issued or altered per frame (kind -3) in ON blocks.
  w2 <w2.csv> [--blocks blocks.csv]
      The W2 empty-indirect census per pass kind (draws and empty draws per sampled frame, culled, wrong culls) and,
      with --blocks, the 'W2 empty-indirect' step's ON - OFF deltas.
  passes <gap_passes.csv>
      The GapAttrib dump: per frame, top-level pass time and the gaps between top-level passes (QPC ns), median and p95.
  log <file>
      The 'gap:' and 'gap attribution' / 'clock:' / 'between top-level passes' lines of a payload log.
Exit code 0 with a report, 2 when the input has nothing usable. Read only; --csv writes one file.
Kind -3 counts the ablation's own skips; a step with no skips in its ON blocks did not engage (shown as 'not engaged').
"""
import csv, math, re, statistics, sys, collections

OPS = ['copy', 'copysub', 'update', 'clear_rtv', 'clear_dsv', 'clear_uav', 'dispatch', 'mips', 'resolve', 'other']


def se(v):
    return statistics.stdev(v) / math.sqrt(len(v)) if len(v) > 1 else float('nan')


def opt(args, name, default):
    if name in args:
        i = args.index(name)
        v = args[i + 1]
        del args[i:i + 2]
        return v
    return default


def load_blocks(path):
    """blocks[(run, block)] = {'name', 'step', 'round', 'on', 'k': {kind: ms}, 'occ': {(kind, occ): ms}, 'st': {kind: 5 stats}}"""
    blocks = collections.OrderedDict()
    with open(path, encoding='utf-8', errors='replace', newline='') as f:
        for r in csv.DictReader(f):
            key = (int(r['run']), int(r['block']))
            b = blocks.setdefault(key, {'name': r['name'], 'step': int(r['step']), 'round': int(r['round']),
                                        'on': r['on'] == '1', 'k': {}, 'occ': {}, 'st': {}})
            kind, occ, ms = int(r['kind']), int(r['occ']), float(r['ms_mean'])
            if kind < 0:
                b['k'][kind] = ms
            elif occ == -1:
                b['k'][kind] = ms
                if int(r['stat_n']) > 0:
                    b['st'][kind] = tuple(float(r[c]) for c in ('ia', 'vs', 'cprims', 'ps', 'samples'))
            else:
                b['occ'][(kind, occ)] = ms
    return blocks


def step_deltas(blocks):
    """Per step name: one dict per ON block that has an OFF neighbour (same run): delta per key."""
    steps = collections.OrderedDict()
    for (run, bi), b in blocks.items():
        if not b['on']:
            continue
        near = [blocks[(run, j)] for j in (bi - 1, bi + 1) if (run, j) in blocks and not blocks[(run, j)]['on']]
        if not near:
            continue
        kinds = sorted(k for k in b['k'] if k >= 0)
        d = {}
        for k in [-1, -2] + kinds:
            if k in b['k'] and all(k in n['k'] for n in near):
                d[k] = b['k'][k] - statistics.mean(n['k'][k] for n in near)
        allk = sorted({k for x in [b] + near for k in x['k'] if k >= 0})
        d['all'] = sum(b['k'].get(k, 0.0) for k in allk) - statistics.mean(sum(n['k'].get(k, 0.0) for k in allk) for n in near)
        for (k, o), v in b['occ'].items():
            if o >= 200 and all((k, o) in n['occ'] for n in near):
                d[('op', k, o - 200)] = v - statistics.mean(n['occ'][(k, o)] for n in near)
        for k, st in b['st'].items():
            if all(k in n['st'] for n in near):
                d[('st', k)] = tuple(st[i] - statistics.mean(n['st'][k][i] for n in near) for i in range(5))
        d['skip'] = b['k'].get(-3, 0.0)
        steps.setdefault(b['name'], []).append(d)
    return steps


def summarize(ds, key):
    v = [d[key] for d in ds if key in d]
    return (statistics.mean(v), se(v), len(v)) if v else (float('nan'), float('nan'), 0)


def report_blocks(path, mn=0.03, out_csv=None, only=None):
    blocks = load_blocks(path)
    if not blocks:
        print('no blocks in %s' % path)
        return 2
    steps = step_deltas(blocks)
    if not steps:
        print('no ON block with an OFF neighbour in %s' % path)
        return 2
    w = None
    if out_csv:
        fo = open(out_csv, 'w', encoding='utf-8', newline='')
        w = csv.writer(fo)
        w.writerow(['step', 'pairs', 'skips_per_frame', 'row', 'delta_ms', 'se_ms'])
    print('ON minus neighbouring OFF blocks, ms per frame (+- standard error over the pairs):')
    for name, ds in steps.items():
        if only and name != only:
            continue
        skip = statistics.mean(d['skip'] for d in ds)
        p, s, a = summarize(ds, -1), summarize(ds, -2), summarize(ds, 'all')
        print('%s: %d pairs, %.1f draws not issued or altered per frame%s' % (name, len(ds), skip, '' if skip > 0 else ' (not engaged)'))
        rows = [('period', p), ('span', s), ('all passes', a)]
        kinds = sorted({k for d in ds for k in d if isinstance(k, int) and k >= 0})
        best = None
        for k in kinds:
            m = summarize(ds, k)
            if abs(m[0]) >= mn:
                rows.append(('kind %d' % k, m))
            if ('st', k) in ds[0] and (best is None or abs(m[0]) > abs(best[1])):
                best = (k, m[0])
        for key in sorted({k for d in ds for k in d if isinstance(k, tuple) and k[0] == 'op'}):
            m = summarize(ds, key)
            if abs(m[0]) >= mn:
                rows.append(('kind %d %s' % (key[1], OPS[key[2]] if 0 <= key[2] < len(OPS) else 'op%d' % key[2]), m))
        for label, (m, e, n) in rows:
            print('  %-24s %+8.4f +- %.4f' % (label, m, e))
            if w:
                w.writerow([name, len(ds), '%.2f' % skip, label, '%.5f' % m, '%.5f' % e])
        if best is not None:
            st = [d[('st', best[0])] for d in ds if ('st', best[0]) in d]
            sm = [statistics.mean(x[i] for x in st) / 1e6 for i in range(5)]
            print('  statistics kind %d (millions/frame): ia %+.3f vs %+.3f raster %+.3f ps %+.3f samples %+.3f' % tuple([best[0]] + sm))
    if w:
        fo.close()
    return 0


def report_w2(path, blocks_path=None):
    rows = []
    with open(path, encoding='utf-8', errors='replace', newline='') as f:
        for r in csv.DictReader(f):
            rows.append(r)
    if not rows:
        print('no rows in %s' % path)
        return 2
    print('W2 empty-indirect census (per sampled frame):')
    tot = collections.defaultdict(float)
    for r in rows:
        dr, em = float(r['draws_per_frame']), float(r['empty_per_frame'])
        cu, wr = int(r['culled']), int(r['wrong'])
        print('  run %s kind %-3s %-36.36s frames %6s draws %8.2f empty %8.2f (%5.1f %%) culled %8d wrong %6d (%.2f %% of culled)' % (
            r['run'], r['kind'], r['kind_name'], r['sampled_frames'], dr, em, 100 * float(r['empty_share']), cu, wr,
            100.0 * wr / cu if cu else 0.0))
        tot['draws'] += dr
        tot['empty'] += em
        tot['culled'] += cu
        tot['wrong'] += wr
    runs = len({r['run'] for r in rows})
    print('  all kinds (per run mean): draws %.2f empty %.2f per sampled frame; culled %d, wrong %d' % (
        tot['draws'] / runs, tot['empty'] / runs, tot['culled'], tot['wrong']))
    if blocks_path:
        return report_blocks(blocks_path, only='W2 empty-indirect')
    return 0


def pct(v, q):
    v = sorted(v)
    if not v:
        return float('nan')
    i = min(len(v) - 1, max(0, int(round(q * (len(v) - 1)))))
    return v[i]


def report_passes(path):
    frames = collections.OrderedDict()
    with open(path, encoding='utf-8', errors='replace', newline='') as f:
        for r in csv.DictReader(f):
            frames.setdefault(int(r['serial']), []).append(r)
    busy, gaps, ops, n = [], [], [], []
    for serial, rs in frames.items():
        top = sorted((int(r['start_qpc_ns']), int(r['end_qpc_ns'])) for r in rs
                     if r['depth'] == '0' and not r['kind'].startswith(('op:', 'calibration', 'xrEndFrame')))
        if len(top) < 2:
            continue
        busy.append(sum(e - s for s, e in top) / 1e6)
        gaps.append(sum(max(0, top[i + 1][0] - top[i][1]) for i in range(len(top) - 1)) / 1e6)
        ops.append(sum(int(r['end_qpc_ns']) - int(r['start_qpc_ns']) for r in rs if r['kind'].startswith('op:')) / 1e6)
        n.append(len(top))
    if not busy:
        print('no frame with two top-level passes in %s' % path)
        return 2
    print('%d frames: top-level passes %.1f/frame; GPU busy in passes %.3f ms (p95 %.3f); gaps between passes %.3f ms '
          '(p95 %.3f); bracketed outside-pass ops %.3f ms' % (len(busy), statistics.mean(n), statistics.median(busy),
                                                             pct(busy, 0.95), statistics.median(gaps), pct(gaps, 0.95),
                                                             statistics.median(ops)))
    return 0


LOG_RE = re.compile(r'(gap: .*|gap attribution: .*|clock: .*|between top-level passes per frame: .*|GPU lag behind .*)')


def report_log(path):
    n = 0
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = LOG_RE.search(line)
            if m:
                print(m.group(1).rstrip())
                n += 1
    if not n:
        print('no gap lines in %s' % path)
        return 2
    return 0


def main(argv):
    if len(argv) < 2 or argv[0] not in ('blocks', 'w2', 'passes', 'log'):
        print(__doc__)
        return 2
    cmd, args = argv[0], argv[1:]
    if cmd == 'blocks':
        mn = float(opt(args, '--min', '0.03'))
        oc = opt(args, '--csv', None)
        return report_blocks(args[0], mn, oc)
    if cmd == 'w2':
        bp = opt(args, '--blocks', None)
        return report_w2(args[0], bp)
    if cmd == 'passes':
        return report_passes(args[0])
    return report_log(args[0])


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
