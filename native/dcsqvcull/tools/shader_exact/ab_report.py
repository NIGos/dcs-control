# Reads the pass-timing reports of an OFF/ON block sequence (files NNN_<config>.txt written in flight order) and
# prints, per configuration, the difference to the OFF blocks around each ON block.
#   ab_report.py <folder with the reports> [csv out]
# Per metric: mean difference +- its standard error (min..max over the blocks).
# Columns: frame period, GPU ms in passes, the passes the fixes touch (GPU ms and render-thread CPU ms), and the
# render thread's CPU ms summed over all pass kinds.
import os, re, sys, statistics

PASSES = ['GBufferPassData', 'CascadeShadowPassData (shadow)', 'SimplePassData']


def parse(path):
    r = {}
    rows = {}
    in_table = False
    for line in open(path, encoding='utf-8', errors='replace'):
        m = re.search(r'gpu frame: period ([\d.]+) ms.*passes span ([\d.]+) ms', line)
        if m:
            r['period'] = float(m.group(1))
            r['span'] = float(m.group(2))
        m = re.search(r'gpu passes: ([\d.]+) ms/frame exclusive GPU time', line)
        if m:
            r['gpu_passes'] = float(m.group(1))
        if re.match(r'\s+pass kind\s+GPU ms\s+p95', line):
            in_table = True
            continue
        if in_table:
            m = re.match(r'\s{4}(\S.*?)\s{2,}([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s*$', line)
            if not m:
                in_table = False
                continue
            rows[m.group(1).strip()] = (float(m.group(2)), float(m.group(7)))
    r['cpu_passes'] = sum(v[1] for v in rows.values())
    for p in PASSES:
        hits = [v for k, v in rows.items() if k.startswith(p.split(' (')[0])]
        r['gpu ' + p] = sum(h[0] for h in hits) if hits else float('nan')
        r['cpu ' + p] = sum(h[1] for h in hits) if hits else float('nan')
    return r


def main():
    d = sys.argv[1]
    files = sorted(f for f in os.listdir(d) if re.match(r'\d+_[\w\-]+\.txt$', f))
    blocks = [(f.split('_', 1)[1][:-4], parse(os.path.join(d, f))) for f in files]
    keys = ['period', 'gpu_passes', 'gpu GBufferPassData', 'gpu CascadeShadowPassData (shadow)', 'gpu SimplePassData',
            'cpu_passes', 'cpu GBufferPassData', 'cpu CascadeShadowPassData (shadow)']
    out = []
    print('blocks:', ' '.join(c for c, _ in blocks))
    offs = [b for c, b in blocks if c == 'off']
    if offs:
        def ok(b, k):
            return b[k] == b[k] and not (k.startswith('cpu') and b['cpu GBufferPassData'] == 0)
        print('OFF blocks (%d): ' % len(offs) + ', '.join(
            '%s %.3f (%.3f..%.3f)' % (k, statistics.mean(b[k] for b in offs if ok(b, k)), min(b[k] for b in offs if ok(b, k)),
                                      max(b[k] for b in offs if ok(b, k)))
            for k in keys if any(ok(b, k) for b in offs)))
    for cfg in sorted({c for c, _ in blocks if c != 'off'}):
        deltas = {k: [] for k in keys}
        for i, (c, b) in enumerate(blocks):
            if c != cfg:
                continue
            near = [blocks[j][1] for j in (i - 1, i + 1) if 0 <= j < len(blocks) and blocks[j][0] == 'off']
            if not near:
                continue
            for k in keys:
                # the first block of a DCS start has no render-thread CPU column yet (0.000): not a measurement
                if k.startswith('cpu') and (b['cpu GBufferPassData'] == 0 or any(n['cpu GBufferPassData'] == 0 for n in near)):
                    continue
                d = b[k] - statistics.mean(n[k] for n in near)
                if d == d:
                    deltas[k].append(d)
        n = len(deltas['period'])
        if not n:
            continue
        line = []
        for k in keys:
            v = [float(x) for x in deltas[k]]
            if not v:
                continue
            sd = statistics.pstdev(v) * (len(v) / (len(v) - 1)) ** 0.5 if len(v) > 1 else float('nan')
            se = sd / len(v) ** 0.5 if len(v) > 1 else float('nan')
            line.append('%s %+.3f +-%.3f (%+.3f..%+.3f)' % (k, statistics.mean(v), se, min(v), max(v)))
            out.append((cfg, k, len(v), statistics.mean(v), min(v), max(v), sd, se))
        print('%s minus OFF neighbours, %d blocks: ' % (cfg, n) + ', '.join(line))
    if len(sys.argv) > 2:
        with open(sys.argv[2], 'w', encoding='utf-8') as f:
            f.write('config,metric,blocks,mean_delta_ms,min,max,stdev,standard_error\n')
            for row in out:
                f.write('%s,%s,%d,%.4f,%.4f,%.4f,%.4f,%.4f\n' % row)


main()
