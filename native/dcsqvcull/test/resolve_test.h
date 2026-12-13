// Offline tests for the content-gated resolver (update-robust plan §3, wave 0) and the wave-0 safety fixes.
//
// The mutation suite runs on private copies of the installed DCS DLLs (DCS_BIN / DCS_ROOT; the install is only read):
// each file is mapped by hand into its own writable buffer (sections at their RVAs, no relocation: pointers stay at
// the header's ImageBase, which the resolver accepts), then mutated:
//   M0 restamp only                      -> resolves, same places
//   M1 the instance getter moved         -> resolves at its new place (a new code section), every caller retargeted
//   M2 one byte changed in a relied-on   -> refused (changed), for the four Visualizer levers and the three F6 levers
//   M3 the dispatch field changed in every use -> learnt (resolves with the new value); M3b in one use only -> refused
//   M4 the getter's pattern duplicated   -> refused (ambiguous)
//   M5 a vtable's RTTI duplicated        -> refused (ambiguous)
//   M6 a write dependency in the forbidden zone -> refused (forbidden); a zone anchor changed -> every write refused
//   M7 a stale / forged cache            -> re-scan, the refusal stands; M8 a corrupt cache -> ignored, re-written
//   W  the write ledger: only a grant's range can be written; anything else is a violation
// Oracles: the RVAs the per-stamp tables held for 2.9.32 / 2.9.33 (frame_start.h kVisBuilds, kTramp, cockpit_mask.h
// kXeTrampRva, cockpit_time.h kLvTrampRva, cascade_cache.h, par_upload.h, periph_lod.h).
// Included from test_main.cpp.
#pragma once

#include <d3d11.h>

#include <string>
#include <vector>

namespace rstest {

namespace rg = resolve::gen;

// A private mapping of a DCS DLL (read from the install, never written there), `extra` bytes of room after the image.
struct Image {
  uint8_t* p = nullptr;
  size_t cap = 0;
  bool Load(const wchar_t* name, size_t extra = 0x10000) {
    const std::wstring path = dcsinstall::Bin() + name;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    std::vector<uint8_t> file(static_cast<size_t>(sz.QuadPart));
    DWORD got = 0;
    const bool ok = ReadFile(h, file.data(), static_cast<DWORD>(file.size()), &got, nullptr) && got == file.size();
    CloseHandle(h);
    if (!ok) return false;
    const auto* nt = resolve::pe::Nt(file.data());
    if (!nt) return false;
    cap = nt->OptionalHeader.SizeOfImage + extra;
    p = static_cast<uint8_t*>(VirtualAlloc(nullptr, cap, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!p) return false;
    memcpy(p, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
      const size_t n = std::min<size_t>(s->SizeOfRawData, s->Misc.VirtualSize ? s->Misc.VirtualSize : s->SizeOfRawData);
      if (s->PointerToRawData + n <= file.size() && s->VirtualAddress + n <= cap)
        memcpy(p + s->VirtualAddress, file.data() + s->PointerToRawData, n);
    }
    return true;
  }
  ~Image() {
    if (p) VirtualFree(p, 0, MEM_RELEASE);
  }
  IMAGE_NT_HEADERS64* Nt() { return const_cast<IMAGE_NT_HEADERS64*>(resolve::pe::Nt(p)); }
  // A new executable section of `size` bytes (int3) at the end of the image; its RVA, 0 when no room.
  uint32_t AddCave(uint32_t size) {
    IMAGE_NT_HEADERS64* nt = Nt();
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    const WORD n = nt->FileHeader.NumberOfSections;
    const uint32_t align = nt->OptionalHeader.SectionAlignment;
    const uint32_t rva = (nt->OptionalHeader.SizeOfImage + align - 1) & ~(align - 1);
    const uint32_t vsize = (size + align - 1) & ~(align - 1);
    if (reinterpret_cast<uint8_t*>(&s[n + 1]) > p + s[0].VirtualAddress || rva + vsize > cap) return 0;
    IMAGE_SECTION_HEADER& c = s[n];
    memset(&c, 0, sizeof(c));
    memcpy(c.Name, ".cave", 5);
    c.VirtualAddress = rva, c.Misc.VirtualSize = size, c.SizeOfRawData = vsize;
    c.Characteristics = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;
    nt->FileHeader.NumberOfSections = n + 1;
    nt->OptionalHeader.SizeOfImage = rva + vsize;
    memset(p + rva, 0xCC, vsize);
    return rva;
  }
  // Every E8 / E9 in the executable sections (the cave too) that reaches `from`, retargeted to `to`; the count.
  int Retarget(uint32_t from, uint32_t to, uint32_t skipBegin, uint32_t skipEnd) {
    int n = 0;
    for (const resolve::pe::Section& s : resolve::pe::Sections(p)) {
      if (!(s.chars & IMAGE_SCN_MEM_EXECUTE)) continue;
      for (uint32_t r = s.va; r + 5 <= s.va + s.size; ++r) {
        if ((p[r] != 0xE8 && p[r] != 0xE9) || (r >= skipBegin && r < skipEnd)) continue;
        int32_t d;
        memcpy(&d, p + r + 1, 4);
        if (static_cast<uint32_t>(r + 5 + d) != from) continue;
        d = static_cast<int32_t>(to - (r + 5));
        memcpy(p + r + 1, &d, 4);
        ++n;
      }
    }
    return n;
  }
};

inline bool Masked(const resolve::FnSig& sig, uint32_t off) {
  for (uint16_t i = 0; i < sig.maskCount; ++i)
    if (off >= sig.masks[i].at && off < sig.masks[i].at + sig.masks[i].len) return true;
  return false;
}
// The first byte offset >= from in a signature's extent outside every mask.
inline uint32_t Unmasked(const resolve::FnSig& sig, uint32_t from) {
  for (uint32_t o = from; o < sig.len; ++o)
    if (!Masked(sig, o)) return o;
  return 0;
}

inline bool Ready(resolve::Engine& e, uint16_t lever) { return e.Lever(lever).ready; }
inline bool AllVisReady(resolve::Engine& e) {
  return Ready(e, rg::kLeverCockpitMaskXr) && Ready(e, rg::kLeverContentTimeXr) && Ready(e, rg::kLeverFrameStartXr) &&
         Ready(e, rg::kLeverFrameTimelineXr);
}
inline bool NoVisReady(resolve::Engine& e) {
  return !Ready(e, rg::kLeverCockpitMaskXr) && !Ready(e, rg::kLeverContentTimeXr) && !Ready(e, rg::kLeverFrameStartXr) &&
         !Ready(e, rg::kLeverFrameTimelineXr);
}
inline bool LineHas(resolve::Engine& e, uint16_t lever, const char* what) {
  return e.Lever(lever).line.find(what) != std::string::npos;
}

// The analysed 2.9.32 / 2.9.33 Visualizer (old kVisBuilds column 2 and the callers' trampoline tables).
void Oracles(resolve::Engine& e) {
  const bool vis = e.Dep(rg::VIS_getInstance).rva == 0x1f3a20 && e.Dep(rg::VIS_instanceStaticGetter).rva == 0x1f3d50 &&
                   e.Dep(rg::VIS_instanceStatic).rva == 0x2f6038 && e.Dep(rg::VIS_dispatchField).value == 0x48 &&
                   e.Dep(rg::VIS_xr_waitFrame).rva == 0x1e3fd0 && e.Dep(rg::VIS_xr_beginFrame).rva == 0x1e2c1f &&
                   e.Dep(rg::VIS_xr_endFrame).rva == 0x1e324f && e.Dep(rg::VIS_xr_locateViews).rva == 0x1e3b99 &&
                   e.Dep(rg::VIS_xr_locateSpace).rva == 0x1e3af5 &&
                   e.Dep(rg::VIS_xr_createReferenceSpace).rva == 0x1e2ea0 &&
                   e.Dep(rg::VIS_xr_acquireSwapchainImage).rva == 0x1e2aa0 &&
                   e.Dep(rg::VIS_xr_waitSwapchainImage).rva == 0x1e404f &&
                   e.Dep(rg::VIS_xr_all).count == rg::kAllTrampolinesOnAnalysedBuild;
  Check(vis && AllVisReady(e),
        "resolve: installed Visualizer: getter 0x1f3a20, static 0x2f6038, dispatch +0x48, the eight trampolines at the "
        "analysed RVAs (old kVisBuilds / kTramp / kXeTrampRva / kLvTrampRva), 39 trampolines agree; four levers ready");
  printf("     resolve: Visualizer getter 0x%x static 0x%x field 0x%llx trampolines %d\n", e.Dep(rg::VIS_getInstance).rva,
         e.Dep(rg::VIS_instanceStatic).rva, static_cast<unsigned long long>(e.Dep(rg::VIS_dispatchField).value),
         e.Dep(rg::VIS_xr_all).count);
}

void Visualizer() {
  // Clean copy: the oracles, nothing moved.
  {
    Image img;
    if (!img.Load(L"Visualizer.dll")) {
      Check(false, "resolve: Visualizer.dll mapped");
      return;
    }
    resolve::Engine e(rg::kManifest);
    const resolve::ModuleRun& run = e.ResolveModule(rg::kVisualizer, img.p, false);
    Oracles(e);
    Check(run.moved == 0 && run.refused == 0, "resolve: installed Visualizer: no dependency moved or refused");
  }
  // M0: restamp only.
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5a5au;
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kVisualizer, img.p, false);
    Check(AllVisReady(e) && e.Dep(rg::VIS_getInstance).rva == 0x1f3a20 && e.Dep(rg::VIS_instanceStatic).rva == 0x2f6038,
          "resolve M0: Visualizer with another PE stamp and the same code resolves at the same places");
  }
  // M1: the getter moved to a new code section, every caller retargeted, the old body destroyed.
  {
    Image img;
    img.Load(L"Visualizer.dll");
    const resolve::FnSig& sig = rg::kSig_VIS_getInstance;
    const uint32_t f = 0x1f3a20, cave = img.AddCave(0x1000);
    bool ok = cave != 0;
    int callers = 0;
    if (ok) {
      memcpy(img.p + cave, img.p + f, sig.len);
      for (uint16_t i = 0; i < sig.maskCount; ++i) {  // outside targets kept
        const resolve::Mask& m = sig.masks[i];
        if (m.kind == resolve::kExtract || m.len != 4) continue;
        int32_t d;
        memcpy(&d, img.p + f + m.at, 4);
        const int64_t target = static_cast<int64_t>(f) + m.at + 4 + m.tail + d;
        const int32_t nd = static_cast<int32_t>(target - (static_cast<int64_t>(cave) + m.at + 4 + m.tail));
        memcpy(img.p + cave + m.at, &nd, 4);
      }
      callers = img.Retarget(f, cave, f, f + sig.len);
      auto* rf = reinterpret_cast<IMAGE_RUNTIME_FUNCTION_ENTRY*>(
          img.p + img.Nt()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].VirtualAddress);
      const size_t n = img.Nt()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].Size / sizeof(*rf);
      for (size_t i = 0; i < n; ++i)
        if (rf[i].BeginAddress == f) rf[i].BeginAddress = cave, rf[i].EndAddress = cave + sig.len;
      memset(img.p + f, 0xCC, sig.len);
    }
    resolve::Engine e(rg::kManifest);
    const resolve::ModuleRun& run = e.ResolveModule(rg::kVisualizer, img.p, false);
    Check(ok && callers >= rg::kAllTrampolinesOnAnalysedBuild && AllVisReady(e) &&
              e.Dep(rg::VIS_getInstance).rva == cave && e.Dep(rg::VIS_instanceStatic).rva == 0x2f6038 &&
              e.Dep(rg::VIS_xr_all).count == rg::kAllTrampolinesOnAnalysedBuild && run.moved >= 1,
          "resolve M1: the instance getter moved to a new code section (callers retargeted): found at its new place, "
          "the static and the 39 trampolines verified through it, all four levers ready");
    printf("     resolve M1: getter moved 0x1f3a20 -> 0x%x, %d callers retargeted, %d dependencies moved\n", cave, callers,
           run.moved);
  }
  // M2: one byte changed inside the getter (outside its masks and its pattern).
  {
    Image img;
    img.Load(L"Visualizer.dll");
    const uint32_t off = Unmasked(rg::kSig_VIS_getInstance, 0x40);
    img.p[0x1f3a20 + off] ^= 0x01;
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kVisualizer, img.p, false);
    Check(off && NoVisReady(e) && e.Dep(rg::VIS_getInstance).state == resolve::State::Changed &&
              LineHas(e, rg::kLeverFrameStartXr, "vis.getInstance changed"),
          "resolve M2: one byte changed in the instance getter: changed, every Visualizer lever refused with one line");
    printf("     %s\n", e.Lever(rg::kLeverFrameStartXr).line.c_str());
  }
  // M2b: one byte changed in the static getter (its hash), in a trampoline's checked bytes.
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.p[0x1f3d50 + Unmasked(rg::kSig_VIS_instanceStatic, 0x8)] ^= 0x10;
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kVisualizer, img.p, false);
    Image img2;
    img2.Load(L"Visualizer.dll");
    img2.p[0x1e324f + 5] ^= 0x01;  // xrEndFrame's slot displacement 0x118 -> 0x119
    resolve::Engine e2(rg::kManifest);
    e2.ResolveModule(rg::kVisualizer, img2.p, false);
    Check(NoVisReady(e) && !Ready(e2, rg::kLeverCockpitMaskXr) && !Ready(e2, rg::kLeverFrameTimelineXr) &&
              Ready(e2, rg::kLeverFrameStartXr) && Ready(e2, rg::kLeverContentTimeXr),
          "resolve M2b: a changed byte in the static getter refuses all four; xrEndFrame's trampoline slot changed "
          "refuses only the levers that hook xrEndFrame");
  }
  // M3: the dispatch field changed consistently in every use -> learnt; M3b: in one use only -> refused.
  {
    Image clean;
    clean.Load(L"Visualizer.dll");
    resolve::Engine e0(rg::kManifest);
    e0.ResolveModule(rg::kVisualizer, clean.p, false);
    const std::vector<uint32_t> sites = e0.Dep(rg::VIS_xr_all).sites;
    Image img;
    img.Load(L"Visualizer.dll");
    for (uint32_t s : sites) img.p[s + 0x11] = 0x50;
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kVisualizer, img.p, false);
    Image one;
    one.Load(L"Visualizer.dll");
    one.p[sites.empty() ? 0 : sites[sites.size() / 2] + 0x11] = 0x50;
    resolve::Engine e1(rg::kManifest);
    e1.ResolveModule(rg::kVisualizer, one.p, false);
    Check(!sites.empty() && AllVisReady(e) && e.Dep(rg::VIS_dispatchField).value == 0x50,
          "resolve M3: the dispatch field changed in every use (39 trampolines): learnt as +0x50, levers ready");
    Check(NoVisReady(e1) && e1.Dep(rg::VIS_dispatchField).state == resolve::State::Changed &&
              LineHas(e1, rg::kLeverCockpitMaskXr, "uses disagree"),
          "resolve M3b: the dispatch field changed in one use only: its uses disagree, every Visualizer lever refused");
  }
  // M4: the getter's pattern duplicated in a new code section.
  {
    Image img;
    img.Load(L"Visualizer.dll");
    const uint32_t cave = img.AddCave(0x1000);
    if (cave) memcpy(img.p + cave + 0x10, img.p + 0x1f3a20, 0x40);
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kVisualizer, img.p, false);
    Check(cave && NoVisReady(e) && e.Dep(rg::VIS_getInstance).state == resolve::State::Ambiguous &&
              LineHas(e, rg::kLeverFrameStartXr, "ambiguous"),
          "resolve M4: the getter's pattern twice: ambiguous, never \"the first one\"; every Visualizer lever refused");
  }
  // Not loaded at all.
  {
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kVisualizer, nullptr, false);
    Check(NoVisReady(e) && LineHas(e, rg::kLeverFrameStartXr, "not loaded"),
          "resolve: no Visualizer.dll: refused, said as not loaded");
  }
}

// The F6 levers on their modules: clean (oracles), M0, M2 (a changed byte), M5 (duplicated RTTI).
void WriteLevers() {
  struct Case {
    const wchar_t* dll;
    uint8_t module;
    uint16_t lever, vt, fn;
    uint32_t vtRva, fnRva;
    const resolve::FnSig* sig;
    const char* name;
  };
  const Case cases[] = {
      {L"GraphicsCore.dll", rg::kGraphicsCore, rg::kLeverCascadeCache, rg::GC_shadowMapSceneRenderVtbl,
       rg::GC_parseShadowMap, 0xd98d0, 0xa8170, &rg::kSig_GC_parseShadowMap, "cascade cache"},
      {L"dx11backend.dll", rg::kdx11backend, rg::kLeverParallelUpload, rg::DX_structuredBufferVtbl,
       rg::DX_structuredBufferUpdate, 0xb5980, 0x32290, &rg::kSig_DX_structuredBufferUpdate, "parallel upload"},
      {L"edterrainGraphics41.dll", rg::kedterrainGraphics41, rg::kLeverPeripheralLodScale, rg::ETG_periphLodVtbl,
       rg::ETG_periphLod, 0x14f4f8, 0xa3700, &rg::kSig_ETG_periphLod, "peripheral LOD scale"},
  };
  for (const Case& c : cases) {
    char what[256];
    {
      Image img;
      if (!img.Load(c.dll)) {
        snprintf(what, sizeof(what), "resolve: %ls mapped", c.dll);
        Check(false, what);
        continue;
      }
      resolve::Engine e(rg::kManifest);
      e.ResolveModule(c.module, img.p, false);
      snprintf(what, sizeof(what),
               "resolve: installed %ls: %s ready, vtable by RTTI at 0x%x, the slot's function verified at 0x%x (the "
               "old fixed RVAs)",
               c.dll, c.name, c.vtRva, c.fnRva);
      Check(Ready(e, c.lever) && e.Dep(c.vt).rva == c.vtRva && e.Dep(c.fn).rva == c.fnRva, what);
      if (!Ready(e, c.lever)) printf("     %s\n", e.Lever(c.lever).line.c_str());
    }
    {
      Image img;
      img.Load(c.dll);
      img.Nt()->FileHeader.TimeDateStamp += 1;
      resolve::Engine e(rg::kManifest);
      e.ResolveModule(c.module, img.p, false);
      snprintf(what, sizeof(what), "resolve M0: %ls restamped: %s still ready", c.dll, c.name);
      Check(Ready(e, c.lever) && e.Dep(c.fn).rva == c.fnRva, what);
    }
    {
      Image img;
      img.Load(c.dll);
      const uint32_t off = Unmasked(*c.sig, c.sig->len / 2);
      img.p[c.fnRva + off] ^= 0x04;
      resolve::Engine e(rg::kManifest);
      e.ResolveModule(c.module, img.p, false);
      snprintf(what, sizeof(what), "resolve M2: %ls one byte changed at +0x%x of the written-through function: %s refused",
               c.dll, off, c.name);
      Check(off && !Ready(e, c.lever) && e.Dep(c.fn).state == resolve::State::Changed, what);
    }
    {
      Image img;
      img.Load(c.dll);
      // A second pointer to the vtable's complete object locator in .rdata: a second vtable of the same class.
      uint64_t col;
      memcpy(&col, img.p + c.vtRva - 8, 8);
      uint32_t at = 0;
      for (const resolve::pe::Section& s : resolve::pe::Sections(img.p))
        if (!(s.chars & IMAGE_SCN_MEM_EXECUTE) && !(s.chars & IMAGE_SCN_MEM_WRITE) && s.va < c.vtRva && c.vtRva < s.va + s.size)
          at = (s.va + s.size - 32) & ~7u;
      if (at) memcpy(img.p + at, &col, 8);
      resolve::Engine e(rg::kManifest);
      e.ResolveModule(c.module, img.p, false);
      snprintf(what, sizeof(what), "resolve M5: %ls the class's RTTI twice: ambiguous, %s refused", c.dll, c.name);
      Check(at && !Ready(e, c.lever) && e.Dep(c.vt).state == resolve::State::Ambiguous, what);
    }
  }
}

// M6: the zone check's forbidden zone.
void Forbidden() {
  Image img;
  if (!img.Load(L"edterrainGraphics41.dll")) {
    Check(false, "resolve: edterrainGraphics41.dll mapped");
    return;
  }
  // A manifest with one more write dependency: the zone visitor itself (it can only ever be refused).
  static resolve::Dep deps[rg::kDepCount + 1];
  for (uint16_t i = 0; i < rg::kDepCount; ++i) deps[i] = rg::kDeps[i];
  deps[rg::kDepCount] = resolve::FunctionByHash("etg.zoneVisitorAsWrite", rg::kedterrainGraphics41,
                                                rg::kSig_ETG_zoneVisitor, resolve::kWrite, 0);
  static const uint16_t leverDeps[] = {static_cast<uint16_t>(rg::kDepCount)};
  static resolve::Lever levers[rg::kLeverCount + 1];
  for (uint16_t i = 0; i < rg::kLeverCount; ++i) levers[i] = rg::kLevers[i];
  levers[rg::kLeverCount] = {"zone write (test)", leverDeps, 1};
  resolve::Manifest m = rg::kManifest;
  m.deps = deps, m.depCount = rg::kDepCount + 1, m.levers = levers, m.leverCount = rg::kLeverCount + 1;
  {
    resolve::Engine e(m);
    const resolve::ModuleRun& run = e.ResolveModule(rg::kedterrainGraphics41, img.p, false);
    std::string why;
    const bool zoneTarget = !resolve::payload::AllowedIn(run, 0x6ef35, &why) && !resolve::payload::AllowedIn(run, 0x61100, nullptr);
    const bool lodTarget = resolve::payload::AllowedIn(run, 0xa3700, nullptr);
    Check(run.forbid.defined && !run.forbid.all && e.Dep(rg::kDepCount).state == resolve::State::Forbidden &&
              !Ready(e, rg::kLeverCount) && LineHas(e, rg::kLeverCount, "forbidden") &&
              Ready(e, rg::kLeverPeripheralLodScale) && zoneTarget && lodTarget,
          "resolve M6: a write dependency inside the zone check is forbidden (lever refused), a hook / timing target "
          "there is refused (TargetAllowed), the peripheral LOD function outside it stays allowed");
    bool hard = true;
    for (const resolve::Zone& z : rg::kEtgHard) hard = hard && run.forbid.Overlaps(z.begin, z.end);
    Check(hard, "resolve M6: the hard zone ranges are always part of the forbidden set");
  }
  // An anchor changed: the zone cannot be located, every write in the module refused.
  {
    img.p[0x61050 + Unmasked(rg::kSig_ETG_zoneDecoder, 0x20)] ^= 0x01;
    resolve::Engine e(m);
    const resolve::ModuleRun& run = e.ResolveModule(rg::kedterrainGraphics41, img.p, false);
    Check(run.forbid.all && !Ready(e, rg::kLeverPeripheralLodScale) &&
              e.Dep(rg::ETG_periphLod).state == resolve::State::Forbidden &&
              !resolve::payload::AllowedIn(run, 0xa3700, nullptr),
          "resolve M6: a zone anchor changed: the zone is not located, every write and every target in the module "
          "refused (peripheral LOD scale off)");
    printf("     %s\n", e.Lever(rg::kLeverPeripheralLodScale).line.c_str());
  }
}

// M7 / M8: the per-module cache.
void Cache() {
  wchar_t cur[MAX_PATH];
  GetCurrentDirectoryW(MAX_PATH, cur);
  const std::wstring saved = resolve::cache::g_dir;
  resolve::cache::g_dir = std::wstring(cur) + L"\\resolve_cache";
  Image img;
  if (!img.Load(L"Visualizer.dll")) {
    Check(false, "resolve: Visualizer.dll mapped (cache)");
    resolve::cache::g_dir = saved;
    return;
  }
  resolve::Engine e1(rg::kManifest);
  const resolve::ModuleRun r1 = e1.ResolveModule(rg::kVisualizer, img.p);
  const std::wstring path = resolve::cache::PathFor(r1.key);
  resolve::Engine e2(rg::kManifest);
  const resolve::ModuleRun r2 = e2.ResolveModule(rg::kVisualizer, img.p);
  Check(r1.cacheWritten && !r1.fromCache && r2.fromCache && AllVisReady(e2) &&
            e2.Dep(rg::VIS_getInstance).rva == 0x1f3a20,
        "resolve cache: a full scan writes the module's entry; a hit re-verifies every dependency at its cached place");
  // M7: a forged entry for the same key (the getter's place moved by 0x10): re-scan, correct place, re-written.
  {
    resolve::cache::File f;
    const bool read = resolve::cache::Read(r1.key, rg::kVersion, f);
    for (auto& d : f.deps)
      if (d.id == std::string(rg::kDeps[rg::VIS_getInstance].id)) d.rva += 0x10;
    resolve::cache::Write(f);
    resolve::Engine e3(rg::kManifest);
    const resolve::ModuleRun r3 = e3.ResolveModule(rg::kVisualizer, img.p);
    Check(read && r3.staleCache && !r3.fromCache && r3.cacheWritten && AllVisReady(e3) &&
              e3.Dep(rg::VIS_getInstance).rva == 0x1f3a20,
          "resolve M7: a forged cache entry (a dependency's place moved): not trusted, re-scanned by content, rewritten");
  }
  // M7b: a stale entry vouching for a changed module (M2's image under the clean entry's content): still refused.
  {
    Image bad;
    bad.Load(L"Visualizer.dll");
    bad.p[0x1f3a20 + Unmasked(rg::kSig_VIS_getInstance, 0x40)] ^= 0x01;
    resolve::cache::File f;
    resolve::cache::Read(r1.key, rg::kVersion, f);
    f.key = {r1.key.module, resolve::pe::Stamp(bad.p), resolve::pe::SizeOfImage(bad.p), resolve::pe::TextDigest(bad.p)};
    resolve::cache::Write(f);
    resolve::ledger::Reset();
    resolve::ledger::g_on = true;
    resolve::Engine e4(rg::kManifest);
    const resolve::ModuleRun r4 = e4.ResolveModule(rg::kVisualizer, bad.p);
    const bool noGrant = !e4.GrantFor(rg::VIS_instanceStatic, 0, 8).ok();
    resolve::ledger::g_on = false;
    Check(r4.staleCache && !r4.fromCache && NoVisReady(e4) && noGrant && resolve::ledger::g_writes == 0,
          "resolve M7b: a cache entry vouching for a module whose code changed: re-verified, refused, no grant, no "
          "write");
  }
  // M8: a corrupt entry: ignored (a full scan), rewritten.
  {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD put = 0;
    WriteFile(h, "{\"format\": 1, \"manifest\": \"zz", 29, &put, nullptr);
    CloseHandle(h);
    resolve::Engine e5(rg::kManifest);
    const resolve::ModuleRun r5 = e5.ResolveModule(rg::kVisualizer, img.p);
    resolve::cache::File f;
    Check(!r5.fromCache && !r5.staleCache && r5.cacheWritten && AllVisReady(e5) &&
              resolve::cache::Read(r1.key, rg::kVersion, f),
          "resolve M8: a corrupt cache file is ignored (full scan, levers ready) and written again");
  }
  // Another manifest version: never read.
  {
    resolve::cache::File f;
    Check(!resolve::cache::Read(r1.key, rg::kVersion ^ 1, f), "resolve cache: an entry of another manifest is not read");
  }
  resolve::cache::g_dir = saved;
}

// W: the write ledger.
std::vector<void**> g_hooked;
bool RecordHook(void** slot, void*, void**) {
  g_hooked.push_back(slot);
  return true;
}
void Ledger() {
  Image img;
  if (!img.Load(L"GraphicsCore.dll")) {
    Check(false, "resolve: GraphicsCore.dll mapped (ledger)");
    return;
  }
  auto* savedHook = resolve::ledger::g_hookSlot;
  resolve::ledger::g_hookSlot = &RecordHook;
  resolve::ledger::Reset();
  resolve::ledger::g_on = true;
  g_hooked.clear();
  resolve::Engine e(rg::kManifest);
  e.ResolveModule(rg::kGraphicsCore, img.p, false);
  const resolve::Grant slot = e.GrantFor(rg::GC_shadowMapSceneRenderVtbl, 8, 8);
  resolve::ledger::Register(slot);
  const bool hooked = resolve::ledger::HookSlot(slot, reinterpret_cast<void*>(&RecordHook), nullptr);
  const bool slotOk = g_hooked.size() == 1 && g_hooked[0] == reinterpret_cast<void**>(img.p + 0xd98d0 + 8);
  const bool emptyRefused = !resolve::ledger::HookSlot(resolve::Grant(), reinterpret_cast<void*>(&RecordHook), nullptr);
  const bool wide = !e.GrantFor(rg::GC_shadowMapSceneRenderVtbl, 0, 0x1000).ok();  // beyond the vtable
  const bool inside = resolve::ledger::Check(img.p + 0xd98d0 + 8, 8);
  const bool outside = !resolve::ledger::Check(img.p + 0xd98d0 + 16, 8);
  const uint64_t violations = resolve::ledger::g_violations.load();
  resolve::ledger::g_on = false;
  resolve::ledger::Reset();
  resolve::ledger::g_hookSlot = savedHook;
  Check(hooked && slotOk && emptyRefused && wide && inside && outside && violations == 1 && g_hooked.size() == 1,
        "resolve W: a lever writes only through its grant (the verified slot); an empty or oversized grant writes "
        "nothing; a write outside every registered grant is a ledger violation");
}

// The reference port on the module the loader maps (relocated): the payload's engine, no VR session.
void Payload() {
  HMODULE vis = dcsinstall::LoadBinary(L"Visualizer.dll");
  if (!vis) {
    Check(false, "resolve: Visualizer.dll loaded (payload)");
    return;
  }
  std::string why;
  bool permanent = true;
  const resolve::Grant t = visxr::Dispatch(reinterpret_cast<const uint8_t*>(vis), visxr::kFrameTimeline, &why, &permanent);
  Check(!t.ok() && !permanent && why.find("no VR session") != std::string::npos && visxr::InstanceStaticRva() == 0x2f6038,
        "resolve: vis_xr on the loader-mapped Visualizer: verified, the dispatch table not there yet (no session): "
        "retried later, not refused");
  FreeLibrary(vis);
}

// Update-robust F2: an unknown NGModel layout is never "no textures".
void F2() {
  {
    const int saved = ngb::g_build.load();
    ngb::g_build = ngb::kUnknown;
    const bool unknown = !ngb::LayoutKnown();
    ngb::g_build = ngb::k2932;
    const bool known = ngb::LayoutKnown();
    ngb::g_build = saved;
    Check(unknown && known, "F2: shadow batching treats textured materials as ineligible while NGModel's layout is unknown");
  }
}
// F5: FX Apply counter (update-robust S7b: found by the resolver): the installed code passes; one changed hashed byte of
// ApplyPassBlock (past CodeIs's old 512-byte limit) refuses, naming it.
void F5() {
  Image img;
  if (!img.Load(L"dx11backend.dll")) {
    Check(false, "F5: dx11backend.dll mapped");
    return;
  }
  resolve::Grant slot;
  uint32_t apply = 0;
  const char* clean;
  {
    resolve::Engine e(rg::kManifest);
    clean = fxapply::CheckIn(e, img.p, &slot, &apply);
  }
  const bool cleanOk = clean == nullptr && apply == rg::kDeps[rg::DX_fxApply].hint;
  img.p[rg::kDeps[rg::DX_applyPassBlock].hint + Unmasked(rg::kSig_DX_applyPassBlock, 0x200)] ^= 0x01;
  resolve::Engine e(rg::kManifest);
  const char* changed = fxapply::CheckIn(e, img.p, &slot, &apply);
  Check(cleanOk && changed && strstr(changed, "applyPassBlock") != nullptr,
        "F5: FX Apply counter resolves on the installed dx11backend and refuses when a hashed byte of ApplyPassBlock "
        "differs (naming it)");
  if (changed) printf("     %s\n", changed);
}

// F3: the colour pass's tone-map identity check, on WARP: the replica against itself (same) and against a changed
// tone map (differs); until the verdict and after a mismatch no swap.
void ColorIdentity() {
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &c))) {
    QvSkip("F3 colour identity: no WARP device\n");
    return;
  }
  cpass::Blobs blobs;
  std::string err;
  cpass::Objects o;
  const bool made = cpass::CompileAll(blobs, err) && o.Create(dev, blobs, err) && o.idReady;
  // "DCS's" shaders: the replica's own source (same tone map) and one with a changed curve.
  std::string changed(cpass::kPsHlsl);
  const size_t k = changed.find("return float4(v, 1);");
  if (k != std::string::npos) changed.replace(k, 20, "return float4(v * 0.97, 1);");
  std::vector<uint8_t> sameB, diffB;
  ID3D11PixelShader *same = nullptr, *diff = nullptr;
  wchar_t sys[MAX_PATH];
  GetSystemDirectoryW(sys, MAX_PATH);
  HMODULE dc = LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str());
  const pD3DCompile compile = dc ? reinterpret_cast<pD3DCompile>(GetProcAddress(dc, "D3DCompile")) : nullptr;
  // As DCS's own shader: no b13 (QV_STOCK makes our constants literals; DCS's tone map never reads our slots).
  const D3D_SHADER_MACRO stock[] = {{"QV_STOCK", "1"}, {nullptr, nullptr}};
  const bool built = made && compile && cpass::CompileOne(compile, cpass::kPsHlsl, "ps_5_0", stock, sameB, err) &&
                     cpass::CompileOne(compile, changed.c_str(), "ps_5_0", stock, diffB, err) &&
                     SUCCEEDED(dev->CreatePixelShader(sameB.data(), sameB.size(), nullptr, &same)) &&
                     SUCCEEDED(dev->CreatePixelShader(diffB.data(), diffB.size(), nullptr, &diff));
  // DCS's state: b0 tone constants, t1 luminance; o.cb holds the stock constants (as the frame's Mode 0 build).
  ID3D11Buffer *b0 = nullptr, *lum = nullptr;
  ID3D11ShaderResourceView* lumSrv = nullptr;
  if (built) {
    D3D11_BUFFER_DESC cd{};
    cd.ByteWidth = 256, cd.Usage = D3D11_USAGE_DYNAMIC, cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    dev->CreateBuffer(&cd, nullptr, &b0);
    D3D11_MAPPED_SUBRESOURCE m{};
    cgrade::DcsTone tone;
    if (b0 && SUCCEEDED(c->Map(b0, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
      cgrade::PackDcsTone(tone, static_cast<float*>(m.pData));
      c->Unmap(b0, 0);
    }
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 64, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, bd.StructureByteStride = 8;
    const float d[16] = {0, 1, 0.18f, 0, 0, 0, 0, 0, 0.18f, 0.0324f, 0, 0, 0, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA sd{d, 0, 0};
    dev->CreateBuffer(&bd, &sd, &lum);
    if (lum) dev->CreateShaderResourceView(lum, nullptr, &lumSrv);
    const cgrade::ColorCb cb = vrfx::StockCb(1);
    if (SUCCEEDED(c->Map(o.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
      memcpy(m.pData, &cb, sizeof(cb));
      c->Unmap(o.cb, 0);
    }
  }
  auto verdict = [&](ID3D11PixelShader* ps, int* first) {
    c->PSSetShader(ps, nullptr, 0);
    c->PSSetConstantBuffers(0, 1, &b0);
    c->PSSetShaderResources(1, 1, &lumSrv);
    int v = cpass::IdVerdict(c, &o, 0);
    *first = v;
    for (int i = 0; i < 50 && v == cpass::kIdIssued; ++i) {
      c->Flush();
      Sleep(2);
      v = cpass::IdVerdict(c, &o, 0);
    }
    return v;
  };
  const bool savedAssume = cpass::g_idAssumeForTests;
  const bool savedStock = cpass::g_rt.cbStock;
  cpass::g_idAssumeForTests = false;
  cpass::IdReset();
  auto entries = [] {
    int n = 0;
    for (const cpass::IdEntry& x : cpass::g_id) n += x.ps != nullptr;
    return n;
  };
  // C1: constants not the stock ones this frame (a switch to Off seen mid-frame): pending, no check started.
  cpass::g_rt.cbStock = false;
  int firstNonStock = -1;
  if (built) {
    c->PSSetShader(same, nullptr, 0);
    firstNonStock = cpass::IdVerdict(c, &o, 0);
  }
  const bool nonStockWaits = firstNonStock == cpass::kIdIssued && entries() == 0;
  cpass::g_rt.cbStock = true;
  // C2: a second shader while the first check is pending waits (one pair of read-back targets).
  int firstPending = -1, secondPending = -1;
  if (built) {
    c->PSSetShader(same, nullptr, 0);
    c->PSSetConstantBuffers(0, 1, &b0);
    c->PSSetShaderResources(1, 1, &lumSrv);
    firstPending = cpass::IdVerdict(c, &o, 0);
    c->PSSetShader(diff, nullptr, 0);
    secondPending = cpass::IdVerdict(c, &o, 0);
  }
  const bool oneAtATime = firstPending == cpass::kIdIssued && secondPending == cpass::kIdIssued && entries() == 1;
  Check(!built || (nonStockWaits && oneAtATime),
        "C1/C2: the tone-map identity check starts only on a frame with the stock constants, one check at a time");
  cpass::IdReset();
  int firstSame = -1, firstDiff = -1;
  const int vSame = built ? verdict(same, &firstSame) : -1;
  const float sameDiff = cpass::g_idMaxDiff;
  const int vDiff = built ? verdict(diff, &firstDiff) : -1;
  // The state DCS bound is back after the check (its PS, its b0).
  ID3D11PixelShader* bound = nullptr;
  c->PSGetShader(&bound, nullptr, nullptr);
  const bool restored = bound == diff;
  if (bound) bound->Release();
  const float worst = cpass::g_idMaxDiff;
  cpass::IdReset();
  cpass::g_idAssumeForTests = savedAssume;
  cpass::g_rt.cbStock = savedStock;
  Check(built && firstSame == cpass::kIdIssued && vSame == cpass::kIdSame && firstDiff == cpass::kIdIssued &&
            vDiff == cpass::kIdDiffers && restored,
        "F3: Mode 0 swaps DCS's tone map only after its output equals the stock replica's (WARP: the replica's own "
        "source passes, a changed curve is refused; no swap while the verdict is pending; DCS's state put back)");
  printf("     F3: changed tone map refused, largest difference %.4g\n", worst);
  auto rel = [](auto* p) {
    if (p) p->Release();
  };
  rel(same), rel(diff), rel(b0), rel(lumSrv), rel(lum);
  o.Release();
  rel(c), rel(dev);
}

void Run() {
  // The resolver's cache never goes to the user's folder from a test: off, except in Cache() (its own folder).
  resolve::cache::g_disabled = true;
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("resolve mutation suite (Visualizer, GraphicsCore, dx11backend, edterrainGraphics41)");
    dcsinstall::Skip("F5 FX Apply counter on the installed dx11backend.dll");
  } else {
    Visualizer();
    WriteLevers();
    Forbidden();
    resolve::cache::g_disabled = false;
    Cache();
    resolve::cache::g_disabled = true;
    Ledger();
    Payload();
  }
  F2();
  if (dcsinstall::Found()) F5();
  ColorIdentity();
}

}  // namespace rstest
