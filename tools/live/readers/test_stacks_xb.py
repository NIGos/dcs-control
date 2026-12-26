"""Synthetic tests of stacks_xb.py (--exclude-barrier): the real tools\\etw\\stacks.py runs on fake stacklib / etwlib modules
(a temp copy beside them), so its kernel and main reports are read with and without the barrier spin. py -3 -I test_stacks_xb.py"""
import contextlib, io, os, shutil, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import stacks_xb as xb  # noqa: E402

N = [0, 0]


def check(ok, what, detail=''):
    N[0 if ok else 1] += 1
    print(('PASS ' if ok else 'FAIL ') + what + ('' if ok or not detail else '\n  ' + str(detail)[:1500]))


FAKE_STACKLIB = r'''
class Sample:
    def __init__(self, tid, frames, qpc, kernel=False, source='Timer'):
        self.tid, self.frames, self.qpc, self.kernel, self.source = tid, frames, qpc, kernel, source
        self.proc, self.start, self.pc, self.pid, self.cpu, self.us = 'DCS.exe', 'dcs.exe!start', 0, 1, 0, qpc
class Ev:
    def __init__(self, name, qpc, cpu, d):
        self.name, self.qpc, self.cpu, self.d = name, qpc, cpu, d
    def get(self, k, default=None):
        return self.d.get(k, default)
BAR = ['kernelbase.dll!QueryPerformanceCounter', 'edcore.dll+0x37b40', 'visualizer.dll+0xbac12', 'visualizer.dll+0x185e40']
PUMP = ['edcore.dll!ed::make_render_thread_tasks+0x20', 'visualizer.dll!FUN_18018c9e0+0x10', 'visualizer.dll!FUN_180185dd0+0x99']
WORK = ['scene.dll+0x1234', 'visualizer.dll+0x185e40']
DRAIN = ['edcore.dll!ed::make_render_thread_tasks+0x20', 'edtg41.dll+0xddd00']      # a real drain (edtg41, budget 0.1): stays
KERN = ['ntoskrnl.exe!KiX', 'dx11backend.dll+0x49e90']
def read(path, keep=lambda s: True, extra=frozenset(), symbols=None):
    out = []
    plan = [(BAR, 200, False), (PUMP, 100, False), (KERN, 100, True), (DRAIN, 50, False), (WORK, 550, False)]
    i = 0
    for fr, n, k in plan:
        for _ in range(n):
            out.append(Sample(100, list(fr), int(i * 1e5), kernel=k)); i += 1
    out += [Sample(200, ['lua.dll+0x10'], int(j * 1e6)) for j in range(10)]        # another thread, never filtered
    other = [Ev('CSwitch', 0, 0, {'New TID': 100}), Ev('CSwitch', int(999 * 1e5), 0, {'Old TID': 100, 'Wait Reason': 'Executive'})]
    return out, None, other
def module(frame):
    return frame.split('!')[0].split('+0x')[0].lower()
def is_kernel_module(m):
    return m.endswith('.sys') or m in ('ntoskrnl.exe',)
'''
FAKE_ETWLIB = r'''
def num(v, default=None):
    try:
        return int(v)
    except (TypeError, ValueError):
        return default
'''


def run(argv):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        code = xb.main(argv)
    return code, buf.getvalue()


src = src_stacks = next((p for p in xb.DEFAULT_STACKS if os.path.exists(p)), None)
check(bool(src), 'a real tools\\etw\\stacks.py exists (f7 / f9 worktree)', xb.DEFAULT_STACKS)

# frame matching
check(xb.is_spin_frame('visualizer.dll+0xbabc0') and xb.is_spin_frame('Visualizer.dll+0xbac12') and xb.is_spin_frame('visualizer.dll!FUN_1800babc0+0x52')
      and xb.is_spin_frame('visualizer.dll!FUN_18018c9e0') and xb.is_spin_frame('visualizer.dll!multithreading.syncLogicRenderThreads+0x4'),
      'barrier / pump frames match by RVA, by FUN_ name and by the syncLogicRender name')
check(not xb.is_spin_frame('visualizer.dll+0xbacc0') and not xb.is_spin_frame('visualizer.dll+0x185dd0') and not xb.is_spin_frame('scene.dll+0xbabc0')
      and not xb.is_spin_frame('edcore.dll!ed::make_render_thread_tasks+0x20') and not xb.is_spin_frame('visualizer.dll!FUN_180185dd0+0x99'),
      'outside the spans, the caller RenderThreadHandler, another module and make_render_thread_tasks itself do not match')

if src:
    with tempfile.TemporaryDirectory() as d:
        shutil.copy(src, os.path.join(d, 'stacks.py'))
        rules = os.path.join(os.path.dirname(src), 'main_rules.json')
        if os.path.exists(rules):
            shutil.copy(rules, os.path.join(d, 'main_rules.json'))
        open(os.path.join(d, 'stacklib.py'), 'w').write(FAKE_STACKLIB)
        open(os.path.join(d, 'etwlib.py'), 'w').write(FAKE_ETWLIB)
        st = os.path.join(d, 'stacks.py')
        c0, k0 = run(['--stacks', st, 'kernel', 'x.txt', '--tid', '100'])
        for m in [m for m in sys.modules if m in ('stacklib', 'etwlib', 'stacks_wrapped')]:
            del sys.modules[m]
        c1, k1 = run(['--stacks', st, '--exclude-barrier', 'kernel', 'x.txt', '--tid', '100'])
        check(c0 == 0 and '1000 samples' in k0 and 'running 1000.0 ms/s' in k0 and 'kernel-space samples 10.0 % -> 100.00 ms/s' in k0,
              'without the option (the old read-out): 1000 render-thread samples, 1000 ms/s running, kernel 10 % of it', k0)
        check(c1 == 0 and '700 samples' in k1 and 'running 700.0 ms/s' in k1 and '-> 100.00 ms/s' in k1
              and 'barrier spin excluded' in k1 and 'tid 100: 300 of 1000 Timer samples (30.0 %)' in k1,
              '--exclude-barrier: the 300 spin samples (barrier 200 + pump 100) leave the render thread, running time x 0.7, kernel ms/s unchanged', k1)
        for m in [m for m in sys.modules if m in ('stacklib', 'etwlib', 'stacks_wrapped')]:
            del sys.modules[m]
        c2, m1 = run(['--stacks', st, '--exclude-barrier', 'main', 'x.txt', '--tid', '100', '--top', '40'])
        rep = m1.split('barrier spin excluded')[0]
        check(c2 == 0 and 'visualizer.dll+0xbac12' not in rep and 'FUN_18018c9e0' not in rep and 'edtg41.dll+0xddd00' in m1 and 'scene.dll+0x1234' in m1,
              'main --exclude-barrier: no barrier / pump function left; the real drain (edtg41 make_render_thread_tasks) and the work stay', m1)
        sc = next((l for l in m1.splitlines() if 'scene.dll+0x1234' in l), '')
        check(sc.strip().startswith('78.6 %'), 'main --exclude-barrier: shares are of the work without the spin (scene 550 / 700 = 78.6 %, was 55 %)', sc)

# the block 5 read-out uses it by default
ps = open(os.path.join(HERE, 'wpr-readout.ps1'), encoding='utf-8').read()
check('stacks_xb.py' in ps and '--exclude-barrier' in ps and 'KeepBarrier' in ps, 'wpr-readout.ps1 runs stacks_xb.py --exclude-barrier by default (-KeepBarrier to keep it)')
r5 = open(os.path.join(HERE, 'readout_block5.py'), encoding='utf-8').read()
check('barrier spin excluded' in r5 and 'wpr-readout.ps1' in r5, 'block 5 read-out names the WPR read-out with the barrier spin excluded')


# ---- audit1 (2026-12-09): the render-thread id (the 1038 read-out took 85 from "render thread <= 85% busy": 0 samples)
GOV = '10:40:01.876 governor: on (GPU-bound: gpu >= 98%, or >= 92% with the render thread <= 85% busy, in 6 of 8 s)\n'
ENGL = "10:40:49.942 d3d submit: ENGAGED on the render thread (tid 33388): DCS's context calls are replayed by the submit worker (tid 15280)\n"
PLACE = '10:40:50.549 threads: worker placement (selective, mode 2): our threads on 0xffcf {0,1} (render thread 12828 on 0x0030 {4,5} keeps its physical core)\n'
with tempfile.TemporaryDirectory() as d:
    def log(*ls):
        q = os.path.join(d, 'q.log'); open(q, 'w', encoding='utf-8').write(''.join(ls)); return q
    t, src = xb.render_tid_from_log(log(GOV, ENGL, PLACE.replace('12828', '33388')))
    check(t == 33388, 'audit1: governor "render thread <= 85% busy" is not a tid; ENGAGED / placement give 33388', (t, src))
    t, src = xb.render_tid_from_log(log(GOV, PLACE))
    check(t == 12828 and 'placement' in src, 'audit1: no submit line (k2trees arm): the worker placement line gives the tid', (t, src))
    t, src = xb.render_tid_from_log(log(GOV))
    check(t is None, 'audit1: only the governor line -> no tid (was 85)', (t, src))
    t, src = xb.render_tid_from_log(log(PLACE.replace('12828', '111'), ENGL))
    check(t == 33388, 'audit1: two id lines -> the last one (the latest DCS start)', (t, src))
cnt, bar = {100: 1000, 200: 4000, 300: 50}, {100: 300}
t, how = xb.choose_tid(cnt, bar, 100, 'the ENGAGED line')
check(t == 100 and 'FALLBACK' not in how and 'NO DATA' not in how, 'audit1 choose: log tid with samples is kept (not the busiest tid 200)', how)
t, how = xb.choose_tid(cnt, bar, 85, 'the ENGAGED line')
check(t == 100 and 'FALLBACK' in how and '85' in how, 'audit1 choose: log tid with 0 samples -> the barrier thread, labelled FALLBACK', how)
t, how = xb.choose_tid(cnt, {}, 85, 'x')
check(t is None and how.startswith('NO DATA'), 'audit1 choose: wrong log tid and no barrier thread -> NO DATA, never the busiest', how)
t, how = xb.choose_tid(cnt, {100: 10}, None, 'no render-thread id line')
check(t is None and how.startswith('NO DATA'), 'audit1 choose: no log tid, barrier under MIN_BARRIER -> NO DATA', how)
t, how = xb.choose_tid(cnt, bar, 300, 'the ENGAGED line')
check(t == 100 and 'FALLBACK' in how, 'audit1 choose: log tid under MIN_RT_SAMPLES (50) -> barrier thread', how)
t, how = xb.choose_tid(cnt, bar, None, '', explicit=85)
check(t == 85 and 'NO DATA' in how, 'audit1 choose: explicit --tid kept, flagged NO DATA at 0 samples', how)

if src_stacks:
    with tempfile.TemporaryDirectory() as d:
        shutil.copy(src_stacks, os.path.join(d, 'stacks.py'))
        rules = os.path.join(os.path.dirname(src_stacks), 'main_rules.json')
        if os.path.exists(rules):
            shutil.copy(rules, os.path.join(d, 'main_rules.json'))
        open(os.path.join(d, 'stacklib.py'), 'w').write(FAKE_STACKLIB)
        open(os.path.join(d, 'etwlib.py'), 'w').write(FAKE_ETWLIB)
        st = os.path.join(d, 'stacks.py')
        def fresh():
            for m in [m for m in sys.modules if m in ('stacklib', 'etwlib', 'stacks_wrapped')]:
                del sys.modules[m]
        q = os.path.join(d, 'q.log')
        open(q, 'w', encoding='utf-8').write(GOV + ENGL.replace('33388', '100'))
        fresh(); c, k = run(['--stacks', st, '--exclude-barrier', 'kernel', 'x.txt', '--qvlog', q])
        check(c == 0 and 'tid 100: 700 samples' in k and 'render thread: tid 100 from the "d3d submit: ENGAGED' in k,
              "audit1 e2e: --qvlog picks tid 100 from the ENGAGED line (the governor line's 85 % ignored), 700 samples after the spin", k)
        open(q, 'w', encoding='utf-8').write(GOV)
        fresh(); c, k = run(['--stacks', st, '--exclude-barrier', 'kernel', 'x.txt', '--qvlog', q])
        check(c == 0 and 'tid 100: 700 samples' in k and 'FALLBACK' in k, 'audit1 e2e: governor-only log -> the barrier thread 100 (FALLBACK), not tid 85', k)
        open(q, 'w', encoding='utf-8').write(ENGL.replace('33388', '85'))
        fresh(); c, k = run(['--stacks', st, 'kernel', 'x.txt', '--qvlog', q])
        check(c == 0 and 'tid 100: 1000 samples' in k and 'FALLBACK' in k and 'log tid 85' in k, 'audit1 e2e: stale log tid 85 (0 samples), no exclusion -> barrier thread 100, spin kept (1000)', k)
        fresh(); c, k = run(['--stacks', st, '--exclude-barrier', 'kernel', 'x.txt', '--tid', '85'])
        check(c == 3 and 'NO DATA' in k, 'audit1 e2e: explicit --tid with 0 samples -> NO DATA, exit 3 (no silent 0-sample report)', k)

ps = open(os.path.join(HERE, 'wpr-readout.ps1'), encoding='utf-8').read()
check('--qvlog' in ps and "render thread[^0-9]" not in ps, r'audit1: wpr-readout.ps1 passes --qvlog, the old "render thread[^0-9]*(\d+)" regex is gone')

print(f'{N[0]} passed, {N[1]} failed')
sys.exit(1 if N[1] else 0)
