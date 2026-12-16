"""Longest DPCs of one driver in an ETW trace (dpc_etw.ps1, or any WPR / xperf trace with DPC events).

py -3 -I dpc_etw.py TRACE.etl [--driver nvlddmkm.sys] [--from-process DCS.exe]

Prints: how many DPCs, how many over 1 / 10 / 100 ms, the longest with its routine's offset in the driver, its CPU and its
time after the process start, every DPC over 1 ms, each routine's count and its highest rate in one second (a queue can
also overrun because more is queued: compare the rates of two starts with the headset at the same refresh rate; a hint only, one DPC can empty several
records), and the pairs the nine 0x139 dumps show (a run of 1-35 ms followed by a
longer run of the same routine within 100 ms). Verdict: NORMAL (none over 1 ms), UNUSUAL (over 1 ms), NEAR MISS (100 ms or
more), NO VERDICT (nothing long found, but the trace lost events: the long one may be among them), OVERRUN LENGTH (240 ms or more: the driver's 64-entry queue is full at 90 Hz), NO DATA (no DPC events).
"""
import argparse
import os
import re
import subprocess
import sys

XPERF = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
                     r"Windows Kits\10\Windows Performance Toolkit\xperf.exe")
DPC = re.compile(r"^\s*(DPC|DPCTmr|ThreadDPC),\s*(\d+),\s*(\d+),\s*(\d+),\s*(0x[0-9a-fA-F]+),\s*([^!]+)!")
IMG = re.compile(r"^\s*I-(?:DCStart|DCEnd|Start),\s*\d+,[^,]*\(\s*-?\d+\),\s*(0x[0-9a-fA-F]+),.*", re.I)
PST = re.compile(r"^\s*P-(Start|DCStart),\s*(\d+),\s*(.+?)\s*\(\s*-?\d+\)")


def read(lines, driver, process):
    """(dpcs, base, start): dpcs = [(end us, length us, cpu, address)], base of the driver, start of the process (us)."""
    dpcs, base, start, seen = [], None, None, 0
    for line in lines:
        m = DPC.match(line)
        if m:
            seen += 1
            if m[6].strip().lower() == driver:
                dpcs.append((int(m[2]), int(m[3]), int(m[4]), int(m[5], 16)))
            continue
        if driver in line.lower():
            m = IMG.match(line)
            if m:
                base = int(m[1], 16)
        m = PST.match(line)
        if m and m[1] == "Start" and m[3].strip().lower() == process and start is None:
            start = int(m[2])
    return dpcs, base, start, seen


def verdict(dpcs, seen, lost=False):
    if not seen or not dpcs:
        return "NO DATA"
    worst = max(d[1] for d in dpcs)
    if lost and worst < 100000:
        return "NO VERDICT"
    return "OVERRUN LENGTH" if worst >= 240000 else "NEAR MISS" if worst >= 100000 else "UNUSUAL" if worst > 1000 else "NORMAL"


def pairs(dpcs):
    """A run of 1-35 ms, then a longer one of the same routine beginning within 100 ms: (first, second)."""
    out, last = [], {}
    for d in sorted(dpcs):
        if d[1] < 1000:
            continue
        p = last.get(d[3])
        if p and 1000 <= p[1] <= 35000 and d[1] > p[1] and (d[0] - d[1]) - p[0] <= 100000:
            out.append((p, d))
        last[d[3]] = d
    return out


def rates(dpcs):
    """[(address, count, most in one second, longest us)], the most frequent first."""
    by = {}
    for e, n, _, a in dpcs:
        c = by.setdefault(a, [0, {}, 0])
        c[0] += 1
        c[1][e // 1000000] = c[1].get(e // 1000000, 0) + 1
        c[2] = max(c[2], n)
    return sorted(((a, c[0], max(c[1].values()), c[2]) for a, c in by.items()), key=lambda r: -r[1])


def report(dpcs, base, start, seen, driver, lost=False):
    def name(a):
        return f"{driver}+0x{a - base:x}" if base else f"0x{a:x}"

    t0 = start or 0
    ref = "after the process start" if start is not None else "into the trace"
    out = [f"{seen} DPC events, {len(dpcs)} of {driver}; over 1 ms {sum(d[1] > 1000 for d in dpcs)}, "
           f"over 10 ms {sum(d[1] > 10000 for d in dpcs)}, over 100 ms {sum(d[1] > 100000 for d in dpcs)}"]
    if dpcs:
        for label, rows in (("longest", [max(dpcs, key=lambda d: d[1])]), ("over 1 ms", [d for d in dpcs if d[1] > 1000][:200])):
            for e, n, cpu, a in rows:
                out.append(f"{label}: {n / 1000:.3f} ms, {name(a)}, CPU {cpu}, ended {(e - t0) / 1e6:.3f} s {ref}")
    for a, n, most, longest in rates(dpcs):
        out.append(f"routine {name(a)}: {n} times, at most {most} in one second, longest {longest / 1000:.3f} ms")
    for p, d in pairs(dpcs):
        out.append(f"pair as in the dumps: {p[1] / 1000:.1f} ms then {d[1] / 1000:.1f} ms of {name(d[3])} on CPU {d[2]}")
    out.append("verdict: " + verdict(dpcs, seen, lost))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("trace")
    ap.add_argument("--driver", default="nvlddmkm.sys")
    ap.add_argument("--from-process", default="DCS.exe")
    a = ap.parse_args()
    for lost in (False, True):  # xperf refuses a trace with lost events unless told to tolerate them (-tle)
        p = subprocess.Popen([XPERF, "-i", a.trace] + ["-tle"] * lost + ["-a", "dumper"], stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, text=True, encoding="utf-8", errors="replace")
        r = read(p.stdout, a.driver.lower(), a.from_process.lower())
        if not p.wait():
            break
    else:
        print("xperf could not read the trace")
        return 2
    if lost:
        print("the trace lost events")
    print("\n".join(report(*r, a.driver.lower(), lost)))
    return {"NORMAL": 0, "UNUSUAL": 1, "NEAR MISS": 10, "OVERRUN LENGTH": 11}.get(verdict(r[0], r[3], lost), 2)


if __name__ == "__main__":
    sys.exit(main())
