// The plan of a terrain shader (terrain_plan.h), as empty_item_skip.h asks for it:
// - the walk of a hand-built 7-node binder map returns the binders in order, and DCS's own MetaShaderImpl2::setupParams (metaShader.dll of the install,
//   loaded without its imports) calls them in the same order, each with the item's sub-item of its number;
// - a shader with a GeometryBinder, a MaterialBinder and a MaterialParamsArrayBinder has a plan: classes, buffer counts, parameters;
// - a binder of another class, a getter's parameter (type 13) and an unknown type have none, a broken map or list is a contained fault.
#pragma once

namespace tplantest {

using namespace tplan;

struct Node {  // MSVC std::_Tree_node: _Left, _Parent, _Right, _Color, _Isnil, value (binder at +0x40, sub at +0x48)
  uint8_t raw[0x50] = {};
  void Set(Node* l, Node* p, Node* r, bool nil, void* binder, void* sub) {
    memcpy(raw, &l, 8);
    memcpy(raw + 8, &p, 8);
    memcpy(raw + 0x10, &r, 8);
    raw[0x19] = nil ? 1 : 0;
    memcpy(raw + 0x40, &binder, 8);
    memcpy(raw + 0x48, &sub, 8);
  }
};
template <typename T>
void Put(uint8_t* at, T v) {
  memcpy(at, &v, sizeof(v));
}

// ---------------------------------------------------------------------------
// The walk, and DCS's own
// ---------------------------------------------------------------------------
struct FakeBinder {
  void** vt;
  int index;
};
std::vector<std::pair<int, void*>> g_calls;  // (binder, the render sub-item it was given)
uint64_t __fastcall FakeBind(void* b, void*, void*, void* rsub, void*) {
  g_calls.push_back({static_cast<FakeBinder*>(b)->index, rsub});
  return 1;
}
void WalkTests() {
  Node head, n[7];
  FakeBinder fb[7];
  static void* vt[7][8];
  int subs[7];
  void* fbp[7];
  for (int i = 0; i < 7; ++i) {
    for (int s = 0; s < 8; ++s) vt[i][s] = reinterpret_cast<void*>(&FakeBind);
    fb[i].vt = vt[i], fb[i].index = i, fbp[i] = &fb[i];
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
  Put(impl + 0x3c8, H);
  void* walked[16];
  bool inorder = WalkBindersRaw(impl, walked, 16) == 7;
  for (int i = 0; inorder && i < 7; ++i) inorder = walked[i] == fbp[i];
  Check(inorder, "terrain plan: the binder map walk returns the 7 binders in order");

  HMODULE m = dcsinstall::LoadBinary(L"metaShader.dll");
  if (!m) {
    dcsinstall::Skip("terrain plan: DCS's setupParams");
    return;
  }
  auto* base = reinterpret_cast<uint8_t*>(m);
  auto** implVt = reinterpret_cast<void**>(base + 0xd9cc8);
  const bool build = allocslab::RttiIs(base, implVt, ".?AVMetaShaderImpl2@render@@") && implVt[14] == base + 0x723a0 && implVt[15] == base + 0x71fa0;
  Check(build, "terrain plan: the installed metaShader.dll is the analysed build (Impl2 vtable, slots 14 and 15)");
  if (build) {
    // item: [0] = null (no RenderAPI call after the loop), +0x18 = render sub-items, 16 bytes apart
    uint8_t rsubs[7 * 16] = {}, item[0x20] = {};
    int rs[7], ctx;
    for (int i = 0; i < 7; ++i) Put(rsubs + 16 * i, &rs[i]);
    Put(item + 0x18, static_cast<uint8_t*>(rsubs));
    g_calls.clear();
    using SetupFn = uint64_t(__fastcall*)(void* self, void* item, void* ctx, uint64_t a4);
    const uint64_t r = reinterpret_cast<SetupFn>(base + 0x723a0)(impl, item, &ctx, 0);
    bool order = (r & 0xff) == 1 && g_calls.size() == 7;
    for (int i = 0; order && i < 7; ++i) order = g_calls[i].first == i && g_calls[i].second == &rs[i];
    Check(order, "terrain plan: DCS's setupParams calls the 7 binders in our walk's order, with the item's sub-items");
  }
  FreeLibrary(m);
}

// ---------------------------------------------------------------------------
// A shader's plan, on hand-built objects
// ---------------------------------------------------------------------------
void *g_vtGeo[8], *g_vtBase[8], *g_vtMpa[8], *g_vtOther[8];  // only their identity matters
struct Shader {
  uint8_t shader[0xd0] = {};  // DX11Shader: +0xc8 handle table
  std::vector<uint8_t> table = std::vector<uint8_t>(16 * 0x50, 0);
  struct Binder {
    void** vt;
  } bGeo{g_vtGeo}, bBase{g_vtBase}, bMpa{g_vtMpa}, bOther{g_vtOther};
  Node head, n[3];  // in order: geometry, material, parameter array
  uint8_t ssGeo[0x90] = {}, ssBase[0x20] = {}, ssMpa[0x90] = {};
  std::vector<uint8_t> geoRecs = std::vector<uint8_t>(0x98, 0);
  uint8_t pHead[0x110] = {}, p[3][0x110] = {};  // BaseBinder's parameter list: the sentinel and three
  uint8_t impl[0x3d0] = {};
  Shader() {
    Put(shader + 0xc8, table.data());
    n[1].Set(&n[0], &head, &n[2], false, &bBase, ssBase);
    n[0].Set(&head, &n[1], &head, false, &bGeo, ssGeo);
    Third(&bMpa);
    head.Set(&n[0], &n[1], &n[2], true, nullptr, nullptr);
    Put(impl + 0x48, static_cast<uint8_t*>(shader));
    Put(impl + 0x3c8, &head);
    Put(ssGeo + 0x50, geoRecs.data()), Put(ssGeo + 0x58, geoRecs.data() + 0x98);  // one buffer record, no stream record
    const int types[3] = {5, 8, 10}, idx[3] = {1, 0, 2};  // a float, a vec4, a texture
    for (int i = 0; i < 3; ++i) {
      Put(p[i], i < 2 ? static_cast<uint8_t*>(p[i + 1]) : static_cast<uint8_t*>(pHead));
      Put(p[i] + 0xc0, int32_t{types[i]}), Put(p[i] + 0xb8, int64_t{i}), Put(p[i] + 0xc4, int32_t{idx[i]}), Put(p[i] + 0x108, int64_t{-1});
    }
    Put(pHead, static_cast<uint8_t*>(p[0]));
    Put(ssBase + 0x10, static_cast<uint8_t*>(pHead));
  }
  void Third(Binder* b) { n[2].Set(&head, &n[1], &head, false, b, ssMpa); }
};
void PlanTests() {
  const Env saved = eiskip::g_env;
  Env& e = eiskip::g_env;
  e = Env{};
  e.vtGeo = g_vtGeo, e.vtMatBind = g_vtBase, e.vtMpa = g_vtMpa;
  Shader s;
  auto plan = [&](ShaderPlan& p) { return eiskip::PlanRaw(s.impl, p); };
  {
    ShaderPlan p;
    bool ok = plan(p) == kGOk && p.b.size() == 3 && p.nTex == 1 && p.b[0].kind == kBkGeo && p.b[0].n50 == 1 && p.b[0].n68 == 0 && p.b[1].kind == kBkBase &&
              p.b[1].params.size() == 3 && p.b[2].kind == kBkMpa;
    auto is = [&](int i, int kind, uint32_t off, uint32_t size, int idx) {
      const ParamPlan& q = p.b[1].params[static_cast<size_t>(i)];
      return q.kind == kind && q.off == off && q.size == size && q.idx == idx;
    };
    ok = ok && is(0, 1, 0x68, 4, 1) && is(1, 1, 0xb0, 16, 0) && is(2, 3, 0xe0, 16, 2);
    Check(ok, "terrain plan: geometry, material and parameter-array binders: their classes, buffer counts and parameters");
  }
  {
    ShaderPlan p;
    s.Third(&s.bOther);
    const int r = plan(p);
    s.Third(&s.bMpa);
    Check(r == kGContext, "terrain plan: a shader with a binder of another class has none");
  }
  auto withType = [&](int type) {
    ShaderPlan p;
    Put(s.p[0] + 0xc0, int32_t{type});
    const int r = plan(p);
    Put(s.p[0] + 0xc0, int32_t{5});
    return r;
  };
  Check(withType(13) == kGVirtualParam && withType(16) == kGUnknownParam, "terrain plan: a getter's parameter (type 13) or an unknown type: none");
  const bool before = eiskip::g_readFault.exchange(false);
  auto faults = [&](uint8_t* at) {
    uint8_t* was;
    memcpy(&was, at, 8);
    Put(at, reinterpret_cast<void*>(0x10));
    ShaderPlan p;
    const bool r = plan(p) == kGFault && eiskip::g_readFault.exchange(false);
    Put(at, was);
    return r;
  };
  Check(faults(s.impl + 0x3c8) && faults(s.ssBase + 0x10), "terrain plan: a broken binder map or parameter list is a contained fault, and the lever hears of it");
  eiskip::g_readFault = before;
  eiskip::g_env = saved;
}

void Run() {
  WalkTests();
  PlanTests();
}

}  // namespace tplantest
