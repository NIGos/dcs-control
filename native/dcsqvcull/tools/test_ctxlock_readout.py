"""Test of ctxlock_readout.py on synthetic payload logs (the line format of ctx_lock_wait.h Tick). Read only.
Usage: py -3 -I test_ctxlock_readout.py"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ctxlock_readout as r  # noqa: E402

fails = 0


def check(ok, what):
    global fails
    fails += 0 if ok else 1
    print(('PASS ' if ok else 'FAIL ') + what)


MEAS = ('10:00:00.000 ctx lock: MEASURING: render thread tid 4242 (9000000 acquisitions/s of the context lock '
        '000001F0; next thread 120/s; payload\'s render thread 4242 (same)); protection on; lockid=mt; pair timer '
        'overhead 30 cycles removed')


def summary(acq=350000.0, pair=12.0, w=0.0, w1=0.0, w2=0.0, prot='on', frames=900, samples=3000, rt=4242):
    return ('10:00:10.000 ctx lock: period 10.0 s, %d frames, protection %s, rt tid %d; context lock: rt acquisitions '
            '%.0f/frame, try fails 0.00/frame, pair %.1f ns (p90 %.1f, %d samples), rt waits %.4f ms/frame (0.10/frame, '
            'max 250.0 us, owner gone 0.00/frame); other d3d11 critical sections: rt waits %.4f ms/frame (0.00/frame); '
            'd3d11 srw locks: rt waits %.4f ms/frame (0.00/frame); foreign holds 0.0100 ms/frame (0.10/frame); table '
            'full 0' % (frames, prot, rt, acq, pair, pair * 1.5, samples, w, w1, w2))


def owner(mod, w, start='ucrtbase.dll', hold=0.01):
    return ('10:00:10.001 ctx lock: owner tid 77 mods %s,-,- start %s: context lock rt waits %.4f ms/frame 0.10/frame, '
            'other locks 0.0000 ms/frame 0.00/frame, holds %.4f ms/frame 0.10/frame' % (mod, start, w, hold))


def log(lines):
    return '\n'.join(lines)


# 1. the lock cost of a protected frame: 350k x 12 ns = 4.2 ms -> STEP 2
o = r.readout(log([MEAS] + [summary() for _ in range(10)]))
check(o['verdict'] == 'STEP 2' and abs(o['median_lockcost_ms'] - 4.2) < 1e-6, 'lock cost 4.2 ms/frame -> STEP 2 (%s)' % o['verdict'])
check(o['valid_lines'] == 8, 'two warm-up lines dropped (%d valid)' % o['valid_lines'])

# 2. tiny everything -> NO-GO (p90 below 0.3)
o = r.readout(log([MEAS] + [summary(acq=150000, pair=1.0, w=0.01) for _ in range(10)]))
check(o['verdict'] == 'NO-GO', '0.15 + 0.01 ms/frame -> NO-GO (%s)' % o['verdict'])

# 3. waits alone above the threshold -> STEP 2, attributed to OFXR (ours) vs DCS
lines = [MEAS]
for _ in range(10):
    lines += [summary(acq=150000, pair=0.5, w=0.5), owner('XR_APILAYER_XRFrameBridge_diagnostic.dll', 0.4),
              owner('edCore.dll', 0.1)]
o = r.readout(log(lines))
check(o['verdict'] == 'STEP 2', 'waits 0.5 ms/frame -> STEP 2 (%s)' % o['verdict'])
check(abs(o['median_wait_by_holder_ms']['ours'] - 0.4) < 1e-6 and abs(o['median_wait_by_holder_ms']['dcs'] - 0.1) < 1e-6,
      'waits split ours 0.4 / dcs 0.1 (%s)' % o['median_wait_by_holder_ms'])

# 4. spread: median below, p90 above -> NOT RESOLVED (spread)
lines = [MEAS, summary(), summary()] + [summary(acq=150000, pair=1.0) for _ in range(6)] + \
        [summary(acq=150000, pair=1.0, w=0.6) for _ in range(3)]
o = r.readout(log(lines))
check(o['verdict'] == 'NOT RESOLVED (spread)', 'median 0.15, p90 0.75 -> NOT RESOLVED (spread) (%s)' % o['verdict'])

# 5. too few lines, no MEASURING, too few acquisitions, protection off
o = r.readout(log([MEAS] + [summary() for _ in range(5)]))
check(o['verdict'] == 'NOT RESOLVED (instrument)', '3 valid lines -> NOT RESOLVED (instrument) (%s)' % o['verdict'])
o = r.readout(log([summary() for _ in range(12)]))
check(o['verdict'] == 'NOT RESOLVED (instrument)', 'no MEASURING line -> NOT RESOLVED (instrument) (%s)' % o['verdict'])
o = r.readout(log([MEAS] + [summary(acq=20000, pair=1.0) for _ in range(12)]))
check(o['verdict'] == 'NOT RESOLVED (instrument)', '20k acquisitions/frame -> NOT RESOLVED (instrument), never NO-GO (%s)'
      % o['verdict'])
o = r.readout(log([MEAS] + [summary(prot='off', acq=0) for _ in range(12)]))
check(o['verdict'] == 'NOT RESOLVED (regime)', 'protection off -> NOT RESOLVED (regime) (%s)' % o['verdict'])
o = r.readout(log([MEAS] + [summary() for _ in range(9)] + [summary(prot='off', acq=0) for _ in range(3)]))
check(o['verdict'] == 'NOT RESOLVED (regime)', 'protection off on 3 of 10 framed lines -> NOT RESOLVED (regime) (%s)'
      % o['verdict'])

# 6. map / loading lines (frames < 100) are not counted
o = r.readout(log([MEAS] + [summary() for _ in range(8)] + [summary(frames=0, acq=0) for _ in range(5)]))
check(o['valid_lines'] == 6 and o['verdict'] == 'STEP 2', 'frames < 100 dropped (%d valid, %s)' % (o['valid_lines'], o['verdict']))

# 7. classification
check(r.classify('CheekyFoveatedDLSSRuntime.dll') == 'ours' and r.classify('DcsQvCullPayload.dll') == 'ours'
      and r.classify('XR_APILAYER_MBUCCHIA_quad_views_foveated.dll') == 'ours', 'our layers classified ours')
check(r.classify('DCS.exe') == 'dcs' and r.classify('Visualizer.dll') == 'dcs' and r.classify('edCore.dll') == 'dcs',
      'DCS modules classified dcs')
check(r.classify('LibPVRClient64.dll') == 'runtime' and r.classify('vrclient_x64.dll') == 'runtime', 'runtimes classified')
check(r.classify('-') == 'other' and r.classify('ucrtbase.dll') == 'other', 'unknown -> other')
check(r.holder_class({'m0': '-', 'm1': '-', 'm2': '-', 'start': 'DCS.exe'}) == 'dcs', 'start module used when no caller')

print('%s ctxlock readout tests' % ('FAIL' if fails else 'PASS'))
sys.exit(1 if fails else 0)
