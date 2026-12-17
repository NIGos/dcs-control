"""The displacement of a decoded x86-64 instruction, read from its encoding.

capstone's detail.x86.encoding.disp_size is not usable: with a 66 prefix (and in some VEX / EVEX forms) it says 2 for a
disp32, so `movdqa xmm0, [rip+x]`, `pxor`, `pshufd`, `ucomisd`, `cmp word ptr [rip+x], imm` ... looked like
instructions without an address. The masks left that address in the hash, and DCS 2.9.34, which only moved data, was
refused ("code differs"). In 64-bit mode the width follows from ModRM and SIB alone, whatever the prefixes:
  mod 01 -> 1;  mod 10 -> 4;  mod 00 -> 4 for rm 101 (RIP) and for a SIB with base 101, else none.
"""
import struct
import sys

import capstone

X86 = capstone.x86


def mem_ops(ins):
    return [op for op in ins.operands if op.type == X86.X86_OP_MEM]


def disp_width(ins):
    """Bytes of the instruction's displacement: 0, 1 or 4 (8: the moffs form of mov, A0..A3)."""
    if not ins.modrm_offset:
        if ins.disp_offset and mem_ops(ins):  # A0..A3: the address follows the opcode
            return ins.size - ins.disp_offset
        return 0
    mod, rm = ins.modrm >> 6, ins.modrm & 7
    if mod == 3:
        return 0
    if mod == 1:
        return 1
    if mod == 2:
        return 4
    if rm == 5:
        return 4
    if rm == 4 and ins.bytes[ins.modrm_offset + 1] & 7 == 5:
        return 4
    return 0


def rip_disp(ins):
    """(offset of the disp32, bytes after it, target RVA) of a RIP-relative operand, else None. The bytes at that offset
    must be the displacement capstone decoded: anything else stops the generator rather than mask a wrong field."""
    if any(op.mem.base == X86.X86_REG_EIP for op in mem_ops(ins)):  # 67 prefix: compilers do not emit it
        sys.exit("0x%x: %s %s: an EIP-relative address is not supported" % (ins.address, ins.mnemonic, ins.op_str))
    rip = [op for op in mem_ops(ins) if op.mem.base == X86.X86_REG_RIP]
    if not rip:
        return None
    off = ins.disp_offset
    if disp_width(ins) != 4 or not off or off + 4 > ins.size or \
            struct.unpack_from("<i", bytes(ins.bytes), off)[0] != rip[0].mem.disp:
        sys.exit("0x%x: %s %s: its RIP displacement is not where the encoding says" %
                 (ins.address, ins.mnemonic, ins.op_str))
    return off, ins.size - off - 4, ins.address + ins.size + rip[0].mem.disp
