"""G8b: instructions retired per frame block from ETW hardware counters, A/B verdict. Read only.

Usage:
  py -3 -I pmcblocks.py <dump.txt> --blocks <pmcblocks.tsv | DcsQvCull.log> [--scope rt|process] [--metric instr|cycles]
                        [--run N] [--group K] [--min 8] [--aa-mde 1.5]

Inputs
  dump.txt  the dumper text of an etwcap.ps1 -Profile pmc capture: every CSwitch carries InstructionRetired and
            TotalCycles of its CPU (xperf -pmc ... CSWITCH strict). On this PC (Ryzen 7 9800X3D, xperf 10.0.28000) the
            values are per-CPU running counts: the change between two switches on one CPU belongs to the thread that
            ran in between (the Old TID of the later switch). Checked on an idle trace: cycles / time 4.7-5.2 GHz.
  blocks    the payload's frame blocks (format "pmcblocks v1", defined here for the instr agent's G8b hook points):
              # pmcblocks v1 qpcfreq=<Hz> pid=<pid> lever=<name> mode=<A/B|A/A> frames=<N> guard=<G>
              run<TAB>cycle<TAB>arm<TAB>tid<TAB>qpc_start<TAB>qpc_end<TAB>frames
            one row per block, arm on|off, tid = the render thread, qpc_start / qpc_end = QPC at the first / last
            counted frame boundary of the block (after the guard frames), frames = frames counted in between. A header
            line opens each run. The same rows may sit in DcsQvCull.log as
              "pmc block: run=<r> cycle=<c> arm=<on|off> tid=<t> qpc=<a>..<b> frames=<n>"
            and the run header as "pmc blocks: start run=<r> lever=<name> mode=<A/B|A/A> frames=<N> guard=<G> pid=<p>".
            Optional ETW markers (DcsControl-Bench provider, event "FrameBlock", fields run, cycle, arm, edge, qpc) are
            not needed: the trace's raw timestamps are the QPC (etwcap.ps1 records with the PerfCounter clock).

Metric: thread cycles (default, TotalCycles: time-like, includes cache-miss stalls) or instructions retired
(--metric instr, a secondary signal only: blind to stalls and waits, REVIEW-2) per frame, in millions, by the render
thread (--scope rt) or by every thread of the process (--scope process: catches work a lever moves to other threads,
the blind spot of frame_ab.py's rt). The primary G8 verdict stays frame_ab.py --metric rt (QueryThreadCycleTime with
block alternation); this tool adds the process scope and the instruction count beside it.
A running interval that straddles a block edge is split in proportion to time (the share so split is reported).

Pairs and verdicts: frame_ab.py's rules. d = ON - OFF per cycle; batch means of K cycles (--group, default 4); mean,
sd, 95 % CI, MDE; A/A runs (mode A/A) must PASS (CI contains 0) before an A/B run of the same lever and block size
counts; an A/A MDE over --aa-mde x the A/B MDE makes the A/B INVALID.
  GO / NO-GO / NOT RESOLVED (A/B), A/A PASS / A/A FAIL, INVALID (fewer than --min batches, no counters in a block,
  the pid / tid not in the trace).
Exit (the last A/B run, else the last A/A run): 0 GO or A/A PASS, 1 NO-GO, 2 NOT RESOLVED, 3 INVALID, 4 A/A FAIL.
"""
import argparse, bisect, collections, os, re, statistics, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import etwlib

EXIT = {'GO': 0, 'A/A PASS': 0, 'NO-GO': 1, 'NOT RESOLVED': 2, 'INVALID': 3, 'A/A FAIL': 4}
HEAD_TSV = re.compile(r'^#\s*pmcblocks v1\s+(.*)$')
HEAD_LOG = re.compile(r'pmc blocks: start (.*)$')
ROW_LOG = re.compile(r'pmc block: run=(\d+) cycle=(\d+) arm=(on|off) tid=(\d+) qpc=(\d+)\.\.(\d+) frames=(\d+)')


def kv(s):
    return dict(re.findall(r'(\w+)=(\S+)', s))


def load_blocks(path):
    """{run: {'meta': {...}, 'rows': [(cycle, arm, tid, qa, qb, frames)]}}; a run id seen again opens a new session."""
    runs, cur, session = collections.OrderedDict(), None, 0
    for line in open(path, encoding='utf-8', errors='replace'):
        m = HEAD_TSV.match(line) or HEAD_LOG.search(line)
        if m:
            meta = kv(m.group(1))
            rid = int(meta.get('run', len(runs) + 1))
            if (session, rid) in runs:
                session += 1
            cur = (session, rid)
            runs[cur] = {'meta': meta, 'rows': []}
            continue
        m = ROW_LOG.search(line)
        if m:
            r = (int(m.group(2)), m.group(3), int(m.group(4)), int(m.group(5)), int(m.group(6)), int(m.group(7)))
            key = (session, int(m.group(1)))
        else:
            p = line.rstrip('\r\n').split('\t')
            if len(p) < 7 or not p[0].isdigit():
                continue
            r = (int(p[1]), p[2].strip(), int(p[3]), int(p[4]), int(p[5]), int(p[6]))
            key = (session, int(p[0]))
        if key not in runs:
            runs[key] = {'meta': {}, 'rows': []}
        runs[key]['rows'].append(r)
    return runs


def load_intervals(dump, tids, pid):
    """Running intervals with counter deltas: {'rt': {tid: [(qa, qb, dI, dC)]}, 'proc': [(qa, qb, dI, dC)]}."""
    last = {}            # cpu -> (qpc, instr, cycles)
    pend = None
    per_tid = collections.defaultdict(list)
    proc = []
    seen_pid = False
    neg = 0
    for e in etwlib.events(dump, {'Pmc', 'CSwitch'}):
        if e.name == 'Pmc':
            pend = e
            continue
        if pend is None or e.qpc is None or e.cpu is None:
            pend = None
            continue
        try:
            ins, cyc = int(pend.v[1]), int(pend.v[2])
        except (IndexError, ValueError):
            pend = None
            continue
        pend = None
        prev = last.get(e.cpu)
        last[e.cpu] = (e.qpc, ins, cyc)
        if prev is None:
            continue
        di, dc = ins - prev[1], cyc - prev[2]
        if di < 0 or dc < 0:
            neg += 1
            continue
        old = etwlib.num(e.get('Old TID'), -1)
        _, opid = etwlib.split_proc(e.get('Old Process Name ( PID)', ''))
        iv = (prev[0], e.qpc, di, dc)
        if old in tids:
            per_tid[old].append(iv)
        if pid is not None and opid == pid:
            seen_pid = True
            proc.append(iv)
    for v in per_tid.values():
        v.sort()
    proc.sort()
    return per_tid, proc, seen_pid, neg


class Index:
    """Intervals sorted by start, with the longest one's length: every interval that can reach qa starts after
    qa - longest (the process scope has overlapping intervals, one per CPU)."""
    def __init__(self, ivs):
        self.ivs = ivs
        self.starts = [x[0] for x in ivs]
        self.longest = max((x[1] - x[0] for x in ivs), default=0)


def block_sum(ix, qa, qb):
    """(instructions, cycles, share of the total split at an edge) over [qa, qb]."""
    ivs = ix.ivs
    i = bisect.bisect_left(ix.starts, qa - ix.longest)
    ins = cyc = split = 0.0
    while i < len(ivs) and ivs[i][0] < qb:
        a, b, di, dc = ivs[i]
        i += 1
        if b <= qa or b <= a:
            continue
        ov = min(b, qb) - max(a, qa)
        if ov <= 0:
            continue
        fr = ov / (b - a)
        ins += di * fr; cyc += dc * fr
        if fr < 1:
            split += di * fr
    return ins, cyc, (split / ins if ins else 0.0)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('dump')
    ap.add_argument('--blocks', required=True)
    ap.add_argument('--scope', choices=['rt', 'process'], default='rt')
    ap.add_argument('--metric', choices=['instr', 'cycles'], default='cycles')
    ap.add_argument('--pid', type=int)
    ap.add_argument('--run', type=int)
    ap.add_argument('--group', type=int, default=4)
    ap.add_argument('--min', type=int, default=8)
    ap.add_argument('--aa-mde', type=float, default=1.5)
    o = ap.parse_args(argv)
    runs = load_blocks(o.blocks)
    if not runs:
        print(f'INVALID: no pmcblocks rows in {o.blocks}'); return 3
    tids = {r[2] for v in runs.values() for r in v['rows']}
    pid = o.pid or next((int(v['meta']['pid']) for v in runs.values() if 'pid' in v['meta']), None)
    per_tid, proc, seen_pid, neg = load_intervals(o.dump, tids, pid)
    if o.scope == 'process' and not seen_pid:
        print(f'INVALID: pid {pid} not in the trace (--pid)'); return 3
    if not any(per_tid.values()) and o.scope == 'rt':
        print(f'INVALID: none of the render-thread ids {sorted(tids)} ran in the trace'); return 3
    if neg:
        print(f'  note: {neg} counter step(s) went backwards (dropped)')
    idx = 0 if o.metric == 'instr' else 1
    ixs = {t: Index(v) for t, v in per_tid.items()}
    pix = Index(proc)
    res = {}
    for key, run in runs.items():
        meta = run['meta']
        cyc = collections.defaultdict(dict)
        splits = []
        for c, arm, tid, qa, qb, fr in run['rows']:
            s = block_sum(pix if o.scope == 'process' else ixs.get(tid, Index([])), qa, qb)
            if fr <= 0 or s[0] <= 0:
                continue
            cyc[c][arm] = ((s[idx]) / fr / 1e6, s[0] / s[1] if s[1] else 0.0)
            splits.append(s[2])
        d = [v['on'][0] - v['off'][0] for c, v in sorted(cyc.items()) if 'on' in v and 'off' in v]
        offs = [v['off'][0] for v in cyc.values() if 'off' in v]
        k = max(1, o.group)
        b = [statistics.fmean(d[i:i + k]) for i in range(0, len(d) - k + 1, k)] if k > 1 else d
        s = etwlib.paired_stats(b)
        aa = meta.get('mode') == 'A/A'
        if s['n'] < max(2, o.min):
            v = 'INVALID'
        elif s['lo'] <= 0 <= s['hi']:
            v = 'A/A PASS' if aa else 'NOT RESOLVED'
        else:
            v = 'A/A FAIL' if aa else ('GO' if s['hi'] < 0 else 'NO-GO')
        res[key] = (v, s, meta, len(d), statistics.fmean(offs) if offs else 0.0,
                    (statistics.pstdev(offs) / statistics.fmean(offs)) if len(offs) > 1 and statistics.fmean(offs) else 0.0,
                    statistics.fmean(splits) if splits else 0.0)
    unit = 'M instr/frame' if o.metric == 'instr' else 'M cycles/frame'
    aa_pass, aa_fail = {}, set()
    for key, (v, s, meta, *_rest) in res.items():
        g = (key[0], meta.get('lever'), meta.get('frames'), meta.get('guard'))
        if meta.get('mode') == 'A/A':
            if v == 'A/A PASS':
                aa_pass[g] = min(aa_pass.get(g, float('inf')), s['mde'])
            elif v == 'A/A FAIL':
                aa_fail.add(g)
    last_ab = last_aa = None
    for key, (v, s, meta, npairs, off_mean, off_cv, split) in res.items():
        if o.run is not None and key[1] != o.run:
            continue
        g = (key[0], meta.get('lever'), meta.get('frames'), meta.get('guard'))
        note = ''
        if meta.get('mode') != 'A/A' and v != 'INVALID':
            if g in aa_fail:
                v, note = 'A/A FAIL', ' (an A/A run of this lever failed)'
            elif g not in aa_pass:
                v, note = 'INVALID', ' (no passing A/A run of this lever and block size)'
            elif aa_pass[g] > o.aa_mde * s['mde']:
                v, note = 'INVALID', f' (A/A too weak: MDE {aa_pass[g]:.4f} > {o.aa_mde:g} x {s["mde"]:.4f})'
        if meta.get('mode') == 'A/A':
            last_aa = v
        else:
            last_ab = v
        print(f'run {key[1]} {meta.get("lever", "?")} {meta.get("mode", "?")} {o.scope} {o.metric}: OFF {off_mean:.3f} {unit} '
              f'(cv {100 * off_cv:.2f} %), ON-OFF {s["mean"]:+.4f} [CI 95 % {s["lo"]:+.4f}..{s["hi"]:+.4f}] '
              f'({100 * s["mean"] / off_mean if off_mean else 0:+.3f} %), {s["n"]} batches of {o.group} from {npairs} cycles, '
              f'MDE {s["mde"]:.4f} ({100 * s["mde"] / off_mean if off_mean else 0:.3f} %), sign {s["neg"]}-/{s["pos"]}+, '
              f'edge-split share {100 * split:.1f} % -> {v}{note}')
    final = last_ab if last_ab is not None else last_aa
    return EXIT.get(final, 3)


if __name__ == '__main__':
    sys.exit(main())
