"""Per-eye pass timing prototype: ON minus neighbouring OFF blocks of a gap run (blocks.csv), per step.

usage: py -I pep_report.py <stage folder with blocks.csv> [out.txt]
Metrics per block (frame means): GPU frame period (kind -1), passes span (-2), render-thread CPU ms (-4), G-buffer pass
GPU ms (kind 1 sum) and per call #0 #2 (periphery) #4 #6 (focus), GPU ms in all passes (sum of the kinds >= 1).
"""
import csv
import math
import sys
from collections import defaultdict


def main():
    folder = sys.argv[1]
    rows = list(csv.DictReader(open(folder + '\\blocks.csv')))
    run = max(int(r['run']) for r in rows)
    blocks = defaultdict(dict)  # block -> metric -> value
    info = {}
    for r in rows:
        if int(r['run']) != run:
            continue
        b = int(r['block'])
        info[b] = (int(r['step']), r['name'], int(r['on']), int(r['round']))
        k, o, m = int(r['kind']), int(r['occ']), float(r['ms_mean'])
        if int(r['n']) == 0:
            continue
        d = blocks[b]
        if k == -1: d['period'] = m
        elif k == -2: d['span'] = m
        elif k == -4: d['cpu'] = m
        elif k == 1 and o == -1: d['gbuf'] = m
        elif k == 1 and o in (0, 2, 4, 6): d['gb%d' % o] = m
        if k >= 1 and o == -1:
            d['busy'] = d.get('busy', 0.0) + m
    metrics = ['period', 'busy', 'gbuf', 'gb0', 'gb2', 'gb4', 'gb6', 'cpu']
    names = {}
    deltas = defaultdict(lambda: defaultdict(list))
    offs = defaultdict(list)
    nb = max(blocks) + 1 if blocks else 0
    for b in range(nb):
        if b not in info:
            continue
        step, name, on, rnd = info[b]
        if not on:
            for m in metrics:
                if m in blocks[b]:
                    offs[m].append(blocks[b][m])
            continue
        names[step] = name
        for m in metrics:
            a, c = blocks.get(b - 1, {}).get(m), blocks.get(b + 1, {}).get(m)
            x = blocks[b].get(m)
            if x is None or a is None or c is None:
                continue
            deltas[step][m].append(x - (a + c) / 2)
    out = []
    out.append('run %d, %s: ON minus neighbouring OFF, ms per frame, mean +- standard error over the pairs (n)' % (run, folder))
    out.append('OFF means: ' + ', '.join('%s %.3f' % (m, sum(v) / len(v)) for m, v in offs.items() if v))
    hdr = '%-10s %3s ' % ('step', 'n') + ' '.join('%15s' % m for m in metrics)
    out.append(hdr)
    for step in sorted(names):
        cells = []
        n = 0
        for m in metrics:
            v = deltas[step][m]
            if not v:
                cells.append('%15s' % '-')
                continue
            n = max(n, len(v))
            mu = sum(v) / len(v)
            se = math.sqrt(sum((x - mu) ** 2 for x in v) / (len(v) - 1) / len(v)) if len(v) > 1 else 0
            cells.append('%+7.3f+-%.3f' % (mu, se))
        out.append('%-10s %3d ' % (names[step], n) + ' '.join('%15s' % c for c in cells))
    text = '\n'.join(out)
    print(text)
    if len(sys.argv) > 2:
        open(sys.argv[2], 'w').write(text + '\n')


main()
