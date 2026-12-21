"""readout_ccull.py: the compute-cull observer's verdict (specs/ccull_observer.json), with an undecided band (2026-12-16).

  py -3 -I readout_ccull.py --spec <spec.json> --run <round or arm folder> [--first <round or arm folder>] [--arm ..] [--out ..]

Everything but the band is readout_logcheck.py's (which refuses this spec: its "undecided" key is not one of its own). The
band, {"id": "cost_heavy", "from": 0.024, "to": 0.04, "limit": 0.032}, is about one counted assertion:
  reading under "from": that assertion passes; over "to": it fails (the assertion's own bound); from .. to, both ends
  included: the start is UNDECIDED and is flown once more, read with --first <the first start's round>.
  Two undecided readings: their mean against "limit" (PASS up to it, else FAIL). The second start alone decides when its
  reading is outside the band. There is no third start.
Everything else has to pass in every start: a start that fails or has NO DATA for another reason is never UNDECIDED.
--first is refused (NO DATA) when that start is not UNDECIDED by itself, is the same start, or flew another mission (dcs.log
loadMission; a mission that cannot be read is refused too).
Why a band: the observer's clock is set at its start (timer floor, cost of a forwarded call) and jumped by about 0.016 ms
between bench runs while the wall time did not.

Writes the read-out of readout_logcheck.py under the same name, with "readings" and "reader_ccull_sha16" in the json. Exit 0 for any verdict, 2 for a
bad spec or arguments. Read only; standard library only.
"""
import argparse
import json
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_logcheck as lc  # noqa: E402

MISSION_RX = re.compile(r'Dispatcher \(Main\): loadMission (?!Done)(.+?)\s*$')


def load(path):
    """-> (the spec as readout_logcheck reads it, the band)."""
    try:
        doc = json.loads(lc.spec_bytes(path).decode('utf-8-sig'))
    except (OSError, ValueError) as e:
        raise lc.SpecError('%s: %s' % (path, e))
    band = doc.pop('undecided', None) if isinstance(doc, dict) else None
    if not isinstance(band, dict) or set(band) != {'id', 'from', 'to', 'limit'}:
        raise lc.SpecError('spec: "undecided" needs id, from, to, limit')
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, 'spec.json')
        with open(p, 'w', encoding='utf-8') as fh:
            json.dump(doc, fh)
        spec = lc.load_spec(p)
    a = next((x for x in spec['assertions'] if x['id'] == band['id']), None)
    if not a or a.get('report') or a['kind'] != 'value' or a['value'].get('agg') != 'last' or a['value'].get('le') != band['to']:
        raise lc.SpecError('spec: "undecided" is about a counted value assertion with agg last and le = to')
    if not 0 < band['from'] < band['limit'] < band['to']:
        raise lc.SpecError('spec: "undecided": from < limit < to')
    return spec, band


def mission(arm):
    """The .miz the start flew last, lower case without its folder; '' when the log does not say."""
    out = ''
    for rel in ('dcs.log', os.path.join('live-logs', 'dcs.log')):
        p = os.path.join(arm, rel)
        if os.path.isfile(p):
            with open(p, 'rb') as fh:
                for line in lc.decode(fh.read()).splitlines():
                    m = MISSION_RX.search(line)
                    if m:
                        out = re.split(r'[\\/]', m.group(1).strip('"'))[-1].lower()
            break
    return out


def read_start(spec, band, run, pinned=''):
    """One start by itself. verdict: PASS, FAIL, NO DATA or UNDECIDED."""
    arm, notes = lc.pick_arm(run, spec, pinned)
    if arm is None:
        return {'arm': None, 'notes': notes, 'verdict': 'NO DATA', 'pre': [], 'rows': [], 'logs': {}, 'x': None}
    verdict, pre, rows, logs = lc.evaluate(spec, arm)
    a = next(x for x in spec['assertions'] if x['id'] == band['id'])
    xs = [lc._value(m) for line in logs[a['log']].lines for m in [a['rx'].search(line)] if m]
    xs = [x for x in xs if x is not None]
    x = xs[-1] if xs else None
    if verdict == 'PASS' and x >= band['from']:
        verdict = 'UNDECIDED'
    return {'arm': arm, 'notes': notes, 'verdict': verdict, 'pre': pre, 'rows': rows, 'logs': logs, 'x': x}


def decide(band, first, second):
    """-> (verdict, why) of a repeated start."""
    if first['verdict'] != 'UNDECIDED':
        return 'NO DATA', '--first is %s by itself, not UNDECIDED: nothing to repeat' % first['verdict']
    if os.path.realpath(first['arm']) == os.path.realpath(second['arm'] or ''):
        return 'NO DATA', '--first is the same start'
    if second['verdict'] == 'NO DATA':
        return 'NO DATA', 'the second start is not evaluable'
    a, b = mission(first['arm']), mission(second['arm'])
    if not a or a != b:
        return 'NO DATA', 'the two starts must fly the same mission: %s, %s' % (a or 'not found', b or 'not found')
    if second['verdict'] != 'UNDECIDED':
        return second['verdict'], 'the second start decides by itself'
    mean = round((first['x'] + second['x']) / 2, 6)
    return ('PASS' if mean <= band['limit'] else 'FAIL'), 'two undecided readings, %.4f and %.4f: mean %.5f against %g' % (
        first['x'], second['x'], mean, band['limit'])


def main(argv=None):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--spec', required=True)
    ap.add_argument('--run', required=True, help='the round folder, or one arm folder')
    ap.add_argument('--first', default='', help='the undecided start that --run repeats')
    ap.add_argument('--arm', default='', help='pin the arm folder of --run')
    ap.add_argument('--out', default='', help='where the read-out goes (default: --run)')
    a = ap.parse_args(sys.argv[1:] if argv is None else argv)
    try:
        spec, band = load(a.spec)
    except lc.SpecError as e:
        print('BAD SPEC %s' % e)
        return 2
    for d in (a.run, a.first):
        if d and not os.path.isdir(d):
            print('no such folder: %s' % d)
            return 2
    s = read_start(spec, band, a.run, a.arm)
    verdict, notes = s['verdict'], s['notes']
    text = '%s: undecided from %g to %g' % (band['id'], band['from'], band['to'])
    if a.first:
        f = read_start(spec, band, a.first)
        verdict, why = decide(band, f, s)
        notes.append('%s; repeats %s: %s' % (text, os.path.basename(os.path.normpath(a.first)), why))
    elif verdict == 'UNDECIDED':
        notes.append('%s, read %.4f: fly this start once more and read it with --first %s' % (text, s['x'], os.path.basename(os.path.normpath(a.run))))
    if any(st != 'PASS' for _, (st, _) in s['pre']):
        notes.append('the start is not evaluable (a precondition is not met): NO DATA, whatever the assertions say')
    me = lc.sha16(os.path.abspath(__file__))
    notes.append('the band is read by readout_ccull.py (sha16 %s)' % me)
    base = lc.write_readout(spec, a.spec, s['arm'], a.run, a.out or a.run, verdict, s['pre'], s['rows'], s['logs'], notes)
    with open(base + '.json', encoding='utf-8') as fh:
        doc = json.load(fh)
    doc.update(reader_ccull_sha16=me, readings=([f['x']] if a.first else []) + [s['x']], start_verdict=s['verdict'], mission=mission(s['arm']) if s['arm'] else '')
    with open(base + '.json', 'w', encoding='utf-8') as fh:
        json.dump(doc, fh, indent=1)
    print('VERDICT ccull %s: %s (%s.md)' % (spec['name'], verdict, base))
    return 0


if __name__ == '__main__':
    sys.exit(main())
