"""Self-test of extract_stock_dxbc.py on a synthetic archive (no DCS needed):

    py -3 -I tools/test_extract_stock_dxbc.py [--fxo <DCS>\\Bazar\\shaders\\fxo\\fxo.edcz]

With --fxo it also extracts the real stock kernels into a temporary folder and checks each one's SHEX code chunk
against the hash the lever keys on (chain_fast.h kStock): the kernels DCS ships are still the ones the levers match.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import extract_stock_dxbc as esd  # noqa: E402

FAILS = []


def check(ok, what):
    print(("PASS " if ok else "FAIL ") + what)
    if not ok:
        FAILS.append(what)


def dxbc(code: bytes, tag: bytes = b"SHEX") -> bytes:
    """A minimal DXBC container with one code chunk."""
    chunk = tag + struct.pack("<I", len(code)) + code
    total = 32 + 4 + len(chunk)
    return b"DXBC" + bytes(16) + struct.pack("<III", 1, total, 1) + struct.pack("<I", 36) + chunk


def fnv64(b: bytes) -> int:
    h = 0xCBF29CE484222325
    for x in b:
        h = ((h ^ x) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def shex(blob: bytes) -> bytes:
    (count,) = struct.unpack_from("<I", blob, 28)
    for i in range(count):
        (off,) = struct.unpack_from("<I", blob, 32 + 4 * i)
        if blob[off:off + 4] in (b"SHEX", b"SHDR"):
            (n,) = struct.unpack_from("<I", blob, off + 4)
            return blob[off + 8:off + 8 + n]
    return b""


def synthetic(zstandard):
    a, b, c = dxbc(b"\x01" * 40), dxbc(b"\x02" * 24, b"SHDR"), dxbc(b"\x03" * 8)
    z = zstandard.ZstdCompressor()
    # frame 1: a header, then a and b; frame 2: c; then the archive's index (zeros), as fxo.edcz has it
    data = z.compress(b"\x08\x00key\x00" + a + b"pad" + b) + z.compress(b"hdr" + c) + bytes(64)
    md5 = {n: hashlib.md5(x).hexdigest() for n, x in (("a", a), ("b", b), ("c", c))}
    with tempfile.TemporaryDirectory() as out:
        found = esd.extract(data, out, {md5["a"], md5["c"]}, zstandard)
        check(set(found) == {md5["a"], md5["c"]}, "synthetic: the asked containers of both frames are found")
        check(open(found[md5["c"]], "rb").read() == c, "synthetic: written byte for byte, named by MD5")
        check(not os.path.exists(os.path.join(out, md5["b"] + ".dxbc")), "synthetic: a container not asked for is not written")
        found = esd.extract(data, out, {md5["b"], "0" * 32}, zstandard)
        check(set(found) == {md5["b"]}, "synthetic: a container not in the archive is not found (the trailing index stops the scan)")
    check(list(esd.containers(b"xxDXBC" + bytes(30))) == [], "synthetic: a truncated container is skipped")


def real(fxo, zstandard):
    # chain_fast.h kStock: SHEX bytes and FNV, whole blob bytes and FNV
    kstock = {"7fa44bc571591d74ca45a2e8eb14de88": (1372, 0x3A961ECF10C7E115, 2024, 0xC8B2A05B6A81E1A7),
              "e04d8a271d158223394c66f6bb4ad4f5": (528, 0x56F4964D4F876CFD, 1780, 0xF565E9B09C8023C3),
              "e492c7c173036520cf5b41c1021bd63d": (1320, 0x6316A28A1FD496CC, 1968, 0xDC6442A28065E94C)}
    with open(fxo, "rb") as fh:
        data = fh.read()
    with tempfile.TemporaryDirectory() as out:
        found = esd.extract(data, out, set(esd.STOCK), zstandard)
        check(set(found) == set(esd.STOCK), f"{fxo}: every stock kernel found ({len(found)} of {len(esd.STOCK)})")
        for md5, (sn, sh, bn, bh) in kstock.items():
            if md5 not in found:
                continue
            blob = open(found[md5], "rb").read()
            code = shex(blob)
            check(len(code) == sn and fnv64(code) == sh and len(blob) == bn and fnv64(blob) == bh,
                  f"{esd.STOCK[md5]}: SHEX and blob as chain_fast.h kStock records")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--fxo")
    a = ap.parse_args()
    try:
        import zstandard
    except ImportError:
        print("SKIP the zstandard package is not installed")
        return 0
    synthetic(zstandard)
    if a.fxo:
        real(a.fxo, zstandard)
    print(f"{len(FAILS)} failure(s)")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
