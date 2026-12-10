"""Copies DCS's own stock compute kernels out of Bazar\\shaders\\fxo\\fxo.edcz for the offline tests that compare
against them (they SKIP without them):

    py -3 -I tools/extract_stock_dxbc.py --fxo <DCS>\\Bazar\\shaders\\fxo\\fxo.edcz --out DIR [--md5 HEX ...]

fxo.edcz is a sequence of zstd frames (one per effect; an index follows the last frame) whose payloads hold DXBC
containers. Every container whose MD5 is asked for is written as DIR\\<md5>.dxbc, the name the tests read:
  QV_R34_STOCK_DIR  chain_fast_test.h   instancemanager2 calcoffsets / calccounters, airflowcomputetiles computeOffsets
  QV_R36_STOCK_DIR  shader_fast_test.h  grass2 grassPrepareCullDataTech, the IM2 clear
  QV_ASUB_DXBC      asub_grid_test.h    addsubobjects
The archive is only read. The bytecode is ED's: DIR belongs in artifacts\\ or .cache\\ (ignored by git), never in
the tree. Needs the `zstandard` package. Exit code: 0 every container found, 1 some not in this archive (a DCS
update changed them: the levers keyed on them will not engage), 2 no zstandard or an unreadable archive.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import struct
import sys

# md5 of the container -> what it is (DCS 2.9.30 .. 2.9.33.31054 ship these bytes unchanged)
STOCK = {
    "7fa44bc571591d74ca45a2e8eb14de88": "R34 instancemanager2.calcoffsets",
    "e04d8a271d158223394c66f6bb4ad4f5": "R34 instancemanager2.calccounters",
    "e492c7c173036520cf5b41c1021bd63d": "R34 airflowcomputetiles.computeOffsets",
    "e837e87ef7fd45cada7f58d459f1d775": "R36 grass2 grassPrepareCullDataTech",
    "8d918e57ed41b3c3389fee74bb5de7ce": "R36 IM2 clear",
    "e24f7d0ae3df0fe759992e53fb2351c3": "ChainFast 2 addsubobjects",
}


def containers(payload: bytes):
    """Every DXBC container in a frame's payload (size from its header)."""
    i = payload.find(b"DXBC")
    while i >= 0:
        if i + 32 > len(payload):
            return
        (total,) = struct.unpack_from("<I", payload, i + 24)
        if 32 <= total <= len(payload) - i:
            yield payload[i:i + total]
            i = payload.find(b"DXBC", i + total)
        else:
            i = payload.find(b"DXBC", i + 4)


def frames(data: bytes, zstandard):
    """The decompressed payload of each zstd frame, up to the first byte that does not start one (the index)."""
    view = memoryview(data)
    off = 0
    d = zstandard.ZstdDecompressor()
    while off + 4 <= len(data) and data[off:off + 4] == b"\x28\xb5\x2f\xfd":
        obj = d.decompressobj()
        out = obj.decompress(view[off:])
        used = len(data) - off - len(obj.unused_data)
        if used <= 0:
            break
        off += used
        yield out


def extract(data: bytes, out_dir: str, wanted, zstandard) -> dict:
    """{md5: path} of the wanted containers found (written to out_dir)."""
    found = {}
    os.makedirs(out_dir, exist_ok=True)
    for payload in frames(data, zstandard):
        for blob in containers(payload):
            md5 = hashlib.md5(blob).hexdigest()
            if md5 in wanted and md5 not in found:
                path = os.path.join(out_dir, md5 + ".dxbc")
                tmp = path + ".tmp"
                with open(tmp, "wb") as fh:
                    fh.write(blob)
                os.replace(tmp, path)
                found[md5] = path
        if len(found) == len(wanted):
            break
    return found


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--fxo", required=True, help="DCS's Bazar\\shaders\\fxo\\fxo.edcz")
    ap.add_argument("--out", required=True, help="output folder (outside the tree)")
    ap.add_argument("--md5", nargs="*", help="containers to copy (default: the stock kernels the tests compare with)")
    a = ap.parse_args(argv)
    try:
        import zstandard
    except ImportError:
        print("extract_stock_dxbc: the zstandard package is not installed (py -3 -m pip install zstandard)")
        return 2
    wanted = {m.lower() for m in a.md5} if a.md5 else set(STOCK)
    try:
        with open(a.fxo, "rb") as fh:
            data = fh.read()
        found = extract(data, a.out, wanted, zstandard)
    except (OSError, zstandard.ZstdError) as e:
        print(f"extract_stock_dxbc: {a.fxo}: {e}")
        return 2
    for md5 in sorted(wanted):
        print(f"{'found  ' if md5 in found else 'MISSING'} {md5} {STOCK.get(md5, '')}")
    return 0 if len(found) == len(wanted) else 1


if __name__ == "__main__":
    sys.exit(main())
