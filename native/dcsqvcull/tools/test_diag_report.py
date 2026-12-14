"""Test of diag_report.py on the payload's own lines (copied verbatim from DcsQvCullTests' QV_DIAG_ONLY output,
2026-12-07: the C++ formatters' format as it is) and synthetic windows built from them. Read only; writes only a temp
folder. Usage: py -3 -I test_diag_report.py"""
import json, os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True
sys.path.insert(0, HERE)
import diag_report as dr  # noqa: E402

fails = 0


def check(ok, what):
    global fails
    fails += 0 if ok else 1
    print(('PASS ' if ok else 'FAIL ') + what)


BOX = ('blackbox: sec=0.1 frames=10 fps=83.3 ft_p50=11.00 ft_p95=22.20 rt_busy=10.00 cad_hz=90 cad=90/10/0/0/0 | rt '
       'outside=7.000 gbuffer=4.000 cascades=0.000 flat=0.000 terrain=0.000 forward=0.000 transparent=0.000 post=0.000 '
       'dlss=0.000 other=0.000 xr=0.000 passes=4.000 | gpu n=1 outside=0.000 gbuffer=6.000 cascades=0.000 flat=0.000 '
       'terrain=0.000 forward=0.000 transparent=0.000 post=0.000 dlss=5.000 other=0.000 xr=0.000 sum=11.000 | '
       'self_us=5.00 drop=0 gdrop=0 gtrunc=0 gdisj=0 gtog=0 gtogleft=0')
ITEMS = """terrain items: sec=10.0 frames=100 timed=100 sampled=12 read=11 lost=0 overflow=0 floor_ns=20.0 item_ovh_ns=0.0
terrain items view: group=gbuffer view=2(focus-L) calls=1.00 loop_ms=1.800 loop_net_ms=1.800 patch_n=0.0 patch_us=0.000 patch_us_net=0.000 patch_p50=0.00 patch_p90=0.00 patch_ms=0.000 inst_n=10.0 inst_us=1.500 inst_us_net=1.480 inst_p50=1.00 inst_p90=2.00 inst_ms=0.015 inst_drawn=10 inst_empty_items_pct=40.0 inst_draws=12 inst_empty_draws_pct=50.0
terrain items view: group=gbuffer view=3(focus-R) calls=1.00 loop_ms=0.000 loop_net_ms=0.000 patch_n=0.0 patch_us=0.000 patch_us_net=0.000 patch_p50=0.00 patch_p90=0.00 patch_ms=0.000 inst_n=0.0 inst_us=0.000 inst_us_net=0.000 inst_p50=0.00 inst_p90=0.00 inst_ms=0.000
terrain items B1: gbuffer_item_us=1.480 patch_us=1.480 inst_us=1.480 -> gbuffer recorder NO-GO (threshold 1.6 us); focus_loop_ms=1.800 focus_items=10.0 focus_loop_net_ms=1.800 -> FocusTwin stays closed (threshold 3.0 ms per frame on the net loop, views 2+3 by depth target identity)"""
PHASES = """terrain phases: sec=10.0 calls=2 per_sec=0.2 total=3.750(2) A_setup=0.200(1) B_layers50=1.250(2) C_f58_50=0.100(1) D_f58_90=0.300(1) E_layers58=0.400(1) F_dispatch78=0.500(1) G_layers28=0.600(1) rest=1.450 | max total=4.000 A_setup=0.200 B_layers50=1.300 C_f58_50=0.100 D_f58_90=0.300 E_layers58=0.400 F_dispatch78=0.500 G_layers28=0.600 | read_fail=0 | DCS's own timers, B includes its zone check
terrain phases B: 0:LayerA=0.550(2) 1:Layer_B=0.400(2) 2:?=0.300(1)"""
MARKS = ('# frame marks tsc_mhz=3000.000 qpc_hz=10000000\nqpc\ttsc\tframe\tquad\trun\tcycle\tarm\tcounted\tblock\n'
         '123456789\t42\t7\t8\t3\t2\t1\t1\t1\n')


def stamp(lines, t='12:00:00.000 '):
    return '\n'.join(t + l for l in lines.splitlines())


def run(args):
    p = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'diag_report.py')] + args, capture_output=True,
                       text=True)
    return p.returncode, p.stdout + p.stderr


# --- blackbox ---------------------------------------------------------------
w = dr.parse_blackbox([BOX])
check(len(w) == 1 and w[0]['frames'] == 10 and w[0]['rt']['gbuffer'] == 4.0 and w[0]['gpu']['dlss'] == 5.0 and
      w[0]['gpu_sum'] == 11.0 and w[0]['cad'] == [90, 10, 0, 0, 0] and w[0]['self_us'] == 5.0 and w[0]['cad_hz'] == 90,
      'blackbox: the C++ line parses (rt and gpu sections apart, cadence, self cost)')
# Two windows: frame-weighted render-thread means, GPU weighted by sampled frames.
b2 = BOX.replace('frames=10', 'frames=30').replace('gbuffer=4.000', 'gbuffer=2.000', 1).replace('gpu n=1', 'gpu n=3') \
    .replace('gbuffer=6.000', 'gbuffer=2.000').replace('sum=11.000', 'sum=7.000').replace('self_us=5.00', 'self_us=25.00')
s = dr.summarize_blackbox(dr.parse_blackbox([BOX, b2]))
check(abs(s['rt']['gbuffer'] - (4 * 10 + 2 * 30) / 40) < 1e-9 and abs(s['gpu']['gbuffer'] - (6 * 1 + 2 * 3) / 4) < 1e-9
      and abs(s['self_us'] - (5 * 10 + 25 * 30) / 40) < 1e-9 and s['frames'] == 40 and s['ship_on'],
      'blackbox: run means weighted by frames (rt) and sampled frames (gpu); 20 us self is within 0.02 ms')
# gtog (review 3): older lines without it parse as 0; a line with it sums over windows and shows in the report.
w_tog = dr.parse_blackbox([BOX, BOX.replace('gtog=0 gtogleft=0', 'gtog=2 gtogleft=1')])
s_tog = dr.summarize_blackbox(w_tog)
check(w[0]['gtog'] == 0 and w[0]['gtogleft'] == 0 and s_tog['gtog'] == 2 and s_tog['gtogleft'] == 1,
      'blackbox: gtog / gtogleft parsed (0 when absent), summed over windows')
check(any('charged to the bucket before the gap' in l for l in dr.report_blackbox(w_tog, s_tog, None)) and
      any('table toggles 2 (put back), left toggled 1' in l for l in dr.report_blackbox(w_tog, s_tog, None)),
      'blackbox report: says idle GPU gaps go to the bucket before them; shows table toggles')
s_over = dr.summarize_blackbox(dr.parse_blackbox([BOX.replace('self_us=5.00', 'self_us=20.01')]))
check(not s_over['ship_on'], 'blackbox: 20.01 us self per frame is over the ship-on threshold')
OFXR = ['seq=1 ms=1000.5 tid=7 phase=E op=copy_gpu result=0 dur_us=300 a=2 b=1000000 c=100',
        'seq=2 ms=1011.6 tid=7 phase=E op=copy_gpu result=0 dur_us=320 a=2 b=1000000 c=101',
        'seq=3 ms=1011.7 tid=7 phase=E op=copy_gpu result=5 dur_us=80 a=1 b=500000 c=' + str(101 + (1 << 40)),
        'seq=4 ms=9000.0 tid=7 phase=E op=copy_gpu result=0 dur_us=999 a=1 b=1 c=900']
o = dr.summarize_ofxr(dr.parse_ofxr(OFXR, None, 5.0))
check(o['frames'] == 2 and o['kinds']['bridge']['us_per_frame'] == 310 and o['kinds']['hud']['untimed'] == 1 and
      o['us_per_frame'] == 350, 'blackbox --ofxr: copy_gpu records per kind and OFXR frame, window cut, untimed flag')

with tempfile.TemporaryDirectory() as d:
    log = os.path.join(d, 'DcsQvCull.log')
    with open(log, 'w', encoding='utf-8') as f:
        f.write(stamp(BOX) + '\n' + stamp(b2) + '\n' + stamp(ITEMS) + '\n' + stamp(PHASES) + '\n')
    ofx = os.path.join(d, 'ofxr.log')
    with open(ofx, 'w', encoding='utf-8') as f:
        f.write('\n'.join(OFXR) + '\n')
    rc, out = run(['blackbox', log, '--ofxr', ofx, '--ofxr-to', '5'])
    check(rc == 0 and 'instrument cost: self 20.00 us per frame' in out and 'within' in out and
          'OFXR copies' in out and 'joined per run: DCS passes' in out,
          'blackbox CLI: table, run summary, cost verdict, OFXR join')
    rc, out = run(['items', log])
    check(rc == 0 and 'recorder NO-GO' in out and 'FocusTwin stays closed' in out and 'gbuffer/focus-L' in out and
          '(40.0 %)' in out, 'items CLI: per-view table, empty items, B1 verdict')
    rc, out = run(['phases', log, '--json'])
    j = json.loads(out)
    check(rc == 0 and j['summary']['phases']['total']['ms'] == 3.75 and j['summary']['phases']['A_setup']['n'] == 1 and
          j['summary']['layers']['1:Layer_B']['n'] == 2 and j['summary']['max']['B_layers50'] == 1.3 and
          j['summary']['read_fail'] == 0, 'phases CLI: call-weighted phases, layers, max, read failures (json)')
    mk = os.path.join(d, 'frame_marks_x.tsv')
    rows = ''.join('%d\t%d\t%d\t%d\t0\t0\t-1\t0\t0\n' % (1000000 + i * 111111, i, 10 + i + (i >= 5), 20 + i)
                   for i in range(10))
    with open(mk, 'w', encoding='utf-8') as f:
        f.write(MARKS.split('123456789')[0] + rows)
    rc, out = run(['marks', mk])
    check(rc == 0 and '10 marks over 11 frames (1 gaps' in out and 'interval median 11.11 ms' in out,
          'marks CLI: frame gaps and QPC intervals from the TSV')
    rc, out = run(['items', ofx])
    check(rc == 1 and 'no terrain items lines' in out, 'items CLI: a log without lines exits 1')

# --- items: review 3, the net focus loop decides ---------------------------------
net = [l.replace('loop_ms=1.800 loop_net_ms=1.800', 'loop_ms=3.200 loop_net_ms=2.700') for l in ITEMS.splitlines()]
sn = dr.summarize_items(dr.parse_items(net))
check(abs(sn['focus_loop_ms'] - 2.7) < 1e-9 and sn['focus_twin'] == 'stays closed',
      'items: loop_net_ms (instrument overhead off) decides, not the raw 3.2 ms')

# --- items: verdict recomputed across windows ---------------------------------
two = ITEMS.splitlines()
hot = [l.replace('inst_us_net=1.480', 'inst_us_net=2.480').replace('loop_ms=1.800 loop_net_ms=1.800', 'loop_ms=3.400 loop_net_ms=3.400') for l in two]
si = dr.summarize_items(dr.parse_items(two + hot))
check(abs(si['gbuffer_item_us'] - 1.98) < 1e-9 and abs(si['focus_loop_ms'] - 2.6) < 1e-9 and si['recorder'] == 'GO'
      and si['focus_twin'] == 'stays closed', 'items: verdict from every window (item- and frame-weighted)')
# --- marks: the C++ row --------------------------------------------------------
meta, rows = dr.parse_marks(MARKS.splitlines())
check(meta['qpc_hz'] == 1e7 and rows[0]['frame'] == 7 and rows[0]['arm'] == 1 and rows[0]['block'] and
      rows[0]['counted'], 'marks: the C++ TSV header, meta line and row parse')

# --- budget: the C++ line (frame_budget_test.h kLine, byte for byte) -----------------
BUD = ('frame budget: v=1 sec=1.0 frames=2 fps=2.0 ft=20.000 | start=0.400 cull=3.000 topass=0.500 gbuffer=7.000 '
       'cascades=2.500 flat=1.000 terrain=0.500 forward=0.500 transparent=1.800 post=0.400 dlss=0.400 other=0.100 '
       'between=0.400 xr=1.000 unattr=0.500 | passes=14.200 top_passes=160.0 tupd=2.200 tupd_n=1.00 offcpu=1.000 '
       'rt_busy=19.000 | gpu_dcs=15.000 gpu_all=17.000 | self_us=10.00 drop=0 hooks=xr+cull+tupd miss=3.00')
bw = dr.parse_budget([BUD])
check(len(bw) == 1 and bw[0]['frames'] == 2 and bw[0]['slots']['gbuffer'] == 7.0 and bw[0]['slots']['unattr'] == 0.5
      and bw[0]['overlays']['gpu_dcs'] == 15.0 and bw[0]['self_us'] == 10.0 and bw[0]['hooks'] == 'xr+cull+tupd',
      'budget: the C++ line parses (buckets, overlays, self cost, hooks)')
check(bw[0]['miss'] == 3.0 and dr.parse_budget([BUD.replace(' miss=3.00', '')])[0]['miss'] is None and
      dr.summarize_budget(bw)['miss'] == 3.0 and dr.summarize_budget(bw)['self_us_median'] == 10.0,
      'budget: miss= (first-sight classifications) parses; a line without it (first v=1 build) reads as na')
bna = BUD.replace('frames=2', 'frames=6').replace('gbuffer=7.000', 'gbuffer=3.000').replace(
    'unattr=0.500', 'unattr=4.500').replace('tupd=2.200 tupd_n=1.00 offcpu=1.000 rt_busy=19.000',
                                            'tupd=na tupd_n=na offcpu=na rt_busy=na').replace(
    'gpu_dcs=15.000 gpu_all=17.000', 'gpu_dcs=na gpu_all=na').replace('self_us=10.00', 'self_us=30.00').replace(
    'hooks=xr+cull+tupd', 'hooks=cull')
sb = dr.summarize_budget(dr.parse_budget([BUD, bna, BUD.replace('v=1 ', 'v=2 ')]))
check(sb['windows'] == 2 and sb['frames'] == 8 and abs(sb['slots']['gbuffer'] - (7 * 2 + 3 * 6) / 8) < 1e-9 and
      sb['overlays']['tupd'] == 2.2 and sb['overlays']['gpu_dcs'] == 15.0 and sb['partition_ok'] and
      abs(sb['self_us'] - (10 * 2 + 30 * 6) / 8) < 1e-9 and not sb['ship_on'] and sb['hooks'] == ['cull', 'xr+cull+tupd'],
      'budget: frame-weighted means, "na" left out of the overlay means, v=2 skipped, partition ok, 25 us is OVER')
sbad = dr.summarize_budget(dr.parse_budget([BUD.replace('unattr=0.500', 'unattr=0.900')]))
check(not sbad['partition_ok'] and sbad['ship_on'], 'budget: buckets + unattr != ft is reported as a broken partition')
with tempfile.TemporaryDirectory() as d:
    log = os.path.join(d, 'DcsQvCull.log')
    with open(log, 'w', encoding='utf-8') as f:
        f.write(stamp('perf: fps=50\n' + BUD + '\nframe budget: off (BlackBox=0)') + '\n')
    rc, out = run(['budget', log])
    check(rc == 0 and 'partition: buckets + unattr = ft' in out and '-> ok' in out and
          'instrument cost: self 10.00 us per frame' in out and 'within' in out and 'hooks xr+cull+tupd' in out,
          'budget CLI: table, partition check, cost verdict')
    rc, out = run(['budget', log, '--json'])
    check(rc == 0 and json.loads(out)['summary']['frames'] == 2, 'budget CLI: --json')

print('%d failure(s)' % fails)
sys.exit(1 if fails else 0)
