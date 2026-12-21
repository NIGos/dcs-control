"""Tests of readout_busywait.py on written logs: py -3 -I test_readout_busywait.py. No flight, no other reader needed."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_busywait as ro  # noqa: E402

T = 11_111_111


def log(plan=ro.PLAN, setting=ro.SETTING, on=ro.BOUND_US, every=(18, 60), period=25.0, period_on=0.0, late_on=0.0, key=3,
        bound=None, waits=True, frames_on=True, block_s=20.0):
    """Frames of `period` ms; every[key]-th frame is refused, the one after it is a prime; with the key some pairs are kept."""
    out, t, seq, n, last, since = [], 1000.0, 0, 0, 0, 0

    def rec(ms, phase, op, result=0, a=0, b=0, c=0, dur=0):
        nonlocal seq
        seq += 1
        out.append((ms, seq, f'seq={seq} ms={ms:.3f} tid=7 phase={phase} op={op} result={result} dur_us={dur} a={a} b={b} c={c}'))

    rec(t - 2, 'I', 'adaptive_switch', 228, key, 2, 1)
    for i, v in enumerate(plan):
        if v != last:
            rec(t, 'I', 'live_settings', setting, on if v else 0, on if last else 0)
        last, end = v, t + block_s * 1000
        us = (on if v else 0) if bound is None else bound
        if setting != ro.SETTING:
            us = 0
        while t < end:
            n, since = n + 1, since + 1
            t += period + (period_on if v else 0) + 0.3 * ((n * 7919 % 101) / 50 - 1) + 0.02 * ((i * 37) % 5)
            told = int(t * 1e6) // T * T + 2 * T
            rec(t, 'B', 'app_end_frame', b=told)
            refuse, prime = since >= every[v] + i % 3, since == 1
            if refuse:
                rec(t + 0.3, 'I', 'synthesis_busy', 1, 5, 1 | 3 << 8 | us << 32, 1)
                since = 0
            elif v and waits and n % 20 == 0:
                rec(t + 0.3, 'I', 'synthesis_busy', 2, 5, 1 | 3 << 8 | us << 32, 1, dur=1200)
            rec(t + 0.4, 'I', 'generation_prepare', 19 if refuse else 0, 0, 0 if refuse else 1 if prime else 2, 3)
            rec(t + 0.5, 'I', 'frame_hold', n, dur=28000 if refuse else 4000)
            rec(told / 1e6 - 9, 'E', 'internal_wait_frame', a=told)
            if frames_on:
                rec(t + 0.002, 'I', 'frame', n, a=1, b=1, c=2, dur=40000)
                rec(t + 30, 'I', 'frame_slot', n, a=int(T / 1000 + 1000 * (late_on if v else 0) + 400 * ((i * 53) % 7) / 7))
    rec(t, 'I', 'live_settings', setting, on, 0)
    rec(t + 3000, 'I', 'live_settings', setting, 0, on)
    return [x[2] for x in sorted(out)]


def run(**kw):
    ev = ro.events(log(**kw))
    tab = ro.table(ev, ro.blocks(ev, ro.SETTING, ro.BOUND_US))
    return tab, ro.judge(tab)


def test_go():
    tab, (st, why, d) = run()
    assert len(tab) == 16 and [b['key'] for b in tab] == ro.PLAN
    assert st == 'GO', (st, why, d)
    assert all(b['timed'] >= b['frames'] - 2 for b in tab)
    zero = next(b for b in tab if not b['key'])
    assert 1.8 < zero['refused'] < 2.4 and abs(zero['holds'] - zero['refused']) < 0.1, zero
    assert abs(zero['unpaired'] - 2 * zero['refused']) < 0.2, zero            # the refused frame and the prime after it
    assert zero['kept'] == 0 and abs(next(b for b in tab if b['key'])['waited'] - 1.2) < 1e-6
    assert 30 < zero['latency'] < 80, zero


def test_not_halved():
    _, (st, why, _) = run(every=(18, 20))
    assert st == 'KILL' and 'not halved' in why[0], (st, why)


def test_harm():
    _, (st, why, d) = run(late_on=2.0)
    assert st == 'KILL' and 'latency' in why[0], (st, why, d)
    _, (st, why, d) = run(period_on=0.5)
    assert st == 'KILL' and 'period' in why[0], (st, why, d)


def test_unclear_harm_is_not_a_go():
    tab, _ = run()
    for i, b in enumerate(tab):
        if b['key']:
            b['latency'] += 4.0 if i % 4 < 2 else -3.0
    st, why, d = ro.judge(tab)
    assert st == 'NOT RESOLVED' and 'latency' in why[0], (st, why, d)


def test_entry():
    _, (st, why, _) = run(every=(90, 200))
    assert st == 'IDLE', (st, why)
    for kw, word in ((dict(key=2), 'not at 2x'), (dict(frames_on=False), 'latency'), (dict(waits=False, every=(18, 10 ** 9)), 'did not act'),
                     (dict(bound=0), 'bound'), (dict(plan=ro.PLAN[:-1]), 'plan'), (dict(block_s=8.0), 'frames')):
        _, (st, why, _) = run(**kw)
        assert st == 'INVALID' and any(word in w for w in why), (kw, st, why)
    tab, _ = run()
    assert ro.judge(tab, ('FAIL', 'exitrule kill'))[0] == 'INVALID'
    lines = log()
    k = len(lines) // 2
    lines.insert(k, 'seq=9 ms=%s tid=7 phase=I op=logger result=0 dur_us=0 a=12 b=0 c=3' % lines[k].split(' ms=')[1].split(' ')[0])
    ev = ro.events(lines)
    st, why, _ = ro.judge(ro.table(ev, ro.blocks(ev, ro.SETTING, ro.BOUND_US)))
    assert st == 'INVALID' and 'lost 12' in why[0], why


def test_first_swapchain_has_no_bound():
    """A refusal of the frame's first swapchain never waits: its bound of 0 is no fault with the key at 1."""
    lines = log()
    k = next(i for i, l in enumerate(lines) if 'op=synthesis_busy result=2' in l)
    lines.insert(k, lines[k].split(' op=')[0] + f' op=synthesis_busy result=1 dur_us=0 a=5 b={1 | 1 << 8} c=1')
    ev = ro.events(lines)
    assert ro.judge(ro.table(ev, ro.blocks(ev, ro.SETTING, ro.BOUND_US)))[0] == 'GO'


def test_check_before_the_flight():
    """Another key's flight that changes nothing: no false verdict, and the resolution is there; a scene without refusals fails."""
    st, lines, tab, half = ro.check(ro.events(log(setting=237, on=1, every=(18, 18), waits=False)))
    assert len(tab) == len(half) == 16 and st == 'PASS', lines
    assert [b['key'] for b in half[:4]] == [1, 0, 0, 1]
    assert ro.check(ro.events(log(setting=237, on=1, every=(200, 200), waits=False)))[0] == 'FAIL'
    assert ro.check([])[0] == 'FAIL'


if __name__ == '__main__':
    for name, fn in list(globals().items()):
        if name.startswith('test_'):
            fn()
            print('ok', name)
