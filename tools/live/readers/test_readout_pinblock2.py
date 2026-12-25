"""Offline test of readout_pinblock2.py on recorded starts (copies; the rounds are only read): 1423 must end as NO ANSWER, 20261214-1434 must go on."""
import contextlib
import io
import json
import os
import re
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_pinblock2 as p2  # noqa: E402

RUNS = r'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs'
bad = ran = 0


def check(what, ok, got=''):
    global bad, ran
    ran += 1
    bad += not ok
    print(('PASS  ' if ok else 'FAIL  ') + what + ('' if ok else f'  ({got})'))


def arm_of(rnd):
    rig = os.path.join(RUNS, rnd, 'rig')
    return next(os.path.join(rig, d) for d in os.listdir(rig) if os.path.exists(os.path.join(rig, d, 'DcsQvCull.log')))


def snapshot(rnd, after, to, relabel=None, off_probe=False):
    """The arm as the rig's snapshot would have had it right after the mark `after` was passed by: marks and logs cut there."""
    src = arm_of(rnd)
    mk = open(os.path.join(src, 'marks.tsv'), encoding='utf-8-sig').read().splitlines()
    i = next(k for k, l in enumerate(mk) if l.endswith('\t' + after))
    cut = mk[i].split('\t')
    end = re.search(r'T(\d\d:\d\d:\d\d\.\d{3})', cut[0]).group(1)
    out = mk[:i] + ['\t'.join([cut[0], cut[1], 'early-now'])]
    if relabel:
        out = [l.replace('\t' + relabel[0], '\t' + relabel[1]) if l.endswith('\t' + relabel[0]) else l for l in out]
    open(os.path.join(to, 'marks.tsv'), 'w', encoding='utf-8').write('\n'.join(out) + '\n')
    log = open(os.path.join(src, 'DcsQvCull.log'), encoding='utf-8', errors='replace').read().splitlines()
    open(os.path.join(to, 'DcsQvCull.log'), 'w', encoding='utf-8').write('\n'.join(l for l in log if not re.match(r'\d\d:\d\d:\d\d\.\d{3}', l) or l[:12] <= end) + '\n')
    for f in ('run.json', 'dcs.log', 'live-writes.tsv'):
        if os.path.exists(os.path.join(src, f)):
            shutil.copy(os.path.join(src, f), to)


def early(to):
    o = io.StringIO()
    with contextlib.redirect_stdout(o):
        rc = p2.main(['--early', '--arm', to, '--item', 'pinblock2', '--arm-name', 'pb2'])
    return rc, o.getvalue().strip()


def one(*a, **k):
    with tempfile.TemporaryDirectory() as t:
        snapshot(*a, to=t, **k)
        return early(t)


R, G = '20261216-1423', '20261214-1434'
rc, o = one(R, 'block 1 off')
check('1423, look 2 after its A/A: ends, NO ANSWER, the share', rc == 3 and 'NO ANSWER: CPU share of the A/A 0.12' in o, (rc, o))
rc, o = one(R, 'block 3 on')
check('1423, its first ON block: ends, NO ANSWER, the rule', rc == 3 and 'NO ANSWER: the rule did not switch in "block 2 on"' in o, (rc, o))
rc, o = one(G, 'block 1 off')
check('1214-1434 (render thread limits), look 2: goes on', rc == 0 and 'CPU share of the A/A 0.98' in o, (rc, o))
rc, o = one(G, 'block 3 on', relabel=('block 2 on', 'probe on'))
check('1214-1434, a window with the rule on, as the probe: goes on', rc == 0 and 'the rule switched in "probe on"' in o, (rc, o))
rc, o = one(R, 'aa 1')
check('no ON window, no A/A yet: says so, goes on', rc == 0 and 'no ON window closed yet' in o, (rc, o))
# the label of the read-out
n = []
E = 'watchdog ABORT (INVALID): NO ANSWER: CPU share of the A/A 0.12 of 60 s; 0.60 is wanted'
check('label: NO ANSWER', p2.rb.aborted_status('NOT RESOLVED (too few pairs)', [('a', E)], n).startswith('NO ANSWER (CPU share') and n, n)
check('label: another stop stays INVALID', p2.rb.aborted_status('x', [('a', 'watchdog ABORT (INVALID): start check: user input 3 s ago')], []).startswith('INVALID (watchdog'))
check('label: no error, the verdict stands', p2.rb.aborted_status('GO', [], []) == 'GO')


# the whole read-out on copies of 1423: flown through, and ended by a look
def full(error):
    with tempfile.TemporaryDirectory() as t:
        r = os.path.join(t, '20261216-1423'); a = os.path.join(r, 'rig', 'pinblock2_pb2_1216-1423_off'); os.makedirs(a)
        src = arm_of(R)
        for f in os.listdir(src):
            q = os.path.join(src, f)
            if os.path.isfile(q) and os.path.getsize(q) < 64 << 20:
                shutil.copy2(q, a)  # with its time: the reader looks for crash files up to the logs' last write
        shutil.copy(os.path.join(RUNS, R, 'rig', 'steps.log'), os.path.join(r, 'rig'))
        j = json.load(open(os.path.join(a, 'run.json'), encoding='utf-8-sig'))
        if error:
            j['error'] = error
        json.dump(j, open(os.path.join(a, 'run.json'), 'w'))
        with contextlib.redirect_stdout(io.StringIO()):
            p2.main(['--run', r])
        return json.load(open(os.path.join(r, 'readout-pinblock2.json')))['verdict'], open(os.path.join(r, 'readout-pinblock2.md'), encoding='utf-8').read()


v, m = full('')
check('1423 read by the same reader: NOT RESOLVED as before', v.startswith('NOT RESOLVED'), v)
check('the report: sizes and tree draws', 'focus 1952x1928' in m and 'tree draws per frame 68.0' in m and 'LOOK: not' not in m, m[-900:])
v, m = full(E)
check('ended by a look: NO ANSWER', v.startswith('NO ANSWER ('), v)
print(f'{ran - bad} passed, {bad} failed')
sys.exit(1 if bad else 0)
