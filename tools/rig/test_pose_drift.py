# Checks of pose_drift.py on generated flight-log lines: py tools\rig\test_pose_drift.py
import io, json, os, sys, contextlib, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pose_drift

failures = 0


def expect(name, cond):
    global failures
    print(('ok   ' if cond else 'FAIL ') + name)
    failures += 0 if cond else 1


def u32(x):
    return max(0, min(0xFFFFFFFF, round(x)))


def place_line(seq, ms, place, n, mean, p90, mx, expected, offset_ms, window):
    """As OFXR 0224's pack_place writes it."""
    a = u32(mean * 1e6) | (u32(p90 * 1e6) << 32)
    b = u32(mx * 1e6) | (u32(expected * 1e6) << 32)
    c = (round(offset_ms * 1000) & 0xFFFFFFFF) | (window << 32)
    return f'seq={seq} ms={ms:.3f} tid=9 phase=I op=pose_drift result={place} dur_us={n} a={a} b={b} c={c}\n'


def speed_line(seq, ms, span_s, mean, p90, mx, samples, failed, window):
    a = u32(mean * 1e3) | (u32(p90 * 1e3) << 32)
    b = u32(mx * 1e3) | (samples << 32)
    c = failed | (window << 32)
    return f'seq={seq} ms={ms:.3f} tid=9 phase=I op=pose_drift result=8 dur_us={round(span_s * 1e6)} a={a} b={b} c={c}\n'


def start_line(seq, ms):
    return f'seq={seq} ms={ms:.3f} tid=9 phase=I op=pose_drift result=9 dur_us=0 a=2 b=2 c=2\n'


def flight(hz, mult, speed, windows, real_deg=0.01, synth_scale=1.0, failed=0, t0=1000.0, seq0=1, real_offset_ms=0.0):
    """Windows of 10 s at `hz` with N = `mult`: synthetic k refreshes early at speed x k / hz x synth_scale."""
    lines, seq = [], seq0
    frames = int(10 * hz / mult)
    period_ms = 1000.0 / hz
    for w in range(1, windows + 1):
        ms = t0 + w * 10_000.0
        lines.append(place_line(seq, ms, 0, frames, real_deg, real_deg * 1.5, real_deg * 3, speed * abs(real_offset_ms) / 1000,
                                real_offset_ms, w)); seq += 1
        for place in range(1, mult):
            k = mult - place
            ang = speed * k / hz * synth_scale
            lines.append(place_line(seq, ms, place, frames, ang, ang * 1.2, ang * 2, speed * k / hz, k * period_ms, w))
            seq += 1
        lines.append(speed_line(seq, ms, 10.0 - 1.0 / hz, speed, speed * 1.4, speed * 2, frames * mult - 1, failed, w))
        seq += 1
    return lines


# 1. The hypothesis holds at 3X, 72 Hz, 100 deg/s: first synthetic 2.78 deg, second 1.39, real ~0.
lines = [start_line(1, 900.0)] + flight(72.0, 3, 100.0, 5, seq0=2)
lines.append('seq=999 ms=99999.0 tid=9 phase=I op=pose_drift result=1 dur_us=x a=1 b=1 c=1\n')  # malformed: ignored
windows, starts = pose_drift.parse(lines)
expect('one session start', len(starts) == 1 and starts[0]['located'] == 2)
expect('5 windows parsed, the malformed line ignored', len(windows) == 5)
w = windows[0]
expect('places unpacked', abs(w['places'][1]['mean'] - 100 * 2 / 72) < 1e-5 and abs(w['places'][2]['mean'] - 100 / 72) < 1e-5)
expect('offset unpacked in ms', abs(w['places'][1]['offset_ms'] - 2000 / 72) < 1e-3)
expect('speed unpacked', abs(w['speed']['mean'] - 100.0) < 1e-6 and w['failures'] == 0)
expect('mode 3X', pose_drift.mode_of(w) == '3X')
expect('refresh from samples and span', abs(pose_drift.refresh_hz(w) - 72.0) < 0.1)
s = pose_drift.summarize(windows, starts)
v = s['verdict']
expect('3X hypothesis: CONFIRMED', v['verdict'] == 'CONFIRMED')
expect('3X: ratio 1', abs(v['ratio'] - 1.0) < 1e-3)
expect('3X: offset two refreshes', abs(v['offset_periods'] - 2.0) < 0.02)
expect('3X: reported apart', v.get('3X', {}).get('windows') == 5 and '2X' not in v)
row = s['windows'][0]['places']['synthetic 2']
expect('hypothesis column: speed x offset', abs(row['hypothesis'] - 100 / 72) < 1e-3 and abs(row['offset_refreshes'] - 1) < 0.02)

# 2. 2X at 90 Hz, 60 deg/s.
windows, starts = pose_drift.parse(flight(90.0, 2, 60.0, 4))
v = pose_drift.verdict(windows)
expect('2X hypothesis: CONFIRMED', v['verdict'] == 'CONFIRMED' and v.get('2X', {}).get('windows') == 4)
expect('2X: no second synthetic', all(2 not in w['places'] for w in windows))

# 3. No sawtooth: the synthetics drift as little as the real frames.
windows, _ = pose_drift.parse(flight(72.0, 3, 100.0, 4, real_deg=0.05, synth_scale=0.0005 * 72 / 2))
v = pose_drift.verdict(windows)
expect('flat synthetics: REJECTED', v['verdict'] == 'REJECTED')

# 4. Half the expected drift: neither.
windows, _ = pose_drift.parse(flight(72.0, 3, 100.0, 4, synth_scale=0.5))
expect('half drift: NOT RESOLVED', pose_drift.verdict(windows)['verdict'] == 'NOT RESOLVED')

# 5. A still head and too many failed locates qualify no window.
windows, _ = pose_drift.parse(flight(72.0, 3, 5.0, 4))
expect('still head: NO DATA', pose_drift.verdict(windows)['verdict'] == 'NO DATA')
windows, _ = pose_drift.parse(flight(72.0, 3, 100.0, 4, failed=500))
expect('failed locates: NO DATA', pose_drift.verdict(windows)['verdict'] == 'NO DATA')
windows, _ = pose_drift.parse(flight(72.0, 3, 100.0, 2))
expect('two windows: NO DATA', pose_drift.verdict(windows)['verdict'] == 'NO DATA')

# 6. A late real frame: negative offset (int32), its angle the head's turn.
windows, _ = pose_drift.parse(flight(90.0, 2, 100.0, 1, real_deg=0.5, real_offset_ms=-5.0))
expect('negative offset decoded', abs(windows[0]['places'][0]['offset_ms'] + 5.0) < 1e-6)
expect('late real: expected 0.5 deg', abs(windows[0]['places'][0]['expected'] - 0.5) < 1e-6)

# 7. Two sessions: the numbering restarts and both are kept apart.
two = [start_line(1, 100.0)] + flight(72.0, 3, 100.0, 2, seq0=2) + [start_line(50, 40_000.0)] + \
    flight(72.0, 3, 100.0, 2, t0=40_000.0, seq0=51)
windows, starts = pose_drift.parse(two)
expect('two sessions: 4 windows, 2 starts', len(windows) == 4 and len(starts) == 2)
expect('two sessions: kept apart', [w['session'] for w in windows] == [1, 1, 2, 2])
expect('two sessions: 4 qualifying windows', pose_drift.verdict(windows)['qualifying'] == 4)

# 8. A log window.
windows, _ = pose_drift.parse(lines, 1000.0 + 20_000 - 1, 1000.0 + 40_000 + 1)
expect('log window keeps windows 2-4', [w['number'] for w in windows] == [2, 3, 4])

# 9. The CLI.
with tempfile.TemporaryDirectory() as d:
    p = os.path.join(d, 'ofxr-bridge-flight-test.log')
    with open(p, 'w', encoding='utf-8') as fh:
        fh.writelines(lines)
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = pose_drift.main([p, '--json'])
    expect('CLI --json', rc == 0 and json.loads(out.getvalue())['verdict']['verdict'] == 'CONFIRMED')
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = pose_drift.main([p, '--from', '15', '--to', '35'])
    text = out.getvalue()
    expect('CLI table with a window', rc == 0 and 'synthetic 1' in text and 'verdict: NO DATA' in text)
    q = os.path.join(d, 'none.log')
    open(q, 'w').close()
    with contextlib.redirect_stdout(io.StringIO()):
        expect('CLI: no records gives 1', pose_drift.main([q]) == 1)

def rec(result, key, y, dt):
    return (f'seq=1 ms=2.0 tid=1 phase=I op=pose_drift result={result} dur_us=0 a={key} '
            f'b={(y & 0x1fffff) << 21} c={(dt & 0xffffffff) | (2 << 32)}\n')


sample = [rec(12, 123, 4000, -7700), rec(14, 123, 6000, 3), rec(13, 123, -2000, 3400)]
expect('planning records never create Q42 windows', not pose_drift.parse(sample + [rec(10, 0, 0, 0)])[0])
row = pose_drift.helmet(sample)['pairs'][0]
expect('right pair signed residual and offsets', row['residual'] < .001 and row['opposite'] > 1
       and row['synthetic_ms'] == -7.7 and row['real_ms'] == 3.4 and row['mode'] == 2)
expect('wrong real rejected', not pose_drift.helmet(sample[:2] + [rec(13, 124, 0, 0)])['pairs'])
expect('repeat breaks a pair', not pose_drift.helmet(sample[:2] + ['op=presenter_submission c=0'] + sample[2:])['pairs'])
# 3X (0274): both synthetics with the one real frame, each with its own lookup (c bit 2: the second).
triple = [rec(14, 200, 13000, 0), rec(14, 200, 9000, 4), rec(12, 200, 5000, -22200), rec(12, 200, 9000, -11100),
          rec(13, 200, 18000, 0)]
rows = pose_drift.helmet(triple)['pairs']
expect('3X: each synthetic against the same real frame', [(p['output'], p['synthetic_ms']) for p in rows]
       == [(1, -22.2), (2, -11.1)] and all(p['opposite'] > 1 or p['residual'] > 1 for p in rows))
triple = [rec(14, 200, -13000, 0), rec(14, 200, -9000, 4)] + triple[2:]
expect('3X: own lookups cancel', all(p['residual'] < .001 for p in pose_drift.helmet(triple)['pairs']))
source = 'seq=1 ms=9.0 tid=1 phase=I op=pose_drift result=20 dur_us=0 a=%d b=3 c=%d\n' % (7 | 290 << 24, 0xffffffff & -80)
expect('real pose sources', pose_drift.helmet([source])['sources']
       == [dict(ms=9.0, runtime=7, measured=290, none=3, share=-.08)])
pixel = 'helmet sample frame=16 view=3 flags=25 cut=0 class1=2 outside1=0 class2=9 outside2=1'
expect('per-view sampled pixels', pose_drift.helmet_pixels([pixel, pixel])[0]['class2'] == 18)

trial = [rec(11, 2, 0, 0)]
for key, real in [(123, -2000), (124, -350)]:
    rows = [rec(12, key, 4000, -7700), rec(13, key, real, 3400)]
    for layer in [14, 15]:
        rows.insert(0, rec(layer, key, 4000-real, 3))
        rows.insert(0, rec(layer+2, key, 4000, 0))
    for line in rows:
        a, b = line.rsplit(' c=', 1)
        trial.append(a.replace('ms=2.0', 'ms=4000.0') + ' c=' + str(int(b) | (1 << 40)) + '\n')
score = pose_drift.helmet(trial)['timing']
expect('both layers required and small predicted baseline excluded',
       score['threshold_deg'] == .12 and score['sweeps'][0]['matched'] == 2
       and score['sweeps'][0]['scored'] == 1 and not score['sweeps'][0]['sufficient'])
expect('strip coverage', pose_drift.helmet_pixels([pixel+' strip=0', pixel+' strip=15'])[0]['strip_mask'] == 32769)
print(f'{failures} failed')
sys.exit(1 if failures else 0)
