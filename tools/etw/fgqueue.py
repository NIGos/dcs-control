"""Frame generation on the GPU queues, per real frame: whose milliseconds, and does the synthesis overlap DCS? Read only.

  py -3 -I tools\\etw\\fgqueue.py <dump.txt | capture folder> [--images 2] [--process DCS.exe] [--from S] [--to S]

Input: a 10 s etwcap.ps1 -Profile gpuqueue capture taken while frame generation runs at a FIXED step
(GpuQueueRider in tools\\live\\rig\\flights\\fly-r12-lib.ps1, e.g. fly-r12-fgkeys.ps1 -GpuQueue: 2X on the F-4E
ramp). Engine times by gpuqueue.py's model (fence waits are not work).

Who is who, from the trace alone (DCS.exe's queues):
  DCS = the DCS.exe device with the most 3D time (Quad Views, Cheeky's copies and the engine hooks run inside it)
  OFXR's device = the one whose jobs on another engine (optical flow) fall inside the packet groups of one of its 3D
  queues; that queue = synthesis. Its other 3D queues: helpers = those that work inside those groups (90 % of their
  packets); of the rest the one with the shortest packets = composer (one packet per displayed image) and the others =
  DLSS (Cheeky shares the D3D12 device with OFXR: D3D12 gives a process one device per adapter)
  other DCS.exe devices = the runtime's part inside DCS.exe; other processes by name
A real frame = one cluster of the synthesis queue.

PRE-REGISTERED (2026-12-14, before any capture at 2X; who-is-who corrected 2026-12-15 on the 3X trace, also before any): no GO / NO-GO, it tells where the next work is worth doing.
  NO DATA   no dump, no optical flow, fewer than 50 real frames, or images per real frame off --images by over 0.15
  INVALID   events lost, or under 90 % of completions matched to a submit
  REPORT    otherwise, with these reads:
    packets   synthesis packets per real frame: 4 (two layers) = no marker list (OFXR 0235); 6 = the list is there
    share     Cheeky + synthesis + helpers + composer in ms of the 3D engine. The 3X trace of 2026-12-08 gives
              3.47 + 1.11 + 0.62 + 0.30 an image. Within 15 % of that: STOP, the split of DCS's own device is not worth
              a build; above it: the part that grew is the one to look at
    overlap   DCS's 3D time inside the synthesis (0.03 ms at 3X, capped at 30 fps). 0.5 ms or more: elapsed times of the
              synthesis hold DCS's work, and a millisecond less of DCS does not come back whole
"""
import argparse, bisect, collections, json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gpuqueue

MIN_FRAMES, SPLIT_MS = 50, 5.0
KNOWN = {'cheeky': 3.47, 'synthesis': 1.11, 'helpers': 0.62, 'image': 0.30}


def out(word, why, code):
    print(f'{word}: {why}')
    return code


def clusters(rr, gap):
    """[[run]]: runs (by start) split where the idle time of their own queue exceeds gap."""
    groups = []
    for r in sorted(rr):
        if groups and r[0] - groups[-1][-1][1] <= gap:
            groups[-1].append(r)
        else:
            groups.append([r])
    return groups


def within(groups, t):
    """Does t fall inside one of the groups (from its first packet's start to its last one's end)?"""
    k = bisect.bisect_right(groups, t, key=lambda g: g[0][0]) - 1
    return k >= 0 and t <= groups[k][-1][1]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('dump')
    ap.add_argument('--images', type=float, default=2.0, help='displayed images per real frame the window was flown at')
    ap.add_argument('--process', default='DCS.exe')
    ap.add_argument('--from', dest='t0', type=float)
    ap.add_argument('--to', dest='t1', type=float)
    o = ap.parse_args(argv)
    if os.path.isdir(o.dump):
        st = os.path.join(o.dump, 'status.json')
        if os.path.exists(st):
            s = json.load(open(st, encoding='utf-8-sig'))
            if not s.get('ok'):
                return out('NO DATA', f'the capture failed: {s.get("why")}', 4)
            if s.get('eventsLost'):
                return out('INVALID', f'{s["eventsLost"]} events lost', 3)
            if s.get('eventsLost') is None:
                print('note: the capture does not say whether events were lost; the matched completions are the only check')
        o.dump = os.path.join(o.dump, 'dump.txt')
    if not os.path.exists(o.dump):
        return out('NO DATA', f'no {o.dump} (etwcap.ps1 -ExportOnly <folder> after the flight)', 4)
    ctx, dev, pname, sub, done, clock = gpuqueue.load(o.dump)
    f = clock.freq() or 1e7
    runs, matched = gpuqueue.engine_runs(ctx, dev, sub, done)
    if not runs or matched < 0.9 * len(done):
        return out('INVALID', f'{matched} of {len(done)} completions matched to a submit', 3)
    ms = f / 1000
    first = min(r[4] for rr in runs.values() for r in rr)
    lo = first + (o.t0 or 0) * f
    hi = first + o.t1 * f if o.t1 else max(r[1] for rr in runs.values() for r in rr)
    runs = {n: [r for r in rr if r[0] >= lo and r[1] <= hi] for n, rr in runs.items()}
    dcs = {p for p, n in pname.items() if n and n.lower() == o.process.lower()}
    device = lambda r: ctx.get(r[3], (None,))[0]
    busy = lambda rr: sum(r[1] - r[0] for r in rr) / ms
    three_d = max(runs, key=lambda n: busy(r for r in runs[n] if r[2] in dcs), default=None)
    by_dev = collections.defaultdict(list)
    for r in runs.get(three_d, []):
        if r[2] in dcs:
            by_dev[device(r)].append(r)
    if not by_dev:
        return out('NO DATA', f'no {o.process} packet on a 3D engine', 4)
    game = max(by_dev, key=lambda d: busy(by_dev[d]))
    best = None
    for node, rr in runs.items():
        if node == three_d:
            continue
        for d in {device(r) for r in rr if r[2] in dcs} - {game}:
            jobs = [r for r in rr if device(r) == d]
            queues = collections.defaultdict(list)
            for r in by_dev.get(d, []):
                queues[r[3]].append(r)
            for q, qr in queues.items():
                groups = clusters(qr, SPLIT_MS * ms)
                held = sum(within(groups, r[0]) for r in jobs)
                if held >= 0.8 * len(jobs) and len(jobs) >= MIN_FRAMES:
                    key = (busy(jobs), busy(qr))
                    if best is None or key > best['key']:
                        best = dict(key=key, device=d, queue=q, synth=qr, queues=queues, jobs=jobs, node=node, groups=groups)
    if best is None:
        return out('NO DATA', 'no optical flow beside a synthesis queue: frame generation off in this window?', 4)
    groups = best['groups']
    if len(groups) < MIN_FRAMES + 2:
        return out('NO DATA', f'{len(groups)} real frames in the window (minimum {MIN_FRAMES + 2})', 4)
    # whole frames: from the first packet of the second cluster to that of the last
    a, b = groups[1][0][0], groups[-1][0][0]
    groups = groups[1:-1]
    n = len(groups)
    inside = lambda rr: [r for r in rr if a <= r[0] < b]
    helpers, alone = [], []
    for q, qr in best['queues'].items():
        qr = inside(qr)
        if q == best['queue'] or not qr:
            continue
        if sum(within(groups, r[0]) for r in qr) >= 0.9 * len(qr):
            helpers += qr
        else:
            alone.append(qr)
    steady = sorted((x for x in alone if len(x) >= 0.9 * n), key=lambda x: busy(x) / len(x))
    composer = steady[0] if steady else []
    images = len(composer) / n
    parts = [('DCS device (with Quad Views, Cheeky copies, hooks)', 'game', inside(by_dev[game])),
             ('DLSS (Cheeky)', 'cheeky', [r for x in steady[1:] for r in x]),
             ('OFXR synthesis', 'synthesis', inside(best['synth'])), ('OFXR flow helpers', 'helpers', helpers),
             ('OFXR composer', 'composer', composer),
             ('OFXR device, other', 'rest', [r for x in alone if not any(x is y for y in steady) for r in x]),
             ('other DCS.exe devices (the runtime in DCS.exe)', 'indcs',
              inside(r for d, rr in by_dev.items() if d not in (game, best['device']) for r in rr))]
    others = collections.defaultdict(list)
    for r in inside(runs[three_d]):
        if r[2] not in dcs:
            others[pname.get(r[2], f'pid {r[2]}')].append(r)
    parts += [(name, name, rr) for name, rr in sorted(others.items(), key=lambda kv: -busy(kv[1]))]
    period = (b - a) / ms / n
    total = sum(busy(p[2]) for p in parts) / n
    print(f'== {o.dump}: {n} real frames, period {period:.2f} ms ({1000 / period:.1f} fps), {images:.2f} images per real frame')
    print(f'  3D engine {total:.2f} ms per real frame ({100 * total / period:.1f} %), ms and packets per real frame:')
    share = {}
    for name, key, rr in parts:
        if rr:
            share[key] = busy(rr) / n
            print(f'    {name:52s} {share[key]:7.3f} ms  {len(rr) / n:6.2f} packets')
    flow = inside(best['jobs'])
    print(f'  engine {best["node"]} (optical flow) {busy(flow) / n:.3f} ms, {len(flow) / n:.2f} jobs per real frame')
    game_runs = sorted(by_dev[game])
    ends = [r[1] for r in game_runs]
    spans, over, after = [], [], []
    for g in groups:
        s, e = g[0][0], max(r[1] for r in g)
        spans.append((e - s) / ms)
        k = bisect.bisect_right(ends, s)
        t = 0
        while k < len(game_runs) and game_runs[k][0] < e:
            t += min(e, game_runs[k][1]) - max(s, game_runs[k][0]); k += 1
        over.append(t / ms)
        if k < len(game_runs):
            after.append(max(0, game_runs[k][0] - e) / ms)
    med = lambda v: sorted(v)[len(v) // 2] if v else 0.0
    overlap = sum(over) / n
    print(f'  synthesis from first to last packet: median {med(spans):.3f} ms; DCS inside the synthesis {overlap:.3f} ms; '
          f'then {med(after):.3f} ms to DCS\'s next packet (medians)')
    if abs(images - o.images) > 0.15:
        return out('NO DATA', f'{images:.2f} images per real frame, the window was to be flown at {o.images:g}', 4)
    packets = len(inside(best['synth'])) / n
    want = KNOWN['cheeky'] * ('cheeky' in share) + KNOWN['synthesis'] + KNOWN['helpers'] + KNOWN['image'] * images
    ours = sum(share.get(k, 0.0) for k in ('cheeky', 'synthesis', 'helpers', 'composer'))
    word = 'no marker list' if packets < 4.5 else 'marker list present' if 5.5 < packets < 6.5 else 'not a two-layer pair'
    print(f'REPORT: {packets:.2f} synthesis packets per real frame ({word}); our devices {ours:.2f} ms against {want:.2f} '
          f'expected: {"STOP" if ours <= 1.15 * want else "ABOVE, see the part that grew"}; '
          f'overlap {overlap:.2f} ms: {"DCS runs inside the synthesis" if overlap >= 0.5 else "none that matters"}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
