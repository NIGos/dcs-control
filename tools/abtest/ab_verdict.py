"""One A/B verdict for one rig arm folder with ABBA blocks (final audit J 2 / J 6, 2026-12-07). Read only.
Vendored into tools\abtest from artifacts\tools-validity (Fable audit 2026-12-07, U T3 "seconds over budget").

Usage:
  py -3 -I ab_verdict.py <arm folder> --a off --b on [--metric rt] [--group TEXT] [--settle 6] [--key D3D.Name]
                         [--min-pairs 3] [--cockpit] [--occasion REGEX] [--better lower|higher] [--quiet]
  py -3 -I ab_verdict.py <arm or flight folder> --budget [--a off --b on] [--settle 6] [--tsv FILE]
      Seconds over budget (U T3): from every OFXR flight log in the folder, the seconds with a CPU p90 / GPU p90
      record, how many are over the 2X (22.2 ms) and 3X (33.3 ms) budget for the CPU, the GPU, both, the CPU only and
      the GPU only, how many sit within +-2 ms of the budget (where 1 ms moves seconds), and the cadence shares of the
      result=6 records (frames queued at 1X / 2 / 3, late frames, slots missed at 1X). With --a/--b and marks.tsv:
      one column per arm (the A windows, the B windows, settle applied); without: the whole flight. Exit 0, 3 when
      no record.

Blocks come from marks.tsv: "block <n> <words...> <arm> [<rep>]" (the arm is the last word, or the word before a
trailing number). --group keeps only the blocks whose label contains TEXT (e.g. bit7680). The A blocks and the B blocks
are paired in order of appearance (1st A with 1st B, ...): for ABBA BAAB that is the adjacent pair, for a latin square
the same repetition. A block's window runs from its mark + --settle s to the next mark.

Metrics (one line kind each, the window's lines only):
  rt       small exact2 rt_us/f, frame-weighted, in ms/frame  (render-thread CPU per frame)      better lower
  fps      small exact2 frames / seconds                                                     better higher
  flat     vb spread flat_ms            (GPU time of the flat shadow pass, ms/frame)          better lower
  fbb      vb spread flat_billboard_ms                                                       better lower
  gbuffer  vb spread gbuffer_ms                                                              better lower
  perffps  perf: fps=                                                                         better higher
  cpup90 / gpup90  OFXR flight log adaptive_throughput result=1: DCS frame CPU / GPU p90 per second, ms      better lower
  over2x / over3x  % of those seconds with max(CPU p90, GPU p90) over 22.2 / 33.3 ms (the 2X / 3X budget)    better lower
  cpuonly2x        % of seconds with only the CPU p90 over 22.2 ms                                       better lower
  gpuonly2x        % of seconds with only the GPU p90 over 22.2 ms                                       better lower
  both2x           % of seconds with the CPU p90 and the GPU p90 over 22.2 ms                            better lower
  late             OFXR result=6: late frames, % of the second's application frames                     better lower
  cad3x            OFXR result=6: frames queued at cadence 3, % of the second's application frames      better lower
  re:<REGEX>  any line, the mean of the named group v (e.g. 're:DrawPre cpu=(?P<v>[\\d.]+)')    better lower unless --better

A block is DIRTY (its pair is dropped) when, inside [mark - 30 s, next mark] for the user and inside the window for
the rest:
  - the user was active (the runner's "note: the user was active N s ago" lines of steps.log: last input = note - N s);
  - other processes used >= 10 % of the GPU in a perf: line (gpu util - dcs);
  - a perf: line says governor != 0, or a "governor: ... -> stage" line falls in the window;
  - a stall: an orbit.tsv gap > 3 s, or a metric line > 3 ms (rt) / 3 x the block's spread from the block median;
  - --cockpit and orbit.tsv puts the camera > 15 m from the ownship (external view) in the window;
  - fewer than 2 metric lines in the window.
The toggle must be confirmed by the module's "config: ini reloaded ... keys changed:" lines: some key must hold one
value in every A block and another in every B block at the window start (--key: that key). Otherwise INVALID.
--occasion REGEX (named group n): the sum of n over the B windows must be > 0, else INVALID (an empty instrument).

Verdict, on the clean pairs: d = B - A per pair; mean, sd, 95 % CI = mean +- t(0.975, n-1) sd / sqrt(n), MDE (80 %
power) = (t(0.975) + t(0.80)) sd / sqrt(n), sign count.
  INVALID       fewer than --min-pairs clean pairs, toggle not confirmed, no occasion, or no line of the metric
  NOT RESOLVED  the CI contains 0
  GO            the CI excludes 0 on the better side
  NO-GO         the CI excludes 0 on the worse side
Exit code: 0 GO, 1 NO-GO, 2 NOT RESOLVED, 3 INVALID.
"""
import argparse, datetime as dt, math, os, re, statistics, sys

T975 = {1: 12.706, 2: 4.303, 3: 3.182, 4: 2.776, 5: 2.571, 6: 2.447, 7: 2.365, 8: 2.306, 9: 2.262, 10: 2.228, 11: 2.201,
        12: 2.179, 13: 2.160, 14: 2.145, 15: 2.131, 16: 2.120, 17: 2.110, 18: 2.101, 19: 2.093, 20: 2.086, 25: 2.060, 30: 2.042}
T80 = {1: 1.376, 2: 1.061, 3: 0.978, 4: 0.941, 5: 0.920, 6: 0.906, 7: 0.896, 8: 0.889, 9: 0.883, 10: 0.879, 11: 0.876,
       12: 0.873, 13: 0.870, 14: 0.868, 15: 0.866, 16: 0.865, 17: 0.863, 18: 0.862, 19: 0.861, 20: 0.860, 25: 0.856, 30: 0.854}


def tq(table, df, inf):
    if df in table:
        return table[df]
    keys = sorted(k for k in table if k <= df)
    return table[keys[-1]] if df <= 30 else inf


TS = r'^(\d\d):(\d\d):(\d\d\.\d+) '
METRICS = {
    'rt':      ('small exact2', TS + r'small exact2: ([\d.]+) s .*?frames=(\d+) rt_us/f=([\d.]+)', 'lower'),
    'fps':     ('small exact2', TS + r'small exact2: ([\d.]+) s .*?frames=(\d+) rt_us/f=([\d.]+)', 'higher'),
    'flat':    ('vb spread', TS + r'vb spread: ([\d.]+) s block=\d+ .*?flat_ms=([\d.]+)', 'lower'),
    'fbb':     ('vb spread', TS + r'vb spread: ([\d.]+) s block=\d+ .*?flat_billboard_ms=([\d.]+)', 'lower'),
    'gbuffer': ('vb spread', TS + r'vb spread: ([\d.]+) s block=\d+ .*?gbuffer_ms=([\d.]+)', 'lower'),
    'perffps': ('perf', TS + r'perf: fps=([\d.]+)', 'higher'),
}
# Budget metrics (audit U T3) from the OFXR flight log's once-a-second "adaptive_throughput result=1" record:
# a = CPU p90 us, b = GPU p90 us of DCS's frames over the last second (0 = no sample: the second is skipped).
BUDGET_MS = {'over2x': 1000.0 / 45.0, 'over3x': 1000.0 / 30.0}   # 90 Hz: 2X budget 22.2 ms, 3X 33.3 ms
OFXR_METRICS = {
    'cpup90':  ('OFXR CPU p90', 'lower'),
    'gpup90':  ('OFXR GPU p90', 'lower'),
    'over2x':  ('OFXR budget 2X', 'lower'),    # % of seconds with max(CPU p90, GPU p90) > 22.2 ms
    'over3x':  ('OFXR budget 3X', 'lower'),    # % of seconds over 33.3 ms
    'cpuonly2x': ('OFXR CPU-only over 2X', 'lower'),  # % of seconds with only the CPU p90 over 22.2 ms
    'gpuonly2x': ('OFXR GPU-only over 2X', 'lower'),
    'both2x':  ('OFXR CPU and GPU over 2X', 'lower'),
    'late':    ('OFXR late frames', 'lower'),          # result=6, % of the second's frames
    'cad3x':   ('OFXR cadence 3', 'lower'),            # result=6, % of the second's frames at cadence 3
}
CAD_RX = re.compile(r'^seq=\d+ ms=([\d.]+) .*?op=adaptive_throughput result=6 dur_us=\d+ a=(\d+) b=(\d+) c=(\d+)')


def cadence_fields(a, c):
    """result=6 (OFXR patch 0032): a = frames by cadence, 16 bits each: 1X, 2, 3, late; c bits 48-63 = slots missed at 1X."""
    return [(a >> s) & 0xFFFF for s in (0, 16, 32, 48)], (c >> 48) & 0xFFFF


def flight_logs(arm):
    for name in sorted(os.listdir(arm)):
        m = re.match(r'ofxr-bridge-flight-(\d{8})-(\d{6})-pid\d+\.log$', name)
        if m:
            yield os.path.join(arm, name), dt.datetime.strptime(m.group(1) + m.group(2), '%Y%m%d%H%M%S')


def budget_records(arm):
    """(t, cpu ms, gpu ms) per result=1 second and (t, [1X, 2, 3, late], missed) per result=6 second."""
    thr, cad = [], []
    for path, t0 in flight_logs(arm):
        for l in read(path):
            r = OFXR_RX.match(l)
            if r:
                cpu, gpu = int(r.group(2)) / 1000.0, int(r.group(3)) / 1000.0
                if cpu > 0 and gpu > 0:
                    thr.append((t0 + dt.timedelta(milliseconds=float(r.group(1))), cpu, gpu))
                continue
            r = CAD_RX.match(l)
            if r:
                fr, missed = cadence_fields(int(r.group(2)), int(r.group(4)))
                if sum(fr):
                    cad.append((t0 + dt.timedelta(milliseconds=float(r.group(1))), fr, missed))
    return thr, cad


def budget_table(thr, cad, near=2.0):
    """The U T3 figures of one set of seconds (dict of name -> value)."""
    out = {'seconds': len(thr)}
    for tag, lim in (('2X', BUDGET_MS['over2x']), ('3X', BUDGET_MS['over3x'])):
        c = [x[1] > lim for x in thr]; g = [x[2] > lim for x in thr]
        out[f'cpu over {tag}'] = sum(c); out[f'gpu over {tag}'] = sum(g)
        out[f'both over {tag}'] = sum(1 for a, b in zip(c, g) if a and b)
        out[f'cpu only {tag}'] = sum(1 for a, b in zip(c, g) if a and not b)
        out[f'gpu only {tag}'] = sum(1 for a, b in zip(c, g) if b and not a)
        out[f'any over {tag}'] = sum(1 for a, b in zip(c, g) if a or b)
        out[f'cpu near {tag}'] = sum(1 for x in thr if abs(x[1] - lim) <= near)
        out[f'gpu near {tag}'] = sum(1 for x in thr if abs(x[2] - lim) <= near)
    fr = [sum(x[1][i] for x in cad) for i in range(4)]
    tot = sum(fr)
    out['cadence seconds'] = len(cad)
    for i, k in enumerate(('frames 1X %', 'frames 2 %', 'frames 3 %', 'late frames %')):
        out[k] = 100.0 * fr[i] / tot if tot else None
    out['missed 1X slots'] = sum(x[2] for x in cad)
    return out


def budget_report(o, arm, marks_blocks):
    thr, cad = budget_records(arm)
    if not thr and not cad:
        print(f'INVALID: no adaptive_throughput result=1 / result=6 record in the OFXR flight logs of {arm}'); return 3
    cols = []
    if o.a and o.b and marks_blocks:
        for word in (o.a, o.b):
            ws = [(b['start'], b['end']) for b in marks_blocks if b['arm'] == word and (not o.group or o.group in b['label'])]
            inw = lambda t: any(a <= t <= e for a, e in ws)
            cols.append((word, budget_table([x for x in thr if inw(x[0])], [x for x in cad if inw(x[0])])))
    else:
        cols.append(('flight', budget_table(thr, cad)))
    keys = list(cols[0][1].keys())
    print(f'== {os.path.basename(arm)}: seconds over budget (U T3; 2X budget {BUDGET_MS["over2x"]:.1f} ms, 3X {BUDGET_MS["over3x"]:.1f} ms, near = +-2 ms)')
    print(f'  {"":22s}' + ''.join(f'{c:>12s}' for c, _ in cols))
    for k in keys:
        cells = []
        for _, t in cols:
            v = t[k]
            cells.append(f'{"-":>12s}' if v is None else (f'{v:12.1f}' if isinstance(v, float) else f'{v:12d}'))
        print(f'  {k:22s}' + ''.join(cells))
    if o.tsv:
        with open(o.tsv, 'w', encoding='utf-8') as fh:
            fh.write('figure\t' + '\t'.join(c for c, _ in cols) + '\n')
            for k in keys:
                fh.write(k + '\t' + '\t'.join('' if t[k] is None else (f'{t[k]:.3f}' if isinstance(t[k], float) else str(t[k])) for _, t in cols) + '\n')
    return 0
OFXR_RX = re.compile(r'^seq=\d+ ms=([\d.]+) .*?op=adaptive_throughput result=1 dur_us=\d+ a=(\d+) b=(\d+) ')


def ofxr_lines(arm, metric):
    """(t_end, 1.0, value, 1.0) per second from ofxr-bridge-flight-YYYYMMDD-HHMMSS-pid*.log in the arm folder.
    The file name's time is the logger's ms=0 (to the second: windows start after --settle, so +-1 s is harmless)."""
    if metric in ('late', 'cad3x'):
        _, cad = budget_records(arm)
        i = 3 if metric == 'late' else 2
        return [(t, 1.0, 100.0 * fr[i] / sum(fr), 1.0) for t, fr, _ in cad]
    out = []
    for name in sorted(os.listdir(arm)):
        m = re.match(r'ofxr-bridge-flight-(\d{8})-(\d{6})-pid\d+\.log$', name)
        if not m:
            continue
        t0 = dt.datetime.strptime(m.group(1) + m.group(2), '%Y%m%d%H%M%S')
        for l in read(os.path.join(arm, name)):
            r = OFXR_RX.match(l)
            if not r:
                continue
            cpu, gpu = int(r.group(2)) / 1000.0, int(r.group(3)) / 1000.0
            if cpu <= 0 or gpu <= 0:
                continue
            t = t0 + dt.timedelta(milliseconds=float(r.group(1)))
            if metric == 'cpup90':
                v = cpu
            elif metric == 'gpup90':
                v = gpu
            elif metric == 'cpuonly2x':
                v = 100.0 if cpu > BUDGET_MS['over2x'] >= gpu else 0.0
            elif metric == 'gpuonly2x':
                v = 100.0 if gpu > BUDGET_MS['over2x'] >= cpu else 0.0
            elif metric == 'both2x':
                v = 100.0 if min(cpu, gpu) > BUDGET_MS['over2x'] else 0.0
            else:
                v = 100.0 if max(cpu, gpu) > BUDGET_MS[metric] else 0.0
            out.append((t, 1.0, v, 1.0))
    return out


def local_naive(iso):
    t = dt.datetime.fromisoformat(iso.strip())
    if t.tzinfo:
        t = t.astimezone().replace(tzinfo=None)
    return t


class Clock:
    """HH:MM:SS.fff of the module's log -> a datetime on the flight's day (a flight across midnight rolls over)."""
    def __init__(self, ref):
        self.ref = ref

    def at(self, h, m, s):
        t = dt.datetime.combine(self.ref.date(), dt.time(0)) + dt.timedelta(hours=int(h), minutes=int(m), seconds=float(s))
        if t < self.ref - dt.timedelta(hours=12):
            t += dt.timedelta(days=1)
        elif t > self.ref + dt.timedelta(hours=12):
            t -= dt.timedelta(days=1)
        return t


def read(path):
    return open(path, encoding='utf-8', errors='replace').read().splitlines() if os.path.exists(path) else []


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('arm')
    ap.add_argument('--a', default='', help='the base arm word (e.g. off)')
    ap.add_argument('--b', default='', help='the treatment arm word (e.g. on, new)')
    ap.add_argument('--budget', action='store_true', help='seconds over budget table (U T3) instead of a verdict')
    ap.add_argument('--tsv', default='', help='--budget: also write the table here')
    ap.add_argument('--metric', default='rt')
    ap.add_argument('--group', default='')
    ap.add_argument('--settle', type=float, default=6.0)
    ap.add_argument('--key', default='')
    ap.add_argument('--min-pairs', type=int, default=3)
    ap.add_argument('--cockpit', action='store_true')
    ap.add_argument('--occasion', default='')
    ap.add_argument('--better', choices=['lower', 'higher'])
    ap.add_argument('--user-sec', type=float, default=30.0)
    ap.add_argument('--gpu-other', type=float, default=10.0)
    ap.add_argument('--quiet', action='store_true')
    o = ap.parse_args()
    arm = os.path.normpath(o.arm)
    out = [] if o.quiet else None

    def say(s=''):
        if out is None:
            print(s)

    # ---- marks -> blocks
    marks = []
    for line in read(os.path.join(arm, 'marks.tsv')):
        p = line.split('\t')
        if len(p) >= 3 and p[0][:4].isdigit():
            marks.append((local_naive(p[0]), p[2].strip()))
    if not marks and o.budget:
        return budget_report(o, arm, [])
    if not marks:
        print(f'INVALID: no marks.tsv in {arm}'); return 3
    if not o.budget and not (o.a and o.b):
        print('INVALID: --a and --b are needed (or --budget)'); return 3
    clock = Clock(marks[0][0])
    blocks = []
    for i, (t, lab) in enumerate(marks):
        m = re.match(r'^block (\d+) (.*)$', lab)
        if not m:
            continue
        words = m.group(2).split()
        rep = None
        if len(words) >= 2 and words[-1].isdigit():
            rep = int(words[-1]); words = words[:-1]
        end = marks[i + 1][0] if i + 1 < len(marks) else t + dt.timedelta(seconds=20)
        blocks.append({'id': int(m.group(1)), 'label': lab, 'arm': words[-1] if words else '', 'rep': rep, 'mark': t,
                       'start': t + dt.timedelta(seconds=o.settle), 'end': end, 'dirty': []})
    if o.budget:
        return budget_report(o, arm, blocks)
    sel = [b for b in blocks if b['arm'] in (o.a, o.b) and (not o.group or o.group in b['label'])]
    A = [b for b in sel if b['arm'] == o.a]; B = [b for b in sel if b['arm'] == o.b]
    pairs = list(zip(A, B))
    say(f'== {os.path.basename(arm)}: metric {o.metric}, {o.b} - {o.a}{" in " + repr(o.group) if o.group else ""}, settle {o.settle:g} s')
    if not pairs:
        print(f'INVALID: no {o.a}/{o.b} block pair in marks.tsv ({len(blocks)} blocks, arms {sorted(set(b["arm"] for b in blocks))})'); return 3
    if len(A) != len(B):
        say(f'  note: {len(A)} {o.a} blocks and {len(B)} {o.b} blocks: {abs(len(A) - len(B))} left unpaired')

    qv = read(os.path.join(arm, 'DcsQvCull.log'))
    # ---- metric lines
    if o.metric.startswith('re:'):
        rx = re.compile(TS + r'.*?' + o.metric[3:]); better = o.better or 'lower'; kind = 'custom'
    elif o.metric in METRICS:
        kind, pat, better = METRICS[o.metric]; rx = re.compile(pat); better = o.better or better
    elif o.metric in OFXR_METRICS:
        kind, better = OFXR_METRICS[o.metric]; better = o.better or better; rx = None
    else:
        print(f'INVALID: unknown metric {o.metric}'); return 3
    lines = ofxr_lines(arm, o.metric) if rx is None else []   # (t_end, dur, value, weight)
    for l in (qv if rx is not None else []):
        m = rx.match(l)
        if not m:
            continue
        t = clock.at(m.group(1), m.group(2), m.group(3))
        if o.metric in ('rt', 'fps'):
            dur, fr, rt = float(m.group(4)), int(m.group(5)), float(m.group(6))
            if fr <= 0 or dur <= 0:
                continue
            v = rt / 1000.0 if o.metric == 'rt' else fr / dur
            lines.append((t, dur, v, fr if o.metric == 'rt' else dur))
        elif o.metric in ('flat', 'fbb', 'gbuffer'):
            if '(partial' in l:
                continue
            lines.append((t, float(m.group(4)), float(m.group(5)), 1.0))
        elif o.metric == 'perffps':
            lines.append((t, 2.0, float(m.group(4)), 1.0))
        else:
            lines.append((t, 0.0, float(m.group('v')), 1.0))
    if not lines:
        print(f'INVALID: no {kind} line in {"the OFXR flight log" if rx is None else "DcsQvCull.log"} (metric {o.metric})'); return 3

    perf = []   # (t, others %, governor)
    for l in qv:
        m = re.match(TS + r'perf: fps=([\d.]+).*?gpu util=(\d+)% \(dcs (\d+)%\).*?governor=(\d+)', l)
        if m:
            perf.append((clock.at(m.group(1), m.group(2), m.group(3)), int(m.group(5)) - int(m.group(6)), int(m.group(7))))
    gov = [clock.at(*re.match(TS, l).groups()) for l in qv if re.match(TS + r'governor: .*-> stage \d', l)]
    # ---- toggles: the ini keys in effect at each window start
    changes = []
    for l in qv:
        m = re.match(TS + r'config: ini reloaded .*?keys changed: (.*?) \(\d+ keys', l)
        if m:
            t = clock.at(m.group(1), m.group(2), m.group(3))
            for k, a, b in re.findall(r'([\w.]+) (\S+)->(\S+?)(?:,|$)', m.group(4)):
                changes.append((t, k, a, b))
    def state_at(t):
        s = {}
        for tc, k, a, b in changes:
            if k not in s:
                s[k] = a
            if tc <= t:
                s[k] = b
        return s
    # ---- user activity (steps.log next to the arm or one level up), orbit.tsv
    st = os.path.join(arm, 'steps.log')
    if not os.path.exists(st):
        st = os.path.join(os.path.dirname(arm), 'steps.log')
    name = os.path.basename(arm); acts = []
    for l in read(st):
        m = re.match(r'^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d) (\S+) note: the user was active (\d+) s ago', l)
        if m and m.group(2) == name:
            acts.append(dt.datetime.strptime(m.group(1), '%Y-%m-%d %H:%M:%S') - dt.timedelta(seconds=int(m.group(3))))
    orb = []
    orows = read(os.path.join(arm, 'orbit.tsv'))
    if orows:
        hdr = orows[0].split('\t')
        rows = [dict(zip(hdr, r.split('\t'))) for r in orows[1:] if r and r[0].isdigit()]
        anchor = next(((t, re.match(r'orbit seq (\d+)', lab).group(1)) for t, lab in marks if re.match(r'orbit seq \d+', lab)), None)
        if anchor and rows:
            r0 = next((r for r in rows if r.get('seq') == anchor[1]), None)
            if r0:
                off = anchor[0] - dt.timedelta(seconds=float(r0['real']))
                for r in rows:
                    try:
                        orb.append((off + dt.timedelta(seconds=float(r['real'])), float(r['camDist']) if r.get('camDist') else None))
                    except ValueError:
                        pass
    if o.cockpit and not orb:
        say('  note: --cockpit but orbit.tsv could not be placed in time: camera distance not checked')

    # ---- per block
    def window(b, xs):
        return [x for x in xs if x[0] - dt.timedelta(seconds=x[1]) >= b['start'] - dt.timedelta(seconds=0.05) and x[0] <= b['end'] + dt.timedelta(seconds=0.05)]
    for b in A + B:
        w = window(b, lines)
        b['n'] = len(w)
        if w:
            sw = sum(x[3] for x in w)
            b['v'] = sum(x[2] * x[3] for x in w) / sw if o.metric in ('rt', 'fps') else statistics.fmean(x[2] for x in w)
            med = statistics.median(x[2] for x in w)
            if o.metric == 'rt':
                far = [x for x in w if abs(x[2] - med) > 3.0]
                if far:
                    b['dirty'].append(f'stall: {len(far)} line(s) > 3 ms from the block median ({", ".join(f"{x[2]:.1f}" for x in far)})')
        else:
            b['v'] = None
        if b['n'] < 2:
            b['dirty'].append(f'{b["n"]} {kind} line(s) in the window')
        u = sorted(set(a for a in acts if b['mark'] - dt.timedelta(seconds=o.user_sec) <= a <= b['end']))
        if u:
            b['dirty'].append(f'user active at {", ".join(a.strftime("%H:%M:%S") for a in u)}')
        pw = [p for p in perf if b['start'] <= p[0] <= b['end']]
        hot = [p[1] for p in pw if p[1] >= o.gpu_other]
        if hot:
            b['dirty'].append(f'other processes {max(hot)} % of the GPU')
        gv = sorted(set(p[2] for p in pw if p[2] != 0))
        if gv or [g for g in gov if b['start'] <= g <= b['end']]:
            b['dirty'].append(f'governor stage {"/".join(map(str, gv)) or "change"} in the window')
        ow = [x for x in orb if b['start'] <= x[0] <= b['end']]
        if ow:
            gaps = [(q[0] - p[0]).total_seconds() for p, q in zip(ow, ow[1:])]
            if gaps and max(gaps) > 3:
                b['dirty'].append(f'stall: orbit.tsv gap {max(gaps):.1f} s')
            if o.cockpit:
                ext = [x[1] for x in ow if x[1] is not None and x[1] > 15]
                if ext:
                    b['dirty'].append(f'camera external ({max(ext):.0f} m) in {len(ext)} of {len(ow)} rows')
        b['state'] = state_at(b['start'])

    # ---- toggle confirmation
    keys = sorted(set(k for b in A + B for k in b['state']))
    confirmed = []
    for k in keys:
        va = set(b['state'].get(k) for b in A[:len(pairs)]); vb = set(b['state'].get(k) for b in B[:len(pairs)])
        if len(va) == 1 and len(vb) == 1 and va != vb:
            confirmed.append(f'{k} {next(iter(va))} -> {next(iter(vb))}')
    if o.key:
        # the key with or without its section ("RtLeanOff" matches the logged "D3D.RtLeanOff")
        confirmed = [c for c in confirmed if c.split(' ')[0] == o.key or c.split(' ')[0].endswith('.' + o.key)]
    # ---- occasions
    occ = None
    if o.occasion:
        orx = re.compile(TS + r'.*?' + o.occasion)
        occ = 0.0
        for l in qv:
            m = orx.match(l)
            if m:
                t = clock.at(m.group(1), m.group(2), m.group(3))
                if any(b['start'] <= t <= b['end'] for b in B):
                    occ += float(m.group('n'))

    # ---- pairs
    say(f'  pairs ({o.a} block / {o.b} block): {o.a} | {o.b} | {o.b}-{o.a} | lines | status')
    d = []
    for a, b in pairs:
        bad = [f'{o.a} {a["id"]}: {x}' for x in a['dirty']] + [f'{o.b} {b["id"]}: {x}' for x in b['dirty']]
        if a['v'] is None or b['v'] is None:
            bad.append('no value')
        delta = (b['v'] - a['v']) if a['v'] is not None and b['v'] is not None else None
        if not bad:
            d.append(delta)
        say(f'  {a["id"]:>3}/{b["id"]:<3} {a["v"] if a["v"] is not None else float("nan"):9.4f} | {b["v"] if b["v"] is not None else float("nan"):9.4f} | '
            f'{delta if delta is not None else float("nan"):+8.4f} | {a["n"]}/{b["n"]} | {"clean" if not bad else "DROPPED: " + "; ".join(bad)}')
    allv = [(b['v'] - a['v']) for a, b in pairs if a['v'] is not None and b['v'] is not None]
    if allv:
        say(f'  all pairs, nothing dropped (for comparison, not a verdict): mean {statistics.fmean(allv):+.4f} over {len(allv)}'
            + (f', sd {statistics.stdev(allv):.4f}' if len(allv) > 1 else ''))
    say(f'  toggle: {"; ".join(confirmed) if confirmed else "NOT confirmed by any config line"}{" (key " + o.key + ")" if o.key else ""}')
    if occ is not None:
        say(f'  occasions in the {o.b} windows: {occ:g}')

    why = []
    if not confirmed:
        why.append('toggle not confirmed in the log')
    if occ is not None and occ <= 0:
        why.append('no occasion in the B windows (empty instrument)')
    if len(d) < o.min_pairs:
        why.append(f'{len(d)} clean pair(s) of {len(pairs)} (minimum {o.min_pairs})')
    unit = 'fps' if o.metric in ('fps', 'perffps') else '% of s' if o.metric in ('over2x', 'over3x', 'cpuonly2x', 'gpuonly2x', 'both2x') else '% of frames' if o.metric in ('late', 'cad3x') else 'ms'
    if why:
        line = f'INVALID: {"; ".join(why)}'
        if d:
            line += f' (clean deltas: {", ".join(f"{x:+.3f}" for x in d)})'
        print(line if out is None else f'{name}: {line}'); return 3
    n = len(d); mean = statistics.fmean(d); sd = statistics.stdev(d) if n > 1 else 0.0
    t1, t2 = tq(T975, n - 1, 1.960), tq(T80, n - 1, 0.842)
    half = t1 * sd / math.sqrt(n); mde = (t1 + t2) * sd / math.sqrt(n)
    lo, hi = mean - half, mean + half
    neg = sum(1 for x in d if x < 0); pos = sum(1 for x in d if x > 0)
    if lo <= 0 <= hi:
        verdict, code = f'NOT RESOLVED (MDE {mde:.3f} {unit})', 2
    else:
        good = (hi < 0) if better == 'lower' else (lo > 0)
        verdict, code = ('GO' if good else 'NO-GO'), (0 if good else 1)
    res = (f'{o.b}-{o.a} = {mean:+.3f} {unit} [CI 95 % {lo:+.3f}..{hi:+.3f}], {n}/{len(pairs)} clean pairs '
           f'({len(pairs) - n} dropped), sd {sd:.3f}, MDE {mde:.3f}, sign {neg}-/{pos}+{f"/{n - neg - pos}=" if n - neg - pos else ""} -> {verdict}')
    print(res if out is None else f'{name}: {res}')
    return code


if __name__ == '__main__':
    sys.exit(main())
