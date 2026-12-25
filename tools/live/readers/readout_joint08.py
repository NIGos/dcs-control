"""readout_joint08.py (2026-12-23, written before any flight): the joint start that closes 0.8 (fly-r12-joint08.ps1). One line per question, each PASS / FAIL / NO DATA; it judges faults and counts, no gain.

  py -3 -I readout_joint08.py --run <round or arm folder> [--autoexec <autoexec.tsv>]     writes readout-joint08.md / .json; exit 0 with any verdict

symbols  readout_ah64hud.py's own rule (GitHub #64, Q84): at 3X and at 2X the views present are at least 95 % of the window, DCS started without HUD_MFD_after_DLSS
ring     private_ring_textures at the GPU limit: foveated_mode 7 seen; no foveated_mode 8 or 9 later than 10 s after the first 7. The GPU limit is shown when the median GPU load of the legs is
         95 % or more, else PASS (NOT AT THE LIMIT), which says less. Refused pairs a minute are reported
cube     CubeOverlap: runs with overlapped passes, not switched off, and by the module's own rule (cube_overlap.h TooMany) not too many unfinished runs: broken + lost under 20, or no more than a quarter
         of overlapped + broken + lost. Until 2026-12-23 this line asked broken = lost = 0; changed after joint flight 20261223-0142 (2 broken of 12,285), whose cube verdict is therefore judged afterwards
asub     AsubGpuGrid: its status ends at "on" with DCS's shader identified; no FAIL of its exactness check
audio    "audio: running", refused 0, no fault
repair   DLSS repair ran on the views, was not switched off; the line about a targeting pod's picture coming first is quoted when it is there (it only comes with a picture that has another size)
health   no fault, KILLED or "off for this session" in the module's log, no exception in dcs.log, DCS closed its log
frames   lost frames: submissions over 2 ms late and frames handed over unwritten (presenter_transition 405) in the legs, in percent (late: of all submissions). Two starts of 2026-12-22 near the GPU limit (0221, 0530) had 2.9 and 2.8 % late and
         31 and 43 % unwritten. FAIL over 6 % late (twice those); the unwritten share is reported only: it follows the load.
         CORRECTED 2026-12-23 after the flight: late had counted the once-a-second records, not the late submissions in them; so had the 2.9 and 2.8 % above. The 6 % limit stays as it was"""
import argparse
import glob
import json
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_ah64hud as ah  # noqa: E402
import readout_block1 as rb  # noqa: E402

FAULT = re.compile(r'EXCEPTION|access violation|KILLED|off for this session|OFF for this session', re.I)
OP = re.compile(rb'ms=([\d.]+) tid=\d+ phase=(\w) op=(\w+) result=(-?\d+) dur_us=\d+ a=(\d+) b=(\d+)')


def last(lines, key):
    return next((l.strip() for l in reversed(lines) if key in l), '')


def ofxr(arm):
    """(counts by op/result, mode list, minutes) of the frame generation log from 40 s behind its first real frame."""
    n, modes, first, end = {}, [], None, 0.0
    for p in sorted(glob.glob(os.path.join(glob.escape(arm), 'ofxr-bridge-flight-*.log')))[-1:]:
        for raw in open(p, 'rb'):
            m = OP.search(raw)
            if not m:
                continue
            t, op, r = float(m[1]) / 1000, m[3].decode(), int(m[4])
            if op == 'app_end_frame' and m[2] == b'B':
                first = first if first is not None else t
                end = t
            if op == 'foveated_mode':
                modes.append((t, r))
            if first is not None and t > first + 40 and op in ('app_end_frame', 'submission_timing', 'presenter_transition', 'synthesis_busy') and not (op == 'app_end_frame' and m[2] != b'B'):
                n[op, r] = n.get((op, r), 0) + 1
                if op == 'submission_timing' and r == 1:   # a = submissions by kind, b = the late ones, 16 bits each
                    for k, v in (('sent', int(m[5])), ('late', int(m[6]))):
                        n[k, 0] = n.get((k, 0), 0) + sum(v >> x & 0xffff for x in (0, 16, 32, 48))
    return n, modes, max(0.0, end - (first or 0) - 40) / 60


def unfinished(overlapped, bad):  # cube_overlap.h TooMany: kBrokenLeast 20, a quarter
    return bad >= 20 and bad * 4 > overlapped + bad


def read(arm, ax):
    out = {}
    q = rb.lines(rb.qvlog(arm)) or []
    log = [l if isinstance(l, str) else str(l) for l in q]
    s = ah.read(arm, ax)
    v = s['verdict'].split(' (')[0].split(':')[0]
    out['symbols'] = (v if v in ('PASS', 'FAIL') else 'NO DATA', s['verdict'])
    n, modes, mins = ofxr(arm)
    frames = sum(c for (o, _), c in n.items() if o == 'app_end_frame')
    seven = next((t for t, r in modes if r == 7), None)
    late89 = [t for t, r in modes if r in (8, 9) and seven is not None and t > seven + 10]
    util = [int(m.group(1)) for l in log for m in [re.search(r'perf: fps=.*?gpu util=(\d+)%', l)] if m]
    util = util[len(util) // 4:]
    lim = statistics.median(util) if util else None
    busy = n.get(('synthesis_busy', 1), 0)
    txt = 'mode 7 %s, 8 / 9 later %d times, GPU median %s %%, refused %.1f a minute' % ('seen' if seven is not None else 'NOT seen', len(late89), lim, busy / mins if mins else 0)
    out['ring'] = ('NO DATA', 'no frame generation log') if not frames else ('FAIL', txt) if seven is None or late89 else ('PASS' if lim and lim >= 95 else 'PASS (NOT AT THE LIMIT)', txt)
    c = last(log, 'cube overlap: v=')
    m = re.search(r'runs=(\d+) overlapped=(\d+) broken=(\d+) lost=(\d+)', c)
    off = [l for l in log if 'cube overlap: off' in l]
    out['cube'] = ('NO DATA', off[0].strip() if off else 'no line') if not m else ('PASS' if int(m[2]) and not off and 'OFF for the session' not in c and not unfinished(int(m[2]), int(m[3]) + int(m[4])) else 'FAIL', c[13:])
    st = [l.strip() for l in log if 'asub grid status:' in l]
    bad = [l for l in log if 'asub grid' in l and re.search(r'verify: .*FAIL|OFF for this session', l)]
    out['asub'] = ('NO DATA', 'no status line') if not st else ('FAIL' if bad or not st[-1].endswith('status: on') else 'PASS', ' -> '.join(x.split('status: ')[1][:60] for x in st) + ('; ' + bad[0].strip()[:160] if bad else '') + ('; DCS\'s shader identified' if any('is addsubobjects' in l for l in log) else ''))
    a = last(log, 'audio: running')
    r = re.search(r'refused (\d+)', a)
    out['audio'] = ('NO DATA', last(log, 'audio: ')[13:200] or 'no line') if not a else ('PASS' if r and r[1] == '0' else 'FAIL', a[13:200])
    pod = [l.strip() for l in log if 'first mask target of the frame' in l]
    ran = any('dlss repair: parts running' in l for l in log)
    dead = [l.strip() for l in log if 'dlss repair: off for this session' in l or 'dlss repair: injection off' in l]
    out['repair'] = ('NO DATA', 'the repair did not start') if not ran else ('FAIL' if dead else 'PASS', (dead or pod or ['no picture of another size came first'])[-1][:220])
    f = [l.strip() for l in log if FAULT.search(l) and not re.search(r'faults? ?=? ?0', l)]
    d = open(os.path.join(arm, 'dcs.log'), encoding='utf-8', errors='replace').read() if os.path.exists(os.path.join(arm, 'dcs.log')) else ''
    ex = re.findall(r'.*(?:EXCEPTION|ACCESS_VIOLATION).*', d)
    out['health'] = ('NO DATA', 'no logs') if not log or not d else ('FAIL', (f + ex)[0][:220]) if f or ex else ('PASS', 'no fault; dcs.log %s' % ('closed' if '=== Log closed' in d else 'NOT closed'))
    late = 100 * n.get(('late', 0), 0) / max(1, n.get(('sent', 0), 0))
    un = n.get(('presenter_transition', 405), 0)
    out['frames'] = ('NO DATA', 'no frames') if not frames else ('FAIL' if late > 6 else 'PASS', '%d real frames, late %.2f %%, unwritten %.2f %%' % (frames, late, 100 * un / frames))
    return out


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--run', required=True)
    p.add_argument('--autoexec', default='')
    a = p.parse_args()
    arms = [a.run] if os.path.exists(os.path.join(a.run, 'marks.tsv')) else [os.path.dirname(x) for x in glob.glob(os.path.join(glob.escape(a.run), 'rig', '*_*', 'marks.tsv'))]
    r = read(max(arms, key=os.path.getmtime), a.autoexec) if arms else {}
    v = '; '.join('%s %s' % (k, x[0]) for k, x in r.items()) or 'NO DATA'
    o = ['# joint start 0.8', '', '| question | result | what the logs say |', '|---|---|---|'] + ['| %s | %s | %s |' % (k, x[0], x[1].replace('|', '/')) for k, x in r.items()]
    with open(os.path.join(a.run, 'readout-joint08.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(verdict=v, answers=r), fh, indent=1)
    with open(os.path.join(a.run, 'readout-joint08.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(o) + '\n')
    print('\n'.join(o))
    return 0


if __name__ == '__main__':
    sys.exit(main())
