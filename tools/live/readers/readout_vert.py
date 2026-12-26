"""readout_vert.py (2026-12-23, before any flight): the count of the third terrain item class ([Diag] VertItems), by the lines of research H\\TONIGHT.md.
  py -3 -I readout_vert.py --run <round>    exit 0 with any verdict
NO-GO: against above 0 in any line (a record that draws although its bucket is empty), or empty_ms_frame (median) at or below 0.05 ms in both scenes. INVALID: a column that has items without checks
(2026-12-23: the first counter held only the first run of each read frame against its buckets, so against=0 spoke for one pass; checks= and against= stand in each column's line since
6423887d), or outside / odd / faults / not_copied above 0; the reason names the column. Only SKIP FLIES NEXT clears the part vertskip. SKIP FLIES NEXT: else; the count itself proves no gain, the skip needs its own A/B (lower bound of the net gain above 0). NO DATA: no line with items."""
import argparse
import glob
import os
import re
import statistics as st
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no verdict on a background flight)


def read(p):
    R, items, cols = [], 0, {}
    for l in open(p, encoding='utf-8', errors='replace'):
        if 'vert items: v=1' in l:
            R.append({k: float(v) for k, v in re.findall(r'(\w+)=(\d+(?:\.\d+)?)', l)})
        m = re.search(r'vert items (?!all:)([^:=]+): items=', l)
        if m:  # a column is printed only when it had items
            c = cols.setdefault(m[1], [0, 0, True])
            k = re.search(r' checks=(\d+) against=(\d+)', l)
            q = re.search(r' read_items=(\d+)', l)
            if m[1].strip() == 'gbuffer-x' and q and q[1] == '0' and k and k[1] == k[2] == '0':  # not a pass: the label of the first one or two frames, before the views have names; judged later under its own column (H, 2026-12-23)
                if not c[0]: del cols[m[1]]
                continue
            cols[m[1]] = [c[0] + int(k[1]), c[1] + int(k[2]), c[2]] if k else [c[0], c[1], False]
        m = re.search(r'vert items all: items=([\d.]+).*? empty=([\d.]+)%', l)
        if m:
            items = max(items, float(m[1]))
    return R, items, cols


def judge(D):
    said, ms, bad = [], [], []
    for n, (R, items, cols) in D.items():
        if not R or not items:
            said.append('%s: no items' % n)
            continue
        e = st.median(r.get('empty_ms_frame', 0) for r in R)
        s = {k: sum(r.get(k, 0) for r in R) for k in ('against', 'checks', 'odd', 'outside', 'faults', 'not_copied', 'lost')}
        ms.append(e)
        why = ['no line of a column'] if not cols else ['this package counts no checks by column'] if not all(c[2] for c in cols.values()) else ['no checks in ' + k for k, c in cols.items() if not c[0]]
        why += ['%s %d' % (k, s[k]) for k in ('outside', 'odd', 'faults', 'not_copied') if s[k]]
        against = [k for k, c in cols.items() if c[1]]
        bad += ['NO-GO'] if s['against'] or against else ['INVALID'] if why else []
        said.append('%s: %sempty_ms_frame %.3f, %s, by column %s' % (n, ''.join(x + ', ' for x in (['AGAINST in ' + ' + '.join(against)] if against else []) + (['NOT SHOWN: ' + ' + '.join(why)] if why else [])), e,
                    ', '.join('%s %d' % x for x in s.items()), ' '.join('%s %d/%d' % (k, c[0], c[1]) for k, c in cols.items())))
    if not ms:
        return 'NO DATA', '; '.join(said)
    v = 'NO-GO' if 'NO-GO' in bad or len(ms) > 1 and max(ms) <= .05 else 'INVALID' if bad else 'OPEN, one scene missing' if len(ms) < 2 else 'SKIP FLIES NEXT'
    return v, '; '.join(said)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--run', required=True)
    a = p.parse_args()
    g = glob.escape(a.run)
    L = sorted(glob.glob(os.path.join(g, 'rig', '*_*', 'DcsQvCull.log')) or glob.glob(os.path.join(g, '*', 'DcsQvCull.log')))
    v, why = judge({(re.search(r'_(heavy|low)_', os.path.dirname(x)) or [0, os.path.basename(os.path.dirname(x))])[1]: read(x) for x in L}) if L else ('NO DATA', 'no log')
    print('VERDICT vert: %s: %s' % (v, why))
    return 0


if __name__ == '__main__':
    sys.exit(main())
