"""readout_logcheck.py: generic log-assertion reader for engagement and smoke checks that claim no gain (2026-12-11).

  py -3 -I readout_logcheck.py --spec <spec.json> --run <round or arm folder> [--arm <name or path>] [--out <dir>]
  py -3 -I readout_logcheck.py --sha <spec.json> [...]       (prints each spec's sha16, for the pre-registration)

What it reads. A spec file (JSON, standard library) names the logs of one start and the assertions on them. Logs are
found inside the arm folder (the rig's <round>\\rig\\<arm>, or any folder holding the copied logs), by relative paths or
globs in the order given. The reader judges nothing but the spec: the rule of a check IS its spec file, and what is
recorded at pre-registration is the spec's sha16 (sha256 of its bytes with CRLF read as LF, first 16 hex digits). This
reader is registered once; a new check is a new spec, a changed rule is a changed sha16.

Spec (unknown keys are refused, so a typo never loosens a rule):
  {"name": "q41_bbpack_shipped", "item": "...", "written": "2026-12-11 ...", "description": "...",
   "arms": {"pattern": "<regex on the arm folder name>"},                          (optional; default any folder)
   "logs": {"<log>": {"paths": ["DcsQvCull.log", "live-logs/DcsQvCull.log"],      (relative to the arm; globs allowed)
                      "pick": "first" | "largest" | "all",                       (default first; all = concatenated)
                      "time": {"regex": "\\\\bms=([0-9.]+)", "unit": "ms" | "s" | "hms"}}},   (optional: line times)
   "preconditions": [<assertion>, ...],     (all must PASS for the start to be evaluable, else the read is NO DATA)
   "assertions": [<assertion>, ...]}
Assertion:
  {"id": "...", "log": "<log>", "kind": "present" | "absent" | "value", "regex": "...", "flags": "i",
   "min": 1, "max": null,                  (present: count in the range; default min 1, no max)
   "after": "<regex>" | <line number> | [<regex or line number>, ...],   (range starts after the chain of anchors:
                                           each regex is its first match after the previous anchor)
   "before": "<regex>",                    (range ends at its first match after the anchors)
   "within_s": 5,                          (range = lines up to that many seconds after the last anchor; needs "time")
   "value": {"group": "v", "agg": "all" | "any" | "max" | "min" | "first" | "last" | "sum" | "count",
             "ge": 1, "gt": .., "le": .., "lt": .., "eq": ..},   (value: the named group, else group 1, as a number)
   "if_none": "FAIL" | "NO DATA",          (value: what no matching line means; default FAIL)
   "report": false,                        (true: printed, never counted)
   "why": "..."}
States. present: PASS when min <= count (<= max). absent: PASS when the count is 0. value: PASS when the aggregate (or
every / any value) meets every bound. NO DATA for an assertion: its log is missing or empty, an anchor of "after" is not
found, or within_s finds no time on the anchor. Overall: a precondition not PASS -> NO DATA; else any counted FAIL ->
FAIL; else any counted NO DATA -> NO DATA; else PASS.

Which start. --arm pins one. Else --run itself when it holds one of the spec's logs; else its subfolders (under rig\\ when
there is one) whose name matches arms.pattern and that hold a spec log, newest first (by the MMDD-HHMM stamp in the name,
else the folder time): the newest whose preconditions pass is read, and each start passed over is named.

Writes <out>\\readout-logcheck-<name>.md / .json (out = --out, else --run). Exit 0 for any verdict, 2 for a bad spec or
arguments. Read only; standard library only.
"""
import argparse
import datetime as dt
import glob
import hashlib
import json
import os
import re
import sys

STATES = ('PASS', 'FAIL', 'NO DATA')
TOP_KEYS = {'name', 'item', 'written', 'description', 'arms', 'logs', 'preconditions', 'assertions'}
LOG_KEYS = {'paths', 'pick', 'time'}
TIME_KEYS = {'regex', 'unit'}
ASSERT_KEYS = {'id', 'log', 'kind', 'regex', 'flags', 'min', 'max', 'after', 'before', 'within_s', 'value', 'if_none',
               'report', 'why'}
VALUE_KEYS = {'group', 'agg', 'ge', 'gt', 'le', 'lt', 'eq'}
BOUNDS = {'ge': lambda v, b: v >= b, 'gt': lambda v, b: v > b, 'le': lambda v, b: v <= b, 'lt': lambda v, b: v < b,
          'eq': lambda v, b: v == b}
AGGS = ('all', 'any', 'max', 'min', 'first', 'last', 'sum', 'count')
STAMP_RX = re.compile(r'(\d{4}-\d{4})')


class SpecError(ValueError):
    pass


# ---- the spec ----------------------------------------------------------------------------------------------------------

def spec_bytes(path):
    with open(path, 'rb') as fh:
        return fh.read().replace(b'\r\n', b'\n')


def sha16(path):
    """sha256 of the file's bytes with CRLF read as LF, first 16 hex digits (the same on every checkout)."""
    return hashlib.sha256(spec_bytes(path)).hexdigest()[:16]


def _flags(text):
    f = 0
    for c in text or '':
        if c == 'i':
            f |= re.I
        elif c == 's':
            f |= re.S
        else:
            raise SpecError('unknown regex flag %r' % c)
    return f


def _compile(rx, flags, where):
    try:
        return re.compile(rx, flags)
    except re.error as e:
        raise SpecError('%s: bad regex %r: %s' % (where, rx, e))


def _check_keys(obj, allowed, where):
    if not isinstance(obj, dict):
        raise SpecError('%s: not an object' % where)
    extra = set(obj) - allowed
    if extra:
        raise SpecError('%s: unknown key(s) %s' % (where, ', '.join(sorted(extra))))


def _assertion(a, logs, where):
    _check_keys(a, ASSERT_KEYS, where)
    for k in ('id', 'log', 'kind', 'regex'):
        if k not in a:
            raise SpecError('%s: "%s" missing' % (where, k))
    where = '%s (%s)' % (where, a['id'])
    if a['log'] not in logs:
        raise SpecError('%s: log %r is not in "logs"' % (where, a['log']))
    if a['kind'] not in ('present', 'absent', 'value'):
        raise SpecError('%s: kind %r' % (where, a['kind']))
    flags = _flags(a.get('flags'))
    out = dict(a)
    out['rx'] = _compile(a['regex'], flags, where)
    after = a.get('after', [])
    if isinstance(after, (str, int)):
        after = [after]
    chain = []
    for x in after:
        if isinstance(x, bool) or not isinstance(x, (str, int)):
            raise SpecError('%s: "after" takes regexes and line numbers' % where)
        chain.append(x if isinstance(x, int) else _compile(x, flags, where + ' after'))
    out['chain'] = chain
    out['before_rx'] = _compile(a['before'], flags, where + ' before') if a.get('before') else None
    if a.get('within_s') is not None:
        if not chain:
            raise SpecError('%s: "within_s" needs "after"' % where)
        if not logs[a['log']].get('time'):
            raise SpecError('%s: "within_s" needs a "time" for log %r' % (where, a['log']))
    if a['kind'] == 'value':
        v = a.get('value')
        if not v:
            raise SpecError('%s: a value assertion needs "value"' % where)
        _check_keys(v, VALUE_KEYS, where + ' value')
        if v.get('agg', 'all') not in AGGS:
            raise SpecError('%s: agg %r' % (where, v.get('agg')))
        if not set(v) & set(BOUNDS):
            raise SpecError('%s: a value assertion needs a bound (ge, gt, le, lt, eq)' % where)
    elif a.get('value') is not None:
        raise SpecError('%s: "value" only with kind "value"' % where)
    if a.get('if_none', 'FAIL') not in ('FAIL', 'NO DATA'):
        raise SpecError('%s: if_none %r' % (where, a.get('if_none')))
    return out


def load_spec(path):
    try:
        spec = json.loads(spec_bytes(path).decode('utf-8-sig'))
    except (OSError, ValueError) as e:
        raise SpecError('%s: %s' % (path, e))
    _check_keys(spec, TOP_KEYS, 'spec')
    for k in ('name', 'logs', 'assertions'):
        if k not in spec:
            raise SpecError('spec: "%s" missing' % k)
    if not re.fullmatch(r'[A-Za-z0-9_.-]+', spec['name']):
        raise SpecError('spec: name %r (letters, digits, _ . - only: it names the read-out files)' % spec['name'])
    logs = spec['logs']
    if not isinstance(logs, dict) or not logs:
        raise SpecError('spec: "logs" must name at least one log')
    for name, lg in logs.items():
        _check_keys(lg, LOG_KEYS, 'log %s' % name)
        if not lg.get('paths'):
            raise SpecError('log %s: "paths" missing' % name)
        if lg.get('pick', 'first') not in ('first', 'largest', 'all'):
            raise SpecError('log %s: pick %r' % (name, lg.get('pick')))
        if lg.get('time'):
            _check_keys(lg['time'], TIME_KEYS, 'log %s time' % name)
            if lg['time'].get('unit', 's') not in ('ms', 's', 'hms'):
                raise SpecError('log %s: time unit %r' % (name, lg['time'].get('unit')))
            lg['time_rx'] = _compile(lg['time']['regex'], 0, 'log %s time' % name)
    arms = spec.get('arms') or {}
    _check_keys(arms, {'pattern'}, 'arms')
    spec['arm_rx'] = _compile(arms.get('pattern', ''), 0, 'arms') if arms.get('pattern') else None
    seen = set()
    for group in ('preconditions', 'assertions'):
        items = spec.get(group) or []
        if not isinstance(items, list):
            raise SpecError('spec: "%s" must be a list' % group)
        spec[group] = [_assertion(a, logs, '%s[%d]' % (group, i)) for i, a in enumerate(items)]
        for a in spec[group]:
            if a['id'] in seen:
                raise SpecError('spec: id %r used twice' % a['id'])
            seen.add(a['id'])
    if not spec['assertions']:
        raise SpecError('spec: no assertion')
    return spec


# ---- logs --------------------------------------------------------------------------------------------------------------

def decode(raw):
    if raw.startswith(b'\xff\xfe') or raw.startswith(b'\xfe\xff'):
        return raw.decode('utf-16', errors='replace')
    if raw.startswith(b'\xef\xbb\xbf'):
        return raw[3:].decode('utf-8', errors='replace')
    if len(raw) > 3 and raw[1:2] == b'\x00' and raw[3:4] == b'\x00':
        return raw.decode('utf-16-le', errors='replace')
    return raw.decode('utf-8', errors='replace')


def find_files(arm, lg):
    files = []
    for pat in lg['paths']:
        for p in sorted(glob.glob(os.path.join(glob.escape(arm), pat))):
            if os.path.isfile(p) and p not in files:
                files.append(p)
    if not files:
        return []
    pick = lg.get('pick', 'first')
    if pick == 'first':
        return files[:1]
    if pick == 'largest':
        return [max(files, key=os.path.getsize)]
    return files


def line_times(lines, lg):
    """Seconds per line from the log's time regex; a line without one takes the previous line's (None before any)."""
    trx = lg.get('time_rx')
    if trx is None:
        return None
    unit = lg['time'].get('unit', 's')
    out, cur = [], None
    for line in lines:
        m = trx.search(line)
        if m:
            g = m.group(1)
            try:
                if unit == 'hms':
                    h, mi, s = g.split(':')
                    cur = int(h) * 3600 + int(mi) * 60 + float(s)
                else:
                    cur = float(g) * (0.001 if unit == 'ms' else 1.0)
            except ValueError:
                pass
        out.append(cur)
    return out


class LogText:
    def __init__(self, name, files, lines, times):
        self.name, self.files, self.lines, self.times = name, files, lines, times


def read_logs(arm, spec):
    out = {}
    for name, lg in spec['logs'].items():
        files = find_files(arm, lg)
        lines = []
        for p in files:
            with open(p, 'rb') as fh:
                lines += decode(fh.read()).splitlines()
        out[name] = LogText(name, files, lines, line_times(lines, lg))
    return out


# ---- judging -----------------------------------------------------------------------------------------------------------

def short(text, n=160):
    text = text.strip()
    return text if len(text) <= n else text[:n - 3] + '...'


def _range(a, log):
    """(lo, hi, anchor index or None, problem or None): the lines an assertion looks at."""
    lo, anchor = 0, None
    for x in a['chain']:
        if isinstance(x, int):
            if x > len(log.lines):
                return None, None, None, 'line %d: the log has %d lines' % (x, len(log.lines))
            anchor, lo = x - 1, x
            continue
        hit = next((i for i in range(lo, len(log.lines)) if x.search(log.lines[i])), None)
        if hit is None:
            return None, None, None, 'anchor not found: %s' % x.pattern
        anchor, lo = hit, hit + 1
    hi = len(log.lines)
    if a['before_rx'] is not None:
        hit = next((i for i in range(lo, hi) if a['before_rx'].search(log.lines[i])), None)
        if hit is not None:
            hi = hit
    if a.get('within_s') is not None:
        t0 = log.times[anchor] if log.times and anchor is not None else None
        if t0 is None:
            return None, None, None, 'no time on the anchor line %d' % (anchor + 1)
        end = lo
        while end < hi and (log.times[end] is None or log.times[end] <= t0 + float(a['within_s'])):
            end += 1
        hi = end
    return lo, hi, anchor, None


def _value(m):
    g = m.groupdict().get('v')
    if g is None and m.re.groups >= 1:
        g = m.group(1)
    try:
        return float(g)
    except (TypeError, ValueError):
        return None


def _bounds_text(v):
    return ', '.join('%s %g' % (k, v[k]) for k in ('ge', 'gt', 'le', 'lt', 'eq') if k in v)


def _meets(x, v):
    return all(BOUNDS[k](x, v[k]) for k in BOUNDS if k in v)


def judge(a, logs):
    """-> (state, detail)."""
    log = logs[a['log']]
    if not log.files:
        return 'NO DATA', 'log %s not found' % a['log']
    if not log.lines:
        return 'NO DATA', 'log %s is empty' % a['log']
    lo, hi, anchor, problem = _range(a, log)
    if problem:
        return 'NO DATA', problem
    where = '' if not a['chain'] else ' after line %d' % (anchor + 1)
    if a.get('within_s') is not None:
        where += ' (within %g s)' % float(a['within_s'])
    if a['before_rx'] is not None and hi < len(log.lines) and a.get('within_s') is None:
        where += ' before line %d' % (hi + 1)
    hits = [(i, m) for i in range(lo, hi) for m in [a['rx'].search(log.lines[i])] if m]
    first = ('; first, line %d: %s' % (hits[0][0] + 1, short(log.lines[hits[0][0]]))) if hits else ''
    kind = a['kind']
    if kind == 'absent':
        if hits:
            return 'FAIL', '%d line(s)%s%s' % (len(hits), where, first)
        return 'PASS', 'no line%s' % where
    if kind == 'present':
        mn = a.get('min', 1)
        mx = a.get('max')
        ok = len(hits) >= mn and (mx is None or len(hits) <= mx)
        need = 'need >= %d' % mn + ('' if mx is None else ' and <= %d' % mx)
        return ('PASS' if ok else 'FAIL'), '%d line(s)%s (%s)%s' % (len(hits), where, need, first)
    v = a['value']
    agg = v.get('agg', 'all')
    vals = [(i, x) for i, m in hits for x in [_value(m)] if x is not None]
    bounds = _bounds_text(v)
    if not vals:
        return a.get('if_none', 'FAIL'), 'no line with a value%s (%d matching)' % (where, len(hits))
    if agg in ('all', 'any'):
        bad = [(i, x) for i, x in vals if not _meets(x, v)]
        ok = not bad if agg == 'all' else len(bad) < len(vals)
        detail = '%d value(s)%s, %d outside %s' % (len(vals), where, len(bad), bounds)
        if bad:
            detail += '; first outside, line %d: %s' % (bad[0][0] + 1, short(log.lines[bad[0][0]]))
        return ('PASS' if ok else 'FAIL'), detail
    xs = [x for _, x in vals]
    x = {'max': max, 'min': min, 'sum': sum, 'count': len, 'first': lambda s: s[0], 'last': lambda s: s[-1]}[agg](xs)
    return ('PASS' if _meets(x, v) else 'FAIL'), '%s = %g over %d value(s)%s (%s)' % (agg, x, len(xs), where, bounds)


def evaluate(spec, arm):
    logs = read_logs(arm, spec)
    pre = [(a, judge(a, logs)) for a in spec['preconditions']]
    rows = [(a, judge(a, logs)) for a in spec['assertions']]
    if any(st != 'PASS' for _, (st, _) in pre):
        verdict = 'NO DATA'
    else:
        counted = [st for a, (st, _) in rows if not a.get('report')]
        verdict = 'FAIL' if 'FAIL' in counted else 'NO DATA' if 'NO DATA' in counted else 'PASS'
    return verdict, pre, rows, logs


# ---- which start -------------------------------------------------------------------------------------------------------

def holds_logs(folder, spec):
    return any(find_files(folder, lg) for lg in spec['logs'].values())


def candidates(run, spec):
    base = os.path.join(run, 'rig') if os.path.isdir(os.path.join(run, 'rig')) else run
    out = []
    for d in os.listdir(base) if os.path.isdir(base) else []:
        p = os.path.join(base, d)
        if not os.path.isdir(p) or (spec['arm_rx'] and not spec['arm_rx'].search(d)):
            continue
        if holds_logs(p, spec):
            m = STAMP_RX.search(d)
            out.append(((m.group(1) if m else ''), os.path.getmtime(p), d, p))
    return [p for *_, p in sorted(out, reverse=True)]


def pick_arm(run, spec, pinned=''):
    """-> (arm or None, notes)."""
    if pinned:
        for c in (pinned, os.path.join(run, 'rig', pinned), os.path.join(run, pinned)):
            if os.path.isdir(c):
                return c, ['arm pinned with --arm: %s' % os.path.basename(os.path.normpath(c))]
        return None, ['--arm %s: no such folder' % pinned]
    if holds_logs(run, spec):
        return run, []
    cands = candidates(run, spec)
    if not cands:
        return None, ['no folder with a log of the spec under %s' % run]
    notes = []
    for c in cands:
        if not spec['preconditions']:
            return c, notes
        logs = read_logs(c, spec)
        bad = [a['id'] for a in spec['preconditions'] if judge(a, logs)[0] != 'PASS']
        if not bad:
            return c, notes + (['read %s (the newest evaluable start)' % os.path.basename(c)] if notes else [])
        notes.append('passed over %s: precondition(s) %s not met' % (os.path.basename(c), ', '.join(bad)))
    return cands[0], notes + ['no evaluable start: the newest folder is read']


# ---- output ------------------------------------------------------------------------------------------------------------

def cell(text):
    return str(text).replace('|', '/').replace('\n', ' ')


def write_readout(spec, spec_path, arm, run, out_dir, verdict, pre, rows, logs, notes):
    name = spec['name']
    s16, r16 = sha16(spec_path), sha16(os.path.abspath(__file__))
    bad = [a['id'] for a, (st, _) in rows if st != 'PASS' and not a.get('report')]
    md = ['# Read-out logcheck %s: %s' % (name, os.path.basename(os.path.normpath(run))), '',
          'Written %s by readout_logcheck.py (sha16 %s) from the spec `%s` (sha16 %s, its rule).'
          % (dt.datetime.now().strftime('%Y-%m-%d %H:%M'), r16, os.path.basename(spec_path), s16), '']
    if spec.get('item'):
        md += ['Item: %s' % spec['item'], '']
    md += ['**Verdict: %s**' % verdict + (' (not PASS: %s)' % ', '.join(bad) if bad and verdict != 'PASS' else ''), '',
           'Arm folder: %s' % (os.path.basename(os.path.normpath(arm)) if arm else 'none'), '']
    if logs:
        md += ['| log | files | lines |', '|---|---|---|']
        for lg in logs.values():
            md.append('| %s | %s | %d |' % (lg.name, cell(', '.join(os.path.relpath(f, arm) for f in lg.files) or 'not found'),
                                            len(lg.lines)))
        md.append('')
    for title, items in (('Preconditions', pre), ('Assertions', rows)):
        if not items:
            continue
        md += ['## %s' % title, '', '| id | log | kind | state | detail |', '|---|---|---|---|---|']
        for a, (st, detail) in items:
            md.append('| %s | %s | %s | %s | %s |' % (a['id'], a['log'], a['kind'],
                                                      st + (' (REPORT)' if a.get('report') else ''), cell(detail)))
        md.append('')
    md += ['- %s' % n for n in notes] + ['']
    base = os.path.join(out_dir, 'readout-logcheck-%s' % name)
    with open(base + '.md', 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    doc = {'reader': 'readout_logcheck.py', 'reader_sha16': r16, 'spec': os.path.basename(spec_path), 'spec_sha16': s16,
           'name': name, 'item': spec.get('item', ''), 'verdict': verdict, 'failing': bad,
           'arm': os.path.basename(os.path.normpath(arm)) if arm else None,
           'logs': {lg.name: {'files': [os.path.relpath(f, arm) for f in lg.files], 'lines': len(lg.lines)}
                    for lg in logs.values()} if logs else {},
           'preconditions': [{'id': a['id'], 'state': st, 'detail': d} for a, (st, d) in pre],
           'assertions': [{'id': a['id'], 'log': a['log'], 'kind': a['kind'], 'state': st, 'detail': d,
                           'report': bool(a.get('report'))} for a, (st, d) in rows],
           'notes': notes, 'written': dt.datetime.now().isoformat(timespec='seconds')}
    with open(base + '.json', 'w', encoding='utf-8') as fh:
        json.dump(doc, fh, indent=1)
    return base


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    if argv and argv[0] == '--sha':
        if len(argv) < 2:
            print('usage: readout_logcheck.py --sha <spec.json> [...]')
            return 2
        for p in argv[1:]:
            try:
                load_spec(p)
            except SpecError as e:
                print('BAD SPEC %s' % e)
                return 2
            print('%s  %s' % (sha16(p), p))
        return 0
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--spec', required=True)
    ap.add_argument('--run', required=True, help='the round folder, or one arm folder')
    ap.add_argument('--arm', default='', help='pin the arm folder (a name under <run>\\rig or <run>, or a path)')
    ap.add_argument('--out', default='', help='where the read-out goes (default: --run)')
    a = ap.parse_args(argv)
    try:
        spec = load_spec(a.spec)
    except SpecError as e:
        print('BAD SPEC %s' % e)
        return 2
    if not os.path.isdir(a.run):
        print('no such folder: %s' % a.run)
        return 2
    arm, notes = pick_arm(a.run, spec, a.arm)
    if arm is None:
        verdict, pre, rows, logs = 'NO DATA', [], [], {}
    else:
        verdict, pre, rows, logs = evaluate(spec, arm)
        if any(st != 'PASS' for _, (st, _) in pre):
            notes.append('the start is not evaluable (a precondition is not met): NO DATA, whatever the assertions say')
    base = write_readout(spec, a.spec, arm, a.run, a.out or a.run, verdict, pre, rows, logs, notes)
    print('VERDICT logcheck %s: %s (%s.md)' % (spec['name'], verdict, base))
    return 0


if __name__ == '__main__':
    sys.exit(main())
