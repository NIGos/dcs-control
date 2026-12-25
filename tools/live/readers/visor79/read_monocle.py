"""The AH-64D's monocle rim in generated images, read from a round's captures (OpenXR tap). Limits, written before any flight of the mend:
 The rim is fixed to the head: in the real images it stands at one place of the picture while the cockpit moves behind it. So its shape is learnt from the burst's
 own real images (dark, and the same in all of them while the head turns; a burst that turns less than 5 degrees takes the shape from the widest turn of the
 same start), and every image is held against it at the shift that fits best (a generated image shows it
 beside, with the symbols: it is drawn with the real frame's pose for a display time before it).
   holes   percent of the rim (3 px inside its edge) brighter than it is in the real images by more than 24 codes: torn or see-through.
   ghost   pixels beside both the rim and the real image's rim, darker than that real image (same pose) by more than 32 codes, in percent of the rim: a second rim.
   symbols green pixels against the next real image, and how far the green stands from the rim's own shift (px of the full picture).
 A turn is a yaw or a pitch, whichever is the larger in the burst (tags with _pitch_ are held against each other).
 Stepped edges alone are not seen: 20261218-1325 cap05 (pitch, 0.9 degrees a frame, no mend) reads WHOLE with edges stepped to the eye. WHOLE counts only beside a
 BROKEN off burst of the same kind.
 Only generated images of a turn count (a step of 0.2 degrees or more between two real images); at least 4 a burst. In the background DCS runs at a third of the display's
 rate: at 2X every real image is shown twice, to the bit the same, and the repeat is no generated image (20261224-1037 was read without that rule at first).
 Set 2026-12-24 after 20261224-1037, before any flight that tests the mend: beside an on burst that is WHOLE, an off burst that is UNCLEAR with a median ghost over 3 %
 shows the fault as well as a BROKEN one (the six fast bursts of that round, all really off and torn to the eye: ghost 3.5 to 6.2 %, two of them UNCLEAR). WHOLE is unchanged.
 A switch of the key counts only when frame generation took it: every live_settings result=1 that turns the bit (256) needs a result=5 with the new value within 2 s.
 Without: NOT TESTED, whatever the pictures say (20261224-1037: "on" was off in every burst, OFXR 0276's shifted options, mended by 0283).
 BROKEN  median holes over 3 % or median ghost over 6 %, or in the worst tenth of the images holes over 5 % or ghost over 10 %
         (20261224-0422, 0.8.1, seen torn by eye: 3.7 and 4.4 % at the median, 6.1 and 12.2 % in the worst tenth).
 WHOLE   median holes at most 1 %, 90 % of the images at most 3 %; median ghost at most 2 %, 90 % at most 5 %; and the real images of the burst within the same.
 Between them: UNCLEAR. A flight of the key ([ofxr] cockpit_head_mesh, live) is a GO when every burst tagged ..._on is WHOLE, at least one burst at the same speed tagged
 ..._off (or _off1, _off2) is BROKEN (a slow one need not be: its two rims lie nearly on each other), the symbols are as many (0.8 to 1.25) and stand where the rim does (within 10 px, or within 3 px of what they do in the off burst), and the flight log's
 cockpit_mask result=28 says views drawn. No BROKEN off burst: NOT RESOLVED. Any on burst BROKEN: NO-GO.
 py -3 -I read_monocle.py --run <round folder> [--only <part of a capture's name>] | --selftest"""
import argparse, glob, json, os, re, sys
H = os.path.dirname(os.path.abspath(__file__)); sys.path[:0] = [H]
import numpy as np
import v79  # noqa: E402
HALF, REACH, STEP, LEAST, WIDE = 2, 180, .2, 4, 5.


def box(m, r):
    """Mean over (2r+1) squares, edges repeated."""
    for ax in (0, 1):
        c = np.cumsum(np.concatenate([np.repeat(np.take(m, [0], ax), r + 1, ax), m, np.repeat(np.take(m, [-1], ax), r, ax)], ax), ax, dtype=np.float64)
        n = m.shape[ax]
        m = ((np.take(c, range(2 * r + 1, 2 * r + 1 + n), ax) - np.take(c, range(0, n), ax)) / (2 * r + 1)).astype(np.float32)
    return m


def grow(m, r): return box(m.astype(np.float32), r) > 1e-3


def shrink(m, r): return box(m.astype(np.float32), r) > 1 - 1e-3


def shifted(x, dy, dx, fill=0):
    out = np.full_like(x, fill); h, w = x.shape[:2]
    if abs(dy) < h and abs(dx) < w: out[max(dy, 0):h + min(dy, 0), max(dx, 0):w + min(dx, 0)] = x[max(-dy, 0):h - max(dy, 0), max(-dx, 0):w - max(dx, 0)]
    return out


def largest(m):
    """The largest connected part, found on an eighth of the picture."""
    s = m[:m.shape[0] // 8 * 8, :m.shape[1] // 8 * 8].reshape(m.shape[0] // 8, 8, m.shape[1] // 8, 8).any((1, 3))
    lab = np.where(s, np.arange(1, s.size + 1).reshape(s.shape), 0)
    while True:
        p = np.pad(lab, 1); n = np.where(s, np.max([p[1:-1, 1:-1], p[:-2, 1:-1], p[2:, 1:-1], p[1:-1, :-2], p[1:-1, 2:]], 0), 0)
        if (n == lab).all(): break
        lab = n
    if not s.any(): return m & False
    v, c = np.unique(lab[lab > 0], return_counts=True)
    big = np.repeat(np.repeat(lab == v[c.argmax()], 8, 0), 8, 1)
    return m & np.pad(big, ((0, m.shape[0] - big.shape[0]), (0, m.shape[1] - big.shape[1])))


def rim_of(real):
    """(where the rim is, its brightness) from real images of a turn: dark and the same in all."""
    x = np.stack(real); mid = np.median(x, 0); spread = np.percentile(np.abs(x - mid), 80, axis=0)
    m = (box(mid, 2) < 46) & (box(spread, 3) < 5)
    return largest(shrink(grow(shrink(m, 4), 6), 2)), mid


def fit(rim, mid, lum, around=(0, 0), reach=REACH // HALF):
    """The shift (dy, dx) that puts the rim on its own darkness, coarse then fine; 40 percent of it must stay in the picture."""
    ring = grow(rim, 10) & ~grow(rim, 2); best = None
    ys, xs = np.nonzero(rim); ys, xs = ys[::97], xs[::97]; yo, xo = np.nonzero(ring); yo, xo = yo[::97], xo[::97]
    want = mid[ys, xs]; h, w = lum.shape
    def cost(dy, dx):
        a, b = ys + dy, xs + dx; k = (a >= 0) & (a < h) & (b >= 0) & (b < w)
        c, d = yo + dy, xo + dx; q = (c >= 0) & (c < h) & (d >= 0) & (d < w)
        if k.mean() < .4 or q.sum() < 20: return 1e9
        return float(np.minimum(np.abs(lum[a[k], b[k]] - want[k]), 60).mean() - .5 * np.minimum(lum[c[q], d[q]], 60).mean())
    for step, r in ((8, reach), (2, 8), (1, 2)):
        o = best[1] if best else around
        best = min((cost(o[0] + i, o[1] + j), (o[0] + i, o[1] + j)) for i in range(-min(r, 40), min(r, 40) + 1, step) for j in range(-r, r + 1, step))
    return best[1]


def green(rgb): return (rgb[..., 1] - np.maximum(rgb[..., 0], rgb[..., 2]) > 45) & (rgb[..., 1] > 110)


def move(a, b, around, r=14):
    """How far green b has to go to lie on green a, near `around` (None: too few)."""
    if a.sum() < 60 or b.sum() < 60: return None
    soft = box(a.astype(np.float32), 1); ys, xs = np.nonzero(b); h, w = a.shape; best = (-1, None)
    for i in range(around[0] - r, around[0] + r + 1):
        for j in range(around[1] - r, around[1] + r + 1):
            p, q = ys + i, xs + j; k = (p >= 0) & (p < h) & (q >= 0) & (q < w)
            best = max(best, (float(soft[p[k], q[k]].sum()), (i, j)))
    return best[1]


def judge(img, rim, mid, ref=None):
    """One image; ref: the real image of the same pose (None: a real image itself, no ghost)."""
    lum = img.max(-1); at = fit(rim, mid, lum)
    core = shifted(shrink(rim, 2), *at); own = shifted(mid, *at)
    r = dict(shift=[at[0] * HALF, at[1] * HALF], holes=100 * float((lum[core] > own[core] + 24).mean()) if core.any() else None)
    if ref is not None:
        free = ~grow(shifted(rim, *at), 6) & ~grow(rim, 6)
        dark = free & (lum < ref.max(-1) - 32) & (lum < 60) & ~grow(green(ref), 3)
        r['ghost'] = 100 * float(dark.sum()) / max(int(rim.sum()), 1)
        g, h = green(img), green(ref); m = move(g, h, at)
        r['green'] = float(g.sum()) / max(int(h.sum()), 1) if h.sum() >= 60 else None
        r['green_off'] = max(abs(m[0] - at[0]), abs(m[1] - at[1])) * HALF if m else None
    return r


def same(a, shape):
    """a on another grid of the same window, nearest pixels."""
    if a.shape == shape: return a
    i, j = (((np.arange(shape[k]) + .5) * a.shape[k] / shape[k]).astype(int) for k in (0, 1))
    return a[i][:, j]


def burst(frames, learnt=None):
    """frames: [(time, [left, right], yaw)]. Real: the last image with its pose. learnt: (rim, brightness) of a wider turn. Returns (what was read, turn, own (rim, brightness))."""
    # The foveated picture's size changes by a few pixels from frame to frame, its window does not: all as large as the last. One of another mode goes.
    frames = [f for f in frames if max(abs(f[1][1].shape[k] / frames[-1][1][1].shape[k] - 1) for k in (0, 1)) < .02]
    if len(frames) < 4: return None, 0, None
    x = [same(f[1][1], frames[-1][1][1].shape) for f in frames]
    x = [a[:a.shape[0] // HALF * HALF, :a.shape[1] // HALF * HALF] for a in x]
    x = [a.reshape(a.shape[0] // HALF, HALF, a.shape[1] // HALF, HALF, 3).mean((1, 3)) for a in x]
    yaw = [f[2] for f in frames]; n = len(x)
    # The images of one pose are a pair, the real one shown last. The first and the last group may be cut.
    ends = [i for i in range(n) if i == n - 1 or abs(yaw[i + 1] - yaw[i]) > 1e-4]
    group = [[k for k in range((ends[j - 1] + 1) if j else 0, e + 1)] for j, e in enumerate(ends)]
    long = int(np.median([len(g) for g in group[1:-1]])) if len(group) > 2 else 1
    whole = group[:-1] + ([group[-1]] if len(group[-1]) >= long else []); real = [g[-1] for g in whole]
    made = {g[-1]: [i for i in g[:-1] if not np.array_equal(x[i], x[g[-1]])] for g in whole}      # the real image's repeats are not generated
    size = 1 + int(np.median([len(m) for m in made.values()])) if made else 1
    turn = float(np.ptp([yaw[i] for i in real])) if real else 0.
    if len(real) >= 4 and turn >= WIDE: learnt = rim_of([x[i].max(-1) for i in real])
    elif learnt is None or learnt[0].shape != x[0].shape[:2] or len(real) < 3: return dict(images=n, turn=round(turn, 2), note='too little turn to tell the rim from the cockpit'), 0, None
    rim, mid = learnt
    out = dict(images=n, turn=round(turn, 2), per_real=size, rim_share=round(100 * float(rim.mean()), 2), real=[], generated=[])
    if out['rim_share'] < 1: return dict(out, note='no rim in the picture'), 0, None
    for j, g in enumerate(whole):
        step = abs(yaw[g[-1]] - yaw[whole[j - 1][-1]]) if j else 0
        out['real'].append(dict(judge(x[g[-1]], rim, mid), image=g[-1]))
        if j and step >= STEP: out['generated'] += [dict(judge(x[i], rim, mid, x[g[-1]]), image=i, step=round(step, 2)) for i in made[g[-1]]]
    return summary(out), turn if turn >= WIDE else 0, learnt


def start(load):
    """Every burst of one start, {name: () -> frames}; those with too little turn again with the rim of the widest."""
    got, best = {}, (0, None)
    for k, f in load.items():
        got[k], turn, own = burst(f())
        if own is not None and turn > best[0]: best = (turn, own)
    return {k: burst(load[k](), best[1])[0] if b and 'note' in b and best[1] is not None else b for k, b in got.items()}


def summary(out):
    def q(rows, k, p): v = [r[k] for r in rows if r.get(k) is not None]; return round(float(np.percentile(v, p)), 2) if v else None
    G, R = out['generated'], out['real']
    s = dict(turning=len(G), holes=q(G, 'holes', 50), holes_p90=q(G, 'holes', 90), ghost=q(G, 'ghost', 50), ghost_p90=q(G, 'ghost', 90), real_holes=q(R, 'holes', 50),
             real_holes_p90=q(R, 'holes', 90), green=q(G, 'green', 50), green_off=q(G, 'green_off', 50))
    if len(G) < LEAST: v = 'NO DATA' if out['per_real'] > 1 else 'NATIVE'
    elif s['holes'] > 3 or s['ghost'] > 6 or s['holes_p90'] > 5 or s['ghost_p90'] > 10: v = 'BROKEN'
    elif s['holes'] <= 1 and s['holes_p90'] <= 3 and s['ghost'] <= 2 and s['ghost_p90'] <= 5 and s['real_holes'] <= 1 and s['real_holes_p90'] <= 3: v = 'WHOLE'
    else: v = 'UNCLEAR'
    return dict(out, summary=s, rim=v)


def pitch(q): return float(np.degrees(2 * np.arctan2(q[3], q[6])))


def angles(yaw, up):
    """The turn's angle of every frame: the yaw, or the pitch (display time -> degrees) where the head goes further up and down."""
    p = [up.get(t) for t, _ in yaw]; y = [a for _, a in yaw]
    return p if y and None not in p and np.ptp(p) > np.ptp(y) else y


def load(folder):
    """v79.capture with the angle of the turn, yaw or pitch."""
    up = {}
    for line in open(os.path.join(folder, 'capture.jsonl'), encoding='utf-8'):
        try: j = json.loads(line)
        except ValueError: continue
        L = [l for l in j.get('layers', []) if l.get('type') == 'projection' and len(l.get('views', [])) == 2]
        if L and 'displayTime' in j: up[j['displayTime']] = pitch(L[0]['views'][1].get('pose') or [0, 0, 0, 0, 0, 0, 1])
    f = v79.capture(folder)
    return [(t, e, a) for (t, e, _), a in zip(f, angles([(t, y) for t, _, y in f], up))]


def flight_log(arm):
    """[(rim pixels, pixels beyond the limit, views drawn)] of the frame generation's log."""
    for p in sorted(glob.glob(os.path.join(arm, 'ofxr-bridge-flight-*.log'))):
        return [tuple(map(int, m)) for m in re.findall(r'op=cockpit_mask result=28 dur_us=\d+ a=(\d+) b=(\d+) c=(\d+)', open(p, encoding='utf-8', errors='replace').read())]
    return []


def unheard(text):
    """Switches of the key that no synthesizer took: [ms]."""
    rows = [(float(m), int(r), int(a), int(b)) for m, r, a, b in re.findall(r' ms=([\d.]+) \S+ \S+ op=live_settings result=([15]) dur_us=\d+ a=(\d+) b=(\d+)', text)]
    return [t for t, r, a, b in rows if r == 1 and (a ^ b) >> 32 & 256 and not any(q == 5 and t <= u <= t + 2000 and v & 0xffff == a >> 32 & 0xffff for u, q, v, _ in rows)]


def switches(arm): return [t for p in sorted(glob.glob(os.path.join(arm, 'ofxr-bridge-flight-*.log')))[:1] for t in unheard(open(p, encoding='utf-8', errors='replace').read())]


def faulty(b): return b.get('rim') == 'BROKEN' or b.get('rim') == 'UNCLEAR' and (b['summary']['ghost'] or 0) > 3


def verdict(arms):
    if any(a.get('unheard') for a in arms.values()): return 'NOT TESTED: frame generation did not take the key (live_settings result=1 without its result=5)'
    on, off = ([(k, b) for a in arms.values() for k, b in a['bursts'].items() if b and re.search(rf'_{t}\d*(_|$)', k)] for t in ('on', 'off'))
    if not on:
        v = sorted({f"{k} {b.get('rim', b.get('note'))}" for a in arms.values() for k, b in a['bursts'].items() if b})
        return 'no on burst; ' + ', '.join(v) if v else 'NO DATA'
    if any(b.get('rim') == 'BROKEN' for _, b in on): return 'NO-GO: the rim is broken with the key on'
    if not any(faulty(b) for _, b in off): return 'NOT RESOLVED: no broken rim with the key off'
    speed = lambda k: tuple(w for w in re.split('_', k) if w in ('2x', '3x', 'fast', 'slow', 'pitch'))  # noqa: E731
    lost = [k for k, _ in on if 'slow' not in k and not any(faulty(b) and speed(j) == speed(k) for j, b in off)]
    if lost: return 'NOT RESOLVED: no broken rim with the key off beside ' + ', '.join(lost)
    if any(b.get('rim') != 'WHOLE' for _, b in on): return 'NOT RESOLVED: ' + ', '.join(f"{k} {b.get('rim', b.get('note'))}" for k, b in on)
    base = max([b['summary']['green_off'] or 0 for _, b in off if b.get('summary')] or [0])
    bad = [k for k, b in on if b['summary']['green'] is None or not .8 <= b['summary']['green'] <= 1.25 or b['summary']['green_off'] is None or b['summary']['green_off'] > max(10, base + 3)]
    if bad: return 'NOT RESOLVED: the green symbols differ in ' + ', '.join(bad)
    if not any(r[2] for a in arms.values() for r in a['log']): return 'NOT RESOLVED: the log says no view was drawn (cockpit_mask result=28)'
    return 'GO: the rim is whole with the key on, broken with it off, the symbols as before'


def selftest():
    rng = np.random.default_rng(3); h, w, px = 700, 900, 40            # 40 px a turn's step (yaw 1 degree)
    world = box(np.repeat(np.repeat(rng.uniform(90, 220, (h // 10, 3 * w // 10)), 10, 0), 10, 1).astype(np.float32), 2)[..., None].repeat(3, 2)
    yy, xx = np.mgrid[:h, :w]; ring = lambda dx: np.abs(np.hypot(xx - 450 - dx, yy - 350) - 240) < 28  # noqa: E731
    sign = lambda dx: (np.abs(yy - 350) < 4) & (np.abs(xx - 450 - dx) < 60)  # noqa: E731
    def scene(k, at=0.):
        o = world[:, 800 + k * px:800 + k * px + w].copy(); o[ring(at)] = (14, 15, 17); o[sign(at)] = (40, 230, 60); return o
    def gen(k, kind):
        good = scene(k, 20)
        if kind == 'whole': return good
        old = scene(k); o = world[:, 800 + k * px:800 + k * px + w].copy(); o[ring(px)] = (14, 15, 17)      # the previous frame's rim, carried by the turn
        if kind == 'seen through': o = (o + old) / 2
        else: block = ((xx // 20 + yy // 20) % 2 == 0)[..., None]; o = np.where(block, o, old)
        o[sign(20)] = (40, 230, 60); return o
    def shots(kind, deg=1.): return [(0, [i, i], k * deg) for k in range(9) for i in ((gen(k, kind), scene(k)) if kind else (scene(k),))]
    def run(kind): return burst(shots(kind))[0]
    r = {k: run(k) for k in ('whole', 'seen through', 'torn', None)}
    assert r['whole']['rim'] == 'WHOLE' and r['whole']['summary']['green_off'] <= 2 and abs(r['whole']['generated'][0]['shift'][1] - 20) <= 2, r['whole']['summary']
    assert r['seen through']['rim'] == r['torn']['rim'] == 'BROKEN' and r[None]['rim'] == 'NATIVE', {k: v.get('summary') for k, v in r.items()}
    s = start(dict(slow_on=lambda: shots('whole', .3), fast_off1=lambda: shots('torn'), slow_off=lambda: shots('torn', .3)))
    assert s['slow_on']['rim'] == 'WHOLE' and s['slow_off']['rim'] == s['fast_off1']['rim'] == 'BROKEN' and 'note' in start(dict(a=lambda: shots('whole', .3)))['a'], s
    tags = lambda on, off3: {'x': dict(bursts={'cap00_mon_2x_fast_off1': r['torn'], 'cap01_mon_2x_fast_on': r['whole'], 'cap02_mon_2x_slow_on': r['whole'],  # noqa: E731
                                               'cap03_mon_3x_fast_on': on, 'cap04_mon_3x_fast_off': off3, 'cap05_mon_native_fast': r[None]}, log=[(9, 0, 9)])}
    assert verdict(tags(r['whole'], r['torn'])).startswith('GO') and verdict(tags(r['torn'], r['torn'])).startswith('NO-GO') and '3x' in verdict(tags(r['whole'], r['whole']))
    assert angles([(1, 0.), (2, .1)], {1: 0., 2: 9.}) == [0., 9.] and angles([(1, 0.), (2, 9.)], {1: 0., 2: .1}) == [0., 9.] and angles([(1, 0.), (2, .1)], {1: 5.}) == [0., .1]
    assert abs(pitch([0, 0, 0, np.sin(np.radians(5)), 0, 0, np.cos(np.radians(5))]) - 10) < 1e-6
    def tipped(kind): return [(t, [np.swapaxes(e[0], 0, 1)] * 2, a) for t, e, a in shots(kind)]
    assert burst(tipped('whole'))[0]['rim'] == 'WHOLE' and burst(tipped('torn'))[0]['rim'] == 'BROKEN'
    odd = shots('whole'); odd[6:8] = [(0, [same(e, (h - 2, w + 4, 3)) for e in f[1]], f[2]) for f in odd[6:8]]; odd[:0] = [(0, [i[1][0][:h // 2]] * 2, -1.) for i in odd[:1]]
    assert burst(odd)[0]['rim'] == 'WHOLE' and burst(odd)[0]['images'] == 18, burst(odd)[0]
    arm = lambda on, off, log=((9, 0, 9),): {'x': dict(bursts={'cap00_turn_off': r[off], 'cap01_turn_on': r[on]}, log=list(log))}  # noqa: E731
    assert verdict(arm('whole', 'torn')).startswith('GO') and verdict(arm('torn', 'torn')).startswith('NO-GO') and verdict(arm('whole', 'whole')).startswith('NOT RESOLVED')
    assert verdict(arm('whole', 'torn', ())).startswith('NOT RESOLVED') and verdict({}).startswith('NO DATA')
    dim = json.loads(json.dumps(r['torn'])); dim['rim'] = 'UNCLEAR'; dim['summary']['ghost'] = 3.5; assert verdict(tags(r['whole'], dim)).startswith('GO')
    dim['summary']['ghost'] = 2.5; assert verdict(tags(r['whole'], dim)).startswith('NOT RESOLVED')
    lost = json.loads(json.dumps(r['whole'])); lost['summary']['green'] = .4
    assert 'symbols' in verdict({'x': dict(bursts={'a_off': r['torn'], 'b_on': lost}, log=[(1, 0, 1)])})
    slow = [f for k in range(9) for f in [(0, [gen(k, 'torn')] * 2, float(k))] + [(0, [scene(k)] * 2, float(k))] * (2 + k % 2)][1:]      # each real image two or three times
    s = burst(slow)[0]; assert s['rim'] == 'BROKEN' and s['per_real'] == 2 and s['summary']['turning'] == 7, s      # the last group may be cut: left out
    s = burst([(0, [scene(k)] * 2, float(k)) for k in range(9) for _ in range(3)])[0]; assert s['rim'] == 'NATIVE', s
    row = lambda ms, r, a, b=0: f'seq=1 ms={ms} tid=1 phase=I op=live_settings result={r} dur_us=0 a={a} b={b} c=0\n'  # noqa: E731
    on, off = 320 << 32 | 1, 64 << 32 | 1
    assert unheard(row(10., 1, off, on) + row(20., 5, 2 << 16 | 64)) == [] and unheard(row(10., 1, off, on) + row(20., 5, 2 << 16)) == [10.] and unheard(row(5000.5, 1, on, off)) == [5000.5]
    assert verdict({'x': dict(arm('whole', 'torn')['x'], unheard=[1.])}).startswith('NOT TESTED')
    print('selftest ok', {str(k): v['summary'] for k, v in r.items()})
    return 0


def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--run'); ap.add_argument('--only', default=''); ap.add_argument('--selftest', action='store_true'); a = ap.parse_args()
    if a.selftest: return selftest()
    if not a.run: ap.error('--run or --selftest')
    arms = {}
    for tap in sorted(glob.glob(os.path.join(a.run, 'rig', '*', 'tap'))):
        arm = os.path.dirname(tap); caps = [c for c in sorted(glob.glob(os.path.join(tap, 'cap*'))) if os.path.isdir(c) and a.only in os.path.basename(c)]
        if caps: arms[os.path.basename(arm)] = dict(bursts=start({os.path.basename(c): (lambda c=c: load(c)) for c in caps}), log=flight_log(arm), unheard=switches(arm))
    res = dict(verdict=verdict(arms), arms=arms)
    json.dump(res, open(os.path.join(a.run, 'readout-monocle.json'), 'w', encoding='utf-8'), indent=1)
    for n, x in arms.items():
        for k, b in x['bursts'].items(): print(n, k, (b or {}).get('rim', (b or {}).get('note')), json.dumps((b or {}).get('summary')))
        print(n, 'log result=28 (rim px, px beyond the limit, views drawn):', x['log'][-4:])
    print(res['verdict'])
    return 4 if res['verdict'].startswith('NO DATA') else 0


if __name__ == '__main__':
    sys.exit(main())
