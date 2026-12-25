"""Made-up logs for readout_memcount.py and readout_ringmem.py: right ones and wrong ones. py -3 -I test_readout_memring.py"""
import copy, os, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_memcount as mc
import readout_ringmem as rm

fails = 0


def check(what, got, want):
    global fails
    ok = got.startswith(want) if isinstance(got, str) else got == want
    fails += not ok
    print(('PASS ' if ok else 'FAIL ') + what + ('' if ok else f': {got!r}, wanted {want!r}'))


# --- counters
def res(kind='texture', fmt=77, slices=4, stride=0, mb=256.0, tiles=4096, scans=5, always=2048, first='', last='', writes=40, written=10, unseen=0, lost=0):
    return dict(kind=kind, format=str(fmt), slices=str(slices), stride=str(stride), mb=str(mb), tiles=str(tiles), scans=str(scans), zero_always=str(always),
                zero_always_mb=str(always / 16), zero_first_by_slice=first, zero_last_by_slice=last, writes=str(writes), tiles_written=str(written), unseen=str(unseen), most_tiles_a_frame='4', most_calls_a_frame='2', written_by='GraphicsCore.dll', watched='1', unexplained=str(lost))


spot = lambda n: res(fmt=56, slices=10, mb=80, tiles=1280, always=128 * n, first=' '.join(['128'] * n + ['0'] * (10 - n)), last=' '.join(['128'] * n + ['0'] * (10 - n)))
good = [res(), res('buffer', 0, 1, 32, 512, 8192, 5, 4096), spot(8)]
hdr = [(1500, 0, 0, 3), (1400, 0, 0, 0)]
v = mc.judge([good, good], [0, 0], hdr)
for k, w in (('E1', 'WATCH PASSED'), ('E2', 'SAVING YES, COST OPEN'), ('E7', 'SAVING YES'), ('K2', 'RULE HOLDS')):
    check(f'counters, good: {k}', v[k][0], w)
less = [res(always=100), res('buffer', 0, 1, 32, 512, 8192, 5, 10), spot(2)]
v = mc.judge([good, less], [0, 0], [(1500, 0, 0, 0), (1500, 1, 40, 0)])
for k, w in (('E1', 'NO-GO'), ('E2', 'NO-GO'), ('E7', 'OPEN'), ('K2', 'NO-GO')):
    check(f'counters, second window poor: {k}', v[k][0], w)
check('counters, a write past the hooks', mc.judge([good, [res(unseen=1), spot(8)]], [0, 0], hdr)['E1'][0], 'NO-GO: writes past')
check('counters, nothing written', mc.judge([[res(writes=0)]] * 2, [0, 0], hdr)['E1'][0], 'OPEN')
check('counters, spot maps zero but cleared', mc.judge([[dict(spot(10), tiles_written='1280')]] * 2, [0, 0], hdr)['E7'][0], 'OPEN')
check('counters, five slices written', mc.judge([[dict(spot(10), tiles_written='640')]] * 2, [0, 0], hdr)['E7'][0], 'SAVING YES')
ok = [('0', '0', '1', '0')]
check('counters, watched from creation', mc.judge([good, good], [0, 0], hdr, ok)['E1'][0], 'WATCH PASSED, loading')
check('counters, no watch', mc.judge([good, good], [0, 0], hdr)['E1'][0], 'WATCH PASSED in flight, LOADING OPEN')
check('counters, a gap', mc.judge([good, good], [0, 0], hdr, [('0', '0', '1', '2')])['E1'][0], 'WATCH PASSED, loading included, WITH GAPS')
check('counters, a late watch', mc.judge([good, good], [0, 0], hdr, [('0', '0', '0', '0')])['E1'][0], 'WATCH PASSED in flight, LOADING OPEN')
check('counters, data nobody wrote', mc.judge([[res(lost=1)]] * 2, [0, 0], hdr, ok)['E1'][0], 'NO-GO: writes past')
m = mc.WATCH.search('terrain tiles watch: #2 8192x8192 x12 fmt 77 alive, content at creation 0, write watch in then 1, gaps since 0; tiles written 5 of 9,')
check('counters, the watch line', m and m.groups(), ('2', '0', '1', '0'))
old = [{k: x for k, x in r.items() if k != 'unseen'} for r in good]
check('counters, the old counter', mc.judge([old, old], [0, 0], hdr)['E1'][0], 'INVALID')
check('counters, a window missing', mc.judge([good, None], [0], hdr)['E1'][0], 'INVALID')
check('counters, recorder on', mc.judge([good, good], [0, 5000], hdr)['E1'][0], 'INVALID')
check('counters, too few scans', mc.judge([[res(scans=2)]] * 2, [0, 0], hdr)['E1'][0], 'NO DATA')
check('counters, no spot maps', mc.judge([[res()]] * 2, [0, 0], hdr)['E7'][0], 'NO DATA')
check('counters, few pictures', mc.judge([good, good], [0, 0], [(1500, 0, 0, 0), (10, 0, 0, 0)])['K2'][0], 'NO DATA')
check('counters, no pictures', mc.judge([good, good], [0, 0], [])['K2'][0], 'NO DATA')
m = mc.HDR.search("gap: hdr: 1500 pictures compared with Far depth's second copy after xrEndFrame, 0 differ (0 texels), not compared 2")
check('counters, the hdr line', m and m.groups(), ('1500', '0', '0', '2'))
m = mc.LISTS.search('gap: zero: 40 resources of 32 MB and above, 5000 MB read, never used 700 MB; 200 scans, 3 not readable, results lost 0, command lists executed 0 (their draws are not seen)')
check('counters, the summary line', m and m.group(1), '0')


# --- starts, as text through the log reader
def log(what, key, live=(3000, 2500), fps=30.0, why=None, lost=0, waited=0, refused=0, unwritten=0, cut=0):
    n, out = 0, []

    def ev(ms, op, r=0, a=0, b=0, c=0, ph='I'):
        nonlocal n
        n += 1
        out.append((ms, f'seq={n} ms={ms:.3f} tid=1 phase={ph} op={op} result={r} dur_us=0 a={a} b={b} c={c}\n'))
    if key:
        ev(1000, 'foveated_mode', 11 if what == 'j3' else 12, 1)
    if why:
        ev(1000, 'foveated_mode', 12, 0, 0, why)
    ends = (120000, 240000)
    for w, end in enumerate(ends):
        t = end - 100000
        while t < end - cut:
            ev(t, 'app_end_frame', ph='B')
            t += 1000 / fps
        for i in range(9):
            ev(end - 85000 + i * 9000, 'vram_status', 24, 9000, live[w] * 1048576)
            ev(end - 85000 + i * 9000, 'submission_timing', 1, 300, 0)
        for op, r, a, k in (('foveated_mode', 12, 3, lost), ('foveated_mode', 12, 2, waited), ('synthesis_busy', 1, 0, refused), ('presenter_transition', 405, 0, unwritten)):
            for i in range(k):
                ev(end - 50000 + i, op, r, a)
        ev(end, 'live_settings', 237, 1)
        ev(end + 3000, 'live_settings', 237, 0)
    with tempfile.NamedTemporaryFile('w', suffix='.log', delete=False) as fh:
        fh.write(''.join(x for _, x in sorted(out)))
    try:
        return rm.numbers(rm.read_log(fh.name), what)
    finally:
        os.unlink(fh.name)


def four(what, one=None, zero=None):
    a, b = log(what, True, **(one or {})), log(what, False, **(zero or {}))
    return dict(r1a=a, r0a=b, r0b=copy.deepcopy(b), r1b=copy.deepcopy(a))


J3, J7 = dict(live=(1900, 2100)), dict(live=(2920, 2420))
check('j3, good', rm.judge(four('j3', J3), 'j3')[0], 'GO as an option')
check('j7, good', rm.judge(four('j7k4', J7), 'j7k4')[0], 'GO')
check('j3, too little saved', rm.judge(four('j3', dict(live=(2800, 2400))), 'j3')[0], 'NOT RESOLVED')
s = four('j7k4', J7); s['r1b'] = log('j7k4', True, live=(2990, 2420))
check('j7, saved in one order only', rm.judge(s, 'j7k4')[0], 'NOT RESOLVED')
check('j7, key never engaged', rm.judge(four('j7k4', J7) | dict(r1a=log('j7k4', False, why=3)), 'j7k4')[0], 'INVALID')
check('j7, key at work at 0', rm.judge(four('j7k4', J7) | dict(r0a=log('j7k4', True)), 'j7k4')[0], 'INVALID')
check('j7, frames lost', rm.judge(four('j7k4', J7 | dict(lost=2)), 'j7k4')[0], 'NO-GO')
check('j7, DCS waited', rm.judge(four('j7k4', J7 | dict(waited=9)), 'j7k4')[0], 'NO-GO')
check('j3, more refused', rm.judge(four('j3', J3 | dict(refused=30)), 'j3')[0], 'NO-GO')
check('j3, more unwritten', rm.judge(four('j3', J3 | dict(unwritten=60)), 'j3')[0], 'NO-GO')
check('j3, another cadence', rm.judge(four('j3', J3 | dict(fps=22.0)), 'j3')[0], 'INVALID')
check('j3, a short window', rm.judge(four('j3', J3 | dict(cut=20000)), 'j3')[0], 'INVALID')
check('j3, a start missing', rm.judge(four('j3', J3) | dict(r0b=None), 'j3')[0], 'INVALID')
print(f'{fails} failed')
sys.exit(1 if fails else 0)
