"""readout_owner_symbols.py (2026-12-23): a normal flight, logs only (no captures, no rig marks), after DCS has closed. GitHub #79.

  py -3 -I readout_owner_symbols.py [--engine <DcsQvCull.log>] [--fg <ofxr-bridge-flight-*.log>]      --selftest

Without paths: the engine log in Saved Games and the newest frame generation log under %LOCALAPPDATA%\\DcsControl.
Every aircraft's stretch of the engine log is told apart. The engine writes its counters every 30 s and one line per search:
  "a helmet indicator tints the view: N element(s) left in the image"   N > 0: an overlay found; N = 0: searched, nothing taken
F-4E / F-14  FOUND      at least one line with N > 0, or the found counter rose
             NOT FOUND  neither. The log cannot tell "the module missed it" from "the visor was up or its tint effect off": then the
                        owner's own word on what he saw decides (DCS option Tinted Visor Effect, or its key, and the visor down)
AH-64D       TAKEN OUT  an overlay was "found" there: helmet symbols left in the image, wrong
             OK         none found, and symbols handed over in at least 95 % of the views DCS drew them in, at least 500 of these
             MISSING    none found, fewer views;   OPEN  under 500 views (symbols off, or under a minute)
             Views DCS drew them in = the smaller of views with a window and runs of symbol draws. The window alone is not enough: it stays when
             DCS draws none (corrected on the owner's flight of 23 Dec 18:49: 1762 runs, 1762 views handed over, 2423 windows).
'helmet elements learnt 0' with 0 searches on the F-4E or F-14: nothing of the helmet kind changed the picture, so no tint was drawn
Frame generation (every 10 s, cockpit_mask result=20): views whose symbols it took out and put back / left as they were.
It says nothing of how the picture looked. Counters start anew when the engine module is loaded again: then the drop is left out."""
import argparse
import datetime as dt
import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no verdict on a background flight)

TS = re.compile(r'^(\d\d):(\d\d):(\d\d\.\d+) ')
AC = re.compile(r'cockpit space: .*aircraft ([^)]+)\)|ownship stage 2: locked (\S+?)\.edm')
SY = re.compile(r'symbology: (\d+) commits, views present (\d+) \(window (\d+), .*?type runs (\d+), .*?/ helmet (\d+)')
VE = re.compile(r'scene overlays \(#79\): searches (\d+), found (\d+), runs left in the image (\d+), over symbols (\d+), taken back (\d+)')
EV = re.compile(r'a helmet indicator tints the view: (\d+) element')
OX = re.compile(r'ms=([\d.]+) .*op=cockpit_mask result=20 \S+ a=(\d+) b=(\d+)')
FN = re.compile(r'ofxr-bridge-flight-(\d{8})-(\d{6})-')
DAY = 86400.0


def kind(name):
    n = re.sub(r'[^a-z0-9]', '', name.lower())
    return 'AH-64D' if 'ah64' in n else 'F-16' if 'f16' in n else 'F-4E' if 'f4e' in n else 'F-14' if 'f14' in n else None if n in ('', 'unknown') else name


def stretches(lines):
    """[{ac, start, end, sy, ve, ev}] in seconds of the log's first day."""
    out, last, add = [], None, 0.0
    for l in lines:
        m = TS.match(l)
        if not m:
            continue
        t = int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3]) + add
        if last is not None and t < last - DAY / 2:
            add += DAY
            t += DAY
        last = t
        a = AC.search(l)
        k = kind(a[1] or a[2]) if a else None
        if k and (not out or out[-1]['ac'] != k):
            out.append(dict(ac=k, start=t, end=t, sy=[], ve=[], ev=[]))
        if not out:
            continue
        s = out[-1]
        s['end'] = t
        for key, rx in (('sy', SY), ('ve', VE), ('ev', EV)):
            m = rx.search(l)
            if m:
                s[key].append((t,) + tuple(int(x) for x in m.groups()))
    return out


def rise(rows, i):
    """The counter's growth from the stretch's first line to its last; a drop (module loaded again) counts from 0."""
    return sum(b[i] - a[i] if b[i] >= a[i] else b[i] for a, b in zip(rows, rows[1:]))


def fg_views(rows, s):
    r = [x for x in rows if s['start'] + 10 <= x[0] <= s['end']]     # a line tells of the 10 s before it
    return (sum(x[1] for x in r), sum(x[2] for x in r)) if r else None


def judge(s, fg):
    hit = [e for e in s['ev'] if e[1] > 0]
    found = max(sum(e[1] for e in hit), rise(s['ve'], 2))
    sec, seen, win = s['end'] - s['start'], rise(s['sy'], 2), min(rise(s['sy'], 3), rise(s['sy'], 4))
    left = rise(s['ve'], 3)
    say = '%.0f s; overlays found %d (searches %d, first at %s), left in the image %d times, over symbols %d, taken back %d; symbols handed over in %d views, drawn in at most %d; helmet elements learnt %d' % (
        sec, found, max(len(s['ev']), rise(s['ve'], 1)), clock(hit[0][0]) if hit else '-', left, rise(s['ve'], 4), rise(s['ve'], 5), seen, win, rise(s['sy'], 5))
    if fg:
        say += '; frame generation put symbols back in %d views, left %d as they were' % fg
    if s['ac'] == 'AH-64D':
        v = 'TAKEN OUT' if found else 'OPEN' if win < 500 else 'OK' if seen >= .95 * win else 'MISSING'
    elif s['ac'] in ('F-4E', 'F-14'):
        v = 'FOUND' if found else 'NOT FOUND' if s['ve'] else 'OPEN'
    else:
        v = 'told only'
    return v, say


def clock(t):
    t = t % DAY
    return '%02d:%02d:%02d' % (t // 3600, t % 3600 // 60, t % 60)


def fg_rows(path, first):
    """[(second on the engine log's clock, put back, left)]; first = the engine log's first second."""
    m = FN.search(os.path.basename(path))
    if not m:
        return []
    h = m[2]
    t0 = int(h[:2]) * 3600 + int(h[2:4]) * 60 + int(h[4:])
    if t0 < first - DAY / 2:
        t0 += DAY
    elif t0 > first + DAY / 2:
        t0 -= DAY
    with open(path, encoding='utf-8', errors='replace') as f:
        return [(t0 + float(m[1]) / 1000, int(m[2]), int(m[3])) for l in f if 'op=cockpit_mask' in l for m in [OX.search(l)] if m]


def report(engine, fg):
    with open(engine, encoding='utf-8', errors='replace') as f:
        S = stretches(f)
    print('engine log: %s, last written %s' % (os.path.basename(engine), dt.datetime.fromtimestamp(os.path.getmtime(engine)).strftime('%d %b %H:%M')))
    if not S:
        print('OPEN: no aircraft in the log')
        return
    rows = fg_rows(fg, S[0]['start']) if fg else []
    print('frame generation log: ' + (os.path.basename(fg) if fg else 'none found'))
    for s in S:
        v, say = judge(s, fg_views(rows, s))
        print('%-9s %s  %s to %s: %s' % (v, s['ac'], clock(s['start']), clock(s['end']), say))
    for k in ('F-4E', 'AH-64D'):
        if not any(s['ac'] == k for s in S):
            print('OPEN      %s  not flown in this log' % k)


def selftest():
    def sy(t, c, p, w):
        return '%s cockpit mask: symbology: %d commits, views present %d (window %d, overflow 0), alpha valid 0 / not 0; type runs %d, scans 1, learnt rectangle 0 / helmet 0, edge' % (t, c, p, w + 300, w)

    def ve(t, s, f, r):
        return '%s cockpit mask: x; scene overlays (#79): searches %d, found %d, runs left in the image %d, over symbols 0, taken back 0; y' % (t, s, f, r)
    f4 = ['23:58:00.000 audio: cockpit space: Normal (generic auto, aircraft unknown)', '23:58:01.000 audio: cockpit space: Normal (framed auto, aircraft F-4E-45MC)', ve('23:58:30.000', 0, 0, 0)]
    hit = ['23:58:40.000 symbology: a helmet indicator tints the view: 1 element(s) left in the image, 3 asked in 9 frames (GitHub #79)', ve('23:59:00.000', 1, 1, 80)]
    ah = ['00:00:01.000 cockpit ipd: ownship stage 2: locked ah-64d_bl2.edm; passes moved 0', sy('00:00:30.000', 0, 100, 100), ve('00:00:30.000', 1, 1, 80), sy('00:01:00.000', 0, 1100, 1100), ve('00:01:00.000', 1, 1, 80)]
    got = [(s['ac'],) + judge(s, None) for s in stretches(f4 + hit + ah)]
    assert [g[:2] for g in got] == [('F-4E', 'FOUND'), ('AH-64D', 'OK')], got
    assert judge(stretches(f4 + [ve('23:59:00.000', 0, 0, 0)])[0], None)[0] == 'NOT FOUND'
    wrong = ['00:00:40.000 symbology: a helmet indicator tints the view: 2 element(s) left in the image, 3 asked in 9 frames (GitHub #79)']
    assert judge(stretches(ah[:3] + wrong + ah[3:])[0], None)[0] == 'TAKEN OUT'
    assert judge(stretches(ah[:3])[0], None)[0] == 'OPEN'
    assert judge(stretches(ah[:3] + [sy('00:01:00.000', 0, 600, 1100)])[0], None)[0] == 'MISSING'
    assert rise([(0, 5), (0, 9), (0, 2)], 1) == 6
    print('selftest ok')
    return 0


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--engine', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Scripts', 'DcsQvCull', 'DcsQvCull.log'))
    p.add_argument('--fg', default='')
    p.add_argument('--selftest', action='store_true')
    a = p.parse_args()
    if a.selftest:
        return selftest()
    if not a.fg:
        L = glob.glob(os.path.join(os.environ.get('LOCALAPPDATA', ''), 'DcsControl', '**', 'ofxr-bridge-flight-*.log'), recursive=True)
        L = [x for x in L if abs(os.path.getmtime(x) - os.path.getmtime(a.engine)) < 3600]      # of the same flight, not an older one
        a.fg = max(L, key=os.path.getmtime) if L else ''
    report(a.engine, a.fg)
    return 0


if __name__ == '__main__':
    sys.exit(main())
