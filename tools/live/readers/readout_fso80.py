"""readout_fso80.py (2026-12-23, before any flight): fly-r12-fso80.ps1, one start with "Disable fullscreen optimizations" ticked on DCS.exe, DLSS 5 on, one mission restart.

  py -3 -I readout_fso80.py --run <round or arm folder> --tick <fso.tsv>     writes readout-fso80.md / .json; exit 0 with any verdict

#80  PASS: the tick stood when DCS had started (fso.tsv), DCS reached the cockpit in both missions, Cheeky's loader is 0.5.4-dcsc.2 or later and DLSS 5 made its networks (DLSS-NR creates in its log), no crash.
K1   the finished mission's DLSS memory is given back at once. PASS: every "FEATURE_IDLE released" of the second load has idle_s between 1 and 10 (1 to 6 expected), there is at least one, and the
     second load's new private features take under 1,000 MB (400-750 expected, 1,240-1,470 before). FAIL: released later or not at all, or 1,000 MB and more.
     Beside it, no verdict of its own: DCS's whole video memory as DXGI counts it ('vram: DCS uses', every 10 s), median of the last 40 s of mission 1 and from 20 s to the end of mission 2: the
     creates are not a fall of the total. Before K1 the second load stood higher by the features it kept. And the longest gap without a 'perf:' line within 30 s of the release (a hitch)."""
import argparse
import glob
import json
import os
import re
import statistics as st
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_block1 as rb  # noqa: E402


def loads(path):
    out, last, rel = [], None, []
    for l in open(path, encoding='utf-8', errors='replace'):
        t = re.match(r'(?:\S+ )?(\d\d):(\d\d):(\d\d)\.(\d+)', l)
        if not t:
            continue
        s = int(t[1]) * 3600 + int(t[2]) * 60 + int(t[3])
        m = re.search(r'VRAM_STAGE (private SR|DLSS-NR) feature create .*delta_mb=([+-][\d.]+)', l)
        if m:
            if last is None or s - last > 60:
                out.append([s, 0.0, 0])
            out[-1][1] += float(m[2])
            out[-1][2] += m[1] == 'DLSS-NR'
            last = s
        m = re.search(r'FEATURE_IDLE released .*idle_s=([\d.]+)', l)
        if m:
            rel.append((s, float(m[1])))
    return out, rel


def dxgi(arm):
    log = [str(l) for l in rb.lines(rb.qvlog(arm)) or []]
    sec = lambda l: int(l[0:2]) * 3600 + int(l[3:5]) * 60 + int(l[6:8]) if re.match(r'\d\d:\d\d:\d\d', l) else None  # noqa: E731
    v = [(sec(l), int(m[1])) for l in log for m in [re.search(r' vram: DCS uses (\d+) of', l)] if m and sec(l) is not None]
    M = {}
    for m in rb.marks(arm):
        t = re.search(r'(\d\d):(\d\d):(\d\d)', str(m[0]))
        if t:
            M[m[1]] = int(t[1]) * 3600 + int(t[2]) * 60 + int(t[3])
    if 'mission 1' not in M or 'after restart' not in M:
        return 'DXGI total: NO DATA (marks)'
    a = [x for t, x in v if M['mission 1'] + 20 <= t <= M['mission 1'] + 60]
    b = [x for t, x in v if M['after restart'] + 20 <= t <= M.get('end', 10 ** 6)]
    p = sorted(t for l in log if ' perf: fps=' in l for t in [sec(l)] if t is not None and M['after restart'] <= t <= M.get('end', 10 ** 6))
    g = max([y - x for x, y in zip(p, p[1:])] or [0])
    return 'DXGI total: NO DATA (lines)' if not a or not b else 'DXGI total %d MB in mission 1, %d MB in mission 2 (%+d); longest gap between perf lines after the restart %d s (2 is none)' % (st.median(a), st.median(b), st.median(b) - st.median(a), g)


def read(arm, tick):
    ch = os.path.join(arm, 'cheeky')
    sa = next(iter(glob.glob(os.path.join(glob.escape(ch), '*Standalone*.log'))), None)
    ld = ''.join(open(p, 'rb').read().replace(b'\0', b'').decode('utf-8', 'replace') for p in glob.glob(os.path.join(glob.escape(ch), '*Loader*.log')))
    ver = sorted({tuple(int(x) for x in v) for v in re.findall(r'(\d+)\.(\d+)\.(\d+)-dcsc\.(\d+)', ld)})
    lo, rel = loads(sa) if sa else ([], [])
    marks = [m[1] for m in rb.marks(arm)]
    again = any('after restart' in m for m in marks)
    err = rb.run_json(arm).get('error')
    t = open(tick, encoding='utf-8').read() if tick and os.path.exists(tick) else ''
    why = []
    if 'running\tticked' not in t:
        why.append('the tick was not seen on DCS.exe while DCS ran')
    if not ver or ver[-1] < (0, 5, 4, 2):
        why.append('loader %s, wanted 0.5.4-dcsc.2' % ('.'.join(map(str, ver[-1])) if ver else 'names no version'))
    if not lo or not lo[0][2]:
        why.append('DLSS 5 made no network')
    if not again:
        why.append('the second mission was not reached')
    if err:
        why.append('the rig says: %s' % err)
    a = ('NO DATA' if not marks else 'FAIL' if why else 'PASS', '; '.join(why) or 'started with the tick, DLSS 5 running, two missions')
    if len(lo) < 2:
        k = ('NO DATA', '%d load(s) in the log' % len(lo))
    else:
        mine = [i for s, i in rel if lo[1][0] - 30 <= s <= lo[1][0] + 120]
        ok = mine and all(1 <= i <= 10 for i in mine) and lo[1][1] < 1000
        k = ('PASS' if ok else 'FAIL', 'load 1 %+.0f MB, load 2 %+.0f MB; released after %s s idle' % (lo[0][1], lo[1][1], '/'.join('%.1f' % i for i in mine) or 'NOT'))
    return {'#80': a, 'K1': (k[0], k[1] + '; ' + dxgi(arm))}


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--run', required=True)
    p.add_argument('--tick', default='')
    a = p.parse_args()
    arms = [a.run] if os.path.exists(os.path.join(a.run, 'marks.tsv')) else [os.path.dirname(x) for x in glob.glob(os.path.join(glob.escape(a.run), 'rig', '*_*', 'marks.tsv'))]
    r = read(max(arms, key=os.path.getmtime), a.tick) if arms else {}
    v = '; '.join('%s %s (%s)' % (k, x[0], x[1]) for k, x in r.items()) or 'NO DATA'
    json.dump(dict(verdict=v, answers=r), open(os.path.join(a.run, 'readout-fso80.json'), 'w', encoding='utf-8'), indent=1)
    open(os.path.join(a.run, 'readout-fso80.md'), 'w', encoding='utf-8').write('# GitHub #80 and K1\n\n' + '\n'.join('- %s: **%s**. %s' % (k, x[0], x[1]) for k, x in r.items()) + '\n')
    print(v)
    return 0


if __name__ == '__main__':
    sys.exit(main())
