# Per-eye pass, offline proof: the per-view constant buffers of real DCS frames, from a GPU census (gdd_*.csv of the
# measure-only census build, R26 format). For each captured frame whose TerrainContexts are stored and each eye: the
# periphery's and the focus's b5, b7 (cPerView), b10 (SharedParams), b11 (TerrainContext) of the main G-buffer pass
# (the pass with the most draws for that view), as raw bytes:
#   <out>/<tag>_f<frame>_<L|R>_<P|F>_b<slot>.bin
# A view is told by its TerrainContext: projection x scale (row 16.x) < 1.5 periphery, the sign of row 16.z its eye.
#   pep_pairs.py <census folder> <out folder> <tag>
import csv, os, re, struct, sys, collections

cen, out, tag = sys.argv[1], sys.argv[2], sys.argv[3]
os.makedirs(out, exist_ok=True)
cbhex = {r['cid24']: bytes.fromhex(r['hex']) for r in csv.DictReader(open(os.path.join(cen, 'gdd_cb.csv'), encoding='utf-8'))}
pname = {}
for r in csv.DictReader(open(os.path.join(cen, 'gdd_pass.csv'), encoding='utf-8')):
    m = re.search(r"name '([^']*)'", r['name'])
    pname[r['id']] = m.group(1) if m else ''
views = collections.OrderedDict()
with open(os.path.join(cen, 'gdd_events.csv'), encoding='utf-8') as f:
    rd = csv.reader(f)
    hdr = next(rd)
    ix = {h: i for i, h in enumerate(hdr)}
    for row in rd:
        if not row[ix['kind']].startswith('draw') or pname.get(row[ix['pass']]) != 'GBufferPass':
            continue
        b = dict(t.partition('=')[::2] for t in row[ix['binds']].split())
        tc = b.get('cV11', '').rsplit(':', 1)[-1]
        if len(cbhex.get(tc, b'')) < 2176:
            continue
        v = views.setdefault((row[ix['frame']], row[ix['pass']], tc), {'n': 0})
        v['n'] += 1
        for s in ('cP5', 'cP7', 'cP10', 'cP11'):
            c = b.get(s, '').rsplit(':', 1)[-1]
            if c in cbhex and s not in v:
                v[s] = cbhex[c]
best = {}
for (fr, pid, tc), v in views.items():
    t = cbhex[tc]
    sx = struct.unpack_from('<f', t, 256)[0]
    cx = struct.unpack_from('<f', t, 264)[0]
    k = (fr, 'P' if sx < 1.5 else 'F', 'L' if cx < 0 else 'R')
    if k not in best or v['n'] > best[k]['n']:
        best[k] = v
n = 0
for (fr, cls, eye), v in sorted(best.items()):
    if (fr, 'P' if cls == 'F' else 'F', eye) not in best:
        continue
    for s in ('cP5', 'cP7', 'cP10', 'cP11'):
        if s in v:
            open(os.path.join(out, f'{tag}_f{fr}_{eye}_{cls}_b{s[2:]}.bin'), 'wb').write(v[s])
            n += 1
print(f'{tag}: {n} buffers written, views: ' + ', '.join(f'f{fr}{eye}{cls}' for (fr, cls, eye) in sorted(best)))
