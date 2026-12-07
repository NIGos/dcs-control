"""PDB files for DCS modules from a symbol map, so WPA / xperf / WinDbg / Visual Studio name DCS's functions.

ED ships no PDBs, but every DCS DLL carries a CodeView (RSDS) record: PDB name, GUID and age. A debugger loads any PDB
whose GUID and age match. We make one with Microsoft's own linker, offline:
  1. a COFF object (written here) with one .text section as large as the module's code and one public function
     symbol per map function at the same section offset (name = map name; chained fragments as `name.part`;
     excluded ranges as `<excluded #N>` so samples there are not given to the previous function);
  2. link.exe /DLL /NOENTRY /DEBUG makes a stand-in DLL whose .text also starts at RVA 0x1000, plus its PDB
     (publics stream, section map);
  3. the PDB's GUID and age (PDB info stream, DBI header) are rewritten to the DCS module's RSDS values;
  4. the PDB goes into the symbol store layout <cache>\\<name>.pdb\\<GUID><AGE>\\<name>.pdb: the cache etwcap.ps1
     already puts first in _NT_SYMBOL_PATH (srv*<cache>*https://msdl...), so xperf / WPA find it with no change.
verify() loads the real DCS DLL with the Windows SDK's dbghelp (Debuggers\\x64, the one WPA's family uses) through
that symbol path and checks that addresses resolve to the map's names, and that a wrong GUID does not load.

link.exe: DCSC_LINK, else the newest Visual Studio (Build Tools) MSVC Hostx64\\x64\\link.exe.
"""
from __future__ import annotations

import ctypes
import glob
import os
import shutil
import struct
import subprocess
import tempfile

TEXT_RVA = 0x1000


def find_link() -> str | None:
    env = os.environ.get("DCSC_LINK")
    if env and os.path.isfile(env):
        return env
    pats = [r"C:\Program Files*\Microsoft Visual Studio\*\*\VC\Tools\MSVC\*\bin\Hostx64\x64\link.exe"]
    hits = []
    for p in pats:
        hits += glob.glob(p)

    def ver(p):
        v = p.split("\\MSVC\\")[1].split("\\")[0]
        return tuple(int(x) for x in v.split(".") if x.isdigit())
    return max(hits, key=ver) if hits else None


def find_dbghelp() -> str | None:
    for p in [os.environ.get("DCSC_DBGHELP", ""),
              r"C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\dbghelp.dll"]:
        if p and os.path.isfile(p):
            return p
    return None


# ---------------------------------------------------------------- COFF object
def coff_object(text_size: int, symbols: list[tuple[int, str]]) -> bytes:
    """x64 COFF with one executable .text section of text_size bytes (int3) and external function symbols at the
    given section offsets."""
    nsec = 1
    hdr_size = 20 + 40 * nsec
    raw_ptr = hdr_size
    sym_ptr = raw_ptr + text_size
    strtab = bytearray(b"\0\0\0\0")
    syms = bytearray()
    for off, name in symbols:
        nb = name.encode("utf-8")
        if len(nb) <= 8:
            field = nb.ljust(8, b"\0")
        else:
            field = struct.pack("<II", 0, len(strtab))
            strtab += nb + b"\0"
        syms += field + struct.pack("<IhHBB", off, 1, 0x20, 2, 0)
    struct.pack_into("<I", strtab, 0, len(strtab))
    out = bytearray()
    out += struct.pack("<HHIIIHH", 0x8664, nsec, 0, sym_ptr, len(symbols), 0, 0)
    # IMAGE_SCN_CNT_CODE | ALIGN_16BYTES | MEM_EXECUTE | MEM_READ
    out += struct.pack("<8sIIIIIIHHI", b".text", 0, 0, text_size, raw_ptr, 0, 0, 0, 0, 0x60500020)
    out += b"\xCC" * text_size
    out += syms + strtab
    return bytes(out)


# ---------------------------------------------------------------- MSF / PDB patch
class Msf:
    MAGIC = b"Microsoft C/C++ MSF 7.00\r\n\x1aDS\0\0\0"

    def __init__(self, data: bytearray):
        if data[:32] != self.MAGIC:
            raise ValueError("not an MSF 7.00 PDB")
        self.d = data
        self.bs, _, _, dir_bytes, _, map_addr = struct.unpack_from("<IIIIII", data, 32)
        nblk = -(-dir_bytes // self.bs)
        blocks = struct.unpack_from(f"<{nblk}I", data, map_addr * self.bs)
        dir_ = b"".join(bytes(data[b * self.bs:(b + 1) * self.bs]) for b in blocks)[:dir_bytes]
        n = struct.unpack_from("<I", dir_, 0)[0]
        sizes = list(struct.unpack_from(f"<{n}I", dir_, 4))
        pos = 4 + 4 * n
        self.streams = []
        for s in sizes:
            k = 0 if s == 0xFFFFFFFF else -(-s // self.bs)
            self.streams.append((s, list(struct.unpack_from(f"<{k}I", dir_, pos))))
            pos += 4 * k

    def offset(self, stream: int, off: int) -> int:
        size, blocks = self.streams[stream]
        if off >= size:
            raise ValueError("offset beyond stream")
        return blocks[off // self.bs] * self.bs + off % self.bs

    def read(self, stream, off, n):
        return bytes(self.d[self.offset(stream, off + i)] for i in range(n))

    def write(self, stream, off, b: bytes):
        for i, x in enumerate(b):
            self.d[self.offset(stream, off + i)] = x


def patch_identity(pdb_path: str, guid: bytes, age: int):
    """Set GUID and age of the PDB info stream (1) and the age of the DBI stream (3)."""
    with open(pdb_path, "rb") as f:
        data = bytearray(f.read())
    m = Msf(data)
    m.write(1, 8, struct.pack("<I", age))
    m.write(1, 12, guid)
    if len(m.streams) > 3 and m.streams[3][0] not in (0, 0xFFFFFFFF):
        m.write(3, 8, struct.pack("<I", age))
    with open(pdb_path, "wb") as f:
        f.write(m.d)


def pdb_identity(pdb_path: str) -> tuple[bytes, int, int]:
    with open(pdb_path, "rb") as f:
        m = Msf(bytearray(f.read()))
    return m.read(1, 12, 16), struct.unpack("<I", m.read(1, 8, 4))[0], struct.unpack("<I", m.read(3, 8, 4))[0]


# ---------------------------------------------------------------- symbols of one module map
def pdb_symbols(mod: dict) -> tuple[list[tuple[int, str]], int]:
    """[(rva, unique name)] for functions, fragments and excluded ranges, and the end of the highest one."""
    out = []
    for f in mod["functions"]:
        out.append((int(f["rva"], 16), f["name"]))
        for k, (b, e) in enumerate(f.get("fragments", [])):
            out.append((int(b, 16), f"{f['name']}.part{k + 1}"))
    for k, x in enumerate(e for e in mod["excluded"] if not e.get("data")):
        out.append((int(x["begin"], 16), f"<excluded #{k + 1}>"))
    out.sort()
    seen, uniq, last = set(), [], 0
    for rva, n in out:
        if rva < TEXT_RVA:
            continue
        name = n if n not in seen else f"{n}#{rva:x}"
        seen.add(name)
        uniq.append((rva, name))
    ends = [int(f.get("end", f["rva"]), 16) for f in mod["functions"]] + \
           [int(x["end"], 16) for x in mod["excluded"] if not x.get("data")]
    for f in mod["functions"]:
        for b, e in f.get("fragments", []):
            ends.append(int(e, 16))
    last = max(ends + [TEXT_RVA + 16])
    return uniq, last


def make_pdb(mod: dict, store: str, link: str | None = None, log=print) -> str | None:
    """Build the PDB of one module map into the symbol store; returns its path (None: no CodeView / no code)."""
    cv = mod.get("codeview")
    if not cv or mod.get("packed") or not mod["functions"]:
        return None
    link = link or find_link()
    if not link:
        raise SystemExit("link.exe not found (install VS Build Tools C++ or set DCSC_LINK)")
    syms, end = pdb_symbols(mod)
    stem = os.path.splitext(cv["pdb"])[0]
    with tempfile.TemporaryDirectory(prefix="dcsc-pdbgen-") as tmp:
        obj = os.path.join(tmp, "map.obj")
        with open(obj, "wb") as f:
            f.write(coff_object(end - TEXT_RVA, [(r - TEXT_RVA, n) for r, n in syms]))
        dll = os.path.join(tmp, stem + ".dll")
        pdb = os.path.join(tmp, cv["pdb"])
        cmd = [link, "/NOLOGO", "/DLL", "/NOENTRY", "/NODEFAULTLIB", "/MACHINE:X64", "/DEBUG:FULL",
               "/OPT:NOREF", "/OPT:NOICF", "/INCREMENTAL:NO", "/IGNORE:4070", f"/OUT:{dll}", f"/PDB:{pdb}", obj]
        r = subprocess.run(cmd, capture_output=True, text=True, creationflags=_NO_WINDOW)
        if r.returncode != 0 or not os.path.isfile(pdb):
            raise RuntimeError(f"link.exe failed for {mod['module']}: {r.stdout[-2000:]} {r.stderr[-1000:]}")
        _check_text_rva(dll)
        patch_identity(pdb, bytes.fromhex(cv["guid"]), cv["age"])
        dest_dir = os.path.join(store, cv["pdb"], cv["key"])
        os.makedirs(dest_dir, exist_ok=True)
        dest = os.path.join(dest_dir, cv["pdb"])
        shutil.copyfile(pdb, dest)
    log(f"  {mod['module']}: {len(syms)} symbols -> {dest}")
    return dest


_NO_WINDOW = 0x08000000 if os.name == "nt" else 0


def _check_text_rva(dll):
    with open(dll, "rb") as f:
        d = f.read(4096)
    e = struct.unpack_from("<I", d, 0x3C)[0]
    nsec = struct.unpack_from("<H", d, e + 6)[0]
    opt = struct.unpack_from("<H", d, e + 20)[0]
    sh = e + 24 + opt
    for i in range(nsec):
        name = d[sh + 40 * i: sh + 40 * i + 8].rstrip(b"\0")
        va = struct.unpack_from("<I", d, sh + 40 * i + 12)[0]
        if name == b".text":
            if va != TEXT_RVA:
                raise RuntimeError(f"stand-in .text at {va:#x}, expected {TEXT_RVA:#x}")
            return
    raise RuntimeError("stand-in DLL has no .text")


# ---------------------------------------------------------------- verification through dbghelp
class _SymbolInfoW(ctypes.Structure):
    _fields_ = [("SizeOfStruct", ctypes.c_uint32), ("TypeIndex", ctypes.c_uint32), ("Reserved", ctypes.c_uint64 * 2),
                ("Index", ctypes.c_uint32), ("Size", ctypes.c_uint32), ("ModBase", ctypes.c_uint64),
                ("Flags", ctypes.c_uint32), ("Value", ctypes.c_uint64), ("Address", ctypes.c_uint64),
                ("Register", ctypes.c_uint32), ("Scope", ctypes.c_uint32), ("Tag", ctypes.c_uint32),
                ("NameLen", ctypes.c_uint32), ("MaxNameLen", ctypes.c_uint32), ("Name", ctypes.c_wchar * 1024)]


class DbgHelp:
    """One dbghelp session (a fake process handle) with a symbol search path."""
    _next = [0x5eed0000]

    def __init__(self, search_path: str, dll_path: str | None = None):
        self.dh = ctypes.WinDLL(dll_path or find_dbghelp() or "dbghelp.dll")
        self.h = ctypes.c_void_p(self._next[0])
        self._next[0] += 4
        self.dh.SymSetOptions(0x2 | 0x200 | 0x80000)  # UNDNAME | FAIL_CRITICAL_ERRORS | NO_PROMPTS
        self.dh.SymInitializeW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_bool]
        if not self.dh.SymInitializeW(self.h, search_path, False):
            raise OSError("SymInitializeW failed")
        self.dh.SymLoadModuleExW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_wchar_p,
                                             ctypes.c_uint64, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32]
        self.dh.SymLoadModuleExW.restype = ctypes.c_uint64
        self.dh.SymFromAddrW.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.POINTER(ctypes.c_uint64),
                                         ctypes.POINTER(_SymbolInfoW)]

    def load(self, image_path: str, base: int, size: int) -> bool:
        return bool(self.dh.SymLoadModuleExW(self.h, None, image_path, None, base, size, None, 0))

    def name(self, addr: int) -> tuple[str, int] | None:
        si = _SymbolInfoW()
        si.SizeOfStruct = 88
        si.MaxNameLen = 1024
        disp = ctypes.c_uint64(0)
        if not self.dh.SymFromAddrW(self.h, addr, ctypes.byref(disp), ctypes.byref(si)):
            return None
        return si.Name, disp.value

    def close(self):
        self.dh.SymCleanup(self.h)


def verify(mod: dict, image_path: str, store: str, samples: int = 400) -> dict:
    """Load the real module through srv*<store> and compare dbghelp's names with the map at function starts and
    inside functions. Returns {checked, ok, bad: [...], loaded, negative_control}."""
    base = 0x7FF600000000
    size = int(mod["size_of_image"], 16)
    syms, _ = pdb_symbols(mod)
    want = dict(syms)
    nxt = {syms[i][0]: syms[i + 1][0] for i in range(len(syms) - 1)}
    picks = syms[:: max(1, len(syms) // samples)]
    res = {"checked": 0, "ok": 0, "bad": [], "loaded": False}
    dh = DbgHelp(f"srv*{store}")
    try:
        res["loaded"] = dh.load(image_path, base, size)
        if not res["loaded"]:
            return res
        for rva, name in picks:
            for delta in (0, 1):
                if delta and nxt.get(rva, rva + 2) <= rva + 1:
                    continue  # one-byte range: +1 is the next symbol
                r = dh.name(base + rva + delta)
                res["checked"] += 1
                if r and r[0] == name and r[1] == delta:
                    res["ok"] += 1
                elif len(res["bad"]) < 10:
                    res["bad"].append({"rva": hex(rva + delta), "want": want[rva], "got": r})
    finally:
        dh.close()
    return res


def negative_control(mod: dict, image_path: str, store: str) -> bool:
    """True when dbghelp refuses a PDB whose GUID differs (copy with one GUID byte flipped in a scratch store)."""
    cv = mod["codeview"]
    src = os.path.join(store, cv["pdb"], cv["key"], cv["pdb"])
    with tempfile.TemporaryDirectory(prefix="dcsc-pdbneg-") as tmp:
        d = os.path.join(tmp, cv["pdb"], cv["key"])
        os.makedirs(d)
        dst = os.path.join(d, cv["pdb"])
        shutil.copyfile(src, dst)
        g = bytearray(bytes.fromhex(cv["guid"]))
        g[15] ^= 0xFF
        patch_identity(dst, bytes(g), cv["age"])
        dh = DbgHelp(f"srv*{tmp}")
        try:
            base = 0x7FF700000000
            dh.load(image_path, base, int(mod["size_of_image"], 16))
            subs = [x for x in mod["functions"] if x["source"] == "sub"] or mod["functions"]
            f = subs[len(subs) // 2]
            r = dh.name(base + int(f["rva"], 16))
            return r is None or r[0] != f["name"]
        finally:
            dh.close()
