// Offline tests for update-robust wave 1, the shipped levers S4/S5 left on reloc.h (integration round): the model
// allocator slabs and big model pages (NGModel StructBufferManager), the task-queue clock (edCore
// SyncTaskQueue::proceed), the texture streaming dedupe (dx11backend DX11Texture vt[23]) and the FX constant buffer
// skip (SConstantBuffer vt[31]).
//
// On private copies of the installed DLLs (rstest::Image; the install is only read), each lever's resolution is
// compared with the manifest's hints (the installed build's places) and the old constants (oracles), then mutated:
//   M0 restamp; M1 the relied-on function moved to a new code section (callers, vtable slot, export, .pdata follow);
//   M2 one hashed byte changed; M3 a learnt field changed in every use (learnt), M3b in one use (refused);
//   M4 a second copy of a pattern-found function (ambiguous); our own earlier patches in place (still verified);
//   W the grants cover exactly the bytes each lever writes.
// Then the resolver's image identity (a freed image's address reused) and the payload path on the loader-mapped
// modules. Included from part_resolve.cpp and part_view.cpp after resolve_test.h and robust_s45_test.h.
#pragma once

#include <string>

namespace rw1btest {

namespace rg = resolve::gen;
using rstest::Image;
using rstest::Unmasked;

// The dependency's place on the installed DCS (2.9.33: the manifest's hint).
uint32_t Hint(uint16_t dep) { return rstest::Here(dep); }

// Every 8-byte pointer to `from` in the image (preferred base, as the file holds it) made a pointer to `to`.
int RetargetPointers(Image& img, uint32_t from, uint32_t to) {
  const uint64_t pref = img.Nt()->OptionalHeader.ImageBase, a = pref + from, b = pref + to;
  int n = 0;
  const uint32_t size = img.Nt()->OptionalHeader.SizeOfImage;
  for (uint32_t r = 0; r + 8 <= size; r += 8) {
    uint64_t v;
    memcpy(&v, img.p + r, 8);
    if (v != a) continue;
    memcpy(img.p + r, &b, 8);
    ++n;
  }
  return n;
}

// A function moved (rs45test::Move: its relocations fixed, callers / export / .pdata moved) and every pointer to it
// (vtable slots) retargeted. The new RVA, 0 when no room.
uint32_t MoveAll(Image& img, uint32_t f, const resolve::FnSig& sig, int* callers = nullptr, int* pointers = nullptr) {
  const uint32_t cave = rs45test::Move(img, f, sig, callers);
  const int n = cave ? RetargetPointers(img, f, cave) : 0;
  if (pointers) *pointers = n;
  return cave;
}

// Writes `value` into every use of field `dep` (its places from a clean resolution); `only` >= 0: that use only.
int SetField(Image& img, resolve::Engine& clean, uint16_t dep, int32_t value, int only = -1) {
  const resolve::Dep& d = rg::kDeps[dep];
  int n = 0;
  for (uint16_t k = 0; k < d.useCount; ++k) {
    if (only >= 0 && k != only) continue;
    const resolve::Use& u = rg::kUses[d.useFirst + k];
    const uint32_t at = clean.Dep(u.parent).rva + u.at;
    if (u.width == 1) img.p[at] = static_cast<uint8_t>(static_cast<int8_t>(value));
    else memcpy(img.p + at, &value, 4);
    ++n;
  }
  return n;
}

// ---------------------------------------------------------------------------
// NGModel: allocator slabs + big model pages
// ---------------------------------------------------------------------------

const char* Slabs(Image& img, allocslab::Resolved* r) {
  resolve::Engine e(rg::kManifest);
  return allocslab::ResolveIn(e, img.p, r);
}
const char* Pages(Image& img, uint32_t* rva, resolve::Grant* g) {
  resolve::Engine e(rg::kManifest);
  return bigpages::InsnIn(e, img.p, rva, g);
}
bool AnalysedLayout(const allocslab::Layout& l) {
  const allocslab::Layout a;
  return memcmp(&a, &l, sizeof(a)) == 0;
}

void Allocator() {
  const uint32_t kAlloc = Hint(rg::NG_sbmAllocate), kScan = Hint(rg::NG_sbmScan), kVt = Hint(rg::NG_sbmVtbl);
  const uint32_t kInsn = bigpages::kInsnRva;  // the analysed page-size instruction (oracle)
  {
    Image img;
    if (!img.Load(L"NGModel.dll")) {
      Check(false, "W1b: NGModel.dll mapped");
      return;
    }
    allocslab::Resolved r;
    const char* why = Slabs(img, &r);
    Check(!why && r.alloc == kAlloc && r.scan == kScan && r.vt == allocslab::kVtableRva && r.vt == kVt &&
              AnalysedLayout(r.layout),
          "W1b allocator slabs: installed NGModel: StructBufferManager by RTTI, allocate by its masked hash, scan as its "
          "call target, reset by its exact bytes, ed::mutex through allocate's import slots; the Page layout learnt "
          "from their instructions is the analysed one (mutex +0x20, pages +8/+0x10, stride 0x30, used +0x14, ...)");
    if (why) printf("     %s\n", why);
    Check(!why && r.resetSlot.data() == img.p + kVt + 7 * 8 && r.resetSlot.size() == 8 &&
              r.head.data() == img.p + kAlloc && r.head.size() == 14,
          "W1b allocator slabs W: the grants are vt[7] (8 bytes) and allocate's first 14 bytes, nothing else");
    uint32_t insn = 0;
    resolve::Grant g;
    why = Pages(img, &insn, &g);
    Check(!why && insn == kInsn && g.data() == img.p + kInsn && g.size() == 5,
          "W1b big model pages: the page-size `mov eax, imm32` found inside the verified scan at the analysed 0xc206, "
          "its grant exactly those 5 bytes");
    if (why) printf("     %s\n", why);
  }
  {
    Image img;
    img.Load(L"NGModel.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x00a5a5a5u;
    allocslab::Resolved r;
    uint32_t insn = 0;
    resolve::Grant g;
    Check(!Slabs(img, &r) && r.alloc == kAlloc && !Pages(img, &insn, &g) && insn == kInsn,
          "W1b allocator M0: NGModel restamped: same places, both levers ready");
  }
  {
    // Our own patches in place (a payload hot reload): allocate's detour and big pages' immediate are masked.
    Image img;
    img.Load(L"NGModel.dll");
    const uint8_t detour[14] = {0xFF, 0x25, 0, 0, 0, 0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x00};
    memcpy(img.p + kAlloc, detour, 14);
    const uint32_t big = 4u << 20;
    memcpy(img.p + kInsn + 1, &big, 4);
    allocslab::Resolved r;
    uint32_t insn = 0;
    resolve::Grant g;
    resolve::Engine e(rg::kManifest);
    const bool pages = !bigpages::InsnIn(e, img.p, &insn, &g) && e.Dep(rg::NG_sbmPageBytes).value == big;
    Check(!Slabs(img, &r) && r.alloc == kAlloc && pages,
          "W1b allocator: an earlier payload's detour on allocate and big page size on scan stay verified (masked); "
          "the page size reads as what is applied (4 MB)");
  }
  {
    Image img;
    img.Load(L"NGModel.dll");
    int callers = 0;
    const uint32_t cave = MoveAll(img, kScan, rg::kSig_NG_sbmScan, &callers);
    allocslab::Resolved r;
    uint32_t insn = 0;
    resolve::Grant g;
    const char* why = Slabs(img, &r);
    Check(cave && callers >= 1 && !why && r.scan == cave && !Pages(img, &insn, &g) && insn == cave + (kInsn - kScan),
          "W1b allocator M1: scan moved to a new code section: found as allocate's call target, the page-size "
          "instruction followed it");
    if (why) printf("     %s\n", why);
  }
  {
    Image img;
    img.Load(L"NGModel.dll");
    const uint32_t cave = MoveAll(img, kAlloc, rg::kSig_NG_sbmAllocate);
    allocslab::Resolved r;
    const char* why = Slabs(img, &r);
    Check(cave && !why && r.alloc == cave && r.head.data() == img.p + cave && r.scan == kScan,
          "W1b allocator M1: allocate moved: found by its head pattern at the new place, the 14-byte grant with it");
    if (why) printf("     %s\n", why);
  }
  {
    Image img;
    img.Load(L"NGModel.dll");
    img.p[kScan + Unmasked(rg::kSig_NG_sbmScan, 0x60)] ^= 0x01;
    allocslab::Resolved r;
    uint32_t insn = 0;
    resolve::Grant g;
    const char* a = Slabs(img, &r);
    const char* b = Pages(img, &insn, &g);
    Check(a && b, "W1b allocator M2: a hashed byte of scan changed: allocator slabs and big model pages refused");
    if (a) printf("     %s\n", a);
  }
  {
    Image img;
    img.Load(L"NGModel.dll");
    const uint32_t reset = Hint(rg::NG_sbmReset);
    img.p[reset + 0x9] ^= 0x08;  // one byte of the leaf: no longer the verified reset body
    allocslab::Resolved r;
    Check(Slabs(img, &r) != nullptr, "W1b allocator M2: StructBufferManager::reset changed: refused");
  }
  {
    // allocate's lock call goes through the unlock import slot: the global no longer is ed::mutex::lock's slot.
    Image img;
    img.Load(L"NGModel.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kNGModel, img.p, false);
    const resolve::Dep& lk = rg::kDeps[rg::NG_iatMutex_lock];
    const resolve::Use& u = rg::kUses[lk.useFirst];
    const uint32_t at = clean.Dep(u.parent).rva + u.at;
    int32_t d;
    memcpy(&d, img.p + at, 4);
    d += static_cast<int32_t>(clean.Dep(rg::NG_importMutex_unlock).rva) - static_cast<int32_t>(clean.Dep(rg::NG_importMutex_lock).rva);
    memcpy(img.p + at, &d, 4);
    allocslab::Resolved r;
    const char* why = Slabs(img, &r);
    if (why) printf("     %s\n", why);
    Check(why != nullptr,
          "W1b allocator: allocate locking through another import slot than ed::mutex::lock's: refused");
  }
  {
    // M3: the Page's `used` moved to +0x1c in all of its uses: learnt.
    Image img;
    img.Load(L"NGModel.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kNGModel, img.p, false);
    const int n = SetField(img, clean, rg::NG_pageUsed, 0x1c);
    allocslab::Resolved r;
    const char* why = Slabs(img, &r);
    Check(n == 3 && !why && r.layout.used == 0x1c && r.layout.capBytes == 0xc,
          "W1b allocator M3: the Page's used count moved to +0x1c in all three uses: learnt, the slabs use +0x1c");
    if (why) printf("     %s\n", why);
  }
  {
    Image img;
    img.Load(L"NGModel.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kNGModel, img.p, false);
    SetField(img, clean, rg::NG_pageUsed, 0x1c, 1);
    allocslab::Resolved r;
    Check(Slabs(img, &r) != nullptr, "W1b allocator M3b: the used count moved in one use only: refused");
  }
  {
    Image img;
    img.Load(L"NGModel.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kNGModel, img.p, false);
    SetField(img, clean, rg::NG_sbmPageStride, 0x38);
    allocslab::Resolved r;
    const char* why = Slabs(img, &r);
    Check(!why && r.layout.stride == 0x38, "W1b allocator M3: the page stride 0x30 -> 0x38 in every use: learnt");
  }
  {
    // M4: allocate's whole body a second time in a new code section: its head pattern is no longer unique.
    Image img;
    img.Load(L"NGModel.dll");
    const uint32_t len = rg::kSig_NG_sbmAllocate.len, cave = img.AddCave(len + 0x10);
    if (cave) memcpy(img.p + cave, img.p + kAlloc, len);
    allocslab::Resolved r;
    const char* why = Slabs(img, &r);
    Check(cave && why != nullptr, "W1b allocator M4: allocate's pattern twice: refused");
    if (why) printf("     %s\n", why);
  }
}

// ---------------------------------------------------------------------------
// edCore: the task-queue clock
// ---------------------------------------------------------------------------

const char* Clock(Image& img, uint32_t* gt, uint32_t sites[4], resolve::Grant g[4]) {
  resolve::Engine e(rg::kManifest);
  return edtime::ResolveIn(e, img.p, gt, sites, g);
}
bool SitesAt(const uint32_t sites[4], uint32_t proceed) {
  for (int i = 0; i < 4; ++i)
    if (sites[i] != proceed + rg::kProceedGetTimeCalls[i]) return false;
  return true;
}

void TaskClock() {
  const uint32_t kGt = Hint(rg::ED_getTime), kPr = Hint(rg::ED_proceed);
  {
    Image img;
    if (!img.Load(L"edCore.dll")) {
      Check(false, "W1b: edCore.dll mapped");
      return;
    }
    uint32_t gt = 0, sites[4] = {};
    resolve::Grant g[4];
    const char* why = Clock(img, &gt, sites, g);
    bool oracle = true;
    for (int i = 0; i < 4; ++i) oracle = oracle && sites[i] == edtime::kSites[i] && g[i].data() == img.p + sites[i] && g[i].size() == 5;
    Check(!why && gt == edtime::kGetTimeRva && gt == kGt && oracle,
          "W1b task-queue clock: installed edCore: ED_get_time and SyncTaskQueue::proceed by export and masked hash, "
          "its four ED_get_time calls at the analysed sites, each granted exactly its 5 call bytes");
    if (why) printf("     %s\n", why);
  }
  {
    Image img;
    img.Load(L"edCore.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5a5au;
    uint32_t gt = 0, sites[4] = {};
    resolve::Grant g[4];
    Check(!Clock(img, &gt, sites, g) && gt == kGt && SitesAt(sites, kPr), "W1b task-queue clock M0: restamped: same");
  }
  {
    Image img;
    img.Load(L"edCore.dll");
    const uint32_t cave = MoveAll(img, kPr, rg::kSig_ED_proceed);
    uint32_t gt = 0, sites[4] = {};
    resolve::Grant g[4];
    const char* why = Clock(img, &gt, sites, g);
    Check(cave && !why && SitesAt(sites, cave) && g[3].data() == img.p + cave + rg::kProceedGetTimeCalls[3],
          "W1b task-queue clock M1: proceed moved (its export follows): the four sites and grants at the new place");
    if (why) printf("     %s\n", why);
  }
  {
    Image img;
    img.Load(L"edCore.dll");
    int callers = 0;
    const uint32_t cave = MoveAll(img, kGt, rg::kSig_ED_getTime, &callers);
    uint32_t gt = 0, sites[4] = {};
    resolve::Grant g[4];
    const char* why = Clock(img, &gt, sites, g);
    Check(cave && callers >= 4 && !why && gt == cave && SitesAt(sites, kPr),
          "W1b task-queue clock M1: ED_get_time moved (export and callers follow): found, proceed's calls reach it");
    if (why) printf("     %s\n", why);
  }
  {
    // M2: the budget compare `comisd xmm0, xmm7` becomes xmm6: the clock's premise (budget in xmm7) is gone.
    Image img;
    img.Load(L"edCore.dll");
    int hits = 0;
    for (uint32_t o = 0; o + 4 <= rg::kSig_ED_proceed.len; ++o) {
      uint8_t* q = img.p + kPr + o;
      if (q[0] == 0x66 && q[1] == 0x0F && q[2] == 0x2F && q[3] == 0xC7) q[3] = 0xC6, ++hits;
    }
    uint32_t gt = 0, sites[4] = {};
    resolve::Grant g[4];
    Check(hits >= 1 && Clock(img, &gt, sites, g) != nullptr,
          "W1b task-queue clock M2: proceed compares its budget in another register: refused");
  }
  {
    // An earlier payload's redirection of the four calls (rel32 masked): still verified.
    Image img;
    img.Load(L"edCore.dll");
    const uint32_t stub = img.AddCave(0x100);
    for (uint16_t off : rg::kProceedGetTimeCalls) {
      const int32_t rel = static_cast<int32_t>(stub - (kPr + off + 5));
      memcpy(img.p + kPr + off + 1, &rel, 4);
    }
    uint32_t gt = 0, sites[4] = {};
    resolve::Grant g[4];
    Check(stub && !Clock(img, &gt, sites, g) && SitesAt(sites, kPr),
          "W1b task-queue clock: proceed with its four calls already redirected (a payload reload) stays verified");
  }
}

// ---------------------------------------------------------------------------
// dx11backend: texture streaming dedupe, FX constant buffer skip
// ---------------------------------------------------------------------------

struct Dx {
  resolve::Engine e{rg::kManifest};
  explicit Dx(Image& img) { e.ResolveModule(rg::kdx11backend, img.p, false); }
  bool Ready(uint16_t lever) { return e.Lever(lever).ready; }
};

void DxLevers() {
  const uint32_t kTex = Hint(rg::DX_textureRequestMip), kCb = Hint(rg::DX_fxSetConstantBuffer);
  {
    Image img;
    if (!img.Load(L"dx11backend.dll")) {
      Check(false, "W1b: dx11backend.dll mapped");
      return;
    }
    Dx d(img);
    Check(d.Ready(rg::kLeverStreamDedupe) && d.e.Dep(rg::DX_textureVtbl).rva == texbind::kVtableRva && kTex == 0x49e90 &&
              d.e.Dep(rg::DX_textureRequestMip).rva == kTex,
          "W1b stream dedupe: installed dx11backend: DX11Texture by RTTI (analysed 0xb7140), requestMip (vt[23]) by "
          "its masked hash");
    Check(d.Ready(rg::kLeverSkipSameConstantBuffer) && d.e.Dep(rg::DX_fxCbVtbl).rva == cbskip::kVtableRva &&
              kCb == 0x67970 && d.e.Dep(rg::DX_fxCbFlags).value == 0x5c && d.e.Dep(rg::DX_fxCbOverride).value == 0x10,
          "W1b constant buffer skip: SConstantBuffer by RTTI (analysed 0xb9400), SetConstantBuffer (vt[31]) and "
          "ReplaceCBReference by masked hash, flags +0x5c and override +0x10 learnt");
    const resolve::Grant slot = d.e.GrantFor(rg::DX_textureVtbl, 23 * 8, 8);
    Check(slot.data() == img.p + texbind::kVtableRva + 23 * 8 && slot.size() == 8 &&
              !d.e.GrantFor(rg::DX_textureVtbl, 0x10000, 8).ok(),
          "W1b stream dedupe W: the grant is vt[23]'s 8 bytes; nothing past the vtable is granted");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.Nt()->FileHeader.TimeDateStamp += 3;
    Dx d(img);
    Check(d.Ready(rg::kLeverStreamDedupe) && d.Ready(rg::kLeverSkipSameConstantBuffer),
          "W1b dx M0: dx11backend restamped: both levers ready");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    int ptrs = 0;
    const uint32_t cave = MoveAll(img, kTex, rg::kSig_DX_textureRequestMip, nullptr, &ptrs);
    Dx d(img);
    Check(cave && ptrs >= 1 && d.Ready(rg::kLeverStreamDedupe) && d.e.Dep(rg::DX_textureRequestMip).rva == cave,
          "W1b stream dedupe M1: requestMip moved (its vtable slot follows): verified at the new place");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[kTex + Unmasked(rg::kSig_DX_textureRequestMip, 0x40)] ^= 0x01;
    Dx d(img);
    Check(!d.Ready(rg::kLeverStreamDedupe) && d.Ready(rg::kLeverSkipSameConstantBuffer),
          "W1b stream dedupe M2: requestMip changed: refused (the constant buffer skip unaffected)");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    int ptrs = 0;
    const uint32_t cave = MoveAll(img, kCb, rg::kSig_DX_fxSetConstantBuffer, nullptr, &ptrs);
    Dx d(img);
    Check(cave && ptrs >= 1 && d.Ready(rg::kLeverSkipSameConstantBuffer) &&
              d.e.Dep(rg::DX_fxSetConstantBuffer).rva == cave && d.e.Dep(rg::DX_fxReplaceCbReference).rva == Hint(rg::DX_fxReplaceCbReference),
          "W1b constant buffer skip M1: SetConstantBuffer moved: verified there, ReplaceCBReference still its callee");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    const uint32_t rep = Hint(rg::DX_fxReplaceCbReference);
    img.p[rep + Unmasked(rg::kSig_DX_fxReplaceCbReference, 0x10)] ^= 0x01;
    Dx d(img);
    Check(!d.Ready(rg::kLeverSkipSameConstantBuffer),
          "W1b constant buffer skip M2: ReplaceCBReference (what the skip stands in for) changed: refused");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    Dx clean(img);
    const int n = SetField(img, clean.e, rg::DX_fxCbFlags, 0x64);
    Dx d(img);
    Check(n == 3 && d.Ready(rg::kLeverSkipSameConstantBuffer) && d.e.Dep(rg::DX_fxCbFlags).value == 0x64,
          "W1b constant buffer skip M3: the flag byte moved to +0x64 in all three uses: learnt");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    Dx clean(img);
    SetField(img, clean.e, rg::DX_fxCbOverride, 0x18, 0);
    Dx d(img);
    Check(!d.Ready(rg::kLeverSkipSameConstantBuffer), "W1b constant buffer skip M3b: the override moved in one use: refused");
  }
}

// ---------------------------------------------------------------------------
// The resolver's image identity (fix: a freed image's address can come back for another image)
// ---------------------------------------------------------------------------

void Identity() {
  {
    // A private mapping changed in place at the same address (same headers): resolved again, not taken as the same.
    Image img;
    img.Load(L"dx11backend.dll");
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kdx11backend, img.p, false);
    const bool before = e.Lever(rg::kLeverStreamDedupe).ready;
    img.p[Hint(rg::DX_textureRequestMip) + Unmasked(rg::kSig_DX_textureRequestMip, 0x40)] ^= 0x01;
    e.ResolveModule(rg::kdx11backend, img.p, false);
    const bool after = e.Lever(rg::kLeverStreamDedupe).ready;
    Check(before && !after, "resolver identity: another image at the same address (same headers, other code) is "
                            "resolved again, not served the earlier image's resolution");
  }
  {
    // A loader image: its unload is seen; the same base after it is not the same image.
    HMODULE dx = dcsinstall::LoadBinary(L"dx11backend.dll");
    if (!dx) {
      Check(false, "resolver identity: dx11backend.dll loaded");
      return;
    }
    resolve::Engine e(rg::kManifest);
    const auto* base = reinterpret_cast<const uint8_t*>(dx);
    e.ResolveModule(rg::kdx11backend, base, false);
    const uint64_t epoch = resolve::unload::Epoch();
    const bool active = resolve::unload::Active();
    const bool loader = e.Run(rg::kdx11backend).loaderMapped;
    FreeLibrary(dx);
    const uint64_t afterDx = resolve::unload::Epoch();
    // dx11backend here is mapped without its references resolved (how the tests map DCS's binaries; the line below
    // says whether that unload was notified); DCS loads its modules normally. So the unload itself is checked on a
    // system DLL this process has not loaded, loaded normally.
    const wchar_t* spare = nullptr;
    for (const wchar_t* n : {L"msimg32.dll", L"mscms.dll", L"dpapi.dll", L"icm32.dll", L"wtsapi32.dll"})
      if (!GetModuleHandleW(n)) {
        spare = n;
        break;
      }
    bool seen = false, mapped = false;
    if (spare) {
      HMODULE sys = LoadLibraryExW(spare, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
      const auto* sb = reinterpret_cast<const uint8_t*>(sys);
      const uint64_t before = resolve::unload::Epoch();
      mapped = sys && !resolve::unload::Since(sb, before);
      if (sys) FreeLibrary(sys);
      seen = sys && !GetModuleHandleW(spare) && resolve::unload::Since(sb, before);
    }
    printf("     identity: notification %d, dx11backend loader image %d (its unmapped-references unload notified %d); "
           "%ls unload seen %d\n", active, loader, afterDx != epoch, spare ? spare : L"(no spare DLL)", seen);
    Check(active && loader && mapped && seen,
          "resolver identity: dx11backend (loader-mapped) is keyed as a loader image, and the loader's unload of a "
          "module is seen at its base (its next image there is resolved again)");
  }
}

// ---------------------------------------------------------------------------
// The payload path on the loader-mapped modules (relocated pointers)
// ---------------------------------------------------------------------------

void Payload() {
  HMODULE ng = dcsinstall::LoadBinary(L"NGModel.dll");
  HMODULE ed = dcsinstall::LoadBinary(L"edCore.dll");
  if (!ng || !ed) {
    Check(false, "W1b: NGModel.dll and edCore.dll loaded (payload)");
    if (ng) FreeLibrary(ng);
    if (ed) FreeLibrary(ed);
    return;
  }
  const auto* n = reinterpret_cast<const uint8_t*>(ng);
  const auto* d = reinterpret_cast<const uint8_t*>(ed);
  allocslab::Resolved r;
  uint32_t insn = 0, gt = 0, sites[4] = {};
  resolve::Grant g, eg[4];
  const char *a = nullptr, *b = nullptr, *c = nullptr;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    a = allocslab::ResolveIn(resolve::payload::Get(), n, &r);
    b = bigpages::InsnIn(resolve::payload::Get(), n, &insn, &g);
    c = edtime::ResolveIn(resolve::payload::Get(), d, &gt, sites, eg);
  }
  Check(!a && r.alloc == Hint(rg::NG_sbmAllocate) && r.resetSlot.data() == n + r.vt + 7 * 8 && !b &&
            insn == bigpages::kInsnRva && !c && gt == edtime::kGetTimeRva && sites[0] == edtime::kSites[0],
        "W1b: on the loader-mapped NGModel and edCore the payload's engine resolves the allocator, big pages and the "
        "task-queue clock at the analysed places (relocated vtable)");
  if (a) printf("     %s\n", a);
  if (b) printf("     %s\n", b);
  if (c) printf("     %s\n", c);
  FreeLibrary(ed);
  FreeLibrary(ng);
}

void Run() {
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;  // never the user's folder from a test
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("update-robust wave 1 remainder (allocator, big pages, task-queue clock, dx levers)");
  } else {
    Allocator();
    TaskClock();
    DxLevers();
    Identity();
    Payload();
  }
  resolve::cache::g_disabled = saved;
}

}  // namespace rw1btest
