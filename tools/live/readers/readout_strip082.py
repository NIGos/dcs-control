r"""readout_strip082.py (2026-12-26, written before any flight of it): the black strip at the edge in a fast head turn, without and with the new option (fly-r12-strip082.ps1), by geometry.
  py -3 -I -X utf8 readout_strip082.py --run <round>                    writes readout-strip082.md / .json there; exit 0 with any verdict
  py -3 -I -X utf8 readout_strip082.py --caps <capture folder>...       the strips of stored captures (their tap folder holds simhead_trace.csv);  --selftest;  --early --arm <run>\early
No headset is worn and the compositor's window shows nothing then. But the strip is geometry: a picture is drawn for the pose and the field of view it is handed over with (capture.jsonl: every real and every
generated image), the runtime turns it to the head of the moment it is shown (its displayTime; simhead_trace.csv holds the scripted head by the same clock), and what it does not cover stays black
(research-2026-12-26-edge\STRIP.md, "How it was measured": the same rule, there against 27,052 images of the pilot's). Degrees missing on the outer side of the left and of the right eye, top and bottom; the headset's own
view is the field of view that is handed over with the option off. Light leaves the panel some ms after displayTime at most: the same for both sides of the comparison.
Pairs: captures off, on, off, on per frame rate (2X, 3X), 120 images each (the capture layer's most), 1.3 s of a turn to and fro of 1.6 s, 40 degrees to each side, up to 157 degrees a second; and one with the head still.
WORKS       at 2X, over the images with the head at 60 degrees a second or more: the median of the widest side is with the option at most half of what it is without, in both pairs, and
            the 90th percentile is smaller too, and with the head still nothing is missing (at most 0.3 degrees), and late submissions are at most 3 points more
NO USE      the median is not smaller by a quarter in either pair.   COSTS: it works, but late submissions are more by over 3 points, or real frames fewer by over 10 %.   OPEN: else, or less than 60 such images in a capture.
3X is told beside it. How it looks (flicker, a bent edge, the glide of a predicted turn) only an eye can say: the pictures named in the report are for the pilot."""
import argparse
import bisect
import glob
import json
import math
import os
import re
import statistics
import sys

H = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, H)
import bgrule  # noqa: E402,F401  (no verdict on a background flight)

FAST, DEG = 60., 180 / math.pi


def trace(folder):
    T, Y, P = [], [], []
    for l in open(os.path.join(folder, 'simhead_trace.csv'), encoding='utf-8', errors='replace'):
        c = l.split(',')
        if len(c) < 7 or not c[1].isdigit():
            continue
        t = int(c[1])
        if T and t <= T[-1]:
            continue
        T.append(t), Y.append(float(c[5])), P.append(float(c[6]))
    return T, Y, P


def at(tr, t):
    T, Y, P = tr
    i = bisect.bisect_left(T, t)
    if i <= 0 or i >= len(T) or T[i] - T[i - 1] > 60e6:
        return None
    k = (t - T[i - 1]) / (T[i] - T[i - 1])
    return Y[i - 1] + k * (Y[i] - Y[i - 1]), P[i - 1] + k * (P[i] - P[i - 1])


def angles(q):
    """yaw and pitch of a pose in the head program's signs: right and up are positive."""
    x, y, z, w = q[3:7]
    f = (-2 * (x * z + w * y), -2 * (y * z - w * x), -(1 - 2 * (x * x + y * y)))   # the direction it looks
    return math.degrees(math.atan2(f[0], -f[2])), math.degrees(math.asin(max(-1, min(1, f[1]))))


def images(cap, tr):
    """[dict(t, speed, pic (yaw, pitch), head (yaw, pitch), fov {eye: left right up down, degrees})], one per image handed over"""
    out = []
    for l in open(os.path.join(cap, 'capture.jsonl'), encoding='utf-8', errors='replace'):
        r = json.loads(l) if l.strip() else {}
        p = [x for x in r.get('layers', []) if x['type'] == 'projection' and len(x['views']) >= 2]
        if not p:
            continue
        v, t = p[0]['views'], r['displayTime']   # the first layer is the wide one
        h, a, b = at(tr, t), at(tr, t - 6_000_000), at(tr, t + 6_000_000)
        if None in (h, a, b):
            continue
        out.append(dict(t=t, speed=math.hypot(b[0] - a[0], b[1] - a[1]) / .012, pic=angles(v[0]['pose']), head=h, fov=[[abs(x) * DEG for x in w['fov']] for w in v[:2]]))
    return out


def strips(im, own):
    """degrees missing: left (of the left eye), right (of the right eye), top, bottom. own: the headset's view, as im['fov']"""
    dy, dp = im['head'][0] - im['pic'][0], im['head'][1] - im['pic'][1]
    f = im['fov']
    return [max(0., x) for x in (own[0][0] - dy - f[0][0], own[1][1] + dy - f[1][1], own[0][2] + dp - f[0][2], own[0][3] - dp - f[0][3])]


def own_view(ims):
    return [[statistics.median(i['fov'][e][k] for i in ims) for k in range(4)] for e in (0, 1)]


def summary(ims, own):
    w = [(i['speed'], max(strips(i, own))) for i in ims]
    fast = sorted(s for v, s in w if v >= FAST)
    q = lambda x, p: x[min(len(x) - 1, int(p * len(x)))] if x else None  # noqa: E731
    return dict(images=len(w), fast=len(fast), median=q(fast, .5), p90=q(fast, .9), most=max(s for _, s in w) if w else None, view=[round(sum(o[k] for k in range(2)), 1) for o in (own_view(ims) if ims else [])])


def judge(pairs, late, real, still):
    """pairs: [(off, on)] of 2X, late: {'off','on'} per cent, real: {'off','on'} frames a second, still: the widest side with the option and the head still"""
    if len(pairs) < 2 or any(x['fast'] < 60 for p in pairs for x in p):
        return 'OPEN', 'images over %d degrees a second: %s; want 60 in each of two pairs' % (FAST, [(a['fast'], b['fast']) for a, b in pairs])
    say = '; '.join('%.1f / %.1f degrees without, %.1f / %.1f with (median / 90th percentile of %d and %d images)' % (a['median'], a['p90'], b['median'], b['p90'], a['fast'], b['fast']) for a, b in pairs)
    if all(b['median'] > .75 * a['median'] for a, b in pairs):
        return 'NO USE', say
    works = all(b['median'] <= .5 * a['median'] and b['p90'] < a['p90'] for a, b in pairs) and still is not None and still <= .3
    say += '; head still %s degrees; late %s %%, real frames %s' % ('?' if still is None else '%.1f' % still, ' to '.join('%.2f' % late[k] for k in ('off', 'on')) if late else '?', ' to '.join('%.1f' % real[k] for k in ('off', 'on')) if real else '?')
    if works and late and real and (late['on'] > late['off'] + 3 or real['on'] < .9 * real['off']):
        return 'COSTS', say
    return ('WORKS' if works and late and real else 'OPEN'), say


def caps_of(arm):
    out = {}
    for d in sorted(glob.glob(os.path.join(glob.escape(arm), 'tap', 'cap*_strip_*'))):
        m = re.search(r'_strip_(\dx|still)_(off|on)(\d)$', d)
        if m and os.path.isdir(d):
            out[m[1], m[2], int(m[3])] = d
    return out


def read(arm):
    import datetime as dt
    import readout_block1 as rb
    import readout_fgfence2 as ff
    tr, C = trace(os.path.join(arm, 'tap')), caps_of(arm)
    I = {k: images(d, tr) for k, d in C.items()}
    res, rows = {}, []
    for x in ('2x', '3x', 'still'):
        off = [i for (a, w, _), v in I.items() if a == ('2x' if x == 'still' else x) and w == 'off' for i in v]
        if not off:
            continue
        own = own_view(off)
        for k in sorted(k for k in I if k[0] == x):
            res[k] = summary(I[k], own)
            rows.append(('%s %s %d' % k, res[k]))
    L = [(p, t0) for p, t0 in rb.flight_logs(arm) if t0]
    late, real = {}, {}
    if L:
        E, t0, mk = ff.load(L[-1][0]), L[-1][1], rb.marks(arm)
        for w in ('off', 'on'):
            x = [ff.window(E, (t - t0).total_seconds() + 2, (mk[i + 1][0] - t0).total_seconds()) for i, (t, l) in enumerate(mk[:-1]) if re.fullmatch(r'strip 2x %s\d' % w, l)]
            x = [y for y in x if y and 'late' in y]
            if x:
                late[w], real[w] = statistics.fmean(y['late'] for y in x), statistics.fmean(y['real'] for y in x)
    P = [(res['2x', 'off', n], res['2x', 'on', n]) for n in (1, 2) if ('2x', 'off', n) in res and ('2x', 'on', n) in res]
    v, say = judge(P, late if len(late) == 2 else None, real if len(real) == 2 else None, res.get(('still', 'on', 1), {}).get('most'))
    return v, say, rows


def selftest():
    q = lambda yaw, pitch=0: [0, 0, 0, math.sin(math.radians(pitch) / 2), -math.sin(math.radians(yaw) / 2), 0, math.cos(math.radians(max(abs(yaw), abs(pitch))) / 2)]  # noqa: E731
    a, b = angles(q(23.4)), angles(q(0, 10))
    assert abs(a[0] - 23.4) < .01 and abs(b[1] - 10) < .01, (a, b)
    own = [[56.8, 45.9, 51.7, 51.7], [45.9, 56.8, 51.7, 51.7]]
    im = dict(speed=100., pic=(0., 0.), head=(7., 0.), fov=own)
    assert strips(im, own) == [0, 7., 0, 0] and strips(dict(im, head=(-7., 0.)), own)[0] == 7. and strips(dict(im, fov=[[60.8, 45.9, 53.7, 53.7], [45.9, 60.8, 53.7, 53.7]]), own)[1] - 3 < 1e-6
    s = lambda m, p: dict(fast=100, median=m, p90=p)  # noqa: E731
    L, R = dict(off=.1, on=.2), dict(off=40., on=39.)
    assert judge([(s(7, 11), s(2, 5))] * 2, L, R, 0.)[0] == 'WORKS' and judge([(s(7, 11), s(6, 10))] * 2, L, R, 0.)[0] == 'NO USE' and judge([(s(7, 11), s(2, 5))] * 2, dict(off=.1, on=9.), R, 0.)[0] == 'COSTS'
    assert judge([(s(7, 11), s(2, 5))], L, R, 0.)[0] == 'OPEN' and all(judge([(s(7, 11), s(2, 5))] * 2, *x)[0] == 'OPEN' for x in ((L, R, 2.), (L, R, None), (None, None, 0.)))
    print('selftest ok')
    return 0


def main():
    p = argparse.ArgumentParser()
    for a in ('--run', '--arm', '--item', '--arm-name', '--plan', '--min-fps'):
        p.add_argument(a, default='')
    p.add_argument('--caps', nargs='*', default=[])
    for a in ('--early', '--selftest'):
        p.add_argument(a, action='store_true')
    a = p.parse_args()
    if a.selftest:
        return selftest()
    if a.early:
        import early
        import readout_block1 as rb
        L = [x for x, t0 in rb.flight_logs(a.arm) if t0]
        return early.finish([] if L else ['no frame generation log: no images to judge'], ['%d frame generation log(s)' % len(L)])
    if a.caps:
        for c in a.caps:
            ims = images(c, trace(os.path.dirname(os.path.normpath(c))))
            print(os.path.basename(os.path.normpath(c)), summary(ims, own_view(ims)) if ims else 'no image with a head for its time')
        return 0
    D = sorted(glob.glob(os.path.join(glob.escape(a.run), 'rig', 'strip082_*', 'marks.tsv')))
    v, say, rows = read(os.path.dirname(D[-1])) if D else ('OPEN', 'no start', [])
    f = lambda x: '' if x is None else '%.1f' % x  # noqa: E731
    o = ['# The black strip in a fast turn: ' + v, '', say, '', '| capture | images | of them fast | median | 90th percentile | most | view across, degrees |', '|---|---|---|---|---|---|---|']
    o += ['| %s | %d | %d | %s | %s | %s | %s |' % (n, r['images'], r['fast'], f(r['median']), f(r['p90']), f(r['most']), ' / '.join(map(str, r['view']))) for n, r in rows]
    json.dump(dict(verdict=v + ': ' + say, rows=rows), open(os.path.join(a.run, 'readout-strip082.json'), 'w', encoding='utf-8'), indent=1)
    open(os.path.join(a.run, 'readout-strip082.md'), 'w', encoding='utf-8').write('\n'.join(o) + '\n')
    print('\n'.join(o))
    return 0


if __name__ == '__main__':
    sys.exit(main())
