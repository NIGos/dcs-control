r"""readout_rtstall.py: GitHub issue 86. Does DCS's render thread stand still for 5 ms and more inside its own frame with frame
generation on, and what is it waiting for? Reads the flight of fly-r12-rtstall.ps1 (one start, 72 Hz: Auto, Native, Native, Auto).

  py -3 -I readout_rtstall.py --run <round> | --arm <arm folder> [--etw <repo>\tools\etw]
  py -3 -I readout_rtstall.py --dump <dump.txt> --tid <render thread>      (one export alone, no verdict)

PRE-REGISTERED (2026-12-24, before any flight of this item).
A STALL is one stretch of >= 5 ms in which the render thread (the OFXR log's app_end_frame thread) does not run, and whose stack at its
return holds no module of the OpenXR layer (xrframebridge / ofxr) and no openxr_loader: DCS's own part of the frame. Taken from
CSwitch, so it holds whether the thread waited (state Waiting) or was ready and got no core (state Ready). For each: its length, the
state and wait reason it left with, the first modules of its stack, the thread that woke it, and what ran on its last core meanwhile.
Rate = stalls / DCS frames of the capture (frames a second of that mode's stretch in the OFXR log x the capture's seconds).
INVALID: a capture or its export missing, the panel period in the OFXR log outside 13.7 to 14.1 ms, a mode's stretch missing.
REPRODUCED: both Auto captures >= 5 % and both Native captures <= 1 %. The table then names the wait: that is the answer.
NOT HERE: both Auto captures <= 2 %. This says nothing against the reporter's finding: the same capture is then wanted from his PC.
Else UNCLEAR. A report: no key depends on it.
"""
import argparse
import collections
import csv
import glob
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no verdict on a background flight)

CAPS = ('auto1', 'nat1', 'nat2', 'auto2')
STALL_US = 5000
LAYER = re.compile(r'xrframebridge|ofxr|openxr_loader', re.I)
RX = re.compile(r'ms=([\d.]+) tid=(\d+) phase=(.) op=(\w+) result=(-?\d+) dur_us=\d+ a=(-?\d+) b=(-?\d+)')


def scan(lines, tid):
    """(stalls, seconds): a stall is [us length, state, reason, [modules innermost first], woken by, {what ran on the core: us}]."""
    key, out, off, head, ready, first, last = str(tid), [], None, None, None, None, None
    ran, since, cpu = collections.Counter(), None, None
    for line in lines:
        s = line.lstrip()
        if s.startswith('Stack,'):
            if head is not None:
                p = [x.strip() for x in s.split(',', 5)]
                if len(p) > 4 and p[2] == key and int(p[1]) == head[0]:
                    head[1][3].append(p[-1].split('!')[0].strip())
            continue
        if s.startswith('ReadyThread,'):
            if off is not None:
                p = [x.strip() for x in next(csv.reader([s]))]
                if len(p) > 5 and p[3] == key:
                    ready = f'{p[4].split("(")[0].strip()} {p[5]}'
            continue
        if not s.startswith('CSwitch,'):
            continue
        p = [x.strip() for x in next(csv.reader([s]))]
        if len(p) < 17 or not p[1].isdigit():
            continue
        t = int(p[1])
        first, last = t if first is None else first, t
        if off is not None and p[16] == cpu:            # what runs on the core the thread left
            ran[p[8].split('(')[0].strip()] += t - since
            since = t
        if p[3] == key and off is not None:
            if t - off[0] >= STALL_US:
                out.append([t - off[0], off[1], off[2], [], ready, dict(ran)])
                head = (t, out[-1])
            off = None
        elif p[9] == key:
            off, ready, ran, since, cpu, head = (t, p[12], p[13]), None, collections.Counter(), t, p[16], None
    return out, ((last - first) / 1e6 if first is not None else 0.0)


def ours(stall):
    return any(LAYER.search(m) for m in stall[3])


def chain(stall, n=4):
    """The first n different modules of the stack after the kernel and ntdll."""
    seen = []
    for m in stall[3]:
        if not re.match(r'(ntoskrnl|ntdll|kernelbase|kernel32|win32k|hal)', m, re.I) and m not in seen:
            seen.append(m)
    return ' < '.join(seen[:n]) or '(system only)'


def table(stalls):
    c = collections.defaultdict(list)
    for s in stalls:
        ran = max(s[5], key=s[5].get) if s[5] else '-'
        c[(s[1], s[2], chain(s), s[4] or '-', ran)].append(s[0] / 1000)
    return [(len(v), sorted(v)[len(v) // 2], *k) for k, v in sorted(c.items(), key=lambda x: -len(x[1]))]


def log_facts(lines):
    """(render thread, panel period ms, [(mode, fps)] of the stretches): modes 1 Native, 2 Auto, 3 2x; the start is Auto."""
    sw, ends, per, tids = [], [], None, collections.Counter()
    for line in lines:
        m = RX.search(line)
        if not m:
            continue
        if m[4] == 'adaptive_switch' and m[5] == '228':
            sw.append((float(m[1]), int(m[6])))
        elif m[4] == 'app_end_frame' and m[3] == 'B':
            ends.append(float(m[1]))
            tids[m[2]] += 1
        elif m[4] == 'internal_wait_frame' and m[3] == 'E' and int(m[7]) > 0:
            per = int(m[7]) / 1e6
    out = []
    if ends:
        edges = [(max(ends[0], (sw[0][0] if sw else ends[-1]) - 60000), 2)] + sw
        for i, (t, mode) in enumerate(edges):
            b = edges[i + 1][0] if i + 1 < len(edges) else ends[-1]
            a, b = t + 5000, b - 5000
            if b - a > 20000:
                out.append((mode, 1000 * sum(a <= e < b for e in ends) / (b - a)))
    return (int(tids.most_common(1)[0][0]) if tids else None), per, out


def verdict(rate):
    a, n = (rate['auto1'], rate['auto2']), (rate['nat1'], rate['nat2'])
    if min(a) >= 5 and max(n) <= 1:
        return 'REPRODUCED'
    return 'NOT HERE' if max(a) <= 2 else 'UNCLEAR'


def show(name, stalls, secs, frames):
    dcs = [s for s in stalls if not ours(s)]
    md = ['', f'## {name}: {len(dcs)} stalls in {secs:.1f} s' + (f' = {100 * len(dcs) / frames:.1f} % of {frames:.0f} frames' if frames else '')
          + f'; {len(stalls) - len(dcs)} waits of the same length inside the layer (its own pacing, not counted; second table)',
          '', '| stalls | median ms | state | wait reason | stack | woken by | mostly on its core |', '|---|---|---|---|---|---|---|']
    rows = lambda x: ['| ' + ' | '.join([str(r[0]), f'{r[1]:.1f}', *map(str, r[2:])]) + ' |' for r in table(x)[:12]]
    return md + rows(dcs) + ['', '| inside the layer | median ms | state | wait reason | stack | woken by | mostly on its core |', '|---|---|---|---|---|---|---|'] + rows([s for s in stalls if ours(s)]), dcs


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    for o in ('--run', '--arm', '--etw', '--dump', '--tid'):
        ap.add_argument(o)
    a = ap.parse_args(argv)
    if a.dump and a.tid:
        with open(a.dump, encoding='utf-8', errors='replace') as fh:
            print('\n'.join(show('export', *scan(fh, int(a.tid)), None)[0]))
        return 0
    arm = a.arm or (max(glob.glob(os.path.join(a.run, 'rig', 'rtstall_*')), default=None, key=os.path.getmtime) if a.run else None)
    if not arm or not os.path.isdir(arm):
        print('--run <round> or --arm <arm folder> is needed, and the folder was not found')
        return 2
    rc, text, md = read(arm, a.etw)
    with open(os.path.join(arm, 'readout-rtstall.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join([f'# readout rtstall: {text}'] + md) + '\n')
    if a.run:
        with open(os.path.join(a.run, 'readout-rtstall.json'), 'w', encoding='utf-8') as fh:
            json.dump(dict(item='rtstall', verdict=text), fh, indent=1)
    print('\n'.join(md + [text]))
    return rc


def read(arm, etw):
    logs = sorted(glob.glob(os.path.join(arm, 'ofxr-bridge-flight-*.log')), key=os.path.getsize)
    if not logs:
        return 3, 'INVALID: no OFXR flight log', []
    with open(logs[-1], encoding='utf-8', errors='replace') as fh:
        tid, per, st = log_facts(fh)
    if per is None or not 13.7 <= per <= 14.1:
        return 3, f'INVALID: panel period {per} ms, 72 Hz wanted', []
    if [m for m, _ in st] != [2, 1, 2]:
        return 3, f'INVALID: the stretches read {st}, expected Auto, Native, Auto', []
    fps, rate, md = dict(auto1=st[0][1], nat1=st[1][1], nat2=st[1][1], auto2=st[2][1]), {}, []
    for c in CAPS:
        d = os.path.join(arm, f'etw-{c}')
        dump = os.path.join(d, 'dump.txt')
        if not os.path.isfile(dump) and os.path.isdir(d) and etw:
            subprocess.run(['pwsh', '-NoProfile', '-File', os.path.join(etw, 'etwcap.ps1'), '-ExportOnly', d], check=False)
        if not os.path.isfile(dump):
            return 3, f'INVALID: no export of {c}', md
        with open(dump, encoding='utf-8', errors='replace') as fh:
            stalls, secs = scan(fh, tid)
        if secs < 20:
            return 3, f'INVALID: {c} holds {secs:.1f} s', md
        part, dcs = show(c, stalls, secs, secs * fps[c])
        rate[c] = 100 * len(dcs) / (secs * fps[c])
        md += part
    return 0, f'{verdict(rate)}: ' + ', '.join(f'{c} {rate[c]:.1f} %' for c in CAPS), md


if __name__ == '__main__':
    sys.exit(main())
