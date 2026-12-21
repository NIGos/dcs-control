"""readout_pinblock2.py: the pin block again, in a setting where it can answer (fly-r12-pinblock2.ps1), one start.

  py -3 -I readout_pinblock2.py --run <round>
  py -3 -I readout_pinblock2.py --early --arm <run>\\early --item pinblock2 --arm-name pb2      (the rig: twice, see below)

It IS readout_pinblock.py (imported, not changed): the pin's own rows, A/A 0.50 ms, 5 pairs, GO upper < 0, KILL lower > 0, PASS upper < +0.15 ms
with a CPU share of 0.60 and the rule engaged in 5 ON blocks. New: the setting of the flight, two looks in flight, the label NO ANSWER.

PRE-REGISTERED 2026-12-16 15:00, before any start of this item. Round 20261216-1423 stays NOT RESOLVED.
  Why. 1423 (heavy_germany_f4, FG off, DLSS 5 off) could not answer: render thread and GPU finished together (G = render thread - GPU about 0 to 1 ms per
    frame) and the rule switches only at G >= 2.00 ms (shift 1.50 + margin 0.50) with the render thread at 85 % of the frame or more, as a mean of 10 s.
  Setting. Same mission, views, trees, keys and blocks. Only pixels go, in the run's copy of Quad Views' settings.cfg (the pilot's files are not touched):
    focus_multiplier 1.2 -> 0.5, peripheral_multiplier 0.198 -> 0.10, stereo_output_multiplier 1 -> 0.5. The view angles stay.
    Expected GPU drop about 4 ms (3 to 5) of 16.3, an ESTIMATE: 2.0 DLSS, SSAO, lights and the rest of the focus views (2.4 ms in passes without DLSS 5,
    rounds 20261214-0841 / -0944, 17 % of the pixels left), 0.4 focus G-buffer, 0.6 periphery, 1 composed image and compositor. Then G is about 3 to 5 ms.
    The profile's own quadFocusScale does nothing here: the focus area comes from Pimax Play.
  Look 1, after an ON window of 35 s before the A/A (about 70 s after FLY): the rule must have switched (the spread hook is out at its end).
  Look 2, after the A/A (about 3 min after FLY): CPU share of the A/A 0.60 or more (the reader's own limit); A/A apart by at most 0.50 ms, not capped.
    Look 1 or the share failing = the start ends cleanly: "NO ANSWER". It is no verdict on the pin's gain. A FAIL of the pin's own rows or a KILL of the
    exit rule still stands above it.
  REPORT (no verdict): G in the A/A, the Quad Views sizes, tree draws per frame (1423: 68.0; outside 66 to 70 the trees are not the same: LOOK).
  What a GO says: the pin shortens the frame where the render thread limits by 2 ms or more. Not how often that is so at the pilot's own resolution.
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_pinblock as rp   # noqa: E402

rb, rr, vg = rp.rb, rp.rr, rp.vg
rp.ITEM, rp.ARM = 'pinblock2', 'pb2'
TAG = 'NO ANSWER:'
TREES = (66.0, 70.0)
DRAWS_RX = re.compile(r'vb spread: ([\d.]+) s .*?draws seen=\d+ \(([\d.]+)/f\)')
SIZE_RX = re.compile(r'Quad Views sizes (periphery \d+x\d+, focus \d+x\d+)')
_aborted = rb.aborted_status


def aborted_status(st, errs, notes, judges_exit=False):
    """A start ended by one of the two looks is NO ANSWER, not INVALID."""
    why = next((e.split(TAG, 1)[1].strip()[:200] for _, e in errs if TAG in e), None)
    if why is None:
        return _aborted(st, errs, notes, judges_exit)
    notes.insert(0, f'ended by a look in flight: {why}')
    return f'NO ANSWER ({why})'


rb.aborted_status = aborted_status


def first_on(arm):
    """(label, start, end) of the first closed ON window: the probe, else the first ON block (older rounds)."""
    mk = rb.marks(arm)
    for (t, lab), (t2, _) in zip(mk, mk[1:]):
        if lab == 'probe on' or re.fullmatch(r'block \d+ on', lab):
            return lab, t, t2
    return None


def looks(arm):
    """(problems, info) of the two looks, each as soon as its window is closed."""
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    bad, info = [], []
    on = first_on(arm)
    if on:
        lab, s, e = on
        e = rb.state_end(s, e, rb.live_writes(arm))      # the key goes back just before the next mark
        pinned, engaged, _, _ = vg.block_gate(vg.gate_events(tl), 'on', s, e, e)
        n, g50, g10, _ = vg.gate_input(tl, s, e)
        txt = f'"{lab}": G p50 {rr.f3(g50, 2)} ms over {n} perf lines, cost set pinned {"yes" if pinned else "NO"}'
        if engaged and pinned:
            info.append(f'the rule switched in {txt}')
        else:
            bad.append(f'{TAG} the rule did not switch in {txt}; it wants 2.00 ms')
    spans = [(s, e) for s, e in rr.aa_spans(arm) if (e - s).total_seconds() >= 15]
    if len(spans) == 2:
        sh, n = rr.cpu_share(tl, spans)
        g = [vg.gate_input(tl, s, e)[1] for s, e in spans]
        txt = f'CPU share of the A/A {rr.f3(sh, 2, False)} of {n} s, G p50 {" / ".join(rr.f3(x, 2) for x in g)} ms'
        if sh is None or sh < rr.CPU_SHARE_MIN:
            bad.append(f'{TAG} {txt}; {rr.CPU_SHARE_MIN:.2f} is wanted')
        else:
            info.append(txt)
        for p, i in (rr.aa_check(arm, tl, closed_only=True)[:2], vg.cc.cap_check(arm, tl)):
            (bad if p else info).append(p or i)
    return bad, info


def early_check(argv):
    import early
    a = early.args(argv)
    if a.item != rp.ITEM or a.arm_name != rp.ARM:
        return early.finish([f'arm {a.item}/{a.arm_name} is not {rp.ITEM}/{rp.ARM}'], [])
    rp.use_lever()
    probs, info = early.common(a.arm, a.min_fps)
    b, i = looks(a.arm)
    return early.finish(b + probs, info + i if first_on(a.arm) else info + i + ['no ON window closed yet'])


def report(arm):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    sz = next((m.group(1) for _, l in tl for m in [SIZE_RX.search(l)] if m), 'not in the log')
    mk = [t for t, _ in rb.marks(arm)]
    d = [float(m.group(2)) for t, l in tl for m in [DRAWS_RX.search(l)] if m and float(m.group(1)) >= 20 and float(m.group(2)) > 0 and mk and mk[0] <= t <= mk[-1]]
    med = sorted(d)[len(d) // 2] if d else None
    return [f'setting: Quad Views {sz} (1423: periphery 1074x1060, focus 1952x1928)',
            f'tree draws per frame {med if med is not None else "not read"} over {len(d)} window(s) (1423: 68.0)'
            + (' LOOK: not the same trees' if med is not None and not TREES[0] <= med <= TREES[1] else '')] + ['looks: ' + x for x in sum(looks(arm), [])]


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    rc = rp.main(argv)
    run = argv[argv.index('--run') + 1]
    md = os.path.join(run, f'readout-{rp.ITEM}.md')
    rig = os.path.join(run, 'rig')
    arms = sorted(d for d in (os.listdir(rig) if os.path.isdir(rig) else []) if d.startswith(f'{rp.ITEM}_{rp.ARM}_'))
    if arms and os.path.exists(md):
        try:
            x = report(os.path.join(rig, arms[-1]))
        except Exception as e:      # the report never costs the verdict
            x = [f'report failed: {type(e).__name__}: {e}']
        with open(md, 'a', encoding='utf-8') as fh:
            fh.write('\n'.join(['## Setting and looks (readout_pinblock2.py)', ''] + [f'- {n}' for n in x] + ['']))
        for n in x:
            print('REPORT ' + n)
    return rc


if __name__ == '__main__':
    sys.exit(main())
