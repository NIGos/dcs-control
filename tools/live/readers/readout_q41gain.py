r"""readout_q41gain.py (2026-12-12 evening, written before any flight of this item): queue Q41, the K16 packing gain on the
maps' shipped caches ([D3D] BillboardPackShippedOnly=1: the tree shader scan skips Saved Games metashaders2, as on a stock
install). The 12-03 / 12-06 GOs (G-buffer -0.1..-0.4 ms, flat -0.150 / -0.156 ms) were measured only with ATMOSX's
recompiled caches; identification and engagement on the shipped caches passed 12-12 (run 20261212-0227). This reads the gain.

  py -3 -I readout_q41gain.py --run <round>         writes <round>\readout-q41gain.md / .json
  py -3 -I readout_q41gain.py --arm <arm folder>    the same on one arm folder (tests)

PRE-REGISTERED (fly-r12-q41gain.ps1, one start):
  regime      census_f4_germany_f2.miz (the 12-06 flat A/B's mission), cockpit F1 after the F2 15 s / F1 10 s lead, FG OFF,
              DLSS 5 OFF, HoldPose, [Governor] Enabled 0, the start keys of block5\cum_heavy.json, BillboardVbSpread 256,
              passes 5 (G-buffer + flat), [D3D] BillboardVbSpreadTiming 1 and BillboardVbSpreadLogSec 2 (GPU ms per pass in
              every window line), BillboardPackShippedOnly 1. A 15 s prime at BillboardPack 272 before block 1 (the scan and
              the VS identification run before any ON block).
  blocks      16 x 20 s in ABBA order "off on on off" x 4: OFF = BillboardPack 0, ON = 272; each block written with
              [D3D] BillboardVbSpreadBlock = k (the window lines carry block=k) in the same engineini step as the key.
  per block   window lines "vb spread: <s> s block=k ... timing=1" that are not "(partial ...)", gpu frames > 0:
              gb = gbuffer_ms, fl = flat_ms, weighted by gpu frames; packed/f of the G-buffer ("pack K=16 packed=N (x/f")
              and of the flat pass ("flat_billboard_ms=... packed=N (x/f)").
  clean       >= 3 such lines; an ON block with G-buffer packed/f > 0 AND flat packed/f > 0; an OFF block with both 0.
  pairs       (1,2) (3,4) ... (15,16): d = (gb + fl) of ON - of OFF; a pair is clean when both blocks are. MIN_PAIRS 6.
  verdict     fewer than 6 clean pairs: INVALID (instrument / regime, never NO-GO). Else one-sided 95 % t on the mean d:
              GO        upper < 0 and mean <= -0.05 ms/frame (the K16 lever's own floor, 12-06 rule)
              PASS      upper < +0.05 ms/frame (no harm: shipped as is)
              KILL      lower > 0 (packing costs GPU on the shipped caches)
              NOT RESOLVED otherwise.
  REPORT      G-buffer and flat ON - OFF apart (mean, the same CI); perf frame interval ON - OFF; packed share.
Exit code: 0 GO / PASS, 1 KILL, 2 NOT RESOLVED / INVALID, 3 no input.

AMENDMENT 2026-12-14 (test audit Claude A10; labelled; blocks, floor and limits unchanged). Proof the reader did not ask for:
  clean       also no outside cause in the block (readout_block2.dirty: user active, other processes, governor, DCS not in front).
  start       "rig autostart: flying" in dcs.log, no rig error in run.json, exit clean / report (readout_verify2933.unproven);
              without all three GO and PASS read NOT RESOLVED.
  arm         the newest q41gain_* folder by its start stamp. No A/A was registered for this item and none is claimed.
"""
import argparse
import glob
import json
import math
import os
import re
import statistics
import sys
from datetime import datetime

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb       # noqa: E402
import readout_block2 as rb2      # noqa: E402
import readout_verify2933 as v33  # noqa: E402

MIN_LINES = 3
MIN_PAIRS = 6
FLOOR = -0.05
NOHARM = 0.05
PATTERN = ('off', 'on', 'on', 'off')
# one-sided 95 % t quantiles by degrees of freedom
T95 = {1: 6.314, 2: 2.920, 3: 2.353, 4: 2.132, 5: 2.015, 6: 1.943, 7: 1.895, 8: 1.860, 9: 1.833, 10: 1.812}

WIN_RX = re.compile(r'^(\d\d:\d\d:\d\d\.\d+) vb spread: [\d.]+ s (?P<partial>\([^)]*\) )?block=(?P<b>\d+) .*?timing=(?P<t>\d) '
                    r'.*?gpu frames=(?P<gf>\d+) .*?gbuffer_ms=(?P<gb>[\d.]+)')
PACK_RX = re.compile(r'\| pack K=\d+ packed=\d+ \((?P<v>[\d.]+)/f')
FLAT_RX = re.compile(r'flat_ms=(?P<fl>[\d.]+) ')
FLATPK_RX = re.compile(r'flat_billboard_ms=[\d.]+ \([\d.]+ draws/f\) packed=\d+ \((?P<v>[\d.]+)/f\)')
PERF_RX = re.compile(r'^(\d\d:\d\d:\d\d\.\d+) perf: fps=[\d.]+ ft p50/p95=(?P<p50>[\d.]+)/')
MARK_RX = re.compile(r'^block (\d+) (on|off)$')
STAMP_RX = re.compile(r'_(\d{4}-\d{4})_(?:on|off)$')


def ci(xs):
    n = len(xs)
    m = statistics.fmean(xs)
    if n < 2:
        return m, float('nan'), float('nan')
    se = statistics.stdev(xs) / math.sqrt(n)
    t = T95.get(n - 1, 1.645)
    return m, m - t * se, m + t * se


def secs(hms):
    h, mi, s = hms.split(':')
    return int(h) * 3600 + int(mi) * 60 + float(s)


def marks(arm):
    out = []
    p = os.path.join(arm, 'marks.tsv')
    if not os.path.exists(p):
        return out
    for line in open(p, encoding='utf-8', errors='replace').read().splitlines()[1:]:
        f = line.split('\t')
        if len(f) < 3:
            continue
        m = MARK_RX.match(f[2].strip())
        try:
            t = datetime.fromisoformat(f[0][:26]).strftime('%H:%M:%S.%f')
        except ValueError:
            continue
        out.append((secs(t), f[2].strip(), m))
    return out


def read_arm(arm):
    log = os.path.join(arm, 'DcsQvCull.log')
    if not os.path.exists(log):
        log = os.path.join(arm, 'live-logs', 'DcsQvCull.log')
    if not os.path.exists(log):
        return None
    blocks, perf = {}, []
    for line in open(log, encoding='utf-8', errors='replace'):
        w = WIN_RX.search(line)
        if w:
            if w.group('partial') or w.group('t') != '1' or int(w.group('gf')) <= 0:
                continue
            fl = FLAT_RX.search(line)
            pk = PACK_RX.search(line)
            fpk = FLATPK_RX.search(line)
            blocks.setdefault(int(w.group('b')), []).append(dict(
                gf=int(w.group('gf')), gb=float(w.group('gb')), fl=float(fl.group('fl')) if fl else float('nan'),
                pk=float(pk.group('v')) if pk else 0.0, fpk=float(fpk.group('v')) if fpk else 0.0))
            continue
        p = PERF_RX.search(line)
        if p:
            perf.append((secs(p.group(1)), float(p.group('p50'))))
    return blocks, perf, marks(arm)


def dirty_blocks(arm):
    """{block: outside cause} of the marked blocks (AMENDMENT 2026-12-14)."""
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    mk = rb.marks(arm)
    out = {}
    for i, (t, lab) in enumerate(mk):
        m = MARK_RX.match(lab)
        if m and i + 1 < len(mk):
            why = rb2.dirty(tl, t, mk[i + 1][0], arm, t)
            if why:
                out[int(m.group(1))] = '; '.join(why)
    return out


def judge(arm, run=None, dcs_logs=None):
    out = statistic(arm)
    if out['verdict'] in ('GO', 'PASS'):
        why = v33.unproven(arm, run or os.path.dirname(os.path.dirname(os.path.normpath(arm))), dcs_logs)
        if why:
            out['why'] = 'start not proven: %s; the statistics alone said %s (%s)' % (why, out['verdict'], out['why'])
            out['verdict'] = 'NOT RESOLVED'
    return out


def statistic(arm):
    r = read_arm(arm)
    if r is None:
        return dict(verdict='NO DATA', why='no DcsQvCull.log in %s' % arm)
    blocks, perf, mk = r
    bm = [(t, int(m.group(1)), m.group(2)) for t, _, m in mk if m]
    per = {}
    soiled = dirty_blocks(arm)
    for i, (t, k, w) in enumerate(bm):
        end = bm[i + 1][0] if i + 1 < len(bm) else next((x for x, lab, _ in mk if lab == 'end' and x > t), t + 20)
        ls = [x for x in blocks.get(k, []) if not math.isnan(x['fl'])]
        n = sum(x['gf'] for x in ls)
        b = dict(k=k, want=w, lines=len(ls))
        if ls and n:
            b['gb'] = sum(x['gb'] * x['gf'] for x in ls) / n
            b['fl'] = sum(x['fl'] * x['gf'] for x in ls) / n
            b['pk'] = statistics.fmean(x['pk'] for x in ls)
            b['fpk'] = statistics.fmean(x['fpk'] for x in ls)
        ft = [v for s, v in perf if t + 4 <= s <= end]
        b['ft'] = statistics.fmean(ft) if ft else float('nan')
        why = []
        if len(ls) < MIN_LINES:
            why.append('%d timed window lines < %d' % (len(ls), MIN_LINES))
        elif w == 'on' and not (b['pk'] > 0 and b['fpk'] > 0):
            why.append('ON block not packed (G-buffer %.1f/f, flat %.1f/f)' % (b['pk'], b['fpk']))
        elif w == 'off' and (b['pk'] > 0 or b['fpk'] > 0):
            why.append('OFF block packed (G-buffer %.1f/f, flat %.1f/f)' % (b['pk'], b['fpk']))
        if k in soiled:
            why.append(soiled[k])
        b['clean'] = not why
        b['why'] = '; '.join(why)
        per[k] = b
    pairs = []
    for a in range(1, 17, 2):
        x, y = per.get(a), per.get(a + 1)
        if not x or not y:
            continue
        on, off = (x, y) if x['want'] == 'on' else (y, x)
        if on['want'] != 'on' or off['want'] != 'off':
            continue
        p = dict(blocks=(a, a + 1), clean=x['clean'] and y['clean'])
        if p['clean']:
            p['d'] = (on['gb'] + on['fl']) - (off['gb'] + off['fl'])
            p['dgb'] = on['gb'] - off['gb']
            p['dfl'] = on['fl'] - off['fl']
            p['dft'] = on['ft'] - off['ft']
        pairs.append(p)
    clean = [p for p in pairs if p['clean']]
    out = dict(blocks=[per[k] for k in sorted(per)], pairs=pairs, clean_pairs=len(clean))
    if len(clean) < MIN_PAIRS:
        out['verdict'] = 'INVALID'
        out['why'] = '%d clean pairs < %d' % (len(clean), MIN_PAIRS)
        return out
    m, lo, hi = ci([p['d'] for p in clean])
    out.update(mean=m, lower=lo, upper=hi)
    for key in ('dgb', 'dfl', 'dft'):
        xs = [p[key] for p in clean if not math.isnan(p[key])]
        out['report_' + key] = ci(xs) if len(xs) >= 2 else None
    if hi < 0 and m <= FLOOR:
        out['verdict'], out['why'] = 'GO', 'upper %.3f < 0 and mean %.3f <= %.2f ms/frame' % (hi, m, FLOOR)
    elif lo > 0:
        out['verdict'], out['why'] = 'KILL', 'lower %.3f > 0 ms/frame' % lo
    elif hi < NOHARM:
        out['verdict'], out['why'] = 'PASS', 'upper %.3f < +%.2f ms/frame (no harm)' % (hi, NOHARM)
    else:
        out['verdict'], out['why'] = 'NOT RESOLVED', 'mean %.3f [%.3f, %.3f] ms/frame' % (m, lo, hi)
    return out


def render(out, where):
    r = ['# Read-out Q41 K16 gain on the shipped caches', '', where, '', '**Verdict: %s** (%s)' % (out['verdict'], out.get('why', '')), '']
    if 'mean' in out:
        r.append('- G-buffer + flat GPU ms/frame ON - OFF: mean %.3f, one-sided 95 %% [%.3f, %.3f], %d clean pairs'
                 % (out['mean'], out['lower'], out['upper'], out['clean_pairs']))
        for key, lab in (('dgb', 'G-buffer'), ('dfl', 'flat'), ('dft', 'frame interval p50 (perf)')):
            v = out.get('report_' + key)
            if v:
                r.append('- REPORT %s ON - OFF: mean %.3f [%.3f, %.3f] ms' % (lab, v[0], v[1], v[2]))
    for b in out.get('blocks', []):
        r.append('- block %d %s: lines %d, gbuffer %s, flat %s, packed/f G-buffer %s flat %s, ft %s%s' % (
            b['k'], b['want'], b['lines'], '%.4f' % b['gb'] if 'gb' in b else '-', '%.4f' % b['fl'] if 'fl' in b else '-',
            '%.1f' % b['pk'] if 'pk' in b else '-', '%.1f' % b['fpk'] if 'fpk' in b else '-',
            '%.2f' % b['ft'] if not math.isnan(b['ft']) else '-', '' if b['clean'] else '; NOT CLEAN: ' + b['why']))
    return '\n'.join(r) + '\n'


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument('--run')
    ap.add_argument('--arm')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(argv)
    if a.arm:
        arm, dest = a.arm, a.arm
    elif a.run:
        arms = [x for x in glob.glob(os.path.join(a.run, 'rig', 'q41gain_*')) if os.path.isdir(x) and STAMP_RX.search(x)]
        arms.sort(key=lambda x: STAMP_RX.search(x).group(1))
        if not arms:
            print('no rig\\*q41gain* arm in', a.run)
            return 3
        arm, dest = arms[-1], a.run
    else:
        ap.error('--run or --arm')
    out = judge(arm, a.run, a.dcs_logs)
    md = render(out, 'arm: ' + arm)
    with open(os.path.join(dest, 'readout-q41gain.md'), 'w', encoding='utf-8') as fh:
        fh.write(md)
    with open(os.path.join(dest, 'readout-q41gain.json'), 'w', encoding='utf-8') as fh:
        json.dump(out, fh, indent=1, default=str)
    print(md)
    print('VERDICT q41gain: %s' % out['verdict'])
    return {'GO': 0, 'PASS': 0, 'KILL': 1, 'NO DATA': 3}.get(out['verdict'], 2)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
