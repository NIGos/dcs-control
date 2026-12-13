"""A/A pool (method audit 2026-12-09, VERDICTS.md G11 re-measure): every start of one or more runs that flew the A/A preamble
("aa 1" / "aa 2" marks, 45 s each, no key change: block 5 and factorial starts) gives two windows of the same launch. Pooled
across starts they re-measure the G11 instrument WITH DCS IN FRONT (the old G11, sw 0.118 / sb 0.132 ms on 2 df, was taken
with DCS in the background). Read only; standard library; readout_block5.read_start reads the windows.

  py -3 -I readout_aa_pool.py --run <runs\\<stamp>> [--run ...] [--out <file.md>]

Per start: the two windows' mean frame interval (mean of 1000 / fps, settle dropped) and render-thread cycles (rt_us/f, incl.
the barrier spin); a window that is dirty (user active, other processes, governor, DCS NOT IN FRONT: rb2.dirty) or has no perf
line drops the start (reason printed). Groups: FG off / FG on (the arm's profile.json frameGen; else "FG ?").
Per group with k clean launches, frame interval (rt likewise):
  launch mean   (w1 + w2) / 2
  sw            within-launch sd of one window = sqrt(mean((w1 - w2)^2) / 2)
  sb            between-launch sd = sqrt(max(0, var(launch means) - sw^2 / 2)), k - 1 df; needs >= MIN_LAUNCHES (3)
  MDE           2.802 x sqrt(2) x sd_launch, sd_launch = sqrt(sb^2 + sw^2 / 2): the smallest cross-launch difference of
                one start per arm shown at 80 % power, two-sided 5 % (the G11 rule)
Exit 0 when the table was written.
"""
import argparse, glob, json, math, os, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402
import readout_block5 as r5  # noqa: E402

MIN_LAUNCHES = 3
G11_OLD = {'sw': 0.118, 'sb': 0.132, 'df': 2}      # lab, FG off, DCS in the background


def arm_dirs(run):
    rig = os.path.join(run, 'rig') if os.path.isdir(os.path.join(run, 'rig')) else run
    return sorted(d for d in glob.glob(os.path.join(rig, '*')) if os.path.isfile(os.path.join(d, 'marks.tsv')))


def fg_group(arm):
    try:
        v = json.load(open(os.path.join(arm, 'profile.json'), encoding='utf-8-sig')).get('frameGen')
    except (OSError, ValueError, AttributeError):
        v = None
    if v is None or v == '':
        return 'FG ?'
    return 'FG off' if str(v).lower() == 'off' else 'FG on'


def start_row(arm):
    """(group, w1, w2, why) of one start, w = {'ft', 'rt'}; why = '' for a clean start, else the reason it is left out;
    None when the start has no A/A marks."""
    mk = rb.marks(arm)
    if not any(lab in ('aa 1', 'aa 2') for _, lab in mk):
        return None
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    aa, _ = r5.read_start(arm, tl)
    g = fg_group(arm)
    if len(aa) < 2:
        return g, None, None, 'only one A/A window'
    a1, a2 = aa[0][1], aa[1][1]
    why = '; '.join(a1['dirty'] + a2['dirty'])
    if not why and (a1['ft'] is None or a2['ft'] is None):
        why = 'no perf line in an A/A window'
    return g, a1, a2, why


def stats(pairs):
    """pairs [(w1, w2)] of one endpoint -> dict(k, mean, sw, sb, sd, mde, df) (sb / mde None under MIN_LAUNCHES)."""
    k = len(pairs)
    if not k:
        return None
    means = [(a + b) / 2 for a, b in pairs]
    sw = math.sqrt(statistics.fmean((a - b) ** 2 for a, b in pairs) / 2)
    out = dict(k=k, mean=statistics.fmean(means), sw=sw, sb=None, sd=None, mde=None, df=k - 1)
    if k >= MIN_LAUNCHES:
        sb = math.sqrt(max(0.0, statistics.variance(means) - sw * sw / 2))
        sd = math.sqrt(sb * sb + sw * sw / 2)
        out.update(sb=sb, sd=sd, mde=2.802 * math.sqrt(2) * sd)
    return out


def f(v, p=3):
    return '-' if v is None else f'{v:.{p}f}'


def pool(runs):
    """(markdown lines, {group: {'ft': stats, 'rt': stats}})."""
    rows, left, groups = [], [], {}
    for run in runs:
        for arm in arm_dirs(run):
            r = start_row(arm)
            if r is None:
                continue
            g, a1, a2, why = r
            name = f'{os.path.basename(os.path.normpath(run))}/{os.path.basename(arm)}'
            if why:
                left.append(f'{name} ({g}): {why}')
                continue
            groups.setdefault(g, []).append((name, a1, a2))
            rows.append(f'| {name} | {g} | {a1["ft"]:.3f} | {a2["ft"]:.3f} | {f(a1["rt"])} | {f(a2["rt"])} |')
    res = {g: {key: stats([(a[key], b[key]) for _, a, b in v if a[key] is not None and b[key] is not None]) for key in ('ft', 'rt')}
           for g, v in groups.items()}
    L = ['## A/A pool: the G11 instrument with DCS in front (readout_aa_pool.py)', '',
         f'Runs: {", ".join(os.path.basename(os.path.normpath(r)) for r in runs)}. Starts with "aa 1" / "aa 2" marks; a start with a dirty A/A '
         f'window (DCS not in front, user active, other processes, governor) is left out. Old G11: sw {G11_OLD["sw"]} / sb {G11_OLD["sb"]} ms '
         f'on {G11_OLD["df"]} df, FG off, DCS in the background.', '']
    if rows:
        L += ['| start | group | frame interval w1 | w2 | rt cycles w1 | w2 |', '|---|---|---|---|---|---|'] + rows + ['']
    L += ['| group | endpoint | launches (df) | mean ms | sw (within) | sb (between) | sd launch | MDE (80 %, 1 start per arm) |', '|---|---|---|---|---|---|---|---|']
    for g in sorted(res):
        for key, lab in (('ft', 'frame interval'), ('rt', 'render-thread cycles incl. barrier spin')):
            s = res[g][key]
            if s is None:
                L.append(f'| {g} | {lab} | 0 | - | - | - | - | - |'); continue
            L.append(f'| {g} | {lab} | {s["k"]} ({s["df"]}) | {s["mean"]:.3f} | {s["sw"]:.3f} | {f(s["sb"])} | {f(s["sd"])} | {f(s["mde"], 2)} |')
    short = [g for g in sorted(res) if res[g]['ft'] and res[g]['ft']['k'] < MIN_LAUNCHES]
    if short:
        L.append(f'\n{", ".join(short)}: under {MIN_LAUNCHES} clean launches: the between-launch sd is not estimated (G11 needs >= {MIN_LAUNCHES}).')
    if not res:
        L.append('\nNO DATA: no start with two clean A/A windows.')
    if left:
        L += ['', 'Left out: ' + '; '.join(left)]
    return L, res


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', action='append', required=True)
    ap.add_argument('--out', default='')
    a = ap.parse_args(argv)
    L, _ = pool(a.run)
    out = a.out or os.path.join(a.run[0], 'readout-aa-pool.md')
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(L) + '\n')
    print('\n'.join(L))
    print('wrote', out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
