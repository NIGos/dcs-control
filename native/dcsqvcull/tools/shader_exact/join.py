# Groups the rewriter's scan result by effect / technique, using the live census and the metashader cache index.
# usage: join.py <gpu-review folder> <scan.csv>
import csv, sys, collections, os
root = sys.argv[1]
sh = {r['hash']: r for r in csv.DictReader(open(os.path.join(root, 'live/shaders.csv'), encoding='utf-8'))}
meta = {}
for r in csv.DictReader(open(os.path.join(root, 'fxo-sweep/meta2_index.csv'), encoding='utf-8')):
    meta[r['hash']] = r
c = collections.Counter()
ex = {}
for r in csv.DictReader(open(sys.argv[2], encoding='utf-8')):
    h = r['id']
    s = sh.get(h)
    m = meta.get(h)
    fx = (s['effect'].split('|')[0] if s and s.get('effect') else (m['fx'] if m else '?'))
    tech = m['technique'] if m else '?'
    k = (r['applied'], fx.split('/')[-1], tech, r['note'][:40], 'bound' if s else 'not-bound')
    c[k] += 1
    ex.setdefault(k, h[:8])
for k, v in sorted(c.items()):
    print(v, k, ex[k])
