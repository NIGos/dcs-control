"""Tests of readout_holdalone.py on written logs: py -3 -I test_readout_holdalone.py. No flight needed."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_holdalone as ro  # noqa: E402
import readout_starthold as sh  # noqa: E402
import test_readout_starthold as ts  # noqa: E402


def log(name, **kw):
    """test_readout_starthold's start up to its part A, with this scene's blocks; kw as there."""
    own, sh.PLAN_A = sh.PLAN_A, ro.PLANS[name]
    try:
        return ts.log(**{'block_s': 11.0, 'busy': False, **(dict(period=22.22 - 0.04, slow_every=0, every=(10 ** 9, 10 ** 9)) if name == 'air' else {}), 'upto': 3 + len(sh.runs(sh.PLAN_A)) + 2, **kw})
    finally:
        sh.PLAN_A = own


def test_go_in_both_scenes():
    for name, n in (('ramp', 24), ('air', 8)):
        ev = log(name)
        v, why, tab, d, way = ro.scene(ev, name)
        assert v == 'GO' and len(tab) == n and way == 'one', (name, v, why)
        # at 45 a second the log's own grid of display times slips against the frames: a refresh more or less in a block
        assert abs(d['pose'][0] + 5) < (0.3 if name == 'ramp' else 1.5) and abs(d['step'][0]) < 0.1, d
        assert len(ro.show(tab, d)) > n and (name != 'air' or tab[0]['gap2'] == 100 and d['late'][0] == 0), tab[0]
        assert abs(tab[0]['horizon'] + tab[0]['lag'] - tab[0]['pose']) < 1e-9 and abs(sum(tab[0][g] for g in ro.GAPS) - 100) < 1e-6
        other = 'air' if name == 'ramp' else 'ramp'
        assert ro.scene(ev, other)[0] == 'INVALID'                                   # the other scene's plan


def test_no_gain_and_harm():
    assert ro.scene(log('ramp', younger=0.0), 'ramp')[0] == 'KILL'
    v, why, *_ = ro.scene(log('ramp', late_on=8), 'ramp')
    assert v == 'KILL' and 'late' in why[0], (v, why)
    v, why, *_ = ro.scene(log('ramp', period_on=1.0), 'ramp')
    assert v == 'KILL' and 'period' in why[0], (v, why)


def test_invalid():
    for kw, word in ((dict(busy=True, upto=None), 'no figures'), (dict(stuck=True), 'held with the key at 0'), (dict(short=True), 'came back'), (dict(held=0.2), 'held with the key at 1')):
        v, why, *_ = ro.scene(log('air', **kw), 'air')
        assert v == 'INVALID' and (word in ' '.join(why) or word == 'no figures'), (kw, v, why)
    ev = log('air')
    assert ro.scene(ev, 'air', ('FAIL', 'forced'))[0] == 'INVALID' and ro.scene(ev, 'air', stopped='gate: x')[0] == 'INVALID'
    busy = ev + [(ev[-1][0] + 1, 'I', 'live_settings', sh.BUSY, 2000, 0, 0, 0)]
    assert 'the busy wait was on' in ro.scene(busy, 'air')[1]


def test_not_the_start_that_was_planned():
    for name, kw, word in (('ramp', dict(period=22.2), 'not the scene'), ('air', dict(period=25.0), 'not the scene'), ('ramp', dict(block_s=12.8), 'stretch 1 took'), ('ramp', dict(lose=(12, 12)), 'without a pose')):
        v, why, *_ = ro.scene(log(name, **kw), name)
        assert v == 'INVALID' and any(word in x for x in why), (name, kw, v, why)
    long = ro.scene(log('ramp', block_s=12.2), 'ramp')                              # two blocks 2.4 s long together, each inside its 1.5 s
    assert long[0] == 'GO', long[:2]
    ev = log('ramp', every=(10 ** 9, 10 ** 9), held=0.5)
    assert not any('gate' in x for x in ro.scene(ev, 'ramp')[1])


def test_rules_of_a_scene():
    z = dict(pose=90.0, period=25.5, late=27.0, refused=1.5, step=6.5, missing=0.0)
    def d(**kw):
        return ro.decide(ro.differences([(dict(z, **{k: z[k] + v + 0.01 * i for k, v in kw.items()}), z) for i in range(12)]))
    assert d(pose=-4)[0] == 'GO' and d(pose=-1)[0] == 'KILL' and d(pose=-1.97)[0] == 'KILL'
    for k, lim in ro.LIMITS.items():
        assert d(pose=-4, **{k: lim - 0.1})[0] == 'GO' and d(pose=-4, **{k: lim + 0.2})[0] == ('NOT RESOLVED' if k == 'refused' else 'KILL'), k
    assert d(pose=-4, refused=1.2)[0] == 'KILL'
    lost = [(dict(z, pose=86.0, missing=25.0), dict(z, missing=25.0)) for _ in range(12)]       # each missing frame against it: 5.6 ms
    assert ro.decide(ro.differences(lost)) [0] == 'NOT RESOLVED'


def test_both_together():
    t = ro.together
    assert t(dict(ramp='GO', air='GO')) == 'GO' and t(dict(ramp='GO')) == 'INVALID' and t(dict(ramp='GO', air='NOT RESOLVED')) == 'NOT RESOLVED'
    assert t(dict(ramp='KILL')) == 'KILL' and t(dict(ramp='INVALID', air='KILL')) == 'KILL'


def test_steps():
    assert ro.steps([10, 18, None, 18, 10, 10]) == (8 + 8 + 0) / 3 and ro.steps([1.0, None]) is None


def test_the_gate_asks_no_refusals():
    ev = log('air', every=(10 ** 9, 10 ** 9))
    assert any(b.endswith(ro.NO_REFUSALS) for b in sh.gate(ev[:_after_try(ev)])[0])
    assert ro.gate(ev[:_after_try(ev)])[0] == []
    ev = log('air', held=0.2)
    assert ro.gate(ev[:_after_try(ev)])[0]


def _after_try(ev):
    return [i for i, e in enumerate(ev) if e[2] == 'live_settings' and e[3] == sh.HOLD][1] + 1


if __name__ == '__main__':
    for name, f in list(globals().items()):
        if name.startswith('test_'):
            f()
            print('ok', name)
