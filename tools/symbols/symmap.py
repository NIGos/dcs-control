"""DCS symbol maps: our own per-build names for DCS's rendering modules (ED ships no PDBs). Read-only on DCS.

  py -3 tools\\symbols\\symmap.py build   [--dcs-bin DIR] [--modules A.dll,B.dll] [--cache DIR] [--no-pdb] [--verify]
  py -3 tools\\symbols\\symmap.py lookup  scene.dll+0x1e712 [...] [--timestamp 0x6ae7224f]
  py -3 tools\\symbols\\symmap.py symbolize [FILE|-]          every "module+0x<rva>" in a text -> "module!name+0x<off>"
  py -3 tools\\symbols\\symmap.py rebase  --old <build key|map.json> [--dcs-bin DIR] [--no-pdb]
  py -3 tools\\symbols\\symmap.py seedtest --old-manifest FILE [--truth-manifest FILE] [--dcs-bin DIR]
  py -3 tools\\symbols\\symmap.py name add --module M --rva 0x... --name N [--note T] [--dcs-bin DIR]
  py -3 tools\\symbols\\symmap.py builds

DCS must not run while `build` / `rebase` read the binaries (the command waits while DCS.exe runs). Runs at
BelowNormal priority. DCS bin folder: --dcs-bin, DCS_BIN, else the installed DCS (registry).

Outputs (never in git), cache = DCSC_SYMBOL_CACHE, else the main checkout's .cache\\symbols:
  <cache>\\dcs\\<build key>\\map.json          full map: per module sha256 / timestamp / RSDS, functions (name, source,
                                              aliases, rebase keys, fragments, string refs, masked body hash),
                                              vtables (class, bases, slots), labels, exports, imports, excluded ranges
  <cache>\\dcs\\<build key>\\<module>.tsv      rva / end / kind / name / source / note, for symload.py
  <cache>\\dcs\\<build key>\\x64dbg\\dcs-<key>.dd64   x64dbg database (File > Import database): labels + functions
  <cache>\\dcs\\index.json                     every build: module name -> timestamp, size, sha256, tsv
  <cache>\\<Module>.pdb\\<GUID><AGE>\\<Module>.pdb   symbol store PDBs matching the DCS DLLs' RSDS records
  <cache>\\dcs\\<build key>\\rebase-from-<old key>.json   what moved / was carried / was lost
Build key = DCS FileVersion + 8 hex of sha256 over the module hashes.

WPA / xperf: etwcap.ps1 already sets _NT_SYMBOL_PATH=srv*<cache>*https://msdl.microsoft.com/download/symbols;...
so DCS frames resolve with no change (WPA: Trace > Load Symbols; same path in Trace > Configure Symbol Paths).
WinDbg / Visual Studio: add srv*<cache> to the symbol path. Our scripts: tools\\etw\\stacks.py --symbols, or
`import symload` (stdlib only). ED's protected decoder and its neighbours are excluded (protected.json).
"""
from __future__ import annotations

import argparse
import datetime
import json
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import symlib  # noqa: E402
import symload  # noqa: E402


def below_normal():
    if os.name == "nt":
        import ctypes
        k = ctypes.windll.kernel32
        k.SetPriorityClass(k.GetCurrentProcess(), 0x4000)


def dcs_running() -> bool:
    if os.name != "nt":
        return False
    import subprocess
    r = subprocess.run(["tasklist", "/FI", "IMAGENAME eq DCS.exe", "/NH"], capture_output=True, text=True,
                       creationflags=0x08000000)
    return "dcs.exe" in r.stdout.lower()


def wait_dcs_free(log=print, poll=60):
    said = False
    while dcs_running():
        if not said:
            log("DCS.exe is running: waiting until it exits before reading its binaries")
            said = True
        time.sleep(poll)


# ---------------------------------------------------------------- writers
def write_tsv(mod: dict, path: str, key: str):
    rows = []
    for f in mod["functions"]:
        note = ""
        if f.get("hook"):
            note = f"hook {f['hook']}"
        elif f.get("alias_count"):
            note = f"+{f['alias_count']} aliases"
        if f.get("strings"):
            s = mod["strings"].get(f["strings"][0], "")
            note = (note + " | " if note else "") + "str: " + s[:80].replace("\t", " ").replace("\n", " ")
        rows.append((int(f["rva"], 16), int(f["end"], 16), "func", f["name"], f["source"], note))
        for k, (b, e) in enumerate(f.get("fragments", [])):
            rows.append((int(b, 16), int(e, 16), "frag", f"{f['name']}.part{k + 1}", f["source"], ""))
    for v in mod["vtables"]:
        b = int(v["rva"], 16)
        rows.append((b, b + 8 * max(1, len(v["slots"])), "vtable", v["name"], "rtti", ""))
    for lab in mod["labels"]:
        b = int(lab["rva"], 16)
        rows.append((b, b + 1, "label", lab["name"], lab["source"], lab.get("kind", "")))
    for x in mod["excluded"]:
        rows.append((int(x["begin"], 16), int(x["end"], 16), "excluded", symlib.EXCLUDED, "protected", ""))
    rows.sort()
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(f"# module {mod['module']}\n# build {key}\n# timestamp {mod['timestamp']}\n"
                f"# size_of_image {mod['size_of_image']}\n# sha256 {mod['sha256']}\n")
        f.write("rva\tend\tkind\tname\tsource\tnote\n")
        for b, e, kind, name, src, note in rows:
            f.write(f"{b:x}\t{e:x}\t{kind}\t{name.replace(chr(9), ' ')}\t{src}\t{note}\n")


def write_x64dbg(m: dict, path: str):
    """x64dbg database (JSON, uncompressed): addresses are module RVAs. Labels for functions, fragments, vtables and
    our known locations; functions with their extent. Excluded ranges get nothing."""
    labels, funcs, comments = [], [], []
    for name, mod in m["modules"].items():
        if mod.get("packed"):
            continue
        mn = name.lower()
        for f in mod["functions"]:
            labels.append({"module": mn, "address": f["rva"], "manual": True, "text": f["name"]})
            funcs.append({"module": mn, "start": f["rva"], "end": hex(int(f["end"], 16) - 1), "manual": True,
                          "icount": 0, "parent": f["rva"]})
            for k, (b, e) in enumerate(f.get("fragments", [])):
                labels.append({"module": mn, "address": b, "manual": True, "text": f"{f['name']}.part{k + 1}"})
            if f.get("hook"):
                comments.append({"module": mn, "address": f["rva"], "manual": True,
                                 "text": f"DcsQvCull {f['hook']}: {f.get('used_by', '')}"[:250]})
        for v in mod["vtables"]:
            labels.append({"module": mn, "address": v["rva"], "manual": True, "text": v["name"]})
        for lab in mod["labels"]:
            labels.append({"module": mn, "address": lab["rva"], "manual": True, "text": lab["name"]})
            if lab.get("hook"):
                comments.append({"module": mn, "address": lab["rva"], "manual": True,
                                 "text": f"DcsQvCull {lab['hook']}: {lab.get('used_by', '')}"[:250]})
    seen, uniq = set(), []
    for lab in labels:  # x64dbg keeps one label per address
        k = (lab["module"], lab["address"])
        if k not in seen:
            seen.add(k)
            uniq.append(lab)
    with open(path, "w", encoding="utf-8") as f:
        json.dump({"labels": uniq, "functions": funcs, "comments": comments}, f)


def update_index(cache: str, m: dict, key: str):
    p = os.path.join(cache, "dcs", "index.json")
    idx = {"about": "DCS symbol maps by build (tools/symbols/symmap.py)", "builds": {}}
    if os.path.isfile(p):
        with open(p, encoding="utf-8") as f:
            idx = json.load(f)
    idx["builds"][key] = {
        "dcs_version": m["dcs_version"], "created": datetime.datetime.now().isoformat(timespec="seconds"),
        "modules": {n: {"timestamp": mod["timestamp"], "size_of_image": mod["size_of_image"], "sha256": mod["sha256"],
                        "tsv": None if mod.get("packed") else f"{n}.tsv",
                        "pdb": (mod.get("codeview") or {}).get("pdb"), "pdb_key": (mod.get("codeview") or {}).get("key")}
                    for n, mod in m["modules"].items()}}
    with open(p, "w", encoding="utf-8") as f:
        json.dump(idx, f, indent=1)


def write_all(m: dict, cache: str, pdb=True, verify=False, bin_dir=None, log=print) -> str:
    key = m["build_key"]
    out = os.path.join(cache, "dcs", key)
    os.makedirs(os.path.join(out, "x64dbg"), exist_ok=True)
    with open(os.path.join(out, "map.json"), "w", encoding="utf-8") as f:
        json.dump(m, f, indent=1)
    for n, mod in m["modules"].items():
        if not mod.get("packed"):
            write_tsv(mod, os.path.join(out, f"{n}.tsv"), key)
    write_x64dbg(m, os.path.join(out, "x64dbg", f"dcs-{key}.dd64"))
    if pdb:
        import pdbgen
        m.setdefault("pdb", {})
        for n, mod in m["modules"].items():
            path = pdbgen.make_pdb(mod, cache, log=log)
            if not path:
                continue
            m["pdb"][n] = {"path": os.path.relpath(path, cache)}
            if verify and bin_dir:
                v = pdbgen.verify(mod, os.path.join(bin_dir, n), cache)
                v["negative_control_refused"] = pdbgen.negative_control(mod, os.path.join(bin_dir, n), cache)
                m["pdb"][n]["verify"] = v
                log(f"    dbghelp: loaded={v['loaded']} {v['ok']}/{v['checked']} names match, "
                    f"wrong-GUID copy refused={v['negative_control_refused']}" + (f" bad={v['bad'][:3]}" if v["bad"] else ""))
        with open(os.path.join(out, "map.json"), "w", encoding="utf-8") as f:
            json.dump(m, f, indent=1)
    update_index(cache, m, key)
    return out


# ---------------------------------------------------------------- rebase
RANKED = ("hook", "manual", "export", "vtable", "thunk")


def _func_index(mod):
    by_key, by_body, by_rva = {}, {}, {}
    for f in mod["functions"]:
        r = int(f["rva"], 16)
        by_rva[r] = f
        for k in f.get("keys", []):
            by_key.setdefault(k, set()).add(r)
        if f.get("body"):
            by_body.setdefault(f["body"], set()).add(r)
    return by_key, by_body, by_rva


def compare(old: dict, new: dict) -> dict:
    """Carry every named function of `old` to `new`: by rebase key (hook id, manual name, export, RTTI class + COL
    offset + slot, import thunk), else by a unique masked body hash. Returns the report and applies carried names
    (source 'carried') to new functions that only had sub_ names."""
    rep = {"old": old["build_key"], "new": new["build_key"], "modules": {}}
    for name, om in old["modules"].items():
        nm = new["modules"].get(name)
        r = {"same": 0, "moved": 0, "carried_by_body": 0, "lost": 0, "conflict": 0, "body_changed": 0,
             "vtables": {"same": 0, "moved": 0, "lost": 0}, "items": []}
        rep["modules"][name] = r
        if nm is None or om.get("packed") or nm.get("packed"):
            r["note"] = "module missing or packed"
            continue
        if om["sha256"] == nm["sha256"]:
            r["note"] = "identical file"
        by_key, by_body, by_rva = _func_index(nm)
        for f in om["functions"]:
            if f["source"] not in RANKED:
                continue
            orva = int(f["rva"], 16)
            cands = []
            for k in sorted(f.get("keys", []), key=lambda k: RANKED.index(k.split(":")[0]) if k.split(":")[0] in RANKED else 9):
                hits = by_key.get(k)
                if hits and len(hits) == 1:
                    cands.append((k, next(iter(hits))))
            item = {"name": f["name"], "old": f["rva"]}
            targets = sorted(set(c[1] for c in cands))
            if len(targets) > 1:
                r["conflict"] += 1
                item.update(status="conflict", candidates=[[k, hex(t)] for k, t in cands])
                tgt, how = cands[0][1], cands[0][0]
            elif targets:
                tgt, how = targets[0], cands[0][0]
            else:
                hits = by_body.get(f.get("body")) if f.get("body") else None
                if hits and len(hits) == 1:
                    tgt, how = next(iter(hits)), "body"
                else:
                    r["lost"] += 1
                    item.update(status="lost", why="no key and no unique body match")
                    r["items"].append(item)
                    continue
            nf = by_rva[tgt]
            item.update(new=hex(tgt), how=how)
            if how == "body":
                r["carried_by_body"] += 1
                item.setdefault("status", "carried")
                if nf["source"] == "sub":
                    nf.update(name=f["name"], source="carried", carried_from=f"{old['build_key']}:{f['rva']}")
            elif "status" not in item:
                st = "same" if tgt == orva else "moved"
                r[st] += 1
                item["status"] = st
            if f.get("body") and nf.get("body") and f["body"] != nf["body"]:
                r["body_changed"] += 1
                item["body_changed"] = True
            if item["status"] != "same" or item.get("body_changed"):
                r["items"].append(item)
        nvt = {v["key"]: v for v in nm["vtables"]}
        for v in om["vtables"]:
            w = nvt.get(v["key"])
            if w is None:
                r["vtables"]["lost"] += 1
                r["items"].append({"vtable": v["name"], "old": v["rva"], "status": "lost"})
            elif w["rva"] == v["rva"]:
                r["vtables"]["same"] += 1
            else:
                r["vtables"]["moved"] += 1
        okeys = {k for f in om["functions"] for k in f.get("keys", [])}
        r["new_named"] = sum(1 for f in nm["functions"] if f["source"] in RANKED and not set(f.get("keys", [])) & okeys)
    return rep


def print_report(rep, log=print):
    log(f"rebase {rep['old']} -> {rep['new']}")
    log(f"  {'module':26s} {'same':>6s} {'moved':>6s} {'body':>5s} {'lost':>5s} {'confl':>5s} {'bodychg':>7s} "
        f"{'vt same/moved/lost':>20s} {'new':>5s}")
    for n, r in rep["modules"].items():
        if r.get("note") == "module missing or packed":
            log(f"  {n:26s} {r['note']}")
            continue
        v = r["vtables"]
        log(f"  {n:26s} {r['same']:6d} {r['moved']:6d} {r['carried_by_body']:5d} {r['lost']:5d} {r['conflict']:5d} "
            f"{r['body_changed']:7d} {v['same']:8d}/{v['moved']}/{v['lost']:<6d} {r.get('new_named', 0):5d}")


def seedtest(old_manifest: dict, truth: dict, bin_dir: str, log=print) -> dict:
    """Cross-version test of the pattern / RTTI carry: every location of an OLD hook manifest (values and signatures
    derived on the old build) is turned into a names.json-style entry (no recorded RVA, so only its signature,
    vtable RTTI + slot, export or import can find it) and located on the binaries in bin_dir; the result is compared
    with the truth manifest (the same ids, re-derived and verified on this build)."""
    import dcs_sig
    old = {e["id"]: e for e in old_manifest["entries"]}
    tru = {e["id"]: e for e in truth["entries"]}
    images = {}
    res = {"ok": 0, "wrong": 0, "lost": 0, "skipped": 0, "by_kind": {}, "items": []}
    for id_, e in old.items():
        if e["kind"] in ("external", "code_hash") or id_ not in tru:
            res["skipped"] += 1
            continue
        mod = e["module"]
        if mod not in images:
            p = os.path.join(bin_dir, mod)
            images[mod] = dcs_sig.Image(p) if os.path.isfile(p) else None
        im = images[mod]
        if im is None:
            res["skipped"] += 1
            continue
        got, how = locate_old_entry(im, e, old)
        want = int(tru[id_]["value"], 16) if tru[id_].get("value") else None
        st = "ok" if got is not None and got == want else ("lost" if got is None else "wrong")
        res[st] += 1
        k = res["by_kind"].setdefault(e["kind"], {"ok": 0, "wrong": 0, "lost": 0})
        k[st] += 1
        moved = e.get("value") != tru[id_].get("value")
        res["items"].append({"id": id_, "kind": e["kind"], "old": e.get("value"), "truth": tru[id_].get("value"),
                             "got": hex(got) if got is not None else None, "how": how, "status": st, "moved": moved})
    res["moved_in_truth"] = sum(1 for i in res["items"] if i["moved"])
    res["moved_ok"] = sum(1 for i in res["items"] if i["moved"] and i["status"] == "ok")
    return res


def locate_old_entry(im, e, old):
    sig = e.get("signature") or {}
    k = e["kind"]
    if k == "vtable":
        hits = [h["vtable"] for h in im.vtables_for_rtti_normalized(sig.get("name") or e.get("rtti_full") or "")
                if h["offset"] == sig.get("col_offset", 0)]
        if not hits and e.get("export") and e["export"] in im.exports:
            return im.exports[e["export"]], "export"
        return (hits[0], "RTTI") if len(hits) == 1 else (None, f"RTTI hits {len(hits)}")
    if k == "export":
        v = im.exports.get(e["export"])
        return v, "export"
    if k == "iat_import":
        return im.iat_slot(*e["import"]), "import"
    if k == "vtable_slot":
        vt, how = locate_old_entry(im, old[e["vtable"]], old)
        if vt is not None:
            return im.slot(vt, e["slot"]), f"vtable ({how}) slot {e['slot']}"
    if sig.get("type") == "import_thunk":
        hits = im.find_import_thunks(sig["dll"], sig["name"])
        return (hits[0], "import thunk") if len(hits) == 1 else (None, "import thunk")
    if sig.get("type") == "rip_xref":
        hits = sorted(set(im.resolve_data_signature(sig)))
        return (hits[0], "data xref pattern") if len(hits) == 1 else (None, f"xref hits {len(hits)}")
    if sig.get("pattern"):
        hits = im.resolve_signature(sig)
        return (hits[0], "pattern") if len(hits) == 1 else (None, f"pattern hits {len(hits)}")
    if sig.get("type") == "anchor":
        a, how = locate_old_entry(im, old[sig["anchor"]], old)
        return (a + int(sig["delta"], 16), f"anchor {sig['anchor']}") if a is not None else (None, "anchor lost")
    if e.get("export") and e["export"] in im.exports:
        return im.exports[e["export"]], "export"
    return None, "no usable signature"


# ---------------------------------------------------------------- commands
def resolve_old(arg, cache):
    if os.path.isfile(arg):
        with open(arg, encoding="utf-8") as f:
            return json.load(f)
    p = os.path.join(cache, "dcs", arg, "map.json")
    with open(p, encoding="utf-8") as f:
        return json.load(f)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("cmd", choices=["build", "lookup", "symbolize", "rebase", "seedtest", "name", "builds"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--dcs-bin")
    ap.add_argument("--modules")
    ap.add_argument("--cache", default=None)
    ap.add_argument("--no-pdb", action="store_true")
    ap.add_argument("--verify", action="store_true", help="build: check every PDB through dbghelp")
    ap.add_argument("--timestamp")
    ap.add_argument("--old")
    ap.add_argument("--old-manifest")
    ap.add_argument("--truth-manifest", default=symlib.MANIFEST_FILE)
    ap.add_argument("--module")
    ap.add_argument("--rva")
    ap.add_argument("--name")
    ap.add_argument("--note", default="")
    ap.add_argument("--json")
    o = ap.parse_args(argv)
    cache = o.cache or symload.default_cache()
    below_normal()

    if o.cmd == "builds":
        sm = symload.SymbolMaps(cache)
        for k, b in sorted(sm.index.items(), key=lambda x: x[1].get("created", "")):
            print(f"{k}  {b['dcs_version']}  {b['created']}  {len(b['modules'])} modules")
        return 0
    if o.cmd == "lookup":
        sm = symload.SymbolMaps(cache)
        ts = int(o.timestamp, 16) if o.timestamp else None
        for a in o.args:
            print(f"{a}\t{sm.frame(a, ts)}")
        return 0
    if o.cmd == "symbolize":
        sm = symload.SymbolMaps(cache)
        src = sys.stdin if not o.args or o.args[0] == "-" else open(o.args[0], encoding="utf-8", errors="replace")
        for line in src:
            sys.stdout.write(symload.symbolize_text(line, sm))
        return 0

    bin_dir = symlib.dcs_sig.dcs_bin_dir(o.dcs_bin)
    if o.cmd == "name":
        if o.args[:1] != ["add"] or not (o.module and o.rva and o.name):
            ap.error("name add --module M --rva 0x... --name N")
        wait_dcs_free()
        im = symlib.dcs_sig.Image(os.path.join(bin_dir, o.module))
        rva = int(o.rva, 16)
        prot = symlib.load_protected()
        r, fr = symlib.functions(im)
        ex = symlib.exclusions(im, symlib.Funcs(r, fr, im), prot)
        if symlib.in_ranges(rva, ex["ranges"]) or symlib.in_ranges(rva, ex["data"]):
            raise SystemExit("refused: the address is inside ED's protected code (protected.json)")
        sig = im.make_signature(rva)
        names = {"about": "Manual names for DCS functions, located per build by signature (symmap.py name add).",
                 "names": symlib.load_names()}
        names["names"] = [n for n in names["names"] if not (n["module"] == o.module and n["name"] == o.name)]
        names["names"].append({"module": o.module, "name": o.name, "rva": hex(rva), "timestamp": hex(im.timestamp),
                               "build": symlib.dcs_version(bin_dir), "note": o.note,
                               "signature": {k: sig[k] for k in ("pattern", "offset", "matches", "weak") if k in sig}})
        with open(symlib.NAMES_FILE, "w", encoding="utf-8") as f:
            json.dump(names, f, indent=1)
        print(f"added {o.name} at {o.module}+{rva:#x} (pattern matches {sig.get('matches')}, weak {sig.get('weak')})")
        return 0

    if o.cmd == "seedtest":
        wait_dcs_free()
        with open(o.old_manifest, encoding="utf-8") as f:
            oldm = json.load(f)
        with open(o.truth_manifest, encoding="utf-8") as f:
            truth = json.load(f)
        res = seedtest(oldm, truth, bin_dir)
        print(f"seed test: {res['ok']} ok, {res['wrong']} wrong, {res['lost']} lost, {res['skipped']} skipped; "
              f"moved between the builds: {res['moved_in_truth']}, of which found: {res['moved_ok']}")
        for k, v in sorted(res["by_kind"].items()):
            print(f"  {k:12s} {v}")
        for i in res["items"]:
            if i["status"] != "ok":
                print(f"  {i['status']:5s} {i['id']}: old {i['old']} truth {i['truth']} got {i['got']} ({i['how']})")
        if o.json:
            with open(o.json, "w", encoding="utf-8") as f:
                json.dump(res, f, indent=1)
        return 0 if res["wrong"] == 0 else 1

    modules = o.modules.split(",") if o.modules else None
    wait_dcs_free()
    t0 = time.time()
    print(f"reading {bin_dir}")
    m = symlib.build(bin_dir, modules)
    print(f"map {m['build_key']} in {time.time() - t0:.1f} s; hook manifest on this build: {m['hook_manifest_status']}")
    if o.cmd == "rebase":
        if not o.old:
            ap.error("rebase needs --old")
        old = resolve_old(o.old, cache)
        rep = compare(old, m)
        print_report(rep)
        m["rebased_from"] = old["build_key"]
    out = write_all(m, cache, pdb=not o.no_pdb, verify=o.verify, bin_dir=bin_dir)
    if o.cmd == "rebase":
        with open(os.path.join(out, f"rebase-from-{old['build_key']}.json"), "w", encoding="utf-8") as f:
            json.dump(rep, f, indent=1)
    print(f"written: {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
