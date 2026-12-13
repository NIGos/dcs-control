"""Offline tests of readout_reopen.py's own rules (the ABBA engine is readout_refly.py's, tested in test_readout_refly.py).
Run only in a lane gap (no quiet.lock, DCS closed):  py -3 -I -m unittest test_readout_reopen -v   (from this folder)."""
import datetime as dt
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_reopen as ro  # noqa: E402

T0 = dt.datetime(2026, 12, 10, 12, 0, 0)


def at(s):
    return T0 + dt.timedelta(seconds=s)


HOOK = 'split filter: DCS context 000002304BF63298, table 000002304BF632A0 hooked; filtered ops 0x4ff'


def reload(a, b):
    return f'ini reloaded (live): D3D.SplitFilter {a}->{b}'


class SfiltState(unittest.TestCase):
    def tl(self):
        return [(at(0), 'split filter: 14 call sites and 6 FX call-table entries checked'), (at(1), HOOK),
                (at(100), reload(1, 0)),            # A/A and block 1 off
                (at(240), reload(0, 1)), (at(240.5), HOOK),   # block 2 on (block 3 on: no switch)
                (at(320), reload(1, 0))]            # block 4 off

    def test_on_block_after_switch(self):
        self.assertTrue(ro.eng_sfilt(self.tl(), at(248), at(280))[0])

    def test_on_block_without_switch_stays_on(self):
        self.assertTrue(ro.eng_sfilt(self.tl(), at(288), at(320))[0])

    def test_off_block(self):
        self.assertFalse(ro.eng_sfilt(self.tl(), at(328), at(360))[0])
        self.assertFalse(ro.eng_sfilt(self.tl(), at(108), at(140))[0])

    def test_hook_missing_after_switch_on_is_not_engaged(self):
        tl = [x for x in self.tl() if x[0] != at(240.5)]
        self.assertFalse(ro.eng_sfilt(tl, at(248), at(280))[0])

    def test_failure_is_not_engaged(self):
        tl = self.tl() + [(at(250), 'split filter: off for this session (verify mismatch or fault)')]
        tl.sort()
        self.assertFalse(ro.eng_sfilt(tl, at(260), at(300))[0])

    def test_off_block_with_rehook_is_engaged_fault(self):
        tl = sorted(self.tl() + [(at(340), HOOK)])
        # a hook line after a switch to 0 is ignored (want == '0'): the state stays off
        self.assertFalse(ro.eng_sfilt(tl, at(328), at(360))[0])

    def test_reload_regex_ignores_other_keys(self):
        self.assertIsNone(ro.RELOAD_RX.search('ini reloaded: D3D.SplitFilterOps 1279->1023'))
        self.assertIsNotNone(ro.RELOAD_RX.search('ini reloaded: D3D.SplitFilter 1->0, Log.PerfIntervalSec 2->2'))


class Tails(unittest.TestCase):
    SRV = ('  srv span: slots bound {b}/frame (3.10 per call); changed span [firstDiff, lastDiff] 900/frame, changed slots 700/frame; '
           'identical tail {t}/frame, identical head 400/frame; calls with no changed slot 200/frame (600 slots)')

    def test_srv_open_closed_small(self):
        self.assertTrue(ro.srv_rule([self.SRV.format(b=4000, t=1400)])[0].startswith('R3 OPEN'))
        self.assertTrue(ro.srv_rule([self.SRV.format(b=4000, t=200)])[0].startswith('R3 CLOSED'))
        self.assertTrue(ro.srv_rule([self.SRV.format(b=4000, t=800)])[0].startswith('R3 SMALL'))

    def test_srv_instrument(self):
        st, d = ro.srv_rule(['  srv span counter: no memory within reach of dx11backend.dll'])
        self.assertTrue(st.startswith('R3 NOT RESOLVED'))
        self.assertIn('no memory', d)
        self.assertTrue(ro.srv_rule([])[0].startswith('R3 NOT RESOLVED'))

    JOIN = ('  join tail: render chunk ends after the last worker chunk in 41.0% of joins; tail per join mean 0.050 ms, p50 0.040, '
            'p95 0.120, max 0.400 ms; per frame {p} ms (R15 F3 gate mean >= 0.2 ms: below)')

    def test_join(self):
        self.assertTrue(ro.join_rule([self.JOIN.format(p='0.250')])[0].startswith('F3 OPEN'))
        self.assertTrue(ro.join_rule([self.JOIN.format(p='0.050')])[0].startswith('F3 CLOSED'))
        self.assertTrue(ro.join_rule([self.JOIN.format(p='0.150')])[0].startswith('F3 SMALL'))
        self.assertTrue(ro.join_rule([])[0].startswith('F3 NOT RESOLVED'))


class Lock(unittest.TestCase):
    L = ("d3d submit: mtlock probe: {n} probes in 2.0 s (window closed, d3d11's protection on): enter+leave pair, cold median {c} ns "
         "(p90 of probe medians 30.0, slowest single pair {s}), hot (1024 back to back) median 14.0 ns; timer overhead 9.0 ns removed; "
         "per protected call the lock costs about one pair")

    def lines(self, c, s, k=6, n=90):
        return ro.lock_lines([self.L.format(n=n, c=c, s=s)] * k)

    def test_parse_and_zero_probes(self):
        self.assertEqual(len(self.lines(20.0, 300.0)), 6)
        self.assertEqual(len(self.lines(20.0, 300.0, n=0)), 0)

    def test_raise_by_cold(self):
        self.assertTrue(ro.lock_rule(self.lines(24.0, 300.0), fg_share=0.9)[0].startswith('RAISE'))

    def test_raise_by_slowest(self):
        self.assertTrue(ro.lock_rule(self.lines(20.5, 1500.0), fg_share=0.9)[0].startswith('RAISE'))

    def test_no_change_never_closes(self):
        st = ro.lock_rule(self.lines(21.0, 300.0), fg_share=0.9)[0]
        self.assertTrue(st.startswith('NO CHANGE'))
        self.assertNotIn('CLOSE', st.split('(')[0])

    def test_instrument_and_regime(self):
        self.assertTrue(ro.lock_rule(self.lines(30.0, 300.0, k=3), fg_share=0.9)[0].startswith('NOT RESOLVED (instrument)'))
        self.assertTrue(ro.lock_rule(self.lines(30.0, 300.0), fg_share=0.2)[0].startswith('NOT RESOLVED (not the FG'))


class Tables(unittest.TestCase):
    def test_levers_registered(self):
        import readout_refly as rr
        self.assertIn('sfilt', rr.ITEMS)
        self.assertEqual(rr.ARMS_OF['sfilt'], ('sfv', 'sffg'))
        self.assertTrue(rr.LEVERS['sfv']['verdict'] and rr.LEVERS['sfv']['cpu'])
        self.assertFalse(rr.LEVERS['sffg']['verdict'])
        self.assertEqual(rr.exit_lever(rr.LEVERS['sfv']), {'D3D.SplitFilter': dict(off='0', on='1', ini='engine', absent='1')})
        self.assertIs(rr.engaged, ro.engaged)
        self.assertIn('D3D.BillboardPinAtCreation', rr.START_KEYS['sfv'])      # amendment A2
        self.assertIs(rr.check_blocks, ro.check_blocks)      # amendment A1: the A/A is ON, the 1 -> 0 before block 1 is confirmed


if __name__ == '__main__':
    unittest.main()
