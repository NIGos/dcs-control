"""Budget of an own terrain renderer (OWN-RENDERER.md, sections 4 and 9). Arithmetic only.

[M] measured, [E] estimate. The prices of replay, restore and requests come from restore_bench.exe's result file.
Usage: py -3 -I budget.py [result file]
"""
import collections
import os
import re
import statistics as st
import sys

ITEMS = 5433        # [M] G-buffer items per heavy frame, census 2026-12-08 (749+802+778+804+411+720+438+731)
STOCK = 887         # [M] ns per item, net of the instrument, 16 windows (ledger row g-buffer-terrain-recorder-b1)
WALK = {'warm': 6.2, 'cold': 45.7}      # [M] walk_bench: list, hash, 256-byte record
LIVE = {'warm': 21, 'cold': 74}         # [M] price of a line x [S] which fields; warm: one cold line, two dependent ones for instancers
TAKE = {'warm': 147, 'cold': 238}       # [M] item_price_bench: an item DCS draws is read for the next time
CHECK = 710                             # [M] ns, the archived shadow recorder's full check; share of records checked per frame [E]
LINE = re.compile(r'^  (scattered|whole effects)\s+(\S.*?)\s{2,}(-?[\d.]+) \+- ([\d.]+) \|')
MIX = re.compile(r'^mix (scattered|whole effects)\s+seed 1: stock (\d+) of (\d+).*runs (\d+)')


def solve(a, y):
    """Least squares by the normal equations."""
    n = len(a[0])
    m = [[sum(r[i] * r[j] for r in a) for j in range(n)] + [sum(r[i] * v for r, v in zip(a, y))] for i in range(n)]
    for i in range(n):
        p = max(range(i, n), key=lambda k: abs(m[k][i]))
        m[i], m[p] = m[p], m[i]
        for k in range(n):
            if k != i:
                f = m[k][i] / m[i][i]
                m[k] = [x - f * z for x, z in zip(m[k], m[i])]
    return [m[i][n] / m[i][i] for i in range(n)]


def read(path):
    """(trace, share, temperature, mix, arm) -> ns per item of ours, one per process; and the replay's price per item of ours."""
    v, fit, mixes, key = collections.defaultdict(list), collections.defaultdict(list), {}, None
    for s in open(path, encoding='utf-8-sig'):
        m = re.match(r'== (\S+), stock (\d+) %, cold (\d+) MB', s)
        if m:
            key = (m.group(1), int(m.group(2)), 'cold' if m.group(3) != '0' else 'warm')
        m = MIX.match(s)
        if m:
            mixes[m.group(1)] = [int(x) for x in m.groups()[1:]]
        m = LINE.match(s)
        if m:
            v[key + (m.group(1), m.group(2).split()[0])].append(float(m.group(3)))
            if m.group(2).startswith('N1'):
                stock, n, _ = mixes[m.group(1)]
                fit[key[2]].append(([n - stock, stock], float(m.group(3)) * (n - stock)))
    replay = {t: solve([a for a, _ in r], [y for _, y in r]) for t, r in fit.items()}
    return v, replay


def price(v, arm, share, t, how=st.mean):
    """Mean over the processes; `how` joins the two patterns of stock items (and the two traces at 5 %)."""
    return how([st.mean(x) for k, x in v.items() if k[1] == share and k[2] == t and k[4] == arm])


def net(own, share, take, items=ITEMS, stock=STOCK):
    s = share / 100
    return items * (stock - (1 - s) * own - s * (stock + take)) / 1e6


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    v, rep = read(sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, 'restore-result-2026-12-15-rtx5090.txt'))
    for t in ('warm', 'cold'):
        print('%s: our replay %.0f ns per item, an item drawn by the bench as DCS does %.0f' % (t, *rep[t]))
        for s in (5, 10, 20):
            print('  stock %2d %%: ' % s + '  '.join('%s %.0f..%.0f' % (a, price(v, a, s, t, min), price(v, a, s, t, max))
                                                   for a in ('E', 'L', 'I', 'P', 'QC', 'QV', 'QR', 'QI')))
    own = {}
    for t, roll in (('warm', 0), ('cold', 1 / 64)):
        for s in (5, 10, 20):
            part = dict(replay=rep[t][0], walk=WALK[t], live=LIVE[t], requests=price(v, 'QV' if t == 'cold' else 'QC', s, t), restore=price(v, 'E', s, t),
                        rolling=roll * (CHECK + TAKE[t]))
            own[t, s] = sum(part.values())
            print('%s, stock %2d %%: %s = %.0f ns an own item; net %.2f ms' % (
                t, s, ' '.join('%s %.0f' % x for x in part.items()), own[t, s], net(own[t, s], s, TAKE[t])))
    high = rep['cold'][0] + 2 * WALK['cold'] + 170 + price(v, 'QV', 20, 'cold', max) + price(v, 'P', 10, 'cold', max) + (CHECK + 238) / 16
    low = net(own['warm', 5], 2, TAKE['warm'])
    mid = net(own['cold', 5], 5, TAKE['cold'])
    print('LOW %.2f (warm, 2 %% stock)  CENTRAL %.2f (cold, 5 %%, full view check)  HIGH COST %.2f (cold, 15 %%, full view check, all bound again: %.0f ns)' % (
        low, mid, net(high, 15, 238), high))
    for line in (1.5, 1.0):
        s = next(x for x in range(0, 100) if net(own['cold', 5] + (own['cold', 20] - own['cold', 5]) * max(0, x - 5) / 15, x, 238) < line)
        print('central falls under %.1f ms at %d %% of items left to DCS; at 5 %% when stock is under %.0f ns an item' % (
            line, s, next(p for p in range(1000) if net(own['cold', 5], 5, 238, stock=p) >= line)))
    live = own['cold', 5] - price(v, 'QV', 5, 'cold') - price(v, 'E', 5, 'cold') + 285
    print("with the archived recorder's flown 285 ns for restore and requests: net %.2f" % net(live, 5, 238))

    # On top of a reuse across the three later views that gains r: ours everywhere instead of it, or ours in the first view only beside it.
    first = 1551
    alone = net(own['cold', 5], 5, 238, first, 1180)                        # [M] first view 1.83 ms / 1,551 items
    for r in (0.8, 1.3):
        print('on top of a reuse that gains %.1f: instead of it %.2f, beside it (first view) %.2f, and up to %.2f for the taking it no longer needs' % (
            r, mid - r, alone, first * 238 / 1e6))

    # Section 9, the wider version. Executing a recorded list, ns per draw [M]: 69 (archived terrain recorder, flown), 87 (d3d12_wrapper_bench,
    # 85.7 us for a list of about 990 draws), 134 (shipped cascade replay, flown). A list also costs LIST ns: 2.7 us to put the state back, 1.2 us fixed.
    print('wide version:')
    execute = {'low': 134, 'central': 87, 'high': 69}
    direct = rep['cold'][0]
    b = {}
    for n, p in (('low', 0.10), ('central', 0.05), ('high', 0.05)):
        b[n] = lists(p, direct - execute[n])
        print('  (b) %s: stock %2.0f %% scattered, %d ns a draw: a list pays from %.0f items, %.0f %% of ours are in such runs, gain %.2f ms; with no breaks %.2f' % (
            n, p * 100, execute[n], LIST / (direct - execute[n]), *b[n], ITEMS * (1 - p) * (direct - execute[n]) / 1e6))
    print('  (b) worker time: %.1f-%.1f ms a frame for the G-buffer, %.1f-%.1f for the cascades' % tuple(n * x / 1e6 for n in (ITEMS, CASC) for x in (410, 710)))
    c = direct + WALK['cold'] + LIVE_INST + 64 + price(v, 'E', 5, 'cold') + (CHECK + 238) / 64     # [M] 64: a request per cascade item, flown
    a, al = {}, {}
    for n, ms, x, s in (('low', 1.23, c, 10), ('central', 1.61, c, 5), ('high', 2.52, c * 1.4, 5)):     # 1.4: the 28 ms frame against 20
        a[n] = net(x, s, 238, CASC, ms * 1e6 / CASC)
        al[n] = CASC * (1 - s / 100) * (direct - execute[n]) / 1e6 - 8 * LIST / 1e6        # depth only: any order, two lists a cascade
        print('  (a) %s: stock %.2f ms, %.0f ns an own item: net %.2f ms; played as lists %+.2f' % (n, ms, x, a[n], al[n]))
    print('  (a) net under 0.4 ms when stock is under %d ns an item' % next(p for p in range(3000) if net(c, 5, 238, CASC, p) >= 0.4))
    narrow = {'low': net(high, 15, 238), 'central': mid, 'high': low}
    for n in a:
        print('  (c) %s: narrow %.2f + cascades %.2f + lists %.2f = %.2f ms' % (n, narrow[n], a[n], b[n][1] + al[n], narrow[n] + a[n] + b[n][1] + al[n]))


LIST = 3900
CASC = 1638         # [M] terrain items of the cascades, census 2026-12-08: all but 3 are instancers
LIVE_INST = 110     # [E] live fields of an instancer, cold: one cold line and two dependent ones


def lists(p, gain):
    """Runs between stock items scattered at share p: (% of our items in runs long enough for a list, ms gained by lists there)."""
    n = inside = ns = 0
    for k in range(1, 3000):
        runs = ITEMS * p * p * (1 - p) ** k
        n += runs * k
        if k * gain > LIST:
            inside += runs * k
            ns += runs * (k * gain - LIST)
    return 100 * inside / n, ns / 1e6


if __name__ == '__main__':
    main()
