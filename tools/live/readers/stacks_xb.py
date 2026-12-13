"""stacks.py with --exclude-barrier (fable strategy audit 2026-12-09, recovery-claims.md 2.4 / row 2): the render thread's
spin in the logic / render barrier is wait, not work, and must not be read as render-thread cost. Read only; standard library.

  py -3 -I stacks_xb.py [--stacks <tools\\etw\\stacks.py>] [--exclude-barrier] <stacks.py arguments ...>

The barrier: Visualizer FUN_1800babc0 (+0xbabc0, multithreading.syncLogicRenderThreads) spins "while (logicCount <=
snapshot) lambda();" and the lambda is the thunk FUN_18018c9e0 (+0x18c9e0) -> ed::make_render_thread_tasks(1e10) ->
proceed on an empty queue (the pump). With --exclude-barrier every sample of the thread (--tid, else every thread) whose
stack holds a frame of either function (by RVA inside BARRIER_SPAN / PUMP_SPAN of visualizer.dll, by the FUN_ name the
symbol maps give, or by a syncLogicRender name) is dropped before stacks.py reads the samples, and the thread's CSwitch
running time is scaled by (1 - the dropped share of its Timer samples): the shares and ms/s it prints are of the thread's
work without the spin. ed::make_render_thread_tasks called elsewhere (edtg41 with 0.1, real drains) stays. A line
"barrier spin excluded: ..." says how much was dropped. stacks.py itself is unchanged (the integ worktrees are other
branches); this wrapper loads it by path.

Render thread (audit1, 2026-12-09: the 1038 read-out took "85" from the governor line "render thread <= 85% busy" and read
0 samples). --qvlog <DcsQvCull.log> (instead of --tid): the tid is the LAST render-thread id line of the log, "d3d submit:
ENGAGED on the render thread (tid N)" or the worker placement "(render thread N on 0x...)"; never a percentage. It is kept
when it has >= MIN_RT_SAMPLES samples of the process in the capture; else (no line, or a wrong / stale id) the thread with
the most barrier-spin samples (>= MIN_BARRIER: only the render thread waits in syncLogicRenderThreads) is taken and said
so; else NO DATA (exit 3), never the busiest thread (that is Main in the heavy mission). An explicit --tid is kept as given;
in every case a "render thread:" line says which tid, from where, its samples and the barrier thread found in the capture.
"""
import argparse, importlib.util, os, re, sys, types

BARRIER_RVA, BARRIER_SPAN = 0xbabc0, 0x100     # Visualizer FUN_1800babc0, the barrier loop
PUMP_RVA, PUMP_SPAN = 0x18c9e0, 0x40           # Visualizer FUN_18018c9e0, the thunk the loop calls (make_render_thread_tasks(1e10))
IMAGE_BASE = 0x180000000                       # Ghidra FUN_ names are image-base addresses
NAME_RX = re.compile(r'syncLogicRender', re.I)
FUN_RX = re.compile(r'FUN_([0-9a-f]{9})(?:\+0x([0-9a-f]+))?', re.I)
RVA_RX = re.compile(r'\+0x([0-9a-f]+)$', re.I)
RT_LOG_RX = [(re.compile(r'd3d submit: ENGAGED on the render thread \(tid (\d+)\)'), 'the "d3d submit: ENGAGED on the render thread (tid N)" line'),
             (re.compile(r'\(render thread (\d+) on 0x[0-9a-f]+'), 'the worker placement line "(render thread N on 0x...)"')]
MIN_RT_SAMPLES = 200
MIN_BARRIER = 50
DEFAULT_STACKS = [r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ\tools\etw\stacks.py',
                  r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ\tools\etw\stacks.py',
                  r'E:\Storage\Code Projects\DCSControl\tools\etw\stacks.py']


def frame_rva(frame):
    """(module lower-case, rva or None) of a stacklib frame: "mod+0x<rva>", "mod!FUN_18xxxxxxx+0x<off>", "mod!name+0x<off>"."""
    mod = frame.split('!')[0].split('+0x')[0].lower()
    if '!' in frame:
        m = FUN_RX.search(frame.split('!', 1)[1])
        if m:
            return mod, int(m.group(1), 16) - IMAGE_BASE + (int(m.group(2), 16) if m.group(2) else 0)
        return mod, None
    m = RVA_RX.search(frame)
    return mod, (int(m.group(1), 16) if m else None)


def is_spin_frame(frame):
    if NAME_RX.search(frame):
        return True
    mod, rva = frame_rva(frame)
    if not mod.startswith('visualizer') or rva is None:
        return False
    return BARRIER_RVA <= rva < BARRIER_RVA + BARRIER_SPAN or PUMP_RVA <= rva < PUMP_RVA + PUMP_SPAN


def is_spin(sample):
    return any(is_spin_frame(f) for f in sample.frames)


def render_tid_from_log(path):
    """(tid, source) of the last render-thread id line of DcsQvCull.log; (None, why) without one."""
    last = None
    try:
        with open(path, encoding='utf-8', errors='replace') as fh:
            for line in fh:
                for rx, src in RT_LOG_RX:
                    m = rx.search(line)
                    if m:
                        last = (int(m.group(1)), src)
    except OSError as e:
        return None, f'{path} unreadable ({e})'
    return last if last else (None, f'no render-thread id line in {path}')


def choose_tid(counts, barrier, log_tid, log_src, explicit=None):
    """(tid or None, how) from the capture's per-thread Timer samples (counts) and barrier-spin samples (barrier)."""
    bt = max(barrier, key=barrier.get) if barrier else None
    bn = barrier.get(bt, 0) if bt is not None else 0
    btxt = f'barrier thread in the capture: tid {bt} ({bn} spin samples of {counts.get(bt, 0)})' if bt is not None and bn else 'no barrier-spin sample in the capture'
    if explicit is not None:
        n = counts.get(explicit, 0)
        return explicit, (f'tid {explicit} (--tid as given), {n} samples' + ('' if n >= MIN_RT_SAMPLES else f': NO DATA, under {MIN_RT_SAMPLES} samples')
                          + f'; {btxt}' + (f' (differs from --tid)' if bt is not None and bn and bt != explicit else ''))
    if log_tid is not None and counts.get(log_tid, 0) >= MIN_RT_SAMPLES:
        return log_tid, (f'tid {log_tid} from {log_src}, {counts[log_tid]} samples; {btxt}'
                         + ('' if bt is None or not bn or bt == log_tid else ' (differs from the log tid: check)'))
    lead = f'log tid {log_tid} ({log_src}) has {counts.get(log_tid, 0)} samples in the capture' if log_tid is not None else log_src
    if bt is not None and bn >= MIN_BARRIER:
        return bt, f'tid {bt} = the thread with the most barrier-spin samples ({bn} of {counts.get(bt, 0)}), FALLBACK: {lead}'
    return None, f'NO DATA: {lead}; no thread with >= {MIN_BARRIER} barrier-spin samples (never the busiest thread: Main in the heavy mission)'


class Excluder:
    """Filters stacklib.read's samples and scales stacks.rt_running; keeps the counts for the summary line. drop=False:
    counts only (the render-thread choice without the exclusion). choose: called with (counts, barrier) after the read,
    returns the tid to read (the filter then drops that thread's spin only)."""

    def __init__(self, tid, drop=True, choose=None):
        self.tid = tid
        self.drop = drop
        self.choose = choose
        self.timer = {}      # tid -> (Timer samples before, dropped)
        self.dropped = 0
        self.how = ''

    def pick(self, samples, process):
        counts, barrier = {}, {}
        for s in samples:
            if s.source != 'Timer' or not (s.proc and s.proc.lower() == process.lower()):
                continue
            counts[s.tid] = counts.get(s.tid, 0) + 1
            if is_spin(s):
                barrier[s.tid] = barrier.get(s.tid, 0) + 1
        self.counts, self.barrier = counts, barrier
        if self.choose is not None:
            self.tid, self.how = self.choose(counts, barrier)
        return self.tid

    def filter(self, samples):
        if not self.drop:
            return samples
        out = []
        for s in samples:
            if self.tid is None or s.tid == self.tid:
                spin = is_spin(s)
                if s.source == 'Timer':
                    a, b = self.timer.get(s.tid, (0, 0))
                    self.timer[s.tid] = (a + 1, b + spin)
                if spin:
                    self.dropped += 1
                    continue
            out.append(s)
        return out

    def share(self, tid):
        a, b = self.timer.get(tid, (0, 0))
        return b / a if a else 0.0

    def line(self):
        rows = [f'tid {t}: {b} of {a} Timer samples ({100 * b / a:.1f} %)' for t, (a, b) in sorted(self.timer.items(), key=lambda x: -x[1][1]) if b][:3]
        return ('barrier spin excluded (Visualizer FUN_1800babc0 + its pump FUN_18018c9e0; running time scaled by 1 - share): '
                + ('; '.join(rows) if rows else 'no sample in the barrier'))


def load_stacks(path):
    sys.path.insert(0, os.path.dirname(os.path.abspath(path)))
    spec = importlib.util.spec_from_file_location('stacks_wrapped', path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def install(stacks, ex):
    read0, run0 = stacks.stacklib.read, stacks.rt_running
    state = {}

    def read(*a, **k):
        samples, images, other = read0(*a, **k)
        o = state.get('o')
        if o is not None:
            tid = ex.pick(samples, o.process)
            o.tid = tid if tid is not None else -1      # -1: no thread (0 samples, NO DATA), never the busiest
        return ex.filter(samples), images, other

    for name in ('cmd_kernel', 'cmd_main', 'cmd_miss'):     # stacks.main looks them up at call time: catch its options
        f0 = getattr(stacks, name, None)
        if f0 is not None:
            def f(o, f0=f0):
                state['o'] = o
                return f0(o)
            setattr(stacks, name, f)

    def rt_running(other, tid):
        run_s, ivs = run0(other, tid)
        return run_s * (1.0 - ex.share(tid)), ivs
    real = sys.modules[read0.__module__]                      # a per-wrapper view: the real module stays untouched
    stacks.stacklib = types.SimpleNamespace(**{k: getattr(real, k) for k in dir(real) if not k.startswith('__')})
    stacks.stacklib.read = read
    stacks.rt_running = rt_running


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0], add_help=False)
    ap.add_argument('--stacks', default='')
    ap.add_argument('--exclude-barrier', action='store_true')
    ap.add_argument('--qvlog', default='')
    o, rest = ap.parse_known_args(argv)
    path = o.stacks or next((p for p in DEFAULT_STACKS if os.path.exists(p)), '')
    if not path or not os.path.exists(path):
        print(f'missing stacks.py: {o.stacks or DEFAULT_STACKS}'); return 2
    stacks = load_stacks(path)
    tid = None
    if '--tid' in rest:
        try:
            tid = int(rest[rest.index('--tid') + 1])
        except (IndexError, ValueError):
            tid = None
    choose = None
    if tid is not None:
        choose = lambda c, b: choose_tid(c, b, None, '', explicit=tid)  # noqa: E731
    elif o.qvlog:
        lt, src = render_tid_from_log(o.qvlog)
        choose = lambda c, b: choose_tid(c, b, lt, src)  # noqa: E731
    ex = None
    if o.exclude_barrier or choose is not None:
        ex = Excluder(tid, drop=o.exclude_barrier, choose=choose)
        install(stacks, ex)
    code = stacks.main(rest)
    if ex is not None and ex.how:
        print('render thread: ' + ex.how)
    if ex is not None and o.exclude_barrier:
        print(ex.line())
    if ex is not None and 'NO DATA' in ex.how:
        return 3
    return code


if __name__ == '__main__':
    sys.exit(main())
