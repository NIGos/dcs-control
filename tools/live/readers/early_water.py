"""early_water.py (2026-12-23): the watchdog of fly-r12-water.ps1 before its first block: early_generic's and early_limit's checks, and can this start answer its question at all?
Exit 3 (INVALID): the render thread and not the GPU limits (under 7 of the last 10 perf lines say verdict=GPU); a view that is not skipped, or is drawn as DCS does because water was
seen in it; or EmptyItemSkip leaves nothing out.   py -3 -I early_water.py --early --arm <run>\\early --item <item>"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import early  # noqa: E402
import early_limit  # noqa: E402
import readout_block1 as rb  # noqa: E402

VIEW = re.compile(r'\bv([0-3]) (\d+)/(\d+)/(\d+)/(\d+)/(\d+)')   # tested/skipped/kept/forced/stock, running totals


def views(line):
    return {int(m[0]): tuple(int(x) for x in m[1:]) for m in VIEW.findall(line)}


def skipping(a, b):
    """Two status lines -> (least share of frames skipped of any view between them, most frames any view was drawn as DCS does)."""
    d = [[y - x for x, y in zip(a[v], b[v])] for v in range(4) if v in a and v in b]
    if len(d) < 4 or min(sum(x) for x in d) <= 0:
        return None, None
    return min(x[1] / (x[0] + x[2] + x[3] + x[4] + x[1]) for x in d), max(x[4] for x in d)


def main(argv):
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, module=True, need_marks=False)
    log = [str(x) for x in rb.lines(rb.qvlog(a.arm)) or []]
    lim = [m[1] for x in log for m in [re.search(r' perf: fps=.*?verdict=(\w+)', x)] if m][-10:]
    said = 'the GPU limits in %d of the last %d perf lines' % (lim.count('GPU'), len(lim))
    (info if len(lim) >= 5 and lim.count('GPU') >= .7 * len(lim) else probs).append(said)
    w = [views(x) for x in log if 'water skip: per view' in x]
    share, stock = skipping(w[-2], w[-1]) if len(w) > 1 else (None, None)
    said = 'water passes skipped in %s of the frames of the least view, drawn as DCS does in %s' % ('n/a' if share is None else '%.0f %%' % (100 * share), stock)
    (info if share is not None and share >= .4 and not stock else probs).append(said)
    left = [float(m[1]) for x in log for m in [re.search(r'empty items skip: run .*? left_out=([\d.]+)', x)] if m]
    (info if left and left[-1] > 0 else probs).append('EmptyItemSkip leaves out %s items a frame' % (left[-1] if left else 'no'))
    p, i = early_limit.limit(a.arm)
    return early.finish(probs + p, info + i)


if __name__ == '__main__':
    sys.exit(early.guarded(main, sys.argv[1:]))
