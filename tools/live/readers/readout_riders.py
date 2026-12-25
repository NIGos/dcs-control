r"""readout_riders.py: the count behind the last block of fly-r12-levers.ps1 -Riders (start B).   py -3 -I readout_riders.py --run <round>     writes readout-riders.json and .md; exit 0
PRE-REGISTERED 2026-12-23, before the flight. A count of one stretch; there is no scatter to average, the bounds are the counter's own least and most.
A1  one walk for four views, the last line 'terrain hold beside the skip: one walk:' (60 s, one frame in 16 judged, 100 judged frames wanted). GO to build: net_ms least above 0. NO-GO: most at or below 0. OPEN: else.
    Requests and the third class's runs are not charged in it, the line says so: GO means build and measure, not ship. Expected 0.3 to 0.8 ms, at most 1.92.
H3  is not counted any more (2026-12-24): the log line holds no total, so its share cannot be read, and no decision waits for it (EmptyItemSkip goes through its hook)."""
import glob
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no verdict on a background flight)

run = sys.argv[sys.argv.index('--run') + 1]
walk = ''
for p in sorted(glob.glob(os.path.join(glob.escape(run), 'rig', '*', 'DcsQvCull.log'))):
    for l in open(p, encoding='utf-8', errors='replace'):
        if 'one walk: put down' in l:
            walk = l.strip()
m = re.search(r'net_ms least=(-?[\d.]+) most=(-?[\d.]+)', walk)
if not m or 'NOT ENOUGH FRAMES' in walk:
    a = 'NO DATA' + (' (not enough frames)' if m else ' (no line)')
else:
    lo, hi = float(m[1]), float(m[2])
    a = '%s: net %.3f to %.3f ms a frame' % ('GO to build' if lo > 0 else 'NO-GO' if hi <= 0 else 'OPEN', lo, hi)
v = 'A1 ' + a
json.dump(dict(verdict=v, walk=walk), open(os.path.join(run, 'readout-riders.json'), 'w', encoding='utf-8'), indent=1)
open(os.path.join(run, 'readout-riders.md'), 'w', encoding='utf-8').write('# riders: %s\n\n%s\n' % (v, walk))
print('VERDICT riders: ' + v)
