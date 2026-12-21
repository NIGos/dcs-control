# The main surface draws of all four G-buffer views of a recorded DCS frame -> SCENE.sps for sps_bench.
#   py -3 -I make_scene.py TERRAIN.surface5 CENSUS_DIR SCENE.own OUT.sps
# CENSUS_DIR: the gdd_*.csv of a GpuDedup capture (order, constants of every slot, sizes). TERRAIN.surface5: the installed terrain
# file, read only. SCENE.own (own_renderer/make_scene.py): only DCS's vertex and pixel shader are taken from it, by the capture's hash.
# Real: draw order, per-draw and per-view constants, vertices, next level, indices, both shaders. Made up: the textures (noise).
# The output holds DCS's data and shaders: it stays in artifacts/ (ignored).
import collections, csv, importlib.util, mmap, os, re, struct, sys
import numpy as np

spec = importlib.util.spec_from_file_location('ccr', os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'compute_cull_bench', 'make_scene.py'))
ccr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ccr)
SLOTS = (1, 7, 10, 11, 12)  # what the two shaders read beside b0


def main():
    terrain, folder, own, out = sys.argv[1:5]
    csv.field_size_limit(1 << 30)
    rows = lambda n: csv.DictReader(open(folder + '/' + n, encoding='utf-8', errors='replace'))
    cb = {r['cid24']: bytes.fromhex(r['hex']) for r in rows('gdd_cb.csv')}
    res = {r['id']: (int(r['bytes'] or 0), int(r['stride'] or 0)) for r in rows('gdd_res.csv')}
    names = {r['id'] for r in rows('gdd_pass.csv') if "'GBufferPass'" in r['name']}
    ev = []
    for r in rows('gdd_events.csv'):
        if r['frame'] != '1' or r['kind'] != 'drawIdx' or r['pass'] not in names:
            continue
        b = r['binds']
        vp = re.search(r'vp=(\d+)x(\d+)@', b)
        t = [re.search(r'tV%d=R(\d+)' % k, b) for k in (0, 1)]
        if not vp or not all(t) or res[t[0][1]][1] != 36:
            continue
        c = {int(n): h for n, h in re.findall(r'\bc[VP](\d+)=R\d+@\d+\+\d+:(\w+)', b)}
        ev.append(dict(p=r['pass'], sh=re.findall(r'[VP]S=S(\d+)', b)[:2], vp=(int(vp[1]), int(vp[2])), n=int(r['a0']), us=float(r['gpu_us'] or 0),
                       nv=[res[x[1]][0] // 36 for x in t], cb=c))
    tri = collections.Counter()
    for x in ev:
        tri[tuple(x['sh'])] += x['n']
    sh = list(tri.most_common(1)[0][0])
    ev = [x for x in ev if x['sh'] == sh]
    passes = list(dict.fromkeys(x['p'] for x in ev))
    assert len(passes) == 4, passes
    hashes = {r['id']: r['hash'] for r in rows('gdd_shader.csv')}
    f = open(own, 'rb')
    m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
    code = []
    for i in sh:
        at = m.find(b'DXBC' + bytes.fromhex(hashes[i]))
        assert at >= 0, i
        code.append(m[at:at + struct.unpack_from('<I', m, at + 24)[0]])
    T = ccr.Terrain(terrain)
    slot, order, draws, view, st = {}, [], [], [None] * 4, collections.Counter()

    def add(i):
        if i not in slot:
            slot[i] = len(order)
            order.append(i)
        return slot[i]
    known = {}
    for x in ev:
        for s in SLOTS:
            if x['cb'].get(s) in cb:
                known.setdefault(s, cb[x['cb'][s]])
    for x in ev:
        v = passes.index(x['p'])
        c = {s: cb.get(x['cb'].get(s), known.get(s)) for s in SLOTS}
        c = {s: (c[s] if c[s] else np.full(1024, .5, '<f4').tobytes()) for s in SLOTS}
        if view[v] is None:
            view[v] = (x['vp'], {s: c[s] for s in SLOTS})
        a = np.frombuffer(cb[x['cb'][0]], '<f4').copy()
        w, n = a[28:44].reshape(4, 4), a[4:20].reshape(4, 4)
        assert (w[:3, :3] == np.eye(3)).all() and (n[:3, :3] == np.eye(3)).all()
        org = np.frombuffer(c[11], '<f4')[140:143]
        at = w[:3, 3] + org
        i = T.find(at, x['nv'][0])
        j = T.find(at + n[:3, 3], x['nv'][1]) if i is not None else None
        if j is None or T.read(i, 'nextLodIndex', '<u4').max() >= T.nv[j]:
            st['without geometry'] += 1
            continue
        a[[31, 35, 39]], a[[7, 11, 15]] = T.origin[i] - org, T.origin[j] - T.origin[i]
        draws.append((v, add(i), add(j), T.s[i]['TRI'][0] // 4, x['us'], a.tobytes()[:176]))
    with open(out, 'wb') as g:
        g.write(b'SPS1' + struct.pack('<4I', len(order), len(draws), len(code[0]), len(code[1])) + code[0] + code[1])
        for vp, c in view:
            g.write(struct.pack('<2I', *vp))
            for s in SLOTS:
                b = (c[s] + b'\0' * 4096)[:4096]
                g.write(b)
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
    for v in range(4):
        d = [x for x in draws if x[0] == v]
        print(os.path.basename(out), 'view', v, view[v][0], len(d), 'draws', sum(x[3] for x in d) // 3, 'triangles')
    print(dict(st))


if __name__ == '__main__':
    main()
