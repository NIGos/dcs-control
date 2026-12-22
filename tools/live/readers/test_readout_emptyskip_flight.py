"""Synthetic tests of the empty items flight test's readout (2026-12-21): specs/emptyskip_flight_20261221.json read by
readout_logcheck.py, and readout_emptyskip_flight.py's per-phase numbers, on logs written with the engine's format strings
(empty_item_lever.h, empty_item_skip.h), the mission's status script (make_eif_miz.py) and the rig's marks. No flight needed.
  py -3 -I tools/live/readers/test_readout_emptyskip_flight.py"""
import datetime as dt
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_emptyskip_flight as rf  # noqa: E402
import readout_logcheck as lc  # noqa: E402

SPEC = os.path.join(HERE, 'specs', 'emptyskip_flight_20261221.json')
T0 = dt.datetime(2026, 12, 21, 15, 0, 0)
PHASES = [(0, 'parked'), (60, 'taxi'), (120, 'takeoff'), (150, 'lowpass1'), (270, 'climb'), (400, 'high'), (500, 'descent'),
          (600, 'turn360'), (700, 'lowpass2'), (800, 'lowpass2_90'), (880, 'recover')]
S = 'empty items skip: '
LV = 'empty items lever: '


def loc(s):
    return T0 + dt.timedelta(seconds=s)


def dcs_line(s, text):
    u = loc(s).astimezone().astimezone(dt.timezone.utc)
    return u.strftime('%Y-%m-%d %H:%M:%S.000') + ' INFO    ' + text


def mod_line(s, text):
    return loc(s).strftime('%H:%M:%S.000') + ' ' + text


def check_line(kind, diff=0, rows=0):
    return (S + '%s phase=3 round=0 call=2 pass=gbuffer nth=0 depth=0:0 shading=1 items=40 left_out=30 late=0 cut=0 moved=0 both=0 places=40 '
            'tokens=100 cbytes=10 diff=%d order=0 blind=0 targets=4 size=1024x1024 bytes=1 rows_other=%d targets_blind=0 end_fixed=0 end_slots=0 '
            'end=- other=0 refused=0/0/0/0/0/0/0 first=-' % (kind, diff, rows))


def run_line(frames, lst, items, left, unchecked=0, chains='ok=500 cell=20 block=10'):
    return (S + 'run frames=%d list=%d loop_ms=0.1000 interval_ms=10.0000 calls=50.00 items=%.1f left_out=%.1f late=0.00 other=1.0 cut=0 '
            'reqs=1.0 missed=0 unchecked=%d refused=1.0/0.5/0.0/0.0/0.0/0.0/0.0 chains: %s; zoom by call: other/shading8/nth0=200' % (frames, lst, items, left, unchecked, chains))


def along(n, s=257.0):
    return LV + 'list %d along the way made in 210 ms: speed=%.0f m/s path=%.0f m proven=2300 by reach 25/50/100/250/500/1000 m: 50/40/30/200/400/1580' % (n, s, s * 15)


def good():
    dcs = [dcs_line(0, 'DcsQvCull (Main): rig autostart: flying (model time 3.0 s, +1.2 s in 3.0 s real; player unit 1)')]
    dcs += [dcs_line(s, 'SCRIPTING (Main): EIFPHASE %s t=%.1f' % (p, s)) for s, p in PHASES]
    dcs += [dcs_line(160, 'SCRIPTING (Main): EIFAP t=160.0 phase=lowpass1 leg=3 alt=140 agl=121 spd=256.5 vy=0.2 hdg=95 bank=2 rate=0.1 turned=0 x=-286000 z=670000 air=true'),
            dcs_line(650, 'SCRIPTING (Main): EIFAP t=650.0 phase=turn360 leg=9 alt=600 agl=580 spd=200.1 vy=0.0 hdg=180 bank=61 rate=4.7 turned=200 x=-300000 z=652000 air=true'),
            dcs_line(300, 'DcsQvCull (Main): rig ext: orbit: follow EIF-1 found at model 300: camera x 0 y 0 z 0 above ground 120 m, speed 257 m/s'),
            dcs_line(950, 'DcsQvCull (Main): rig autostart: flying (model time 3.0 s, +1.2 s in 3.0 s real; player unit 1)'),
            dcs_line(950, 'SCRIPTING (Main): EIFPHASE parked t=0.0'), '=== Log closed.']
    mod = [mod_line(1, LV + 'on, move=25 m flight=1 ahead=15 s build=abc'), mod_line(2, LV + 'a mission event: the list goes, recordings again in 10 s'),
           mod_line(20, LV + 'list 1 made in 400 ms: places=5000 proven=2300 cams=8 move=1000 recordings=30 (chains 9) failed=0'),
           mod_line(30, check_line('check')), mod_line(31, check_line('control')), mod_line(34, S + 'check done phase=3 calls=40 rounds=4 made=40 left_out=1000'),
           mod_line(40, run_line(500, 1, 2500, 2400))]
    for i, s in enumerate((160, 280, 420, 520, 620, 720, 820)):
        mod += [mod_line(s, along(i + 2)), mod_line(s + 1, check_line('check')), mod_line(s + 2, check_line('control')),
                mod_line(s + 4, S + 'check done phase=3 calls=40 rounds=4 made=40 left_out=1000'), mod_line(s + 10, run_line(600, i + 2, 2400, 2100, 3))]
    mod += [mod_line(830, LV + 'no list along the way: the camera is not in any recording\'s zoom'),
            mod_line(945, LV + 'a mission event: the list goes, recordings again in 10 s'),
            mod_line(980, LV + 'list 20 made in 380 ms: places=5000 proven=2300 cams=8 move=1000 recordings=30 (chains 9) failed=0'),
            mod_line(1000, run_line(300, 20, 2500, 2380)), mod_line(1090, S + 'guard: block_fits=10 block_fits_not=0 block_writes=1 table_writes=0 lists=9 cameras=9 x')]
    tz = loc(0).astimezone().strftime('%z')
    tz = tz[:3] + ':' + tz[3:]
    marks = ['time\tqpc\tlabel'] + ['%s%s\t0\t%s' % (loc(s).isoformat(), tz, l) for s, l in
                                     ((0, 'FLY'), (900, 'view f10'), (920, 'view f2'), (935, 'restart'), (950, 'FLY (r1)'), (1080, 'end'))]
    return {'DcsQvCull.log': '\n'.join(mod) + '\n', 'dcs.log': '\n'.join(dcs) + '\n', 'marks.tsv': '\n'.join(marks) + '\n'}


class Case(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.run_dir = os.path.join(self._tmp.name, 'run')

    def write(self, files):
        d = os.path.join(self.run_dir, 'rig', 'eifflight_1221-1500')
        os.makedirs(d, exist_ok=True)
        for k, v in files.items():
            with open(os.path.join(d, k), 'w', encoding='utf-8', newline='') as fh:
                fh.write(v)
        return d

    def spec(self, files):
        self.write(files)
        out = os.path.join(self._tmp.name, 'out')
        os.makedirs(out, exist_ok=True)
        self.assertEqual(lc.main(['--spec', SPEC, '--run', self.run_dir, '--out', out]), 0)
        with open(os.path.join(out, 'readout-logcheck-emptyskip_flight_20261221.json'), encoding='utf-8') as fh:
            return json.load(fh)

    def reader(self, files):
        self.write(files)
        out = os.path.join(self._tmp.name, 'rout')
        self.assertEqual(rf.main(['--run', self.run_dir, '--out', out]), 0)
        with open(os.path.join(out, 'readout-emptyskip-flight.json'), encoding='utf-8') as fh:
            return json.load(fh)

    @staticmethod
    def states(doc):
        return {a['id']: a['state'] for a in doc['assertions']}


class SpecTest(Case):
    def test_pass(self):
        doc = self.spec(good())
        self.assertEqual(doc['verdict'], 'PASS', [a for a in doc['assertions'] if a['state'] != 'PASS'])

    def test_kill_fails(self):
        f = good()
        f['DcsQvCull.log'] += mod_line(850, S + 'KILLED: the check: another image') + '\n'
        self.assertEqual(self.spec(f)['verdict'], 'FAIL')

    def test_check_diff_fails(self):
        f = good()
        f['DcsQvCull.log'] += mod_line(851, check_line('check', diff=1)) + '\n'
        st = self.states(self.spec(f))
        self.assertEqual(st['empty_check_diff_zero'], 'FAIL')

    def test_control_rows_fail(self):
        f = good()
        f['DcsQvCull.log'] += mod_line(852, check_line('control', rows=3)) + '\n'
        self.assertEqual(self.states(self.spec(f))['empty_check_rows_other_zero'], 'FAIL')

    def test_not_flight_mode_is_no_data(self):
        f = good()
        f['DcsQvCull.log'] = f['DcsQvCull.log'].replace('flight=1 ahead', 'flight=0 ahead')
        self.assertEqual(self.spec(f)['verdict'], 'NO DATA')

    def test_route_not_flown_is_no_data(self):
        f = good()
        f['dcs.log'] = f['dcs.log'].replace('EIFPHASE lowpass2_90', 'EIFPHASE lost')
        self.assertEqual(self.spec(f)['verdict'], 'NO DATA')

    def test_no_list_after_restart_fails(self):
        f = good()
        f['DcsQvCull.log'] = f['DcsQvCull.log'].replace('list 20 made', 'list 20 not made')
        self.assertEqual(self.states(self.spec(f))['empty_list_after_restart'], 'FAIL')


    def test_before_the_terrain_is_no_refusal(self):  # round 20261222-1504
        f = good()
        first = f['DcsQvCull.log'].splitlines()[0]
        f['DcsQvCull.log'] = mod_line(0, LV + "not there yet: DCS's terrain is not loaded yet; looked for again every 5 s") + '\n' + f['DcsQvCull.log']
        self.assertEqual(self.states(self.spec(f))['empty_not_refused'], 'PASS')
        f['DcsQvCull.log'] = f['DcsQvCull.log'].replace(first, first + '\n' + mod_line(1, LV + 'not started: [Texture] StreamDedupe is off'))
        self.assertEqual(self.states(self.spec(f))['empty_not_refused'], 'FAIL')

    def test_list_after_restart_without_the_starts_event_and_with_the_ends(self):  # round 20261222-1504: on after the load, a mission event at the very end
        f = good()
        log = [x for x in f['DcsQvCull.log'].splitlines() if 'a mission event' not in x or x.startswith(mod_line(945, '').strip())]
        f['DcsQvCull.log'] = '\n'.join(log + [mod_line(1085, LV + 'a mission event: the list goes, recordings again in 20 s')]) + '\n'
        self.assertEqual(self.states(self.spec(f))['empty_list_after_restart'], 'PASS')
        f['DcsQvCull.log'] = f['DcsQvCull.log'].replace('list 20 made', 'list 20 not made')
        self.assertEqual(self.states(self.spec(f))['empty_list_after_restart'], 'FAIL')


class ReaderTest(Case):
    def test_quiet_and_back(self):
        f = good()
        f['DcsQvCull.log'] += '\n'.join([
            mod_line(640, LV + 'quiet: 160 items left out a frame are worth 0.064 ms, the watch costs 0.120 and the checks 0.030 (900 frames, 3 lists in 25 s): asked again in 30 s if the scene is another, in 120 s at the latest'),
            mod_line(700, LV + 'back after 60 s: another height (-900 m)'),
            mod_line(760, LV + 'chains are refused for what the recordings did not have: recorded again beside the list (chains refused a frame: zoom 2.00, block 0.00, producer 0.00)')]) + '\n'
        r = self.reader(f)
        self.assertEqual((r['events']['quiet'], r['events']['back'], r['events']['rerecord']), (1, 1, 1))
        self.assertEqual([x['phase'] for x in r['rests']], ['turn360', 'lowpass2'])
        self.assertEqual(r['verdict'], 'PASS', r['why'])

    def test_pass_and_phases(self):
        r = self.reader(good())
        self.assertEqual(r['verdict'], 'PASS', r['why'])
        P = r['phases']
        self.assertEqual(P['lowpass1']['lists_along'], 1)
        self.assertEqual(P['lowpass1']['left_out_per_frame'], 2100.0)
        self.assertEqual(P['lowpass1']['speed_median'], 257)
        self.assertEqual(P['lowpass1']['check_s_median'], 4.0)
        self.assertEqual(P['lowpass1']['chains'], {'ok': 500, 'cell': 20, 'block': 10})
        self.assertEqual(P['lowpass1']['refused_per_frame']['place'], 1.0)
        self.assertEqual(P['lowpass1']['ai']['agl_median'], 121)
        self.assertEqual(P['turn360']['ai']['bank_max'], 61)
        self.assertEqual(P['parked']['left_out_per_frame'], 2400.0)
        self.assertIn('r1:parked', P)
        self.assertEqual(P['r1:parked']['lists'], 1)
        self.assertEqual(r['on'], {'move': 25, 'flight': 1, 'ahead': 15})
        self.assertEqual(r['events']['mission_event'], 2)
        self.assertEqual(sum(v for v in r['no_list_why'].values()), 1)

    def test_view_marks_split(self):
        f = good()
        f['DcsQvCull.log'] += mod_line(910, run_line(100, 9, 2000, 1500)) + '\n' + mod_line(925, run_line(100, 9, 2000, 1200)) + '\n'
        r = self.reader(f)
        self.assertEqual(r['phases']['view:f10']['left_out_per_frame'], 1500.0)
        self.assertEqual(r['phases']['view:f2']['left_out_per_frame'], 1200.0)

    def test_kill_and_diff_fail(self):
        f = good()
        f['DcsQvCull.log'] += mod_line(850, S + 'KILLED: the check: another image') + '\n'
        self.assertEqual(self.reader(f)['verdict'], 'FAIL')
        f = good()
        f['DcsQvCull.log'] += mod_line(851, check_line('control', rows=2)) + '\n'
        r = self.reader(f)
        self.assertEqual((r['verdict'], r['bad_checks'][0]['bad']), ('FAIL', {'rows_other': '2'}))

    def test_check_cost(self):  # the lines of 2026-12-22, later: no verdict in them
        f = good()
        f['DcsQvCull.log'] += '\n'.join([
            mod_line(853, S + 'check cost list=9 through beside_a_list=1 frames=250 calls_made=33 render_ms=20.52 worst_frame_ms=0.943 worst_call=4 frames_over_half_ms=4 read_back_mb=752 waited_frames=6.4 most=18 not_waited_for=0 textures_made=0 pool_mb=380'),
            mod_line(854, S + 'list 10 was compared in no call: list 9 stays')]) + '\n'
        self.assertEqual(self.spec(f)['verdict'], 'PASS')
        r = self.reader(f)
        self.assertEqual((r['verdict'], r['events']['list_not_taken'], len(r['check_cost'])), ('PASS', 1, 1))
        self.assertEqual([r['check_cost'][0][k] for k in ('list', 'end', 'worst_frame_ms', 'most')], [9, 'through', 0.943, 18.0])
        with open(os.path.join(self._tmp.name, 'rout', 'readout-emptyskip-flight.md'), encoding='utf-8') as fh:
            self.assertIn('| 9 | through | yes | 250 | 20.5 | 0.94 | 4 | 6.4 (18) | 752 |', fh.read())

    def test_not_judged_is_no_difference(self):  # the check's lines of 2026-12-22: DCS's own calls differed too, the call is asked again
        f = good()
        at = 'call=10 pass=gbuffer nth=0 shading=0'
        cmp1 = 'diff=1 order=0 blind=0 rows_other=0 moved=0 end=- first=srv.PS.t0'
        f['DcsQvCull.log'] += '\n'.join([
            mod_line(853, S + 'not judged phase=1 round=2 %s try=1 of 16: DCS\'s own two calls differ; left out against dcs: %s' % (at, cmp1)),
            mod_line(853, S + 'not judged call=10 dcs against dcs: %s; left out again against dcs: %s' % (cmp1, cmp1)),
            mod_line(853, S + 'differs call=10 item=6 material=1 object=2 at=srv.PS.t0 in order: left_out 1a(texture 1b 64x64 mips=7 format=71 view from mip 0); dcs 2a(texture 2b 256x256 mips=9 format=71 view from mip 0)'),
            mod_line(860, S + '%s is not used with this list, all its items are DCS\'s: it could not be judged, DCS did not stand still for it (tries 16)' % at),
            mod_line(861, S + 'cut by DCS: pass=gbuffer shading=0: the item behind the one left out was passed over')]) + '\n'
        self.assertEqual(self.spec(f)['verdict'], 'PASS')
        r = self.reader(f)
        self.assertEqual(r['verdict'], 'PASS', r['why'])
        self.assertEqual([r['events'][k] for k in ('not_judged', 'call_not_used', 'cut_by_dcs')], [1, 1, 1])
        self.assertIn('256x256 mips=9', r['differs'][0]['line'])

    def test_no_data(self):
        f = good()
        f['DcsQvCull.log'] = f['DcsQvCull.log'].replace('flight=1 ahead', 'flight=0 ahead')
        self.assertEqual(self.reader(f)['verdict'], 'NO DATA')
        f = good()
        f['dcs.log'] = f['dcs.log'].replace('EIFPHASE turn360', 'EIFPHASE lost')
        self.assertEqual(self.reader(f)['verdict'], 'NO DATA')


if __name__ == '__main__':
    unittest.main()
