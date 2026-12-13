r"""Generic in-flight watchdog (2026-12-12) for items read by tools\live\readers\readout_logcheck.py, which has no --early
mode. The shared early checks (early.common: FLY reached, the module log written, fps over the floor; no measurement-mark
pattern needed) and, with --need-applied KEY, the app's own live-apply (rig step 'liveapply', <run>\liveapply_*.txt) must
list KEY under "Applied": a live write that waited (Waiting / Held) cannot give a verdict, so the start stops (INVALID).
  py -3 -I early_generic.py --early --arm <run>\early --item <item> [--arm-name <arm>] [--min-fps N] [--need-applied KEY]   (q40: frameGenFactor by default)
Exit 0 OK, 3 ABORT, 4 reader error (no abort)."""
import argparse, glob, json, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import early  # noqa: E402

# The rig passes only --arm / --item / --arm-name / --min-fps / --plan: the live key an item needs Applied is set here by item.
NEED_APPLIED = {'q40': 'frameGenFactor'}


def applied_problems(arm, key):
    files = sorted(set(glob.glob(os.path.join(arm, 'liveapply_*.txt')) + glob.glob(os.path.join(os.path.dirname(arm.rstrip(os.sep + '/')), 'liveapply_*.txt'))))
    if not files:
        return [f'no liveapply_*.txt: the live write of {key} did not run']
    probs = []
    for f in files:
        text = open(f, encoding='utf-8', errors='replace').read()
        start = text.find('{')
        try:
            d = json.loads(text[start:text.rfind('}') + 1]) if start >= 0 else None
        except ValueError:
            d = None
        if not isinstance(d, dict):
            probs.append(f'{os.path.basename(f)}: no live-apply JSON ({text.strip()[:160]!r})')
            continue
        applied = [str(x) for x in (d.get('Applied') or d.get('applied') or [])]
        if not any(key.lower() == a.lower() or key.lower() in a.lower() for a in applied):
            probs.append(f'{os.path.basename(f)}: {key} not in Applied (Waiting {d.get("Waiting") or d.get("waiting")}, Held {d.get("Held") or d.get("held")}, message {d.get("Message") or d.get("message")!r})')
    return probs


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument('--early', action='store_true')
    ap.add_argument('--arm', required=True)
    ap.add_argument('--item', default='')
    ap.add_argument('--arm-name', default='')
    ap.add_argument('--min-fps', type=float, default=None)
    ap.add_argument('--need-applied', default='')
    a, _ = ap.parse_known_args(argv)
    probs, info = early.common(a.arm, a.min_fps, module=True, need_marks=False)
    a.need_applied = a.need_applied or NEED_APPLIED.get(a.item, '')
    if a.need_applied:
        p = applied_problems(a.arm, a.need_applied)
        probs += p
        if not p:
            info.append(f'live-apply put {a.need_applied} in Applied')
    return early.finish(probs, info)


if __name__ == '__main__':
    sys.exit(early.guarded(main, sys.argv[1:]))
