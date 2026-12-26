r"""told_time.py (2026-12-26): was DCS told the time at which its frames are really shown? From an OFXR flight log alone (no replay): each real submission of the presenter against the display time DCS had for that frame.
  py -3 -I -X utf8 told_time.py <ofxr-bridge-flight log>...
Findings OLP-1 and OLP-2 (artifacts\refactor-1225\static\layer-ofxr-layer-pacing.md): Auto with "Only when needed" could tell DCS a time one or more whole periods off for seconds. The matching is that of the review's
replay script. It holds for adaptive cadence only: a fixed 2X or 3X tells the time in another way, so only windows flown on Auto are judged.
  off      real frames at 2 or 3 shown a whole period or more away from the told time
  long     seconds in runs of 0.5 s and more with the same wrong period; longest: the longest such run
  held     adaptive_switch 15: the layer itself sees the wrong period and puts the correction off (OLP-1/2's quickest sign)"""
import collections
import re
import sys

RX = re.compile(rb'seq=(\d+) ms=([\d.]+) tid=\d+ phase=(\w) op=(\w+) result=(-?\d+) dur_us=\d+ a=(\d+) b=(\d+) c=(\d+)')
OPS = {b'internal_wait_frame', b'presenter_submission', b'app_end_frame', b'app_wait_frame', b'presenter_transition', b'adaptive_switch'}


def load(path):
    ev = {}
    for raw in open(path, 'rb'):   # the log is a ring: parts out of order and partly twice
        m = RX.search(raw)
        if m and m[4] in OPS and (m[4] != b'presenter_transition' or m[5] == b'960'):
            ev[(int(m[1]), m[3], m[2])] = (float(m[2]), m[3], m[4], int(m[5]), int(m[6]), int(m[7]), int(m[8]))
    return [ev[k] for k in sorted(ev, key=lambda k: (k[0], float(k[2])))]


def periods(r, P):
    z = abs(r)
    n = 0 if z * 4 < P * 3 else (z * 2 + P - 1) // (P * 2)
    return -n if r < 0 else n


def frames(ev):
    """[(ms of the submission, periods shown minus told, cadence)], None where the count starts over."""
    P = min((e[5] for e in ev if e[2] == b'internal_wait_frame' and e[1] == b'E' and e[5] > 2e6), default=0)
    out, told, pend, last = [], {}, collections.deque(), None
    for t, ph, op, _, a, b, c in ev:
        if last is not None and t - last > 1000:
            pend.clear(), told.clear(), out.append(None)
        last = t
        if op == b'presenter_transition':
            pend.clear()
        elif op == b'app_end_frame' and ph == b'B':
            pend.append(b)
        elif op == b'app_wait_frame' and ph == b'E' and P:
            n = round(b / P)
            if 1 <= n <= 3:
                told[a] = n
                if len(told) > 4000:
                    for k in list(told)[:2000]:
                        del told[k]
        elif op == b'presenter_submission' and c == 1 and pend:
            while len(pend) > 3:
                pend.popleft()
            x = pend.popleft()
            if x in told:
                out.append((t, periods(b - x, P), told[x]))
    return out


def judge(fr, held, s, e):
    """s, e: ms of the log."""
    k = [x for x in fr if x and s <= x[0] < e]
    runs, st = [], None
    for x in k + [None]:
        if x and x[2] >= 2 and x[1] and st and st[2] == x[1] and x[0] - st[1] < 400:
            st[1] = x[0]
            continue
        if st and st[1] - st[0] >= 500:
            runs.append((st[1] - st[0]) / 1000)
        st = [x[0], x[0], x[1]] if x and x[2] >= 2 and x[1] else None
    g = [x for x in k if x[2] >= 2]
    return dict(sec=(e - s) / 1000, frames=len(g), off=sum(x[1] != 0 for x in g), long=round(sum(runs), 1), longest=round(max(runs, default=0), 1), held=sum(s <= t < e for t in held))


def read(path, windows):
    """windows: {name: (first ms, last ms)}"""
    ev = load(path)
    fr, held = frames(ev), [x[0] for x in ev if x[2] == b'adaptive_switch' and x[3] == 15]
    return {n: judge(fr, held, *w) for n, w in windows.items()}


if __name__ == '__main__':
    for p in sys.argv[1:]:
        ev = load(p)
        print(p.replace('\\', '/').split('/')[-1], read(p, {'whole': (ev[0][0], ev[-1][0] + 1)})['whole'])
