// What DCS's terrain shaders read from an item: the plan of one shader, for empty_item_skip.h. Reads only; the caller guards them (SEH).
//
// A terrain item's shader (MetaShaderImpl2) holds its binders in a std::map at impl+0x3c8 (node: +0x40 binder, +0x48 the binder's shader sub-item) and calls
// them in the map's order, each with the item's sub-item of the same number [V metaShader 0x723a0, 0x71fa0]. Four classes read nothing but these two sub-items:
//  - GeometryBinder / SubGeometryBinder: the item's buffers, as many as the shader sub-item has records (+0x50, +0x68; 0x98 bytes each);
//  - MaterialBinder and StaticBinder (BaseBinder::render): the parameter list at +0x10 (node: type +0xc0, handle +0xb8, index +0xc4, aux handle +0x108), each
//    a value or texture of the item's array for that type (ParamArray);
//  - MaterialParamsArrayBinder: one buffer.
// A shader with a binder of another class, or with a parameter that is a getter's (type 13), has no plan.
// InitEnv finds the vtables at the analysed build's places and checks each by its RTTI name: another build of DCS gives false.
//
// Included once from main.cpp (main/features.inc) after alloc_slab.h (allocslab::RttiIs), shadow_tex.h and gb_batch.h (the texture classes).
#pragma once

namespace tplan {

constexpr uint32_t kMatVt = 0x151850, kInstVt = 0x1513f8;     // edterrainGraphics41: MetaMaterial, _Instancer2
constexpr uint32_t kGeoVt = 0x152f80, kSubGeoVt = 0x153790, kMatBindVt = 0x1532c0, kMpaVt = 0x1533e0;  // etg
constexpr uint32_t kStaticVt = 0xdc420;                       // metaShader StaticBinder
constexpr uint32_t kRendererVt = 0xb2a60;                     // dx11backend DX11Renderer

// ---------------------------------------------------------------------------
// Hashing
// ---------------------------------------------------------------------------
struct H {
  uint64_t v = 1469598103934665603ull;
  void U(uint64_t x) { v = (v ^ x) * 1099511628211ull; }
  void P(const void* p) { U(reinterpret_cast<uintptr_t>(p)); }
  void B(const uint8_t* p, size_t n) {  // 8 bytes per step (the guard hashes many small values per item)
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
      uint64_t w;
      memcpy(&w, p + i, 8);
      U(w);
    }
    if (i < n) {
      uint64_t w = 0;
      memcpy(&w, p + i, n - i);
      U(w ^ (static_cast<uint64_t>(n - i) << 56));
    }
  }
};

// ---------------------------------------------------------------------------
// Binder classes (vtables of the analysed build)
// ---------------------------------------------------------------------------
enum BinderKind : int { kBkNone = 0, kBkGeo, kBkBase, kBkMpa, kBkOther };
struct Env {
  uint8_t* etg = nullptr;
  uint8_t* ms = nullptr;
  uint8_t* dx = nullptr;
  void* vtGeo = nullptr;
  void* vtSubGeo = nullptr;
  void* vtMatBind = nullptr;
  void* vtMpa = nullptr;
  void* vtStatic = nullptr;
  void* vtMat = nullptr;
  void* vtInst = nullptr;
  gbbatch::TexEnv tex;
  bool texOk = false;
};

inline BinderKind KindOf(const Env& e, void* vt) {
  if (vt == e.vtGeo || vt == e.vtSubGeo) return kBkGeo;
  if (vt == e.vtMatBind || vt == e.vtStatic) return kBkBase;
  if (vt == e.vtMpa) return kBkMpa;
  return kBkOther;
}

// The binder map walk, exactly as DCS's loop advances (MSVC tree successor, _Isnil at +0x19) [V 0x723cd-0x7247a].
// Returns the number of binders (at most max), -1 on a fault or an implausible map (a damaged one can hold a cycle: every
// walk has a step limit).
constexpr int kMaxTreeDepth = 64;
int WalkBindersRaw(void* impl, void** out, int max) {
  auto* p = static_cast<uint8_t*>(impl);
  auto* head = *reinterpret_cast<uint8_t**>(p + 0x3c8);
  auto* node = *reinterpret_cast<uint8_t**>(head);
  int n = 0;
  for (int steps = 0; node != head; ++steps) {
    if (steps > 256) return -1;
    if (n < max) out[n] = *reinterpret_cast<void**>(node + 0x40);
    ++n;
    auto* r = *reinterpret_cast<uint8_t**>(node + 0x10);
    if (!r[0x19]) {
      node = r;
      int down = 0;
      for (auto* l = *reinterpret_cast<uint8_t**>(node); !l[0x19]; l = *reinterpret_cast<uint8_t**>(node)) {
        if (++down > kMaxTreeDepth) return -1;
        node = l;
      }
    } else {
      int up = 0;
      auto* par = *reinterpret_cast<uint8_t**>(node + 8);
      while (!par[0x19] && node == *reinterpret_cast<uint8_t**>(par + 0x10)) {
        if (++up > kMaxTreeDepth) return -1;
        node = par;
        par = *reinterpret_cast<uint8_t**>(par + 8);
      }
      node = par;
    }
  }
  return n < max ? n : max;
}

enum GuardWhy : int { kGOk = 0, kGContext, kGVirtualParam, kGUnknownParam, kGFault, kGTexture, kGShape, kGuardWhys };

// Element bytes of BaseBinder parameter types (0 = not a value read from the sub-item).
inline int ParamArray(int type, uint32_t* off, uint32_t* size) {
  switch (type) {
    case 1: *off = 0x08, *size = 4; return 1;
    case 5: *off = 0x68, *size = 4; return 1;
    case 6: *off = 0x80, *size = 8; return 1;
    case 7: *off = 0x98, *size = 12; return 1;
    case 8: *off = 0xb0, *size = 16; return 1;
    case 9: *off = 0xc8, *size = 24; return 2;   // texture triple: [0] aux, [8] texture
    case 10: *off = 0xe0, *size = 16; return 3;  // texture pair: [0] texture, aux -1
    case 11: *off = 0xf8, *size = 24; return 2;
    case 12: *off = 0x110, *size = 16; return 3;
    case 14: *off = 0x158, *size = 4; return 1;
    case 15: *off = 0x140, *size = 16; return 1;
    case 2: case 3: case 4: return 0;            // DCS logs and skips them
    default: return -1;
  }
}

// ---- The static part of the guard, per shader (MetaShaderImpl2): the binder map, each binder's class and shader
// sub-item, BaseBinder's parameter list (type, handle, index, aux, the array and element size it reads, the texture
// variable's type) and GeometryBinder's record counts. Built once per shader and reused; rebuilt when the map's head
// or first node changes, and every 256 frames (bounds how long a changed list could go unseen; the metashader
// parameter lists are built with the shader and not edited afterwards). The per-item part reads only the render
// sub-items' values. Render thread only.
struct ParamPlan {
  int32_t kind;  // ParamArray: 1 value, 2 texture triple, 3 texture pair
  uint32_t off, size;
  int32_t idx;
  int32_t texType;
  int64_t handle;
};
struct BinderPlan {
  BinderKind kind = kBkNone;
  std::vector<ParamPlan> params;  // BaseBinder
  uint32_t n50 = 0, n68 = 0;      // GeometryBinder: buffer / stream records of the shader sub-item
};
struct ShaderPlan {
  uint8_t* head = nullptr;
  uint8_t* first = nullptr;
  uint64_t built = 0;  // frame
  uint64_t staticHash = 0;
  int why = kGOk;
  int nTex = 0;
  std::vector<BinderPlan> b;
};

int BuildShaderPlanRaw(const Env& e, uint8_t* impl, ShaderPlan& p) {
  H h;
  void* binders[64];
  const int n = WalkBindersRaw(impl, binders, 64);
  if (n < 0 || n >= 64) return kGShape;
  auto* shader = *reinterpret_cast<uint8_t**>(impl + 0x48);
  auto* table = *reinterpret_cast<uint8_t**>(shader + 0xc8);
  auto* head = *reinterpret_cast<uint8_t**>(impl + 0x3c8);
  auto* node = *reinterpret_cast<uint8_t**>(head);
  for (int i = 0; i < n; ++i) {
    void* vt = *reinterpret_cast<void**>(binders[i]);
    BinderPlan bp;
    bp.kind = KindOf(e, vt);
    if (bp.kind == kBkOther) return kGContext;
    auto* ss = *reinterpret_cast<uint8_t**>(node + 0x48);
    h.U(static_cast<uint64_t>(bp.kind)), h.P(vt), h.P(ss);
    if (bp.kind == kBkBase) {
      auto* ph = *reinterpret_cast<uint8_t**>(ss + 0x10);
      int steps = 0;
      for (auto* pn = *reinterpret_cast<uint8_t**>(ph); pn != ph; pn = *reinterpret_cast<uint8_t**>(pn)) {
        if (++steps > 512) return kGShape;
        const int type = *reinterpret_cast<int32_t*>(pn + 0xc0);
        ParamPlan pp{};
        pp.handle = *reinterpret_cast<int64_t*>(pn + 0xb8);
        pp.idx = *reinterpret_cast<int32_t*>(pn + 0xc4);
        h.U(static_cast<uint64_t>(type)), h.U(static_cast<uint64_t>(pp.handle)), h.U(static_cast<uint64_t>(pp.idx));
        h.U(*reinterpret_cast<uint64_t*>(pn + 0x108));
        if (type == 13) return kGVirtualParam;
        pp.kind = ParamArray(type, &pp.off, &pp.size);
        if (pp.kind < 0) return kGUnknownParam;
        if (pp.kind == 0) continue;
        if (pp.idx < 0 || pp.idx > 4096) return kGShape;
        pp.texType = -1;
        if (pp.kind >= 2) {
          if (++p.nTex > 24) return kGShape;
          pp.texType = pp.handle >= 0 ? *reinterpret_cast<int32_t*>(table + pp.handle * 0x50 + 0xc) : -1;
        }
        bp.params.push_back(pp);
      }
    } else if (bp.kind == kBkGeo) {
      for (uint32_t vec : {0x50u, 0x68u}) {
        auto* rb = *reinterpret_cast<uint8_t**>(ss + vec);
        auto* re = *reinterpret_cast<uint8_t**>(ss + vec + 8);
        if (re < rb || re - rb > 0x98 * 64) return kGShape;
        const uint32_t cnt = static_cast<uint32_t>((re - rb) / 0x98);
        for (uint32_t k = 0; k < cnt; ++k)
          h.U(*reinterpret_cast<uint64_t*>(rb + k * 0x98 + 0x88)), h.U(*reinterpret_cast<uint64_t*>(rb + k * 0x98 + 0x90));
        (vec == 0x50u ? bp.n50 : bp.n68) = cnt;
      }
    } else if (bp.kind == kBkMpa) {
      h.U(*reinterpret_cast<uint64_t*>(ss + 0x80));
    }
    p.b.push_back(std::move(bp));
    auto* r = *reinterpret_cast<uint8_t**>(node + 0x10);  // advance exactly like WalkBindersRaw
    if (!r[0x19]) {
      node = r;
      int down = 0;
      for (auto* l = *reinterpret_cast<uint8_t**>(node); !l[0x19]; l = *reinterpret_cast<uint8_t**>(node)) {
        if (++down > kMaxTreeDepth) return kGShape;
        node = l;
      }
    } else {
      int up = 0;
      auto* par = *reinterpret_cast<uint8_t**>(node + 8);
      while (!par[0x19] && node == *reinterpret_cast<uint8_t**>(par + 0x10)) {
        if (++up > kMaxTreeDepth) return kGShape;
        node = par;
        par = *reinterpret_cast<uint8_t**>(par + 8);
      }
      node = par;
    }
  }
  p.staticHash = h.v;
  return kGOk;
}

bool InitEnv(Env& e) {
  e.etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  e.ms = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"metaShader.dll"));
  e.dx = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"dx11backend.dll"));
  if (!e.etg || !e.ms || !e.dx) return false;
  e.vtGeo = e.etg + kGeoVt, e.vtSubGeo = e.etg + kSubGeoVt, e.vtMatBind = e.etg + kMatBindVt, e.vtMpa = e.etg + kMpaVt;
  e.vtStatic = e.ms + kStaticVt, e.vtMat = e.etg + kMatVt, e.vtInst = e.etg + kInstVt;
  const bool ok =
      allocslab::RttiIs(e.etg, static_cast<void**>(e.vtGeo), ".?AVGeometryBinder@@") &&
      allocslab::RttiIs(e.etg, static_cast<void**>(e.vtSubGeo), ".?AVSubGeometryBinder@@") &&
      allocslab::RttiIs(e.etg, static_cast<void**>(e.vtMatBind), ".?AVMaterialBinder@@") &&
      allocslab::RttiIs(e.etg, static_cast<void**>(e.vtMpa), ".?AVMaterialParamsArrayBinder@@") &&
      allocslab::RttiIs(e.ms, static_cast<void**>(e.vtStatic), ".?AVStaticBinder@@") &&
      allocslab::RttiIs(e.etg, static_cast<void**>(e.vtMat), ".?AVMetaMaterial@edtg41@@") &&
      allocslab::RttiIs(e.etg, static_cast<void**>(e.vtInst), ".?AVMetaMaterial_Instancer2@edtg41@@") &&
      allocslab::RttiIs(e.dx, reinterpret_cast<void**>(e.dx + kRendererVt), ".?AVDX11Renderer@RenderAPI@@");
  if (!ok) return false;
  e.tex.texVtbl = e.dx + shadowtex::kTexVtbl;
  e.tex.inner[0] = e.dx + shadowtex::kInnerFile;
  e.tex.inner[1] = e.dx + shadowtex::kInnerArray;
  e.tex.inner[2] = e.dx + shadowtex::kInnerDummy;
  e.tex.getDesc = reinterpret_cast<gbbatch::GetDescFn>(e.dx + shadowtex::kGetDesc);
  e.tex.compat = reinterpret_cast<gbbatch::CompatFn>(e.dx + shadowtex::kCompat);
  e.texOk = allocslab::RttiIs(e.dx, static_cast<void**>(const_cast<void*>(e.tex.texVtbl)), ".?AVDX11Texture@RenderAPI@@");
  return true;
}

}  // namespace tplan
