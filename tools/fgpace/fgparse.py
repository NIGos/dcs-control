# fgparse: per-application-frame and per-second evidence from an OFXR flight log, for the cadence model (A2 step 0).
#
# Usage (as a module): frames, seconds, meta = parse(path)
#   frames:  list of dict per DCS frame (in order of its xrEndFrame entry):
#            t      xrEndFrame entry, ms on the log's clock
#            hold   time inside xrEndFrame (the layer's hold included), ms
#            wait   time inside the layer's xrWaitFrame before this frame, ms
#            n      the cadence the frame was handed at xrWaitFrame (1, 2, 3; 0 unknown)
#            cpu    the frame's own time: interval since the previous entry less the holds in between, ms (None first)
#   seconds: list of dict per once-a-second record set (time of adaptive_throughput result=1):
#            t, cpu90, gpu90 (ms, None = no sample), app_gpu90, layer_gpu (ms per app frame), flow (ms),
#            load (process busiest engine, 0..1), sub (dict real/gen1/gen2/repeat), late (same kinds),
#            lv (frames queued at 1X/2/3 and late), miss1 (1X slots missed), vram (process MiB, budget MiB)
#   meta:    period (ms), first/last t, scene gaps (t of xrEndFrame gaps over 250 ms)
# Only the records named above are read; the file is streamed (100 MB logs: ~20 s).
import re

RX = re.compile(r'seq=\d+ ms=([\d.]+) tid=(\d+) phase=(\w) op=(\w+) result=(-?\d+) dur_us=(-?\d+) a=(\d+) b=(\d+) c=(\d+)')
WANT = {'app_end_frame', 'app_wait_frame', 'app_begin_frame', 'adaptive_throughput', 'submission_timing',
        'vram_status', 'internal_wait_frame'}
KINDS = ('real', 'gen1', 'gen2', 'repeat')
SCENE_GAP_MS = 250.0


def _u16(v, k):
    return (v >> (16 * k)) & 0xFFFF


def parse(path):
    frames = []
    seconds = []
    cur = None          # the second being collected (opened by result=1)
    period = None
    wait_dur = 0.0
    wait_n = 0
    begin_dur = 0.0
    end_open = None     # entry time of the xrEndFrame in progress
    pending6 = None     # adaptive_throughput result=6, for the next result=1
    with open(path, encoding='utf-8', errors='replace') as fh:
        for line in fh:
            i = line.find(' op=')
            if i < 0:
                continue
            j = line.find(' ', i + 4)
            op = line[i + 4:j]
            if op not in WANT:
                continue
            m = RX.match(line)
            if not m:
                continue
            ms, tid, ph, op, res, dur, a, b, c = m.groups()
            ms = float(ms); res = int(res); dur = int(dur) / 1000.0; a = int(a); b = int(b); c = int(c)
            if op == 'internal_wait_frame':
                if ph == 'E' and b > 0 and period is None:
                    period = b / 1e6
            elif op == 'app_wait_frame':
                if ph == 'E':
                    wait_dur += dur
                    if period and b > 0:
                        wait_n = int(round(b / 1e6 / period))
            elif op == 'app_begin_frame':
                if ph == 'E':
                    begin_dur += dur
            elif op == 'app_end_frame':
                if ph == 'B':
                    end_open = ms
                elif ph == 'E' and end_open is not None:
                    f = {'t': end_open, 'hold': dur, 'wait': wait_dur, 'begin': begin_dur, 'n': wait_n, 'cpu': None}
                    if frames:
                        p = frames[-1]
                        interval = end_open - p['t']
                        f['iv'] = interval
                        f['cpu'] = max(0.0, interval - p['hold'] - wait_dur - begin_dur)
                    frames.append(f)
                    wait_dur = 0.0; begin_dur = 0.0; end_open = None
            elif op == 'adaptive_throughput':
                if res == 1:
                    cur = {'t': ms, 'cpu90': a / 1000.0 if a else None, 'gpu90': b / 1000.0 if b else None,
                           'limiter': c % 10}
                    if pending6 is not None and abs(ms - pending6[0]) < 50:
                        cur.update(pending6[1])
                    pending6 = None
                    seconds.append(cur)
                elif res == 6:
                    # written a few microseconds before the second's result=1, on the same thread
                    pending6 = (ms, {'lv': {'1': _u16(a, 0), '2': _u16(a, 1), '3': _u16(a, 2), 'late': _u16(a, 3)},
                                     'pred': (b & 0xFFFFFFFF) / 1000.0, 'miss1': _u16(c, 3), 'changes': _u16(c, 0)})
                elif cur is not None and abs(ms - cur['t']) < 50:
                    if res == 2:
                        cur['app_gpu90'] = a / 1000.0 if a else None
                        cur['layer_gpu'] = b / 1000.0
                    elif res == 3:
                        cur['flow'] = a / 1000.0
                    elif res == 5:
                        cur['load'] = a / 1000.0
                        cur['adapter_load'] = b / 1000.0
            elif op == 'submission_timing' and res == 1:
                # once a second on the presenter thread: attach to the latest second (or keep for the next)
                rec = {'t': ms, 'sub': {k: _u16(a, n) for n, k in enumerate(KINDS)},
                       'late': {k: _u16(b, n) for n, k in enumerate(KINDS)}}
                if seconds and 'sub' not in seconds[-1] and abs(ms - seconds[-1]['t']) < 1000:
                    seconds[-1].update(sub=rec['sub'], late=rec['late'])
            elif op == 'vram_status' and res == 1:
                if seconds and 'vram' not in seconds[-1]:
                    seconds[-1]['vram'] = (a & 0xFFFFFFFF, a >> 32, b & 0xFFFFFFFF, b >> 32)
    # The cadence that bounds a frame's own time c_i: its interval (the previous frame's hold plus c_i) is n * P for
    # the n recorded two waits earlier (DCS calls xrWaitFrame for the frame after next right after xrBeginFrame;
    # measured on the pilot's 2026-12-06 flight: 77 % agreement at cadence changes for lag 2, 62 % lag 1, 50 % lag 0).
    raw = [f['n'] for f in frames]
    for k, f in enumerate(frames):
        f['n_wait'] = raw[k]
        f['n'] = raw[k - 2] if k >= 2 else raw[k]
    gaps = [f['t'] for f in frames if f.get('iv', 0) > SCENE_GAP_MS]
    meta = {'period': period, 'first': frames[0]['t'] if frames else None, 'last': frames[-1]['t'] if frames else None,
            'gaps': gaps, 'path': path}
    return frames, seconds, meta
