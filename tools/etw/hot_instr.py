r"""Is a thread computing or waiting? Its leaf samples, instruction by instruction, in modules we have the files of.

  py -3 -I tools\etw\hot_instr.py --stacks a.json.gz [b.json.gz ...] --bin <dir with the DLLs> --modules dx11backend.dll,...
      [--payload <flown dll of a> <of b>] [--top 15] [--list N]

The timer samples the oldest instruction that has not retired: what it waits for is that instruction or the one before
it. Every sampled instruction gets one class, first match:
  lock   it or the one before is a locked or serialising instruction
  load   it or the one before reads memory through a pointer (not the stack, not a global)
  call   a call, return, jump through memory, prologue or epilogue instruction, or the first one after a call or entry
  other  the rest: arithmetic, compares, branches, stores
Nearly any code is full of loads, so the share of `load` alone proves nothing. Per basic block the script also works out
how many samples would be there if every instruction took the same time, and gives the excess: the time that piles up
(wait = (observed - n k/m) / (1 - k/m), k of the block's m instructions in the class). The truth lies between the two.
Functions inside an excluded range of the symbol maps (ED's protected code) are counted and never disassembled.
"""
import argparse
import bisect
import collections
import gzip
import json
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(os.path.dirname(HERE), 'symbols')]
CLASSES = ('lock', 'load', 'call', 'other')


def decode(code, base):
    """[(address, size, mnemonic, operands, is lock, pointer load, is call/ret/push/pop, ends a block, branch target)]"""
    import capstone
    from capstone import x86
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True
    out, frame = [], False
    for i in md.disasm(code, base):
        ops = i.operands
        mem = [o for o in ops if o.type == x86.X86_OP_MEM]
        if i.mnemonic == 'lea' and i.op_str.startswith('rbp, [rsp'):
            frame = True
        stack = {x86.X86_REG_RSP, x86.X86_REG_RIP} | ({x86.X86_REG_RBP} if frame else set())
        load = any(o.mem.base not in stack and (o.mem.base or o.mem.index) and o.access & 1 for o in mem) and i.mnemonic != 'lea'
        load = load and not i.mnemonic.startswith(('prefetch', 'nop'))
        lock = i.prefix[0] == 0xf0 or (i.mnemonic == 'xchg' and bool(mem)) or i.mnemonic in ('mfence', 'cpuid', 'lfence')
        g = set(i.groups)
        jump = capstone.CS_GRP_JUMP in g
        flow = capstone.CS_GRP_CALL in g or capstone.CS_GRP_RET in g or i.mnemonic in ('push', 'pop') or (jump and (bool(mem) or ops[0].type == x86.X86_OP_REG)) \
            or (i.mnemonic in ('sub', 'add') and i.op_str.startswith('rsp,'))
        tgt = ops[0].imm if jump and ops and ops[0].type == x86.X86_OP_IMM else None
        out.append((i.address, i.size, i.mnemonic, i.op_str, lock, load, flow, jump or capstone.CS_GRP_RET in g, tgt, capstone.CS_GRP_CALL in g))
    return out


def classify(ins):
    """One class per decoded instruction."""
    r = []
    for k, i in enumerate(ins):
        p = ins[k - 1] if k and not (ins[k - 1][7] and ins[k - 1][2] in ('jmp', 'ret')) else None
        if i[4] or (p and p[4]):
            r.append('lock')
        elif i[6] or k == 0 or (p and p[9]):
            r.append('call')
        elif i[5] or (p and p[5] and not p[6]):
            r.append('load')
        else:
            r.append('other')
    return r


def blocks(ins):
    """First indices of the basic blocks (calls end a block too: the callee's time is not in it)."""
    at = {i[0]: k for k, i in enumerate(ins)}
    s = {0}
    for k, i in enumerate(ins):
        if i[7] and k + 1 < len(ins):
            s.add(k + 1)
        if i[8] in at:
            s.add(at[i[8]])
    return sorted(s)


def excess(n, o, k, m):
    """Samples piled up in a class: n in the block, o of them in the class, which has k of its m instructions."""
    return 0.0 if k == m or not n else max(-n, (o - n * k / m) / (1 - k / m))


def analyse(ins, hist):
    """({class: samples}, {class: excess}) of one function; hist {address: samples}."""
    cl, at = classify(ins), {i[0]: k for k, i in enumerate(ins)}
    seen, exc = collections.Counter(), collections.Counter()
    st = blocks(ins)
    c = [0] * len(ins)
    for a, v in hist.items():
        if a in at:
            c[at[a]] += v
        else:
            seen['?'] += v
    for b, e in zip(st, st[1:] + [len(ins)]):
        n, m = sum(c[b:e]), e - b
        for x in CLASSES:
            idx = [j for j in range(b, e) if cl[j] == x]
            o = sum(c[j] for j in idx)
            seen[x] += o
            exc[x] += excess(n, o, len(idx), m) if idx else 0
    return seen, exc


class Image:
    def __init__(self, path):
        import pefile
        self.pe = pefile.PE(path, fast_load=True)
        self.pe.parse_data_directories([pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXCEPTION']])
        self.f = sorted((e.struct.BeginAddress, e.struct.EndAddress) for e in self.pe.DIRECTORY_ENTRY_EXCEPTION)
        self.s = [x[0] for x in self.f]
        self.t = self.pe.FILE_HEADER.TimeDateStamp

    def chunk(self, rva):
        k = bisect.bisect_right(self.s, rva) - 1
        return self.f[k] if k >= 0 and rva < self.f[k][1] else None

    def leaf(self, rva):
        """Bounds of a function without unwind data: from the end of the padding before rva to the padding after it."""
        k = bisect.bisect_right(self.s, rva) - 1
        a = self.f[k][1] if k >= 0 else rva & ~0xfff
        b = self.f[k + 1][0] if k + 1 < len(self.f) else rva + 0x1000
        a, b = max(a, rva - 0x1000), min(b, rva + 0x1000)
        c = self.code(a, b)
        for s in [x for x in range(rva & ~15, a - 1, -16) if x == a or c[x - a - 1] in (0xcc, 0x90, 0xc3)] + [a]:
            ins = []
            for i in decode(c[s - a:], s):  # one function: ends at the padding
                if i[2] == 'int3':
                    break
                ins.append(i)
            if ins and ins[0][2] != 'nop' and any(i[0] == rva for i in ins) and not any(
                    i[2] == 'ret' and i[0] + i[1] <= rva and c[i[0] + i[1] - a] == 0xcc for i in ins):
                return s, ins[-1][0] + ins[-1][1]
        return None

    def code(self, a, b):
        return self.pe.get_data(a, b - a)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--stacks', nargs='+', required=True)
    ap.add_argument('--payload', nargs='*', default=[])
    ap.add_argument('--names', nargs='*', default=[])
    ap.add_argument('--bin', required=True)
    ap.add_argument('--modules', required=True)
    ap.add_argument('--top', type=int, default=15)
    ap.add_argument('--list', type=int, default=0, help='print the N hottest instructions of each top function')
    o = ap.parse_args(argv)
    import symload
    from payload_by_pass import is_payload
    sm = symload.SymbolMaps()
    want = o.modules.lower().split(',')
    hist, total = collections.defaultdict(collections.Counter), 0
    for j, p in enumerate(o.stacks):
        with gzip.open(p, 'rt', encoding='utf-8') as fh:
            d = json.load(fh)
        im = sorted(d['images'], key=lambda x: x[0])
        st = [i[0] for i in im]
        for _, _, s in d['samples']:
            total += 1
            a = int(d['frames'][s[0]].partition('|')[0], 16)
            k = bisect.bisect_right(st, a) - 1
            if k >= 0 and im[k][0] <= a < im[k][1]:
                m = im[k][2]
                if m in want:
                    hist[m][a - im[k][0]] += 1
                elif is_payload(m) and j < len(o.payload):
                    hist[f'payload {j}'][a - im[k][0]] += 1
    grand, gexc, lseen, lexc = (collections.Counter() for _ in range(4))
    for m, h in sorted(hist.items()):
        pay = m.startswith('payload')
        img = Image(o.payload[int(m.split()[1])] if pay else os.path.join(o.bin, m))
        names = {int(k, 16): v[-1][0] for k, v in json.load(open(o.names[int(m.split()[1])], encoding='utf-8')).items()} if pay and o.names else {}
        fn, prot, none, leaves = collections.defaultdict(collections.Counter), 0, 0, set()
        for r, v in h.items():
            n = names.get(r, 'payload') if pay else sm.name(m, r, img.t)
            c = img.chunk(r)
            if not c and n != '<excluded>' and (c := next((q for q in leaves if q[0] <= r < q[1]), None) or img.leaf(r)):
                leaves.add(c)
            if n == '<excluded>' or (c and not pay and sm.name(m, c[0], img.t) == '<excluded>'):
                prot += v
            elif not c:
                none += v
            else:
                fn[c][r] += v
        res = []
        for c, x in fn.items():
            ins = decode(img.code(*c), c[0])
            s, e = analyse(ins, x)
            n = sum(x.values())
            name = collections.Counter(names.get(r, '?') for r in x).most_common(1)[0][0] if pay else (sm.name(m, c[0], img.t) or hex(c[0]))
            res.append((n, name, c, s, e, ins, x))
        res.sort(key=lambda t: -t[0])
        ts, te = collections.Counter(), collections.Counter()
        for r in res:
            ts.update(r[3]), te.update(r[4])
            if r[2] in leaves:
                lseen.update(r[3]), lexc.update(r[4])
        grand.update(ts), gexc.update(te)
        grand['protected'] += prot
        grand['no unwind data'] += none
        n = sum(h.values())
        print(f'\n{m}: {n} samples = {100 * n / total:.1f} % of the thread; protected {prot}, no unwind data {none}, {len(res)} functions; '
              + ', '.join(f'{x} {100 * ts[x] / total:.2f} (excess {100 * te[x] / total:.2f})' for x in CLASSES) + ' % of the thread')
        for n, name, c, s, e, ins, x in res[:o.top]:
            print(f'  {n:5} {name[:60]:60} 0x{c[0]:x}+{c[1] - c[0]:<5} ' + ' '.join(f'{k} {s[k]}({e[k]:.0f})' for k in CLASSES))
            if o.list:
                at = {i[0]: k for k, i in enumerate(ins)}
                for r, v in x.most_common(o.list):
                    if r in at:
                        k = at[r]
                        print(f'        {v:4} 0x{r:x}  ' + ' ; '.join(f'{i[2]} {i[3]}' for i in ins[max(0, k - 3):k]) + f'  >> {ins[k][2]} {ins[k][3]}')
    print('\nof these, functions without unwind data: ' + ', '.join(
        f'{x} {100 * lseen[x] / total:.2f} (excess {100 * lexc[x] / total:.2f})' for x in CLASSES) + ' % of the thread')
    print(f'\nthread: {total} samples')
    for x in CLASSES + ('protected', 'no unwind data', '?'):
        print(f'  {x:15} {grand[x]:6} = {100 * grand[x] / total:5.2f} % +- {100 * math.sqrt(grand[x]) / total:.2f}   excess {100 * gexc[x] / total:5.2f} %')
    return 0


if __name__ == '__main__':
    sys.exit(main())
