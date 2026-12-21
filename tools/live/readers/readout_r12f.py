"""readout_r12f.py: read-out of the three parts added to the 0.7.7 queue on 2026-12-13 (r12f prep): srvnight, defprofile,
fgkeys. Each part's log rule IS its spec (live\\specs\\<item>.json), judged by readout_logcheck.py (tools\\live\\readers of
r12/integ, imported unchanged); this reader adds the rows a log assertion cannot express and gives one verdict.

  py -3 -I readout_r12f.py --item srvnight|defprofile|fgkeys --run <round> [--repo <checkout>] [--spec <file>]
  py -3 -I readout_r12f.py --sha [--repo <checkout>]      (sha16 of this reader and of the three specs, for the record)

Writes <round>\\readout-<item>.md / .json ({"item", "verdict", "spec", "spec_sha16", "logcheck", "extra"}). Exit 0 for any
verdict, 2 on bad arguments or a bad spec.

PRE-REGISTERED (written 2026-12-13 evening, before any flight of the three items; not to be changed after a flight;
amendments only as dated paragraphs written before the flight they apply to):

Arm folder: <round>\\rig\\<item>_<arm>_<MMdd-HHmm>_<on|off> (arms: srvnight 'srn', defprofile 'def', fgkeys 'fgk'); the
newest folder of the item is read.
Rows (every one counted unless marked REPORT):
  logcheck   the spec's verdict by readout_logcheck.evaluate (preconditions not met -> NO DATA; any counted assertion FAIL
             -> FAIL; any counted NO DATA -> NO DATA; else PASS). The spec's sha16 is printed in the read-out.
  exit       readout_verify2933.exit_row: the rig's errors for the arm and exitrule (clean / report = PASS).
  srvnight only:
  fg_windows OFXR keeps generating through the flight, kill-switch windows included. Windows = the rig's marks
             'night 1', 'verify 1', 'pre kill', 'engine off', 'engine on', 'verify 2', 'verify 3 ext', 'night end' (each
             from its mark to the next mark of marks.tsv); OFXR records timed as the flight log's file-name stamp + ms
             (readout_block1.flight_t0). PASS when every window that exists has >= FG_MIN_RATE (5) 'op=synthesis_pair
             result=0' records per second and the windows 'engine off' and 'engine on' both exist; FAIL when one window
             is under the rate; NO DATA when the OFXR flight log, marks.tsv or the two kill windows are missing.
  rearm      every part whose status line (part_status.h '<part> status: <value>') went 'disabled' between the module's
             'hotkey: engine optimizations OFF' and '... ON' lines reports 'on' or 'partial' again within REARM_S (30) s
             after the ON line. FAIL names the parts that did not; no part going 'disabled' -> REPORT only (not counted).
VERDICT: PASS only when every counted row is PASS; FAIL when any counted row is FAIL; else NO DATA.

AMENDMENT 2026-12-14 evening (round 20261214-1802; labelled): a FAIL of a start without run.json whose steps.log has no "DCS started pid" = NOT FLOWN.
"""
import argparse
import datetime as dt
import hashlib
import json
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
REPO_DEFAULT = r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ'
ITEMS = {'srvnight': 'srn', 'defprofile': 'def', 'fgkeys': 'fgk'}
FG_WINDOWS = ['night 1', 'verify 1', 'pre kill', 'engine off', 'engine on', 'verify 2', 'verify 3 ext', 'night end']
FG_MIN_RATE = 5.0
REARM_S = 30.0
PAIR_RX = re.compile(r'^seq=\d+ ms=([\d.]+) .*?op=synthesis_pair result=0 ')
STATUS_RX = re.compile(r'^(\d\d:\d\d:\d\d\.\d+) (.+?) status: (\S+)')
HOTKEY_RX = re.compile(r'^(\d\d:\d\d:\d\d\.\d+) hotkey: engine optimizations (OFF|ON)\s*$')
ARM_RX = re.compile(r'^(?P<item>[a-z0-9]+)_(?P<arm>[a-z0-9]+)_(?P<stamp>\d{4}-\d{4})_(?:on|off)$')


def load_logcheck(repo):
    for d in (HERE, os.path.join(repo, 'tools', 'live', 'readers')):
        if os.path.exists(os.path.join(d, 'readout_logcheck.py')):
            if d not in sys.path:
                sys.path.insert(0, d)
            import readout_logcheck  # noqa: E402
            return readout_logcheck
    raise SystemExit('readout_logcheck.py not found next to this file or in %s' % repo)


def sha16_file(path):
    with open(path, 'rb') as fh:
        return hashlib.sha256(fh.read().replace(b'\r\n', b'\n')).hexdigest()[:16]


def find_arm(run, item):
    arm = ITEMS[item]
    base = os.path.join(run, 'rig') if os.path.isdir(os.path.join(run, 'rig')) else run
    if os.path.exists(os.path.join(run, 'marks.tsv')) or os.path.exists(os.path.join(run, 'DcsQvCull.log')):
        return run
    c = []
    for n in os.listdir(base) if os.path.isdir(base) else []:
        m = ARM_RX.match(n)
        if m and m.group('item') == item and m.group('arm') == arm and os.path.isdir(os.path.join(base, n)):
            c.append((m.group('stamp'), os.path.join(base, n)))
    return max(c)[1] if c else None


def hms_seconds(s):
    h, m, x = s.split(':')
    return int(h) * 3600 + int(m) * 60 + float(x)


def fg_windows(arm):
    import readout_block1 as rb
    mk = rb.marks(arm)
    path = rb.flightlog(arm)
    if not path or not mk:
        return 'NO DATA', 'no OFXR flight log' if not path else 'no marks.tsv', []
    t0 = rb.flight_t0(path)
    if t0 is None:
        return 'NO DATA', 'the OFXR flight log name has no stamp: %s' % os.path.basename(path), []
    wins = []
    for i, (t, lab) in enumerate(mk):
        if lab in FG_WINDOWS:
            end = mk[i + 1][0] if i + 1 < len(mk) else None
            if end is not None and end > t:
                wins.append([lab, t, end, 0])
    if not wins:
        return 'NO DATA', 'none of the windows %s in marks.tsv' % FG_WINDOWS, []
    with open(path, encoding='utf-8', errors='replace') as fh:
        for line in fh:
            m = PAIR_RX.match(line)
            if not m:
                continue
            ts = t0 + dt.timedelta(milliseconds=float(m.group(1)))
            for w in wins:
                if w[1] <= ts < w[2]:
                    w[3] += 1
                    break
    rows = [(w[0], (w[2] - w[1]).total_seconds(), w[3], w[3] / max(1e-9, (w[2] - w[1]).total_seconds())) for w in wins]
    names = {r[0] for r in rows}
    low = [r for r in rows if r[3] < FG_MIN_RATE]
    detail = '; '.join('%s %.0f s: %d pairs (%.1f/s)' % r for r in rows)
    if low:
        return 'FAIL', 'under %.0f pairs/s: %s || %s' % (FG_MIN_RATE, ', '.join(r[0] for r in low), detail), rows
    if not {'engine off', 'engine on'} <= names:
        return 'NO DATA', 'the kill-switch windows are missing (%s) || %s' % (', '.join(sorted({'engine off', 'engine on'} - names)), detail), rows
    return 'PASS', detail, rows


def rearm(arm):
    import readout_block1 as rb
    ls = rb.lines(rb.qvlog(arm))
    t_off = t_on = None
    for l in ls:
        m = HOTKEY_RX.match(l)
        if m:
            t = hms_seconds(m.group(1))
            if m.group(2) == 'OFF' and t_off is None:
                t_off = t
            elif m.group(2) == 'ON' and t_off is not None and t_on is None:
                t_on = t
    if t_off is None or t_on is None:
        return 'NO DATA', 'no OFF / ON hotkey pair in the module log', False
    if t_on < t_off:
        t_on += 86400.0
    disabled, back = set(), {}
    for l in ls:
        m = STATUS_RX.match(l)
        if not m:
            continue
        t = hms_seconds(m.group(1))
        if t < t_off - 3600:
            t += 86400.0
        part, val = m.group(2), m.group(3)
        if t_off <= t <= t_on + 2 and val == 'disabled':
            disabled.add(part)
        if t_on - 2 <= t <= t_on + REARM_S and val in ('on', 'partial') and part not in back:
            back[part] = round(t - t_on, 1)
    if not disabled:
        return 'REPORT', 'no part status went "disabled" at the OFF switch (nothing to re-arm by status line)', False
    missing = sorted(p for p in disabled if p not in back)
    det = 'disabled at OFF: %s; back on after ON: %s' % (', '.join(sorted(disabled)), ', '.join('%s +%.1f s' % (p, back[p]) for p in sorted(back)) or 'none')
    return ('FAIL' if missing else 'PASS'), (det + ('; NOT back within %.0f s: %s' % (REARM_S, ', '.join(missing)) if missing else '')), True


def combine(states):
    if 'FAIL' in states:
        return 'FAIL'
    if 'NO DATA' in states:
        return 'NO DATA'
    return 'PASS'


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--item', choices=sorted(ITEMS))
    ap.add_argument('--run')
    ap.add_argument('--repo', default=REPO_DEFAULT)
    ap.add_argument('--spec', default='')
    ap.add_argument('--sha', action='store_true')
    a = ap.parse_args(argv)
    lc = load_logcheck(a.repo)
    if a.sha:
        print('%s  %s' % (sha16_file(os.path.abspath(__file__)), os.path.abspath(__file__)))
        for it in sorted(ITEMS):
            p = os.path.join(HERE, 'specs', it + '.json')
            try:
                lc.load_spec(p)
            except lc.SpecError as e:
                print('BAD SPEC %s' % e)
                return 2
            print('%s  %s' % (lc.sha16(p), p))
        return 0
    if not a.item or not a.run:
        print('--item and --run are needed')
        return 2
    spec_path = a.spec or os.path.join(HERE, 'specs', a.item + '.json')
    try:
        spec = lc.load_spec(spec_path)
    except lc.SpecError as e:
        print('BAD SPEC %s' % e)
        return 2
    if not os.path.isdir(a.run):
        print('no such folder: %s' % a.run)
        return 2
    arm = find_arm(a.run, a.item)
    rows, notes = {}, []
    if arm is None:
        verdict, lrows, pre = 'NO DATA', [], []
        rows['logcheck'] = ('NO DATA', 'no arm folder %s_%s_* in %s' % (a.item, ITEMS[a.item], a.run))
    else:
        lv, pre, lrows, _logs = lc.evaluate(spec, arm)
        rows['logcheck'] = (lv, 'spec %s (sha16 %s): %d precondition(s), %d assertion(s)' % (spec['name'], lc.sha16(spec_path), len(pre), len(lrows)))
        import readout_verify2933 as v33
        rows['exit'], en = v33.exit_row(arm, a.run, None)
        notes += en
        if a.item == 'srvnight':
            st, det, _ = fg_windows(arm)
            rows['fg_windows'] = (st, det)
            st, det, counted = rearm(arm)
            rows['rearm' if counted or st != 'REPORT' else 'rearm (REPORT)'] = (st, det)
    counted = [s for k, (s, _) in rows.items() if not k.endswith('(REPORT)') and s != 'REPORT']
    verdict = v33.outcome(arm, combine(counted)) if arm is not None else 'NO DATA'
    out = {'item': a.item, 'verdict': verdict, 'arm': arm, 'spec': spec_path, 'spec_sha16': lc.sha16(spec_path),
           'reader_sha16': sha16_file(os.path.abspath(__file__)),
           'rows': {k: {'state': s, 'detail': d} for k, (s, d) in rows.items()},
           'logcheck': [{'id': x[0]['id'], 'report': bool(x[0].get('report')), 'state': x[1][0], 'detail': x[1][1]} for x in (pre + lrows)] if arm else [],
           'notes': notes}
    md = ['# readout %s: %s' % (a.item, verdict), '', 'arm: %s' % arm, 'spec: %s (sha16 %s); reader sha16 %s' % (spec_path, out['spec_sha16'], out['reader_sha16']), '',
          '| row | state | detail |', '|---|---|---|']
    md += ['| %s | %s | %s |' % (k, s, str(d).replace('|', '/')) for k, (s, d) in rows.items()]
    if arm:
        md += ['', '## spec assertions', '', '| id | state | detail |', '|---|---|---|']
        md += ['| %s%s | %s | %s |' % (x[0]['id'], ' (REPORT)' if x[0].get('report') else '', x[1][0], str(x[1][1]).replace('|', '/')[:300]) for x in (pre + lrows)]
    if notes:
        md += ['', '## notes', ''] + ['- ' + n for n in notes]
    with open(os.path.join(a.run, 'readout-%s.md' % a.item), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, 'readout-%s.json' % a.item), 'w', encoding='utf-8') as fh:
        json.dump(out, fh, indent=1, default=str)
    print('VERDICT %s: %s' % (a.item, verdict))
    return 0


if __name__ == '__main__':
    sys.exit(main())
