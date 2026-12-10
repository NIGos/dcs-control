// Update-robust wave 1, stream S2 (Visualizer): the levers that used per-stamp tables beside the OpenXR dispatch
// table, now found by content (resolve/manifest_gen.h):
//   GPU pass timing xrEndFrame   OpenXR vtable by RTTI, vt[10]'s target by its masked hash
//   pass flush xrBeginFrame      the same vtable, vt[9]
//   view profile pacer wait      the render-side pacer wait and its caller by pattern + masked hash, the one
//                                `mov rcx, [rip+static]; call wait` in the caller, the static = its RIP target, the
//                                wait field = the displacement its three stores agree on
//   low-power pacer              the pacer loop's function by pattern + masked hash (its 8 site bytes masked), the
//                                site by the bytes around it inside that function
// Mutations on private copies of the installed Visualizer.dll (rstest::Image; the install is only read):
//   clean (the old tables' RVAs as oracles), M0 restamp, M1 moved (wait / loop function to a new code section with
//   callers, .pdata and chained unwind entries moved; vt[10]'s target moved and its slot rewritten), M2 one changed
//   byte (each lever refused alone, one line), M3 / M3b the wait field changed in every / one store, M4 a function's
//   pattern twice, M5 the OpenXR class's RTTI twice, our own patches in place (dcs-cpu-opt's jump in the wait, this
//   payload's pacer call at the site: still verified), M7 a stale cache vouching for changed code, W the ledger.
// Then the product code (gpt / pflush / vprof / pacer) through the payload engine on the same images, and on the
// loader-mapped Visualizer.dll. Included from test_main.cpp after resolve_test.h.
#pragma once

#include <set>
#include <string>
#include <vector>

namespace rs2test {

namespace rg = resolve::gen;
using rstest::Image;

// The analysed 2.9.32 / 2.9.33 places (the old gpu_pass_timing.h / pass_flush.h / view_profile.h / pacer.h tables).
constexpr uint32_t kVt = 0x23f8c8, kBegin = 0x150fc0, kEnd = 0x151130;
constexpr uint32_t kWait = 0xbabc0, kCaller = 0x185dd0, kCall = 0x185f8f, kStatic = 0x2ef508, kField = 0x118;
constexpr uint32_t kLoop = 0xba810, kSite = 0xba95e;
constexpr uint32_t kFieldUses[3] = {kWait + 0x26, kWait + 0xe4, kWait + 0x126};  // the wait's stores of its time
constexpr uint32_t kCpuOptPatch = kWait + 0x86;                                 // dcs-cpu-opt's 6 bytes

bool GptReady(resolve::Engine& e) { return e.Lever(rg::kLeverGpuPassTimingXr).ready; }
bool PfReady(resolve::Engine& e) { return e.Lever(rg::kLeverPassFlushXr).ready; }
bool VpReady(resolve::Engine& e) { return e.Lever(rg::kLeverViewProfilePacer).ready; }
bool PcReady(resolve::Engine& e) { return e.Lever(rg::kLeverLowPowerPacer).ready; }
bool AllReady(resolve::Engine& e) { return GptReady(e) && PfReady(e) && VpReady(e) && PcReady(e); }
bool Places(resolve::Engine& e) {
  return e.Dep(rg::VIS_openXrVtbl).rva == kVt && e.Dep(rg::VIS_openXr_beginFrame).rva == kBegin &&
         e.Dep(rg::VIS_openXr_endFrame).rva == kEnd && e.Dep(rg::VIS_pacerWait).rva == kWait &&
         e.Dep(rg::VIS_pacerWaitCaller).rva == kCaller && e.Dep(rg::VIS_pacerWaitCall).rva == kCall &&
         e.Dep(rg::VIS_pacerStatic).rva == kStatic && e.Dep(rg::VIS_pacerWaitField).value == kField &&
         e.Dep(rg::VIS_pacerLoop).rva == kLoop && e.Dep(rg::VIS_pacerLoopSite).rva == kSite;
}
const std::string& Line(resolve::Engine& e, uint16_t lever) {
  static std::string s;
  s = e.Lever(lever).line;
  return s;
}
bool Has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

// A fresh engine over the Visualizer image (no cache).
struct Res {
  resolve::Engine e{rg::kManifest};
  const resolve::ModuleRun* run = nullptr;
  explicit Res(const uint8_t* p) { run = &e.ResolveModule(rg::kVisualizer, p, false); }
};

// Forget the payload engine's Visualizer resolution: it re-resolves only when the image address changes, and a freed
// private image's address can come back for the next one. Called before and after every payload-engine use here.
void ResetPayload() {
  std::lock_guard<std::mutex> lock(resolve::payload::Mu());
  resolve::payload::Get().ResolveModule(rg::kVisualizer, nullptr);
}

// Moves the function at `f` (signature `sig`) to a new code section: its out-of-function rel32 / RIP displacements
// re-aimed, every E8 / E9 reaching it retargeted, its .pdata entries (and the chained entries inside their unwind
// info) moved, the old body destroyed. The new RVA, 0 on failure. *callers: retargeted calls.
uint32_t MoveFn(Image& img, uint32_t f, const resolve::FnSig& sig, int* callers) {
  const uint32_t cave = img.AddCave(0x1000);
  if (!cave) return 0;
  const int64_t delta = static_cast<int64_t>(cave) - f;
  memcpy(img.p + cave, img.p + f, sig.len);
  for (uint16_t i = 0; i < sig.maskCount; ++i) {
    const resolve::Mask& m = sig.masks[i];
    if (m.kind == resolve::kExtract || m.len != 4) continue;  // fields and our own patch ranges: not relocations
    int32_t d;
    memcpy(&d, img.p + f + m.at, 4);
    const int64_t target = static_cast<int64_t>(f) + m.at + 4 + m.tail + d;
    const int32_t nd = static_cast<int32_t>(target - (static_cast<int64_t>(cave) + m.at + 4 + m.tail));
    memcpy(img.p + cave + m.at, &nd, 4);
  }
  if (callers) *callers = img.Retarget(f, cave, f, f + sig.len);
  const IMAGE_DATA_DIRECTORY dir = img.Nt()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
  auto* rf = reinterpret_cast<IMAGE_RUNTIME_FUNCTION_ENTRY*>(img.p + dir.VirtualAddress);
  const size_t n = dir.Size / sizeof(*rf);
  std::set<IMAGE_RUNTIME_FUNCTION_ENTRY*> moved;
  auto shift = [&](IMAGE_RUNTIME_FUNCTION_ENTRY* e) {
    if (moved.count(e) || e->BeginAddress < f || e->BeginAddress >= f + sig.len) return;
    e->BeginAddress = static_cast<DWORD>(e->BeginAddress + delta);
    e->EndAddress = static_cast<DWORD>(e->EndAddress + delta);
    moved.insert(e);
  };
  for (size_t i = 0; i < n; ++i) {
    if (rf[i].BeginAddress < f || rf[i].BeginAddress >= f + sig.len) continue;
    uint32_t unwind = rf[i].UnwindData;
    shift(&rf[i]);
    for (int depth = 0; depth < 16; ++depth) {  // chained parts name their root: moved with it
      const uint8_t flags = img.p[unwind] >> 3, codes = img.p[unwind + 2];
      if (!(flags & UNW_FLAG_CHAININFO)) break;
      auto* chained = reinterpret_cast<IMAGE_RUNTIME_FUNCTION_ENTRY*>(img.p + unwind + 4 + ((codes + 1u) & ~1u) * 2);
      unwind = chained->UnwindData;
      shift(chained);
    }
  }
  memset(img.p + f, 0xCC, sig.len);
  return cave;
}

// A second pointer to the vtable's complete object locator at the end of its .rdata: a second vtable of that class.
bool DuplicateRtti(Image& img, uint32_t vt) {
  uint64_t col;
  memcpy(&col, img.p + vt - 8, 8);
  uint32_t at = 0;
  for (const resolve::pe::Section& s : resolve::pe::Sections(img.p))
    if (!(s.chars & IMAGE_SCN_MEM_EXECUTE) && !(s.chars & IMAGE_SCN_MEM_WRITE) && s.va < vt && vt < s.va + s.size)
      at = (s.va + s.size - 32) & ~7u;
  if (at) memcpy(img.p + at, &col, 8);
  return at != 0;
}

void Clean() {
  Image img;
  if (!img.Load(L"Visualizer.dll")) {
    Check(false, "s2: Visualizer.dll mapped");
    return;
  }
  Res r(img.p);
  const bool ok = AllReady(r.e) && Places(r.e) && r.run->refused == 0 && r.run->moved == 0;
  if (!ok)
    for (uint16_t l : {rg::kLeverGpuPassTimingXr, rg::kLeverPassFlushXr, rg::kLeverViewProfilePacer, rg::kLeverLowPowerPacer})
      if (!r.e.Lever(l).ready) printf("     %s\n", r.e.Lever(l).line.c_str());
  Check(ok,
        "s2: installed Visualizer: OpenXR vtable 0x23f8c8 (RTTI), vt[9] 0x150fc0 and vt[10] 0x151130 verified; pacer "
        "wait 0xbabc0, its caller 0x185dd0 and call 0x185f8f, static 0x2ef508, wait field +0x118 (three stores "
        "agree); pacer loop 0xba810, site 0xba95e: the old tables' RVAs, nothing moved or refused, four levers ready");
  // M0: restamp only.
  img.Nt()->FileHeader.TimeDateStamp ^= 0x00a5a5a5u;
  Res r0(img.p);
  Check(AllReady(r0.e) && Places(r0.e),
        "s2 M0: Visualizer with another PE stamp and the same code: the four levers ready at the same places");
}

void Moved() {
  // M1a: the pacer wait moved (two callers retargeted, its chained .pdata parts moved).
  {
    Image img;
    img.Load(L"Visualizer.dll");
    int callers = 0;
    const uint32_t cave = MoveFn(img, kWait, rg::kSig_VIS_pacerWait, &callers);
    Res r(img.p);
    Check(cave && callers == 2 && VpReady(r.e) && r.e.Dep(rg::VIS_pacerWait).rva == cave &&
              r.e.Dep(rg::VIS_pacerStatic).rva == kStatic && r.e.Dep(rg::VIS_pacerWaitField).value == kField &&
              r.run->moved >= 1,
          "s2 M1: the pacer wait moved to a new code section (its 2 callers retargeted): found at its new place, the "
          "call to it and the static verified through it, the field still +0x118; view profile ready");
    printf("     s2 M1: pacer wait 0xbabc0 -> 0x%x, %d callers, %d dependencies moved\n", cave, callers, r.run->moved);
  }
  // M1b: the pacer loop's function moved: the site found inside it at its new place.
  {
    Image img;
    img.Load(L"Visualizer.dll");
    int callers = 0;
    const uint32_t cave = MoveFn(img, kLoop, rg::kSig_VIS_pacerLoop, &callers);
    Res r(img.p);
    Check(cave && PcReady(r.e) && r.e.Dep(rg::VIS_pacerLoop).rva == cave &&
              r.e.Dep(rg::VIS_pacerLoopSite).rva == cave + (kSite - kLoop),
          "s2 M1: the pacer loop's function moved: found by content at its new place, the site inside it; low-power "
          "pacer ready there");
  }
  // M1c: vt[10]'s target moved and the slot pointing at it.
  {
    Image img;
    img.Load(L"Visualizer.dll");
    const uint32_t cave = MoveFn(img, kEnd, rg::kSig_VIS_openXr_endFrame, nullptr);
    const uint64_t ptr = img.Nt()->OptionalHeader.ImageBase + cave;
    if (cave) memcpy(img.p + kVt + 8 * 10, &ptr, 8);
    Res r(img.p);
    Check(cave && GptReady(r.e) && PfReady(r.e) && r.e.Dep(rg::VIS_openXr_endFrame).rva == cave,
          "s2 M1: the xrEndFrame wrapper moved (vt[10] points at its new place): verified there, GPU pass timing ready");
  }
}

void Changed() {
  struct Case {
    uint32_t at;
    uint16_t lever;
    const char* dep;
    const char* what;
  };
  const Case cases[] = {
      {kEnd + rstest::Unmasked(rg::kSig_VIS_openXr_endFrame, 0x40), rg::kLeverGpuPassTimingXr, "vis.openXr.endFrame",
       "the xrEndFrame wrapper"},
      {kBegin + rstest::Unmasked(rg::kSig_VIS_openXr_beginFrame, 0x40), rg::kLeverPassFlushXr, "vis.openXr.beginFrame",
       "the xrBeginFrame wrapper"},
      {kWait + rstest::Unmasked(rg::kSig_VIS_pacerWait, 0x40), rg::kLeverViewProfilePacer, "vis.pacer.wait",
       "the pacer wait"},
      {kCaller + rstest::Unmasked(rg::kSig_VIS_pacerWaitCaller, 0x100), rg::kLeverViewProfilePacer,
       "vis.pacer.waitCaller", "the wait's caller"},
      {kLoop + rstest::Unmasked(rg::kSig_VIS_pacerLoop, 0x100), rg::kLeverLowPowerPacer, "vis.pacer.loop",
       "the pacer loop"},
      {kSite + 8 + 4, rg::kLeverLowPowerPacer, "vis.pacer.loop", "a byte right after the pacer site"},
  };
  const uint16_t all[] = {rg::kLeverGpuPassTimingXr, rg::kLeverPassFlushXr, rg::kLeverViewProfilePacer,
                          rg::kLeverLowPowerPacer};
  for (const Case& c : cases) {
    Image img;
    img.Load(L"Visualizer.dll");
    img.p[c.at] ^= 0x01;
    Res r(img.p);
    bool othersReady = true;
    for (uint16_t l : all)
      if (l != c.lever) othersReady = othersReady && r.e.Lever(l).ready;
    const std::string line = Line(r.e, c.lever);
    char what[320];
    snprintf(what, sizeof(what),
             "s2 M2: one byte changed in %s (+0x%x): only its lever refused, one line naming %s as changed", c.what,
             c.at, c.dep);
    Check(!r.e.Lever(c.lever).ready && othersReady && Has(line, c.dep) && Has(line, "changed") &&
              Has(line, rg::kLevers[c.lever].name),
          what);
    if (&c == &cases[0]) printf("     %s\n", line.c_str());
  }
  // The call that hands the wait its object loads into another register: the call site is not there.
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.p[kCall + 2] = 0x15;  // mov rdx, [rip+disp]
    Res r(img.p);
    Check(!VpReady(r.e) && GptReady(r.e) && PcReady(r.e),
          "s2 M2: `mov rcx, [static]` before the wait call turned into `mov rdx`: the view profile refused");
  }
}

void Field() {
  // M3: the wait field changed in all three stores: learnt.
  {
    Image img;
    img.Load(L"Visualizer.dll");
    for (uint32_t u : kFieldUses) {
      const int32_t v = 0x120;
      memcpy(img.p + u, &v, 4);
    }
    Res r(img.p);
    Check(VpReady(r.e) && r.e.Dep(rg::VIS_pacerWaitField).value == 0x120 &&
              r.e.Dep(rg::VIS_pacerWaitField).how == resolve::How::Extracted,
          "s2 M3: the pacer wait's field moved to +0x120 in all three stores: learnt from the code, view profile ready");
    ResetPayload();
    const vprof::PacerRead p = vprof::PacerOf(img.p);
    ResetPayload();
    Check(p.staticRva == kStatic && p.field == 0x120, "s2 M3: the view profile reads the learnt field (+0x120)");
  }
  // M3b: in one store only.
  {
    Image img;
    img.Load(L"Visualizer.dll");
    const int32_t v = 0x120;
    memcpy(img.p + kFieldUses[1], &v, 4);
    Res r(img.p);
    Check(!VpReady(r.e) && r.e.Dep(rg::VIS_pacerWaitField).state == resolve::State::Changed &&
              Has(Line(r.e, rg::kLeverViewProfilePacer), "uses disagree") && GptReady(r.e) && PcReady(r.e),
          "s2 M3b: the wait field changed in one store only: its uses disagree, the view profile refused");
  }
}

void Duplicates() {
  // M4: a function's head pattern twice.
  struct Case {
    uint32_t fn;
    uint16_t lever, dep;
    const char* what;
  };
  const Case cases[] = {{kWait, rg::kLeverViewProfilePacer, rg::VIS_pacerWait, "the pacer wait"},
                        {kCaller, rg::kLeverViewProfilePacer, rg::VIS_pacerWaitCaller, "the wait's caller"},
                        {kLoop, rg::kLeverLowPowerPacer, rg::VIS_pacerLoop, "the pacer loop"}};
  for (const Case& c : cases) {
    Image img;
    img.Load(L"Visualizer.dll");
    const uint32_t cave = img.AddCave(0x1000);
    if (cave) memcpy(img.p + cave + 0x10, img.p + c.fn, 0x40);
    Res r(img.p);
    char what[200];
    snprintf(what, sizeof(what), "s2 M4: %s's pattern twice: ambiguous, its lever refused (never \"the first one\")",
             c.what);
    Check(cave && !r.e.Lever(c.lever).ready && r.e.Dep(c.dep).state == resolve::State::Ambiguous &&
              Has(Line(r.e, c.lever), "ambiguous"),
          what);
  }
  // M5: the OpenXR class's RTTI twice.
  {
    Image img;
    img.Load(L"Visualizer.dll");
    const bool dup = DuplicateRtti(img, kVt);
    Res r(img.p);
    Check(dup && !GptReady(r.e) && !PfReady(r.e) && r.e.Dep(rg::VIS_openXrVtbl).state == resolve::State::Ambiguous &&
              VpReady(r.e) && PcReady(r.e),
          "s2 M5: the OpenXR class's RTTI twice: its vtable ambiguous, GPU pass timing and pass flush refused");
  }
}

void OwnPatches() {
  // dcs-cpu-opt's pacer patch inside the wait (`jmp stub; nop`), and this payload's own pacer patch at the site
  // (`call [slot]; nop`): both in place, the levers still resolve at the same places.
  Image img;
  img.Load(L"Visualizer.dll");
  static const uint8_t kCpuOpt[6] = {0xE9, 0x10, 0x20, 0x30, 0x00, 0x90};
  static const uint8_t kOwn[8] = {0xFF, 0x15, 0xF2, 0x0F, 0x10, 0x00, 0x66, 0x90};
  const bool cpuOptSite = memcmp(img.p + kCpuOptPatch, "\xF3\x90\xF3\x90\xF3\x90", 6) == 0;
  memcpy(img.p + kCpuOptPatch, kCpuOpt, 6);
  memcpy(img.p + kSite, kOwn, 8);
  Res r(img.p);
  Check(cpuOptSite && AllReady(r.e) && Places(r.e),
        "s2: dcs-cpu-opt's patch in the pacer wait and this payload's earlier patch at the pacer site leave both "
        "levers verified at the same places (those bytes are ours: masked; the install checks the site itself)");
}

void StaleCache() {
  wchar_t cur[MAX_PATH];
  GetCurrentDirectoryW(MAX_PATH, cur);
  const std::wstring savedDir = resolve::cache::g_dir;
  const bool savedOff = resolve::cache::g_disabled;
  resolve::cache::g_dir = std::wstring(cur) + L"\\resolve_cache_s2";
  resolve::cache::g_disabled = false;
  Image img;
  img.Load(L"Visualizer.dll");
  resolve::Engine e1(rg::kManifest);
  const resolve::ModuleRun r1 = e1.ResolveModule(rg::kVisualizer, img.p);
  resolve::Engine e2(rg::kManifest);
  const resolve::ModuleRun r2 = e2.ResolveModule(rg::kVisualizer, img.p);
  const bool hit = r1.cacheWritten && r2.fromCache && AllReady(e2) && Places(e2);
  // M7: the clean entry under the key of an image whose xrEndFrame wrapper changed.
  Image bad;
  bad.Load(L"Visualizer.dll");
  bad.p[kEnd + rstest::Unmasked(rg::kSig_VIS_openXr_endFrame, 0x40)] ^= 0x01;
  resolve::cache::File f;
  const bool read = resolve::cache::Read(r1.key, rg::kVersion, f);
  f.key = {r1.key.module, resolve::pe::Stamp(bad.p), resolve::pe::SizeOfImage(bad.p), resolve::pe::TextDigest(bad.p)};
  resolve::cache::Write(f);
  resolve::Engine e3(rg::kManifest);
  const resolve::ModuleRun r3 = e3.ResolveModule(rg::kVisualizer, bad.p);
  const bool stale = read && r3.staleCache && !r3.fromCache && !GptReady(e3) &&
                     !e3.GrantFor(rg::VIS_openXr_endFrame).ok() && PfReady(e3) && VpReady(e3) && PcReady(e3);
  resolve::cache::g_dir = savedDir;
  resolve::cache::g_disabled = savedOff;
  Check(hit, "s2 cache: a hit re-verifies the four levers at their cached places");
  Check(stale,
        "s2 M7: a cache entry vouching for a Visualizer whose xrEndFrame wrapper changed: re-verified, re-scanned, "
        "GPU pass timing refused (no grant), the other three ready");
}

std::vector<void**> g_hooked;
bool RecordHook(void** slot, void*, void**) {
  g_hooked.push_back(slot);
  return true;
}

void Ledger() {
  Image img;
  img.Load(L"Visualizer.dll");
  Res r(img.p);
  auto* savedHook = resolve::ledger::g_hookSlot;
  resolve::ledger::g_hookSlot = &RecordHook;
  resolve::ledger::Reset();
  resolve::ledger::g_on = true;
  g_hooked.clear();
  const resolve::Grant slot = r.e.GrantFor(rg::VIS_openXrVtbl, 8 * 10, 8);
  const resolve::Grant site = r.e.GrantFor(rg::VIS_pacerLoopSite, 0, 8);
  resolve::ledger::Register(slot);
  resolve::ledger::Register(site);
  const bool hooked = resolve::ledger::HookSlot(slot, reinterpret_cast<void*>(&RecordHook), nullptr);
  const bool slotOk = g_hooked.size() == 1 && g_hooked[0] == reinterpret_cast<void**>(img.p + kVt + 80);
  const bool siteOk = site.data() == img.p + kSite && site.size() == 8 && resolve::ledger::Check(img.p + kSite, 8);
  const uint64_t v0 = resolve::ledger::g_violations.load();
  const bool neighbours = !resolve::ledger::Check(img.p + kVt + 72, 8) && !resolve::ledger::Check(img.p + kVt + 88, 8) &&
                          !resolve::ledger::Check(img.p + kSite + 1, 8) && !resolve::ledger::Check(img.p + kSite - 1, 1);
  const uint64_t v1 = resolve::ledger::g_violations.load();
  // pacer.h writes only through its grant: an empty one, or one not registered while the ledger is on, writes nothing.
  static const uint8_t patch[8] = {0xFF, 0x15, 0, 0, 0, 0, 0x66, 0x90};
  resolve::ledger::Reset();
  const bool emptyRefused = !pacer::PatchSite(resolve::Grant(), patch);
  const bool unregistered = !pacer::PatchSite(site, patch) && resolve::ledger::g_violations.load() == 1 &&
                            memcmp(img.p + kSite, "\xF3\x90\xF3\x90\xF3\x90\xF3\x90", 8) == 0;
  resolve::ledger::g_on = false;
  resolve::ledger::Reset();
  resolve::ledger::g_hookSlot = savedHook;
  Check(hooked && slotOk && siteOk && v1 - v0 == 4 && emptyRefused && unregistered,
        "s2 W: vt[10] is written only through its one-pointer grant, the pacer site only through its 8-byte grant; "
        "the neighbouring entries and bytes are ledger violations; pacer.h's patch refuses an empty or unregistered "
        "grant (nothing written)");
}

std::vector<std::string> g_lines;
void CollectLine(const char* l) { g_lines.emplace_back(l); }

// The product code through the payload engine: gpt / pflush / vprof / pacer on private images.
void Product() {
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.Nt()->FileHeader.TimeDateStamp += 7;  // restamped: no table of stamps left anywhere
    ResetPayload();
    std::string why;
    const visxr::SlotHook end = gpt::XrEndSlot(img.p, &why);
    const visxr::SlotHook begin = pflush::XrBeginSlot(img.p, &why);
    const vprof::PacerRead p = vprof::PacerOf(img.p, &why);
    const resolve::Grant site = pacer::SiteGrant(img.p, &why);
    Check(end.slot.data() == img.p + kVt + 80 && end.slot.size() == 8 && end.fn == img.p + kEnd &&
              begin.slot.data() == img.p + kVt + 72 && begin.fn == img.p + kBegin && p.staticRva == kStatic &&
              p.field == static_cast<int32_t>(kField) && site.data() == img.p + kSite && site.size() == 8,
          "s2 product: on a restamped Visualizer, GPU pass timing gets vt[10] and the verified wrapper, pass flush "
          "vt[9], the view profile static 0x2ef508 and field +0x118, the low-power pacer its 8 site bytes");
    ResetPayload();
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.p[kWait + rstest::Unmasked(rg::kSig_VIS_pacerWait, 0x40)] ^= 0x01;
    img.p[kLoop + rstest::Unmasked(rg::kSig_VIS_pacerLoop, 0x100)] ^= 0x01;
    img.p[kEnd + rstest::Unmasked(rg::kSig_VIS_openXr_endFrame, 0x40)] ^= 0x01;
    img.p[kBegin + rstest::Unmasked(rg::kSig_VIS_openXr_beginFrame, 0x40)] ^= 0x01;
    ResetPayload();
    auto* savedLog = resolve::g_log;
    resolve::g_log = &CollectLine;
    g_lines.clear();
    for (uint16_t l : {rg::kLeverGpuPassTimingXr, rg::kLeverPassFlushXr, rg::kLeverViewProfilePacer,
                       rg::kLeverLowPowerPacer})
      visxr::g_logged[l] = false;
    std::string why;
    bool refused = true;
    for (int twice = 0; twice < 2; ++twice) {
      refused = refused && !gpt::XrEndSlot(img.p, &why).slot.ok() && !pflush::XrBeginSlot(img.p, &why).slot.ok() &&
                vprof::PacerOf(img.p, &why).staticRva == 0 && !pacer::SiteGrant(img.p, &why).ok();
    }
    resolve::g_log = savedLog;
    int off = 0;
    for (const std::string& l : g_lines) off += Has(l, " off: ") ? 1 : 0;
    Check(refused && off == 4,
          "s2 product: each of the four levers refused on changed code says so in exactly one log line (asked twice)");
    for (const std::string& l : g_lines)
      if (Has(l, " off: ")) printf("     %s\n", l.c_str());
    ResetPayload();
  }
  // The loader-mapped Visualizer.dll (relocated pointers, the payload's own case).
  if (HMODULE real = dcsinstall::LoadBinary(L"Visualizer.dll")) {
    auto* b = reinterpret_cast<const uint8_t*>(real);
    ResetPayload();
    std::string why;
    const visxr::SlotHook end = gpt::XrEndSlot(b, &why);
    const visxr::SlotHook begin = pflush::XrBeginSlot(b, &why);
    const resolve::Grant site = pacer::SiteGrant(b, &why);
    Check(end.fn == b + kEnd && SlotOriginal(reinterpret_cast<void**>(end.slot.data())) == end.fn &&
              begin.fn == b + kBegin && vprof::PacerObjRva(b) == kStatic && site.data() == b + kSite,
          "s2 product: on the loader-mapped Visualizer.dll the slots hold the verified wrappers, the pacer static "
          "and site resolve at the analysed places");
    ResetPayload();
    FreeLibrary(real);
  } else {
    Check(false, "s2: Visualizer.dll loaded (product)");
  }
}

void Run() {
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("update-robust S2 mutation suite (Visualizer: GPU pass timing, pass flush, view profile, pacer)");
    return;
  }
  Clean();
  Moved();
  Changed();
  Field();
  Duplicates();
  OwnPatches();
  StaleCache();
  Ledger();
  Product();
}

}  // namespace rs2test
