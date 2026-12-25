r"""Synthetic test of start_check.py and of readout_block2.stalls_in (no flight): a good start, then one fault at a time.
  py -3 -I test_start_check.py"""
import datetime as dt, json, os, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import early_testlib as et   # noqa: E402
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
import start_check as sc     # noqa: E402

DAY, fails = dt.datetime(2026, 12, 17, 1, 0, 0), 0


def check(ok, what, detail=''):
    global fails
    fails += not ok
    print(('PASS ' if ok else 'FAIL ') + what + ('' if ok else f' | {detail}'))


def at(s):
    return DAY + dt.timedelta(seconds=s)


def start(item='scope', front='DCS', ms=(24.1, 24.4), cpu=2, drop='', load='', holes=()):
    d = tempfile.mkdtemp(prefix='startcheck-')
    w = lambda n, t: open(os.path.join(d, n), 'w', encoding='utf-8').write(t)
    w('run.json', '{}')
    w('marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{at(s).isoformat()}\t0\t{l}\n' for s, l in ((20, 'orbit seq 1 F2'), (50, 'check 1'), (70, 'check 2'))))
    w('foreground.tsv', 'time\tforeground\tforegroundTitle\tdcsForeground\tdcsCentre\tdcsIconic\n' + ''.join(f'{at(s).isoformat()}\t{front}\tx\t{front == "DCS"}\tx\tFalse\n' for s in range(0, 100, 2)))
    w('load.tsv', 'time\tcores\tpid\tprocess\n' + f'{at(60).isoformat()}\t3.10\t1\tDCS\n{at(30).isoformat()}\t5.00\t2\tcl\n{at(60).isoformat()}\t1.10\t3\tTobiiGameHub\n' + load)
    ls = []
    for s in range(0, 100, 2):
        if s not in holes:
            m = ms[0] if s <= 70 else ms[1]
            ls.append((s, f'perf: fps={1000 / m:.1f} ft p50/p95=24.1/28.2 ms render-thread busy=97% gpu util=72% (dcs 66%) verdict=CPU ({2 - cpu} s GPU, {cpu} CPU, 0 capped, 0 mixed of 2) engine=on governor=0'))
        if s % 10 == 5 - 5 and s:
            ls += [(s + .1, 'terrain scope: sec=10.0 read=20')]
    w('DcsQvCull.log', ''.join(f'{at(s):%H:%M:%S}.{int(s % 1 * 1000):03d} {l}\n' for s, l in ls if not (drop and drop in l)))
    et.snap(d, at(90))
    return et.early_run(sc.main, os.path.join(d, 'early'), item)


check(not any(sc.ITEMS[i]['regime'] for i in ('scope', 'owncockpit', 'ccull-heavy')), 'no regime asked of the parts that price CPU time per item')
c, o = start(cpu=0)
check(c == 0 and 'limits in' not in o, 'scope with the GPU limiting: flies on', o)
sc.ITEMS['t'] = dict(sc.ITEMS['scope'], regime='cpu')   # no item asks for a regime today: the check itself, on a planted one
c, o = start('t')
check(c == 0 and 'CPU limits in 100 %' in o and'WARN other programs: TobiiGameHub 1.10 cores' in o, 'a good start; another program is named, no more', o)
for what, kw, want in (('another window in front', dict(front='explorer'), 'DCS in front in 0 %'), ('the two halves apart', dict(ms=(24.1, 26.0)), 'the A/A disagrees: 24.1'),
                       ('the GPU limits', dict(item='t', cpu=0),'the wrong regime: CPU limits in 0 %'), ('an instrument says nothing', dict(drop='terrain scope'), 'no line of an instrument that is on: terrain scope'),
                       ('a compiler beside it', dict(load=f'{at(60).isoformat()}\t0.40\t9\tcl\n'), 'our own work is running: cl 0.40'), ('an item nobody wrote down', dict(item='x'), 'no entry for x')):
    c, o = start(**kw)
    check(c == 3 and o.startswith('EARLY ABORT: start check: ') and want in o, what, f'{c} {o}')
# stock vs all: every lever the flown ini asks for runs
INI = '[D3D]\nChainFast=7\nBillboardVbSpread=256\nTreesByLimit=3\nBillboardPinAtCreation=1\n[Model]\nSrvTailTrim=1\n[Threads]\nWorkerPlacement=2\n'
OK = ['features: 18 of 18 configured on; AllocSlabs=on Prefetch=on', 'chain fast status: on', 'billboard spread status: on', 'billboard spread status: disabled', 'trees by limit: on ([D3D] TreesByLimit=3)', 'srv tail trim: on',
      'threads: worker placement (selective, mode 2)', 'vb pin: load total: 28 billboard-size VBs (720 B IMMUTABLE), 223 pinned to a fast address, 0 fallback', 'parts off: 0x0 (none)']


def lev(lines, ini=INI):
    d = tempfile.mkdtemp(prefix='levers-')
    if ini:
        open(os.path.join(d, 'engine-ini-flown.ini'), 'w', encoding='utf-8').write(ini)
    return sc.levers(d, [(at(i), '01:00:00.000 ' + l) for i, l in enumerate(lines)])


check(lev(OK) == ([], ['levers: 18 of 18 features and 2 parts on']), 'every lever runs', lev(OK))
for what, ls, want in (('one feature idle', ['features: 17 of 18 configured on; AllocSlabs=idle(waiting) Prefetch=on'] + OK[1:], '17 of 18 on: AllocSlabs=idle(waiting)'), ('a part not found', OK + ['chain fast status: off (unknown build: x)'], 'chain fast: off (unknown'),
                       ('no status line', [l for l in OK if 'chain fast' not in l], 'chain fast: no status line'), ('nothing pinned', [l.replace('223', '0') for l in OK], 'billboard pin: nothing pinned'), ('a refused lever', OK + ['resolve: X off: y'], 'resolve: X off'),
                       ('the kill switch', ['features: 0 of 18 configured on; AllocSlabs=off(killswitch)'] + OK[1:], '0 of 18 on'), ('the tree rule silent', [l for l in OK if 'trees by' not in l], 'trees by limit: no')):
    p, _ = lev(ls)
    check(len(p) == 1 and p[0].startswith('levers: ') and want in p[0], 'levers: ' + what, p)
check(lev(['features: 17 of 17 configured on; AllocSlabs=off(ini) Prefetch=on'] + OK[1:])[0] == [], 'a lever the ini leaves out is not asked for')
check('not known' in lev(OK, '')[0][0], 'no flown ini')
check(sc.ITEMS['stockall']['regime'] == 'cpu', 'stock vs all asks for the render thread to limit')
c, o = start('rampfg', ms=(24.1, 30.0), drop='terrain')
check(c == 0, 'adaptive frame generation: no A/A, nothing to read yet', o)

# a start from the main menu (early.menu_start, part of what every early check looks at)
CMD, MENU, LOAD = 'x APP (Main): Command line: "C:\\DCS.exe"', 'x DcsQvCull (Main): rig menu: load C:\\a.miz (run)', 'x Dispatcher (Main): loadMission C:\\a.miz'
GOOD = dict(menuStart=True, menuUp='a', menuLoadSent='b')
for what, rj, log, want in (('from the menu', GOOD, [CMD, MENU, LOAD], ''), ('an ordinary start: nothing to say', {}, [CMD + ' --mission "C:\\a.miz"', LOAD], None),
                            ('--mission all the same', GOOD, [CMD + ' --mission "C:\\a.miz"', MENU, LOAD], 'started with --mission'),
                            ('a mission before the menu was asked', GOOD, [CMD, LOAD, MENU], 'not loaded from the menu'), ('no load line of the menu', GOOD, [CMD, LOAD], 'not loaded from the menu'),
                            ('no times', dict(menuStart=True), [CMD, MENU, LOAD], 'no time for the menu')):
    d = tempfile.mkdtemp(prefix='menustart-')
    with open(os.path.join(d, 'run.json'), 'w', encoding='utf-8') as fh:
        json.dump(rj, fh)
    with open(os.path.join(d, 'dcs.log'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(log))
    p, i = sc.early.menu_start(d)
    check((p, i) == ([], []) if want is None else (not p and len(i) == 1) if not want else len(p) == 1 and want in p[0], 'menu start: ' + what, (p, i))

# a stand-still: the window that holds it drops out, its neighbours stay
d = tempfile.mkdtemp(prefix='stall-')
json.dump({'hitches': [{'seen': at(107).isoformat(), 'goesOnAfterSec': 6.5, 'why': 'newest perf line 7 s old (more than 3 x PerfIntervalSec = 6 s)', 'longest': 'x'}]}, open(os.path.join(d, 'run.json'), 'w'))
win = [(at(s), at(s + 39)) for s in (60, 100, 140)]
check([bool(rb2.dirty([], a, z, d)) for a, z in win] == [False, True, False] and 'DCS stood still 14 s at 01:01:40' in ' '.join(rb2.dirty([], *win[1], d)), 'the pair of a stand-still drops out', [rb2.dirty([], a, z, d) for a, z in win])
check(rb2.stalls_in(tempfile.mkdtemp(), *win[0]) == [], 'no run.json: nothing said')
print(f'{fails} failed')
sys.exit(1 if fails else 0)
