r"""The count of whole empty terrain items a proof could leave out ([RtMeasure] EmptyItemsCount). Rules: native/dcsqvcull/notes/empty-items.md, step 0. The limit
is the note's; what the note leaves open is fixed here, 2026-12-16, before any flight of it. One start, heavy Germany as in the scope flight (20261216-1251).

  legs     marks `empties parked on|off` and `empties turn on|off`, each with a recording folder of its own. A recording counts for the leg in which its chain ran.
  value    whole items proven empty a frame: per chain (place in its frame) the median of its parked recordings, added up. Proof: a cell of 25 m, the view not used,
           children closed, the CPU's list object by object, ground details never empty.
  entry    parked: every chain of the frame 3 times or more (one that draws nothing each time has no items: 3 such captures stand for it), the same number of chains throughout (frames with another number are left out, 1 recording in 10 at most); the blocks around the camera not cut off; every draw's count the number
           of records of its bucket; one build; no block changed in place (the module's recheck);
           the items of G-buffer, cascades and flat shadow each within 15 % of the scope flight; DCS in front. Else NO DATA.
  wrong    one draw called empty whose count is not 0, in any recording, by its own proof or by one made at another moment or for another view: STOP, FIND THE CAUSE.
  verdict  proven x 0.4 us x 0.8 - 0.25 ms. 0.5 ms or more (2,344 items), and the proven items cost DCS 1.69 ms or more a frame (amendment 3): GO ON TO STEP 1. Less of either: CLOSED.
  OPEN     in place of either, so these can only take a verdict away: the smallest and the largest recordings give different verdicts; GO without 20 proofs used for
           another view direction, or without a turn of 60 degrees; CLOSED while a chain proved nothing at all, if the most it could have would pass.
  early    in the turning leg: the view of DCS's own recorded cameras has to have turned by 10 degrees, else the start ends, INVALID (added after 2201, whose view stood still).
           Parked, 35 s in (60 until 2201; the rig's watchdog), the recordings themselves are read, without the counter: every chain 3 times or more, the entry limits on blocks and
           items, the other producers' inputs whole and of a known kind, nothing unknown writing into a chain. Else the start ends there, INVALID.
  AMENDED  2026-12-16, 21:45, after the start 20261216-2105 was stopped as INVALID by the early look (nothing judged, no verdict) and before the next one.
           1. The empty items are no longer compared with the scope flight, only the items. Scope's hook took DCS's place of the arguments, which is in 4-byte words, as
              bytes (terrain_items.h, fixed), so its 1,853 / 1,066 / 508 empty items and 2.473 ms are void: the same wrong words read from the recordings of 2105 give its
              cascade numbers to the item (171 / 206 / 310 / 382). Its items do not depend on it and agree: 3,060 / 1,768 / 827 against 3,060 / 1,767 / 827. What takes the place
              of the comparison was there already: every draw's count is the number of records of its bucket. The items alone say less about the view than both did.
           2. SEEN while looking for the cause, so known before the next start: 2105 has 4,355 empty items, and without the ground details, which is no proof (their list was
              cut at 1 MiB, also fixed), 2,538 of them proven. The count can therefore pass by 8 % at most in that scene. No line was made easier after that.
           3. The line of 2,344 stays. Its price was asked for again from times that do not use the place of the arguments: 0.733-0.750 us an empty item instead of 0.722,
              which alone gives 2,255-2,308; but the note saves 0.3 us, not 0.4, on a flat shadow item, which brings it to 2,333-2,388. Checked by a second reader.
              ADDED, it can only take a GO away: a proven item counts at the price of its column (PRICE, the mean time of ALL its instancer items in the scope flight, hook out), and the
              sum has to reach what 2,344 items stood for, 2,344 x 0.7216 us = 1.69 ms. An item of cascade 0 costs twice one of the flat shadow.
           4. Still a guess: the 0.4 us. How much of an item's time its neighbour pays when it is left out is not measured.
  REFLOWN  20261216-2201 is OPEN: parked 2,534 items (+0.56 ms, 1.83 ms of DCS's time), but the view stood still, a fault of the plan. SEEN before the next start, therefore: the parked
           half. No rule or line changed for it; the plan turns the head through the capture layer (60 degrees a side is all it allows) and the legs are shorter. A start is judged whole, by its own
           parked leg and its own turn; 2201's parked leg is not joined to another start's turn.
  regime   no rule uses a frame time or asks for a CPU limit: the value is a number of items, the price per item is the note's.
  costs    shown, not judged: the CPU's list refused as a whole, no bound for the ground details, and the upper bound (the view's own blocks, no other producer).

  py -3 -I readout_emptyitems.py --run <round> --count <folder with the recordings> --counter <EmptyItemsCount.exe>
  py -3 -I readout_emptyitems.py --early --arm <run>\\early --item emptyitems --plan <folder with the recordings>
  py -3 -I readout_emptyitems.py --reference <scope round>      the entry limits against every window of the scope flight
"""
import argparse
import datetime as dt
import json
import math
import os
import re
import statistics
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import early    # noqa: E402
import readout_block1 as rb    # noqa: E402
import readout_scope as rs     # noqa: E402

PASSES = ('gbuffer', 'c0', 'c1', 'c2', 'c3', 'flat')                     # the recorder's order (rt_measure.h PassIx)
GROUPS = {'gbuffer': (0,), 'cascades': (1, 2, 3, 4), 'flat': (5,)}
REF = {'gbuffer': 3060, 'cascades': 1767, 'flat': 827}                   # scope flight 20261216-1251: items a frame
PRICE = {'gbuffer': (1.055, 0.703, 0.629, 0.598), 1: 1.202, 2: 0.774, 3: 0.676, 4: 0.579, 5: 0.571}      # us an item: views in their order, then by pass
WORTH_MS = 1.69                                                          # amendment 3
EARLY_YAW = 10                                                           # degrees in the first 20 s of the turning leg
US, USABLE, COST_MS, LINE_MS = 0.4, 0.8, 0.25, 0.5                       # the note's rule
NEAR_REF, MIN_REC, MIN_TURNED, MIN_YAW = 0.15, 3, 20, 60
DRAWS, EMPTY_DRAWS, PROVEN_DRAWS, ITEMS, EMPTY, PROVEN, WRONG, WRONG_AUX, WRONG_CHILD, FULL, EMPTY_TICKS, PROVEN_TICKS = range(12)
MARK = re.compile(r'^empties (parked|turn) (on|off)$')
WAYS = ('proof', 'upper', 'list_refused', 'no_ground')


def ms(n):
    return n * US / 1000 * USABLE - COST_MS


def passes(n):
    return ms(n) >= LINE_MS - 1e-9


def worth(rows, pick=statistics.median, instead=None):
    """ms a frame the proven items cost DCS now: each at the price of its view, cascade or the flat shadow."""
    views = sorted({r['chain'] for r in rows if r['ways']['proof']['pass'][0][ITEMS]})
    us = 0.0
    for p in range(6):
        for c in views if p == 0 else (None,):
            mine = [r for r in rows if c is None or r['chain'] == c]
            price = PRICE['gbuffer'][min(views.index(c), 3)] if p == 0 else PRICE[p]
            us += price * per_frame(mine, 'proof', PROVEN, pick, (p,), instead)
    return us / 1000


def legs(marks):
    out = {}
    for t, l in marks:
        m = MARK.match(l)
        if m:
            out.setdefault(m.group(1), {})[m.group(2)] = t
    return {k: (v['on'], v['off']) for k, v in out.items() if len(v) == 2 and v['on'] < v['off']}


def count(folder, counter):
    """[(session, its JSON lines)], oldest first, and what went wrong."""
    out, bad = [], []
    for s in sorted(d for d in (os.listdir(folder) if os.path.isdir(folder) else []) if re.fullmatch(r'\d{8}_\d{6}', d)):
        p = os.path.join(folder, s)
        keep = os.path.join(folder, s + '.jsonl')
        if counter:
            r = subprocess.run([counter, p], capture_output=True, text=True)
            if r.returncode:
                bad.append(f'{s}: the counter ended with {r.returncode}: {r.stderr.strip()[:150]}')
                continue
            with open(keep, 'w', encoding='utf-8') as fh:
                fh.write(r.stdout)
        if not os.path.isfile(keep):
            bad.append(f'{s}: not counted')
            continue
        with open(keep, encoding='utf-8') as fh:
            rows = [json.loads(x) for x in fh if x.strip()]
        if not rows or rows[-1].get('k') != 'pairs':
            bad.append(f'{s}: the count is cut short')
            continue
        out.append((s, rows))
    return out, bad


def in_leg(row, leg):
    """Did the recording's chain run inside the leg? day_ms is the local time of day, as the marks'."""
    a, z = leg
    day = dt.datetime(a.year, a.month, a.day)
    t = day + dt.timedelta(milliseconds=row['day_ms'])
    return a <= t <= z


def per_frame(rows, way, field, pick=statistics.median, ps=range(6), instead=None):
    """Sum over the chains of a frame of `pick` over a chain's recordings. instead: the way used for a recording whose proof gave nothing at all."""
    by = {}
    for r in rows:
        w = r['ways'][instead if instead and r['ways'][way]['all'] else way]
        by.setdefault(r['chain'], []).append(sum(w['pass'][p][field] for p in ps))
    return sum(pick(v) for v in by.values())


def usual(rows):
    """The recordings of frames with the usual number of chains; all of them when more than 1 in 10 has another."""
    n = [r['chains'] for r in rows]
    top = max(set(n), key=n.count) if n else 0
    keep = [r for r in rows if r['chains'] == top]
    return keep if 10 * (len(rows) - len(keep)) <= len(rows) else rows


def entry(rows, faults, idle=None):
    """Why the parked recordings cannot be judged. idle: {chain: captures in which it drew nothing}."""
    out = list(faults)
    if not rows:
        return out + ['no parked recording']
    chains = {r['chains'] for r in rows}
    if len(chains) != 1:
        out.append(f'the number of chains in a frame changed: {sorted(chains)}')
    idle, few, mixed = idle or {}, [], []
    for c in range(max(chains)):
        n, z = sum(r['chain'] == c for r in rows), idle.get(c, 0)
        if n and 10 * z > n + z:
            mixed.append(c)
        elif (n or z) < MIN_REC:
            few.append(c)
    if mixed:
        out.append(f'chains that drew only in some frames: {mixed}')
    if few:
        out.append(f'chains with fewer than {MIN_REC} recordings: {few}')
    cut = [r['name'] for r in rows if r['near'] != r['near_all']]
    if cut:
        out.append(f'the blocks around the camera were cut off in {len(cut)} recordings')
    for g, ref in REF.items():
        v = per_frame(rows, 'proof', ITEMS, ps=GROUPS[g])
        if abs(v - ref) > NEAR_REF * ref:
            out.append(f'{g}: {v:.0f} items a frame, the scope flight had {ref}')
    return out


def verdict(parked, turn, pairs, faults, idle=None, every=None, turn_pairs=None):
    """(word, why). parked, turn: chain rows; pairs: the pair rows of all sessions; every: all recordings, also outside the legs; turn_pairs: those of the turning leg."""
    every = every or parked + turn
    turn_pairs = pairs if turn_pairs is None else turn_pairs
    own = [(r['name'], sum(p[WRONG] for p in r['ways']['proof']['pass'])) for r in every]
    wrong, used = sum(n for _, n in own), sum(p['wrong'] for p in pairs)
    if wrong or used:
        where = next((n for n, k in own if k), '') or next(p['first'] for p in pairs if p['wrong'])
        return 'STOP, FIND THE CAUSE', f'{wrong} draws called empty were not, {used} more with a proof made elsewhere; first: {where}'
    bad = sum(r['bad_count'] for r in every)
    if bad:
        return 'NO DATA', f'{bad} draws whose count is not the number of their records: the recording is not trusted'
    parked = usual(parked)
    why = entry(parked, faults, idle)
    if why:
        return 'NO DATA', '; '.join(why)
    n, lo, hi = (per_frame(parked, 'proof', PROVEN, f) for f in (statistics.median, min, max))
    most = per_frame(parked, 'proof', PROVEN, max, instead='upper')
    w, wl, wh = (worth(parked, f) for f in (statistics.median, min, max))
    say = f'{n:.0f} whole items proven a frame ({lo:.0f} to {hi:.0f}): {ms(n):+.2f} ms after cost, {LINE_MS} asked for; they cost DCS {w:.2f} ms ({wl:.2f} to {wh:.2f}), {WORTH_MS} asked for'
    if (passes(lo) and wl >= WORTH_MS) != (passes(hi) and wh >= WORTH_MS):
        return 'OPEN', say + ': the recordings do not agree on it'
    if passes(n) and w >= WORTH_MS:
        turned = sum(p['turned'] for p in turn_pairs)
        yaw = turned_by(turn)
        if turned < MIN_TURNED or yaw < MIN_YAW:
            return 'OPEN', say + f', but the turning view is not shown: {turned} proofs used for another direction, {yaw:.0f} degrees'
        return 'GO ON TO STEP 1', say
    if passes(most) and worth(parked, max, 'upper') >= WORTH_MS:
        dead = sorted({r['chain'] for r in parked if r['ways']['proof']['all']})
        return 'OPEN', say + f', but chains {dead} proved nothing at all and could have brought it to {most:.0f}'
    return 'CLOSED', say


def turned_by(rows):
    """Degrees covered by one view in the turning leg: the circle less its largest gap."""
    best = 0.0
    for c in {r['chain'] for r in rows if r['ortho'] == 0}:              # the views of one frame look different ways by themselves
        y = sorted({round(r['yaw'] % 360, 1) for r in rows if r['chain'] == c})
        if len(y) > 1:
            best = max(best, 360 - max([b - a for a, b in zip(y, y[1:])] + [y[0] + 360 - y[-1]]))
    return best


def judge(run, folder, counter):
    r = dict(notes=[], verdict='NO DATA: no start with this counter')
    for arm, ls in rs.arms_with(run, 'empty items count: on, measure only')[:1]:
        bad, ex = rs.broken(arm, run, ls)
        r['notes'].append(f'{os.path.basename(arm)}, exit {ex}')
        if bad:
            r['verdict'] = 'INVALID: ' + bad[0]
            return r
        lg = legs(rb.marks(arm))
        sessions, faults = count(folder, counter)
        builds = {m.group(1) for l in ls for m in [re.search(r'empty items count: on, .* build=(\S+)', l)] if m}
        if len(builds) != 1:
            faults.append(f'{len(builds)} builds')
        rows = {'parked': [], 'turn': []}
        for s, lines in sessions:
            for x in lines:
                if x['k'] == 'bad':
                    r['notes'].append(f'{s} {x["name"]}: not read: {x["why"]}')
                for k in rows:
                    if x['k'] == 'chain' and k in lg and in_leg(x, lg[k]):
                        rows[k].append(x)
        for k in rows:
            if k not in lg:
                (faults if k == 'parked' else r['notes']).append(f'no {k} leg')
        if 'parked' in lg:
            off = rb.dcs_not_front(arm, *lg['parked'])
            if off:
                faults.append(off)
        pairs = [x for _, lines in sessions for x in lines if x['k'] == 'pairs']
        changed = sum(int(m.group(1)) for l in ls for m in [re.search(r'blocksChanged=(\d+)', l)] if m)
        if changed:
            faults.append(f'{changed} blocks changed in place: a recording may hold newer objects than its frame')
        every = [x for _, lines in sessions for x in lines if x['k'] == 'chain']
        idle, turn_pairs = {}, []
        for _, lines in sessions:
            mine = [x for x in lines if x['k'] == 'chain']
            if any(x in rows['parked'] for x in mine):
                idle.update({int(c): n for x in lines if x['k'] == 'nodraws' for c, n in x['chains'].items()})
            if any(x in rows['turn'] for x in mine):
                turn_pairs += [x for x in lines if x['k'] == 'pairs']
        word, why = verdict(rows['parked'], rows['turn'], pairs, faults, idle, every, turn_pairs)
        r['verdict'] = f'{word}: {why}'
        r['notes'].append(f'{len(rows["parked"])} parked recordings, {len(rows["turn"])} while turning over {turned_by(rows["turn"]):.0f} degrees')
        for p in pairs:
            r['notes'].append(f'proofs used elsewhere: {p["used"]} of {p["pairs"]} ({p["turned"]} for another direction), {p["full"]} full draws looked at, refused: {p["no"]}')
        rows['parked'] = usual(rows['parked'])
        if rows['parked']:
            r['table'] = {w: {g: round(per_frame(rows['parked'], w, PROVEN, ps=ps)) for g, ps in GROUPS.items()} for w in WAYS}
            r['seen'] = {g: [round(per_frame(rows['parked'], 'proof', f, ps=ps)) for f in (ITEMS, EMPTY)] for g, ps in GROUPS.items()}
            r['nothing'] = sorted({x['chain'] for x in rows['parked'] if x['ways']['proof']['all']})
    return r


def raw(folder):
    """One recording as the counter's chain row, as far as its files say it without a proof; its 'bad' lists what no proof can be made from."""
    def words(name):
        with open(os.path.join(folder, name), 'rb') as fh:
            b = fh.read()
        return struct.unpack(f'<{len(b) // 4}I', b[:len(b) // 4 * 4])
    with open(os.path.join(folder, 'meta.txt'), encoding='utf-8') as fh:
        m = rs.fields(fh.read())
    items, draws, ps, bad = words('items.bin'), words('draws.bin'), [[0] * 12 for _ in range(6)], []
    for i in range(0, len(items), 3):
        d0, n = items[i], items[i + 1]
        if n and (d0 + n) * 4 <= len(draws) and draws[d0 * 4] < 6:
            ps[draws[d0 * 4]][ITEMS] += 1
            ps[draws[d0 * 4]][EMPTY] += not any(draws[k * 4 + 1] for k in range(d0, d0 + n))
    if int(m['foreign']):
        bad.append('an unknown shader wrote into the chain')
    for k in range(int(m['aux'])):
        a = words(f'aux{k}.bin')
        x, stride, cb0, size = a[1], a[3], a[4], a[5]
        if stride == 52 and cb0 >= 16:
            want = min(a[6 + 2], x * 128) * 52
        elif stride == 32 and cb0 >= 52:
            want = a[6 + 12] * 32
        else:
            bad.append(f'a producer of a kind nobody has read (elements of {stride} bytes, {cb0} bytes of constants)')
            continue
        if size < want:
            bad.append(f'the list of a producer is cut: {size} of {want} bytes')
    w = {'all': 0, 'pass': ps}
    return {'name': os.path.basename(folder), 'chain': int(m['chain']), 'chains': int(m['chains']), 'near': int(m['near']), 'near_all': int(m['near_all']), 'ways': {'proof': w}, 'bad': bad}


def views(folder):
    """[{chain, yaw, ortho}] of a session's complete recordings: the direction of DCS's camera, as the counter reads it (cb11: planes at +448, orthographic mode at +704)."""
    out = []
    for d in sorted(os.listdir(folder)):
        p = os.path.join(folder, d)
        if os.path.isfile(os.path.join(p, 'meta.txt')):
            with open(os.path.join(p, 'cb11.bin'), 'rb') as fh:
                b = fh.read()
            x, _, z = struct.unpack_from('<3f', b, 448)
            out.append({'chain': int(re.match(r'c(\d+)_', d).group(1)), 'yaw': math.degrees(math.atan2(x, z)), 'ortho': struct.unpack_from('<i', b, 704)[0]})
    return out


def early_turn(arm, folder, ses):
    """The look in the turning leg: nothing but whether DCS's camera turns."""
    probs, info = early.common(arm, None, module=True, need_marks=False)
    v = views(os.path.join(folder, ses[-1])) if len(ses) > 1 else []
    deg = turned_by(v)
    if deg < EARLY_YAW:
        probs.append(f'the view does not turn: {deg:.0f} degrees in {len(v)} recordings of the turning leg')
    return probs, info + [f'{len(v)} recordings while turning, {deg:.0f} degrees']


def early_check(arm, folder):
    ses = sorted(d for d in (os.listdir(folder) if os.path.isdir(folder) else []) if re.fullmatch(r'\d{8}_\d{6}', d))
    if any(l == 'empties turn on' for _, l in rb.marks(arm)):
        return early_turn(arm, folder, ses)
    probs, info = early.common(arm, None, module=True, need_marks=False)
    rows = []
    for d in sorted(os.listdir(os.path.join(folder, ses[0]))) if ses else []:
        p = os.path.join(folder, ses[0], d)
        if os.path.isfile(os.path.join(p, 'meta.txt')):      # written last: complete
            rows.append(raw(p))
    rows, idle = usual(rows), {}
    nd = os.path.join(folder, ses[0], 'nodraws.bin') if ses else ''
    if os.path.isfile(nd):
        with open(nd, 'rb') as fh:
            b = fh.read()
        idle = {c: n for c, n in enumerate(struct.unpack(f'<{len(b) // 4}I', b)) if n}
    probs += entry(rows, [], idle)
    probs += sorted({f'chain {r["chain"]}: {b}' for r in rows for b in r['bad']})
    info.append(f'{len(rows)} recordings of {len({r["chain"] for r in rows})} chains')
    return probs, info


def reference(run):
    """The entry limits against each window of the scope flight: [(time, {group: items}, why not)]."""
    out = []
    for arm, ls in rs.arms_with(run, 'terrain scope: sec=')[:1]:
        for w in rs.windows(rb.timed(arm, ls))[0]:
            read, g, why = w['head']['read'], {}, []
            for x in w['items']:
                if 'inst_drawn' in x and x['group'] in GROUPS:
                    g[x['group']] = g.get(x['group'], 0.0) + int(x['inst_drawn']) / read
            for k, items in REF.items():
                if k not in g:
                    why.append(f'{k} not there')
                elif abs(g[k] - items) > NEAR_REF * items:
                    why.append(f'{k} {g[k]:.0f}')
            out.append((w['t'], g, '; '.join(why)))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument('--run')
    ap.add_argument('--count', default='')
    ap.add_argument('--counter', default='')
    ap.add_argument('--reference')
    ap.add_argument('--early', action='store_true')
    ap.add_argument('--arm', default='')
    ap.add_argument('--plan', default='')
    a, _ = ap.parse_known_args(argv)
    if a.early:
        return early.guarded(lambda _: early.finish(*early_check(a.arm, a.plan)), argv)
    if a.reference:
        ws = reference(a.reference)
        for k, ref in REF.items():
            v = [w[1][k] for w in ws if k in w[1]]
            print(f'{k:<9} items {min(v):.0f}-{max(v):.0f} (limit around {ref})')
        print(f'{sum(not w[2] for w in ws)} of {len(ws)} windows inside the limits' + ''.join(f'\n  {w[0].time()} {w[2]}' for w in ws if w[2]))
        return 0
    if not a.run:
        ap.error('--run or --reference')
    r = judge(a.run, a.count, a.counter)
    with open(os.path.join(a.run, 'readout-emptyitems.json'), 'w', encoding='utf-8') as fh:
        json.dump(r, fh, indent=1, default=str)
    for g, v in r.get('seen', {}).items():
        print(f'SEEN {g:<9} {v[0]} items a frame, {v[1]} empty')
    names = {'proof': 'what counts', 'upper': 'the most there could be', 'list_refused': 'if the CPU list were refused', 'no_ground': 'if ground details had a perfect bound'}
    for w, v in r.get('table', {}).items():
        n = sum(v.values())
        print(f'PROVEN {names[w]:<38} {n:>5} = {ms(n):+.2f} ms  ({", ".join(f"{g} {k}" for g, k in v.items())})')
    if r.get('nothing'):
        print(f'CHAINS THAT PROVED NOTHING {r["nothing"]}')
    for n in r['notes']:
        print('  ' + n)
    print(f'VERDICT emptyitems {r["verdict"]}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
