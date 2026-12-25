"""readout_soak080.py (2026-12-23, written before any flight of it): the closing soak of 0.8 (fly-r12-soak080.ps1). It judges faults, levers and counts; no gain.

  py -3 -I readout_soak080.py --run <round> [--fence 1|0] [--elevated]     writes readout-soak080.md / .json; exit 0 with any verdict
  py -3 -I readout_soak080.py --early --arm <run>\\early --item soak080     the rig's watchdog behind 'parked 1': no culling yet = the start ends (INVALID)
  py -3 -I readout_soak080.py --arm-log <arm folder>          the rows of one start that was flown for something else (a test of this reader)

PASS = every row PASS. FAIL = a row FAIL. NOT COMPLETE = no FAIL, but a row without its data: the soak is then not passed.
crash    DCS flew, one restart came back awake, the engine's log has no hole over 60 s in the parked and low windows, no exception in the engine's log, dcs.log or Cheeky's crash log, clean exit (exitrule.py)
levers   the last word of every part's status line is "on" (tree cull: "culling", "idle" or "waiting"); empty items' last word is not an "off" but the one at the mission's end; all features on in parked 1 and 3;
         (water skip may be "disabled": it is off by default); no refusal (readout_rcsmoke.py's pattern), no "OFF for this session", no "a fault", no "recordings ended"; a "cannot run" of a cull with no "ready" behind it is a FAIL
acts     tree cull cut trees in 'parked 1' and in 'parked 3'; empty items left items out in parked 1, low and parked 3; frame generation made images in each; flow_fence_per_eye in the flown ini as asked
picture  TreeCullCheck: at least 30 compares for each eye, none different, DCS against itself equal; empty items' own compares: at least 10 made, diff, order and end_slots 0, and no "differs" line, but for a call
         that the module did not judge because DCS's own two calls differed (a texture that was still loading, 20261223-0841); the other
         parts' own checks (asub grid, compute cull) without a difference
late     submissions over 2 ms late, % of all, in parked 1, low, parked 2 and 3 together: at most 1.0. Round 20261223-0427, first named as the measure, flew without frame generation and has no such figure. Taken
         instead: the Auto rounds 20261223-0331 (0.01), 20261221-1253 (0.05), 20261222-0755 (0.09) and 20261222-1816 (low over the Eifel with a restart: 0.53, its worst window 0.96). The limit was 0.5 in the
         first draft and was raised before any flight, when the Eifel round was read. Fixed 2X without a fence per eye lies at 4.8 % (20261222-0221), 11.7 (20261223-0142) and 12 to 14 (20261223-0841)
boost    every Razer and SimHaptic process that DCS and the helper saw for 60 s or more has the CPU sets of the common cores that boost.log names, within 60 s of the later of its own start and the helper's
         "DCS found"; or, only in a start without administrator rights, boost.log says it runs as administrator
         (then it must stay as it was). --elevated: the helper has to say "elevated True". Affinity never changes; priority not in the look where the
         CPU sets change (one process may: Razer's browser parts change their own at any time). After DCS: the CPU sets it had before.
         SimHaptic has to come (it starts with the mission); without it NO DATA
Reported only: video memory at the ends of the parked windows, frames a second, repeats, refused pairs."""
import argparse
import datetime as dt
import glob
import json
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_block1 as rb  # noqa: E402
import readout_rcsmoke as rc  # noqa: E402
import readout_verify2933 as v33  # noqa: E402

ITEM = 'soak080'
WIN = ('parked 1', 'low', 'parked 2', 'parked 3')
LATE = 1.0
OFX = re.compile(rb'ms=([\d.]+) tid=\d+ phase=(\w) op=(app_end_frame|submission_timing|presenter_submission|synthesis_busy) result=(-?\d+) dur_us=\d+ a=(\d+) b=(\d+) c=(\d+)')
STATUS = re.compile(r'(chain fast|shader fast|early shaders|water skip|billboard spread|billboard pack|asub grid|compute cull|tree cull) status: (.*)')
DEAD = re.compile(r'OFF for this session|off for this session|: a fault|tree cull: not started|recordings ended|KILLED')
KV = re.compile(r'(\w+)=(-?[\d.]+)')


def windows(arm):
    """{label: (start, end)}: from 15 s behind its mark (a new view) to the next mark."""
    mk = rb.marks(arm)
    return {l: (t + dt.timedelta(seconds=15), mk[i + 1][0]) for i, (t, l) in enumerate(mk[:-1]) if l in WIN}


def within(tl, w):
    return [l for t, l in tl if w and w[0] <= t < w[1]]


def kv(l):
    return {k: float(v) for k, v in KV.findall(l) if v not in ('.', '-')}


def crash(arm, run, tl, dl, W):
    bad = []
    if not v33.has(dl, 'rig autostart: flying'):
        bad.append('DCS did not reach the cockpit')
    legs = rb.run_json(arm).get('legs') or []
    if len(legs) != 1 or not all(x.get('fly') and x.get('awake') for x in legs):
        bad.append('%d restart(s) that came back awake, want 1' % sum(bool(x.get('fly') and x.get('awake')) for x in legs))
    for k in WIN:
        h = rc.hole([t for t, l in tl if 'perf: fps=' in l], *W[k]) if k in W else 'the start did not get there'
        if h:
            bad.append('%s: %s' % (k, h))
    f = [l for l in dl + [l for _, l in tl] if rc.FAULT_RX.search(l)] + rc.cheeky_crash(arm)
    if f:
        bad.append('%d fault line(s): %s' % (len(f), f[0].strip()[:160]))
    e = v33.exit_row(arm, run, os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))[0]
    if e[0] != 'PASS':
        bad.append('exit: ' + e[1])
    return ('FAIL', '; '.join(bad)) if bad else ('PASS', 'one restart, no fault, %s' % e[1])


def levers(arm, tl, W):
    end = next((t for t, l in rb.marks(arm) if l == 'end'), None)
    L = [l for t, l in tl if not end or t <= end]      # behind it DCS closes and the recorders go idle
    bad, last, n18 = [], {}, 0
    for l in L:
        m = STATUS.search(l)
        if m:
            last[m[1]] = m[2].strip()
    for k, v in last.items():
        ok = v == 'disabled' if k == 'water skip' and v != 'on' else v.startswith(('culling', 'idle', 'waiting')) or 'has not settled' in v if k == 'tree cull' else v.startswith(('on', 'stands aside', 'culling', 'waiting')) if k == 'compute cull' else v.startswith('on')
        if not ok:
            bad.append('%s: %s' % (k, v[:110]))
    e = [l.split('empty items lever: ', 1)[1] for l in L if re.search(r'empty items lever: (on,|off|not started)', l)]
    if not e:
        bad.append('empty items: no word')
    elif not (e[-1].startswith('on,') or 'unloaded' in e[-1] or 'closing' in e[-1]):
        bad.append('empty items: ' + e[-1].strip()[:110])
    for k in ('parked 1', 'parked 3'):
        f = [m for l in within(tl, W.get(k)) for m in [re.search(r'features: (\d+) of (\d+) configured on', l)] if m] if k in W else []
        if f and f[-1][1] != f[-1][2]:
            bad.append('%s in %s' % (f[-1][0], k))
        n18 += bool(f)
    x = [l for l in L if DEAD.search(l) or rc.REFUSAL_RX.search(l)]
    if x:
        bad.append('%d line(s): %s' % (len(x), x[0].strip()[:170]))
    for k in ('compute cull lever', 'tree cull lever'):
        n = [i for i, l in enumerate(L) if k + ': cannot run' in l]
        if n and not any(k + ': ready' in l for l in L[n[-1]:]):
            bad.append(L[n[-1]].strip()[:140])
    return ('FAIL', '; '.join(bad)) if bad else ('PASS' if len(last) >= 6 and n18 else 'NO DATA', ', '.join('%s %s' % (k, v.split(':')[0].split(' (')[0][:40]) for k, v in last.items()))


def ofxr(arm, W):
    """{window: counts} of the frame generation log."""
    out = {k: dict(real=0, gen=0, rep=0, refused=0, sent=0, late=0) for k in W}
    L = [(p, t0) for p, t0 in rb.flight_logs(arm) if t0]
    if not L:
        return {}
    p, t0 = L[-1]
    S = sorted(((w[0] - t0).total_seconds() * 1000, (w[1] - t0).total_seconds() * 1000, k) for k, w in W.items())
    s16 = lambda v: sum(v >> x & 0xffff for x in (0, 16, 32, 48))  # noqa: E731
    for raw in open(p, 'rb'):
        m = OFX.search(raw)
        if not m:
            continue
        t = float(m[1])
        k = next((k for a, z, k in S if a <= t < z), None)
        if not k:
            continue
        o, r, c = out[k], int(m[4]), int(m[7])
        if m[3] == b'app_end_frame':
            o['real'] += m[2] == b'B'
        elif m[3] == b'submission_timing' and r == 1:
            o['sent'] += s16(int(m[5]))
            o['late'] += s16(int(m[6]))
        elif m[3] == b'presenter_submission':
            o['gen'] += c == 2
            o['rep'] += c == 0
        elif m[3] == b'synthesis_busy':
            o['refused'] += r == 1
    return out


def acts(arm, tl, W, F, fence):
    bad, none, say = [], [], []
    for k in ('parked 1', 'parked 3'):
        x = [kv(l) for l in within(tl, W.get(k)) if 'tree cull lever window: ' in l]
        cut, fr = sum(v.get('cut_frames', 0) for v in x), sum(v.get('frames', 0) for v in x)
        if not x:
            none.append('no tree cull line in ' + k)
        elif not cut:
            bad.append('no tree culled in %s (gate closed in %.0f of %.0f frames)' % (k, sum(v.get('gate_closed', 0) for v in x), fr))
        else:
            say.append('trees cut in %.0f %% of the frames of %s' % (100 * cut / max(1, fr), k))
    for k in ('parked 1', 'low', 'parked 3'):
        x = [kv(l).get('left_out', 0) for l in within(tl, W.get(k)) if 'empty items skip: run frames=' in l]
        if not x:
            none.append('no empty items line in ' + k)
        elif not max(x):
            bad.append('no empty item left out in ' + k)
        else:
            say.append('empty items left out in %s: %.0f a frame' % (k, statistics.median(x)))
        if not F.get(k, {}).get('gen'):
            (bad if F.get(k, {}).get('real') else none).append('no generated image in ' + k)
    ini = glob.glob(os.path.join(glob.escape(arm), 'live', 'ofxr', 'ofxr_bridge.ini'))
    if fence is not None:
        m = re.search(r'(?m)^\s*flow_fence_per_eye=(\d)', rb.decode_bom(open(ini[0], 'rb').read())) if ini else None
        v = int(m[1]) if m else 0
        if not ini:
            none.append('no flown ofxr_bridge.ini')
        elif v != fence:
            bad.append('flow_fence_per_eye=%d, want %d' % (v, fence))
        else:
            say.append('flow_fence_per_eye=%d' % v)
    return ('FAIL' if bad else 'NO DATA' if none else 'PASS'), '; '.join(bad + none + say)


def picture(tl):
    bad, none = [], []
    T = [kv(l) for _, l in tl if 'tree cull lever window: ' in l]
    s = lambda k: sum(v.get(k, 0) for v in T)  # noqa: E731
    if s('check_bad') or s('control_bad'):
        bad.append('trees: %.0f compares differ, %.0f of DCS against itself' % (s('check_bad'), s('control_bad')))
    if min(s('checks_l'), s('checks_r')) < 30:
        none.append('trees: only %.0f / %.0f compares' % (s('checks_l'), s('checks_r')))
    E = [kv(l) for _, l in tl if 'empty items skip: check phase=' in l and ' diff=' in l]
    d = [v for v in E if v.get('diff') or v.get('order') or v.get('end_slots')]
    call = lambda l: re.search(r'call=(\d+)', l)[1]  # noqa: E731
    own = [(t, call(l)) for t, l in tl if 'empty items skip: not judged ' in l and "DCS's own" in l and 'differ' in l]
    x = [l for t, l in tl if 'empty items skip: differs ' in l and not any(c == call(l) and abs((t - u).total_seconds()) < 1 for u, c in own)]
    if d or x:
        bad.append('empty items: %d of %d compares differ, %d "differs" line(s)' % (len(d), len(E), len(x)))
    if len(E) < 10:
        none.append('empty items: only %d compares' % len(E))
    for k, keys in (('asub grid: ', ('failures', 'bound-mismatch')), ('compute cull lever window: ', ('check_bad', 'control_bad'))):
        n = sum(int(m[1]) for _, l in tl if k in l for q in keys for m in [re.search(r'\b%s=(\d+)' % re.escape(q), l)] if m)
        if n:
            bad.append('%s%d' % (k, n))
    return ('FAIL' if bad else 'NO DATA' if none else 'PASS'), '; '.join(bad + none) or 'trees %.0f / %.0f compares, empty items %d, none different' % (s('checks_l'), s('checks_r'), len(E))


def late(F):
    n, l = sum(x['sent'] for x in F.values()), sum(x['late'] for x in F.values())
    if len(F) < len(WIN) or not all(x['sent'] for x in F.values()):
        return 'NO DATA', 'frame generation log: windows %s' % ', '.join(k for k, x in F.items() if x['sent'])
    return ('PASS' if 100 * l / n <= LATE else 'FAIL'), '%.2f %% of %d (limit %.1f); %s' % (100 * l / n, n, LATE, ', '.join('%s %.2f' % (k, 100 * x['late'] / x['sent']) for k, x in F.items()))


def boost(tsv, log, elevated=False):
    """The table of boost-watch.ps1 against the helper's own log."""
    if not os.path.exists(tsv) or not os.path.exists(log):
        return 'NO DATA', 'boost-watch.tsv or boost.log is missing'
    ls = open(tsv, encoding='utf-8-sig').read().splitlines()
    ids = dict(x.split('=') for x in ls[0].split('\t')[1].split())
    rows = [l.split('\t') for l in ls[2:] if l.count('\t') >= 7]
    T = lambda s: dt.datetime.fromisoformat(s)  # noqa: E731
    on = [T(r[0]) for r in rows if r[1] == '1']
    if not on:
        return 'NO DATA', 'DCS was never seen'
    B = [(dt.datetime.strptime(l[:19], '%Y-%m-%d %H:%M:%S'), l[20:]) for l in open(log, encoding='utf-8-sig') if re.match(r'\d{4}-\d\d-\d\d \d\d:', l)]
    B = [(t, l) for t, l in B if on[0] - dt.timedelta(seconds=30) <= t]
    found = next((t for t, l in B if 'DCS found (PID' in l), None)
    m = next((m for _, l in B for m in [re.search(r'go to logical CPUs ([\d,]+), priority unchanged', l)] if m), None)
    if not found or not m:
        return 'FAIL', 'the helper %s' % ('did not find DCS' if not found else 'names no common cores for the other programs')
    said = next((l for _, l in B if 'Boost helper started' in l), '')
    if elevated and 'elevated True' not in said:
        return 'FAIL', 'the helper did not run with administrator rights'
    want = ','.join(sorted((ids[x] for x in m[1].split(',')), key=int))
    left = {(n, int(p)): w for _, l in B for n, p, w in re.findall(r'(\S[^()]*?) \(PID (\d+)\) stays where it is: (.*)', l)}
    P = {}
    for r in rows:
        if r[2] != '0' and r[3] != '0':
            P.setdefault((r[4], int(r[2]), r[3]), []).append((T(r[0]), r[1] == '1', r[5], r[6], r[7]))
    # The helper puts back about half a minute after DCS has gone: a look before that, or at a program that closed with DCS (SimHaptic), says nothing.
    back = next((t for t, l in reversed(B) if re.match(r'Restored \d+ of', l)), None)
    bad, moved, stay, prio = [], {}, [], []
    if not back or back < on[-1]:
        bad.append('the helper did not say that it put the programs back')
        back = on[-1]
    for (n, pid, _), X in P.items():
        name = '%s (%d)' % (n, pid)
        first = max(X[0][0], found)
        fly = [x for x in X if x[1] and x[0] >= first]
        if len({x[4] for x in X}) > 1:
            bad.append(name + ': affinity changed')
        prio += [name + ' %s to %s' % (x[3], y[3]) for x, y in zip(X, X[1:]) if x[2] != y[2] and x[3] != y[3]]
        if not fly or (fly[-1][0] - first).total_seconds() < 60:
            continue
        late_ = [x for x in fly if (x[0] - first).total_seconds() > 60]
        if not elevated and any('administrator' in w for (a, b), w in left.items() if b == pid and a == n):
            stay.append(name)
            if any(x[2] != X[0][2] for x in X):
                bad.append(name + ': left alone by its word, but its CPU sets changed')
        elif not late_ or any(x[2] != want for x in late_):
            bad.append('%s: CPU sets "%s", want "%s"%s' % (name, late_[-1][2] if late_ else '?', want, '; ' + left[n, pid] if (n, pid) in left else ''))
        else:
            moved[n] = moved.get(n, 0) + 1
        before = X[0][2] if X[0][0] < found else ''
        after = [x for x in X if x[0] > on[-1] and x[0] >= back]
        if after and after[-1][2] != before:
            bad.append('%s: not put back: "%s"' % (name, after[-1][2]))
    if len(prio) > 1:
        bad.append('priority changed with the move: ' + ', '.join(prio))
    if not any(T(r[0]) > on[-1] for r in rows):
        bad.append('no look after DCS closed')
    say = 'moved %d (%s)%s' % (sum(moved.values()), ', '.join('%s %d' % x for x in moved.items()), '; left alone, runs as administrator: ' + ', '.join(stay) if stay else '')
    if bad:
        return 'FAIL', '; '.join(bad[:6]) + '; ' + say
    if not any(k[0] == 'SimHaptic' for k in P):
        return 'NO DATA', 'SimHaptic never came; ' + say
    return ('PASS', say + ', put back') if moved else ('NO DATA', say)


def read(arm, run, fence, elevated=False):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    dl = rb.lines(os.path.join(arm, 'dcs.log'))
    W = windows(arm)
    F = ofxr(arm, W)
    rows = dict(crash=crash(arm, run, tl, dl, W), levers=levers(arm, tl, W), acts=acts(arm, tl, W, F, fence), picture=picture(tl), late=late(F),
                boost=boost(os.path.join(run, 'boost-watch.tsv'), os.path.join(run, 'boost.log'), elevated))
    note = []
    for k, w in W.items():
        fps = [float(m[1]) for l in within(tl, w) for m in [rc.PERF_RX.search(l)] if m]
        vr = [m[1] for l in within(tl, w) for m in [re.search(r'vram: DCS uses (\d+) of', l)] if m]
        x = F.get(k) or {}
        note.append('%s: %.1f real frames a second, video memory %s to %s MB, repeats %.1f and refused %.2f per 100 real frames' % (
            k, statistics.median(fps) if fps else 0, vr[0] if vr else '?', vr[-1] if vr else '?', 100 * x.get('rep', 0) / max(1, x.get('real', 0)), 100 * x.get('refused', 0) / max(1, x.get('real', 0))))
    return rows, note


def main():
    p = argparse.ArgumentParser()
    for a in ('--run', '--arm', '--item', '--arm-log'):
        p.add_argument(a, default='')
    p.add_argument('--fence', type=int, default=None)
    p.add_argument('--early', action='store_true')
    p.add_argument('--elevated', action='store_true')
    a, _ = p.parse_known_args()
    if a.early:
        import early
        probs, info = early.common(a.arm, None, module=True, need_marks=False)
        L = rb.lines(rb.qvlog(a.arm))
        n = sum(kv(l).get('cut_frames', 0) for l in L if 'tree cull lever window: ' in l)
        (info if n else probs).append('trees culled in %.0f frames%s' % (n, '' if n else ' (%s)' % next((l.strip()[:120] for l in reversed(L) if 'tree cull' in l), 'no line of it')))
        return early.finish(probs, info)
    if a.arm_log:
        rows, note = read(a.arm_log, os.path.dirname(os.path.dirname(a.arm_log)), a.fence)
        print('\n'.join('%s %s: %s' % (k, *v) for k, v in rows.items()), '\n'.join(note), sep='\n')
        return 0
    D = sorted(glob.glob(os.path.join(glob.escape(a.run), 'rig', ITEM + '_soak_*')))
    rows, note = read(D[-1], a.run, a.fence, a.elevated) if D else ({'crash': ('NO DATA', 'no start')}, [])
    v = 'FAIL' if any(x[0] == 'FAIL' for x in rows.values()) else 'PASS' if all(x[0] == 'PASS' for x in rows.values()) else 'NOT COMPLETE'
    o = ['# Closing soak of 0.8: ' + v, '', '| row | result | what the logs say |', '|---|---|---|'] + ['| %s | %s | %s |' % (k, s, w.replace('|', '/')) for k, (s, w) in rows.items()] + [''] + ['- ' + n for n in note]
    json.dump(dict(verdict=v + ': ' + ', '.join('%s %s' % (k, x[0]) for k, x in rows.items()), rows=rows, notes=note), open(os.path.join(a.run, 'readout-soak080.json'), 'w', encoding='utf-8'), indent=1)
    open(os.path.join(a.run, 'readout-soak080.md'), 'w', encoding='utf-8').write('\n'.join(o) + '\n')
    print('\n'.join(o))
    return 0


if __name__ == '__main__':
    sys.exit(main())
