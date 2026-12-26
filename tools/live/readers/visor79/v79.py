"""Shared by early_visor79.py and read_visor79.py: SymbologyTrace copies and OpenXR captures (GitHub #79)."""
import json, os, re, glob
import numpy as np

REC = re.compile(r'(f(\d+)_v(\d)_(\S+)\.raw) frame \d+ view \d tag \S+ w (\d+) h (\d+) fmt (\d+) bpp (\d+)')


def sessions(base):
    """[(folder, {frame: {view: {tag: path, w, h}}})], oldest first."""
    out = []
    for c in sorted(glob.glob(os.path.join(base, '**', 'sym_trace', '*', 'captures.txt'), recursive=True), key=os.path.getmtime):
        d, fr = os.path.dirname(c), {}
        for m in REC.finditer(open(c, encoding='utf-8', errors='replace').read()):
            if m[8] == '8' and os.path.exists(os.path.join(d, m[1])):   # RGBA16F
                fr.setdefault(int(m[2]), {}).setdefault(int(m[3]), {})[m[4]] = (os.path.join(d, m[1]), int(m[5]), int(m[6]))
        out.append((d, fr))
    return out


def passed(view):
    """What the overlays left of the scene's light, per texel (nan where the scene is black): 0.37 = the F-4E's tint."""
    if 'hdr_pre' not in view or 'hdr_post' not in view:
        return None
    a, b = (np.fromfile(view[t][0], np.float16).reshape(view[t][2], view[t][1], 4)[..., :3].astype(np.float32).sum(-1) for t in ('hdr_pre', 'hdr_post'))
    with np.errstate(divide='ignore', invalid='ignore'):
        return np.where(a > 1e-3, b / a, np.nan)


def tint(k):
    """median, share of the view darkened by more than 10 %, the darkened part's spread (p95 - p5)."""
    v = k[np.isfinite(k)]
    d = v[v < 0.9]
    return dict(median=round(float(np.median(v)), 4), share=round(float(len(d) / max(len(v), 1)), 4),
                level=round(float(np.median(d)), 4) if len(d) else None, spread=round(float(np.ptp(np.percentile(d, [5, 95]))), 4) if len(d) else None)


def _pixels(folder, v):
    """One view's pixels as HxWx4 floats, or None (no pixels: its part of the window is empty)."""
    f = v.get('file') or next((x.get('file') for x in v.get('files', []) if x.get('file')), None)
    if not f: return None
    n, w, h = os.path.getsize(os.path.join(folder, f)) // 4, v.get('w'), v.get('h')
    if not w or not h or w * h != n: w, h = (v.get('fileW'), v.get('fileH'))
    return np.fromfile(os.path.join(folder, f), np.uint8).reshape(h, w, 4).astype(np.float32) if w and h and w * h == n else None


def _axes(v):
    """((tangent of the view's left edge, tangents a pixel, first pixel of the crop), the same from the top)."""
    a, r, c = [float(np.tan(x)) for x in v['fov']], v['rect'], v.get('cropOffset') or (0, 0)
    return (a[0], (a[1] - a[0]) / r[2], c[0]), (a[2], (a[3] - a[2]) / r[3], c[1])


def _at(p, i, axis):
    """p at the fractional pixels i of one axis, linear, its edge kept."""
    i = np.clip(i, 0, p.shape[axis] - 1)
    k = np.minimum(i.astype(int), max(p.shape[axis] - 2, 0))
    s = [1] * p.ndim
    s[axis] = -1
    f = (i - k).astype(np.float32).reshape(s)
    return np.take(p, k, axis) * (1 - f) + np.take(p, np.minimum(k + 1, p.shape[axis] - 1), axis) * f


def fineness(views):
    """(tangents a pixel across, down) of the finest layer."""
    return [min(abs(_axes(v)[k][1]) for v in views) for k in (0, 1)]


def compose(folder, views, fine=None):
    """views: one eye's view of every projection layer, bottom first, with 'flags' of its layer. Native holds the periphery (L0) and the
    focus (L1, laid over it with its alpha); both have the eye's pose, so tangents place them. The window is L0's, the pixels are as fine as the finest layer's,
    or 'fine': one value for a whole burst, because the focus area's angles, and so its fineness, change from frame to frame."""
    base = _pixels(folder, views[0])
    if base is None or len(views) == 1: return None if base is None else base[..., :3]
    ax = [_axes(v) for v in views]
    fine = fine or fineness(views)
    grid = []                                                     # the tangents of the new pixels, across and down
    for k in (0, 1):
        t0, d, c = ax[0][k]
        n = base.shape[1 - k]
        m = max(1, int(round(n * abs(d) / fine[k])))
        grid.append(t0 + d * (c + (np.arange(m) + .5) * n / m))
    out = None
    for v, a in zip(views, ax):
        p = base if out is None else _pixels(folder, v)
        if p is None: continue
        x, y = ((grid[k] - a[k][0]) / a[k][1] - a[k][2] - .5 for k in (0, 1))
        if out is None:
            out = _at(_at(p[..., :3], x, 1), y, 0)
            continue
        ix, iy = (np.flatnonzero((q > -.5) & (q < n - .5)) for q, n in ((x, p.shape[1]), (y, p.shape[0])))
        if not len(ix) or not len(iy): continue
        q = _at(_at(p, x[ix], 1), y[iy], 0)
        al = q[..., 3:] / 255 if v['flags'] & 2 else np.float32(1)
        part = np.s_[iy[0]:iy[-1] + 1, ix[0]:ix[-1] + 1]
        out[part] = out[part] * (1 - al) + q[..., :3] * (al if v['flags'] & 4 or not v['flags'] & 2 else 1)
    return out


def frames(folder):
    """(displayTime, [HxWx3 per eye], head yaw in degrees) of every captured frame, one at a time."""
    fine = None
    for line in open(os.path.join(folder, 'capture.jsonl'), encoding='utf-8'):
        try: j = json.loads(line)
        except ValueError: continue
        if 'displayTime' not in j or 'layers' not in j: continue
        L = [l for l in j['layers'] if l.get('type') == 'projection' and len(l.get('views', [])) == 2]
        if not L: continue
        V = [[dict(l['views'][e], flags=l.get('flags', 0)) for l in L] for e in (0, 1)]
        fine = fine or [fineness(v) for v in V]
        eyes = [compose(folder, V[e], fine[e]) for e in (0, 1)]
        q = L[0]['views'][1].get('pose') or [0, 0, 0, 0, 0, 0, 1]
        if all(e is not None for e in eyes): yield j['displayTime'], eyes, float(np.degrees(2 * np.arctan2(q[4], q[6])))


def capture(folder):
    """[(displayTime, [HxWx3 per eye], yaw)]: what the headset software was given, its projection layers put together."""
    return list(frames(folder))


def light(folder):
    """[(yaw, mean of the wide window)] of a burst."""
    return [(yaw, float(eyes[1].mean())) for _, eyes, yaw in frames(folder)]


def dim(on, off, near=.7):
    """Brightness of on against off (light()), pictures of the same head direction only: 1 = as bright. None: none within near degrees."""
    r = [a / max(b, 1e-3) for y, a in on for d, b in [min((abs(y - z), b) for z, b in off)] if d <= near] if off else []
    return float(np.median(r)) if r else None


def selftest():
    import tempfile
    d = tempfile.mkdtemp()
    ramp = lambda w, h: np.dstack([np.tile(np.linspace(0, 200, w), (h, 1))] * 3 + [np.full((h, w), 255.)]).astype(np.uint8)  # noqa: E731
    a = float(np.arctan(1.)); b = float(np.arctan(.5))
    p, f = ramp(100, 100), np.dstack([np.full((100, 100), 77.)] * 3 + [np.full((100, 100), 255.)]).astype(np.uint8)
    p.tofile(os.path.join(d, 'p')); f.tofile(os.path.join(d, 'f'))
    V = [dict(file='p', w=100, h=100, fov=[-a, a, a, -a], rect=[0, 0, 100, 100], cropOffset=[0, 0], flags=0), dict(file='f', w=100, h=100, fov=[-b, b, b, -b], rect=[0, 0, 100, 100], cropOffset=[0, 0], flags=6)]
    o = compose(d, V)
    assert o.shape == (200, 200, 3) and abs(o[100, 100, 0] - 77) < 1 and abs(o[10, 100, 0] - 100) < 3 and o[100, 40, 0] < 60, o.shape
    assert compose(d, V[:1]).shape == (100, 100, 3) and compose(d, [V[0], dict(V[1], file=None)]).shape == (200, 200, 3)
    assert abs(dim([(1., 40.), (9., 1.)], [(1.2, 80.), (3., 5.)]) - .5) < 1e-6 and dim([(9., 1.)], [(1., 1.)]) is None
    for x in ('p', 'f'): os.remove(os.path.join(d, x))
    os.rmdir(d)
