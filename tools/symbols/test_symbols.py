"""Tests for tools\\symbols: synthetic (no ED data) plus, when DCS is installed and not running, read-only checks on
the installed build. Usage: py -3 tools\\symbols\\test_symbols.py [--no-dcs]"""
import copy
import json
import os
import shutil
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import pdbgen  # noqa: E402
import symlib  # noqa: E402
import symload  # noqa: E402
import symmap  # noqa: E402

RES = [0, 0]


def check(name, ok, detail=""):
    RES[0 if ok else 1] += 1
    print(("PASS " if ok else "FAIL ") + name + ("" if ok or not detail else f"\n     {str(detail)[:600]}"))


# ---------------------------------------------------------------- synthetic
def fake_module(funcs, vtables=(), excluded=(), labels=(), name="Fake.dll", sha="00"):
    return {"module": name, "sha256": sha, "timestamp": "0x1", "size_of_image": "0x10000", "packed": False,
            "functions": [dict(f) for f in funcs], "vtables": list(vtables), "excluded": list(excluded),
            "labels": list(labels), "strings": {}, "exports": {}, "imports": {}}


def t_rtti_names():
    if os.name != "nt":
        return
    check("rtti_class: plain class", symlib.rtti_class(".?AVModelMaterialMT@model@@") == "model::ModelMaterialMT")
    t = symlib.rtti_class(".?AV?$SceneBase@UObjectCollections@A@@ULightCollections@2@@Graphics@@")
    check("rtti_class: template", t == "Graphics::SceneBase<A::ObjectCollections,A::LightCollections>", t)
    check("undecorate: export", symlib.undecorate("?quick_get_memory@@YAPEAX_K@Z") == "quick_get_memory")


def t_symload():
    d = tempfile.mkdtemp()
    try:
        mod = fake_module(
            [{"rva": "0x1000", "end": "0x1100", "name": "A::f", "source": "vtable", "fragments": [["0x5000", "0x5010"]]},
             {"rva": "0x1100", "end": "0x1180", "name": "sub_1100", "source": "sub"}],
            vtables=[{"rva": "0x8000", "name": "A::`vftable'", "slots": ["0x1000"]}],
            excluded=[{"begin": "0x2000", "end": "0x2100"}],
            labels=[{"rva": "0x9000", "name": "A::iat", "source": "hook", "kind": "iat_import"}])
        os.makedirs(os.path.join(d, "dcs", "k"))
        symmap.write_tsv(mod, os.path.join(d, "dcs", "k", "Fake.dll.tsv"), "k")
        with open(os.path.join(d, "dcs", "index.json"), "w") as f:
            json.dump({"builds": {"k": {"created": "1", "modules": {"Fake.dll": {"timestamp": "0x1",
                                                                              "tsv": "Fake.dll.tsv"}}}}}, f)
        sm = symload.SymbolMaps(d)
        check("symload: function start", sm.name("fake.dll", 0x1000) == "A::f")
        check("symload: inside function", sm.name("FAKE.DLL", 0x10ff) == "A::f+0xff")
        check("symload: next function", sm.name("fake.dll", 0x1100) == "sub_1100")
        check("symload: fragment", sm.name("fake.dll", 0x5004) == "A::f.part1+0x4")
        check("symload: excluded", sm.name("fake.dll", 0x2050) == "<excluded>")
        check("symload: gap is unknown", sm.name("fake.dll", 0x3000) is None)
        check("symload: vtable", sm.name("fake.dll", 0x8000) == "A::`vftable'")
        check("symload: label", sm.name("fake.dll", 0x9000) == "A::iat")
        check("symload: build by timestamp", sm.name("fake.dll", 0x1000, timestamp=2) is None)
        check("symload: unknown module", sm.name("other.dll", 0x1000) is None)
        t = symload.symbolize_text("at fake.dll+0x1004 and x.dll+0x10\n", sm)
        check("symload: symbolize_text", t == "at fake.dll!A::f+0x4 [fake.dll+0x1004] and x.dll+0x10\n", t)
        check("symload: frame", sm.frame("fake.dll+0x1180") == "fake.dll+0x1180")
        p = os.path.join(d, "x.dd64")
        symmap.write_x64dbg({"modules": {"Fake.dll": mod}}, p)
        db = json.load(open(p))
        check("x64dbg: labels for function, fragment, vtable, label; nothing excluded",
              {x["address"] for x in db["labels"]} == {"0x1000", "0x5000", "0x1100", "0x8000", "0x9000"}, db["labels"])
        check("x64dbg: function extents inclusive", db["functions"][0]["end"] == "0x10ff", db["functions"][0])
    finally:
        shutil.rmtree(d)


def t_compare():
    old_f = [
        {"rva": "0x1000", "end": "0x1010", "name": "A::vf0", "source": "vtable", "keys": ["vt:A@0#0"], "body": "b1"},
        {"rva": "0x1100", "end": "0x1110", "name": "exp", "source": "export", "keys": ["export:?exp@@YAXXZ"], "body": "b2"},
        {"rva": "0x1200", "end": "0x1210", "name": "B::vf3", "source": "vtable", "keys": ["vt:B@0#3"], "body": "b3"},
        {"rva": "0x1300", "end": "0x1310", "name": "gone", "source": "manual", "keys": ["manual:gone"], "body": "b4"},
        {"rva": "0x1400", "end": "0x1410", "name": "C::hooked", "source": "hook",
         "keys": ["hook:X.C.hooked", "vt:C@0#1"], "body": "b5"},
        {"rva": "0x1500", "end": "0x1510", "name": "sub_1500", "source": "sub", "body": "b6"},
    ]
    new_f = [
        {"rva": "0x1000", "end": "0x1010", "name": "A::vf0", "source": "vtable", "keys": ["vt:A@0#0"], "body": "b1"},
        {"rva": "0x2100", "end": "0x2110", "name": "exp", "source": "export", "keys": ["export:?exp@@YAXXZ"], "body": "b2x"},
        {"rva": "0x2200", "end": "0x2210", "name": "sub_2200", "source": "sub", "body": "b3"},
        {"rva": "0x2400", "end": "0x2410", "name": "C::hooked", "source": "hook", "keys": ["hook:X.C.hooked"], "body": "b5"},
        {"rva": "0x2500", "end": "0x2510", "name": "C::vf1", "source": "vtable", "keys": ["vt:C@0#1"], "body": "b9"},
        {"rva": "0x2600", "end": "0x2610", "name": "D::vf0", "source": "vtable", "keys": ["vt:D@0#0"], "body": "b7"},
    ]
    old = {"build_key": "old", "modules": {"Fake.dll": fake_module(old_f, vtables=[
        {"rva": "0x8000", "key": "A@0", "name": "A"}, {"rva": "0x8100", "key": "B@0", "name": "B"}], sha="1")}}
    new = {"build_key": "new", "modules": {"Fake.dll": fake_module(new_f, vtables=[
        {"rva": "0x8000", "key": "A@0", "name": "A"}, {"rva": "0x9000", "key": "D@0", "name": "D"}], sha="2")}}
    rep = symmap.compare(old, copy.deepcopy(new) if False else new)
    r = rep["modules"]["Fake.dll"]
    check("rebase: unchanged by RTTI slot", r["same"] == 1, r)
    check("rebase: moved export (body changed counted)", r["moved"] == 1 and r["body_changed"] == 1, r)
    check("rebase: class gone, name carried by unique body hash", r["carried_by_body"] == 1, r)
    carried = [f for f in new["modules"]["Fake.dll"]["functions"] if f["rva"] == "0x2200"][0]
    check("rebase: carried name applied to the sub_ function", carried["name"] == "B::vf3" and
          carried["source"] == "carried", carried)
    check("rebase: manual name with no key or body match is lost", r["lost"] == 1, r)
    check("rebase: hook id and RTTI slot disagree -> conflict", r["conflict"] == 1, r)
    check("rebase: vtables same 1 / lost 1", r["vtables"] == {"same": 1, "moved": 0, "lost": 1}, r["vtables"])
    check("rebase: new named function counted", r["new_named"] == 1, r)


def t_pdb_selfcontained():
    """End to end without ED files: link a target DLL (its own RSDS), build a PDB from a map for it, load the target
    through dbghelp from a symbol store and resolve the map's names; a wrong-GUID copy must not load."""
    link = pdbgen.find_link()
    if not link or not pdbgen.find_dbghelp():
        print("SKIP pdb: link.exe or the Windows SDK dbghelp not found")
        return
    d = tempfile.mkdtemp()
    try:
        import subprocess
        obj = os.path.join(d, "t.obj")
        with open(obj, "wb") as f:
            f.write(pdbgen.coff_object(0x3000, [(0, "entry_only")]))
        dll = os.path.join(d, "Target.dll")
        r = subprocess.run([link, "/NOLOGO", "/DLL", "/NOENTRY", "/NODEFAULTLIB", "/MACHINE:X64", "/DEBUG",
                            "/INCREMENTAL:NO", f"/OUT:{dll}", f"/PDB:{os.path.join(d, 'Target.pdb')}", obj],
                           capture_output=True, text=True)
        check("pdb: target DLL linked", r.returncode == 0, r.stdout)
        os.remove(os.path.join(d, "Target.pdb"))
        import dcs_sig
        im = dcs_sig.Image(dll)
        cv = symlib.codeview(im)
        check("pdb: RSDS read from the target", cv and cv["pdb"] == "Target.pdb", cv)
        funcs = [{"rva": "0x1000", "end": "0x1200", "name": "Alpha::run", "source": "export"},
                 {"rva": "0x1200", "end": "0x1210", "name": "ns::Beta<int,float>::vf3", "source": "vtable",
                  "fragments": [["0x2000", "0x2040"]]},
                 {"rva": "0x1210", "end": "0x1300", "name": "sub_1210", "source": "sub"},
                 {"rva": "0x1300", "end": "0x1400", "name": "Alpha::run", "source": "vtable"}]
        mod = fake_module(funcs, excluded=[{"begin": "0x1400", "end": "0x1500"}], name="Target.dll")
        mod.update(codeview=cv, size_of_image=hex(im.size))
        store = os.path.join(d, "store")
        path = pdbgen.make_pdb(mod, store, link=link, log=lambda *_: None)
        g, a1, a3 = pdbgen.pdb_identity(path)
        check("pdb: GUID and ages patched", g.hex() == cv["guid"] and a1 == cv["age"] == a3, (g.hex(), a1, a3, cv))
        check("pdb: store layout <pdb>/<GUID><AGE>/<pdb>",
              path == os.path.join(store, "Target.pdb", cv["key"], "Target.pdb"), path)
        v = pdbgen.verify(mod, dll, store)
        check("pdb: dbghelp loads it and every sampled name matches", v["loaded"] and v["ok"] == v["checked"] > 0, v)
        dh = pdbgen.DbgHelp(f"srv*{store}")
        try:
            base = 0x7FF650000000
            dh.load(dll, base, im.size)
            n1 = dh.name(base + 0x1350)
            n2 = dh.name(base + 0x1450)
            n3 = dh.name(base + 0x2010)
        finally:
            dh.close()
        check("pdb: duplicate name made unique", n1 and n1[0] == "Alpha::run#1300" and n1[1] == 0x50, n1)
        check("pdb: excluded range has its own neutral symbol", n2 and n2[0] == "<excluded #1>", n2)
        check("pdb: fragment named .part1", n3 and n3[0] == "ns::Beta<int,float>::vf3.part1", n3)
        check("pdb: wrong GUID is refused", pdbgen.negative_control(mod, dll, store))
    finally:
        shutil.rmtree(d, ignore_errors=True)


def t_msf_reject():
    try:
        pdbgen.Msf(bytearray(b"x" * 64))
        ok = False
    except ValueError:
        ok = True
    check("pdb: non-MSF input rejected", ok)


# ---------------------------------------------------------------- reachable.py on made-up code
def t_reachable_clip():
    try:
        import capstone
    except ImportError:
        print("SKIP reachable: capstone not installed")
        return
    import reachable
    real = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    real.detail = True
    given = []

    class Md:
        def disasm(self, code, at, count=0):
            given.append((at, at + len(code)))
            return real.disasm(code, at, count)

    class Im:
        name, _md, imports, exports = "fake.dll", Md(), {}, {}
        mem = bytearray(b"\x90" * 0x1000)

        def in_code(self, t):
            return 0 <= t < 0x1000

        def func_of(self, b):
            return None

        def rip_target(self, i):
            return None

    def mod(code, roots, ranges, ex_roots=()):
        x = reachable.Mod.__new__(reachable.Mod)
        x.im = Im()
        for at, b in code.items():
            x.im.mem[at:at + len(b)] = b
        x.name, x.iat, x.cache, x.stops = "fake.dll", {}, {}, None
        x.fns = symlib.Funcs(list(roots.items()), {}, x.im)
        x.ranges, x.ex_roots = sorted(ranges), set(ex_roots)
        given.clear()
        return x

    def untouched(b, e):
        return bool(given) and not any(x < e and y > b for x, y in given)

    leaf = bytes.fromhex("b801000000c3")  # mov eax,1; ret
    x = mod({0x100: leaf}, {}, [(0x106, 0x140)])
    es = x.edges(0x100)[0]
    check("reachable: a protected range right after a leaf is not handed to the decoder", untouched(0x106, 0x140), given)
    check("reachable: that leaf keeps its extent and reaches nothing", x.parts(0x100) == [(0x100, 0x106)] and not es, es)
    x = mod({0x100: leaf}, {0x106: 0x140}, [], {0x106})
    es = x.edges(0x100)[0]
    check("reachable: the same for a protected function known by its root only", untouched(0x106, 0x140) and not es, given)
    x = mod({0x100: leaf[:5]}, {}, [(0x105, 0x140)])
    es = x.edges(0x100)[0]
    check("reachable: a leaf that runs on into it counts as reaching it, undecoded", untouched(0x105, 0x140) and
          [e[0] for e in es] == ["runs into"] and x.excluded(es[0][2]), (given, es))
    x = mod({}, {0x200: 0x280}, [(0x240, 0x260)])
    es = x.edges(0x200)[0]
    check("reachable: a function with a protected piece inside is cut before it and counts as reaching it",
          untouched(0x240, 0x260) and [e[0] for e in es] == ["runs into"] and x.excluded(es[0][2]), (given, es))


# ---------------------------------------------------------------- installed DCS (read-only)
def t_installed():
    try:
        bin_dir = symlib.dcs_sig.dcs_bin_dir(None)
    except SystemExit:
        print("SKIP installed: DCS not found")
        return
    if symmap.dcs_running():
        print("SKIP installed: DCS.exe is running")
        return
    import dcs_sig
    prot = symlib.load_protected()
    rule_only = dict(prot, known_sites={})
    for mod in prot["known_sites"]:
        im = dcs_sig.Image(os.path.join(bin_dir, mod))
        ks = next((k for k in symlib.known_builds(prot, mod) if int(k["timestamp"], 16) == im.timestamp), None)
        if ks is None:
            print(f"WARNING installed: protected.json has no known_sites for this build of {mod} ({im.timestamp:#x}): "
                  "only the build-independent rule protects it")
            continue
        r, fr = symlib.functions(im)
        fns = symlib.Funcs(r, fr, im)
        ex = symlib.exclusions(im, fns, rule_only)
        miss = [s for s in ks["sites"] if not symlib.in_ranges(int(s, 16), ex["ranges"])]
        check(f"protected: the build-independent rule alone covers every known site in {mod}", not miss, miss)
        check(f"protected: prime table found in {mod}", bool(ex["data"]), ex["data"])
        full = symlib.exclusions(im, fns, prot)
        miss = [s for s in ks["sites"] + ks.get("neighbours", []) if not symlib.in_ranges(int(s, 16), full["ranges"])]
        check(f"protected: every listed site and neighbour of {mod} is excluded", not miss, miss)
    m = symlib.build(bin_dir, ["Scene.dll", "edterrainGraphics41.dll", "NGModel.dll", "DCS.exe"], log=lambda *_: None)
    terr = m["modules"]["edterrainGraphics41.dll"]
    xr = sorted((int(x["begin"], 16), int(x["end"], 16)) for x in terr["excluded"])
    inside = [f["rva"] for f in terr["functions"] if symlib.in_ranges(int(f["rva"], 16), xr)]
    check("protected: no function of the map starts inside an excluded range", not inside, inside)
    names_at = [f["name"] for f in terr["functions"] if f["rva"] in ("0x6eae0", "0x61050")]
    check("protected: zone check and decoder carry no name", not names_at, names_at)
    sref = [f["rva"] for f in terr["functions"] if f.get("strings") and symlib.in_ranges(int(f["rva"], 16), xr)]
    check("protected: no string references from excluded code", not sref)
    check("packed DCS.exe: headers/imports only", m["modules"]["DCS.exe"]["packed"] and
          not m["modules"]["DCS.exe"]["functions"])
    ng = {f["name"]: f for f in m["modules"]["NGModel.dll"]["functions"]}
    check("hooks named on the installed build (ModelMaterialMT::draw)", "model::ModelMaterialMT::draw" in ng,
          [n for n in ng if "ModelMaterialMT" in n][:8])
    check("map keyed by version and hashes", m["build_key"].startswith(m["dcs_version"]) and
          all(len(x["sha256"]) == 64 for x in m["modules"].values()))
    rep = symmap.compare(m, copy.deepcopy(m))
    tot = {k: sum(r.get(k, 0) for r in rep["modules"].values()) for k in ("moved", "lost", "conflict")}
    check("rebase onto the same build: nothing moved, lost or in conflict", tot == {"moved": 0, "lost": 0, "conflict": 0},
          tot)


def main():
    t_rtti_names()
    t_symload()
    t_compare()
    t_msf_reject()
    t_pdb_selfcontained()
    t_reachable_clip()
    if "--no-dcs" not in sys.argv:
        t_installed()
    print(f"{RES[0]} passed, {RES[1]} failed")
    return 1 if RES[1] else 0


if __name__ == "__main__":
    sys.exit(main())
