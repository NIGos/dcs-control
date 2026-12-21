"""readout_i34mon.py: read-out of the GitHub #34 monitor start set (fly-r12-i34mon.ps1): does the frame rate make a periodic
square wave under an outside frame cap, in which arm, and which module lines change state at the same times.

  py -3 -I readout_i34mon.py --run <live\\i34mon\\<stamp> folder> [--cap <fps>] [--out <file.md>]

Writes <run>\\readout-i34mon.md and <run>\\readout-i34mon.json ({"item", "verdict", "arms"}). Exit 0 when written, 2 on bad
arguments. Standard library only.

PRE-REGISTERED (written 2026-12-13, before any of these starts flew; not to be changed after a flight; an amendment is labelled
and dated here BEFORE the flight it applies to). The question (GitHub #34, a 2D / monitor user, NVIDIA panel cap 100 fps, DCS
maxFPS 300): with Engine Optimizations on the fps steps between ~65, 80 and 100 in a very regular square wave; off it holds
100. Hypothesis under test, not assumed: a periodic controller of the module (the GPU-bound governor's trials / rechecks, or
a timer: timer cache, VRAM census, trees by limit) fights the outside cap. Known difference from the user: the cap here is
DCS's own maxFPS (the NVIDIA panel of this PC is not changed), so the limiter sits in DCS, not in the driver.

Arms (one DCS start each, the same monitor profile, Engine Optimizations on, F1, a steady mission, [Log] PerfIntervalSec=1):
  eng    engine on, governor as shipped ([Governor] Enabled default 1)
  gov0   engine on, [Governor] Enabled=0
  off    engine on at load, then the kill switch (Alt+Shift+F11) at FLY + ~20 s: module loaded, engine off
Window per arm: from FLY + SETTLE_S (off: the later of that and the kill switch's confirming line + KILL_SETTLE_S) to the last
perf line before the close (run.json "closeAt" when present). The fps series is the module's perf lines ("perf: fps=").

Per arm validity (else INVALID, reason named; a missing folder / log is NO DATA):
  FLY in run.json; >= MIN_LINES perf lines in the window; the engine state of the perf lines ("engine=on|off") as the arm
  wants in >= STATE_SHARE of the window lines; off: a "hotkey: engine optimizations OFF" line (the switch confirmed); gov0:
  a "governor: off ([Governor] Enabled=0)" line and governor=0 on every window perf line; DCS in front (foreground.tsv) in
  >= FRONT_MIN of the window samples (a missing foreground.tsv is INVALID: "foreground not sampled").
Per arm classification of the fps series:
  amplitude A = p95 - p5 of the window fps. Levels: mid = (p5 + p95) / 2, a switch up when fps >= mid + HYST after being
  <= mid - HYST, a switch down the other way. Periods = intervals between successive switches up. Spectrum: the series
  minus its mean, uniform spacing (the median line interval), DFT power of every bin k = 1..N/2; share = the largest bin
  with a period in [PERIOD_MIN, PERIOD_MAX] over the total power.
  OSCILLATING  A >= AMP_MIN and >= MIN_CYCLES switches up and the median period in [PERIOD_MIN, PERIOD_MAX] s and
               (the periods' coefficient of variation <= CV_MAX or the spectral share >= SPEC_SHARE_MIN)
  STEADY       A < AMP_MIN
  IRREGULAR    A >= AMP_MIN but not periodic by the rule above (dips, drift, single steps)
Cap binding: the off arm's p95 fps >= CAP_BIND x the set cap (--cap; run.json "cap" when not given): the series reaches
  the cap (p95, not the median, so an oscillating off arm still shows its cap). Not binding (an outside cap lower than the
  set one, or the scene below the cap) -> the overall verdict is NOT RESOLVED (cap), the arms still classified and printed.
Overall verdict (in this order):
  NOT RESOLVED (arm)       eng or off INVALID / NO DATA
  NOT RESOLVED (cap)       the set cap does not bind in the off arm
  OSCILLATION WITHOUT THE ENGINE      off OSCILLATING
  OSCILLATION: ENGINE, GOVERNOR-LINKED    eng OSCILLATING, gov0 valid and STEADY
  OSCILLATION: ENGINE, NOT THE GOVERNOR   eng OSCILLATING, gov0 OSCILLATING
  OSCILLATION: ENGINE (governor arm not resolved)   eng OSCILLATING, gov0 IRREGULAR / INVALID / NO DATA
  NOT RESOLVED (governor-off only)    eng STEADY, gov0 OSCILLATING
  NOT REPRODUCED           eng STEADY (gov0 not OSCILLATING)
  NOT RESOLVED (irregular) eng IRREGULAR
Module lines at the switches (REPORT, never a verdict): every DcsQvCull.log line in the window except perf / stats lines,
  grouped by its prefix (the text before the first ':'); per prefix the lines, the switches (up and down) with such a line
  within +-COINC_S, and the share expected by chance (lines x 2 COINC_S / window s, at most 1); "co-timed" when >= 3
  switches and share >= COINC_SHARE and share >= 2 x chance. The perf lines' governor stage changes are listed the same way
  (prefix "perf governor=").
"""
import argparse
import datetime as dt
import json
import math
import os
import re
import statistics
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

SETTLE_S = 40.0
KILL_SETTLE_S = 10.0
MIN_LINES = 100
STATE_SHARE = 0.95
FRONT_MIN = 0.90
AMP_MIN = 10.0
HYST = 2.5
MIN_CYCLES = 3
PERIOD_MIN = 5.0
PERIOD_MAX = 60.0
CV_MAX = 0.5
SPEC_SHARE_MIN = 0.25
CAP_BIND = 0.97
COINC_S = 2.0
COINC_SHARE = 0.5
ARMS = ('eng', 'gov0', 'off')

PERF_RX = re.compile(r'^(\d\d):(\d\d):(\d\d)(?:\.(\d+))? perf: fps=([\d.]+) .*?\bengine=(on|off) governor=(\d+)')
LINE_RX = re.compile(r'^(\d\d):(\d\d):(\d\d)(?:\.(\d+))? (.*)$')
KILL_RX = re.compile(r'hotkey: engine optimizations OFF')
GOV_OFF_RX = re.compile(r'governor: off \(\[Governor\] Enabled=0\)')


def lines(path):
    try:
        with open(path, encoding='utf-8', errors='replace') as fh:
            return fh.read().splitlines()
    except OSError:
        return []


def stamp(day, m):
    """datetime of a log line's HH:MM:SS(.ms) on the start's day; the caller rolls past midnight."""
    frac = float('0.' + m.group(4)) if m.group(4) else 0.0
    return day + dt.timedelta(hours=int(m.group(1)), minutes=int(m.group(2)), seconds=int(m.group(3)) + frac)


def timed(arm_lines, day):
    """[(t, text)] of a module log, rolling the day forward when the clock goes back past midnight."""
    out, prev, add = [], None, dt.timedelta(0)
    for l in arm_lines:
        m = LINE_RX.match(l)
        if not m:
            continue
        t = stamp(day, m) + add
        if prev and t < prev - dt.timedelta(hours=12):
            add += dt.timedelta(days=1); t += dt.timedelta(days=1)
        prev = t
        out.append((t, l))
    return out


def pct(v, p):
    s = sorted(v)
    if not s:
        return None
    k = (len(s) - 1) * p
    lo, hi = int(math.floor(k)), int(math.ceil(k))
    return s[lo] + (s[hi] - s[lo]) * (k - lo)


def switches(ts, fps):
    """[(t, 'up'|'down')] by the hysteresis rule (mid +- HYST), with the mid and the amplitude."""
    p5, p95 = pct(fps, 0.05), pct(fps, 0.95)
    mid = (p5 + p95) / 2.0
    state, out = None, []
    for t, f in zip(ts, fps):
        if f >= mid + HYST:
            if state == 'low':
                out.append((t, 'up'))
            state = 'high'
        elif f <= mid - HYST:
            if state == 'high':
                out.append((t, 'down'))
            state = 'low'
    return out, mid, p95 - p5


def spectral_share(ts, fps):
    """(share of the largest bin with a period in [PERIOD_MIN, PERIOD_MAX], its period s) over all bins 1..N/2."""
    n = len(fps)
    if n < 8:
        return 0.0, None
    gaps = [(b - a).total_seconds() for a, b in zip(ts, ts[1:])]
    d = statistics.median(gaps) if gaps else 1.0
    m = statistics.fmean(fps)
    x = [f - m for f in fps]
    pw = []
    for k in range(1, n // 2 + 1):
        re_ = sum(v * math.cos(2 * math.pi * k * i / n) for i, v in enumerate(x))
        im = sum(v * math.sin(2 * math.pi * k * i / n) for i, v in enumerate(x))
        pw.append((k, re_ * re_ + im * im))
    tot = sum(p for _, p in pw)
    if tot <= 0:
        return 0.0, None
    band = [(k, p) for k, p in pw if PERIOD_MIN <= n * d / k <= PERIOD_MAX]
    if not band:
        return 0.0, None
    k, p = max(band, key=lambda kp: kp[1])
    return p / tot, n * d / k


def classify(ts, fps):
    """(class, info dict) of one fps series."""
    sw, mid, amp = switches(ts, fps)
    ups = [t for t, w in sw if w == 'up']
    per = [(b - a).total_seconds() for a, b in zip(ups, ups[1:])]
    med = statistics.median(per) if per else None
    cv = (statistics.pstdev(per) / statistics.fmean(per)) if len(per) >= 2 and statistics.fmean(per) > 0 else None
    share, sper = spectral_share(ts, fps)
    info = dict(n=len(fps), amp=amp, mid=mid, p5=pct(fps, 0.05), p50=pct(fps, 0.5), p95=pct(fps, 0.95), ups=len(ups), switches=len(sw),
                period_med=med, period_cv=cv, spec_share=share, spec_period=sper, switch_times=[t.isoformat() for t, _ in sw])
    if amp < AMP_MIN:
        return 'STEADY', info
    if len(ups) >= MIN_CYCLES and med is not None and PERIOD_MIN <= med <= PERIOD_MAX and ((cv is not None and cv <= CV_MAX) or share >= SPEC_SHARE_MIN):
        return 'OSCILLATING', info
    return 'IRREGULAR', info


def foreground_share(path, s, e):
    rows = []
    for l in lines(path):
        p = l.split('\t')
        if len(p) < 2 or p[0] == 'time':
            continue
        try:
            t = dt.datetime.fromisoformat(p[0])
        except ValueError:
            continue
        if s <= t <= e:
            rows.append(p[1].strip() == '1')
    return (sum(rows) / len(rows)) if rows else None, len(rows)


def prefix_of(text):
    body = text.split(' ', 1)[1] if ' ' in text else text
    body = re.sub(r'^\[T\d+\]\s*', '', body)
    return body.split(':', 1)[0].strip()[:40] if ':' in body else body[:40]


def coincidence(tl, perf, sw, s, e):
    """REPORT rows: per prefix of the module lines in the window, the switches with such a line within +-COINC_S."""
    win = max(1.0, (e - s).total_seconds())
    groups = {}
    for t, l in tl:
        if not (s <= t <= e) or ' perf: ' in l or ' stats: ' in l:
            continue
        groups.setdefault(prefix_of(l), []).append(t)
    prev = None
    for t, f, eng, gov in perf:
        if prev is not None and gov != prev:
            groups.setdefault('perf governor=', []).append(t)
        prev = gov
    rows = []
    for k, ts in sorted(groups.items(), key=lambda kv: -len(kv[1])):
        hit = sum(1 for st, _ in sw if any(abs((x - st).total_seconds()) <= COINC_S for x in ts))
        share = hit / len(sw) if sw else 0.0
        chance = min(1.0, len(ts) * 2 * COINC_S / win)
        co = len(sw) >= 3 and share >= COINC_SHARE and share >= 2 * chance
        rows.append(dict(prefix=k, lines=len(ts), hit=hit, switches=len(sw), share=share, chance=chance, cotimed=co))
    return rows


def read_arm(folder, name):
    """(status, reason or '', info) of one arm folder."""
    rj = os.path.join(folder, 'run.json')
    if not os.path.isdir(folder) or not os.path.isfile(rj):
        return 'NO DATA', 'no arm folder / run.json', {}
    try:
        run = json.load(open(rj, encoding='utf-8-sig'))
    except (OSError, ValueError) as ex:
        return 'NO DATA', f'run.json unreadable ({ex})', {}
    if not run.get('fly'):
        return 'INVALID', 'no FLY (run.json "fly")', {'run': run}
    fly = dt.datetime.fromisoformat(str(run['fly'])[:19])
    ql = lines(os.path.join(folder, 'DcsQvCull.log'))
    if not ql:
        return 'NO DATA', 'no DcsQvCull.log', {'run': run}
    tl = timed(ql, dt.datetime(fly.year, fly.month, fly.day))
    tl = [(t, l) for t, l in tl if t >= fly - dt.timedelta(minutes=10)]
    s = fly + dt.timedelta(seconds=SETTLE_S)
    why = []
    if name == 'off':
        k = [t for t, l in tl if KILL_RX.search(l) and t >= fly - dt.timedelta(seconds=5)]
        if not k:
            why.append('kill switch not confirmed (no "hotkey: engine optimizations OFF" line after FLY)')
        else:
            s = max(s, k[0] + dt.timedelta(seconds=KILL_SETTLE_S))
    e = dt.datetime.fromisoformat(str(run['closeAt'])[:19]) if run.get('closeAt') else (tl[-1][0] if tl else s)
    perf = []
    for t, l in tl:
        m = PERF_RX.match(l)
        if m and s <= t <= e:
            perf.append((t, float(m.group(5)), m.group(6), int(m.group(7))))
    info = {'run': run, 'window': [s.isoformat(), e.isoformat()], 'lines': len(perf)}
    if len(perf) < MIN_LINES:
        why.append(f'{len(perf)} perf lines in the window (need >= {MIN_LINES})')
    want = 'off' if name == 'off' else 'on'
    if perf:
        st = sum(1 for x in perf if x[2] == want) / len(perf)
        info['engine_share'] = st
        if st < STATE_SHARE:
            why.append(f'engine={want} in {st:.2f} of the window lines (need >= {STATE_SHARE})')
    if name == 'gov0':
        if not any(GOV_OFF_RX.search(l) for _, l in tl):
            why.append('no "governor: off ([Governor] Enabled=0)" line')
        if any(x[3] != 0 for x in perf):
            why.append('a governor stage other than 0 in the window')
    fs, nf = foreground_share(os.path.join(folder, 'foreground.tsv'), s, e)
    info['front'] = fs; info['front_n'] = nf
    if fs is None:
        why.append('foreground not sampled (foreground.tsv)')
    elif fs < FRONT_MIN:
        why.append(f'DCS in front {fs:.2f} of {nf} samples (need >= {FRONT_MIN})')
    if perf:
        cls, ci = classify([x[0] for x in perf], [x[1] for x in perf])
        info.update(ci); info['class'] = cls
        sw = [(dt.datetime.fromisoformat(x), '') for x in ci['switch_times']]
        info['coincidence'] = coincidence(tl, perf, sw, s, e)
    if why:
        return 'INVALID', '; '.join(why), info
    return info['class'], '', info


def overall(res, cap):
    st = {k: res[k][0] for k in ARMS}
    for k in ('eng', 'off'):
        if st[k] in ('INVALID', 'NO DATA'):
            return f'NOT RESOLVED (arm: {k} {st[k]})'
    off_top = res['off'][2].get('p95')
    if not cap or off_top is None or off_top < CAP_BIND * cap:
        return f'NOT RESOLVED (cap: the off arm p95 {off_top if off_top is None else round(off_top, 1)} fps against the set cap {cap})'
    if st['off'] == 'OSCILLATING':
        return 'OSCILLATION WITHOUT THE ENGINE'
    if st['eng'] == 'OSCILLATING':
        if st['gov0'] == 'STEADY':
            return 'OSCILLATION: ENGINE, GOVERNOR-LINKED'
        if st['gov0'] == 'OSCILLATING':
            return 'OSCILLATION: ENGINE, NOT THE GOVERNOR'
        return 'OSCILLATION: ENGINE (governor arm not resolved)'
    if st['eng'] == 'STEADY':
        return 'NOT RESOLVED (governor-off only)' if st['gov0'] == 'OSCILLATING' else 'NOT REPRODUCED'
    return 'NOT RESOLVED (irregular)'


def f1(v, d=1):
    return 'n/a' if v is None else f'{v:.{d}f}'


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--cap', type=float, default=0.0)
    ap.add_argument('--out', default='')
    a = ap.parse_args(argv)
    if not os.path.isdir(a.run):
        print(f'no run folder {a.run}'); return 2
    res = {k: read_arm(os.path.join(a.run, k), k) for k in ARMS}
    cap = a.cap or next((float(r[2]['run'].get('cap') or 0) for r in res.values() if r[2].get('run')), 0.0)
    verdict = overall(res, cap)
    md = [f'# Read-out i34mon: {os.path.basename(os.path.normpath(a.run))}', '', f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_i34mon.py.',
          '', f'**Verdict: {verdict}**', '', f'Set cap: {cap} fps (DCS maxFPS; the user\'s cap is the NVIDIA panel: known difference).', '',
          '| arm | class | fps p5 / p50 / p95 | amplitude | switches up | median period s | period cv | spectral share (period s) | lines | front | reason |',
          '|---|---|---|---|---|---|---|---|---|---|---|']
    for k in ARMS:
        st, why, i = res[k]
        md.append(f'| {k} | **{st}** | {f1(i.get("p5"))} / {f1(i.get("p50"))} / {f1(i.get("p95"))} | {f1(i.get("amp"))} | {i.get("ups", "n/a")} | '
                  f'{f1(i.get("period_med"))} | {f1(i.get("period_cv"), 2)} | {f1(i.get("spec_share"), 2)} ({f1(i.get("spec_period"))}) | {i.get("lines", 0)} | '
                  f'{f1(i.get("front"), 2)} | {why} |')
    md += ['', '## Module lines at the switches (REPORT)', '']
    for k in ARMS:
        rows = res[k][2].get('coincidence') or []
        md.append(f'### {k} ({res[k][2].get("switches", 0)} switches)')
        md.append('')
        if not rows:
            md += ['- none', '']
            continue
        md += ['| prefix | lines | switches with a line within +-2 s | share | chance | co-timed |', '|---|---|---|---|---|---|']
        md += [f'| {r["prefix"]} | {r["lines"]} | {r["hit"]} / {r["switches"]} | {r["share"]:.2f} | {r["chance"]:.2f} | {"**yes**" if r["cotimed"] else "no"} |' for r in rows[:25]]
        md.append('')
    out = a.out or os.path.join(a.run, 'readout-i34mon.md')
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    js = {'item': 'i34mon', 'verdict': verdict, 'cap': cap,
          'arms': {k: {'status': res[k][0], 'reason': res[k][1], **{x: res[k][2].get(x) for x in ('p5', 'p50', 'p95', 'amp', 'ups', 'period_med', 'period_cv', 'spec_share', 'spec_period', 'lines', 'front')},
                       'cotimed': [r['prefix'] for r in (res[k][2].get('coincidence') or []) if r['cotimed']]} for k in ARMS}}
    with open(os.path.join(a.run, 'readout-i34mon.json'), 'w', encoding='utf-8') as fh:
        json.dump(js, fh, indent=2)
    print(f'VERDICT i34mon: {verdict}')
    print('wrote', out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
