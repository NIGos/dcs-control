"""Reader for xperf dumper text (xperf -i trace.etl -a dumper -add_rawdata -add_fieldnames), shared by the ETW parsers
of tools\\etw (G2 gpuqueue.py, G5 dpcisr.py, G7 mainstacks.py, G8b pmcblocks.py). Standard library only.

Format (checked on this PC's xperf 10.0.28000 with traces taken by etwcap.ps1, 2026-12-07):
  BeginHeader ... EndHeader      one line per event layout: "<event name>, TimeStamp, <field>, ..."
  "# <cpu> # 0x<raw> # <ns> # 0x<key>"   before most events (-add_rawdata): RawTimeStamp = the QPC value of the
                                 event (etwcap's sessions use the PerfCounter clock), TimeStamp[ns] = ns since start
  "<event name>, <us>, <fields>"  kernel events: fields named by the header; manifest / TraceLogging events: values
                                 written as "name : value" (-add_fieldnames), after 4 etw:* columns
  Pmc lines have no raw line: they precede the CSwitch they belong to.

Event: name, us (TimeStamp column, microseconds since the trace start), qpc (raw timestamp, or None), cpu (raw line,
or None), proc / pid (from the "Name (PID)" column when there is one), f (dict of fields by name), v (raw values).
"""
import csv, hashlib, re, struct, uuid

PROC_RX = re.compile(r'^"?(.*?)"?\s*\(\s*(-?\d+)\)$')
RAW_RX = re.compile(r'^#\s*(\d+)\s*#\s*0x([0-9a-fA-F]+)\s*#\s*(\d+)\s*#')
NAMED_RX = re.compile(r'^(\S[^:]*?) : (.*)$', re.S)


class Event:
    __slots__ = ('name', 'us', 'qpc', 'cpu', 'proc', 'pid', 'f', 'v', 'ns')

    def __init__(self, name, us, qpc, cpu, ns, proc, pid, f, v):
        self.name, self.us, self.qpc, self.cpu, self.ns, self.proc, self.pid, self.f, self.v = name, us, qpc, cpu, ns, proc, pid, f, v

    def get(self, k, d=None):
        return self.f.get(k, d)


def split_proc(s):
    m = PROC_RX.match(s.strip())
    if not m:
        return None, None
    return m.group(1).strip().strip('"'), int(m.group(2))


def num(s, d=None):
    """An int from '123', '0x7b', 'true'/'false'; d when it is none of those."""
    if s is None:
        return d
    s = s.strip().strip('"')
    try:
        if s[:2].lower() == '0x':
            return int(s, 16)
        if s in ('true', 'false'):
            return 1 if s == 'true' else 0
        return int(s)
    except (ValueError, IndexError):
        try:
            return float(s)
        except ValueError:
            return d


def events(path, want=None):
    """Yield Event for each event line of a dumper file; `want`: a set of names (or a callable on the name) to keep."""
    header, raw, in_header = {}, None, False
    keep = (lambda n: True) if want is None else (want if callable(want) else (lambda n, w=frozenset(want): n in w))
    with open(path, encoding='utf-8', errors='replace', newline='') as fh:
        for line in fh:
            if line.startswith('#'):
                m = RAW_RX.match(line)
                if m:
                    raw = (int(m.group(1)), int(m.group(2), 16), int(m.group(3)))
                continue
            s = line.strip()
            if not s:
                continue
            if in_header:
                if s == 'EndHeader':
                    in_header = False
                    continue
                p = [x.strip() for x in next(csv.reader([s], skipinitialspace=True))]
                if len(p) >= 2 and p[1] == 'TimeStamp' and p[0] not in header:
                    header[p[0]] = p[2:]
                continue
            if s == 'BeginHeader':
                in_header = True
                continue
            comma = s.find(',')
            if comma <= 0:
                continue
            name = s[:comma].strip()
            r, raw = raw, None
            if not keep(name):
                continue
            try:
                p = next(csv.reader([s], skipinitialspace=True))
            except csv.Error:
                continue
            if len(p) < 2:
                continue
            us = num(p[1], None)
            if us is None:
                continue
            vals = [x.strip() for x in p[2:]]
            names = header.get(name, [])
            f, proc, pid = {}, None, None
            for i, x in enumerate(vals):
                m = NAMED_RX.match(x)
                if m:
                    f[m.group(1).strip()] = m.group(2).strip()
                    continue
                if i < len(names):
                    f[names[i]] = x
            pn = 'Process Name ( PID)'
            if pn in f:
                proc, pid = split_proc(f[pn])
            elif vals and not names and PROC_RX.match(vals[0]):      # a layout the header did not give
                proc, pid = split_proc(vals[0])
            cpu = num(f.get('CPU'), None)
            if r is not None and name != 'Pmc':
                yield Event(name, us, r[1], r[0] if cpu is None else cpu, r[2], proc, pid, f, vals)
            else:
                yield Event(name, us, None, cpu, None, proc, pid, f, vals)


class Clock:
    """QPC frequency and the QPC <-> trace-time link, learnt from events that carry both a raw timestamp and ns."""
    def __init__(self):
        self.a = None       # (qpc, ns) of the first event with both
        self.b = None       # the latest
        self.sync = []      # (event qpc, payload qpc) of DcsControl-Bench Sync / marker events

    def see(self, e):
        if e.qpc is not None and e.ns is not None and e.ns > 0:
            if self.a is None:
                self.a = (e.qpc, e.ns)
            elif e.ns - self.a[1] > 1e8:
                self.b = (e.qpc, e.ns)

    def freq(self):
        if not self.a or not self.b or self.b[1] == self.a[1]:
            return None
        f = (self.b[0] - self.a[0]) * 1e9 / (self.b[1] - self.a[1])
        for nominal in (1e7, 2.4e7, 3e6, 1e9):       # QPC is a round frequency on current Windows
            if abs(f / nominal - 1) < 1e-3:
                return nominal
        return f

    def qpc_at_us(self, us):
        f = self.freq()
        if f is None:
            return None
        return self.a[0] + (us * 1e3 - self.a[1]) * f / 1e9

    def sync_check(self):
        """(n, median ms, max ms) of event raw QPC - the QPC written by the writer (logging latency; <~1 ms when the
        raw timestamp is the QPC, as etwcap.ps1's PerfCounter sessions give)."""
        f = self.freq() or 1e7
        d = sorted((a - b) * 1e3 / f for a, b in self.sync)
        if not d:
            return 0, None, None
        return len(d), d[len(d) // 2], max(abs(x) for x in d)


def provider_guid(name):
    """The EventSource / TraceLogging GUID of a provider name (name hash: SHA-1 over the EventSource namespace and
    the upper-cased name in UTF-16BE; version 5 bits). 'MyCompany.MyComponent' -> ce5fa4ea-ab00-5402-8b76-9f76ac858fb5."""
    ns = bytes.fromhex('482C2DB2C39047C887F81A15BFC130FB')
    h = hashlib.sha1(ns + name.upper().encode('utf-16-be')).digest()
    b = bytearray(h[:16])
    b[7] = (b[7] & 0x0F) | 0x50
    d1, d2, d3 = struct.unpack('<IHH', bytes(b[:8]))
    return str(uuid.UUID(fields=(d1, d2, d3, b[8], b[9], int.from_bytes(b[10:16], 'big'))))


T975 = {1: 12.706, 2: 4.303, 3: 3.182, 4: 2.776, 5: 2.571, 6: 2.447, 7: 2.365, 8: 2.306, 9: 2.262, 10: 2.228, 11: 2.201,
        12: 2.179, 13: 2.160, 14: 2.145, 15: 2.131, 16: 2.120, 17: 2.110, 18: 2.101, 19: 2.093, 20: 2.086, 25: 2.060, 30: 2.042}
T80 = {1: 1.376, 2: 1.061, 3: 0.978, 4: 0.941, 5: 0.920, 6: 0.906, 7: 0.896, 8: 0.889, 9: 0.883, 10: 0.879, 11: 0.876,
       12: 0.873, 13: 0.870, 14: 0.868, 15: 0.866, 16: 0.865, 17: 0.863, 18: 0.862, 19: 0.861, 20: 0.860, 25: 0.856, 30: 0.854}


def tq(table, df, inf):
    if df in table:
        return table[df]
    if df > 30:
        return inf
    return table[max(k for k in table if k <= df)]


def paired_stats(d):
    """ab_verdict.py's paired statistics: mean, sd, 95 % CI, MDE at 80 % power, sign counts."""
    import math, statistics
    n = len(d)
    mean = statistics.fmean(d) if n else 0.0
    sd = statistics.stdev(d) if n > 1 else 0.0
    t1, t2 = (tq(T975, n - 1, 1.960), tq(T80, n - 1, 0.842)) if n > 1 else (0.0, 0.0)
    se = sd / math.sqrt(n) if n > 1 else 0.0
    return {'n': n, 'mean': mean, 'sd': sd, 'lo': mean - t1 * se, 'hi': mean + t1 * se, 'mde': (t1 + t2) * se,
            'neg': sum(1 for x in d if x < 0), 'pos': sum(1 for x in d if x > 0)}
