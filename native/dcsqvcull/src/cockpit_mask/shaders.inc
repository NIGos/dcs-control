// The mask, depth and motion compute shaders and their compilation
// Part of cockpit_mask.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// The shader
// ---------------------------------------------------------------------------

// One thread per mask texel. gFlags bit 0: test the stencil composition (a stencil SRV is bound), bit 1: test the
// near depth (cPerView bound as b1). The depth is undone from the viewport's MinDepth/MaxDepth first; distances are
// the clip w (forward distance) as ForwardDist computes it on the CPU.
const char kShader[] = R"(
cbuffer MaskParams : register(b0) {
  int2 gSrcOrg; int2 gSrcEnd; int2 gDstOrg; int2 gDstSize;
  int gDiv; int gApron; uint gFlags; float gNearM;
  float gMinD; float gMaxD; float2 gPad;
};
cbuffer cPerView : register(b1) {
  float4x4 gLocal, gLocalInv;
  float4x4 gView, gViewInv;
  float4x4 gProj, gProjInv;
};
#if FD_MS && FD_ARRAY
Texture2DMSArray<float> gDepth : register(t0);
Texture2DMSArray<uint2> gStencil : register(t1);
#define LOADD(p) gDepth.Load(int3(p, 0), 0)
#define LOADS(p) gStencil.Load(int3(p, 0), 0).g
#elif FD_MS
Texture2DMS<float> gDepth : register(t0);
Texture2DMS<uint2> gStencil : register(t1);
#define LOADD(p) gDepth.Load(p, 0)
#define LOADS(p) gStencil.Load(p, 0).g
#elif FD_ARRAY
Texture2DArray<float> gDepth : register(t0);
Texture2DArray<uint2> gStencil : register(t1);
#define LOADD(p) gDepth.Load(int4(p, 0, 0))
#define LOADS(p) gStencil.Load(int4(p, 0, 0)).g
#else
Texture2D<float> gDepth : register(t0);
Texture2D<uint2> gStencil : register(t1);
#define LOADD(p) gDepth.Load(int3(p, 0))
#define LOADS(p) gStencil.Load(int3(p, 0)).g
#endif
RWTexture2D<unorm float> gOut : register(u0);
#if FD_DEPTH
RWTexture2D<float2> gDepthOut : register(u1);
#endif
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (id.x >= (uint)gDstSize.x || id.y >= (uint)gDstSize.y) return;
  int2 lo = max(gSrcOrg + int2(id.xy) * gDiv - gApron, gSrcOrg);
  int2 hi = min(gSrcOrg + (int2(id.xy) + 1) * gDiv + gApron, gSrcEnd);
  float p22 = gProj[2][2], p23 = gProj[2][3], p32 = gProj[3][2], p33 = gProj[3][3];
  float dscale = gMaxD - gMinD;
#if FD_DEPTH
  // R69: the whole block (no early exit): the nearest cockpit distance and the farthest distance (65504 = sky).
  const float kSky = 65504.0;
  float nearC = kSky, farW = 0.0;
  bool anyC = false;
  [loop] for (int y = lo.y; y < hi.y; ++y) {
    [loop] for (int x = lo.x; x < hi.x; ++x) {
      int2 p = int2(x, y);
      bool ck = false;
      if (gFlags & 1u) {
        uint st = LOADS(p);
        ck = (st & 0x38u) == 0x28u;
      }
      float d = LOADD(p);
      float dn = dscale != 0 ? (d - gMinD) / dscale : d;
      float den = dn * p23 - p22;
      float w = kSky;
      if (abs(den) > 1e-30) {
        float z = (p32 - dn * p33) / den;
        float ww = z * p23 + p33;
        if (ww > 0 && ww < kSky) w = ww;
      }
      if ((gFlags & 2u) && w < gNearM) ck = true;
      if (ck) {
        anyC = true;
        nearC = min(nearC, w);
      }
      farW = max(farW, w);
    }
  }
  gOut[gDstOrg + int2(id.xy)] = anyC ? 1.0 : 0.0;
  gDepthOut[gDstOrg + int2(id.xy)] = float2(anyC ? nearC : 0.0, farW);
#else
  bool hit = false;
  [loop] for (int y = lo.y; y < hi.y && !hit; ++y) {
    [loop] for (int x = lo.x; x < hi.x && !hit; ++x) {
      int2 p = int2(x, y);
      if (gFlags & 1u) {
        uint st = LOADS(p);
        if ((st & 0x38u) == 0x28u) hit = true;
      }
      if (!hit && (gFlags & 2u)) {
        float d = LOADD(p);
        float dn = dscale != 0 ? (d - gMinD) / dscale : d;
        float den = dn * p23 - p22;
        if (abs(den) > 1e-30) {
          float z = (p32 - dn * p33) / den;
          float w = z * p23 + p33;
          if (w > 0 && w < gNearM) hit = true;
        }
      }
    }
  }
  gOut[gDstOrg + int2(id.xy)] = hit ? 1.0 : 0.0;
#endif
}
)";

// R70: the motion copy. One thread per render texel of the view's viewport: DCS's MV (t2, .xy) into the MV atlas (u0,
// R16G16_FLOAT) and, with gFlags bit 2, the class byte into the class atlas (u1, R8_UINT): bits 0-2 the stencil
// composition (bit 0 of gFlags: a stencil SRV is bound; else 7), bit 7 sky (the depth is at infinity: from gProj with
// gFlags bit 1, else depth == 0, DCS's reverse-Z). The same MaskParams: gSrcOrg / gSrcEnd the viewport (clipped to the
// texture), gDstOrg / gDstSize the rect. Revision 4: with gFlags bit 3 (and bit 1: gProj bound) the view's linear depth
// (the clip w in metres, as the mask's ForwardDist; 65504 for the sky, beyond, or outside the texture) into the depth
// plane (u2, R16_FLOAT) on the same rect: MV, class and depth of a texel come from the same source texel.
const char kMotionShader[] = R"(
cbuffer MaskParams : register(b0) {
  int2 gSrcOrg; int2 gSrcEnd; int2 gDstOrg; int2 gDstSize;
  int gDiv; int gApron; uint gFlags; float gNearM;
  float gMinD; float gMaxD; float2 gPad;
};
cbuffer cPerView : register(b1) {
  float4x4 gLocal, gLocalInv;
  float4x4 gView, gViewInv;
  float4x4 gProj, gProjInv;
};
#if FD_MS && FD_ARRAY
Texture2DMSArray<float> gDepth : register(t0);
Texture2DMSArray<uint2> gStencil : register(t1);
#define LOADD(p) gDepth.Load(int3(p, 0), 0)
#define LOADS(p) gStencil.Load(int3(p, 0), 0).g
#elif FD_MS
Texture2DMS<float> gDepth : register(t0);
Texture2DMS<uint2> gStencil : register(t1);
#define LOADD(p) gDepth.Load(p, 0)
#define LOADS(p) gStencil.Load(p, 0).g
#elif FD_ARRAY
Texture2DArray<float> gDepth : register(t0);
Texture2DArray<uint2> gStencil : register(t1);
#define LOADD(p) gDepth.Load(int4(p, 0, 0))
#define LOADS(p) gStencil.Load(int4(p, 0, 0)).g
#else
Texture2D<float> gDepth : register(t0);
Texture2D<uint2> gStencil : register(t1);
#define LOADD(p) gDepth.Load(int3(p, 0))
#define LOADS(p) gStencil.Load(int3(p, 0)).g
#endif
Texture2D<float4> gMv : register(t2);
RWTexture2D<float2> gOutMv : register(u0);
RWTexture2D<uint> gOutClass : register(u1);
RWTexture2D<float> gOutPlane : register(u2);  // revision 4: the depth plane (bound only with gFlags bit 3)
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (id.x >= (uint)gDstSize.x || id.y >= (uint)gDstSize.y) return;
  int2 p = gSrcOrg + int2(id.xy);
  bool inside = p.x < gSrcEnd.x && p.y < gSrcEnd.y;
  float2 mv = inside ? gMv.Load(int3(p, 0)).xy : float2(0, 0);
  gOutMv[gDstOrg + int2(id.xy)] = mv;
  if (gFlags & 12u) {
    // The texel's distance once, for the class's sky bit and the depth plane.
    float w = 65504.0;
    bool sky = true;
    if (inside) {
      float d = LOADD(p);
      float dscale = gMaxD - gMinD;
      float dn = dscale != 0 ? (d - gMinD) / dscale : d;
      if (gFlags & 2u) {  // R70 live: DCS's sky is a far dome, not depth 0: sky = no finite distance below 65504 m
        float den = dn * gProj[2][3] - gProj[2][2];
        if (abs(den) > 1e-30) {
          float z = (gProj[3][2] - dn * gProj[3][3]) / den;
          float ww = z * gProj[2][3] + gProj[3][3];
          if (ww > 0 && ww < 65504.0) {
            w = ww;
            sky = false;
          }
        }
      } else {
        sky = dn == 0;
      }
    }
    if (gFlags & 4u) {
      uint cls = 7u;
      if (inside) {
        if (gFlags & 1u) cls = (LOADS(p) >> 3) & 7u;
        if (sky) cls |= 0x80u;
      }
      gOutClass[gDstOrg + int2(id.xy)] = cls;
    }
    if (gFlags & 8u) gOutPlane[gDstOrg + int2(id.xy)] = w;
  }
}
)";
std::vector<uint8_t> g_mblob[4];  // R70: variant = ms * 2 + array

struct MaskParams {
  int32_t srcOrg[2], srcEnd[2], dstOrg[2], dstSize[2];
  int32_t div, apron;
  uint32_t flags;
  float nearM, minD, maxD, pad[2];
};
static_assert(sizeof(MaskParams) == 64, "MaskParams layout");

std::vector<uint8_t> g_blob[8];  // variant = depth * 4 + ms * 2 + array (R69: 4-7 also write the depth, u1)
std::atomic<bool> g_blobsReady{false};
std::string g_compileError;

bool Compile() {
  if (g_blobsReady.load()) return true;
  wchar_t sys[MAX_PATH];
  const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
  if (!n || n >= MAX_PATH) return false;
  HMODULE m = LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str());
  if (!m) {
    g_compileError = "d3dcompiler_47.dll not loadable";
    return false;
  }
  auto compile = reinterpret_cast<pD3DCompile>(GetProcAddress(m, "D3DCompile"));
  if (!compile) {
    g_compileError = "D3DCompile not exported";
    return false;
  }
  for (int v = 0; v < 8; ++v) {
    const D3D_SHADER_MACRO defs[] = {{"FD_MS", (v & 2) ? "1" : "0"}, {"FD_ARRAY", (v & 1) ? "1" : "0"},
                                     {"FD_DEPTH", (v & 4) ? "1" : "0"}, {nullptr, nullptr}};
    ID3DBlob* code = nullptr;
    ID3DBlob* err = nullptr;
    const HRESULT hr = compile(kShader, sizeof(kShader) - 1, "cockpit_mask", defs, nullptr, "main", "cs_5_0",
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr) || !code) {
      g_compileError = err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize())
                           : std::string("D3DCompile failed");
      if (err) err->Release();
      if (code) code->Release();
      return false;
    }
    const uint8_t* b = static_cast<const uint8_t*>(code->GetBufferPointer());
    g_blob[v].assign(b, b + code->GetBufferSize());
    code->Release();
    if (err) err->Release();
  }
  for (int v = 0; v < 4; ++v) {  // R70: the motion copy
    const D3D_SHADER_MACRO defs[] = {{"FD_MS", (v & 2) ? "1" : "0"}, {"FD_ARRAY", (v & 1) ? "1" : "0"}, {nullptr, nullptr}};
    ID3DBlob* code = nullptr;
    ID3DBlob* err = nullptr;
    const HRESULT hr = compile(kMotionShader, sizeof(kMotionShader) - 1, "cockpit_motion", defs, nullptr, "main", "cs_5_0",
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr) || !code) {
      g_compileError = err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize())
                           : std::string("D3DCompile failed (motion)");
      if (err) err->Release();
      if (code) code->Release();
      return false;
    }
    const uint8_t* b = static_cast<const uint8_t*>(code->GetBufferPointer());
    g_mblob[v].assign(b, b + code->GetBufferSize());
    code->Release();
    if (err) err->Release();
  }
  if (!sym::CompileCs(compile, g_compileError)) return false;  // R95
  g_blobsReady = true;
  return true;
}
