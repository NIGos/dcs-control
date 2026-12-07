"""REVIEW-2 addition 2: the critical path of DCS's frames from an OFXR flight log (offline). Read only, stdlib.

Usage:  py -3 -I ofxrpath.py <ofxr-bridge-flight-*.log | arm folder> [--from S] [--to S] [--slot 33.333] [--refresh-hz 90]
        [--tsv FILE]

Per application frame (the thread that calls xrEndFrame, i.e. DCS's render thread), from the B/E records:
  period    app_begin_frame(i) -> app_begin_frame(i+1)                         the frame's length on DCS's clock
  work      app_begin_frame E -> app_end_frame B                               DCS's own frame (render thread, layers above OFXR inside)
  end       app_end_frame dur                                                  the time xrEndFrame holds the render thread, split into
    synth     sum of synthesis_pair durations inside it                       (OFXR's generation work on that thread)
    down      downstream_first_end_frame dur. In presenter mode (FG on: internal_* records on another thread) the
              render thread never calls the runtime: this span wraps enqueue_presenter_pair and the presenter-capacity
              wait after it (fork openxr_layer.cpp:21365), i.e. OFXR's pacing hold, and is labelled so. Without a
              presenter thread it is the lower layers' / runtime's xrEndFrame.
    hold      the rest of xrEndFrame                                           (other waits inside OFXR: pair release)
    ofxr      end - synth: all of xrEndFrame that is not synthesis work (the A4 re-check metric)
  gap       app_end_frame E -> app_begin_frame(i+1) B                          (xrWaitFrame on DCS's side and anything else)
  synthgpu  nvidia_gpu_total b inside app_end_frame (us -> ms)                 OFXR's SYNTHESIS GPU time (the generated
            frames' GPU work OFXR times itself), NOT DCS's GPU frame time: DCS's GPU load is in DcsQvCull.log (RT/GPU %)
  told      app_wait_frame b (ns): the predicted display period handed to DCS (33.3 ms at 3X)
Runtime cost in presenter mode: internal_end_frame / internal_wait_frame durations on the presenter thread (median, p90).
Report: medians and p90 of each part, for all frames and for the frames whose work is within --work-band (default
28..31 ms: "a ~30 ms render-thread frame"); how many of those frames end inside one slot (period <= slot + 1 ms) and,
for the ones that do not, which part pushes them over (work + end + gap vs the slot).
Lower-cadence share (review 3, replaces the old "without OFXR's hold" line, which read a mean as if frames would fit):
per FG frame, need = work + synth + gap (presenter mode; without a presenter: work + synth + down + gap), i.e. the frame
without OFXR's pacing hold; lower = the declared period (told, else --slot) less one refresh (--refresh-hz). Printed: the
share of frames with need + margin <= lower at 0, 2 and 3 ms margin. It is a share, not a fit: the hold is how OFXR
quantises a frame to whole refreshes, and DCS's GPU time is not in it (a frame can fit on the CPU side and not on the GPU).
A4 re-check line: among FG frames only (synthesis_pair inside xrEndFrame, synth > 0; menu and loading frames have none),
the share with app_end_frame - synthesis_pair under --hold-under (0.8 ms); pass >= 20 % in a CPU-bound FG scene.
Exit 0, 3 when no frame pairs.
"""
import argparse, collections, os, re, statistics, sys

RX = re.compile(r'^seq=(\d+) ms=([\d.]+) tid=(\d+) phase=([BEI]) op=(\w+) result=(-?\d+) dur_us=(\d+) a=(\d+) b=(\d+) c=(\d+)')


def records(path):
    with open(path, encoding='utf-8', errors='replace') as fh:
        for l in fh:
            m = RX.match(l)
            if m:
                yield (float(m.group(2)), int(m.group(3)), m.group(4), m.group(5), int(m.group(6)), int(m.group(7)),
                       int(m.group(8)), int(m.group(9)), int(m.group(10)))


def pct(xs, q):
    if not xs:
        return float('nan')
    s = sorted(xs)
    return s[min(len(s) - 1, int(q * (len(s) - 1) + 0.5))]


def frames(path, t_from, t_to):
    begins, ends, waits = [], [], []    # begin E times; (B, E, dur, tid); wait records
    inner = []                          # (t, op, dur, b) of synthesis_pair E, downstream_first_end_frame E, nvidia_gpu_total I
    end_tid = None
    open_end = {}
    internal = collections.defaultdict(list)    # op -> [(tid, dur ms)] of internal_end_frame / internal_wait_frame E
    for t, tid, ph, op, res, dur, a, b, c in records(path):
        if op == 'app_begin_frame' and ph == 'E':
            begins.append((t, tid))
        elif op == 'app_end_frame':
            if ph == 'B':
                open_end[tid] = t
            elif ph == 'E' and tid in open_end:
                ends.append((open_end.pop(tid), t, dur / 1000.0, tid)); end_tid = tid
        elif op == 'app_wait_frame' and ph == 'E':
            waits.append((t, dur / 1000.0, b / 1e6))
        elif op in ('synthesis_pair', 'downstream_first_end_frame') and ph == 'E':
            inner.append((t, op, dur / 1000.0, tid))
        elif op == 'nvidia_gpu_total' and ph == 'I':
            inner.append((t, op, b / 1000.0, tid))
        elif op in ('internal_end_frame', 'internal_wait_frame') and ph == 'E' and t_from <= t / 1000.0 <= t_to:
            internal[op].append((tid, dur / 1000.0))
    if end_tid is None:
        return [], {}
    runtime = {op: [d for tid, d in v if tid != end_tid] for op, v in internal.items()}
    runtime = {op: v for op, v in runtime.items() if v}
    bs = [t for t, tid in begins if tid == end_tid]
    out = []
    j = 0
    inner.sort()
    for eb, ee, edur, tid in ends:
        # the begin before this end and the next begin after it
        while j + 1 < len(bs) and bs[j + 1] < eb:
            j += 1
        if j >= len(bs) or bs[j] > eb or j + 1 >= len(bs):
            continue
        b0, b1 = bs[j], bs[j + 1]
        if b1 < ee or not (t_from <= b0 / 1000.0 <= t_to):
            continue
        ins = [x for x in inner if eb <= x[0] <= ee + 0.01 and x[3] == tid]
        synth = sum(x[2] for x in ins if x[1] == 'synthesis_pair')
        down = sum(x[2] for x in ins if x[1] == 'downstream_first_end_frame')
        gpu = sum(x[2] for x in ins if x[1] == 'nvidia_gpu_total')
        told = next((w[2] for w in reversed(waits) if w[0] <= b0), None) if waits else None
        out.append({'t': b0 / 1000.0, 'period': b1 - b0, 'work': eb - b0, 'end': edur, 'synth': synth, 'down': down,
                    'hold': max(0.0, edur - synth - down), 'ofxr': max(0.0, edur - synth), 'gap': b1 - ee,
                    'synthgpu': gpu, 'told': told})
    return out, runtime


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('input')
    ap.add_argument('--from', dest='t_from', type=float, default=0.0)
    ap.add_argument('--to', dest='t_to', type=float, default=1e12)
    ap.add_argument('--slot', type=float, default=1000.0 / 30.0)
    ap.add_argument('--refresh-hz', type=float, default=90.0, help='display refresh, for the lower cadence (told - 1 refresh)')
    ap.add_argument('--work-band', nargs=2, type=float, default=[28.0, 31.0])
    ap.add_argument('--hold-under', type=float, default=0.8, help='A4 re-check: share of frames held in OFXR less than this (ms)')
    ap.add_argument('--tsv', default='')
    o = ap.parse_args(argv)
    path = o.input
    if os.path.isdir(path):
        c = sorted((os.path.getsize(os.path.join(path, n)), n) for n in os.listdir(path) if n.startswith('ofxr-bridge-flight-'))
        if not c:
            print(f'INVALID: no OFXR flight log in {path}'); return 3
        path = os.path.join(path, c[-1][1])
    fr, runtime = frames(path, o.t_from, o.t_to)
    presenter = 'internal_end_frame' in runtime
    if len(fr) < 10:
        print(f'INVALID: {len(fr)} application frames paired in {path}'); return 3
    parts = ['period', 'work', 'end', 'synth', 'down', 'hold', 'ofxr', 'gap', 'synthgpu']
    refresh = 1000.0 / o.refresh_hz

    def need(f):  # the frame without OFXR's pacing hold
        return f['work'] + f['synth'] + f['gap'] + (0.0 if presenter else f['down'])

    def lower_share(sel, title):
        rows = []
        for f in sel:
            declared = f['told'] if f['told'] else o.slot
            n = max(1, round(declared / refresh))
            if n >= 2:
                rows.append((need(f), (n - 1) * refresh))
        if not rows:
            print(f'    {title}: no frame with a lower cadence to compare'); return
        shares = [100.0 * sum(1 for nd, lw in rows if nd + m <= lw) / len(rows) for m in (0.0, 2.0, 3.0)]
        print(f'    {title}: need (work + synth + gap{"" if presenter else " + down"}) fits the next lower cadence '
              f'(declared period - 1 refresh of {refresh:.2f} ms) in {shares[0]:.1f} % / {shares[1]:.1f} % / {shares[2]:.1f} % '
              f'of {len(rows)} frames at 0 / 2 / 3 ms margin (a share, not a fit: no DCS GPU time in it)')
    told = [f['told'] for f in fr if f['told']]
    print(f'== {os.path.basename(path)}: {len(fr)} application frames, {fr[0]["t"]:.0f}..{fr[-1]["t"]:.0f} s; '
          f'told period median {statistics.median(told) if told else float("nan"):.2f} ms; slot {o.slot:.2f} ms')
    if presenter:
        print('  presenter mode (internal_* records on the presenter thread): "down" = OFXR pacing hold (enqueue_presenter_pair '
              '+ presenter-capacity wait), not the runtime; the render thread never calls the runtime')
        for op in ('internal_end_frame', 'internal_wait_frame'):
            if op in runtime:
                v = runtime[op]
                print(f'  runtime on the presenter thread: {op} median {pct(v, 0.5):.3f} ms, p90 {pct(v, 0.9):.3f} ms ({len(v)} calls)')
    else:
        print('  no presenter thread: "down" = the lower layers\' / runtime\'s xrEndFrame on the render thread')

    def table(sel, title):
        print(f'  {title}: {len(sel)} frames')
        print('    ' + ''.join(f'{p:>9s}' for p in parts))
        for lab, q in (('median', 0.5), ('p90', 0.9)):
            print('    ' + ''.join(f'{pct([f[p] for f in sel], q):9.2f}' for p in parts) + f'   {lab}')
    table(fr, 'all frames (ms)')
    print('    synthgpu = OFXR\'s synthesis GPU time (nvidia_gpu_total), not DCS\'s GPU frame time')
    fg = [f for f in fr if f['synth'] > 0.0]
    if fg:
        hu = sum(1 for f in fg if f['ofxr'] < o.hold_under)
        print(f'  A4 re-check (FG frames only, synth > 0): app_end_frame - synthesis_pair < {o.hold_under:g} ms in {hu} of '
              f'{len(fg)} FG frames = {100.0 * hu / len(fg):.1f} % ({len(fr) - len(fg)} frames without synthesis left out; '
              f'pass: >= 20 % in a CPU-bound FG scene)')
        lower_share(fg, 'FG frames')
    else:
        print(f'  A4 re-check (FG frames only, synth > 0): no FG frame among {len(fr)} (no synthesis_pair): not judged')
    lo, hi = o.work_band
    band = [f for f in fr if lo <= f['work'] <= hi]
    if band:
        table(band, f'frames with {lo:g} <= work <= {hi:g} ms')
        inslot = [f for f in band if f['period'] <= o.slot + 1.0]
        over = [f for f in band if f['period'] > o.slot + 1.0]
        print(f'    one slot (period <= {o.slot + 1:.1f} ms): {len(inslot)}; longer: {len(over)} '
              f'({100.0 * len(over) / len(band):.0f} %)')
        if over:
            def share(p):
                return statistics.fmean(f[p] for f in over)
            w, e, g = share('work'), share('end'), share('gap')
            sy = share('synth')
            if presenter:
                print(f'    the longer ones, mean: work {w:.2f} + xrEndFrame {e:.2f} (synth {sy:.2f}, OFXR pacing hold '
                      f'{share("down"):.2f}, other OFXR waits {share("hold"):.2f}) + gap {g:.2f} = {w + e + g:.2f} ms vs slot {o.slot:.2f}')
            else:
                print(f'    the longer ones, mean: work {w:.2f} + xrEndFrame {e:.2f} (synth {sy:.2f}, downstream '
                      f'{share("down"):.2f}, held in OFXR {share("hold"):.2f}) + gap {g:.2f} = {w + e + g:.2f} ms vs slot {o.slot:.2f}')
            print(f'    -> over the slot by {w + e + g - o.slot:+.2f} ms (mean)')
            lower_share([f for f in over if f['synth'] > 0.0], 'the longer FG ones')
    if o.tsv:
        with open(o.tsv, 'w', encoding='utf-8') as fh:
            fh.write('t\t' + '\t'.join(parts) + '\n')
            for f in fr:
                fh.write(f'{f["t"]:.3f}\t' + '\t'.join(f'{f[p]:.3f}' for p in parts) + '\n')
    return 0


if __name__ == '__main__':
    sys.exit(main())
