# Real periphery terrain draws of a recorded DCS frame -> SCENE.ccr for compute_cull_bench.
#   python -I make_scene.py TERRAIN.surface5 CENSUS_DIR OUT.ccr [--frame 1]
#   python -I make_scene.py --vs METASHADER.meta2 OUT.dxbc        (DCS's terrain G-buffer vertex shader, by its MD5)
# CENSUS_DIR: the gdd_*.csv of a GpuDedup capture: draw order, per-draw $Globals, per-view constants, buffer sizes.
# TERRAIN.surface5: the installed terrain file, read only. It is self-describing: each surface has its origin, then named
# streams (TRI, Pbase, nextLodIndex, Nbase, maxEdge, depth) with a byte count and an offset. A draw finds its surface by
# origin (the recorded world matrix plus the context origin) and vertex count; the next LOD the same way.
# The files it writes hold the terrain's own data: keep them out of the repository.
import bisect, collections, csv, hashlib, re, struct, sys
import numpy as np

VS_MD5 = '7cc8e669df020c591c4e89bc72424150'  # vs_4_1, CB0[11], t0/t1 stride 36, COLOR0 / SV_Position / TEXCOORD0
STREAMS = (b'TRI', b'Pbase', b'nextLodIndex', b'Nbase', b'maxEdge', b'depth')


class Terrain:
    def __init__(self, path):
        self.f = open(path, 'rb')
        _, _, self.base = struct.unpack('<IIQ', self.f.read(16))
        self.f.seek(0)
        h = self.f.read(self.base)
        head = struct.pack('<I12f', 7, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0)
        starts = [m.start() for m in re.finditer(re.escape(head), h)]
        pb = [m.start() for m in re.finditer(rb'\x05\x00\x00\x00Pbase', h)]
        recs = [starts[bisect.bisect_left(starts, q) - 1] for q in pb] + [len(h)]
        self.s, origin = [], []
        for p, e in zip(recs, recs[1:]):
            d = {}
            for n in STREAMS:
                o = h.find(struct.pack('<I', len(n)) + n, p, e)
                _, _, _, size, off = struct.unpack_from('<HHIQQ', h, o + 4 + len(n))
                d[n.decode()] = (size, off & ((1 << 48) - 1))
            self.s.append(d)
            origin.append(struct.unpack_from('<3f', h, p + 52))
        self.origin = np.array(origin)
        self.nv = np.array([d['Pbase'][0] // 12 for d in self.s])

    def read(self, i, name, dt):
        size, off = self.s[i][name]
        self.f.seek(self.base + off)
        return np.frombuffer(self.f.read(size), dt)

    def find(self, w, nv):
        """Surface with this origin, else (terrain updated since the capture) the nearest of about the same size."""
        near = np.maximum(60, .15 * nv)
        c = np.where((abs(self.origin - w) < [1, 900, 1]).all(1))[0]
        if len(c):
            i = c[np.argmin(abs(self.nv[c] - nv))]
            if abs(self.nv[i] - nv) <= near:
                return int(i)
        d = np.linalg.norm((self.origin - w)[:, [0, 2]], axis=1)
        c = np.where((d < 4100) & (abs(self.nv - nv) <= near))[0]
        return int(c[np.argmin(d[c] / 4100 + abs(self.nv[c] - nv) / (.15 * nv))]) if len(c) else None


def census(folder, frame):
    """The frame's draws with two stride-36 views at t0/t1: (pass, shaders, viewport, counts, constants)."""
    csv.field_size_limit(1 << 30)
    rows = lambda n: csv.DictReader(open(folder + '/' + n, encoding='utf-8', errors='replace'))
    cb = {r['cid24']: bytes.fromhex(r['hex']) for r in rows('gdd_cb.csv')}
    res = {r['id']: (int(r['bytes']), int(r['stride'])) for r in rows('gdd_res.csv')}
    out = []
    for r in rows('gdd_events.csv'):
        b = r['binds']
        m = re.search(r'vp=(\d+)x(\d+)@', b)
        t = [re.search(r'tV%d=R(\d+)' % k, b) for k in (0, 1)]
        if r['frame'] != frame or r['kind'] != 'drawIdx' or not m or not all(t) or res[t[0][1]][1] != 36:
            continue
        c = [re.search(r'cV%d=R\d+@\d+\+\d+:(\w+)' % k, b) for k in (0, 10, 11)]
        out.append(dict(top=int(r['top']), sh=re.findall(r'[VP]S=(S\d+)', b)[:2], vp=(int(m[1]), int(m[2])), n=int(r['a0']),
                        us=float(r['gpu_us']), nv=[res[x[1]][0] // 36 for x in t], cb=[cb[x[1]] for x in c]))
    return out


def main():
    if sys.argv[1] == '--vs':
        d, i = open(sys.argv[2], 'rb').read(), 0
        while (i := d.find(b'DXBC', i)) >= 0:
            b = d[i:i + struct.unpack_from('<I', d, i + 24)[0]]
            if hashlib.md5(b).hexdigest() == VS_MD5:
                open(sys.argv[3], 'wb').write(b)
                return
            i += 4
        sys.exit('shader not in this file')
    T = Terrain(sys.argv[1])
    ev = census(sys.argv[2], sys.argv[sys.argv.index('--frame') + 1] if '--frame' in sys.argv else '1')
    tri = collections.Counter()
    for x in ev:
        if x['vp'] == (624, 616):
            tri[tuple(x['sh'])] += x['n']
    sh = list(tri.most_common(1)[0][0])  # the terrain surface is by far the largest family
    ev = [x for x in ev if x['sh'] == sh and x['vp'] == (624, 616)]
    tops = sorted({x['top'] for x in ev})
    assert len(tops) == 2
    slot, order, draws, ctx, st = {}, [], [], [None, None], collections.Counter()

    def add(i):
        if i not in slot:
            slot[i] = len(order)
            order.append(i)
        return slot[i]
    for x in ev:
        v = tops.index(x['top'])
        assert ctx[v] in (None, x['cb'][1:])
        ctx[v] = x['cb'][1:]
        a = np.frombuffer(x['cb'][0], '<f4').copy()
        w, n = a[28:44].reshape(4, 4), a[4:20].reshape(4, 4)
        assert (w[:3, :3] == np.eye(3)).all() and (n[:3, :3] == np.eye(3)).all()  # translations only
        org = np.frombuffer(x['cb'][2], '<f4')[140:143]
        at = w[:3, 3] + org
        st['captured'] += x['n'] // 3
        i = T.find(at, x['nv'][0])
        j = T.find(at + n[:3, 3], x['nv'][1]) if i is not None else None
        if j is None or T.read(i, 'nextLodIndex', '<u4').max() >= T.nv[j]:
            st['draws without geometry'] += 1
            st['triangles without geometry'] += x['n'] // 3
            continue
        count = T.s[i]['TRI'][0] // 4
        st['draws of identical size'] += count == x['n'] and T.nv[i] == x['nv'][0]
        a[[31, 35, 39]], a[[7, 11, 15]] = T.origin[i] - org, T.origin[j] - T.origin[i]
        draws.append((v, add(i), add(j), count, x['us'], a.tobytes()[:176]))
    with open(sys.argv[3], 'wb') as g:
        g.write(b'CCR1' + struct.pack('<III', len(order), len(draws), 2))
        for c in ctx:
            g.write(c[0][:224] + c[1][:784])
        for i in order:
            p = np.zeros((T.nv[i], 9), '<f4')
            p[:, :3], p[:, 4:7] = (T.read(i, k, '<f4').reshape(-1, 3) for k in ('Pbase', 'Nbase'))
            p[:, 3] = T.read(i, 'nextLodIndex', '<u4').view('<f4')
            p[:, 7], p[:, 8] = T.read(i, 'maxEdge', '<f4'), T.read(i, 'depth', '<f4')
            t = T.read(i, 'TRI', '<u4')
            assert t.max() < T.nv[i]
            g.write(struct.pack('<II', T.nv[i], len(t)) + p.tobytes() + t.tobytes())
        for v, i, j, n, us, c in draws:
            g.write(struct.pack('<IIIIf', v, i, j, n, us) + c)
    print(sys.argv[3], len(draws), 'draws,', sum(d[3] for d in draws) // 3, 'triangles used;', dict(st))


if __name__ == '__main__':
    main()
