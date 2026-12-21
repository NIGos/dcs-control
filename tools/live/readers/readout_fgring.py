r"""readout_fgring.py: OFXR 0258, `[ofxr] private_ring_textures` 0 / 1 (read at session start), fixed 2X on the F-4E ramp: video memory, and that nothing else moved.

  py -3 -I readout_fgring.py --run <round> [--first <round that holds the start at 0>]
  py -3 -I readout_fgring.py --usable --run <round>       (exit 0 when that round's fgoffset start can stand for the start at 0)
  py -3 -I readout_fgring.py --log <ofxr flight log>      (the numbers of one log)

Writes <round>\readout-fgring.md / .json. Exit 0 for any verdict, 2 on bad arguments.

PRE-REGISTERED (written 2026-12-21, before any flight of this item; MEASUREMENTS.md #q-new-dev-ofxr-native-vram and PIPELINE.md, F1, with numbers where they had none).
The start at 1 is fly-r12-fgring.ps1's 'ring1'. The start at 0 is the same night's 'fgn' of fly-r12-fgoffset.ps1: the same package, mission, profile, key press and
instruments (`[diagnostics] vram_registry=1` in both), about 6 min at fixed 2X; its key release_offset_unfit touches when a frame is released, no memory, and what
hangs on timing (refused, late, GPU) is read there only while it is 0. Without that start fly-r12-fgring.ps1 flies 'ring0' itself.
Window: from 60 s after the frame generation key came to 2x (adaptive_switch 228 a=3) to the log's last live_settings 237 (both flights end their part with one).
  counted  the registry's live bytes, MB (vram_status 24, b), median; process: the process's own usage, MB (its a), reported
  refused  pairs and primes refused as busy, a minute (synthesis_busy result=1)
  late     share of the submissions over 2 ms late, % (submission_timing result=1: real and first synthetic)
  gpu      GPU time of a pair's synthesis, ms (synthesis_gpu_span), means of 20 s; the difference with its 95 % interval (Welch)
2026-12-22, before any flight: the start at 1 is 3 min at 2X, so a window of 110 s is enough (150 before).
INVALID: a side under 110 s of window or 6 summaries, not at 2x, or no foveated_mode 7 at 1 (the key did nothing).
NO-GO: refused more than 1.5 times the start at 0 plus 1 a minute; late more than 1 point above it; or a foveated_mode 8 or 9 (a copy, or a frame that could not be
copied) later than 10 s after the first 7, outside 10 s around a scene change.
GO: counted 200 MB or more lower and the interval of gpu reaches 0 or lies below it. Else NOT RESOLVED. Two starts, one each: the memory is a count and repeats, the
three rates only catch a gross fault.
"""
import argparse, glob, json, math, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bgrule  # noqa: E402,F401
import readout_fgoffset as fo  # noqa: E402

ITEM = 'fgring'
OPS = ('live_settings', 'adaptive_switch', 'vram_status', 'synthesis_busy', 'submission_timing', 'synthesis_gpu_span', 'foveated_mode', 'scene_change')
WANT = re.compile(r' op=(?:%s) ' % '|'.join(OPS))
MB = 1048576.0


def read_log(path):
    prev = re.sub(r'\.log$', '.prev.log', path)
    ev = []
    for p in ([prev] if os.path.exists(prev) else []) + [path]:
        with open(p, encoding='utf-8', errors='replace') as fh:
            ev += fo.events((l for l in fh if WANT.search(l)), OPS)
    return sorted(ev, key=lambda e: e[0])


def numbers(ev):
    """The numbers of one start, or a dict with only 'why'."""
    two = [e for e in ev if e[2] == 'adaptive_switch' and e[3] == 228]
    unfit = [(e[0], e[4]) for e in ev if e[2] == 'live_settings' and e[3] == 237]
    if not two or two[-1][4] != 3 or not unfit:
        return dict(why='the frame generation key did not come to 2x' if not two or two[-1][4] != 3 else 'no write that ends the part')
    t0, t1 = two[-1][0] + 60000.0, unfit[-1][0]
    if t1 - t0 < 110000:
        return dict(why='only %.0f s at 2x behind the first minute' % max(0.0, (t1 - t0) / 1000))
    def zero(t):                                     # inside, release_offset_unfit at 0 for 4 s or more
        last = [x for x in unfit if x[0] <= t]
        return t0 <= t < t1 and (not last or (last[-1][1] == 0 and t - last[-1][0] >= 4000))
    mem = [e for e in ev if e[2] == 'vram_status' and e[3] == 24 and t0 <= e[0] < t1]
    if len(mem) < 6:
        return dict(why='%d summaries of the registry (6 wanted)' % len(mem))
    sub = [e for e in ev if e[2] == 'submission_timing' and e[3] == 1 and zero(e[0])]
    n = sum((e[4] & 0xFFFF) + (e[4] >> 16 & 0xFFFF) for e in sub)
    late = sum((e[5] & 0xFFFF) + (e[5] >> 16 & 0xFFFF) for e in sub)
    chunk = {}
    for e in ev:
        if e[2] == 'synthesis_gpu_span' and e[3] > 0 and zero(e[0]):
            chunk.setdefault(int((e[0] - t0) // 20000), []).append(e[3] / 1000.0)
    ring = [e[0] for e in ev if e[2] == 'foveated_mode' and e[3] == 7]
    sc = [(e[0] - e[3] - 10000, e[0] + 10000) for e in ev if e[2] == 'scene_change']
    bad = [e for e in ev if e[2] == 'foveated_mode' and e[3] in (8, 9) and ring and e[0] > ring[0] + 10000 and not any(a <= e[0] <= b for a, b in sc)]
    return dict(why='', seconds=(t1 - t0) / 1000, counted=statistics.median(e[5] / MB for e in mem), process=statistics.median(e[4] & 0xFFFFFFFF for e in mem),
                refused=60.0 * sum(1 for e in ev if e[2] == 'synthesis_busy' and e[3] == 1 and zero(e[0])) / max(1, len(sub)),
                late=100.0 * late / max(1, n), gpu=[statistics.fmean(v) for _, v in sorted(chunk.items()) if len(v) >= 100], textures=len(ring), copies=len(bad))


def gpu_diff(a, b):
    """b - a: (mean, lower, upper) with a 95 % interval, or None."""
    if len(a) < 3 or len(b) < 3:
        return None
    va, vb = statistics.variance(a) / len(a), statistics.variance(b) / len(b)
    d, se = statistics.fmean(b) - statistics.fmean(a), math.sqrt(va + vb)
    df = (va + vb) ** 2 / (va ** 2 / (len(a) - 1) + vb ** 2 / (len(b) - 1)) if se else 99.0
    t = 1.96 + 2.4 / df + 3.0 / df ** 2 + 6.0 / df ** 3     # t(0.975), never below the table's from df = 2 on
    return d, d - t * se, d + t * se


def judge(zero, one):
    for n, x in (('0', zero), ('1', one)):
        if x is None or x.get('why'):
            return 'INVALID', 'the start at %s: %s' % (n, 'no log' if x is None else x['why']), None
    if not one['textures']:
        return 'INVALID', 'no foveated_mode 7 in the start at 1: the key did nothing', None
    d = gpu_diff(zero['gpu'], one['gpu'])
    why = 'video memory counted %.0f MB at 0, %.0f at 1 (%+.0f); process %+.0f; refused %.1f and %.1f a minute; late %.2f and %.2f %%; synthesis %s' % (
        zero['counted'], one['counted'], one['counted'] - zero['counted'], one['process'] - zero['process'], zero['refused'], one['refused'], zero['late'], one['late'],
        'not timed' if d is None else '%+.3f ms GPU [%+.3f, %+.3f]' % d)
    bad = []
    if one['refused'] > 1.5 * zero['refused'] + 1:
        bad.append('more refused pairs')
    if one['late'] > zero['late'] + 1:
        bad.append('more late images')
    if one['copies']:
        bad.append('%d copies for frames not composed, or failed, in flight' % one['copies'])
    if bad:
        return 'NO-GO', ', '.join(bad) + '; ' + why, d
    return ('GO' if zero['counted'] - one['counted'] >= 200 and d is not None and d[1] <= 0 else 'NOT RESOLVED'), why, d


def start(run, names):
    """The numbers of the newest arm of one of these names in a round, or None."""
    for n in names:
        for arm in sorted(glob.glob(os.path.join(run, 'rig', n + '_*')), reverse=True):
            logs = [p for p in glob.glob(os.path.join(arm, 'ofxr-bridge-flight-*.log')) if not p.endswith('.prev.log')]
            if logs:
                return numbers(read_log(max(logs, key=os.path.getsize)))
    return None


ZERO, ONE = ('fgring_ring0', 'fgoffset_fgn'), ('fgring_ring1',)


def main(argv=None):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run')
    ap.add_argument('--first', default='')
    ap.add_argument('--log')
    ap.add_argument('--usable', action='store_true')
    a = ap.parse_args(argv)
    if a.log:
        print(numbers(read_log(a.log)))
        return 0
    if not a.run or not os.path.isdir(a.run):
        print('--run <round> or --log <file> is needed')
        return 2
    zero = start(a.run, ZERO) or (start(a.first, ZERO) if a.first else None)
    if a.usable:
        print('usable' if zero and not zero['why'] else 'not usable: ' + (zero['why'] if zero else 'no log'))
        return 0 if zero and not zero['why'] else 1
    one = start(a.run, ONE)
    v, why, d = judge(zero, one)
    md = [f'# readout {ITEM}: {v}', '', why, '', f'start at 0: {zero}', '', f'start at 1: {one}']
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=ITEM, verdict=v, why=why, zero=zero, one=one, gpu=d), fh, indent=1)
    print('\n'.join(md))
    print(f'VERDICT {ITEM}: {v}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
