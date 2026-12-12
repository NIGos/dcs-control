"""Tests of readout_srvtrim.py's own rules on synthetic log lines (no run folder, no readout_refly engine needed).

  py -3 -I test_readout_srvtrim.py
"""
import datetime as dt
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_srvtrim as rs  # noqa: E402

T0 = dt.datetime(2026, 12, 11, 12, 0, 0)


def at(sec):
    return T0 + dt.timedelta(seconds=sec)


def stamp(sec, text):
    return f'{at(sec):%H:%M:%S}.000 {text}'


COUNT = ('  srv tail trim (verify): {f} frames; 23025 calls/frame (0 outside the analysed shape, stock), 9100 bind '
         'calls/frame; stock binds 72953 slots/frame, trim 41647 (42.9% fewer); {tr} trimmed calls/frame, {v} verified '
         '({u} unverified: setter not a known thunk)')
MIS = ("  srv tail trim (verify): mismatches {m} calls ({s} slots); slots where stock's own result differs from the cache "
       "0.0/frame (d3d11 refused or unbound a view; stock and trim alike)")


def verify_lines(frames=6000, trimmed=5200, verified=5200, unverified=0, mism=0, ok=True):
    ls = [stamp(0, 'srv tail trim: setShaderResources and its 2 call sites checked'),
          stamp(121, COUNT.format(f=frames, tr=trimmed, v=verified, u=unverified)),
          stamp(121, MIS.format(m=mism, s=mism))]
    if mism:
        ls.append(stamp(121, '    mismatch: stage 4 (PS) count 8, first 2, trimmed end 3, stock end 8: slot 5 trim 0000000000000000, '
                             'stock 000001D9ED981BA8, cache 000001D9ED981BA8'))
        ls.append(stamp(121, '  verify: mismatches found -> srv tail trim NOT SAFE, latched off for this session'))
    elif ok:
        ls.append(stamp(121, '  verify: 0 mismatches'))
    return ls


class VerifyRule(unittest.TestCase):
    def test_pass(self):
        st, notes = rs.verify_rule(verify_lines())
        self.assertEqual(st, 'PASS')
        self.assertTrue(any('42.9 % fewer' in n for n in notes))

    def test_mismatch_kills(self):
        st, notes = rs.verify_rule(verify_lines(mism=1))
        self.assertTrue(st.startswith('KILL'))
        self.assertTrue(any(n.startswith('mismatch sample:') for n in notes))

    def test_latch_anywhere_kills(self):
        whole = verify_lines() + [stamp(900, 'srv tail trim: off for this session (verify mismatch)')]
        st, _ = rs.verify_rule(verify_lines(), whole)
        self.assertTrue(st.startswith('KILL'))

    def test_unverified_not_resolved(self):
        st, _ = rs.verify_rule(verify_lines(verified=5100, unverified=12))
        self.assertTrue(st.startswith('NOT RESOLVED'))

    def test_no_trimmed_not_resolved(self):
        st, _ = rs.verify_rule(verify_lines(trimmed=0, verified=0))
        self.assertTrue(st.startswith('NOT RESOLVED'))

    def test_few_frames_not_resolved(self):
        st, _ = rs.verify_rule(verify_lines(frames=1200))
        self.assertTrue(st.startswith('NOT RESOLVED'))

    def test_missing_ok_line_not_resolved(self):
        st, _ = rs.verify_rule(verify_lines(ok=False))
        self.assertTrue(st.startswith('NOT RESOLVED'))

    def test_no_lines_not_resolved(self):
        st, _ = rs.verify_rule([stamp(0, 'something else')])
        self.assertTrue(st.startswith('NOT RESOLVED'))

    def test_refusal_not_resolved(self):
        ls = [stamp(0, 'srv tail trim: setShaderResources has another number of calls in ApplyShaderBlock; off'),
              stamp(1, '  srv tail trim not available (install state -1, see the log above)')]
        st, notes = rs.verify_rule(ls)
        self.assertTrue(st.startswith('NOT RESOLVED'))
        self.assertTrue(any('did not install' in n for n in notes))

    def test_shipped_payload_invalid(self):
        st, _ = rs.verify_rule([stamp(0, 'srv tail trim: not in this build ([Model] SrvTailTrim ignored)')])
        self.assertTrue(st.startswith('INVALID'))


def reload(sec, a, b):
    return (at(sec), stamp(sec, f'config: ini reloaded at x, keys changed: Model.SrvTailTrim {a}->{b} (1 keys, 1 engine)'))


def line(sec, text):
    return (at(sec), stamp(sec, text))


class Engagement(unittest.TestCase):
    def tl(self):
        return [line(0, 'srv tail trim: setShaderResources and its 2 call sites checked'),
                reload(100, 0, 1), line(100.05, 'srv tail trim: on'),
                reload(140, 1, 0), line(140.05, 'srv tail trim: off'),
                reload(180, 0, 1), line(180.05, 'srv tail trim: on')]

    def test_on_block_engaged(self):
        ok, ev = rs.eng(self.tl(), at(108), at(139))
        self.assertTrue(ok, ev)

    def test_off_block_not_engaged(self):
        ok, ev = rs.eng(self.tl(), at(148), at(179))
        self.assertFalse(ok, ev)

    def test_switch_inside_window_counts_as_engaged(self):
        ok, _ = rs.eng(self.tl(), at(170), at(190))
        self.assertTrue(ok)

    def test_off_without_its_line_stays_on(self):
        tl = [reload(100, 0, 1), line(100.05, 'srv tail trim: on'), reload(140, 1, 0)]
        ok, _ = rs.eng(tl, at(148), at(179))
        self.assertTrue(ok)  # an OFF block with the trim still on is a fault (read as engaged)

    def test_failure_not_engaged(self):
        tl = [reload(100, 0, 1), line(100.05, 'srv tail trim: could not patch the call sites; off for now')]
        ok, _ = rs.eng(tl, at(108), at(139))
        self.assertFalse(ok)

    def test_verify_phase_is_silent(self):
        tl = [line(0, 'srv tail trim: setShaderResources and its 2 call sites checked'),
              line(121, '  srv tail trim (verify): mismatches 0 calls (0 slots); ...'), line(121, '  verify: 0 mismatches')]
        ok, _ = rs.eng(tl, at(130), at(170))
        self.assertFalse(ok)


class Combine(unittest.TestCase):
    def test_go_needs_verify_pass(self):
        self.assertEqual(rs.combine('PASS', 'GO', 12, 8), 'GO')
        self.assertTrue(rs.combine('NOT RESOLVED (instrument)', 'GO', 12, 8).startswith('NOT RESOLVED'))
        self.assertTrue(rs.combine('KILL (NOT EXACT)', 'GO', 12, 8).startswith('KILL'))
        self.assertTrue(rs.combine('INVALID (not the -SrvTrim payload)', 'GO', 12, 8).startswith('INVALID'))

    def test_no_gain_is_no_go(self):
        self.assertEqual(rs.combine('PASS', 'PASS', 12, 8), 'NO-GO (no gain shown)')
        self.assertEqual(rs.combine('PASS', 'NOT RESOLVED', 12, 8), 'NO-GO (no gain shown)')

    def test_too_few_pairs_stays(self):
        self.assertEqual(rs.combine('PASS', 'NOT RESOLVED (too few pairs)', 5, 8), 'NOT RESOLVED (too few pairs)')
        self.assertEqual(rs.combine('PASS', 'NOT RESOLVED', 5, 8), 'NOT RESOLVED')

    def test_engine_kill_and_invalid_stand(self):
        self.assertEqual(rs.combine('PASS', 'KILL', 12, 8), 'KILL')
        self.assertTrue(rs.combine('PASS', 'INVALID (not CPU-bound)', 12, 8).startswith('INVALID'))


class Binding(unittest.TestCase):
    def test_bind_registers_the_arm(self):
        class Fake:
            LEVERS, ARMS_OF, START_KEYS = {}, {}, {}
            HEAVY_ARMS, ITEMS = ('a1v',), ('a1live',)
            _PIN_SPREAD = {'D3D.BillboardPinAtCreation': {}}

            @staticmethod
            def engaged(arm_name, tl, ck, s, e):
                return None, 'other'
        rs.bind(Fake)
        self.assertEqual(Fake.LEVERS['stv']['section'], 'Model')
        self.assertEqual(Fake.LEVERS['stv']['key'], 'SrvTailTrim')
        self.assertIn('srvtrim', Fake.ITEMS)
        self.assertIn('stv', Fake.HEAVY_ARMS)
        self.assertEqual(Fake.engaged('a1v', [], [], at(0), at(1)), (None, 'other'))
        self.assertFalse(Fake.engaged('stv', [], [], at(0), at(1))[0])


if __name__ == '__main__':
    unittest.main()
