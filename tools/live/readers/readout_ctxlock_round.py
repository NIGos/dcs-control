r"""readout_ctxlock_round.py (2026-12-12): runs ctxlock_readout.py (perf/ctx-lock-measure, rules pre-registered there on
2026-12-11, copied unchanged next to this file) on the module log of a round's ctxlock arm, and writes
<round>\readout-ctxlock.json / .md. Only finds the file; the verdict is ctxlock_readout.py's.
  py -3 -I readout_ctxlock_round.py --run <round>"""
import glob
import os
import subprocess
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

HERE = os.path.dirname(os.path.abspath(__file__))


def main(argv):
    run = argv[argv.index('--run') + 1]
    logs = sorted(glob.glob(os.path.join(run, 'rig', '*ctxlock*', 'DcsQvCull.log')))
    if not logs:
        print('no ctxlock arm log in', run)
        return 3
    out = os.path.join(run, 'readout-ctxlock.json')
    r = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'ctxlock_readout.py'), logs[-1], '--json', out],
                       capture_output=True, text=True)
    text = r.stdout + r.stderr
    with open(os.path.join(run, 'readout-ctxlock.md'), 'w', encoding='utf-8') as fh:
        fh.write('# Read-out ctxlock (W-2 probe, Q20)\n\nlog: %s\n\n%s\n' % (logs[-1], text))
    print(text)
    return r.returncode


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
