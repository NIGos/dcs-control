"""G1 (VRAM audit 2026-12-07): what the video memory manager holds, from an etwcap.ps1 -Profile vidmm capture
(Microsoft-Windows-DxgKrnl keywords Base|Resource|Memory, level 5, with a rundown at start and stop).

  py -3 -I vidmm.py <dump.txt> [--top 15] [--size-field Size,AllocationSize,...]

The dump is xperf's dumper text (etwcap.ps1 -ExportOnly). For every DxgKrnl event: count by name; events that carry
a size field (default names: Size, AllocationSize, SizeInBytes, AllocSize, Bytes, CommitSize) are summed by event and
by process, separately for the rundown (win:DC_Start / DC_Stop: what existed when the trace began / ended) and for the
live events (what was created, freed, evicted or paged during the capture). The rundown's allocations by process
answer G1's question (who owns the resident memory that DXGI charges to nobody: rows whose process is System or the
driver's own); the live part shows eviction / make-resident traffic. Field names follow the provider's manifest on the
capturing machine: --list-fields prints them for every event name seen, to adjust --size-field.
Standard library only.
"""
import argparse, collections, os, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import etwlib  # noqa: E402

PREFIX = 'Microsoft-Windows-DxgKrnl/'
SIZE_FIELDS = ('Size', 'AllocationSize', 'SizeInBytes', 'AllocSize', 'Bytes', 'CommitSize')
MB = 1048576.0


def kind(name):
    return 'rundown' if ('DC_Start' in name or 'DC_Stop' in name) else 'live'


def load(path, size_fields=SIZE_FIELDS):
    agg = {'count': collections.Counter(), 'bytes': collections.Counter(), 'byProc': collections.Counter(),
           'fields': {}, 'events': 0}
    for e in etwlib.events(path, lambda n: n.startswith(PREFIX)):
        name = e.name[len(PREFIX):]
        agg['events'] += 1
        agg['count'][name] += 1
        agg['fields'].setdefault(name, sorted(e.f.keys()))
        sz = None
        for k in size_fields:
            if k in e.f:
                sz = etwlib.num(e.f[k], None)
                if sz is not None:
                    break
        if sz is None:
            continue
        agg['bytes'][name] += sz
        proc = e.proc or '?'
        agg['byProc'][(kind(name), proc, name)] += sz
    return agg


def report(agg, top=15):
    out = [f"DxgKrnl events: {agg['events']} of {len(agg['count'])} kinds"]
    for name, n in agg['count'].most_common(top):
        b = agg['bytes'].get(name)
        out.append(f"  {name:<58} {n:8d}{'' if b is None else f'  {b / MB:10.1f} MB'}")
    for k in ('rundown', 'live'):
        rows = [(p, n, b) for (kk, p, n), b in agg['byProc'].items() if kk == k]
        if not rows:
            continue
        per = collections.Counter()
        for p, _n, b in rows:
            per[p] += b
        out.append(f"{k} bytes by process (events with a size field):")
        for p, b in per.most_common(top):
            out.append(f"  {p:<40} {b / MB:10.1f} MB")
    if not agg['byProc']:
        out.append('no event with a size field: run with --list-fields and pass the right --size-field')
    return '\n'.join(out)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('dump')
    ap.add_argument('--top', type=int, default=15)
    ap.add_argument('--size-field', default=','.join(SIZE_FIELDS))
    ap.add_argument('--list-fields', action='store_true')
    o = ap.parse_args(argv)
    agg = load(o.dump, tuple(x.strip() for x in o.size_field.split(',') if x.strip()))
    if o.list_fields:
        for n in sorted(agg['fields']):
            print(f"{n}: {', '.join(agg['fields'][n])}")
        return 0
    print(report(agg, o.top))
    return 0


if __name__ == '__main__':
    sys.exit(main())
