# copy_gpu: GPU time of OFXR's copies per application frame, from an OFXR flight log written with
# `[diagnostics] logging_enabled=1` and `copy_timers=1` (OFXR patch 0156; a developer key, the app never writes it).
#
# Record (one per application frame and copy kind with finished copies, written at xrEndFrame):
#   op=copy_gpu result=<kind> dur_us=<summed GPU us> a=<copies> b=<bytes> c=<frame | untimed << 40>
# kinds: 0 bridge, 1 history, 2 current, 3 repeat, 4 prime, 5 hud, 6 mask.
# A copy lands in the record of the first xrEndFrame after its fence passed, so a frame's record can hold the copies of
# the frame before; per-frame figures below divide totals by the frames in the window, which is exact over a window.
# The times are upper bounds: a bracket's opening timestamp completes only after the work recorded before it in the
# same list (and queue), so a copy's time can include some of that earlier work's tail.
#
# Usage: py tools\rig\copy_gpu.py <flight log> [--from <s>] [--to <s>] [--json]
import argparse, json, re, sys

KINDS = ['bridge', 'history', 'current', 'repeat', 'prime', 'hud', 'mask']
FRAME_SPAN = 1 << 40
RX = re.compile(r'seq=(\d+) ms=([\d.]+) tid=(\d+) phase=(\w) op=copy_gpu result=(\d+) dur_us=(\d+) a=(\d+) b=(\d+) c=(\d+)')


def parse(lines, t0_ms=None, t1_ms=None):
    """Records of the window as dicts: ms, kind, us, copies, bytes, frame, untimed."""
    out = []
    for line in lines:
        if ' op=copy_gpu ' not in line:
            continue
        m = RX.search(line)
        if not m:
            continue
        ms = float(m.group(2))
        if (t0_ms is not None and ms < t0_ms) or (t1_ms is not None and ms > t1_ms):
            continue
        c = int(m.group(9))
        out.append(dict(ms=ms, kind=int(m.group(5)), us=int(m.group(6)), copies=int(m.group(7)),
                        bytes=int(m.group(8)), frame=c % FRAME_SPAN, untimed=c // FRAME_SPAN))
    return out


def pct(values, p):
    if not values:
        return 0.0
    s = sorted(values)
    k = (len(s) - 1) * p / 100.0
    lo = int(k)
    hi = min(lo + 1, len(s) - 1)
    return s[lo] + (s[hi] - s[lo]) * (k - lo)


def summarize(records):
    """Per kind and in all: frames in the window, copies, untimed, GPU us per frame (mean over the window's frames,
    p50/p95/max of the frames that had copies of the kind), MB per frame, GB/s while copying."""
    if not records:
        return dict(frames=0, kinds={}, total=None)
    frames = max(r['frame'] for r in records) - min(r['frame'] for r in records) + 1
    by_kind = {}
    for r in records:
        by_kind.setdefault(r['kind'], []).append(r)
    per_frame_all = {}
    kinds = {}
    for kind, rs in sorted(by_kind.items()):
        us = sum(r['us'] for r in rs)
        nbytes = sum(r['bytes'] for r in rs)
        per_frame = {}
        for r in rs:
            per_frame[r['frame']] = per_frame.get(r['frame'], 0) + r['us']
            per_frame_all[r['frame']] = per_frame_all.get(r['frame'], 0) + r['us']
        vals = list(per_frame.values())
        kinds[KINDS[kind] if kind < len(KINDS) else str(kind)] = dict(
            records=len(rs), copies=sum(r['copies'] for r in rs), untimed=sum(r['untimed'] for r in rs),
            us_per_frame=us / frames, p50_us=pct(vals, 50), p95_us=pct(vals, 95), max_us=max(vals),
            mb_per_frame=nbytes / frames / 1e6, gb_per_s=(nbytes / (us * 1e3)) if us else 0.0)
    vals = list(per_frame_all.values())
    total = dict(us_per_frame=sum(vals) / frames, p50_us=pct(vals, 50), p95_us=pct(vals, 95), max_us=max(vals))
    return dict(frames=frames, kinds=kinds, total=total)


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="GPU time of OFXR's copies per application frame, from copy_gpu records of a flight log.",
        epilog="The times are upper bounds: a bracket's opening timestamp completes only after the work recorded "
               "before it in the same list, so a copy's time can include some of that work's tail.")
    ap.add_argument('log')
    ap.add_argument('--from', dest='t0', type=float, help='window start, s of the log')
    ap.add_argument('--to', dest='t1', type=float, help='window end, s of the log')
    ap.add_argument('--json', action='store_true')
    a = ap.parse_args(argv)
    with open(a.log, encoding='utf-8', errors='replace') as fh:
        recs = parse(fh, None if a.t0 is None else a.t0 * 1000, None if a.t1 is None else a.t1 * 1000)
    s = summarize(recs)
    if a.json:
        print(json.dumps(s, indent=1))
        return 0
    if not recs:
        print('no copy_gpu records (was [diagnostics] copy_timers=1 set, with logging on?)')
        return 1
    print(f"{s['frames']} application frames")
    print(f"{'kind':8} {'copies':>7} {'untimed':>7} {'us/frame':>9} {'p50':>7} {'p95':>7} {'max':>7} {'MB/frame':>9} {'GB/s':>6}")
    for name, k in s['kinds'].items():
        print(f"{name:8} {k['copies']:7d} {k['untimed']:7d} {k['us_per_frame']:9.1f} {k['p50_us']:7.0f} {k['p95_us']:7.0f} "
              f"{k['max_us']:7d} {k['mb_per_frame']:9.1f} {k['gb_per_s']:6.0f}")
    t = s['total']
    print(f"{'all':8} {'':7} {'':7} {t['us_per_frame']:9.1f} {t['p50_us']:7.0f} {t['p95_us']:7.0f} {t['max_us']:7d}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
