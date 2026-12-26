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
// kXeTrampRva, cockpit_time.h kLvTrampRva, cascade_cache.h).
// Included from part_resolve.cpp and part_view.cpp.
#pragma once

#include <d3d11.h>

#include <string>
#include <vector>

#include "dcs_places.h"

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

// ---------------------------------------------------------------------------
// Places on the installed DCS. The tests were written against 2.9.33's addresses; a DCS update shifts them without
// changing what the tests are about. A Place is a 2.9.33 address that reads as that code's (or data's) address on the
// installed build: the resolver's place for the dependency found there, or, inside a function, its place plus the
// offset. An address the resolver cannot place stays as it is (its test then fails). AsExpected checks the resolver's
// places themselves against dcs_places.h, which was made without the resolver.
// ---------------------------------------------------------------------------

inline const wchar_t* DllOf(uint8_t module) { return rg::kModules[module].name; }

// The installed module, resolved once from a clean private copy (no cache).
inline resolve::Engine& Installed(uint8_t module) {
  static struct {
    resolve::Engine e{rg::kManifest};
    Image img;
    bool done = false;
  } m[16];
  if (!m[module].done) {
    m[module].done = true;
    if (m[module].img.Load(DllOf(module))) m[module].e.ResolveModule(module, m[module].img.p, false);
  }
  return m[module].e;
}

// A dependency's place on the installed DCS (a field: its analysed value).
inline uint32_t Here(uint16_t dep) {
  const resolve::Dep& d = rg::kDeps[dep];
  if (d.kind == resolve::Kind::Field) return d.hint;
  const resolve::Outcome& o = Installed(d.module).Dep(dep);
  return o.state == resolve::State::Verified ? o.rva : d.hint;
}

inline uint32_t Here(uint8_t module, uint32_t rva) {
  int inside = -1;
  for (uint16_t i = 0; i < rg::kManifest.depCount; ++i) {
    const resolve::Dep& d = rg::kDeps[i];
    if (d.module != module || d.kind == resolve::Kind::Field || !d.hint) continue;
    if (d.hint == rva) return Here(i);
    if (d.kind == resolve::Kind::Function && rva > d.hint && rva < d.hint + d.sig.len) inside = i;
  }
  return inside < 0 ? rva : Here(static_cast<uint16_t>(inside)) + (rva - rg::kDeps[inside].hint);
}

struct Place {
  uint8_t module;
  uint32_t rva;  // on 2.9.33
  operator uint32_t() const { return Here(module, rva); }
};

// Nothing refused, and every dependency where this build is known to hold it: 2.9.33 (the stamps in the manifest) where
// the manifest was made, 2.9.34 where dcs_places.h, made without the resolver, says. Another build: there is nothing to
// compare with; a visible SKIP (the release gate stops on it), and a table to add to dcs_places.h.
inline bool AsExpected(resolve::Engine& e, uint8_t module) {
  const resolve::ModuleRun& run = e.Run(module);
  const dcsplaces::Build* known = nullptr;
  for (const dcsplaces::Build& b : dcsplaces::kBuilds)
    if (!wcscmp(b.module, DllOf(module)) && b.stamp == run.key.stamp) known = &b;
  if (!known && run.key.stamp != rg::kModules[module].stamp) {
    QvSkip("resolve places: %ls 0x%x is a DCS build dcs_places.h does not know: %d places moved, not compared\n",
           DllOf(module), run.key.stamp, run.moved);
    return !run.refused;
  }
  bool ok = !run.refused;
  int listed = 0;
  for (uint16_t i = 0; i < rg::kManifest.depCount; ++i) {
    const resolve::Dep& d = rg::kDeps[i];
    if (d.module != module) continue;
    const resolve::Outcome& o = e.Dep(i);
    if (d.kind == resolve::Kind::Field) {  // learnt offsets: the same in both builds
      if (d.hint && o.value != static_cast<int64_t>(static_cast<int32_t>(d.hint))) {
        printf("     %s: learnt 0x%llx, analysed 0x%x\n", d.id, static_cast<unsigned long long>(o.value), d.hint);
        ok = false;
      }
      continue;
    }
    uint32_t want = d.hint;  // 0: a set of call sites, compared on 2.9.34 by its first place
    for (int k = 0; known && k < known->count; ++k)
      if (!strcmp(known->moved[k].id, d.id)) want = known->moved[k].rva, ++listed;
    if (!want || o.rva == want) continue;
    // A forbidden-zone anchor may match several identical functions (all forbidden): the known one is among them.
    if ((d.flags & resolve::kAnchor) && std::find(o.sites.begin(), o.sites.end(), want) != o.sites.end()) continue;
    printf("     %s: resolved at 0x%x, expected at 0x%x\n", d.id, o.rva, want);
    ok = false;
  }
  return ok && listed == (known ? known->count : 0);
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

// 2.9.33's places (Place: where the installed build has them).
constexpr Place kGetter{rg::kVisualizer, 0x1f3a20}, kStaticGetter{rg::kVisualizer, 0x1f3d50};
constexpr Place kStatic{rg::kVisualizer, 0x2f6038}, kXrEndFrame{rg::kVisualizer, 0x1e324f};
constexpr Place kSmVtbl{rg::kGraphicsCore, 0xd98d0};

// The analysed 2.9.32 / 2.9.33 Visualizer (old kVisBuilds column 2 and the callers' trampoline tables).
void Oracles(resolve::Engine& e) {
  const bool vis = e.Dep(rg::VIS_getInstance).rva == kGetter && e.Dep(rg::VIS_instanceStaticGetter).rva == kStaticGetter &&
                   e.Dep(rg::VIS_instanceStatic).rva == kStatic && e.Dep(rg::VIS_dispatchField).value == 0x48 &&
                   e.Dep(rg::VIS_xr_waitFrame).rva == Place{rg::kVisualizer, 0x1e3fd0} && e.Dep(rg::VIS_xr_beginFrame).rva == Place{rg::kVisualizer, 0x1e2c1f} &&
                   e.Dep(rg::VIS_xr_endFrame).rva == Place{rg::kVisualizer, 0x1e324f} && e.Dep(rg::VIS_xr_locateViews).rva == Place{rg::kVisualizer, 0x1e3b99} &&
                   e.Dep(rg::VIS_xr_locateSpace).rva == Place{rg::kVisualizer, 0x1e3af5} &&
                   e.Dep(rg::VIS_xr_createReferenceSpace).rva == Place{rg::kVisualizer, 0x1e2ea0} &&
                   e.Dep(rg::VIS_xr_acquireSwapchainImage).rva == Place{rg::kVisualizer, 0x1e2aa0} &&
                   e.Dep(rg::VIS_xr_waitSwapchainImage).rva == Place{rg::kVisualizer, 0x1e404f} &&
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
    e.ResolveModule(rg::kVisualizer, img.p, false);
    Oracles(e);
    Check(AsExpected(e, rg::kVisualizer),
          "resolve: installed Visualizer: nothing refused, every dependency where this DCS build is known to hold it");
  }
  // M0: restamp only.
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5a5au;
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kVisualizer, img.p, false);
    Check(AllVisReady(e) && e.Dep(rg::VIS_getInstance).rva == kGetter && e.Dep(rg::VIS_instanceStatic).rva == kStatic,
          "resolve M0: Visualizer with another PE stamp and the same code resolves at the same places");
  }
  // M1: the getter moved to a new code section, every caller retargeted, the old body destroyed.
  {
    Image img;
    img.Load(L"Visualizer.dll");
    const resolve::FnSig& sig = rg::kSig_VIS_getInstance;
    const uint32_t f = kGetter, cave = img.AddCave(0x1000);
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
              e.Dep(rg::VIS_getInstance).rva == cave && e.Dep(rg::VIS_instanceStatic).rva == kStatic &&
              e.Dep(rg::VIS_xr_all).count == rg::kAllTrampolinesOnAnalysedBuild && run.moved >= 1,
          "resolve M1: the instance getter moved to a new code section (callers retargeted): found at its new place, "
          "the static and the 39 trampolines verified through it, all four levers ready");
    printf("     resolve M1: getter moved 0x%x -> 0x%x, %d callers retargeted, %d dependencies moved\n", f, cave, callers,
           run.moved);
  }
  // M2: one byte changed inside the getter (outside its masks and its pattern).
  {
    Image img;
    img.Load(L"Visualizer.dll");
    const uint32_t off = Unmasked(rg::kSig_VIS_getInstance, 0x40);
    img.p[kGetter + off] ^= 0x01;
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
    img.p[kStaticGetter + Unmasked(rg::kSig_VIS_instanceStatic, 0x8)] ^= 0x10;
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kVisualizer, img.p, false);
    Image img2;
    img2.Load(L"Visualizer.dll");
    img2.p[kXrEndFrame + 7] ^= 0x01;  // xrEndFrame's slot displacement 0x118 -> 0x119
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
    if (cave) memcpy(img.p + cave + 0x10, img.p + kGetter, 0x40);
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
    Place vtRva, fnRva;
    const resolve::FnSig* sig;
    const char* name;
  };
  const Case cases[] = {
      {L"GraphicsCore.dll", rg::kGraphicsCore, rg::kLeverCascadeCache, rg::GC_shadowMapSceneRenderVtbl,
       rg::GC_parseShadowMap, {rg::kGraphicsCore, 0xd98d0}, {rg::kGraphicsCore, 0xa8170},
        &rg::kSig_GC_parseShadowMap, "cascade cache"},
      {L"dx11backend.dll", rg::kdx11backend, rg::kLeverParallelUpload, rg::DX_structuredBufferVtbl,
       rg::DX_structuredBufferUpdate, {rg::kdx11backend, 0xb5980}, {rg::kdx11backend, 0x32290},
        &rg::kSig_DX_structuredBufferUpdate, "parallel upload"},
      {L"edterrainGraphics41.dll", rg::kedterrainGraphics41, rg::kLeverImCount, rg::ETG_periphLodVtbl,
       rg::ETG_im2Marking, {rg::kedterrainGraphics41, 0x14f4f8}, {rg::kedterrainGraphics41, 0x9fbf0},
        &rg::kSig_ETG_im2Marking, "instance-manager counter"},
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
               "resolve: installed %ls: %s ready, vtable by RTTI at 0x%x, the slot's function verified at 0x%x (2.9.33's "
               "places)",
               c.dll, c.name, c.vtRva.rva, c.fnRva.rva);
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
    const bool outsideTarget = resolve::payload::AllowedIn(run, 0x9fbf0, nullptr);
    Check(run.forbid.defined && !run.forbid.all && e.Dep(rg::kDepCount).state == resolve::State::Forbidden &&
              !Ready(e, rg::kLeverCount) && LineHas(e, rg::kLeverCount, "forbidden") &&
              Ready(e, rg::kLeverImCount) && zoneTarget && outsideTarget,
          "resolve M6: a write dependency inside the zone check is forbidden (lever refused), a hook / timing target "
          "there is refused (TargetAllowed), a hooked function outside it stays allowed");
    bool hard = true;
    for (const resolve::Zone& z : rg::kEtgHard) hard = hard && run.forbid.Overlaps(z.begin, z.end);
    Check(hard, "resolve M6: the hard zone ranges are always part of the forbidden set");
  }
  // An anchor changed: the zone cannot be located, every write in the module refused.
  {
    img.p[0x61050 + Unmasked(rg::kSig_ETG_zoneDecoder, 0x20)] ^= 0x01;
    resolve::Engine e(m);
    const resolve::ModuleRun& run = e.ResolveModule(rg::kedterrainGraphics41, img.p, false);
    Check(run.forbid.all && !Ready(e, rg::kLeverImCount) &&
              e.Dep(rg::ETG_im2Marking).state == resolve::State::Forbidden &&
              !resolve::payload::AllowedIn(run, 0x9fbf0, nullptr),
          "resolve M6: a zone anchor changed: the zone is not located, every write and every target in the module "
          "refused (instance-manager counter off)");
    printf("     %s\n", e.Lever(rg::kLeverImCount).line.c_str());
  }
}

// M6, the walk's number: 12 other functions have its code. The walk itself changed leaves those 12, one more copy makes
// 14: either way the module's writes are all refused, as with no match. Private copies: the walk "changes" by one byte
// less of .pdata extent, the copy is made of one of the 12.
void ForbiddenCount() {
  constexpr uint16_t walk = rg::ETG_zoneWalk;
  const resolve::FnSig& sig = rg::kDeps[walk].sig;
  size_t found[3] = {};
  bool all[3] = {}, write[3] = {}, target[3] = {};
  std::string why[3];
  for (int k = 0; k < 3; ++k) {  // as installed, the walk changed, one more copy
    Image img;
    if (!img.Load(L"edterrainGraphics41.dll", 0x20000)) return Check(false, "resolve: edterrainGraphics41.dll mapped");
    const uint32_t real = Here(walk), outside = Here(rg::ETG_im2Marking);
    const IMAGE_DATA_DIRECTORY dir = img.Nt()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    auto* rf = reinterpret_cast<IMAGE_RUNTIME_FUNCTION_ENTRY*>(img.p + dir.VirtualAddress);
    const size_t n = dir.Size / sizeof(*rf);
    if (k == 1)
      for (size_t i = 0; i < n; ++i)
        if (rf[i].BeginAddress == real) rf[i].EndAddress -= 1;
    if (k == 2) {
      resolve::Engine e(rg::kManifest);
      e.ResolveModule(rg::kedterrainGraphics41, img.p, false);
      uint32_t twin = 0, unwind = 0;
      for (uint32_t s : e.Dep(walk).sites)
        if (s != real) twin = s;
      size_t last = n;
      for (size_t i = 0; i < n; ++i) {
        if (twin && rf[i].BeginAddress == twin) unwind = rf[i].UnwindData;
        if (rf[i].BeginAddress) last = i;
      }
      const uint32_t cave = img.AddCave(sig.len + 0x20);
      if (!cave || !unwind || last == n) return Check(false, "resolve M6: a 14th copy of the walk's code planted");
      memcpy(img.p + cave, img.p + twin, sig.len);
      rf[last].BeginAddress = cave, rf[last].EndAddress = cave + sig.len, rf[last].UnwindData = unwind;
    }
    resolve::Engine e(rg::kManifest);
    const resolve::ModuleRun& run = e.ResolveModule(rg::kedterrainGraphics41, img.p, false);
    found[k] = e.Dep(walk).sites.size(), all[k] = run.forbid.all, why[k] = run.forbid.why;
    write[k] = false;
    for (uint16_t i = 0; i < rg::kManifest.depCount; ++i)
      if (rg::kDeps[i].module == rg::kedterrainGraphics41 && (rg::kDeps[i].flags & resolve::kWrite))
        write[k] = write[k] || e.Dep(i).state == resolve::State::Verified;
    target[k] = resolve::payload::AllowedIn(run, outside, nullptr);
  }
  char what[300];
  snprintf(what, sizeof(what),
           "resolve M6: the zone walk and its identical functions: %zu as installed (writes outside the zone allowed); the "
           "walk changed, %zu left, and one more, %zu: every write and every target of the module refused",
           found[0], found[1], found[2]);
  Check(found[0] == 13 && found[1] == 12 && found[2] == 14 && !all[0] && write[0] && target[0] && all[1] && !write[1] &&
            !target[1] && all[2] && !write[2] && !target[2],
        what);
  printf("     %s; %s\n", why[1].c_str(), why[2].c_str());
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
            e2.Dep(rg::VIS_getInstance).rva == kGetter,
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
              e3.Dep(rg::VIS_getInstance).rva == kGetter,
          "resolve M7: a forged cache entry (a dependency's place moved): not trusted, re-scanned by content, rewritten");
  }
  // M7b: a stale entry vouching for a changed module (M2's image under the clean entry's content): still refused.
  {
    Image bad;
    bad.Load(L"Visualizer.dll");
    bad.p[kGetter + Unmasked(rg::kSig_VIS_getInstance, 0x40)] ^= 0x01;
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
  // M7c: a constant changed in read-only data, which the cache's key does not cover: the entry is found, re-verified
  // and refused.
  {
    resolve::Engine w(rg::kManifest);
    w.ResolveModule(rg::kVisualizer, img.p);  // the entry as it should be
    Image bad;
    const bool loaded = bad.Load(L"Visualizer.dll");
    const resolve::FnSig& sig = rg::kDeps[rg::VIS_getInstance].sig;
    const bool has = loaded && sig.constCount;
    if (has) bad.p[resolve::pe::RipTarget(bad.p, kGetter + sig.consts[0].at, sig.consts[0].tail)] ^= 0x01;
    resolve::Engine e(rg::kManifest);
    const resolve::ModuleRun r = e.ResolveModule(rg::kVisualizer, bad.p);
    Check(has && r.staleCache && !r.fromCache && e.Dep(rg::VIS_getInstance).state == resolve::State::Changed,
          "resolve M7c: a cache entry for a module with a changed constant: re-verified, refused");
  }
  // M7d: the zone walk's 13 cached places: a hit keeps the writes; one listed twice in place of another is no 13.
  {
    Image etg;
    const bool loaded = etg.Load(L"edterrainGraphics41.dll");
    resolve::Engine a(rg::kManifest), b(rg::kManifest), c(rg::kManifest);
    bool ok = false, forged = false;
    if (loaded) {
      const resolve::ModuleRun ra = a.ResolveModule(rg::kedterrainGraphics41, etg.p);
      const resolve::ModuleRun rb = b.ResolveModule(rg::kedterrainGraphics41, etg.p);
      ok = rb.fromCache && !rb.forbid.all && b.Dep(rg::ETG_zoneWalk).sites.size() == 13 &&
           Ready(b, rg::kLeverImCount);
      resolve::cache::File f;
      if (resolve::cache::Read(ra.key, rg::kVersion, f))
        for (auto& d : f.deps)
          if (d.id == std::string(rg::kDeps[rg::ETG_zoneWalk].id) && d.sites.size() == 13) d.sites[12] = d.sites[11], forged = true;
      resolve::cache::Write(f);
      const resolve::ModuleRun rc = c.ResolveModule(rg::kedterrainGraphics41, etg.p);
      forged = forged && rc.staleCache && !rc.fromCache && c.Dep(rg::ETG_zoneWalk).sites == a.Dep(rg::ETG_zoneWalk).sites;
    }
    Check(ok && forged, "resolve M7d: the zone walk's 13 places from the cache: writes outside the zone allowed; a place "
                        "listed twice: the entry is dropped and the module scanned again");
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
  const bool slotOk = g_hooked.size() == 1 && g_hooked[0] == reinterpret_cast<void**>(img.p + kSmVtbl + 8);
  const bool emptyRefused = !resolve::ledger::HookSlot(resolve::Grant(), reinterpret_cast<void*>(&RecordHook), nullptr);
  const bool wide = !e.GrantFor(rg::GC_shadowMapSceneRenderVtbl, 0, 0x1000).ok();  // beyond the vtable
  const bool inside = resolve::ledger::Check(img.p + kSmVtbl + 8, 8);
  const bool outside = !resolve::ledger::Check(img.p + kSmVtbl + 16, 8);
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
  Check(!t.ok() && !permanent && why.find("no VR session") != std::string::npos && visxr::InstanceStaticRva() == kStatic,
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
  // DCS's state: b0 tone constants, t1 luminance.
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
    cgrade::ColorCb cb = vrfx::StockCb(1);
    cb.saturation = 1.4f, cb.warmR = 1.2f;  // a colour mode's: the check has its own stock ones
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
      gpttest::WaitGpuIdle(dev, c);
      v = cpass::IdVerdict(c, &o, 0);
    }
    return v;
  };
  const bool savedAssume = cpass::g_idAssumeForTests;

  cpass::g_idAssumeForTests = false;
  cpass::IdReset();
  auto entries = [] {
    int n = 0;
    for (const cpass::IdEntry& x : cpass::g_id) n += x.ps != nullptr;
    return n;
  };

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
  Check(!built || oneAtATime, "C2: the tone-map identity check runs one check at a time");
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
  // Fix / Enhanced: the changed tone map is refused after three checks, 90 frames apart; the unchanged one never.
  const uint32_t frame0 = cpass::g_rt.frame;
  auto inMode = [&](ID3D11PixelShader* ps) {
    c->PSSetShader(ps, nullptr, 0);
    int at = -1;
    for (int i = 0; i < 400 && at < 0; ++i) {
      cpass::g_rt.frame = frame0 + i;
      if (cpass::IdVerdict(c, &o, 0, true) == cpass::kIdDiffers) at = i;
      gpttest::WaitGpuIdle(dev, c);
    }
    return at;
  };
  const int modeDiff = built ? inMode(diff) : -2, modeSame = built ? inMode(same) : -2;
  // DCS's own shader reads the bloom at projPos.zw, which the check's vertex shader does not give: with a bloom that is not
  // even, the same tone map stays the same one in a colour mode, and the bloom is bound again. Mode 0 must give DCS's own
  // pixels: with that bloom the replica does not, also right after a colour mode accepted the shader.
  std::string dcsBloom(cpass::kPsHlsl);
  const std::string load = "bloomTexture.Load(int3(min(px * uint2(bw, bh) / max(uint2(tw, th), uint2(1, 1)), uint2(bw - 1, bh - 1)), 0)).rgb";
  const size_t at = dcsBloom.find(load);
  if (at != std::string::npos)
    dcsBloom.replace(at, load.size(), "bloomTexture.Load(int3(min(uint2(saturate(i.projPos.zw) * float2(bw, bh)), uint2(bw - 1, bh - 1)), 0)).rgb");
  std::vector<uint8_t> bloomB;
  ID3D11PixelShader* bloomPs = nullptr;
  ID3D11Texture2D* bloomTex = nullptr;
  ID3D11ShaderResourceView* bloomSrv = nullptr;
  if (built && at != std::string::npos && cpass::CompileOne(compile, dcsBloom.c_str(), "ps_5_0", stock, bloomB, err)) {
    dev->CreatePixelShader(bloomB.data(), bloomB.size(), nullptr, &bloomPs);
    std::vector<float> px(16 * 16 * 4);
    for (size_t p = 0; p < 16 * 8; ++p) px[p * 4] = px[p * 4 + 1] = px[p * 4 + 2] = 2.0f;  // the upper half
    const CD3D11_TEXTURE2D_DESC td(DXGI_FORMAT_R32G32B32A32_FLOAT, 16, 16, 1, 1);
    const D3D11_SUBRESOURCE_DATA sd{px.data(), 16 * 16, 0};
    if (SUCCEEDED(dev->CreateTexture2D(&td, &sd, &bloomTex))) dev->CreateShaderResourceView(bloomTex, nullptr, &bloomSrv);
  }
  const bool bloomMade = bloomPs && bloomSrv;
  int bloomMode = -2, bloomOff = -1, bloomAfter = -1, bloomFirst = -1;
  bool bloomBack = false;
  if (bloomMade) {
    cpass::IdReset();
    c->PSSetShaderResources(2, 1, &bloomSrv);
    bloomMode = inMode(bloomPs);
    ID3D11ShaderResourceView* t2 = nullptr;
    c->PSGetShaderResources(2, 1, &t2);
    bloomBack = t2 == bloomSrv;
    if (t2) t2->Release();
    cpass::g_rt.frame += cpass::kIdAgainFrames;
    bloomAfter = verdict(bloomPs, &bloomFirst);
    cpass::IdReset();
    bloomOff = verdict(bloomPs, &bloomFirst);
  }
  Check(bloomMade && bloomMode == -1 && bloomBack, "F3: DCS's Bloom does not end Fix and Enhanced");
  Check(bloomMade && bloomOff == cpass::kIdDiffers && bloomAfter == cpass::kIdDiffers,
        "F3: with a bloom the replica does not give, Mode 0 leaves DCS's tone map alone, also after a colour mode");
  // One differing check in Mode 0 is not a colour mode's verdict: that one still makes three of its own.
  cpass::IdReset();
  int offFirst = -1;
  const int offDiff = built ? verdict(diff, &offFirst) : -1;
  const int modeAfterOff = built ? inMode(diff) : -2;
  Check(offDiff == cpass::kIdDiffers && modeAfterOff >= 2 * int(cpass::kIdAgainFrames),
        "F3: a tone map refused in Mode 0 is checked three times anew for Fix and Enhanced");
  c->PSSetShader(nullptr, nullptr, 0);
  ID3D11ShaderResourceView* const none = nullptr;
  c->PSSetShaderResources(2, 1, &none);
  cpass::g_rt.frame = frame0;
  cpass::IdReset();
  cpass::g_idAssumeForTests = savedAssume;
  printf("     F3: in a colour mode: changed refused at frame %d, unchanged %d\n", modeDiff, modeSame);
  Check(modeDiff >= 2 * int(cpass::kIdAgainFrames) && modeSame == -1,
        "F3: Fix and Enhanced end when DCS's tone map is another one (three checks), and stay on the one they were made for");
  Check(built && firstSame == cpass::kIdIssued && vSame == cpass::kIdSame && firstDiff == cpass::kIdIssued &&
            vDiff == cpass::kIdDiffers && restored,
        "F3: Mode 0 swaps DCS's tone map only after its output equals the stock replica's (WARP: the replica's own "
        "source passes, a changed curve is refused; no swap while the verdict is pending; DCS's state put back)");
  printf("     F3: changed tone map refused, largest difference %.4g\n", worst);
  auto rel = [](auto* p) {
    if (p) p->Release();
  };
  rel(same), rel(diff), rel(b0), rel(lumSrv), rel(lum), rel(bloomPs), rel(bloomSrv), rel(bloomTex);
  o.Release();
  rel(c), rel(dev);
}

// Every module, every dependency: the place this DCS build is known to have it at (AsExpected). The other tests take
// 2.9.33's addresses through Place / Hint, which ask the resolver; this is the check that the resolver is right.
void Places() {
  for (uint8_t m = 0; m < rg::kModuleCount; ++m) {
    char what[160];
    snprintf(what, sizeof(what), "resolve places: installed %ls: nothing refused, every place and learnt offset the known one",
             DllOf(m));
    Check(AsExpected(Installed(m), m), what);
  }
}

// M9: a near twin of every function the manifest finds by a pattern or by its signature (the other functions are named
// by a vtable slot, a call or an export: which one they are comes from there, the hash only says the code is as analysed).
// The masks leave addresses out of the hash, so a copy whose every masked address differs counts as the same code: with
// both present the function is ambiguous and refused, never one of them taken. A copy that differs in code too: refused
// when found by its pattern (the head matches twice); found by its signature, the true one stays. What this cannot show:
// a build where only a function with other constants is left is taken, but for the constants M10 covers.
void NearTwins() {
  int twins = 0, wrong = 0, wanted = 0;
  for (uint16_t i = 0; i < rg::kManifest.depCount; ++i) {
    const resolve::Dep& d = rg::kDeps[i];
    if (d.kind != resolve::Kind::Function || (d.flags & resolve::kAnchor)) continue;  // anchors: every match is forbidden
    if (d.find != resolve::Find::Pattern && d.find != resolve::Find::Hash) continue;
    const bool pattern = d.find == resolve::Find::Pattern;
    for (const bool codeToo : {false, true}) {
      Image img;
      ++wanted;
      if (!img.Load(DllOf(d.module), 0x10000 + d.sig.len)) continue;
      const uint32_t f = Here(i), cave = img.AddCave(d.sig.len + 0x20), twin = cave + 0x10;
      if (!cave) {
        ++wrong;
        continue;
      }
      memcpy(img.p + twin, img.p + f, d.sig.len);
      for (uint16_t k = 0; k < d.sig.maskCount; ++k)  // every constant and callee another one
        if (d.sig.masks[k].kind == resolve::kRip || d.sig.masks[k].kind == resolve::kCall)
          img.p[twin + d.sig.masks[k].at] ^= 0x10;
      if (codeToo) img.p[twin + Unmasked(d.sig, d.sig.len - 16)] ^= 0x01;
      // Its own .pdata entry: the table's last one (the cave is behind all code, the table stays sorted).
      const IMAGE_DATA_DIRECTORY dir = img.Nt()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
      auto* rf = reinterpret_cast<IMAGE_RUNTIME_FUNCTION_ENTRY*>(img.p + dir.VirtualAddress);
      const size_t n = dir.Size / sizeof(*rf);
      uint32_t unwind = 0;
      size_t last = n;
      for (size_t k = 0; k < n; ++k) {
        if (rf[k].BeginAddress == f) unwind = rf[k].UnwindData;
        if (rf[k].BeginAddress) last = k;
      }
      if (!unwind || last == n) {
        ++wrong;
        continue;
      }
      rf[last].BeginAddress = twin, rf[last].EndAddress = twin + d.sig.len, rf[last].UnwindData = unwind;
      resolve::Engine e(rg::kManifest);
      e.ResolveModule(d.module, img.p, false);
      const resolve::Outcome& o = e.Dep(i);
      const bool ok = codeToo && !pattern ? o.state == resolve::State::Verified && o.rva == f
                                          : o.state == resolve::State::Ambiguous;
      ++twins;
      if (ok) continue;
      ++wrong;
      printf("     resolve M9: %s with a near twin (%s): state %d at 0x%x\n", d.id, codeToo ? "code differs" : "same code",
             static_cast<int>(o.state), o.rva);
    }
  }
  char what[256];
  snprintf(what, sizeof(what),
           "resolve M9: %d near twins planted (every function found by pattern or signature, every address in it changed, "
           "with and without a changed code byte): none taken for the function", twins);
  Check(twins == wanted && wanted >= 50 && !wrong, what);
}

// M10: the constants whose contents the signature holds (pe.h, Const). Each one moved elsewhere in the image: the same
// bytes there are the same function, one bit changed there refuses it.
void Constants() {
  int fns = 0, planted = 0, wrong = 0;
  for (uint16_t i = 0; i < rg::kManifest.depCount; ++i) {
    const resolve::Dep& d = rg::kDeps[i];
    if (d.kind != resolve::Kind::Function || !d.sig.constCount) continue;
    ++fns;
    Image img;
    const uint32_t f = Here(i), cave = img.Load(DllOf(d.module), 0x20000) ? img.AddCave(0x100) : 0;
    if (!cave) {
      ++wrong;
      continue;
    }
    for (uint16_t k = 0; k < d.sig.constCount; ++k) {
      const resolve::Const& c = d.sig.consts[k];
      uint8_t* field = img.p + f + c.at;
      // The width, from the instruction itself: 66 [REX] 0F 6F movdqa 16 bytes, 2E / 2F (u)comisd 8.
      const uint8_t op = field[-2];
      if (field[-3] != 0x0F || c.len != (op == 0x6F ? 16 : op == 0x2E || op == 0x2F ? 8 : 0)) {
        ++wrong;
        printf("     resolve M10: %s constant %d: %d bytes, opcode %02x\n", d.id, k, c.len, op);
      }
      int32_t was;
      memcpy(&was, field, 4);
      memcpy(img.p + cave, img.p + resolve::pe::RipTarget(img.p, f + c.at, c.tail), c.len);
      const int32_t now = static_cast<int32_t>(cave) - static_cast<int32_t>(f + c.at + 4 + c.tail);
      memcpy(field, &now, 4);
      for (const bool changed : {false, true}) {
        img.p[cave + c.len - 1] ^= changed ? 0x01 : 0x00;
        resolve::Engine e(rg::kManifest);
        e.ResolveModule(d.module, img.p, false);
        const resolve::Outcome& o = e.Dep(i);
        const bool ok = changed ? o.state == resolve::State::Changed && std::string(o.why).find("constant") != std::string::npos
                                : o.state == resolve::State::Verified && o.rva == f;
        ++planted;
        if (ok) continue;
        ++wrong;
        printf("     resolve M10: %s constant %d %s: state %d (%s)\n", d.id, k, changed ? "changed" : "moved",
               static_cast<int>(o.state), std::string(o.why).c_str());
      }
      memcpy(field, &was, 4);
    }
  }
  char what[200];
  snprintf(what, sizeof(what),
           "resolve M10: %d constants of %d functions moved: the same bytes verify, one changed bit refuses", planted / 2, fns);
  Check(fns >= 19 && planted >= 100 && !wrong, what);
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
    Places();
    NearTwins();
    Constants();
    Forbidden();
    ForbiddenCount();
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
