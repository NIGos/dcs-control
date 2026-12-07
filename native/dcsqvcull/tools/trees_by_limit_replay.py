"""Offline replay of the N4 rule ([D3D] TreesByLimit, src/trees_by_limit.h) on the `perf:` lines of a DcsQvCull.log.

The module judges every second; the log has one `perf:` line per window (10 s by default) with the window's fps,
frame-time p50/p95, the render thread's busy share and DCS's GPU share. Each line is replayed as that many identical
seconds, so the switch count is an estimate of how often the rule would switch in that flight (a lower bound of the
flapping risk inside a window, an upper bound of the reaction time).

Deciding frame: inside a frame-generation cadence (p50 on k = 2..4 vsyncs of the refresh), the frame of the next faster
cadence below the slowest division seen (p95's k if it is on the grid too), as the governor; else 1000 / fps.

Closed loop (review 3, the default): the log was flown with the trees on, so while the replayed rule holds them stock
each second is moved by the switch's effect: render thread lighter by --rt-effect, GPU heavier by --gpu-effect (default
the worst measured: 0.96 ms, 2.0 ms). --open-loop replays the flight as flown (the first replay's mode). --sweep runs the
measured effect range (RT 0.45-0.96 ms x GPU 1.3-2.0 ms) closed loop and prints one summary per effect. --old-rule
replays the first rule (enter at G >= gpuCost + margin, leave at G <= margin), which bounced by construction.
Own-effect bounces: switches back that the open-loop replay of the same rule does not take at that moment (the scene did
not ask for them; only the rule's own effect did), counted in the summary as `own-effect`.

Usage: python -I trees_by_limit_replay.py DcsQvCull.log [--hz 90] [--need 10] [--dwell 60] [--gpu-cost 2.0]
       [--rt-cost 1.0] [--margin 1.0] [--render-pct 85] [--rt-effect 0.96] [--gpu-effect 2.0] [--open-loop] [--sweep]
       [--old-rule]
Output: one line per switch, then a summary line `replay: ...` (with --sweep one summary per effect).
"""
from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass, field

PERF = re.compile(
    r"^(\d\d):(\d\d):(\d\d)\.(\d+) perf: fps=([\d.]+) ft p50/p95=([\d.]+)/([\d.]+) ms render-thread busy=(\d+|n/a)%? "
    r"gpu util=(\d+|n/a)%? \(dcs (\d+|n/a)%?\)")
CADENCE_HZ = re.compile(r"governor: cadence [\d.]+ fps \((\d+) Hz")
MAX_DWELL = 600
MIN_FPS = 10.0
MAX_RT_FRAMES = 2.0


@dataclass
class Rule:
    gpu_cost: float = 2.0
    margin: float = 1.0
    need: int = 10
    dwell: int = 60
    render_pct: int = 85
    rt_cost: float = 1.0
    old: bool = False  # the first rule (bounced by construction), for comparison


@dataclass
class State:
    stock: bool = False
    streak: int = 0
    last_change: float = -1e9
    dwell: float = 0.0
    switches: int = 0
    bounces: int = 0
    events: list = field(default_factory=list)


def step(s: State, r: Rule, rt: float, gpu: float, budget: float, t: float) -> str:
    """Mirror of treelim::Step (mode 1). Returns '', 'stock' or 'on'."""
    want = wants(s.stock, r, rt, gpu, budget)
    return advance(s, r, rt, gpu, budget, t, want)


def wants(stock: bool, r: Rule, rt: float, gpu: float, budget: float) -> bool:
    if rt < 0 or gpu < 0 or budget <= 0 or rt > MAX_RT_FRAMES * budget:
        return False
    if r.old:
        if stock:
            return rt - gpu <= r.margin or rt < (r.render_pct - 10) / 100.0 * budget
        return rt >= r.render_pct / 100.0 * budget and rt - gpu >= r.gpu_cost + r.margin
    shift = r.gpu_cost + r.rt_cost
    if stock:
        return rt - gpu <= r.margin / 2 or rt + r.rt_cost < (r.render_pct - 10) / 100.0 * budget
    return rt >= r.render_pct / 100.0 * budget and rt - gpu - shift >= r.margin


def advance(s: State, r: Rule, rt: float, gpu: float, budget: float, t: float, want: bool) -> str:
    if s.dwell <= 0:
        s.dwell = r.dwell
    if rt < 0 or gpu < 0 or budget <= 0 or rt > MAX_RT_FRAMES * budget:
        s.streak = 0
        return ""
    s.streak = s.streak + 1 if want else 0
    if s.streak < max(1, r.need) or t - s.last_change < s.dwell:
        return ""
    bounce = t - s.last_change < 2 * s.dwell
    if bounce:
        s.dwell = min(s.dwell * 2, MAX_DWELL)
        s.bounces += 1
    else:
        s.dwell = max(s.dwell / 2, r.dwell)
    s.stock = not s.stock
    s.streak = 0
    s.last_change = t
    s.switches += 1
    return "stock" if s.stock else "on"


def on_grid(ms: float, hz: int) -> int:
    slots = ms * hz / 1000.0
    k = int(slots + 0.5)
    return k if 2 <= k <= 4 and abs(slots - k) <= 0.3 else 0


def budget_ms(fps: float, p50: float, p95: float, hz: int) -> float:
    k50 = on_grid(p50, hz)
    if k50 and fps <= 1.04 * hz / 2:
        slow = max(k50, on_grid(p95, hz))
        return 1000.0 * (slow - 1) / hz
    return 1000.0 / fps if fps > 0 else -1


def parse(lines, hz_default: int):
    hz = hz_default
    prev_t = None
    out = []
    for line in lines:
        m = CADENCE_HZ.search(line)
        if m:
            hz = int(m.group(1))
        m = PERF.match(line)
        if not m:
            continue
        hh, mm, ss = int(m.group(1)), int(m.group(2)), int(m.group(3))
        t = hh * 3600 + mm * 60 + ss + float("0." + m.group(4))
        if prev_t is not None and t < prev_t:
            t += 86400
        fps, p50, p95 = float(m.group(5)), float(m.group(6)), float(m.group(7))
        busy = None if m.group(8) == "n/a" else float(m.group(8))
        gpu = m.group(9) if m.group(9) != "n/a" else m.group(10)  # the adapter's share, as the module
        gpu = None if gpu == "n/a" else float(gpu)
        secs = round(t - prev_t) if prev_t is not None else 10
        prev_t = t
        out.append((t, max(1, min(60, secs)), fps, p50, p95, busy, gpu, hz))
    return out


def replay(windows, r: Rule, apply_effect: bool, rt_effect=0.96, gpu_effect=2.0):
    """apply_effect: closed loop (the seconds are moved by the effect while stock). s.own counts own-effect bounces:
    switches back whose condition the flown (unmoved) second did not meet."""
    s = State()
    s.own = 0
    t = 0.0
    judged = stock_secs = 0
    for (tw, secs, fps, p50, p95, busy, gpu, hz) in windows:
        valid = fps >= MIN_FPS and busy is not None and gpu is not None
        rt = busy / 100.0 * 1000.0 / fps if valid else -1
        g = gpu / 100.0 * 1000.0 / fps if valid else -1
        b = budget_ms(fps, p50, p95, hz) if valid else -1
        for _ in range(secs):
            t += 1
            rr, gg = rt, g
            if valid and apply_effect and s.stock:
                rr, gg = rt - rt_effect, g + gpu_effect
            flown_wants = wants(s.stock, r, rt, g, b)
            e = step(s, r, rr, gg, b, t)
            if e == "on" and not flown_wants:
                s.own += 1
            if valid:
                judged += 1
                stock_secs += 1 if s.stock else 0
            if e:
                s.events.append((tw, e, rr, gg, b))
    return s, judged, stock_secs


def summary(windows, s, judged, stock_secs, label=""):
    share = 100.0 * stock_secs / judged if judged else 0.0
    return (f"replay{label}: {len(windows)} perf lines, {judged} judged s, switches {s.switches} (bounces {s.bounces}, "
            f"own-effect {s.own}), stock {stock_secs} s ({share:.1f} %)")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--hz", type=int, default=90)
    ap.add_argument("--need", type=int, default=10)
    ap.add_argument("--dwell", type=int, default=60)
    ap.add_argument("--gpu-cost", type=float, default=2.0)
    ap.add_argument("--margin", type=float, default=1.0)
    ap.add_argument("--render-pct", type=int, default=85)
    ap.add_argument("--rt-cost", type=float, default=1.0)
    ap.add_argument("--rt-effect", type=float, default=0.96)
    ap.add_argument("--gpu-effect", type=float, default=2.0)
    ap.add_argument("--open-loop", action="store_true")
    ap.add_argument("--apply-effect", action="store_true", help="kept for old command lines: closed loop is the default")
    ap.add_argument("--sweep", action="store_true")
    ap.add_argument("--old-rule", action="store_true")
    a = ap.parse_args(argv)
    with open(a.log, encoding="utf-8", errors="replace") as f:
        windows = parse(f, a.hz)
    r = Rule(a.gpu_cost, a.margin, a.need, a.dwell, a.render_pct, a.rt_cost, a.old_rule)
    if a.sweep:
        for rte in (0.45, 0.7, 0.96):
            for ge in (1.3, 1.6, 2.0):
                s, judged, stock_secs = replay(windows, r, True, rte, ge)
                print(summary(windows, s, judged, stock_secs, f" (closed loop, effect RT {rte:.2f} GPU {ge:.2f} ms)"))
        return 0
    s, judged, stock_secs = replay(windows, r, not a.open_loop, a.rt_effect, a.gpu_effect)
    for (tw, e, rt, g, b) in s.events:
        hh, rem = divmod(int(tw) % 86400, 3600)
        print(f"{hh:02d}:{rem // 60:02d}:{rem % 60:02d} -> {e}: render thread {rt:.1f} ms, GPU {g:.1f} ms, frame {b:.1f} ms")
    print(summary(windows, s, judged, stock_secs, " (open loop)" if a.open_loop else
                  f" (closed loop, effect RT {a.rt_effect:.2f} GPU {a.gpu_effect:.2f} ms)"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
