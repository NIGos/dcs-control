"""Reader of vramsnap.exe output (format vramsnap/1, one JSON object per line; VRAM audit 2026-12-07, gaps G1, G2).

  py -3 -I vramsnap.py <vramsnap.jsonl> [--focus DCS.exe] [--top 12] [--json]

Prints, for the first hardware adapter with local memory:
  - who holds VRAM (local Usage charged to each process, pids of one name summed) at the first full sample, at the full
    sample where the focus process's usage peaks, and at the last full sample; the uncharged resident memory (adapter
    local resident minus every process's local Usage) at each, with how many processes could not be read;
  - over the whole file: uncharged min / median / max, adapter local resident min / max, and for the focus process
    (DCS.exe by default) its budget, usage and headroom (budget - usage): the minimum headroom, when, and the seconds
    with headroom under 1 GB and under 0.

Numbers are MB (MiB). Unreadable lines (a partial last line while the sampler writes) are skipped and counted.
Standard library only.
"""
import argparse, json, statistics, sys

MB = 1048576.0


def load(path):
    """(samples, bad): samples in file order; bad = lines that were not a vramsnap/1 object."""
    out, bad = [], 0
    with open(path, encoding='utf-8', errors='replace') as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            try:
                o = json.loads(line)
            except ValueError:
                bad += 1
                continue
            if not isinstance(o, dict) or o.get('format') != 'vramsnap/1':
                bad += 1
                continue
            out.append(o)
    return out, bad


def adapter(sample):
    """The adapter with the most local memory (the discrete GPU), or None."""
    ads = [a for a in sample.get('adapters') or [] if a.get('localLimit')]
    return max(ads, key=lambda a: a.get('localLimit', 0)) if ads else None


def holders(a):
    """{name: {'usage': MB, 'committed': MB, 'nonLocal': MB, 'pids': n}} from one adapter record."""
    h = {}
    for p in a.get('procs') or []:
        loc = p.get('local') or {}
        nl = p.get('nonLocal') or {}
        r = h.setdefault(p.get('name', '?'), {'usage': 0.0, 'committed': 0.0, 'nonLocal': 0.0, 'pids': 0})
        r['usage'] += loc.get('usage', 0) / MB
        r['committed'] += p.get('committedLocal', 0) / MB
        r['nonLocal'] += nl.get('usage', 0) / MB
        r['pids'] += 1
    return h


def focus_row(a, name):
    """(budget MB, usage MB) of the focus process (several pids: the one with the largest usage), or None."""
    best = None
    for p in a.get('procs') or []:
        if p.get('name', '').lower() != name.lower() or not p.get('local'):
            continue
        if best is None or p['local'].get('usage', 0) > best['local'].get('usage', 0):
            best = p
    if not best:
        return None
    return best['local'].get('budget', 0) / MB, best['local'].get('usage', 0) / MB


def table(a, top):
    h = sorted(holders(a).items(), key=lambda kv: -kv[1]['usage'])
    lines = []
    for n, r in h[:top]:
        lines.append(f"    {n:<34} {r['usage']:8.0f} MB  (committed {r['committed']:.0f}, non-local {r['nonLocal']:.0f}"
                     f"{', ' + str(r['pids']) + ' processes' if r['pids'] > 1 else ''})")
    rest = sum(r['usage'] for _, r in h[top:])
    if rest:
        lines.append(f"    {'(' + str(len(h) - top) + ' more)':<34} {rest:8.0f} MB")
    return lines


def summarize(samples, focus='DCS.exe'):
    """A dict of what the report prints (used by the tests)."""
    s = {'samples': len(samples), 'full': 0, 'uncharged': [], 'resident': [], 'focus': [], 'firstFull': None,
         'lastFull': None, 'peakFull': None, 'deniedMax': 0, 'elevated': None}
    peak = -1.0
    for o in samples:
        a = adapter(o)
        if not a:
            continue
        t = o.get('t', '')
        fr = focus_row(a, focus)
        if fr:
            s['focus'].append((t, fr[0], fr[1], fr[0] - fr[1]))
        if o.get('kind') != 'full':
            continue
        s['full'] += 1
        if s['elevated'] is None:
            s['elevated'] = bool(o.get('elevated')) and bool(o.get('debugPrivilege', o.get('elevated')))
        if 'uncharged' in a:
            s['uncharged'].append(a['uncharged'] / MB)
        s['resident'].append(a.get('localResident', 0) / MB)
        s['deniedMax'] = max(s['deniedMax'], a.get('denied', 0))
        rec = (t, o, a)
        if s['firstFull'] is None:
            s['firstFull'] = rec
        s['lastFull'] = rec
        if fr and fr[1] > peak:
            peak, s['peakFull'] = fr[1], rec
    return s


def seconds_below(focus, mb):
    """Seconds (by sample time stamps) with headroom under mb: each sample counts until the next one, at most 10 s."""
    from datetime import datetime
    tot = 0.0
    for i, (t, _b, _u, hr) in enumerate(focus):
        if hr >= mb:
            continue
        if i + 1 < len(focus):
            try:
                dt = (datetime.fromisoformat(focus[i + 1][0]) - datetime.fromisoformat(t)).total_seconds()
            except ValueError:
                dt = 1.0
            tot += min(max(dt, 0.0), 10.0)
        else:
            tot += 1.0
    return tot


def report(path, focus='DCS.exe', top=12):
    samples, bad = load(path)
    s = summarize(samples, focus)
    out = [f"vramsnap: {path}: {s['samples']} samples ({s['full']} full){f', {bad} unreadable lines' if bad else ''}"]
    if not s['full']:
        out.append('  no full sample: nothing to say about holders')
    else:
        how = 'elevated with the debug privilege' if s['elevated'] else \
            'not elevated: other users\' processes (dwm.exe, services) are not readable and count as uncharged'
        out.append(f"  sampler {how}; at most {s['deniedMax']} processes not readable")
        seen = set()
        for label, rec in (('first', s['firstFull']), (f'{focus} peak', s['peakFull']), ('last', s['lastFull'])):
            if not rec or id(rec[1]) in seen:
                continue
            seen.add(id(rec[1]))
            t, o, a = rec
            out.append(f"  {label} full sample {t}: adapter {a.get('name', '?')}: local resident "
                       f"{a.get('localResident', 0) / MB:.0f} MB of {a.get('localLimit', 0) / MB:.0f}, charged to processes "
                       f"{a.get('chargedLocal', 0) / MB:.0f}, uncharged {a.get('uncharged', 0) / MB:.0f} MB")
            out += table(a, top)
        u = s['uncharged']
        if u:
            out.append(f"  uncharged resident over the file: min {min(u):.0f}, median {statistics.median(u):.0f}, "
                       f"max {max(u):.0f} MB; adapter local resident {min(s['resident']):.0f}..{max(s['resident']):.0f} MB")
    f = s['focus']
    if f:
        lo = min(f, key=lambda r: r[3])
        out.append(f"  {focus}: usage max {max(r[2] for r in f):.0f} MB, budget min {min(r[1] for r in f):.0f} MB, "
                   f"headroom (budget - usage) min {lo[3]:.0f} MB at {lo[0]}; under 1 GB {seconds_below(f, 1024):.0f} s, "
                   f"over the budget {seconds_below(f, 0):.0f} s ({len(f)} samples)")
    else:
        out.append(f'  {focus}: not in any sample')
    return '\n'.join(out), s


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('file')
    ap.add_argument('--focus', default='DCS.exe')
    ap.add_argument('--top', type=int, default=12)
    ap.add_argument('--json', action='store_true', help='the summary numbers as JSON instead of text')
    o = ap.parse_args(argv)
    text, s = report(o.file, o.focus, o.top)
    if o.json:
        u = s['uncharged']
        f = s['focus']
        print(json.dumps({'samples': s['samples'], 'full': s['full'],
                          'unchargedMb': {'min': min(u), 'median': statistics.median(u), 'max': max(u)} if u else None,
                          'focusMinHeadroomMb': min(r[3] for r in f) if f else None,
                          'focusSecUnder1Gb': seconds_below(f, 1024) if f else None,
                          'focusSecOverBudget': seconds_below(f, 0) if f else None}, indent=1))
    else:
        print(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
