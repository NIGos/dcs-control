"""Synthetic test of readout_keysmoke.py: one start with the seven keys in turn, in the observers' own line formats, each question broken once.
The lines of the two flights of 2026-12-15 that gave nothing are in it as they were (census without lists, trees with 81 % lost).
No flight, no DCS.  py -3 -I test_readout_keysmoke.py [--real]   (--real: also the two logs of those flights, when they are on this PC)"""
import datetime as dt
import json
import os
import re
import subprocess
import sys
import tempfile
import types

os.environ['DCSC_EXIT_SYSTEM'] = '0'
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_keysmoke as ks      # noqa: E402
import test_readout_towncensus as ttc   # noqa: E402
import test_readout_scope as tsc        # noqa: E402

tth = types.SimpleNamespace(__file__=__file__)          # that test runs when imported: only its window() is wanted
with open(os.path.join(HERE, 'test_readout_thold.py'), encoding='utf-8') as fh_:
    exec(compile(fh_.read().split('\ndef flight(')[0], 'test_readout_thold.py', 'exec'), tth.__dict__)

fails = 0
W, D, F, N = ks.W, ks.D, ks.F, ks.N
DAY = dt.datetime(2026, 12, 15, 14)
ORDER = ['ccull', 'tprefetch', 'thold', 'plean', 'tcull', 'scope', 'tupd', 'own']
ON = {'ccull': 35, 'tprefetch': 35, 'thold': 40, 'plean': 15, 'tcull': 35, 'scope': 45, 'tupd': 35, 'own': 200}
TU = ('terrain update vis: sec=10.1 frames=37 calls=1.00 objects=19527 samples=18.0 marked=8200 after=9100 ms=0.351 ours_warm_ms=0.060 same=37 differ=0 left=0',
      'terrain update ref: files=3.00 objects=3400 samples=15.0 pairs=51000 records=900 filters=12 own_test=0 cull=0.0 ms=0.640 walk_ms=0.040 same=111 differ=0 left=0',
      'terrain update veh: frames=37 calls=1200.0 repeats=700.0 repeat_pct=58.3 ms=0.290 repeat_ms=0.160 net_ms=0.139 differ=0 odd=0 full=0 other_threads=0.0',
      'terrain update threads: vis_rt=600 vis_other=0 ref_rt=1800 ref_other=0 clear_rt=0 clear_other=601 on_rt=0 on_other=4 off_rt=0 off_other=2 free_rt=0 free_other=0',
      'terrain update race: in_update=2400 other_path=0 no_group=0 group_open=0 unread=0 overlap_bits=0 overlap_files=0 compared=37 links_changed=0 lists_changed=0 late_checked=36 late_marks=0',
      'terrain update race verdict: open: too few compared frames')
TU_OK = 'terrain update: self check passed (visibility bits, reference records in order, repeated vehicle positions)'


def check(ok, what, detail=''):
    global fails
    print(('PASS ' if ok else 'FAIL ') + what + ('' if ok else '\n' + str(detail)[:1800]))
    fails += not ok


CC = ('compute cull total: v=1 sec=30.0 frames=1800 qv_frames=1790 heavy_frames=20 timed_heavy=1 cost_heavy_ms=0.0100 cost_ms=0.0090 cost_max_ms=0.0200 calls=300 coverage_pct=91.20 '
      'deep_windows=27 deep_lost=1 windows=3580 other_pass=0 taken=0 taken_by=0/0/0/0 lost=0 repairs=0 stale=0 stand_down=0 unseen_pct=0.00 deep_lost_pct=3.70 owners=1/0/0 checks=55 bad_b0=0 bad_srv=0 bad_ib=0')
CV = 'compute cull total view: view={} windows=1790 surf=120.0 surf_tris=2000000 foreign=3.0 foreign_run=2 waste_tris=-1 deep_unmatched_tris_pct=1.00 late_tris_pct=0.00'
CP = ('compute cull total pool: patches=300 pool_mb=60.0 out_mb=80.0 max_mb=140.0 new_per_s=1.20 filled_per_s=1.20 fill_tris_per_frame=0 died_per_s=0.10 evicted=0 refused=0 notice_fail=0 '
      'vb_reads=14 vb_changed=0 vb_too_big=0 vb_other_usage=0')
TC = ('tree cull total: v=1 sec=33.4 dcs_frames=1000 frames=971 tree_frames=969 timed_frames=60 cost_ms=0.0100 read_ms=0.001465 cost_max_ms=0.0233 timed_draws=2040 recognised_pct=92.0000 '
      'state_off_pct=0.00000 served_per_pass=2.0000 trees_min=336724.1 samples=900 lost_pct=0.300 counted_pct=100.00 bad_count=0 bad_args=0 bucket_changed=0 asks=30 full=0 other_pass=1944 no_target=0')
TD = 'tree cull: depth state at a tree draw: depth 1 write 1 func 7, stencil 0 read ff write ff ref 0, fail/depth fail/pass/func front 1/1/1/8 back 1/1/1/8 -> as assumed'
PL = 'payload lean: PayloadLean=1 (hook counts per thread on, material check prefetch on, G-buffer observer early leave on, recorder event calls on)'


def span(t, steps=1300.0, asked=1290.0, lost=0, obs='-', fault=0, on=1, items=1300.0):
    return (t, f'terrain span: on={on} ahead=16 sec=5.0 frames=300 calls=8.00 items={items:.1f} span_ms=1.2000 steps={steps:.1f} asked={asked:.1f} lost={lost} hook_ns=2.50 observer={obs} fault={fault}')


def lines_of(key, n):
    """[(seconds after the key is switched on, line)] of a healthy instrument."""
    if key == 'ccull':
        ls = [(1, 'compute cull: observer on (lines every 5 s; nothing is drawn differently; timer floor 0.2 ns, forwarded call 1.0 ns; pool cap 192 MB)')]
        for t in range(7, n, 6):
            ls += [(t, CC), (t, CV.format(0)), (t, CV.format(1)), (t, CP)]
        return ls + [(n + 1, 'compute cull: observer off')]
    if key == 'tprefetch':
        return [(1, 'terrain prefetch: on=1 ahead=16 timed=1 (hook 2.50 ns an item)')] + [span(t) for t in range(6, n, 5)] + [(n + 1, 'terrain prefetch: off')]
    if key == 'thold':
        return [(1, 'terrain hold: on, measure only, same frame, six slots (one frame in 64 captured whole, timer read 6.4 ns, a hook in a timed item 5.0 ns)')] + \
               [(t, l) for t in range(6, n, 5) for l in tth.window(1)] + [(n + 1, 'terrain hold: off')]
    if key == 'plean':
        return [(1, PL), (n + 1, PL.replace('PayloadLean=1', 'PayloadLean=0').replace(' on', ' off'))]
    if key == 'tcull':
        return [(1, 'tree cull: observer on (lines every 5 s; nothing is drawn differently; timer floor 0.2 ns)'), (2, TD)] + [(t, TC) for t in range(7, n, 6)] + [(n + 1, 'tree cull: observer off')]
    if key == 'tupd':
        return [(1, 'terrain update: on (of 16 frames 1 compared, 2 timed, 1 for vehicle positions; lines every 10 s)'), (12.5, TU_OK)] + \
               [(t, l) for t in (12, 23, 34) for l in TU] + [(n + 1, 'terrain update: off')]
    if key == 'scope':
        ws = [(t, l) for t in range(11, n, 11) for l in tsc.window(bad='' if t > 11 else 'fewer than 500 items seen in both frames of a pair')]
        return [(1, 'terrain items: on (every 10 s; empty count every 64 frames)'), (1, 'terrain scope: on, measure only (2 frames in 64 read, 1 in 4 timed)')] + ws + [(n + 1, 'terrain items: off')]
    return [(0.5, 'own census: not installed: no pass seen yet (retried every 10 s)'), (11, 'own census: on, measure only, eleven slots (clock 6.4 ns, a counted item 5.8 ns)'), (19, ttc.PASSED)] + \
           [(t, l) for t in range(19, n, 8) for l in patches(ttc.window(1 if t < 100 else 2, sec=8.0, ev=dict(frees=1068 if t == 43 else 0)))] + [(n + 1, 'own census: off')]


def start(edit=None, keys=ORDER, stop=None, exit_note=True, rj=None, dcs=(), dark=None):
    """A round with one start. edit {key: f(lines) -> lines}; stop (key, seconds): the flight ends there; dark: the key after which DCS draws no more."""
    run = os.path.join(tempfile.mkdtemp(prefix='keysmoke-'), '20261215-1400')
    d = os.path.join(run, 'rig', 'keysmoke_ks_1215-1400_off')
    os.makedirs(d)
    ev, mk, t, end, black = [], [], 60.0, None, None
    for k in keys:
        n = ON[k]
        mk += [(t, f'smoke {k} on'), (t + n, f'smoke {k} off')]
        ls = lines_of(k, n)
        ev += [(t + s, l) for s, l in ((edit or {}).get(k) or (lambda x: x))(ls)]
        if stop and stop[0] == k:
            end = t + stop[1]
        if dark == k:
            black = t + n
        t += n + 6
    mk.append((t, 'end'))
    ev += [(float(s), f'perf: fps={0 if black and s > black else 60:.1f} ft p50/p95=16.7/18.0 ms render-thread busy=90% gpu util=60%') for s in range(20, int(t) + 10, 2)]
    if end:
        ev, mk = [x for x in ev if x[0] <= end], [x for x in mk if x[0] <= end]

    def at(s):
        return DAY + dt.timedelta(seconds=s)
    with open(os.path.join(d, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
        fh.write(''.join(f'{at(s).strftime("%H:%M:%S.%f")[:12]} {l}\n' for s, l in sorted(ev, key=lambda x: x[0])))
    with open(os.path.join(d, 'marks.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('time\tqpc\tlabel\n' + ''.join(f'{at(s).isoformat()}\t{int(s * 1e7)}\t{l}\n' for s, l in mk))
    with open(os.path.join(d, 'run.json'), 'w', encoding='utf-8') as fh:
        json.dump({'run': os.path.basename(d), 'started': at(-100).isoformat(), 'fly': at(0).isoformat(), **(rj or {})}, fh)
    with open(os.path.join(d, 'dcs.log'), 'w', encoding='utf-8') as fh:
        for s, l in dcs:
            fh.write(f'{at(s).astimezone(dt.timezone.utc).strftime("%Y-%m-%d %H:%M:%S.%f")[:23]} {l}\n')
        fh.write('=== Log closed.\n')
    if exit_note:
        with open(os.path.join(run, 'rig', 'steps.log'), 'w', encoding='utf-8') as fh:
            fh.write(f'{at(t + 5).strftime("%Y-%m-%d %H:%M:%S")} {os.path.basename(d)} closing DCS\n{at(t + 30).strftime("%Y-%m-%d %H:%M:%S")} {os.path.basename(d)} DCS closed normally\n')
    return run


def sub(*pairs):
    """Every line changed by the (regex, text) pairs."""
    def f(ls):
        for rx, to in pairs:
            assert any(re.search(rx, l) for _, l in ls), rx
            ls = [(t, re.sub(rx, to, l)) for t, l in ls]
        return ls
    return f


def without(rx):
    return lambda ls: [(t, l) for t, l in ls if not re.search(rx, l)]


def only(key, want, what, edit, why='', **kw):
    """The edit moves this key's verdict and no other's."""
    r = ks.judge(start({key: edit}, **kw), ORDER)
    rest = {k: v for k, v in r['keys'].items() if k != key}
    check(r['keys'][key] == want and why in '; '.join(r['why'][key]) and set(rest.values()) == {W}, f'{key}: {what} -> {want}', json.dumps(r, indent=1, default=str))


def patches(ls):
    """A census window in which 1 of the G-buffer's own items a frame and view is a patch; the window of readout_towncensus's test has none."""
    out = []
    for l in ls:
        if ' group=gbuffer ' in l and ' cls=' in l:
            n, why = ([int(v) for v in re.search(k + r'=([\d/]+)', l).group(1).split('/')] for k in (' n', ' why'))
            d = 120 if ' cls=patch ' in l else -120
            if d > 0 or why[0] > 120:
                n[3] += d
                why[0] += d
            l = re.sub(r' n=[\d/]+', ' n=' + ttc.j(n), re.sub(r' why=[\d/]+', ' why=' + ttc.j(why), l))
        out.append(l)
    return out


def synthetic():
    r = ks.judge(start())
    check(list(r['keys'].items()) == [(k, W) for k in ORDER], 'eight healthy instruments: all WORKS', json.dumps(r, indent=1, default=str))
    # 1: the install
    for k, rx in (('ccull', 'compute cull'), ('tprefetch', 'terrain'), ('thold', 'terrain hold'), ('plean', 'payload lean'), ('tcull', 'tree cull'), ('tupd', 'terrain update'), ('own', 'own census')):
        only(k, D, 'silent', without(rx), 'not installed')
    only('thold', D, 'refused', lambda ls: [(1, 'terrain hold: not installed: a vtable slot is hooked by another part (retried every 10 s)')], 'hooked by another part')
    # 2: what it reads
    only('ccull', D, 'no whole pass', sub((r'deep_windows=\d+', 'deep_windows=0')), 'deep_windows=0')
    only('ccull', D, 'passes unseen', sub((r'unseen_pct=[\d.]+', 'unseen_pct=2.50')), 'unseen_pct=2.5')
    only('ccull', D, 'a state noted wrong', sub((r'bad_srv=0', 'bad_srv=3')), 'bad_srv=3')
    only('ccull', D, 'a buffer rewritten', sub((r'vb_changed=0', 'vb_changed=1')), 'vb_changed=1')
    only('ccull', D, 'no lines', without('total'), 'no total line')
    only('ccull', D, 'one view only', without('view=1'), 'view 1: no line')
    only('tprefetch', D, 'items not followed', sub((r'steps=[\d.]+', 'steps=900.0')), 'it followed 69')
    only('tprefetch', D, 'nothing asked for', sub((r'asked=[\d.]+', 'asked=0.0')), 'nothing asked')
    r = ks.judge(start({'tprefetch': sub((r'lost=0', 'lost=24'), (r'steps=[\d.]+', 'steps=1291.0'))}), ORDER)
    check(r['keys']['tprefetch'] == W and 'lost in 144 of 14400 calls (1.00 %), 0.69 % of the items not read ahead' in r['read']['tprefetch'], 'tprefetch: its place lost now and then: said, within the flight\'s limit', r['read'])
    r = ks.judge(start({'tprefetch': sub((r'lost=0', 'lost=1200'), (r'steps=[\d.]+', 'steps=780.0'))}), ORDER)
    check(r['keys']['tprefetch'] == D and '40.00 % of the items not read ahead' in r['read']['tprefetch'], 'tprefetch: lost after the first loop in half of the calls: mended first', r['read'])
    only('tprefetch', D, 'an observer on its hook', sub((r'observer=-', 'observer=hold')), 'another observer')
    only('tprefetch', D, 'no items', sub((r'items=[\d.]+', 'items=0.0'), (r'steps=[\d.]+', 'steps=0.0')), 'no items')
    only('tprefetch', D, 'one line', lambda ls: ls[:1] + ls[3:4] + ls[-1:], '1 whole lines')
    only('thold', D, 'frames dropped', lambda ls: ls[:1] + [(t, l) for t in range(6, 40, 5) for l in tth.window(1, dropped=30)] + ls[-1:], 'recorded frames dropped')
    only('thold', D, 'a line missing', lambda ls: [x for i, x in enumerate(ls) if i != 90], 'lines missing')
    only('thold', D, 'no window', without('block='), '0 whole windows')
    only('plean', D, 'a part stays off', sub(('material check prefetch on', 'material check prefetch off')), '3 of 4')
    only('tcull', D, 'the flight of 2026-12-15', sub((r'lost_pct=[\d.]+', 'lost_pct=81.732'), (r'recognised_pct=[\d.]+', 'recognised_pct=0.0000'), (r'state_off_pct=[\d.]+', 'state_off_pct=100.00000'),
                                                   (r'-> as assumed', '-> NOT as assumed')), 'lost_pct=81.732')
    only('tupd', D, 'no verdict of its self check', without('self check'), 'self check did not pass')
    only('tupd', D, 'DCS had to be left out', sub((r'same=37 differ=0 left=0', 'same=30 differ=0 left=7')), 'visibility: left=7')
    only('tupd', D, 'no reference object recorded', sub((r'records=\d+', 'records=0')), 'records=0')
    only('tupd', D, 'a vehicle call of another form', sub((r'odd=0', 'odd=4')), 'odd=4')
    only('tupd', D, 'a line missing', without('update veh'), 'no line of veh')
    only('tupd', D, 'no call came from the update', sub((r'in_update=\d+', 'in_update=0')), 'threads: in_update=0')
    only('tupd', D, 'the group of tasks not readable', sub((r'unread=0', 'unread=9')), 'threads: unread=9')
    only('tupd', D, 'no check for late marks', sub((r'late_checked=\d+', 'late_checked=0')), 'late_checked=0')
    only('tupd', D, 'no race line', without('update race: '), 'no line of race')
    r = ks.judge(start({'tupd': lambda ls: sub((r'overlap_files=0', 'overlap_files=3'), (r'verdict: open: .*', 'verdict: HIT: the reference files: two threads inside at once'))(ls) +
                        [(13, 'terrain update race sign: first in frame 812 on thread 77 (render thread 5)')]}), ORDER)
    check(r['keys']['tupd'] == W and any('tupd: ' in x and 'HIT: the reference files' in x for x in r['findings']) and any('frame 812' in x for x in r['findings']), 'tupd: a race seen: the instrument works, the race is a finding', r['findings'])
    only('tupd', F, 'its self check failed', lambda ls: [x for x in ls if x[0] < 13 and 'passed' not in x[1]] + [(12.6, 'terrain update: self check FAILED: instance visibility differs; taken out until the key is set again')], 'self check FAILED')
    r = ks.judge(start(), ORDER)
    check('58.3 % repeats, 0.139 ms net (not judged)' in r['read']['tupd'], 'tupd: the three figures are said', r['read'])
    only('scope', D, 'the last window fails its self check', sub((r'instrument=OK', 'instrument=FAIL (no distant tree)')), 'no distant tree')
    only('scope', D, 'self check lines without counts', lambda ls: [x for x in ls if not re.search('terrain scope( empty| order|: sec)', x[1])], 'wanted 2')
    only('scope', D, 'no total', without('empty total'), 'no total')
    only('scope', D, 'no order rows', without('terrain scope order'), '0 of 5 order rows')
    only('scope', D, 'no tree rows', without('terrain scope trees'), 'trees is missing')
    only('scope', D, 'one column fourteen times', sub((r'empty: col=\w+', 'empty: col=c0')), 'twice')
    only('scope', D, 'a full buffer', sub((r'over=0', 'over=3')), 'over=3')
    only('scope', F, 'still leaving', sub(('terrain items: off$', 'terrain items: off; waiting for a hook to leave')), 'off')
    only('own', D, 'an older payload', sub((r' free_other=\d+ free_inloop=\d+', '')), 'older payload')
    only('scope', D, 'one window only', lambda ls: [x for x in ls if x[0] < 20 or x[0] > 45], 'wanted 2')
    only('scope', D, 'refused', lambda ls: [(1, 'terrain items: not installed: the terrain item slots are watched by own terrain census (retried every 10 s)'), (46, 'terrain items: off')], 'watched by')
    only('scope', F, 'never goes out', without('terrain items: off'), 'off')
    only('tcull', D, 'only a state not as assumed', sub((r'-> as assumed', '-> NOT as assumed')), 'depth state not as assumed')
    only('tcull', D, 'no pass', lambda ls: ls[:1] + [(12, 'tree cull: no pass reached the observer (the distant trees\' own draw hook is out: TreesByLimit, a key or the kill switch)')] + ls[-1:], 'no pass')
    only('own', D, 'the flight of 2026-12-15', sub((r'listed=\d+', 'listed=0'), (r' lost=0', ' lost=37')), '37 events lost')
    only('own', D, 'a list that could not be read', sub((r'badlists=\d+', 'badlists=2')), '2 item lists that could not be read')
    only('own', D, 'its self check failed', lambda ls: ls[:-1] + [(60, 'own census: SELF CHECK FAILED, stopped: 40 of 40 calls'), ls[-1]], 'SELF CHECK FAILED')
    only('own', D, 'every patch is refused', lambda ls: ls[:2] + [(19, ttc.PASSED)] + [(t, l) for t in range(19, 200, 8) for l in ttc.window(1 if t < 100 else 2, sec=8.0, ev=dict(frees=1068 if t == 43 else 0))] + ls[-1:], 'no patch among')
    only('own', D, 'its self check never passed', without('self check passed'), 'its self check never passed')
    only('own', D, 'empty lists, nothing lost', sub((r'listed=\d+', 'listed=0')), 'no items in the lists')
    only('own', D, 'no object freed at the restart', sub((r'frees=1068', 'frees=0')), 'no object freed')
    only('own', D, 'freed only on the camera\'s trips', lambda ls: [(t, l.replace('frees=0', 'frees=9') if t > 100 else l.replace('frees=1068', 'frees=0')) for t, l in ls], 'no object freed')
    geo = lambda ls: [x for t in sorted({t for t, _ in ls}) for x in ([y for y in ls if y[0] == t] if t != 163 else [(t, l) for l in patches(ttc.window(2, sec=8.0, none=[0, 0, 0, 1, 0, 0], ev=dict(frees=0)))])]   # noqa: E731
    r = ks.judge(start({'own': geo}), ORDER)
    check(r['keys']['own'] == W and len(r['findings']) == 2 and '1 x geometry' in r['findings'][0], 'own: a geometry that changed with no event: WORKS and a finding', json.dumps([r['keys'], r['why'], r['findings']]))
    only('own', D, 'no window', without(r'own census( \w+)?:? ?(block|row|cell|looks|events|end)'), 'no window')
    # 3: the uninstall, faults
    for k in ORDER:
        only(k, F, 'no off line', lambda ls: ls[:-1], 'not uninstalled')
    only('thold', F, 'a hook stays', lambda ls: ls[:-1] + [(41, 'terrain hold: waiting for a hook to leave')], 'waiting for a hook')
    only('own', D, 'its slot taken', lambda ls: ls[:-1] + [(199, 'own census: a slot was taken by another part: out'), ls[-1]], 'a slot was taken')
    only('own', F, 'a hook did not leave', lambda ls: ls + [(202, 'own census: a hook did not leave; its state is kept')], 'did not leave')
    only('tprefetch', F, 'a read failed', lambda ls: ls + [(20, 'terrain prefetch: a read failed; off for this session')], 'a read failed')
    only('ccull', F, 'a fault', lambda ls: ls + [(20, 'compute cull: a fault in the observer: off for this session')], 'a fault')
    only('plean', F, 'a recorder latched off', lambda ls: ls + [(9, '  verify: differences found or a fault -> recorder NOT SAFE, latched off for this session')], 'NOT SAFE')
    # an off line of another key is not this one's
    r = ks.judge(start({'thold': lambda ls: ls[:-1] + [(39, 'terrain prefetch: off')]}), ORDER)
    check(r['keys']['thold'] == F, 'another key\'s off line does not count', r)
    t_thold = 60 + 35 + 6 + 35 + 6
    r = ks.judge(start(dcs=[(t_thold + 12, 'ERROR   EDCORE (Main): # C0000005 ACCESS VIOLATION at 00007FF8 00:00000000')]), ORDER)
    check(r['keys']['thold'] == F and [v for k, v in r['keys'].items() if k != 'thold'] == [W] * 7, 'an access violation in dcs.log belongs to the key that was on', json.dumps(r, default=str))
    r = ks.judge(start(dark='own'), ORDER)
    check(r['keys']['own'] == F, 'no picture after the last key', json.dumps(r, default=str))
    # the flight as a whole
    r = ks.judge(start(stop=('thold', 20)), ORDER)
    check([r['keys'][k] for k in ORDER] == [W, W, N, N, N, N, N, N], 'cut short without a crash: the rest NO DATA', json.dumps(r, default=str))
    r = ks.judge(start(stop=('thold', 20), rj={'exitKilled': True}), ORDER)
    check([r['keys'][k] for k in ORDER] == [F, F, F, N, N, N, N, N], 'DCS killed: every key that had been on is a FAULT', json.dumps(r, default=str))
    r = ks.judge(start(exit_note=False), ORDER)
    check(set(r['keys'].values()) == {N}, 'an exit nobody saw: no WORKS', json.dumps(r, default=str))
    r = ks.judge(start(keys=ORDER[:4]), ORDER)
    check([r['keys'][k] for k in ORDER] == [W] * 4 + [N] * 4, 'a key that was asked for and not flown: NO DATA', json.dumps(r, default=str))
    # the limits are those of the keys' own flights
    for spec, rules, pre in (('ccull_observer', ks.CCULL + ks.CCULL_POOL, ''), ('tcull_observer', ks.TCULL, 'f1_')):
        s = json.load(open(os.path.join(HERE, 'specs', spec + '.json'), encoding='utf-8'))
        theirs = {re.search(r'\\b(\w+)=\(', x['regex']).group(1): x['value'] for x in s['preconditions'] + s['assertions'] if x.get('kind') == 'value' and not x.get('report') and x['id'].startswith(pre)}
        for name, lo, hi in rules:
            v = theirs.get(name)
            if v and lo != '>0':
                check((v.get('ge', v.get('eq')), v.get('le', v.get('eq'))) == (lo, hi), f'{spec}: {name} has the flight\'s own limit', (v, lo, hi))
    # the program itself
    for what, run in (('an empty round', tempfile.mkdtemp(prefix='keysmoke-')), ('a good one', start())):
        p = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'readout_keysmoke.py'), '--run', run, '--keys', 'ccull,own'], capture_output=True, text=True, timeout=120)
        j = json.load(open(os.path.join(run, 'readout-keysmoke.json'), encoding='utf-8'))
        want = {'ccull': W, 'own': W} if 'good' in what else {'ccull': N, 'own': N}
        check(j['keys'] == want and 'VERDICT keysmoke' in p.stdout, f'{what}: {list(want.values())[0]}', p.stdout + p.stderr)


KEY_TAG = {'own': 'own census: ', 'tcull': 'tree cull: '}


def real():
    """The observers' parts of the two flights, cut at the lines that switched them."""
    runs = os.path.normpath(os.path.join(HERE, '..', '..', '..', '..', '..', '..', 'artifacts', 'motion-study', 'fg-diag', 'runs'))
    for key, rd, arm in (('own', '20261215-1647', 'towncensus_heavy_1215-1652_off'), ('tcull', '20261215-1730', 'tcull-ramp_tcull_1215-1732_off')):
        d = os.path.join(runs, rd, 'rig', arm)
        if not os.path.isdir(d):
            print(f'SKIP the flown log of {key}: not on this PC')
            continue
        tl = ks.rb.timed(d, ks.rb.lines(ks.rb.qvlog(d)))
        on = next(t for t, l in tl if re.search(ks.KEYS[key][1], l))
        s = dt.timedelta(seconds=1)      # 45 s of it, as the smoke would have had it, with the off line that came only at the end of the flight
        tag = KEY_TAG[key]
        tl = [(t, l) for t, l in tl if t <= on + 45 * s or tag not in l] + [(on + 46 * s, f'{tag}{"observer " if key == "tcull" else ""}off')]
        v, why, what = ks.judge_key(key, sorted(tl, key=lambda x: x[0]), [], (on - 11 * s, on + 45 * s, on + 52 * s))
        check(v == D, f'the flown log of {key}: {v}: {"; ".join(why)[:300]} [{what}]', (v, why))


if __name__ == '__main__':
    synthetic()
    if '--real' in sys.argv:
        real()
    print(f'{fails} failed')
    sys.exit(1 if fails else 0)
