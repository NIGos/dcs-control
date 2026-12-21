"""Synthetic tests of readout_logcheck.py (no flight needed): temporary arm folders with logs in the real line formats
(DcsQvCull.log "HH:MM:SS.mmm text", OFXR's "seq= ms= tid= phase= op= result= ..." records), and the shipped specs.
  py -3 -I tools/live/readers/test_readout_logcheck.py"""
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_logcheck as lc  # noqa: E402

SPECS = os.path.join(HERE, 'specs')


def write(path, text, encoding='utf-8'):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding=encoding, newline='') as fh:
        fh.write(text)


class Case(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = self._tmp.name

    def spec(self, assertions, pre=(), logs=None, name='t', arms=None):
        doc = {'name': name, 'logs': logs or {'mod': {'paths': ['DcsQvCull.log', 'live-logs/DcsQvCull.log']},
                                               'ofxr': {'paths': ['ofxr-*.log'], 'pick': 'largest',
                                                        'time': {'regex': r'\bms=([0-9.]+)', 'unit': 'ms'}}},
               'preconditions': list(pre), 'assertions': list(assertions)}
        if arms:
            doc['arms'] = arms
        path = os.path.join(self.root, 'spec-%s.json' % name)
        write(path, json.dumps(doc, indent=1))
        return path

    def arm(self, name, files, base=None):
        d = os.path.join(base or os.path.join(self.root, 'run', 'rig'), name)
        for rel, text in files.items():
            write(os.path.join(d, rel), text)
        return d

    def read(self, spec_path, run, *extra):
        out = os.path.join(self.root, 'out')
        os.makedirs(out, exist_ok=True)
        rc = lc.main(['--spec', spec_path, '--run', run, '--out', out] + list(extra))
        self.assertEqual(rc, 0)
        with open(spec_path, encoding='utf-8') as fh:
            name = json.load(fh)['name']
        with open(os.path.join(out, 'readout-logcheck-%s.json' % name), encoding='utf-8') as fh:
            doc = json.load(fh)
        self.assertTrue(os.path.exists(os.path.join(out, 'readout-logcheck-%s.md' % name)))
        return doc

    def states(self, doc):
        return {a['id']: a['state'] for a in doc['assertions']}


MOD = '\n'.join([
    '19:20:21.346 DcsQvCull loader started',
    '19:20:39.886 billboard pack status: starting (reading DCS\'s shader cache)',
    '19:20:43.548 bb pack: K=16 built: 79 of 79 candidates have a patched vertex shader (0 failed), argument CS ready',
    '19:20:43.548 billboard pack status: on',
    '19:20:50.000 vb spread: 10.0 s | pack K=16 packed=0 (0.0/f, 0.0 % of seen) stock: vs=0 |',
    '19:21:00.000 vb spread: 10.0 s | pack K=16 packed=3660 (3.0/f, 9.0 % of seen) stock: vs=0 |',
    ''])


class KindsTest(Case):
    def test_present_absent_value_pass(self):
        sp = self.spec([
            {'id': 'on', 'log': 'mod', 'kind': 'present', 'regex': r'billboard pack status: on\b'},
            {'id': 'no_off', 'log': 'mod', 'kind': 'absent', 'regex': 'OFF for this session'},
            {'id': 'packed', 'log': 'mod', 'kind': 'value', 'regex': r'\| pack K=16 packed=(?P<v>\d+) ',
             'value': {'agg': 'max', 'ge': 1}},
            {'id': 'built', 'log': 'mod', 'kind': 'value',
             'regex': r'K=16 built: (?P<v>\d+) of (?P=v) candidates', 'value': {'ge': 1}}])
        self.arm('a_1211-1900_on', {'DcsQvCull.log': MOD})
        doc = self.read(sp, os.path.join(self.root, 'run'))
        self.assertEqual(doc['verdict'], 'PASS', doc)
        self.assertEqual(doc['spec_sha16'], lc.sha16(sp))

    def test_absent_fails_and_value_all_fails(self):
        sp = self.spec([
            {'id': 'no_starting', 'log': 'mod', 'kind': 'absent', 'regex': 'status: starting'},
            {'id': 'every_window', 'log': 'mod', 'kind': 'value', 'regex': r'packed=(\d+) ',
             'value': {'agg': 'all', 'ge': 1}},
            {'id': 'some_window', 'log': 'mod', 'kind': 'value', 'regex': r'packed=(\d+) ',
             'value': {'agg': 'any', 'ge': 1}}])
        self.arm('a', {'DcsQvCull.log': MOD})
        doc = self.read(sp, os.path.join(self.root, 'run'))
        st = self.states(doc)
        self.assertEqual((st['no_starting'], st['every_window'], st['some_window']), ('FAIL', 'FAIL', 'PASS'))
        self.assertEqual(doc['verdict'], 'FAIL')
        self.assertEqual(sorted(doc['failing']), ['every_window', 'no_starting'])

    def test_backreference_rejects_partial_build(self):
        sp = self.spec([{'id': 'built', 'log': 'mod', 'kind': 'value',
                         'regex': r'K=16 built: (?P<v>\d+) of (?P=v) candidates', 'value': {'ge': 1}}])
        self.arm('a', {'DcsQvCull.log': MOD.replace('79 of 79', '78 of 79')})
        self.assertEqual(self.read(sp, os.path.join(self.root, 'run'))['verdict'], 'FAIL')

    def test_min_max_counts(self):
        sp = self.spec([{'id': 'two', 'log': 'mod', 'kind': 'present', 'regex': 'vb spread', 'min': 2, 'max': 2},
                        {'id': 'three', 'log': 'mod', 'kind': 'present', 'regex': 'vb spread', 'min': 3}])
        self.arm('a', {'DcsQvCull.log': MOD})
        st = self.states(self.read(sp, os.path.join(self.root, 'run')))
        self.assertEqual((st['two'], st['three']), ('PASS', 'FAIL'))

    def test_missing_log_is_no_data_and_fail_wins(self):
        sp = self.spec([{'id': 'ofxr', 'log': 'ofxr', 'kind': 'present', 'regex': 'op=x'},
                        {'id': 'mod', 'log': 'mod', 'kind': 'present', 'regex': 'billboard'}])
        self.arm('a', {'DcsQvCull.log': MOD})
        doc = self.read(sp, os.path.join(self.root, 'run'))
        self.assertEqual(self.states(doc)['ofxr'], 'NO DATA')
        self.assertEqual(doc['verdict'], 'NO DATA')
        sp2 = self.spec([{'id': 'ofxr', 'log': 'ofxr', 'kind': 'present', 'regex': 'op=x'},
                         {'id': 'mod', 'log': 'mod', 'kind': 'absent', 'regex': 'billboard'}], name='t2')
        self.assertEqual(self.read(sp2, os.path.join(self.root, 'run'))['verdict'], 'FAIL')

    def test_value_without_line(self):
        sp = self.spec([{'id': 'v', 'log': 'mod', 'kind': 'value', 'regex': r'nothing=(\d+)', 'value': {'ge': 1}},
                        {'id': 'w', 'log': 'mod', 'kind': 'value', 'regex': r'nothing=(\d+)', 'value': {'ge': 1},
                         'if_none': 'NO DATA'}])
        self.arm('a', {'DcsQvCull.log': MOD})
        st = self.states(self.read(sp, os.path.join(self.root, 'run')))
        self.assertEqual((st['v'], st['w']), ('FAIL', 'NO DATA'))

    def test_report_rows_never_count(self):
        sp = self.spec([{'id': 'ok', 'log': 'mod', 'kind': 'present', 'regex': 'billboard'},
                        {'id': 'rep', 'log': 'mod', 'kind': 'absent', 'regex': 'billboard', 'report': True}])
        self.arm('a', {'DcsQvCull.log': MOD})
        doc = self.read(sp, os.path.join(self.root, 'run'))
        self.assertEqual(doc['verdict'], 'PASS')
        self.assertEqual(self.states(doc)['rep'], 'FAIL')

    def test_utf16_log_and_case_flag(self):
        sp = self.spec([{'id': 'fault', 'log': 'mod', 'kind': 'absent', 'regex': 'exception', 'flags': 'i'}])
        self.arm('a', {'DcsQvCull.log': ''})
        write(os.path.join(self.root, 'run', 'rig', 'a', 'DcsQvCull.log'), '\ufeff12:00:00.000 EXCEPTION here\n',
              encoding='utf-16-le')
        self.assertEqual(self.read(sp, os.path.join(self.root, 'run'))['verdict'], 'FAIL')


OFXR = '\n'.join([
    'seq=1 ms=0.587 tid=1 phase=I op=logger result=401 dur_us=0 a=256 b=0 c=1',
    'seq=18 ms=9352.836 tid=9 phase=I op=adaptive_switch result=5 dur_us=0 a=0 b=2 c=0',
    'seq=19 ms=9352.836 tid=9 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=1',
    'seq=20 ms=10000.000 tid=9 phase=I op=latency_status result=12 dur_us=0 a=0 b=0 c=0',
    'seq=30 ms=20000.000 tid=9 phase=I op=adaptive_switch result=5 dur_us=0 a=2 b=0 c=0',
    'seq=31 ms=20000.000 tid=9 phase=I op=adaptive_switch result=13 dur_us=0 a=2 b=0 c=0',
    'seq=32 ms=21000.000 tid=9 phase=I op=latency_status result=2 dur_us=0 a=0 b=0 c=0',
    'seq=40 ms=30000.000 tid=9 phase=I op=adaptive_switch result=5 dur_us=0 a=0 b=2 c=0',
    'seq=41 ms=30000.250 tid=9 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=1',
    'seq=42 ms=31000.000 tid=9 phase=I op=latency_status result=12 dur_us=0 a=0 b=0 c=0',
    'seq=43 ms=33000.000 tid=9 phase=I op=adaptive_switch result=2 dur_us=0 a=2 b=3 c=0',
    'seq=44 ms=40000.000 tid=9 phase=I op=adaptive_switch result=1 dur_us=0 a=3 b=2 c=0',
    ''])


class RangeTest(Case):
    ON = 'op=adaptive_switch result=5 dur_us=0 a=0 b=[23] '
    OFF = 'op=adaptive_switch result=5 dur_us=0 a=[23] b=0 '

    def test_after_chain_before_and_within(self):
        sp = self.spec([
            {'id': 'status2_between', 'log': 'ofxr', 'kind': 'present', 'regex': 'op=latency_status result=2 ',
             'after': [self.ON, self.OFF], 'before': self.ON},
            {'id': 'status12_between', 'log': 'ofxr', 'kind': 'absent', 'regex': 'op=latency_status result=12 ',
             'after': [self.ON, self.OFF], 'before': self.ON},
            {'id': 'on_again', 'log': 'ofxr', 'kind': 'present', 'regex': self.ON, 'after': [self.ON, self.OFF]},
            {'id': 'flap5', 'log': 'ofxr', 'kind': 'present', 'min': 0, 'max': 1, 'within_s': 5,
             'regex': 'op=adaptive_switch result=(?:[1-4]|6|7) dur_us=0 a=[23] b=[23] ',
             'after': [self.ON, self.OFF, self.ON]},
            {'id': 'flap15', 'log': 'ofxr', 'kind': 'present', 'min': 0, 'max': 1, 'within_s': 15,
             'regex': 'op=adaptive_switch result=(?:[1-4]|6|7) dur_us=0 a=[23] b=[23] ',
             'after': [self.ON, self.OFF, self.ON]},
            {'id': 'line_anchor', 'log': 'ofxr', 'kind': 'absent', 'regex': 'op=logger', 'after': 1}])
        self.arm('a', {'ofxr-bridge-flight-20261211-191950-pid1.log': OFXR})
        st = self.states(self.read(sp, os.path.join(self.root, 'run')))
        self.assertEqual(st, {'status2_between': 'PASS', 'status12_between': 'PASS', 'on_again': 'PASS', 'flap5': 'PASS',
                              'flap15': 'FAIL', 'line_anchor': 'PASS'})

    def test_missing_anchor_is_no_data(self):
        sp = self.spec([{'id': 'x', 'log': 'ofxr', 'kind': 'present', 'regex': 'result=2', 'after': ['op=never']}])
        self.arm('a', {'ofxr-1.log': OFXR})
        doc = self.read(sp, os.path.join(self.root, 'run'))
        self.assertEqual(doc['verdict'], 'NO DATA')

    def test_largest_file_is_read(self):
        sp = self.spec([{'id': 'x', 'log': 'ofxr', 'kind': 'present', 'regex': 'result=13'}])
        self.arm('a', {'ofxr-1.log': OFXR, 'ofxr-2.log': 'seq=1 ms=0 op=logger\n'})
        doc = self.read(sp, os.path.join(self.root, 'run'))
        self.assertEqual(doc['logs']['ofxr']['files'], ['ofxr-1.log'])
        self.assertEqual(doc['verdict'], 'PASS')


class ArmTest(Case):
    def test_newest_evaluable_start_and_pin(self):
        pre = [{'id': 'flying', 'log': 'mod', 'kind': 'present', 'regex': 'flying'}]
        sp = self.spec([{'id': 'on', 'log': 'mod', 'kind': 'present', 'regex': 'status: on'}], pre=pre)
        self.arm('x_1211-1900_on', {'DcsQvCull.log': 'flying\nstatus: on\n'})
        self.arm('x_1211-2000_on', {'DcsQvCull.log': 'flying\nstatus: off\n'})
        self.arm('x_1211-2100_on', {'DcsQvCull.log': 'menu only\n'})
        doc = self.read(sp, os.path.join(self.root, 'run'))
        self.assertEqual(doc['arm'], 'x_1211-2000_on')
        self.assertEqual(doc['verdict'], 'FAIL')
        self.assertTrue(any('passed over x_1211-2100_on' in n for n in doc['notes']), doc['notes'])
        doc = self.read(sp, os.path.join(self.root, 'run'), '--arm', 'x_1211-1900_on')
        self.assertEqual((doc['arm'], doc['verdict']), ('x_1211-1900_on', 'PASS'))
        doc = self.read(sp, os.path.join(self.root, 'run'), '--arm', 'x_1211-2100_on')
        self.assertEqual(doc['verdict'], 'NO DATA')

    def test_no_evaluable_start_reads_the_newest_as_no_data(self):
        pre = [{'id': 'flying', 'log': 'mod', 'kind': 'present', 'regex': 'flying'}]
        sp = self.spec([{'id': 'on', 'log': 'mod', 'kind': 'absent', 'regex': 'nothing'}], pre=pre)
        self.arm('x_1211-1900_on', {'DcsQvCull.log': 'menu\n'})
        doc = self.read(sp, os.path.join(self.root, 'run'))
        self.assertEqual((doc['arm'], doc['verdict']), ('x_1211-1900_on', 'NO DATA'))

    def test_run_folder_is_the_arm_and_pattern(self):
        sp = self.spec([{'id': 'on', 'log': 'mod', 'kind': 'present', 'regex': 'status: on'}],
                       arms={'pattern': '^keep_'})
        d = self.arm('flat', {'live-logs/DcsQvCull.log': 'status: on\n'}, base=self.root)
        self.assertEqual(self.read(sp, d)['verdict'], 'PASS')
        self.arm('keep_1211-1900', {'DcsQvCull.log': 'status: on\n'})
        self.arm('skip_1211-2300', {'DcsQvCull.log': 'status: off\n'})
        self.assertEqual(self.read(sp, os.path.join(self.root, 'run'))['arm'], 'keep_1211-1900')

    def test_no_arm_at_all(self):
        sp = self.spec([{'id': 'on', 'log': 'mod', 'kind': 'present', 'regex': 'x'}])
        os.makedirs(os.path.join(self.root, 'empty'))
        doc = self.read(sp, os.path.join(self.root, 'empty'))
        self.assertEqual((doc['arm'], doc['verdict']), (None, 'NO DATA'))


class SpecTest(Case):
    def bad(self, doc):
        path = os.path.join(self.root, 'bad.json')
        write(path, json.dumps(doc))
        with self.assertRaises(lc.SpecError):
            lc.load_spec(path)

    def test_refusals(self):
        logs = {'m': {'paths': ['a.log']}}
        ok = {'id': 'a', 'log': 'm', 'kind': 'present', 'regex': 'x'}
        self.bad({'name': 'n', 'logs': logs, 'assertions': [dict(ok, mni=1)]})          # typo of min
        self.bad({'name': 'n', 'logs': logs, 'assertions': [dict(ok, log='other')]})
        self.bad({'name': 'n', 'logs': logs, 'assertions': [dict(ok, kind='maybe')]})
        self.bad({'name': 'n', 'logs': logs, 'assertions': [dict(ok, regex='(')]})
        self.bad({'name': 'n', 'logs': logs, 'assertions': [dict(ok, kind='value', value={'agg': 'max'})]})
        self.bad({'name': 'n', 'logs': logs, 'assertions': [dict(ok, within_s=5, after='x')]})   # no time
        self.bad({'name': 'n', 'logs': logs, 'assertions': [ok, ok]})                   # id twice
        self.bad({'name': 'n/x', 'logs': logs, 'assertions': [ok]})
        self.bad({'name': 'n', 'logs': logs, 'assertions': [], 'extra': 1})

    def test_sha16_ignores_line_endings(self):
        a, b = os.path.join(self.root, 'a.json'), os.path.join(self.root, 'b.json')
        write(a, '{\n "x": 1\n}\n')
        write(b, '{\r\n "x": 1\r\n}\r\n')
        self.assertEqual(lc.sha16(a), lc.sha16(b))
        self.assertEqual(len(lc.sha16(a)), 16)

    def test_bad_spec_exit_code(self):
        path = os.path.join(self.root, 'bad.json')
        write(path, '{"name": "n"}')
        self.assertEqual(lc.main(['--spec', path, '--run', self.root]), 2)
        self.assertEqual(lc.main(['--sha', path]), 2)


# The shipped specs, on logs written with the code's format strings (bb_pack.h Scan / BuildK / WorkerStatus,
# vb_spread.h PackTail, part_status.h; OFXR apply_live_frame_multiplier's records).
Q41_GOOD = '\n'.join([
    '19:20:39.886 billboard pack status: starting (reading DCS\'s shader cache)',
    '19:20:41.000 bb pack: [D3D] BillboardPackShippedOnly=1: Saved Games metashaders2 not read (a stock install\'s view)',
    '19:20:41.000 bb pack: maps\' shipped caches: 14 map folders in E:\\DCS World\\Mods\\terrains (Caucasus, Syria)',
    '19:20:41.000 bb pack: maps\' shipped caches: 812 cache files, 30 speedtree G-buffer files, 81 new vertex shader '
    'candidates',
    '19:20:43.548 bb pack: shader cache scan (1906 ms): 812 cache files (0 unreadable), 30 speedtree G-buffer files, 652 '
    'shader blobs, 326 vertex shaders (238 duplicates), 81 patchable, 9 refused; 81 candidates with a stream-output probe',
    '19:20:43.548 bb pack: K=16 built: 81 of 81 candidates have a patched vertex shader (0 failed), argument CS ready',
    '19:20:43.548 billboard pack status: on',
    '19:21:00.000 vb spread: 10.0 s | pack K=16 packed=3660 (3.0/f, 9.0 % of seen) stock: vs=0 mesh=0 |',
    ''])
DCS_FLY = '2026-12-11 18:20:51.875 INFO    DcsQvCull (Main): rig autostart: flying (model time 3.0 s)\n'


class ShippedSpecsTest(Case):
    def test_specs_load(self):
        for name in sorted(os.listdir(SPECS)):
            if name.endswith('.json') and not name.startswith('ccull_observer'):  # its own reader: test_readout_ccull.py
                spec = lc.load_spec(os.path.join(SPECS, name))
                self.assertEqual(spec['name'] + '.json', name.replace('-', '_'))

    def q41(self, mod, dcs=DCS_FLY):
        self.arm('bbp_1212-1000_on', {'DcsQvCull.log': mod, 'dcs.log': dcs})
        return self.read(os.path.join(SPECS, 'q41_bbpack_shipped.json'), os.path.join(self.root, 'run'))

    def test_q41_pass(self):
        doc = self.q41(Q41_GOOD)
        self.assertEqual(doc['verdict'], 'PASS', doc['assertions'])

    def test_q41_saved_games_read_fails(self):
        mod = Q41_GOOD.replace('bb pack: [D3D] BillboardPackShippedOnly=1', 'bb pack: cache folder') + \
            '19:20:41.000 bb pack: Saved Games metashaders2: 477 cache files, 28 speedtree G-buffer files, 79 new\n'
        st = self.states(self.q41(mod))
        self.assertEqual((st['shipped_only'], st['saved_games_not_scanned']), ('FAIL', 'FAIL'))

    def test_q41_no_trees_and_latch_fail(self):
        mod = Q41_GOOD.replace('30 speedtree G-buffer files, 81 new', '0 speedtree G-buffer files, 0 new') \
            .replace('packed=3660', 'packed=0') + \
            '19:22:00.000 bb pack: OFF for this session (an argument check differed): DCS\'s own tree draws\n'
        doc = self.q41(mod)
        st = self.states(doc)
        for k in ('shipped_speedtree_files', 'shipped_candidates', 'packed_draws', 'no_pack_latch', 'no_refusal'):
            self.assertEqual(st[k], 'FAIL', k)
        self.assertEqual(doc['verdict'], 'FAIL')

    def test_q41_not_flown_is_no_data(self):
        self.assertEqual(self.q41(Q41_GOOD, dcs='menu\n')['verdict'], 'NO DATA')

    def q40(self, ofxr):
        self.arm('fgl_1212-1000', {'ofxr-bridge-flight-20261212-100000-pid1.log': ofxr})
        return self.read(os.path.join(SPECS, 'q40_fg_live_switch.json'), os.path.join(self.root, 'run'))

    def test_q40_pass(self):
        doc = self.q40(OFXR)
        self.assertEqual(doc['verdict'], 'PASS', doc['assertions'])

    def test_q40_flap_and_stall_fail(self):
        flap = OFXR.replace('seq=44 ms=40000.000', 'seq=44 ms=31500.000') + \
            'seq=50 ms=45000.000 tid=9 phase=I op=presenter_transition result=950 dur_us=0 a=5 b=1000 c=1\n'
        st = self.states(self.q40(flap))
        self.assertEqual((st['no_flap_after_auto_write'], st['no_stall']), ('FAIL', 'FAIL'))

    def test_q40_no_write_fails_its_rows(self):
        doc = self.q40('\n'.join(OFXR.splitlines()[:4]) + '\n')
        st = self.states(doc)
        self.assertEqual(st['adaptive_off'], 'FAIL')
        self.assertEqual(st['cadence_off'], 'NO DATA')
        self.assertEqual(doc['verdict'], 'FAIL')

    def test_q40_not_auto_is_no_data(self):
        self.assertEqual(self.q40('seq=1 ms=0.5 tid=1 phase=I op=logger result=401\n')['verdict'], 'NO DATA')


if __name__ == '__main__':
    unittest.main()
