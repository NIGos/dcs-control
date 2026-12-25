r"""py -3 -I test_readout_panels.py: the stretches and the rules of readout_panels.py on made-up starts."""
import copy, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_panels as r


def app():
    out, t = [], 0.0
    for layers, sec in ((1, 20), (3, 60), (4, 125), (2, 45), (4, 60), (2, 40)):    # load, menu, flight, then switched
        for _ in range(sec * 45):
            out.append((t, layers, 12.0, int(t * 1e6)))
            t += 1000 / 45
    return out


def s(panels, **k):
    d = dict(panels=panels, seconds=55.0, frames=2400, three=0.5, late=1.0, fps=45.0, own=14.0, latency=40.0, back=0, holds=0.0 if panels else 2.0,
             without=40.0 if panels else 0.0, moved=0, left=1, by_load=1, lost=0)
    return {**d, **k}


st = r.stretches(app())
assert [x[0] for x in st] == [True, False, True, False], st
assert abs(st[0][2] - st[0][1] - 65_000) < 50, st[0]
assert r.stretches([x for x in app() if x[1] < 3]) == []
bad = dict(late=97.0, three=90.0, fps=31.0)
off = [s(True, **bad), s(False), s(True, **bad), s(False)]
on = [s(True, moved=1), s(False), s(True, moved=1), s(False)]
def v(change=None, which=on, base=off):
    t = copy.deepcopy(which)
    for i, k in (change or {}).items():
        t[i].update(k)
    return r.judge(base, t)[0]
assert v() == 'GO', r.judge(off, on)
assert v(which=off) == 'NO-GO'
assert v({0: dict(late=20.0)}) == 'NOT RESOLVED' and v({0: dict(moved=0)}) == 'NOT RESOLVED' and v({2: dict(moved=0)}) == 'GO'
assert v({0: dict(three=60.0)}) == 'NOT RESOLVED' and v({0: dict(three=60.0, late=30.0)}) == 'NO-GO'      # 3X with the images in time: another cause
late = [s(True, late=100.0), s(False), s(True, late=100.0), s(False)]                                      # round 20261217-0517: the late half alone
assert v(base=late) == 'CAN STAY' and v(base=late, which=late) == 'NO-GO' and v({0: dict(three=8.0)}, base=late) == 'NOT RESOLVED'
good = [s(True), s(False), s(True), s(False)]                                                              # off without the fault: harm is judged all the same
assert v(base=good) == 'CAN STAY' and v({0: dict(moved=0)}, base=good) == 'CAN STAY'
assert v({0: dict(late=9.0)}, base=good) == 'NO-GO' and v({0: dict(latency=52.0)}, base=good) == 'NO-GO' and v({0: dict(latency=46.0)}, base=good) == 'NO-GO'
assert v({0: dict(latency=45.0)}, base=good) == 'CAN STAY' and v({2: dict(fps=43.0)}, base=good) == 'NO-GO'
assert v({1: dict(fps=43.0)}) == 'NO-GO' and v({3: dict(latency=46.0)}) == 'NO-GO' and v({3: dict(back=5)}) == 'NO-GO' and v({1: dict(late=5.0)}) == 'NO-GO'
assert v({1: dict(holds=20.0)}) == 'NO-GO' and v({0: dict(moved=9)}) == 'NO-GO' and v({3: dict(latency=None)}) == 'NOT RESOLVED'
assert v({2: dict(holds=1.0)}) == 'INVALID' and v({0: dict(without=0.0)}) == 'INVALID' and v({2: dict(without=0.0)}) == 'GO' and v({0: dict(own=18.0), 2: dict(own=18.0)}) == 'INVALID'
assert v({0: dict(lost=3)}) == 'INVALID' and r.judge(off[:2], on)[0] == 'INVALID'
import tempfile
with tempfile.TemporaryDirectory() as d:        # no start at all: NO DATA, and not exit code 0
    assert r.main(['--run', d]) == 3
print('test_readout_panels: passed')
