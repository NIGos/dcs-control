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
DX_SB_VT, DX_SB_UPDATE = 0xB5980, 0x32290    # parallel upload: DX11StructuredBuffer vtable, update (slot 2)
ETG_PLOD_SLOT, ETG_PLOD = 0x14F5B8, 0xA3700  # peripheral LOD scale: the slot and its target
# The zone check (never patched, hooked, timed, cached, skipped or fed: forbid.h). Anchors: the decoder, the walk
# entry, the visitor, the last function of the walk's range.
ETG_HARD = [(0x6E050, 0x72F80), (0x61050, 0x613A3), (0x6EF35, 0x6EF36)]
ETG_ANCHORS = [("zoneDecoder", 0x61050), ("zoneWalk", 0x6E050), ("zoneVisitor", 0x6EAE0), ("zoneWalkLast", 0x726A0)]


def build(bin_dir):
    ims = {m: Image(os.path.join(bin_dir, m)) for m in MODULES}
    vis, gc, dx, etg = (ims[m] for m in MODULES)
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
