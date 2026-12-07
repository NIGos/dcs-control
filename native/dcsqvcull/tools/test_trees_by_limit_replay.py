"""Tests of trees_by_limit_replay.py on synthetic perf: lines (python -I test_trees_by_limit_replay.py)."""
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import trees_by_limit_replay as tr  # noqa: E402


def line(t, fps, p50, p95, busy, gpu, dcs):
    hh, rem = divmod(t, 3600)
    return (f"{hh:02d}:{rem // 60:02d}:{rem % 60:02d}.000 perf: fps={fps} ft p50/p95={p50}/{p95} ms render-thread "
            f"busy={busy}% gpu util={gpu}% (dcs {dcs}%) verdict=CPU (0 s GPU, 10 CPU, 0 capped, 0 mixed of 10) "
            f"engine=on governor=0 views=4 pairs=2")


def run(lines, *args):
    with tempfile.NamedTemporaryFile("w", suffix=".log", delete=False, encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
        name = f.name
    try:
        w = tr.parse(open(name, encoding="utf-8"), 90)
        return tr.replay(w, tr.Rule(), "--apply-effect" in args)
    finally:
        os.unlink(name)


def test_budget():
    assert abs(tr.budget_ms(30.0, 33.3, 33.4, 90) - 22.22) < 0.05  # steady 3X: the 2X frame decides
    assert abs(tr.budget_ms(26.0, 33.4, 44.5, 90) - 33.33) < 0.05  # 3X/4X hunting: the 3X frame
    assert abs(tr.budget_ms(60.0, 16.7, 18.0, 90) - 16.67) < 0.05  # free running: its own frame


def test_ramp_switches_once():
    # ramp with FG hunting 3X/4X: 26 fps, RT 29.4 ms (76.4 %), GPU 23.7 ms (61.6 %) for 5 minutes: one switch to stock
    lines = [line(8 * 3600 + 10 * i, 26.0, 33.4, 44.5, 76, 62, 55) for i in range(30)]
    s, judged, stock = run(lines)
    assert s.switches == 1 and s.stock and s.events[0][1] == "stock", s.events
    assert judged == 300 and stock > 250


def test_gpu_bound_never():
    lines = [line(8 * 3600 + 10 * i, 26.0, 33.4, 44.5, 60, 95, 90) for i in range(30)]
    s, _, stock = run(lines)
    assert s.switches == 0 and stock == 0


def test_back_on_and_bounce():
    ramp = [line(8 * 3600 + 10 * i, 26.0, 33.4, 44.5, 76, 62, 55) for i in range(3)]
    forest = [line(8 * 3600 + 30 + 10 * i, 26.0, 33.4, 44.5, 62, 95, 85) for i in range(12)]
    s, _, _ = run(ramp + forest)
    assert [e[1] for e in s.events] == ["stock", "on"], s.events
    assert s.bounces == 1  # back at the end of the 60-s dwell: within 2 x dwell


def test_loading_window_ignored():
    lines = [line(8 * 3600, 4.7, 34.0, 154.2, 69, 12, 9)] + [line(8 * 3600 + 10 * i, 60.0, 16.7, 18.0, 50, 50, 45) for i in range(1, 10)]
    s, judged, _ = run(lines)
    assert s.switches == 0 and judged == 90


def test_apply_effect_holds():
    lines = [line(8 * 3600 + 10 * i, 26.0, 33.4, 44.5, 76, 62, 55) for i in range(30)]
    s, _, _ = run(lines, "--apply-effect")
    assert s.switches == 1 and s.stock


if __name__ == "__main__":
    for name, fn in list(globals().items()):
        if name.startswith("test_"):
            fn()
            print("PASS", name)
