"""Self-test of x86_disp.py: a RIP-relative address is found in every instruction form capstone decodes.

    py -3 native/dcsqvcull/tools/test_x86_disp.py

Encodes every opcode of every map (legacy one-byte, 0F, 0F38, 0F3A; VEX maps 1-3; EVEX maps 1-3, 5, 6) with every mandatory
prefix, W, L and ModRM.reg, a [rip+disp32] operand whose displacement is a known value, and an immediate behind it.
Where capstone decodes a RIP operand, rip_disp must return the offset the displacement was written at. No DCS file read.
"""
import os
import sys

import capstone

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from x86_disp import disp_width, rip_disp  # noqa: E402

DISP = 0x11223344
TAIL = DISP.to_bytes(4, "little") + bytes([0x05] * 8)


def heads():
    """(form, the bytes before ModRM)."""
    for pre in (b"", b"\x66", b"\xf2", b"\xf3"):
        for rex in (b"", b"\x44", b"\x48", b"\x4c"):
            for name, esc in (("1-byte", b""), ("0F", b"\x0f"), ("0F38", b"\x0f\x38"), ("0F3A", b"\x0f\x3a")):
                for op in range(256):
                    yield "legacy %s %s" % (name, pre.hex() or "np"), pre + rex + esc + bytes([op])
    for m in (1, 2, 3):
        for w in (0, 1):
            for length in (0, 1):
                for pp in range(4):
                    for vvvv in (0xF, 0x0):
                        for op in range(256):
                            b2 = (w << 7) | (vvvv << 3) | (length << 2) | pp
                            yield "VEX3 map%d pp%d" % (m, pp), bytes([0xC4, 0xE0 | m, b2, op])
                            if m == 1 and not w:
                                yield "VEX2 pp%d" % pp, bytes([0xC5, 0x80 | b2, op])
    for m in (1, 2, 3, 5, 6):
        for w in (0, 1):
            for length in (0, 1, 2):
                for pp in range(4):
                    for vvvv in (0xF, 0x0):
                        for op in range(256):
                            yield "EVEX map%d pp%d" % (m, pp), bytes(
                                [0x62, 0xF0 | m, (w << 7) | (vvvv << 3) | 4 | pp, (length << 5) | 8, op])


def main():
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True
    forms, names, capstone_wrong, bad = {}, set(), set(), []
    for form, head in heads():
        for reg in range(8):
            raw = head + bytes([(reg << 3) | 5]) + TAIL
            ins = next(md.disasm(raw, 0x1000), None)
            if ins is None or not any(op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP
                                      for op in ins.operands):
                continue
            forms[form] = forms.get(form, 0) + 1
            names.add(ins.mnemonic)
            if ins.disp_size != 4:
                capstone_wrong.add(ins.mnemonic)
            at = len(head) + 1
            want = (at, ins.size - at - 4, 0x1000 + ins.size + DISP)
            try:
                got = rip_disp(ins)
            except SystemExit as e:
                got = str(e)
            if got != want:
                bad.append((raw[:ins.size].hex(), ins.mnemonic, ins.op_str, got, want))
    # The other displacement forms: [reg], [reg+d8], [reg+d32], [base+index*s+d32], [index*s+d32], with and without 66.
    for raw, width in (("8b01", 0), ("8b4110", 1), ("8b8110000000", 4), ("8b848110000000", 4), ("8b048510000000", 4),
                       ("668b8110000000", 4), ("66890c8510000000", 4), ("660f6f8110000000", 4), ("660f6f4110", 1),
                       ("0fb6841100100000", 4), ("8bc1", 0), ("e800000000", 0), ("c3", 0),
                       ("48a1" + "11" * 8, 8), ("67a111111111", 4), ("678b4110", 1), ("62f17c48104102", 1)):
        ins = next(md.disasm(bytes.fromhex(raw), 0x1000))
        if disp_width(ins) != width:
            bad.append((raw, ins.mnemonic, ins.op_str, disp_width(ins), width))
    # 67 + [eip+disp32]: refused, never passed over as an instruction without an address.
    try:
        rip_disp(next(md.disasm(bytes.fromhex("678b0544332211"), 0x1000)))
        bad.append("67 8B 05: an EIP-relative address not refused")
    except SystemExit:
        pass
    for b in bad[:20]:
        print("FAIL", b)
    print("%d encodings, %d forms, %d instructions with a RIP operand; capstone's own disp_size is wrong for %d of "
          "them (%s ...)" % (sum(forms.values()), len(forms), len(names), len(capstone_wrong),
                             ", ".join(sorted(capstone_wrong)[:6])))
    need = {"movdqa", "pxor", "pshufd", "palignr", "ucomisd", "vmovdqa", "vpxor", "vmovups", "cmp", "cvtsi2sd"}
    if need - names:
        print("FAIL not covered:", need - names)
    print("FAIL: %d" % len(bad) if bad or need - names else "ok")
    return 1 if bad or need - names else 0


if __name__ == "__main__":
    sys.exit(main())
