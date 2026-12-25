r"""readout_ringmem.py: research N, J3 (what=j3: OFXR 0277 composed_ring_textures) and the set J7 + K4 (what=j7k4: OFXR 0278 current_in_place with Quad Views 0046; what=j7: 0278 alone), 0 / 1.

  py -3 -I readout_ringmem.py --run <round> --what j3|j7|j7k4     writes readout-ringmem<what>.md / .json; exit 0 for any verdict, 2 on bad arguments

PRE-REGISTERED (written 2026-12-23, before any flight of these items; the same day shortened, also before any flight). Two starts, flown 1 0; the START is the unit. Two windows a start, 3X
then 2X: the last 30 s before each write of release_offset_unfit=1. Scatter it rests on: the layer's own count of live bytes was the same to the byte in equal starts (round 20261222-0850: 1148.25 /
1148.25 against 667.5 / 667.5 MB), so one start a side decides it. The counts of images do scatter: 30 s are 900 real frames.
  counted    the layer's registry of live bytes, MB (vram_status 24 b), median;  process: DXGI's figure for DCS, reported only
  refused    synthesis_busy result=1 a minute;  late: submissions over 2 ms late, %;  unwritten: presenter_transition 405 per 100 real frames
INVALID: a start or a window missing, under 26 s of frames, not 28.5 to 31.5 real frames a second (another amount of work), under 6 registry summaries; the key's own record
  missing at 1 or there at 0. j3: foveated_mode 11. j7, j7k4: foveated_mode 12 with a=1 (a=0 says why not: c 1 no texture slots, 2 free cadence, 3 symbology, 4 textures).
WORSE, either window: refused above 1.5 times that at 0 plus 1 a minute; late or unwritten more than 1 point above. NO-GO only when the difference is also PROVEN (one-sided 95 %, counts), else OPEN with
  both numbers: a single event in 30 s is no proof. NO-GO without a test: any texture not shown (foveated_mode 9) later than 10 s after the first record of the key; j7, j7k4 also over 1 of 10,000
  real frames that lost its picture (12 a=3; in 900 frames one), or DCS had to wait for one in over 1 of 1,000 (12 a=2).
GO, nothing WORSE: counted lower at 1 at 3X by  j3 300 MB  (as an option for cards short of memory, not a default: it costs a copy per image, about 0.17 ms on a 5090,
  measured apart; this flight does not price it);  j7, j7k4 60 MB.  Else NOT RESOLVED. The saving at 2X is reported.
K4 within the set: its textures are Quad Views', not in the registry. ENGAGED when each start at 1 logged "Sharpened picture made: ..., one for both eyes" and none at 0 did. Its image
  and its GPU price stand on the card bench (0 of 58.1 M words differ, -0.001 to +0.006 ms); not engaged: the set's verdict is J7's alone, and it says so.
"""
import argparse, glob, json, math, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_fgoffset as fo  # noqa: E402

ARMS = (('r1a', 1), ('r0a', 0))
OPS = ('live_settings', 'vram_status', 'synthesis_busy', 'submission_timing', 'foveated_mode', 'presenter_transition', 'app_end_frame')
WANT = re.compile(r' op=(?:%s) ' % '|'.join(OPS))
MB, WINDOW = 1048576.0, 30000.0
LEAST = dict(j3=300.0, j7=60.0, j7k4=60.0)
SHARP = re.compile(r'Sharpened (?:focus |periphery )?picture made: \d+x\d+, one for both eyes')   # 2026-12-24: the layer names which


def read_log(path):
    with open(path, encoding='utf-8', errors='replace') as fh:
        return sorted(fo.events((l for l in fh if WANT.search(l)), OPS), key=lambda e: e[0])


def engaged(ev, what):
    """The times of the key's own record."""
    return [e[0] for e in ev if e[2] == 'foveated_mode' and (e[3] == 11 if what == 'j3' else e[3] == 12 and e[4] == 1)]


def window(ev, t1, key):
    w = [e for e in ev if t1 - WINDOW <= e[0] < t1]
    frames = [e[0] for e in w if e[2] == 'app_end_frame' and e[1] == 'B']
    if not frames or frames[-1] - frames[0] < 26000:
        return dict(why='under 26 s of frames')
    mem = [e for e in w if e[2] == 'vram_status' and e[3] == 24]
    if len(mem) < 6:
        return dict(why='%d summaries of the registry (6 wanted)' % len(mem))
    sub = [e for e in w if e[2] == 'submission_timing' and e[3] == 1]
    two = lambda x: (x & 0xFFFF) + (x >> 16 & 0xFFFF)
    fov = [e for e in w if e[2] == 'foveated_mode']
    n = len(frames)
    count = lambda name, code: sum(1 for e in w if e[2] == name and e[3] == code)
    return dict(why='', n=dict(refused=(count('synthesis_busy', 1), 0), late=(sum(two(e[5]) for e in sub), max(1, sum(two(e[4]) for e in sub))), unwritten=(count('presenter_transition', 405), n)), frames=n, fps=1000.0 * (n - 1) / (frames[-1] - frames[0]), counted=statistics.median(e[5] / MB for e in mem),
                process=statistics.median(e[4] & 0xFFFFFFFF for e in mem),
                refused=60000.0 * sum(1 for e in w if e[2] == 'synthesis_busy' and e[3] == 1) / WINDOW,
                late=100.0 * sum(two(e[5]) for e in sub) / max(1, sum(two(e[4]) for e in sub)),
                unwritten=100.0 * sum(1 for e in w if e[2] == 'presenter_transition' and e[3] == 405) / n,
                notshown=sum(1 for e in fov if e[3] == 9 and key and e[0] > key[0] + 10000),
                lost=sum(1 for e in fov if e[3] == 12 and e[4] == 3), waited=sum(1 for e in fov if e[3] == 12 and e[4] == 2))


def numbers(ev, what):
    ends = [e[0] for e in ev if e[2] == 'live_settings' and e[3] == 237 and e[4] == 1]
    if len(ends) != 2:
        return dict(why='%d of 2 writes that end a window' % len(ends))
    key = engaged(ev, what)
    off = sorted({e[6] for e in ev if e[2] == 'foveated_mode' and e[3] == 12 and e[4] == 0})
    return dict(why='', key=len(key), off=off, x3=window(ev, ends[0], key), x2=window(ev, ends[1], key))


def proven(one, zero, k):
    """Counts at 1 against 0, one-sided 95 %: refused as events in equal times, the others as shares."""
    (a, n), (b, m) = one['n'][k], zero['n'][k]
    if not n:
        return a - b > 1.645 * math.sqrt(a + b)
    p = (a + b) / (n + m)
    return a / n - b / m > 1.645 * math.sqrt(max(p * (1 - p), 0) * (1 / n + 1 / m)) and a > b


def judge(st, what):
    for n, v in ARMS:
        x = st.get(n)
        if not x or x['why']:
            return 'INVALID', f'{n}: {x["why"] if x else "no log"}'
        for m in ('x3', 'x2'):
            if x[m]['why']:
                return 'INVALID', f'{n} {m}: {x[m]["why"]}'
            if not 28.5 <= x[m]['fps'] <= 31.5:
                return 'INVALID', f'{n} {m}: {x[m]["fps"]:.1f} real frames a second, not the cap of 30'
        if v and not x['key']:
            return 'INVALID', f'{n}: the key did not engage' + (f' (reason {x["off"]})' if x['off'] else '')
        if not v and x['key']:
            return 'INVALID', f'{n}: the key is at work at 0'
    mean = lambda v, m, k: statistics.fmean(st[n][m][k] for n, w in ARMS if w == v)
    say, bad, maybe = [], [], []
    for m, name in (('x3', '3X'), ('x2', '2X')):
        save = [st['r0a'][m]['counted'] - st['r1a'][m]['counted']]
        say.append('%s: counted %.0f MB at 0, %.0f at 1 (saves %.0f), process %+.0f; refused %.1f and %.1f a minute, late %.2f and %.2f %%, unwritten %.2f and %.2f %%' % (
            name, mean(0, m, 'counted'), mean(1, m, 'counted'), save[0], mean(1, m, 'process') - mean(0, m, 'process'), mean(0, m, 'refused'), mean(1, m, 'refused'),
            mean(0, m, 'late'), mean(1, m, 'late'), mean(0, m, 'unwritten'), mean(1, m, 'unwritten')))
        if m == 'x3':
            least = min(save)
        if mean(1, m, 'refused') > 1.5 * mean(0, m, 'refused') + 1:
            (bad if proven(st['r1a'][m], st['r0a'][m], 'refused') else maybe).append(f'{name}: more refused pairs')
        for k, t in (('late', 'late images'), ('unwritten', 'unwritten images')):
            if mean(1, m, k) > mean(0, m, k) + 1:
                (bad if proven(st['r1a'][m], st['r0a'][m], k) else maybe).append(f'{name}: more {t}')
        one = [st[n][m] for n, v in ARMS if v]
        f = sum(x['frames'] for x in one)
        if sum(x['notshown'] for x in one):
            bad.append(f'{name}: {sum(x["notshown"] for x in one)} textures not shown')
        if what != 'j3':
            lost, wait = sum(x['lost'] for x in one), sum(x['waited'] for x in one)
            say.append(f'{name}: of {f} real frames {lost} lost their picture, DCS waited for {wait}')
            if lost * 10000 > f:
                bad.append(f'{name}: {lost} of {f} frames lost their picture')
            if wait * 1000 > f:
                bad.append(f'{name}: DCS waited for {wait} of {f} frames')
    text = '; '.join(say)
    if bad:
        return 'NO-GO', ', '.join(bad) + '; ' + text
    if maybe:
        return 'OPEN', ', '.join(maybe) + ', not proven in 30 s: the same two starts with 90 s windows next; ' + text
    if least >= LEAST[what]:
        return ('GO as an option' if what == 'j3' else 'GO'), text
    return 'NOT RESOLVED', text


def main(argv=None):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--what', required=True, choices=sorted(LEAST))
    a = ap.parse_args(argv)
    if not os.path.isdir(a.run):
        print('--run <round> is needed')
        return 2
    item, st, sharp = 'ringmem' + a.what, {}, {}
    for n, _ in ARMS:
        d = (sorted(glob.glob(os.path.join(a.run, 'rig', f'{item}_{n}_*'))) or [''])[-1]
        logs = [p for p in glob.glob(os.path.join(d, 'ofxr-bridge-flight-*.log')) if not p.endswith('.prev.log')] if d else []
        st[n] = numbers(read_log(max(logs, key=os.path.getsize)), a.what) if logs else None
        q = os.path.join(d, 'qv_Quad-Views-Foveated.log')
        if d and os.path.isfile(q):
            with open(q, encoding='utf-8', errors='replace') as fh:
                sharp[n] = bool(SHARP.search(fh.read()))
    v, why = judge(st, a.what)
    k4 = ''
    if a.what == 'j7k4':
        ok = all(sharp.get(n) is bool(k) for n, k in ARMS)
        k4 = 'K4 engaged in both starts at 1 and in none at 0' if ok else f'K4 NOT PROVEN ENGAGED ({sharp}): the verdict is J7\'s alone'
        v = v if ok else v + ' (J7 alone)'
    md = [f'# readout {item}: {v}', '', why, ''] + ([k4, ''] if k4 else []) + [f'- {n} (key {k}): {st[n]}' for n, k in ARMS]
    with open(os.path.join(a.run, f'readout-{item}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{item}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=item, verdict=v, why=why, k4=k4, starts=st), fh, indent=1)
    print('\n'.join(md))
    print(f'VERDICT {item}: {v}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
