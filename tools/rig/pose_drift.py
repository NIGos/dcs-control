# pose_drift: how far each image OFXR hands to the runtime is from the head pose the runtime predicts for its display
# time, by its place in the frame-generation pair, from an OFXR flight log written with `[diagnostics]
# logging_enabled=1` and `pose_drift=1` (OFXR patch 0224; a developer key, the app never writes it). GitHub #64.
#
# Hypothesis under test (the "compositor sawtooth"): every image of a pair is submitted with its real frame's render
# pose, so the compositor's reprojection (predicted head at display time minus submitted pose) drags head-locked
# symbols with the world: a synthetic shown k refreshes before its real frame's display time is off by about
# head speed x k / refresh, the real frame by about nothing. At 2X the synthetic is k = 1; at 3X the first synthetic
# k = 2, the second k = 1.
#
# Records (op=pose_drift, one set per 10 s of display time, written by the submitting thread):
#   result=0-3 the place (0 real, 1 first synthetic, 2 second synthetic, 3 repeat): dur_us= samples;
#     a= mean | p90 << 32, b= max | expected mean << 32 (micro-degrees; expected = the head speed between successive
#     predicted poses x |rendered - shown display time|); c= mean rendered - shown display time (us, int32) | window
#     number << 32. A place without samples writes nothing.
#   result=8 the window: dur_us= its span (display time, us); a= mean | p90 << 32, b= max | samples << 32 (head
#     speed, milli-degrees per second); c= failed locates | window number << 32.
#   result=9 once per session: a= the view configuration, b= views located, c= the projection's views.
# The angle is the first projection layer's first view (left eye, or left periphery under foveated layers) against
# the runtime's xrLocateViews for the same view at the image's display time.
#
# Pre-registered rule (written 2026-12-11, before any flight with the key; Retest queue Q40). A window qualifies when
# its head speed mean is >= 10 deg/s, its first synthetic has >= 100 samples and its locate failures are <= 10 % of
# its samples. Per qualifying window: ratio = first synthetic mean angle / its mean expected angle; real share = real
# mean angle / first synthetic mean angle. Over the qualifying windows (medians):
#   CONFIRMED     >= 3 windows, ratio in [0.7, 1.3], real share <= 0.3 and the first synthetic's mean offset >= half
#                 a refresh (its pose is from a later display time than the one it is shown at);
#   REJECTED      >= 3 windows and real share >= 0.67 (the synthetics drift no more than the real frames: no sawtooth
#                 from the submitted pose);
#   NOT RESOLVED  >= 3 windows, neither of the above;
#   NO DATA       fewer than 3 qualifying windows (no pose_drift records, too little head motion, or too many failed
#                 locates).
# 2X and 3X windows are also reported apart: 3X = second synthetic samples >= half the first's, 2X = at most a tenth.
#
# Usage: py tools\rig\pose_drift.py <flight log> [--from <s>] [--to <s>] [--json]
import argparse, json, math, re, statistics, sys

PLACES = ['real', 'synthetic 1', 'synthetic 2', 'repeat']
SPEED = 8
START = 9
LO32 = 0xFFFFFFFF
RX = re.compile(r'seq=(\d+) ms=([\d.]+) tid=(\d+) phase=(\w) op=pose_drift result=(\d+) dur_us=(\d+) a=(\d+) b=(\d+) '
                r'c=(\d+)')

MIN_SPEED = 10.0
MIN_SAMPLES = 100
MAX_FAIL_SHARE = 0.10
MIN_WINDOWS = 3
RATIO_LO, RATIO_HI = 0.7, 1.3
REAL_SHARE_CONFIRM = 0.3
REAL_SHARE_REJECT = 0.67


def int32(value):
    value &= LO32
    return value - (1 << 32) if value >= (1 << 31) else value


def parse(lines, t0_ms=None, t1_ms=None):
    """Windows (dicts keyed by window number) and session starts. A window holds its places (mean, p90, max,
    expected in degrees, offset in ms, samples), its head speed (deg/s), span, failures and log time."""
    windows, starts = {}, []
    for line in lines:
        if ' op=pose_drift ' not in line:
            continue
        m = RX.search(line)
        if not m:
            continue
        ms = float(m.group(2))
        if (t0_ms is not None and ms < t0_ms) or (t1_ms is not None and ms > t1_ms):
            continue
        result, dur, a, b, c = (int(m.group(i)) for i in range(5, 10))
        if result > START:  # planning / helmet records are not Q42 windows
            continue
        if result == START:
            starts.append(dict(ms=ms, view_configuration=a, located=b, views=c))
            continue
        number = c >> 32
        # A new session restarts the numbering: key by (session index, number).
        key = (len(starts), number)
        w = windows.setdefault(key, dict(number=number, session=len(starts), ms=ms, places={}, speed=None))
        if result == SPEED:
            w['speed'] = dict(mean=(a & LO32) / 1e3, p90=(a >> 32) / 1e3, max=(b & LO32) / 1e3, samples=b >> 32)
            w['span_s'] = dur / 1e6
            w['failures'] = c & LO32
        elif 0 <= result <= 3:
            w['places'][result] = dict(samples=dur, mean=(a & LO32) / 1e6, p90=(a >> 32) / 1e6, max=(b & LO32) / 1e6,
                                       expected=(b >> 32) / 1e6, offset_ms=int32(c) / 1e3)
    return [windows[k] for k in sorted(windows)], starts


def mode_of(w):
    s1 = w['places'].get(1, {}).get('samples', 0)
    s2 = w['places'].get(2, {}).get('samples', 0)
    if s1 == 0:
        return 'off'
    if s2 >= 0.5 * s1:
        return '3X'
    if s2 <= 0.1 * s1:
        return '2X'
    return 'mixed'


def refresh_hz(w):
    """Refreshes per second from the window's images (every image is one refresh) and its span."""
    n = sum(p['samples'] for p in w['places'].values())
    span = w.get('span_s') or 0.0
    return (n - 1) / span if n > 1 and span > 0 else 0.0


def judge(w):
    """Per-window figures for the rule, or None when the window does not qualify."""
    sp, s1, r = w.get('speed'), w['places'].get(1), w['places'].get(0)
    if sp is None or s1 is None or r is None:
        return None
    samples = sum(p['samples'] for p in w['places'].values())
    if sp['mean'] < MIN_SPEED or s1['samples'] < MIN_SAMPLES:
        return None
    if samples + w.get('failures', 0) == 0 or w.get('failures', 0) > MAX_FAIL_SHARE * (samples + w.get('failures', 0)):
        return None
    if s1['expected'] <= 0 or s1['mean'] <= 0:
        return None
    hz = refresh_hz(w)
    return dict(ratio=s1['mean'] / s1['expected'], real_share=r['mean'] / s1['mean'],
                offset_periods=s1['offset_ms'] * hz / 1000.0 if hz else 0.0, mode=mode_of(w))


def verdict(windows):
    judged = [j for j in (judge(w) for w in windows) if j is not None]
    out = dict(qualifying=len(judged))
    if len(judged) < MIN_WINDOWS:
        out['verdict'] = 'NO DATA'
        return out
    ratio = statistics.median(j['ratio'] for j in judged)
    share = statistics.median(j['real_share'] for j in judged)
    offset = statistics.median(j['offset_periods'] for j in judged)
    out.update(ratio=ratio, real_share=share, offset_periods=offset)
    if RATIO_LO <= ratio <= RATIO_HI and share <= REAL_SHARE_CONFIRM and offset >= 0.5:
        out['verdict'] = 'CONFIRMED'
    elif share >= REAL_SHARE_REJECT:
        out['verdict'] = 'REJECTED'
    else:
        out['verdict'] = 'NOT RESOLVED'
    for mode in ('2X', '3X'):
        js = [j for j in judged if j['mode'] == mode]
        if js:
            out[mode] = dict(windows=len(js), ratio=statistics.median(j['ratio'] for j in js),
                             real_share=statistics.median(j['real_share'] for j in js))
    return out


def summarize(windows, starts):
    rows = []
    for w in windows:
        hz = refresh_hz(w)
        row = dict(session=w['session'], window=w['number'], log_s=w['ms'] / 1000.0, mode=mode_of(w),
                   refresh_hz=hz, span_s=w.get('span_s'), failures=w.get('failures'), speed=w.get('speed'), places={})
        for p, v in sorted(w['places'].items()):
            k = v['offset_ms'] * hz / 1000.0 if hz else 0.0
            sp = (w.get('speed') or {}).get('mean', 0.0)
            # The hypothesis's angle from the window's mean speed and the place's mean offset in refreshes.
            row['places'][PLACES[p]] = dict(v, offset_refreshes=k, hypothesis=sp * abs(v['offset_ms']) / 1000.0)
        rows.append(row)
    return dict(starts=starts, windows=rows, verdict=verdict(windows))


def unpack_quat(value):
    """0242 canonical quaternion, signed 21-bit xyz in millionths."""
    xyz = [(((value >> shift) & 0x1fffff) ^ 0x100000) - 0x100000 for shift in (0, 21, 42)]
    xyz = [x / 1e6 for x in xyz]
    return (*xyz, math.sqrt(max(0, 1 - sum(x*x for x in xyz))))


def product(a, b):
    x, y, z, w = a
    i, j, k, l = b
    return (w*i + x*l + y*k - z*j, w*j - x*k + y*l + z*i,
            w*k + x*j - y*i + z*l, w*l - x*i - y*j - z*k)


def inv(q):
    return (-q[0], -q[1], -q[2], q[3])


def angle(q):
    return math.degrees(2 * math.atan2(math.hypot(*q[:3]), abs(q[3])))


def helmet(lines, t0=None, t1=None):
    """Right-eye geometric residual on adjacent, matched S/R submissions (at 3X each synthetic with its real frame).
    A model check only. Neither sign nor runtime reprojection is observed."""
    modes, pairs, syns, draws, sources = [], [], [], {}, []
    for line in lines:
        if 'op=presenter_submission ' in line and line.rstrip().endswith(' c=0'):
            syns = []
        if 'op=pose_drift ' not in line:
            continue
        m = RX.search(line)
        if not m:
            continue
        ms = float(m[2])
        if (t0 is not None and ms < t0) or (t1 is not None and ms > t1):
            continue
        result, _, key, value, tag = map(int, m.groups()[4:])
        if result in (START, 11):
            if result == 11:
                modes.append(dict(ms=ms, mode=key, flags=value))
            syns = []
        elif result == 20:  # 0274: where the real pose of the last 10 s of pairs came from
            sources.append(dict(ms=ms, runtime=key & 0xffffff, measured=key >> 24 & 0xffffff, none=value,
                                share=int32(tag) / 1000))
        elif result == 12:
            syns = [s for s in syns if s[0] == key][-1:] + [(key, unpack_quat(value), tag)]
        elif result in (14, 15, 16, 17):
            # Draw records precede handoff, sometimes by several log events.
            # Bound unmatched entries after dropped submissions.
            # c bit 2: the pair's second synthetic (0274).
            draws.setdefault(key, {})[result, tag >> 2 & 1] = (unpack_quat(value), tag)
            if len(draws) > 32:
                del draws[next(iter(draws))]
        elif result == 13:
            drawn = draws.pop(key, {})
            for output, syn in enumerate(syns):
                layers = {layer: v for (layer, second), v in drawn.items() if second == output}
                if not layers or key != syn[0] or (tag >> 32) != (syn[2] >> 32):
                    continue
                ds, dr = syn[1], unpack_quat(value)
                s, r = int32(syn[2]) / 1000, int32(tag) / 1000
                miss = lambda q: angle(product(inv(dr), product(ds, q)))
                mode = (tag >> 32) & 255
                for layer, (lookup, flags) in layers.items():
                    if layer in (14, 15) and 0 < r - s < 50:
                        base = layers.get(layer + 2)
                        baseline = miss(inv(base[0])) if base else None
                        noise = angle(product(ds, inv(base[0]))) if base else None
                        pairs.append(dict(ms=ms, mode=mode, source_time=key, sweep=len(modes),
                                          baseline=baseline, forecast_error=noise, omitted=mode == 5,
                                          relative=bool(syn[2] >> 40 & 1),
                                          output=output + 1, layer='focus' if layer == 15 else 'periphery/stereo',
                                          rotated=bool(flags & 1), current=bool(flags & 2),
                                          synthetic_ms=s, real_ms=r, uncorrected=angle(product(inv(dr), ds)),
                                          residual=None if mode == 5 else miss(inv(lookup)),
                                          opposite=None if mode == 5 else miss(lookup),
                                          real_drag=angle(dr), synthetic_drag=angle(ds)))
            syns = []
    summary = []
    for mode, layer, output in sorted({(p['mode'], p['layer'], p['output']) for p in pairs}):
        rows = [p for p in pairs if (p['mode'], p['layer'], p['output']) == (mode, layer, output)]
        row = dict(mode=mode, layer=layer, synthetic=output, pairs=len(rows), relative=sum(p['relative'] for p in rows),
                   rotated=sum(p['rotated'] for p in rows), current=sum(p['current'] for p in rows))
        for name in ('real_ms', 'synthetic_ms', 'real_drag', 'synthetic_drag', 'residual', 'uncorrected', 'opposite',
                     'baseline', 'forecast_error'):
            values = sorted(p[name] for p in rows if p[name] is not None)
            if not values:
                continue
            row[name] = dict(median=statistics.median(values), p90=values[math.ceil(.9*len(values))-1])
        summary.append(row)
    return dict(switches=modes, sources=sources, summary=summary, pairs=pairs, timing=helmet_timing(pairs, modes))


def helmet_timing(pairs, switches):
    """Q? B only. Pair both right-eye layers and score the same baseline on either setting."""
    grouped = {}
    for p in pairs:
        sweep = p['sweep']
        if not sweep or p['mode'] not in (1, 2):
            continue
        switch = switches[sweep-1]
        if p['mode'] != switch['mode'] or p['ms'] - switch['ms'] < 3000:
            continue
        if not (p['current'] and p['rotated'] and p['baseline'] is not None
                and (p['mode'] == 1 or p['relative']) and 10 <= p['real_ms'] - p['synthetic_ms'] <= 12
                and 0.45 <= p['uncorrected'] <= 0.90):
            continue
        grouped.setdefault((sweep, p['source_time']), {})[p['layer']] = p

    def p90(values):
        return sorted(values)[math.ceil(.9 * len(values))-1] if values else None

    matched = [(sweep, views) for (sweep, _), views in grouped.items() if len(views) == 2]
    error = p90([max(p['forecast_error'] for p in views.values()) for _, views in matched])
    threshold = max(.12, 3 * (error or 0))
    scores = []
    for i, switch in enumerate(switches, 1):
        if switch['mode'] not in (1, 2):
            continue
        rows = [views for sweep, views in matched if sweep == i]
        scored = [views for views in rows if all(p['baseline'] >= threshold for p in views.values())]
        scores.append(dict(sweep=i, mode=switch['mode'], matched=len(rows), scored=len(scored),
                           sufficient=len(scored) >= 100,
                           p90={layer: p90([views[layer]['residual'] for views in scored])
                                for layer in ('focus', 'periphery/stereo')}))
    return dict(forecast_p90=error, threshold_deg=threshold, sweeps=scores)


def helmet_pixels(lines):
    """Counts of changed HDR pixels per run on sampled frames, by mode flags and view."""
    counts = {}
    for line in lines:
        if 'helmet sample frame=' not in line:
            continue
        fields = dict(re.findall(r'(\w+)=(\d+)', line))
        names = ('flags', 'view', 'cut', 'class1', 'outside1', 'class2', 'outside2')
        if not all(k in fields for k in names):
            continue
        key = (int(fields['flags']), int(fields['view']))
        row = counts.setdefault(key, dict(flags=key[0], view=key[1], samples=0))
        row['samples'] += 1
        if 'strip' in fields:
            strip = int(fields['strip'])
            if 0 <= strip < 16:
                row['strip_mask'] = row.get('strip_mask', 0) | (1 << strip)
        for k in names[2:]:
            row[k] = row.get(k, 0) + int(fields[k])
    return list(counts.values())


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="OFXR pose drift per image place (GitHub #64), from pose_drift records of a flight log.",
        epilog="Hypothesis: synthetic k refreshes early ~ head speed x k / refresh, real ~ 0. The rule is in the "
               "file's header (pre-registered).")
    ap.add_argument('log')
    ap.add_argument('--engine', help='DcsQvCull.log (whole file, grouped by flags and view)')
    ap.add_argument('--from', dest='t0', type=float, help='window start, s of the log')
    ap.add_argument('--to', dest='t1', type=float, help='window end, s of the log')
    ap.add_argument('--json', action='store_true')
    a = ap.parse_args(argv)
    with open(a.log, encoding='utf-8', errors='replace') as fh:
        windows, starts = parse(fh, None if a.t0 is None else a.t0 * 1000, None if a.t1 is None else a.t1 * 1000)
        fh.seek(0)
        right = helmet(fh, None if a.t0 is None else a.t0*1000, None if a.t1 is None else a.t1*1000)
    s = summarize(windows, starts)
    s['helmet'] = right
    if a.engine:
        with open(a.engine, encoding='utf-8', errors='replace') as fh:
            right['pixels'] = helmet_pixels(fh)
    if a.json:
        print(json.dumps(s, indent=1))
        return 0
    for entry in right['switches']:
        print('Helmet switch', entry)
    for entry in right['sources']:
        print('Helmet real pose, 10 s (pairs from the runtime / measured turn / none; share the runtime predicted)', entry)
    for row in right['summary']:
        print('Right eye (ms, degrees)', row)
    if right['timing']['sweeps']:
        print('Timing eligibility (degrees)', right['timing'])
    for row in right.get('pixels', []):
        print('Helmet pixels', row)
    if not windows and right['pairs']:
        return 0
    if not windows:
        print('no pose_drift records (was [diagnostics] pose_drift=1 set, with logging on?)')
        return 1
    for st in starts:
        print(f"session at {st['ms'] / 1000:.1f} s: view configuration {st['view_configuration']}, "
              f"{st['located']} views located, {st['views']} submitted")
    print(f"{'log s':>7} {'mode':5} {'Hz':>5} {'deg/s mean':>10} {'p90':>6} {'max':>6} {'fail':>4} | "
          f"{'place':11} {'n':>5} {'mean':>6} {'p90':>6} {'max':>6} {'expect':>6} {'hypo':>6} {'off ms':>7} {'k':>5}")
    for r in s['windows']:
        sp = r['speed'] or dict(mean=0.0, p90=0.0, max=0.0)
        head = (f"{r['log_s']:7.1f} {r['mode']:5} {r['refresh_hz']:5.1f} {sp['mean']:10.1f} {sp['p90']:6.1f} "
                f"{sp['max']:6.1f} {r['failures'] or 0:4d}")
        for i, (name, v) in enumerate(r['places'].items()):
            print(f"{head if i == 0 else ' ' * len(head)} | {name:11} {v['samples']:5d} {v['mean']:6.3f} {v['p90']:6.3f} "
                  f"{v['max']:6.3f} {v['expected']:6.3f} {v['hypothesis']:6.3f} {v['offset_ms']:7.2f} "
                  f"{v['offset_refreshes']:5.2f}")
    v = s['verdict']
    print(f"verdict: {v['verdict']} ({v['qualifying']} qualifying windows" +
          (f"; ratio {v['ratio']:.2f}, real share {v['real_share']:.2f}, offset {v['offset_periods']:.2f} refreshes)"
           if 'ratio' in v else ')'))
    for mode in ('2X', '3X'):
        if mode in v:
            print(f"  {mode}: {v[mode]['windows']} windows, ratio {v[mode]['ratio']:.2f}, "
                  f"real share {v[mode]['real_share']:.2f}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
