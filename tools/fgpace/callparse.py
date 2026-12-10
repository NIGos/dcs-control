# callparse: DCS's own frame calls from an OFXR flight log, for the call-timing replay (callreplay.py).
#
# Usage (as a module): frames, meta = parse(path)
#   frames: one dict per application frame, in the order of its xrEndFrame (the render thread), all times ms on the
#           log's clock:
#     disp     the display time it was told (XrTime ns: app_wait_frame E a = app_end_frame B b)
#     wcall    its xrWaitFrame call (the wait thread; DCS waits one frame ahead: the call follows the xrEndFrame of
#              the frame two before, while the frame before renders)
#     wret     that call's return
#     bentry   its xrBeginFrame entry (render thread), bexit its return
#     eentry   its xrEndFrame entry (the frame is ready), eexit its return
#     down     the layer's downstream end frame inside it (downstream_first_end_frame: begin, end), or None
#     pred     the runtime's predicted display time minus the log clock (internal_wait_frame E: a - ms), ms: the
#              offset between the two timelines, plus the runtime's own lead (one runtime, one value per log)
#   meta: path, period (ms), the render and wait thread ids, gaps (frames whose xrEndFrame came over 250 ms after
#         the one before: a load, a scene change), and the free cadence records (40) as (ms, event, N, lead ms,
#         samples).
# Only the records named above are read; the file is streamed.
import re

RX = re.compile(r'seq=\d+ ms=([\d.]+) tid=(\d+) phase=(\w) op=(\w+) result=(-?\d+) dur_us=(-?\d+) a=(\d+) b=(\d+) c=(\d+)')
WANT = {'app_end_frame', 'app_wait_frame', 'app_begin_frame', 'internal_wait_frame', 'downstream_first_end_frame',
        'adaptive_switch'}
GAP_MS = 250.0


def _s32(v):
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v >= (1 << 31) else v


def parse(path):
    waits = {}          # display -> (call, return, tid)
    open_wait = {}      # tid -> call ms
    begins = []         # (entry, exit) on the render thread, in order
    open_begin = None
    ends = []           # dict per xrEndFrame
    open_end = None
    open_down = None
    preds = []
    period = None
    records40 = []
    render_tid = None
    wait_tids = {}
    with open(path, encoding='utf-8', errors='replace') as fh:
        for line in fh:
            i = line.find(' op=')
            if i < 0:
                continue
            j = line.find(' ', i + 4)
            if line[i + 4:j] not in WANT:
                continue
            m = RX.match(line)
            if not m:
                continue
            ms, tid, ph, op, res, dur, a, b, c = m.groups()
            ms = float(ms); res = int(res); a = int(a); b = int(b); c = int(c)
            if op == 'internal_wait_frame':
                if ph == 'E' and a > 0:
                    preds.append(a / 1e6 - ms)
                    if period is None and b > 0:
                        period = b / 1e6
            elif op == 'app_wait_frame':
                if ph == 'B':
                    open_wait[tid] = ms
                elif ph == 'E' and tid in open_wait:
                    if res == 0 and a > 0:
                        waits[a] = (open_wait[tid], ms, tid)
                        wait_tids[tid] = wait_tids.get(tid, 0) + 1
                    del open_wait[tid]
            elif op == 'app_begin_frame':
                if ph == 'B':
                    open_begin = ms
                elif ph == 'E' and open_begin is not None:
                    begins.append((open_begin, ms, tid))
                    open_begin = None
            elif op == 'app_end_frame':
                if ph == 'B':
                    open_end = {'disp': b, 'eentry': ms, 'tid': tid, 'down': None}
                    render_tid = tid
                elif ph == 'E' and open_end is not None:
                    open_end['eexit'] = ms
                    ends.append(open_end)
                    open_end = None
            elif op == 'downstream_first_end_frame':
                if ph == 'B':
                    open_down = ms
                elif ph == 'E' and open_down is not None and open_end is not None:
                    open_end['down'] = (open_down, ms)
                    open_down = None
            elif op == 'adaptive_switch' and res == 40:
                records40.append((ms, a, b, _s32(c) / 1000.0, (c >> 32) & 0xFFFF))
    # Each xrEndFrame's own xrBeginFrame: the last begin on its thread before it.
    frames = []
    bi = 0
    for e in ends:
        while bi + 1 < len(begins) and begins[bi + 1][0] < e['eentry']:
            bi += 1
        if not begins or begins[bi][0] > e['eentry']:
            continue
        w = waits.get(e['disp'])
        if w is None:
            continue
        f = {'disp': e['disp'], 'wcall': w[0], 'wret': w[1], 'wtid': w[2], 'bentry': begins[bi][0],
             'bexit': begins[bi][1], 'eentry': e['eentry'], 'eexit': e['eexit'], 'down': e['down']}
        if frames and frames[-1]['bentry'] == f['bentry']:
            continue    # two ends behind one begin (a failed frame): keep the first
        frames.append(f)
    preds.sort()
    gaps = [k for k in range(1, len(frames)) if frames[k]['eentry'] - frames[k - 1]['eentry'] > GAP_MS]
    meta = {'path': path, 'period': period, 'render_tid': render_tid,
            'wait_tid': max(wait_tids, key=wait_tids.get) if wait_tids else None,
            'pred': preds[len(preds) // 2] if preds else None, 'gaps': gaps, 'records40': records40}
    return frames, meta
