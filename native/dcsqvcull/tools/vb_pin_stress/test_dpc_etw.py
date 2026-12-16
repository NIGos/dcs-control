"""Offline tests of dpc_etw.py's reading (no trace needed): py -3 -I test_dpc_etw.py"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dpc_etw as d  # noqa: E402

HEAD = ["                    DPC,  TimeStamp, ElapsedTime, CPU,        ServiceAddr,            Image!Function",
        "              I-DCStart,          0,          System (   4), 0xfffff80100000000, 0xfffff80106000000, 0x0, 0x0, 0x0, \"nvlddmkm.sys\", , ",
        "              P-DCStart,          0,          DCS.exe (   9),       1, 1, 0x0, 0x0",
        "                P-Start,    1000000,          DCS.exe (1234),       1, 1, 0x0, 0x0"]


def dpc(t, n, cpu=0, off=0xF1A90, drv="nvlddmkm.sys", kind="DPC"):
    a = 0xFFFFF80100000000 + off
    return f"                    {kind},    {t},    {n},   {cpu}, 0x{a:x},     {drv}!0x{a:x}"


def run(*rows):
    return d.read(HEAD + list(rows), "nvlddmkm.sys", "dcs.exe")


fails = 0


def check(ok, what):
    global fails
    print(("PASS " if ok else "FAIL ") + what)
    fails += not ok


r = run(dpc(2000000, 400), dpc(2000500, 5000, drv="dxgkrnl.sys"), dpc(2001000, 7, kind="DPCTmr"))
check(len(r[0]) == 2 and r[1] == 0xFFFFF80100000000 and r[2] == 1000000 and r[3] == 3, "driver, base, the process start (not the rundown's), other drivers counted apart")
check(d.verdict(r[0], r[3]) == "NORMAL", "0.4 ms: normal, another driver's 5 ms is not ours")
r = run(dpc(2000000, 21), dpc(2040000, 34500), dpc(2560000, 500000))
check(d.verdict(r[0], r[3]) == "OVERRUN LENGTH" and len(d.pairs(r[0])) == 1, "the dumps' pattern: 34.5 ms then 500 ms, one pair")
check(any("+0xf1a90" in x and "500.000 ms" in x and "1.560 s after" in x for x in d.report(*r, "nvlddmkm.sys")), "the longest with its offset and its time after the start")
check(d.verdict(run(dpc(1, 120000))[0], 1) == "NEAR MISS" and d.verdict(run(dpc(1, 1400))[0], 1) == "UNUSUAL", "120 ms near miss, 1.4 ms unusual")
check(d.verdict(*[run()[i] for i in (0, 3)]) == "NO DATA", "a trace without DPC events is NO DATA, never NORMAL")
check(d.verdict(run(dpc(1, 400))[0], 1, True) == "NO VERDICT" and d.verdict(run(dpc(1, 120000))[0], 1, True) == "NEAR MISS", "events lost: never NORMAL, a long one still counts")
check(not d.pairs(run(dpc(2040000, 34500), dpc(9000000, 500000))[0]), "seconds apart: no pair")
r = run(dpc(2000000, 5), dpc(2000100, 7), dpc(3000100, 2), dpc(3000200, 9, off=0x10))
check(d.rates(r[0]) == [(0xFFFFF80100000000 + 0xF1A90, 3, 2, 7), (0xFFFFF80100000000 + 0x10, 1, 1, 9)], "each routine's count, highest rate in one second, longest")
print(f"{fails} failure(s)")
sys.exit(1 if fails else 0)
