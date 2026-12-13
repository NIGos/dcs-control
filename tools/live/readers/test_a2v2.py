"""Offline test of the a2 v2 scene (gen-a2v2.ps1 -> block3\\a2scout_v2.json / a2slots_v2.json) and fly-r10-a2b.ps1 -ListOnly.
No flight, no DCS; writes only temp files (and re-runs gen-a2v2.ps1, which rewrites the two v2 files identically).
  py -3 -I test_a2v2.py"""
import datetime as dt, hashlib, json, os, re, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402

B3 = os.path.join(HERE, 'block3')
LOW = r'E:\Storage\Code Projects\DCSControl\artifacts\gpu-review\live\missions\census_germany_low.miz'
SWEEP = 'mode=targets;targets=0,-30|0,25;move_ms=500;dwell_ms=4000;loop=1'
FIXED = 'mode=fixed;x=0;y=0'
SWITCH_AT = 85      # FLY + s: census_germany_low switches DCS to an external view by itself
fails = passes = 0


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n  ' + str(detail)[-1500:] if detail else ''))


def load(name):
    with open(os.path.join(B3, name), encoding='utf-8-sig') as fh:
        return json.load(fh)


def sha(p):
    with open(p, 'rb') as fh:
        return hashlib.sha256(fh.read()).hexdigest()


def pwsh(args):
    return subprocess.run(['pwsh', '-NoProfile', '-File'] + args, capture_output=True, text=True, encoding='utf-8', errors='replace',
                          stdin=subprocess.DEVNULL)


def timeline(sch):
    """[(FLY + s, step)] in schedule order: the rig runs the steps one after another from FLY + 15 s; waits advance time."""
    t, out = 15.0, []
    for s in sorted(sch, key=lambda x: float(x['at'])):
        out.append((t, s))
        if s['do'] == 'wait':
            t += float(s['seconds'])
    return out


def rig_marks(sch, fly=dt.datetime(2026, 12, 10, 12, 0, 0)):
    """The marks.tsv the rig would write: schedule marks as labelled, orbit steps as 'orbit seq N <label>'."""
    out, n = [], 0
    for t, s in timeline(sch):
        if s['do'] == 'mark':
            out.append((fly + dt.timedelta(seconds=t), s['label']))
        elif s['do'] == 'orbit':
            n += 1; out.append((fly + dt.timedelta(seconds=t), f'orbit seq {n} {s["label"]}'))
    return out


def same_except(v1, v2, skip):
    return {k for k in set(v1) | set(v2) if k not in skip and v1.get(k) != v2.get(k)}


def check_arm(item, arm, nwin, sec, word):
    sch = arm['schedule']
    tl = timeline(sch)
    pre = f'{item}/{arm["name"]}'
    check(not [s for s in sch if s['do'] == 'watchdog'], f'{pre}: no watchdog step (the pre-flight adds it)')
    waits = sum(float(s['seconds']) for s in sch if s['do'] == 'wait')
    check(arm['seconds'] == int(15 + waits + 5) and arm['estSeconds'] == int(20 + waits), f'{pre}: seconds / estSeconds from the waits', (arm['seconds'], arm['estSeconds'], waits))
    ats = [float(s['at']) for s in sch]
    check(ats == sorted(ats) and len(set(ats)) == len(ats), f'{pre}: "at" strictly increasing')
    wins = [(t, s) for t, s in tl if s['do'] == 'mark' and re.match(rf'^win \d+ a2 {word}$', s['label'])]
    check([s['label'] for _, s in wins] == [f'win {k} a2 {word}' for k in range(1, nwin + 1)], f'{pre}: {nwin} window marks "win k a2 {word}"', [s['label'] for _, s in wins])
    idx = {id(s): i for i, (_, s) in enumerate(tl)}
    ok_f1 = all(idx[id(s)] > 0 and tl[idx[id(s)] - 1][1]['do'] == 'orbit' and tl[idx[id(s)] - 1][1]['cmd']['view'] == 'cockpit' for _, s in wins)
    check(ok_f1, f'{pre}: F1 (orbit cockpit) right before every window mark')
    ok_len = all(tl[idx[id(s)] + 1][1]['do'] == 'wait' and float(tl[idx[id(s)] + 1][1]['seconds']) == sec for _, s in wins)
    check(ok_len, f'{pre}: every window {sec} s')
    first = wins[0][0]
    f1_after = [t for t, s in tl if s['do'] == 'orbit' and s['cmd']['view'] == 'cockpit' and SWITCH_AT < t < first]
    check(len(f1_after) >= 2 and min(f1_after) >= SWITCH_AT + 3, f'{pre}: F1 re-asserted twice after the mission\'s FLY+{SWITCH_AT} s view switch, before window 1', (f1_after, first))
    heads = [(t, s['program']) for t, s in tl if s['do'] == 'simhead']
    check(len(heads) == 2 and heads[0][1] == SWEEP and heads[0][0] < first and heads[1][1] == FIXED, f'{pre}: head sweep (lowlight3 program) on before window 1, fixed after', heads)
    check(first - 10 <= heads[0][0] <= first and heads[0][0] >= max(f1_after), f'{pre}: the sweep starts after the pre-roll F1s, <= 10 s before window 1 (lowlight3\'s measured span starts with the sweep)', (heads[0][0], first))
    last_end = wins[-1][0] + sec
    check(heads[1][0] >= last_end, f'{pre}: the head is fixed only after the last window', (heads[1][0], last_end))
    # windows as readout_block3 cuts them (end = next mark of any kind, SETTLE dropped): each ~sec s, no head-fixed time inside
    mk = rig_marks(sch)
    bw = rb.block_windows(mk, rf'^win \d+ a2 (?P<w>{word})$', 6.0)
    lens = [(e - s).total_seconds() for _, _, s, e, _ in bw]
    check(len(bw) == nwin and all(sec - 6.5 <= x <= sec - 6.0 + 0.01 for x in lens), f'{pre}: the reader cuts {nwin} windows of {sec} - 6 s', lens)
    fixed_at = dt.datetime(2026, 12, 10, 12, 0, 0) + dt.timedelta(seconds=heads[1][0])
    check(all(e <= fixed_at for _, _, _, e, _ in bw), f'{pre}: no window reaches past the head fix')
    check(not any(re.match(r'^win \d+ a2 ', l) for _, l in mk if l.startswith('orbit seq')), f'{pre}: no orbit mark looks like a window mark')
    return tl, wins


def main():
    # 0) the generator is deterministic: a rerun writes the same bytes
    before = {n: sha(os.path.join(B3, n)) for n in ('a2scout_v2.json', 'a2slots_v2.json', 'a2scout.json', 'a2slots.json')}
    r = pwsh([os.path.join(HERE, 'gen-a2v2.ps1')])
    after = {n: sha(os.path.join(B3, n)) for n in before}
    check(r.returncode == 0, 'gen-a2v2.ps1 exit 0', r.stdout + r.stderr)
    check(before == after, 'gen-a2v2.ps1 rerun: v2 files identical, v1 files untouched', (before, after))

    v1s, v2s, v1l, v2l = load('a2scout.json'), load('a2scout_v2.json'), load('a2slots.json'), load('a2slots_v2.json')
    skip = {'arms', 'seconds', 'measures', 'sideEffects'}
    check(not same_except(v1s, v2s, skip), 'a2scout v2: every top-level key but arms / seconds / measures / sideEffects as v1', same_except(v1s, v2s, skip))
    check(not same_except(v1l, v2l, skip), 'a2slots v2: every top-level key but arms / seconds / measures / sideEffects as v1', same_except(v1l, v2l, skip))
    askip = {'schedule', 'seconds', 'estSeconds'}
    for v1, v2 in ((v1s, v2s), (v1l, v2l)):
        d = [(a['name'], same_except(a, b, askip)) for a, b in zip(v1['arms'], v2['arms']) if same_except(a, b, askip)]
        check(len(v1['arms']) == len(v2['arms']) and not d, f'{v2["name"]} v2: arms (names, ofxr keys, mission) as v1', d)

    # 1) the pre-flight key rows of run-block1.ps1 (block 3 a2k) and the test flags
    def a2k(s, fc_want, order):
        fc = ','.join(f'{a["ofxr"]["free_cadence"]}{a["ofxr"]["free_cadence_slots"]}' for a in s['arms'])
        ms = {s['mission']} | {a['mission'] for a in s['arms']}
        po = s['profileOverrides']
        return (fc == fc_want and s['ofxr']['frame_contract'] == '1' and s['ofxr']['adaptive_cadence'] == '1' and s['engineIniPre']['Contract']['Enable'] == '1'
                and int(po['frameGenFactor']) == 0 and po['frameGenAdaptiveCadence'] is True and ','.join(s['flyOrder']) == order and ms == {LOW}
                and po['freeVram'] is False and po['lowerMonitor'] is False and s.get('keepDcsFront') is True)
    check(a2k(v2s, '00', 'a2_scout'), 'a2scout v2: pre-flight keys (C keys, contract, Auto factor, adaptive cadence, low flight, test flags)')
    check(a2k(v2l, '00,11,11,00', 'a2_c1,a2_b1,a2_b2,a2_c2'), 'a2slots v2: pre-flight keys (C B B C, contract, low flight, test flags)')
    check(v2s['fgMode'] == 'foveated' and v2l['fgMode'] == 'foveated' and v2s['profileOverrides']['neuralRendering'] is True, 'FG foveated, DLSS 5 on: the pilot regime as v1')

    # 2) schedules
    check_arm('a2scout', v2s['arms'][0], 3, 60, 'scout')
    for a in v2l['arms']:
        w = a['name'][3]
        tl, wins = check_arm('a2slots', a, 6, 50, w)
        rest = [s for t, s in tl if t >= wins[-1][0] + 50]
        lab = [(s['do'], s.get('label') or s.get('program') or s.get('tag') or s.get('seconds')) for s in rest]
        want = [('mark', 'hold'), ('simhead', FIXED), ('wait', 5)]
        for k in range(1, 4):
            want += [('mark', f'img {k}'), ('capture', f'a2_{w}_{k}'), ('wait', 10)]
        want += [('mark', 'end')]
        check(lab == want, f'a2slots/{a["name"]}: hold, head fixed 5 s, 3 captures a2_{w}_k on the held pose, end', lab)
        caps = [s for s in a['schedule'] if s['do'] == 'capture']
        check(all(c['frames'] == 8 and c['budget_mb'] == 800 for c in caps), f'a2slots/{a["name"]}: captures of 8 submissions (as v1)')
    t_end = max(a['seconds'] for a in v2l['arms'])
    check(v2l['seconds'] == t_end and v2s['seconds'] == v2s['arms'][0]['seconds'], 'scenario seconds = the longest arm')

    # 3) add-watchdog.ps1 on temp copies: one watchdog right after the 3rd (scout) / 4th (slots) window mark of every arm
    with tempfile.TemporaryDirectory() as td:
        for name, item, n in (('a2scout_v2.json', 'a2scout', 3), ('a2slots_v2.json', 'a2slots', 4)):
            p = os.path.join(td, item + '.json'); shutil.copy(os.path.join(B3, name), p)
            r = pwsh([os.path.join(HERE, 'add-watchdog.ps1'), '-Scenario', p, '-Item', item, '-Block', 'block3', '-Live', HERE])
            check(r.returncode == 0, f'add-watchdog {item}: exit 0', r.stdout + r.stderr)
            s = json.load(open(p, encoding='utf-8-sig'))
            ok = True
            for a in s['arms']:
                sch = sorted(a['schedule'], key=lambda x: float(x['at']))
                i = [k for k, x in enumerate(sch) if x['do'] == 'watchdog']
                ok = ok and len(i) == 1 and sch[i[0] - 1]['do'] == 'mark' and sch[i[0] - 1]['label'] == f'win {n} a2 {a["name"][3] if item == "a2slots" else "scout"}'
            check(ok, f'add-watchdog {item}: one watchdog after "win {n}" in every arm (inside its settle, not between F1 and the mark)')

    # 4) fly-r10-a2b.ps1 -ListOnly: logs the run-block3 command, swaps and changes nothing
    with tempfile.TemporaryDirectory() as td:
        log = os.path.join(td, 'a2b.log')
        h0 = {n: sha(os.path.join(B3, n)) for n in os.listdir(B3)}
        r = pwsh([os.path.join(HERE, 'fly-r10-a2b.ps1'), '-ListOnly', '-Log', log])
        h1 = {n: sha(os.path.join(B3, n)) for n in os.listdir(B3)}
        txt = open(log, encoding='utf-8-sig').read() if os.path.exists(log) else ''
        check(r.returncode == 0, 'fly-r10-a2b -ListOnly: exit 0', r.stdout + r.stderr + txt)
        check(h0 == h1 and not os.path.exists(os.path.join(HERE, 'block3.bak-a2v2', 'never')), 'fly-r10-a2b -ListOnly: block3 unchanged')
        check('run-block3.ps1 -Trial ' in txt and "trial-r10" in txt and '-Only a2scout,a2slots' in txt and 'r10-integ' in txt and 'listed only' in txt and 'A2B DONE' in txt,
              'fly-r10-a2b -ListOnly: logs run-block3 -Trial trial-r10 -Repo r10-integ -Only a2scout,a2slots', txt)

    # 5) fly-r10-a2c.ps1 -ListOnly (a2c, 2026-12-10): the gate re-read into a new folder, a2slots alone with -ScoutRun, nothing changed
    with tempfile.TemporaryDirectory() as td:
        log = os.path.join(td, 'a2c.log')
        h0 = {n: sha(os.path.join(B3, n)) for n in os.listdir(B3)}
        a2c0 = {d for d in os.listdir(os.path.join(HERE, '..', '..', 'motion-study', 'fg-diag', 'runs', '20261210-1003')) if d.startswith('a2c-')}   # 2026-12-13: the real 12-10 a2c run left its own folder there
        r = pwsh([os.path.join(HERE, 'fly-r10-a2c.ps1'), '-ListOnly', '-Log', log])
        h1 = {n: sha(os.path.join(B3, n)) for n in os.listdir(B3)}
        txt = open(log, encoding='utf-8-sig').read() if os.path.exists(log) else ''
        check(r.returncode == 0, 'fly-r10-a2c -ListOnly: exit 0', r.stdout + r.stderr + txt)
        check(h0 == h1, 'fly-r10-a2c -ListOnly: block3 unchanged')
        check({d for d in os.listdir(os.path.join(HERE, '..', '..', 'motion-study', 'fg-diag', 'runs', '20261210-1003')) if d.startswith('a2c-')} == a2c0,
              'fly-r10-a2c -ListOnly: no gate folder written into the scout round')
        check('readout_block3.py --run ' in txt and '20261210-1003' in txt and '\\a2c-' in txt and 'A2C gate listed only' in txt,
              'fly-r10-a2c -ListOnly: logs the gate re-read of 1003 into a new a2c-<stamp> folder', txt)
        check('run-block3.ps1 -Trial ' in txt and 'trial-r10' in txt and '-Only a2slots -ScoutRun ' in txt and 'r10-integ' in txt
              and '-Only a2scout' not in txt and 'listed only' in txt and 'A2C DONE' in txt,
              'fly-r10-a2c -ListOnly: logs run-block3 -Trial trial-r10 -Repo r10-integ -Only a2slots -ScoutRun <1003> (no scout flown)', txt)
        fl = open(os.path.join(HERE, 'fly-r10-a2c.ps1'), encoding='utf-8').read()
        check("'a2slots_v2.json'" in fl and 'a2scout.json is not touched' in fl and "match '\\*\\*GO\\b'" in fl and 'amended a2c' in fl
              and 'quiet.lock' in fl and 'Get-Process -Name DCS' in fl,
              'fly-r10-a2c: swaps a2slots only, gates on a **GO row of the amended (a2c) reader, refuses while DCS runs or the lock exists')
    print(f'\n{passes} passed, {fails} failed')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
