"""Test of contract_report.py on the payload's own line (copied verbatim from DcsQvCullTests' QV_CONTRACT_ONLY check
"contract: the summary line", 2026-12-07: the C++ formatter's format as it is) and synthetic windows built from it.
Read only; writes only a temp folder. Usage: py -3 -I test_contract_report.py"""
import json, os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True
sys.path.insert(0, HERE)
import contract_report as cr  # noqa: E402

fails = 0


def check(ok, what):
    global fails
    fails += 0 if ok else 1
    print(('PASS ' if ok else 'FAIL ') + what)


LINE = ('frame contract: sec=10.0 frames=900 fps=90.0 | views hmd=4.00 shadow=4.00 sensor=1.00 unknown=0 count_bad=0 '
        'depth=learnt depth_views=3600 mismatch=0 | passes=40.0 unknown_passes=900 hud=4.00 | content pose=899 begin=1 '
        'back=0 sim_back=0 sim_same=0 | judder_sd=1.291 judder_p95=1.500 judder_n=4 outliers=0 sim_step_sd=0.000 '
        'sim_n=0 | xr_end=900 events=1 scene=7 reader=1 self_us=0.00 | lua_n=0 lua_dsim=0.000 lua_dsim_sd=0.000 '
        'lua_same=0')


def stamp(lines, t='12:00:00.000 '):
    return '\n'.join(t + l for l in lines.splitlines())


def run(args):
    p = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'contract_report.py')] + args, capture_output=True,
                       text=True)
    return p.returncode, p.stdout


w = cr.parse_line('12:00:00.000 ' + LINE)
check(w['sec'] == 10 and w['frames'] == 900 and w['views_hmd'] == 4 and w['views_shadow'] == 4 and
      w['views_sensor'] == 1 and w['views_unknown'] == 0 and w['depth'] == 'learnt' and w['passes'] == 40 and
      w['unknown_passes'] == 900 and w['content_pose'] == 899 and w['content_begin'] == 1 and w['content_back'] == 0 and
      w['judder_sd'] == 1.291 and w['judder_p95'] == 1.5 and w['xr_end'] == 900 and w['scene'] == 7 and
      w['reader'] == 1 and w['self_us'] == 0 and w['lua_n'] == 0 and w['lua_same'] == 0, 'parse: every field of the C++ line, section-prefixed where names repeat')
check(cr.parse_line('12:00:00.000 frame contract: sec=10.0 frames=0 (no frame ended)')['empty'] and
      cr.parse_line('frame contract: started (block open, ...)') is None, 'parse: empty windows and event lines')

second = (LINE.replace('frames=900', 'frames=450').replace('judder_sd=1.291', 'judder_sd=2.000')
          .replace('depth_views=3600', 'depth_views=1800').replace('mismatch=0', 'mismatch=20')
          .replace('pose=899', 'pose=449').replace('xr_end=900', 'xr_end=450').replace('self_us=0.00', 'self_us=3.00'))
s = cr.summarize([cr.parse_line(LINE), cr.parse_line(second)])
check(s['frames'] == 1350 and abs(s['judder_sd'] - ((1.291 ** 2 * 4 + 4 * 4) / 8) ** 0.5) < 1e-9 and s['mismatch'] == 20 and
      abs(s['self_us'] - 1.0) < 1e-9 and s['content_pose'] == 1348, 'summary: frame-weighted means, pooled sd, totals')
vt = cr.verdicts(s)
check(any(ok is False and t.startswith('ordinal vs depth identity mismatches 0.370 %') for ok, t in vt) and
      any(ok is True and t.startswith('own cost 1.00 us') for ok, t in vt) and
      any(ok is True and t.startswith('unknown passes 3.33 %') for ok, t in vt) and
      any(ok is True and t.startswith('HMD views per frame 4.00') for ok, t in vt) and
      any(ok is True and t.startswith("frames with DCS's own content time 99.85 %") for ok, t in vt),
      'verdicts: mismatch 20 / 5400 views fails 0.1 %; unknown passes 3.33 %, 4 HMD views, 99.85 % pose, 1 us pass')
nox = cr.summarize([cr.parse_line(LINE.replace('xr_end=900', 'xr_end=0'))])
check(any(ok is None and 'no xrEndFrame' in t for ok, t in cr.verdicts(nox)),
      'verdicts: without xrEndFrame the content checks are SKIP, not FAIL')

with tempfile.TemporaryDirectory() as d:
    log = os.path.join(d, 'DcsQvCull.log')
    with open(log, 'w', encoding='utf-8') as fh:
        fh.write(stamp('frame contract: started (block open, content time DCS xrLocateViews, display time DCS xrEndFrame, '
                       'depth identity Depth boost capture)\n' + LINE + '\nframe contract: sec=10.0 frames=0 (no frame '
                       'ended)\nsomething else\n' + LINE) + '\n')
    rc, out = run([log])
    check(rc == 0 and 'event: started' in out and 'window 1: no frame ended' in out and 'PASS HMD views per frame 4.00' in out
          and 'run: 1800 frames in 20.0 s (90.0 fps)' in out, 'CLI: windows, events, run line, PASS verdicts, exit 0')
    rc, out = run([log, '--json'])
    j = json.loads(out)
    check(rc == 0 and len(j['windows']) == 3 and j['summary']['frames'] == 1800 and all(x['ok'] is not False
                                                                                        for x in j['verdicts']),
          'CLI --json')
    with open(log, 'a', encoding='utf-8') as fh:
        fh.write('12:00:30.000 ' + second + '\n')
    rc, out = run([log])
    check(rc == 1 and 'FAIL ordinal vs depth identity' in out, 'CLI: a failing self-check exits 1')

print(f'{fails} failure(s)')
sys.exit(1 if fails else 0)
