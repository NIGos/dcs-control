"""Generates src/resolve/manifest_gen.h: the content-gated resolver's manifest (update-robust plan §2.3).

Reads the installed DCS binaries (read only; DCS_BIN, or DCS_ROOT\\bin) and, for each dependency declared below,
computes what the resolver checks at run time:
  - functions: the .pdata extent (unwind chains merged), the masks (RIP disp32 and rel32 whose target lies outside
    the function; intra-function branches stay in the hash) and the masked FNV-1a 64;
  - patterns: a function's head with its masked bytes as wildcards, grown until it is unique in the code sections;
  - call sites, globals and fields: the instruction offsets they are read from, checked against the binary.
Only RVAs, lengths, mask offsets, hashes and the patterns of the levers' own call sites go into the header. The
zone-check anchors (edterrainGraphics41) are found at run time by their signature over .pdata: no byte of them is
written out.

    py -3 native/dcsqvcull/tools/gen_resolve_manifest.py [--check]

--check: regenerate in memory and fail when the header differs (CI / update rehearsal).
--zone-selftest: check that the zone-check guard (zone_guard) refuses dependencies on or bracketing the check.
The guard runs on every generation: no edterrainGraphics41 dependency but the anchors may overlap the zone check's
code, and no written / hooked / timed one may be a function that calls into it (directly or through E8 / E9 chains).
Needs pefile and capstone (offline only; the payload never runs this).
"""

import os
import re
import struct
import sys

import capstone
import pefile

from x86_disp import disp_width, rip_disp

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "src", "resolve", "manifest_gen.h")

FNV_BASIS, FNV_PRIME = 0xCBF29CE484222325, 0x100000001B3
SCN_EXEC, SCN_WRITE = 0x20000000, 0x80000000
K_RIP, K_CALL, K_JUMP, K_EXTRACT = 0, 1, 2, 3


def fnv(data):
    h = FNV_BASIS
    for b in data:
        h = ((h ^ b) * FNV_PRIME) & 0xFFFFFFFFFFFFFFFF
    return h


def dcs_bin():
    b = os.environ.get("DCS_BIN")
    if b:
        return b
    r = os.environ.get("DCS_ROOT")
    if r and r.lower() != "none":
        return os.path.join(r, "bin")
    sys.exit("DCS install not found: set DCS_BIN (the bin folder) or DCS_ROOT (the install folder)")


class Image:
    def __init__(self, path):
        self.pe = pefile.PE(path, fast_load=False)
        self._relocs = None
        self.img = bytes(self.pe.get_memory_mapped_image())
        self.stamp = self.pe.FILE_HEADER.TimeDateStamp
        self.size = self.pe.OPTIONAL_HEADER.SizeOfImage
        self.base = self.pe.OPTIONAL_HEADER.ImageBase
        self.code = [(s.VirtualAddress, s.VirtualAddress + max(s.Misc_VirtualSize, s.SizeOfRawData))
                     for s in self.pe.sections if s.Characteristics & SCN_EXEC]
        self.fns = self._pdata()
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        self.md.detail = True

    def _pdata(self):
        parts = []
        for e in getattr(self.pe, "DIRECTORY_ENTRY_EXCEPTION", []):
            b, end, u = e.struct.BeginAddress, e.struct.EndAddress, e.struct.UnwindData
            root = b
            for _ in range(16):
                flags, codes = self.img[u] >> 3, self.img[u + 2]
                if not flags & 4:
                    break
                nxt = u + 4 + ((codes + 1) & ~1) * 2
                root, u = struct.unpack_from("<I", self.img, nxt)[0], struct.unpack_from("<I", self.img, nxt + 8)[0]
            parts.append((root, b, end))
        parts.sort()
        fns = {}
        i = 0
        while i < len(parts):
            j, root, end, ok = i, parts[i][0], parts[i][2], parts[i][1] == parts[i][0]
            j += 1
            while j < len(parts) and parts[j][0] == root:
                ok = ok and parts[j][1] == end
                end = parts[j][2]
                j += 1
            if ok:
                fns[root] = end
            i = j
        return fns

    def reloc_rvas(self):
        if self._relocs is None:
            self._relocs = {e.rva for b in getattr(self.pe, "DIRECTORY_ENTRY_BASERELOC", []) for e in b.entries if e.type}
        return self._relocs

    def masks(self, fn):
        end = self.fns[fn]
        out, last = [], fn
        for ins in self.md.disasm(self.img[fn:end], fn):
            last = ins.address + ins.size
            rip = rip_disp(ins)
            if rip and not fn <= rip[2] < end:
                out.append((ins.address + rip[0] - fn, 4, K_RIP, rip[1]))
            if ins.group(capstone.CS_GRP_BRANCH_RELATIVE) and ins.imm_size == 4:
                target = ins.operands[0].imm
                if not fn <= target < end:
                    kind = K_CALL if ins.group(capstone.CS_GRP_CALL) else K_JUMP
                    out.append((ins.address + ins.imm_offset - fn, 4, kind, 0))
        if last != end:
            sys.exit("0x%x: linear decode stops at 0x%x, extent ends 0x%x (data inside: needs manual masks)" % (fn, last, end))
        return out

    def sig(self, fn):
        if fn not in self.fns:
            sys.exit("0x%x has no .pdata root" % fn)
        end = self.fns[fn]
        m = self.masks(fn)
        buf = bytearray(self.img[fn:end])
        for at, ln, _, _ in m:
            buf[at:at + ln] = b"\0" * ln
        return {"rva": fn, "len": end - fn, "hash": fnv(buf), "masks": m}

    def count(self, pat, begin=0, end=1 << 32):
        """Matches of a pattern (list of int or None) in the code sections within [begin, end)."""
        hits = []
        first = next(i for i, b in enumerate(pat) if b is not None)
        for cb, ce in self.code:
            lo, hi = max(cb, begin), min(ce, end)
            at = lo
            while True:
                at = self.img.find(bytes([pat[first]]), at + (first if at == lo else 0), hi)
                if at < 0:
                    break
                cand = at - first
                if cand >= lo and cand + len(pat) <= hi and all(
                        b is None or self.img[cand + k] == b for k, b in enumerate(pat)):
                    hits.append(cand)
                at += 1
        return hits

    def rel32(self, insn):
        return insn + 5 + struct.unpack_from("<i", self.img, insn + 1)[0]

    def rip(self, at, tail):
        return at + 4 + tail + struct.unpack_from("<i", self.img, at)[0]

    def ptr_rva(self, rva):
        v = struct.unpack_from("<Q", self.img, rva)[0]
        return v - self.base if self.base <= v < self.base + self.size else None

    def col(self, vt):
        c = self.ptr_rva(vt - 8)
        if c is None or c + 24 > self.size:
            return None
        sig, off, _, td, _, self_rva = struct.unpack_from("<6I", self.img, c)
        if sig != 1 or self_rva != c:
            return None
        name = self.img[td + 16:self.img.index(b"\0", td + 16)].decode()
        return name, off

    def vtable_len(self, vt):
        n = 0
        while True:
            t = self.ptr_rva(vt + 8 * n)
            if t is None or not any(cb <= t < ce for cb, ce in self.code):
                return n
            n += 1


def pat_text(p):
    return " ".join("??" if b is None else "%02X" % b for b in p)


def head_pattern(im, sig, minimum=24):
    """The function's head, masked bytes as wildcards, grown until unique."""
    fn, n = sig["rva"], minimum
    masked = set()
    for at, ln, _, _ in sig["masks"]:
        masked.update(range(at, at + ln))
    while n <= sig["len"]:
        p = [None if k in masked else im.img[fn + k] for k in range(n)]
        if len(im.count(p)) == 1:
            return p
        n += 8
    sys.exit("0x%x: no unique head pattern" % fn)


# ---------------------------------------------------------------------------------------------------------------
# The manifest
# ---------------------------------------------------------------------------------------------------------------

MODULES = ["Visualizer.dll", "GraphicsCore.dll", "dx11backend.dll", "edterrainGraphics41.dll", "NGModel.dll",
           "metaShader.dll", "Scene.dll", "edCore.dll", "animator.dll", "CockpitBase.dll", "GraphicsVista.dll",
           "ModelDesc.dll"]
# Extra "constexpr" facts a stream emits after the shared ones (name, C++ type, value text).
FACTS = []
# OpenXR XrGeneratedDispatchTable indices the levers hook, with the trampoline each is reached through on the
# analysed build (frame_start.h / frame_timeline.h / cockpit_mask.h / cockpit_time.h tables, now test oracles).
XR_SLOTS = [("waitFrame", 33, 0x1E3FD0), ("beginFrame", 34, 0x1E2C1F), ("endFrame", 35, 0x1E324F),
            ("locateViews", 36, 0x1E3B99), ("locateSpace", 18, 0x1E3AF5), ("createReferenceSpace", 15, 0x1E2EA0),
            ("acquireSwapchainImage", 27, 0x1E2AA0), ("waitSwapchainImage", 28, 0x1E404F)]
VIS_GETTER, VIS_STATIC = 0x1F3A20, 0x2F6038  # the analysed build's instance getter and static (oracles)
# Update-robust S2 (oracles of the analysed build): DCS's OpenXR class vtable (COL offset 0) and the wrappers GPU pass
# timing (vt[10], xrEndFrame) and pass flush (vt[9], xrBeginFrame) hook; the view profile's pacer object (the static
# loaded right before the render-side pacer wait is called, the wait's store of its time); the low-power pacer's loop
# (its four PAUSEs). The old per-stamp tables of gpu_pass_timing.h / pass_flush.h / view_profile.h / pacer.h.
VIS_OPENXR_VT = 0x23F8C8
VIS_OPENXR_SLOTS = [("beginFrame", 9, 0x150FC0), ("endFrame", 10, 0x151130)]
VIS_PACER_WAIT, VIS_PACER_CALL, VIS_PACER_STATIC, VIS_PACER_FIELD = 0xBABC0, 0x185F8F, 0x2EF508, 0x118
VIS_PACER_SITE = 0xBA95E
# dcs-cpu-opt's own Visualizer pacer patch (native/dcs-cpu-opt/src/lib.rs EXPECTED_VIS_SPIN_LOOP, VIS_PAUSE_OFFSET):
# 6 bytes at +22 of that 38-byte loop inside the pacer wait, rewritten to `jmp stub; nop` in DCS's process.
CPU_OPT_SPIN_LOOP = bytes.fromhex("40383b7421488b4d384885c97408488b01ff5010eb06f390f390f390f3908b4304903bf073da")
CPU_OPT_PATCH_AT, CPU_OPT_PATCH_LEN = 22, 6
GC_PARSE_VT, GC_PARSE = 0xD98D0, 0xA8170     # cascade cache: ShadowMapModule SceneRender vtable, parseShadowMap
# GraphicsCore (update-robust S3), the analysed build's places (oracles and the generator's starting points only):
GC_SM_CTOR = 0xA4870      # ShadowMapModule's constructor: stores the SceneRender vtable, the cascade count, the Shadows
GC_SH_PARSE = 0x6C3A0     # enlight::Shadows::parseShadowMap: the impl layout, calls SceneRender slot 1 per cascade
GC_GB_VT, GC_GB_SLOT = 0xD8770, 19   # the G-buffer pass vtable and its execute slot (a thunk, no .pdata)
GC_GB_THUNK, GC_GB_EXEC = 0x8B9E0, 0x88DE0
GC_COLL_PUSH, GC_COLL_COPY, GC_COLL_DUMP = 0x56A60, 0x40A20, 0x50F10  # collection node + descriptor push / copy / dump
DX_SB_VT, DX_SB_UPDATE = 0xB5980, 0x32290    # parallel upload: DX11StructuredBuffer vtable, update (slot 2)
ETG_PLOD_SLOT, ETG_PLOD = 0x14F5B8, 0xA3700  # peripheral LOD scale: the slot and its target
# The zone check (never patched, hooked, timed, cached, skipped or fed: forbid.h). Anchors: the decoder, the walk
# entry, the visitor, the last function of the walk's range.
ETG_HARD = [(0x6E050, 0x72F80), (0x61050, 0x613A3), (0x6EF35, 0x6EF36)]
ETG_ANCHORS = [("zoneDecoder", 0x61050), ("zoneWalk", 0x6E050), ("zoneVisitor", 0x6EAE0), ("zoneWalkLast", 0x726A0)]



def insn_at(im, rva):
    return next(im.md.disasm(im.img[rva:rva + 16], rva))


def field_use(im, parent, base, insn, value, part="disp"):
    """A Use reading `value` from the instruction at `insn` (its displacement or its immediate), relative to `base`
    (the parent's RVA: a function, or one site of a call site); with its ModRM mod checked when it has one."""
    ins = insn_at(im, insn)
    off, size = (ins.disp_offset, disp_width(ins)) if part == "disp" else (ins.imm_offset, ins.imm_size)
    if size not in (1, 4):
        sys.exit("0x%x: no %s of 1 or 4 bytes" % (insn, part))
    v = struct.unpack_from("<b" if size == 1 else "<i", im.img, insn + off)[0]
    if v != value:
        sys.exit("0x%x: %s is 0x%x, not 0x%x" % (insn, part, v, value))
    modrm_at, mod = (ins.modrm_offset - off, ins.modrm >> 6) if ins.modrm_offset else (0, 0)
    return dict(parent=parent, at=insn + off - base, width=size, tail=0, addend=0, modrmAt=modrm_at, mod=mod)


def sig_with_fields(im, sigs, name, rva, extracts):
    """The function's signature with the field bytes it lends as layout values masked (kExtract)."""
    s = im.sig(rva)
    buf = bytearray(im.img[rva:rva + s["len"]])
    masks = list(s["masks"])
    for at, ln in extracts:
        if any(a < at + ln and at < a + l for a, l, _, _ in masks):
            sys.exit("0x%x: field +0x%x overlaps a relocation mask" % (rva, at))
        masks.append((at, ln, K_EXTRACT, 0))
    masks.sort()
    for at, ln, _, _ in masks:
        buf[at:at + ln] = b"\0" * ln
    s["masks"], s["hash"] = masks, fnv(buf)
    sigs[name] = s
    return name


# Constants whose contents go into the signature (the mask takes only their address out): the 66-prefixed reads, whose
# address stood in the hash until 2026-12-17. Width really read: capstone calls comisd's operand 16 bytes, and hashing the
# neighbour too would refuse for a change the function never sees.
CONST_READ = {"movdqa": 16, "comisd": 8, "ucomisd": 8}


def consts(im, s):
    """[(mask offset, tail, width)] of the constants in read-only, not relocated data, and the hash of their bytes."""
    out, data = [], b""
    at = {m[0] for m in s["masks"] if m[2] == K_RIP}
    if not at:
        return out, 0
    relocs = im.reloc_rvas()
    for ins in im.md.disasm(im.img[s["rva"]:s["rva"] + s["len"]], s["rva"]):
        r = rip_disp(ins)
        if not r or ins.address + r[0] - s["rva"] not in at or (
                ins.mnemonic not in CONST_READ and ins.encoding.disp_size == 4):
            continue
        n = CONST_READ.get(ins.mnemonic, 1)
        sec = next((x for x in im.pe.sections
                    if x.VirtualAddress <= r[2] and r[2] + n <= x.VirtualAddress + x.Misc_VirtualSize), None)
        if sec is None or sec.Characteristics & 0x80000000 or any(x in relocs for x in range(r[2] - 7, r[2] + n)):
            continue  # writable or relocated: not a constant
        if ins.mnemonic not in CONST_READ:
            sys.exit("0x%x: %s %s reads a constant: add its width to CONST_READ" % (ins.address, ins.mnemonic, ins.op_str))
        out.append((ins.address + r[0] - s["rva"], r[1], n))
        data += im.img[r[2]:r[2] + n]
    return out, fnv(data) if out else 0


def count_by_sig(im, s):
    """How many functions of the .pdata index have its extent length and masked hash."""
    n = 0
    for fb, fe in im.fns.items():
        if fe - fb != s["len"]:
            continue
        buf = bytearray(im.img[fb:fe])
        for at, ln, _, _ in s["masks"]:
            buf[at:at + ln] = b"\0" * ln
        n += fnv(buf) == s["hash"]
    return n


def unique_by_sig(im, s):
    """The function is the only one in the .pdata index with its extent length and masked hash."""
    return count_by_sig(im, s) == 1


def graphics_core(gc, deps_ref, dep, uses, levers, sigs):
    """GraphicsCore (update-robust S3): cascade cache, the G-buffer pass hook, the collection descriptors."""

    def by_hash(id_, enum, name, rva, extracts, flags="0"):
        s = sig_with_fields(gc, sigs, name, rva, extracts)
        if not unique_by_sig(gc, sigs[s]):
            sys.exit("0x%x: its signature is not unique" % rva)
        return dep(id=id_, enum=enum, kind="FunctionByHash", module=1, sig=s, flags=flags, hint=rva)

    def ext(us):
        return [(u["at"], u["width"]) for u in us]

    # ---- Cascade cache: ShadowMapModule's SceneRender vtable -> slot 1 parseShadowMap (written through: its slot);
    # the module's cascade count and Shadows pointer, and the Shadows impl layout the hook reads and writes.
    name, col = gc.col(GC_PARSE_VT)
    d_gvt = dep(id="gc.shadowMapModule.sceneRender", enum="GC_shadowMapSceneRenderVtbl", kind="VtableByRtti", module=1,
                rtti=name, colOffset=col, vtLen=gc.vtable_len(GC_PARSE_VT), flags="0", hint=GC_PARSE_VT)
    if gc.ptr_rva(GC_PARSE_VT + 8) != GC_PARSE:
        sys.exit("SceneRender slot 1 is not parseShadowMap")
    P = len(deps_ref)
    count_parse = field_use(gc, P, GC_PARSE, 0xA8738, 0x1A74)
    p = sig_with_fields(gc, sigs, "GC_parseShadowMap", GC_PARSE, ext([count_parse]))
    d_parse = dep(id="gc.parseShadowMap", enum="GC_parseShadowMap", kind="FunctionBySlot", module=1, parent=d_gvt,
                  at=1, sig=p, flags="kWrite", hint=GC_PARSE)
    assert d_parse == P
    C = len(deps_ref)
    count_ctor = field_use(gc, C, GC_SM_CTOR, 0xA48C9, 0x1A74)
    shadows_ctor = field_use(gc, C, GC_SM_CTOR, 0xA4955, 0x1AB0)
    vt_insn = insn_at(gc, 0xA4882)  # lea rax, [rip + SceneRender vtable]; mov [rcx], rax
    if vt_insn.mnemonic != "lea" or gc.rip(0xA4882 + vt_insn.disp_offset, 0) != GC_PARSE_VT:
        sys.exit("ShadowMapModule's constructor does not store its SceneRender vtable first")
    d_ctor = by_hash("gc.shadowMapModule.ctor", "GC_shadowMapModuleCtor", "GC_shadowMapModuleCtor", GC_SM_CTOR,
                     ext([count_ctor, shadows_ctor]))
    assert d_ctor == C
    first = len(uses)
    uses.append(dict(parent=d_ctor, at=0xA4882 + vt_insn.disp_offset - GC_SM_CTOR, width=4, tail=0, addend=0,
                     modrmAt=0, mod=0))
    d_ctor_vt = dep(id="gc.shadowMapModule.ctorVtable", enum="GC_shadowMapModuleCtorVtbl", kind="GlobalFrom", module=1,
                    useFirst=first, useCount=1, secNeed="IMAGE_SCN_MEM_READ",
                    secNot="IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE", size=8, flags="0", hint=GC_PARSE_VT)
    S = len(deps_ref)
    sh = [  # (id, enum, [(insn, value, part)])
        ("gc.shadows.sceneRenderCall", "GC_shSceneRenderCall", [(0x6C72F, 8, "disp")]),
        ("gc.shadows.first", "GC_shFirst", [(0x6C42B, 0x1D4, "disp"), (0x6C728, 0x1D4, "disp")]),
        ("gc.shadows.shadowMatrix", "GC_shShadowMatrix", [(0x6C44C, 0x244, "disp")]),
        ("gc.shadows.view", "GC_shView", [(0x6C5C2, 0x150, "disp"), (0x6C6FB, 0x150, "disp")]),
        ("gc.shadows.texelSize", "GC_shTexelSize", [(0x6C578, 0x30, "disp")]),
        ("gc.shadows.boxStride", "GC_shBoxStride", [(0x6C46C, 0x38, "imm"), (0x6C739, 0x38, "imm")]),
        ("gc.shadows.boxHi", "GC_shBoxHi", [(0x6C48A, 0x7C, "imm")]),
        ("gc.shadows.boxLoFromHi", "GC_shBoxLoFromHi", [(0x6C4A3, -0xC, "disp")]),
    ]
    sh_uses = [(i, e, [field_use(gc, S, GC_SH_PARSE, a, v, k) for a, v, k in us]) for i, e, us in sh]
    d_sh = by_hash("gc.shadows.parseShadowMap", "GC_shadowsParse", "GC_shadowsParse", GC_SH_PARSE,
                   ext([u for _, _, us in sh_uses for u in us]))
    assert d_sh == S
    first = len(uses)
    uses.extend([count_parse, count_ctor])
    d_count = dep(id="gc.shadowMapModule.cascadeCount", enum="GC_smCascadeCount", kind="FieldFrom", module=1,
                  useFirst=first, useCount=2, flags="0", hint=0x1A74)
    first = len(uses)
    uses.append(shadows_ctor)
    d_shadows = dep(id="gc.shadowMapModule.shadows", enum="GC_smShadows", kind="FieldFrom", module=1, useFirst=first,
                    useCount=1, flags="0", hint=0x1AB0)
    sh_deps = []
    for (id_, enum, us), (_, _, spec) in zip(sh_uses, sh):
        first = len(uses)
        uses.extend(us)
        sh_deps.append(dep(id=id_, enum=enum, kind="FieldFrom", module=1, useFirst=first, useCount=len(us), flags="0",
                           hint=spec[0][1] & 0xFFFFFFFF))
    levers.append(("CascadeCache", "cascade cache",
                   [d_gvt, d_parse, d_ctor, d_ctor_vt, d_sh, d_count, d_shadows] + sh_deps))

    # ---- The G-buffer pass: its vtable by RTTI; slot 19 is a thunk (no .pdata) that adjusts the pass and jumps to
    # the execute body. The thunk: a call site (exact bytes but its two offsets and the jump) whose jump reaches the
    # execute body, verified by its masked hash; the caller checks that slot 19 points at it. The item vector's
    # offsets are learnt from the thunk and the body.
    name, col = gc.col(GC_GB_VT)
    gb_vlen = gc.vtable_len(GC_GB_VT)
    if gb_vlen <= GC_GB_SLOT or gc.ptr_rva(GC_GB_VT + 8 * GC_GB_SLOT) != GC_GB_THUNK:
        sys.exit("G-buffer pass slot 19 is not the thunk")
    d_gbvt = dep(id="gc.gbufferPass.vtable", enum="GC_gbufferPassVtbl", kind="VtableByRtti", module=1, rtti=name,
                 colOffset=col, vtLen=gb_vlen, flags="0", hint=GC_GB_VT)
    E = len(deps_ref)
    node_off = field_use(gc, E, GC_GB_EXEC, 0x88ECF, 0x40)
    node_idx = field_use(gc, E, GC_GB_EXEC, 0x88ED8, 0x38)
    vectors = field_use(gc, E, GC_GB_EXEC, 0x88EE3, 0x438)
    d_exec = by_hash("gc.gbufferPass.execute", "GC_gbufferPassExec", "GC_gbufferPassExec", GC_GB_EXEC,
                     ext([node_off, node_idx, vectors]))
    assert d_exec == E
    tp = [0x4C, 0x8B, 0xC2, 0x48, 0x8D, 0x51, None, 0x48, 0x81, 0xC1, None, None, None, None, 0xE9, None, None, None,
          None]
    if not all(b is None or gc.img[GC_GB_THUNK + k] == b for k, b in enumerate(tp)) or gc.rel32(GC_GB_THUNK + 14) != GC_GB_EXEC:
        sys.exit("the G-buffer pass thunk has another shape")
    hits = [h for h in gc.count(tp) if gc.rel32(h + 14) == GC_GB_EXEC]
    if hits != [GC_GB_THUNK]:
        sys.exit("thunks reaching the execute body: %s" % [hex(h) for h in hits])
    d_thunk = dep(id="gc.gbufferPass.thunk", enum="GC_gbufferPassThunk", kind="CallSiteIn", module=1, parent=-1,
                  pattern=pat_text(tp), patOffset=0, callee=d_exec, calleeAt=14, flags="kMulti", minCount=1,
                  hint=GC_GB_THUNK)
    data_off = field_use(gc, d_thunk, GC_GB_THUNK, GC_GB_THUNK + 3, 0x48)
    gb_fields = []
    for id_, enum, us, hint in (("gc.gbufferPass.dataOffset", "GC_gbDataOffset", [data_off], 0x48),
                                ("gc.gbufferPass.nodeOffset", "GC_gbNodeOffset", [node_off], 0x40),
                                ("gc.gbufferPass.nodeIndex", "GC_gbNodeIndex", [node_idx], 0x38),
                                ("gc.gbufferPass.vectors", "GC_gbVectors", [vectors], 0x438)):
        first = len(uses)
        uses.extend(us)
        gb_fields.append(dep(id=id_, enum=enum, kind="FieldFrom", module=1, useFirst=first, useCount=len(us),
                             flags="0", hint=hint))
    levers.append(("GBufferPass", "g-buffer pass", [d_gbvt, d_exec, d_thunk] + gb_fields))

    # ---- The collection descriptors (the G-buffer recorder's R24 reading): push (node + descriptor), the
    # descriptor copy it calls, the dump that reads node k / descriptor k / vector k together.
    U = len(deps_ref)
    descs_push = field_use(gc, U, GC_COLL_PUSH, 0x56A74, 0x408)
    stride_push = field_use(gc, U, GC_COLL_PUSH, 0x56A93, 0x6D8, "imm")
    idx_push = field_use(gc, U, GC_COLL_PUSH, 0x56AEA, 0x38)
    if gc.rel32(GC_COLL_PUSH + 0x2E) != GC_COLL_COPY:
        sys.exit("the push does not call the descriptor copy at +0x2e")
    d_push = by_hash("gc.collections.push", "GC_collPush", "GC_collPush", GC_COLL_PUSH,
                     ext([descs_push, stride_push, idx_push]))
    assert d_push == U
    Y = len(deps_ref)
    tag_copy = [field_use(gc, Y, GC_COLL_COPY, 0x40AEA, 0x690), field_use(gc, Y, GC_COLL_COPY, 0x40AF0, 0x690)]
    ctx_copy = field_use(gc, Y, GC_COLL_COPY, 0x40A47, 0x588, "imm")
    s = sig_with_fields(gc, sigs, "GC_collCopy", GC_COLL_COPY, ext(tag_copy + [ctx_copy]))
    d_copy = dep(id="gc.collections.copy", enum="GC_collCopy", kind="FunctionByCall", module=1, parent=d_push, at=0x2E,
                 sig=s, flags="0", hint=GC_COLL_COPY)
    assert d_copy == Y
    D = len(deps_ref)
    vectors_dump = field_use(gc, D, GC_COLL_DUMP, 0x50FA4, 0x438)
    stride_dump = field_use(gc, D, GC_COLL_DUMP, 0x50FAF, 0x6D8, "imm")
    descs_dump = field_use(gc, D, GC_COLL_DUMP, 0x50FB6, 0x408)
    tag_dump = field_use(gc, D, GC_COLL_DUMP, 0x50FBD, 0x690)
    d_dump = by_hash("gc.collections.dump", "GC_collDump", "GC_collDump", GC_COLL_DUMP,
                     ext([vectors_dump, stride_dump, descs_dump, tag_dump]))
    assert d_dump == D
    coll_fields = []
    for id_, enum, us, hint in (("gc.collections.descriptors", "GC_collDescs", [descs_push, descs_dump], 0x408),
                                ("gc.collections.stride", "GC_collStride", [stride_push, stride_dump], 0x6D8),
                                ("gc.collections.tag", "GC_collTag", tag_copy + [tag_dump], 0x690),
                                ("gc.collections.nodeIndex", "GC_collNodeIndex", [idx_push], 0x38),
                                ("gc.collections.vectors", "GC_collVectors", [vectors_dump], 0x438),
                                ("gc.collections.contextBytes", "GC_collContextBytes", [ctx_copy], 0x588)):
        first = len(uses)
        uses.extend(us)
        coll_fields.append(dep(id=id_, enum=enum, kind="FieldFrom", module=1, useFirst=first, useCount=len(us),
                               flags="0", hint=hint))
    levers.append(("GBufferCollections", "g-buffer collection descriptors", [d_push, d_copy, d_dump] + coll_fields))

def build(bin_dir):
    ims = {m: Image(os.path.join(bin_dir, m)) for m in MODULES}
    vis, gc, dx, etg = (ims[m] for m in MODULES[:4])
    deps, uses, levers, sigs = [], [], [], {}

    def dep(**kw):
        deps.append(kw)
        return len(deps) - 1

    def sig_of(im, name, rva, extra=()):
        """extra: masks beyond the relocations (kExtract: a field a dependency reads, or bytes our own patches
        rewrite in DCS's process); none may overlap another."""
        s = im.sig(rva)
        if extra:
            m = sorted(s["masks"] + list(extra))
            for a, b in zip(m, m[1:]):
                if a[0] + a[1] > b[0]:
                    sys.exit("0x%x: masks overlap at +0x%x" % (rva, b[0]))
            buf = bytearray(im.img[rva:rva + s["len"]])
            for at, ln, _, _ in m:
                buf[at:at + ln] = b"\0" * ln
            s = dict(s, masks=m, hash=fnv(buf))
        sigs[name] = s
        return name

    # ---- Visualizer: the OpenXR instance and its dispatch trampolines --------------------------------------
    f = sig_of(vis, "VIS_getInstance", VIS_GETTER)
    fpat = head_pattern(vis, sigs[f])
    d_f = dep(id="vis.getInstance", enum="VIS_getInstance", kind="FunctionByPattern", module=0, pattern=pat_text(fpat),
              patOffset=0, sig=f, flags="0", hint=VIS_GETTER)
    call_g = next(m[0] for m in sigs[f]["masks"] if m[2] == K_CALL) - 1  # the first out-of-function call: the getter
    g_rva = vis.rel32(VIS_GETTER + call_g)
    g = sig_of(vis, "VIS_instanceStatic", g_rva)
    d_g = dep(id="vis.instanceStaticGetter", enum="VIS_instanceStaticGetter", kind="FunctionByCall", module=0, parent=d_f,
              at=call_g, sig=g, flags="0", hint=g_rva)
    # The static: the getter's `lea rax, [static]` (the first RIP use) and its init guard at +8 (every other use).
    g_uses = []
    for at, ln, kind, tail in sigs[g]["masks"]:
        if kind != K_RIP:
            continue
        t = vis.rip(g_rva + at, tail)
        if t not in (VIS_STATIC, VIS_STATIC + 8):
            continue  # the TLS index (the thread-safe static's epoch): masked, not a use of the static
        g_uses.append(dict(parent=d_g, at=at, width=4, tail=tail, addend=t - VIS_STATIC, modrmAt=0, mod=0))
    first = len(uses)
    uses.extend(g_uses)
    d_static = dep(id="vis.instanceStatic", enum="VIS_instanceStatic", kind="GlobalFrom", module=0, useFirst=first,
                   useCount=len(g_uses), secNeed="IMAGE_SCN_MEM_WRITE", secNot="IMAGE_SCN_MEM_EXECUTE", size=16,
                   flags="0", hint=VIS_STATIC)
    # Per slot: lea rcx, [rsp+X]; call getInstance; test eax, eax; js; mov rax, [rsp+X]; mov rN, [rax+DISP];
    # mov rax, [rN+slot*8]. Exact bytes but the call's rel32 and DISP (the instance's dispatch-table field).
    tramp, disp_uses = {}, []
    for name, slot, rva in XR_SLOTS:
        start = rva - 19
        img = vis.img
        if img[start:start + 4] != b"\x48\x8d\x4c\x24" or img[start + 5] != 0xE8 or img[rva:rva + 2] != b"\x4c\x8b":
            sys.exit("trampoline %s at 0x%x has another shape" % (name, rva))
        if vis.rel32(start + 5) != VIS_GETTER:
            sys.exit("trampoline %s does not call the getter" % name)
        modrm2 = img[rva + 6]
        ln = 4 + (7 if modrm2 >> 6 == 2 else 4)  # mov rN,[rax+d8] + mov rax,[rN+disp32|disp8]
        p = list(img[start:rva + ln])
        p[6:10] = [None] * 4
        p[19 + 3] = None  # DISP
        imm = struct.unpack_from("<i", img, rva + 7)[0] if modrm2 >> 6 == 2 else img[rva + 7]
        if imm != slot * 8:
            sys.exit("trampoline %s reads dispatch +0x%x, not slot %d" % (name, imm, slot))
        hits = vis.count(p)
        if hits != [start]:
            sys.exit("trampoline %s pattern matches %s" % (name, [hex(h) for h in hits]))
        tramp[name] = dep(id="vis.xr." + name, enum="VIS_xr_" + name, kind="CallSiteIn", module=0, parent=-1,
                          pattern=pat_text(p), patOffset=19, callee=d_f, calleeAt=5, flags="0", minCount=1, hint=rva)
        disp_uses.append(dict(parent=tramp[name], at=3, width=1, tail=0, addend=0, modrmAt=-1, mod=1))
    # Every getter trampoline (any slot): their dispatch-table field must agree with the hooked ones'.
    allp = [0xE8, None, None, None, None, 0x85, 0xC0, 0x78, None, 0x48, 0x8B, 0x44, 0x24, None, 0x4C, 0x8B, None, None]
    n_all = len([h for h in vis.count(allp) if vis.rel32(h) == VIS_GETTER])
    d_all = dep(id="vis.xr.allTrampolines", enum="VIS_xr_all", kind="CallSiteIn", module=0, parent=-1,
                pattern=pat_text(allp), patOffset=0, callee=d_f, calleeAt=0, flags="kMulti", minCount=len(XR_SLOTS),
                hint=0)
    disp_uses.append(dict(parent=d_all, at=17, width=1, tail=0, addend=0, modrmAt=-1, mod=1))
    first = len(uses)
    uses.extend(disp_uses)
    d_disp = dep(id="vis.instance.dispatchField", enum="VIS_dispatchField", kind="FieldFrom", module=0, useFirst=first,
                 useCount=len(disp_uses), flags="0", hint=0x48)
    base = [d_f, d_g, d_static, d_all, d_disp]
    levers.append(("CockpitMaskXr", "cockpit mask xrEndFrame", base + [tramp["endFrame"]]))
    levers.append(("ContentTimeXr", "cockpit mask xrLocateViews", base + [tramp["locateViews"]]))
    levers.append(("FrameStartXr", "frame start OpenXR timing",
                   base + [tramp[n] for n in ("waitFrame", "beginFrame", "acquireSwapchainImage", "waitSwapchainImage")]))
    levers.append(("FrameTimelineXr", "frame timeline OpenXR hooks",
                   base + [tramp[n] for n in ("waitFrame", "beginFrame", "endFrame", "locateViews", "locateSpace",
                                              "createReferenceSpace")]))

    # ---- Visualizer (S2): the OpenXR class's wrappers, the pacer object, the pacer loop ------------------------
    # GPU pass timing hooks OpenXR vt[10] (xrEndFrame wrapper), pass flush vt[9] (xrBeginFrame wrapper): the vtable by
    # RTTI (the primary one, COL offset 0; a second COL at another offset is another vtable), each wrapper by the
    # masked hash of the slot's target (timed: kWrite).
    name, col = vis.col(VIS_OPENXR_VT)
    if col != 0:
        sys.exit("OpenXR vtable: not the primary vtable")
    d_xvt = dep(id="vis.openXr.vtable", enum="VIS_openXrVtbl", kind="VtableByRtti", module=0, rtti=name, colOffset=col,
                vtLen=vis.vtable_len(VIS_OPENXR_VT), flags="0", hint=VIS_OPENXR_VT)
    xslot = {}
    for name_, slot, rva in VIS_OPENXR_SLOTS:
        if vis.ptr_rva(VIS_OPENXR_VT + 8 * slot) != rva:
            sys.exit("OpenXR vt[%d] is not 0x%x" % (slot, rva))
        s = sig_of(vis, "VIS_openXr_" + name_, rva)
        xslot[name_] = dep(id="vis.openXr." + name_, enum="VIS_openXr_" + name_, kind="FunctionBySlot", module=0,
                           parent=d_xvt, at=slot, sig=s, flags="kWrite", hint=rva)
    levers.append(("GpuPassTimingXr", "GPU pass timing xrEndFrame", [d_xvt, xslot["endFrame"]]))
    levers.append(("PassFlushXr", "pass flush xrBeginFrame", [d_xvt, xslot["beginFrame"]]))

    # View profile: the render-side pacer wait stores its time (a double, ms) at S+FIELD; its caller passes S as
    # `mov rcx, [rip+static]; call wait`. S's static = that load's RIP target (writable data); FIELD = the wait's
    # store displacement, the same in all three of its stores (learnt, masked out of the hash). The 6 bytes
    # dcs-cpu-opt's own pacer patch rewrites in the wait are masked too: that patch does not refuse the read.
    wfn = VIS_PACER_WAIT
    wend = vis.fns[wfn]
    loop = vis.img.find(CPU_OPT_SPIN_LOOP, wfn, wend)
    if loop < 0 or vis.img.find(CPU_OPT_SPIN_LOOP, loop + 1, wend) >= 0:
        sys.exit("pacer wait: dcs-cpu-opt's spin loop not exactly once inside it")
    extra = [(loop + CPU_OPT_PATCH_AT - wfn, CPU_OPT_PATCH_LEN, K_EXTRACT, 0)]
    field_uses = []
    for ins in vis.md.disasm(vis.img[wfn:wend], wfn):
        mem = [op for op in ins.operands if op.type == capstone.x86.X86_OP_MEM]
        if not mem or mem[0].mem.base == capstone.x86.X86_REG_RIP or mem[0].mem.disp != VIS_PACER_FIELD:
            continue
        if ins.operands[0].type != capstone.x86.X86_OP_MEM or disp_width(ins) != 4:
            sys.exit("pacer wait: a use of +0x%x at 0x%x is not a disp32 store" % (VIS_PACER_FIELD, ins.address))
        at = ins.address + ins.disp_offset - wfn
        if vis.img[wfn + at - 1] >> 6 != 2:
            sys.exit("pacer wait: ModRM at 0x%x is not [reg+disp32]" % ins.address)
        extra.append((at, 4, K_EXTRACT, 0))
        field_uses.append(at)
    if len(field_uses) != 3:
        sys.exit("pacer wait: %d stores of +0x%x (3 analysed)" % (len(field_uses), VIS_PACER_FIELD))
    w = sig_of(vis, "VIS_pacerWait", wfn, extra)
    d_wait = dep(id="vis.pacer.wait", enum="VIS_pacerWait", kind="FunctionByPattern", module=0,
                 pattern=pat_text(head_pattern(vis, sigs[w])), patOffset=0, sig=w, flags="0", hint=wfn)
    cfn = next(b for b, e in vis.fns.items() if b <= VIS_PACER_CALL < e)
    c = sig_of(vis, "VIS_pacerWaitCaller", cfn)
    d_caller = dep(id="vis.pacer.waitCaller", enum="VIS_pacerWaitCaller", kind="FunctionByPattern", module=0,
                   pattern=pat_text(head_pattern(vis, sigs[c])), patOffset=0, sig=c, flags="0", hint=cfn)
    callp = [0x48, 0x8B, 0x0D, None, None, None, None, 0xE8, None, None, None, None]
    if vis.count(callp, cfn, vis.fns[cfn]) != [VIS_PACER_CALL] or vis.rel32(VIS_PACER_CALL + 7) != wfn:
        sys.exit("pacer wait call: not the one `mov rcx, [rip]; call wait` of its caller")
    if vis.rip(VIS_PACER_CALL + 3, 0) != VIS_PACER_STATIC:
        sys.exit("pacer wait call: does not load the analysed static")
    d_call = dep(id="vis.pacer.waitCall", enum="VIS_pacerWaitCall", kind="CallSiteIn", module=0, parent=d_caller,
                 pattern=pat_text(callp), patOffset=0, callee=d_wait, calleeAt=7, flags="0", minCount=1,
                 hint=VIS_PACER_CALL)
    first = len(uses)
    uses.append(dict(parent=d_call, at=3, width=4, tail=0, addend=0, modrmAt=-1, mod=0))
    d_pstatic = dep(id="vis.pacer.static", enum="VIS_pacerStatic", kind="GlobalFrom", module=0, useFirst=first,
                    useCount=1, secNeed="IMAGE_SCN_MEM_WRITE", secNot="IMAGE_SCN_MEM_EXECUTE", size=8, flags="0",
                    hint=VIS_PACER_STATIC)
    first = len(uses)
    uses.extend(dict(parent=d_wait, at=at, width=4, tail=0, addend=0, modrmAt=-1, mod=2) for at in field_uses)
    d_pfield = dep(id="vis.pacer.waitField", enum="VIS_pacerWaitField", kind="FieldFrom", module=0, useFirst=first,
                   useCount=len(field_uses), flags="0", hint=VIS_PACER_FIELD)
    levers.append(("ViewProfilePacer", "view profile pacer wait", [d_wait, d_caller, d_call, d_pstatic, d_pfield]))

    # Low-power pacer: the Main-thread pacer loop's four PAUSEs become `call [slot]; nop`. The loop function by its
    # head and masked hash with those 8 bytes masked (an earlier payload's patch keeps it verified; the install
    # accepts there only the four PAUSEs or its own patch), the site by the exact bytes around it inside it.
    lfn = next(b for b, e in vis.fns.items() if b <= VIS_PACER_SITE < e)
    if vis.img[VIS_PACER_SITE:VIS_PACER_SITE + 8] != b"\xf3\x90" * 4:
        sys.exit("pacer loop: no four PAUSEs at the site")
    lp = sig_of(vis, "VIS_pacerLoop", lfn, [(VIS_PACER_SITE - lfn, 8, K_EXTRACT, 0)])
    d_loop = dep(id="vis.pacer.loop", enum="VIS_pacerLoop", kind="FunctionByPattern", module=0,
                 pattern=pat_text(head_pattern(vis, sigs[lp])), patOffset=0, sig=lp, flags="kWrite", hint=lfn)
    sitep = list(vis.img[VIS_PACER_SITE - 9:VIS_PACER_SITE]) + [None] * 8 + list(vis.img[VIS_PACER_SITE + 8:VIS_PACER_SITE + 13])
    if vis.count(sitep, lfn, vis.fns[lfn]) != [VIS_PACER_SITE - 9]:
        sys.exit("pacer loop site: not unique inside its function")
    d_site = dep(id="vis.pacer.loopSite", enum="VIS_pacerLoopSite", kind="CallSiteIn", module=0, parent=d_loop,
                 pattern=pat_text(sitep), patOffset=9, callee=-1, calleeAt=0, flags="kWrite", minCount=1,
                 hint=VIS_PACER_SITE)
    levers.append(("LowPowerPacer", "low-power pacer", [d_loop, d_site]))

    graphics_core(gc, deps, dep, uses, levers, sigs)

    # ---- dx11backend: parallel upload's DX11StructuredBuffer::update --------------------------------------
    name, col = dx.col(DX_SB_VT)
    d_dvt = dep(id="dx.structuredBuffer", enum="DX_structuredBufferVtbl", kind="VtableByRtti", module=2, rtti=name,
                colOffset=col, vtLen=dx.vtable_len(DX_SB_VT), flags="0", hint=DX_SB_VT)
    if dx.ptr_rva(DX_SB_VT + 16) != DX_SB_UPDATE:
        sys.exit("DX11StructuredBuffer slot 2 is not update")
    u = sig_of(dx, "DX_structuredBufferUpdate", DX_SB_UPDATE)
    d_upd = dep(id="dx.structuredBuffer.update", enum="DX_structuredBufferUpdate", kind="FunctionBySlot", module=2,
                parent=d_dvt, at=2, sig=u, flags="kWrite", hint=DX_SB_UPDATE)
    levers.append(("ParallelUpload", "parallel upload", [d_dvt, d_upd]))

    # ---- edterrainGraphics41: the zone anchors, then peripheral LOD's slot -------------------------------
    anchors = {}
    for name_, rva in ETG_ANCHORS:
        s = sig_of(etg, "ETG_" + name_, rva)
        if len([1 for fb, fe in etg.fns.items() if fe - fb == sigs[s]["len"]]) < 1:
            sys.exit("anchor")
        anchors[name_] = dep(id="etg." + name_, enum="ETG_" + name_, kind="FunctionByHash", module=3, sig=s,
                             flags="kAnchor", hint=rva)
    vt = ETG_PLOD_SLOT
    while etg.col(vt) is None:
        vt -= 8
        if ETG_PLOD_SLOT - vt > 0x400:
            sys.exit("peripheral LOD slot: no vtable start found")
    name, col = etg.col(vt)
    slot = (ETG_PLOD_SLOT - vt) // 8
    if etg.ptr_rva(ETG_PLOD_SLOT) != ETG_PLOD:
        sys.exit("peripheral LOD slot target moved")
    d_evt = dep(id="etg.periphLod.vtable", enum="ETG_periphLodVtbl", kind="VtableByRtti", module=3, rtti=name,
                colOffset=col, vtLen=etg.vtable_len(vt), flags="0", hint=vt)
    s = sig_of(etg, "ETG_periphLod", ETG_PLOD)
    d_plod = dep(id="etg.periphLod", enum="ETG_periphLod", kind="FunctionBySlot", module=3, parent=d_evt, at=slot,
                 sig=s, flags="kWrite", hint=ETG_PLOD)
    levers.append(("PeripheralLodScale", "peripheral LOD scale", [d_evt, d_plod]))
    forbid = dict(module=3, hard=ETG_HARD, anchors=[anchors[n] for n, _ in ETG_ANCHORS],
                  spanFrom=anchors["zoneWalk"], spanTo=anchors["zoneWalkLast"])
    build_s1(ims, dep, deps, uses, levers, sigs, d_evt)  # update-robust S1: NGModel and its model-hook levers
    build_s45(ims, dep, uses, levers, sigs, sig_of)
    build_w1b(ims, deps, dep, uses, levers, sigs, sig_of)  # wave 1 remainder: model allocator, task-queue clock, dx
    build_w2(ims, deps, dep, uses, levers, sigs, sig_of)  # wave 2: the levers left on reloc.h's stamp fast path
    build_wm(ims, deps, dep, uses, levers, sigs, sig_of)  # F9 water merge + logic wait (robust/water-merge)
    build_s6(ims, deps, dep, uses, levers, sigs, sig_of)  # S6: Scene's structure layout, the overlay camera sites
    build_s7a(ims, deps, dep, uses, levers, sigs, sig_of)  # S7a: task timing, join tail, direct upload
    build_s7b(ims, deps, dep, uses, levers, sigs, sig_of)  # S7b: FX pass Apply levers, forward pass counters
    build_s7c(ims, deps, dep, uses, levers, sigs, sig_of)  # S7c: terrain counters, empty skip, motion probes
    build_s7d(ims, deps, dep, uses, levers, sigs, sig_of)  # S7d: g-buffer batching build check, ModelDesc
    build_s7u(ims, deps, dep, uses, levers, sigs, sig_of)  # S7u: own terrain renderer census, events and binder classes
    build_late_runs(ims, deps, dep, levers, sigs)  # late_runs.h: GlassMaterialMT's draw and its route
    build_vert_items(ims, deps, dep, levers, sig_of)  # vert_slot.h: MetaMaterial_VertInstancer2's item call
    zone_guard(etg, deps, sigs, forbid)
    return ims, deps, uses, levers, sigs, forbid, n_all, slot


def zone_extents(etg, deps, sigs, forbid):
    """The zone check's code on the analysed build: the hard ranges, every anchor's extent and its out-of-function
    callees (what forbid.h builds at run time); and every function that reaches the check itself (the hard ranges and
    the anchors, not their generic helpers) through direct calls (E8 / E9 chains): a hook or timer on such a caller
    would bracket the check."""
    zones = list(forbid["hard"])
    for a in forbid["anchors"]:
        s = sigs[deps[a]["sig"]]
        zones.append((s["rva"], s["rva"] + s["len"]))
        for at, _, kind, _ in s["masks"]:
            if kind == K_CALL:
                t = etg.rel32(s["rva"] + at - 1)
                zones.append(next(((b, e) for b, e in etg.fns.items() if b <= t < e), (t, t + 1)))
    core = list(forbid["hard"]) + [(sigs[deps[a]["sig"]]["rva"], sigs[deps[a]["sig"]]["rva"] + sigs[deps[a]["sig"]]["len"])
                                   for a in forbid["anchors"]]
    inside = lambda b, e: any(b < ze and zb < e for zb, ze in core)  # the check itself (not its generic helpers)
    callers = {}  # callee function -> the functions calling it directly
    for fb, fe in etg.fns.items():
        try:
            ms = etg.masks(fb)
        except SystemExit:  # data inside the extent: its decoded part still counts
            ms = []
            for ins in etg.md.disasm(etg.img[fb:fe], fb):
                if ins.group(capstone.CS_GRP_BRANCH_RELATIVE) and ins.imm_size == 4:
                    ms.append((ins.address + ins.imm_offset - fb, 4, K_CALL, 0))
        for at, _, kind, _ in ms:
            if kind in (K_CALL, K_JUMP):
                t = etg.rel32(fb + at - 1)
                callers.setdefault(t, set()).add(fb)
    brackets = set()
    todo = [fb for fb, fe in etg.fns.items() if inside(fb, fe)]
    while todo:
        f = todo.pop()
        for c in callers.get(f, ()):
            if c not in brackets and not inside(c, etg.fns[c]):
                brackets.add(c)
                todo.append(c)
    return zones, brackets


def refused_ranges(etg, deps, sigs, forbid):
    """The ranges in which forbid.h refuses every kWrite dependency at run time, built the same way: the hard ranges,
    every function with an anchor's signature (identical copies of a template count too), their out-of-function
    callees, and the span from the first copy of spanFrom to the end of the last copy of spanTo. The copies make the
    span much wider than the check itself: 0x24160..0x72f7f in 2.9.33."""
    zones = list(forbid["hard"])
    places = {}
    for a in forbid["anchors"]:
        s = sigs[deps[a]["sig"]]
        places[a] = []
        for fb, fe in etg.fns.items():
            if fe - fb != s["len"]:
                continue
            buf = bytearray(etg.img[fb:fe])
            for at, ln, _, _ in s["masks"]:
                buf[at:at + ln] = b"\0" * ln
            if fnv(buf) != s["hash"]:
                continue
            places[a].append(fb)
            zones.append((fb, fe))
            for at, _, kind, _ in s["masks"]:
                if kind == K_CALL:
                    t = etg.rel32(fb + at - 1)
                    zones.append(next(((b, e) for b, e in etg.fns.items() if b <= t < e), (t, t + 1)))
        if not places[a]:
            sys.exit("zone check: anchor %s not found" % deps[a]["id"])
    zones.append((min(places[forbid["spanFrom"]]), max(etg.fns[r] for r in places[forbid["spanTo"]])))
    return zones


def import_users(im, slot):
    """The functions that use an import's IAT slot (a RIP-relative operand ending the instruction)."""
    out = set()
    for cb, ce in im.code:
        for i in range(cb, ce - 4):
            if i + 4 + struct.unpack_from("<i", im.img, i)[0] == slot:
                out.add(next((b for b, e in im.fns.items() if b <= i < e), i))
    return sorted(out)


# Where a test or a bench takes a function of the installed edterrainGraphics41 by its address
# (a dcsmod:: helper of a bench), with no resolver in between.
FIXED_ADDRESS = re.compile(r"dcsmod::(?:Fn<.*?>\(|g_base\)?\s*\+\s*)(0x[0-9a-fA-F]+)")


def fixed_addresses(root):
    """(file:line, RVA) of every such place in the sources."""
    out = []
    for top in ("src", "test", "tools"):
        for d, _, names in os.walk(os.path.join(root, top)):
            for n in sorted(names):
                if not n.endswith((".h", ".inc", ".cpp")):
                    continue
                p = os.path.join(d, n)
                with open(p, encoding="utf-8", errors="replace") as f:
                    for i, line in enumerate(f, 1):
                        for m in FIXED_ADDRESS.finditer(line):
                            out.append(("%s:%d" % (os.path.relpath(p, root).replace(os.sep, "/"), i), int(m.group(1), 16)))
    return out


def refused_calls(etg, ranges, places):
    """The fixed addresses whose function overlaps a refused range."""
    hits = []
    for where, rva in places:
        b, e = next(((b, e) for b, e in etg.fns.items() if b <= rva < e), (rva, rva + 1))
        if any(b < ze and zb < e for zb, ze in ranges):
            hits.append("%s takes 0x%x" % (where, rva))
    return hits


def zone_guard(etg, deps, sigs, forbid):
    """The zone-check rule at generation time (forbid.h applies it again at run time): no dependency of
    edterrainGraphics41 other than the anchors may overlap the zone check's code; no kWrite dependency (written,
    hooked or timed) may lie in any range the resolver refuses (refused_ranges), nor be a function that calls into
    the check (a timer there would time it). Every hit is named, not only the first."""
    M_ETG = MODULES.index("edterrainGraphics41.dll")
    zones, brackets = zone_extents(etg, deps, sigs, forbid)
    ranges = refused_ranges(etg, deps, sigs, forbid)
    bad = []
    for d in deps:
        if d["module"] != M_ETG or "kAnchor" in d["flags"]:
            continue
        k, hint = d["kind"], d.get("hint", 0)
        if k.startswith("Function"):
            s = sigs.get(d["sig"]) if d.get("sig") else None
            ext = (hint, hint + (s["len"] if s else 1))
        elif k == "CallSiteIn":
            ext = (hint, hint + max(1, len(d["pattern"].split()) - d["patOffset"])) if hint else None
        else:
            ext = None  # vtables, globals, fields, imports: data, never code of the check
        if k == "ImportOf" and "kWrite" in d["flags"]:  # a hook there runs inside every function that calls the import
            users = [u for u in import_users(etg, export_iat(etg, d["dll"], d["name"])) if any(zb <= u < ze for zb, ze in ranges)]
            if users:
                bad.append("%s is called from a range the resolver refuses (%s)" % (d["id"], ", ".join("0x%x" % u for u in users)))
        if ext and any(ext[0] < ze and zb < ext[1] for zb, ze in zones):
            bad.append("%s (0x%x..0x%x) overlaps the zone check's code" % (d["id"], ext[0], ext[1]))
        elif ext and "kWrite" in d["flags"] and any(ext[0] < ze and zb < ext[1] for zb, ze in ranges):
            bad.append("%s (0x%x..0x%x) lies in a range the resolver refuses" % (d["id"], ext[0], ext[1]))
        elif ext and "kWrite" in d["flags"] and k.startswith("Function") and hint in brackets:
            bad.append("%s (0x%x) calls into the zone check: a hook or timer there brackets it" % (d["id"], hint))
    if bad:
        sys.exit("zone check: " + "\nzone check: ".join(bad))

# ---------------------------------------------------------------------------------------------------------------
# Update-robust S1: NGModel.dll (ng_build.h's content-derived layout, the model hooks), the shadow caster counter's
# DX11Shader slots, the metaShader binder counters, the instance-manager counter.
# ---------------------------------------------------------------------------------------------------------------

def sig_ext(im, fn, extract=()):
    """im.sig with jump tables and extracted fields: a switch's `mov r32, [base + idx*4 + TABLE]` (TABLE an RVA inside
    the function) masks TABLE and every 4-byte entry of the tables (image-relative case addresses: they move with the
    code); the entries' offsets from the function's start are kept as a separate hash (rel) the payload checks.
    extract: (offset, length) of the displacements a Field dependency reads (masked as kExtract)."""
    if fn not in im.fns:
        sys.exit("0x%x has no .pdata root" % fn)
    end = im.fns[fn]
    out, tables, code_end, last = [], [], end, fn
    for ins in im.md.disasm(im.img[fn:end], fn):
        if ins.address >= code_end:
            break
        last = ins.address + ins.size
        for op in ins.operands:
            if op.type != capstone.x86.X86_OP_MEM:
                continue
            m = op.mem
            if m.base == capstone.x86.X86_REG_RIP:
                at, tail, target = rip_disp(ins)
                if not fn <= target < end:
                    out.append((ins.address + at - fn, 4, K_RIP, tail))
            elif m.base != 0 and m.index != 0 and m.scale == 4 and fn <= m.disp < end and disp_width(ins) == 4:
                out.append((ins.address + ins.disp_offset - fn, 4, K_JUMP, 0))
                tables.append(m.disp)
                code_end = min(code_end, m.disp)
        if ins.group(capstone.CS_GRP_BRANCH_RELATIVE) and ins.imm_size == 4:
            target = ins.operands[0].imm
            if not fn <= target < end:
                kind = K_CALL if ins.group(capstone.CS_GRP_CALL) else K_JUMP
                out.append((ins.address + ins.imm_offset - fn, 4, kind, 0))
    if last != code_end:
        sys.exit("0x%x: decode stops at 0x%x, code ends 0x%x" % (fn, last, code_end))
    rel = []
    if tables:
        t0 = min(tables)
        if (end - t0) % 4:
            sys.exit("0x%x: jump table 0x%x..0x%x is not whole entries" % (fn, t0, end))
        h = FNV_BASIS
        for at in range(t0, end, 4):
            entry = struct.unpack_from("<I", im.img, at)[0]
            if not fn <= entry < code_end:
                sys.exit("0x%x: jump table entry at 0x%x -> 0x%x outside the code" % (fn, at, entry))
            out.append((at - fn, 4, K_JUMP, 0))
            for b in struct.pack("<I", entry - fn):
                h = ((h ^ b) * FNV_PRIME) & 0xFFFFFFFFFFFFFFFF
        rel = [(t0 - fn, (end - t0) // 4, h)]
    for at, ln in extract:
        if any(a < at + ln and at < a + l for a, l, _, _ in out):
            sys.exit("0x%x: extracted field +0x%x overlaps a mask" % (fn, at))
        out.append((at, ln, K_EXTRACT, 0))
    out.sort()
    buf = bytearray(im.img[fn:end])
    for at, ln, _, _ in out:
        buf[at:at + ln] = b"\0" * ln
    return {"rva": fn, "len": end - fn, "hash": fnv(buf), "masks": out, "tables": rel}


def insns(im, fn, end=None):
    return list(im.md.disasm(im.img[fn:end or im.fns[fn]], fn))


def rip_uses(im, fn, target):
    """(offset, tail) of every RIP disp32 in fn's code that reaches target."""
    out = []
    for ins in insns(im, fn):
        rip = rip_disp(ins)
        if rip and rip[2] == target:
            out.append((ins.address + rip[0] - fn, rip[1]))
    return out


def call_at(im, fn, target):
    """Offset of fn's (only) E8 / E9 rel32 to target."""
    hits = [ins.address - fn for ins in insns(im, fn) if ins.bytes[0] in (0xE8, 0xE9) and ins.size == 5 and
            im.rel32(ins.address) == target]
    if len(hits) != 1:
        sys.exit("0x%x: %d calls to 0x%x" % (fn, len(hits), target))
    return hits[0]


def leaf_bytes(im, rva):
    """A leaf function without .pdata: its bytes through its first ret or indirect tail jump (no displacement to mask
    in it)."""
    for ins in insns(im, rva, rva + 0x40):
        if ins.mnemonic == "ret" or (ins.mnemonic == "jmp" and ins.operands[0].type == capstone.x86.X86_OP_MEM):
            return list(im.img[rva:ins.address + ins.size])
        if any(op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP for op in ins.operands) \
                or ins.group(capstone.CS_GRP_BRANCH_RELATIVE):
            sys.exit("leaf 0x%x has a relocatable operand" % rva)
    sys.exit("leaf 0x%x: no ret" % rva)


# Analysed RVAs (the installed 2.9.33 = 2.9.32 code; ng_build.h's 2.9.31 -> 2.9.32 map is the test oracle).
NG_MAT_VT, NG_SR_VT, NG_SMR_VT, NG_LODS_VT, NG_GLASS_VT = 0x59300, 0x59820, 0x59838, 0x5A018, 0x590D8
NG_ROUTE, NG_FLIR, NG_GLOBALS_EXPORT = 0x15E40, 0x57DF8, "?globals@model@@3PEAVGlobalsMT@1@EA"
NG_IMPORTS = {"getTexture": "?getTexture@PropertiesSet@model@@QEBAAEBUTexture2dProperties@2@I@Z",
              "valid": "?valid@Texture2dProperties@model@@QEBA_NXZ"}
DX_SHADER_VT = 0xB43B8
MS_VT = 0xD9CC8
ETG_IM2_VT, ETG_IM2_SLOT, ETG_IM2_FN = 0x14F4F8, 19, 0x9FBF0


def build_s1(ims, dep, built_deps, uses, levers, sigs, d_im2vt):
    ng, dx, ms, etg = ims["NGModel.dll"], ims["dx11backend.dll"], ims["metaShader.dll"], ims["edterrainGraphics41.dll"]
    M_NG, M_DX, M_MS = MODULES.index("NGModel.dll"), MODULES.index("dx11backend.dll"), MODULES.index("metaShader.dll")
    M_ETG = MODULES.index("edterrainGraphics41.dll")

    def vtable(im, module, enum, id_, rva):
        name, col = im.col(rva)
        return dep(id=id_, enum=enum, kind="VtableByRtti", module=module, rtti=name, colOffset=col,
                   vtLen=im.vtable_len(rva), flags="0", hint=rva)

    def slot_fn(im, module, enum, id_, d_vt, vt, slot, flags, extract=(), signed=True):
        t = im.ptr_rva(vt + 8 * slot)
        s = None
        if signed:
            sigs[enum] = sig_ext(im, t, extract)
            s = enum
        return dep(id=id_, enum=enum, kind="FunctionBySlot", module=module, parent=d_vt, at=slot, sig=s, flags=flags,
                   hint=t), t

    def field(module, enum, id_, use_list, allowed, hint):
        first = len(uses)
        uses.extend(use_list)
        return dep(id=id_, enum=enum, kind="FieldFrom", module=module, useFirst=first, useCount=len(use_list),
                   flags="0", hint=hint, allowed=allowed)

    def glob(module, enum, id_, use_list, need, deny, hint):
        first = len(uses)
        uses.extend(use_list)
        return dep(id=id_, enum=enum, kind="GlobalFrom", module=module, useFirst=first, useCount=len(use_list),
                   secNeed=need, secNot=deny, size=8, flags="0", hint=hint)

    def use(parent, at, width=4, tail=0):
        return dict(parent=parent, at=at, width=width, tail=tail, addend=0, modrmAt=0, mod=0)

    # ---- ModelMaterialMT: draw (vt[4]), drawShadow (vt[5]) with the texture fields it reads, submit, the
    # structured-buffer slot helper drawShadow's copy re-implements.
    d_mat = vtable(ng, M_NG, "NG_matVtbl", "ng.modelMaterialMT", NG_MAT_VT)
    ds = ng.ptr_rva(NG_MAT_VT + 5 * 8)
    tex, cnt = [], []
    for ins in insns(ng, ds):
        for op in ins.operands:
            if op.type == capstone.x86.X86_OP_MEM and op.mem.base not in (0, capstone.x86.X86_REG_RIP):
                if op.mem.disp in (0x240, 0x248) and op.mem.scale == 8:
                    tex.append(ins.address + ins.disp_offset - ds)
                elif op.mem.disp in (0x2D8, 0x2E0):
                    cnt.append(ins.address + ins.disp_offset - ds)
                else:
                    continue
                if disp_width(ins) != 4:
                    sys.exit("drawShadow: the texture field at 0x%x is not a disp32" % ins.address)
    if len(tex) != 1 or len(cnt) != 2:
        sys.exit("drawShadow: texture fields %s / %s" % (tex, cnt))
    d_ds, _ = slot_fn(ng, M_NG, "NG_drawShadow", "ng.drawShadow", d_mat, NG_MAT_VT, 5, "kWrite",
                      extract=[(a, 4) for a in tex + cnt])
    d_tex = field(M_NG, "NG_texHandles", "ng.material.textureHandles", [use(d_ds, a) for a in tex], [0x240, 0x248],
                  struct.unpack_from("<I", ng.img, ds + tex[0])[0])
    d_cnt = field(M_NG, "NG_texCount", "ng.material.textureCount", [use(d_ds, a) for a in cnt], [0x2D8, 0x2E0],
                  struct.unpack_from("<I", ng.img, ds + cnt[0])[0])
    last = insns(ng, ds)[-1]
    if last.mnemonic != "jmp" or last.size != 5:
        sys.exit("drawShadow does not end in its tail jump to the submit")
    submit = ng.rel32(last.address)
    sigs["NG_submit"] = sig_ext(ng, submit)
    d_sub = dep(id="ng.submit", enum="NG_submit", kind="FunctionByCall", module=M_NG, parent=d_ds,
                at=last.address - ds, sig="NG_submit", flags="0", hint=submit)
    sb_call = [h for h in ng.count([0x48, 0x83, 0xC1, 0x78, 0xE8, None, None, None, None], ds, ng.fns[ds])]
    if len(sb_call) != 1:
        sys.exit("drawShadow: structured-buffer slot call %s" % sb_call)
    leaf = ng.rel32(sb_call[0] + 4)
    lb = leaf_bytes(ng, leaf)
    if ng.count(lb) != [leaf]:
        sys.exit("structured-buffer slot helper not unique")
    d_leaf = dep(id="ng.sbSlotHelper", enum="NG_sbLeaf", kind="CallSiteIn", module=M_NG, parent=-1, pattern=pat_text(lb),
                 patOffset=0, callee=-1, calleeAt=0, flags="0", minCount=1, hint=leaf)
    d_sbc = dep(id="ng.drawShadow.sbSlotCall", enum="NG_sbCall", kind="CallSiteIn", module=M_NG, parent=d_ds,
                pattern="48 83 C1 78 E8 ?? ?? ?? ??", patOffset=4, callee=d_leaf, calleeAt=4, flags="0", minCount=1,
                hint=sb_call[0] + 4)
    # Globals and the two ModelDesc imports drawShadow calls through: the RIP targets of its own instructions (and of
    # draw's and SceneRenderable vt[1]'s for globals); every use must agree.
    exp = {e.name.decode(): e.address for e in ng.pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name}
    g_rva = exp[NG_GLOBALS_EXPORT]
    draw = ng.ptr_rva(NG_MAT_VT + 4 * 8)
    sr = ng.ptr_rva(NG_SR_VT + 8)
    imp = {}
    for e in ng.pe.DIRECTORY_ENTRY_IMPORT:
        for i in e.imports:
            for k, n in NG_IMPORTS.items():
                if i.name and i.name.decode() == n:
                    imp[k] = i.address - ng.base
    # ---- SceneRenderable vt[1] (the triangle counter add's LOCK prefix is ours to patch: extracted, F0 or 3E).
    d_srvt = vtable(ng, M_NG, "NG_srVtbl", "ng.sceneRenderable", NG_SR_VT)
    lock = [ins.address - sr for ins in insns(ng, sr) if ins.bytes[0] == 0xF0]
    if len(lock) != 1:
        sys.exit("SceneRenderable vt[1]: lock prefix %s" % lock)
    d_sr, _ = slot_fn(ng, M_NG, "NG_srRender", "ng.sceneRenderable.render", d_srvt, NG_SR_VT, 1, "kWrite",
                      extract=[(lock[0], 1)])
    d_lock = field(M_NG, "NG_srLock", "ng.sceneRenderable.counterPrefix", [use(d_sr, lock[0], 1)],
                   [0xFFFFFFF0, 0x3E], 0xFFFFFFF0)
    sigs["NG_draw"] = sig_ext(ng, draw)
    d_draw = dep(id="ng.draw", enum="NG_draw", kind="FunctionBySlot", module=M_NG, parent=d_mat, at=4, sig="NG_draw",
                 flags="0", hint=draw)
    sigs["NG_route"] = sig_ext(ng, NG_ROUTE)
    d_route = dep(id="ng.drawRoute", enum="NG_route", kind="FunctionByCall", module=M_NG, parent=d_draw,
                  at=call_at(ng, draw, NG_ROUTE), sig="NG_route", flags="0", hint=NG_ROUTE)
    d_glob = glob(M_NG, "NG_globals", "ng.globals",
                  [use(d_ds, a, 4, t) for a, t in rip_uses(ng, ds, g_rva)] +
                  [use(d_draw, a, 4, t) for a, t in rip_uses(ng, draw, g_rva)] +
                  [use(d_sr, a, 4, t) for a, t in rip_uses(ng, sr, g_rva)], "IMAGE_SCN_MEM_WRITE",
                  "IMAGE_SCN_MEM_EXECUTE", g_rva)
    d_igt = glob(M_NG, "NG_iatGetTexture", "ng.iat.getTexture",
                 [use(d_ds, a, 4, t) for a, t in rip_uses(ng, ds, imp["getTexture"])], "IMAGE_SCN_MEM_READ",
                 "IMAGE_SCN_MEM_EXECUTE", imp["getTexture"])
    d_iva = glob(M_NG, "NG_iatValid", "ng.iat.valid",
                 [use(d_ds, a, 4, t) for a, t in rip_uses(ng, ds, imp["valid"])], "IMAGE_SCN_MEM_READ",
                 "IMAGE_SCN_MEM_EXECUTE", imp["valid"])
    if struct.unpack_from("<f", ng.img, NG_FLIR)[0] != 1.0:
        sys.exit("FLIR threshold is not 1.0")
    d_flir = glob(M_NG, "NG_flirThreshold", "ng.flirThreshold",
                  [use(d_draw, a, 4, t) for a, t in rip_uses(ng, draw, NG_FLIR)], "IMAGE_SCN_MEM_READ",
                  "IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE", NG_FLIR)
    for d in (d_glob, d_igt, d_iva, d_flir):
        if not built_deps[d]["useCount"]:
            sys.exit("%s: no use" % built_deps[d]["id"])
    # ---- ShadowMapRenderable vt[1]: a leaf tail jump to the material's slot 5 (no .pdata: its exact bytes).
    d_smrvt = vtable(ng, M_NG, "NG_smrVtbl", "ng.shadowMapRenderable", NG_SMR_VT)
    d_smr, smr = slot_fn(ng, M_NG, "NG_smrRender", "ng.shadowMapRenderable.render", d_smrvt, NG_SMR_VT, 1, "0",
                         signed=False)
    sb = leaf_bytes(ng, smr)
    if sb[-4:] != [0x48, 0xFF, 0x60, 0x28] or ng.count(sb) != [smr]:
        sys.exit("ShadowMapRenderable vt[1] is not the unique tail jump to slot 5")
    d_smrb = dep(id="ng.shadowMapRenderable.tailJump", enum="NG_smrBody", kind="CallSiteIn", module=M_NG, parent=-1,
                 pattern=pat_text(sb), patOffset=0, callee=-1, calleeAt=0, flags="0", minCount=1, hint=smr)
    # ---- NGModelLodsMT::ParseMT2 (vt[31]), GlassMaterialMT::drawShadow (vt[5]).
    d_lods = vtable(ng, M_NG, "NG_lodsVtbl", "ng.ngModelLodsMT", NG_LODS_VT)
    d_parse, _ = slot_fn(ng, M_NG, "NG_parseMT2", "ng.ngModelLodsMT.parseMT2", d_lods, NG_LODS_VT, 31, "kWrite")
    d_glass = vtable(ng, M_NG, "NG_glassVtbl", "ng.glassMaterialMT", NG_GLASS_VT)
    d_gds, _ = slot_fn(ng, M_NG, "NG_glassDrawShadow", "ng.glassMaterialMT.drawShadow", d_glass, NG_GLASS_VT, 5,
                       "kWrite")
    # ---- dx11backend DX11Shader: destructor (vt[0]) and setTexture (vt[26]), hooked by the shadow texture skip and
    # the shadow caster counter.
    d_shvt = vtable(dx, M_DX, "DX_shaderVtbl", "dx.dx11Shader", DX_SHADER_VT)
    d_shd, _ = slot_fn(dx, M_DX, "DX_shaderDtor", "dx.dx11Shader.dtor", d_shvt, DX_SHADER_VT, 0, "kWrite")
    d_sht, _ = slot_fn(dx, M_DX, "DX_shaderSetTexture", "dx.dx11Shader.setTexture", d_shvt, DX_SHADER_VT, 26, "kWrite")
    # ---- metaShader MetaShaderImpl2 setupParams (vt[14]) / render (vt[15]); edterrainGraphics41 InstanceManager2
    # vt[19] (timed: the zone check's forbidden zone applies).
    d_msvt = vtable(ms, M_MS, "MS_vtbl", "ms.metaShaderImpl2", MS_VT)
    d_mss, _ = slot_fn(ms, M_MS, "MS_setupParams", "ms.metaShaderImpl2.setupParams", d_msvt, MS_VT, 14, "kWrite")
    d_msr, _ = slot_fn(ms, M_MS, "MS_render", "ms.metaShaderImpl2.render", d_msvt, MS_VT, 15, "kWrite")
    if etg.ptr_rva(ETG_IM2_VT + 8 * ETG_IM2_SLOT) != ETG_IM2_FN:
        sys.exit("InstanceManager2 vt[19] moved")
    d_im2, _ = slot_fn(etg, M_ETG, "ETG_im2Marking", "etg.instanceManager2.visibilityMarking", d_im2vt, ETG_IM2_VT,
                       ETG_IM2_SLOT, "kWrite")

    levers.append(("NgTextureLayout", "NGModel material texture layout", [d_mat, d_ds, d_tex, d_cnt]))
    levers.append(("ShadowTextureSkipNg", "shadow texture skip (NGModel)",
                   [d_mat, d_ds, d_tex, d_cnt, d_sub, d_leaf, d_sbc, d_glob, d_igt, d_iva]))
    levers.append(("ShadowTextureSkipDx", "shadow texture skip (DX11Shader)", [d_shvt, d_shd, d_sht]))
    levers.append(("ShadowInstNg", "shadow inst (NGModel)", [d_mat]))
    levers.append(("GbSelection", "gbuffer inst selection mirror",
                   [d_mat, d_draw, d_route, d_srvt, d_sr, d_lock, d_flir]))
    levers.append(("GbCount", "g-buffer counter", [d_srvt, d_sr, d_lock, d_mat]))
    levers.append(("ModelTiming", "model timing", [d_lods, d_parse]))
    levers.append(("ShadowCount", "shadow caster counter", [d_glass, d_gds, d_mat, d_ds, d_shvt, d_sht]))
    levers.append(("ShadowBatchNg", "shadow batching (NGModel)", [d_smrvt, d_mat]))
    levers.append(("ShadowBatchTailJump", "shadow batching leader copy", [d_smrvt, d_smr, d_smrb, d_mat]))
    levers.append(("BinderCount", "binder counters", [d_msvt, d_mss, d_msr]))
    levers.append(("ImCount", "instance-manager counter", [d_im2vt, d_im2]))
    for name, s in (("Draw", sigs["NG_draw"]), ("Route", sigs["NG_route"])):
        off, count, h = s["tables"][0]
        FACTS.append(("kNg%sTableOff" % name, "uint32_t", "0x%xu" % off))
        FACTS.append(("kNg%sTableCount" % name, "uint32_t", "%du" % count))
        FACTS.append(("kNg%sTableRel" % name, "uint64_t", "0x%016xull" % h))


# ---------------------------------------------------------------------------------------------------------------
# Wave 1, streams S4 (Scene) + S5 (dx11backend): the shipped levers first
# ---------------------------------------------------------------------------------------------------------------

# Mask kind of an image-relative 32-bit value inside a function's extent (a switch's jump-table entry, the table's own
# RVA in `mov ecx, [rdx+rax*4+table]`): zeroed in the masked hash like a relocation; the lever checks those values
# relative to the function's start against kImageRelHash_* (the switch's shape, wherever the function lies).
K_IMAGE_REL = 4
S45_FACTS = []

# Scene: sortAndBatchSingleCollection and its three callers (shadow_rec.h kSortRva / kSortSites, oracles). The sort
# function has an identical twin (another instantiation, 0x25aa0, its own three callers): it is identified as the
# target of the call inside its unique caller 0xfd40, never by its own bytes.
SC_SORT = 0x25BF0
SC_SITES = [(0xFF87, 0xFD40), (0x1722C, 0x171E0), (0x259FA, 0x25780)]
# dx11backend: split filter (split_filter.h kSites / kTables / kCode, oracles).
DX_APB, DX_ASB = 0x67F90, 0x68470
DX_DRAW_EXPORT = "?draw@DX11Renderer@RenderAPI@@UEAAXHPEAUIShader@2@W4PRIMTYPE_ENUM@render@@HHHPEBD@Z"
DX_SVB_EXPORT = "?setVertexBuffers@DX11Renderer@RenderAPI@@IEAAXPEAVDX11Shader@2@AEAVDX11ShaderTechnique@2@H@Z"
DX_SRV_EXPORT = ("?setShaderResources@DX11Renderer@RenderAPI@@QEAAXW4enShaderType@2@P8ID3D11DeviceContext@@EAAXIIPEBQ"
                 "EAUID3D11ShaderResourceView@@@ZII1@Z")
DX_DRAW, DX_SVB, DX_SRV = 0x14870, 0x1AD10, 0x1AC20
DX_SF_SITES = {"blend": [0x67FF1], "depth": [0x68022], "raster": [0x6804C],
               "topology": [0x149F2, 0x14A13, 0x14A38, 0x14A6A, 0x14A8F, 0x14ABD, 0x14ADE, 0x14B0D, 0x14B38],
               "inputLayout": [0x1AD61, 0x1ADA4]}
DX_SF_SLOT = {"blend": 35, "depth": 36, "raster": 43, "topology": 24, "inputLayout": 17}  # ID3D11DeviceContext
DX_VS_TABLE, DX_PS_TABLE = 0x11D1A0, 0x11D178
DX_SRV_SITES = [0x68546, 0x688B8]
DX_INNER_RT_VT, DX_INNER_RT_SLOT8 = 0xB28D8, 0x33F70
# Scene: the partition weight code (part_weights.h; Scene 0x20618 multiplies the weight by the visible count).
SC_PART_FILL, SC_COLLECT = (0x17740, 0x17BE0), 0x1FE40
# edCore: the frame heap (frame_heap.h). quick_get_memory is a leaf (no .pdata): its position-free bytes up to the ret.
DX_CB_VT, DX_CB_UPDATE = 0xB1358, 0xB970  # tex_bind.h cbupload (oracles)
ED_GET_EXPORT = "?quick_get_memory@?$TFrameMemoryHeap@$00@@QEAAPEAX_K@Z"
ED_RESET_EXPORT = "?reset_memory@?$TFrameMemoryHeap@$00@@QEAAXXZ"


def masks_until(im, fn, stop, end):
    """Image.masks over [fn, stop) (the code before a trailing jump table), targets inside [fn, end) kept."""
    out, last = [], fn
    for ins in im.md.disasm(im.img[fn:stop], fn):
        last = ins.address + ins.size
        rip = rip_disp(ins)
        if rip:
            if not fn <= rip[2] < end:
                out.append((ins.address + rip[0] - fn, 4, K_RIP, rip[1]))
        elif disp_width(ins) == 4:
            mem = [op for op in ins.operands if op.type == capstone.x86.X86_OP_MEM]
            if mem and mem[0].mem.index != 0 and fn <= (mem[0].mem.disp & 0xFFFFFFFF) < end:
                out.append((ins.address + ins.disp_offset - fn, 4, K_IMAGE_REL, 0))
        if ins.group(capstone.CS_GRP_BRANCH_RELATIVE) and ins.imm_size == 4:
            target = ins.operands[0].imm
            if not fn <= target < end:
                kind = K_CALL if ins.group(capstone.CS_GRP_CALL) else K_JUMP
                out.append((ins.address + ins.imm_offset - fn, 4, kind, 0))
    if last != stop:
        sys.exit("0x%x: decode stops at 0x%x, code ends 0x%x" % (fn, last, stop))
    return out


def sig_switch(im, fn):
    """A function whose .pdata extent ends in its switch's jump table: code masks as usual, the table's RVA operand
    and every entry as K_IMAGE_REL; returns the signature and the hash of those values relative to the function."""
    end = im.fns[fn]
    table = None
    for ins in im.md.disasm(im.img[fn:end], fn):
        mem = [op for op in ins.operands if op.type == capstone.x86.X86_OP_MEM]
        if disp_width(ins) == 4 and mem and mem[0].mem.base != capstone.x86.X86_REG_RIP and mem[0].mem.index != 0:
            d = mem[0].mem.disp & 0xFFFFFFFF
            if fn < d < end:
                table = d if table is None else min(table, d)
        if table is not None and ins.address >= table:
            break
    if table is None or (end - table) % 4:
        sys.exit("0x%x: no jump table at the end of its extent" % fn)
    m = masks_until(im, fn, table, end)
    for k in range((end - table) // 4):
        e = struct.unpack_from("<I", im.img, table + 4 * k)[0]
        if not fn <= e < table:
            sys.exit("0x%x: jump-table entry %d leaves the function" % (fn, k))
        m.append((table - fn + 4 * k, 4, K_IMAGE_REL, 0))
    m.sort()
    buf = bytearray(im.img[fn:end])
    rel = bytearray()
    for at, ln, kind, _ in m:
        if kind == K_IMAGE_REL:
            rel += struct.pack("<i", struct.unpack_from("<I", im.img, fn + at)[0] - fn)
        buf[at:at + ln] = b"\0" * ln
    return {"rva": fn, "len": end - fn, "hash": fnv(buf), "masks": m}, fnv(rel)


def build_s45(ims, dep, uses, levers, sigs, sig_of):
    dx, sc = ims["dx11backend.dll"], ims["Scene.dll"]
    DXM, SCM = MODULES.index("dx11backend.dll"), MODULES.index("Scene.dll")

    def unique_by_sig(im, name):
        s = sigs[name]
        n = 0
        for b, e in im.fns.items():
            if e - b != s["len"]:
                continue
            buf = bytearray(im.img[b:e])
            for at, ln, _, _ in s["masks"]:
                buf[at:at + ln] = b"\0" * ln
            n += fnv(buf) == s["hash"]
        return n

    def site_offsets(name, parent_rva, rvas):
        S45_FACTS.append("inline constexpr uint16_t %s[] = {%s};" % (name, ", ".join("0x%x" % (r - parent_rva) for r in rvas)))

    # ---- ShadowRecorder (and GBufferRecorder, the dev counters): Scene's sort call sites ---------------------
    callers = []
    for k, (site, parent) in enumerate(SC_SITES):
        if sc.rel32(site) != SC_SORT or sc.img[site] != 0xE8:
            sys.exit("Scene sort site 0x%x does not call 0x%x" % (site, SC_SORT))
        name = sig_of(sc, "SC_sortCaller%d" % k, parent)
        if not sigs[name]["rva"] <= site < sigs[name]["rva"] + sigs[name]["len"]:
            sys.exit("Scene sort site 0x%x outside its caller" % site)
        callers.append(name)
    for k in (0, 2):
        if unique_by_sig(sc, callers[k]) != 1:
            sys.exit("Scene sort caller %d is not unique by its signature" % k)
    d_c0 = dep(id="scene.sortCaller0", enum="SC_sortCaller0", kind="FunctionByHash", module=SCM, sig=callers[0],
               flags="kWrite", hint=SC_SITES[0][1])
    srt = sig_of(sc, "SC_sort", SC_SORT)
    d_sort = dep(id="scene.sortSingleCollection", enum="SC_sort", kind="FunctionByCall", module=SCM, parent=d_c0,
                 at=SC_SITES[0][0] - SC_SITES[0][1], sig=srt, flags="0", hint=SC_SORT)
    d_c2 = dep(id="scene.sortCaller2", enum="SC_sortCaller2", kind="FunctionByHash", module=SCM, sig=callers[2],
               flags="kWrite", hint=SC_SITES[2][1])
    site_deps = []
    for k, (site, parent) in enumerate(SC_SITES):
        p = list(sc.img[site - 8:site + 1]) + [None] * 4 + list(sc.img[site + 5:site + 13])
        hits = [h for h in sc.count(p) if sc.rel32(h + 8) == SC_SORT]
        if hits != [site - 8]:
            sys.exit("Scene sort site %d: pattern + callee gives %s" % (k, [hex(h) for h in hits]))
        if k == 1:  # its caller has a twin (0x17150, calling the twin sort): found module-wide, callee = the sort
            site_deps.append(dep(id="scene.sortSite1", enum="SC_sortSite1", kind="CallSiteIn", module=SCM, parent=-1,
                                 pattern=pat_text(p), patOffset=8, callee=d_sort, calleeAt=8, flags="kWrite | kMulti",
                                 minCount=1, hint=site))
        else:
            site_deps.append(dep(id="scene.sortSite%d" % k, enum="SC_sortSite%d" % k, kind="CallSiteIn", module=SCM,
                                 parent=d_c0 if k == 0 else d_c2, pattern=pat_text(p), patOffset=8, callee=d_sort,
                                 calleeAt=8, flags="kWrite", minCount=1, hint=site))
    S45_FACTS.append("// Each Scene sort call site's offset in its caller (site 1's caller has a twin by its bytes: the")
    S45_FACTS.append("// lever checks the function containing that site against kSig_SC_sortCaller1).")
    site_offsets("kSortSiteInCaller", 0, [s - p for s, p in SC_SITES])
    levers.append(("ShadowRecSort", "shadow recorder Scene sort sites", [d_c0, d_sort, d_c2] + site_deps))

    # ---- Shadow / G-buffer recorders: the render-target inner texture class ---------------------------------
    name, col = dx.col(DX_INNER_RT_VT)
    if name != ".?AVDX11TextureInternalImpl@RenderAPI@@" or dx.ptr_rva(DX_INNER_RT_VT + 64) != DX_INNER_RT_SLOT8:
        sys.exit("DX11TextureInternalImpl vtable / slot 8 moved")
    if dx.img[dx.ptr_rva(DX_INNER_RT_VT + 32):dx.ptr_rva(DX_INNER_RT_VT + 32) + 4] != bytes([0x8B, 0x41, 0x50, 0xC3]):
        sys.exit("DX11TextureInternalImpl slot 4 is not the plain getter")
    d_rtvt = dep(id="dx.textureInternalImpl", enum="DX_innerRtVtbl", kind="VtableByRtti", module=DXM, rtti=name,
                 colOffset=col, vtLen=dx.vtable_len(DX_INNER_RT_VT), flags="0", hint=DX_INNER_RT_VT)
    g8 = sig_of(dx, "DX_innerRtGenMips", DX_INNER_RT_SLOT8)
    d_rt8 = dep(id="dx.textureInternalImpl.generateMips", enum="DX_innerRtGenMips", kind="FunctionBySlot", module=DXM,
                parent=d_rtvt, at=8, sig=g8, flags="0", hint=DX_INNER_RT_SLOT8)
    levers.append(("InnerRt", "recorders render-target textures", [d_rtvt, d_rt8]))

    # ---- SplitFilter --------------------------------------------------------------------------------------
    apb = sig_of(dx, "DX_applyPassBlock", DX_APB)
    asb = sig_of(dx, "DX_applyShaderBlock", DX_ASB)
    svb = sig_of(dx, "DX_setVertexBuffers", DX_SVB)
    dsig, drel = sig_switch(dx, DX_DRAW)
    sigs["DX_draw"] = dsig
    exports = {e.name.decode(): e.address for e in dx.pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name}
    if exports.get(DX_DRAW_EXPORT) != DX_DRAW or exports.get(DX_SVB_EXPORT) != DX_SVB or exports.get(DX_SRV_EXPORT) != DX_SRV:
        sys.exit("DX11Renderer draw / setVertexBuffers / setShaderResources exports moved")
    d_apb = dep(id="dx.applyPassBlock", enum="DX_applyPassBlock", kind="FunctionByPattern", module=DXM,
                pattern=pat_text(head_pattern(dx, sigs[apb])), patOffset=0, sig=apb, flags="kWrite", hint=DX_APB)
    d_asb = dep(id="dx.applyShaderBlock", enum="DX_applyShaderBlock", kind="FunctionByPattern", module=DXM,
                pattern=pat_text(head_pattern(dx, sigs[asb])), patOffset=0, sig=asb, flags="kWrite", hint=DX_ASB)
    d_draw = dep(id="dx.renderer.draw", enum="DX_draw", kind="FunctionByExport", module=DXM, name=DX_DRAW_EXPORT,
                 sig="DX_draw", flags="kWrite", hint=DX_DRAW)
    d_svb = dep(id="dx.renderer.setVertexBuffers", enum="DX_setVertexBuffers", kind="FunctionByExport", module=DXM,
                name=DX_SVB_EXPORT, sig=svb, flags="kWrite", hint=DX_SVB)
    parents = {"blend": (d_apb, DX_APB), "depth": (d_apb, DX_APB), "raster": (d_apb, DX_APB),
               "topology": (d_draw, DX_DRAW), "inputLayout": (d_svb, DX_SVB)}
    sf = []
    for op in ("blend", "depth", "raster", "topology", "inputLayout"):
        parent, prva = parents[op]
        p = [0xFF, 0x90] + list(struct.pack("<I", DX_SF_SLOT[op] * 8))
        plen = sigs[{DX_APB: apb, DX_DRAW: "DX_draw", DX_SVB: svb}[prva]]["len"]
        hits = dx.count(p, prva, prva + plen)
        if hits != DX_SF_SITES[op]:
            sys.exit("split filter %s sites: %s" % (op, [hex(h) for h in hits]))
        multi = len(hits) > 1
        sf.append(dep(id="dx.splitFilter." + op, enum="DX_sf_" + op, kind="CallSiteIn", module=DXM, parent=parent,
                      pattern=pat_text(p), patOffset=0, callee=-1, calleeAt=0,
                      flags="kWrite | kMulti" if multi else "kWrite", minCount=len(hits), hint=hits[0]))
        site_offsets("kSf_" + op, prva, hits)
    S45_FACTS.insert(0, "inline constexpr uint64_t kImageRelHash_DX_draw = 0x%016xull;  // its switch table, relative" % drel)
    # The FX per-stage call tables: ApplyShaderBlock reads each table's SRV entry (+0x18) by RIP.
    tables = {}
    for stage, base_rva in (("Vs", DX_VS_TABLE), ("Ps", DX_PS_TABLE)):
        found = []
        for at, ln, kind, tail in sigs[asb]["masks"]:
            if kind == K_RIP and dx.rip(DX_ASB + at, tail) == base_rva + 0x18:
                found.append(dict(parent=d_asb, at=at, width=4, tail=tail, addend=0x18, modrmAt=0, mod=0))
        if len(found) != 1:
            sys.exit("ApplyShaderBlock: %d reads of the %s table's SRV entry" % (len(found), stage))
        for k in range(5):  # five vcall thunks per stage: mov rax, [rcx]; jmp [rax+disp]
            t = dx.ptr_rva(base_rva + 8 * k)
            if t is None or dx.img[t:t + 4] != b"\x48\x8b\x01\xff":
                sys.exit("FX %s call table entry %d is not a vcall thunk" % (stage, k))
        first = len(uses)
        uses.extend(found)
        tables[stage] = dep(id="dx.fx%sCallTable" % stage, enum="DX_fx%sTable" % stage, kind="GlobalFrom", module=DXM,
                            useFirst=first, useCount=1, secNeed="IMAGE_SCN_MEM_WRITE", secNot="IMAGE_SCN_MEM_EXECUTE",
                            size=0x28, flags="kWrite", hint=base_rva)
    levers.append(("SplitFilter", "split filter", [d_apb, d_asb, d_draw, d_svb] + sf + [tables["Vs"], tables["Ps"]]))

    # ---- SrvTailTrim / SrvSpanCount: setShaderResources and its two calls in ApplyShaderBlock ----------------
    srv = sig_of(dx, "DX_setShaderResources", DX_SRV)
    d_srv = dep(id="dx.renderer.setShaderResources", enum="DX_setShaderResources", kind="FunctionByExport", module=DXM,
                name=DX_SRV_EXPORT, sig=srv, flags="0", hint=DX_SRV)
    p = [0xE8, None, None, None, None]
    hits = [h for h in dx.count(p, DX_ASB, DX_ASB + sigs[asb]["len"]) if dx.rel32(h) == DX_SRV]
    if hits != DX_SRV_SITES:
        sys.exit("setShaderResources call sites: %s" % [hex(h) for h in hits])
    d_srvs = dep(id="dx.applyShaderBlock.srvCalls", enum="DX_srvSites", kind="CallSiteIn", module=DXM, parent=d_asb,
                 pattern=pat_text(p), patOffset=0, callee=d_srv, calleeAt=0, flags="kWrite | kMulti",
                 minCount=len(hits), hint=hits[0])
    site_offsets("kSrvSites", DX_ASB, hits)
    levers.append(("SrvSites", "setShaderResources call sites", [d_asb, d_srv, d_srvs]))

    # ---- CostWeights: Scene's partition code (the weight getter's two callers, the collect that splits by it) -----
    # The lever times collectRenderables and returns its own weight from the getter (Visualizer / animator slots,
    # reloc.h); what it relies on in Scene is that the weight only places chunk boundaries: the two functions that
    # store the getter's value into the partition entries (+0x10, stride 0x48) and collectSceneObjectsRenderables,
    # which multiplies it by the visible count and splits by it (IView+0x190). All three by their masked hash.
    pw = []
    for name, rva in (("SC_partitionFill0", SC_PART_FILL[0]), ("SC_partitionFill1", SC_PART_FILL[1]),
                      ("SC_collectObjects", SC_COLLECT)):
        sig_of(sc, name, rva)
        if unique_by_sig(sc, name) != 1:
            sys.exit("Scene %s is not unique by its signature" % name)
        pw.append(dep(id="scene." + name[3:], enum=name, kind="FunctionByHash", module=SCM, sig=name, flags="0", hint=rva))
    levers.append(("CostWeights", "partition weights Scene partition code", pw))

    # ---- FrameHeapSlabs: edCore's TFrameMemoryHeap<1> -------------------------------------------------------
    # The slabs read the heap's cursor (+0x18) and limit (+0x10) and take 16-byte aligned blocks: all of it is
    # quick_get_memory's own code (lea / and -16 / lock xadd [rcx+0x18] / cmp [rcx+0x10] / cmova 0 / ret), compared
    # whole by the lever (no displacement in it). reset_memory by its masked hash; the lever also checks that edCore
    # never calls it itself (only the users' imports, which it hooks).
    ed = ims["edCore.dll"]
    EDM = MODULES.index("edCore.dll")
    exports = {e.name.decode(): e.address for e in ed.pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name}
    get, reset = exports[ED_GET_EXPORT], exports[ED_RESET_EXPORT]
    body = []
    for ins in ed.md.disasm(ed.img[get:get + 0x40], get):
        if disp_width(ins) == 4 or ins.group(capstone.CS_GRP_BRANCH_RELATIVE) or "rip" in ins.op_str:
            sys.exit("quick_get_memory is not position-free")
        body += list(ins.bytes)
        if ins.mnemonic == "ret":
            break
    else:
        sys.exit("quick_get_memory: no ret")
    if get in ed.fns:
        sys.exit("quick_get_memory has a .pdata entry now: give it a signature")
    calls = [h for op in (0xE8, 0xE9) for h in ed.count([op, None, None, None, None]) if ed.rel32(h) == reset]
    if calls:
        sys.exit("edCore calls reset_memory itself at %s" % [hex(h) for h in calls])
    d_get = dep(id="edcore.quickGetMemory", enum="ED_quickGetMemory", kind="ExportOf", module=EDM, name=ED_GET_EXPORT,
                flags="0")
    rs = sig_of(ed, "ED_resetMemory", reset)
    d_reset = dep(id="edcore.resetMemory", enum="ED_resetMemory", kind="FunctionByExport", module=EDM,
                  name=ED_RESET_EXPORT, sig=rs, flags="0", hint=reset)
    levers.append(("FrameHeap", "frame heap slabs", [d_get, d_reset]))

    # ---- SkipSameConstantUpload (dev): DX11ConstantBuffer::update through its vtable ---------------------------
    # The hook reads the object's GPU buffer (+0x28) and map mode (+0x20): both inside update's hashed bytes.
    name, col = dx.col(DX_CB_VT)
    if name != ".?AVDX11ConstantBuffer@RenderAPI@@" or dx.ptr_rva(DX_CB_VT + 16) != DX_CB_UPDATE:
        sys.exit("DX11ConstantBuffer vtable / slot 2 moved")
    d_cbvt = dep(id="dx.constantBuffer", enum="DX_constantBufferVtbl", kind="VtableByRtti", module=DXM, rtti=name,
                 colOffset=col, vtLen=dx.vtable_len(DX_CB_VT), flags="0", hint=DX_CB_VT)
    cu = sig_of(dx, "DX_constantBufferUpdate", DX_CB_UPDATE)
    d_cbu = dep(id="dx.constantBuffer.update", enum="DX_constantBufferUpdate", kind="FunctionBySlot", module=DXM,
                parent=d_cbvt, at=2, sig=cu, flags="kWrite", hint=DX_CB_UPDATE)
    levers.append(("ConstantUpload", "constant buffer upload", [d_cbvt, d_cbu]))
    S45_FACTS.append("inline constexpr uint8_t kQuickGetMemory[] = {%s};  // position-free, up to its ret" %
                     ", ".join("0x%02x" % b for b in body))


# ---------------------------------------------------------------------------------------------------------------
# Wave 1 remainder (integration round): the shipped levers S4/S5 left on reloc.h. NGModel's model allocator (the
# allocator slabs and big model pages: the Page layout learnt from allocate / scan), edCore's task-queue clock
# (SyncTaskQueue::proceed's four ED_get_time calls), dx11backend's texture streaming dedupe (DX11Texture vt[23]) and
# FX constant buffer skip (SConstantBuffer vt[31], its flag / override fields learnt).
# ---------------------------------------------------------------------------------------------------------------

# The analysed build's places (oracles and the generator's starting points only).
NG_SBM_VT, NG_SBM_RESET_SLOT = 0x58650, 7
NG_SBM_ALLOC, NG_SBM_SCAN = 0xBF30, 0xC1B0
NG_ALLOC_PATCH = 14   # allocslab's detour: the first 14 bytes of allocate (masked: an earlier payload's detour stays)
NG_EDMUTEX = {"lock": "?lock@mutex@ed@@QEAAXXZ", "unlock": "?unlock@mutex@ed@@QEAAXXZ"}
ED_GET_TIME_EXPORT, ED_PROCEED_EXPORT = "ED_get_time", "?proceed@SyncTaskQueue@ed@@QEAANN@Z"
DX_TEX_VT, DX_TEX_SLOT = 0xB7140, 23
DX_FXCB_VT, DX_FXCB_SLOT = 0xB9400, 31
W1B_FACTS = []


def find_uses(im, fn, value, part="disp", kinds=None):
    """The instructions of fn whose memory displacement (part "disp": a base register, no index, no RIP) or last
    immediate (part "imm") is `value`; kinds: the mnemonics allowed (None: any)."""
    out = []
    for ins in insns(im, fn):
        if kinds and ins.mnemonic not in kinds:
            continue
        if part == "disp":
            mem = [op for op in ins.operands if op.type == capstone.x86.X86_OP_MEM]
            if mem and mem[0].mem.base not in (0, capstone.x86.X86_REG_RIP) and mem[0].mem.index == 0 and \
                    mem[0].mem.disp == value and disp_width(ins) in (1, 4):
                out.append(ins.address)
        else:
            imm = [op for op in ins.operands if op.type == capstone.x86.X86_OP_IMM]
            if imm and imm[-1].imm == value and ins.imm_size in (1, 4):
                out.append(ins.address)
    return out


def leaf_local(im, rva):
    """A leaf without .pdata whose branches stay inside it (short loops): its exact bytes through its last ret."""
    end = None
    for ins in insns(im, rva, rva + 0x80):
        if any(op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP for op in ins.operands):
            sys.exit("leaf 0x%x has a RIP operand" % rva)
        if ins.group(capstone.CS_GRP_BRANCH_RELATIVE) and not rva <= ins.operands[0].imm < rva + 0x80:
            sys.exit("leaf 0x%x branches out" % rva)
        if ins.mnemonic == "ret":
            end = ins.address + ins.size
            break
    if end is None:
        sys.exit("leaf 0x%x: no ret" % rva)
    for ins in insns(im, rva, end):
        if ins.group(capstone.CS_GRP_BRANCH_RELATIVE) and not rva <= ins.operands[0].imm < end:
            sys.exit("leaf 0x%x branches past its ret" % rva)
    return list(im.img[rva:end])


def build_w1b(ims, deps_ref, dep, uses, levers, sigs, sig_of):
    ng, ed, dx = ims["NGModel.dll"], ims["edCore.dll"], ims["dx11backend.dll"]
    NGM, EDM, DXM = MODULES.index("NGModel.dll"), MODULES.index("edCore.dll"), MODULES.index("dx11backend.dll")

    def fields(module, spec):
        """spec: (id, enum, [uses], hint) -> FieldFrom dependencies (every use must agree; the value is learnt)."""
        out = []
        for id_, enum, us, hint in spec:
            first = len(uses)
            uses.extend(us)
            out.append(dep(id=id_, enum=enum, kind="FieldFrom", module=module, useFirst=first, useCount=len(us),
                           flags="0", hint=hint))
        return out

    def vtable(im, module, enum, id_, rva, rtti):
        name, col = im.col(rva)
        if name != rtti or col != 0:
            sys.exit("%s: vtable 0x%x is %s at COL offset %d" % (id_, rva, name, col))
        return dep(id=id_, enum=enum, kind="VtableByRtti", module=module, rtti=name, colOffset=col,
                   vtLen=im.vtable_len(rva), flags="0", hint=rva)

    def masks_of(us):
        return [(u["at"], u["width"], K_EXTRACT, 0) for u in us]

    # ---- NGModel StructBufferManager: allocate (its head detoured), scan (its page-size immediate patched by big
    # model pages), reset (vt[7], hooked). The Page record's fields the slabs read and write, the page vector and the
    # manager's mutex: learnt from the instructions of allocate and scan (every use agrees).
    d_vt = vtable(ng, NGM, "NG_sbmVtbl", "ng.structBufferManager", NG_SBM_VT, ".?AVStructBufferManager@model@@")
    reset = ng.ptr_rva(NG_SBM_VT + 8 * NG_SBM_RESET_SLOT)
    # reset is a leaf (no .pdata): the slot's target must be the one place in the module with its exact bytes.
    d_reset = dep(id="ng.structBufferManager.reset", enum="NG_sbmReset", kind="FunctionBySlot", module=NGM,
                  parent=d_vt, at=NG_SBM_RESET_SLOT, sig=None, flags="kWrite", hint=reset)
    lb = leaf_local(ng, reset)
    if ng.count(lb) != [reset]:
        sys.exit("StructBufferManager::reset: its bytes are not unique")
    d_rbody = dep(id="ng.structBufferManager.resetBody", enum="NG_sbmResetBody", kind="CallSiteIn", module=NGM,
                  parent=-1, pattern=pat_text(lb), patOffset=0, callee=-1, calleeAt=0, flags="0", minCount=1, hint=reset)
    A = len(deps_ref)
    a_mutex = [field_use(ng, A, NG_SBM_ALLOC, a, 0x20) for a in find_uses(ng, NG_SBM_ALLOC, 0x20, kinds=("lea",))]
    a_used = [field_use(ng, A, NG_SBM_ALLOC, a, 0x14) for a in find_uses(ng, NG_SBM_ALLOC, 0x14)]
    a_data = [field_use(ng, A, NG_SBM_ALLOC, a, 0x18) for a in find_uses(ng, NG_SBM_ALLOC, 0x18, kinds=("mov",))
              if ng.img[a] == 0x49]  # mov rbx, [r9 + 0x18]: the page's data (not a stack slot)
    if (len(a_mutex), len(a_used), len(a_data)) != (1, 2, 1):
        sys.exit("allocate: mutex / used / data uses %d / %d / %d" % (len(a_mutex), len(a_used), len(a_data)))
    calls = [i.address for i in insns(ng, NG_SBM_ALLOC) if i.bytes[0] == 0xE8 and ng.rel32(i.address) == NG_SBM_SCAN]
    if len(calls) != 1:
        sys.exit("allocate: calls to scan %s" % calls)
    al = sig_of(ng, "NG_sbmAllocate", NG_SBM_ALLOC,
                [(0, NG_ALLOC_PATCH, K_EXTRACT, 0)] + masks_of(a_mutex + a_used + a_data))
    d_alloc = dep(id="ng.structBufferManager.allocate", enum="NG_sbmAllocate", kind="FunctionByPattern", module=NGM,
                  pattern=pat_text(head_pattern(ng, sigs[al], 32)), patOffset=0, sig=al, flags="kWrite",
                  hint=NG_SBM_ALLOC)
    assert d_alloc == A
    S = len(deps_ref)

    X86 = capstone.x86
    mgr_regs = (X86.X86_REG_RCX, X86.X86_REG_R15)  # the manager (r15 = rcx, kept across the calls)

    def base_of(a):
        ins = next(ng.md.disasm(ng.img[a:a + 16], a))
        return next(op.mem.base for op in ins.operands if op.type == X86.X86_OP_MEM)

    def scan_uses(value, part="disp", kinds=None, bases=None):
        return [field_use(ng, S, NG_SBM_SCAN, a, value, part) for a in find_uses(ng, NG_SBM_SCAN, value, part, kinds)
                if bases is None or base_of(a) in bases]
    s_begin = scan_uses(0x8, kinds=("mov",), bases=mgr_regs)  # the page vector's begin
    s_end = scan_uses(0x10, kinds=("mov", "add"), bases=mgr_regs)  # its end (read, and bumped by a new page)
    s_elem = scan_uses(0x4, kinds=("cmp",))
    s_cap = scan_uses(0xC, kinds=("mov",), bases=(X86.X86_REG_RAX,))
    s_used = scan_uses(0x14, kinds=("sub",))
    s_stride = scan_uses(0x30, "imm", kinds=("add", "sub"))
    s_pbytes = scan_uses(0xFE00, "imm", kinds=("mov",))
    counts = [len(x) for x in (s_begin, s_end, s_elem, s_cap, s_used, s_stride, s_pbytes)]
    if counts != [1, 4, 1, 1, 1, 3, 1]:
        sys.exit("scan: field uses %s" % counts)
    if ng.img[NG_SBM_SCAN + s_pbytes[0]["at"] - 1] != 0xB8:
        sys.exit("scan: the page size is not `mov eax, imm32`")
    sc = sig_of(ng, "NG_sbmScan", NG_SBM_SCAN,
                masks_of(s_begin + s_end + s_elem + s_cap + s_used + s_stride + s_pbytes))
    d_scan = dep(id="ng.structBufferManager.scan", enum="NG_sbmScan", kind="FunctionByCall", module=NGM,
                 parent=d_alloc, at=calls[0] - NG_SBM_ALLOC, sig=sc, flags="kWrite", hint=NG_SBM_SCAN)
    assert d_scan == S
    imp = {}
    for e in ng.pe.DIRECTORY_ENTRY_IMPORT:
        for i in e.imports:
            for k, n in NG_EDMUTEX.items():
                if i.name and i.name.decode() == n:
                    imp[k] = i.address - ng.base
    iat = {}
    for k in ("lock", "unlock"):
        us = [dict(parent=d_alloc, at=a, width=4, tail=t, addend=0, modrmAt=0, mod=0)
              for a, t in rip_uses(ng, NG_SBM_ALLOC, imp[k])]
        if len(us) != 1:
            sys.exit("allocate: %d calls through ed::mutex::%s" % (len(us), k))
        first = len(uses)
        uses.extend(us)
        iat[k] = dep(id="ng.iat.edMutex." + k, enum="NG_iatMutex_" + k, kind="GlobalFrom", module=NGM, useFirst=first,
                     useCount=1, secNeed="IMAGE_SCN_MEM_READ", secNot="IMAGE_SCN_MEM_EXECUTE", size=8, flags="0",
                     hint=imp[k])
        iat[k + "Import"] = dep(id="ng.import.edMutex." + k, enum="NG_importMutex_" + k, kind="ImportOf", module=NGM,
                                dll="edCore.dll", name=NG_EDMUTEX[k], flags="0")
    f = fields(NGM, [
        ("ng.sbm.mutex", "NG_sbmMutex", a_mutex, 0x20),
        ("ng.sbm.pagesBegin", "NG_sbmPagesBegin", s_begin, 0x8),
        ("ng.sbm.pagesEnd", "NG_sbmPagesEnd", s_end, 0x10),
        ("ng.sbm.pageStride", "NG_sbmPageStride", s_stride, 0x30),
        ("ng.sbm.page.elemSize", "NG_pageElemSize", s_elem, 0x4),
        ("ng.sbm.page.capBytes", "NG_pageCapBytes", s_cap, 0xC),
        ("ng.sbm.page.used", "NG_pageUsed", a_used + s_used, 0x14),
        ("ng.sbm.page.data", "NG_pageData", a_data, 0x18),
        ("ng.sbm.pageBytes", "NG_sbmPageBytes", s_pbytes, 0xFE00),
    ])
    layout = f[:8]
    levers.append(("AllocSlabs", "model allocator slabs",
                   [d_vt, d_reset, d_rbody, d_alloc, d_scan] + layout +
                   [iat["lock"], iat["unlock"], iat["lockImport"], iat["unlockImport"]]))
    levers.append(("BigModelPages", "big model pages", [d_vt, d_reset, d_rbody, d_alloc, d_scan] + layout + [f[8]]))

    # ---- edCore: SyncTaskQueue::proceed's four ED_get_time calls (the budget it keeps in xmm7 and compares is in
    # its hashed bytes; the calls' rel32 are masked: an earlier payload's redirection stays verified).
    exp = {e.name.decode(): e.address for e in ed.pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name}
    gt, pr = exp[ED_GET_TIME_EXPORT], exp[ED_PROCEED_EXPORT]
    g = sig_of(ed, "ED_getTime", gt)
    d_gt = dep(id="edcore.ED_get_time", enum="ED_getTime", kind="FunctionByExport", module=EDM, name=ED_GET_TIME_EXPORT,
               sig=g, flags="0", hint=gt)
    p = sig_of(ed, "ED_proceed", pr)
    d_pr = dep(id="edcore.syncTaskQueue.proceed", enum="ED_proceed", kind="FunctionByExport", module=EDM,
               name=ED_PROCEED_EXPORT, sig=p, flags="kWrite", hint=pr)
    sites = [i.address - pr for i in insns(ed, pr) if i.bytes[0] == 0xE8 and ed.rel32(i.address) == gt]
    if len(sites) != 4:
        sys.exit("proceed: %d calls to ED_get_time (4 analysed)" % len(sites))
    W1B_FACTS.append("// SyncTaskQueue::proceed: its four `call ED_get_time` (offsets in the verified function).")
    W1B_FACTS.append("inline constexpr uint16_t kProceedGetTimeCalls[] = {%s};" % ", ".join("0x%x" % s for s in sites))
    levers.append(("TaskQueueClock", "task-queue clock", [d_gt, d_pr]))

    # ---- dx11backend: DX11Texture vt[23] (texture streaming requests); FX SConstantBuffer vt[31] (its flag and
    # override fields learnt) and the ReplaceCBReference it calls.
    d_tvt = vtable(dx, DXM, "DX_textureVtbl", "dx.dx11Texture", DX_TEX_VT, ".?AVDX11Texture@RenderAPI@@")
    rm = dx.ptr_rva(DX_TEX_VT + 8 * DX_TEX_SLOT)
    r = sig_of(dx, "DX_textureRequestMip", rm)
    d_rm = dep(id="dx.dx11Texture.requestMip", enum="DX_textureRequestMip", kind="FunctionBySlot", module=DXM,
               parent=d_tvt, at=DX_TEX_SLOT, sig=r, flags="kWrite", hint=rm)
    levers.append(("StreamDedupe", "texture streaming dedupe", [d_tvt, d_rm]))
    d_cvt = vtable(dx, DXM, "DX_fxCbVtbl", "dx.fx.sConstantBuffer", DX_FXCB_VT, ".?AUSConstantBuffer@D3DX11Effects@@")
    sc_fn = dx.ptr_rva(DX_FXCB_VT + 8 * DX_FXCB_SLOT)
    C = len(deps_ref)
    c_flags = [field_use(dx, C, sc_fn, a, 0x5C) for a in find_uses(dx, sc_fn, 0x5C)]
    c_over = [field_use(dx, C, sc_fn, a, 0x10) for a in find_uses(dx, sc_fn, 0x10) if dx.img[a] == 0x48]
    if (len(c_flags), len(c_over)) != (3, 3):
        sys.exit("SetConstantBuffer: flag / override uses %d / %d" % (len(c_flags), len(c_over)))
    cs = sig_of(dx, "DX_fxSetConstantBuffer", sc_fn, masks_of(c_flags + c_over))
    d_scb = dep(id="dx.fx.sConstantBuffer.setConstantBuffer", enum="DX_fxSetConstantBuffer", kind="FunctionBySlot",
                module=DXM, parent=d_cvt, at=DX_FXCB_SLOT, sig=cs, flags="kWrite", hint=sc_fn)
    assert d_scb == C
    rep = [i for i in insns(dx, sc_fn) if i.bytes[0] == 0xE8]
    if len(rep) != 1:
        sys.exit("SetConstantBuffer: %d direct calls (1 analysed: ReplaceCBReference)" % len(rep))
    rc = dx.rel32(rep[0].address)
    rr = sig_of(dx, "DX_fxReplaceCbReference", rc)
    d_rep = dep(id="dx.fx.cEffect.replaceCbReference", enum="DX_fxReplaceCbReference", kind="FunctionByCall",
                module=DXM, parent=d_scb, at=rep[0].address - sc_fn, sig=rr, flags="0", hint=rc)
    cf = fields(DXM, [("dx.fx.sConstantBuffer.flags", "DX_fxCbFlags", c_flags, 0x5C),
                      ("dx.fx.sConstantBuffer.override", "DX_fxCbOverride", c_over, 0x10)])
    levers.append(("SkipSameConstantBuffer", "FX constant buffer skip", [d_cvt, d_scb, d_rep] + cf))


# ---------------------------------------------------------------------------------------------------------------
# Update-robust wave 2: the shipped levers left on reloc.h (its analysed-stamp fast path) found by content.
#   CascadeShadowExec     GraphicsCore's cascade shadow pass vt[19] (hooked): the thunk to the pass body, the
#                         resources offset (thunk) and the caster vectors (body) learnt.
#   PlainTriangleCounter  NGModel SceneRenderable vt[1]'s counter add prefix (S1's NG_srRender + NG_srLock).
#   CostWeightsVis/Anim   Visualizer GraphSceneObject and animator CharacterInstanceGraphicsReflection vt[1] / vt[2]
#                         (hooked): the collect functions (an import thunk; a hashed function) and the weight getters.
#   ShadowBatchRenderer   dx11backend DX11Renderer's vtable (92 entries: the copy's length) and draw at vt[35].
#   ShadowTextureSkipTex  DX11Shader::setTexture's three callees (getDesc, compatible, getSRV), DX11Texture vt[18] /
#                         vt[11], the three inner texture classes and their vt[4] / vt[8], STechnique, SPassBlock.
#   ShadowInstDx          CEffect vt[4] GetDevice, SShaderGlobalVariable vt[32] GetVertexShader, DX11Shader's
#                         constructor (its field stores), the key and macro builders.
# The installed build's places (2.9.33 = 2.9.32's; the generator's starting points, checked by RTTI and shape):
# ---------------------------------------------------------------------------------------------------------------
GC_CSP_VT, GC_CSP_SLOT = 0xD9B68, 19
DX_RENDERER_VT, DX_DRAW_SLOT, DX_RENDERER_LEN = 0xB2A60, 35, 92
VIS_GSO_VT, AN_CIGR_VT = 0x23BF18, 0x93650
VIS_GSO_COLLECT_IMPORT = ("graphicsvista.dll",
                          "?collectRenderables@GraphSceneObject@Graphics@@UEAAXIPEAPEBUCollectionInfo@render@@QEB_NPEAPEAV"
                          "?$vector@PEAUISceneRenderable@render@@V?$allocator@PEAUISceneRenderable@render@@@ed@@@ed@@"
                          "AEAUILightProbeSampler@4@@Z")
DX_INNER_FILE_VT, DX_INNER_ARRAY_VT, DX_INNER_DUMMY_VT = 0xB5B28, 0xB5A60, 0xB6DB0
DX_TECH_VT, DX_PASS_VT, DX_CEFFECT_VT, DX_SGV_VT = 0xB9608, 0xB96B0, 0xBE700, 0xBD320
# hook_sigs.h's patterns of the three DX11Shader code ranges shadow instancing re-implements (their functions are
# the .pdata extents containing the match).
DX_SHADER_CODE = [("DX_shaderCtor", "dx.dx11Shader.ctor", "4C 89 6E 48 4C 89 6E 50 48 8D 4E 58 49 8B D4 E8"),
                  ("DX_shaderKeyBuilder", "dx.dx11Shader.keyBuilder",
                   "48 89 4C 24 08 56 57 41 56 48 83 EC 40 48 C7 44 24 28 FE FF FF FF"),
                  ("DX_shaderMacroBuilder", "dx.dx11Shader.macroBuilder",
                   "48 89 5C 24 08 48 89 74 24 18 57 48 83 EC 20 49 8B D8")]
W2_FACTS = []
W2_LEAVES = []  # the dependency enums with a kLeaf_<enum> fact (gen::kLeaves)


def parse_pat(text):
    return [None if t == "??" else int(t, 16) for t in text.split()]


def fn_containing(im, rva):
    hits = [fb for fb, fe in im.fns.items() if fb <= rva < fe]
    if len(hits) != 1:
        sys.exit("0x%x: %d .pdata functions contain it" % (rva, len(hits)))
    return hits[0]


def fact_bytes(name, data):
    if name.startswith("kLeaf_"):
        W2_LEAVES.append(name[len("kLeaf_"):])
    W2_FACTS.append("inline constexpr uint8_t %s[] = {%s};" % (name, ", ".join("0x%02x" % b for b in data)))


def build_w2(ims, deps_ref, dep, uses, levers, sigs, sig_of):
    gc, dx = ims["GraphicsCore.dll"], ims["dx11backend.dll"]
    vis, an = ims["Visualizer.dll"], ims["animator.dll"]
    GCM, DXM, VISM, ANM = (MODULES.index(m) for m in ("GraphicsCore.dll", "dx11backend.dll", "Visualizer.dll",
                                                        "animator.dll"))

    def by_enum(enum):
        hits = [i for i, d in enumerate(deps_ref) if d.get("enum") == enum]
        if len(hits) != 1:
            sys.exit("wave 2: %s is %d dependencies" % (enum, len(hits)))
        return hits[0]

    def vtable(im, module, enum, id_, rva, rtti=None, prefix=False, length=None):
        c = im.col(rva)
        if c is None:
            sys.exit("%s: no complete object locator before 0x%x" % (id_, rva))
        name, col = c
        if rtti and (not name.startswith(rtti) if prefix else name != rtti):
            sys.exit("%s: vtable 0x%x is %s" % (id_, rva, name))
        n = im.vtable_len(rva)
        if length is not None and n != length:
            sys.exit("%s: %d entries (%d analysed)" % (id_, n, length))
        return dep(id=id_, enum=enum, kind="VtableByRtti", module=module, rtti=name, colOffset=col,
                   vtLen=n, flags="0", hint=rva)

    def slot(im, module, enum, id_, d_vt, vt, k, flags="0"):
        """vt[k]: a hashed function when it has a .pdata extent; else sig-less, its exact bytes through its ret or
        indirect tail jump a fact the lever compares (kLeaf_<enum>)."""
        t = im.ptr_rva(vt + 8 * k)
        if t is None:
            sys.exit("%s: vt[%d] is not a pointer into the image" % (id_, k))
        if t in im.fns:
            s = sig_of(im, enum, t)
        else:
            s = None
            fact_bytes("kLeaf_" + enum, leaf_bytes(im, t))
        return dep(id=id_, enum=enum, kind="FunctionBySlot", module=module, parent=d_vt, at=k, sig=s, flags=flags,
                   hint=t), t

    def field(module, enum, id_, us, hint):
        first = len(uses)
        uses.extend(us)
        return dep(id=id_, enum=enum, kind="FieldFrom", module=module, useFirst=first, useCount=len(us), flags="0",
                   hint=hint)

    # ---- GraphicsCore: the cascade shadow pass. vt[19] is a thunk (no .pdata) `mov r8, rdx; lea rdx, [rcx+RES];
    # add rcx, DATA; jmp body`, found as the thunks reaching the body (verified by its hash); the hook reads
    # [pass+RES+0x10] -> node, word [node+0x38], [[ctx]+VECTORS] (RES and VECTORS learnt).
    d_cvt = vtable(gc, GCM, "GC_cspVtbl", "gc.cascadeShadowPass.vtable", GC_CSP_VT,
                   ".?AV?$TBaseRenderingPassWithData@UCascadeShadowPassData@", prefix=True)
    thunk = gc.ptr_rva(GC_CSP_VT + 8 * GC_CSP_SLOT)
    tp = [0x4C, 0x8B, 0xC2, 0x48, 0x8D, 0x51, None, 0x48, 0x83, 0xC1, None, 0xE9, None, None, None, None]
    if thunk is None or not all(b is None or gc.img[thunk + k] == b for k, b in enumerate(tp)):
        sys.exit("the cascade shadow pass vt[19] is not the analysed thunk shape")
    body = gc.rel32(thunk + 11)
    s = sig_of(gc, "GC_cspExec", body)
    if not unique_by_sig(gc, sigs[s]):
        sys.exit("cascade pass body: its signature is not unique")
    d_body = dep(id="gc.cascadeShadowPass.execute", enum="GC_cspExec", kind="FunctionByHash", module=GCM, sig=s,
                 flags="kWrite", hint=body)
    # The caster vectors are read in a callee of the body ([r8+0x438]): the one direct callee that uses +0x438, found
    # by its call from the body and verified by its own hash with that field extracted.
    readers = [ins.operands[0].imm for ins in insns(gc, body)
               if ins.mnemonic == "call" and ins.operands[0].type == capstone.x86.X86_OP_IMM and
               ins.operands[0].imm in gc.fns and find_uses(gc, ins.operands[0].imm, 0x438)]
    if len(set(readers)) != 1:
        sys.exit("cascade pass body: %d direct callees read +0x438" % len(set(readers)))
    rd = readers[0]
    E = len(deps_ref)
    vec = [field_use(gc, E, rd, a, 0x438) for a in find_uses(gc, rd, 0x438)]
    rs = sig_with_fields(gc, sigs, "GC_cspCasters", rd, [(u["at"], u["width"]) for u in vec])
    d_rd = dep(id="gc.cascadeShadowPass.casters", enum="GC_cspCasters", kind="FunctionByCall", module=GCM,
               parent=d_body, at=call_at(gc, body, rd), sig=rs, flags="0", hint=rd)
    assert d_rd == E
    hits = [h for h in gc.count(tp) if gc.rel32(h + 11) == body]
    if thunk not in hits:
        sys.exit("cascade pass thunk: not among the thunks reaching the body %s" % [hex(h) for h in hits])
    d_thunk = dep(id="gc.cascadeShadowPass.thunk", enum="GC_cspThunk", kind="CallSiteIn", module=GCM, parent=-1,
                  pattern=pat_text(tp), patOffset=0, callee=d_body, calleeAt=11, flags="kMulti", minCount=1,
                  hint=thunk)
    res = field_use(gc, d_thunk, thunk, thunk + 3, 0x48)
    d_res = field(GCM, "GC_cspResources", "gc.cascadeShadowPass.resources", [res], 0x48)
    d_vec = field(GCM, "GC_cspVectors", "gc.cascadeShadowPass.vectors", vec, 0x438)
    levers.append(("CascadeShadowExec", "shadow cascade execute", [d_cvt, d_body, d_thunk, d_rd, d_res, d_vec]))

    # ---- NGModel: the triangle counter add (S1's SceneRenderable vt[1] with its LOCK prefix extracted).
    levers.append(("PlainTriangleCounter", "plain triangle counter",
                   [by_enum("NG_srVtbl"), by_enum("NG_srRender"), by_enum("NG_srLock")]))

    # ---- Partition weights' targets: vt[1] collectRenderables and vt[2] the weight getter of two classes.
    d_gvt = vtable(vis, VISM, "VIS_gsoVtbl", "vis.graphSceneObject.vtable", VIS_GSO_VT,
                   ".?AVGraphSceneObject@Graphics@@")
    gcol = vis.ptr_rva(VIS_GSO_VT + 8)
    imp = None
    for e in vis.pe.DIRECTORY_ENTRY_IMPORT:
        if e.dll.decode().lower() != VIS_GSO_COLLECT_IMPORT[0]:
            continue
        for i in e.imports:
            if i.name and i.name.decode() == VIS_GSO_COLLECT_IMPORT[1]:
                imp = i.address - vis.base
    if imp is None or gcol is None or vis.img[gcol:gcol + 2] != b"\xFF\x25" or vis.rip(gcol + 2, 0) != imp:
        sys.exit("GraphSceneObject vt[1] is not the import thunk to graphicsvista's collectRenderables")
    d_gcol = dep(id="vis.graphSceneObject.collect", enum="VIS_gsoCollect", kind="FunctionBySlot", module=VISM,
                 parent=d_gvt, at=1, sig=None, flags="kWrite", hint=gcol)
    d_gimp = dep(id="vis.import.collectRenderables", enum="VIS_gsoCollectImport", kind="ImportOf", module=VISM,
                 dll=VIS_GSO_COLLECT_IMPORT[0], name=VIS_GSO_COLLECT_IMPORT[1], flags="0")
    d_gw, _ = slot(vis, VISM, "VIS_gsoWeight", "vis.graphSceneObject.weight", d_gvt, VIS_GSO_VT, 2, "kWrite")
    d_avt = vtable(an, ANM, "AN_cigrVtbl", "anim.characterInstanceGraphicsReflection.vtable", AN_CIGR_VT,
                   ".?AVCharacterInstanceGraphicsReflection@Animator@@")
    d_acol, _ = slot(an, ANM, "AN_cigrCollect", "anim.characterInstanceGraphicsReflection.collect", d_avt,
                     AN_CIGR_VT, 1, "kWrite")
    aw = an.ptr_rva(AN_CIGR_VT + 16)
    # The animator getter `movss xmm0, [rip+k]; ret` reads a constant (a RIP operand: not a leaf fact): its shape.
    if aw is None or an.img[aw:aw + 4] != b"\xF3\x0F\x10\x05" or an.img[aw + 8] != 0xC3:
        sys.exit("CharacterInstanceGraphicsReflection vt[2] is not `movss xmm0, [rip+k]; ret`")
    d_aw = dep(id="anim.characterInstanceGraphicsReflection.weight", enum="AN_cigrWeight", kind="FunctionBySlot",
               module=ANM, parent=d_avt, at=2, sig=None, flags="kWrite", hint=aw)
    levers.append(("CostWeightsVis", "partition weights (GraphSceneObject)", [d_gvt, d_gcol, d_gimp, d_gw]))
    levers.append(("CostWeightsAnim", "partition weights (CharacterInstanceGraphicsReflection)",
                   [d_avt, d_acol, d_aw]))

    # ---- dx11backend: the renderer vtable shadow batching copies (exactly 92 entries) and draw at vt[35].
    d_rvt = vtable(dx, DXM, "DX_rendererVtbl", "dx.dx11Renderer.vtable", DX_RENDERER_VT,
                   ".?AVDX11Renderer@RenderAPI@@", length=DX_RENDERER_LEN)
    d_draw = by_enum("DX_draw")
    if dx.ptr_rva(DX_RENDERER_VT + 8 * DX_DRAW_SLOT) != deps_ref[d_draw]["hint"]:
        sys.exit("DX11Renderer vt[35] is not draw")
    levers.append(("ShadowBatchRenderer", "shadow batching (DX11Renderer)", [d_rvt, d_draw]))

    # ---- dx11backend: what the shadow texture skip's copy calls and compares.
    d_st = by_enum("DX_shaderSetTexture")
    st = deps_ref[d_st]["hint"]
    calls = [m for m in sigs[deps_ref[d_st]["sig"]]["masks"] if m[2] == K_CALL]
    if len(calls) != 3:
        sys.exit("setTexture: %d calls (3 analysed: getDesc, compatible, getSRV)" % len(calls))
    callees = []
    for (at, _, _, _), (enum, id_) in zip(calls, (("DX_texGetDesc", "dx.dx11Texture.getDesc"),
                                                  ("DX_texCompatible", "dx.dx11Texture.compatible"),
                                                  ("DX_texGetSrv", "dx.dx11Texture.getSRV"))):
        t = dx.rel32(st + at - 1)
        if t in dx.fns:
            cs = sig_of(dx, enum, t)
        else:  # a leaf without .pdata (compatible: a switch with its jump tables after it): every byte up to the
            cs = None  # next function, exact (its image-relative table offsets tie it to this place: moved = refused)
            nxt = min(f for f in dx.fns if f > t)
            if nxt - t > 255:
                sys.exit("leaf 0x%x: %d bytes to the next function" % (t, nxt - t))
            fact_bytes("kLeaf_" + enum, list(dx.img[t:nxt]))
        callees.append(dep(id=id_, enum=enum, kind="FunctionByCall", module=DXM, parent=d_st, at=at - 1,
                           sig=cs, flags="0", hint=t))
    d_tvt = by_enum("DX_textureVtbl")
    tvt = deps_ref[d_tvt]["hint"]
    d_t18, _ = slot(dx, DXM, "DX_texSlot18", "dx.dx11Texture.slot18", d_tvt, tvt, 18)
    d_t11, _ = slot(dx, DXM, "DX_texSlot11", "dx.dx11Texture.slot11", d_tvt, tvt, 11)
    d_if = vtable(dx, DXM, "DX_innerFileVtbl", "dx.textureFromFileInternalImpl", DX_INNER_FILE_VT,
                  ".?AVDX11TextureFromFileInternalImpl@RenderAPI@@")
    d_ia = vtable(dx, DXM, "DX_innerArrayVtbl", "dx.textureArrayFromFileInternalImpl", DX_INNER_ARRAY_VT,
                  ".?AVDX11TextureArrayFromFileInternalImpl@RenderAPI@@")
    d_id = vtable(dx, DXM, "DX_innerDummyVtbl", "dx.textureInternalDummy", DX_INNER_DUMMY_VT,
                  ".?AVDX11TextureInternalDummy@RenderAPI@@")
    d_is4, is4 = slot(dx, DXM, "DX_innerSlot4", "dx.textureFromFileInternalImpl.slot4", d_if, DX_INNER_FILE_VT, 4)
    d_ds4, _ = slot(dx, DXM, "DX_dummySlot4", "dx.textureInternalDummy.slot4", d_id, DX_INNER_DUMMY_VT, 4)
    if dx.ptr_rva(DX_INNER_ARRAY_VT + 32) != is4:
        sys.exit("the array texture class's vt[4] is not the file class's")
    r0 = dx.ptr_rva(DX_INNER_FILE_VT + 64)
    if r0 is None or dx.img[r0:r0 + 3] != b"\xC2\x00\x00" or \
            any(dx.ptr_rva(v + 64) != r0 for v in (DX_INNER_ARRAY_VT, DX_INNER_DUMMY_VT)):
        sys.exit("the inner texture classes' vt[8] is not one `ret 0`")
    d_r0 = dep(id="dx.ret0Stub", enum="DX_ret0", kind="FunctionBySlot", module=DXM, parent=d_if, at=8, sig=None,
               flags="0", hint=r0)
    d_tech = vtable(dx, DXM, "DX_techVtbl", "dx.fx.sTechnique", DX_TECH_VT, ".?AUSTechnique@D3DX11Effects@@")
    d_pass = vtable(dx, DXM, "DX_passVtbl", "dx.fx.sPassBlock", DX_PASS_VT, ".?AUSPassBlock@D3DX11Effects@@")
    levers.append(("ShadowTextureSkipTex", "shadow texture skip (DX11Texture)",
                   [d_st] + callees + [d_tvt, d_t18, d_t11, d_if, d_ia, d_id, d_is4, d_ds4, d_r0, d_tech, d_pass]))

    # ---- dx11backend: what shadow instancing calls and re-implements.
    d_shvt = by_enum("DX_shaderVtbl")
    d_evt = vtable(dx, DXM, "DX_effectVtbl", "dx.fx.cEffect", DX_CEFFECT_VT, ".?AVCEffect@D3DX11Effects@@")
    d_gd, _ = slot(dx, DXM, "DX_effectGetDevice", "dx.fx.cEffect.getDevice", d_evt, DX_CEFFECT_VT, 4)
    d_svt = vtable(dx, DXM, "DX_shaderVarVtbl", "dx.fx.sShaderGlobalVariable", DX_SGV_VT,
                   ".?AUSShaderGlobalVariable@D3DX11Effects@@")
    d_gvs, _ = slot(dx, DXM, "DX_getVertexShader", "dx.fx.sShaderGlobalVariable.getVertexShader", d_svt, DX_SGV_VT,
                    32)
    code = []
    for enum, id_, text in DX_SHADER_CODE:
        m = dx.count(parse_pat(text))
        if len(m) != 1:
            sys.exit("%s: its hook_sigs.h pattern matches %d times" % (id_, len(m)))
        f = fn_containing(dx, m[0])
        s = sig_of(dx, enum, f)
        code.append(dep(id=id_, enum=enum, kind="FunctionByPattern", module=DXM,
                        pattern=pat_text(head_pattern(dx, sigs[s])), patOffset=0, sig=s, flags="0", hint=f))
    W2_FACTS.append("// DX11Shader's code shadow instancing re-implements: each range's offset in its function.")
    W2_FACTS.append("inline constexpr uint32_t kShaderCtorFieldStores = 0x%x;  // in DX_shaderCtor" %
                    (dx.count(parse_pat(DX_SHADER_CODE[0][2]))[0] - deps_ref[code[0]]["hint"]))
    levers.append(("ShadowInstDx", "shadow instancing (dx11backend)",
                   [d_shvt, d_evt, d_gd, d_svt, d_gvs, d_tech, d_pass] + code))


# ---------------------------------------------------------------------------------------------------------------
# F9 water sample merge and DCS's logic-wait read (robust/water-merge, 2026-12-10): water_merge.h's two levers, found by
# content (until now locked to Visualizer 2.9.32.30490's PE stamp and FNV byte ranges).
#   WaterMerge  TerrainParser's add (its switch table checked relative: kImageRelHash_VIS_wmParser), the sample add it
#               calls exactly twice (detoured: its 21-byte prologue masked so an earlier payload's detour stays verified,
#               the stock bytes a fact; the rest of its body exact, so DCS's merge rule the hook replicates and the sample /
#               parameter / collection layout it compares are the analysed ones), both calls (callee checked; each passes
#               the CollectionInfo in rsi as the 6th argument), and the terrain camera layout the hook reads (three plane
#               blocks, kind, position, world matrix, plane count) learnt from the camera's builder (called by the parser)
#               and its setup (called by the builder), the analysed value the only one allowed.
#   LogicWait   the render-thread barrier and its sync static (ViewProfilePacer's dependencies, read only); the counters the
#               read takes (+0x46c calls, +0x474 waits, +0x47c last, +0x488 mean) are hashed bytes of the barrier.
# Every dependency is Visualizer's: nothing in edterrainGraphics41 (the zone check), and the generator refuses a dependency
# overlapping a function of Visualizer's protection-decoder copies (VIS_PROTECT: read, never touched).
# The installed build's places (2.9.33 = 2.9.32's; the generator's starting points, checked by shape):
# ---------------------------------------------------------------------------------------------------------------
VIS_WM_PARSER, VIS_WM_ADD, VIS_WM_PROLOGUE = 0x12CD80, 0xCB6E0, 21
VIS_WM_CALLS = [0x12CFDA, 0x12D0E3]
VIS_WM_CAM_BUILD, VIS_WM_CAM_BUILD_CALL = 0x1315A0, 0x12CE0B
VIS_WM_CAM_SETUP, VIS_WM_CAM_SETUP_CALL = 0xCA640, 0x131626
VIS_PROTECT = [0x973F0, 0x199EF0, 0x1A3740, 0x1A3F50, 0x1A4920, 0x1A77C0]
VIS_PROTECT_RANGES = [(0x199EF0, 0x19ABD1)]
# The layout the hook reads (water_merge.h kCamBlocks / kCamKind / kCamPos / kCamWorld, scene_layout.h kPlaneCount):
# (id, enum, value, [(function, base registers (None: any but the stack), expected uses)]).
X86R = capstone.x86
VIS_WM_LAYOUT = [
    ("vis.terrainCamera.block0", "VIS_wmCamBlock0", 0x1C8, [("setup", (X86R.X86_REG_R14,), 2), ("build", (X86R.X86_REG_RSI,), 1)]),
    ("vis.terrainCamera.block1", "VIS_wmCamBlock1", 0x378, [("setup", (X86R.X86_REG_R14,), 1), ("build", (X86R.X86_REG_RSI,), 2)]),
    ("vis.terrainCamera.block2", "VIS_wmCamBlock2", 0x528, [("setup", (X86R.X86_REG_R14,), 2), ("build", (X86R.X86_REG_RSI,), 1)]),
    ("vis.terrainCamera.kind", "VIS_wmCamKind", 0x6D8, [("setup", (X86R.X86_REG_R14,), 2)]),
    ("vis.terrainCamera.position", "VIS_wmCamPos", 0x1B8, [("setup", (X86R.X86_REG_R14,), 3), ("build", (X86R.X86_REG_RSI,), 1)]),
    ("vis.terrainCamera.world", "VIS_wmCamWorld", 0x38, [("setup", (X86R.X86_REG_R14,), 3)]),
    ("vis.clippingVolume.planeCount", "VIS_wmPlaneCount", 0x1A8, [("setup", None, 14), ("build", None, 2)]),
]
VIS_WM_COUNTERS = {0x46C: 2, 0x474: 2, 0x47C: 2, 0x488: 2}  # in the barrier (VIS_pacerWait): offset -> uses
WM_FACTS = []


def build_wm(ims, deps_ref, dep, uses, levers, sigs, sig_of):
    vis = ims["Visualizer.dll"]
    VISM = MODULES.index("Visualizer.dll")

    def by_enum(enum):
        hits = [i for i, d in enumerate(deps_ref) if d.get("enum") == enum]
        if len(hits) != 1:
            sys.exit("water merge: %s is %d dependencies" % (enum, len(hits)))
        return hits[0]

    def base_reg(a):
        ins = next(vis.md.disasm(vis.img[a:a + 16], a))
        return next(op.mem.base for op in ins.operands if op.type == X86R.X86_OP_MEM)

    def layout_uses(fn, value, bases):
        stack = (X86R.X86_REG_RSP, X86R.X86_REG_RBP)
        return [a for a in find_uses(vis, fn, value)
                if (base_reg(a) in bases if bases else base_reg(a) not in stack)]

    # ---- TerrainParser's add: its .pdata extent ends in its switch's jump table (sig_switch); unique by its signature.
    ps, prel = sig_switch(vis, VIS_WM_PARSER)
    if not unique_by_sig(vis, ps):
        sys.exit("TerrainParser add: its signature is not unique")
    sigs["VIS_wmParser"] = ps
    d_parser = dep(id="vis.terrainParser.add", enum="VIS_wmParser", kind="FunctionByHash", module=VISM, sig="VIS_wmParser",
                   flags="0", hint=VIS_WM_PARSER)
    WM_FACTS.append("// F9 water merge: TerrainParser add's switch table, relative to the function (ImageRelIs).")
    WM_FACTS.append("inline constexpr uint64_t kImageRelHash_VIS_wmParser = 0x%016xull;" % prel)

    # ---- the sample add: called exactly twice, from the parser, each passing the CollectionInfo (rsi) as the 6th argument.
    pend = vis.fns[VIS_WM_PARSER]
    callp = parse_pat("49 8B D4 E8 ?? ?? ?? ??")
    hits = [h + 3 for h in vis.count(callp, VIS_WM_PARSER, pend) if vis.rel32(h + 3) == VIS_WM_ADD]
    if hits != VIS_WM_CALLS:
        sys.exit("TerrainParser add: calls of the sample add %s (analysed %s)" % ([hex(h) for h in hits],
                                                                                 [hex(h) for h in VIS_WM_CALLS]))
    everywhere = [a for cb, ce in vis.code for a in range(cb, ce - 4) if vis.img[a] in (0xE8, 0xE9) and vis.rel32(a) == VIS_WM_ADD]
    if everywhere != VIS_WM_CALLS:
        sys.exit("the sample add has other direct callers: %s" % [hex(a) for a in everywhere])
    for c in VIS_WM_CALLS:
        if vis.img.find(bytes.fromhex("4889742428"), c - 0x20, c) < 0:
            sys.exit("TerrainParser add: the call at 0x%x does not store rsi as the 6th argument" % c)
    if vis.fns.get(VIS_WM_ADD) is None:
        sys.exit("the sample add has no .pdata root")
    a = sig_of(vis, "VIS_wmAdd", VIS_WM_ADD, [(0, VIS_WM_PROLOGUE, K_EXTRACT, 0)])
    if [m for m in vis.sig(VIS_WM_ADD)["masks"] if m[0] < VIS_WM_PROLOGUE]:
        sys.exit("the sample add's prologue holds a relocation (not relocatable by the detour)")
    d_add = dep(id="vis.terrainParser.sampleAdd", enum="VIS_wmAdd", kind="FunctionByCall", module=VISM, parent=d_parser,
                at=VIS_WM_CALLS[0] - VIS_WM_PARSER, sig=a, flags="kWrite", hint=VIS_WM_ADD)
    WM_FACTS.append("// F9 water merge: the sample add's stock prologue (the bytes its detour relocates; masked in its hash).")
    WM_FACTS.append("inline constexpr uint8_t kWmAddPrologue[] = {%s};" %
                    ", ".join("0x%02x" % b for b in vis.img[VIS_WM_ADD:VIS_WM_ADD + VIS_WM_PROLOGUE]))
    d_calls = dep(id="vis.terrainParser.sampleAddCalls", enum="VIS_wmAddCalls", kind="CallSiteIn", module=VISM,
                  parent=d_parser, pattern=pat_text(callp), patOffset=3, callee=d_add, calleeAt=3, flags="kMulti",
                  minCount=len(VIS_WM_CALLS), hint=VIS_WM_CALLS[0])

    # ---- the terrain camera's layout: its builder (the parser's call at +0x8b) and the setup the builder calls.
    if vis.rel32(VIS_WM_CAM_BUILD_CALL) != VIS_WM_CAM_BUILD or vis.rel32(VIS_WM_CAM_SETUP_CALL) != VIS_WM_CAM_SETUP:
        sys.exit("terrain camera: the parser -> builder -> setup calls moved")
    fns = {"build": VIS_WM_CAM_BUILD, "setup": VIS_WM_CAM_SETUP}
    found = {}
    for id_, enum, value, spec in VIS_WM_LAYOUT:
        for which, bases, want in spec:
            at = layout_uses(fns[which], value, bases)
            if len(at) != want:
                sys.exit("%s: %d uses of +0x%x in the camera %s (analysed %d)" % (id_, len(at), value, which, want))
            found[(enum, which)] = at
    B = len(deps_ref)
    b_uses = {e: [field_use(vis, B, VIS_WM_CAM_BUILD, x, v) for x in found.get((e, "build"), [])]
              for _, e, v, _ in VIS_WM_LAYOUT}
    bs = sig_with_fields(vis, sigs, "VIS_wmCamBuild", VIS_WM_CAM_BUILD,
                         [(u["at"], u["width"]) for us in b_uses.values() for u in us])
    d_build = dep(id="vis.terrainCamera.build", enum="VIS_wmCamBuild", kind="FunctionByCall", module=VISM, parent=d_parser,
                  at=VIS_WM_CAM_BUILD_CALL - VIS_WM_PARSER, sig=bs, flags="0", hint=VIS_WM_CAM_BUILD)
    assert d_build == B
    S = len(deps_ref)
    s_uses = {e: [field_use(vis, S, VIS_WM_CAM_SETUP, x, v) for x in found.get((e, "setup"), [])]
              for _, e, v, _ in VIS_WM_LAYOUT}
    ss = sig_with_fields(vis, sigs, "VIS_wmCamSetup", VIS_WM_CAM_SETUP,
                         [(u["at"], u["width"]) for us in s_uses.values() for u in us])
    d_setup = dep(id="vis.terrainCamera.setup", enum="VIS_wmCamSetup", kind="FunctionByCall", module=VISM, parent=d_build,
                  at=VIS_WM_CAM_SETUP_CALL - VIS_WM_CAM_BUILD, sig=ss, flags="0", hint=VIS_WM_CAM_SETUP)
    assert d_setup == S
    layout = []
    for id_, enum, value, _ in VIS_WM_LAYOUT:
        us = s_uses[enum] + b_uses[enum]
        first = len(uses)
        uses.extend(us)
        layout.append(dep(id=id_, enum=enum, kind="FieldFrom", module=VISM, useFirst=first, useCount=len(us), flags="0",
                          hint=value, allowed=[value]))
    wm = [d_parser, d_add, d_calls, d_build, d_setup] + layout
    levers.append(("WaterMerge", "water merge", wm))

    # ---- the logic wait: the barrier's counters are hashed bytes of it (not masked), the static is the pacer's.
    lw = [by_enum("VIS_pacerWait"), by_enum("VIS_pacerWaitCaller"), by_enum("VIS_pacerWaitCall"), by_enum("VIS_pacerStatic")]
    wait = deps_ref[lw[0]]["hint"]
    wmasks = sigs[deps_ref[lw[0]]["sig"]]["masks"]
    for off, want in VIS_WM_COUNTERS.items():
        at = find_uses(vis, wait, off)
        if len(at) != want:
            sys.exit("logic wait: %d uses of +0x%x in the barrier (analysed %d)" % (len(at), off, want))
        for x in at:
            o = next(vis.md.disasm(vis.img[x:x + 16], x))
            d = x + o.disp_offset - wait
            if any(m[0] < d + 4 and d < m[0] + m[1] for m in wmasks):
                sys.exit("logic wait: the barrier's +0x%x at 0x%x is masked (not pinned by its hash)" % (off, x))
    levers.append(("LogicWait", "logic wait", lw))

    # ---- nothing of either lever in (or overlapping) a function of Visualizer's protection-decoder copies.
    zones = list(VIS_PROTECT_RANGES)
    for p in VIS_PROTECT:
        f = [(b, e) for b, e in vis.fns.items() if b <= p < e]
        zones.extend(f or [(p, p + 1)])
    for i in wm + lw:
        d = deps_ref[i]
        if d["kind"] in ("FieldFrom", "GlobalFrom"):
            continue
        b = d["hint"]
        e = b + (sigs[d["sig"]]["len"] if d.get("sig") else 8)
        if any(b < ze and zb < e for zb, ze in zones):
            sys.exit("%s [0x%x, 0x%x) overlaps Visualizer's protection-decoder range" % (d["id"], b, e))


# ---------------------------------------------------------------------------------------------------------------
# Update-robust S6: the structure layouts and fixed addresses the census found unchecked.
#   SceneLayout  Scene.dll's render::CollectionInfo (stride, shading model, clip volume, viewport tag, aux callback,
#                the context block), render::ClippingVolume (plane set, plane masks, distance max, exclusion
#                small_vector) and the per-collection output vector stride (scene_layout.h), each learnt from the DCS
#                functions that read or write it: exported SceneBase members, their callees by call, the volume
#                constructor by its signature. The collect hook classifies views only when every value is the one
#                scene_layout.h is compiled for.
#   OverlayCpu   ovl_cpu.h's per-build tables: CockpitBase's record replay (ccMTHandlerImpl vt[3]), the composite
#                filter lambda (vt[2]), the range and record loop the replay calls, the recorder; Visualizer's overlay
#                filter lambda (a leaf: exact bytes); GraphicsCore's current context (its getter's RIP target, the
#                export); GraphicsVista's MVP builders (the getter they call, ctx + 0x1b4). The render point's import
#                slot is the record loop's `call [rip]` target, its return address the end of that call.
# The installed build's places (2.9.33 = 2.9.32's code for these modules): starting points and test oracles only.
# ---------------------------------------------------------------------------------------------------------------

SC_GROUP_EXPORT = ("?groupCollectionsByUniqueFrustum@?$SceneBase@UObjectCollections@DCSSceneCollections@@ULightCollecti"
                   "ons@2@@Graphics@@IEBAXIQEBUCollectionInfo@render@@W4ObjectCollectionType@DCSSceneCollections@@AEAU"
                   "?$array@UUniqueClippingVolumeMapAligned@?$SceneBase@UObjectCollections@DCSSceneCollections@@ULight"
                   "Collections@2@@Graphics@@$06@ed@@@Z")
SC_CALC_EXPORT = ("?calcClippingVolumeDistanceMax@?$SceneBase@UObjectCollections@DCSSceneCollections@@ULightCollection"
                  "s@2@@Graphics@@IEBANAEBUCollectionInfo@render@@W4ObjectCollectionType@DCSSceneCollections@@@Z")
SC_MODIFY_EXPORT = ("?modifyClippingVolumeDistanceMax@?$SceneBase@UObjectCollections@DCSSceneCollections@@ULightCollect"
                    "ions@2@@Graphics@@IEBAPEAUClippingVolume@render@@AEAU34@AEBUCollectionInfo@4@W4ObjectCollectionTy"
                    "pe@DCSSceneCollections@@@Z")
SC_COLLECT_EXPORT = ("?collectSceneObjectsRenderables@?$SceneBase@UObjectCollections@DCSSceneCollections@@ULightCollec"
                     "tions@2@@Graphics@@MEBAXIQEBUCollectionInfo@render@@QEAV?$vector@PEAUISceneRenderable@render@@V?"
                     "$allocator@PEAUISceneRenderable@render@@@ed@@@ed@@PEAVTaskQueue@6@I@Z")
SC_GROUP, SC_CALC, SC_MODIFY, SC_COLLECT_FN = 0x229A0, 0x1D9A0, 0x23910, 0x1FE40
SC_VOL_ASSIGN, SC_SV_ASSIGN, SC_BLOCK_COPY = 0x16FD0, 0x117D0, 0xDB60  # modify -> volume = ; small_vector = ; blocks
SC_BUILDER_WRAP, SC_PLANE_BUILDER = 0x9850, 0x8BC0                    # modify -> volume from planes -> plane builder
SC_VOL_CTOR, SC_CI_COPY = 0x138D0, 0x13F60                            # ClippingVolume(); CollectionInfo copy
CB_HANDLER_VT, CB_COMP_VT, VIS_OVL_VT = 0x55EAD0, 0x55EB58, 0x243EE8
CB_REPLAY, CB_COMP, CB_RANGE, CB_LOOP, CB_RECORDER = 0x4B5890, 0x4B3100, 0x4B5960, 0x4B4EF0, 0x4B5EE0
CB_RENDER_IMPORT = "?render@RenderObject@Graphics@@UEAAXW4Pass@2@@Z"
GC_CTX_EXPORT, GC_CTX_GETTER_EXPORT = ("?currentContext@ContextBase@GraphicsCore@@1PEAV12@EA",
                                       "?getCurrentContext@ContextBase@GraphicsCore@@SAPEAV12@XZ")
GC_UPDATE_BUFFERS = 0x18BD0
GV_BUILDERS = [0x188D0, 0x138D0, 0x18C90, 0x1A5D0]  # the indicator material first
S6_LEAVES = []


def export_rva(im, name):
    hits = [e.address for e in im.pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name and e.name.decode() == name]
    if len(hits) != 1:
        sys.exit("export %s: %d entries" % (name, len(hits)))
    return hits[0]


def rip_use(im, parent, base, insn, target):
    """A Use taking the RIP target of the instruction at insn (relative to base) as a Global; checked to be target."""
    ins = insn_at(im, insn)
    rip = rip_disp(ins)
    if not rip or rip[2] != target:
        sys.exit("0x%x: no RIP operand reaching 0x%x" % (insn, target))
    return dict(parent=parent, at=insn + ins.disp_offset - base, width=4, tail=ins.size - ins.disp_offset - 4,
                addend=0, modrmAt=ins.modrm_offset - ins.disp_offset, mod=ins.modrm >> 6)


def build_s6(ims, deps_ref, dep, uses, levers, sigs, sig_of):
    sc, cb, vis = ims["Scene.dll"], ims["CockpitBase.dll"], ims["Visualizer.dll"]
    gc, gv = ims["GraphicsCore.dll"], ims["GraphicsVista.dll"]
    SCM, CBM, VISM, GCM, GVM = (MODULES.index(m) for m in ("Scene.dll", "CockpitBase.dll", "Visualizer.dll",
                                                          "GraphicsCore.dll", "GraphicsVista.dll"))
    fields = {}  # enum -> (module, id, [uses], hint): one Field dependency each, its uses from every function below

    def learn(module, enum, id_, hint, us):
        if enum in fields:
            fields[enum][2].extend(us)
        else:
            fields[enum] = (module, id_, list(us), hint)

    def uses_of(im, parent, fn, value, part="disp", only=None):
        """The uses of value in fn (only: the instruction addresses to take, else every one found)."""
        at = only if only is not None else find_uses(im, fn, value, part)
        if not at:
            sys.exit("0x%x: no use of 0x%x" % (fn, value))
        return [field_use(im, parent, fn, a, value, part) for a in at]

    def hashed(im, module, enum, id_, kind, rva, spec, flags="0", **kw):
        """A function dependency with the fields spec lends: [(field enum, field id, value, part, only)]."""
        D = len(deps_ref)
        lent = []
        for fenum, fid, value, part, only in spec:
            us = uses_of(im, D, rva, value, part, only)
            learn(module, fenum, fid, value, us)
            lent.extend(us)
        s = sig_with_fields(im, sigs, enum, rva, [(u["at"], u["width"]) for u in lent])
        if kind == "FunctionByHash" and not unique_by_sig(im, sigs[s]):
            sys.exit("%s: its signature is not unique" % id_)
        d = dep(id=id_, enum=enum, kind=kind, module=module, sig=s, flags=flags, hint=rva, **kw)
        assert d == D
        return d

    def by_call(im, module, enum, id_, parent, parent_rva, rva, spec, flags="0", at=None):
        if at is None:
            at = call_at(im, parent_rva, rva)
        elif im.img[parent_rva + at] != 0xE8 or im.rel32(parent_rva + at) != rva:
            sys.exit("0x%x+0x%x: no call to 0x%x" % (parent_rva, at, rva))
        return hashed(im, module, enum, id_, "FunctionByCall", rva, spec, flags, parent=parent, at=at)

    def by_export(im, module, enum, id_, name, rva, spec, flags="0"):
        if export_rva(im, name) != rva:
            sys.exit("%s: the export is not at 0x%x" % (id_, rva))
        return hashed(im, module, enum, id_, "FunctionByExport", rva, spec, flags, name=name)

    def vtable(im, module, enum, id_, rva):
        name, col = im.col(rva)
        return dep(id=id_, enum=enum, kind="VtableByRtti", module=module, rtti=name, colOffset=col,
                   vtLen=im.vtable_len(rva), flags="0", hint=rva)

    def glob(module, enum, id_, us, need, deny, hint):
        first = len(uses)
        uses.extend(us)
        return dep(id=id_, enum=enum, kind="GlobalFrom", module=module, useFirst=first, useCount=len(us),
                   secNeed=need, secNot=deny, size=8, flags="0", hint=hint)

    # ---- Scene: render::CollectionInfo -----------------------------------------------------------------------
    CI_STRIDE = ("SC_ciStride", "scene.collectionInfo.stride")
    CI_SHADING = ("SC_ciShadingModel", "scene.collectionInfo.shadingModel")
    CI_VOL = ("SC_ciClipVolume", "scene.collectionInfo.clipVolume")
    CI_TAG = ("SC_ciViewportTag", "scene.collectionInfo.viewportTag")
    CI_AUX = ("SC_ciAuxCallback", "scene.collectionInfo.auxCallback")
    VOL_DMAX = ("SC_volDistanceMax", "scene.clippingVolume.distanceMax")
    sc_deps = []
    # groupCollectionsByUniqueFrustum walks the infos: imul by the stride, the shading model (word [ci+0], a disp8
    # of 0 on rbp), the tag's address, the aux callback, the clip volume.
    sc_deps.append(by_export(sc, SCM, "SC_groupFrustum", "scene.groupCollectionsByUniqueFrustum", SC_GROUP_EXPORT,
                             SC_GROUP, [CI_STRIDE + (0x6D8, "imm", None), CI_SHADING + (0, "disp", [0x22A18]),
                                        CI_TAG + (0x690, "disp", None), CI_AUX + (0x6D0, "disp", None),
                                        CI_VOL + (8, "disp", [0x22ABA])]))
    # calcClippingVolumeDistanceMax: the clip volume, the volume's distance max, the tag (>= 0 test).
    sc_deps.append(by_export(sc, SCM, "SC_calcDistMax", "scene.calcClippingVolumeDistanceMax", SC_CALC_EXPORT,
                             SC_CALC, [CI_VOL + (8, "disp", None), VOL_DMAX + (0x1F0, "disp", None),
                                       CI_TAG + (0x690, "disp", None)]))
    # collectSceneObjectsRenderables: the info walk (stride, tag) next to the output vectors' walk (+0x18 each).
    sc_deps.append(by_export(sc, SCM, "SC_collectLayout", "scene.collectSceneObjectsRenderables.layout",
                             SC_COLLECT_EXPORT, SC_COLLECT_FN,
                             [CI_STRIDE + (0x6D8, "imm", None), CI_TAG + (0x690, "disp", None),
                              CI_VOL + (8, "disp", [0x20B73]),
                              ("SC_outVectorStride", "scene.collect.outVectorStride", 0x18, "imm", [0x20BFF])]))
    d_collect = sc_deps[-1]
    # The CollectionInfo copy the collect makes of each info (its callee): shading / clip volume / the context block
    # (+0x10, 0x588 bytes: the view-projection at +0x198 lies inside it), the tag, the aux std::function (+0x698, its
    # _Impl pointer at +0x38: +0x6d0).
    sc_deps.append(by_call(sc, SCM, "SC_ciCopy", "scene.collectionInfo.copy", d_collect, SC_COLLECT_FN, SC_CI_COPY,
                           [("SC_ciContextAt", "scene.collectionInfo.contextAt", 0x10, "imm", [0x13F88]),
                            ("SC_ciContextBytes", "scene.collectionInfo.contextBytes", 0x588, "imm", None),
                            CI_TAG + (0x690, "disp", None), CI_AUX + (0x6D0, "disp", None),
                            ("SC_ciAuxFunction", "scene.collectionInfo.auxFunction", 0x698, "disp", None),
                            ("SC_fnImpl", "scene.stdFunction.impl", 0x38, "disp", [0x1405A])]))
    # ---- Scene: render::ClippingVolume ---------------------------------------------------------------------------
    PL_STRIDE = ("SC_planeStride", "scene.planes.stride")
    PL_EXTRA = ("SC_planeExtraAt", "scene.planes.extraArray")
    PL_COUNT = ("SC_planeCount", "scene.planes.count")
    PL_XCOUNT = ("SC_planeExtraCount", "scene.planes.extraCount")
    PL_BLOCK = ("SC_planeBlockSize", "scene.planes.blockSize")
    PL_MAX = ("SC_planeMax", "scene.planes.max")
    EX_PTR = ("SC_exclPtr", "scene.clippingVolume.exclusion.data")
    d_modify = by_export(sc, SCM, "SC_modifyDistMax", "scene.modifyClippingVolumeDistanceMax", SC_MODIFY_EXPORT,
                         SC_MODIFY, [CI_VOL + (8, "disp", None), VOL_DMAX + (0x1F0, "disp", [0x2395F, 0x239E9]),
                                     CI_TAG + (0x690, "disp", None), PL_BLOCK + (0x1B0, "disp", None)])
    sc_deps.append(d_modify)
    # ClippingVolume::operator= (modify's callee): the plane block (0x1b0 bytes) copied, then the exclusion vector.
    d_assign = by_call(sc, SCM, "SC_volAssign", "scene.clippingVolume.assign", d_modify, SC_MODIFY, SC_VOL_ASSIGN,
                       [PL_BLOCK + (0x1B0, "disp", None), EX_PTR + (0x2C0, "disp", None)])
    # small_vector<PlaneBlock>::assign (its callee): element size; then the element range copy (its callee): each
    # block's counts, plane stride, extra array, block size.
    d_sva = by_call(sc, SCM, "SC_exclAssign", "scene.clippingVolume.exclusion.assign", d_assign, SC_VOL_ASSIGN,
                    SC_SV_ASSIGN, [PL_BLOCK + (0x1B0, "imm", None)])
    d_copy = by_call(sc, SCM, "SC_blockCopy", "scene.planes.blockCopy", d_sva, SC_SV_ASSIGN, SC_BLOCK_COPY,
                     [PL_COUNT + (0x1A8, "disp", [0xDB9C, 0xDBA9, 0xDBF3]),
                      PL_XCOUNT + (0x1AC, "disp", None), PL_STRIDE + (0x28, "disp", None),
                      PL_EXTRA + (0x190, "disp", None), PL_BLOCK + (0x1B0, "imm", None)])
    # The volume from planes (modify's other callee): ten planes zeroed, the extra array, the counts; and the plane
    # builder it calls: each plane's n.x (bias -8 from the pointer), d, the sign masks, the next plane.
    d_wrap = by_call(sc, SCM, "SC_volFromPlanes", "scene.clippingVolume.fromPlanes", d_modify, SC_MODIFY,
                     SC_BUILDER_WRAP, [PL_MAX + (10, "imm", None), PL_STRIDE + (0x28, "disp", [0x98A3, 0x98F3]),
                                       PL_EXTRA + (0x190, "disp", None), PL_COUNT + (0x1A8, "disp", None),
                                       PL_XCOUNT + (0x1AC, "disp", None)])
    d_build = by_call(sc, SCM, "SC_planeBuilder", "scene.planes.builder", d_wrap, SC_BUILDER_WRAP, SC_PLANE_BUILDER,
                      [("SC_builderBase", "scene.planeBuilder.nx", -8, "disp", [0x8E4D, 0x9017]),
                       ("SC_builderD", "scene.planeBuilder.d", 0x10, "disp", [0x8E7F, 0x9025]),
                       ("SC_builderMaskP", "scene.planeBuilder.maskP", 0x18, "disp", [0x8E6D, 0x9059]),
                       ("SC_builderMaskN", "scene.planeBuilder.maskN", 0x1C, "disp", [0x8E7C, 0x9061]),
                       PL_STRIDE + (0x28, "imm", [0x8E84, 0x9064])])
    # ClippingVolume's constructor: ten planes of 0x28 zeroed, the extra array and counts, the frustum part after the
    # block, then the exclusion small_vector: data -> inline storage, size 0, capacity 2.
    d_ctor = hashed(sc, SCM, "SC_volCtor", "scene.clippingVolume.ctor", "FunctionByHash", SC_VOL_CTOR,
                    [PL_MAX + (10, "imm", None), PL_STRIDE + (0x28, "disp", None), PL_EXTRA + (0x190, "disp", None),
                     PL_COUNT + (0x1A8, "disp", None), PL_BLOCK + (0x1B0, "imm", None), EX_PTR + (0x2C0, "disp", None),
                     ("SC_exclSize", "scene.clippingVolume.exclusion.size", 0x2C8, "disp", None),
                     ("SC_exclCap", "scene.clippingVolume.exclusion.capacity", 0x2D0, "disp", None),
                     ("SC_exclInline", "scene.clippingVolume.exclusion.inline", 0x2D8, "disp", None),
                     ("SC_exclInlineCap", "scene.clippingVolume.exclusion.inlineCapacity", 2, "imm", None)])
    sc_deps += [d_assign, d_sva, d_copy, d_wrap, d_build, d_ctor]
    sc_fields = []
    for enum, (module, id_, us, hint) in list(fields.items()):
        first = len(uses)
        uses.extend(us)
        sc_fields.append(dep(id=id_, enum=enum, kind="FieldFrom", module=module, useFirst=first, useCount=len(us),
                             flags="0", hint=hint & 0xFFFFFFFF))
    fields.clear()
    levers.append(("SceneLayout", "scene layout (CollectionInfo, ClippingVolume)", sc_deps + sc_fields))

    # ---- CockpitBase: the record replay and what it calls ----------------------------------------------------
    d_hvt = vtable(cb, CBM, "CB_handlerVtbl", "cockpit.ccMTHandlerImpl.vtable", CB_HANDLER_VT)
    if cb.ptr_rva(CB_HANDLER_VT + 8 * 3) != CB_REPLAY:
        sys.exit("ccMTHandlerImpl vt[3] is not the replay")
    FN_IMPL = ("CB_fnImpl", "cockpit.stdFunction.impl")
    H_COMP = ("CB_hComposite", "cockpit.handler.extraFilter")
    REC_SIZE = ("CB_recSize", "cockpit.record.size")
    REC_C8, REC_C9 = ("CB_recC8", "cockpit.record.c8"), ("CB_recC9", "cockpit.record.c9")
    D = len(deps_ref)
    comp_ref = rip_use(cb, D, CB_REPLAY, 0x4B58D8, CB_COMP_VT)
    d_replay = hashed(cb, CBM, "CB_replay", "cockpit.handler.replay", "FunctionBySlot", CB_REPLAY,
                      [("CB_hViews", "cockpit.handler.views", 0x98, "disp", None),
                       ("CB_hViewsEnd", "cockpit.handler.viewsEnd", 0xA0, "disp", None),
                       H_COMP + (0x4B0, "disp", None), FN_IMPL + (0x38, "disp", None)], "kWrite",
                      parent=d_hvt, at=3)
    assert d_replay == D
    d_cvt = vtable(cb, CBM, "CB_compVtbl", "cockpit.compositeFilter.vtable", CB_COMP_VT)
    d_cref = glob(CBM, "CB_compVtblRef", "cockpit.handler.replay.compositeVtable", [comp_ref], "IMAGE_SCN_MEM_READ",
                  "IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE", CB_COMP_VT)
    if cb.ptr_rva(CB_COMP_VT + 8 * 2) != CB_COMP:
        sys.exit("the composite filter lambda's vt[2] is not its _Do_call")
    d_comp = hashed(cb, CBM, "CB_compFilter", "cockpit.compositeFilter.call", "FunctionBySlot", CB_COMP,
                    [H_COMP + (0x4B0, "disp", None), FN_IMPL + (0x38, "disp", [0x4B311D])], "kWrite",
                    parent=d_cvt, at=2)
    d_range = by_call(cb, CBM, "CB_range", "cockpit.handler.replayRange", d_replay, CB_REPLAY, CB_RANGE,
                      [REC_SIZE + (0xD0, "imm", None),
                       ("CB_hRecs", "cockpit.handler.records", 0x20, "disp", [0x4B5999, 0x4B59B8])],
                      at=0x6B)  # (the replay calls it twice: its two halves; the first is pinned)
    # The record loop: every record 0xd0 apart, the filter's _Impl, the bytes it passes (+0xc9, +0xc8), the
    # RenderObject on its frame (rbp = rsp + 0x100 by its prologue, pinned in the hash) that it hands to render
    # (+0x78 = record + 0x40, +0x60 / +0x68 = the record's +8 / +0), the render import call.
    L = len(deps_ref)
    loop_calls = [(0x4B5385, CB_RENDER_IMPORT, "render", "renderCall"),
                  (0x4B5019, "??0RenderObject@Graphics@@QEAA@W4AllocType@@@Z", "roCtor", "roCtorCall"),
                  (0x4B5374, "?getCurrentContext@Context@Graphics@@SAPEAV12@XZ", "getCtx", "getCtxCall"),
                  (0x4B5391, "??1RenderObject@Graphics@@UEAA@XZ", "roDtor", "roDtorCall")]
    loop_uses = [rip_use(cb, L, CB_LOOP, insn, export_iat(cb, "GraphicsVista.dll", name))
                 for insn, name, _, _ in loop_calls]
    d_loop = by_call(cb, CBM, "CB_recordLoop", "cockpit.handler.recordLoop", d_range, CB_RANGE, CB_LOOP,
                     [REC_SIZE + (0xD0, "imm", None), FN_IMPL + (0x38, "disp", None), REC_C8 + (0xC8, "disp", None),
                      REC_C9 + (0xC9, "disp", None),
                      ("CB_recFromRo", "cockpit.renderObject.recordOffset", 0x40, "disp", [0x4B5336]),
                      ("CB_frameLea", "cockpit.recordLoop.frameBase", -0x128, "disp", None),
                      ("CB_frameSize", "cockpit.recordLoop.frameSize", 0x200, "imm", None),
                      ("CB_roAt", "cockpit.recordLoop.renderObject", 0x70, "disp", [0x4B5014, 0x4B5380, 0x4B538C]),
                      ("CB_roRec", "cockpit.renderObject.record", -0x18, "disp", [0x4B533A]),
                      ("CB_roObj8", "cockpit.renderObject.obj8", -0x30, "disp", [0x4B535F]),
                      ("CB_roObj0", "cockpit.renderObject.obj0", -0x28, "disp", [0x4B5366])])
    assert d_loop == L
    # The loop's four GraphicsVista calls through the IAT (RenderObject constructed, the context, render, destroyed):
    # each call's slot (a Global from the masked displacement) must be the import of that name (compared in
    # ovl_cpu.h). The render slot is written (the per-record point): kWrite.
    loop_deps = []
    for (insn, name, short, call), u in zip(loop_calls, loop_uses):
        imp = dep(id="cockpit.import." + short, enum="CB_imp_" + short, kind="ImportOf", module=CBM,
                  dll="GraphicsVista.dll", name=name, flags="kWrite" if short == "render" else "0")
        ref = glob(CBM, "CB_" + call, "cockpit.recordLoop." + call, [u], "IMAGE_SCN_MEM_READ",
                   "IMAGE_SCN_MEM_EXECUTE", export_iat(cb, "GraphicsVista.dll", name))
        loop_deps += [imp, ref]
    d_rec = hashed(cb, CBM, "CB_recorder", "cockpit.recorder", "FunctionByHash", CB_RECORDER,
                   [("CB_elemObj0", "cockpit.element.obj0", 0x68, "disp", [0x4B6090]),
                    ("CB_elemObj8", "cockpit.element.obj8", 0x60, "disp", None),
                    REC_C8 + (0xC8, "disp", None), REC_C9 + (0xC9, "disp", None)])
    # ---- Visualizer: the overlay filter lambda (vt[2], a leaf: its exact bytes) ------------------------------
    d_vvt = vtable(vis, VISM, "VIS_ovlFilterVtbl", "vis.overlayFilter.vtable", VIS_OVL_VT)
    t = vis.ptr_rva(VIS_OVL_VT + 8 * 2)
    if t in vis.fns:
        sys.exit("the overlay filter lambda's vt[2] has a .pdata extent now: hash it")
    fact_bytes("kLeaf_VIS_ovlFilter", leaf_bytes(vis, t))
    d_vf = dep(id="vis.overlayFilter.call", enum="VIS_ovlFilter", kind="FunctionBySlot", module=VISM, parent=d_vvt,
               at=2, sig=None, flags="kWrite", hint=t)
    # ---- GraphicsCore: the current context (the getter's RIP target is the export) and updateBuffers' +0x1b4 ---
    ctx = export_rva(gc, GC_CTX_EXPORT)
    getter = export_rva(gc, GC_CTX_GETTER_EXPORT)
    if getter in gc.fns or list(gc.img[getter:getter + 3]) != [0x48, 0x8B, 0x05] or gc.img[getter + 7] != 0xC3:
        sys.exit("GraphicsCore's getCurrentContext is not `mov rax, [rip + static]; ret`")
    G = len(deps_ref)
    d_gget = dep(id="gc.getCurrentContext", enum="GC_getCurrentContext", kind="FunctionByExport", module=GCM,
                 name=GC_CTX_GETTER_EXPORT, sig=None, flags="0", hint=getter)
    assert d_gget == G
    d_gctx = glob(GCM, "GC_currentContext", "gc.currentContext", [rip_use(gc, G, getter, getter, ctx)],
                  "IMAGE_SCN_MEM_WRITE", "IMAGE_SCN_MEM_EXECUTE", ctx)
    d_gexp = dep(id="gc.export.currentContext", enum="GC_currentContextExport", kind="ExportOf", module=GCM,
                 name=GC_CTX_EXPORT, flags="0")
    CTX_VP = ("GC_ctxViewProj", "graphics.context.viewProj")
    d_gupd = hashed(gc, GCM, "GC_updateBuffers", "gc.context.updateBuffers", "FunctionByHash", GC_UPDATE_BUFFERS,
                    [CTX_VP + (0x1B4, "disp", None)])
    # ---- GraphicsVista: the MVP builders, each through its getCurrentContext (the import of GraphicsCore's static)
    gv_deps = []
    gv_getter = None
    for k, fn in enumerate(GV_BUILDERS):
        gv_deps.append(hashed(gv, GVM, "GV_mvpBuilder%d" % k, "gv.mvpBuilder%d" % k, "FunctionByHash", fn,
                              [("GV_ctxViewProj", "gv.context.viewProj", 0x1B4, "disp", None)]))
        at = call_at(gv, fn, export_rva(gv, "?getCurrentContext@Context@Graphics@@SAPEAV12@XZ"))
        tgt = gv.rel32(fn + at)
        if gv_getter not in (None, tgt):
            sys.exit("GraphicsVista's MVP builders call different getters")
        gv_getter = tgt
        P = len(deps_ref)
        gv_deps.append(dep(id="gv.mvpBuilder%d.getCurrentContext" % k, enum="GV_getCtx%d" % k, kind="FunctionByCall",
                           module=GVM, parent=gv_deps[-1], at=at, sig=None, flags="0", hint=tgt))
        assert gv_deps[-1] == P
        if k == 0:
            if list(gv.img[tgt:tgt + 3]) != [0x48, 0x8B, 0x05] or list(gv.img[tgt + 7:tgt + 11]) != [0x48, 0x8B, 0x00,
                                                                                                    0xC3]:
                sys.exit("GraphicsVista's getCurrentContext is not `mov rax, [rip + import]; mov rax, [rax]; ret`")
            gv_iat = export_iat(gv, "GraphicsCore.dll", GC_CTX_EXPORT)
            gv_deps.append(glob(GVM, "GV_ctxImportRef", "gv.getCurrentContext.import", [rip_use(gv, P, tgt, tgt, gv_iat)],
                                "IMAGE_SCN_MEM_READ", "IMAGE_SCN_MEM_EXECUTE", gv_iat))
    d_gvimp = dep(id="gv.import.currentContext", enum="GV_ctxImport", kind="ImportOf", module=GVM,
                  dll="GraphicsCore.dll", name=GC_CTX_EXPORT, flags="0")
    ov_fields = []
    for enum, (module, id_, us, hint) in list(fields.items()):
        first = len(uses)
        uses.extend(us)
        ov_fields.append(dep(id=id_, enum=enum, kind="FieldFrom", module=module, useFirst=first, useCount=len(us),
                             flags="0", hint=hint & 0xFFFFFFFF))
    fields.clear()
    levers.append(("OverlayCpu", "cockpit overlay camera (record replay)",
                   [d_hvt, d_replay, d_cvt, d_cref, d_comp, d_range, d_loop] + loop_deps + [d_rec, d_vvt, d_vf,
                    d_gget, d_gctx, d_gexp, d_gupd] + gv_deps + [d_gvimp] + ov_fields))


# ---------------------------------------------------------------------------------------------------------------
# Update-robust S7a: the developer counters and the direct-upload lever that still used fixed RVAs.
#   TaskTiming       Scene.dll's culling task lambdas (_Func_impl_no_alloc<lambda_1 of collectSceneObjectsInFrustum2<N>>,
#                    N = 0..6): each vtable by its RTTI name, its _Do_call (slot 2, timed: kWrite) by its masked hash;
#                    the task's group pointer (self + 0x10) learnt from every _Do_call's [rbx + 0x10] loads.
#   JoinTailCount    Scene.dll's culling chunk tasks (both _Func_impl vtables by RTTI, slot 2 = the `add rcx, 8; jmp`
#                    thunk: exact first 5 bytes, its jmp reaches the chunk body, hashed), the launcher (the collect
#                    export's call) and its inline chunk call (patched: kWrite); edCore's ed::ThreadPool (RTTI) and its
#                    try-run-one (slot 8, hashed, timed); GraphicsCore's collectRenderablesAggregated (export, hashed)
#                    and its wait loop's `call [rax + 8 * 8]; pause; pause` (its return address: the site + 3).
#   DirectUploadCount / DirectUpload  NGModel's StructBufferManager slot 8 (the per-frame upload, hashed, hooked) with
#                    the Page fields it reads (used, data, gpu buffer, stride) and the update slot it calls; dx11backend's
#                    DX11StructuredBuffer Map (slot 3, hashed; usage, renderer, D3D buffer and the renderer's context
#                    learnt), Unmap (slot 4, a leaf: exact bytes), update (slot 2, parallel upload's dependency); the
#                    counters wrap DX11Renderer's draw entries through the renderer vtable (RTTI).
# The installed build's places (2.9.33; Scene's are 2.9.30's too): starting points and test oracles only.
# ---------------------------------------------------------------------------------------------------------------

S7A_FACTS = []
SC_TASK_VTS = [0x2AF68, 0x2B050, 0x2B118, 0x2B198, 0x2B2E8, 0x2B418, 0x2B488]  # collectSceneObjectsInFrustum2<0..6>
SC_CHUNK_VTS, SC_CHUNK_THUNK, SC_CHUNK, SC_LAUNCHER, SC_INLINE = [0x2ACC0, 0x2B1D0], 0x1A4C0, 0x17400, 0x102E0, 0x10547
ED_POOL_VT, ED_TRY_SLOT, ED_TRY = 0x19F3E8, 8, 0x4C190
GC_AGG_EXPORT = ("?collectRenderablesAggregated@SceneAggregator@Graphics@@YAXIQEAUCollectionRequest@12@PEAVTaskQueue@ed@@_N"
                 "PEAUCollectRenderablesResult@SceneStatistics@@@Z")
GC_SPIN_SITE = 0xBDA38
NG_SBM_VT, NG_UPLOAD_SLOT, NG_UPLOAD = 0x58650, 8, 0xBDB0
DX_SB_MAP, DX_SB_UNMAP, DX_REND_VT = 0x321E0, 0x5270, 0xB2A60


def build_s7a(ims, deps_ref, dep, uses, levers, sigs, sig_of):
    sc, ed, gc, ng, dx = (ims[m] for m in ("Scene.dll", "edCore.dll", "GraphicsCore.dll", "NGModel.dll",
                                            "dx11backend.dll"))
    SCM, EDM, GCM, NGM, DXM = (MODULES.index(m) for m in ("Scene.dll", "edCore.dll", "GraphicsCore.dll", "NGModel.dll",
                                                          "dx11backend.dll"))
    by_enum = {d["enum"]: i for i, d in enumerate(deps_ref)}

    def vtable(im, module, enum, id_, rva):
        name, col = im.col(rva)
        return dep(id=id_, enum=enum, kind="VtableByRtti", module=module, rtti=name, colOffset=col,
                   vtLen=im.vtable_len(rva), flags="0", hint=rva)

    def fields_of(module, spec):
        """spec: [(enum, id, value, [Use])]: one FieldFrom each."""
        out = []
        for enum, id_, value, us in spec:
            first = len(uses)
            uses.extend(us)
            out.append(dep(id=id_, enum=enum, kind="FieldFrom", module=module, useFirst=first, useCount=len(us),
                           flags="0", hint=value & 0xFFFFFFFF))
        return out

    def hashed(im, module, enum, id_, kind, rva, lend, flags="0", **kw):
        """A function dependency lending fields: lend = [(insn, value, part)] -> its Uses (the bytes masked)."""
        D = len(deps_ref)
        us = [field_use(im, D, rva, a, v, part) for a, v, part in lend]
        sig_with_fields(im, sigs, enum, rva, [(u["at"], u["width"]) for u in us])
        if kind == "FunctionByHash" and not unique_by_sig(im, sigs[enum]):
            sys.exit("%s: its signature is not unique" % id_)
        d = dep(id=id_, enum=enum, kind=kind, module=module, sig=enum, flags=flags, hint=rva, **kw)
        assert d == D
        return d, us

    def rbx_uses(im, fn, value):
        out = []
        for a in find_uses(im, fn, value):
            i = insn_at(im, a)
            m = [op for op in i.operands if op.type == capstone.x86.X86_OP_MEM][0]
            if m.mem.base == capstone.x86.X86_REG_RBX:
                out.append(a)
        if not out:
            sys.exit("0x%x: no [rbx + 0x%x]" % (fn, value))
        return out

    # ---- TaskTiming --------------------------------------------------------------------------------------------
    tt, group_uses = [], []
    for n, vt in enumerate(SC_TASK_VTS):
        name, _ = sc.col(vt)
        if "collectSceneObjectsInFrustum2@$%s@" % ("0A" if n == 0 else "0%d" % (n - 1)) not in name:
            sys.exit("task timing: vtable 0x%x is not collectSceneObjectsInFrustum2<%d>" % (vt, n))
        d_vt = vtable(sc, SCM, "SC_cullTaskVtbl%d" % n, "scene.cullTask%d.vtable" % n, vt)
        fn = sc.ptr_rva(vt + 16)
        d_fn, us = hashed(sc, SCM, "SC_cullTaskCall%d" % n, "scene.cullTask%d.doCall" % n, "FunctionBySlot", fn,
                          [(a, 0x10, "disp") for a in rbx_uses(sc, fn, 0x10)], "kWrite", parent=d_vt, at=2)
        group_uses += us
        tt += [d_vt, d_fn]
    tt += fields_of(SCM, [("SC_cullTaskGroup", "scene.cullTask.group", 0x10, group_uses)])
    levers.append(("TaskTiming", "task timing (culling tasks)", tt))

    # ---- JoinTailCount -----------------------------------------------------------------------------------------
    jt = []
    for k, vt in enumerate(SC_CHUNK_VTS):
        name, _ = sc.col(vt)
        if "collectSceneObjectsRenderables" not in name or sc.ptr_rva(vt + 16) != SC_CHUNK_THUNK:
            sys.exit("join tail: chunk task vtable 0x%x changed" % vt)
        jt.append(vtable(sc, SCM, "SC_chunkTaskVtbl%d" % k, "scene.chunkTask%d.vtable" % k, vt))
    if SC_CHUNK_THUNK in sc.fns or list(sc.img[SC_CHUNK_THUNK:SC_CHUNK_THUNK + 5]) != [0x48, 0x83, 0xC1, 0x08, 0xE9] \
            or sc.rel32(SC_CHUNK_THUNK + 4) != SC_CHUNK:
        sys.exit("join tail: the chunk thunk is not `add rcx, 8; jmp chunk`")
    thunks = []
    for k in range(2):
        thunks.append(dep(id="scene.chunkTask%d.doCall" % k, enum="SC_chunkThunk%d" % k, kind="FunctionBySlot",
                          module=SCM, parent=jt[k], at=2, sig=None, flags="0", hint=SC_CHUNK_THUNK))
        fact_bytes("kLeaf_SC_chunkThunk%d" % k, [0x48, 0x83, 0xC1, 0x08, 0xE9])
    jt += thunks
    sig_of(sc, "SC_chunk", SC_CHUNK)
    d_chunk = dep(id="scene.chunk", enum="SC_chunk", kind="FunctionByCall", module=SCM, parent=thunks[0], at=4,
                  sig="SC_chunk", flags="kWrite", hint=SC_CHUNK)
    collect = by_enum["SC_collectLayout"]
    sig_of(sc, "SC_chunkLauncher", SC_LAUNCHER)
    d_launch = dep(id="scene.chunkLauncher", enum="SC_chunkLauncher", kind="FunctionByCall", module=SCM,
                   parent=collect, at=call_at(sc, deps_ref[collect]["hint"], SC_LAUNCHER), sig="SC_chunkLauncher",
                   flags="0", hint=SC_LAUNCHER)
    sitep = [0x48, 0x8D, 0x4D, None, 0xE8, None, None, None, None, 0x4C, 0x8D, 0x15]
    if sc.count(sitep, SC_LAUNCHER, sc.fns[SC_LAUNCHER]) != [SC_INLINE - 4]:
        sys.exit("join tail: the launcher's inline chunk call is not unique")
    d_site = dep(id="scene.chunkLauncher.inlineCall", enum="SC_chunkInlineCall", kind="CallSiteIn", module=SCM,
                 parent=d_launch, pattern=pat_text(sitep), patOffset=4, callee=d_chunk, calleeAt=4, flags="kWrite",
                 minCount=1, hint=SC_INLINE)
    jt += [d_chunk, d_launch, d_site]
    d_pool = vtable(ed, EDM, "ED_threadPoolVtbl", "ed.threadPool.vtable", ED_POOL_VT)
    if ed.ptr_rva(ED_POOL_VT + 8 * ED_TRY_SLOT) != ED_TRY:
        sys.exit("join tail: ThreadPool slot 8 moved")
    sig_of(ed, "ED_poolTryRun", ED_TRY)
    d_try = dep(id="ed.threadPool.tryRunOne", enum="ED_poolTryRun", kind="FunctionBySlot", module=EDM, parent=d_pool,
                at=ED_TRY_SLOT, sig="ED_poolTryRun", flags="kWrite", hint=ED_TRY)
    agg = export_rva(gc, GC_AGG_EXPORT)
    # the wait loop's slot displacement is learnt (masked from the hash, a Field of the call site)
    sig_with_fields(gc, sigs, "GC_collectAggregated", agg, [(GC_SPIN_SITE + 16 - agg, 1)])
    d_agg = dep(id="gc.collectRenderablesAggregated", enum="GC_collectAggregated", kind="FunctionByExport", module=GCM,
                name=GC_AGG_EXPORT, sig="GC_collectAggregated", flags="0", hint=agg)
    spinp = [0x49, 0x8B, 0x04, 0x24, 0x48, 0x8D, 0x15, None, None, None, None, 0x49, 0x8B, 0xCC, 0xFF, 0x50, None,
             0xF3, 0x90, 0xF3, 0x90]
    if gc.count(spinp, agg, gc.fns[agg]) != [GC_SPIN_SITE] or gc.img[GC_SPIN_SITE + 16] != 8 * ED_TRY_SLOT:
        sys.exit("join tail: the collect wait loop's try-run call is not unique / not slot 8")
    d_spin = dep(id="gc.collectRenderablesAggregated.tryRunCall", enum="GC_aggTryRunCall", kind="CallSiteIn",
                 module=GCM, parent=d_agg, pattern=pat_text(spinp), patOffset=14, callee=-1, calleeAt=0, flags="0",
                 minCount=1, hint=GC_SPIN_SITE + 14)  # the `call [rax + disp8]`: its return address is +3
    spin_f = fields_of(GCM, [("GC_aggTryRunSlot", "gc.collectRenderablesAggregated.tryRunSlot", 8 * ED_TRY_SLOT,
                              [dict(parent=d_spin, at=2, width=1, tail=0, addend=0, modrmAt=-1, mod=1)])])
    jt += [d_pool, d_try, d_agg, d_spin] + spin_f
    levers.append(("JoinTailCount", "join tail counter", jt))

    # ---- DirectUploadCount / DirectUpload ----------------------------------------------------------------------
    d_sbm = by_enum["NG_sbmVtbl"]
    if ng.ptr_rva(NG_SBM_VT + 8 * NG_UPLOAD_SLOT) != NG_UPLOAD:
        sys.exit("direct upload: StructBufferManager slot 8 moved")
    d_up, up_uses = hashed(ng, NGM, "NG_sbmUpload", "ng.structBufferManager.upload", "FunctionBySlot", NG_UPLOAD,
                           [(0xBEB5, 0x14, "disp"), (0xBDE0, 0x14, "disp"), (0xBEB9, 0x18, "disp"),
                            (0xBDEA, 0x20, "disp"), (0xBEA9, 0x20, "disp"), (0xBEC2, 0x30, "imm"),
                            (0xBEBF, 0x10, "disp")], "kWrite", parent=d_sbm, at=NG_UPLOAD_SLOT)
    u = {k: [x for x, (a, v, p) in zip(up_uses, [(0xBEB5, 0x14, 0), (0xBDE0, 0x14, 0), (0xBEB9, 0x18, 0),
                                                 (0xBDEA, 0x20, 0), (0xBEA9, 0x20, 0), (0xBEC2, 0x30, 0),
                                                 (0xBEBF, 0x10, 0)]) if a in k]
         for k in [(0xBEB5, 0xBDE0), (0xBEB9,), (0xBDEA, 0xBEA9), (0xBEC2,), (0xBEBF,)]}
    up_f = fields_of(NGM, [("NG_uploadPageUsed", "ng.upload.page.used", 0x14, u[(0xBEB5, 0xBDE0)]),
                           ("NG_uploadPageData", "ng.upload.page.data", 0x18, u[(0xBEB9,)]),
                           ("NG_uploadPageGpuBuf", "ng.upload.page.gpuBuffer", 0x20, u[(0xBDEA, 0xBEA9)]),
                           ("NG_uploadPageStride", "ng.upload.page.stride", 0x30, u[(0xBEC2,)]),
                           ("NG_uploadUpdateSlot", "ng.upload.updateSlot", 0x10, u[(0xBEBF,)])])
    d_sbvt = by_enum["DX_structuredBufferVtbl"]
    if dx.ptr_rva(DX_SB_VT + 24) != DX_SB_MAP or dx.ptr_rva(DX_SB_VT + 32) != DX_SB_UNMAP:
        sys.exit("direct upload: DX11StructuredBuffer Map / Unmap moved")
    d_map, map_uses = hashed(dx, DXM, "DX_sbMap", "dx.structuredBuffer.map", "FunctionBySlot", DX_SB_MAP,
                             [(0x321E4, 0x44, "disp"), (0x32226, 0x10, "disp"), (0x3222D, 0x20, "disp"),
                              (0x32239, 0x30, "disp")], "0", parent=d_sbvt, at=3)
    map_f = fields_of(DXM, [("DX_sbUsage", "dx.structuredBuffer.usage", 0x44, [map_uses[0]]),
                            ("DX_sbRenderer", "dx.structuredBuffer.renderer", 0x10, [map_uses[1]]),
                            ("DX_sbD3dBuffer", "dx.structuredBuffer.d3dBuffer", 0x20, [map_uses[2]]),
                            ("DX_rendererContext", "dx.renderer.immediateContext", 0x30, [map_uses[3]])])
    if DX_SB_UNMAP in dx.fns:
        sys.exit("direct upload: Unmap has a .pdata extent now: hash it")
    fact_bytes("kLeaf_DX_sbUnmap", leaf_bytes(dx, DX_SB_UNMAP))
    d_unmap = dep(id="dx.structuredBuffer.unmap", enum="DX_sbUnmap", kind="FunctionBySlot", module=DXM, parent=d_sbvt,
                  at=4, sig=None, flags="0", hint=DX_SB_UNMAP)
    count = [d_sbm, d_up] + up_f + [d_sbvt, d_map] + map_f + [by_enum["DX_rendererVtbl"]]
    levers.append(("DirectUploadCount", "direct upload counters", count))
    levers.append(("DirectUpload", "direct upload", count + [d_unmap, by_enum["DX_structuredBufferUpdate"]]))


# ---------------------------------------------------------------------------------------------------------------
# Update-robust S7b: the FX pass Apply levers and the forward pass counters, off their fixed RVAs.
#   FxApplyCount  [Suite] FxApplyCount (fx_apply_count.h): SPassBlock vt[13] Apply (hooked: its slot), the
#                 ApplyPassBlock it calls, ApplyRenderStateBlock and ApplyShaderBlock. Every layout offset the
#                 counter reads is an instruction byte of these functions: their masked hashes pin them.
#   FxApplySkip   [D3D] FxApplySkip (fx_skip.h): the above plus the pass / state-block record evaluators, the
#                 renderer getter, the CS UAV setter and the call-table -> type map (leaves without .pdata: their own
#                 masked signatures, checked by the lever), setShaderResources and its two call sites, the split
#                 filter's three state call sites, and DX11Renderer::drawIndirect (vt[37]) with its
#                 `call [rax+0x68]` (the Apply it makes: the return address tags drawIndirect's Applies).
#   ForwardPass   [Suite] ForwardRecCount / ForwardSplit (fwd_rec_count.h, fwd_split.h): the SimplePassData pass
#                 vtable by RTTI, its slot-19 thunk (a call site: data / resource offsets learnt) and the execute
#                 body by hash (node, node index, item vectors, the two toggle bytes learnt).
#   ForwardRenderer  fwd_rec_count.h's renderer reads: DX11Renderer vt[54] / vt[40] (the frame-buffer and viewport
#                 getters, leaves: exact bytes) and drawIndirect's reads of +0xd4 / +0x2120.
# The installed build's places (2.9.33 = 2.9.32's code): starting points and test oracles only.
# ---------------------------------------------------------------------------------------------------------------

DX_FX_APPLY_SLOT, DX_FX_APPLY = 13, 0x65850
DX_FX_PASS_RECS, DX_FX_RSB, DX_FX_STATE_RECS = 0x67E10, 0x68240, 0x67CC0
DX_FX_GETTER, DX_FX_UAV, DX_FX_TYPE = 0x15DA0, 0x1A590, 0x5E210
DX_DI_SLOT, DX_DI, DX_DI_CALL = 37, 0x14D30, 0x14F8C
DX_FB_SLOT, DX_VP_SLOT = 54, 40
GC_SP_VT, GC_SP_SLOT, GC_SP_THUNK, GC_SP_EXEC = 0xD9FC0, 19, 0xA9EC0, 0xA95B0
S7B_FACTS = []


def leaf_sig(im, sigs, name, rva, end):
    """A leaf without .pdata: its bytes [rva, end) with every RIP displacement masked (the lever compares them: the
    resolver only takes it as a call target)."""
    if rva in im.fns:
        sys.exit("0x%x has a .pdata extent now: hash it" % rva)
    masks, last = [], rva
    for ins in im.md.disasm(im.img[rva:end], rva):
        last = ins.address + ins.size
        rip = rip_disp(ins)
        if rip:
            masks.append((ins.address + rip[0] - rva, 4, K_RIP, rip[1]))
        elif ins.group(capstone.CS_GRP_BRANCH_RELATIVE) and not rva <= ins.operands[0].imm < end:
            sys.exit("leaf 0x%x branches out" % rva)
    if last != end:
        sys.exit("leaf 0x%x: decode ends at 0x%x, not 0x%x" % (rva, last, end))
    buf = bytearray(im.img[rva:end])
    for at, ln, _, _ in masks:
        buf[at:at + ln] = b"\0" * ln
    sigs[name] = {"rva": rva, "len": end - rva, "hash": fnv(buf), "masks": masks}
    return name


def leaf_through(im, rva):
    """A leaf without .pdata and without RIP operands: its exact bytes through the ret that ends it (the first ret no
    branch of it jumps past)."""
    far = rva
    for ins in im.md.disasm(im.img[rva:rva + 0x100], rva):
        if any(op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP for op in ins.operands):
            sys.exit("leaf 0x%x has a RIP operand" % rva)
        if ins.group(capstone.CS_GRP_BRANCH_RELATIVE):
            t = ins.operands[0].imm
            if not rva <= t < rva + 0x100:
                sys.exit("leaf 0x%x branches out" % rva)
            far = max(far, t)
        if ins.mnemonic == "ret" and ins.address >= far:
            return list(im.img[rva:ins.address + ins.size])
    sys.exit("leaf 0x%x: no final ret" % rva)


def build_s7b(ims, deps_ref, dep, uses, levers, sigs, sig_of):
    dx, gc = ims["dx11backend.dll"], ims["GraphicsCore.dll"]
    DXM, GCM = MODULES.index("dx11backend.dll"), MODULES.index("GraphicsCore.dll")

    def by_enum(enum):
        hits = [i for i, d in enumerate(deps_ref) if d.get("enum") == enum]
        if len(hits) != 1:
            sys.exit("S7b: %s is %d dependencies" % (enum, len(hits)))
        return hits[0]

    def by_call(enum, id_, parent, sig, at, rva, flags="0"):
        prva = deps_ref[parent]["hint"]
        if dx.img[prva + at] != 0xE8 or dx.rel32(prva + at) != rva:
            sys.exit("%s: 0x%x+0x%x does not call 0x%x" % (id_, prva, at, rva))
        return dep(id=id_, enum=enum, kind="FunctionByCall", module=DXM, parent=parent, at=at, sig=sig, flags=flags,
                   hint=rva)

    def field(module, enum, id_, us, hint):
        first = len(uses)
        uses.extend(us)
        return dep(id=id_, enum=enum, kind="FieldFrom", module=module, useFirst=first, useCount=len(us), flags="0",
                   hint=hint & 0xFFFFFFFF)

    # ---- dx11backend: SPassBlock::Apply and what it runs ---------------------------------------------------
    d_pvt = by_enum("DX_passVtbl")
    pvt = deps_ref[d_pvt]["hint"]
    if dx.ptr_rva(pvt + 8 * DX_FX_APPLY_SLOT) != DX_FX_APPLY:
        sys.exit("SPassBlock vt[13] is not Apply")
    d_apply = dep(id="dx.fx.sPassBlock.apply", enum="DX_fxApply", kind="FunctionBySlot", module=DXM, parent=d_pvt,
                  at=DX_FX_APPLY_SLOT, sig=sig_of(dx, "DX_fxApply", DX_FX_APPLY), flags="kWrite", hint=DX_FX_APPLY)
    d_apb = by_enum("DX_applyPassBlock")
    d_asb = by_enum("DX_applyShaderBlock")
    apb, asb = deps_ref[d_apb]["hint"], deps_ref[d_asb]["hint"]
    # Apply's only call reaches the verified ApplyPassBlock; ApplyPassBlock's calls reach the verified ApplyShaderBlock.
    d_apply_apb = by_call("DX_fxApplyApb", "dx.fx.sPassBlock.apply.applyPassBlock", d_apply, "DX_applyPassBlock",
                          call_at(dx, DX_FX_APPLY, apb), apb)
    asb_calls = [ins.address - apb for ins in insns(dx, apb) if ins.bytes[0] == 0xE8 and dx.rel32(ins.address) == asb]
    if len(asb_calls) != 8:
        sys.exit("ApplyPassBlock: %d calls of ApplyShaderBlock (8 analysed)" % len(asb_calls))
    d_apb_asb = by_call("DX_fxApbAsb", "dx.fx.applyPassBlock.applyShaderBlock", d_apb, "DX_applyShaderBlock",
                        asb_calls[0], asb)
    d_precs = by_call("DX_fxPassRecords", "dx.fx.passRecords", d_apb, sig_of(dx, "DX_fxPassRecords", DX_FX_PASS_RECS),
                      call_at(dx, apb, DX_FX_PASS_RECS), DX_FX_PASS_RECS)
    rsb_calls = [ins.address - apb for ins in insns(dx, apb) if ins.bytes[0] == 0xE8 and dx.rel32(ins.address) == DX_FX_RSB]
    if len(rsb_calls) != 3:
        sys.exit("ApplyPassBlock: %d calls of ApplyRenderStateBlock (3 analysed)" % len(rsb_calls))
    d_rsb = by_call("DX_fxRenderStateBlock", "dx.fx.applyRenderStateBlock", d_apb, sig_of(dx, "DX_fxRenderStateBlock",
                    DX_FX_RSB), rsb_calls[0], DX_FX_RSB)
    d_srecs = by_call("DX_fxStateRecords", "dx.fx.stateBlockRecords", d_rsb, sig_of(dx, "DX_fxStateRecords",
                      DX_FX_STATE_RECS), call_at(dx, DX_FX_RSB, DX_FX_STATE_RECS), DX_FX_STATE_RECS)
    # The leaves: the renderer getter (both blocks call it), the CS UAV setter, the call table -> type map.
    gl = leaf_sig(dx, sigs, "DX_fxRendererGet", DX_FX_GETTER, DX_FX_GETTER + 11)
    d_get = by_call("DX_fxRendererGet", "dx.fx.rendererGetter", d_apb, None, call_at(dx, apb, DX_FX_GETTER),
                    DX_FX_GETTER)
    d_get2 = by_call("DX_fxRendererGet2", "dx.fx.applyShaderBlock.rendererGetter", d_asb, None,
                     call_at(dx, asb, DX_FX_GETTER), DX_FX_GETTER)
    uav_calls = [ins.address - asb for ins in insns(dx, asb) if ins.bytes[0] == 0xE8 and dx.rel32(ins.address) == DX_FX_UAV]
    type_calls = [ins.address - asb for ins in insns(dx, asb) if ins.bytes[0] == 0xE8 and dx.rel32(ins.address) == DX_FX_TYPE]
    if len(uav_calls) != 2 or len(type_calls) != 2:
        sys.exit("ApplyShaderBlock: %d UAV setter / %d type map calls (2 / 2 analysed)" % (len(uav_calls), len(type_calls)))
    leaf_sig(dx, sigs, "DX_fxUavSetter", DX_FX_UAV, DX_FX_UAV + 0x31)
    d_uav = by_call("DX_fxUavSetter", "dx.fx.csUavSetter", d_asb, None, uav_calls[0], DX_FX_UAV)
    leaf_sig(dx, sigs, "DX_fxTypeMap", DX_FX_TYPE, DX_FX_TYPE + 0x73)
    d_type = by_call("DX_fxTypeMap", "dx.fx.callTableType", d_asb, None, type_calls[0], DX_FX_TYPE)
    # drawIndirect (DX11Renderer vt[37]): its Apply call `call [rax+0x68]` (the return address tags the Applies it
    # makes) and its reads of the renderer's +0xd4 (passed to Apply) and +0x2120 (fwd_rec_count.h reads both).
    d_rvt = by_enum("DX_rendererVtbl")
    if dx.ptr_rva(deps_ref[d_rvt]["hint"] + 8 * DX_DI_SLOT) != DX_DI:
        sys.exit("DX11Renderer vt[37] is not drawIndirect")
    D = len(deps_ref)
    u_d4 = [field_use(dx, D, DX_DI, a, 0xD4) for a in find_uses(dx, DX_DI, 0xD4)]
    u_2120 = [field_use(dx, D, DX_DI, a, 0x2120) for a in find_uses(dx, DX_DI, 0x2120)]
    if len(u_d4) != 1 or len(u_2120) != 5:
        sys.exit("drawIndirect: %d / %d uses of +0xd4 / +0x2120 (1 / 5 analysed)" % (len(u_d4), len(u_2120)))
    s, rel = sig_switch(dx, DX_DI)  # its extent ends in a jump table (image-relative entries: K_IMAGE_REL)
    buf = bytearray(dx.img[DX_DI:DX_DI + s["len"]])
    for u in u_d4 + u_2120:
        if any(a < u["at"] + u["width"] and u["at"] < a + l for a, l, _, _ in s["masks"]):
            sys.exit("drawIndirect: field +0x%x overlaps a mask" % u["at"])
        s["masks"].append((u["at"], u["width"], K_EXTRACT, 0))
    s["masks"].sort()
    for at, ln, _, _ in s["masks"]:
        buf[at:at + ln] = b"\0" * ln
    s["hash"] = fnv(buf)
    sigs["DX_drawIndirect"] = s
    s = "DX_drawIndirect"
    S7B_FACTS.append("inline constexpr uint64_t kImageRelHash_DX_drawIndirect = 0x%016xull;  // its switch table, "
                     "relative" % rel)
    d_di = dep(id="dx.renderer.drawIndirect", enum="DX_drawIndirect", kind="FunctionBySlot", module=DXM, parent=d_rvt,
               at=DX_DI_SLOT, sig=s, flags="0", hint=DX_DI)
    assert d_di == D
    cp = [0xFF, 0x50, 0x68]
    if dx.count(cp, DX_DI, dx.fns[DX_DI]) != [DX_DI_CALL]:
        sys.exit("drawIndirect: `call [rax+0x68]` not once")
    d_dicall = dep(id="dx.renderer.drawIndirect.applyCall", enum="DX_drawIndirectApply", kind="CallSiteIn",
                   module=DXM, parent=d_di, pattern=pat_text(cp), patOffset=0, callee=-1, calleeAt=0, flags="0",
                   minCount=1, hint=DX_DI_CALL)
    d_rflags = field(DXM, "DX_rendererFlags", "dx.renderer.flags", u_d4, 0xD4)
    d_rdbg = field(DXM, "DX_rendererDbg", "dx.renderer.field2120", u_2120, 0x2120)
    count_deps = [d_pvt, d_apply, d_apply_apb, d_apb, d_rsb, d_asb]
    levers.append(("FxApplyCount", "FX pass Apply counter", count_deps))
    levers.append(("FxApplySkip", "FX pass lean Apply",
                   count_deps + [d_apb_asb, d_precs, d_srecs, d_get, d_get2, d_uav, d_type, by_enum("DX_setShaderResources"),
                                 by_enum("DX_srvSites"), by_enum("DX_sf_blend"), by_enum("DX_sf_depth"),
                                 by_enum("DX_sf_raster"), d_rvt, d_di, d_dicall]))
    S7B_FACTS.append("// S7b: the leaves FxApplySkip's lever compares itself (no .pdata): kSig_DX_fxRendererGet, "
                     "kSig_DX_fxUavSetter, kSig_DX_fxTypeMap.")

    # ---- dx11backend: the renderer getters fwd_rec_count.h calls (vt[54] frame buffer, vt[40] viewport) ----
    rvt = deps_ref[d_rvt]["hint"]
    getters = []
    for slot_, enum, id_ in ((DX_FB_SLOT, "DX_rendererFbGetter", "dx.renderer.frameBufferGetter"),
                             (DX_VP_SLOT, "DX_rendererVpGetter", "dx.renderer.viewportGetter")):
        t = dx.ptr_rva(rvt + 8 * slot_)
        if t in dx.fns:
            sys.exit("DX11Renderer vt[%d] has a .pdata extent now: hash it" % slot_)
        fact_bytes("kLeaf_" + enum, leaf_through(dx, t))
        getters.append(dep(id=id_, enum=enum, kind="FunctionBySlot", module=DXM, parent=d_rvt, at=slot_, sig=None,
                           flags="0", hint=t))
    levers.append(("ForwardRenderer", "forward counter renderer reads", [d_rvt] + getters + [d_di, d_rflags, d_rdbg]))

    # ---- GraphicsCore: the SimplePassData pass (vtable, slot-19 thunk, execute body) -----------------------
    name, col = gc.col(GC_SP_VT)
    vlen = gc.vtable_len(GC_SP_VT)
    if not name.startswith(".?AV?$TBaseRenderingPassWithData@USimplePassData@") or vlen <= GC_SP_SLOT or \
            gc.ptr_rva(GC_SP_VT + 8 * GC_SP_SLOT) != GC_SP_THUNK:
        sys.exit("SimplePassData pass: vtable / slot 19 is not the analysed thunk")
    d_spvt = dep(id="gc.simplePass.vtable", enum="GC_simplePassVtbl", kind="VtableByRtti", module=GCM, rtti=name,
                 colOffset=col, vtLen=vlen, flags="0", hint=GC_SP_VT)
    E = len(deps_ref)
    u_node = [field_use(gc, E, GC_SP_EXEC, 0xA960F, 0x20)]
    u_idx = [field_use(gc, E, GC_SP_EXEC, 0xA9618, 0x38)]
    u_vec = [field_use(gc, E, GC_SP_EXEC, a, 0x438) for a in find_uses(gc, GC_SP_EXEC, 0x438)]
    u_t0 = [field_use(gc, E, GC_SP_EXEC, a, 0x5AC) for a in find_uses(gc, GC_SP_EXEC, 0x5AC)]
    u_t1 = [field_use(gc, E, GC_SP_EXEC, a, 0x5AD) for a in find_uses(gc, GC_SP_EXEC, 0x5AD)]
    if len(u_vec) != 1 or len(u_t0) != 2 or len(u_t1) != 2:
        sys.exit("SimplePassData execute: %d / %d / %d uses of +0x438 / +0x5ac / +0x5ad (1 / 2 / 2 analysed)" %
                 (len(u_vec), len(u_t0), len(u_t1)))
    ex = sig_with_fields(gc, sigs, "GC_simplePassExec", GC_SP_EXEC,
                         [(u["at"], u["width"]) for u in u_node + u_idx + u_vec + u_t0 + u_t1])
    if not unique_by_sig(gc, sigs[ex]):
        sys.exit("SimplePassData execute: its signature is not unique")
    d_spexec = dep(id="gc.simplePass.execute", enum="GC_simplePassExec", kind="FunctionByHash", module=GCM, sig=ex,
                   flags="0", hint=GC_SP_EXEC)
    assert d_spexec == E
    tp = [0x4C, 0x8B, 0xC2, 0x48, 0x8D, 0x51, None, 0x48, 0x83, 0xC1, None, 0xE9, None, None, None, None]
    hits = [h for h in gc.count(tp) if gc.rel32(h + 11) == GC_SP_EXEC]
    if hits != [GC_SP_THUNK]:
        sys.exit("thunks reaching the SimplePassData execute body: %s" % [hex(h) for h in hits])
    d_spthunk = dep(id="gc.simplePass.thunk", enum="GC_simplePassThunk", kind="CallSiteIn", module=GCM, parent=-1,
                    pattern=pat_text(tp), patOffset=0, callee=d_spexec, calleeAt=11, flags="kMulti", minCount=1,
                    hint=GC_SP_THUNK)
    u_res = [field_use(gc, d_spthunk, GC_SP_THUNK, GC_SP_THUNK + 3, 0x48)]
    u_data = [field_use(gc, d_spthunk, GC_SP_THUNK, GC_SP_THUNK + 7, 0x70, "imm")]
    sp_fields = [field(GCM, "GC_spResOffset", "gc.simplePass.resOffset", u_res, 0x48),
                 field(GCM, "GC_spDataOffset", "gc.simplePass.dataOffset", u_data, 0x70),
                 field(GCM, "GC_spNodeOffset", "gc.simplePass.nodeOffset", u_node, 0x20),
                 field(GCM, "GC_spNodeIndex", "gc.simplePass.nodeIndex", u_idx, 0x38),
                 field(GCM, "GC_spVectors", "gc.simplePass.vectors", u_vec, 0x438),
                 field(GCM, "GC_spWireframe", "gc.simplePass.wireframe", u_t0, 0x5AC),
                 field(GCM, "GC_spFlipWinding", "gc.simplePass.flipWinding", u_t1, 0x5AD)]
    levers.append(("ForwardPass", "SimplePassData pass (forward counters)", [d_spvt, d_spexec, d_spthunk] + sp_fields))


# ---------------------------------------------------------------------------------------------------------------
# Update-robust S7c: the terrain-side developer counters that still found DCS by a fixed address or the 2.9.32 stamp.
#   TerrainCount       [RtMeasure] TerrainRt / [Suite] Terrain (terrain_count.h): TerrainRenderable vt[6] render, timed.
#   TerrainItems       [Diag] TerrainItems (terrain_items.h): TerrainRenderable vt[6], MetaMaterial vt[8],
#                      MetaMaterial_Instancer2 vt[8] timed; DX11Renderer vt[37] (indexed indirect draw) hooked for the
#                      empty-item count (TerrainItemsIndirect).
#   TerrainPhases      [Diag] TerrainPhases (terrain_phases.h): ITerrainGraphicsImpl4 vt[2] hooked (NOT timed: its phase
#                      B loop runs surface5FileGraphics vf10, the parse with the zone check); the update body and its
#                      tail by call, hashed (their store sites and layer-vector reads are in the hashed bytes).
#   EmptySkip          [RtMeasure] EmptySkip / EmptySkip2 (empty_skip_live.h): InstanceManager2 vt[30] hasInstances
#                      (hooked) and vt[33] (read), pdata-less leaves: exact bytes (kLeaves); MetaMaterial_Instancer2 vt[8]
#                      and vt[6] (the caller ranges v2 compares return addresses with).
#   EmptyOracleItems   [RtMeasure] EmptyOracle (empty_live.h itemt): MetaMaterial_Instancer2 vt[8] timed per item.
#   Motion*            [Suite] MotionProfile (motion_probes.h): Visualizer's render-thread task drain lambda (a thunk
#                      to edCore's make_render_thread_tasks: shape, IAT slot, import), dx11backend's DecMipmap finalize
#                      lambda, edterrainGraphics41's parseSample "build spatial" lambda. The "build objects" lambda
#                      (+0xe5030) is gone: it calls buildObjectsForRegularSquare2, whose lambda calls the decoder.
# Every hooked or timed edterrainGraphics41 function is kWrite (forbid.h at run time, zone_guard here). The installed
# build's places (2.9.33 = 2.9.32's code): starting points and test oracles only.
# ---------------------------------------------------------------------------------------------------------------

ETG_TERR_VT, ETG_MAT_VT, ETG_INST_VT, ETG_IMPL4_VT = 0x150EC0, 0x151850, 0x1513F8, 0x156B88
ETG_TERR_RENDER, ETG_MAT_RENDER, ETG_INST_RENDER, ETG_INST_GATE = 0x12E3E0, 0xB99E0, 0xB4180, 0xB40D0
ETG_UPDATE, ETG_UPDATE_BODY, ETG_UPDATE_TAIL = 0x10A380, 0x10A4D0, 0x107EC0
ETG_IM2_HAS, ETG_IM2_ARGS = 0xA1F30, 0xA0980
ETG_SPATIAL_VT, ETG_SPATIAL = 0x155290, 0xE51B0
DX_IND_SLOT, DX_IND = 37, 0x14D30
DX_MIP_VT, DX_MIP = 0xC0638, 0x69D60
VIS_DRAIN_VT, VIS_DRAIN = 0x243E08, 0x18C9E0
ED_RT_TASKS = "?make_render_thread_tasks@ed@@YA_NN@Z"
S7C_FACTS = []


def leaf_whole(im, rva, limit=0x80):
    """A pdata-less leaf whose early returns sit inside it (`test; jns; xor al; ret; ...`): its exact bytes through the
    ret no earlier branch jumps past; no RIP operand, no branch out."""
    far = rva
    for ins in insns(im, rva, rva + limit):
        if any(op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP for op in ins.operands):
            sys.exit("leaf 0x%x has a RIP operand" % rva)
        if ins.group(capstone.CS_GRP_BRANCH_RELATIVE):
            t = ins.operands[0].imm
            if not rva <= t < rva + limit:
                sys.exit("leaf 0x%x branches out" % rva)
            far = max(far, t)
        if ins.mnemonic == "ret" and ins.address >= far:
            return list(im.img[rva:ins.address + ins.size])
    sys.exit("leaf 0x%x: no final ret" % rva)


def build_s7c(ims, deps_ref, dep, uses, levers, sigs, sig_of):
    etg, dx, vis = ims["edterrainGraphics41.dll"], ims["dx11backend.dll"], ims["Visualizer.dll"]
    ETGM, DXM, VISM = (MODULES.index(m) for m in ("edterrainGraphics41.dll", "dx11backend.dll", "Visualizer.dll"))

    def by_enum(enum):
        return next(i for i, d in enumerate(deps_ref) if d["enum"] == enum)

    def vtable(im, module, enum, id_, rva):
        name, col = im.col(rva)
        return dep(id=id_, enum=enum, kind="VtableByRtti", module=module, rtti=name, colOffset=col,
                   vtLen=im.vtable_len(rva), flags="0", hint=rva)

    def slot(im, module, enum, id_, d_vt, vt, at, want, flags, signed=True, switch=False):
        if im.ptr_rva(vt + 8 * at) != want:
            sys.exit("%s: vt[%d] is not 0x%x" % (id_, at, want))
        s = sig_of(im, enum, want) if signed and not switch else None
        if switch:  # the extent ends in its switch's jump table: entries masked, their relative hash a fact
            sigs[enum], rel = sig_switch(im, want)
            s = enum
            S7C_FACTS.append("inline constexpr uint64_t kImageRelHash_%s = 0x%016xull;  // its switch table, relative"
                             % (enum, rel))
        return dep(id=id_, enum=enum, kind="FunctionBySlot", module=module, parent=d_vt, at=at, sig=s, flags=flags,
                   hint=want)

    def by_call(im, module, enum, id_, parent, parent_rva, rva, flags="0"):
        s = sig_of(im, enum, rva)
        return dep(id=id_, enum=enum, kind="FunctionByCall", module=module, parent=parent,
                   at=call_at(im, parent_rva, rva), sig=s, flags=flags, hint=rva)

    # ---- edterrainGraphics41: the terrain renderable and the two materials (render stage) ----------------------
    d_tvt = vtable(etg, ETGM, "ETG_terrRenderableVtbl", "etg.terrainRenderable.vtable", ETG_TERR_VT)
    d_tr = slot(etg, ETGM, "ETG_terrRender", "etg.terrainRenderable.render", d_tvt, ETG_TERR_VT, 6, ETG_TERR_RENDER,
                "kWrite")
    d_mvt = vtable(etg, ETGM, "ETG_metaMaterialVtbl", "etg.metaMaterial.vtable", ETG_MAT_VT)
    d_mr = slot(etg, ETGM, "ETG_metaMaterialRender", "etg.metaMaterial.render", d_mvt, ETG_MAT_VT, 8, ETG_MAT_RENDER,
                "kWrite")
    d_ivt = vtable(etg, ETGM, "ETG_instancerVtbl", "etg.metaMaterialInstancer2.vtable", ETG_INST_VT)
    d_ir = slot(etg, ETGM, "ETG_instancerRender", "etg.metaMaterialInstancer2.render", d_ivt, ETG_INST_VT, 8,
                ETG_INST_RENDER, "kWrite")
    d_ig = slot(etg, ETGM, "ETG_instancerGate", "etg.metaMaterialInstancer2.gate", d_ivt, ETG_INST_VT, 6,
                ETG_INST_GATE, "0")
    levers.append(("TerrainCount", "terrain counter (TerrainRenderable render)", [d_tvt, d_tr]))
    levers.append(("TerrainItems", "terrain items (render, MetaMaterial, Instancer2)", [d_tvt, d_tr, d_mvt, d_mr, d_ivt,
                                                                                     d_ir]))
    levers.append(("EmptyOracleItems", "empty oracle per-item cost (Instancer2 render)", [d_ivt, d_ir]))
    levers.append(("EmptySkipCaller", "empty skip v2 caller ranges (Instancer2 vt[8] / vt[6])", [d_ivt, d_ir, d_ig]))

    # ---- dx11backend: DX11Renderer vt[37], the indexed indirect draw (reads the args object's buffer at +0x20) ----
    d_rvt = by_enum("DX_rendererVtbl")
    d_ind = slot(dx, DXM, "DX_rendererIndirect", "dx.dx11Renderer.drawIndexedIndirect", d_rvt, deps_ref[d_rvt]["hint"],
                 DX_IND_SLOT, DX_IND, "kWrite", switch=True)
    levers.append(("TerrainItemsIndirect", "terrain items empty count (DX11Renderer vt[37])", [d_rvt, d_ind]))

    # ---- InstanceManager2 vt[30] hasInstances (hooked) and vt[33] the args entry (read): exact leaves ----------
    d_im2 = by_enum("ETG_periphLodVtbl")
    if etg.col(deps_ref[d_im2]["hint"])[0] != ".?AVInstanceManager2@edtg41@@":
        sys.exit("ETG_periphLodVtbl is not InstanceManager2's vtable")
    vt = deps_ref[d_im2]["hint"]
    d_has = slot(etg, ETGM, "ETG_im2HasInstances", "etg.instanceManager2.hasInstances", d_im2, vt, 30, ETG_IM2_HAS,
                 "kWrite", signed=False)
    d_args = slot(etg, ETGM, "ETG_im2ArgsEntry", "etg.instanceManager2.argsEntry", d_im2, vt, 33, ETG_IM2_ARGS, "0",
                  signed=False)
    for enum, rva in (("ETG_im2HasInstances", ETG_IM2_HAS), ("ETG_im2ArgsEntry", ETG_IM2_ARGS)):
        if rva in etg.fns:
            sys.exit("%s has a .pdata extent now: hash it" % enum)
        fact_bytes("kLeaf_" + enum, leaf_whole(etg, rva))
    levers.append(("EmptySkip", "empty skip (InstanceManager2 hasInstances)", [d_im2, d_has, d_args]))

    # ---- ITerrainGraphicsImpl4 vt[2]: the per-frame update (hooked, not timed), its body and tail (hashed) -------
    d_pvt = vtable(etg, ETGM, "ETG_terrainImplVtbl", "etg.terrainGraphicsImpl4.vtable", ETG_IMPL4_VT)
    d_up = slot(etg, ETGM, "ETG_terrainUpdate", "etg.terrainGraphicsImpl4.update", d_pvt, ETG_IMPL4_VT, 2, ETG_UPDATE,
                "kWrite")
    d_body = by_call(etg, ETGM, "ETG_terrainUpdateBody", "etg.terrainGraphicsImpl4.updateBody", d_up, ETG_UPDATE,
                     ETG_UPDATE_BODY)
    d_tail = by_call(etg, ETGM, "ETG_terrainUpdateTail", "etg.terrainGraphicsImpl4.updateTail", d_body, ETG_UPDATE_BODY,
                     ETG_UPDATE_TAIL)
    levers.append(("TerrainPhases", "terrain phases (ITerrainGraphicsImpl4 update)", [d_pvt, d_up, d_body, d_tail]))

    # ---- motion probes: each lambda's vtable by its full RTTI name, its _Do_call (slot 2) ------------------------
    d_svt = vtable(etg, ETGM, "ETG_spatialVtbl", "etg.parseSample.buildSpatial.vtable", ETG_SPATIAL_VT)
    d_sp = slot(etg, ETGM, "ETG_spatialCall", "etg.parseSample.buildSpatial.call", d_svt, ETG_SPATIAL_VT, 2, ETG_SPATIAL,
                "kWrite")
    levers.append(("MotionSpatial", "motion probe terrain build spatial", [d_svt, d_sp]))
    d_xvt = vtable(dx, DXM, "DX_mipFinalizeVtbl", "dx.decMipmapFinalize.vtable", DX_MIP_VT)
    d_xp = slot(dx, DXM, "DX_mipFinalizeCall", "dx.decMipmapFinalize.call", d_xvt, DX_MIP_VT, 2, DX_MIP, "kWrite")
    levers.append(("MotionMip", "motion probe texture mip finalize", [d_xvt, d_xp]))
    # Visualizer: vt[2] is `movsd xmm0, [rip + k]; jmp [rip + iat]` (no .pdata): its shape (compared in
    # motion_probes.h), the jmp's slot (a Global) and the edCore import it must be.
    d_vvt = vtable(vis, VISM, "VIS_taskDrainVtbl", "vis.renderThreadTaskDrain.vtable", VIS_DRAIN_VT)
    if VIS_DRAIN in vis.fns or vis.img[VIS_DRAIN:VIS_DRAIN + 4] != b"\xF2\x0F\x10\x05" or \
            vis.img[VIS_DRAIN + 8:VIS_DRAIN + 11] != b"\x48\xFF\x25":
        sys.exit("the render-thread task drain lambda is not `movsd xmm0, [rip]; jmp [rip]`")
    D = len(deps_ref)
    d_vp = dep(id="vis.renderThreadTaskDrain.call", enum="VIS_taskDrainCall", kind="FunctionBySlot", module=VISM,
               parent=d_vvt, at=2, sig=None, flags="kWrite", hint=VIS_DRAIN)
    assert d_vp == D
    iat = export_iat(vis, "edCore.dll", ED_RT_TASKS)
    first = len(uses)
    uses.append(rip_use(vis, D, VIS_DRAIN, VIS_DRAIN + 8, iat))
    d_vslot = dep(id="vis.renderThreadTaskDrain.importSlot", enum="VIS_taskDrainSlot", kind="GlobalFrom", module=VISM,
                  useFirst=first, useCount=1, secNeed="IMAGE_SCN_MEM_READ", secNot="IMAGE_SCN_MEM_EXECUTE", size=8,
                  flags="0", hint=iat)
    d_vimp = dep(id="vis.import.makeRenderThreadTasks", enum="VIS_impRtTasks", kind="ImportOf", module=VISM,
                 dll="edCore.dll", name=ED_RT_TASKS, flags="0")
    levers.append(("MotionDrain", "motion probe frame-start task drain", [d_vvt, d_vp, d_vslot, d_vimp]))


# ---------------------------------------------------------------------------------------------------------------
# Update-robust S7u: what [OwnCensus] On (terrain_own.h, measure only) uses besides S7c's terrain slots.
#   OwnCensus          hooked (pass-through, they note that it happened): the deleting destructor of the two item classes that
#                      MetaMaterial vt[8] and MetaMaterial_Instancer2 vt[8] draw; vt[17] (load) and vt[19] (unload) of the two
#                      asynchronous geometry classes; MetaShaderImpl2 vt[3] (load) and vt[4] (teardown). Compared only: the
#                      binder vtables. zone_guard refuses any of them should it lie in or call into the zone check.
# ---------------------------------------------------------------------------------------------------------------

OWN_ITEMS = [("ETG_matItem", "etg.metaMaterial.renderItem", 0x151840, ".?AURenderItem@MetaMaterial@edtg41@@", 0xB7E90),
             ("ETG_instItem", "etg.metaMaterialInstancer2.renderItem", 0x1513E8,
              ".?AURenderItem@MetaMaterial_Instancer2@edtg41@@", 0xB3B70)]
OWN_GEOS = [("ETG_geoAsynch", "etg.geometry4asynch", 0x14E598, ".?AVGeometry4asynch@@", 0x81DE0, 0x82120),
            ("ETG_geoStructAsynch", "etg.geometry4structuredAsynch", 0x14E850, ".?AVGeometry4structuredAsynch@@", 0x86AD0,
             0x87220)]
OWN_SHADER = [("MS_shaderLoad", "ms.metaShaderImpl2.load", 3, 0x71110),
              ("MS_shaderTeardown", "ms.metaShaderImpl2.teardown", 4, 0x72160)]
OWN_BINDERS = [("ETG_geometryBinderVtbl", "etg.geometryBinder.vtable", 0x152F80, ".?AVGeometryBinder@@"),
               ("ETG_subGeometryBinderVtbl", "etg.subGeometryBinder.vtable", 0x153790, ".?AVSubGeometryBinder@@"),
               ("ETG_materialBinderVtbl", "etg.materialBinder.vtable", 0x1532C0, ".?AVMaterialBinder@@"),
               ("ETG_paramsArrayBinderVtbl", "etg.materialParamsArrayBinder.vtable", 0x1533E0,
                ".?AVMaterialParamsArrayBinder@@")]
MS_STATIC_BINDER_VT = 0xDC420


def build_s7u(ims, deps_ref, dep, uses, levers, sigs, sig_of):
    etg, ms = ims["edterrainGraphics41.dll"], ims["metaShader.dll"]
    ETGM, MSM = MODULES.index("edterrainGraphics41.dll"), MODULES.index("metaShader.dll")

    def by_enum(enum):
        return next(i for i, d in enumerate(deps_ref) if d["enum"] == enum)

    def vtable(im, module, enum, id_, rva, want):
        name, col = im.col(rva)
        if name != want:
            sys.exit("%s: %s" % (id_, name))
        return dep(id=id_, enum=enum, kind="VtableByRtti", module=module, rtti=name, colOffset=col,
                   vtLen=im.vtable_len(rva), flags="0", hint=rva)

    def slot(im, module, enum, id_, d_vt, at, want):
        if im.ptr_rva(deps_ref[d_vt]["hint"] + 8 * at) != want:
            sys.exit("%s: vt[%d] is not 0x%x" % (id_, at, want))
        return dep(id=id_, enum=enum, kind="FunctionBySlot", module=module, parent=d_vt, at=at,
                   sig=sig_of(im, enum, want), flags="kWrite", hint=want)

    out = []
    for enum, id_, vt, want, dtor in OWN_ITEMS:
        d = vtable(etg, ETGM, enum + "Vtbl", id_ + ".vtable", vt, want)
        out += [d, slot(etg, ETGM, enum + "Dtor", id_ + ".dtor", d, 0, dtor)]
    for enum, id_, vt, want, load, unload in OWN_GEOS:
        d = vtable(etg, ETGM, enum + "Vtbl", id_ + ".vtable", vt, want)
        out += [d, slot(etg, ETGM, enum + "Load", id_ + ".load", d, 17, load),
                slot(etg, ETGM, enum + "Unload", id_ + ".unload", d, 19, unload)]
    d_ms = by_enum("MS_vtbl")
    out.append(d_ms)
    for enum, id_, at, want in OWN_SHADER:
        out.append(slot(ms, MSM, enum, id_, d_ms, at, want))
    for enum, id_, vt, want in OWN_BINDERS:
        out.append(vtable(etg, ETGM, enum, id_, vt, want))
    out.append(vtable(ms, MSM, "MS_staticBinderVtbl", "ms.staticBinder.vtable", MS_STATIC_BINDER_VT, ".?AVStaticBinder@@"))
    out += [by_enum("ETG_metaMaterialVtbl"), by_enum("ETG_instancerVtbl"), by_enum("DX_textureVtbl")]
    levers.append(("OwnCensus", "own terrain renderer census (item, geometry and shader events)", out))


# ---------------------------------------------------------------------------------------------------------------
# Update-robust S7d: G-buffer batching's build check and the G-buffer recorders' fixed addresses.
#   GBufferBatch  gb_batch.h VerifyBuild / SetupEnv (also gb_rec.h's environment): NGModel's draw (vt[4]) callees the
#                 batch replicates or calls (the page -> buffer slot helper through its call site, the animated
#                 uniforms and the texture loop by their masked hashes); dx11backend's DX11Shader vt[27] (a leaf: its
#                 masked bytes, the renderer.dll pRenderApi import it reads by RIP), the shader resource variable's
#                 SetResource (SShaderResourceGlobalVariable vt[31], a leaf) and the renderer's two getters
#                 (ForwardRenderer's deps); ModelDesc's five animated property classes by RTTI, each vt[9] (a leaf
#                 with its tail jump masked) and the keyframe evaluator it jumps to (leaves, or hashed with .pdata).
# The installed build's places (2.9.33): starting points and test oracles only.
# ---------------------------------------------------------------------------------------------------------------

S7D_FACTS = []
MD_PROPS = [(0x44138, 0xA800, 0xCD40, 0xCDF1), (0x441A0, 0xA840, 0xCE00, 0xCEF6), (0x44208, 0xA880, 0xCC20, 0xCD32),
            (0x44270, 0xA8C0, 0xCF00, None), (0x440D0, 0xAFB0, None, None)]  # vtable, vt[9], evaluator, its end
DX_SHADER_SB_SLOT, DX_SRV_SET_SLOT = 27, 31
DX_API_IMPORT = ("renderer.dll", "?pRenderApi@RenderAPI@@3PEAUIRenderAPI@1@EA")


def masked_leaf(im, sigs, name, rva, end, allow_tail=False):
    """A leaf without .pdata: [rva, end) with RIP displacements masked and, with allow_tail, its one rel32 jump out
    (a tail jump: masked, its target is a dependency of its own)."""
    if rva in im.fns:
        sys.exit("0x%x has a .pdata extent now: hash it" % rva)
    masks, last, out = [], rva, []
    for ins in im.md.disasm(im.img[rva:end], rva):
        last = ins.address + ins.size
        rip = rip_disp(ins)
        if rip:
            masks.append((ins.address + rip[0] - rva, 4, K_RIP, rip[1]))
        elif ins.group(capstone.CS_GRP_BRANCH_RELATIVE) and not rva <= ins.operands[0].imm < end:
            if not allow_tail or ins.imm_size != 4 or ins.bytes[0] != 0xE9:
                sys.exit("leaf 0x%x branches out at 0x%x" % (rva, ins.address))
            masks.append((ins.address + ins.imm_offset - rva, 4, K_JUMP, 0))
            out.append(ins.address - rva)
    if last != end:
        sys.exit("leaf 0x%x: decode ends at 0x%x, not 0x%x" % (rva, last, end))
    buf = bytearray(im.img[rva:end])
    for at, ln, _, _ in masks:
        buf[at:at + ln] = b"\0" * ln
    sigs[name] = {"rva": rva, "len": end - rva, "hash": fnv(buf), "masks": masks}
    return name, out


def build_s7d(ims, deps_ref, dep, uses, levers, sigs, sig_of):
    ng, dx, md = ims["NGModel.dll"], ims["dx11backend.dll"], ims["ModelDesc.dll"]
    NGM, DXM, MDM = (MODULES.index(m) for m in ("NGModel.dll", "dx11backend.dll", "ModelDesc.dll"))

    def by_enum(enum):
        hits = [i for i, d in enumerate(deps_ref) if d.get("enum") == enum]
        if len(hits) != 1:
            sys.exit("S7d: %s is %d dependencies" % (enum, len(hits)))
        return hits[0]

    # ---- NGModel: draw's callees ---------------------------------------------------------------------------
    d_draw = by_enum("NG_draw")
    draw = deps_ref[d_draw]["hint"]
    leaf = deps_ref[by_enum("NG_sbLeaf")]["hint"]
    at = call_at(ng, draw, leaf)
    p = list(ng.img[draw + at - 4:draw + at + 1]) + [None] * 4  # the 4 bytes before the E8, the E8, its rel32
    if ng.count(p, draw, ng.fns[draw]) != [draw + at - 4]:
        sys.exit("draw: the slot helper call is not unique inside it")
    d_sbcall = dep(id="ng.draw.sbSlotCall", enum="NG_gbbSbCall", kind="CallSiteIn", module=NGM, parent=d_draw,
                   pattern=pat_text(p), patOffset=4, callee=by_enum("NG_sbLeaf"), calleeAt=4, flags="0", minCount=1,
                   hint=draw + at)
    ev = 0xEB60  # the animated uniforms (draw's step 3)
    d_eval = dep(id="ng.draw.evalAnimated", enum="NG_gbbEvalAnim", kind="FunctionByCall", module=NGM, parent=d_draw,
                 at=call_at(ng, draw, ev), sig=sig_of(ng, "NG_gbbEvalAnim", ev), flags="0", hint=ev)
    d_tex = dep(id="ng.draw.textureLoop", enum="NG_gbbTexLoop", kind="FunctionByCall", module=NGM, parent=d_draw,
                at=call_at(ng, draw, 0xCF80), sig=sig_of(ng, "NG_gbbTexLoop", 0xCF80), flags="0", hint=0xCF80)
    ng_deps = [by_enum(e) for e in ("NG_matVtbl", "NG_draw", "NG_route", "NG_submit", "NG_srVtbl", "NG_srRender",
                                    "NG_srLock", "NG_globals", "NG_sbLeaf")] + [d_sbcall, d_eval, d_tex]

    # ---- dx11backend: DX11Shader vt[27], the pRenderApi import it reads, SetResource, the renderer getters ------
    d_svt = by_enum("DX_shaderVtbl")
    sb = dx.ptr_rva(deps_ref[d_svt]["hint"] + 8 * DX_SHADER_SB_SLOT)
    end = sb
    for ins in dx.md.disasm(dx.img[sb:sb + 0x60], sb):
        end = ins.address + ins.size
        if ins.mnemonic == "ret":
            break
    masked_leaf(dx, sigs, "DX_gbbShaderSb", sb, end)
    d_sb = dep(id="dx.shader.structuredBufferSlot", enum="DX_gbbShaderSb", kind="FunctionBySlot", module=DXM,
               parent=d_svt, at=DX_SHADER_SB_SLOT, sig=None, flags="0", hint=sb)
    iat = export_iat(dx, *DX_API_IMPORT)
    first = len(uses)
    uses.append(rip_use(dx, d_sb, sb, sb, iat))
    d_apiref = dep(id="dx.shader.structuredBufferSlot.renderApi", enum="DX_gbbApiRef", kind="GlobalFrom", module=DXM,
                   useFirst=first, useCount=1, secNeed="IMAGE_SCN_MEM_READ", secNot="IMAGE_SCN_MEM_EXECUTE", size=8,
                   flags="0", hint=iat)
    d_apiimp = dep(id="dx.import.pRenderApi", enum="DX_gbbApiImport", kind="ImportOf", module=DXM,
                   dll=DX_API_IMPORT[0], name=DX_API_IMPORT[1], flags="0")
    srv_vt = 0xBCA20
    name, col = dx.col(srv_vt)
    if name != ".?AUSShaderResourceGlobalVariable@D3DX11Effects@@":
        sys.exit("SShaderResourceGlobalVariable vtable moved")
    d_srvt = dep(id="dx.fx.shaderResourceVariable", enum="DX_gbbSrvVarVtbl", kind="VtableByRtti", module=DXM,
                 rtti=name, colOffset=col, vtLen=dx.vtable_len(srv_vt), flags="0", hint=srv_vt)
    sr = dx.ptr_rva(srv_vt + 8 * DX_SRV_SET_SLOT)
    masked_leaf(dx, sigs, "DX_gbbSetResource", sr, sr + 10)
    d_sr = dep(id="dx.fx.shaderResourceVariable.setResource", enum="DX_gbbSetResource", kind="FunctionBySlot",
               module=DXM, parent=d_srvt, at=DX_SRV_SET_SLOT, sig=None, flags="0", hint=sr)
    dx_deps = [d_svt, d_sb, d_apiref, d_apiimp, d_srvt, d_sr] + [by_enum(e) for e in (
        "DX_rendererVtbl", "DX_rendererFbGetter", "DX_rendererVpGetter", "DX_rendererFlags", "DX_rendererDbg",
        "DX_drawIndirect")]

    # ---- ModelDesc: the animated property classes ----------------------------------------------------------
    md_deps = []
    for k, (vt, s9, evl, evend) in enumerate(MD_PROPS):
        name, col = md.col(vt)
        d_vt = dep(id="md.prop%d.vtable" % k, enum="MD_prop%dVtbl" % k, kind="VtableByRtti", module=MDM, rtti=name,
                   colOffset=col, vtLen=md.vtable_len(vt), flags="0", hint=vt)
        if md.ptr_rva(vt + 8 * 9) != s9:
            sys.exit("%s vt[9] moved" % name)
        end = s9
        for ins in md.md.disasm(md.img[s9:s9 + 0x40], s9):
            end = ins.address + ins.size
            if ins.mnemonic in ("ret", "jmp"):
                break
        _, out = masked_leaf(md, sigs, "MD_prop%dEval" % k, s9, end, allow_tail=True)
        d_s9 = dep(id="md.prop%d.evaluate" % k, enum="MD_prop%dEval" % k, kind="FunctionBySlot", module=MDM,
                   parent=d_vt, at=9, sig=None, flags="0", hint=s9)
        md_deps += [d_vt, d_s9]
        if evl is None:
            if out:
                sys.exit("%s vt[9] jumps out" % name)
            continue
        if out != [end - s9 - 5] or md.rel32(end - 5) != evl:
            sys.exit("%s vt[9] does not end in a jump to 0x%x" % (name, evl))
        if evend is None:
            sig = sig_of(md, "MD_prop%dKeys" % k, evl)
        else:
            sig = None
            masked_leaf(md, sigs, "MD_prop%dKeys" % k, evl, evend)
        md_deps.append(dep(id="md.prop%d.keyframes" % k, enum="MD_prop%dKeys" % k, kind="FunctionByCall", module=MDM,
                           parent=d_s9, at=end - s9 - 5, sig=sig, flags="0", hint=evl))
    S7D_FACTS.append("// S7d: the leaves GBufferBatch compares itself (no .pdata): kSig_DX_gbbShaderSb, "
                     "kSig_DX_gbbSetResource, kSig_MD_prop<k>Eval, kSig_MD_prop<0..2>Keys.")
    levers.append(("GBufferBatch", "g-buffer batching", ng_deps + dx_deps + md_deps))


# late_runs.h ([D3D] LateDrawRuns): everything an item of the transparent passes runs between two FX Applies, by content:
# both materials' draw (vt[4]), their default routes, the submit both end in and the two callees of the head.
NG_GLASS_DRAW, NG_GLASS_ROUTE = 0x13330, 0x12D60  # 2.9.33: starting points and test oracles only


def build_late_runs(ims, deps_ref, dep, levers, sigs):
    ng = ims["NGModel.dll"]
    NGM = MODULES.index("NGModel.dll")
    have = {d["enum"]: i for i, d in enumerate(deps_ref)}
    if ng.ptr_rva(deps_ref[have["NG_glassVtbl"]]["hint"] + 4 * 8) != NG_GLASS_DRAW:
        sys.exit("GlassMaterialMT vt[4] moved")
    submit = deps_ref[have["NG_submit"]]["hint"]
    if not any(i.bytes[0] in (0xE8, 0xE9) and i.size == 5 and ng.rel32(i.address) == submit
               for i in insns(ng, NG_GLASS_ROUTE)):
        sys.exit("the glass route does not end in the submit")
    sigs["NG_glassDraw"] = sig_ext(ng, NG_GLASS_DRAW)  # its pass switch's table is masked: only passes past it are taken
    sigs["NG_glassRoute"] = sig_ext(ng, NG_GLASS_ROUTE)
    d_draw = dep(id="ng.glassMaterialMT.draw", enum="NG_glassDraw", kind="FunctionBySlot", module=NGM,
                 parent=have["NG_glassVtbl"], at=4, sig="NG_glassDraw", flags="0",
                 hint=NG_GLASS_DRAW)
    d_route = dep(id="ng.glassMaterialMT.drawRoute", enum="NG_glassRoute", kind="FunctionByCall", module=NGM,
                  parent=d_draw, at=call_at(ng, NG_GLASS_DRAW, NG_GLASS_ROUTE),
                  sig="NG_glassRoute", flags="0", hint=NG_GLASS_ROUTE)
    levers.append(("LateRuns", "late draw runs (NGModel)",
                   [have[e] for e in ("NG_matVtbl", "NG_draw", "NG_route", "NG_submit", "NG_srVtbl", "NG_srRender",
                                      "NG_gbbEvalAnim", "NG_gbbTexLoop", "NG_glassVtbl")] + [d_draw, d_route]))

# vert_slot.h ([Diag] VertItems): MetaMaterial_VertInstancer2 vt[8], the item call of DCS's third class of terrain items
# (hooked), and the two getters of InstanceManager2 it asks: vt[31], is a level loaded, and vt[36], where its draw's
# arguments are (called as DCS calls them). 2.9.33 = 2.9.34's code: starting points and test oracles only.
ETG_VERT_VT, ETG_VERT_RENDER, ETG_IM2_VERT_LOADED, ETG_IM2_VERT_ARGS = 0x151168, 0xB2970, 0xA1DB0, 0xA0200


def build_vert_items(ims, deps_ref, dep, levers, sig_of):
    etg = ims["edterrainGraphics41.dll"]
    ETGM = MODULES.index("edterrainGraphics41.dll")
    name, col = etg.col(ETG_VERT_VT)
    if name != ".?AVMetaMaterial_VertInstancer2@edtg41@@":
        sys.exit("0x%x is %s" % (ETG_VERT_VT, name))
    d_vt = dep(id="etg.metaMaterialVertInstancer2.vtable", enum="ETG_vertInstancerVtbl", kind="VtableByRtti", module=ETGM,
               rtti=name, colOffset=col, vtLen=etg.vtable_len(ETG_VERT_VT), flags="0", hint=ETG_VERT_VT)
    d_im = next(i for i, d in enumerate(deps_ref) if d["enum"] == "ETG_periphLodVtbl")  # InstanceManager2 (build_s7c)

    def slot(enum, id_, d, vt, at, want, flags):
        if etg.ptr_rva(vt + 8 * at) != want:
            sys.exit("%s: vt[%d] is not 0x%x" % (id_, at, want))
        return dep(id=id_, enum=enum, kind="FunctionBySlot", module=ETGM, parent=d, at=at, sig=sig_of(etg, enum, want),
                   flags=flags, hint=want)

    im_vt = deps_ref[d_im]["hint"]
    levers.append(("VertItems", "terrain items of the third class (VertInstancer2)", [
        d_vt, slot("ETG_vertInstancerRender", "etg.metaMaterialVertInstancer2.render", d_vt, ETG_VERT_VT, 8, ETG_VERT_RENDER,
                   "kWrite"),
        d_im, slot("ETG_im2VertLoaded", "etg.instanceManager2.vertLoaded", d_im, im_vt, 31, ETG_IM2_VERT_LOADED, "0"),
        slot("ETG_im2VertArgs", "etg.instanceManager2.vertArgs", d_im, im_vt, 36, ETG_IM2_VERT_ARGS, "0")]))


# The vehicle positions' import (edterrain4's getVehiclePos; all its callers lie in a range the resolver refuses): never
# hooked, --zone-selftest's case.
ED4_VEHICLE_POS = ("?getVehiclePos@lRoutesFile@landscape4@@QEAA_NPEBVITerrainContext@edterrain@@AEBUFragmentRef@12@N"
                   "AEAVMatrixd@osg@@HPEAN@Z")


def export_iat(im, dll, name):
    """The IAT slot RVA of an import by name."""
    for d in im.pe.DIRECTORY_ENTRY_IMPORT:
        if d.dll.decode().lower() != dll.lower():
            continue
        for i in d.imports:
            if i.name and i.name.decode() == name:
                return i.address - im.base
    sys.exit("import %s!%s not found" % (dll, name))


def emit(ims, deps, uses, levers, sigs, forbid, n_all, plod_slot):
    L = []
    w = L.append
    w("// Generated by tools/gen_resolve_manifest.py from the installed DCS binaries; do not edit by hand.")
    w("// Built from (PE stamp, SizeOfImage: log labels and test oracles only, never a permission):")
    for m in MODULES:
        w("//   %-24s 0x%08x 0x%x" % (m, ims[m].stamp, ims[m].size))
    w("// The zone-check anchors carry only their extent, mask offsets and masked hash (forbid.h).")
    w("#pragma once")
    w("")
    w('#include "dep.h"')
    w("")
    w("namespace resolve {")
    w("namespace gen {")
    w("")
    w("enum Module : uint8_t { %s, kModuleCount };" % ", ".join("k" + m.split(".")[0] for m in MODULES))
    w("inline constexpr ModuleDef kModules[] = {")
    for m in MODULES:
        w('    {L"%s", 0x%08xu, 0x%xu},' % (m, ims[m].stamp, ims[m].size))
    w("};")
    w("")
    # Never of a zone-check anchor: those carry only extent, masks and masked hash.
    sig_im = {d["sig"]: ims[MODULES[d["module"]]] for d in deps if d.get("sig") and "kAnchor" not in d["flags"]}
    for name, s in sigs.items():
        if not s["masks"]:  # a fully exact body: no mask array (C++ has no zero-size arrays)
            w("inline constexpr FnSig kSig_%s = {0x%xu, 0x%016xull, nullptr, 0};" % (name, s["len"], s["hash"]))
            continue
        w("inline constexpr Mask kMasks_%s[] = {" % name)
        row = []
        for at, ln, kind, tail in s["masks"]:
            row.append("{0x%x, %d, %d, %d}" % (at, ln, kind, tail))
        for k in range(0, len(row), 6):
            w("    " + ", ".join(row[k:k + 6]) + ",")
        w("};")
        cs, ch = consts(sig_im[name], s) if name in sig_im else ([], 0)
        tail = ""
        if cs:
            w("inline constexpr Const kConsts_%s[] = {%s};" % (name, ", ".join("{0x%x, %d, %d}" % c for c in cs)))
            tail = ", kConsts_%s, %d, 0x%016xull" % (name, len(cs), ch)
        w("inline constexpr FnSig kSig_%s = {0x%xu, 0x%016xull, kMasks_%s, %d%s};" % (
            name, s["len"], s["hash"], name, len(s["masks"]), tail))
    w("")
    w("enum DepId : uint16_t {")
    for i, d in enumerate(deps):
        w("  %s = %d," % (d["enum"], i))
    w("  kDepCount = %d" % len(deps))
    w("};")
    w("inline constexpr Use kUses[] = {")
    for u in uses:
        w("    {%s, 0x%x, %d, %d, %d, %d, %d}," % (deps[u["parent"]]["enum"], u["at"], u["width"], u["tail"],
                                                u["addend"], u["modrmAt"], u["mod"]))
    w("};")
    for d in deps:
        if d.get("allowed"):
            w("inline constexpr uint32_t kAllowed_%s[] = {%s};" % (d["enum"], ", ".join("0x%xu" % a for a in d["allowed"])))
    w("inline constexpr Dep kDeps[] = {")
    for d in deps:
        k = d["kind"]
        e = lambda i: deps[i]["enum"] if i >= 0 else "kNoDep"
        if k == "FunctionByPattern":
            w('    FunctionByPattern("%s", %d, "%s", %d, kSig_%s, %s, 0x%xu),' % (
                d["id"], d["module"], d["pattern"], d["patOffset"], d["sig"], d["flags"], d["hint"]))
        elif k == "FunctionByCall":
            w('    FunctionByCall("%s", %d, %s, 0x%x, %s, %s, 0x%xu),' % (
                d["id"], d["module"], e(d["parent"]), d["at"], "kSig_" + d["sig"] if d["sig"] else "FnSig{}", d["flags"], d["hint"]))
        elif k == "FunctionBySlot":
            w('    FunctionBySlot("%s", %d, %s, %d, %s, %s, 0x%xu),' % (
                d["id"], d["module"], e(d["parent"]), d["at"], "kSig_" + d["sig"] if d["sig"] else "FnSig{}",
                d["flags"], d["hint"]))
        elif k == "FunctionByExport":
            w('    FunctionByExport("%s", %d, "%s", %s, %s, 0x%xu),' % (
                d["id"], d["module"], d["name"], "kSig_" + d["sig"] if d["sig"] else "FnSig{}", d["flags"], d["hint"]))
        elif k == "ExportOf":
            w('    ExportOf("%s", %d, "%s", %s),' % (d["id"], d["module"], d["name"], d["flags"]))
        elif k == "FunctionByHash":
            w('    FunctionByHash("%s", %d, kSig_%s, %s, 0x%xu),' % (d["id"], d["module"], d["sig"], d["flags"], d["hint"]))
        elif k == "VtableByRtti":
            w('    VtableByRtti("%s", %d, "%s", 0x%x, %d, %s, 0x%xu),' % (
                d["id"], d["module"], d["rtti"], d["colOffset"], d["vtLen"], d["flags"], d["hint"]))
        elif k == "CallSiteIn":
            w('    CallSiteIn("%s", %d, %s, "%s", %d, %s, %d, %s, %d, 0x%xu),' % (
                d["id"], d["module"], e(d["parent"]), d["pattern"], d["patOffset"], e(d["callee"]), d["calleeAt"],
                d["flags"], d["minCount"], d["hint"]))
        elif k == "GlobalFrom":
            w('    GlobalFrom("%s", %d, %d, %d, %s, %s, %d, %s, 0x%xu),' % (
                d["id"], d["module"], d["useFirst"], d["useCount"], d["secNeed"], d["secNot"], d["size"], d["flags"],
                d["hint"]))
        elif k == "FieldFrom":
            allowed = d.get("allowed")
            w('    FieldFrom("%s", %d, %d, %d, %s, %d, %s, 0x%xu),' % (
                d["id"], d["module"], d["useFirst"], d["useCount"], "kAllowed_" + d["enum"] if allowed else "nullptr",
                len(allowed) if allowed else 0, d["flags"], d["hint"]))
        elif k == "ImportOf":
            w('    ImportOf("%s", %d, "%s", "%s", %s),' % (d["id"], d["module"], d["dll"], d["name"], d["flags"]))
        else:  # a kind without a row would shift every later DepId off its row
            raise SystemExit("gen_resolve_manifest: no emitter for dependency kind %r (%s)" % (k, d["id"]))
    w("};")
    w("static_assert(sizeof(kDeps) / sizeof(kDeps[0]) == kDepCount, \"one kDeps row per DepId\");")
    w("")
    w("enum LeverId : uint16_t {")
    for i, (enum, _, _) in enumerate(levers):
        w("  kLever%s = %d," % (enum, i))
    w("  kLeverCount = %d" % len(levers))
    w("};")
    for enum, _, ids in levers:
        w("inline constexpr uint16_t kLeverDeps_%s[] = {%s};" % (enum, ", ".join(deps[i]["enum"] for i in ids)))
    w("inline constexpr Lever kLevers[] = {")
    for enum, label, ids in levers:
        w('    {"%s", kLeverDeps_%s, %d},' % (label, enum, len(ids)))
    w("};")
    w("")
    w("// edterrainGraphics41's zone check: hard ranges of the analysed builds, and anchors found by content.")
    w("inline constexpr Zone kEtgHard[] = {%s};" % ", ".join("{0x%x, 0x%x}" % z for z in forbid["hard"]))
    w("inline constexpr uint16_t kEtgAnchors[] = {%s};" % ", ".join(deps[a]["enum"] for a in forbid["anchors"]))
    w("// How many functions have each anchor's signature: the walk shares its code with 12 others.")
    w("inline constexpr uint8_t kEtgAnchorCopies[] = {%s};" % ", ".join(
        str(count_by_sig(ims["edterrainGraphics41.dll"], sigs[deps[a]["sig"]])) for a in forbid["anchors"]))
    w("inline constexpr ForbidDef kForbids[] = {")
    w("    {kedterrainGraphics41, kEtgHard, %d, kEtgAnchors, kEtgAnchorCopies, %d, %s, %s}," % (
        len(forbid["hard"]), len(forbid["anchors"]), deps[forbid["spanFrom"]]["enum"], deps[forbid["spanTo"]]["enum"]))
    w("};")
    w("")
    w("// Facts of the build the manifest was generated from (tests compare the resolution with them).")
    w("constexpr int kAllTrampolinesOnAnalysedBuild = %d;" % n_all)
    w("constexpr int kPeriphLodSlot = %d;" % plod_slot)
    for name, ctype, value in FACTS:
        w("constexpr %s %s = %s;" % (ctype, name, value))
    for line in S45_FACTS:
        w(line)
    for line in W1B_FACTS:
        w(line)
    for line in W2_FACTS:
        w(line)
    for line in WM_FACTS:
        w(line)
    for line in S7A_FACTS:
        w(line)
    for line in S7B_FACTS:
        w(line)
    for line in S7C_FACTS:
        w(line)
    for line in S7D_FACTS:
        w(line)
    w("inline constexpr LeafBytes kLeaves[] = {")
    for enum in W2_LEAVES:
        w("    {%s, kLeaf_%s, static_cast<uint8_t>(sizeof(kLeaf_%s))}," % (enum, enum, enum))
    w("    {kNoDep, nullptr, 0},")
    w("};")
    body = "\n".join(L)
    version = fnv(body.encode())
    w("constexpr uint64_t kVersion = 0x%016xull;" % version)
    w("inline constexpr Manifest kManifest = {kModules, kModuleCount, kDeps, kDepCount, kUses,")
    w("                                       static_cast<uint16_t>(sizeof(kUses) / sizeof(kUses[0])), kLevers,")
    w("                                       kLeverCount, kForbids, 1, kVersion};")
    w("")
    w("}  // namespace gen")
    w("}  // namespace resolve")
    return "\n".join(L) + "\n"


def zone_selftest(built):
    """--zone-selftest: the guard refuses a dependency on the visitor, one on the decoder, a hooked caller of the walk
    (0x72f80, the per-level walk call), a call site inside the walk range, and a hooked function in the wide span only
    the copies of the walk make (0x3b540, refused live on 2026-12-16); it passes the same function read only, a hooked
    one outside and a vtable; it refuses getVehiclePos' import, hooked. The same for fixed addresses in tests and benches."""
    ims, deps, _, _, sigs, forbid = built[:6]
    etg = ims["edterrainGraphics41.dll"]
    M = MODULES.index("edterrainGraphics41.dll")
    cases = [(dict(id="t.visitor", kind="FunctionByHash", module=M, sig=None, flags="0", hint=0x6EAE0), True),
             (dict(id="t.decoder", kind="FunctionByHash", module=M, sig=None, flags="kWrite", hint=0x61050), True),
             (dict(id="t.walkCaller", kind="FunctionByHash", module=M, sig=None, flags="kWrite", hint=0x72F80), True),
             (dict(id="t.walkSite", kind="CallSiteIn", module=M, pattern="E8 ?? ?? ?? ??", patOffset=0, flags="0",
                   hint=0x6EF30), True),
             (dict(id="t.inSpan", kind="FunctionByHash", module=M, sig=None, flags="kWrite", hint=0x3B540), True),
             (dict(id="t.inSpanRead", kind="FunctionByHash", module=M, sig=None, flags="0", hint=0x3B540), False),
             (dict(id="t.outside", kind="FunctionByHash", module=M, sig=None, flags="kWrite", hint=0x9FBF0), False),
             (dict(id="t.import", kind="ImportOf", module=M, dll="edterrain4.dll", name=ED4_VEHICLE_POS, flags="kWrite"), True),
             (dict(id="t.importRead", kind="ImportOf", module=M, dll="edterrain4.dll", name=ED4_VEHICLE_POS, flags="0"), False),
             (dict(id="t.vtable", kind="VtableByRtti", module=M, flags="0", hint=0x6EAE0), False)]
    for d, refused in cases:
        try:
            zone_guard(etg, deps + [d], sigs, forbid)
            got = False
        except SystemExit:
            got = True
        if got != refused:
            sys.exit("zone selftest: %s %s" % (d["id"], "passed the guard" if refused else "was refused"))
    ranges = refused_ranges(etg, deps, sigs, forbid)
    lines = ("dcsmod::Fn<RefFn>(0x3b540)(a);", "x = dcsmod::g_base + 0x3b550;", "y(dcsmod::g_base) + 0x61050;",
             "dcsmod::Fn<bool (*)(void*, int)>(0x3e6a0)", "dcsmod::Fn<VisFn>(0x9fbf0)")
    places = [("line %d" % i, int(m.group(1), 16)) for i, s in enumerate(lines, 1) for m in FIXED_ADDRESS.finditer(s)]
    if len(places) != 5 or len(refused_calls(etg, ranges, places)) != 4:
        sys.exit("zone selftest: fixed addresses: %s" % refused_calls(etg, ranges, places))
    print("zone selftest: %d dependencies and %d fixed addresses ok" % (len(cases), len(places)))


def main():
    built = build(dcs_bin())
    if "--zone-selftest" in sys.argv:
        zone_selftest(built)
        return
    etg = built[0]["edterrainGraphics41.dll"]
    places = fixed_addresses(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    hits = refused_calls(etg, refused_ranges(etg, built[1], built[4], built[5]), places)
    if hits:
        sys.exit("zone check: a test or bench calls into a range the resolver refuses:\n  " + "\n  ".join(hits))
    print("zone check: no hooked dependency and none of %d fixed addresses in a refused range" % len(places))
    text = emit(*built)
    if "--check" in sys.argv:
        old = open(OUT, encoding="utf-8").read() if os.path.exists(OUT) else ""
        if old != text:
            sys.exit("manifest_gen.h is not what the installed binaries give: regenerate it")
        print("manifest_gen.h up to date")
        return
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("wrote", os.path.normpath(OUT))


if __name__ == "__main__":
    main()
