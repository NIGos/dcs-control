# vram_registry: where OFXR's video memory goes, from an OFXR flight log written with `[diagnostics] logging_enabled=1`
# and `vram_registry=1` (OFXR patch 0180; a developer key, the app never writes it). Also reads the lazy-eviction
# records of `[ofxr] lazy_runtime_evict_ms` (0181) and the residency-priority record (0182).
#
# Records (op=vram_status; result=1 is diag_vram's one-second line and is not read here):
#   result=20 runtime swapchain made: dur_us=runtime call, a=category | role<<8 | images<<16, b=image bytes,
#             c=process usage after-before (signed 64-bit)
#   result=21 runtime swapchain given back: a=category | role<<8, b=bytes, c=handle
#   result=22 bracketed creation (synthesizer, cockpit, bridge, composer): dur_us, a=category | role<<8, c=measured
#   result=23 summary per category: a=category | live<<16, b=live bytes, c=measured since start (signed)
#   result=24 summary total: a=usage MiB | budget MiB<<32, b=live counted bytes, c=summary number
#   result=25 residency priority raised: a=images, b=HRESULT
#   op=d3d11_bridge result=16 evicted (a swapchain, b images, c ms unused), 17 made resident (dur_us until the fence),
#             18 failure (b HRESULT, c 1 Evict / 2 make resident / 3 fence timeout)
# The measured deltas include whatever other threads of DCS allocated meanwhile: take the minimum over many creations
# as the runtime's or library's own extra ("hidden"), never a single one.
#
# Usage: py tools\rig\vram_registry.py <flight log> [--json]
import argparse, json, re, statistics, sys

CATEGORIES = ['app_swapchain', 'composite', 'ring_current', 'ring_synthetic', 'lazy_runtime', 'bridge', 'synthesizer',
              'cockpit', 'composer', 'other']
ROLES = ['', 'periphery', 'focus']
MB = 1024.0 * 1024.0
RX = re.compile(r'seq=(\d+) ms=([\d.]+) tid=(\d+) phase=(\w) op=(vram_status|d3d11_bridge) result=(\d+) '
                r'dur_us=(\d+) a=(\d+) b=(\d+) c=(\d+)')


def signed(value):
    return value - (1 << 64) if value >= (1 << 63) else value


def category_name(value):
    return CATEGORIES[value] if 0 <= value < len(CATEGORIES) else f'cat{value}'


def parse(lines):
    """Records as dicts with op, result, ms, us, a, b, c (c signed where it is a delta)."""
    out = []
    for line in lines:
        if ' op=vram_status ' not in line and ' op=d3d11_bridge ' not in line:
            continue
        m = RX.search(line)
        if not m:
            continue
        op, result = m.group(5), int(m.group(6))
        if op == 'vram_status' and not 20 <= result <= 25:
            continue
        if op == 'd3d11_bridge' and result not in (16, 17, 18):
            continue
        c = int(m.group(10))
        if op == 'vram_status' and result in (20, 22, 23):
            c = signed(c)
        out.append(dict(op=op, result=result, ms=float(m.group(2)), us=int(m.group(7)), a=int(m.group(8)),
                        b=int(m.group(9)), c=c))
    return out


def summarize(records):
    cats = {}

    def cat(name):
        return cats.setdefault(name, dict(made=0, given_back=0, made_mb=0.0, extra_mb=[], measured_mb=[],
                                          live=0, live_mb=0.0, by_role={}))

    last_total = None
    evict = dict(evicted=0, made_resident=0, resident_us=[], failures=[])
    priority = dict(calls=0, images=0, failed=0)
    for r in records:
        if r['op'] == 'd3d11_bridge':
            if r['result'] == 16:
                evict['evicted'] += 1
            elif r['result'] == 17:
                evict['made_resident'] += 1
                evict['resident_us'].append(r['us'])
            else:
                evict['failures'].append(dict(ms=r['ms'], hresult=r['b'], stage=r['c']))
            continue
        res = r['result']
        if res == 20:
            name = category_name(r['a'] & 0xff)
            role = ROLES[(r['a'] >> 8) & 0xff] if ((r['a'] >> 8) & 0xff) < len(ROLES) else str((r['a'] >> 8) & 0xff)
            c = cat(name)
            c['made'] += 1
            c['made_mb'] += r['b'] / MB
            c['measured_mb'].append(r['c'] / MB)
            c['extra_mb'].append((r['c'] - r['b']) / MB)
            rr = c['by_role'].setdefault(role or '-', dict(made=0, mb=0.0, images=0))
            rr['made'] += 1
            rr['mb'] += r['b'] / MB
            rr['images'] += (r['a'] >> 16) & 0xffff
        elif res == 21:
            cat(category_name(r['a'] & 0xff))['given_back'] += 1
        elif res == 22:
            c = cat(category_name(r['a'] & 0xff))
            c['made'] += 1
            c['measured_mb'].append(r['c'] / MB)
        elif res == 23:
            c = cat(category_name(r['a'] & 0xffff))
            c['live'] = (r['a'] >> 16) & 0xffffffff
            c['live_mb'] = r['b'] / MB
        elif res == 24:
            last_total = dict(ms=r['ms'], usage_mb=r['a'] & 0xffffffff, budget_mb=r['a'] >> 32, counted_mb=r['b'] / MB,
                              number=r['c'])
        elif res == 25:
            priority['calls'] += 1
            priority['images'] += r['a']
            priority['failed'] += 1 if r['b'] & 0x80000000 else 0
    out = {}
    for name, c in cats.items():
        out[name] = dict(made=c['made'], given_back=c['given_back'], made_mb=round(c['made_mb'], 1),
                         live=c['live'], live_mb=round(c['live_mb'], 1),
                         measured_min_mb=round(min(c['measured_mb']), 1) if c['measured_mb'] else None,
                         measured_median_mb=round(statistics.median(c['measured_mb']), 1) if c['measured_mb'] else None,
                         extra_min_mb=round(min(c['extra_mb']), 1) if c['extra_mb'] else None,
                         by_role={k: dict(made=v['made'], mb=round(v['mb'], 1), images=v['images'])
                                  for k, v in c['by_role'].items()})
    us = sorted(evict['resident_us'])
    evict_out = dict(evicted=evict['evicted'], made_resident=evict['made_resident'],
                     resident_ms_p50=round(us[len(us) // 2] / 1000.0, 3) if us else None,
                     resident_ms_max=round(us[-1] / 1000.0, 3) if us else None, failures=evict['failures'])
    return dict(categories=out, last_summary=last_total, evict=evict_out, priority=priority)


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument('log')
    ap.add_argument('--json', action='store_true')
    args = ap.parse_args(argv)
    with open(args.log, encoding='ascii', errors='replace') as f:
        s = summarize(parse(f))
    if args.json:
        print(json.dumps(s, indent=1))
        return 0
    print(f"{'category':15} {'made':>5} {'back':>5} {'made MB':>9} {'live':>5} {'live MB':>9} {'meas min':>9} "
          f"{'meas med':>9} {'extra min':>9}")
    for name in CATEGORIES:
        c = s['categories'].get(name)
        if not c:
            continue
        fmt = lambda v: '-' if v is None else f'{v:.1f}'
        print(f"{name:15} {c['made']:5} {c['given_back']:5} {c['made_mb']:9.1f} {c['live']:5} {c['live_mb']:9.1f} "
              f"{fmt(c['measured_min_mb']):>9} {fmt(c['measured_median_mb']):>9} {fmt(c['extra_min_mb']):>9}")
    t = s['last_summary']
    if t:
        print(f"last summary #{t['number']} at {t['ms'] / 1000:.1f} s: process {t['usage_mb']} MiB of budget "
              f"{t['budget_mb']} MiB; counted swapchains {t['counted_mb']:.1f} MB")
    e = s['evict']
    print(f"lazy eviction: {e['evicted']} evicted, {e['made_resident']} made resident (p50 {e['resident_ms_p50']} ms, "
          f"max {e['resident_ms_max']} ms), {len(e['failures'])} failures")
    p = s['priority']
    print(f"residency priority: {p['calls']} calls, {p['images']} images, {p['failed']} failed")
    return 0


if __name__ == '__main__':
    sys.exit(main())
