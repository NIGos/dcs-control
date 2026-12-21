"""readout_towncensus.py: queue Q64 (docs/MEASUREMENTS.md), the own terrain renderer census ([OwnCensus] On, terrain_own.h), flown
by fly-r12-towncensus.ps1. It measures only: DCS draws everything itself.

  py -3 -I readout_towncensus.py --run <round> [--first <earlier round>]
  py -3 -I readout_towncensus.py --early --arm <run>\\early --item towncensus --arm-name <heavy|move>

Writes <round>\\readout-towncensus.md and .json ({"item", "verdict", "cascades", ...}). Exit 0 with any verdict, 2 on bad arguments.

PRE-REGISTERED (written 2026-12-15, before any flight; amendments only as dated paragraphs before the flight they apply to).

Two starts, frame generation off, DLSS 5 off, foveated DLSS off, uncapped, LogSec 10:
  heavy  heavy_germany_f4.miz, cockpit: Block 1 for 150 s, the mission restarted, Block 2 for 150 s. The price and the share.
  move   census_f4_germany_f2_terrproof.miz (it destroys and removes buildings at 60 s), the camera in F11: 12 times 40 km away for
         25 s and back for 25 s, then 40 turns of 180 degrees, 8 s each. The kill criterion and its events. Block 3.

Validity. A window is the lines from "own census:" to "own census end:". INVALID when one is incomplete, does not add up, lost an
event, had the prefetch on the hook, or when a block has less than 80 % of its planned seconds. A window marked last=1 holds frames
of two blocks: it counts for changes and events, never for prices.

KILL        one part of an item that changed with no event we hook, in any window of any start. A record would draw it wrong, and we
            would not know when.
Enough?     over all windows of the round(s): at least 200,000 looks, 20,000 of them after an absence of 5 s or more, 100 geometries
            unloaded and loaded again, 20 of those seen drawn again by a sampled item, 1,000 freed items that had a copy, and 1 shader
            loaded or torn down that a listed item had used. Less: NO VERDICT, with what is missing. Only the shader missing: the
            verdict is given with "(shader reload not seen)", since nothing the rig can do is known to reload one. It is then open and
            must be seen before a prototype draws.
Net ms per frame, G-buffer, Block 1 and Block 2 each alone, the lower one counts:
            net(e) = covered * (1 - e) * (stock - 0.532 us) - (left + covered * e) * 0.24 us
            covered, left: items per frame in all views; left = refused by our rules, of a class our hook does not see, or new in that
            frame (counted in the read frames, so scaled by read frames / all frames). stock: what DCS takes for an item we could draw,
            the clock's own cost taken off. 0.532 and 0.24 us: the bench of 2026-12-14 (OWN-RENDERER.md section 4). e: items that take a
            value from the item before them, which this census cannot see: 3.5 % is what the captures of 12-06 showed, 10 % the guard.
            The loop around the items is reported, not counted as a gain.
            Plausible, else INVALID: loop = span - items' time, between 0 and 40 % of the span.
  CLOSED      net(3.5 %) < 1.0 ms
  PROTOTYPE   net(3.5 %) >= 1.5 and net(10 %) >= 1.0
  PARKED      otherwise
Cascades, judged alone, as an addition to the above and never alone: our price 0.457 us an item (a depth-only record); CLOSED when stock is
under 0.73 us an item or net(3.5 %) < 0.4 ms; else ADD.
AMENDED 2026-12-15 after the second review, before any flight: the cascades' own price and line above; a lost event forgets every copy, so a
later change cannot be its effect; a change next to a shader reload that does not explain it is NO VERDICT; items with a mip swap due are
left to DCS in the net; items of another class are not counted twice. The run lengths do not see items of other classes drawn in between:
they are upper bounds, REPORT only.
CHANGED 2026-12-15 after the first flight (round 20261215-1647) and before the next. That flight is INVALID: DCS's item lists were never
read. Its verdict on the design it flew stays NOT PROVEN: seven changes of a geometry buffer had no event (one instancer, after 27 s and
more out of sight). Probable cause, not seen in its log: the geometry keeps those buffers in an array of its own, which the hooked load and
unload write, and our event covered the object only. What changes:
  Design      The geometry's buffers (pointers, strides, what DCS's buffer objects hold) are no longer copied. A record keeps the PLACES
              where DCS keeps them and reads them at every draw, like the mips and the matrix. The part "geometry" is now those places and
              their number. KILL is unchanged for everything that is still copied, places included: one true change with no event ends it.
              Buffers that change are REPORT only, with how many a load or unload of exactly that place told of: what the old design needed.
  Patches     They take their matrix from DCS's context binder. Accepted only when the shader takes that one value and nothing else from it;
              the matrix is a live field. Any other value or binder stays with DCS and is named in the log.
  Looks       Every item is looked at in its turn, one read frame in 8 (was: always the same 1 item in 8), so nearly every freed item has a
              copy. Freed after a mission event counts too. The 1,000 stay: one mission restart freed 1,068 items, so the plan has two.
  Self check  Each window: no list unread, no event lost; and in a window with 10 read frames and 1,000 G-buffer items: the list holds at
              least half of what was drawn, under 1 % faults (1,000 items of each kind are needed to judge), neither kind of item refused whole. Else the census stops and says so.
              INVALID when a start never passed it, or failed it once.
  Attribution A shader reload now explains only that shader's description. Whatever else changed next to it, and an item that was ours and
              is refused now (other than by the instance-layer list or while its shader loads), gives NO VERDICT.
  Lifetime    REPORT, and a condition for the prototype in the game: the buffers are followed after DCS's own call, still inside its loop. That
              is safe when no unload runs on another thread or begins inside a terrain loop. Seen even once, the prototype must hold the
              buffers from its item call on, and that price is charged.
  Pooling     The round of 20261215-1647 is never added to another.
  Buffers     DECIDED BY THIS FLIGHT, written before it. Both designs stay: copies with events, and the live read.
              COPIES   no buffer of any look changed without a load or unload of that very place, over the events asked for above (100
                       geometries loaded again, 20 of them drawn again) and at least 20 buffer changes seen. The live read is then a
                       rolling check only, and a record may hold its buffers, so their lifetime is no question.
              LIVE     one buffer changed with no such event.
              OPEN     fewer events or changes: live until shown otherwise.
              The net is taken with the own price of the design this line names.
  Stock price Per kind of item, G-buffer: patches and instancers apart, in both blocks. The verdict uses their sum, as before. What our
              own hooks take inside an item call is named from a stack capture at the end of heavy with the census off (30 s; rt_stacks.py,
              dcs_cost.py: columns "Our hooks" and "D3D + driver" of the two G-buffer rows over the items of this flight). REPORT only: the
              own renderer goes past those hooks, so they are part of what it saves, but not of what DCS takes. Measured so far, on
              2026-12-14: 0.17 us of 0.91 (instancers), 0.10 us of 0.91 (patches).
  Own price   Set 2026-12-15, 22:55, before the flight, in place of the 0.532 us above: COPIES 0.544, LIVE and OPEN 0.589 us. The worst of four
              scenes, mean of TWO sessions (21:04 and 22:26; the PC was restarted in between; A/A within 15 ns in each): copies 546 and
              543, live 601 and 578. One session is good to about 50 ns. So until a third one is in: a verdict that another 0.05 us
              up or down would change is OPEN, neither GO nor NO-GO. The third session may change this line and takes that rule away; it
              never moves a limit. The set of three (report only) takes the same price.
  Levers      Set 2026-12-16, before the flight: our levers fly as the app ships them, so [D3D] TreesByLimit is 3 (it was 0 in the round of
              20261215-1647: packing always in). The tree packing then steps aside while the render thread limits, so the stock price may be
              taken with it in or out. REPORT only, from the "trees by limit" and "billboard pack status" lines: in, out, changed, or cannot be told, for
              each window and for the stack capture. No limit and no rule changes.
  Third price session, set 2026-12-16, after the round of 20261216-0220, as announced under "Own price": COPIES 0.546, LIVE and OPEN 0.591 us, the mean
              of three sessions in the worst scene (copies 546, 543, 550; live 601, 578, 595). The rule that a verdict within 0.05 us is OPEN ends
              with it. No limit moves.
  Camera      Added 2026-12-16, after that round. REPORT only: whether the camera of each heavy block was in the cockpit, as the plan above
              says. In that round block 2 was not: the mission itself presses F2 at 15 s, after the restart's F1.
REPORT only: the reasons, the runs, the live fields and how often they change, the records shared with the G-buffer; and the same price,
share and net for every other pass whose terrain items pass the hook (flat shadow, water mask, rivers, decals, height map and terrain
shadow, the rest). They decide the order of a wider renderer, never this verdict.
--early ABORTs (exit 3): the census is not in, its self check failed or has not passed yet, or a change with no event is already there.
"""
import argparse
import datetime as dt
import json
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

ITEM = 'towncensus'
ARMS = {'heavy': {1: 150, 2: 150}, 'move': {3: 920}}          # planned seconds by block
GROUPS, CLASSES, COLS = ('gbuffer', 'cascades', 'flat', 'watermask', 'rivers', 'decals', 'terrain', 'other'), ('patch', 'inst'), 9
NO_CELL = dict(n=[0] * 4, our=0, our_us=0.0, left=0, left_us=0.0, why=[0] * 12, known=0)      # a pass that did not run prints nothing
NO_ROW = dict(calls=[0] * 4, span=0.0, listed=0, foreign=0, runs=[0] * 8, ins=[0] * 8)
KINDS = ('idle', 'span', 'item', 'read')
LEFT = ('ours', 'layer', 'class', 'predicate', 'context', 'getter', 'param', 'shape', 'texclass', 'fault', 'reload', 'fresh')
PARTS = ('numbers', 'material', 'shader', 'geometry', 'values', 'textures')
TURNED = ('class', 'predicate', 'context', 'getter', 'param', 'shape', 'texclass', 'fault')     # decided by something that is not live
LIVE = ('flags', 'view', 'fade', 'lod', 'loaded', 'place', 'mips')
RUNS = ('1', '2-3', '4-7', '8-15', '16-31', '32-63', '64-127', '128+')
OWN_US, LEFT_US, CASC_MIN_US = {'COPIES': 0.546, 'LIVE': 0.591, 'OPEN': 0.591}, 0.24, 0.73
PRICE_SESSIONS, PRICE_ERR_US = 3, 0.05
SET_FIXED_MS, SET_MIN_MS = 0.07, 1.5                      # section 11: telling our own hooks once a run
CASC_OWN_US, CASC_MIN_MS = 0.457, 0.4                     # OWN-RENDERER.md section 9: a depth-only record; worth it as an addition
E_USED, E_GUARD = 0.035, 0.10
NEED = {'looks': 200000, 'away': 20000, 'reloads': 100, 'redrawn': 20, 'kept': 1000, 'shaders_seen': 1}
NEED_BUFS = 20
WORDS = {'looks': 'looks', 'away': 'looks after 5 s away', 'reloads': 'geometries unloaded and loaded again', 'redrawn': 'of those drawn again',
         'kept': 'freed items with a copy', 'shaders_seen': 'reloads of a shader in use'}
TAG_RX = re.compile(r'own census(?: (row|cell|looks|events|no event|end))?: (.*)$')


class Bad(Exception):
    pass


def fields(s):
    out = {}
    for tok in s.split():
        k, eq, v = tok.partition('=')
        if not eq or k in out:
            raise Bad(f'unreadable: {s[:80]}')
        out[k] = v
    return out


def ints(s, n):
    v = [int(x) for x in s.split('/')]
    if len(v) != n or min(v) < 0:
        raise Bad(f'{s}: {n} counts expected')
    return v


def parse(lines):
    """(windows, faults). A window is complete and adds up, or it is a fault."""
    wins, faults, cur = [], [], None

    def close(why):
        nonlocal cur
        if cur is not None and why:
            faults.append(f'window {len(wins) + len(faults) + 1}: {why}')
        cur = None
    for line in lines:
        m = TAG_RX.search(line)
        if not m:
            continue
        kind, rest = m.groups()
        if kind is None and rest.startswith('SELF CHECK FAILED'):
            faults.append(rest)
        if kind is None and not rest.startswith('block='):
            if cur is not None:
                close('cut short by "' + rest[:40] + '"')
            continue                                          # on / off / not installed
        if kind is None:
            if cur is not None:
                close('no end line')
            cur = dict(head=None, rows={}, cells={}, looks=None, events=None, notes=[], n=0)
        elif cur is None:
            faults.append(f'a "{kind}" line outside a window')
            continue
        cur['n'] += 1
        try:
            if kind == 'no event':
                cur['notes'].append(rest)
                continue
            f = fields(rest)
            if kind is None:
                cur['head'] = f
            elif f['block'] != cur['head']['block']:
                raise Bad('a line of another block')
            if kind == 'row':
                key = (f['group'], int(f['col']))
                if key in cur['rows']:
                    raise Bad('a row twice')
                cur['rows'][key] = dict(calls=ints(f['calls'], 4), span=float(f['span_us']), listed=int(f['listed']), foreign=int(f['foreign']),
                                        runs=ints(f['runs'], 8), ins=ints(f['in'], 8))
            elif kind == 'cell':
                key = (f['group'], int(f['col']), f['cls'])
                if key in cur['cells']:
                    raise Bad('a cell twice')
                cur['cells'][key] = dict(n=ints(f['n'], 4), our=int(f['our']), our_us=float(f['our_us']), left=int(f['left']), left_us=float(f['left_us']),
                                         why=ints(f['why'], len(LEFT)), known=int(f['known']))
            elif kind == 'looks':
                cur['looks'] = dict(looks=int(f['looks']), same=int(f['same']), away=int(f['away']), by=ints(f['by'], 6), none=ints(f['none'], 6), beside=ints(f['beside'], 6),
                                    reads=int(f['reads']), bufs=ints(f['bufs'], 2), turned=ints(f['turned'], len(LEFT)), live=ints(f['live'], len(LIVE)), of=ints(f['of'], len(LIVE)), tex=int(f['tex']), due=int(f['due']))
            elif kind == 'events':
                cur['events'] = {k: int(v) for k, v in f.items()}
            elif kind == 'end':
                if int(f['lines']) != cur['n']:
                    raise Bad(f'{cur["n"]} lines of {f["lines"]}')
                if len(cur['rows']) + int(f['empty']) != len(GROUPS) * COLS or len(cur['cells']) != 2 * len(cur['rows']):
                    raise Bad('a row is missing')
                wins.append(check(cur))
                cur = None
        except (Bad, KeyError, ValueError, TypeError) as e:
            close(str(e) or type(e).__name__)
    if cur is not None:
        close('no end line')
    return wins, faults


def check(w):
    h = w['head']
    w = dict(w, block=int(h['block']), sec=float(h['sec']), last=h['last'] == '1', frames=int(h['frames']), kinds=ints(h['kinds'], 4), item_ns=float(h['item_ns']),
             span_ns=float(h['span_ns']), **{k: int(h[k]) for k in ('missions', 'spikes', 'shared', 'nested', 'outside', 'full', 'badlists', 'bare')})
    if sum(w['kinds']) != w['frames']:
        raise Bad('the kinds of frames do not add up')
    if not w['looks'] or not w['events'] or any(g not in GROUPS or not 0 <= c < COLS for g, c in w['rows']) or any(k[:2] not in w['rows'] or k[2] not in CLASSES for k in w['cells']):
        raise Bad('a row is missing')
    for g in GROUPS:
        for c in range(COLS):
            w['rows'].setdefault((g, c), NO_ROW)
            for k in CLASSES:
                w['cells'].setdefault((g, c, k), NO_CELL)
    timed = seen = 0
    for g in GROUPS:
        for c in range(COLS):
            r, cs = w['rows'][(g, c)], [w['cells'][(g, c, k)] for k in CLASSES]
            for x in cs:
                if sum(x['why']) != x['n'][3] or x['n'][0]:
                    raise Bad(f'{g} {c}: the reasons do not add up')
                timed += x['n'][2]
                seen += x['our'] + x['left']
            if sum(r['ins']) != sum(x['why'][0] for x in cs):
                raise Bad(f'{g} {c}: the runs do not add up')
            if r['foreign'] > r['listed']:
                raise Bad(f'{g} {c}: more foreign items than items')
    if timed != seen + w['spikes']:
        raise Bad('the timed items do not add up')
    k, e = w['looks'], w['events']
    if k['same'] > k['looks'] or k['away'] > k['looks'] or sum(k['by']) + sum(k['none']) + sum(k['beside']) < k['looks'] - k['same']:
        raise Bad('the looks do not add up')
    if k['due'] > k['reads']:
        raise Bad('more items with a swap due than items read')
    if e['lost']:
        raise Bad(f'{e["lost"]} events lost')
    if w['badlists']:
        raise Bad(f'{w["badlists"]} item lists that could not be read')
    if w['shared']:
        raise Bad('the prefetch was on the same hook')
    if w['full']:
        raise Bad('more items than it can remember')
    return w


def arm_dir(run, arm):
    rig = os.path.join(run, 'rig')
    rx = re.compile(rf'^{ITEM}_{arm}_\d{{4}}-\d{{4}}_(on|off)$')
    f = sorted((os.path.join(rig, d) for d in (os.listdir(rig) if os.path.isdir(rig) else []) if rx.match(d)), reverse=True)
    return f[0] if f else None


def read_arm(run, arm):
    d = arm_dir(run, arm)
    p = os.path.join(d, 'DcsQvCull.log') if d else ''
    if not d or not os.path.isfile(p):
        return [], [f'{arm}: no log']
    with open(p, encoding='utf-8', errors='replace') as fh:
        lines = fh.read().splitlines()
    wins, faults = parse(lines)
    if not any('own census: self check passed' in x for x in lines):
        faults.append('the census never passed its self check')
    faults = [f'{arm}: {x}' for x in faults]
    for b, sec in ARMS[arm].items():
        got = sum(w['sec'] for w in wins if w['block'] == b and not w['last'])
        if got < 0.8 * sec:
            faults.append(f'{arm}: block {b} has {got:.0f} of {sec} s')
    return wins, faults


def buffers(wins, tot):
    """(COPIES | LIVE | OPEN, line): whether events cover the geometry's buffers."""
    by, none = (sum(w['looks']['bufs'][i] for w in wins) for i in (0, 1))
    short = [WORDS[k] for k in ('reloads', 'redrawn') if tot[k] < NEED[k]] + (['buffer changes'] if by < NEED_BUFS else [])
    d = 'LIVE' if none else 'OPEN' if short else 'COPIES'
    return d, (f'buffers: {d}. {by} changes a load or unload told of, {none} nothing told of' + ('; too few: ' + ', '.join(short) if d == 'OPEN' else '') +
               f'. Own price {OWN_US[d]} us an item')


def price(wins, group, own_us=None):
    """Per frame in one block: items, shares, prices, net. Windows of the block only, last=1 left out by the caller."""
    k = [sum(w['kinds'][i] for w in wins) for i in range(4)]
    frames = sum(k)
    if not wins or not min(k):
        return None
    cells = [w['cells'][(group, c, x)] for w in wins for c in range(COLS) for x in CLASSES]
    rows = [w['rows'][(group, c)] for w in wins for c in range(COLS)]
    tot = lambda f: sum(f(x) for x in cells)
    own_ns = sum(w['item_ns'] * w['frames'] for w in wins) / frames
    why = [sum(x['why'][i] for x in cells) / k[3] for i in range(len(LEFT))]
    fresh = why[-1] * k[3] / frames                           # new since the last read frame -> new in one frame
    foreign = sum(r['foreign'] for r in rows) / k[3]
    refused = sum(why[1:-1])
    looks = sum(w['looks']['reads'] for w in wins)
    due = sum(w['looks']['due'] for w in wins) / looks if looks else 0.0      # items with a mip swap due: DCS draws them. One share for all passes
    covered, left = why[0] + why[-1] - fresh, refused - why[2] + fresh + max(foreign, why[2])   # `class` items are in DCS's list, so in `foreign`
    left, covered = left + covered * min(due, 1.0), covered * (1 - min(due, 1.0))
    own_us = own_us or (CASC_OWN_US if group == 'cascades' else OWN_US['OPEN'])
    our = tot(lambda x: x['our_us']) / max(tot(lambda x: x['our']), 1) - own_ns / 1000
    oth = tot(lambda x: x['left_us']) / max(tot(lambda x: x['left']), 1) - own_ns / 1000
    timed = tot(lambda x: x['n'][2]) / k[2]
    items_ms = (tot(lambda x: x['our_us']) + tot(lambda x: x['left_us']) - (tot(lambda x: x['our'] + x['left']) * own_ns / 1000)) / k[2] / 1000
    span_ms = (sum(r['span'] for r in rows) - sum(w['span_ns'] / 1000 * sum(w['cells'][(group, c, x)]['n'][1] for c in range(COLS) for x in CLASSES) for w in wins)) / k[1] / 1000
    net = lambda e: (covered * (1 - e) * (our - own_us) - (left + covered * e) * LEFT_US) / 1000
    runs = [sum(r['runs'][i] for r in rows) / k[3] for i in range(8)]
    ins = [sum(r['ins'][i] for r in rows) / k[3] for i in range(8)]
    return dict(covered=covered, left=left, refused=refused, fresh=fresh, foreign=foreign, due=due, why=why, our_us=our, left_us=oth, timed=timed, items_ms=items_ms, span_ms=span_ms,
                loop_ms=span_ms - items_ms, net=net(E_USED), net10=net(E_GUARD), runs=runs, ins=ins, known=tot(lambda x: x['known']) / k[3],
                calls=sum(sum(r['calls']) for r in rows) / frames, ours_n=tot(lambda x: x['our']))


def word(ps, group):
    """(word, lines) of one group from its blocks; the lower net counts."""
    if any(p is None or not p['ours_n'] for p in ps):
        return 'INVALID', [f'{group}: no timed item in a block']
    lines = [f'{group}, block {i + 1}: {p["covered"]:.0f} items a frame ours, {p["left"]:.0f} left ({100 * p["left"] / (p["covered"] + p["left"]):.1f} %), stock {p["our_us"]:.3f} us ours / '
             f'{p["left_us"]:.3f} left, span {p["span_ms"]:.2f} ms with loop {p["loop_ms"]:.2f}, net {p["net"]:.2f} ms ({p["net10"]:.2f} at 10 %)' for i, p in enumerate(ps)]
    for p in ps:
        if not 0 <= p['loop_ms'] <= 0.4 * p['span_ms']:
            return 'INVALID', lines + [f'{group}: the loop is {p["loop_ms"]:.2f} ms of a span of {p["span_ms"]:.2f}: the two clocks do not agree']
    lo, lo10 = min(p['net'] for p in ps), min(p['net10'] for p in ps)
    if group == 'cascades' and min(p['our_us'] for p in ps) < CASC_MIN_US:
        return 'CLOSED', lines + [f'cascades: an item costs DCS under {CASC_MIN_US} us']
    if group == 'cascades':
        return ('ADD' if lo >= CASC_MIN_MS else 'CLOSED'), lines
    if lo < 1.0:
        return 'CLOSED', lines
    return ('PROTOTYPE' if lo >= 1.5 and lo10 >= 1.0 else 'PARKED'), lines


def set_of_three(heavy, own):
    """REPORT only: G-buffer, cascades and flat shadow as one renderer (OWN-RENDERER.md section 11), and what would bring it under its line."""
    best = None
    for b in (1, 2):
        ws = [w for w in heavy if w['block'] == b and not w['last']]
        ps = [price(ws, 'gbuffer', own), price(ws, 'cascades'), price(ws, 'flat', CASC_OWN_US)]
        if any(p is None or not p['ours_n'] for p in ps):
            return ['set of three: no timed item in a pass of a block']
        nets = [ps[0]['net'] - SET_FIXED_MS, ps[1]['net'], ps[2]['net']]
        if best is None or sum(nets) < sum(best[0]):
            best = nets, ps, b
    nets, ps, b = best
    left, items = sum(p['left'] for p in ps), sum(p['left'] + p['covered'] for p in ps)
    return [f'set of three (report only), block {b}: net {sum(nets):.2f} ms = G-buffer {nets[0]:.2f} + cascades {nets[1]:.2f} + flat shadow {nets[2]:.2f}; '
            f'{"over" if sum(nets) >= SET_MIN_MS else "UNDER"} its line of {SET_MIN_MS} ms; {items:.0f} items a frame, {100 * left / items:.1f} % left to DCS']


def decide(rounds):
    """rounds: [{arm: (windows, faults)}]. (verdict, cascades, lines, totals)"""
    wins = [w for r in rounds for ws, _ in r.values() for w in ws]
    faults = [f for r in rounds for _, fs in r.values() for f in fs]
    none = [sum(w['looks']['none'][i] for w in wins) for i in range(6)]
    tot = {k: sum(w['looks'][k] if k in ('looks', 'away') else w['events'][k] for w in wins) for k in NEED}
    if sum(none):                                             # a lost line cannot take a seen change back
        notes = [n for w in wins for n in w['notes']]
        return 'KILL (' + ', '.join(f'{p} {n}' for p, n in zip(PARTS, none) if n) + ' changed with no event)', 'KILL', notes[:24] + faults, tot
    if faults:
        return 'INVALID', 'INVALID', faults, tot
    heavy = rounds[-1]['heavy'][0]
    design, said = buffers(wins, tot)
    ps = {g: [price([w for w in heavy if w['block'] == b and not w['last']], g, own) for b in (1, 2)] for g, own in (('gbuffer', OWN_US[design]), ('cascades', None))}
    g, lines = word(ps['gbuffer'], 'gbuffer')
    if PRICE_SESSIONS < 3 and g != 'INVALID':
        ends = [word([price([w for w in heavy if w['block'] == b and not w['last']], 'gbuffer', OWN_US[design] + d) for b in (1, 2)], 'gbuffer')[0] for d in (-PRICE_ERR_US, PRICE_ERR_US)]
        if ends != [g, g]:
            lines.append(f'{g} at our own price of {OWN_US[design]} us, {ends[0]} at {PRICE_ERR_US} less and {ends[1]} at as much more: OPEN until the bench has its third session')
            g = 'OPEN'
    c, cl = word(ps['cascades'], 'cascades')
    lines += cl + set_of_three(heavy, OWN_US[design]) + [said]
    if g == 'INVALID':
        return g, c, lines, tot
    miss = [k for k in NEED if tot[k] < NEED[k]]
    lines += [f'{WORDS[k]}: {tot[k]} (at least {NEED[k]})' for k in NEED]
    if g == 'CLOSED':                                         # the cascades are only an addition to it
        return g, c, lines, tot                               # too small whatever the events would have shown
    beside = [sum(w['looks']['beside'][i] for w in wins) for i in range(6)]
    turned = [sum(w['looks']['turned'][i] for w in wins) if r in TURNED else 0 for i, r in enumerate(LEFT)]
    if sum(beside) or sum(turned):
        return ('NO VERDICT (' + ', '.join([f'{p} {n} changed next to a shader reload that does not explain it' for p, n in zip(PARTS, beside) if n] +
                                           [f'{r}: {n} items were ours and are refused now' for r, n in zip(LEFT, turned) if n]) + ')', c,
                lines + [n for w in wins for n in w['notes']][:24], tot)
    if [k for k in miss if k != 'shaders_seen']:
        return 'NO VERDICT (too few: ' + ', '.join(WORDS[k] for k in miss) + ')', c, lines, tot
    return g + (' (shader reload not seen)' if miss else ''), c, lines, tot


def report(rounds):
    out = []
    table = lambda head, rows: ['| ' + ' | '.join(head) + ' |', '|' + '---|' * len(head)] + ['| ' + ' | '.join(str(x) for x in r) + ' |' for r in rows] + ['']
    for r in rounds:
        for arm, (ws, _) in r.items():
            for b in ARMS[arm]:
                xs = [w for w in ws if w['block'] == b and not w['last']]
                read = sum(w['kinds'][3] for w in xs)
                if not read:
                    continue
                out += [f'### {arm}, block {b}', '']
                ps = [(g, price(xs, g)) for g in GROUPS]
                out += table(['pass', 'calls', 'items', 'left', 'stock us', 'items ms', 'loop ms', 'net ms', 'net at 10 %'],
                             [[g, f'{p["calls"]:.1f}', f'{p["timed"]:.0f}', f'{100 * p["left"] / max(p["covered"] + p["left"], 1e-9):.1f} %', f'{p["our_us"]:.3f}' if p['ours_n'] else '-', f'{p["items_ms"]:.2f}',
                               f'{p["loop_ms"]:.2f}', f'{p["net"]:.2f}' if p['ours_n'] else '-', f'{p["net10"]:.2f}' if p['ours_n'] else '-'] for g, p in ps if p and p['calls']])
                for g in GROUPS:
                    p = price(xs, g)
                    if not p or not p['timed']:
                        continue
                    n = sum(p['why'])
                    out += [f'{g}: {p["calls"]:.1f} calls a frame, {n:.0f} items, foreign {p["foreign"]:.1f}, record shared with the G-buffer {p["known"]:.0f}. Net {p["net"]:.2f} ms.', '']
                    out += table(['reason'] + list(LEFT), [['items a frame'] + [f'{v:.1f}' for v in p['why']]])
                    out += table(['run'] + list(RUNS), [['runs a frame'] + [f'{v:.1f}' for v in p['runs']], ['items in them'] + [f'{v:.0f}' for v in p['ins']]])
                    rows = []
                    for c in range(COLS):
                        cs = [w['cells'][(g, c, k)] for w in xs for k in CLASSES]
                        t = sum(x['our'] for x in cs)
                        ni = sum(x['n'][3] for x in cs)
                        if ni:
                            own = sum(w['item_ns'] for w in xs) / len(xs) / 1000
                            rows.append([c, f'{ni / read:.0f}', f'{100 * (1 - sum(x["why"][0] + x["why"][-1] for x in cs) / ni):.1f} %',
                                         f'{sum(x["our_us"] for x in cs) / t - own:.3f}' if t else '-', f'{100 * sum(x["known"] for x in cs) / ni:.0f} %'])
                    out += table(['view' if g == 'gbuffer' else 'call', 'items', 'refused', 'stock us', 'known'], rows)
                k = [w['looks'] for w in xs]
                of, ch = [sum(x['of'][i] for x in k) for i in range(len(LIVE))], [sum(x['live'][i] for x in k) for i in range(len(LIVE))]
                out += table(['live field'] + list(LIVE), [['changed at a look'] + [f'{100 * a / o:.2f} %' if o else '-' for a, o in zip(ch, of)]])
                out += table(['part'] + list(PARTS), [['changed, explained'] + [sum(x['by'][i] for x in k) for i in range(6)], ['changed, no event'] + [sum(x['none'][i] for x in k) for i in range(6)]])
                b = [sum(x['bufs'][i] for x in k) for i in (0, 1)]
                out += [f'Buffers, live: {sum(b)} of {sum(x["looks"] for x in k)} looks found another one; a load or unload of that very place told of {b[0]}, nothing of {b[1]}.', '']
                e = [w['events'] for w in xs]
                out += [f'Unloads {sum(x["unloads"] for x in e)}: on another thread {sum(x["un_other"] for x in e)}, begun inside a terrain loop {sum(x["un_inloop"] for x in e)}. '
                        + (f'Freed items {sum(x["frees"] for x in e)}: on another thread {sum(x["free_other"] for x in e)}, inside a terrain loop {sum(x["free_inloop"] for x in e)}. ' if all('free_other' in x and 'free_inloop' in x for x in e) else '') +
                        f'Freed items with a copy {sum(x["kept"] for x in e)}, of them after a mission event {sum(x["late"] for x in e)}. Read calls with no item of ours, list not read: {sum(w["bare"] for w in xs)}.', '']
                def stock(c):
                    cs = [w['cells'][('gbuffer', q, c)] for w in xs for q in range(COLS)]
                    t, own = sum(x['our'] for x in cs), sum(w['item_ns'] * w['frames'] for w in xs) / sum(w['frames'] for w in xs) / 1000
                    return f'{sum(x["our_us"] for x in cs) / t - own:.3f}' if t else '-'
                out += table(['G-buffer items a frame', 'all', 'ours', 'stock us, ours'],
                             [[c] + [f'{sum(w["cells"][("gbuffer", q, c)]["why"][i] for w in xs for q in range(COLS) for i in s) / read:.0f}' for s in (range(len(LEFT)), (0,))] + [stock(c)] for c in CLASSES])
                out += [f'Dropped for an interrupt {sum(w["spikes"] for w in xs)}, calls in other passes {sum(w["outside"] for w in xs)}, nested {sum(w["nested"] for w in xs)}.', '']
    return out


def tree_states(lines):
    """Whether the tree packing was in: ([(block, last, state)] by window, state of the capture after the census). A window is logged at its end."""
    stamp, day, prev = re.compile(r'^(\d\d):(\d\d):(\d\d\.\d+) (.*)$'), 0, 0.0
    rule, pack, cur, log, wins, off = None, False, None, [], [], None
    for line in lines:
        m = stamp.match(line)
        if not m:
            continue
        t, s = int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3]), m[4]
        day += 86400 if t < prev - 43200 else 0
        prev, t = t, t + day
        if s.startswith('billboard pack status: '):
            pack = s.startswith('billboard pack status: on')
        elif s.startswith('trees by limit') and 'observe only, nothing switched' not in s:
            if 'distant trees stock (spread and packing off' in s:
                rule = 'out'
            elif 'distant trees back on' in s or re.match(r'trees by limit: (on|off|observe only|waiting) \(', s):
                rule = 'in'
        elif s.startswith('own census: block='):
            f = fields(s[12:])
            wins.append((t - float(f['sec']), t, int(f['block']), f['last'] == '1'))
        elif s.startswith('own census: off'):
            off = t
        now = rule if rule != 'in' or pack else 'not ready'
        if now != cur:
            log.append((t, now))
            cur = now

    def over(a, b):
        seen = {next((x for at, x in reversed(log) if at <= a), None)} | {x for at, x in log if a < at <= b}
        return 'cannot be told' if None in seen else seen.pop() if len(seen) == 1 else 'changed'
    return [(b, last, over(a, z)) for a, z, b, last in wins], over(off, prev + day) if off is not None else 'cannot be told'


def tree_report(run):
    """(lines, rows of the table): REPORT only."""
    out, rows = [], []
    for arm in ARMS:
        d = arm_dir(run, arm)
        p = os.path.join(d, 'DcsQvCull.log') if d else ''
        ws, after = [], 'cannot be told'
        if os.path.isfile(p):
            with open(p, encoding='utf-8', errors='replace') as fh:
                ws, after = tree_states(fh.read().splitlines())
        for b in ARMS[arm]:
            st = [s for x, last, s in ws if x == b and not last]
            n = {s: st.count(s) for s in dict.fromkeys(st)}
            out.append(f'tree packing, {arm} block {b}: ' + (', '.join(f'{s} in {c} windows' if s != 'in' else f'in for {c} windows' for s, c in n.items()) or 'cannot be told, no window'))
            rows += [[f'{arm} {b}', i + 1, s] for i, s in enumerate(st)]
        if arm == 'heavy':
            out.append(f'tree packing, stack capture: {after}')
    return out, rows


def camera_report(run):
    """REPORT only: where the camera was in each leg of heavy, from 35 s of mission time on, when the blocks begin (leg 1 is block 1, leg 2 is block 2, leg 3 the capture)."""
    d = arm_dir(run, 'heavy')
    p = os.path.join(d, 'orbit.tsv') if d else ''
    far = {}
    if os.path.isfile(p):
        with open(p, encoding='utf-8', errors='replace') as fh:
            for line in fh:
                c = line.rstrip('\n').split('\t')
                try:
                    if len(c) == 13 and float(c[1]) >= 35 and c[3] == 'off':
                        far.setdefault(int(c[12]), []).append(float(c[7]))
                except ValueError:
                    continue
    out = []
    for leg, what in ((1, 'block 1'), (2, 'block 2'), (3, 'stack capture')):
        m = far.get(leg)
        if not m:
            out.append(f'camera, heavy {what}: cannot be told')
            continue
        away = sum(x > 10 for x in m) / len(m)               # metres from the aircraft's own point; the cockpit is at about 5
        out.append(f'camera, heavy {what}: ' + ('in the cockpit' if not away else f'OUTSIDE the aircraft in {100 * away:.0f} % of the time, the plan says cockpit'))
    return out


def early_check(argv):
    import early
    a = early.args(argv)
    p = os.path.join(a.arm, 'DcsQvCull.log')
    lines = open(p, encoding='utf-8', errors='replace').read().splitlines() if os.path.isfile(p) else []
    if not any('own census: on, measure only' in l for l in lines):
        why = [l.split('own census: ')[1] for l in lines if 'own census: not installed' in l]
        return early.finish([why[-1] if why else 'the census is not in'], [])
    wins, _ = parse(lines)
    bad = sum(sum(w['looks']['none']) for w in wins)
    stopped = [l.split('own census: ')[1] for l in lines if 'own census: SELF CHECK FAILED' in l]
    if not stopped and not any('own census: self check passed' in l for l in lines):
        stopped = ['no window passed the self check yet']
    return early.finish(stopped[:1] + ([f'{bad} changes with no event: the answer is known'] if bad else []), [])


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--first', default='')
    a = ap.parse_args(argv)
    if a.first and os.path.abspath(a.first) == os.path.abspath(a.run):
        ap.error('--first is the round itself')
    rounds = [{arm: read_arm(r, arm) for arm in ARMS} for r in ([a.first] if a.first else []) + [a.run]]
    v, c, lines, tot = decide(rounds)
    trees, rows = tree_report(a.run)
    lines = lines + trees + camera_report(a.run)
    md = [f'# Read-out Q64 own terrain renderer census: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_towncensus.py (criteria pre-registered in its docstring).', '',
          f'**Verdict: {v}**', '', f'Cascades alone: {c}', ''] + [f'- {l}' for l in lines] + [''] + report(rounds)
    md += ['### Tree packing (TreesByLimit) by window', '', '| block | window | packing |', '|---|---|---|'] + [f'| {b} | {i} | {s} |' for b, i, s in rows] + ['']
    out = os.path.join(a.run, f'readout-{ITEM}.md')
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': v, 'cascades': c, 'lines': lines, 'totals': tot, 'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print(f'VERDICT {ITEM}: {v} (cascades {c})')
    for l in lines:
        print('  ' + l)
    print('wrote', out)
    return 0


if __name__ == '__main__':
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    sys.exit(main())
