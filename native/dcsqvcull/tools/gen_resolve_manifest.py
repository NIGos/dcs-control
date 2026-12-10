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

MODULES = ["Visualizer.dll", "GraphicsCore.dll", "dx11backend.dll", "edterrainGraphics41.dll", "Scene.dll", "edCore.dll"]
# OpenXR XrGeneratedDispatchTable indices the levers hook, with the trampoline each is reached through on the
# analysed build (frame_start.h / frame_timeline.h / cockpit_mask.h / cockpit_time.h tables, now test oracles).
XR_SLOTS = [("waitFrame", 33, 0x1E3FD0), ("beginFrame", 34, 0x1E2C1F), ("endFrame", 35, 0x1E324F),
            ("locateViews", 36, 0x1E3B99), ("locateSpace", 18, 0x1E3AF5), ("createReferenceSpace", 15, 0x1E2EA0),
            ("acquireSwapchainImage", 27, 0x1E2AA0), ("waitSwapchainImage", 28, 0x1E404F)]
VIS_GETTER, VIS_STATIC = 0x1F3A20, 0x2F6038  # the analysed build's instance getter and static (oracles)
GC_PARSE_VT, GC_PARSE = 0xD98D0, 0xA8170     # cascade cache: ShadowMapModule SceneRender vtable, parseShadowMap
DX_SB_VT, DX_SB_UPDATE = 0xB5980, 0x32290    # parallel upload: DX11StructuredBuffer vtable, update (slot 2)
ETG_PLOD_SLOT, ETG_PLOD = 0x14F5B8, 0xA3700  # peripheral LOD scale: the slot and its target
# The zone check (never patched, hooked, timed, cached, skipped or fed: forbid.h). Anchors: the decoder, the walk
# entry, the visitor, the last function of the walk's range.
ETG_HARD = [(0x6E050, 0x72F80), (0x61050, 0x613A3), (0x6EF35, 0x6EF36)]
ETG_ANCHORS = [("zoneDecoder", 0x61050), ("zoneWalk", 0x6E050), ("zoneVisitor", 0x6EAE0), ("zoneWalkLast", 0x726A0)]


def build(bin_dir):
    ims = {m: Image(os.path.join(bin_dir, m)) for m in MODULES}
    vis, gc, dx, etg = (ims[m] for m in MODULES[:4])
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

    # ---- GraphicsCore: cascade cache's parseShadowMap through its SceneRender vtable -------------------------
    name, col = gc.col(GC_PARSE_VT)
    vlen = gc.vtable_len(GC_PARSE_VT)
    d_gvt = dep(id="gc.shadowMapModule.sceneRender", enum="GC_shadowMapSceneRenderVtbl", kind="VtableByRtti", module=1,
                rtti=name, colOffset=col, vtLen=vlen, flags="0", hint=GC_PARSE_VT)
    if gc.ptr_rva(GC_PARSE_VT + 8) != GC_PARSE:
        sys.exit("SceneRender slot 1 is not parseShadowMap")
    p = sig_of(gc, "GC_parseShadowMap", GC_PARSE)
    d_parse = dep(id="gc.parseShadowMap", enum="GC_parseShadowMap", kind="FunctionBySlot", module=1, parent=d_gvt,
                  at=1, sig=p, flags="kWrite", hint=GC_PARSE)
    levers.append(("CascadeCache", "cascade cache", [d_gvt, d_parse]))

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
    build_s45(ims, dep, uses, levers, sigs, sig_of)
    return ims, deps, uses, levers, sigs, forbid, n_all, slot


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
        rip = [op for op in ins.operands if op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP]
        if rip and ins.disp_size == 4:
            target = ins.address + ins.size + rip[0].mem.disp
            if not fn <= target < end:
                out.append((ins.address + ins.disp_offset - fn, 4, K_RIP, ins.size - ins.disp_offset - 4))
        elif ins.disp_size == 4:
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
        if ins.disp_size == 4 and mem and mem[0].mem.base != capstone.x86.X86_REG_RIP and mem[0].mem.index != 0:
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
        if ins.disp_size == 4 or ins.group(capstone.CS_GRP_BRANCH_RELATIVE) or "rip" in ins.op_str:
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
        elif k == "FunctionByExport":
            w('    FunctionByExport("%s", %d, "%s", kSig_%s, %s, 0x%xu),' % (
                d["id"], d["module"], d["name"], d["sig"], d["flags"], d["hint"]))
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
    for line in S45_FACTS:
        w(line)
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
