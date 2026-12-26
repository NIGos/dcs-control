r"""readout_vrsceil.py: the most that coarse shading (VRS) can save on the card in the cockpit view (fly-r12-vrsceil.ps1), from the lines of the engine's own probe (vrs_probe.h, research build only).
  py -3 -I readout_vrsceil.py --run <round>             writes readout-vrsceil.json and .md; exit 0 with any verdict
  py -3 -I readout_vrsceil.py --early --arm <run>\early    the gate behind the first quartet: exit 3 = the probe is not there or does nothing
  py -3 -I readout_vrsceil.py --selftest
PRE-REGISTERED 2026-12-24, before any flight. Arm A2: every raster pass before DLSS at 2x2 in both focus views. Quartet = OFF ON ON OFF or ON OFF OFF ON; saving = mean of the OFF minus mean of the ON blocks of
'GPU busy', ms a frame. One-sided 95 % bounds by t over the quartets.
CLOSE   mean under 0.5 ms and upper bound under 0.75: at most 25 to 39 % of it could be had without a visible loss (VRS\REPORT.md), so VRS is closed for good.
GO ON   lower bound 0.5 ms or more: next is the capture flight; a prototype only if the mean is above 0.75.
OPEN    else, with the number of quartets that would settle it.
INVALID the probe is not in the build, did not start or ended early; NvAPI failures; an ON block without applies; or pixel shader runs of the focus views' SSAO that did not fall to 0.45 or less of OFF (0.25 expected): the state was
        not active. NO DATA under 5 whole quartets."""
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
from readout_cascskip import log, tq  # noqa: E402

FELL = 0.45
BLOCK = re.compile(r'vrs probe block (\d+)/(\d+) A(\d+) (ON|OFF)\s+rep (\d+): (?:(not measured)|(\d+) frames \((\d+) with stats\), GPU busy ([\d.]+) ms span ([\d.]+); applies (\d+), re-applies (\d+), NvAPI failures (\d+), (.*?us/frame;)(.*))')
GROUP = re.compile(r'(\S+) ([\d.]+)/([\d.]+)M')
STOP = ('not in this build', 'probe off', 'probe disabled for this session', 'probe skipped', 'ended early', 'CreateShadingRateResourceView failed')


def read(arm):
    B, bad, n, started = [], [], 0, False
    for _, l in log(arm):
        if 'vrs probe' not in l.lower():
            continue
        n += 'MEASURE-ONLY VRS probe' in l
        started |= 'vrs probe: started' in l
        if any(s in l for s in STOP) and 'baseline pass list' not in l:
            bad.append(l[13:240].strip())
        m = BLOCK.search(l)
        if m and not m[6]:
            B.append(dict(suite=n, rep=int(m[5]), on=m[4] == 'ON', busy=float(m[9]), applies=int(m[11]), fail=int(m[13]), g={a: (float(b), float(c)) for a, b, c in GROUP.findall(m[15])}))
    return B, bad, started


def state(B):
    """(what is wrong with the probe's state, words on the pixel shader counts)."""
    on, off, bad = [b for b in B if b['on']], [b for b in B if not b['on']], []
    if not on or not off:
        return ['no ON or no OFF block measured'], ''
    if sum(b['fail'] for b in B):
        bad.append('%d NvAPI failures' % sum(b['fail'] for b in B))
    if any(not b['applies'] for b in on):
        bad.append('an ON block without a single apply')
    ps = lambda X, k: st.fmean(b['g'].get(k, (0, 0))[1] for b in X)  # noqa: E731
    r = {k: ps(on, k) / ps(off, k) for k in ('ssao/F', 'gbmain/F', 'light/F') if ps(off, k) > 0.05}
    if 'ssao/F' not in r:
        bad.append('no SSAO pixel shader runs counted in the focus views')
    elif r['ssao/F'] > FELL:
        bad.append('SSAO pixel shader runs only fell to %.2f of OFF' % r['ssao/F'])
    return bad, 'pixel shader runs ON / OFF: ' + ', '.join('%s %.2f' % x for x in r.items())


def quartets(B):
    Q = {}
    for b in B:
        Q.setdefault((b['suite'], b['rep']), []).append(b)
    d = lambda X, f: st.fmean(f(b) for b in X if not b['on']) - st.fmean(f(b) for b in X if b['on'])  # noqa: E731
    Q = [X for _, X in sorted(Q.items()) if sum(b['on'] for b in X) == 2 and len(X) == 4]
    names = sorted({k for X in Q for b in X for k in b['g']})
    return [d(X, lambda b: b['busy']) for X in Q], {k: st.fmean(d(X, lambda b, k=k: b['g'].get(k, (0, 0))[0]) for X in Q) for k in names} if Q else {}


def judge(arm, error=''):
    B, bad, started = read(arm)
    if error:
        return 'INVALID', [error[:300]] + bad, {}
    if not started and not bad:
        bad = ['the probe never started']
    if bad:
        return 'INVALID', bad, {}
    bad, say = state(B)
    if bad:
        return 'INVALID', bad + [say], {}
    v, by = quartets(B)
    if len(v) < 5:
        return 'NO DATA', ['%d whole quartets' % len(v), say], {}
    m, sd = st.fmean(v), st.stdev(v)
    h = tq(len(v) - 1) * sd / math.sqrt(len(v))
    d = dict(saved=m, lo=m - h, hi=m + h, sd=sd, each=v, groups=by)
    why = ['saved %.3f ms a frame [%.3f, %.3f], %d quartets, sd %.3f' % (m, m - h, m + h, len(v), sd), say, 'by pass: ' + ', '.join('%s %+.3f' % x for x in by.items() if abs(x[1]) >= .005)]
    if m < .5 and m + h < .75:
        return 'CLOSE', why, d
    if m - h >= .5:
        return 'GO ON', why + ['next: the capture flight%s' % (', then a prototype' if m > .75 else '')], d
    need = next((k for k in range(5, 400) if (lambda e: m - e >= .5 or m < .5 and m + e < .75)(tq(k - 1) * sd / math.sqrt(k))), None)
    return 'OPEN', why + ['about %s quartets would settle it' % need if need else 'too near 0.5 ms to settle by more of the same'], d


def early(arm, rest):
    import subprocess
    here = os.path.dirname(os.path.abspath(__file__))
    if subprocess.run([sys.executable, '-I', os.path.join(here, 'early_generic.py'), '--early', '--arm', arm] + rest).returncode == 3:
        return 3
    B, bad, started = read(arm)
    if not bad:
        bad, say = state(B) if started else (['the probe did not start'], '')
        print('early: %d blocks; %s' % (len(B), say))
    if bad:
        print('EARLY ABORT: ' + '; '.join(bad))
        return 3
    return 0


def report(run, arm):
    try:
        err = json.load(open(os.path.join(arm, 'run.json'), encoding='utf-8-sig')).get('error') or ''
    except (OSError, ValueError):
        err = ''
    v, why, d = judge(arm, err)
    f = os.path.join(run, 'readout-vrsceil')
    json.dump(dict(verdict='%s. %s' % (v, '; '.join(why)), word=v, **d), open(f + '.json', 'w', encoding='utf-8'), indent=1)
    open(f + '.md', 'w', encoding='utf-8').write('# VRS ceiling: %s\n\n%s\n' % (v, '\n\n'.join(why)))
    print('\n'.join(why) + '\nVERDICT vrsceil: %s' % v)
    return v


def selftest():
    import random

    def fly(save, sd=.15, ps=.25, reps=(1, 8), cut=False, line='', fail=0, error=''):
        r, d = random.Random(5), tempfile.mkdtemp()
        arm = os.path.join(d, 'rig', 'vrsceil_v_x_off')
        os.makedirs(arm)
        L, t = [], 36000
        for n in reps if not line else ():
            L += ['-- MEASURE-ONLY VRS probe, LOSSY in its ON blocks (vrs_probe.h, R139 / R140): %d blocks of 5 s (arms 0x4 x %d quartets), rate 2x2, views 0xc, ring 0.0 deg, settle 1500 ms --' % (4 * n, n),
                  '  vrs probe: started (device single-threaded, gaze not available: ring centre = viewport centre, render thread 1)', '  vrs probe: baseline pass list (GPU pass timing with statistics, 5 s, probe off):']
            for q in range(n):
                e = r.gauss(0, sd)
                for i, on in enumerate((0, 1, 1, 0) if q % 2 == 0 else (1, 0, 0, 1)):
                    k = ps if on else 1
                    L.append('  vrs probe block %d/%d A%d %s rep %d: 290 frames (290 with stats), GPU busy %.3f ms span 16.900; applies %d, re-applies 12, NvAPI failures %d, no surface 0, TerrainContexts 580, map uploads 2 (waited 0), our render-thread 3.1 us/frame;'
                             ' gbmain/F 1.500/%.2fM ssao/F 0.400/%.2fM light/F 0.300/%.2fM casc01 0.900/0.00M' % (4 * q + i + 1, 4 * n, 2 if on else 0, 'ON ' if on else 'OFF', q, 15 - (save + e) * on, 900 * on, fail * on, 2.5 * k, 1.27 * k, 1.27 * k))
            L += ['  vrs probe: ended early (frames stopped)'] if cut else []
            L += ['vrs probe arm A2 (all raster before DLSS; passes 0x3f, rate 2x2, views 0xc): frame GPU busy -0.400 ms (SE 0.05, 8 quartets);', 'vrs probe gate: UNDECIDED (A2 and A4 must both be measured; A2 8 quartets, A4 0)', '  vrs probe: stopped', '==== suite finished ====']
        L += [line] if line else []
        open(os.path.join(arm, 'DcsQvCull.log'), 'w').write('\n'.join('%02d:%02d:%02d.000 %s' % ((t + i) // 3600, (t + i) // 60 % 60, (t + i) % 60, l) for i, l in enumerate(L)))
        open(os.path.join(arm, 'run.json'), 'w').write(json.dumps(dict(error=error) if error else {}))
        return report(d, arm)
    T = [('GO ON', dict(save=1.1)), ('CLOSE', dict(save=.3)), ('OPEN', dict(save=.62)), ('INVALID', dict(save=.05, ps=.97)), ('INVALID', dict(save=1, fail=3)), ('INVALID', dict(save=1, cut=True)), ('NO DATA', dict(save=1, reps=(1, 2))),
         ('INVALID', dict(save=1, line='vrs probe: not in this build ([Suite] VrsProbe ignored)')), ('INVALID', dict(save=1, line='perf: nothing')), ('INVALID', dict(save=1, error='watchdog ABORT (INVALID): x'))]
    for n, (want, kw) in enumerate(T):
        got = fly(**kw)
        assert got == want, (n, want, got)
    print('SELFTEST OK, %d cases' % len(T))
    return 0


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--run')
    p.add_argument('--arm')
    p.add_argument('--early', action='store_true')
    p.add_argument('--selftest', action='store_true')
    a, rest = p.parse_known_args()
    if a.selftest:
        return selftest()
    if a.early:
        return early(a.arm, rest)
    A = sorted(os.path.dirname(x) for x in glob.glob(os.path.join(glob.escape(a.run), 'rig', 'vrsceil_*', 'run.json')))
    if not A:
        print('VERDICT vrsceil: NO DATA, no arm')
        return 0
    report(a.run, A[-1])
    return 0


if __name__ == '__main__':
    sys.exit(main())
