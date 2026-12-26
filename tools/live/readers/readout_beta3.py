r"""readout_beta3.py: the closing look at the next version (fly-r12-beta3.ps1), from logs and pictures. Written 2026-12-25, before any flight.
  py -3 -I readout_beta3.py --run <round>              writes readout-beta3.json and .md there
  py -3 -I readout_beta3.py --early --arm <run>\early  exit 3 = DLSS 5 does not run at all in this start
  py -3 -I readout_beta3.py --selftest
quad   Quad Views, moving gaze. FOCUS: 'DCSVR focus views' says how often DCS handed back another frame's focus area (Quad Views 0051/0055 put that right). OK with any share, the share is told; NOT OK: no such
       line, or more than 5 % of the areas not known. DLSS 5: 'exposure view=N: from the game' for two views.
day, night   the same places without Quad Views: our own Cheeky build in plain stereo. SHIP needs, in both: exposure from the game for two views, in both legs (the mission is loaded twice); the switch off and on again taken
       live (two 'live reload: applied' lines with NrEnabled, no 'next start' for it); pictures on, off, on: both eyes change with the switch (at least 3 x the drift between the two 'on'), none is black, mean light on / off
       within 0.5 to 2, the eyes' ratios within 10 % of each other; no refusal, fault or crash line. Anything missing = OPEN with the reason, a clear breach = NOT OK.
The look is the pilot's, from beta3-*.png (they stay on this PC)."""
import argparse
import glob
import json
import math
import os
import re
import sys

FOCUS = re.compile(r"DCSVR focus views: DCS handed back its own frame's area (\d+), another frame's (\d+)(.*?), none known (\d+); pose of another frame (\d+)")
EXPO = re.compile(r'DLSS-NR exposure view=(\d+): (from the game|[^(]+?) \(')
RELOAD = re.compile(r'DCS Control live reload: applied ([^;]*); next start: (.*)')
BAD = re.compile(r'DLSS-NR.*(?:refus|fail|error=[1-9]|timed out)|unhandled|access violation|device removed|0x887A', re.I)


def text(p):
    try:
        return open(p, encoding='utf-8', errors='replace').read()
    except OSError:
        return ''


def cheeky(run):
    return '\n'.join(text(p) for p in sorted(glob.glob(os.path.join(run, 'cheeky', '*Standalone*.log')) + glob.glob(os.path.join(run, 'cheeky', '*Host*.log'))))


def nr(log):
    ex = EXPO.findall(log)
    rel = RELOAD.findall(log)
    return dict(views=len({v for v, s in ex if s == 'from the game'}), other=sorted({s for v, s in ex if s != 'from the game'}), created=log.count('DLSS-NR feature 18 created'),
                live=[re.search(r'NrEnabled=(\d)', a).group(1) for a, n in rel if 'NrEnabled=' in a], late=[n for a, n in rel if 'NrEnabled=' in n],
                bad=[l.strip()[:200] for l in log.splitlines() if BAD.search(l)][:6])


def focus(log):
    r = [(int(a), int(b), h.strip(), int(c), int(d)) for a, b, h, c, d in FOCUS.findall(log)]
    if not r:
        return dict(verdict='NOT OK', said="no 'DCSVR focus views' line")
    own, other, none, pose = (sum(x[i] for x in r) for i in (0, 1, 3, 4))
    n = max(1, own + other + none)
    how = '; '.join(x[2] for x in r if x[2])[:200]
    return dict(verdict='OK' if none <= 0.05 * n else 'NOT OK', other=other / n, none=none / n,
                said='DCS handed back another frame\'s focus area %d of %d times (%.2f %%)%s, pose of another frame %d, not known %d' % (other, n, 100 * other / n, ' ' + how if how else '', pose, none))


def pictures(folder):
    """{(layer, eye): linear rgb mean picture} or a word."""
    import numpy as np
    p = os.path.join(folder, 'capture.jsonl')
    rec = [json.loads(l) for l in text(p).splitlines() if l.strip()]
    subs = [r for r in rec if 'layers' in r]
    if not subs:
        return 'no picture'
    lut = np.array([(c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4) for c in (i / 255 for i in range(256))], np.float32)
    acc = {}
    for r in subs:
        for li, y in enumerate(x for x in r['layers'] if x['type'] == 'projection'):
            for v, w in enumerate(y['views']):
                s = max(1, w.get('scale', 1))
                a = np.fromfile(os.path.join(folder, w['file']), np.uint8)
                W, H = w['w'] // s, w['h'] // s
                if a.size != W * H * 4:
                    W, H = w['w'], w['h']
                if a.size != W * H * 4:
                    return 'a picture of another size than its index says'
                a = a.reshape(H, W, 4)
                k = acc.setdefault((li, v), [0, 0])
                k[0] = k[0] + lut[a[..., 2::-1] if w.get('bgra') else a[..., :3]]
                k[1] += 1
    return {k: s / n for k, (s, n) in acc.items()}


def png(path, rows):
    import numpy as np
    from PIL import Image
    h = min(p.shape[0] for r in rows for p in r)
    out = []
    for r in rows:
        line = []
        for p in r:
            q = np.clip(p, 0, 1)
            q = np.where(q <= 0.0031308, q * 12.92, 1.055 * q ** (1 / 2.4) - 0.055)
            im = Image.fromarray((q * 255 + 0.5).astype(np.uint8))
            line.append(np.asarray(im.resize((round(im.width * h / im.height), h), Image.LANCZOS)))
        out.append(np.concatenate(line, 1))
    w = min(o.shape[1] for o in out)
    Image.fromarray(np.concatenate([o[:, :w] for o in out], 0)).save(path)


def compare(c):
    """c: on1, off, on2. (state, said, per eye)"""
    import numpy as np
    for k, v in c.items():
        if isinstance(v, str):
            return 'OPEN', '%s: %s' % (k, v), []
    eyes, rows = [], []
    for key in sorted(c['off']):
        a, o, b = (c[k].get(key) for k in ('on1', 'off', 'on2'))
        if a is None or b is None or a.shape != o.shape or b.shape != o.shape:
            return 'OPEN', 'the pictures differ in size', []
        on = (a + b) / 2
        eyes.append(dict(key=list(key), change=float(np.abs(on - o).mean()), drift=float(np.abs(a - b).mean()), ratio=float(on.mean() / max(1e-6, o.mean())), light=float(min(a.mean(), b.mean(), o.mean())),
                         moved=float(abs(on.mean() - o.mean())), wobble=float(abs(a.mean() - b.mean()))))
    # With Quad Views DLSS 5 works on the focus layer (the last one) only: the periphery is judged for blackness alone.
    everything, last = eyes, max(e['key'][0] for e in eyes) if isinstance(eyes[0]['key'][0], int) else None
    eyes = [e for e in eyes if last is None or e['key'][0] == last]
    r = [e['ratio'] for e in eyes]
    why = []
    if min(e['light'] for e in everything) < 1e-4:
        why.append('a black picture')
    # Clouds move between the shots: a shift of the mean light over 3 x that of the two 'on' shots counts too.
    if any(e['change'] < 3 * e['drift'] and e['moved'] < 3 * e['wobble'] for e in eyes):
        why.append('the switch changes less than 3 x the drift')
    if min(r) < 0.5 or max(r) > 2:
        why.append('mean light on / off %.2f to %.2f' % (min(r), max(r)))
    if max(r) > 1.1 * min(r) and min(r) > 0:
        why.append('the eyes differ: %.3f to %.3f' % (min(r), max(r)))
    return ('NOT OK' if why else 'OK'), '; '.join(why) or 'light on / off %s, change %s x the drift' % (', '.join('%.3f' % x for x in r), ', '.join('%.0f' % (e['change'] / max(1e-9, e['drift'])) for e in eyes)), eyes


def plain(run, name, out):
    log = cheeky(run)
    n = nr(log)
    why, op = [], []
    if n['views'] < 2:
        (why if n['other'] else op).append('exposure from the game for %d views%s' % (n['views'], ' (else: %s)' % ', '.join(n['other']) if n['other'] else ''))
    if n['live'][:2] != ['0', '1']:
        op.append('live switch seen as %s' % (n['live'] or 'nothing'))
    if n['late']:
        why.append('the switch waited for the next start')
    if n['bad']:
        op.append('lines to read: ' + ' / '.join(n['bad']))
    legs = text(os.path.join(run, 'marks.tsv')).count(' FLY (')
    if not legs:
        op.append('no second load of the mission')
    caps = {}
    for d in glob.glob(os.path.join(run, 'tap', 'cap*_%s_*' % name)):
        caps[d.rsplit('_', 1)[1]] = pictures(d)
    st, said, eyes = compare(caps) if set(caps) == {'on1', 'off', 'on2'} else ('OPEN', 'pictures %s' % (sorted(caps) or 'missing'), [])
    if eyes:
        ks = sorted(caps['off'])
        png(os.path.join(out, 'beta3-%s.png' % name), [[caps['off'][k] for k in ks], [caps['on1'][k] for k in ks]])
    if st != 'OK':
        (why if st == 'NOT OK' else op).append(said)
    return dict(verdict='NOT OK' if why else 'OPEN' if op else 'SHIP', said='; '.join(why + op) or 'exposure from the game in %d views, live switch %s, %d features made; %s' % (n['views'], ''.join(n['live']), n['created'], said), nr=n, eyes=eyes)


def read(round_):
    res = {}
    for name in ('quad', 'day', 'night'):
        d = sorted(x for x in glob.glob(os.path.join(round_, 'rig', 'beta3_%s_*' % name)) if os.path.isdir(x))
        if not d:
            res[name] = dict(verdict='OPEN', said='not flown')
            continue
        run = d[-1]
        if name == 'quad':
            f, n = focus('\n'.join(text(p) for p in glob.glob(os.path.join(run, 'qv_*.log')))), nr(cheeky(run))
            views = '\n'.join(l for p in glob.glob(os.path.join(run, 'qv_*.log')) for l in text(p).splitlines() if 'DCSVR eye views:' in l or 'DCSVR focus place:' in l)
            if n['views'] < 2:
                f['verdict'] = 'OPEN' if f['verdict'] == 'OK' else f['verdict']
            f['said'] += '; DLSS 5 has the exposure for %d views' % n['views']
            f['lines'], f['nr'] = views[:1200], n
            res[name] = f
        else:
            res[name] = plain(run, name, round_)
    word = ', '.join('%s %s' % (k, v['verdict']) for k, v in res.items())
    json.dump(dict(verdict=word, parts=res), open(os.path.join(round_, 'readout-beta3.json'), 'w', encoding='utf-8'), indent=1)
    open(os.path.join(round_, 'readout-beta3.md'), 'w', encoding='utf-8').write('# Next version, closing look\n\n**%s**\n\n' % word + '\n'.join('- **%s: %s.** %s' % (k, v['verdict'], v['said']) for k, v in res.items()) + '\n')
    print(word)
    for k, v in res.items():
        print('  %s: %s' % (k, v['said']))
    return 0


def selftest():
    import numpy as np
    f = focus("DCSVR focus views: DCS handed back its own frame's area 990, another frame's 10 (up to 1.20 deg, -1 to -1 frames away), none known 0; pose of another frame 0")
    assert f['verdict'] == 'OK' and abs(f['other'] - 0.01) < 1e-9 and '-1 to -1' in f['said'], f
    assert focus('')['verdict'] == 'NOT OK'
    assert focus("DCSVR focus views: DCS handed back its own frame's area 5, another frame's 0, none known 95; pose of another frame 0, of none known 3")['verdict'] == 'NOT OK'
    n = nr('x DLSS-NR exposure view=1: from the game (NrGameExposure=1 hdr=1)\nDLSS-NR exposure view=2: from the game (NrG\nDLSS-NR exposure view=3: none from the game (N\n'
           'DCS Control live reload: applied NrEnabled=0; next start: none\nDCS Control live reload: applied NrEnabled=1; next start: none\nDLSS-NR runtime search path=x error=0')
    assert n['views'] == 2 and n['live'] == ['0', '1'] and n['other'] == ['none from the game'] and not n['late'] and not n['bad'], n
    rng = np.random.default_rng(1)
    base = rng.random((40, 40, 3)).astype(np.float32) * 0.3 + 0.1
    make = lambda g, s: {(0, v): base * g + rng.normal(0, s, base.shape).astype(np.float32) for v in (0, 1)}  # noqa: E731
    assert compare(dict(on1=make(1.1, 1e-3), off=make(1, 1e-3), on2=make(1.1, 1e-3)))[0] == 'OK'
    assert compare(dict(on1=make(1, 1e-3), off=make(1, 1e-3), on2=make(1, 1e-3)))[0] == 'NOT OK'
    assert compare(dict(on1=make(0, 0), off=make(1, 1e-3), on2=make(0, 0)))[0] == 'NOT OK'
    assert compare(dict(on1='no picture', off=make(1, 1e-3), on2=make(1, 0)))[0] == 'OPEN'
    one = make(1.1, 1e-3)
    one[0, 1] = one[0, 1] * 1.3
    assert 'the eyes differ' in compare(dict(on1=one, off=make(1, 1e-3), on2=one))[1]
    print('selftest ok')
    return 0


def main():
    ap = argparse.ArgumentParser()
    for a in ('--run', '--arm'):
        ap.add_argument(a)
    for a in ('--selftest', '--early'):
        ap.add_argument(a, action='store_true')
    a, _ = ap.parse_known_args()
    if a.selftest:
        return selftest()
    if a.early:
        log = cheeky(a.arm)
        if not log:
            print('early: no DLSS 5 log yet, goes on')
            return 0
        n = nr(log)
        print('early: %d DLSS 5 features, exposure for %d views' % (n['created'], n['views']))
        return 0 if n['created'] else 3
    return read(a.run)


if __name__ == '__main__':
    sys.exit(main())
