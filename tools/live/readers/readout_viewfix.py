r"""readout_viewfix.py: before and after of four picture fixes with Quad Views (fly-r12-viewfix.ps1): StarSize, LampLight (start 'night'), FarGroundShade, SunGlare (start 'day').
  py -3 -I readout_viewfix.py --run <round>               writes readout-viewfix.json, .md and viewfix-*.png there; exit 0 with any verdict
  py -3 -I readout_viewfix.py --early --arm <run>\early   exit 3 = no lever of this start works; one dead lever does not stop the other
  py -3 -I readout_viewfix.py --selftest
WRITTEN 2026-12-24, before any flight. The pictures are what goes to the headset (8 bit, behind tone mapping, DLSS and Quad Views' sharpening), the periphery and the focus of each eye apart. The periphery is
drawn under the focus too, so both are compared over the SAME directions, inside the focus. sRGB taken back to light, mean of the pictures of a capture. off = mean of off1 and off2, drift = their difference.
INVALID per lever: its counters did not grow in both periphery views and both focus views; refused draws over 1 %; a refusal or fault line; the key's state in the log is not the picture's; pose or field of
        view differ between the pictures; the scene does not show the fault (stars or lamps too few, sun not 21 to 40 deg from the gaze or not beside the focus, ground too dark).
StarSize       star light = light above the local background, 6 deg over the horizon and higher. R = periphery / focus. GOOD: R off >= 2, |log R| at least halved, R on within 0.4 to 2.5. (Expected in light: 36 -> 1;
               the 8 bits cut bright stars, so less is seen.) Points cut at white in a focus picture, or in the periphery with the fix, are left out in every view and state (LampLight too).
LampLight      the same, 2 to 20 deg under the horizon. GOOD: periphery's lamp light falls by 1.3 or more and by more than twice the drift, and R on is nearer 1 than R off. (Expected about 3 -> 1.)
               Changed 2026-12-24 after round 0621, before the retuned LampLight (b14ef9be) flew: judged by the plain mean light of the same band (0621: 2.79 off, 0.55 on), because light above the local background
               leaves out what the smeared lamps add to it (1.22 off for the same pictures). GOOD: plain R off 1.5 or more, R on within 0.8 to 1.25, fall over twice the drift, focus as below. The old figure is told.
FarGroundShade mean light of the ground 3 to 10 deg under the horizon (about 19 to 6 km). D = (P/F on) / (P/F off). GOOD: D > 1 + max(0.01, 2 x drift). The sky's D is the control: over 1 % off = OPEN.
SunGlare       sky in the focus's outer 6 deg on the sun's side, 16 deg wide. GOOD: F/P off under 0.98 (the edge is there), |log F/P| at least halved, F rises by more than twice the drift, P unchanged (2 % + 2 x
               drift). Half the strip at full white = OPEN.
Focus          must stay (StarSize, LampLight, FarGroundShade): its star or lamp light within 10 % + 2 x drift (star_size.h: total light within 0.11 %, tested to 5 %; single pixels may differ), its ground
               within 1 % + 2 x drift. Else GOOD becomes LOOK.
NOT GOOD       valid, but the rule is not met. OPEN: cannot be told here. The look is the pilot's decision, from the PNGs.
GPU cost       the engine's map (time stamps at pass edges), 2 maps a state: the pass kind the lever sits in and all passes together, on minus off with the one-sided 95 % margin over the pooled scatter. A cost over
               0.05 ms, or a margin that reaches over it, is said; it does not change the verdict."""
import argparse
import datetime as dt
import glob
import json
import math
import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import early  # noqa: E402
import readout_block1 as rb  # noqa: E402

LEVERS = {'StarSize': ('night', 'night'), 'LampLight': ('night', 'night'), 'FarGroundShade': ('day', 'shade'), 'SunGlare': ('day', 'glare')}   # start, scene
KIND = {'StarSize': 'SimplePassData', 'LampLight': 'SimplePassData', 'FarGroundShade': 'SSAOPassData', 'SunGlare': 'SunGlarePassData'}
MAPKEY = {'S': 'StarSize', 'L': 'LampLight', 'G': 'FarGroundShade', 'U': 'SunGlare'}
T95 = {1: 6.314, 2: 2.920, 3: 2.353, 4: 2.132, 5: 2.015, 6: 1.943}
COUNT = {
    'StarSize': re.compile(r'stars: draws by angle so far: periphery (\d+) / (\d+), focus (\d+) / (\d+); stock for want of the focus view\'s size (\d+); passes not armed (\d+)'),
    'LampLight': re.compile(r'view fixes: lamps: blocks changed periphery L (\d+) R (\d+) \(x[\d.]+, x[\d.]+\), focus read and left L (\d+) R (\d+); stock: no focus yet (\d+), refused (\d+)'),
    'FarGroundShade': re.compile(r"view fixes: far ground's shade: draws changed periphery L (\d+) R (\d+), focus left to DCS L (\d+) R (\d+)"),
    'SunGlare': re.compile(r'view fixes: sun glare: values kept periphery L (\d+) R (\d+), given to the focus L (\d+) R (\d+); stock: no value yet (\d+), no such draw (\d+)')}
REFUSE = {
    'StarSize': re.compile(r"stars: (?:\[Color\] StarSize stays off|a fault in our part|identity job for .* not recorded|no star draw found)"),
    'LampLight': re.compile(r'view fixes: (?:the )?lamps?[^:]* left as DCS has it'),
    'FarGroundShade': re.compile(r"view fixes: (?:the )?far ground[^:]* left as DCS has it"),
    'SunGlare': re.compile(r'view fixes: (?:the )?sun[^:]* left as DCS has it')}
APART = {k: re.compile(r"both eyes: frames that differed (\d+), fell back to DCS's %s (\d+) times" % w) for k, w in (('StarSize', 'stars'), ('SunGlare', 'glare'))}
STATE = re.compile(r"view fixes: lamps (on|off), far ground's shade (on|off), sun glare (on|off)")
STAR = re.compile(r'stars: \[Color\] StarSize=(\d)')


# --- the log
def counters(tl, key):
    return [(t, [int(x) for x in m.groups()]) for t, l in tl for m in [COUNT[key].search(l)] if m]


def state_at(tl, when):
    """{lever: on?} as the log says it at that time."""
    s = dict.fromkeys(LEVERS, False)
    for t, l in tl:
        if t > when:
            break
        m = STATE.search(l)
        if m:
            s['LampLight'], s['FarGroundShade'], s['SunGlare'] = (x == 'on' for x in m.groups())
        m = STAR.search(l)
        if m:
            s['StarSize'] = m[1] == '1'
    return s


def log_faults(tl, key):
    bad = sorted({l[13:220].strip() for _, l in tl if REFUSE[key].search(l)})
    c = counters(tl, key)
    if not c:
        return bad + ['no counter line of it']
    last = c[-1][1]
    grown = [b - (c[0][1][i] if len(c) > 1 else 0) for i, b in enumerate(last[:4])]
    if min(grown) <= 0:
        bad.append('its counters did not grow in every view: periphery %d / %d, focus %d / %d' % tuple(grown))
    if len(last) > 4 and key != 'SunGlare' and last[4 if key == 'StarSize' else 5] > 0.01 * max(1, sum(last[:2])):
        bad.append('refused or left stock: %s' % last[4:])
    if key == 'SunGlare' and last[4] > 0.05 * max(1, sum(last[2:4])):
        bad.append('no value for the focus %d times' % last[4])
    if key in APART:   # engine from 26c332f2 on: both eyes get the fix or neither; a fall back means the fix was not on all the time
        n = [(int(m[1]), int(m[2])) for _, l in tl for m in [APART[key].search(l)] if m]
        if n and n[-1][1]:
            bad.append('fell back to DCS for unequal eyes %d times (%d frames differed)' % (n[-1][1], n[-1][0]))
    return bad


def gpu_maps(tl, mk):
    """[(states, {pass kind: ms, 'all': ms})] by the marks 'vf map <letters>'."""
    out = []
    for i, (t, lab) in enumerate(mk):
        m = re.match(r'vf map (\w+)$', lab)
        if not m:
            continue
        e = mk[i + 1][0] if i + 1 < len(mk) else tl[-1][0]
        r, n = {}, 0
        for _, l in ((x, l) for x, l in tl if t <= x <= e):
            q = re.search(r'gpu passes: (\d+) frames read', l)
            n = int(q[1]) if q else n
            q = re.search(r'gpu passes: ([\d.]+) ms/frame exclusive', l)
            if q:
                r['all'] = float(q[1])
            q = re.search(r'\s(\w+PassData)\s+([\d.]+)(?:\s+[\d.]+){5}\s*$', l)
            if q:
                r.setdefault(q[1], float(q[2]))
        if n >= 60 and 'all' in r:
            out.append((m[1], r))
    return out


def cost(maps, key):
    """{row: (on - off, margin)} for the lever's pass kind and all passes; None without two maps of each state."""
    L = [k for k, v in MAPKEY.items() if v == key][0]
    res = {}
    for row in (KIND[key], 'all'):
        groups = {}
        for lab, r in maps:
            groups.setdefault(lab, []).append(r.get(row, 0.0))
        on = next((g for lab, g in groups.items() if L in lab), [])
        off = groups.get('O', [])
        dof = sum(len(g) - 1 for g in groups.values())
        if len(on) < 2 or len(off) < 2 or dof < 1:
            return None
        mean = lambda g: sum(g) / len(g)  # noqa: E731
        s = math.sqrt(sum((x - mean(g)) ** 2 for g in groups.values() for x in g) / dof)
        res[row] = (mean(on) - mean(off), T95.get(dof, 1.9) * s * math.sqrt(1 / len(on) + 1 / len(off)))
    return res


# --- the pictures
def load(folder):
    """One capture: {(layer, eye): dict(lum, rgb, alpha, tan=(l, r, u, d), pose)}, means over its submissions, or a word why not."""
    import numpy as np
    p = os.path.join(folder, 'capture.jsonl')
    if not os.path.exists(p):
        return 'no capture.jsonl'
    rec = [json.loads(l) for l in open(p, encoding='utf-8') if l.strip()]
    subs = [r for r in rec if 'layers' in r]
    if not subs or not any(r.get('reason') == 'complete' for r in rec):
        return 'the capture did not end complete'
    acc, lut = {}, np.array([(c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4) for c in (i / 255 for i in range(256))], np.float32)
    for r in subs:
        proj = [y for y in r['layers'] if y['type'] == 'projection']
        if len(proj) == 1 and len(proj[0]['views']) == 4:   # Pimax's own Quad Views: one layer of four views, periphery L R, focus L R
            proj = [dict(views=proj[0]['views'][:2]), dict(views=proj[0]['views'][2:])]
        if len(proj) != 2:
            return '%d projection layers: the periphery and the focus are not apart (frame generation not paused?)' % len(proj)
        for li, y in enumerate(proj):
            for v, w in enumerate(y['views']):
                s = max(1, w.get('scale', 1))
                W, H = w['w'] // s, w['h'] // s
                a = np.fromfile(os.path.join(folder, w['file']), np.uint8)
                if a.size != W * H * 4:   # the index may give the stored size itself
                    W, H = w['w'], w['h']
                a = a.reshape(H, W, 4)
                rgb = lut[a[..., 2::-1] if w.get('bgra') else a[..., :3]]
                l, rr, u, d = (math.tan(x) for x in w['fov'])
                sw, sh = (rr - l) / w['rect'][2], (u - d) / w['rect'][3]
                ox, oy = w['cropOffset']
                box = (l + ox * sw, l + (ox + W * s) * sw, u - oy * sh, u - (oy + H * s) * sh)
                k = acc.setdefault((li, v), dict(rgb=0, n=0, tan=box, pose=w['pose'], whole=(l, rr, u, d), alpha=a[..., 3].copy(), white=0))
                if max(abs(x - z) for x, z in zip(k['pose'] + list(k['whole']), w['pose'] + [l, rr, u, d])) > 2e-3:
                    return 'the head moved inside the capture'
                k['rgb'] = k['rgb'] + rgb
                k['white'] = k['white'] + (a[..., :3].min(-1) >= 250)
                k['n'] += 1
    for k in acc.values():
        k['rgb'] = k['rgb'] / k['n']
        k['lum'] = k['rgb'] @ np.array([0.2126, 0.7152, 0.0722], np.float32)
        k['white'] = k['white'] / k['n']
        k['full'] = k['rgb'].max(-1) >= 0.95
    return acc if len(acc) == 4 else '%d of 4 pictures' % len(acc)


def grid(im):
    import numpy as np
    h, w = im['lum'].shape
    l, r, u, d = im['tan']
    return l + (np.arange(w) + 0.5) / w * (r - l), u - (np.arange(h) + 0.5) / h * (u - d)


def cut(im, box, key='lum'):
    """The part of a picture inside box = (l, r, u, d) in tangents."""
    x, y = grid(im)
    ix, iy = ((x > box[0]) & (x < box[1])).nonzero()[0], ((y < box[2]) & (y > box[3])).nonzero()[0]
    if not len(ix) or not len(iy):
        return None
    return im[key][iy[0]:iy[-1] + 1, ix[0]:ix[-1] + 1]


def pixel(im):
    h, w = im['lum'].shape
    return (im['tan'][1] - im['tan'][0]) / w * (im['tan'][2] - im['tan'][3]) / h


CELL = math.radians(0.25)


def cut_off(caps, v):
    """Directions (cells of 0.25 deg, with their neighbours) where a point is cut at white in the focus of any state or in the periphery with the fix on: left out everywhere."""
    import numpy as np
    from scipy.ndimage import binary_dilation
    n = int(2 * T(60) / CELL)
    m = np.zeros((n, n), bool)
    for im in [c[1, v] for c in caps.values()] + [caps['on'][0, v]]:
        x, y = grid(im)
        i, j = im['full'].nonzero()
        m[np.clip(((y[i] + T(60)) / CELL).astype(int), 0, n - 1), np.clip(((x[j] + T(60)) / CELL).astype(int), 0, n - 1)] = True
    return binary_dilation(m, iterations=2, structure=np.ones((3, 3), bool))


def excess(im, box, mask):
    """Light above the local background (medians of 3 deg fields: a point in the periphery is 0.4 deg wide) in box, in light times solid angle; the background's mean; points that stand out."""
    import numpy as np
    from scipy.ndimage import map_coordinates
    a = cut(im, box)
    H, W = a.shape
    ny, nx = (max(2, int(round(math.degrees(s) / 3))) for s in (box[2] - box[3], box[1] - box[0]))   # the same fields in both views
    ey, ex = np.linspace(0, H, ny + 1).astype(int), np.linspace(0, W, nx + 1).astype(int)
    b = np.array([[np.median(a[ey[i]:ey[i + 1], ex[k]:ex[k + 1]]) for k in range(nx)] for i in range(ny)])
    yy, xx = np.mgrid[0:H, 0:W]
    bg = map_coordinates(b, [(yy + 0.5) / H * ny - 0.5, (xx + 0.5) / W * nx - 0.5], order=1, mode='nearest')
    e = a - bg
    x, y = grid(im)
    x, y = x[(x > box[0]) & (x < box[1])], y[(y < box[2]) & (y > box[3])]
    e = np.where(mask[((y + T(60)) / CELL).astype(int)[:, None], ((x + T(60)) / CELL).astype(int)[None, :]], 0, e)
    sig = 1.4826 * float(np.median(np.abs(e))) + 2e-4
    return float(e.sum()) * pixel(im), float(bg.mean()), int((e > 8 * sig).sum())


def inside(im, m=0.03):
    l, r, u, d = im['tan']
    return l + m * (r - l), r - m * (r - l), u - m * (u - d), d + m * (u - d)


T = lambda deg: math.tan(math.radians(deg))  # noqa: E731


def points(caps, lo, hi, eyes=(0, 1)):
    """Per state the periphery's and the focus's light above the background, both eyes together, between two elevations (deg)."""
    out, mask = {}, {v: cut_off(caps, v) for v in eyes}
    for st, c in caps.items():
        P = F = 0.0
        n = []
        for v in eyes:
            b = inside(c[1, v])
            box = (b[0], b[1], min(b[2], T(hi)), max(b[3], T(lo)))
            P += excess(c[0, v], box, mask[v])[0]
            f = excess(c[1, v], box, mask[v])
            F += f[0]
            n.append(f[2])
        out[st] = (P, F, min(n))
    return out


def means(caps, lo, hi, box_of=None, eyes=(0, 1)):
    out = {}
    for st, c in caps.items():
        P = F = 0.0
        for v in eyes:
            b = inside(c[1, v])
            box = box_of(v) if box_of else (b[0], b[1], min(b[2], T(hi)), max(b[3], T(lo)))
            P += float(cut(c[0, v], box).mean()) / len(eyes)
            F += float(cut(c[1, v], box).mean()) / len(eyes)
        out[st] = (P, F)
    return out


def rel(a, b):
    return abs(a - b) / max(1e-9, (abs(a) + abs(b)) / 2)


def judge_points(m, star):
    (p1, f1, n1), (p2, f2, n2), (pn, fn, _) = m['off1'], m['off2'], m['on']
    r = dict(periphery_off=(p1 + p2) / 2, focus_off=(f1 + f2) / 2, periphery_on=pn, focus_on=fn, points_in_focus=min(n1, n2))
    if min(p1, p2, f1, f2) <= 0 or min(n1, n2) < 40 or pn <= 0 or fn <= 0:
        return 'INVALID', 'too few %s that are not cut at white (%d pixels stand out in the focus)' % ('stars' if star else 'lamps', min(n1, n2)), r
    drift_p, drift_f = rel(p1, p2), rel(f1, f2)
    Ro, Rn = r['periphery_off'] / r['focus_off'], pn / fn
    r.update(R_off=Ro, R_on=Rn, drift_periphery=drift_p, drift_focus=drift_f, focus_change=fn / r['focus_off'] - 1)
    said = 'periphery / focus %.2f -> %.2f, periphery x%.2f, focus %+.1f %% (drift %.1f %%, %.1f %%)' % (Ro, Rn, pn / r['periphery_off'], 100 * r['focus_change'], 100 * drift_p, 100 * drift_f)
    if star:
        if Ro < 2:
            return 'INVALID', 'the fault is not in this picture; ' + said, r
        ok = abs(math.log(Rn)) <= abs(math.log(Ro)) / 2 and 0.4 <= Rn <= 2.5
    else:
        fall = r['periphery_off'] / pn
        ok = fall >= 1.3 and fall - 1 > 2 * drift_p and abs(math.log(Rn)) < abs(math.log(Ro))
    if ok and abs(r['focus_change']) > 0.10 + 2 * drift_f:
        return 'LOOK', 'the focus changed too; ' + said, r
    return ('GOOD' if ok else 'NOT GOOD'), said, r


def judge_lamps(old, m):
    v, said, r = old
    (p1, f1), (p2, f2), (pn, fn) = m['off1'], m['off2'], m['on']
    if v == 'INVALID' or min(p1, f1, p2, f2, pn, fn) <= 0:
        return 'INVALID', said, r
    Ro, Rn, drift, focus = (p1 + p2) / (f1 + f2), pn / fn, max(rel(p1, p2), rel(f1, f2)), 2 * fn / (f1 + f2) - 1
    r.update(plain_R_off=Ro, plain_R_on=Rn, plain_drift=drift, plain_focus_change=focus)
    said = 'plain light, periphery / focus %.2f -> %.2f, focus %+.1f %% (drift %.1f %%); above the background: %s' % (Ro, Rn, 100 * focus, 100 * drift, said)
    if Ro < 1.5:
        return 'INVALID', 'the fault is not in this picture; ' + said, r
    ok = 0.8 <= Rn <= 1.25 and Ro / Rn - 1 > 2 * drift
    return ('LOOK' if ok and abs(focus) > 0.10 + 2 * drift else 'GOOD' if ok else 'NOT GOOD'), said, r


def judge_shade(g, sky):
    q = {k: v[0] / max(v[1], 1e-9) for k, v in g.items()}
    s = {k: v[0] / max(v[1], 1e-9) for k, v in sky.items()}
    off, soff = (q['off1'] + q['off2']) / 2, (s['off1'] + s['off2']) / 2
    drift, D, Ds = rel(q['off1'], q['off2']), q['on'] / off, s['on'] / soff
    foff = (g['off1'][1] + g['off2'][1]) / 2
    fch, fdr = g['on'][1] / max(foff, 1e-9) - 1, rel(g['off1'][1], g['off2'][1])
    r = dict(PF_off=off, PF_on=q['on'], D=D, drift=drift, D_sky=Ds, focus_change=fch, drift_focus=fdr)
    said = 'ground, periphery / focus %.3f -> %.3f, D %.3f (drift %.3f), sky D %.3f, focus %+.1f %%' % (off, q['on'], D, drift, Ds, 100 * fch)
    if foff < 0.005:
        return 'INVALID', 'the ground is too dark; ' + said, r
    if abs(Ds - 1) > 0.01 + 2 * rel(s['off1'], s['off2']):
        return 'OPEN', 'the sky changed too; ' + said, r
    if not D > 1 + max(0.01, 2 * drift):
        return 'NOT GOOD', said, r
    return ('LOOK' if abs(fch) > 0.01 + 2 * fdr else 'GOOD'), said, r


def find_sun(c):
    """Tangents of the sun in each periphery picture: the middle of the pixels at full white near the brightest field; its angle from the gaze."""
    import numpy as np
    out = {}
    for v in (0, 1):
        im = c[0, v]
        n = max(2, int(round(math.radians(1.0) / math.sqrt(pixel(im)))))
        a = im['lum']
        x, y = grid(im)
        a = a[y > T(3)]          # sky only
        H, W = a.shape[0] // n * n, a.shape[1] // n * n
        b = a[:H, :W].reshape(H // n, n, W // n, n).mean((1, 3))
        w = np.where(b >= b.max() - 0.02, b, 0)
        i, j = np.mgrid[0:b.shape[0], 0:b.shape[1]]
        cy, cx = (w * i).sum() / w.sum(), (w * j).sum() / w.sum()
        out[v] = (float(x[int((cx + 0.5) * n)]), float(y[int((cy + 0.5) * n)]), float(b.max()))
    return out


def judge_glare(caps):
    sun = find_sun(caps['off1'])
    ang = [math.degrees(math.atan(math.hypot(*sun[v][:2]))) for v in (0, 1)]
    r = dict(sun=sun, angle=ang)
    f = {v: caps['off1'][1, v]['tan'] for v in (0, 1)}
    if min(s[2] for s in sun.values()) < 0.7 or not all(21 <= a <= 40 for a in ang) or any(sun[v][1] <= f[v][2] or not f[v][0] < sun[v][0] < f[v][1] for v in (0, 1)):
        return 'INVALID', 'the sun is not above the focus, 21 to 40 deg from the gaze (found at %.0f and %.0f deg)' % tuple(ang), r

    def box(v):
        l, rr, u, d = f[v]
        return max(l, sun[v][0] - T(8)), min(rr, sun[v][0] + T(8)), u - 0.01 * (u - d), T(math.degrees(math.atan(u)) - 6)
    m = means(caps, 0, 0, box)
    p, ff = (m['off1'][0] + m['off2'][0]) / 2, (m['off1'][1] + m['off2'][1]) / 2
    dp, df = rel(m['off1'][0], m['off2'][0]), rel(m['off1'][1], m['off2'][1])
    Ro, Rn = ff / p, m['on'][1] / m['on'][0]
    white = max(float(cut(caps['off1'][0, v], box(v), 'white').mean()) for v in (0, 1))
    r.update(FP_off=Ro, FP_on=Rn, focus_change=m['on'][1] / ff - 1, periphery_change=m['on'][0] / p - 1, drift_focus=df, drift_periphery=dp, white=white)
    said = 'inside the edge, focus / periphery %.3f -> %.3f, focus %+.1f %%, periphery %+.1f %% (drift %.1f %%, %.1f %%), sun at %.0f deg' % (Ro, Rn, 100 * r['focus_change'], 100 * r['periphery_change'], 100 * df, 100 * dp, sum(ang) / 2)
    if white > 0.5:
        return 'OPEN', 'half of the strip is at full white; ' + said, r
    if Ro >= 0.98:
        return 'INVALID', 'no edge in this picture; ' + said, r
    ok = abs(math.log(Rn)) <= abs(math.log(Ro)) / 2 and r['focus_change'] > 2 * df and abs(r['periphery_change']) <= 0.02 + 2 * dp
    return ('GOOD' if ok else 'NOT GOOD'), said, r


# --- the PNGs
def sample(im, box, w, h, order=1):
    """The picture in box on w x h points, 0..255 sRGB; the periphery is enlarged as the headset does it."""
    import numpy as np
    from scipy.ndimage import map_coordinates
    l, r, u, d = im['tan']
    H, W = im['lum'].shape
    x = (box[0] + (np.arange(w) + 0.5) / w * (box[1] - box[0]) - l) / (r - l) * W - 0.5
    y = (u - (box[2] - (np.arange(h) + 0.5) / h * (box[2] - box[3]))) / (u - d) * H - 0.5
    yy, xx = np.meshgrid(y, x, indexing='ij')
    g = [map_coordinates(im['rgb'][..., i], [yy, xx], order=order, mode='constant') for i in range(3)]
    al = map_coordinates(im['alpha'].astype(np.float32) / 255, [yy, xx], order=1, mode='constant')
    return np.stack(g, -1), al


def srgb(a):
    import numpy as np
    a = np.clip(a, 0, 1)
    return (np.where(a <= 0.0031308, a * 12.92, 1.055 * a ** (1 / 2.4) - 0.055) * 255 + 0.5).astype(np.uint8)


def sheet(path, rows, heads):
    """rows: [(label, [picture, ...])] side by side with white words."""
    import numpy as np
    from PIL import Image, ImageDraw
    h, w = rows[0][1][0].shape[:2]
    out = Image.new('RGB', (len(heads) * (w + 6) + 6, 22 + len(rows) * (h + 24)), (40, 40, 40))
    dr = ImageDraw.Draw(out)
    for j, t in enumerate(heads):
        dr.text((10 + j * (w + 6), 5), t, fill=(255, 255, 255))
    for i, (lab, pics) in enumerate(rows):
        dr.text((10, 24 + i * (h + 24)), lab, fill=(255, 220, 120))
        for j, a in enumerate(pics):
            out.paste(Image.fromarray(np.ascontiguousarray(srgb(a))), (6 + j * (w + 6), 40 + i * (h + 24)))
    out.save(path)


def crops(out, key, caps):
    """viewfix-<key>-crops.png: periphery and focus of the same 8 deg where the periphery changed most, off and on; viewfix-<key>-view.png: both eyes as put together (focus over periphery), off and on."""
    import numpy as np
    v, off, on = 1, caps['off1'], caps['on']
    b = inside(off[1, v])
    side = {'StarSize': (b[0], b[1], b[2], T(6)), 'LampLight': (b[0], b[1], T(-2), b[3]), 'FarGroundShade': (b[0], b[1], T(-1), T(-12)), 'SunGlare': (b[0], b[1], off[1, v]['tan'][2], T(8))}[key]
    z, best = T(4), None
    src = 1 if key == 'SunGlare' else 0
    for cy in np.linspace(side[2] - z, max(side[3] + z, side[2] - 3 * z), 5):
        for cx in np.linspace(side[0] + z, side[1] - z, 9):
            bx = (cx - z, cx + z, cy + z, cy - z)
            d = float(np.abs(cut(on[src, v], bx) - cut(off[src, v], bx)).sum())
            if best is None or d > best[0]:
                best = (d, bx)
    bx, n = best[1], 440
    pic = lambda c, li: sample(c[li, v], bx, n, n)[0]  # noqa: E731
    sheet(os.path.join(out, 'viewfix-%s-crops.png' % key), [('periphery (right eye, 8 x 8 deg)', [pic(off, 0), pic(on, 0)]), ('focus, the same directions', [pic(off, 1), pic(on, 1)])], ['OFF', 'ON'])

    def view(c, e):
        l, r, u, d = c[1, e]['tan']
        g = T(12)
        box = (l - g, r + g, u + g, d - g)
        p, _ = sample(c[0, e], box, 900, 900)
        f, a = sample(c[1, e], box, 900, 900)
        return p * (1 - a[..., None]) + f * a[..., None]
    sheet(os.path.join(out, 'viewfix-%s-view.png' % key), [('left eye, focus over periphery', [view(off, 0), view(on, 0)]), ('right eye', [view(off, 1), view(on, 1)])], ['OFF', 'ON'])
    return ['viewfix-%s-crops.png' % key, 'viewfix-%s-view.png' % key]


# --- a round
def read_scene(arm, scene, key, tl, mk):
    """({state: capture}, reasons)."""
    caps, why = {}, []
    for st in ('off1', 'on', 'off2'):
        f = sorted(glob.glob(os.path.join(glob.escape(arm), 'tap', 'cap*_%s_%s' % (scene, st))))
        c = load(f[-1]) if f else 'not taken'
        if isinstance(c, str):
            why.append('picture %s %s: %s' % (scene, st, c))
            continue
        caps[st] = c
        t = next((x for x, l in mk if l == 'vf %s %s' % (scene, st)), None)
        if t is None or state_at(tl, t)[key] != (st == 'on'):
            why.append('%s was not %s in the log at picture %s' % (key, 'on' if st == 'on' else 'off', st))
    if len(caps) == 3:
        for k in caps['on']:
            for s in ('off1', 'off2'):
                a, b = caps['on'][k], caps[s][k]
                if a['lum'].shape != b['lum'].shape or max(abs(x - y) for x, y in zip(list(a['pose']) + list(a['tan']), list(b['pose']) + list(b['tan']))) > 2e-3:
                    why.append('pose or field of view differ between on and %s' % s)
    return caps, sorted(set(why))


EYES = 1.25   # round 20261224-0835: with StarSize on the left eye had 4.15 and the right one 1.75, hidden in the figure of both


def both_eyes(judged, of_eye):
    """The verdict of both eyes together, NOT GOOD when the fix leaves them apart: their change (on / off) differs by more than EYES."""
    v, said, r = judged
    c, w = [], []
    for e in (0, 1):
        m = of_eye(e)
        R = {k: x[0] / max(x[1], 1e-12) for k, x in m.items()}
        w.append((R['off1'] + R['off2']) / 2)
        c.append(R['on'])
    ch = [c[0] / max(w[0], 1e-9), c[1] / max(w[1], 1e-9)]
    if min(ch) <= 0:
        return v, said, r
    r.update(eyes_off=w, eyes_on=c)
    said += '; left / right eye %.2f / %.2f -> %.2f / %.2f' % (w[0], w[1], c[0], c[1])
    if v != 'INVALID' and max(ch) / min(ch) > EYES:
        return 'NOT GOOD', 'THE EYES DIFFER; ' + said, r
    return v, said, r


def judge(key, caps):
    if key == 'StarSize':
        return both_eyes(judge_points(points(caps, 6, 60), True), lambda e: points(caps, 6, 60, (e,)))
    if key == 'LampLight':
        return both_eyes(judge_lamps(judge_points(points(caps, -20, -2), False), means(caps, -20, -2)), lambda e: means(caps, -20, -2, None, (e,)))
    if key == 'FarGroundShade':
        v, said, r = judge_shade(means(caps, -10, -3), means(caps, 5, 60))
        for lo, hi in ((-3, -1), (-6, -3), (-12, -6), (-20, -12)):   # for the report only
            m = means(caps, lo, hi)
            r['D %d to %d deg' % (hi, lo)] = m['on'][0] / m['on'][1] / ((m['off1'][0] / m['off1'][1] + m['off2'][0] / m['off2'][1]) / 2)
        return v, said, r
    return judge_glare(caps)


def readout(run):
    res, note = {}, []
    arms = {n: max(glob.glob(os.path.join(glob.escape(run), 'rig', 'viewfix_%s_*' % n)), key=os.path.getmtime, default=None) for n in ('night', 'day')}
    data = {}
    for n, arm in arms.items():
        if arm:
            tl, mk = rb.timed(arm, rb.lines(rb.qvlog(arm))), rb.marks(arm)
            data[n] = (arm, tl, mk, gpu_maps(tl, mk))
            err = rb.run_json(arm).get('error')
            if err:
                note.append('start %s: %s' % (n, str(err)[:200]))
    for key, (start, scene) in LEVERS.items():
        if start not in data or not data[start][1]:
            res[key] = dict(verdict='NOT FLOWN' if start not in arms or not arms[start] else 'INVALID', said='start %s was not flown or left no log' % start)
            continue
        arm, tl, mk, maps = data[start]
        why = log_faults(tl, key)
        caps, w2 = read_scene(arm, scene, key, tl, mk)
        why += w2
        r = dict(verdict='INVALID', said='; '.join(why))
        if len(caps) == 3:
            try:
                v, said, num = judge(key, caps)
                r = dict(verdict='INVALID' if why else v, said='; '.join(why + [said]), numbers=num)
            except Exception as e:  # noqa: BLE001: one lever's picture never takes the others' answer
                r['said'] = '; '.join(why + ['the pictures could not be read (%s: %s)' % (type(e).__name__, e)])
            try:
                r['png'] = crops(run, key, caps)
            except Exception as e:  # noqa: BLE001
                note.append('%s: no PNG (%s: %s)' % (key, type(e).__name__, e))
        c = cost(maps, key)
        if c:
            r['gpu_ms'] = {k: [round(x, 4) for x in v] for k, v in c.items()}
            d, m = c[KIND[key]]
            r['gpu_said'] = 'GPU %+.3f ms (+-%.3f) in %s, all passes %+.3f (+-%.3f)%s' % (d, m, KIND[key], c['all'][0], c['all'][1], ': COSTS OVER 0.05 ms' if d > 0.05 else ': over 0.05 ms not excluded' if d + m > 0.05 else '')
        else:
            r['gpu_said'] = 'GPU cost: no two maps of each state'
        res[key] = r
    return res, note


def write(run, res, note):
    word = '; '.join('%s %s' % (k, r['verdict']) for k, r in res.items())
    json.dump(dict(verdict=word, levers=res, notes=note), open(os.path.join(run, 'readout-viewfix.json'), 'w', encoding='utf-8'), indent=1, default=float)
    o = ['# View fixes, off against on', '', '**%s**' % word, ''] + ['- **%s: %s**. %s. %s.%s' % (k, r['verdict'], r['said'], r.get('gpu_said', ''), ' Pictures: %s.' % ', '.join(r['png']) if r.get('png') else '') for k, r in res.items()]
    o += [''] + ['- ' + n for n in note] + ['', 'The look is decided from the pictures, not by these words. They stay on this PC. Rules: the head of readout_viewfix.py.']
    open(os.path.join(run, 'readout-viewfix.md'), 'w', encoding='utf-8').write('\n'.join(o) + '\n')
    print('\n'.join(o))


def early_check(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument('--early', action='store_true')
    ap.add_argument('--arm', required=True)
    ap.add_argument('--item', default='')
    ap.add_argument('--arm-name', default='')
    ap.add_argument('--min-fps', type=float, default=None)
    a = ap.parse_args(argv)
    probs, info = early.common(a.arm, a.min_fps, need_marks=False)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    name = a.arm_name or os.path.basename(os.path.dirname(os.path.abspath(a.arm)))
    keys = ('StarSize', 'LampLight') if 'night' in name else ('FarGroundShade', 'SunGlare')   # the sun's scene comes later; with -EngineOff it is the only one
    dead = {k: log_faults(tl, k) for k in keys}
    info += ['%s: %s' % (k, 'at work' if not d else d[0]) for k, d in dead.items()]
    if all(dead.values()):
        probs.append('no lever of this start works: ' + '; '.join('%s: %s' % (k, d[0]) for k, d in dead.items()))
    return early.finish(probs, info)


# --- self-test: a made-up round on disk with pictures of known ratios
def synth(root, star_off=36.0, star_on=1.0, lamp_off=3.2, lamp_on=1.0, shade_off=0.93, shade_on=1.0, glare_off=0.0, glare_on=1.0, focus_star=1.0, gain=1.0, one_eye=0.0, refuse=False, wrong_state=False, sun_deg=26.0, noise=0.0):
    import numpy as np
    rng = np.random.default_rng(5)
    fov = {(0, 0): (-56.82, 45.91, 51.67, -51.67), (0, 1): (-45.91, 56.82, 51.67, -51.67), (1, 0): (-23.07, 18.91, 20.78, -20.78), (1, 1): (-18.91, 23.07, 20.78, -20.78)}
    size = {0: (1076, 1060), 1: (976, 964)}
    pts = {k: (rng.uniform(-0.45, 0.45, n), rng.uniform(a, b, n), rng.lognormal(0, 0.6, n)) for k, n, a, b in (('star', 260, T(2), T(24)), ('lamp', 700, T(-24), T(-2.5)))}
    enc = lambda a: srgb(a + (rng.normal(0, noise, a.shape) if noise else 0))  # noqa: E731

    def draw(scene, on, li, v):
        W, H = size[li]
        l, r, u, d = (T(x) for x in fov[li, v])
        x, y = l + (np.arange(W) + 0.5) / W * (r - l), u - (np.arange(H) + 0.5) / H * (u - d)
        X, Y = np.meshgrid(x, y)
        if scene == 'night':
            a = np.where(Y > 0, 0.004, 0.0001)   # the ground of round 0621 is black but for its lamps
            area = (r - l) / W * (u - d) / H
            for k, foff, fon in (('star', star_off, star_on), ('lamp', lamp_off, lamp_on)):
                f = ((fon + (foff - fon) * (one_eye if v == 0 and k == 'star' else 0)) if on else foff) if li == 0 else (focus_star if on and k == 'star' else 1.0)
                px, py, e = pts[k]
                ix, iy = ((px - l) / (r - l) * W).astype(int), ((u - py) / (u - d) * H).astype(int)
                ok = (ix > 0) & (ix < W - 1) & (iy > 0) & (iy < H - 1)
                for dy in (-1, 0, 1):   # 3 x 3 pixels: the smallest half size is 1.5 (star_size.h)
                    for dx in (-1, 0, 1):
                        np.add.at(a, (iy[ok] + dy, ix[ok] + dx), gain * 1.2e-7 / 9 * e[ok] * f / area)
        else:
            base = np.where(Y > 0, 0.30 + 0.1 * Y, 0.10 + 0.02 * np.sin(40 * X))
            if li == 0 and scene == 'shade':
                base = np.where(Y > 0, base, base * (shade_on if on else shade_off))
            if scene == 'glare':
                g = 0.25 * np.exp(-np.hypot(X, Y - T(sun_deg)) / T(9))
                base = base + g * (1.0 if li == 0 else (glare_on if on else glare_off))
                base = np.where(np.hypot(X, Y - T(sun_deg)) < T(1.0), 1.0 if li == 0 else base, base)
            a = base
        rgba = np.dstack([enc(a)] * 3 + [np.full(a.shape, 255, np.uint8)])
        return rgba

    t0 = dt.datetime(2026, 12, 24, 5, 0, 0)
    for start, scenes in (('night', ['night']), ('day', ['shade', 'glare'])):
        arm = os.path.join(root, 'rig', 'viewfix_%s_1224-0500_off' % start)
        os.makedirs(os.path.join(arm, 'tap'))
        t, marks, log, n = t0, [], [], 0
        open(os.path.join(arm, 'dcs.log'), 'w').write('2026-12-24 04:00:00.000 INFO    WORLD (Main): ModelTimeQuantizer: ANTIFREEZE ENABLED\n')
        json.dump(dict(started=t0.isoformat()), open(os.path.join(arm, 'run.json'), 'w'))
        S = lambda s: t.strftime('%H:%M:%S.') + '%03d ' % (t.microsecond // 1000) + s  # noqa: E731
        mark = lambda s: marks.append('%s\t1\t%s' % (t.isoformat(), s))  # noqa: E731
        k = [0]

        def count():
            k[0] += 1
            c = 1000 * (k[0] - 1)
            log.append(S('perf: fps=60.0'))
            if start == 'night':
                log.append(S("stars: draws by angle so far: periphery %d / %d, focus %d / %d; stock for want of the focus view's size 0; passes not armed 0; focus sizes copied 9" % (c, c, c, c)))
                log.append(S('view fixes: lamps: blocks changed periphery L %d R %d (x3.330, x3.330), focus read and left L %d R %d; stock: no focus yet 1, refused %d' % (c, c, c, c, c if refuse else 0)))
            else:
                log.append(S("view fixes: far ground's shade: draws changed periphery L %d R %d, focus left to DCS L %d R %d" % (c, c, c, c)))
                log.append(S('view fixes: sun glare: values kept periphery L %d R %d, given to the focus L %d R %d; stock: no value yet 2, no such draw 0' % (c, c, c, c)))

        def keys(st):   # letters on
            f = lambda q: 'on' if q in st else 'off'  # noqa: E731
            log.append(S("view fixes: lamps %s, far ground's shade %s, sun glare %s" % (f('L'), f('G'), f('U'))))
            log.append(S('stars: [Color] StarSize=%d' % ('S' in st)))
        keys('SL' if start == 'night' else 'GU')
        count()
        t += dt.timedelta(seconds=61)
        count()
        for sc in scenes:
            for st in ('off1', 'on', 'off2'):
                t += dt.timedelta(seconds=4)
                keys({'night': 'SL', 'shade': 'G', 'glare': 'U'}[sc] if st == 'on' and not wrong_state else '')
                t += dt.timedelta(seconds=2)
                mark('vf %s %s' % (sc, st))
                d = os.path.join(arm, 'tap', 'cap%02d_%s_%s' % (n, sc, st))
                n += 1
                os.makedirs(d)
                L = []
                for li in (0, 1):
                    V = []
                    for v in (0, 1):
                        draw(sc, st == 'on', li, v).tofile(os.path.join(d, 's0000_L%d_v%d.rgba' % (li, v)))
                        V.append(dict(pose=[0.03 * (2 * v - 1), 0, 0, 0, 0, 0, 1], fov=[math.radians(x) for x in fov[li, v]], rect=[0, 0, *size[li]], file='s0000_L%d_v%d.rgba' % (li, v), w=size[li][0], h=size[li][1], cropOffset=[0, 0], scale=1, bgra=False))
                    L.append(dict(type='projection', views=V))
                open(os.path.join(d, 'capture.jsonl'), 'w').write('\n'.join(json.dumps(x) for x in ({'header': 1}, {'n': 0, 'layers': L}, {'end': 1, 'reason': 'complete'})))
        for i, m in enumerate(('O', 'S', 'L', 'L', 'S', 'O') if start == 'night' else ('O', 'GU', 'GU', 'O')):
            t += dt.timedelta(seconds=2)
            mark('vf map ' + m)
            t += dt.timedelta(seconds=6)
            log.append(S('  gpu passes: 149 frames read of 150 measured'))
            log.append(S('  gpu passes: %.2f ms/frame exclusive GPU time in passes, 27 kinds' % (16.80 + 0.01 * i)))
            for kind, ms in (('SimplePassData', 1.0 + 0.002 * i + 0.08 * (m == 'S')), ('SSAOPassData', 0.6 + 0.001 * i), ('SunGlarePassData', 0.05)):
                log.append(S('    %-46s %6.3f %7.3f %8.3f %7.1f %8.4f %8.3f' % (kind, ms, ms, ms, 4, ms / 4, 0.02)))
        t += dt.timedelta(seconds=2)
        count()
        mark('end')
        open(os.path.join(arm, 'marks.tsv'), 'w').write('time\tqpc\tlabel\n' + '\n'.join(marks) + '\n')
        open(os.path.join(arm, 'DcsQvCull.log'), 'w').write('\n'.join(log) + '\n')


def selftest():
    bad = []

    def run(name, want, near=None, **k):
        with tempfile.TemporaryDirectory() as d:
            synth(d, **k)
            res, note = readout(d)
            for key, w in want.items():
                if res[key]['verdict'] != w:
                    bad.append('%s: %s is %s (%s), want %s' % (name, key, res[key]['verdict'], res[key]['said'][:200], w))
            for key, f, w, tol in near or ():
                x = res[key]['numbers'][f]
                if abs(x / w - 1) > tol:
                    bad.append('%s: %s %s measured %.3f, made %.3f' % (name, key, f, x, w))
            if note or any(not os.path.exists(os.path.join(d, p)) for r in res.values() for p in r.get('png', ['none'])):
                bad.append('%s: PNG missing or a note: %s' % (name, note))
            return res
    allgood = dict(StarSize='GOOD', LampLight='GOOD', FarGroundShade='GOOD', SunGlare='GOOD')
    # faint points: nothing is cut at white, so the ratios made must come out as made
    r = run('faint', allgood, [('StarSize', 'R_off', 36, .15), ('StarSize', 'R_on', 1, .15), ('LampLight', 'R_off', 3.2, .15), ('LampLight', 'R_on', 1, .15), ('FarGroundShade', 'PF_off', .93, .01), ('FarGroundShade', 'D', 1 / .93, .01), ('SunGlare', 'FP_on', 1, .01)], gain=1.0)
    if 'COSTS OVER 0.05' not in r['StarSize']['gpu_said'] or 'COSTS' in r['LampLight']['gpu_said'] or 'COSTS' in r['FarGroundShade']['gpu_said']:
        bad.append('GPU cost: %s / %s' % (r['StarSize']['gpu_said'], r['LampLight']['gpu_said']))
    run('bright stars, cut at white, noise', allgood, gain=12.0, noise=0.0015)
    run('nothing changes', dict(StarSize='NOT GOOD', LampLight='NOT GOOD', FarGroundShade='NOT GOOD', SunGlare='NOT GOOD'), star_on=36, lamp_on=3.2, shade_on=.93, glare_on=0)
    run('focus changes', dict(StarSize='LOOK', LampLight='GOOD'), focus_star=1.4)
    run('one eye half mended', dict(StarSize='NOT GOOD', LampLight='GOOD'), one_eye=0.04)
    run('refused', dict(LampLight='INVALID', StarSize='GOOD'), refuse=True)
    run('the keys did not switch', dict.fromkeys(LEVERS, 'INVALID'), wrong_state=True)
    run('sun too far', dict(SunGlare='INVALID', FarGroundShade='GOOD'), sun_deg=45)
    for b in bad:
        print('FAIL', b)
    print('self-test %s: 8 made-up rounds' % ('FAILED (%d)' % len(bad) if bad else 'passed'))
    return 1 if bad else 0


def main():
    if '--early' in sys.argv:
        return early.guarded(early_check, sys.argv[1:])
    ap = argparse.ArgumentParser()
    ap.add_argument('--run')
    ap.add_argument('--selftest', action='store_true')
    a = ap.parse_args()
    if a.selftest:
        return selftest()
    write(a.run, *readout(a.run))
    return 0


if __name__ == '__main__':
    sys.exit(main())
