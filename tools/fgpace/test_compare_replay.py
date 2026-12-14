# test_compare_replay: the comparison must fail when a requested log gives nothing to compare (Codex audit A13, 2026-12-14).
#   py -3 -I test_compare_replay.py
import contextlib
import io
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare_replay as cr  # noqa: E402

fails = 0


def case(what, want, argv, usable=(), planner=(100, 100, 100), slots=(50, 50)):
    global fails
    cr.stretches_from_log = lambda path, cached=None: (11.1, [[20.0] * 50] if path in usable else [])
    cr.run = lambda *a: planner
    cr.run_slots = lambda *a: slots
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        got = cr.main(['replay_free.exe'] + argv)
    ok = got == want
    fails += not ok
    print(('PASS ' if ok else 'FAIL ') + what + ('' if ok else '\n' + out.getvalue()))


case('every requested log compared and agreeing: pass', 0, ['a=a.log', 'b=b.log'], ('a.log', 'b.log'))
case('one of two logs without a usable stretch: fail', 1, ['a=a.log', 'b=b.log'], ('a.log',))
case('no log usable: fail', 1, ['a=a.log'])
case('nothing requested: fail', 1, [])
case('the planner compared nothing: fail', 1, ['a=a.log'], ('a.log',), planner=(0, 0, 0))
case('the slots compared nothing: fail', 1, ['a=a.log'], ('a.log',), slots=(0, 0))
case('--planner-only does not need slots', 0, ['--planner-only', 'a=a.log'], ('a.log',), slots=(0, 0))
case('--slots-only does not need the planner', 0, ['--slots-only', 'a=a.log'], ('a.log',), planner=(0, 0, 0))
case('a planner decision differs: fail', 1, ['a=a.log'], ('a.log',), planner=(100, 98, 100))
case('a slot differs: fail', 1, ['a=a.log'], ('a.log',), slots=(50, 49))
print('%d failed' % fails)
sys.exit(1 if fails else 0)
