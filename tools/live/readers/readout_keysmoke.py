r"""Read-out of fly-r12-smoke.ps1 (2026-12-15): does each research instrument work in DCS at all? Written after two long flights
(rounds 20261215-1647 and 20261215-1730) gave nothing: their observers met live conditions the test scenes did not have. No timing, no GO.
  py -3 -I readout_keysmoke.py --run <round> [--keys ccull,tprefetch,...]

Two parts that fly apart, one start each: "ramp" (arm ks: ccull, tprefetch, thold, plean, tcull, scope, tupd) and "census" (arm kc: own, with a mission
restart and the camera 40 km away and back twice). One key at a time. A key's part is from the mark "smoke <key> on" to the next mark after "smoke <key> off". Three questions,
answered from DcsQvCull.log:
  1 does it install    its "on" line
  2 does it read       counts above zero, nothing lost or thrown away beyond the limit the key's own flight has, states as assumed
  3 does it uninstall  its "off" line before the part ends, no hook left behind; DCS goes on drawing
Verdict per key:
  WORKS          all three
  DOES NOT READ  not installed, or 2 not met
  FAULT          a fault, an exception, a hook left behind, no "off" line, no picture afterwards; and every key that had been on
                 when DCS crashed, hung or was killed (which one did it is not known)
  NO DATA        the flight never came to it, its marks are missing, or the exit cannot be read
The flight's verdict lists them. WORKS says the instrument may fly its long part, nothing about its answer: whether a lever is worth it, and
the counts a long flight needs, stay with the key's own read-out. The scene is the Germany ramp: another mission can still differ.
Said beside the verdict, never against it:
  tprefetch  in how many render calls it lost its place in the list and what share of the items was then not read ahead. DCS can run its item
             loop more than once in one call (a list per level of detail); the cursor is gone after the first loop. Over 1 % of the items
             is DOES NOT READ, because the lever's own flight would be INVALID: the prefetch is mended first.
  own        a part of an item that changed with no event we hook (the "own census no event" lines): a FINDING about DCS, the instrument
             did its work. The census is asked for lists read, nothing lost, its own self check passed (without it the long
             flight is INVALID), patches and instancers both among the items that can be ours, and objects freed at the mission restart.
  tupd       what the three counters say about the levers (repeats and their ms, our scan's time, pairs against records). The instrument is
             asked for its self check, nothing different and nothing it had to leave out; the size is for the ledger row, not judged here.
             Its race line is asked for calls and a readable count of open tasks. A HIT there is a FINDING about DCS (that lever stays
             DCS's), the instrument did its work; "open" is normal after a minute.
Not looked at, said with the verdict: PayloadLean has no counters, so WORKS there means switched on with its four parts and off again
while DCS drew on and no recorder stopped."""
import argparse
import datetime as dt
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import exitrule            # noqa: E402
import readout_block1 as rb    # noqa: E402
import readout_scope as rs     # noqa: E402
import readout_thold as th     # noqa: E402
import readout_towncensus as tc    # noqa: E402
import readout_tprefetch as tp     # noqa: E402

W, D, F, N = 'WORKS', 'DOES NOT READ', 'FAULT', 'NO DATA'
MARK = re.compile(r'^smoke (\w+) (on|off)$')
KV = re.compile(r'(\w+)=(-?[\d.]+)')
BAD = re.compile(r'EXCEPTION|access violation', re.I)
LATCH = re.compile(r'(NOT SAFE, latched off|recorder: disabled for this session)')
LEFT = re.compile(r'(waiting for a hook to leave|a hook did not leave|a slot was taken by another part)')
PERF = re.compile(r'perf: fps=([\d.]+)')


def last(lines, rx):
    """The fields of the last line that matches, None without one."""
    m = [l[l.index(x.group(0)):] for l in lines for x in [re.search(rx, l)] if x]
    return {k: float(v) for k, v in KV.findall(m[-1])} if m else None


def limits(f, rules):
    """What breaks [(field, lowest or '>0', highest or None)] in a line's fields."""
    out = []
    for name, lo, hi in rules:
        v = f.get(name)
        if v is None:
            out.append(f'{name} missing')
        elif not (v > 0 if lo == '>0' else v >= lo) or (hi is not None and v > hi):
            out.append(f'{name}={v:g} (wanted {lo}{"" if hi is None else f" to {hi}"})')
    return out


# The limits of specs\ccull_observer.json and specs\tcull_observer.json; how much a long flight wants of each is not asked here.
CCULL = [('qv_frames', '>0', None), ('windows', '>0', None), ('deep_windows', '>0', None), ('checks', '>0', None), ('unseen_pct', 0, 2), ('deep_lost_pct', 0, 20),
         ('bad_b0', 0, 0), ('bad_srv', 0, 0), ('bad_ib', 0, 0)]
CCULL_POOL = [('patches', '>0', None), ('vb_reads', '>0', None), ('vb_changed', 0, 0)]
TCULL = [('tree_frames', '>0', None), ('timed_frames', '>0', None), ('samples', '>0', None), ('lost_pct', 0, 1), ('counted_pct', 50, None), ('state_off_pct', 0, 1),
         ('recognised_pct', '>0', None), ('bad_count', 0, 0), ('bad_args', 0, 0)]


def read_ccull(tl, a, z):
    ls = [l for _, l in tl]
    f, p = last(ls, r'compute cull total: v=\d+ .*'), last(ls, r'compute cull total pool: .*')
    if not f or not p:
        return ['no total line'], ''
    bad = limits(f, CCULL) + limits(p, CCULL_POOL)
    for v in (0, 1):
        w = last(ls, rf'compute cull total view: view={v} .*')
        bad += [f'view {v}: no line'] if not w else [f'view {v}: {x}' for x in limits(w, [('surf', '>0', None)])]
    return bad, f'{f.get("qv_frames", 0):g} frames, {f.get("deep_windows", 0):g} whole passes, {p.get("patches", 0):g} patches; coverage {f.get("coverage_pct", -1):g} % (not judged)'


def read_tprefetch(tl, a, z):
    xs = [x for x in tp.spans(tl, a + dt.timedelta(seconds=8), z) if x['frames'] > 1]
    if len(xs) < 2:
        return [f'{len(xs)} whole lines (wanted 2)'], ''
    bad = []
    if not all(x['on'] for x in xs):
        bad.append('a line with on=0')
    if any(not x['items'] > 0 for x in xs):
        bad.append('no items')
    elif any(x['steps'] < tp.STEP_SHARE * x['items'] for x in xs):
        bad.append(f'it followed {min(x["steps"] / x["items"] for x in xs):.1%} of the items (wanted {tp.STEP_SHARE:.0%})')
    if any(not x['asked'] > 0 for x in xs):
        bad.append('nothing asked for')
    calls = [int(m.group(1)) * float(m.group(2)) for _, l in tl for m in [re.search(r'frames=(\d+) calls=([\d.]+)', l)] if m and 'terrain span: on=1' in l]
    lost = sum(int(m.group(1)) for _, l in tl for m in [re.search(r'terrain span: on=1 .*\blost=(\d+)', l)] if m)
    items = tp.mean(xs, 'items')
    if any(x['obs'] != '-' for x in xs):
        bad.append(f'another observer on the hook ({next(x["obs"] for x in xs if x["obs"] != "-")})')
    return bad, (f'{len(xs)} lines, {items:.0f} items and {tp.mean(xs, "asked"):.0f} hints a frame; its place in the list lost in {lost} of {sum(calls):.0f} calls '
                 f'({100 * lost / max(1, sum(calls)):.2f} %), {100 * (1 - tp.mean(xs, "steps") / items) if items else 100:.2f} % of the items not read ahead')


def read_thold(tl, a, z):
    ws = [w for w in th.windows(tl) if w['bad'] or (isinstance(w['head'].get('sec'), (int, float)) and
          w['t'] - dt.timedelta(seconds=w['head']['sec']) >= a + dt.timedelta(seconds=th.SETTLE_S - 1) and w['t'] <= z and w['head'].get('last') == 0)]
    if len(ws) < 2:
        return [f'{len(ws)} whole windows (wanted 2)'], ''
    why = sorted({p for w in ws for p in th.problems_of(w)})
    n = sum(bool(th.problems_of(w)) for w in ws)
    return ([f'{n} of {len(ws)} windows: ' + '; '.join(why[:4]) + (f' and {len(why) - 4} more' if len(why) > 4 else '')] if why else []), f'{len(ws)} windows'


def read_own(tl, a, z):
    wins, faults = tc.parse([l for _, l in tl])
    stopped = [x for x in faults if x.startswith('SELF CHECK FAILED')]
    faults = [x for x in faults if x not in stopped]
    bad = stopped[:1] or ([] if any('own census: self check passed' in l for _, l in tl) else ['its self check never passed'])
    if faults:
        bad.append(f'{len(faults)} of {len(faults) + len(wins)} windows: ' + '; '.join(sorted({x.split(': ', 1)[-1] for x in faults})[:3]))
    if not wins:
        return bad or ['no window'], ''
    listed = sum(w['rows'][('gbuffer', c)]['listed'] for w in wins for c in range(tc.COLS))
    looks = sum(w['looks']['looks'] for w in wins)
    ours = {k: sum(w['cells'][('gbuffer', q, k)]['why'][0] for w in wins for q in range(tc.COLS)) for k in tc.CLASSES}
    frees = sum(w['events']['frees'] for w in wins if w['block'] == 1)      # block 1 holds the mission restart, the camera's trips are block 2
    bad += [x for x, ok in (('no items in the lists', listed), ('nothing compared', looks), ('no object freed at the mission restart', frees)) if not ok]
    if any(x not in w['events'] for w in wins for x in ('free_other', 'free_inloop')):
        bad.append('no count of objects freed on another thread or inside a loop (an older payload)')
    bad += [f'no {k} among the items that can be ours' for k in ours if not ours[k]]
    return bad, f'{len(wins)} windows, {listed} listed items, {looks} looks, ours {", ".join(f"{v} {k}" for k, v in ours.items())}, {frees} objects freed up to and with the restart'


def findings(key, tl, part):
    """What an instrument saw that is news about DCS, not about the instrument."""
    if key == 'tupd' and part and part[0]:
        ls = [l for t, l in tl if part[0] <= t < (part[2] or dt.datetime.max)]
        hit = [l for l in ls if 'race verdict: HIT' in l]
        return [f'tupd: {hit[-1]}'] + [l for l in ls if 'race sign: ' in l][:1] if hit else []
    if key != 'own' or not part or not part[0]:
        return []
    ls = [l.split('own census no event: ', 1)[1] for t, l in tl if part[0] <= t < (part[2] or dt.datetime.max) and 'own census no event: ' in l]
    n = {}
    for l in ls:
        p = (re.search(r'part=(\w+)', l) or [None, '?'])[1]
        n[p] = n.get(p, 0) + 1
    return ([f'own: changed with no event we hook: {", ".join(f"{v} x {k}" for k, v in n.items())} (lines in the log; the log names only the first ones of a window)'] + ls[:4]) if ls else []


def read_scope(tl, a, z):
    """[Diag] TerrainItemsScope: whole windows only (readout_scope.py); the first one holds the install, the last one is judged."""
    ws, faults = rs.windows([(t, l) for t, l in tl if a <= t <= z])
    ws = [w for w in ws if rs.start_of(w) >= a - dt.timedelta(seconds=1)]
    bad = [f'{len(faults)} broken windows: {faults[0][1]}'] if faults else []
    if len(ws) < 2:
        return bad + [f'{len(ws)} whole windows (wanted 2: the first one holds the install)'], ''
    w = ws[-1]
    if w['self'] != 'instrument=OK':
        bad.append(w['self'])
    bad += limits(w['head'], [('read', 8, None), ('over', 0, 0)]) + limits(w['total'], [('pair_empty', 100, None)])
    return bad, f'{w["head"]["read"]:g} frames read, {w["head"]["lost"]:g} lost, {w["total"]["pair_empty"]:g} empty items seen twice (its size is not judged)'


def read_tcull(tl, a, z):
    ls = [l for _, l in tl]
    f = last(ls, r'tree cull total: v=\d+ .*')
    bad = limits(f, TCULL) if f else ['no total line']
    bad += sorted({f'{m.group(1)} not as assumed' for l in ls for m in [re.search(r'tree cull: (\w+ state) at a tree draw: .*NOT as assumed', l)] if m})
    if any('tree cull: no pass reached the observer' in l for l in ls):
        bad.append('no pass reached it')
    return bad, f'{f.get("tree_frames", 0):g} frames, {f.get("samples", 0):g} samples, {f.get("recognised_pct", 0):g} % recognised (its size is not judged)' if f else ''


def read_tupd(tl, a, z):
    ls = [l for _, l in tl]
    v, r, h, t = (last(ls, rf'terrain update {k}: .*') for k in ('vis', 'ref', 'veh', 'race'))
    if not v or not r or not h or not t:
        return ['no line of ' + ', '.join(k for k, x in (('vis', v), ('ref', r), ('veh', h), ('race', t)) if not x)], ''
    bad = [] if any('terrain update: self check passed' in l for l in ls) else ['its self check did not pass']
    bad += [f'visibility: {x}' for x in limits(v, [('same', '>0', None), ('differ', 0, 0), ('left', 0, 0), ('marked', '>0', None), ('ms', '>0', None)])]
    bad += [f'reference objects: {x}' for x in limits(r, [('same', '>0', None), ('differ', 0, 0), ('left', 0, 0), ('records', '>0', None), ('ms', '>0', None)])]
    bad += [f'vehicles: {x}' for x in limits(h, [('calls', '>0', None), ('differ', 0, 0), ('odd', 0, 0), ('full', 0, 0)])]
    bad += [f'threads: {x}' for x in limits(t, [('in_update', '>0', None), ('unread', 0, 0), ('compared', '>0', None), ('late_checked', '>0', None)])]
    race = [l.split('race verdict: ', 1)[1] for l in ls if 'terrain update race verdict: ' in l]
    if not race:
        bad.append('no race verdict')
    return bad, (f'visibility {v.get("ms", 0):.3f} ms ({v.get("objects", 0):g} objects, {v.get("samples", 0):g} samples); reference objects {r.get("ms", 0):.3f} ms '
                 f'({r.get("pairs", 0):g} pairs, {r.get("records", 0):g} records); vehicles {h.get("ms", 0):.3f} ms, {h.get("repeat_pct", 0):g} % repeats, {h.get("net_ms", 0):.3f} ms net (not judged); race: {race[-1] if race else "?"}')


def read_plean(tl, a, z):
    on = [l for _, l in tl if 'payload lean: PayloadLean=1' in l]
    got = re.findall(r'(hook counts per thread|material check prefetch|G-buffer observer early leave|recorder event calls) on', on[-1]) if on else []
    return ([f'{len(got)} of 4 parts on'] if len(got) != 4 else []), 'four parts on; no counters of its own'


#      key            on line                                             off line                          fault of its own                            reads
KEYS = {
    'ccull': ('[D3D] ComputeCull', r'compute cull: observer on ', r'compute cull: observer off', r'compute cull: a fault', read_ccull),
    'tprefetch': ('[D3D] TerrainPrefetch', r'terrain prefetch: on=1 .*timed=1', r'terrain prefetch: off', r'terrain prefetch: a read failed|terrain span: .*fault=1', read_tprefetch),
    'thold': ('[TerrainHold] On', r'terrain hold: on, measure only', r'terrain hold: off', None, read_thold),
    'plean': ('[D3D] PayloadLean', r'payload lean: PayloadLean=1', r'payload lean: PayloadLean=0', None, read_plean),
    'tcull': ('[D3D] TreeCull', r'tree cull: observer on ', r'tree cull: observer off', r'tree cull: a fault', read_tcull),
    'scope': ('[Diag] TerrainItemsScope', r'terrain scope: on, measure only', r'terrain items: off\s*$', None, read_scope),
    'tupd': ('[Suite] TerrainUpdateCount', r'terrain update: on \(', r'terrain update: off', r'terrain update: self check FAILED', read_tupd),
    'own': ('[OwnCensus] On', r'own census: on, measure only', r'own census: off', None, read_own)}


def parts(marks):
    """{key: (on, off, end)}; None for a mark that is not there. The end of a part is the next mark."""
    out = {}
    for i, (t, lab) in enumerate(marks):
        m = MARK.match(lab)
        if not m:
            continue
        p = out.setdefault(m.group(1), [None, None, None])
        if m.group(2) == 'on':
            p[0] = t
        else:
            p[1], p[2] = t, marks[i + 1][0] if i + 1 < len(marks) else None
    return out


def judge_key(key, tl, dl, part):
    """(verdict, [why], what it read)."""
    name, on_rx, off_rx, fault_rx, reads = KEYS[key]
    a, b, z = part or (None, None, None)
    if a is None:
        return N, ['the flight did not come to it'], ''
    end = z or dt.datetime.max
    seg = [(t, l) for t, l in tl if a <= t < end]
    ls = [l for _, l in seg]
    bad = [l.split(' ', 1)[-1][:160] for l in ls + [l for t, l in dl if a <= t < end] if BAD.search(l) or LATCH.search(l) or (fault_rx and re.search(fault_rx, l))]
    if bad:
        return F, bad[:3], ''
    if b is None or z is None:
        return N, ['the flight ended in its part'], ''
    on = next((t for t, l in seg if re.search(on_rx, l)), None)
    if on is None or on >= b:
        why = next((m.group(1) for l in reversed(ls) for m in [re.search(r'not installed: (.*)', l)] if m), 'no "on" line')
        return D, [f'not installed: {why}'], ''
    left = [l for l in ls if LEFT.search(l)]
    off = next((t for t, l in seg if t >= b and re.search(off_rx, l)), None)
    if off is None:
        return F, ['not uninstalled' + (f': {left[-1].split(" ", 1)[-1]}' if left else ': no "off" line')], ''
    if any('did not leave' in l for l in left):
        return F, [left[-1].split(' ', 1)[-1]], ''
    fps = [float(m.group(1)) for t, l in seg if t > off for m in [PERF.search(l)] if m]
    if not fps or not max(fps) > 1:
        return F, ['no picture after it was switched off'], ''
    bad, what = reads([(t, l) for t, l in seg if t <= off], on, b)
    bad += [l.split(' ', 1)[-1] for l in left if 'a slot was taken' in l][:1]
    return (D, bad, what) if bad else (W, [], what)


def judge(run, keys=None):
    rig = os.path.join(run, 'rig')
    arms = sorted(d for d in (os.listdir(rig) if os.path.isdir(rig) else []) if re.match(r'^keysmoke_k[sc]_\d{4}-\d{4}_(on|off)$', d))
    out = {'keys': {}, 'why': {}, 'read': {}, 'findings': [], 'notes': []}
    if not arms:
        out['verdict'] = 'NO DATA: no start in the round'
        out['keys'] = {k: N for k in keys or []}
        return out
    arm = os.path.join(rig, arms[-1])
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    # dcs.log is in UTC with its own stamp: every line of it is looked at with the flight's local clock
    dl = []
    for l in rb.lines(os.path.join(arm, 'dcs.log')):
        m = re.match(r'(\d{4}-\d\d-\d\d) (\d\d:\d\d:\d\d\.\d+)', l)
        if m and BAD.search(l):
            dl.append((dt.datetime.fromisoformat(f'{m.group(1)}T{m.group(2)}+00:00').astimezone().replace(tzinfo=None), l))
    ps = parts(rb.marks(arm))
    for k in keys or list(ps):
        out['keys'][k], out['why'][k], out['read'][k] = judge_key(k, tl, dl, ps.get(k)) if k in KEYS else (N, ['unknown key'], '')
        out['findings'] += findings(k, tl, ps.get(k))
    x = exitrule.judge(arm, rig=rig, run=run)
    out['exit'] = x['verdict']
    out['notes'] += x['notes']
    err = rb.run_json(arm).get('error')
    if err:
        out['notes'].append(f'the rig: {err}')
    for k, v in out['keys'].items():
        if x['verdict'] == 'kill' and v != F and (ps.get(k) or [None])[0]:
            out['keys'][k] = F
            out['why'][k] = [f'it had been on, and DCS did not end well: {"; ".join(x["kill"])[:160]}'] + out['why'][k]
        elif x['verdict'] == 'unresolved' and v == W:
            out['keys'][k] = N
            out['why'][k] = [f'the exit cannot be read: {"; ".join(x["unresolved"])[:160]}']
    out['verdict'] = 'SMOKE ' + ', '.join(f'{k} {v}' for k, v in out['keys'].items()) if out['keys'] else 'NO DATA: no key in the marks'
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    ap.add_argument('--keys', default='')
    a, _ = ap.parse_known_args()
    r = judge(a.run, [k for k in a.keys.split(',') if k] or None)
    with open(os.path.join(a.run, 'readout-keysmoke.json'), 'w', encoding='utf-8') as fh:
        json.dump(r, fh, indent=1, default=str)
    for k, v in r['keys'].items():
        print(f'{k:<10} {v:<14} {"; ".join(r["why"].get(k, []))}{"  [" + r["read"][k] + "]" if r["read"].get(k) else ""}')
    for x in r['findings']:
        print('FINDING ' + x[:400])
    for n in r['notes']:
        print('  ' + str(n)[:300])
    print(f'VERDICT keysmoke {r["verdict"]}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
