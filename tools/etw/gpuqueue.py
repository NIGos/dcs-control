"""G2: who occupies the GPU queues, per frame and per DCS pass (ETW, Microsoft-Windows-DxgKrnl). Read only.

Usage:
  py -3 -I gpuqueue.py <dump.txt> [--passes gap_passes.csv] [--process DCS.exe] [--node N] [--from S] [--to S]
                       [--tsv out.tsv] [--min-attrib 0.9] [--queues]

Input: the dumper text of an etwcap.ps1 -Profile gpuqueue capture (QueuePacket Start/Stop, Context and Device events,
DcsControl-Bench Sync markers). --passes: the payload's pass intervals on the QPC clock, gap_attrib's CSV
"serial,kind,depth,start_qpc_ns,end_qpc_ns" (QPC ns = QPC ticks x 1e9 / QPC frequency; one serial = one frame).

Model (GPUView's, [D] derived): with hardware scheduling the trace gives each command packet's submit time
(QueuePacket Start, in the submitting process) and its completion (QueuePacket Stop), not its GPU start. On one node
(engine) packets run one after the other, so a packet runs from max(its submit, the previous completion on that node)
to its completion. Busy time is split among packets that way; time with no packet running is idle. Packet types 0-3
(render, deferred, system, flip) count; wait / signal packets (4, 5) and the rest hold no engine time, but a packet
cannot start before the wait in front of it on its OWN queue is over, so it runs from the latest of the three: its
submit, the previous completion on the node, the last wait / signal of its queue submitted before it. (Until 2026-12-14 the third
was missing: work submitted behind a fence wait was charged the whole wait, e.g. 76.7 ms/s instead of 32.3 for the frame
generation queue and 145 instead of 3.4 for the copy queue of the flight of 2026-12-08. Engine busy read before that
date is too high wherever queues wait on each other.)
Owners: other processes by name; DCS.exe split by D3D device (the game's D3D11 device, Cheeky's D3D12 device and the
OFXR presenter's run in DCS.exe), labelled "DCS.exe dev<k>" in order of busy time.

Report:
  per node: busy % of the window, per owner ms/s and packets/s, idle %; --queues: the same per queue (context)
  with --passes (on the node with most DCS time, or --node): per pass kind, per frame: pass ms, DCS ms, other owners
  ms, idle ms inside the pass ("waiting": the pass is open but nothing runs), and the same for the time between the
  passes of a frame ("outside the passes")
  verdict lines: "<pass>: tail is <owner>" when a non-DCS owner holds >= 70 % of the pass's non-DCS-busy time
Validity: >= --min-attrib of packet completions matched to a submit, else INVALID; the Sync markers' raw-QPC check.
Exit: 0 ok, 3 INVALID.
"""
import argparse, bisect, collections, csv, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import etwlib

WANT = {'Microsoft-Windows-DxgKrnl/QueuePacket/win:Start', 'Microsoft-Windows-DxgKrnl/QueuePacket/win:Stop',
        'Microsoft-Windows-DxgKrnl/Context/win:DC_Start', 'Microsoft-Windows-DxgKrnl/Context/win:Start',
        'Microsoft-Windows-DxgKrnl/Device/win:DC_Start', 'Microsoft-Windows-DxgKrnl/Device/win:Start',
        'Microsoft-Windows-DxgKrnl/HwQueue/win:DC_Start', 'Microsoft-Windows-DxgKrnl/HwQueue/win:Start',
        'P-DCStart', 'P-Start', 'DcsControl-Bench/Sync/'}
BUSY_TYPES = {0, 1, 2, 3}


def load(path, t0=None, t1=None):
    ctx, dev, pname, hwq = {}, {}, {}, {}
    sub, done = {}, []
    clock = etwlib.Clock()
    for e in etwlib.events(path, WANT):
        clock.see(e)
        n = e.name
        if n.startswith('P-'):
            if e.pid is not None:
                pname[e.pid] = e.proc
            continue
        if n == 'DcsControl-Bench/Sync/':
            q = etwlib.num(e.get('qpc'))
            if q is not None and e.qpc is not None:
                clock.sync.append((e.qpc, q))
            continue
        if e.pid is not None and e.proc and e.pid not in pname:
            pname[e.pid] = e.proc
        if '/HwQueue/' in n:        # hardware scheduling: packets name the DXG hardware queue, not the context
            q = e.get('ParentDxgHwQueue')
            if q and e.get('hContext'):
                hwq[q] = e.get('hContext')
            continue
        if '/Context/' in n:
            h = e.get('hContext')
            if h:
                ctx[h] = (e.get('hDevice'), etwlib.num(e.get('NodeOrdinal'), -1))
            continue
        if '/Device/' in n:
            h = e.get('hDevice')
            if h:
                dev[h] = etwlib.num(e.get('hProcessId'), None)
            continue
        if e.qpc is None:
            continue
        if n.endswith('QueuePacket/win:Start'):
            pt = etwlib.num(e.get('PacketType'))
            if pt is None:          # the wait-packet layouts (hSyncObject / ObjectArray) carry no PacketType
                pt = 4
            sub[(e.get('hContext'), e.get('SubmitSequence'))] = (e.qpc, e.pid, pt)
        else:
            done.append((e.get('hContext'), e.get('SubmitSequence'), e.qpc, etwlib.num(e.get('PacketType'))))
    for q, c in hwq.items():
        if q not in ctx and c in ctx:
            ctx[q] = ctx[c]
    return ctx, dev, pname, sub, done, clock


def engine_runs(ctx, dev, sub, done):
    """(runs, matched): runs = {node: [(start, end, pid, queue, submit)] by completion}, in QPC ticks; see Model."""
    pk, matched = collections.defaultdict(list), 0
    for h, seq, end, pt in done:
        s = sub.get((h, seq))
        if not s:
            continue
        matched += 1
        pid = s[1]
        if pid is None or pid <= 0:
            pid = dev.get(ctx.get(h, (None,))[0])
        pk[ctx.get(h, (None, -1))[1]].append((end, s[0], pid, h, s[2]))
    runs = {}
    for node in sorted(pk):
        last, gate, rr = None, collections.defaultdict(list), []
        for end, s, pid, h, kind in sorted(pk[node], key=lambda p: p[0]):
            if kind not in BUSY_TYPES:      # neither occupies nor frees the engine: it holds back its own queue
                gate[h].append((s, end))
                continue
            # only the waits in FRONT of it, and all of them: a later wait can be over before this packet is
            front = [e for q, e in gate[h] if q <= s]
            gate[h] = [w for w in gate[h] if w[0] > s]
            st = max([s] + front + ([] if last is None else [last]))
            last = end if last is None else max(last, end)
            if st < end:
                rr.append((st, end, pid, h, s))
        if rr:
            runs[node] = rr
    return runs, matched


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('dump')
    ap.add_argument('--passes')
    ap.add_argument('--process', default='DCS.exe')
    ap.add_argument('--node', type=int)
    ap.add_argument('--from', dest='t0', type=float, help='seconds since the first packet')
    ap.add_argument('--to', dest='t1', type=float)
    ap.add_argument('--tsv')
    ap.add_argument('--min-attrib', type=float, default=0.9)
    ap.add_argument('--queues', action='store_true', help='one more row per queue (context)')
    o = ap.parse_args(argv)
    ctx, dev, pname, sub, done, clock = load(o.dump)
    f = clock.freq() or 1e7
    n_sync, sync_med, sync_max = clock.sync_check()
    print(f'== {o.dump}: QPC {f / 1e6:g} MHz; {len(sub)} submits, {len(done)} completions, {len(ctx)} contexts, '
          f'{len(dev)} devices')
    if n_sync:
        print(f'  clock: {n_sync} Sync markers, event QPC - writer QPC median {sync_med:.3f} ms, max {sync_max:.3f} ms'
              + ('' if sync_max < 5 else '  (> 5 ms: the raw timestamps are not the QPC; pass alignment unsafe)'))
    model, matched = engine_runs(ctx, dev, sub, done)
    if not done or matched < o.min_attrib * len(done):
        print(f'INVALID: {matched} of {len(done)} completions matched to a submit (minimum {o.min_attrib:.0%})')
        return 3
    if not model:
        print('INVALID: no render packet with both ends'); return 3
    q0 = min(r[4] for rr in model.values() for r in rr)
    lo = q0 + (o.t0 or 0) * f
    hi = q0 + o.t1 * f if o.t1 else max(r[1] for rr in model.values() for r in rr)
    runs = collections.defaultdict(list)   # node -> [(start, end, owner)]
    queue_of = {}                          # (node, start, end) -> queue
    dcs_pids = {pid for pid, nm in pname.items() if nm and nm.lower() == o.process.lower()}
    devbusy = collections.Counter()
    for node, rr in model.items():
        for st, e, pid, h, _ in rr:
            owner = pname.get(pid, f'pid {pid}')
            if pid in dcs_pids:
                owner = ('dev', ctx.get(h, (None,))[0])
                devbusy[owner] += e - st
            runs[node].append((st, e, owner))
            queue_of[(node, st, e)] = h
    order = {k: i + 1 for i, (k, _) in enumerate(devbusy.most_common())}

    def label(ow):
        return f'{o.process} dev{order.get(ow, 0)}' if isinstance(ow, tuple) else ow

    def clip(a, b):
        return max(0.0, min(b, hi) - max(a, lo))
    span = (hi - lo) / f
    rows = []
    print(f'  window {span:.3f} s')
    for node, rr in runs.items():
        by = collections.Counter(); cnt = collections.Counter(); qby = collections.Counter(); qcnt = collections.Counter()
        for st, e, ow in rr:
            c = clip(st, e)
            if c > 0:
                by[label(ow)] += c; cnt[label(ow)] += 1
                q = (label(ow), queue_of[(node, st, e)]); qby[q] += c; qcnt[q] += 1
        busy = sum(by.values()) / f
        if busy <= 0:
            continue
        print(f'  node {node}: busy {100 * busy / span:.1f} %, idle {100 * (1 - busy / span):.1f} %')
        for ow, t in by.most_common():
            print(f'    {ow:32s} {1000 * t / f / span:8.2f} ms/s  {cnt[ow] / span:8.1f} packets/s')
            rows.append(('node', node, ow, round(1000 * t / f / span, 4), round(cnt[ow] / span, 2)))
            for (who, q), tq in qby.most_common() if o.queues else ():
                if who == ow:
                    print(f'      queue {str(q)[-12:]:24s} {1000 * tq / f / span:8.2f} ms/s  {qcnt[(who, q)] / span:8.1f} packets/s')
                    rows.append(('queue', node, f'{ow} {q}', round(1000 * tq / f / span, 4), round(qcnt[(who, q)] / span, 2)))
    if o.passes:
        node = o.node
        if node is None:
            node = max(runs, key=lambda n: sum(e - s for s, e, ow in runs[n] if isinstance(ow, tuple)))
        rr = sorted(runs.get(node, []))      # non-overlapping on one node: starts and ends both ascend
        ends = [x[1] for x in rr]
        passes = collections.defaultdict(list)    # serial -> [(kind, a, b)]
        with open(o.passes, encoding='utf-8', errors='replace') as fh:
            for r in csv.DictReader(fh):
                try:
                    if int(r['depth']) != 0:
                        continue
                    a = int(r['start_qpc_ns']) * f / 1e9; b = int(r['end_qpc_ns']) * f / 1e9
                except (KeyError, ValueError):
                    continue
                if r['kind'] == 'calibration' or b <= a or a < lo or b > hi:
                    continue
                passes[r['serial']].append((re.sub(r'#\d+$', '', r['kind']), a, b))
        if not passes:
            print(f'INVALID: no pass interval of {o.passes} inside the trace window (clock link?)'); return 3
        acc = collections.defaultdict(lambda: collections.Counter())
        frames = len(passes)

        def occupy(a, b, key):
            acc[key]['_span'] += b - a
            busy = 0.0
            for st, e, ow in rr[bisect.bisect_right(ends, a):]:
                if st >= b:
                    break
                c = min(e, b) - max(st, a)
                if c > 0:
                    acc[key][label(ow)] += c; busy += c
            acc[key]['_idle'] += (b - a) - busy
        for serial, ps in passes.items():
            ps.sort(key=lambda x: x[1])
            for kind, a, b in ps:
                occupy(a, b, kind)
            for (k1, a1, b1), (k2, a2, b2) in zip(ps, ps[1:]):
                if a2 > b1:
                    occupy(b1, a2, '(outside the passes)')
        print(f'  passes on node {node}, {frames} frames, ms per frame:')
        print(f'    {"pass":34s} {"span":>7s} {"DCS":>7s} {"others":>7s} {"idle":>7s}  top other')
        for key, c in sorted(acc.items(), key=lambda kv: -kv[1]['_span']):
            span_ms = 1000 * c['_span'] / f / frames
            dcs = sum(v for k, v in c.items() if k.startswith(o.process)) * 1000 / f / frames
            oth = {k: v * 1000 / f / frames for k, v in c.items() if not k.startswith(o.process) and not k.startswith('_')}
            idle = 1000 * c['_idle'] / f / frames
            top = max(oth.items(), key=lambda kv: kv[1]) if oth else ('-', 0.0)
            print(f'    {key[:34]:34s} {span_ms:7.3f} {dcs:7.3f} {sum(oth.values()):7.3f} {idle:7.3f}  {top[0]} {top[1]:.3f}')
            rows.append(('pass', node, key, round(span_ms, 4), round(dcs, 4), round(sum(oth.values()), 4), round(idle, 4), top[0], round(top[1], 4)))
            nb = sum(oth.values()) + idle
            if nb > 0.05 and top[1] >= 0.7 * nb:
                print(f'    -> {key}: tail is {top[0]} ({top[1]:.3f} of {nb:.3f} ms non-DCS)')
            elif nb > 0.05 and idle >= 0.7 * nb:
                print(f'    -> {key}: tail is idle GPU ({idle:.3f} of {nb:.3f} ms non-DCS): a wait, not another process')
    if o.tsv:
        with open(o.tsv, 'w', encoding='utf-8', newline='') as fh:
            w = csv.writer(fh, delimiter='\t')
            for r in rows:
                w.writerow(r)
    return 0


if __name__ == '__main__':
    sys.exit(main())
