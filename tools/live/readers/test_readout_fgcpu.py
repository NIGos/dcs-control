"""Tests of readout_fgcpu.py: py -3 -I test_readout_fgcpu.py. No capture needed."""
import os
import sys
import types

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_fgcpu as ro  # noqa: E402

module = lambda f: f.split('!')[0].split('+0x')[0].lower()


def line(ms, op, result=0, a=0, phase='I'):
    return f'seq=1 ms={ms:.3f} tid=7 phase={phase} op={op} result={result} dur_us=0 a={a} b=0 c=0'


def test_rates():
    out = []
    for t0, t1, mode, step in ((0, 60000, 3, 25.0), (60000, 120000, 1, 22.0), (120000, 125000, 2, 22.0), (125000, 185000, 3, 25.0)):
        out.append(line(t0, 'adaptive_switch', 228, mode))
        t = t0
        while t < t1:
            out.append(line(t, 'app_end_frame', phase='B'))
            t += step
    r = ro.rates(out)
    assert [m for m, _ in r] == ['x2', 'nat', 'nat', 'x2'] and abs(r[0][1] - 40) < 0.2 and abs(r[1][1] - 45.45) < 0.2, r


def test_groups():
    s = [types.SimpleNamespace(frames=f) for f in (
        ['nvwgf2umx.dll+0x1', 'XR_APILAYER_XRFrameBridge.dll+0x2', 'visualizer.dll+0x3'], ['ntoskrnl.exe!Ki', 'active_60579000.dll+0x2', 'dcs.exe+0x1'],
        ['nvwgf2umx.dll+0x1', 'd3d11.dll+0x2', 'visualizer.dll+0x3'], ['nvwgf2umx.dll+0x1', 'd3d11.dll+0x2'])]
    g, f = ro.shares(s, 20.0, module)
    assert g == {'layer': 5.0, 'ours': 5.0, 'dcs/nvwgf2umx.dll': 10.0}, g
    assert f == {'ntoskrnl.exe!Ki': 5.0, 'nvwgf2umx.dll+0x1': 10.0}, f


def test_render_thread():
    s = lambda tid, *f: types.SimpleNamespace(tid=tid, frames=list(f))
    ofxr, vis = 'XR_APILAYER_XRFrameBridge.dll+0x2', 'Visualizer.dll+0x3'
    busy = [s(1, ofxr)] * 50 + [s(1, 'nvwgf2umx.dll+0x1')] * 50 + [s(2, ofxr, vis)] * 5 + [s(3, vis)] * 90
    assert ro.render_thread(busy, module) == 2 and ro.render_thread(busy[:100], module) is None


def test_verdict():
    total = dict(x2a=23.3, nat1=21.5, nat2=21.6, x2b=23.2)
    g = ro.compare(dict(x2a={'layer': 1.2, 'dcs/nvwgf2umx.dll': 6.6}, x2b={'layer': 1.1, 'dcs/nvwgf2umx.dll': 6.5},
                        nat1={'layer': 0.1, 'dcs/nvwgf2umx.dll': 6.0}, nat2={'layer': 0.1, 'dcs/nvwgf2umx.dll': 6.1}))
    assert g[0][0] == 'layer' and ro.named(g[0]) and ro.named(g[1]), g
    st, text = ro.verdict(total, g)
    assert st == 'REPORT' and 'answered' in text and 'not answered' not in text, text
    assert 'not answered' in ro.verdict(total, g[:1])[1]
    assert not ro.named(('x', 1, 0.8, 0.2, 0.3)) and not ro.named(('x', 1, 1.5, -0.5, 0.0))
    assert ro.verdict(dict(total, x2b=24.5), g)[0] == 'INVALID'


def test_bad_folder():
    assert ro.main(['--arm', os.path.join(os.path.dirname(__file__), 'no such folder')]) == 2
    assert ro.main(['--run', os.path.join(os.path.dirname(__file__), 'no such folder')]) == 2


if __name__ == '__main__':
    for name, fn in list(globals().items()):
        if name.startswith('test_'):
            fn()
            print('ok', name)
