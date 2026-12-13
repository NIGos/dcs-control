"""readout_terrab.py: read-out of the r10 CPU Opt terrain lookup A/B (fly-r10-terrab.ps1, 2026-12-10).

  py -3 -I readout_terrab.py --run <round> [--out <md>]
  py -3 -I readout_terrab.py --check-source [--repo <checkout>]     every lib.rs literal read below is in the source

Writes <round>\\readout-terrab.md and <round>\\readout-terrab.json ({"item", "verdict", "pairs", "starts", ...}). Exit 0 (any
verdict), 2 on bad arguments. Read only; standard library + readout_block1.

The question: CPU Opt's terrain lookup hook (edterrain4.dll 0x15870, TerrainLookupOpt=1, our flat-hash scan) replaces DCS's
lookup, which is reached only when map objects are destroyed / removed. On 2.9.33 it runs (20261210-1031: 15793 calls,
~270 us/call, terr_hits 0) but DCS's own lookup was never timed. TerrainLookupOpt=2 (r10/integ, this round) runs DCS's
original inside the same hook and times it in the same counters (terr_calls, terr_us), and checks mode 1's hits=0: it reads
DCS's target set size (this+0x220, size +0x10) around the original and counts the chunks our scan would match, without
inserting (terr_set_grow, terr_shadow, terr_shadow_miss; the scan runs on every call that grew the set and on 1 call in 16
otherwise, outside the timed region).

The starts (fly-r10-terrab.ps1): 6 DCS starts on census_f4_germany_f2_terrproof.miz with fly-r10-terrproof.ps1's schedule,
[Log] PerfIntervalSec=1, the pilot profile with engineCpuOptTerrain on (the app writes TerrainLookupOpt=1) and, per start,
DCSC_CPU_OPT_TERRAIN_MODE in DCS's launch environment (the rig's per-arm tapEnv): arms t2a, t1a, t2b, t1b, t2c, t1c in that
order (mode 2, 1, 2, 1, 2, 1); pairs (t2a, t1a), (t2b, t1b), (t2c, t1c).

PRE-REGISTERED (2026-12-10, written before any terrab start flew).
  A start is USABLE when: its arm folder terrab_<arm>_MMDD-HHMM_(on|off) exists (the newest is read), the rig reports no
  error for it (run.json error / stopError / awakeAbort), DcsCpuOpt.log was copied and written during this start (copy
  meta writtenThisStart not false), its last "event=init " line names the arm's mode (terrain_mode=<m>(env); the terrain
  status flat_hash@ for mode 1, measure_orig@ for mode 2, in the init line or the deferred event=terrain_init), every
  interval line carrying terr_calls says terr_mode=<m> (at least one does), and the start's terr_calls total is > 0.
  Per start: us/call = sum(terr_us) / sum(terr_calls) over the interval lines of this start (the counters cover the same
  calls in both modes: the timed original in mode 2, the replacement with its fallback in mode 1).
  Frames: the DcsQvCull.log perf lines (1 s) whose time is in [FLY + 55 s, FLY + 80 s] (FLY = run.json "fly"; the trigger
  fires at mission time 60 s, ~FLY + 58 s): worst frame time = the largest p95, worst fps = the smallest fps; at least 10
  lines, else the start has no frame numbers.
  Pair i: d_i = us/call(mode 1) - us/call(mode 2). Over the 3 pairs: mean d, s = sample sd, one-sided 95 % bounds
  mean +- t(0.95, 2) * s / sqrt(3), t = 2.920.
  VERDICT, in this order:
    KILL (correctness)  any usable mode-2 start with terr_shadow_miss > 0 (DCS grew its set by more than our scan would
                        insert: mode 1 leaves another set than DCS).
    NOT RESOLVED        fewer than 3 pairs with both starts usable.
    KILL                lower bound > 0 (mode 1 slower per call).
    GO (keep)           upper bound < 0 AND frames not worse: every pair has frame numbers for both starts, mean over
                        the pairs of (worst frame time mode 1 - mode 2) <= +2.0 ms and mean of (worst fps mode 1 -
                        mode 2) >= -1.0 fps.
    NOT RESOLVED        otherwise (the reason is named: bounds straddle 0, or faster per call but frames worse / missing).
  REPORT only: terr_hits of the mode-1 starts (0 expected), terr_set_grow / terr_grow_calls / terr_shadow_calls /
  terr_shadow / terr_shadow_fail of the mode-2 starts, the clean exit (exitrule), the per-start calls and totals.
  Known bias, said in advance: mode 2's sampled shadow scan (1 call in 16 plus every growing call, ~1/16 of a mode-1 scan)
  costs mode-2 frames a little, so the frame check leans slightly towards mode 1; the us/call comparison is not affected
  (the scan is outside the timed region).
"""
import argparse
import datetime as dt
import json
import math
import os
import re
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb     # noqa: E402

ITEM = 'terrab'
REPO_DEFAULT = r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r10-integ'
ARMS = (('t2a', 2), ('t1a', 1), ('t2b', 2), ('t1b', 1), ('t2c', 2), ('t1c', 1))
PAIRS = (('t2a', 't1a'), ('t2b', 't1b'), ('t2c', 't1c'))
MODE_OF = dict(ARMS)
WINDOW_S = (55.0, 80.0)
MIN_WINDOW_LINES = 10
T95_DF2 = 2.919985580355516     # one-sided 95 %, 2 degrees of freedom
FT_TOL_MS = 2.0
FPS_TOL = 1.0
STATUS = {1: 'flat_hash@', 2: 'measure_orig@'}
FIELD_RX = re.compile(r'\b(terr_[a-z_]+)=(\d+(?:\.\d+)?)%?')
MODE_RX = re.compile(r'\bterrain_mode=(\d+)(\(env\))?')
TERRAIN_RX = re.compile(r'\bterrain=(\S+)')
SUMS = ('terr_calls', 'terr_us', 'terr_hits', 'terr_set_grow', 'terr_grow_calls', 'terr_shadow_calls', 'terr_shadow',
        'terr_shadow_miss', 'terr_shadow_fail')
# (literal, file) every format the reader depends on, checked by --check-source against r10/integ
SOURCE = (
    ('measure_orig@0x{:x}(ins=0x{:x},by={})', 'native/dcs-cpu-opt/src/lib.rs'),
    ('flat_hash@0x{:x}(ins=0x{:x},by={})', 'native/dcs-cpu-opt/src/lib.rs'),
    ('event=terrain_init {}', 'native/dcs-cpu-opt/src/lib.rs'),
    (' terrain={} terrain_mode={}{} route=', 'native/dcs-cpu-opt/src/lib.rs'),
    ('"(env)"', 'native/dcs-cpu-opt/src/lib.rs'),
    ('DCSC_CPU_OPT_TERRAIN_MODE', 'native/dcs-cpu-opt/src/lib.rs'),
    (' terr_calls={} terr_core={:.2}% terr_hits={} terr_rebuilds={}/{} terr_mode={} terr_us={:.0}{}', 'native/dcs-cpu-opt/src/lib.rs'),
    (' terr_set_grow={} terr_grow_calls={} terr_shadow_calls={} terr_shadow={} terr_shadow_miss={} terr_shadow_fail={}', 'native/dcs-cpu-opt/src/lib.rs'),
    ('const TERRAIN_SET_SIZE_OFF: usize = 0x220 + 0x10;', 'native/dcs-cpu-opt/src/lib.rs'),
    ('const TERRAIN_SHADOW_SAMPLE: u64 = 16;', 'native/dcs-cpu-opt/src/lib.rs'),
)


def find_arm(run, arm_name, item=ITEM):
    rig = os.path.join(run, 'rig') if os.path.isdir(os.path.join(run, 'rig')) else run
    rx = re.compile(rf'^{re.escape(item)}_{re.escape(arm_name)}_\d{{4}}-\d{{4}}_(on|off)$')
    if not os.path.isdir(rig):
        return None, []
    found = sorted((os.path.join(rig, d) for d in os.listdir(rig) if rx.match(d) and os.path.isdir(os.path.join(rig, d))), reverse=True)
    return (found[0] if found else None), found[1:]


def cpu_segment(ls):
    """This start's lines: from the last "event=init " on."""
    k = max((i for i, l in enumerate(ls) if l.startswith('event=init ')), default=None)
    return ls[k:] if k is not None else []


def fields(line):
    return {m.group(1): float(m.group(2)) for m in FIELD_RX.finditer(line)}


def cpu_start(arm, mode):
    """(numbers, problems): the CPU Opt counters of this start and why it is not usable."""
    probs = []
    meta = {}
    try:
        meta = json.load(open(os.path.join(arm, 'DcsCpuOpt.copy.json'), encoding='utf-8-sig'))
    except Exception:
        pass
    p = os.path.join(arm, 'DcsCpuOpt.log')
    if not os.path.exists(p):
        return {}, ['no DcsCpuOpt.log in the arm folder' + (f' ({meta.get("why")})' if meta.get('why') else '')]
    if meta.get('writtenThisStart') is False:
        probs.append(f'DcsCpuOpt.log not written during this start (last write {meta.get("lastWrite")})')
    seg = cpu_segment(rb.lines(p))
    if not seg:
        return {}, probs + ['no "event=init" line in DcsCpuOpt.log']
    init = seg[0]
    mm = MODE_RX.search(init)
    if not mm:
        probs.append('the init line has no terrain_mode= (a DLL without TerrainLookupOpt=2)')
    elif int(mm.group(1)) != mode or not mm.group(2):
        probs.append(f'init terrain_mode={mm.group(1)}{mm.group(2) or ""}, want {mode}(env)')
    tm = TERRAIN_RX.search(init)
    late = next((l[len('event=terrain_init '):].strip() for l in seg if l.startswith('event=terrain_init ')), None)
    status = late if (tm and tm.group(1) == 'deferred' and late) else (tm.group(1) if tm else late)
    if not status or not status.startswith(STATUS[mode]):
        probs.append(f'terrain status {status!r}, want {STATUS[mode]}... (mode {mode})')
    lines = [fields(l) for l in seg if l.startswith('event=interval') and 'terr_calls=' in l]
    n = {k: 0.0 for k in SUMS}
    bad_mode = 0
    for f in lines:
        if f.get('terr_mode') != mode:
            bad_mode += 1
        for k in SUMS:
            n[k] += f.get(k, 0.0)
    if not lines:
        probs.append('no interval line with terr_calls')
    elif bad_mode:
        probs.append(f'{bad_mode} of {len(lines)} interval line(s) without terr_mode={mode}')
    if n['terr_calls'] <= 0:
        probs.append('terr_calls 0 in this start (no map object destroyed / removed reached the hook)')
    n['lines'] = len(lines)
    n['us_per_call'] = n['terr_us'] / n['terr_calls'] if n['terr_calls'] > 0 else None
    n['status'] = status
    return n, probs


def fly_time(arm):
    f = rb.run_json(arm).get('fly')
    try:
        return rb.naive(f) if f else None
    except ValueError:
        return None


def frames(arm):
    """{fly, n, worst_ft, worst_fps} in [FLY + 55, FLY + 80] s, or with a 'why' when there are no frame numbers."""
    fly = fly_time(arm)
    if not fly:
        return {'why': 'no FLY time in run.json'}
    pf = rb.perf_p95(rb.timed(arm, rb.lines(rb.qvlog(arm))))
    lo, hi = fly + dt.timedelta(seconds=WINDOW_S[0]), fly + dt.timedelta(seconds=WINDOW_S[1])
    win = [(t, fps, p95) for t, fps, p95 in pf if lo <= t <= hi]
    out = {'fly': fly.isoformat(timespec='seconds'), 'n': len(win)}
    if len(win) < MIN_WINDOW_LINES:
        out['why'] = f'{len(win)} perf line(s) in FLY+{WINDOW_S[0]:.0f}..+{WINDOW_S[1]:.0f} s (want >= {MIN_WINDOW_LINES})'
        return out
    out['worst_ft'] = max(p for _, _, p in win)
    out['worst_fps'] = min(f for _, f, _ in win)
    return out


def exit_note(arm, run):
    try:
        import exitrule
        j = exitrule.judge(arm, None, None, run=run)
        return str(j.get('verdict'))
    except Exception as e:  # report only
        return f'exit rule failed ({type(e).__name__})'


def read_start(run, arm_name, with_exit=True):
    mode = MODE_OF[arm_name]
    arm, older = find_arm(run, arm_name)
    s = {'arm': arm_name, 'mode': mode, 'folder': os.path.basename(arm) if arm else None, 'problems': [], 'older': [os.path.basename(x) for x in older]}
    if not arm:
        s['problems'].append(f'no arm folder {ITEM}_{arm_name}_*')
        s['usable'] = False
        return s
    errs = rb.arm_errors([arm])
    if errs:
        s['problems'].append(f'the rig reports: {errs[0][1][:200]}')
    n, probs = cpu_start(arm, mode)
    s['problems'] += probs
    s['cpu'] = n
    s['frames'] = frames(arm)
    if with_exit:
        s['exit'] = exit_note(arm, run)
    s['usable'] = not s['problems']
    return s


def bounds(ds):
    m = statistics.mean(ds)
    sd = statistics.stdev(ds) if len(ds) > 1 else float('nan')
    half = T95_DF2 * sd / math.sqrt(len(ds))
    return m, sd, m - half, m + half


def decide(starts):
    """(verdict, why, pairs, stats) from {arm: start}."""
    miss = [(a, s['cpu'].get('terr_shadow_miss', 0)) for a, s in starts.items()
            if s['mode'] == 2 and s.get('usable') and s['cpu'].get('terr_shadow_miss', 0) > 0]
    pairs = []
    for a2, a1 in PAIRS:
        s2, s1 = starts.get(a2), starts.get(a1)
        ok = bool(s2 and s1 and s2.get('usable') and s1.get('usable'))
        p = {'mode2': a2, 'mode1': a1, 'usable': ok}
        if ok:
            p['us2'] = s2['cpu']['us_per_call']
            p['us1'] = s1['cpu']['us_per_call']
            p['d_us'] = p['us1'] - p['us2']
            f2, f1 = s2.get('frames', {}), s1.get('frames', {})
            if 'worst_ft' in f2 and 'worst_ft' in f1:
                p['d_ft'] = f1['worst_ft'] - f2['worst_ft']
                p['d_fps'] = f1['worst_fps'] - f2['worst_fps']
        pairs.append(p)
    stats = {}
    if miss:
        return 'KILL', 'correctness: terr_shadow_miss > 0 in ' + ', '.join(f'{a} ({int(v)})' for a, v in miss), pairs, stats
    good = [p for p in pairs if p['usable']]
    if len(good) < len(PAIRS):
        return 'NOT RESOLVED', f'{len(good)} of {len(PAIRS)} pairs usable', pairs, stats
    m, sd, lo, hi = bounds([p['d_us'] for p in good])
    stats.update(mean_d_us=m, sd_d_us=sd, lower=lo, upper=hi)
    if lo > 0:
        return 'KILL', f'mode 1 slower per call: mean d {m:+.1f} us, lower bound {lo:+.1f} > 0', pairs, stats
    if hi < 0:
        nof = [p['mode1'] for p in good if 'd_ft' not in p]
        if nof:
            return 'NOT RESOLVED', f'faster per call (upper bound {hi:+.1f} us < 0) but no frame numbers for pair(s) of ' + ', '.join(nof), pairs, stats
        dft = statistics.mean(p['d_ft'] for p in good)
        dfps = statistics.mean(p['d_fps'] for p in good)
        stats.update(mean_d_ft=dft, mean_d_fps=dfps)
        if dft <= FT_TOL_MS and dfps >= -FPS_TOL:
            return 'GO', f'mode 1 faster per call (mean d {m:+.1f} us, upper bound {hi:+.1f} < 0), frames not worse (worst ft {dft:+.2f} ms, worst fps {dfps:+.2f})', pairs, stats
        return 'NOT RESOLVED', f'faster per call (upper bound {hi:+.1f} us < 0) but frames worse (worst ft {dft:+.2f} ms vs <= +{FT_TOL_MS}, worst fps {dfps:+.2f} vs >= -{FPS_TOL})', pairs, stats
    return 'NOT RESOLVED', f'bounds straddle 0: mean d {m:+.1f} us, [{lo:+.1f}, {hi:+.1f}]', pairs, stats


def check_source(repo):
    out = []
    cache = {}
    for s, f in SOURCE:
        if f not in cache:
            try:
                cache[f] = open(os.path.join(repo, *f.split('/')), encoding='utf-8', errors='replace').read()
            except OSError:
                cache[f] = None
        out.append((s, f, cache[f] is not None and s in cache[f]))
    return out


def fmt(v, spec='.1f'):
    return '-' if v is None else format(v, spec)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', default='')
    ap.add_argument('--repo', default=REPO_DEFAULT)
    ap.add_argument('--out', default='')
    ap.add_argument('--check-source', action='store_true')
    a = ap.parse_args(sys.argv[1:] if argv is None else argv)
    if a.check_source:
        res = check_source(a.repo)
        for s, f, ok in res:
            print(f'{"OK  " if ok else "MISS"} {s!r} in {f}')
        miss = [x for x in res if not x[2]]
        print(f'{len(res) - len(miss)} of {len(res)} literals found in {a.repo}')
        return 1 if miss else 0
    if not a.run:
        ap.error('--run is required (or --check-source)')
    starts = {name: read_start(a.run, name) for name, _ in ARMS}
    verdict, why, pairs, stats = decide(starts)
    out = a.out or os.path.join(a.run, f'readout-{ITEM}.md')
    md = [f'# Read-out terrain lookup A/B (mode 1 = ours, mode 2 = DCS original): {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_terrab.py (rule pre-registered in its docstring).', '',
          f'**Verdict: {verdict}** ({why})', '',
          '| pair | mode 2 us/call | mode 1 us/call | d us | d worst ft ms | d worst fps |', '|---|---|---|---|---|---|']
    for p in pairs:
        md.append(f'| {p["mode2"]}/{p["mode1"]} | {fmt(p.get("us2"))} | {fmt(p.get("us1"))} | {fmt(p.get("d_us"), "+.1f")} | '
                  f'{fmt(p.get("d_ft"), "+.2f")} | {fmt(p.get("d_fps"), "+.2f")} |' + ('' if p['usable'] else ' (not usable)'))
    if 'mean_d_us' in stats:
        md += ['', f'mean d {stats["mean_d_us"]:+.1f} us, sd {stats["sd_d_us"]:.1f}, one-sided 95 % bounds [{stats["lower"]:+.1f}, {stats["upper"]:+.1f}] (t = {T95_DF2:.3f}, 3 pairs)']
    md += ['', '| start | mode | usable | calls | us/call | hits | set grow (calls) | shadow (scanned calls) | miss | fail | worst ft / fps FLY+55..80 | exit | folder / problems |',
           '|---|---|---|---|---|---|---|---|---|---|---|---|---|']
    for name, _ in ARMS:
        s = starts[name]
        c = s.get('cpu') or {}
        f = s.get('frames') or {}
        m2 = s['mode'] == 2
        fr = f'{f["worst_ft"]:.1f} ms / {f["worst_fps"]:.1f} ({f["n"]} lines)' if 'worst_ft' in f else f.get('why', '-')
        md.append(f'| {name} | {s["mode"]} | {"yes" if s["usable"] else "NO"} | {int(c.get("terr_calls", 0))} | {fmt(c.get("us_per_call"))} | '
                  f'{int(c.get("terr_hits", 0))} | {(str(int(c.get("terr_set_grow", 0))) + " (" + str(int(c.get("terr_grow_calls", 0))) + ")") if m2 else "-"} | '
                  f'{(str(int(c.get("terr_shadow", 0))) + " (" + str(int(c.get("terr_shadow_calls", 0))) + ")") if m2 else "-"} | '
                  f'{int(c.get("terr_shadow_miss", 0)) if m2 else "-"} | {int(c.get("terr_shadow_fail", 0)) if m2 else "-"} | {fr} | {s.get("exit", "-")} | '
                  f'{s["folder"] or "-"}{("; " + "; ".join(s["problems"])).replace("|", "/") if s["problems"] else ""}{"; older not read: " + ", ".join(s["older"]) if s.get("older") else ""} |')
    md.append('')
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(os.path.dirname(os.path.abspath(out)), f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': verdict, 'why': why, 'pairs': pairs, 'stats': stats, 'starts': starts,
                   'written': dt.datetime.now().isoformat(timespec='seconds')}, fh, indent=1, default=str)
    print(f'VERDICT {ITEM}: {verdict} ({why})')
    print('wrote', out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
