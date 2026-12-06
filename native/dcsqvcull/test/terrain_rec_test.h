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
  changes("the vertex stream object's buffer", [&] { World::Put(w.streamObj + 8, uint64_t{77}); },
          [&] { World::Put(w.streamObj + 8, uint64_t{0}); });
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
    w.n[2].Set(&w.head, &w.n[1], &w.head, false, &w.bCtx, w.ssMpa);  // a context binder in the map
    Guard g;
    const int r = ItemGuard(e, w.mat, w.item, 0, 0, g);
    w.n[2].Set(&w.head, &w.n[1], &w.head, false, &w.bMpa, w.ssMpa);
    Check(r == kGContext, "terrain rec: a shader with a context binder is out of scope");
  }
  {
    World::Put(w.p[0] + 0xc0, int32_t{13});
    Guard g;
    const int r = ItemGuard(e, w.mat, w.item, 0, 0, g);
    World::Put(w.p[0] + 0xc0, int32_t{5});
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

void OffTests() {
  const int s0 = g_state.load();
  Keys k;
  Tick(k);
  Check(g_state.load() == 0 && (s0 == 0 || s0 == -1) && !g_on.load() && !g_hTerr.on && !g_hMat.on && !g_hApply.on,
        "terrain rec: Observe=0: nothing installed, nothing on");
}

void Run() {
  OffTests();
  GuardTests();
  CompareTests();
  PathTests();
}

}  // namespace trectest
