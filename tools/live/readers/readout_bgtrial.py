"""readout_bgtrial.py: did DCS fly while the pilot worked, without taking anything from him (fly-bg-trial.ps1, 2026-12-16)?

  py -3 -I readout_bgtrial.py --run <round>      py -3 -I readout_bgtrial.py --early --arm <run>\\early --item bgtrial

Written before the first flight. PASS only when every row holds; the mode may then be used for the smoke and the soak.
  front    background-front.tsv covers the start from before DCS to after its end, and nothing of ours (DCS, Pimax Play, the rig) was ever in front.
  desktop  run.json: the rig ran on its own desktop; no input step, no front restore.
  menu     the main menu stood free and took the mission with no window in front.
  flying   the hook's "rig autostart: flying", the headset awake and the session FOCUSED.
  drawing  perf lines to the end mark (none older than 30 s; 50 s around the map) and a median of at least 5 fps: DCS does not pause although its
           window is never shown. No floor for a single line: the mission's 20 s on the map can fill one nearly whole (changed after 20261216-1618).
  sound    DCS's own sound was found, muted and put back, and no mute is owed.
  exit     the menu's exit, by the rule of every start.
Report: lowest free RAM, DCS's most memory, frame rates (they say nothing about the package). After the pilot's stop: INVALID, with the seconds DCS took."""
import argparse
import datetime as dt
import json
import os
import re
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb       # noqa: E402
import readout_verify2933 as v33  # noqa: E402

ITEM, ARM = 'bgtrial', 'bg'
PERF_RX = re.compile(r'perf: fps=([\d.]+)')
DESKTOP = 'DcscRigBackground'


def tsv(path):
    ls = [x.rstrip('\r\n').split('\t') for x in rb.lines(path) if x.strip()]
    return [dict(zip(ls[0], x)) for x in ls[1:]] if ls else []


def when(s):
    return rb.naive(s)


def front_row(run, rj):
    r = tsv(os.path.join(run, 'background-front.tsv'))
    if len(r) < 2 or r[-1].get('front') != 'end':
        return 'FAIL', 'no complete record of who was in front'
    if not rj.get('started') or when(r[0]['time']) > when(rj['started']):
        return 'FAIL', 'the record does not cover the start of DCS'
    bad = [x for x in r if x['front'].startswith('ours')]
    if bad:
        return 'FAIL', f"{len(bad)} time(s): " + ', '.join(f"{x['front'][6:]} at {x['time'][11:19]}" for x in bad[:5])
    steam = sum(x['front'] == 'steam' for x in r)
    return 'PASS', f'{len(r) - 1} change(s) of the front, none ours' + (f'; Steam {steam} time(s): his or DCS\'s' if steam else '')


def sound_row(bg):
    m = bg.get('mute') or {}
    return ('PASS' if m.get('found') and m.get('done') and not m.get('bad') else 'FAIL'), str(m.get('said') or 'no record')


def drawing_row(arm, rj):
    mk = rb.marks(arm)
    s = next((t for t, l in mk if l == 'leg 1'), None)
    e = next((t for t, l in mk if l == 'end'), None)
    if not s or not e:
        return 'FAIL', 'the marks "leg 1" and "end" are not both there', []
    p = [(t, float(m.group(1))) for t, x in rb.timed(arm, rb.lines(rb.qvlog(arm))) for m in [PERF_RX.search(x)] if m and s <= t <= e]
    at = [s] + [t for t, _ in p] + [e]
    gap = max((b - a).total_seconds() for a, b in zip(at, at[1:]))
    ok = len(p) >= 10 and gap <= 50 and (e - at[-2]).total_seconds() <= 30 and statistics.median(f for _, f in p) >= 5
    return ('PASS' if ok else 'FAIL'), f'{len(p)} perf lines, longest gap {gap:.0f} s', [f for _, f in p]


def stop_note(arm):
    ls = [x.split(' ', 1) for x in rb.lines(os.path.join(arm, 'live-logs', 'background-stop.txt')) if x.strip()]
    if len(ls) < 2:
        return []
    return [f"{ls[0][1].strip()}; {ls[1][1].strip()} after {(when(ls[1][0]) - when(ls[0][0])).total_seconds():.1f} s"]


def early_check(argv):
    import early
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, need_marks=False)
    return early.finish(probs, info)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(argv)
    arm, _ = v33.find_arm(a.run, ITEM, ARM)
    rows, notes, bad = {}, [], []
    if not arm:
        verdict = 'NO DATA'
    else:
        rj = rb.run_json(arm)
        bg = rj.get('background') or {}
        rows['front'] = front_row(a.run, rj)
        ok = bg.get('desktop') == DESKTOP and not rj.get('frontRestores')
        rows['desktop'] = ('PASS' if ok else 'FAIL', f"desktop '{bg.get('desktop')}', {rj.get('frontRestores')} front restore(s)")
        rows['menu'] = ('PASS' if rj.get('menuUp') and rj.get('menuLoadSent') else 'FAIL', str(rj.get('menuState')))
        l = v33.has(rb.lines(os.path.join(arm, 'dcs.log')), 'DcsQvCull (Main): rig autostart: flying')
        aw = rj.get('awake') or {}
        rows['flying'] = ('PASS' if l and aw.get('ok') else 'FAIL', (v33.short(l) if l else 'no "rig autostart: flying" line') + f"; awake {aw.get('ok')} {aw.get('why') or ''}")
        st, d, fps = drawing_row(arm, rj)
        rows['drawing'] = (st, d)
        rows['sound'] = sound_row(bg)
        rows['exit'], en = v33.exit_row(arm, a.run, a.dcs_logs)
        notes += en + stop_note(arm)
        if fps:
            notes.append(f'frame rate {min(fps):.0f} to {max(fps):.0f}, median {statistics.median(fps):.1f} (DCS rests 20 ms a frame while hidden): says nothing about the package')
        t = tsv(os.path.join(arm, 'live-logs', 'background.tsv'))
        if t:
            num = lambda k: [int(x[k]) for x in t if x.get(k)]   # noqa: E731
            notes.append(f"lowest free RAM {min(num('ramFreeMb'))} MB, DCS at most {max(num('dcsPrivateMb') or [0])} MB of its own")
        bad = [k for k, v in rows.items() if v[0] != 'PASS']
        verdict = v33.outcome(arm, 'FAIL' if bad else 'PASS')
    md = [f'# Read-out bgtrial: {os.path.basename(os.path.normpath(a.run))}', '', f'Written {dt.datetime.now():%Y-%m-%d %H:%M}.', '',
          f'**Verdict: {verdict}**' + (f' (failing: {", ".join(bad)})' if bad else ''), '', '| row | state | detail |', '|---|---|---|']
    md += [f'| {k} | {s} | {str(d).replace("|", "/")} |' for k, (s, d) in rows.items()] + [''] + [f'- {n}' for n in notes] + ['']
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': verdict, 'failing': bad, 'rows': {k: list(v) for k, v in rows.items()}, 'notes': notes}, fh, indent=1)
    print('\n'.join(md))
    print(f'VERDICT {ITEM}: {verdict}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
