"""Reader of the DcsQvCull log's video-memory lines (VRAM audit 2026-12-07, gap G4: DCS's composition and its
post-load peak). Standard library only.

  py -3 -I vramcount.py <DcsQvCull.log> [--step-mb 256] [--json]

Reads two kinds of lines:
  1. "[Suite] VramCount" phases (vram_count.h): the header "-- video memory: DXGI budget and usage per second ...",
     one "<n> s: local U / B GB (P%), avail A, reserved R | non-local U / B GB [| GPU used X of Y GB] | F fps, longest
     frame W ms [| created N tex T MB, M buf S MB]" line per second, then "vram summary", "hitches" and, with
     VramCountCreates=1, "creates on DCS's device during the phase" and its rows by description.
     Per second it derives the net memory freed that the census cannot see (destruction is not hooked):
       implied_freed = created_bytes - delta(local usage)   (clamped at 0; a lower bound: memory created and freed in
     the same second, and other devices of the process (Cheeky's D3D12, OFXR) creating, both hide in it).
  2. The periodic "vram: DCS uses U of B MB local budget (P%), non-local N MB" line ([Log] VramIntervalSec, default
     60 s; it keeps running across mission loads): the series, the minimum headroom (budget - usage), and the steps
     (consecutive lines whose usage moved by >= --step-mb), which is where loads and releases show.

Log line prefix: "HH:MM:SS.mmm " (log.inc). Lines from several sessions (a .prev log appended) are kept in order.
"""
import argparse, json, re, sys

TS = r'(?P<ts>\d{2}:\d{2}:\d{2}\.\d{3})\s+'
PHASE_RX = re.compile(TS + r'-- video memory: DXGI budget and usage per second')
SEC_RX = re.compile(
    TS + r'\s*(?P<s>\d+) s: local (?P<lu>[\d.]+) / (?P<lb>[\d.]+) GB \((?P<pct>[\d.]+)%\), avail (?P<av>[\d.]+), '
    r'reserved (?P<rs>[\d.]+) \| non-local (?P<nu>[\d.]+) / (?P<nb>[\d.]+) GB'
    r'(?: \| GPU used (?P<gu>[\d.]+) of (?P<gt>[\d.]+) GB)? \| (?P<fps>[\d.]+) fps, longest frame (?P<w>[\d.]+) ms'
    r'(?: \| created (?P<tc>\d+) tex (?P<tm>[\d.]+) MB, (?P<bc>\d+) buf (?P<bm>[\d.]+) MB)?')
SUMMARY_RX = re.compile(TS + r'\s*vram summary \((?P<n>\d+) s\): local mean (?P<mean>[\d.]+) GB, max (?P<max>[\d.]+) GB, '
                        r'smallest budget (?P<minb>[\d.]+) GB, max (?P<maxp>[\d.]+)% of the budget \((?P<s90>\d+) s at >= 90%, '
                        r'(?P<s100>\d+) s at >= 100%\), change over the phase (?P<growth>[-+]?\d+) MB')
CREATES_RX = re.compile(TS + r"\s*creates on DCS's device during the phase: (?P<tc>\d+) textures (?P<tm>[\d.]+) MB, "
                        r'(?P<bc>\d+) buffers (?P<bm>[\d.]+) MB, (?P<fail>\d+) failed; .*?: (?P<dc>\d+), (?P<dm>[\d.]+) MB')
ROW_RX = re.compile(TS + r'\s{4}(?P<desc>(?:tex|buf|texture|buffer)\S*.*?)\s+(?P<n>\d+) creates\s+(?P<mb>[\d.]+) MB\s*$')
PERIODIC_RX = re.compile(TS + r'vram: DCS uses (?P<u>\d+) of (?P<b>\d+) MB local budget \((?P<p>\d+)%\), non-local (?P<n>\d+) MB')
GB = 1024.0


def secs(ts):
    h, m, s = ts.split(':')
    return int(h) * 3600 + int(m) * 60 + float(s)


def parse(lines):
    """{'phases': [...], 'periodic': [...]} from an iterable of log lines."""
    phases, periodic, cur = [], [], None
    for line in lines:
        line = line.rstrip('\r\n')
        m = PHASE_RX.match(line)
        if m:
            cur = {'start': m['ts'], 'seconds': [], 'summary': None, 'creates': None, 'rows': []}
            phases.append(cur)
            continue
        m = PERIODIC_RX.match(line)
        if m:
            periodic.append({'ts': m['ts'], 'usage': int(m['u']), 'budget': int(m['b']), 'pct': int(m['p']),
                             'nonLocal': int(m['n'])})
            continue
        if cur is None:
            continue
        m = SEC_RX.match(line)
        if m:
            d = {'ts': m['ts'], 's': int(m['s']), 'usageMb': float(m['lu']) * GB, 'budgetMb': float(m['lb']) * GB,
                 'pct': float(m['pct']), 'availMb': float(m['av']) * GB, 'reservedMb': float(m['rs']) * GB,
                 'nonLocalMb': float(m['nu']) * GB, 'fps': float(m['fps']), 'worstMs': float(m['w']),
                 'gpuUsedMb': float(m['gu']) * GB if m['gu'] else None,
                 'createdMb': (float(m['tm']) + float(m['bm'])) if m['tm'] else None,
                 'creates': (int(m['tc']) + int(m['bc'])) if m['tc'] else None}
            cur['seconds'].append(d)
            continue
        m = SUMMARY_RX.match(line)
        if m:
            cur['summary'] = {k: float(v) if '.' in v else int(v) for k, v in m.groupdict().items() if k != 'ts'}
            continue
        m = CREATES_RX.match(line)
        if m:
            cur['creates'] = {'textures': int(m['tc']), 'texMb': float(m['tm']), 'buffers': int(m['bc']),
                              'bufMb': float(m['bm']), 'failed': int(m['fail']), 'dupCreates': int(m['dc']),
                              'dupMb': float(m['dm'])}
            continue
        m = ROW_RX.match(line)
        if m and cur['creates'] is not None:
            cur['rows'].append({'desc': m['desc'].strip(), 'creates': int(m['n']), 'mb': float(m['mb'])})
    for p in phases:
        derive(p)
    return {'phases': phases, 'periodic': periodic}


def derive(p):
    """Per second: delta usage and implied freed (created - delta, >= 0); totals on the phase."""
    prev = None
    freed = created = 0.0
    for d in p['seconds']:
        d['deltaMb'] = None if prev is None else d['usageMb'] - prev
        if d['deltaMb'] is not None and d['createdMb'] is not None:
            d['impliedFreedMb'] = max(0.0, d['createdMb'] - d['deltaMb'])
            freed += d['impliedFreedMb']
            created += d['createdMb']
        else:
            d['impliedFreedMb'] = None
        prev = d['usageMb']
    s = p['seconds']
    p['derived'] = {
        'n': len(s),
        'peakUsageMb': max((d['usageMb'] for d in s), default=None),
        'peakAt': max(s, key=lambda d: d['usageMb'])['s'] if s else None,
        'minHeadroomMb': min((d['budgetMb'] - d['usageMb'] for d in s), default=None),
        'createdMb': created if any(d['createdMb'] is not None for d in s) else None,
        'impliedFreedMb': freed if any(d['impliedFreedMb'] is not None for d in s) else None,
        'netMb': (s[-1]['usageMb'] - s[0]['usageMb']) if len(s) > 1 else None,
    }


def steps(periodic, step_mb):
    """Consecutive periodic lines whose usage moved by >= step_mb (a load, a release, an external squeeze)."""
    out = []
    for a, b in zip(periodic, periodic[1:]):
        du, db = b['usage'] - a['usage'], b['budget'] - a['budget']
        if abs(du) >= step_mb or abs(db) >= step_mb:
            out.append({'from': a['ts'], 'to': b['ts'], 'usageDeltaMb': du, 'budgetDeltaMb': db,
                        'usageMb': b['usage'], 'budgetMb': b['budget']})
    return out


def report(res, step_mb=256):
    out = []
    for i, p in enumerate(res['phases']):
        d = p['derived']
        out.append(f"VramCount phase {i + 1} at {p['start']}: {d['n']} s")
        if d['n']:
            out.append(f"  usage peak {d['peakUsageMb']:.0f} MB at {d['peakAt']} s, min headroom {d['minHeadroomMb']:.0f} MB, "
                       f"net change {d['netMb'] if d['netMb'] is None else round(d['netMb'])} MB")
        if d['createdMb'] is not None:
            out.append(f"  created on DCS's D3D11 device {d['createdMb']:.0f} MB; freed (implied: created - usage change, lower "
                       f"bound) {d['impliedFreedMb']:.0f} MB")
        if p['summary']:
            s = p['summary']
            out.append(f"  summary: max {s['maxp']}% of the budget, {s['s90']} s >= 90%, {s['s100']} s >= 100%, "
                       f"change {s['growth']:+d} MB")
        if p['creates']:
            c = p['creates']
            out.append(f"  creates: {c['textures']} textures {c['texMb']:.1f} MB, {c['buffers']} buffers {c['bufMb']:.1f} MB, "
                       f"{c['failed']} failed, {c['dupCreates']} possible duplicate uploads {c['dupMb']:.1f} MB")
            for r in p['rows'][:12]:
                out.append(f"    {r['desc']:<44} {r['creates']:7d} creates {r['mb']:9.1f} MB")
    per = res['periodic']
    if per:
        lo = min(per, key=lambda r: r['budget'] - r['usage'])
        out.append(f"periodic vram lines: {len(per)}, {per[0]['ts']}..{per[-1]['ts']}; usage max "
                   f"{max(r['usage'] for r in per)} MB, budget min {min(r['budget'] for r in per)} MB, headroom min "
                   f"{lo['budget'] - lo['usage']} MB at {lo['ts']}; {sum(1 for r in per if r['usage'] > r['budget'])} "
                   f"line(s) over the budget")
        for s in steps(per, step_mb):
            out.append(f"  step {s['from']} -> {s['to']}: usage {s['usageDeltaMb']:+d} MB (now {s['usageMb']}), budget "
                       f"{s['budgetDeltaMb']:+d} MB (now {s['budgetMb']})")
    if not res['phases'] and not per:
        out.append('no VramCount phase and no periodic vram line in this log')
    return '\n'.join(out)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('log')
    ap.add_argument('--step-mb', type=int, default=256)
    ap.add_argument('--json', action='store_true')
    o = ap.parse_args(argv)
    with open(o.log, encoding='utf-8', errors='replace') as fh:
        res = parse(fh)
    if o.json:
        res['steps'] = steps(res['periodic'], o.step_mb)
        print(json.dumps(res, indent=1))
    else:
        print(report(res, o.step_mb))
    return 0


if __name__ == '__main__':
    sys.exit(main())
