"""readout_gpumap.py: the per-pass and per-view GPU map of one DCS start on the current build (queue row
q-new-gpu-map-2933, docs/MEASUREMENTS.md), from the engine's own D3D11 timestamp tables ([Suite] GpuPassTiming=1,
GpuPassStats=1). A REPORT reader: it claims no gain and judges no lever. Written 2026-12-12, before any flight.

  py -3 -I readout_gpumap.py --run <round, arm folder, report file or folder> [--arm <name or path>] [--out <dir>]
                             [--views 4] [--base <report.txt or folder> ...] [--min-frames 100]

What it reads. Every suite report table set in the start's DcsQvCull.log (or in module\\report_*.txt, or a report file
given directly): "gpu passes: N frames read ...", the per-kind table, "gpu passes by call order", the PassData /
SimplePassData calls with their inline names, the pipeline statistics per kind and per call. Each table set is one
window (5 s, 200-450 frames). A window is named after the rig's last mark before it (marks.tsv; e.g. "map f1 a"), else
after its file. Formats are the engine's (native/dcsqvcull/src/gpu_pass_timing.h Report / ReportStats).

Per window:
  usable    frames read >= --min-frames (100), truncated 0, missing <= 1 % of the measured frames, disjoint <= 1.
            An unusable window is listed and left out of every table.
  frame     period, passes span, between top-level passes, in passes, the render-thread cost of the probe.
  kinds     exclusive GPU ms per frame per pass kind, calls per frame.
  groups    the November headline (artifacts/gpu-review/SUMMARY.md, 2.9.31 ATMOSX): G-buffer = GBufferPassData;
            DLSS = the PassData calls named "DLSSPass"; cascades = CascadeShadowPassData (shadow); transparent and
            forward = the SimplePassData calls named Transparent* / *Forward* / HotAirPass; terrain = TerrainModule.
Per view (V = --views, 4 for Quad Views):
  A kind's calls are given to views only when their count per frame is a multiple of V (k calls per view) and the kind
  is not a shadow kind (cascades are per cascade, not per view): call n -> view n // k. Named PassData / SimplePassData
  calls are given to views by name: a name met exactly V times per frame -> its i-th call is view i. Everything else is
  "shared" (counted once). The assumption (DCS renders the views one after another) is CHECKED, not trusted: a
  full-screen call (pipeline statistics per call with no input-assembler primitives and PS > 0) found at the same
  offset in every view gives each view's pixel count, and the views must pair up (0/1 within 10 % of each other, 2/3
  too); if not, or with no such call, the per-view table is marked "view order not confirmed". The pair whose views
  carry the larger DLSSPass time is named focus (foveated DLSS 5 runs there); without DLSS calls the pair with more
  pixels is named focus (probably). Checked offline on the 2026-11-17 reports (artifacts/gpu-review/live/runs/
  s5c_cockpit_ramp, 2.9.31): PassData #2 / #7 / #12 / #17 = 1.141 / 1.153 / 3.763 / 3.763 M pixels, DLSSPass
  0.16 / 0.17 / 2.33 / 2.34 ms: views 0/1 periphery, 2/3 focus.
Repeatability: windows with the same name (e.g. two F1 windows) give a spread per kind (max - min); the map is
"COMPLETE" when at least one name has two usable windows whose in-pass totals differ by <= 5 %, else "PARTIAL"; "NO
DATA" with no usable window.
--base: November (or any earlier) reports in the same format; the headline groups get a "base" column and the delta.

Writes <out>\\readout-gpumap.md / .json (out = --out, else the run folder; the report file's folder for a file). Exit 0
for any verdict, 2 for bad arguments. Read only; standard library only.
"""
import argparse
import datetime as dt
import glob
import hashlib
import json
import os
import re
import statistics
import sys

TS_RX = re.compile(r'^(\d\d):(\d\d):(\d\d(?:\.\d+)?) ?')
START_RX = re.compile(r'gpu passes: (\d+) frames read of (\d+) measured \(disjoint (\d+), truncated (\d+), dropped '
                      r'unread (\d+), missing (\d+)\), unmatched pass events (\d+), passes on other threads (\d+)')
PROBE_RX = re.compile(r'render-thread cost of the queries and boundary hooks ([\d.]+) ms/frame')
FRAME_RX = re.compile(r'gpu frame: period ([\d.]+) ms \(p95 ([\d.]+)\), passes span ([\d.]+) ms \(p95 ([\d.]+)\), of '
                      r'which between top-level passes ([\d.]+) ms')
XR_RX = re.compile(r'xrEndFrame wrapper \(QVFR \+ runtime\) ([\d.]+) ms')
TOTAL_RX = re.compile(r'gpu passes: ([\d.]+) ms/frame exclusive GPU time in passes')
KIND_HDR_RX = re.compile(r'pass kind\s+GPU ms\s+p95\s+incl\s+calls\s+ms/call\s+CPU ms')
ORDER_HDR = 'gpu passes by call order within the frame'
ORDER_END = '(* = that call happened'
CALL_RX = re.compile(r' #(\d+) ([\d.]+)(\*?)')
NAMED_HDR_RX = re.compile(r'^  (PassData|SimplePassData) calls >= 0\.02 ms:')
NAMED_RX = re.compile(r'^    #(\d+)\s+([\d.]+) ms: .*?\bname "([^"]*)"')
STAT_HDR_RX = re.compile(r'pass kind\s+IA prims\s+VS inv\s+raster\s+PS inv\s+samples\s+CS inv')
STAT_CALL_RX = re.compile(r'^    (.{30}) #(\d+)\s+IA\s+([\d.]+) VS\s+([\d.]+) raster\s+([\d.]+) PS\s+([\d.]+) samples\s+([\d.]+)')
LABEL_RX = re.compile(r'^suite label: (\S+)')
END_RX = re.compile(r'==== suite finished|==== DcsQvCull test suite')
NUM6 = re.compile(r'^\s*([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s*$')
MARK_RX = re.compile(r'^(\d{4}-\d\d-\d\dT(\d\d):(\d\d):(\d\d(?:\.\d+)?))\S*\t[^\t]*\t(.+)$')
FORWARD_RX = re.compile(r'^Transparent|Forward|^HotAirPass$')
MIN_FRAMES = 100
PAIR_TOL = 0.10
REPEAT_TOL = 0.05


def sha16(path):
    with open(path, 'rb') as fh:
        return hashlib.sha256(fh.read().replace(b'\r\n', b'\n')).hexdigest()[:16]


def decode(raw):
    if raw.startswith(b'\xff\xfe') or raw.startswith(b'\xfe\xff'):
        return raw.decode('utf-16', errors='replace')
    if raw.startswith(b'\xef\xbb\xbf'):
        return raw[3:].decode('utf-8', errors='replace')
    return raw.decode('utf-8', errors='replace')


def read_lines(path):
    with open(path, 'rb') as fh:
        return decode(fh.read()).splitlines()


def split_ts(line):
    """(seconds of day or None, message)."""
    m = TS_RX.match(line)
    if not m:
        return None, line
    return int(m.group(1)) * 3600 + int(m.group(2)) * 60 + float(m.group(3)), line[m.end():]


# ---- parsing --------------------------------------------------------------------------------------------------------

def new_window(src, t, m):
    fr, meas, disj, trunc, drop, miss, unm, off = (int(x) for x in m.groups())
    return dict(src=src, t=t, name=None, frames=fr, measured=meas, disjoint=disj, truncated=trunc, dropped=drop,
                missing=miss, unmatched=unm, off_thread=off, probe_ms=None, period=None, period_p95=None, span=None,
                between=None, xr=None, total=None, kinds={}, order={}, named=[], stats={}, call_stats={})


def parse(lines, src):
    """Windows of one log or report: [window dict]."""
    out, w, mode, named_kind, label = [], None, None, None, None
    for raw in lines:
        t, msg = split_ts(raw)
        m = LABEL_RX.match(msg.strip())
        if m:
            label = m.group(1)
        m = START_RX.search(msg)
        if m:
            w = new_window(src, t, m)
            w['label'] = label
            out.append(w)
            mode = None
            continue
        if w is None:
            continue
        if END_RX.search(msg):
            w, mode = None, None
            continue
        if mode == 'kinds':
            body = msg[4:] if msg.startswith('    ') else None
            nm = body[:44].strip() if body is not None and len(body) > 45 else None
            nums = NUM6.match(body[44:]) if nm else None
            if nums:
                g = [float(x) for x in nums.groups()]
                w['kinds'][nm] = dict(gpu=g[0], p95=g[1], incl=g[2], calls=g[3], per_call=g[4], cpu=g[5])
                continue
            mode = None
        if mode == 'order':
            if ORDER_END in msg:
                mode = None
                continue
            if msg.startswith('    ') and ' #0 ' in msg + ' ':
                nm = msg[4:40].strip()
                w['order'][nm] = [(int(a), float(b), bool(c)) for a, b, c in CALL_RX.findall(msg[40:])]
                continue
            mode = None
        if mode == 'stats':
            body = msg[4:] if msg.startswith('    ') else None
            nm = body[:44].strip() if body is not None and len(body) > 45 else None
            nums = NUM6.match(body[44:]) if nm else None
            if nums:
                g = [float(x) for x in nums.groups()]
                w['stats'][nm] = dict(ia=g[0], vs=g[1], raster=g[2], ps=g[3], samples=g[4], cs=g[5])
                continue
            mode = None
        if mode == 'named':
            m = NAMED_RX.match(msg)
            if m:
                w['named'].append(dict(kind=named_kind, n=int(m.group(1)), ms=float(m.group(2)), name=m.group(3)))
                continue
            if msg.startswith('    #'):
                continue
            mode = None
        m = STAT_CALL_RX.match(msg)
        if m:
            g = [float(x) for x in m.groups()[2:]]
            w['call_stats'].setdefault(m.group(1).strip(), {})[int(m.group(2))] = dict(ia=g[0], vs=g[1], raster=g[2],
                                                                                         ps=g[3], samples=g[4])
            continue
        if KIND_HDR_RX.search(msg):
            mode = 'kinds'
            continue
        if STAT_HDR_RX.search(msg):
            mode = 'stats'
            continue
        if ORDER_HDR in msg:
            mode = 'order'
            continue
        m = NAMED_HDR_RX.match(msg)
        if m:
            mode, named_kind = 'named', m.group(1)
            continue
        for rx, keys in ((PROBE_RX, ('probe_ms',)), (FRAME_RX, ('period', 'period_p95', 'span', None, 'between')),
                         (XR_RX, ('xr',)), (TOTAL_RX, ('total',))):
            m = rx.search(msg)
            if m:
                for k, v in zip(keys, m.groups()):
                    if k:
                        w[k] = float(v)
    return out


def read_marks(folder):
    p = os.path.join(folder, 'marks.tsv')
    if not os.path.isfile(p):
        return []
    out = []
    for line in read_lines(p)[1:]:
        m = MARK_RX.match(line)
        if m:
            out.append((int(m.group(2)) * 3600 + int(m.group(3)) * 60 + float(m.group(4)), m.group(5).strip()))
    return sorted(out)


def name_windows(wins, marks):
    for i, w in enumerate(wins):
        lab = None
        if w['t'] is not None and marks:
            before = [lab_ for t, lab_ in marks if t <= w['t'] + 0.5]
            lab = before[-1] if before else None
        w['name'] = lab or w.get('label') or '%s #%d' % (os.path.basename(w['src']), i + 1)


def usable(w, min_frames):
    why = []
    if w['frames'] < min_frames:
        why.append('%d frames read (need %d)' % (w['frames'], min_frames))
    if w['truncated']:
        why.append('truncated %d' % w['truncated'])
    if w['measured'] and w['missing'] > 0.01 * w['measured']:
        why.append('missing %d of %d' % (w['missing'], w['measured']))
    if w['disjoint'] > 1:
        why.append('disjoint %d' % w['disjoint'])
    if w['total'] is None or not w['kinds']:
        why.append('no per-kind table')
    return why


# ---- the map --------------------------------------------------------------------------------------------------------

def groups(w):
    k = w['kinds']
    dlss = sum(c['ms'] for c in w['named'] if c['name'] == 'DLSSPass')
    fwd = sum(c['ms'] for c in w['named'] if c['kind'] == 'SimplePassData' and FORWARD_RX.search(c['name']))
    return {'frame period': w['period'], 'in passes': w['total'],
            'G-buffer': k.get('GBufferPassData', {}).get('gpu'),
            'DLSS (DLSSPass calls)': dlss if any(c['name'] == 'DLSSPass' for c in w['named']) else None,
            'cascades': k.get('CascadeShadowPassData (shadow)', {}).get('gpu'),
            'transparent + forward (named SimplePassData)': fwd if w['named'] else None,
            'terrain chain (TerrainModule)': k.get('TerrainModule', {}).get('gpu')}


def view_pixels(w, views):
    """(PS invocations per view in millions, which call) from a full-screen call (no input-assembler primitives, PS > 0)
    present in every view: a kind with k = calls / views calls per view, the first offset j whose calls j, k + j, ... are
    all full-screen. (None, None) when there is none."""
    for kind in ('PassData', 'SimplePassData') + tuple(sorted(w['call_stats'])):
        cs = w['call_stats'].get(kind, {})
        cnt = w['kinds'].get(kind, {}).get('calls')
        if not cs or not cnt or abs(cnt - round(cnt)) > 0.05 or int(round(cnt)) % views:
            continue
        k = int(round(cnt)) // views
        for j in range(k):
            got = [cs.get(v * k + j) for v in range(views)]
            if all(g and g['ia'] == 0 and g['ps'] > 0 for g in got):
                return [g['ps'] for g in got], '%s #%s' % (kind, ', #'.join(str(v * k + j) for v in range(views)))
    return None, None


def per_view(w, views):
    """(table {view: {part: ms}}, shared ms, checks [str], focus pair or None)."""
    tab = {v: {} for v in range(views)}
    assigned = 0.0
    for kind, calls in w['order'].items():
        if kind in ('PassData', 'SimplePassData') or 'shadow' in kind.lower():
            continue
        n = len(calls)
        per_frame = w['kinds'].get(kind, {}).get('calls')
        cnt = int(round(per_frame)) if per_frame else n
        if cnt < views or cnt % views or n != cnt:
            continue
        k = cnt // views
        for i, ms, _ in calls:
            tab[i // k][kind] = tab[i // k].get(kind, 0.0) + ms
            assigned += ms
    by_name = {}
    for c in w['named']:
        by_name.setdefault((c['kind'], c['name']), []).append(c)
    for (kind, nm), cs in by_name.items():
        if len(cs) != views:
            continue
        for v, c in enumerate(sorted(cs, key=lambda x: x['n'])):
            key = '%s "%s"' % (kind, nm)
            tab[v][key] = tab[v].get(key, 0.0) + c['ms']
            assigned += c['ms']
    shared = (w['total'] or 0.0) - assigned
    checks, focus = [], None
    px, src = view_pixels(w, views)
    if px and views == 4:
        ok = all(max(a, b) > 0 and abs(a - b) <= PAIR_TOL * max(a, b) for a, b in ((px[0], px[1]), (px[2], px[3])))
        checks.append('pixels per view from the full-screen call %s (PS invocations, M): %s -> views 0/1 and 2/3 pair '
                      'within %d %%: %s' % (src, ' / '.join('%.3f' % x for x in px), PAIR_TOL * 100,
                                            'yes' if ok else 'NO'))
        if not ok:
            checks.append('view order not confirmed')
    else:
        checks.append('no full-screen call with pipeline statistics in every view: view order not confirmed')
    dl = [sum(ms for p, ms in tab[v].items() if p == 'PassData "DLSSPass"') for v in range(views)]
    if views == 4 and any(dl):
        focus = (2, 3) if dl[2] + dl[3] > dl[0] + dl[1] else (0, 1)
        checks.append('DLSSPass per view (ms): %s -> focus = views %d/%d (the larger DLSS pair)'
                      % (' / '.join('%.3f' % x for x in dl), focus[0], focus[1]))
    elif px and views == 4:
        focus = (2, 3) if px[2] + px[3] > px[0] + px[1] else (0, 1)
        checks.append('no DLSSPass calls: focus = views %d/%d by pixels (probably)' % focus)
    return tab, shared, checks, focus


def mean_of(xs):
    xs = [x for x in xs if x is not None]
    return statistics.fmean(xs) if xs else None


def f(x, n=3):
    return 'n/a' if x is None else ('%.*f' % (n, x))


# ---- which start ----------------------------------------------------------------------------------------------------

def sources(run, pinned=''):
    """(files, marks folder or None, notes)."""
    if os.path.isfile(run):
        return [run], None, []
    base = run
    if pinned:
        for c in (pinned, os.path.join(run, 'rig', pinned), os.path.join(run, pinned)):
            if os.path.isdir(c):
                base = c
                break
        else:
            return [], None, ['--arm %s: no such folder' % pinned]
    for rel in ('DcsQvCull.log', os.path.join('live-logs', 'DcsQvCull.log')):
        if os.path.isfile(os.path.join(base, rel)):
            return [os.path.join(base, rel)], base, []
    reps = sorted(glob.glob(os.path.join(glob.escape(base), 'module', 'report_*.txt'))) + \
        sorted(glob.glob(os.path.join(glob.escape(base), 'report_*.txt')))
    if reps:
        return reps, base, []
    rig = os.path.join(base, 'rig')
    arms = sorted((d for d in (os.listdir(rig) if os.path.isdir(rig) else []) if d.startswith('gpumap_')), reverse=True)
    for d in arms:
        p = os.path.join(rig, d)
        f2, mk, notes = sources(p)
        if f2:
            return f2, mk, ['read %s (the newest gpumap_ arm with a log)' % d] + notes
    return [], None, ['no DcsQvCull.log, report_*.txt or rig\\gpumap_* arm under %s' % run]


def load(paths, marks_dir):
    wins = []
    for p in paths:
        wins += parse(read_lines(p), p)
    name_windows(wins, read_marks(marks_dir) if marks_dir else [])
    return wins


# ---- output ---------------------------------------------------------------------------------------------------------

def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--arm', default='')
    ap.add_argument('--out', default='')
    ap.add_argument('--views', type=int, default=4)
    ap.add_argument('--base', nargs='*', default=[])
    ap.add_argument('--min-frames', type=int, default=MIN_FRAMES)
    a = ap.parse_args(argv)
    if not os.path.exists(a.run) or a.views < 1:
        print('no such run: %s' % a.run if not os.path.exists(a.run) else '--views must be >= 1')
        return 2
    paths, marks_dir, notes = sources(a.run, a.arm)
    wins = load(paths, marks_dir) if paths else []
    base_paths = []
    for b in a.base:
        base_paths += sources(b)[0]
    base = [w for w in load(base_paths, None) if not usable(w, a.min_frames)] if base_paths else []
    good = [w for w in wins if not usable(w, a.min_frames)]
    names = []
    for w in good:
        if w['name'] not in names:
            names.append(w['name'])
    by = {n: [w for w in good if w['name'] == n] for n in names}
    repeat = {}
    for n, ws in by.items():
        if len(ws) >= 2:
            tots = [w['total'] for w in ws]
            repeat[n] = (max(tots) - min(tots)) / max(tots) if max(tots) else None
    if not good:
        verdict = 'NO DATA'
    elif any(r is not None and r <= REPEAT_TOL for r in repeat.values()):
        verdict = 'COMPLETE'
    else:
        verdict = 'PARTIAL'
    out_dir = a.out or (os.path.dirname(a.run) if os.path.isfile(a.run) else a.run)
    me = os.path.abspath(__file__)
    md = ['# Read-out GPU map: %s' % os.path.basename(os.path.normpath(a.run)), '',
          'Written %s by readout_gpumap.py (sha16 %s). REPORT: no gain claim, no lever judged.'
          % (dt.datetime.now().strftime('%Y-%m-%d %H:%M'), sha16(me)), '',
          '**Map: %s** (%d usable of %d windows; COMPLETE needs two windows of one name within %d %% in passes)'
          % (verdict, len(good), len(wins), REPEAT_TOL * 100), '']
    md += ['- %s' % x for x in notes]
    md += ['', '## Windows', '', '| window | source | frames | usable | period | in passes | between | probe RT ms | xrEndFrame |',
           '|---|---|---|---|---|---|---|---|---|']
    for w in wins:
        why = usable(w, a.min_frames)
        md.append('| %s | %s | %d of %d | %s | %s | %s | %s | %s | %s |' % (
            w['name'], os.path.basename(w['src']), w['frames'], w['measured'], 'yes' if not why else 'no: ' + '; '.join(why),
            f(w['period'], 2), f(w['total'], 2), f(w['between']), f(w['probe_ms']), f(w['xr'])))
    doc = {'reader': 'readout_gpumap.py', 'reader_sha16': sha16(me), 'verdict': verdict, 'windows': [], 'names': {},
           'notes': notes, 'written': dt.datetime.now().isoformat(timespec='seconds')}
    for w in wins:
        doc['windows'].append({k: w[k] for k in ('name', 'src', 'frames', 'measured', 'period', 'total', 'between',
                                                 'probe_ms', 'xr')} | {'usable': not usable(w, a.min_frames)})
    bgroups = {}
    if base:
        for g in groups(base[0]):
            bgroups[g] = mean_of([groups(w)[g] for w in base])
    for n, ws in by.items():
        md += ['', '## %s (%d window%s%s)' % (n, len(ws), '' if len(ws) == 1 else 's',
                                             '' if n not in repeat else ', in-pass spread %.1f %%' % (100 * repeat[n])), '']
        g = {k: mean_of([groups(w)[k] for w in ws]) for k in groups(ws[0])}
        md += ['| group (GPU ms per frame) | now | base | now - base |', '|---|---|---|---|']
        for k, v in g.items():
            b = bgroups.get(k)
            md.append('| %s | %s | %s | %s |' % (k, f(v), f(b), f(v - b) if v is not None and b is not None else 'n/a'))
        kinds = sorted({k for w in ws for k in w['kinds']}, key=lambda k: -(mean_of([w['kinds'].get(k, {}).get('gpu') for w in ws]) or 0))
        md += ['', '| pass kind | GPU ms | spread | calls/frame | CPU ms |', '|---|---|---|---|---|']
        kd = {}
        for k in kinds:
            xs = [w['kinds'][k]['gpu'] for w in ws if k in w['kinds']]
            kd[k] = dict(gpu=mean_of(xs), spread=(max(xs) - min(xs)) if len(xs) > 1 else None,
                         calls=mean_of([w['kinds'][k]['calls'] for w in ws if k in w['kinds']]),
                         cpu=mean_of([w['kinds'][k]['cpu'] for w in ws if k in w['kinds']]))
            md.append('| %s | %s | %s | %s | %s |' % (k, f(kd[k]['gpu']), f(kd[k]['spread']), f(kd[k]['calls'], 1), f(kd[k]['cpu'])))
        tab, shared, checks, focus = per_view(ws[0], a.views)
        lab = {v: ('focus' if focus and v in focus else 'periphery' if focus else 'view') + ' %s' % ('L' if v % 2 == 0 else 'R')
               for v in range(a.views)} if a.views == 4 else {v: 'view %d' % v for v in range(a.views)}
        md += ['', '### Per view (first window: %s)' % ws[0]['name'], ''] + ['- %s' % c for c in checks]
        md += ['', '| view | GPU ms given to it | largest parts |', '|---|---|---|']
        for v in range(a.views):
            parts = sorted(tab[v].items(), key=lambda x: -x[1])
            md.append('| %d %s | %s | %s |' % (v, lab[v], f(sum(tab[v].values())),
                                              ', '.join('%s %.3f' % (p, ms) for p, ms in parts[:5])))
        md.append('| shared (counted once) | %s | shadows, terrain chain, unnamed and unpaired calls |' % f(shared))
        doc['names'][n] = {'windows': len(ws), 'spread': repeat.get(n), 'groups': g, 'base_groups': bgroups, 'kinds': kd,
                           'per_view': {str(v): tab[v] for v in range(a.views)}, 'shared': shared, 'checks': checks,
                           'focus': list(focus) if focus else None}
    os.makedirs(out_dir, exist_ok=True)
    base_name = os.path.join(out_dir, 'readout-gpumap')
    with open(base_name + '.md', 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(base_name + '.json', 'w', encoding='utf-8') as fh:
        json.dump(doc, fh, indent=1, default=str)
    print('VERDICT gpumap: %s (%s.md)' % (verdict, base_name))
    return 0


if __name__ == '__main__':
    sys.exit(main())
