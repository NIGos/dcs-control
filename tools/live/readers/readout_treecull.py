r"""readout_treecull.py (2026-12-16, written before any flight of this item): queue Q66, the gain flight of the distant trees' compute cull
([D3D] TreeCull=3). Rule: native\dcsqvcull\notes\tree-cull.md, its limits as they stood before the lever was written.

  py -3 -I readout_treecull.py --run <round>                     writes <round>\readout-treecull.md / .json
  py -3 -I readout_treecull.py --early --arm <run>\early --item treecull   the rig's watchdog, behind the identity phase

PRE-REGISTERED (fly-r12-treecull.ps1, one start, about 12 min with load and exit):
  regime     census_f4_germany_f2.miz, frame generation Auto and DLSS 5 on, HoldPose, [Governor] Enabled 0, TreesByLimit 0, BillboardVbSpread 256,
             BillboardPack 272, passes 5, BillboardVbSpreadTiming 35, log intervals 2 s (the trees' clock) and 1 s (the lever).
  identity   'ident f1' 40 s in the cockpit, 'ident f2' 40 s outside: TreeCull=3, TreeCullCheck=1. Never part of the time.
  gate       right behind it (the watchdog): the lever did not cull, the clock of the trees does not write, or under 200 comparisons: the start ends, INVALID.
             A differing bit: the start ends as planned, KILL.
  blocks     'f2 block k on|off', then 'f1 block k on|off', k = 1..16, "off on on off" x 4; OFF = TreeCull 0, ON = TreeCull 3. 8 s each, 10 s where the lever
             is switched on. A block's lines: those that begin 2 s or more behind its mark (4 s where the lever is switched on) and end before the next
             mark, with the block's own tag.
             CHANGED 2026-12-17, before any block was flown (20261217-0227 ended before them): it was 8 s and 2.5 s for every block. The engine reads its
             file up to 1 s after it is written and begins a new line then; the lever culls from 2.1 s after that (log of 0227). With the old values most
             pairs would have been lost. No limit below was touched.
  GPU        billboard_ms with timing bit 5: the GPU time a frame of all distant trees' draws of the G-buffer passes, with everything the cull adds around
             them (its dispatches before, its second draw after). Saved = OFF - ON of a pair, frames as weights. Before the flight: the same clock varied
             by 0.002 to 0.008 ms from block to block on this mission (rounds 20261203-0452 and -0607, frame generation off), so 8 pairs resolve 0.02 ms;
             even ten times that spread leaves 0.179 ms (the price run) above the limit of 0.10. The whole passes (gbuffer_ms) vary by 0.02 to 0.2: a report.
  price      price_ms of the ON blocks, the lever's own clock on the render thread (one frame in 16, clock cost taken off).
  clean      2 lines or more of the trees' clock, 1 of the lever (2 before 12-17); no outside cause (readout_block2.dirty); ON: batches culled in 90 % of the frames or more; OFF: none;
             the same number of tree draws a frame within 2 % in both blocks of a pair. MIN_PAIRS 8 is all there are in each view: up to two may be lost
             before the view is NOT RESOLVED (6), and fewer than 8 can only give GO LIMITS NOT MET, never GO.
  verdict    one-sided 95 % t bounds over the pairs, each view by itself:
             KILL          a differing bit; or the upper bound of the GPU saved under 0.10 ms in either view; or the mean price over its limit
                           (a fifth of the mean saving measured there, at most 0.06 ms).
             GO            in both views 8 clean pairs, lower bound of the GPU saved at least 0.10 ms, upper bound of the price within its limit; 200 identity
                           comparisons or more, both eyes, in both views, none differing, the control (DCS against DCS) clean; no latch, no fault; the start proven.
             NOT RESOLVED  anything else, with the reason. NO DATA: no log, or the trees' hook was taken out.
  safeguard  the upper bound of what the G-buffer passes as a whole save is under 0 in a view: the trees' clock is not believed, NOT RESOLVED.
  A GO is for the ramp. The guard in the low flight (ON - OFF at most +0.03 ms) is another start and stays owed.
  REPORT     gbuffer_ms, render thread and frame interval ON - OFF, share of trees dropped, batches.
Exit code: 0 GO, 1 KILL, 2 NOT RESOLVED / INVALID, 3 no input.
"""
import argparse
import datetime as dt
import glob
import json
import math
import os
import re
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import early                      # noqa: E402
import readout_block1 as rb       # noqa: E402
import readout_block2 as rb2      # noqa: E402
import readout_verify2933 as v33  # noqa: E402

ITEM = 'treecull'
SETTLE, SETTLE_ON = 2.0, 4.0
UNABLE_SHARE = 0.05
PAIRS, MIN_PAIRS = 8, 6
NEED_MS, PRICE_CAP, PRICE_SHARE = 0.10, 0.06, 5.0
MIN_CHECKS = 200
CULL_SHARE = 0.90
BASE = {'f1': 100, 'f2': 200}
T95 = {1: 6.314, 2: 2.920, 3: 2.353, 4: 2.132, 5: 2.015, 6: 1.943, 7: 1.895}
BLOCK_RX = re.compile(r'^(f1|f2) block (\d+) (on|off)$')
VB_RX = re.compile(r'vb spread: ([\d.]+) s (\(partial[^)]*\) )?block=(\d+) .*?timing=(\d+) .*?draws seen=\d+ \(([\d.]+)/f\).*?gpu frames=(\d+) .*?gbuffer_ms=([\d.]+) '
                   r'.*?billboard_ms=([\d.]+) (?:.*?flat_billboard_ms=([\d.]+) )?')
LEVER_RX = re.compile(r'tree cull lever (window|total): v=1 (.*)$')
PERF_RX = re.compile(r'perf: fps=([\d.]+) ft p50/p95=([\d.]+)/[\d.]+ ms render-thread busy=(\d+)%')
BAD_RX = re.compile(r'tree cull: (OFF for this session|a fault|not started)|vb spread: OFF for this session')
DIFFER = 'identity: '


def ci(xs):
    m = statistics.fmean(xs)
    if len(xs) < 2:
        return m, -math.inf, math.inf
    h = T95.get(len(xs) - 1, 1.895) * statistics.stdev(xs) / math.sqrt(len(xs))
    return m, m - h, m + h


def mean(v, w):
    return sum(a * b for a, b in zip(v, w)) / sum(w)


def fields(s):
    return {k: float(v) for k, v in re.findall(r'(\w+)=(-?[\d.]+)', s)}


def load(arm):
    """The start's lines, read once: (marks, [(t, vb match)], [(t, kind, fields)], [(t, perf match)], bad lines, timed lines)."""
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    vb, lv, pf, bad = [], [], [], []
    for t, l in tl:
        if 'vb spread: ' in l and (m := VB_RX.search(l)):
            vb.append((t, m))
        elif 'tree cull lever ' in l and (m := LEVER_RX.search(l)):
            lv.append((t, m[1], fields(m[2])))
        elif 'perf: ' in l and (m := PERF_RX.search(l)):
            pf.append((t, m))
        if BAD_RX.search(l):
            bad.append(l[13:200])
    return rb.marks(arm), vb, lv, pf, bad, tl


def identity(d):
    """{view: the last total line's fields of its phase}."""
    mk, _, lv, _, _, _ = d
    out = {}
    for i, (t, lab) in enumerate(mk):
        if lab in ('ident f1', 'ident f2'):
            e = mk[i + 1][0] if i + 1 < len(mk) else dt.datetime.max
            x = [f for s, kind, f in lv if kind == 'total' and t <= s <= e + dt.timedelta(seconds=1)]
            if x:
                out[lab[-2:]] = x[-1]
    return out


def checks(d):
    """(comparisons, reasons it is not enough, reasons it is a KILL)."""
    ident = identity(d)
    n, short, kill = 0, [], []
    for v in ('f1', 'f2'):
        f = ident.get(v)
        if not f:
            short.append('no lever line in ident %s' % v)
            continue
        n += int(f['checks_l'] + f['checks_r'])
        if f['check_bad']:
            kill.append('%d culled batches differ in %s' % (f['check_bad'], v))
        if f['control_bad']:
            short.append('the control differs %d times in %s (DCS against DCS)' % (f['control_bad'], v))
        if not (f['checks_l'] and f['checks_r'] and f['controls']):
            short.append('%s: not both eyes and the control compared (%d, %d, %d)' % (v, f['checks_l'], f['checks_r'], f['controls']))
        if f['gpu_refused']:   # such a batch is drawn packed: compared, it proves nothing
            short.append('%s: the shaders refused %d of %d batches' % (v, f['gpu_refused'], f['gpu_batches']))
        if f['frames'] and f['cut_frames'] < CULL_SHARE * f['frames']:
            short.append('%s: batches culled in %d of %d frames' % (v, f['cut_frames'], f['frames']))
        if f.get('check_unable', 0) > UNABLE_SHARE * (f['checks_l'] + f['checks_r'] + f['controls']):
            short.append('%s: the check could not compare %d times (a refused target is named in DcsQvCull.log)' % (v, f['check_unable']))
    if n < MIN_CHECKS:
        short.append('%d comparisons, %d wanted' % (n, MIN_CHECKS))
    return n, short, kill


def blocks(d, arm):
    mk, vb, lv, pf, _, tl = d
    out = {}
    for i, (t, lab) in enumerate(mk):
        m = BLOCK_RX.match(lab)
        if not m or i + 1 >= len(mk):
            continue
        before = BLOCK_RX.match(mk[i - 1][1]) if i else None
        turned = m[3] == 'on' and not (before and before[3] == 'on')
        s, e = t + dt.timedelta(seconds=SETTLE_ON if turned else SETTLE), mk[i + 1][0]
        inside = lambda x, sec: x <= e and x - dt.timedelta(seconds=sec) >= s
        tag = BASE[m[1]] + int(m[2])
        w = [x for q, x in vb if not x[2] and int(x[3]) == tag and int(x[4]) & 34 == 34 and int(x[6]) > 0 and inside(q, float(x[1]))]
        c = [f for q, kind, f in lv if kind == 'window' and s <= q <= e and (m[3] == 'off' or inside(q, f['sec']))]
        p = [x for q, x in pf if inside(q, 2.0)]
        b = dict(view=m[1], k=int(m[2]), want=m[3], lines=len(w), why=[])
        if w:
            n = [int(x[6]) for x in w]
            b['trees'], b['gb'], b['draws'] = mean([float(x[8]) for x in w], n), mean([float(x[7]) for x in w], n), mean([float(x[5]) for x in w], n)
            if all(x[9] for x in w):
                b['flat'] = mean([float(x[9]) for x in w], n)   # the shadow pass's trees: readout_treelow.py
        if p:
            b['ft'] = statistics.fmean(float(x[2]) for x in p)
            b['rt'] = statistics.fmean(10.0 * float(x[3]) / float(x[1]) for x in p)
        if len(w) < 2:
            b['why'].append('%d lines of the trees\' clock' % len(w))
        if b['want'] == 'on':
            fr = sum(f['frames'] for f in c)
            tf = [f for f in c if f['timed_frames'] > 0 and f['price_ms'] >= 0]
            if not tf:
                b['why'].append('%d lever lines' % len(c))
            else:
                b['price'] = mean([f['price_ms'] for f in tf], [f['timed_frames'] for f in tf])
                b['dropped'] = statistics.fmean(f['dropped_pct'] for f in c)
            if not fr or sum(f['cut_frames'] for f in c) < CULL_SHARE * fr:
                b['why'].append('batches culled in %d of %d frames' % (sum(f['cut_frames'] for f in c), fr))
            if any(f['checks_l'] + f['checks_r'] + f['controls'] for f in c):
                b['why'].append('the identity check ran')
        elif any(f['cut_frames'] for f in c):
            b['why'].append('OFF, but batches were culled')
        b['why'] += rb2.dirty(tl, s, e, arm, t)
        out[b['view'], b['k']] = b
    return out


def view(bl, v):
    r = dict(view=v, pairs=[], lost=[])
    for a in range(1, 2 * PAIRS, 2):
        x, y = bl.get((v, a)), bl.get((v, a + 1))
        if not x or not y or x['want'] == y['want']:
            r['lost'].append('%d+%d: not flown' % (a, a + 1))
            continue
        on, off = (x, y) if x['want'] == 'on' else (y, x)
        why = x['why'] + y['why']
        if not why and abs(on['draws'] - off['draws']) > 0.02 * off['draws']:
            why = ['%.1f tree draws a frame against %.1f' % (on['draws'], off['draws'])]
        if why:
            r['lost'].append('%d+%d: %s' % (a, a + 1, '; '.join(why)))
            continue
        r['pairs'].append(dict(saved=off['trees'] - on['trees'], gb=off['gb'] - on['gb'], price=on['price'], off=off['trees'], dropped=on['dropped'],
                               rt=on['rt'] - off['rt'] if 'rt' in on and 'rt' in off else None, ft=on['ft'] - off['ft'] if 'ft' in on and 'ft' in off else None))
    p = r['pairs']
    if len(p) >= 2:
        for k in ('saved', 'gb', 'price'):
            r[k] = ci([x[k] for x in p])
        for k in ('rt', 'ft'):
            q = [x[k] for x in p if x[k] is not None]
            r[k] = ci(q) if len(q) >= 2 else None
        r['off'], r['dropped'] = statistics.fmean(x['off'] for x in p), statistics.fmean(x['dropped'] for x in p)
        r['limit'] = max(0.0, min(PRICE_CAP, r['saved'][0] / PRICE_SHARE))
    return r


def judge(arm, run=None, dcs_logs=None):
    d = load(arm)
    if not d[5]:
        return dict(verdict='NO DATA', why='no DcsQvCull.log')
    n, short, kill = checks(d)
    bl = blocks(d, arm)
    vs = [view(bl, v) for v in ('f1', 'f2')]
    out = dict(comparisons=n, identity=identity(d), views=vs, bad=d[4], blocks=[bl[k] for k in sorted(bl)])
    open_ = list(short)
    if d[4] and not kill:
        open_.append(d[4][0])
    for r in vs:
        v = r['view']
        if len(r['pairs']) < MIN_PAIRS:
            open_.append('%s: %d clean pairs' % (v, len(r['pairs'])))
            continue
        if r['gb'][2] < 0:
            open_.append('%s: the passes as a whole got slower, the trees\' clock is not believed' % v)
            continue
        if r['saved'][2] < NEED_MS:
            kill.append('%s saves at most %.3f ms' % (v, r['saved'][2]))
        elif r['price'][0] > r['limit']:
            kill.append('%s costs %.3f ms of the render thread, %.3f allowed' % (v, r['price'][0], r['limit']))
        if r['saved'][1] < NEED_MS:
            open_.append('%s: lower bound %.3f ms' % (v, r['saved'][1]))
        if r['price'][2] > r['limit']:
            open_.append('%s: price up to %.3f, %.3f allowed' % (v, r['price'][2], r['limit']))
        if len(r['pairs']) < PAIRS:
            open_.append('%s: %d of %d pairs clean' % (v, len(r['pairs']), PAIRS))
    e = str(rb.run_json(arm).get('error') or '')
    if kill:
        out['verdict'], out['why'] = 'KILL', '; '.join(kill)
    elif 'watchdog ABORT' in e:
        out['verdict'], out['why'] = 'INVALID', e[:300]
    elif open_:
        out['verdict'], out['why'] = 'NOT RESOLVED', '; '.join(open_)
    else:
        why = v33.unproven(arm, run or os.path.dirname(os.path.dirname(os.path.normpath(arm))), dcs_logs, 'census_f4_germany_f2.miz')
        out['verdict'], out['why'] = ('NOT RESOLVED', 'the start proves nothing: ' + why) if why else ('GO', 'on the ramp; the guard in the low flight is owed')
    return out


def render(o, where):
    r = ['# Read-out: compute cull of the distant trees (Q66)', '', where, '', '**Verdict: %s** (%s)' % (o['verdict'], o['why']), '']
    if 'views' not in o:
        return '\n'.join(r) + '\n'
    r.append('- identity: %d culled batches compared; %s' % (o['comparisons'], '; '.join(
        '%s eyes %d / %d, differing %d, control %d, differing %d' % (v, f['checks_l'], f['checks_r'], f['check_bad'], f['controls'], f['control_bad']) for v, f in o['identity'].items()) or 'none'))
    for v in o['views']:
        r.append('- %s: %d clean pairs' % (v['view'], len(v['pairs'])) + ('' if 'saved' not in v else
                 ': GPU saved %.4f ms [%.4f, %.4f] of %.4f; price %.4f ms [%.4f, %.4f], %.4f allowed; %.1f %% of the trees dropped' % (
                     *v['saved'], v['off'], *v['price'], v['limit'], v['dropped'])))
        for k, name in (('gb', 'the G-buffer passes, saved'), ('rt', 'render thread, ON - OFF'), ('ft', 'frame interval, ON - OFF')):
            if v.get(k):
                r.append('  - REPORT %s: %.3f ms [%.3f, %.3f]' % (name, *v[k]))
        r += ['  - lost pair ' + x for x in v['lost']]
    r += ['- ' + x for x in o['bad']]
    return '\n'.join(r) + '\n'


def early_main(argv):
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, need_marks=False)
    d = load(a.arm)
    n, short, kill = checks(d)
    if kill:
        return early.finish([DIFFER + '; '.join(kill)], info)   # an answer: the starter's endOn
    if not [1 for _, m in d[1] if int(m[4]) & 34 == 34 and float(m[8]) > 0]:
        short.append('the trees\' GPU time is not in the log (BillboardVbSpreadTiming)')
    return early.finish(probs + short + d[4][:2], info + ['%d culled batches compared, none differs' % n])


def main(argv):
    if '--early' in argv:
        return early.guarded(early_main, argv)
    ap = argparse.ArgumentParser()
    ap.add_argument('--run')
    ap.add_argument('--arm')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(argv)
    if not (a.run or a.arm):
        ap.error('--run or --arm')
    arms = [a.arm] if a.arm else sorted((x for x in glob.glob(os.path.join(a.run, 'rig', ITEM + '_*')) if os.path.isdir(x)), key=lambda x: re.findall(r'\d{4}-\d{4}', x)[-1:])
    if not arms:
        print('no rig\\%s_* arm in %s' % (ITEM, a.run))
        return 3
    o = judge(arms[-1], a.run, a.dcs_logs)
    md, dest = render(o, 'arm: ' + arms[-1]), a.run or a.arm
    with open(os.path.join(dest, 'readout-treecull.md'), 'w', encoding='utf-8') as fh:
        fh.write(md)
    with open(os.path.join(dest, 'readout-treecull.json'), 'w', encoding='utf-8') as fh:
        json.dump(o, fh, indent=1, default=str)
    print(md)
    print('VERDICT treecull: ' + o['verdict'])
    return {'GO': 0, 'KILL': 1, 'NO DATA': 3}.get(o['verdict'], 2)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
