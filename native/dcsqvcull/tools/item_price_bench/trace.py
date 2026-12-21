"""Writes the commands of one recorded G-buffer view as a list of terrain items for item_price_bench.cpp.

    py -3 -I trace.py <gdd_events.csv> <pass id> <out.txt>

The input is a frame captured by the archived gpu_dedup.h: every draw with the bindings its shaders read, and every UpdateSubresource.
Kept: the terrain patches (DrawIndexed from metaShader) and Instancer2 items (DrawIndexedInstancedIndirect from edterrainGraphics41).
Per item only what changed against the item before it, as numbers; no address, name or content of DCS's.

    I <0 patch | 1 instancer> <index count>
    U <buffer> <bytes>                      one UpdateSubresource before the draw
    V <shader> / P <shader>                 another vertex / pixel shader
    C <stage 0 VS, 1 PS> <slot> <buffer>    another constant buffer
    T <stage> <slot> <view>                 another shader resource (0: the slot is not read by this item)
    B <slot> <buffer>                       another vertex buffer        X <buffer>   another index buffer
"""
import csv
import re
import statistics as st
import sys

TOK = re.compile(r'(\S+?)=([SR])(\d+)')


def main(src, pas, out):
    issuer = {}
    with open(src.replace('gdd_events', 'gdd_issuer'), newline='') as f:
        for r in csv.DictReader(f):
            issuer[r['id']] = r['a'] + ' ' + r['b']
    kinds = {}
    for i, n in issuer.items():
        if 'edterrainGraphics41.dll+0xb4518' in n:
            kinds[('drawIdxInstInd', i)] = 1
        if 'metaShader.dll' in n:
            kinds[('drawIdx', i)] = 0
    ups, items, last = [], [], {}
    with open(src, newline='') as f:
        for r in csv.reader(f):
            if r[0] != '0' or r[4] != pas:
                continue
            if r[2] == 'update':
                ups.append((int(r[18]), int(r[19])))
                continue
            k = kinds.get((r[2], r[6]))
            if k is None:
                if r[2].startswith('draw'):
                    ups = []
                continue
            now = {}
            for name, _, num in TOK.findall(r[28].split(' rt0=')[0]):
                m = re.fullmatch(r'(VS|PS|ib|vb\d+|[ct][VP]\d+)', name)
                if m:
                    now[name] = int(num)
            now['ib'] = now.get('ib', 0)
            ch = [(n, v) for n, v in now.items() if last.get(n) != v]
            ch += [(n, 0) for n in last if n[0] == 't' and n not in now and last[n]]
            items.append((k, int(r[18]), ups, ch))
            last.update(now), last.update({n: v for n, v in ch if v == 0})
            ups = []
    lines, per = [], []
    for k, n, u, ch in items:
        lines.append(f'I {k} {n}')
        lines += [f'U {a} {b}' for a, b in u]
        c = dict(shader=0, cb=0, srv=0, vb=0, ib=0)
        for name, v in sorted(ch):
            if name in ('VS', 'PS'):
                lines.append(f'{name[0]} {v}')
                c['shader'] += 1
            elif name[0] in 'ct':
                s = 0 if name[1] == 'V' else 1
                lines.append(f'{"C" if name[0] == "c" else "T"} {s} {name[2:]} {v}')
                c['cb' if name[0] == 'c' else 'srv'] += 1
            elif name == 'ib':
                lines.append(f'X {v}')
                c['ib'] += 1
            else:
                lines.append(f'B {name[2:]} {v}')
                c['vb'] += 1
        per.append((k, len(u), sum(b for _, b in u), c))
    with open(out, 'w', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')
    for k, name in ((0, 'patches'), (1, 'instancers')):
        p = [x for x in per if x[0] == k]
        if p:
            q = {n: st.mean(x[3][n] for x in p) for n in p[0][3]}
            print(f'pass {pas} {name}: {len(p)} items; per item: uploads {st.mean(x[1] for x in p):.2f} ({st.mean(x[2] for x in p):.0f} B), '
                  + ', '.join(f'{n} {v:.2f}' for n, v in q.items()))


if __name__ == '__main__':
    main(*sys.argv[1:4])
