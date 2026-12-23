// Terrain shadow recorder, observe mode (terrain_rec.h; measure only):
// - Observe=0: nothing installed;
// - the item guard on hand-built DCS objects (a MetaMaterial item whose shader has a GeometryBinder, a MaterialBinder
//   and a MaterialParamsArrayBinder): stable on a repeat, changed by every input the binders and the material read
//   (a parameter value, a geometry object, the parameter-array buffer, an item field), unchanged by a sub-item byte
//   no parameter reads; refused for a context binder, a getter parameter (type 13), a texture that cannot be
//   predicted, and a broken pointer (contained fault);
// - the comparison: same guard and same state = exact, same guard and another state = a gap naming the component,
//   another guard = re-probed, applies without a draw compared without IA and arguments;
// - the sequence and the list through the real hook path (terrain render -> material vt[8] -> Apply) on a fake
//   renderable: same successor as the previous frame, calls in the renderable's list order.
#pragma once

namespace trectest {

using namespace trec;
using tcentest::Node;
using tcentest::FakeVar;

// fake binder vtables (only their identity matters)
void* g_vtGeo[8];
void* g_vtBase[8];
void* g_vtMpa[8];
void* g_vtCtx[8];
void* g_vtMat[16];
void* g_vtInst[16];

struct World {
  // shader (DX11Shader: +0xc8 handle table)
  uint8_t shader[0xd0] = {};
  std::vector<uint8_t> table = std::vector<uint8_t>(16 * 0x50, 0);
  // binders
  struct Binder {
    void** vt;
  } bGeo{g_vtGeo + 1}, bBase{g_vtBase + 1}, bMpa{g_vtMpa + 1}, bCtx{g_vtCtx + 1};
  // binder map: head + 3 nodes (geo, base, mpa) in order
  Node head, n[3];
  // shader sub-items
  uint8_t ssGeo[0x90] = {}, ssBase[0x20] = {}, ssMpa[0x90] = {};
  std::vector<uint8_t> geoRecs = std::vector<uint8_t>(0x98, 0);
  // BaseBinder parameter list: sentinel + 3 nodes
  uint8_t pHead[0x110] = {}, p[3][0x110] = {};
  // render sub-items and their arrays
  uint8_t rsGeo[0x60] = {}, rsBase[0x160] = {}, rsMpa[0x198] = {};
  uint8_t stream[0x10] = {}, streamObj[0x10] = {}, bufObj[0x10] = {};
  uint8_t vbObj[0x160] = {};  // the stream's buffer object: +0x130 the ID3D11Buffer, +0x150 the stride
  void* bufArr[1] = {bufObj};
  float floats[4] = {1, 2, 3, 4};
  float vec4[4][4] = {};
  uint8_t texPairs[2][16] = {};
  uint8_t mpaBuf[8] = {};
  // impl, material, item
  uint8_t impl[0x3d0] = {};
  uint8_t mat[0x190] = {};
  uint8_t subs[3 * 0x10] = {};
  uint8_t item[0x130] = {};
  uint8_t geomPtr[8] = {};

  template <typename T>
  static void Put(uint8_t* at, T v) {
    memcpy(at, &v, sizeof(v));
  }
  void Bind(int h, FakeVar& v) { Put(table.data() + h * 0x50 + 0x40, static_cast<uint8_t*>(v.raw)); }
  void Build(void* matVt) {
    Put(shader + 0xc8, table.data());
    // map: in order geo, base, mpa (root = base)
    n[1].Set(&n[0], &head, &n[2], false, &bBase, ssBase);
    n[0].Set(&head, &n[1], &head, false, &bGeo, ssGeo);
    n[2].Set(&head, &n[1], &head, false, &bMpa, ssMpa);
    head.Set(&n[0], &n[1], &n[2], true, nullptr, nullptr);
    Put(impl + 0x10, uint8_t{1});
    Put(impl + 0x48, shader);
    Put(impl + 0x3c8, &head);
    // geometry: one buffer record (handles +0x88 / +0x90), no stream records; one vertex stream entry
    Put(geoRecs.data() + 0x88, int64_t{3});
    Put(geoRecs.data() + 0x90, int64_t{-1});
    Put(ssGeo + 0x50, geoRecs.data());
    Put(ssGeo + 0x58, geoRecs.data() + 0x98);
    Put(stream, streamObj);
    Put(stream + 8, int64_t{0});
    Put(streamObj + 8, static_cast<uint8_t*>(vbObj));
    Put(vbObj + 0x150, uint32_t{8});
    Put(rsGeo + 0x08, stream);
    Put(rsGeo + 0x10, stream + 0x10);
    Put(rsGeo + 0x20, bufArr);
    Put(rsGeo + 0x50, uint32_t{7});
    // base: float idx 1, vec4 idx 0, texture pair idx 0 (null texture)
    uint8_t* nodes[3] = {p[0], p[1], p[2]};
    const int types[3] = {5, 8, 10}, idx[3] = {1, 0, 0};
    for (int i = 0; i < 3; ++i) {
      Put(nodes[i], i + 1 < 3 ? nodes[i + 1] : pHead);
      Put(nodes[i] + 0xc0, int32_t{types[i]});
      Put(nodes[i] + 0xb8, int64_t{i});
      Put(nodes[i] + 0xc4, int32_t{idx[i]});
      Put(nodes[i] + 0x108, int64_t{-1});
    }
    Put(pHead, p[0]);
    Put(ssBase + 0x10, pHead);
    Put(rsBase + 0x68, floats);
    Put(rsBase + 0xb0, &vec4[0][0]);
    Put(rsBase + 0xe0, &texPairs[0][0]);
    // mpa
    Put(ssMpa + 0x80, int64_t{5});
    Put(rsMpa + 0x190, mpaBuf);
    // item: renderItem at +0xa8 ([0] geometry, +0x18 sub-items), material code fields
    Put(subs + 0x00, rsGeo);
    Put(subs + 0x10, rsBase);
    Put(subs + 0x20, rsMpa);
    Put(item + 0xa8, geomPtr);
    Put(item + 0xa8 + 0x18, subs);
    Put(item + 0x24, uint32_t{11});
    Put(item + 0xd8, uint32_t{2});
    Put(mat, matVt);
    Put(mat + 0x188, impl);
  }
};

Env FakeEnv() {
  Env e;
  e.vtGeo = g_vtGeo + 1, e.vtSubGeo = nullptr, e.vtMatBind = g_vtBase + 1, e.vtMpa = g_vtMpa + 1;
  e.vtStatic = nullptr, e.vtMat = g_vtMat + 1, e.vtInst = g_vtInst + 1;
  e.texOk = false;
  return e;
}

void GuardTests() {
  g_plans.clear();
  Env e = FakeEnv();
  World w;
  w.Build(e.vtMat);
  Guard g1, g2;
  Check(ItemGuard(e, w.mat, w.item, 0, 0, g1) == kGOk && ItemGuard(e, w.mat, w.item, 0, 0, g2) == kGOk &&
            g1.hash == g2.hash && g1.nTex == 1 && g1.tex[0].tex == nullptr,
        "terrain rec: a MetaMaterial item with geometry, material and parameter-array binders is guarded; repeat = same");
  auto changes = [&](const char* what, auto mutate, auto restore) {
    mutate();
    Guard g;
    const int r = ItemGuard(e, w.mat, w.item, 0, 0, g);
    restore();
    Guard back;
    ItemGuard(e, w.mat, w.item, 0, 0, back);
    char msg[160];
    snprintf(msg, sizeof(msg), "terrain rec: guard changes with %s (and comes back)", what);
    Check(r == kGOk && g.hash != g1.hash && back.hash == g1.hash, msg);
  };
  changes("a float parameter value", [&] { w.floats[1] = 9; }, [&] { w.floats[1] = 2; });
  changes("a vec4 parameter value", [&] { w.vec4[0][3] = 5; }, [&] { w.vec4[0][3] = 0; });
  void* other = w.mpaBuf + 1;
  changes("the parameter-array buffer", [&] { World::Put(w.rsMpa + 0x190, other); },
          [&] { World::Put(w.rsMpa + 0x190, static_cast<void*>(w.mpaBuf)); });
  uint8_t obj2[0x10] = {};
  changes("a geometry buffer object", [&] { w.bufArr[0] = obj2; }, [&] { w.bufArr[0] = w.bufObj; });
  changes("the D3D vertex buffer behind the stream's buffer object (+0x130)",
          [&] { World::Put(w.vbObj + 0x130, reinterpret_cast<void*>(0x1234)); },
          [&] { World::Put(w.vbObj + 0x130, static_cast<void*>(nullptr)); });
  changes("the stride of the stream's buffer object (+0x150)", [&] { World::Put(w.vbObj + 0x150, uint32_t{12}); },
          [&] { World::Put(w.vbObj + 0x150, uint32_t{8}); });
  {  // the index buffer object behind [renderItem] and its D3D buffer (+0x28) / format (+0x3c)
    static uint8_t ibObj[0x40];
    memset(ibObj, 0, sizeof(ibObj));
    World::Put(w.geomPtr, static_cast<uint8_t*>(ibObj));
    Guard base;
    ItemGuard(e, w.mat, w.item, 0, 0, base);
    World::Put(ibObj + 0x28, reinterpret_cast<void*>(0x5678));
    Guard g2;
    ItemGuard(e, w.mat, w.item, 0, 0, g2);
    World::Put(ibObj + 0x28, static_cast<void*>(nullptr));
    World::Put(ibObj + 0x3c, uint32_t{4});
    Guard g3;
    ItemGuard(e, w.mat, w.item, 0, 0, g3);
    World::Put(w.geomPtr, static_cast<void*>(nullptr));
    Check(base.why == kGOk && g2.hash != base.hash && g3.hash != base.hash,
          "terrain rec: guard changes with the index buffer object's D3D buffer and format");
  }
  changes("an item field the material reads (+0x24)", [&] { World::Put(w.item + 0x24, uint32_t{12}); },
          [&] { World::Put(w.item + 0x24, uint32_t{11}); });
  {
    w.floats[3] = 42;  // index 3: no parameter reads it
    Guard g;
    ItemGuard(e, w.mat, w.item, 0, 0, g);
    w.floats[3] = 4;
    Check(g.hash == g1.hash, "terrain rec: a sub-item value no parameter reads leaves the guard unchanged");
  }
  {
    const uint64_t b0 = g_planBuilds;
    Guard again;
    ItemGuard(e, w.mat, w.item, 0, 0, again);
    Check(g_planBuilds == b0 && again.hash == g1.hash,
          "terrain rec: the shader's static guard plan is reused (no rebuild while its binder map is the same)");
  }
  {
    g_plans.clear();  // the tests below edit the binder map / parameter list in place (DCS does only on a reload)
    w.n[2].Set(&w.head, &w.n[1], &w.head, false, &w.bCtx, w.ssMpa);  // a context binder in the map
    Guard g;
    const int r = ItemGuard(e, w.mat, w.item, 0, 0, g);
    w.n[2].Set(&w.head, &w.n[1], &w.head, false, &w.bMpa, w.ssMpa);
    g_plans.clear();
    Check(r == kGContext, "terrain rec: a shader with a context binder is out of scope");
  }
  {
    g_plans.clear();
    World::Put(w.p[0] + 0xc0, int32_t{13});
    Guard g;
    const int r = ItemGuard(e, w.mat, w.item, 0, 0, g);
    World::Put(w.p[0] + 0xc0, int32_t{5});
    g_plans.clear();
    Check(r == kGVirtualParam, "terrain rec: a getter parameter (type 13) is not guardable");
  }
  {
    uint8_t tex[0x200] = {};
    World::Put(&w.texPairs[0][0], static_cast<void*>(tex));
    Guard g;
    const int r = ItemGuard(e, w.mat, w.item, 0, 0, g);
    World::Put(&w.texPairs[0][0], static_cast<void*>(nullptr));
    Check(r == kGTexture, "terrain rec: a texture whose view cannot be predicted refuses the guard");
  }
  {
    World::Put(w.subs + 0x10, reinterpret_cast<void*>(0x10));
    Guard g;
    const int r = ItemGuard(e, w.mat, w.item, 0, 0, g);
    World::Put(w.subs + 0x10, static_cast<void*>(w.rsBase));
    Check(r == kGFault, "terrain rec: a broken sub-item pointer is a contained fault");
  }
}

void CompareTests() {
  g_c = Counters{};
  g_recs.clear();
  g_gapNotes.clear();
  g_frame = 1;
  int m, it;
  Key k{&m, &it, 20, 0, 0};
  State s;
  s.full = true;
  for (int c = 0; c < kComps; ++c) s.c[c] = 100 + c;
  t_guard = 5;
  Finish(k, s);  // first seen
  Finish(k, s);  // exact
  State s2 = s;
  s2.c[kCSrv] = 999;
  Finish(k, s2);  // gap (srv)
  t_guard = 6;
  Finish(k, s);  // guard changed
  t_guard = 6;
  State s3 = s;
  s3.full = false;
  s3.c[kCIa] = 1;  // no draw: IA and arguments are not compared
  Finish(k, s3);
  Check(g_c.firstSeen == 1 && g_c.exact == 2 && g_c.gaps == 1 && g_c.gapComp[kCSrv] == 1 && g_c.guardChanged == 1 &&
            g_c.noDraw == 1 && g_gapNotes.size() == 1 && g_gapNotes[0].comps == (1 << kCSrv),
        "terrain rec: first seen, exact, a gap naming the SRVs, a changed guard, an apply without a draw");
  g_recs.clear();
}

// The hook path on a fake renderable: terrain render (shading 20) -> material vt[8] of each listed item -> Apply.
World* g_w = nullptr;
uint8_t g_pass[0x100];
void __fastcall FakeMatDraw(void*, void*, void*, void*) { ApplyHook(g_pass, 0, nullptr, 0); }
uint64_t __fastcall FakeApplyStock(uint8_t*, uint64_t, void*, uint64_t) { return 0; }
std::vector<void*> g_order;
uint8_t g_mats[4][0x190];
void __fastcall FakeTerrRender(void* self, int, void*, uint32_t) {
  for (void* item : g_order) MatHook(g_mats[0], item, nullptr, self);
}

void PathTests() {
  g_plans.clear();
  Env saved = g_env;
  g_env = FakeEnv();
  World w;
  w.Build(g_env.vtMat);
  memcpy(g_mats[0], w.mat, sizeof(w.mat));
  // the items share one guard source but are distinct keys (the guard hashes the item pointer)
  static uint8_t items[4][0x130];
  for (auto& i : items) memcpy(i, w.item, sizeof(w.item));
  // renderable list: 4 records of 0x68 bytes, item at +0x58
  static uint8_t recs[4 * 0x68];
  for (int i = 0; i < 4; ++i) World::Put(recs + i * 0x68 + 0x58, static_cast<void*>(items[i]));
  uint8_t renderable[0x60] = {};
  World::Put(renderable + 0x48, static_cast<uint8_t*>(recs));
  World::Put(renderable + 0x50, static_cast<uint8_t*>(recs + sizeof(recs)));
  // pass: one VS constant buffer (FX-managed)
  memset(g_pass, 0, sizeof(g_pass));
  static tcentest::FakeCb cb(32);
  static void* fx[1] = {cb.raw};
  static uint8_t dep[0x20], vs[0x80];
  static int vsObj;
  memset(dep, 0, sizeof(dep));
  memset(vs, 0, sizeof(vs));
  const uint32_t one = 1;
  memcpy(dep + 4, &one, 4);
  void** pf = fx;
  memcpy(dep + 8, &pf, 8);
  static void* bound[1] = {&cb};
  void** pb = bound;
  memcpy(dep + 0x10, &pb, 8);
  void* v = &vsObj;
  memcpy(vs + 0x18, &v, 8);
  memcpy(vs + 0x20, &one, 4);
  uint8_t* d = dep;
  memcpy(vs + 0x28, &d, 8);
  uint8_t* bv = vs;
  memcpy(g_pass + 0xc0, &bv, 8);

  g_terrOrig = &FakeTerrRender;
  g_matOrig = &FakeMatDraw;
  g_applyOrig = &FakeApplyStock;
  g_c = Counters{};
  g_recs.clear();
  g_seqNow.clear(), g_seqPrev.clear(), g_succPrev.clear();
  std::atomic<uint64_t> frame{10};
  g_frameSrc = &frame;
  g_frame = ~0ull;
  g_rt = GetCurrentThreadId();
  g_on = true;
  g_observe = true;
  auto runFrame = [&](std::vector<void*> order) {
    g_order = std::move(order);
    TerrHook(renderable, 20, nullptr, 0);
    frame++;
  };
  runFrame({items[0], items[1], items[2], items[3]});
  runFrame({items[0], items[1], items[2], items[3]});
  Check(g_c.itemCalls == 8 && g_c.guardWhy[kGOk] == 8 && g_c.firstSeen == 4 && g_c.exact == 4 && g_c.gaps == 0 &&
            g_c.seqPairs == 3 && g_c.seqSame == 3 && g_c.listCalls == 8 && g_c.listInOrder == 8,
        "terrain rec: two equal frames through the hooks: 4 first seen, 4 exact, 0 gaps, same successors, list order");
  // the CB bytes change but no guard input does: a gap on the FX CB bytes
  cb.backing[0] = 0x55;
  runFrame({items[0], items[2]});  // item 1 and 3 filtered out by DCS this frame
  Check(g_c.gaps == 2 && g_c.gapComp[kCCbBytes] == 2 && g_c.seqPairs == 4 && g_c.seqSame == 3 && g_c.listInOrder == 10,
        "terrain rec: a state change the guards did not see is a gap (CB bytes); a skipped item breaks the run; "
        "the calls stay an in-order subsequence of the list");
  // shading out of scope (G-buffer): nothing observed
  const uint64_t calls = g_c.itemCalls;
  g_order = {items[0]};
  TerrHook(renderable, 0, nullptr, 0);
  Check(g_c.itemCalls == calls, "terrain rec: a G-buffer terrain call is not observed (shadow passes only)");
  g_on = false;
  g_recs.clear();
  g_env = saved;
}


// ---------------------------------------------------------------------------
// Replay bench (WARP): a fake terrain pass whose items draw real indexed triangles through the real hooks; stock and
// replayed frames compared byte for byte.
// ---------------------------------------------------------------------------
namespace bench {
constexpr int kItems = 12, kW = 64, kH = 64;
struct Rig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11Texture2D* rt[2] = {};
  ID3D11RenderTargetView* rtv[2] = {};
  ID3D11Texture2D* staging = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer* vb = nullptr;
  ID3D11Buffer* vb2 = nullptr;  // another geometry (the same buffer object given another D3D buffer)
  ID3D11Buffer* ib = nullptr;
  ID3D11Buffer* cbuf = nullptr;  // the FX constant buffer's D3D buffer
  bool ok = false;
};
Rig g;
tcentest::FakeCb* g_cb = nullptr;  // the FX constant buffer (backing 32 bytes)
uint8_t g_vsBlk[0x80], g_psBlk[0x80], g_dep[0x20];
void* g_fx[1];
void* g_bound[1];
uint8_t g_passBlk[0x100];
std::vector<uint8_t> g_renderer(0x2200, 0);
int g_vsObj, g_psObj;
World* g_worlds = nullptr;
uint8_t g_ctxObj[0x380];
std::vector<int> g_orderIdx;
uint64_t g_applies = 0, g_draws = 0, g_texCalls = 0;
bool g_altViewport = false;  // another view of the same target (another viewport)
bool g_altViewportInCall = false;  // the pass changes the viewport inside the call (after the call's identity)
bool g_extraCallFirst = false;     // another terrain call (other target) earlier in the frame
int g_inCallTarget = -1;           // the pass binds this target inside the call (after the call's identity)
ID3D11Buffer* g_viewCb[2] = {};  // the pass's VS b7 (DCS keeps two cPerView buffers); none bound when null
int g_viewSel = 0;
ID3D11ShaderResourceView* g_passSrv = nullptr;  // the pass's PS t100 (DCS binds pass globals up to t123)
// item 0's Apply binds this at PS t5 and no other item's does: the others find it left over (no shader reads it);
// the pass unbinds t5 before the call (round h, 2026-12-06: such leftovers failed every flush check)
ID3D11ShaderResourceView* g_leftSrv = nullptr;
int g_offAfter = -1;  // FakeTerr switches the recorder off after this many items (review G-05)
int g_cur = 0;  // the item being drawn (FakeDraw takes its vertex buffer from the item's buffer object)
// the effect: a timer at +0x140, numeric variables (os, col) in the FX CB, a texture variable
uint8_t g_eff[0x150];
FakeVar g_varOs, g_varCol, g_varTex, g_varBuf, g_varUav;
uint8_t g_bufObj[0x60];               // a buffer object: +0x30 its SRV (stand-in pointer)
uint8_t g_curShader[0x1c0];           // renderer+0xe0: the current shader object (+0x1b0 = its stream count)
// DX11Shader slot 12 (buffer): the UAV variable (+0x48) if the shader has one, else the SRV one (+0x40) [V 0x1fb40]
uint64_t __fastcall FakeSetBuf(void* sh, uint64_t h, uint64_t obj, uint64_t, uint64_t, uint64_t) {
  uint8_t* table = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(sh) + 0xc8);
  uint8_t* uav = *reinterpret_cast<uint8_t**>(table + h * 0x50 + 0x48);
  uint8_t* srv = *reinterpret_cast<uint8_t**>(table + h * 0x50 + 0x40);
  uint8_t* var = uav ? uav : srv;
  if (var) **reinterpret_cast<void***>(var + 8) = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(obj) + 0x30);
  return 0;
}
void* g_shVt[80];
void* g_texVt[32];
struct FakeTex {
  void** vt;
  int id;
};
FakeTex g_tex[kItems];
uint64_t __fastcall FakeTexReq(void*, uint64_t) {
  g_texCalls++;
  return 0;
}
// DX11Shader slot 17 (vector setter): the variable's data, the buffer's dirty bit, the stamp (as 0x61e30 does)
uint64_t __fastcall FakeSetVec(void* sh, uint64_t h, uint64_t p, uint64_t, uint64_t, uint64_t) {
  uint8_t* table = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(sh) + 0xc8);
  uint8_t* var = *reinterpret_cast<uint8_t**>(table + h * 0x50 + 0x40);
  memcpy(*reinterpret_cast<uint8_t**>(var + 8), reinterpret_cast<void*>(p), 16);
  (*reinterpret_cast<uint8_t**>(var + 0x48))[0x5c] |= 1;
  *reinterpret_cast<uint64_t*>(var + 0x40) = *reinterpret_cast<uint64_t*>(*reinterpret_cast<uint8_t**>(var + 0x38) + 0x140);
  return 0;
}
// DX11Shader slot 14 (texture): the streaming request, then the resource variable
uint64_t __fastcall FakeSetTex(void* sh, uint64_t h, uint64_t tex, uint64_t, uint64_t sizePtr, uint64_t) {
  auto* t = reinterpret_cast<FakeTex*>(tex);
  reinterpret_cast<uint64_t(__fastcall*)(void*, uint64_t)>(t->vt[23])(t, *reinterpret_cast<uint64_t*>(sizePtr));
  uint8_t* table = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(sh) + 0xc8);
  uint8_t* var = *reinterpret_cast<uint8_t**>(table + h * 0x50 + 0x40);
  **reinterpret_cast<void***>(var + 8) = t;
  return 0;
}

const char* kVs =
    "cbuffer C : register(b0) { float4 os; float4 col; float4 fa; };"  // fa: a frame variable no item writes
    "cbuffer V : register(b7) { float4 view; };"  // bound by the pass (DCS's cPerView), zero when unbound
    "struct O { float4 p : SV_Position; float4 c : COLOR; };"
    "O main(float2 p : POSITION) { O o; o.p = float4(p * os.zw + os.xy, 0, 1); o.c = col + view + fa; return o; }";
const char* kPs =
    "cbuffer C : register(b0) { float4 os; float4 col; float4 fa; };"
    "float4 main(float4 p : SV_Position, float4 c : COLOR) : SV_Target { return c * float4(1, 1, 1, 1) + col * 0; }";

bool Compile(const char* src, const char* target, ID3DBlob** out) {
  ID3DBlob* err = nullptr;
  static auto compile = [] {
    HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
    return dll ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dll, "D3DCompile")) : nullptr;
  }();
  if (!compile) return false;
  const HRESULT hr = compile(src, strlen(src), nullptr, nullptr, nullptr, "main", target, 0, 0, out, &err);
  if (err) err->Release();
  return SUCCEEDED(hr);
}
D3D_DRIVER_TYPE g_driver = D3D_DRIVER_TYPE_WARP;  // a bench asks for the GPU
bool Create() {
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (!g.dev && FAILED(D3D11CreateDevice(nullptr, g_driver, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g.dev, nullptr,
                               &g.ctx)))
    return false;
  D3D11_TEXTURE2D_DESC td = {};
  td.Width = kW, td.Height = kH, td.MipLevels = 1, td.ArraySize = 1, td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1, td.Usage = D3D11_USAGE_DEFAULT, td.BindFlags = D3D11_BIND_RENDER_TARGET;
  for (int i = 0; i < 2; ++i)
    if (FAILED(g.dev->CreateTexture2D(&td, nullptr, &g.rt[i])) ||
        FAILED(g.dev->CreateRenderTargetView(g.rt[i], nullptr, &g.rtv[i])))
      return false;
  td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  if (FAILED(g.dev->CreateTexture2D(&td, nullptr, &g.staging))) return false;
  ID3DBlob *vsb = nullptr, *psb = nullptr;
  if (!Compile(kVs, "vs_5_0", &vsb) || !Compile(kPs, "ps_5_0", &psb)) return false;
  g.dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &g.vs);
  g.dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &g.ps);
  D3D11_INPUT_ELEMENT_DESC ie = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
  g.dev->CreateInputLayout(&ie, 1, vsb->GetBufferPointer(), vsb->GetBufferSize(), &g.il);
  vsb->Release(), psb->Release();
  const float verts[6] = {0, 0, 1, 0, 0.5f, 1};
  const uint16_t idx[3] = {0, 2, 1};
  D3D11_BUFFER_DESC bd = {};
  bd.Usage = D3D11_USAGE_DEFAULT;
  D3D11_SUBRESOURCE_DATA sd = {};
  bd.ByteWidth = sizeof(verts), bd.BindFlags = D3D11_BIND_VERTEX_BUFFER, sd.pSysMem = verts;
  g.dev->CreateBuffer(&bd, &sd, &g.vb);
  const float verts2[6] = {0, 0.2f, 1, 0.8f, 0.1f, 1};
  sd.pSysMem = verts2;
  g.dev->CreateBuffer(&bd, &sd, &g.vb2);
  bd.ByteWidth = sizeof(idx), bd.BindFlags = D3D11_BIND_INDEX_BUFFER, sd.pSysMem = idx;
  g.dev->CreateBuffer(&bd, &sd, &g.ib);
  bd.ByteWidth = 48, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  g.dev->CreateBuffer(&bd, nullptr, &g.cbuf);
  g.ok = g.vs && g.ps && g.il && g.vb && g.ib && g.cbuf;
  return g.ok;
}
void Destroy() {
  for (IUnknown* u : std::initializer_list<IUnknown*>{g.rtv[0], g.rtv[1], g.rt[0], g.rt[1], g.staging, g.vs, g.ps,
                                                      g.il, g.vb, g.vb2, g.ib, g.cbuf})
    if (u) u->Release();
  if (g.ctx) g.ctx->ClearState(), g.ctx->Release();
  if (g.dev) g.dev->Release();
  g = Rig{};
}
std::vector<uint8_t> Read(int t) {
  g.ctx->CopyResource(g.staging, g.rt[t]);
  D3D11_MAPPED_SUBRESOURCE m = {};
  std::vector<uint8_t> out(kW * kH * 4);
  if (SUCCEEDED(g.ctx->Map(g.staging, 0, D3D11_MAP_READ, 0, &m))) {
    for (int y = 0; y < kH; ++y) memcpy(&out[y * kW * 4], static_cast<uint8_t*>(m.pData) + y * m.RowPitch, kW * 4);
    g.ctx->Unmap(g.staging, 0);
  }
  return out;
}

// DCS's Apply, reduced: upload the FX CB if dirty, bind shaders and the CB.
uint64_t __fastcall FakeApply(uint8_t*, uint64_t, void*, uint64_t) {
  g.ctx->UpdateSubresource(g.cbuf, 0, nullptr, g_cb->backing.data(), 0, 0);
  g_cb->raw[0x5c] &= ~1;  // clean after the upload
  (*reinterpret_cast<uint64_t*>(g_eff + 0x140))++;
  g.ctx->VSSetShader(g.vs, nullptr, 0);
  g.ctx->PSSetShader(g.ps, nullptr, 0);
  g.ctx->VSSetConstantBuffers(0, 1, &g.cbuf);
  g.ctx->PSSetConstantBuffers(0, 1, &g.cbuf);
  if (g_leftSrv && g_cur == 0) g.ctx->PSSetShaderResources(5, 1, &g_leftSrv);
  g_applies++;
  return 0;
}
// DCS's draw (slot 35), reduced: IA then DrawIndexed(prim 4: 3 * count, 3 * start).
uint64_t __fastcall FakeDraw(void*, uint64_t, uint64_t, uint64_t prim, uint64_t start, uint64_t count, uint64_t, uint64_t) {
  UINT stride = 8, off = 0;
  ID3D11Buffer* vb = *reinterpret_cast<ID3D11Buffer**>(g_worlds[g_cur].vbObj + 0x130);
  g.ctx->IASetInputLayout(g.il);
  g.ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off);
  g.ctx->IASetIndexBuffer(g.ib, DXGI_FORMAT_R16_UINT, 0);
  g.ctx->IASetPrimitiveTopology(static_cast<D3D11_PRIMITIVE_TOPOLOGY>(prim));
  g.ctx->DrawIndexed(static_cast<UINT>(count) * 3, static_cast<UINT>(start) * 3, 0);
  g_draws++;
  return 0;
}
// The material's vt[8]: the item's values into the FX CB backing (from its parameter float, a guard input), Apply,
// draw.
void __fastcall FakeMat(void*, void* item, void*, void*) {
  int i = 0;
  while (i < kItems && g_worlds[i].item != item) ++i;
  g_cur = i;
  float v[8] = {-0.95f + 0.12f * i, -0.6f + 0.07f * i, 0.5f, 0.9f, static_cast<float>(i) / kItems,
                g_worlds[i].floats[1] / 10.0f, 0.5f, 1.0f};
  uint8_t* sh = g_worlds[i].shader;  // through the shader's vtable, as DCS's binders do
  auto** vt = *reinterpret_cast<void***>(sh);
  using Set = uint64_t(__fastcall*)(void*, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
  reinterpret_cast<Set>(vt[17])(sh, 8, reinterpret_cast<uint64_t>(&v[0]), 0, 0, 0);
  reinterpret_cast<Set>(vt[17])(sh, 9, reinterpret_cast<uint64_t>(&v[4]), 0, 0, 0);
  uint64_t size = 1000 + i;
  reinterpret_cast<Set>(vt[14])(sh, 10, reinterpret_cast<uint64_t>(&g_tex[i]), static_cast<uint64_t>(-1),
                                reinterpret_cast<uint64_t>(&size), 0);
  reinterpret_cast<Set>(vt[12])(sh, 11, reinterpret_cast<uint64_t>(&g_bufObj), 0, 0, 0);
  ApplyHook(g_passBlk, 0, nullptr, 0);
  DrawHook(g_renderer.data(), 0, 0, 4, 0, 1, 0, 0);
}
void __fastcall FakeTerr(void* self, int, void*, uint32_t) {
  if (g_altViewportInCall) {
    D3D11_VIEWPORT vp = {8, 4, kW - 16, kH - 8, 0, 1};
    g.ctx->RSSetViewports(1, &vp);
  }
  if (g_inCallTarget >= 0) g.ctx->OMSetRenderTargets(1, &g.rtv[g_inCallTarget], nullptr);
  int n = 0;
  for (int i : g_orderIdx) {
    MatHook(g_worlds[i].mat, g_worlds[i].item, g_ctxObj, self);
    if (n++ == g_offAfter) trec::g_on = false;  // the recorder switched off in the middle of the call (Quiesce)
  }
}

std::vector<uint8_t> Frame(std::atomic<uint64_t>& frame, uint8_t* renderable, int target, bool replay) {
  g_replay = replay;
  const float clear[4] = {0, 0, 0, 0};
  if (g_extraCallFirst) {  // a call DCS makes on another target before ours (a cascade drawn this frame only)
    g.ctx->ClearRenderTargetView(g.rtv[1 - target], clear);
    g.ctx->OMSetRenderTargets(1, &g.rtv[1 - target], nullptr);
    D3D11_VIEWPORT vp = {0, 0, kW, kH, 0, 1};
    g.ctx->RSSetViewports(1, &vp);
    TerrHook(renderable, 20, nullptr, 0);
  }
  g.ctx->ClearRenderTargetView(g.rtv[target], clear);
  g.ctx->OMSetRenderTargets(1, &g.rtv[target], nullptr);
  D3D11_VIEWPORT vp = {0, 0, kW, kH, 0, 1};
  if (g_altViewport) vp = {8, 4, kW - 16, kH - 8, 0, 1};
  g.ctx->RSSetViewports(1, &vp);
  ID3D11Buffer* view = g_viewCb[g_viewSel];
  g.ctx->VSSetConstantBuffers(7, 1, &view);  // the pass's binding, before the terrain call
  g.ctx->PSSetShaderResources(100, 1, &g_passSrv);
  if (g_leftSrv) {
    ID3D11ShaderResourceView* none = nullptr;
    g.ctx->PSSetShaderResources(5, 1, &none);
  }
  TerrHook(renderable, 20, nullptr, 0);
  frame++;
  return Read(target);
}
}  // namespace bench

void ReplayBenchTests() {
  using namespace bench;
  // pure: the renderer's primitive table
  {
    D3D11_PRIMITIVE_TOPOLOGY t;
    UINT c, s;
    const bool a = PrimCounts(4, 5, 2, &t, &c, &s) && t == 4 && c == 15 && s == 6;
    const bool b = PrimCounts(5, 3, 0, &t, &c, &s) && c == 5 && s == 0 && PrimCounts(3, 0, 2, &t, &c, &s) && c == 0 && s == 3;
    const bool d = PrimCounts(2, 4, 1, &t, &c, &s) && c == 8 && s == 2 && PrimCounts(1, 7, 3, &t, &c, &s) && c == 7 &&
                   !PrimCounts(19, 1, 0, &t, &c, &s) && !PrimCounts(6, 1, 0, &t, &c, &s);
    Check(a && b && d, "terrain rec replay: the renderer's primitive table (lists, strips, unsupported patch types)");
  }
  if (!Create()) {
    Destroy();
    QvSkip("terrain rec replay bench: WARP device not available\n");
    return;
  }
  Env saved = g_env;
  g_env = FakeEnv();
  g_plans.clear();
  g_sentPeriod = 0;  // exact skip counts below; the sentinel has its own test
  static World worlds[kItems];
  g_worlds = worlds;
  for (World& w : worlds) w.Build(g_env.vtMat);
  static tcentest::FakeCb cb(48);
  g_cb = &cb;
  void* d3d = g.cbuf;
  memcpy(cb.raw + 0x10, &d3d, 8);
  memset(g_eff, 0, sizeof(g_eff));
  g_varOs.Numeric(cb, 0), g_varCol.Numeric(cb, 16), g_varTex.Resource();
  for (FakeVar* v : {&g_varOs, &g_varCol, &g_varTex}) World::Put(v->raw + 0x38, static_cast<uint8_t*>(g_eff));
  for (auto& x : g_shVt) x = nullptr;
  g_shVt[1 + 17] = reinterpret_cast<void*>(&FakeSetVec);
  g_shVt[1 + 14] = reinterpret_cast<void*>(&FakeSetTex);
  g_shVt[1 + 12] = reinterpret_cast<void*>(&FakeSetBuf);
  g_varBuf.Resource(), g_varUav.Resource();
  memset(g_bufObj, 0, sizeof(g_bufObj));
  World::Put(g_bufObj + 0x30, reinterpret_cast<void*>(0xb0f));
  memset(g_curShader, 0, sizeof(g_curShader));
  World::Put(g_curShader + 0x1b0, uint64_t{1});
  World::Put(g_renderer.data() + 0xe0, static_cast<uint8_t*>(g_curShader));
  for (auto& x : g_texVt) x = nullptr;
  g_texVt[23] = reinterpret_cast<void*>(&FakeTexReq);
  for (int i = 0; i < kItems; ++i) {
    g_tex[i] = FakeTex{g_texVt, i};
    World::Put(worlds[i].shader, static_cast<void*>(&g_shVt[1]));
    World::Put(worlds[i].vbObj + 0x130, static_cast<void*>(g.vb));
    worlds[i].Bind(8, g_varOs), worlds[i].Bind(9, g_varCol), worlds[i].Bind(10, g_varTex), worlds[i].Bind(11, g_varBuf);
  }
  // pass blocks: VS and PS with one CB dependency (slot 0) on the FX CB
  memset(g_passBlk, 0, sizeof(g_passBlk)), memset(g_vsBlk, 0, sizeof(g_vsBlk)), memset(g_psBlk, 0, sizeof(g_psBlk));
  memset(g_dep, 0, sizeof(g_dep));
  g_fx[0] = cb.raw, g_bound[0] = g.cbuf;
  const uint32_t one = 1;
  memcpy(g_dep + 4, &one, 4);
  void** pf = g_fx;
  void** pb = g_bound;
  memcpy(g_dep + 8, &pf, 8), memcpy(g_dep + 0x10, &pb, 8);
  void* vo = &g_vsObj;
  void* po = &g_psObj;
  uint8_t* dp = g_dep;
  memcpy(g_vsBlk + 0x18, &vo, 8), memcpy(g_vsBlk + 0x20, &one, 4), memcpy(g_vsBlk + 0x28, &dp, 8);
  memcpy(g_psBlk + 0x18, &po, 8), memcpy(g_psBlk + 0x20, &one, 4), memcpy(g_psBlk + 0x28, &dp, 8);
  uint8_t* bv = g_vsBlk;
  uint8_t* bp = g_psBlk;
  memcpy(g_passBlk + 0xc0, &bv, 8), memcpy(g_passBlk + 0xc8, &bp, 8);
  memcpy(g_renderer.data() + 0x30, &g.ctx, 8);
  // renderable list of the items
  static uint8_t recs[kItems * 0x68];
  for (int i = 0; i < kItems; ++i) World::Put(recs + i * 0x68 + 0x58, static_cast<void*>(worlds[i].item));
  static uint8_t renderable[0x60];
  World::Put(renderable + 0x48, static_cast<uint8_t*>(recs));
  World::Put(renderable + 0x50, static_cast<uint8_t*>(recs + sizeof(recs)));
  g_orderIdx.clear();
  for (int i = 0; i < kItems; ++i) g_orderIdx.push_back(i);

  g_terrOrig = &FakeTerr;
  g_matOrig = &FakeMat;
  g_applyOrig = &FakeApply;
  g_drawOrig = reinterpret_cast<DrawFn>(&FakeDraw);
  g_testRingMode = defrec::CbMode::kUpdatePlain;
  g_inlineAll = true;  // part 1: every guarded item skipped, runs recorded inline
  g_workerOff = true;
  ReleaseInline();
  g_items.clear();
  g_recs.clear();
  g_seqNow.clear(), g_seqPrev.clear(), g_succPrev.clear();
  g_c = Counters{};
  g_r = ReplayCounters{};
  std::atomic<uint64_t> frame{100};
  g_frameSrc = &frame;
  g_frame = ~0ull;
  g_rt = GetCurrentThreadId();
  g_on = true;
  g_observe = true;
  g_ctx = nullptr;

  const std::vector<uint8_t> ref = Frame(frame, renderable, 0, false);  // stock reference (no packets yet)
  bool nonEmpty = false;
  for (size_t i = 3; i < ref.size(); i += 4) nonEmpty |= ref[i] != 0;
  const std::vector<uint8_t> probe = Frame(frame, renderable, 0, true);  // replay on: everything probed, drawn stock
  const uint64_t drawsBefore = g_draws;
  const std::vector<uint8_t> rep = Frame(frame, renderable, 0, true);    // every item from one list
  Check(nonEmpty && probe == ref && g_r.pkWhy[kPkOk] == static_cast<uint64_t>(kItems),
        "terrain rec replay: the probe frame draws stock and keeps one packet per item");
  Check(rep == ref && g_draws == drawsBefore && g_r.skipped == static_cast<uint64_t>(kItems) && g_r.flushes == 1 &&
            g_r.lenHist[2] == 1 && g_r.lateStock == 0,
        "terrain rec replay: a frame drawn entirely from one list equals stock byte for byte (DCS drew nothing)");
  // a guard input changes in the middle: the run before it is flushed, the item drawn stock (and re-probed), the rest
  // replayed; the image equals a stock frame of the same inputs
  worlds[5].floats[1] = 7;
  const std::vector<uint8_t> ref2 = Frame(frame, renderable, 0, false);
  g_r = ReplayCounters{};
  const uint64_t d0 = g_draws;
  const std::vector<uint8_t> rep2 = Frame(frame, renderable, 0, true);
  Check(rep2 == ref2 && ref2 != ref && g_draws - d0 == 1 && g_r.flushes == 2 && g_r.skipped == kItems - 1,
        "terrain rec replay: a changed guard mid-run: run flushed before the stock item, the rest replayed, = stock");
  Check(g_c.stateChanged >= 1 && g_c.stateChangedSeen == g_c.stateChanged && g_c.gaps == 0,
        "terrain rec observe: a draw whose state changed is an occasion, seen by the guard (audit C2: a GUARD GAPS 0 "
        "without occasions is reported as not tested)");
  const std::vector<uint8_t> rep2b = Frame(frame, renderable, 0, true);  // item 5 re-probed: all replayed again
  Check(rep2b == ref2 && g_r.skipped == kItems - 1 + kItems, "terrain rec replay: the re-probed item replays next frame");
  // another target bound (the packets' targets do not match): the skipped items are drawn by DCS, late and in order
  // (bound inside the call: a target bound before it is another call identity, with records of its own)
  const std::vector<uint8_t> ref3 = Frame(frame, renderable, 1, false);
  g_r = ReplayCounters{};
  const uint64_t d1 = g_draws;
  {
    const float clear[4] = {0, 0, 0, 0};
    g.ctx->ClearRenderTargetView(g.rtv[1], clear);
  }
  g_inCallTarget = 1;
  Frame(frame, renderable, 0, true);
  g_inCallTarget = -1;
  const std::vector<uint8_t> rep3 = Read(1);
  Check(rep3 == ref3 && g_r.lateStock == 1 && g_r.lateStockItems == static_cast<uint64_t>(kItems) &&
            g_draws - d1 == static_cast<uint64_t>(kItems),
        "terrain rec replay: other targets than the packets': DCS draws the skipped items late, in order, = stock");
  // an item DCS's filters drop this frame: the run simply goes on (no gap in what is drawn)
  g_orderIdx.erase(g_orderIdx.begin() + 3);
  const std::vector<uint8_t> ref4 = Frame(frame, renderable, 0, false);
  const std::vector<uint8_t> rep4 = Frame(frame, renderable, 0, true);
  Check(rep4 == ref4, "terrain rec replay: an item missing this frame: the others replayed in order, = stock");

  // the effect after a replayed frame = after a stock frame: CB backing, the texture variable, stamps refreshed, and
  // the same streaming requests (poisoned before the replayed frame, so only the restore can bring them back)
  {
    Frame(frame, renderable, 0, false);
    const std::vector<uint8_t> bStock = cb.backing;
    void* texStock = g_varTex.slot;
    const uint64_t t0 = g_texCalls;
    Frame(frame, renderable, 0, false);
    const uint64_t perStock = g_texCalls - t0;
    memset(cb.backing.data(), 0xab, 32);  // what the items write (os, col); fa (a frame variable) is not theirs
    g_varTex.slot = nullptr;
    World::Put(g_varCol.raw + 0x40, uint64_t{0});
    g_r = ReplayCounters{};
    const uint64_t t1 = g_texCalls, d2 = g_draws;
    const std::vector<uint8_t> img = Frame(frame, renderable, 0, true);
    const uint64_t timer = *reinterpret_cast<uint64_t*>(g_eff + 0x140);
    Check(g_draws == d2 && g_r.skipped == g_orderIdx.size() && img == ref4,
          "terrain rec replay: the restore check frame is fully replayed (and = stock)");
    Check(cb.backing == bStock && (cb.raw[0x5c] & 1) && g_varTex.slot == texStock &&
              *reinterpret_cast<uint64_t*>(g_varCol.raw + 0x40) == timer,
          "terrain rec replay: after a replayed run the effect is as stock leaves it (CB backing dirty with the last "
          "item's bytes, the texture variable, the stamps)");
    Check(g_texCalls - t1 == perStock && perStock == g_orderIdx.size(),
          "terrain rec replay: every skipped item's texture streaming request is still made");
    bool vtBack = true;
    for (World& w : worlds) vtBack = vtBack && *reinterpret_cast<void**>(w.shader) == &g_shVt[1];
    Check(vtBack, "terrain rec replay: every shader object has DCS's vtable back after its probe");
  }
  // audit T2: a frame variable in the same constant buffer (fa, set by the pass, read by the shader, written by no
  // item). The probe's copies carry its old value: a skip must see it changed; the restore must not write it.
  {
    const float fa0[4] = {0, 0, 0, 0}, fa1[4] = {0.125f, 0, 0, 0};
    Frame(frame, renderable, 0, true);  // records with fa = 0
    const std::vector<uint8_t> ref0 = Frame(frame, renderable, 0, false);
    memcpy(cb.backing.data() + 32, fa1, 16);  // the pass sets the frame variable
    const std::vector<uint8_t> ref1 = Frame(frame, renderable, 0, false);
    memcpy(cb.backing.data() + 32, fa1, 16);
    g_r = ReplayCounters{};
    const uint64_t d3 = g_draws;
    const std::vector<uint8_t> rep1 = Frame(frame, renderable, 0, true);
    const bool kept = memcmp(cb.backing.data() + 32, fa1, 16) == 0;
    const uint64_t miss = g_r.inheritMiss, stock1 = g_draws - d3;
    const std::vector<uint8_t> rep2 = Frame(frame, renderable, 0, true);  // re-probed with fa1 above: skipped again
    const uint64_t sk2 = g_r.skipped;
    memcpy(cb.backing.data() + 32, fa0, 16);
    Frame(frame, renderable, 0, true);  // records re-probed with fa back at 0 for the tests below
    Check(ref1 != ref0 && rep1 == ref1 && miss >= 1 && stock1 == g_orderIdx.size() && kept && rep2 == ref1 &&
              sk2 >= 1,
          "terrain rec replay: a frame variable in the same CB changed since the probe: DCS draws (records re-probed), "
          "the restore leaves it alone; replayed again next frame (audit T2)");
    if (!(rep1 == ref1 && miss >= 1 && kept))
      printf("     ref1!=ref0 %d rep1==ref1 %d miss %llu stock %llu kept %d sk2 %llu\n", ref1 != ref0, rep1 == ref1,
             static_cast<unsigned long long>(miss), static_cast<unsigned long long>(stock1), kept ? 1 : 0,
             static_cast<unsigned long long>(sk2));
  }

  // part 2c: segments recorded by the worker from the previous frame's sequence, executed as is; a broken segment
  // falls back to an inline list for what was skipped, the rest drawn by DCS
  {
    g_inlineAll = false;
    g_workerOff = false;
    const std::vector<uint8_t> refW = Frame(frame, renderable, 0, false);
    g_r = ReplayCounters{};
    Frame(frame, renderable, 0, true);  // no plan yet: drawn stock, probed; the plan is built and queued
    const bool idle = WaitWorkerIdle(5000);
    const uint64_t recorded = trec::g_w.recorded.load();
    g_r = ReplayCounters{};
    const uint64_t d3 = g_draws;
    const std::vector<uint8_t> f2 = Frame(frame, renderable, 0, true);
    Check(idle && trec::g_w.thread && recorded >= 1 && f2 == refW && g_draws == d3 && g_r.segExec == 1 &&
              g_r.inlineRuns == 0 && g_r.skipped == g_orderIdx.size(),
          "terrain rec replay: a segment recorded by the worker replaces the whole call; = stock, DCS drew nothing");
    WaitWorkerIdle(5000);
    const std::vector<int> keep = g_orderIdx;
    g_orderIdx.erase(g_orderIdx.begin() + 6);  // DCS's filters drop an item in the middle of the segment
    g_r = ReplayCounters{};
    const uint64_t d4 = g_draws;
    const std::vector<uint8_t> f3 = Frame(frame, renderable, 0, true);
    const uint64_t stockDraws = g_draws - d4;
    const std::vector<uint8_t> refP = Frame(frame, renderable, 0, false);
    Check(f3 == refP && g_r.segExec == 0 && g_r.inlineRuns == 1 && stockDraws == g_orderIdx.size() - 6,
          "terrain rec replay: a segment broken by a missing item: the skipped part drawn from an inline list, the "
          "rest stock; = stock");
    g_orderIdx = keep;
    // same-frame verify: stock, replay, stock again on the same targets; clean, then with a corrupted record
    Frame(frame, renderable, 0, true);
    WaitWorkerIdle(5000);
    g_verify = true;
    g_verifyMs = 0;
    g_lastVerifyMs = 0;
    g_v = VerifyCounters{};
    const std::vector<uint8_t> fv = Frame(frame, renderable, 0, true);
    Check(g_v.runs == 1 && g_v.unexplained == 0 && g_v.replayedItems == g_orderIdx.size() && g_v.comparedBytes > 0 &&
              !g_replayLatched.load() && fv == refW,
          "terrain rec verify: stock / replay / stock on the same targets: no difference, the frame keeps stock");
    Check(g_v.emptyRuns == 0 && g_v.stateCompared > 0 && g_v.stateDiff == 0,
          "terrain rec verify: the effect state after the replayed call = after the stock call (audit T7)");
    {  // the comparator itself (review 2026-12-14): a word that equals neither stock run is unexplained, not DCS's
      VTarget vt;
      vt.pitch = 16;
      const auto words = [](std::initializer_list<uint32_t> w) {
        std::vector<uint8_t> v(w.size() * 4);
        memcpy(v.data(), w.begin(), v.size());
        return v;
      };
      const auto A = words({1, 1, 1, 1, 5, 5, 5, 5});
      const auto C = words({1, 1, 2, 2, 5, 5, 5, 6});
      //                    =  x  =C neither =A x  =  neither
      const VDiff d = Compare(vt, A, words({1, 9, 2, 3, 5, 7, 5, 8}), C);
      Check(d.ok && d.words == 4 && d.neither == 2 && d.dcs == 3 && d.y0 == 0 && d.y1 == 1 && d.x0 == 4 && d.x1 == 12,
            "terrain rec verify compare: a word equal to neither stock run counts as unexplained; one equal to either "
            "does not");
      const VDiff e = Compare(vt, A, words({1, 1, 1, 1}), C);
      const VDiff e2 = Compare(vt, {}, {}, {});
      Check(!e.ok && !e2.ok && e.words == 0,
            "terrain rec verify compare: a missing or mis-sized readback is not a comparison");
    }
    for (int fail = 0; fail < 3; ++fail) {  // A, C or B of a target cannot be read: the run is not a clean run
      Frame(frame, renderable, 0, true);
      WaitWorkerIdle(5000);
      g_v = VerifyCounters{};
      g_lastVerifyMs = 0;
      g_testFailReadBack = fail;
      const std::vector<uint8_t> fb = Frame(frame, renderable, 0, true);
      g_testFailReadBack = -1;
      Check(g_v.runs == 0 && g_v.notCompared == 1 && g_v.emptyRuns == 0 && g_v.replayedItems > 0 &&
                g_v.unexplained == 0 && !g_replayLatched.load() && fb == refW,
            "terrain rec verify: a failed readback makes the run not compared (no clean run, no latch)");
      WaitWorkerIdle(5000);
    }
    {  // a run that replayed nothing is not a run (audit C2)
      g_planCur.clear(), g_planNext.clear();
      g_v = VerifyCounters{};
      g_lastVerifyMs = 0;
      Frame(frame, renderable, 0, true);
      Check(g_v.runs == 0 && g_v.emptyRuns == 1,
            "terrain rec verify: a verified call with nothing replayed counts as not tested, not as a clean run");
      WaitWorkerIdle(5000);
    }
    {  // rotation: with two calls per frame both are verified (audit T6: the first call nearly always was)
      g_extraCallFirst = true;
      for (int i = 0; i < 3; ++i) Frame(frame, renderable, 0, true), WaitWorkerIdle(5000);
      g_vCalls.clear(), g_vTarget = g_vLast = {-1, -1};
      g_v = VerifyCounters{};
      for (int i = 0; i < 8; ++i) Frame(frame, renderable, 0, true), WaitWorkerIdle(5000);
      g_extraCallFirst = false;
      Frame(frame, renderable, 0, true), WaitWorkerIdle(5000);  // the extra call gone: the rotation moves on
      Frame(frame, renderable, 0, true), WaitWorkerIdle(5000);
      Frame(frame, renderable, 0, true), WaitWorkerIdle(5000);
      size_t both = 0;
      for (const auto& kv : g_vCalls) both += kv.second.runs >= 2 ? 1 : 0;
      Check(g_vCalls.size() == 2 && both == 2 && g_v.unexplained == 0 && !g_replayLatched.load(),
            "terrain rec verify: the calls of a frame are verified in turn, each with items replayed");
      if (both != 2)
        for (const auto& kv : g_vCalls)
          printf("     call %d/%d runs %llu empty %llu\n", kv.first.first, kv.second.ord,
                 static_cast<unsigned long long>(kv.second.runs), static_cast<unsigned long long>(kv.second.empty));
    }
    WaitWorkerIdle(5000);
    Frame(frame, renderable, 0, true);  // the plan for the next frame from fresh records
    WaitWorkerIdle(5000);
    {  // corrupt one recorded CB copy (the segments hold the same records)
      World& last = g_worlds[g_orderIdx.back()];  // drawn last: nothing covers it
      for (auto it = g_items.begin(); it != g_items.end(); ++it) {  // its records (the key's view: call identity)
        if (it->first.mat != last.mat || it->first.item != last.item || !it->second || it->second->pk.empty() ||
            it->second->pk[0]->fixes.empty())
          continue;
        auto& bytes = const_cast<std::vector<uint8_t>&>(it->second->pk[0]->fixes[0].bytes);
        float x = 0;  // the colour the vertex shader passes on (VS copy of the CB): a value far from the stock one
        memcpy(&x, &bytes[16], 4);
        x = x > 0.5f ? 0.0f : 1.0f;
        memcpy(&bytes[16], &x, 4);
      }
    }
    // the segment lists were recorded before the corruption: drop them so this frame records inline from the records
    g_planCur.clear(), g_planNext.clear();
    g_inlineAll = true;
    g_v = VerifyCounters{};
    g_lastVerifyMs = 0;
    g_diagDone = false, g_diagOrd = -1, g_diagWhat.clear();
    const std::vector<uint8_t> fw = Frame(frame, renderable, 0, true);
    Check(g_v.runs == 1 && g_v.unexplained > 0 && g_replayLatched.load() && fw == refW,
          "terrain rec verify: a wrong record is caught on the targets and latches replay off; the frame keeps stock");
    Check(g_diagDone && g_diagOrd == static_cast<int>(g_orderIdx.size()) - 1 &&
              g_diagWhat.find("fx VS b") != std::string::npos && g_diagWhat.find("draw 0") != std::string::npos,
          "terrain rec verify diagnosis: the first difference names the corrupted call (the last) and its field (the "
          "VS constant-buffer copy of draw 0)");
    if (g_diagWhat.find("fx VS b") == std::string::npos) printf("     diagnosis: #%d '%s'\n", g_diagOrd, g_diagWhat.c_str());
    g_inlineAll = false;
    g_replayLatched = false;
    {  // a record whose effect restore is wrong: the replayed call leaves another effect state (audit T7)
      Frame(frame, renderable, 0, true);
      for (auto& kv : g_items)
        if (kv.second && !kv.second->fxCb.empty() && !kv.second->fxCb[0].bytes.empty()) {
          auto& b = const_cast<std::vector<uint8_t>&>(kv.second->fxCb[0].bytes);
          b[16] ^= 0x5a;  // the colour the item leaves in the CB backing
        }
      g_planCur.clear(), g_planNext.clear();
      g_inlineAll = true;
      g_v = VerifyCounters{};
      g_lastVerifyMs = 0;
      g_diagDone = true;  // the diagnosis is tested above
      Frame(frame, renderable, 0, true);
      Check(g_v.stateDiff > 0 && g_replayLatched.load(),
            "terrain rec verify: a wrong effect restore is caught (state after B != after A) and latches replay off");
      g_inlineAll = false;
      g_replayLatched = false;
      g_items.clear();
    }
    g_verify = false;
    // replay alone (observe off: the A/B configuration): segments still replace the call, = stock
    g_observe = false;
    g_items.clear();
    Frame(frame, renderable, 0, true);  // probe
    Frame(frame, renderable, 0, true);  // plan from the probed records
    WaitWorkerIdle(5000);
    g_r = ReplayCounters{};
    const uint64_t d5 = g_draws;
    const std::vector<uint8_t> f5 = Frame(frame, renderable, 0, true);
    Check(f5 == refW && g_draws == d5 && g_r.segExec >= 1,
          "terrain rec replay: with observe off the segments still replace the call; = stock");
    // (a) every stage has a shader block; an unused stage's block has no shader: not a refusal. A real GS refuses.
    {
      static uint8_t nullBlk[0x80], gsBlk[0x80];
      static int gsObj;
      memset(nullBlk, 0, sizeof(nullBlk)), memset(gsBlk, 0, sizeof(gsBlk));
      void* go = &gsObj;
      memcpy(gsBlk + 0x18, &go, 8);
      uint8_t* nb = nullBlk;
      uint8_t* gb = gsBlk;
      for (uint32_t off : {0xd0u, 0xe8u, 0xe0u, 0xd8u}) memcpy(g_passBlk + off, &nb, 8);
      std::vector<Fix> fx;
      const int a = Fixes(g_passBlk, fx);
      const size_t na = fx.size();
      memcpy(g_passBlk + 0xd0, &gb, 8);
      t_stageHit = -1;
      const int b = Fixes(g_passBlk, fx);
      const int hit = t_stageHit;
      memcpy(g_passBlk + 0xd0, &nb, 8);
      Check(a == kPkOk && na == 2 && b == kPkStages && hit == 0,
            "terrain rec replay: null stage blocks are not a refusal; a pass with a real GS is refused (stage GS)");
      g_items.clear();
      g_planCur.clear(), g_planNext.clear();
      Frame(frame, renderable, 0, true);  // probed with the null blocks bound
      WaitWorkerIdle(5000);
      g_r = ReplayCounters{};
      const std::vector<uint8_t> fnull2 = Frame(frame, renderable, 0, true);
      Check(fnull2 == refW && g_r.segExec >= 1 && g_r.pkWhy[kPkStages] == 0,
            "terrain rec replay: passes with null GS/HS/DS/CS blocks are replayed (= stock)");
      for (uint32_t off : {0xd0u, 0xe8u, 0xe0u, 0xd8u}) memset(g_passBlk + off, 0, 8);
    }
    // (b) a refusal backs off: no guard and no probe for the item until the back-off ends, then one retry
    {
      g_items.clear();
      g_refused.clear();
      g_planCur.clear(), g_planNext.clear();
      uint32_t flags = 1;  // DCS's renderer skips the draw call: every packet refused
      memcpy(g_renderer.data() + 0x2120, &flags, 4);
      g_r = ReplayCounters{};
      const uint64_t g0 = g_c.itemCalls;
      Frame(frame, renderable, 0, true);  // probed, refused
      const uint64_t refusedProbes = g_r.pkWhy[kPkRendererFlags];
      flags = 0;
      memcpy(g_renderer.data() + 0x2120, &flags, 4);
      g_r = ReplayCounters{};
      g_cooled = 0;
      for (int i = 0; i < 7; ++i) Frame(frame, renderable, 0, true);  // within the back-off (8 frames)
      const uint64_t cooled = g_cooled, probesInBackoff = g_r.pkWhy[kPkOk] + g_r.pkWhy[kPkRendererFlags];
      g_r = ReplayCounters{};
      Frame(frame, renderable, 0, true);  // the back-off ended: probed again, now fine
      const uint64_t retried = g_r.pkWhy[kPkOk];
      Frame(frame, renderable, 0, true);
      WaitWorkerIdle(5000);
      g_r = ReplayCounters{};
      const std::vector<uint8_t> fb = Frame(frame, renderable, 0, true);
      Check(refusedProbes == g_orderIdx.size() && cooled == 7 * g_orderIdx.size() && probesInBackoff == 0 &&
                retried == g_orderIdx.size() && fb == refW && g_r.segExec >= 1 && g_c.itemCalls > g0,
            "terrain rec replay: refused items are drawn stock with no guard and no probe through their back-off, "
            "retried once after it, then replayed");
    }
    // (c) the IA case seen live: an item's buffer object gets another D3D vertex buffer between two frames
    {
      Frame(frame, renderable, 0, true);
      WaitWorkerIdle(5000);
      World& w = worlds[g_orderIdx.back()];
      World::Put(w.vbObj + 0x130, static_cast<void*>(g.vb2));
      g_r = ReplayCounters{};
      const std::vector<uint8_t> fia = Frame(frame, renderable, 0, true);
      const uint64_t reprobed = g_r.pkWhy[kPkOk];
      const std::vector<uint8_t> refIa = Frame(frame, renderable, 0, false);
      Check(fia == refIa && fia != refW && reprobed == 1,
            "terrain rec replay: a buffer object given another D3D vertex buffer changes the guard: the item is "
            "drawn stock and re-probed, the frame = stock (stale geometry never replayed)");
      World::Put(w.vbObj + 0x130, static_cast<void*>(g.vb));
    }
    // (d) a vertex buffer's contents updated in place (same object, same D3D buffer): the replayed lists read the
    // buffer when they execute, so the frame = stock
    {
      Frame(frame, renderable, 0, true);
      WaitWorkerIdle(5000);
      const float moved[6] = {0, 0.1f, 1, 0.1f, 0.5f, 0.9f};
      g.ctx->UpdateSubresource(g.vb, 0, nullptr, moved, 0, 0);
      g_r = ReplayCounters{};
      const uint64_t dd = g_draws;
      const std::vector<uint8_t> fin = Frame(frame, renderable, 0, true);
      const uint64_t stockDraws = g_draws - dd;
      const std::vector<uint8_t> refIn = Frame(frame, renderable, 0, false);
      Check(fin == refIn && fin != refW && stockDraws == 0 && g_r.segExec >= 1,
            "terrain rec replay: a vertex buffer updated in place is read by the replayed list: = stock");
      const float orig[6] = {0, 0, 1, 0, 0.5f, 1};
      g.ctx->UpdateSubresource(g.vb, 0, nullptr, orig, 0, 0);
    }
    // (e) observe: a vertex-buffer slot past the draw's streams (left by earlier draws) is not the draw's state
    {
      g_observe = true;
      Frame(frame, renderable, 0, false);  // fresh observe records
      g_c = Counters{};
      UINT stride = 8, off = 0;
      for (int k = 0; k < 4; ++k) {
        ID3D11Buffer* left = (k & 1) ? g.vb2 : g.vb;
        g.ctx->IASetVertexBuffers(1, 1, &left, &stride, &off);
        Frame(frame, renderable, 0, false);
      }
      ID3D11Buffer* none = nullptr;
      g.ctx->IASetVertexBuffers(1, 1, &none, &stride, &off);
      Check(g_c.gaps == 0 && g_c.leftoverChanged > 0 && g_c.exact > 0,
            "terrain rec observe: a vertex-buffer slot past the draw's streams changes: counted apart, no gap");
      g_observe = false;
    }
    // (f) the buffer setter (slot 12): to the SRV variable = replayed; to a UAV variable = refused (reason UAV)
    {
      Check(KindOfSlot(12) == kSkUavFirst && KindOfSlot(11) == kSkSrvFirst && KindOfSlot(29) == kSkUavOnly &&
                KindOfSlot(17) == kSkNumeric,
            "terrain rec replay: the setter kinds (buffer 12 UAV-first, 11 SRV-first, 29 UAV only, 17 numeric)");
      World& w = worlds[g_orderIdx.front()];
      World::Put(w.table.data() + 11 * 0x50 + 0x48, static_cast<uint8_t*>(g_varUav.raw));
      g_items.clear();
      g_refused.clear();
      g_planCur.clear(), g_planNext.clear();
      g_r = ReplayCounters{};
      Frame(frame, renderable, 0, true);
      const uint64_t uavRefused = g_r.fxWhy[2], ok = g_r.pkWhy[kPkOk];
      World::Put(w.table.data() + 11 * 0x50 + 0x48, static_cast<void*>(nullptr));
      Check(uavRefused == 1 && ok == g_orderIdx.size() - 1,
            "terrain rec replay: a buffer written to the SRV variable is replayable; to a UAV variable it is refused");
    }
    // (g) the flush's checks: another viewport than the packets' (another view of the same target) -> DCS draws
    {
      Frame(frame, renderable, 0, true);
      WaitWorkerIdle(5000);
      g_r = ReplayCounters{};
      const uint64_t dv = g_draws;
      g_altViewportInCall = true;  // the viewport changes inside the call: same call identity, other viewport
      const std::vector<uint8_t> fv2 = Frame(frame, renderable, 0, true);
      const uint64_t lateDraws = g_draws - dv;
      const uint64_t skippedThen = g_r.skipped, invalidated = g_r.invalidated;
      const std::vector<uint8_t> refV2 = Frame(frame, renderable, 0, false);
      g_altViewportInCall = false;
      Check(fv2 == refV2 && fv2 != refW && g_r.preWhy[kPreViewport] >= 1 && lateDraws == g_orderIdx.size() &&
                skippedThen >= 1 && invalidated == skippedThen,
            "terrain rec replay: a flush on another viewport than the packets': DCS draws the items, = stock; their "
            "records are dropped (re-probed), not kept failing every frame (audit T3)");
      // a viewport set before the call is another call identity: its own records, never another call's
      g_r = ReplayCounters{};
      g_altViewport = true;
      Frame(frame, renderable, 0, true);
      g_altViewport = false;
      Check(g_r.skipped == 0 && g_r.preWhy[kPreViewport] == 0,
            "terrain rec replay: a call on another viewport is another call: no record of the first one is used");
      // another terrain call earlier in the frame (DCS draws an extra cascade this frame): ours keeps its key
      g_items.clear(), g_refused.clear(), g_planCur.clear(), g_planNext.clear();
      Frame(frame, renderable, 0, true);  // probe
      Frame(frame, renderable, 0, true);  // plan
      WaitWorkerIdle(5000);
      g_r = ReplayCounters{};
      g_extraCallFirst = true;
      const std::vector<uint8_t> fx2 = Frame(frame, renderable, 0, true);
      g_extraCallFirst = false;
      const uint64_t skX = g_r.skipped, tgX = g_r.preWhy[kPreTargets];
      Check(fx2 == refW && skX == g_orderIdx.size() && tgX == 0,
            "terrain rec replay: an extra call earlier in the frame shifts no key: ours replays all its items, = "
            "stock (audit T3; the ordinal key failed live every frame)");
      // a user-managed constant buffer given another D3D buffer since the probe
      static uint8_t ucb[0x60];
      memset(ucb, 0, sizeof(ucb));
      void* bufA = reinterpret_cast<void*>(0xa0);
      void* bufB = reinterpret_cast<void*>(0xb0);
      memcpy(ucb + 0x10, &bufB, 8);
      auto rec = std::make_shared<ItemRec>();
      rec->pk.push_back(std::make_unique<Packet>());
      rec->pk[0]->userCbs.push_back({ucb, bufA});
      std::vector<Skipped> run{Skipped{nullptr, nullptr, nullptr, nullptr, nullptr, rec}};
      const int bad = UserCbs(run);
      memcpy(ucb + 0x10, &bufA, 8);
      const int good = UserCbs(run);
      Check(bad == kPreDcsCb && good == kPreOk,
            "terrain rec replay: a DCS constant buffer bound to another D3D buffer than at the probe fails the check");
      // pass-bound constant buffers (live 2026-12-06, F-4E forest: VS/PS b6/b7): DCS's binding at the flush must
      // have the packet's size and range; its buffer may be another one, copied into ours before the list
      uint64_t missBefore = 0;
      for (auto& st : g_passCbMiss)
        for (uint64_t x : st) missBefore += x;
      ID3D11Buffer *cbA = nullptr, *cbB = nullptr, *cbBig = nullptr, *ours = nullptr;
      D3D11_BUFFER_DESC bd{};
      bd.ByteWidth = 256, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      g.dev->CreateBuffer(&bd, nullptr, &cbA), g.dev->CreateBuffer(&bd, nullptr, &cbB), g.dev->CreateBuffer(&bd, nullptr, &ours);
      bd.ByteWidth = 512;
      g.dev->CreateBuffer(&bd, nullptr, &cbBig);
      ID3D11DeviceContext1* c1 = nullptr;
      g.ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1));
      auto prec = std::make_shared<ItemRec>();
      prec->pk.push_back(std::make_unique<Packet>());
      Packet& pp = *prec->pk[0];
      g.ctx->VSSetConstantBuffers(5, 1, &cbA);
      if (c1) c1->VSGetConstantBuffers1(0, defrec::kCbSlots, pp.st.vsStage.cb, pp.st.vsStage.cbFirst, pp.st.vsStage.cbNum);
      ours->AddRef();
      pp.passCopy[0][5] = ours, pp.passBytes[0][5] = 256;
      std::vector<Skipped> prun{Skipped{nullptr, nullptr, nullptr, nullptr, nullptr, prec}};
      const int same = PassCbs(g.ctx, prun);
      const bool fillA = t_cbFill.size() == 1 && t_cbFill[0].first == ours && t_cbFill[0].second == cbA;
      g.ctx->VSSetConstantBuffers(5, 1, &cbB);
      const int other = PassCbs(g.ctx, prun);
      const bool fillB = t_cbFill.size() == 1 && t_cbFill[0].second == cbB;
      g.ctx->VSSetConstantBuffers(5, 1, &cbBig);
      const int bigger = PassCbs(g.ctx, prun);
      const bool noFill = t_cbFill.empty();
      ID3D11Buffer* none = nullptr;
      g.ctx->VSSetConstantBuffers(5, 1, &none);
      const int unbound = PassCbs(g.ctx, prun);
      ClearFill();
      if (c1) c1->Release();
      Check(c1 && missBefore == 0 && same == kPreOk && fillA && other == kPreOk && fillB && bigger == kPrePassCb &&
                noFill && unbound == kPrePassCb && g_passCbMiss[0][5] == 2,
            "terrain rec replay: a pass-bound constant buffer: DCS's buffer bound now is copied into ours (also "
            "another buffer of the same size); another size or none bound fails the check (slot counted)");
      prec.reset();
      cbA->Release(), cbB->Release(), cbBig->Release(), ours->Release();
      memset(g_passCbMiss, 0, sizeof(g_passCbMiss));
    }
    // audit T1: a shader resource bound by the pass (PS t100; live 2026-12-06 every packet was refused for an SRV past
    // slot 31) and another one bound after the probe: DCS draws
    {
      ID3D11Texture2D* tx[2] = {};
      ID3D11ShaderResourceView* sv[2] = {};
      D3D11_TEXTURE2D_DESC td{};
      td.Width = td.Height = 4, td.MipLevels = td.ArraySize = 1, td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      td.SampleDesc.Count = 1, td.Usage = D3D11_USAGE_DEFAULT, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      for (int i = 0; i < 2; ++i) g.dev->CreateTexture2D(&td, nullptr, &tx[i]), g.dev->CreateShaderResourceView(tx[i], nullptr, &sv[i]);
      g_passSrv = sv[0];
      g_items.clear(), g_refused.clear(), g_planCur.clear(), g_planNext.clear();
      Frame(frame, renderable, 0, true);  // probe (t5 = view 0)
      Frame(frame, renderable, 0, true);  // plan
      WaitWorkerIdle(5000);
      g_r = ReplayCounters{};
      Frame(frame, renderable, 0, true);
      const uint64_t skSame = g_r.skipped, missSame = g_r.preWhy[kPrePassView];
      Frame(frame, renderable, 0, true);  // plan for the next frame
      WaitWorkerIdle(5000);
      g_passSrv = sv[1];
      g_r = ReplayCounters{};
      g_pvMiss.clear();
      const uint64_t d0 = g_draws;
      const std::vector<uint8_t> fs = Frame(frame, renderable, 0, true);
      const uint64_t miss = g_r.preWhy[kPrePassView], drawn = g_draws - d0;
      // review G-02: the skipped items of a refused flush are not counted as executed; G-03: the slot is named
      const bool counts = g_r.skipped > 0 && g_r.flushedItems == 0;
      auto pv = g_pvMiss.find({1, 0, 100u});
      const bool named = pv != g_pvMiss.end() && pv->second.n >= 1 && pv->second.nowIsEntry == 1 &&
                         pv->second.nowNull == 0;
      Check(counts && named,
            "terrain rec replay: a refused flush counts no item as executed from a list (review G-02) and names the "
            "view that failed: PS t100 (review G-03)");
      g_pvMiss.clear();
      g_passSrv = nullptr;
      g.ctx->PSSetShaderResources(100, 1, &g_passSrv);
      for (int i = 0; i < 2; ++i) sv[i]->Release(), tx[i]->Release();
      g_items.clear(), g_refused.clear(), g_planCur.clear(), g_planNext.clear();
      Check(skSame == g_orderIdx.size() && missSame == 0 && miss >= 1 && drawn == g_orderIdx.size() && fs == refW,
            "terrain rec replay: a pass-bound SRV at t100 unchanged: replayed; another view bound since the probe: the "
            "flush check fails, DCS draws (audit T1)");
      Check(g_wrCached > 0 && g_wrMeasured > 0,
            "terrain rec probe: a setter's written ranges are measured once per key and reused at later probes");
    }
    // round h (2026-12-06, F-4E 525 of 525 flushes): an SRV an earlier item's Apply left bound (PS t5, set by item 0
    // only) is not the pass's: the flush does not require it, the run replays and the image is DCS's
    {
      ID3D11Texture2D* tx = nullptr;
      ID3D11ShaderResourceView* sv = nullptr;
      D3D11_TEXTURE2D_DESC td{};
      td.Width = td.Height = 4, td.MipLevels = td.ArraySize = 1, td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      td.SampleDesc.Count = 1, td.Usage = D3D11_USAGE_DEFAULT, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      g.dev->CreateTexture2D(&td, nullptr, &tx), g.dev->CreateShaderResourceView(tx, nullptr, &sv);
      g_leftSrv = sv;
      g_items.clear(), g_refused.clear(), g_planCur.clear(), g_planNext.clear();
      const std::vector<uint8_t> ref = Frame(frame, renderable, 0, false);
      Frame(frame, renderable, 0, true);  // probe
      Frame(frame, renderable, 0, true);  // plan
      WaitWorkerIdle(5000);
      size_t left = 0, pass5 = 0;
      for (const auto& kv : g_items)
        if (kv.second)
          for (const auto& p : kv.second->pk) left += p->st.psStage.srv[5] && !p->itemSrv[1].test(5), pass5 += p->passSrv[1].test(5);
      g_r = ReplayCounters{};
      const std::vector<uint8_t> out = Frame(frame, renderable, 0, true);
      const uint64_t sk = g_r.flushedItems, miss = g_r.preWhy[kPrePassView];  // executed from lists
      g_leftSrv = nullptr;
      ID3D11ShaderResourceView* none = nullptr;
      g.ctx->PSSetShaderResources(5, 1, &none);
      g_items.clear(), g_refused.clear(), g_planCur.clear(), g_planNext.clear();
      sv->Release(), tx->Release();
      Check(left >= 1 && pass5 == 0 && sk == g_orderIdx.size() && miss == 0 && out == ref,
            "terrain rec replay: an SRV left bound by an earlier item's Apply is not the pass's: no flush check on it, "
            "the run replays, the image is DCS's (round h)");
    }
    // review G-08: what the entry snapshot costs (2 stages x 128 SRVs + 16 samplers read and released), 32 views bound
    // per stage; printed, not judged (WARP's runtime layer is d3d11.dll's own, the same as on the GPU)
    {
      ID3D11Texture2D* tx = nullptr;
      ID3D11ShaderResourceView* sv = nullptr;
      D3D11_TEXTURE2D_DESC td{};
      td.Width = td.Height = 4, td.MipLevels = td.ArraySize = 1, td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      td.SampleDesc.Count = 1, td.Usage = D3D11_USAGE_DEFAULT, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      g.dev->CreateTexture2D(&td, nullptr, &tx), g.dev->CreateShaderResourceView(tx, nullptr, &sv);
      ID3D11ShaderResourceView* many[32];
      for (auto*& x : many) x = sv;
      g.ctx->VSSetShaderResources(0, 32, many), g.ctx->PSSetShaderResources(0, 32, many);
      const int reps = 2000;
      LARGE_INTEGER q0, q1, qf;
      QueryPerformanceFrequency(&qf);
      QueryPerformanceCounter(&q0);
      for (int i = 0; i < reps; ++i) TakeEntry(g.ctx);
      QueryPerformanceCounter(&q1);
      const double us = (q1.QuadPart - q0.QuadPart) * 1e6 / qf.QuadPart / reps;
      ID3D11ShaderResourceView* none[32] = {};
      g.ctx->VSSetShaderResources(0, 32, none), g.ctx->PSSetShaderResources(0, 32, none);
      sv->Release(), tx->Release();
      t_entry.ok = false;
      printf("     entry snapshot: %.2f us per terrain call (32 views bound per stage); x 17 calls = %.3f ms/f\n", us,
             us * 17 / 1000.0);
    }
    // review G-05: the recorder switched off in the middle of a call (Quiesce at a log line or a block change): the
    // open run is drawn before the next item, not at the end of the call after DCS's later items
    {
      g_items.clear(), g_refused.clear(), g_planCur.clear(), g_planNext.clear();
      const std::vector<uint8_t> ref = Frame(frame, renderable, 0, false);
      Frame(frame, renderable, 0, true);  // probe
      Frame(frame, renderable, 0, true);  // plan
      WaitWorkerIdle(5000);
      g_r = ReplayCounters{};
      g_offAfter = 3;
      const std::vector<uint8_t> out = Frame(frame, renderable, 0, true);
      g_offAfter = -1;
      trec::g_on = true;
      const uint64_t execd = g_r.flushedItems, late = g_r.lateStockItems;
      g_items.clear(), g_refused.clear(), g_planCur.clear(), g_planNext.clear();
      Check(out == ref && execd == 4 && late == 0,
            "terrain rec replay: switched off in the middle of a call, the open run is drawn from its list before "
            "DCS's next item; the image is DCS's (review G-05)");
      if (out != ref || execd != 4) printf("     executed %llu, late %llu\n", static_cast<unsigned long long>(execd),
                                           static_cast<unsigned long long>(late));
    }
    // the sentinel compares what the item's code decides: slots its Apply bound in either record and the vertex
    // streams its shader uses; leftovers of earlier items (round h, F-16: a null PS cb0 at the first frame, vb slots
    // past the streams) are not differences
    {
      ID3D11Texture2D* tx[2] = {};
      ID3D11ShaderResourceView* sv[2] = {};
      D3D11_TEXTURE2D_DESC td{};
      td.Width = td.Height = 4, td.MipLevels = td.ArraySize = 1, td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      td.SampleDesc.Count = 1, td.Usage = D3D11_USAGE_DEFAULT, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      for (int i = 0; i < 2; ++i) g.dev->CreateTexture2D(&td, nullptr, &tx[i]), g.dev->CreateShaderResourceView(tx[i], nullptr, &sv[i]);
      auto mk = [&](int s, ID3D11Buffer* vb1, ID3D11Buffer* cb0) {
        auto r = std::make_shared<ItemRec>();
        r->pk.push_back(std::make_unique<Packet>());
        Packet& p = *r->pk[0];
        p.st.psStage.srv[5] = sv[s], sv[s]->AddRef();
        p.st.vb[0] = g.vb, g.vb->AddRef();
        p.st.vbStride[0] = 8;
        if (vb1) p.st.vb[1] = vb1, vb1->AddRef(), p.st.vbStride[1] = 8;
        if (cb0) p.st.psStage.cb[0] = cb0, cb0->AddRef(), p.st.psStage.cbNum[0] = 16;
        p.streams = 1;
        return r;
      };
      auto a = mk(0, nullptr, nullptr);
      auto b = mk(1, g.vb2, g.cbuf);  // t5, vb1 and PS cb0 differ, none bound by the item: no difference
      const std::string leftOnly = DiffRec(*a, *b, true);
      b->pk[0]->itemSrv[1].set(5);  // the fresh probe's Apply bound t5: a difference
      const std::string itemSrv = DiffRec(*a, *b, true);
      b->pk[0]->itemSrv[1].reset(5);
      b->pk[0]->itemCb[1] = 1;  // its Apply bound PS cb0
      const std::string itemCb = DiffRec(*a, *b, true);
      b->pk[0]->itemCb[1] = 0;
      ID3D11Buffer* old = b->pk[0]->st.vb[0];
      b->pk[0]->st.vb[0] = g.vb2, g.vb2->AddRef(), old->Release();  // the stream the shader uses
      const std::string stream = DiffRec(*a, *b, true);
      const std::string diag = DiffRec(*a, *b, false);  // the diagnosis still names everything
      a.reset(), b.reset();
      for (int i = 0; i < 2; ++i) sv[i]->Release(), tx[i]->Release();
      Check(leftOnly.empty() && itemSrv.find("PS srv5") != std::string::npos &&
                itemCb.find("PS cb0") != std::string::npos && stream == "draw 0: vb0" &&
                diag.find("vb stride") != std::string::npos && diag.find("PS srv5") != std::string::npos,
            "terrain rec sentinel: leftover slots (SRV, PS cb, vb past the streams) are not differences; a slot the "
            "item's Apply bound and a used stream are (round h)");
    }
    // verify, effect state after B: the objects read after A are read again (round h: records dropped by B's failed
    // flush checks vanished from a fresh lookup and counted as unnamed differences: both latches)
    {
      struct FakeFxCb {
        uint8_t raw[0x30];
      } fcb{};
      std::vector<uint8_t> backing(32, 7);
      uint8_t* bp = backing.data();
      uint32_t sz = 32;
      memcpy(fcb.raw + 0x20, &bp, 8), memcpy(fcb.raw + 0x28, &sz, 4);
      void* val = reinterpret_cast<void*>(0x1234);
      void** slot = &val;
      uint8_t var[0x10] = {};
      memcpy(var + 8, &slot, 8);
      FxSnap a, b, c;
      a.cb[fcb.raw].assign(bp, bp + sz), a.res[var] = val;
      const bool okB = SnapAgain(a, b);
      uint64_t cmp = 0;
      std::string first;
      const uint64_t same = SnapDiff(a, b, &cmp, &first);
      backing[12] = 9;
      const bool okC = SnapAgain(a, c);
      std::string firstC;
      const uint64_t one = SnapDiff(a, c, &cmp, &firstC);
      FxSnap empty;
      std::string firstE;
      const uint64_t gone = SnapDiff(a, empty, &cmp, &firstE);
      Check(okB && okC && same == 0 && one == 1 && firstC.find("+0xc") != std::string::npos && gone == 2 &&
                firstE.find("not read again") != std::string::npos,
            "terrain rec verify: the effect state after B is read from the objects read after A; a missing one is "
            "named (round h)");
    }
    // end to end: the vertex shader reads the pass's VS b7; DCS binds its other cPerView buffer after the probe
    {
      ID3D11Buffer* views[2] = {};
      D3D11_BUFFER_DESC bd{};
      bd.ByteWidth = 256, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      float v0[64] = {0.25f, 0, 0, 0}, v1[64] = {0, 0.25f, 0, 0};
      D3D11_SUBRESOURCE_DATA i0{v0}, i1{v1};
      g.dev->CreateBuffer(&bd, &i0, &views[0]), g.dev->CreateBuffer(&bd, &i1, &views[1]);
      g_viewCb[0] = views[0], g_viewCb[1] = views[1], g_viewSel = 0;
      g_items.clear(), g_refused.clear(), g_planCur.clear(), g_planNext.clear();
      const std::vector<uint8_t> ref0 = Frame(frame, renderable, 0, false);
      Frame(frame, renderable, 0, true);  // probe (b7 = buffer 0)
      Frame(frame, renderable, 0, true);  // plan
      WaitWorkerIdle(5000);
      g_viewSel = 1;  // DCS binds its other buffer, with other bytes
      const std::vector<uint8_t> ref1 = Frame(frame, renderable, 0, false);
      Frame(frame, renderable, 0, true);  // plan again (stock frame above broke the sequence of plans)
      WaitWorkerIdle(5000);
      g_r = ReplayCounters{};
      const uint64_t fills0 = g_passCbFills, d0 = g_draws;
      const std::vector<uint8_t> rep1 = Frame(frame, renderable, 0, true);
      const bool ok1 = rep1 == ref1 && ref1 != ref0 && g_draws == d0 && g_r.segExec >= 1 && g_passCbFills > fills0;
      g_viewSel = 0;
      const std::vector<uint8_t> rep0 = Frame(frame, renderable, 0, true);
      g_viewCb[0] = g_viewCb[1] = nullptr, g_viewSel = 0;
      views[0]->Release(), views[1]->Release();
      Check(ok1 && rep0 == ref0,
            "terrain rec replay: the pass's VS b7 bound to DCS's other buffer after the probe: the list reads it "
            "(copied at the flush); = stock, DCS drew nothing");
      if (!ok1)
        printf("     rep1==ref1 %d ref1!=ref0 %d draws %llu segExec %llu fills %llu\n", rep1 == ref1, ref1 != ref0,
               static_cast<unsigned long long>(g_draws - d0), static_cast<unsigned long long>(g_r.segExec),
               static_cast<unsigned long long>(g_passCbFills - fills0));
    }
    // audit T8: the sentinel (one item per frame in rotation drawn by DCS with a fresh probe, compared with its record)
    {
      g_items.clear(), g_refused.clear(), g_planCur.clear(), g_planNext.clear();
      Frame(frame, renderable, 0, true), Frame(frame, renderable, 0, true);
      WaitWorkerIdle(5000);
      g_sentPeriod = 1;
      g_sent = SentCounters{};
      bool same = true;
      for (int i = 0; i < 6; ++i) same = same && Frame(frame, renderable, 0, true) == refW, WaitWorkerIdle(5000);
      const SentCounters clean = g_sent;
      for (auto& kv : g_items)  // a record field the replay uses as recorded, corrupted in every record
        if (kv.second && !kv.second->pk.empty()) const_cast<Packet&>(*kv.second->pk[0]).call.inst += 1;
      g_sent = SentCounters{};
      Frame(frame, renderable, 0, true), WaitWorkerIdle(5000);
      Frame(frame, renderable, 0, true), WaitWorkerIdle(5000);
      const bool caught = g_sent.diff >= 1 && g_replayLatched.load();
      g_sentPeriod = 0;
      g_replayLatched = false;
      g_items.clear(), g_planCur.clear(), g_planNext.clear();
      Check(same && clean.runs >= 5 && clean.same == clean.runs && clean.diff == 0 && caught,
            "terrain rec sentinel: items drawn by DCS in rotation match their records (frames = stock); a wrong record "
            "is caught and latches replay off without verify (audit T8)");
      if (!caught || clean.same != clean.runs)
        printf("     sentinel runs %llu same %llu diff %llu unusable %llu; caught %d\n",
               static_cast<unsigned long long>(clean.runs), static_cast<unsigned long long>(clean.same),
               static_cast<unsigned long long>(clean.diff), static_cast<unsigned long long>(clean.unusable), caught);
    }
    // audit T12: an unchanged segment is reused, not recorded again; T11: Alternate flips replay every 32 frames
    {
      g_items.clear(), g_refused.clear(), g_planCur.clear(), g_planNext.clear();
      Frame(frame, renderable, 0, true), WaitWorkerIdle(5000);
      Frame(frame, renderable, 0, true), WaitWorkerIdle(5000);
      const uint64_t rec0 = trec::g_w.recorded.load();
      g_r = ReplayCounters{};
      bool eq = true;
      for (int i = 0; i < 4; ++i) eq = eq && Frame(frame, renderable, 0, true) == refW, WaitWorkerIdle(5000);
      const uint64_t recorded = trec::g_w.recorded.load() - rec0, reused = g_r.segReused, exec = g_r.segExec;
      Check(eq && recorded == 0 && reused >= 4 && exec >= 4,
            "terrain rec replay: an unchanged segment is reused frame after frame (not recorded again), = stock (T12)");
      g_alternate = true;
      g_terrUs[0].clear(), g_terrUs[1].clear(), g_altWin[0].clear(), g_altWin[1].clear();
      g_altPool[0].clear(), g_altPool[1].clear(), g_altPoolBlock = -1, g_altPoolLatched = 0, g_itemCallsOn = 0;
      g_r = ReplayCounters{};
      bool eq2 = true;
      for (int i = 0; i < 160; ++i) eq2 = eq2 && Frame(frame, renderable, 0, true) == refW, WaitWorkerIdle(5000);
      const size_t pool1 = g_altPool[1].size(), pool0 = g_altPool[0].size();
      const uint64_t callsOn = g_itemCallsOn, execd = g_r.flushedItems;
      // review G-06: windows while the replay is latched off are left out of the block's pool
      g_replayLatched = true;
      for (int i = 0; i < 96; ++i) Frame(frame, renderable, 0, true);
      const bool latchedOut = g_altPool[1].size() == pool1 && g_altPool[0].size() == pool0 && g_altPoolLatched >= 2;
      g_replayLatched = false;
      g_alternate = false;
      Check(eq2 && g_terrUs[0].size() >= 60 && g_terrUs[1].size() >= 60 && g_altWin[0].size() >= 2 &&
                g_altWin[1].size() >= 2 && g_r.skipped > 0,
            "terrain rec alternate: replay on / off every 32 frames, TerrHook times kept per state and window, frames "
            "= stock (T11)");
      Check(pool1 >= 2 && pool0 >= 2 && callsOn > 0 && execd > 0 && execd <= callsOn && latchedOut,
            "terrain rec alternate: windows pooled over the block with the share of item calls executed from lists; "
            "windows while replay is latched off are left out (review G-06)");
    }
    // live: the deferred contexts are made off the frame (Tick); a replay frame before that makes none on the render
    // thread and draws stock
    {
      Frame(frame, renderable, 0, true), WaitWorkerIdle(5000);  // records
      StopWorker();
      ReleaseInline();
      g_planCur.clear(), g_planNext.clear();
      g_prepareOnRt = false;
      g_r = ReplayCounters{};
      const uint64_t d0 = g_draws;
      bool eq = Frame(frame, renderable, 0, true) == refW;
      eq = eq && Frame(frame, renderable, 0, true) == refW;
      const bool none = !g_inl.ready && !trec::g_w.thread && g_r.flushes == 0 && g_draws - d0 == 2 * g_orderIdx.size();
      const bool made = PrepareOffFrame() && g_inl.ready && trec::g_w.thread && g_on.load();
      Frame(frame, renderable, 0, true), WaitWorkerIdle(5000);  // plan
      g_r = ReplayCounters{};
      eq = eq && Frame(frame, renderable, 0, true) == refW;
      const bool replays = g_r.segExec >= 1;
      g_prepareOnRt = true;
      Check(eq && none && made && replays,
            "terrain rec replay: no deferred context made on the render thread (frames drawn stock until then); made "
            "off the frame, replay follows, = stock");
    }
    // (R2) at most g_probeCap probes per frame: the rest drawn stock and probed in later frames; (R3) a mission event
    // clears every record at the next frame
    {
      g_items.clear(), g_refused.clear(), g_planCur.clear(), g_planNext.clear();
      g_probeCap = 5;
      g_tm = TimeCounters{};
      const std::vector<uint8_t> fc = Frame(frame, renderable, 0, true);
      const uint64_t probes1 = g_tm.probes, capped1 = g_tm.probesCapped, max1 = g_tm.probeMax;
      Frame(frame, renderable, 0, true);
      const uint64_t probes2 = g_tm.probes;
      g_probeCap = 32;
      Check(fc == refW && probes1 == 5 && capped1 == g_orderIdx.size() - 5 && max1 == 5 && probes2 == 10,
            "terrain rec replay: a cold frame probes at most the cap per frame, the rest stock and probed later (R2)");
      for (int i = 0; i < 4; ++i) Frame(frame, renderable, 0, true);
      const size_t before = g_items.size();
      const uint64_t clears = g_missionClears;
      NoteMissionEvent();
      g_tm = TimeCounters{};
      const std::vector<uint8_t> fm = Frame(frame, renderable, 0, true);
      Check(before == g_orderIdx.size() && g_missionClears == clears + 1 && g_tm.probes == g_orderIdx.size() &&
                fm == refW && g_r.skipped >= 0,
            "terrain rec: a mission event clears every record at the next frame (all re-probed), = stock (R3)");
    }
    // (h) a record valid for the guard is not probed again; latched: no guard, no probe, no plan
    {
      g_items.clear(), g_refused.clear();  // fresh records (the UAV test above left one item refused)
      g_planCur.clear(), g_planNext.clear();
      Frame(frame, renderable, 0, true);
      g_planCur.clear(), g_planNext.clear();  // nothing to skip this frame
      g_tm = TimeCounters{};
      Frame(frame, renderable, 0, true);
      const uint64_t probes = g_tm.probes, saved = g_tm.probesSaved;
      g_replayLatched = true;
      g_tm = TimeCounters{};
      const uint64_t calls0 = g_c.itemCalls, dl = g_draws;
      const std::vector<uint8_t> fl = Frame(frame, renderable, 0, true);
      const bool latchedQuiet = g_c.itemCalls == calls0 && g_tm.probes == 0 && g_tm.guard == 0 &&
                                g_draws - dl == g_orderIdx.size() && g_planNext.empty();
      g_replayLatched = false;
      Check(probes == 0 && saved == g_orderIdx.size(),
            "terrain rec replay: items drawn stock with a record valid for their guard are not probed again");
      Check(latchedQuiet && fl == refW,
            "terrain rec replay: latched off: DCS draws, no guard, no probe, no plan (= stock)");
    }
    g_observe = true;
    StopWorker();
    g_planCur.clear(), g_planNext.clear();
  }

  // Observe for 1000 frames on the DCS-shaped bench: no guard fault, and a bounded guard time per item (live
  // 2026-12-06: an SEH fault per item cost ~1 ms each in DCS and the F-4E fell to 0.5 fps).
  {
    g_replay = false, g_verify = false, g_inlineAll = false, g_replayLatched = false, g_observe = true;
    g_c = Counters{};
    g_tm = TimeCounters{};
    for (int i = 0; i < 1000; ++i) Frame(frame, renderable, 0, false);
    const uint64_t calls = g_c.itemCalls, faults = g_c.guardWhy[kGFault];
    const double cyclesPerItem = calls ? static_cast<double>(g_tm.guard) / calls : 1e18;
    Check(calls >= 1000ull * g_orderIdx.size() && faults == 0 && cyclesPerItem < 50000,
          "terrain rec observe: 1000 bench frames, no guard fault, guard time per item bounded (< 50k cycles)");
    if (faults || cyclesPerItem >= 50000)
      printf("     calls %llu faults %llu cycles/item %.0f\n", static_cast<unsigned long long>(calls),
             static_cast<unsigned long long>(faults), cyclesPerItem);
  }
  // Fault breaker: Instancer2 getters that fault are dropped after kInstFaultMax faults (items refused, no call)
  {
    static int badCalls = 0;
    struct Bad {
      static void* Dispatch() {
        badCalls++;
        return nullptr;  // InstVolatileRaw dereferences it: an access violation, as in the live run
      }
    };
    const Env savedEnv = g_env;
    const auto savedDispatch = g_dispatch;
    g_env.vtInst = g_env.vtMat;  // every bench item looks like Instancer2
    g_dispatch = &Bad::Dispatch;
    g_instFaults = 0, g_instOff = false, g_faultOff = false;
    g_c = Counters{};
    for (int i = 0; i < 4; ++i) Frame(frame, renderable, 0, false);
    const bool dropped = g_instOff && badCalls == kInstFaultMax && !g_faultOff.load() &&
                         g_c.guardWhy[kGFault] == 4ull * g_orderIdx.size();
    g_env = savedEnv;
    g_dispatch = savedDispatch;
    g_instFaults = 0, g_instOff = false;
    Check(dropped, "terrain rec: faulting Instancer2 getters are called 16 times, then its items are refused without "
                   "a call");
    if (!dropped) printf("     bad calls %d, instOff %d\n", badCalls, g_instOff ? 1 : 0);
  }

  g_on = false;
  g_replay = false;
  g_inlineAll = false;
  g_workerOff = false;
  g_items.clear();
  ReleaseInline();
  g_testRingMode = defrec::CbMode::kAuto;
  g_env = saved;
  g_sentPeriod = 2;
  g_ctx = nullptr;
  Destroy();
}

void OffTests() {
  const int s0 = g_state.load();
  Keys k;
  Tick(k);
  Check(g_state.load() == 0 && (s0 == 0 || s0 == -1) && !g_on.load() && !g_hTerr.on && !g_hMat.on && !g_hApply.on,
        "terrain rec: Observe=0: nothing installed, nothing on");
}

// Instancer2's per-view inputs (InstanceManager2 getters, faked): the guard follows the hasInstances bits, the instance
// count, the indirect-args buffer and offset of both LODs, and the five buffer objects; nothing else.
namespace instfake {
struct Entry {
  int bit, pad;
  int count;
  uint32_t argOff;
};
Entry g_tab[4][2];
uint32_t g_bits = 0;
alignas(16) uint8_t g_argsRaw[2][0x40] = {}, g_bufRaw[6][0x40] = {};  // objects: args +0x20, buffer +0x28 / +0x30
void* g_argsObj = g_argsRaw[0];
void* g_bufs[5] = {g_bufRaw[0], g_bufRaw[1], g_bufRaw[2], g_bufRaw[3], g_bufRaw[4]};
void* g_imVt[64];
void* g_im[1] = {g_imVt};
void* g_dispVt[16];
void* g_disp[1] = {g_dispVt};
void* g_rcVt[4];
void* g_rc[1] = {g_rcVt};
int g_rcIdx = 1;
bool HasInst(void*, uint32_t v, int sub) { return (g_bits >> g_tab[v][sub].bit) & 1; }
int Count(void*, uint32_t v, int sub) { return g_tab[v][sub].count; }
void** Args(void*, uint32_t v, uint32_t* off, int sub) {  // DCS's order: (im, view, &out, lod)
  *off = g_tab[v][sub].argOff;
  return &g_argsObj;
}
template <int K>
void** Buf(void*) {
  return &g_bufs[K];
}
void* Im(void*) { return g_im; }
int RcIdx(void*) { return g_rcIdx; }
void* Dispatch() { return g_disp; }
}  // namespace instfake
void InstGuardTests() {
  using namespace instfake;
  g_imVt[30] = reinterpret_cast<void*>(&HasInst);
  g_imVt[32] = reinterpret_cast<void*>(&Count);
  g_imVt[33] = reinterpret_cast<void*>(&Args);
  g_imVt[37] = reinterpret_cast<void*>(&Buf<0>), g_imVt[42] = reinterpret_cast<void*>(&Buf<1>);
  g_imVt[39] = reinterpret_cast<void*>(&Buf<2>), g_imVt[44] = reinterpret_cast<void*>(&Buf<3>);
  g_imVt[38] = reinterpret_cast<void*>(&Buf<4>);
  g_dispVt[11] = reinterpret_cast<void*>(&Im);
  g_rcVt[0] = reinterpret_cast<void*>(&RcIdx);
  for (int v = 0; v < 4; ++v)
    for (int l = 0; l < 2; ++l) g_tab[v][l] = Entry{v * 2 + l, 0, 100 + v * 10 + l, 64u * (v * 2 + l)};
  g_bits = 0xff;
  alignas(16) static uint8_t item[0x200], ctx[0x400];
  memset(item, 0, sizeof item), memset(ctx, 0, sizeof ctx);
  *reinterpret_cast<uint32_t*>(item + 0x108 + 4 * g_rcIdx) = 2;  // this context's view slot uses table view 2
  *reinterpret_cast<void**>(ctx + 0x370) = g_rc;
  const auto saved = g_dispatch;
  g_dispatch = &Dispatch;
  uint64_t h0 = 0, h = 0;
  bool ok = InstVolatile(item, ctx, &h0);
  int same = 0, follows = 0;
  ok = ok && InstVolatile(item, ctx, &h) && h == h0 ? (same++, true) : false;
  auto changed = [&](auto mutate, auto undo) {
    mutate();
    uint64_t x = 0;
    if (InstVolatile(item, ctx, &x) && x != h0) follows++;
    undo();
  };
  changed([] { g_tab[2][0].count++; }, [] { g_tab[2][0].count--; });
  changed([] { g_tab[2][1].count++; }, [] { g_tab[2][1].count--; });
  changed([] { g_tab[2][0].argOff += 64; }, [] { g_tab[2][0].argOff -= 64; });
  changed([] { g_tab[2][1].argOff += 64; }, [] { g_tab[2][1].argOff -= 64; });
  changed([] { g_argsObj = g_argsRaw[1]; }, [] { g_argsObj = g_argsRaw[0]; });
  // a new D3D buffer under the same DCS object (audit T4): args +0x20, instance buffer views +0x28 / +0x30
  changed([] { g_argsRaw[0][0x20] ^= 0x40; }, [] { g_argsRaw[0][0x20] ^= 0x40; });
  changed([] { g_bufRaw[2][0x30] ^= 0x40; }, [] { g_bufRaw[2][0x30] ^= 0x40; });
  changed([] { g_bufRaw[2][0x28] ^= 0x40; }, [] { g_bufRaw[2][0x28] ^= 0x40; });
  changed([] { g_bits ^= 1u << 4; }, [] { g_bits ^= 1u << 4; });
  changed([] { g_bufs[3] = g_bufRaw[5]; }, [] { g_bufs[3] = g_bufRaw[3]; });
  // another view's entries are not this item's inputs
  g_tab[1][0].count += 5, g_tab[1][1].argOff += 64;
  ok = ok && InstVolatile(item, ctx, &h) && h == h0 ? (same++, true) : false;
  g_tab[1][0].count -= 5, g_tab[1][1].argOff -= 64;
  g_dispatch = saved;
  Check(ok && same == 2 && follows == 10,
        "terrain rec guard: Instancer2 follows count, indirect-args offset and buffer of both LODs, bits, buffers; "
        "another view's entries leave it unchanged");
}

// Audit T10: the offsets, slots and signatures the forest guard relies on, read from the installed binary (the fakes
// above were written by the same hand as the code, and shared its wrong vt[33] argument order).
namespace realbin {
alignas(16) uint8_t g_im[0x400];  // an InstanceManager2 object (real vtable), its table and bit array below
alignas(16) uint8_t g_tab[4 * 3 * 0x10];
alignas(16) uint32_t g_bitsArr[4];
uint32_t* g_bitsPtr = g_bitsArr;
void* g_dispVt[16];
void* g_disp[1] = {g_dispVt};
void* Im(void*) { return g_im; }
void* Dispatch() { return g_disp; }
void* g_rcVt[4];
void* g_rc[1] = {g_rcVt};
int RcIdx(void*) { return 0; }
}  // namespace realbin
void RealBinaryTests() {
  using namespace realbin;
  HMODULE m = dcsinstall::LoadBinary(L"edterrainGraphics41.dll");
  if (!m) {
    dcsinstall::Skip("terrain rec: edterrainGraphics41.dll getters");
    return;
  }
  auto* base = reinterpret_cast<uint8_t*>(m);
  auto** vt = reinterpret_cast<void**>(base + 0x14f4f8);
  const bool cls = allocslab::RttiIs(base, vt, ".?AVInstanceManager2@edtg41@@");
  // the call site in Instancer2 vt[8] [0xb44be]: mov r9d, ebx (lod); lea r8, [rsp+0xf0] (&out); mov edx, r15d (view);
  // mov rcx, rsi; call [rax+0x108]: vt[33](im, view, &out, lod)
  static const uint8_t kSite[] = {0x44, 0x8b, 0xcb, 0x4c, 0x8d, 0x84, 0x24, 0xf0, 0x00, 0x00, 0x00, 0x41, 0x8b,
                                  0xd7, 0x48, 0x8b, 0xce, 0xff, 0x90, 0x08, 0x01, 0x00, 0x00};
  const bool site = memcmp(base + 0xb44be, kSite, sizeof(kSite)) == 0;
  Check(cls && site, "terrain rec: the installed build has InstanceManager2's vtable and vt[8]'s call of vt[33] as "
                     "(im, view, &out, lod) (byte check of the call site)");
  if (!cls || !site) {
    FreeLibrary(m);
    return;
  }
  // a manager with the real vtable: table [+0xe0] (per (view, lod) 0x10: +0 bit, +8 count, +0xc args offset),
  // bits [[+0x210]], args object at +0x370 (what vt[33] returns), buffer holders at +0x2f0.. +0x360
  memset(g_im, 0, sizeof g_im), memset(g_tab, 0, sizeof g_tab), memset(g_bitsArr, 0, sizeof g_bitsArr);
  memcpy(g_im, &vt, 8);
  void* tab = g_tab;
  memcpy(g_im + 0xe0, &tab, 8);
  void* bp = &g_bitsPtr;
  memcpy(g_im + 0x210, &bp, 8);
  for (int v = 0; v < 4; ++v)
    for (int l = 0; l < 3; ++l) {
      uint8_t* e = g_tab + (v * 3 + l) * 0x10;
      const int bit = v * 3 + l, count = 100 + v * 10 + l;
      const uint32_t off = 64u * (v * 3 + l);
      memcpy(e, &bit, 4), memcpy(e + 8, &count, 4), memcpy(e + 0xc, &off, 4);
    }
  g_bitsArr[0] = 0xfff;
  // the getters themselves, called as the guard calls them
  auto** ivt = vt;
  uint32_t out = 0xdeadbeef;
  void** ret = nullptr;
  bool direct = false;
  __try {
    const bool has = reinterpret_cast<bool (*)(void*, uint32_t, int)>(ivt[30])(g_im, 2, 1);
    const int cnt = reinterpret_cast<int (*)(void*, uint32_t, int)>(ivt[32])(g_im, 2, 1);
    ret = reinterpret_cast<void** (*)(void*, uint32_t, uint32_t*, int)>(ivt[33])(g_im, 2, &out, 1);
    direct = has && cnt == 121 && out == 64u * 7 && ret == reinterpret_cast<void**>(g_im + 0x370);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    direct = false;
  }
  Check(direct, "terrain rec: DCS's InstanceManager2 vt[30] / vt[32] / vt[33] read the (view, lod) entry; vt[33] writes "
                "the args offset through its third argument and returns the args holder");
  // the guard on them: InstVolatile through DCS's getters, following count and offset of this view only
  g_dispVt[11] = reinterpret_cast<void*>(&Im);
  g_rcVt[0] = reinterpret_cast<void*>(&RcIdx);
  alignas(16) static uint8_t item[0x200], ctx[0x400];
  memset(item, 0, sizeof item), memset(ctx, 0, sizeof ctx);
  *reinterpret_cast<uint32_t*>(item + 0x108) = 2;
  *reinterpret_cast<void**>(ctx + 0x370) = g_rc;
  const auto saved = g_dispatch;
  g_dispatch = &Dispatch;
  uint64_t h0 = 0, h1 = 0, h2 = 0, h3 = 0;
  const bool a = InstVolatile(item, ctx, &h0);
  int c21;
  memcpy(&c21, g_tab + (2 * 3 + 1) * 0x10 + 8, 4);
  c21++;
  memcpy(g_tab + (2 * 3 + 1) * 0x10 + 8, &c21, 4);
  const bool b = InstVolatile(item, ctx, &h1);
  uint32_t o20;
  memcpy(&o20, g_tab + (2 * 3 + 0) * 0x10 + 0xc, 4);
  o20 += 64;
  memcpy(g_tab + (2 * 3 + 0) * 0x10 + 0xc, &o20, 4);
  const bool c = InstVolatile(item, ctx, &h2);
  int c11;
  memcpy(&c11, g_tab + (1 * 3 + 1) * 0x10 + 8, 4);
  c11 += 5;
  memcpy(g_tab + (1 * 3 + 1) * 0x10 + 8, &c11, 4);
  const bool d = InstVolatile(item, ctx, &h3);
  g_dispatch = saved;
  FreeLibrary(m);
  Check(a && b && c && d && h1 != h0 && h2 != h1 && h3 == h2,
        "terrain rec guard: with DCS's own getters Instancer2's guard follows this view's count and args offset, not "
        "another view's (no fault)");
}

void Run() {
  g_prepareOnRt = true;  // the bench makes the deferred contexts on first use (live: Tick, off the frame)
  OffTests();
  InstGuardTests();
  RealBinaryTests();
  GuardTests();
  CompareTests();
  PathTests();
  ReplayBenchTests();
  g_prepareOnRt = false;
}

}  // namespace trectest
