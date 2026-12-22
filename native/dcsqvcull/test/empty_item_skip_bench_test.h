// [D3D] EmptyItemSkip: what a list's check costs a frame, on the real GPU with targets of the sizes a flight had (round 20261222-1254: 38 terrain calls a frame, the G-buffer
// of 925 items, cascades of 4096x4096). DCS's item calls are stand-ins that take the time DCS's take; the check, its copies and its read-backs are the engine's own.
// QV_EIF_BENCH=1 runs it alone. It prints and checks nothing but that no difference was found: a time is no test.
#pragma once

namespace eiskiptest::perf {

struct Set {  // the targets of a call: depth first
  UINT w, h;
  std::vector<DXGI_FORMAT> f;
};
struct Kind {
  int pass, shading, items, set;
};
constexpr DXGI_FORMAT kD16 = DXGI_FORMAT_R16_TYPELESS, kD32S8 = DXGI_FORMAT_R32G8X24_TYPELESS, kD32 = DXGI_FORMAT_R32_TYPELESS, kRgba8 = DXGI_FORMAT_R8G8B8A8_UNORM, kR11 = DXGI_FORMAT_R11G11B10_FLOAT, kRg8 = DXGI_FORMAT_R8G8_UNORM,
                      kR16f = DXGI_FORMAT_R16_FLOAT, kR8 = DXGI_FORMAT_R8_UNORM, kHdr = DXGI_FORMAT_R16G16B16A16_FLOAT;
const Set kSets[] = {{4096, 4096, {kD16}},
                     {1024, 1024, {kD32S8, kRgba8, kR8, kR8}},
                     {1076, 1060, {kD32, kRgba8}},
                     {624, 616, {kD32S8, kRgba8, kR11, kRg8, kR16f, kR8, kR8}},
                     {538, 530, {kD32, kRgba8}},
                     {624, 616, {kD32S8, kRgba8, kR11, kR8, kR8}},
                     {624, 616, {kD32S8, kR8}},
                     {624, 616, {kD32S8, kHdr}},
                     {1132, 1120, {kD32S8, kRgba8, kR11, kRg8, kR16f, kR8, kR8}},
                     {1132, 1120, {kD32S8, kRgba8, kR11, kR8, kR8}},
                     {1132, 1120, {kD32S8, kR8}},
                     {1132, 1120, {kD32S8, kHdr}}};
std::vector<Kind> Frame() {
  std::vector<Kind> k = {{1, 20, 174, 0}, {2, 15, 0, 0}, {2, 20, 231, 0}, {-1, 8, 17, 1}, {-1, 15, 0, 2}};
  for (int v = 0; v < 4; ++v) {
    const int big = v < 2 ? 0 : 5;
    k.push_back({0, 0, v < 2 ? 930 : 660, 3 + big}), k.push_back({-1, 25, 76, 4}), k.push_back({-1, 7, 0, 4}), k.push_back({-1, 24, 110, v < 2 ? 5 : 9}), k.push_back({5, 4, 100, v < 2 ? 6 : 10}), k.push_back({-1, 2, 13, v < 2 ? 7 : 11});
    k.push_back({-1, 15, 0, 2});
  }
  return k;
}
constexpr int kMany = 960, kViews = 1500;
std::vector<Fake> g_many;
std::vector<uint32_t> g_rows;
std::vector<ID3D11ShaderResourceView*> g_views;
std::vector<std::array<uint8_t, tahead::kRecSize>> g_list;
alignas(16) uint8_t g_grp[tahead::kGroupSize];
ID3D11Buffer* g_args = nullptr;
int g_items = 0;
uint64_t g_burn = 0;
double g_perUs = 1;
bool Proven(int i) { return i % 4 == 1; }
bool Textured(int shading) { return shading == 0; }
int g_shading = 0;
void __fastcall ItemCall(void*, void* item, void*, void*) {
  const int i = static_cast<int>(reinterpret_cast<const Fake*>(static_cast<const uint8_t*>(item) - offsetof(Fake, item)) - g_many.data());
  const uint64_t t = __rdtsc();
  auto* const* v = &g_views[static_cast<size_t>(i * 8) % (kViews - 8)];
  rig::g.ctx->PSSetShaderResources(3, 8, v);
  tholdtest::g_cbv[0] = static_cast<float>(i), tholdtest::g_vbNow = rig::g.vb;
  static void* bound[8];
  for (int k = 0; k < 8; ++k) bound[k] = v[k];
  static const auto once = [] { return P(tholdtest::g_deps[2] + 0x10, bound), U(tholdtest::g_deps[2] + 4, 8), true; };
  once();
  eiskip::ApplyHook(tholdtest::g_pass, 0, nullptr, 0);
  for (int l = 0; l < 2; ++l) eiskip::IndHook(rig::g_renderer.data(), 0, reinterpret_cast<uint64_t>(&tholdtest::g_shader), 4, reinterpret_cast<uint64_t>(g_argsObj), g_rows[static_cast<size_t>(i) * 12 + static_cast<size_t>(l) * 4 + 3], 0, 0);
  while (__rdtsc() - t < g_burn) _mm_pause();  // DCS's own work: 4.3 ms for the 2,700 items of a frame
}
void __fastcall TerrCall(void*, int, void*, uint32_t) {
  P(g_grp + tahead::kGroupItems + 8, reinterpret_cast<const uint8_t*>(g_list.data() + g_items) + (g_items ? tahead::kRecSize : 0));
  for (int i = 0; i < g_items; ++i) {
    U(g_ctxObj + 0x358, static_cast<uint32_t>(i) + 0x3f800000u);
    tslots::ItemHook<1>(g_many[static_cast<size_t>(i)].mat, g_many[static_cast<size_t>(i)].item, g_ctxObj, g_view);
  }
}
const eilist::List* ListOf(uint64_t id) {
  std::vector<eilist::Place> p;
  for (int i = 0; i < kMany; ++i)
    for (int l = 0; l < 2; ++l) p.push_back({static_cast<uint32_t>(i * 2 + l) * 8, static_cast<uint32_t>(1000 + i * 2 + l), static_cast<uint32_t>(Proven(i))});
  const std::vector<uint32_t> file = File();
  eilist::List s;
  eilist::Read(file, s);
  std::vector<uint8_t> harmless(100, 1);
  harmless[50] = 0;
  auto l = std::make_unique<eilist::List>();
  eilist::Read(eilist::Write(kGen, p, {{Key(), 1, {0x0000ffffu, 1u}}}, harmless, eilist::kSubSeen | eilist::kGroundSeen, s.tab), *l);
  l->id = id;
  return l.release();
}
struct Shown {
  double cpu, gpu;
  uint64_t left;
  double own = 0;  // of it the check's, by its own clock
  int call = -1;
  uint64_t made = 0;
};
struct Stamp {
  ID3D11Query *dis = nullptr, *a = nullptr, *b = nullptr;
};
// The watch's parts, one by one (its price a frame: run line watch_ms).
void WatchParts() {
  const auto per = [](const char* what, int n, auto f) {
    LARGE_INTEGER a, b, q;
    QueryPerformanceFrequency(&q), QueryPerformanceCounter(&a);
    for (int i = 0; i < n; ++i) f(i);
    QueryPerformanceCounter(&b);
    printf("  watch: %-58s %9.1f ns\n", what, static_cast<double>(b.QuadPart - a.QuadPart) * 1e9 / static_cast<double>(q.QuadPart) / n);
  };
  Build();
  g_watch = true;
  const uint32_t z[8] = {};
  per("an update through DCS's class, not watched", 200000, [&](int) { Up(bOther, 0, z, 4); });
  const bool on = eolive::g_on.exchange(true);
  per("the same update seen at D3D", 200000, [&](int) { eolive::ObsUpload(rig::g.ctx, g_b[bOther], nullptr, z); });
  per("both, as they come", 200000, [&](int) { Up(bOther, 0, z, 4), eolive::ObsUpload(rig::g.ctx, g_b[bOther], nullptr, z); });
  eolive::g_on = on;
  std::vector<uint32_t> ids, set(1024, ~0u), bad(1024, 0), fits(1024, 0);
  for (uint32_t i = 0; i < 4000; ++i) ids.push_back(i * 7 % 24000);
  eilist::List l;
  l.cams.push_back({}), l.cams[0].k = Key(), l.cams[0].layout = 1, l.cams[0].blocks = set, l.move = 250;
  double d = 0;
  per("the list's test of a chain of 4,000 blocks", 2000, [&](int) { eilist::Usable(l, Key(), 1, ids.data(), ids.size(), bad, fits, &d); });
  per("the camera's upload", 20000, [&](int) { UpCam(); });
  per("a chain's start, 3 blocks", 5000, [&](int) { Chain(); });
  per("the other producers of a chain", 5000, [&](int) { Others(); });
  const HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  std::atomic<bool> run{true};
  std::thread t([&] { while (run.load()) WaitForSingleObject(ev, 100); });
  per("waking the judge", 20000, [&](int) { SetEvent(ev); });
  run = false, SetEvent(ev), t.join(), CloseHandle(ev);
  g_watch = false;
}
// The recording's step: 23,000 blocks asked for, every third one of the buffer, fetched 1,024 runs at a time.
void FetchParts() {
  using namespace eolive;
  D3D11_BUFFER_DESC x{72000u * 4096, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 32};
  auto bc = std::make_shared<BlockCache>();
  if (FAILED(rig::g.dev->CreateBuffer(&x, nullptr, &bc->buf))) return;
  bc->bytes = x.ByteWidth;
  std::vector<eolive::Req> want;
  for (uint32_t i = 0; i < 23000; ++i) want.push_back(eolive::Req{bc, i * 3, 100});
  AskBlocks(want);
  double most = 0, all = 0;
  int n = 0;
  for (; n < 100 && !g_req.empty(); ++n) {
    LARGE_INTEGER a, b, q;
    QueryPerformanceFrequency(&q), QueryPerformanceCounter(&a);
    IssueFetch(rig::g.ctx, rig::g.dev);
    QueryPerformanceCounter(&b);
    const double ms = static_cast<double>(b.QuadPart - a.QuadPart) * 1e3 / static_cast<double>(q.QuadPart);
    if (n) most = (std::max)(most, ms), all += ms;  // the first one makes the staging buffer
    g_fetch.state = 0, g_fetch.reqs.clear(), g_fetch.bc = nullptr;
    rig::g.ctx->Flush(), Sleep(5);
  }
  printf("  recording: %d steps for 23,000 blocks, %.3f ms at most, %.2f ms in all\n", n, most, all);
  bc->buf->Release(), bc->buf = nullptr;
}
void Run() {
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  rig::Destroy();
  rig::g_driver = getenv("QV_EIF_WARP") ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
  const bool made = rig::Create();
  rig::g_driver = D3D_DRIVER_TYPE_WARP;
  (void)fl;
  if (!made) return void(printf("empty items lever bench: no GPU\n"));
  auto* dev = rig::g.dev;
  auto* c = rig::g.ctx;
  P(rig::g_renderer.data() + 0x30, c);
  LARGE_INTEGER f, q0, q1;
  QueryPerformanceFrequency(&f), QueryPerformanceCounter(&q0);
  const uint64_t r0 = __rdtsc();
  Sleep(50);
  QueryPerformanceCounter(&q1);
  g_perUs = static_cast<double>(__rdtsc() - r0) / (static_cast<double>(q1.QuadPart - q0.QuadPart) * 1e6 / static_cast<double>(f.QuadPart));
  g_burn = static_cast<uint64_t>(0.7 * g_perUs);
  D3D11_BUFFER_DESC bd{kN * 64, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_UNORDERED_ACCESS, 0, 0, 0};
  D3D11_TEXTURE2D_DESC td{};
  td.Width = rig::kW, td.Height = rig::kH, td.MipLevels = td.ArraySize = 1, td.Format = kD32S8, td.SampleDesc.Count = 1, td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
  D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
  vd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, vd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
  dev->CreateBuffer(&bd, nullptr, &g_argsBuf), dev->CreateTexture2D(&td, nullptr, &g_dsTex), dev->CreateDepthStencilView(g_dsTex, &vd, &g_dsv);
  bd.ByteWidth = kMany * 64, bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
  dev->CreateBuffer(&bd, nullptr, &g_args);
  const D3D11_TEXTURE2D_DESC one{4, 4, 1, 1, kRgba8, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  std::vector<ID3D11Texture2D*> tex;
  g_views.assign(kViews, nullptr);
  for (auto*& v : g_views) tex.push_back(nullptr), dev->CreateTexture2D(&one, nullptr, &tex.back()), dev->CreateShaderResourceView(tex.back(), nullptr, &v);
  struct Bound {
    std::vector<ID3D11RenderTargetView*> rt;
    ID3D11DepthStencilView* ds = nullptr;
  };
  std::vector<Bound> sets;
  for (const Set& s : kSets) {
    Bound b;
    for (size_t i = 0; i < s.f.size(); ++i) {
      ID3D11Texture2D* t = nullptr;
      const D3D11_TEXTURE2D_DESC d{s.w, s.h, 1, 1, s.f[i], {1, 0}, D3D11_USAGE_DEFAULT, static_cast<UINT>(i ? D3D11_BIND_RENDER_TARGET : D3D11_BIND_DEPTH_STENCIL), 0, 0};
      dev->CreateTexture2D(&d, nullptr, &t);
      if (!i) {
        D3D11_DEPTH_STENCIL_VIEW_DESC v{};
        v.Format = s.f[0] == kD16 ? DXGI_FORMAT_D16_UNORM : s.f[0] == kD32 ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_D32_FLOAT_S8X24_UINT, v.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        dev->CreateDepthStencilView(t, &v, &b.ds);
      } else {
        b.rt.push_back(nullptr), dev->CreateRenderTargetView(t, nullptr, &b.rt.back());
      }
      t->Release();
    }
    sets.push_back(b);
  }
  ID3DBlob* blob = nullptr;
  ID3D11ComputeShader* cs = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  rig::Compile("RWBuffer<float> o : register(u0); [numthreads(64,1,1)] void main(uint3 i : SV_DispatchThreadID) { float x = i.x; [loop] for (int k = 0; k < 20000; ++k) x = sin(x) + 1.0001 * x; o[i.x & 1023] = x; }", "cs_5_0", &blob);
  if (blob) dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &cs), blob->Release();
  ID3D11Buffer* ub = nullptr;
  bd.ByteWidth = 4096, bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  dev->CreateBuffer(&bd, nullptr, &ub);
  D3D11_UNORDERED_ACCESS_VIEW_DESC ud{DXGI_FORMAT_R32_FLOAT, D3D11_UAV_DIMENSION_BUFFER, {}};
  ud.Buffer.NumElements = 1024;
  dev->CreateUnorderedAccessView(ub, &ud, &uav);
  ptiming::g_topTid = GetCurrentThreadId();
  if (!MakeBufs()) return void(printf("empty items lever bench: no buffers\n"));
  WatchParts(), FetchParts();
  if (getenv("QV_EIF_WATCH")) return;
  LvBuild();
  g_paceMs = kPaceMs;
  LvFrame();
  g_nSites = 0;
  // the items of the bench in place of the test's
  g_many.assign(kMany, g_it[0]), g_rows.assign(static_cast<size_t>(kMany) * 12, 0), g_list.assign(kMany + 2, {});
  std::vector<uint32_t> words(static_cast<size_t>(kMany) * 16, 0);
  for (int i = 0; i < kMany; ++i) {
    Fake& k = g_many[static_cast<size_t>(i)];
    P(k.item + 8, k.mat), P(k.mat + 0x188, k.impl), P(k.impl + 0x3c8, k.head), P(k.head, k.first), U(k.item + 0x108 + 8, static_cast<uint32_t>(i)), P(k.item + 0xc0, k.subs), P(k.subs, k.sub), P(k.sub + 0xc8, k.arr9), P(k.sub + 0xe0, k.arr10);
    Plan& p = g_plans[k.impl];
    p.head = k.head, p.first = k.first, p.ok = true, p.req = {Req{0, 0xc8, 0, true}, Req{0, 0xe0, 0, false}};
    P(g_list[static_cast<size_t>(i)].data() + tahead::kRecItem, k.item);
    for (int l = 0; l < 2; ++l) {
      uint32_t* e = &g_rows[static_cast<size_t>(i) * 12 + static_cast<size_t>(l) * 4];
      e[0] = static_cast<uint32_t>((i * 2 + l) % 250), e[3] = static_cast<uint32_t>(i * 2 + l) * 8;
      words[static_cast<size_t>(i * 2 + l) * 8 + 7] = static_cast<uint32_t>(1000 + i * 2 + l), words[static_cast<size_t>(i * 2 + l) * 8 + 1] = Proven(i) ? 0u : 3u;
    }
  }
  P(g_mgr + 0xe0, g_rows.data()), P(g_mgr + 0xe8, g_rows.data() + g_rows.size()), P(g_argsObj + 0x20, g_args);
  c->UpdateSubresource(g_args, 0, nullptr, words.data(), 0, 0);
  memset(g_grp, 0, sizeof(g_grp)), P(g_grp + tahead::kGroupItems, g_list.data());
  P(g_self + tahead::kGroups, g_grp), P(g_self + tahead::kGroups + 8, g_grp + sizeof(g_grp)), P(g_ctxObj + tahead::kCtxSkip, nullptr);
  tslots::g_terrOrig = &TerrCall, tslots::g_matOrig[0] = tslots::g_matOrig[1] = &ItemCall;
  g_tscUs = g_perUs;
  const std::vector<Kind> kinds = Frame();
  std::array<Stamp, 8> stamps;
  for (Stamp& s : stamps) {
    const D3D11_QUERY_DESC dj{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, ts{D3D11_QUERY_TIMESTAMP, 0};
    dev->CreateQuery(&dj, &s.dis), dev->CreateQuery(&ts, &s.a), dev->CreateQuery(&ts, &s.b);
  }
  std::vector<Shown> seen;
  size_t at = 0;
  int worker = 0;
  uint64_t due = __rdtsc();
  auto frame = [&] {
    Stamp& s = stamps[at++ % stamps.size()];
    if (at > stamps.size()) {
      D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
      UINT64 a = 0, b = 0;
      while (c->GetData(s.dis, &dj, sizeof(dj), 0) != S_OK) Sleep(0);
      c->GetData(s.a, &a, 8, 0), c->GetData(s.b, &b, 8, 0);
      const size_t of = at - 1 - stamps.size();
      if (of < seen.size()) seen[of].gpu = static_cast<double>(b - a) * 1e3 / static_cast<double>(dj.Frequency);
    }
    NextFrame();
    while (__rdtsc() < due) _mm_pause();  // 90 a second
    due = (std::max)(due + static_cast<uint64_t>(11111 * g_perUs), __rdtsc());
    c->Begin(s.dis), c->End(s.a);
    c->CSSetShader(cs, nullptr, 0), c->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    for (int i = 0; i < 14; ++i) c->Dispatch(2000, 1, 1);
    c->CSSetShader(nullptr, nullptr, 0);
    ID3D11UnorderedAccessView* none = nullptr;
    c->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
    const uint64_t t = __rdtsc(), was = g_acc.skipped;
    for (const Kind& k : kinds) {
      const Bound& b = sets[static_cast<size_t>(k.set)];
      c->OMSetRenderTargets(static_cast<UINT>(b.rt.size()), b.rt.data(), b.ds);
      g_items = k.items, g_shading = k.shading, eiskip::g_passIx = k.pass;
      Chain();
      tslots::TerrHook(g_self, k.shading, nullptr, 0);
    }
    seen.push_back({static_cast<double>(__rdtsc() - t) / g_perUs / 1000, 0, g_acc.skipped > was ? g_acc.skipped - was : 0, static_cast<double>(g_cost.now) / g_perUs / 1000, g_cost.nowCall, eiimg::g_made});
    c->End(s.b), c->End(s.dis);
    // the worker, every 50 ms
    if (++worker % 5) return;
    if (g_phase == kWaitCheck) Go(kWaitCheck, g_checkRounds == 1 ? kCheck2 : kCheck);
    else if (g_phase == kLvToRun) Go(kLvToRun, kLvRun);
  };
  double base = 0, baseGpu = 0;
  auto say = [&](const char* what, size_t from) {
    std::vector<double> v, g;
    size_t none = 0;
    for (size_t i = from; i < seen.size(); ++i) v.push_back(seen[i].cpu), none += !seen[i].left;
    for (size_t i = from; i + stamps.size() < seen.size(); ++i) g.push_back(seen[i].gpu);
    std::sort(v.begin(), v.end()), std::sort(g.begin(), g.end());
    if (v.empty() || g.empty()) return;
    const double mid = v[v.size() / 2];
    if (!base) base = mid, baseGpu = g[g.size() / 2];
    double over = 0;
    int n[4] = {};
    for (double x : v) over += (std::max)(0.0, x - base), n[0] += x > base + 0.5, n[1] += x > base + 1, n[2] += x > base + 3, n[3] += x > base + 10;
    printf("  %-34s frames %4zu  render thread ms: middle %.2f worst %.2f (over DCS's: worst %+.2f, in all %.0f; frames over by 0.5/1/3/10 ms: %d/%d/%d/%d)  GPU ms: middle %.2f worst %.2f (%+.2f)  frames without items left out %zu\n", what, v.size(), mid, v.back(),
           v.back() - base, over, n[0], n[1], n[2], n[3], g[g.size() / 2], g.back(), g.back() - baseGpu, none);
  };
  auto worst = [&](size_t from) {  // where the dearest frames stand
    std::vector<size_t> i;
    for (size_t k = from; k < seen.size(); ++k) i.push_back(k);
    std::sort(i.begin(), i.end(), [&](size_t a, size_t b) { return seen[a].cpu > seen[b].cpu; });
    for (size_t k = 0; k < i.size() && k < 6; ++k) printf("    frame %zu: %.2f ms, check %.2f (call %d, made %llu)\n", i[k] - from, seen[i[k]].cpu, seen[i[k]].own, seen[i[k]].call, static_cast<unsigned long long>(seen[i[k]].made));
  };
  auto until = [&](auto done, int most) {
    const size_t from = seen.size();
    for (int i = 0; i < most && !done() && !g_dead.load(); ++i) frame();
    return from;
  };
  LearnTypes();
  g_typeLearn.assign(g_typeLearn.size(), 0);
  g_learn = true, frame(), g_learn = false;
  size_t from = until([] { return false; }, 200);
  printf("empty items lever bench: %zu calls a frame, %s\n", kinds.size(), getenv("QV_EIF_WARP") ? "WARP" : "the GPU");
  say("DCS alone", from + 20);
  for (int id = 1; id <= 4; ++id) {
    g_checkRounds = id == 1 ? kRounds : 1, g_checkEvery = id == 1 ? 4 : 2;
    g_next = ListOf(static_cast<uint64_t>(id));
    frame();
    from = until([] { return g_phase == kLvRun; }, 4000);
    char what[60];
    snprintf(what, sizeof(what), "list %d is checked", id);
    say(what, from);
    if (getenv("QV_EIF_WORST")) worst(from);
    from = until([] { return false; }, 150);
    say("  it runs", from);
    for (const std::string& l : g_lines)
      if (l.find("check done") != l.npos || l.find("check cost") != l.npos || l.find("KILLED") != l.npos || l.find("not judged") != l.npos) printf("    %s\n", l.c_str());
    if (getenv("QV_EIF_LINES"))
      for (const std::string& l : g_lines) printf("    %s\n", l.c_str());
    g_lines.clear();
  }
  Check(!g_dead.load(), "empty items lever bench: no difference was found");
  g_phase = kOff, g_passIx = -1, tslots::g_obs = nullptr;
  ResetState();
  LvEnd();
}

}  // namespace eiskiptest::perf
