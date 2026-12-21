"""Is a protected function reachable from a given piece of DCS code? Static, read only.

    py -3 tools/symbols/reachable.py --bin "<DCS>\\bin" --root edterrainGraphics41.dll:0xb99e0 [--root ...] [--json out]

The protected ranges are the ones symlib.exclusions finds on the binary itself (by content: the prime table and the
mt19937_64 constant, plus their callers and callees), joined with the map's when --map is given. Their bytes are
never handed to the decoder here (Mod.clip): a protected function appears only as the target address of an edge, printed as "<excluded>".

Edges followed from a function: direct call / jmp (also tail jumps into another function), a call / jmp through the
import table into another module of the set, and the address of a function taken with LEA (a callback). A virtual call
(call [reg+8*N]) names no target, so two things are printed instead of a guess:
  - the virtual slots used inside the closure, with the functions that use them;
  - the GATES: every vtable slot (any class of the module set) whose own closure (direct edges, imports, callbacks)
    contains a protected function, i.e. the only virtual calls that could lead there.
Verdict per root: REACHED (a direct path exists, printed), or NOT REACHED DIRECTLY with the virtual sites whose slot
number equals a gate's slot number. Those have to be settled by the class of the object at the site.
Exit code: 0 no direct path, 2 a direct path, 1 error."""
from __future__ import annotations

import argparse
import bisect
import json
import os
import sys
from collections import deque

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import symlib  # noqa: E402

import capstone  # noqa: E402
import dcs_sig  # noqa: E402  (symlib puts its folder on sys.path)

MODULES = ["edterrainGraphics41.dll", "metaShader.dll", "dx11backend.dll", "renderer.dll", "edCore.dll"]


class Mod:
    def __init__(self, path, prot):
        self.im = dcs_sig.Image(path)
        self.name = self.im.name
        self.fns = symlib.Funcs(*symlib.functions(self.im), self.im)
        ex = symlib.exclusions(self.im, self.fns, prot)
        self.ranges = sorted(ex["ranges"])
        self.ex_roots = set(ex["roots"])
        self.stops = None
        self.iat = {v: k for k, v in self.im.imports.items()}
        self.cache = {}

    def add_map_ranges(self, mod):
        for e in mod["excluded"]:
            b, n = int(e["begin"], 16), int(e["end"], 16)
            if (b, n) not in self.ranges:
                self.ranges.append((b, n))
            r = self.fns.root_of(b)
            if r is not None:
                self.ex_roots.add(r)
        self.ranges.sort()
        self.stops = None

    def clip(self, b, e):
        """The end of what may be handed to the decoder from b on: e, or where the next protected piece begins. The
        bytes are cut BEFORE they are decoded, an address test on the decoded instruction comes too late."""
        if self.excluded(b):
            return b
        if self.stops is None:
            self.stops = sorted({x for x, _ in self.ranges} | {x for r in self.ex_roots for x, _ in self.fns.parts(r)})
        i = bisect.bisect_right(self.stops, b)
        return min(e, self.stops[i]) if i < len(self.stops) else e

    def excluded(self, rva):
        r = self.fns.root_of(rva)
        return symlib.in_ranges(rva, self.ranges) or (r is not None and r in self.ex_roots)

    def parts(self, f):
        p = self.fns.parts(f)
        if p:
            return p
        # a leaf function without unwind data: up to the first ret / jmp
        stop = self.clip(f, f + 0x400)
        end = f
        for i in self.im._md.disasm(self.im.mem[f:stop], f):
            end = i.address + i.size
            if i.mnemonic in ("ret", "int3") or i.mnemonic == "jmp":
                return [(f, end)]
        # no end before a protected piece: one byte more, so that edges() reports that it runs on into it
        return [(f, stop + 1)] if f < stop < f + 0x400 else [(f, end)] if end > f else []

    def edges(self, f):
        """([(kind, module or None, rva, site)], [(slot, site)]) of one function that is not protected."""
        if f in self.cache:
            return self.cache[f]
        assert not self.excluded(f), "a protected function is never decoded"
        out, virt = [], []
        im = self.im
        for b, e in self.parts(f):
            stop = self.clip(b, e)
            if stop < e:  # protected code inside the function: not decoded, counted as reached
                r = self.fns.root_of(stop)
                out.append(("runs into", self.name, stop if r is None or r == f else r, stop))
            for i in im._md.disasm(im.mem[b:stop], b):
                branch = i.mnemonic in ("call", "jmp") or capstone.CS_GRP_BRANCH_RELATIVE in i.groups
                if branch:
                    op = i.operands[0] if i.operands else None
                    if op is None:
                        continue
                    if op.type == capstone.x86.X86_OP_IMM:
                        t = op.imm
                        r = self.fns.root_of(t)
                        if i.mnemonic == "call" or r != f:
                            if im.in_code(t) and not any(x <= t < y for x, y in self.parts_cached(f)):
                                out.append((i.mnemonic, self.name, t if r is None else r, i.address))
                    elif op.type == capstone.x86.X86_OP_MEM:
                        if op.mem.base == capstone.x86.X86_REG_RIP:
                            t = i.address + i.size + op.mem.disp
                            if t in self.iat:
                                out.append(("import", self.iat[t][0], self.iat[t][1], i.address))
                            else:
                                virt.append((-2, i.address))  # through a global function pointer
                        elif op.mem.index == 0 and op.mem.disp % 8 == 0 and 0 <= op.mem.disp < 0x1000:
                            virt.append((op.mem.disp // 8, i.address))
                        else:
                            virt.append((-3, i.address))
                    elif op.type == capstone.x86.X86_OP_REG:
                        virt.append((-1, i.address))  # call reg (the CFG-less form of a slot or a callback)
                elif i.mnemonic == "lea":
                    t = im.rip_target(i)
                    if t is not None and im.in_code(t) and self.fns.root_of(t) != f:
                        r = self.fns.root_of(t)
                        out.append(("address", self.name, t if r is None else r, i.address))
        self.cache[f] = (out, virt)
        return self.cache[f]

    def parts_cached(self, f):
        return self.fns.parts(f) or [(f, f + 1)]


class World:
    def __init__(self, bin_dir, names, the_map=None):
        prot = symlib.load_protected()
        self.m = {}
        for n in names:
            x = Mod(os.path.join(bin_dir, n), prot)
            if the_map and n in the_map["modules"]:
                x.add_map_ranges(the_map["modules"][n])
            self.m[n.lower()] = x
        self.names = {}
        if the_map:
            for n, mod in the_map["modules"].items():
                for f in mod["functions"]:
                    self.names[(n.lower(), int(f["rva"], 16))] = f["name"]

    def label(self, mod, rva):
        x = self.m.get(mod.lower())
        if x and isinstance(rva, int) and x.excluded(rva):
            return f"{mod}+{rva:#x} <excluded>"
        return f"{mod}+{rva:#x} {self.names.get((mod.lower(), rva), '')}".rstrip()

    def closure(self, roots):
        """(parents {node: (parent, kind, site)}, protected nodes hit, outside imports, virtual sites)."""
        par = {r: None for r in roots}
        q = deque(roots)
        hit, outside, virt = [], set(), []
        while q:
            mod, f = q.popleft()
            x = self.m[mod]
            if x.excluded(f):
                hit.append((mod, f))
                continue
            es, vs = x.edges(f)
            virt += [(mod, f, s, site) for s, site in vs]
            for kind, tm, t, site in es:
                if kind == "import":
                    y = self.m.get(tm.lower())
                    if not y:
                        outside.add(f"{tm}!{t}")
                        continue
                    rva = y.im.exports.get(t)
                    if rva is None or not y.im.in_code(rva):
                        outside.add(f"{tm}!{t}")
                        continue
                    r = y.fns.root_of(rva)
                    n = (tm.lower(), rva if r is None else r)
                else:
                    n = (tm.lower(), t)
                if n not in par:
                    par[n] = ((mod, f), kind, site)
                    q.append(n)
        return par, hit, outside, virt

    def path(self, par, n):
        out = [n]
        while par[out[-1]] is not None:
            out.append(par[out[-1]][0])
        return list(reversed(out))

    def gates(self):
        """Every vtable slot of the set whose closure holds a protected function: [(module, class, slot, target)]."""
        rev = {}
        for mod, x in self.m.items():
            for f in list(x.fns.roots):
                if x.excluded(f):
                    continue
                for kind, tm, t, _ in x.edges(f)[0]:
                    if kind == "import":
                        y = self.m.get(tm.lower())
                        rva = y.im.exports.get(t) if y else None
                        if rva is None:
                            continue
                        r = y.fns.root_of(rva)
                        n = (tm.lower(), rva if r is None else r)
                    else:
                        n = (tm.lower(), t)
                    rev.setdefault(n, set()).add((mod, f))
        back = {(mod, r) for mod, x in self.m.items() for r in x.ex_roots}
        back |= {n for n in rev if self.m[n[0]].excluded(n[1])}  # protected code without unwind data has no root
        q = deque(back)
        while q:
            for p in rev.get(q.popleft(), ()):
                if p not in back:
                    back.add(p)
                    q.append(p)
        out = []
        for mod, x in self.m.items():
            for v in symlib.rtti_vtables(x.im):
                for i, t in enumerate(v["slots"]):
                    r = x.fns.root_of(t)
                    if (mod, t if r is None else r) in back:
                        out.append((mod, v["class"], i, t))
        return back, out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--bin", default=None)
    ap.add_argument("--map", default=None, help="the build's map.json (names, and its excluded ranges)")
    ap.add_argument("--root", action="append", required=True, help="module:rva[=name]")
    ap.add_argument("--json", default=None)
    a = ap.parse_args(argv)
    the_map = json.load(open(a.map, encoding="utf-8")) if a.map else None
    w = World(dcs_sig.dcs_bin_dir(a.bin), MODULES, the_map)
    for mod, x in w.m.items():
        print(f"{x.name}: build {x.im.timestamp:#x}, {len(x.fns.roots)} functions, {len(x.ex_roots)} protected")
    back, gates = w.gates()
    print(f"functions that can reach a protected one by direct edges: {len(back)}; vtable slots among them: {len(gates)}")
    for g in gates:
        print(f"  gate {g[0]} {g[1][:110]} slot {g[2]}")
    gslots = {g[2] for g in gates}
    rc, res = 0, {}
    for spec in a.root:
        s, _, name = spec.partition("=")
        mod, _, rva = s.partition(":")
        root = (mod.lower(), int(rva, 16))
        par, hit, outside, virt = w.closure([root])
        slots = sorted({v[2] for v in virt})
        print(f"\nroot {w.label(*root)} {name}: {len(par)} functions in the closure, {len(outside)} imports left the set, "
              f"virtual slots used {slots}")
        if hit:
            rc = 2
            for h in hit:
                print("  REACHED: " + " -> ".join(w.label(*n) for n in w.path(par, h)))
        else:
            print("  NOT REACHED by direct calls, imports or callbacks")
        same = [v for v in virt if v[2] in gslots]
        print(f"  virtual calls on a slot number a gate also has: {len(same)}")
        for v in same[:60]:
            print(f"    slot {v[2]} at {v[0]}+{v[3]:#x} in {w.label(v[0], v[1])[:150]}")
        res[spec] = {"closure": len(par), "protected_hit": [w.label(*h) for h in hit], "virtual_slots": slots,
                     "outside": sorted(outside), "gate_slot_sites": [[v[2], f"{v[0]}+{v[3]:#x}"] for v in same]}
    if a.json:
        with open(a.json, "w", encoding="utf-8") as f:
            json.dump({"gates": [list(g[:3]) for g in gates], "roots": res}, f, indent=1)
    return rc


if __name__ == "__main__":
    sys.exit(main())
