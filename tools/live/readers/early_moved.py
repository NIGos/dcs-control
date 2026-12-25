r"""early_moved.py (2026-12-17): the gate of fly-r12u-levers.ps1. The rig's 'watchdog' step calls it about a minute after FLY, behind the head turns.
INVALID (exit 3, the rig ends the start) unless Depth boost really widens the camera: in the last counter lines of DcsQvCull.log the overlay
records move ("overlays (cpu) on: replays N moved M", M > 0) and some are drawn at the true eye ("records N: true eye M", M > 0).
  py -3 -I early_moved.py --early --arm <run>\early --item <item> [--arm-name <arm>] [--min-fps N]
Exit 0 OK, 3 ABORT, 4 reader error (no abort)."""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import early  # noqa: E402
import readout_block1 as rb  # noqa: E402


def last(lines, rx):
    v = None
    for ln in lines:
        m = rx.search(ln)
        if m:
            v = int(m.group(1))
    return v


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument('--early', action='store_true')
    ap.add_argument('--arm', required=True)
    ap.add_argument('--item', default='')
    ap.add_argument('--arm-name', default='')
    ap.add_argument('--min-fps', type=float, default=None)
    a, _ = ap.parse_known_args(argv)
    probs, info = early.common(a.arm, a.min_fps, module=True, need_marks=False)
    ls = list(rb.lines(rb.qvlog(a.arm)))
    moved = last(ls, re.compile(r'overlays \(cpu\) on: replays \d+ moved (\d+);'))
    true_eye = last(ls, re.compile(r'overlays \(cpu\) records \d+: true eye (\d+),'))
    scale = [m.group(1) for m in (re.search(r'cockpit ipd: frames .* scale ([0-9.]+) h ', ln) for ln in ls) if m]
    s = scale[-1] if scale else 'none'
    if not moved:
        probs.append(f'INVALID set-up: Depth boost does not widen the camera (moved {moved}, scale {s}): nothing is said about the overlay')
    elif not true_eye:
        probs.append(f'the camera is widened (moved {moved}, scale {s}) and no record is drawn at the true eye ({true_eye}): look at the learner')
    else:
        info.append(f'moved {moved}, true eye {true_eye}, scale {s}')
    return early.finish(probs, info)


if __name__ == '__main__':
    sys.exit(early.guarded(main, sys.argv[1:]))
