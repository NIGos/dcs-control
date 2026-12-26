r"""readout_plainstereo.py: plain stereo against Quad Views at the same number of pixels (fly-r12-plainstereo.ps1).
  py -3 -I readout_plainstereo.py --run "<round>;<round>..."    writes readout-<item>.json and .md into the LAST round; exit 0 with any verdict
  py -3 -I readout_plainstereo.py --early --arm <run>\early --item <item> --arm-name qv|st     the gate in the first scene: exit 3 = the start is useless
  py -3 -I readout_plainstereo.py --selftest
PRE-REGISTERED 2026-12-24, before any flight. Gain = Quad Views minus plain stereo, ms a frame, positive = stereo is faster; per scene (heavy, low), one figure per pair of starts.
Figure  mean frame interval of the scene's 60 s (first 4 s dropped, 'perf:' lines of 2 s). If a start of the pair sits on the headset's cap (median interval within 2 % of 11.11 or 22.22 ms): in both starts
        the LIMITING COST instead, the larger of render thread (busy % x interval) and card (DCS's share % x interval). That leaves out about 1 ms of waiting that is in every uncapped interval, on both sides.
Margin  one pair 0.5 ms (starts of the same scene differ by a few tenths); two pairs: half their distance, at least 0.25.
CLOSE   gain + margin under 1 ms in BOTH scenes: warped images and two-view renderers are closed as a subject.
GO ON   gain - margin 2 ms or more in a scene where the processor limits the Quad Views start. The engine's levers were off, so this is a ceiling: what they save in Quad Views comes off it.
OPEN    else. After one pair the script flies the second (B A); after two, between 1 and 2 ms: decide after the count of A1 (WARP\REPORT.md).
INVALID a start ended by its gate or an error; output or DLSS render pixels of the two arms more than 3 % apart; a wrong number of views; not one same DLSS preset everywhere; the card's mean clock more than 3 %
        apart in a scene where the card is the larger cost of either start.
WAITING only one arm flown so far. NO DATA under 20 lines in a scene.
CHANGED 2026-12-24 after round 20261224-0636, no rule: where the preset is read. The module logs 'dlss views: create' only while it changes something in DLSS, and here it changes nothing, so the gate found no
        preset and ended a sound start. DCS writes "Use DLSS preset 'C'" to dcs.log for every view. That is read now, and a preset the module asked for counts beside it. The rule stays: C in every view."""
import argparse
import glob
import json
import math
import os
import re
import statistics as st
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from readout_cascskip import log, sec  # noqa: E402

TARGET = {'plainstereo': 4904016, 'plainstereo05': 7268160}  # output pixels per eye of Quad Views; the second: focus_multiplier 1.531, estimated
OFF = 0.03
CAPS = (1000 / 90, 2000 / 90)
SCENES = ('heavy', 'low')
PERF = re.compile(r'perf: fps=([\d.]+) .*?busy=(\d+)% gpu util=\d+% \(dcs (\d+)%\)')


def text(p):
    return open(p, encoding='utf-8-sig', errors='replace').read() if os.path.isfile(p) else ''


def setup(arm):
    """What the start really drew: views, output and DLSS render pixels per eye, presets."""
    d, m = text(os.path.join(arm, 'dcs.log')), text(os.path.join(arm, 'DcsQvCull.log'))
    v = re.findall(r'views=(\d+) pairs=(\d+)', m)
    views = tuple(int(x) for x in v[-1]) if v else (0, 0)
    n = 4 if views[0] == 4 else 2
    s = {int(a): int(b) * int(c) for a, b, c in re.findall(r'Creating swapchain for view (\d+) with dimensions Width=(\d+) Height=(\d+)', d)}
    q = [[int(x) for x in y] for y in re.findall(r'DLSS successfully initialized, (\d+)x(\d+) -> (\d+)x(\d+)', d)][-n:]
    p = re.findall(r"Use DLSS preset '(\w+)'", d)[-n:]   # one line before each 'successfully initialized'
    p += re.findall(r'dlss views: create #.*?preset (\w) requested', m)
    if 0 < len(q) != len(p[:n]):
        p.append('not logged for every view')
    return dict(views=views, swap=sum(s.values()) // 2, sizes=sorted({'%dx%d' % (x[2], x[3]) for x in q}), out=sum(x[2] * x[3] for x in q) // 2, render=sum(x[0] * x[1] for x in q) // 2, presets=sorted(set(p)))


def wrong(s, kind):
    """What makes this start useless on its own."""
    want, bad = (4, 2) if kind == 'qv' else (2, 0), []
    if s['views'] != want:
        bad.append('views=%d pairs=%d, wanted %d and %d' % (s['views'] + want))
    if not s['swap'] or not s['out']:
        bad.append('no swapchain or DLSS sizes in dcs.log')
    elif abs(s['out'] / s['swap'] - 1) > .005:
        bad.append('DLSS puts out %d pixels per eye, the swapchains hold %d' % (s['out'], s['swap']))
    if s['presets'] != ['C']:
        bad.append('DLSS presets %s, wanted C everywhere' % (', '.join(s['presets']) or 'not logged'))
    return bad


def scenes(arm):
    M = [l.split('\t') for l in text(os.path.join(arm, 'marks.tsv')).splitlines()[1:]]
    M = [(sec(m[0].split('T')[1][:12]), m[2]) for m in M if len(m) == 3]
    if not M:
        return {}
    day = lambda t: t + 86400 if t < M[0][0] - 43200 else t  # noqa: E731  over midnight
    M = [(day(t), l) for t, l in M]
    L = [(day(t), PERF.search(l)) for t, l in log(arm)]
    C = []
    rows = text(os.path.join(arm, 'card.tsv')).splitlines()
    if rows and 'clocks.gr' in rows[0].split('\t'):
        k = rows[0].split('\t').index('clocks.gr')
        for r in rows[1:]:
            r = r.split('\t')
            try:
                C.append((day(sec(r[0].split('T')[1][:12])), float(r[k])))
            except (IndexError, ValueError):
                pass
    R = {}
    for i, (t, l) in enumerate(M):
        if l not in ('ps heavy', 'ps low') or i + 1 == len(M):
            continue
        a, b = t + 4, M[i + 1][0]
        v = [(1000 / float(m[1]), int(m[2]) / 100, int(m[3]) / 100) for x, m in L if m and a <= x <= b and float(m[1]) > 5]
        if len(v) < 20:
            continue
        c = [y for x, y in C if a <= x <= b]
        med = st.median(x[0] for x in v)
        R[l[3:]] = dict(n=len(v), ms=st.fmean(x[0] for x in v), rt=st.fmean(x[0] * x[1] for x in v), gpu=st.fmean(x[0] * x[2] for x in v), capped=any(abs(med / k - 1) < .02 for k in CAPS), mhz=st.fmean(c) if c else 0)
    return R


def load(run):
    out = []
    for f in sorted(glob.glob(os.path.join(glob.escape(run), 'rig', 'plainstereo*_*', 'run.json'))):
        arm = os.path.dirname(f)
        kind = os.path.basename(arm).split('_')[1]
        if kind not in ('qv', 'st'):
            continue
        try:
            err = json.loads(text(f)).get('error') or ''
        except ValueError:
            err = 'run.json cannot be read'
        s = setup(arm)
        out.append(dict(kind=kind, name=os.path.basename(arm), item=os.path.basename(arm).split('_')[0], error=err, setup=s, wrong=wrong(s, kind), scenes=scenes(arm)))
    return out


def judge(A):
    bad = ['%s: %s' % (a['name'], a['error'][:200] or '; '.join(a['wrong'])) for a in A if a['error'] or a['wrong']]
    if bad:
        return 'INVALID', bad, {}
    Q, S = [a for a in A if a['kind'] == 'qv'], [a for a in A if a['kind'] == 'st']
    if not Q or not S:
        return ('WAITING', ['only %s flown so far' % ('Quad Views' if Q else 'plain stereo')], {}) if A else ('NO DATA', ['no start found'], {})
    say, G, invalid = [], {}, []
    for n, (q, s) in enumerate(zip(Q, S), 1):
        for k, w in (('out', 'output'), ('render', 'DLSS render')):
            r = s['setup'][k] / q['setup'][k] - 1
            say.append('pair %d: %s pixels per eye %d with Quad Views, %d in stereo (%+.2f %%)' % (n, w, q['setup'][k], s['setup'][k], 100 * r))
            if abs(r) > OFF:
                invalid.append('%s pixels %+.1f %% apart' % (w, 100 * r))
        for c in SCENES:
            a, b = q['scenes'].get(c), s['scenes'].get(c)
            if not a or not b:
                return 'NO DATA', say + ['pair %d, %s: under 20 lines in a start' % (n, c)], {}
            cap = a['capped'] or b['capped']
            x, y = [max(z['rt'], z['gpu']) if cap else z['ms'] for z in (a, b)]
            g = G.setdefault(c, dict(gains=[], cpu=[], cap=[]))
            g['gains'].append(x - y), g['cpu'].append(a['rt'] >= a['gpu']), g['cap'].append(cap)
            say.append('pair %d, %s: gain %+.2f ms by %s. Quad Views %.2f ms (render thread %.2f, card %.2f, %.0f MHz), stereo %.2f (%.2f, %.2f, %.0f MHz)' % (
                n, c, x - y, 'limiting cost, the headset caps' if cap else 'interval', a['ms'], a['rt'], a['gpu'], a['mhz'], b['ms'], b['rt'], b['gpu'], b['mhz']))
            if a['mhz'] and b['mhz'] and abs(a['mhz'] / b['mhz'] - 1) > .03:
                if a['gpu'] > a['rt'] or b['gpu'] > b['rt']:
                    invalid.append('%s: card clocks %.0f and %.0f MHz, and the card is a limit there' % (c, a['mhz'], b['mhz']))
                else:
                    say.append('note: card clocks differ in %s; the processor limits both starts' % c)
    if invalid:
        return 'INVALID', invalid + say, G
    for g in G.values():
        v = g['gains']
        g['gain'], g['margin'] = st.fmean(v), .5 if len(v) == 1 else max(.25, (max(v) - min(v)) / 2)
    head = ['%s: gain %+.2f +/- %.2f ms (%d pair(s)), %s limits Quad Views' % (c, g['gain'], g['margin'], len(g['gains']), 'the processor' if all(g['cpu']) else 'the card') for c, g in G.items()]
    if all(g['gain'] + g['margin'] < 1 for g in G.values()):
        return 'CLOSE', head + say, G
    if any(g['gain'] - g['margin'] >= 2 and all(g['cpu']) for g in G.values()):
        return 'GO ON', head + ['ceiling: the engine levers were off; what they save only in Quad Views comes off it'] + say, G
    return 'OPEN', head + ['second pair wanted' if len(Q) == 1 else 'two pairs flown: decide after the count of A1'] + say, G


def report(runs):
    A = [a for r in runs for a in load(r)]
    v, why, G = judge(A)
    item = A[-1]['item'] if A else 'plainstereo'
    f = os.path.join(runs[-1], 'readout-' + item)
    json.dump(dict(verdict='%s. %s' % (v, '; '.join(why)), word=v, scenes=G, starts=A), open(f + '.json', 'w', encoding='utf-8'), indent=1)
    open(f + '.md', 'w', encoding='utf-8').write('# %s: %s\n\n%s\n' % (item, v, '\n\n'.join(why)))
    print('\n'.join(why) + '\nVERDICT %s: %s' % (item, v))
    return v


def early(arm, item, name, rest):
    import subprocess
    here = os.path.dirname(os.path.abspath(__file__))
    kind = name or os.path.basename(os.path.dirname(os.path.abspath(arm))).split('_')[1]
    if subprocess.run([sys.executable, '-I', os.path.join(here, 'early_generic.py'), '--early', '--arm', arm, '--item', item] + rest).returncode == 3:
        return 3
    s = setup(arm)
    bad, want = wrong(s, kind), TARGET.get(item, TARGET['plainstereo'])
    if s['out'] and abs(s['out'] / want - 1) > OFF:
        bad.append('%d output pixels per eye, %+.1f %% off the %d planned%s' % (s['out'], 100 * (s['out'] / want - 1), want, ' (did DCS change pixel_density? then: -Fallback)' if kind == 'st' else ' (the focus area in Pimax Play changed: $Density in fly-r12-plainstereo.ps1 and TARGET here must be worked out again)'))
    print('early %s: views %d, %d output and %d render pixels per eye, %s, preset %s' % (kind, s['views'][0], s['out'], s['render'], ' '.join(s['sizes']), '/'.join(s['presets'])))
    if bad:
        print('EARLY ABORT: ' + '; '.join(bad))
        return 3
    return 0


def selftest():
    at = lambda x: '%02d:%02d:%06.3f' % (x // 3600, x // 60 % 60, x % 60)  # noqa: E731
    QV, ST = [(624, 616, 1076, 1060)] * 2 + [(1132, 1120, 1952, 1928)] * 2, [(1292, 1276, 2228, 2200)] * 2

    def fly(plan, size=ST, preset='C', dcs='C', mhz=(2980, 2980), error='', views=None, t0=36000.0):
        """plan: [(kind, {scene: (interval, rt ms, gpu ms)})], one round each; returns the verdict word."""
        runs = []
        for i, (kind, P) in enumerate(plan):
            d = tempfile.mkdtemp()
            arm = os.path.join(d, 'rig', 'plainstereo_%s_x_off' % kind)
            os.makedirs(arm)
            z = QV if kind == 'qv' else size
            D = ['x OpenXR: Creating swapchain for view %d with dimensions Width=%d Height=%d SampleCount=1' % (n, r[2], r[3]) for n, r in enumerate(z)]
            D += [x for r in z for x in (["x Use DLSS preset '%s'" % dcs] if dcs else []) + ['x DLSS successfully initialized, %dx%d -> %dx%d' % r]] * 2
            v = views if views and kind == 'st' else 'views=4 pairs=2' if kind == 'qv' else 'views=2 pairs=0'
            L = ['%s dlss views: create #%d x %dx%d->%dx%d: preset %s requested (DCS hint C); result 0x1' % ((at(t0), n) + r + (preset,)) for n, r in enumerate(z)] if preset != 'C' and kind == 'qv' else []   # the module is silent when it changes nothing
            M, C, t = [], ['time\tgpuUtil\tclocks.gr'], t0
            for lab, s in (('ps warm', 40), ('ps heavy', 60), ('ps warm', 100), ('ps low', 60), ('end', 5)):
                M.append('2026-12-24T%s+01:00\t0\t%s' % (at(t % 86400), lab))
                ms, rt, gpu = P[lab[3:]] if lab[3:] in P else (20, 10, 10)
                for k in range(0, s, 2):
                    L.append('%s perf: fps=%.3f ft p50/p95=11/12 ms render-thread busy=%d%% gpu util=95%% (dcs %d%%) verdict=CPU engine=on governor=0 %s handles=1' % (at((t + k + .5) % 86400), 1000 / (ms + .1 * math.sin(k)), 100 * rt / ms, 100 * gpu / ms, v))
                    C.append('2026-12-24T%s+01:00\t9\t%d' % (at((t + k) % 86400), mhz[kind == 'st']))
                t += s
            for f, x in (('dcs.log', D), ('DcsQvCull.log', L), ('marks.tsv', ['time\tqpc\tlabel'] + M), ('card.tsv', C), ('run.json', [json.dumps(dict(error=error) if error and i else {})])):
                open(os.path.join(arm, f), 'w', encoding='utf-8').write('\n'.join(x))
            runs.append(d)
        return report(runs)
    q = ('qv', dict(heavy=(17.9, 16.9, 14.6), low=(11.11, 10.5, 8.5)))
    s = lambda h, l: ('st', dict(heavy=(17.9 - h, 16.9 - h, 14.0), low=(11.11, 10.5 - l, 8.0)))  # noqa: E731
    T = [('GO ON', [q, s(3, 2)], {}), ('CLOSE', [q, s(.2, .3)], {}), ('OPEN', [q, s(1.4, .3)], {}), ('CLOSE', [q, s(.7, .4), s(.5, .4), q], {}), ('WAITING', [q], {}), ('OPEN', [q, s(1.4, 1), s(1.5, 1), q], {}),
         ('CLOSE', [q, s(.2, .3)], dict(t0=86300.0)), ('INVALID', [q, s(3, 3)], dict(size=[(1572, 1552, 2712, 2680)] * 2)), ('INVALID', [q, s(3, 3)], dict(preset='M')), ('INVALID', [q, s(3, 3)], dict(dcs='')), ('INVALID', [q, s(3, 3)], dict(dcs='E')), ('INVALID', [q, s(3, 3)], dict(error='watchdog ABORT (INVALID): x')),
         ('INVALID', [q, s(3, 3)], dict(views='views=4 pairs=2')), ('INVALID', [('qv', dict(heavy=(17.9, 14, 17), low=(11.11, 10.5, 8.5))), s(1, 1)], dict(mhz=(2980, 2700)))]
    for n, (want, plan, kw) in enumerate(T):
        got = fly(plan, **kw)
        assert got == want, (n, want, got)
    print('SELFTEST OK, %d cases' % len(T))
    return 0


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--run')
    p.add_argument('--arm')
    p.add_argument('--item', default='plainstereo')
    p.add_argument('--arm-name', default='')
    p.add_argument('--early', action='store_true')
    p.add_argument('--selftest', action='store_true')
    a, rest = p.parse_known_args()
    if a.selftest:
        return selftest()
    if a.early:
        return early(a.arm, a.item, a.arm_name, rest)
    report([r for r in a.run.split(';') if r])
    return 0


if __name__ == '__main__':
    sys.exit(main())
