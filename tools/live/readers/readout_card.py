r"""readout_card.py: did the power limit hold the graphics card back in a round? Any round of the rig since 2026-12-16 (its sampler writes <run>\card.tsv).

  py -3 -I readout_card.py <round or run folder> [...]

A REPORT, read only. Counted are the seconds between a start's first and last mark with the card at 50 % load or more. Per start: power (mean, 95th percentile),
the limit in force, graphics clock (mean, lowest, highest), temperature; `capped` is the share of those seconds with the driver's reason "power limit" (bit 0x4),
`counter` the driver's own count of that time over the same stretch; `other` the remaining reasons but idle (0x1), as bits.
"binds" from 5 % of either. It says that the clock was held, not what a higher limit would give: that needs a flight with another limit, the pilot's to set.
"""
import datetime as dt
import glob
import os
import statistics as st
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no verdict on a background flight)


def rows(path):
    with open(path, encoding='utf-8-sig', errors='replace') as fh:
        ls = [l.rstrip('\r\n').split('\t') for l in fh]
    return [dict(zip(ls[0], l)) for l in ls[1:] if len(l) == len(ls[0])] if ls else []


def when(s):
    return dt.datetime.fromisoformat(s[:26])


def start(run):
    """The figures of one start, or None: no card.tsv, or no loaded second between its marks."""
    if not os.path.exists(os.path.join(run, 'card.tsv')) or not os.path.exists(os.path.join(run, 'marks.tsv')):
        return None
    m = [when(r['time']) for r in rows(os.path.join(run, 'marks.tsv'))]
    v = []
    for r in rows(os.path.join(run, 'card.tsv')):
        try:
            x = dict(t=when(r['time']), load=float(r['gpuUtil']), w=float(r['power.draw.instant']), limit=float(r['enforced.power.limit']), mhz=float(r['clocks.gr']),
                     temp=float(r['temperature.gpu']), why=int(r['clocks_event_reasons.active'], 16), cap=int(r['clocks_event_reasons_counters.sw_power_cap']))
        except (KeyError, ValueError):
            continue
        if m and m[0] <= x['t'] <= m[-1]:
            v.append(x)
    sec = (v[-1]['t'] - v[0]['t']).total_seconds() if v else 0
    counter = 100 * (v[-1]['cap'] - v[0]['cap']) / 1e6 / sec if sec else 0
    v = [x for x in v if x['load'] >= 50]
    if not v:
        return None
    other, w = 0, sorted(x['w'] for x in v)
    for x in v:
        other |= x['why'] & ~0x5
    capped = 100 * st.mean(bool(x['why'] & 4) for x in v)
    return dict(seconds=len(v), w=st.mean(w), w95=w[int(0.95 * (len(w) - 1))], limit=v[-1]['limit'], mhz=st.mean(x['mhz'] for x in v), lowest=min(x['mhz'] for x in v),
                highest=max(x['mhz'] for x in v), temp=st.mean(x['temp'] for x in v), capped=capped, counter=counter, other=f'{other:#x}' if other else '-', binds=max(capped, counter) >= 5)


def main(argv):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    if not argv:
        print(__doc__)
        return 2
    print('| start | s | W mean / p95 | limit | MHz mean / low / high | degrees | capped % | counter % | other | power limit |\n|' + '---|' * 10)
    for a in argv:
        for run in sorted(os.path.dirname(p) for p in [os.path.join(a, 'marks.tsv')] + glob.glob(os.path.join(glob.escape(a), 'rig', '*', 'marks.tsv')) if os.path.exists(p)):
            x = start(run)
            print(f'| {os.path.basename(os.path.normpath(run))} | ' + ('no card.tsv, or no loaded second |' if x is None else
                  f'{x["seconds"]} | {x["w"]:.0f} / {x["w95"]:.0f} | {x["limit"]:.0f} | {x["mhz"]:.0f} / {x["lowest"]:.0f} / {x["highest"]:.0f} | {x["temp"]:.0f} | {x["capped"]:.0f} | '
                  f'{x["counter"]:.0f} | {x["other"]} | {"binds" if x["binds"] else "does not bind"} |'))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
