# test_stall_note: the reader of OFXR's stall note (stall_note.py) on records written here. py -3 -I test_stall_note.py
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stall_note  # noqa: E402


def line(kind, dur=0, a=0, b=0, c=0):
    return 'seq=1 ms=1.0 tid=1 phase=I op=stall_note result=%d dur_us=%d a=%d b=%d c=%d\n' % (kind, dur, a, b, c)


def sample(frame, state, reason, switches):
    a = state | reason << 8 | 3 << 24 | 5 << 32 | 6 << 40 | 16 << 48
    return line(2, 16000, a, switches | 9 << 32 | 1 << 48, 4 | 1 << 16 | frame << 32)


LOG = [
    'seq=1 ms=1.0 tid=1 phase=I op=logger result=401 dur_us=0 a=1 b=0 c=1\n',
    sample(7, 5, 6, 100), sample(7, 5, 6, 100),   # one single wait
    line(1, 30000, 3000 | 10000 << 32, 2 | 4 << 16 | 1 << 40 | 2 << 48 | 1 << 57, 16000 | 7 << 32),
    sample(9, 1, 6, 5),                           # ready: its old wait reason is not read
    line(1, 20000, 1000 | 10000 << 32, 2 | 2 << 16 | 1 << 40 | 1 << 48, 9 << 32),
    line(9, 0, 100 | 2 << 32, 50000 | 4000 << 32, 1 << 16 | 2 << 32), line(8, 0, 10, 1),
]
stalls, samples, totals = stall_note.parse(LOG)
text = '\n'.join(stall_note.report(stalls, samples, totals))
print(text)
for want in ('frames 100, stalled 2 (2.0 %), 0.1 s; the thread ran 8.0 % of it',
             "DCS's context: 10.0 % of all frames, 50.0 % of stalled ones",
             'median 30.0 ms (neighbours 10.0), longest 30.0; in the layer\'s calls 32.0 %',
             'core: 50.0 % changed it; efficiency class at the end: 1 2',
             'samples 3: waiting signal 2, ready 1', 'waiting in both samples 1: one single wait in 1',
             'in a layer call: release 3; the presenter: waiting 3',
             'running 9 of 16 processors (DCS 4), ready 1 (DCS 1)'):
    assert want in text, want
assert stalls[0]['pending'] == 1 and stalls[1]['pending'] == 0 and stalls[0]['cycles_read']
assert stall_note.parse(LOG[:1])[2]['frames'] == 0
print('test_stall_note passed')
