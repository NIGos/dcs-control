r"""readout_treelow.py (2026-12-17, written before any flight of this item): queue Q66, the guard of the distant trees' compute cull ([D3D] TreeCull=3) in the low
flight. The ramp gave its GO in 20261217-0334 (readout_treecull.py). This start can stop the lever, never carry it.

  py -3 -I readout_treelow.py --run <round>                     writes <round>\readout-treelow.md / .json
  py -3 -I readout_treelow.py --early --arm <run>\early --item treelow   the rig's watchdog, behind the identity phase

FIRST FLIGHT 20261217-0533 (rule: git 4a253a84): NOT RESOLVED. 334 culled batches compared in F1 and F2 with everything moving, none differs; GPU added +0.0024 ms
[-0.0456, +0.0505]. The scenery moves the trees' time by far more than the cull: 0.072 ms from group to group, so a cull that adds nothing would need about 50
groups to pass nine times in ten. Pairing two starts at the same place cannot be relied on: most low flights repeat the path to 0.1 degree of heading, but 0533 and a
few others turned faster (89 degrees at 180 s, not 58). The blocks cannot be shorter, the lever needs 3 s at each switch. But the shadow pass draws the same trees in
the same frames and the lever does not touch it (on the ramp, ON - OFF -0.002 +- 0.013 ms in F1 and +0.004 +- 0.008 in F2): in the OFF blocks of 0533 the trees' time = 0.133 + 2.61 x the shadow pass's trees, correlation 0.94. With that taken off the spread is 0.029.

SECOND FLIGHT 20261217-0901: its PASS DOES NOT COUNT. At model time 80.8 s DCS's F2 camera went to another object, 379 km away (so in 0533 too, but there F2 was
pressed again before the blocks), and 60 of 64 blocks measured that place, not the low flight. CHANGED 2026-12-17 before the next flight: F2 only after that time, and
a group during which the camera was over 1 km from the aircraft (the rig's orbit.tsv) is lost; without that record nothing is judged. No limit changed.

PRE-REGISTERED FOR THE SECOND FLIGHT, 2026-12-17, before it (0533 itself is not judged again by it); the limit of 0.03 ms is the old one:
  regime     census_germany_low.miz (F-16C, autopilot, about 450 m over the ground, 500 kt), frame generation Auto and DLSS 5 on; the keys of readout_treecull.py.
  identity   'ident f2' 20 s, TreeCullCheck=1: only to see that the lever works here (0533 has the count). Under 40 comparisons or not both eyes, the control differs:
             the watchdog ends the start (INVALID). A differing bit: STOP.
  blocks     'f2 block k on|off', k = 1..64, "off on on off" x 16, lengths and counted lines as in readout_treecull.py. The unit is the group of four: a steady
             change of the scene cancels inside it.
  GPU        of each block billboard_ms (timing bit 5) - 2.61 x flat_billboard_ms; 2.61 is fixed, from the OFF blocks of 0533. Added = mean of the two ON -
             mean of the two OFF. With a spread of 0.029 to 0.035 sixteen groups resolve 0.013 to 0.015 ms.
  verdict    one-sided 95 % t bounds over the groups, at least 14 of 16 clean:
             STOP          a differing bit; or the lower bound of the GPU time added over 0.03 ms.
             PASS          its upper bound at most +0.03 ms (the rule of 2026-12-15); identity as above; batches culled in half of the ON frames or more (else the
                           scene says nothing); no latch, no fault; the start proven; and the shadow pass's trees themselves the same ON and OFF within 0.02 ms
                           (mean over the groups), else the correction is not believed.
             NOT RESOLVED  anything else, with the reason.
  REPORT     the uncorrected figure, price, share of trees dropped, batches the shaders refused (a list that outgrew its room is drawn packed: no fault), gbuffer_ms.
Exit code: 0 PASS, 1 STOP, 2 NOT RESOLVED / INVALID, 3 no input.
"""
import argparse
import csv
import datetime as dt
import glob
import json
import os
import re
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_treecull as tc  # noqa: E402
from readout_treecull import early, rb, v33  # noqa: E402

ITEM, MISSION = 'treelow', 'census_germany_low.miz'
CAM_M = 1000.0
GROUPS, MIN_GROUPS, GUARD_MS, MIN_CHECKS, CULLED = 16, 14, 0.03, 40, 0.5
SHADOW, SHADOW_SAME = 2.61, 0.02
tc.T95.update({8: 1.860, 9: 1.833, 10: 1.812, 11: 1.796, 12: 1.782, 13: 1.771, 14: 1.761, 15: 1.753})


def camera(arm):
    """[(local time, metres from the aircraft)] of the rig's camera log; its clock is tied to the day by the 'clock real' lines of dcs.log (UTC)."""
    mk = [l.split('\t')[0] for l in rb.lines(os.path.join(arm, 'marks.tsv')) if l[:4].isdigit()]
    tie = None
    for l in rb.lines(os.path.join(arm, 'dcs.log')):
        m = re.match(r'(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+) .*rig ext: orbit: clock real ([\d.]+) ', l)
        if m:
            tie = dt.datetime.fromisoformat(m[1]) - dt.timedelta(seconds=float(m[2]))
    zone = re.search(r'([+-])(\d\d):(\d\d)$', mk[0]) if mk else None
    if not tie or not zone:
        return []
    tie += dt.timedelta(minutes=int(zone[1] + '1') * (60 * int(zone[2]) + int(zone[3])))
    out = []
    try:
        with open(os.path.join(arm, 'orbit.tsv'), encoding='utf-8', errors='replace', newline='') as fh:
            for x in csv.DictReader(fh, delimiter='\t'):
                try:
                    out.append((tie + dt.timedelta(seconds=float(x['real'])), float(x['camDist'])))
                except (TypeError, ValueError, KeyError):
                    pass
    except OSError:
        pass
    return out


def away(cam, s, e):
    """Why the camera's place between s and e does not count, or ''."""
    d = [m for t, m in cam if s <= t <= e]
    if len(d) < (e - s).total_seconds():   # it writes about 45 a second
        return 'the camera\'s place is not on record'
    return 'the camera was %.0f km from the aircraft' % (max(d) / 1000) if max(d) > CAM_M else ''


def checks(d):
    ident, n, short, kill = tc.identity(d), 0, [], []
    for v in ('f2',):
        f = ident.get(v)
        if not f:
            short.append('no lever line in ident %s' % v)
            continue
        c = f['checks_l'] + f['checks_r']
        n += int(c)
        if f['check_bad']:
            kill.append('%d culled batches differ in %s' % (f['check_bad'], v))
        if f['control_bad']:
            short.append('the control differs %d times in %s (DCS against DCS)' % (f['control_bad'], v))
        if not (f['checks_l'] and f['checks_r'] and f['controls']):
            short.append('%s: not both eyes and the control compared (%d, %d, %d)' % (v, f['checks_l'], f['checks_r'], f['controls']))
        if f.get('check_unable', 0) > tc.UNABLE_SHARE * (c + f['controls']):
            short.append('%s: the check could not compare %d times' % (v, f['check_unable']))
    if n < MIN_CHECKS:
        short.append('%d comparisons, %d wanted' % (n, MIN_CHECKS))
    return n, short, kill


def judge(arm, run=None, dcs_logs=None):
    d = tc.load(arm)
    if not d[5]:
        return dict(verdict='NO DATA', why='no DcsQvCull.log')
    n, open_, kill = checks(d)
    bl = tc.blocks(d, arm)
    cam, at = camera(arm), {lab: (t, d[0][i + 1][0]) for i, (t, lab) in enumerate(d[0][:-1])}
    groups, lost = [], []
    for g in range(GROUPS):
        b = [bl.get(('f2', 4 * g + i)) for i in range(1, 5)]
        if None in b or [x['want'] for x in b] != ['off', 'on', 'on', 'off']:
            lost.append('%d: not flown' % (g + 1))
            continue
        # frames without a batch large enough are part of this scene: judged over all ON frames below
        why = [w for x in b for w in x['why'] if not (x['want'] == 'on' and w.startswith('batches culled in'))] + ['no shadow pass time' for x in b if x['lines'] and 'flat' not in x]
        far = away(cam, at['f2 block %d off' % (4 * g + 1)][0], at['f2 block %d off' % (4 * g + 4)][1])
        why += [far] if far else []
        if why:
            lost.append('%d: %s' % (g + 1, '; '.join(why)))
            continue
        m = lambda k, i, j: (b[i][k] + b[j][k]) / 2
        raw, flat = m('trees', 1, 2) - m('trees', 0, 3), m('flat', 1, 2) - m('flat', 0, 3)
        groups.append(dict(added=raw - SHADOW * flat, raw=raw, flat=flat, gb=m('gb', 1, 2) - m('gb', 0, 3), off=m('trees', 0, 3), price=m('price', 1, 2)))
    mk, _, lv, _, _, _ = d
    blocks_from = next((t for t, lab in mk if lab == 'f2 block 1 off'), None)
    on = [f for t, kind, f in lv if kind == 'window' and blocks_from and t > blocks_from and f['trees'] > 0]
    out = dict(comparisons=n, identity=tc.identity(d), groups=groups, lost=lost, bad=d[4])
    fr = sum(f['frames'] for f in on)
    out['culled'] = sum(f['cut_frames'] for f in on) / fr if fr else 0.0
    if on:
        out['dropped'] = 100 * (1 - sum(f['kept'] for f in on) / sum(f['trees'] for f in on))
        out['refused'], out['batches'] = sum(f['gpu_refused'] for f in on), sum(f['gpu_batches'] for f in on)
    if d[4] and not kill:
        open_.append(d[4][0])
    if len(groups) >= 2:
        for k in ('added', 'raw', 'flat', 'gb', 'price'):
            out[k] = tc.ci([x[k] for x in groups])
        out['off'] = statistics.fmean(x['off'] for x in groups)
    if len(groups) < MIN_GROUPS:
        open_.append('%d clean groups of %d, %d wanted' % (len(groups), GROUPS, MIN_GROUPS))
    elif out['added'][1] > GUARD_MS:
        kill.append('the cull adds at least %.3f ms' % out['added'][1])
    elif out['added'][2] > GUARD_MS:
        open_.append('the cull may add up to %.3f ms, %.3f allowed' % (out['added'][2], GUARD_MS))
    if 'flat' in out and abs(out['flat'][0]) > SHADOW_SAME:
        open_.append('the shadow pass\'s trees differ by %+.3f ms between ON and OFF: the correction is not believed' % out['flat'][0])
    if out['culled'] < CULLED:
        open_.append('batches culled in %.0f %% of the ON frames: the scene says nothing' % (100 * out['culled']))
    e = str(rb.run_json(arm).get('error') or '')
    if kill:
        out['verdict'], out['why'] = 'STOP', '; '.join(kill)
    elif 'watchdog ABORT' in e:
        out['verdict'], out['why'] = 'INVALID', e[:300]
    elif open_:
        out['verdict'], out['why'] = 'NOT RESOLVED', '; '.join(open_)
    else:
        why = v33.unproven(arm, run or os.path.dirname(os.path.dirname(os.path.normpath(arm))), dcs_logs, MISSION)
        out['verdict'], out['why'] = ('NOT RESOLVED', 'the start proves nothing: ' + why) if why else ('PASS', 'the guard holds in the low flight')
    return out


def render(o, where):
    r = ['# Read-out: the trees\' compute cull in the low flight, the guard (Q66)', '', where, '', '**Verdict: %s** (%s)' % (o['verdict'], o['why']), '']
    if 'groups' not in o:
        return '\n'.join(r) + '\n'
    r.append('- identity, everything moving: %d culled batches compared; %s' % (o['comparisons'], '; '.join(
        '%s eyes %d / %d, differing %d, control %d, differing %d' % (v, f['checks_l'], f['checks_r'], f['check_bad'], f['controls'], f['control_bad']) for v, f in o['identity'].items()) or 'none'))
    if 'added' in o:
        r.append('- %d clean groups: GPU added %+.4f ms [%+.4f, %+.4f] on %.4f; at most %+.2f allowed' % (len(o['groups']), *o['added'], o['off'], GUARD_MS))
        r.append('  - REPORT uncorrected: %+.4f ms [%+.4f, %+.4f]; the shadow pass\'s trees %+.4f ms [%+.4f, %+.4f]' % (*o['raw'], *o['flat']))
        r.append('  - REPORT the G-buffer passes, added: %+.3f ms [%+.3f, %+.3f]; price %.4f ms [%.4f, %.4f]' % (*o['gb'], *o['price']))
    if 'dropped' in o:
        r.append('  - REPORT %.1f %% of the trees dropped; batches culled in %.0f %% of the ON frames; %d of %d batches refused by the shaders' % (o['dropped'], 100 * o['culled'], o['refused'], o['batches']))
    r += ['- lost group ' + x for x in o['lost']] + ['- ' + x for x in o['bad']]
    return '\n'.join(r) + '\n'


def early_main(argv):
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, need_marks=False)
    d = tc.load(a.arm)
    n, short, kill = checks(d)
    at = [(t, d[0][i + 1][0] if i + 1 < len(d[0]) else t + dt.timedelta(seconds=20)) for i, (t, lab) in enumerate(d[0]) if lab == 'ident f2']
    far = away(camera(a.arm), *at[0]) if at else 'no ident f2'
    short += [far] if far else []
    if kill:
        return early.finish([tc.DIFFER + '; '.join(kill)], info)   # an answer: the starter's endOn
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
    with open(os.path.join(dest, 'readout-treelow.md'), 'w', encoding='utf-8') as fh:
        fh.write(md)
    with open(os.path.join(dest, 'readout-treelow.json'), 'w', encoding='utf-8') as fh:
        json.dump(o, fh, indent=1, default=str)
    print(md)
    print('VERDICT treelow: ' + o['verdict'])
    return {'PASS': 0, 'STOP': 1, 'NO DATA': 3}.get(o['verdict'], 2)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
