// [Diag] TerrainItemsScope (scope_counters.h): through terrain_items.h's own hooks on WARP, with real argument buffers and states, and one
// fault planted at a time. QV_SCOPE_ONLY=1: only these.
#pragma once

namespace scopetest {

using namespace scopec;

struct ArgsObj {  // DCS's argument object: the buffer at +0x20
  uint8_t pad[0x20] = {};
  ID3D11Buffer* b = nullptr;
};
struct It {
  uint32_t n[2] = {};  // instances of its draws in the frame that is drawn
  int draws = 1, cls = 1;
  bool tree = false, nearMiss = false, noArgs = false;  // nearMiss: a tree's buffers with 60-byte vertices; noArgs: its second draw's argument buffer cannot be read
  int state = 0;                                        // of its first draw; the others have the usual one
  uint32_t at = ~0u;                                    // byte place of its arguments; ~0: 64 x its number
};
struct Rig;
Rig* g_r = nullptr;
struct Rig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11Texture2D* tex[4] = {};
  ID3D11DepthStencilView* dsv[4] = {};
  ID3D11Buffer *ib[2] = {}, *vb = nullptr, *args = nullptr;
  ID3D11Predicate* pred = nullptr;
  ID3D11DepthStencilState* ds[2] = {};
  ID3D11BlendState* bs = nullptr;
  static constexpr UINT kArgs = 1u << 20;
  ArgsObj ao, none;
  uint32_t At(size_t i) const { return items[i].at != ~0u ? items[i].at : static_cast<uint32_t>(i) * 64; }
  bool predicate = false, same = true;  // same: every call came through once, with its arguments, its answer and the states as they were
  uint64_t want = 0;
  std::vector<It> items = std::vector<It>(200);
  uint64_t frame = 64 * 100, calls = 0, ticks = 0;
  int* keepCur = &dpass::g_cur;
  int wasCur = dpass::g_cur;
  DWORD wasRt = dpass::g_rt.load();
  uint64_t wasFrames = perfgov::g_frames.load();
  bool ok = false;
  Rig() {
    g_r = this;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return;
    const UINT wd[4] = {64, 64, 128, 128};
    for (int i = 0; i < 4; ++i) {
      CD3D11_TEXTURE2D_DESC td(DXGI_FORMAT_D32_FLOAT, wd[i], wd[i], 1, 1, D3D11_BIND_DEPTH_STENCIL);
      dev->CreateTexture2D(&td, nullptr, &tex[i]), dev->CreateDepthStencilView(tex[i], nullptr, &dsv[i]);
    }
    CD3D11_BUFFER_DESC bd(72, D3D11_BIND_INDEX_BUFFER);
    dev->CreateBuffer(&bd, nullptr, &ib[1]), bd.ByteWidth = 600, dev->CreateBuffer(&bd, nullptr, &ib[0]);
    CD3D11_BUFFER_DESC vd(720, D3D11_BIND_VERTEX_BUFFER);
    dev->CreateBuffer(&vd, nullptr, &vb);
    const D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
    dev->CreatePredicate(&qd, &pred), ctx->Begin(pred), ctx->End(pred);
    CD3D11_BUFFER_DESC ad(kArgs, 0);
    ad.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
    dev->CreateBuffer(&ad, nullptr, &args);
    CD3D11_DEPTH_STENCIL_DESC dd{CD3D11_DEFAULT()};
    dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    dev->CreateDepthStencilState(&dd, &ds[0]);
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dev->CreateDepthStencilState(&dd, &ds[1]);
    ao.b = args;
    for (size_t i = 0; i < items.size(); ++i) items[i].n[0] = i % 4 ? 3 : 0, items[i].tree = i % 2 == 0;
    titem::g_ctx = ctx, titem::g_dev = dev, titem::g_emptyEvery = 64, titem::g_tscHzLocal = 1e9;
    titem::g_indOrig = &Ind, titem::g_map = titem::ViewMap{}, titem::g_nf = 0, titem::g_frame = ~0ull, titem::g_acc = titem::Acc{};
    dpass::g_rt = GetCurrentThreadId();
    ok = titem::MakeBuffers();
    Reset(true);
    titem::g_on = true;
  }
  ~Rig() {
    titem::g_on = false;
    titem::ReleaseBuffers();
    Reset(false);
    titem::g_ctx = nullptr, titem::g_dev = nullptr, titem::g_indOrig = nullptr, titem::g_emptyEvery = 8, titem::g_frame = ~0ull, titem::g_sampled = false;
    titem::g_acc = titem::Acc{}, titem::g_map = titem::ViewMap{}, titem::g_nf = 0;
    dpass::g_cur = wasCur, dpass::g_rt = wasRt, perfgov::g_frames = wasFrames, g_treesOut = false;
    for (auto* x : dsv) if (x) x->Release();
    for (auto* x : tex) if (x) x->Release();
    for (auto* x : ib) if (x) x->Release();
    for (auto* x : ds) if (x) x->Release();
    if (args) args->Release();
    if (vb) vb->Release();
    if (pred) pred->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    g_r = nullptr;
  }
  static uint64_t __fastcall Ind(void* r, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g) {
    g_r->same = g_r->same && r == g_r && a == 11 && b == 12 && c == 13 && (d == reinterpret_cast<uint64_t>(&g_r->ao) || d == reinterpret_cast<uint64_t>(&g_r->none)) && e == g_r->want && f == 16 && g == 17;
    return ++g_r->calls;
  }
  struct Bound {  // what DCS's next draw would meet
    void* p[6] = {};
    UINT v[5] = {};
    explicit Bound(ID3D11DeviceContext* c) {
      ID3D11Buffer *i = nullptr, *b = nullptr;
      ID3D11DepthStencilState* d = nullptr;
      ID3D11DepthStencilView* t = nullptr;
      ID3D11Predicate* q = nullptr;
      DXGI_FORMAT f;
      BOOL on = FALSE;
      c->IAGetIndexBuffer(&i, &f, &v[0]), c->IAGetVertexBuffers(0, 1, &b, &v[1], &v[2]), c->OMGetDepthStencilState(&d, &v[3]), c->OMGetRenderTargets(0, nullptr, &t), c->GetPredication(&q, &on);
      v[4] = f;
      IUnknown* const u[] = {i, b, d, t, q};
      for (int k = 0; k < 5; ++k)
        if ((p[k] = u[k]) != nullptr) u[k]->Release();
    }
  };
  static void __fastcall Draw(void*, void* item, void*, void*) {  // DCS's item: its states, its indirect draws
    const It& t = *static_cast<It*>(item);
    auto* c = g_r->ctx;
    const UINT stride = t.nearMiss ? 60 : 72, off = 0;
    c->IASetIndexBuffer(g_r->ib[t.tree], DXGI_FORMAT_R32_UINT, 0), c->IASetVertexBuffers(0, 1, &g_r->vb, &stride, &off);
    const uint32_t at = g_r->At(&t - g_r->items.data());
    c->OMSetDepthStencilState(g_r->ds[t.state], 0);
    for (int d = 0; d < t.draws; ++d) {
      if (d) c->OMSetDepthStencilState(g_r->ds[0], 0);
      if (!t.cls) continue;
      g_r->want = (at + d * 32) / 4;  // as DCS: in 4-byte words
      const uint64_t n = g_r->calls;
      const Bound was(c);
      const uint64_t ret = titem::IndHook(g_r, 11, 12, 13, reinterpret_cast<uint64_t>(d && t.noArgs ? &g_r->none : &g_r->ao), g_r->want, 16, 17);
      const Bound is(c);
      g_r->same = g_r->same && ret == n + 1 && g_r->calls == ret && !memcmp(was.p, is.p, sizeof(was.p)) && !memcmp(was.v, is.v, sizeof(was.v));
    }
  }
  static void __fastcall Loop(void*, int, void*, uint32_t) {
    for (It& t : g_r->items) titem::Item(&Draw, t.cls, nullptr, &t, nullptr, nullptr);
  }
  void Pass(int bucket, int view, int cascade) {
    ctx->OMSetRenderTargets(0, nullptr, dsv[view]), ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    dpass::g_cur = bucket, g_cascade = cascade;
    titem::Render(&Loop, nullptr, 0, nullptr, 0);
  }
  std::function<bool(int)> views = [](int) { return true; };  // which G-buffer views this frame draws
  void Frame() {
    std::vector<uint32_t> a(kArgs / 4);
    for (size_t i = 0; i < items.size(); ++i)
      for (int d = 0; d < items[i].draws; ++d) {  // index count, instances, start, base vertex, ..., bucket
        uint32_t* w = a.data() + At(i) / 4 + d * 8;
        w[0] = 36, w[1] = items[i].n[d], w[3] = 1000, w[7] = 0xdead;
      }
    ctx->UpdateSubresource(args, 0, nullptr, a.data(), 0, 0);
    perfgov::g_frames = frame;
    if (predicate) ctx->SetPredication(pred, FALSE);
    for (int c = 0; c < 4; ++c) Pass(dpass::kCascade, 0, c);
    Pass(dpass::kFlat, 0, -1);
    for (int v = 0; v < 4; ++v)
      if (views(v)) Pass(dpass::kGBuffer, v, -1);
    if (predicate) ctx->SetPredication(nullptr, FALSE);
    ctx->Flush();
    ++frame;
  }
  void To(uint64_t phase) {  // up to the frame that is `phase` of 64
    while (frame % kPeriod != phase) Frame();
  }
  void Settle() {
    Frame();  // learns the views
    To(1);
    for (int i = 0; i < 64; ++i) Frame(), Sleep(0);
    g_acc = Acc{};
  }
};
uint64_t Kinds(int group, Kind k, uint64_t (Col::*m)[kKinds] = &Col::draws) {
  uint64_t n = 0;
  for (int i = 0; i < kOther; ++i) n += GroupOfCol(i) == group ? (g_acc.c[i].*m)[k] : 0;
  return n;
}
ULONG Refs(IUnknown* p) { return p->AddRef(), p->Release(); }
uint64_t Over(uint64_t Col::*m, int a = 0, int z = kOther) {
  uint64_t n = 0;
  for (int i = a; i < z; ++i) n += g_acc.c[i].*m;
  return n;
}

void Pure() {
  D3D11_DEPTH_STENCIL_DESC d = CD3D11_DEPTH_STENCIL_DESC(CD3D11_DEFAULT());
  D3D11_BLEND_DESC b = CD3D11_BLEND_DESC(CD3D11_DEFAULT());
  auto with = [](auto v, auto&& f) { f(v); return v; };
  const auto far_ = with(d, [](auto& x) { x.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL; });
  const auto always = with(d, [](auto& x) { x.DepthFunc = D3D11_COMPARISON_ALWAYS; });
  const auto count = with(d, [](auto& x) { x.StencilEnable = TRUE, x.FrontFace.StencilPassOp = D3D11_STENCIL_OP_INCR; });
  const auto tests = with(d, [](auto& x) { x.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO; });
  const auto none = with(d, [](auto& x) { x.DepthEnable = FALSE; });
  const auto blend = with(b, [](auto& x) { x.RenderTarget[0].BlendEnable = TRUE; });
  const auto mn = with(blend, [](auto& x) { x.RenderTarget[0].BlendOp = x.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_MIN; });
  const auto mx = with(blend, [](auto& x) { x.RenderTarget[0].BlendOp = x.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_MAX; });
  const auto second = with(blend, [](auto& x) { x.IndependentBlendEnable = TRUE; });  // target 1 blends nothing, target 0 is not bound
  Check(JudgeKind(d, b, 0, true, false) == kNear && JudgeKind(far_, b, 0, true, false) == kFar && JudgeKind(tests, b, 0, true, false) == kNothing && JudgeKind(always, b, 0, true, false) == kFixed &&
            JudgeKind(count, b, 0, true, false) == kFixed && JudgeKind(d, b, 0, true, true) == kFixed,
        "scope: order: depth alone: nearest and farthest are two kinds; ALWAYS, a stencil count or an unordered view keep it");
  Check(JudgeKind(d, b, 1, true, false) == kTies && JudgeKind(d, second, 2, true, false) == kTies && JudgeKind(d, blend, 1, true, false) == kFixed && JudgeKind(none, b, 1, true, false) == kFixed &&
            JudgeKind(none, mn, 1, true, false) == kMin && JudgeKind(none, mx, 1, true, false) == kMax && JudgeKind(d, mx, 1, true, false) == kFixed && JudgeKind(tests, mx, 1, true, false) == kFixed,
        "scope: order: colour: free but for equal depths; MIN and MAX are two kinds, and only with no depth test; a test without a write (review: swap shows) keeps it");
  Check(CascadeOf("CascadeShadowPass2") == 2 && CascadeOf("CascadeShadowPass") == -1 && CascadeOf("CascadeShadowPass12") == -1 && CascadeOf("LightsBuffersPass") == -1 &&
            ColOf(0, 3) == 3 && ColOf(0, 4) == kOther && (g_cascade = 2, ColOf(1, 0) == 7) && (g_cascade = -1, ColOf(1, 0) == kOther) && ColOf(2, 0) == 9 && ColOf(3, 0) == kOther,
        "scope: columns by view and by the cascade's own name; a cascade without one and a view not known are not counted");
  Check(!Sampled(1) && Sampled(64) && Sampled(67) && !Sampled(66) && [] { for (uint64_t f = 0; f < 640; ++f) if (Timed(f) && Sampled(f)) return false; return true; }(),
        "scope: a timed frame is never a read one");
  struct P {  // a pass object: the name's length at +8, the name at +0x10
    void* vt = nullptr;
    uint64_t n = 0;
    char s[32] = {};
    explicit P(const char* t) : n(strlen(t)) { memcpy(s, t, n); }
  } c3("CascadeShadowPass3"), in("InnerPass"), gb("LightsBuffersPass");
  g_on = true;
  OnPass(&c3, true, 0);
  const int a = g_cascade;
  OnPass(&in, true, 1);
  const int e = g_cascade;
  OnPass(&in, false, 1);
  const int f = g_cascade;
  OnPass(&c3, false, 0);
  const int g = g_cascade;
  OnPass(&gb, true, 0), OnPass(&c3, true, 1);
  const int h = g_cascade;
  OnPass(&c3, false, 1);
  const int i = g_cascade;
  OnPass(&gb, false, 0);
  g_on = false;
  Check(a == 3 && e == 3 && f == 3 && g == -1 && h == 3 && i == -1, "scope: a pass inside a cascade belongs to it; after its end there is none");
}

void Live() {
  Rig r;
  if (!r.ok) return QvSkip("scope: no WARP device\n");
  r.Frame();
  Check(g_cur.size() == 5 * 200, "scope: before the views are known no G-buffer item is counted");
  r.Settle();
  const ULONG refs[] = {Refs(r.ib[1]), Refs(r.vb), Refs(r.ds[0]), Refs(r.dsv[0]), Refs(r.args)};
  // 200 items, every 4th empty (all of them trees), 9 columns
  r.To(0);
  g_acc = Acc{};
  const uint64_t f0 = r.calls;
  for (int i = 0; i < 64; ++i) r.Frame(), Sleep(0);
  r.Frame();
  const uint64_t drawn = r.calls - f0;
  Check(g_acc.read >= 2 && !g_acc.lost && Over(&Col::read) == g_acc.read * 1800 && Over(&Col::empty) == g_acc.read * 450 && Over(&Col::pairN) == 1800 && Over(&Col::pairEmpty) == 450 &&
            !Over(&Col::pairFull) && !Over(&Col::longFull) && drawn == 65 * 1800 && r.same,
        "scope: still scene on WARP: every item of 9 columns read, the empty ones stay empty; every draw of DCS made once, its arguments, answer and states untouched");
  uint64_t e = 0, f = 0, u = 0, t = 0, o = 0;
  for (const Col& c : g_acc.c) e += c.asEmpty.n, f += c.asFull.n, u += c.unknown.n, t += c.tree[0].n, o += c.rest[0].n;
  Check(g_acc.timed[0] >= 16 && e == g_acc.timed[0] * 450 && f == g_acc.timed[0] * 1350 && !u && t == g_acc.timed[0] * 900 && o == t, "scope: the time goes to empty or filled, tree or not, as the last read said");
  Check(Kinds(1, kFar) == 3 * 800 && Kinds(2, kFar) == 3 * 200 && !Kinds(1, kFixed) && !Kinds(0, kFar) && g_acc.nCombo == 2, "scope: depth-only cascades and flat shadows: one kind of draw, one shader each");

  auto pair = [&](auto&& plant, auto&& undo) {  // a pair with something changed between its two frames
    r.To(0);
    g_acc = Acc{};
    r.Frame();
    plant();
    r.Frame(), r.Frame(), r.Frame();
    undo();
    // Both reads come back within a few frames; on a loaded PC WARP takes longer. Never into the next pair (frame 64).
    for (int i = 0; i < 20 || (i < 56 && g_acc.read + g_acc.lost < 2); ++i) r.Frame(), Sleep(i < 20 ? 0 : 5);
  };
  pair([&] { r.items[0].n[0] = 5; }, [&] { r.items[0].n[0] = 0; });
  Check(Over(&Col::pairEmpty) == 450 && Over(&Col::pairFull) == 9, "scope: PLANTED: one empty item filled again within the pair is seen in each of the 9 columns");
  pair([&] { r.items[1].n[0] = 0; }, [&] { r.items[1].n[0] = 3; });
  Check(Over(&Col::pairEmpty) == 450 && !Over(&Col::pairFull) && Over(&Col::empty) == 909, "scope: PLANTED: a filled item that empties is no refill");
  r.items[0].draws = 2, r.items[0].n[1] = 7;
  pair([] {}, [] {});
  Check(Over(&Col::empty) == 2 * 441 && !Over(&Col::pairFull), "scope: PLANTED: two draws, one with instances: the item is not empty");
  r.items[0].draws = 1, r.items[0].n[1] = 0;
  pair([] {}, [] {});
  pair([&] { r.views = [](int v) { return v != 1; }; }, [&] { r.views = [](int) { return true; }; });
  Check(Over(&Col::pairN) == 1600 && !Over(&Col::pairFull) && !g_acc.c[1].pairN, "scope: PLANTED: a view left out in the second frame shifts no other view");
  pair([] { NoteMission(); }, [] {});
  Check(!Over(&Col::pairN) && g_acc.read == 1 && Over(&Col::read) == 1800 && g_acc.breaks == 2, "scope: PLANTED: a mission event between the two frames: the first is forgotten, its copy too, and the views are learnt again");
  pair([&] { ++r.frame; }, [] {});
  uint64_t unknown = 0;
  for (const Col& c : g_acc.c) unknown += c.unknown.n;
  // Unknown until the next read has come back: one timed frame, or more when the copy is late (a busy machine), never all of them.
  Check(!Over(&Col::pairN) && g_acc.read == 1 && g_acc.breaks == 1 && unknown >= 1800 && unknown % 1800 == 0 && unknown < 1800 * (g_acc.timed[0] + g_acc.timed[1]), "scope: PLANTED: a frame number that jumps makes no pair, and a time after it is nobody's");
  pair([&] { r.items[0].n[0] = 5, g_cur.clear(); }, [&] { r.items[0].n[0] = 0; });
  Check(g_acc.read == 2 && !g_acc.blank && Over(&Col::read) == 1800 && !Over(&Col::pairN), "scope: PLANTED: a frame with draws but no item of ours still counts as a read frame");
  pair([&] { r.predicate = true; }, [&] { r.predicate = false; });
  Check(!Over(&Col::pairN) && g_acc.lost == 1 && g_acc.cut == 1800 && !Over(&Col::read), "scope: PLANTED: a GPU predicate may drop our copies: at the frame's copy the frame is lost, at a draw's its item is cut");
  r.items[3].state = 1, r.items[3].draws = 2;
  pair([] {}, [] {});
  Check(Kinds(1, kFixed) == 8 && Kinds(2, kFixed) == 2 && Kinds(1, kFar) == 4 * 2 * 200, "scope: PLANTED: one draw with depth ALWAYS is seen although the item puts the usual state back");
  r.items[3].state = 0, r.items[3].draws = 1;
  r.items[5].draws = 0;
  pair([] {}, [] {});
  Check(g_acc.noDraw == 18 && Over(&Col::read) == 2 * 9 * 199 && Kinds(1, kFar) == 4 * 2 * 199, "scope: PLANTED: an item with no indirect draw is not called empty and has no order");
  r.items[5].draws = 1;
  r.items[4].draws = 2, r.items[4].noArgs = true;
  pair([] {}, [] {});
  Check(g_acc.cut == 18 && Over(&Col::read) == 2 * 9 * 199 && Over(&Col::empty) == 2 * 9 * 49, "scope: PLANTED: the first draw empty, the second unknown: not called empty");
  r.items[4].draws = 1, r.items[4].noArgs = false;
  r.items[7].cls = 0;
  pair([] {}, [] {});
  Check(Over(&Col::read) == 2 * 9 * 199 && Kinds(1, kFar) == 4 * 2 * 199 && Kinds(1, kFar, &Col::patches) == 8, "scope: a patch has no instance count, its last state is listed apart");
  r.items[7].cls = 1;
  r.items[2].nearMiss = true;
  pair([] {}, [] {});
  r.To(0), g_acc = Acc{};
  for (int i = 0; i < 64; ++i) r.Frame(), Sleep(0);
  uint64_t trees = 0;
  for (const Col& c : g_acc.c) trees += c.tree[0].n;
  Check(trees && trees == g_acc.timed[0] * 99 * 9, "scope: PLANTED: a tree's buffers with other vertices are no tree");
  r.items[2].nearMiss = false;
  pair([] {}, [] {});
  g_treesOut = true;
  pair([] {}, [] {});
  uint64_t in = 0, out = 0;
  for (const Col& c : g_acc.c) in += c.tree[0].n, out += c.tree[1].n;
  Check(!in && out && out == g_acc.timed[1] * 900 && !g_acc.timed[0], "scope: with the trees' hook out their time goes to the other side");
  g_treesOut = false;
  Check(refs[0] == Refs(r.ib[1]) && refs[1] == Refs(r.vb) && refs[2] == Refs(r.ds[0]) && refs[3] == Refs(r.dsv[0]) && refs[4] == Refs(r.args), "scope: every reference taken was given back");

  // room for 16,384 draws a frame: past it an item is cut, never called empty
  const auto keep = titem::g_curMeta;
  r.To(0);
  g_acc = Acc{};
  perfgov::g_frames = r.frame;
  titem::NewFrame(r.frame);
  titem::g_curMeta.assign(titem::kMaxDraws - 1, 0);
  r.Pass(dpass::kGBuffer, 0, -1);
  Check(g_cur.size() == 200 && std::count_if(g_cur.begin(), g_cur.end(), [](const Draw& d) { return d.bad; }) == 199, "scope: PLANTED: draws that find no room take their items out");
  Check(g_acc.over == 199, "scope: PLANTED: a full buffer is counted");
  g_cur.resize(kMaxFrame);
  Seen(r.ctx, &r, 1, 0, 0), Seen(r.ctx, &r, 0, 0, 0);  // the second is a patch: it needs no room
  Check(g_acc.over == 200 && g_cur.size() == kMaxFrame, "scope: PLANTED: the list of a frame does not grow without end");
  titem::g_curMeta = keep, ++r.frame;
}

// The unit of the place: DCS's own draws of one cascade, from a recording of [RtMeasure] EmptyItemsCount (draws.bin: pass, instances, bucket, byte place as the
// D3D call had it). QV_EMPTY_COUNT_DIR: a session folder; the recordings hold DCS's scene, so none is in git.
void Kept() {
  const char* dir = getenv("QV_EMPTY_COUNT_DIR");
  if (!dir || !*dir) return (void)printf("  scope: no kept recording given (QV_EMPTY_COUNT_DIR); 21 of its places are in diag_test.h\n");
  for (int chain = 0; chain < 4; ++chain) {
    struct D {
      uint32_t pass, count, bucket, place;
    };
    std::vector<D> v;
    FILE* f = nullptr;
    if (!fopen_s(&f, (std::string(dir) + "\\c" + std::to_string(chain) + "_1\\draws.bin").c_str(), "rb") && f) {
      for (D d; fread(&d, 16, 1, f) == 1;) v.push_back(d);
      fclose(f);
    }
    Rig r;
    if (!r.ok) return QvSkip("scope: no WARP device\n");
    uint64_t empty = 0;
    r.items.assign(v.size(), It{});
    for (size_t i = 0; i < v.size(); ++i) r.items[i].n[0] = v[i].count, r.items[i].at = v[i].place, empty += !v[i].count;
    r.Settle();
    r.To(0);
    g_acc = Acc{};
    for (int i = 0; i < 64; ++i) r.Frame(), Sleep(0);
    const Col& c = g_acc.c[5 + chain];
    printf("  scope: kept recording, cascade %d: %zu draws, %llu empty, counted %.1f a frame\n", chain, v.size(), static_cast<unsigned long long>(empty), g_acc.read ? double(c.empty) / g_acc.read : -1.0);
    Check(v.size() > 100 && empty && g_acc.read >= 2 && c.read == g_acc.read * v.size() && c.empty == g_acc.read * empty,
          "scope: DCS's own places of a kept recording: as many empty items as the recording has (the place is in 4-byte words)");
  }
}

void Reads() {  // what the read-back can bring
  Acc a;
  Reset(true);
  const std::vector<Draw> one = {{KeyOf(&a, 0), 0, 1, 0, false}};
  const uint32_t none[] = {0, 0}, some[] = {4, 0};
  Read(64, one, none, a), Read(128, one, some, a);
  Check(!a.c[0].pairN && !a.c[0].longN && a.c[0].read == 2, "scope: PLANTED: a lost second frame makes no pair of the two around it");
  Read(67, one, none, a);
  Check(a.late == 1 && a.c[0].read == 2, "scope: PLANTED: a frame that comes after a newer one is counted and not used");
  const std::vector<Draw> twice = {{KeyOf(&a, 1), 0, 1, 1, false}, {KeyOf(&a, 1), 1, 1, 1, false}};
  Read(192, twice, some, a);
  Check(a.twice == 1 && a.c[1].read == 1 && !a.c[1].empty, "scope: PLANTED: an item drawn twice in a view is one item, empty only if both were");
  const uint32_t late[] = {0, 4};
  Read(256, twice, late, a);
  Check(a.twice == 2 && a.c[1].read == 2 && !a.c[1].empty, "scope: PLANTED: the same with the filled one second");
  auto mix = twice;
  mix[0].tree = true;
  Read(260, mix, late, a);
  Check(!g_was[mix[0].key].tree, "scope: PLANTED: drawn twice, once as a tree: no tree");
  auto half = twice;
  half[1].bad = true;
  Read(320, half, none, a);
  Check(a.cut == 1 && a.c[1].read == 3, "scope: PLANTED: drawn twice, the second time unknown: out of that frame");
  Read(320 + 64, twice, some, a);
  Price(320 + 64 + kStale + 1, &a, 1, 100, a);
  Price(320 + 64, &a, 1, 100, a);
  Check(a.c[1].unknown.n == 1 && a.c[1].asFull.n == 1, "scope: PLANTED: a read older than two periods says nothing about a time");
  Reset(false);
}

Acc Good() {
  Acc a;
  a.read = 20, a.timed[0] = 160;
  for (int i = 0; i < kOther; ++i) {
    if (i == 4) continue;
    Col& c = a.c[i];
    c.read = 2000, c.empty = 600, c.pairN = 1000, c.pairEmpty = 300, c.pairFull = 3, c.asEmpty = {4800, 4800 * 520}, c.asFull = {11200, 11200 * 1020}, c.tree[0] = {3200, 3200 * 1020};
  }
  for (int i = 5; i < 9; ++i) a.c[i].draws[kFar] = 100;
  a.c[9].draws[kTies] = 100;
  return a;
}
void Self() {
  const Acc g = Good();
  bool each = SelfCheck(g).empty();
  int n = 0;
  auto bad = [&](auto&& f) {
    Acc a = g;
    f(a);
    const std::string s = SelfCheck(a);
    ++n;
    if (s.empty()) each = false, printf("  fault %d not found\n", n);
  };
  bad([](Acc& a) { a.read = 7; });
  bad([](Acc& a) { a.lost = 3; });
  bad([](Acc& a) { a.c[9].read = 0; });
  bad([](Acc& a) { a.c[2].read = 0; });
  bad([](Acc& a) { for (Col& c : a.c) c.pairN = 10; });
  bad([](Acc& a) { for (Col& c : a.c) c.empty = c.pairEmpty = 0; });
  bad([](Acc& a) { for (Col& c : a.c) c.empty = c.read; });
  bad([](Acc& a) { for (Col& c : a.c) c.unknown.n = 9000; });
  bad([](Acc& a) { for (Col& c : a.c) c.tree[0].n = 0; });
  bad([](Acc& a) { a.cut = 181; });
  bad([](Acc& a) { a.cleared = 1; });
  bad([](Acc& a) { a.late = 1; });
  bad([](Acc& a) { a.combosFull = 1; });
  bad([](Acc& a) { a.c[9].draws[kTies] = 0; });
  bad([](Acc& a) { a.blank = 3; });
  bad([](Acc& a) { for (Col& c : a.c) c.asEmpty = {}; });
  bad([](Acc& a) { a.twice = 901; });
  bad([](Acc& a) { a.over = 1; });
  bad([](Acc& a) { a.c[7].asEmpty = {}; });
  bad([](Acc& a) { a.c[6].draws[kFar] = 0; });
  Check(each && n == 20, "scope: self check: a good window passes, each of 20 planted faults does not");
  const auto l = Lines(g, 10, 1e9, 20, nullptr);
  bool empty = false, total = false, tree = false;
  for (const auto& s : l) {
    empty |= s.rfind("terrain scope empty: col=c2 items_f=100.0 empty_f=30.0 pair_n=1000 pair_empty=300 refilled=3 ", 0) == 0 && s.find(" empty_us=0.500 filled_us=1.000 unknown=0 empty_ms=0.0150") != std::string::npos;
    total |= s == "terrain scope empty total: empty_ms=0.1350 pair_empty=2700 refilled=27";
    tree |= s == "terrain scope trees: hook=in group=cascades frames=160 trees_f=80.0 trees_us=1.000 trees_ms=0.0800 others_f=0.0 others_us=0.000 others_ms=0.0000";
    printf("  %s\n", s.c_str());
  }
  Check(empty && total && tree && l.back() == "terrain scope self: instrument=OK", "scope: lines: per column, the total, the trees, the self check");
}

void Off() {
  const bool was = On();
  Check(!was && !Config{}.diagTerrainItemsScope, "scope: off by default");
  g_acc = Acc{};
  Rig r;
  if (!r.ok) return;
  Reset(false);
  titem::g_emptyEvery = 8;
  for (int i = 0; i < 70; ++i) r.Frame(), Sleep(0);
  Check(!g_acc.read && !g_acc.lost && !g_acc.blank && !g_acc.breaks && !g_acc.nCombo && titem::g_stItems[0].empty() && g_was.empty() && g_cur.empty() && !g_acc.timed[0] && titem::g_acc.sampledFrames >= 8, "scope: off: TerrainItems works as before and nothing of this is written");
}

void Run() {
  printf("\n[scope counters]\n");
  Pure(), Reads(), Self(), Live(), Kept(), Off();
}

}  // namespace scopetest
