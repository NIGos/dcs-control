r"""readout_ah082.py (2026-12-26, written before any flight of it): the three short starts of the night (fly-r12-ah082.ps1), two in the AH-64D, one in the F-4E, for what was mended behind beta 3. Prices nothing.
  py -3 -I -X utf8 readout_ah082.py --kind fg2x|native4|fsr --run <round>      writes readout-<kind>.md / .json (native4: a picture too); exit 0 with any verdict
  py -3 -I -X utf8 readout_ah082.py --early --arm <run>\early --item <kind>  the rig's watchdog 25 s behind the start: exit 3 = our module does not write, or no image is generated (fsr: 20 s behind it; Cheeky is not our build, or DLSS evaluates nothing)
  py -3 -I -X utf8 readout_ah082.py --kind fg2x --arm-log <arm> [--window symbols]    the rows on a stored start;  --selftest
PASS = every row PASS, FAIL = one row FAIL, else OPEN. Why the Apache: at the settings the app writes, the F-4E ramp of close082 refuses 0.0 to 0.2 pairs per 100 (0841's f1 starts, 1827): a PASS there says nothing.
FG2X     Quad Views, foveated frame generation fixed at 2X, DLSS 5, the head turning 75 deg/s all the time
 refused  finding S1 (layer-ofxr-synth.md): pairs refused as busy plus pairs kept by a wait, per 100 real frames; only the checks of the history (0 and 5). Before the mend, same scene, settings and head: 26.2 and 28.4
          (20261224-0422), 21.7 to 25.1 (1151), 19.8 and 24.2 (1827). PASS at most 1.0; FAIL above, if the check is the history's; another check: OPEN. Load, else OPEN: 2X, 35 to 48 real frames, the graphics card the
          limit in at least 60 % of the perf lines. synthesis_busy result 4 (new with the mend: reads of the history queued
          behind an unfinished one) is no refusal; none of them = the case did not arise, OPEN instead of PASS
 fardepth finding F3 (between-qv-engine.md): focus views without Far depth because their view did not match ("FOV mismatch"), of the copies, between two of the engine's lines (30.4 s) with the head turning. Before: 10.6 and 4.0 %
          (0422), 6.0 and 9.2 % (1151). PASS at most 0.5 %, FAIL from 2.0 %, between OPEN
NATIVE4  Pimax's own Quad Views, frame generation 2X, the head turning (findings BFE-1, BFE-2 in between-fg-engine.md: the right focus image takes the left eye's cockpit data)
 eye      the log's word for it ([diagnostics] hud_capture: cockpit_mask 21 names the eye that cockpit_mask_eye gave). Only the right eye has symbols in the AH-64D (40 of 40 records, 20261204-0632): a record of eye 1 whose
          region ends beyond the wide image's width is the right focus image with the right eye's data = PASS; before the mend there can be none. The images of an eye share two records a second and the wide one asks first, so
          the focus image gets a few per cent of them: none is no proof of the fault, only a note, and 'symbols' decides
 symbols  generated images of the right focus view against the real ones on both sides: the best single shift is taken out (the layer places the symbols for the head at that moment), then 'found' = share of the real symbols that
          are there, 'stray' = symbols where none belong, in parts of the real ones. Bundled Quad Views, right: found 0.96 and 0.98, stray 0.00 (1151); a second copy: stray 0.7; taken out and not put back: found 0.09.
          With the left eye's data (which has none) the layer leaves them in, as with the option off, and they are smeared or double (read from the code, not seen). PASS found at least 0.90 and stray at most 0.10; FAIL found under 0.80 or stray over 0.20. The real images must judge as right among themselves (found 0.95), else OPEN
 menu     told, no verdict: George's menu opened (LCtrl+V), the head still, then turning: what the engine counted of crew menus after the tone map, how far the focus area moved, native4-george.png and native4-georgeturn.png.
          Before 0d9b5fc6 a generated focus image showed a second, smaller menu, the left eye's; whether it stood still or not, it was there. Only a package without that mend can show it
 The cockpit's edges (BFE-1's look) are for the eye: native4-focus.png, left focus over right focus, real | generated | real. On the ground the cockpit and the world move nearly alike, so they show little: 'symbols' and 'eye' are the proof, by the same choice of the eye.
BOTH     crash (as readout_close080.py); mode: 2 images a real frame, none switched off
FSR      Foveated Super Resolution alone, one mission restart, F-4E ramp. Until 0.8.1 this profile got Cheeky's released files, and the private DLSS of each finished mission stayed in video memory until DCS was closed; now it
          gets our build (e34b4c13), which lets it go (c732f972, d3d11_backend.cpp dcs_release_d3d11_private_feature). DCS itself releases no DLSS and makes a new set at each load. Lines of native/cheeky/source/src, this start's only
 crash    flew, the restart came back awake, no hole in the log in both missions, no fault, clean exit
 build    PASS: lines only our build writes (FEATURE_VRAM, FEATURE_LEDGER: dcs_feature_ledger.inc). FAIL: DLSS was made and none of them is there: the released files flew. OPEN: no log, or no DLSS made
 works    each mission: two views (stereo) with a first image (FEATURE_VRAM first-evaluation, hooks.cpp) and the sharp area set to their eye (VR gaze mapping established, gaze_foveation.cpp). FAIL: an image refused by NVIDIA's
          runtime, or "private D3D11 feature not created" (d3d11_backend.cpp, d3d11_peripheral_dlaa.cpp). OPEN: one of the lines is missing, or DLSS 5 ran. No line says which DLSS drew an image, only when Cheeky's own could not be made
 back     every view that drew in mission 1 is given back (FEATURE_IDLE released, dcs_feature_ledger.inc) before mission 2 ends. FAIL: mission 2 drew for 20 s and more and a view of mission 1 was not. OPEN: no second mission.
          The line stands for all a view holds; that the focus DLSS is among it is c732f972's, and the pre-flight looks for it in the package
 The engine's "vram: DCS uses" is told, not judged: from the first mission to the second DCS's total moved by -4,000 to +4,400 MB in 72 stored starts, in half
          of them by more than 2,600; what is looked for is 180 to 500 MB (90 to 250 a view, estimated)"""
import argparse
import collections
import datetime as dt
import glob
import json
import os
import re
import sys
from pathlib import Path

H = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [H, os.path.join(H, 'ihadss')]
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
import readout_close080 as c8  # noqa: E402
import readout_close082 as c2  # noqa: E402
import readout_fgfence2 as ff  # noqa: E402
import readout_rcsmoke as rc  # noqa: E402
import readout_soak080 as so  # noqa: E402

S = dt.timedelta(seconds=1)
TURN = {'fg2x': 'turn 2x', 'native4': 'turn native'}
BUSY = re.compile(rb'ms=([\d.]+) tid=\d+ phase=\w op=synthesis_busy result=([12]) dur_us=\d+ a=\d+ b=(\d+) ')
BEHIND = re.compile(rb'ms=([\d.]+) tid=\d+ phase=\w op=synthesis_busy result=4 dur_us=\d+ a=(\d+) b=(\d+) ')
EYE = re.compile(rb'ms=([\d.]+) tid=\d+ phase=\w op=cockpit_mask result=21 dur_us=\d+ a=\d+ b=(\d+) c=(\d+)')
CHECK = {0: 'history', 5: 'history', 1: 'current destination', 2: 'synthetic destination', 3: 'second synthetic destination', 4: 'every work slot'}


def judge_refused(w, checks, gpu, behind=(0, 0)):
    """w: readout_fgfence2.window; checks: {name: pairs refused or kept}; gpu: [is the card the limit] of the perf lines; behind: (reads queued behind an unfinished one, all reads in place)"""
    if not w or 'refused' not in w:
        return 'OPEN', 'no frame generation data'
    n = w['real'] * w['sec']
    own = 100 * checks.get('history', 0) / max(1, n)
    rest = w['refused'] - own
    g = sum(gpu) / len(gpu) if gpu else 0
    say = 'refused %.1f and kept by a wait %.1f per 100 real frames%s; %.1f real frames a second, repeats %.1f, late %.2f %%, the card the limit in %.0f %% of the time, %.0f s' % (
        w['refused'] - w['kept'], w['kept'], ' (%s)' % ', '.join('%s %d' % x for x in sorted(checks.items())) if checks else '', w['real'], w['repeats'], w['late'], 100 * g, w['sec'])
    say += '; reads queued behind an unfinished one %d of %d' % tuple(behind)
    off = [t for t, bad in (('x%g' % w['mult'], w['mult'] != 2), ('%.0f s only' % w['sec'], w['sec'] < 25), ('real frames', not 35 <= w['real'] <= 48), ('the card is not the limit', g < .6)) if bad]
    if own > 1:
        return 'FAIL', say
    if off:
        return 'OPEN', 'not the load at which beta 3 refuses (%s); %s' % (', '.join(off), say)
    if rest > 1:
        return 'OPEN', 'refused, but not by the history: another cause; ' + say
    return ('PASS', say) if behind[0] else ('OPEN', 'no read met an unfinished one: the case did not arise; ' + say)


def refused(arm, tl, w):
    p, t0 = c2.flight(arm)
    if not p or not w:
        return 'OPEN', 'no frame generation log' if w else 'the start did not get there'
    a, z = ((x - t0).total_seconds() for x in w)
    n, behind = collections.Counter(), [0, 0]
    for raw in open(p, 'rb'):
        m = BEHIND.search(raw)
        if m and a <= float(m[1]) / 1000 <= z:
            behind = [behind[0] + int(m[2]), behind[1] + int(m[3])]
        m = BUSY.search(raw)
        if m and a <= float(m[1]) / 1000 <= z:
            n[CHECK.get(int(m[3]) & 255, 'check %d' % (int(m[3]) & 255))] += 1
    return judge_refused(ff.window(ff.load(p), a, z), dict(n), ['verdict=GPU' in l for l in so.within(tl, w) if 'perf: fps=' in l], behind)


def judge_far(rows, w):
    """rows: [(time, copies, views refused)], the engine's running counts"""
    x = [r for r in rows if w[0] <= r[0] <= w[1]]
    if len(x) < 2 or x[-1][1] - x[0][1] < 1000:
        return 'OPEN', '%d of the engine\'s lines in the turn, want 2 with 1000 copies between them' % len(x)
    c, b = x[-1][1] - x[0][1], x[-1][2] - x[0][2]
    p = 100 * b / (c + b)
    return ('PASS' if p <= .5 else 'FAIL' if p >= 2 else 'OPEN'), '%d of %d focus views refused (%.1f %%) in %.0f s of a turning head' % (b, c + b, p, (x[-1][0] - x[0][0]).total_seconds())


def fardepth(arm, tl, w):
    if not w:
        return 'OPEN', 'the start did not get there'
    copies, rows = 0, []
    for t, l in tl:
        m = re.search(r'far depth: frames .*? copies (\d+) \(', l)
        copies = int(m[1]) if m else copies
        m = re.search(r'far depth: skipped: .*?FOV mismatch (\d+)', l)
        if m:
            rows.append((t, copies, int(m[1])))
    v, say = judge_far(rows, w)
    yaw = [float(x[1]) for x in head(arm)]
    if v != 'OPEN' and (not yaw or max(yaw) - min(yaw) < 40):
        return 'OPEN', 'the head did not turn (%s); %s' % ('no trace' if not yaw else '%.0f deg' % (max(yaw) - min(yaw)), say)
    return v, say


def head(arm):
    out = []
    try:
        for l in open(os.path.join(arm, 'tap', 'simhead_trace.csv'), encoding='utf-8', errors='replace'):
            f = l.strip().split(',')   # qpc, xr_time, call, base_space, program_s, yaw_deg, pitch_deg, tracked
            try:
                out.append((float(f[4]), float(f[5])))
            except (ValueError, IndexError):
                pass
    except OSError:
        pass
    return out



def mode(arm, w):
    p, t0 = c2.flight(arm)
    x = ff.window(ff.load(p), *((t - t0).total_seconds() for t in w)) if p and w else None
    if not x or 'mult' not in x:
        return 'OPEN', 'no frame generation data'
    say = 'x%g, %.1f real frames a second, %.0f generated per 100, refused %.1f' % (x['mult'], x['real'], x['generated'], x['refused'])
    return ('FAIL' if x['mult'] != 2 or not x['generated'] else 'PASS'), say


# --- native4
def judge_eye(rec, wide):
    """rec: [(eye, right end of the region)]; wide: width of the wide images"""
    if not wide:
        return 'OPEN', 'the width of the wide images is not known (no picture)'
    n = collections.Counter((e, 'focus' if x > wide else 'wide') for e, x in rec)
    say = ', '.join('eye %d in a %s image %d' % (*k, v) for k, v in sorted(n.items())) or 'no record'
    if n[1, 'focus']:
        return 'PASS', 'the right focus image reads the right eye; ' + say
    return 'OPEN', 'no record of a focus image with the right eye (no proof of the fault: they are rare); ' + say


def eye(arm, w, wide):
    p, t0 = c2.flight(arm)
    if not p or not w:
        return 'OPEN', 'no frame generation log'
    rec = [(int(m[2]) & 255, (int(m[3]) & 0xffff) + (int(m[3]) >> 32 & 0xffff)) for raw in open(p, 'rb') for m in [EYE.search(raw)] if m]
    return judge_eye(rec, wide)


def shift(a, s, far):
    import numpy as np
    f = np.fft.irfft2(np.conj(np.fft.rfft2(a.astype(np.float32))) * np.fft.rfft2(s.astype(np.float32)), s=a.shape)
    k = np.r_[0:far + 1, -far:0]
    c = f[np.ix_(k, k)]
    i, j = np.unravel_index(int(c.argmax()), c.shape)
    return int(k[i]), int(k[j])


def move(m, dy, dx):
    import numpy as np
    o, (h, w) = np.zeros_like(m), m.shape
    o[max(0, dy):h + min(0, dy), max(0, dx):w + min(0, dx)] = m[max(0, -dy):h + min(0, -dy), max(0, -dx):w + min(0, -dx)]
    return o


def on(m, v, ref):
    """Mask m of view v as view ref shows the same directions. A focus image's field of view follows the gaze, so in a
    head turn symbols that stand still before the eye are tens of pixels apart from one real image to the next."""
    import numpy as np
    if not v.get('fov') or not ref.get('fov') or list(v['fov']) == list(ref['fov']):
        return m
    (vx, vy), (rx, ry) = ((x.get('cropOffset') or (0, 0)) for x in (v, ref))
    k, q = v.get('scale') or 1, ref.get('scale') or 1
    w, h = v['rect'][2:4]
    l, r, u, d = np.tan(v['fov'])
    L, R, U, D = np.tan(ref['fov'])
    x = L + (rx + q * (np.arange(m.shape[1]) + .5)) / ref['rect'][2] * (R - L)
    y = U - (ry + q * (np.arange(m.shape[0]) + .5)) / ref['rect'][3] * (U - D)
    i = np.floor(((u - y) / (u - d) * h - vy) / k).astype(int)
    j = np.floor(((x - l) / (r - l) * w - vx) / k).astype(int)
    o = np.zeros_like(m)
    a, b = (i >= 0) & (i < m.shape[0]), (j >= 0) & (j < m.shape[1])
    o[np.ix_(a, b)] = m[np.ix_(i[a], j[b])]
    return o


def score(a, s, b):
    """Masks of the symbols: the real image before, this one, the real one behind. (symbols, found, stray), None with too few."""
    from scipy import ndimage as nd
    near = max(1, round(a.shape[1] / 700))
    wide = lambda m, n: nd.binary_dilation(m, iterations=n)  # noqa: E731
    fix = a & wide(b, near)
    n = int(fix.sum())
    if n < 200:
        return None
    s = move(s, *(-x for x in shift(fix, s, a.shape[1] // 12)))
    return n, float((fix & wide(s, near)).sum() / n), float((s & ~wide(a | b, 2 * near)).sum() / n)


def judge_symbols(gen, real):
    import statistics as st
    f = lambda r: 'found %.2f, stray %.2f in %d images' % (st.median(x[1] for x in r), st.median(x[2] for x in r), len(r)) if r else 'none'  # noqa: E731
    say = 'generated: %s; real: %s' % (f(gen), f(real))
    if len(gen) < 6 or len(real) < 4:
        return 'OPEN', 'too few images with symbols; ' + say
    if st.median(x[1] for x in real) < .95:
        return 'OPEN', 'the real images do not agree among themselves; ' + say
    a, b = (st.median(x[i] for x in gen) for i in (1, 2))
    return ('PASS' if a >= .9 and b <= .1 else 'FAIL' if a < .8 or b > .2 else 'OPEN'), say


def kinds(arm):
    p, _ = c2.flight(arm)
    return {int(m[1]): int(m[2]) for raw in open(p, 'rb') if b'op=presenter_submission' in raw for m in [re.search(rb' b=(\d+) c=(\d+)', raw)] if m} if p else {}


def views(sub):
    """The projection views of one image, in order of the layers."""
    return [v for l in sub['layers'] if l.get('views') for v in l['views']]


def burst(arm, tag, K, pick, riglib, green):
    """Masks of one view through a burst: scores of its generated and of its real images, three images for the eye."""
    d = c2.folder(arm, tag)
    if not d:
        return [], [], None, None
    cap = riglib.load_capture(Path(d))
    subs = [s for s in cap['subs'] if K.get(s['displayTime']) in (1, 2)]
    kd = [K[s['displayTime']] for s in subs]
    at = lambda i: riglib.view_pixels(cap, pick(views(subs[i])))  # noqa: E731
    m = {}

    def g(i):
        if i not in m:
            m[i] = green(at(i))
        return m[i]
    to = lambda i, j: on(g(i), pick(views(subs[i])), pick(views(subs[j])))  # noqa: E731
    gen, real, show = [], [], None
    for i in range(2, len(subs) - 2):
        if kd[i - 1:i + 2] == [1, 2, 1] and g(i - 1).shape == g(i).shape == g(i + 1).shape:
            x = score(to(i - 1, i), g(i), to(i + 1, i))
            if x:
                gen.append(x)
                show = show or (i - 1, i, i + 1)
        elif kd[i] == kd[i - 2] == kd[i + 2] == 1 and g(i - 2).shape == g(i).shape == g(i + 2).shape:
            x = score(to(i - 2, i), g(i), to(i + 2, i))
            if x:
                real.append(x)
    return gen, real, show, (cap, subs)


def pictures(arm, out):
    """(symbols row, width of the wide images, [notes])"""
    import numpy as np
    from read_ihadss import green, riglib
    K, gen, real, wide, four, note = kinds(arm), [], [], 0, 0, []
    for tag in ('native_fast', 'native_slow'):
        g, r, show, c = burst(arm, tag, K, lambda v: v[3], riglib, green) if c2.folder(arm, tag) else ([], [], None, None)
        gen, real = gen + g, real + r
        if c:
            cap, subs = c
            four = max(four, len(views(subs[0])) if subs else 0)
            wide = max([wide] + [int((v.get('rect') or [0, 0, 0])[2]) for s in subs[:1] for v in views(s)[:2]])
            if show and out:
                import readout_beta3 as b3
                f = lambda i, k: riglib.view_pixels(cap, views(subs[i])[k])[..., :3].astype(np.float32) / 255  # noqa: E731
                b3.png(os.path.join(out, 'native4-focus-%s.png' % tag.split('_')[1]), [[f(i, k) ** 2.2 for i in show] for k in (2, 3)])
    if four != 4:
        return ('OPEN', 'the headset was handed %d views, want Pimax\'s 4' % four), 0, note
    return judge_symbols(gen, real), wide, note


# --- native4: George's menu (told, no verdict)
CREW = re.compile(r'after the tone map: frames taken by view: left eye (\d+), right eye (\d+), left eye\'s focus (\d+), right eye\'s focus (\d+); runs taken (\d+), seen but not taken (\d+)')


def tell_menu(keys, before, after, spans, shown):
    """keys: presses in the rig's log; before, after: the engine's counts at the press and at the end (None: no line); spans: {burst: (least, most) deg of the focus area's middle}; shown: pictures"""
    say = 'the rig pressed LCtrl+V with its scan code %d time(s); ' % keys if keys else 'no press with a scan code in the rig\'s log (round 1714: scan code 0, which DCS does not take); '
    if not after:
        say += 'no line of the engine about crew menus: DCS drew none, the menu was not open'
    else:
        n = [a - b for a, b in zip(after, before or (0,) * 6)]
        say += 'after the press the engine took crew menus or helmet symbols in %d frames of the left eye, %d of the right, %d and %d of their focus views; %d seen but not taken: %s' % (
            *n[:4], n[5], 'the menu was open' if n[0] or n[2] else 'none in the left eye: look at the picture')
    for k, (a, b) in spans.items():
        say += '; %s: the middle of the focus area from %.1f to %.1f deg%s' % (k, a, b, '' if b - a >= 3 else ' (it stood still)')
    return 'TOLD', say + ('; pictures (left over right focus, real / generated / real; a second, smaller menu is the fault): ' + ', '.join(shown) if shown else '; no picture')


def menu(arm, run, tl, out):
    import numpy as np
    from read_ihadss import riglib
    import readout_beta3 as b3
    t0 = next((t for t, l in rb.marks(arm) if l == 'george menu'), None)
    if not t0:
        return 'TOLD', 'the start did not get to the menu'
    rows = [(t, tuple(map(int, m.groups()))) for t, l in tl for m in [CREW.search(l)] if m]
    keys = sum('recenter VR: key LCtrl+V sent' in l for l in rb.lines(os.path.join(run, 'rig', 'steps.log')))
    K, spans, shown = kinds(arm), {}, []
    for tag, name in (('native_george', 'head still'), ('native_georgeturn', 'head turning')):
        d = c2.folder(arm, tag)
        if not d:
            continue
        cap = riglib.load_capture(Path(d))
        subs = [s for s in cap['subs'] if len(views(s)) == 4]
        mid = [sum(views(s)[2]['fov'][:2]) * 90 / np.pi for s in subs]
        if mid:
            spans[name] = min(mid), max(mid)
        kd = [K.get(s['displayTime']) for s in subs]
        i = next((i for i in range(1, len(subs) - 1) if kd[i - 1:i + 2] == [1, 2, 1]), None)
        if i and out:
            shown.append('native4-%s.png' % tag.split('_')[1])
            b3.png(os.path.join(out, shown[-1]), [[(riglib.view_pixels(cap, views(subs[j])[k])[..., :3].astype(np.float32) / 255) ** 2.2 for j in (i - 1, i, i + 1)] for k in (2, 3)])
    return tell_menu(keys, next((x for t, x in reversed(rows) if t <= t0), None), next((x for t, x in reversed(rows) if t > t0), None), spans, shown)


# --- fsr
OURS = re.compile(r'FEATURE_(?:VRAM|LEDGER) ')
FIRST = re.compile(r'FEATURE_VRAM first-evaluation handle=(\w+) result=0x(\w+) .*?delta_mb=([+-][\d.]+)')
GONE = re.compile(r'FEATURE_(?:IDLE released private resources|RELEASE) .*?handle=(\w+).*?(?:idle_s=([\d.]+).*?)?delta_mb=([+-][\d.]+)')
KEPT = re.compile(r'FEATURE_IDLE kept handle=(\w+)')
MAPPED = re.compile(r'VR gaze mapping established view=(\d+) eye=(\d+)')
REFUSED = re.compile(r'private D3D11 feature not created')


def judge_build(ck):
    """ck: [(time, line)] of Cheeky in this start"""
    own, made = sum(bool(OURS.search(l)) for _, l in ck), len({m[1] for _, l in ck for m in [re.search(r'FEATURE_CREATE end .*?handle=(\w+)', l)] if m})
    v = next((m[1] for _, l in ck for m in [re.search(r'Cheeky (\S+) Standalone initializing', l)] if m), '?')
    if own:
        return 'PASS', 'our build (it says %s): %d lines the released files do not write' % (v, own)
    if made:
        return 'FAIL', "Cheeky's released files flew (%s): DLSS was made for %d views and not one line of our build" % (v, made)
    return 'OPEN', 'Cheeky ran, but DCS made no DLSS' if ck else 'no log of Cheeky from this start'


def drew(ck, a, z):
    """{handle: (time of its first image, result, MB around it)} between a and z"""
    return {m[1]: (t, m[2], float(m[3])) for t, l in ck if a <= t < z for m in [FIRST.search(l)] if m}


def judge_works(ck, cut, end, ini):
    """cut: the restart; ini: Cheeky's settings as flown"""
    if not ck or not cut:
        return 'OPEN', 'no log of Cheeky from this start' if cut else 'the start did not get to the restart'
    bad, none, say = [l.strip()[:200] for _, l in ck if REFUSED.search(l)][:2], [], []
    eyes = {}
    for t, l in ck:
        m = MAPPED.search(l)
        if m:
            eyes.setdefault(int(m[1]), (t, int(m[2])))
    for n, a, z in ((1, ck[0][0], cut), (2, cut, end)):
        x = drew(ck, a, z)
        bad += ['mission %d: view %s refused, 0x%s' % (n, h, r) for h, (_, r, _) in x.items() if r.upper().startswith('BAD')]
        e = [eyes.get(int(h, 16)) for h in x]
        if len(x) != 2:
            none.append('mission %d: %d view(s) drew, want 2' % (n, len(x)))
        elif None in e or {i for _, i in e} != {0, 1}:
            none.append('mission %d: the sharp area was set to the eye of %d of 2 views' % (n, len({i for _, i in filter(None, e)})))
        else:
            say.append('mission %d: 2 views, the sharp area on both eyes %.1f s after the first image' % (n, max(0, (max(t for t, _ in e) - min(t for t, _, _ in x.values())).total_seconds())))
    if any('DLSS-NR feature 18 created' in l for _, l in ck):
        none.append('DLSS 5 ran: not Foveated Super Resolution alone')
    got = {k: (re.findall(r'(?m)^\s*%s=(\S*)' % k, ini) or ['?'])[-1] for k in ('Enabled', 'NrEnabled', 'D3D11D3D12Transport', 'PeripheralDlaa')}
    if list(got.values()) != ['1', '0', '0', '1']:
        none.append('flown with ' + ', '.join('%s=%s' % x for x in got.items()))
    return ('FAIL' if bad else 'OPEN' if none else 'PASS'), '; '.join(bad + none + say + ([] if bad else ['no private DLSS that could not be made']))


def judge_back(ck, cut, end):
    if not ck or not cut:
        return 'OPEN', 'no log of Cheeky from this start' if cut else 'the start did not get to the restart'
    one, two = drew(ck, ck[0][0], cut), drew(ck, cut, end)
    if not one or not two:
        return 'OPEN', 'no first image in mission %s: nothing to judge' % (' and '.join(n for n, x in (('1', one), ('2', two)) if not x))
    new = min(t for t, _, _ in two.values())
    gone, kept = {}, sum(bool(KEPT.search(l)) for t, l in ck if t < end)
    for t, l in ck:
        m = GONE.search(l)
        if m and m[1] in one and one[m[1]][0] <= t < end:
            gone[m[1]] = (t, m[2], float(m[3]))   # the last one: a view that draws again makes its own anew
    left = [h for h in one if h not in gone]
    say = '; '.join('view %s %.1f s after the restart, %.1f s %s the first image of mission 2%s' % (
        h[-6:], (t - cut).total_seconds(), abs((new - t).total_seconds()), 'before' if t <= new else 'BEHIND', ', idle for %s s' % i if i else ', released by DCS itself') for h, (t, i, _) in gone.items()) or 'none given back'
    say += '; put off %d times' % kept if kept else ''
    if not left:
        return 'PASS', '%d of %d views of mission 1 given back: %s' % (len(one), len(one), say)
    sec = (end - new).total_seconds()
    if sec < 20:
        return 'OPEN', '%d of %d views of mission 1 not given back, but mission 2 drew for %.0f s only; %s' % (len(left), len(one), sec, say)
    return 'FAIL', '%d of %d views of mission 1 kept what they hold through %.0f s of mission 2 (%s); %s' % (len(left), len(one), sec, ', '.join(h[-6:] for h in left), say)


def memory(ck, tl, W, cut, end):
    """The figures beside the verdict."""
    out, v = [], {k: [int(m[1]) for l in so.within(tl, W.get(k)) for m in [re.search(r'vram: DCS uses (\d+) of', l)] if m] for k in ('mission 1', 'mission 2')}
    if all(v.values()):
        a, b = (sorted(x)[len(x) // 2] for x in v.values())
        out.append('video memory of all of DCS: %d MB in mission 1, %d MB in mission 2 (%+d). Told only: in 72 stored starts it moved by -4,000 to +4,400 by itself' % (a, b, b - a))
    else:
        out.append('no "vram: DCS uses" line of the engine in ' + ' and '.join(k for k, x in v.items() if not x))
    if ck and cut:
        s = [sum(x[2] for x in drew(ck, *w).values()) for w in ((ck[0][0], cut), (cut, end))]
        out.append("Cheeky's own count, DCS's total around each step: first images %+.0f MB in mission 1, %+.0f MB in mission 2; giving back %+.0f MB (the runtime frees later, and DCS loads meanwhile: no measure)" % (
            *s, sum(float(m[3]) for t, l in ck if cut <= t < end for m in [GONE.search(l)] if m)))
    return out


def read_fsr(arm, run, tl, dl):
    mk = rb.marks(arm)
    W = {l: (t, mk[i + 1][0]) for i, (t, l) in enumerate(mk[:-1])}
    cut = next((t for t, l in mk if re.search(r'^restart$|^orbit seq \d+ restart ', l)), None)
    end = next((t for t, l in mk if l == 'end'), mk[-1][0] if mk else None)
    ck = [x for x in rb2.cheeky_cut(arm)[0] if x[0] < end] if mk else []

    def crash():
        v, w = c8.crash(arm, run, tl, dl, {}, 'fsr')
        h = ['%s: %s' % (k, x) for k in ('mission 1', 'mission 2') if k in W for x in [rc.hole([t for t, l in tl if 'perf: fps=' in l], *W[k])] if x]
        legs = rb.run_json(arm).get('legs') or []
        good = [x for x in legs if x.get('fly') and x.get('awake')]
        if h:
            return 'FAIL', '; '.join(h + [w])
        if v == 'PASS' and len(good) != 1:
            return ('FAIL' if legs else 'OPEN'), '%d restart(s) that came back awake, want 1; %s' % (len(good), w)
        return v, w.replace('into the AH-64D', 'back into the mission') + ('; restart %s s' % good[0].get('gapSec') if good else '')
    ini = '\n'.join(rb.lines_bom(os.path.join(arm, 'cheeky-ini-flown.ini')))
    R = dict(crash=c2.attempt(crash), build=c2.attempt(judge_build, ck), works=c2.attempt(judge_works, ck, cut, end, ini), back=c2.attempt(judge_back, ck, cut, end))
    note = c2.attempt(memory, ck, tl, W, cut, end)
    fps = {k: [float(m[1]) for l in so.within(tl, W.get(k)) for m in [rc.PERF_RX.search(l)] if m] for k in ('mission 1', 'mission 2')}
    return R, list(note) + ['frames a second: ' + ', '.join('%s %s' % (k, '%.0f' % sorted(x)[len(x) // 2] if x else '?') for k, x in fps.items())]


def read(arm, run, kind, out, label=''):
    tl, dl = rb.timed(arm, rb.lines(rb.qvlog(arm))), rb.lines(os.path.join(arm, 'dcs.log'))
    if kind == 'fsr':
        return read_fsr(arm, run, tl, dl)
    mk = rb.marks(arm)
    at = next((i for i, (_, l) in enumerate(mk[:-1]) if l == (label or TURN[kind])), None)
    w = None if at is None else (mk[at][0] + 3 * S, mk[at + 1][0])
    R = dict(crash=c2.attempt(c8.crash, arm, run, tl, dl, {}, 'ah64'), mode=c2.attempt(mode, arm, w))
    note = []
    if kind == 'fg2x':
        R.update(refused=c2.attempt(refused, arm, tl, w), fardepth=c2.attempt(fardepth, arm, tl, w))
    else:
        x = c2.attempt(pictures, arm, out)
        if len(x) == 2:
            x = (x, 0, [])
        R['symbols'], e = x[0], c2.attempt(eye, arm, w, x[1])
        if e[0] == 'PASS':
            R['eye'] = e
        else:
            note.append('eye: ' + e[1])
        note += x[2]
        R['menu'] = tuple(c2.attempt(menu, arm, run, tl, out))
        if R['menu'][0] != 'TOLD':   # told only: a reader's fault here must not touch the verdict
            R['menu'] = 'TOLD', R['menu'][1]
    return R, note


def selftest():
    import numpy as np
    W = dict(refused=.2, kept=.1, real=43., sec=60., mult=2, repeats=50., late=1.)
    j = lambda c=None, g=(1,) * 9 + (0,), b=(9, 99), **k: judge_refused(dict(W, **k), c or {}, list(g), b)[0]  # noqa: E731
    assert [j(), j({'history': 700}, refused=27.), j({'every work slot': 700}, refused=27.), j(g=(1, 0, 0)), j(mult=3), j(real=30.), judge_refused(None, {}, [])[0]] == ['PASS', 'FAIL', 'OPEN', 'OPEN', 'OPEN', 'OPEN', 'OPEN']
    assert j(b=(0, 99)) == 'OPEN' and j({'history': 700}, refused=27., b=(0, 0)) == 'FAIL'
    m = BEHIND.search(b'ms=1.5 tid=3 phase=i op=synthesis_busy result=4 dur_us=0 a=7 b=80 c=1000 ')
    assert (m[2], m[3]) == (b'7', b'80')
    assert j({'history': 700}, refused=27., g=(0, 0)) == 'FAIL'   # a refusal is one at any load
    T = dt.datetime(2026, 12, 26, 1)
    w = (T, T + 65 * S)
    r = lambda b: [(T + 20 * S, 5000, 10), (T + 50.4 * S, 7500, 10 + b)]  # noqa: E731
    assert [judge_far(r(b), w)[0] for b in (0, 12, 30, 250)] == ['PASS', 'PASS', 'OPEN', 'FAIL'] and judge_far(r(0)[:1], w)[0] == 'OPEN'
    assert judge_eye([(1, 900)] * 30 + [(1, 3000)], 1076)[0] == 'PASS' and judge_eye([(1, 900)] * 30 + [(0, 3000)] * 4, 1076)[0] == 'OPEN' and judge_eye([(1, 900)] * 5, 1076)[0] == 'OPEN' and judge_eye([(1, 3000)], 0)[0] == 'OPEN'
    m = np.zeros((600, 700), bool)
    m[100:104, 200:500] = m[300:420, 340:344] = m[500:504, 100:300] = True
    ok, two, gone = score(m, move(m, 3, 25), m), score(m, move(m, 20, 25) | m, m), score(m, move(m, 0, 60)[::-1], m)
    assert ok[1] > .99 and ok[2] < .01 and two[2] > .5 and score(m[:50], m[:50], m[:50]) is None and gone[2] > .3
    assert [judge_symbols([x] * 9, [ok] * 9)[0] for x in (ok, two)] == ['PASS', 'FAIL'] and judge_symbols([ok] * 9, [(300, .7, .3)] * 9)[0] == 'OPEN' and judge_symbols([ok], [ok] * 9)[0] == 'OPEN'
    V = lambda l, r: dict(fov=[l, r, .72, -.72], rect=[0, 0, 1400, 1200], cropOffset=[0, 0], scale=2)  # noqa: E731
    p, q = V(-.56, .9), V(-.5, .97)   # the gaze moved between two real images: apart in pixels, one place by direction
    n = on(m, p, q)
    assert on(m, p, V(-.56, .9)) is m and score(m, m, on(n, q, p))[1] > .97 and score(n, n, on(m, p, q))[1] > .97 and (score(m, m, n) or (0,))[0] < .95 * score(m, m, on(n, q, p))[0]
    m = CREW.search('x; helmet symbols and crew menus after the tone map: frames taken by view: left eye 900, right eye 901, left eye\'s focus 800, right eye\'s focus 801; runs taken 3402, seen but not taken 5 (no place')
    a = tuple(map(int, m.groups()))
    assert a == (900, 901, 800, 801, 3402, 5) and 'the menu was open' in tell_menu(1, None, a, {'head still': (0, 0)}, ['x.png'])[1] and 'was not open' in tell_menu(0, None, None, {}, [])[1]
    assert c2.worst({'a': ('PASS', ''), 'menu': tell_menu(1, a, a, {}, [])}) == 'PASS' and 'none in the left eye' in tell_menu(1, a, a, {}, [])[1]
    # fsr: the lines as native/cheeky writes them; DCS makes a set at the load that never draws, then the one that does
    A, B, C, D, X = '00000280518960C0', '00000280518948A0', '000002814F463D70', '000002814F464980', '00000265FF32B5E0'
    at = lambda s, l: (T + s * S, '01:00:00.000 [T1] ' + l)  # noqa: E731
    made = lambda s, h: [at(s, 'FEATURE_VRAM create route=D3D11-core feature=1 handle=%s result=0x00000001 input=3148x3108 output=5424x5356 elapsed_ms=9 vram_before_mb=1.0 vram_after_mb=2.0 delta_mb=+1.0 budget_mb=9.0 live_game_features=2' % h),  # noqa: E731
                         at(s, 'FEATURE_CREATE end route=D3D11-core feature=1(SR) count=2 result=0x00000001 handle=%s elapsed_ms=9' % h)]
    first = lambda s, h, r='00000001': at(s, 'FEATURE_VRAM first-evaluation handle=%s result=0x%s vram_before_mb=9.0 vram_after_mb=99.0 delta_mb=+90.0 (whichever path evaluated it: the game\'s own feature or the transport)' % (h, r))  # noqa: E731
    eye = lambda s, h, e: at(s, 'VR gaze mapping established view=%d eye=%d route=pixel-marker' % (int(h, 16), e))  # noqa: E731
    gone = lambda s, h: at(s, 'FEATURE_IDLE released private resources handle=%s idle_s=9.0 evaluations=4112 vram_before_mb=99.0 vram_after_mb=9.0 delta_mb=-90.0 (the game\'s handle stays valid)' % h)  # noqa: E731
    one = [at(0, 'Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit')] + made(5, X) + made(9, A) + made(9, B) + [first(10, A), first(10, B), eye(10, A, 0), eye(10, B, 1)]
    two, back = made(109, C) + made(109, D) + [first(112, C), first(112, D), eye(112, C, 0), eye(112, D, 1)], [gone(111, A), gone(111, B)]
    cut, end, ini = T + 100 * S, T + 180 * S, 'Enabled=1\nD3D11D3D12Transport=0\nPeripheralDlaa=1\nNrEnabled=0\n'
    j = lambda ck, end=end: judge_back(sorted(ck, key=lambda x: x[0]), cut, end)[0]  # noqa: E731
    late = [gone(181, A), gone(181, B)]   # DCS makes a set at its exit: too late
    assert [j(one + two + x) for x in (back, back[:1], [], late, back[:1] + [at(111, 'FEATURE_IDLE kept handle=%s: its private DX12 work is still running; retried' % B), gone(140, B)])] == ['PASS', 'FAIL', 'FAIL', 'FAIL', 'PASS']
    assert j(one + two + [at(111, 'FEATURE_RELEASE route=D3D11-core handle=%s feature=1 age_s=9.0 vram_before_mb=9.0 vram_after_mb=1.0 delta_mb=-8.0 live_game_features=1' % h) for h in (A, B)]) == 'PASS'
    assert [j(one + back), j(one + two, T + 125 * S), j(two), j([]), judge_back(one, None, end)[0]] == ['OPEN'] * 5
    k = lambda ck, ini=ini: judge_works(sorted(ck, key=lambda x: x[0]), cut, end, ini)[0]  # noqa: E731
    assert [k(one + two), k(one + two[:-1]), k(one + two[:-3]), k(one), k([]), k(one + two, ini.replace('NrEnabled=0', 'NrEnabled=1')), k(one + two, '')] == ['PASS'] + ['OPEN'] * 6
    assert k(one + two + [at(50, 'Foveated SR: private D3D11 feature not created view=%s input=9x9 output=9x9 result=0xBAD00005; tried again after a wait' % A)]) == 'FAIL' and k(one[:-4] + [first(10, A, 'BAD00005'), first(10, B)] + two) == 'FAIL'
    assert [judge_build(x)[0] for x in (one, [x for x in one if not OURS.search(x[1])], one[:1], [])] == ['PASS', 'FAIL', 'OPEN', 'OPEN']
    n = memory(sorted(one + back + two, key=lambda x: x[0]), [(T + 60 * S, 'vram: DCS uses 18433 of 30000 MB'), (T + 150 * S, 'vram: DCS uses 14811 of 30000 MB')], {'mission 1': (T + 50 * S, cut), 'mission 2': (T + 140 * S, end)}, cut, end)
    assert '(-3622)' in n[0] and '+180 MB in mission 1, +180 MB in mission 2; giving back -180' in n[1] and 'no "vram' in memory([], [], {}, None, None)[0]
    print('selftest ok')
    return 0


def main():
    p = argparse.ArgumentParser()
    for a in ('--run', '--arm', '--item', '--kind', '--arm-log', '--window', '--out'):
        p.add_argument(a, default='')
    for a in ('--early', '--selftest'):
        p.add_argument(a, action='store_true')
    a, _ = p.parse_known_args()
    if a.selftest:
        return selftest()
    if a.early:
        import early
        n, L = len(rb.lines(rb.qvlog(a.arm))), [x for x, t in rb.flight_logs(a.arm) if t]
        if a.item == 'fsr':
            ck = rb2.cheeky_cut(a.arm)[0]
            v, k = judge_build(ck), len({m[1] for _, l in ck for m in [FIRST.search(l)] if m})
            return early.finish(([] if n > 50 else ['our engine module wrote %d lines: it does not fly' % n]) + ([v[1]] if v[0] != 'PASS' else [] if k else ['DLSS evaluates nothing: Foveated Super Resolution does not run']), ['engine log %d lines, %s, %d view(s) drew' % (n, v[1], k)])
        made = sum(b'op=presenter_submission' in l and b' c=2' in l for l in open(L[-1], 'rb')) if L else 0
        return early.finish(([] if n > 50 else ['our engine module wrote %d lines: it does not fly' % n]) + ([] if made else ['no generated image: nothing here could be judged']), ['engine log %d lines, %d generated images' % (n, made)])
    D = [a.arm_log] if a.arm_log else sorted(glob.glob(os.path.join(glob.escape(a.run), 'rig', a.kind + '_*')))
    D = [d for d in D if os.path.isdir(d)]
    R, note = read(D[-1], a.run or os.path.dirname(os.path.dirname(D[-1])), a.kind, a.run or a.out, a.window) if D else ({'crash': ('OPEN', 'no start')}, [])
    v = c2.worst(R)
    word = v + ': ' + ', '.join('%s %s' % (k, x[0]) for k, x in R.items() if x[0] != 'PASS' or v == 'PASS')
    o = ['# %s, %s: %s' % ('F-4E' if a.kind == 'fsr' else 'AH-64D', a.kind, v), '', '| row | result | what the logs say |', '|---|---|---|'] + ['| %s | %s | %s |' % (k, s, t.replace('|', '/').replace('\n', ' ')) for k, (s, t) in R.items()] + [''] + ['- ' + n for n in note]
    if a.run:
        json.dump(dict(verdict=word, rows=R, notes=note), open(os.path.join(a.run, 'readout-%s.json' % a.kind), 'w', encoding='utf-8'), indent=1)
        open(os.path.join(a.run, 'readout-%s.md' % a.kind), 'w', encoding='utf-8').write('\n'.join(o) + '\n')
    print('\n'.join(o))
    return 0


if __name__ == '__main__':
    sys.exit(main())
