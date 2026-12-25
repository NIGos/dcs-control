"""readout_farshare.py (2026-12-23, before any flight): F1's counter, by the line of research F\\TONIGHT.md. It can say NO-GO or OPEN; a GO needs a live lever, which does not exist.
  py -3 -I readout_farshare.py --run <round>    writes readout-f1.md / .json; exit 0 with any verdict
NO-GO: rt_ms of kind=far (patch + inst) under 0.10 ms AND far fragments (all - kept) under 20 % of all. OPEN: else, with the numbers: the pictures and a live lever come next. NO DATA: no 'far share' line with instrument=OK. Medians over the lines."""
import argparse
import glob
import json
import os
import re
import statistics as st
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no verdict on a background flight)


def read(log):
    ok, ms, fr, head, L = 0, {}, {}, '', open(log, encoding='utf-8', errors='replace')
    good = False
    for l in L:
        if 'far share: ' in l:
            good = 'instrument=OK' in l
            ok += good
            head = l.strip()[13:260] if good or not head else head
        elif good:
            m = re.search(r'far share items: cls=(\w+) kind=(\w+) .*?rt_ms=([\d.]+)', l)
            if m:
                ms.setdefault((m[1], m[2]), []).append(float(m[3]))
            m = re.search(r'far share fragments: cls=(\w+) all_f=(\d+) kept_f=(\d+)', l)
            if m:
                fr.setdefault(m[1], []).append((float(m[2]), float(m[3])))
    return ok, ms, fr, head


def judge(ok, ms, fr, head):
    if not ok or not ms or not fr:
        return 'NO DATA', head or 'no far share line'
    t = sum(st.median(v) for (c, k), v in ms.items() if k == 'far')
    a, k = sum(st.median([x[0] for x in v]) for v in fr.values()), sum(st.median([x[1] for x in v]) for v in fr.values())
    s = 100 * (a - k) / a if a else 0
    return ('NO-GO' if t < .10 and s < 20 else 'OPEN'), 'far draws %.3f ms of the render thread, %.0f %% of the right view\'s fragments, %d good looks; %s' % (t, s, ok, head)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--run', required=True)
    a, _ = p.parse_known_args()
    g = glob.escape(a.run)
    logs = sorted(glob.glob(os.path.join(g, 'rig', '*_*', 'DcsQvCull.log')) or glob.glob(os.path.join(g, 'DcsQvCull.log')))
    R = {os.path.basename(os.path.dirname(p)): judge(*read(p)) for p in logs}
    main_ = next((v for n, v in R.items() if '_heavy_' in n), next(iter(R.values()), ('NO DATA', 'no log')))   # the line is written for the heavy scene, parked; the low flight stands beside it
    v, why = main_[0], main_[1] + ''.join('; low flight: %s, %s' % x for n, x in R.items() if '_low_' in n)
    json.dump(dict(verdict='%s: %s' % (v, why)), open(os.path.join(a.run, 'readout-f1.json'), 'w', encoding='utf-8'), indent=1)
    open(os.path.join(a.run, 'readout-f1.md'), 'w', encoding='utf-8').write('# F1, far world once for both eyes: the count\n\n**%s**. %s\n' % (v, why))
    print('VERDICT F1 count: %s: %s' % (v, why))
    return 0


if __name__ == '__main__':
    sys.exit(main())
