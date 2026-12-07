"""Samples with stacks from xperf dumper text (SampledProfile / PmcInterrupt, each followed by its Stack lines when the
capture had -stackwalk and the export -stacktimeshifting), shared by dpcisr.py, mainstacks.py and rtmiss.py.

Frame text: "module!function" when symbols resolved it; "module!0x<address>" or "module!Unknown" otherwise. Frames
without a function become "module+0x<rva>" from the image loads (I-DCStart / I-Start / I-DCEnd: BaseAddr, EndAddr,
FileName), so DCS's modules get stable names that tools_A / symyield tables can map later. With a symbol map
(read(..., symbols=symload.SymbolMaps()), tools\\symbols) they become "module!name+0x<off>" from the map of the build
whose module TimeDateStamp matches the image load (the newest map when the dump has no TimeDateStamp).
Frames are innermost first (Stack "No." 1 = the sampled instruction).
"""
import bisect, collections, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import etwlib

KERNEL_MIN = 0xFFFF800000000000
SAMPLE = {'SampledProfile', 'PmcInterrupt'}
IMAGE = {'I-DCStart', 'I-Start', 'I-DCEnd'}


class Sample:
    __slots__ = ('us', 'qpc', 'pid', 'proc', 'tid', 'cpu', 'pc', 'frames', 'source', 'start')

    def __init__(self, e):
        self.us, self.qpc, self.pid, self.proc, self.cpu = e.us, e.qpc, e.pid, e.proc, e.cpu
        self.tid = etwlib.num(e.get('ThreadID'), -1)
        self.pc = etwlib.num(e.get('PrgrmCtr'), 0) or 0
        self.source = e.get('ProfileSource', 'Timer') if e.name == 'PmcInterrupt' else 'Timer'
        self.start = e.get('ThreadStartImage!Function', '')
        self.frames = [e.get('Image!Function', '?')]

    @property
    def kernel(self):
        return self.pc >= KERNEL_MIN


class Images:
    def __init__(self):
        self.by_pid = collections.defaultdict(list)   # pid -> sorted [(base, end, name, timestamp)]
        self._sorted = set()

    def add(self, pid, base, end, name, timestamp=None):
        self.by_pid[pid].append((base, end, os.path.basename(name.strip('"')).lower(), timestamp or None))
        self._sorted.discard(pid)

    def locate(self, pid, addr):
        """(module, rva, TimeDateStamp or None) of addr, or None."""
        for p in ((pid, 0, 4) if addr >= KERNEL_MIN else (pid,)):
            lst = self.by_pid.get(p)
            if not lst:
                continue
            if p not in self._sorted:
                lst.sort(key=lambda x: x[:2]); self._sorted.add(p)
            i = bisect.bisect_right(lst, (addr, float('inf')), key=lambda x: x[:2]) - 1
            if i >= 0 and lst[i][0] <= addr < lst[i][1]:
                return lst[i][2], addr - lst[i][0], lst[i][3]
        return None

    def name(self, pid, addr):
        for p in ((pid, 0, 4) if addr >= KERNEL_MIN else (pid,)):
            lst = self.by_pid.get(p)
            if not lst:
                continue
            if p not in self._sorted:
                lst.sort(key=lambda x: x[:2]); self._sorted.add(p)
            i = bisect.bisect_right(lst, (addr, float('inf')), key=lambda x: x[:2]) - 1
            if i >= 0 and lst[i][0] <= addr < lst[i][1]:
                return f'{lst[i][2]}+0x{addr - lst[i][0]:x}'
        return None


def fix(frame, addr, pid, images, symbols=None):
    mod, _, fn = frame.partition('!')
    if fn and not fn.startswith('0x') and fn != 'Unknown' and fn != '?':
        return frame
    if symbols is not None and addr:
        loc = images.locate(pid, addr)
        if loc:
            n = symbols.name(loc[0], loc[1], loc[2])
            if n:
                return f'{loc[0]}!{n}'
    n = images.name(pid, addr) if addr else None
    return n or frame


def read(path, keep=lambda s: True, extra=frozenset(), symbols=None):
    """(samples, images, other events). keep(sample) filters early (by pid / tid); extra: other event names to return;
    symbols: a symload.SymbolMaps naming DCS frames that have no function."""
    images, out, other = Images(), [], []
    cur = None
    want = SAMPLE | IMAGE | {'Stack'} | set(extra)
    for e in etwlib.events(path, want):
        if e.name == 'Stack':
            if cur is not None and e.us == cur[0].us and etwlib.num(e.get('ThreadID'), -2) == cur[0].tid:
                no = etwlib.num(e.get('No.'), 0)
                addr = etwlib.num(e.get('Address'), 0) or 0
                fr = fix(e.get('Image!Function', '?'), addr, cur[0].pid, images, symbols)
                if no == 1:
                    cur[0].frames = [fr]
                else:
                    cur[0].frames.append(fr)
            continue
        if e.name in IMAGE:
            b, en = etwlib.num(e.get('BaseAddr'), None), etwlib.num(e.get('EndAddr'), None)
            if b is not None and en is not None and e.pid is not None:
                images.add(e.pid, b, en, e.get('FileName', '?'), etwlib.num(e.get('TimeDateStamp'), None))
            continue
        if e.name in SAMPLE:
            s = Sample(e)
            s.frames = [fix(s.frames[0], s.pc, s.pid, images, symbols)]
            cur = (s,) if keep(s) else None
            if cur:
                out.append(s)
            continue
        other.append(e)
    return out, images, other


def module(frame):
    m = frame.split('!')[0].split('+0x')[0]
    return m.lower()


def is_kernel_module(m):
    return m.endswith('.sys') or m in ('ntoskrnl.exe', 'ntkrnlmp.exe', 'hal.dll', 'ci.dll', 'clfs.sys', 'kd.dll')


def thread_cpu(cswitches, pid=None):
    """{tid: (running seconds, process name)} from CSwitch events (Old TID ran from its last switch-in on that CPU)."""
    on = {}
    run = collections.Counter()
    names = {}
    for e in cswitches:
        if e.name != 'CSwitch' or e.qpc is None:
            continue
        cpu = e.cpu
        prev = on.get(cpu)
        old = etwlib.num(e.get('Old TID'), -1)
        if prev and prev[0] == old:
            run[old] += e.qpc - prev[1]
        nt = etwlib.num(e.get('New TID'), -1)
        nproc, npid = etwlib.split_proc(e.get('New Process Name ( PID)', ''))
        on[cpu] = (nt, e.qpc, npid)
        if nt not in names:
            names[nt] = (npid, nproc)
    return run, names
