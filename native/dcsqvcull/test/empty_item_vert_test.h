// [D3D] EmptyItemSkipVert (empty_item_skip.h LookVert, vert_slot.h): the third class of terrain items in the same lever. Eight Instancer2 items, twelve of
// the third class, four Instancer2 items, on empty_item_skip_test.h's stand-ins; every way an item of it is refused, the check and the read-back have a
// case that fails without its guard. Part of QV_EMPTYSKIP_ONLY.
#pragma once

namespace eiskiptest {
namespace vert {
constexpr int kV = 12, kFront = 8, kAll = 12;  // of the third class; Instancer2 items in front of it, and all of them
constexpr uint32_t kType = 100;
Fake g_vi[kV];
void* g_vtVert[4];
alignas(16) uint8_t g_vTab[(kV + 1) * 48], g_vArgsObj[0x40], g_vRef[8];
uint32_t g_vBits[16];
ID3D11Buffer* g_vBuf = nullptr;
ID3D11Buffer* g_vStream[kV] = {};                // each item's own vertex buffer
ID3D11ShaderResourceView* g_vView = nullptr;     // what the other shader's items bind at DS t9
int g_vStreams[kV];                              // planted: how many slots its call sets, whatever its bytes say; -1: as DCS's code does it with them
struct ShaderList {                              // DCS's shader object: the buffers its next draw sets, and that it has drawn since (+0x1a8, +0x1b0, +0x200)
  std::vector<const uint8_t*> b;
  bool drawn = false;
};
std::map<const void*, ShaderList> g_vLists;      // by shader
alignas(16) uint8_t g_vBufObj[kV][3][0x140], g_vElem[kV][3][16], g_vIndex[2][8];  // buffer objects, what an element names, the word at the item's +0xa8 (without, with an index buffer)
int g_vOther = 0;                                // the stride that DCS's calls add, one making after the other (0: none)
bool g_vBare = false;                            // as DCS: a draw sets its item's own streams and no more, and the run is the end of the call
int g_vNoView = -1;                              // an item of the other shader that does not bind its texture after all
int g_vNow = -1;                                 // the item whose call runs; -1: another class's
alignas(16) uint8_t g_vGeo[kV][3 * 16], g_vGeoObj[16], g_vImpl2[sizeof(Fake::impl)];
bool g_vInst[kV];
std::vector<int> g_vCalls;
int g_wrongPlace = -1;
std::function<void()> g_first;  // before each making
size_t g_vSlack = 0;            // an item of another class behind the run
unsigned long long LL(uint64_t x) { return x; }
uint32_t Rec(int i, int lod) { return static_cast<uint32_t>(i * 2 + lod); }
int VOf(const void* item) { return static_cast<int>(reinterpret_cast<const Fake*>(static_cast<const uint8_t*>(item) - offsetof(Fake, item)) - g_vi); }
int32_t& Type(int i, int lod, int kind = 0) { return *reinterpret_cast<int32_t*>(g_vTab + i * 48 + lod * 24 + kind * 4); }
int32_t& Record(int i, int lod, int kind = 0) { return *reinterpret_cast<int32_t*>(g_vTab + i * 48 + lod * 24 + 12 + kind * 4); }

uint64_t* StreamsOf() { return reinterpret_cast<uint64_t*>(Rd<uint8_t*>(rig::g_renderer.data(), 0xe0) + 0x1b0); }  // of the shader the renderer holds
// GeometryBinder and the end of setupParams, by the item's bytes.
void SetupStreams(int i) {
  ShaderList& l = g_vLists[*reinterpret_cast<uint8_t**>(g_vi[i].mat + 0x188)];
  const auto fresh = [&] { if (l.drawn) l.b.clear(), l.drawn = false; };
  const auto *at = Rd<const uint8_t*>(g_vi[i].sub, 8), *end = Rd<const uint8_t*>(g_vi[i].sub, 0x10);
  for (; at < end && end - at <= 0x10 * 3; at += 0x10) {
    if (Rd<int64_t>(at, 8) == -1) continue;
    const auto* v = Rd<const uint8_t*>(Rd<const uint8_t*>(at, 0), 8);
    fresh();
    if (std::find(l.b.begin(), l.b.end(), v) == l.b.end()) l.b.push_back(v);
  }
  if (Rd<const void*>(g_vi[i].item, 0xa8)) fresh();
}
// The Instancer2 items of a list of both classes (g_vOrder): their calls bind by their bytes too, each with its shader's list.
std::vector<int> g_vOrder;                       // the list: an Instancer2 item by its number, 100 + n one of the third class; empty: as VTerr has it
int g_iNow = -1;                                 // ... the Instancer2 item whose call runs
alignas(16) uint8_t g_iGeo[kN][3 * 16], g_iElem[kN][3][16], g_iBuf[kN][3][0x140];
void SetupI(int i) {
  ShaderList& l = g_vLists[*reinterpret_cast<uint8_t**>(g_it[i].mat + 0x188)];
  const auto fresh = [&] { if (l.drawn) l.b.clear(), l.drawn = false; };
  for (const auto *at = Rd<const uint8_t*>(g_it[i].sub, 8), *end = Rd<const uint8_t*>(g_it[i].sub, 0x10); at < end; at += 0x10)
    if (Rd<int64_t>(at, 8) != -1) fresh(), l.b.push_back(Rd<const uint8_t*>(Rd<const uint8_t*>(at, 0), 8));
  if (Rd<const void*>(g_it[i].item, 0xa8)) fresh();
}
uint64_t BindI(int i) {
  ShaderList& l = g_vLists[*reinterpret_cast<uint8_t**>(g_it[i].mat + 0x188)];
  ID3D11Buffer* b[3] = {};
  UINT st[3] = {}, of[3] = {};
  const int n = static_cast<int>(l.b.size());
  l.drawn = true;
  for (int k = 0; k < n; ++k) b[k] = Rd<ID3D11Buffer*>(l.b[k], 0x130), st[k] = Rd<uint32_t>(l.b[k], 0x120);
  if (n) rig::g.ctx->IASetVertexBuffers(0, static_cast<UINT>(n), b, st, of);
  return static_cast<uint64_t>(n);
}
uint64_t BindStreams(int i) {
  ID3D11Buffer* b[3] = {g_vStream[i], g_vStream[i], g_vStream[i]};
  UINT st[3] = {16u + i * 4u, 16u, 16u}, of[3] = {};
  int n = g_vStreams[i];
  if (n < 0) {
    ShaderList& l = g_vLists[*reinterpret_cast<uint8_t**>(g_vi[i].mat + 0x188)];
    n = static_cast<int>(l.b.size()), l.drawn = true;
    for (int k = 0; k < n; ++k) b[k] = Rd<ID3D11Buffer*>(l.b[k], 0x130), st[k] = Rd<uint32_t>(l.b[k], 0x120);
  }
  st[0] += static_cast<UINT>(g_vOther);
  if (n) rig::g.ctx->IASetVertexBuffers(0, static_cast<UINT>(n), b, st, of);
  return static_cast<uint64_t>(n);
}
uint64_t __fastcall BareDraw(void* r, uint64_t a, uint64_t b, uint64_t prim, uint64_t d, uint64_t e, uint64_t f, uint64_t g) {
  if (g_vNow < 0 && g_iNow >= 0) {
    rig::g.ctx->IASetInputLayout(rig::g.il), rig::g.ctx->IASetIndexBuffer(rig::g.ib, DXGI_FORMAT_R16_UINT, 0);
    rig::g.ctx->IASetPrimitiveTopology(static_cast<D3D11_PRIMITIVE_TOPOLOGY>(static_cast<uint32_t>(prim)));
    return *StreamsOf() = BindI(g_iNow), uint64_t{0};
  }
  if (g_vNow < 0) return *StreamsOf() = 1, tholdtest::FakeDraw(r, a, b, prim, d, e, f, g);
  rig::g.ctx->IASetInputLayout(rig::g.il);
  rig::g.ctx->IASetPrimitiveTopology(static_cast<D3D11_PRIMITIVE_TOPOLOGY>(static_cast<uint32_t>(prim)));
  return *StreamsOf() = BindStreams(g_vNow), uint64_t{0};
}
void Unbind() {
  ID3D11Buffer* no[3] = {};
  ID3D11ShaderResourceView* none = nullptr;
  const UINT zero[3] = {};
  rig::g.ctx->IASetVertexBuffers(0, 3, no, zero, zero), rig::g.ctx->DSSetShaderResources(9, 1, &none);
}
void __fastcall DcsVert(void*, void* item, void*, void*) {
  const int i = VOf(item), kind = g_tech == 4 ? 1 : g_tech == 0xe ? 2 : 0;
  g_vCalls.push_back(i);
  AskTex(g_tex[i % kTexs].b, 0), AskTex(g_tex[(i + 1) % kTexs].b, 0);
  tholdtest::g_cbv[0] = static_cast<float>(1000 + i);
  tholdtest::g_vbNow = rig::g.vb, tholdtest::g_drawArg = 0;
  eiskip::ApplyHook(tholdtest::g_pass, 0, nullptr, 0);
  g_vNow = g_vBare ? i : -1;
  if (g_vBare) SetupStreams(i);
  for (int l = 0; l < 2; ++l)
    if (const int32_t t = Type(i, l, kind); t >= 0 && g_vBits[t >> 5] >> (t & 31) & 1)
      eiskip::IndHook(rig::g_renderer.data(), 0, reinterpret_cast<uint64_t>(&tholdtest::g_shader), 4, reinterpret_cast<uint64_t>(g_vArgsObj), static_cast<uint64_t>(Record(i, l, kind)) * 8 + (i == g_wrongPlace ? 8 : 0), 0, 0);
  g_vNow = -1;
  if (*reinterpret_cast<uint8_t**>(g_vi[i].mat + 0x188) == g_vImpl2 && i != g_vNoView) rig::g.ctx->DSSetShaderResources(9, 1, &g_vView);
  if (!g_vInst[i]) return;
  const D3D11_BOX box{static_cast<UINT>(i), 1, 0, static_cast<UINT>(i) + 1, 2, 1};
  const uint32_t px = 0xff000100u + static_cast<uint32_t>(i);
  rig::g.ctx->UpdateSubresource(rig::g.rt[0], 0, &box, &px, 4, 4);
}
void __fastcall VTerr(void*, int, void*, uint32_t) {
  if (g_first) g_first();
  if (g_vBare) Unbind();  // DCS's other passes came between: nothing stands there from the call's last making
  memset(g_groups, 0, sizeof(g_groups)), memset(g_recs, 0, sizeof(g_recs)), memset(g_skips, 0, sizeof(g_skips));
  size_t n = 0;
  auto add = [&](const void* item) { P(g_recs[n++] + tahead::kRecItem, item); };
  if (!g_vOrder.empty()) {
    for (int o : g_vOrder) add(o < 100 ? g_it[o].item : g_vi[o - 100].item);
    P(g_groups + tahead::kGroupItems, g_recs[0]), P(g_groups + tahead::kGroupItems + 8, g_recs[n]);
    P(g_self + tahead::kGroups, g_groups), P(g_self + tahead::kGroups + 8, g_groups + tahead::kGroupSize), P(g_ctxObj + tahead::kCtxSkip, g_skips);
    for (int o : g_vOrder) {
      if (o < 100) tslots::ItemHook<1>(g_it[o].mat, g_it[o].item, g_ctxObj, g_view);
      else if (Type(o - 100, 0) >= 0 || Type(o - 100, 1) >= 0) vslot::Hook(g_vi[o - 100].mat, g_vi[o - 100].item, g_ctxObj, g_view);  // else no level of it is loaded: DCS passes over it
    }
    return;
  }
  for (int i = 0; i < kFront; ++i) add(g_it[i].item);
  for (Fake& f : g_vi) add(f.item);
  if (g_vSlack) add(g_itOther);
  for (int i = kFront; i < kAll && !g_vBare; ++i) add(g_it[i].item);
  P(g_groups + tahead::kGroupItems, g_recs[0]), P(g_groups + tahead::kGroupItems + 8, g_recs[n]);
  P(g_self + tahead::kGroups, g_groups), P(g_self + tahead::kGroups + 8, g_groups + tahead::kGroupSize);
  P(g_ctxObj + tahead::kCtxSkip, g_skips);
  for (int i = 0; i < kFront; ++i) tslots::ItemHook<1>(g_it[i].mat, g_it[i].item, g_ctxObj, g_view);
  for (Fake& f : g_vi) vslot::Hook(f.mat, f.item, g_ctxObj, g_view);
  for (int i = kFront; i < kAll && !g_vBare; ++i) tslots::ItemHook<1>(g_it[i].mat, g_it[i].item, g_ctxObj, g_view);
}
void Words(int filled = -1) {  // DCS's arguments: words 5 to 7 are never written
  std::vector<uint32_t> w(kV * 2 * 8, 0xcdcdcdcd);
  for (int i = 0; i < kV; ++i)
    for (int l = 0; l < 2; ++l) {
      uint32_t* p = &w[Rec(i, l) * 8];
      p[0] = p[1] = p[2] = p[3] = p[4] = 0;
      if ((g_vInst[i] && !l) || filled == static_cast<int>(Rec(i, l))) p[0] = 36, p[1] = 1;
    }
  rig::g.ctx->UpdateSubresource(g_vBuf, 0, nullptr, w.data(), 0, 0);
}
std::vector<eilist::Place> Places() {  // the odd ones are proven
  std::vector<eilist::Place> p;
  for (int i = 0; i < kV; ++i)
    for (int l = 0; l < 2; ++l) p.push_back({kVertAt + Rec(i, l) * 8, kType + Rec(i, l), static_cast<uint32_t>(i & 1)});
  return p;
}
eilist::List* ListV(uint64_t id) {
  auto l = std::make_unique<eilist::List>();
  Check(!eilist::Read(File(Places()), *l), "third class: the list for the test");
  l->id = id, l->vertFrom = kVertAt;
  return l.release();
}
void CheckedV() {
  Checked();
  for (int i = 0; i < g_nSites; ++i) g_site[i].comparedVert = true;
}
void Set() {  // the lever with a list that was checked with the class seen
  LvBuild();
  LearnTypes();
  memset(g_vi, 0, sizeof(g_vi)), memset(g_vTab, 0xff, sizeof(g_vTab)), memset(g_vBits, 0xff, sizeof(g_vBits)), memset(g_vArgsObj, 0, sizeof(g_vArgsObj));
  g_vtKin[0] = g_vtVert;
  memset(g_vGeo, 0, sizeof(g_vGeo)), memset(g_vIndex, 0, sizeof(g_vIndex)), P(g_vIndex[1], g_vGeoObj), g_vLists.clear(), g_vOther = 0;
  P(g_mgr + 8, g_vTab), P(g_mgr + 0x10, g_vTab + kV * 48), P(g_mgr + 0x218, g_vRef), P(g_vRef, g_vBits), P(g_mgr + 0x3b0, g_vArgsObj), P(g_vArgsObj + 0x20, g_vBuf);
  for (int i = 0; i < kV; ++i) {
    Fake& f = g_vi[i];
    memset(f.mat + 0x1f0, 0xff, 8), memset(f.item + 0xdc, 1, 37), f.item[0xa0] = 1;
    P(f.item + 8, f.mat), P(f.mat, g_vtVert), P(f.mat + 0x188, g_vi[0].impl), f.impl[0x10] = 1, P(f.impl + 0x3c8, f.head), P(f.head, f.first);
    U(f.item + 0x108, static_cast<uint32_t>(i)), U(f.item + 0xb8, 1), P(f.item + 0xc0, f.subs), P(f.subs, f.sub), P(f.sub + 0xc8, f.arr9), P(f.sub + 0xe0, f.arr10);
    const int64_t whole = -1;
    memcpy(f.arr9, &whole, 8), P(f.arr9 + 8, g_tex[i % kTexs].b), P(f.arr10, g_tex[(i + 1) % kTexs].b);
    for (int l = 0; l < 2; ++l) Type(i, l) = static_cast<int32_t>(kType + Rec(i, l)), Record(i, l) = static_cast<int32_t>(Rec(i, l));
    Plan& p = g_plans[f.impl];
    p.head = f.head, p.first = f.first, p.ok = true, p.req = {Req{0, 0xc8, 0, true}, Req{0, 0xe0, 0, false}}, p.geo = {{0, 1, 0}};
    P(f.sub + 8, g_vGeo[i]), P(f.sub + 0x10, g_vGeo[i]), g_vStreams[i] = -1;
    P(f.item + 0xa8, g_vIndex[0]);
    g_vInst[i] = i % 4 == 0;
  }
  memcpy(g_vImpl2, g_vi[0].impl, sizeof(g_vImpl2));
  g_plans[g_vImpl2] = g_plans[g_vi[0].impl];
  g_planOf = nullptr, g_planWas = nullptr;
  Unbind();
  g_vertForget = true;
  Words();
  g_wrongPlace = -1, g_first = {}, g_vSlack = 0, g_vCalls.clear(), g_vNow = -1;
  g_indOrig = g_vBare ? &BareDraw : &tholdtest::FakeDraw;
  tslots::g_terrOrig = &VTerr, vslot::g_orig = &DcsVert, vslot::g_skip = &VertItem;
  g_vertTold = 0, g_vOrder.clear(), g_iNow = -1;
  g_vertIn = true, g_vertOff = false, g_vertRest = false, g_vertSplit = false;
}
uint64_t FrameV() {
  g_vCalls.clear();
  return LvFrame();
}
void Go1() {
  Set();
  delete g_list.exchange(ListV(5));
  g_typeAt = g_typeLearn;
  FrameV(), CheckedV();
  g_phase = kLvRun;
  FrameV();
}
bool CalledV(int i) { return std::find(g_vCalls.begin(), g_vCalls.end(), i) != g_vCalls.end(); }
void Dump() {
  for (const std::string& l : g_lines) printf("   %s\n", l.c_str());
}

void Items() {
  Go1();
  uint64_t v0 = g_acc.vLeft;
  const uint64_t n = FrameV();
  bool right = n == 9 && g_acc.vLeft - v0 == 5 && g_asked.size() == (kV + kAll) * 2 && !g_dead.load();
  for (int i = 0; i < kV; ++i) right = right && CalledV(i) == (!(i & 1) || i == kV - 1);
  Check(right && Called(7) && !Called(5) && !Called(9), "third class: its proven items are left out, the last of its run is DCS's, and so is the Instancer2 item in front of it; every texture is asked for");
  if (!right) printf("   n=%llu vert=%llu asked=%zu calls=%zu dead=%d\n", LL(n), LL(g_acc.vLeft - v0), g_asked.size(), g_vCalls.size(), g_dead.load());
  g_vertIn = false;
  const uint64_t other = g_acc.other, off = FrameV();
  Check(off == 4 && g_vCalls.size() == kV && g_acc.other - other == kV && Called(7) && !Called(5) && !Called(9) && !g_dead.load(), "third class: without the key all its items are DCS's, not seen, and the others are left out as before");
  g_vertIn = true, g_vertOff = true;
  Check(FrameV() == 4 && g_vCalls.size() == kV, "third class: ... and so they are once it was ended");
  g_vertOff = false;
  for (int i = 0; i < g_nSites; ++i) g_site[i].comparedVert = false;
  Check(FrameV() == 4 && g_vCalls.size() == kV && !g_dead.load(), "third class: a call that was not checked with it leaves none of it out");
  for (int i = 0; i < g_nSites; ++i) g_site[i].comparedVert = true;

  struct Case {
    const char* what;
    std::function<void()> set;
    uint64_t left;  // of the class
    int called;     // an item that has to be DCS's (-1: none more)
  };
  const Case cases[] = {
      {"a record that has another type now", [] { Type(3, 0) = 77; }, 4, 3},
      {"a record of the second level that has another type now", [] { Type(3, 1) = 77; }, 4, 3},
      {"another record", [] { Record(3, 0) = 0; }, 4, 3},
      {"a record that is none", [] { Record(3, 1) = -1; }, 4, 3},
      {"a record past the list", [] { Record(3, 0) = 70000; }, 4, 3},
      {"a type nobody has", [] { Type(3, 0) = 1 << 24; }, 4, 3},
      {"no level loaded", [] { Type(3, 0) = Type(3, 1) = -1; }, 4, 3},
      {"one level loaded, the other one of another type", [] { Type(3, 1) = -1; }, 5, -1},
      {"a level that is not loaded by its bit", [] { g_vBits[(kType + 6) >> 5] &= ~(1u << ((kType + 6) & 31)); }, 5, -1},
      {"a number past the table", [] { U(g_vi[3].item + 0x108, kV); }, 4, 3},
      {"no number", [] { U(g_vi[3].item + 0x108, ~0u); }, 4, 3},
      {"nothing to draw", [] { U(g_vi[3].item + 0xb8, 0); }, 4, 3},
      {"no technique for the pass", [] { memset(g_vi[3].mat + 8 + 16, 0xff, 8); }, 4, 3},
      {"a texture whose load has come", [] { P(g_tex[0].b + 0x190, static_cast<void*>(nullptr)), P(g_tex[0].b + 0x1a0, static_cast<void*>(nullptr)); }, 2, 3},
      {"another manager's table is empty", [] { P(g_mgr + 0x10, g_vTab); }, 0, 3},
      {"no table", [] { P(g_mgr + 8, static_cast<void*>(nullptr)); }, 0, 3},
      {"no argument buffer", [] { P(g_mgr + 0x3b0, static_cast<void*>(nullptr)); }, 0, 3},
      {"the item behind it may not be loaded", [] { g_vi[4].item[0xa0] = 0; }, 5, -1},
      {"none behind it is certain", [] { for (int i = 4; i < kV; ++i) g_vi[i].item[0xa0] = 0; }, 1, 3},
      {"the item behind it draws no level, the next one does", [] { Type(4, 0) = Type(4, 1) = -1; }, 5, -1},
      {"the view has the class switched off behind it", [] { U(g_view + 0x8b0, 1); }, 0, 3},
      {"one of another class behind the run", [] { g_vSlack = 1; }, 5, 11},
  };
  for (const Case& c : cases) {
    Go1();
    c.set();
    v0 = g_acc.vLeft;
    FrameV();
    const uint64_t left = g_acc.vLeft - v0;
    const std::string what = std::string("third class: ") + c.what;
    Check(left == c.left && (c.called < 0 || CalledV(c.called)) && !g_dead.load(), what.c_str());
    if (left != c.left || g_dead.load()) printf("   left out %llu, not %llu; dead=%d\n", LL(left), LL(c.left), g_dead.load()), Dump();
  }
  // the techniques of the depth passes have columns of their own
  Go1();
  g_tech = 4;
  for (int i = 0; i < kV; ++i)
    for (int l = 0; l < 2; ++l) Type(i, l, 1) = Type(i, l), Record(i, l, 1) = Record(i, l), Type(i, l) = -1;
  v0 = g_acc.vLeft;
  FrameV();
  Check(g_acc.vLeft - v0 == 5 && !g_dead.load(), "third class: technique 4 reads its own column of the table");
  // a place is good only up to its reach
  Go1();
  auto* l = const_cast<eilist::List*>(g_list.load());
  l->reach[(kVertAt + Rec(3, 0) * 8) / 8] = 5;
  eilist::CamKey k = Key();
  k.lodZero[0] += 10;
  SetCam(k), FrameV();
  Check(CalledV(3) && !CalledV(5) && !g_dead.load(), "third class: a record is left out only up to its own reach");
  // an Instancer2 place where the list has records
  Go1();
  g_table[1 * 12 + 3] = kVertAt + Rec(1, 0) * 8;
  g_typeAt[(kVertAt + Rec(1, 0) * 8) / 8] = g_table[1 * 12] + 1;
  FrameV();
  Check(Called(1) && !Called(3) && !g_dead.load(), "third class: an Instancer2 item whose place would be one of the records is DCS's");
  {  // out of view
    Go1();
    FrameV();
    Pass p;
    Check(PassRaw(g_ctxObj, p, true) && p.vert, "third class: the pass has its tables");
    eilist::List& w = *const_cast<eilist::List*>(g_list.load());
    const uint32_t a = kVertAt + Rec(2, 0) * 8, b = kVertAt + Rec(2, 1) * 8;
    w.view.index.resize(b / 8 + 1, 0), w.view.index[a / 8] = 1, w.view.index[b / 8] = 2;
    const auto look = [&](bool filled, bool hidden) {
      Walk walk;
      walk.self = g_self, walk.view = g_view, walk.shading = 20, walk.levels = ~0u;
      Found f;
      g_viewCall = g_viewOn = true, g_viewOut = {1, static_cast<uint8_t>(hidden)}, g_nFilled = 0;
      Filled(filled ? g_vBuf : g_argsBuf);
      const int r = LookFault(p, w, g_vi[2].mat, g_vi[2].item, g_ctxObj, walk, f, true);
      g_viewCall = g_viewOn = false, g_viewOut.clear(), g_nFilled = 0;
      return r == kGo && f.view;
    };
    Check(look(true, true) && !look(false, true) && !look(true, false), "third class: out of view only when both levels are, and its own arguments were filled for this chain");
  }
}
void Table() {
  Set();
  Record(1, 0) = Record(2, 0);  // two types for one record
  Type(5, 1) = -1, Record(6, 1) = -1;
  const auto m = VertPlacesOf(g_vTab, kV);
  Check(m.size() == kV * 2 - 4 && !m.count(kVertAt + Rec(2, 0) * 8) && !m.count(kVertAt + Rec(1, 0) * 8) && !m.count(kVertAt + Rec(5, 1) * 8) && m.at(kVertAt + Rec(7, 1) * 8) == kType + Rec(7, 1),
        "third class: the table's records with their types; one with two types, without a type or without a record is none");
  Set();
  g_learn = true;
  FrameV();
  const size_t first = VertPlaces().size();
  Type(0, 0) = -1;
  FrameV();
  const size_t soon = VertPlaces().size();
  g_vertForget = true;
  FrameV();
  const size_t again = VertPlaces().size();
  g_learn = false;
  g_vertIn = false;
  Check(first == kV * 2 && soon == first && again == first - 1 && VertPlaces().empty() && g_vCalls.size() == kV, "third class: read while recording, again when asked for, and nothing without the key");
  if (first != kV * 2 || soon != first || again != first - 1) printf("   first=%zu soon=%zu again=%zu fault=%d rt=%d\n", first, soon, again, g_readFault.load(), g_leverRt);
  g_vertIn = true;
}
void Streams(int i, int n) {  // as GeometryBinder's sub-item has them, and as the stand-in's call sets them
  for (int k = 0; k < n; ++k) {
    P(g_vGeo[i] + k * 16, g_vElem[i][k]), memset(g_vGeo[i] + k * 16 + 8, 0, 8);
    P(g_vElem[i][k] + 8, g_vBufObj[i][k]), P(g_vBufObj[i][k] + 0x130, g_vStream[i]), U(g_vBufObj[i][k] + 0x120, k ? 16u : 16u + static_cast<uint32_t>(i) * 4u);
  }
  P(g_vi[i].sub + 0x10, g_vGeo[i] + n * 16);
}
void Unused(int i, int k) { memset(g_vGeo[i] + k * 16 + 8, 0xff, 8); }          // the element's number is -1: DCS leaves it out
void SameBuffer(int i) { P(g_vElem[i][1] + 8, g_vBufObj[i][0]); }               // its second element is in the buffer of the first
void NoWord(int i) { P(g_vi[i].item + 0xa8, static_cast<void*>(nullptr)); }     // without elements it draws with what the shader has
uint64_t CheckV(const std::function<void()>& set, int frames = 1) {  // one checked call; returns the items of the class left out in it
  Set();
  delete g_list.exchange(ListV(5));
  g_typeAt = g_typeLearn;
  FrameV(), Checked();
  for (int i = 0; i < g_nSites; ++i) g_site[i].compared = g_site[i].comparedVert = false;
  g_phase = kCheck, g_started = true, g_checkRound = 0, g_checkLeft = g_checkMade = g_checkTokens = 0, g_checkFrame = 0, g_ords = 1, g_ord = 1, ++g_roundNow, g_checkT0 = __rdtsc();
  if (set) set();
  const float zero[4] = {};
  rig::g.ctx->ClearRenderTargetView(rig::g.rtv[0], zero);
  {
    std::lock_guard<std::mutex> lock(g_lineMu);
    g_lines.clear();
  }
  for (int f = 0; f < frames && !g_dead.load(); ++f) rig::g.ctx->ClearRenderTargetView(rig::g.rtv[0], zero), FrameV();  // DCS clears its targets each frame
  return g_checkLeft;
}
bool Through() {
  for (int i = 0; i < g_nSites; ++i)
    if (g_site[i].compared) return true;
  return false;
}
void Twice() {
  const uint64_t left = CheckV({}, 40);
  bool vert = false;
  for (int i = 0; i < g_nSites; ++i) vert = vert || (g_site[i].compared && g_site[i].comparedVert);
  const bool ok = !g_dead.load() && !g_vertOff.load() && Through() && vert && left >= 9;
  Check(ok, "third class: the check makes a call twice, finds them equal, and it counts as compared with the class");
  if (!ok) printf("   left=%llu\n", LL(left)), Dump();
  struct Case {
    const char* what;
    std::function<void()> set;
  };
  const Case cases[] = {
      {"an item left out that draws after all", [] { g_vInst[3] = true; }},
      {"an item left out whose draw reads another place", [] { g_wrongPlace = 3; }},
  };
  for (const Case& c : cases) {
    CheckV(c.set, 160);
    bool with = false;
    for (int i = 0; i < g_nSites; ++i) with = with || g_site[i].comparedVert;
    const std::string what = std::string("third class: ") + c.what + ": the class goes for the session, the others are checked again without it";
    const bool good = !g_dead.load() && g_vertOff.load() && Say1("third class: off for this session: the check") && Through() && !with;
    Check(good, what.c_str());
    if (!good) printf("   dead=%d off=%d through=%d\n", g_dead.load(), g_vertOff.load(), Through()), Dump();
  }
  CheckV([] { g_vInst[3] = true, g_inst[3] = true; }, 160);
  Check(g_dead.load() && g_vertOff.load(), "third class: a difference that stays without it ends the lever as ever");
}
// Round 20261223-0653: "end=vb0". What the last items of a run bind less than one left out in front of them would stay an older one's.
void EndState() {
  const uint64_t streams = *StreamsOf();
  g_vBare = true;
  static const void* buf[1] = {g_vGeoObj};
  struct Case {
    const char* what;
    std::function<void()> set;
    uint64_t left;  // of the class, in a frame of a block
    int dcs;        // an item that has to be DCS's
    int out = -1;   // ... and one that has not
  };
  const Case cases[] = {
      {"as many streams each", [] { for (int i = 0; i < kV; ++i) Streams(i, 1); }, 5, 11, 9},
      {"the last ones have no vertex stream", [] { for (int i = 0; i < 8; ++i) Streams(i, 1); }, 4, 7, 5},
      {"only one has a vertex stream", [] { Streams(3, 1); }, 4, 3, 5},
      {"one has a second one", [] { for (int i = 0; i < kV; ++i) Streams(i, i == 5 ? 2 : 1); }, 4, 5, 7},
      {"one behind the next has as many", [] { Streams(3, 2), Streams(8, 3); }, 5, 11, 3},
      {"another shader", [] { P(g_vi[5].mat + 0x188, g_vImpl2); }, 4, 5, 7},
      {"another shader, and one more of it behind", [] { P(g_vi[5].mat + 0x188, g_vImpl2), P(g_vi[8].mat + 0x188, g_vImpl2); }, 5, 11, 5},
      {"another technique", [] { U(g_vi[5].mat + 8 + 16, 77); }, 4, 5, 7},
      {"a buffer of the shader the others have not", [] { P(g_vi[5].sub + 0x20, buf); }, 4, 5, 7},
      {"streams that are not read", [] { P(g_vi[5].sub + 0x10, g_vGeo[5] + 16 * 16); }, 4, 5, 7},
      {"rounds 20261223-0653 and 20261224-0430: the last ones have elements, none of them used", [] { for (int i = 0; i < kV; ++i) { Streams(i, 1); if (i >= 8) Unused(i, 0); } }, 4, 7, 9},
      {"a used element behind one that is not", [] { for (int i = 0; i < kV; ++i) Streams(i, 2), Unused(i, 0); }, 5, 11, 9},
      {"two elements in one buffer are one slot", [] { for (int i = 0; i < kV; ++i) { Streams(i, 2); if (i != 5) SameBuffer(i); } }, 4, 5, 7},
      {"one behind it draws with what the shader has", [] { for (int i = 0; i < kV; ++i) Streams(i, i == 6 ? 0 : 1); NoWord(6); }, 4, 5, 7},
      {"... and all of them do", [] { for (int i = 0; i < kV; ++i) NoWord(i); }, 5, 11, 9},
      {"one that does, between others", [] { for (int i = 0; i < kV; ++i) Streams(i, i == 5 ? 0 : 1); NoWord(5); }, 4, 5, 7},
      {"an index buffer the others have not", [] { P(g_vi[5].item + 0xa8, g_vIndex[1]); }, 4, 5, 7},
      {"a binder without its sub-item", [] { for (Fake& f : g_vi) g_plans[f.impl].subs = 1; P(g_vi[10].subs, static_cast<void*>(nullptr)); }, 4, 9, 7},
  };
  for (const Case& c : cases) {
    Go1();
    c.set();
    const uint64_t v0 = g_acc.vLeft;
    FrameV();
    const uint64_t left = g_acc.vLeft - v0;
    const std::string what = std::string("third class: what stays bound: ") + c.what;
    const bool good = left == c.left && CalledV(c.dcs) && !CalledV(c.out) && !g_dead.load();
    Check(good, what.c_str());
    if (!good) printf("   left out %llu, not %llu; called %d/%d dead=%d\n", LL(left), LL(c.left), CalledV(c.dcs), CalledV(c.out), g_dead.load()), Dump();
    CheckV(c.set, 160);
    bool with = false;
    for (int i = 0; i < g_nSites; ++i) with = with || (g_site[i].compared && g_site[i].comparedVert);
    const bool same = with && !g_dead.load() && !g_vertOff.load();
    Check(same, (what + ": the check finds the call's end equal").c_str());
    if (!same) printf("   with=%d dead=%d off=%d\n", with, g_dead.load(), g_vertOff.load()), Dump();
  }
  // ... and planted: calls that bind more than their items say. The check has to see what an item left out took with it: as flown, and in other slots.
  struct Planted {
    const char* what;
    const char* end;
    std::function<void()> set;
  };
  const Planted planted[] = {
      {"the first slot, as flown", "end=vb0,vb0 stride/offset", [] { g_vStreams[7] = 1; }},
      {"only the buffer's stride", "end=vb0 stride/offset", [] { for (int i = 0; i < kV; ++i) Streams(i, 0); g_vStreams[7] = 1, g_vStreams[6] = 1; ID3D11Buffer* b = g_vStream[6]; b->AddRef(), g_vStream[7]->Release(), g_vStream[7] = b; }},
      {"the second slot", "end=vb1,vb1 stride/offset", [] { for (int i = 0; i < kV; ++i) Streams(i, 1); g_vStreams[7] = 2; }},
      {"a texture", "end=DSt9", [] { P(g_vi[7].mat + 0x188, g_vImpl2), P(g_vi[11].mat + 0x188, g_vImpl2), g_vNoView = 11; }},
  };
  for (const Planted& c : planted) {
    CheckV(c.set, 160);
    const bool seen = g_vertOff.load() && !g_dead.load() && Say1("third class: off for this session: the check") && Say1(c.end);
    Check(seen, (std::string("third class: what stays bound: planted: the check sees ") + c.what).c_str());
    if (!seen) printf("   dead=%d off=%d\n", g_dead.load(), g_vertOff.load()), Dump();
    if (&c == planted) {  // the log names the call, DCS's own two makings, and whose buffer stayed
      const bool named = Say1("third class: failed in call=0 pass=other nth=0 shading=20 round=0 items=20 left_out=8 of_the_class=5 late=0 cut=0; dcs against dcs: diff=0 order=0 blind=0 rows_other=0 moved=0 end=- first=-") &&
                         Say1("vb0 at the end: dcs ") && Say1(" of item=15, left out ") && Say1(" of item=7") && Say1("third class: item=15 left_out") && Say1("judged: slots=0 index=0 elements=0 unused=0; dcs: slots=1 ") && Say1("items do not bind what was judged, the first: item=15");
      Check(named, "third class: what stays bound: ... and names the call, its items and whose buffer it is");
      if (!named) Dump();
    }
    g_vNoView = -1;
  }
  // DCS's own two makings differ in the same slot: no verdict on the class, and the log says so
  CheckV([] { for (int i = 0; i < kV; ++i) Streams(i, 1); g_first = [] { g_vOther += 4; }; }, 60);
  const bool own = !g_vertOff.load() && !g_dead.load() && Say1("DCS's own two calls differ (") && Say1("that does not count against the class");
  Check(own, "third class: what stays bound: a slot that DCS's own two calls leave differently does not count against the class");
  if (!own) printf("   dead=%d off=%d\n", g_dead.load(), g_vertOff.load()), Dump();
  g_vBare = false, *StreamsOf() = streams;
  // technique 0 reads the levels' own columns: which ones, the context says
  Set();
  g_tech = 0;
  Pass p;
  const bool read = PassRaw(g_ctxObj, p, true) && p.vert;
  memset(g_rcObj + 0x328, 0, 0x30);
  bool right = read && Covers(p, g_vi[1].item, g_vi[2].item);
  U(g_vi[1].mat + 0x27 * 8, 5);
  right = right && !Covers(p, g_vi[1].item, g_vi[2].item);
  const float one = 1;
  memcpy(g_rcObj + 0x328, &one, 4);
  right = right && Covers(p, g_vi[1].item, g_vi[2].item);
  U(g_rcObj + 0x350, 1), U(g_vi[1].mat + (0x28 + 4) * 8, 6);
  right = right && !Covers(p, g_vi[1].item, g_vi[2].item);
  U(g_vi[2].mat + (0x28 + 5) * 8, 6);
  right = right && Covers(p, g_vi[1].item, g_vi[2].item);  // the same two, whichever level has which
  U(g_vi[2].mat + (0x28 + 4) * 8, 6);
  right = right && !Covers(p, g_vi[1].item, g_vi[2].item);
  Check(right, "third class: what stays bound: the shadow technique of each level");
  memset(g_rcObj + 0x328, 0, 0x30), g_tech = 2;
  End a, b;
  UINT st = 16, of = 0;
  rig::g.ctx->IASetVertexBuffers(0, 1, &g_vStream[0], &st, &of), TakeEnd(rig::g.ctx, a);
  st = 20, rig::g.ctx->IASetVertexBuffers(0, 1, &g_vStream[0], &st, &of), TakeEnd(rig::g.ctx, b);
  Check(EndNames(a, b) == "vb0 stride/offset", "empty items skip: the check's end state has strides and offsets too");
  Set();
}
// Lists of both classes, with what stays bound behind them.
void StreamsI(int i, int n) {
  for (int k = 0; k < n; ++k) {
    P(g_iGeo[i] + k * 16, g_iElem[i][k]), memset(g_iGeo[i] + k * 16 + 8, 0, 8);
    P(g_iElem[i][k] + 8, g_iBuf[i][k]), P(g_iBuf[i][k] + 0x130, g_vStream[(i + k) % kV]), U(g_iBuf[i][k] + 0x120, 100u + static_cast<uint32_t>(i) * 4u);
  }
  P(g_it[i].sub + 8, g_iGeo[i]), P(g_it[i].sub + 0x10, g_iGeo[i] + n * 16);
}
void Order(std::vector<int> order) {
  g_vOrder = std::move(order);
  for (int i = 0; i < kN; ++i) g_plans[g_it[i].impl].geo = {{0, 0, 0}}, P(g_it[i].item + 0xa8, g_vIndex[1]), StreamsI(i, 0);
  g_planOf = nullptr;
  g_inside = [](int i) { g_iNow = i, SetupI(i); };
}
void NotLoaded(int v) { Type(v, 0) = Type(v, 1) = -1; }
// What the looks cost with everything in the cache, so at least that in DCS. Printed, no test.
void Prices() {
  const auto per = [](const char* what, auto f) {
    double best = 1e9;
    LARGE_INTEGER a, b, q;
    QueryPerformanceFrequency(&q);
    for (int r = 0; r < 20; ++r) {
      QueryPerformanceCounter(&a);
      for (int i = 0; i < 20000; ++i) f(i);
      QueryPerformanceCounter(&b);
      best = (std::min)(best, static_cast<double>(b.QuadPart - a.QuadPart) * 1e9 / static_cast<double>(q.QuadPart) / 20000);
    }
    printf("   price: %-52s %6.1f ns\n", what, best);
  };
  int sum = 0;
  Go1();
  Order({});
  for (int i = 0; i < kN; ++i) StreamsI(i, 1);
  Walk w;
  per("slots of an item and the next, each its own shader", [&](int i) { sum += SetsSlotsOf(w, g_it[i % (kN - 1)].item, g_it[i % (kN - 1) + 1].item, true); });
  for (int i = 0; i < kN; ++i) P(g_it[i].mat + 0x188, g_it[0].impl);
  per("... one shader for all", [&](int i) { sum += SetsSlotsOf(w, g_it[i % (kN - 1)].item, g_it[i % (kN - 1) + 1].item, true); });
  Go1();
  Pass p;
  if (!PassRaw(g_ctxObj, p, true)) return;
  FrameV();
  for (const int v : {2, 3}) {
    per(v == 2 ? "third class: the look, place not proven" : "third class: the look, left out", [&](int) {
      Walk k;
      k.self = g_self, k.view = g_view, k.shading = 20, k.levels = ~0u, k.next = kFront;
      Found f;
      sum += LookFault(p, *g_list.load(), g_vi[v].mat, g_vi[v].item, g_ctxObj, k, f, true);
    });
  }
  if (sum == -1) printf("\n");
}
void Mixed() {
  const uint64_t streams = *StreamsOf();
  g_vBare = true;
  struct Case {
    const char* what;
    std::function<void()> set;
    bool key;            // the third class is seen
    std::set<int> dcs;   // the Instancer2 items that have to be DCS's; of the odd ones the others are left out
  };
  // Item 5 is the last of the call that binds a vertex buffer, and it is empty. What stands behind it is the round's: one of the third class that DCS passes over, then items
  // without a slot of both classes.
  const auto flown = [] { Order({3, 4, 5, 100, 6, 7, 8, 102, 103, 104}), StreamsI(3, 1), StreamsI(4, 1), StreamsI(5, 1), NotLoaded(0); };
  const Case cases[] = {
      {"round 20261224-0944: the last item with a vertex buffer is an Instancer2 item, and items without one stand behind it", flown, true, {5}},
      {"... without the third class it is DCS's for the item behind it, whose class is not seen", flown, false, {5}},
      {"... and without that item, no third class in the call at all", [] { Order({3, 4, 5, 6, 7, 8}), StreamsI(3, 1), StreamsI(4, 1), StreamsI(5, 1); }, false, {5}},
      {"one behind the next has a vertex buffer", [] { Order({3, 5, 6, 7, 8}), StreamsI(3, 1), StreamsI(5, 1), StreamsI(8, 1); }, false, {}},
      {"the next one has one slot, the last one left out had two", [] { Order({3, 5, 6, 7, 8}), StreamsI(3, 1), StreamsI(5, 2), StreamsI(6, 1), StreamsI(8, 1); }, false, {5}},
      {"none has a vertex buffer", [] { Order({3, 5, 6, 7, 8}); }, false, {}},
      {"a list that is not read", [] { Order({3, 5, 6, 7, 8}), StreamsI(5, 1), StreamsI(8, 1), P(g_it[5].sub + 0x10, g_iGeo[5] + 16 * 16); g_inside = {}; }, false, {5}},
      {"one that draws with what its shader has, between them", [] { Order({3, 5, 6, 8}), P(g_it[6].mat + 0x188, g_it[5].impl), P(g_it[6].item + 0xa8, static_cast<void*>(nullptr)), StreamsI(5, 1), StreamsI(8, 1); }, false, {5}},
  };
  for (const Case& c : cases) {
    const auto set = [&] { c.set(), g_vertIn = c.key; };
    const std::string what = std::string("empty items: what stays bound, both classes: ") + c.what;
    Go1();
    set();
    FrameV();
    bool right = !g_dead.load();
    for (int o : g_vOrder) right = right && (o >= 100 || Called(o) == (!(o & 1) || c.dcs.count(o)));
    Check(right, what.c_str());
    if (!right) {
      printf("   dead=%d dcs's:", g_dead.load());
      for (int i : g_calls) printf(" %d", i);
      printf("\n");
    }
    if (std::string(c.what).find("not read") != std::string::npos) continue;  // its bytes are no list the stand-in could draw with
    CheckV(set, 160);
    const bool same = Through() && !g_dead.load() && !g_vertOff.load();
    Check(same, (what + ": the check finds the call's end equal").c_str());
    if (!same) printf("   through=%d dead=%d off=%d\n", Through(), g_dead.load(), g_vertOff.load()), Dump();
  }
  // lists by chance: any order, zero to three slots, items DCS passes over
  uint32_t seed = 4711;
  const auto rnd = [&](uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
  int bad = 0, lists = 0, some = 0;
  for (; lists < 150 && bad < 3; ++lists) {
    const uint32_t was = seed;
    const uint64_t left = CheckV([&] {
      std::vector<int> o, v;
      for (int i = 0; i < 24; ++i) o.push_back(i);
      for (int i = 0; i < kV; ++i) v.push_back(100 + i);
      std::vector<int> all;
      for (size_t i = 0, k = 0; i < o.size() || k < v.size();)
        for (uint32_t run = 1 + rnd(6), cls = rnd(3); run; --run)
          if (cls ? i < o.size() : k < v.size()) all.push_back(cls ? o[i++] : v[k++]);
      Order(all);
      const uint32_t most = 1 + rnd(3);
      for (int i = 0; i < 24; ++i) StreamsI(i, rnd(3) ? static_cast<int>(rnd(most + 1)) : 0);
      for (int i = 0; i < kV; ++i) {
        Streams(i, rnd(2) ? static_cast<int>(rnd(most + 1)) : 0);
        if (!rnd(3)) NotLoaded(i);
      }
      g_vertIn = rnd(3) != 0;
    }, 60);
    some += left > 0;
    if (!Through() || g_dead.load() || g_vertOff.load()) ++bad, printf("   list %d (seed %u) through=%d dead=%d off=%d\n", lists, was, Through(), g_dead.load(), g_vertOff.load()), Dump();
  }
  Check(!bad && some > lists / 2, "empty items: what stays bound: 150 lists of both classes in any order: every call ends as DCS's");
  // the longest look: past kBehindMost items that set fewer slots the item is DCS's
  {
    Set();
    Order({}), StreamsI(5, 1);
    int on = 0;
    Walk w;
    for (int k = 0; k < 100; ++k) on += SetsSlotsOf(w, g_it[5].item, g_it[6 + k % 8].item, true) == kOn;
    Check(on == 100 && w.bindsOf == g_it[5].item && w.slots == 1, "empty items: what stays bound: an item keeps its own slots while others are looked past");
  }
  {  // planted: a call that sets a slot its item does not name. The check ends the lever and says whose buffer stayed
    CheckV([] { Order({3, 5, 6, 7, 8}), StreamsI(5, 1), P(g_it[5].sub + 0x10, g_iGeo[5]), g_vertIn = false; g_inside = [](int i) { g_iNow = i, SetupI(i); if (i == 5) g_vLists[g_it[5].impl].b = {g_iBuf[5][0]}; }; }, 160);
    const bool named = g_dead.load() && Say1("KILLED: the check: other slots at the end of a call") && Say1("other slots at the end: vb0 at the end: dcs ") && Say1(" of item=1, left out ") && Say1("other slots at the end: item=1 left_out");
    Check(named, "empty items: what stays bound: planted: a slot no item names ends the lever, and the log names the item");
    if (!named) Dump();
  }
  Prices();
  g_vBare = false, *StreamsOf() = streams, g_inside = {};
  Set();
}
void Read() {
  const std::vector<uint32_t> at = {kVertAt + 8}, b = {kType + 1};
  uint32_t w[16] = {};
  w[15] = 12345;  // never written by DCS
  const bool good = !Judge(at, b, w, 16, true) && Judge(at, b, w, 8, true) && Judge(at, b, w, 16);
  w[9] = 1;
  Check(good && Judge(at, b, w, 16, true), "third class: a record left out is judged by its own count, in its own buffer");
  Go1();
  bool well = true;
  const uint64_t read = c_places.load();
  for (int i = 0; i < 60; ++i) FrameV(), well = well && !g_dead.load();
  Check(well && c_places.load() > read && !c_lost.load() && !c_noCopy.load(), "third class: its records are read back beside the others' places");
  Words(static_cast<int>(Rec(3, 1)));
  for (int i = 0; i < 100 && !g_dead.load(); ++i) FrameV();
  Check(g_dead.load() && Say1("a count other than 0 under an item of the third class left out"), "third class: a record left out that has a count ends the lever");
}
void SplitV() {
  Go1();
  g_vertSplit = true, g_split = Split{};
  uint64_t wrong = 0, n[2] = {};
  FrameV();
  for (int f = 1; f < 4 * 32; ++f) {
    const uint64_t left = FrameV();
    const int off = f / 32 % 2;
    ++n[off], wrong += left != (off ? 4u : 9u);
  }
  FrameV();
  const Split s = g_split;
  Check(!wrong && s.kind == 1 && s.frames[0] == 60 && s.frames[1] == 60 && s.left[1] == 60 * 9 && s.left[0] == 60 * 4 && !g_dead.load(), "third class: split: 32 frames with it, 32 without, the other classes left out in both");
  if (wrong || s.frames[0] != 60) printf("   wrong=%llu frames=%llu/%llu left=%llu/%llu\n", LL(wrong), LL(s.frames[1]), LL(s.frames[0]), LL(s.left[1]), LL(s.left[0]));
  SayRun();
  Check(Say1("vert split frames=60/60") && Say1("vert frames="), "third class: its lines");
  g_vertSplit = false;
}
// [D3D] EmptyItemSkipLean: every decision and every place as without it, in frames whose items, textures and lists change; asked for once a tick.
struct Frame1 {
  std::vector<int> calls, vert;
  std::vector<void*> asked;
  uint64_t why[kRefuses], vWhy[kRefuses], place[3];
  bool dead;
};
Frame1 One() {
  const Acc was = g_acc;
  uint64_t p[3];
  std::copy(g_placeWhy, g_placeWhy + 3, p);
  FrameV();
  Frame1 f{g_calls, g_vCalls, g_asked, {}, {}, {}, g_dead.load()};
  for (int i = 0; i < kRefuses; ++i) f.why[i] = g_acc.why[i] - was.why[i], f.vWhy[i] = g_acc.vWhy[i] - was.vWhy[i];
  for (int i = 0; i < 3; ++i) f.place[i] = g_placeWhy[i] - p[i];
  return f;
}
void Lean() {
  Go1();
  const auto same = [](const Frame1& a, const Frame1& b) {
    return a.calls == b.calls && a.vert == b.vert && a.dead == b.dead && !memcmp(a.why, b.why, sizeof(a.why)) && !memcmp(a.vWhy, b.vWhy, sizeof(a.vWhy)) && !memcmp(a.place, b.place, sizeof(a.place)) &&
           std::set<void*>(a.asked.begin(), a.asked.end()) == std::set<void*>(b.asked.begin(), b.asked.end());
  };
  const int sec = g_leverLogSec.exchange(1000000);  // no line of the log in between: it begins the counts anew
  const bool timer = timercache::g_on.exchange(true);  // the tick is a count: it stands or goes on as said here
  uint32_t seed = 12345;
  const auto rnd = [&](uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
  auto* l = const_cast<eilist::List*>(g_list.load());
  int differ = 0, fewer = 0, frames = 0, left = 0;
  for (; frames < 3000 && !g_dead.load(); ++frames) {
    for (uint32_t k = rnd(4); k; --k) {  // what a frame may find changed
      const int i = static_cast<int>(rnd(kV)), j = static_cast<int>(rnd(kAll));
      switch (rnd(9)) {
        case 0: P(g_tex[rnd(kTexs)].b + 0x190, rnd(2) ? static_cast<void*>(g_tex) : nullptr); break;
        case 1: { FakeTex& t = g_tex[rnd(kTexs)]; *reinterpret_cast<int32_t*>(t.next + 0x40) = rnd(2) ? 5 : 4, P(t.next + 0x20, rnd(2) ? static_cast<void*>(g_tex) : nullptr); } break;
        case 2: Type(i, 0) = static_cast<int32_t>(rnd(3) ? kType + Rec(i, 0) : 77); break;
        case 3: g_table[j * 12] = rnd(3) ? static_cast<uint32_t>(j * 2) : 60 + rnd(9); break;
        case 4: l->reach[Place(j, 0) / 8] = rnd(3) ? (j & 1 ? 25.0f : 0.0f) : (j & 1 ? 0.0f : 0.0f); break;
        case 5: { const int64_t view = rnd(2) ? -1 : 3; memcpy(g_it[j].arr9, &view, 8), memcpy(g_vi[i].arr9, &view, 8); } break;
        case 6: g_it[j].item[0xa0] = rnd(2) != 0; break;
        case 7: P(g_tex[rnd(kTexs)].b, rnd(5) ? static_cast<void*>(g_texVt) : static_cast<void*>(g_vtVert)); break;
        default: g_it[j].impl[0x10] = rnd(4) != 0; break;
      }
    }
    const auto next = [] { timercache::g_refreshes.fetch_add(1); };
    g_lean = false, next();
    const Frame1 a = One();
    g_lean = true, next();
    const Frame1 b = One();
    differ += !same(a, b), fewer += b.asked.size() < a.asked.size(), left += static_cast<int>(b.why[kGo] + b.vWhy[kGo]);
    for (FakeTex& t : g_tex) if (Rd<void*>(t.b, 0) != g_texVt) P(t.b, g_texVt);
  }
  Check(!differ && fewer > frames / 4 && left > 3000 && frames == 3000 && !g_dead.load(), "cheaper look: 3000 frames, each with other textures, loads, types, reaches and items: every decision the same, the same textures asked for, repeats in one tick only once");
  if (differ || fewer <= frames / 4) printf("   differ=%d fewer=%d frames=%d left=%d dead=%d\n", differ, fewer, frames, left, g_dead.load()), printf("   flags=%08x again=%llu lean=%d/%d\n", HookFlagsWord(), LL(g_again), g_lean.load(), g_leanNow.load()), Dump();
  // the tick goes on: asked for and looked at again
  Go1();
  timercache::g_refreshes.fetch_add(1), g_lean = true;
  FrameV();
  const size_t in1 = g_asked.size();
  g_before = {};
  FrameV();
  const size_t in2 = g_asked.size();
  timercache::g_refreshes.fetch_add(1);
  FrameV();
  Check(in2 < in1 && g_asked.size() == in1, "cheaper look: in the next tick each texture is asked for again");
  // without the filter nobody answers the repeats
  g_hookFlags.hookMeasure = true;
  FrameV();
  const bool whole = g_asked.size() == (kV + kAll) * 2;
  g_hookFlags.hookMeasure = false;
  Check(whole, "cheaper look: with the filter measuring every request is made");
  bool bits = true;
  auto* q = const_cast<eilist::List*>(g_list.load());
  for (uint32_t p = 0; p < eilist::kMaxPlaces + 64; ++p)
    for (double d : {0.0, 24.0, 26.0, std::nan("")}) bits = bits && q->ProvenBy(p, d) == q->ProvenAt(p, d);
  Check(bits, "cheaper look: the reach alone says what the bit and the reach say, for every place");
  g_leanSplit = true, g_split = Split{};
  for (int f = 0; f < 4 * 32 + 1; ++f) FrameV();
  const Split s = g_split;
  g_leanSplit = false;
  Check(s.kind == 2 && s.frames[0] >= 58 && s.frames[1] >= 58 && s.left[0] * s.frames[1] == s.left[1] * s.frames[0], "cheaper look: split: with it and without, as many left out");
  g_lean = false;
  timercache::g_on = timer, g_leverLogSec = sec;
}
// ... and what the key takes out beside the look: the walk of cameras that are farther away, the guard's own count, one query of an interface.
void LeanRest() {
  uint32_t seed = 99;
  const auto rnd = [&](uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
  int differ = 0, held = 0, tried = 0;
  for (int f = 0; f < 4000; ++f) {
    eilist::List l;
    l.move = 25;
    for (uint32_t c = 1 + rnd(6); c; --c) {
      eilist::Cam x;
      x.k = Key(), x.layout = rnd(8) ? 1 : 2, x.k.lodZero[0] += static_cast<float>(rnd(40)), x.k.factor += rnd(8) ? 0.0f : 1.0f;
      x.blocks.assign(4, rnd(3) ? ~0u : ~(1u << rnd(32)));
      l.cams.push_back(x);
    }
    std::vector<uint32_t> bad(4, rnd(3) ? 0 : 1u << rnd(32)), fits(4, rnd(2) ? 0 : ~0u), in;
    for (uint32_t n = rnd(40); n; --n) in.push_back(rnd(128));
    double d[2] = {-1, -1};
    eilist::Why w[2], q[2];
    for (int lean = 0; lean < 2; ++lean) {
      eilist::g_lean = lean != 0;
      w[lean] = eilist::Usable(l, Key(), 1, in.data(), in.size(), bad, fits, &d[lean]), q[lean] = eilist::Usable(l, Key(), 1, in.data(), in.size(), bad, fits);
    }
    differ += w[0] != w[1] || q[0] != q[1] || memcmp(&d[0], &d[1], 8), held += w[0] == eilist::kOk, ++tried;
  }
  Check(!differ && held > 500 && held < tried - 500, "cheaper look: 4000 lists of cameras: the same answer, reason and distance");
  const auto calls = [](bool lean) {
    eilist::g_lean = lean;
    const uint64_t was = eiguard::Passes(lean);
    std::vector<std::thread> t;
    for (int i = 0; i < 3; ++i) t.emplace_back([] { for (int k = 0; k < 1000; ++k) eiguard::InHook in; });
    for (auto& x : t) x.join();
    return eiguard::Passes(lean) - was;
  };
  const uint64_t n = calls(true), one = eiguard::g_passes.load();
  { eiguard::InHook in; }
  Check(n == 3000 && eiguard::g_inHook.Count() == 0 && eiguard::g_passes.load() - one <= 1, "cheaper look: the guard's calls are all counted, whether on a lane or not");
  eilist::g_lean = false;
  ID3D11Device* dev = nullptr;
  rig::g.ctx->GetDevice(&dev);
  D3D11_BUFFER_DESC bd{64, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
  D3D11_TEXTURE2D_DESC td{8, 8, 1, 1, DXGI_FORMAT_R32_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
  ID3D11Buffer* b = nullptr;
  ID3D11Texture2D* t = nullptr;
  ID3D11UnorderedAccessView *bv = nullptr, *tv = nullptr;
  D3D11_UNORDERED_ACCESS_VIEW_DESC vd{DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER};
  vd.Buffer = {0, 16, D3D11_BUFFER_UAV_FLAG_RAW};
  dev->CreateBuffer(&bd, nullptr, &b), dev->CreateTexture2D(&td, nullptr, &t);
  if (b) dev->CreateUnorderedAccessView(b, &vd, &bv);
  if (t) dev->CreateUnorderedAccessView(t, nullptr, &tv);
  bool query = b && t && bv && tv && !eolive::BufIn(nullptr);
  if (query) {
    ID3D11Buffer *x = eolive::BufOf(bv), *y = eolive::BufIn(bv), *z = eolive::BufIn(tv), *o = eolive::BufOf(tv);
    query = x == b && y == b && !z && !o;
    eolive::Rel(x), eolive::Rel(y);
    b->AddRef(), query = query && b->Release() == 1;
  }
  Check(query, "cheaper look: a view's buffer is the same one without the query, a texture is none, and no reference is left");
  for (IUnknown* u : std::initializer_list<IUnknown*>{bv, tv, b, t, dev}) eolive::Rel(u);
}
void Joint();  // empty_item_joint_test.h
bool MakeV() {
  D3D11_BUFFER_DESC bd{kV * 2 * 32, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
  const bool made = SUCCEEDED(rig::g.dev->CreateBuffer(&bd, nullptr, &g_vBuf));
  bool all = made;
  for (auto*& b : g_vStream) all = all && SUCCEEDED(rig::g.dev->CreateBuffer(&bd, nullptr, &b));
  D3D11_TEXTURE2D_DESC td{4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  ID3D11Texture2D* t = nullptr;
  all = all && SUCCEEDED(rig::g.dev->CreateTexture2D(&td, nullptr, &t)) && SUCCEEDED(rig::g.dev->CreateShaderResourceView(t, nullptr, &g_vView));
  if (t) t->Release();
  return all;
}
void EndV() {
  g_lean = g_leanSplit = g_leanNow = false;
  g_vertIn = g_vertOff = g_vertSplit = false, g_vertRest = false, g_vertCall = true, g_vtKin[0] = nullptr;
  vslot::g_skip = nullptr, vslot::g_orig = nullptr;
}
void FreeV() {
  if (g_vBuf) g_vBuf->Release(), g_vBuf = nullptr;
  for (auto*& b : g_vStream)
    if (b) b->Release(), b = nullptr;
  if (g_vView) g_vView->Release(), g_vView = nullptr;
}
void Run(bool joint) {
  const bool all = MakeV();
  Check(all, "third class: its argument buffer");
  if (all && !joint) Items(), Table(), Twice(), EndState(), Mixed(), Read(), SplitV(), Lean(), LeanRest();
  if (all) Joint();
  EndV();
  g_phase = kOff, g_dead = false, g_tech = 2;
  LvEnd();
  g_gaveUp = false;
  FreeV();
}
}  // namespace vert
void Vert(bool joint) { vert::Run(joint); }
}  // namespace eiskiptest
