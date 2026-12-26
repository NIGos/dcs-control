r"""readout_close082.py (2026-12-26, written before any flight of it): the one closing flight of 0.8.2 (fly-r12-close082.ps1). Does the cleaned-up package do what beta 3 does? It prices nothing.
  py -3 -I -X utf8 readout_close082.py --run <round> [--elevated]       writes readout-close082.md / .json and close082-*.png there; exit 0 with any verdict
  py -3 -I -X utf8 readout_close082.py --early --arm <run>\early        the rig's watchdog 35 s behind the start: exit 3 = our module does not write, or DLSS 5 does not run: nothing here could be judged
  py -3 -I -X utf8 readout_close082.py --learn <out.json> <engine log>... [--qv <log>...] [--cheeky <log>...]    the warnings that are known (close082-known.json)
  py -3 -I -X utf8 readout_close082.py --arm-log <arm folder>           the rows on a stored start;  --selftest
PASS = every row PASS. FAIL = one row FAIL. OPEN = else, with what is open. Rows are judged apart: one without its data voids no other.
crash    flew; the mission's restart came back awake; no hole over 60 s in the log in parked and low; no exception in our log, dcs.log or Cheeky's crash log; clean exit (readout_close080.crash).
         The exit comes after two changes of the engine module under a running DCS (row reload): a harder exit than a user's. Not clean = FAIL here, and -NoSwap (9 min) then says whose it is
levers   up to the module's first change, so also behind the restart: the last word of every part is "on" and all features on (readout_close080.levers); the same parts have a word as in the pilot's beta 3 flight
acts     trees cut and generated images in parked; empty items: a list made and items left out in parked or behind the restart (its first list can take 40 s; round 20261223-1827)
checks   none of the engine's own compares differs
lines    engine, Quad Views, Cheeky: no 'is a retired key' (FAIL: the app or this flight writes a key that is gone, so the switch did nothing); no kind of warning that neither beta 3 nor the 57 rig starts of
         23 and 24 December had (OPEN, and the lines are quoted: a person says whether the change is meant)
late     submissions over 2 ms late in parked and low at most 1.0 % (readout_soak080.py)
modes    the app's own live change (its ApplyLive) sets 2X, 3X and Auto: the multiplier read from the frame generation log is 2, then 3; images made in each; late at 2X at most 1.0 %. 3X late is told only
told     on Auto (the first F2 and F1, settle, parked, low, behind the restart): was DCS told the time at which its frames are really shown (told_time.py; findings OLP-1/2, mended behind beta 3)? FAIL: wrong by whole
         periods for 1 s or more in one piece. Before the mend 9 of the 10 stored starts that begin like this one (this ramp on Auto, F2 15 s, F1 10 s; 22 December) had 4.0 to 14.8 s of it in the first 45 s, and the
         pilot's beta 3 flight 46 s in 11 minutes (longest 7.0). OPEN without that beginning: later on this ramp shows none (1827: 118 s)
         A FAIL here is a fault beta 3 has too: it does not end the night (night-1226.ps1)
stalled, retimed, remade   INFO: told, never judged, no part of the verdict. The mends of cons/fix-ofxr-pacing (31291bfa) as the frame generation log shows them (openxr_layer.cpp, bridge_flight_logger.hpp)
         stalled  whole log: DCS's thread gave up waiting for the layer's (presenter_transition 950) and went on without generated images until 951. None expected; a 950 without a 951 behind it is one to look at
         retimed  on Auto, as told: 1X entered, the told time moved, a move refused by the hold (adaptive_switch 8, 14, 15), beside the same 45 s of older starts. 15 is the sign of OLP-1/2 and should fall
         remade   whole log: a slot of the ring made again because the runtime gave it another number of images (synthetic_slot 7, new with the mend)
panels   two quads of the rig's own layer beside the Smoothness buffer at 2X (OFXR 0291, never flown: MEASUREMENTS Q81's changed code). At least 90 % of the frames carry them, else OPEN. FAIL: the buffer's holds
         (presenter_transition 406) fall under half of those without panels, late more than 3 points over, or real frames more than 3 % under. Under 1 hold a second without panels: OPEN, nothing to hold here
colour   the live change of the colours reaches the engine (Enhanced to Fix to Enhanced: 'colour: mode'), and in parked colour is drawn in all four views with none missed
focus    'DCSVR focus views' is there and at most 5 % of the areas unknown (readout_beta3.focus)
dlss5    exposure from the game in two views, off and on again live, pictures on, off, on (readout_beta3.nr and .compare)
reload   the module changed under DCS to beta 3's and back: three starts of a payload, frames go on behind each, no fault, no "OFF for this session"
picture  the same view from this package, beta 3's module, this package's again (frame generation paused, head still): per image and eye the distance to beta 3 is at most 1.3 x the distance of this package to itself
         plus 0.001 of full light, and the mean light within 1 %. FAIL needs both neighbours apart by that; the pictures are laid side by side for the pilot (close082-payload.png)
boost    Razer and SimHaptic moved and put back (readout_soak080.boost)"""
import argparse
import datetime as dt
import glob
import json
import os
import re
import statistics
import sys

H = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, H)
import readout_beta3 as b3  # noqa: E402
import readout_block1 as rb  # noqa: E402
import readout_close080 as c8  # noqa: E402
import readout_fgfence2 as ff  # noqa: E402
import readout_rcsmoke as rc  # noqa: E402
import readout_soak080 as so  # noqa: E402
import told_time as tt  # noqa: E402

ITEM = 'close082'
S = dt.timedelta(seconds=1)
RANK = ('FAIL', 'OPEN', 'PASS')
SKIP = {'parked': 0, 'low': 10, 'at 2x': 12, 'panels': 8, 'at 3x': 12, 'second': 0, 'colour live': 0, 'settle': 0}
KNOWN = os.path.join(H, 'close082-known.json')
WARN = re.compile(r"fail|error|refus|exception|fault|cannot|can't|could not|not found|missing|mismatch|killed|for this session|ignored|reject|unexpected|g[ia]ve[ns]? up|lost|timed out|timeout|latched|disabled|"
                  r"unsupported|not available|warn|differ|invalid|stuck|stall|retired|not installed|not started|too late|too long|not verified", re.I)
RETIRED = re.compile(r'is a retired key')
LAYERS = re.compile(rb'ms=([\d.]+) tid=\d+ phase=B op=app_end_frame result=-?\d+ dur_us=\d+ a=\d+ b=\d+ c=(\d+)')
PACE = re.compile(rb'seq=(\d+) ms=([\d.]+) tid=\d+ phase=(\w) op=(presenter_transition|adaptive_switch|synthetic_slot) result=(950|951|8|14|15|7) dur_us=\d+ a=(\d+) b=(\d+) c=(\d+)')
WAITS = {1: 'room in its queue', 2: 'it to be idle', 3: 'a submission', 4: 'the once-a-pair hold', 5: 'its content lock'}
REARMED = {1: 'a scene change', 2: 'a new presenter', 3: 'the focus', 4: 'frames that passed'}
HOLD = re.compile(rb'ms=([\d.]+) tid=\d+ phase=\w op=presenter_transition result=406 ')


def norm(l):
    """A line without its time, numbers, addresses and paths: its kind."""
    l = re.sub(r'^\S*\s?\d\d:\d\d:\d\d(\.\d+)?( [+-]\d{4}:?)?:? ?', '', l.strip())
    l = re.sub(r'(?i)[a-z]:[\\/][^,;|"]*', 'PATH', re.sub(r'\[T\d+\]', '', l))
    l = re.sub(r'#(\W*#)+', '#', re.sub(r'[^\s]*\d[^\s]*', '#', l))
    return re.sub(r'\s+', ' ', l).strip()[:80]


def kinds(ls):
    out = {}
    for l in ls:
        if WARN.search(l):
            out.setdefault(norm(l), l.strip())
    return out


def windows(arm):
    mk = rb.marks(arm)
    return {l: (t + SKIP[l] * S, mk[i + 1][0]) for i, (t, l) in enumerate(mk[:-1]) if l in SKIP}


def mark(arm, label):
    return next((t for t, l in rb.marks(arm) if l == label), None)


def crash(arm, run, tl, dl, W):
    v, w = c8.crash(arm, run, tl, dl, W, 'all')
    legs = rb.run_json(arm).get('legs') or []
    good = [x for x in legs if x.get('fly') and x.get('awake')]
    if v == 'PASS' and len(good) != 1:
        return ('FAIL' if legs else 'OPEN'), '%d restart(s) that came back awake, want 1; %s' % (len(good), w)
    return v, w + ('; restart %s s' % good[0].get('gapSec') if good else '')


def levers(arm, tl, W):
    v, w = c8.levers(arm, tl, W)
    have = {m[1] for _, l in tl for m in [so.STATUS.search(l)] if m}
    gone = sorted(set(known().get('parts', [])) - have)
    if gone and v == 'PASS':
        return 'OPEN', 'no word from %s, which beta 3 had; %s' % (', '.join(gone), w)
    return v, w


def acts(tl, W, F):
    bad, none, say = [], [], []
    x = c8.begun(tl, W.get('parked'), 'tree cull lever window: ')
    cut, fr = (sum(v.get(q, 0) for v in x) for q in ('cut_frames', 'frames'))
    if not x:
        none.append('no tree cull line in parked')
    else:
        (say if cut else bad).append('trees cut in %.0f %% of the frames of parked' % (100 * cut / max(1, fr)) if cut else 'no tree culled in parked')
    e = {k: [v.get('left_out', 0) for v in c8.begun(tl, W.get(k), 'empty items skip: run frames=')] for k in ('parked', 'second')}
    made = sum('empty items lever: list ' in l and ' made in ' in l for _, l in tl)
    top = {k: statistics.median(v) for k, v in e.items() if v}
    if any(v > 0 for v in top.values()):
        say.append('empty items left out: ' + ', '.join('%s %.0f a frame' % x for x in top.items()))
    else:
        (bad if made and top else none).append('empty items: %d lists made, %s' % (made, 'nothing left out' if top else 'no line of it in parked or second'))
    for k in ('parked', 'second'):
        if k in W and not F.get(k, {}).get('gen'):
            (bad if F.get(k, {}).get('real') else none).append('no generated image in ' + k)
    return ('FAIL' if bad else 'OPEN' if none else 'PASS'), '; '.join(bad + none + say)


_known = None


def known():
    global _known
    if _known is None:
        _known = json.load(open(KNOWN, encoding='utf-8')) if os.path.exists(KNOWN) else {}
    return _known


def lines(arm, logs=None):
    if not known():
        return 'OPEN', 'close082-known.json is missing'
    logs = logs or {'engine': rb.lines(rb.qvlog(arm)), 'qv': [l for p in glob.glob(os.path.join(glob.escape(arm), 'qv_*.log')) for l in rb.lines(p)], 'cheeky': b3.cheeky(arm).splitlines()}
    dead = sorted({re.sub(r'^.*?config: ', '', l.strip()) for x in logs.values() for l in x if RETIRED.search(l)})
    new = [(n, l) for n, x in logs.items() for k, l in kinds(x).items() if not RETIRED.search(l) and k not in known().get(n, ())]
    if not logs['engine']:
        return 'OPEN', 'no engine log'
    if dead:
        return 'FAIL', '%d retired key(s) written: %s' % (len(dead), '; '.join(dead)[:600])
    return ('OPEN', '%d kind(s) of warning that beta 3 did not have, read them: %s' % (len(new), ' // '.join('%s: %s' % (n, l[:200]) for n, l in new[:12]))) if new else (
        'PASS', 'no retired key; %d kinds of warning, all known' % sum(len(kinds(x)) for x in logs.values()))


def flight(arm):
    L = [(p, t0) for p, t0 in rb.flight_logs(arm) if t0]
    return L[-1] if L else (None, None)


def fg_windows(arm, W, names):
    p, t0 = flight(arm)
    if not p:
        return {}
    E = ff.load(p)
    return {k: ff.window(E, *((x - t0).total_seconds() for x in W[k])) for k in names if k in W}


def modes(F2):
    bad, none, say = [], [], []
    for k, want in (('at 2x', 2), ('at 3x', 3)):
        x = F2.get(k)
        if not x or 'mult' not in x:
            none.append('no frame generation data %s' % k)
            continue
        if x['mult'] != want:
            bad.append('%s ran at x%g' % (k, x['mult']))
        if not x['generated']:
            bad.append('no image made ' + k)
        if k == 'at 2x' and x['late'] > so.LATE:
            bad.append('late at 2X %.2f %%' % x['late'])
        say.append('%s: %.1f real frames a second, late %.2f %%, refused %.2f per 100' % (k, x['real'], x['late'], x['refused']))
    return ('FAIL' if bad else 'OPEN' if none else 'PASS'), '; '.join(bad + none + say)


def judge_told(x):
    """x: {stage: told_time.judge}"""
    n, off, sec = (sum(v[k] for v in x.values()) for k in ('frames', 'off', 'sec'))
    worst = max((v['longest'] for v in x.values()), default=0)
    say = '%d real frames at 2X and 3X in %.0f s of Auto, %.1f %% a period or more off, %.1f s in runs of 0.5 s and more, longest %.1f s; correction put off (adaptive_switch 15) %d times' % (
        n, sec, 100 * off / max(1, n), sum(v['long'] for v in x.values()), worst, sum(v['held'] for v in x.values()))
    if worst >= 1:
        return 'FAIL', say
    if n < 1500 or not any('F2' in k for k in x):
        return 'OPEN', 'too few frames, or not the beginning that shows it; ' + say
    return 'PASS', say + '; before the mend 9 of 10 such starts had 4 s and more in one piece'


def auto(arm, t0):
    """The stretches on Auto, in ms of the log"""
    mk = rb.marks(arm)
    return {'%d %s' % (i, l): tuple((x - t0).total_seconds() * 1000 for x in (t, mk[i + 1][0])) for i, (t, l) in enumerate(mk[:-1]) if l in ('settle', 'parked', 'low', 'settle 2', 'second') or i < 3 and l.startswith('orbit seq')}


def told(arm):
    p, t0 = flight(arm)
    if not p:
        return 'OPEN', 'no frame generation log'
    return judge_told(tt.read(p, auto(arm, t0)))


def say_stalled(ev, scene):
    """ev: [(ms, op, result, a, b, c)] in order; scene: ms -> the step of the flight"""
    x = [e for e in ev if e[1] == 'presenter_transition']
    n, out = sum(e[2] == 950 for e in x), []
    for i, (t, _, r, a, b, _) in enumerate(x):
        if r == 950:
            back = next((e for e in x[i + 1:] if e[2] == 951), None)
            out.append('at %.0f s (%s) behind %d ms for %s, %s' % (t / 1000, scene(t), b, WAITS.get(a, a), 'on again after %.1f s by %s' % ((back[0] - t) / 1000, REARMED.get(back[3], back[3])) if back else 'NO 951 BEHIND IT: no generated image from there on'))
    return "%sDCS's thread gave up waiting %d times%s; 951: %d. Before the mend: 2 times in one of 49 stored logs (20261222-1504), on again after 3.5 and 5.0 s" % ('LOOK: ' if n else '', n, ': ' + '; '.join(out) if out else ', as expected', sum(e[2] == 951 for e in x))


def say_retimed(ev, w):
    """w: auto()"""
    c = lambda s, e: ' / '.join(str(sum(x[1] == 'adaptive_switch' and x[2] == r and s <= x[0] < e for x in ev)) for r in (8, 14, 15))  # noqa: E731
    sec = sum(e - s for s, e in w.values()) / 1000
    each = [[int(v) for v in c(s, e).split(' / ')] for s, e in w.values()]
    say = '1X entered / told time moved / move refused by the hold: %s in %.0f s of Auto' % (' / '.join(str(sum(x)) for x in zip(*each)), sec)
    f2 = next((s for k, (s, _) in w.items() if k.endswith('F2')), None)
    if f2 is not None:
        say += '; %s in the 45 s from F2 on, before the mend 0 / 1 to 3 / 0 to 31 (28, 9, 31, 27, 0, 9, 8) in the 7 stored starts of this ramp with this beginning (22 December)' % c(f2, f2 + 45000)
    return say + '; 0 / 0 / 0 in 128 s of settle, parked and low of 20261223-1827'


def say_remade(ev):
    x = [e for e in ev if e[1] == 'synthetic_slot' and e[2] == 7]
    return '%d time(s)%s. Without the mend such a ring was given up (synthetic_slot 3 or 6): none in 49 stored logs' % (len(x), ' (%s)' % ', '.join('slot %d had %d images' % (e[5], e[4]) for e in x[:8]) if x else '')


def pace(arm):
    """The three rows that are told, never judged."""
    p, t0 = flight(arm)
    if not p:
        return {k: ('INFO', 'no frame generation log') for k in ('stalled', 'retimed', 'remade')}
    ev = {}
    for raw in open(p, 'rb'):   # the log is a ring: parts out of order and partly twice
        m = PACE.search(raw)
        if m:
            ev[int(m[1]), m[3], m[2]] = (float(m[2]), m[4].decode(), *(int(x) for x in m.groups()[4:]))
    ev, mk = sorted(ev.values()), rb.marks(arm)
    scene = lambda ms: next((l for t, l in reversed(mk) if (t - t0).total_seconds() * 1000 <= ms), 'before the first step')  # noqa: E731
    R = dict(stalled=attempt(say_stalled, ev, scene), retimed=attempt(say_retimed, ev, auto(arm, t0)), remade=attempt(say_remade, ev))
    return {k: ('INFO', v if isinstance(v, str) else v[1]) for k, v in R.items()}


def judge_panels(off, on):
    """dicts: share (of frames with three layers or more), holds (a second), late (%), real (frames a second)"""
    if not off or not on:
        return 'OPEN', 'no data with and without the panels'
    say = 'with panels: %.0f %% of the frames, %.1f holds a second, late %.2f %%, %.1f real frames; without: %.1f, %.2f %%, %.1f' % (100 * on['share'], on['holds'], on['late'], on['real'], off['holds'], off['late'], off['real'])
    if on['share'] < .9 or off['share'] > .1:
        return 'OPEN', 'the panels were not there as planned; ' + say
    bad = [t for t, x in (('late', on['late'] > off['late'] + 3), ('fewer real frames', on['real'] < .97 * off['real'])) if x]
    if off['holds'] >= 1 and on['holds'] < .5 * off['holds']:
        bad.append('the buffer gives up beside panels')
    if bad:
        return 'FAIL', ', '.join(bad) + '; ' + say
    return ('PASS', say) if off['holds'] >= 1 else ('OPEN', 'the buffer had nothing to hold in this scene; ' + say)


def panels(arm, W, F2):
    p, t0 = flight(arm)
    if not p or 'panels' not in W or 'at 2x' not in W:
        return 'OPEN', 'not flown'
    span = {k: tuple((x - t0).total_seconds() * 1000 for x in W[k]) for k in ('at 2x', 'panels')}
    n = {k: [0, 0, 0] for k in span}
    for raw in open(p, 'rb'):
        a, h = LAYERS.search(raw), HOLD.search(raw)
        if a or h:
            t = float((a or h)[1])
            for k, (s, e) in span.items():
                if s <= t < e:
                    if a:
                        n[k][0] += 1
                        n[k][1] += int(a[2]) >= 3
                    else:
                        n[k][2] += 1
    d = {k: dict(share=v[1] / max(1, v[0]), holds=1000 * v[2] / (span[k][1] - span[k][0]), late=F2.get(k, {}).get('late', 0), real=F2.get(k, {}).get('real', 0)) for k, v in n.items() if v[0]}
    return judge_panels(d.get('at 2x'), d.get('panels'))


def colour(tl, W):
    m = [(t, int(x[1]), x[2]) for t, l in tl for x in [re.search(r'colour: mode (\d) (Off|Fix|Enhanced)', l)] if x]
    x = [r for l in so.within(tl, W.get('parked')) for r in [re.search(r'swapped draws per view (\d+)/(\d+)/(\d+)/(\d+) .*?missed per view (\d+)/(\d+)/(\d+)/(\d+)', l)] if r]
    if not x:
        return 'OPEN', 'no colour line in parked'
    drawn, missed = [min(int(r[i]) for r in x) for i in range(1, 5)], sum(int(r[i]) for r in x for i in range(5, 9))
    if not min(drawn):
        return 'FAIL', 'a view without the colour pass in parked: %s' % drawn
    if 'colour live' not in W:
        return 'OPEN', 'not switched; drawn per view at least %s in 10 s, missed %d' % (drawn, missed)
    a = W['colour live'][0]
    seq = [n for t, _, n in m if t >= a - 2 * S]
    seq = [n for i, n in enumerate(seq) if not i or n != seq[i - 1]][:2]   # each change writes two lines
    before = [n for t, _, n in m if t < a - 2 * S][-1:]
    say = 'colours %s, then live %s; drawn per view at least %s in 10 s, missed %d' % (before, seq, drawn, missed)
    return ('PASS' if seq == ['Fix', 'Enhanced'] and missed <= 4 else 'FAIL' if missed > 4 else 'OPEN'), say


def folder(arm, tag):
    D = [d for d in sorted(glob.glob(os.path.join(glob.escape(arm), 'tap', 'cap*'))) if os.path.isdir(d) and d.endswith('_' + tag)]
    return D[-1] if D else None


def shots(arm, tags):
    return {k: b3.pictures(folder(arm, t)) if folder(arm, t) else 'no picture' for k, t in tags.items()}


def dlss5(arm, out):
    log = b3.cheeky(arm)
    n = b3.nr(log)
    n['live'] += ['1' if x == 'yes' else '0' for x in re.findall(r'DLSS-NR hotkey toggled enabled=(yes|no)', log)]   # the key; its commands go past the ini
    n['bad'] = [l.strip()[:200] for l in log.splitlines() if b3.BAD.search(l) and norm(l) not in known().get('cheeky', ())][:6]   # its pattern also takes plain lines ("refused=0"): known kinds, whole lines
    bad, none = [], []
    if n['views'] < 2:
        (bad if n['other'] else none).append('exposure from the game for %d views%s' % (n['views'], ' (else: %s)' % ', '.join(n['other']) if n['other'] else ''))
    if n['late']:
        bad.append('the switch waited for the next start')
    if n['live'][-2:] != ['0', '1']:
        none.append('live switch seen as %s' % (n['live'] or 'nothing'))
    if n['bad']:
        none.append('lines to read: ' + ' / '.join(n['bad'])[:400])
    c = shots(arm, dict(on1='nr_on1', off='nr_off', on2='nr_on2'))
    st, said, eyes = b3.compare(c)
    if eyes and out:
        ks = sorted(c['off'])
        b3.png(os.path.join(out, 'close082-dlss5.png'), [[c[x][k] for k in ks] for x in ('off', 'on1')])
    if st != 'OK':
        (bad if st == 'NOT OK' else none).append(said)
    return ('FAIL' if bad else 'OPEN' if none else 'PASS'), '; '.join(bad + none) or 'exposure from the game in %d views, live switch %s; %s' % (n['views'], ''.join(n['live']), said)


def same_picture(c, more=.001, times=1.3):
    """c: a1, b, a2 (this package, beta 3, this package): {(layer, eye): linear picture}."""
    import numpy as np
    for k, v in c.items():
        if isinstance(v, str):
            return 'OPEN', '%s: %s' % (k, v)
    bad, say = [], []
    for key in sorted(c['a1']):
        a, b, z = (c[k].get(key) for k in ('a1', 'b', 'a2'))
        if b is None or z is None or a.shape != b.shape or z.shape != b.shape:
            return 'OPEN', 'the pictures differ in size'
        d = lambda x, y: float(np.abs(x - y).mean())  # noqa: E731
        own, near = d(a, z), min(d(a, b), d(b, z))
        light = float(b.mean() / max(1e-6, (a.mean() + z.mean()) / 2))
        if min(a.mean(), b.mean(), z.mean()) < 1e-4:
            bad.append('layer %d eye %d is black' % key)
        elif near > times * own + more or abs(light - 1) > .01 + abs(float(a.mean() / max(1e-6, z.mean())) - 1):
            bad.append('layer %d eye %d differs' % key)
        say.append('%d/%d: to beta 3 %.4f, to itself %.4f, light %.3f' % (*key, near, own, light))
    return ('FAIL' if bad else 'PASS'), '; '.join(bad + say)


def picture(arm, out):
    c = shots(arm, dict(a1='pay_a1', b='pay_b', a2='pay_a2'))
    v, w = same_picture(c)
    if out and not any(isinstance(x, str) for x in c.values()):
        import numpy as np
        ks = sorted(c['a1'])
        try:
            b3.png(os.path.join(out, 'close082-payload.png'), [[c['a1'][k] for k in ks], [c['b'][k] for k in ks], [np.abs(c['a1'][k] - c['b'][k]) * 8 for k in ks]])
        except Exception as e:
            w += ' (no png: %s)' % e
    return v, w


def reload_row(arm, tl):
    g = [(t, l) for t, l in tl if 'loader: starting payload' in l]
    s = mark(arm, 'swap to beta 3')
    if not s:
        return 'OPEN', 'not in this start'
    end = mark(arm, 'end') or tl[-1][0]
    bad = [] if len(g) == 3 else ['%d starts of a payload, want 3' % len(g)]
    for i, (t, _) in enumerate(g[1:]):
        z = g[i + 2][0] if i + 2 < len(g) else end
        if not any('perf: fps=' in l for u, l in tl if t + 10 * S < u < z):
            bad.append('no frames behind start %d' % (i + 2))
    x = [l.strip() for t, l in tl if t >= s and (rc.FAULT_RX.search(l) or 'OFF for this session' in l)]
    if x:
        bad.append('%d line(s): %s' % (len(x), x[0][:160]))
    last = {}
    for t, l in tl:
        m = so.STATUS.search(l)
        if m and g and t >= g[-1][0] and t <= end:
            last[m[1]] = m[2].strip()[:40]
    return ('FAIL' if bad else 'PASS'), '; '.join(bad + ['parts behind the last start: ' + ', '.join('%s %s' % x for x in last.items())])


def attempt(f, *a):
    try:
        return f(*a)
    except Exception as e:  # one row's reader must not take the others with it
        return 'OPEN', 'not read (%s: %s)' % (type(e).__name__, str(e)[:160])


def read(arm, run, elevated, out):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    dl = rb.lines(os.path.join(arm, 'dcs.log'))
    W, s = windows(arm), mark(arm, 'swap to beta 3')
    own = [(t, l) for t, l in tl if not s or t < s]
    F = attempt(so.ofxr, arm, {k: W[k] for k in ('parked', 'low', 'second') if k in W})
    F = F if isinstance(F, dict) else {}
    F2 = attempt(fg_windows, arm, W, ('at 2x', 'panels', 'at 3x'))
    F2 = F2 if isinstance(F2, dict) else {}
    qv = '\n'.join(b3.text(p) for p in glob.glob(os.path.join(glob.escape(arm), 'qv_*.log')))
    f = attempt(b3.focus, qv)
    b = attempt(so.boost, os.path.join(run, 'boost-watch.tsv'), os.path.join(run, 'boost.log'), elevated)
    R = dict(crash=attempt(crash, arm, run, tl, dl, W), levers=attempt(levers, arm, own, W), acts=attempt(acts, own, W, F), checks=attempt(c8.checks, own), lines=attempt(lines, arm), late=attempt(c8.late, F),
             modes=attempt(modes, F2), told=attempt(told, arm), panels=attempt(panels, arm, W, F2), colour=attempt(colour, own, W),
             focus=({'OK': 'PASS', 'NOT OK': 'FAIL'}[f['verdict']], f['said']) if isinstance(f, dict) else f, dlss5=attempt(dlss5, arm, out), reload=attempt(reload_row, arm, tl), picture=attempt(picture, arm, out),
             boost=('OPEN' if b[0] == 'NO DATA' else b[0], b[1]))
    x = attempt(pace, arm)
    R.update(x if isinstance(x, dict) else {'stalled': ('INFO', x[1])})
    if R['focus'][0] == 'FAIL' and not qv:
        R['focus'] = ('OPEN', 'no Quad Views log')
    vr = [m[1] for t, l in tl for m in [re.search(r'vram: DCS uses (\d+) of', l)] if m]
    fps = [float(m[1]) for l in so.within(tl, W.get('parked')) for m in [rc.PERF_RX.search(l)] if m]
    return R, ['video memory at the start %s MB, at the end %s MB' % (vr[0] if vr else '?', vr[-1] if vr else '?'), 'real frames a second in parked: %s' % (round(statistics.median(fps), 1) if fps else '?')]


def worst(R):
    return next(r for r in RANK if any(v == r for v, _ in R.values()) or r == 'PASS')


def learn(out, engine, qv, cheeky):
    k = {n: sorted({x for p in ps for x in kinds(open(p, encoding='utf-8', errors='replace'))}) for n, ps in (('engine', engine), ('qv', qv), ('cheeky', cheeky))}
    ref = [p for p in engine if 'pilot-beta3' in p]
    k['parts'] = sorted({m[1] for p in ref for l in open(p, encoding='utf-8', errors='replace') for m in [so.STATUS.search(l)] if m})
    k['from'] = {'engine': len(engine), 'qv': len(qv), 'cheeky': len(cheeky)}
    json.dump(k, open(out, 'w', encoding='utf-8'), indent=1)
    print({n: len(v) for n, v in k.items()}, '->', out)
    return 0


def selftest():
    import numpy as np
    assert norm('19:53:03.946 water skip: view 3 refused (0x1F, 12.5 %)') == norm('01:02:03.111 water skip: view 1 refused (0xAA0, 7 %)')
    assert norm('config: [D3D] X=1 is a retired key') != norm('config: [D3D] Y=1 was not found')
    global _known
    keep, _known = _known, {'engine': [norm('12:00:00.000 a: 3 failed')], 'qv': [], 'cheeky': [], 'parts': []}
    e = lambda x: {'engine': x, 'qv': [], 'cheeky': []}  # noqa: E731
    assert lines('', e(['12:00:00.000 a: 9 failed']))[0] == 'PASS' and lines('', e(['12:00:00.000 b: 9 failed']))[0] == 'OPEN'
    assert lines('', e(['12:00:00.000 config: [Suite] BenchPacer=1 is a retired key (R4); ignored']))[0] == 'FAIL' and lines('', e([]))[0] == 'OPEN'
    _known = keep
    off, on = dict(share=0, holds=20., late=.1, real=38.), dict(share=1., holds=19., late=.2, real=37.8)
    assert [judge_panels(off, dict(on, **x))[0] for x in ({}, {'holds': 2.}, {'late': 5.}, {'real': 30.}, {'share': .2})] == ['PASS', 'FAIL', 'FAIL', 'FAIL', 'OPEN'] and judge_panels(dict(off, holds=.2), on)[0] == 'OPEN' and judge_panels(None, on)[0] == 'OPEN'
    x = lambda m, **k: dict(dict(mult=m, generated=90., late=.1, real=38., refused=0.), **k)  # noqa: E731
    assert modes({'at 2x': x(2), 'at 3x': x(3)})[0] == 'PASS' and modes({'at 2x': x(2), 'at 3x': x(2)})[0] == 'FAIL' and modes({'at 2x': x(2, late=4.), 'at 3x': x(3)})[0] == 'FAIL' and modes({'at 2x': x(2)})[0] == 'OPEN'
    y = lambda n=2500, longest=0.: judge_told({'0 orbit seq 1 F2': dict(sec=60., frames=n, off=20, long=longest, longest=longest, held=0)})[0]  # noqa: E731
    assert [y(), y(longest=.9), y(longest=1.2), y(n=300)] == ['PASS', 'PASS', 'FAIL', 'OPEN'] and judge_told({})[0] == 'OPEN' and judge_told({'parked': dict(sec=60., frames=2500, off=0, long=0, longest=0, held=0)})[0] == 'OPEN'
    P = lambda ms, op, r, a=0, b=0, c=0: PACE.search(b'seq=%d ms=%.3f tid=9 phase=E op=%s result=%d dur_us=0 a=%d b=%d c=%d' % (ms, ms, op.encode(), r, a, b, c))  # noqa: E731
    E = lambda *x: [(float(m[2]), m[4].decode(), *(int(v) for v in m.groups()[4:])) for m in x]  # noqa: E731
    G = [P(5000, 'presenter_transition', 950, 1, 500, 1), P(8500, 'presenter_transition', 951, 1)]
    assert say_stalled([], str).startswith("DCS's thread gave up waiting 0 times, as expected; 951: 0") and 'on again after 3.5 s by a scene change' in say_stalled(E(*G), lambda t: 'low') and 'NO 951' in say_stalled(E(G[0]), lambda t: 'low')
    G = E(P(1000, 'adaptive_switch', 14), P(2000, 'adaptive_switch', 15), P(50000, 'adaptive_switch', 15), P(51000, 'adaptive_switch', 8), P(70000, 'adaptive_switch', 15))
    x = say_retimed(G, {'0 orbit seq 1 F2': (500., 15000.), '1 settle': (15000., 60000.)})
    assert '1 / 1 / 2 in 60 s of Auto' in x and '; 0 / 1 / 1 in the 45 s' in x and 'in the 45 s' not in say_retimed([], {}) and PACE.search(b'seq=1 ms=1.0 tid=9 phase=E op=adaptive_switch result=147 dur_us=0 a=0 b=0 c=0') is None
    assert 'slot 1 had 4 images' in say_remade(E(P(1, 'synthetic_slot', 7, 9, 4, 1))) and say_remade([]).startswith('0 time') and worst({1: ('PASS', ''), 2: ('INFO', '')}) == 'PASS'
    rng = np.random.default_rng(1)
    base = rng.random((40, 40, 3)).astype(np.float32) * .3 + .1
    mk = lambda g=1., s=2e-3: {(l, v): base * g + rng.normal(0, s, base.shape).astype(np.float32) for l in (0, 1) for v in (0, 1)}  # noqa: E731
    assert same_picture(dict(a1=mk(), b=mk(), a2=mk()))[0] == 'PASS' and same_picture(dict(a1=mk(), b=mk(1.03), a2=mk()))[0] == 'FAIL' and same_picture(dict(a1=mk(), b='no picture', a2=mk()))[0] == 'OPEN'
    one = mk()
    one[1, 1] = one[1, 1][:, ::-1]
    assert same_picture(dict(a1=mk(), b=one, a2=mk()))[0] == 'FAIL' and same_picture(dict(a1=mk(0, 0), b=mk(0, 0), a2=mk(0, 0)))[0] == 'FAIL'
    T = dt.datetime(2026, 12, 26, 1)
    tl = [(T, 'colour: mode 2 Enhanced: x'), (T + 5 * S, 'colour: mode 2, swapped draws per view 300/300/300/300 (view unknown 0) in 10 s; not swapped: none; missed per view 0/0/0/0 (u')]
    W = {'parked': (T, T + 30 * S), 'colour live': (T + 60 * S, T + 90 * S)}
    assert colour(tl + [(T + 62 * S, 'colour: mode 1 Fix: x'), (T + 62 * S, 'colour: mode 1 Fix: PanelGamut'), (T + 72 * S, 'colour: mode 2 Enhanced: x')], W)[0] == 'PASS' and colour(tl, W)[0] == 'OPEN' and colour([], W)[0] == 'OPEN'
    assert worst({1: ('PASS', ''), 2: ('OPEN', '')}) == 'OPEN' and attempt(lambda: 1 / 0)[0] == 'OPEN'
    print('selftest ok')
    return 0


def main():
    p = argparse.ArgumentParser()
    for a in ('--run', '--arm', '--item', '--arm-log', '--learn', '--rows'):
        p.add_argument(a, default='')
    for a in ('--early', '--elevated', '--selftest'):
        p.add_argument(a, action='store_true')
    for a in ('--qv', '--cheeky'):
        p.add_argument(a, nargs='*', default=[])
    p.add_argument('logs', nargs='*')
    a, _ = p.parse_known_args()
    if a.selftest:
        return selftest()
    if a.learn:
        return learn(a.learn, a.logs, a.qv, a.cheeky)
    if a.early:
        import early
        n, k = len(rb.lines(rb.qvlog(a.arm))), b3.nr(b3.cheeky(a.arm))
        dead = [l.strip()[:160] for l in rb.lines(rb.qvlog(a.arm)) if RETIRED.search(l)]
        bad = ([] if n > 50 else ['our engine module wrote %d lines: it does not fly' % n]) + ([] if k['created'] else ['DLSS 5 made no feature: it does not run'])
        return early.finish(bad, ['engine log %d lines, DLSS 5 features %d%s' % (n, k['created'], '; RETIRED KEY WRITTEN: ' + dead[0] if dead else '')])
    D = [a.arm_log] if a.arm_log else sorted(glob.glob(os.path.join(glob.escape(a.run), 'rig', ITEM + '_*_off')) or glob.glob(os.path.join(glob.escape(a.run), 'rig', ITEM + '_*')))
    run = a.run or os.path.dirname(os.path.dirname(a.arm_log))
    out = a.run
    R, note = read(D[-1], run, a.elevated, out) if D else ({'crash': ('OPEN', 'no start')}, [])
    R = {k: x for k, x in R.items() if not a.rows or k in a.rows.split(',')}
    v = worst(R)
    word = v + ': ' + ', '.join('%s %s' % (k, x[0]) for k, x in R.items() if x[0] != 'INFO' and (x[0] != 'PASS' or v == 'PASS'))
    o = ['# Closing flight of 0.8.2: ' + v, '', '| row | result | what the logs say |', '|---|---|---|'] + ['| %s | %s | %s |' % (k, s, w.replace('|', '/').replace('\n', ' ')) for k, (s, w) in R.items()] + [''] + ['- ' + n for n in note]
    if out:
        json.dump(dict(verdict=word, rows=R, notes=note), open(os.path.join(out, 'readout-close082.json'), 'w', encoding='utf-8'), indent=1)
        open(os.path.join(out, 'readout-close082.md'), 'w', encoding='utf-8').write('\n'.join(o) + '\n')
    print('\n'.join(o))
    return 0


if __name__ == '__main__':
    sys.exit(main())
