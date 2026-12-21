r"""The long flight of the scope counters ([Diag] TerrainItemsScope, and the freed items of [OwnCensus]). Rules: native/dcsqvcull/notes/scope-counters.md,
written before any flight. What the note leaves open is fixed here, 2026-12-16, also before any flight:

  flight   TerrainItems=1 and TerrainItemsScope=1 the whole time; marks `scope <in|out> <n> on` and `... off` around each block, 70 s by plan: in = the trees' own
           draw hook works ([D3D] BillboardVbSpread as shipped), out = BillboardVbSpread=0. Two blocks or more, one of them out. Frame generation and DLSS 5 off.
  window   complete: nine columns, the total and its sum, three tree rows for each state of the hook, five order rows, the self check. One that is cut short is a fault.
           Used: begins 10 s or more after the block's mark and ends before the block does.
  block    valid: 60 s or more, no other block begun inside it, three used windows or more, no fault, at most 1 window in 5 with a failed self check (those are not
           used), and the hook where the mark says in 95 % of the timed frames. Its value is the median of its windows; counts are added up.
  empty    the lower empty_ms and the higher share refilled of all valid blocks, two or more. Under 0.30 ms CLOSED HERE; from 0.50 ms with at most 20 % refilled DESIGN
           THE SMALL PROOF; else OPEN. An estimate, for this scene only; it never allows a skip.
  trees    trees_ms, all passes, the lower of the valid out blocks; one valid in block has to be there too. From 0.50 ms OWN CLASS, else LEFT TO DCS.
  order    per pass, 1,000 draws or more in each valid block, two or more: the same kind (nothing, near, far, min or max) has 90 % in every block: WORTH DESIGNING, else
           CLOSED. The log does not say whether the targets were the same: that is left to the renderer. `fixed` and `ties` shaders are named. Patches are shown, not judged.
  frees    the census flight: one freed on another thread or inside a loop: GUARD STAYS, that is settled. None in 1,000 or more, with some around the mission restart
           (block 0 between blocks 1 and 2, a mission event seen there) and some on the camera's trips (the first 600 s of block 3, the turns are after them): NONE SEEN,
           which is no proof, the guard stays too. Fewer, or a census start that is cut short or never passed its self check: NO ANSWER.
  A crash, an exception or a recorder that latched off while a key was on: INVALID, no verdict at all.

  Set 2026-12-16 with the flight's plan script (fly-r12-scope.ps1), before any flight. They can only take a verdict away, never give one:
  front    a block with DCS not in front for more than 10 % of its samples is not valid (readout_block1.py, as everywhere).
  A/A      the two blocks with the hook in are the same thing measured twice, and so are the two with it out. Their difference is the noise. empty: the larger of the two
           differences; trees: the one of the out blocks. A value nearer to its line than that is OPEN; without the second block of a pair there is NO ANSWER.
  shaders  --shaders <folder the catalog wrote>: is each of the six shaders of the 2.9.31 dump there with the same code? SAME, or which ones were not seen: changed,
           not used in this scene, or made before our payload loaded. Not a verdict on anything else.

  Set 2026-12-16, 11:40, before any flight: DCS's terrain update is counted in the same start (MEASUREMENTS Q73), [Suite] TerrainUpdateCount=1 from the settling to
  the end, in all four blocks alike, so it can shift no block against another and the A/A sees what it disturbs.
  (Flown no more since the smoke flight 20261216-1002: the counter refuses to install. Without its lines there is no such verdict.)
  update   asked of it as in the smoke (readout_keysmoke.py, read_tupd): self check passed, nothing different, nothing left out; and the payload's own word on
           the threads, the last one: clear: CLEAR, a replacement may be built; HIT: that lever STAYS DCS'S; open (under 500 compared frames, 500 checks for late
           marks, 50 blocks switched): OPEN. Anything the instrument could not do: NO ANSWER. It has no say in the other verdicts.
  The first three minutes are checked by start_check.py in place of early_generic.py.

  CHANGED 2026-12-16 after the smoke flight 20261216-1002, before any scope flight:
  flat     DCS walks the flat shadows' items four times a frame, and the counters hold them in one column. The module's self check takes the repeats for a fault, and
           the column's empty_ms counts an item once although it is drawn up to four times. A window that failed for this reason alone is used when the lines of
           TerrainItems above it (same frames) show that every repeat is in the flat column and none in a G-buffer view or a cascade, with nothing dropped and all
           fixed and ties shaders named. Its flat empty_ms becomes empty item draws a frame x empty_us. An item is empty there only if it was in every one of its draws;
           "refilled" means the same. Any other repeat stays a fault.

  py -3 -I readout_scope.py --run <round> [--census-run <round>] [--shaders <folder>]
"""
import argparse
import datetime as dt
import glob
import hashlib
import json
import math
import os
import re
import statistics
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import exitrule            # noqa: E402
import readout_block1 as rb    # noqa: E402
import readout_towncensus as tc    # noqa: E402

COLS = ('gb0', 'gb1', 'gb2', 'gb3', 'c0', 'c1', 'c2', 'c3', 'flat')
PASSES = ('c0', 'c1', 'c2', 'c3', 'flat')
GROUPS = ('gbuffer', 'cascades', 'flat')
KINDS = ('nothing', 'near', 'far', 'min', 'max', 'ties', 'fixed')
LINE = re.compile(r'terrain scope(?: (empty total|empty|trees|order|shader|self))?: (.*)')
ITEMS = re.compile(r'terrain items(?: view)?: (?:sec=|group=).*')
TWICE = 'instrument=FAIL (more than 1 in 20 items drawn twice in a view: their price is not known)'
MARK = re.compile(r'^scope (in|out) (\d+) (on|off)$')
BAD = re.compile(r'EXCEPTION|access violation|NOT SAFE, latched off|recorder: disabled for this session', re.I)
SETTLE_S, MIN_BLOCK_S, TRIPS_S, MIN_WINDOWS, FAILED_SHARE, HOOK_SHARE = 10, 60, 600, 3, 0.2, 0.95
CLOSED_MS, DESIGN_MS, REFILL, TREES_MS, KIND_SHARE, MIN_DRAWS, MIN_FREES = 0.30, 0.50, 0.20, 0.50, 0.90, 1000, 1000
HEAD = ('sec', 'read', 'lost', 'timed', 'cut', 'nodraw', 'twice', 'cleared', 'late', 'blank', 'breaks', 'over')
EMPTY = ('items_f', 'empty_f', 'pair_n', 'pair_empty', 'refilled', 'empty_us', 'filled_us', 'unknown', 'empty_ms')
TREES = ('frames', 'trees_f', 'trees_us', 'trees_ms', 'others_f', 'others_us', 'others_ms')

# the culling family of the dump (DCS 2.9.31): first half of the name: SHA1 of the SHEX part (the note, chapter 3)
FAMILY = {'17d0fd3b': '472fb8b5d536e7701f9844856e7d60865f999fa0', '544fd817': 'e10ab5efb108f53ed57132b6f9ca18c1b56cf512', '579dbaf0': 'ef6a3ff799f50cdbde395c001b989db622aae864',
          '937d8581': 'ed3b94a233ecb6c04e614e558d5df2cfdece6241', 'b018e02e': '6706dbb5a93c879c3ceb57369425b225a9572245', 'cf6eeaf6': 'bd4dd670dd9d0e901b6ab77b25584604f3f2ad58'}


def fields(s):
    return dict(x.split('=', 1) for x in s.split() if '=' in x)


def nums(f, names):
    v = {n: float(f[n]) for n in names}             # a field that is not there is a fault: KeyError
    if not all(math.isfinite(x) and x >= 0 for x in v.values()):
        raise ValueError('not a number, or under 0')
    return v


def seven(s):
    v = [int(x) for x in s.split('/')]
    if len(v) != len(KINDS) or min(v) < 0:
        raise ValueError('not seven counts')
    return v


def put(d, k, v):
    if k in d:
        raise ValueError(f'{k} twice')
    d[k] = v


def whole(w):
    """Why a window is not complete, or ''."""
    if set(w['empty']) != set(COLS):
        return f'{len(w["empty"])} of {len(COLS)} columns'
    if set(w['order']) != set(PASSES):
        return f'{len(w["order"])} of {len(PASSES)} order rows'
    hooks = {h for h, _ in w['trees']}
    if not hooks or len(w['trees']) != len(hooks) * len(GROUPS):
        return 'a row of the trees is missing'
    if any(sum(x['frames'] for (_, g), x in w['trees'].items() if g == group) != w['head']['timed'] for group in GROUPS):
        return 'the trees\' frames are not the timed ones'
    if w['total'] is None:
        return 'no total'
    if abs(sum(e['empty_ms'] for e in w['empty'].values()) - w['total']['empty_ms']) > 0.002 or any(
            sum(e[k] for e in w['empty'].values()) != w['total'][k] for k in ('pair_empty', 'refilled')):
        return 'the total is not the sum of its columns'
    return ''


def flat_repeats(w, rows):
    """The self check failed for items drawn twice: priced again when all of them are flat shadows (the header). rows: the fields of TerrainItems' view lines."""
    h, read, e = w['head'], w['head']['read'], w['empty']
    try:
        drawn = {(r['group'], r['view'][0]): int(r['inst_drawn']) for r in rows if 'inst_drawn' in r and r['group'] in GROUPS}
        flat = next(r for r in rows if r['group'] == 'flat')
        pct = float(flat['inst_empty_items_pct'])
        once, off = {c: e[c]['items_f'] * read for c in COLS}, 0.05 * read + 0.01          # items_f is printed to 0.1: up to 0.05 a frame and column off
        ok = (all(abs(drawn['gbuffer', str(i)] - once[f'gb{i}']) <= off for i in range(4)) and abs(drawn['cascades', '0'] - sum(once[f'c{i}'] for i in range(4))) <= 4 * off
              and abs(drawn['flat', '0'] - once['flat'] - h['twice']) <= off and 0 <= pct <= 100)
    except (KeyError, ValueError, StopIteration):
        return
    ok = ok and not any(h[k] for k in ('over', 'cleared', 'late', 'cut', 'nodraw')) and all(sum(w['order'][p][0]) for p in PASSES)
    for g, ps in (('cascades', PASSES[:4]), ('flat', PASSES[4:])):
        for k in ('ties', 'fixed'):
            i = KINDS.index(k)
            ok = ok and sum(s[5] for s in w['shaders'] if s[0] == g and s[2] == k) == sum(w['order'][p][c][i] for p in ps for c in (0, 1))
    if not ok:
        return
    ms = drawn['flat', '0'] * pct / 100 / read * e['flat']['empty_us'] / 1000
    w['total']['empty_ms'] += ms - e['flat']['empty_ms']
    e['flat']['empty_ms'], w['self'], w['flat_again'] = ms, 'instrument=OK', True


def windows(tl):
    """(complete windows, faults) of [(time, line)]. fault = (time, why)."""
    out, faults, w, rows = [], [], None, []
    for t, l in tl:
        m = ITEMS.search(l)
        if m:
            rows = rows + [fields(m.group(0))] if ' view: ' in m.group(0) else []
            continue
        m = LINE.search(l)
        if not m:
            continue
        kind, rest = m.groups()
        if kind is None:
            if w is not None:
                faults.append((t, 'a window without its end'))
                w = None
            if not rest.startswith('sec='):
                continue                                          # the "on" line
            w = dict(t=t, empty={}, trees={}, order={}, shaders=[], total=None, items=rows)
            rows = []
        elif w is None:
            if kind == 'self':
                faults.append((t, 'a window without its head'))
            continue
        try:
            f = fields(rest)
            if kind is None:
                w['head'] = nums(f, HEAD)
            elif kind == 'empty total':
                if w['total'] is not None:
                    raise ValueError('the total twice')
                w['total'] = nums(f, ('empty_ms', 'pair_empty', 'refilled'))
            elif kind == 'empty':
                put(w['empty'], f['col'], nums(f, EMPTY))
            elif kind == 'trees':
                if f['hook'] not in ('in', 'out') or f['group'] not in GROUPS:
                    raise ValueError('an unknown row of the trees')
                put(w['trees'], (f['hook'], f['group']), nums(f, TREES))
            elif kind == 'order':
                put(w['order'], f['col'], (seven(f['draws']), seven(f['patches'])))
            elif kind == 'shader':
                w['shaders'].append((f['group'], f['cls'], f['kind'], f['vs'], f['ps'], int(f['n'])))
            else:
                why = whole(w)
                if why:
                    raise ValueError(why)
                w['self'] = rest.strip()
                if w['self'] == TWICE:
                    flat_repeats(w, w['items'])
                w['t'] = t
                out.append(w)
                w = None
        except (KeyError, ValueError) as e:
            faults.append((t, f'{kind or "head"}: {"no " if isinstance(e, KeyError) else ""}{str(e).strip(chr(39))}'))
            w = None
    if w is not None:
        faults.append((w['t'], 'the last window without its end'))
    return out, faults


def start_of(w):
    return w['t'] - dt.timedelta(seconds=w['head']['sec'])


def blocks(marks):
    """[(in|out, n, from, to)]; to is None for a block the flight did not finish."""
    out, open_ = [], {}
    for t, lab in marks:
        m = MARK.match(lab)
        if m and m.group(3) == 'on':
            open_[m.group(1, 2)] = t
        elif m and m.group(1, 2) in open_:
            out.append((*m.group(1, 2), open_.pop(m.group(1, 2)), t))
    return out + [(*k, t, None) for k, t in open_.items()]


def read_block(b, wins, faults, begins=(), front=lambda a, z: ''):
    """The block's values, or why it has none in 'bad'."""
    hook, n, a, z = b
    r = dict(name=f'{hook} {n}', hook=hook, bad=[])
    if z is None:
        r['bad'].append('not finished')
        return r
    if (z - a).total_seconds() < MIN_BLOCK_S or any(a < t < z for t in begins):
        r['bad'].append('too short, or another block begins inside it')
        return r
    a += dt.timedelta(seconds=SETTLE_S)
    if front(a, z):
        r['bad'].append(front(a, z))
    ws = [w for w in wins if start_of(w) >= a and w['t'] <= z]
    fs = [x for t, x in faults if a <= t <= z]
    ok = [w for w in ws if w['self'] == 'instrument=OK']
    if fs:
        r['bad'].append(f'{len(fs)} broken windows: {fs[0]}')
    if len(ws) - len(ok) > FAILED_SHARE * len(ws):
        r['bad'].append(f'{len(ws) - len(ok)} of {len(ws)} self checks failed: ' + next(w['self'] for w in ws if w not in ok))
    if len(ok) < MIN_WINDOWS:
        r['bad'].append(f'{len(ok)} good windows (wanted {MIN_WINDOWS})')
    if r['bad']:
        return r
    frames = {h: sum(w['trees'][(h, 'gbuffer')]['frames'] for w in ok if (h, 'gbuffer') in w['trees']) for h in ('in', 'out')}
    if frames[hook] < HOOK_SHARE * sum(frames.values()) or not frames[hook]:
        r['bad'].append(f'the trees\' hook was {hook} in {frames[hook]:.0f} of {sum(frames.values()):.0f} timed frames')
        return r
    pe = sum(w['total']['pair_empty'] for w in ok)
    r.update(windows=len(ok), empty_ms=statistics.median(w['total']['empty_ms'] for w in ok), pair_empty=pe,
             refill=sum(w['total']['refilled'] for w in ok) / pe if pe else None,
             trees_ms=statistics.median(sum(w['trees'][(hook, g)]['trees_ms'] for g in GROUPS) for w in ok if (hook, 'gbuffer') in w['trees']),
             empty_f={c: statistics.median(w['empty'][c]['empty_f'] for w in ok) for c in COLS},
             order={p: [sum(w['order'][p][i][k] for w in ok) for i in (0, 1) for k in range(len(KINDS))] for p in PASSES},
             shaders=sorted({s[:5] for w in ok for s in w['shaders'] if s[2] in ('ties', 'fixed')}))
    return r


def same_twice(bl, hook, key):
    """A/A: how far the two valid blocks of one state are apart; None without two."""
    v = [b[key] for b in bl if b['hook'] == hook]
    return max(v) - min(v) if len(v) > 1 else None


def v_empty(bl):
    aa = [same_twice(bl, h, 'empty_ms') for h in ('in', 'out')]
    if None in aa:
        return 'NO ANSWER', f'{len(bl)} valid blocks, no A/A (wanted two in and two out)'
    if any(b['refill'] is None for b in bl):
        return 'NO ANSWER', 'no empty item seen twice'
    ms, rf = min(b['empty_ms'] for b in bl), max(b['refill'] for b in bl)
    word = 'CLOSED HERE' if ms < CLOSED_MS else 'DESIGN THE SMALL PROOF' if ms >= DESIGN_MS and rf <= REFILL else 'OPEN'
    near = min(abs(ms - x) for x in (CLOSED_MS, DESIGN_MS))
    if near < max(aa):
        word = 'OPEN'
    return word, f'{ms:.3f} ms [E], A/A {max(aa):.3f}, at most {rf:.1%} filled again at the third frame, this scene only'


def v_trees(bl):
    out = [b['trees_ms'] for b in bl if b['hook'] == 'out']
    if not out:
        return 'NO ANSWER', 'no valid block with the trees\' hook out'
    ins = [b['trees_ms'] for b in bl if b['hook'] == 'in']
    if not ins:
        return 'NO ANSWER', 'no valid block with the trees\' hook in'
    aa = same_twice(bl, 'out', 'trees_ms')
    if aa is None:
        return 'NO ANSWER', 'one valid block with the hook out: no A/A'
    word = 'OPEN' if abs(min(out) - TREES_MS) < aa else 'OWN CLASS' if min(out) >= TREES_MS else 'LEFT TO DCS'
    return word, f'{min(out):.3f} ms with the hook out, A/A {aa:.3f}; {min(ins):.3f} with it in, packing included, only compared'


def v_order(bl, p):
    rows = [b['order'][p][:len(KINDS)] for b in bl]
    if len(rows) < 2 or any(sum(r) < MIN_DRAWS for r in rows):
        return 'NO ANSWER', f'{min((sum(r) for r in rows), default=0)} draws in the poorest of {len(rows)} blocks (wanted {MIN_DRAWS} in 2)'
    share = {k: min(r[i] / sum(r) for r in rows) for i, k in enumerate(KINDS[:5])}
    k = max(share, key=share.get)
    patches = [sum(b['order'][p][len(KINDS) + i] for b in bl) for i in range(len(KINDS))]
    return 'WORTH DESIGNING' if share[k] >= KIND_SHARE else 'CLOSED', f'{share[k]:.1%} {k}; patches {", ".join(f"{n} {x}" for n, x in zip(patches, KINDS) if n) or "none"}'


def v_frees(wins, faults):
    ev = [w['events'] for w in wins]
    if any(x.startswith('SELF CHECK FAILED') for x in faults):
        return 'NO ANSWER', 'the census stopped itself'
    if not ev or any(k not in e for e in ev for k in ('free_other', 'free_inloop')):
        return 'NO ANSWER', 'no census window' if not ev else 'a payload without the two counts'
    n, o, i = (sum(e[k] for e in ev) for k in ('frees', 'free_other', 'free_inloop'))
    if o or i:
        return 'GUARD STAYS', f'{o} freed on another thread, {i} inside a loop, of {n}'
    at = [i for i, w in enumerate(wins) if w['block'] in (1, 2)]
    cut = [(a, b) for a, b in zip(at, at[1:]) if wins[a]['block'] == 1 and wins[b]['block'] == 2]
    mid = wins[cut[0][0] + 1:cut[0][1]] if cut else []
    restart = sum(w['events']['frees'] for w in mid) if any(w['missions'] for w in mid) else 0
    trips = sec = 0
    for w in wins:
        if w['block'] == 3 and sec + w['sec'] <= TRIPS_S:
            sec, trips = sec + w['sec'], trips + w['events']['frees']
    if faults:
        return 'NO ANSWER', f'{len(faults)} broken windows: {faults[0]}'
    if any(e['lost'] for e in ev):
        return 'NO ANSWER', 'the census lost events'
    if n < MIN_FREES or not restart or not trips:
        return 'NO ANSWER', f'{n} freed, {restart} around the restart, {trips} on the camera\'s trips (wanted {MIN_FREES}, some in both)'
    return 'NONE SEEN', f'none of {n}; no proof, the guard stays'


def v_update(tl, a):
    """The terrain update's counter in this start (Q73)."""
    import readout_keysmoke as ks       # it reads this file too
    seg = [(t, l) for t, l in tl if t >= a and 'terrain update' in l]
    if not seg:
        return 'NO ANSWER', 'no line of the terrain update'
    failed = [l for _, l in seg if 'self check FAILED' in l]
    if failed:
        return 'NO ANSWER', failed[0].split('terrain update: ', 1)[1][:160]
    bad, what = ks.read_tupd(seg, a, seg[-1][0])
    if bad:
        return 'NO ANSWER', '; '.join(bad)[:300]
    last = [l.split('race verdict: ', 1)[1] for _, l in seg if 'race verdict: ' in l][-1]
    hit = next((l.split('race verdict: ', 1)[1] for _, l in seg if 'race verdict: HIT' in l), None)
    return ("STAYS DCS'S", f'{hit}; {what}') if hit else ('CLEAR' if last.startswith('clear') else 'OPEN', what)


def v_shaders(folder):
    have = {}
    for p in glob.glob(os.path.join(folder, '*.dxbc')):
        b = open(p, 'rb').read()
        try:
            for o in struct.unpack_from(f'<{struct.unpack_from("<I", b, 28)[0]}I', b, 32):
                if b[o:o + 4] in (b'SHEX', b'SHDR'):
                    have[hashlib.sha1(b[o + 8:o + 8 + struct.unpack_from('<I', b, o + 4)[0]]).hexdigest()] = os.path.basename(p)[:8]
        except struct.error:
            continue
    if not have:
        return 'NO ANSWER', 'no shader in the folder'
    no = [k for k, h in FAMILY.items() if h not in have]
    return 'NOT ALL SEEN' if no else 'SAME', f'{len(FAMILY) - len(no)} of {len(FAMILY)} with the same code, of {len(have)} shaders' + (f'; not seen: {", ".join(no)} (changed, not used here, or made before our payload)' if no else '')


def arms_with(run, needle):
    """The starts of the round whose module log has the needle, the last one first: [(folder, log lines)]."""
    out = []
    rig = os.path.join(run, 'rig')
    for d in sorted(os.listdir(rig) if os.path.isdir(rig) else [], key=lambda x: (x.rsplit('_', 2)[-2:-1], x), reverse=True):
        arm = os.path.join(rig, d)
        if os.path.isdir(arm) and rb.qvlog(arm):
            ls = rb.lines(rb.qvlog(arm))
            if any(needle in l for l in ls):
                out.append((arm, ls))
    return out


def broken(arm, run, ls):
    """Why nothing of this start counts."""
    out = [l[:200] for l in ls if BAD.search(l)][:2]
    x = exitrule.judge(arm, rig=os.path.join(run, 'rig'), run=run)
    if x['verdict'] == 'kill':
        out.append('DCS did not end well: ' + '; '.join(x['kill'])[:200])
    return out, x['verdict']


def judge(run, census=None, shaders=None):
    r = dict(verdicts={}, blocks=[], notes=[])
    for arm, ls in arms_with(run, 'terrain scope: sec=')[:1]:
        bad, ex = broken(arm, run, ls)
        wins, faults = windows(rb.timed(arm, ls))
        bs = blocks(rb.marks(arm))
        r['blocks'] = [read_block(b, wins, faults, [x[2] for x in bs], lambda a, z: rb.dcs_not_front(arm, a, z)) for b in bs]
        r['notes'].append(rb.fg_text(rb.foreground(arm, [x[2:] for x in bs if x[3]])))
        r['notes'].append(f'scope: {os.path.basename(arm)}, {len(wins)} windows, exit {ex}')
        good = [b for b in r['blocks'] if not b['bad']]
        v = {'empty': v_empty(good), 'trees': v_trees(good), **{f'order {p}': v_order(good, p) for p in PASSES}}
        tl = rb.timed(arm, ls)
        if tl and any('terrain update' in l for _, l in tl):
            v['update'] = v_update(tl, tl[0][0])
        r['verdicts'].update({k: ('INVALID', bad[0]) for k in v} if bad else v)
    if not r['verdicts']:
        r['verdicts'].update({k: ('NO ANSWER', 'no start with this counter') for k in ('empty', 'trees', *(f'order {p}' for p in PASSES))})
    bad, wins, faults = [], [], []
    for name in tc.ARMS if arms_with(census or run, 'own census: block=') else ():      # the census flight has two starts, both count
        w, f = tc.read_arm(census or run, name)      # with its own checks: self check passed, 80 % of each block there
        arm = tc.arm_dir(census or run, name)
        if not arm:
            faults += f
            continue
        b, ex = broken(arm, census or run, rb.lines(rb.qvlog(arm)) if rb.qvlog(arm) else [])
        bad, wins, faults = bad + b, wins + w, faults + f
        r['notes'].append(f'census: {os.path.basename(arm)}, {len(w)} windows, exit {ex}')
    r['verdicts']['frees'] = ('INVALID', bad[0]) if bad else v_frees(wins, faults)
    if shaders:
        r['verdicts']['shaders'] = v_shaders(shaders)
    v = r['verdicts']
    own = [w for k, (w, _) in v.items() if k not in ('frees', 'shaders', 'update')]
    r['verdict'] = ('INVALID' if 'INVALID' in own else 'NO DATA' if set(own) == {'NO ANSWER'} else 'REPORT') + ': ' + ', '.join(f'{k} {w}' for k, (w, _) in v.items())
    return r


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    ap.add_argument('--census-run')
    ap.add_argument('--shaders')
    a = ap.parse_args(argv)
    r = judge(a.run, a.census_run, a.shaders)
    with open(os.path.join(a.run, 'readout-scope.json'), 'w', encoding='utf-8') as fh:
        json.dump(r, fh, indent=1, default=str)
    for b in r['blocks']:
        print(f'BLOCK {b["name"]:<6} ' + ('not used: ' + '; '.join(b['bad']) if b['bad'] else
              f'{b["windows"]} windows, empty {b["empty_ms"]:.3f} ms [E], filled again {"-" if b["refill"] is None else format(b["refill"], ".1%")}, trees {b["trees_ms"]:.3f} ms, '
              f'empty items a frame {" ".join(f"{c}={v:.0f}" for c, v in b["empty_f"].items())}'))
    for s in sorted({s for b in r['blocks'] if not b['bad'] for s in b['shaders']}):
        print('KEEPS ITS ORDER ' + ' '.join(s))
    for k, (w, why) in r['verdicts'].items():
        print(f'VERDICT {k:<10} {w}: {why}')
    for n in r['notes']:
        print('  ' + n)
    print(f'VERDICT scope {r["verdict"]}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
