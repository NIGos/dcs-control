// The compute shaders of the cone and the grid, the grid's cells, their compilation, the depth formats
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Compute shader
// ---------------------------------------------------------------------------

const char kShader[] = R"(
cbuffer FdParams : register(b0) {
  float2 gGaze; float2 gVpOrg; float2 gVpSize; int2 gTex;
  int gSlice; int gStride; int gHalf; int gG;
};
cbuffer cPerView : register(b1) {
  float4x4 gLocal, gLocalInv;
  float4x4 gView, gViewInv;
  float4x4 gProj, gProjInv;
};
#if FD_MS && FD_ARRAY
Texture2DMSArray<float> gDepth : register(t0);
Texture2DMSArray<uint2> gStencil : register(t1);
#elif FD_MS
Texture2DMS<float> gDepth : register(t0);
Texture2DMS<uint2> gStencil : register(t1);
#elif FD_ARRAY
Texture2DArray<float> gDepth : register(t0);
Texture2DArray<uint2> gStencil : register(t1);
#else
Texture2D<float> gDepth : register(t0);
Texture2D<uint2> gStencil : register(t1);
#endif
RWBuffer<float> gOut : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  float p23 = gProj[2][3];
  float ndcx = gGaze.x * gProj[0][0] + gGaze.y * gProj[1][0] + gProj[2][0] / p23;
  float ndcy = gGaze.x * gProj[0][1] + gGaze.y * gProj[1][1] + gProj[2][1] / p23;
  float cxf = gVpOrg.x + (ndcx * 0.5 + 0.5) * gVpSize.x;
  float cyf = gVpOrg.y + (0.5 - 0.5 * ndcy) * gVpSize.y;
  cxf = clamp(cxf, -100000.0, 100000.0);
  cyf = clamp(cyf, -100000.0, 100000.0);
  int2 c = int2(floor(cxf), floor(cyf));
  if (id.x == 0 && id.y == 0) {
    [unroll] for (int r = 0; r < 4; ++r) [unroll] for (int k = 0; k < 4; ++k) gOut[r * 4 + k] = gProj[r][k];
    gOut[16] = (float)c.x; gOut[17] = (float)c.y; gOut[18] = cxf; gOut[19] = cyf;
    gOut[20] = gViewInv[0][0]; gOut[21] = gViewInv[0][1]; gOut[22] = gViewInv[0][2];
    gOut[23] = gViewInv[3][0]; gOut[24] = gViewInv[3][1]; gOut[25] = gViewInv[3][2];
    gOut[26] = 1.0;
  }
  if ((int)id.x >= gG || (int)id.y >= gG) return;
  int2 p = c + (int2(id.xy) - gHalf) * gStride;
  int2 lo = int2(max(0, (int)floor(gVpOrg.x)), max(0, (int)floor(gVpOrg.y)));
  int2 hi = min(gTex, int2(floor(gVpOrg + gVpSize)));
  float d = -1.0;
  uint st = 0;  // no stencil view bound: reads 0
  if (all(p >= lo) && all(p < hi)) {
#if FD_MS && FD_ARRAY
    d = gDepth.Load(int3(p, gSlice), 0);
    st = gStencil.Load(int3(p, gSlice), 0).g;
#elif FD_MS
    d = gDepth.Load(p, 0);
    st = gStencil.Load(p, 0).g;
#elif FD_ARRAY
    d = gDepth.Load(int4(p, gSlice, 0));
    st = gStencil.Load(int4(p, gSlice, 0)).g;
#else
    d = gDepth.Load(int3(p, 0));
    st = gStencil.Load(int3(p, 0)).g;
#endif
  }
  gOut[32 + id.y * gG + id.x] = d;
  gOut[32 + gG * gG + id.y * gG + id.x] = (float)st;
}
)";

struct Params {
  float gaze[2], vpOrg[2], vpSize[2];
  int32_t tex[2];
  int32_t slice, stride, half, G;
};
static_assert(sizeof(Params) == 48, "FdParams layout");

// The grid reduction: one 16 x 16 group per cell; each thread walks its
// share of the cell's texels (the cell bounds split the viewport evenly),
// converts depth to distance along the ray with gProj as the CPU does for
// the cone (sky and anything at or past the far limit = 20 km), then the
// group reduces min, sum of logs, near count, sample count, water count.
// Output (raw words): nearest[1024], typical[1024], packed[1024] (bits 0-7
// near share 0..255, bit 8 water in the cell, bit 9 has samples), then gProj
// (16 floats) at word 3072.
const char kGridShader[] = R"(
cbuffer GridParams : register(b0) {
  float2 gVpOrg; float2 gVpSize; int2 gTex; float gMinD; float gMaxD;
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
RWByteAddressBuffer gOut : register(u0);
groupshared float sMin[256];
groupshared float sLog[256];
groupshared uint sNear[256];
groupshared uint sN[256];
groupshared uint sW[256];
[numthreads(16, 16, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID, uint gi : SV_GroupIndex) {
  float p22 = gProj[2][2], p23 = gProj[2][3], p32 = gProj[3][2], p33 = gProj[3][3];
  float ox = gProj[2][0] / p23, oy = gProj[2][1] / p23;
  float d1 = ((1.0 - p33) / p23 * p22 + p32);
  float d2 = ((1000.0 - p33) / p23 * p22 + p32) / 1000.0;
  bool rev = d1 > d2;
  float lim = p22 / p23;
  int x0 = max(0, (int)floor(gVpOrg.x + gid.x * gVpSize.x / 32.0));
  int x1 = min(gTex.x, (int)floor(gVpOrg.x + (gid.x + 1) * gVpSize.x / 32.0));
  int y0 = max(0, (int)floor(gVpOrg.y + gid.y * gVpSize.y / 32.0));
  int y1 = min(gTex.y, (int)floor(gVpOrg.y + (gid.y + 1) * gVpSize.y / 32.0));
  float mn = 1e30, sl = 0;
  uint nn = 0, n = 0, nw = 0;
  float dscale = gMaxD - gMinD;
  for (int y = y0 + (int)tid.y; y < y1; y += 16) {
    for (int x = x0 + (int)tid.x; x < x1; x += 16) {
      int2 p = int2(x, y);
      float d = LOADD(p);
      uint st = LOADS(p);
      float dn = dscale != 0 ? (d - gMinD) / dscale : d;
      float r = 20000.0;
      bool sky = rev ? dn <= lim + 1e-9 : dn >= lim - 1e-9;
      if (!sky) {
        float z = (p32 - dn * p33) / (dn * p23 - p22);
        float w = z * p23 + p33;
        if (w > 0) {
          float nx = ((x + 0.5 - gVpOrg.x) / gVpSize.x) * 2.0 - 1.0;
          float ny = 1.0 - ((y + 0.5 - gVpOrg.y) / gVpSize.y) * 2.0;
          float tx = (nx - ox) / gProj[0][0], ty = (ny - oy) / gProj[1][1];
          r = min(w * sqrt(1.0 + tx * tx + ty * ty), 20000.0);
        }
      }
      mn = min(mn, r);
      sl += log(max(r, 0.01));
      nn += r < 1.5 ? 1u : 0u;
      n += 1u;
      uint t = (st >> 3) & 7u;
      nw += (t == 2u || t == 6u) ? 1u : 0u;
    }
  }
  sMin[gi] = mn; sLog[gi] = sl; sNear[gi] = nn; sN[gi] = n; sW[gi] = nw;
  GroupMemoryBarrierWithGroupSync();
  [unroll] for (uint k = 128; k > 0; k >>= 1) {
    if (gi < k) {
      sMin[gi] = min(sMin[gi], sMin[gi + k]);
      sLog[gi] += sLog[gi + k];
      sNear[gi] += sNear[gi + k];
      sN[gi] += sN[gi + k];
      sW[gi] += sW[gi + k];
    }
    GroupMemoryBarrierWithGroupSync();
  }
  if (gi == 0) {
    uint c = gid.y * 32 + gid.x;
    uint cnt = sN[0];
    float nearest = cnt ? sMin[0] : 0.0;
    float typical = cnt ? exp(sLog[0] / cnt) : 0.0;
    uint share = cnt ? (uint)floor(255.0 * sNear[0] / cnt + 0.5) : 0u;
    gOut.Store(c * 4, asuint(nearest));
    gOut.Store((1024 + c) * 4, asuint(typical));
    gOut.Store((2048 + c) * 4, share | (sW[0] ? 256u : 0u) | (cnt ? 512u : 0u));
    if (c == 0) {
      [unroll] for (int r = 0; r < 4; ++r) [unroll] for (int q = 0; q < 4; ++q) gOut.Store((3072 + r * 4 + q) * 4, asuint(gProj[r][q]));
    }
  }
}
)";
constexpr int kGridWords = 3 * kGridN * kGridN + 16;

struct GridParams {
  float vpOrg[2], vpSize[2];
  int32_t tex[2];
  float minD, maxD;
};
static_assert(sizeof(GridParams) == 32, "GridParams layout");

// The published grid from the shader's words (pure; tests use it too).
DepthGrid BuildGrid(const uint32_t* words, int64_t displayTime, uint32_t view, bool afterWater) {
  DepthGrid g{};
  g.displayTime = displayTime;
  g.view = view;
  g.w = g.h = kGridN;
  float P[16];
  memcpy(P, words + 3 * kGridN * kGridN, sizeof(P));
  const Proj pr = ParseProj(P);
  bool water = false, any = false;
  for (int c = 0; c < kGridN * kGridN; ++c) {
    memcpy(&g.nearestM[c], words + c, 4);
    memcpy(&g.typicalM[c], words + kGridN * kGridN + c, 4);
    const uint32_t pk = words[2 * kGridN * kGridN + c];
    g.nearShare[c] = static_cast<uint8_t>(pk & 255);
    water |= (pk & 256) != 0;
    any |= (pk & 512) != 0;
  }
  if (pr.ok) {
    double f[4];
    DcsFov(pr, f);
    for (int k = 0; k < 4; ++k) g.fovTan[k] = static_cast<float>(f[k]);
  }
  g.flags = (pr.ok && any ? kDepthValid : 0) | (pr.ok && pr.reverse ? kDepthReverseZ : 0) | (water ? kDepthWater : 0) |
            (afterWater ? kDepthWaterPass : 0);
  return g;
}

std::vector<uint8_t> g_blob[4];  // variant = ms * 2 + array
std::vector<uint8_t> g_gridBlob[4];
std::atomic<bool> g_blobsReady{false};
std::string g_compileError;
// C5: a failed compile is latched for the session (the source is fixed: retrying each second only loaded
// d3dcompiler_47 again); Install reports it once as the part's status.
std::atomic<bool> g_compileFailed{false};

bool CompileShadersOnce();
bool CompileShaders() {
  if (g_blobsReady.load()) return true;
  if (g_compileFailed.load()) return false;
  if (CompileShadersOnce()) return true;
  g_compileFailed = true;
  return false;
}
bool CompileShadersOnce() {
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
  for (int v = 0; v < 4; ++v) {
    const D3D_SHADER_MACRO defs[] = {{"FD_MS", (v & 2) ? "1" : "0"}, {"FD_ARRAY", (v & 1) ? "1" : "0"}, {nullptr, nullptr}};
    ID3DBlob* code = nullptr;
    ID3DBlob* err = nullptr;
    const HRESULT hr = compile(kShader, sizeof(kShader) - 1, "fixation_depth", defs, nullptr, "main", "cs_5_0",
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
    code = err = nullptr;
    const HRESULT hg = compile(kGridShader, sizeof(kGridShader) - 1, "depth_grid", defs, nullptr, "main", "cs_5_0",
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hg) || !code) {
      g_compileError = err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize())
                           : std::string("D3DCompile (grid) failed");
      if (err) err->Release();
      if (code) code->Release();
      return false;
    }
    b = static_cast<const uint8_t*>(code->GetBufferPointer());
    g_gridBlob[v].assign(b, b + code->GetBufferSize());
    code->Release();
    if (err) err->Release();
  }
  g_blobsReady = true;
  return true;
}

// SRV format of the stencil plane (UNKNOWN: none).
DXGI_FORMAT StencilSrvFormat(DXGI_FORMAT tex) {
  switch (tex) {
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_X24_TYPELESS_G8_UINT;
    default: return DXGI_FORMAT_UNKNOWN;
  }
}

// SRV format for a typeless depth texture (UNKNOWN: not sampleable).
DXGI_FORMAT SrvFormat(DXGI_FORMAT tex) {
  switch (tex) {
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
    default: return DXGI_FORMAT_UNKNOWN;
  }
}
