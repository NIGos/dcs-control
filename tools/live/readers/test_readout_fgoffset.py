"""Tests of readout_fgoffset.py on written logs: py -3 -I test_readout_fgoffset.py. No flight, no other reader needed."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_fgoffset as ro  # noqa: E402

T = 11_111_111


def log(plan=ro.PLAN, off=1.6, work=24.0, noise=0.3, late_extra=0, unfit_acts=True, block_s=20.0, mode=2, key=3, lose_synthetic=False, frames_on=True):
    """A flight's records: frames of `work` ms plus the offset in force, the pair shown from the next refreshes."""
    out, t, seq = [], 1000.0, 0

    def rec(ms, phase, op, result=0, a=0, b=0, c=0, dur=0):
        nonlocal seq
        seq += 1
        out.append(f'seq={seq} ms={ms:.3f} tid=7 phase={phase} op={op} result={result} dur_us={dur} a={a} b={b} c={c}')

    slot, served, n, last = 0, 0, 0, 0
    rec(t - 2, 'I', 'adaptive_switch', 228, key, 2, 1)
    rec(t - 0.5, 'I', 'presenter_transition', 800, 0, int(off * 1000), 8)     # learnt before the blocks, the key at 0
    now = off
    for i, on in enumerate(plan):
        if on != last:
            rec(t, 'I', 'live_settings', 237, on, last)
        last = on
        end = t + block_s * 1000
        want = 0.0 if on and unfit_acts else off
        if want != now:
            rec(t, 'I', 'presenter_transition', *((806, int(now * 1000), 8, 25000) if want == 0 else (807, int(want * 1000), 2, 0)))
            now = want
        while t < end:
            n += 1
            rec(t, 'E', 'app_wait_frame', a=n)
            jitter = noise * ((n * 7919 % 101) / 50 - 1) + 0.05 * ((i * 37) % 5)
            t += work + jitter
            told = int(t * 1e6) // T * T + 2 * T
            rec(t, 'B', 'app_end_frame', b=told)
            if frames_on:
                rec(t + 0.002, 'I', 'frame', n, a=1, b=1, c=2, dur=int((work + jitter) * 1000))
            refresh = int(t * 1e6) // T
            first = max(slot + 1, refresh + 1) + (late_extra if on and n % 4 == 0 else 0)
            behind = max(0, first - slot - 1)
            for s, kind in ((first, ro.SYNTHETIC), (first + 1, ro.REAL)):
                rec(s * T / 1e6 - 9 + 0.001, 'E', 'internal_wait_frame', a=s * T)
                rec(s * T / 1e6 - 1, 'I', 'presenter_submission', b=s * T, c=0 if lose_synthetic and on and n % 4 == 0 and kind == ro.SYNTHETIC else kind)
            if frames_on:
                early = (first + 1) * T - told
                rec((first + 1) * T / 1e6 - 8, 'I', 'frame_slot', n, a=(abs(early) // 1000) | ((early < 0) << 32))
            slot = first + 1
            served += mode + behind
            t += now
            rec(t, 'I', 'presenter_pair_release', behind, int(now * 1000), served, served - mode - behind)
    rec(t, 'I', 'live_settings', 237, 1, 0)
    rec(t + 3000, 'I', 'live_settings', 237, 0, 1)
    out.sort(key=lambda l: float(l.split(' ms=')[1].split(' ')[0]))
    return out


def run(**kw):
    tab = ro.table(ro.events(log(**kw)))
    return tab, ro.judge(tab)


def test_gain():
    tab, (st, why, d) = run()
    assert len(tab) == 16 and [b['key'] for b in tab] == ro.PLAN
    assert abs(d['period'][0] + 1.6) < 0.1, d['period']
    assert abs(d['own'][0]) < 0.2, d['own']
    assert all(abs(b['offset'] - (0 if b['key'] else 1.6)) < 0.05 for b in tab)
    assert st == 'GO', (st, why, d)
    assert all(b['uneven'] == 0 for b in tab), [b['uneven'] for b in tab]
    assert all(b['acted'] == bool(b['key']) and b['timed'] >= b['frames'] - 3 for b in tab)
    # 24 ms of work, up to a refresh to its slot, one more to the real image, less the 9 ms the log's clock takes off here
    assert 26 < tab[0]['latency'] < 38, tab[0]['latency']


# Lines of the flight 20261215-1600 (fgk), as the layer wrote them: the synthetic (c=2) goes out a refresh before its real image (c=1).
FLIGHT = '''seq=303756 ms=270046.979 tid=20248 phase=I op=presenter_submission result=0 dur_us=0 a=12167 b=354134266387 c=2
seq=303804 ms=270059.514 tid=20248 phase=I op=presenter_submission result=0 dur_us=0 a=12168 b=354145382787 c=1
seq=303840 ms=270073.223 tid=20248 phase=I op=presenter_submission result=0 dur_us=0 a=12169 b=354156495787 c=2
seq=303860 ms=270085.871 tid=20248 phase=I op=presenter_submission result=0 dur_us=0 a=12170 b=354167628487 c=1
seq=303897 ms=270099.210 tid=20248 phase=I op=presenter_submission result=0 dur_us=0 a=12171 b=354178715287 c=2
seq=303915 ms=270112.274 tid=20248 phase=I op=presenter_submission result=0 dur_us=0 a=12172 b=354189829187 c=1'''.splitlines()


def test_tags_are_the_layers():
    sub = [e for e in ro.events(FLIGHT) if e[2] == 'presenter_submission']
    syn, real = [e for e in sub if e[6] == ro.SYNTHETIC], [e for e in sub if e[6] == ro.REAL]
    assert len(syn) == len(real) >= 2
    for s, r in zip(syn, real):
        assert r[4] == s[4] + 1 and round((r[5] - s[5]) / T) == 1, (s, r)


def test_latency_is_the_frames_own():
    tab, _ = run()
    late, _ = run(late_extra=1)     # every fourth frame a refresh later, and what follows it
    assert late[0]['latency95'] > tab[0]['latency95'] + 5, (tab[0]['latency95'], late[0]['latency95'])


def test_a_few_much_older_images_are_seen():
    tab, _ = run()
    base = ro.med([b['latency50'] for b in tab])
    ev = ro.events(log())
    real = ro.latencies
    ro.latencies = lambda e, c: [(t, v + (11.1 if 0 < key_at(e, t) and i % 4 == 0 else 0)) for i, (t, v) in enumerate(real(e, c))]
    try:
        tab = ro.table(ev)
    finally:
        ro.latencies = real
    st, why, d = ro.judge(tab)
    assert st == 'KILL' and 'latency' in why[0] and 2 < d['latency'][0] < 3.5 and base, (st, why, d['latency'])


def key_at(ev, t):
    return [e[4] for e in ev if e[2] == 'live_settings' and e[3] == 237 and e[0] <= t][-1]


def test_missing_records_are_invalid():
    _, (st, why, _) = run(frames_on=False)
    assert st == 'INVALID' and 'latency' in why[0], why
    _, (st, why, _) = run(key=2)
    assert st == 'INVALID' and 'not at 2x' in why[0], why
    _, (st, why, d) = run(lose_synthetic=True)
    assert st == 'KILL' and 'uneven' in why[0] and d['uneven'][0] > 20, (st, why)
    _, (st, why, _) = run(mode=3)
    assert st == 'INVALID' and 'two refreshes' in why[0], why
    lines = log()
    lines.insert(len(lines) // 2, 'seq=9 ms=%s tid=7 phase=I op=logger result=0 dur_us=0 a=12 b=0 c=3' % lines[len(lines) // 2].split(' ms=')[1].split(' ')[0])
    st, why, _ = ro.judge(ro.table(ro.events(lines)))
    assert st == 'INVALID' and 'lost 12' in why[0], why


def test_rule_that_does_nothing_is_invalid():
    _, (st, why, _) = run(unfit_acts=False)
    assert st == 'INVALID' and 'did not act' in why[0], why


def test_no_offset_is_idle():
    _, (st, why, _) = run(off=0.1)
    assert st == 'IDLE' and 'nothing to remove' in why[0], why


def test_scene_that_holds_is_idle():
    _, (st, why, _) = run(work=19.0, off=1.0)
    assert st == 'IDLE' and 'makes its cadence' in why[0], (st, why)
    assert ro.verdict((st, why, {}), (st, why, {})).startswith('NOT RESOLVED')


def test_small_gain_is_a_kill():
    tab, _ = run()
    for b in tab:
        if b['key']:
            b['period'] += 1.5
    st, why, _ = ro.judge(tab)
    assert st == 'KILL' and 'to be had' in why[0], (st, why)


def test_harm():
    for k, add in (('late', 5.0), ('uneven', 6.0), ('latency', 3.0)):
        tab, _ = run()
        zero = {i: b[k] for i, b in enumerate(tab) if not b['key']}
        for i, b in enumerate(tab):
            if b['key']:
                b[k] = zero[i ^ 1] + add + 0.1 * (i % 3)
        st, why, _ = ro.judge(tab)
        assert st == 'KILL' and k in why[0], (k, st, why)
        assert ro.verdict(('GO', [], {}), (st, why, {})).startswith('NO-GO (DLSS 5 off') and ro.verdict((st, why, {}), None).startswith('NO-GO')


def test_unclear_harm_is_not_a_go():
    tab, _ = run()
    zero = {i: b['latency'] for i, b in enumerate(tab) if not b['key']}
    for i, b in enumerate(tab):
        if b['key']:
            b['latency'] = zero[i ^ 1] + (4.0 if i % 2 else -3.0)
    st, why, d = ro.judge(tab)
    assert st == 'NOT RESOLVED' and 'latency' in why[0], (st, why)
    assert ro.verdict(('GO', [], {}), (st, why, d)).startswith('NOT RESOLVED')      # the other start's unclear harm too


def test_plan_and_exit():
    _, (st, why, _) = run(plan=ro.PLAN[:-1])
    assert st == 'INVALID' and 'plan' in why[0]
    tab, _ = run()
    st, why, _ = ro.judge(tab, ('FAIL', 'exitrule kill'))
    assert st == 'INVALID' and 'exit' in why[0]
    assert ro.verdict(None, None) == 'NO DATA'
    go, good = ('GO', [], {}), {k: (0.0, -0.1, 0.1) for k in ro.LIMITS}
    assert ro.verdict(go, None).startswith('NOT RESOLVED') and ro.verdict(go, ('INVALID', ['x'], good)).startswith('NOT RESOLVED')
    assert ro.verdict(go, ('IDLE', ['x'], good)) == 'GO' == ro.verdict(go, ('NOT RESOLVED', ['x'], good))
    assert ro.judge(ro.table([]))[0] == 'INVALID'


def settle_log(frames=800, refused_every=0, key=3, then_237=False, period=25.0):
    """The settle at 2X before the blocks (amendment of 2026-12-21): a frame every `period` ms with its pair release, but every
    `refused_every`-th frame is refused as busy and it and the next (the prime) get no release, as in round 20261216-1055."""
    out, t, seq, skip = [], 1000.0, 0, 0

    def rec(ms, phase, op, result=0, a=0, b=0, c=0):
        nonlocal seq
        seq += 1
        out.append(f'seq={seq} ms={ms:.3f} tid=7 phase={phase} op={op} result={result} dur_us=0 a={a} b={b} c={c}')

    rec(t - 1, 'I', 'adaptive_switch', 228, key, 2, 1)
    for n in range(1, frames + 1):
        t += period
        rec(t, 'B', 'app_end_frame')
        if refused_every and n % refused_every == 0:
            rec(t + 0.1, 'I', 'synthesis_busy', 1, 0, 769, 1)
            skip = 2
        if skip:
            skip -= 1
            continue
        rec(t + 2, 'I', 'presenter_pair_release', 0, 0, 2 * n, 2 * n - 2)
    if then_237:
        rec(t + 5, 'I', 'live_settings', 237, 1, 0)
        for n in range(200):     # the blocks after it are not the settle's
            t += period
            rec(t + 10, 'B', 'app_end_frame')
    return ro.events(out, ro.EARLY_OPS)


def test_settle_gate():
    probs, info = ro.settle(settle_log())
    assert not probs and '641 frames, 641 releases' in info[0], (probs, info)
    probs, info = ro.settle(settle_log(refused_every=18))         # 5.6 % refused: 11 % of the frames without a release
    assert probs and 'busy' in probs[0], (probs, info)
    probs, _ = ro.settle(settle_log(refused_every=60))            # 1.7 % refused: 96.7 % with a release
    assert not probs, probs
    probs, info = ro.settle(settle_log(refused_every=18, then_237=True))   # the frames after the first 237 record do not count
    assert probs and '641 frames' in info[0], (probs, info)
    probs, _ = ro.settle(settle_log(key=4))
    assert probs and 'not 2x' in probs[0], probs
    probs, info = ro.settle(settle_log(frames=200, refused_every=5))       # too short to tell: no stop
    assert not probs and 'not judged' in info[-1], (probs, info)
    assert not ro.settle([])[0]                                          # an empty snapshot stops nothing
    probs, info = ro.settle(settle_log(frames=200, key=4))
    assert not probs and 'not judged' in info[-1], (probs, info)        # nor one cut short after the key's record


def test_early_exit_codes():
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        assert ro.main(['--early', '--arm', d]) == 0                         # no log: no stop, the read-out decides
        lines = []
        for e in settle_log(refused_every=18):
            lines.append(f'seq=1 ms={e[0]:.3f} tid=7 phase={e[1]} op={e[2]} result={e[3]} dur_us={e[7]} a={e[4]} b={e[5]} c={e[6]}')
        with open(os.path.join(d, 'ofxr-bridge-flight-1.log'), 'w', encoding='utf-8') as fh:
            fh.write('\n'.join(lines) + '\n')
        assert ro.main(['--early', '--arm', d, '--item', 'fgoffset', '--arm-name', 'fgn']) == 3


if __name__ == '__main__':
    for name, fn in list(globals().items()):
        if name.startswith('test_'):
            fn()
            print('ok', name)
