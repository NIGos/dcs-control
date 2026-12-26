// The accumulation, scan and veil compute shaders and their objects
// Part of symbology.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Compute shaders: the accumulation (MODE 0: TYPE 1 / 2, INIT 1 for the view's first run) and the scan (MODE 1: the
// tile signatures at a run's start, MODE 2: changed tiles at its end -> the type's box)
// ---------------------------------------------------------------------------
const char kCsHlsl[] = R"(
cbuffer P : register(b0) {
  uint4 win;  // the window in DCS's HDR target: x, y, w, h
  uint4 atl;  // the class atlas origin of the window x, y; the view; bits 0-3: the window's left / top / right /
              // bottom edge lies inside the view; bit 4: this helmet run's symbols stand still (helmet_fixed.h): class 1
  uint4 box;  // the view's box in the target: x, y, w, h
  uint4 scn;  // tiles x, y, sampled strip first row and height
  float4 fov; // R97: the view's FOV tangents (left, right, up, down) and its rotation (view -> tracking, rows) for
  float4 rot[3]; //      the tracking-space angles of the type 1 texels' groups
};
Texture2D<float4> hdr : register(t0);
#if MODE == 5
Texture2D<float4> pre : register(t1);
RWTexture2D<float4> em : register(u0);
RWBuffer<uint> st : register(u1);
RWTexture2D<uint> cls : register(u2);
#elif MODE == 0 || MODE == 4
Texture2D<float4> pre : register(t1);
RWTexture2D<float4> acc : register(u0);
RWBuffer<uint> st : register(u1);
RWTexture2D<uint> cls : register(u2);
#elif MODE == 3
Texture2D<float4> accT : register(t1);
RWTexture2D<float4> em : register(u0);
RWTexture2D<uint> clsU : register(u1);  // R97: the slot's class atlas (1 byte read per texel; acc only where != 0)
#else
RWTexture2D<uint> sig : register(u0);
RWBuffer<uint> st : register(u1);
#endif
#if MODE == 3 || MODE == 5
float3 DecB(float3 u) {  // the linear light of a UNORM8 texel's bytes
  float3 b = round(saturate(u) * 255.0) / 255.0;
  return float3(b.r <= 0.04045 ? b.r / 12.92 : pow((b.r + 0.055) / 1.055, 2.4),
                b.g <= 0.04045 ? b.g / 12.92 : pow((b.g + 0.055) / 1.055, 2.4),
                b.b <= 0.04045 ? b.b / 12.92 : pow((b.b + 0.055) / 1.055, 2.4));
}
#endif
#if MODE == 5
// The nearest fp16 value (the atlas's format), so the store is exact: D3D lets the conversion truncate, which moved a
// dark pixel under a bright symbol by one code.
float3 Near16(float3 x) { return asfloat((asuint(x) + 0x1000u) & 0xffffe000u); }
#endif
#if TYPE == 2
#define KIND ((atl.w & 16u) ? 1u : 2u)
#else
#define KIND uint(TYPE)
#endif
groupshared uint gs[8];
void Bound(uint x0, uint y0, uint x1, uint y1) {
  InterlockedMax(gs[0], 0xffffffffu - x0);
  InterlockedMax(gs[1], 0xffffffffu - y0);
  InterlockedMax(gs[2], x1);
  InterlockedMax(gs[3], y1);
}
// R97: the view-relative azimuth / elevation box of the view-pixel rectangle [x0, x1] x [y0, y1] (its corners: the
// azimuth is monotonic in x, the elevation's extremes are at the corners), (a + 2) * 2^30 into st[ob .. ob + 3] (the
// minimum as ~x). Once per group, from the group's changed-texel box (or a changed scan tile).
#if MODE != 3
// R97: an atomic max only when the (possibly stale, never larger) current value is below: one global atomic per word
// and group was R95's main accumulation cost on a large window (contention on the 4 box words).
void MaxTo(uint i, uint v) {
  if (v > st[i]) InterlockedMax(st[i], v);
}
uint EncA(float a) { return (uint)((a + 4.0) * 536870912.0); }
float2 TrackAng(float x, float y) {  // the tracking-space azimuth (from the view's own, RotRows) / elevation of view pixel (x, y)
  float3 c = float3(fov.x + x / float(box.z) * (fov.y - fov.x), fov.z - y / float(box.w) * (fov.z - fov.w), -1);
  float3 d = float3(dot(rot[0].xyz, c), dot(rot[1].xyz, c), dot(rot[2].xyz, c));
  return float2(atan2(d.x, -d.z), atan2(d.y, sqrt(d.x * d.x + d.z * d.z)));
}
void AngOut(uint ob, float x0, float y0, float x1, float y1) {
  float2 a = TrackAng(x0, y0), b = TrackAng(x1, y0), c = TrackAng(x0, y1), d = TrackAng(x1, y1);
  float2 lo = min(min(a, b), min(c, d)), hi = max(max(a, b), max(c, d));
  MaxTo(ob + 0, 0xffffffffu - EncA(lo.x));
  MaxTo(ob + 1, 0xffffffffu - EncA(lo.y));
  MaxTo(ob + 2, EncA(hi.x));
  MaxTo(ob + 3, EncA(hi.y));
}
#endif
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
  if (gi < 8) gs[gi] = 0;
  GroupMemoryBarrierWithGroupSync();
  uint base = atl.z * 32u;
#if MODE == 4
  // Diagnostic sample only. Count changes per run (including outside
  // the window), never infer a pixel count from a changed 8x8 tile.
  if (id.x < box.z && id.y < scn.w) {
    uint2 xy = box.xy + id.xy + uint2(0, scn.z);
    if (any(asuint(hdr.Load(int3(xy,0))) != asuint(pre.Load(int3(id.xy,0))))) {
      InterlockedAdd(gs[0], 1u);
      if (any(xy < win.xy) || any(xy >= win.xy + win.zw)) InterlockedAdd(gs[1], 1u);
    }
  }
  GroupMemoryBarrierWithGroupSync();
  if (gi < 2 && gs[gi]) InterlockedAdd(st[base + (TYPE == 2 ? 30u : 28u) + gi], gs[gi]);
#elif MODE == 0
  if (id.x < win.z && id.y < win.w) {
    float4 h = hdr.Load(int3(win.xy + id.xy, 0));
    float4 a = pre.Load(int3(id.xy, 0));
    bool ch = any(asuint(h) != asuint(a));
    float4 d = ch ? h - a : float4(0, 0, 0, 0);
#if INIT
    acc[id.xy] = d;
    cls[atl.xy + id.xy] = ch ? KIND : 0u;
#else
    if (ch) {
      acc[id.xy] = acc[id.xy] + d;
      cls[atl.xy + id.xy] = KIND;
    }
#endif
    if (ch) {
      uint vx = win.x - box.x + id.x, vy = win.y - box.y + id.y;
      Bound(vx, vy, vx + 1, vy + 1);
      InterlockedAdd(gs[5], 1u);
      bool edge = ((atl.w & 1u) && id.x < 2) || ((atl.w & 2u) && id.y < 2) || ((atl.w & 4u) && id.x + 2 >= win.z) ||
                  ((atl.w & 8u) && id.y + 2 >= win.w);
      if (edge) InterlockedAdd(gs[4], 1u);
      // the coverage alpha (R94): the target's alpha before the run ~0 and the run's added alpha in [0, 1]
      bool aok = abs(a.a) <= 1.0 / 512.0 && d.a >= -1.0 / 512.0 && d.a <= 1.0 + 1.0 / 512.0;
      if (!aok) InterlockedAdd(gs[6], 1u);
      else if (d.a >= 0.75) InterlockedAdd(gs[7], 1u);  // R97: an opaque core (a coverage alpha has them)
    }
  }
  GroupMemoryBarrierWithGroupSync();
  uint ob = base + (TYPE == 2 ? 4u : 0u);
  if (gi == 0 && gs[2]) {
    MaxTo(ob + 0, gs[0]);
    MaxTo(ob + 1, gs[1]);
    MaxTo(ob + 2, gs[2]);
    MaxTo(ob + 3, gs[3]);
  }
  if (gi == 1 && gs[4]) InterlockedAdd(st[base + 8], gs[4]);
  if (gi == 2 && gs[5]) InterlockedAdd(st[base + 9], gs[5]);
  if (gi == 3 && gs[6]) InterlockedAdd(st[base + 10], gs[6]);
  if (gi == 4 && gs[7]) InterlockedAdd(st[base + 11], gs[7]);
#if TYPE == 1
  // R97: the group's changed-texel box (view pixels, gs[0..3]) as view-relative angles, once per group
  if (gi == 5 && gs[2]) {
    float vx0 = float(0xffffffffu - gs[0]), vy0 = float(0xffffffffu - gs[1]);
    AngOut(base + 20u, vx0, vy0, float(gs[2]), float(gs[3]));
  }
#endif
#elif MODE == 5
  // A late helmet's run (OverlayLDRPass, 8-bit target): the light it added, from the bytes before and after it.
  if (id.x < win.z && id.y < win.w) {
    float3 h = hdr.Load(int3(win.xy + id.xy, 0)).rgb;
    float3 a = pre.Load(int3(id.xy, 0)).rgb;
    bool ch = any(h != a);
#if INIT
    em[atl.xy + id.xy] = float4(ch ? Near16(DecB(h) - DecB(a)) : float3(0, 0, 0), 0);
    cls[atl.xy + id.xy] = ch ? KIND : 0u;
#else
    if (ch) {
      em[atl.xy + id.xy] = float4(Near16(em[atl.xy + id.xy].rgb + (DecB(h) - DecB(a))), 0);
      cls[atl.xy + id.xy] = KIND;
    }
#endif
    if (ch) {
      uint vx = win.x - box.x + id.x, vy = win.y - box.y + id.y;
      Bound(vx, vy, vx + 1, vy + 1);
      InterlockedAdd(gs[5], 1u);
      bool edge = ((atl.w & 1u) && id.x < 2) || ((atl.w & 2u) && id.y < 2) || ((atl.w & 4u) && id.x + 2 >= win.z) ||
                  ((atl.w & 8u) && id.y + 2 >= win.w);
      if (edge) InterlockedAdd(gs[4], 1u);
    }
  }
  GroupMemoryBarrierWithGroupSync();
  if (gi == 0 && gs[2]) {
    MaxTo(base + 4, gs[0]);
    MaxTo(base + 5, gs[1]);
    MaxTo(base + 6, gs[2]);
    MaxTo(base + 7, gs[3]);
  }
  if (gi == 1 && gs[4]) InterlockedAdd(st[base + 8], gs[4]);
  if (gi == 2 && gs[5]) {  // no coverage alpha in E.a here: every changed texel counts as one without
    InterlockedAdd(st[base + 9], gs[5]);
    InterlockedAdd(st[base + 10], gs[5]);
  }
#elif MODE == 3
  // E's first term from the bytes DCS's target holds (t0: its UNORM view): E = dec(F) - dec(C), the pixel shader left
  // dec(C) in the atlas (a GPU's float -> UNORM8 conversion need not be the shader's round-half-up, R95 doc).
  if (id.x < win.z && id.y < win.w && clsU[atl.xy + id.xy] != 0u) {
    float4 d = accT.Load(int3(id.xy, 0));
    if (any(d != 0)) {
      float3 f = DecB(hdr.Load(int3(win.xy + id.xy, 0)).rgb);
      float4 e = em[atl.xy + id.xy];
      em[atl.xy + id.xy] = float4(f - e.rgb, e.a);
    }
  }
#else
  if (id.x < scn.x && id.y < scn.y) {
    uint x0 = id.x * 8u, y0 = id.y * 8u;
    uint x1 = min(x0 + 8u, box.z), y1 = min(y0 + 8u, box.w);
    uint hs = 2166136261u;
    for (uint y = y0; y < y1; ++y)
      for (uint x = x0; x < x1; ++x) {
        uint4 u = asuint(hdr.Load(int3(box.x + x, box.y + y, 0)));
        hs = (hs ^ u.x) * 16777619u;
        hs = (hs ^ u.y) * 16777619u;
        hs = (hs ^ u.z) * 16777619u;
        hs = (hs ^ u.w) * 16777619u;
      }
#if MODE == 1
    sig[id.xy] = hs;
#else
    if (sig[id.xy] != hs) Bound(x0, y0, x1, y1);
#endif
  }
#if MODE == 2
  GroupMemoryBarrierWithGroupSync();
  uint ob = base + (TYPE == 2 ? 16u : 12u);
  if (gi == 0 && gs[2]) {
    MaxTo(ob + 0, gs[0]);
    MaxTo(ob + 1, gs[1]);
    MaxTo(ob + 2, gs[2]);
    MaxTo(ob + 3, gs[3]);
  }
#if TYPE == 1
  if (gi == 1 && gs[2]) {  // R97: the changed tiles' angles
    float vx0 = float(0xffffffffu - gs[0]), vy0 = float(0xffffffffu - gs[1]);
    AngOut(base + 24u, vx0, vy0, float(gs[2]), float(gs[3]));
  }
#endif
#endif
#endif
}
)";
// cs[0..3]: accumulation type 1 first run, type 1, type 2 first run, type 2; cs[4] scan start; cs[5 / 6] scan end
// of a type 1 / 2 run; cs[7] E from DCS's bytes after the tone-map draw (t0 = its target).
constexpr int kCsN = 15;  // 8/9: sampled class 1/2 counts; 10/11: a late helmet's run, first of the view without E / later;
                          // 12..14: kVeilHlsl's modes 0..2
// Scene overlays: MODE 0 keeps kGrid x kGrid tiles of 8 x 8 texels, spread evenly over the view, before an element is
// drawn; MODE 1 counts, after it, the tiles it tinted: (almost) every texel changed, and one k and one colour explain the
// change, after = k * before + b, with k clearly below 1 and above 0. Lines and characters change a part of a tile, light
// added to the scene has k = 1, an opaque picture k = 0 or no common k. MODE 2: a tint drawn over symbols already in acc
// dims them by the same k.
const char kVeilHlsl[] = R"(
cbuffer V : register(b0) { uint4 box; uint4 slot; uint4 winBox; };
Texture2D<float4> hdr : register(t0);
Texture2D<float4> pre : register(t1);
#if MODE == 0
RWTexture2D<float4> keep : register(u0);
#elif MODE == 1
RWBuffer<uint> st : register(u1);
#else
RWTexture2D<float4> acc : register(u0);
#endif
#if MODE != 2
uint2 Src(uint2 g, uint2 t) {  // the view texel of tile g's texel t
  uint2 room = uint2(max(box.z, 8u), max(box.w, 8u)) - 8u;
  return box.xy + min(g * room / 31u + t, box.zw - 1u);
}
#endif
#if MODE != 0
groupshared float4 a4[64], b4[64];
// after = k * before + b over the group's texels. ok: k is known from the scene's own contrast, else the plain ratio.
float Fit(uint n, out float err, out bool sure) {
  float3 ma = 0, mb = 0;
  uint i;
  for (i = 0; i < 64; ++i) ma += a4[i].rgb * a4[i].w, mb += b4[i].rgb * a4[i].w;
  ma /= max(n, 1u), mb /= max(n, 1u);
  float va = 0, cab = 0, vb = 0, ea = 0;
  for (i = 0; i < 64; ++i) {
    float3 x = (a4[i].rgb - ma) * a4[i].w, y = (b4[i].rgb - mb) * a4[i].w;
    va += dot(x, x), cab += dot(x, y), vb += dot(y, y), ea += dot(a4[i].rgb, a4[i].rgb) * a4[i].w;
  }
  sure = va > 1e-4 * ea;
  float k = sure ? cab / va : dot(mb, float3(1, 1, 1)) / max(dot(ma, float3(1, 1, 1)), 1e-6);
  float r = sure ? max(vb - k * cab, 0) : vb;
  err = r / max(k * k * ea, 1e-12);
  return k;
}
#endif
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 grp : SV_GroupID, uint gi : SV_GroupIndex) {
#if MODE == 0
  keep[id.xy] = hdr.Load(int3(Src(grp.xy, id.xy & 7u), 0));
#elif MODE == 1
  float4 a = pre.Load(int3(id.xy, 0)), b = hdr.Load(int3(Src(grp.xy, id.xy & 7u), 0));
  // w: the texel tells something (a black one stays black under a dark glass)
  bool lit = dot(a.rgb, float3(1, 1, 1)) > 1e-4;
  a4[gi] = float4(a.rgb, lit ? 1 : 0);
  b4[gi] = float4(b.rgb, any(asuint(a.rgb) != asuint(b.rgb)) ? 1 : 0);
  GroupMemoryBarrierWithGroupSync();
  if (gi == 0) {
    uint n = 0, ch = 0, any_ = 0;
    bool tint = false;
    for (uint i = 0; i < 64; ++i) n += a4[i].w > 0, ch += a4[i].w > 0 && b4[i].w > 0, any_ += b4[i].w > 0;
    if (n >= 32 && ch * 16 >= n * 15) {
      float err;
      bool sure;
      float k = Fit(n, err, sure);
      if (k > 0.02 && k < 0.985 && err < 4e-4) {
        InterlockedAdd(st[slot.x], 1u);
        InterlockedOr(st[slot.x + 1], 1u << grp.x);
        tint = true;
      }
    }
    if (any_ && !tint) InterlockedAdd(st[slot.x + 2], 1u);
  }
#else
  bool in_ = id.x < winBox.z && id.y < winBox.w;
  float4 a = in_ ? pre.Load(int3(id.xy, 0)) : 0, b = in_ ? hdr.Load(int3(winBox.xy + id.xy, 0)) : 0;
  a4[gi] = float4(a.rgb, in_ ? 1 : 0);
  b4[gi] = float4(b.rgb, 0);
  GroupMemoryBarrierWithGroupSync();
  if (in_) {
    uint n = 0;
    for (uint i = 0; i < 64; ++i) n += a4[i].w > 0;
    float err;
    bool sure;
    float k = saturate(Fit(n, err, sure));
    float4 v = acc[id.xy];
    if (any(v.rgb != 0)) acc[id.xy] = float4(v.rgb * k, v.a);
  }
#endif
}
)";
std::vector<uint8_t> g_blob[kCsN];

bool CompileRange(pD3DCompile compile, std::string& err, int begin, int end) {
  const char* mode[kCsN] = {"0", "0", "0", "0", "1", "2", "2", "3", "4", "4", "5", "5", "0", "1", "2"};
  const char* type[kCsN] = {"1", "1", "2", "2", "1", "1", "2", "1", "1", "2", "2", "2", "0", "0", "0"};
  const char* init[kCsN] = {"1", "0", "1", "0", "0", "0", "0", "0", "0", "0", "1", "0", "0", "0", "0"};
  for (int i = begin; i < end; ++i) {
    const D3D_SHADER_MACRO defs[] = {{"MODE", mode[i]}, {"TYPE", type[i]}, {"INIT", init[i]}, {nullptr, nullptr}};
    ID3DBlob* code = nullptr;
    ID3DBlob* e = nullptr;
    const bool veil = i >= 12;
    const HRESULT hr = compile(veil ? kVeilHlsl : kCsHlsl, veil ? sizeof(kVeilHlsl) - 1 : sizeof(kCsHlsl) - 1, "symbology",
                               defs, nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &e);
    if (FAILED(hr) || !code) {
      err = e ? std::string(static_cast<const char*>(e->GetBufferPointer()), e->GetBufferSize())
              : std::string("D3DCompile failed (symbology)");
      if (e) e->Release();
      if (code) code->Release();
      return false;
    }
    const uint8_t* b = static_cast<const uint8_t*>(code->GetBufferPointer());
    g_blob[i].assign(b, b + code->GetBufferSize());
    code->Release();
    if (e) e->Release();
  }
  return true;
}

// ---------------------------------------------------------------------------
// Keep diagnostic compilation off the render thread and out of normal startup.
// Compile() keeps d3dcompiler loaded. These two blobs are published by the
// release of g_helmetFlags, and are immutable after that.
bool CompileCs(pD3DCompile compile, std::string& err) {
  return CompileRange(compile, err, 0, 8) && CompileRange(compile, err, 10, kCsN);
}
bool PrepareSamples() {
  static const bool ready = [] {
    HMODULE m = GetModuleHandleW(L"d3dcompiler_47.dll");
    auto compile = m ? reinterpret_cast<pD3DCompile>(GetProcAddress(m, "D3DCompile")) : nullptr;
    std::string error;
    if (compile && CompileRange(compile, error, 8, 10)) return true;
    Log("helmet samples unavailable: %s", error.c_str());
    return false;
  }();
  return ready;
}

// Base objects (made with cockpit_mask.h's EnsureBase: the config thread at the install, or the first capture)
// ---------------------------------------------------------------------------
constexpr UINT kCbBytes = 128;  // the compute constants P (8 x 16 bytes; R97: + the FOV and the rotation)
struct Base {
  ID3D11Texture2D* veil = nullptr;  // scene overlays: the sampled tiles before an element (kVeilHlsl)
  ID3D11ShaderResourceView* veilSrv = nullptr;
  ID3D11UnorderedAccessView* veilUav = nullptr;
  ID3D11Buffer* veilCb = nullptr;
  ID3D11Texture2D* diag = nullptr;
  ID3D11ShaderResourceView* diagSrv = nullptr;
  uint32_t diagW = 0, diagH = 0;
  ID3D11ComputeShader* cs[kCsN] = {};
  ID3D11Buffer* cb[kViews] = {};    // the views' compute constants (P above)
  ID3D11Buffer* psCb[kViews] = {};  // the views' pixel-shader constants (color_pass.h's cbQvSym)
  uint32_t cbLast[kViews][32] = {}, psLast[kViews][16] = {};  // R97: what each holds (written only when it changes)
  bool cbValid[kViews] = {}, psValid[kViews] = {};
  ID3D11Buffer* stat = nullptr;     // kViews * kStatU words
  ID3D11UnorderedAccessView* statUav = nullptr;
  ID3D11Buffer* stage[kRing] = {};
  ID3D11Query* dj[kRing] = {};
  ID3D11Query* ts[kRing][kTsOps][2] = {};
  bool ok = false;
};
Base g_b;
bool g_ringOpen = false;    // this frame's ring entry's disjoint query began
int g_tsOps = 0;            // timestamped operations this frame

void ReleaseQueriesB() {
  for (int r = 0; r < kRing; ++r) {
    RelP(g_b.dj[r]);
    for (auto& t : g_b.ts[r]) RelP(t[0]), RelP(t[1]);
  }
  // R115: a disjoint query begun before an uninstall (TsBegin, no FrameEnd yet) is gone: the next timed frame begins
  // a new one (not an End of a query never begun).
  g_ringOpen = false;
  g_tsOps = 0;
}
void MakeQueriesB(ID3D11Device* dev) {
  D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, qt{D3D11_QUERY_TIMESTAMP, 0};
  for (int r = 0; r < kRing; ++r) {
    dev->CreateQuery(&qd, &g_b.dj[r]);
    for (auto& t : g_b.ts[r])
      for (auto*& q : t)
        if (FAILED(dev->CreateQuery(&qt, &q)) || !q) RelP(g_b.dj[r]);  // refused: this set is never timed (TsBegin asks for dj)
  }
}
void ReleaseBase() {
  RelP(g_b.veilSrv);
  RelP(g_b.veilUav);
  RelP(g_b.veil);
  RelP(g_b.veilCb);
  RelP(g_b.diagSrv);
  RelP(g_b.diag);
  for (auto*& c : g_b.cs) RelP(c);
  for (auto*& b : g_b.cb) RelP(b);
  for (auto*& b : g_b.psCb) RelP(b);
  RelP(g_b.statUav);
  RelP(g_b.stat);
  for (auto*& s : g_b.stage) RelP(s);
  ReleaseQueriesB();
  g_b = Base{};
}
bool MakeBase(ID3D11Device* dev) {
  ReleaseBase();
  for (int i = 0; i < kCsN; ++i)  // (8 / 9: only for the diagnostic samples, DiagSnapshot)
    if (i == 8 || i == 9) continue;
    else if (g_blob[i].empty() || FAILED(dev->CreateComputeShader(g_blob[i].data(), g_blob[i].size(), nullptr, &g_b.cs[i])))
      return false;
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = kCbBytes;  // R97: 128 (the FOV tangents and the rotation added)
  bd.Usage = D3D11_USAGE_DEFAULT;
  bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  D3D11_BUFFER_DESC pd = bd;
  pd.ByteWidth = 64;
  for (int v = 0; v < kViews; ++v)
    if (FAILED(dev->CreateBuffer(&bd, nullptr, &g_b.cb[v])) || FAILED(dev->CreateBuffer(&pd, nullptr, &g_b.psCb[v])))
      return false;
  D3D11_TEXTURE2D_DESC vt{};
  vt.Width = vt.Height = 256;
  vt.MipLevels = vt.ArraySize = vt.SampleDesc.Count = 1;
  vt.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
  vt.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
  D3D11_BUFFER_DESC vc = bd;
  vc.ByteWidth = 48;
  if (FAILED(dev->CreateTexture2D(&vt, nullptr, &g_b.veil)) || FAILED(dev->CreateShaderResourceView(g_b.veil, nullptr, &g_b.veilSrv)) ||
      FAILED(dev->CreateUnorderedAccessView(g_b.veil, nullptr, &g_b.veilUav)) || FAILED(dev->CreateBuffer(&vc, nullptr, &g_b.veilCb)))
    return false;
  D3D11_BUFFER_DESC sd{};
  sd.ByteWidth = kStatAll * 4;
  sd.Usage = D3D11_USAGE_DEFAULT;
  sd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
  ud.Format = DXGI_FORMAT_R32_UINT;
  ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
  ud.Buffer.NumElements = kStatAll;
  if (FAILED(dev->CreateBuffer(&sd, nullptr, &g_b.stat)) || FAILED(dev->CreateUnorderedAccessView(g_b.stat, &ud, &g_b.statUav)))
    return false;
  D3D11_BUFFER_DESC rd = sd;
  rd.Usage = D3D11_USAGE_STAGING;
  rd.BindFlags = 0;
  rd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  for (auto*& s : g_b.stage)
    if (FAILED(dev->CreateBuffer(&rd, nullptr, &s))) return false;
  MakeQueriesB(dev);
  g_b.ok = true;
  return true;
}
