"""readout_thold.py: [TerrainHold] On=1, terrain items across the views of one frame (terrain_hold.h; MEASUREMENTS.md anchor
q-new-dev-terrain-workers). Measure only: DCS draws everything itself. One start, frame generation off, heavy scene.

  py -3 -I readout_thold.py --run <round> [--engine-dir <live folder>] [--arm-dir <folder>]
  py -3 -I readout_thold.py --early --arm <run>\\early --item thold --arm-name th [--engine-dir <live folder>]

Writes <round>\\readout-thold.md / .json. Exit 0 with any verdict. --early exits 3 (abort) only when the census is not in or judges no
frame: the flight would end without data.

PRE-REGISTERED 2026-12-15, before any flight of this item. It replaces the text of 2026-12-14 after a safety review (SO5-THOLD-CODEX63.md):
only the second question is left, the frame to frame one is gone with its hooks. The lines did not change. Amendments only as dated
paragraphs written before the flight they apply to.

The flight (fly-r12-thold.ps1): heavy_germany_f4.miz, FG off, HoldPose, start keys of block5\\cum_heavy.json; 8 blocks of 40 s with
the census on, still motion motion still motion still still motion; motion = a constant synthetic head turn of 18 deg/s ([Suite]
PoseRotateDps). Then the census off and 60 s of CbShareCount (Q62: its lines are copied into the report, not judged here). Read: the windows (5 s) that carry the block's number and lie whole between 5 s after the block's mark and the next mark.

QUESTION: what share of the commands of the later G-buffer views is the same as in an earlier view of the same frame, in runs a replay could use?
Two levers, judged apart, still and in motion apart, the worse of the two:
  thold_patches   patches, the right eye's view from the left eye's of the same kind (periphery R from L, focus R from L). Line 0.30 ms net; GO
                  means a PROTOTYPE only.
  thold_views     patches and instancers of the three later views, each from the earliest view that drew the item. Line 0.80 ms net.

What an item of a later view is, command by command against the same item in the earlier view:
  strict   all bindings, states, registers and arguments equal; constant words that differ equal an input of the item's call, the same input in every item of both views
           that binds the buffer (small integers and round numbers do not count as that: they turn up by chance)
  words    strict, but for constant words of UNKNOWN origin that have one value in all items of that view: the view's own constants, perhaps
  differ   anything else. Not captured or not supported: not counted as equal either, and at most 2 % may be
Three readings of the runs (30 items or more that follow each other in both views, one call in each, the 12 longest lists of a call, the kinds of the lever together; whole runs, each
cut where an item fails; no share is multiplied with a length):
  strict   strict items, nothing left out. The only reading that can give GO.
  words    also the items with unknown words. Printed as "if those words are the view's".
  loose    words, with up to 8 items of the earlier view left out: a replay could do that only if it can empty recorded draws, which nobody has shown.
           The most this can ever be: only used to close the question.
  share    strict (or strict + words) items over all items of the later views, refused ones included
  net      per frame: for the items in runs, DCS's price of these items (time frames: the runs of what the last captured frame found strict, or strict or words; the observer's
           own hooks inside it taken off) less 0.134 us, less 0.064 us per streaming request of these runs that reached DCS and 0.005 us per one the
           payload answered as a repeat ([Texture] StreamDedupe, shipped); for upper no request is charged. What of them was not
           timed apart counts as costing DCS nothing for net and lower, and for upper as three times the mean of the other repeats, at most all of their time. The observer times the items of the
           captured lists and no others; under 90 % of them found and timed that reading cannot give GO.
           Less 0.134 us per item left out, 12 us per list and 2.7 us to put DCS's
           state back after it, 2 us per call of DCS's with such items, the LOOKUP of every item of every view (key, find and insert, as timed in keys frames), and the TAKING of every
           item put in for a later view, used or not.
  ends     taking 0.147 and 0.238 us (item_price_bench, references held, warm and cold); lookup as measured, and at least 0.07 us (the key here reads
           fewer fields than DCS's call depends on).
  upper, lower   net (with the dearer price) + 2.35 SE (one-sided 95 % on the 4 blocks of a state), net - SE; SE the larger of over windows and over block means.
AMENDED 2026-12-15, after 41 s on the ramp (round 20261215-1757, four windows) and before the judged flight. No line moved.
  1. The limit on "items with the same numbers as another" refused every window: 8.1, 7.7, 4.9 and 4.6 % of the patches of the four views, no instancer. The key
     leaves out what DCS passes with the item. The census now finds the twin by those words (terrain_hold.h Tell), and the limit counts what is left: pairs whose
     item could as well be another one with other commands, and new items that could as well have been the paired one (`clash`).
  2. Requests were charged 0.064 us each as counted before the payload's own dedupe, 7.5 a patch: more than half of DCS's price of the item, also against the side
     that closes. Counted apart now.
  3. Items whose partner could as well be another (`tie`; `clash` is the part of them that shows) are tolerated up to the limit, but each can break a run, and runs under
     30 items are not counted. So for upper each gives back the most it can have cost: 59 items (29 on both sides and itself), at three times the mean price of the repeats, two lists,
     and one more run where a call has all its lists. How much of it was lost in which block is not known, so the SE of upper is the one without it plus the
     largest it can add (`upper`). And the 60 % are only missed if they are missed with every `clash` counted as equal.
  4. GO needs 0.02 ms more than the line: 90 % of the items timed holds for a window, not for each captured frame, and items missed at a window's end while the head turns
     can be worth about 0.013 ms of the lower bound (sixteenth review). NO-GO is not touched.
RULE, at an end:
  NO-GO (kill)   the upper bounds of all three readings are under the line, or under 60 % of the later items are strict or words
  GO             60 % strict, the lower bound of `strict` reaches the line and 0.02 ms more, and 90 % of these items were timed apart
  OPEN           neither
Verdict: NO-GO if killed at the cheap end; GO if GO at the dear end; else OPEN.
INVALID, before any of it, whatever the numbers say (every judged window is checked):
  a block missing or with under 4 windows; a window inside a block that does not carry its number, or whose length cannot be read; a line cut, missing or twice (each window names its number of lines); a row of a mode, family or view missing; a
  view without items; items that are not refused + repeat + first seen; a first seen item of an earlier view not charged as taken; pairs that are not the
  repeats, the results and the signatures exactly; more items in runs than the results allow, or items without lists; more timed, seen or repeated than there are; a number below
  zero or not finite; frames of a kind missing; under 80 % of the items timed or
  looked up; no streaming request seen in a family and view; a mission event; [D3D] TerrainPrefetch or its timer on in any frame; over 5 % of the recorded frames dropped; over 2 % of the pairs not captured or
  not supported, or too many differences to list; over 2 % of the pairs that could be another item with other commands (both for each
  lever, in every window and over a state); under 500 pairs still or in motion.

NOT OBSERVED, said with every verdict: what a constant buffer held before the item (the origin of an unknown word), tasks and gc requests of DCS between the
views, uploads. A GO is therefore a GO to a prototype that has to prove them. The net is an upper bound: putting differing words into recorded commands,
contention of recording threads with DCS's and a fallback are not priced.
"""
import argparse
import datetime as dt
import json
import math
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE_REL = os.path.join('artifacts', 'fable-audit-2026-12-07', 'live')
ITEM, ARM = 'thold', 'th'
PLAN = ('still', 'motion', 'motion', 'still', 'motion', 'still', 'still', 'motion')
EXEC_US, REQ_US, REPEAT_US, LIST_US, RESTORE_US, CALL_US = 0.134, 0.064, 0.005, 12.0, 2.7, 2.0
ENDS = (('cheap', 0.147, 0.0), ('dear', 0.238, 0.07))  # name, taking, the least a lookup costs
UPPER_SE, SHARE_MIN, MIN_PAIRS = 2.35, 0.60, 500
SETTLE_S, MIN_WINDOWS, MAX_WINDOW_S = 5.0, 4, 8.0
MAX_BAD, MAX_DROPPED, MIN_TIMED = 0.02, 0.05, 0.80
MAX_LISTS, DEAR, MIN_PRICED, CUT, GO_SPARE = 12, 3.0, 0.90, 59, 0.02  # lists of a call; an item not timed apart costs at most this many times the mean of the other repeats
MODES, FAMS, VIEWS, READS = ('pair', 'any'), ('patch', 'inst'), (0, 1, 2, 3), ('strict', 'words', 'loose')
LEVERS = {'patches': dict(mode='pair', fams=('patch',), later=(1, 3), line=0.30, what='patches, right eye from left eye'),
          'views': dict(mode='any', fams=FAMS, later=(1, 2, 3), line=0.80, what='patches and instancers of the three later views')}
UNKNOWN = ('not observed: what constants held before an item, DCS tasks and gc requests between the views, uploads; '
           'the net is an upper bound')

KIND = re.compile(r'terrain hold( view| shot| sig| word| end)?: (block=.*)')
KV = re.compile(r'(\w+)=([^\s]+)')
ON_RX = re.compile(r'terrain hold: on, measure only, same frame, six slots')
REFUSED = re.compile(r'terrain hold: not installed: (.*)')
MARK_RX = re.compile(r'^block (\d+) (still|motion)$')
NEED = {'': ('block', 'sec', 'last', 'frames', 'idle', 'time', 'keys', 'shots', 'dropped', 'why', 'other', 'missions', 'spikes', 'prefetch', 'wrap_us', 'self_us'),
        'view': ('mode', 'fam', 'view', 'calls', 'mixed', 'items', 'refused', 'twice', 'tie', 'repeat', 'fresh', 'taken', 'look_n', 'look_us', 'first_n', 'first_us',
                 'rep_n', 'rep_us', 'run_n', 'run_us'),
        'shot': ('mode', 'fam', 'view', 'items', 'repeat', 'pairs', 'strict', 'words', 'differ', 'none', 'unsup', 'tie', 'clash', 'reqs', 'pass', 'hooks', 'lists', 'in', 'skip', 'run_reqs', 'run_pass', 'run_hooks'),
        'sig': ('mode', 'fam', 'view', 'n', 'sig'), 'word': ('mode', 'view', 'cb', 'word', 'kind', 'n'), 'end': ('lines',)}


def num(v):
    for f in (int, float):
        try:
            return f(v)
        except ValueError:
            pass
    return v


def ints(x):
    return [int(v) for v in str(x).split('/')]


def floats(x):
    return [float(v) for v in str(x).split('/')]


def windows(lines):
    """[{head, view: {(mode, fam, view): row}, shot: the same, sigs, words, t, bad: [what is wrong with its lines]}] in order."""
    out, w = [], None
    for t, l in lines:
        m = KIND.search(l)
        if not m:
            continue
        kind = (m.group(1) or '').strip()
        d = {k: num(v) for k, v in KV.findall(m.group(2))}
        if not kind:
            w = dict(head=d, view={}, shot={}, sigs=[], words=[], t=t, bad=[], n=1, end=None)
            out.append(w)
        elif w is None:
            continue
        else:
            w['n'] += 1
        if any(k not in d for k in NEED[kind]) or d.get('block') != w['head'].get('block') or w['end'] is not None:
            w['bad'].append('a line cut or out of place')
        elif kind in ('view', 'shot'):
            k = (d['mode'], d['fam'], d['view'])
            if k in w[kind]:
                w['bad'].append('a row twice')
            w[kind][k] = d
        elif kind == 'sig':
            w['sigs'].append(d)
        elif kind == 'word':
            w['words'].append(d)
        elif kind == 'end':
            w['end'] = d['lines']
    for w in out:
        if w['end'] != w['n']:
            w['bad'].append('lines missing')
    return out


def secs(x):
    return x.total_seconds() if isinstance(x, dt.timedelta) else float(x)


def blocks(marks):
    """{k: (state, start, end)} from [(time, label)]: a block ends at the next mark of any kind."""
    out = {}
    for i, (t, lab) in enumerate(marks):
        m = MARK_RX.match(lab)
        if m and i + 1 < len(marks):
            out[int(m.group(1))] = (m.group(2), t, marks[i + 1][0])
    return out


def judged(ws, bl):
    """{k: [windows]} that lie whole inside their own block, after the settle time; one that is inside a block by its time and does not fit it is there as a bad one."""
    out = {k: [] for k in bl}
    for w in ws:
        h = w['head']
        sane = all(isinstance(h.get(k), (int, float)) and math.isfinite(h[k]) and h[k] >= 0 for k in ('block', 'sec', 'last'))
        b = bl.get(h['block']) if sane else None
        if b and h['last'] == 0 and secs(w['t'] - b[1]) - h['sec'] >= SETTLE_S - 1 and secs(b[2] - w['t']) >= 0:
            out[h['block']].append(w)
            continue
        for k, (_s, a, z) in bl.items():  # well inside a block by its time: it has to count there
            if secs(w['t'] - a) >= (SETTLE_S + MAX_WINDOW_S if sane else SETTLE_S) and secs(z - w['t']) >= 0:
                w['bad'].append('a window that does not fit its block')
                out[k].append(w)
    return out


def problems_of(w):
    """What forbids reading a window, [] when nothing does."""
    try:
        return counts_of(w)
    except (TypeError, ValueError, KeyError, ZeroDivisionError):
        return ['a value that cannot be read']


def counts_of(w):
    """Every count of a window checked against the others."""
    if w['bad']:
        return w['bad']
    h, out = w['head'], []
    words = ('mode', 'fam', 'sig', 'cb', 'kind')
    for d in [h, *w['view'].values(), *w['shot'].values(), *w['sigs'], *w['words']]:
        if any(not (math.isfinite(x) and x >= 0) for k, v in d.items() if k not in words for x in floats(v)):
            return ['a number below zero or not finite']
    why = ints(h['why'])
    rec = h['time'] + h['keys'] + h['shots']
    if h['frames'] != h['idle'] + rec + h['dropped'] or sum(why) != h['dropped']:
        out.append('frames do not add up')
    if not (h['time'] and h['keys'] and h['shots']):
        return out + ['no frames of a kind']
    if h['missions']:
        out.append('a mission event')
    if h['prefetch']:
        out.append('[D3D] TerrainPrefetch or its timer was on')
    if h['dropped'] > MAX_DROPPED * (rec + h['dropped']):
        out.append(f'{h["dropped"]} recorded frames dropped')
    if not 0 <= h['wrap_us'] < 0.05:
        out.append('the price of the observer\'s own hooks')
    for mode in MODES:
        for fam in FAMS:
            for v in VIEWS:
                k, name = (mode, fam, v), f'{mode} {fam} view {v}'
                r, s = w['view'].get(k), w['shot'].get(k)
                if not r or not s:
                    out.append(f'{name}: row missing')
                    continue
                source = v < 3 if mode == 'any' else v % 2 == 0
                first = v == 0 if mode == 'any' else v % 2 == 0  # nothing to look in: every item is first seen
                o = w['view'].get((MODES[0], fam, v))
                if not r['items'] or not s['items'] or not r['calls']:
                    out.append(f'{name}: no items')
                if r['items'] != r['refused'] + r['repeat'] + r['fresh'] or (first and r['repeat']) or not o or o['items'] != r['items'] or \
                        s['items'] > r['items'] or s['items'] != w['shot'].get((MODES[0], fam, v), {}).get('items') or s['repeat'] > min(s['items'], r['repeat']) or \
                        not 0.5 <= s['items'] / max(1, h['shots']) / max(1e-9, r['items'] / rec) <= 2:
                    out.append(f'{name}: items do not add up')
                if r['mixed'] > r['calls'] or not o or (o['calls'], o['mixed']) != (r['calls'], r['mixed']) or r['mixed'] != w['view'].get((mode, FAMS[1 - FAMS.index(fam)], v), {}).get('mixed'):
                    out.append(f'{name}: calls do not add up')
                if r['taken'] != (r['fresh'] if source else 0):
                    out.append(f'{name}: items put in are not all charged')
                sig = [x for x in w['sigs'] if (x['mode'], x['fam'], x['view']) == k]
                if not s['pairs'] == s['repeat'] == s['strict'] + s['words'] + s['differ'] + s['none'] + s['unsup'] == sum(x['n'] for x in sig):
                    out.append(f'{name}: pairs, results and signatures do not add up')
                li, inn, skip = ints(s['lists']), ints(s['in']), ints(s['skip'])
                rq, hk, rn, ru = ints(s['run_reqs']), ints(s['run_hooks']), ints(r['run_n']), floats(r['run_us'])
                most = (s['strict'], s['strict'] + s['words'], s['strict'] + s['words'])
                if not len(li) == len(inn) == len(skip) == len(rq) == len(hk) == len(rn) == len(ru) == 3 or skip[0] or skip[1] or \
                        any(n > m or n < 30 * q or bool(n) != bool(q) or q > MAX_LISTS * r['calls'] for n, m, q in zip(inn, most, li)) or \
                        any(a > s['reqs'] or b > s['hooks'] or b < 2 * n for a, b, n in zip(rq, hk, inn)) or any(sk and not n for sk, n in zip(skip, inn)):
                    out.append(f'{name}: runs do not fit the results')
                rp = ints(s['run_pass'])
                if s['pass'] > s['reqs'] or s['clash'] > s['tie'] or s['tie'] > s['items'] or r['tie'] > r['items'] or len(rp) != 3 or any(a > b or a > s['pass'] for a, b in zip(rp, rq)):
                    out.append(f'{name}: requests or twins do not add up')
                if s['pairs'] and not s['reqs']:
                    out.append(f'{name}: no streaming request seen')
                if s['pairs'] and s['hooks'] < 2 * (s['pairs'] - s['none'] - s['unsup']):
                    out.append(f'{name}: commands not seen')
                if r['look_n'] > r['items'] or r['first_n'] > r['fresh'] + r['refused'] or r['rep_n'] > r['repeat'] or max(rn) > r['rep_n']:
                    out.append(f'{name}: more timed than there is')
                if r['look_n'] < MIN_TIMED * r['items'] * h['keys'] / rec or r['first_n'] + r['rep_n'] < MIN_TIMED * r['items'] * h['time'] / rec:
                    out.append(f'{name}: too few items timed')
    if out:
        return out
    for lev, L in LEVERS.items():
        keys = [(L['mode'], f, v) for f in L['fams'] for v in VIEWS]
        out += spoiled(lev, [w['shot'][k] for k in keys], [w['view'][k] for k in keys], [x for x in w['sigs'] if (x['mode'], x['fam'], x['view']) in keys])
    return out


def spoiled(lev, shots, views, sigs):
    """Too much of what was looked at cannot be judged."""
    out, pairs = [], sum(s['pairs'] for s in shots)
    none, unsup = sum(s['none'] for s in shots), sum(s['unsup'] for s in shots)
    clash = sum(s['clash'] for s in shots)
    many = sum(x['n'] for x in sigs if x['sig'] == 'many')
    if none + unsup + many > MAX_BAD * max(1, pairs):
        out.append(f'{lev}: {none} pairs not captured, {unsup} not supported, {many} with too many differences to list, of {pairs}')
    if clash > MAX_BAD * max(1, pairs):
        out.append(f'{lev}: {clash} of {pairs} pairs could be another item with other commands')
    return out


def prices(r, i, n, frames):
    """(the least, the most) the n items a frame in runs of reading i cost DCS, us a frame, and the part timed apart; `frames`: how many were timed."""
    run_n, own = ints(r['run_n'])[i], floats(r['run_us'])[i]
    if not n:
        return 0.0, 0.0, 1.0
    part = min(1.0, run_n / (n * frames))
    others = r['rep_n'] - run_n
    total = max(0.0, r['rep_us'] * r['rep_n'] - own * run_n)  # what the repeats outside these runs took, all frames
    open_ = n * (1 - part)
    return own * part * n, own * part * n + min(total / frames, open_ * max(own, DEAR * total / max(1, others))), part


def doubts(r, s, i, n, rec, shots, full):
    """us a frame that the items whose partner could be another can have cost at most by breaking runs; `full`: all lists of a call are in use."""
    t = max(r['tie'] / rec, s['tie'] / shots)  # runs are those of the captured frames: a doubt in one of them alone counts as often as they do
    if not t:
        return 0.0
    li = ints(s['lists'])[i]
    items = CUT + (n * shots / li if full and li else 0)
    return t * (items * DEAR * max(r['rep_us'], floats(r['run_us'])[i]) + 2 * (LIST_US + RESTORE_US))  # a wrong pair inside a run makes three of it


def one(w, lev):
    """A lever in one window: us per frame but for `net` (ms), {(end, reading): net} at the least and (`most`) the most the items can cost, and its counts."""
    h, L = w['head'], LEVERS[lev]
    rec, sh = h['time'] + h['keys'] + h['shots'], h['shots']
    gain, most, doubt, fixed = [0.0] * 3, [0.0] * 3, [0.0] * 3, 0.0
    c = dict.fromkeys(('items', 'pairs', 'strict', 'words', 'differ', 'none', 'unsup', 'clash', 'reqs', 'pass', 'hooks', 'many'), 0)
    runs = dict(lists=[0.0] * 3, inn=[0.0] * 3, skip=[0.0] * 3)
    thin = [False] * 3
    for v in L['later']:
        rs = [w['view'][(L['mode'], f, v)] for f in L['fams']]
        fixed += (sum(r['calls'] for r in rs) - (rs[0]['mixed'] if len(rs) > 1 else 0)) / rec * CALL_US
        used = [sum(ints(w['shot'][(L['mode'], f, v)]['lists'])[i] for f in L['fams']) / sh for i in range(3)]
        for f in L['fams']:
            r, s = w['view'][(L['mode'], f, v)], w['shot'][(L['mode'], f, v)]
            rq, ps, hk = ints(s['run_reqs']), ints(s['run_pass']), ints(s['run_hooks'])
            for i, (li, inn, skip) in enumerate(zip(ints(s['lists']), ints(s['in']), ints(s['skip']))):
                least, top, part = prices(r, i, inn / sh, h['time'])
                thin[i] |= part < MIN_PRICED
                off = inn * EXEC_US + h['wrap_us'] * hk[i] + skip * EXEC_US + li * (LIST_US + RESTORE_US)
                gain[i] += least - (off + REQ_US * ps[i] + REPEAT_US * (rq[i] - ps[i])) / sh
                most[i] += top - off / sh
                doubt[i] += doubts(r, s, i, inn / sh, rec, sh, used[i] >= MAX_LISTS - 1)
                for k, x in (('lists', li), ('inn', inn), ('skip', skip)):
                    runs[k][i] += x / sh
            for k in c:
                c[k] += s.get(k, 0)
            c['many'] += sum(x['n'] for x in w['sigs'] if (x['mode'], x['fam'], x['view'], x['sig']) == (L['mode'], f, v, 'many'))
    rows = [w['view'][(L['mode'], f, v)] for f in L['fams'] for v in VIEWS]
    taken = sum(r['taken'] for r in rows) / rec
    net, up = {}, {}
    for name, take, floor in ENDS:
        look = sum(r['items'] / rec * max(r['look_us'], floor) for r in rows)
        for i, rd in enumerate(READS):
            net[(name, rd)] = (gain[i] - fixed - look - taken * take) / 1000
            up[(name, rd)] = (most[i] - fixed - look - taken * take) / 1000
    looked = sum(r['look_n'] for r in rows)
    return dict(net=net, most=up, doubt={rd: doubt[i] / 1000 for i, rd in enumerate(READS)}, thin=thin, n=c, taken=taken, runs=runs, look=sum(r['look_us'] * r['look_n'] for r in rows) / max(1, looked),
                items=sum(r['items'] for r in rows), later=sum(w['view'][(L['mode'], f, v)]['items'] for f in L['fams'] for v in L['later']) / rec)


def mean(x):
    return sum(x) / len(x)


def se(x):
    if len(x) < 2:
        return float('inf')
    m = mean(x)
    return math.sqrt(sum((v - m) ** 2 for v in x) / (len(x) - 1) / len(x))


def upper(ws):
    """The bound of the closing side from [[(as counted, what doubts can add at most) per window] per block]. It holds whatever part c, 0 <= c <= d, of each
    addition is true: mean(a + c) <= mean(a + d), and SE(a + c) <= SE(a) + SE(c) <= SE(a) + sqrt(sum(d^2) / (n (n - 1)))."""
    def wide(x):
        return se([a for a, _d in x]) + (math.sqrt(sum(d * d for _a, d in x) / (len(x) - 1) / len(x)) if len(x) > 1 else 0.0)
    per = [(mean([a for a, _d in b]), mean([d for _a, d in b])) for b in ws]
    return mean([a + d for a, d in per]) + UPPER_SE * max(wide(per), wide([x for b in ws for x in b]))


def state_of(wsb, lev):
    """A lever in one state; wsb = [windows] per block."""
    got = [[one(w, lev) for w in ws] for ws in wsb]
    flat = [g for ws in got for g in ws]
    n = {k: sum(g['n'][k] for g in flat) for k in flat[0]['n']}
    s = dict(n=n, share={'strict': n['strict'] / max(1, n['items']), 'words': (n['strict'] + n['words']) / max(1, n['items']),
                        'most': (n['strict'] + n['words'] + n['clash']) / max(1, n['items'])}, ends={})
    for k in ('taken', 'look', 'later'):
        s[k] = mean([g[k] for g in flat])
    s['runs'] = {k: [mean([g['runs'][k][i] for g in flat]) for i in range(3)] for k in ('lists', 'inn', 'skip')}
    for key in flat[0]['net']:
        per = [mean([g['net'][key] for g in ws]) for ws in got]
        e = max(se(per), se([g['net'][key] for g in flat]))
        s['ends'][key] = dict(net=mean(per), se=e, low=mean(per) - e, up=upper([[(g['most'][key], g['doubt'][key[1]]) for g in ws] for ws in got]))
    s['thin'] = {rd: any(g['thin'][i] for g in flat) for i, rd in enumerate(READS)}
    s['problems'] = []
    if n['pairs'] < MIN_PAIRS:
        s['problems'].append(f'{n["pairs"]} pairs < {MIN_PAIRS}')
    if n['none'] + n['unsup'] + n['many'] > MAX_BAD * max(1, n['pairs']):
        s['problems'].append(f'{n["none"]} pairs not captured, {n["unsup"]} not supported, {n["many"]} with too many differences to list')
    if n['clash'] > MAX_BAD * max(1, n['pairs']):
        s['problems'].append(f'{n["clash"]} of {n["pairs"]} pairs could be another item with other commands')
    return s


def judge(lev, st):
    """(verdict, {end: verdict}, {end: verdict if the unknown words are the view's}) from both states."""
    line = LEVERS[lev]['line']

    def at(end, reading):
        if min(s['share']['most'] for s in st) < SHARE_MIN or all(min(s['ends'][(end, rd)]['up'] for s in st) < line for rd in READS):
            return 'NO-GO'
        return 'GO' if not any(s['thin'][reading] for s in st) and min(s['share'][reading] for s in st) >= SHARE_MIN and min(s['ends'][(end, reading)]['low'] for s in st) >= line + GO_SPARE else 'OPEN'

    def both(e):
        return 'NO-GO' if e['cheap'] == 'NO-GO' else 'GO' if e['dear'] == 'GO' else 'OPEN'

    ends = {n: at(n, 'strict') for n, _t, _l in ENDS}
    cond = {n: at(n, 'words') for n, _t, _l in ENDS}
    return both(ends), ends, both(cond)


def verdicts(lines, marks):
    """({lever: {verdict, why, ends, cond, st}}, windows read by block)"""
    ws = windows(lines)
    bl = blocks(marks)
    by = judged(ws, bl)
    bad = []
    if not any(ON_RX.search(l) for _t, l in lines):
        ref = [m.group(1) for _t, l in lines for m in [REFUSED.search(l)] if m]
        bad.append('the census is not in' + (f': {ref[-1]}' if ref else ''))
    for k, state in enumerate(PLAN, 1):
        if k not in bl or bl[k][0] != state:
            bad.append(f'block {k} {state} missing')
        elif len(by[k]) < MIN_WINDOWS:
            bad.append(f'block {k}: {len(by[k])} windows < {MIN_WINDOWS}')
    if set(bl) - set(range(1, len(PLAN) + 1)):
        bad.append('a block that was not planned')
    seen = []
    for k in sorted(by):
        for w in by[k]:
            seen += [f'block {k}: {x}' for x in problems_of(w)]
    if seen:
        bad.append('; '.join(list(dict.fromkeys(seen))[:6]) + (f' (and {len(seen) - 6} more)' if len(seen) > 6 else ''))
    out = {}
    for lev, L in LEVERS.items():
        o = out[lev] = dict(verdict='INVALID', why='; '.join(bad), ends={}, cond='', st={})
        if bad:
            continue
        o['st'] = {s: state_of([by[k] for k in sorted(by) if bl[k][0] == s], lev) for s in ('still', 'motion')}
        ss = list(o['st'].values())
        short = [f'{n}: {p}' for n, s in o['st'].items() for p in s['problems']]
        if short:
            o['why'] = '; '.join(short)
            continue
        o['verdict'], o['ends'], o['cond'] = judge(lev, ss)

        def low(end, rd, q='net'):
            return min(s['ends'][(end, rd)][q] for s in ss)
        o['why'] = (f'{L["what"]}: strict {100 * min(s["share"]["strict"] for s in ss):.0f} %, with unknown words {100 * min(s["share"]["words"] for s in ss):.0f} %; net '
                    + ', '.join(f'{n} end {low(n, "strict"):+.2f} strict / {low(n, "words"):+.2f} words / {low(n, "loose", "up"):+.2f} at most: {o["ends"][n]}' for n, _t, _l in ENDS)
                    + f'; line {L["line"]:.2f} ms; if the unknown words are the view\'s own: {o["cond"]}'
                    + ('; under 90 % of the strict items in runs were timed apart: no GO' if any(s['thin']['strict'] for s in ss) else '') + f'; {UNKNOWN}')
    return out, by


def tops(by, lev, what, key, n=8):
    """The most frequent signatures or words of a lever's mode, over every window read."""
    c = {}
    for ws in by.values():
        for w in ws:
            for x in w[what]:
                if x['mode'] == LEVERS[lev]['mode'] and ('fam' not in x or x['fam'] in LEVERS[lev]['fams']):
                    k = key(x)
                    c[k] = c.get(k, 0) + x['n']
    return sorted(c.items(), key=lambda q: (-q[1], q[0]))[:n]


def report(out, by, extra):
    L = ['# Terrain items across the views of one frame (thold)', '']
    for lev, o in out.items():
        L += [f'**thold_{lev}: {o["verdict"]}** ({o["why"]})', '']
    L += [f'Rule and definitions: readout_thold.py. {UNKNOWN[0].upper() + UNKNOWN[1:]}.', '']
    for lev, o in out.items():
        if not o['st']:
            continue
        L += [f'## {lev}: {LEVERS[lev]["what"]}', '', '| state | end | reading | share % | lists | items in runs | left out | net ms | lower | upper |', '|---|---|---|---|---|---|---|---|---|---|']
        for st, s in o['st'].items():
            for (end, rd), e in s['ends'].items():
                i = READS.index(rd)
                L.append(f'| {st} | {end} | {rd} | {100 * s["share"]["strict" if rd == "strict" else "words"]:.1f} | {s["runs"]["lists"][i]:.1f} | {s["runs"]["inn"][i]:.0f} | '
                         f'{s["runs"]["skip"][i]:.0f} | {e["net"]:+.3f} | {e["low"]:+.3f} | {e["up"]:+.3f} |')
        L += ['']
        for st, s in o['st'].items():
            n = s['n']
            L.append(f'{st}: {s["later"]:.0f} later items a frame, {s["taken"]:.0f} taken, lookup {s["look"]:.3f} us; {n["pairs"]} pairs: {n["strict"]} strict, {n["words"]} words, '
                     f'{n["differ"]} differ, {n["none"]} not captured, {n["unsup"]} not supported.')
        L += ['', 'Differences (n): ' + '; '.join(f'{k} ({n})' for k, n in tops(by, lev, 'sigs', lambda x: x['sig'])), '']
        L += ['Words (i input, v one value a view, o own): ' + '; '.join(f'{k} ({n})' for k, n in tops(by, lev, 'words', lambda x: f'{x["cb"]} word {x["word"]} {x["kind"]}')), '']
    ws = [w for x in by.values() for w in x if not w['bad']]
    if ws:
        h = [w['head'] for w in ws]
        tot = {k: sum(x[k] for x in h) for k in ('frames', 'time', 'keys', 'shots', 'dropped', 'other', 'spikes')}
        L += [f'{len(ws)} windows, {tot["frames"]} frames ({tot["time"]} timed, {tot["keys"]} looked up, {tot["shots"]} captured whole, {tot["dropped"]} dropped), '
              f'{tot["other"]} terrain calls of another view, {tot["spikes"]} interrupted times; the census itself {mean([x["self_us"] for x in h]):.0f} us a frame '
              f'(captured frames with DCS\'s own time in it).', '', '| mode | items | view | items a frame | refused | repeat % | price first us | price repeat us | strict in runs us |', '|---|---|---|---|---|---|---|---|---|']
        for k in [(m, f, v) for m in MODES for f in FAMS for v in VIEWS]:
            r = [w['view'][k] for w in ws if k in w['view']]
            if not r:
                continue
            n = sum(x['items'] for x in r)
            rec = tot['time'] + tot['keys'] + tot['shots']

            def us(a, b):
                ns, ps = [ints(x[a])[0] for x in r], [floats(x[b])[0] for x in r]  # in runs: the strict ones
                return f'{sum(n * p for n, p in zip(ns, ps)) / sum(ns):.3f}' if sum(ns) else '-'
            L.append(f'| {k[0]} | {k[1]} | {k[2]} | {n / max(1, rec):.0f} | {sum(x["refused"] for x in r) / max(1, rec):.1f} | {100 * sum(x["repeat"] for x in r) / max(1, n):.1f} | '
                     f'{us("first_n", "first_us")} | {us("rep_n", "rep_us")} | {us("run_n", "run_us")} |')
        L.append('')
    return '\n'.join(L + [f'- {x}' for x in extra]) + '\n'


def engine(d):
    """The round's reader library (readout_block1.py), from the folder given, ours or the main checkout's."""
    cands = [d, HERE]
    d = HERE
    for _ in range(8):
        d = os.path.dirname(d)
        cands.append(os.path.join(d, ENGINE_REL))
    for c in cands:
        if c and os.path.isfile(os.path.join(c, 'readout_block1.py')):
            if c not in sys.path:
                sys.path.insert(0, c)
            import readout_block1 as rb
            return rb
    raise SystemExit("readout_block1.py not found: pass --engine-dir <the round's live folder>")


def arm_of(run):
    rig = os.path.join(run, 'rig')
    f = sorted(d for d in (os.listdir(rig) if os.path.isdir(rig) else []) if re.match(rf'^{ITEM}_{ARM}_\d{{4}}-\d{{4}}', d))
    return os.path.join(rig, f[-1]) if f else None


def early_problems(ls):
    """What makes the flight pointless, from the snapshot's log lines."""
    ws = windows(ls)
    if not any(ON_RX.search(l) for _t, l in ls):
        ref = [m.group(1) for _t, l in ls for m in [REFUSED.search(l)] if m]
        return ['the census is not in' + (f': {ref[-1]}' if ref else '')], ws
    good = [w for w in ws if not w['bad']]
    if not any(w['head']['shots'] for w in good):
        why = [w['head']['why'] for w in good if w['head']['dropped']]
        return ['no frame is captured whole' + (f' (dropped: views missing/view order/table full/mission event/leaving = {why[-1]})' if why else '')], ws
    pairs = [s for w in good for s in w['shot'].values() if s['pairs']]
    if not pairs:
        return ['no item is seen in two views'], ws
    if all(s['none'] + s['unsup'] == s['pairs'] for s in pairs):
        return ['no item can be captured'], ws
    return [], ws


def early(argv):
    pre = argparse.ArgumentParser(add_help=False)
    pre.add_argument('--engine-dir', default='')
    p0, rest = pre.parse_known_args(argv)
    rb = engine(p0.engine_dir)
    import early as er

    def check(x):
        a = er.args(x)
        probs, info = er.common(a.arm, a.min_fps)
        more, ws = early_problems(rb.timed(a.arm, rb.lines(rb.qvlog(a.arm))))
        return er.finish(probs + more, info + [f'{len(ws)} census windows'])

    return er.guarded(check, rest)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        return early(argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--arm-dir', default='')
    ap.add_argument('--engine-dir', default='')
    ap.add_argument('--heavy-mission', default='')
    a = ap.parse_args(argv)
    rb = engine(a.engine_dir)
    arm = a.arm_dir or arm_of(a.run)
    extra, by = [], {}
    if not arm:
        out = {lev: dict(verdict='NO DATA', why='no arm folder', ends={}, cond='', st={}) for lev in LEVERS}
    else:
        tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
        out, by = verdicts(tl, rb.marks(arm))
        err = str((rb.run_json(arm) or {}).get('error') or '')
        if err:
            extra.append(f'rig: {err}')
        extra += [l[l.index('cb share'):].strip()[:400] for _t, l in tl if 'cb share' in l][-12:]  # Q62's rider, its rule is in notes/cb-share.md
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write(report(out, by, extra))

    def fin(x):
        return round(x, 4) if math.isfinite(x) else None
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=ITEM, verdict=out['views']['verdict'], why=out['views']['why'], not_observed=UNKNOWN,
                       levers={lev: dict(verdict=o['verdict'], why=o['why'], ends=o['ends'], if_words_are_the_views=o['cond'],
                                         states={n: dict(share={k: fin(x) for k, x in s['share'].items()}, pairs=s['n'], taken=fin(s['taken']),
                                                         net={f'{e}/{r}': {k: fin(x) for k, x in q.items()} for (e, r), q in s['ends'].items()})
                                                 for n, s in o['st'].items()}) for lev, o in out.items()},
                       written=dt.datetime.now().isoformat(timespec='seconds')), fh, indent=1)
    for lev, o in out.items():
        print(f'VERDICT {ITEM}_{lev}: {o["verdict"]} ({o["why"]})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
