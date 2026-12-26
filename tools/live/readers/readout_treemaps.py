"""readout_treemaps.py (2026-12-23, written before any flight): the counting start for the distant trees of Caucasus and Persian Gulf (fly-r12-treemaps.ps1; artifacts\\research-2026-12-23\\trees\\TONIGHT.md).
  py -3 -I readout_treemaps.py --run <round>                   writes readout-treemaps.md / .json; exit 0 with any verdict
  py -3 -I readout_treemaps.py --early --arm <run>\\early        the rig's watchdog: the buffer sizes do not match = the start ends, nothing behind it would count
  py -3 -I readout_treemaps.py --arm-log <arm folder>          one start, printed (a test of this reader)
  py -3 -I readout_treemaps.py --selftest                      finds the lines of one start with two maps

sizes    the far trees' buffers: indices 48 / vertices 576 or 432, or 24 / 288 bytes, stride 72. None of them met: OPEN, with what DCS binds instead
trees    speedtree4.1 draws a tree twice, so every number of trees here is half the log's. Hidden share = dropped_pct of the culled batches
saving   dropped trees a frame, both eyes, x 1.0 ms per million (Germany, 2026-12-17): an estimate, no measured gain
verdict  per map. A compare that differs, or the lever off for the session: NO-GO, with the reason. Saving at or under 0.05 ms in every scene: NO-GO for the cull there. Above in one: its own A/B is next.
         No batch culled though the largest one is under the lever's floor of 65,000 records: NO-GO at that floor, only spread and packing can act. Culled but not compared in both eyes, a scene
         without its lines, or nothing culled with batches above the floor: OPEN
one start with both maps (-OneStart): the lines are cut at the mark 'map <name>'; a mission change that failed leaves the second map without data, the first one counts.
         Scatter it rests on: the dropped share stood at 96.21 to 96.23 % from window to window (round 20261217-0334), so 25 s a view (2026-12-23, before any flight)
spread   blocks stock, all, all, stock (spread, packing and cull together), 12 s each: GPU ms of the trees' draws with the packing's own work. "less" when both halves say so and the difference is larger than
         any state's own change between the halves; else it cannot be said. An indication, no verdict on frame time
CHANGED 2026-12-24 after round 20261224-0550, how the lines are found, no rule and no bound:
  - 'the smaller far meshes ... taken too' is written once in a DCS session, so it is looked for in the whole log, not in the lines of one map
  - -OneStart cuts at the mark 'mission change', not at 'map <name>': the second map's buffers are read, and logged, while it loads, 25 s before that mark
  - max-N counts since the start of DCS and never goes back: with two maps the second one's 'largest batch' is an upper bound. The floor of 65,000 is in RECORDS, two for a tree: 31,856 trees = 63,712 records"""
import argparse
import collections
import datetime as dt
import glob
import json
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import early  # noqa: E402
import readout_block1 as rb  # noqa: E402
import readout_rcsmoke as rc  # noqa: E402
import readout_verify2933 as v33  # noqa: E402

LIMIT, FLOOR, MS = .05, 65000, 1.0 / 1e6
SMALL = {(48, 576), (48, 432), (24, 288)}
IA = re.compile(r'vb spread ia #\d+ .*? ib (\w+) fmt (-?\d+) off \d+ bytes (\d+) \| vb \w+ stride (\d+) off \d+ bytes (\d+) \| topo -?\d+ -> (.*)')
KV = re.compile(r'([\w-]+)=(-?[\d.]+)')
SCENES = ('parked', 'outside', 'low', 'far camera')


def kv(l):
    out = {}
    for k, v in KV.findall(l):
        try:
            out.setdefault(k, float(v))
        except ValueError:
            pass
    return out


def sizes(L, whole=None):
    """(small sizes met, what DCS binds instead, why nothing can be said)."""
    ia = [m for l in L for m in [IA.search(l)] if m]
    met = {(int(m[3]), int(m[5])) for m in ia if m[6].startswith('match')} & SMALL
    vb = {int(m[1]) for l in L for m in [re.search(r'vb spread: source VB \w+: (\d+) bytes', l)] if m}
    met |= {s for s in SMALL if s[1] in vb}
    other = collections.Counter('%s/%s stride %s' % (m[3], m[5], m[4]) for m in ia if not m[6].startswith('match'))
    if not any('the smaller far meshes' in l and 'taken too' in l for l in whole or L):
        return met, other, 'the module does not know BillboardSmallMeshes or it is off'
    if not ia and not vb:
        return met, other, 'no indirect draw was looked at: the timing hook does not run'
    return met, other, ''


def said(met, other):
    return 'indices / vertices ' + ', '.join('%d/%d' % s for s in sorted(met)) if met else 'none of 48/576, 48/432, 24/288; DCS binds ' + (', '.join('%s (%d)' % x for x in other.most_common(8)) or 'only the ten-vertex mesh')


def windows(arm, leg=0):
    mk = part(rb.marks(arm), arm, leg)
    return [(l, t, mk[i + 1][0]) for i, (t, l) in enumerate(mk[:-1])]


def part(x, arm, leg):
    """(time, text) pairs of one map: leg 0 all, 1 before the change of the mission, 2 behind it."""
    M = rb.marks(arm)
    cut = next((t for t, l in M if l == 'mission change'), None) or next((t for t, l in M if re.match(r'map (caucasus|gulf)$', l)), None)
    if not leg or cut is None:
        return x if leg < 2 else []
    return [y for y in x if (y[0] < cut) == (leg == 1)]


def inside(tl, w, key, skip=0):
    """The key's lines whose window lies inside w, from skip s behind its mark."""
    out = []
    for t, l in tl:
        if key in l and w[1] < t <= w[2]:
            m = re.search(r'\bsec=([\d.]+)|vb spread: ([\d.]+) s', l)
            if m and t - dt.timedelta(seconds=float(m[1] or m[2])) >= w[1] + dt.timedelta(seconds=skip) and '(partial' not in l:
                out.append(kv(l))
    return out


def scene(tl, w):
    x = inside(tl, w, 'tree cull lever window: ', 5)
    v = [y for y in inside(tl, w, 'vb spread: ', 5) if 'max-N' in y]
    s = lambda k: sum(y.get(k, 0) for y in x)  # noqa: E731
    o = dict(frames=s('frames'), cut=s('cut_frames'), bad=s('check_bad'), control_bad=s('control_bad'), checks_l=s('checks_l'), checks_r=s('checks_r'), refused=s('gpu_refused'), max_n=max([y['max-N'] for y in v] or [0]) / 2,
             billboard_ms=statistics.median([y['billboard_ms'] for y in v]) if v else None, gbuffer_ms=statistics.median([y['gbuffer_ms'] for y in v]) if v else None,
             drawn=sum(y.get('instances', 0) for y in v) / max(1, sum(y.get('frames', 0) for y in v)) / 2)
    o['batch'] = s('trees') / max(1, s('gpu_batches')) / 2
    o['hidden'] = 100 * (1 - s('kept') / s('trees')) if s('trees') else None
    o['dropped'] = (s('trees') - s('kept')) / max(1, o['frames']) / 2
    o['ms'] = o['dropped'] * MS
    if not o['frames'] or not v:
        o['state'] = 'NO DATA'
    elif o['cut']:
        o['state'] = 'counted' if o['checks_l'] and o['checks_r'] else 'not compared'
    else:
        o['state'] = 'under the floor' if 0 < o['max_n'] * 2 < FLOOR else 'nothing culled'
    return o


def blocks(tl, W):
    g = collections.defaultdict(list)
    for w in W:
        m = re.match(r'block \d+ (\w+)$', w[0])
        v = [y['billboard_ms'] + y.get('prep_ms', 0) for y in inside(tl, w, 'vb spread: ', 3) if y.get('gpu', 1) and 'billboard_ms' in y and y.get('billboard_ms')] if m else []
        if v:
            g[m[1]].append(statistics.median(v))
    if any(len(g[k]) != 2 for k in ('stock', 'all')):
        return 'NO DATA (%s)' % ', '.join('%s %d' % (k, len(v)) for k, v in g.items())
    noise = max(abs(a - b) for a, b in g.values())
    out = ['trees\' GPU ms: ' + ', '.join('%s %.3f / %.3f' % (k, *v) for k, v in g.items())]
    for n, a, b in (('spread', 'stock', 'spread'), ('packing on top', 'spread', 'pack'), ('both', 'stock', 'pack'), ('cull on top', 'pack', 'all'), ('all together', 'stock', 'all')):
        if a not in g or b not in g:
            continue
        d = [y - x for x, y in zip(g[a], g[b])]
        out.append('%s %+.3f ms: %s' % (n, sum(d) / 2, 'less' if max(d) < 0 and -max(d) > noise else 'more' if min(d) > 0 and min(d) > noise else 'cannot be said'))
    return '; '.join(out)


def read(arm, run=None, leg=0):
    all_ = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    tl = part(all_, arm, leg)
    L = [l for _, l in tl]
    err = str(rb.run_json(arm).get('error') or '')
    met, other, blind = sizes(L, [l for _, l in all_])
    W = windows(arm, leg)
    S = {w[0]: scene(tl, w) for w in W if w[0] in SCENES}
    out = dict(sizes=said(met, other), scenes=S, blocks=blocks(tl, W), notes=[])
    out['notes'] += [l.strip()[13:240] for l in L if 'bb pack' in l and ('DCS VS' in l or 'card meshes only' in l)][:4]
    out['notes'] += [l.strip()[13:240] for l in L if re.search(r'tree cull: (large batches stay|pixel shader and input layout \d+: (not proven|cannot))', l)][:3]
    st = [l.split('tree cull status: ', 1)[1].strip() for l in L if 'tree cull status: ' in l]
    out['notes'] += ['tree cull status at the end: ' + st[-1][:160]] if st else []
    off = [l.strip()[13:240] for l in L if re.search(r'tree cull: OFF for this session|vb spread: OFF|vb spread verify: .* FAIL|tree cull: a fault', l)]
    fault = [l.strip()[:200] for l in rb.lines(os.path.join(arm, 'dcs.log')) + L if rc.FAULT_RX.search(l)]
    bad = sum(s['bad'] for s in S.values())
    o = {k: s['state'] for k, s in S.items()}
    if bad:
        v = 'NO-GO: %d compares differ' % bad
    elif off:
        v = 'NO-GO as built: ' + off[0]
    elif fault:
        v = 'OPEN: a fault in this start: ' + fault[0]
    elif blind:
        v = ('INVALID (%s)' % err[:200] if err and not L else 'OPEN: ' + blind)
    elif not met:
        v = 'OPEN: the sizes do not match, the lever cannot take these trees as built: ' + out['sizes']
    elif any(s['control_bad'] for s in S.values()):
        v = 'OPEN: DCS against itself differs, the compares say nothing'
    elif [k for k, s in S.items() if s['state'] == 'counted' and s['ms'] > LIMIT]:
        v = 'A/B NEXT: about %.2f ms (estimate)' % max(s['ms'] for s in S.values() if s['state'] == 'counted')
    elif len(S) < 3 or any(x in ('NO DATA', 'not compared', 'nothing culled') for x in o.values()):
        v = 'OPEN: ' + (', '.join('%s %s' % x for x in o.items()) or 'no scene flown') + (' (%s)' % err[:160] if err else '')
    elif all(x == 'under the floor' for x in o.values()):
        v = 'NO-GO for the cull at its floor of 65,000 records: no batch reaches it (the largest at most %.0f); only spread and packing can act' % (2 * max(s['max_n'] for s in S.values()))
    else:
        v = 'NO-GO for the cull: at most %.3f ms in every scene (line: %.2f)' % (max(s['ms'] for s in S.values()), LIMIT)
    if run:
        e, _ = v33.exit_row(arm, run, os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
        out['notes'].append('exit: %s, %s' % e)
    out['verdict'] = v
    return out


def text(name, r):
    o = ['## %s: %s' % (name, r['verdict']), '', '- sizes: ' + r['sizes'], '- blocks: ' + r['blocks']] + ['- ' + n for n in r['notes']]
    if r['scenes']:
        o += ['', '| scene | state | trees drawn a frame | trees a culled batch | largest batch at most (trees, since DCS started) | hidden | dropped a frame | estimate ms | billboard_ms | G-buffer ms | compares left / right / differ |', '|' + '---|' * 11]
    n = lambda x, f: '-' if x is None else f % x  # noqa: E731
    for k, s in r['scenes'].items():
        o.append('| %s | %s | %.0f | %.0f | %.0f | %s | %.0f | %.3f | %s | %s | %.0f / %.0f / %.0f |' % (k, s['state'], s['drawn'], s['batch'], s['max_n'], n(s['hidden'], '%.1f %%'), s['dropped'], s['ms'], n(s['billboard_ms'], '%.3f'),
                                                                                                      n(s['gbuffer_ms'], '%.3f'), s['checks_l'], s['checks_r'], s['bad']))
    return o + ['']


def selftest():
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        M = (('10:00', 'map caucasus'), ('20:00', 'mission change'), ('21:00', 'map gulf'), ('30:00', 'end'))
        open(os.path.join(d, 'marks.tsv'), 'w', encoding='utf-8').write('time\tqpc\tlabel\n' + ''.join('2026-12-24T05:%s.0000000+01:00\t0\t%s\n' % x for x in M))
        t0 = rb.marks(d)[0][0]
        at = lambda s, l: (t0 + dt.timedelta(seconds=s), l)  # noqa: E731
        ia = lambda s, i, v: at(s, 'vb spread ia #1 x ib 0A fmt 57 off 0 bytes %d | vb 0B stride 72 off 0 bytes %d | topo 4 -> match' % (i, v))  # noqa: E731
        ses, a, g = at(5, 'vb spread: the smaller far meshes are taken too'), ia(30, 48, 432), ia(630, 24, 288)
        for all_, leg, want, blind in (([ses, a, g], 1, {(48, 432)}, False), ([ses, a, g], 2, {(24, 288)}, False), ([ses, a], 2, set(), True), ([a, g], 2, {(24, 288)}, True)):
            met, _, why = sizes([l for _, l in part(all_, d, leg)], [l for _, l in all_])
            assert met == want and bool(why) == blind, (leg, met, why)
    print('SELFTEST OK')
    return 0


def main():
    p = argparse.ArgumentParser()
    for a in ('--run', '--arm', '--arm-log'):
        p.add_argument(a, default='')
    p.add_argument('--early', action='store_true')
    p.add_argument('--selftest', action='store_true')
    a, _ = p.parse_known_args()
    if a.selftest:
        return selftest()
    if a.early:
        probs, info = early.common(a.arm, 8.0, module=True, need_marks=False)
        met, other, blind = sizes(rb.lines(rb.qvlog(a.arm)))
        if blind or not met:
            probs.insert(0, blind or 'the sizes do not match: ' + said(met, other))   # first: the rig's endOn reads how the reason begins
        else:
            info.append('sizes ' + said(met, other))
        return early.finish(probs, info)
    if a.arm_log:
        print('\n'.join(text(os.path.basename(a.arm_log.rstrip('\\/')), read(a.arm_log))))
        return 0
    R = {}
    for d in sorted(glob.glob(os.path.join(glob.escape(a.run), 'rig', 'treemaps_*'))):
        m = re.match(r'treemaps_(caucasus|gulf)_', os.path.basename(d))
        if m:
            R[m[1]] = read(d, a.run)
        m = re.match(r'treemaps_one-(caucasus|gulf)-(caucasus|gulf)_', os.path.basename(d))
        if m:
            R[m[1]], R[m[2]] = read(d, a.run, 1), read(d, a.run, 2)
    v = '; '.join('%s %s' % (k, r['verdict']) for k, r in R.items()) or 'NO DATA: no start'
    o = ['# Distant trees of the older maps', '', 'No verdict on frame time: the milliseconds saved are an estimate from Germany.', ''] + [l for k, r in R.items() for l in text(k, r)]
    json.dump(dict(verdict=v, maps=R), open(os.path.join(a.run, 'readout-treemaps.json'), 'w', encoding='utf-8'), indent=1)
    open(os.path.join(a.run, 'readout-treemaps.md'), 'w', encoding='utf-8').write('\n'.join(o) + '\n')
    print('\n'.join(o) + '\nVERDICT ' + v)
    return 0


if __name__ == '__main__':
    sys.exit(main())
