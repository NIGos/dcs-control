r"""The check of the first three minutes (TEST-METHOD.md #5, 2026-12-16): the rig's 'startcheck' step calls it as a watchdog (early.py has the contract)
(it looks itself at user input and at compilers) after the marks 'check 1' and 'check 2', 20 s each, that fly-r12-lib.ps1 StartCheck puts behind the settling. INVALID causes only, never a measured result:
  DCS in front in at least 90 % of the looks, the module's log alive, fps over the floor (early.common);
  no program of ours above 0.05 cores (load.tsv); other people's above 0.3 cores are named, they abort nothing;
  the planned regime (cpu / gpu: its share of the perf lines' verdict seconds at least 60 %; capped: none);
  every instrument that is on already wrote its line in those 40 s;
  an A/A on the frame interval: the two 20 s apart by at most 1.5 ms. Two such halves scatter by about 0.5 ms (TEST-METHOD.md 2), so this finds a disturbed
  PC, it prices nothing.
Wrong = the start ends, INVALID "start check: ..."; fly-night-1215.ps1 flies it once more, then the next question.
  py -3 -I start_check.py --early --arm <run>\early --item <item> [--arm-name <arm>] [--min-fps N]"""
import os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import early  # noqa: E402
import readout_block1 as rb  # noqa: E402

AA_MS, SHARE, OURS, OTHER = 1.5, 0.60, 0.05, 0.3
OWN = re.compile(r'^(cl|link|ninja|cmake|ctest|msbuild|cargo|rustc|test_main|xrfg.*|dcsqvculltests.*)$', re.I)
RIG = re.compile(r'^(dcs|pwsh|py|python|vramsnap|idle|system|dwm|csrss|audiodg|pi_.*|pi(service|play|platform).*|pimax.*|memcompression|registry)$', re.I)
# 2026-12-16 11:15, before any block of these parts was read: no regime asked of scope, owncockpit, ccull-heavy: they price CPU time per item and their verdict rules name none (owncockpit 20261216-1046 was ended by it)
# regime, the lines the instruments write while the two marks run, the clock of the A/A ('' = none: adaptive frame generation moves it)
ITEMS = {
    'scope': dict(regime='', need=[r'terrain scope: sec='], aa='frame'),
    'owncockpit': dict(regime='', need=[r'own census: '], aa='frame'),
    'ccull-heavy': dict(regime='',need=[], aa='frame'),
    'ccull-low': dict(regime='', need=[], aa='frame'),
    'rampfg': dict(regime='', need=[], aa=''),
    'fgcpu': dict(regime='', need=[], aa=''),
    # 2026-12-16, before the flight: the regime is the one readout_stockall.py's own rule asks of the A/A (CPU share >= 0.60), and the engine as shipped must run whole
    'stockall': dict(regime='cpu', need=[], aa='frame', levers=True),
}
PERF = re.compile(r'perf: fps=([\d.]+) .*?verdict=\S+ \((\d+) s GPU, (\d+) CPU, (\d+) capped, (\d+) mixed')


FEAT = re.compile(r' features: (\d+) of (\d+) configured on;(.*)')
STATUS = re.compile(r' (water skip|asub grid|early shaders|shader fast|chain fast|billboard spread|billboard pack) status: (.*)')
# the key that asks for each part with a status line of its own (part_status.h)
PART_KEY = {'water skip': ('Water', 'SkipHiddenWater'), 'asub grid': ('ChainFast', 'AsubGpuGrid'), 'early shaders': ('D3D', 'EarlyShaders'), 'shader fast': ('D3D', 'ShaderFast'),
            'chain fast': ('D3D', 'ChainFast'), 'billboard spread': ('D3D', 'BillboardVbSpread'), 'billboard pack': ('D3D', 'BillboardPack')}


def levers(arm, tl):
    """(problems, info): every engine lever the flown ini asks for runs now (stock vs all: the arm "all" has to be all of it). tl: the module's lines so far."""
    from readout_verify_r12 import ini_value
    ini = os.path.join(arm, 'engine-ini-flown.ini')
    on = lambda sec, key: (ini_value(ini, sec, key) or '0') not in ('0', '')
    if not os.path.exists(ini):
        return ['levers: no engine-ini-flown.ini: what was asked for is not known'], []
    ls = [l for _, l in tl]
    bad, feat = [], next((m for m in map(FEAT.search, reversed(ls)) if m), None)
    if not feat:
        bad.append('no "features:" line')
    elif feat[1] != feat[2] or feat[2] == '0':
        bad.append(f'{feat[1]} of {feat[2]} on: ' + ' '.join(x for x in feat[3].split(' ') if x and not x.endswith('=on') and not x.endswith('=off(ini)')))
    seen = {}
    for m in filter(None, map(STATUS.search, ls)):
        seen.setdefault(m[1], []).append(m[2].strip())
    parts = [p for p, k in PART_KEY.items() if on(*k)]
    for p in parts:
        v = seen.get(p, [])
        # the tree rule switches the two billboard parts itself while it is on: once "on" is enough for them
        ok = 'on' in v if p.startswith('billboard') and on('D3D', 'TreesByLimit') else v[-1:] == ['on']
        if not ok:
            bad.append(f'{p}: {v[-1] if v else "no status line"}')
    if on('D3D', 'TreesByLimit') and not any('trees by limit: on (' in l for l in ls):
        bad.append('trees by limit: no "on" line')
    if on('Model', 'SrvTailTrim') and not any(l.endswith('srv tail trim: on') for l in ls):
        bad.append('srv tail trim: no "on" line')
    if on('Threads', 'WorkerPlacement') and not any('threads: worker placement (' in l for l in ls):
        bad.append('worker placement: no line')
    if on('D3D', 'BillboardPinAtCreation') and not any(int(m[1]) for m in map(lambda l: re.search(r'vb pin: load total: .*?, (\d+) pinned to a fast address', l), ls) if m):
        bad.append('billboard pin: nothing pinned')
    off = [l.split(' ', 1)[1][:120] for l in ls if re.search(r'resolve: .+? off: ', l)]
    last = next((l for l in reversed(ls) if ' parts off: 0x' in l), '')
    if last and '(none)' not in last:
        off.append(last.split(' ', 1)[1][:120])
    bad += off
    return (['levers: ' + ', '.join(bad)] if bad else []), ([] if bad else [f'levers: {feat[1]} of {feat[2]} features and {len(parts)} parts on'])


def load(arm, a, z):
    """{process: highest cores} of load.tsv between the two times."""
    out = {}
    for l in rb.lines(os.path.join(arm, 'load.tsv'))[1:]:
        p = l.split('\t')
        t = rb.naive(p[0]) if len(p) == 4 else None
        if t and a <= t <= z:
            out[p[3].strip()] = max(out.get(p[3].strip(), 0.0), float(p[1]))
    return out


def check(arm, item, min_fps=None):
    spec = ITEMS.get(item)
    if spec is None:
        return [f'start_check.py has no entry for {item}'], []
    probs, info = early.common(arm, min_fps, module=True, need_marks=False)
    mk = dict((lab, t) for t, lab in rb.marks(arm))
    now = early.now_of(arm)
    if 'check 1' not in mk or 'check 2' not in mk:
        return probs + ['the marks check 1 and check 2 are missing'], info
    a, m = mk['check 1'], mk['check 2']
    front = rb.foreground(arm, [(a, now)])
    if not front or not front['n']:
        probs.append('no look at the window in front')
    elif front['dcs'] < 90:
        probs.append(f'DCS in front in {front["dcs"]:.0f} % of the looks only (else {front["top"]})')
    use = load(arm, a, now)
    ours = [f'{n} {c:.2f}' for n, c in sorted(use.items()) if OWN.match(n) and c >= OURS]
    if ours:
        probs.append('our own work is running: ' + ', '.join(ours) + ' cores')
    oth = [f'{n} {c:.2f}' for n, c in sorted(use.items()) if not OWN.match(n) and not RIG.match(n) and c > OTHER]
    if oth:
        info.append('WARN other programs: ' + ', '.join(oth) + ' cores')
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    perf = [(t, PERF.search(l)) for t, l in tl if a <= t <= now]
    perf = [(t, x) for t, x in perf if x]
    sec = [sum(int(x.group(i)) for _, x in perf) for i in (2, 3, 4, 5)]
    if spec['regime'] and sum(sec):
        got = sec[0 if spec['regime'] == 'gpu' else 1] / sum(sec)
        info.append(f'{spec["regime"].upper()} limits in {100 * got:.0f} % of the seconds')
        if got < SHARE:
            probs.append(f'the wrong regime: {spec["regime"].upper()} limits in {100 * got:.0f} % of the seconds (GPU {sec[0]}, CPU {sec[1]}, capped {sec[2]}, mixed {sec[3]} s)')
    elif spec['regime']:
        probs.append('no verdict of the regime in the perf lines')
    if spec.get('levers'):
        p, i = levers(arm, [(t, l) for t, l in tl if t <= now])
        probs += p
        info += i
    for rx in spec['need']:
        if not any(a <= t <= now and re.search(rx, l) for t, l in tl):
            probs.append(f'no line of an instrument that is on: {rx}')
    if spec['aa']:
        # the line written at t is about the 2 s before it: each half without its first 2 s
        h = [[1000.0 / float(x.group(1)) for t, x in perf if lo <= t - early.dt.timedelta(seconds=2) and t <= hi and float(x.group(1)) > 0] for lo, hi in ((a, m), (m, now))]
        if min(len(x) for x in h) < 5:
            probs.append(f'A/A: {len(h[0])} and {len(h[1])} perf lines (5 wanted)')
        else:
            x, y = (statistics.fmean(v) for v in h)
            info.append(f'A/A {x:.2f} / {y:.2f} ms')
            if abs(x - y) > AA_MS:
                probs.append(f'the A/A disagrees: {x:.2f} / {y:.2f} ms')
    return probs, info


def main(argv):
    a = early.args(argv)
    probs, info = check(a.arm, a.item, a.min_fps)
    return early.finish([('start check: ' + p) if i == 0 else p for i, p in enumerate(probs)], info)


if __name__ == '__main__':
    sys.exit(early.guarded(main, sys.argv[1:]))
