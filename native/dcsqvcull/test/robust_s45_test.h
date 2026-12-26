// Offline tests for update-robust wave 1, streams S4 (Scene) + S5 (dx11backend): the shipped levers found by content.
//
// On private copies of the installed Scene.dll and dx11backend.dll (resolve_test.h's rstest::Image; the install is
// only read), each lever's resolution is compared with the analysed build's RVAs (the old fixed tables, now oracles)
// and then mutated:
//   ShadowRecorder sort sites (shadow_rec.h ResolveSortIn): M0 restamp, M1 the sort function moved (its three callers
//     retargeted), M2 a byte of the sort function / of the twin-shaped second caller / next to a site changed,
//     M4 a second call site of the same shape calling the sort function -> refused.
//   Recorders' render-target class (shadow_rec.h InnerRtIn): clean, slot 8 changed, slot 4 changed.
//   SplitFilter (split_filter.h ResolveIn): M0, M1 ApplyPassBlock moved and DX11Renderer::draw moved (its export,
//     .pdata and switch table follow), M2 a byte of ApplyPassBlock / a topology call's slot / a switch-table entry,
//     M4 ApplyPassBlock's head pattern twice, W only the resolved sites and table entries are granted.
//   setShaderResources call sites (srv_span_count.h ResolveIn): clean, M2.
//   CostWeights' Scene partition code (part_weights.h SceneIn): clean, M1 (a function moved), M2.
//   FrameHeapSlabs (frame_heap.h EdCoreIn): clean, M0, M2 (cursor field, reset_memory), an internal reset call.
// Then the payload path on the loader-mapped modules (relocated): the same places through the payload's engine.
// Included from part_resolve.cpp and part_view.cpp after resolve_test.h.
#pragma once

#include <string>
#include <vector>

namespace rs45test {

namespace rg = resolve::gen;
using rstest::Image;
using rstest::Unmasked;

// A function moved to a new code section: its body copied with every outside rel32 / RIP displacement and every
// image-relative value (mask kind 4) fixed, its .pdata entries (chained unwind parents too) and the export naming it
// moved, every E8 / E9 reaching it retargeted, the old body destroyed. The new RVA, 0 when no room.
uint32_t Move(Image& img, uint32_t f, const resolve::FnSig& sig, int* callers = nullptr) {
  const uint32_t cave = img.AddCave(sig.len + 0x100);
  if (!cave) return 0;
  const int64_t delta = static_cast<int64_t>(cave) - f;
  memcpy(img.p + cave, img.p + f, sig.len);
  for (uint16_t i = 0; i < sig.maskCount; ++i) {
    const resolve::Mask& m = sig.masks[i];
    if (m.len != 4 || m.kind == resolve::kExtract) continue;
    int32_t d;
    memcpy(&d, img.p + f + m.at, 4);
    if (m.kind == 4) {
      d = static_cast<int32_t>(d + delta);  // image-relative: moves with the function
    } else {
      const int64_t target = static_cast<int64_t>(f) + m.at + 4 + m.tail + d;
      d = static_cast<int32_t>(target - (static_cast<int64_t>(cave) + m.at + 4 + m.tail));
    }
    memcpy(img.p + cave + m.at, &d, 4);
  }
  const int n = img.Retarget(f, cave, f, f + sig.len);
  if (callers) *callers = n;
  IMAGE_NT_HEADERS64* nt = img.Nt();
  auto* rf = reinterpret_cast<IMAGE_RUNTIME_FUNCTION_ENTRY*>(
      img.p + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].VirtualAddress);
  const size_t count = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].Size / sizeof(*rf);
  std::vector<uint32_t> fixedUnwind;
  auto in = [&](uint32_t r) { return r >= f && r < f + sig.len; };
  for (size_t i = 0; i < count; ++i) {
    if (!in(rf[i].BeginAddress)) continue;
    rf[i].BeginAddress = static_cast<DWORD>(rf[i].BeginAddress + delta);
    rf[i].EndAddress = static_cast<DWORD>(rf[i].EndAddress + delta);
    const uint32_t u = rf[i].UnwindData;
    if (std::find(fixedUnwind.begin(), fixedUnwind.end(), u) != fixedUnwind.end()) continue;
    fixedUnwind.push_back(u);
    if (!((img.p[u] >> 3) & UNW_FLAG_CHAININFO)) continue;
    auto* chained = reinterpret_cast<IMAGE_RUNTIME_FUNCTION_ENTRY*>(img.p + u + 4 + ((img.p[u + 2] + 1) & ~1) * 2);
    if (in(chained->BeginAddress)) {
      chained->BeginAddress = static_cast<DWORD>(chained->BeginAddress + delta);
      chained->EndAddress = static_cast<DWORD>(chained->EndAddress + delta);
    }
  }
  const IMAGE_DATA_DIRECTORY& ed = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
  if (ed.Size) {
    auto* exp = reinterpret_cast<IMAGE_EXPORT_DIRECTORY*>(img.p + ed.VirtualAddress);
    auto* fns = reinterpret_cast<DWORD*>(img.p + exp->AddressOfFunctions);
    for (DWORD i = 0; i < exp->NumberOfFunctions; ++i)
      if (fns[i] == f) fns[i] = cave;
  }
  memset(img.p + f, 0xCC, sig.len);
  return cave;
}

// ---------------------------------------------------------------------------
// S4: Scene's sort call sites (ShadowRecorder, GBufferRecorder, the dev counters)
// ---------------------------------------------------------------------------

bool SortAt(const shrec::SortResolved& r, uint32_t fn, const uint32_t (&sites)[3]) {
  return r.fn == fn && r.sites[0] == sites[0] && r.sites[1] == sites[1] && r.sites[2] == sites[2] && r.grant[0].ok() &&
         r.grant[1].ok() && r.grant[2].ok();
}
const char* Sort(Image& img, shrec::SortResolved* r) {
  resolve::Engine e(rg::kManifest);
  return shrec::ResolveSortIn(e, img.p, r);
}

void SceneSort() {
  const uint32_t kFn = shrec::kSortRva;
  const uint32_t kAt[3] = {shrec::kSortSites[0].rva, shrec::kSortSites[1].rva, shrec::kSortSites[2].rva};
  {
    Image img;
    if (!img.Load(L"Scene.dll")) {
      Check(false, "S4: Scene.dll mapped");
      return;
    }
    shrec::SortResolved r;
    const char* why = Sort(img, &r);
    Check(!why && SortAt(r, kFn, kAt),
          "S4 shadow recorder: installed Scene.dll: the sort function (through its unique caller, its twin left out) "
          "and its three call sites resolve at the analysed RVAs (old kSortRva / kSortSites), each with a grant");
    if (why) printf("     %s\n", why);
    // The grants cover the 5 call bytes, nothing around them.
    Check(!why && r.grant[1].Covers(img.p + kAt[1], 5) && !r.grant[1].Covers(img.p + kAt[1] - 1, 5) &&
              r.grant[0].size() == 5,
          "S4 shadow recorder: each site's grant is exactly its 5 call bytes");
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x00a5a5a5u;
    shrec::SortResolved r;
    Check(!Sort(img, &r) && SortAt(r, kFn, kAt), "S4 M0: Scene.dll restamped: same places, ready");
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    int callers = 0;
    const uint32_t cave = Move(img, kFn, rg::kSig_SC_sort, &callers);
    shrec::SortResolved r;
    const char* why = Sort(img, &r);
    Check(cave && callers == 3 && !why && SortAt(r, cave, kAt),
          "S4 M1: the sort function moved to a new code section (its 3 callers retargeted): found at its new place "
          "through its caller, the sites verified against it");
    if (why) printf("     %s\n", why);
  }
  struct M2 {
    uint32_t rva;
    const resolve::FnSig* sig;
    uint32_t from;
    const char* what;
  };
  const M2 m2[] = {
      {kFn, &rg::kSig_SC_sort, 0x40, "S4 M2: one byte of the sort function changed: refused"},
      {0x171e0, &rg::kSig_SC_sortCaller1, 0x10, "S4 M2: one byte of the second caller (twin-shaped) changed: refused"},
      {0xfd40, &rg::kSig_SC_sortCaller0, 0x20, "S4 M2: one byte of the first caller changed: refused"},
  };
  for (const M2& m : m2) {
    Image img;
    img.Load(L"Scene.dll");
    const uint32_t off = Unmasked(*m.sig, m.from);
    img.p[m.rva + off] ^= 0x08;
    shrec::SortResolved r;
    const char* why = Sort(img, &r);
    Check(off && why != nullptr && !r.grant[0].ok(), m.what);
    if (why) printf("     %s\n", why);
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    img.p[kAt[2] + 6] ^= 0x01;  // inside the third site's pattern, after the call
    shrec::SortResolved r;
    Check(Sort(img, &r) != nullptr, "S4 M2: the bytes after the third sort call changed: refused");
  }
  {
    // M4: a second place with site 1's shape that calls the sort function too: never "the first one".
    Image img;
    img.Load(L"Scene.dll");
    const uint32_t cave = img.AddCave(0x100);
    if (cave) {
      memcpy(img.p + cave + 0x10, img.p + kAt[1] - 8, 21);
      const int32_t rel = static_cast<int32_t>(kFn - (cave + 0x10 + 8 + 5));
      memcpy(img.p + cave + 0x10 + 9, &rel, 4);
    }
    shrec::SortResolved r;
    const char* why = Sort(img, &r);
    Check(cave && why != nullptr, "S4 M4: the second site's shape twice, both calling the sort: refused");
    if (why) printf("     %s\n", why);
  }
}

void InnerRt() {
  {
    Image img;
    if (!img.Load(L"dx11backend.dll")) {
      Check(false, "S4: dx11backend.dll mapped");
      return;
    }
    resolve::Engine e(rg::kManifest);
    Check(shrec::InnerRtIn(e, img.p) == shrec::kInnerRtVtbl,
          "S4 recorders: DX11TextureInternalImpl by RTTI at the analysed 0xb28d8, slot 8 by its masked hash, slot 4 "
          "by its bytes");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[0x33f70 + Unmasked(rg::kSig_DX_innerRtGenMips, 0x10)] ^= 0x01;
    resolve::Engine e(rg::kManifest);
    Check(shrec::InnerRtIn(e, img.p) == 0, "S4 recorders M2: slot 8 (generate mips once) changed: refused");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    uint64_t p4;
    memcpy(&p4, img.p + shrec::kInnerRtVtbl + 32, 8);
    const uint32_t r4 = resolve::pe::PtrToRva(img.p, p4);
    if (r4) img.p[r4 + 2] ^= 0x08;  // mov eax, [rcx+0x50] -> [rcx+0x58]
    resolve::Engine e(rg::kManifest);
    Check(r4 && shrec::InnerRtIn(e, img.p) == 0, "S4 recorders M2: slot 4's getter reads another field: refused");
  }
}

// CostWeights: Scene's partition code.
void CostWeights() {
  {
    Image img;
    if (!img.Load(L"Scene.dll")) {
      Check(false, "S4: Scene.dll mapped (cost weights)");
      return;
    }
    resolve::Engine e(rg::kManifest);
    const char* why = partw::SceneIn(e, img.p);
    Check(!why && e.Dep(rg::SC_partitionFill0).rva == 0x17740 && e.Dep(rg::SC_partitionFill1).rva == 0x17be0 &&
              e.Dep(rg::SC_collectObjects).rva == 0x1fe40,
          "S4 cost weights: installed Scene.dll: the two weight-filling functions and collectSceneObjectsRenderables "
          "verified by their masked hash at the analysed RVAs");
    if (why) printf("     %s\n", why);
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    const uint32_t cave = Move(img, 0x17be0, rg::kSig_SC_partitionFill1);
    resolve::Engine e(rg::kManifest);
    Check(cave && !partw::SceneIn(e, img.p) && e.Dep(rg::SC_partitionFill1).rva == cave,
          "S4 cost weights M1: a weight-filling function moved: found by its signature at its new place");
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    img.p[0x1fe40 + Unmasked(rg::kSig_SC_collectObjects, 0x7d0)] ^= 0x01;  // near the weight multiply (0x20618)
    resolve::Engine e(rg::kManifest);
    const char* why = partw::SceneIn(e, img.p);
    Check(why && strstr(why, "scene.collectObjects") != nullptr,
          "S4 cost weights M2: one byte of collectSceneObjectsRenderables changed: refused, the line names it");
    if (why) printf("     %s\n", why);
  }
}

// ---------------------------------------------------------------------------
// S5: frame heap slabs (edCore)
// ---------------------------------------------------------------------------

void FrameHeap() {
  uint32_t get = 0, reset = 0;
  {
    Image img;
    if (!img.Load(L"edCore.dll")) {
      Check(false, "S5: edCore.dll mapped");
      return;
    }
    resolve::Engine e(rg::kManifest);
    const char* why = frameheap::EdCoreIn(e, img.p);
    get = e.Dep(rg::ED_quickGetMemory).rva, reset = e.Dep(rg::ED_resetMemory).rva;
    Check(!why && get == 0x20e40 && reset == 0x20f10,
          "S5 frame heap: installed edCore: quick_get_memory's position-free body (cursor +0x18, limit +0x10) and "
          "reset_memory's masked hash verified at the analysed exports, no internal reset call");
    if (why) printf("     %s\n", why);
  }
  {
    Image img;
    img.Load(L"edCore.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x10101010u;
    resolve::Engine e(rg::kManifest);
    Check(!frameheap::EdCoreIn(e, img.p), "S5 frame heap M0: edCore restamped: verified");
  }
  {
    Image img;
    img.Load(L"edCore.dll");
    img.p[get + 13] = 0x20;  // lock xadd [rcx+0x18] -> [rcx+0x20]: the cursor moved
    resolve::Engine e(rg::kManifest);
    Check(get && frameheap::EdCoreIn(e, img.p) != nullptr,
          "S5 frame heap M2: quick_get_memory's cursor field changed: refused");
  }
  {
    Image img;
    img.Load(L"edCore.dll");
    img.p[reset + Unmasked(rg::kSig_ED_resetMemory, 0x20)] ^= 0x01;
    resolve::Engine e(rg::kManifest);
    Check(reset && frameheap::EdCoreIn(e, img.p) != nullptr, "S5 frame heap M2: reset_memory changed: refused");
  }
  {
    Image img;
    img.Load(L"edCore.dll");
    const uint32_t cave = img.AddCave(0x100);
    if (cave) {
      img.p[cave + 0x10] = 0xE8;
      const int32_t rel = static_cast<int32_t>(reset - (cave + 0x10 + 5));
      memcpy(img.p + cave + 0x11, &rel, 4);
    }
    resolve::Engine e(rg::kManifest);
    const char* why = frameheap::EdCoreIn(e, img.p);
    Check(cave && why && strstr(why, "calls reset_memory itself") != nullptr,
          "S5 frame heap: edCore calling reset_memory itself (a reset the import hooks miss): refused");
  }
}

// ---------------------------------------------------------------------------
// S5: split filter
// ---------------------------------------------------------------------------

const char* Sf(Image& img, sfilt::Resolved* r) {
  resolve::Engine e(rg::kManifest);
  return sfilt::ResolveIn(e, img.p, r);
}
// The resolved sites and tables are the analysed ones (sfilt::kSites / kTables, the same order), each sites' RVA
// shifted by `shift` for the sites of the function moved from [from, from + len).
bool SfAt(const sfilt::Resolved& r, uint32_t from = 0, uint32_t len = 0, int64_t shift = 0) {
  const int ns = static_cast<int>(sizeof(sfilt::kSites) / sizeof(sfilt::kSites[0]));
  const int nt = static_cast<int>(sizeof(sfilt::kTables) / sizeof(sfilt::kTables[0]));
  if (r.siteCount != ns || r.tableCount != nt) return false;
  for (int i = 0; i < ns; ++i) {
    const uint32_t want = sfilt::kSites[i].rva + ((sfilt::kSites[i].rva >= from && sfilt::kSites[i].rva < from + len)
                                                      ? static_cast<uint32_t>(shift)
                                                      : 0u);
    if (r.sites[i].rva != want || r.sites[i].op != sfilt::kSites[i].op || !r.siteGrant[i].ok() ||
        r.siteGrant[i].size() != 6)
      return false;
  }
  for (int i = 0; i < nt; ++i)
    if (r.tables[i].rva != sfilt::kTables[i].rva || r.tables[i].op != sfilt::kTables[i].op || !r.tableGrant[i].ok())
      return false;
  return true;
}

void SplitFilter() {
  {
    Image img;
    if (!img.Load(L"dx11backend.dll")) {
      Check(false, "S5: dx11backend.dll mapped");
      return;
    }
    sfilt::Resolved r;
    const char* why = Sf(img, &r);
    Check(!why && SfAt(r),
          "S5 split filter: installed dx11backend: the 14 call sites (ApplyPassBlock, draw, setVertexBuffers) and the "
          "6 FX call-table entries resolve at the analysed RVAs (old kSites / kTables), each with a grant");
    if (why) printf("     %s\n", why);
    // W: the ledger accepts the sites' and entries' bytes only.
    resolve::ledger::Reset();
    resolve::ledger::g_on = true;
    for (int i = 0; i < r.siteCount; ++i) resolve::ledger::Register(r.siteGrant[i]);
    for (int i = 0; i < r.tableCount; ++i) resolve::ledger::Register(r.tableGrant[i]);
    bool inside = true;
    for (int i = 0; i < r.siteCount; ++i) inside = inside && resolve::ledger::Check(img.p + r.sites[i].rva, 6);
    for (int i = 0; i < r.tableCount; ++i) inside = inside && resolve::ledger::Check(img.p + r.tables[i].rva, 8);
    const bool after = !resolve::ledger::Check(img.p + r.sites[0].rva + 6, 1);
    const bool srvEntry = !resolve::ledger::Check(img.p + r.tables[0].rva + 0x18, 8);  // the SRV entry: not ours
    const uint64_t violations = resolve::ledger::g_violations.load();
    resolve::ledger::g_on = false;
    resolve::ledger::Reset();
    Check(!why && inside && after && srvEntry && violations == 2,
          "S5 split filter W: only the resolved sites' 6 bytes and the SetShader / SetConstantBuffers / SetSamplers "
          "entries are granted (the byte after a site and the SRV entry are ledger violations)");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.Nt()->FileHeader.TimeDateStamp += 7;
    sfilt::Resolved r;
    Check(!Sf(img, &r) && SfAt(r), "S5 split filter M0: dx11backend restamped: same places, ready");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    const uint32_t apb = 0x67f90;
    const uint32_t cave = Move(img, apb, rg::kSig_DX_applyPassBlock);
    sfilt::Resolved r;
    const char* why = Sf(img, &r);
    Check(cave && !why && SfAt(r, apb, rg::kSig_DX_applyPassBlock.len, static_cast<int64_t>(cave) - apb),
          "S5 split filter M1: ApplyPassBlock moved to a new code section: found by its pattern there, its three "
          "sites at the same offsets in it");
    if (why) printf("     %s\n", why);
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    const uint32_t draw = 0x14870;
    const uint32_t cave = Move(img, draw, rg::kSig_DX_draw);
    sfilt::Resolved r;
    const char* why = Sf(img, &r);
    Check(cave && !why && SfAt(r, draw, rg::kSig_DX_draw.len, static_cast<int64_t>(cave) - draw),
          "S5 split filter M1: DX11Renderer::draw moved (export, .pdata chain, switch table follow): found by its "
          "export, its nine topology sites at the same offsets, the switch verified relative to it");
    if (why) printf("     %s\n", why);
  }
  struct M2 {
    uint32_t rva;
    uint8_t x;
    const char* what;
  };
  const M2 m2[] = {
      {0x67f90 + Unmasked(rg::kSig_DX_applyPassBlock, 0x100), 0x04,
       "S5 split filter M2: one byte of ApplyPassBlock changed: refused"},
      {0x14a13 + 2, 0x08, "S5 split filter M2: a topology call reaches another context slot: refused"},
      {0x14cd4 + 4, 0x01, "S5 split filter M2: a PRIMTYPE switch-table entry changed (masked in the hash): refused"},
      {0x68470 + Unmasked(rg::kSig_DX_applyShaderBlock, 0x200), 0x02,
       "S5 split filter M2: one byte of ApplyShaderBlock changed: refused"},
      {0x1ad61 + 2, 0x08, "S5 split filter M2: an input-layout call reaches another slot: refused"},
  };
  for (const M2& m : m2) {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[m.rva] ^= m.x;
    sfilt::Resolved r;
    const char* why = Sf(img, &r);
    Check(why != nullptr && r.siteCount == 0, m.what);
    if (why) printf("     %s\n", why);
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    const uint32_t cave = img.AddCave(0x1000);
    if (cave) memcpy(img.p + cave + 0x20, img.p + 0x67f90, 0x40);
    sfilt::Resolved r;
    const char* why = Sf(img, &r);
    Check(cave && why && strstr(why, "ambiguous") != nullptr,
          "S5 split filter M4: ApplyPassBlock's head pattern twice: ambiguous, refused");
  }
}

void SrvSites() {
  {
    Image img;
    if (!img.Load(L"dx11backend.dll")) {
      Check(false, "S5: dx11backend.dll mapped (srv)");
      return;
    }
    resolve::Engine e(rg::kManifest);
    srvspan::Resolved r;
    const char* why = srvspan::ResolveIn(e, img.p, &r);
    Check(!why && r.fn == srvspan::kFn && r.sites[0] == srvspan::kSites[0] && r.sites[1] == srvspan::kSites[1] &&
              r.grant[0].size() == 5 && r.grant[1].size() == 5,
          "S5 setShaderResources: by its export and masked hash at the analysed 0x1ac20, its two calls in "
          "ApplyShaderBlock at the analysed sites, each with a 5-byte grant");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[srvspan::kFn + Unmasked(rg::kSig_DX_setShaderResources, 0x30)] ^= 0x01;
    resolve::Engine e(rg::kManifest);
    srvspan::Resolved r;
    Check(srvspan::ResolveIn(e, img.p, &r) != nullptr, "S5 setShaderResources M2: one byte changed: refused");
  }
  // W-18 (SrvTailTrim): the call sites are what the trim patches; ApplyShaderBlock's hash masks their rel32, so a call
  // that no longer reaches setShaderResources must be refused by the call-site count, not by the hash.
  uint32_t sites[2] = {}, asb = 0;
  {
    Image img;
    img.Load(L"dx11backend.dll");
    resolve::Engine e(rg::kManifest);
    srvspan::Resolved r;
    if (!srvspan::ResolveIn(e, img.p, &r)) {
      sites[0] = r.sites[0], sites[1] = r.sites[1];
      asb = r.sites[0] - rg::kSrvSites[0];
    }
  }
  for (int k = 0; k < 2 && asb; ++k) {
    Image img;
    img.Load(L"dx11backend.dll");
    const int32_t d = static_cast<int32_t>(asb - (sites[k] + 5));  // the call now reaches ApplyShaderBlock itself
    memcpy(img.p + sites[k] + 1, &d, 4);
    resolve::Engine e(rg::kManifest);
    srvspan::Resolved r;
    Check(srvspan::ResolveIn(e, img.p, &r) != nullptr,
          k ? "S5 setShaderResources M3b: the second ApplyShaderBlock call retargeted: refused (SrvTailTrim, span "
              "counter)"
            : "S5 setShaderResources M3a: the first ApplyShaderBlock call retargeted: refused (SrvTailTrim, span "
              "counter)");
  }
}

// SkipSameConstantUpload (dev): DX11ConstantBuffer::update.
void ConstantUpload() {
  {
    Image img;
    if (!img.Load(L"dx11backend.dll")) return;
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kdx11backend, img.p, false);
    Check(e.Lever(rg::kLeverConstantUpload).ready && e.Dep(rg::DX_constantBufferVtbl).rva == cbupload::kVtableRva &&
              e.Dep(rg::DX_constantBufferUpdate).rva == 0xb970,
          "S5 constant upload: DX11ConstantBuffer by RTTI at the analysed 0xb1358, update (slot 2) by its masked hash");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[0xb970 + Unmasked(rg::kSig_DX_constantBufferUpdate, 0x20)] ^= 0x01;
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kdx11backend, img.p, false);
    Check(!e.Lever(rg::kLeverConstantUpload).ready, "S5 constant upload M2: update changed: refused");
  }
}

// The payload path on the modules the loader maps (relocated): the payload's engine, the same places.
void Payload() {
  HMODULE dx = dcsinstall::LoadBinary(L"dx11backend.dll");
  HMODULE sc = dcsinstall::LoadBinary(L"Scene.dll");
  if (!dx || !sc) {
    Check(false, "S4/S5: dx11backend.dll and Scene.dll loaded (payload)");
    if (dx) FreeLibrary(dx);
    if (sc) FreeLibrary(sc);
    return;
  }
  auto* d = reinterpret_cast<uint8_t*>(dx);
  auto* s = reinterpret_cast<uint8_t*>(sc);
  // Split filter: CheckDcs makes the resolved places the patched ones.
  const sfilt::Site* savedSites = sfilt::g_sites;
  const int savedSiteCount = sfilt::g_siteCount;
  const sfilt::TableEntry* savedTables = sfilt::g_tables;
  const int savedTableCount = sfilt::g_tableCount;
  const char* why = sfilt::CheckDcs(d);
  bool same = !why && sfilt::g_granted && sfilt::g_siteCount == savedSiteCount && sfilt::g_tableCount == savedTableCount;
  for (int i = 0; same && i < sfilt::g_siteCount; ++i)
    same = sfilt::g_sites[i].rva == sfilt::kSites[i].rva && sfilt::g_res.siteGrant[i].data() == d + sfilt::kSites[i].rva;
  for (int i = 0; same && i < sfilt::g_tableCount; ++i) same = sfilt::g_tables[i].rva == sfilt::kTables[i].rva;
  same = same && !sfilt::CheckSites(d);  // the live bytes and thunks at the resolved places (relocated pointers)
  sfilt::g_sites = savedSites, sfilt::g_siteCount = savedSiteCount;
  sfilt::g_tables = savedTables, sfilt::g_tableCount = savedTableCount;
  sfilt::g_granted = false;
  Check(same, "S5 split filter: on the loader-mapped dx11backend the payload resolves the analysed sites and tables, "
              "and the live site bytes and call-table thunks pass");
  if (why) printf("     %s\n", why);
  // Inner render-target class.
  const void* savedRt = shrec::g_innerRt;
  shrec::g_innerRt = nullptr;
  const bool rt = shrec::InitInnerRt(d) && shrec::g_innerRt == d + shrec::kInnerRtVtbl;
  shrec::g_innerRt = savedRt;
  Check(rt, "S4 recorders: on the loader-mapped dx11backend the render-target class resolves (relocated slots)");
  // Scene sort sites through the payload's engine (no patch: InstallSortHook is not called).
  shrec::SortResolved r;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    why = shrec::ResolveSortIn(resolve::payload::Get(), s, &r);
  }
  const uint32_t kAt[3] = {shrec::kSortSites[0].rva, shrec::kSortSites[1].rva, shrec::kSortSites[2].rva};
  Check(!why && SortAt(r, shrec::kSortRva, kAt) && r.grant[2].data() == s + kAt[2],
        "S4 shadow recorder: on the loader-mapped Scene.dll the payload resolves the sort function and its sites");
  // setShaderResources.
  srvspan::Resolved sr;
  why = srvspan::ResolveDcs(d, &sr);
  Check(!why && sr.fn == srvspan::kFn && sr.sites[0] == srvspan::kSites[0] && sr.sites[1] == srvspan::kSites[1],
        "S5 setShaderResources: on the loader-mapped dx11backend the payload resolves its calls");
  FreeLibrary(sc);
  FreeLibrary(dx);
}

void Run() {
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;  // never the user's folder from a test
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("update-robust S4/S5 (Scene sort sites, render-target class, split filter, srv call sites)");
  } else {
    SceneSort();
    CostWeights();
    InnerRt();
    SplitFilter();
    SrvSites();
    FrameHeap();
    ConstantUpload();
    Payload();
  }
  resolve::cache::g_disabled = saved;
}

}  // namespace rs45test
