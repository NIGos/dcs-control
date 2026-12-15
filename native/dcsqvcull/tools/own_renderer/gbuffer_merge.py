"""Terrain draws of the four G-buffer views in a GpuDedup capture (R26 section 11): merging, and what changes per view or frame.

Questions 1 and 2 of OWN-RENDERER.md. Per G-buffer view:
  - terrain draws by kind (patch = direct indexed draw from metaShader / edterrainGraphics41, instancer = indirect draw);
  - draws left when neighbours merge, the order unchanged, and when the order may change inside the view. Four keys:
      full    shaders, state, samplers, textures, buffers and the item's own constant bytes are equal: a longer or
              instanced draw can replace them with DCS's shaders, if the index ranges allow it (counted apart);
      bind    the same without the item's constants: needs shaders of ours that fetch them per draw, and for indirect
              draws a multi-draw call, which D3D11 does not have (only a vendor extension);
      pool    as bind, vertex and index buffers left out: needs a copy of DCS's geometry in buffers of ours;
      shader  shaders, state and samplers only: needs textures in one array or heap, which D3D11 cannot bind;
  - for the same item (same geometry and arguments) in the partner eye, in the focus view of the same eye and in the next
    frame: how often its own constants and its textures differ, and which constant words.

Usage: py -3 -I gbuffer_merge.py <folder with gdd_*.csv> | --self-test
Textures are told apart by resource, not by view: the capture does not name the mip view.
"""

import collections
import os
import re
import sys

LEVELS = ('full', 'bind', 'pool', 'shader')
VIEWS = ('LP', 'RP', 'LF', 'RF')
DRAWS = {'draw', 'drawIdx', 'drawInst', 'drawIdxInst', 'drawIdxInstInd', 'drawInstInd'}
CB = re.compile(r'^c([VHDGP])(\d+)=R(\d+)@(\d+)\+(\d+):([0-9a-f]+)$')
TERRAIN = ('edterrainGraphics41.dll', 'metaShader.dll')
OWN_SLOTS = 5  # slots 5 and up hold the pass's shared buffers (b5-b12), the same for all items of a view


def lines(path):
    with open(path, encoding='utf-8', errors='replace') as f:
        f.readline()
        for s in f:
            yield s.rstrip('\n')


class Draw:
    __slots__ = ('kind', 'sh', 'state', 'samp', 'tex', 'glob', 'geo', 'args', 'own', 'empty', 'ds', 'terrain', 'inst')


def parse(p, ix, issuers):
    d = Draw()
    d.kind = p[ix['kind']]
    d.inst = d.kind.endswith('Ind')
    d.terrain = issuers.get(p[ix['issuer']], '') in TERRAIN
    d.sh, d.samp = p[ix['hSh']], p[ix['hSamp']]
    d.args = tuple(p[ix['a%d' % k]] for k in range(5))
    d.empty = d.inst and p[ix['ia1']] == '0'
    tex, glob, geo, own = [], [], [], []
    d.ds, rest = '', []
    for t in p[-1].strip('" ').split():
        name, _, val = t.partition('=')
        if t[0] == 't':
            (glob if int(re.sub(r'\D', '', name)) >= 64 else tex).append(name + '=' + val.split(':')[0])
        elif t[0] == 'c':
            m = CB.match(t)
            if m and int(m.group(2)) < OWN_SLOTS:
                own.append((m.group(1) + m.group(2), m.group(6)))
        elif name[:2] in ('vb', 'ib'):
            geo.append(name + '=' + val.split(':')[0])
        elif name == 'arg':
            d.args = (val.split(':')[0],)
        elif name in ('ds', 'bs', 'rs', 'il', 'top'):
            rest.append(t)
            if name == 'ds':
                d.ds = val
    d.state = ' '.join(rest)
    d.tex, d.glob, d.geo, d.own = tuple(tex), tuple(glob), tuple(geo), tuple(sorted(own))
    return d


def load(folder):
    issuers = {}
    for s in lines(os.path.join(folder, 'gdd_issuer.csv')):
        i, a, b = (s.split(',') + [''])[:3]
        issuers[i] = (b if a.startswith('dx11backend') and b else a).split('+')[0]
    names = {}
    for s in lines(os.path.join(folder, 'gdd_pass.csv')):
        m, n = re.match(r'(\d+),', s), re.search(r"name '([^']*)'", s)
        if m:
            names[m.group(1)] = n.group(1) if n else ''
    cb = {}
    for s in lines(os.path.join(folder, 'gdd_cb.csv')):
        cid, _, hexa = s.split(',')
        cb[cid] = hexa
    frames = collections.defaultdict(lambda: collections.defaultdict(list))
    with open(os.path.join(folder, 'gdd_events.csv'), encoding='ascii', errors='replace') as f:
        head = f.readline().rstrip('\n').split(',')
        ix = {n: i for i, n in enumerate(head)}
        top_kind, last, view, frame = ix['kind'], None, -1, None
        for s in f:
            q = s.split(',', 4)
            if q[0] != frame:
                frame, view, last = q[0], -1, None
            if q[3] != last:
                last = q[3]
                view += names.get(last) == 'LightsBuffersPass'
            if q[top_kind] not in DRAWS or names.get(last) != 'GBufferPass' or not 0 <= view < 4:
                continue
            frames[int(frame)][VIEWS[view]].append(parse(s.rstrip('\n').split(',', len(head) - 1), ix, issuers))
    return frames, cb


def key_of(d, level):
    k = (d.sh, d.samp, d.state, d.kind)
    if level == 'shader':
        return k
    k += (d.tex, d.glob)
    if level == 'pool':
        return k
    k += (d.geo,)
    return k + (d.own,) if level == 'full' else k


def runs(draws, level):
    """Draws left if neighbours with one key merge, order unchanged. Any other draw between them ends a run."""
    left, prev = 0, None
    for d in draws:
        k = key_of(d, level) if d.terrain else None
        left += k is not None and k != prev
        prev = k
    return left


def contiguous(draws):
    """Full-key neighbours whose index range also continues, or repeats (an instanced draw)."""
    n, prev = 0, None
    for d in draws:
        if prev is not None and prev.terrain and d.terrain and d.kind == prev.kind == 'drawIdx' \
                and key_of(d, 'full') == key_of(prev, 'full'):
            a, b = [int(x) for x in prev.args[:3]], [int(x) for x in d.args[:3]]
            n += a[2] == b[2] and (a[1] + a[0] == b[1] or a == b)
        prev = d
    return n


def calls(draws):
    """What our own draws must set, values already bound skipped: slots and calls (one call per stage and kind, slots in one range)."""
    n, prev = collections.Counter(), None
    for d in draws:
        if not d.terrain:
            prev = None
            continue
        if d.inst and d.empty:
            n["draws with no instances"] += 1
        n["draws"] += 1
        old = set(prev.tex + prev.glob + prev.geo) if prev else set()
        new = [x for x in d.tex + d.glob + d.geo if x not in old]
        for stage in ("tV", "tP"):
            s = [x for x in new if x.startswith(stage)]
            n[stage + " slots"] += len(s)
            n[stage + " calls"] += bool(s)
        n["vb slots"] += sum(x.startswith("vb") for x in new)
        n["vb calls"] += any(x.startswith("vb") for x in new)
        n["ib calls"] += any(x.startswith("ib") for x in new)
        n["shader changes"] += prev is None or d.sh != prev.sh
        n["sampler changes"] += prev is None or d.samp != prev.samp
        n["state changes"] += prev is None or d.state != prev.state
        a, b = dict(d.own), dict(prev.own) if prev else {}
        n["constant contents not bound yet"] += len({c for s, c in a.items() if b.get(s) != c})
        prev = d
    return n


def item_keys(draws):
    """The item's identity in the capture: geometry, arguments, shaders; the n-th of equal ones."""
    seen, out = collections.Counter(), {}
    for d in draws:
        if not d.terrain:
            continue
        k = (d.inst, d.sh, d.geo, d.args)
        out[k + (seen[k],)] = d
        seen[k] += 1
    return out


def diff(a, b, cb, inst):
    both = [(x, b[k]) for k, x in a.items() if k in b and k[0] == inst]
    words, own, tex, glob, unread = collections.Counter(), 0, 0, 0, 0
    for x, y in both:
        tex += x.tex != y.tex
        glob += x.glob != y.glob
        if x.own == y.own:
            continue
        own += 1
        for (s, c), (t, e) in zip(x.own, y.own):
            if c == e:
                continue
            if c not in cb or e not in cb or s != t or len(cb[c]) != len(cb[e]):
                unread += 1
                continue
            for w in range(0, len(cb[c]), 8):
                if cb[c][w:w + 8] != cb[e][w:w + 8]:
                    words['%s+%d' % (s, w // 2)] += 1
    n = sum(1 for k in a if k[0] == inst)
    print('    %-9s %4d of %4d items found; constants differ %4d, textures differ %4d, shared slots differ %4d%s' % (
        'instancer' if inst else 'patch', len(both), n, own, tex, glob, '; bytes not kept for %d' % unread if unread else ''))
    if words:
        print('              words: ' + ', '.join('%s x%d' % w for w in words.most_common(10)))


def self_test():
    def draw(**kw):
        d = Draw()
        for k, v in dict(kind='drawIdx', sh='s', samp='', state='', tex=('tP0=R1',), glob=(), geo=('ib=R1+0',), args=('3', '0', '0'),
                         own=(('V0', 'a'),), empty=False, ds='', terrain=True, inst=False, **kw).items():
            setattr(d, k, v)
        return d
    a, b = draw(), draw()
    b.args = ('6', '3', '0')
    c, e, o = draw(), draw(), draw()
    c.own, e.geo, o.terrain = (('V0', 'b'),), ('ib=R2+0',), False
    seq = [a, b, c, e]
    assert [runs(seq, k) for k in LEVELS] == [3, 2, 1, 1], [runs(seq, k) for k in LEVELS]
    assert runs([a, o, b], 'full') == 2 and contiguous([a, b]) == 1 and contiguous([b, a]) == 0
    n = calls(seq)
    assert (n['draws'], n['tP calls'], n['ib calls'], n['constant contents not bound yet']) == (4, 1, 2, 3), n
    print('self-test passed')


def main():
    if sys.argv[1] == '--self-test':
        return self_test()
    frames, cb = load(sys.argv[1])
    for fr in sorted(frames):
        v = frames[fr]
        print('== frame %d' % fr)
        tot = collections.Counter()
        for name in VIEWS:
            d = v[name]
            t = [x for x in d if x.terrain]
            patch = [x for x in t if not x.inst]
            inst = [x for x in t if x.inst]
            row = {}
            for lvl in LEVELS:
                row[lvl] = runs(d, lvl)
                row[lvl + '*'] = len({key_of(x, lvl) for x in t})
            row['cont'] = contiguous(d)
            print('  %s: terrain draws %d (patch %d, instancer %d, %d of them empty), other draws %d' % (
                name, len(t), len(patch), len(inst), sum(x.empty for x in inst), len(d) - len(t)))
            print('      left, order kept:    full %d (%d merges have continuing index ranges), bind %d, pool %d, shader %d' % (
                row['full'], row['cont'], row['bind'], row['pool'], row['shader']))
            print('      left, order changed: full %d, bind %d, pool %d, shader %d' % tuple(row[k + '*'] for k in LEVELS))
            print('      distinct textures: PS %d, VS %d' % tuple(
                len({x.split('=')[1] for y in t for x in y.tex if x.startswith(s)}) for s in ('tP', 'tV')))
            print("      calls for our draws: " + ", ".join("%s %d" % kv for kv in calls(d).items()))
            for lab, g in (('patch', patch), ('instancer', inst)):
                print('      %-9s bind order kept %d, changed %d; textures %d sets, buffers %d sets, own constants %d contents' % (
                    lab, runs(g, 'bind'), len({key_of(x, 'bind') for x in g}), len({x.tex for x in g}),
                    len({x.geo for x in g}), len({x.own for x in g})))
            print('      depth states (enable/write/compare, 7 = greater or equal): %s' % dict(
                collections.Counter(x.ds for x in t)))
            tot.update(terrain=len(t), **{k: n for k, n in row.items()})
        print('  all four: ' + ', '.join('%s %d' % kv for kv in tot.items()))
        if fr == 1:
            for a, b in (('LP', 'RP'), ('LF', 'RF'), ('LP', 'LF')):
                print('  %s against %s' % (a, b))
                for inst in (False, True):
                    diff(item_keys(v[a]), item_keys(v[b]), cb, inst)
            for name in ('LP', 'LF'):
                print('  %s, frame 0 against frame 1 (parked, nothing moves)' % name)
                for inst in (False, True):
                    diff(item_keys(frames[0][name]), item_keys(v[name]), cb, inst)
    return 0


if __name__ == '__main__':
    sys.exit(main())
