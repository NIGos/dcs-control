"""Tests of readout_starthold.py on written logs: py -3 -I test_readout_starthold.py. No flight needed."""
import json
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_starthold as ro  # noqa: E402

T = 11_111_111


def log(younger=5.0, every=(18, 60), period_on=0.0, late_on=0, key=3, matched=True, found=True, held=0.7, short=False, stuck=False,
        busy=True, busy_us=ro.BUSY_US, upto=None, calls=(2, 2), block_s=20.0, half=False, twice=False, mode=2, lose=(0, 0), cut_last=False,
        failed=0, half_in='AB', key_read=None):
    """The whole start: 20 s at 2X, the try, part A, part B. `younger`: how much nearer to the image the pose is with the hold. `failed`:
    the runtime refuses every so many-th image, with either key. `half_in`: the parts where `half` is so. `key_read`: the frames' word for the key."""
    out, t, seq, n, since, shown = [], 1000.0, 0, 0, 0, 0

    def rec(ms, phase, op, result=0, a=0, b=0, c=0, dur=0):
        nonlocal seq
        seq += 1
        out.append((ms, seq, f'seq={seq} ms={ms:.3f} tid=7 phase={phase} op={op} result={result} dur_us={int(dur)} a={a} b={b} c={c}'))

    rec(t - 2, 'I', 'adaptive_switch', 228, key, 2, 1)
    plan = [(0, 20, '')] + [(1, 8, 'try'), (0, 8, '')] + [(v, block_s * k, 'A') for v, k in ro.runs(ro.PLAN_A)] + [(1, 3, 'A'), (0, 8, '')]
    plan += [(v, block_s * k, 'B') for v, k in ro.runs(ro.PLAN_B)] + [(1, 3, 'B'), (0, 3, '')]
    last = 0
    for i, (v, sec, part) in enumerate(plan[:upto]):
        if v != last:
            rec(t, 'I', 'live_settings', ro.HOLD, ro.HOLD_US if v else 0, 0 if v else ro.HOLD_US)
            if busy and (part == 'B' or not v and plan[i - 1][2] == 'B'):
                rec(t + 0.1, 'I', 'live_settings', ro.BUSY, busy_us if v else 0, 0)
        last, end = v, t + sec * 1000
        both = v and part == 'B'
        while t < end:
            n, since = n + 1, since + 1
            t += 25.0 + (period_on if v else 0) + 0.3 * ((n * 7919 % 101) / 50 - 1) + 0.02 * ((i * 37) % 5)
            told = int(t * 1e6) // T * T + 2 * T
            slow = n % 4 == 0 or v and late_on and n % late_on == 1
            rec(t, 'B', 'app_end_frame', b=told)
            refuse = since >= every[1 if both else 0] + i % 3
            if refuse:
                rec(t + 0.3, 'I', 'synthesis_busy', 1, 5, 1 | 3 << 8 | (busy_us if both else 0) << 32, 1)
            rec(t + 0.4, 'I', 'generation_prepare', 19 if refuse else 0, 0, 0 if refuse else 2, 3)
            since = 0 if refuse else since
            rec(t + 0.5, 'I', 'frame_hold', n, dur=28000 if refuse else 4000)
            rec(told / 1e6 - 9, 'E', 'internal_wait_frame', a=told)
            on = (v or stuck) and (n % 10) < 10 * held
            rec(t - 30, 'I', 'frame_start', 0 if on else 4 if v else 1, told, (5000 if short else 8100) if on else 300, (ro.HOLD_US if v else 0) if key_read is None else key_read, dur=7900 if on else 0)
            rec(t + 0.002, 'I', 'frame', n, a=1, b=1, c=mode | 1 << 11, dur=30000)
            read = int(20000 - 1000 * (younger if v else 0))
            hit = matched and (not half or n % 2 or part not in half_in)
            if found:
                # the newest call is 4 ms after the one whose pose the frame has
                rec(t + 0.003, 'I', 'frame_pose', n, read - 4000, read + 300, 1 | calls[v] << 8 | (1 if twice else 0) << 16, dur=read if hit else 0)
            if lose[v] and n % lose[v] == 0:
                continue
            rec(t + 31.5, 'I', 'frame_slot', n, a=int(T / 1000 + 400 * ((i * 53) % 7) / 7))
            shown += (3 if slow else 2) * T
            rec(t + 31, 'I', 'presenter_submission', 0, 0, shown - T, 2)
            rec(t + 32, 'I', 'presenter_submission', -12 if failed and n % failed == 0 else 0, 0, shown, 1)
    if cut_last:
        out = [x for x in out if not (x[0] > t - 4000 and f'result={ro.HOLD} ' in x[2] and 'a=0 ' in x[2])]
    return ro.events([x[2] for x in sorted(out)])


def test_go():
    st, why, parts = ro.judge(log())
    assert st == 'GO', (st, why, parts['B'][1])
    a, b = parts['A'], parts['B']
    assert [x['key'] for x in a[0]] == ro.PLAN_A and [x['key'] for x in b[0]] == ro.PLAN_B
    assert abs(a[1]['pose'][0] + 5) < 0.3 and abs(b[1]['pose'][0] + 5) < 0.3, (a[1]['pose'], b[1]['pose'])
    assert abs(b[0][1]['heldstart']) < 1e-9 and 60 < b[0][0]['heldstart'] < 80
    assert abs(b[0][1]['pose'] - b[0][1]['latency'] + 30 - 20) < 0.1                     # the call that gave the pose, 20 ms before xrEndFrame
    for kw in (dict(matched=False), dict(half=True), dict(twice=True)):                 # not one call for nearly all: the newest for all
        ev = log(**kw)
        st, why, parts = ro.judge(ev)
        assert st == 'GO' and [p[2] for p in parts.values()] == ['newest', 'newest'], (kw, st, why)
        assert abs(parts['B'][0][1]['pose'] - parts['B'][0][1]['latency'] + 30 - 16) < 0.1


def test_the_way_is_chosen_per_part_before_frames_are_dropped():
    """Part B's frames have two possible calls half the time, part A's one: each part by its own, in flight as at the end."""
    ev = log(half=True, half_in='B')
    st, why, parts = ro.judge(ev)
    assert st == 'GO' and parts['A'][2] == 'one' and parts['B'][2] == 'newest', (st, why, parts['A'][2], parts['B'][2])
    assert any('(one)' in s for s in ro.early(ev, 'partA')[1])
    # 8 % of the frames have no image and 9 % more no single call: 91 % of all frames have one, 90 % of those with an image: near the line,
    # and a choice by what is left would go with the images lost. It is by all frames
    ev = log()
    frames = [e[3] for e in ev if e[2] == 'frame_pose']
    gone, vague = {n for n in frames if n % 100 < 8}, {n for n in frames if 8 <= n % 100 < 17}
    ev = [e[:6] + (e[6] & ~(255 << 16) | 1 << 16, e[7]) if e[2] == 'frame_pose' and e[3] in vague else e for e in ev if not (e[2] == 'frame_slot' and e[3] in gone)]
    st, why, parts = ro.judge(ev)
    assert parts['A'][2] == 'one' and all(13 < b['missing'] < 21 for b in parts['A'][0]), parts['A'][0][0]      # 91 % of all frames have one call, 83 % an image as well
    assert st == 'INVALID' and any('with a pose' in w for w in why), (st, why)                                                # and what is missing is said, not repaired


def test_the_choice_counts_a_frame_whose_wait_is_not_known():
    """Exactly 90 % of the frames have one call; one of them without the time since its xrWaitFrame must not turn the choice."""
    ev = log()
    _, _, a, t1 = ro.blocks(ev, 'A')[0]
    mine = [e[3] for e in ev if e[2] == 'frame_pose' and a <= e[0] < t1]
    n = ro.frames_in(ev, a, t1)
    vague = set(mine[:n - -(-n * 9 // 10)])                     # leaves the least that is 90 %
    ev = [e[:6] + (e[6] | 1 << 16, e[7]) if e[2] == 'frame_pose' and e[3] in vague else e for e in ev]
    assert ro.way_of(ev, [(a, t1)]) == 'one'
    blind = mine[-1]
    cut = [e[:7] + (0,) if e[2] == 'frame' and e[3] == blind else e for e in ev]
    assert ro.way_of(cut, [(a, t1)]) == 'one' and ro.part(cut, 'A')[4] == 'one'
    assert [x for x in ro.poses(cut) if x[0] > t1 - 60 and not x[1]], 'and that frame has no age'
    more = [e[:6] + (e[6] | 1 << 16, e[7]) if e[2] == 'frame_pose' and e[3] == blind else e for e in ev]
    assert ro.way_of(more, [(a, t1)]) == 'newest'


def test_an_image_the_runtime_refused_is_none():
    whole, ev = log(), log(failed=20)
    assert len(ro.delivered(whole)) == len(whole)
    slots = lambda x: sum(e[2] == 'frame_slot' for e in x)
    assert abs(slots(ro.delivered(ev)) / slots(ev) - 0.95) < 0.002
    st, why, p = ro.judge(ev)
    assert all(4 < b['missing'] < 6 and abs(b['timed'] / b['frames'] - 0.95) < 0.01 for b in p['B'][0]), p['B'][0][0]
    st, why, _ = ro.judge(log(failed=6))
    assert st == 'INVALID' and any('with a pose' in w for w in why), (st, why)
    sl, real, gen = (0.0, 'I', 'frame_slot', 1, 0, 0, 0, 0), (0.0, 'I', 'presenter_submission', 0, 0, 0, 1, 0), (0.0, 'I', 'presenter_submission', 0, 0, 0, 2, 0)
    assert ro.delivered([sl, real, gen, sl, gen, real]) == [sl, real, gen, gen, real]
    assert ro.delivered([sl, sl, real, sl]) == [sl, real]


def test_a_stopped_start_passes_only_with_a_proven_exit():
    """main() on a round folder: part A's planned end, with every error of the rig and every answer of the exit rule."""
    import exitrule
    ev = log(younger=0.0, upto=3 + len(ro.runs(ro.PLAN_A)) + 2)
    word = ro.early(ev, 'partA')[0][0]
    text = '\n'.join(f'seq=1 ms={e[0]:.3f} tid=7 phase={e[1]} op={e[2]} result={e[3]} dur_us={e[7]} a={e[4]} b={e[5]} c={e[6]}' for e in ev)
    tag, real = 'watchdog ABORT (INVALID): ', exitrule.judge
    cases = [(dict(endedBy=word), 'clean', [], [], 'KILL'), (dict(endedBy=word), 'report', [], [], 'KILL'),
             (dict(endedBy=word), 'unresolved', [], ['WER not readable'], 'INVALID'), (dict(endedBy=word), 'unresolved', [], [], 'INVALID'),
             (dict(endedBy=word), 'kill', ['exit hang'], [], 'INVALID'), (dict(endedBy=word), 'something new', [], [], 'INVALID'),
             (dict(endedBy=word, stopError='vram guard closed'), 'clean', [], [], 'INVALID'),
             (dict(endedBy=word, error='DCS crashed during the flight (x)'), 'clean', [], [], 'INVALID'),
             (dict(endedBy=word, awakeAbort='frozen', frozenWhy='x'), 'clean', [], [], 'INVALID'),
             (dict(error=tag + word), 'clean', [], [], 'INVALID'),                  # a rig that does not know the planned end: closed by force
             (dict(error=tag + word, stopError='vram guard closed'), 'clean', [], [], 'INVALID'),
             (dict(error=tag + 'gate: nothing'), 'clean', [], [], 'INVALID'), (dict(), 'clean', [], [], 'INVALID')]
    with tempfile.TemporaryDirectory() as d:
        arm = os.path.join(d, 'rig', 'starthold_sh_x')
        os.makedirs(arm)
        with open(os.path.join(arm, 'ofxr-bridge-flight-x.log'), 'w', encoding='utf-8') as fh:
            fh.write(text)
        try:
            for run, verdict, kill, unresolved, want in cases:
                with open(os.path.join(arm, 'run.json'), 'w', encoding='utf-8') as fh:
                    json.dump(dict(run='x', **run), fh)
                exitrule.judge = lambda *a, **k: dict(verdict=verdict, kill=kill, unresolved=unresolved, notes=[])
                assert ro.main(['--run', d]) == 0
                with open(os.path.join(d, 'readout-starthold.json'), encoding='utf-8') as fh:
                    got = json.load(fh)
                assert got['verdict'] == want, (run, verdict, got['verdict'], got['reasons'], got['exit'])
                assert got['parts']['A']['way'] == 'one'
        finally:
            exitrule.judge = real


def test_part_a_stops():
    ev = log(younger=0.0, upto=3 + len(ro.runs(ro.PLAN_A)) + 2)
    bad, _ = ro.early(ev, 'partA')
    assert bad and bad[0].startswith('part A: ') and 'not read later' in bad[0], bad
    st, why, _ = ro.judge(ev, ('PASS', ''), bad[0])                        # the start the watchdog ended
    assert st == 'KILL' and 'part A' in why[0] and 'part B not flown' in why, (st, why)
    assert ro.judge(ev, ('FAIL', 'the rig reports'), bad[0])[0] == 'INVALID'             # something else was wrong with it
    assert ro.judge(log(younger=0.0, key=2, upto=3 + len(ro.runs(ro.PLAN_A)) + 2), stopped=bad[0])[0] == 'INVALID'
    assert ro.judge(log(younger=0.0))[0] == 'KILL'                                      # flown to the end all the same
    bad, seen = ro.early(log(upto=3 + len(ro.runs(ro.PLAN_A)) + 2), 'partA')
    assert not bad and any('pose -4.8' in s for s in seen), (bad, seen)


def test_harm_and_halves():
    for kw, word in ((dict(younger=-2.0), 'pose'), (dict(period_on=0.5), 'period'), (dict(late_on=7), 'late'), (dict(every=(18, 20)), 'halved')):
        st, why, p = ro.judge(log(**kw))
        assert st == 'KILL' and word in why[0], (kw, st, why, p['B'][1])


def test_gate():
    bad, seen = ro.early(log(upto=3), 'gate')
    assert not bad and len(seen) == 3 and '(one)' in seen[0], (bad, seen)
    assert not ro.early(log(upto=3, matched=False), 'gate')[0] and not ro.early(log(upto=3, half=True), 'gate')[0]
    for kw, word in ((dict(held=0.2), 'frames held with the key at 8000'), (dict(held=0.0), 'frames held'), (dict(found=False), 'their pose'), (dict(lose=(0, 5)), 'in the try'), (dict(mode=258), 'not at fixed 2X'),
                     (dict(mode=514), 'not at fixed 2X'), (dict(key_read=0), 'in the try'), (dict(key_read=4000), 'another value of the key than 8000'),
                     (dict(key=2), 'not at 2x'), (dict(short=True), 'before its'), (dict(stuck=True), 'key at 0'),
                     (dict(every=(400, 400)), 'nothing to take away'), (dict(upto=1), 'not in the log')):
        bad, _ = ro.early(log(**{'upto': 3, **kw}), 'gate')
        assert bad and bad[0].startswith('gate: ') and word in bad[0], (kw, bad)
    st, why, _ = ro.judge(log(upto=3), ('FAIL', 'x'), 'gate: something')
    assert st == 'INVALID' and why == ['gate: something']


def test_invalid_and_idle():
    for kw, word in ((dict(key=2), 'not at fixed 2X'), (dict(found=False), 'pose'), (dict(held=0.2), 'frames held'), (dict(busy=False), '145'),
                     (dict(block_s=8.0), 'frames'), (dict(matched=False, calls=(2, 3)), 'calls a frame'),
                     (dict(mode=258), 'not at fixed 2X'), (dict(mode=514), 'not at fixed 2X'), (dict(busy_us=1000), 'busy wait of'), (dict(lose=(0, 5)), 'with a pose'), (dict(cut_last=True), 'plan')):
        st, why, _ = ro.judge(log(**kw))
        assert st == 'INVALID' and any(word in w for w in why), (kw, st, why)
    assert ro.judge(log(every=(90, 400)))[0] == 'IDLE'
    assert ro.judge(log(), ('FAIL', 'exitrule kill'))[0] == 'INVALID'
    assert ro.judge(log(upto=12))[0] == 'INVALID'
    assert ro.judge([])[0] == 'INVALID'


def test_missing_poses_count_against_a_go():
    """5 % of the key-1 frames without an image: their worst case is in the bound, and a small gain does not carry it."""
    st, why, p = ro.judge(log(younger=3.0, lose=(0, 20)))
    d = p['B'][1]
    assert st == 'GO' and abs(d['pose, missing against it'][0] - d['pose'][0] - 0.05 * ro.REFRESH_MS) < 0.15, (st, why, d)
    assert ro.judge(log(calls=(2, 2), lose=(12, 12)))[0] == 'GO'


def test_early_from_files():
    """The rig's watchdog step: the snapshot folder, the exit code, the line the round is ended with."""
    with tempfile.TemporaryDirectory() as d:
        arm = os.path.join(d, 'early')
        os.makedirs(arm)
        with open(os.path.join(arm, 'dcs.log'), 'w', encoding='utf-8') as fh:
            fh.write('INFO DcsQvCull (Main): rig autostart: flying\n')
        assert ro.main(['--early', '--arm', arm, '--item', 'starthold']) == 3          # no log
        with open(os.path.join(arm, 'ofxr-bridge-flight-x.log'), 'w', encoding='utf-8') as fh:
            fh.write('\n'.join(f'seq=1 ms={e[0]:.3f} tid=7 phase={e[1]} op={e[2]} result={e[3]} dur_us={e[7]} a={e[4]} b={e[5]} c={e[6]}' for e in log(upto=3)))
        assert ro.main(['--early', '--arm', arm, '--item', 'starthold', '--plan', 'gate']) == 0


if __name__ == '__main__':
    for name, fn in list(globals().items()):
        if name.startswith('test_'):
            fn()
            print('ok', name)
