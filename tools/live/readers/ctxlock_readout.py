"""Verdict of a [D3D] CtxLockWait flight (b.1 step 1, the in-frame context-lock probe of ctx_lock_wait.h). Read only.

Usage:
  py -3 -I ctxlock_readout.py <DcsQvCull.log | folder holding it> [--skip 2] [--bench-ns 1.5] [--json out.json]

Pre-registered (2026-12-11, before any flight; change only with a new date and the reason):

Flight. One DCS start with CtxLockWait=1, frame generation ON in the pilot's regime (OFXR on, which is what turns
d3d11's multithread protection on), the heavy scene (F-4E Germany ramp, F1), >= 150 s after "ctx lock: MEASURING".
Nothing else measure-only on (no SubmitThread: its proxy changes the regime). FG off is not a control: with protection
off DCS's calls do not take the lock and the probe has nothing to time.

Lines. The payload writes one summary line per 10 s:
  ctx lock: period P s, F frames, protection on|off|?, rt tid T; context lock: rt acquisitions A/frame, try fails
  X/frame, pair PAIR ns (p90 Q, N samples), rt waits W ms/frame (n/frame, max M us, owner gone G/frame); other d3d11
  critical sections: rt waits W1 ms/frame (n1/frame); d3d11 srw locks: rt waits W2 ms/frame (n2/frame); foreign holds
  H ms/frame (h/frame); table full K
followed by "ctx lock: owner tid .. mods a,b,c start s: context lock rt waits w ms/frame .., other locks w1 ms/frame
.., holds h ms/frame .." for each thread that held the lock or made the render thread wait in that period.
The first --skip (2) summary lines after MEASURING are warm-up and are dropped; lines with F < 100 (map, loading) too.

A line is valid when: protection on, rt tid > 0, A >= 1000/frame, N >= 20.

Per valid line (ms per frame):
  wait     = W + W1 + W2                       the render thread's measured waits on d3d11's locks
  lockcost = A x PAIR x 1e-6                   the lock's own acquire + release on every protected call (uncontended)
  L        = wait + lockcost                   what the context lock costs the render thread in the frame
lockcost is a lower bound of what protection costs per call (d3d11's locking layer adds its own work around the
section; the bench put the whole difference at ~9 ns per call). L is the quantity b.1 can act on: the biased lock
removes lockcost almost entirely (its owner side is two plain stores and a load: --bench-ns, the PLAN 3.4 gate) and
leaves the waits caused by other threads' holds where they are. The step-1 rule in the plan ("wait < 0.3 ms/frame
closes it") is applied to L, not to the contended waits alone: closing b.1 on contention while the uncontended cost
per call is what the bench measured would close it on the wrong quantity (a NO-GO needs evidence on the quantity the
lever acts on).

Waits by holder (owner lines, grouped by the first caller module, else the thread's start module):
  ours     OFXR (XR_APILAYER_XRFrameBridge*), Cheeky (Cheeky*), Quad Views (*quad_views*), this payload (DcsQvCull*),
           pupil shift (*pupil_shift*)
  runtime  the OpenXR runtime (Pimax / PVR / pi_*, SteamVR vrclient / openvr, VirtualDesktop, LibOVR)
  dcs      DCS.exe and DCS's own modules (edCore, Visualizer, dx11backend, World, NGModel, edterrain*, Scene, ...)
  other    anything else, "-" (never sampled) included
Reported as medians over valid lines; they explain L, they do not change the verdict.

Verdict (on the valid lines):
  NOT RESOLVED (instrument)  fewer than 6 valid lines; or no "ctx lock: MEASURING ... lockid=mt" line; or a median A
                             below 100000/frame (DCS makes 300-430k context calls per frame: fewer acquisitions means
                             the calls do not take the section through d3d11's import slot and lockcost would be
                             under-counted, so a low L proves nothing)
  NOT RESOLVED (regime)      protection off or "?" on more than 10 % of the summary lines with F >= 100
  NO-GO                      p90 of L < 0.3 ms/frame: b.1 closes with evidence (the lock costs the render thread less
                             than the smallest lever we ship separately)
  STEP 2                     median of L >= 0.3 ms/frame: build the biased lock (biased_lock.h integration plan) and
                             its A/B flight (reopen PLAN 3.3 design)
  NOT RESOLVED (spread)      otherwise (median below 0.3, p90 above): a longer flight, same rules
Also printed: the removable estimate, median of (lockcost - A x --bench-ns x 1e-6) + the waits whose holder is "ours"
and that the biased lock would shorten (reported only: holds are not shortened by the lock itself).
Exit code: 0 NO-GO or STEP 2, 2 NOT RESOLVED, 3 no input.
"""
import argparse
import json
import os
import re
import statistics
import sys

SUMMARY_RE = re.compile(
    r'ctx lock: period (?P<P>[\d.]+) s, (?P<F>\d+) frames, protection (?P<prot>on|off|\?), rt tid (?P<T>\d+); '
    r'context lock: rt acquisitions (?P<A>[\d.]+)/frame, try fails (?P<X>[\d.]+)/frame, pair (?P<PAIR>[\d.]+) ns '
    r'\(p90 (?P<Q>[\d.]+), (?P<N>\d+) samples\), rt waits (?P<W>[\d.]+) ms/frame \((?P<n>[\d.]+)/frame, max '
    r'(?P<M>[\d.]+) us, owner gone (?P<G>[\d.]+)/frame\); other d3d11 critical sections: rt waits (?P<W1>[\d.]+) '
    r'ms/frame \((?P<n1>[\d.]+)/frame\); d3d11 srw locks: rt waits (?P<W2>[\d.]+) ms/frame \((?P<n2>[\d.]+)/frame\); '
    r'foreign holds (?P<H>[\d.]+) ms/frame \((?P<h>[\d.]+)/frame\); table full (?P<K>\d+)')
OWNER_RE = re.compile(
    r'ctx lock: owner tid (?P<tid>\d+) mods (?P<m0>[^,]+),(?P<m1>[^,]+),(?P<m2>\S+) start (?P<start>\S+): context lock '
    r'rt waits (?P<w>[\d.]+) ms/frame (?P<wn>[\d.]+)/frame, other locks (?P<w1>[\d.]+) ms/frame (?P<w1n>[\d.]+)/frame, '
    r'holds (?P<hold>[\d.]+) ms/frame (?P<holdn>[\d.]+)/frame')
MEASURING_RE = re.compile(r'ctx lock: MEASURING: .*lockid=mt')

THRESHOLD_MS = 0.3
MIN_LINES = 6
MIN_ACQ_MEDIAN = 100000
CLASSES = ('ours', 'runtime', 'dcs', 'other')
OURS = (r'^xr_apilayer_xrframebridge', r'^cheeky', r'quad_views', r'^dcsqvcull', r'pupil_shift')
RUNTIME = (r'pimax', r'^pvr', r'^libpvr', r'^pi_', r'vrclient', r'openvr', r'virtualdesktop', r'libovr', r'openxr_runtime')
DCS = (r'^dcs\.exe$', r'^edcore', r'^visualizer', r'^dx11backend', r'^world', r'^ngmodel', r'^edterrain', r'^scene',
       r'^effects', r'^edobjects', r'^renderer', r'^edsound', r'^lua', r'^cockpit', r'^weapons', r'^ed[a-z]')


def classify(name):
    n = (name or '-').lower()
    if n in ('-', '?'):
        return 'other'
    for cls, pats in (('ours', OURS), ('runtime', RUNTIME), ('dcs', DCS)):
        if any(re.search(p, n) for p in pats):
            return cls
    return 'other'


def holder_class(owner):
    for k in ('m0', 'm1', 'm2'):
        if owner[k] not in ('-', '?'):
            return classify(owner[k])
    return classify(owner['start'])


def find_log(path):
    if os.path.isdir(path):
        for root, _, names in os.walk(path):
            for n in sorted(names):
                if n.lower().startswith('dcsqvcull') and n.lower().endswith('.log'):
                    return os.path.join(root, n)
        return None
    return path if os.path.isfile(path) else None


def parse(text, skip=2):
    """Summary lines after MEASURING (warm-up dropped), each with its owner lines."""
    measuring = False
    seen = 0
    lines = []
    for raw in text.splitlines():
        if MEASURING_RE.search(raw):
            measuring = True
            seen = 0
            continue
        m = SUMMARY_RE.search(raw)
        if m:
            if not measuring:
                continue
            seen += 1
            if seen <= skip:
                lines.append(None)   # placeholder: owner lines that follow are dropped too
                continue
            d = {k: (float(v) if k != 'prot' else v) for k, v in m.groupdict().items()}
            d['owners'] = []
            lines.append(d)
            continue
        o = OWNER_RE.search(raw)
        if o and lines and lines[-1] is not None:
            od = o.groupdict()
            for k in ('w', 'wn', 'w1', 'w1n', 'hold', 'holdn'):
                od[k] = float(od[k])
            lines[-1]['owners'].append(od)
    return measuring, [d for d in lines if d is not None]


def pct(values, p):
    v = sorted(values)
    if not v:
        return float('nan')
    k = (len(v) - 1) * p
    lo = int(k)
    hi = min(lo + 1, len(v) - 1)
    return v[lo] + (v[hi] - v[lo]) * (k - lo)


def readout(text, skip=2, bench_ns=1.5):
    measuring, lines = parse(text, skip)
    framed = [d for d in lines if d['F'] >= 100]
    valid = [d for d in framed if d['prot'] == 'on' and d['T'] > 0 and d['A'] >= 1000 and d['N'] >= 20]
    out = {'summary_lines': len(lines), 'framed_lines': len(framed), 'valid_lines': len(valid), 'measuring': measuring}
    for d in valid:
        d['wait'] = d['W'] + d['W1'] + d['W2']
        d['lockcost'] = d['A'] * d['PAIR'] * 1e-6
        d['L'] = d['wait'] + d['lockcost']
        by = {c: 0.0 for c in CLASSES}
        for o in d['owners']:
            by[holder_class(o)] += o['w'] + o['w1']
        d['by'] = by
        d['removable'] = max(0.0, d['lockcost'] - d['A'] * bench_ns * 1e-6)
    if valid:
        out['median_A'] = statistics.median(d['A'] for d in valid)
        out['median_pair_ns'] = statistics.median(d['PAIR'] for d in valid)
        out['median_wait_ms'] = statistics.median(d['wait'] for d in valid)
        out['median_lockcost_ms'] = statistics.median(d['lockcost'] for d in valid)
        out['median_L_ms'] = statistics.median(d['L'] for d in valid)
        out['p90_L_ms'] = pct([d['L'] for d in valid], 0.9)
        out['median_wait_by_holder_ms'] = {c: statistics.median(d['by'][c] for d in valid) for c in CLASSES}
        out['median_holds_ms'] = statistics.median(d['H'] for d in valid)
        out['median_removable_ms'] = statistics.median(d['removable'] for d in valid)
    off = sum(1 for d in framed if d['prot'] != 'on')
    if len(valid) < MIN_LINES or not measuring or (valid and out['median_A'] < MIN_ACQ_MEDIAN):
        why = ('fewer than %d valid lines (%d)' % (MIN_LINES, len(valid)) if len(valid) < MIN_LINES else
               'no MEASURING line with lockid=mt' if not measuring else
               'median acquisitions %.0f/frame < %d: the calls do not take the section through the import slot'
               % (out['median_A'], MIN_ACQ_MEDIAN))
        if framed and off > 0.1 * len(framed) and len(valid) < MIN_LINES:
            out['verdict'] = 'NOT RESOLVED (regime)'
            out['why'] = 'protection off or unknown on %d of %d framed lines (FG off?)' % (off, len(framed))
        else:
            out['verdict'] = 'NOT RESOLVED (instrument)'
            out['why'] = why
        return out
    if framed and off > 0.1 * len(framed):
        out['verdict'] = 'NOT RESOLVED (regime)'
        out['why'] = 'protection off or unknown on %d of %d framed lines (FG off?)' % (off, len(framed))
    elif out['p90_L_ms'] < THRESHOLD_MS:
        out['verdict'] = 'NO-GO'
        out['why'] = 'p90 of the lock cost %.3f ms/frame < %.1f' % (out['p90_L_ms'], THRESHOLD_MS)
    elif out['median_L_ms'] >= THRESHOLD_MS:
        out['verdict'] = 'STEP 2'
        out['why'] = 'median lock cost %.3f ms/frame >= %.1f' % (out['median_L_ms'], THRESHOLD_MS)
    else:
        out['verdict'] = 'NOT RESOLVED (spread)'
        out['why'] = 'median %.3f < %.1f <= p90 %.3f ms/frame' % (out['median_L_ms'], THRESHOLD_MS, out['p90_L_ms'])
    return out


def report(out):
    r = ['ctx lock read-out: **%s** (%s)' % (out['verdict'], out['why']),
         '- lines: %d summary after MEASURING, %d with frames, %d valid' % (out['summary_lines'], out['framed_lines'],
                                                                         out['valid_lines'])]
    if 'median_L_ms' in out:
        r.append('- lock cost L: median %.3f ms/frame, p90 %.3f (waits %.3f + lock cost %.3f = %.0f acquisitions x %.1f ns)'
                 % (out['median_L_ms'], out['p90_L_ms'], out['median_wait_ms'], out['median_lockcost_ms'],
                    out['median_A'], out['median_pair_ns']))
        r.append('- waits by holder (median ms/frame): ' +
                 ', '.join('%s %.4f' % (c, out['median_wait_by_holder_ms'][c]) for c in CLASSES))
        r.append('- other threads hold the lock %.4f ms/frame (median); removable by the biased lock (lock cost minus '
                 'its own owner cost): %.3f ms/frame' % (out['median_holds_ms'], out['median_removable_ms']))
    return '\n'.join(r)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('path')
    ap.add_argument('--skip', type=int, default=2)
    ap.add_argument('--bench-ns', type=float, default=1.5)
    ap.add_argument('--json')
    a = ap.parse_args(argv)
    log = find_log(a.path)
    if not log:
        print('no DcsQvCull log at %s' % a.path)
        return 3
    with open(log, encoding='utf-8', errors='replace') as f:
        out = readout(f.read(), a.skip, a.bench_ns)
    print(report(out))
    if a.json:
        with open(a.json, 'w', encoding='utf-8') as f:
            json.dump(out, f, indent=1)
    return 0 if out['verdict'] in ('NO-GO', 'STEP 2') else 2


if __name__ == '__main__':
    sys.exit(main())
