r"""Which functions of our payload DLL spend the render thread's time, under which render pass, from one thread's samples.

  py -3 -I tools\etw\rt_stacks.py --dump <dump.txt> --tid <tid> --out s.json.gz        (once per capture)
  py -3 -I tools\etw\payload_by_pass.py --stacks s.json.gz --dll <flown payload> --built <same commit, /Zi> [--budget
      <DcsQvCull.log> [--from HH:MM:SS --to HH:MM:SS]] [--busy <ms>] [--names names.json] [--json out.json]

Row: payload function x pass. A sample belongs to the payload function that was executing, or that had called (with no
DCS frame in between) the code that was executing; DCS code below a hook is DCS's and is never charged to the hook:
  own     the sampled instruction is in the payload
  crt     memcmp / memcpy / CRT / ntdll called by the function
  d3d     d3d11 and the display driver called by it (the call DCS made, forwarded, and the calls the hook adds)
  kernel  page faults, interrupts and the profiler's own stack walk on top of the function
Pass: the top-level pass's execute (its frame below BaseRenderingPass::execute) or our hook around it. DCS's simple
passes share one execute (GraphicsCore sub_a95b0): terrain objects drawn there are the flat shadows (checked against the
budget), the rest is transparent with a little forward and overlay.
Milliseconds: the row's share of its pass's samples x the pass's ms in the frame budget lines of --from / --to (frames
outside the capture: the profiler slows the thread); without a budget, its share of all samples x --busy.
Error: one standard deviation of the sample count (Poisson). Frames in ED's protected functions print as <excluded>.
"""
import argparse
import bisect
import collections
import gzip
import json
import math
import os
import re
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(os.path.dirname(HERE), 'symbols')]

DCS = {'visualizer.dll', 'edcore.dll', 'graphicscore.dll', 'scenerenderer.dll', 'edterraingraphics41.dll', 'dx11backend.dll',
       'metashader.dll', 'ngmodel.dll', 'scene.dll', 'modeldesc.dll', 'effects.dll', 'effects2.dll', 'posteffects.dll',
       'renderer.dll', 'graphicsvista.dll', 'animator.dll', 'dcs.exe', 'edterrain4.dll', 'enlight.dll', 'cockpitbase.dll',
       'spacerenderer.dll', 'imgui.dll', 'dxgui.dll'}
CRT = ('ntdll.dll', 'ucrtbase.dll', 'kernel32.dll', 'kernelbase.dll', 'msvcp')
BUCKETS = ('gbuffer', 'cascades', 'flat', 'transparent', 'terrain', 'other passes', 'cull', 'outside', 'no stack')
BUDGET = {'gbuffer': ('gbuffer',), 'cascades': ('cascades',), 'flat': ('flat',), 'transparent': ('transparent',), 'terrain': ('terrain',),
          'other passes': ('forward', 'post', 'dlss', 'other'), 'cull': ('cull',), 'outside': ('start', 'topass', 'between', 'xr')}


def is_payload(m):
    return m.startswith('active_') or m.startswith('dcsqvcullpayload')


def kind(m):
    if is_payload(m):
        return 'own'
    if m in ('d3d11.dll', 'dxgi.dll', 'd3d11_3sdklayers.dll') or m.startswith('nvwgf') or m.startswith('nvldumd'):
        return 'd3d'
    if m.startswith('vcruntime') or m.startswith(CRT):
        return 'crt'
    if m.endswith('.sys') or m in ('ntoskrnl.exe', 'hal.dll'):
        return 'kernel'
    return 'dcs' if m in DCS else 'other'


class Frames:
    """Resolved frames of an rt_stacks file: (module, rva, name)."""

    def __init__(self, d, sm=None, payload=None):
        im = sorted(d['images'], key=lambda x: x[0])
        st = [i[0] for i in im]
        self.f = []
        for s in d['frames']:
            a, _, t = s.partition('|')
            a = int(a, 16)
            k = bisect.bisect_right(st, a) - 1
            if k >= 0 and im[k][0] <= a < im[k][1]:
                m, r = im[k][2], a - im[k][0]
                n = sm.name(m, r, None) if sm and m in DCS else None
                if n is None:
                    x = t.partition('!')[2]
                    n = x if x and not x.startswith('0x') and x != 'Unknown' else ''
            else:
                m, r, n = t.split('!')[0].strip('"').lower(), None, t.partition('!')[2]
            self.f.append((m, r, n))
        self.payload = payload or {}

    def chain(self, i, leaf):
        """The payload frame's inline chain [[function, file, line], ...]; a return address is read one byte back."""
        r = self.f[i][1]
        return self.payload.get(r if leaf else r - 1) or [[f'+0x{r:x}', '', 0]]

    def name(self, i, leaf):
        m, r, n = self.f[i]
        return self.chain(i, leaf)[-1][0] if is_payload(m) else n


def bucket(frames, s):
    """The pass bucket of one stack (frame indices, innermost first)."""
    nm = [(frames.f[i][0], frames.name(i, k == 0)) for k, i in enumerate(s)]
    top = [k for k, (m, n) in enumerate(nm) if 'BaseRenderingPass::execute' in n]
    if not top:
        if any('ctiming::HookAggregated' in n or 'collectRenderablesAggregated' in n for _, n in nm):
            return 'cull'
        return 'outside' if any(m == 'visualizer.dll' for m, _ in nm) else 'no stack'
    inner = nm[:top[-1]][::-1]
    n = inner[0][1] if inner else ''
    if n.startswith('gbpass::'):
        return 'gbuffer'
    if n.startswith('shadowpass::'):
        return 'cascades'
    if 'sub_a95b0' in n:
        return 'flat' if any('TerrainRenderable::render' in x for _, x in inner) else 'transparent'
    if 'TerrainModule' in n or 'sub_ac480' in n:
        return 'terrain'
    return 'other passes'


LIB = {'memcmp', 'memcpy', 'memset', 'memmove', 'strlen', 'strcmp', '__security_check_cookie', '_guard_dispatch_icall_nop', '__chkstk'}


def charge(frames, s):
    '''(payload function frame's position in the stack, own / crt / d3d / kernel) or (None, the leaf's kind).'''
    k0 = None
    for k, i in enumerate(s):
        t = kind(frames.f[i][0])
        if t == 'own':
            if frames.name(i, k == 0) in LIB:      # the payload's own static copy of the CRT: its caller's
                k0 = k0 or 'crt'
                continue
            return k, k0 or 'own'
        if t in ('dcs', 'other'):
            return None, k0 or t
        k0 = k0 or t
    return None, k0


def table(frames, samples):
    """rows {(function, bucket): Counter(kind)}, {bucket: samples}, {bucket: Counter(leaf kind)}."""
    rows, tot, leaf = collections.defaultdict(collections.Counter), collections.Counter(), collections.defaultdict(collections.Counter)
    for _, _, s in samples:
        b = bucket(frames, s)
        tot[b] += 1
        leaf[b][kind(frames.f[s[0]][0])] += 1
        k, t = charge(frames, s)
        if k is not None:
            rows[(frames.name(s[k], k == 0), b)][t] += 1
    return rows, tot, leaf


def budget(path, t0, t1):
    """{bucket: median ms per frame} of the frame budget lines between two clock times."""
    v = collections.defaultdict(list)
    with open(path, encoding='utf-8', errors='replace') as fh:
        for line in fh:
            if 'frame budget: v=1' in line and t0 <= line[:8] <= t1:
                f = dict(re.findall(r'(\w+)=([0-9.]+)', line))
                for b, ks in BUDGET.items():
                    v[b].append(sum(float(f.get(k, 0)) for k in ks))
    return {b: statistics.median(x) for b, x in v.items()}


def payload_names(frames, dll, built, cache):
    import pdb_names
    same = pdb_names.same_code(dll, built)
    if not same['pdata'] or same['longest'] > 4:
        raise SystemExit(f'the built DLL is not the flown code: {same}')
    if cache and os.path.exists(cache):
        return {int(k, 16): v for k, v in json.load(open(cache, encoding='utf-8')).items()}, same
    r = [x for m, a, _ in frames.f if is_payload(m) and a is not None for x in (a, a - 1)]
    n = pdb_names.names(built, r)
    if cache:
        json.dump({hex(k): v for k, v in n.items()}, open(cache, 'w', encoding='utf-8'))
    return n, same


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    for a in ('--stacks', '--dll', '--built'):
        ap.add_argument(a, required=True)
    for a in ('--budget', '--names', '--json'):
        ap.add_argument(a)
    ap.add_argument('--from', dest='t0', default='00:00:00')
    ap.add_argument('--to', dest='t1', default='99')
    ap.add_argument('--busy', type=float, default=0)
    ap.add_argument('--top', type=int, default=45)
    o = ap.parse_args(argv)
    import symload
    with gzip.open(o.stacks, 'rt', encoding='utf-8') as fh:
        d = json.load(fh)
    fr = Frames(d, symload.SymbolMaps())
    fr.payload, same = payload_names(fr, o.dll, o.built, o.names)
    rows, tot, leaf = table(fr, d['samples'])
    n = sum(tot.values())
    ms = budget(o.budget, o.t0, o.t1) if o.budget else {}
    per = {b: (ms[b] / tot[b] if b in ms and tot[b] else (o.busy / n)) for b in tot}
    print(f'{n} samples; built DLL against the flown one: {same}')
    print('pass          samples  ms/frame  own payload  crt+kernel+d3d under it  | leaf share: dcs d3d own crt kernel other')
    for b in BUCKETS:
        if tot[b]:
            own = sum(c['own'] for (f, x), c in rows.items() if x == b)
            rest = sum(sum(c.values()) - c['own'] for (f, x), c in rows.items() if x == b)
            print(f'{b:13} {tot[b]:7} {tot[b] * per[b]:8.2f} {own * per[b]:8.2f} ({own}) {rest * per[b]:8.2f} ({rest})   | '
                  + ' '.join(f'{100 * leaf[b][k] / tot[b]:5.1f}' for k in ('dcs', 'd3d', 'own', 'crt', 'kernel', 'other')))
    print(f'own total {sum(c["own"] * per[b] for (f, b), c in rows.items()):.2f} ms, {sum(c["own"] for c in rows.values())} samples')
    order = sorted(rows.items(), key=lambda x: -(x[1]['own'] + x[1]['crt']) * per[x[0][1]])
    print('\nfunction x pass                                                   own ms   +-     n   crt   d3d  kernel (ms)')
    for (f, b), c in order[:o.top]:
        p = per[b]
        print(f'{f[:48]:48} {b:13} {c["own"] * p:7.3f} {math.sqrt(c["own"]) * p:5.3f} {c["own"]:5} {c["crt"] * p:6.3f} {c["d3d"] * p:6.3f} {c["kernel"] * p:6.3f}')
    if o.json:
        json.dump({'per': per, 'tot': tot, 'rows': [[f, b, dict(c)] for (f, b), c in order]}, open(o.json, 'w'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
