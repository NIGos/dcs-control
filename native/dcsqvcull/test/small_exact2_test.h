// Small exact levers, second round (SMALL_EXACT2.md): each lever against the path it replaces.
//   - [D3D] PassInfoCache (early_shaders.h PassRec): a seeded sequence of top-level passes (heat, copy, compose, SSAO and
//     other passes with real RTTI, so LabelOf names them as in DCS), mission events, objects rebuilt at the same address
//     with and without an event, the hot-air bit switched on and off, run once on the stock maps and once on the
//     records (verify every use): the intercept's results, the boundary's label / SSAO flag / heat decision and the
//     hot-air counters are the same at every step; the records' own verify finds 0 differences; one lookup per pass.
//   - [Color] CheckBoundCache (color_pass.h CheckBoundCached), on WARP with the colour pass rig: bound states that pass
//     and that fail at every step (target format, LUT, missing inputs, small b0, unknown and other sizes), render
//     target views made and freed every step (a new view may take a freed one's address), against CheckBound field by
//     field; the cache's references all given back (the views' reference counts as before).
// QV_SX2_ONLY=1 runs only these tests.
#pragma once

namespace sx2test {

// --- pass records ---------------------------------------------------------------------------------------------------
// Pass stand-ins with the layout PassName reads (name length at +8, name at +0x10) and real RTTI for RttiName.
struct PassBase {
  uint64_t len = 0;
  char name[32] = {};
  virtual ~PassBase() = default;
  void Name(const char* n) {
    memset(name, 0, sizeof(name));
    len = strlen(n);
    memcpy(name, n, len);
  }
};
struct SimplePassData : PassBase {};
struct SSAOPassData : PassBase {};
class HotAirModule : public PassBase {};  // a class (RTTI .?AV...), as DCS's module
struct OtherPassData : PassBase {};
static_assert(offsetof(PassBase, len) == 8 && offsetof(PassBase, name) == 0x10, "the pass layout PassName reads");

constexpr int kPool = 24;
alignas(16) unsigned char g_slot[kPool][sizeof(SimplePassData) + 16];
PassBase* g_obj[kPool] = {};
// Builds pool object i as kind k (0 other, 1 SSAO, 2 heat particles, 3 hot-air copy, 4 hot-air compose) in place.
void Build(int i, int k) {
  if (g_obj[i]) g_obj[i]->~PassBase();
  void* at = g_slot[i];
  PassBase* p = nullptr;
  switch (k) {
    case 1: p = new (at) SSAOPassData(); p->Name("SSAOPass"); break;
    case 2: p = new (at) SimplePassData(); p->Name("HotAirPass"); break;
    case 3: p = new (at) HotAirModule(); p->Name("HotAirCopySourcePass"); break;
    case 4: p = new (at) HotAirModule(); p->Name("HotAirComposePass"); break;
    default: p = new (at) OtherPassData(); p->Name(k == 5 ? "TransparentPass" : "OpaquePass"); break;
  }
  g_obj[i] = p;
}

struct Step {
  bool intercepted = false;
  ptiming::ExecFn r = nullptr;
  std::string label;
  bool ssao = false, heat = false;
  bool operator==(const Step& o) const {
    return intercepted == o.intercepted && r == o.r && label == o.label && ssao == o.ssao && heat == o.heat;
  }
};
struct RunOut {
  std::vector<Step> steps;
  uint64_t skipped = 0, run = 0, lookups = 0, memo = 0, checks = 0, diffs = 0;
};

// One run of the seeded sequence; rec = [D3D] PassInfoCache.
RunOut Sequence(bool rec, uint32_t seed) {
  using namespace eshd;
  RunOut out;
  NoteMissionEvent();
  TakeCacheReset();
  g_recOn = rec;
  g_recVerify = rec ? 1 : 0;
  g_recLookups = g_recMemo = g_recNew = g_recChecks = g_recDiffs = 0;
  const uint64_t sk0 = g_heatSkipped.load(), run0 = g_heatRun.load();
  uint32_t x = seed;
  auto rnd = [&x](uint32_t n) {
    x = x * 1664525u + 1013904223u;
    return (x >> 8) % n;
  };
  for (int i = 0; i < kPool; ++i) Build(i, static_cast<int>(rnd(6)));
  const uint64_t frame0 = ptiming::g_execFrame.load(), quad0 = g_quadFrame.exchange(1);
  for (int f = 0; f < 3000; ++f) {
    ptiming::g_execFrame = 1000000 + f;
    g_heatScene.samples = 1;  // the scene known to be without MSAA
    const uint32_t ev = rnd(100);
    if (ev < 2) {  // a mission event: every object rebuilt, the caches dropped at the next pass
      for (int i = 0; i < kPool; ++i) Build(i, static_cast<int>(rnd(6)));
      NoteMissionEvent();
    } else if (ev < 6) {  // one object rebuilt at its address without an event (the copy / compose recheck's case)
      Build(static_cast<int>(rnd(kPool)), static_cast<int>(rnd(6)));
    }
    g_mask = rnd(4) == 0 ? 0u : 2u;  // the hot-air bit switched now and then
    const bool idle = rnd(3) != 0;
    // a frame: heat passes first (some), then the rest in a random order, each object at most once
    int order[kPool];
    for (int i = 0; i < kPool; ++i) order[i] = i;
    for (int i = kPool - 1; i > 0; --i) std::swap(order[i], order[rnd(i + 1)]);
    const int n = 6 + static_cast<int>(rnd(kPool - 6));
    for (int j = 0; j < n; ++j) {
      void* pass = g_obj[order[j]];
      Step s;
      // pass_timing.h Hook at depth 0: the intercept (bit 1 only), then the early boundary's begin
      if (g_mask.load() & 2u) {
        s.intercepted = true;
        s.r = HeatIntercept(pass, 0);
      }
      TakeCacheReset();
      const BeginView bv = BeginViewOf(pass, g_mask.load());
      s.label = *bv.label, s.ssao = bv.ssao, s.heat = bv.heat;
      if (bv.heat) {  // as OnBoundaryBody: a watched heat pass
        HeatFrame(HeatFrameId());
        ++g_heatSeen;
        if (!idle) g_heatAllIdle = false;
      }
      out.steps.push_back(std::move(s));
    }
  }
  out.skipped = g_heatSkipped.load() - sk0, out.run = g_heatRun.load() - run0;
  out.lookups = g_recLookups.load(), out.memo = g_recMemo.load(), out.checks = g_recChecks.load(),
  out.diffs = g_recDiffs.load();
  ptiming::g_execFrame = frame0, g_quadFrame = quad0;
  g_recOn = false;
  g_recVerify = 0;
  NoteMissionEvent();
  TakeCacheReset();
  return out;
}

void PassRecTests() {
  using namespace eshd;
  const uint32_t mask0 = g_mask.load();
  const bool fault0 = g_fault.load();
  g_fault = false;
  bool same = true, counts = true, verify = true, oneLookup = true;
  size_t steps = 0;
  uint64_t skipped = 0, memo = 0;
  for (uint32_t seed : {1u, 7u, 2026u, 12031u}) {
    const RunOut a = Sequence(false, seed), b = Sequence(true, seed);
    size_t firstDiff = a.steps.size() == b.steps.size() ? SIZE_MAX : 0;
    for (size_t i = 0; firstDiff == SIZE_MAX && i < a.steps.size(); ++i)
      if (!(a.steps[i] == b.steps[i])) firstDiff = i;
    if (firstDiff != SIZE_MAX) {
      same = false;
      if (firstDiff < a.steps.size() && firstDiff < b.steps.size())
        printf("     seed %u step %zu: stock '%s' ssao %d heat %d r %p, records '%s' ssao %d heat %d r %p\n", seed,
               firstDiff, a.steps[firstDiff].label.c_str(), a.steps[firstDiff].ssao, a.steps[firstDiff].heat,
               reinterpret_cast<void*>(a.steps[firstDiff].r), b.steps[firstDiff].label.c_str(), b.steps[firstDiff].ssao,
               b.steps[firstDiff].heat, reinterpret_cast<void*>(b.steps[firstDiff].r));
    }
    counts = counts && a.skipped == b.skipped && a.run == b.run;
    verify = verify && b.checks > 0 && b.diffs == 0 && a.checks == 0;
    // one lookup per pass at most (the intercept's record serves the boundary), plus the copy / compose rechecks
    oneLookup = oneLookup && b.lookups <= b.steps.size() + b.steps.size() / 10 && b.memo > 0;
    steps += a.steps.size(), skipped += b.skipped, memo += b.memo;
  }
  for (auto*& p : g_obj)
    if (p) p->~PassBase(), p = nullptr;
  g_mask = mask0;
  g_fault = fault0;
  printf("     pass records: %zu passes, %llu hot-air passes skipped, %llu boundaries served by the intercept's record\n",
         steps, static_cast<unsigned long long>(skipped), static_cast<unsigned long long>(memo));
  Check(same && counts && skipped > 0,
        "small exact 2: [D3D] PassInfoCache gives the stock path's decisions at every pass (intercept result, label, SSAO "
        "flag, heat pass; mission events, objects rebuilt at the same address, the hot-air bit switched)");
  Check(verify, "small exact 2: PassInfoCacheVerify checks every use against the stock maps: 0 differences");
  Check(oneLookup, "small exact 2: one record lookup per top-level pass; the boundary takes the intercept's record");
}

// --- tone-map check cache -------------------------------------------------------------------------------------------
ULONG Refs(IUnknown* p) {
  p->AddRef();
  return p->Release();
}
void CheckBoundCacheTests() {
  using namespace cpass;
  cmtest::Rig r;
  if (!cmtest::MakeRig(r)) {
    r.Release();
    QvSkip("small exact 2: WARP colour rig not available: CheckBound cache tests\n");
    return;
  }
  ID3D11DeviceContext* c = r.ctx;
  const Rt rt0 = g_rt;
  g_rt = Rt{};
  g_cbHits = g_cbMisses = g_cbDropped = g_cbChecks = g_cbDiffs = 0;
  g_cbVerify = 0;
  // extra objects: a 3D LUT view, a small constant buffer, a texture of another size with its views
  ID3D11Texture3D* lut = nullptr;
  ID3D11ShaderResourceView* lutSrv = nullptr;
  ID3D11Buffer* smallCb = nullptr;
  ID3D11Texture2D* other = nullptr;
  ID3D11ShaderResourceView* otherSrv = nullptr;
  {
    D3D11_TEXTURE3D_DESC d{};
    d.Width = d.Height = d.Depth = 4, d.MipLevels = 1, d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    r.dev->CreateTexture3D(&d, nullptr, &lut);
    if (lut) r.dev->CreateShaderResourceView(lut, nullptr, &lutSrv);
    D3D11_BUFFER_DESC b{};
    b.ByteWidth = 64, b.Usage = D3D11_USAGE_DEFAULT, b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    r.dev->CreateBuffer(&b, nullptr, &smallCb);
    D3D11_TEXTURE2D_DESC t{};
    r.hdr->GetDesc(&t);
    t.Width = cmtest::kW / 2;
    r.dev->CreateTexture2D(&t, nullptr, &other);
    if (other) r.dev->CreateShaderResourceView(other, nullptr, &otherSrv);
  }
  if (!lutSrv || !smallCb || !otherSrv) {
    Check(false, "small exact 2: CheckBound cache rig objects");
    for (IUnknown* p : std::initializer_list<IUnknown*>{lut, lutSrv, smallCb, other, otherSrv})
      if (p) p->Release();
    r.Release();
    g_rt = rt0;
    return;
  }
  const ULONG rtv0 = Refs(r.rtv), hdr0 = Refs(r.hdrSrv), rt0Refs = Refs(r.rt), hdrTex0 = Refs(r.hdr), b00 = Refs(r.b0[0]);
  uint32_t x = 77;
  auto rnd = [&x](uint32_t n) {
    x = x * 1664525u + 1013904223u;
    return (x >> 8) % n;
  };
  int diffs = 0, verdicts[kRjCount + 1] = {};
  const int kSteps = 3000;
  for (int i = 0; i < kSteps; ++i) {
    g_rt.frame = static_cast<uint64_t>(i / 4);  // four tone maps a frame
    // sizes: unknown, the views' size, another size only
    const uint32_t sz = rnd(10);
    g_rt.knownN = 0, g_rt.knownNext = 0;
    if (sz >= 2) AddSize(sz == 2 ? cmtest::kW + 1 : cmtest::kW, cmtest::kH);
    // the target: the rig's view, a fresh view (UNORM or sRGB) made now and freed after this step, or none
    ID3D11RenderTargetView* fresh = nullptr;
    ID3D11RenderTargetView* rtv = r.rtv;
    const uint32_t tk = rnd(10);
    if (tk >= 7) {
      D3D11_RENDER_TARGET_VIEW_DESC d{};
      d.Format = tk == 9 ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
      d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
      r.dev->CreateRenderTargetView(r.rt, &d, &fresh);
      rtv = fresh;
    } else if (tk == 6) {
      rtv = nullptr;
    }
    c->OMSetRenderTargets(1, &rtv, nullptr);
    // the inputs
    ID3D11ShaderResourceView* s[6] = {r.hdrSrv, r.lumSrv, r.bloomSrv, nullptr, nullptr, nullptr};
    const uint32_t ik = rnd(12);
    if (ik == 0) s[5] = lutSrv;
    if (ik == 1) s[1] = nullptr;
    if (ik == 2) s[0] = nullptr;
    if (ik == 3) s[0] = otherSrv;
    if (ik == 4) s[0] = r.lumSrv;  // a buffer view where the HDR image belongs
    c->PSSetShaderResources(0, 6, s);
    ID3D11Buffer* b0 = ik == 5 ? smallCb : ik == 6 ? nullptr : r.b0[rnd(2)];
    c->PSSetConstantBuffers(0, 1, &b0);
    g_cbVerify = rnd(5) == 0 ? 1 : 0;
    Bound a, b;
    const int ra = CheckBound(c, 0, a);
    const int rb = CheckBoundCached(c, 0, b);
    bool same = ra == rb && a.rtv == b.rtv && (!(ra == kRjCount || ra == kRjCb) || a.b0 == b.b0);  // b0: read last
    for (int k = 0; same && k < 16; ++k) same = ra == kRjTarget || ra == kRjSize || ra == kRjUnknownSize || a.srv[k] == b.srv[k];
    if (same && ra != kRjTarget) same = a.rtRes == b.rtRes && memcmp(&a.rtd, &b.rtd, sizeof(a.rtd)) == 0;
    if (same && ra != kRjTarget && ra != kRjSize && ra != kRjUnknownSize)
      same = a.t0Res == b.t0Res && memcmp(&a.t0d, &b.t0d, sizeof(a.t0d)) == 0;
    if (!same && diffs++ < 5) printf("     step %d: CheckBound %d, cached %d\n", i, ra, rb);
    verdicts[ra]++;
    a.Release(), b.Release();
    ID3D11RenderTargetView* none = nullptr;
    c->OMSetRenderTargets(1, &none, nullptr);
    if (fresh) fresh->Release();
  }
  const uint64_t hits = g_cbHits.load(), misses = g_cbMisses.load(), checks = g_cbChecks.load(), vd = g_cbDiffs.load();
  // the entries given back: the worker's drop (off), then every reference count as before the test
  ID3D11ShaderResourceView* nulls[16] = {};
  c->PSSetShaderResources(0, 16, nulls);
  ID3D11Buffer* nb = nullptr;
  c->PSSetConstantBuffers(0, 1, &nb);
  CbTick(false, 0);
  bool empty = true;
  for (auto& e : g_cbe) empty = empty && !e.used;
  const bool refs = Refs(r.rtv) == rtv0 && Refs(r.hdrSrv) == hdr0 && Refs(r.rt) == rt0Refs && Refs(r.hdr) == hdrTex0 &&
                    Refs(r.b0[0]) == b00;
  int kinds = 0;
  for (int k = 0; k <= kRjCount; ++k) kinds += verdicts[k] > 0;
  printf("     tone-map check: %d steps, %d verdict kinds, cache hits %llu misses %llu, verify %llu (diff %llu)\n", kSteps,
         kinds, static_cast<unsigned long long>(hits), static_cast<unsigned long long>(misses),
         static_cast<unsigned long long>(checks), static_cast<unsigned long long>(vd));
  Check(diffs == 0 && kinds >= 7 && hits > 0 && misses > 0,  // many fresh views each step: misses by design
        "small exact 2: [Color] CheckBoundCache = CheckBound at every step (verdict, target and input descriptions and "
        "resources; every reject kind, views made and freed each step, sizes learnt and lost)");
  Check(checks > 0 && vd == 0, "small exact 2: CheckBoundCacheVerify runs the full check on hits: 0 differences");
  Check(empty && refs, "small exact 2: the cache's references are all given back when it is dropped");
  // idle drop: an entry, then no tone map for 2 s
  {
    ID3D11RenderTargetView* rtv = r.rtv;
    c->OMSetRenderTargets(1, &rtv, nullptr);
    Bound b;
    CheckBoundCached(c, 0, b);
    b.Release();
    CbTick(true, 0);
    bool kept = false;
    for (auto& e : g_cbe) kept = kept || e.used;
    g_cbLastUse = GetTickCount64() - 3000;
    CbTick(true, 0);
    bool dropped = true;
    for (auto& e : g_cbe) dropped = dropped && !e.used;
    ID3D11RenderTargetView* none = nullptr;
    c->OMSetRenderTargets(1, &none, nullptr);
    Check(kept && dropped && Refs(r.rtv) == rtv0,
          "small exact 2: the worker keeps the entries while tone maps come and drops them after 2 s without one");
  }
  // The cache's lock taken and never given back, as a fault below a __except leaves it (/EHsc runs no destructor there):
  // nobody waits for it, neither DCS's render thread nor the worker.
  {
    // f on a thread of its own while this one has the lock: did it come back in time (then the lock is let go)?
    // No generic lambda: its body would not find the module in the precompiled header (C2039).
    const auto comesBack = [](const std::function<void()>& f) {
      std::atomic<bool> done{false};
      std::thread t([&] { f(), done = true; });
      for (int i = 0; i < 200 && !done; ++i) Sleep(10);
      const bool ok = done;
      g_cbMu.unlock();
      t.join();
      return ok;
    };
    ID3D11RenderTargetView* rtv = r.rtv;
    c->OMSetRenderTargets(1, &rtv, nullptr);
    Bound a, b;
    const int ra = CheckBound(c, 0, a);
    int rb = -1;
    g_cbMu.lock();
    const bool draw = comesBack([&] { rb = CheckBoundCached(c, 0, b); });
    const bool same = ra == rb && a.rtv == b.rtv && a.rtRes == b.rtRes && a.t0Res == b.t0Res;
    a.Release(), b.Release();
    g_cbLastUse = GetTickCount64() - 3000;
    g_cbMu.lock();
    const bool worker = comesBack([] { CbTick(true, 0); });
    g_cbMu.lock();
    const bool stop = comesBack([] { CbTick(false, 0); });
    CbTick(true, 0);  // the lock free again: what the draw above may have kept goes
    Check(draw && same && worker && stop,
          "small exact 2: the tone-map check cache's lock is taken: the draw gets the full check's answer, the worker comes back later");
    // The real way there: the first call into the context faults inside the cached check.
    void* noVtbl[256] = {};
    void* dead[1] = {noVtbl};
    static Objects none;
    Objects* const obj0 = cpass::g_obj.load();
    ID3D11DeviceContext* const ctx0 = fixdepth::g_s.ctx;
    const auto log0 = cpass::g_log;
    cpass::g_obj = &none, fixdepth::g_s.ctx = reinterpret_cast<ID3D11DeviceContext*>(dead), g_cbOn = true, cpass::g_fault = false, cpass::g_log = &Log;
    const int act = fixdepth::ColorPreSeh(0);
    const bool faulted = cpass::g_fault.load();
    g_cbLastUse = GetTickCount64() - 3000;
    (void)g_cbMu.try_lock();  // this thread's either way: the fault left it taken
    const bool after = comesBack([] { CbTick(true, 0); });
    StartReportCapture();
    cpass::Tick(cpass::Cfg{}, false, 0);
    cpass::Tick(cpass::Cfg{}, false, 0);
    const std::string said = StopReportCapture();
    const size_t line = said.find("colour: a fault in our part of the tone map");
    cpass::g_obj = obj0, fixdepth::g_s.ctx = ctx0, cpass::g_fault = false, cpass::g_log = log0;
    Check(act == 0 && faulted && after && line != std::string::npos && said.find("a fault in our part", line + 30) == std::string::npos,
          "colour: a fault inside the tone map's check: the worker goes on, and the log says it once");
    ID3D11RenderTargetView* noRtv = nullptr;
    c->OMSetRenderTargets(1, &noRtv, nullptr);
  }
  g_cbOn = false;
  g_cbVerify = 0;
  g_cbLastUse = 0;
  for (IUnknown* p : std::initializer_list<IUnknown*>{lut, lutSrv, smallCb, other, otherSrv}) p->Release();
  r.Release();
  g_rt = rt0;
}

void Run() {
  PassRecTests();
  CheckBoundCacheTests();
}

}  // namespace sx2test
