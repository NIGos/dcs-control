"""Test of gap_report.py on synthetic gap run output with known effects (fixed seed). Writes only a temp folder.
Usage: py -3 -I test_gap_report.py"""
import os, random, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
fails = 0


def check(ok, what):
    global fails
    fails += 0 if ok else 1
    print(('PASS ' if ok else 'FAIL ') + what)


def run(args):
    p = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'gap_report.py')] + args, capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


HEAD = 'run,block,round,step,name,on,kind,occ,n,ms_mean,ms_sd,stat_n,ia,vs,cprims,ps,samples\n'


def blocks_csv(path, rounds=4, seed=7):
    """Two steps: 'K1' saves 0.50 ms in kind 1 (and its PS invocations), 'W2 empty-indirect' saves 0.02 ms in kind 2
    (below --min 0.03 for the kind row but visible in 'all passes'). Kind 2 has a dispatch op row (occ 206)."""
    rnd = random.Random(seed)
    steps = [('K1', {1: -0.50}), ('W2 empty-indirect', {2: -0.02})]
    lines, b = [HEAD], 0

    def block(rd, si, name, on, eff):
        nonlocal b
        noise = lambda: rnd.gauss(0, 0.002)
        eff = eff if on else {}
        k1, k2 = 4.0 + eff.get(1, 0) + noise(), 2.0 + eff.get(2, 0) + noise()
        skips = (3000.0 if si == 0 else 120.0) if on else 0.0
        h = lambda kind, occ: '0,%d,%d,%d,%s,%d,%d,%d,' % (b, rd, si, name, 1 if on else 0, kind, occ)
        lines.append(h(-1, -1) + '36,%.5f,0.1,0,0,0,0,0,0\n' % (12.0 + k1 + k2 - 6.0 + noise()))
        lines.append(h(-2, -1) + '36,%.5f,0.1,0,0,0,0,0,0\n' % (k1 + k2 + 1.0))
        lines.append(h(-3, -1) + '36,%.3f,0,0,0,0,0,0,0\n' % skips)
        ps = 5e6 * (0.5 if (on and si == 0) else 1.0)
        lines.append(h(1, -1) + '36,%.5f,0.01,36,1000000,900000,800000,%.0f,%.0f\n' % (k1, ps, ps * 4))
        lines.append(h(1, 0) + '36,%.5f,0.01,36,0,0,0,0,0\n' % k1)
        lines.append(h(2, -1) + '36,%.5f,0.01,36,500000,400000,300000,2000000,8000000\n' % k2)
        lines.append(h(2, 206) + '36,%.5f,0.01,0,0,0,0,0,0\n' % (0.30 + (eff.get(2, 0) if on else 0)))
        b += 1

    for rd in range(rounds):
        for si, (name, eff) in enumerate(steps):
            block(rd, si, name, False, eff)
            block(rd, si, name, True, eff)
    block(rounds - 1, len(steps) - 1, steps[-1][0], False, {})
    open(path, 'w', encoding='utf-8', newline='').write(''.join(lines))


def section(out, name):
    s = out.split(name + ':', 1)
    if len(s) < 2:
        return ''
    rest = s[1]
    cut = [i for i in (rest.find('\nK1:'), rest.find('\nW2 empty-indirect:')) if i > 0]
    return rest[:min(cut)] if cut else rest


def val(sec, label):
    for line in sec.splitlines():
        if line.strip().startswith(label):
            return float(line.strip()[len(label):].split('+-')[0])
    return float('nan')


tmp = tempfile.mkdtemp(prefix='gap_report_test_')
bp = os.path.join(tmp, 'blocks.csv')
blocks_csv(bp)
code, out = run(['blocks', bp, '--csv', os.path.join(tmp, 'report.csv')])
check(code == 0, 'blocks: exit 0')
k1 = section(out, 'K1')
w2 = section(out, 'W2 empty-indirect')
check('4 pairs' in k1 and '4 pairs' in w2, 'blocks: 4 ON/OFF pairs per step (closing OFF block used)')
check(abs(val(k1, 'kind 1') + 0.50) < 0.01, 'blocks: K1 kind 1 delta -0.50 ms')
check(abs(val(k1, 'all passes') + 0.50) < 0.01, 'blocks: K1 all passes -0.50 ms')
check(abs(val(k1, 'period') + 0.50) < 0.01, 'blocks: K1 period follows the kind (-0.50 ms)')
check('kind 2 ' not in k1.replace('statistics kind', ''), 'blocks: K1 leaves kind 2 out (below --min)')
check('ps -2.500' in k1, 'blocks: K1 statistics: PS invocations -2.5 M of the kind that moved most')
check('3000.0 draws' in k1, 'blocks: K1 skips per frame from kind -3')
check(abs(val(w2, 'all passes') + 0.02) < 0.006, 'blocks: W2 all passes -0.02 ms (below the kind row threshold)')
check('kind 2 dispatch' not in w2, 'blocks: op row under --min is left out')
code, out2 = run(['blocks', bp, '--min', '0.01'])
w2b = section(out2, 'W2 empty-indirect')
check(abs(val(w2b, 'kind 2 dispatch') + 0.02) < 1e-6, 'blocks: --min 0.01 shows the kind 2 dispatch row (-0.02 ms exact)')
rep = open(os.path.join(tmp, 'report.csv'), encoding='utf-8').read().splitlines()
check(rep[0].startswith('step,pairs,skips_per_frame,row') and any(r.startswith('K1,4,3000.00,kind 1,') for r in rep),
      'blocks: --csv writes one row per reported line')

wp = os.path.join(tmp, 'w2.csv')
open(wp, 'w', encoding='utf-8', newline='').write(
    'run,kind,kind_name,sampled_frames,draws_per_frame,empty_per_frame,empty_share,culled,wrong\n'
    '0,1,"GBufferPass",90,4100.00,3900.00,0.9512,140000,70\n'
    '0,2,"ShadowmapPass",90,800.00,200.00,0.2500,7000,0\n')
code, out = run(['w2', wp, '--blocks', bp])
check(code == 0, 'w2: exit 0')
check('3900.00 ( 95.1 %)' in out and 'culled   140000 wrong     70 (0.05 % of culled)' in out, 'w2: per kind census and wrong-cull share')
check('all kinds (per run mean): draws 4900.00 empty 4100.00' in out, 'w2: totals over the kinds')
check('W2 empty-indirect: 4 pairs' in out and 'K1:' not in out, 'w2 --blocks: only the W2 step deltas')

pp = os.path.join(tmp, 'gap_passes.csv')
rows = ['serial,kind,depth,start_qpc_ns,end_qpc_ns']
for s in range(10):
    t = s * 20000000
    rows += ['%d,A#0,0,%d,%d' % (s, t, t + 4000000), '%d,op:copy,0,%d,%d' % (s, t + 4100000, t + 4200000),
             '%d,B#0,0,%d,%d' % (s, t + 4500000, t + 9500000), '%d,inner#-1,1,%d,%d' % (s, t + 5000000, t + 6000000),
             '%d,C#0,0,%d,%d' % (s, t + 10000000, t + 12000000)]
rows.append('3,calibration,0,1,1')
open(pp, 'w', encoding='utf-8', newline='').write('\n'.join(rows) + '\n')
code, out = run(['passes', pp])
check(code == 0 and '10 frames: top-level passes 3.0/frame' in out, 'passes: frames and top-level passes (nested and ops excluded)')
check('GPU busy in passes 11.000 ms' in out and 'gaps between passes 1.000 ms' in out and 'ops 0.100 ms' in out,
      'passes: busy 11 ms, gaps 0.5 + 0.5 ms, ops 0.1 ms')

lp = os.path.join(tmp, 'log.txt')
open(lp, 'w', encoding='utf-8').write(
    '10:00:00.000 gap: plan with 4 lines (DEVELOPMENT ONLY: the picture is wrong on purpose while a class is ablated)\n'
    '10:00:01.000 something else\n'
    '10:05:00.000   gap attribution: 400 frames attributed, 30 left out\n'
    '10:05:00.000 gap: W2 empty-indirect run 0: 90 frames read back (lost 0, overflow 0, staging failed 0)\n')
code, out = run(['log', lp])
check(code == 0 and out.count('\n') == 3 and 'something else' not in out, 'log: the three gap lines, nothing else')

code, out = run(['blocks', os.path.join(tmp, 'missing.csv')])
check(code != 0, 'blocks: a missing file is an error')
open(os.path.join(tmp, 'empty.csv'), 'w').write(HEAD)
code, out = run(['blocks', os.path.join(tmp, 'empty.csv')])
check(code == 2, 'blocks: an empty file exits 2')

shutil.rmtree(tmp, ignore_errors=True)
print('%d failure(s)' % fails)
sys.exit(1 if fails else 0)
