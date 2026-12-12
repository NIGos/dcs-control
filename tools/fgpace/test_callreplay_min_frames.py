# test_callreplay_min_frames: OFXR 0223 (a planned frame takes two periods at the least: Config::min_frames = 2) on the
# a2engage start of 2026-12-11 20:20 (run 20261211-2020, arm a2engage_a2e_b, package cand-r12c with 0222: NOT RESOLVED,
# 3X 0.41, 2X 0.59, 37.3 fps; GO needs 3X < 0.50 and >= 40 fps).
#
# What held it (the flight log, records 40 a=7 and the presenter's submissions): DCS's own frames took 13-14 ms (W p98
# 17-18 ms in the windows) and every xrEndFrame was released at its told time less 30-31 ms, so the cadence was the
# planner's alone; whenever the lead was under the 2X edge the game ran 2X at 45.0 fps. The planner, though, told a
# frame one period after the one before wherever its lead fell short of that frame's told time plus a period (53 such
# frames): after a frame of 3 the edge is a few ms off, and with the trim given back the lead reaches it. At the deep
# pipeline the presenter re-presents for such a frame (presenter_transition 406): from the second engage on every burst
# of 2 or more repeats (17, 2-7 slots each) came within 300 ms after one, and the five fall-backs came in such bursts.
# Each burst took the trim to its floor (3 ms a lost slot, -10 ms): the lead rose 10-20 ms, frames alternated 2 and 3
# (36 fps) and the trim came back at 0.5 ms a second, until the next N = 1.
#
# The fixture (fixtures/a2engage-20261211-2020.frames) holds the windows' stretch of that start (223-361 s of the
# flight log): the frames as callreplay.py's closed loop takes them (W g bd dw wd e Tg, us), the release lead and the
# layer's floor, the flight's own figures over the same frames, and the repeat bursts with the planner's N = 1 frames
# before them.
#
#   1. the flight: every repeat burst of 2 or more while the planner ran follows a frame of N = 1 (the defect as flown);
#   2. validation: callreplay's closed loop with 0222's settings (min_frames 1) at the display offset S = 12 ms gives the
#      flight's cadence (3X share within 0.10 and fps within 3 of the flight's over the same frames);
#   3. the check (same S, the same frames, the real planner header): with min_frames = 2 no frame takes N = 1, the fps
#      is >= 40, the 3X share < 0.50, late frames per minute no more than 0222's, at most one fall-back. As flown
#      (min_frames 1) the check FAILS; with 0223 it PASSES. S = 8 and 10 are printed beside it (not judged).
#
# The closed loop has no model of the presenter's re-presents for a frame of 1 (its 0222 rows keep N = 1 frames 4-25 %
# of the time where the flight, which paid for each, had 0.4 %): what it shows is the cadence the planner reaches once
# no frame takes 1, not the bursts themselves (those are check 1, from the flight).
#
# Usage:
#   py -I test_callreplay_min_frames.py <callreplay.exe built from this callreplay.cpp (min_frames key)>
#   py -I test_callreplay_min_frames.py --make <flight log> [<from s> <to s>]   (writes the fixture; 223-361 s)
# Exit 0 when the check fails as flown and passes with min_frames = 2, 1 otherwise.
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
FIXTURE = os.path.join(HERE, 'fixtures', 'a2engage-20261211-2020.frames')
US = 1000
S_JUDGED = 12.0
S_SHOWN = (8.0, 10.0)
BURST_MS = 150.0       # repeats closer than this are one burst
BEFORE_MS = 300.0      # an N = 1 frame this long before a burst's first repeat (or 20 ms after) is its cause


def make(log, t0_s=223.0, t1_s=361.0):
    import callparse
    import callreplay as cr
    fr, me = callparse.parse(log)
    c = cr.calibrate(fr, me)
    tg, _ = cr.gpu_times(log, fr, c['P'])
    P = c['P']
    ks = [k for k in range(2, len(fr)) if t0_s * 1000 <= fr[k]['eentry'] <= t1_s * 1000]
    a, b = ks[0], ks[-1] + 1
    lines = cr.frame_inputs(fr, a, b, tg, c['pre_p50'])
    # The flight over the same frames: N from the told display times, fps from the xrEndFrame entries.
    hist = {1: 0, 2: 0, 3: 0}
    n1 = []
    for k in range(a, b):
        n = round((fr[k]['disp'] - fr[k - 1]['disp']) / 1e6 / P)
        if n in hist:
            hist[n] += 1
        if n == 1:
            n1.append(fr[k]['eentry'])
    span = (fr[b - 1]['eentry'] - fr[a]['eentry']) / 1000.0
    fps = (b - a - 1) / span
    tot = sum(hist.values())
    # The planner's active spans (record 40: a=1 active, a=2 fell back) and the presenter's repeats (submission a=0 c=0).
    rx_sub = re.compile(r'ms=([\d.]+) .*op=presenter_submission result=0 dur_us=\d+ a=(\d+) b=\d+ c=(\d+)')
    rx_40 = re.compile(r'ms=([\d.]+) .*op=adaptive_switch result=40 dur_us=\d+ a=(\d+) ')
    reps, events = [], []
    with open(log, encoding='utf-8', errors='replace') as fh:
        for line in fh:
            if 'op=presenter_submission' in line:
                m = rx_sub.search(line)
                if m and m.group(2) == '0' and m.group(3) == '0':
                    reps.append(float(m.group(1)))
            elif 'result=40 ' in line and 'op=adaptive_switch' in line:
                m = rx_40.search(line)
                if m and m.group(2) in ('1', '2'):
                    events.append((float(m.group(1)), int(m.group(2))))
    spans, on = [], None
    for t, e in events:
        if e == 1 and on is None:
            on = t
        elif e == 2 and on is not None:
            spans.append((on, t))
            on = None
    if on is not None:
        spans.append((on, fr[-1]['eentry']))
    second_on = spans[1][0] if len(spans) > 1 else spans[0][0]
    active = lambda t: any(s <= t <= e + 50.0 for s, e in spans)  # noqa: E731 (the fall-back's own burst included)
    n1_all = [fr[k]['eentry'] for k in range(1, len(fr))
              if round((fr[k]['disp'] - fr[k - 1]['disp']) / 1e6 / P) == 1 and active(fr[k]['eentry'])]
    bursts = []
    for t in (t for t in reps if active(t) and second_on <= t <= t1_s * 1000):
        if bursts and t - bursts[-1][-1] < BURST_MS:
            bursts[-1].append(t)
        else:
            bursts.append([t])
    os.makedirs(os.path.dirname(FIXTURE), exist_ok=True)
    with open(FIXTURE, 'w', encoding='utf-8', newline='\n') as fh:
        fh.write('# a2engage 2026-12-11 20:20 (run 20261211-2020, a2engage_a2e_b, cand-r12c with OFXR 0222), flight log '
                 '%.0f-%.0f s.\n# cal P rel e_cap (us): the period, the release lead (told - xrEndFrame return, p50), the '
                 'layer\'s floor in xrEndFrame (p50).\n# flight fps share1 share2 share3: the flight over these frames.\n'
                 '# burst <ms> <repeats> <N=1 frames in the %d ms before>: repeat bursts while the planner ran, from its '
                 'second engage\n# (%.1f s) to the stretch\'s end.\n# frame W g bd dw wd e Tg (us): callreplay.py\'s '
                 'frame lines. Written by test_callreplay_min_frames.py --make.\n'
                 % (t0_s, t1_s, BEFORE_MS, second_on / 1000.0))
        fh.write('cal %d %d %d\n' % (round(P * US), round(c['rel_p50'] * US), round(c['pre_p50'] * US)))
        fh.write('flight %.2f %.3f %.3f %.3f\n' % (fps, hist[1] / tot, hist[2] / tot, hist[3] / tot))
        for bu in bursts:
            near = sum(1 for x in n1_all if bu[0] - BEFORE_MS <= x <= bu[0] + 20.0)
            fh.write('burst %.1f %d %d\n' % (bu[0], len(bu), near))
        for ln in lines:
            fh.write('frame ' + ' '.join(str(int(round(int(x) / US))) for x in ln.split()) + '\n')
    print(f'wrote {FIXTURE}: {b - a} frames, flight {fps:.1f} fps 3X {hist[3] / tot:.2f}, {len(bursts)} bursts, '
          f'{len(n1)} N = 1 frames in the stretch')


def load():
    cal, flight, bursts, frames = None, None, [], []
    with open(FIXTURE, encoding='utf-8') as fh:
        for line in fh:
            p = line.split()
            if not p or p[0].startswith('#'):
                continue
            if p[0] == 'cal':
                cal = [int(x) * US for x in p[1:4]]
            elif p[0] == 'flight':
                flight = [float(x) for x in p[1:5]]
            elif p[0] == 'burst':
                bursts.append((float(p[1]), int(p[2]), int(p[3])))
            elif p[0] == 'frame':
                frames.append(' '.join(str(int(x) * US) for x in p[1:8]))
    return cal, flight, bursts, frames


def replay(exe, cal, frames, s_ms, min_frames):
    import callreplay as cr
    import fgmodel
    MS = cr.MS
    P, rel, e_cap = cal
    base = {'P': P, 'S': int(s_ms * MS), 'Slate': int(s_ms * MS), 'rel': rel, 'tail': int(round(fgmodel.TAIL_MS * MS)),
            'synth': int(round(fgmodel.SYNTH_MS * MS)), 'level': 2}
    cfg = dict(base, **cr.OWN, orphan=1, min_frames=min_frames)
    return cr.summarise(cr.run(exe, cfg, frames), P / MS)


def main(argv):
    if argv and argv[0] == '--make':
        make(argv[1], *(float(x) for x in argv[2:4]))
        return 0
    exe = argv[0]
    cal, flight, bursts, frames = load()
    fps_f, _, _, sh3_f = flight
    ok = True
    # 1. the flight: the bursts follow frames of 1.
    multi = [b for b in bursts if b[1] >= 2]
    caused = [b for b in multi if b[2] > 0]
    single = [b for b in bursts if b[1] == 1]
    print(f'flight: {fps_f:.1f} fps, 3X {sh3_f:.2f}; repeat bursts of 2 or more while the planner ran: {len(multi)}, '
          f'after a frame of N = 1: {len(caused)}; single repeats {len(single)} (after N = 1: '
          f'{sum(1 for b in single if b[2] > 0)})')
    if not multi or len(caused) != len(multi):
        print('FAIL flight: a burst of repeats without a frame of 1 before it')
        ok = False
    # 2. validation and 3. the check.
    rows = {}
    for s in (S_JUDGED,) + S_SHOWN:
        for mf in (1, 2):
            r = replay(exe, cal, frames, s, mf)
            rows[(s, mf)] = r
            print(f'S {s:4.1f} min_frames {mf} ({"0222 as flown" if mf == 1 else "0223"}): fps {r["fps"]:.1f}, '
                  f'1X/2X/3X {r["share"][1]:.2f}/{r["share"][2]:.2f}/{r["share"][3]:.2f}, late/min '
                  f'{r["late_per_min"]:.1f}, fall-backs {r["fallbacks"]}, lead p50 {r["lead_p50"] or 0:.1f} ms'
                  + ('' if s == S_JUDGED else ' (not judged)'))
    flown = rows[(S_JUDGED, 1)]
    if not (abs(flown['share'][3] - sh3_f) <= 0.10 and abs(flown['fps'] - fps_f) <= 3.0):
        print('FAIL validation: the closed loop as flown does not give the flight\'s cadence')
        ok = False

    def passes(r):
        return (r['share'][1] == 0.0 and r['fps'] >= 40.0 and r['share'][3] < 0.50 and r['fallbacks'] <= 1
                and r['late_per_min'] <= flown['late_per_min'])
    v_flown, v_fix = passes(flown), passes(rows[(S_JUDGED, 2)])
    print(f'check (no N = 1, >= 40 fps, 3X < 0.50, late/min <= as flown, <= 1 fall-back) at S {S_JUDGED:.0f} ms: '
          f'as flown {"PASS" if v_flown else "FAIL"}, 0223 {"PASS" if v_fix else "FAIL"}')
    if v_flown or not v_fix:
        ok = False
    print('test_callreplay_min_frames ' + ('passed (fails as flown, passes with 0223)' if ok else 'FAILED'))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
