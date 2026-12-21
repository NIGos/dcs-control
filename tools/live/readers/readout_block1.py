"""Read-out of LIVE_PLAN's first live block / night run (live-prep, 2026-12-07; verdict audit fixes 2026-12-08). Read only;
standard library.

  py -3 -I readout_block1.py --run <go-fgdiag runs\\<stamp> folder> [--block block1|night] [--repo <checkout>]
                             [--plan plan.json] [--substitute <arm folder>] [--heavy-mission <.miz>] [--out <file.md>]

For every item of plan.json's block it finds the item's arm folders (<run>\\rig\\<scenario>_<arm>_<MMdd-HHmm>_<on|off>;
the NEWEST folder of an arm is read, older re-flown ones are listed in the notes), runs every read-out command of
LIVE_PLAN that applies (tools of --repo), keeps each command's output in <out folder>\\readout\\<item>-<tool>.txt and writes
one markdown summary with a verdict per item:
  PASS / KILL (LIVE_PLAN's thresholds), REPORT (no threshold: numbers for the coordinator), PILOT CHECK (a look),
  NO DATA (the flight left no such record, the arm was refused by the rig's VRAM gate, or a key could not be confirmed
  from the logs), INVALID (the tool's own validity rule), TOOL MISSING (branch not merged).
--substitute: every arm of the block is read from this one folder (a dry run of the read-outs on an old flight).
Times: DcsQvCull.log has HH:MM:SS only; every line is placed on the flight's day from marks.tsv / the OFXR log's file
stamp, rolling over at midnight (block 1 flies at night).
Exit 0 when the summary was written.

AMENDMENT 2026-12-14 evening (test audit; labelled; no limit changed): g9 needs at least one copy; instr judges the ON blocks only (no fallback to every window).
"""
import argparse, datetime as dt, glob, json, os, re, statistics, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (ends a timing reader that is given a background flight)

HERE = os.path.dirname(os.path.abspath(__file__))
VRX = re.compile(r'= ([+-][\d.]+) (ms|% of frames|% of s|fps)? ?\[CI 95 % ([+-][\d.]+)\.\.([+-][\d.]+)\].*?MDE ([\d.]+).*?-> '
                 r'(GO|NO-GO|NOT RESOLVED|INVALID|A/A PASS|A/A FAIL)')
TS = re.compile(r'^(\d\d):(\d\d):(\d\d\.\d+) ')
G3_SHIP_MS = 0.02          # PLAN decision: the black box ships ON at <= 0.02 ms per frame (its own in-process cost)
G3_GUARD_MS = 0.02         # ABBA no-regression guard: KILL only when the CI's low end is above this
A3_BUILD_MS = 0.4          # PLAN / LIVE_PLAN A3: build "reference instead of copy" at >= 0.4 ms per FG frame, non-foveated
G11_TARGET_MS = 0.1        # LIVE_PLAN G11: launch-vs-launch MDE (n = 3 launches per arm) over 0.1 ms -> alternate inside a launch
HITCH_BEFORE, HITCH_AFTER = 10, 12   # s around an event (trim, eviction): perf p95 lines cover the 2 s before them
GUARD_GRACE_S = 120        # vramguard.ps1 GraceSec: no verdict on samples within 120 s of FLY / a mission load

TOOLS = {
    'launchvar': 'tools/bench/launchvar.py', 'passtab': 'tools/bench/passtab.py', 'loadprobe': 'tools/bench/loadprobe.py',
    'nightrun': 'tools/bench/nightrun.py', 'ofxrpath': 'tools/bench/ofxrpath.py', 'ab_verdict': 'tools/abtest/ab_verdict.py',
    'copy_gpu': 'tools/rig/copy_gpu.py', 'vram_registry': 'tools/rig/vram_registry.py', 'stacks': 'tools/etw/stacks.py',
    'gpuqueue': 'tools/etw/gpuqueue.py', 'nsys_passes': 'tools/etw/nsys_passes.py', 'vramsnap': 'tools/vram/vramsnap.py',
    'vramcount': 'tools/vram/vramcount.py', 'diag_report': 'native/dcsqvcull/tools/diag_report.py',
}


class Ctx:
    def __init__(self, a):
        self.a = a
        self.rig = os.path.join(a.run, 'rig') if os.path.isdir(os.path.join(a.run, 'rig')) else a.run
        self.out = os.path.join(os.path.dirname(os.path.abspath(a.out)), 'readout')
        os.makedirs(self.out, exist_ok=True)
        self.cmds = []
        self.older = []          # re-flown arms: the older folders not read

    def tool(self, name):
        p = os.path.join(self.a.repo, TOOLS[name])
        return p if os.path.exists(p) else None

    def run(self, item, name, args, tag=''):
        """(exit code, output) of one read-out command; output kept in readout\\<item>-<name><tag>.txt. None = tool missing."""
        t = self.tool(name)
        if not t:
            self.cmds.append(f'{item}: {name} MISSING ({TOOLS[name]} in {self.a.repo})')
            return None, ''
        cmd = [sys.executable, '-I', t] + [str(x) for x in args]
        p = subprocess.run(cmd, capture_output=True, stdin=subprocess.DEVNULL, text=True, encoding='utf-8', errors='replace')
        out = (p.stdout or '') + (p.stderr or '')
        f = os.path.join(self.out, f'{item}-{name}{tag}.txt')
        with open(f, 'w', encoding='utf-8') as fh:
            fh.write('$ py -3 -I ' + ' '.join(f'"{x}"' if ' ' in x else x for x in cmd[2:]) + f'\n(exit {p.returncode})\n\n' + out)
        self.cmds.append(f'{item}: py -3 -I {TOOLS[name]} {" ".join(os.path.basename(str(x)) if os.sep in str(x) else str(x) for x in args)}'
                         f'  -> exit {p.returncode} ({os.path.relpath(f, os.path.dirname(self.out))})')
        return p.returncode, out

    def arms(self, scenario, arm):
        """The arm's folders, newest first (a re-flown arm: the last flight is read; the others are noted)."""
        if self.a.substitute:
            return [self.a.substitute]
        rx = re.compile(rf'^{re.escape(scenario)}_{re.escape(arm)}_\d{{4}}-\d{{4}}_(on|off)$')
        if not os.path.isdir(self.rig):
            return []
        found = sorted((os.path.join(self.rig, d) for d in os.listdir(self.rig) if rx.match(d) and os.path.isdir(os.path.join(self.rig, d))),
                       reverse=True)
        if len(found) > 1:
            self.older.append(f'{scenario}/{arm}: read {os.path.basename(found[0])}; older not read: '
                              + ', '.join(os.path.basename(x) for x in found[1:]))
        return found

    def newest(self, scenario, arm):
        a = self.arms(scenario, arm)
        return a[:1]


def first(*paths):
    for p in paths:
        if p and os.path.exists(p):
            return p
    return None


def qvlog(arm):
    return first(os.path.join(arm, 'DcsQvCull.log'), os.path.join(arm, 'live-logs', 'DcsQvCull.log'))


FLIGHT_RX = re.compile(r'ofxr-bridge-flight-(\d{8})-(\d{6})-pid\d+\.log$')


def flight_logs(arm):
    """[(path, t0 or None)] of the arm's OFXR flight logs; t0 = the file name's stamp (the logger's ms=0, local time)."""
    c = glob.glob(os.path.join(arm, 'ofxr-bridge-flight-*.log')) + glob.glob(os.path.join(arm, 'live', 'ofxr', 'ofxr-bridge-flight-*.log'))
    out = []
    for p in c:
        m = FLIGHT_RX.search(os.path.basename(p))
        out.append((p, dt.datetime.strptime(m.group(1) + m.group(2), '%Y%m%d%H%M%S') if m else None))
    return out


def flightlog(arm):
    c = flight_logs(arm)
    return max(c, key=lambda x: os.path.getsize(x[0]))[0] if c else None


def flight_t0(path):
    m = FLIGHT_RX.search(os.path.basename(path or ''))
    return dt.datetime.strptime(m.group(1) + m.group(2), '%Y%m%d%H%M%S') if m else None


def lines(path):
    if not path or not os.path.exists(path):
        return []
    with open(path, encoding='utf-8', errors='replace') as fh:
        return fh.read().splitlines()


def decode_bom(b):
    """rev16: the ONE BOM-aware decode of a copied log / ini (exitrule.ini_text, rb2.cheeky_cut): a UTF-16 BOM (LE or BE) ->
    UTF-16 (the rig's engine-ini-*.ini copies, Cheeky's CheekyFoveatedDLSS-Loader.log are UTF-16 LE); else UTF-8, a UTF-8 BOM
    dropped. Undecodable bytes are replaced."""
    return b.decode('utf-16', 'replace') if b[:2] in (b'\xff\xfe', b'\xfe\xff') else b.decode('utf-8-sig', 'replace')


def lines_bom(path):
    """rev16: lines() decoded with decode_bom; [] when the file is missing or cannot be read."""
    if not path or not os.path.exists(path):
        return []
    try:
        with open(path, 'rb') as fh:
            return decode_bom(fh.read()).splitlines()
    except OSError:
        return []


def naive(iso):
    """An ISO stamp -> naive LOCAL wall time. In the DST fall-back hour two instants share one wall time, so order instants
    across sources with utc() (rev6, exitrule REVIEW 5), not with naive()."""
    t = dt.datetime.fromisoformat(iso.strip())
    return t.astimezone().replace(tzinfo=None) if t.tzinfo else t


def utc(iso):
    """rev6 (exitrule REVIEW 5): an ISO stamp -> timezone-aware UTC (a stamp without an offset is local wall time)."""
    t = dt.datetime.fromisoformat(iso.strip())
    return (t if t.tzinfo else t.astimezone()).astimezone(dt.timezone.utc)


RUN_SLACK_S = 120.0     # review rev1 #12: a backward step larger than this between stamped lines of one file = another day / start


def last_run(stamped, slack_s=RUN_SLACK_S):
    """Review rev1 #12: Clock places a time-of-day stamp within 12 h of its reference, so a line written on another day at the
    same time of day lands inside the flight. A log file is written in time order: a step back of more than slack_s (threads
    interleave by milliseconds; Clock already rolls a real midnight forward) starts a new unbroken run (an older day or start
    appended before this one). Keep only the LAST unbroken run of the file. stamped: [(datetime, ...)] in file order."""
    start, hi = 0, None
    lim = dt.timedelta(seconds=slack_s)
    for i, x in enumerate(stamped):
        t = x[0]
        if hi is not None and t < hi - lim:
            start, hi = i, t
        elif hi is None or t > hi:
            hi = t
    return stamped[start:]


class Clock:
    """HH:MM:SS.fff of the module's log -> a datetime on the flight's day (a flight across midnight rolls over). A stamp is
    placed within 12 h of the reference: per file, keep only last_run (review rev1 #12)."""
    def __init__(self, ref):
        self.ref = ref

    def at(self, h, m, s):
        t = dt.datetime.combine(self.ref.date(), dt.time(0)) + dt.timedelta(hours=int(h), minutes=int(m), seconds=float(s))
        if t < self.ref - dt.timedelta(hours=12):
            t += dt.timedelta(days=1)
        elif t > self.ref + dt.timedelta(hours=12):
            t -= dt.timedelta(days=1)
        return t


def marks(arm):
    out = []
    for l in lines(os.path.join(arm, 'marks.tsv')):
        p = l.split('\t')
        if len(p) >= 3 and p[0][:4].isdigit():
            try:
                out.append((naive(p[0]), p[2].strip()))
            except ValueError:
                pass
    return out


def run_json(arm):
    try:
        return json.load(open(os.path.join(arm, 'run.json'), encoding='utf-8-sig'))
    except Exception:
        return {}


def ref_time(arm, ls):
    """A datetime near the flight's start (for Clock): the first mark, the OFXR log stamp, run.json started, else the
    first line's time on a fixed day."""
    mk = marks(arm)
    if mk:
        return mk[0][0]
    for _, t0 in flight_logs(arm):
        if t0:
            return t0
    st = run_json(arm).get('started')
    if st:
        try:
            return naive(st)
        except ValueError:
            pass
    for l in ls:
        m = TS.match(l)
        if m:
            return dt.datetime(2000, 1, 1) + dt.timedelta(hours=int(m.group(1)), minutes=int(m.group(2)), seconds=float(m.group(3)))
    return dt.datetime(2000, 1, 1)


def timed(arm, ls):
    """[(datetime, line)] of the log lines (of ONE file) with a time stamp, midnight-safe; only the last unbroken run
    (last_run: a day or start appended before this one is dropped, review rev1 #12)."""
    clock = Clock(ref_time(arm, ls))
    out = []
    for l in ls:
        m = TS.match(l)
        if m:
            out.append((clock.at(m.group(1), m.group(2), m.group(3)), l))
    return last_run(out)


def vline(text):
    """The first ab_verdict-style verdict line: (diff, lo, hi, mde, verdict) or None."""
    m = VRX.search(text)
    return (float(m.group(1)), float(m.group(3)), float(m.group(4)), float(m.group(5)), m.group(6)) if m else None


def tail(text, n=6):
    t = [l for l in text.strip().splitlines() if l.strip()]
    return t[-n:]


def perf_p95(tl):
    """[(t, fps, p95)] from timed perf lines."""
    out = []
    for t, l in tl:
        m = re.search(r'perf: fps=([\d.]+) ft p50/p95=([\d.]+)/([\d.]+) ms', l)
        if m:
            out.append((t, float(m.group(1)), float(m.group(3))))
    return out


LEG_GAP_S, LEG_WARMUP_LINES = 6, 2   # perf lines resume after a gap (DCS start, mission restart): the first 2 are the world's start


def leg_starts(arm):
    """The FLY time of every leg of the arm (review 2026-12-08 (d)): run.json "fly" and legs[].fly, and the marks "fly" /
    "leg N FLY ...". [] when none is known (then leg_warmup falls back to the perf-line gap rule)."""
    out = []
    rj = run_json(arm)
    for v in [rj.get('fly')] + [x.get('fly') for x in (rj.get('legs') or []) if isinstance(x, dict)]:
        if v:
            try:
                out.append(naive(v))
            except ValueError:
                pass
    for t, lab in marks(arm):
        if re.match(r'^(fly\b|leg \d+ FLY\b)', lab, re.I):
            out.append(t)
    out = sorted(set(out))
    return [t for i, t in enumerate(out) if not i or (t - out[i - 1]).total_seconds() > 2]


def leg_warmup(pf, legs=None):
    """The first LEG_WARMUP_LINES perf lines of every leg. Every flight shows a p95 of 100-600 ms there with or without
    the lever under test (2026-12-08 block 1: vramreg 160, trim 599, g9copy 202 ms), so an event in them cannot be told
    from the world's start and is not a hitch of the lever.
    legs (leg_starts): a leg begins at its FLY, so the lines before the first FLY and the first lines at / after every
    FLY are warm-up; a gap between perf lines that no FLY explains is NOT a leg (a real freeze: hitch_at counts it).
    Without legs: the old rule (first line, or after a gap > LEG_GAP_S)."""
    out, prev, left = set(), None, 0
    if legs:
        nxt = 0
        for i, (s, _, _) in enumerate(pf):
            while nxt < len(legs) and s >= legs[nxt]:
                nxt += 1; left = LEG_WARMUP_LINES
            if nxt == 0 or left:
                out.add(i)
                if nxt:
                    left -= 1
        return out
    for i, (s, _, _) in enumerate(pf):
        if prev is None or (s - prev).total_seconds() > LEG_GAP_S:
            left = LEG_WARMUP_LINES
        if left:
            out.add(i); left -= 1
        prev = s
    return out


def unmarked_gaps(pf, legs):
    """[(gap start, gap end, seconds)]: perf lines missing for > LEG_GAP_S with no FLY inside the gap (a freeze)."""
    out = []
    for (a, _, _), (b, _, _) in zip(pf, pf[1:]):
        if (b - a).total_seconds() > LEG_GAP_S and not any(a < f <= b for f in legs) and a >= legs[0]:
            out.append((a, b, (b - a).total_seconds()))
    return out


def hitch_at(pf, t, legs=None):
    """(hitch?, max p95 near t, flight median p95): a perf p95 within -10..+12 s of t over max(2 x median, median + 20 ms).
    Leg warm-up lines (leg_warmup) are left out of both the median and the window. With legs (leg_starts): an unmarked
    gap of the perf lines overlapping the window is a hitch too (max = the gap in ms)."""
    if not pf:
        return False, None, None
    warm = leg_warmup(pf, legs)
    gaps = unmarked_gaps(pf, legs) if legs else []
    pf = [x for i, x in enumerate(pf) if i not in warm]
    if not pf:
        return False, None, None
    base = statistics.median(p for _, _, p in pf)
    lo, hi = t - dt.timedelta(seconds=HITCH_BEFORE), t + dt.timedelta(seconds=HITCH_AFTER)
    near = [p for s, _, p in pf if lo <= s <= hi]
    gap = [g * 1000.0 for a, b, g in gaps if a <= hi and b >= lo]
    if gap:
        return True, max(gap + near), base
    return (bool(near) and max(near) > max(2 * base, base + 20)), (max(near) if near else None), base


def profile_framegen(arm):
    """frameGen of the profile the rig applied for this arm (profile.json in the arm folder), or None."""
    try:
        return str(json.load(open(os.path.join(arm, 'profile.json'), encoding='utf-8-sig')).get('frameGen'))
    except Exception:
        return None


CAD_RX = re.compile(r'^seq=\d+ ms=([\d.]+) .*?op=adaptive_throughput result=6 dur_us=\d+ a=(\d+) b=(\d+) c=(\d+)')


def cadence_seconds(arm):
    """[(t, [1X, 2, 3, late])] per OFXR result=6 second (patch 0032), placed in local time by the file stamp."""
    out = []
    for path, t0 in flight_logs(arm):
        if not t0:
            continue
        for l in lines(path):
            r = CAD_RX.match(l)
            if r:
                a = int(r.group(2))
                fr = [(a >> s) & 0xFFFF for s in (0, 16, 32, 48)]
                if sum(fr):
                    out.append((t0 + dt.timedelta(milliseconds=float(r.group(1))), fr))
    return out


PPA_RX = re.compile(r'^seq=\d+ ms=([\d.]+) \S+ phase=[IE] op=(presenter_submission|app_begin_frame|app_end_frame) ')
_PE_CACHE = {}


def present_events(arm):
    """[(t, op)] of OFXR's presenter_submission / app_begin_frame / app_end_frame records (phase I or E: a B/E pair is one
    event), local time by the file stamp. Cached per arm."""
    if arm in _PE_CACHE:
        return _PE_CACHE[arm]
    ev, seen = [], set()
    for path, t0 in flight_logs(arm):
        if not t0 or os.path.basename(path) in seen:
            continue
        seen.add(os.path.basename(path))
        for l in lines(path):
            r = PPA_RX.match(l)
            if r:
                ev.append((t0 + dt.timedelta(milliseconds=float(r.group(1))), r.group(2)))
    _PE_CACHE[arm] = ev
    return ev


def subs_per_app(ev, spans):
    """THE FG cadence of the read-outs (audit C1, 2026-12-08): presenter submissions per application frame inside the
    spans [(start, end)], from present_events. An application frame = app_begin_frame (app_end_frame when the log has no
    begin record). 3.00 = x3 on every frame. Only phase I / E records count: OFXR writes app_begin_frame as a B and an E
    record, so block 2's old reader (every record) gave half this number (a1_on1 1.37 there = 2.55 here, the others
    1.50 = ~2.99). None without an application frame."""
    has_begin = any(o == 'app_begin_frame' for _, o in ev)
    app_op = 'app_begin_frame' if has_begin else 'app_end_frame'
    inw = lambda t: any(s <= t <= e for s, e in spans)
    p = sum(1 for t, o in ev if o == 'presenter_submission' and inw(t))
    a = sum(1 for t, o in ev if o == app_op and inw(t))
    return p / a if a else None


def present_per_app(arm, bl):
    """[(word, subs_per_app)] per block window (the G13 live-switch check)."""
    ev = present_events(arm)
    return [(w, subs_per_app(ev, [(s, e)])) for lab, w, s, e, _ in bl]


# ---------------------------------------------------------------------------------------------------- outside causes
FG_SHARE_TOL = 20.0     # points: two arms whose DCS-in-front share differs by more than this are not comparable


def foreground(arm, spans=None):
    """The rig's foreground sampler (foreground.tsv: time, foreground = process, ..., dcsForeground) inside spans (all
    samples when None): dict(n, dcs = % of samples with DCS in front, top = most frequent process, top_pct), or None when
    the arm has no foreground.tsv (unknown: never a reason to exclude). Window titles are never read (private)."""
    rows = tsv(first(os.path.join(arm, 'foreground.tsv'), os.path.join(arm, 'live-logs', 'foreground.tsv')) or '')
    if not rows:
        return None
    cnt, dcs, n = {}, 0, 0
    for r in rows:
        try:
            t = naive(r.get('time', ''))
        except ValueError:
            continue
        if spans is not None and not any(s <= t <= e for s, e in spans):
            continue
        proc = (r.get('foreground') or '?').strip() or '?'
        n += 1; cnt[proc] = cnt.get(proc, 0) + 1
        if (r.get('dcsForeground') or '').strip().lower() == 'true' or (not (r.get('dcsForeground') or '').strip() and proc.lower() == 'dcs'):
            dcs += 1
    keep = bool(run_json(arm).get('keepDcsFront'))
    if not n:
        return dict(n=0, dcs=None, top=None, top_pct=None, keep=keep)
    top = max(cnt, key=cnt.get)
    return dict(n=n, dcs=100.0 * dcs / n, top=top, top_pct=100.0 * cnt[top] / n, keep=keep)


def fg_text(f):
    if f is None:
        return 'foreground unknown (no foreground.tsv)'
    if not f['n']:
        return 'foreground: no sample in the windows'
    return (f'foreground: DCS in front {f["dcs"]:.0f} % of {f["n"]} samples, top process {f["top"]} ({f["top_pct"]:.0f} %)'
            + (', rig kept DCS in front (keepDcsFront)' if f.get('keep') else ''))


def fg_confound(fa, fb):
    """'' when two foreground conditions are comparable (or either is unknown), else the reason (coordinator rule
    2026-12-08: a different top process, or DCS-in-front shares more than FG_SHARE_TOL points apart)."""
    if not fa or not fb or not fa['n'] or not fb['n']:
        return ''
    if fa.get('keep') and fb.get('keep'):
        return ''          # the rig kept DCS in front (keepDcsFront): windows that lost it are dirty instead (dcs_not_front)
    why = []
    if fa['top'] != fb['top']:
        why.append(f'top process {fa["top"]} vs {fb["top"]}')
    if abs(fa['dcs'] - fb['dcs']) > FG_SHARE_TOL:
        why.append(f'DCS in front {fa["dcs"]:.0f} % vs {fb["dcs"]:.0f} % (> {FG_SHARE_TOL:.0f} points)')
    return '; '.join(why)


DCS_FRONT_MAX_OFF = 10.0   # % of a window's samples: with keepDcsFront, DCS not in front for more than this = dirty


def dcs_not_front(arm, s, e):
    """'' or the dirty reason of a window: DCS not in front for more than DCS_FRONT_MAX_OFF % of the window's foreground
    samples. Since 2026-12-09 (GO/NO-GO audit) this holds for EVERY arm that has a foreground.tsv, not only the arms the rig
    kept in front (block 1 ran with PickerHost in front in ~99 % of the samples and its windows were read as clean). An arm
    with no foreground.tsv is unknown, never a reason to exclude."""
    f = foreground(arm, [(s, e)])
    if f and f['n'] and 100.0 - f['dcs'] > DCS_FRONT_MAX_OFF:
        return f'DCS not in front ({100.0 - f["dcs"]:.0f} % of {f["n"]} samples, top {f["top"]})'
    return ''


USER_LEAD_S = 30        # ab_verdict's user rule: activity from 30 s before a block's mark to its end makes it dirty
_UA_CACHE = {}


def user_activity(arm):
    """Times of the user's last input from the runner's "note: the user was active N s ago" lines of steps.log (next to
    the arm or one level up; this arm's lines only): note time - N s (ab_verdict.py's rule)."""
    if arm in _UA_CACHE:
        return _UA_CACHE[arm]
    st = os.path.join(arm, 'steps.log')
    if not os.path.exists(st):
        st = os.path.join(os.path.dirname(arm), 'steps.log')
    name = os.path.basename(os.path.normpath(arm)); acts = set()
    for l in lines(st):
        m = re.match(r'^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d) (\S+) note: the user was active (\d+) s ago', l)
        if m and m.group(2) == name:
            acts.add(dt.datetime.strptime(m.group(1), '%Y-%m-%d %H:%M:%S') - dt.timedelta(seconds=int(m.group(3))))
    _UA_CACHE[arm] = sorted(acts)
    return _UA_CACHE[arm]


def user_in(arm, mark, end):
    """[times] of user input within [mark - USER_LEAD_S, end]."""
    lo = mark - dt.timedelta(seconds=USER_LEAD_S)
    return [a for a in user_activity(arm) if lo <= a <= end]


def build_id(arm):
    """The build an arm flew: the round's preflight.md (release manifest commit + every "stamp ... sha" line) plus
    run.json ofxrFlownSha256, hashed to 12 hex digits; None when neither is found (fixtures, old rounds)."""
    import hashlib
    rnd = os.path.dirname(os.path.dirname(os.path.normpath(arm))) if os.path.basename(os.path.dirname(os.path.normpath(arm))) == 'rig' \
        else os.path.dirname(os.path.normpath(arm))
    parts = [l.strip() for l in lines(os.path.join(rnd, 'preflight.md')) if l.startswith('| release manifest') or l.startswith('| stamp ')]
    o = run_json(arm).get('ofxrFlownSha256')
    if o:
        parts.append('ofxr ' + str(o))
    if not parts:
        return None
    return hashlib.sha1('\n'.join(parts).encode('utf-8')).hexdigest()[:12]


# ---------------------------------------------------------------------------------------------------- hitches
HITCH_MERGE_S = 4.0     # spike lines closer than this are one hitch event
HITCH_MIN_EXCESS = 3    # a hitch KILL needs at least this many more merged events in ON than in OFF ...
HITCH_ALPHA = 0.05      # ... and the exposure-weighted Poisson (conditional binomial) test at 95 %, one-sided


def hitch_events(pf, legs, spans):
    """Merged hitch events inside spans: perf p95 lines over max(2 x median, median + 20 ms), leg warm-up lines left
    out of both (leg_warmup), lines within HITCH_MERGE_S s of each other merged. -> ([(t, max p95)], median)."""
    warm = leg_warmup(pf, legs)
    pfw = [x for i, x in enumerate(pf) if i not in warm]
    if not pfw:
        return [], None
    base = statistics.median(p for _, _, p in pfw)
    lim = max(2 * base, base + 20)
    hits = sorted((t, p) for t, _, p in pfw if p > lim and any(s <= t <= e for s, e in spans))
    ev = []
    for t, p in hits:
        if ev and (t - ev[-1][2]).total_seconds() <= HITCH_MERGE_S:
            ev[-1] = (ev[-1][0], max(ev[-1][1], p), t)
        else:
            ev.append((t, p, t))
    return [(t, p) for t, p, _ in ev], base


def poisson_more(n_on, t_on, n_off, t_off):
    """One-sided p of 'ON has a higher hitch rate than OFF': given n = n_on + n_off events, n_on ~ Binomial(n,
    t_on / (t_on + t_off)) under equal rates (exposure-weighted). 1.0 when no event or no exposure."""
    import math
    n = n_on + n_off
    if n == 0 or t_on <= 0 or t_off <= 0:
        return 1.0
    q = t_on / (t_on + t_off)
    return sum(math.comb(n, k) * q ** k * (1 - q) ** (n - k) for k in range(n_on, n + 1))


def hitch_verdict(ev_on, min_on, ev_off, min_off):
    """(kill?, text): KILL needs >= HITCH_MIN_EXCESS more merged events in ON than OFF and the Poisson p < HITCH_ALPHA."""
    p = poisson_more(len(ev_on), min_on, len(ev_off), min_off)
    kill = len(ev_on) - len(ev_off) >= HITCH_MIN_EXCESS and p < HITCH_ALPHA
    fmt = lambda ev: ', '.join(f'{t:%H:%M:%S} ({v:.0f} ms)' for t, v in ev[:12]) + (' ...' if len(ev) > 12 else '') or 'none'
    return kill, (f'hitch events (merged within {HITCH_MERGE_S:.0f} s): ON {len(ev_on)} in {min_on:.1f} min, OFF {len(ev_off)} in {min_off:.1f} min, '
                  f'one-sided Poisson p {p:.3f} (kill: >= {HITCH_MIN_EXCESS} more in ON and p < {HITCH_ALPHA}) -> {"KILL" if kill else "no kill"}; '
                  f'ON at {fmt(ev_on)}; OFF at {fmt(ev_off)}')


def block_windows(mk, rx, settle):
    """[(label, word, start, end, mark)] for marks matching rx (group 'w' = the arm word); end = the next mark."""
    out = []
    for i, (t, lab) in enumerate(mk):
        m = re.match(rx, lab)
        if m and i + 1 < len(mk):
            out.append((lab, m.group('w'), t + dt.timedelta(seconds=settle), mk[i + 1][0], t))
    return out


# audit1 (2026-12-09, AUDIT F5): the generator writes the NEXT block's key a few hundred ms before that block's mark, and
# the engine can apply it (log a switch / state line) before the mark: block 21 / 23 of the 1038 submit flight did, 76 / 49 ms
# early. A state / engagement check of a block therefore looks only at its measured window: after the settle, up to
# STATE_END_MARGIN_S before the next mark (the factorial's CONFIRM_BEFORE_S / ENG_END_MARGIN_S) and, when the rig's
# live-writes.tsv is there, up to WRITE_GUARD_S before the first key write inside the window. A wrong state inside that
# window still fails.
STATE_END_MARGIN_S = 2.0
WRITE_GUARD_S = 0.25


def live_writes(arm):
    """Sorted write times (naive local) of the rig's key writes (live-writes.tsv: time, file, setting); [] when absent."""
    out = []
    for l in lines(os.path.join(arm, 'live-writes.tsv')):
        p = l.split('\t')
        if p and p[0][:4].isdigit():
            try:
                out.append(naive(p[0]))
            except ValueError:
                pass
    return sorted(out)


def state_end(s, e, writes=()):
    """End of the state-check window [s, end] of a block whose window is [s, e] (s = mark + settle, e = next mark):
    e - STATE_END_MARGIN_S, and no later than WRITE_GUARD_S before the first key write after s; never before s."""
    end = e - dt.timedelta(seconds=STATE_END_MARGIN_S)
    w = [t for t in writes if s < t <= e]
    if w:
        end = min(end, w[0] - dt.timedelta(seconds=WRITE_GUARD_S))
    return max(s, end)


# ---------------------------------------------------------------------------------------------------- per item
def r_aa(c, it, n_needed, extra=()):
    arms = [a for x in it['arms'] for a in c.newest(it['name'], x['name'])] + list(extra)
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    notes = []
    fgon = [os.path.basename(a) for a in arms if profile_framegen(a) not in (None, 'Off')]
    if fgon:
        return 'NO DATA', [f'frame generation was not Off in {", ".join(fgon)} (profile.json): not the lab A/A'], arms
    code, out = c.run(it['name'], 'launchvar', arms + ['--metric', 'rt', '--target', str(G11_TARGET_MS)])
    if code is None:
        return 'TOOL MISSING', ['launchvar.py'], []
    det = tail(out, 9)
    if code == 3 or len(arms) < n_needed:
        return 'NO DATA', [f'{len(arms)} launch(es) with A/A windows: G11 needs >= {n_needed} (launchvar INVALID below 3)'] + det, arms
    m = re.search(r'within-launch sd ([\d.]+) ms.*?between-launch sd ([\d.]+) ms, ICC ([\d.]+)', out, re.S)
    n3 = re.search(r'MDE of a launch-vs-launch A/B[^\n]*?n=3: ([\d.]+)', out)
    if not n3:
        return 'NO DATA', ['no launch-vs-launch MDE line'] + det, arms
    mde = float(n3.group(1))
    notes.append((f'within sd {m.group(1)} ms, between sd {m.group(2)} ms (from {len(arms)} launches: df {len(arms) - 1}, a rough '
                  f'estimate), ICC {m.group(3)}') if m else 'no sd line')
    notes.append(f'MDE of a launch-vs-launch A/B with 3 launches per arm: {mde:.3f} ms (limit {G11_TARGET_MS} ms; lab profile, FG off: '
                 f'not an MDE for FG starts) -> ' + ('A/B across launches usable' if mde <= G11_TARGET_MS else 'stop A/B across launches: alternate inside one launch'))
    if extra:
        notes.append('launches: ' + ', '.join(os.path.basename(a) for a in arms) + ' (instr: its 6 A/A windows before the first toggle)')
    fgs = [(os.path.basename(a), foreground(a)) for a in arms]
    notes += [f'{n}: {fg_text(f)}' for n, f in fgs]
    back = [n for n, f in fgs if f and f['n'] and f['dcs'] is not None and 100.0 - f['dcs'] > DCS_FRONT_MAX_OFF]
    if back:
        return 'NOT RESOLVED', notes + [f'DCS was not in front (> {DCS_FRONT_MAX_OFF:.0f} % of the samples) in {', '.join(back)}: the launch variance of a background DCS is not the instrument check (GO/NO-GO audit 2026-12-09)'] + det, arms
    conf = [f'{fgs[0][0]} vs {n}: {w}' for n, f in fgs[1:] for w in [fg_confound(fgs[0][1], f)] if w]
    if conf:
        return 'NOT RESOLVED', notes + ['launches not comparable (foreground differs): ' + '; '.join(conf)] + det, arms
    return ('PASS' if mde <= G11_TARGET_MS else 'KILL'), notes + det, arms


PH = re.compile(r'\s*gpu passes: ([\d.]+) ms/frame exclusive GPU time in passes')
PROW = re.compile(r'\s{3,}(\S.*?)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s*$')


def pass_tables(tl):
    """[(t, total, {kind: (gpu ms, cpu ms)})] of the module's "gpu passes:" tables (passtab.py's format)."""
    out, cur = [], None
    for t, l in tl:
        body = l[TS.match(l).end():]
        m = PH.match(body)
        if m:
            cur = (t, float(m.group(1)), {}); out.append(cur); continue
        if cur is not None:          # as passtab.py: rows belong to the last table head
            r = PROW.match(body)
            if r and 'pass kind' not in l:
                cur[2][r.group(1).strip()] = (float(r.group(2)), float(r.group(7)))
    return out


def r_cad(c, it):
    """G13 in one DCS start: 60 s blocks x2 x3 x3 x2 (OFXR [ofxr] triple_frame_gen written live in the flown copy; read by
    the session's 250 ms poll, through 0157's watcher). Settle 10 s after each switch, then the tables written after it."""
    arms = [a for x in it['arms'] for a in c.newest(it['name'], x['name'])]
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    arm = arms[0]
    mk = marks(arm)
    bl = block_windows(mk, r'^block \d+ .*?(?P<w>x[23])$', 10)
    if not bl:
        return 'NO DATA', ['no "block k ... x2|x3" marks (one-launch ABBA schedule not flown)'], arms
    # the multiplier really changed live: OFXR's cadence-3 share per block
    cad = cadence_seconds(arm)
    share = []
    for lab, w, s, e, _ in bl:
        fr = [f for t, f in cad if s <= t <= e]
        tot = sum(sum(f) for f in fr)
        share.append((w, 100.0 * sum(f[2] for f in fr) / tot if tot else None))
    s2 = [v for w, v in share if w == 'x2' and v is not None]; s3 = [v for w, v in share if w == 'x3' and v is not None]
    notes = ['cadence-3 share per block (OFXR result=6): ' + ', '.join(f'{w} {"-" if v is None else f"{v:.0f} %"}' for w, v in share)]
    if not cad:
        # the profile flies a fixed multiplier (adaptive_frame_gen=0): OFXR writes no result=6 record. Confirm the live switch by
        # presented frames per application frame instead: x3 = 3.00 exactly; x2 = 2 plus repeats when DCS is under half the refresh.
        ppa = present_per_app(arm, bl)
        notes = ['presented / application frames per block (adaptive off, no result=6): '
                 + ', '.join(f'{w} {"-" if v is None else f"{v:.2f}"}' for w, v in ppa)]
        p2 = [v for w, v in ppa if w == 'x2' and v is not None]; p3 = [v for w, v in ppa if w == 'x3' and v is not None]
        if not p2 or not p3:
            return 'NO DATA', notes + ['no presenter/app frame records in a block: the live multiplier cannot be confirmed'], arms
        if min(p3) < 2.9 or min(p3) - max(p2) < 0.3:
            return 'NO DATA', notes + ['x3 blocks not clearly at 3 presented frames per app frame: the live triple_frame_gen was '
                                       'not applied, the blocks do not compare x2 with x3'], arms
    elif not s2 or not s3:
        return 'NO DATA', notes + ['no OFXR cadence record in a block: the live multiplier cannot be confirmed'], arms
    elif min(s3) - max(s2) < 50:
        return 'NO DATA', notes + ['x3 blocks not clearly at cadence 3 (< 50 points above every x2 block): the live triple_frame_gen '
                                   'was not applied, the blocks do not compare x2 with x3'], arms
    tl = timed(arm, lines(qvlog(arm)))
    tabs = pass_tables(tl)
    per = []
    for lab, w, s, e, mt in bl:
        ts = [x for x in tabs if s + dt.timedelta(seconds=10) <= x[0] <= e + dt.timedelta(seconds=0.5)]
        per.append((w, ts))
    if any(not ts for _, ts in per):
        return 'NO DATA', notes + [f'a block without a "gpu passes:" table after its settle ([Suite] GpuPassTiming, PassTimelineSec): '
                                   f'{[len(ts) for _, ts in per]}'], arms

    def mean_block(ts):
        kinds = {}
        for _, tot, k in ts:
            for name, (g, cpu) in k.items():
                kinds.setdefault(name, []).append((g, cpu))
        return statistics.fmean(t for _, t, _ in ts), {n: (statistics.fmean(v[0] for v in vs), statistics.fmean(v[1] for v in vs)) for n, vs in kinds.items()}
    b2 = [mean_block(ts) for w, ts in per if w == 'x2']; b3 = [mean_block(ts) for w, ts in per if w == 'x3']
    pairs = list(zip(b2, b3))
    tot_d = [b[0] - a[0] for a, b in pairs]
    notes.append(f'{len(pairs)} x2/x3 block pairs (ABBA in one launch); total GPU in passes x3 - x2: '
                 + ', '.join(f'{d:+.3f}' for d in tot_d) + ' ms/frame')
    kinds = sorted(set(k for a, b in pairs for k in a[1]) & set(k for a, b in pairs for k in b[1]))
    rows = []
    for k in kinds:
        dg = [b[1][k][0] - a[1][k][0] for a, b in pairs if k in a[1] and k in b[1]]
        dc = [b[1][k][1] - a[1][k][1] for a, b in pairs if k in a[1] and k in b[1]]
        if len(dg) != len(pairs):
            continue
        cons = all(x > 0 for x in dg) or all(x < 0 for x in dg)
        rows.append((abs(statistics.fmean(dg)), k, statistics.fmean(dg), statistics.fmean(dc), cons))
    rows.sort(reverse=True)
    notes += ['| pass kind | GPU ms x3 - x2 | CPU ms x3 - x2 | every pair agrees |', '|---|---|---|---|']
    notes += [f'| {k} | {g:+.3f} | {cpu:+.3f} | {"yes" if cons else "no"} |' for _, k, g, cpu, cons in rows[:12]]
    notes.append('G13 report only: a pass counts as moved only if every pair agrees')
    return 'REPORT', notes, arms


def copy_window(c, item, arm, tag):
    """G9 / A3 number: OFXR copy GPU ms per FG-on in-flight application frame. Window = the first "win" mark + 6 s ..
    "end" mark (F1, after load, F2 and the settle), in OFXR log seconds (file stamp); the window's frames x the share of
    frames OFXR queued at cadence 2 / 3 / late (result=6) = the FG frames. Same number for G9 and the A3 decider."""
    fl = flightlog(arm)
    if not fl:
        return None, 'no OFXR flight log'
    t0 = flight_t0(fl)
    mk = marks(arm)
    st = next((t for t, lab in mk if lab.startswith('win ')), None)
    en = next((t for t, lab in mk if lab == 'end'), None)
    if not t0 or not st or not en:
        return None, f'no flight window (OFXR log stamp {"ok" if t0 else "missing"}, win mark {"ok" if st else "missing"}, end mark {"ok" if en else "missing"})'
    a0 = (st - t0).total_seconds() + 6; a1 = (en - t0).total_seconds()
    code, out = c.run(item, 'copy_gpu', [fl, '--from', f'{a0:.1f}', '--to', f'{a1:.1f}', '--json'], tag)
    if code is None:
        return None, 'copy_gpu.py missing'
    try:
        s = json.loads(out[out.index('{'):])
    except Exception:
        return None, 'copy_gpu output not JSON'
    if not s.get('frames'):
        return None, 'no copy_gpu records in the window (copy_timers=1 not in the build?)'
    copies = sum(k['copies'] for k in s['kinds'].values())
    if not copies:
        return None, 'no copy in the window: 0 ms measures nothing'
    untimed = sum(k['untimed'] for k in s['kinds'].values())
    total_us = s['total']['us_per_frame'] * s['frames']
    cad = [f for t, f in cadence_seconds(arm) if st + dt.timedelta(seconds=6) <= t <= en]
    fsum = [sum(f[i] for f in cad) for i in range(4)]
    share = (fsum[1] + fsum[2] + fsum[3]) / sum(fsum) if sum(fsum) else None
    if share is None:
        return None, 'no OFXR cadence record (result=6) in the window: the FG-on frames are unknown'
    fg_frames = s['frames'] * share
    if fg_frames < 500:
        return None, f'{fg_frames:.0f} FG-on frames in the window (< 500)'
    return dict(ms=total_us / fg_frames / 1000.0, untimed=(untimed / copies if copies else 0.0), frames=s['frames'],
                fg_frames=fg_frames, share=share, win=(a0, a1),
                kinds={k: round(v['us_per_frame'] * s['frames'] / fg_frames, 1) for k, v in s['kinds'].items()}), ''


def r_g9(c, it):
    """G9: the copy timers give a valid number (untimed < 1 %, >= 500 FG-on frames). The number itself goes to A3's
    decider (>= 0.4 ms per FG-on frame, non-foveated). No "2x bench" band: the 0.27 ms bench was invalid (REVIEW-3)."""
    res, notes, used = 'NO DATA', [], []
    verdicts = []
    for x in it['arms']:
        fg = x.get('fgMode') or ('normal' if 'normal' in x['name'] else 'foveated')
        arms = c.newest(it['name'], x['name'])
        if not arms:
            notes.append(f'{fg}: no arm folder'); continue
        used += arms
        code, out = c.run(it['name'], 'ab_verdict', [arms[0], '--budget'], '-budget-' + fg)
        if code is not None:
            notes += [f'T3 {fg}: ' + l for l in tail(out, 3)]
        if fg == 'foveated':
            code, out = c.run(it['name'], 'ofxrpath', [arms[0]], '-' + fg)
            if code is not None:
                notes += [f'critical path ({fg}): ' + l for l in tail(out, 3)]
        flown = run_json(arms[0]).get('frameGenFoveated')
        if flown is not None and bool(flown) != (fg == 'foveated'):
            notes.append(f'{fg}: the rig flew frameGenFoveated={flown} (run.json): arm not usable'); continue
        st, why = copy_window(c, it['name'], arms[0], '-' + fg)
        if not st:
            notes.append(f'{fg}: {why}'); continue
        ok = st['untimed'] < 0.01
        verdicts.append(ok)
        notes.append(f"{fg}: {st['ms']:.3f} ms GPU of copies per FG-on in-flight frame ({st['fg_frames']:.0f} of {st['frames']} "
                     f"frames in OFXR s {st['win'][0]:.0f}..{st['win'][1]:.0f}, FG share {100 * st['share']:.1f} %), untimed "
                     f"{100 * st['untimed']:.2f} % (< 1 %), per kind us/FG frame {st['kinds']} -> {'PASS' if ok else 'KILL (timers unusable)'}")
        if fg == 'normal':
            notes.append(f"A3 decider (same number): {st['ms']:.3f} ms per FG-on frame, non-foveated -> "
                         + (f'BUILD "reference instead of copy" (>= {A3_BUILD_MS} ms)' if st['ms'] >= A3_BUILD_MS else f'stays closed (< {A3_BUILD_MS} ms)')
                         + ('' if ok else ' (but untimed >= 1 %: the number is a lower bound)'))
    if verdicts:
        res = 'PASS' if all(verdicts) else 'KILL'
    notes.append('pacing change from the timers themselves is not judged (no timers-off arm): compare T3 late frames with the night A/A flights')
    return res, notes, used


BB_RX = re.compile(r'blackbox: sec=([\d.]+) frames=(\d+).*?self_us=([\d.]+)')


def r_instr(c, it):
    """G3 ship-ON: decided by the instrument's own in-process cost (self_us: the render-thread time of its callbacks,
    GPU stamp End / GetData included, diag_kit.h OnBoundary -> TakeSelf), frame-weighted over the BlackBox-only ON
    blocks, against 0.02 ms. The ABBA frame delta (3 pairs, MDE ~0.5-0.8 ms) is a gross no-regression guard only."""
    arms = c.newest(it['name'], it['arms'][0]['name'])
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    arm = arms[0]; notes = []
    fg = profile_framegen(arm)
    if fg not in (None, 'Off'):
        return 'NO DATA', [f'frame generation {fg} in profile.json: not the lab profile'], arms
    log = qvlog(arm)
    tl = timed(arm, lines(log))
    mk = marks(arm)
    on = block_windows(mk, r'^block \d+ bbox (?P<w>on|off)$', 6)
    wins = []
    for t, l in tl:
        m = BB_RX.search(l)
        if not m:
            continue
        sec = float(m.group(1))
        if any(w == 'on' and s + dt.timedelta(seconds=sec) <= t <= e + dt.timedelta(seconds=0.5) for _, w, s, e, _ in on):
            wins.append((int(m.group(2)), float(m.group(3))))
    src = 'BlackBox-only ON blocks'
    res = 'NO DATA'
    if wins:
        f = sum(n for n, _ in wins)
        self_ms = sum(n * s for n, s in wins) / f / 1000.0 if f else None
        if self_ms is not None:
            ship = self_ms <= G3_SHIP_MS
            res = 'PASS' if ship else 'KILL'
            notes.append(f'black box own cost (self_us, {src}): {1000 * self_ms:.2f} us = {self_ms:.4f} ms per frame over {len(wins)} '
                         f'windows / {f} frames -> ' + (f'ships ON (<= {G3_SHIP_MS} ms)' if ship else f'stays OFF (> {G3_SHIP_MS} ms)'))
    else:
        notes.append('no "blackbox:" line: BlackBox never ran (key not in the build, or toggle not applied)')
    code, out = c.run(it['name'], 'ab_verdict', [arm, '--a', 'off', '--b', 'on', '--group', 'bbox', '--metric', 'rt'])
    if code is not None:
        v = vline(out)
        if v:
            gross = v[4] == 'NO-GO' and v[1] > G3_GUARD_MS
            notes.append(f'ABBA guard (report; decides only a gross regression): {v[0]:+.3f} ms/frame [CI {v[1]:+.3f}..{v[2]:+.3f}], '
                         f'MDE {v[3]:.3f}, {v[4]}' + (' -> GROSS REGRESSION: stays OFF' if gross else ''))
            if gross and res != 'NO DATA':
                res = 'KILL'
        else:
            notes.append('ABBA guard: no verdict line: ' + ' | '.join(tail(out, 2)))
    if log:
        for sub in ('blackbox', 'items', 'phases'):
            code, out = c.run(it['name'], 'diag_report', [sub, log], '-' + sub)
            if code is not None:
                notes += [f'{sub}: ' + l for l in tail(out, 3)]
    return res, notes, arms


def reg_records(fl):
    """registry records (vram_status 20-25), {16,17,18: [(ms, dur_us)]} of d3d11_bridge."""
    n = {16: [], 17: [], 18: []}; recs = 0
    for l in lines(fl):
        m = re.search(r'ms=([\d.]+) .*?op=(vram_status|d3d11_bridge) result=(\d+) dur_us=(\d+)', l)
        if not m:
            continue
        r = int(m.group(3))
        if m.group(2) == 'vram_status' and 20 <= r <= 25:
            recs += 1
        elif m.group(2) == 'd3d11_bridge' and r in n:
            n[r].append((float(m.group(1)), int(m.group(4))))
    return recs, n


def r_vramreg(c, it, lazy):
    arms = c.newest(it['name'], it['arms'][0]['name'])
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    arm = arms[0]; notes = []
    fl = flightlog(arm)
    recs, n = reg_records(fl)
    code, out = c.run(it['name'], 'vram_registry', [fl] if fl else ['-'])
    if code is None:
        notes.append('vram_registry.py missing (perf/f7-vram-ofxr not merged in --repo): counts from the log only')
    elif fl:
        notes += tail(out, 8)
    snap = os.path.join(arm, 'live-logs', 'vramsnap.jsonl')
    if os.path.exists(snap):
        code, out = c.run(it['name'], 'vramsnap', [snap, '--focus', 'DCS.exe'])
        notes += ['vramsnap: ' + l for l in tail(out, 4)]
    if not lazy:
        log = qvlog(arm)
        if log:
            code, out = c.run(it['name'], 'vramcount', [log])
            notes += ['vramcount: ' + l for l in tail(out, 4)]
        res = 'REPORT' if recs else 'NO DATA'
        notes.insert(0, f'{recs} registry records (vram_status 20-25): ' + ('settles where the ~1 GB goes (compare counted vs measured)' if recs else 'none: vram_registry=1 not in the build?'))
        return res, notes, arms
    notes.insert(0, f'lazy eviction: evicted {len(n[16])}, made resident {len(n[17])}, failures {len(n[18])}; '
                    f'make-resident max {max((d for _, d in n[17]), default=0)} us')
    if n[18]:
        return 'KILL', notes + ['a failure sends OFXR back to 60 s destroy for the session: kill path seen'], arms
    if not n[16]:
        return 'NO DATA', notes + ['no lazy swapchain went idle long enough: inconclusive'], arms
    # LIVE_PLAN C: kill on a hitch. perf p95 within -10..+12 s of every eviction / re-residency (OFXR ms -> local time)
    t0 = flight_t0(fl)
    pf = perf_p95(timed(arm, lines(qvlog(arm))))
    if not t0 or not pf:
        return 'NO DATA', notes + [f'hitch check impossible ({"no OFXR log stamp" if not t0 else "no perf lines"}): LIVE_PLAN needs it'], arms
    hits = []
    for r in (16, 17):
        for ms, _ in n[r]:
            h, mx, base = hitch_at(pf, t0 + dt.timedelta(milliseconds=ms), leg_starts(arm))
            if h:
                hits.append(f'result {r} at OFXR {ms / 1000:.1f} s: p95 {mx:.1f} ms vs median {base:.1f}')
    if hits:
        return 'KILL', notes + ['hitch: ' + '; '.join(hits[:4])], arms
    return 'PASS', notes + ['no perf p95 spike within -10..+12 s of an eviction / re-residency; compare lazy_runtime live bytes '
                            'and DCS usage with the vramreg flight (same schedule)'], arms


TRIM10 = re.compile(r'dxgi trim: #\d+ \+10 s: local usage [\d.]+ MB \(([+-]?[\d.]+) MB vs before')


TRIM_PASS, TRIM_KILL = -100.0, -50.0   # MB, as trim2 (readout_block3)


def r_trim(c, it):
    """H: dxgi_trim.h:105/123: '#k at flight +N s: local usage ...' then '#k +2 s / +10 s: local usage F MB (G MB vs before
    the call)'. A hitch (perf p95 within -10..+12 s of the call) is checked first: KILL; no +10 s line -> NO DATA.
    2026-12-09 (GO/NO-GO audit finding 1): DCS itself drops 2.4-2.8 GB around FLY +50..80 s, so a drop after the trim is
    not the trim's. Without a control arm (an item arm named *_ctl / *_control, no trim, same FLY offset) the verdict is
    never PASS: NOT RESOLVED (no control); with one the rule is trim2's (+2 s and net <= -100 MB PASS, both > -50 MB KILL).
    A KILL for "nothing freed" or a hitch stands without a control (nothing dropped even with DCS's own drop)."""
    arms = c.newest(it['name'], it['arms'][0]['name'])
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    cname = next((x['name'] for x in it['arms'] if x['name'].endswith(('_ctl', '_control'))), None)
    ctl = c.newest(it['name'], cname) if cname else []
    tl = timed(arms[0], lines(qvlog(arms[0])))
    tr = [(t, l) for t, l in tl if 'dxgi trim:' in l]
    if not tr:
        return 'NO DATA', ['no "dxgi trim:" line ([Dev] TrimAfterFlySec not in the build, or no 70 s of steady flight)'], arms
    notes = [l.strip() for _, l in tr[:6]]
    fire = next(((t, l) for t, l in tr if ' at flight +' in l), None)
    d10 = next((float(m.group(1)) for _, l in tr for m in [TRIM10.search(l)] if m), None)
    d2 = next((float(m.group(1)) for _, l in tr for m in [re.search(r'dxgi trim: #\d+ \+2 s: local usage [\d.]+ MB \(([+-]?[\d.]+) MB vs before', l)] if m), None)
    pf = perf_p95(tl)
    hitch = False
    if fire and pf:
        hitch, mx, base = hitch_at(pf, fire[0], leg_starts(arms[0]))
        notes.append(f'frame-time p95 within -{HITCH_BEFORE}..+{HITCH_AFTER} s of the trim: max {mx if mx is not None else 0:.1f} ms '
                     f'vs flight median {base if base is not None else 0:.1f}')
    elif fire:
        notes.append('no perf lines: hitch not checked')
    used = arms + ctl
    if hitch:
        return 'KILL', notes + ['a perf p95 spike at the trim (kill: a hitch)'] + ([f'+10 s: {d10:+.0f} MB'] if d10 is not None else []), used
    if not fire:
        return 'NO DATA', notes + ['no "at flight +" line: the call itself is not logged'], used
    if d10 is None:
        return 'NO DATA', notes + ['no "+10 s: local usage" line (DCS closed within 10 s of the call?)'], used
    if not pf:
        return 'NO DATA', notes + [f'+10 s: {d10:+.0f} MB, but no perf line: the hitch rule cannot be checked'], used
    if d10 > TRIM_KILL and (d2 is None or d2 > TRIM_KILL):
        return 'KILL', notes + [f'+10 s: {d10:+.0f} MB (kill: > {TRIM_KILL:.0f} MB; nothing freed even with DCS\'s own drop)'], used
    if not ctl:
        return 'NOT RESOLVED', notes + [f'+10 s: {d10:+.0f} MB, but NO CONTROL arm: DCS frees 2.4-2.8 GB by itself around FLY +50..80 s, so the drop may not be the trim\'s '
                                        f'(trim2 has the control; GO/NO-GO audit 2026-12-09)'], used
    # the control: the same FLY offset in the no-trim start (vram lines interpolated)
    cl = timed(ctl[0], lines(qvlog(ctl[0])))
    cf = leg_starts(ctl[0]); n = int(re.search(r'at flight \+(\d+) s', fire[1]).group(1)) if re.search(r'at flight \+(\d+) s', fire[1]) else None
    vr = sorted((s, int(m.group(1))) for s, l in cl for m in [re.search(r' vram: DCS uses (\d+) of', l)] if m)

    def at(t):
        for (s0, v0), (s1, v1) in zip(vr, vr[1:]):
            if s0 <= t <= s1:
                return v0 + (t - s0).total_seconds() / max(1e-9, (s1 - s0).total_seconds()) * (v1 - v0)
        return None
    dctl = None
    if cf and n is not None:
        a, b = at(cf[0] + dt.timedelta(seconds=n + 10)), at(cf[0] + dt.timedelta(seconds=n))
        dctl = round(a - b) if a is not None and b is not None else None
    if dctl is None:
        return 'NOT RESOLVED', notes + [f'+10 s: {d10:+.0f} MB; control {cname} flown but no vram lines or FLY time around FLY +{n} s: no matched control window'], used
    net = d10 - dctl
    notes.append(f'+2 s {f"{d2:+.0f}" if d2 is not None else "-"} MB; +10 s {d10:+.0f} MB; control {dctl:+d} MB; net {net:+.0f} MB (pass: +2 s and net <= {TRIM_PASS:.0f} MB)')
    if d2 is not None and d2 <= TRIM_PASS and net <= TRIM_PASS:
        return 'PASS', notes, used
    if (d2 is None or d2 > TRIM_KILL) and net > TRIM_KILL:
        return 'KILL', notes + ['the trim frees nothing beyond what DCS does itself'], used
    return 'NOT RESOLVED', notes + [f'between PASS (<= {TRIM_PASS:.0f} MB) and KILL (> {TRIM_KILL:.0f} MB)'], used


def r_fardepth(c, it):
    """D: the mask must be on (fixation_depth.h:6799 'overlay mask on (FarDepthOverlayMask=1)'), else NO DATA;
    'overlay mask unavailable' (6803: the HDR pair pushed as before) or 'far depth: off' -> KILL. 'cannot be read in
    place' (far_depth.h:718) is the scratch-copy fallback: same mask, more memory (allowed)."""
    arms = c.newest(it['name'], it['arms'][0]['name'])
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    ls = [l for l in lines(qvlog(arms[0])) if 'far depth:' in l]
    shots = sorted(glob.glob(os.path.join(arms[0], 'hud*.png')))
    notes = [l.strip()[:220] for l in ls[-6:]] + [f'shots: {", ".join(os.path.basename(s) for s in shots) or "none"}']   # the LAST lines (review (g))
    if not ls:
        return 'NO DATA', notes + ['no "far depth:" line (Far depth off in the profile?)'], arms
    if any('far depth: off' in l for l in ls):
        return 'KILL', notes, arms
    if any('far depth: overlay mask unavailable' in l for l in ls):
        return 'KILL', notes + ['overlay mask unavailable: the HDR pair was pushed as before'], arms
    if not any('far depth: overlay mask on (FarDepthOverlayMask=1)' in l for l in ls):
        return 'NO DATA', notes + ['no "far depth: overlay mask on (FarDepthOverlayMask=1)" line: the mask was not on'], arms
    fr = [int(m.group(1)) for l in ls for m in [re.search(r'far depth: frames (\d+)', l)] if m]
    ov = [int(m.group(1)) for l in ls for m in [re.search(r'overlay arms (\d+)', l)] if m]
    notes.append(f'far depth frames {max(fr) if fr else 0}, overlay arms {max(ov) if ov else 0}')
    if not fr or max(fr) == 0:
        return 'NO DATA', notes + ['Far depth idle in this flight (frames 0 or no frames line): mask not exercised'], arms
    fb = sum('cannot be read in place' in l for l in ls)
    vr = [l for l in lines(qvlog(arms[0])) if ' vram: DCS uses' in l]
    if vr:
        notes.append('vram: ' + vr[-1].strip()[:160])
    notes.append(f'post-in-place scratch fallbacks {fb} (allowed: same mask, more memory); the pilot looks at the HUD in the shots')
    return 'PILOT CHECK', notes, arms


def r_heavy(c, it, heavy_mission=''):
    arms = c.newest(it['name'], it['arms'][0]['name'])
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    arm = arms[0]; notes = []; states = []
    flown = next((m.group(1).strip() for l in lines(os.path.join(arm, 'dcs.log')) for m in [re.search(r'Dispatcher \(Main\): loadMission (.+)$', l)] if m), '')
    if heavy_mission and flown and os.path.basename(flown).lower() != os.path.basename(heavy_mission).lower():
        return 'NO DATA', [f'flown mission {os.path.basename(flown)} is not the heavy mission {os.path.basename(heavy_mission)} (dcs.log)'], arms
    notes.append(f'mission flown (dcs.log): {os.path.basename(flown) or "not found"}'
                 + (' - the default Germany ramp: G7 weak' if 'census_f4_germany_f2' in flown.lower() else ''))
    passes = first(*glob.glob(os.path.join(arm, '**', 'gap_passes.csv'), recursive=True))
    jobs = [('mainstacks', 'stacks', ['main'], 'G7'), ('dpcisr', 'stacks', ['kernel'], 'G5'), ('rtmiss', 'stacks', ['miss'], 'R1.4B'),
            ('gpuqueue', 'gpuqueue', [], 'G2')]
    for prof, tool, pre, gap in jobs:
        d = os.path.join(arm, f'etw-{prof}')
        dump = os.path.join(d, 'dump.txt')
        st = os.path.join(d, 'status.json')
        if not os.path.exists(dump):
            why = ''
            if os.path.exists(st):
                try:
                    why = json.load(open(st, encoding='utf-8-sig')).get('why', '')
                except Exception:
                    pass
            notes.append(f'{gap} {prof}: no dump.txt ({why or "capture or -ExportOnly missing"})'); states.append(('NO DATA', gap)); continue
        args = pre + [dump] + (['--passes', passes] if tool == 'gpuqueue' and passes else [])
        code, out = c.run(it['name'], tool, args, '-' + prof)
        inv = code == 3 or 'INVALID' in out
        states.append(('INVALID' if inv else 'REPORT', gap))
        notes += [f'{gap} {prof}: ' + l for l in tail(out, 3)]
    sq = first(*glob.glob(os.path.join(arm, 'nsys', '*.sqlite')))
    if sq and passes:
        code, out = c.run(it['name'], 'nsys_passes', [sq, '--passes', passes])
        states.append(('INVALID' if code == 3 else 'REPORT', 'G4')); notes += ['G4 nsys: ' + l for l in tail(out, 3)]
    else:
        notes.append(f'G4 nsys: {"no sqlite export" if not sq else "no gap_passes.csv"}'); states.append(('NO DATA', 'G4'))
    code, out = c.run(it['name'], 'loadprobe', [arm if os.path.exists(os.path.join(arm, 'dcs.log')) else os.path.join(arm, 'live-logs')])
    if code is not None:
        notes += ['loadCache probe: ' + l for l in tail(out, 2)]
    inv = [g for s, g in states if s == 'INVALID']; nod = [g for s, g in states if s == 'NO DATA']
    base = 'REPORT' if any(s == 'REPORT' for s, _ in states) else ('INVALID' if inv else 'NO DATA')
    extra = ', '.join(x for x in ([f'{len(inv)} INVALID: {"/".join(inv)}'] if inv else []) + ([f'{len(nod)} NO DATA: {"/".join(nod)}'] if nod else []))
    res = f'{base} ({extra})' if extra and base == 'REPORT' else base
    return res, notes, arms


def tsv(path):
    ls = lines(path)
    if not ls:
        return []
    h = ls[0].split('\t')
    return [dict(zip(h, l.split('\t'))) for l in ls[1:] if l.strip()]


def r_vramhog(c, it):
    """G5: over-budget samples counted only while flying and >= 120 s after FLY / a non-flying phase (the guard's grace,
    vramguard.ps1 GraceSec): a ramp inside the grace is not a silent guard."""
    arms = c.newest(it['name'], it['arms'][0]['name'])
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    arm = arms[0]; notes = []
    g = first(os.path.join(arm, 'live-logs', 'vram-guard.txt'), os.path.join(arm, 'vram-guard.txt'))
    gl = lines(g)
    closed = any('window close' in l for l in gl)
    rows = tsv(first(os.path.join(arm, 'live-logs', 'vram.tsv'), os.path.join(arm, 'vram.tsv')))
    head, judged, since = [], [], None
    for r in rows:
        try:
            t = naive(r.get('time', ''))
        except ValueError:
            t = None
        if r.get('phase') != 'flying' or t is None:
            since = None
        elif since is None:
            since = t
        v = r.get('dcsHeadroomMiB')
        if v in (None, ''):
            continue
        head.append(float(v))
        if since is not None and (t - since).total_seconds() >= GUARD_GRACE_S:
            judged.append((t, float(v)))
    # seconds, not samples (audit M4): the longest contiguous over-budget run, each sample counted for the time to the
    # next judged sample (capped at 2 x the median spacing, so a gap does not count as over budget)
    gaps = [(b[0] - a[0]).total_seconds() for a, b in zip(judged, judged[1:])]
    step = statistics.median(gaps) if gaps else 1.0
    over = 0.0; run = 0.0
    for i, (t, h) in enumerate(judged):
        dur = min(gaps[i], 2 * step) if i < len(gaps) else step
        if h < -512 and (i == 0 or gaps[i - 1] <= 2 * step or run == 0):
            run += dur; over = max(over, run)
        elif h < -512:
            run = dur; over = max(over, run)
        else:
            run = 0.0
    judged = [h for _, h in judged]
    hog = tsv(os.path.join(arm, 'vramhog', 'hog-steps.tsv'))
    held = [int(m.group(1)) for r in hog for m in [re.search(r'held_mb=(\d+)', r.get('status', ''))] if m]
    crash = glob.glob(os.path.join(arm, '*.crash'))
    notes.append(f'guard lines {len(gl)}, closed DCS: {closed}; headroom samples {len(head)} ({len(judged)} flying past the '
                 f'{GUARD_GRACE_S} s grace), min {min(head) if head else "n/a"} MB, longest contiguous run < -512 MB past the grace: {over:.0f} s; hog held max '
                 f'{max(held) if held else 0} MB; crash files {len(crash)}')
    notes += [l.strip()[:200] for l in gl[-3:]]
    if not rows and not gl and not hog:
        return 'NO DATA', notes, arms
    if crash or (over > 40 and not closed):
        return 'KILL', notes + ['kill: a crash, or > 40 s of contiguous over-budget past the grace without the guard acting'], arms
    if closed:
        return 'PASS', notes + ['the guard closed DCS under sustained over-budget (expected G5 outcome)'], arms
    return 'REPORT', notes + ['the guard was not exercised (no sustained over-budget past the grace): inconclusive'], arms


def dfr_metrics(arm):
    """Medians inside the arm's marked "win" windows only (mark + 4 s .. next mark): no load, F2 or menu seconds."""
    tl = timed(arm, lines(qvlog(arm)))
    ws = [(s, e) for _, _, s, e, _ in block_windows(marks(arm), r'^win \d+(?P<w>)', 4)]
    inw = (lambda t: any(s <= t <= e for s, e in ws)) if ws else (lambda t: False)
    rt_w = rt_f = 0.0; fps = []; gp = []; dl = []
    for t, l in tl:
        if not inw(t):
            continue
        m = re.search(r'small exact2:.*?frames=(\d+) rt_us/f=([\d.]+)', l)
        if m and int(m.group(1)) > 20:
            rt_w += int(m.group(1)) * float(m.group(2)); rt_f += int(m.group(1))
        m = re.search(r'perf: fps=([\d.]+)', l)
        if m:
            fps.append(float(m.group(1)))
        m = re.search(r'gpu passes: ([\d.]+) ms/frame', l)
        if m:
            gp.append(float(m.group(1)))
        body = l[TS.match(l).end():]
        m = re.match(r'^\s{3,}(\S.*?(?:DLSS|Dlss|dlss|Upscal|upscal).*?)\s+([\d.]+)\s+[\d.]+\s+[\d.]+\s+[\d.]+\s+[\d.]+\s+[\d.]+\s*$', body)
        if m:
            dl.append(float(m.group(2)))
    med = lambda v: statistics.median(v) if v else None
    snap = os.path.join(arm, 'live-logs', 'vramsnap.jsonl')
    return dict(rt=(rt_w / rt_f / 1000.0) if rt_f else None, fps=med(fps), gpu=med(gp), dlss=med(dl), windows=len(ws),
                snap=snap if os.path.exists(snap) else None)


def r_dfr(c, it):
    rows = []; used = []
    for x in it['arms']:
        arms = c.newest(it['name'], x['name'])
        if not arms:
            rows.append((x['name'], None)); continue
        used += arms
        m = dfr_metrics(arms[0])
        if m['snap']:
            c.run(it['name'], 'vramsnap', [m['snap'], '--focus', 'DCS.exe'], '-' + x['name'])
        rows.append((x['name'], m))
    if not used:
        return 'NO DATA', ['no arm folder'], []
    f = lambda v, d=2: '-' if v is None else f'{v:.{d}f}'
    notes = ['| arm | windows | RT ms/frame | fps | GPU pass ms/frame | DLSS pass ms |', '|---|---|---|---|---|---|']
    for n, m in rows:
        notes.append(f'| {n} | ' + (' | '.join([str(m['windows']), f(m["rt"]), f(m["fps"], 1), f(m["gpu"]), f(m["dlss"])]) if m else 'no folder | | | |') + ' |')
    notes.append('medians inside the marked windows only; separate launches: launch-to-launch noise (G11) applies')
    notes.append('answers: CPU saving of QV off (rt qv - rt fsr/dlss, est. 3-5 ms), stereo GPU cost, periphery look (pilot)')
    return 'REPORT', notes, used


def r_night(c, it, plan_dir):
    np_ = os.path.join(plan_dir, 'night', 'night-plan.json')
    code, out = c.run(it['name'], 'nightrun', ['report', np_, c.a.substitute or c.rig])
    if code is None:
        return 'TOOL MISSING', ['nightrun.py'], []
    return ('REPORT' if code == 0 else 'NO DATA'), tail(out, 8), []


def arm_errors(arms):
    """[(arm, error)] of an arm the rig aborted or stopped: run.json 'error' (VRAM gate, awake, crash ...), 'stopError'
    and 'awakeAbort' (e.g. 'frozen', with frozenWhy) (block 3 rig, 2026-12-08)."""
    out = []
    for a in arms:
        j = run_json(a)
        why = [f'{k}: {j.get(k)}' if k != 'error' else str(j.get(k)) for k in ('error', 'stopError', 'awakeAbort') if j.get(k)]
        if j.get('awakeAbort') and j.get('frozenWhy'):
            why.append(f'frozenWhy: {j.get("frozenWhy")}')
        if why:
            out.append((a, '; '.join(why)))
    return out


def arm_info(arm):
    """One line per arm for every item's notes: the foreground share (foreground.tsv; else run.json fgShare), the
    visibility range the rig set (visibRange, visibRangeFrom), DCS kept in front, restores, cleanup kills."""
    j = run_json(arm)
    f = foreground(arm)
    txt = fg_text(f) if f is not None or j.get('fgShare') is None else f'foreground: run.json fgShare {j.get("fgShare")}'
    extra = []
    if j.get('visibRange') is not None:
        extra.append(f'visibRange {j.get("visibRange")}' + (f' (from {j.get("visibRangeFrom")})' if j.get('visibRangeFrom') else ''))
    if j.get('fgShare') is not None and f is not None:
        extra.append(f'fgShare {j.get("fgShare")}')
    if j.get('frontRestores'):
        extra.append(f'front restores {j.get("frontRestores")}')
    if j.get('cleanupKilled'):
        extra.append(f'cleanup killed {j.get("cleanupKilled")}')
    if j.get('perfIntervalSec') is not None:
        extra.append(f'perf interval {j.get("perfIntervalSec")} s')
    return f'{os.path.basename(arm)}: {txt}' + ('; ' + ', '.join(extra) if extra else '')


WATCHDOG_TAG = 'watchdog ABORT (INVALID)'    # the rig's run.json error of a start stopped by the in-flight watchdog (r9c)


def aborted_status(st, errs, notes, judges_exit=False):
    """Audit I3: any arm aborted by the rig (run.json error) -> NO DATA (aborted), whatever the reader said (a KILL or a
    REPORT from a half flight is not a verdict either); the VRAM gate -> NO DATA (VRAM). judges_exit (exitcheck): the
    exit itself is the item, its own verdict stands."""
    if not errs or judges_exit:
        return st
    if any('VRAM gate' in e for _, e in errs):
        return 'NO DATA (VRAM)'
    wd = [e for _, e in errs if WATCHDOG_TAG in e]
    if wd:      # r9c: the in-flight watchdog stopped the start on an INVALID-class cause (early.py)
        why = wd[0].split(WATCHDOG_TAG, 1)[1].strip(' :')[:160]
        notes.insert(0, f'the in-flight watchdog stopped the start: {why}' + (f' (the reader alone would have said {st})' if st else ''))
        return f'INVALID (watchdog: {why[:80]})'
    if st != 'NO DATA (aborted)':
        notes.insert(0, f'the reader alone would have said {st}: not a verdict from an aborted arm')
    return 'NO DATA (aborted)'


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--block', default='block1', choices=['block1', 'night'])
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ')
    ap.add_argument('--plan', default=os.path.join(HERE, 'plan.json'))
    ap.add_argument('--substitute', default='')
    ap.add_argument('--heavy-mission', default='')
    ap.add_argument('--out', default='')
    a = ap.parse_args(argv)
    a.out = a.out or os.path.join(a.run, f'readout-{a.block}.md')
    plan = json.load(open(a.plan, encoding='utf-8-sig'))
    c = Ctx(a)
    names = [it['name'] for it in plan['blocks'][a.block]['items']]
    instr_aa = (lambda: c.newest('instr', 'instr')) if 'instr' in names else (lambda: [])
    fn = {'live1_aa': lambda it: r_aa(c, it, 3, instr_aa()), 'aa5': lambda it: r_aa(c, it, 3), 'live1_cad': lambda it: r_cad(c, it),
          'g9copy': lambda it: r_g9(c, it), 'instr': lambda it: r_instr(c, it), 'vramreg': lambda it: r_vramreg(c, it, False),
          'lazyevict': lambda it: r_vramreg(c, it, True), 'trim': lambda it: r_trim(c, it), 'fardepth': lambda it: r_fardepth(c, it),
          'heavy': lambda it: r_heavy(c, it, a.heavy_mission), 'vramhog': lambda it: r_vramhog(c, it), 'dfr': lambda it: r_dfr(c, it),
          'night1': lambda it: r_night(c, it, os.path.dirname(a.plan))}
    label = {'live1_aa': 'G11 A/A (2 launches + instr)', 'aa5': 'G11 A/A (5 launches)', 'live1_cad': 'G13 cadence x2/x3 (1 launch)',
             'g9copy': 'G9 copy timers + A3', 'instr': 'G3 black box, B1, G6, G8b', 'vramreg': 'G3 OFXR registry + G4',
             'lazyevict': 'C lazy evict', 'trim': 'H Trim', 'fardepth': 'D Far depth mask', 'heavy': 'G7/G5/G2/R1.4B/G4 heavy',
             'vramhog': 'G5 guard + vramhog', 'dfr': 'DFR study', 'night1': 'G8a night levers'}
    rows, body = [], []
    for it in plan['blocks'][a.block]['items']:
        c.older = []
        try:
            st, notes, arms = fn[it['name']](it)
        except Exception as e:      # a read-out that breaks on odd data must not hide the others
            st, notes, arms = 'ERROR', [f'{type(e).__name__}: {e}'], []
        # the rig's own abort of an arm: the VRAM gate refused it (no flight under foreign VRAM pressure) -> NO DATA (VRAM)
        own = [y for x in it.get('arms', []) for y in c.newest(it['name'], x['name'])] if not a.substitute else []
        errs = arm_errors(sorted(set(arms) | set(own)))
        for arm, e in errs:
            notes.insert(0, f'arm {os.path.basename(arm)} aborted by the rig: {e[:200]}')
        st = aborted_status(st, errs, notes)
        notes += [arm_info(x) for x in arms]
        notes += list(dict.fromkeys(c.older))
        rows.append(f'| {it["name"]} | {label.get(it["name"], "")} | **{st}** | {len(arms)} |')
        body.append(f'### {it["name"]}: {label.get(it["name"], "")} -> {st}\n')
        body.append(f'Arm folders: {", ".join(os.path.basename(x) for x in arms) or "none"}\n')
        body += [('- ' + n) if not n.startswith('|') else n for n in notes]
        body.append('')
    md = [f'# Read-out {a.block}: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_block1.py; tools of {a.repo}.' +
          (f' DRY RUN: every arm read from {a.substitute}.' if a.substitute else ''), '',
          '| item | what | verdict | arms |', '|---|---|---|---|'] + rows + ['', '## Items', ''] + body + \
         ['## Commands run', ''] + ['- ' + x for x in c.cmds] + ['']
    with open(a.out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    print('\n'.join(rows))
    print('wrote', a.out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
