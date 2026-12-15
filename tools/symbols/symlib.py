"""Per-build symbol map of DCS's rendering modules (no PDBs from ED): extraction from the installed binaries.

Read-only: every module is opened, read into memory and closed (dcs_sig.Image). Nothing is written next to DCS.

What one module map holds (all addresses are RVAs):
  functions   every .pdata function (chained unwind fragments folded into their parent), with the best known name:
              hook (DcsQvCull hook manifest, re-located on this build by dcs_patch_check's signatures) > manual
              (tools\\symbols\\names.json, by signature) > export > RTTI vtable slot (Class::vf<N>) > import thunk
              (j_<dll>!<name>) > sub_<rva>; every other source of a name is kept as an alias
  vtables     every RTTI complete object locator in .rdata: class name, COL offset, base classes, slot targets
  exports / imports, string references per function (RIP-relative LEA into .rdata strings)
  labels      non-function locations our code knows (IAT slots, vtables, instructions, call sites, data)
  excluded    ED's protected-bool decoder and its neighbours (zone check): see protected.json. Their whole function
              ranges (with fragments) carry no name, no strings, no slot or hook data; consumers print "<excluded>".
Packed modules (DCS.exe, .UPX sections, empty .text on disk) get headers, hashes, imports and exports only: they are
never unpacked.
"""
from __future__ import annotations

import bisect
import hashlib
import json
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
SIGTOOLS = os.path.join(REPO, "native", "dcsqvcull", "tools")
sys.path.insert(0, SIGTOOLS)

import dcs_sig  # noqa: E402

FORMAT = 1
DEFAULT_MODULES = [
    "DCS.exe", "Scene.dll", "SceneRenderer.dll", "Visualizer.dll", "NGModel.dll", "ModelDesc.dll",
    "edterrainGraphics41.dll", "dx11backend.dll", "renderer.dll", "metaShader.dll", "GraphicsCore.dll",
    "GraphicsVista.dll", "Effects.dll", "Effects2.dll", "PostEffects.dll", "edCore.dll", "animator.dll",
]
PROTECTED_FILE = os.path.join(HERE, "protected.json")
NAMES_FILE = os.path.join(HERE, "names.json")
MANIFEST_FILE = os.path.join(SIGTOOLS, "hooks_manifest.json")
EXCLUDED = "<excluded>"
SMALL = 0x80  # bytes: a wrapper small enough to be a callback shim
RANK = {"hook": 0, "manual": 1, "export": 2, "vtable": 3, "thunk": 4, "sub": 9}


def hx(v):
    return None if v is None else f"0x{v:x}"


def ival(v):
    return None if v is None else (v if isinstance(v, int) else int(v, 16))


# ---------------------------------------------------------------- undecoration (dbghelp on Windows, else raw)
_undn = None


def undecorate(name: str, name_only: bool = True) -> str:
    """MSVC undecoration through dbghelp's UnDecorateSymbolName; the input unchanged when unavailable/failing."""
    global _undn
    if _undn is None:
        try:
            import ctypes
            f = ctypes.windll.dbghelp.UnDecorateSymbolName
            f.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_uint32]
            f.restype = ctypes.c_uint32
            buf = ctypes.create_string_buffer(4096)

            def u(s, flags):
                n = f(s.encode("latin-1"), buf, 4096, flags)
                return buf.value.decode("latin-1") if n else None
            _undn = u
        except (ImportError, AttributeError, OSError):
            _undn = False
    if not _undn or not name.startswith("?"):
        return name
    r = _undn(name, 0x1000 if name_only else 0)  # UNDNAME_NAME_ONLY
    return r or name


def rtti_class(td_name: str) -> str:
    """'.?AVFoo@ns@@' -> 'ns::Foo' (templates and lambdas through dbghelp; raw name when that fails)."""
    if not td_name.startswith(".?A"):
        return td_name
    global _undn
    undecorate("?x@@YAXXZ")  # loads dbghelp
    r = _undn(td_name[1:], 0x2800) if _undn else None  # UNDNAME_TYPE_ONLY | UNDNAME_32_BIT_DECODE
    if r and r != td_name[1:]:
        for p in ("class ", "struct ", "union ", "enum "):
            r = r.replace(p, "")
        return r.replace(" __ptr64", "").strip()
    m = re.fullmatch(r"\.\?A[VU]([A-Za-z_0-9@]+?)@@", td_name)
    if m:
        return "::".join(reversed(m.group(1).split("@")))
    return td_name


def short(name: str, limit: int = 240) -> str:
    return name if len(name) <= limit else name[:limit - 12] + "..." + hashlib.sha1(name.encode()).hexdigest()[:8]


# ---------------------------------------------------------------- file identity
def file_identity(path: str) -> dict:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return {"sha256": h.hexdigest(), "bytes": os.path.getsize(path)}


def codeview(im) -> dict | None:
    """RSDS record (pdb name, GUID bytes, age) from the debug directory."""
    e = im.u32(0x3C)
    opt = e + 24
    dd = opt + 112 + 6 * 8  # IMAGE_DIRECTORY_ENTRY_DEBUG
    rva, size = im.u32(dd), im.u32(dd + 4)
    for i in range(size // 28 if rva else 0):
        d = rva + 28 * i
        typ, raw_rva = im.u32(d + 12), im.u32(d + 20)
        if typ == 2 and raw_rva and im.read(raw_rva, 4) == b"RSDS":
            guid = bytes(im.read(raw_rva + 4, 16))
            age = im.u32(raw_rva + 20)
            name = im.cstr(raw_rva + 24, 1024)
            d1, d2, d3 = struct.unpack_from("<IHH", guid)
            key = f"{d1:08X}{d2:04X}{d3:04X}{guid[8:].hex().upper()}{age:X}"
            return {"pdb": name.replace("\\", "/").rsplit("/", 1)[-1], "guid": guid.hex(), "age": age, "key": key}
    return None


def dcs_version(bin_dir: str) -> str:
    """FileVersion of DCS.exe in bin_dir (e.g. 2.9.32.30490), else 'unknown'."""
    try:
        import pefile
        pe = pefile.PE(os.path.join(bin_dir, "DCS.exe"), fast_load=True)
        pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_RESOURCE"]])
        for fi in getattr(pe, "FileInfo", None) or []:
            for e in fi:
                for st in getattr(e, "StringTable", []):
                    v = st.entries.get(b"FileVersion")
                    if v:
                        pe.close()
                        return v.decode("ascii", "replace").strip()
        pe.close()
    except Exception:  # noqa: BLE001 - version is informational
        pass
    return "unknown"


def is_packed(im) -> bool:
    names = [s[0] for s in im.sections]
    if any(n.upper().startswith(".UPX") for n in names):
        return True
    text = im.section(".text")
    return bool(text) and not any(im.mem[text[0]:min(text[1], text[0] + 0x4000)])


# ---------------------------------------------------------------- functions (.pdata with chained fragments)
def functions(im) -> tuple[list[tuple[int, int]], dict[int, int]]:
    """(roots [(begin, end)], fragment begin -> root begin). A chained unwind entry (UNW_FLAG_CHAININFO) is a part of
    its parent function (hot/cold split, funclet); its root is the first entry of the chain."""
    e = im.u32(0x3C)
    dd = e + 24 + 112 + 3 * 8
    rva, size = im.u32(dd), im.u32(dd + 4)
    ents = []
    for i in range(size // 12):
        b, en, u = struct.unpack_from("<III", im.mem, rva + 12 * i)
        if b and en > b:
            ents.append((b, en, u))
    parent = {}
    for b, en, u in ents:
        if u & 1:  # indirect: unwind field points at another RUNTIME_FUNCTION
            parent[b] = im.u32(u & ~1)
            continue
        if u + 4 > im.size:
            continue
        flags = im.mem[u] >> 3
        if flags & 4:
            cnt = im.mem[u + 2]
            off = u + 4 + 2 * ((cnt + 1) & ~1)
            if off + 12 <= im.size:
                parent[b] = im.u32(off)

    def root(b):
        seen = 0
        while b in parent and seen < 64:
            b, seen = parent[b], seen + 1
        return b
    roots, frag = {}, {}
    for b, en, u in ents:
        r = root(b)
        if r == b:
            roots[b] = en
        else:
            frag[b] = r
    for b, en, u in ents:  # fragments whose root has no own entry become roots
        if b in frag and frag[b] not in roots:
            roots.setdefault(b, en)
            del frag[b]
    return sorted(roots.items()), frag


# ---------------------------------------------------------------- RTTI
def rtti_vtables(im) -> list[dict]:
    """Every vtable with an RTTI complete object locator in .rdata."""
    import numpy as np
    sec = im.section(".rdata")
    if not sec:
        return []
    a, b = sec
    b -= (b - a) % 8
    u4 = np.frombuffer(im.mem[a:b], dtype="<u4")
    idx = np.nonzero(u4[:-6] == 1)[0]
    pos = a + 4 * idx
    cols = pos[u4[idx + 5] == pos].astype(np.int64)
    if not len(cols):
        return []
    u8 = np.frombuffer(im.mem[a:b], dtype="<u8").astype(np.int64)
    rel = u8 - im.base
    hit = np.nonzero(np.isin(rel, cols))[0]
    col_ptr_pos = set(int(a + 8 * i) for i in hit)
    out = []
    for i in hit:
        col = int(rel[i])
        vt = int(a + 8 * i + 8)
        td = im.u32(col + 12)
        if not 0 < td < im.size:
            continue
        name = im.cstr(td + 16, 4096)
        if not name.startswith(".?A"):
            continue
        slots = []
        while len(slots) < 4096:
            p = vt + 8 * len(slots)
            if p in col_ptr_pos or p + 8 > im.size:
                break
            t = im.ptr_rva(p)
            if t is None or not im.in_code(t):
                break
            slots.append(t)
        bases = []
        chd = im.u32(col + 16)
        if 0 < chd < im.size:
            n, arr = im.u32(chd + 8), im.u32(chd + 12)
            if 0 < arr < im.size and n < 256:
                for k in range(1, n):
                    bcd = im.u32(arr + 4 * k)
                    if 0 < bcd < im.size:
                        btd = im.u32(bcd)
                        if 0 < btd < im.size:
                            bases.append(rtti_class(im.cstr(btd + 16, 4096)))
        out.append({"rva": vt, "col": col, "offset": im.u32(col + 4), "rtti": name, "class": rtti_class(name),
                    "bases": bases, "slots": slots})
    out.sort(key=lambda v: v["rva"])
    return out


# ---------------------------------------------------------------- strings and their references
STR_RX = re.compile(rb"[\x20-\x7e\t\r\n]{4,}\x00")


def strings(im) -> dict[int, str]:
    out = {}
    for name in (".rdata",):
        sec = im.section(name)
        if not sec:
            continue
        a, b = sec
        for m in STR_RX.finditer(im.mem, a, b):
            if m.start() == a or im.mem[m.start() - 1] == 0:
                out[m.start()] = m.group()[:-1].decode("latin-1")
    return out


def lea_refs(im, targets) -> list[tuple[int, int]]:
    """[(instruction rva, target)] of `lea r64, [rip+disp32]` (REX.W 8D /r, mod 00 rm 101) hitting `targets`."""
    import numpy as np
    tg = np.array(sorted(targets), dtype=np.int64)
    out = []
    for a, b in im.code:
        buf = np.frombuffer(im.mem[a:b], dtype=np.uint8)
        if len(buf) < 8:
            continue
        p = np.nonzero((buf[1:-6] == 0x8D) & ((buf[2:-5] & 0xC7) == 0x05) &
                       ((buf[:-7] & 0xFA) == 0x48))[0]  # REX 48/49/4C/4D
        if not len(p):
            continue
        d = p + 3
        disp = (buf[d].astype(np.int64) | (buf[d + 1].astype(np.int64) << 8) |
                (buf[d + 2].astype(np.int64) << 16) | (buf[d + 3].astype(np.int64) << 24))
        disp = np.where(disp >= 1 << 31, disp - (1 << 32), disp)
        t = a + d + 4 + disp
        ok = np.isin(t, tg)
        out += list(zip((a + p[ok]).tolist(), t[ok].tolist()))
    return out


def rel32_sites(im, opcodes=(0xE8, 0xE9)) -> list[tuple[int, int]]:
    """[(site, target)] of every byte-level call/jmp rel32 candidate landing in code (unverified)."""
    import numpy as np
    out = []
    for a, b in im.code:
        buf = np.frombuffer(im.mem[a:b], dtype=np.uint8)
        if len(buf) < 6:
            continue
        p = np.nonzero(np.isin(buf[:-5], opcodes))[0]
        d = (buf[p + 1].astype(np.int64) | (buf[p + 2].astype(np.int64) << 8) |
             (buf[p + 3].astype(np.int64) << 16) | (buf[p + 4].astype(np.int64) << 24))
        d = np.where(d >= 1 << 31, d - (1 << 32), d)
        t = a + p + 5 + d
        ok = (t >= a) & (t < b)
        out += list(zip((a + p[ok]).tolist(), t[ok].tolist()))
    return out


# ---------------------------------------------------------------- exclusions (protected.json)
def load_protected(path=PROTECTED_FILE) -> dict:
    with open(path, encoding="utf-8") as f:
        return json.load(f)


class Funcs:
    """Lookup over root functions and fragments."""

    def __init__(self, roots, frag, im):
        self.roots = dict(roots)
        self.frag = frag
        self.frag_end = {}
        for b in frag:
            fn = im.func_of(b)
            if fn:
                self.frag_end[b] = fn[1]
        ranges = [(b, e, b) for b, e in roots] + [(b, self.frag_end.get(b, b + 1), r) for b, r in frag.items()]
        ranges.sort()
        self.ranges = ranges
        self.starts = [r[0] for r in ranges]

    def root_of(self, rva):
        i = bisect.bisect_right(self.starts, rva) - 1
        if i >= 0 and self.ranges[i][0] <= rva < self.ranges[i][1]:
            return self.ranges[i][2]
        return None

    def parts(self, root):
        out = [(root, self.roots[root])] if root in self.roots else []
        out += [(b, self.frag_end.get(b, b + 1)) for b, r in self.frag.items() if r == root]
        return sorted(out)


def find_table(im, values) -> list[tuple[int, int]]:
    """[(rva, byte length)] of the integer table `values` in .rdata, as u8/u16/u32/u64."""
    out = []
    sec = im.section(".rdata") or (0, im.size)
    for fmt, w in (("<Q", 8), ("<I", 4), ("<H", 2), ("<B", 1)):
        pat = b"".join(struct.pack(fmt, v) for v in values)
        pos = sec[0]
        while True:
            pos = im.mem.find(pat, pos, sec[1])
            if pos < 0:
                break
            out.append((pos, len(pat)))
            pos += 1
    return out


def known_builds(prot: dict, module: str) -> list:
    """The known_sites entries of a module, one per DCS build (a single entry may be written without the list)."""
    ks = prot.get("known_sites", {}).get(module) or []
    return [ks] if isinstance(ks, dict) else ks


def exclusions(im, fns: Funcs, prot: dict) -> dict:
    """Protected ranges of one module: {roots: set, ranges: [(b, e)], data: [(b, e)], why: {root: reason}}.

    Mechanical rule, the same on every build (no analysis of the code inside):
      core     functions with a RIP-relative reference into the protected-bool prime table, or holding the
               mt19937_64 twist constant;
      callers  functions with a direct call/jmp to a core function;
      callees  direct (non-import-thunk) call/jmp targets inside core functions;
      sites    on a build listed under known_sites (module timestamp), the functions containing those RVAs.
    Each root is excluded with all its chained fragments."""
    why = {}
    data = []
    for rva, n in find_table(im, prot["prime_table"]):
        data.append((rva, rva + n))
    core = set()
    if data:
        lo = min(a for a, _ in data)
        hi = max(b for _, b in data)
        for site, t in lea_refs(im, range(lo, hi)) + _rip_any(im, lo, hi):
            r = fns.root_of(site)
            if r is not None:
                core.add(r); why[r] = "prime-table reference"
    const = struct.pack("<Q", int(prot["mt19937_64_constant"], 16))
    for a, b in im.code:
        pos = a
        while True:
            pos = im.mem.find(const, pos, b)
            if pos < 0:
                break
            r = fns.root_of(pos)
            if r is not None:
                core.add(r); why.setdefault(r, "mt19937_64 constant")
            pos += 1
    roots = set(core)
    if core:
        sites = rel32_sites(im)
        callers = set()
        for site, t in sites:
            tr = fns.root_of(t)
            sr = fns.root_of(site)
            if sr is None:
                continue
            if t in core and sr not in roots and _is_branch_at(im, site, t):
                roots.add(sr); callers.add(sr); why.setdefault(sr, "calls a protected function")
            elif sr in core and tr is not None and tr not in roots and t == tr and im.import_thunk(t) is None \
                    and _is_branch_at(im, site, t):
                roots.add(tr); why.setdefault(tr, "called by a protected function")
        # small wrappers (callbacks) around a caller: second hop, only functions of at most SMALL bytes
        for site, t in sites:
            sr = fns.root_of(site)
            if sr is None or sr in roots or t not in callers or fns.roots.get(sr, sr) - sr > SMALL:
                continue
            if _is_branch_at(im, site, t):
                roots.add(sr); why.setdefault(sr, "small wrapper of a caller")
    for ks in known_builds(prot, im.name):
        if int(ks["timestamp"], 16) != im.timestamp:
            continue
        for s in ks["sites"] + ks.get("neighbours", []):  # neighbours: not found by the rule, kept out by hand
            r = fns.root_of(int(s, 16))
            if r is not None:
                roots.add(r); why.setdefault(r, "known site")
    ranges = sorted(p for r in roots for p in fns.parts(r))
    return {"roots": roots, "ranges": ranges, "data": data, "why": why}


def _rip_any(im, lo, hi):
    """Non-LEA RIP-relative references into [lo, hi) (mov/movzx/cmp ... [rip+x]), confirmed by disassembly."""
    import numpy as np
    out = []
    for a, b in im.code:
        buf = np.frombuffer(im.mem[a:b], dtype=np.uint8)
        if len(buf) < 8:
            continue
        v = (buf[:-3].astype(np.int64) | (buf[1:-2].astype(np.int64) << 8) |
             (buf[2:-1].astype(np.int64) << 16) | (buf[3:].astype(np.int64) << 24))
        v = np.where(v >= 1 << 31, v - (1 << 32), v)
        pos = np.arange(len(v), dtype=np.int64) + a
        for extra in (0, 1, 2, 4):
            t = pos + 4 + extra + v
            for i in np.nonzero((t >= lo) & (t < hi))[0]:
                d = int(pos[i])
                for k in range(2, 9):
                    insn = im.insn_at(d - k)
                    if insn and insn.disp_offset == k and (im.rip_target(insn) or -1) in range(lo, hi):
                        out.append((insn.address, im.rip_target(insn)))
                        break
    return out


def _is_branch_at(im, site, target):
    insn = im.insn_at(site)
    return insn is not None and insn.mnemonic in ("call", "jmp") and insn.size == 5 and im.rip_target(insn) == target


def in_ranges(rva, ranges):
    i = bisect.bisect_right(ranges, (rva, float("inf"))) - 1
    return i >= 0 and ranges[i][0] <= rva < ranges[i][1]


# ---------------------------------------------------------------- hooks (DcsQvCull manifest, re-located)
def hook_names(bin_dir: str, images: dict, manifest_path=MANIFEST_FILE) -> tuple[list[dict], dict]:
    """Locations of the hook manifest on the build in bin_dir (dcs_patch_check signatures): [{id, module, kind, rva,
    status, how, used_by, rtti, slot, vtable}], and {status: count}."""
    import dcs_patch_check
    with open(manifest_path, encoding="utf-8") as f:
        m = json.load(f)
    ck = dcs_patch_check.Checker(m, bin_dir, {})
    for k, v in images.items():
        ck.images[k] = v
    res = ck.run()
    by_id = {e["id"]: e for e in m["entries"]}
    out, counts = [], {}
    for id_, r in res.items():
        counts[r["status"]] = counts.get(r["status"], 0) + 1
        if r["status"] not in ("unchanged", "moved", "changed") or r["new"] is None or r["module"] not in images:
            continue
        e = by_id[id_]
        vt = by_id.get(e.get("vtable")) if e.get("vtable") else None
        out.append({"id": id_, "module": r["module"], "kind": r["kind"], "rva": r["new"], "status": r["status"],
                    "how": r["how"], "used_by": e.get("used_by", ""), "slot": e.get("slot"),
                    "rtti": (vt or e).get("rtti_full") or (vt or e).get("rtti"), "export": e.get("export"),
                    "import": e.get("import")})
    return out, counts


def hook_display(h) -> str:
    parts = h["id"].split(".")[1:]
    if h.get("export") and h["kind"] in ("export", "function", "vtable_slot"):
        return undecorate(h["export"])
    if h.get("rtti") and h["kind"] in ("vtable_slot", "vtable") and h["rtti"].startswith(".?A"):
        cls = rtti_class(h["rtti"])
        if "<lambda" not in cls and len(cls) < 120:
            return cls + ("::" + parts[-1] if h["kind"] == "vtable_slot" else "::`vftable'")
    return "::".join(parts)


# ---------------------------------------------------------------- manual names (names.json)
def load_names(path=NAMES_FILE) -> list[dict]:
    if not os.path.isfile(path):
        return []
    with open(path, encoding="utf-8") as f:
        return json.load(f).get("names", [])


def locate_manual(im, n: dict) -> tuple[int | None, str]:
    """A names.json entry on this image: recorded RVA when the build matches and the pattern holds there, else the
    unique pattern match, else the RTTI vtable slot anchor."""
    sig = n.get("signature") or {}
    rva = ival(n.get("rva"))
    if rva is not None and n.get("timestamp") and int(n["timestamp"], 16) == im.timestamp:
        return rva, "recorded RVA (same build)"
    if sig.get("pattern"):
        hits = im.resolve_signature(sig)
        if len(hits) == 1:
            return hits[0], "pattern"
        if len(hits) > 1:
            return None, f"ambiguous pattern ({len(hits)})"
    if n.get("vtable_rtti"):
        hits = [h for h in im.vtables_for_rtti_normalized(n["vtable_rtti"]) if h["offset"] == n.get("col_offset", 0)]
        if len(hits) == 1:
            t = im.slot(hits[0]["vtable"], n["slot"])
            if t is not None:
                return t, "RTTI vtable slot"
    return None, "lost"


# ---------------------------------------------------------------- body fingerprint
def body_hash(im, b, e, limit=1 << 16) -> str:
    """FNV-1a 64 of the function bytes with relocatable parts masked (branch displacements, RIP-relative operands,
    relocated bytes, switch-table RVAs): equal across builds when the code itself did not change."""
    h = 0xcbf29ce484222325
    pos = b
    e = min(e, b + limit)
    for insn in im.insns(b, e):
        if insn.address != pos:
            break
        for byte, keep in zip(insn.bytes, im.insn_mask(insn)):
            h ^= byte if keep else 0xAA
            h = (h * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
        pos += insn.size
    return f"{h:016x}"


# ---------------------------------------------------------------- one module
def build_module(im, path, prot, hooks, manual, want_hash=True, strings_per_func=16) -> dict:
    ident = file_identity(path)
    mod = {"module": im.name, "sha256": ident["sha256"], "bytes": ident["bytes"], "timestamp": hx(im.timestamp),
           "size_of_image": hx(im.size), "image_base": hx(im.base), "codeview": codeview(im),
           "sections": [{"name": n, "rva": hx(va), "size": hx(vs)} for (n, va, vs, ch) in im.sections],
           "packed": is_packed(im), "exports": {k: hx(v) for k, v in sorted(im.exports.items(), key=lambda x: x[1])},
           "imports": sorted({f"{d}!{n}": hx(s) for (d, n), s in im.imports.items()}.items()),
           "functions": [], "vtables": [], "labels": [], "excluded": [], "strings": {}, "counts": {}}
    mod["imports"] = dict(mod["imports"])
    if mod["packed"]:
        mod["note"] = "packed on disk (encrypted .text): headers, hashes, imports and exports only; never unpacked"
        mod["counts"] = {"exports": len(im.exports), "imports": len(im.imports)}
        return mod
    roots, frag = functions(im)
    fns = Funcs(roots, frag, im)
    ex = exclusions(im, fns, prot)
    vts = rtti_vtables(im)
    # leaf functions (no unwind data) that a vtable slot, an export or a hook points at
    starts = {t for v in vts for t in v["slots"]} | {v for v in im.exports.values() if im.in_code(v)} |              {h["rva"] for h in hooks if h["module"] == im.name and h["kind"] in ("function", "vtable_slot", "export")}
    leaves = sorted(t for t in starts if fns.root_of(t) is None and im.in_code(t))
    if leaves:
        nxt = sorted([b for b, _ in roots] + list(frag) + leaves)
        add_roots = []
        for t in leaves:
            b, e = im.extent(t)
            i = bisect.bisect_right(nxt, t)
            if i < len(nxt):
                e = min(e, nxt[i])
            add_roots.append((t, max(e, t + 1)))
        roots = sorted(roots + add_roots)
        fns = Funcs(roots, frag, im)
    xr = ex["ranges"]
    mod["excluded"] = [{"begin": hx(b), "end": hx(e)} for b, e in xr] + \
                      [{"begin": hx(b), "end": hx(e), "data": True} for b, e in ex["data"]]

    def excluded(rva):
        return in_ranges(rva, xr) or in_ranges(rva, ex["data"])

    names = {}  # root -> [(rank, name, source, extra)]

    def add(rva, name, source, extra=None, key=None):
        r = fns.root_of(rva)
        if r is None or r != rva or excluded(rva):
            return False
        names.setdefault(r, []).append((RANK[source], name, source, extra or {}))
        if key:
            keys.setdefault(r, []).append(key)
        return True
    keys = {}

    labels = []
    for h in hooks:
        if h["module"] != im.name or excluded(h["rva"]) or h["kind"] == "code_hash":
            continue
        disp = hook_display(h)
        extra = {"hook": h["id"], "used_by": h["used_by"], "status": h["status"]}
        if h["kind"] in ("vtable_slot", "function") and add(h["rva"], disp, "hook", extra, "hook:" + h["id"]):
            continue
        if h["kind"] == "export" and fns.root_of(h["rva"]) == h["rva"] and add(h["rva"], disp, "hook", extra, "hook:" + h["id"]):
            continue
        labels.append({"rva": hx(h["rva"]), "name": disp, "kind": h["kind"], "source": "hook", **extra})
    for n in manual:
        if n["module"] != im.name:
            continue
        rva, how = locate_manual(im, n)
        if rva is None or excluded(rva):
            continue
        extra = {"how": how, "note": n.get("note", "")}
        if not add(rva, n["name"], "manual", extra, "manual:" + n["name"]):
            labels.append({"rva": hx(rva), "name": n["name"], "kind": n.get("kind", "label"), "source": "manual",
                           **extra})
    for k, v in im.exports.items():
        if excluded(v):
            continue
        if not add(v, undecorate(k), "export", {"mangled": k}, "export:" + k):
            if not im.in_code(v):
                labels.append({"rva": hx(v), "name": undecorate(k), "kind": "export_data", "source": "export",
                               "mangled": k})
    for v in vts:
        if excluded(v["rva"]):
            continue
        cls = short(v["class"], 200)
        vkey = f"{dcs_sig.normalize_rtti(v['rtti'])}@{v['offset']}"
        tag = f"{cls}::`vftable'" + (f"{{for +{v['offset']:#x}}}" if v["offset"] else "")
        slots = []
        for i, t in enumerate(v["slots"]):
            if excluded(t):
                slots.append(None)
                continue
            slots.append(hx(t))
            add(t, f"{cls}::vf{i}" + (f"[+{v['offset']:#x}]" if v["offset"] else ""), "vtable",
                {"vtable": hx(v["rva"]), "slot": i}, f"vt:{vkey}#{i}")
        mod["vtables"].append({"rva": hx(v["rva"]), "name": tag, "rtti": v["rtti"], "class": v["class"],
                               "col_offset": v["offset"], "key": vkey, "bases": v["bases"], "slots": slots})
    for b, e in roots:
        th = im.import_thunk(b) if e - b <= 8 else None
        if th:
            add(b, f"j_{th[0]}!{undecorate(th[1])}", "thunk", None, f"thunk:{th[0]}!{th[1]}")
    # strings
    strs = strings(im)
    per = {}
    for site, t in lea_refs(im, strs.keys()):
        r = fns.root_of(site)
        if r is None or excluded(site) or excluded(t):
            continue
        lst = per.setdefault(r, [])
        if t not in lst:
            lst.append(t)
    used = set()
    for b, e in roots:
        if excluded(b):
            continue
        cand = sorted(names.get(b, []), key=lambda x: (x[0], len(x[1])))
        if cand:
            best = cand[0]
            f = {"rva": hx(b), "end": hx(e), "name": best[1], "source": best[2], **best[3]}
            al = [c[1] for c in cand[1:]]
            if al:
                f["aliases"] = al[:32]
                f["alias_count"] = len(al)
        else:
            f = {"rva": hx(b), "end": hx(e), "name": f"sub_{b:x}", "source": "sub"}
        fr = [(fb, fe) for fb, fe in fns.parts(b) if fb != b]
        if fr:
            f["fragments"] = [[hx(fb), hx(fe)] for fb, fe in fr]
        s = per.get(b, [])
        if s:
            f["strings"] = [hx(t) for t in s[:strings_per_func]]
            used.update(s[:strings_per_func])
        if keys.get(b):
            f["keys"] = sorted(set(keys[b]))
        if want_hash:
            f["body"] = body_hash(im, b, e)
        mod["functions"].append(f)
    mod["strings"] = {hx(t): strs[t][:200] for t in sorted(used)}
    mod["labels"] = sorted(labels, key=lambda x: ival(x["rva"]))
    c = {}
    for f in mod["functions"]:
        c[f["source"]] = c.get(f["source"], 0) + 1
    mod["counts"] = {"functions": len(mod["functions"]), "by_source": c, "vtables": len(mod["vtables"]),
                     "vtable_slots": sum(len(v["slots"]) for v in mod["vtables"]),
                     "exports": len(im.exports), "imports": len(im.imports), "labels": len(mod["labels"]),
                     "functions_with_strings": sum(1 for f in mod["functions"] if f.get("strings")),
                     "strings": len(mod["strings"]), "excluded_functions": len(ex["roots"]),
                     "excluded_ranges": len(xr) + len(ex["data"])}
    return mod


def best_named(f):
    return f["source"] in ("hook", "manual", "export", "vtable")


# ---------------------------------------------------------------- one build
def build(bin_dir: str, modules=None, want_hash=True, log=print) -> dict:
    modules = modules or DEFAULT_MODULES
    prot = load_protected()
    manual = load_names()
    images, paths = {}, {}
    for m in modules:
        p = os.path.join(bin_dir, m)
        if not os.path.isfile(p):
            log(f"  {m}: not found, skipped")
            continue
        images[m] = dcs_sig.Image(p)
        paths[m] = p
    hooks, hook_counts = hook_names(bin_dir, {k: v for k, v in images.items() if not is_packed(v)})
    out = {"format": FORMAT, "dcs_version": dcs_version(bin_dir), "tool": "tools/symbols/symmap.py",
           "protected_rule": prot["rule"], "hook_manifest_status": hook_counts, "modules": {}}
    for m, im in images.items():
        mod = build_module(im, paths[m], prot, hooks, manual, want_hash)
        out["modules"][m] = mod
        log(f"  {m}: {json.dumps(mod['counts'])}")
    out["build_key"] = build_key(out)
    return out


def build_key(m: dict) -> str:
    h = hashlib.sha256()
    for name in sorted(m["modules"]):
        h.update(name.lower().encode() + m["modules"][name]["sha256"].encode())
    return f"{m['dcs_version']}-{h.hexdigest()[:8]}"
