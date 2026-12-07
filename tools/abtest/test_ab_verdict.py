"""Tests of ab_verdict.py. Usage: py -3 -I tools\abtest\test_ab_verdict.py

1. Synthetic (always): an arm folder written here with marks.tsv, DcsQvCull.log and an OFXR flight log, checked for the
   seconds-over-budget table (U T3) and the budget / cadence metrics' verdicts.
2. Recorded flights (when the main checkout's artifacts are there; DCSC_ARTIFACTS overrides): the reference values of
   artifacts\\tools-validity\\test_ab_verdict.py, and the pilot flight of 2026-12-06 against U_MISSED_WINS 1.1.
"""
import datetime as dt, os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
AB = os.path.join(HERE, 'ab_verdict.py')
fails = passes = 0


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + detail if detail else ''))


def run(args):
    p = subprocess.run([sys.executable, '-I', AB] + args, capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def row(out, name, col=0):
    m = re.search(r'^  ' + re.escape(name) + r'\s+(.*)$', out, re.M)
    return m.group(1).split()[col] if m else None


# ---------- 1. synthetic arm: 8 blocks of 20 s, ABBA BAAB, CPU p90 20 ms in A and 24 ms in B, GPU p90 23 ms in both
def synth(root):
    t0 = dt.datetime(2026, 12, 7, 10, 0, 0)
    arms = ['off', 'on', 'on', 'off', 'on', 'off', 'off', 'on']
    with open(os.path.join(root, 'marks.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('time\tqpc\tlabel\n')
        fh.write(f'{t0.isoformat()}\t0\tsettle\n')
        for i, a in enumerate(arms):
            fh.write(f'{(t0 + dt.timedelta(seconds=10 + 20 * i)).isoformat()}\t0\tblock {i + 1} test {a}\n')
        fh.write(f'{(t0 + dt.timedelta(seconds=10 + 20 * len(arms))).isoformat()}\t0\tend\n')
    with open(os.path.join(root, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
        prev = None
        for i, a in enumerate(arms):
            v = 1 if a == 'on' else 0
            if prev is None or v != prev:
                t = t0 + dt.timedelta(seconds=10 + 20 * i + 1)
                old = 0 if prev is None else prev
                if prev is None and v == 0:
                    old = 1
                fh.write(f'{t.strftime("%H:%M:%S.%f")[:-3]} config: ini reloaded at {t.strftime("%H:%M:%S.%f")[:-3]}, '
                         f'keys changed: Test.Lever {old}->{v} (1 keys, 1 engine)\n')
            prev = v
    with open(os.path.join(root, f'ofxr-bridge-flight-{t0.strftime("%Y%m%d-%H%M%S")}-pid1.log'), 'w', encoding='utf-8') as fh:
        seq = 0
        for s in range(1, 11 + 20 * len(arms)):          # the record at t covers (t - 1 s, t]
            blk = (s - 11) // 20 if s >= 11 else -1
            on = blk >= 0 and arms[blk] == 'on'
            cpu = 24000 if on else 20000
            gpu = 34000 if s % 20 == 0 else 23000          # one GPU spike over 3X per 20 s, in both arms
            ms = s * 1000.0
            seq += 1; fh.write(f'seq={seq} ms={ms:.3f} tid=1 phase=I op=adaptive_throughput result=1 dur_us=0 a={cpu} b={gpu} c=10\n')
            # result=6: 30 frames, A: 20 at 2 + 10 at 3, B: 10 at 2 + 18 at 3 + 2 late; 1 missed 1X slot every second
            f2, f3, late = (10, 18, 2) if on else (20, 10, 0)
            a = (f2 << 16) | (f3 << 32) | (late << 48)
            seq += 1; fh.write(f'seq={seq} ms={ms + 0.01:.3f} tid=1 phase=I op=adaptive_throughput result=6 dur_us=0 a={a} b=0 c={1 << 48}\n')


with tempfile.TemporaryDirectory() as d:
    arm = os.path.join(d, 'synth_arm')
    os.makedirs(arm)
    synth(arm)
    c, o = run([arm, '--budget'])
    # whole flight: seconds 1..170 = 170; CPU over 2X = the 80 B seconds; GPU over 2X = all 170 (23 ms)
    check(c == 0 and row(o, 'seconds') == '170' and row(o, 'cpu over 2X') == '80' and row(o, 'gpu over 2X') == '170'
          and row(o, 'both over 2X') == '80' and row(o, 'gpu only 2X') == '90' and row(o, 'cpu only 2X') == '0',
          'budget, whole flight: 170 s, CPU over 2X 80, GPU 170, both 80, GPU only 90, CPU only 0', o)
    # GPU spikes at s = 20, 40, ..., 160: 8 seconds over 3X, GPU near 2X (|23-22.2| <= 2) for the other 162
    check(row(o, 'gpu over 3X') == '8' and row(o, 'gpu near 2X') == '162' and row(o, 'cpu near 2X') == '80',
          'budget, whole flight: GPU over 3X 8 s (the spikes), GPU near 2X 162, CPU near 2X 80 (24 ms is, 20 ms is 2.2 away)', o)
    # cadence over 170 s: A seconds (10 lead-in + 80) 20/10/0, B 80 s 10/18/2 -> 2: (90*20+80*10)/(170*30) = 51.0 %
    check(row(o, 'frames 2 %') == '51.0' and row(o, 'late frames %') == '3.1' and row(o, 'missed 1X slots') == '170',
          'budget, whole flight: cadence shares from result=6 (2: 51.0 %, late 3.1 %), 170 missed 1X slots', o)
    tsv = os.path.join(d, 'budget.tsv')
    c, o = run([arm, '--budget', '--a', 'off', '--b', 'on', '--settle', '2', '--tsv', tsv])
    # per arm, settle 2 s: the records that end inside [mark+2, next mark] = 19 (mark+2 .. mark+20)
    check(c == 0 and row(o, 'seconds', 0) == '76' and row(o, 'seconds', 1) == '76'
          and row(o, 'cpu over 2X', 0) == '0' and row(o, 'cpu over 2X', 1) == '76',
          'budget per arm: 76 s each (4 x 19), CPU over 2X 0 in off, 76 in on', o)
    check(os.path.exists(tsv) and open(tsv, encoding='utf-8').readline().strip() == 'figure\toff\ton',
          'budget per arm: --tsv written with one column per arm')
    c, o = run([arm, '--a', 'off', '--b', 'on', '--metric', 'cpuonly2x', '--settle', '2'])
    check(c == 2 and '4/4 clean pairs' in o, 'cpuonly2x: 0 in both arms (the GPU is over too) -> NOT RESOLVED, 4 clean pairs', o)
    c, o = run([arm, '--a', 'off', '--b', 'on', '--metric', 'both2x', '--settle', '2'])
    check(c == 1 and '+100.000 % of s' in o and 'Test.Lever 0 -> 1' in o, 'both2x: +100 % of s -> NO-GO, toggle Test.Lever 0 -> 1', o)
    c, o = run([arm, '--a', 'off', '--b', 'on', '--metric', 'late', '--settle', '2'])
    check(c == 1 and '+6.667 % of frames' in o, 'late: +6.667 % of frames (2 of 30) -> NO-GO', o)
    c, o = run([arm, '--a', 'off', '--b', 'on', '--metric', 'cad3x', '--settle', '2'])
    check(c == 1 and '+26.667 % of frames' in o, 'cad3x: +26.667 % of frames (18 vs 10 of 30) -> NO-GO', o)
    c, o = run([arm, '--a', 'off', '--b', 'on', '--metric', 'cpup90', '--settle', '2'])
    check(c == 1 and '+4.000 ms' in o, 'cpup90: +4.000 ms -> NO-GO', o)
    empty = os.path.join(d, 'empty'); os.makedirs(empty)
    c, o = run([empty, '--budget'])
    check(c == 3 and 'INVALID' in o, 'budget on a folder with no flight log: INVALID (exit 3)', o)

# ---------- 2. recorded flights
art = os.environ.get('DCSC_ARTIFACTS')
if not art:
    try:
        common = subprocess.run(['git', '-C', HERE, 'rev-parse', '--git-common-dir'], capture_output=True, text=True).stdout.strip()
        art = os.path.join(os.path.dirname(os.path.abspath(os.path.join(HERE, common) if not os.path.isabs(common) else common)), 'artifacts')
    except OSError:
        art = ''
pilot = os.path.join(art, 'pilot-flight-2026-12-06')
if os.path.isdir(pilot):
    c, o = run([pilot, '--budget'])
    # U_MISSED_WINS 1.1 (manual count): 468 s, CPU 129, GPU 104, both 98, CPU only 31, GPU only 6. The script counts
    # strictly over 22.22 ms: GPU 103, both 97, CPU only 32 (one second at the edge).
    check(c == 0 and row(o, 'seconds') == '468' and row(o, 'cpu over 2X') == '129' and abs(int(row(o, 'gpu over 2X')) - 104) <= 1
          and abs(int(row(o, 'both over 2X')) - 98) <= 1 and abs(int(row(o, 'cpu only 2X')) - 31) <= 1 and row(o, 'gpu only 2X') == '6',
          'pilot flight 2026-12-06: 468 s, CPU 129 / GPU 103 / both 97 / CPU only 32 / GPU only 6 (U 1.1: 129/104/98/31/6, +-1)', o)
    check(abs(int(row(o, 'gpu near 2X')) - 93) <= 1 and abs(int(row(o, 'cpu near 2X')) - 34) <= 1,
          'pilot flight: GPU within +-2 ms of 2X in 94 s, CPU in 33 (U 1.1: 93 / 34, +-1)', o)
else:
    print(f'SKIP recorded pilot flight ({pilot} not found)')
old = os.path.join(art, 'tools-validity', 'test_ab_verdict.py')
if os.path.exists(old):
    # the original regression suite, run against this copy (it calls ab_verdict.py next to itself: run a copy of it here)
    src = open(old, encoding='utf-8').read()
    src = src.replace("HERE = os.path.dirname(os.path.abspath(__file__))", f"HERE = {os.path.dirname(old)!r}")
    src = src.replace("os.path.join(HERE, 'ab_verdict.py')", repr(AB))
    p = subprocess.run([sys.executable, '-I', '-c', src], capture_output=True, text=True)
    n = len(re.findall(r'^PASS ', p.stdout, re.M)); f = len(re.findall(r'^FAIL ', p.stdout, re.M))
    check(p.returncode == 0 and f == 0 and n >= 10, f'recorded runs (tools-validity suite on this copy): {n} passed, {f} failed', p.stdout[-2000:])
else:
    print('SKIP recorded runs (artifacts\\tools-validity not found)')

print(f'{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
