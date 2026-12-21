"""Tests of readout_scope.py with made-up rounds and one fault planted at a time. py -3 -I test_readout_scope.py"""
import datetime as dt
import hashlib
import json
import os
import re
import struct
import sys
import tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_scope as rs      # noqa: E402
import test_readout_keysmoke as tks     # noqa: E402
import test_readout_towncensus as ttc   # noqa: E402

fails = 0
DAY = dt.datetime(2026, 12, 16, 14)


def check(ok, what, detail=''):
    global fails
    print(('PASS ' if ok else 'FAIL ') + what + ('' if ok else '\n' + str(detail)[:1500]))
    fails += not ok


def window(hook='in', empty_ms=0.63, refilled=90, pair=9000, trees_ms=0.6, kinds=None, bad='', frames=150):
    """The log lines of one window; empty_ms, refilled and pair are its totals. kinds {pass: 7 numbers}."""
    k = {p: (kinds or {}).get(p, [0, 0, 900, 0, 0, 0, 0]) for p in rs.PASSES}
    one = round(empty_ms / 9, 4)
    out = [f'terrain scope: sec=10.0 read=18 lost=0 timed={frames} cut=0 nodraw=0 twice=0 cleared=0 late=0 blank=0 breaks=0 over=0']
    out += [f'terrain scope empty: col={c} items_f=200.0 empty_f=80.0 pair_n=2500 pair_empty={pair // 9} refilled={refilled // 9} long_n=2500 long_empty=1000 long_refilled=20 '
            f'empty_us=0.900 filled_us=1.100 unknown=0 empty_ms={one:.4f}' for c in rs.COLS]
    out.append(f'terrain scope empty total: empty_ms={one * 9:.4f} pair_empty={pair // 9 * 9} refilled={refilled // 9 * 9}')
    out += [f'terrain scope trees: hook={hook} group={g} frames={frames} trees_f=200.0 trees_us=1.000 trees_ms={trees_ms / 3:.4f} others_f=900.0 others_us=1.000 others_ms=0.9000' for g in rs.GROUPS]
    out += [f'terrain scope order: col={p} draws={"/".join(map(str, k[p]))} patches=0/0/50/0/0/0/0' for p in rs.PASSES]
    out += [f'terrain scope shader: group={g} cls=inst kind={w} n=40 vs=0a0b0c0d ps=01020304 func=7 write=1 stencil=0 targets=0x0 blend=0x0 uav=0'
            for g, p in (('cascades', 'c0'), ('flat', 'flat')) for w, i in (('ties', 5), ('fixed', 6)) if k[p][i]]
    return out + ['terrain scope self: instrument=' + (f'FAIL ({bad})' if bad else 'OK')]


def flight(specs=(('in', 1, {}), ('out', 1, {}), ('in', 2, {}), ('out', 2, {})), edit=None, stop=None, extra=(), census=None, exit_how='DCS closed normally', front=None):
    """A round: one start with a 70 s block per spec (hook, n, window arguments). edit(lines) changes [(second, line)]. census: the windows of its own start."""
    run = os.path.join(tempfile.mkdtemp(prefix='scope-'), '20261216-1400')
    ev, mk, t = [(5, 'terrain scope: on, measure only (2 frames in 64 read, 1 in 4 timed)')], [], 10.0
    for hook, n, kw in specs:
        mk += [(t, f'scope {hook} {n} on'), (t + 70, f'scope {hook} {n} off')]
        ev += [(t + s, l) for s in range(6, 70, 11) for l in window(**{'hook': hook, **kw})]        # the first window began before the block's settling
        t += 76
    ev += list(extra)
    if edit:
        ev = edit(ev)
    if stop:
        ev, mk = [x for x in ev if x[0] <= stop], [x for x in mk if x[0] <= stop]
    put(run, 'scope_germany_1216-1400_off', sorted(ev, key=lambda x: x[0]), mk, exit_how)
    if front:      # front(second) -> the program in front
        with open(os.path.join(run, 'rig', 'scope_germany_1216-1400_off', 'foreground.tsv'), 'w', encoding='utf-8') as fh:
            fh.write('time\tforeground\tdcsForeground\n' + ''.join(f'{(DAY + dt.timedelta(seconds=s)).isoformat()}\t{front(s)}\t{front(s) == "DCS"}\n' for s in range(0, int(t), 2)))
    if census:
        for i, ws in enumerate(census):
            put(run, f'towncensus_{("heavy", "move")[i]}_1216-150{i}_off', [(1, 'own census: on, measure only, eleven slots'), (2, ttc.PASSED)] + [(10 + 10 * k, l) for k, w in enumerate(ws) for l in w], [], exit_how)
    return run


def from_plan(path, edit=None):
    """The round a filled scenario would give: its own marks, waits and live keys; a window every 10 s while the counters are on, the hook where the key has it."""
    arm = json.load(open(path, encoding='utf-8'))['arms'][0]
    run, ev, mk, t, key = os.path.join(tempfile.mkdtemp(prefix='scope-'), '20261216-1400'), [], [], 0.0, {}
    for s in arm['schedule']:
        if s['do'] == 'engineini':
            key.update(s['set'])
        elif s['do'] == 'mark':
            mk.append((t, s['label']))
        elif s['do'] == 'wait':
            for x in range(int(t), int(t + s['seconds'])):
                if x % 10 == 3 and key.get('TerrainItems') == key.get('TerrainItemsScope') == '1':
                    ev += [(x + 0.5, l) for l in window('out' if key.get('BillboardVbSpread') == '0' else 'in')]
            t += s['seconds']
    put(run, f'scope_{arm["name"]}_1216-1400_off', edit(ev) if edit else ev, mk, 'DCS closed normally')
    return run


def put(run, name, ev, mk, exit_how):
    d = os.path.join(run, 'rig', name)
    os.makedirs(d)

    def at(s):
        return DAY + dt.timedelta(seconds=s)
    with open(os.path.join(d, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
        fh.write(''.join(f'{at(s).strftime("%H:%M:%S.%f")[:12]} {l}\n' for s, l in ev))
    with open(os.path.join(d, 'marks.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('time\tqpc\tlabel\n' + ''.join(f'{at(s).isoformat()}\t{int(s * 1e7)}\t{l}\n' for s, l in mk))
    with open(os.path.join(d, 'run.json'), 'w', encoding='utf-8') as fh:
        json.dump({'run': name, 'started': at(-100).isoformat(), 'fly': at(0).isoformat()}, fh)
    with open(os.path.join(d, 'dcs.log'), 'w', encoding='utf-8') as fh:
        fh.write('=== Log closed.\n')
    end = max([s for s, _ in ev] or [0])
    with open(os.path.join(run, 'rig', 'steps.log'), 'a', encoding='utf-8') as fh:
        fh.write(f'{at(end + 5).strftime("%Y-%m-%d %H:%M:%S")} {name} closing DCS\n{at(end + 30).strftime("%Y-%m-%d %H:%M:%S")} {name} {exit_how}\n')


def both(**kw):
    return (('in', 1, kw), ('out', 1, kw), ('in', 2, kw), ('out', 2, kw))


def I(**kw):
    return (('in', 1, kw), ('in', 2, kw))


def O(**kw):
    return (('out', 1, kw), ('out', 2, kw))


def dxbc(shex):
    """A container with one other part before the code."""
    a, b = b'STAT' + struct.pack('<I', 4) + b'abcd', b'SHEX' + struct.pack('<I', len(shex)) + shex
    return b'DXBC' + bytes(20) + struct.pack('<II', 40 + len(a) + len(b), 2) + struct.pack('<II', 40, 40 + len(a)) + a + b


def sub(rx, to, since=0, until=1e9, count=None):
    def f(ev):
        n, out = 0, []
        for s, l in ev:
            if since <= s <= until and re.search(rx, l) and (count is None or n < count):
                l, n = re.sub(rx, to, l), n + 1
            out.append((s, l))
        assert n, rx
        return out
    return f


def drop(rx, since=0, until=1e9):
    return lambda ev: [(s, l) for s, l in ev if not (since <= s <= until and re.search(rx, l))]


def says(what, key, word, why='', census_run=None, **kw):
    r = rs.judge(flight(**kw), census_run)
    v = r['verdicts'][key]
    check(v[0] == word and why in v[1], f'{what} -> {word}', json.dumps(r, indent=1, default=str))
    return r


def cens(restart=None, trips=None, b1=None, turns=None, missions=1):
    """The two starts of the census flight: cockpit, restart (block 0), cockpit; then twelve trips of the camera (600 s) and the turns."""
    e, no = dict(frees=600), dict(frees=0)
    mid = [re.sub('missions=0', f'missions={missions}', l) for l in ttc.window(0, sec=60, ev=restart or e)]
    return [[ttc.window(1, sec=150, ev=b1 or no), ttc.window(1, last=1, ev=no), mid, ttc.window(2, sec=150, ev=no)],
            [ttc.window(3, sec=600, ev=trips or e), ttc.window(3, sec=320, ev=turns or no)]]


def main():
    r = says('a healthy flight', 'empty', 'DESIGN THE SMALL PROOF', '0.630 ms', census=cens())
    check(all(not b['bad'] and b['windows'] == 4 for b in r['blocks']) and len(r['blocks']) == 4, 'four blocks, four used windows each: not the one that began before the settling, nor one past the end', r['blocks'])
    check(r['verdicts']['trees'][0] == 'OWN CLASS' and r['verdicts']['frees'][0] == 'NONE SEEN' and all(r['verdicts'][f'order {p}'] == ('WORTH DESIGNING', '100.0% far; patches 800 far') for p in rs.PASSES),
          'its other verdicts', r['verdicts'])

    # empty items
    says('0.29 ms', 'empty', 'CLOSED HERE', specs=both(empty_ms=0.29))
    says('0.40 ms', 'empty', 'OPEN', specs=both(empty_ms=0.40))
    says('the lower block decides', 'empty', 'OPEN', '0.396', specs=(('in', 1, dict(empty_ms=0.9)), ('in', 2, dict(empty_ms=0.9)), *O(empty_ms=0.396)))
    says('21 % filled again in one block', 'empty', 'OPEN', '21', specs=(*I(), ('out', 1, {}), ('out', 2, dict(refilled=1899))))
    says('20 % filled again', 'empty', 'DESIGN THE SMALL PROOF', specs=both(refilled=1800))
    says('three valid blocks', 'empty', 'NO ANSWER', '3 valid blocks, no A/A', specs=(*I(), ('out', 1, {})))
    says('no empty item seen twice', 'empty', 'NO ANSWER', 'seen twice', specs=both(pair=0, refilled=0))

    # blocks and windows
    says('one block cut by the end of the flight', 'empty', 'NO ANSWER', '3 valid', specs=both(), stop=270)
    says('two of four self checks failed', 'empty', 'NO ANSWER', specs=both(), edit=sub('instrument=OK', 'instrument=FAIL (no distant tree)', 20, 50, 2))
    says('a window without its end', 'empty', 'NO ANSWER', specs=both(), edit=drop('scope self', 30, 40))
    says('a column missing', 'empty', 'NO ANSWER', specs=both(), edit=drop('empty: col=c3', 30, 40))
    says('a column twice', 'empty', 'NO ANSWER', specs=both(), edit=sub('empty: col=c3', 'empty: col=c2', 30, 40))
    says('a number missing', 'empty', 'NO ANSWER', specs=both(), edit=sub(r' unknown=\d+', '', 30, 40))
    says('a total that is not the sum', 'empty', 'NO ANSWER', specs=both(), edit=sub(r'total: empty_ms=[\d.]+', 'total: empty_ms=0.9000', 30, 40))
    says('a column that is no number', 'empty', 'NO ANSWER', specs=both(), edit=sub(r'(col=c3 .*)empty_ms=[\d.]+', r'\1empty_ms=nan', 30, 40))
    says('a count under 0', 'empty', 'NO ANSWER', '3 valid', specs=both(), edit=sub('col=c0 draws=0/0/', 'col=c0 draws=-9/0/', 30, 40))
    says('the rows of the other state of the hook missing', 'empty', 'NO ANSWER', specs=both(), edit=sub('timed=150', 'timed=170', 30, 40))
    says('a payload without the count of a full buffer', 'empty', 'NO ANSWER', specs=both(), edit=sub(' over=0', ''))
    says('too few windows', 'empty', 'NO ANSWER', specs=both(), edit=drop('terrain scope', 30, 80))
    says('the hook was in although the mark says out', 'trees', 'NO ANSWER', 'no valid block', specs=both(), edit=sub('hook=out', 'hook=in'))
    says('an exception in the log', 'empty', 'INVALID', 'EXCEPTION', extra=[(100, 'terrain items: EXCEPTION 0xc0000005')])
    says('the rig killed DCS', 'order c0', 'INVALID', 'did not end well', exit_how='DCS did not close in 90 s: killed')
    says('an empty round', 'empty', 'NO ANSWER', 'no start', specs=())

    short = rs.read_block(('in', '1', DAY, DAY + dt.timedelta(seconds=59)), [], [])
    inside = rs.read_block(('in', '1', DAY, DAY + dt.timedelta(seconds=90)), [], [], [DAY, DAY + dt.timedelta(seconds=30)])
    check(all('too short' in b['bad'][0] for b in (short, inside)), 'a block of 59 s, or with another one begun inside it, is not used', (short, inside))

    # the flat shadows' items, drawn four times a frame (real lines: smoke flight 20261216-1002)
    v = 'terrain items view: group={} inst_drawn={} inst_empty_items_pct={}'
    four = ['terrain items: sec=10.0 frames=150 read=18'] + [v.format(f'gbuffer view={i}(x)', 3600, 40.0) for i in range(4)] + [
        v.format('cascades view=0(all)', 14400, 40.0), v.format('flat view=0(all)', 14400, 50.0)]

    def flat4(rows=four, twice=10800, more=lambda l: l):
        def f(ev):
            out = []
            for s, l in ev:
                if 'terrain scope: sec=' in l:
                    out += [(s, x) for x in rows]
                l = l.replace('twice=0', f'twice={twice}').replace('instrument=OK', rs.TWICE)
                out.append((s, more(l)))
            return out
        return f
    r = says('flat shadows drawn four times', 'empty', 'DESIGN THE SMALL PROOF', '0.920 ms', specs=both(), edit=flat4())      # 0.63 - 0.07 + 400 x 0.9 us
    says('the same, a count that the log rounds', 'empty', 'DESIGN THE SMALL PROOF', specs=both(),
         edit=flat4([x.replace('cascades view=0(all) inst_drawn=14400', 'cascades view=0(all) inst_drawn=14403') for x in four]))
    for what, kw in (('one G-buffer view repeats as well', dict(rows=[x.replace('3600', '3618') for x in four])), ('a cascade repeats', dict(rows=[x.replace('cascades view=0(all) inst_drawn=14400', 'cascades view=0(all) inst_drawn=14500') for x in four])),
                     ('a repeat that is not in the flat column', dict(twice=10900)), ('without the lines of TerrainItems', dict(rows=[])),
                     ('a frame that came late', dict(more=lambda l: l.replace('late=0', 'late=1'))), ('a shader that is not named', dict(more=lambda l: l.replace('col=flat draws=0/0/900/0/0/0/0', 'col=flat draws=0/0/900/0/0/0/9')))):
        says(what, 'empty', 'NO ANSWER', specs=both(), edit=flat4(**kw))

    # A/A and the front
    says('0.55 ms, but the in blocks are 0.1 apart', 'empty', 'OPEN', 'A/A 0.100', specs=(('in', 1, dict(empty_ms=0.549)), ('in', 2, dict(empty_ms=0.6489)), *O(empty_ms=0.549)))
    says('0.25 ms, but the out blocks are 0.1 apart', 'empty', 'OPEN', specs=(*I(empty_ms=0.45), ('out', 1, dict(empty_ms=0.2502)), ('out', 2, dict(empty_ms=0.3501))))
    says('trees at 0.55, the out blocks 0.1 apart', 'trees', 'OPEN', 'A/A 0.100', specs=(*I(), ('out', 1, dict(trees_ms=0.549)), ('out', 2, dict(trees_ms=0.649))))
    says('one block with the hook out', 'trees', 'NO ANSWER', 'no A/A', specs=(*I(), ('out', 1, {})))
    r = says('DCS in front', 'empty', 'DESIGN THE SMALL PROOF', front=lambda s: 'DCS')
    check(any('DCS in front 100 %' in n for n in r['notes']) and r['verdict'].startswith('REPORT: empty DESIGN'), 'the share in front is printed, the verdict in one line', r)
    r = says('another program in front in the second block', 'trees', 'NO ANSWER', front=lambda s: 'Other' if 100 < s < 120 else 'DCS')
    check('DCS not in front' in r['blocks'][1]['bad'][0] and not r['blocks'][0]['bad'], 'only that block is not used', r['blocks'])
    check(rs.judge(flight(specs=()))['verdict'].startswith('NO DATA'), 'nothing flown: NO DATA')

    # the shader catalog
    d = tempfile.mkdtemp(prefix='shaders-')
    check(rs.v_shaders(d)[0] == 'NO ANSWER', 'an empty folder')
    keep, rs.FAMILY = rs.FAMILY, {n: hashlib.sha1(n.encode()).hexdigest() for n in ('aaaa', 'bbbb')}
    for n, x in (('1', b'aaaa'), ('2', b'other')):
        with open(os.path.join(d, n + '.dxbc'), 'wb') as fh:
            fh.write(dxbc(x))
    v = rs.v_shaders(d)
    check(v[0] == 'NOT ALL SEEN' and 'not seen: bbbb' in v[1], 'one of two shaders missing', v)
    with open(os.path.join(d, '3.dxbc'), 'wb') as fh:
        fh.write(dxbc(b'bbbb'))
    with open(os.path.join(d, '4.dxbc'), 'wb') as fh:
        fh.write(b'DXBC')
    check(rs.v_shaders(d)[0] == 'SAME', 'both there, a broken file beside them')
    rs.FAMILY = keep

    # trees
    says('0.49 ms with the hook out', 'trees', 'LEFT TO DCS', specs=(*I(trees_ms=0.9), *O(trees_ms=0.49)))
    says('0.51 with the hook out, less with it in', 'trees', 'OWN CLASS', specs=(*I(trees_ms=0.2), *O(trees_ms=0.51)))
    says('no block with the hook out', 'trees', 'NO ANSWER', specs=(('in', 1, {}), ('in', 2, {})))
    says('no block with the hook in', 'trees', 'NO ANSWER', specs=(('out', 1, {}), ('out', 2, {})))

    # order
    k = lambda *v: dict(kinds={'c0': list(v)})
    r = says('89 % far, 11 % fixed', 'order c0', 'CLOSED', '89.0% far', specs=both(**k(0, 0, 890, 0, 0, 0, 110)))
    check(r['verdicts']['order c1'][0] == 'WORTH DESIGNING' and ('cascades', 'inst', 'fixed', '0a0b0c0d', '01020304') in r['blocks'][0]['shaders'], 'the other passes keep their own verdict, the fixed shader is named', r)
    says('95 % free, but of two kinds', 'order c0', 'CLOSED', '50.0%', specs=both(**k(0, 450, 450, 0, 0, 0, 0)))
    says('all ties', 'order c0', 'CLOSED', specs=both(**k(0, 0, 0, 0, 0, 900, 0)))
    says('far in one block, near in the other', 'order c0', 'CLOSED', specs=(*I(), *O(**k(0, 900, 0, 0, 0, 0, 0))))
    says('few draws', 'order c0', 'NO ANSWER', '40 draws', specs=both(**k(0, 0, 10, 0, 0, 0, 0)))

    # the terrain update's counter beside it (Q73)
    def up(word='open: too few compared frames', edit=lambda l: l, passed=tks.TU_OK):
        last = [(300, 'terrain update race verdict: ' + word)]
        return [(12, passed)] + [(t, edit(l)) for t in range(16, 300, 10) for l in tks.TU] + last
    r = says('compared long enough', 'update', 'CLEAR', 'visibility 0.351 ms', extra=up('clear'))
    check(r['verdicts']['empty'][0] == 'DESIGN THE SMALL PROOF' and r['verdict'].startswith('REPORT') and 'update CLEAR' in r['verdict'], 'it leaves the others alone and is in the verdict', r['verdict'])
    says('too few frames', 'update', 'OPEN', extra=up())
    says('one sign, whatever the last word', 'update', "STAYS DCS'S", 'two threads', extra=up('clear', lambda l: l.replace('verdict: open: too few compared frames', 'verdict: HIT: two threads inside')))
    says('something different', 'update', 'NO ANSWER', 'differ=2', extra=up('clear', lambda l: l.replace('same=37 differ=0', 'same=35 differ=2')))
    r = says('its self check failed', 'update', 'NO ANSWER', 'FAILED', extra=up('clear', passed='terrain update: self check FAILED: x; taken out until the key is set again'))
    check(r['verdicts']['trees'][0] == 'OWN CLASS', 'which spoils nothing else', r)
    check('update' not in rs.judge(flight())['verdicts'], 'an older flight without it: no such verdict')

    # freed items
    says('one freed on another thread, few in all', 'frees', 'GUARD STAYS', '1 freed on another', census=cens(dict(frees=10, free_other=1), dict(frees=0)))
    says('one freed inside a loop', 'frees', 'GUARD STAYS', '1 inside', census=cens(trips=dict(frees=600, free_inloop=1)))
    says('both starts count', 'frees', 'NONE SEEN', 'none of 1200', census=cens())
    says('999 freed', 'frees', 'NO ANSWER', '999', census=cens(dict(frees=500), dict(frees=499)))
    says('no mission event in block 0', 'frees', 'NO ANSWER', '0 around the restart', census=cens(missions=0))
    says('only the turns freed some', 'frees', 'NO ANSWER', '0 on the camera', census=cens(trips=dict(frees=0), turns=dict(frees=900)))
    says('a census start cut short', 'frees', 'NO ANSWER', 'move: block 3', census=[cens()[0], cens()[1][:1]])
    says('none around the restart', 'frees', 'NO ANSWER', '0 around the restart', census=cens(dict(frees=0), b1=dict(frees=900)))
    says('none on the trips', 'frees', 'NO ANSWER', '0 on the camera', census=cens(dict(frees=2000), dict(frees=0)))
    says('the start with the trips is missing', 'frees', 'NO ANSWER', 'move: no log', census=cens(dict(frees=2000))[:1])
    says('lost events', 'frees', 'NO ANSWER', 'lost', census=cens(dict(frees=600, lost=1)))
    old = [[[re.sub(r' free_other=\d+ free_inloop=\d+', '', l) for l in w] for w in s] for s in cens()]
    says('an older payload', 'frees', 'NO ANSWER', 'two counts', census=old)
    says('no census', 'frees', 'NO ANSWER', 'no census')
    run = flight(specs=(), census=cens())
    says('the census of another round', 'frees', 'NONE SEEN', census_run=run)
    print(f'{fails} failed')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
