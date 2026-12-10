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


def run(lines, *args, rule=None, rt_effect=0.96, gpu_effect=2.0):
    with tempfile.NamedTemporaryFile("w", suffix=".log", delete=False, encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
        name = f.name
    try:
        with open(name, encoding="utf-8") as fh:
            w = tr.parse(fh, 90)
        return tr.replay(w, rule or tr.Rule(), "--apply-effect" in args, rt_effect, gpu_effect)
    finally:
        os.unlink(name)


PILOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "trees_by_limit_pilot_2026-12-06.txt")
EFFECTS = [(rt, g) for rt in (0.45, 0.7, 0.96) for g in (1.3, 1.6, 2.0)]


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


def test_edge_old_rule_bounces_new_does_not():
    # Review 3: a steady 3X scene at the old rule's entry edge (RT 30.0 ms, GPU 27.0 ms: G = 3.0 = 2 + 1). Closed loop
    # with the worst measured effect (2.96 ms) the old rule leaves at once (G 0.04 <= 1): own-effect bounces.
    old_edge = [line(8 * 3600 + 10 * i, 30.0, 33.3, 33.4, 90, 81, 75) for i in range(60)]
    s, _, _ = run(old_edge, "--apply-effect", rule=tr.Rule(old=True))
    assert s.own >= 1 and s.switches >= 2, (s.switches, s.own, s.events)
    # The new rule at its own edge (GPU 25.67 ms: G = 4.33 >= 3 + 1): one switch, held, for every measured effect.
    new_edge = [line(8 * 3600 + 10 * i, 30.0, 33.3, 33.4, 90, 77, 70) for i in range(60)]
    for rte, ge in EFFECTS:
        s, _, stock = run(new_edge, "--apply-effect", rt_effect=rte, gpu_effect=ge)
        assert s.switches == 1 and s.own == 0 and s.stock, (rte, ge, s.events)
    # And at the old edge the new rule does not go stock at all (the switch would close the gap).
    s, _, _ = run(old_edge, "--apply-effect")
    assert s.switches == 0, s.events


def test_pilot_flight_closed_loop():
    # The pilot's 2026-12-06 flight (perf: and governor lines of its DcsQvCull.log), closed loop over the measured
    # effect range: no switch back caused by the rule's own effect, and fewer switches than the first rule.
    with open(PILOT, encoding="utf-8") as fh:
        w = tr.parse(fh, 90)
    assert len(w) == 41
    for rte, ge in EFFECTS:
        s, judged, _ = tr.replay(w, tr.Rule(), True, rte, ge)
        old, _, _ = tr.replay(w, tr.Rule(old=True), True, rte, ge)
        assert judged == 481 and s.own == 0, (rte, ge, s.events)
        assert s.switches <= old.switches and s.switches == 2, (rte, ge, s.switches, old.switches)


PIN = tr.Rule(gpu_cost=1.0, rt_cost=0.5, margin=0.25)


def scatter(t0, n, gpus, step=2):
    # 2-s perf lines at 50 fps (20 ms frame), render thread 97 % = 19.4 ms, the adapter's GPU cycling through gpus
    return [line(t0 + step * i, 50.0, 19.9, 22.0, 97, gpus[i % len(gpus)], 70) for i in range(n)]


def test_window_enters_where_streak_never_did():
    # r10 vbgate 20261210-0900 vg_cpu: G scatters around the entry (here 1.4 / 1.8 / 2.0 / 1.6 / 2.6 ms, mean 1.88):
    # never 10 s in a row at the pinned entry (1.75), but the 10-s mean is: one switch, held on the pinned effect.
    lines = scatter(8 * 3600, 300, [90, 88, 87, 89, 84])
    s, judged, stock = run(lines, "--apply-effect", rule=PIN, rt_effect=0.48, gpu_effect=0.98)
    assert s.switches == 1 and s.stock and s.own == 0 and stock > 0.95 * judged, (s.switches, s.events)
    old = tr.Rule(gpu_cost=1.0, rt_cost=0.5, margin=0.25, streak=True)
    s, _, _ = run(lines, "--apply-effect", rule=old, rt_effect=0.48, gpu_effect=0.98)
    assert s.switches == 0, s.events
    # 0.2 ms lower (mean 1.68 < 1.75): never.
    s, _, _ = run(scatter(8 * 3600, 300, [91, 89, 88, 90, 85]), "--apply-effect", rule=PIN, rt_effect=0.48, gpu_effect=0.98)
    assert s.switches == 0, s.events


def test_window_needs_8_of_10_judged():
    # 2-s lines; every fifth line under 10 fps (unjudged): 8 of 10 judged, still decides. Every other line (from an
    # unjudged first line, replayed as 10 s): never.
    lines = []
    for i in range(100):
        fps = 5.0 if i % 5 == 4 else 50.0
        lines.append(line(8 * 3600 + 2 * i, fps, 19.9, 22.0, 97, 84, 70))
    s, _, _ = run(lines, rule=PIN)
    assert s.switches == 1 and s.stock, s.events
    lines = [line(8 * 3600 + 2 * i, 50.0 if i % 2 else 5.0, 19.9, 22.0, 97, 84, 70) for i in range(100)]
    s, _, _ = run(lines, rule=PIN)
    assert s.switches == 0, s.events


def mode_line(t, what):
    hh, rem = divmod(t, 3600)
    return f"{hh:02d}:{rem // 60:02d}:{rem % 60:02d}.000 trees by limit: {what} ([D3D] TreesByLimit=x): ..."


def test_mode_blocks():
    # A live-reload A/B: rule off, on 120 s, off 120 s, on 120 s. Only the on blocks are judged; off resets.
    t0 = 8 * 3600
    lines = scatter(t0, 60, [84])
    lines += [mode_line(t0 + 119, "on")] + scatter(t0 + 120, 60, [84])
    lines += [mode_line(t0 + 239, "off")] + scatter(t0 + 240, 60, [84])
    lines += [mode_line(t0 + 359, "on")] + scatter(t0 + 360, 60, [84])
    s, judged, stock = run(lines, rule=PIN)
    assert len(s.blocks) == 2 and all(b[3] == 1 and b[2] > 0 for b in s.blocks.values()), s.blocks
    assert judged == 240 and s.switches == 2, (judged, s.switches)
    # Without mode lines (--all) the whole flight is one block.
    with tempfile.NamedTemporaryFile("w", suffix=".log", delete=False, encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
        name = f.name
    try:
        with open(name, encoding="utf-8") as fh:
            w = tr.parse(fh, 90, follow_modes=False)
    finally:
        os.unlink(name)
    s, judged, _ = tr.replay(w, PIN, False)
    assert len(s.blocks) == 1 and judged == 488 and s.switches == 1, (s.blocks, judged, s.switches)


# The r10 vbgate MUST set (fixed 2026-12-10 before the replay of the exit change; the six flight logs on this PC, skipped
# where they are absent): the module's rule (tr.module_rule(): pinned costs, settle, exit, dwell as treelim) closed loop
# with the measured pinned effect (RT 0.48 / GPU 0.98 ms).
RUNS = os.environ.get("TREES_REPLAY_RUNS", r"E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs")
MUST_LOGS = {
    "vg_cpu": r"20261210-0900\rig\vbgate_vg_cpu_1210-0901_off\DcsQvCull.log",
    "vbpin_p": r"20261209-1605\rig\vbpin_vbpin_p_1209-1605_off\DcsQvCull.log",
    "vg_dlss": r"20261210-0900\rig\vbgate_vg_dlss_1210-0901_off\DcsQvCull.log",
    "vg_fg": r"20261210-0900\rig\vbgate_vg_fg_1210-0901_off\DcsQvCull.log",
    "k2trees": r"20261209-1038\rig\k2trees_k2trees_1209-1103_off\DcsQvCull.log",
    "factorial": r"20261209-0958\rig\factorial_factorial_1209-0959_off\DcsQvCull.log",
}


def must_replay(name):
    p = os.path.join(RUNS, MUST_LOGS[name])
    if not os.path.exists(p):
        print("SKIP", name, "(log not on this PC)")
        return None
    with open(p, encoding="utf-8", errors="replace") as fh:
        w = tr.parse(fh, 90)
    return tr.replay(w, tr.module_rule(), True, 0.48, 0.98)


def test_must_set_real_logs():
    r = must_replay("vg_cpu")  # switches in >= 5 of 6 ON blocks, 0 bounces
    if r:
        s = r[0]
        eng = sum(1 for b in s.blocks.values() if b[2] > 0)
        assert len(s.blocks) == 6 and eng >= 5 and s.bounces == 0, (eng, s.bounces, s.events)
    r = must_replay("vbpin_p")  # enter and hold, 0 bounces
    if r:
        s, judged, stock = r
        assert s.switches == 1 and s.stock and s.events[0][1] == "stock" and s.bounces == 0, s.events
        assert stock > 0.9 * judged, (stock, judged)
    for name in ("vg_dlss", "vg_fg", "k2trees"):  # never
        r = must_replay(name)
        if r:
            assert r[0].switches == 0, (name, r[0].events)
    r = must_replay("factorial")  # 0 own-effect bounces; stock only on a trees-on 10-s window mean G >= 1.75 ms
    if r:
        s = r[0]
        assert s.own == 0, s.events
        assert all(e[5] is not None and e[5] >= 1.75 - 1e-9 for e in s.events if e[1] == "stock"), s.events


if __name__ == "__main__":
    for name, fn in list(globals().items()):
        if name.startswith("test_"):
            fn()
            print("PASS", name)
