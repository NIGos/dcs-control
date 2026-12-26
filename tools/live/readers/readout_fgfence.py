"""readout_fgfence.py (2026-12-23, written before any flight): J1, OFXR 0276 flow_fence_per_eye 0 / 1 (read once a session) at fixed 2X with the GPU at its limit (fly-r12-fgfence.ps1).

  py -3 -I readout_fgfence.py --run <round>        writes readout-fgfence.md / .json; exit 0 with any verdict
  py -3 -I readout_fgfence.py --log <ofxr log>     the numbers of one log
  py -3 -I readout_fgfence.py --early --arm <run>\\early --item fgfence     the rig's watchdog: 3 = no foveated pair with an optical flow in the log, the key cannot act

Window of a start: the last 100 s before the write of release_offset_unfit=1 that ends its part. The START is the unit (t over starts, one-sided 95 %).
  unwritten   generated frames handed to the runtime before they were written (presenter_transition 405), % of the real frames
  wait        the pair's optical-flow wait (nvidia_gpu_stages b + c), ms, mean; and the share over 5 ms
  late        submissions over 2 ms late, % of all (corrected 2026-12-23 after the flight: it had counted the once-a-second records, so the first reading's 'late equal' said nothing)
  real   real frames a second (the price)
The same bytes are the bench's part (STEREO_LAYERS: equal hashes at 2X and 3X); without its pass no GO.
GO     unwritten is lower at 1, its upper bound below 0, late and real frames not proven worse.
NO-GO  its lower bound at or above 0, or late or real frames proven worse.
OPEN   else, with the number. INVALID: a start under 80 s, not 1.9 to 2.1 images a real frame, or over 45 real frames a second (then no pair runs into DCS's next frame and the key has no work)."""
import argparse
import glob
import json
import math
import os
import re
import statistics as st
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no verdict on a background flight)

R = re.compile(rb'ms=([\d.]+) tid=\d+ phase=(\w) op=(\w+) result=(-?\d+) dur_us=\d+ a=(\d+) b=(\d+) c=(\d+)')
T95 = {1: 6.314, 2: 2.920, 3: 2.353, 4: 2.132}


def numbers(path):
    E = []
    for raw in open(path, 'rb'):
        m = R.search(raw)
        if m and m[3] in (b'app_end_frame', b'submission_timing', b'presenter_transition', b'nvidia_gpu_stages', b'live_settings', b'latency_status', b'synthesis_busy'):
            E.append((float(m[1]) / 1000, m[2], m[3].decode(), int(m[4]), int(m[5]), int(m[6]), int(m[7])))
    ends = [t for t, _, o, r, *_ in E if o == 'live_settings' and r == 237]
    if not E:
        return None
    z = max(ends) if ends else E[-1][0]
    ends = [t for t in ends if t < z - 60]
    a = max([z - 100] + [t + 5 for t in ends])
    W = [e for e in E if a <= e[0] <= z]
    real = sum(o == 'app_end_frame' and p == b'B' for _, p, o, *_ in W)
    x = [r % 10 for _, _, o, r, *_ in W if o == 'latency_status']
    w = [(b + c) / 1000 for _, _, o, _, _, b, c in W if o == 'nvidia_gpu_stages']
    if not real or not w:
        return dict(sec=z - a, real=real / max(1, z - a), pairs=len(w))
    lanes = lambda v: sum(v >> s & 0xffff for s in (0, 16, 32, 48))  # noqa: E731
    T = [(a_, b) for _, _, o, r, a_, b, _ in W if o == 'submission_timing' and r == 1]
    n = lambda o, q: sum(k == o and r == q for _, _, k, r, *_ in W)  # noqa: E731
    return dict(sec=z - a, real=real / (z - a), mult=st.median(x) if x else None, unwritten=100 * n('presenter_transition', 405) / real, late=100 * sum(lanes(b) for _, b in T) / max(1, sum(lanes(a_) for a_, _ in T)),
                wait=st.fmean(w), over5=100 * sum(v > 5 for v in w) / len(w), busy=60 * n('synthesis_busy', 1) / (z - a), pairs=len(w))


def diff(a, b):
    """(mean of b - a, lower, upper) over starts."""
    d, k = st.fmean(b) - st.fmean(a), len(a) + len(b) - 2
    if k < 1:
        return d, None, None
    v = (sum((x - st.fmean(a)) ** 2 for x in a) + sum((x - st.fmean(b)) ** 2 for x in b)) / k
    h = T95.get(k, 1.9) * math.sqrt(v * (1 / len(a) + 1 / len(b)))
    return d, d - h, d + h


def judge(S):
    bad = ['%s: %s' % (n, w) for n, _, x in S for w in ['no pairs' if not x or 'wait' not in x else '%.0f s' % x['sec'] if x['sec'] < 80 else 'x%s' % x['mult'] if x['mult'] != 2 else '%.1f real frames a second' % x['real'] if x['real'] > 45 else ''] if w]
    A, B = [x for _, v, x in S if v == 0 and x and 'wait' in x], [x for _, v, x in S if v == 1 and x and 'wait' in x]
    if bad or not A or not B:
        return 'INVALID', '; '.join(bad) or 'a side is missing'
    D = {k: diff([x[k] for x in A], [x[k] for x in B]) for k in ('unwritten', 'wait', 'over5', 'late', 'real')}
    f = lambda k, u: '%s %+.2f%s%s' % (k, D[k][0], u, '' if D[k][1] is None else ' (%+.2f to %+.2f)' % D[k][1:])  # noqa: E731
    said = '; '.join([f('unwritten', ' points'), f('wait', ' ms'), f('over5', ' points'), f('late', ' points'), f('real', ' fps')])
    m, lo, hi = D['unwritten']
    if lo is None:
        return 'OPEN', 'one start of each value: ' + said
    worse = D['late'][1] > 0 or D['real'][2] < 0
    return ('NO-GO' if worse or lo >= 0 else 'GO' if hi < 0 else 'OPEN'), said


def main():
    p = argparse.ArgumentParser()
    for a in ('--run', '--log', '--arm', '--item'):
        p.add_argument(a, default='')
    p.add_argument('--early', action='store_true')
    a, _ = p.parse_known_args()
    if a.log:
        print(numbers(a.log))
        return 0
    if a.early:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import early
        probs, info = early.common(a.arm, None, module=True, need_marks=False)
        L = sorted(glob.glob(os.path.join(glob.escape(a.arm), 'ofxr-bridge-flight-*.log')))
        n = sum(b'op=nvidia_gpu_stages' in l for l in open(L[-1], 'rb')) if L else 0
        (info if n > 50 else probs).append('%d optical-flow pairs in the frame generation log' % n)
        return early.finish(probs, info)
    S = []
    for d in sorted(glob.glob(os.path.join(glob.escape(a.run), 'rig', 'fgfence_f*_*'))):
        m = re.search(r'fgfence_f(\d)', os.path.basename(d))
        L = sorted(glob.glob(os.path.join(glob.escape(d), 'ofxr-bridge-flight-*.log')))
        if m:
            S.append((os.path.basename(d), int(m[1]), numbers(L[-1]) if L else None))
    v, why = judge(S) if S else ('NO DATA', 'no start')
    o = ['# J1, a flow fence per eye: ' + v, '', why, ''] + ['- %s (key %d): %s' % (n, k, ', '.join('%s %.2f' % (q, w) for q, w in (x or {}).items() if w is not None)) for n, k, x in S]
    json.dump(dict(verdict='%s: %s' % (v, why), starts=S), open(os.path.join(a.run, 'readout-fgfence.json'), 'w', encoding='utf-8'), indent=1)
    open(os.path.join(a.run, 'readout-fgfence.md'), 'w', encoding='utf-8').write('\n'.join(o) + '\n')
    print('\n'.join(o))
    return 0


if __name__ == '__main__':
    sys.exit(main())
