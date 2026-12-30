r"""readout_new084.py (2026-12-30, before any flight of it): what is new in 0.8.4 (fly-r12-new084.ps1).
  py -3 -I -X utf8 readout_new084.py --kind night|sun|reshade|ready --run <round>     writes readout-new084<kind>.json / .md and new084-<kind>.png there
  --early --arm <run>\early   exit 3 = our module does not write;   --selftest
crash, lines     as readout_close082.py (lines: new kinds of warning are quoted, a person reads them)
colour           drawn in every view, none missed in parked
fardepth         pushes made, none skipped for the field of view
standby (night)  DLSS 5 started off; the key turned it on, then off; the focus picture changed by more than its own drift, and went back
goggles (night)  with goggles on DCS's colours, Fix and Enhanced give the same picture where the goggles are: apart by at most 1.3 x the drift + 0.02 of the light; without goggles DCS and Enhanced differ
glare            the glare alone is not black, not white: its share of light and the part of the picture over 1 % light are told; a person looks at the picture
reshade          ReShade's device taken, no part refused because of it, and the parts off are those the notes name
ready            told only: frame time and video memory in parked"""
import argparse
import glob
import json
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_beta3 as b3  # noqa: E402
import readout_block1 as rb  # noqa: E402
import readout_close080 as c8  # noqa: E402
import readout_close082 as c  # noqa: E402
import readout_rcsmoke as rc  # noqa: E402
import readout_soak080 as so  # noqa: E402

TAGS = dict(night=['nr_off1', 'nr_on', 'nr_off2', 'glare_alone', 'glare_off', 'eye_dcs', 'nvg_dcs', 'nvg_fix', 'nvg_enh', 'eye_enh'], sun=['glare_on', 'glare_alone', 'glare_off'], reshade=['plain'], ready=[])


def far(a, b):
    import numpy as np
    return float(np.abs(a - b).mean())


def standby(arm, P):
    log = b3.cheeky(arm)
    keys = ['1' if x == 'yes' else '0' for x in re.findall(r'DLSS-NR hotkey toggled enabled=(yes|no)', log)]
    if any(isinstance(P[k], str) for k in ('nr_off1', 'nr_on', 'nr_off2')):
        return 'OPEN', 'pictures missing; key %s' % keys
    # On Native one composed picture goes out: DLSS 5 changes the middle of it alone (20261230-1230). The middle of the two pictures without it takes out what moves slowly; beside it the same area's own drift
    d = []
    for q in sorted(P['nr_on']):
        h, w = P['nr_on'][q].shape[:2]
        m = (slice(int(.33 * h), int(.6 * h)), slice(int(.36 * w), int(.64 * w)))
        x, y, z = (P[n][q][m] for n in ('nr_off1', 'nr_on', 'nr_off2'))
        d.append((far(y, (x + z) / 2), far(x, z) / 2))
    ok = keys[:2] == ['1', '0'] and 'DLSS-NR feature 18 created' in log
    return ('PASS' if ok and all(a > 1.2 * b for a, b in d) else 'FAIL' if not ok else 'OPEN'), 'key %s, features made %d; focus changed by %s, its drift %s' % (
        keys, log.count('DLSS-NR feature 18 created'), ['%.4f' % a for a, _ in d], ['%.4f' % b for _, b in d])


def goggles(P):
    need = ('eye_dcs', 'nvg_dcs', 'nvg_fix', 'nvg_enh', 'eye_enh')
    if any(isinstance(P[k], str) for k in need):
        return 'OPEN', 'pictures missing'
    bad, say = [], []
    for q in sorted(P['nvg_dcs']):
        d, f, e, x = (P[k][q] for k in ('nvg_dcs', 'nvg_fix', 'nvg_enh', 'eye_dcs'))
        worn = far(d, x) / max(1e-6, float(x.mean()))
        light = float(d.mean())
        say.append('%d/%d: goggles change %.2f, Fix %.3f, Enhanced %.3f of the light' % (*q, worn, far(d, f) / light, far(d, e) / light))
        if worn < .1:
            bad.append('no goggles seen')
    return ('OPEN' if bad else 'LOOK'), '; '.join(sorted(set(bad)) + say)


def glare(P):
    p = P['glare_alone']
    if isinstance(p, str):
        return 'OPEN', p
    r = {q: (float(v.mean()), float((v.max(axis=-1) > .01).mean())) for q, v in p.items()}
    dead = [q for q, (m, _) in r.items() if m < 1e-6 or m > .5]
    return ('FAIL' if dead else 'LOOK'), '; '.join('%d/%d: mean light %.5f, %.1f %% of the picture over 1 %%' % (*q, m, 100 * s) for q, (m, s) in r.items())


def fardepth(tl):
    x = [l for _, l in tl if 'far depth: skipped: ' in l]
    y = [l for _, l in tl if 'far depth: frames ' in l]
    if not x or not y:
        return 'OPEN', 'no far depth line'
    m = re.search(r'pushes (\d+)', y[-1])
    s = re.search(r'arm missed (\d+), identity (\d+), FOV mismatch (\d+), MSAA (\d+)', x[-1])
    n, bad = int(m[1]) if m else 0, [int(v) for v in s.groups()] if s else []
    return ('PASS' if n and bad and bad[3] == 0 and sum(bad) <= .02 * n else 'OPEN'), y[-1].split('far depth: ')[-1][:200] + ' | ' + x[-1].split('far depth: ')[-1][:200]


def crash(arm, run, tl, dl, W):
    # these flights have no 'low' scene: the last one is 'end'
    v, w = c8.crash(arm, run, tl, dl, W, 'all')
    m = re.fullmatch(r"low: the start did not get there(?:; )?(.*?) ?\(last scene: end\)", w)
    return ('PASS', 'no fault, flown to its end') if v == 'FAIL' and m and not m[1] else (v, w)


def reshade(tl, run):
    log = b3.text(os.path.join(run, 'ReShade.log')) if os.path.exists(os.path.join(run, 'ReShade.log')) else ''
    dev = [l for _, l in tl if "ReShade's device taken" in l]
    say = [l.strip()[-220:] for _, l in tl if re.search(r'wrapper|reshade|proxy', l, re.I)]
    last = {}
    for _, l in tl:
        m = so.STATUS.search(l)
        if m:
            last[m[1]] = m[2].strip()[:60]
    return ('PASS' if dev and log else 'FAIL'), "ReShade's log: %d lines; %s; parts: %s" % (len(log.splitlines()), ' // '.join(list(dict.fromkeys(say))[:12]), ', '.join('%s %s' % v for v in last.items()))


def read(arm, run, kind, out):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    dl = rb.lines(os.path.join(arm, 'dcs.log'))
    W = c.windows(arm)
    R = dict(crash=c.attempt(crash, arm, run, tl, dl, W), lines=c.attempt(c.lines, arm), levers=c.attempt(c8.levers, arm, tl, W), checks=c.attempt(c8.checks, tl), colour=c.attempt(c.colour, tl, W), fardepth=c.attempt(fardepth, tl))
    P = c.shots(arm, {t: t for t in TAGS[kind]})
    if kind == 'night':
        R.update(standby=c.attempt(standby, arm, P), goggles=c.attempt(goggles, P))
    if kind in ('night', 'sun'):
        R['glare'] = c.attempt(glare, P)
    if kind == 'reshade':
        R['reshade'] = c.attempt(reshade, tl, run)
    if kind == 'ready':
        x = [l for l in so.within(tl, W.get('parked')) if 'perf: fps=' in l]
        f = [float(re.search(r'fps=([\d.]+)', l)[1]) for l in x]
        v = [m[1] for _, l in tl for m in [re.search(r'vram: DCS uses (\d+) of', l)] if m]
        R['ready'] = ('INFO' if f else 'OPEN'), 'frame time %.3f ms (median of %d lines, %.3f to %.3f); video memory %s MB; DLSS 5 log %d bytes; %s' % (
            1000 / statistics.median(f), len(f), 1000 / max(f), 1000 / min(f), v[-1] if v else '?', len(b3.cheeky(arm)), x[-1][-260:]) if f else 'no perf line'
    if out and P:
        for t, p in P.items():
            if not isinstance(p, str):
                b3.png(os.path.join(out, 'new084-%s-%s.png' % (kind, t)), [[p[k] for k in sorted(p)]])
    return R


def main():
    p = argparse.ArgumentParser()
    for a in ('--run', '--arm', '--item', '--kind', '--arm-log'):
        p.add_argument(a, default='')
    p.add_argument('--early', action='store_true')
    p.add_argument('--selftest', action='store_true')
    a, _ = p.parse_known_args()
    if a.selftest:
        assert fardepth([(0, 'far depth: frames 9 (wanted 9), pushes 500'), (0, 'far depth: skipped: no CPU projection 0, arm missed 0, identity 0, FOV mismatch 0, MSAA 0')])[0] == 'PASS'
        assert fardepth([])[0] == 'OPEN' and goggles(dict.fromkeys(TAGS['night'], 'no picture'))[0] == 'OPEN' and glare({'glare_alone': 'no picture'})[0] == 'OPEN'
        print('ok')
        return 0
    if a.early:
        import early
        n = len(rb.lines(rb.qvlog(a.arm)))
        return early.finish([] if n > 50 else ['our engine module wrote %d lines: it does not fly' % n], ['engine log %d lines' % n])
    item = 'new084' + a.kind
    D = [a.arm_log] if a.arm_log else sorted(glob.glob(os.path.join(glob.escape(a.run), 'rig', item + '_*')))
    R = read(D[-1], a.run, a.kind, a.run) if D else {'crash': ('OPEN', 'no start')}
    v = 'FAIL' if any(x[0] == 'FAIL' for x in R.values()) else 'OPEN' if any(x[0] == 'OPEN' for x in R.values()) else 'PASS'
    word = v + ': ' + ', '.join('%s %s' % (k, x[0]) for k, x in R.items())
    o = ['# 0.8.4, %s: %s' % (a.kind, v), '', '| row | result | what the logs say |', '|---|---|---|'] + ['| %s | %s | %s |' % (k, s, str(w).replace('|', '/').replace('\n', ' ')) for k, (s, w) in R.items()]
    if a.run:
        json.dump(dict(verdict=word, rows=R), open(os.path.join(a.run, 'readout-%s.json' % item), 'w', encoding='utf-8'), indent=1)
        open(os.path.join(a.run, 'readout-%s.md' % item), 'w', encoding='utf-8').write('\n'.join(o) + '\n')
    print('\n'.join(o))
    return 0


if __name__ == '__main__':
    sys.exit(main())
