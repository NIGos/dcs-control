"""readout_ah64hud.py (2026-12-21, written before any flight): GitHub #64 / Q84, helmet symbols of an AH-64D in a DCS that
started without HUD_MFD_after_DLSS (fly-r12-ah64hud.ps1).

  py -3 -I readout_ah64hud.py --run <round> [--autoexec <autoexec.tsv>]     writes readout-ah64hud.json there; exit 0 with any verdict
  py -3 -I readout_ah64hud.py --early --arm <run>\\early --item ah64hud      the rig's watchdog, 65 s into the mission: 0 go on, 3 stop

Legs: the marks "3X" and "2X" to the next mark, without their first SETTLE s. The module's "symbology:" line counts from the
start of the session, so each leg is the difference of its first and last line. Window = view-frames in which the module
looked for symbols; present = those it handed over. In 0.7.8 present stood at 0 on this path.
PASS   both legs: window at least MIN_WINDOW, present at least SHARE of window, no "pre-DLSS HUD" refusal.
FAIL   a leg with enough windows misses that.
INVALID / NO DATA   DCS did not start with the line off (autoexec.tsv: the file's hash when the last DCS process was first
seen is not the hash of the changed file, or no cockpit behind it), a leg without windows, or presented / application frames
that do not show the leg's multiplier (3X at least 2.9; 2X 1.9 to 2.6). A leg that is not valid never makes a PASS."""
import argparse
import glob
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import early  # noqa: E402
import readout_block1 as rb  # noqa: E402

SETTLE, SHARE, MIN_WINDOW = 10.0, 0.95, 500
SYM = re.compile(r'symbology: (\d+) commits, views present (\d+) \(window (\d+), overflow (\d+)\).*?pre-DLSS HUD (\d+)')
MULT = {'3X': (2.9, 3.5), '2X': (1.9, 2.6)}


def autoexec(path):
    """'' when DCS read the file without the line; else why that is not shown."""
    if not path or not os.path.exists(path):
        return 'no autoexec.tsv'
    off = start = None
    cockpit = False
    for l in open(path, encoding='utf-8', errors='replace'):
        p = l.rstrip('\n').split('\t', 1)
        w = p[1].split(' ') if len(p) == 2 else ['']
        if w[0] == 'off':
            off = w[1]
        elif w[0] == 'dcs-start':
            start, cockpit = w[1], False
        elif w[0] == 'cockpit':
            cockpit = True
            if w[1] != off:
                return 'the file was changed back before the cockpit'
        elif w[0] in ('ERROR', 'NOT') and not cockpit:
            return p[1]
    if not off:
        return 'the line was never switched off'
    if start != off:
        return 'DCS started with another file (%s)' % ('no start seen' if not start else start[:12])
    return '' if cockpit else 'no cockpit seen while the line was off'


def symbology(arm):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    return [(t, [int(m.group(i)) for i in (2, 3, 5)]) for t, l in tl for m in [SYM.search(l)] if m]


def leg(arm, name, sy, ev):
    w = rb.block_windows(rb.marks(arm), r'^(?P<w>%s)$' % name, SETTLE)
    if not w:
        return dict(name=name, state='NO DATA', why='no mark')
    _, _, s, e, _ = w[-1]
    x = [v for t, v in sy if s <= t <= e]
    if len(x) < 2:
        return dict(name=name, state='NO DATA', why='%d symbology lines' % len(x))
    present, window, pre = (x[-1][i] - x[0][i] for i in range(3))
    mult = rb.subs_per_app(ev, [(s, e)])
    r = dict(name=name, present=present, window=window, pre_dlss=pre, share=present / window if window else None, multiplier=mult)
    if mult is None or not MULT[name][0] <= mult <= MULT[name][1]:
        r.update(state='INVALID', why='presented / application frames %s' % ('not in the log' if mult is None else '%.2f' % mult))
    elif window < MIN_WINDOW:
        r.update(state='NO DATA', why='window %d' % window)
    else:
        r.update(state='PASS' if present >= SHARE * window and not pre else 'FAIL', why='')
    return r


def read(arm, ax):
    sy, ev = symbology(arm), rb.present_events(arm)
    legs = [leg(arm, n, sy, ev) for n in ('3X', '2X')]
    why = autoexec(ax)
    txt = '; '.join('%s %s: present %s of %s, pre-DLSS HUD %s, x%s%s' % (
        g['name'], g['state'], g.get('present', '-'), g.get('window', '-'), g.get('pre_dlss', '-'),
        '%.2f' % g['multiplier'] if g.get('multiplier') else '-', ' (%s)' % g['why'] if g['why'] else '') for g in legs)
    st = [g['state'] for g in legs]
    v = 'INVALID (%s)' % why if why else 'FAIL' if 'FAIL' in st else 'PASS' if st == ['PASS', 'PASS'] else \
        'NO DATA' if 'PASS' not in st else 'NOT RESOLVED (one leg only)'
    err = rb.run_json(arm).get('error')
    return dict(arm=arm, legs=legs, autoexec=why or 'DCS started with the line off', error=err, verdict='%s: %s%s' % (v, txt, '; the rig says: %s' % err if err else ''))


def main(argv):
    if '--early' in argv:
        a = early.args([x for x in argv])
        probs, info = early.common(a.arm, a.min_fps, module=True, need_marks=False)
        why = autoexec(os.environ.get('DCSC_AX_LOG', ''))
        (probs if why else info).append('autoexec.cfg: ' + (why or 'DCS started with the line off'))
        sy = symbology(a.arm)
        if not sy or not sy[-1][1][1]:
            probs.append('no view with a symbology window: the helmet is not in the picture')
        else:
            info.append('views present %d of window %d so far' % tuple(sy[-1][1][:2]))
        return early.finish(probs, info)
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    ap.add_argument('--autoexec', default='')
    a = ap.parse_args(argv)
    arms = [a.run] if os.path.exists(os.path.join(a.run, 'marks.tsv')) else \
        [os.path.dirname(p) for p in glob.glob(os.path.join(glob.escape(a.run), 'rig', 'ah64hud_*', 'marks.tsv'))]
    r = read(max(arms, key=os.path.getmtime), a.autoexec or os.path.join(a.run, 'autoexec.tsv')) if arms else dict(verdict='NO DATA: no arm with marks')
    with open(os.path.join(a.run, 'readout-ah64hud.json'), 'w', encoding='utf-8') as fh:
        json.dump(r, fh, indent=1, default=str)
    print(r['verdict'])
    return 0


if __name__ == '__main__':
    sys.exit(early.guarded(main, sys.argv[1:]) if '--early' in sys.argv else main(sys.argv[1:]))
