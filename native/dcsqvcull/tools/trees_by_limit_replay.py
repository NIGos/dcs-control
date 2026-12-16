"""Offline replay of the N4 rule ([D3D] TreesByLimit, src/trees_by_limit.h) on the `perf:` lines of a DcsQvCull.log.

The module judges every second; the log has one `perf:` line per window (2-10 s) with the window's fps, frame-time
p50/p95, the render thread's busy share and the GPU shares (the adapter's, all processes, and DCS's). Each line is
replayed as that many identical seconds, so the switch count is an estimate of how often the rule would switch in that
flight. The GPU input is the adapter's share (DCS's when the adapter's is n/a), as the module.

Rule (r10 vbgate fix, 2026-12-10, the default): the means of the last --need seconds since the last switch, with at
least 8 in 10 of them judged, as treelim::Step. --streak replays the previous rule (--need judged seconds in a row
each meeting the condition), which never entered in 20261210-0900 vg_cpu. Exit (2026-12-10): back on at window mean
G + shift <= margin / 2 (the trees-on scene GPU-limited), as treelim::BackOn; --exit-g sets another G threshold.

Deciding frame: inside a frame-generation cadence (p50 on k = 2..4 vsyncs of the refresh), the frame of the next faster
cadence below the slowest division seen (p95's k if it is on the grid too), as the governor; else 1000 / fps. In a log
with governor lines, only after the governor logged a cadence (the factorial's FG-off 45 fps is no 2X cadence).

Closed loop (review 3, the default): the log was flown with the trees on, so while the replayed rule holds them stock
each second is moved by the switch's effect: render thread lighter by --rt-effect, GPU heavier by --gpu-effect (default
the worst measured unpinned: 0.96 ms, 2.0 ms). --open-loop replays the flight as flown. --sweep runs the measured
unpinned effect range (RT 0.45-0.96 ms x GPU 1.3-2.0 ms) closed loop and prints one summary per effect. --old-rule
replays the first rule (enter at G >= gpuCost + margin, leave at G <= margin), which bounced by construction.
--pinned: the pinned cost set and its measured effect (r10 vbpin gate, run 20261209-1605 vbpin_p): GPU cost 1.0, RT
cost 0.5, margin 0.5 (TreesByLimitPinned* defaults), effect RT 0.48 / GPU 0.98 ms; explicit options still win.
Own-effect bounces: switches back on whose trees-on scene (the same window on the flown seconds, those flown stock moved
back by the effect) is not GPU-limited (its mean G > margin / 2) or cannot be judged, counted in the summary as
`own-effect`.

Blocks: when the log has the module's mode lines (`trees by limit: on (`, `observe only (`, `off (`; a live-reload A/B
toggling [D3D] TreesByLimit), only the seconds inside an on/observe block are judged and an off line resets the state,
as the module; one `block` line per block then gives its switches and stock share. Without mode lines (or with --all)
the whole flight is one block (the conservative replay for a flight that never had the rule on).

Flown state (2026-12-10): an A/B flight that toggled the trees itself by live reload ("config: ini reloaded ...:
D3D.BillboardPack 272->0" = flown without the spread's hook, the pinned set's stock state) is replayed closed loop both
ways: a second flown stock while the rule holds the trees on is moved back by the effect (the replay of vbpin_p and the
factorial counted those blocks as trees-on seconds before, and bounced on them). BillboardVbSpread 0 freezes and resets
the rule, as the module. Settle: --settle seconds (default 30, treelim::kSettleSec) after a mission (re)start (the first
perf line, and the first after "perf: no frames") are unjudged, as the module after a mission event. --stat trimmed /
median: other window statistics, for comparison only (the module uses the mean).

Usage: python -I trees_by_limit_replay.py DcsQvCull.log [--hz 90] [--need 10] [--dwell 60] [--gpu-cost 2.0]
       [--rt-cost 1.0] [--margin 1.0] [--render-pct 85] [--rt-effect 0.96] [--gpu-effect 2.0] [--pinned] [--open-loop]
       [--sweep] [--old-rule] [--streak] [--all]
Output: one line per switch, one `block` line per block, then a summary line `replay: ...` (with --sweep one summary
per effect).
"""
from __future__ import annotations

import argparse
import re
import sys
from collections import deque
from dataclasses import dataclass, field, replace

PERF = re.compile(
    r"^(\d\d):(\d\d):(\d\d)\.(\d+) perf: fps=([\d.]+) ft p50/p95=([\d.]+)/([\d.]+) ms render-thread busy=(\d+|n/a)%? "
    r"gpu util=(\d+|n/a)%? \(dcs (\d+|n/a)%?\)")
CADENCE_HZ = re.compile(r"governor: cadence [\d.]+ fps \((\d+) Hz")
MODE = re.compile(r"^(\d\d):(\d\d):(\d\d)\.(\d+) trees by limit: (on|observe only|off) \(")
RELOAD_KEY = re.compile(r"D3D\.(BillboardPack|BillboardVbSpread) (\d+)->(\d+)")
NO_FRAMES = re.compile(r" perf: no frames")
ANY_KEY = re.compile(r"(\w+\.\w+) (\d+)->(\d+)")
MAX_DWELL = 600
MAX_WINDOW = 600
MIN_VALID_PER_TEN = 8
MIN_FPS = 10.0
MAX_RT_FRAMES = 3.0  # treelim::kMaxRtFrames (2.0 before 2026-12-16)
PINNED = dict(gpu_cost=1.0, rt_cost=0.5, margin=0.5, rt_effect=0.48, gpu_effect=0.98)


@dataclass
class Rule:
    gpu_cost: float = 2.0
    margin: float = 1.0
    need: int = 10
    dwell: int = 60
    render_pct: int = 85
    rt_cost: float = 1.0
    old: bool = False  # the first rule (bounced by construction), for comparison
    streak: bool = False  # the streak rule (before the r10 vbgate fix), for comparison
    stat: str = "mean"    # the window's statistic: mean, trimmed (drop the 20 % highest and lowest G), median (of G)
    settle: int = 0       # seconds not judged after a reset (flight start, a mission load, a rule switched on)
    exit_g: float = None  # back on at window mean G <= exit_g while stock (None: margin / 2 - shift, as treelim::BackOn)



def module_rule() -> "Rule":
    """The module's rule with the pinned cost set (treelim + the TreesByLimitPinned* defaults): mirror it when they change."""
    return Rule(gpu_cost=1.0, rt_cost=0.5, margin=0.5, need=10, dwell=60, settle=30, exit_g=None)

def window_sec(need: int) -> int:
    return max(1, min(MAX_WINDOW, need))


def min_valid(window: int) -> int:
    return (window * MIN_VALID_PER_TEN + 9) // 10


@dataclass
class State:
    stock: bool = False
    streak: int = 0
    win: deque = field(default_factory=lambda: deque(maxlen=MAX_WINDOW))  # (rt, gpu, budget) or None: moved seconds
    flown: deque = field(default_factory=lambda: deque(maxlen=MAX_WINDOW))  # the same seconds as flown
    last_change: float = -1e9
    dwell: float = 0.0
    switches: int = 0
    bounces: int = 0
    own: int = 0
    events: list = field(default_factory=list)
    last_flown_g: float = None  # the trees-on window mean G at the last decision (a switch's evidence)


def judged(rt: float, gpu: float, budget: float) -> bool:
    return not (rt < 0 or gpu < 0 or budget <= 0 or rt > MAX_RT_FRAMES * budget)


def wants(stock: bool, r: Rule, rt: float, gpu: float, budget: float) -> bool:
    if not judged(rt, gpu, budget):
        return False
    if r.old:
        if stock:
            return rt - gpu <= r.margin or rt < (r.render_pct - 10) / 100.0 * budget
        return rt >= r.render_pct / 100.0 * budget and rt - gpu >= r.gpu_cost + r.margin
    shift = r.gpu_cost + r.rt_cost
    if stock:
        exit_g = r.margin / 2 - shift if r.exit_g is None else r.exit_g  # treelim::BackOn: G + shift <= margin / 2
        return rt - gpu <= exit_g or rt + r.rt_cost < (r.render_pct - 10) / 100.0 * budget
    return rt >= r.render_pct / 100.0 * budget and rt - gpu - shift >= r.margin


def window_means(win: deque, window: int, stat: str = "mean"):
    """The window's (rt, gpu, budget) over the last `window` slots' judged seconds, or None (window not full, fewer than 8
    in 10 judged). stat mean: the means; trimmed: the means of the seconds left after dropping the 20 % with the highest
    and the 20 % with the lowest G = rt - gpu; median: the second(s) of the median G."""
    if len(win) < window:
        return None
    vals = [x for x in list(win)[-window:] if x is not None]
    if len(vals) < min_valid(window):
        return None
    if stat != "mean":
        vals.sort(key=lambda v: v[0] - v[1])
        n = len(vals)
        if stat == "trimmed":
            k = n // 5
            vals = vals[k:n - k]
        else:
            vals = vals[(n - 1) // 2:n // 2 + 1]
    n = len(vals)
    return sum(v[0] for v in vals) / n, sum(v[1] for v in vals) / n, sum(v[2] for v in vals) / n


def window_wants(stock: bool, r: Rule, win: deque) -> bool:
    m = window_means(win, window_sec(r.need), r.stat)
    return m is not None and wants(stock, r, *m)


def step(s: State, r: Rule, rt: float, gpu: float, budget: float, t: float, flown=None) -> str:
    """Mirror of treelim::Step (mode 1). flown: the unmoved second (own-effect count). Returns '', 'stock' or 'on'."""
    if s.dwell <= 0:
        s.dwell = r.dwell
    ok = judged(rt, gpu, budget)
    if r.streak or r.old:
        if not ok:
            s.streak = 0
            return ""
        want = wants(s.stock, r, rt, gpu, budget)
        flown_wants = wants(s.stock, replace(r, exit_g=r.margin / 2), *(flown or (rt, gpu, budget)))
        s.streak = s.streak + 1 if want else 0
        if s.streak < max(1, r.need) or t - s.last_change < s.dwell:
            return ""
    else:
        s.win.append((rt, gpu, budget) if ok else None)
        fl = flown if flown else (rt, gpu, budget)
        s.flown.append(fl if judged(*fl) else None)
        want = window_wants(s.stock, r, s.win)
        # own-effect reference: the trees-on scene GPU-limited (its G <= margin / 2), whatever exit_g
        flown_wants = window_wants(s.stock, replace(r, exit_g=r.margin / 2), s.flown)
        fm = window_means(s.flown, window_sec(r.need), r.stat)
        s.last_flown_g = fm[0] - fm[1] if fm else None
        if not want or t - s.last_change < s.dwell:
            return ""
    bounce = t - s.last_change < 2 * s.dwell
    if bounce:
        s.dwell = min(s.dwell * 2, MAX_DWELL)
        s.bounces += 1
    else:
        s.dwell = max(s.dwell / 2, r.dwell)
    s.stock = not s.stock
    s.streak = 0
    s.win.clear()
    s.flown.clear()
    s.last_change = t
    s.switches += 1
    if not s.stock and not flown_wants:
        s.own += 1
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


def _t(m) -> float:
    return int(m.group(1)) * 3600 + int(m.group(2)) * 60 + int(m.group(3)) + float("0." + m.group(4))


def parse(lines, hz_default: int, follow_modes: bool = True, freeze_keys=()):
    """Perf windows (t, secs, fps, p50, p95, busy, gpu, hz, mode, block, flown stock, frozen, restart). mode: True
    inside an on/observe block, False in an off block, None when the log has no mode lines yet (judged). A mode line
    starts a new block (index in w[9]). freeze_keys: "Section.Key" names (live-reloaded A/B factors) whose non-zero
    value freezes the rule like the spread off (e.g. RtMeasure.EmptySkip2, a research lever adding render-thread work)."""
    lines = list(lines)
    # The flown state of the distant trees (an A/B flight toggles them by live reload): BillboardPack 0 = flown without
    # the spread's hook (the stock state of the pinned set), BillboardVbSpread 0 = nothing to switch (the module freezes
    # the rule). Each key starts at the value its first change leaves.
    keys = {}
    for line in lines:
        if "ini reloaded" in line:
            for k, a, _ in RELOAD_KEY.findall(line):
                keys.setdefault(k, int(a))
    pack, spread = keys.get("BillboardPack", 272), keys.get("BillboardVbSpread", 256)
    hz = hz_default
    prev_t = None
    day = 0.0
    last_raw = None
    mode = None
    block = 0
    others = {k: 0 for k in freeze_keys}
    seen = set()
    for line in lines:
        if "ini reloaded" in line:
            for k, a, _ in ANY_KEY.findall(line):
                if k in freeze_keys and k not in seen:
                    others[k] = int(a)
                    seen.add(k)
    # The deciding frame of a frame-generation cadence only where the module's governor found one: a log with governor
    # lines and no "governor: cadence" line yet is free running (the factorial's FG-off 45 fps with p50 22 ms is no 2X).
    gov_seen = cad_seen = False
    restart = True  # the first perf line, and the first after "no frames" (menu, loading): a mission (re)start
    out = []
    for line in lines:
        m = CADENCE_HZ.search(line)
        if m:
            hz = int(m.group(1))
            cad_seen = True
        if " governor: " in line:
            gov_seen = True
        if "ini reloaded" in line:
            for k, _, b in RELOAD_KEY.findall(line):
                if k == "BillboardPack":
                    pack = int(b)
                else:
                    spread = int(b)
            for k, _, b in ANY_KEY.findall(line):
                if k in freeze_keys:
                    others[k] = int(b)
        if NO_FRAMES.search(line):
            restart = True
            continue
        mm = MODE.match(line) if follow_modes else None
        if mm:
            new = mm.group(5) != "off"
            if new != mode:
                block += 1
            mode = new
            continue
        m = PERF.match(line)
        if not m:
            continue
        raw = _t(m)
        if last_raw is not None and raw < last_raw:
            day += 86400
        last_raw = raw
        t = raw + day
        fps, p50, p95 = float(m.group(5)), float(m.group(6)), float(m.group(7))
        busy = None if m.group(8) == "n/a" else float(m.group(8))
        gpu = m.group(9) if m.group(9) != "n/a" else m.group(10)  # the adapter's share, as the module
        gpu = None if gpu == "n/a" else float(gpu)
        secs = round(t - prev_t) if prev_t is not None else 10
        prev_t = t
        hz_now = hz if (cad_seen or not gov_seen) else 0
        out.append((t, max(1, min(60, secs)), fps, p50, p95, busy, gpu, hz_now, mode, block, pack == 0,
                    spread == 0 or any(others.values()), restart))
        restart = False
    if block:  # the log has mode lines: before the first one the rule was off (the module logs only changes)
        out = [w if w[8] is not None else w[:8] + (False, 0) + w[10:] for w in out]
    return out


def replay(windows, r: Rule, apply_effect: bool, rt_effect=0.96, gpu_effect=2.0):
    """apply_effect: closed loop (a second the replayed rule holds in the other state than the flight flew it is moved
    by the effect: going stock the render thread lighter by rt_effect and the GPU heavier by gpu_effect, back the other
    way for a second flown stock while the rule holds the trees on). Returns (state, judged seconds, stock seconds);
    state.blocks: per block [first t, judged s, stock s, switches, stock at the end]."""
    s = State()
    s.blocks = {}
    s.settle_until = -1.0
    t = 0.0
    judged_s = stock_secs = 0
    cur_block = None

    def reset(s):
        keep = (s.switches, s.bounces, s.own, s.events, s.blocks, s.settle_until)
        s = State()
        s.switches, s.bounces, s.own, s.events, s.blocks, s.settle_until = keep
        return s

    for w in windows:
        tw, secs, fps, p50, p95, busy, gpu, hz = w[:8]
        mode = w[8] if len(w) > 8 else None
        block = w[9] if len(w) > 9 else 0
        flown_stock, frozen, restart = w[10:13] if len(w) > 12 else (False, False, False)
        if restart:  # a mission (re)start: the module's mission event resets the rule; settle before judging again
            s = reset(s)
            s.settle_until = t + r.settle
        if mode is False or frozen:  # an off block or the spread off: the module resets and judges nothing
            if s.stock or s.win or s.streak:
                s = reset(s)
            t += secs
            continue
        if block != cur_block:
            cur_block = block
            s.blocks.setdefault(block, [tw, 0, 0, 0, False])
        b = s.blocks[block]
        valid = fps >= MIN_FPS and busy is not None and gpu is not None
        rt = busy / 100.0 * 1000.0 / fps if valid else -1
        g = gpu / 100.0 * 1000.0 / fps if valid else -1
        bud = budget_ms(fps, p50, p95, hz) if valid else -1
        # the trees-on reading of this second (the own-effect reference): a second flown stock moved back
        on_rt, on_g = (rt + rt_effect, g - gpu_effect) if (valid and flown_stock) else (rt, g)
        for _ in range(secs):
            t += 1
            rr, gg = rt, g
            if valid and apply_effect and s.stock and not flown_stock:
                rr, gg = rt - rt_effect, g + gpu_effect
            elif valid and apply_effect and not s.stock and flown_stock:
                rr, gg = on_rt, on_g
            if t <= s.settle_until:
                rr = gg = -1.0  # settling after a mission start: an unjudged second
            e = step(s, r, rr, gg, bud, t, (on_rt, on_g, bud) if rr >= 0 else (-1.0, -1.0, bud))
            if valid:
                judged_s += 1
                b[1] += 1
                if s.stock:
                    stock_secs += 1
                    b[2] += 1
            if e:
                b[3] += 1
                s.events.append((tw, e, rr, gg, bud, s.last_flown_g))
        b[4] = s.stock
    return s, judged_s, stock_secs


def hms(tw: float) -> str:
    hh, rem = divmod(int(tw) % 86400, 3600)
    return f"{hh:02d}:{rem // 60:02d}:{rem % 60:02d}"


def block_lines(s):
    out = []
    for i, (k, b) in enumerate(sorted(s.blocks.items()), 1):
        share = 100.0 * b[2] / b[1] if b[1] else 0.0
        out.append(f"block {i} ({hms(b[0])}): {b[1]} judged s, switches {b[3]}, stock {b[2]} s ({share:.0f} %)"
                   f"{', ends stock' if b[4] else ''}")
    return out


def summary(windows, s, judged_s, stock_secs, label=""):
    share = 100.0 * stock_secs / judged_s if judged_s else 0.0
    engaged = sum(1 for b in s.blocks.values() if b[2] > 0)
    return (f"replay{label}: {len(windows)} perf lines, {judged_s} judged s, switches {s.switches} (bounces {s.bounces}, "
            f"own-effect {s.own}), stock {stock_secs} s ({share:.1f} %), blocks engaged {engaged} of {len(s.blocks)}")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--hz", type=int, default=90)
    ap.add_argument("--need", type=int, default=10)
    ap.add_argument("--dwell", type=int, default=60)
    ap.add_argument("--gpu-cost", type=float, default=None)
    ap.add_argument("--margin", type=float, default=None)
    ap.add_argument("--render-pct", type=int, default=85)
    ap.add_argument("--rt-cost", type=float, default=None)
    ap.add_argument("--rt-effect", type=float, default=None)
    ap.add_argument("--gpu-effect", type=float, default=None)
    ap.add_argument("--pinned", action="store_true")
    ap.add_argument("--open-loop", action="store_true")
    ap.add_argument("--apply-effect", action="store_true", help="kept for old command lines: closed loop is the default")
    ap.add_argument("--sweep", action="store_true")
    ap.add_argument("--old-rule", action="store_true")
    ap.add_argument("--streak", action="store_true")
    ap.add_argument("--all", action="store_true", help="ignore the mode lines: the whole flight is one block")
    ap.add_argument("--stat", choices=("mean", "trimmed", "median"), default="mean")
    ap.add_argument("--settle", type=int, default=30, help="seconds not judged after a mission (re)start (treelim::kSettleSec)")
    ap.add_argument("--freeze-key", action="append", default=[], help="Section.Key whose non-zero value freezes the rule (repeatable)")
    ap.add_argument("--exit-g", type=float, default=None, help="back on at window mean G <= this (default margin / 2 - shift, as the module)")
    a = ap.parse_args(argv)
    base = dict(PINNED) if a.pinned else dict(gpu_cost=2.0, rt_cost=1.0, margin=1.0, rt_effect=0.96, gpu_effect=2.0)
    for k in base:
        v = getattr(a, k)
        if v is not None:
            base[k] = v
    with open(a.log, encoding="utf-8", errors="replace") as f:
        windows = parse(f, a.hz, not a.all, tuple(a.freeze_key))
    r = Rule(base["gpu_cost"], base["margin"], a.need, a.dwell, a.render_pct, base["rt_cost"], a.old_rule, a.streak,
             a.stat, a.settle, a.exit_g)
    if a.sweep:
        for rte in (0.45, 0.7, 0.96):
            for ge in (1.3, 1.6, 2.0):
                s, judged_s, stock_secs = replay(windows, r, True, rte, ge)
                print(summary(windows, s, judged_s, stock_secs, f" (closed loop, effect RT {rte:.2f} GPU {ge:.2f} ms)"))
        return 0
    s, judged_s, stock_secs = replay(windows, r, not a.open_loop, base["rt_effect"], base["gpu_effect"])
    for (tw, e, rt, g, b, fg) in s.events:
        print(f"{hms(tw)} -> {e}: render thread {rt:.1f} ms, GPU {g:.1f} ms, frame {b:.1f} ms"
              + (f" (trees-on window mean G {fg:.2f} ms)" if fg is not None else ""))
    for line in block_lines(s):
        print(line)
    print(summary(windows, s, judged_s, stock_secs, " (open loop)" if a.open_loop else
                  f" (closed loop, effect RT {base['rt_effect']:.2f} GPU {base['gpu_effect']:.2f} ms)"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
