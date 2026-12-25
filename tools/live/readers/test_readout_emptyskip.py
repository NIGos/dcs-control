"""Tests of readout_emptyskip.py with made-up rounds and one fault planted at a time.   py -3 -I test_readout_emptyskip.py"""
import contextlib
import datetime as dt
import io
import json
import os
import re
import sys
import tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_emptyskip as es     # noqa: E402
import test_readout_emptyitems as te    # noqa: E402
import test_readout_scope as ts     # noqa: E402

fails = 0
S = es.SAY
COUNT = 'empty items count: '
PER = {str(k): 4 for k in es.CHAINS}
MK = [(10, 'empties parked on'), (50, 'empties parked off'), (60, 'skip on'), (270, 'skip off'), (275, 'empties after on'), (300, 'empties after off')]


def check(ok, what, detail=''):
    global fails
    print(('PASS ' if ok else 'FAIL ') + what + ('' if ok else '\n' + str(detail)[:1500]))
    fails += not ok


def checked(ph, rnd, call, **kw):
    name = (['gbuffer'] * 4 + ['c0', 'c1', 'c2', 'c3'] + ['flat'] * 4 + ['other'] * 99)[call]
    f = {'phase': ph, 'round': rnd, 'call': call, 'pass': name, 'depth': f'2a{call:02x}f0:0'}
    f.update(shading=20, items=700, left_out=280, late=1, cut=0, moved=0, both=420, places=560, tokens=30000, cbytes=900000, diff=0, order=0, blind=0, targets=5, size='2048x2048',
             bytes=99, rows_other=0, targets_blind=0, end_fixed=0, end_slots=3, end='VSt3', other=2, refused='400/1/0/0/0/0/2', first='-')
    f.update(kw)
    return S + 'check ' + ' '.join(f'{k}={v}' for k, v in f.items())


def lines(save=1.2, noise=0.01, calls=12):
    """[(second, line)] of a whole run: the loop costs 4.1 ms, with items left out `save` less, 0.05 of it spent in the hooks."""
    out, t = [(61, S + 'on, measure only, places=1076 proven=522 cams=32 blocks=36 x 4.0 s build=abc12345')], 62.0

    def look(ph, t):
        for r in range(4):
            for c in range(calls):
                out.append((t + 0.1 * (r * calls + c), checked(ph, r, c)))
        out.append((t + 5, S + f'check done phase={ph} calls={calls} rounds=4 made={4 * calls} left_out=9999'))
        return t + 6
    out += [(t, checked(1, -1, c).replace(S + 'check ', S + 'control ')) for c in range(calls)]
    t = look(1, t)
    for i in range(es.BLOCKS):
        on, w = int(es.with_items(i)), noise * ((i * 7) % 5 - 2)
        t += 4
        out.append((t, S + f'block i={i} on={on} frames=140 loop_ms={4.1 + w - (save + 0.05 if on else 0):.4f} watch_ms={0.05 if on else 0:.4f} interval_ms={25 - on:.4f} calls={9 + 0.3 * on:.2f} judged={8 - 0.004 * on:.3f} writes=3000.0 items=5640.0 '
                           f'left_out={2430.0 if on else 0} late=3.00 other=2.0 cut=0 reqs=9000.0 missed=0 unchecked=0 refused=3000.0/1.0/0.0/0.0/0.0/0.0/9.0 chains={1120 * on}/0/0/0/0/{140 * on}/0/0/0/0'))
    t = look(5, t + 1)
    out.append((t, S + 'guard: block_writes=0 table_writes=0 lists=99 cameras=99 stands'))
    return out + [(t, S + 'end killed=0 copies=2800 places=1500000 lost=0 not_copied=0'), (t + 3, S + 'off'), (275, COUNT + 'on, measure only, n=4 folder=x rewritten_before=0 build=abc'), (300, COUNT + 'off, rewritten=0 ended=0')]


def flight(ev=None, mk=None, after=None, early='', **kw):
    run = os.path.join(tempfile.mkdtemp(prefix='emptyskip-'), '20261216-1400')
    ts.put(run, 'emptyskip_es_1216-1400_off', lines(**kw) if ev is None else ev, MK if mk is None else mk, 'DCS closed normally')
    folder = os.path.join(run, 'count')
    for s in ('20261216_140011', '20261216_140436'):
        os.makedirs(os.path.join(folder, s))
    a = {'k': 'check', 'chains': 32, 'draws': 9740, 'unproven': 0, 'wrong': 0, 'unknown': 5, 'other_bucket': 0, 'per': PER, 'usable': PER, 'bad': 0, 'why': ''}
    a.update(after or {})
    with open(os.path.join(folder, '20261216_140436.check.json'), 'w', encoding='utf-8') as fh:
        json.dump(a, fh)
    if early:
        d = os.path.join(run, 'rig', 'emptyskip_es_1216-1400_off', 'early')
        os.makedirs(d)
        with open(os.path.join(d, 'early-out.txt'), 'w', encoding='utf-8') as fh:
            fh.write(early + '\n')
    return es.judge(run, folder, '')


def v(**kw):
    return flight(**kw)['verdict']


def edited(f, **kw):
    """The run with each line through f(line) (None: gone)."""
    return [(t, g) for t, l in lines(**kw) for g in [f(l)] if g is not None]


def swap(a, b, where='', once=False):
    n = [0]

    def f(l):
        if a in l and where in l and not (once and n[0]):
            n[0] += 1
            return l.replace(a, b)
        return l
    return edited(f)


def from_plan(path, save=1.2):
    """What the filled scenario's own marks, waits and keys would leave of the module's lines."""
    arm = json.load(open(path, encoding='utf-8'))['arms'][0]
    pre = json.load(open(path, encoding='utf-8'))['engineIniPre']['RtMeasure']
    run, ev, mk, t, key = os.path.join(tempfile.mkdtemp(prefix='emptyskip-'), '20261216-1400'), [], [], 0.0, dict(pre)
    folder, off = os.path.join(run, 'count'), None
    os.makedirs(folder)
    for s in arm['schedule']:
        if s['do'] == 'engineini':
            was = dict(key)
            key.update(s['set'])
            if key['EmptyItemsCount'] not in ('0', was['EmptyItemsCount']) and key['EmptyOracle'] == '1' and key['EmptyItemsSkip'] == '0':
                name = (ts.DAY + dt.timedelta(seconds=t)).strftime('%Y%m%d_%H%M%S')
                os.makedirs(os.path.join(folder, name))
                with open(os.path.join(folder, name + '.check.json'), 'w', encoding='utf-8') as fh:
                    json.dump({'k': 'check', 'draws': 9740, 'wrong': 0, 'per': PER, 'usable': PER, 'bad': 0, 'why': ''}, fh)
            if key['EmptyItemsSkip'] == '1' and was['EmptyItemsSkip'] == '0' and key['EmptyOracle'] == '1' and os.path.basename(key['EmptyItemsSkipList']) == es.LIST:
                ev += [(x - 60 + t, l) for x, l in lines(save)]
            if key['EmptyItemsSkip'] == '0' and was['EmptyItemsSkip'] == '1':
                off = t
        elif s['do'] == 'mark':
            mk.append((t, s['label']))
        elif s['do'] == 'wait':
            t += s['seconds']
    ts.put(run, f'emptyskip_{arm["name"]}_1216-1400_off', [x for x in ev if off is None or x[0] < off] or [(1, 'nothing')], mk, 'DCS closed normally')
    return run


def look(ev, mk, folder=None):
    run = os.path.join(tempfile.mkdtemp(prefix='emptyskip-'), '20261216-1400')
    ts.put(run, 'early', [(10, 'rig autostart: flying')] + [(s, 'perf: fps=31.0 GPU') for s in range(12, 121, 2)] + ev, mk + [(121, 'early-now')], 'x')
    return es.early_check(os.path.join(run, 'rig', 'early'), folder or os.path.join(run, 'count'))


if __name__ == '__main__':
    check(v().startswith('GO: +1.19'), '1.2 ms: go', v())
    check(v(save=0.45).startswith('CLOSED: +0.4'), '0.45 ms: closed', v(save=0.45))
    check(v(save=0.5, noise=0.05).startswith('OPEN'), 'on the line: open', v(save=0.5, noise=0.05))
    check(v(save=0.3).startswith('CLOSED') and v(save=-0.5).startswith('CLOSED'), 'less, or a loss: closed')
    q = flight(save=0.8)
    check(abs(sum(q['quads']) / 8 - 0.8) < 0.01, 'the hooks of the ON side are part of the price: net, not gross', q['quads'])
    q = flight(ev=edited(lambda l: l.replace('watch_ms=0.0500', 'watch_ms=0.9000'), save=1.2))
    check(q['verdict'].startswith('CLOSED'), 'dear hooks close it', q['verdict'])
    drift = [(t, l if 'block i=' not in l else l.replace(f'loop_ms={float(l.split("loop_ms=")[1].split()[0]):.4f}', f'loop_ms={float(l.split("loop_ms=")[1].split()[0]) + 0.03 * int(l.split("i=")[1].split()[0]):.4f}'))
             for t, l in lines(0.45)]
    check(v(ev=drift).startswith('CLOSED: +0.4'), 'a drift over the whole run changes nothing', v(ev=drift))

    for what, a, b in (('a command that differs', 'diff=0', 'diff=1'), ('another order', 'order=0', 'order=1'), ('a pixel', 'rows_other=0', 'rows_other=3'), ('the state at the end', 'end_fixed=0', 'end_fixed=1')):
        for ph in ('phase=1', 'phase=5'):
            r = v(ev=swap(a, b, 'round=2 call=3', True) if ph == 'phase=1' else edited(lambda l: l.replace(a, b) if ph in l and 'round=2 call=3' in l else l))
            check(r.startswith('KILL'), f'{what}, {ph}: kill', r)
    for k in ('a count other than 0 under an item left out', 'another bucket at the place of an item left out', 'a read failed', 'a place outside DCS\'s argument buffer', 'the check: another image'):
        r = v(ev=lines()[:60] + [(150, S + 'KILLED: ' + k)])
        check(r.startswith('KILL: ') and k in r, k, r)
    for k in ('a mission event', 'StreamDedupe is off', 'the proof does not stand any more: the table of objects was written to', "the check cannot judge: DCS's own call made twice differs", 'the check could not read everything', 'the check compared nothing', 'the check took too long'):
        r = v(ev=lines()[:60] + [(150, S + 'KILLED: ' + k)])
        check(r.startswith('INVALID') and k in r, k + ': invalid, no kill', r)
    # as round 20261217-1316: the second look ends the start, the rig closes DCS
    cutoff = lines()[:30] + [(150, S + 'KILLED: a mission event')]
    r = flight(ev=cutoff, early='EARLY ABORT: the first check is not through')
    check(r['verdict'].startswith('INVALID: the second look ended the start: the first check is not through') and 'ended: a mission' not in r['verdict'] and 'DCS was closed for that' in r['verdict'],
          'ended by the second look: the verdict names it, not a mission event', r['verdict'])
    check(any('0 gbuffer 280 left out, cut 0, refused 400/1' in n for n in r['notes']), 'and what the first check counted is shown', r['notes'])
    r = v(ev=cutoff, early='EARLY OK: 36 blocks')
    check('ended: a mission event' in r and 'second look' not in r, 'a look that passed: a mission event is one', r)
    r = v(ev=lines()[:30] + [(150, S + 'KILLED: a count other than 0 under an item left out')], early='EARLY ABORT: it ended itself')
    check(r == 'KILL: a count other than 0 under an item left out', 'ended by the second look: a kill stays a kill', r)
    r = v(after={'wrong': 2})
    check(r.startswith('KILL') and '2 draws' in r, 'the recordings after it contradict the list', r)
    check(v(after={'wrong': 1}, save=0.1).startswith('KILL'), 'also where it would be closed')
    for what, ev in (('a block', swap('block_writes=0', 'block_writes=3')), ('a table', swap('table_writes=0', 'table_writes=1')),
                     ('a block behind the last check', swap('rewritten_before=0', 'rewritten_before=2')),
                     ('a block during them', swap('off, rewritten=0', 'off, rewritten=1'))):
        r = v(ev=ev, after={'wrong': 2})
        check(r.startswith('INVALID') and 'cannot judge' in r, f'DCS rewrote {what} before the recordings after it: they kill nothing', r)
        check(v(ev=ev).startswith('GO'), 'and without a wrong draw it changes nothing', v(ev=ev))
    r = v(ev=swap('rewritten=0 ended=0', 'rewritten=0 ended=1'), after={'wrong': 2})
    check(r.startswith('INVALID') and 'watch ended' in r, 'the watch broke off during the recordings after it: they kill nothing', r)
    r = v(ev=edited(lambda l: None if 'off, rewritten' in l else l), after={'wrong': 2})
    check(r.startswith('INVALID') and 'does not say' in r, 'the log of the recordings after it is cut: they kill nothing', r)
    r = v(ev=swap('block_writes=0', 'block_writes=3')[:70] + [(150, S + 'KILLED: a count other than 0 under an item left out'), (151, S + 'guard: block_writes=3 table_writes=0')], after={'wrong': 2})
    check(r.startswith('KILL: a count'), 'what the module itself saw stays a kill', r)

    for what, want, kw in (
            ('no second check', 'check after', dict(ev=edited(lambda l: None if 'phase=5' in l else l))),
            ('no first check', 'check before', dict(ev=edited(lambda l: None if 'check done phase=1' in l else l))),
            ('most calls not made', 'compared', dict(ev=edited(lambda l: l.split(' items=')[0] + ' not made: the proof does not hold' if 'check phase=1' in l and 'call=0' not in l else l))),
            ('a check that left nothing out', 'compared', dict(ev=edited(lambda l: l.replace('left_out=280', 'left_out=0')))),
            ('a cascade where nothing was left out', 'no item left out in c2', dict(ev=edited(lambda l: l.replace('left_out=280', 'left_out=0') if 'pass=c2 ' in l and 'phase=5' in l else l))),
            ('a flat shadow where nothing was left out', 'no item left out in flat', dict(ev=edited(lambda l: l.replace('left_out=280', 'left_out=0') if 'pass=flat ' in l and 'phase=1' in l else l))),
            ('no flat shadow', 'no call of flat', dict(ev=edited(lambda l: l.replace('pass=flat ', 'pass=other ')))),
            ('a flat shadow never compared', 'before the blocks compared 3 flat shadow calls of 4', dict(ev=edited(lambda l: l.split(' shading=')[0] + ' shading=4 not made: the proof does not hold' if 'phase=1' in l and 'call=10 ' in l else l))),
            ('a view where nothing was left out', 'before the blocks compared 3 G-buffer views of 4', dict(ev=edited(lambda l: l.replace('left_out=280', 'left_out=0') if 'call=2 ' in l and 'phase=1' in l else l))),
            ('a flat shadow call where nothing was', 'after the blocks compared 3 flat shadow calls of 4', dict(ev=edited(lambda l: l.replace('left_out=280', 'left_out=0') if 'call=11 ' in l and 'phase=5' in l else l))),
            ('... in the second check', 'after the blocks compared 3 flat shadow calls of 4', dict(ev=edited(lambda l: l.replace('call=9 ', 'call=8 ') if 'phase=5' in l else l))),
            ('a cut in a block', 'right behind one left out: [7]', dict(ev=edited(lambda l: l.replace('other=2.0 cut=0', 'other=2.0 cut=1') if 'block i=7 ' in l else l))),
            ('a check that drew nothing in both', 'compared', dict(ev=edited(lambda l: l.replace('both=420', 'both=0')))),
            ('a block is missing', '35 blocks', dict(ev=edited(lambda l: None if 'block i=20 ' in l else l))),
            ('another order of blocks', 'blocks of 36', dict(ev=edited(lambda l: l.replace('on=1', 'on=0') if 'block i=4 ' in l else l))),
            ('a block of a few frames', 'fewer than 30 frames', dict(ev=edited(lambda l: l.replace('frames=140', 'frames=12') if 'block i=9 ' in l else l))),
            ('other calls of the judged passes', 'judged passes', dict(ev=edited(lambda l: l.replace('judged=7.996', 'judged=7.970') if 'on=1' in l else l))),
            ('no call of a judged pass', 'judged passes', dict(ev=edited(lambda l: re.sub(r'judged=\S+', 'judged=0.000', l)))),
            ('a view never compared', '3 G-buffer views of 4', dict(ev=edited(lambda l: l.replace('depth=2a03f0:0', 'depth=2a02f0:0') if 'check phase=5' in l else l))),
            ('a view compared only where it could not be read', '3 G-buffer views of 4', dict(ev=edited(lambda l: l.replace('targets_blind=0', 'targets_blind=1') if 'call=3 ' in l else l))),
            ('a cascade never compared', 'no call of c2', dict(ev=edited(lambda l: l.split(' shading=')[0] + ' shading=1 not made: the proof does not hold' if 'pass=c2' in l and 'phase=1' in l else l))),
            ('read-backs lost', '40 not made', dict(ev=swap('not_copied=0', 'not_copied=40'))),
            ('a hook that is refused', 'could not be hooked', dict(ev=lines()[:60] + [(150, S + 'KILLED: the check could not be hooked: taken')])),
            ('a chain without recordings after it', 'recordings of chain 7', dict(after={'per': {**PER, '7': 3}})),
            ('a chain whose recordings the list cannot be used for', 'may be used for of chain 2', dict(after={'usable': {**PER, '2': 2}})),
            ('a recording after it that cannot be read', '1 recordings that cannot be read', dict(after={'bad': 1})),
            ('places whose own proof is gone', '3 draws the list calls empty', dict(after={'unproven': 3})),
            ('another bucket at a place of the list', '2 draws with another bucket', dict(after={'other_bucket': 2})),
            ('chain starts that were missed', 'not 9 chain starts', dict(ev=swap('chains=1120/0', 'chains=1110/0'))),
            ('no control', 'no control', dict(ev=edited(lambda l: None if ' control ' in l or l.startswith(S + 'control') else l))),
            ('an end without a reason', 'no reason', dict(ev=swap('end killed=0', 'end killed=1'))),
            ('hardly a read-back', 'read-backs', dict(ev=swap('copies=2800', 'copies=20'))),
            ('no end line', 'read-backs', dict(ev=edited(lambda l: None if 'end killed' in l else l))),
            ('no recordings after it', 'not checked', dict(after={'draws': 0})),
            ('a list that cannot be checked', 'not checked', dict(after={'why': 'a place with two buckets'})),
            ('never started', 'did not start: not started: the list', dict(ev=[(61, S + 'not started: the list cannot be read')])),
            ('no mark', 'no leg', dict(mk=MK[:4])),
            ('too few items', 'did not act', dict(ev=edited(lambda l: l.replace('left_out=2430.0', 'left_out=900.0'), save=0.2)))):
        r = v(**kw)
        check(r.startswith('INVALID') and want in r, f'{what}: invalid', r)
    r = v(ev=edited(lambda l: l.replace('chains=1120/0', 'chains=1110/0') if 'block i=11 ' in l else l))
    check(r.startswith('GO'), 'a few cascades not drawn in one block are no fault', r)
    r = v(ev=edited(lambda l: l.replace('left_out=2430.0', 'left_out=2000.0'), save=0.9))
    check(r.startswith('GO'), 'fewer items that save enough are a go', r)
    r = v(ev=lines() + [(290, 'EXCEPTION 0xc0000005')])
    check(r.startswith('INVALID') and 'EXCEPTION' in r, 'an exception', r)
    r = v(ev=lines() + [(290, 'EXCEPTION 0xc0000005'), (291, S + 'KILLED: the check: another image')])
    check(r.startswith('KILL'), 'a difference is told before it', r)
    r = v(ev=[(5, 'nothing')])
    check(r.startswith('NO DATA'), 'a round without it', r)

    # the looks in flight
    parked = MK[:1]
    arm, folder = te.recorded()
    log = es.rb.qvlog(arm)
    plain = open(log, encoding='utf-8').read()
    line = [x for x in plain.splitlines() if x.strip()][-1].split(' ', 1)[0]

    def says(s):
        with open(log, 'w', encoding='utf-8') as fh:
            fh.write(plain + (f'\n{line} empty items count: {s}\n' if s else ''))
    says('the write watch stands: objects (usage 0, bind 0x8, 64 bytes)')
    fake = es.tool
    with open(os.path.join(folder, es.COUNTER), 'w', encoding='utf-8') as fh:
        fh.write('counter.exe')
    asked = []

    def made(counter, session, mode, path, proven=522, why='', **more):
        asked.append((counter, session, mode))
        open(path, 'wb').write(b'x')
        return {'k': 'list', 'places': 1076, 'proven': proven, 'cams': 32, 'per': PER, 'bad': 0, 'watch': 99, 'why': why, **more}
    es.tool = made
    r = es.early_check(arm, folder)
    check(not r[0] and os.path.isfile(os.path.join(folder, es.LIST)) and asked == [('counter.exe', os.path.join(folder, '20261216_140011'), '--list')], 'first look: the list is made from the parked recordings', r)
    os.remove(os.path.join(folder, es.LIST))
    es.tool = lambda *a: made(*a, proven=0)
    r = es.early_check(arm, folder)
    check('no list' in r[0][0] and not os.path.isfile(os.path.join(folder, es.LIST)), 'a list without a proven place ends the start', r)
    for what, want, more in (('recordings of a chain are missing', 'recordings of chain 0', {'per': {**PER, '0': 3}}), ('a recording cannot be read', 'cannot be read', {'bad': 2}),
                             ('no write watch', 'without the write watch', {'watch': 0})):
        es.tool = lambda *a, m=more: made(*a, **m)
        r = es.early_check(arm, folder)
        check(len(r[0]) == 1 and want in r[0][0] and not os.path.isfile(os.path.join(folder, es.LIST)), f'{what}: no list, the start ends', r)
    es.tool = made
    for s, want in (('the write watch ended: the GPU may write the ground details (usage 0, bind 0x88, 64 bytes)', 'the GPU may write the ground details'),
                    ("recorded without the write watch, no list from it can be used: another hook is in the buffer classes' slots", 'another hook'), ('', 'not seen every table')):
        says(s)
        r = es.early_check(arm, folder)
        check(want in r[0][0] and not os.path.isfile(os.path.join(folder, es.LIST)), 'the guard refuses: the first look says why, makes no list and ends the start', r)
    says('the write watch stands: objects (usage 0, bind 0x8, 64 bytes)')
    es.tool = lambda *a: made(*a, why='one place with two buckets')
    check('two buckets' in es.early_check(arm, folder)[0][0] and not os.path.isfile(os.path.join(folder, es.LIST)), 'a list that cannot be made ends the start')
    os.remove(os.path.join(folder, es.COUNTER))
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = es.main(['--early', '--arm', arm, '--item', 'emptyskip', '--plan', folder])
    check(rc == 3 and 'the look failed' in out.getvalue(), 'a look that breaks ends the start: without a list nothing is measured', out.getvalue())
    es.tool = fake
    c = es.tool(sys.executable, '-I', '-c', 'x')
    check('the counter ended' in c['why'], 'a counter that says nothing is a reason', c)

    sofar = [x for x in lines() if x[0] < 120]
    r = look(sofar, MK[:3])
    check(not r[0], 'second look: it runs', r)
    r = look([(t, l.replace('left_out=2430.0', 'left_out=2000.0')) for t, l in sofar], MK[:3])
    check(not r[0], 'second look: fewer items than wanted may still be a go, so it goes on', r)
    r = look([(t, l.replace('chains=1120/0/0/0/0/140/0/0', 'chains=980/0/0/0/0/140/0/140') if 'block i=4 ' in l else l) for t, l in sofar], MK[:3])
    check(not r[0] and sum('on=1' in l for _, l in sofar) > 1, 'second look: a chain refused for one block only, while a rewritten block was judged: it goes on', r)
    r = look([(t, l.replace('chains=1120/0/0/0/0/140/0', 'chains=980/0/0/0/0/140/140')) for t, l in sofar], MK[:3])   # 2026-12-21: a report line, no longer a stop
    check(not r[0] and any('REPORT: the proof holds for 7.00 of 8 chains a frame; refused: cell 1.00, block 1.00' in x for x in r[1]), 'second look: a chain refused in every block: reported, the start goes on (fewer items left out only make the gain smaller)', r)
    for what, want, ev in (('not started', 'did not start', [(61, S + 'not started: the list cannot be read')]), ('ended itself', 'ended itself: a mission event', sofar + [(90, S + 'KILLED: a mission event')]),
                           ('the first check hangs', 'not through', [x for x in sofar if 'check done' not in x[1]]),
                           ('a producer never seen', '280 calls in 140 frames refused', [(t, l.replace('left_out=2430.0', 'left_out=900.0').replace('missed=0', 'missed=280')) for t, l in sofar]),
                           ('a cut', 'right behind one left out', [(t, l.replace('other=2.0 cut=0', 'other=2.0 cut=1') if 'on=1' in l else l) for t, l in sofar]),
                           ('a flat shadow not compared', '3 flat shadow calls of 4', [(t, None if 'call=10 ' in l else l) for t, l in sofar if 'call=10 ' not in l]),
                           ('a view where nothing was left out', '3 G-buffer views of 4', [(t, l.replace('left_out=280', 'left_out=0') if 'call=1 ' in l else l) for t, l in sofar]),
                           ('a cascade where nothing was left out', 'left out in c2', [(t, l.replace('left_out=280', 'left_out=0') if 'pass=c2 ' in l else l) for t, l in sofar]),
                           ('699 items', '700 needed', [(t, l.replace('left_out=2430.0', 'left_out=699.0')) for t, l in sofar]),
                           ('no item left out', 'items left out a frame', [(t, l.replace('left_out=2430.0', 'left_out=0.0')) for t, l in sofar])):
        r = look(ev, MK[:3])
        check(any(want in x for x in r[0]), f'second look: {what}: the start ends', r)
    print(f'{fails} failed')
    sys.exit(1 if fails else 0)
