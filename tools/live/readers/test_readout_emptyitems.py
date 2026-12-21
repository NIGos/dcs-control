"""Tests of readout_emptyitems.py with made-up rounds and one fault planted at a time; the last part reads the scope flight 20261216-1251 when it is there.
py -3 -I test_readout_emptyitems.py"""
import copy
import datetime as dt
import json
import math
import os
import struct
import sys
import tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_emptyitems as ei     # noqa: E402
import test_readout_scope as ts     # noqa: E402

fails = 0
SCOPE = r'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs\20261216-1251'
ON = 'empty items count: on, measure only, n={} folder={}\\ build=abc12345'


def check(ok, what, detail=''):
    global fails
    print(('PASS ' if ok else 'FAIL ') + what + ('' if ok else '\n' + str(detail)[:1500]))
    fails += not ok


def rec(chain, n, sec, share=0.75, yaw=0.0):
    """One recording of a frame with 8 chains: four views (the first is followed by the flat shadows), four cascades. share: proven of the empty items."""
    ps = [[0] * 12 for _ in range(6)]

    def put(p, items, empty):
        ps[p] = [items, empty, round(empty * share), items, empty, round(empty * share), 0, 0, 0, items - empty, 0, 0]
    if chain < 4:
        put(0, 765, 463)
        if chain == 0:
            put(5, 827, 508)
    else:
        put(chain - 3, 442, 266)
    w = {'all': 0, 'pass': ps}
    up = copy.deepcopy(w)
    for p in up['pass']:
        p[ei.PROVEN] = p[ei.EMPTY]
    t = ts.DAY + dt.timedelta(seconds=sec)
    return {'k': 'chain', 'name': f'c{chain}_{n}', 'chain': chain, 'chains': 8, 'frame': 1, 'day_ms': (t.hour * 3600 + t.minute * 60 + t.second) * 1000, 'layout': 1, 'foreign': 0,
            'near': 900, 'near_all': 900, 'factor': 1.0, 'ortho': 0 if chain < 4 else 2, 'yaw': yaw, 'aux52': 1, 'aux32': 0, 'aux_other': 0, 'bad_count': 0,
            'ways': {'proof': w, 'upper': up, 'list_refused': copy.deepcopy(w), 'no_ground': copy.deepcopy(w)}}


def pair(turned=0, wrong=0):
    return {'k': 'pairs', 'pairs': 90, 'used': 60, 'turned': turned, 'turned_full': 9, 'proven': 900, 'full': 500, 'wrong': wrong, 'first': 'c1_0 for c2_1' if wrong else '', 'no': {'zoom': 30}}


def flight(share=0.75, edit=None, ev=None, mk=None):
    """(round, folder with the recordings already counted). edit(parked rows, turning rows, the two pair rows) plants a fault."""
    run = os.path.join(tempfile.mkdtemp(prefix='emptyitems-'), '20261216-1400')
    a = [rec(c, n, 20 + 9 * n + c, share) for n in range(4) for c in range(8)]
    b = [rec(c, n, 130 + 9 * n + c, share, 70 * n + c) for n in range(6) for c in range(8)]
    p, q = pair(), pair(240)
    if edit:
        edit(a, b, p, q)
    logs = [(11, ON.format(4, '20261216_140011')), (121, ON.format(6, '20261216_140201'))] if ev is None else ev
    marks = [(10, 'empties parked on'), (100, 'empties parked off'), (120, 'empties turn on'), (200, 'empties turn off')] if mk is None else mk
    ts.put(run, 'emptyitems_ei_1216-1400_off', logs, marks, 'DCS closed normally')
    folder = os.path.join(run, 'count')
    for s, rows in (('20261216_140011', a + [p]), ('20261216_140201', b + [q])):
        os.makedirs(os.path.join(folder, s))
        with open(os.path.join(folder, s + '.jsonl'), 'w', encoding='utf-8') as fh:
            z = rows[-1].pop('idle', None)
            fh.write(''.join(json.dumps(r) + '\n' for r in ([{'k': 'nodraws', 'chains': z}] if z else []) + rows))
    return run, folder


def from_plan(path, share=0.75):
    """What the filled scenario's own marks, waits and keys would leave: a recording of one chain every second (two in 20261216-2201) while the count is on."""
    arm = json.load(open(path, encoding='utf-8'))['arms'][0]
    run, ev, mk, t, key, ses = os.path.join(tempfile.mkdtemp(prefix='emptyitems-'), '20261216-1400'), [], [], 0.0, {}, []
    sweep = False
    for s in arm['schedule']:
        if s['do'] == 'simhead':
            sweep = s['program'].startswith('mode=targets;targets=-60,0|60,0;move_ms=15000')
        elif s['do'] == 'engineini':
            was = key.get('EmptyItemsCount', '0')
            key.update(s['set'])
            n = int(key.get('EmptyItemsCount', '0'))
            if str(n) != was and n:
                name = (ts.DAY + dt.timedelta(seconds=t)).strftime('%Y%m%d_%H%M%S')
                ses.append((name, n, []))
                ev.append((t + 0.5, ON.format(n, name)))
        elif s['do'] == 'mark':
            mk.append((t, s['label']))
        elif s['do'] == 'wait':
            for x in range(int(t), int(t + s['seconds'])):
                if ses and key.get('EmptyItemsCount') == str(ses[-1][1]) and key.get('EmptyOracle') == '1' and len(ses[-1][2]) < 8 * ses[-1][1]:
                    i = len(ses[-1][2])
                    ses[-1][2].append(rec(i % 8, i // 8, x + 1, share, 8.0 * abs(x % 30 - 15) - 60 if sweep else 0.0))
            t += s['seconds']
    ts.put(run, f'emptyitems_{arm["name"]}_1216-1400_off', ev or [(1, 'nothing')], mk, 'DCS closed normally')
    folder = os.path.join(run, 'count')
    for name, _, rows in ses:
        os.makedirs(os.path.join(folder, name))
        with open(os.path.join(folder, name + '.jsonl'), 'w', encoding='utf-8') as fh:
            fh.write(''.join(json.dumps(r) + '\n' for r in rows + [pair(240 if any(r['yaw'] for r in rows) else 0)]))
    return run


def recorded(edit=None):
    """A start 60 s into the parked leg, with recorder files: (snapshot folder, recording folder). edit({chain_n: [meta, items, draws, aux files]}) plants a fault."""
    run = os.path.join(tempfile.mkdtemp(prefix='emptyitems-'), '20261216-1400')
    ts.put(run, 'early', [(10, 'rig autostart: flying')] + [(s, 'perf: fps=31.0 GPU') for s in range(12, 80, 2)], [(10, 'empties parked on'), (80, 'early-now')], 'x')
    recs = {}
    for c in range(8):
        for n in range(4):
            draws, items = [], []
            for p, q in enumerate(rec(c, n, 0)['ways']['proof']['pass']):
                for i in range(q[ei.ITEMS]):
                    items += [len(draws) // 4, 1, 900]
                    draws += [p, 0 if i < q[ei.EMPTY] else 3, 7, 0]
            a52 = [1, 1, 0, 52, 16, 2 * 52] + [0, 0, 2, 0] + [0] * 26
            a32 = [1, 1, 0, 32, 64, 3 * 32] + [0] * 12 + [3, 0, 0, 0] + [0] * 24
            recs[f'c{c}_{n}'] = [dict(v=1, chain=c, chains=8, foreign=0, near=900, near_all=900, aux=2), items, draws, [a52, a32]]
    if edit:
        edit(recs)
    folder = os.path.join(run, 'count')
    for name, (m, items, draws, aux) in recs.items():
        d = os.path.join(folder, '20261216_140011', name)
        os.makedirs(d)
        for f, w in [('items', items), ('draws', draws)] + [(f'aux{k}', x) for k, x in enumerate(aux)]:
            with open(os.path.join(d, f + '.bin'), 'wb') as fh:
                fh.write(struct.pack(f'<{len(w)}I', *w))
        if m:
            with open(os.path.join(d, 'meta.txt'), 'w', encoding='utf-8') as fh:
                fh.write(' '.join(f'{k}={x}' for k, x in m.items()) + '\n')
    return os.path.join(run, 'rig', 'early'), folder


def turning(yaws, mark='empties turn on'):
    """The same start 20 s into the turning leg: recordings of chains 0 (a cascade) and 4 (a view) with the given directions."""
    arm, folder = recorded()
    with open(os.path.join(arm, 'marks.tsv'), 'a', encoding='utf-8') as fh:
        fh.write(f'{(ts.DAY + dt.timedelta(seconds=90)).isoformat()}\t1\t{mark}\n')
    os.makedirs(os.path.join(folder, '20261216_140130'))
    for n, y in enumerate(yaws):
        for c, ortho in ((0, 2), (4, 0)):
            d = os.path.join(folder, '20261216_140130', f'c{c}_{n}')
            os.makedirs(d)
            b = bytearray(1024)
            struct.pack_into('<3f', b, 448, math.sin(math.radians(y)), 0, math.cos(math.radians(y)))
            struct.pack_into('<i', b, 704, ortho)
            open(os.path.join(d, 'cb11.bin'), 'wb').write(b)
            open(os.path.join(d, 'meta.txt'), 'w').write('x')
    return ei.early_check(arm, folder)


def e(edit=None):
    return ei.early_check(*recorded(edit))


def v(**kw):
    run, folder = flight(**kw)
    return ei.judge(run, folder, '')['verdict']


def every(rows, way, field, value):
    for r in rows:
        for p in r['ways'][way]['pass']:
            p[field] = value(p)


if __name__ == '__main__':
    check(not ei.passes(2343) and ei.passes(2344), 'the limit of the note is 2,344 items', ei.ms(2344))
    check(v().startswith('GO ON TO STEP 1: 25'), 'three in four proven: go on', v())
    check(v(share=0.55).startswith('CLOSED: 18'), 'the middle case of the note is closed', v(share=0.55))
    r = v(edit=lambda a, b, p, q: a[3]['ways']['proof']['pass'][0].__setitem__(ei.WRONG, 1))
    check(r.startswith('STOP, FIND THE CAUSE') and 'c3_0' in r, 'one wrong draw, parked', r)
    r = v(share=0.2, edit=lambda a, b, p, q: b[9]['ways']['proof']['pass'][0].__setitem__(ei.WRONG, 1))
    check(r.startswith('STOP'), 'one wrong draw while turning, also where it would be closed', r)
    r = v(edit=lambda a, b, p, q: q.update(wrong=2, first='c1_0 for c1_3'))
    check(r.startswith('STOP') and 'c1_0 for c1_3' in r, 'a proof wrong for another view', r)
    r = v(edit=lambda a, b, p, q: a[3]['ways']['upper']['pass'][0].__setitem__(ei.WRONG, 5))
    check(r.startswith('GO'), 'the upper bound leaves producers out: its wrong ones say nothing', r)
    r = v(edit=lambda a, b, p, q: a[0].update(bad_count=1))
    check(r.startswith('NO DATA') and 'not trusted' in r, 'a count that is not its records', r)
    r = v(edit=lambda a, b, p, q: [a.remove(x) for x in [x for x in a if x['chain'] == 7][:2]])
    check(r.startswith('NO DATA') and 'fewer than 3' in r, 'a cascade recorded twice only', r)
    r = v(edit=lambda a, b, p, q: a[5].update(chains=9))
    check(r.startswith('GO'), 'one frame with one chain more is left out', r)
    r = v(edit=lambda a, b, p, q: [x.update(chains=9) for x in a[:5]])
    check(r.startswith('NO DATA') and 'number of chains' in r, 'another number of chains', r)

    def quiet(n, gone=True):
        def f(a, b, p, q):
            for x in a + b:
                x['chains'] = 9
            p.update(idle={'8': n}) if gone else p.update(idle={'3': n})
        return f
    r = v(edit=quiet(4))
    check(r.startswith('GO'), 'a ninth chain that draws nothing is complete without a recording', r)
    r = v(edit=quiet(2))
    check(r.startswith('NO DATA') and 'fewer than 3' in r, 'two such captures are too few', r)
    r = v(edit=lambda a, b, p, q: p.update(idle={'3': 2}))
    check(r.startswith('NO DATA') and 'only in some frames' in r, 'a chain that draws in some frames only', r)
    r = v(edit=lambda a, b, p, q: (a[0].update(bad_count=1), a[3]['ways']['proof']['pass'][0].__setitem__(ei.WRONG, 1)))
    check(r.startswith('STOP'), 'a wrong draw is told before a doubtful recording', r)
    r = v(mk=[(10, 'empties parked on'), (100, 'empties parked off'), (120, 'empties turn on'), (150, 'empties turn off')], edit=lambda a, b, p, q: b[-1]['ways']['proof']['pass'][1].__setitem__(ei.WRONG, 1) or b[-1]['ways']['proof']['pass'][2].__setitem__(ei.WRONG, 1))
    check(r.startswith('STOP'), 'a wrong draw outside the marks counts as well', r)
    r = v(edit=lambda a, b, p, q: (p.update(turned=500), q.update(turned=0)))
    check(r.startswith('OPEN'), 'other directions among the parked views are not the turn', r)
    r = v(ev=[(11, ON.format(4, 'x')), (30, 'empty oracle 10.0 s block=0: blocksRechecked=90 blocksChanged=2')])
    check(r.startswith('NO DATA') and 'changed in place' in r, 'blocks that changed in place', r)
    r = v(edit=lambda a, b, p, q: a[5].update(near_all=901))
    check(r.startswith('NO DATA') and 'cut off' in r, 'blocks around the camera cut off', r)
    r = v(edit=lambda a, b, p, q: [x['ways']['proof']['pass'].__setitem__(5, [0] * 12) for x in a])
    check(r.startswith('NO DATA') and 'flat: 0 items' in r, 'no flat shadow: it was 15 % of all, so each group has its own limit', r)
    r = v(edit=lambda a, b, p, q: every(a, 'proof', ei.EMPTY, lambda p: round(p[ei.EMPTY] * 0.8)))
    check(r.startswith('GO') and 'scope flight' not in r, 'other empty items than the scope flight: not compared since the amendment', r)

    def cheap(rows):      # as many items, but none of the dear ones: cascades 0 and 1, the first view
        for x in rows:
            for k, p in enumerate(x['ways']['proof']['pass']):
                p[ei.PROVEN] = 0 if (x['chain'], k) in ((0, 0), (4, 1), (5, 2)) else p[ei.EMPTY]
    r = v(edit=lambda a, b, p, q: cheap(a))
    check(r.startswith('CLOSED: 2429') and '1.52 ms' in r, 'the count passes, what the items cost does not: closed', r)
    r = v(edit=lambda a, b, p, q: cheap(a[:8]))
    check(r.startswith('OPEN') and 'do not agree' in r, 'one recording of each chain too cheap: no agreement', r)
    r = v(edit=lambda a, b, p, q: every(a[:8], 'proof', ei.PROVEN, lambda p: round(p[ei.PROVEN] * 0.5)))
    check(r.startswith('OPEN') and 'do not agree' in r, 'recordings on both sides of the limit', r)
    r = v(edit=lambda a, b, p, q: q.update(turned=3))
    check(r.startswith('OPEN') and 'turning' in r, 'go, but hardly a proof used for another direction', r)
    r = v(edit=lambda a, b, p, q: [x.update(yaw=x['chain'] * 40.0) for x in b])
    check(r.startswith('OPEN') and ' 0 degrees' in r, 'four views that look apart are not a turn', r)
    r = v(mk=[(10, 'empties parked on'), (100, 'empties parked off')])
    check(r.startswith('OPEN'), 'go without the turning leg', r)
    r = v(share=0.5, mk=[(10, 'empties parked on'), (100, 'empties parked off')])
    check(r.startswith('CLOSED'), 'closed needs no turning leg', r)

    def dead(rows):
        for x in rows:
            if x['chain'] < 4:
                x['ways']['proof'] = {'all': 1, 'pass': [p[:5] + [0] + p[6:] for p in x['ways']['proof']['pass']]}
    r = v(edit=lambda a, b, p, q: dead(a))
    check(r.startswith('OPEN') and '[0, 1, 2, 3] proved nothing' in r, 'views that proved nothing at all do not close it', r)
    r = v(share=0.3, edit=lambda a, b, p, q: (dead(a), every(a, 'upper', ei.PROVEN, lambda p: 10)))
    check(r.startswith('CLOSED'), 'unless the most they could have is too little as well', r)
    r = v(mk=[(120, 'empties turn on'), (200, 'empties turn off')])
    check(r.startswith('NO DATA') and 'no parked' in r, 'no parked leg', r)
    r = v(mk=[(10, 'empties parked on'), (30, 'empties parked off'), (120, 'empties turn on'), (200, 'empties turn off')])
    check(r.startswith('NO DATA') and 'fewer than 3' in r, 'recordings outside the leg do not count', r)
    r = v(ev=[(11, ON.format(4, 'x')), (12, ON.format(4, 'x').replace('abc', 'abd'))])
    check(r.startswith('NO DATA') and '2 builds' in r, 'two builds', r)
    r = v(ev=[(11, ON.format(4, 'x')), (40, 'empty oracle: EXCEPTION 0xc0000005')])
    check(r.startswith('INVALID'), 'an exception', r)
    run, folder = flight()
    with open(os.path.join(folder, '20261216_140201.jsonl'), 'r+', encoding='utf-8') as fh:
        s = fh.read()
        fh.seek(0), fh.truncate(), fh.write(s[:s.rindex('{"k": "pairs"')])
    r = ei.judge(run, folder, '')['verdict']
    check(r.startswith('NO DATA') and 'cut short' in r, 'a count cut short', r)
    r = ei.judge(flight()[0], 'nowhere', '')['verdict']
    check(r.startswith('NO DATA') and 'no parked recording' in r, 'no recordings at all', r)

    r = e()
    check(not r[0] and any('32 recordings of 8 chains' in x for x in r[1]), 'early: a complete recording at 31 fps, GPU-limited, flies on', r)

    def some(f, pick=lambda k: True):
        return lambda recs: [f(x) for k, x in recs.items() if pick(k)]
    for what, want, edit in (
            ('a ninth chain never seen', 'fewer than 3', some(lambda x: x[0].update(chains=9))),
            ('a chain without its last file', 'fewer than 3', some(lambda x: x[0].clear(), lambda k: k in ('c6_2', 'c6_3'))),
            ('nothing recorded', 'no parked recording', lambda recs: recs.clear()),
            ('blocks cut off', 'cut off', some(lambda x: x[0].update(near_all=901))),
            ('an unknown shader in the chain', 'unknown shader', some(lambda x: x[0].update(foreign=1), lambda k: k == 'c2_1')),
            ('a list that is cut', 'is cut', some(lambda x: x[3][0].__setitem__(5, 60), lambda k: k == 'c5_0')),
            ('a producer of another kind', 'nobody has read', some(lambda x: x[3][1].__setitem__(3, 20), lambda k: k == 'c1_0')),
            ('no flat shadow', 'flat: 0 items', some(lambda x: (x[1].__delitem__(slice(765 * 3, None))), lambda k: k.startswith('c0_'))),
            ('another scene', 'items a frame', some(lambda x: x[1].__delitem__(slice(300 * 3, None))))):
        r = e(edit)
        check(any(want in x for x in r[0]), f'early: {what} ends the start', r)
    r = turning([-55, -30, 10, 45])
    check(not r[0] and any('100 degrees' in x for x in r[1]), 'early, turning: 100 degrees fly on', r)
    r = turning([170, 178, -175, -160])
    check(not r[0] and any('30 degrees' in x for x in r[1]), 'also across the back', r)
    for y, what in (([70.0, 70.1, 70.0, 70.1], 'a view that stands still (20261216-2201)'), ([], 'no recording yet'), ([12], 'one recording')):
        r = turning(y)
        check(any('does not turn' in x for x in r[0]), f'early, turning: {what} ends the start', r)
    r = turning([70, 70, 70], 'something else')
    check(not any('turn' in x for x in r[0]), 'before the turning leg the parked rules hold', r)

    arm, folder = recorded()
    import contextlib
    import io
    for f, code in ((folder, 0), ('nowhere', 3)):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = ei.main(['--early', '--arm', arm, '--item', 'emptyitems', '--arm-name', 'ei', '--plan', f])
        check(rc == code and out.getvalue().startswith('EARLY OK' if code == 0 else 'EARLY ABORT'), f'early: the rig gets exit {code}', out.getvalue())

    if os.path.isdir(SCOPE):
        ws = ei.reference(SCOPE)
        check(len(ws) == 33 and not any(w[2] for w in ws), 'every window of the scope flight is inside the entry limits', [w[2] for w in ws])
        low = {k: a * 0.84 for k, a in ei.REF.items()}
        keep, ei.REF = ei.REF, {k: a / 0.84 for k, a in ei.REF.items()}
        check(all(w[2] for w in ei.reference(SCOPE)), 'a scene with 16 % fewer items would be outside in every window', low)
        ei.REF = keep
        check(ei.judge(SCOPE, 'nowhere', '')['verdict'].startswith('NO DATA'), 'the scope flight read as a count: no data')
    else:
        print('SKIP the scope flight is not here')
    print(f'{fails} failed')
    sys.exit(1 if fails else 0)
