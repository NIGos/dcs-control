"""Synthetic checks of readout_i34mon.py (2026-12-13, written with the reader, before any flight). py -3 -I test_readout_i34mon.py"""
import datetime as dt
import json
import os
import random
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_i34mon as r  # noqa: E402

FLY = dt.datetime(2026, 12, 14, 10, 0, 0)
SECS = 200
passed = failed = 0


def check(name, cond, extra=''):
    global passed, failed
    if cond:
        passed += 1; print('PASS', name)
    else:
        failed += 1; print('FAIL', name, extra)


def square(hi, lo, period, t):
    return hi if (t % period) < period / 2 else lo


def make_arm(root, name, fps_of, engine='on', gov_of=None, kill=False, gov_off_line=False, front=True, extra_lines=None, cap=100):
    d = os.path.join(root, name)
    os.makedirs(d, exist_ok=True)
    ls = []
    if gov_off_line:
        ls.append(f'{(FLY - dt.timedelta(seconds=30)):%H:%M:%S}.000 governor: off ([Governor] Enabled=0): stage 0 (as configured)')
    killed_at = None
    if kill:
        killed_at = FLY + dt.timedelta(seconds=20)
        ls.append(f'{killed_at:%H:%M:%S}.100 hotkey: engine optimizations OFF')
    for s in range(SECS + 1):
        t = FLY + dt.timedelta(seconds=s)
        eng = engine if not kill else ('off' if t > killed_at else 'on')
        g = gov_of(s) if gov_of else 0
        ls.append(f'{t:%H:%M:%S}.500 perf: fps={fps_of(s):.1f} ft p50/p95=10.0/10.5 ms render-thread busy=50% gpu util=40% (dcs 35%) '
                  f'verdict=none (0 s GPU, 0 CPU, 0 capped, 0 mixed of 1) engine={eng} governor={g} views=1 pairs=0')
    for s, text in (extra_lines or []):
        ls.append(f'{(FLY + dt.timedelta(seconds=s)):%H:%M:%S}.700 {text}')
    ls.sort(key=lambda l: l[:12])
    with open(os.path.join(d, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(ls) + '\n')
    run = {'arm': name, 'fly': FLY.isoformat(), 'closeAt': (FLY + dt.timedelta(seconds=SECS)).isoformat(), 'cap': cap}
    json.dump(run, open(os.path.join(d, 'run.json'), 'w'))
    if front is not None:
        with open(os.path.join(d, 'foreground.tsv'), 'w') as fh:
            fh.write('time\tfront\n')
            for s in range(0, SECS + 1, 2):
                fh.write(f'{(FLY + dt.timedelta(seconds=s)).isoformat()}\t{1 if front else 0}\n')
    return d


def run(root, cap=100):
    r.main(['--run', root, '--cap', str(cap)])
    return json.load(open(os.path.join(root, 'readout-i34mon.json')))


def case(builder):
    root = tempfile.mkdtemp(prefix='i34mon-')
    try:
        builder(root)
        return run(root)
    finally:
        shutil.rmtree(root, ignore_errors=True)


flat = lambda s: 100.0 + (0.3 if s % 2 else -0.3)
castle = lambda s: square(100.0, 65.0, 30.0, s)
gov_castle = lambda s: 1 if square(1, 0, 30.0, s) == 0 else 0

# 1. square wave with the governor, steady without it and without the engine -> governor-linked, governor lines co-timed
j = case(lambda d: (make_arm(d, 'eng', castle, gov_of=gov_castle, extra_lines=[(s, f'governor: step {s} trial: fps 100.0 before, 65.0 after') for s in range(15, SECS, 30)]),
                    make_arm(d, 'gov0', flat, gov_off_line=True), make_arm(d, 'off', flat, kill=True)))
check('castle wall with the governor only -> GOVERNOR-LINKED', j['verdict'] == 'OSCILLATION: ENGINE, GOVERNOR-LINKED', j['verdict'])
check('eng arm OSCILLATING, period ~30 s', j['arms']['eng']['status'] == 'OSCILLATING' and 25 <= (j['arms']['eng']['period_med'] or 0) <= 35, j['arms']['eng'])
check('governor lines co-timed with the switches', 'governor' in j['arms']['eng']['cotimed'] and 'perf governor=' in j['arms']['eng']['cotimed'], j['arms']['eng']['cotimed'])
check('gov0 / off STEADY', j['arms']['gov0']['status'] == 'STEADY' and j['arms']['off']['status'] == 'STEADY', j['arms'])

# 2. all flat at the cap -> NOT REPRODUCED
j = case(lambda d: (make_arm(d, 'eng', flat), make_arm(d, 'gov0', flat, gov_off_line=True), make_arm(d, 'off', flat, kill=True)))
check('all flat -> NOT REPRODUCED', j['verdict'] == 'NOT REPRODUCED', j['verdict'])

# 3. an outside cap at 90 under the set 100 -> NOT RESOLVED (cap)
j = case(lambda d: (make_arm(d, 'eng', lambda s: 90.0), make_arm(d, 'gov0', lambda s: 90.0, gov_off_line=True), make_arm(d, 'off', lambda s: 90.0, kill=True)))
check('off arm at 90 against cap 100 -> NOT RESOLVED (cap)', j['verdict'].startswith('NOT RESOLVED (cap'), j['verdict'])

# 4. both engine arms oscillate -> not the governor
j = case(lambda d: (make_arm(d, 'eng', castle), make_arm(d, 'gov0', castle, gov_off_line=True), make_arm(d, 'off', flat, kill=True)))
check('governor off oscillates too -> NOT THE GOVERNOR', j['verdict'] == 'OSCILLATION: ENGINE, NOT THE GOVERNOR', j['verdict'])

# 5. oscillation without the engine
j = case(lambda d: (make_arm(d, 'eng', castle), make_arm(d, 'gov0', castle, gov_off_line=True), make_arm(d, 'off', lambda s: square(100.0, 70.0, 20.0, s) if s > 35 else 100.0, kill=True)))
check('off arm oscillates -> OSCILLATION WITHOUT THE ENGINE', j['verdict'] == 'OSCILLATION WITHOUT THE ENGINE', j['verdict'])

# 6. validity
j = case(lambda d: (make_arm(d, 'eng', castle), make_arm(d, 'gov0', flat), make_arm(d, 'off', flat, kill=True)))
check('gov0 without its governor-off line -> INVALID, governor arm not resolved', j['arms']['gov0']['status'] == 'INVALID' and j['verdict'] == 'OSCILLATION: ENGINE (governor arm not resolved)', j)
j = case(lambda d: (make_arm(d, 'eng', castle), make_arm(d, 'gov0', flat, gov_off_line=True), make_arm(d, 'off', flat, kill=False)))
check('off without the kill switch line -> NOT RESOLVED (arm)', j['arms']['off']['status'] == 'INVALID' and j['verdict'].startswith('NOT RESOLVED (arm: off'), j)
j = case(lambda d: (make_arm(d, 'eng', castle, front=None), make_arm(d, 'gov0', flat, gov_off_line=True), make_arm(d, 'off', flat, kill=True)))
check('no foreground.tsv -> INVALID', j['arms']['eng']['status'] == 'INVALID' and 'foreground' in j['arms']['eng']['reason'], j['arms']['eng'])
j = case(lambda d: (make_arm(d, 'eng', castle, front=False), make_arm(d, 'gov0', flat, gov_off_line=True), make_arm(d, 'off', flat, kill=True)))
check('DCS not in front -> INVALID', j['arms']['eng']['status'] == 'INVALID' and 'in front' in j['arms']['eng']['reason'], j['arms']['eng'])
j = case(lambda d: (make_arm(d, 'eng', castle, engine='off'), make_arm(d, 'gov0', flat, gov_off_line=True), make_arm(d, 'off', flat, kill=True)))
check('eng arm with engine=off lines -> INVALID', j['arms']['eng']['status'] == 'INVALID' and 'engine=on' in j['arms']['eng']['reason'], j['arms']['eng'])
j = case(lambda d: (make_arm(d, 'eng', castle), make_arm(d, 'gov0', flat, gov_off_line=True, gov_of=lambda s: 1 if s > 100 else 0), make_arm(d, 'off', flat, kill=True)))
check('gov0 with a stage line != 0 -> INVALID', j['arms']['gov0']['status'] == 'INVALID' and 'stage' in j['arms']['gov0']['reason'], j['arms']['gov0'])
root = tempfile.mkdtemp(prefix='i34mon-')
try:
    make_arm(root, 'eng', castle); make_arm(root, 'gov0', flat, gov_off_line=True)
    j = run(root)
    check('missing off arm -> NO DATA, NOT RESOLVED (arm)', j['arms']['off']['status'] == 'NO DATA' and j['verdict'].startswith('NOT RESOLVED (arm: off'), j)
finally:
    shutil.rmtree(root, ignore_errors=True)

# 7. classifier edges
ts = [FLY + dt.timedelta(seconds=s) for s in range(180)]
random.seed(7)
c, i = r.classify(ts, [100.0 + random.uniform(-9, 9) for _ in ts])
check('noise of +-9 fps -> IRREGULAR (not periodic)', c == 'IRREGULAR', (c, i['period_med'], i['spec_share']))
c, i = r.classify(ts, [100.0 if s < 60 else 70.0 for s in range(180)])
check('one step down -> IRREGULAR', c == 'IRREGULAR', (c, i['ups']))
c, i = r.classify(ts, [100.0 + random.uniform(-3, 3) for _ in ts])
check('noise of +-3 fps -> STEADY', c == 'STEADY', (c, i['amp']))
c, i = r.classify(ts, [square(100.0, 80.0, 12.0, s) for s in range(180)])
check('square 100/80 every 12 s -> OSCILLATING, period 12', c == 'OSCILLATING' and abs(i['period_med'] - 12.0) <= 1.5, (c, i['period_med']))
c, i = r.classify(ts, [square(100.0, 80.0, 3.0, s) for s in range(180)])
check('square every 3 s (faster than 5 s) -> IRREGULAR', c == 'IRREGULAR', (c, i['period_med']))
c, i = r.classify(ts, [[100.0, 80.0, 65.0][int(s // 15) % 3] for s in range(180)])
check('three levels 100 / 80 / 65 every 15 s -> OSCILLATING', c == 'OSCILLATING', (c, i['period_med'], i['period_cv'], i['spec_share']))

print(f'\n{passed} passed, {failed} failed')
sys.exit(1 if failed else 0)
