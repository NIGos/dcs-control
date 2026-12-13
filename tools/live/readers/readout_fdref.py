"""readout_fdref.py: the Far depth mask-off REFERENCE start (fly-r10-fdref.ps1, 2026-12-10) and its fdpair read-out.

  py -3 -I readout_fdref.py --run <reference round> [--mask-run <mask start round>] [--repo <checkout>] [--out <md>]
  py -3 -I readout_fdref.py --early --arm <run>\\early --item fdref [--arm-name fdref]      (the rig's watchdog)

The reference is the refly fardepth start flown again with [Perception] FarDepthOverlayMask=0 (the shipped HDR-pair way): same
scenario name ("fardepth", so rb3.fd_ref_problem accepts it as a start of the same plan), same mission, the same schedule
(orbit marks, shots, captures at the same offsets), arm "fdref". Its folder: <round>\\rig\\fardepth_fdref_<MMdd-HHmm>_off.
Main: readout_refly.py --run <mask round> --item fardepth --fdref <reference arm> --out <reference round>\\readout-refly-
fardepth-fdpair.md, unchanged rules (readout_refly / readout_block3 rev14-rev19: fdpair is a VETO only, PILOT CHECK otherwise);
this file adds nothing to the verdict. It writes <reference round>\\readout-fdref.json {item, verdict, refProblem, maskRun,
reference} and prints the verdict. The default mask round is runs\\20261209-1708 (the last mask start, r9 on DCS 2.9.32.30490):
the reference flies r10 on 2.9.33.31054, so the pair compares two builds and two DCS versions (said in the read-out).
--early ABORT (exit 3): early.common (FLY, perf, fps floor), the mask is on ("overlay mask on" line), and fd_early's capture 1
check (Quad Views' overlay coverage after capture 1 >= the HUD threshold): a reference without the HUD in a focus view gives no
window to compare. Not an abort: the mask line missing (that is the reference).
"""
import argparse
import datetime as dt
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb     # noqa: E402

ITEM = 'fdref'
SCENARIO = 'fardepth'
MASK_RUN = r'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs\20261209-1708'
REPO_DEFAULT = r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r10-integ'
MASK_LINE = 'far depth: overlay mask on (FarDepthOverlayMask=1)'


def find(run, arm):
    rig = os.path.join(run, 'rig') if os.path.isdir(os.path.join(run, 'rig')) else run
    rx = re.compile(rf'^{SCENARIO}_{arm}_\d{{4}}-\d{{4}}_(on|off)$')
    if not os.path.isdir(rig):
        return []
    return sorted((os.path.join(rig, d) for d in os.listdir(rig) if rx.match(d) and os.path.isdir(os.path.join(rig, d))), reverse=True)


def early_check(argv):
    import early
    import readout_refly as rr
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    if any(MASK_LINE in l for _, l in tl):
        probs.append('the mask is on ("overlay mask on (FarDepthOverlayMask=1)"): not a reference')
    fd = [p for p in rr.fd_early(a.arm, tl, info) if 'overlay mask on' not in p and 'Far depth idle' not in p]
    return early.finish(probs + fd, info)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--mask-run', default=MASK_RUN)
    ap.add_argument('--repo', default=REPO_DEFAULT)
    ap.add_argument('--out', default='')
    a = ap.parse_args(argv)
    out = a.out or os.path.join(a.run, 'readout-refly-fardepth-fdpair.md')
    refs = find(a.run, ITEM)
    masks = find(a.mask_run, 'fardepth')
    res = {'item': ITEM, 'maskRun': a.mask_run, 'reference': refs[0] if refs else None, 'refProblem': '', 'verdict': None}
    if not refs:
        res.update(verdict='NO DATA', refProblem=f'no {SCENARIO}_{ITEM}_* arm folder in {a.run}')
    elif not masks:
        res.update(verdict='NO DATA', refProblem=f'no {SCENARIO}_fardepth_* arm folder in the mask round {a.mask_run}')
    else:
        import readout_block3 as rb3
        res['refProblem'] = rb3.fd_ref_problem(masks[0], refs[0])
        errs = rb.arm_errors(refs[:1])
        if errs:
            res['refProblem'] = (res['refProblem'] + '; ' if res['refProblem'] else '') + f'the rig reports for the reference: {errs[0][1][:200]}'
        import readout_refly as rr
        rr.main(['--run', a.mask_run, '--item', 'fardepth', '--fdref', refs[0], '--repo', a.repo, '--out', out])
        vj = os.path.join(os.path.dirname(os.path.abspath(out)), 'readout-refly-fardepth.json')
        try:
            res['verdict'] = json.load(open(vj, encoding='utf-8')).get('verdict')
        except Exception as e:  # the read-out must still say something
            res['verdict'] = f'NO READ-OUT ({type(e).__name__})'
        dv = lambda arm: next((m.group(1) for l in rb.lines(os.path.join(arm, 'dcs.log')) for m in [re.search(r'APP \(Main\): DCS/(\S+)', l)] if m), '?')
        res['dcs'] = {'mask': dv(masks[0]), 'reference': dv(refs[0])}
        with open(out, 'a', encoding='utf-8') as fh:
            fh.write(f'\n## fdref (readout_fdref.py, {dt.datetime.now():%Y-%m-%d %H:%M})\n\n- reference {os.path.basename(refs[0])} '
                     f'(DCS {res["dcs"]["reference"]}) vs mask start {os.path.basename(masks[0])} (DCS {res["dcs"]["mask"]})'
                     + ('' if res['dcs']['mask'] == res['dcs']['reference'] else ': two DCS versions and two builds (r9 mask start, r10 reference): a difference may be either')
                     + f'\n- reference check: {res["refProblem"] or "valid (same plan, mask 0 stated, no mask line, same mission)"}\n')
    res['written'] = dt.datetime.now().isoformat(timespec='seconds')
    with open(os.path.join(a.run, 'readout-fdref.json'), 'w', encoding='utf-8') as fh:
        json.dump(res, fh, indent=1)
    print(f'VERDICT {ITEM}: {res["verdict"]}' + (f' (reference: {res["refProblem"]})' if res['refProblem'] else ''))
    return 0


if __name__ == '__main__':
    sys.exit(main())
