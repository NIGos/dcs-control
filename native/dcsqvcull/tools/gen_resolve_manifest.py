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

MODULES = ["Visualizer.dll", "GraphicsCore.dll", "dx11backend.dll", "edterrainGraphics41.dll"]
# OpenXR XrGeneratedDispatchTable indices the levers hook, with the trampoline each is reached through on the
# analysed build (frame_start.h / frame_timeline.h / cockpit_mask.h / cockpit_time.h tables, now test oracles).
XR_SLOTS = [("waitFrame", 33, 0x1E3FD0), ("beginFrame", 34, 0x1E2C1F), ("endFrame", 35, 0x1E324F),
            ("locateViews", 36, 0x1E3B99), ("locateSpace", 18, 0x1E3AF5), ("createReferenceSpace", 15, 0x1E2EA0),
            ("acquireSwapchainImage", 27, 0x1E2AA0), ("waitSwapchainImage", 28, 0x1E404F)]
VIS_GETTER, VIS_STATIC = 0x1F3A20, 0x2F6038  # the analysed build's instance getter and static (oracles)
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
    vis, gc, dx, etg = (ims[m] for m in MODULES)
    deps, uses, levers, sigs = [], [], [], {}

    def dep(**kw):
        deps.append(kw)
        return len(deps) - 1

    def sig_of(im, name, rva):
        s = im.sig(rva)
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
    return ims, deps, uses, levers, sigs, forbid, n_all, slot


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
            w('    FunctionBySlot("%s", %d, %s, %d, kSig_%s, %s, 0x%xu),' % (
                d["id"], d["module"], e(d["parent"]), d["at"], d["sig"], d["flags"], d["hint"]))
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
            w('    FieldFrom("%s", %d, %d, %d, nullptr, 0, %s, 0x%xu),' % (
                d["id"], d["module"], d["useFirst"], d["useCount"], d["flags"], d["hint"]))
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
