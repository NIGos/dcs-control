"""Constant-buffer bytes shared between the two eyes: offline census of a GpuDedup capture (R26 section 11).

Replays the recorded order of every captured frame (gdd_events.csv, with gdd_res.csv, gdd_pass.csv, gdd_issuer.csv of
the same folder) and answers, per frame:
  - how many UpdateSubresource calls write a constant buffer, and how many carry bytes already uploaded earlier in the
    frame: by the same eye's partner (left periphery for right periphery, left focus for right focus), by the same view,
    by the same buffer's previous upload, by anything;
  - which stages and slots read them, of which size, for which DLL's draws;
  - how many of the hits feed only draws the GPU finds empty (indirect instance count 0), and which are read by a copy or
    come before a partial update, so that the buffer's full logical content has to exist;
  - how long one upload lives (draws that read it), and how many 256-byte-aligned slices a ring would hold.

What the capture cannot show: calls inside command lists (our recorders' draws are absent, and so are their uploads) and
ExecuteCommandList itself. The line "stale bindings" counts binds whose recorded content is not our replayed one: a write
the capture did not see. Equality is the capture's 64-bit hash of the bytes plus the size.

Usage: py -3 -I cb_share_census.py <folder with gdd_*.csv> [--trace-frame N --trace out.txt]
The trace is the input of cb_share_bench.exe: one line per upload ("U buffer size
content partner-hit in-frame-before binds...") and per draw ("D").
"""

import argparse
import collections
import os
import re
import sys

MASK = (1 << 64) - 1
BIND_CB = 0x4
VIEWS = ('LP', 'RP', 'LF', 'RF')  # the order DCS renders them in F2
PARTNER = {'RP': 'LP', 'RF': 'LF'}
# draws and dispatches (readers); the a/ia columns of the indirect ones hold the arguments the GPU read
INDIRECT_INSTANCES = {'drawIdxInstInd': 'ia1', 'drawInstInd': 'ia1'}
READERS = {'dispatch', 'dispatchInd', 'draw', 'drawIdx', 'drawInst', 'drawIdxInst', 'drawIdxInstInd', 'drawInstInd'}
CB_BIND = re.compile(r'(?:^|\s)c([VHDGPC])(\d+)=R(\d+)@(\d+)\+(\d+):([0-9a-f]+)')
CLAIM = {('RP', 'GBufferPass'): (1181, 1214), ('RF', 'GBufferPass'): (923, 936)}


def mix(h, v):
    """gpu_dedup.h Mix."""
    h ^= (v + 0x9e3779b97f4a7c15 + ((h << 6) & MASK) + (h >> 2)) & MASK
    h = (h * 0xff51afd7ed558ccd) & MASK
    return h ^ (h >> 31)


def cid24_update(sig):
    return mix(sig, 0x0bda7e) >> 40


def cid24_map(sig):
    return mix(sig, 0x3a9) >> 40


class Upload:
    __slots__ = ('seq', 'view', 'pass_name', 'buf', 'size', 'key', 'issuer', 'binds', 'draws', 'empty', 'readers',
                 'same_buf', 'same_view', 'partner', 'partner_pass', 'earlier', 'copied', 'before_partial', 'last_frame')

    def __init__(self, seq, view, pass_name, buf, size, key, issuer):
        self.seq, self.view, self.pass_name, self.buf = seq, view, pass_name, buf
        self.size, self.key, self.issuer = size, key, issuer
        self.binds = set()      # (stage, slot) of the draws that read it
        self.draws = self.empty = 0
        self.readers = set()    # DLLs that issued those draws
        self.same_buf = self.same_view = self.partner = self.partner_pass = self.earlier = False
        self.last_frame = False
        self.copied = self.before_partial = False


def read_small(path):
    with open(path, encoding='utf-8', errors='replace') as f:
        return f.read().splitlines()[1:]


def load_side(folder):
    """Constant buffers (id -> size), pass names (id -> name), issuer DLLs (id -> dll)."""
    cbs = {}
    for line in read_small(os.path.join(folder, 'gdd_res.csv')):
        p = line.split(',')
        if int(p[2]) == 1 and int(p[10], 16) & BIND_CB:
            cbs[int(p[0])] = int(p[3])
    passes = {0: '(outside)'}
    for line in read_small(os.path.join(folder, 'gdd_pass.csv')):
        m = re.match(r'(\d+),', line)
        n = re.search(r"name '([^']*)'", line)
        a = re.search(r'@\?1\?\?(add\w+)', line)
        if m:
            passes[int(m.group(1))] = n.group(1) if n else a.group(1) if a else '(unnamed)'
    issuers = {0: '?'}
    for line in read_small(os.path.join(folder, 'gdd_issuer.csv')):
        p = line.split(',')
        a, b = p[1].split('+')[0], p[2].split('+')[0] if len(p) > 2 else ''
        issuers[int(p[0])] = b if a == 'dx11backend.dll' and b else a
    return cbs, passes, issuers


def rows(path):
    """Event rows: the column index by name, the plain columns and the binds text."""
    with open(path, encoding='ascii', errors='replace') as f:
        head = f.readline().rstrip('\n').split(',')
        idx = {n: i for i, n in enumerate(head)}
        n = len(head) - 1
        for line in f:
            p = line.rstrip('\n').split(',', n)
            if len(p) == n + 1:
                yield idx, p


class Replay:
    """One frame at a time; finished frames are in self.frames (list of Upload) and self.notes (Counter)."""

    def __init__(self, cbs, passes, issuers, trace_frame=None):
        self.cbs, self.passes, self.issuers = cbs, passes, issuers
        self.frames = collections.OrderedDict()
        self.notes = collections.defaultdict(collections.Counter)
        self.trace_frame, self.trace = trace_frame, []
        self.frame = None
        self.cur = {}        # buffer -> Upload (whole updates only) or None
        self.cur_cid = {}    # buffer -> cid24 of what it holds
        self.prev_keys = set()

    def begin(self, frame):
        if self.frame is not None:
            self.prev_keys = {u.key for u in self.frames[self.frame]}
        self.frame = frame
        self.frames[frame] = []
        self.view_no, self.view, self.in_view_top = -1, 'shared', None
        self.seen = set()
        self.seen_view = collections.defaultdict(set)
        self.seen_pass = collections.defaultdict(set)

    def view_of(self, top):
        """A view starts at its LightsBuffersPass and ends with its CopyToHMDPass."""
        if top != self.in_view_top:
            name = self.passes.get(top, '')
            if self.passes.get(self.in_view_top, '') == 'CopyToHMDPass':
                self.view = 'shared'
            if name == 'LightsBuffersPass':
                self.view_no += 1
                self.view = VIEWS[self.view_no] if self.view_no < len(VIEWS) else 'view%d' % self.view_no
            self.in_view_top = top
        return self.view

    def upload(self, seq, buf, size, sig, issuer, top):
        pass_name = self.passes.get(top, '?')
        u = Upload(seq, self.view, pass_name, buf, size, (size, sig), issuer)
        old = self.cur.get(buf)
        u.same_buf = old is not None and old.key == u.key
        u.earlier = u.key in self.seen
        u.same_view = u.key in self.seen_view[self.view]
        mate = PARTNER.get(self.view)
        if mate:
            u.partner = u.key in self.seen_view[mate]
            u.partner_pass = u.key in self.seen_pass[mate, pass_name]
        u.last_frame = u.key in self.prev_keys
        self.seen.add(u.key)
        self.seen_view[self.view].add(u.key)
        self.seen_pass[self.view, pass_name].add(u.key)
        self.cur[buf] = u
        self.cur_cid[buf] = cid24_update(sig)
        self.frames[self.frame].append(u)
        if self.frame == self.trace_frame:
            self.trace.append(u)

    def run(self, events):
        for ix, p in events:
            frame = int(p[ix['frame']])
            if frame != self.frame:
                self.begin(frame)
            note = self.notes[frame]
            kind = p[ix['kind']]
            top = int(p[ix['top']])
            self.view_of(top)
            a0, a1 = int(p[ix['a0']]), int(p[ix['a1']])
            if kind == 'update':
                if a0 not in self.cbs:
                    note['updates of other resources'] += 1
                    continue
                note['CB updates'] += 1
                if int(p[ix['a3']]):
                    self.upload(int(p[ix['seq']]), a0, a1, int(p[ix['sig']], 16), int(p[ix['issuer']]), top)
                else:
                    note['partial CB updates'] += 1
                    if self.cur.get(a0):
                        self.cur[a0].before_partial = True
                    self.cur[a0], self.cur_cid[a0] = None, None
            elif kind == 'mapW':
                if a0 in self.cbs:
                    note['CB maps, type %s' % p[ix['a2']]] += 1
                    self.cur[a0] = None
                    self.cur_cid[a0] = cid24_map(int(p[ix['sig']], 16)) if int(p[ix['a3']]) else None
            elif kind in ('copy', 'copySub'):
                if a1 in self.cbs:
                    note['copies out of a CB'] += 1
                    if self.cur.get(a1):
                        self.cur[a1].copied = True
                if a0 in self.cbs:
                    note['copies into a CB'] += 1
                    self.cur[a0], self.cur_cid[a0] = None, None
            elif kind in READERS:
                col = INDIRECT_INSTANCES.get(kind)
                empty = bool(col) and int(p[ix[col]]) == 0
                note['draws and dispatches'] += 1
                note['of them empty (indirect, 0 instances)'] += empty
                seen = set()
                for m in CB_BIND.finditer(p[-1].strip('"')):
                    buf = int(m.group(3))
                    held = self.cur_cid.get(buf)
                    if held is not None:
                        note['CB binds read'] += 1
                        note['stale bindings'] += held != int(m.group(6), 16)
                    if int(m.group(4)):
                        note['binds with an offset'] += 1
                    u = self.cur.get(buf)
                    if not u:
                        continue
                    u.binds.add((m.group(1), int(m.group(2))))
                    if buf not in seen:
                        seen.add(buf)
                        u.draws += 1
                        u.empty += empty
                        u.readers.add(self.issuers.get(int(p[ix['issuer']]), '?'))
                if frame == self.trace_frame:
                    self.trace.append('D')


def pct(a, b):
    return '%5d / %5d (%5.1f %%)' % (a, b, 100.0 * a / b if b else 0.0)


def top_counts(counter, n=12):
    return ', '.join('%s %d' % kv for kv in counter.most_common(n))


def stages_text(u):
    return '+'.join('%s%d' % b for b in sorted(u.binds)) or 'never read'


def report(rp, out):
    say = lambda *a: print(*a, file=out)
    first = next(iter(rp.frames), None)  # its frame before was not captured
    for frame, ups in rp.frames.items():
        note = rp.notes[frame]
        say('== frame %d: %d whole CB uploads, %d bytes' % (frame, len(ups), sum(u.size for u in ups)))
        for k in sorted(note):
            say('   %-42s %d' % (k, note[k]))
        say('   hits (bytes seen earlier in this frame): %s' % pct(sum(u.earlier for u in ups), len(ups)))
        say('   same buffer, same bytes as its last upload (SkipSameConstantUpload\'s case): %s'
            % pct(sum(u.same_buf for u in ups), len(ups)))
        say('   %-6s %-24s %22s %22s %22s %22s' % ('view', 'pass', 'partner, same pass', 'partner, any pass',
                                                  'own view earlier', 'anything earlier'))
        groups = collections.OrderedDict()
        for u in ups:
            groups.setdefault((u.view, u.pass_name), []).append(u)
        for (view, name), g in groups.items():
            if len(g) < 10:
                continue
            say('   %-6s %-24s %s %s %s %s' % (view, name, pct(sum(u.partner_pass for u in g), len(g)),
                                               pct(sum(u.partner for u in g), len(g)),
                                               pct(sum(u.same_view for u in g), len(g)),
                                               pct(sum(u.earlier for u in g), len(g))))
        for key, (h, n) in CLAIM.items():
            g = [u for k, v in groups.items() if k == key for u in v]
            got, tot = sum(u.partner_pass for u in g), len(g)
            say('   claim %s %s: recorded %d of %d, here %d of %d%s'
                % (key[0], key[1], h, n, got, tot, '  MATCH' if (h, n) == (got, tot) else ''))
        hits = [u for u in ups if u.earlier]
        cross = [u for u in ups if u.partner]
        for title, g in (('all uploads', ups), ('hits, anything earlier', hits), ('hits, partner eye', cross)):
            say('   -- %s: %d' % (title, len(g)))
            say('      size: ' + top_counts(collections.Counter(u.size for u in g)))
            say('      stages and slots: ' + top_counts(collections.Counter(stages_text(u) for u in g)))
            say('      binds per upload: ' + top_counts(collections.Counter(len(u.binds) for u in g)))
            say('      read by the draws of: ' + top_counts(collections.Counter('+'.join(sorted(u.readers)) or 'none' for u in g)))
            say('      draws per upload: ' + top_counts(collections.Counter(min(u.draws, 9) for u in g)) + ' (9 = 9 or more)')
            say('      feeds only empty draws: %s' % pct(sum(u.draws > 0 and u.empty == u.draws for u in g), len(g)))
            say('      never read: %d; read by a copy: %d; followed by a partial update: %d'
                % (sum(not u.draws for u in g), sum(u.copied for u in g), sum(u.before_partial for u in g)))
            say('      read by a compute shader: %d' % sum(any(b[0] == 'C' for b in u.binds) for u in g))
        live = [u for u in ups if u.draws == 0 or u.empty < u.draws]
        say('   uploads that feed at least one draw with instances: %d, hits among them %d, partner hits %d'
            % (len(live), sum(u.earlier for u in live), sum(u.partner for u in live)))
        distinct = {u.key for u in ups}
        say('   a ring of every distinct content: %d slices, %d bytes at 256-byte slices (every upload: %d bytes)'
            % (len(distinct), sum((k[0] + 255) & ~255 for k in distinct), sum((u.size + 255) & ~255 for u in ups)))
        if frame != first:
            say('   bytes also uploaded in the frame before: %s' % pct(sum(u.last_frame for u in ups), len(ups)))
        say('')


def write_trace(rp, path):
    """One frame for the bench. Buffers and contents are renumbered from 0 in order of first use."""
    bufs, contents = {}, {}
    with open(path, 'w', encoding='ascii', newline='\n') as f:
        f.write('# cb share trace v2, capture frame %d\n' % rp.trace_frame)
        for e in rp.trace:
            if e == 'D':
                f.write('D\n')
                continue
            b = bufs.setdefault(e.buf, len(bufs))
            c = contents.setdefault(e.key, len(contents))
            # VS and PS only: the bench has no compute, hull or domain work (the others are counted in the report).
            vp = ['%s%d' % x for x in sorted(e.binds) if x[0] in 'VP']
            f.write(' '.join(['U', str(b), str(e.size), str(c), str(int(e.partner)), str(int(e.last_frame))] + vp) + '\n')


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('folder')
    ap.add_argument('--trace-frame', type=int)
    ap.add_argument('--trace')
    a = ap.parse_args(argv)
    if a.trace and a.trace_frame is None:
        ap.error('--trace needs --trace-frame')
    rp = Replay(*load_side(a.folder), trace_frame=a.trace_frame if a.trace else None)
    rp.run(rows(os.path.join(a.folder, 'gdd_events.csv')))
    report(rp, sys.stdout)
    if a.trace:
        write_trace(rp, a.trace)
        print('trace of frame %d: %s (%d lines)' % (a.trace_frame, a.trace, len(rp.trace)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
