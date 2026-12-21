// Terrain items across the views of one frame ([TerrainHold] On; terrain_hold.h, measure only): four fake views of 64 items through the
// real hooks, DCS's loop, item call, Apply and draw played by this file on a WARP context.
// - equal commands, an input of the call, one value per view, a value per item: each its own result, none counted as another;
// - a view in another register, a buffer on another stage, another draw argument, a state block left unset: seen;
// - what is not read (UAV, tbuffer, own targets, compute, a left over shader) is refused, never equal;
// - runs: cut by a difference, a gap, another order, another call; a difference every 20 items leaves none;
// - frames with a view missing, out of order, too many, a mission event or switched off inside count nothing;
// - DCS's item call runs once per item whatever happens; off, on another thread or leaving the hooks only pass on.
#pragma once

namespace tholdtest {

using namespace thold;
namespace rig = trectest::bench;

constexpr int kN = 64;
struct Fake {
  alignas(16) uint8_t mat[0x40], item[0x100];
};
Fake g_items[kN + 8];
alignas(16) uint8_t g_rc[0x400], g_pass[0x100], g_vs[0x80], g_ps[0x80];
uint8_t g_deps[8][0x20];  // 0 VS cb, 1 PS cb, 2 PS srv, 3 PS sampler
uint8_t* g_cbp[2] = {};
void* g_bufs[2] = {};  // the D3D buffers DCS binds, as the pass has them
void* g_srv[4] = {};
void* g_smp[1] = {};
int g_vtMat = 0, g_vtInst = 0, g_shader = 0;
std::vector<int> g_draws[kViews];
int g_now = 0, g_itemCalls = 0;
bool g_inst = false;
float g_cbv[12] = {};  // the buffer's bytes before the item writes its own
std::function<int(int i)> g_matOf;             // the item whose material this one has
std::function<void(int view, int i)> g_entry; // what DCS passes with an item, before its call
std::function<void(int view, int i)> g_each;  // before an item's Apply
std::function<void(int view, int i)> g_issue; // instead of Apply and draw
uint64_t g_drawArg = 0;
ID3D11Buffer* g_vbNow = nullptr;
int g_tex[8];
int g_texOf[kViews] = {0, 1, 2, 3};
uint32_t g_widths[8] = {476, 476, 1176, 1176, 2048, 2048, 2048, 2048};
const void* Depth(uint32_t* w) { return *w = g_widths[g_texOf[g_now]], &g_tex[g_texOf[g_now]]; }

void P(uint8_t* at, const void* p) { memcpy(at, &p, 8); }
void U(uint8_t* at, uint32_t v) { memcpy(at, &v, 4); }
void F(uint8_t* at, float v) { memcpy(at, &v, 4); }

uint64_t __fastcall FakeApply(uint8_t*, uint64_t, void*, uint64_t) { return 0; }
uint64_t __fastcall FakeDraw(void*, uint64_t, uint64_t, uint64_t prim, uint64_t, uint64_t, uint64_t, uint64_t) {
  UINT stride = 8, off = 0;
  rig::g.ctx->IASetInputLayout(rig::g.il);
  rig::g.ctx->IASetVertexBuffers(0, 1, &g_vbNow, &stride, &off);
  rig::g.ctx->IASetIndexBuffer(rig::g.ib, DXGI_FORMAT_R16_UINT, 0);
  rig::g.ctx->IASetPrimitiveTopology(static_cast<D3D11_PRIMITIVE_TOPOLOGY>(static_cast<uint32_t>(prim)));
  return 0;
}
void Issue() {
  thold::ApplyHook(g_pass, 0, nullptr, 0);
  thold::DrawHook(rig::g_renderer.data(), 0, reinterpret_cast<uint64_t>(&g_shader), 4, 2, g_drawArg, 0, 0);
}
void __fastcall FakeItem(void*, void* item, void* rc, void*) {
  const int i = static_cast<int>(reinterpret_cast<Fake*>(static_cast<uint8_t*>(item) - offsetof(Fake, item)) - g_items);
  ++g_itemCalls;
  g_cbv[0] = static_cast<float>(i);
  memcpy(&g_cbv[4], static_cast<uint8_t*>(rc) + 0x1a0, 4);  // an input of the call goes into the constants
  g_vbNow = rig::g.vb, g_drawArg = static_cast<uint64_t>(i);
  if (g_each) g_each(g_now, i);
  thold::NoteRequest(i & 1);  // what tex_bind.h's hook does while the tap flag is set
  if (g_issue) g_issue(g_now, i);
  else Issue();
}
void __fastcall FakeTerr(void*, int, void*, uint32_t) {
  for (int i : g_draws[g_now]) g_entry ? g_entry(g_now, i) : void(), (g_inst ? tslots::ItemHook<1> : tslots::ItemHook<0>)(g_items[g_matOf ? g_matOf(i) : i].mat, g_items[i].item, g_rc, nullptr);
}

void Dep(int d, uint32_t start, uint32_t n, void* fx, void* bound) {
  U(g_deps[d], start), U(g_deps[d] + 4, n), P(g_deps[d] + 8, fx), P(g_deps[d] + 0x10, bound);
}
tcentest::FakeCb* g_cb = nullptr;
void Build() {
  static tcentest::FakeCb cb(48);
  g_cb = &cb;
  cb.raw[0x5c] = 0;
  auto* bytes = reinterpret_cast<uint8_t*>(g_cbv);
  memset(g_cbv, 0, sizeof(g_cbv)), P(cb.raw + 0x20, bytes), U(cb.raw + 0x28, sizeof(g_cbv)), P(cb.raw + 0x10, rig::g.cbuf);
  g_cbp[0] = g_cbp[1] = cb.raw;
  for (int i = 0; i < 4; ++i) g_srv[i] = &g_srv[i];
  g_smp[0] = g_smp;
  memset(g_pass, 0, sizeof(g_pass)), memset(g_vs, 0, sizeof(g_vs)), memset(g_ps, 0, sizeof(g_ps)), memset(g_deps, 0, sizeof(g_deps));
  memset(g_rc, 0, sizeof(g_rc));
  g_bufs[0] = g_bufs[1] = rig::g.cbuf;
  Dep(0, 0, 1, g_cbp, g_bufs), Dep(1, 0, 1, g_cbp, g_bufs), Dep(2, 3, 1, nullptr, g_srv), Dep(3, 0, 1, nullptr, g_smp);
  P(g_vs + 0x18, g_vs), U(g_vs + 0x20, 1), P(g_vs + 0x28, g_deps[0]);
  P(g_ps + 0x18, g_ps), U(g_ps + 0x20, 1), P(g_ps + 0x28, g_deps[1]);
  U(g_ps + 0x30, 1), P(g_ps + 0x38, g_deps[3]), U(g_ps + 0x50, 1), P(g_ps + 0x58, g_deps[2]);
  P(g_pass + 0xc0, g_vs), P(g_pass + 0xc8, g_ps);
  P(rig::g_renderer.data() + 0x30, rig::g.ctx), P(rig::g_renderer.data() + 0xe0, rig::g_curShader);
  memset(rig::g_curShader, 0, sizeof(rig::g_curShader)), U(rig::g_curShader + 0x1b0, 1);
  rig::g.ctx->ClearState();
  g_env = Env{&g_vtMat, &g_vtInst};
  memset(g_items, 0, sizeof(g_items));
  for (int i = 0; i < kN + 8; ++i) {
    P(g_items[i].mat, g_inst ? &g_vtInst : &g_vtMat), P(g_items[i].item + 8, g_items[i].mat);
    U(g_items[i].item + 0xa8, 0x1000u + static_cast<uint32_t>(i));
  }
  for (int v = 0; v < kViews; ++v) {
    g_draws[v].clear(), g_texOf[v] = v;
    for (int i = 0; i < kN; ++i) g_draws[v].push_back(i);
  }
  g_matOf = {}, g_entry = {}, g_each = {}, g_issue = {}, g_itemCalls = 0;
  ResetAll();
  g_rdTicks = 0, g_spike = ~0ull, g_exit = false;
  tslots::g_obs = &kObserver;
  g_on = true;
}

// Frames of a chosen kind; the first frame teaches the views' textures.
struct Sim {
  Window w;
  void Calls(std::initializer_list<int> order = {0, 1, 2, 3}) {
    dpass::g_cur = dpass::kGBuffer;
    for (int v : order) g_now = v, tslots::TerrHook(nullptr, 20, nullptr, 0);
    dpass::g_cur = dpass::kOutside;
  }
  void Start(Kind k) {
    g_plan.k.assign(1, static_cast<uint8_t>(k)), g_plan.at = 0;
    thold::OnFrame(0);
  }
  void End() {
    Start(kIdle);
    w = std::move(g_win);
    g_win = Window{};
  }
  void Warm() { Start(kIdle), Calls(), Start(kIdle), g_win = Window{}, g_itemCalls = 0; }
  void Run(Kind k = kShots, std::initializer_list<int> order = {0, 1, 2, 3}) { Warm(), Start(k), g_win = Window{}, Calls(order), End(); }
  const Row& R(int view, int mode = kPair) const { return w.row[mode][g_inst ? 1 : 0][view]; }
  uint64_t Sig(const char* s, int view = 1, int mode = kPair) const {
    const auto& m = w.sig[mode][g_inst ? 1 : 0][view];
    auto it = m.find(s);
    return it == m.end() ? 0 : it->second;
  }
  // Every pair of view 1 (and 3) has this result.
  bool All(Res r, int view = 1) const { return R(view).pairs == kN && R(view).res[r] == kN; }
  void Expect(bool ok, const char* what) const {
    Check(ok, what);
    if (!ok)
      for (const std::string& l : Lines(w, 1, 0, false, 1000, 0)) printf("   %s\n", l.c_str());
  }
};

void Equal() {
  for (int cls = 0; cls < 2; ++cls) {
    g_inst = cls == 1;
    Build();
    Sim s;
    s.Run();
    bool ok = s.w.kind[kShots] == 1 && g_itemCalls == 4 * kN;
    for (int v = 0; v < kViews; ++v) {
      const bool right = v & 1;
      const Row &p = s.R(v), &a = s.R(v, kAny);
      ok = ok && p.calls == 1 && p.items == kN && p.refused == 0 && p.twice == 0 && p.repeat == (right ? kN : 0) && p.taken == (right ? 0 : kN) &&
           p.pairs == p.sRepeat && p.sRepeat == p.repeat && a.repeat == (v ? kN : 0) && a.taken == (v ? 0 : kN) && a.res[kStrict] == a.pairs;
    }
    s.Expect(ok, cls ? "terrain hold: Instancer2 items of one view repeat in the next, DCS draws each once" :
                       "terrain hold: patches of one view repeat in the next, DCS draws each once");
    ok = s.All(kStrict) && s.All(kStrict, 3) && s.Sig("same") == kN && s.R(1).reqs == kN && s.R(1).pass == kN / 2 && s.R(1).hooks == 2 * kN;
    for (int rd = 0; rd < kReads; ++rd) ok = ok && s.R(1).lists[rd] == 1 && s.R(1).in[rd] == kN && s.R(1).skip[rd] == 0 && s.R(0).lists[rd] == 0;
    s.Expect(ok && s.w.word.empty(), "terrain hold: equal commands, one run in every reading, each request seen");
  }
  g_inst = false;
  // an input of the call behind a constant: the input changes with the view
  Build();
  Sim s;
  s.Warm(), s.Start(kShots), g_win = Window{};
  dpass::g_cur = dpass::kGBuffer;
  for (int v = 0; v < kViews; ++v) F(g_rc + 0x1a0, 1.2345f + static_cast<float>(v)), g_now = v, tslots::TerrHook(nullptr, 20, nullptr, 0);
  dpass::g_cur = dpass::kOutside;
  s.End();
  s.Expect(s.All(kStrict) && s.Sig("in") == kN, "terrain hold: a word that equals an input of the call in both views is separable, and named");
  // one item whose own value happens to equal an input in both views: the other items say it is not that input
  Build();
  F(g_rc + 0x1a0, 7.4321f);
  g_each = [](int v, int i) {
    F(g_rc + 0x1a0 + 4, 7.4321f + static_cast<float>(v));
    g_cbv[2] = i == 9 ? 7.4321f + static_cast<float>(v) : 0.1234f * static_cast<float>(i + 1) + static_cast<float>(v);
  };
  s.Run();
  s.Expect(s.R(1).res[kStrict] == 0 && s.R(1).res[kDiffer] == kN, "terrain hold: an input explains a word only if it does in every item");
  // a round number equals an input by chance: no proof of where it comes from
  Build();
  s.Warm(), s.Start(kShots), g_win = Window{};
  dpass::g_cur = dpass::kGBuffer;
  for (int v = 0; v < kViews; ++v) F(g_rc + 0x1a0, 1.0f + static_cast<float>(v)), g_now = v, tslots::TerrHook(nullptr, 20, nullptr, 0);
  dpass::g_cur = dpass::kOutside;
  s.End();
  s.Expect(s.All(kWords), "terrain hold: a round number that equals an input is of unknown origin");
  // the same word, but the call's input did not move with it
  Build();
  g_each = [](int v, int) { g_cbv[4] = 1.5f + static_cast<float>(v); };
  s.Run();
  s.Expect(s.All(kWords) && s.R(1).lists[kStrictRuns] == 0 && s.R(1).lists[kWordRuns] == 1 && s.Sig("view.VS.b0/48,view.PS.b0/48") + s.Sig("view.PS.b0/48,view.VS.b0/48") == kN,
           "terrain hold: one unknown value for the whole view is unknown, not equal");
}

void Different() {
  Sim s;
  Build();
  g_each = [](int v, int i) { g_cbv[2] = static_cast<float>(v * 100 + i); };
  s.Run();
  s.Expect(s.All(kDiffer) && s.R(1).lists[kLooseRuns] == 0 && s.Sig("own.PS.b0/48.2,own.VS.b0/48.2") == kN, "terrain hold: a value per item and view differs");
  Build();
  g_each = [](int v, int) { U(g_deps[2], v & 1 ? 87 : 3); };
  s.Run();
  s.Expect(s.All(kDiffer) && s.Sig("bindings") == kN, "terrain hold: the same texture view moved from t3 to t87 differs");
  Build();
  g_each = [](int v, int) { U(g_vs + 0x20, v & 1 ? 0 : 1); };
  s.Run();
  s.Expect(s.All(kDiffer) && s.Sig("commands") == kN, "terrain hold: a buffer bound on one stage instead of two differs");
  Build();
  g_each = [](int v, int) { U(g_deps[0], v & 1 ? 1 : 0), U(g_deps[1], v & 1 ? 0 : 1); };
  s.Run();
  s.Expect(s.All(kDiffer) && s.Sig("bindings") == kN, "terrain hold: two stages that change their registers differ");
  Build();
  g_each = [](int v, int) { P(g_pass + 0xc8, v & 1 ? nullptr : g_ps), P(g_pass + 0xe0, v & 1 ? g_ps : nullptr); };
  s.Run();
  s.Expect(s.All(kDiffer) && s.Sig("bindings") == kN, "terrain hold: the same bindings on another stage differ");
  Build();
  g_each = [](int v, int) { g_bufs[0] = v & 1 ? static_cast<void*>(&g_bufs) : rig::g.cbuf; };
  s.Run();
  s.Expect(s.All(kDiffer) && s.Sig("cbbound.PS.b0,cbbound.VS.b0") == kN, "terrain hold: the same bytes in another D3D buffer differ");
  Build();
  g_each = [](int v, int) { g_srv[0] = &g_srv[v & 1]; };
  s.Run();
  s.Expect(s.All(kDiffer) && s.Sig("srv.PS.t3") == kN, "terrain hold: another texture view in the same register differs");
  Build();
  g_each = [](int v, int) { g_vbNow = v & 1 ? rig::g.vb2 : rig::g.vb; };
  s.Run();
  s.Expect(s.All(kDiffer) && s.Sig("vb0") == kN, "terrain hold: another vertex buffer differs");
  Build();
  g_each = [](int v, int i) { g_drawArg = static_cast<uint64_t>(i) | static_cast<uint64_t>(v) << 32; };
  s.Run();
  s.Expect(s.All(kStrict), "terrain hold: the upper half of an integer argument is no part of the command");
  Build();
  g_each = [](int v, int i) { g_drawArg = static_cast<uint64_t>(i + v); };
  s.Run();
  s.Expect(s.All(kDiffer) && s.Sig("arg4") == kN, "terrain hold: another draw argument differs");
  // a state block the pass leaves alone: what is bound then counts
  ID3D11BlendState* bs = nullptr;
  D3D11_BLEND_DESC bd{};
  bd.RenderTarget[0].RenderTargetWriteMask = 7;
  Check(SUCCEEDED(rig::g.dev->CreateBlendState(&bd, &bs)), "terrain hold: blend state for the test");
  Build();
  g_each = [&](int v, int) { rig::g.ctx->OMSetBlendState(v & 1 ? bs : nullptr, nullptr, 0xffffffff); };
  s.Run();
  s.Expect(s.All(kDiffer) && s.Sig("blend") == kN, "terrain hold: a blend state the pass leaves as it was is compared as it is bound");
  rig::g.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
  if (bs) bs->Release();
  // DCS's own buffer: identity only
  Build();
  g_cb->raw[0x5c] = 0x80;
  g_each = [](int v, int) { g_cbv[2] = static_cast<float>(v); };
  s.Run();
  s.Expect(s.All(kStrict), "terrain hold: a buffer DCS fills itself is compared by identity");
  g_cb->raw[0x5c] = 0;
}

void Refused() {
  Sim s;
  struct Case {
    const char* what;
    std::function<void()> set;
  };
  const Case cases[] = {
      {"terrain hold: a pass with a UAV is refused", [] { U(g_ps + 0x60, 1); }},
      {"terrain hold: a pass with a tbuffer is refused", [] { U(g_vs + 0x70, 1); }},
      {"terrain hold: a pass with its own targets is refused", [] { P(g_pass + 0x78, g_pass); }},
      {"terrain hold: a pass with a compute stage is refused", [] { P(g_pass + 0xd8, g_vs); }},
      {"terrain hold: a texture range past the last register is refused", [] { U(g_deps[2], 120), U(g_deps[2] + 4, 20); }},
      {"terrain hold: more dependencies than known is refused", [] { U(g_ps + 0x50, 129); }},
      {"terrain hold: a shader left bound by an earlier pass is refused", [] { P(g_pass + 0xc0, nullptr), rig::g.ctx->VSSetShader(rig::g.vs, nullptr, 0); }},
  };
  for (const Case& c : cases) {
    Build();
    c.set();
    s.Run();
    s.Expect(s.All(kUnsup) && s.R(1).lists[kLooseRuns] == 0 && s.Sig("unsupported") == kN && g_itemCalls == 4 * kN, c.what);
  }
  const Case broken[] = {
      {"terrain hold: an item that issues nothing is not captured", [] { g_issue = [](int, int) {}; }},
      {"terrain hold: an Apply without a draw is not captured", [] { g_issue = [](int, int) { thold::ApplyHook(g_pass, 0, nullptr, 0); }; }},
      {"terrain hold: two Applies with one draw are not captured", [] { g_issue = [](int, int) { thold::ApplyHook(g_pass, 0, nullptr, 0), Issue(); }; }},
      {"terrain hold: a draw without its Apply is not captured",
       [] { g_issue = [](int, int) { thold::DrawHook(rig::g_renderer.data(), 0, 0, 4, 2, 0, 0, 0); }; }},
      {"terrain hold: a constant buffer without memory is not captured", [] { P(g_cb->raw + 0x20, nullptr); }},
      {"terrain hold: a fault while reading ends in not captured", [] { P(g_ps + 0x58, reinterpret_cast<void*>(8)); }},
  };
  for (const Case& c : broken) {
    Build();
    c.set();
    s.Run();
    s.Expect(s.All(kNone) && s.R(1).lists[kLooseRuns] == 0 && g_itemCalls == 4 * kN, c.what);
  }
  Build();
  static int pred[2];
  P(g_items[5].item + 0x70, &pred[0]), P(g_items[5].item + 0x78, &pred[1]);
  P(g_items[6].item + 8, g_items[7].mat);
  s.Run();
  s.Expect(s.R(0).refused == 2 && s.R(1).refused == 2 && s.R(1).repeat == kN - 2 && s.R(1).items == kN && s.R(1).pairs == kN - 2,
           "terrain hold: an item with a predicate or another material is refused, and counted");
}

void RunsTest() {
  Sim s;
  Build();
  g_each = [](int v, int i) { g_cbv[2] = (v & 1) && i % 20 == 19 ? 1.0f : 0.0f; };
  s.Run();
  s.Expect(s.R(1).res[kDiffer] == 3 && s.R(1).res[kStrict] == kN - 3 && s.R(1).lists[kLooseRuns] == 0 && s.R(1).in[kLooseRuns] == 0,
           "terrain hold: 95 % equal with a difference every 20 items leaves no run");
  Build();
  g_draws[1].erase(g_draws[1].begin() + 31, g_draws[1].begin() + 34);
  s.Run();
  s.Expect(s.R(1).lists[kStrictRuns] == 2 && s.R(1).in[kStrictRuns] == kN - 3 && s.R(1).skip[kStrictRuns] == 0 && s.R(1).lists[kLooseRuns] == 1 &&
               s.R(1).in[kLooseRuns] == kN - 3 && s.R(1).skip[kLooseRuns] == 3,
           "terrain hold: three items left out: two runs, one only if recorded draws can be emptied");
  Build();
  g_draws[1].erase(g_draws[1].begin() + 20, g_draws[1].begin() + 29);
  s.Run();
  s.Expect(s.R(1).lists[kLooseRuns] == 1 && s.R(1).in[kLooseRuns] == kN - 29, "terrain hold: nine items left out end the run");
  Build();
  for (int i = 0; i + 1 < kN; i += 2) std::swap(g_draws[1][i], g_draws[1][i + 1]);
  s.Run();
  s.Expect(s.R(1).res[kStrict] == kN && s.R(1).lists[kLooseRuns] == 0, "terrain hold: another order: equal items, no run");
  // the items of the first view came in two calls: no run crosses from one to the other
  Build();
  for (int i = 0; i < 8; ++i) g_draws[0].push_back(kN + i), g_draws[1].push_back(kN + i);
  s.Warm(), s.Start(kShots), g_win = Window{};
  const std::vector<int> all = g_draws[0];
  g_draws[0].assign(all.begin(), all.begin() + 40), s.Calls({0});
  g_draws[0].assign(all.begin() + 40, all.end()), s.Calls({0, 1, 2, 3});
  s.End();
  s.Expect(s.R(0).calls == 2 && s.R(1).repeat == kN + 8 && s.R(1).lists[kLooseRuns] == 2 && s.R(1).in[kLooseRuns] == kN + 8,
           "terrain hold: a run ends where the earlier view's call ended");
  // the longest twelve lists of a call count
  Frame f;
  f.Begin(kShots);
  for (int v = 0; v < 2; ++v)
    for (int i = 0; i < 14 * 40; ++i) {
      if (v && i % 40 == 39) continue;
      Rec r;
      r.view = static_cast<uint8_t>(v), r.call = static_cast<uint32_t>(v + 1);
      if (v) r.ref[kPair] = i;
      f.rec.push_back(r);
    }
  std::vector<Run> out[kCls];
  Runs(f, kPair, 1, 0, [](size_t) { return true; }, out);
  Check(out[0].size() == kMaxRuns && out[0][0].n == 39, "terrain hold: at most twelve lists of a call");
  for (size_t i = 0; i < f.rec.size(); ++i) f.rec[i].cls = static_cast<uint8_t>((f.rec[i].view ? static_cast<size_t>(f.rec[i].ref[kPair]) : i) / 40 & 1);
  out[0].clear();
  for (Rec& r : f.rec) r.ref[kAny] = r.ref[kPair];
  Runs(f, kPair, 1, 0, [](size_t) { return true; }, out);
  Check(out[0].size() == 7 && out[1].size() == 7, "terrain hold: patches alone have the twelve lists for themselves");
  out[0].clear(), out[1].clear();
  Runs(f, kAny, 1, 0, [](size_t) { return true; }, out);
  Check(out[0].size() + out[1].size() == kMaxRuns && !out[1].empty(), "terrain hold: twelve lists of a call, both kinds of items together");
}

void Views() {
  Sim s;
  Build();
  g_draws[1].push_back(kN), g_draws[2].push_back(kN), g_draws[3].push_back(kN + 1), g_draws[0].push_back(3);
  s.Run();
  s.Expect(s.R(0).twice == 1 && s.R(0).taken == kN + 1 && s.R(1).fresh == 1 && s.R(1).taken == 0 && s.R(1, kAny).taken == 1 &&
               s.R(2, kAny).repeat == kN + 1 && s.R(3, kAny).fresh == 1 && s.R(3, kAny).taken == 0 && s.R(2).taken == kN + 1,
           "terrain hold: new items of a later view are taken where a view after it can look, never in the last");
  // twins: 3, 4 and 5 carry the same numbers (Germany ramp, 2026-12-15: 61 of 749 patches), and the right eye draws them the other way round: the
  // same objects, or copies of them told by a word DCS passes with the item, or by none
  const struct {
    const char* what;
    uint32_t entry;
    bool copies, alike;
  } twins[] = {{"terrain hold: twins are told by the item itself", 0, false, false},
               {"terrain hold: twins are told by their height range", 0x358, true, false},
               {"terrain hold: twins are told by the numbers of their entry", 0x378, true, false},
               {"terrain hold: twins are told by their place", 0x98 + 13 * 4, true, false},
               {"terrain hold: twins nothing tells apart, with the same commands: no harm", 0, true, true},
               {"terrain hold: twins nothing tells apart, with other commands: counted", 0, true, false}};
  for (const auto& t : twins) {
    Build();
    auto real = [](int i) { return i >= kN ? 3 + i - kN : i; };
    for (int i = 3; i < 6; ++i) {
      U(g_items[i].item + 0xa8, 0x1003u), P(g_items[i].item + 8, g_items[3].mat);
      memcpy(g_items[kN + i - 3].item, g_items[i].item, sizeof(g_items[i].item));
    }
    g_matOf = [&](int i) { return i >= kN || (i > 3 && i < 6) ? 3 : i; };
    g_entry = [&](int, int i) {
      if (t.entry) U(g_rc + t.entry, 0x3f9d0000u + static_cast<uint32_t>(real(i)));
    };
    g_each = [&](int, int i) {
      const int r = t.alike && real(i) > 3 && real(i) < 6 ? 3 : real(i);
      g_cbv[0] = 2.5f + static_cast<float>(r), g_drawArg = static_cast<uint64_t>(r);
    };
    for (int i = 0; i < 3; ++i) g_draws[1][5 - i] = t.copies ? kN + i : 3 + i;
    s.Run();
    const bool lost = t.copies && !t.entry;
    s.Expect(s.R(0).twice == 2 && s.R(1).twice == 2 && s.R(1).repeat == kN && s.R(1).tie == (lost ? 3u : 0u) && s.R(1).clash == (lost && !t.alike ? 3u : 0u) &&
                 (s.R(1).res[kStrict] == kN) == !(lost && !t.alike),
             t.what);
  }
  // the left eye draws 4; the right eye copies of 3 and 4 that nothing tells apart: one is paired, the other counts as a doubt, also with the same commands
  for (int alike = 0; alike < 2; ++alike) {
    Build();
    for (int i = 3; i < 5; ++i) U(g_items[i].item + 0xa8, 0x1003u), P(g_items[i].item + 8, g_items[3].mat), memcpy(g_items[kN + i - 3].item, g_items[i].item, sizeof(g_items[i].item));
    g_matOf = [](int i) { return i >= kN || i == 4 ? 3 : i; };
    g_each = [alike](int, int i) {
      const int r = i == kN || (alike && (i == 4 || i == kN + 1)) ? 3 : i == kN + 1 ? 4 : i;
      g_cbv[0] = 2.5f + static_cast<float>(r), g_drawArg = static_cast<uint64_t>(r);
    };
    g_draws[0].erase(g_draws[0].begin() + 3), g_draws[1][3] = kN, g_draws[1][4] = kN + 1;
    s.Run();
    s.Expect(s.R(1).fresh == 1 && s.R(1).tie == 1 && s.R(1).sTie == 1 && s.R(1).clash == 1, "terrain hold: a twin left over that fits as well as the paired one is a doubt");
  }
  // the left eye draws 3, 4 and 5, that nothing tells apart from the one copy the right eye draws; only 4 has other commands: no matter which is last
  Build();
  for (int i = 3; i < 6; ++i) U(g_items[i].item + 0xa8, 0x1003u), P(g_items[i].item + 8, g_items[3].mat);
  memcpy(g_items[kN].item, g_items[4].item, sizeof(g_items[4].item));
  g_matOf = [](int i) { return i == kN || (i > 3 && i < 6) ? 3 : i; };
  g_each = [](int, int i) {
    const int r = i == kN ? 4 : i == 5 ? 3 : i;
    g_cbv[0] = 2.5f + static_cast<float>(r), g_drawArg = static_cast<uint64_t>(r);
  };
  g_draws[1].erase(g_draws[1].begin() + 4, g_draws[1].begin() + 6), g_draws[1][3] = kN;
  s.Run();
  s.Expect(s.R(1).repeat == kN - 2 && s.R(1).tie == 1 && s.R(1).sTie == 1 && s.R(1).clash == 1, "terrain hold: every item it could as well be is compared, not the last alone");
  // the left eye draws 3; the right eye draws its twin 4 first, then 3: the twin does not take the partner of the right one
  auto two = [&](int a, int b) {  // a and b: one key, told apart by their height range
    U(g_items[b].item + 0xa8, 0x1000u + static_cast<uint32_t>(a)), P(g_items[b].item + 8, g_items[a].mat);
    g_matOf = [a, b](int i) { return i == b ? a : i; };
    g_entry = [](int, int i) { U(g_rc + 0x358, 0x3f9d0000u + static_cast<uint32_t>(i)); };
  };
  Build();
  two(3, 4);
  g_draws[0].erase(g_draws[0].begin() + 4), std::swap(g_draws[1][3], g_draws[1][4]);
  s.Run();
  s.Expect(s.R(0).twice == 0 && s.R(1).twice == 1 && s.R(1).fresh == 1 && s.R(1, kAny).taken == 1 && s.R(1).res[kStrict] == kN - 1 && s.R(1).clash == 0,
           "terrain hold: a new twin does not take the partner of another");
  // the right eye draws 3 and something that looks like neither 3 nor 4: 3 is taken by a better one, so it is 4, without a doubt
  Build();
  two(3, 4);
  memcpy(g_items[kN].item, g_items[4].item, sizeof(g_items[4].item));
  g_matOf = [](int i) { return i == 4 || i == kN ? 3 : i; };
  g_each = [](int, int i) { g_cbv[0] = static_cast<float>(i == kN ? 4 : i), g_drawArg = static_cast<uint64_t>(i == kN ? 4 : i); };
  g_draws[1][4] = kN;
  s.Run();
  s.Expect(s.R(1).twice == 1 && s.R(1).repeat == kN && s.R(1).tie == 0 && s.R(1).res[kStrict] == kN, "terrain hold: a partner a better twin has is no doubt");
  // the first views draw 3 alone, the left focus view 4 alone, the right one both: 4 goes with 4, whatever 4 went with before
  Build();
  two(3, 4);
  g_each = [](int, int i) { g_cbv[0] = static_cast<float>(i), g_drawArg = static_cast<uint64_t>(i); };
  for (int v = 0; v < 3; ++v) g_draws[v].erase(g_draws[v].begin() + (v < 2 ? 4 : 3));
  s.Run();
  s.Expect(s.R(3).twice == 1 && s.R(3).fresh == 1 && s.R(3).res[kStrict] == kN - 1 && s.R(3).clash == 0, "terrain hold: a pair of views is paired by itself");
  s.Expect(s.R(3, kAny).fresh == 0 && s.R(3, kAny).res[kDiffer] == 0 && s.R(2, kAny).taken == 1, "terrain hold: a wrong partner of an earlier view does not stick");
  // twins change places between the captured and the timed frame: timed only when all of them stood in the lists
  for (int cut = 0; cut < 2; ++cut) {
    Build();
    two(3, 10);
    if (cut) g_each = [](int v, int i) { g_cbv[2] = (v & 1) && i == 3 ? 1.2345f : 0.0f; };
    s.Run();
    for (int v = 0; v < kViews; ++v) std::swap(g_draws[v][3], g_draws[v][10]);
    const uint64_t in = s.R(1).in[kStrictRuns];
    s.Run(kTime);
    s.Expect(in == (cut ? kN - 4 : kN) && s.R(1).runN[kStrictRuns] == (cut ? kN - 5 : kN), "terrain hold: twins are timed all or not at all");
  }
  struct Case {
    const char* what;
    std::function<void(Sim&)> calls;
    Why why;
  };
  const Case cases[] = {{"terrain hold: a frame without the last view counts nothing", [](Sim& x) { x.Calls({0, 1, 2}); }, kMissing},
                        {"terrain hold: a frame without the first view counts nothing", [](Sim& x) { x.Calls({1, 2, 3}); }, kOrder},
                        {"terrain hold: views in another order count nothing", [](Sim& x) { x.Calls({0, 2, 1, 3}); }, kOrder},
                        {"terrain hold: a view that comes back after the next one counts nothing", [](Sim& x) { x.Calls({0, 1, 0, 2, 3}); }, kOrder},
                        {"terrain hold: a mission event inside a frame drops it", [](Sim& x) { x.Calls(), thold::NoteMission(); }, kMission}};
  for (const Case& c : cases) {
    Build();
    s.Warm(), s.Start(kShots), g_win = Window{};
    c.calls(s);
    s.End();
    s.Expect(s.w.bad[c.why] == 1 && s.w.kind[kShots] == 0 && s.R(0).items == 0 && s.R(1).pairs == 0 && s.w.sig[kPair][0][1].empty(), c.what);
  }
  // a call with items of both kinds
  Build();
  P(g_items[2].mat, &g_vtInst);
  Frame m;
  m.Begin(kTime), m.next = kViews;
  for (int i = 0; i < 6; ++i) {
    Rec r;
    r.view = 1, r.call = i < 4 ? 1u : 2u, r.cls = static_cast<uint8_t>(i & 1 && i < 4), r.ok = true;
    m.rec.push_back(r);
  }
  Window mw;
  Close(m, mw);
  Check(mw.row[kAny][0][1].calls == 2 && mw.row[kAny][1][1].calls == 1 && mw.row[kAny][0][1].mixed == 1 && mw.row[kAny][1][1].mixed == 1, "terrain hold: calls of both kinds are known, so that each is charged once");
  // a depth texture nobody knows
  Build();
  s.Warm();
  s.Start(kShots), g_win = Window{};
  g_texOf[3] = 5;
  s.Calls();
  s.End();
  s.Expect(s.w.bad[kMissing] == 1 && s.w.other == 1, "terrain hold: a view is known by its texture, not by its place");
  // two calls for a view: one view, its items counted on
  Build();
  s.Run(kShots, {0, 0, 1, 1, 2, 3});
  s.Expect(s.w.kind[kShots] == 1 && s.R(0).calls == 2 && s.R(0).twice == kN && s.R(1).repeat == 2 * kN && s.R(1).res[kStrict] == 2 * kN,
           "terrain hold: the second item with the same numbers is compared with the second");
  // more items than the table holds
  Build();
  Frame f;
  f.Begin(kTime);
  for (uint64_t i = 0; i <= Tab::kMax; ++i) {
    Rec r;
    Look(f, r, Mix(i)), f.rec.push_back(r);
  }
  f.next = kViews;
  Window w;
  Close(f, w);
  Check(w.bad[kFull] == 1 && w.row[0][0][0].items == 0, "terrain hold: a frame that does not fit counts nothing");
}

void Kinds() {
  Sim s;
  Build();
  s.Run(kTime);
  s.Expect(g_itemCalls == 4 * kN && s.R(0).firstN == kN && s.R(0).repN == 0 && s.R(1).repN == kN && s.R(1).repTicks > 0 && s.R(1).runN[kLooseRuns] == 0 &&
               s.R(1).lookN == 0 && s.R(1).pairs == 0 && s.R(1).repeat == kN,
           "terrain hold: time frames time DCS's call, first items and repeats apart");
  // the price of the items in runs is that of the items the captured frame found equal
  Build();
  s.Run(), s.Run(kTime);
  s.Expect(s.R(1).runN[kStrictRuns] == kN && s.R(1).runTicks[kStrictRuns] > 0 && s.R(1).runN[kLooseRuns] == kN, "terrain hold: after a captured frame the items in runs are timed apart");
  Build();
  g_each = [](int v, int i) { g_cbv[2] = (v & 1) && i >= 40 ? 1.2345f : 0.0f; };
  s.Run(), s.Run(kTime);
  s.Expect(s.R(1).runN[kStrictRuns] == 40 && s.R(1).repN == kN, "terrain hold: items that were not equal are no part of that price");
  g_each = [](int v, int) { g_cbv[2] = v & 1 ? 1.2345f + static_cast<float>(g_itemCalls) : 0.0f; };
  s.Run(), s.Run(kTime);
  const uint64_t stale = s.R(1).runN[kStrictRuns];
  Check(stale == 0, "terrain hold: a new captured frame replaces what the last one found");
  g_each = [](int v, int i) { g_cbv[2] = (v & 1) && i >= 40 ? 1.2345f : 0.0f; };
  s.Run();
  // one item gone in the timed frame, no run of 30 left there: what was in the captured lists is timed all the same
  g_each = {};
  g_draws[1].erase(g_draws[1].begin() + 20);
  s.Run(kTime);
  s.Expect(s.R(1).runN[kStrictRuns] == 39 && s.R(1).repN == kN - 1, "terrain hold: the items of the captured lists are timed, also where no run stands now");
  thold::NoteMission(), s.Run(kTime);
  s.Expect(s.R(1).runN[kStrictRuns] == 0, "terrain hold: a mission event forgets what was equal");
  // twelve runs of 40 captured, twelve of 39 beside them; in the timed frame the 40s are cut in the middle: no time of a 39 counts
  for (int cut = 0; cut < 2; ++cut) {
    ForgetGood();
    Window w;
    for (int kind : {kShots, kTime}) {
      Frame f;
      f.Begin(static_cast<Kind>(kind));
      f.next = kViews, f.shot.resize(1), f.shot[0].applies = f.shot[0].draws = 1;
      for (int v = 0; v < 2; ++v)
        for (int run = 0, at = 0; run < 24; ++run)
          for (int i = 0, n = run & 1 ? 39 : 40; i <= n; ++i, ++at) {
            const bool gap = i == n, moved = cut && kind == kTime && !(run & 1) && i == 20;
            Rec r;
            r.key = r.id = Mix(static_cast<uint64_t>(at) + (moved ? 100000 : 0)), r.view = static_cast<uint8_t>(v), r.call = static_cast<uint32_t>(v + 1), r.ok = true;
            f.count.Add(InView(r.key, v), 0);
            if (v && !gap) r.ref[kPair] = r.ref[kAny] = at;
            r.shot = kind == kShots ? 0 : -1, r.timed = kind == kTime, r.ticks = run & 1 ? 1000 : 10;
            f.rec.push_back(r);
          }
      Close(f, w);
    }
    const Row& r = w.row[kPair][0][1];
    const uint64_t n = cut ? 12 * 39 : 12 * 40;
    Check(r.in[kStrictRuns] == 12 * 40 && r.runN[kStrictRuns] == n && r.runTicks[kStrictRuns] == 10 * n, "terrain hold: only the items of the captured lists give the price");
  }
  Build();
  s.Run(kKeys);
  s.Expect(g_itemCalls == 4 * kN && s.R(0).lookN == kN && s.R(0).lookTicks > 0 && s.R(1).lookN == kN && s.R(1).repN == 0 && s.R(0).taken == kN,
           "terrain hold: keys frames time the lookup, of the items that are put in too");
  Build();
  s.Run(kIdle);
  s.Expect(g_itemCalls == 4 * kN && s.w.kind[kIdle] == 1 && s.R(0).items == 0, "terrain hold: an idle frame passes on");
  Build();
  g_spike = 0;
  s.Run(kTime);
  s.Expect(s.w.spikes == 4 * kN && s.R(1).repN == 0 && s.R(1).items == kN, "terrain hold: an interrupted interval is not a time, the item still counts");
  Build();
  tslots::g_want = tslots::WantOf(false, 16, true);
  s.Run(kIdle);
  tslots::g_want = 0;
  s.Expect(s.w.prefetch == 1, "terrain hold: a frame with the terrain prefetch or its timer on is counted");
  Schedule p;
  std::string a, b;
  for (int i = 0; i < 64; ++i) a += static_cast<char>('0' + p.Next(64));
  Check(a == std::string(32, '0') + static_cast<char>('0' + kShots) + std::string(31, '0'), "terrain hold: the first period captures one frame and times none");
  a.clear();
  for (int round = 0; round < 2; ++round) {
    int n[kKinds] = {};
    for (int i = 0; i < 64; ++i) {
      const Kind k = p.Next(64);
      ++n[k], (round ? b : a) += static_cast<char>('0' + k);
    }
    Check(n[kShots] == 1 && n[kTime] == 8 && n[kKeys] == 8 && n[kIdle] == 47, "terrain hold: each period holds the same number of frames of a kind");
  }
  Check(a != b, "terrain hold: their order changes");
  g_rdTicks = 0;
  const double wrap = WrapTicks();
  Check(wrap >= 0 && wrap < 1000, "terrain hold: the price of a hook in a timed item is measured");
}

void Guards() {
  Sim s;
  // the context: from the renderer of a draw, once, on the render thread only, let go when the hooks are out
  Build();
  auto refs = [] { return rig::g.ctx->AddRef(), rig::g.ctx->Release(); };
  const ULONG before = refs();
  g_on = false;
  thold::DrawHook(rig::g_renderer.data(), 0, 0, 4, 2, 0, 0, 0);
  const bool offNone = !g_ctx.load();
  g_on = true;
  std::thread([] { thold::DrawHook(rig::g_renderer.data(), 0, 0, 4, 2, 0, 0, 0); }).join();
  const bool otherNone = !g_ctx.load();
  thold::DrawHook(rig::g_renderer.data(), 0, 0, 4, 2, 0, 0, 0), thold::DrawHook(rig::g_renderer.data(), 0, 0, 4, 2, 0, 0, 0);
  const bool one = g_ctx.load() == rig::g.ctx && refs() == before + 1;
  uint32_t wd = 0;
  rig::g.ctx->OMSetRenderTargets(0, nullptr, nullptr);
  const bool noDepth = !DepthNow(&wd);
  ResetAll();
  Check(offNone && otherNone && one && noDepth && !g_ctx.load() && refs() == before, "terrain hold: the context comes from DCS's own draw, one reference, given back");
  // nothing of an earlier frame is read when it is judged: the buffer's memory is gone by then
  Build();
  void* page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  P(g_cb->raw + 0x20, page);
  s.Warm(), s.Start(kShots), g_win = Window{};
  s.Calls();
  VirtualFree(page, 0, MEM_RELEASE);
  s.End();
  s.Expect(s.All(kStrict), "terrain hold: a frame is judged from its own copies only");
  // another thread inside DCS's call of ours
  Build();
  s.Warm(), s.Start(kShots), g_win = Window{};
  g_each = [](int v, int i) {
    if (v == 0 && i == 3) std::thread([] { tslots::ItemHook<0>(g_items[9].mat, g_items[9].item, g_rc, nullptr); }).join();
  };
  s.Calls();
  s.End();
  s.Expect(s.R(0).items == kN && g_itemCalls == 4 * kN + 1, "terrain hold: an item call of another thread only passes on");
  g_each = {};
  s.Start(kShots);
  std::thread([&] { s.Calls({0}); }).join();
  Check(g_itemCalls == 5 * kN + 1 && g_f.rec.empty() && g_nf == 0 && g_inHook.load() == 0, "terrain hold: a terrain call of another thread only passes on");
  // switched off inside a call
  Build();
  s.Warm(), s.Start(kShots), g_win = Window{};
  g_each = [](int v, int i) {
    if (v == 1 && i == 10) g_on = false;
  };
  s.Calls();
  const size_t kept = g_f.rec.size();
  g_on = true;
  s.End();
  s.Expect(g_itemCalls == 4 * kN && kept == kN + 11 && s.w.bad[kLeft] == 1 && s.R(0).items == 0, "terrain hold: switched off inside a call: nothing more is read, the frame counts nothing");
  // the same while DCS's own timed call runs: the item is not read afterwards
  Build();
  g_each = {};
  s.Warm(), s.Start(kTime), g_win = Window{};
  g_each = [](int v, int i) {
    if (v == 1 && i == 10) g_on = false;
  };
  s.Calls();
  const size_t timed = g_f.rec.size();
  g_on = true;
  s.End();
  s.Expect(g_itemCalls == 4 * kN && timed == kN + 10 && s.w.bad[kLeft] == 1, "terrain hold: switched off during DCS's timed call: that item is not read any more");
  // another part takes a slot of ours: seen, and not given back over it
  Build();
  static void* six[6];
  for (int i = 0; i < 3; ++i) tslots::g_slots[i].slot = &six[i], six[i] = tslots::kHooks[i];
  for (int i = 0; i < 3; ++i) g_hooked[i].slot = &six[3 + i], g_hooked[i].fn = reinterpret_cast<void*>(&FakeApply), six[3 + i] = g_hookIn[i] = reinterpret_cast<void*>(&thold::ApplyHook);
  g_nHooked = 3;
  const bool held = thold::Held();
  six[1] = reinterpret_cast<void*>(&FakeItem);
  const bool lost1 = !thold::Held();
  six[1] = tslots::kHooks[1], six[4] = reinterpret_cast<void*>(&FakeItem);
  g_t.in = true;
  Keys run;
  run.on = true;
  thold::Tick(run, true, 1e9);
  Check(held && lost1 && !g_t.in && !g_on.load() && six[4] == reinterpret_cast<void*>(&FakeItem) && six[3] == reinterpret_cast<void*>(&FakeApply) && six[5] == six[3] &&
            g_nHooked == 0 && !tslots::Installed(),
        "terrain hold: a slot taken by another part ends the census and stays theirs");
  for (int i = 0; i < 3; ++i) g_hooked[i] = slotres::Slot{};
  // leaving waits for a hook that is in, not for ever, and nothing is reset or installed before it left
  Build();
  g_inHook = 1;
  const ULONGLONG t0 = GetTickCount64();
  const bool left = thold::Leave(20);
  Check(!left && GetTickCount64() - t0 < 5000 && !g_on.load(), "terrain hold: leaving waits for a hook that is in, not for ever");
  g_t.in = true, g_seq = 77;
  thold::Shutdown();
  Check(g_t.in && g_t.leaving && g_seq == 77, "terrain hold: closing down with a hook in keeps what it uses");
  g_inHook = 0;
  thold::Tick(Keys{}, true, 1e9);
  Check(!g_t.in && g_seq == 0, "terrain hold: and lets go once it has left");
  // the same with the shared terrain hook: a call still inside it
  Build();
  static void* slot = nullptr;
  tslots::g_slots[0].slot = &slot, tslots::g_inHook = 1;
  g_t.in = true, g_seq = 78;
  thold::Shutdown();
  Check(g_t.in && g_t.leaving && g_seq == 78 && !tslots::g_obs.load() && tslots::Installed(), "terrain hold: a call inside the shared terrain hook: not left yet, nothing is reset");
  tslots::Unhook();  // as tslots::Tick does when the prefetch key goes to 0
  Check(!thold::Leave(1), "terrain hold: hooks out but a call still in: not left yet");
  tslots::g_inHook = 0;
  thold::Tick(Keys{}, true, 1e9);
  Check(!g_t.in && g_seq == 0 && !tslots::Installed(), "terrain hold: and the shared hook goes out with its last user");
  // DCS closes: from then on every hook passes on, and no key brings it back
  Build();
  s.Warm(), s.Start(kShots);
  thold::Quiesce();
  s.Calls();
  thold::OnFrame(0);
  Keys on;
  on.on = true;
  thold::Tick(on, true, 1e9);
  Check(g_itemCalls == 4 * kN && g_f.rec.empty() && !g_t.in && !g_on.load() && g_inHook.load() == 0, "terrain hold: after the closing signal the hooks only pass on");
  g_exit = false;
}

void Text() {
  Window w;
  w.frames = 64, w.kind[kShots] = 1, w.bad[kOrder] = 2;
  w.row[kPair][0][1].repN = 10, w.row[kPair][0][1].repTicks = 8000;
  w.sig[kPair][0][1]["same"] = 5;
  const std::vector<std::string> l = Lines(w, 10, 4, true, 1000, 0.002);
  for (size_t i = 0; i < 6; ++i) printf("   %s\n", l[i].c_str());
  Check(l.size() == 1 + 2 * 2 * 4 * 2 + 1 + 1 && l[0].rfind("terrain hold: block=4 sec=10.0 last=1 frames=64", 0) == 0 &&
            l[0].find("dropped=2 why=0/2/0/0/0") != std::string::npos && l[3].find("mode=pair fam=patch view=1") != std::string::npos &&
            l[3].find("rep_n=10 rep_us=0.8000") != std::string::npos && l[5].find("n=5 sig=same") != std::string::npos &&
            l.back() == "terrain hold end: block=4 lines=" + std::to_string(l.size()),
        "terrain hold: every row is printed, also an empty one, and the window names its number of lines");
}

void Off() {
  const uint32_t users = dpass::g_users.load();
  thold::Tick(Keys{}, true, 1e9);
  Check(!Wanted() && g_nHooked == 0 && !g_on.load() && dpass::g_users.load() == users, "terrain hold: On=0 (the default) installs nothing");
  // the archived parts that can skip DCS's call or hook targets nobody verified
  Check(!DCSQV_DEV_TERRAIN_REC && !trec::Install() && !tcen::Install(), "terrain recorder and binder census: never installed in this build");
}

void Installed() {
  HMODULE etg = dcsinstall::LoadBinary(L"edterrainGraphics41.dll"), dx = dcsinstall::LoadBinary(L"dx11backend.dll");
  if (!etg || !dx) {
    QvSkip("terrain hold: no DCS install, the resolver not tested on it\n");
    return;
  }
  Slots s;
  Env e;
  std::string why;
  auto resolveIt = [&] {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    s = Slots{};
    why = ResolveIn(resolve::payload::Get(), reinterpret_cast<uint8_t*>(etg), reinterpret_cast<uint8_t*>(dx), &s, &e);
  };
  resolveIt();
  Check(why.empty(), "terrain hold: six slots found by content on the installed DCS");
  if (!why.empty()) {
    printf("   %s\n", why.c_str());
    return;
  }
  for (const slotres::Slot& x : {s.item[0], s.item[1], s.item[2], s.ind, s.apply, s.draw}) {
    DWORD old = 0;
    void* was = *x.slot;
    if (!VirtualProtect(x.slot, 8, PAGE_READWRITE, &old)) continue;
    *x.slot = reinterpret_cast<void*>(&FakeItem);
    resolveIt();
    *x.slot = was;
    VirtualProtect(x.slot, 8, old, &old);
    Check(!why.empty(), "terrain hold: a slot with another function in it: not installed");
  }
  // another hook came in between the check and the write: refused, and that hook is what goes back
  DWORD old = 0;
  if (VirtualProtect(s.apply.slot, 8, PAGE_READWRITE, &old)) {
    *s.apply.slot = reinterpret_cast<void*>(&FakeItem);
    const bool took = HookOneSlot(s.apply, reinterpret_cast<void*>(&thold::ApplyHook));
    const bool in = *s.apply.slot == reinterpret_cast<void*>(&thold::ApplyHook);
    thold::Unhook();
    Check(!took && in && *s.apply.slot == reinterpret_cast<void*>(&FakeItem) && g_nHooked == 0, "terrain hold: a slot gets back what was taken out of it");
    *s.apply.slot = s.apply.fn;
    g_exit = true;
    Check(!HookOneSlot(s.apply, reinterpret_cast<void*>(&thold::ApplyHook)) && *s.apply.slot == s.apply.fn, "terrain hold: no slot is written once DCS closes");
    g_exit = false;
    VirtualProtect(s.apply.slot, 8, old, &old);
  }
  if (VirtualProtect(s.item[1].slot, 8, PAGE_READWRITE, &old)) {
    *s.item[1].slot = reinterpret_cast<void*>(&FakeItem);
    const bool took = tslots::Take(1, s.item[1]), in = *s.item[1].slot == tslots::kHooks[1];
    tslots::Unhook();
    Check(!took && in && *s.item[1].slot == reinterpret_cast<void*>(&FakeItem), "terrain slots: the shared hook gives back what was taken out of a slot");
    *s.item[1].slot = s.item[1].fn;
    VirtualProtect(s.item[1].slot, 8, old, &old);
  }
  // an install that fails half way while DCS is inside the shared hook
  const DWORD rt = dpass::g_rt.load();
  dpass::g_rt = GetCurrentThreadId(), tslots::g_inHook = 1;
  g_hookOne = [](const slotres::Slot& x, void* h) { return g_nHooked == 0 && HookOneSlot(x, h); };
  const std::string failed = Install(3e9);
  const bool known = g_t.in && g_t.leaving && Wanted() && tslots::Installed() && !tslots::g_obs.load() && *s.apply.slot == s.apply.fn;
  Keys on;
  on.on = true;
  thold::Tick(on, true, 3e9);
  const bool waits = g_t.in && g_t.leaving;
  tslots::g_inHook = 0, g_hookOne = &HookOneSlot;
  thold::Tick(on, true, 3e9);
  bool clean = true;
  for (int i = 0; i < 3; ++i) clean = clean && *s.item[i].slot == s.item[i].fn;
  Check(!failed.empty() && known && waits && !g_t.in && g_t.retry && clean && !tslots::Installed(), "terrain hold: an install that failed while a call was inside is taken out by the next tick");
  g_t = TickState{};
  ResetAll();
  dpass::g_rt = rt;
}

void Run() {
  Off();
  Text();
  if (!rig::Create()) {
    rig::Destroy();
    QvSkip("terrain hold: WARP device not available\n");
  } else {
    const DWORD rt = dpass::g_rt.load();
    dpass::g_rt = GetCurrentThreadId();
    g_depthNow = &Depth;
    tslots::g_want = 0;
    tslots::g_terrOrig = &FakeTerr, tslots::g_matOrig[0] = tslots::g_matOrig[1] = &FakeItem, g_applyOrig = &FakeApply, g_drawOrig = g_indOrig = &FakeDraw;
    Equal();
    Different();
    Refused();
    RunsTest();
    Views();
    Kinds();
    Guards();
    g_on = false;
    ResetAll();
    g_depthNow = &DepthNow;
    tslots::g_obs = nullptr, tslots::g_terrOrig = nullptr, tslots::g_matOrig[0] = tslots::g_matOrig[1] = nullptr;
    dpass::g_rt = rt;
    rig::Destroy();
  }
  Installed();
}

}  // namespace tholdtest
