"""early_ccull.py (2026-12-23): the watchdog of a start that measures the compute cull as it ships ([D3D] ComputeCull=2, no floor key): early_generic's checks, and does the cull take part at all?
DCS starts with it on and it settles for some 50 s. Exit 3 (stop, the 12 minutes behind it could show nothing): it never became ready, or no "compute cull lever window" line replaced a draw.
The line names why: under_floor counts the lists it left alone because the view holds too few triangles.  py -3 -I early_ccull.py --early --arm <run>\\early --item <item>"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import early  # noqa: E402
import readout_block1 as rb  # noqa: E402
import early_limit  # noqa: E402


def main(argv):
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, module=True, need_marks=False)
    log = [str(l) for l in rb.lines(rb.qvlog(a.arm)) or [] if 'compute cull' in str(l)]
    win = [(float(m[1]), int(m[2])) for l in log for m in [re.search(r'lever window: .*?replaced_draws=([\d.]+) .*?under_floor=(\d+)', l)] if m]
    said = 'compute cull: %d windows, %d with draws replaced (most %.0f a frame), %d lists under the floor' % (len(win), sum(d > 0 for d, _ in win), max([d for d, _ in win] or [0]), sum(u for _, u in win))
    if any(d > 0 for d, _ in win):
        info.append(said)
    else:
        why = [l.split(' ', 1)[1].strip()[:160] for l in log if 'lever window' not in l]
        probs.append(said + '; it does not take part here' + ('; it says: ' + why[-1] if why else ''))
    p, i = early_limit.limit(a.arm)   # 2026-12-23: its verdict stands on the frame interval
    return early.finish(probs + p, info + i)


if __name__ == '__main__':
    sys.exit(early.guarded(main, sys.argv[1:]))
