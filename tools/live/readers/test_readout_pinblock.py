"""Synthetic test of readout_pinblock.py (no flight), on test_readout_vbgate.py's fake starts.   py -3 -I test_readout_pinblock.py"""
import contextlib, io, json, os, re, shutil, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
src = open(os.path.join(HERE, 'test_readout_vbgate.py'), encoding='utf-8').read()
T = {'__file__': os.path.join(HERE, 'test_readout_vbgate.py'), '__name__': 'fakes'}
exec(compile(src[:src.index('\n# ------------------------------------------------------------------------------------------------ line formats')], 'fakes', 'exec'), T)
import readout_pinblock as pb  # noqa: E402

T['L_ON'] = T['L_ON'].replace('TreesByLimit=1', 'TreesByLimit=3')
T0, ts = T['T0'], T['ts']
fails = passes = 0
HOOK = 'vb pin: CreateBuffer hook in at payload start, mode 1 (DCS\'s creates are only noted)'
GAP = '; a mission began before it: the spread keeps its hook this session'
PREP = ('vb pin: places prepared outside a mission load: 8192 fast ones free for DCS, 8191 slow ones parked (16383 made, 72.40 ms on the render thread, '
        'first query 0.810 ms); a load begun before the payload (DCS started with a mission) is not known here')


THREAD = "vb pin: threads: places prepared on 4711, addresses last checked on 4711, DCS's render passes on 4711: same thread yes; 0 change(s) so far"


def load(seen, fast, slow=0, pend=0, oth=40, end='needed by the packing (BillboardPack)'):
    return (f'vb pin: load total: {seen} billboard-size VBs (720 B IMMUTABLE), {fast} pinned to a fast address, {slow} fallback (no fast address {slow}, '
            f'probe failed 0); {pend} not checked yet, 0 on another device; {oth} other buffers of 513-768 B; 8191 slow places parked (6290688 B VRAM); '
            f'at most 3549 of 8192 prepared places used; checks 0.412 ms total; spread hook {end}')


def start(tag, hook=HOOK, prep=PREP, loads=None, extra=(), load_at=-120.0, prep_at=-95.0, thread=THREAD, **kw):
    run, rig = T['new_run']('pb-' + tag)
    d = T['make_arm'](rig, 'vg_cpu', **(dict(eff=-0.9, n=12) | kw))
    n = d.replace('vbgate_vg_cpu', 'pinblock_pb')
    shutil.move(d, n)
    p = os.path.join(n, 'DcsQvCull.log')
    body = open(p, encoding='utf-8').read().replace('0->1', '0->3').replace('1->0', '3->0')
    head = [(T0 - 98, hook)] + ([(T0 + prep_at, prep)] if prep else [])
    tail = [(T0 - 60, x) for x in (loads if loads is not None else [load(169, 160, pend=9), load(2, 11)])] + list(extra) + ([(T0 - 59, thread)] if thread else [])
    ls = [f'{ts(s)} {x}' for s, x in head + tail] + body.splitlines()
    open(p, 'w', encoding='utf-8').write('\n'.join(sorted(ls, key=lambda x: x[:12])) + '\n')
    j = os.path.join(n, 'run.json'); r = json.load(open(j)); r['run'] = os.path.basename(n); json.dump(r, open(j, 'w'))
    s = os.path.join(rig, 'steps.log')
    if os.path.exists(s):
        x = open(s, encoding='utf-8').read().replace('vbgate_vg_cpu', 'pinblock_pb'); open(s, 'w', encoding='utf-8').write(x)
    dl = os.path.join(n, 'dcs.log')
    t = (T['DAY'] + T['dt'].timedelta(seconds=T0 + load_at)).astimezone(T['dt'].timezone.utc)
    x = re.sub(r'^\S+ \S+(?= INFO    Dispatcher)', f'{t:%Y-%m-%d %H:%M:%S}.000', open(dl, encoding='utf-8').read(), count=1, flags=re.M)
    for s, w in ((T0 - 45, 'loadMission Done: Control passed to the player'), (T0 + 5000, 'Stop')):
        t = (T['DAY'] + T['dt'].timedelta(seconds=s)).astimezone(T['dt'].timezone.utc)
        x = x.rstrip('\n') + f'\n{t:%Y-%m-%d %H:%M:%S}.000 INFO    Dispatcher (Main): {w}\n'
    open(dl, 'w', encoding='utf-8').write(x)
    return run, n


def read(run):
    with contextlib.redirect_stdout(io.StringIO()) as o:
        pb.main(['--run', run, '--dcs-logs', T['EMPTY_LOGS']])
    j = json.load(open(os.path.join(run, 'readout-pinblock.json'), encoding='utf-8'))
    return j['verdict'], open(os.path.join(run, 'readout-pinblock.md'), encoding='utf-8').read(), j['pin'], o.getvalue()


def check(ok, what, detail=''):
    global fails, passes
    passes += bool(ok); fails += not ok
    print(('PASS ' if ok else 'FAIL ') + what + ('' if ok else '\n' + str(detail)[-2500:]))


v, md, f, out = read(start('go')[0])
check(v == 'GO' and f['hookOut'] == 6 and f['fast'] == f['seen'] == 171 and f['others'] == 80 and f['placesBeforeLoad'] is False, 'the planned start -> GO, 6 of 6 hook out, 171 of 171 fast, places not before the load', (v, f, md))
check('another PC state' in md and 'overlap' not in md and 'REPORT the old pin' in out and 'REPORT CPU share' in out and out.count('REPORT PIN') == 7 and f['placesUsed'] == 3549, 'the seven pin rows and the old gain are printed', out)
v, md, f, _ = read(start('short', extra=[(T0 - 50, 'vb pin: this load starts short of places: at most 5000 of 8192 used and none prepared since (x)')])[0])
check(v == 'GO' and f['shortLoads'] == 1 and 'started short of places' in md, 'a load short of places: said, no failure', v + md)
check(read(start('menu', load_at=-90.0)[0])[2]['placesBeforeLoad'] is True, 'load after the preparation -> before the load: yes')
check(read(start('inside', prep=PREP.replace('outside', 'INSIDE'), load_at=-90.0)[0])[2]['placesBeforeLoad'] is False, 'INSIDE -> no')
for tag, th in (('other', THREAD.replace('passes on 4711: same thread yes', 'passes on 99: same thread NO')), ('moved', THREAD.replace('; 0 change', '; 2 change')), ('none', None)):
    v, md, _, _ = read(start('thr-' + tag, thread=th)[0])
    check(v.startswith('GO (LOOK: ') and 'LOOK BEFORE THE RELEASE' in md, f'thread line {tag} -> LOOK beside the verdict', v + md)
for tag, kw, want in (('gap', dict(hook=HOOK + GAP), 'keeps its hook'), ('noprep', dict(prep=None), 'no "places prepared"'), ('few', dict(prep=PREP.replace('8192 fast', '512 fast')), '512 fast places'),
                      ('early', dict(prep=PREP + '; stopped early: a create or an address query failed, or the pin went out'), 'stopped early'),
                      ('slow', dict(loads=[load(169, 168, slow=1)]), '1 billboard buffer(s) on a slow'), ('unchecked', dict(loads=[load(169, 160, pend=9), load(0, 0)]), '9 billboard buffer(s) never'),
                      ('none', dict(loads=[load(0, 0)]), 'no billboard buffer'), ('noload', dict(loads=[]), '0 load total'),
                      ('inflight', dict(extra=[(T0 + 200, PREP)]), 'places prepared during a mission, 1 time(s)'),
                      ('off', dict(extra=[(T0 + 60, 'vb pin: OFF for this session (a fault in the render thread\'s part): the spread covers the billboards')]), 'OFF for this session'),
                      ('out', dict(extra=[(T0 + 60, 'vb pin: CreateBuffer hook out (key 0 or kill switch); the spread keeps its hook for the rest of the session')]), 'hook out'),
                      ('old', dict(loads=['vb pin: load total: 3 billboard-size VBs (720 B IMMUTABLE), 3 pinned to a fast address, 0 fallback (no fast address 0, budget 0, probe failed 0, create failed 0); candidates 6 created']), 'in the new form'),
                      ('unpinned', dict(pinned=False, loads=[load(169, 168, slow=1)]), '1 billboard buffer(s)')):
    v, md, _, _ = read(start(tag, **kw)[0])
    check(v.startswith('FAIL (pin:') and want in v, f'{tag} -> FAIL: {want}', v + '\n' + md)
v, md, _, _ = read(start('unp2', pinned=False)[0]); check(v == 'INVALID', 'cost set never pinned, buffers fast -> INVALID', v + md)
v, md, _, _ = read(start('worse', eff=0.6)[0]); check(v == 'KILL', 'slower with the pin -> KILL', v + md)
v, md, f, _ = read(start('same', eff=0.0)[0]); check(v == 'PASS (non-inferior)', 'no gain -> PASS (non-inferior), not GO', v + md)
v, md, f, _ = read(start('noengage', engage_at=None)[0]); check(f['hookOut'] == 0 and v != 'GO', 'the rule never acts -> hook out in 0 blocks, no GO', v + md)
v, md, _, _ = read(start('aa', aa_shift=0.8)[0]); check(v == 'INVALID', 'A/A apart -> INVALID', v + md)
v, md, f, _ = read(start('gpu', verdict='GPU')[0]); check(v == 'GO' and f['cpuShare'] < 0.6 and 'CPU share of the A/A' in md, 'GPU-bound, shorter frames -> GO, the share said', v + md)
v, md, _, _ = read(start('gpu0', verdict='GPU', eff=0.0)[0]); check(v.startswith('NOT RESOLVED (gain not readable'), 'GPU-bound, no gain -> NOT RESOLVED, no PASS', v + md)
v, md, _, _ = read(start('gpuworse', verdict='GPU', eff=0.6)[0]); check(v == 'KILL', 'GPU-bound, slower -> KILL', v + md)
v, md, _, _ = read(start('noconf', confirm=False)[0]); check(v == 'INVALID', 'switches not confirmed -> INVALID', v + md)
run, n = start('crash'); j = os.path.join(n, 'run.json'); r = json.load(open(j)); r['error'] = 'VRAM gate'; json.dump(r, open(j, 'w'))
v, md, _, _ = read(run); check(v.startswith('NO DATA'), 'aborted by the rig -> NO DATA', v + md)
v = read(T['new_run']('pb-empty')[0])[0]; check(v.startswith('NO DATA'), 'nothing flown -> NO DATA', v)
E3 = T0 + 20 + 2 * T['AA'] + 2 * T['BS'] + 2
for tag, kw, code, want in (('e-ok', {}, 0, ''), ('e-gpu', dict(verdict='GPU'), 0, ''), ('e-gap', dict(hook=HOOK + GAP), 3, 'coverage lost at start'), ('e-aa', dict(aa_shift=0.8), 3, 'A/A')):
    _, n = start(tag, end_at=E3, **kw)
    with contextlib.redirect_stdout(io.StringIO()) as o:
        rc = pb.main(['--early', '--arm', n, '--item', 'pinblock', '--arm-name', 'pb'])
    check(rc == code and want in o.getvalue(), f'{tag} -> exit {code}', (rc, o.getvalue()))
print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
