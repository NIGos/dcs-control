r"""readout_fgring2.py: OFXR 0258 `private_ring_textures` 0 / 1 (read once a session) where the GPU has room: Auto on the F-4E ramp (3X at 30 frames a second), two starts of each value.

  py -3 -I readout_fgring2.py --run <round>        writes readout-fgring2.md / .json; exit 0 for any verdict, 2 on bad arguments
  py -3 -I readout_fgring2.py --log <ofxr log>     the numbers of one log (its last 90 s before the part's end mark)
  py -3 -I readout_fgring2.py --early --arm <run>\early --item fgring2     (the rig's watchdog)

PRE-REGISTERED (written 2026-12-22, before any flight of this item; the starts of 20261222-0530 were seen and do not count here).
Why not fixed 2X: there the GPU is the limit and refusals differ by a factor of 2.6 between stretches at 0 alone (98-252 a minute), so two starts cannot tell the values apart; and
a pair is refused on the same condition at both values (the pair before last still on the GPU).
Four starts, flown 1 0 0 1. Window of a start: the last 90 s before the write of release_offset_unfit=1 that ends its part. The START is the unit.
  counted  the registry's live bytes, MB (vram_status 24 b), median; process its a, reported
  refused  synthesis_busy result=1, a minute;  late  submissions over 2 ms late, % (submission_timing result=1)
  gpu      GPU time of both layers' synthesis for one frame, ms (synthesis_gpu_span; a record written twice counts once), mean
INVALID: a start is missing, has under 80 s, not 29.4 to 30.6 frames a second (Auto tried 2X within the window: its GPU time is another one, seen in
20261222-0530 ring1 80 s before the key), under 6 summaries, or over 2 refused a minute at 0 (no room on the GPU); no foveated_mode 7 at 1.
NO-GO: at 1 refused above 1.5 times that at 0 plus 1 a minute, late more than 1 point above, or a foveated_mode 8 / 9 later than 10 s after the first 7 outside 10 s around a scene change.
GO: counted 200 MB or more lower at 1 in both orders, and the difference of gpu (t, 2 degrees of freedom, one-sided 95 % bounds) has its lower bound at or under 0 AND its
upper bound under +0.5 ms. COSTS GPU: the lower bound is over 0 (a price against memory, the pilot's choice). Else NOT RESOLVED.
AMENDMENT 2026-12-22, 08:25 (before the flight it applies to; no rule changes): round 20261222-0755 ended in a blue screen of the NVIDIA driver while the third start loaded its
mission. Its two whole starts (r1a, r0a) stand; r0b and r1b fly in a round of their own (fly-r12-fgring2b.ps1), and --first names the round with the other two.
Early stop: more than 2 refused a minute in the last 40 s, whatever the value (the scene has no room: another scene is needed).
"""
import argparse, glob, json, math, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bgrule  # noqa: E402,F401
import readout_fgoffset as fo  # noqa: E402

ITEM = 'fgring2'
ARMS = (('r1a', 1), ('r0a', 0), ('r0b', 0), ('r1b', 1))
OPS = ('live_settings', 'vram_status', 'synthesis_busy', 'submission_timing', 'synthesis_gpu_span', 'foveated_mode', 'scene_change', 'app_end_frame')
WANT = re.compile(r' op=(?:%s) ' % '|'.join(OPS))
MB, WINDOW, T2 = 1048576.0, 90000.0, 2.920


def read_log(path):
    with open(path, encoding='utf-8', errors='replace') as fh:
        return sorted(fo.events((l for l in fh if WANT.search(l)), OPS), key=lambda e: e[0])


def numbers(ev):
    end = [e[0] for e in ev if e[2] == 'live_settings' and e[3] == 237 and e[4] == 1]
    if not end:
        return dict(why='no write that ends the part')
    return window(ev, end[-1] - WINDOW, end[-1])


def window(ev, t0, t1):
    w = [e for e in ev if t0 <= e[0] < t1]
    frames = [e[0] for e in w if e[2] == 'app_end_frame' and e[1] == 'B']
    if not frames or frames[-1] - frames[0] < 80000:
        return dict(why='under 80 s of frames in the window')
    mem = [e for e in w if e[2] == 'vram_status' and e[3] == 24]
    if len(mem) < 6:
        return dict(why='%d summaries of the registry (6 wanted)' % len(mem))
    sub = [e for e in w if e[2] == 'submission_timing' and e[3] == 1]
    two = lambda x: (x & 0xFFFF) + (x >> 16 & 0xFFFF)
    span = {}
    for e in w:
        if e[2] == 'synthesis_gpu_span' and e[3] > 0:
            span.setdefault(e[6], set()).add((e[4], e[5]))
    gpu = [sum(b - a for a, b in s) / 1000.0 for s in span.values() if len(s) == 2]
    if len(gpu) < 300:
        return dict(why='%d frames with the GPU time of both layers (300 wanted)' % len(gpu))
    ring = [e[0] for e in ev if e[2] == 'foveated_mode' and e[3] == 7]
    sc = [(e[0] - e[3] - 10000, e[0] + 10000) for e in ev if e[2] == 'scene_change']
    bad = [e for e in ev if e[2] == 'foveated_mode' and e[3] in (8, 9) and ring and e[0] > ring[0] + 10000 and not any(a <= e[0] <= b for a, b in sc)]
    return dict(why='', fps=1000.0 * (len(frames) - 1) / (frames[-1] - frames[0]), counted=statistics.median(e[5] / MB for e in mem), process=statistics.median(e[4] & 0xFFFFFFFF for e in mem),
                refused=60000.0 * sum(1 for e in w if e[2] == 'synthesis_busy' and e[3] == 1) / (t1 - t0), late=100.0 * sum(two(e[5]) for e in sub) / max(1, sum(two(e[4]) for e in sub)),
                gpu=statistics.fmean(gpu), textures=len(ring), copies=len(bad))


def judge(starts):
    """starts: {arm: numbers or None}."""
    for n, v in ARMS:
        x = starts.get(n)
        if not x or x.get('why'):
            return 'INVALID', f'{n}: {x["why"] if x else "no log"}', None
        if not 29.4 <= x['fps'] <= 30.6:
            return 'INVALID', f'{n}: {x["fps"]:.1f} frames a second: not 3X all along', None
        if v and not x['textures']:
            return 'INVALID', f'{n}: no foveated_mode 7: the key did nothing', None
        if not v and x['refused'] > 2:
            return 'INVALID', f'{n}: {x["refused"]:.1f} pairs a minute refused at 0: no room on the GPU', None
    one, zero = [starts[n] for n, v in ARMS if v], [starts[n] for n, v in ARMS if not v]
    m = lambda s, k: statistics.fmean(x[k] for x in s)
    d = m(one, 'gpu') - m(zero, 'gpu')
    h = T2 * math.sqrt(statistics.variance([x['gpu'] for x in one]) / 2 + statistics.variance([x['gpu'] for x in zero]) / 2)
    low = min(zero[0]['counted'] - one[0]['counted'], zero[1]['counted'] - one[1]['counted'])
    say = 'memory counted %.0f MB at 0, %.0f at 1; process %+.0f; refused %.1f and %.1f a minute; late %.2f and %.2f %%; synthesis %+.3f ms GPU a frame [%+.3f, %+.3f]' % (
        m(zero, 'counted'), m(one, 'counted'), m(one, 'process') - m(zero, 'process'), m(zero, 'refused'), m(one, 'refused'), m(zero, 'late'), m(one, 'late'), d, d - h, d + h)
    bad = []
    if m(one, 'refused') > 1.5 * m(zero, 'refused') + 1:
        bad.append('more refused pairs')
    if m(one, 'late') > m(zero, 'late') + 1:
        bad.append('more late images')
    if any(x['copies'] for x in one):
        bad.append('copies for frames not composed, or failed, in flight')
    if bad:
        return 'NO-GO', ', '.join(bad) + '; ' + say, (d, d - h, d + h)
    if d - h > 0:
        return 'COSTS GPU', say, (d, d - h, d + h)
    return ('GO' if low >= 200 and d + h < 0.5 else 'NOT RESOLVED'), say, (d, d - h, d + h)


def early_main(argv):
    import early
    ap = argparse.ArgumentParser()
    ap.add_argument('--early', action='store_true')
    ap.add_argument('--arm', required=True)
    a, _ = ap.parse_known_args(argv)
    logs = sorted(glob.glob(os.path.join(a.arm, 'ofxr-bridge-flight-*.log')), key=os.path.getsize)
    if not logs:
        return early.finish([], ['no OFXR flight log: not judged here'])
    ev = read_log(logs[-1])
    n = sum(1 for e in ev if e[2] == 'synthesis_busy' and e[3] == 1 and e[0] >= ev[-1][0] - 40000)
    r = n * 1.5
    return early.finish([f'{r:.1f} pairs a minute refused in the last 40 s (over 2): no room on the GPU in this scene'] if r > 2 else [], [f'refused {r:.1f} a minute', os.path.basename(logs[-1])])


def main(argv=None):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_main, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run')
    ap.add_argument('--log')
    ap.add_argument('--first')
    a = ap.parse_args(argv)
    if a.log:
        print(numbers(read_log(a.log)))
        return 0
    if not a.run or not os.path.isdir(a.run):
        print('--run <round> or --log <file> is needed')
        return 2
    st = {}
    for n, _ in ARMS:
        home = a.first if a.first and not glob.glob(os.path.join(a.run, 'rig', f'{ITEM}_{n}_*')) else a.run
        logs = [p for d in sorted(glob.glob(os.path.join(home, 'rig', f'{ITEM}_{n}_*')))[-1:] for p in glob.glob(os.path.join(d, 'ofxr-bridge-flight-*.log')) if not p.endswith('.prev.log')]
        st[n] = numbers(read_log(max(logs, key=os.path.getsize))) if logs else None
    v, why, d = judge(st)
    md = [f'# readout {ITEM}: {v}', '', why, ''] + [f'- {n} (key {k}): {st[n]}' for n, k in ARMS]
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=ITEM, verdict=v, why=why, starts=st, gpu=d), fh, indent=1)
    print('\n'.join(md))
    print(f'VERDICT {ITEM}: {v}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
