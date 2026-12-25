r"""readout_fgoffset2.py: OFXR 0237 `release_offset_unfit` and 0262 `presenter_priority` where the CPU, not the GPU, keeps DCS under 45 frames a second (fly-r12-fgoffset2.ps1).

  py -3 -I readout_fgoffset2.py --run <round>             writes readout-fgoffset2.md / .json; exit 0 for any verdict, 2 on bad arguments
  py -3 -I readout_fgoffset2.py --early --arm <run>\early --item fgoffset2      (the rig's watchdog after the settle at 2X)

PRE-REGISTERED (written 2026-12-22, before any flight of this item). Why a new start: on the F-4E ramp the card is now the limit at fixed 2X (96 % GPU), a pair is still on
the GPU when the next but one is submitted, and 4-11 % of the frames are refused, each costing two releases (rounds 20261216-1055, 20261222-0513, 20261222-0530). The rule of
90 % of the frames with a release cannot hold there and is NOT loosened. This start is the heavy mission, DLSS 5 off, DCS held to six cores: with frame generation off it made
48.6 frames a second, render thread 97 %, GPU 81 % (20261222-0519). That it stays under 45 with frame generation on is an estimate: the early check below asks.
  offset   readout_fgoffset.py's blocks, table, limits and judge(), unchanged: 16 blocks of 20 s, 1 0 0 1 0 1 1 0 twice. One start decides; its scope is a CPU-limited DCS with
           DLSS 5 off. Near the limit of 45 the image's age (up to 3 ms older in the model) is not covered by it.
  priority readout_fgprio.py's blocks and judge(), unchanged, and one more condition: INVALID when more than 2 pairs a minute are refused in its blocks, as a refused pair makes
           late submissions of its own (about 0.024 points of `late` for each refusal a minute in the GPU-limited starts), which no thread priority can cure.
Early stop (INVALID, nothing judged), from the settle at 2X with the key at 0, its first 4 s left out: readout_fgoffset.py's settle() (2x held, 95 % of the frames with a release);
or fewer than 10 % of the releases behind (DCS makes 45: its judge() would say IDLE). Under 300 frames: stops nothing.
"""
import argparse, glob, json, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bgrule  # noqa: E402,F401
import readout_fgoffset as fo  # noqa: E402
import readout_fgprio as fp  # noqa: E402

ITEM, ARM = 'fgoffset2', 'cpu'
OPS = tuple(dict.fromkeys(fo.OPS + fp.OPS + ('synthesis_busy',)))


def early_state(ev):
    probs, info = fo.settle(ev)
    sw = [e[0] for e in ev if e[2] == 'adaptive_switch' and e[3] == 228]
    rel = [e for e in ev if e[2] == 'presenter_pair_release' and sw and e[0] >= sw[-1] + fo.SKIP_MS]
    if len(rel) >= fo.MIN_FRAMES:
        behind = 100.0 * sum(e[3] > 0 for e in rel) / len(rel)
        info.append(f'{behind:.1f} % of the releases behind')
        if behind < 10:
            probs.append(f'{behind:.1f} % of the releases behind (under 10 %): DCS makes 45 frames a second here, the lever has nothing to remove')
    return probs, info


def early_main(argv):
    import early
    ap = argparse.ArgumentParser()
    ap.add_argument('--early', action='store_true')
    ap.add_argument('--arm', required=True)
    a, _ = ap.parse_known_args(argv)
    logs = sorted(glob.glob(os.path.join(a.arm, 'ofxr-bridge-flight-*.log')), key=os.path.getsize)
    if not logs:
        return early.finish([], [f'no OFXR flight log in {a.arm}: not judged here'])
    with open(logs[-1], encoding='utf-8', errors='replace') as fh:
        probs, info = early_state(fo.events(fh, fo.EARLY_OPS))
    return early.finish(probs, info + [os.path.basename(logs[-1])])


def refused_rate(ev):
    """Refused pairs a minute within the priority blocks, or None without them."""
    sw = [e[0] for e in ev if e[2] == 'live_settings' and e[3] == 262]
    if len(sw) < 2:
        return None
    return 60000.0 * sum(1 for e in ev if e[2] == 'synthesis_busy' and e[3] == 1 and sw[0] <= e[0] < sw[-1]) / (sw[-1] - sw[0])


def priority(ev, arm):
    late, why = fp.layer(ev)
    rows, words = fp.module(arm) if not why else ({}, {})
    v, why, L, R = fp.judge(late, why, rows)
    r = refused_rate(ev)
    if r is not None and r > 2 and v != 'INVALID':
        v, why = 'INVALID', f'{r:.1f} pairs a minute refused in the blocks: late submissions are the GPU\'s here; ' + why
    return v, why + (f'; refused {r:.1f} a minute' if r is not None else '') + ('; DCS: ' + ', '.join('%s %d' % x for x in sorted(words.items())) if words else ''), L, R


def main(argv=None):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_main, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    a = ap.parse_args(argv)
    if not os.path.isdir(a.run):
        print('--run <round> is needed')
        return 2
    import readout_verify2933 as v33
    arms = sorted(glob.glob(os.path.join(a.run, 'rig', f'{ITEM}_{ARM}_*')))
    logs = sorted((p for q in ('ofxr-bridge-flight-*.log', os.path.join('live', 'ofxr', 'ofxr-bridge-flight-*.log')) for p in glob.glob(os.path.join(arms[-1], q))
                   if not p.endswith('.prev.log')), key=os.path.getsize) if arms else []
    js = dict(item=ITEM, verdict='NO DATA')
    md = []
    if logs:
        with open(logs[-1], encoding='utf-8', errors='replace') as fh:
            ev = sorted(fo.events(fh, OPS), key=lambda e: e[0])
        tab = fo.table(ev)
        ex, notes = v33.exit_row(arms[-1], a.run, None)
        st, why, d = fo.judge(tab, ex)
        pv, pwhy, L, R = priority(ev, arms[-1])
        js.update(verdict=f'offset {st}; priority {pv}', offset=dict(state=st, reasons=why, differences=d, blocks=tab, exit=ex), priority=dict(state=pv, why=pwhy, late=L, loop=R), log=logs[-1])
        md = [f'**offset: {st}** {"; ".join(why)}', '', f'**priority: {pv}** {pwhy}', '', logs[-1], ''] + fo.show(tab)
        if d:
            md += ['', '| key 1 - key 0 | mean | lower | upper |', '|---|---|---|---|'] + [f'| {k} | {v[0]:+.2f} | {v[1]:+.2f} | {v[2]:+.2f} |' for k, v in d.items() if v]
        md += ['', f'exit: {ex[0]} {ex[1]}'] + [f'- {n}' for n in notes]
    else:
        md = ['no arm folder or no OFXR flight log']
    md = [f'# readout {ITEM}: {js["verdict"]}', ''] + md
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(js, fh, indent=1, default=str)
    print('\n'.join(md))
    print(f'VERDICT {ITEM}: {js["verdict"]}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
