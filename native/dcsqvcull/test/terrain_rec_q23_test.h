// Q23 (PREP-builds.md "Q23: W-3 terrain shadow recorder"): the two exact trims of the terrain shadow recorder and the
// offline gate bench.
// - Trim 1 exactness: PreflightSeg with a segment's SegCheck gives the same answer as Preflight on the same run and
//   the same immediate-context bindings: the same refusal reason, the same per-slot diagnosis counters (pass CB
//   misses, pass view misses with their "unbound now" / "entry binding" splits) and the same CB fill list, over random
//   runs (shared and deviating expectations, static target / viewport differences, user CB swaps).
// - Trim 2 exactness: InheritedOk in place equals the copy-based InheritedOk on random backings, masks, overlays and
//   sizes (below, at and above the 512-byte chunk, odd tails), unchanged and changed bytes.
// - Bench (QV_TREC_Q23_BENCH=1 only; never with DCSC_SKIP_TIMING_TESTS): a DCS-shaped run (live F-4E: ~2,350 shadow
//   items per frame in ~13.5 flushes, ~174 items per flush) timed with the reference and the trimmed code: cycles and
//   microseconds per item for the flush check, InheritedOk (with TrySkip's other per-item work around it), NoteCall,
//   BuildPlan (never timed before) and Restore. The projection onto the live round-j costs is in
//   artifacts\fable-audit-2026-12-07\live\PREP-q23.md.
#pragma once

namespace trecq23 {

using namespace trec;

struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed * 0x9e3779b97f4a7c15ull + 1) {}
  uint32_t U() {
    s ^= s << 13, s ^= s >> 7, s ^= s << 17;
    return static_cast<uint32_t>(s >> 11);
  }
  uint32_t N(uint32_t n) { return U() % n; }
  bool P(uint32_t pct) { return N(100) < pct; }
};

// ---- D3D pool (WARP): distinct SRVs, samplers, CBs, pass-CB copies, two targets
struct Pool {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11DeviceContext1* ctx1 = nullptr;
  std::vector<ID3D11Texture2D*> tex;
  std::vector<ID3D11ShaderResourceView*> srv;
  std::vector<ID3D11SamplerState*> samp;
  std::vector<ID3D11Buffer*> cb512, cb256, copy;
  ID3D11Texture2D* rt[2] = {};
  ID3D11RenderTargetView* rtv[2] = {};
  bool ok = false;
};
Pool g_p;
bool CreatePool() {
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_p.dev, nullptr,
                               &g_p.ctx)))
    return false;
  g_p.ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g_p.ctx1));
  if (!g_p.ctx1) return false;
  D3D11_TEXTURE2D_DESC td = {};
  td.Width = 4, td.Height = 4, td.MipLevels = 1, td.ArraySize = 1, td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1, td.Usage = D3D11_USAGE_DEFAULT, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  for (int i = 0; i < 48; ++i) {
    ID3D11Texture2D* t = nullptr;
    ID3D11ShaderResourceView* v = nullptr;
    if (FAILED(g_p.dev->CreateTexture2D(&td, nullptr, &t)) || FAILED(g_p.dev->CreateShaderResourceView(t, nullptr, &v)))
      return false;
    g_p.tex.push_back(t), g_p.srv.push_back(v);
  }
  for (int i = 0; i < 16; ++i) {
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    sd.MipLODBias = 0.25f * i;  // distinct descriptions: distinct objects
    ID3D11SamplerState* s = nullptr;
    if (FAILED(g_p.dev->CreateSamplerState(&sd, &s))) return false;
    g_p.samp.push_back(s);
  }
  D3D11_BUFFER_DESC bd = {};
  bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  for (int i = 0; i < 6; ++i) {
    ID3D11Buffer* b = nullptr;
    bd.ByteWidth = 512;
    if (FAILED(g_p.dev->CreateBuffer(&bd, nullptr, &b))) return false;
    g_p.cb512.push_back(b);
    bd.ByteWidth = 256;
    if (FAILED(g_p.dev->CreateBuffer(&bd, nullptr, &b))) return false;
    g_p.cb256.push_back(b);
    bd.ByteWidth = 512;
    if (FAILED(g_p.dev->CreateBuffer(&bd, nullptr, &b))) return false;
    g_p.copy.push_back(b);
  }
  td.Width = td.Height = 16, td.BindFlags = D3D11_BIND_RENDER_TARGET;
  for (int i = 0; i < 2; ++i)
    if (FAILED(g_p.dev->CreateTexture2D(&td, nullptr, &g_p.rt[i])) ||
        FAILED(g_p.dev->CreateRenderTargetView(g_p.rt[i], nullptr, &g_p.rtv[i])))
      return false;
  g_p.ok = true;
  return true;
}
void DestroyPool() {
  auto rel = [](auto& v) {
    for (auto* x : v)
      if (x) x->Release();
    v.clear();
  };
  rel(g_p.srv), rel(g_p.tex), rel(g_p.samp), rel(g_p.cb512), rel(g_p.cb256), rel(g_p.copy);
  for (int i = 0; i < 2; ++i) defrec::SafeRelease(g_p.rtv[i]), defrec::SafeRelease(g_p.rt[i]);
  if (g_p.ctx) g_p.ctx->ClearState();
  defrec::SafeRelease(g_p.ctx1);
  defrec::SafeRelease(g_p.ctx);
  defrec::SafeRelease(g_p.dev);
  g_p = Pool{};
}
template <class T>
T* Ref(T* p) {
  if (p) p->AddRef();
  return p;
}

// ---- the pass a run is drawn in: the canonical bindings every packet of the run expects, and the user CBs
struct FakeUserCb {
  uint8_t raw[0x60] = {};
  void Set(void* d3d) { memcpy(raw + 0x10, &d3d, 8); }
};
struct Scene {
  // per stage: pass-bound SRV slots and their canonical view, sampler slots, pass CB slots
  std::vector<UINT> srvSlots[2], sampSlots[2], cbSlots[2];
  ID3D11ShaderResourceView* srv[2][defrec::kSrvSlots] = {};
  ID3D11SamplerState* samp[2][defrec::kSampSlots] = {};
  ID3D11Buffer* cb[2][defrec::kCbSlots] = {};
  UINT cbFirst[2][defrec::kCbSlots] = {}, cbNum[2][defrec::kCbSlots] = {};
  ID3D11Buffer* copy[2][defrec::kCbSlots] = {};
  FakeUserCb user[8];
  void* userWant[8] = {};
  int users = 1;
  int rtv = 0;
  D3D11_VIEWPORT vp{0, 0, 16, 16, 0, 1};
};
// a DCS-shaped pass (bench) or a random one (exactness)
void MakeScene(Scene& s, Rng& r, int psSrv, int vsSrv, int psSamp, int vsSamp, int users) {
  s = Scene{};
  const int nSrv[2] = {vsSrv, psSrv}, nSamp[2] = {vsSamp, psSamp};
  int next = 0;
  for (int st = 0; st < 2; ++st) {
    std::vector<UINT> all;
    for (UINT i = 0; i < defrec::kSrvSlots; ++i) all.push_back(i);
    for (int k = 0; k < nSrv[st]; ++k) {  // DCS binds pass globals up to t123: slots spread over the range
      const UINT j = r.N(static_cast<uint32_t>(all.size()));
      const UINT slot = all[j];
      all.erase(all.begin() + j);
      s.srvSlots[st].push_back(slot);
      s.srv[st][slot] = g_p.srv[(next++) % g_p.srv.size()];
    }
    std::sort(s.srvSlots[st].begin(), s.srvSlots[st].end());
    for (int k = 0; k < nSamp[st]; ++k) {
      const UINT slot = static_cast<UINT>(k * 2 % defrec::kSampSlots + (k * 2 >= static_cast<int>(defrec::kSampSlots)));
      s.sampSlots[st].push_back(slot);
      s.samp[st][slot] = g_p.samp[(st * 8 + k) % g_p.samp.size()];
    }
    for (UINT slot : {6u, 7u}) {  // cPerFrame / cPerView
      s.cbSlots[st].push_back(slot);
      s.cb[st][slot] = g_p.cb512[(st * 2 + slot) % g_p.cb512.size()];
      s.cbFirst[st][slot] = 0, s.cbNum[st][slot] = 32;
      s.copy[st][slot] = g_p.copy[(st * 2 + slot) % g_p.copy.size()];
    }
  }
  s.users = users;
  for (int i = 0; i < users; ++i) {
    s.userWant[i] = g_p.cb256[i % g_p.cb256.size()];
    s.user[i].Set(s.userWant[i]);
  }
}
// one packet of the run: the scene's expectations, each deviating with probability dev %
std::unique_ptr<Packet> MakePacket(const Scene& s, Rng& r, uint32_t dev, int fixes, uint32_t fixBytes) {
  auto p = std::make_unique<Packet>();
  p->st.rtv[0] = Ref(g_p.rtv[r.P(dev) ? 1 - s.rtv : s.rtv]);
  p->st.rtvCount = 1;
  p->st.vp[0] = s.vp;
  if (r.P(dev)) p->st.vp[0].Width = 8;
  p->st.vpCount = 1;
  p->st.scCount = 0;
  for (int st = 0; st < 2; ++st) {
    defrec::StageState& ss = st ? p->st.psStage : p->st.vsStage;
    for (UINT slot : s.srvSlots[st]) {
      if (r.P(dev / 2 + 1) && r.P(50)) continue;  // a packet whose shader does not read this pass slot
      p->passSrv[st].set(slot);
      ss.srv[slot] = Ref(r.P(dev) ? (r.P(30) ? nullptr : g_p.srv[r.N(static_cast<uint32_t>(g_p.srv.size()))])
                                  : s.srv[st][slot]);
    }
    for (UINT slot : s.sampSlots[st]) {
      p->passSamp[st] |= 1u << slot;
      ss.samp[slot] = Ref(r.P(dev) ? g_p.samp[r.N(static_cast<uint32_t>(g_p.samp.size()))] : s.samp[st][slot]);
    }
    for (UINT slot : s.cbSlots[st]) {
      p->passCopy[st][slot] = Ref(s.copy[st][slot]);
      p->passBytes[st][slot] = r.P(dev) ? 256 : 512;
      ss.cb[slot] = Ref(r.P(dev) ? g_p.cb512[r.N(static_cast<uint32_t>(g_p.cb512.size()))] : s.cb[st][slot]);
      ss.cbFirst[slot] = r.P(dev) ? 16 : s.cbFirst[st][slot];
      ss.cbNum[slot] = r.P(dev) ? 16 : s.cbNum[st][slot];
    }
  }
  const int u = r.N(static_cast<uint32_t>(s.users));
  p->userCbs.push_back({const_cast<uint8_t*>(s.user[u].raw), r.P(dev) ? reinterpret_cast<void*>(uintptr_t{0x1234}) : s.userWant[u]});
  for (int f = 0; f < fixes; ++f) {
    Fix fx;
    fx.stage = static_cast<uint8_t>(f & 1);
    fx.slot = 0;
    fx.bytes.assign(fixBytes, 0);
    p->fixes.push_back(std::move(fx));
  }
  return p;
}
// the immediate context as the pass leaves it: the scene's bindings, each deviating with probability dev %
void BindScene(const Scene& s, Rng& r, uint32_t dev) {
  ID3D11DeviceContext* c = g_p.ctx;
  ID3D11RenderTargetView* rtv = g_p.rtv[r.P(dev) ? 1 - s.rtv : s.rtv];
  c->OMSetRenderTargets(1, &rtv, nullptr);
  D3D11_VIEWPORT vp = s.vp;
  if (r.P(dev)) vp.Height = 8;
  c->RSSetViewports(1, &vp);
  c->RSSetScissorRects(0, nullptr);
  for (int st = 0; st < 2; ++st) {
    ID3D11ShaderResourceView* srv[defrec::kSrvSlots] = {};
    ID3D11SamplerState* samp[defrec::kSampSlots] = {};
    ID3D11Buffer* cb[defrec::kCbSlots] = {};
    UINT first[defrec::kCbSlots] = {}, num[defrec::kCbSlots] = {};
    for (UINT i = 0; i < defrec::kSrvSlots; ++i)
      srv[i] = r.P(dev) ? (r.P(40) ? nullptr : g_p.srv[r.N(static_cast<uint32_t>(g_p.srv.size()))]) : s.srv[st][i];
    for (UINT i = 0; i < defrec::kSampSlots; ++i)
      samp[i] = r.P(dev) ? g_p.samp[r.N(static_cast<uint32_t>(g_p.samp.size()))] : s.samp[st][i];
    for (UINT i = 0; i < defrec::kCbSlots; ++i) {
      cb[i] = s.cb[st][i], first[i] = s.cbFirst[st][i], num[i] = s.cbNum[st][i];
      if (cb[i] && r.P(dev)) {  // DCS's other cPerView buffer (same size), another size, another range, or none
        const uint32_t k = r.N(4);
        if (k == 0) cb[i] = g_p.cb512[r.N(static_cast<uint32_t>(g_p.cb512.size()))];
        if (k == 1) cb[i] = g_p.cb256[0], first[i] = 0, num[i] = 16;
        if (k == 2) first[i] = 16, num[i] = 16;
        if (k == 3) cb[i] = nullptr;
      }
      if (!cb[i]) first[i] = num[i] = 0;
      else if (!num[i]) num[i] = 16;
    }
    if (st) {
      c->PSSetShaderResources(0, defrec::kSrvSlots, srv), c->PSSetSamplers(0, defrec::kSampSlots, samp);
      g_p.ctx1->PSSetConstantBuffers1(0, defrec::kCbSlots, cb, first, num);
    } else {
      c->VSSetShaderResources(0, defrec::kSrvSlots, srv), c->VSSetSamplers(0, defrec::kSampSlots, samp);
      g_p.ctx1->VSSetConstantBuffers1(0, defrec::kCbSlots, cb, first, num);
    }
  }
  for (int i = 0; i < s.users; ++i)
    const_cast<FakeUserCb&>(s.user[i]).Set(r.P(dev) ? reinterpret_cast<void*>(uintptr_t{0x5678}) : s.userWant[i]);
}

struct Outcome {
  int why = -1;
  std::vector<std::pair<ID3D11Buffer*, ID3D11Buffer*>> fill;
  std::vector<uint64_t> cbMiss;
  std::vector<std::tuple<int, int, UINT, uint64_t, uint64_t, uint64_t>> pv;
  bool operator==(const Outcome& o) const { return why == o.why && fill == o.fill && cbMiss == o.cbMiss && pv == o.pv; }
};
Outcome Capture(int why) {
  Outcome o;
  o.why = why;
  o.fill = t_cbFill;
  for (auto& row : g_passCbMiss)
    for (uint64_t x : row) o.cbMiss.push_back(x);
  for (auto& kv : g_pvMiss)
    o.pv.emplace_back(std::get<0>(kv.first), std::get<1>(kv.first), std::get<2>(kv.first), kv.second.n,
                      kv.second.nowNull, kv.second.nowIsEntry);
  return o;
}
void ResetDiag() {
  ClearFill();
  memset(g_passCbMiss, 0, sizeof(g_passCbMiss));
  g_pvMiss.clear();
}

void SegCheckExactTests() {
  int seen[kPreWhys] = {};
  int trials = 0, same = 0;
  for (int t = 0; t < 3000; ++t) {
    Rng r(1000 + t);
    Scene s;
    MakeScene(s, r, 1 + r.N(24), r.N(8), r.N(6), r.N(3), 1 + r.N(4));
    s.rtv = static_cast<int>(r.N(2));
    const uint32_t devPk = r.P(40) ? 0 : 1 + r.N(4), devImm = r.P(40) ? 0 : 1 + r.N(6);
    const int items = 1 + static_cast<int>(r.N(r.P(20) ? 200 : 12));
    std::vector<std::shared_ptr<const ItemRec>> recs;
    std::vector<Skipped> run;
    for (int i = 0; i < items; ++i) {
      auto rec = std::make_shared<ItemRec>();
      const int npk = 1 + (r.P(15) ? 1 : 0);
      for (int k = 0; k < npk; ++k) rec->pk.push_back(MakePacket(s, r, devPk, 0, 0));
      rec->ok = true;
      recs.push_back(rec);
      run.push_back(Skipped{nullptr, nullptr, nullptr, nullptr, nullptr, rec});
    }
    BindScene(s, r, devImm);
    t_entry.ok = r.P(70);
    for (int st = 0; st < 2; ++st) {  // the call's entry bindings: the scene's, some changed since
      for (UINT i = 0; i < kViewSnap; ++i) t_entry.srv[st][i] = r.P(10) ? nullptr : s.srv[st][i];
      for (UINT i = 0; i < defrec::kSampSlots; ++i) t_entry.samp[st][i] = s.samp[st][i];
    }
    ResetDiag();
    const Outcome a = Capture(Preflight(g_p.ctx, run));
    ResetDiag();
    SegCheck chk;
    BuildSegCheck(recs, chk);
    const Outcome b = Capture(chk.built ? PreflightSeg(g_p.ctx, run, chk) : -2);
    ResetDiag();
    ++trials;
    if (a == b) ++same;
    else if (trials - same <= 3)
      printf("     trial %d: Preflight %d, SegCheck %d (fill %zu/%zu)\n", t, a.why, b.why, a.fill.size(), b.fill.size());
    if (a.why >= 0 && a.why < kPreWhys) seen[a.why]++;
  }
  t_entry.ok = false;
  char msg[256];
  snprintf(msg, sizeof msg,
           "terrain rec Q23 trim 1: SegCheck = Preflight on %d random runs (reason, CB fill list, per-slot diagnosis)",
           trials);
  Check(same == trials, msg);
  const bool all = seen[kPreOk] && seen[kPreTargets] && seen[kPreViewport] && seen[kPreDcsCb] && seen[kPrePassView] &&
                   seen[kPrePassCb];
  Check(all, "terrain rec Q23 trim 1: the random runs reach ok and every refusal reason");
  if (!all)
    printf("     ok %d targets %d viewports %d dcs cb %d pass view %d pass cb %d\n", seen[kPreOk], seen[kPreTargets],
           seen[kPreViewport], seen[kPreDcsCb], seen[kPrePassView], seen[kPrePassCb]);
  // an empty or packet-less run is not built (the flush keeps Preflight)
  SegCheck none;
  BuildSegCheck({}, none);
  Check(!none.built, "terrain rec Q23 trim 1: no SegCheck for an empty segment");
  ClearFill();
}

// ---- trim 2
struct FakeFxCb {
  uint8_t raw[0x60] = {};
  std::vector<uint8_t> backing;
  explicit FakeFxCb(uint32_t n) : backing(n) {
    uint8_t* b = backing.data();
    memcpy(raw + 0x20, &b, 8), memcpy(raw + 0x28, &n, 4);
  }
};
// the reference value a probe stores: the copy-based hash of backing + overlay
uint64_t RefInherited(const FakeFxCb& cb, const std::vector<uint8_t>& mine) {
  std::vector<uint8_t> v = cb.backing;
  auto o = g_ov.find(const_cast<uint8_t*>(cb.raw));
  if (o != g_ov.end())
    for (size_t i = 0; i < v.size() && i < o->second.have.size(); ++i)
      if (o->second.have[i]) v[i] = o->second.bytes[i];
  return InheritedHash(v.data(), mine, v.size());
}
void InheritExactTests() {
  const uint32_t sizes[] = {16, 48, 200, 255, 511, 512, 513, 1000, 1024, 1030, 4096};
  int trials = 0, same = 0, yes = 0, no = 0;
  for (int t = 0; t < 4000; ++t) {
    Rng r(77 + t);
    ClearOverlay();
    std::vector<std::unique_ptr<FakeFxCb>> cbs;
    auto rec = std::make_shared<ItemRec>();
    rec->pk.push_back(std::make_unique<Packet>());
    const int nfix = 1 + static_cast<int>(r.N(3));
    for (int f = 0; f < nfix; ++f) {
      const uint32_t n = sizes[r.N(sizeof(sizes) / sizeof(sizes[0]))];
      cbs.push_back(std::make_unique<FakeFxCb>(n));
      FakeFxCb& cb = *cbs.back();
      for (auto& b : cb.backing) b = static_cast<uint8_t>(r.U());
      Fix fx;
      fx.stage = 0, fx.slot = static_cast<uint8_t>(f);
      fx.cb = cb.raw;
      fx.bytes.assign(r.P(5) ? n + 16 : n, 0);  // a size mismatch now and then (refused by both)
      const size_t mineN = r.P(10) ? r.N(n + 1) : n;  // a mask shorter than the buffer now and then
      fx.mine.assign(mineN, 0);
      const uint32_t dens = r.N(60);
      for (auto& m : fx.mine) m = r.P(dens) ? 1 : 0;
      if (r.P(60)) {  // an earlier skipped item of the run wrote some ranges of this CB
        Overlay& o = g_ov[cb.raw];
        const size_t ovN = r.P(10) ? r.N(n + 1) : n;
        o.bytes.resize((std::max)(o.bytes.size(), ovN)), o.have.resize((std::max)(o.have.size(), ovN), 0);
        for (size_t i = 0; i < ovN; ++i)
          if (r.P(20)) o.bytes[i] = static_cast<uint8_t>(r.U()), o.have[i] = 1;
      }
      fx.inherited = RefInherited(cb, fx.mine);
      if (r.P(50)) {  // DCS changed a byte since the probe: one the item writes, one overlaid, or one inherited
        const size_t j = r.N(n);
        cb.backing[j] ^= static_cast<uint8_t>(1 + r.N(255));
      }
      if (r.P(3)) fx.cb = nullptr;
      rec->pk[0]->fixes.push_back(std::move(fx));
    }
    const bool a = InheritedOkRaw(*rec);
    const bool b = InheritedOkInPlaceRaw(*rec);
    ++trials;
    same += a == b;
    (a ? yes : no)++;
  }
  ClearOverlay();
  char msg[200];
  snprintf(msg, sizeof msg, "terrain rec Q23 trim 2: InheritedOk in place = the copy-based InheritedOk on %d random fixes",
           trials);
  Check(same == trials, msg);
  Check(yes > 500 && no > 500, "terrain rec Q23 trim 2: the random fixes give both answers");
  if (same != trials || yes <= 500 || no <= 500) printf("     same %d of %d, ok %d, refused %d\n", same, trials, yes, no);
}

// ---- bench
double TscPerUs() {
  LARGE_INTEGER f, a, b;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&a);
  const uint64_t t0 = __rdtsc();
  do QueryPerformanceCounter(&b);
  while (b.QuadPart - a.QuadPart < f.QuadPart / 10);
  const uint64_t t1 = __rdtsc();
  return static_cast<double>(t1 - t0) / (static_cast<double>(b.QuadPart - a.QuadPart) * 1e6 / f.QuadPart);
}
template <typename Fn>
double MedianCycles(int reps, Fn fn) {
  std::vector<uint64_t> v;
  for (int i = 0; i < reps; ++i) {
    const uint64_t t0 = __rdtsc();
    fn();
    v.push_back(__rdtsc() - t0);
  }
  std::sort(v.begin(), v.end());
  return static_cast<double>(v[v.size() / 2]);
}

struct Shape {
  const char* name;
  int items, psSrv, vsSrv, psSamp, vsSamp, users, fixes;
  uint32_t fixBytes, mineDens;
};
void BenchShape(const Shape& sh, double tpu, FILE* out) {
  Rng r(4242);
  Scene s;
  MakeScene(s, r, sh.psSrv, sh.vsSrv, sh.psSamp, sh.vsSamp, sh.users);
  std::vector<std::shared_ptr<const ItemRec>> recs;
  std::vector<Skipped> run;
  std::vector<std::unique_ptr<FakeFxCb>> cbs;
  for (int k = 0; k < 4; ++k) {  // the effect's FX CBs (shared by the material's items)
    cbs.push_back(std::make_unique<FakeFxCb>(sh.fixBytes));
    for (auto& b : cbs.back()->backing) b = static_cast<uint8_t>(r.U());
  }
  for (int i = 0; i < sh.items; ++i) {
    auto rec = std::make_shared<ItemRec>();
    rec->pk.push_back(MakePacket(s, r, 0, sh.fixes, sh.fixBytes));
    for (int f = 0; f < sh.fixes; ++f) {
      Fix& fx = rec->pk[0]->fixes[f];
      FakeFxCb& cb = *cbs[f % cbs.size()];
      fx.cb = cb.raw;
      fx.mine.assign(sh.fixBytes, 0);
      for (uint32_t j = 0; j < sh.fixBytes; j += 16)  // the item writes whole float4s
        if (r.P(sh.mineDens)) memset(fx.mine.data() + j, 1, 16);
    }
    // restore inputs: the item's written ranges of two CBs, a resource variable, a numeric stamp, a texture request
    for (int f = 0; f < 2; ++f) {
      FxCb fc;
      fc.cb = cbs[f]->raw;
      fc.bytes.assign(sh.fixBytes, 1);
      fc.ranges.push_back({0, 32}), fc.ranges.push_back({64, 16});
      rec->fxCb.push_back(std::move(fc));
    }
    recs.push_back(rec);
    run.push_back(Skipped{nullptr, nullptr, nullptr, nullptr, nullptr, rec});
  }
  // the hashes as the probe of each item, in run order, would store them (overlay of the earlier items)
  ClearOverlay();
  for (auto& rp : recs) {
    auto* rec = const_cast<ItemRec*>(rp.get());
    for (Fix& fx : rec->pk[0]->fixes) {
      FakeFxCb* cb = nullptr;
      for (auto& c : cbs)
        if (c->raw == fx.cb) cb = c.get();
      fx.inherited = RefInherited(*cb, fx.mine);
    }
    AddOverlay(*rec);
  }
  ClearOverlay();
  BindScene(s, r, 0);
  t_entry.ok = false;
  // --- flush check: Preflight (reference) vs PreflightSeg; both must say ok on this pass
  SegCheck chk;
  BuildSegCheck(recs, chk);
  int a = Preflight(g_p.ctx, run), b = PreflightSeg(g_p.ctx, run, chk);
  ClearFill();
  const int reps = 400;
  const double cPre = MedianCycles(reps, [&] { Preflight(g_p.ctx, run); ClearFill(); });
  const double cSeg = MedianCycles(reps, [&] { PreflightSeg(g_p.ctx, run, chk); ClearFill(); });
  const double cBuild = MedianCycles(50, [&] { SegCheck c; BuildSegCheck(recs, c); });
  // --- TrySkip's per-item work: record lookup, InheritedOk, overlay, the run entry
  std::unordered_map<Key, std::shared_ptr<const ItemRec>, KeyHash> items;
  for (int i = 0; i < sh.items; ++i) items[Key{nullptr, reinterpret_cast<void*>(uintptr_t{0x1000} + 16u * i), 20, 7, -1}] = recs[i];
  bool allOk = true;
  auto skipRun = [&](bool trim) {
    g_trimInherit = trim;
    ClearOverlay();
    std::vector<Skipped> sk;
    for (int i = 0; i < sh.items; ++i) {
      auto it = items.find(Key{nullptr, reinterpret_cast<void*>(uintptr_t{0x1000} + 16u * i), 20, 7, -1});
      const std::shared_ptr<const ItemRec> rec = it->second;
      rec->lastSeen = 1;
      if (!InheritedOk(*rec)) allOk = false;
      AddOverlay(*rec);
      sk.push_back(Skipped{nullptr, nullptr, nullptr, nullptr, nullptr, rec});
    }
    ClearOverlay();
  };
  const double cSkipRef = MedianCycles(reps, [&] { skipRun(false); });
  const double cSkipTrim = MedianCycles(reps, [&] { skipRun(true); });
  const double cInhRef = MedianCycles(reps, [&] { for (auto& rp : recs) InheritedOkRaw(*rp); });
  const double cInhTrim = MedianCycles(reps, [&] { for (auto& rp : recs) InheritedOkInPlaceRaw(*rp); });
  g_trimInherit = true;
  // --- Restore (unchanged by the trims; scale reference)
  const double cRestore = MedianCycles(reps, [&] { Restore(run); });
  const double n = sh.items;
  fprintf(out,
          "%s: %d items/run, PS/VS pass SRVs %d/%d, samplers %d/%d, user CBs %d, fixes %d x %u B\n"
          "  flush check ok ref %d trim %d (distinct: views %zu, pass CBs %zu, user CBs %zu)\n"
          "  flush check   ref %8.0f cyc/run = %.4f us/item | trim %8.0f cyc/run = %.4f us/item | ratio %.3f | build (worker) %.0f cyc/run\n"
          "  TrySkip work  ref %8.0f cyc/run = %.4f us/item | trim %8.0f cyc/run = %.4f us/item | ratio %.3f (all accepted %d)\n"
          "  InheritedOk   ref %.4f us/item | in place %.4f us/item\n"
          "  Restore (unchanged) %.4f us/item\n",
          sh.name, sh.items, sh.psSrv, sh.vsSrv, sh.psSamp, sh.vsSamp, sh.users, sh.fixes, sh.fixBytes, a, b,
          chk.views.size(), chk.cbs.size(), chk.userCbs.size(), cPre, cPre / n / tpu, cSeg, cSeg / n / tpu, cSeg / cPre,
          cBuild, cSkipRef, cSkipRef / n / tpu, cSkipTrim, cSkipTrim / n / tpu, cSkipTrim / cSkipRef, allOk ? 1 : 0,
          cInhRef / n / tpu, cInhTrim / n / tpu, cRestore / n / tpu);
  printf("     %s: flush check %.4f -> %.4f us/item (x%.3f), TrySkip work %.4f -> %.4f us/item (x%.3f)\n", sh.name,
         cPre / n / tpu, cSeg / n / tpu, cSeg / cPre, cSkipRef / n / tpu, cSkipTrim / n / tpu, cSkipTrim / cSkipRef);
}
void BenchPlan(double tpu, FILE* out) {
  // a frame of the live F-4E: 2,350 shadow items in 17 terrain calls, all with usable records (the best case for
  // segments: the most plan work)
  const int kCalls = 17, kItems = 2350;
  std::vector<std::shared_ptr<const ItemRec>> recs;
  for (int i = 0; i < kItems; ++i) {
    auto rec = std::make_shared<ItemRec>();
    rec->ok = true;
    recs.push_back(rec);
  }
  auto savedItems = std::move(g_items);
  g_items.clear();
  const int sSh = t_shading, sView = t_view;
  auto keyOf = [](int call, int i) { return Key{reinterpret_cast<void*>(uintptr_t{0x77}), reinterpret_cast<void*>(uintptr_t{0x100000} + 64u * i), 20, call, -1}; };
  for (int c = 0; c < kCalls; ++c)
    for (int i = c * kItems / kCalls; i < (c + 1) * kItems / kCalls; ++i) g_items[keyOf(c, i)] = recs[i];
  g_planCur.clear(), g_planNext.clear();
  auto frame = [&](uint64_t* note, uint64_t* plan) {
    for (int c = 0; c < kCalls; ++c) {
      t_shading = 20, t_view = c;
      const int lo = c * kItems / kCalls, hi = (c + 1) * kItems / kCalls;
      uint64_t t0 = __rdtsc();
      for (int i = lo; i < hi; ++i) NoteCall(reinterpret_cast<void*>(uintptr_t{0x77}), reinterpret_cast<void*>(uintptr_t{0x100000} + 64u * i));
      uint64_t t1 = __rdtsc();
      BuildPlan();
      uint64_t t2 = __rdtsc();
      *note += t1 - t0, *plan += t2 - t1;
    }
    SwapPlans();
    for (auto& kv : g_planCur)  // the worker recorded every queued segment
      for (auto& st : kv.second.starts) st.second->state.store(1);
  };
  uint64_t n0 = 0, p0 = 0;
  frame(&n0, &p0);  // first frame: every segment fresh
  std::vector<double> notes, plans;
  for (int f = 0; f < 200; ++f) {
    uint64_t nn = 0, pp = 0;
    frame(&nn, &pp);
    notes.push_back(static_cast<double>(nn)), plans.push_back(static_cast<double>(pp));
  }
  std::sort(notes.begin(), notes.end()), std::sort(plans.begin(), plans.end());
  const double nMed = notes[notes.size() / 2], pMed = plans[plans.size() / 2];
  fprintf(out,
          "plan: %d items in %d calls; NoteCall %.4f us/item; BuildPlan steady (segments reused) %.4f us/item = %.3f ms/f, "
          "first frame (all fresh) %.4f us/item\n",
          kItems, kCalls, nMed / kItems / tpu, pMed / kItems / tpu, pMed / tpu / 1000.0, p0 / static_cast<double>(kItems) / tpu);
  printf("     plan: NoteCall %.4f us/item, BuildPlan %.4f us/item (steady)\n", nMed / kItems / tpu, pMed / kItems / tpu);
  g_planCur.clear(), g_planNext.clear();
  t_callSeqClear();
  g_items = std::move(savedItems);
  t_shading = sSh, t_view = sView;
}
void Bench() {
  const double tpu = TscPerUs();
  const char* path = getenv("QV_TREC_Q23_OUT");
  FILE* out = path ? fopen(path, "w") : nullptr;
  if (!out) out = stdout;
  fprintf(out, "Q23 bench: TSC %.1f cycles/us; WARP immediate context (the D3D11 runtime's Get* calls are the same code "
               "on a hardware device); medians\n", tpu);
  // live F-4E ~174 items per flush; the pass globals DCS binds (up to t123) at the PS, fewer at the VS
  const Shape shapes[] = {
      {"dcs-like", 174, 24, 8, 6, 2, 4, 2, 512, 30},
      {"light", 174, 8, 2, 4, 1, 2, 1, 256, 30},
      {"heavy", 174, 40, 16, 12, 4, 8, 3, 1024, 30},
      {"short-run", 40, 24, 8, 6, 2, 4, 2, 512, 30},
  };
  for (const Shape& sh : shapes) BenchShape(sh, tpu, out);
  BenchPlan(tpu, out);
  if (out != stdout) fclose(out);
}

void Run() {
  if (!CreatePool()) {
    DestroyPool();
    QvSkip("terrain rec Q23: WARP 11.1 device not available\n");
    return;
  }
  SegCheckExactTests();
  InheritExactTests();
  if (getenv("QV_TREC_Q23_BENCH") && !getenv("DCSC_SKIP_TIMING_TESTS")) Bench();
  ClearFill();
  DestroyPool();
}

}  // namespace trecq23
