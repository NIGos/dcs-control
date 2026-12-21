"""Tests of readout_thold.py on synthetic log lines in terrain_hold.h's own format (its native test prints the same lines).
Standard library only, no flight folder needed. py -3 -I test_readout_thold.py"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_thold as th  # noqa: E402

ok = bad = 0


def check(c, what, extra=''):
    global ok, bad
    ok, bad = ok + bool(c), bad + (not c)
    print(('PASS ' if c else 'FAIL ') + what + ('' if c else '\n' + str(extra)[:1500]))


TIME, KEYS, SHOTS = 40, 40, 5  # of 320 frames a window
REC = TIME + KEYS + SHOTS
# items a frame and view and the price of a repeat as flown on 2026-12-08; every later item a repeat with the same commands
BASE = dict(items=dict(patch=(749, 778, 411, 438), inst=(802, 804, 720, 731)), us=(1.18, 0.83, 0.72, 0.70), rep=1.0, strict=1.0, words=0.0, none=0.0,
            unsup=0.0, look=0.03, wrap=0.002, lists=(2, 2, 2), inrun=None, skip=0, reqs=1, missions=0, prefetch=0, dropped=0, twice=60, tie=0, once=0, clash=0.0, passed=1.0, runus=(0, 0, 0), priced=1.0, mixed=True)


def window(block, **kw):
    d = dict(BASE, **kw)
    out = [f'terrain hold: block={block} sec=5.0 last=0 frames={320 + d["dropped"]} idle={320 - REC} time={TIME} keys={KEYS} shots={SHOTS} dropped={d["dropped"]} '
           f'why=0/{d["dropped"]}/0/0/0 other=0 missions={d["missions"]} spikes=3 prefetch={d["prefetch"]} wrap_us={d["wrap"]:.5f} self_us=90.0']
    for mode in th.MODES:
        for fam in th.FAMS:
            for v in th.VIEWS:
                it = d['items'][fam][v]
                first = v == 0 if mode == 'any' else v % 2 == 0
                source = v < 3 if mode == 'any' else v % 2 == 0
                rep = 0 if first else int(it * d['rep'])
                fresh = it - rep
                us = d['us'][v]
                out.append(f'terrain hold view: block={block} mode={mode} fam={fam} view={v} calls={REC} mixed={REC if d["mixed"] else 0} items={it * REC} refused=0 twice={d["twice"] * REC} tie={0 if first else d["tie"] * REC + d["once"]} repeat={rep * REC} '
                           f'fresh={fresh * REC} taken={fresh * REC if source else 0} look_n={it * KEYS} look_us={d["look"]:.4f} first_n={fresh * TIME} first_us=1.1800 '
                           f'rep_n={rep * TIME} rep_us={us:.4f} run_n=@@')
                strict, words = int(rep * d['strict']), int(rep * d['words'])
                none, unsup = int(rep * d['none']), int(rep * d['unsup'])
                differ = rep - strict - words - none - unsup
                most = (strict, strict + words, strict + words)
                li = [n if m >= 30 * n and rep else 0 for n, m in zip(d['lists'], most)]
                inn = [0 if not n else m if d['inrun'] is None else int(m * d['inrun']) for n, m in zip(li, most)]
                li = [n if i >= 30 * n else 0 for n, i in zip(li, inn)]
                inn = [i if n else 0 for n, i in zip(li, inn)]

                def s3(x, by=SHOTS):
                    return '/'.join(str(q * by) for q in x)
                rus = [us + x if n else 0 for n, x in zip(inn, d['runus'])]
                out[-1] = out[-1].replace('@@', s3([int(i * d['priced']) for i in inn], TIME) + ' run_us=' + '/'.join(f'{x:.4f}' for x in rus))
                out.append(f'terrain hold shot: block={block} mode={mode} fam={fam} view={v} items={it * SHOTS} repeat={rep * SHOTS} pairs={rep * SHOTS} strict={strict * SHOTS} '
                           f'words={words * SHOTS} differ={differ * SHOTS} none={none * SHOTS} unsup={unsup * SHOTS} tie={0 if first else max(d["tie"], int(rep * d["clash"])) * SHOTS + d["once"]} clash={int(rep * d["clash"]) * SHOTS} reqs={rep * SHOTS * d["reqs"]} pass={int(rep * SHOTS * d["reqs"] * d["passed"])} hooks={2 * rep * SHOTS} '
                           f'lists={s3(li)} in={s3(inn)} skip={s3((0, 0, d["skip"] if li[2] else 0))} '
                           f'run_reqs={s3([i * d["reqs"] for i in inn])} run_pass={"/".join(str(int(i * SHOTS * d["reqs"] * d["passed"])) for i in inn)} run_hooks={s3([2 * i for i in inn])}')
                for n, sig in ((strict, 'same'), (words, 'view.PS.b1/64'), (differ, 'srv.PS.t87'), (none, 'incomplete'), (unsup, 'unsupported')):
                    if n:
                        out.append(f'terrain hold sig: block={block} mode={mode} fam={fam} view={v} n={n * SHOTS} sig={sig}')
    out.append(f'terrain hold word: block={block} mode=pair view=1 cb=PS.b1/64 word=3 kind=v n=7 of=1')
    return out + [f'terrain hold end: block={block} lines={len(out) + 1}']


def flight(on=True, skip=(), edit=None, win=None, motion=None, wins=8, **kw):
    """(lines, marks): 8 blocks of 40 s, a window every 5 s, its lines written at its end. `win` edits one window's lines (block 3, the fourth)."""
    ls = [(0.0, 'terrain hold: on, measure only, same frame, six slots (one frame in 64 captured whole, ...)' if on else
           'terrain hold: not installed: a vtable slot is hooked by another part (retried every 10 s)')]
    marks = [(0.0, 'settle')]
    for i, state in enumerate(th.PLAN):
        k, t0 = i + 1, 20.0 + 40 * i
        if k in skip:
            continue
        marks.append((t0, f'block {k} {state}'))
        for j in range(wins if on else 0):
            w = window(k, **(dict(kw, **(motion or {})) if state == 'motion' else kw))
            if win and (k, j) == (3, 3):
                w = win(w)
            if edit:
                w = edit(w)
            ls += [(t0 + 5 * (j + 1), l) for l in w]
    marks.append((340.0, 'end'))
    return ls, marks


def run(**kw):
    out, by = th.verdicts(*flight(**kw))
    return out['patches'], out['views'], by


def recount(w):
    """The window's number of lines put right: what is missing must be found by the rows, not by the count."""
    return [l if ' end:' not in l else l[:l.index('lines=')] + f'lines={len(w)}' for l in w]


p, v, by = run()
check(v['verdict'] == 'GO' and v['ends'] == dict(cheap='GO', dear='GO'), 'views: everything repeats with the same commands: GO', v['why'])
check(all(len(x) == 7 for x in by.values()), 'the window that began at the mark is not read', {k: len(x) for k, x in by.items()})
w = th.windows([(0, l) for l in window(1)])[0]
check(th.problems_of(w) == [], 'a whole window has no problem', th.problems_of(w))
g = th.one(w, 'views')
want = -3 * 2 - 1551 * 0.238 - (1551 + 1582 + 1131 + 1169) * 0.07
for n, us in ((1582, 0.83), (1131, 0.72), (1169, 0.70)):
    want += n * (us - 2 * 0.002 - 0.134 - 0.064) - 4 * 14.7
check(abs(g['net'][('dear', 'strict')] - want / 1000) < 1e-9, f'views: the net equals the sum done by hand ({want / 1000:.4f} ms)', g['net'])
w4 = th.windows([(0, l) for l in window(1, mixed=False)])[0]
check(abs(g['net'][('dear', 'strict')] - th.one(w4, 'views')['net'][('dear', 'strict')] - 3 * 2 / 1000) < 1e-9, 'patches and instancers in calls of their own: each call is charged')
g = th.one(w, 'patches')
want = -2 * 2 - (749 + 411) * 0.147 - (749 + 778 + 411 + 438) * 0.03 - 4 * 14.7 + 778 * (0.83 - 0.202) + 438 * (0.70 - 0.202)
check(abs(g['net'][('cheap', 'strict')] - want / 1000) < 1e-9, f'patches: the net equals the sum done by hand ({want / 1000:.4f} ms)', g['net'])
w2 = th.windows([(0, l) for l in window(1, skip=40)])[0]
diff = th.one(w, 'views')['net'][('cheap', 'loose')] - th.one(w2, 'views')['net'][('cheap', 'loose')]
check(abs(diff - 6 * 40 * 0.134 / 1000) < 1e-9, 'items left out of a run are paid for')
# the taking of an item nobody uses costs the same: only `taken` is charged
w3 = th.windows([(0, l) for l in window(1, rep=0.5)])[0]
g3 = th.one(w3, 'views')
check(g3['taken'] == sum(sum(it[v] - (int(it[v] * 0.5) if v else 0) for v in (0, 1, 2)) for it in BASE['items'].values()), 'every item put in for a later view is charged', g3['taken'])

for what, kw, exp in (
        ('nothing strict, all of it unknown words: not a GO', dict(strict=0.0, words=1.0), 'OPEN'),
        ('half strict, half unknown', dict(strict=0.5, words=0.5), 'OPEN'),
        ('half of it differs', dict(strict=0.5), 'NO-GO'),
        ('everything differs', dict(strict=0.0), 'NO-GO'),
        ('equal items, no run', dict(lists=(0, 0, 0)), 'NO-GO'),
        ('runs only if recorded draws can be emptied', dict(lists=(0, 0, 2)), 'OPEN'),
        ('short runs', dict(inrun=0.3), 'NO-GO'),
        ('a dear lookup', dict(look=0.35), 'NO-GO'),
        ('items DCS draws cheaply', dict(us=(0.4, 0.35, 0.35, 0.35)), 'NO-GO'),
        ('a third of the items new in each view', dict(rep=0.66), 'OPEN'),
        ('two fifths of the items new in each view', dict(rep=0.61), 'NO-GO'),
        ('repeats lost under head motion only', dict(motion=dict(strict=0.4)), 'NO-GO'),
        ('strict items in runs that were not timed apart: no GO', dict(priced=0.1), 'OPEN'),
        ('a third timed apart and dear, the rest cheap: no GO', dict(us=(0.6, 0.6, 0.6, 0.6), runus=(0.35, 0.35, 0.35), priced=0.3), 'OPEN'),
        ('four fifths timed apart: no GO yet', dict(priced=0.8), 'OPEN'),
        ('all but one in a hundred timed apart', dict(priced=0.99), 'GO'),
        ('repeats are dear, the strict ones among them cheap', dict(runus=(-0.35, 0, 0)), 'OPEN'),
        ('pairs not captured', dict(strict=0.95, none=0.05), 'INVALID'),
        ('pairs not supported', dict(strict=0.95, unsup=0.05), 'INVALID'),
        ('pairs not supported, the rest different', dict(strict=0.0, unsup=0.05), 'INVALID'),
        ('a mission event', dict(missions=1), 'INVALID'),
        ('the terrain prefetch on', dict(prefetch=1), 'INVALID'),
        ('too many frames dropped', dict(dropped=20), 'INVALID'),
        ('items with the numbers of another, told apart', dict(twice=200), 'GO'),
        ('items that could be another', dict(clash=0.03), 'INVALID'),
        ('short runs, and a few items that could be another', dict(inrun=0.3, clash=0.015), 'OPEN'),
        ('short runs, and a few such items with the same commands', dict(inrun=0.3, tie=5), 'OPEN'),
        ('a dear lookup, and one such item a view', dict(look=0.7, tie=1), 'NO-GO'),
        ('just under 60 % equal', dict(strict=0.593), 'NO-GO'),
        ('just under 60 % equal, and as many could be another', dict(strict=0.593, clash=0.015), 'OPEN'),
        ('a GO, and one such item a view', dict(tie=1), 'GO'),
        ('seven and a half requests an item, one in ten reaches DCS', dict(reqs=8, passed=0.1), 'GO'),
        ('eight requests an item, all reach DCS: no GO, and not closed by them either', dict(reqs=8), 'OPEN'),
        ('no request seen', dict(reqs=0), 'INVALID'),
        ('own hooks not priced', dict(wrap=0.5), 'INVALID'),
        ('a block missing', dict(skip=(5,)), 'INVALID'),
        ('too few windows', dict(wins=4), 'INVALID'),
        ('not installed', dict(on=False), 'INVALID')):
    _p, v, _b = run(**kw)
    check(v['verdict'] == exp, f'views, {what}: {exp}', v['why'])
_p, v, _b = run(strict=0.0, words=1.0)
check(v['cond'] == 'GO' and v['verdict'] == 'OPEN' and 'if the unknown words are the view' in v['why'], 'unknown words: the conditional verdict is printed beside the verdict', v)
check(th.verdicts([], [])[0]['views']['verdict'] == 'INVALID', 'an empty log: INVALID')


def cost(**kw):
    """us a frame that one item a view that could be another adds to the closing side of the patches (loose), and to the net"""
    a, b = (th.one(th.windows([(0.0, l) for l in window(1, **dict(dict(inrun=0.5, tie=t), **kw))])[0], 'patches') for t in (0, 1))
    return 1000 * (b['doubt']['loose'] - a['doubt']['loose']), 1000 * sum(abs(b[k][('cheap', 'loose')] - a[k][('cheap', 'loose')]) for k in ('most', 'net'))


check(abs(cost()[0] - 59 * 3 * (0.83 + 0.70) - 4 * 14.7) < 0.5 and cost()[1] == 0, 'an item that could be another: 59 items at three times the price and two lists, only on the closing side', cost())


def at_low(low):
    end = dict(net=low, se=0.0, low=low, up=low)
    s = dict(share=dict(strict=1.0, words=1.0, most=1.0), thin=dict.fromkeys(th.READS, False), ends={(n, rd): end for n, _t, _l in th.ENDS for rd in th.READS})
    return th.judge('views', [s, s])[0]


check([at_low(x) for x in (0.79, 0.801, 0.819, 0.821)] == ['NO-GO', 'OPEN', 'OPEN', 'GO'], 'GO needs 0.02 ms more than the line, NO-GO ends at the line', [at_low(x) for x in (0.79, 0.801, 0.819, 0.821)])
# Codex, review of 64998a5a: one block lower by a run that a doubt broke; filling it up evens the blocks, and the bound came out under the true one
BLK, ADD = (0.625, 0.770, 0.770, 0.770), (0.14514, 0.0, 0.0, 0.0)
for part in (0.0, 0.17, 0.5, 1.0):
    true = [[(a + part * d, 0.0)] * 7 for a, d in zip(BLK, ADD)]
    check(th.upper([[(a, d)] * 7 for a, d in zip(BLK, ADD)]) >= th.upper(true) - 1e-12, f'an allowance never lowers the upper bound, {part} of it true', th.upper(true))
check(abs(th.upper([[(a, d)] * 7 for a, d in zip(BLK, ADD)]) - (0.770035 + 2.35 * (0.03625 + 0.14514 / 12 ** 0.5))) < 1e-9, 'the upper bound by hand: all of the allowance, and both error bars')
check(abs(th.upper([[(a, 0.0)] * 7 for a in BLK]) - (th.mean(BLK) + th.UPPER_SE * th.se(BLK))) < 1e-12, 'without doubts the upper bound is the one as before')
ONCE = 1000 * th.one(th.windows([(0.0, l) for l in window(1, inrun=0.5, once=1)])[0], 'patches')['doubt']['loose']
check(abs(ONCE - cost()[0] / 5) < 0.5, 'a doubt in one captured frame of five alone: a fifth of one in all, not one of 85 recorded frames', ONCE)
check(cost(inrun=1.0)[0] == cost()[0], 'also when hardly a repeat is outside the runs: the lists a doubt made remain', cost(inrun=1.0))
check(cost(lists=(7, 7, 7))[0] == cost()[0] < cost(lists=(12, 12, 12))[0], 'with all lists in use it can also have displaced a run', cost(lists=(12, 12, 12)))

# the reader fails closed: each of these gave a GO, or kept one, before 2026-12-15 (SO5-THOLD-CODEX63.md, finding 9)


def without(pred):
    return lambda w: recount([l for l in w if not pred(l)])


def sub(a, b, pred=lambda l: True):
    return lambda w: [l.replace(a, b) if pred(l) else l for l in w]


mixed = dict(strict=0.5)  # NO-GO by its mismatches
for what, kw, word in (
        ('the mismatch signatures removed', dict(mixed, edit=without(lambda l: 'sig=srv' in l)), 'signatures'),
        ('the mismatches and their count removed', dict(mixed, edit=lambda w: without(lambda l: 'sig=srv' in l)([th.re.sub(r'differ=\d+', 'differ=0', l) for l in w])), 'signatures'),
        ('view zero removed', dict(edit=without(lambda l: 'view=0' in l and ' word:' not in l)), 'row missing'),
        ('view zero removed in one window', dict(win=without(lambda l: 'view=0' in l and ' word:' not in l)), 'row missing'),
        ('view zero without items', dict(edit=lambda w: [th.re.sub(r' (items|fresh|taken|look_n|first_n)=\d+', r' \1=0', l) if 'view=0' in l else l for l in w]), 'no items'),
        ('takings of view zero not counted', dict(edit=lambda w: [th.re.sub(r' taken=\d+', ' taken=0', l) if 'view=0' in l else l for l in w]), 'not all charged'),
        ('a mode removed', dict(edit=without(lambda l: 'mode=pair' in l)), 'row missing'),
        ('the shot rows of one view removed', dict(win=without(lambda l: ' shot:' in l and 'view=3' in l)), 'row missing'),
        ('a whole line lost', dict(win=lambda w: w[:9] + w[10:]), 'lines missing'),
        ('the end line lost', dict(win=lambda w: w[:-1]), 'lines missing'),
        ('a line cut short', dict(win=lambda w: w[:3] + [w[3][:90]] + w[4:]), 'cut'),
        ('the first line cut short', dict(win=lambda w: [w[0][:40]] + w[1:]), 'cut'),
        ('a number that is none', dict(win=sub(' pairs=', ' pairs=x')), 'cannot be read'),
        ('a length that is no number', dict(win=lambda w: [l.replace('missions=0', 'missions=1').replace(' sec=5.0', ' sec=nan') for l in w]), 'does not fit'),
        ('a length below zero', dict(win=sub(' sec=5.0', ' sec=-5')), 'does not fit'),
        ('the number of another block', dict(win=sub('block=3 ', 'block=9 ')), 'does not fit'),
        ('marked as the last in the middle of its block', dict(win=sub('last=0', 'last=1')), 'does not fit'),
        ('calls of one kind changed', dict(win=lambda w: [l.replace(' mixed=85', ' mixed=80') if 'fam=inst' in l else l for l in w]), 'calls do not add up'),
        ('the prefetch field missing', dict(win=sub(' prefetch=0', '')), 'cut'),
        ('items in runs without lists', dict(edit=lambda w: [th.re.sub(r' lists=\S+', ' lists=0/0/0', l) for l in w]), 'runs do not fit'),
        ('more pairs than items', dict(strict=0.5, edit=lambda w: [th.re.sub(r' items=\d+ repeat=(\d+) pairs=\d+ strict=(\d+)', r' items=\2 repeat=\1 pairs=\1 strict=\2', l) if ' shot:' in l and 'strict=0' not in l else l for l in w]), 'items do not add up'),
        ('a price below zero', dict(win=sub(' look_us=0.03', ' look_us=-0.03')), 'below zero'),
        ('a price that is no number', dict(win=sub(' look_us=0.0300', ' look_us=nan')), 'below zero'),
        ('more timed than there is', dict(win=lambda w: [th.re.sub(r' rep_n=(\d+)', r' rep_n=\g<1>9', l) for l in w]), 'more timed'),
        ('one window with pairs that are not supported', dict(win=lambda w: window(3, strict=0.95, unsup=0.05)), 'not supported'),
        ('one window with items that could be another', dict(win=lambda w: window(3, clash=0.03)), 'could be another'),
        ('more clashes than doubts', dict(win=sub(' clash=0 ', ' clash=9 ')), 'requests or twins'),
        ('more requests past the dedupe than requests', dict(win=sub(' pass=', ' pass=9')), 'requests or twins'),
        ('the field of the requests that reach DCS missing', dict(win=sub(' pass=', ' ps=')), 'cut'),
        ('a row twice', dict(win=lambda w: recount(w[:3] + [w[2]] + w[3:])), 'twice'),
        ('the request field missing', dict(win=sub(' reqs=', ' rq=')), 'cut'),
        ('no request in one family and view', dict(edit=lambda w: [th.re.sub(r' reqs=\d+', ' reqs=0', l) if 'fam=inst view=2' in l else l for l in w]), 'request'),
        ('more items in runs than equal items', dict(strict=0.7, win=lambda w: [th.re.sub(r' in=\d+', ' in=9999', l) for l in w]), 'runs do not fit'),
        ('lists shorter than 30 items', dict(win=lambda w: [th.re.sub(r' lists=\d+', ' lists=450', l) for l in w]), 'runs do not fit'),
        ('no captured frame in a window', dict(win=lambda w: [th.re.sub(r' shots=\d+ ', ' shots=0 ', l).replace('idle=235', 'idle=240') for l in w]), 'no frames of a kind'),
        ('frames that do not add up', dict(win=sub(' frames=320 ', ' frames=321 ')), 'frames do not add up'),
        ('items that were not timed', dict(win=lambda w: [th.re.sub(r' rep_n=\d+', ' rep_n=9', th.re.sub(r' run_n=\S+', ' run_n=0/0/0', l)) for l in w]), 'too few items timed'),
        ('items that were not looked up', dict(win=lambda w: [th.re.sub(r' look_n=\d+', ' look_n=0', l) for l in w]), 'too few items timed')):
    p, v, _b = run(**kw)
    check(v['verdict'] == p['verdict'] == 'INVALID' and word in v['why'], f'fails closed, {what}: INVALID', (v['verdict'], v['why']))

# windows with this block's number from another time are not read; the one a block change closed is not either
ls, mk = flight()
stale = [(t - 1000.0, l.replace('missions=0', 'missions=9')) for t, l in ls[1:]]
out, by = th.verdicts(ls[:1] + stale + ls[1:], mk)
check(out['views']['verdict'] == 'GO' and sum(map(len, by.values())) == 56, 'windows outside their block are not read', out['views']['why'])
ls, mk = flight()
late = [(60.5, l.replace('last=0', 'last=1').replace('missions=0', 'missions=9')) for l in window(1)]
out, by = th.verdicts([x for x in ls if x[0] <= 60] + late + [x for x in ls if x[0] > 60], mk)
check(out['views']['verdict'] == 'GO' and sum(map(len, by.values())) == 56, 'the window closed by a block change is not read', out['views']['why'])
# under `loose` another kind's longer runs can push the patches out of the twelve lists: the strict reading still counts
p, _v, _b = run(us=(1.2, 1.4, 1.1, 1.1), edit=lambda w: [th.re.sub(r'( lists=\d+/\d+)/\d+( in=\d+/\d+)/\d+(.* run_reqs=\d+/\d+)/\d+( run_hooks=\d+/\d+)/\d+', r'\1/0\2/0\3/0\4/0', l) for l in w])
check(p['verdict'] == 'GO', 'no loose runs, good strict ones: not closed', p['why'])

# patches: the two ends, the bounds
for what, kw, exp in (
        ('as flown, everything repeats', {}, 'OPEN'),
        ('dearer items', dict(us=(1.2, 1.4, 1.1, 1.1)), 'GO'),
        ('dearer items, half repeat', dict(us=(1.2, 1.4, 1.1, 1.1), rep=0.5), 'NO-GO'),
        ('as flown, 75 % repeat', dict(rep=0.75), 'NO-GO')):
    p, _v, _b = run(**kw)
    check(p['verdict'] == exp, f'patches, {what}: {exp}', p['why'])
p, _v, _b = run()
e = {k: min(s['ends'][(k, 'strict')]['net'] for s in p['st'].values()) for k in ('cheap', 'dear')}
check(e['cheap'] - e['dear'] > 0.1 and 'cheap end' in p['why'] and 'dear end' in p['why'] and 'not observed' in p['why'], 'both ends are printed, and what was not observed', p['why'])
# the price of items not timed apart is bounded, not guessed: groups (items, price, in strict runs, timed apart) of one frame
for what, groups in (('150 dear ones timed, 350 cheap ones not', ((150, 0.95, 1, 1), (350, 0.45, 1, 0))),
                     ('360 dear timed, 40 cheap not, 100 dear differ', ((360, 1.10, 1, 1), (40, 0.35, 1, 0), (100, 1.40, 0, 0))),
                     ('60 cheap timed, 240 dear not, 200 differ', ((60, 0.50, 1, 1), (240, 1.65, 1, 0), (200, 0.72, 0, 0))),
                     ('none timed', ((300, 0.80, 1, 0), (200, 0.90, 0, 0))),
                     ('all timed', ((300, 0.80, 1, 1), (200, 0.90, 0, 0)))):
    n, timed = sum(g[0] for g in groups), sum(g[0] for g in groups if g[3])
    row = dict(rep_n=40 * n, rep_us=sum(g[0] * g[1] for g in groups) / n, run_n=f'{40 * timed}/0/0',
               run_us=f'{sum(g[0] * g[1] for g in groups if g[3]) / max(1, timed)}/0/0')
    true = sum(g[0] * g[1] for g in groups if g[2])
    lo, hi, _part = th.prices(row, 0, sum(g[0] for g in groups if g[2]), 40)
    check(lo - 1e-9 <= true <= hi + 1e-9 and (what != 'all timed' or abs(hi - lo) < 1e-9), f'the price lies between the two bounds: {what}', (lo, true, hi))
# the lists timed are others than the lists captured, shorter and dearer (sixth review): enough money in them, but under 90 % of the items
p, _v, _b = run(us=(2.2,) * 4, priced=0.75)
check(p['verdict'] == 'OPEN' and min(s['ends'][('dear', 'strict')]['low'] for s in p['st'].values()) > 0.30 and 'under 90 %' in p['why'], 'three quarters timed apart, over the line all the same: no GO', p['why'])
p, _v, _b = run(us=(0.6,) * 4, runus=(0.35,) * 3, priced=0.3, items=dict(patch=(500,) * 4, inst=(500,) * 4), lists=(1, 1, 1))
check(p['verdict'] != 'GO', 'a sample of the dear items alone gives no GO', p['why'])


def patches_spoiled(w):
    """3 % of the patch pairs not supported, the instancers clean: 1.5 % of all."""
    o = []
    for l in w:
        m = th.re.search(r'shot: .*fam=patch view=\d .* pairs=(\d+) strict=(\d+)', l)
        if m and int(m.group(1)):
            k = int(m.group(1)) * 3 // 100
            l = th.re.sub(r' strict=\d+', f' strict={int(m.group(2)) - k}', l).replace(' unsup=0', f' unsup={k}')
            l = th.re.sub(r' (in|run_reqs|run_pass|run_hooks|lists)=\S+', r' \1=0/0/0', l)
            o += [l, th.re.sub(r'terrain hold shot: (block=\d+ mode=\w+ fam=\w+ view=\d).*', rf'terrain hold sig: \1 n={k} sig=unsupported', l)]
            same = int(m.group(1)) - k
        elif ' sig:' in l and 'fam=patch' in l and 'sig=same' in l:
            o.append(th.re.sub(r' n=\d+', f' n={same}', l))
        else:
            o.append(l)
    return recount(o)


p, _v, _b = run(win=patches_spoiled)
check(p['verdict'] == 'INVALID' and 'patches: ' in p['why'] and 'not supported' in p['why'], 'one window with 3 % of the patches not supported and clean instancers: INVALID', p['why'])
# windows that scatter: the mean passes, its lower bound does not; and a mean under the line is not closed by a wide spread
kw = dict(us=(1.2, 0.95, 0.85, 0.85))
p0 = run(**kw)[0]
ls, mk = flight(**kw)
rough = [(t, th.re.sub(r'run_us=\S*0\.9500\S*', 'run_us=' + '/'.join([f'{1.55 if int(t) % 80 < 40 else 0.35}00'] * 3), l)) for t, l in ls]
p1 = th.verdicts(rough, mk)[0]['patches']
check(p0['verdict'] == 'GO' and p1['verdict'] == 'OPEN', 'patches: a wide spread leaves the question open', (p0['why'], p1['why']))

check(th.early_problems(flight()[0])[0] == [], 'early: a healthy start goes on', th.early_problems(flight()[0])[0])
check('not in' in th.early_problems(flight(on=False)[0])[0][0], 'early: the census refused: abort')
check('captured whole' in th.early_problems(flight()[0][:1])[0][0], 'early: no window: abort')
check('two views' in th.early_problems(flight(rep=0.0)[0])[0][0], 'early: no item in two views: abort')
check('can be captured' in th.early_problems(flight(strict=0.0, unsup=1.0)[0])[0][0], 'early: nothing supported: abort')
out, by = th.verdicts(*flight(strict=0.5, words=0.2))
md = th.report(out, by, ['x'])
check('**thold_patches: ' in md and '**thold_views: ' in md and 'srv.PS.t87 (' in md and 'PS.b1/64 word 3 v (' in md and 'not observed' in md.lower() and '| motion | dear | loose |' in md,
      'the report names levers, states, readings, differences, words and what was not observed', md)
out, by = th.verdicts(*flight(skip=(5,)))
check('INVALID' in th.report(out, by, []), 'a report of an invalid flight is written too')

print(f'\n{ok} passed, {bad} failed')
sys.exit(1 if bad else 0)
