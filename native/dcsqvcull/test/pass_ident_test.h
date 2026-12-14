// Offline test for pass_ident.h and the pass reports that name by it (audit 2026-12-14: Fable PART1-TOOLS T1, Codex
// CODEX-REPORT 1.6 A and B):
//  - IdOf / NameOf / InlineNameOf on stand-in pass objects with real RTTI and DCS's pass layout; an unreadable object;
//  - an address whose object is destroyed and rebuilt as another kind: a new identity (rebind counted), the first
//    identity keeps its name;
//  - per-object identities of a shared kind (PassData) and Describe from the snapshot after the object is gone;
//  - ptiming: statistics recorded, the pass objects' memory freed before TakeByName: the right names, no read;
//  - gpu_pass_timing on a real D3D11 device (hardware, WARP fallback) in timestamps mode with the read delay: the
//    context table untouched, no op hook (fixation depth's foreign-table check unchanged), frames read back late,
//    then the pass objects' memory reused by another kind and freed before Analyze / Report: the right names;
//  - [Suite] GpuPassTimingMode's parse and the configuration-time rule (cockpit ipd), the engagement line.
#pragma once

namespace pidenttest {

// DCS's pass layout: vtable at +0, inline name length at +8, up to 32 characters at +0x10.
struct PBase {
  uint64_t len = 0;
  char name[32] = {};
  virtual ~PBase() = default;
  void Name(const char* n) {
    memset(name, 0, sizeof(name));
    len = strlen(n);
    memcpy(name, n, len);
  }
};
class AlphaModule : public PBase {};
class BetaModule : public PBase {};
class GammaModule : public PBase {};
struct PassData : PBase {  // a shared kind: one identity per object, described from a snapshot
  void* fn = nullptr;
};
static_assert(offsetof(PBase, len) == 8 && offsetof(PBase, name) == 0x10, "the pass layout IdOf reads");

void MarkerFunction() {}

// A fresh committed page (so that freeing it makes any later read fault).
void* Page() { return VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); }

void Basic() {
  AlphaModule a1, a2;
  BetaModule b;
  a1.Name("AlphaFirst");
  a2.Name("AlphaSecond");
  b.Name("BetaOnly");
  const uint32_t i1 = pident::IdOf(&a1), i1b = pident::IdOf(&a1), i2 = pident::IdOf(&a2), ib = pident::IdOf(&b);
  Check(i1 >= pident::kFirstId && i1 == i1b && i2 >= pident::kFirstId && ib >= pident::kFirstId && i1 != i2 &&
            i1 != ib && i2 != ib,
        "pass ident: a stable identity per (kind, inline name), cached per address");
  Check(pident::NameOf(i1) == "AlphaModule" && pident::NameOf(i2) == "AlphaModule" &&
            pident::NameOf(ib) == "BetaModule" && pident::InlineNameOf(i1) == "AlphaFirst" &&
            pident::InlineNameOf(ib) == "BetaOnly",
        "pass ident: named from the RTTI read at first sight, inline name kept");
  const uint64_t un = pident::g_unreadable.load();
  const uint32_t iu = pident::IdOf(reinterpret_cast<void*>(0x100));
  Check(iu == pident::kUnreadable && pident::g_unreadable.load() == un + 1 &&
            pident::NameOf(iu) == "(pass object not readable)" && pident::NameOf(0x7fffffffu) == "(unknown pass identity)",
        "pass ident: an unreadable object and an unknown id are labelled, nothing read");
  Check(ptiming::IdentityName(ib) == "BetaModule", "pass ident: ptiming's IdentityName is NameOf");
}

void Reuse() {
  void* page = Page();
  if (!page) {
    Check(false, "pass ident: page for the reuse test");
    return;
  }
  AlphaModule* a = new (page) AlphaModule();
  a->Name("ReusedSlot");
  const uint32_t ia = pident::IdOf(page);
  const uint64_t rb = pident::g_rebinds.load();
  a->~AlphaModule();
  GammaModule* g = new (page) GammaModule();
  g->Name("ReusedSlot");  // same inline name, another kind
  const uint32_t ig = pident::IdOf(page);
  Check(ig != ia && pident::g_rebinds.load() == rb + 1 && pident::NameOf(ig) == "GammaModule" &&
            pident::NameOf(ia) == "AlphaModule",
        "pass ident: an address rebuilt as another kind gets that kind's identity (rebind counted), the first keeps "
        "its name");
  g->Name("OtherName");  // same kind, another inline name: another identity too
  const uint32_t ig2 = pident::IdOf(page);
  Check(ig2 != ig && pident::NameOf(ig2) == "GammaModule", "pass ident: an inline name change is seen at that address");
  g->~GammaModule();
  VirtualFree(page, 0, MEM_RELEASE);
  Check(pident::NameOf(ia) == "AlphaModule" && pident::NameOf(ig) == "GammaModule",
        "pass ident: names survive the object's memory being freed");
}

void Shared() {
  void* p1 = Page();
  void* p2 = Page();
  if (!p1 || !p2) {
    Check(false, "pass ident: pages for the shared-kind test");
    return;
  }
  PassData* d1 = new (p1) PassData();
  PassData* d2 = new (p2) PassData();
  d1->Name("SharedOne");
  d2->Name("SharedOne");  // same kind and inline name: still one identity per object
  d1->fn = reinterpret_cast<void*>(&MarkerFunction);
  const uint32_t i1 = pident::IdOf(p1), i2 = pident::IdOf(p2);
  d1->~PassData();
  d2->~PassData();
  VirtualFree(p1, 0, MEM_RELEASE);
  VirtualFree(p2, 0, MEM_RELEASE);
  const std::string desc = pident::Describe(i1);
  printf("     shared kind described after free: %s\n", desc.c_str());
  Check(i1 >= pident::kFirstId && i2 >= pident::kFirstId && i1 != i2 && pident::NameOf(i1) == "PassData" &&
            pident::NameOf(i2) == "PassData",
        "pass ident: a shared kind gets one identity per object, same name");
  Check(desc.find("PassData") != std::string::npos && desc.find("name \"SharedOne\"") != std::string::npos &&
            desc.find(" +0x") != std::string::npos,
        "pass ident: Describe from the snapshot (RTTI, inline name, the module pointer in the object), object freed");
  Check(pident::Describe(pident::kUnreadable) == pident::NameOf(pident::kUnreadable),
        "pass ident: Describe of a label is the label");
}

// ptiming's statistics: the pass objects' memory freed before TakeByName.
void* g_outer = nullptr;
void* g_inner = nullptr;
void __fastcall FakeExec(void* pass, uint64_t) {
  if (pass == g_outer) ptiming::Hook(g_inner, 0);
}
void CpuStats() {
  void* po = Page();
  void* pi = Page();
  if (!po || !pi) {
    Check(false, "pass ident: pages for the CPU statistics test");
    return;
  }
  (new (po) AlphaModule())->Name("CpuOuter");
  (new (pi) BetaModule())->Name("CpuInner");
  g_outer = po;
  g_inner = pi;
  const ptiming::ExecFn origSave = ptiming::g_orig;
  const uint64_t quadSave = g_quadFrame.load();
  ptiming::g_orig = &FakeExec;
  ptiming::Reset();
  ptiming::g_recording = true;
  for (int f = 0; f < 4; ++f) {
    ++g_quadFrame;
    ptiming::Hook(po, 0);
  }
  ptiming::g_recording = false;
  ptiming::g_orig = origSave;
  g_quadFrame = quadSave;
  // The outer object's memory now holds another kind, the inner one's is gone.
  static_cast<AlphaModule*>(po)->~AlphaModule();
  (new (po) GammaModule())->Name("CpuOuter");
  static_cast<BetaModule*>(pi)->~BetaModule();
  VirtualFree(pi, 0, MEM_RELEASE);
  size_t objects = 0;
  const std::map<std::string, ptiming::Stat> by = ptiming::TakeByName(nullptr, &objects);
  static_cast<GammaModule*>(po)->~GammaModule();
  VirtualFree(po, 0, MEM_RELEASE);
  const auto a = by.find("AlphaModule"), b = by.find("BetaModule");
  Check(objects == 2 && a != by.end() && b != by.end() && a->second.calls == 4 && b->second.calls == 4 &&
            !by.count("GammaModule") && !by.count(""),
        "pass ident: CPU pass statistics named from the identity at execute time after the objects were freed or "
        "reused");
}

// gpu_pass_timing.h in timestamps mode on a real device, the pass objects' memory reused and freed before the report.
void GpuTimestamps() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev,
                               nullptr, &ctx)) &&
      FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr,
                               &ctx))) {
    Check(false, "pass ident: create a D3D11 device");
    return;
  }
  void* po = Page();
  void* pi = Page();
  if (!po || !pi) {
    Check(false, "pass ident: pages for the GPU test");
    ctx->Release();
    dev->Release();
    return;
  }
  (new (po) AlphaModule())->Name("GpuOuter");
  (new (pi) BetaModule())->Name("GpuInner");

  void** vt = *reinterpret_cast<void***>(ctx);
  void* before[gpt::kOpCount];
  for (int i = 0; i < gpt::kOpCount; ++i) before[i] = vt[DcsQv_ContextSlot(gpt::kSlotNames[i])];
  const bool foreignBefore = fixdepth::ForeignTableHooks();
  std::atomic<uint64_t> frames{0};
  Check(gpt::Prepare(dev, ctx, &frames, false), "pass ident: gpu timing prepare");
  gpt::g_light = true;                   // [Suite] GpuPassTimingMode=timestamps
  gpt::g_readDelay = gpt::kReadDelay;    // as gpt::Begin sets it in that mode
  gpt::g_xrTid = 0;
  gpt::g_want = 1;
  constexpr int kFrames = 24;
  bool untouched = true, noOps = true, foreignSame = true;
  for (int f = 0; f < kFrames; ++f) {
    ++frames;
    gpt::OnBoundary(po, true, 0);
    gpt::OnBoundary(pi, true, 1);
    gpt::OnBoundary(pi, false, 1);
    gpt::OnBoundary(po, false, 0);
    for (int i = 0; i < gpt::kOpCount; ++i) untouched &= vt[DcsQv_ContextSlot(gpt::kSlotNames[i])] != gpt::kHooks[i];
    noOps &= !gpt::g_opsHooked.load();
    foreignSame &= fixdepth::ForeignTableHooks() == foreignBefore;
    gpttest::WaitGpuIdle(dev, ctx);
  }
  const uint64_t opened = gpt::g_s.framesOpened, readLive = gpt::g_s.framesRead;
  printf("     timestamps mode: %llu frames opened, %llu read while measuring (delay %d)\n",
         static_cast<unsigned long long>(opened), static_cast<unsigned long long>(readLive), gpt::kReadDelay);
  Check(gpt::g_active.load() && untouched && noOps && foreignSame && gpt::g_passCounts.empty(),
        "pass ident: timestamps mode leaves the context table alone (no op hook, fixation depth's foreign-table check "
        "unchanged, no op counts)");
  Check(opened == kFrames && readLive + gpt::kReadDelay + 1 <= opened && readLive >= opened / 2,
        "pass ident: timestamps mode reads frames back only kReadDelay frames after they ended");
  gpt::g_want = 0;
  gpt::OnBoundary(po, true, 0);  // deactivates: the frames held back are read now
  Check(!gpt::g_active.load() && gpt::g_s.framesRead + gpt::g_s.disjoint + gpt::g_s.dropped >= kFrames - 1,
        "pass ident: deactivation reads every frame held back");

  // The objects go before the report: the outer one's memory now holds another kind, the inner one's is freed.
  static_cast<AlphaModule*>(po)->~AlphaModule();
  (new (po) GammaModule())->Name("GpuOuter");
  static_cast<BetaModule*>(pi)->~BetaModule();
  VirtualFree(pi, 0, MEM_RELEASE);

  std::vector<gpt::Done> done = gpt::TakeDone();
  const size_t read = done.size();
  gpt::Result r = gpt::Analyze(done);
  Check(read >= kFrames / 2 && r.unmatched == 0 && r.kinds.count("AlphaModule") && r.kinds.count("BetaModule") &&
            r.kinds["AlphaModule"].calls == read && r.kinds["BetaModule"].calls == read &&
            !r.kinds.count("GammaModule") && !r.kinds.count("(pass object not readable)") && !r.kinds.count(""),
        "pass ident: GPU passes named from the identity at the boundary after the objects were reused or freed");

  // The whole report on the same data: it reads no pass object either.
  {
    std::lock_guard<std::mutex> lock(gpt::g_doneMutex);
    gpt::g_done = std::move(done);
  }
  gpt::g_lastLight = true;
  gpt::g_lastDelay = gpt::kReadDelay;
  gpt::Report(kFrames, {});
  Check(gpt::TakeDone().empty(), "pass ident: the timestamps-mode report ran on frames whose objects are gone");

  static_cast<GammaModule*>(po)->~GammaModule();
  VirtualFree(po, 0, MEM_RELEASE);
  bool restored = true;
  for (int i = 0; i < gpt::kOpCount; ++i) restored &= vt[DcsQv_ContextSlot(gpt::kSlotNames[i])] != gpt::kHooks[i];
  Check(restored && !gpt::g_queriesReady.load(), "pass ident: timestamps mode stopped, queries released");
  (void)before;
  gpt::g_light = false;
  gpt::g_readDelay = 0;
  gpt::g_lastLight = false;
  gpt::g_lastDelay = 0;
  gpt::g_ctx = nullptr;
  gpt::g_dev = nullptr;
  ctx->Release();
  dev->Release();
}

void ConfigKeys() {
  Check(ParseGpuPassTimingMode(L"timestamps") == kGptModeTimestamps &&
            ParseGpuPassTimingMode(L"Timestamps") == kGptModeTimestamps &&
            ParseGpuPassTimingMode(L" 1") == kGptModeTimestamps && ParseGpuPassTimingMode(L"0") == kGptModeFull &&
            ParseGpuPassTimingMode(L"full") == kGptModeFull && ParseGpuPassTimingMode(L"") == kGptModeFull &&
            ParseGpuPassTimingMode(L"12") == kGptModeFull && ParseGpuPassTimingMode(nullptr) == kGptModeFull,
        "pass ident: [Suite] GpuPassTimingMode parse (timestamps / 1, else full)");
  Check(Config{}.suiteGpuPassTimingMode == kGptModeFull, "pass ident: GpuPassTimingMode default full (unchanged)");
  Check(GpuTimingHooksContext(true, kGptModeFull) && !GpuTimingHooksContext(true, kGptModeTimestamps) &&
            !GpuTimingHooksContext(false, kGptModeFull) && !GpuTimingHooksContext(false, kGptModeTimestamps),
        "pass ident: only GPU pass timing in full mode is a configuration-time reason for cockpit ipd to refuse");
  GptEngage a, b;
  a.frames = 100;
  b.frames = 460;
  a.colourMissed = 3;
  b.colourMissed = 3;
  b.drawArms = 720;
  b.maskCommits = 360;
  b.ipdConfigured = true;
  b.ipdCockpitFrames = 360;
  const std::string l = GptEngageLine(a, b, gpt::ModeName(true));
  printf("     %s\n", l.c_str());
  Check(l.find("mode timestamps") != std::string::npos && l.find("(360 frames") != std::string::npos &&
            l.find("swaps missed 0") != std::string::npos && l.find("draw arms 720") != std::string::npos &&
            l.find("cockpit 360") != std::string::npos && l.find("cockpit ipd on") != std::string::npos,
        "pass ident: the engagement line holds the window's differences");
  b.ipdRefused = true;
  Check(GptEngageLine(a, b, "full").find("REFUSED") != std::string::npos, "pass ident: a refused cockpit ipd is said");
}

void Run() {
  Basic();
  Reuse();
  Shared();
  CpuStats();
  GpuTimestamps();
  ConfigKeys();
}

}  // namespace pidenttest
