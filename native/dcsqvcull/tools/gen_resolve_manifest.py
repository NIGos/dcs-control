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
Needs pefile and capstone (offline only; the payload never runs this).
"""

import os
import struct
import sys

import capstone
import pefile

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

    def masks(self, fn):
        end = self.fns[fn]
        out, last = [], fn
        for ins in self.md.disasm(self.img[fn:end], fn):
            last = ins.address + ins.size
            x = ins.detail if hasattr(ins, "detail") else None
            rip = [op for op in ins.operands if op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP]
            if rip and ins.disp_size == 4:
                target = ins.address + ins.size + rip[0].mem.disp
                if not fn <= target < end:
                    at = ins.address + ins.disp_offset - fn
                    out.append((at, 4, K_RIP, ins.size - ins.disp_offset - 4))
            if ins.group(capstone.CS_GRP_BRANCH_RELATIVE) and ins.imm_size == 4:
                target = ins.operands[0].imm
                if not fn <= target < end:
                    kind = K_CALL if ins.group(capstone.CS_GRP_CALL) else K_JUMP
                    out.append((ins.address + ins.imm_offset - fn, 4, kind, 0))
            del x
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
           "metaShader.dll"]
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
    off, size = (ins.disp_offset, ins.disp_size) if part == "disp" else (ins.imm_offset, ins.imm_size)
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


def unique_by_sig(im, s):
    """The function is the only one in the .pdata index with its extent length and masked hash."""
    n = 0
    for fb, fe in im.fns.items():
        if fe - fb != s["len"]:
            continue
        buf = bytearray(im.img[fb:fe])
        for at, ln, _, _ in s["masks"]:
            buf[at:at + ln] = b"\0" * ln
        n += fnv(buf) == s["hash"]
    return n == 1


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
        if ins.operands[0].type != capstone.x86.X86_OP_MEM or ins.disp_size != 4:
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
    return ims, deps, uses, levers, sigs, forbid, n_all, slot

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
            if m.base == capstone.x86.X86_REG_RIP and ins.disp_size == 4:
                target = ins.address + ins.size + m.disp
                if not fn <= target < end:
                    out.append((ins.address + ins.disp_offset - fn, 4, K_RIP, ins.size - ins.disp_offset - 4))
            elif m.base != 0 and m.index != 0 and m.scale == 4 and fn <= m.disp < end and ins.disp_size == 4:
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
        for op in ins.operands:
            if op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP and ins.disp_size == 4:
                if ins.address + ins.size + op.mem.disp == target:
                    out.append((ins.address + ins.disp_offset - fn, ins.size - ins.disp_offset - 4))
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
    for name, s in sigs.items():
        w("inline constexpr Mask kMasks_%s[] = {" % name)
        row = []
        for at, ln, kind, tail in s["masks"]:
            row.append("{0x%x, %d, %d, %d}" % (at, ln, kind, tail))
        for k in range(0, len(row), 6):
            w("    " + ", ".join(row[k:k + 6]) + ",")
        w("};")
        w("inline constexpr FnSig kSig_%s = {0x%xu, 0x%016xull, kMasks_%s, %d};" % (
            name, s["len"], s["hash"], name, len(s["masks"])))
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
            w('    FunctionByCall("%s", %d, %s, 0x%x, kSig_%s, %s, 0x%xu),' % (
                d["id"], d["module"], e(d["parent"]), d["at"], d["sig"], d["flags"], d["hint"]))
        elif k == "FunctionBySlot":
            w('    FunctionBySlot("%s", %d, %s, %d, %s, %s, 0x%xu),' % (
                d["id"], d["module"], e(d["parent"]), d["at"], "kSig_" + d["sig"] if d["sig"] else "FnSig{}",
                d["flags"], d["hint"]))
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
    w("};")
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
    w("inline constexpr ForbidDef kForbids[] = {")
    w("    {kedterrainGraphics41, kEtgHard, %d, kEtgAnchors, %d, %s, %s}," % (
        len(forbid["hard"]), len(forbid["anchors"]), deps[forbid["spanFrom"]]["enum"], deps[forbid["spanTo"]]["enum"]))
    w("};")
    w("")
    w("// Facts of the build the manifest was generated from (tests compare the resolution with them).")
    w("constexpr int kAllTrampolinesOnAnalysedBuild = %d;" % n_all)
    w("constexpr int kPeriphLodSlot = %d;" % plod_slot)
    for name, ctype, value in FACTS:
        w("constexpr %s %s = %s;" % (ctype, name, value))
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


def main():
    text = emit(*build(dcs_bin()))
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
