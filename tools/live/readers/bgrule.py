"""bgrule.py (2026-12-16): flights that flew while the pilot worked at the PC (run.json "background"; the rig's background.ps1).
His programs take an unknown share of the CPU and the GPU and DCS is never in front, so nothing measured in milliseconds, cores or frames
per second counts there. Imported by readout_block1.py, which nearly every reader loads: a reader that is not in ALLOWED and is given such
a flight ends here, before it reads anything. ALLOWED: their rules judge lines, legs, the exit, DCS's own memory and handles."""
import glob
import json
import os
import sys

ALLOWED = {'readout_rcsmoke', 'readout_soak', 'readout_bgtrial', 'readout_logcheck', 'readout_emptyskip_flight', 'check_pinsafe',
           'readout_viewfix', 'readout_beta3'}    # 2026-12-24, -25: pictures of one start against each other; without GPU maps they give no cost
EARLY = {'readout_close080'}  # 2026-12-24: only as the watchdog of fly-r12-monocle.ps1 (our module loaded, DCS alive), never its verdict
NOTE = 'BACKGROUND flight: the pilot worked at the PC. Frame rates, waits and GPU times below say nothing.'


def record(arm):
    """run.json's "background" of an arm folder, or None."""
    try:
        return json.load(open(os.path.join(arm, 'run.json'), encoding='utf-8-sig')).get('background')
    except (OSError, ValueError, AttributeError):
        return None


def arms(path):
    path = os.path.normpath(path)
    if os.path.isfile(path):
        path = os.path.dirname(path)
    return [path, os.path.dirname(path)] + [os.path.dirname(x) for x in glob.glob(os.path.join(glob.escape(path), 'rig', '*', 'run.json'))
                                            + glob.glob(os.path.join(glob.escape(path), '*', 'run.json'))]


def refuse(argv):
    """'' or the flight that this reader may not judge."""
    name = os.path.splitext(os.path.basename(argv[0] if argv else ''))[0]
    if not name.startswith(('readout_', 'start_check')) or name in ALLOWED or (name in EARLY and '--early' in argv):
        return ''
    for a in argv[1:]:
        a = a.split('=', 1)[-1]
        if a and os.path.exists(a):
            for d in arms(a):
                if record(d):
                    return f'{name} does not judge a background flight ({os.path.basename(d)}): its rule rests on timing, or on DCS in front'
    return ''


def check():
    why = refuse(sys.argv)
    if why:
        print(f'REFUSED: {why}')
        sys.stdout.flush()
        os._exit(3 if '--early' in sys.argv else 2)   # 3: the rig ends the start


check()
