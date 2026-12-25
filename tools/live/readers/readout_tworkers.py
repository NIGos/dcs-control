"""readout_tworkers.py: [TerrainRec] Workers=1, the terrain item observer on worker threads (terrain_workers.h; MEASUREMENTS.md
anchor q-new-dev-terrain-workers). Measure only: DCS draws everything itself. One start, frame generation off, heavy scene.

  py -3 -I readout_tworkers.py --run <round> [--engine-dir <live folder>] [--arm-dir <folder>]
  py -3 -I readout_tworkers.py --early --arm <run>\\early --item tworkers --arm-name tw [--engine-dir <live folder>]

Writes <round>\\readout-tworkers.md / .json. Exit 0 with any verdict. --early exits 3 (abort) only when the observer is not in
or sees nothing: the flight would end without data.

PRE-REGISTERED (written 2026-12-14, before any flight of this item; amendments only as dated paragraphs written before the
flight they apply to).

The start (fly-r12-tworkers.ps1): heavy_germany_f4.miz, FG off, HoldPose, start keys of block5\\cum_heavy.json; 8 blocks of
40 s, off on on off on off off on; on = Workers 1, off = Workers 0 (hooks out). Read: the "terrain workers" lines of the ON
blocks, without the first window of each block (nothing is learnt yet) and windows under 5 s.

Question: can threads decide and key every terrain item before its pass, so that finished lists could replace DCS's item
calls? The next stage would replay ONE family (a pass class and an item class) in the cascades, so each family is judged:
  wrong    = false + unexplained + missed + overdraw. false: the key was the same as at an earlier sample and DCS issued other commands, not
             explained by a check the replay makes anyway (call inputs, mip view, constant bytes the item does not write);
             unexplained: other constant bytes, written by an earlier item of the same call;
             missed: DCS drew an item the threads had as not drawn; overdraw: the lists held an item DCS did not draw.
  ready    = share of the family's frames in which every call's walk AND its finished lists were done before the call began,
             on the same lists and switches DCS then used.
  net      = DCS's own time of the items in accepted contiguous runs (>= 30 items, at most 12 per call, in calls that were
             ready; the sampled items' time not used, the hook's own time taken off) minus the replay's cost on the render
             thread: execute per item, per list and per call, streaming requests, re-recording changed items. The prices are
             the flown recorders' (constants below); recomputed here from the counters, not taken from the log's line.
Family verdicts:
  GO            wrong = 0, ready >= 99 %, net >= 0.4 ms per frame.
  NO-GO         wrong > 0, or net <= 0, or ready < 80 %.
  NOT RESOLVED  the rest, with the criterion that failed.
  INVALID       not covered: under 2,000 samples compared, over 2 % of the samples not comparable, under 1,000 frames, or the
                streaming requests not captured.
Verdict of the flight:
  INVALID       the observer was not in, over 2 % of the frames lost, a walk fault in over 0.1 % of the frames, dry lists not
                recorded, or no valid cascades family.
  GO            a cascades family is GO (prototype of that family). NO-GO: every valid family is NO-GO and no cascades family
                is INVALID. NOT RESOLVED: the rest.
Next to it, not a verdict on the prototype: the sum of net over the families with wrong = 0 and ready >= 99 %: >= 1.5 ms = the
full build is worth planning; < 0.5 ms = close it; between = only the prototype decides.
REPORT, no criterion: key hit rate (accepted / drawn; 95 % was the first plan's figure), why items are not accepted, run
lengths, lead and finish times, changed-after-read, observer cost (its own clock, and frame interval ON - OFF), and the
streaming requests. The request share only says how often the same requests came again: it is coverage, not permission to
drop them. Every request of an accepted item must still be made, with its texture, size and tick, by any replay.
"False 0" in n compared samples means under 3/n at 95 %: the figure is printed.
"""
import argparse
import datetime as dt
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE_REL = os.path.join('artifacts', 'fable-audit-2026-12-07', 'live')
ITEM, ARM = 'tworkers', 'tw'
EXEC_US, LIST_US, CALL_US, REQ_US, MISS_US = 0.134, 12.0, 2.0, 0.064, 12.0
READY_GO, READY_NOGO, NET_GO_MS = 0.99, 0.80, 0.4
SUM_PLAN_MS, SUM_CLOSE_MS = 1.5, 0.5
MIN_COMPARED, MAX_NC, MIN_FRAMES = 2000, 0.02, 1000
MAX_LOST, MAX_FAULT = 0.02, 0.001
MIN_WIN_S = 5.0

KIND = re.compile(r'terrain workers( row| truth| projection)?: (block=.*)')
KV = re.compile(r'(\w+)=([^\s]+)')
ON_RX = re.compile(r'terrain workers: on, measure only .*streaming requests (seen|NOT seen)')
REFUSED = re.compile(r'terrain workers: not installed: (.*)')
NOTE_RX = re.compile(r'terrain workers (FALSE HIT|UNEXPLAINED|MISSED|OVERDRAW)')


def num(v):
    for f in (int, float):
        try:
            return f(v)
        except ValueError:
            pass
    return v


def windows(lines):
    """[{head, rows, truth, proj, t}]: one per report of the observer, in order. A window starts with its frame line."""
    out = []
    for t, l in lines:
        m = KIND.search(l)
        if not m:
            continue
        d = {k: num(v) for k, v in KV.findall(m.group(2))}
        kind = (m.group(1) or '').strip()
        if not kind:
            out.append(dict(head=d, rows={}, truth={}, proj={}, t=t))
        elif out and d.get('block') == out[-1]['head'].get('block'):
            if kind == 'projection':
                out[-1]['proj'][d['fam']] = d
            else:
                out[-1]['rows' if kind == 'row' else 'truth'][(d['fam'], d['view'])] = d
    return out


def judged(ws):
    """Without each block's first window and the short ones."""
    keep, last = [], None
    for w in ws:
        b = w['head']['block']
        if b == last and w['head']['sec'] >= MIN_WIN_S:
            keep.append(w)
        last = b
    return keep


ROW_SUMS = ('calls', 'ready', 'late', 'moved', 'nowalk', 'items', 'omitted', 'accepted', 'unstable', 'missed', 'overdraw', 'order',
            'runs', 'islands', 'island_items')


def family(ws, fam):
    """The family's counters over the windows, and its figures."""
    s = {}

    def add(k, v):
        s[k] = s.get(k, 0) + v

    gross = cost = 0.0
    hist, und = [0] * 8, [0] * 7
    lead_min, fin_max = None, 0.0
    for w in ws:
        p = w['proj'].get(fam)
        if not p:
            continue
        add('frames', p['frames'])
        add('frames_ready', p['frames_ready'])
        for (f, v), r in w['rows'].items():
            if f != fam:
                continue
            for k in ROW_SUMS:
                add(k, r[k])
            for i, x in enumerate(str(r['hist']).split('/')):
                hist[i] += int(x)
            for i, x in enumerate(str(r['undecided']).split('/')):
                und[i] += int(x)
            lead_min = r['lead_min_us'] if lead_min is None else min(lead_min, r['lead_min_us'])
            fin_max = max(fin_max, r['fin_max_us'])
            add('lead_x', r['lead_us'] * r['calls'])
            add('fin_x', r['fin_us'] * (r['calls'] - r['nowalk']))
            t = w['truth'].get((fam, v), {})
            rq = t['reqs'] / t['req_seen'] if t.get('req_seen') else 0.0
            gross += max(0.0, r['island_us'] - p['hook_us']) * r['island_items']
            cost += (r['island_items'] * (EXEC_US + rq * REQ_US) + r['islands'] * LIST_US + r['calls'] * CALL_US +
                     r['unstable'] * MISS_US)
        for (f, _v), t in w['truth'].items():
            if f == fam:
                for k, x in t.items():
                    if k not in ('block', 'fam', 'view'):
                        add(k, x)
    if not s.get('frames'):
        return None
    n = s['frames']
    s.update(gross_ms=gross / n / 1000, cost_ms=cost / n / 1000, net_ms=(gross - cost) / n / 1000, hist=hist, und=und,
             lead_min=lead_min or 0.0, fin_max=fin_max, ready_share=s['frames_ready'] / n)
    s['compared'] = sum(s.get(k, 0) for k in ('same', 'call', 'view_swap', 'inherited', 'false', 'unexplained'))
    s['wrong'] = s.get('false', 0) + s.get('unexplained', 0) + s.get('missed', 0) + s.get('overdraw', 0)
    return s


def family_verdict(s):
    nc = s.get('not_comparable', 0)
    why = []
    if s['frames'] < MIN_FRAMES:
        why.append(f'{s["frames"]} frames < {MIN_FRAMES}')
    if s['compared'] < MIN_COMPARED:
        why.append(f'{s["compared"]} samples compared < {MIN_COMPARED}')
    if nc > MAX_NC * max(1, nc + s['compared']):
        why.append(f'{nc} samples not comparable')
    if s.get('req_none', 0) > MAX_NC * max(1, s.get('samples', 0)):
        why.append('streaming requests not captured')
    bad = []
    if s['wrong']:
        bad.append(f'wrong {s["wrong"]} (false {s.get("false", 0)}, unexplained {s.get("unexplained", 0)}, missed {s["missed"]}, overdraw {s["overdraw"]})')
    if s['net_ms'] <= 0:
        bad.append(f'net {s["net_ms"]:+.2f} ms')
    if s['ready_share'] < READY_NOGO:
        bad.append(f'ready {100 * s["ready_share"]:.1f} %')
    # wrong commands are a fact at any coverage; the rest of a thin family is not
    if why and not s['wrong']:
        return 'INVALID', '; '.join(why)
    if bad:
        return 'NO-GO', '; '.join(bad)
    rest = []
    if s['ready_share'] < READY_GO:
        rest.append(f'ready {100 * s["ready_share"]:.1f} % < 99 %: start the walks earlier or use more threads')
    if s['net_ms'] < NET_GO_MS:
        rest.append(f'net {s["net_ms"]:.2f} ms < {NET_GO_MS} ms')
    return ('NOT RESOLVED', '; '.join(rest)) if rest else ('GO', f'net {s["net_ms"]:.2f} ms, ready {100 * s["ready_share"]:.1f} %')


def verdict(lines):
    """(verdict, reason, families, common) from [(time, line)] of the module log."""
    text = [l for _t, l in lines]
    ons = [m.group(1) for l in text for m in [ON_RX.search(l)] if m]
    ws = judged(windows(lines))
    com = dict(frames=0, lost=0, walk_fault=0, rec_fail=0, rt_self=0.0, rt_hook=0.0, walk=0.0, rec=0.0, ana=0.0, windows=len(ws))
    lists = 0.0
    for w in ws:
        h = w['head']
        n = h['frames']
        com['frames'] += n
        for k in ('lost', 'walk_fault', 'rec_fail'):
            com[k] += h[k]
        for k in ('rt_self', 'rt_hook', 'walk', 'rec', 'ana'):
            com[k] += h[k + '_us'] * n
        lists += h['lists'] * n
    for k in ('rt_self', 'rt_hook', 'walk', 'rec', 'ana'):
        com[k] /= max(1, com['frames'])
    fams = {}
    for f in sorted({k for w in ws for k in w['proj']}):
        s = family(ws, f)
        if s:
            s['verdict'], s['why'] = family_verdict(s)
            fams[f] = s
    if not ons:
        r = [m.group(1) for l in text for m in [REFUSED.search(l)] if m]
        return 'INVALID', 'the observer was not in' + (f': {r[-1]}' if r else ''), fams, com
    if not ws or not fams:
        return 'INVALID', 'no window to read', fams, com
    if com['lost'] > MAX_LOST * (com['frames'] + com['lost']):
        return 'INVALID', f'{com["lost"]} of {com["frames"] + com["lost"]} frames lost', fams, com
    if com['walk_fault'] > MAX_FAULT * com['frames']:
        return 'INVALID', f'{com["walk_fault"]} walk faults', fams, com
    if com['rec_fail'] > 0.01 * max(1.0, lists):
        return 'INVALID', f'{com["rec_fail"]} dry lists not recorded: the finish times leave them out', fams, com
    casc = {f: s for f, s in fams.items() if f.startswith('cascades')}
    go = [f for f, s in casc.items() if s['verdict'] == 'GO']
    if go:
        best = max(go, key=lambda f: fams[f]['net_ms'])
        return 'GO', f'one-family prototype: {best} ({fams[best]["why"]})', fams, com
    if all(s['verdict'] == 'INVALID' for s in casc.values()):
        return 'INVALID', 'no valid cascades family', fams, com
    valid = [s for s in fams.values() if s['verdict'] != 'INVALID']
    if all(s['verdict'] == 'NO-GO' for s in valid) and all(s['verdict'] != 'INVALID' for s in casc.values()):
        return 'NO-GO', 'no correct family with positive net and lists in time', fams, com
    return 'NOT RESOLVED', '; '.join(f'{f}: {s["verdict"]} ({s["why"]})' for f, s in fams.items() if s['verdict'] != 'NO-GO'), fams, com


def total(fams):
    t = sum(s['net_ms'] for s in fams.values() if not s['wrong'] and s['ready_share'] >= READY_GO and s['net_ms'] > 0)
    return t, ('the full build is worth planning' if t >= SUM_PLAN_MS else 'close the full build' if t < SUM_CLOSE_MS
               else 'between the limits: only the prototype decides')


def pct(a, b):
    return f'{100.0 * a / b:.1f} %' if b else 'n/a'


UND = ('context binder', 'getter parameter', 'fault', 'shape', 'predicate', 'texture loading', 'class')


def report(v, why, fams, com, extra):
    t, tw = total(fams)
    md = ['# Read-out terrain workers (observe only)', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_tworkers.py (criteria pre-registered in its docstring).', '',
          f'**Verdict: {v}** ({why})', '',
          f'- sum of net over the correct families in time: {t:.2f} ms ({tw})',
          f'- observer: {com["windows"]} windows, {com["frames"]} frames, lost {com["lost"]}; render thread '
          f'{com["rt_self"] + com["rt_hook"]:.0f} us per frame by its own clock (calls and samples {com["rt_self"]:.0f}, item hooks '
          f'{com["rt_hook"]:.0f}); threads: walk {com["walk"]:.0f}, lists {com["rec"]:.0f}, comparison {com["ana"]:.0f} us']
    md += [f'- {x}' for x in extra]
    md += ['', '| family | verdict | items/frame | accepted | compared | false | unexplained | missed | overdraw | ready | net ms | gross | cost |',
           '|---|---|---|---|---|---|---|---|---|---|---|---|---|']
    for f, s in fams.items():
        n = s['frames']
        md.append(f'| {f} | {s["verdict"]} | {s["items"] / n:.0f} | {pct(s["accepted"], s["items"])} | {s["compared"]} | '
                  f'{s.get("false", 0)} | {s.get("unexplained", 0)} | {s["missed"]} | {s["overdraw"]} | {pct(s["frames_ready"], n)} | {s["net_ms"]:+.2f} | '
                  f'{s["gross_ms"]:.2f} | {s["cost_ms"]:.2f} |')
    for f, s in fams.items():
        n, c, g = s['frames'], max(1, s['calls']), s.get
        und = ''.join(f'{a} {pct(b, s["items"])}, ' for a, b in zip(UND, s['und']) if b)
        md += ['', f'## {f}: {s["verdict"]} ({s["why"]})', '',
               f'- false hits: {g("false", 0)} in {s["compared"]} (95 %: under {300 / max(1, s["compared"]):.3f} % if 0), '
               f'{g("false_late", 0)} of them changed after the read; samples whose key changed between read and draw: {g("changed_after", 0)}',
               f'- explained differences: call {g("call", 0)}, mip view {g("view_swap", 0)}, inherited constants {g("inherited", 0)}; key '
               f'changed {g("key_changed", 0)}; call inputs moved without effect {g("call_same", 0)}',
               f'- not accepted, share of the items: {und}changed since the last frame {pct(s["unstable"], s["items"])}',
               f'- runs of accepted items, by length 1 / 2 / 4 / 8 / 16 / 30 / 100 / 300+: {" / ".join(str(x) for x in s["hist"])}; in '
               f'lists {s["island_items"] / n:.0f} items in {s["islands"] / n:.1f} lists per frame; out of order {s["order"]}',
               f'- calls: ready {pct(s["ready"], s["calls"])}, late {s["late"]}, other list or switches {s["moved"]}, no walk {s["nowalk"]}; '
               f'wake to call {s["lead_x"] / c:.0f} us (least {s["lead_min"]:.0f}); lists finished '
               f'{s["fin_x"] / max(1, s["calls"] - s["nowalk"]):.0f} us after the wake (most {s["fin_max"]:.0f})',
               f'- streaming requests came again the same for {pct(g("req_same", 0), g("req_seen", 0))} of the compared samples (coverage '
               'only: a replay still makes every one)']
    return '\n'.join(md) + '\n'


def engine(given=''):
    cands = [given, os.environ.get('DCSC_LIVE_ENGINE', ''), HERE]
    d = HERE
    for _ in range(8):
        d = os.path.dirname(d)
        cands.append(os.path.join(d, ENGINE_REL))
    for c in cands:
        if c and os.path.isfile(os.path.join(c, 'readout_refly.py')):
            if c not in sys.path:
                sys.path.insert(0, c)
            import readout_block1 as rb
            import readout_refly as rr
            return rb, rr
    raise SystemExit("readout_refly.py not found: pass --engine-dir <the round's live folder>")


def arm_of(run):
    rig = os.path.join(run, 'rig')
    f = sorted(d for d in (os.listdir(rig) if os.path.isdir(rig) else []) if re.match(rf'^{ITEM}_{ARM}_\d{{4}}-\d{{4}}', d))
    return os.path.join(rig, f[-1]) if f else None


def early_problems(ls):
    """What makes the flight pointless, from the snapshot's log lines."""
    ons = [m.group(1) for _t, l in ls for m in [ON_RX.search(l)] if m]
    ref = [m.group(1) for _t, l in ls for m in [REFUSED.search(l)] if m]
    ws = windows(ls)
    if not ons:
        return ['the observer is not in' + (f': {ref[-1]}' if ref else '')], ws
    if ons[-1] != 'seen':
        return ['the streaming requests are not captured'], ws
    if not any(w['proj'] for w in ws):
        return ['the observer is in and reports no terrain family'], ws
    if not any(r['ready'] + r['late'] + r['moved'] for w in ws for r in w['rows'].values()):
        return ['no call was ever walked: the renderables do not persist from frame to frame'], ws
    return [], ws


def early(argv):
    pre = argparse.ArgumentParser(add_help=False)
    pre.add_argument('--engine-dir', default='')
    p0, rest = pre.parse_known_args(argv)
    rb, _rr = engine(p0.engine_dir)
    import early as er

    def check(x):
        a = er.args(x)
        probs, info = er.common(a.arm, a.min_fps)
        more, ws = early_problems(rb.timed(a.arm, rb.lines(rb.qvlog(a.arm))))
        return er.finish(probs + more, info + [f'{len(ws)} observer windows'])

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
    rb, rr = engine(a.engine_dir)
    arm = a.arm_dir or arm_of(a.run)
    fams, com, extra = {}, dict(windows=0, frames=0, lost=0, rt_self=0, rt_hook=0, walk=0, rec=0, ana=0), []
    if not arm:
        v, why = 'NO DATA', 'no arm folder'
    else:
        tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
        v, why, fams, com = verdict(tl)
        ft = {'on': [], 'off': []}
        for _k, w, s, e, _m in rr.blocks_of(arm):
            f, n = rr.ft_of(tl, s, e)
            if f is not None and n >= 5:
                ft[w].append(f)
        if ft['on'] and ft['off']:
            d = sum(ft['on']) / len(ft['on']) - sum(ft['off']) / len(ft['off'])
            extra.append(f'frame interval with the observer on - off: {d:+.2f} ms ({len(ft["on"])} / {len(ft["off"])} blocks; its cost, REPORT)')
        err = str((rb.run_json(arm) or {}).get('error') or '')
        if err:
            extra.append(f'rig: {err}')
        extra += [l.strip()[:400] for _t, l in tl if NOTE_RX.search(l)][:12]
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write(report(v, why, fams, com, extra))
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=ITEM, verdict=v, why=why, sum_net_ms=round(total(fams)[0], 3),
                       families={f: dict(verdict=s['verdict'], why=s['why'], net_ms=round(s['net_ms'], 3)) for f, s in fams.items()},
                       written=dt.datetime.now().isoformat(timespec='seconds')), fh, indent=1)
    print(f'VERDICT {ITEM}: {v} ({why})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
