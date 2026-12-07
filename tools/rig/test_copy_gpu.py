# Checks of copy_gpu.py on a generated flight log: py tools\rig\test_copy_gpu.py
import io, json, os, sys, contextlib, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import copy_gpu

failures = 0


def expect(name, cond):
    global failures
    print(('ok   ' if cond else 'FAIL ') + name)
    failures += 0 if cond else 1


def line(seq, ms, kind, us, copies, nbytes, frame, untimed=0):
    return (f'seq={seq} ms={ms:.3f} tid=7 phase=I op=copy_gpu result={kind} dur_us={us} a={copies} b={nbytes} '
            f'c={frame | (untimed << 40)}\n')


lines = ['seq=1 ms=1.000 tid=7 phase=B op=internal_end_frame result=0 dur_us=0 a=0 b=0 c=0\n']
seq = 2
# 10 frames, 11.1 ms apart: two current copies of 116 MB at 150 us each per frame, a history copy every other frame,
# one untimed current copy at frame 7.
for f in range(1, 11):
    ms = 100.0 + f * 11.1
    lines.append(line(seq, ms, 2, 300, 2, 2 * 116_000_000, f, 1 if f == 7 else 0)); seq += 1
    if f % 2 == 0:
        lines.append(line(seq, ms, 1, 80, 1, 39_000_000, f)); seq += 1
lines.append('seq=99 ms=300.0 tid=7 phase=I op=copy_gpu result=2 dur_us=x a=1 b=1 c=1\n')  # malformed: ignored

recs = copy_gpu.parse(lines)
expect('15 records parsed, the malformed one ignored', len(recs) == 15)
expect('frame and untimed unpacked', [r for r in recs if r['frame'] == 7 and r['kind'] == 2][0]['untimed'] == 1)
s = copy_gpu.summarize(recs)
expect('10 frames', s['frames'] == 10)
cur = s['kinds']['current']
expect('current: 20 copies', cur['copies'] == 20)
expect('current: 1 untimed', cur['untimed'] == 1)
expect('current: 300 us/frame', abs(cur['us_per_frame'] - 300) < 1e-9)
expect('current: 232 MB/frame', abs(cur['mb_per_frame'] - 232) < 1e-9)
expect('current: ~773 GB/s', abs(cur['gb_per_s'] - 232e6 / 300e3) < 1e-6)
his = s['kinds']['history']
expect('history: 40 us/frame over the window', abs(his['us_per_frame'] - 40) < 1e-9)
expect('history: p50 80 us of the frames that had one', his['p50_us'] == 80)
expect('all: 340 us/frame', abs(s['total']['us_per_frame'] - 340) < 1e-9)
expect('all: max 380 us', s['total']['max_us'] == 380)
win = copy_gpu.parse(lines, 100.0 + 3 * 11.1 - 0.01, 100.0 + 6 * 11.1 + 0.01)
expect('window keeps frames 3-6', sorted({r['frame'] for r in win}) == [3, 4, 5, 6])
expect('window: 4 frames', copy_gpu.summarize(win)['frames'] == 4)
expect('empty input', copy_gpu.summarize([])['frames'] == 0)

with tempfile.TemporaryDirectory() as d:
    p = os.path.join(d, 'ofxr-bridge-flight-test.log')
    with open(p, 'w', encoding='utf-8') as fh:
        fh.writelines(lines)
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = copy_gpu.main([p, '--json'])
    expect('CLI --json', rc == 0 and json.loads(out.getvalue())['frames'] == 10)
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = copy_gpu.main([p, '--from', '0.13', '--to', '0.17'])
    expect('CLI table with a window', rc == 0 and 'current' in out.getvalue())
    q = os.path.join(d, 'none.log')
    open(q, 'w').close()
    with contextlib.redirect_stdout(io.StringIO()):
        expect('CLI: no records gives 1', copy_gpu.main([q]) == 1)

out = io.StringIO()
try:
    with contextlib.redirect_stdout(out):
        copy_gpu.main(['--help'])
except SystemExit:
    pass
expect('CLI help says the times are upper bounds', 'upper bounds' in out.getvalue())

print(f'{failures} failed')
sys.exit(1 if failures else 0)
