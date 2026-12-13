"""Synthetic test of early.py's FLY detection (review rev1 #25, 2026-12-09) through early_testlib.snap, the rig watchdog's
snapshot: FLY_RX = "WWT (Main): <aircraft>" (not "Wwt export ..." / "Export ..."), "rig autostart: flying", or DCS's own
"WORLD (Main): ModelTimeQuantizer: ANTIFREEZE ENABLED".
  py -3 -I test_early.py"""
import datetime as dt, os, shutil, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import early  # noqa: E402
import early_testlib as et  # noqa: E402

DAY = dt.datetime(2026, 12, 9)
T0 = 15 * 3600
fails = passes = 0


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + detail[-2000:] if detail else ''))


def ts(s):
    return f'{int(s) // 3600:02d}:{int(s) % 3600 // 60:02d}:{s % 60:06.3f}'


def iso(s):
    return (DAY + dt.timedelta(seconds=s)).isoformat()


def arm(root, dcs_lines=()):
    """A start with marks, fresh perf lines and a dcs.log holding only dcs_lines (no FLY line of its own)."""
    d = os.path.join(root, 'x_x_1209-1500_off'); os.makedirs(d)
    with open(os.path.join(d, 'marks.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('time\tqpc\tlabel\n' + f'{iso(T0)}\t1\taa 1\n' + f'{iso(T0 + 45)}\t2\taa 2\n')
    with open(os.path.join(d, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
        fh.write(''.join(f'{ts(T0 + 2 * k)} perf: fps=45.0 ft p50/p95=22.0/25.0 ms views=4\n' for k in range(40)))
    with open(os.path.join(d, 'run.json'), 'w', encoding='utf-8') as fh:
        fh.write('{"run": "x", "started": "%s"}' % iso(T0 - 100))
    with open(os.path.join(d, 'dcs.log'), 'w', encoding='utf-8') as fh:
        fh.write(''.join(f'2026-12-09 14:59:00.000 INFO    {l}\n' for l in dcs_lines))
    return d


def fly_of(fly, dcs_lines=()):
    root = tempfile.mkdtemp(prefix='early_')
    try:
        e = et.snap(arm(root, dcs_lines), DAY + dt.timedelta(seconds=T0 + 70), fly=fly)
        probs, info = early.common(e, None, module=False)
        return early.fly_reached(e), probs
    finally:
        shutil.rmtree(root, ignore_errors=True)


ok, probs = fly_of(True)
check(ok and not any('FLY not reached' in p for p in probs), 'WWT (Main): F-16C_50 -> FLY', str(probs))
ok, probs = fly_of('antifreeze')
check(ok and not any('FLY not reached' in p for p in probs), 'rev1 #25: ANTIFREEZE ENABLED only (no WWT export: 17:46 case) -> FLY', str(probs))
ok, probs = fly_of('wwtexport')
check(not ok and any('FLY not reached' in p for p in probs), 'rev1 #25: "WWT (Main): Wwt export installed!" only -> NOT FLY (the export loads in the menu)', str(probs))
ok, probs = fly_of(False)
check(not ok and any('FLY not reached' in p for p in probs), 'no FLY line at all -> NOT FLY', str(probs))
ok, probs = fly_of(False, ['WWT (Main): Export start'])
check(not ok, 'rev1 #25: "WWT (Main): Export start" -> NOT FLY', str(probs))
ok, probs = fly_of(False, ['WORLD (Main): ModelTimeQuantizer: ANTIFREEZE DISABLED'])
check(not ok, 'rev1 #25: "ANTIFREEZE DISABLED" is not the FLY line', str(probs))
check(early.FLY_RX.search('rig autostart: flying') is not None, 'the rig\'s "rig autostart: flying" line -> FLY')

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
