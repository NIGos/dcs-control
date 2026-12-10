// Offline tests for update-robust S7c: the terrain-side developer counters found by content (slot_resolve.h).
//   TerrainCount / TerrainItems / TerrainItemsIndirect  terrain_count.h, terrain_items.h (render-stage slots)
//   TerrainPhases                                       terrain_phases.h (the update hooked, not timed)
//   EmptySkip / EmptySkipCaller / EmptyOracleItems      empty_skip_live.h, empty_live.h
//   MotionDrain / MotionMip / MotionSpatial             motion_probes.h
//
// On private copies of the installed DLLs (rstest::Image; the install is only read):
//   identity  every lever Ready, every function at the analysed place (2.9.33 = 2.9.32 code), each header's
//             ResolveIn accepts; M0 restamp: the same; M1 a hooked slot function or a callee moved (pointers, callers
//             and .pdata follow): found at its new place; M2 one hashed byte changed: refused, the line names the
//             dependency; M3 a layout value the hook reads (hasInstances' table offset, a phase store displacement, a
//             switch-table entry) changed: refused; Z the zone check's decoder anchor not found: every kWrite
//             dependency of edterrainGraphics41 is Forbidden and the terrain levers refuse (the protection never
//             depends on finding the helper), while the dx11backend / Visualizer probes still resolve;
//   W         the writes go only to the verified slots (8-byte grants); a write past them is a ledger violation.
// Then the payload path on the loader-mapped modules. Included from test_main.cpp after robust_s6_test.h.
#pragma once

#include <string>

namespace rs7ctest {

namespace rg = resolve::gen;
using rstest::Image;
using rstest::Unmasked;
using rw1btest::Hint;
using rw1btest::MoveAll;

void Why(const char* why) {
  if (why && *why) printf("     %s\n", why);
}

struct Imgs {
  Image etg, dx, vis;
  bool ok = false;
  Imgs() { ok = etg.Load(L"edterrainGraphics41.dll") && dx.Load(L"dx11backend.dll") && vis.Load(L"Visualizer.dll"); }
  void Bases(const uint8_t** b) const {
    for (uint8_t m = 0; m < rg::kModuleCount; ++m) b[m] = nullptr;
    b[rg::kedterrainGraphics41] = etg.p, b[rg::kdx11backend] = dx.p, b[rg::kVisualizer] = vis.p;
  }
};

// Every S7c header's resolution in a fresh engine; "" when all accept, else the first refusal (prefixed).
std::string All(Imgs& im, bool items = true) {
  resolve::Engine e(rg::kManifest);
  const uint8_t* b[rg::kModuleCount];
  im.Bases(b);
  slotres::Slot s;
  if (const char* w = terrcount::ResolveIn(e, im.etg.p, &s)) return std::string("terrcount: ") + w;
  if (items) {
    titem::Slots ts;
    const std::string w = titem::ResolveIn(e, im.etg.p, im.dx.p, true, &ts);
    if (!w.empty()) return "titem: " + w;
  }
  const std::string wp = tphase::ResolveIn(e, im.etg.p, &s);
  if (!wp.empty()) return "tphase: " + wp;
  if (const char* w = eolive::ItemsResolveIn(e, im.etg.p, &s)) return std::string("itemt: ") + w;
  if (const char* w = eskiplive::ResolveIn(e, im.etg.p, &s)) return std::string("eskip: ") + w;
  for (const mprobe::Probe& p : mprobe::g_probes)
    if (const char* w = mprobe::ResolveIn(e, p, b, &s)) return std::string("mprobe ") + p.name + ": " + w;
  std::string line;
  if (const char* w = slotres::Lever(e, rg::kLeverEmptySkipCaller, b, &line)) return std::string("caller: ") + w;
  return "";
}

const uint16_t kFns[] = {rg::ETG_terrRender,       rg::ETG_metaMaterialRender, rg::ETG_instancerRender,
                         rg::ETG_instancerGate,    rg::DX_rendererIndirect,    rg::ETG_im2HasInstances,
                         rg::ETG_im2ArgsEntry,     rg::ETG_terrainUpdate,      rg::ETG_terrainUpdateBody,
                         rg::ETG_terrainUpdateTail, rg::ETG_spatialCall,        rg::DX_mipFinalizeCall,
                         rg::VIS_taskDrainCall};

void Identity() {
  {
    Imgs im;
    if (!im.ok) {
      Check(false, "S7c: edterrainGraphics41 / dx11backend / Visualizer mapped");
      return;
    }
    const std::string w = All(im);
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kedterrainGraphics41, im.etg.p, false);
    e.ResolveModule(rg::kdx11backend, im.dx.p, false);
    e.ResolveModule(rg::kVisualizer, im.vis.p, false);
    bool atHints = true;
    for (uint16_t d : kFns) atHints = atHints && e.Dep(d).state == resolve::State::Verified && e.Dep(d).rva == Hint(d);
    bool ready = true;
    for (uint16_t l : {rg::kLeverTerrainCount, rg::kLeverTerrainItems, rg::kLeverTerrainItemsIndirect,
                       rg::kLeverTerrainPhases, rg::kLeverEmptySkip, rg::kLeverEmptySkipCaller,
                       rg::kLeverEmptyOracleItems, rg::kLeverMotionDrain, rg::kLeverMotionMip, rg::kLeverMotionSpatial})
      ready = ready && e.Lever(l).ready;
    Check(w.empty() && atHints && ready,
          "S7c identity: installed DLLs: the ten levers Ready, the thirteen slot functions at the analysed places "
          "(vtables by RTTI, masked hashes, the two InstanceManager2 leaves byte-exact, vt[37]'s switch table, the drain "
          "thunk's import), every header's resolution accepts");
    Why(w.c_str());
  }
  {
    Imgs im;
    im.etg.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    im.dx.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    im.vis.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    const std::string w = All(im);
    Check(w.empty(), "S7c M0: the three modules restamped (the old TerrainItems / TerrainPhases gate 0x6afebe5e "
                     "would refuse): still found and verified");
    Why(w.c_str());
  }
}

void Moves() {
  struct MoveCase {
    uint16_t dep;
    const resolve::FnSig& sig;
    const char* what;
  };
  const MoveCase moves[] = {
      {rg::ETG_terrRender, rg::kSig_ETG_terrRender, "TerrainRenderable::render (slot 6)"},
      {rg::ETG_instancerRender, rg::kSig_ETG_instancerRender, "MetaMaterial_Instancer2 vt[8]"},
      {rg::ETG_terrainUpdateTail, rg::kSig_ETG_terrainUpdateTail, "the terrain update's tail (by call)"},
      {rg::ETG_spatialCall, rg::kSig_ETG_spatialCall, "the build-spatial lambda (slot 2)"},
  };
  for (const MoveCase& m : moves) {
    Imgs im;
    const uint32_t cave = MoveAll(im.etg, Hint(m.dep), m.sig);
    const std::string w = All(im);
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kedterrainGraphics41, im.etg.p, false);
    Check(cave && w.empty() && e.Dep(m.dep).rva == cave,
          (std::string("S7c M1: ") + m.what + " moved: found at its new place, every lever verified").c_str());
    Why(w.c_str());
  }
  {
    Imgs im;
    const uint32_t cave = MoveAll(im.dx, Hint(rg::DX_mipFinalizeCall), rg::kSig_DX_mipFinalizeCall);
    const std::string w = All(im);
    Check(cave && w.empty(), "S7c M1: dx11backend's mip finalize lambda moved: found, verified");
    Why(w.c_str());
  }
}

// One mutation; the refusal must come from `who` and name `needle`.
void Refused(const char* what, const char* needle, void (*mutate)(Imgs&)) {
  Imgs im;
  mutate(im);
  const std::string w = All(im);
  Check(!w.empty() && w.find(needle) != std::string::npos, what);
  Why(w.c_str());
}

void Mutations() {
  Refused("S7c M2: a hashed byte of the terrain update body changed: TerrainPhases refused, the line names it",
          "etg.terrainGraphicsImpl4.updateBody", [](Imgs& im) {
            im.etg.p[Hint(rg::ETG_terrainUpdateBody) + Unmasked(rg::kSig_ETG_terrainUpdateBody, 0x80)] ^= 0x01;
          });
  Refused("S7c M2: a hashed byte of TerrainRenderable::render changed: refused, the line names it",
          "etg.terrainRenderable.render", [](Imgs& im) {
            im.etg.p[Hint(rg::ETG_terrRender) + Unmasked(rg::kSig_ETG_terrRender, 0x30)] ^= 0x01;
          });
  Refused("S7c M2: a hashed byte of the mip finalize lambda changed: its probe refused, named",
          "dx.decMipmapFinalize.call", [](Imgs& im) {
            im.dx.p[Hint(rg::DX_mipFinalizeCall) + Unmasked(rg::kSig_DX_mipFinalizeCall, 0x10)] ^= 0x01;
          });
  // M3: layout values the hooks read.
  Refused("S7c M3: hasInstances reads its (v, sub) table at +0xe8 instead of +0xe0: EmptySkip refused (leaf differs)",
          "etg.instanceManager2.hasInstances", [](Imgs& im) {
            uint8_t* p = im.etg.p + Hint(rg::ETG_im2HasInstances);
            for (int i = 0; i < 40; ++i)
              if (p[i] == 0x49 && p[i + 1] == 0x8b && p[i + 2] == 0x81 && p[i + 3] == 0xe0) {
                p[i + 3] = 0xe8;
                break;
              }
          });
  Refused("S7c M3: the update stores phase B's duration at another offset (+0x18f0 -> +0x18f8): TerrainPhases refused",
          "etg.terrainGraphicsImpl4.updateBody", [](Imgs& im) {
            uint8_t* p = im.etg.p + Hint(rg::ETG_terrainUpdateBody);
            const uint32_t n = rg::kSig_ETG_terrainUpdateBody.len;
            for (uint32_t i = 0; i + 9 <= n; ++i)  // movsd [r14+0x18f0], xmm0
              if (p[i] == 0xf2 && p[i + 1] == 0x41 && p[i + 2] == 0x0f && p[i + 3] == 0x11 && p[i + 5] == 0xf0 &&
                  p[i + 6] == 0x18 && p[i + 7] == 0 && p[i + 8] == 0) {
                p[i + 5] = 0xf8;
                break;
              }
          });
  Refused("S7c M3: a case of DX11Renderer vt[37]'s switch table points elsewhere: TerrainItems' indirect hook refused",
          "switch table", [](Imgs& im) {
            const resolve::FnSig& s = rg::kSig_DX_rendererIndirect;
            for (uint16_t i = s.maskCount; i-- > 0;)
              if (s.masks[i].kind == 4) {
                uint32_t v;
                memcpy(&v, im.dx.p + Hint(rg::DX_rendererIndirect) + s.masks[i].at, 4);
                v += 4;
                memcpy(im.dx.p + Hint(rg::DX_rendererIndirect) + s.masks[i].at, &v, 4);
                break;
              }
          });
  Refused("S7c M3: the drain thunk jumps through another import slot: its probe refused",
          "make_render_thread_tasks", [](Imgs& im) {
            int32_t d;
            uint8_t* p = im.vis.p + Hint(rg::VIS_taskDrainCall) + 11;
            memcpy(&d, p, 4);
            d += 8;
            memcpy(p, &d, 4);
          });
}

// Z: the zone check cannot be located (its decoder anchor's .pdata extent shortened by one byte in the private copy:
// no byte of the check itself is changed, not even here): every kWrite dependency of edterrainGraphics41 is Forbidden,
// so every terrain lever refuses; the other modules' probes are unaffected.
bool HideAnchor(Image& img, uint32_t fn) {
  const IMAGE_DATA_DIRECTORY& dd = img.Nt()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
  auto* rf = reinterpret_cast<IMAGE_RUNTIME_FUNCTION_ENTRY*>(img.p + dd.VirtualAddress);
  for (size_t i = 0; i < dd.Size / sizeof(*rf); ++i)
    if (rf[i].BeginAddress == fn) {
      rf[i].EndAddress -= 1;
      return true;
    }
  return false;
}
void Zone() {
  Imgs im;
  const bool hidden = HideAnchor(im.etg, Hint(rg::ETG_zoneDecoder));
  resolve::Engine e(rg::kManifest);
  e.ResolveModule(rg::kedterrainGraphics41, im.etg.p, false);
  bool forbidden = true;
  for (uint16_t d : {rg::ETG_terrRender, rg::ETG_metaMaterialRender, rg::ETG_instancerRender, rg::ETG_im2HasInstances,
                     rg::ETG_terrainUpdate, rg::ETG_spatialCall})
    forbidden = forbidden && e.Dep(d).state == resolve::State::Forbidden;
  const uint8_t* b[rg::kModuleCount];
  im.Bases(b);
  slotres::Slot s;
  int refused = 0;
  std::string first;
  auto note = [&](const char* w) {
    if (w && *w) {
      ++refused;
      if (first.empty()) first = w;
    }
  };
  {
    resolve::Engine x(rg::kManifest);
    note(terrcount::ResolveIn(x, im.etg.p, &s));
    titem::Slots ts;
    note(titem::ResolveIn(x, im.etg.p, im.dx.p, false, &ts).c_str());
    note(tphase::ResolveIn(x, im.etg.p, &s).c_str());
    note(eolive::ItemsResolveIn(x, im.etg.p, &s));
    note(eskiplive::ResolveIn(x, im.etg.p, &s));
    note(mprobe::ResolveIn(x, mprobe::g_probes[2], b, &s));
  }
  resolve::Engine y(rg::kManifest);
  const bool othersOk = !mprobe::ResolveIn(y, mprobe::g_probes[0], b, &s) && !mprobe::ResolveIn(y, mprobe::g_probes[1], b, &s);
  Check(hidden && forbidden && refused == 6 && first.find("forbidden") != std::string::npos && othersOk,
        "S7c Z: the zone check's decoder not found: every hooked / timed edterrainGraphics41 function Forbidden, all six "
        "terrain instruments refuse; the Visualizer / dx11backend probes still resolve");
  Why(first.c_str());
}

// W: the slots written are exactly the verified 8-byte grants (recording write path on a private image).
std::vector<void**> g_hooked;
bool RecordHook(void** slot, void*, void**) {
  g_hooked.push_back(slot);
  return true;
}
void Ledger() {
  Imgs im;
  auto* savedHook = resolve::ledger::g_hookSlot;
  resolve::ledger::g_hookSlot = &RecordHook;
  resolve::ledger::Reset();
  resolve::ledger::g_on = true;
  g_hooked.clear();
  resolve::Engine e(rg::kManifest);
  titem::Slots ts;
  slotres::Slot ph, has;
  const bool resolved = titem::ResolveIn(e, im.etg.p, im.dx.p, true, &ts).empty() &&
                        tphase::ResolveIn(e, im.etg.p, &ph).empty() && !eskiplive::ResolveIn(e, im.etg.p, &has);
  bool hooked = resolved;
  for (const slotres::Slot* x : {&ts.terr, &ts.mat, &ts.inst, &ts.ind, &ph, &has})
    hooked = hooked && slotres::Hook(*x, reinterpret_cast<void*>(&RecordHook), nullptr);
  const uint8_t* want[] = {
      im.etg.p + e.Dep(rg::ETG_terrRenderableVtbl).rva + 6 * 8, im.etg.p + e.Dep(rg::ETG_metaMaterialVtbl).rva + 8 * 8,
      im.etg.p + e.Dep(rg::ETG_instancerVtbl).rva + 8 * 8,      im.dx.p + e.Dep(rg::DX_rendererVtbl).rva + 37 * 8,
      im.etg.p + e.Dep(rg::ETG_terrainImplVtbl).rva + 2 * 8,    im.etg.p + e.Dep(rg::ETG_periphLodVtbl).rva + 30 * 8};
  bool exact = g_hooked.size() == 6;
  for (size_t i = 0; exact && i < 6; ++i) exact = reinterpret_cast<const uint8_t*>(g_hooked[i]) == want[i];
  const bool sized = ts.terr.grant.size() == 8 && has.grant.size() == 8 && ph.grant.size() == 8;
  const bool outside = !resolve::ledger::Check(want[0] + 8, 8);  // the next slot: no grant
  const bool emptyRefused = !slotres::Hook(slotres::Slot{}, reinterpret_cast<void*>(&RecordHook), nullptr);
  const uint64_t violations = resolve::ledger::g_violations.load();
  resolve::ledger::g_on = false;
  resolve::ledger::Reset();
  resolve::ledger::g_hookSlot = savedHook;
  Check(resolved && hooked && exact && sized && outside && emptyRefused && violations == 1,
        "S7c W: the six slots written are exactly the verified vtable entries (8-byte grants); a write past them is a "
        "ledger violation, an empty slot writes nothing");
}

// The payload path on the loader-mapped modules (relocated pointers).
void Payload() {
  HMODULE etg = dcsinstall::LoadBinary(L"edterrainGraphics41.dll");
  HMODULE dx = dcsinstall::LoadBinary(L"dx11backend.dll");
  HMODULE vis = dcsinstall::LoadBinary(L"Visualizer.dll");
  if (etg && dx && vis) {
    std::string line;
    bool ready = true;
    for (uint16_t l : {rg::kLeverTerrainCount, rg::kLeverTerrainItems, rg::kLeverTerrainItemsIndirect,
                       rg::kLeverTerrainPhases, rg::kLeverEmptySkip, rg::kLeverEmptySkipCaller,
                       rg::kLeverEmptyOracleItems, rg::kLeverMotionDrain, rg::kLeverMotionMip, rg::kLeverMotionSpatial}) {
      const char* w = slotres::PayloadLever(l, &line);
      if (w) Why(w);
      ready = ready && !w;
    }
    const slotres::Slot s = slotres::PayloadAt(rg::ETG_terrRender);
    Check(ready && s.ok() && s.fn == reinterpret_cast<uint8_t*>(etg) + Hint(rg::ETG_terrRender),
          "S7c: on the loader-mapped edterrainGraphics41 / dx11backend / Visualizer the payload's engine verifies the "
          "ten levers (relocated vtables), TerrainRenderable vt[6] at its place");
  } else {
    Check(false, "S7c: edterrainGraphics41, dx11backend and Visualizer loaded (payload)");
  }
  for (HMODULE h : {etg, dx, vis})
    if (h) FreeLibrary(h);
}

void Run() {
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;  // never the user's folder from a test
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("update-robust S7c (terrain counters, empty skip, motion probes)");
  } else {
    Identity();
    Moves();
    Mutations();
    Zone();
    Ledger();
    Payload();
  }
  resolve::cache::g_disabled = saved;
}

}  // namespace rs7ctest
