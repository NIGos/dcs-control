"""Tests of readout_fgpace.py and readout_fgring.py on written logs: py -3 -I test_readout_fgpace.py. No flight, no other file."""
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_fgpace as fp  # noqa: E402
import readout_fgring as fr  # noqa: E402

LINE = 'seq=1 ms=%.3f tid=7 phase=%s op=%s result=%d dur_us=%d a=%d b=%d c=%d'


class Log:
    def __init__(self):
        self.out, self.t = [], 1000.0

    def rec(self, op, result=0, a=0, b=0, c=0, dur=0, phase='I', at=None):
        self.out.append((self.t if at is None else at, LINE % (self.t if at is None else at, phase, op, result, dur, a, b, c)))

    def seconds(self, n, real, late, mode, fps=0):
        for _ in range(n):
            self.rec('submission_timing', 1, real | 30 << 16, late << 16)
            self.rec('latency_status', mode)
            self.t += 1000

    def frames(self, n, ms=16.0):
        for _ in range(n):
            self.t += ms
            self.rec('app_end_frame', phase='E', dur=1000)

    def refused(self, stall):
        """One frame whose pair is refused; with a stall its runtime swapchain is made again."""
        self.t += 16
        self.rec('generation_prepare', 19, at=self.t - 0.5)
        if stall:
            self.rec('d3d11_bridge', 9, at=self.t + 60)
            self.t += 188
        self.rec('app_end_frame', phase='E', dur=189000 if stall else 1000)

    def restart(self):
        self.t += 15000
        self.rec('scene_change', 15000)

    def events(self, mod=fp):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 'x.log')
            rows = [l for _, l in sorted(self.out, key=lambda x: x[0])]
            with open(p.replace('.log', '.prev.log'), 'w') as fh:        # a rotated log is read as one
                fh.write('\n'.join(rows[:len(rows) // 2]) + '\n')
            with open(p, 'w') as fh:
                fh.write('\n'.join(rows[len(rows) // 2:]) + '\n')
            return mod.read_log(p)


def pacing(late0, late1, real0=30, real1=30, mode=3, end=True):
    g = Log()
    g.rec('live_settings', 228, 1, 2)
    g.seconds(240, real0, 0, mode)
    g.seconds(120, real0, late0, mode)
    g.rec('live_settings', 1257, 1, 0)
    g.restart()
    g.seconds(360, real1, late1, mode)
    if end:
        g.rec('live_settings', 228, 2, 1)
    return fp.pacing(g.events())[0]


def test_pacing():
    assert pacing(20, 0) == 'GO' and pacing(0, 0) == 'IDLE' and pacing(20, 20) == 'NO-GO' and pacing(20, 3) == 'NOT RESOLVED'
    assert pacing(20, 0, real1=28) == 'NO-GO' and pacing(20, 0, real0=22) == 'INVALID' and pacing(20, 0, mode=13) == 'INVALID' and pacing(20, 0, end=False) == 'INVALID'
    assert fp.pacing(Log().events()) [0] == 'NO DATA'


def stutter(kept=8, lost=0, stall1=0, stall2=3, pass1=0, pass2=40, frames=22000, jump1=0, jump2=30):
    g = Log()
    g.frames(200)
    g.rec('live_settings', 257, 10000, 0)
    for i in range(kept + lost):
        g.rec('synthesis_busy', 2 if i < kept else 1, 1, 1 | 24 << 8, 1, 3000)
        g.frames(20)
    for i in range(pass1 + stall1):
        g.refused(i < stall1)
        g.frames(50)
    for _ in range(jump1):
        g.t += 40
        g.frames(60)
    g.frames(frames)
    g.rec('live_settings', 257, 0, 10000)
    g.refused(True)                                                   # behind the write, before the restart: in no leg
    g.restart()
    g.refused(True)                                                   # the restart's own, cut out with it
    g.frames(1300)
    for i in range(pass2 + stall2):
        g.refused(i < stall2)
        g.frames(50)
    for _ in range(jump2):
        g.t += 40
        g.frames(60)
    g.frames(frames)
    g.rec('live_settings', 257, 1, 0)
    g.refused(True)                                                   # behind the end mark
    return fp.stutter(g.events())


def test_stutter():
    v, why, legs = stutter()
    assert v == 'PASS' and legs[0]['waits'] == 8 and legs[0]['stalls'] == 0 and legs[1]['stalls'] == 3 and legs[1]['refusedFrames'] == 43, (v, why)
    assert stutter(kept=0, stall2=0)[0] == 'PASS' and stutter(stall1=1)[0] == 'PASS'                 # waits and stalls are reported only
    assert stutter(pass1=30)[0] == 'FAIL' and stutter(jump1=80, jump2=20)[0] == 'FAIL'
    assert stutter(pass2=3)[0] == 'NOT RESOLVED' and stutter(jump1=28)[0] == 'NOT RESOLVED'
    assert stutter(frames=10000)[0] == 'INVALID'


def ring(on=True, mem=1000, busy=2, late=1, gpu=1500, copy=None, two=3, regs=True, secs=300, unfit=False):
    g = Log()
    if on:
        g.rec('foveated_mode', 7, 1, 1, 3)
        g.rec('foveated_mode', 8, 1)                                  # in the first ten seconds: expected
    g.t += 60000
    g.rec('adaptive_switch', 228, two, 2)
    for i in range(secs):
        if unfit and i % 40 in (20, 0) and i >= 60:
            g.rec('live_settings', 237, int(i % 40 == 20), 0)
        hot = unfit and i >= 60 and i % 40 >= 20
        g.rec('submission_timing', 1, 45 | 45 << 16, (40 if hot else late) << 16)
        for k in range(45):
            g.rec('synthesis_gpu_span', gpu + (i // 20 * 7) % 5 * 4 + (900 if hot else 0))
        if i % 10 == 0 and regs:
            g.rec('vram_status', 24, 20000 | 24000 << 32, int(mem * fr.MB), i)
        if 30 <= i % 60 < 30 + busy:
            g.rec('synthesis_busy', 1, 1, 1, 1)
        if copy and i == copy:
            g.rec('foveated_mode', 9, 3)
        g.t += 1000
    g.rec('live_settings', 237, 0 if unfit else 1, 1)
    return fr.numbers(g.events(fr))


def test_ring():
    zero = ring(on=False, unfit=True)                                 # the fgoffset start: only its stretches at 0 count for the rates
    assert not zero['why'] and zero['counted'] == 1000 and abs(zero['late'] - 100 / 90) < 0.2 and max(zero['gpu']) < 1.6, zero
    j = lambda **k: fr.judge(zero, ring(**k))[0]
    assert j(mem=700) == 'GO' and j(mem=850) == 'NOT RESOLVED' and j(mem=700, gpu=1600) == 'NOT RESOLVED' and j(mem=700, gpu=1400) == 'GO'
    assert j(mem=700, busy=20) == 'NO-GO' and j(mem=700, late=6) == 'NO-GO' and j(mem=700, copy=150) == 'NO-GO'
    assert j(mem=700, on=False) == 'INVALID' and j(two=2) == 'INVALID' and j(regs=False) == 'INVALID' and j(secs=160) == 'INVALID' and j(mem=700, secs=180) == 'GO'
    assert fr.judge(None, zero)[0] == 'INVALID'


if __name__ == '__main__':
    for name, fn in list(globals().items()):
        if name.startswith('test_'):
            fn()
            print('ok', name)
