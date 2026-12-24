# stall_note: how DCS's render thread spent the frames that took far longer than their neighbours, from an OFXR flight
# log (op=stall_note, OFXR 0284, GitHub #86; the fields: xrfg/bridge_flight_logger.hpp).
#
# Usage: py -3 -I -X utf8 tools/fgpace/stall_note.py <flight log> [...]
# Prints numbers only. Reads each log as a stream. Exit 0, or 1 when no log holds the note.
#
# Reading it:
#   ran most of the time              DCS (or a driver working in its thread) computed: not a wait
#   ready                             it wanted a core and had none: other threads, affinity, power plan
#   waiting, the same switch count    one single wait of 3 ms and more: a driver or a lock, not many short ones
#   waiting, the count moved          many short waits (polling with Sleep, or a lock passed around)
#   pending GPU waits in stalls well above those in all frames: DCS's context stood behind this layer's queue
import collections
import re
import sys

RX = re.compile(r'op=stall_note result=(\d+) dur_us=(\d+) a=(\d+) b=(\d+) c=(\d+)')
STATE = {1: 'ready', 2: 'running', 3: 'ready', 5: 'waiting', 6: 'waiting', 7: 'ready'}
REASON = {0: 'signal', 6: 'signal', 7: 'signal', 13: 'signal', 4: 'sleep', 11: 'sleep', 37: 'lock',
          1: 'memory', 2: 'memory', 8: 'memory', 9: 'memory', 18: 'memory', 19: 'memory'}
CALL = ('none', 'acquire', 'wait', 'release')


def bits(value, at, count):
    return (value >> at) & ((1 << count) - 1)


def parse(lines):
    stalls, samples, totals = [], collections.defaultdict(list), collections.Counter()
    for line in lines:
        m = RX.search(line)
        if not m:
            continue
        kind, dur, a, b, c = map(int, m.groups())
        if kind == 1:
            stalls.append(dict(frame=c >> 32, us=dur, ran=bits(a, 0, 32), median=a >> 32, cpu=(bits(b, 0, 16), bits(b, 16, 16)),
                               cls=(bits(b, 32, 8), bits(b, 40, 8)), cycles_read=not bits(b, 56, 1), pending=b >> 57,
                               calls=bits(c, 0, 32)))
        elif kind == 2:
            state, reason = STATE.get(bits(a, 0, 8), 'other'), bits(a, 8, 8)
            samples[c >> 32].append(dict(us=dur, state=state,
                                         reason=REASON.get(reason, 'kind %d' % reason) if state == 'waiting' else '',
                                         call=CALL[min(bits(a, 24, 8), 3)], presenter=STATE.get(bits(a, 32, 8), 'none'),
                                         processors=a >> 48, switches=bits(b, 0, 32), running=bits(b, 32, 16), ready=b >> 48,
                                         own_running=bits(c, 0, 16), own_ready=bits(c, 16, 16)))
        elif kind == 8:
            totals.update(pending_frames=a, pending_stalls=b)
        elif kind == 9:
            totals.update(frames=bits(a, 0, 32), stalls=a >> 32, us=bits(b, 0, 32), ran=b >> 32)
    return stalls, samples, totals


def share(part, whole):
    return '%.1f %%' % (100.0 * part / whole) if whole else '-'


def table(counter):
    return ', '.join('%s %d' % (k, n) for k, n in counter.most_common(6)) or 'none'


def report(stalls, samples, totals):
    out = ['frames %d, stalled %d (%s), %.1f s; the thread ran %s of it' % (
        totals['frames'], totals['stalls'], share(totals['stalls'], totals['frames']), totals['us'] / 1e6,
        share(totals['ran'], totals['us']))]
    out.append('pending GPU wait on DCS\'s context: %s of all frames, %s of stalled ones' % (
        share(totals['pending_frames'], totals['frames']), share(totals['pending_stalls'], totals['stalls'])))
    if stalls:
        us = sorted(s['us'] for s in stalls)
        out.append('stalls with a line %d: median %.1f ms (neighbours %.1f), longest %.1f; in the layer\'s calls %s' % (
            len(us), us[len(us) // 2] / 1e3, sorted(s['median'] for s in stalls)[len(us) // 2] / 1e3, us[-1] / 1e3,
            share(sum(s['calls'] for s in stalls), sum(us))))
        out.append('core: %s changed it; efficiency class at the end: %s' % (
            share(sum(s['cpu'][0] != s['cpu'][1] for s in stalls), len(stalls)),
            table(collections.Counter(s['cls'][1] & 15 for s in stalls))))
    every = [x for xs in samples.values() for x in xs]
    if every:
        out.append('samples %d: %s' % (len(every), table(collections.Counter(
            (x['state'] + ' ' + x['reason']).strip() for x in every))))
        pairs = [xs for xs in samples.values() if len(xs) == 2 and all(x['state'] == 'waiting' for x in xs)]
        out.append('waiting in both samples %d: one single wait in %d' % (
            len(pairs), sum(a['switches'] == b['switches'] for a, b in pairs)))
        out.append('in a layer call: %s; the presenter: %s' % (
            table(collections.Counter(x['call'] for x in every)), table(collections.Counter(x['presenter'] for x in every))))
        middle = lambda key: sorted(x[key] for x in every)[len(every) // 2]
        out.append('threads at the samples (median): running %d of %d processors (DCS %d), ready %d (DCS %d)' % (
            middle('running'), middle('processors'), middle('own_running'), middle('ready'), middle('own_ready')))
    return out


def main(paths):
    found = False
    for number, path in enumerate(paths, 1):
        with open(path, encoding='utf-8', errors='replace') as fh:
            stalls, samples, totals = parse(fh)
        if not totals['frames'] and not stalls:
            print('log %d: no stall note (OFXR before 0284, logging off, or stall_note=0)' % number)
            continue
        found = True
        print('log %d' % number)
        for line in report(stalls, samples, totals):
            print('  ' + line)
    return 0 if found else 1


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit('usage: stall_note.py <flight log> [...]')
    sys.exit(main(sys.argv[1:]))
