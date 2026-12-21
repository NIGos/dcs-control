r"""readout_fgcpu.py: where the render thread's extra milliseconds per frame at fixed 2X go, against Native (CPU sampling).

  py -3 -I readout_fgcpu.py --run <round> | --arm <arm folder> [--symbols [CACHE]] [--etw <repo>\tools\etw]

The four captures of fly-r12-fgcpu.ps1 (profile mainstacks, 30 s each): x2a, nat1, nat2, x2b. One without its export is exported
first (etwcap.ps1 -ExportOnly -Symbols: the stacks need its time order; DCS closed). Writes readout-fgcpu.md in the arm and readout-fgcpu.json in the round. A REPORT: it changes no key. Exit 0, 2 bad arguments, 3 INVALID.

PRE-REGISTERED (2026-12-15, before any flight of this item).
Render thread: the thread of DCS.exe with the most samples whose stack holds both OFXR's module and Visualizer (DCS's xrEndFrame; the
layer's own threads have no Visualizer in theirs); the same thread in both 2X captures, and it is read in all four. Its ms per frame = running time (CSwitch) / capture time / frames a second; frames a second from
OFXR's log, app_end_frame in the middle of that mode's stretch (between the key's records, adaptive_switch 228, 5 s off each end;
Native's stretch holds two captures: its first half for nat1, its second for nat2).
That ms is shared out by its Timer samples, each sample once:
  layer   any frame of the stack is OFXR's module: the layer and all it calls (driver, runtime, kernel)
  ours    else, any frame is DcsQvCull (flown as active_<n>.dll) or another DCS Control module
  dcs/<m> else, by the module of the innermost frame: the driver, d3d11, the kernel, DCS's own modules
Difference = mean of (x2a, x2b) - mean of (nat1, nat2); the scatter = the larger of |x2a - x2b| and |nat1 - nat2|.
INVALID: a capture missing, under 5000 samples of the thread, the thread not the same, a stretch's fps missing, or the total of x2a
and x2b (or of nat1 and nat2) apart by more than 1.0 ms. Expected total: +1.4 to +2.0 ms.
NAMED: a group (or an innermost function outside the layer) whose difference is >= 0.15 ms and >= 1.5 x its scatter. The question is
answered when the named groups hold at least 80 % of the total difference; else it says what share has no name. The functions
are not added to it: they say where inside a group it lies.

EXPORT IN PAIRS (2026-12-16, not built yet): on round 20261216-1118 the four exports, one after the other, took 34 minutes (about 11 GB of
text each) and reading them about 20 more. Next time export and read the captures two at a time; not four: one read-out held
about 10 GB of memory. The text exports can be deleted after the read-out; the .etl files stay and can be exported again.
"""
import argparse
import collections
import glob
import json
import os
import re
import subprocess
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

CAPS = ('x2a', 'nat1', 'nat2', 'x2b')
LAYER, OURS = re.compile(r'xrframebridge|ofxr', re.I), re.compile(r'dcsqvcull|^active_\d+|dcsvr|quad.?views|pupilshift|cheeky', re.I)
MODE = {3: 'x2', 1: 'nat'}      # adaptive_switch 228 a: 1 Native, 2 Auto, 3 2x
RX = re.compile(r'ms=([\d.]+) tid=(\d+) phase=(.) op=(\w+) result=(-?\d+) dur_us=\d+ a=(-?\d+)')


def rates(lines):
    """[(mode, fps)] of the key's stretches, in order; Auto left out."""
    sw, ends = [], []
    for line in lines:
        m = RX.search(line)
        if m and m[4] == 'adaptive_switch' and m[5] == '228':
            sw.append((float(m[1]), int(m[6])))
        elif m and m[4] == 'app_end_frame' and m[3] == 'B':
            ends.append(float(m[1]))
    out = []
    for i, (t, mode) in enumerate(sw):
        a, b = t + 5000, (sw[i + 1][0] if i + 1 < len(sw) else (ends[-1] if ends else t)) - 5000
        parts = [(a, b)] if mode != 1 else [(a, (a + b) / 2), ((a + b) / 2, b)]
        for x, y in parts if mode in MODE else ():
            n = sum(x <= e < y for e in ends)
            out.append((MODE[mode], 1000 * n / (y - x) if y - x > 5000 and n > 100 else None))
    return out


def group(frames, module):
    mods = [module(f) for f in frames]
    if any(LAYER.search(m) for m in mods):
        return 'layer'
    if any(OURS.search(m) for m in mods):
        return 'ours'
    return 'dcs/' + mods[0]


def render_thread(samples, module):
    """The thread with the most samples under both the layer and Visualizer, None without one."""
    n = collections.Counter()
    for s in samples:
        mods = [module(f) for f in s.frames]
        if any(LAYER.search(m) for m in mods) and any(m.startswith('visualizer') for m in mods):
            n[s.tid] += 1
    return n.most_common(1)[0][0] if n else None


def shares(samples, ms, module):
    """({group: ms per frame}, {innermost function outside the layer: ms per frame})."""
    g, f = collections.Counter(), collections.Counter()
    for s in samples:
        k = group(s.frames, module)
        g[k] += 1
        if k != 'layer':
            f[s.frames[0]] += 1
    n = len(samples)
    return {k: ms * v / n for k, v in g.items()}, {k: ms * v / n for k, v in f.items()}


def compare(caps):
    """[(key, 2X, Native, difference, scatter)] of {capture: {key: ms}}, largest difference first."""
    out = []
    for k in set().union(*caps.values()):
        a, n, m, b = (caps[c].get(k, 0.0) for c in CAPS)
        out.append((k, (a + b) / 2, (n + m) / 2, (a + b - n - m) / 2, max(abs(a - b), abs(n - m))))
    return sorted(out, key=lambda r: -abs(r[3]))


def named(row):
    return row[3] >= 0.15 and row[3] >= 1.5 * row[4]


def verdict(total, groups):
    """(state, text) from {capture: ms per frame} and compare(groups)."""
    for a, b in (('x2a', 'x2b'), ('nat1', 'nat2')):
        if abs(total[a] - total[b]) > 1.0:
            return 'INVALID', f'{a} {total[a]:.2f} and {b} {total[b]:.2f} ms a frame: the scene moved'
    d = (total['x2a'] + total['x2b'] - total['nat1'] - total['nat2']) / 2
    if d < 0.3:
        return 'REPORT', f'no extra to explain ({d:+.2f} ms)'
    got = sum(r[3] for r in groups if named(r))
    return 'REPORT', f'{d:+.2f} ms a frame at 2X; named {got:.2f} ms ({100 * got / d:.0f} %): {"answered" if got >= 0.8 * d else "not answered"}'


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--arm')
    ap.add_argument('--run')
    ap.add_argument('--etw', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'etw'))
    ap.add_argument('--symbols', nargs='?', const='', default=None)
    a = ap.parse_args(argv)
    if a.run and not a.arm:
        a.arm = max(glob.glob(os.path.join(a.run, 'rig', 'fgcpu_*')), default=None, key=os.path.getmtime)
    if not a.arm or not os.path.isdir(a.arm):
        print('--run <round> or --arm <arm folder> is needed, and the folder was not found')
        return 2
    rc, text = read(a)
    if a.run:
        with open(os.path.join(a.run, 'readout-fgcpu.json'), 'w', encoding='utf-8') as fh:
            json.dump(dict(item='fgcpu', verdict=text), fh, indent=1)
    print(text)
    return rc


def read(a):
    """(exit code, the one-line verdict) of one arm; the tables go to its readout-fgcpu.md."""
    sys.path.insert(0, os.path.abspath(a.etw))
    import stacklib
    import stacks
    logs = sorted(glob.glob(os.path.join(a.arm, 'ofxr-bridge-flight-*.log')), key=os.path.getsize)
    dumps = {c: os.path.join(a.arm, f'etw-{c}', 'dump.txt') for c in CAPS}
    for c in CAPS:
        if not os.path.isfile(dumps[c]) and os.path.isdir(os.path.dirname(dumps[c])):
            subprocess.run(['pwsh', '-NoProfile', '-File', os.path.join(os.path.abspath(a.etw), 'etwcap.ps1'), '-ExportOnly', os.path.dirname(dumps[c]), '-Symbols'], check=False)
    gone = [c for c in CAPS if not os.path.isfile(dumps[c])]
    if not logs or gone:
        return 3, f'INVALID: {"no OFXR flight log; " if not logs else ""}no export of {", ".join(gone) or "-"}'
    with open(logs[-1], encoding='utf-8', errors='replace') as fh:
        r = rates(fh)
    if [m for m, _ in r] != ['x2', 'nat', 'nat', 'x2'] or any(v is None for _, v in r):
        return 3, f'INVALID: the key\'s stretches read {r}, expected 2x, Native, 2x with a rate each'
    fps = dict(zip(CAPS, [v for _, v in r]))
    syms, tid, total, groups, funcs = stacks.load_symbols(a.symbols), None, {}, {}, {}
    for c in CAPS:
        samples, _, other = stacklib.read(dumps[c], keep=lambda s: bool(s.proc) and s.proc.lower() == 'dcs.exe', symbols=syms, extra={'CSwitch'})
        if c in ('x2a', 'x2b'):
            found = render_thread(samples, stacklib.module)
            if found is None or tid not in (None, found):
                return 3, f'INVALID: {c}: render thread {found}, before {tid}'
            tid = found
        mine = [s for s in samples if s.tid == tid and s.source == 'Timer']
        if tid is None or len(mine) < 5000:
            return 3, f'INVALID: {c}: {len(mine)} samples of render thread {tid}'
        span = stacks.secs(samples)
        total[c] = 1000 * stacks.rt_running(other, tid)[0] / span / fps[c]
        groups[c], funcs[c] = shares(mine, total[c], stacklib.module)
    g, f = compare(groups), compare(funcs)
    st, text = verdict(total, g)
    md = [f'# readout fgcpu: {st}', '', text, '', f'render thread {tid}; ' + ', '.join(f'{c} {total[c]:.2f} ms at {fps[c]:.1f} fps' for c in CAPS)]
    for title, rows, n in (('group', g, 20), ('innermost function outside the layer', f, 30)):
        md += ['', f'| {title} | 2X ms | Native ms | difference | scatter | named |', '|---|---|---|---|---|---|']
        md += [f'| {k} | {x:.2f} | {y:.2f} | {d:+.2f} | {s:.2f} | {"yes" if named((k, x, y, d, s)) else ""} |' for k, x, y, d, s in rows[:n]]
    with open(os.path.join(a.arm, 'readout-fgcpu.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    print('\n'.join(md))
    return (0 if st == 'REPORT' else 3), f'{st}: {text}'


if __name__ == '__main__':
    sys.exit(main())
