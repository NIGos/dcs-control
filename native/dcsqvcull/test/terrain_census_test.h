// Terrain binder census (terrain_census.h; measure only):
// - keys off: nothing installed, nothing on;
// - the analysis on hand-built samples: one draw per verdict (identical, view only, texture swap, needs binder logic
//   for an item register changed between frames and for a view-mixed register, unmatched), frame pairs only when
//   consecutive, register classes per constant buffer;
// - the hooks' bodies on fake DCS objects: a binder's FX writes attributed to its class by (constant buffer,
//   register) and resource variable, writes outside a binder to "material code", nothing noted outside terrain or
//   off the render thread; a sampled Apply captured (CB bytes interned once, SRVs, stage markers) through the
//   fx_apply_count.h layout;
// - DCS's own MetaShaderImpl2::setupParams (metaShader.dll of the install, loaded without its imports) on a fake
//   7-binder map: it calls the binders through our binder hook in exactly the order our map walk returns, with the
//   right sub-items, and the writes they make land on their classes.
#pragma once

namespace tcentest {

using namespace tcen;

void ResetAll() {
  g_on = false;
  g_sampling = false;
  ResetData();
  t_depth = 0;
  t_binder = -1;
  t_impl = t_item = nullptr;
  t_apply = 0;
  t_sample = false;
}

void OffTests() {
  const int s0 = g_state.load();
  Keys k;  // On = 0
  Tick(k, 1e9);
  Check(g_state.load() == s0 && !g_on.load() && !g_hTerr.on && !g_hApply.on && !g_hSetup.on,
        "terrain census: On=0: nothing installed, nothing on");
}

// ---------------------------------------------------------------------------
// Analysis on hand-built samples
// ---------------------------------------------------------------------------
struct CbIn {
  void* fx;
  std::vector<uint8_t> bytes;
};
std::vector<uint8_t> Regs(std::initializer_list<uint32_t> v) {  // one dword per 16-byte register
  std::vector<uint8_t> b(v.size() * 16, 0);
  size_t i = 0;
  for (uint32_t x : v) memcpy(&b[16 * i++], &x, 4);
  return b;
}
void Add(Store& S, Frame& F, int view, void* impl, void* item, std::vector<CbIn> cbs, std::vector<void*> srvs,
         uint64_t state = 7) {
  Draw d;
  d.shading = 0;
  d.view = static_cast<uint8_t>(view);
  d.apply = 0;
  d.impl = impl;
  d.item = item;
  d.state = state;
  d.srvOff = static_cast<uint32_t>(F.srvs.size());
  for (void* s : srvs) F.srvs.push_back(s);
  d.srvN = static_cast<uint32_t>(srvs.size());
  d.cbOff = static_cast<uint32_t>(F.cbs.size());
  for (auto& c : cbs) F.cbs.push_back({c.fx, S.Intern(c.bytes.data(), static_cast<uint32_t>(c.bytes.size()))});
  d.cbN = static_cast<uint32_t>(cbs.size());
  F.draws.push_back(d);
}

void AnalyzeTests() {
  int cbV, cbI;  // identities only
  void* fxV = &cbV;
  void* fxI = &cbI;
  int impl, i1, i2, i3, i4, sA, sB, sC, sD;
  void* X = &impl;
  void *I1 = &i1, *I2 = &i2, *I3 = &i3, *I4 = &i4;
  Store S;
  S.frames.resize(3);
  S.frames[0].index = 10;
  S.frames[1].index = 11;
  S.frames[2].index = 20;
  // frame 10: view 0 = I1 I2 I3, view 1 = I1 I2 I4. cbV reg0 = per view, reg1 constant; cbI reg0 / reg1 per item.
  {
    Frame& F = S.frames[0];
    Add(S, F, 0, X, I1, {{fxV, Regs({100, 5})}, {fxI, Regs({1, 11})}}, {&sA});
    Add(S, F, 0, X, I2, {{fxV, Regs({100, 5})}, {fxI, Regs({2, 12})}}, {&sB});
    Add(S, F, 0, X, I3, {{fxV, Regs({100, 5})}, {fxI, Regs({3, 13})}}, {&sC});
    Add(S, F, 1, X, I1, {{fxV, Regs({200, 5})}, {fxI, Regs({9, 11})}}, {&sA});  // reg0 of the item differs by view
    Add(S, F, 1, X, I2, {{fxV, Regs({200, 5})}, {fxI, Regs({2, 12})}}, {&sB});
    Add(S, F, 1, X, I4, {{fxV, Regs({200, 5})}, {fxI, Regs({4, 14})}}, {&sC});
  }
  // frame 11: the view register moves (uniformly), I2's reg1 changes, I3's texture changes, I4 gone
  {
    Frame& F = S.frames[1];
    Add(S, F, 0, X, I1, {{fxV, Regs({101, 5})}, {fxI, Regs({1, 11})}}, {&sA});
    Add(S, F, 0, X, I2, {{fxV, Regs({101, 5})}, {fxI, Regs({2, 99})}}, {&sB});
    Add(S, F, 0, X, I3, {{fxV, Regs({101, 5})}, {fxI, Regs({3, 13})}}, {&sD});
    Add(S, F, 1, X, I1, {{fxV, Regs({201, 5})}, {fxI, Regs({9, 11})}}, {&sA});
    Add(S, F, 1, X, I2, {{fxV, Regs({201, 5})}, {fxI, Regs({2, 99})}}, {&sB});
  }
  Add(S, S.frames[2], 0, X, I1, {{fxV, Regs({300, 5})}, {fxI, Regs({1, 11})}}, {&sA});  // not consecutive: no pair
  Result R;
  Analyze(S, R);
  const ShadingResult& G = R.shading[0];
  Check(R.pairs == 1 && G.draws == 6 && G.frames == 1, "terrain census: only consecutive frames pair (10-11, not 11-20)");
  Check(G.v[kIdentical] == 0 && G.v[kViewOnly] == 1 && G.v[kTexSwap] == 1 && G.v[kLogic] == 3 && G.v[kUnmatched] == 1,
        "terrain census: verdicts: view only 1 (I1 v0), texture swap 1 (I3), binder logic 3 (I2 x2, I1 v1), unmatched 1");
  Check(G.why[kWhyItemFrame] == 2 && G.why[kWhyViewMixed] == 1 && G.why[kWhyState] == 0,
        "terrain census: logic reasons: item register changed between frames 2, view-mixed 1");
  Check(G.multiView == 2, "terrain census: items seen in another view of the frame: I1 and I2 in view 1");
  const CbClass& V = G.cbs.at(fxV);
  const CbClass& I = G.cbs.at(fxI);
  Check(V.itemVar.size() == 2 && !V.itemVar[0] && !V.itemVar[1] && V.viewVar[0] && !V.viewVar[1] && !V.mixed[0],
        "terrain census: the view buffer: register 0 view-wide, register 1 constant, nothing mixed");
  Check(I.itemVar[0] && I.itemVar[1] && I.mixed[0] && I.mixed[1] && !I.viewVar[0],
        "terrain census: the item buffer: both registers item-varying, reg0 view-mixed, reg1 changed per frame");
  // a state change alone
  {
    Store T;
    T.frames.resize(2);
    T.frames[0].index = 1, T.frames[1].index = 2;
    Add(T, T.frames[0], 0, X, I1, {{fxV, Regs({1})}}, {}, 7);
    Add(T, T.frames[1], 0, X, I1, {{fxV, Regs({1})}}, {}, 8);
    Add(T, T.frames[0], 0, X, I2, {{fxV, Regs({1})}}, {}, 7);
    Add(T, T.frames[1], 0, X, I2, {{fxV, Regs({1})}}, {}, 7);
    Result Q;
    Analyze(T, Q);
    Check(Q.shading[0].v[kLogic] == 1 && Q.shading[0].why[kWhyState] == 1 && Q.shading[0].v[kIdentical] == 1,
          "terrain census: a shader/state change is binder logic; an unchanged draw is identical");
  }
  // interning: the same bytes once
  {
    Store T;
    auto a = Regs({1, 2, 3});
    const uint32_t x = T.Intern(a.data(), 48), y = T.Intern(a.data(), 48);
    auto b = Regs({1, 2, 4});
    const uint32_t z = T.Intern(b.data(), 48);
    Check(x == y && z != x && T.arena.size() == 96, "terrain census: CB bytes interned once per content");
  }
}

// ---------------------------------------------------------------------------
// Fake DCS objects
// ---------------------------------------------------------------------------
struct FakeCb {  // SConstantBuffer
  uint8_t raw[0x60] = {};
  std::vector<uint8_t> backing;
  explicit FakeCb(uint32_t size) : backing(size, 0) {
    uint8_t* b = backing.data();
    memcpy(raw + 0x20, &b, 8);
    memcpy(raw + 0x28, &size, 4);
  }
};
struct FakeVar {  // FX variable: +8 data, +0x48 constant buffer (numeric) or null (resource)
  uint8_t raw[0x50] = {};
  void* slot = nullptr;
  void Numeric(FakeCb& cb, uint32_t off) {
    uint8_t* d = cb.backing.data() + off;
    memcpy(raw + 8, &d, 8);
    uint8_t* c = cb.raw;
    memcpy(raw + 0x48, &c, 8);
  }
  void Resource() {
    void** s = &slot;
    memcpy(raw + 8, &s, 8);
  }
};
struct FakeShader {  // DX11Shader: +0xc8 handle table (0x50 per handle, variable at +0x40)
  uint8_t raw[0xd0] = {};
  std::vector<uint8_t> table;
  explicit FakeShader(int handles) : table(handles * 0x50, 0) {
    uint8_t* t = table.data();
    memcpy(raw + 0xc8, &t, 8);
  }
  void Bind(int h, FakeVar& v) {
    uint8_t* p = v.raw;
    memcpy(table.data() + h * 0x50 + 0x40, &p, 8);
  }
};
uint64_t __fastcall FakeSet(void*, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) { return 0; }
uint64_t __fastcall FakeApply(uint8_t*, uint64_t, void*, uint64_t) { return 0; }

// fake binders: each writes handle (its index) through slot 11 and records its call
FakeShader* g_fs = nullptr;
std::vector<std::pair<int, void*>> g_calls;  // (binder index, render sub-item)
struct FakeBinder {
  void** vt;
  int index;
};
uint64_t __fastcall FakeBind(void* b, void* shader, void* sub, void* rsub, void* ctx) {
  (void)shader, (void)sub, (void)ctx;
  auto* fb = static_cast<FakeBinder*>(b);
  g_calls.push_back({fb->index, rsub});
  if (g_fs) SetHook<11>(g_fs->raw, static_cast<uint64_t>(fb->index), 0, 0, 0, 0);
  return 1;
}

void HookBodyTests() {
  ResetAll();
  g_rt = GetCurrentThreadId();
  g_on = true;
  FakeCb cb(256);
  FakeVar num[4], res;
  for (int i = 0; i < 4; ++i) num[i].Numeric(cb, 16u * i + (i == 3 ? 4 : 0));  // reg 3 written at byte 4 of it
  res.Resource();
  FakeShader sh(8);
  for (int i = 0; i < 4; ++i) sh.Bind(i, num[i]);
  sh.Bind(5, res);
  g_setOrig[11] = reinterpret_cast<void*>(&FakeSet);
  g_setOrig[kSetFloat] = reinterpret_cast<void*>(&FakeSet);
  // outside terrain: nothing noted
  SetHook<11>(sh.raw, 0, 0, 0, 0, 0);
  Check(g_tot.setterNotes == 0 && g_regOwner.empty(), "terrain census: a setter outside terrain is not noted");
  // inside, no binder: material code
  t_depth = 1;
  SetHook<11>(sh.raw, 3, 0, 0, 0, 0);
  auto own = [&](uint32_t reg) {
    auto it = g_regOwner.find(RegKey(cb.raw, reg));
    return it == g_regOwner.end() ? 0ull : it->second;
  };
  Check(own(3) == (1ull << kMaterialBit), "terrain census: a write outside any binder belongs to material code (reg 3)");
  // inside a binder class
  static void* vtA[8] = {};
  static void* vtB[8] = {};
  const int a = ClassOf(vtA + 1, true), b = ClassOf(vtB + 1, true);
  Check(a >= 0 && b == a + 1 && ClassOf(vtA + 1, true) == a, "terrain census: binder classes by vtable, added once");
  t_binder = a;
  SetHook<11>(sh.raw, 1, 0, 0, 0, 0);
  SetFloatHook(sh.raw, 5, 1.0f);
  t_binder = b;
  SetHook<11>(sh.raw, 2, 0, 0, 0, 0);
  t_binder = -1;
  Check(own(1) == (1ull << a) && own(2) == (1ull << b) && g_cls[a].numWrites == 1 && g_cls[a].resWrites == 1 &&
            g_resOwner.at(res.raw) == (1ull << a),
        "terrain census: binder writes land on (cb, register) and resource variable, per class");
  SetHook<11>(sh.raw, 7, 0, 0, 0, 0);  // no variable bound
  Check(g_tot.setterUnresolved == 1, "terrain census: a handle without a variable counts as unresolved");
  // a resource variable whose +0x48 is not a constant buffer (live 2026-12-06: TerrainNoiseBinder's): classified once
  {
    FakeVar bad;
    bad.Resource();
    void* junk = reinterpret_cast<void*>(0x10);
    memcpy(bad.raw + 0x48, &junk, 8);
    sh.Bind(6, bad);
    const uint64_t c0 = g_tot.varsClassified;
    t_binder = a;
    for (int i = 0; i < 50; ++i) SetHook<11>(sh.raw, 6, 0, 0, 0, 0);
    t_binder = -1;
    Check(g_tot.varsClassified == c0 + 1 && g_resOwner.at(bad.raw) == (1ull << a),
          "terrain census: a variable with a bad +0x48 is classified once (one fault at most), then a resource");
  }
  // off the render thread: not noted
  {
    const uint64_t n0 = g_tot.setterNotes;
    std::thread th([&] {
      t_depth = 1;
      SetHook<11>(sh.raw, 0, 0, 0, 0, 0);
    });
    th.join();
    Check(g_tot.setterNotes == n0, "terrain census: another thread's setter is not noted");
  }
  // a sampled Apply through the fx_apply_count.h layout: VS with two CBs, PS with two SRVs
  {
    FakeCb c1(32), c2(48);
    c1.backing[0] = 0x11, c2.backing[17] = 0x22;
    void* fxArr[2] = {c1.raw, c2.raw};
    void* boundCb[2] = {&c1, &c2};
    int s1, s2;
    void* srvArr[2] = {&s1, &s2};
    uint8_t cbDep[0x20] = {}, srvDep[0x20] = {};
    const uint32_t two = 2;
    memcpy(cbDep + 4, &two, 4);
    void** pf = fxArr;
    void** pb = boundCb;
    memcpy(cbDep + 8, &pf, 8);
    memcpy(cbDep + 0x10, &pb, 8);
    memcpy(srvDep + 4, &two, 4);
    void** ps = srvArr;
    memcpy(srvDep + 0x10, &ps, 8);
    uint8_t vs[0x80] = {}, psb[0x80] = {}, pass[0x100] = {};
    int vsObj, psObj;
    void* v = &vsObj;
    void* p = &psObj;
    memcpy(vs + 0x18, &v, 8);
    memcpy(psb + 0x18, &p, 8);
    const uint32_t one = 1;
    memcpy(vs + 0x20, &one, 4);
    uint8_t* d = cbDep;
    memcpy(vs + 0x28, &d, 8);
    memcpy(psb + 0x50, &one, 4);
    d = srvDep;
    memcpy(psb + 0x58, &d, 8);
    uint8_t* bv = vs;
    uint8_t* bp = psb;
    memcpy(pass + 0xc0, &bv, 8);
    memcpy(pass + 0xc8, &bp, 8);
    g_applyOrig = &FakeApply;
    int impl, item;
    t_impl = &impl, t_item = &item, t_shading = 0, t_view = 2, t_frame = 77, t_sample = true, t_apply = 0;
    ApplyHook(pass, 0, nullptr, 0);
    ApplyHook(pass, 0, nullptr, 0);
    const Store& S = g_store;
    bool ok = S.frames.size() == 1 && S.frames[0].index == 77 && S.frames[0].draws.size() == 2;
    if (ok) {
      const Frame& F = S.frames[0];
      const Draw& d0 = F.draws[0];
      const Draw& d1 = F.draws[1];
      ok = d0.cbN == 2 && d0.view == 2 && d0.apply == 0 && d1.apply == 1 && d0.impl == &impl &&
           F.cbs[0].fxcb == c1.raw && F.cbs[1].fxcb == c2.raw && S.Size(F.cbs[0].blob) == 32 &&
           S.Size(F.cbs[1].blob) == 48 && S.Bytes(F.cbs[0].blob)[0] == 0x11 && S.Bytes(F.cbs[1].blob)[17] == 0x22 &&
           F.cbs[2].blob == F.cbs[0].blob && S.blobs.size() == 2 && d0.srvN == 4 && F.srvs[d0.srvOff + 2] == &s1 &&
           F.srvs[d0.srvOff + 3] == &s2 && d0.state == d1.state && g_tot.applies[0] == 2;
    }
    Check(ok, "terrain census: a sampled Apply: state, stage markers, SRVs, CB bytes after Apply (interned once)");
    c2.raw[0x5c] = 0x80;  // user-managed: DCS binds its own buffer, the backing is not compared
    ApplyHook(pass, 0, nullptr, 0);
    {
      const Frame& F = g_store.frames[0];
      const Draw& d2 = F.draws[2];
      Check(F.cbs[d2.cbOff].blob == F.cbs[0].blob && F.cbs[d2.cbOff + 1].blob == UINT32_MAX &&
                g_tot.userCbRefs == 1 && g_tot.cbRefs == 6,
            "terrain census: a user-managed constant buffer is captured without bytes (not compared)");
    }
    t_sample = false;
    ApplyHook(pass, 0, nullptr, 0);
    Check(g_store.frames[0].draws.size() == 3 && g_tot.applies[0] == 4,
          "terrain census: an Apply of a frame not sampled is counted, not captured");
  }
  t_depth = 0;
  ResetAll();
}

// ---------------------------------------------------------------------------
// DCS's own setupParams on a fake binder map
// ---------------------------------------------------------------------------
struct Node {  // MSVC std::_Tree_node: _Left, _Parent, _Right, _Color, _Isnil, value (binder at +0x40, sub at +0x48)
  uint8_t raw[0x50] = {};
  Node* L() { return *reinterpret_cast<Node**>(raw); }
  void Set(Node* l, Node* p, Node* r, bool nil, void* binder, void* sub) {
    memcpy(raw, &l, 8);
    memcpy(raw + 8, &p, 8);
    memcpy(raw + 0x10, &r, 8);
    raw[0x19] = nil ? 1 : 0;
    memcpy(raw + 0x40, &binder, 8);
    memcpy(raw + 0x48, &sub, 8);
  }
};

void DcsSetupTests() {
  // the walk on a hand-built 7-node tree (in order 0..6)
  Node head, n[7];
  FakeBinder fb[7];
  static void* vt[7][8];
  int subs[7];
  void* fbp[7];
  for (int i = 0; i < 7; ++i) {
    for (int s = 0; s < 8; ++s) vt[i][s] = reinterpret_cast<void*>(&BinderHook);
    fb[i].vt = &vt[i][1];  // vt[i][1 + 4] = slot 4
    fb[i].index = i;
    fbp[i] = &fb[i];
  }
  Node* H = &head;
  //        3
  //    1       5
  //  0   2   4   6
  n[3].Set(&n[1], H, &n[5], false, fbp[3], &subs[3]);
  n[1].Set(&n[0], &n[3], &n[2], false, fbp[1], &subs[1]);
  n[5].Set(&n[4], &n[3], &n[6], false, fbp[5], &subs[5]);
  for (int i : {0, 2, 4, 6}) n[i].Set(H, &n[(i / 4) * 4 + 1], H, false, fbp[i], &subs[i]);
  head.Set(&n[0], &n[3], &n[6], true, nullptr, nullptr);
  uint8_t impl[0x3d0] = {};
  impl[0x10] = 1;
  Node* hp = &head;
  memcpy(impl + 0x3c8, &hp, 8);
  void* walked[16];
  const int nw = WalkBinders(impl, walked, 16);
  bool inorder = nw == 7;
  for (int i = 0; inorder && i < 7; ++i) inorder = walked[i] == fbp[i];
  Check(inorder, "terrain census: the binder map walk returns the 7 binders in order");
  uint8_t bad[0x3d0] = {};
  void* junk = reinterpret_cast<void*>(0x10);
  memcpy(bad + 0x3c8, &junk, 8);
  Check(WalkBinders(bad, walked, 16) == -1, "terrain census: a broken map is a contained fault");

  HMODULE m = dcsinstall::LoadBinary(L"metaShader.dll");
  if (!m) {
    dcsinstall::Skip("terrain census: DCS's setupParams");
    return;
  }
  auto* base = reinterpret_cast<uint8_t*>(m);
  auto** implVt = reinterpret_cast<void**>(base + kImplVtRva);
  const bool build = allocslab::RttiIs(base, implVt, ".?AVMetaShaderImpl2@render@@") &&
                     implVt[kSetupSlot] == base + 0x723a0 && implVt[kRenderSlot] == base + 0x71fa0;
  Check(build, "terrain census: the installed metaShader.dll is the analysed build (Impl2 vtable, slots 14 and 15)");
  if (!build) {
    FreeLibrary(m);
    return;
  }
  ResetAll();
  g_rt = GetCurrentThreadId();
  g_on = true;
  t_depth = 1;
  int cls[7];
  for (int i = 0; i < 7; ++i) {
    cls[i] = ClassOf(&vt[i][1], true);
    g_cls[cls[i]].orig = reinterpret_cast<void*>(&FakeBind);
    g_cls[cls[i]].hooked = true;
  }
  FakeCb cb(256);
  FakeVar num[7];
  FakeShader sh(8);
  for (int i = 0; i < 7; ++i) {
    num[i].Numeric(cb, 16u * i);
    sh.Bind(i, num[i]);
  }
  g_fs = &sh;
  g_setOrig[11] = reinterpret_cast<void*>(&FakeSet);
  // item: [0] = null (no RenderAPI call after the loop), +0x18 = render sub-items, 16 bytes apart
  uint8_t rsubs[7 * 16] = {};
  int rs[7];
  for (int i = 0; i < 7; ++i) {
    void* p = &rs[i];
    memcpy(rsubs + 16 * i, &p, 8);
  }
  uint8_t item[0x20] = {};
  uint8_t* rp = rsubs;
  memcpy(item + 0x18, &rp, 8);
  int ctx;
  g_calls.clear();
  g_setupOrig = reinterpret_cast<ImplFn>(base + 0x723a0);
  const uint64_t r = SetupHook(impl, item, &ctx, 0);
  bool order = (r & 0xff) == 1 && g_calls.size() == 7;
  for (int i = 0; order && i < 7; ++i) order = g_calls[i].first == i && g_calls[i].second == &rs[i];
  Check(order, "terrain census: DCS's setupParams calls the 7 binders through our hook, in our walk's order, "
               "with the item's sub-items");
  bool owners = true;
  for (int i = 0; i < 7; ++i) {
    auto it = g_regOwner.find(RegKey(cb.raw, static_cast<uint32_t>(i)));
    owners = owners && it != g_regOwner.end() && it->second == (1ull << cls[i]) && g_cls[cls[i]].calls == 1;
  }
  const ShaderStat& st = g_shaders[impl];
  Check(owners && st.nBinders == 7 && __popcnt64(st.binderMask) == 7 && st.setups == 1,
        "terrain census: each binder's write on its class; the shader's 7 binder classes learnt from its map");
  g_fs = nullptr;
  t_depth = 0;
  ResetAll();
  FreeLibrary(m);
}

void Run() {
  OffTests();
  AnalyzeTests();
  HookBodyTests();
  DcsSetupTests();
}

}  // namespace tcentest
