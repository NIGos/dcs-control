r"""readout_i34mod.py (2026-12-13, written before any flight of this item): GitHub #34, is the engine module merely LOADED a
frame-time cost, and how much of the shipped engine's gain is left against DCS WITHOUT the module (not against the kill
switch, which keeps the module loaded). Nothing before this measured "module absent".

  py -3 -I readout_i34mod.py --run <round>                    writes <round>\readout-i34mod.md / .json
  py -3 -I readout_i34mod.py --early --arm <run>\early --arm-name <arm>   the in-flight watchdog (exit 0 OK, 3 ABORT)

PRE-REGISTERED (fly-r12-i34mod.ps1, 8 DCS starts, production module: engineDevMode off, the trial's own payload and the
app's own ini, as a user has it; FG off, DLSS 5 off, the pilot's Quad Views, maxFPS and refresh as found):
  scenes      census_f4_germany_f2.miz (C: near the refresh, GPU-limited) then heavy_germany_f4.miz (H: CPU-bound).
  order       cni1 cal1 cal2 cni2, hni1 hal1 hal2 hni2 (each scene drift-balanced: ni al al ni).
  arms        ni = Engine Optimizations off and nothing else that needs the module: the module is NOT installed;
              al = Engine Optimizations as the pilot ships them (the module loaded).
  per start   F2 lead, settle 12 s, capture 1 (ETW DxgKrnl present packets of DCS.exe, 20 s), then in al the engine kill
              switch (Alt+Shift+F11, engine OFF, module still loaded), 5 s, capture 2 (20 s), the switch back ON.
              ni presses nothing; its two captures are at the same moments of the start.
  states      ni capture 1 and 2 = NI; al capture 1 = ON, capture 2 = OFF (the module's "hotkey: engine optimizations OFF"
              line after capture 1's mark and before capture 2's, else the start is INVALID).
  measure     per capture: mean present interval (ms) and doubled share (intervals > 1.5 x the median of the scene's NI
              captures, so the threshold does not depend on the arm).
  per scene   OVERHEAD = OFF captures (al, capture 2) minus NI captures 2 (time-matched): the module loaded, every part off,
              against no module.  GAIN_VS_ABSENT = ON (al, capture 1) minus NI captures 1.  GAIN_VS_SWITCH = ON minus OFF
              inside each al start (what every earlier "stock vs all" measured).
  verdict     per scene on OVERHEAD (2 OFF vs 2 NI captures):
              COST       mean d >= +0.30 ms AND each OFF capture >= +0.15 ms over each NI capture,
                         OR doubled d >= +3.0 points with each OFF over each NI by >= 1.5 points
              NO COST    |mean d| < 0.20 ms AND |doubled d| < 2.0 points
              NOT RESOLVED otherwise.  A scene with a start INVALID or missing: INVALID / NO DATA (never NO COST).
              Overall: COST if a scene says COST; NO COST if both say NO COST; else the weakest.
  INVALID     ni start with a DcsQvCull.log line after its DCS start (the module was installed); al start without one;
              al engine state not confirmed; a capture failed or has < 300 intervals; capture fps > 1.05 x the refresh
              (taken as 1000 / the NI median rounded to the nearest of 72 / 80 / 90 / 120 Hz).
  REPORT      GAIN_VS_ABSENT and GAIN_VS_SWITCH per scene; OVERHEAD as % of the NI interval; DCS maxFPS per start.
Exit code: 0 NO COST, 1 COST, 2 NOT RESOLVED / INVALID, 3 no input.
"""
import argparse
import glob
import json
import os
import re
import statistics
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block4 as b4  # noqa: E402  (present_intervals, etw_status, started)
import readout_block1 as rb  # noqa: E402  (marks, qvlog, lines, timed)

ETWCAP = r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ\tools\etw\etwcap.ps1'
ORDER = ['cni1', 'cal1', 'cal2', 'cni2', 'hni1', 'hal1', 'hal2', 'hni2']
SCENES = {'C': 'census F1 (near the refresh)', 'H': 'heavy (CPU-bound)'}
MIN_IV = 300
HK_RX = re.compile(r'hotkey: engine optimizations (ON|OFF)\b')
MAXFPS_RX = re.compile(r"\[\s*'maxFPS'\s*\]\s*=\s*(\d+)")
RATES = (72, 80, 90, 120)
REFRESH_HZ = 90


def export(d):
    if os.path.exists(os.path.join(d, 'dump.txt')) or not os.path.exists(os.path.join(d, 'status.json')):
        return
    subprocess.run(['pwsh', '-NoProfile', '-File', ETWCAP, '-ExportOnly', d], check=False,
                   creationflags=getattr(subprocess, 'BELOW_NORMAL_PRIORITY_CLASS', 0))


def capture(arm, k):
    """(intervals or None, problem or '')."""
    d = os.path.join(arm, f'etw-present{k}')
    if not os.path.isdir(d):
        return None, f'etw-present{k} missing'
    export(d)
    bad, _ = b4.etw_status(d)
    # Amendment 2026-12-13 09:30 (instrument only, decided on capture status before any interval was read): capture 1's
    # merge ends after capture 2 has started (20 s capture + ~15 s stop/merge > the 22 s gap), so capture 1's post-stop check
    # sees capture 2's sessions of the same names. Capture 1 stopped normally ("xperf -stop" lines, merged trace.etl):
    # accepted when that is its only problem and capture 2 exists.
    if bad and k == 1 and 'sessions still running after stop: DcsCtlUser, DcsCtlSched' in bad \
            and os.path.isdir(os.path.join(arm, 'etw-present2')) and os.path.exists(os.path.join(d, 'trace.etl')):
        bad = ''
    if bad:
        return None, f'etw-present{k}: {bad}'
    iv = b4.present_intervals(os.path.join(d, 'dump.txt'))
    if len(iv) < MIN_IV:
        return None, f'etw-present{k}: {len(iv)} intervals (< {MIN_IV})'
    return iv, ''


def module_lines(arm):
    s0 = b4.started(arm)
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    return [(t, l) for t, l in tl if s0 is None or t >= s0]


def start(arm, name):
    out = dict(name=name, folder=arm, problems=[], caps={})
    ni = 'ni' in name
    ml = module_lines(arm)
    if ni and ml:
        out['problems'].append(f'{len(ml)} DcsQvCull.log line(s) after the DCS start: the module was installed')
    if not ni and not ml:
        out['problems'].append('no DcsQvCull.log line after the DCS start: the module was not installed')
    mf = [int(m.group(1)) for l in rb.lines(os.path.join(arm, 'dcs.log')) for m in [MAXFPS_RX.search(l)] if m]
    out['maxFPS'] = mf[-1] if mf else None
    if not ni:
        mk = dict((lab, t) for t, lab in rb.marks(arm))
        t1, t2 = mk.get('etw 1'), mk.get('etw 2')
        offs = [l for t, l in ml if t1 and t2 and t1 < t < t2 and HK_RX.search(l) and HK_RX.search(l).group(1) == 'OFF']
        if not offs:
            out['problems'].append('engine OFF not confirmed between capture 1 and 2 (no "hotkey: engine optimizations OFF")')
    for k in (1, 2):
        iv, why = capture(arm, k)
        if why:
            out['problems'].append(why)
        else:
            out['caps'][k] = iv
    return out


def summ(iv, ref):
    return dict(n=len(iv), mean=statistics.fmean(iv), doubled=100.0 * sum(1 for x in iv if x > 1.5 * ref) / len(iv))


def judge_scene(sc, starts):
    names = [n for n in ORDER if n[0] == sc.lower()]
    got = {n: starts.get(n) for n in names}
    res = dict(scene=SCENES[sc], verdict=None, notes=[])
    if any(v is None for v in got.values()):
        res['verdict'] = 'NO DATA'
        res['notes'].append('missing: ' + ', '.join(n for n, v in got.items() if v is None))
        return res
    bad = [f'{n}: {p}' for n, v in got.items() for p in v['problems']]
    if bad:
        res['verdict'] = 'INVALID'
        res['notes'] += bad
        return res
    ni = [got[n] for n in names if 'ni' in n]
    al = [got[n] for n in names if 'al' in n]
    ref = statistics.median([x for s in ni for k in (1, 2) for x in s['caps'][k]])
    # Amendment 2026-12-13 09:50 (instrument): the refresh is this PC's Pimax rate, 90 Hz (the rig switches nothing; issue34
    # 12-09 flew the same). Inferring it from the NI median was wrong: census F1 is CPU-limited here (NI ~66 fps), so the
    # guess said 72 Hz and flagged every ON capture over 75.6 fps.
    hz = REFRESH_HZ
    S = {n: {k: summ(v['caps'][k], ref) for k in (1, 2)} for n, v in got.items()}
    for n, v in S.items():
        for k, x in v.items():
            if 1000.0 / x['mean'] > hz * 1.05:
                res['notes'].append(f'{n} capture {k}: {1000.0 / x["mean"]:.1f} fps > {hz} Hz x 1.05')
                res['verdict'] = 'INVALID'
    if res['verdict']:
        return res
    nin = [n for n in names if 'ni' in n]
    aln = [n for n in names if 'al' in n]
    off = [S[n][2] for n in aln]; ni2 = [S[n][2] for n in nin]
    on = [S[n][1] for n in aln]; ni1 = [S[n][1] for n in nin]
    m = lambda xs, f: statistics.fmean(x[f] for x in xs)
    d_mean = m(off, 'mean') - m(ni2, 'mean'); d_dbl = m(off, 'doubled') - m(ni2, 'doubled')
    sep_mean = min(o['mean'] - q['mean'] for o in off for q in ni2)
    sep_dbl = min(o['doubled'] - q['doubled'] for o in off for q in ni2)
    if (d_mean >= 0.30 and sep_mean >= 0.15) or (d_dbl >= 3.0 and sep_dbl >= 1.5):
        v = 'COST'
    elif abs(d_mean) < 0.20 and abs(d_dbl) < 2.0:
        v = 'NO COST'
    else:
        v = 'NOT RESOLVED'
    res.update(verdict=v, refresh_hz=hz, ni_median_ms=ref,
               overhead_ms=d_mean, overhead_pct=100.0 * d_mean / m(ni2, 'mean'), overhead_doubled_pts=d_dbl,
               overhead_sep_ms=sep_mean, overhead_sep_pts=sep_dbl,
               gain_vs_absent_ms=m(on, 'mean') - m(ni1, 'mean'), gain_vs_absent_pct=100.0 * (m(ni1, 'mean') / m(on, 'mean') - 1),
               gain_vs_switch_ms=statistics.fmean(S[n][1]['mean'] - S[n][2]['mean'] for n in aln),
               captures={n: S[n] for n in names}, maxFPS={n: got[n]['maxFPS'] for n in names})
    return res


def render(out):
    r = ['# readout i34mod (GitHub #34: the module loaded vs not installed)', '', f'**VERDICT {out["verdict"]}**', '']
    for sc, s in out['scenes'].items():
        r.append(f'## {s["scene"]}: {s["verdict"]}')
        for n in s.get('notes', []):
            r.append(f'- {n}')
        if 'overhead_ms' in s:
            r.append(f'- refresh {s["refresh_hz"]} Hz (NI median {s["ni_median_ms"]:.2f} ms)')
            r.append(f'- OVERHEAD (module loaded, engine off, vs not installed): {s["overhead_ms"]:+.3f} ms ({s["overhead_pct"]:+.2f} %), '
                     f'doubled {s["overhead_doubled_pts"]:+.1f} points; separation {s["overhead_sep_ms"]:+.3f} ms / {s["overhead_sep_pts"]:+.1f} points')
            r.append(f'- GAIN vs not installed: {s["gain_vs_absent_ms"]:+.3f} ms ({s["gain_vs_absent_pct"]:+.1f} % fps); '
                     f'vs the kill switch: {s["gain_vs_switch_ms"]:+.3f} ms')
            for n, c in s['captures'].items():
                r.append(f'  - {n}: c1 {c[1]["mean"]:.3f} ms dbl {c[1]["doubled"]:.1f} % (n {c[1]["n"]}), c2 {c[2]["mean"]:.3f} ms dbl {c[2]["doubled"]:.1f} % (n {c[2]["n"]}); maxFPS {s["maxFPS"][n]}')
        r.append('')
    return '\n'.join(r) + '\n'


def overall(vs):
    if 'COST' in vs:
        return 'COST'
    if all(v == 'NO COST' for v in vs):
        return 'NO COST'
    for w in ('NO DATA', 'INVALID', 'NOT RESOLVED'):
        if w in vs:
            return w
    return 'NOT RESOLVED'


def early_main(a):
    import early  # noqa: E402
    probs, info = early.common(a.arm, None, module='ni' not in a.arm_name, need_marks=False)
    return early.finish(probs, info)


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument('--run')
    ap.add_argument('--also', action='append', default=[])  # rounds that re-flew single starts: a start missing or INVALID in --run is taken from them
    ap.add_argument('--early', action='store_true')
    ap.add_argument('--arm')
    ap.add_argument('--arm-name', default='')
    ap.add_argument('--item', default='')
    ap.add_argument('--min-fps', default=None)
    ap.add_argument('--plan', default=None)
    a, _ = ap.parse_known_args(argv)
    if a.early:
        import early
        return early.guarded(lambda _argv: early_main(a), argv)
    if not a.run:
        ap.error('--run')
    starts = {}
    for n in ORDER:
        for run in [a.run] + a.also:
            f = sorted(x for x in glob.glob(os.path.join(run, 'rig', f'*i34mod_{n}_*')) if os.path.isdir(x))
            if f:
                s = start(f[-1], n)
                if n not in starts or (starts[n]['problems'] and not s['problems']):
                    starts[n] = s
    if not starts:
        print('no rig\\*i34mod_* arm in', a.run)
        return 3
    scenes = {sc: judge_scene(sc, starts) for sc in SCENES}
    out = dict(verdict=overall([s['verdict'] for s in scenes.values()]), scenes=scenes)
    md = render(out)
    with open(os.path.join(a.run, 'readout-i34mod.md'), 'w', encoding='utf-8') as fh:
        fh.write(md)
    with open(os.path.join(a.run, 'readout-i34mod.json'), 'w', encoding='utf-8') as fh:
        json.dump(out, fh, indent=1, default=str)
    print(md)
    print('VERDICT i34mod: %s' % out['verdict'])
    return {'NO COST': 0, 'COST': 1, 'NO DATA': 3}.get(out['verdict'], 2)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
