"""Tests for cb_share_census.py. Run: py -3 -I test_cb_share_census.py"""

import contextlib
import importlib.util
import io
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location('cb_share_census', os.path.join(HERE, 'cb_share_census.py'))
census = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(census)

HEAD = ('frame,seq,kind,top,pass,depth,issuer,gpu_us,sig,sigIn,hSh,hCb,hSrv,hSamp,hState,hArgs,hOutId,hOutPrior,'
        'a0,a1,a2,a3,a4,ia0,ia1,ia2,ia3,ia4,binds')
# top ids: 1 shared, then LightsBuffers / GBuffer / CopyToHMD of two views, then AdaptationPass
PASSES = ['CascadeShadowPass0', 'LightsBuffersPass', 'GBufferPass', 'CopyToHMDPass', 'LightsBuffersPass',
          'GBufferPass', 'CopyToHMDPass', 'AdaptationPass']


class Capture:
    def __init__(self):
        self.lines, self.seq, self.frame = [], 0, 0

    def event(self, kind, top, a=(), ia=(), sig=0, issuer=1, binds=''):
        a = list(a) + [0] * (5 - len(a))
        ia = list(ia) + [0] * (5 - len(ia))
        self.lines.append('%d,%d,%s,%d,%d,1,%d,-1.000,%016x%s,%s,%s,"%s"' % (
            self.frame, self.seq, kind, top, top, issuer, sig, ',' + ','.join(['%016x' % 0] * 9),
            ','.join(map(str, a)), ','.join(map(str, ia)), binds))
        self.seq += 1

    def update(self, top, buf, size, sig, whole=1):
        self.event('update', top, (buf, size, 0, whole), sig=sig)

    def draw(self, top, buf, sig, empty=False, slots=('V0',), issuer=2):
        cid = census.cid24_update(sig)
        self.event('drawIdxInstInd', top, ia=(36, 0 if empty else 4), issuer=issuer,
                   binds='VS=S1 PS=S2 ' + ' '.join('c%s=R%d@0+4096:%06x' % (s, buf, cid) for s in slots) + ' vp=4x4@0,0 ')

    def write(self, folder):
        def put(name, text):
            with open(os.path.join(folder, name), 'w', encoding='ascii') as f:
                f.write(text)
        put('gdd_events.csv', '\n'.join([HEAD] + self.lines) + '\n')
        put('gdd_res.csv', 'h\n1,0,1,64,0,0,0,1,1,0,0x4,0x0,0,0,1,9\n2,0,1,304,0,0,0,1,1,0,0x4,0x0,0,0,1,9\n'
                           '3,0,1,64,0,0,0,1,1,0,0x8,0x0,0,0,1,9\n')
        put('gdd_pass.csv', 'h\n' + ''.join('%d,0,".?AV name \'%s\' +0x0"\n' % (i + 1, n) for i, n in enumerate(PASSES)))
        put('gdd_issuer.csv', 'h\n1,dx11backend.dll+0x1,dx11backend.dll+0x2\n2,dx11backend.dll+0x3,metaShader.dll+0x4\n')


def replay(cap, trace_frame=None):
    with tempfile.TemporaryDirectory() as d:
        cap.write(d)
        rp = census.Replay(*census.load_side(d), trace_frame=trace_frame)
        rp.run(census.rows(os.path.join(d, 'gdd_events.csv')))
    return rp


class CensusTest(unittest.TestCase):
    def two_views(self):
        c = Capture()
        c.event('clearView', 2)
        c.update(3, 1, 64, 0xa1), c.draw(3, 1, 0xa1, slots=('V0', 'P0'))
        c.update(3, 1, 64, 0xa2), c.draw(3, 1, 0xa2, empty=True)
        c.event('clearView', 4), c.event('clearView', 5)
        c.update(6, 1, 64, 0xa1), c.draw(6, 1, 0xa1)
        c.update(6, 2, 304, 0xa2), c.draw(6, 2, 0xa2, empty=True)  # the hash of another size: no hit
        c.update(6, 1, 64, 0xa2), c.draw(6, 1, 0xa2, empty=True)
        c.update(6, 1, 64, 0xa2)
        c.event('clearView', 7)
        c.update(8, 1, 64, 0xa1)
        return c

    def test_hits_by_view(self):
        ups = replay(self.two_views()).frames[0]
        self.assertEqual([u.view for u in ups], ['LP', 'LP', 'RP', 'RP', 'RP', 'RP', 'shared'])
        self.assertEqual([u.partner_pass for u in ups], [False, False, True, False, True, True, False])
        self.assertEqual([u.earlier for u in ups], [False, False, True, False, True, True, True])
        self.assertEqual([u.same_buf for u in ups], [False] * 5 + [True, False])
        self.assertEqual([u.same_view for u in ups], [False] * 5 + [True, False])

    def test_readers(self):
        ups = replay(self.two_views()).frames[0]
        self.assertEqual(ups[0].binds, {('V', 0), ('P', 0)})
        self.assertEqual(ups[0].readers, {'metaShader.dll'})
        self.assertEqual([(u.draws, u.empty) for u in ups[:5]], [(1, 0), (1, 1), (1, 0), (1, 1), (1, 1)])
        self.assertEqual(ups[5].draws, 0)

    def test_full_content_and_unseen_writes(self):
        c = Capture()
        c.event('clearView', 2)
        c.update(3, 1, 64, 0xb1)
        c.event('copy', 3, (3, 1))
        c.update(3, 1, 64, 0xb2)
        c.update(3, 1, 16, 0xb3, whole=0)  # a partial update needs what the buffer held
        c.draw(3, 1, 0xb2)                 # its content is not followed: no reader, no stale count
        c.update(3, 2, 304, 0xb4)
        c.draw(3, 2, 0xb5)                 # the capture says other bytes: a write it did not see
        c.update(3, 3, 64, 0xb6)           # not a constant buffer
        rp = replay(c)
        ups, note = rp.frames[0], rp.notes[0]
        self.assertEqual([(u.copied, u.before_partial) for u in ups], [(True, False), (False, True), (False, False)])
        self.assertEqual([u.draws for u in ups], [0, 0, 1])
        self.assertEqual(note['stale bindings'], 1)
        self.assertEqual(note['partial CB updates'], 1)
        self.assertEqual(note['updates of other resources'], 1)

    def test_frames_are_apart(self):
        c = Capture()
        c.update(3, 1, 64, 0xc1)
        c.frame = 1
        c.update(3, 1, 64, 0xc1), c.update(3, 1, 64, 0xc2)
        ups = replay(c).frames[1]
        self.assertEqual([u.earlier for u in ups], [False, False])
        self.assertEqual([u.last_frame for u in ups], [True, False])
        self.assertTrue(ups[0].same_buf)  # the buffer still holds frame 0's bytes

    def test_report_and_trace(self):
        rp = replay(self.two_views(), trace_frame=0)
        out = io.StringIO()
        census.report(rp, out)
        self.assertIn('hits (bytes seen earlier in this frame):     4 /     7', out.getvalue())
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 't.txt')
            census.write_trace(rp, p)
            with open(p, encoding='ascii') as f:
                lines = f.read().splitlines()
        self.assertEqual(lines[1:7], ['U 0 64 0 0 0 P0 V0', 'D', 'U 0 64 1 0 0 V0', 'D', 'U 0 64 0 1 0 V0', 'D'])
        self.assertEqual(lines[7], 'U 1 304 2 0 0 V0')

    def test_main(self):
        with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()) as out:
            self.two_views().write(d)
            self.assertEqual(census.main([d]), 0)
        self.assertIn('claim RP GBufferPass: recorded 1181 of 1214, here 3 of 4', out.getvalue())


if __name__ == '__main__':
    unittest.main()
