r"""In-flight check of fly-r12-visor79.ps1: the visor really darkens the picture in the trace taken with it down, and does not
with it up; in the old engine's start the helmet windows are the visor's. Otherwise the start says nothing: ABORT.
  py -3 -I early_visor79.py --early --arm <run>\early --item visor79"""
import argparse, os, re, sys
H = os.path.dirname(os.path.abspath(__file__)); sys.path[:0] = [H, os.path.dirname(H)]
import early, v79  # noqa: E402
import readout_block1 as rb  # noqa: E402


def main(argv):
    ap = argparse.ArgumentParser(); ap.add_argument('--arm', required=True); ap.add_argument('--min-fps', type=float, default=None)
    a, _ = ap.parse_known_args(argv)
    probs, info = early.common(a.arm, a.min_fps, module=True, need_marks=False)
    if '_ah64_' in a.arm:   # the helmet display's own symbols: exported, nothing taken for an overlay
        log = '\n'.join(rb.lines(rb.qvlog(a.arm)))
        n = [int(x) for x in re.findall(r'symbology: \d+ commits, views present (\d+)', log)]
        if not n or not max(n): probs.append('no helmet symbols exported')
        else: info.append(f'helmet symbology views present {max(n)}')
        return early.finish(probs, info)
    eng = os.path.join(os.path.dirname(H), 'engine-visor79')
    t = [max((x['share'] for x in (v79.tint(k) for f in fr.values() for v in f.values() for k in [v79.passed(v)] if k is not None)), default=None)
         for _, fr in v79.sessions(eng)]
    t = [x for x in t if x is not None][-4:]   # this start's: off still, off turning, on still, on turning
    if len(t) < 4: probs.append(f'{len(t)} of 4 traces with copies (SymbologyTrace)')
    elif not (max(t[:2]) < 0.2 and min(t[2:]) > 0.5): probs.append(f'the visor is not down in the picture: darkened share {max(t[:2]):.2f} with it up, {min(t[2:]):.2f} with it down')
    else: info.append(f'visor down in the picture: darkened share {max(t[:2]):.2f} -> {min(t[2:]):.2f}')
    log = '\n'.join(rb.lines(rb.qvlog(a.arm)))
    cut = [int(x) for x in re.findall(r'helmet windows cut to the capacity (\d+)', log)]
    found = 'a helmet indicator tints the view' in log
    if '_new_' in a.arm and not found: probs.append('fixed engine: the overlay was not found')
    if '_old_' in a.arm and not (cut and cut[-1]): info.append('old engine: no cut helmet window yet (Best covers the focus whole)')
    return early.finish(probs, info)


if __name__ == '__main__':
    sys.exit(early.guarded(main, sys.argv[1:]))
