"""In-flight early checks (r9c, 2026-12-09, pilot: "no long flights that end with no result"). Shared by every reader's --early
mode and by readout_smoke.py. Read only; standard library; readout_block1.py (rb) and readout_block2.py (rb2) helpers.

The rig's 'watchdog' action (run-scenario-fgdiag.ps1) runs, ~2-3 min into a start (after the A/A or the first ABBA pair):
  py -3 -I <reader>.py --early --arm <run>\\early --item <item> [--arm-name <arm>] [--min-fps N]
<run>\\early is a SNAPSHOT of the start so far: the live DcsQvCull.log / dcs.log / Cheeky logs / OFXR flight logs, the run
folder's small files (marks.tsv, foreground.tsv, run.json, cheeky-ini-flown.ini, ...) and one extra mark "early-now" at the
snapshot time, which closes the block that was running (its window ends there). The captures stay in <run>\\tap (parent).
Output: one line "EARLY OK: <what was checked>" (exit 0) or "EARLY ABORT: <reason>; <reason>" (exit 3). The rig aborts the
start on exit 3 (DCS closed cleanly, run.json error "watchdog ABORT (INVALID): <reasons>"), the playlist goes on with the next
item, and the reader's verdict of that start is "INVALID (watchdog: ...)" (readout_block1.aborted_status). Any other exit
(a reader error) does NOT abort: the start goes on and the error is noted.
Only INVALID-class causes abort (the lever inert or not switched, the key change not seen, log lines missing, FLY not
reached, fps under the item's validity floor, the cadence wrong for the arm, a capture missing); never a measured result.
"""
import argparse, datetime as dt, glob, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402

EXIT_OK, EXIT_ABORT = 0, 3
NOW_LABEL = 'early-now'
LOG_STALE_S = 30.0          # the newest perf line must be at most this old at the snapshot: the module log is being written
MIN_FPS_DEFAULT = 16.0      # under it the headset display slept (DCS ~13 fps, unattended-vr-headset-awake); items raise it (issue34: 0.9 x 90)
FLY_RX = re.compile(r'WWT \(Main\): (?!Wwt export|Export )\S+|rig autostart: flying|WORLD \(Main\): ModelTimeQuantizer: ANTIFREEZE ENABLED')   # 2026-12-09: WWT is a third-party export line (absent at 17:46); ANTIFREEZE is DCS's own first model-time line
PERF_RX = re.compile(r'perf: fps=([\d.]+)')


def args(argv, extra=None):
    ap = argparse.ArgumentParser(description='early (in-flight) check')
    ap.add_argument('--early', action='store_true')
    ap.add_argument('--arm', required=True, help='the snapshot folder (<run>\\early)')
    ap.add_argument('--item', required=True)
    ap.add_argument('--arm-name', default='')
    ap.add_argument('--min-fps', type=float, default=None)
    ap.add_argument('--plan', default='')
    if extra:
        extra(ap)
    return ap.parse_args(argv)


def now_of(arm):
    """The snapshot time: the "early-now" mark (else the newest mark)."""
    mk = rb.marks(arm)
    t = [x for x, lab in mk if lab == NOW_LABEL]
    return t[-1] if t else (mk[-1][0] if mk else None)


def run_dir(arm):
    """The real run folder (captures in <run>\\tap): the snapshot's parent when the snapshot is <run>\\early."""
    return os.path.dirname(os.path.normpath(arm)) if os.path.basename(os.path.normpath(arm)).lower() == 'early' else arm


def fly_reached(arm):
    for p in (os.path.join(arm, 'dcs.log'), rb.qvlog(arm)):
        if any(FLY_RX.search(l) for l in rb.lines(p)):
            return True
    return False


def perf_fps(tl, s=None, e=None):
    return [(t, float(m.group(1))) for t, l in tl for m in [PERF_RX.search(l)] if m and (s is None or t >= s) and (e is None or t <= e)]


def first_mark(arm, rx=r'^(aa|block|win|cell|wblock|exact|smoke) '):
    mk = [(t, lab) for t, lab in rb.marks(arm) if lab != NOW_LABEL]
    m = [t for t, lab in mk if re.match(rx, lab + ' ')]
    return m[0] if m else (mk[0][0] if mk else None)


def menu_start(arm):
    """(problems, info) of a start from DCS's main menu (run.json menuStart, 2026-12-16): the menu stood free, then the mission was asked for, and it
    really came from there: no --mission on DCS's command line, the menu's load line before the first loadMission. Other starts: nothing."""
    rj = rb.run_json(arm)
    if not rj.get('menuStart'):
        return [], []
    probs = [] if rj.get('menuUp') and rj.get('menuLoadSent') else ['menu start: run.json has no time for the menu or for the load']
    ls = rb.lines(os.path.join(arm, 'dcs.log'))
    if any('Command line: ' in l and '--mission' in l for l in ls):
        probs.append('menu start: DCS was started with --mission')
    ask = next((i for i, l in enumerate(ls) if 'rig menu: load ' in l), None)
    got = next((i for i, l in enumerate(ls) if 'Dispatcher (Main): loadMission ' in l), None)
    if ask is None or got is None or got < ask:
        probs.append('menu start: the first mission in dcs.log was not loaded from the menu')
    return probs, [] if probs else ['the first mission came from the main menu']


def common(arm, min_fps=None, module=True, need_marks=True):
    """(problems, info) every start shares: FLY reached, measurement marks, the module log written, fps over the floor."""
    probs, info = menu_start(arm)
    rj = rb.run_json(arm)
    if (rj.get('d3d12core') or {}).get('outside'):
        info.append(f"D3D12Core.dll at {rj['d3d12core'].get('base')}, outside 7FF: {rj['d3d12core'].get('action')}")
    if rj.get('startBefore'):
        info.append(f"the rig's second try: {rj['startBefore'].get('run')} was an {rj['startBefore'].get('error')}")
    floor = MIN_FPS_DEFAULT if min_fps is None else min_fps
    if rj.get('background'):
        floor = 0.0     # a hidden DCS rests 20 ms after every frame: its frame rate says nothing about the headset (20261216-1618)
    if not fly_reached(arm):
        probs.append('FLY not reached (no aircraft line, no ANTIFREEZE model-time line in dcs.log, no "rig autostart: flying" line)')
    now = now_of(arm)
    t0 = first_mark(arm)
    if need_marks and t0 is None:
        probs.append('no measurement mark in marks.tsv: the schedule did not run')
    if not module:
        return probs, info
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    p = perf_fps(tl)
    if not p:
        probs.append('no "perf:" line in DcsQvCull.log: the module log is not being written')
        return probs, info
    if now and (now - p[-1][0]).total_seconds() > LOG_STALE_S:
        probs.append(f'the newest perf line is {(now - p[-1][0]).total_seconds():.0f} s old at the snapshot (> {LOG_STALE_S:.0f} s): the module log stopped')
    since = [f for t, f in p if t0 is None or t >= t0]
    if since:
        med = statistics.median(since)
        info.append(f'fps median {med:.1f} over {len(since)} perf lines since the first mark (floor {floor:g})')
        if med < floor:
            probs.append(f'fps median {med:.1f} under the item\'s validity floor {floor:g}')
    return probs, info


MIN_WIN_S = 15.0            # a window cut by the snapshot shorter than this (after the settle) is not judged yet


def blocks_so_far(arm, rx, settle, min_sec=MIN_WIN_S):
    """[(word, start, end, mark)] of the windows closed by the snapshot (the running one ends at "early-now"); windows
    shorter than min_sec after the settle are left out (too short for a 10 s log line)."""
    return [(w, s, e, m) for _, w, s, e, m in rb.block_windows(rb.marks(arm), rx, settle) if (e - s).total_seconds() >= min_sec]


def finish(probs, info, out=None):
    out = out or sys.stdout
    if probs:
        out.write('EARLY ABORT: ' + '; '.join(probs) + '\n')
        return EXIT_ABORT
    out.write('EARLY OK: ' + ('; '.join(info) if info else 'nothing wrong so far') + '\n')
    return EXIT_OK


def guarded(fn, argv):
    """Run an early check; a reader error is printed and returns 4 (the rig does not abort on it)."""
    try:
        return fn(argv)
    except Exception as e:  # a broken check must never abort a flight
        sys.stdout.write(f'EARLY ERROR (no abort): {type(e).__name__}: {e}\n')
        return 4
