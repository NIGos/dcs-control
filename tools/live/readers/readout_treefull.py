r"""readout_treefull.py (2026-12-17, written before this flight): queue Q66, the combined flight of the distant trees' compute cull before a release.

  py -3 -I readout_treefull.py --run <round>                                   writes <round>\readout-treefull.md / .json
  py -3 -I readout_treefull.py --early --arm <run>\early --item treefull       the rig's watchdog behind 'prove f1' of both starts, and behind
                                                                               'ident f2' of the first start and 'ident f1' of the second

PRE-REGISTERED (fly-r12-treefull.ps1, two starts; frame generation Auto, DLSS 5 on, a simulated head):
  start low   census_germany_low.miz (Germany, May). TreeCull=2 from the start, as an app switch would write it, but with
              TreesByLimit=0 as in every flight of this lever (the rig's rule mix.ps1): the app writes 3, and the two together are not flown here.
    prove     'prove f1' 20 s in the cockpit, TreeCull=3, TreeCullCheck=1 (added 2026-12-17 after 20261217-1245, which flew to its end without one culled
              batch). The start ends there when no pixel shader and input layout was proven, in the second start only when the lever says why it cannot cull
              (the packing's vertex shader is not one it knows, or a pair not proven).
    proof     before the first culled batch the log says of a pixel shader and input layout that its batches are equal ("culled from now on"); no pair ends unproven.
    gate      'gate f1' 60 s: nothing is culled while the gate is shut, it opens ("tree cull gate: open"), then batches are culled. If the GPU does not limit it
              stays shut, which is right too: NOT RESOLVED. 'gate f2' at the end: report.
    turn      'turn f1' 40 s in the cockpit, the head going 40 degrees left and right: at least 40 comparisons, none differing, control clean, and the simulated
              head at least 20 degrees to both sides in rigtap.log during that time.
    guard     readout_treelow.py as it stands, with its camera rule: F2 is pressed after the mission's jump at 80.8 s.
  start map   fgday_afgh_f14bu_cold.miz (Afghanistan, August, other trees), TreeCull=3, TreeCullCheck=1:
    map       'ident f1' and 'ident f2' 40 s each: at least 40 comparisons in one of the two views, none differing in either, control clean, nothing refused there.
              No batch large enough, or only tree shaders the lever does not know: NOT RESOLVED, with the counts.
  verdict     STOP: a differing bit anywhere, or the guard's STOP. PASS: all five parts. NOT RESOLVED otherwise, naming the parts; a part that passed keeps its PASS.
Exit code: 0 PASS, 1 STOP, 2 NOT RESOLVED / INVALID, 3 no input.
"""
import argparse
import datetime as dt
import glob
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_treelow as low  # noqa: E402
from readout_treelow import rb, tc, v33  # noqa: E402

ITEM, MAP = 'treefull', 'fgday_afgh_f14bu_cold.miz'
MIN_CHECKS, YAW = 40, 20.0
PROVEN = 'culled from now on'
UNPROVEN_RX = re.compile(r'tree cull: (pixel shader and input layout \d+: (?:not proven|cannot be compared)|more than \d+ pairs)')


def phase(d, name):
    mk = d[0]
    for i, (t, lab) in enumerate(mk[:-1]):
        if lab == name:
            return t, mk[i + 1][0]
    return None


def first_minute(d, must):
    """(why, the last status) the start ends behind 'prove f1'; a differing bit is an answer (the starter's endOn). must: a batch large enough is known to be in this view (the first start)."""
    said = [l for _, l in d[5] if 'tree cull status: ' in l]
    last = said[-1].split('tree cull status: ', 1)[1].strip()[:200] if said else 'no status line'
    proven = any(PROVEN in l for _, l in d[5])
    bad = compared(d, 'prove f1')[2]
    if bad:
        return [tc.DIFFER + '; '.join(bad)], last
    if d[4]:
        return d[4][:2], last
    if not any(kind == 'window' for _, kind, _ in d[2]):
        return ['no lever line in the first minute (%s)' % last], last
    if last.startswith('OFF') or (last.startswith('NOT CULLING: ') and not proven):   # with a pair proven, another batch may still be packed
        return ['the trees are not culled: %s' % last], last
    no = [l[13:200] for _, l in d[5] if UNPROVEN_RX.search(l)]
    if not proven and (must or no):
        return ['no pair proven in the first minute (%s)' % '; '.join([last] + no)], last
    return [], last


def counts(d, name):
    """The lever's windows that lie inside the phase, added up. A switch of the key starts the counts anew."""
    p = phase(d, name)
    out = {}
    for t, kind, f in d[2]:
        if p and kind == 'window' and p[0] <= t - dt.timedelta(seconds=f['sec']) and t <= p[1]:
            for k, v in f.items():
                out[k] = out.get(k, 0) + v
    return out


def compared(d, name):
    """(comparisons, why not enough, why STOP) of a phase with TreeCullCheck=1."""
    f = counts(d, name)
    if not f:
        return 0, ['no lever line in %s' % name], []
    n = int(f['checks_l'] + f['checks_r'])
    bad = ['%d culled batches differ in %s' % (f['check_bad'], name)] if f['check_bad'] else []
    why = []
    if f['control_bad']:
        why.append('the control differs %d times in %s' % (f['control_bad'], name))
    if n < MIN_CHECKS or not (f['checks_l'] and f['checks_r'] and f['controls']):
        why.append('%s: %d comparisons (eyes %d / %d, control %d), %d wanted; batches culled in %d of %d frames, unknown shader %d'
                   % (name, n, f['checks_l'], f['checks_r'], f['controls'], MIN_CHECKS, f['cut_frames'], f['frames'], f['unknown_shader']))
    if f['gpu_refused']:
        why.append('%s: %d of %d batches refused' % (name, f['gpu_refused'], f['gpu_batches']))
    return n, why, bad


def yaws(arm, p):
    out = []
    path = next((x for x in (os.path.join(arm, 'tap', 'rigtap.log'), os.path.join(arm, 'live-logs', 'rigtap.log')) if os.path.exists(x)), None)
    for t, l in rb.timed(arm, rb.lines(path)) if path else []:
        m = re.search(r'SIMULATED HEAD ACTIVE: .*last yaw (-?[\d.]+) ', l)
        if m and p and p[0] <= t <= p[1]:
            out.append(float(m[1]))
    return out


def part(why, bad=(), **more):
    return dict(verdict='STOP' if bad else 'NOT RESOLVED' if why else 'PASS', why='; '.join(list(bad) + list(why)), **more)


def proof(d):
    said = [(t, l) for t, l in d[5] if PROVEN in l]
    # a window is written at its end: a batch was culled after its begin
    cut = [t for t, kind, f in d[2] if kind == 'window' and f['cut_frames']]
    why = []
    if not said:
        why.append('no pair of pixel shader and input layout was proven')
    elif cut and cut[0] < said[0][0]:
        why.append('batches culled before the first proof')
    elif not cut:
        why.append('nothing culled')
    why += [l[13:200] for _, l in d[5] if UNPROVEN_RX.search(l)]
    return part(why, proven=len(said))


def gate(d):
    p = phase(d, 'gate f1')
    if not p:
        return part(['not flown'])
    # this phase's gate only: mode 2 was also on in the lead-in, and 'prove f1' starts it anew
    on = [t for t, l in d[5] if 'tree cull: lever on (' in l and 'while the GPU limits' in l and p[0] - dt.timedelta(seconds=10) <= t <= p[1]]
    since = on[-1] if on else p[0]
    said = [(t, l) for t, l in d[5] if 'tree cull gate: ' in l and since <= t <= p[1]]
    opened = next((t for t, l in said if 'gate: open' in l), None)
    w = [(t, f) for t, kind, f in d[2] if kind == 'window' and f['mode'] == 2 and since < t <= p[1]]
    # the gate's line may follow the first culled frame by a moment; a window that ended a second before it is clear
    early = sum(f['cut_frames'] for t, f in w if not opened or t < opened - dt.timedelta(seconds=1))
    why = []
    if early:
        why.append('%d frames culled with the gate shut' % early)
    if not opened:
        why.append('the gate never opened')
    elif not any(f['cut_frames'] for t, f in w if t > opened):
        why.append('open, but nothing culled')
    return part(why, said=[l[13:140] for _, l in said], shut=sum(f['gate_closed'] for _, f in w), f2=counts(d, 'gate f2'))


def turn(arm, d):
    n, why, bad = compared(d, 'turn f1')
    y = yaws(arm, phase(d, 'turn f1'))
    if not y or min(y) > -YAW or max(y) < YAW:
        why.append('the head did not turn far enough: %s' % ('%.0f to %.0f degrees' % (min(y), max(y)) if y else 'no record'))
    return part(why, bad, comparisons=n, yaw=[min(y), max(y)] if y else None)


def other_map(arm, run, dcs_logs):
    d = tc.load(arm)
    if not d[5]:
        return part(['no DcsQvCull.log'])
    r = [compared(d, 'ident ' + v) for v in ('f1', 'f2')]
    bad = (compared(d, 'prove f1')[2] if phase(d, 'prove f1') else []) + r[0][2] + r[1][2] + d[4]
    why = [] if any(not x[1] for x in r) else r[0][1] + r[1][1]
    why += ['the control differs' for x in r if any('control differs' in y for y in x[1])]
    no = v33.unproven(arm, run, dcs_logs, MAP)
    return part(why + (['the start proves nothing: ' + no] if no else []), bad, comparisons=[x[0] for x in r], notes=r[0][1] + r[1][1])


def judge(arms, run=None, dcs_logs=None):
    out, a = {}, arms.get('low')
    if a:
        d = tc.load(a)
        out['proof'], out['gate'], out['turn'] = proof(d), gate(d), turn(a, d)
        first = compared(d, 'prove f1')[2] if phase(d, 'prove f1') else []
        if first:
            out['proof'] = part([out['proof']['why']] if out['proof']['why'] else [], first)
        g = low.judge(a, run, dcs_logs)
        out['guard'] = dict(g, verdict=g['verdict'], md=low.render(g, 'the guard'))
    if arms.get('map'):
        out['map'] = other_map(arms['map'], run, dcs_logs)
    names = ('proof', 'gate', 'turn', 'guard', 'map')
    open_ = ['%s: %s' % (n, '%s, %s' % (out[n]['verdict'], out[n]['why']) if n in out else 'not flown') for n in names if n not in out or out[n]['verdict'] != 'PASS']
    stop = [n for n in names if n in out and out[n]['verdict'] == 'STOP']
    return dict(verdict='STOP' if stop else 'NOT RESOLVED' if open_ else 'PASS', why='; '.join(open_) or 'all five parts', parts=out)


def render(o):
    r = ['# Read-out: the trees\' compute cull, the combined flight (Q66)', '', '**Verdict: %s** (%s)' % (o['verdict'], o['why']), '', '| Part | Verdict | Why, figures |', '|---|---|---|']
    for k, p in o['parts'].items():
        more = {x: y for x, y in p.items() if x in ('proven', 'said', 'shut', 'comparisons', 'yaw', 'notes') and y}
        r.append('| %s | %s | %s %s |' % (k, p['verdict'], p['why'], more or ''))
    g = o['parts'].get('guard')
    return '\n'.join(r) + '\n' + ('\n' + g['md'] if g else '')


def early_main(argv):
    a = low.early.args(argv)
    d = tc.load(a.arm)
    if phase(d, 'prove f1') and not phase(d, 'gate f1') and not phase(d, 'ident f1'):
        probs, info = low.early.common(a.arm, a.min_fps, need_marks=False)
        why, last = first_minute(d, '_map' not in a.arm_name and a.arm_name != 'map')
        return low.early.finish(why if why and why[0].startswith(tc.DIFFER) else probs + why, info + ['first minute: ' + last])
    if not phase(d, 'ident f1'):
        return low.early_main(argv)
    probs, info = low.early.common(a.arm, a.min_fps, need_marks=False)
    n, why, bad = compared(d, 'ident f1')
    if bad:
        return low.early.finish([tc.DIFFER + '; '.join(bad)], info)
    return low.early.finish(probs + d[4][:2], info + ['%d culled batches compared in the cockpit, none differs' % n] + why)   # too few trees here: the view outside is still to come


def main(argv):
    if '--early' in argv:
        return low.early.guarded(early_main, argv)
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(argv)
    arms = {}
    for n in ('low', 'map'):
        x = sorted((y for y in glob.glob(os.path.join(a.run, 'rig', '%s_%s_*' % (ITEM, n))) if os.path.isdir(y)), key=lambda y: re.findall(r'\d{4}-\d{4}', y)[-1:])
        if x:
            arms[n] = x[-1]
    if not arms:
        print('no rig\\%s_* arm in %s' % (ITEM, a.run))
        return 3
    o = judge(arms, a.run, a.dcs_logs)
    md = render(o)
    with open(os.path.join(a.run, 'readout-treefull.md'), 'w', encoding='utf-8') as fh:
        fh.write(md)
    with open(os.path.join(a.run, 'readout-treefull.json'), 'w', encoding='utf-8') as fh:
        json.dump(o, fh, indent=1, default=str)
    print(md)
    print('VERDICT treefull: ' + o['verdict'])
    return {'PASS': 0, 'STOP': 1}.get(o['verdict'], 2)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
