"""test_bgrule.py: background flights (run.json "background"): who may judge them, and readout_bgtrial.py's rows. Standard library, planted folders."""
import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_bgtrial as bt  # noqa: E402
import readout_verify2933 as v33  # noqa: E402

ran = bad = 0


def check(name, ok, d=''):
    global ran, bad
    ran += 1
    if not ok:
        bad += 1
        print('FAIL', name, str(d)[:600])


def put(p, t):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'w', encoding='utf-8') as f:
        f.write(t if isinstance(t, str) else json.dumps(t))


def run(reader, *a):
    r = subprocess.run([sys.executable, '-I', os.path.join(HERE, reader + '.py'), *a], capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


BG = {'desktop': bt.DESKTOP, 'need': {}, 'mute': {'found': 2, 'done': True, 'bad': 0, 'said': '2 output(s) muted for the flight, put back as found'}}
D = '2026-12-17T10:%02d:%02d.0000000'
with tempfile.TemporaryDirectory() as T:
    rnd = os.path.join(T, '20261217-1000')
    arm = os.path.join(rnd, 'rig', 'bgtrial_bg_1217-1000_off')
    RJ = {'run': 'bgtrial_bg_1217-1000_off', 'background': BG, 'started': D % (1, 0), 'menuUp': 1, 'menuLoadSent': 1, 'menuState': 'ready', 'frontRestores': 0, 'awake': {'ok': True}}
    put(os.path.join(arm, 'run.json'), RJ)
    # every reader that measures something: refused, before it reads anything
    for f in sorted(os.listdir(HERE)):
        r = f[:-3]
        if f.startswith('readout_') and f.endswith('.py') and r not in bt.rb.bgrule.ALLOWED | {'readout_busywait', 'readout_starthold'}:   # those two meet the rule only once they read an arm (r12/research-res4)
            c, o = run(r, '--run', rnd)
            check(f'{r}: refused', c == 2 and o.startswith('REFUSED: ' + r), (c, o))
    c, o = run('readout_pinblock2', '--early', '--arm', arm, '--item', 'pinblock2')
    check('early: the rig ends the start', c == 3 and 'REFUSED' in o, (c, o))
    c, o = run('readout_rcsmoke', '--run', rnd)
    check('the smoke reader reads it', c == 0 and 'REFUSED' not in o, (c, o))
    nb = os.path.join(T, '20261217-1100', 'rig', 'pinblock2_pb2_1217-1100_off')
    put(os.path.join(nb, 'run.json'), {'run': 'x'})
    check('a normal flight beside it is not refused', 'REFUSED' not in run('readout_pinblock2', '--run', os.path.dirname(os.path.dirname(nb)))[1])
    # the verdict says it
    check('verdict: background', v33.outcome(arm, 'SMOKE PASS') == 'SMOKE PASS (background)')
    put(os.path.join(arm, 'run.json'), dict(RJ, error='background: stopped by the pilot'))
    check('stopped: no verdict on the package', v33.outcome(arm, 'SMOKE FAIL') == 'INVALID (background: stopped by the pilot)')
    put(os.path.join(arm, 'run.json'), RJ)
    # the trial's rows
    F = os.path.join(rnd, 'background-front.tsv')
    h = 'time\tfront\n' + D % (0, 5) + '\tpilot\n'
    put(F, h + D % (5, 0) + '\tend\n')
    check('front: clean', bt.front_row(rnd, RJ)[0] == 'PASS', bt.front_row(rnd, RJ))
    put(F, h + D % (2, 0) + '\tours: PimaxClient\n' + D % (2, 1) + '\tpilot\n' + D % (5, 0) + '\tend\n')
    check('front: Pimax Play once', bt.front_row(rnd, RJ) == ('FAIL', '1 time(s): PimaxClient at 10:02:00'), bt.front_row(rnd, RJ))
    put(F, h)
    check('front: a record cut short', bt.front_row(rnd, RJ)[0] == 'FAIL')
    put(F, h.replace('10:00:05', '10:02:00') + D % (5, 0) + '\tend\n')
    check('front: a record that begins too late', bt.front_row(rnd, RJ)[0] == 'FAIL')
    check('sound: put back', bt.sound_row(BG)[0] == 'PASS')
    check('sound: not put back', bt.sound_row({'mute': dict(BG['mute'], bad=1)})[0] == 'FAIL' and bt.sound_row({'mute': dict(BG['mute'], done=False)})[0] == 'FAIL' and bt.sound_row({})[0] == 'FAIL')
    put(os.path.join(arm, 'marks.tsv'), 'time\tqpc\tlabel\n' + D % (2, 0) + '\t1\tleg 1\n' + D % (4, 0) + '\t2\tend\n')
    put(os.path.join(arm, 'live-logs', 'background-stop.txt'), D % (3, 0) + ' stopped by the pilot\n' + D % (3, 9) + ' DCS gone: True\n')
    check('the stop: its seconds', bt.stop_note(arm) == ['stopped by the pilot; DCS gone: True after 9.0 s'], bt.stop_note(arm))
    os.remove(os.path.join(arm, 'live-logs', 'background-stop.txt'))

    def perf(ts, fps=lambda s: 45.0):
        put(os.path.join(arm, 'DcsQvCull.log'), ''.join(f'10:{s // 60:02d}:{s % 60:02d}.000 perf: fps={fps(s)} ft\n' for s in ts))
        return bt.drawing_row(arm, RJ)
    steady = list(range(122, 150, 3)) + [185, 205] + list(range(208, 240, 2))
    check('drawing: the map visit is allowed', perf(steady)[0] == 'PASS', perf(steady))
    check('drawing: one line nearly all map', perf(steady, lambda s: 0.4 if s == 185 else 25.6)[0] == 'PASS')
    check('drawing: next to nothing drawn', perf(steady, lambda s: 2.0)[0] == 'FAIL')
    import early
    perf(steady, lambda s: 9.4)
    low = [x for x in early.common(arm)[0] if 'floor' in x]
    put(os.path.join(arm, 'run.json'), {k: v for k, v in RJ.items() if k != 'background'})
    check('early: the frame rate floor is for DCS in front only', not low and any('floor' in x for x in early.common(arm)[0]), (low, early.common(arm)))
    put(os.path.join(arm, 'run.json'), RJ)
    check('drawing: DCS stood still', perf([s for s in steady if s < 190])[0] == 'FAIL')
    with contextlib.redirect_stdout(io.StringIO()):
        bt.main(['--run', rnd, '--dcs-logs', T])
    j = json.load(open(os.path.join(rnd, 'readout-bgtrial.json')))
    check('the whole read-out: not passed without a dcs.log', j['verdict'] == 'FAIL (background)' and 'flying' in j['failing'], j)
print(f'{ran - bad} passed, {bad} failed')
sys.exit(1 if bad else 0)
