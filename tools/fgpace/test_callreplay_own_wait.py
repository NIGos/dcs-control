# test_callreplay_own_wait: OFXR 0222 (free cadence pairs a ready frame with its own wait) on the a2engage start of
# 2026-12-11 11:06 (run 20261211-1025, arm a2engage_a2e_b: free cadence with 0219, LOCKED at 3X, 30.2 fps).
#
# DCS waits for a frame at the session's start that it never ends (every flight log since 2026-12-10, B and C arms:
# at each xrEndFrame the frame's own wait is the second outstanding, not the first). The planner paired readies with
# waits in call order, so from the first frame on every sample ran from the wait before its own: a frame more of the
# game's time (16-19 ms at 3X), the need 76 ms where the frames' own was 60, the lead 90 ms, and N = 3 held.
#
# The fixture (fixtures/a2engage-20261211-1106.calls) is the flight's own calls for 60 s of the locked stretch (the
# render thread's xrBeginFrame / xrEndFrame, the wait thread's xrWaitFrame, in us from the fixture's start) and the
# need the flight's planner logged (record 40 a=7). callreplay.cpp's open loop feeds them to the real planner header
# (net samples, 0219's settings) and prints the need it takes; an independent reckoning here (oracle) takes the
# frames' own spans (each ready from its own wait, net of the layer's calls as LayerTime counts them).
#
#   1. validation: in call order with the start's orphan wait (the layer as flown) the planner gives the flight's
#      logged need (median within 3 ms);
#   2. the check: the planner's need is the frames' own (oracle, median within 1 ms). The layer as flown (call order)
#      FAILS it (the defect); with own_wait (0222) it PASSES.
#
# Usage:
#   py -I test_callreplay_own_wait.py <callreplay.exe built with the 0222 header>
#   py -I test_callreplay_own_wait.py --make <flight log> [<from s> <to s>]   (writes the fixture; 110-170 s)
# Exit 0 when the check fails as flown and passes with own_wait, 1 otherwise.
import math
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
FIXTURE = os.path.join(HERE, 'fixtures', 'a2engage-20261211-1106.calls')
US = 1000
# 0219's settings as the layer sets them (callreplay.FIXED; openxr_layer.cpp), synthesis 1 ms, the pair's three
# synthetics at 3X with slots (record 41) queued ahead of each frame.
END_COST = 1_500_000
WINDOW = 4_000_000_000
SETTLE = 1_000_000_000
QUANTILE = 0.98
MIN_SAMPLES = 45
STALL = 250_000_000
SYNTHESIS = 1_000_000
QUEUED = 3


def make(log, t0_s=110.0, t1_s=170.0):
    import callparse
    import re
    fr, me = callparse.parse(log)
    sel = [f for f in fr if t0_s * 1000 <= f['eentry'] <= t1_s * 1000]
    base = sel[0]['wcall']
    rx = re.compile(r'ms=([\d.]+) .*op=adaptive_switch result=40 dur_us=\d+ a=7 b=\d+ c=(\d+)')
    needs = []
    with open(log, encoding='utf-8', errors='replace') as fh:
        for line in fh:
            if 'result=40' in line and ' a=7 ' in line:
                m = rx.search(line)
                if m and t0_s * 1000 <= float(m.group(1)) <= t1_s * 1000:
                    needs.append((float(m.group(1)) - base, (int(m.group(2)) & 0xFFFF) / 10.0))
    os.makedirs(os.path.dirname(FIXTURE), exist_ok=True)
    with open(FIXTURE, 'w', encoding='utf-8', newline='\n') as fh:
        fh.write('# a2engage 2026-12-11 11:06 (run 20261211-1025, a2engage_a2e_b), OFXR flight log %.0f-%.0f s: DCS\'s own\n'
                 '# calls, us from the first wait: call wcall wret bentry bexit eentry eexit; need <ms> <the flight planner\'s\n'
                 '# need, ms> (record 40 a=7). Written by test_callreplay_own_wait.py --make.\n' % (t0_s, t1_s))
        for t, v in needs:
            fh.write('need %.1f %.1f\n' % (t, v))
        for f in sel:
            fh.write('call ' + ' '.join(str(int(round((f[k] - base) * US))) for k in
                                        ('wcall', 'wret', 'bentry', 'bexit', 'eentry', 'eexit')) + '\n')
    print(f'wrote {FIXTURE}: {len(sel)} frames, {len(needs)} logged needs')


def load():
    calls, needs = [], []
    with open(FIXTURE, encoding='utf-8') as fh:
        for line in fh:
            p = line.split()
            if not p or p[0].startswith('#'):
                continue
            if p[0] == 'need':
                needs.append((float(p[1]), float(p[2])))
            elif p[0] == 'call':
                calls.append(tuple(int(x) * US for x in p[1:7]))
    return calls, needs


def run(exe, calls, own_wait):
    cfg = {'net': 1, 'end_cost': END_COST, 'min_samples': MIN_SAMPLES, 'min_span': 1_000_000_000, 'settle': SETTLE,
           'stall_ratio': 3, 'synthesis': SYNTHESIS, 'slots': 1, 'orphan': 1, 'own_wait': 1 if own_wait else 0,
           'queued': QUEUED, 'level': 2, 'depth': 1}
    text = 'cfg ' + ' '.join(f'{k}={v}' for k, v in cfg.items()) + '\n' + \
        '\n'.join('call ' + ' '.join(str(x) for x in c) for c in calls) + '\n'
    proc = subprocess.run([exe], input=text, capture_output=True, text=True, timeout=300)
    if proc.returncode != 0:
        raise SystemExit(f'{exe} failed ({proc.returncode}): {proc.stderr[:300]}')
    out = []
    for ln in proc.stdout.splitlines():
        p = ln.split()
        if p and p[0] == 'second':
            out.append((int(p[1]), int(p[2]) / 1e6))
    return out


def held(calls, k, a, b):
    """LayerTime::held(a, b, render thread) over the calls recorded before frame k's ready: the render thread's
    xrBeginFrame / xrEndFrame (an end only once it returned), the wait thread's xrWaitFrame within the gaps from an
    end's return to the next begin (or b)."""
    spans = []
    lo = max(0, k - 8)
    for j in range(lo, k + 1):
        wc, wr, be, bx, ee, ex = calls[j]
        if bx <= b:
            spans.append((be, bx))
        if j < k and ex <= b:
            spans.append((ee, ex))
    gaps = []
    for j in range(lo, k):
        ex = calls[j][5]
        nxt = calls[j + 1][2] if calls[j + 1][2] >= ex and calls[j + 1][3] <= b else b
        if ex < b:
            gaps.append((ex, nxt))
    for j in range(lo, min(len(calls), k + 3)):
        wc, wr = calls[j][0], calls[j][1]
        if wr <= b:
            for g0, g1 in gaps:
                spans.append((max(wc, g0), min(wr, g1)))
    tot, at = 0, a
    for s, e in sorted((max(s, a), min(e, b)) for s, e in spans):
        s = max(s, at)
        if e > s:
            tot += e - s
            at = e
    return tot


def oracle(calls, seconds):
    """The frames' own need at each second the planner reported: the q-quantile of the window's samples, each
    ready_{k} - wait_{k-1} (the frame before's own wait) less the layer's calls over the span, plus end_cost per
    xrEndFrame inside it, less the synthesis queued ahead; none from the first `settle`."""
    samples = []
    first = calls[0][4]
    for k in range(1, len(calls)):
        at, frm = calls[k][4], calls[k - 1][1]
        if at - first < SETTLE:
            continue
        ends = sum(1 for j in range(max(0, k - 8), k) if frm < calls[j][4] < at)
        v = at - frm - held(calls, k, frm, at) + ends * END_COST - SYNTHESIS * QUEUED
        if 0 < v <= STALL:
            samples.append((at, v))
    out = []
    for t_ms, _ in seconds:
        t = t_ms * 1_000_000
        w = sorted(v for a, v in samples if a <= t and t - a <= WINDOW)
        if len(w) < MIN_SAMPLES:
            out.append(None)
            continue
        rank = min(len(w), max(1, math.ceil(QUANTILE * len(w))))
        out.append(w[rank - 1] / 1e6)
    return out


def median(xs):
    xs = sorted(xs)
    return xs[len(xs) // 2] if xs else float('nan')


def main(argv):
    if argv and argv[0] == '--make':
        make(argv[1], *(float(x) for x in argv[2:4]))
        return 0
    exe = argv[0]
    calls, needs = load()
    rel_ms = lambda t: t - calls[0][0] / 1e6  # noqa: E731 (fixture times are from the first wait)
    flown = run(exe, calls, False)
    fixed = run(exe, calls, True)
    ok = True
    # 1. validation: as flown, the flight's own need.
    diffs = []
    for t_ms, need in flown:
        near = [v for tn, v in needs if abs(tn - rel_ms(t_ms)) <= 600]
        if near:
            diffs.append(need - near[0])
    med = median([abs(d) for d in diffs])
    print(f'validation: as flown (call order, the start\'s orphan wait) vs the flight\'s logged need: median |diff| '
          f'{med:.2f} ms over {len(diffs)} seconds (flight need median {median([v for _, v in needs]):.1f} ms, '
          f'replayed {median([v for _, v in flown]):.1f} ms)')
    if not (len(diffs) >= 20 and med <= 3.0):
        print('FAIL validation: the open loop does not reproduce the flight')
        ok = False
    # 2. the check: the need is the frames' own.
    verdicts = {}
    for name, got in (('0219 as flown (call order)', flown), ('0222 (own_wait)', fixed)):
        ref = oracle(calls, got)
        d = [g - r for (_, g), r in zip(got, ref) if r is not None]
        m = median([abs(x) for x in d])
        passed = len(d) >= 20 and m <= 1.0
        verdicts[name] = passed
        print(f'{name}: need median {median([g for _, g in got]):.1f} ms, the frames\' own '
              f'{median([r for r in ref if r is not None]):.1f} ms, median |diff| {m:.2f} ms over {len(d)} seconds: '
              f'{"PASS" if passed else "FAIL"}')
    if verdicts['0219 as flown (call order)'] or not verdicts['0222 (own_wait)']:
        ok = False
    print('test_callreplay_own_wait ' + ('passed (fails as flown, passes with 0222)' if ok else 'FAILED'))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
