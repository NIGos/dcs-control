"""Test of frame_ab.py on synthetic payload logs (known effects, fixed seeds). Read only; writes only a temp folder.
Usage: py -3 -I test_frame_ab.py"""
import os, random, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
fails = 0


def check(ok, what):
    global fails
    fails += 0 if ok else 1
    print(('PASS ' if ok else 'FAIL ') + what)


def run(args):
    p = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'frame_ab.py')] + args, capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


# The payload's own lines (copied verbatim from DcsQvCullTests' QV_FRAMEAB_ONLY output, 2026-12-07; the first pair in the
# format before passtid, the second with it): the regexes must take the C++ format as it is.
REAL = """08:51:21.187 frame ab: start run=101 lever=RtLeanOff mode=A/A on=512 off=512 frames=4 guard=1 pass=off tsc_mhz=3000.0 (10 frames per pair, first arm alternating; file frame_ab_20261207_085121.tsv)
08:51:21.187 frame ab pair: run=101 cycle=0 first=on n=4/4 bad=0/0 rt_ms=0.0104/0.0103 pass_ms=-1.0000/-1.0000 ft_ms=0.100/0.100 ftmax_ms=0.100/0.100
09:16:30.678 frame ab pair: run=101 cycle=1 first=off n=4/4 bad=0/0 rt_ms=0.0103/0.0103 pass_ms=-1.0000/-1.0000 ft_ms=0.100/0.100 ftmax_ms=0.100/0.100 passtid=same
"""


def start(run_id, mode, on, off, frames=32, guard=4, pas='on'):
    return (f'10:00:00.000 frame ab: start run={run_id} lever=RtLeanOff mode={mode} on={on} off={off} frames={frames} '
            f'guard={guard} pass={pas} tsc_mhz=3000.0 (72 frames per pair, first arm alternating; file x.tsv)')


def pair(run_id, c, rt_on, rt_off, pass_on=6.0, pass_off=6.0, ft=23.8, ftmax=(25.0, 25.0), n=(32, 32), first=None,
         passtid='same'):
    first = first or ('on' if c % 2 == 0 else 'off')
    return (f'10:00:01.000 frame ab pair: run={run_id} cycle={c} first={first} n={n[0]}/{n[1]} bad=0/0 '
            f'rt_ms={rt_on:.4f}/{rt_off:.4f} pass_ms={pass_on:.4f}/{pass_off:.4f} ft_ms={ft:.3f}/{ft:.3f} '
            f'ftmax_ms={ftmax[0]:.3f}/{ftmax[1]:.3f} passtid={passtid}')


def runlines(run_id, mode, effect, npairs, seed, sd=0.1, on=0, off=512, drift=0.0, pass_effect=0.0):
    rnd = random.Random(seed)
    out = [start(run_id, mode, on, off)]
    for c in range(npairs):
        base = 9.0 + drift * c + rnd.gauss(0, 0.5)   # slow drift and scene noise, shared by both arms of a cycle
        on_v = base + effect + rnd.gauss(0, sd)
        off_v = base + rnd.gauss(0, sd)
        out.append(pair(run_id, c, on_v, off_v, 6.0 + pass_effect + rnd.gauss(0, 0.05), 6.0 + rnd.gauss(0, 0.05)))
    return out


def write(tmp, name, lines):
    p = os.path.join(tmp, name)
    with open(p, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')
    return p


with tempfile.TemporaryDirectory() as tmp:
    # 0. the payload's real line format parses (A/A, 2 pairs of 4/1: too few batches -> INVALID, nothing else)
    p = write(tmp, 'real.log', REAL.splitlines())
    c, o = run([p, '--group', '1', '--min', '2'])
    check('run 101 RtLeanOff A/A on=512 off=512 4/1 rt' in o and '2 batches of 1 pair(s), 2/2 clean pairs' in o,
          f'the C++ line format parses: {o.strip()}')

    # 1. A/A (no effect) then A/B with a -0.15 ms effect: 35 pairs per minute at 42 fps, ~1 min each
    aa = runlines(1, 'A/A', 0.0, 35, seed=1, on=512, off=512)
    ab = runlines(2, 'A/B', -0.15, 35, seed=2)
    p = write(tmp, 'go.log', aa + ['10:01:00.000 frame ab: stop run=1 (keys changed)'] + ab)
    c, o = run([p])
    lines = o.strip().splitlines()
    check(c == 0 and lines[0].endswith('A/A PASS') and lines[1].endswith('-> GO') and '35 batches of 1 pair(s)' in lines[1],
          'A/A PASS then A/B -0.15 ms: GO (exit 0), 35 one-cycle batches at 42 fps')
    m = re.search(r'ON-OFF = ([+-][\d.]+) ms \[CI 95 % ([+-][\d.]+)\.\.([+-][\d.]+)\].*?MDE ([\d.]+)', lines[1])
    check(m and float(m.group(2)) < -0.15 < float(m.group(3)) and float(m.group(4)) < 0.2,
          f'A/B: the CI covers the true -0.15 and the MDE is under 0.2 ms ({m.groups() if m else None})')

    # 2. pass metric: on the same runs the pass column has its own effect (-0.05) -> GO with --metric pass
    ab2 = runlines(2, 'A/B', 0.0, 35, seed=3, pass_effect=-0.05)
    p = write(tmp, 'pass.log', aa + ab2)
    c, o = run([p, '--metric', 'pass'])
    check(c == 0 and o.strip().splitlines()[-1].endswith('-> GO'), 'pass metric: -0.05 ms pass effect -> GO')
    c, o = run([p, '--metric', 'rt'])
    check(c == 2 and 'NOT RESOLVED' in o.strip().splitlines()[-1], 'rt on a lever with no rt effect: NOT RESOLVED (exit 2)')

    # 3. NO-GO: +0.2 ms
    p = write(tmp, 'nogo.log', aa + runlines(2, 'A/B', +0.2, 35, seed=4))
    c, o = run([p])
    check(c == 1 and o.strip().splitlines()[-1].endswith('-> NO-GO'), 'A/B +0.2 ms: NO-GO (exit 1)')

    # 4. no A/A in the input: INVALID unless --no-aa
    p = write(tmp, 'noaa.log', runlines(2, 'A/B', -0.15, 35, seed=2))
    c, o = run([p])
    check(c == 3 and 'no passing A/A run' in o, 'A/B without an A/A run: INVALID (exit 3)')
    c, o = run([p, '--no-aa'])
    check(c == 0 and 'no A/A control' in o and o.strip().endswith('the MDE is unverified)'), '--no-aa: GO marked "no A/A control"')

    # 5. A/A FAIL (a biased instrument: the first arm is always more expensive) -> exit 4, the A/B run is A/A FAIL too
    rnd = random.Random(5)
    bad = [start(1, 'A/A', 512, 512)]
    for cyc in range(35):
        b = 9.0 + rnd.gauss(0, 0.5)
        bad.append(pair(1, cyc, b + 0.3 + rnd.gauss(0, 0.1), b + rnd.gauss(0, 0.1)))
    p = write(tmp, 'aafail.log', bad + ab)
    c, o = run([p])
    lines = o.strip().splitlines()
    check(c == 4 and lines[0].endswith('A/A FAIL') and 'A/A FAIL (an A/A run of this session failed' in lines[1],
          'a biased A/A: A/A FAIL (exit 4); the A/B run of the same lever/blocks reads A/A FAIL')

    # 6. hitches and short arms are dropped; too few batches -> INVALID
    hl = [start(3, 'A/A', 512, 512)] + [pair(3, cc, 9.0, 9.0 + (0.01 if cc % 2 else -0.01)) for cc in range(10)]
    hl.append(pair(3, 10, 30.0, 9.0, ftmax=(120.0, 25.0)))    # a loading hitch
    hl.append(pair(3, 11, 9.0, 9.0, n=(10, 32)))              # an arm with too few frames
    p = write(tmp, 'hitch.log', hl)
    c, o = run([p])
    check(c == 0 and '10/12 clean pairs (dropped: 1 few frames, 1 hitch; hitches on/off 1/0)' in o and o.strip().endswith('A/A PASS'),
          'a hitch pair and a short arm are dropped (10/12 clean), A/A PASS')
    p = write(tmp, 'few.log', [start(4, 'A/A', 512, 512)] + [pair(4, cc, 9.0, 9.0) for cc in range(5)])
    c, o = run([p])
    check(c == 3 and o.strip().endswith('-> INVALID'), 'five pairs: INVALID (fewer than 8 batches)')

    # 7. batches: at 90 fps a 72-frame cycle lasts 0.8 s -> batches of 3 pairs (~2 s); --group overrides
    fast = [start(5, 'A/A', 512, 512)] + [pair(5, cc, 5.0, 5.0 + (0.01 if cc % 2 else -0.01), ft=11.1, ftmax=(12, 12)) for cc in range(60)]
    p = write(tmp, 'fast.log', fast)
    c, o = run([p])
    check('20 batches of 3 pair(s)' in o, 'auto batches at 90 fps: 3 pairs (~2 s) each, 20 batches from 60 pairs')
    c, o = run([p, '--group', '1'])
    check('60 batches of 1 pair(s)' in o, '--group 1: one batch per pair')

    # 8. statistics against the C++ side's test values (frame_ab_test.h: d = 1..5 -> CI half 2.776 sqrt(2.5)/sqrt(5))
    sys.path.insert(0, HERE)
    import frame_ab
    s = frame_ab.summarize([1, 2, 3, 4, 5])
    half = 2.776 * (2.5 ** 0.5) / (5 ** 0.5)
    check(abs(s['mean'] - 3) < 1e-12 and abs(s['hi'] - (3 + half)) < 1e-9 and abs(s['mde'] - (2.776 + 0.941) * (2.5 ** 0.5) / (5 ** 0.5)) < 1e-9,
          'summarize: mean, CI and MDE as frame_ab.h Summarize')
    check(frame_ab.group_for(2.0, 72, 23.8) == 1 and frame_ab.group_for(2.0, 72, 11.1) == 3, 'group_for = frame_ab.h BatchPairs')

    # 9. the TSV input (header + rows) and --run
    tsv = ['# frame ab run=7 lever=RtLeanOff mode=A/A on=512 off=512 frames=32 guard=4 pass=1 tsc_mhz=3000.0',
           'run\tcycle\tfirst\tn_on\tn_off\tbad_on\tbad_off\trt_on_ms\trt_off_ms\tpass_on_ms\tpass_off_ms\tft_on_ms\tft_off_ms\tftmax_on_ms\tftmax_off_ms']
    rnd = random.Random(9)
    for cc in range(20):
        b = 9 + rnd.gauss(0, 0.3)
        tsv.append('\t'.join(['7', str(cc), 'on' if cc % 2 == 0 else 'off', '32', '32', '0', '0', f'{b + rnd.gauss(0, .1):.4f}',
                              f'{b + rnd.gauss(0, .1):.4f}', '6.0', '6.0', '23.8', '23.8', '25.0', '25.0']))
    p = write(tmp, 'frame_ab_20261207_100000_run7.tsv', tsv)
    c, o = run([p, '--run', '7'])
    check(c == 0 and 'run 7 RtLeanOff A/A' in o and '20/20 clean pairs' in o and o.strip().endswith('A/A PASS'), 'TSV input, --run 7: A/A PASS')
    c, o = run([p, '--run', '8'])
    check(c == 3 and 'no run 8' in o, '--run of a run not in the input: INVALID')

    # 10. (review 5) lopsided hitches: the lever may cause them -> INVALID; balanced hitches are only dropped
    rnd = random.Random(10)
    hl = [start(11, 'A/A', 512, 512)]
    for cc in range(30):
        hl.append(pair(11, cc, 9 + rnd.gauss(0, .05), 9 + rnd.gauss(0, .05), ftmax=(80.0, 25.0) if cc % 7 == 0 else (25.0, 25.0)))
    p = write(tmp, 'lopsided.log', hl)
    c, o = run([p])
    check(c == 3 and 'hitches on/off 5/0' in o and 'lopsided hitches: on 5 / off 0' in o and o.strip().endswith('them)'),
          'five hitches in the ON arm only: INVALID (lopsided), counts per arm printed')
    hb = [start(12, 'A/A', 512, 512)]
    for cc in range(30):
        fm = (80.0, 25.0) if cc in (3, 17) else (25.0, 80.0) if cc in (9, 21) else (25.0, 25.0)
        hb.append(pair(12, cc, 9 + rnd.gauss(0, .05), 9 + rnd.gauss(0, .05), ftmax=fm))
    p = write(tmp, 'balanced.log', hb)
    c, o = run([p])
    check(c == 0 and 'hitches on/off 2/2' in o and o.strip().endswith('A/A PASS'), 'two hitches per arm: dropped, not lopsided, A/A PASS')

    # 11. (review 6) A/A too weak: an A/A with 4x the A/B's noise -> its MDE is over 1.5 x the A/B's -> INVALID
    weak = runlines(1, 'A/A', 0.0, 35, seed=11, sd=0.4)
    strong_ab = runlines(2, 'A/B', -0.15, 35, seed=2, sd=0.1)
    p = write(tmp, 'weak.log', weak + strong_ab)
    c, o = run([p])
    lines = o.strip().splitlines()
    check(c == 3 and lines[0].endswith('A/A PASS') and 'A/A too weak' in lines[1], f'A/A MDE over 1.5 x the A/B MDE: INVALID "A/A too weak"')
    c, o = run([p, '--aa-mde', '10'])
    check(c == 0 and o.strip().endswith('-> GO'), '--aa-mde 10: the same A/A is strong enough, GO')

    # 12. (review 7) two DCS starts in one log, both with runs 1 (A/A) and 2 (A/B): each A/B is matched with its own
    #     session's A/A; the first session's A/A fails, the second's passes
    s1 = ['09:00:00.000 config: ini loaded at 09:00:00.000, 300 keys'] + bad + runlines(2, 'A/B', -0.15, 35, seed=12)
    s2 = ['11:00:00.000 config: ini loaded at 11:00:00.000, 300 keys'] + aa + runlines(2, 'A/B', -0.15, 35, seed=13)
    p = write(tmp, 'sessions.log', s1 + s2)
    c, o = run([p])
    lines = o.strip().splitlines()
    check(len(lines) == 4 and lines[0].startswith('run 1 (session 1)') and lines[0].endswith('A/A FAIL') and
          'A/A FAIL (an A/A run of this session failed' in lines[1] and lines[2].startswith('run 1 (session 2)') and
          lines[2].endswith('A/A PASS') and lines[3].startswith('run 2 (session 2)') and lines[3].endswith('-> GO') and c == 0,
          'two sessions with the same run ids: both kept; each A/B judged by its own session\'s A/A')
    # without the "ini loaded" line: a run id that does not grow opens a new session
    p = write(tmp, 'sessions2.log', bad + runlines(2, 'A/B', -0.15, 35, seed=12) + aa + runlines(2, 'A/B', -0.15, 35, seed=13))
    c, o = run([p])
    lines = o.strip().splitlines()
    check(len(lines) == 4 and '(session 2)' in lines[2] and lines[3].endswith('-> GO'), 'a run id seen again opens a new session')

    # 13. (review 3) passtid=other: --metric pass INVALID, --metric rt unaffected
    po = [start(14, 'A/A', 512, 512)]
    rnd = random.Random(14)
    for cc in range(30):
        po.append(pair(14, cc, 9 + rnd.gauss(0, .05), 9 + rnd.gauss(0, .05), passtid='other' if cc == 5 else 'same'))
    p = write(tmp, 'passother.log', po)
    c, o = run([p, '--metric', 'pass'])
    check(c == 3 and 'another thread than the frame boundary in 1 pair(s)' in o, 'a pair with passtid=other: --metric pass INVALID')
    c, o = run([p, '--metric', 'rt'])
    check(c == 0 and o.strip().endswith('A/A PASS'), 'the same run on rt: A/A PASS')

print('failures:', fails)
sys.exit(1 if fails else 0)
