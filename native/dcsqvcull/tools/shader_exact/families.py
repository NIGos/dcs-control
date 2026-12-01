# Writes the shader family list the [ShaderExactDev] ablation keys read (shader_families.csv: "<dxbc id>,<family>"),
# from the live census (live\shaders.csv): family = effect group x pass group.
#   families.py <gpu-review folder> <out csv>
import csv, os, sys, collections

GROUPS = [('buildings', ('varyhouse', 'surhouse')), ('forest', ('speedtree',)), ('splat', ('splatmap',)), ('surface', ('surface5',)),
          ('roads', ('runway', 'road')), ('water', ('lake', 'river', 'sea')), ('grass', ('grass',))]


def pass_group(p):
    if 'CascadeShadow' in p:
        return 'cascades'
    if 'WaterWaveMask' in p:
        return 'watermask'
    if 'GBuffer' in p:
        return 'gbuffer'
    if 'FlatShadow' in p or 'LightsPrePass' in p:
        return 'flat'
    if 'Rivers' in p or 'WaterSea' in p:
        return 'waterdraw'
    return None


def main():
    root, out = sys.argv[1], sys.argv[2]
    rows = list(csv.DictReader(open(os.path.join(root, 'live', 'shaders.csv'), encoding='utf-8')))
    stat = collections.defaultdict(lambda: [0, 0.0])
    with open(out, 'w', encoding='ascii', newline='\n') as f:
        for r in rows:
            fx = (r.get('effect') or '').split('|')[0].lower()
            if not r['hash'] or r['stage'] not in ('VS', 'PS'):
                continue
            g = next((name for name, keys in GROUPS if any(k in fx for k in keys)), None)
            pg = pass_group(r['passes'])
            if not g or not pg:
                continue
            fam = '%s_%s' % (g, pg)
            f.write('%s,%s\n' % (r['hash'], fam))
            s = stat[(fam, r['stage'])]
            s[0] += 1
            s[1] += float(r['max_est_gpu_ms_per_frame'] or 0)
    for k in sorted(stat):
        print('%-22s %s: %3d shaders, census estimate (sum of per-shader maxima) %.2f ms' % (k[0], k[1], stat[k][0], stat[k][1]))
    seen = collections.Counter()
    for r in rows:
        fx = (r.get('effect') or '').split('|')[0].split('/')[-1]
        if not any(k in fx.lower() for _, keys in GROUPS for k in keys) and r['stage'] in ('VS', 'PS'):
            seen[fx] += float(r['max_est_gpu_ms_per_frame'] or 0)
    print('largest effects outside the families:', ', '.join('%s %.2f' % kv for kv in seen.most_common(8)))


main()
