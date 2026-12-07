"""G11: launch-to-launch variance of one scene (A/A between DCS starts). Read only, standard library.

Usage:
  py -3 -I launchvar.py <arm folder> <arm folder> ... [--metric rt|fps|ftp50|gpupass|cpup90|gpup90] [--settle 4]
                        [--target 0.1] [--tsv FILE]

Each arm folder is one launch (a rigplan.py aa5 flight: marks "win <k> ..." every 20 s in F1). A window runs from its
mark + --settle s to the next mark; its value is the mean of the metric's lines inside it.
Metrics (lines of the arm folder's DcsQvCull.log, or its OFXR flight log):
  rt       "small exact2:" rt_us/f, frame-weighted, ms/frame (render-thread CPU per frame; [D3D] SmallExactLogSec)
  fps      "perf: fps="                     ftp50  "perf: ... ft p50/p95=<p50>/.." ms
  gpupass  "gpu passes: <x> ms/frame exclusive GPU time" ([Suite] GpuPassTiming)
  cpup90 / gpup90  OFXR adaptive_throughput result=1, ms (FG flights only)

Report: per launch, windows, mean, within-launch sd; then
  within-launch sd (pooled over windows), between-launch sd (from the launch means, the within part taken out),
  ICC = between / (between + within) variance;
  MDE (80 % power, 95 %) of a design that compares launches, for 1..8 launches per arm, each launch of m windows:
      MDE = (t975 + t80) * sqrt(2 (s_b^2 + s_w^2 / m) / n)
  and of blocks alternated inside one launch (s_b cancels): MDE = (t975 + t80) * sqrt(2 s_w^2 / k) for k pairs;
  "launches needed" for --target (ms or fps).
Validity: >= 3 launches with >= 3 windows each, else INVALID (exit 3). Exit 0 otherwise.
"""
import argparse, datetime as dt, math, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'abtest'))
import ab_verdict as abv  # noqa: E402  (the same log readers and t tables)

TS = abv.TS
RX = {
    'rt': re.compile(TS + r'small exact2: ([\d.]+) s .*?frames=(\d+) rt_us/f=([\d.]+)'),
    'fps': re.compile(TS + r'perf: fps=([\d.]+)'),
    'ftp50': re.compile(TS + r'perf: fps=[\d.]+ ft p50/p95=([\d.]+)/'),
    'gpupass': re.compile(TS + r'\s*gpu passes: ([\d.]+) ms/frame exclusive GPU time'),
}


def windows(arm, settle):
    marks = []
    for line in abv.read(os.path.join(arm, 'marks.tsv')):
        p = line.split('\t')
        if len(p) >= 3 and p[0][:4].isdigit():
            marks.append((abv.local_naive(p[0]), p[2].strip()))
    out = []
    for i, (t, lab) in enumerate(marks):
        if re.match(r'^win \d+', lab) and i + 1 < len(marks):
            out.append((t + dt.timedelta(seconds=settle), marks[i + 1][0], lab))
    return marks, out


def lines(arm, metric, marks):
    if metric in ('cpup90', 'gpup90'):
        return [(t, v, 1.0) for t, _, v, _ in abv.ofxr_lines(arm, metric)]
    if not marks:
        return []
    clock = abv.Clock(marks[0][0])
    out = []
    for l in abv.read(os.path.join(arm, 'DcsQvCull.log')):
        m = RX[metric].match(l)
        if not m:
            continue
        t = clock.at(m.group(1), m.group(2), m.group(3))
        if metric == 'rt':
            dur, fr, rt = float(m.group(4)), int(m.group(5)), float(m.group(6))
            if fr > 0 and dur > 0:
                out.append((t, rt / 1000.0, fr))
        else:
            out.append((t, float(m.group(4)), 1.0))
    return out


def var_components(launches):
    """launches: list of lists of window means. (s_w, s_b, icc, m) with s_w pooled within, s_b between (>= 0)."""
    ss = df = 0
    for w in launches:
        mu = statistics.fmean(w)
        ss += sum((x - mu) ** 2 for x in w); df += len(w) - 1
    sw2 = ss / df if df else 0.0
    m = statistics.fmean(len(w) for w in launches)
    means = [statistics.fmean(w) for w in launches]
    vb = statistics.variance(means) if len(means) > 1 else 0.0
    sb2 = max(0.0, vb - sw2 / m)
    icc = sb2 / (sb2 + sw2) if sb2 + sw2 > 0 else 0.0
    return math.sqrt(sw2), math.sqrt(sb2), icc, m


def mde_launch(sw, sb, m, n):
    df = max(1, 2 * n - 2)
    t = abv.tq(abv.T975, df, 1.960) + abv.tq(abv.T80, df, 0.842)
    return t * math.sqrt(2 * (sb ** 2 + sw ** 2 / m) / n)


def mde_blocks(sw, k):
    df = max(1, k - 1)
    t = abv.tq(abv.T975, df, 1.960) + abv.tq(abv.T80, df, 0.842)
    return t * math.sqrt(2 * sw ** 2 / k)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('arms', nargs='+')
    ap.add_argument('--metric', default='rt', choices=list(RX) + ['cpup90', 'gpup90'])
    ap.add_argument('--settle', type=float, default=4.0)
    ap.add_argument('--target', type=float, default=0.1)
    ap.add_argument('--tsv', default='')
    o = ap.parse_args(argv)
    unit = 'fps' if o.metric == 'fps' else 'ms'
    per = []
    print(f'== launch-to-launch variance, metric {o.metric} ({unit}), settle {o.settle:g} s')
    print(f'  {"launch":44s} {"windows":>7s} {"mean":>9s} {"sd in":>8s}')
    rows = []
    for a in o.arms:
        marks, ws = windows(a, o.settle)
        ls = lines(a, o.metric, marks)
        vals = []
        for s, e, lab in ws:
            w = [x for x in ls if s <= x[0] <= e]
            if len(w) >= 1:
                vals.append(sum(x[1] * x[2] for x in w) / sum(x[2] for x in w))
        name = os.path.basename(os.path.normpath(a))
        if len(vals) >= 3:
            per.append(vals)
            print(f'  {name[:44]:44s} {len(vals):7d} {statistics.fmean(vals):9.3f} {statistics.stdev(vals):8.3f}')
        else:
            print(f'  {name[:44]:44s} {len(vals):7d}  (fewer than 3 windows with a line: left out)')
        rows.append((name, vals))
    if o.tsv:
        with open(o.tsv, 'w', encoding='utf-8') as fh:
            fh.write('launch\twindow\tvalue\n')
            for name, vals in rows:
                for i, v in enumerate(vals, 1):
                    fh.write(f'{name}\t{i}\t{v:.4f}\n')
    if len(per) < 3:
        print(f'INVALID: {len(per)} launch(es) with >= 3 windows (minimum 3)'); return 3
    sw, sb, icc, m = var_components(per)
    means = [statistics.fmean(w) for w in per]
    print(f'  launch means: {", ".join(f"{x:.3f}" for x in means)} (range {max(means) - min(means):.3f} {unit})')
    print(f'  within-launch sd {sw:.4f} {unit} (per {o.settle:g}+ s window), between-launch sd {sb:.4f} {unit}, ICC {icc:.2f}, '
          f'{m:.1f} windows per launch')
    print('  MDE of a launch-vs-launch A/B (n launches per arm):  ' +
          '  '.join(f'n={n}: {mde_launch(sw, sb, m, n):.3f}' for n in (2, 3, 4, 6, 8)))
    need = next((n for n in range(2, 101) if mde_launch(sw, sb, m, n) <= o.target), None)
    print(f'  launches per arm for MDE <= {o.target:g} {unit}: {need if need else "> 100"}'
          + (' (the between-launch sd alone sets a floor: alternate inside one launch instead)' if sb > 0 and not need else ''))
    print('  MDE of blocks alternated inside one launch (k pairs of windows): ' +
          '  '.join(f'k={k}: {mde_blocks(sw, k):.3f}' for k in (4, 8, 16, 32, 64)))
    kneed = next((k for k in range(2, 10001) if mde_blocks(sw, k) <= o.target), None)
    wlen = statistics.fmean((e - s).total_seconds() + o.settle for a in o.arms for s, e, _ in windows(a, o.settle)[1])
    print(f'  window pairs for MDE <= {o.target:g} {unit} inside one launch: {kneed if kneed else "> 10000"}'
          + (f' (= {kneed * 2 * wlen / 60:.0f} min at {wlen:.0f} s windows)' if kneed else ''))
    return 0


if __name__ == '__main__':
    sys.exit(main())
