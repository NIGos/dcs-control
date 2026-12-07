"""Stack reports for G5 (render thread "kernel only" time, DPC/ISR), G7 (Main thread in a heavy mission) and the RT
cache-miss profile (REVIEW-2 1.4 route B). Read only; standard library.

Usage:
  py -3 -I stacks.py kernel <dump.txt> [--process DCS.exe] [--tid T] [--fps F] [--top 25]      G5 (profile dpcisr)
  py -3 -I stacks.py main   <dump.txt> [--process DCS.exe] [--tid T] [--rules rules.json] [--top 25]   G7 (mainstacks)
  py -3 -I stacks.py miss   <dump.txt> [--process DCS.exe] [--tid T] [--top 25]             RT misses (profile rtmiss)
  py -3 -I stacks.py threads <dump.txt> [--process DCS.exe]                                    the process's threads
  any command: --symbols [CACHE]   DCS frames without a function ("module+0x<rva>") get names from tools\\symbols maps

Thread choice (--tid overrides): kernel / miss: the process's thread with most samples (the render thread in a
cockpit hold: check against DcsQvCull.log's render-thread id). main: the busiest thread that started in the .exe
itself (ThreadStartImage dcs.exe; DCS's Main), else the busiest.

kernel  per RT: running ms/s (CSwitch), samples, share with the instruction in kernel space; kernel ms/s (and ms/frame
        with --fps) = share x running time; top kernel functions (exclusive), the user frame that entered the kernel
        (who calls), kernel modules; DPC / ISR: ms/s per routine overall and the part that ran on the RT's CPU while the
        RT was switched in (time taken from it). ElapsedTime of DPC / Interrupt is read as microseconds.
main    categories by rules (first match over the stack, innermost first; default rules: tools\\etw\\main_rules.json):
        pacer (busy wait / sleep / yield), lua (lua modules, ED_lua_*), d3d / driver, kernel wait, other dcs.exe, other;
        top modules and functions inclusive; off-CPU time by wait reason (CSwitch Old TID).
miss    per function (exclusive) on the RT (profile rtmiss): share of cycles, IPC, data-cache accesses and I-cache misses
        per kcycle; flagged "memory-bound candidate" where the function holds >= 2 % of the cycles at <= half the
        thread's IPC with at least the thread's data-cache access rate. (D-cache misses do not sample on this CPU.)
"""
import argparse, collections, json, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import etwlib, stacklib

DEFAULT_RULES = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'main_rules.json')


def load_symbols(arg):
    """symload.SymbolMaps for --symbols (None when not asked for)."""
    if arg is None:
        return None
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'symbols'))
    import symload
    sm = symload.SymbolMaps(arg or None)
    if not sm.index:
        print(f'note: no DCS symbol maps under {sm.cache} (run tools\\symbols\\symmap.py build)')
    return sm


def pick_threads(samples, process):
    c = collections.Counter(s.tid for s in samples if s.proc and s.proc.lower() == process.lower())
    return c


def secs(samples):
    q = [s.qpc for s in samples if s.qpc is not None]
    return (max(q) - min(q)) / 1e7 if len(q) > 1 else 0.0


def cmd_threads(o):
    samples, images, other = stacklib.read(o.dump, keep=lambda s: bool(s.proc) and s.proc.lower() == o.process.lower(),
                                           symbols=o.syms, extra={'ThreadName'})
    names = {etwlib.num(e.get('ThreadID'), -1): e.get('ThreadName', '') for e in other if e.name == 'ThreadName'}
    c = pick_threads(samples, o.process)
    starts = {}
    for s in samples:
        starts.setdefault(s.tid, s.start)
    tot = sum(c.values()) or 1
    print(f'== {o.process}: {tot} samples over {secs(samples):.1f} s')
    for tid, n in c.most_common(20):
        print(f'  tid {tid:6d} {100 * n / tot:5.1f} %  {names.get(tid, ""):24s} start {starts.get(tid, "")}')
    return 0


def rt_running(other, tid):
    """(running seconds, [(cpu, qa, qb)]) of one thread from CSwitch."""
    on, ivs = {}, []
    for e in other:
        if e.name != 'CSwitch' or e.qpc is None:
            continue
        if etwlib.num(e.get('Old TID'), -1) == tid and e.cpu in on:
            ivs.append((e.cpu, on.pop(e.cpu), e.qpc))
        if etwlib.num(e.get('New TID'), -1) == tid:
            on[e.cpu] = e.qpc
    return sum(b - a for _, a, b in ivs) / 1e7, ivs


def cmd_kernel(o):
    samples, images, other = stacklib.read(o.dump, keep=lambda s: bool(s.proc) and s.proc.lower() == o.process.lower(),
                                           symbols=o.syms, extra={'CSwitch', 'DPC', 'Interrupt', 'TimerDPC', 'ThreadDPC'})
    c = pick_threads(samples, o.process)
    if not c:
        print(f'INVALID: no sample of {o.process}'); return 3
    tid = o.tid or c.most_common(1)[0][0]
    rs = [s for s in samples if s.tid == tid and s.source == 'Timer']
    span = secs(samples)
    run_s, ivs = rt_running(other, tid)
    k = [s for s in rs if s.kernel]
    share = len(k) / len(rs) if rs else 0.0
    run_ms = 1000 * run_s / span if span else 0.0
    kms = share * run_ms
    per_frame = f', {kms / o.fps:.3f} ms/frame at {o.fps:g} fps' if o.fps else ''
    print(f'== G5 kernel time of {o.process} tid {tid}: {len(rs)} samples over {span:.1f} s, running {run_ms:.1f} ms/s')
    print(f'  kernel-space samples {100 * share:.1f} % -> {kms:.2f} ms/s{per_frame}')

    def top(counter, title, n):
        tot = sum(counter.values()) or 1
        print(f'  {title}:')
        for name, v in counter.most_common(n):
            print(f'    {100 * v / tot:5.1f} %  {kms * v / tot:7.3f} ms/s  {name}')
    leaf = collections.Counter(s.frames[0] for s in k)
    mods = collections.Counter(stacklib.module(s.frames[0]) for s in k)
    entry = collections.Counter()
    for s in k:
        user = next((f for f in s.frames if not stacklib.is_kernel_module(stacklib.module(f))), None)
        entry[user or '(no user frame)'] += 1
    top(leaf, 'kernel functions (exclusive)', o.top)
    top(mods, 'kernel modules', 10)
    top(entry, 'user frame that entered the kernel', o.top)
    # DPC / ISR
    per = collections.Counter(); onrt = collections.Counter()
    by_cpu = collections.defaultdict(list)
    for cpu, a, b in ivs:
        by_cpu[cpu].append((a, b))
    for e in other:
        if e.name not in ('DPC', 'Interrupt', 'TimerDPC', 'ThreadDPC') or e.qpc is None:
            continue
        us = etwlib.num(e.get('ElapsedTime'), 0) or 0
        name = f'{e.name} {e.get("Image!Function", "?")}'
        per[name] += us
        a, b = e.qpc, e.qpc + us * 10
        for x, y in by_cpu.get(e.cpu, ()):
            if x < b and a < y:
                onrt[name] += (min(b, y) - max(a, x)) / 10
    tot = sum(per.values())
    print(f'  DPC / ISR: {tot / 1000 / span if span else 0:.2f} ms/s on all CPUs; on the RT\'s CPU while it ran: '
          f'{sum(onrt.values()) / 1000 / span if span else 0:.3f} ms/s')
    for name, v in onrt.most_common(10):
        print(f'    {v / 1000 / span:7.3f} ms/s from the RT  ({per[name] / 1000 / span:.3f} ms/s overall)  {name}')
    return 0


def load_rules(path):
    with open(path, encoding='utf-8') as fh:
        r = json.load(fh)
    return [(c['name'], re.compile(c['frame'], re.I), c.get('where', 'any')) for c in r['categories']]


def classify(s, rules):
    for name, rx, where in rules:
        fr = s.frames[:1] if where == 'leaf' else s.frames
        if any(rx.search(f) for f in fr):
            return name
    return 'other'


def cmd_main(o):
    samples, images, other = stacklib.read(o.dump, keep=lambda s: bool(s.proc) and s.proc.lower() == o.process.lower(),
                                           symbols=o.syms, extra={'CSwitch', 'ThreadName'})
    c = pick_threads(samples, o.process)
    if not c:
        print(f'INVALID: no sample of {o.process}'); return 3
    tid = o.tid
    if not tid:
        exe = [t for t, _ in c.most_common() if any(s.tid == t and stacklib.module(s.start) == o.process.lower() for s in samples[:200000])]
        tid = exe[0] if exe else c.most_common(1)[0][0]
    rules = load_rules(o.rules)
    ms = [s for s in samples if s.tid == tid and s.source == 'Timer']
    span = secs(samples)
    run_s, ivs = rt_running(other, tid)
    cat = collections.Counter(classify(s, rules) for s in ms)
    tot = len(ms) or 1
    print(f'== G7 {o.process} tid {tid}: {len(ms)} samples over {span:.1f} s, running {1000 * run_s / span if span else 0:.1f} ms/s')
    for k, v in cat.most_common():
        print(f'  {k:16s} {100 * v / tot:5.1f} %')
    incl_mod, incl_fn = collections.Counter(), collections.Counter()
    for s in ms:
        for m in {stacklib.module(f) for f in s.frames}:
            incl_mod[m] += 1
        for f in set(s.frames):
            incl_fn[f] += 1
    print('  modules (inclusive):')
    for m, v in incl_mod.most_common(15):
        print(f'    {100 * v / tot:5.1f} %  {m}')
    print('  functions (inclusive):')
    for f, v in incl_fn.most_common(o.top):
        print(f'    {100 * v / tot:5.1f} %  {f}')
    # off-CPU by wait reason
    off = collections.Counter(); last_out = {}
    for e in other:
        if e.name != 'CSwitch' or e.qpc is None:
            continue
        if etwlib.num(e.get('Old TID'), -1) == tid:
            last_out[tid] = (e.qpc, e.get('Wait Reason', '?').strip())
        if etwlib.num(e.get('New TID'), -1) == tid and tid in last_out:
            q, why = last_out.pop(tid)
            off[why] += e.qpc - q
    if off:
        print('  off-CPU by wait reason (ms/s):')
        for w, v in off.most_common(8):
            print(f'    {v / 1e4 / span:8.2f}  {w}')
    return 0


INTERVAL = {'TotalCycles': 5e6, 'FRRetiredx86Instructions': 5e6, 'InstructionRetired': 5e6, 'DCAccess': 2e6,
            'ICMiss': 2e4, 'DcacheMisses': 5e4}


def cmd_miss(o):
    samples, images, other = stacklib.read(o.dump, keep=lambda s: bool(s.proc) and s.proc.lower() == o.process.lower(),
                                           symbols=o.syms)
    c = pick_threads(samples, o.process)
    if not c:
        print(f'INVALID: no sample of {o.process}'); return 3
    tid = o.tid or c.most_common(1)[0][0]
    by = collections.defaultdict(collections.Counter)      # source -> function -> samples
    bym = collections.defaultdict(collections.Counter)
    for s in samples:
        if s.tid == tid:
            by[s.source][s.frames[0]] += 1; bym[s.source][stacklib.module(s.frames[0])] += 1
    cyc = by.get('TotalCycles')
    ins_src = 'FRRetiredx86Instructions' if 'FRRetiredx86Instructions' in by else 'InstructionRetired'
    if not cyc or ins_src not in by:
        print(f'INVALID: tid {tid}: sources {sorted(by)}: needs TotalCycles and retired instructions'); return 3
    tc = sum(cyc.values())

    def rate(src, tab, f, per):
        if src not in tab:
            return None
        return tab[src][f] * INTERVAL.get(src, 1) / (max(1, tab['TotalCycles'][f]) * INTERVAL['TotalCycles']) * per
    avg = {src: sum(by[src].values()) * INTERVAL.get(src, 1) / (tc * INTERVAL['TotalCycles']) for src in by}
    print(f'== RT miss profile {o.process} tid {tid}: {tc} cycle samples; thread IPC {avg[ins_src]:.2f}'
          + '; DC and ICm columns: data-cache accesses and I-cache misses per cycle relative to the thread (1.00 = its'
          ' average; the absolute scale of the AMD counters is not verified)')
    print(f'  {"cycles %":>8s} {"IPC":>5s} {"DC x":>6s} {"ICm x":>6s}  function')

    def rows(tab, n):
        for f, v in tab['TotalCycles'].most_common(n):
            ipc = rate(ins_src, tab, f, 1)
            dc = rate('DCAccess', tab, f, 1) / avg['DCAccess'] if 'DCAccess' in avg and avg['DCAccess'] else None
            ic = rate('ICMiss', tab, f, 1) / avg['ICMiss'] if 'ICMiss' in avg and avg['ICMiss'] else None
            flag = ''
            if v / tc >= 0.02 and ipc is not None and ipc <= 0.5 * avg[ins_src] and (dc is None or dc >= 1.0):
                flag = '  stalls: low IPC with the data-cache busy (memory-bound candidate)'
            print(f'  {100 * v / tc:8.2f} {ipc if ipc is not None else 0:5.2f} {dc if dc is not None else 0:6.2f} '
                  f'{ic if ic is not None else 0:6.2f}  {f}{flag}')
    rows(by, o.top)
    print('  modules:')
    rows(bym, 10)
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('cmd', choices=['kernel', 'main', 'miss', 'threads'])
    ap.add_argument('dump')
    ap.add_argument('--process', default='DCS.exe')
    ap.add_argument('--tid', type=int)
    ap.add_argument('--fps', type=float)
    ap.add_argument('--top', type=int, default=25)
    ap.add_argument('--rules', default=DEFAULT_RULES)
    ap.add_argument('--symbols', nargs='?', const='', default=None, metavar='CACHE',
                    help='name DCS frames from the tools\\symbols maps (default cache: DCSC_SYMBOL_CACHE, else the '
                         "main checkout's .cache\\symbols); off when not given")
    o = ap.parse_args(argv)
    o.syms = load_symbols(o.symbols)
    return {'kernel': cmd_kernel, 'main': cmd_main, 'miss': cmd_miss, 'threads': cmd_threads}[o.cmd](o)


if __name__ == '__main__':
    sys.exit(main())
