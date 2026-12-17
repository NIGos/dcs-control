// Offline tests for robust/water-merge (2026-12-10): the F9 water sample merge and DCS's logic-wait read
// (water_merge.h), found by content through the resolver instead of Visualizer 2.9.32.30490's PE stamp and byte ranges.
//
// On private copies of the installed Visualizer.dll (rstest::Image; the install is only read), each lever's resolution is
// compared with the manifest's hints (the installed build's places) and the old constants (oracles), then mutated:
//   M0 restamp; M1 the sample add / TerrainParser add moved to a new code section (calls, .pdata follow); M2 one hashed
//   byte changed (sample add body, parser, camera setup, barrier counter); M3 a learnt camera field moved in every use or
//   in one (refused: the hook's replica was analysed against that layout); the parser's switch table changed; one of the
//   two calls leading elsewhere; our own earlier detour in place (still verified); a foreign jump (refused);
//   W the grant covers exactly the detour's 21 bytes and the ledger refuses a byte past it.
// The zone-check rule: no dependency of either lever is in edterrainGraphics41, the only kWrite one is the sample add,
// and the payload's TargetAllowed passes it. Then the payload path on the loader-mapped Visualizer.dll.
// Included from test_main.cpp after robust_w2_test.h.
#pragma once

#include <string>

namespace rwmtest {

namespace rg = resolve::gen;
using rstest::Image;
using rstest::Unmasked;
using rw1btest::Hint;
using rw1btest::MoveAll;
using rw1btest::SetField;

void Why(const char* why) {
  if (why) printf("     %s\n", why);
}

// The analysed 2.9.32 / 2.9.33 places (water_merge.h's old kMergeRva / kCode / kSyncPtrRva): oracles only.
constexpr rstest::Place Vis(uint32_t rva) { return {rg::kVisualizer, rva}; }
constexpr rstest::Place kAdd = Vis(0xcb6e0), kParser = Vis(0x12cd80), kCall0 = Vis(0x12cfda), kCall1 = Vis(0x12d0e3);
constexpr rstest::Place kSyncStatic = Vis(0x2ef508), kCamSetup = Vis(0xca640), kBarrier = Vis(0xbabc0);

const char* Merge(Image& img, wmerge::Resolved* r) {
  resolve::Engine e(rg::kManifest);
  return wmerge::ResolveIn(e, img.p, r);
}
const char* Wait(Image& img, uint32_t* rva) {
  resolve::Engine e(rg::kManifest);
  return wmerge::lwait::ResolveIn(e, img.p, rva);
}

// The zone-check rule as data: every dependency of both levers is Visualizer's, the only written one the sample add.
void ZoneRule() {
  bool vis = true, oneWrite = true;
  for (uint16_t lever : {rg::kLeverWaterMerge, rg::kLeverLogicWait}) {
    const resolve::Lever& l = rg::kLevers[lever];
    for (uint16_t k = 0; k < l.count; ++k) {
      const resolve::Dep& d = rg::kDeps[l.deps[k]];
      vis &= d.module == rg::kVisualizer;
      if (d.flags & resolve::kWrite) oneWrite &= l.deps[k] == rg::VIS_wmAdd;
    }
  }
  bool noForbidHere = true;
  for (uint8_t f = 0; f < rg::kManifest.forbidCount; ++f) noForbidHere &= rg::kForbids[f].module != rg::kVisualizer;
  Check(vis && oneWrite && (rg::kDeps[rg::VIS_wmAdd].flags & resolve::kWrite) &&
            rg::kForbids[0].module == rg::kedterrainGraphics41 && noForbidHere,
        "WM zone rule: every WaterMerge / LogicWait dependency is in Visualizer.dll (none in edterrainGraphics41, the "
        "zone check's module); the only written one is the sample add");
}

void MergeLever() {
  {
    Image img;
    if (!img.Load(L"Visualizer.dll")) {
      Check(false, "WM: Visualizer.dll mapped");
      return;
    }
    wmerge::Resolved r;
    const char* why = Merge(img, &r);
    Check(!why && r.add == kAdd && r.parser == kParser && r.calls == 2 && Hint(rg::VIS_wmAdd) == kAdd &&
              Hint(rg::VIS_wmAddCalls) == kCall0,
          "WM merge: installed Visualizer: TerrainParser add by its masked hash (analysed 0x12cd80), its switch table "
          "relative, the sample add through its call (0xcb6e0), exactly two calls, the camera layout learnt");
    Why(why);
    Check(!why && r.head.data() == img.p + kAdd && r.head.size() == wmerge::kPrologueLen,
          "WM merge W: the grant is the sample add's first 21 bytes (the detour), nothing else");
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kVisualizer, img.p);
    const resolve::Outcome& c = e.Dep(rg::VIS_wmAddCalls);
    Check(c.sites.size() == 2 && c.sites[0] == kCall0 && c.sites[1] == kCall1 &&
              e.Dep(rg::VIS_wmCamSetup).rva == kCamSetup && e.Dep(rg::VIS_wmCamKind).value == 0x6d8 &&
              e.Dep(rg::VIS_wmCamBlock1).value == 0x378 && e.Dep(rg::VIS_wmPlaneCount).value == 0x1a8,
          "WM merge: the two calls are the analysed ones (+0x12cfda, +0x12d0e3); camera setup 0xca640; kind +0x6d8, "
          "block 1 +0x378, plane count +0x1a8 learnt from the camera code");
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    wmerge::Resolved r;
    Check(!Merge(img, &r) && r.add == kAdd, "WM merge M0: Visualizer restamped: same places, ready (the stamp decides nothing)");
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    int callers = 0;
    const uint32_t cave = MoveAll(img, kAdd, rg::kSig_VIS_wmAdd, &callers);
    wmerge::Resolved r;
    const char* why = Merge(img, &r);
    Check(cave && callers == 2 && !why && r.add == cave && r.head.data() == img.p + cave,
          "WM merge M1: the sample add moved (both calls follow): verified there, the grant with it");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    const uint32_t cave = MoveAll(img, kParser, rg::kSig_VIS_wmParser);
    wmerge::Resolved r;
    const char* why = Merge(img, &r);
    Check(cave && !why && r.parser == cave && r.add == kAdd && r.calls == 2,
          "WM merge M1: TerrainParser add moved (its switch table moves with it): found by its signature, the calls in it");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.p[kAdd + Unmasked(rg::kSig_VIS_wmAdd, 0x200)] ^= 0x01;
    wmerge::Resolved r;
    const char* why = Merge(img, &r);
    Check(why != nullptr, "WM merge M2: a hashed byte of the sample add (DCS's merge rule) changed: refused");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.p[kParser + Unmasked(rg::kSig_VIS_wmParser, 0x100)] ^= 0x01;
    wmerge::Resolved r;
    Check(Merge(img, &r) != nullptr, "WM merge M2: a hashed byte of TerrainParser add changed: refused");
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.p[kCamSetup + Unmasked(rg::kSig_VIS_wmCamSetup, 0x80)] ^= 0x01;
    wmerge::Resolved r;
    Check(Merge(img, &r) != nullptr, "WM merge M2: a hashed byte of the terrain camera's setup changed: refused");
  }
  {
    // The parser's switch table (masked in its hash as image-relative values) pointing one byte further: ImageRelIs.
    Image img;
    img.Load(L"Visualizer.dll");
    const resolve::FnSig& s = rg::kSig_VIS_wmParser;
    uint32_t at = 0;
    for (uint16_t i = 0; i < s.maskCount; ++i)
      if (s.masks[i].kind == 4) at = s.masks[i].at;  // the last entry of the table
    int32_t v;
    memcpy(&v, img.p + kParser + at, 4);
    ++v;
    memcpy(img.p + kParser + at, &v, 4);
    wmerge::Resolved r;
    const char* why = Merge(img, &r);
    Check(at && why && strstr(why, "switch table"), "WM merge: TerrainParser add's switch table changed: refused");
    Why(why);
  }
  {
    // The second call leading elsewhere (its rel32 is masked in the parser's hash): one call left, refused.
    Image img;
    img.Load(L"Visualizer.dll");
    int32_t d = static_cast<int32_t>(kCamSetup - (kCall1 + 5));
    memcpy(img.p + kCall1 + 1, &d, 4);
    wmerge::Resolved r;
    const char* why = Merge(img, &r);
    Check(why != nullptr, "WM merge: only one of the two calls reaches the sample add: refused");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kVisualizer, img.p, false);
    const int n = SetField(img, clean, rg::VIS_wmCamKind, 0x6e0);
    wmerge::Resolved r;
    const char* why = Merge(img, &r);
    Check(n == 2 && why && strstr(why, "allowed"),
          "WM merge M3: the camera kind moved to +0x6e0 in every use: refused (the hook reads the analysed layout only)");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kVisualizer, img.p, false);
    SetField(img, clean, rg::VIS_wmCamBlock0, 0x1d0, 0);
    wmerge::Resolved r;
    Check(Merge(img, &r) != nullptr, "WM merge M3b: plane block 0 moved in one use only: refused (its uses disagree)");
  }
  {
    // Our own earlier detour in place (an earlier payload): FF 25 00000000 + a page address, int3 after it.
    Image img;
    img.Load(L"Visualizer.dll");
    uint8_t patch[wmerge::kPrologueLen];
    memset(patch, 0xCC, sizeof(patch));
    patch[0] = 0xFF, patch[1] = 0x25;
    memset(patch + 2, 0, 4);
    const uint64_t page = 0x7ff600000000ull;
    memcpy(patch + 6, &page, 8);
    memcpy(img.p + kAdd, patch, sizeof(patch));
    wmerge::Resolved r;
    const char* why = Merge(img, &r);
    Check(!why && r.add == kAdd, "WM merge: our earlier detour on the sample add: still verified (prologue masked)");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.p[kAdd] = 0xE9;  // another program's jump
    wmerge::Resolved r;
    const char* why = Merge(img, &r);
    Check(why && strstr(why, "not stock"), "WM merge: a foreign jump on the sample add: refused");
  }
  {
    // W: with the ledger on, the detour's 21 bytes pass, one byte past them is a violation.
    Image img;
    img.Load(L"Visualizer.dll");
    wmerge::Resolved r;
    const bool ready = !Merge(img, &r);
    const bool on = resolve::ledger::g_on.exchange(true);
    resolve::ledger::Reset();
    resolve::ledger::Register(r.head);
    const bool in = resolve::ledger::Check(img.p + kAdd, wmerge::kPrologueLen);
    const bool past = resolve::ledger::Check(img.p + kAdd + wmerge::kPrologueLen, 1);
    const uint64_t viol = resolve::ledger::g_violations.load();
    resolve::ledger::Reset();
    resolve::ledger::g_on = on;
    Check(ready && in && !past && viol == 1 && r.head.Covers(img.p + kAdd, wmerge::kPrologueLen) &&
              !r.head.Covers(img.p + kAdd + 1, wmerge::kPrologueLen),
          "WM merge W: the ledger accepts the detour's 21 bytes and counts a byte past them as a violation");
  }
}

void LogicWaitLever() {
  {
    Image img;
    if (!img.Load(L"Visualizer.dll")) return;
    uint32_t rva = 0;
    const char* why = Wait(img, &rva);
    Check(!why && rva == kSyncStatic && Hint(rg::VIS_pacerStatic) == kSyncStatic,
          "WM logic wait: installed Visualizer: the barrier, its caller and the static load found by content; the sync "
          "static 0x2ef508 (the old kSyncPtrRva)");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x13579bu;
    uint32_t rva = 0;
    Check(!Wait(img, &rva) && rva == kSyncStatic, "WM logic wait M0: restamped: same static, ready");
  }
  {
    // The barrier's call counter +0x46c moved: a hashed byte (the counters are not learnt): refused.
    Image img;
    img.Load(L"Visualizer.dll");
    uint32_t at = 0;
    for (uint32_t o = 0; o + 4 <= rg::kSig_VIS_pacerWait.len && !at; ++o)
      if (!memcmp(img.p + kBarrier + o, "\x6c\x04\x00\x00", 4)) at = kBarrier + o;
    if (at) img.p[at] = 0x70;
    uint32_t rva = 0;
    const char* why = Wait(img, &rva);
    Check(at && why != nullptr, "WM logic wait M2: the barrier's counter offset changed: refused (nothing read)");
    Why(why);
  }
}

void Payload() {
  HMODULE vis = dcsinstall::LoadBinary(L"Visualizer.dll");
  if (!vis) {
    Check(false, "WM: Visualizer.dll loaded (payload)");
    return;
  }
  const auto* base = reinterpret_cast<const uint8_t*>(vis);
  wmerge::Resolved r;
  uint32_t st = 0;
  const char *a = nullptr, *b = nullptr;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    resolve::Engine& e = resolve::payload::Get();
    a = wmerge::ResolveIn(e, base, &r);
    b = wmerge::lwait::ResolveIn(e, base, &st);
  }
  std::string zone;
  const bool allowed = !a && resolve::payload::TargetAllowed(base + r.add, &zone);
  Check(!a && !b && r.add == kAdd && st == kSyncStatic && allowed,
        "WM: on the loader-mapped Visualizer the payload's engine resolves the water merge and the logic wait; the sample "
        "add passes the forbidden-zone check (TargetAllowed)");
  Why(a);
  Why(b);
  if (!zone.empty()) printf("     %s\n", zone.c_str());
  FreeLibrary(vis);
}

void Run() {
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;  // never the user's folder from a test
  ZoneRule();
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("robust water merge (sample add, TerrainParser, camera layout, logic wait)");
  } else {
    MergeLever();
    LogicWaitLever();
    Payload();
  }
  resolve::cache::g_disabled = saved;
}

}  // namespace rwmtest
