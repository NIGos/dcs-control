"""Self-test of gen_hook_sigs.py's carried-forward --check (header kept at an
older analysed build, installed DCS newer). Needs the installed DCS (read
only); skipped when it is not found or when the manifest is not newer than
the header.

    python tools/test_gen_hook_sigs_check.py
"""
from __future__ import annotations

import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import dcs_sig  # noqa: E402
import gen_hook_sigs as g  # noqa: E402

SRC = os.path.join(HERE, "..", "src")


def run(manifest, header_text, ng_text, bin_dir):
    hdr = g.parse_header(header_text)
    errors, _ = g.carried_forward_check(manifest, hdr, bin_dir, ng_text)
    src_errors, _ = g.check_sources(os.path.abspath(SRC), hdr["locs"], hdr["hashes"])
    return errors + src_errors


def main():
    bin_dir = dcs_sig.find_dcs_bin()
    if not bin_dir:
        print("SKIP: DCS not installed")
        return 0
    manifest = json.load(open(os.path.join(HERE, "hooks_manifest.json"), encoding="utf-8"))
    header = open(os.path.join(SRC, "hook_sigs.h"), encoding="utf-8").read()
    ng = open(os.path.join(SRC, "ng_build.h"), encoding="utf-8").read()
    hdr = g.parse_header(header)
    if not any(int(manifest["dcs_build"].get(m, {}).get("timestamp", "0"), 16) > ts for m, ts, _ in hdr["modules"]):
        print("SKIP: the manifest is not newer than the header")
        return 0
    fails = 0

    def case(name, text, ngt, want_fail, needle=None):
        nonlocal fails
        errs = run(manifest, text, ngt, bin_dir)
        ok = bool(errs) == want_fail and (needle is None or any(needle in e for e in errs))
        print(("ok   " if ok else "FAIL ") + name + ("" if ok else f": {errs[:3]}"))
        fails += not ok

    assert len(hdr["locs"]) == 58 and len(hdr["hashes"]) == 11, (len(hdr["locs"]), len(hdr["hashes"]))
    case("header as committed passes", header, ng, False)
    # A function gate hash one bit off: the relocated location must be lost.
    t = header.replace("0x5a6cfffb0b8aa8adull", "0x5a6cfffb0b8aa8acull", 1)
    case("allocate fnHash changed -> not found", t, ng, True, "NG.StructBufferManager.allocate")
    # A moved location's pattern made to match nothing.
    t = header.replace('"48 89 5C 24 08 48 89 6C 24 18 48 89 74 24 20 57 41 54 41 55 41 56 41 57 48 83 EC 50 41 8B E8"',
                       '"48 89 5C 24 08 48 89 6C 24 18 48 89 74 24 20 57 41 54 41 55 41 56 41 57 48 83 EC 50 41 8B E9"', 1)
    case("scan pattern changed -> not found", t, ng, True, "NG.StructBufferManager.scan")
    # A recorded RVA the sources do not pass.
    t = header.replace('{"NG.ShadowMapRenderable.vtbl", 0, kVtable, 0x59828u', '{"NG.ShadowMapRenderable.vtbl", 0, kVtable, 0x59820u', 1)
    case("header RVA differs from the source constant", t, ng, True, "NG_ShadowMapRenderable_vtbl")
    # A CodeIs hash's masked value wrong (dx11backend, exact match stays) and exact one wrong.
    t = header.replace("0xd7c1df3dc2fb5bccull, 0x49de9789dd38da6bull", "0xd7c1df3dc2fb5bcdull, 0x49de9789dd38da6bull", 1)
    case("setTexture CodeIs hash changed", t, ng, True, "setTexture")
    # ng_build.h's 2.9.32 drawShadow hash wrong: the rescue and the CodeIs must both fail.
    n2 = ng.replace("0xb2b3d868d0193ae9ull", "0xb2b3d868d0193ae8ull", 1)
    case("ng_build drawShadow 2.9.32 hash changed", header, n2, True, "drawShadow")
    # ng_build.h's moved table disagreeing with the resolution.
    n2 = ng.replace("{0x443e0, 0x44710}", "{0x443e0, 0x44720}", 1)
    case("ng_build kMoved2932 row wrong", header, n2, True, "kMoved2932")
    assert re.search(r"kStamp2932 = 0x6ae72a12u", ng)
    print(f"{fails} failed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
