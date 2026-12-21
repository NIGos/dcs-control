"""Synthetic test of readout_towncensus.py (Q64): whole rounds in the line format of terrain_own.h. No flight, no DCS.
py -3 -I test_readout_towncensus.py"""
import json, os, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_towncensus as rt     # noqa: E402

FLOWN = dict(rt.OWN_US)
rt.OWN_US.update(COPIES=0.532, LIVE=0.532, OPEN=0.532)      # the sums below were worked out by hand with this one
rt.PRICE_SESSIONS = 3

fails = 0


def check(ok, what, detail=''):
    global fails
    print(('ok   ' if ok else 'FAIL ') + what + ('' if ok else ' | ' + str(detail)[:400]))
    fails += not ok


def j(v):
    return '/'.join(str(int(x)) for x in v)


def window(block=1, last=0, sec=10.0, items=1360, refused=50, us=0.9, casc_items=300, casc_us=0.8, loop=0.15, fresh=0, foreign=0, none=None, ev=None, looks=9000, away=800,
           item_ns=10.0, span_ns=5.0, shared=0, badlists=0, bufs=(60, 0), turned=None, spikes=0, beside=None, due=0, klass=0):
    """480 frames: 240 idle, 60 span, 60 item, 120 read. `items` per view of the G-buffer (4 views), `us` the true stock price."""
    kinds = (240, 60, 60, 120)
    out = [f'own census: block={block} sec={sec} last={last} frames=480 kinds={j(kinds)} missions=0 spikes={spikes} shared={shared} nested=0 outside=3 full=0 badlists={badlists} bare=0 item_ns={item_ns:.2f} span_ns={span_ns:.2f}']
    empty = 0
    for g in rt.GROUPS:
        for c in range(9):
            if not (g in ('gbuffer', 'flat') and c < 4 or g == 'cascades' and c < 8):
                empty += 1
                continue
            n, ref, u = (items, refused, us) if g == 'gbuffer' and c < 4 else (casc_items, 10, casc_us) if g == 'cascades' else (200, 10, 0.8)
            fr, fo = (fresh, foreign) if n and g == 'gbuffer' else (0, 0)
            ours = n - ref - fr
            span = (n * u / (1 - loop) + n * span_ns / 1000) * 60
            out.append(f'own census row: block={block} group={g} col={c} calls={j(kinds) if n else "0/0/0/0"} span_us={span:.1f} listed={(n + fo) * 120} foreign={fo * 120} '
                       f'runs={j([0, 0, 0, 0, 0, 120 if n else 0, 0, 0])} in={j([0, 0, 0, 0, 0, ours * 120, 0, 0])}')
            out.append(f'own census cell: block={block} group={g} col={c} cls=patch n=0/0/0/0 our=0 our_us=0.0 left=0 left_us=0.0 why={j([0] * 12)} known=0')
            kl = klass if g == 'gbuffer' else 0                # of `refused`, those DCS's list calls foreign
            why = [ours * 120, 0, kl * 120, (ref - kl) * 120] + [0] * 7 + [fr * 120]
            sp = spikes if g == 'gbuffer' and c == 0 else 0
            t, l = (n - ref) * 60 - sp, ref * 60
            out.append(f'own census cell: block={block} group={g} col={c} cls=inst n=0/{n * 60}/{n * 60}/{n * 120} our={t} our_us={t * (u + item_ns / 1000):.1f} left={l} '
                       f'left_us={l * (u + item_ns / 1000):.1f} why={j(why)} known={ours * 120 if g == "cascades" else 0}')
    none, beside = none or [0] * 6, beside or [0] * 6
    by = [0, 0, 0, 40, 0, 0]
    out.append(f'own census looks: block={block} looks={looks} same={looks - sum(by) - sum(none) - sum(beside)} away={away} by={j(by)} none={j(none)} beside={j(beside)} bufs={j(bufs)} turned={j(turned or [0] * 12)} reads={looks} live=90/0/0/5/1/9000/200 '
               f'of={j([looks] * 7)} tex=30000 due={due}')
    e = dict(frees=4000, kept=60, loads=50, unloads=50, reloads=6, redrawn=2, late=5, un_other=0, un_inloop=0, shaders=2, shaders_seen=1, lost=0, free_other=0, free_inloop=0)
    e.update(ev or {})
    out.append(f'own census events: block={block} ' + ' '.join(f'{k}={v}' for k, v in e.items()))
    for i, n in enumerate(none):
        out += [f'own census no event: block={block} part={rt.PARTS[i]} cls=inst item=0000 shader=0000 at=0xb0 byte=00->ab events=0 ms=20 hold=1/1'] * min(n, 2)
    out.append(f'own census end: block={block} empty={empty} lines={len(out) + 1}')
    return out


def logs(heavy=None, move=None, n1=15, n2=15, n3=92, **kw):
    """The two starts as lists of windows; heavy / move change the arguments of every window of that start."""
    h = [window(1, **{**kw, **(heavy or {})}) for _ in range(n1)] + [window(1, last=1, **kw)] + [window(2, **{**kw, **(heavy or {})}) for _ in range(n2)]
    return h, [window(3, **{**kw, **(move or {})}) for _ in range(n3)]


PASSED = 'own census: self check passed: every list read'


def fly(h, m, edit=None):
    run = tempfile.mkdtemp(prefix='town')
    for arm, ws in (('heavy', h), ('move', m)):
        d = os.path.join(run, 'rig', f'towncensus_{arm}_1215-1300_off')
        os.makedirs(d)
        ls = ['own census: on, measure only, eleven slots (clock 10.0 ns, a counted item 5.0 ns)', PASSED] + [l for w in ws for l in w] + ['own census: off']
        if edit and edit[0] == arm:
            ls = edit[1](ls)
        with open(os.path.join(d, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
            fh.write(''.join(f'13:00:00.000 {l}\n' for l in ls))
    return run


def read(run, *extra):
    sys.stdout, keep = open(os.devnull, 'w'), sys.stdout
    try:
        rt.main(['--run', run, *extra])
    finally:
        sys.stdout.close()
        sys.stdout = keep
    with open(os.path.join(run, 'readout-towncensus.json'), encoding='utf-8') as fh:
        return json.load(fh)


def is_(what, want, run, *extra, casc=None):
    v = read(run, *extra)
    check(v['verdict'] == want or (want.endswith('*') and v['verdict'].startswith(want[:-1])), f'{what} -> {want}', v)
    if casc:
        check(v['cascades'] == casc, f'{what}: cascades {casc}', v)
    return v


def main():
    # The arithmetic, by hand: 4 x 1360 items, 4 x 50 left, 0.95 us: 5240 * 0.965 * 0.418 - (200 + 183.4) * 0.24 = 2022 us
    v = is_('0.95 us, 3.7 % left', 'PROTOTYPE', fly(*logs(us=0.95)), casc='ADD')
    check('net 2.02 ms' in v['lines'][0] and '(3.7 %)' in v['lines'][0] and 'stock 0.950 us' in v['lines'][0], 'the numbers, the clock taken off', v['lines'])
    # cascades, 8 x 300, 8 x 10 left, 0.8 us, our 0.457: 2320 * 0.965 * 0.343 - (80 + 81.2) * 0.24 = 729 us
    check(any('cascades, block 1' in l and 'net 0.73 ms' in l for l in v['lines']), 'the cascades have their own price', v['lines'])
    # set: G-buffer 5240 * 0.965 * (0.95 - 0.532) - 383.4 * 0.24 - 70 = 1952; flat 4 x 200, 4 x 10 left, 0.8: 760 * 0.965 * 0.343 - (40 + 26.6) * 0.24 = 236
    check(any('net 2.92 ms = G-buffer 1.95 + cascades 0.73 + flat shadow 0.24; over' in l and '8640 items' in l for l in v['lines']), 'the set of three', v['lines'])
    check(any('set of three' in l and 'UNDER' in l for l in read(fly(*logs(us=0.55)))['lines']), 'the set of three under its line')
    v = is_('cascades worth it, the G-buffer not: never alone', 'CLOSED', fly(*logs(us=0.74, away=1)), casc='ADD')
    v = read(fly(*logs(us=0.95, foreign=50, klass=50)))
    check('200 left' in v['lines'][0], 'an item of another class is left once, not twice', v['lines'][0])
    v = read(fly(*logs(us=0.95, foreign=50, klass=0)))
    check('400 left' in v['lines'][0], 'one that never reaches the hook comes on top', v['lines'][0])
    is_('more swaps due than items read', 'INVALID', fly(*logs(us=0.95, due=9001)))
    is_('0.74 us', 'CLOSED', fly(*logs(us=0.74)))
    is_('0.80 us', 'PARKED', fly(*logs(us=0.80)))
    is_('one block cheaper: the lower one counts', 'CLOSED', fly([window(1, us=0.95)] * 15 + [window(2, us=0.74)] * 15, logs(us=0.95)[1]))
    rt.PRICE_SESSIONS = 2
    v = is_('two price sessions: near a limit it is open', 'OPEN', fly(*logs(us=0.85)))
    check(any('PROTOTYPE at our own price' in l and 'PARKED at as much more' in l for l in v['lines']), 'and it says between what', v['lines'])
    is_('near the lower limit too', 'OPEN', fly(*logs(us=0.74)))
    is_('two price sessions, far from a limit', 'PROTOTYPE', fly(*logs(us=0.95)))
    is_('and far below', 'CLOSED', fly(*logs(us=0.60)))
    rt.PRICE_SESSIONS = 3
    is_('half of the items refused', 'CLOSED', fly(*logs(us=0.95, refused=680)))
    is_('as many of another class', 'PARKED', fly(*logs(us=0.95, foreign=700)))
    a, b = read(fly(*logs(us=0.95, fresh=400))), read(fly(*logs(us=0.95, refused=450)))
    check('600 left' in a['lines'][0] and '1800 left' in b['lines'][0], 'new items are counted per frame, not per read frame', (a['lines'][0], b['lines'][0]))
    is_('cascades dear enough but few', 'PROTOTYPE', fly(*logs(us=0.95, casc_items=150)), casc='CLOSED')
    is_('one texture in four waits for its swap', 'PARKED', fly(*logs(us=0.95, due=2250)))
    is_('a change next to a reload', 'NO VERDICT (values 1 changed next*', fly(logs(us=0.95)[0], logs(us=0.95)[1][:91] + [window(3, beside=[0, 0, 0, 0, 1, 0])]))
    is_('an item that was ours has another kind of texture', 'NO VERDICT (texclass: 1 items*', fly(logs(us=0.95)[0], logs(us=0.95)[1][:91] + [window(3, turned=[0] * 8 + [1] + [0] * 3)]))
    is_('one that is on the layer list now', 'PROTOTYPE', fly(*logs(us=0.95, turned=[0, 9] + [0] * 8 + [9, 0])))
    is_('cascades at 0.72 us', 'PROTOTYPE', fly(*logs(us=0.95, casc_us=0.72, casc_items=3000)), casc='CLOSED')

    for i, p in enumerate(rt.PARTS):
        n = [0] * 6
        n[i] = 1
        h, m = logs(us=0.95)
        m[40] = window(3, none=n)
        is_(f'one change of {p} with no event', f'KILL ({p} 1 changed*', fly(h, m), casc='KILL')
    h, m = logs(us=0.95)
    h[15] = window(1, last=1, none=[1, 0, 0, 0, 0, 0])
    is_('the same in a window of two blocks', 'KILL*', fly(h, m))
    is_('the same when the round is otherwise invalid', 'KILL*', fly(h, m[:3]))

    few = {'looks': dict(looks=100), 'away': dict(away=1), 'reloads': dict(ev=dict(reloads=0)), 'redrawn': dict(ev=dict(redrawn=0)), 'kept': dict(ev=dict(kept=0))}
    for k, kw in few.items():
        if k == 'looks':
            kw = dict(looks=100, away=1)
        v = is_(f'too few: {k}', 'NO VERDICT*', fly(*logs(us=0.95, **kw)))
        check(rt.WORDS[k] in v['verdict'], f'and {k} is named', v['verdict'])
    is_('no shader reload', 'PROTOTYPE (shader reload not seen)', fly(*logs(us=0.95, ev=dict(shaders_seen=0))))
    is_('too small and few events: closed all the same', 'CLOSED', fly(*logs(us=0.74, away=1)))

    is_('lost events', 'INVALID', fly(*logs(us=0.95, move=dict(ev=dict(lost=1)))))
    is_('a list that could not be read', 'INVALID', fly(*logs(us=0.95, move=dict(badlists=1))))
    is_('another buffer and nothing told of it: read live, no verdict', 'PROTOTYPE', fly(*logs(us=0.95, bufs=(60, 7))))
    check(0.3 < FLOWN['COPIES'] <= FLOWN['LIVE'] == FLOWN['OPEN'] < 0.8, 'the bench\'s own prices are in', FLOWN)
    keep = dict(rt.OWN_US)
    rt.OWN_US.update(COPIES=0.5, LIVE=0.6, OPEN=0.6)
    said = lambda v: [l for l in v['lines'] if l.startswith('buffers: ')][0]
    a, b, c = (read(fly(*logs(us=0.95, bufs=x))) for x in ((60, 0), (60, 1), (0, 0)))
    check('COPIES' in said(a) and '0.5 us' in said(a) and 'LIVE' in said(b) and '0.6 us' in said(b) and 'OPEN' in said(c) and 'buffer changes' in said(c), 'the flight decides between copies and the live read', [said(x) for x in (a, b, c)])
    net = lambda v: float(v['lines'][0].split('net ')[1].split()[0])
    check(net(a) > net(b) + 0.3 and net(b) == net(c), 'and the net takes the price of that design', [net(x) for x in (a, b, c)])
    rt.OWN_US.update(keep)
    is_('the prefetch on the hook', 'INVALID', fly(*logs(us=0.95, heavy=dict(shared=4))))
    is_('a short block', 'INVALID', fly(*logs(us=0.95, n2=11)))
    is_('a missing start', 'INVALID', fly(logs(us=0.95)[0], []))
    is_('loop over 40 % of the span', 'INVALID', fly(*logs(us=0.95, loop=0.45)))
    is_('loop under 0', 'INVALID', fly(*logs(us=0.95, loop=-0.1)))
    is_('spikes are part of the sum', 'PROTOTYPE', fly(*logs(us=0.95, spikes=7)))

    # the camera of each leg: cockpit, outside, and no file
    d = tempfile.mkdtemp(prefix='townc')
    check(rt.camera_report(d) == ['camera, heavy ' + w + ': cannot be told' for w in ('block 1', 'block 2', 'stack capture')], 'camera without a file')
    arm = os.path.join(d, 'rig', 'towncensus_heavy_1216-0221_off')
    os.makedirs(arm)
    row = lambda model, mode, dist, leg: '\t'.join(['1', str(model), '1', mode, '', '0', '9', str(dist), '0', '190', '247', '0', str(leg)])
    with open(os.path.join(arm, 'orbit.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('real\tmodel\tseq\tmode\tcmdAz\tcamAz\tcamEl\tcamDist\tlookAz\townHdg\townAlt\townSpeed\tleg\n' + '\n'.join(
            [row(5, 'off', 82, 1), row(20, 'off', 82, 1), row(40, 'off', 5.3, 1), row(5, 'off', 5.3, 2), row(40, 'off', 40.5, 2), row(41, 'setpos', 5, 2), row(36, 'off', 5.3, 3), row(40, 'off', 40.5, 3)]) + '\n')
    c = rt.camera_report(d)
    check(c[0].endswith('in the cockpit') and 'OUTSIDE the aircraft in 100 %' in c[1] and 'in 50 %' in c[2], 'camera of each leg', str(c))

    def drop(word, skip=40):
        def f(ls):
            k = [i for i, l in enumerate(ls) if word in l][skip]
            return ls[:k] + ls[k + 1:]
        return f

    def sub(word, a, b):
        def f(ls):
            k = [i for i, l in enumerate(ls) if word in l and a in l][0]
            return ls[:k] + [ls[k].replace(a, b, 1)] + ls[k + 1:]
        return f
    h, m = logs(us=0.95)
    stop = 'own census: SELF CHECK FAILED, stopped: 40 of 40 calls'
    is_('never through its self check', 'INVALID', fly(h, m, ('heavy', lambda ls: [l for l in ls if l != PASSED])))
    is_('stopped by its self check', 'INVALID', fly(h, m, ('move', lambda ls: ls + [stop])))
    for what, e in (('a row lost', drop('census row:')), ('a cell lost', drop('census cell:')), ('the looks lost', drop('census looks:', 4)), ('the events lost', drop('census events:', 4)),
                    ('an end lost', drop('census end:', 4)), ('a head lost', drop('census: block=', 4)), ('the log cut off', lambda ls: ls[:-30]),
                    ('a wrong number of lines', sub('census end', 'lines=52', 'lines=51')), ('reasons that do not add up', sub('census cell', 'why=157200', 'why=157201')),
                    ('runs that do not add up', sub('census row', '/157200/', '/157199/')), ('frames that do not add up', sub('census: block', 'frames=480', 'frames=481')),
                    ('timed items that do not add up', sub('census cell', 'our=78600', 'our=78599')), ('an empty row too many', sub('census end', 'empty=56', 'empty=57')), ('a group it does not know', sub('census row', 'group=flat', 'group=flut')), ('a torn line', sub('census row', 'listed=', 'lis')),
                    ('a change hidden from the sum', sub('census looks', 'by=0/0/0/40/0/0', 'by=0/0/0/39/0/0')), ('a line of another block', sub('census row', 'block=1', 'block=2'))):
        is_(what, 'INVALID', fly(h, m, ('heavy', e)))

    first = fly(*logs(us=0.95, away=300))
    is_('few after an absence', 'NO VERDICT*', fly(*logs(us=0.95, away=150)))
    is_('two rounds together', 'PROTOTYPE', fly(*logs(us=0.95, away=150)), '--first', fly(*logs(us=0.95, away=150)))
    check(read(first)['totals']['away'] == 300 * 123, 'the totals take every window', read(first)['totals'])
    md = open(os.path.join(first, 'readout-towncensus.md'), encoding='utf-8').read()
    check(all(x in md for x in ('### heavy, block 2', '### move, block 3', 'live field', '128+', 'predicate', '| flat | 4.0 |', 'loop ms')), 'the report has the tables', md[:300])
    check('| patch | 0 | 0 | - |' in md and 'told of 900, nothing of 0' in md and 'inside a terrain loop 0' in md, 'the report has the buffers and the kinds of item', md[:300])

    # the tree packing by window: a switch inside the second window, out in the third; another day after midnight
    sec = lambda b, at: f'{at} own census: block={b} sec=10.0 last=0 x=1'
    on, st, bk = ('trees by limit: on ([D3D] TreesByLimit=3): judged', 'trees by limit: render thread 26.2 ms, GPU 24.1 ms -> distant trees stock (spread and packing off: the render thread limits)',
                  'trees by limit: render thread 24.1 ms -> distant trees back on (the GPU limits)')
    ls = ['23:59:00.000 billboard pack status: on', '23:59:01.000 ' + on, sec(1, '23:59:30.000'), '23:59:35.000 ' + st, sec(1, '23:59:40.000'), sec(1, '23:59:50.000'), '23:59:55.000 ' + bk, sec(2, '00:00:10.000'),
          '00:00:20.000 own census: off', '00:00:30.000 x']
    states = lambda x: ([s for _, _, s in rt.tree_states(x)[0]], rt.tree_states(x)[1])
    check(states(ls) == (['in', 'changed', 'out', 'in'], 'in'), 'tree packing: in, changed, out, in again past midnight', states(ls))
    check(states([l for l in ls if 'trees by' not in l])[0] == ['cannot be told'] * 4, 'tree packing: no line of the rule: cannot be told', states([l for l in ls if 'trees by' not in l]))
    check(states(ls[1:])[0][0] == 'not ready', 'tree packing: the packing never came on', states(ls[1:]))
    check(states([ls[0], '23:59:01.000 trees by limit: off ([D3D] TreesByLimit=0): the distant', *ls[2:3]])[0] == ['in'], 'tree packing: the rule off means always in')
    v = read(first)
    check(v['verdict'] == 'PROTOTYPE' and 'tree packing, heavy block 1: cannot be told in 15 windows' in v['lines'], 'a log without the lines: the verdict stays and says so', v)

    import early
    for what, ws, want, said in (('census in', [window(1)], 0, PASSED), ('not in', None, 3, ''), ('answer known early', [window(1, none=[0, 0, 0, 1, 0, 0])], 3, PASSED),
                                 ('stopped by its self check', [window(1)], 3, stop), ('no window passed yet', [window(1)], 3, '')):
        d = tempfile.mkdtemp(prefix='towne')
        with open(os.path.join(d, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
            fh.write('own census: not installed: no pass seen yet\n' if ws is None else '\n'.join(['own census: on, measure only, eleven slots'] + [l for w in ws for l in w] + [said]))
        sys.stdout, keep = open(os.devnull, 'w'), sys.stdout
        try:
            rc = rt.main(['--early', '--arm', d, '--item', 'towncensus', '--arm-name', 'heavy'])
        except SystemExit as e:
            rc = e.code
        finally:
            sys.stdout.close()
            sys.stdout = keep
        check(rc == want, f'early: {what} -> exit {want}', rc)
    print(f'{fails} failed')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
