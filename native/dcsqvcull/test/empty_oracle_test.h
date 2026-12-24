// Empty indirect draws (rt-audit 2026-12-05 lever L2, step 1): the conservative empty-bucket proof (empty_oracle.h) and
// its read-only live check (empty_live.h, [RtMeasure] EmptyOracle).
// - DCS's own Parse kernels (both variants, shader_source_test.h says where from: the file whose key is
//   metashaders/terrain/compute/computemanager.fx with INSTANCER50 / INSTANCER52; SKIP when absent) on WARP over random
//   scenes (perspective and ortho cameras, instances on LOD boundaries, spheres straddling frustum planes): every
//   bucket the kernel writes and every parent type it appends is "possible" for the oracle (0 false empty).
// - The live path end to end on WARP: the observer and the draw hook capture a chain run by DCS's kernel, the worker
//   identifies the layout by output, proves the empty buckets, checks the counts; keys off = nothing installed.
#pragma once
#include <filesystem>
#include "../tools/empty_items/count.h"

namespace eotest {
using namespace eoracle;

// E9: a stand-in for MetaMaterial_Instancer2::render that issues draws [g_fiLo, g_fiHi) of the test chain.
static ID3D11DeviceContext* g_fiCtx = nullptr;
static ID3D11Device* g_fiDev = nullptr;
static ID3D11Buffer* g_fiArgs = nullptr;
static UINT g_fiLo = 0, g_fiHi = 0;
static uint64_t __fastcall FakeItem(void*, void*, void*, void*) {
  for (UINT k = g_fiLo; k < g_fiHi; ++k) eolive::OnDraw(g_fiCtx, g_fiDev, g_fiArgs, k * 32, rtm::kPGBuffer, 1000);
  return 0;
}

static std::vector<uint8_t> ReadAll(const char* p) {
  std::vector<uint8_t> b;
  FILE* f = nullptr;
  if (fopen_s(&f, p, "rb") || !f) return b;
  fseek(f, 0, SEEK_END);
  b.resize(ftell(f));
  fseek(f, 0, SEEK_SET);
  fread(b.data(), 1, b.size(), f);
  fclose(f);
  return b;
}

struct Dev {
  ID3D11Device* d = nullptr;
  ID3D11DeviceContext* c = nullptr;
  bool Make() {
    // QV_EOR_HW=1: the real adapter (the soak on the driver DCS uses); default WARP
    const D3D_DRIVER_TYPE dt = getenv("QV_EOR_HW") ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP;
    return SUCCEEDED(D3D11CreateDevice(nullptr, dt, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c));
  }
  ID3D11Buffer* Structured(UINT stride, UINT n, const void* init, bool uav) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = stride * (n ? n : 1);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = stride;
    std::vector<uint8_t> z(bd.ByteWidth, 0);
    D3D11_SUBRESOURCE_DATA sd{init ? init : z.data(), 0, 0};
    ID3D11Buffer* b = nullptr;
    d->CreateBuffer(&bd, &sd, &b);
    return b;
  }
  ID3D11Buffer* Typed(UINT n, bool uav) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 4 * n;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    std::vector<uint8_t> z(bd.ByteWidth, 0);
    D3D11_SUBRESOURCE_DATA sd{z.data(), 0, 0};
    ID3D11Buffer* b = nullptr;
    d->CreateBuffer(&bd, &sd, &b);
    return b;
  }
  ID3D11ShaderResourceView* Srv(ID3D11Buffer* b, UINT n, DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN) {
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = f;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    sd.Buffer.NumElements = n ? n : 1;
    ID3D11ShaderResourceView* v = nullptr;
    d->CreateShaderResourceView(b, &sd, &v);
    return v;
  }
  ID3D11UnorderedAccessView* Uav(ID3D11Buffer* b, UINT n, DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN) {
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = f;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = n;
    ID3D11UnorderedAccessView* v = nullptr;
    d->CreateUnorderedAccessView(b, &ud, &v);
    return v;
  }
  ID3D11Buffer* Cb(const void* data, UINT bytes) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = (bytes + 15) & ~15u;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    std::vector<uint8_t> z(bd.ByteWidth, 0);
    memcpy(z.data(), data, bytes);
    D3D11_SUBRESOURCE_DATA sd{z.data(), 0, 0};
    ID3D11Buffer* b = nullptr;
    d->CreateBuffer(&bd, &sd, &b);
    return b;
  }
  std::vector<uint32_t> Read(ID3D11Buffer* b) {
    D3D11_BUFFER_DESC bd{};
    b->GetDesc(&bd);
    bd.Usage = D3D11_USAGE_STAGING;
    bd.BindFlags = 0;
    bd.MiscFlags = 0;
    bd.StructureByteStride = 0;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* s = nullptr;
    d->CreateBuffer(&bd, nullptr, &s);
    c->CopyResource(s, b);
    D3D11_MAPPED_SUBRESOURCE m{};
    c->Map(s, 0, D3D11_MAP_READ, 0, &m);
    std::vector<uint32_t> o(bd.ByteWidth / 4);
    memcpy(o.data(), m.pData, bd.ByteWidth);
    c->Unmap(s, 0);
    s->Release();
    return o;
  }
};

static std::vector<uint8_t> FirstDxbc(const std::vector<uint8_t>& f) {
  for (size_t i = 0; i + 32 <= f.size(); ++i)
    if (!memcmp(&f[i], "DXBC", 4)) {
      uint32_t sz;
      memcpy(&sz, &f[i + 24], 4);
      if (sz > 32 && i + sz <= f.size()) return std::vector<uint8_t>(f.begin() + i, f.begin() + i + sz);
    }
  return {};
}

struct Scene {
  std::vector<Obj> obj;
  std::vector<Lod> lod;
  std::vector<SubObj> sub;
  std::vector<Block> blocks;
  std::vector<uint32_t> t7;  // 8 words per element
  std::vector<uint32_t> list;
  uint8_t cb10[800] = {}, cb11[2176] = {};
  uint32_t cb0[4] = {};
  Cam cam;
};

static float U(std::mt19937& g, float a, float b) { return std::uniform_real_distribution<float>(a, b)(g); }
static int I(std::mt19937& g, int a, int b) { return std::uniform_int_distribution<int>(a, b)(g); }
static uint32_t FB(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  return u;
}

// edge: 1 = instances placed on LOD boundaries; ortho: cascade-like camera
static Scene Make(std::mt19937& g, Variant v, bool ortho, int edge) {
  Scene s;
  const bool plane = edge == 2;
  const int nObj = I(g, 8, 60);
  int buck = 0;
  for (int t = 0; t < nObj; ++t) {
    Obj o{};
    o.lodsMaxFar = U(g, 50, 4000);
    o.lodsMaxFarBlend = U(g, 0, 100);
    o.distOff = I(g, 0, 3) ? U(g, 0, 200) : U(g, -100, 0);
    o.bs[0] = U(g, -5, 5), o.bs[1] = U(g, -2, 20), o.bs[2] = U(g, -5, 5), o.bs[3] = I(g, 0, 20) ? U(g, 1, 40) : U(g, -3, 1);
    if (plane) o.bs[0] = U(g, -150, 150), o.bs[1] = U(g, -150, 150), o.bs[2] = U(g, -150, 150), o.bs[3] = U(g, 0.5f, 4), o.maxY = U(g, 0, 2);
    o.maxY = U(g, 0, 60);
    o.lodCount = I(g, 0, 5);
    if (!I(g, 0, 30)) o.lodCount = I(g, 6, 16);
    o.lodStart = static_cast<int>(s.lod.size());
    float d0 = 0;
    for (int l = 0; l < o.lodCount; ++l) {
      Lod L{};
      const float d1 = d0 + U(g, 10, 1500);
      L.d[0] = d0, L.d[1] = d0 + U(g, 0, 20), L.d[2] = d1 - U(g, 0, 20), L.d[3] = d1;
      d0 = d1;
      L.iFragment = buck++;
      L.mask = I(g, 0, 6) ? 0xffff : (1 << I(g, 0, 9));
      L.last = l == o.lodCount - 1 ? 1 : (I(g, 0, 8) ? 0 : 1);
      s.lod.push_back(L);
    }
    o.subCount = I(g, 0, 5) ? 0 : I(g, 1, 3);
    o.subStart = static_cast<int>(s.sub.size());
    for (int k = 0; k < o.subCount; ++k) {
      SubObj so{};
      so.subobject = I(g, 0, nObj - 1);
      so.farDist = 1000;
      s.sub.push_back(so);
    }
    o.subMaxDist = U(g, 0, 3000);
    o.objRadius = U(g, 0, 50);
    o.lightIndex = I(g, 0, 15) ? -1 : 0;
    o.modelOptions = I(g, 0, 5) ? 0 : (I(g, 0, 1) ? 8 : (1 << I(g, 0, 9)));
    if (o.modelOptions & 256) o.modelOptions &= ~256;  // airflow path off (its buffers are empty dummies)
    s.obj.push_back(o);
  }
  // camera
  Cam& c = s.cam;
  for (int k = 0; k < 3; ++k) c.origin[k] = U(g, -50000, 50000);
  const float cx = U(g, -2000, 2000), cy = U(g, 0, 800), cz = U(g, -2000, 2000);  // camera relative to origin
  c.lodZero[0] = cx + U(g, -5, 5), c.lodZero[1] = cy, c.lodZero[2] = cz + U(g, -5, 5);
  const float sy = U(g, -1, -0.05f);
  c.sun[0] = U(g, -1, 1), c.sun[1] = sy, c.sun[2] = U(g, -1, 1);
  c.rtLights = I(g, 0, 1);
  c.factor = U(g, 0.3f, 2.5f);
  c.ortho = ortho ? 1 : 0;
  c.orthoDist = U(g, 10, 3000);
  // planes: forward direction random in xz, fov ~ 90; or an ortho box around the camera
  const float yaw = U(g, 0, 6.2831f), pitch = U(g, -0.6f, 0.2f);
  const float fx = cosf(pitch) * sinf(yaw), fy = sinf(pitch), fz = cosf(pitch) * cosf(yaw);
  auto setPlane = [&](int i, float nx, float ny, float nz, float px, float py, float pz) {
    const float len = sqrtf(nx * nx + ny * ny + nz * nz);
    nx /= len, ny /= len, nz /= len;
    c.planes[i][0] = nx, c.planes[i][1] = ny, c.planes[i][2] = nz, c.planes[i][3] = -(nx * px + ny * py + nz * pz);
  };
  const float rx = cosf(yaw), rz = -sinf(yaw);  // right (horizontal)
  if (!ortho) {
    const float h = U(g, 0.4f, 1.0f);
    setPlane(0, fx, fy, fz, cx + fx * 0.1f, cy + fy * 0.1f, cz + fz * 0.1f);  // near
    setPlane(1, -fx, -fy, -fz, cx + fx * 6000, cy + fy * 6000, cz + fz * 6000);  // far
    setPlane(2, fx * h + rx, fy * h, fz * h + rz, cx, cy, cz);
    setPlane(3, fx * h - rx, fy * h, fz * h - rz, cx, cy, cz);
    // up vector approx (0,1,0) orthogonalised
    const float ux = -fx * fy, uy = 1 - fy * fy, uz = -fz * fy;
    setPlane(4, fx * h + ux, fy * h + uy, fz * h + uz, cx, cy, cz);
    setPlane(5, fx * h - ux, fy * h - uy, fz * h - uz, cx, cy, cz);
  } else {
    const float w = U(g, 20, 1500);
    setPlane(0, fx, fy, fz, cx - fx * 3000, cy - fy * 3000, cz - fz * 3000);
    setPlane(1, -fx, -fy, -fz, cx + fx * 3000, cy + fy * 3000, cz + fz * 3000);
    setPlane(2, rx, 0, rz, cx - rx * w, cy, cz - rz * w);
    setPlane(3, -rx, 0, -rz, cx + rx * w, cy, cz + rz * w);
    setPlane(4, 0, 1, 0, cx, cy - w, cz);
    setPlane(5, 0, -1, 0, cx, cy + w, cz);
  }
  // blocks
  const int nB = I(g, 20, 400);
  for (int b = 0; b < nB; ++b) {
    Block B{};
    B.pos[0] = c.origin[0] + cx + U(g, -5000, 5000), B.pos[1] = c.origin[1] + U(g, -50, 50), B.pos[2] = c.origin[2] + cz + U(g, -5000, 5000);
    B.lightsEnabled = static_cast<float>(I(g, 0, 1));
    B.count = I(g, 0, 6) ? I(g, 1, 128) : 0;
    if (!I(g, 0, 40)) B.count = 200;  // more than the group: clamped by the thread count
    s.blocks.push_back(B);
  }
  s.t7.assign(static_cast<size_t>(nB) * 128 * 8, 0);
  const float spread = I(g, 0, 1) ? U(g, 5, 300) : U(g, 300, 2000);
  for (int b = 0; b < nB; ++b) {
    const int nTypes = I(g, 1, 6);
    std::vector<int> types;
    for (int k = 0; k < nTypes; ++k) types.push_back(I(g, 0, nObj - 1));
    for (int i = 0; i < 128; ++i) {
      uint32_t* w = &s.t7[(static_cast<size_t>(b) * 128 + i) * 8];
      int type = types[I(g, 0, nTypes - 1)];
      if (!I(g, 0, 50)) type = -1;
      float p[3] = {U(g, -spread, spread), U(g, -20, 60), U(g, -spread, spread)};
      if (plane) {
        // near a random frustum plane, offset along its normal by up to +-250
        const float* P = c.planes[I(g, 0, 5)];
        const float rel[3] = {s.blocks[b].pos[0] - c.origin[0], s.blocks[b].pos[1] - c.origin[1], s.blocks[b].pos[2] - c.origin[2]};
        float q[3] = {rel[0] + p[0], rel[1] + p[1], rel[2] + p[2]};
        const float d = P[0] * q[0] + P[1] * q[1] + P[2] * q[2] + P[3];
        const float off = U(g, -250, 250);
        for (int k = 0; k < 3; ++k) q[k] -= (d - off) * P[k];
        for (int k = 0; k < 3; ++k) p[k] = q[k] - rel[k];
      } else if (edge && type >= 0 && s.obj[type].lodCount > 0) {
        // put it on a LOD boundary of its type (q == d.x or d.w) at this camera, up to rounding
        const Obj& o = s.obj[type];
        const Lod& L = s.lod[o.lodStart + I(g, 0, o.lodCount - 1)];
        const float target = (I(g, 0, 1) ? L.d[0] : L.d[3]) * 1.0f;
        // scale 1 so clamp(s) = 1: dist = q * factor
        const float dist = target * c.factor * (1.0f + U(g, -2e-6f, 2e-6f));
        const float ang = U(g, 0, 6.2831f);
        const float rel[3] = {s.blocks[b].pos[0] - c.origin[0], s.blocks[b].pos[1] - c.origin[1], s.blocks[b].pos[2] - c.origin[2]};
        p[0] = c.lodZero[0] + dist * cosf(ang) - rel[0];
        p[1] = c.lodZero[1] - rel[1];
        p[2] = c.lodZero[2] + dist * sinf(ang) - rel[2];
      }
      if (v == kSimple) {
        w[0] = static_cast<uint32_t>(type);
        w[1] = FB(p[0]), w[2] = FB(p[1]), w[3] = FB(p[2]);
        float a = U(g, 0, 6.2831f), sc = edge == 1 ? 1.0f : U(g, 0.3f, 3.0f);
        w[4] = FB(sc * cosf(a)), w[5] = FB(sc * sinf(a)), w[6] = FB(U(g, 0, 1));
        w[7] = static_cast<uint32_t>(I(g, 0, 3) ? I(g, 0, 15) : (1 << I(g, 0, 9)));
        if (w[7] & 256) w[7] &= ~256u;
        if (edge == 1) w[7] &= ~1u;
      } else {
        w[0] = FB(p[0]), w[1] = FB(p[1]), w[2] = FB(p[2]);
        uint32_t opts = static_cast<uint32_t>(I(g, 0, 3) ? I(g, 0, 15) : (1 << I(g, 0, 9))) & ~256u;
        const bool flag = I(g, 0, 3) == 0;
        opts = (opts & ~1u) | (flag ? 1u : 0u);
        w[3] = (type < 0 ? 0xffffu : static_cast<uint32_t>(type)) | (opts << 16);
        // scale: half float of (scale - 1)
        const uint16_t halves[] = {0x0000, 0x3800, 0x3c00, 0xb400, 0x4000, 0xb800};
        w[4] = static_cast<uint32_t>(I(g, 0, 65535)) | (static_cast<uint32_t>(halves[I(g, 0, 5)]) << 16);
        w[5] = static_cast<uint32_t>(I(g, 0, 65535)) | (static_cast<uint32_t>(I(g, 0, 65535)) << 16);
        w[6] = static_cast<uint32_t>(I(g, 0, 65535)) | (static_cast<uint32_t>(I(g, 0, 65535)) << 16);
        w[7] = flag ? FB(U(g, -3, 3)) : (static_cast<uint32_t>(I(g, 0, 65535)) | (static_cast<uint32_t>(I(g, 0, 65535)) << 16));
      }
    }
  }
  const int nList = I(g, 1, nB);
  for (int i = 0; i < nList; ++i) s.list.push_back(static_cast<uint32_t>(I(g, 0, nB - 1)));
  // constant buffers
  memcpy(s.cb10 + 144, c.lodZero, 12);
  memcpy(s.cb10 + 704, c.sun, 12);
  memcpy(s.cb10 + 792, &c.rtLights, 4);
  memcpy(s.cb11 + 448, c.planes, 96);
  memcpy(s.cb11 + 560, c.origin, 12);
  memcpy(s.cb11 + 704, &c.ortho, 4);
  memcpy(s.cb11 + 708, &c.orthoDist, 4);
  memcpy(s.cb11 + 992, &c.factor, 4);
  s.cb0[0] = 1u << 20, s.cb0[1] = 1u << 20;
  return s;
}

struct Stats {
  uint64_t cases = 0, falseEmpty = 0, falseParent = 0, actualBuckets = 0, emptyCand = 0, caught = 0;
  uint64_t cCases = 0, cFalse = 0, cHid = 0, cOff = 0, cFault[3] = {};  // the boxes of a cascade (empty_item_cells.h), ortho scenes
  uint64_t vCases = 0, vFalse = 0, vHid = 0;  // the masks of directions (empty_item_view.h), perspective scenes
  uint64_t tCases = 0, tFalseEmpty = 0, tFalseParent = 0, tCaught = 0, tEmpty = 0;  // tables-only proof (ortho)
};

static bool Run(Dev& D, ID3D11ComputeShader* cs, Variant v, const Scene& s, Stats& st, bool verbose) {
  const UINT nInst = static_cast<UINT>(s.t7.size() / 8);
  ID3D11Buffer* bObj = D.Structured(64, (UINT)s.obj.size(), s.obj.data(), false);
  ID3D11Buffer* bLod = D.Structured(48, (UINT)s.lod.size(), s.lod.empty() ? nullptr : s.lod.data(), false);
  ID3D11Buffer* bT7 = D.Structured(32, nInst, s.t7.data(), false);
  ID3D11Buffer* bT8 = D.Structured(20, (UINT)s.blocks.size(), s.blocks.data(), false);
  ID3D11Buffer* bT9 = D.Structured(4, (UINT)s.list.size(), s.list.data(), false);
  ID3D11Buffer* bA0 = D.Structured(4, 16, nullptr, false);
  ID3D11Buffer* bA1 = D.Structured(4, 16, nullptr, false);
  ID3D11Buffer* bA2 = D.Structured(32, 16, nullptr, false);
  ID3D11Buffer* bL6 = D.Structured(120, 4, nullptr, false);
  const UINT cap = 1u << 20;
  ID3D11Buffer* uSums = D.Typed(8, true);
  ID3D11Buffer* uMain = D.Structured(64, cap / 8, nullptr, true);
  ID3D11Buffer* uPar = D.Structured(64, cap / 8, nullptr, true);
  ID3D11Buffer* uAir = D.Structured(32, 1024, nullptr, true);
  ID3D11Buffer* uOmni = D.Structured(48, 1024, nullptr, true);
  ID3D11Buffer* uSpot = D.Structured(80, 1024, nullptr, true);
  ID3D11Buffer* uLc = D.Typed(4, true);
  uint32_t cb0[4] = {cap / 8, cap / 8, 0, 0};
  uint8_t cb1[51 * 16] = {};
  ID3D11Buffer* c0 = D.Cb(cb0, 16);
  ID3D11Buffer* c1 = D.Cb(cb1, sizeof(cb1));
  ID3D11Buffer* c10 = D.Cb(s.cb10, 800);
  ID3D11Buffer* c11 = D.Cb(s.cb11, 63 * 16);
  D3D11_TEXTURE2D_DESC td{1, 1, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  float px[4] = {1, 1, 1, 1};
  D3D11_SUBRESOURCE_DATA tsd{px, 16, 16};
  ID3D11Texture2D* tex = nullptr;
  D.d->CreateTexture2D(&td, &tsd, &tex);
  ID3D11ShaderResourceView* tv = nullptr;
  D.d->CreateShaderResourceView(tex, nullptr, &tv);
  ID3D11ShaderResourceView* srv[10] = {D.Srv(bA0, 16), D.Srv(bA1, 16), D.Srv(bA2, 16), D.Srv(bObj, (UINT)s.obj.size()),
                                       D.Srv(bLod, (UINT)(s.lod.empty() ? 1 : s.lod.size())), tv, D.Srv(bL6, 4),
                                       D.Srv(bT7, nInst), D.Srv(bT8, (UINT)s.blocks.size()), D.Srv(bT9, (UINT)s.list.size())};
  ID3D11UnorderedAccessView* uav[7] = {D.Uav(uSums, 8, DXGI_FORMAT_R32_UINT), D.Uav(uMain, cap / 8), D.Uav(uPar, cap / 8),
                                       D.Uav(uAir, 1024), D.Uav(uOmni, 1024), D.Uav(uSpot, 1024), D.Uav(uLc, 4, DXGI_FORMAT_R32_UINT)};
  ID3D11Buffer* cbs[12] = {c0, c1, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, c10, c11};
  D.c->CSSetShader(cs, nullptr, 0);
  D.c->CSSetShaderResources(0, 10, srv);
  D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
  D.c->CSSetConstantBuffers(0, 12, cbs);
  D.c->Dispatch((UINT)s.list.size(), 1, 1);
  ID3D11UnorderedAccessView* nu[7] = {};
  D.c->CSSetUnorderedAccessViews(0, 7, nu, nullptr);
  const std::vector<uint32_t> sums = D.Read(uSums), mainB = D.Read(uMain), par = D.Read(uPar);
  // oracle
  Tables t;
  t.obj = s.obj.data(), t.nObj = s.obj.size(), t.lod = s.lod.data(), t.nLod = s.lod.size(), t.sub = s.sub.data(), t.nSub = s.sub.size();
  Result r;
  EvalDispatch(v, t, s.cam, s.list.data(), s.list.size(), (uint32_t)s.list.size(), s.blocks.data(), s.blocks.size(), s.t7.data(),
               nInst, r);
  std::set<uint32_t> actual, actualPar;
  const uint32_t n0 = (std::min)(sums[0], cap / 8);
  for (uint32_t i = 0; i < n0; ++i) actual.insert(mainB[i * 16] & 0xffffff);
  const uint32_t n1 = (std::min)(sums[1], cap / 8);
  for (uint32_t i = 0; i < n1; ++i) actualPar.insert(par[i * 16] & 0xffffff);
  ++st.cases;
  bool ok = true;
  for (uint32_t b : actual) {
    if (!r.Possible(b)) {
      ++st.falseEmpty, ok = false;
      if (verbose) printf("    FALSE EMPTY bucket %u\n", b);
    }
  }
  for (uint32_t ty : actualPar)
    if (ty >= r.parent.size() || !r.parent[ty]) {
      ++st.falseParent, ok = false;
      if (verbose) printf("    FALSE PARENT type %u\n", ty);
    }
  // catch: candidate buckets = LOD buckets of types present in listed blocks (what DCS would draw: approx)
  std::set<uint32_t> cand;
  std::vector<Rec> recs;
  for (uint32_t b : s.list) {
    if (b >= s.blocks.size() || !s.blocks[b].count) continue;
    BuildBlock(v, s.t7.data(), nInst, s.blocks[b], b, recs);
    for (const Rec& x : recs) {
      if (x.type < 0 || (size_t)x.type >= s.obj.size()) continue;
      const Obj& o = s.obj[x.type];
      for (int l = 0; l < (std::min)(o.lodCount, 14); ++l) cand.insert(s.lod[o.lodStart + l].iFragment & 0xffffff);
    }
  }
  st.actualBuckets += actual.size();
  for (uint32_t b : cand)
    if (!actual.count(b)) {
      ++st.emptyCand;
      if (!r.Possible(b)) ++st.caught;
    }
  // the masks of directions, made up to 90 m beside the camera and asked with its frustum: no bucket written and no parent appended may be hidden
  if (!s.cam.ortho) {
    std::mt19937 g(static_cast<uint32_t>(st.vCases) * 7919u + 5u);
    Cam p0 = s.cam;
    for (int k = 0; k < 3; ++k) p0.lodZero[k] += U(g, -50, 50);
    eiview::Masks m;
    const double sun = eiview::SunLen(s.cam.sun);
    for (uint32_t b : s.list)
      if (b < s.blocks.size() && s.blocks[b].count) eiview::AddBlock(t, p0, v == kPacked ? 1 : 0, sun, 0, s.blocks[b], s.t7.data() + static_cast<size_t>(b) * 1024, m);
    std::vector<eiview::Mask> own = m.parent;  // before the children: what the kernel appends itself
    eiview::Children(t, m);
    eiview::Mask see;
    eiview::Touched(s.cam.planes, s.cam.lodZero, see);
    ++st.vCases;
    for (uint32_t b : actual)
      if (!m.all && (b >= m.bucket.size() || !m.bucket[b].Meets(see))) {
        ++st.vFalse, ok = false;
        if (verbose) printf("    VIEW FALSE EMPTY bucket %u\n", b);
      }
    for (uint32_t ty : actualPar)
      if (ty >= own.size() || !own[ty].Meets(see)) {
        ++st.vFalse, ok = false;
        if (verbose) printf("    VIEW FALSE PARENT type %u\n", ty);
      }
    for (const auto& x : m.bucket) st.vHid += !m.all && !x.None() && !x.Meets(see);
  }
  // the cells of a cascade's proof, made beside the camera or along a path that goes by it, and asked with the planes this very dispatch had: no bucket written and no parent
  // appended may be hidden. Three faults planted in it have to show: a set made for a camera nearer than this one is, the reach of a ball's shadow forgotten, another near side than the kernel's.
  if (s.cam.ortho) {
    std::mt19937 g(static_cast<uint32_t>(st.cCases) * 7919u + 5u);
    std::vector<uint32_t> bk;
    auto want = std::make_shared<std::vector<int32_t>>();
    for (const Lod& L : s.lod) {
      const uint32_t b = static_cast<uint32_t>(L.iFragment) & 0xffffff;
      if (want->size() <= b) want->resize(b + 1, -1);
      if ((*want)[b] < 0) (*want)[b] = static_cast<int32_t>(bk.size()), bk.push_back(b);
    }
    for (int fault = 0; fault < 4; ++fault) {
      eicell::Cells c;
      c.p0 = s.cam, c.p0.rtLights = 0, c.sunLen = fault == 2 ? 0 : eiview::SunLen(s.cam.sun);
      const float at = U(g, 0, 1);
      for (int k = 0; k < 3; ++k) {
        if (st.cCases & 1) c.way.seg[k] = U(g, -900, 900);
        c.p0.lodZero[k] += U(g, -50, 50) - at * static_cast<float>(c.way.seg[k]);
      }
      c.useful.assign(t.nObj, 1);
      const auto m = std::make_unique<eicell::Marks>();
      m->Begin(want, bk.size(), t.nObj);
      for (uint32_t b : s.list)
        if (b < s.blocks.size() && s.blocks[b].count) eicell::AddBlock(t, c.p0, c.way, v == kPacked ? 1 : 0, c.sunLen, 0, c.useful, s.blocks[b], s.t7.data() + static_cast<size_t>(b) * 1024, *m);
      const std::vector<int32_t> own[eicell::kTiers] = {m->parentAt[0], m->parentAt[1], m->parentAt[2]};
      eicell::Children(t, *m);  // the children themselves are written by another dispatch: CellList has them
      if (m->all) break;
      eicell::Fill(c, *m, bk);
      int tier = eicell::kTiers;
      Cam now = s.cam;
      const char* const no = eicell::Holds(c, now, &tier);
      if (no && !(fault == 2 && tier < eicell::kTiers)) {
        ++st.cOff;
        continue;
      }
      if (fault == 1) tier = 0;
      if (fault == 3) now.planes[0][3] -= 3000;  // the slice from the camera on, without what stands before it
      eicell::Set see;
      eicell::Seen(c, now, see);
      uint64_t wrong = 0;
      for (uint32_t b : actual) {
        const int32_t i = b < c.want->size() ? (*c.want)[b] : -1;
        wrong += i >= 0 && eicell::Hides(c, tier, static_cast<size_t>(i), see);
      }
      for (uint32_t ty : actualPar) {
        bool in = m->everyParent[ty] != 0;
        if (own[tier][ty] >= 0)
          for (int w = 0; w < eicell::kWords; ++w) in = in || (m->sets[static_cast<size_t>(own[tier][ty])].w[w] & see.w[w]);
        wrong += !in;
      }
      if (fault) {
        st.cFault[fault - 1] += wrong;
        continue;
      }
      st.cFalse += wrong, ok = ok && !wrong;
      if (verbose && wrong) printf("    CELLS FALSE EMPTY: %llu buckets or parents\n", (unsigned long long)wrong);
      for (size_t i = 0; i < c.buckets.size(); ++i) st.cHid += eicell::Hides(c, tier, i, see);
    }
    ++st.cCases;
  }
  // tables-only proof (ortho cameras): no instance data; must still cover every bucket written and every parent
  if (s.cam.ortho == 1) {
    Result rt;
    EvalTablesOrtho(t, s.cam, rt);
    CloseChildren(t, rt);
    ++st.tCases;
    for (uint32_t b : actual)
      if (!rt.Possible(b)) {
        ++st.tFalseEmpty, ok = false;
        if (verbose) printf("    TABLES FALSE EMPTY bucket %u\n", b);
      }
    for (uint32_t ty : actualPar)
      if (rt.all) continue;
      else if (ty >= rt.parent.size() || !rt.parent[ty]) {
        ++st.tFalseParent, ok = false;
        if (verbose) printf("    TABLES FALSE PARENT type %u\n", ty);
      }
    // every LOD bucket of the scene that got nothing
    for (const Lod& L : s.lod) {
      const uint32_t b = static_cast<uint32_t>(L.iFragment) & 0xffffff;
      if (actual.count(b)) continue;
      ++st.tEmpty;
      if (!rt.Possible(b)) ++st.tCaught;
    }
  }
  // release
  for (auto* x : srv) if (x) x->Release();
  for (auto* x : uav) if (x) x->Release();
  for (ID3D11Buffer* x : {bObj, bLod, bT7, bT8, bT9, bA0, bA1, bA2, bL6, uSums, uMain, uPar, uAir, uOmni, uSpot, uLc, c0, c1, c10, c11}) if (x) x->Release();
  tex->Release();
  return ok;
}

// The Parse DXBC of a layout from DCS's shader caches (shader_source_test.h; empty: not found).
std::vector<uint8_t> FindParse(Variant v) {
  std::vector<uint8_t> out;
  const char* want = v == kSimple ? "INSTANCER50" : "INSTANCER52";
  shsrc::Find(shsrc::Sources(), [&](const std::wstring& f) {
    if (shsrc::EffectOf(f).find("compute/computemanager.fx") == std::string::npos) return false;
    std::vector<uint8_t> b;
    if (!pep::ReadFileBytes(f, b, 64ull << 20)) return false;
    const std::string head(reinterpret_cast<const char*>(b.data()), (std::min)(b.size(), size_t(8192)));
    if (head.find("compute/computemanager.fx") == std::string::npos || head.find(want) == std::string::npos) return false;
    out = FirstDxbc(b);
    return !out.empty();
  });
  return out;
}
// What KernelTests asks of the kernel's scenes. With buckets written: a kernel that writes next to nothing has "every
// bucket it writes is possible" for free (2026-12-17: the other layout's wrote 0 and 1 in 25 scenes, the right ones 12
// to 60 in each).
bool KernelOk(const Stats& st, uint64_t scenes) {
  return st.falseEmpty == 0 && st.falseParent == 0 && st.cases == scenes && st.caught > 0 && st.actualBuckets >= scenes * 4;
}
void CellsOk(const Stats& st, Variant v, bool faults = false) {  // faults: over all three kinds of scenes each planted fault has to show
  printf("  empty items cascade: %s: %llu scenes, %llu buckets hidden by the boxes, %llu wrong, %llu not asked; faults planted: nearer %llu, shadow %llu, near side %llu\n", v == kSimple ? "INSTANCER50" : "INSTANCER52",
         (unsigned long long)st.cCases, (unsigned long long)st.cHid, (unsigned long long)st.cFalse, (unsigned long long)st.cOff, (unsigned long long)st.cFault[0], (unsigned long long)st.cFault[1], (unsigned long long)st.cFault[2]);
  Check(st.cCases && !st.cFalse && st.cHid && !st.cOff && (!faults || (st.cFault[0] && st.cFault[1] && st.cFault[2])),
        "empty items cascade: on DCS's Parse kernel no bucket it writes and no parent it appends is hidden by a cascade's boxes, some are, and faults planted in the proof are seen");
}
// Negative control: the other layout's kernel on this layout's scenes must not pass KernelTests' check.
void WrongKernelTest(Dev& D, ID3D11ComputeShader* wrong, Variant v, int perMode) {
  Stats st;
  std::mt19937 g(1234 + v * 100);
  for (int k = 0; k < perMode; ++k) Run(D, wrong, v, Make(g, v, false, 0), st, false);
  printf("  empty oracle: wrong kernel on %s scenes: %llu scenes, %llu buckets written, %llu false empty, %llu false parent\n",
         v == kSimple ? "INSTANCER50" : "INSTANCER52", (unsigned long long)st.cases, (unsigned long long)st.actualBuckets,
         (unsigned long long)st.falseEmpty, (unsigned long long)st.falseParent);
  Check(st.cases == static_cast<uint64_t>(perMode) && !KernelOk(st, static_cast<uint64_t>(perMode)),
        "empty oracle: negative control: the other layout's Parse kernel fails the kernel check (a wrong pick is seen)");
}

void KernelTests(Dev& D, ID3D11ComputeShader* cs, Variant v, int perMode) {
  // the tables-only proof on its own boundary: ortho cameras whose distance / factor sits on a LOD's far end (one ulp
  // below, on, one ulp above), the only place where it can turn a bucket from possible to impossible
  {
    Stats st;
    std::mt19937 g(4321 + v * 100);
    for (int k = 0; k < perMode * 3; ++k) {
      Scene sc = Make(g, v, true, k % 3);
      if (sc.lod.empty() || sc.cam.factor <= 0) continue;
      const Lod& L = sc.lod[static_cast<size_t>(I(g, 0, static_cast<int>(sc.lod.size()) - 1))];
      float d = L.d[3] * sc.cam.factor;
      if (k % 3 == 0) d = std::nextafter(d, 0.0f);
      if (k % 3 == 2) d = std::nextafter(d, 1e30f);
      sc.cam.orthoDist = d;
      memcpy(sc.cb11 + 708, &d, 4);
      Run(D, cs, v, sc, st, true);
    }
    printf("  empty oracle: tables-only proof on LOD far ends (%s): %llu scenes, %llu empty LOD buckets, %llu proven, "
           "%llu false empty, %llu false parent\n",
           v == kSimple ? "INSTANCER50" : "INSTANCER52", (unsigned long long)st.tCases, (unsigned long long)st.tEmpty,
           (unsigned long long)st.tCaught, (unsigned long long)st.tFalseEmpty, (unsigned long long)st.tFalseParent);
    Check(st.tCases > 0 && st.tFalseEmpty == 0 && st.tFalseParent == 0 && st.falseEmpty == 0 && st.falseParent == 0,
          "empty oracle: tables-only and instance proofs with the ortho distance on a LOD's far end (ulp below / on / "
          "above) on DCS's Parse kernel: 0 false empty, 0 false parent");
  }
  static const char* kMode[3] = {"random", "on LOD boundaries", "spheres across frustum planes"};
  for (int mode = 0; mode < 6; ++mode) {
    Stats st;
    std::mt19937 g(1234 + v * 100 + mode);
    for (int k = 0; k < perMode; ++k) Run(D, cs, v, Make(g, v, mode & 1, mode >> 1), st, true);
    printf("  empty oracle: DCS's Parse (%s layout), %s camera, %s: %llu scenes, %llu buckets written, %llu empty "
           "candidates, %llu proven (%.1f %%)\n",
           v == kSimple ? "INSTANCER50" : "INSTANCER52", (mode & 1) ? "ortho" : "perspective", kMode[mode >> 1],
           (unsigned long long)st.cases, (unsigned long long)st.actualBuckets, (unsigned long long)st.emptyCand,
           (unsigned long long)st.caught, st.emptyCand ? 100.0 * st.caught / st.emptyCand : 0.0);
    if (mode & 1)
      printf("  empty oracle: tables-only proof (no instance data), same scenes: %llu empty LOD buckets, %llu proven (%.1f %%), "
             "%llu false empty, %llu false parent\n",
             (unsigned long long)st.tEmpty, (unsigned long long)st.tCaught, st.tEmpty ? 100.0 * st.tCaught / st.tEmpty : 0.0,
             (unsigned long long)st.tFalseEmpty, (unsigned long long)st.tFalseParent);
    Check(st.tFalseEmpty == 0 && st.tFalseParent == 0 && st.tCases == ((mode & 1) ? static_cast<uint64_t>(perMode) : 0u),
          "empty oracle: tables-only proof (ortho cameras, no instance data) on DCS's Parse kernel: every bucket written "
          "and every parent appended is possible (0 false empty)");
    if (!(mode & 1)) {
      printf("  empty items view: same scenes: %llu buckets hidden by direction, %llu wrong\n", (unsigned long long)st.vHid, (unsigned long long)st.vFalse);
      Check(st.vCases == static_cast<uint64_t>(perMode) && !st.vFalse && st.vHid,
            "empty items view: on DCS's Parse kernel no bucket it writes and no parent it appends is hidden by the masks of directions, and some are");
    }
    if (mode & 1) CellsOk(st, v);
    Check(KernelOk(st, static_cast<uint64_t>(perMode)),
          "empty oracle: DCS's Parse kernel on the test device (WARP, or the adapter with QV_EOR_HW=1): every bucket it writes and every parent it appends is possible "
          "(0 false empty), and some empty buckets are proven");
  }
  // levers audit E8: DCS's live cascades set orthoCamera = 2 (flights 1259 / 1343 / 1502). The kernel takes the constant
  // distance only for 1: with 2 it computes the real one. Cascade-like boxes with orthoCamera = 2, all three modes.
  {
    Stats st;
    std::mt19937 g(4242 + v * 100);
    for (int k = 0; k < perMode * 3; ++k) {
      Scene sc = Make(g, v, true, k % 3);
      sc.cam.ortho = 2;
      memcpy(sc.cb11 + 704, &sc.cam.ortho, 4);
      Run(D, cs, v, sc, st, true);
    }
    printf("  empty oracle: DCS's Parse (%s layout), orthoCamera = 2 (live cascades): %llu scenes, %llu buckets written, "
           "%llu empty candidates, %llu proven, %llu false empty, %llu false parent, tables-only cases %llu\n",
           v == kSimple ? "INSTANCER50" : "INSTANCER52", (unsigned long long)st.cases, (unsigned long long)st.actualBuckets,
           (unsigned long long)st.emptyCand, (unsigned long long)st.caught, (unsigned long long)st.falseEmpty,
           (unsigned long long)st.falseParent, (unsigned long long)st.tCases);
    CellsOk(st, v, true);
    Check(KernelOk(st, static_cast<uint64_t>(perMode) * 3) && st.tCases == 0,
          "empty oracle: orthoCamera = 2 (the live cascades' value) on DCS's Parse kernel: 0 false empty, 0 false parent, "
          "and the tables-only proof does not apply (levers audit E8)");
  }
}

// The live path end to end on DCS's chain shape [census s1c_cockpit_ramp frame 1; NOGO_AUDIT 2026-12-06 §1]: per chain
// DCS's Parse with blocks (S14), a Parse-family "aux" kernel with a 52-byte t7 while the Parse's t8 / t9 stay bound
// (S15 / S71), an aux kernel with 4-byte t8 / t9 (S125), addsubobjects dispatched (n, 128, 1) (S16), the children
// appended by a dispatch the hook does not see (S18, a DispatchIndirect), then the pass draws. Observer + draw hook +
// read-back + block fetch + worker, as in DCS.
namespace eolt {

// EmptyItemsCount.exe --list: which places and which object types the live guard may rely on. Seven types, one level each.
void MadeList() {
  using namespace eoracle;
  Obj ob[7] = {};
  Lod ls[7] = {};
  for (int i = 0; i < 7; ++i) ob[i].lodCount = 1, ob[i].lodStart = i, ob[i].lightIndex = -1, ls[i].iFragment = i >= 5 ? 11 : 10 + i;
  SubObj sub[3] = {};
  ob[2].subCount = 1, ob[2].subStart = 0, sub[0].subobject = 3;
  ob[5].subCount = 1, ob[5].subStart = 1, sub[1].subobject = 6;  // 5 has 6, and 6 has 2: found in the second pass over the types
  ob[6].subCount = 1, ob[6].subStart = 2, sub[2].subobject = 2;
  const Block blk{};
  eitems::Session s;
  auto tab = [&](const char* n, const void* p, size_t b) { s.tab[n].assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + b); };
  tab("3", ob, sizeof(ob)), tab("4", ls, sizeof(ls)), tab("8", &blk, sizeof(blk)), tab("s", sub, sizeof(sub));
  auto chains = [&] {
    std::vector<std::unique_ptr<eitems::Chain>> ch;
    for (int k = 0; k < 2; ++k) {
      auto c = std::make_unique<eitems::Chain>();
      c->name = "c", c->chain = k, c->layout = 1, c->cam.factor = 1;
      c->meta = {{"t3", "3"}, {"t4", "4"}, {"t8", "8"}, {"sub", "s"}, {"foreign", "0"}, {"watch", "7"}};
      for (uint32_t b = 10; b < 15; ++b) c->draws.push_back({0, 0, b, (b - 10) * 32});
      eitems::Aux a;
      a.x = 1, a.stride = 32, a.cb0.assign(64, 0), a.list.assign(64, 0);
      a.cb0[48] = 1;                    // one entry in use: type 1; the other one holds type 4
      a.list[24] = 1, a.list[56] = 4;
      c->aux.push_back(a);
      c->near3.push_back({0, 1});
      s.pool[1].assign(8, 0);
      ch.push_back(std::move(c));
    }
    return ch;
  };
  eitems::Made m;
  auto ch = chains();
  const std::string why = eitems::MakeList(s, ch, m);
  eilist::List l;
  const char* read = why.empty() ? eilist::Read(eilist::Write(m.gen, m.places, m.cams, m.harmless, m.roles, m.tab), l) : "not made";
  const bool places = !read && l.places == 5 && l.Proven(0) && !l.Proven(8) && l.Proven(16) && l.Proven(24) && !l.Proven(32);
  Check(places && l.gen == 7 && m.cams.size() == 1 && l.cams[0].layout == 1, "empty items list: every entry of the ground details counts, the ones not in use too");
  Check(!read && l.types == 7 && !l.Harmless(0) && l.Harmless(1) && !l.Harmless(2) && !l.Harmless(3) && l.Harmless(4) && !l.Harmless(5) && !l.Harmless(6),
        "empty items list: a type is harmless only if nothing it has, down to its children's children, is called empty");
  if (read) printf("   %s %s\n", why.c_str(), read);
  auto bad = [&](auto set) {
    auto x = chains();
    set(x);
    eitems::Made y;
    return eitems::MakeList(s, x, y);
  };
  Check(bad([](auto& x) { x[1]->meta["watch"] = "8"; }) == "recordings of two watches" && bad([](auto& x) { x[1]->meta["t4"] = "3"; }) == "the tables changed between the recordings" &&
            bad([](auto& x) { x[1]->aux[0].list.resize(eitems::kCut); }) == "the ground details' list is cut",
        "empty items list: none from two watches, other tables or a list that may go on");
  Check(m.roles == (eilist::kSubSeen | eilist::kGroundSeen) && l.roles == m.roles && bad([](auto& x) { x[1]->draws[3].count = 1, x[1]->recs[13] = 1; }) == "c: a draw its proof calls empty is not",
        "empty items list: it names the producers it knows, and none is made from a proof that is wrong in its own recording");
  {  // round 20261222-0325: a recording nothing can be proven from is left out with its places, camera and producers, and named
    const auto with = [&](auto set, eitems::Made& y) {
      auto x = chains();
      set(x);
      return eitems::MakeList(s, x, y);
    };
    eitems::Made a, b, d, e, f;
    const auto shape = [](auto& x) { x[1]->aux[0].stride = 20, x[1]->cam.factor = 3, x[1]->draws.push_back({0, 5, 20, 320}); };
    const bool one = with(shape, a).empty() && a.used == 1 && a.cams.size() == 1 && a.cams[0].k.factor == 1 && a.places.size() == 5 && a.left == "c: a producer of a shape nobody has read (producers 20x1)";
    const bool foreign = with([](auto& x) { x[0]->meta["foreign"] = "1"; }, b).empty() && b.used == 1 && b.left.find("a kernel nobody knows wrote into it") != std::string::npos;
    const Block one1{{}, 0, 1};  // a listed block with an instance, which the recording has not read
    tab("b", &one1, sizeof(one1));
    const bool block = with([](auto& x) { x[1]->meta["t8"] = "b", x[1]->t9 = {0}, x[1]->near3.clear(); }, d).empty() && d.used == 1 && d.left.find("a block of its list was not recorded") != std::string::npos;
    Check(one && foreign && block, "empty items list: a recording nothing can be proven from is left out, with its places and camera, and named with the reason");
    const std::string all = with([](auto& x) { x[0]->aux[0].stride = 20, x[1]->aux[0].stride = 0; }, e);
    Check(all.find("nothing can be proven: c: a producer of a shape nobody has read") == 0 && all.find("; c: a producer with another camera") != std::string::npos, "empty items list: none when every recording is left out; each says why");
    Check(with([](auto& x) { x[1]->aux[0].stride = 20, x[1]->draws[3].bucket = 10; }, f) == "one place with two buckets" &&
              with([](auto& x) { x[1]->meta["foreign"] = "1", x[1]->aux[0].cb0[48] = 3; }, f) == "the ground details' list is cut",
          "empty items list: ... a place it had with another bucket, or its cut ground details, still end the whole list");
    // the birds: the one type in b0, all its levels and its children
    const auto bird = [&](int32_t type, eitems::Made& y) {
      return with([&](auto& x) {
        eitems::Aux z;
        z.x = 1, z.stride = 24, z.cb0.assign(96, 0), memcpy(&z.cb0[8], &type, 4);
        x[1]->aux.push_back(z);
      }, y);
    };
    const auto proven = [](const eitems::Made& y, uint32_t b) { return std::any_of(y.places.begin(), y.places.end(), [&](const eilist::Place& p) { return p.bucket == b && p.proven; }); };
    eitems::Made none0, zero, two2, past;
    const bool plain = with([](auto&) {}, none0).empty() && proven(none0, 10) && proven(none0, 12) && proven(none0, 13) && !proven(none0, 11);
    const bool b0 = bird(0, zero).empty() && zero.used == 2 && !proven(zero, 10) && proven(zero, 12) && proven(zero, 13) && zero.harmless[0];
    const bool b2 = bird(2, two2).empty() && two2.used == 2 && proven(two2, 10) && !proven(two2, 12) && !proven(two2, 13);
    const bool bp = bird(7, past).empty() && past.used == 1 && past.left.find("the birds' type is not in the table") != std::string::npos;
    Check(plain && b0 && b2 && bp, "empty items list: the birds fill every level of their one type and its children, nothing else; a type past the table proves nothing");
  }
  eitems::Made two, none;
  ch = chains(), ch[1]->layout = 0;
  const bool both = eitems::MakeList(s, ch, two).empty() && two.cams.size() == 2;
  ch = chains();
  for (auto& c : ch) c->meta.erase("watch");
  Check(both && eitems::MakeList(s, ch, none).empty() && !none.gen, "empty items list: a camera for each layout; recordings without the watch say so");
  ch = chains(), ch[1]->cam.factor = 3, ch[1]->chain = 5, ch[1]->aux[0].list[24] = 0;  // type 0 now, whose bucket the list calls empty
  ch[1]->draws[0].count = 1, ch[1]->recs[10] = 1;
  const eitems::ListCheck o = eitems::CheckList(s, ch, l);
  Check(o.chains == 2 && o.why[eilist::kOk] == 1 && o.why[eilist::kZoom] == 1 && o.per.size() == 2 && o.per.count(5) && o.perUsable.at(0) == 1 && !o.perUsable.at(5) && !o.unproven && !o.wrong && o.refusedUnproven == 1 && o.refusedWrong == 1, "empty items list: a later check says which chains it saw and which may use the list");
  ch[1]->cam.factor = 1;
  {
    eitems::Aux list;
    list.stride = 52, list.list.assign(104, 0);
    auto with = [&](int32_t type) {
      memcpy(&list.list[88], &type, 4), memcpy(&list.list[36], "\1\0\0\0", 4);
      ch[1]->aux.push_back(list);
      const eitems::ListCheck q = eitems::CheckList(s, ch, l);
      ch[1]->aux.pop_back();
      return q;
    };
    const eitems::ListCheck fine = with(4), harm = with(0);
    eilist::List noGround = l, noSub = l;
    ch[1]->meta["foreign"] = "1";
    const eitems::ListCheck other = eitems::CheckList(s, ch, l);
    ch[1]->meta["foreign"] = "0";
    const auto hidden = [&](int32_t t) {
      ch[1]->open = {4, t};
      const auto q = eitems::CheckList(s, ch, l);
      ch[1]->open.clear();
      return q.why[eilist::kProducer] == 1 && !q.wrong && q.refusedWrong == 1;
    };
    Check(hidden(0) && hidden(INT32_MIN) && !hidden(1) && !hidden(-1), "empty items list: ... nor one with objects that may have been dispatched unseen, unless harmless");
    Check(other.why[eilist::kProducer] == 1 && !other.wrong && other.refusedWrong == 1, "empty items list: ... nor one an unknown kernel wrote into");
    noGround.roles = eilist::kSubSeen, noSub.roles = eilist::kGroundSeen;
    ++ch[1]->recs[11];  // a record more than the draw's count
    const eitems::ListCheck mixed = eitems::CheckList(s, ch, l);
    ch[1]->recs.erase(11);
    Check(mixed.bad == 1 && mixed.chains == 1 && !mixed.wrong, "empty items list: a later recording whose counts and records do not agree is no evidence");
    Check(eitems::CheckList(s, ch, noGround).why[eilist::kProducer] == 2 && eitems::CheckList(s, ch, noSub).why[eilist::kProducer] == 2, "empty items list: ... and one with a producer the list's recordings did not have");
    Check(!fine.why[eilist::kProducer] && fine.wrong == 1 && harm.why[eilist::kProducer] == 1 && !harm.wrong && harm.refusedWrong == 1,
          "empty items list: a later chain with a type the live guard refuses kills nothing");
  }
  {  // a block the list's recordings did not have: judged by its own content, as the live guard does
    const Block two[2] = {blk, Block{{}, 0, 1}};
    tab("9", two, sizeof(two));
    const auto with = [&](uint32_t type, size_t words) {
      ch[1]->meta["t8"] = "9", ch[1]->t9 = {1}, ch[1]->near3.push_back({1, 2});
      s.pool[2].assign(words, 0);
      if (words > 3) s.pool[2][3] = type;
      const auto q = eitems::CheckList(s, ch, l);
      ch[1]->meta["t8"] = "8", ch[1]->t9.clear(), ch[1]->near3.pop_back();
      return q.why[eilist::kOk] == 2 ? 1 : q.why[eilist::kBlock] == 1 ? 0 : -1;
    };
    Check(with(4, 8) == 1 && with(2, 8) == 0 && with(4, 0) == 0, "empty items list: a new block with nothing for a proven place keeps the list usable; one with, or whose instances are not recorded, does not");
  }
  const eitems::ListCheck o1 = eitems::CheckList(s, ch, l);
  Check(o1.unproven == 1 && o1.wrong == 1 && !o1.refusedWrong, "empty items list: where the list may be used, a draw with a count under it is wrong");
  ch[1]->draws[0].bucket = 15, ch[1]->recs.erase(10), ch[1]->recs[15] = 1;
  const eitems::ListCheck o2 = eitems::CheckList(s, ch, l);
  Check(o2.otherBucket == 1 && !o2.wrong && !o2.unproven && !o2.bad, "empty items list: a place with another bucket is another table, not a wrong proof");
}
// notes/empty-items-view.md: the cells of directions against the kernel's own test of a ball and six planes, and the view part of a made list.
using eiskiptest::Look;
void ViewCells() {
  std::mt19937 g(99);
  uint64_t kept = 0, wrong = 0, dropped = 0, hidden = 0, edge = 0, far1 = 0, farHid = 0;
  const auto ask = [&](const float pl[6][4], const float at[3], const double c[3], double r, const float p0[3]) {
    bool in = true;
    double least = HUGE_VAL;
    for (int i = 0; i < 6; ++i) {
      const double x = pl[i][0] * c[0] + pl[i][1] * c[1] + pl[i][2] * c[2] + pl[i][3] + r;
      in = in && x >= 0, least = (std::min)(least, x);
    }
    eiview::Mask m, see;
    const double v[3] = {c[0] - p0[0], c[1] - p0[1], c[2] - p0[2]};
    eiview::Add(v, eiview::kLen * (r + eiview::kMove) + eiview::kSigma + 0.1, m);
    eiview::Touched(pl, at, see);
    const bool hid = !m.Meets(see);
    in ? ++kept : ++dropped;
    edge += in && least < 0.02 * r + 1, wrong += in && hid, hidden += !in && hid;
    if (!in && v[0] * v[0] + v[1] * v[1] + v[2] * v[2] > 1e8 && r < 100) ++far1, farHid += hid;
    return hid;
  };
  for (int n = 0; n < 60000; ++n) {
    float at[3], p0[3], pl[6][4];
    for (int k = 0; k < 3; ++k) at[k] = U(g, -3000, 3000), p0[k] = at[k] + U(g, -57, 57);
    const double f[3] = {U(g, -1, 1), U(g, -1, 1) * (n % 3 ? 0.3 : 1), U(g, -1, 1) + 1e-3};
    Look(pl, f, U(g, -3.2f, 3.2f), U(g, 0.1f, 1.2f), at);
    double c[3], D = std::pow(10.0, U(g, 1.5f, 4.7f));
    const double d[3] = {U(g, -1, 1), U(g, -1, 1) * (n % 2 ? 0.1 : 1), U(g, -1, 1)}, dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) + 1e-9, r = n % 4 ? U(g, 0.5f, 60) : D * U(g, 0, 0.9f);
    for (int k = 0; k < 3; ++k) c[k] = at[k] + D * d[k] / dl;
    if (n % 2) {  // planted: the ball just reaches into one plane, or just does not
      const int i = I(g, 2, 5);
      const double x = pl[i][0] * c[0] + pl[i][1] * c[1] + pl[i][2] * c[2] + pl[i][3] + r - (n % 4 == 1 ? 0.01 : -0.01) * r;
      for (int k = 0; k < 3; ++k) c[k] -= x * pl[i][k];
    }
    ask(pl, at, c, r, p0);
  }
  printf("  empty items view: %llu balls kept by the kernel's test (%llu at an edge), %llu wrongly hidden; %llu dropped, %llu hidden; of %llu far and small %llu\n", (unsigned long long)kept,
         (unsigned long long)edge, (unsigned long long)wrong, (unsigned long long)dropped, (unsigned long long)hidden, (unsigned long long)far1, (unsigned long long)farHid);
  Check(!wrong && kept > 5000 && edge > 1000 && farHid * 10 > far1 * 7, "empty items view: no ball the kernel's test keeps is hidden, planted at the frustum's edge too, and most small far ones it drops are");
  // Codex's case against the first form: two planes of a rolled frustum each cut off a part of the ball, none all of it
  {
    const float at[3] = {};
    const double ahead[3] = {0, 0, 1}, c[3] = {4000, 0, 0};
    float pl[6][4];
    int cut = 0;
    bool any = false;
    for (int k = 0; k < 64; ++k) {
      Look(pl, ahead, k * eiview::kPi / 32, eiview::kPi / 4, at);
      double least = HUGE_VAL;
      for (int i = 0; i < 6; ++i) least = (std::min)(least, pl[i][0] * c[0] + pl[i][3]);
      const double r = -least + 1;  // just kept
      cut += r > 1500, any = any || ask(pl, at, c, r, at);
    }
    Check(cut == 64 && !any, "empty items view: a ball that two planes cut from two sides, and none drops, is not hidden (Codex review 2026-12-21)");
  }
  // no number, no unit normal, a plane behind the camera: nothing is hidden by it
  {
    const float at[3] = {};
    const double f[3] = {1, 0, 0};
    float ok[6][4], none[6][4] = {}, nan[6][4], behind[6][4], longer[6][4];
    Look(ok, f, 0, 0.6, at), memcpy(nan, ok, 96), memcpy(behind, ok, 96), memcpy(longer, ok, 96);
    for (int i = 0; i < 6; ++i) nan[i][i % 4] = NAN, behind[i][3] = 3, longer[i][0] *= 1.1f, longer[i][1] *= 1.1f, longer[i][2] *= 1.1f;
    eiview::Mask a, b, c, d, e, n;
    eiview::Touched(ok, at, a), eiview::Touched(none, at, b), eiview::Touched(nan, at, c), eiview::Touched(behind, at, d), eiview::Touched(longer, at, e);
    const double v[3] = {NAN, 1, 1};
    eiview::Add(v, 5, n);
    Check(!a.Whole() && b.Whole() && c.Whole() && d.Whole() && e.Whole() && n.Whole(), "empty items view: planes without numbers, of another length or behind the camera hide nothing, nor does an object without a place");
  }
}
void ViewList() {
  using namespace eoracle;
  Obj ob[5] = {};
  Lod ls[5] = {};
  for (int i = 0; i < 5; ++i) {
    ob[i].lodCount = 1, ob[i].lodStart = i, ob[i].lightIndex = -1, ob[i].lodsMaxFar = 1e6f, ob[i].bs[3] = 10, ob[i].maxY = 5;
    ls[i].iFragment = 10 + i, ls[i].d[2] = ls[i].d[3] = 1e6f, ls[i].mask = 0xffff, ls[i].last = 1;
  }
  SubObj sub[1] = {};
  ob[1].subCount = 1, ob[1].subMaxDist = 1e6f, sub[0].subobject = 3, sub[0].farDist = 1e6f;  // the one in the west has a child
  const Block blk[2] = {Block{{}, 0, 3}, Block{{}, 0, 1}};
  eitems::Session s;
  auto tab = [&](const char* n, const void* p, size_t b) { s.tab[n].assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + b); };
  tab("3", ob, sizeof(ob)), tab("4", ls, sizeof(ls)), tab("8", blk, sizeof(blk)), tab("s", sub, sizeof(sub));
  const auto inst = [](std::vector<uint32_t>& w, float x, uint32_t type) {
    const size_t at = w.size();
    w.resize(at + 8, 0), memcpy(&w[at], &x, 4), w[at + 3] = type;
  };
  inst(s.pool[1], 5000, 0), inst(s.pool[1], -5000, 1), inst(s.pool[1], 5000, 4);
  const float zero[3] = {};
  const double east[3] = {1, 0, 0}, west[3] = {-1, 0, 0};
  const auto chains = [&] {
    std::vector<std::unique_ptr<eitems::Chain>> ch;
    for (int k = 0; k < 2; ++k) {  // looking east, and west
      auto c = std::make_unique<eitems::Chain>();
      c->name = "c", c->chain = 5 + k, c->layout = 1, c->cam.factor = 1, c->cam.sun[1] = 1;
      Look(c->cam.planes, k ? west : east, 0, 0.7, zero);
      c->meta = {{"t3", "3"}, {"t4", "4"}, {"t8", "8"}, {"sub", "s"}, {"foreign", "0"}, {"watch", "7"}};
      for (uint32_t b = 10; b < 15; ++b) {
        const uint32_t n = b == 12 || (b == 10 || b == 14) == !k;
        c->draws.push_back({0, n, b, (b - 10) * 32});
        if (n) c->recs[b] = n;
      }
      eitems::Aux a;
      a.x = 1, a.stride = 32, a.cb0.assign(64, 0), a.list.assign(32, 0), a.cb0[48] = 1, a.list[24] = 2;  // type 2: ground details, anywhere
      c->aux.push_back(a);
      c->near3.push_back({0, 1});
      ch.push_back(std::move(c));
    }
    return ch;
  };
  auto ch = chains();
  eitems::Made m, off;
  const std::string why = eitems::MakeList(s, ch, m, 250, nullptr, true);
  eilist::List l;
  const bool made = why.empty() && !eitems::ListOf(m, l) && eitems::MakeList(s, ch, off, 250).empty() && !off.view.On();
  if (!made || !m.noView.empty()) printf("   %s | %s\n", why.c_str(), m.noView.c_str());
  eiview::Mask e, w;
  eiview::Touched(ch[0]->cam.planes, zero, e), eiview::Touched(ch[1]->cam.planes, zero, w);
  const auto hid = [&](uint32_t place, const eiview::Mask& see) { return l.view.At(place) && !l.view.mask[l.view.At(place) - 1].Meets(see); };
  Check(made && !l.proven && l.view.places.size() == 4 && !l.view.At(16) && !hid(0, e) && hid(0, w) && hid(8, e) && !hid(8, w) && hid(24, e) && !hid(24, w),
        "empty items view: a list's places are hidden from the side they are on, a child from its parent's, and the ground details' never");
  Check(made && !l.view.Harmless(0) && !l.view.Harmless(1) && l.view.Harmless(2) && !l.view.Harmless(3) && !l.view.Harmless(5), "empty items view: ... with its own list of the types another producer may bring");
  ch[0]->draws[1].count = 1, ch[0]->recs[11] = 1;  // the west's draw has a count while the view looks east
  eitems::Made bad;
  const bool still = eitems::MakeList(s, ch, bad, 250, nullptr, true).empty();
  Check(still && !bad.view.On() && bad.noView.find("not empty") != std::string::npos, "empty items view: a recording that contradicts the masks leaves the list without them");
  ch = chains(), ch[1]->near3.push_back({1, 9});  // its instances are not in the recordings
  eitems::Made part;
  const std::string p = eitems::MakeList(s, ch, part, 250, nullptr, true);
  // Until 2026-12-22 the whole list failed here; now that recording is left out alone (MakeList), its blocks and camera with it, and the masks are the other's.
  const bool other = p.empty() && part.used == 1 && part.left.find("a block whose instances are not whole") != std::string::npos && part.view.On() && part.view.cams.size() == 1;
  ch = chains();
  for (auto& c : ch) c->near3.push_back({1, 9});
  eitems::Made whole;
  Check(other && !eitems::MakeList(s, ch, whole, 250, nullptr, true).empty() && !whole.view.On(), "empty items view: ... a recording with a block that was not read whole is left out of the masks too; none when all are so");
  // the way ahead: standing and slow, yes; fast, no. Slow, the masks are made for a place ahead on the way: the same as for a camera that stands there
  ch = chains();
  eitems::Path path;
  path.tiers = {25, 250};
  eitems::Made slow, fast, along, stands;
  path.seg[0] = 60, path.viewAt = 30;
  const bool ps = eitems::MakeList(s, ch, slow, 250, &path, true).empty();
  path.seg[0] = 300, path.viewAt = 90;
  bool same = eitems::MakeList(s, ch, along, 250, &path, true).empty() && along.view.p0.lodZero[0] == 90;
  path.lodZero[0] = 90, path.seg[0] = 0, path.viewAt = 0;
  same = same && eitems::MakeList(s, ch, stands, 250, &path, true).empty() && along.view.On() && along.view.places.size() == stands.view.places.size() && along.view.mask == stands.view.mask;
  Cam on = ch[0]->cam;
  const auto holds = [&](float x) { return on.lodZero[0] = x, !eiview::Holds(along.view, on); };
  same = same && holds(0) && holds(189) && !holds(191) && !holds(-11);
  path.lodZero[0] = 0, path.seg[0] = 3000, path.viewAt = -1;
  const bool pf = eitems::MakeList(s, ch, fast, 250, &path, true).empty();
  Check(ps && slow.view.On() && pf && !fast.view.On(), "empty items view: along a path only when the lever names a place for the masks");
  Check(same, "empty items view: ... a place ahead has the masks of a camera that stands there, and they are used within 100 m of it only");
  // a chain's camera, and a block that comes later
  Cam c = ch[0]->cam;
  const bool here = !eiview::Holds(l.view, c);
  c.lodZero[0] = 99;
  const bool near1 = !eiview::Holds(l.view, c);
  c.lodZero[0] = 101;
  const bool gone = eiview::Holds(l.view, c) != nullptr;
  c = ch[0]->cam, c.sun[0] = 1;
  const bool sun = eiview::Holds(l.view, c) != nullptr;
  c = ch[0]->cam, c.ortho = 2;
  const bool cascade = eiview::Holds(l.view, c) != nullptr;
  c = ch[0]->cam, c.origin[2] = 1;
  const bool moved = eiview::Holds(l.view, c) != nullptr;
  c = ch[0]->cam, c.lodZero[1] = NAN;
  Check(here && near1 && gone && sun && cascade && moved && eiview::Holds(l.view, c), "empty items view: the masks hold within 100 m of their camera, not for a longer shadow, a cascade or another origin");
  const auto fits = [&](float x, uint32_t type, size_t words = 8) {
    std::vector<uint32_t> i;
    inst(i, x, type);
    return eilist::FitsView(l, blk[1], i.data(), words);
  };
  Check(fits(5000, 0) && !fits(-5000, 0) && fits(-5000, 1) && !fits(5000, 1) && !fits(5000, 3) && fits(-5000, 2) && !fits(5000, 0, 4),
        "empty items view: a block DCS writes later keeps them only if its objects lie where the masks have them");
}
#include "empty_item_cells_test.h"  // the cascade part
// notes/empty-items-flight.md: the proof along a path, its tiers and the origin's slack.
void Flight() {
  using namespace eoracle;
  // the least distance from a segment to a box, against a fine walk along the segment
  {
    uint32_t seed = 12345;
    auto rnd = [&](double a, double b) {
      seed = seed * 1664525u + 1013904223u;
      return a + (b - a) * ((seed >> 8) / 16777216.0);
    };
    bool ok = true;
    for (int n = 0; n < 2000 && ok; ++n) {
      double a[3], d[3], lo[3], hi[3];
      for (int k = 0; k < 3; ++k) {
        a[k] = rnd(-500, 500), d[k] = n % 7 == 0 && k == 1 ? 0 : rnd(-800, 800), lo[k] = rnd(-300, 300), hi[k] = lo[k] + rnd(0, 200);
      }
      if (n % 11 == 0) d[0] = d[1] = d[2] = 0;  // a point
      const double got = eregion::SegBoxMin(a, d, lo, hi);
      double walk = HUGE_VAL, len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
      for (int i = 0; i <= 4000; ++i) {
        double s2 = 0;
        for (int k = 0; k < 3; ++k) {
          const double z = a[k] + d[k] * i / 4000.0, e = z < lo[k] ? lo[k] - z : (z > hi[k] ? z - hi[k] : 0.0);
          s2 += e * e;
        }
        walk = (std::min)(walk, std::sqrt(s2));
      }
      ok = got <= walk + 1e-9 && got >= walk - len / 4000.0 - 1e-6;
    }
    const double nan[3] = {NAN, 0, 0}, z[3] = {0, 0, 0}, one[3] = {1, 1, 1};
    Check(ok && eregion::SegBoxMin(nan, z, z, one) == 0, "empty items flight: the least distance from a path to a box is exact, and 0 for no number");
  }
  // one type, two levels: near (q 0-50, bucket 10) and far (50 on, bucket 11); scale 1, factor 1, so q is the distance
  Obj ob[2] = {};
  Lod ls[2] = {};
  ob[0].lodCount = 2, ob[0].lodStart = 0, ob[0].lightIndex = -1, ob[0].lodsMaxFar = 1e6f;
  ob[1].lodCount = 0, ob[1].lightIndex = -1;
  ls[0].d[3] = 50, ls[0].mask = 2, ls[0].iFragment = 10;
  ls[1].d[0] = 50, ls[1].d[3] = 1e9f, ls[1].mask = 2, ls[1].iFragment = 11;
  Tables t;
  t.obj = ob, t.nObj = 2, t.lod = ls, t.nLod = 2;
  auto rec = [](float x, float y, float z) {
    Rec r;
    r.type = 0, r.sMin = r.sMax = 1, r.zMax = 1, r.anyNo8 = true;
    r.pMin[0] = r.pMax[0] = x, r.pMin[1] = r.pMax[1] = y, r.pMin[2] = r.pMax[2] = z;
    return r;
  };
  Cam cam;
  cam.factor = 1, cam.origin[0] = 6400, cam.origin[2] = -128;  // lodZero (0 0 0) relative to it
  const Block blk{{6400, 0, -128}, 1, 1};
  eregion::Tests band;
  band.frustum = false;
  auto nearLevel = [&](const Rec& r, double move, double sx, double slack = 0) {
    eregion::Region g{move, 0, 0};
    g.seg[0] = sx, g.originSlack = slack;
    Result o;
    eregion::EvalRecRegion(t, cam, g, blk, r, o, band);
    return o.Possible(10);
  };
  // an instance 310 m beside the middle of a 1 km path: its near level is empty from anywhere within 250 m of the path, not from 300 m
  const Rec side = rec(500, 0, 310);
  Check(!nearLevel(side, 0, 0) && !nearLevel(side, 250, 1000) && nearLevel(side, 265, 1000) && !nearLevel(rec(1600, 0, 0), 25, 1000) && nearLevel(rec(1060, 0, 0), 25, 1000),
        "empty items flight: along a path the proof asks the least distance over all of it, and the most at its ends");
  // soundness: every point within `move` of the path, as the GPU sees it, fills nothing the path's proof calls empty
  {
    bool sound = true;
    uint32_t seed = 99;
    auto rnd = [&](double a, double b) {
      seed = seed * 1664525u + 1013904223u;
      return a + (b - a) * ((seed >> 8) / 16777216.0);
    };
    for (int n = 0; n < 3000 && sound; ++n) {
      const Rec r = rec(static_cast<float>(rnd(-200, 1300)), static_cast<float>(rnd(-50, 50)), static_cast<float>(rnd(-400, 400)));
      const double move = rnd(0, 120), len = rnd(0, 1000);
      const double tt = rnd(0, 1), ox = rnd(-move, move) * 0.57, oz = rnd(-move, move) * 0.57;
      Cam at = cam;
      at.lodZero[0] = static_cast<float>(tt * len + ox), at.lodZero[2] = static_cast<float>(oz);
      at.origin[0] = cam.origin[0] + 64.0f * static_cast<float>(static_cast<int>(rnd(-3, 3)));  // another origin, the camera's place in the world kept
      at.lodZero[0] -= at.origin[0] - cam.origin[0];
      Result point, path;
      EvalRec(t, at, blk, r, point);
      eregion::Region g{move, 0, 0};
      g.seg[0] = len, g.originSlack = 256;
      eregion::EvalRecRegion(t, cam, g, blk, r, path, band);
      for (uint32_t b : {10u, 11u}) sound = sound && (!point.Possible(b) || path.Possible(b));
    }
    Check(sound, "empty items flight: a camera anywhere within the radius of the path, under another origin within the slack, fills only what the proof allows");
  }
  // a way that turns: the same for a camera anywhere within the radius of any of its pieces. A proof that forgets the pieces behind the first is seen
  {
    bool sound = true, forgot = false;
    uint32_t seed = 7;
    auto rnd = [&](double a, double b) {
      seed = seed * 1664525u + 1013904223u;
      return a + (b - a) * ((seed >> 8) / 16777216.0);
    };
    for (int n = 0; n < 6000 && sound; ++n) {
      std::vector<eiway::Pos> pos;
      const double w = rnd(0.02, 0.5) * (n % 2 ? 1 : -1), v = 60, h = rnd(-3, 3), up = rnd(-10, 10);
      for (int i = -4; i <= 0; ++i) pos.push_back({static_cast<double>(i), {v / w * (std::sin(w * i + h) - std::sin(h)), up * i, v / w * (std::cos(h) - std::cos(w * i + h))}});
      eiway::Way way;
      const bool known = eiway::WayAhead(pos, rnd(6, 20), 8000, 1, way);
      const Rec r = rec(static_cast<float>(rnd(-500, 500)), static_cast<float>(rnd(-60, 60)), static_cast<float>(rnd(-500, 500)));
      const double move = rnd(0, 60), tt = rnd(0, 1);
      const int j = static_cast<int>(rnd(0, way.bend.n + 0.999)) - 1;  // the piece
      Cam at = cam;
      at.origin[0] = cam.origin[0] + 64.0f * static_cast<float>(static_cast<int>(rnd(-3, 3)));
      for (int k = 0; k < 3; ++k) {
        const double from = j < 0 ? 0 : j == 0 ? way.seg[k] : way.bend.at[j - 1][k], to = j < 0 ? way.seg[k] : way.bend.at[j][k];
        at.lodZero[k] = static_cast<float>(from + tt * (to - from) + rnd(-move, move) * 0.57 - (static_cast<double>(at.origin[k]) - cam.origin[k]));
      }
      Result point, path, first;
      EvalRec(t, at, blk, r, point);
      eregion::Region g{move, 0, 0};
      g.Along(way), g.originSlack = 256;
      eregion::EvalRecRegion(t, cam, g, blk, r, path, band);
      g.bend = {};
      eregion::EvalRecRegion(t, cam, g, blk, r, first, band);
      sound = known && way.bend.n > 0;
      for (uint32_t b : {10u, 11u}) sound = sound && (!point.Possible(b) || path.Possible(b)), forgot = forgot || (point.Possible(b) && !first.Possible(b));
    }
    Check(sound && forgot, "empty items flight: ... and anywhere within the radius of a way that turns, on each of its pieces");
  }
  // where the aircraft goes: along its turn, the other way round when it reverses, straight on when it rolls out; a jump of the camera is no turn
  {
    std::vector<eiway::Pos> pos;
    double head = 0.4, x = 100, z = -50, time = 0;
    const double v = 250;
    const auto on = [&](double deg, double sec) {  // flown on in small steps, a look a second
      const double w = deg / 57.29577951308232;
      for (int i = 0; i < static_cast<int>(sec * 100 + 0.5); ++i) {
        head += w * 0.005, x += v * 0.01 * std::cos(head), z += v * 0.01 * std::sin(head), head += w * 0.005, time += 0.01;
        if (i % 100 == 99) pos.push_back({time, {x, 200, z}});
      }
      while (time - pos.front().t > 4.5) pos.erase(pos.begin());
    };
    const auto miss = [&](const eiway::Way& w, double deg, double sec) {  // the farthest the aircraft, turning on at deg for sec, comes from the way
      eilist::Cam c;
      for (int k = 0; k < 3; ++k) c.path[k] = static_cast<float>(w.seg[k]);
      c.bend = w.bend, c.slack = 1;
      double most = 0, h = head, px = 0, pz = 0;
      for (double s = 0; s < sec; s += 0.05) {
        eilist::CamKey k;
        k.lodZero[0] = static_cast<float>(px), k.lodZero[2] = static_cast<float>(pz);
        most = (std::max)(most, eilist::CamDist(k, c));
        h += deg / 57.29577951308232 * 0.025, px += v * 0.05 * std::cos(h), pz += v * 0.05 * std::sin(h), h += deg / 57.29577951308232 * 0.025;
      }
      return most;
    };
    // by the pieces' shape alone: the first one begins on the arc and ends a little outside, so its middle is three quarters of the arc's height inside; and 5 m for the rate
    const auto shape = [&](const eiway::Way& way, double deg) { return 0.75 * v / (std::fabs(deg) / 57.29577951308232) * (1 - std::cos(0.5 * std::fabs(way.turn) * way.len / way.speed / (way.bend.n + 1))) + 5; };
    eiway::Way w, s;
    bool arcs = true, near1 = true, better = true;
    for (const double deg : {1.0, 3.0, 6.0, 10.0, -6.0}) {
      on(deg, 6);
      arcs = arcs && eiway::WayAhead(pos, 15, 8000, 1, w) && std::fabs(w.turn * 57.29577951308232 - deg) < 0.05 * std::fabs(deg) && w.bend.n >= 1 && w.bend.n <= eregion::kBends && std::fabs(w.speed - v) < 0.02 * v;
      eiway::WayAhead(pos, 15, 8000, 1, s, false);
      const double a = miss(w, deg, 15), b = miss(s, deg, 15);
      near1 = near1 && a < shape(w, deg), better = better && b > 4 * a && !s.bend.n && s.turn == 0;
      if (a >= shape(w, deg) || b <= 4 * a) printf("   %.0f deg/s: %.0f m off the turn's way, %.0f off the straight one\n", deg, a, b);
    }
    Check(arcs && near1 && better, "empty items flight: in a turn of 1 to 10 deg/s the way ahead is the turn's for 15 s, as near as its pieces can be; the straight one is left by four times as much and more");
    on(6, 6), on(-6, 1);
    const bool between = eiway::WayAhead(pos, 15, 8000, 1, w) && w.turn > -0.1;  // half and half: whatever it says, the next look does better
    on(-6, 4);
    const bool other = eiway::WayAhead(pos, 15, 8000, 1, w) && w.turn < -0.1 && miss(w, -6, 15) < shape(w, -6);
    on(0, 5);
    const bool level = eiway::WayAhead(pos, 15, 8000, 1, w) && w.turn == 0 && !w.bend.n && std::fabs(w.len - 3750) < 1 && miss(w, 0, 15) < 5;
    Check(between && other && level, "empty items flight: a turn the other way is followed within 5 s, and straight again the way is one straight piece");
    for (auto& p : pos) p.p[0] += p.t < time - 2.5 ? 40000 : 0;
    const bool jump = eiway::WayAhead(pos, 15, 8000, 1, w) && w.turn == 0;
    on(20, 6);
    const bool round = eiway::WayAhead(pos, 60, 8000, 1, w) && w.bend.n == eregion::kBends && w.len < 2 * 3.1416 * 250 / 0.349 * 1.03;  // at most once round
    std::vector<eiway::Pos> one = {pos.back()};
    const bool none = !eiway::WayAhead(one, 15, 8000, 1, w);
    for (auto& p : pos) p.p[0] = 5, p.p[2] = 6;
    const bool stands = eiway::WayAhead(pos, 15, 8000, 1, w) && !w.len && !w.bend.n;
    pos.back().p[0] = NAN;
    const bool nan = eiway::WayAhead(pos, 15, 8000, 1, w) && !w.len;
    Check(jump && round && none && stands && nan, "empty items flight: a jump of the camera is no turn, a way goes round once at most, and a camera that stands has a point");
  }
  // the list along a path: tiers, the blocks of all recordings, the origin's slack
  eitems::Session s;
  const Block blks[2] = {Block{{6400, 0, -128}, 1, 1}, Block{{6400, 0, -128}, 1, 1}};
  auto tab = [&](const char* n, const void* p, size_t b) { s.tab[n].assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + b); };
  SubObj none{};
  tab("3", ob, sizeof(ob)), tab("4", ls, sizeof(ls)), tab("8", blks, sizeof(blks)), tab("s", &none, 0);
  auto inst = [&](uint64_t fetch, float x, float z) {  // one instance, the simple layout: type, place, X axis (scale 1)
    std::vector<uint32_t> w(8, 0);
    w[0] = 0, memcpy(&w[1], &x, 4), memcpy(&w[3], &z, 4);
    const float one = 1;
    memcpy(&w[4], &one, 4);
    s.pool[fetch] = w;
  };
  inst(1, 500, 310);  // block 0: beside the path
  inst(2, 9000, 0);   // block 1: far ahead, known only to the second recording
  std::vector<std::unique_ptr<eitems::Chain>> ch;
  for (int k = 0; k < 2; ++k) {
    auto c = std::make_unique<eitems::Chain>();
    c->name = "c" + std::to_string(k), c->chain = k, c->layout = 0, c->cam = cam;
    c->meta = {{"t3", "3"}, {"t4", "4"}, {"t8", "8"}, {"sub", "s"}, {"foreign", "0"}, {"watch", "7"}};
    c->draws.push_back({0, 0, 10, 0}), c->draws.push_back({0, 0, 11, 32});
    c->near3.push_back({0, 1});
    if (k) c->near3.push_back({1, 2});
    ch.push_back(std::move(c));
  }
  eitems::Path p;
  memcpy(p.origin, cam.origin, 12);
  p.seg[0] = 1000, p.tiers = {25, 50, 100, 250, 500};
  eitems::Made m;
  const std::string why = eitems::MakeList(s, ch, m, 250, &p);
  eilist::List l;
  const char* read = why.empty() ? eitems::ListOf(m, l) : "not made";
  if (read) printf("   %s %s\n", why.c_str(), read);
  Check(!read && l.Proven(0) && !l.Proven(8) && l.reach[0] == 250 && l.move == 250 && l.cams.size() == 1 && l.cams[0].path[0] == 1000 && l.cams[0].slack == eilist::kOriginSlack &&
            (l.cams[0].blocks[0] & 3u) == 3u,
        "empty items flight: a list along the way, each place with the largest tier its proof holds for, one camera for recordings of one zoom, with the blocks of all of them");
  Check(l.ProvenAt(0, 250) && !l.ProvenAt(0, 251) && !l.ProvenAt(8, 0), "empty items flight: a place is left out only up to its reach");
  // used: by the distance from the path, also under another origin
  const uint32_t listed[] = {0, 1};
  auto use = [&](float x, float z, float ox, double* d) {
    eilist::CamKey k = eitems::CamOf(*ch[0]).k;
    k.origin[0] = cam.origin[0] + ox, k.lodZero[0] = x - ox, k.lodZero[2] = z;
    std::vector<uint32_t> bad(8, 0), fits;
    return eilist::Usable(l, k, 0, listed, 2, bad, fits, d);
  };
  double d1 = -1, d2 = -1, d3 = -1;
  const bool u1 = use(600, 100, 0, &d1) == eilist::kOk && std::fabs(d1 - 100) < 1e-3;
  const bool u2 = use(600, 100, 128, &d2) == eilist::kOk && std::fabs(d2 - 100) < 1e-3;
  const bool u3 = use(1200, 0, 0, &d3) == eilist::kOk && std::fabs(d3 - 200) < 1e-3;
  Check(u1 && u2 && u3 && use(600, 300, 0, nullptr) == eilist::kCell && use(600, 0, 40000, nullptr) == eilist::kOrigin,
        "empty items flight: a chain may use it by its distance from the path, under another origin within 20 km");
  // a block written later, judged at each place's reach: one that fills the near level from 100 m of the path does not fit the place of reach 250
  {
    const eoracle::Block nb{{6400, 0, -128}, 1, 1};
    auto fitsAt = [&](float x, float z) {
      std::vector<uint32_t> w(8, 0);
      const float one = 1;
      memcpy(&w[1], &x, 4), memcpy(&w[3], &z, 4), memcpy(&w[4], &one, 4);
      return eilist::Fits(l, nb, w.data(), w.size());
    };
    Check(fitsAt(500, 400) && !fitsAt(500, 280) && !fitsAt(-260, 0) && fitsAt(1400, 0), "empty items flight: a new block is judged at each proven place's own reach around the path");
  }
  // a list along a way that turns: its pieces come through the file, and the distance is the one from the nearest piece
  {
    eitems::Path q = p;
    q.seg[0] = 1000, q.bend.n = 2, q.bend.at[0][0] = 1000, q.bend.at[0][2] = 1000, q.bend.at[1][0] = 0, q.bend.at[1][2] = 1000;  // round the instance: 310 m from the first piece, 500 from the second
    eitems::Made mb;
    eilist::List lb;
    const bool made = eitems::MakeList(s, ch, mb, 250, &q).empty() && !eitems::ListOf(mb, lb);
    const auto from = [&](float x, float z, double* d) {
      eilist::CamKey k = eitems::CamOf(*ch[0]).k;
      k.lodZero[0] = x, k.lodZero[2] = z;
      std::vector<uint32_t> bad(8, 0), fits;
      return eilist::Usable(lb, k, 0, listed, 2, bad, fits, d);
    };
    double a = -1, b = -1;
    const bool there = made && lb.cams.size() == 1 && eregion::Same(lb.cams[0].bend, q.bend) && lb.reach[0] == 250;
    const bool on = there && from(1100, 600, &a) == eilist::kOk && std::fabs(a - 100) < 1e-3 && from(200, 1200, &b) == eilist::kOk && std::fabs(b - 200) < 1e-3 && from(500, 600, nullptr) == eilist::kCell;
    Check(there && on && std::fabs(eilist::WayLen(lb.cams[0]) - 3000) < 1e-3, "empty items flight: a list along a way that turns holds by the distance from the nearest of its pieces, also read back from its file");
    eilist::CamKey k = eitems::CamOf(*ch[0]).k;
    k.lodZero[0] = 900, k.lodZero[2] = 990;
    Check(there && std::fabs(eilist::WayGone(k, lb.cams[0]) - 0.7) < 1e-3, "empty items flight: ... and how much of it is flown counts all pieces");
    // a new block is judged along all pieces: one beside the last piece only
    std::vector<uint32_t> w(8, 0);
    const float bx = 300, bz = 1200, unit = 1;
    memcpy(&w[1], &bx, 4), memcpy(&w[3], &bz, 4), memcpy(&w[4], &unit, 4);
    const eoracle::Block nb{{6400, 0, -128}, 1, 1};
    Check(there && !eilist::Fits(lb, nb, w.data(), w.size()) && eilist::Fits(l, nb, w.data(), w.size()), "empty items flight: ... and a new block beside a later piece does not fit it");
    // broken files: more pieces than there is room for, an end that is no number
    std::vector<uint32_t> file = eilist::Write(mb.gen, mb.places, mb.cams, mb.harmless, mb.roles, mb.tab, mb.move);
    const size_t at = eilist::kHead + mb.places.size() * 3 + 15;
    std::vector<uint32_t> many = file, no = file;
    many[at] = eregion::kBends + 1, no[at + 1] = eilist::AsU(NAN);
    eilist::List x;
    Check(file[1] == eilist::kVersionBent && file[at] == 2 && !eilist::Read(file, x) && eilist::Read(many, x) && eilist::Read(no, x), "empty items flight: a file with too many pieces or an end that is no number is refused");
  }
  // the recordings' own proofs are asked once; a list along another path from them again
  p.seg[0] = 0, p.lodZero[0] = 500, p.lodZero[2] = 200;  // 110 m from the instance: its near level empty up to 60 m around
  eitems::Made m2;
  eilist::List l2;
  const bool again = eitems::MakeList(s, ch, m2, 250, &p).empty() && !eitems::ListOf(m2, l2) && l2.Proven(0) && l2.reach[0] == 50 && !l2.cams[0].path[0];
  Check(again && ch[0]->sane && ch[1]->sane, "empty items flight: the next list along the way comes from the same recordings");
  // a version 4 list (the measurement's files) still reads, with the radius given
  {
    std::vector<uint32_t> w = {eilist::kMagic, 4, 7, 1, 1, 1, 1, 0, 0, 10, 1};
    eilist::CamKey k{};
    k.factor = 1;
    uint32_t kw[10];
    memcpy(kw, &k, 40);
    w.insert(w.end(), kw, kw + 10);
    w.push_back(0), w.push_back(1), w.push_back(0);  // layout, blocks, harmless
    w.push_back(16), w.push_back(0), w.push_back(0);
    w.insert(w.end(), 16, 0u);
    eilist::List v4;
    Check(!eilist::Read(w, v4, 25) && v4.Proven(0) && v4.reach[0] == 25 && v4.move == 25 && !v4.cams[0].slack, "empty items flight: a list of version 4 is read with its one radius");
  }
}
constexpr uint32_t kBAux = 0xFFF00, kBChild = 0xFFF01;  // the aux kernel's and the children's buckets (not LOD buckets)
}
void FixtureTests(Dev& D, ID3D11ComputeShader* cs, Variant v, const char* root);
void LiveTests(Dev& D, ID3D11ComputeShader* cs) {
  using namespace eolt;
  std::mt19937 g(77);
  Scene s = Make(g, kSimple, false, 0);
  for (Obj& o : s.obj) o.subCount = 0;  // no parents: the children are the stand-in's records only
  const UINT nInst = static_cast<UINT>(s.t7.size() / 8);
  const UINT cap = 1u << 17;
  ID3D11Buffer* bObj = D.Structured(64, (UINT)s.obj.size(), s.obj.data(), false);
  ID3D11Buffer* bLod = D.Structured(48, (UINT)s.lod.size(), s.lod.data(), false);
  ID3D11Buffer* bT7 = D.Structured(32, nInst, s.t7.data(), false);
  ID3D11Buffer* bT8 = D.Structured(20, (UINT)s.blocks.size(), s.blocks.data(), false);
  ID3D11Buffer* bT9 = D.Structured(4, (UINT)s.list.size(), s.list.data(), false);
  ID3D11Buffer* bA0 = D.Structured(4, 16, nullptr, false);
  ID3D11Buffer* bA2 = D.Structured(32, 16, nullptr, false);
  ID3D11Buffer* bL6 = D.Structured(120, 4, nullptr, false);
  ID3D11Buffer* bAux52 = D.Structured(52, 23, nullptr, false);  // S15 / S71's t7
  ID3D11Buffer* bL4a = D.Structured(4, 423, nullptr, false);     // S125's t8
  ID3D11Buffer* bL4b = D.Structured(4, 102, nullptr, false);     // S125's t9
  ID3D11Buffer* uSums = D.Typed(8, true);
  ID3D11Buffer* uMain = D.Structured(64, cap, nullptr, true);
  ID3D11Buffer* uPar = D.Structured(64, 1024, nullptr, true);
  ID3D11Buffer* uAir = D.Structured(32, 1024, nullptr, true);
  ID3D11Buffer* uOmni = D.Structured(48, 1024, nullptr, true);
  ID3D11Buffer* uSpot = D.Structured(80, 1024, nullptr, true);
  ID3D11Buffer* uLc = D.Typed(4, true);
  uint32_t cb0[4] = {cap, 1024, 0, 0};
  uint8_t cb1[51 * 16] = {};
  ID3D11Buffer* c0 = D.Cb(cb0, 16);
  ID3D11Buffer* c1 = D.Cb(cb1, sizeof(cb1));
  ID3D11Buffer* c10 = D.Cb(s.cb10, 800);
  ID3D11Buffer* c11 = D.Cb(s.cb11, 63 * 16);
  D3D11_TEXTURE2D_DESC td{1, 1, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  float px[4] = {1, 1, 1, 1};
  D3D11_SUBRESOURCE_DATA tsd{px, 16, 16};
  ID3D11Texture2D* tex = nullptr;
  D.d->CreateTexture2D(&td, &tsd, &tex);
  ID3D11ShaderResourceView* tv = nullptr;
  if (tex) D.d->CreateShaderResourceView(tex, nullptr, &tv);
  ID3D11ShaderResourceView* srv[10] = {D.Srv(bA0, 16), D.Srv(bA0, 16), D.Srv(bA2, 16), D.Srv(bObj, (UINT)s.obj.size()),
                                       D.Srv(bLod, (UINT)s.lod.size()), tv, D.Srv(bL6, 4), D.Srv(bT7, nInst),
                                       D.Srv(bT8, (UINT)s.blocks.size()), D.Srv(bT9, (UINT)s.list.size())};
  ID3D11ShaderResourceView* aux52 = D.Srv(bAux52, 23);
  ID3D11ShaderResourceView* s125[3] = {D.Srv(bT7, nInst), D.Srv(bL4a, 423), D.Srv(bL4b, 102)};
  ID3D11UnorderedAccessView* uav[7] = {D.Uav(uSums, 8, DXGI_FORMAT_R32_UINT), D.Uav(uMain, cap), D.Uav(uPar, 1024),
                                       D.Uav(uAir, 1024), D.Uav(uOmni, 1024), D.Uav(uSpot, 1024), D.Uav(uLc, 4, DXGI_FORMAT_R32_UINT)};
  ID3D11Buffer* cbs[12] = {c0, c1, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, c10, c11};
  // keys off: the observer does nothing
  eolive::g_on = false;
  eolive::ReleaseAll();
  D.c->CSSetShader(cs, nullptr, 0);
  D.c->CSSetShaderResources(0, 10, srv);
  D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
  D.c->CSSetConstantBuffers(0, 12, cbs);
  eolive::ObsDispatch(D.c, cs, (UINT)s.list.size(), 1, 1);
  Check(eolive::g_kind.empty() && eolive::g_cur < 0 && !eolive::ObsOnSet(D.c, cs),
        "empty oracle live: EmptyOracle 0: the observer classifies nothing and captures nothing");
  // stand-ins: an appender (n records of one bucket into u1, counted in u0[0]), a no-op
  std::string err;
  auto make = [&](const std::string& src, const char* name) {
    std::vector<uint8_t> code;
    ID3D11ComputeShader* k = nullptr;
    if (chainfast::Compile(src.c_str(), name, code, &err)) D.d->CreateComputeShader(code.data(), code.size(), nullptr, &k);
    if (!k) printf("  empty oracle live: stand-in %s: %s\n", name, err.c_str());
    return k;
  };
  auto appender = [&](uint32_t bucket, uint32_t n, const char* name) {
    char src[640];
    snprintf(src, sizeof(src),
             "RWBuffer<uint> sums : register(u0); struct R { uint w[16]; }; RWStructuredBuffer<R> mainB : register(u1);\n"
             "[numthreads(1,1,1)] void main() { uint o; InterlockedAdd(sums[0], %uu, o);\n"
             "  for (uint i = 0; i < %uu; ++i) { R r = (R)0; r.w[0] = %uu | 0xff000000u; mainB[o + i] = r; } }",
             n, n, bucket);
    return make(src, name);
  };
  ID3D11ComputeShader* auxCs = appender(kBAux, 2, "qv_eo_aux_s71");
  ID3D11ComputeShader* childCs = appender(kBChild, 3, "qv_eo_child_s18");
  ID3D11ComputeShader* s125Cs = make("[numthreads(2,1,1)] void main() {}", "qv_eo_s125");  // distinct bytecode per stand-in
  ID3D11ComputeShader* asubCs = make("[numthreads(1,1,1)] void main() {}", "qv_eo_asub_standin");
  ID3D11ComputeShader* otherCs = make("RWBuffer<uint> o : register(u7); [numthreads(1,1,1)] void main() { o[0] = 1; }", "qv_eo_other");
  ID3D11Buffer* sa0 = D.Structured(64, 4, nullptr, false);
  std::vector<SubObj> subTab(4);
  for (int i = 0; i < 4; ++i) subTab[i].subobject = i;
  ID3D11Buffer* sa1 = D.Structured(76, 4, subTab.data(), false);
  ID3D11Buffer* sa3 = D.Typed(4, false);
  ID3D11Buffer* ua3 = D.Structured(4, 4, nullptr, true);
  ID3D11Buffer* ua1 = D.Structured(64, 4, nullptr, true);
  ID3D11Buffer* ua2 = D.Structured(64, 4, nullptr, true);
  ID3D11ShaderResourceView* asrv[5] = {D.Srv(sa0, 4), D.Srv(sa1, 4), D.Srv(sa0, 4), D.Srv(sa3, 4, DXGI_FORMAT_R32_FLOAT),
                                       D.Srv(sa3, 4, DXGI_FORMAT_R32_UINT)};
  ID3D11UnorderedAccessView* auav[4] = {D.Uav(uSums, 8, DXGI_FORMAT_R32_UINT), D.Uav(ua1, 4), D.Uav(ua2, 4), D.Uav(ua3, 4)};
  const bool standins = auxCs && childCs && s125Cs && asubCs && otherCs;
  Check(standins, "empty oracle live: the chain stand-ins compile");
  if (!standins) return;
  // one chain as DCS runs it; stale = the hook reports another object than the bound one; asub = run addsubobjects
  auto chain = [&](bool stale, bool asub, bool aux = true) {
    const UINT zero4[4] = {0, 0, 0, 0};
    D.c->ClearUnorderedAccessViewUint(uav[0], zero4);
    for (int b = 0; b < 6; ++b) eolive::ObsOnSet(D.c, otherCs), eolive::ObsOnSet(D.c, cs);  // DCS binds a lot
    D.c->CSSetShader(cs, nullptr, 0);
    D.c->CSSetShaderResources(0, 10, srv);
    D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
    D.c->CSSetConstantBuffers(0, 12, cbs);
    eolive::ObsDispatch(D.c, stale ? asubCs : cs, (UINT)s.list.size(), 1, 1);
    D.c->Dispatch((UINT)s.list.size(), 1, 1);
    if (aux) {
    // S15 / S71: only t7 rebound (52-byte); the Parse's t8 / t9 stay bound
    D.c->CSSetShader(auxCs, nullptr, 0);
    D.c->CSSetShaderResources(7, 1, &aux52);
    eolive::ObsOnSet(D.c, auxCs);
    eolive::ObsDispatch(D.c, stale ? cs : auxCs, 1, 1, 1);
    D.c->Dispatch(1, 1, 1);
    // S125: t7 32-byte, t8 / t9 4-byte lists
    D.c->CSSetShader(s125Cs, nullptr, 0);
    D.c->CSSetShaderResources(7, 3, s125);
    eolive::ObsOnSet(D.c, s125Cs);
    eolive::ObsDispatch(D.c, s125Cs, 1743, 1, 1);
    D.c->Dispatch(3, 1, 1);
    }
    if (asub) {  // S16: (n, 128, 1)
      D.c->CSSetShader(asubCs, nullptr, 0);
      D.c->CSSetShaderResources(0, 5, asrv);
      D.c->CSSetUnorderedAccessViews(0, 4, auav, nullptr);
      eolive::ObsOnSet(D.c, asubCs);
      eolive::ObsDispatch(D.c, stale ? cs : asubCs, 469, 128, 1);
      D.c->Dispatch(1, 1, 1);
    }
    // S18: the children, not through the hook
    D.c->CSSetShader(childCs, nullptr, 0);
    D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
    D.c->Dispatch(1, 1, 1);
  };
  // the counts DCS's later kernels would give: one chain's output
  eolive::g_on = false;
  chain(false, true);
  const std::vector<uint32_t> sums = D.Read(uSums), mainB = D.Read(uMain);
  std::map<uint32_t, uint32_t> cnt;
  for (uint32_t i = 0; i < (std::min)(sums[0], cap); ++i) ++cnt[mainB[i * 16] & 0xffffff];
  Tables t;
  t.obj = s.obj.data(), t.nObj = s.obj.size(), t.lod = s.lod.data(), t.nLod = s.lod.size();
  Result r;
  EvalDispatch(kSimple, t, s.cam, s.list.data(), s.list.size(), (uint32_t)s.list.size(), s.blocks.data(), s.blocks.size(),
               s.t7.data(), nInst, r);
  std::vector<uint32_t> args;
  uint64_t wantEmpty = 0, wantProven = 0;
  std::vector<uint32_t> buckets;
  for (const Lod& Lr : s.lod) buckets.push_back(static_cast<uint32_t>(Lr.iFragment) & 0xffffff);
  buckets.push_back(kBAux), buckets.push_back(kBChild);
  for (uint32_t b : buckets) {
    const uint32_t n = cnt.count(b) ? cnt[b] : 0;
    uint32_t e[8] = {36, n, 0, 0, 0, 0, 0, b};
    args.insert(args.end(), e, e + 8);
    if (!n) ++wantEmpty, wantProven += r.Possible(b) ? 0 : 1;
  }
  ID3D11Buffer* argBuf = nullptr;
  D3D11_BUFFER_DESC ad{static_cast<UINT>(args.size() * 4), D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
  D3D11_SUBRESOURCE_DATA asd{args.data(), 0, 0};
  D.d->CreateBuffer(&ad, &asd, &argBuf);
  const UINT nDraws = static_cast<UINT>(args.size() / 8);
  auto draws = [&](int pass) {
    for (UINT j = 0; j < nDraws; ++j) eolive::OnDraw(D.c, D.d, argBuf, j * 32, pass, 1000);
  };
  // drive the render thread and the worker until the total job count reaches want (or ~2 s)
  auto drain = [&](uint64_t f, uint64_t want) {
    for (int i = 0; i < 1000; ++i) {
      {
        std::lock_guard<std::mutex> lock(eolive::g_aggMu);
        if (eolive::g_total.jobs >= want) return true;
      }
      D.c->Flush();
      eolive::FrameStep(D.c, f);
      eolive::WorkerRun(1e9);
      Sleep(2);
    }
    return false;
  };
  auto window = [&]() {
    std::lock_guard<std::mutex> lock(eolive::g_aggMu);
    eolive::Agg a = eolive::g_agg;
    eolive::g_agg = eolive::Agg{};
    return a;
  };
  auto good = [&](const eolive::Agg& a, int pass, uint64_t jobs) {
    const eolive::PassAgg& p = a.p[pass];
    return a.jobs == jobs && a.incomplete == 0 && a.truncated == 0 && a.noInput == 0 && a.timeouts == 0 &&
           a.parses == jobs && a.simple == jobs && a.unidentified == 0 && a.aux == 2 * jobs && a.asub == jobs &&
           a.noSub == 0 && p.draws == nDraws * jobs && p.empty == wantEmpty * jobs &&
           // the chain has aux producers: nothing proven (exact exclusion); what the instance proof alone says is
           // measured apart (auxRaw: the proven buckets, the aux and child buckets as its false empties)
           p.proven == 0 && p.falseEmpty == 0 && a.feAux == 0 && a.feChild == 0 && a.feOther == 0 &&
           a.auxJobs == jobs && a.auxExcluded == nDraws * jobs && a.auxRawProven == wantProven * jobs &&
           a.auxRawFalse == 2 * jobs && a.auxPredJobs == 0 && a.auxSameT7 == jobs && a.auxListBlocks == 0 &&
           a.auxIdentNone == 2 * jobs && a.countOk == nDraws * jobs && a.countBad == 0;
  };
  // on: one chain per frame
  eolive::g_on = true;
  eolive::g_every = 1;
  eolive::ReleaseAll();
  eolive::g_chainsLast = 1;
  eolive::g_samples = 0;
  bool firstOk = false, kinds = false;
  uint64_t soakBad = 0, stagingAfterFirst = 0, fetchedFirst = 0;
  const int iters = getenv("QV_EOR_SOAK") ? atoi(getenv("QV_EOR_SOAK")) : 40;
  for (int it = 0; it < iters; ++it) {
    const uint64_t f = 6000 + static_cast<uint64_t>(it) * 3;
    eolive::FrameStep(D.c, f);
    if (it == 0) eolive::trace::StartNow();  // the live sequence dump over this frame
    chain(false, true);
    draws(rtm::kPGBuffer);
    eolive::FrameStep(D.c, f + 1);  // ends the capture
    if (it == 0) {
      const std::vector<std::string> tl = eolive::trace::Lines();
      int disps = 0, parse = 0, asub = 0, objs = 0;
      for (const std::string& l : tl) {
        if (l.find(" disp ") != std::string::npos) {
          ++disps;
          if (l.find("fam=parse") != std::string::npos && l.find("t:") != std::string::npos) ++parse;
          if (l.find("fam=asub") != std::string::npos) ++asub;
        }
        if (l.find("trace object ") != std::string::npos) ++objs;
      }
      for (size_t i = 0; i < tl.size() && i < 64; ++i) printf("  %s\n", tl[i].c_str());
      Check(!tl.empty() && eolive::trace::g_state.load() == 2 && parse == 3 && asub == 1 && objs >= 3,
            "empty oracle trace: one frame dumped in order (Parse-family and addsubobjects dispatches with their "
            "strides) plus the classified objects");
      eolive::trace::g_state = 3;
    }
    const bool done = drain(f + 1, static_cast<uint64_t>(it) + 1);
    const eolive::Agg a = window();
    const bool ok = done && good(a, rtm::kPGBuffer, 1);
    if (it == 0) {
      firstOk = ok;
      fetchedFirst = eolive::c_fetchBlocks.load();
      kinds = eolive::g_kind[cs] == eolive::kParseFamily && eolive::g_kind[auxCs] == eolive::kParseFamily &&
              eolive::g_kind[s125Cs] == eolive::kParseFamily && eolive::g_kind[asubCs] == eolive::kAsub;
      printf("  empty oracle live: %u draws, %llu empty, %llu proven (want %llu), false empty aux %llu child %llu other %llu, "
             "count check %llu ok %llu bad, layout simple %llu unidentified %llu, aux %llu asub %llu noSub %llu, "
             "incomplete %llu noInput %llu timeouts %llu, staging %.1f MB\n",
             nDraws, (unsigned long long)a.p[0].empty, (unsigned long long)a.p[0].proven, (unsigned long long)wantProven,
             (unsigned long long)a.feAux, (unsigned long long)a.feChild, (unsigned long long)a.feOther,
             (unsigned long long)a.countOk, (unsigned long long)a.countBad, (unsigned long long)a.simple,
             (unsigned long long)a.unidentified, (unsigned long long)a.aux, (unsigned long long)a.asub,
             (unsigned long long)a.noSub, (unsigned long long)a.incomplete, (unsigned long long)a.noInput,
             (unsigned long long)a.timeouts, eolive::g_staging / 1048576.0);
    } else if (!ok) ++soakBad;
    eolive::FrameStep(D.c, f + 2);  // unmap
    if (it == 0) stagingAfterFirst = eolive::g_staging;
    else if (eolive::g_staging != stagingAfterFirst) ++soakBad;
  }
  printf("  empty oracle live: %d captures, staging %.1f MB after the first and %.1f MB after the last, %llu blocks "
         "fetched for the first, %llu bad\n",
         iters, stagingAfterFirst / 1048576.0, eolive::g_staging / 1048576.0, (unsigned long long)fetchedFirst,
         (unsigned long long)soakBad);
  Check(kinds, "empty oracle live: Parse, the aux kernels (stale t8 / t9 left bound; 4-byte t8 / t9) are the Parse "
               "family, the addsubobjects stand-in dispatched (469, 128, 1) is addsubobjects");
  Check(firstOk && wantProven > 0,
        "empty oracle live: one chain of DCS's shape captured: layout identified by output, the sub-object table read, "
        "every count = the records of its bucket; the chain has aux producers, so nothing is proven (exclusion), and "
        "the instance proof alone (auxRaw) gives the oracle's proven draws and the aux + child buckets as false empties");
  Check(fetchedFirst > 0 && fetchedFirst <= s.list.size(),
        "empty oracle live: the instances come from a fetch of the listed blocks only (never the whole t7)");
  Check(soakBad == 0 && stagingAfterFirst > 0 && eolive::g_staging == stagingAfterFirst,
        "empty oracle live: repeated captures reuse their staging (no growth) and every one is complete and equal");
  {
    uint64_t rb = 0, rc = 0, mr = 0, mc = 0;
    {
      std::lock_guard<std::mutex> lock(eolive::g_aggMu);
      rb = eolive::g_total.blocksRechecked, rc = eolive::g_total.blocksChanged;
      mr = eolive::g_total.mirrorRechecked, mc = eolive::g_total.mirrorChanged;
    }
    printf("  empty oracle live: re-reads over the soak: blocks %llu (changed %llu), mirrors %llu (changed %llu)\n",
           (unsigned long long)rb, (unsigned long long)rc, (unsigned long long)mr, (unsigned long long)mc);
    Check(iters < 10 || (rb > 0 && rc == 0 && mr > 0 && mc == 0),
          "empty oracle live: cached blocks and mirrored tables are really read again and compared (levers audit E2): "
          "re-reads > 0, no change on unchanged data");
  }
  // A block fetch mapped (state 2) when everything is released stays the worker's: its next run takes it, the next frame
  // unmaps it. Before, ReleaseAll cleared only the ready flag: the fetch stayed mapped for good, no block was fetched
  // again and every later job of this group timed out (the intermittent all-zero failure: 0 of 117 proven, fast 0 jobs,
  // 0 of 44 items, self-check, hidden bind). The soak's last FrameStep can map a fetch right before the ReleaseAll below.
  {
    eolive::g_on = false;
    eolive::ReleaseAll();
    eolive::g_fetch.state = 2;  // as the soak may leave it (TakeFetch with no staging only hands it back)
    eolive::g_fetchReady = true;
    eolive::ReleaseAll();
    const bool kept = eolive::g_fetch.state == 2 && eolive::g_fetchReady.load();
    eolive::WorkerRun(1e9);
    const bool taken = eolive::g_fetch.state == 3;
    eolive::FrameStep(D.c, 6990);
    const bool freed = eolive::g_fetch.state == 0;
    eolive::ReleaseAll();
    Check(kept && taken && freed,
          "empty oracle live: a block fetch mapped when everything is released is still taken by the worker and unmapped "
          "(never stranded in state 2: no block would be fetched again)");
  }
  // the same chain without aux producers: the proof counts. The draw arguments are the aux run's, so the aux bucket
  // keeps its count of 2 with no record behind it: proven impossible, a false empty "other" (as it must be). The child
  // bucket stays the one false empty attributed to the children.
  {
    eolive::ReleaseAll();
    eolive::g_on = true;
    eolive::g_every = 1;
    eolive::g_chainsLast = 1;
    eolive::g_samples = 0;
    const uint64_t base = eolive::g_total.jobs;
    eolive::FrameStep(D.c, 7000);
    chain(false, true, false);
    draws(rtm::kPGBuffer);
    eolive::FrameStep(D.c, 7001);
    const bool done = drain(7001, base + 1);
    const eolive::Agg a = window();
    const eolive::PassAgg& p = a.p[rtm::kPGBuffer];
    printf("  empty oracle live: no aux: %llu proven (with aux %llu), false empty %llu (aux %llu child %llu other %llu), "
           "aux jobs %llu\n",
           (unsigned long long)p.proven, (unsigned long long)wantProven, (unsigned long long)p.falseEmpty,
           (unsigned long long)a.feAux, (unsigned long long)a.feChild, (unsigned long long)a.feOther,
           (unsigned long long)a.auxJobs);
    Check(done && a.jobs == 1 && a.auxJobs == 0 && a.aux == 0 && p.proven == wantProven && p.falseEmpty == 2 &&
              a.feChild == 1 && a.feAux == 0 && a.feOther == 1,
          "empty oracle live: a chain without aux producers is proven as before (aux exclusion only where an aux runs)");
    Check(p.opp == p.draws - p.empty && p.opp > 0,
          "empty oracle live: opportunities = the non-empty draws of the evaluated chain (levers audit C2 / E1)");
    eolive::FrameStep(D.c, 7002);
    // a mission event: every reference on DCS's objects goes at the next frame (levers audit E5 / E11)
    cs->AddRef();
    const ULONG refBefore = cs->Release();
    const uint64_t mr0 = eolive::c_missionResets.load();
    eolive::NoteMissionEvent();
    eolive::FrameStep(D.c, 7003);
    cs->AddRef();
    const ULONG refAfter = cs->Release();
    Check(eolive::c_missionResets.load() == mr0 + 1 && eolive::g_kind.empty() && !eolive::g_bc && eolive::g_mirs.empty() &&
              refAfter + 1 == refBefore,
          "empty oracle live: a mission event lets go of DCS's instance buffer, mirrored tables and classified shader "
          "objects (the shader's reference count drops by the one the cache held)");
  }
  // levers audit E10: the chain's inputs seen on the CPU at DCS's own uploads (through the hooked UpdateSubresource, as
  // DCS uploads them right before each chain), the fast proof on its thread from per-block summaries; on the captured
  // chains the CPU inputs equal the GPU's and the fast result equals the oracle's
  {
    eolive::ReleaseAll();
    eolive::g_on = true;
    eolive::g_every = 1;
    eolive::g_chainsLast = 1;
    eolive::g_samples = 0;
    eolive::fastp::g_tscHz = 3e9;
    asubg::g_obsUpload = &eolive::ObsUpload;  // as rt_measure.h TickOracle sets it
    auto* const savedCtx = chainfast::g_ctx;
    chainfast::g_ctx = D.c;  // the upload capture reports DCS's context only
    eolive::FastStart();
    using namespace eolive::fastp;
    for (auto* cc : {&c_cpuT9Same, &c_cpuT9Diff, &c_cpuT9Missing, &c_cpuCbSame, &c_cpuCbDiff, &c_fastSame, &c_fastDiff,
                     &c_fastNotReady})
      cc->store(0);
    const uint64_t base = eolive::g_total.jobs;
    int done = 0;
    for (int it = 0; it < 8; ++it) {
      const uint64_t f = 8000 + static_cast<uint64_t>(it) * 4;  // frame % 4 == 0: every chain gets a fast proof
      eolive::FrameStep(D.c, f);  // arms the upload capture
      D.c->UpdateSubresource(c11, 0, nullptr, s.cb11, 0, 0);
      D.c->UpdateSubresource(c10, 0, nullptr, s.cb10, 0, 0);
      D.c->UpdateSubresource(bT9, 0, nullptr, s.list.data(), 0, 0);
      chain(false, true, false);
      draws(rtm::kPGBuffer);
      eolive::FrameStep(D.c, f + 1);
      Sleep(30);  // the fast proof's thread
      done += drain(f + 1, base + static_cast<uint64_t>(it) + 1) ? 1 : 0;
      eolive::FrameStep(D.c, f + 2);
    }
    const uint64_t t9s = c_cpuT9Same.load(), t9d = c_cpuT9Diff.load(), t9m = c_cpuT9Missing.load(), cbs = c_cpuCbSame.load(),
                   cbd = c_cpuCbDiff.load(), fs = c_fastSame.load(), fd = c_fastDiff.load(), fn = c_fastNotReady.load();
    const std::string fl = eolive::FastLine(rtm::kPassName);
    printf("  empty oracle fast: %d jobs, cpu t9 same %llu diff %llu missing %llu, cb same %llu diff %llu, fast vs oracle "
           "same %llu diff %llu not ready %llu%s  %s%s",
           done, (unsigned long long)t9s, (unsigned long long)t9d, (unsigned long long)t9m, (unsigned long long)cbs,
           (unsigned long long)cbd, (unsigned long long)fs, (unsigned long long)fd, (unsigned long long)fn, "\n",
           fl.c_str(), "\n");
    Check(done == 8 && t9s > 0 && t9d == 0 && cbs > 0 && cbd == 0,
          "empty oracle fast: the chain's list and constants captured on the CPU at DCS's uploads equal the GPU's copies "
          "(levers audit E10)");
    Check(fs > 0 && fd == 0 && fl.find("fast_gbuffer ready=") != std::string::npos,
          "empty oracle fast: the fast proof (CPU inputs, per-block summaries, its own thread) gives the oracle's result, "
          "and every chain's first draw records whether it was ready");
    eolive::FastStop();
    asubg::g_obsUpload = nullptr;
    asubg::WithdrawUpload();
    chainfast::g_ctx = savedCtx;
  }
  // levers audit E9: items. Each item (vt[8] through ItemHook, a stand-in body) issues three of the chain's draws; the
  // worker counts every item, the draws it issued, and as proven only the items all of whose draws are proven empty
  {
    eolive::ReleaseAll();
    eolive::g_on = true;
    eolive::g_every = 1;
    eolive::g_chainsLast = 1;
    eolive::g_samples = 0;
    auto const savedOrig = eolive::itemt::g_orig;
    eolive::itemt::g_orig = &FakeItem;
    g_fiCtx = D.c, g_fiDev = D.d, g_fiArgs = argBuf;
    const uint64_t base = eolive::g_total.jobs;
    eolive::FrameStep(D.c, 9300);
    chain(false, true, false);
    uint64_t nItems = 0;
    for (UINT i = 0; i < nDraws; i += 3, ++nItems) {
      g_fiLo = i, g_fiHi = (std::min)(i + 3, nDraws);
      eolive::ItemHook(nullptr, nullptr, nullptr, nullptr);
    }
    eolive::FrameStep(D.c, 9301);
    const bool done = drain(9301, base + 1);
    const eolive::Agg a = window();
    const eolive::PassAgg& p = a.p[rtm::kPGBuffer];
    printf("  empty oracle items: %llu items (want %llu), with draws %llu, all empty %llu, proven %llu, us all %.1f "
           "proven %.1f; draws proven %llu of %llu empty\n",
           (unsigned long long)p.items, (unsigned long long)nItems, (unsigned long long)p.itemsDraws,
           (unsigned long long)p.itemsEmpty, (unsigned long long)p.itemsProven, p.itemUs, p.itemProvenUs,
           (unsigned long long)p.proven, (unsigned long long)p.empty);
    if (getenv("QV_EOR_LINE")) {  // one real line for parse_oracle.py's regexes (tools check)
      std::lock_guard<std::mutex> lock(eolive::g_aggMu);
      eolive::g_agg = a;
    }
    if (getenv("QV_EOR_LINE")) printf("EOLINE %s\n", eolive::Line(10.0, 1, rtm::kPassName).c_str());
    Check(done && p.items == nItems && p.itemsDraws == nItems && p.itemsProven > 0 && p.itemsProven <= p.itemsEmpty &&
              p.itemsProven * 3 <= p.proven + 2 && p.itemProvenUs > 0 && p.itemProvenUs <= p.itemUs,
          "empty oracle items: every MetaMaterial_Instancer2 item timed, its draws attributed, and only whole items whose "
          "every draw is proven empty counted as proven (levers audit E9)");
    eolive::itemt::g_orig = savedOrig;
    eolive::FrameStep(D.c, 9302);
  }
  // levers audit E8, the pipeline itself: the payload's dump of a captured chain ([RtMeasure] EmptyOracleDump) read back
  // by FixtureTests, DCS's Parse run again on it: the same records, and the oracle covers them
  {
    eolive::ReleaseAll();
    eolive::g_on = true;
    eolive::g_every = 1;
    eolive::g_chainsLast = 1;
    eolive::g_samples = 0;
    char cwd[MAX_PATH] = {};
    GetCurrentDirectoryA(MAX_PATH, cwd);
    const std::string root = std::string(cwd) + "\\eo_dump_selftest";
    eolive::DumpRequest(1, std::wstring(root.begin(), root.end()) + L"\\");
    const uint64_t base = eolive::g_total.jobs, dumped0 = eolive::c_dumped.load();
    eolive::FrameStep(D.c, 9500);
    chain(false, true, false);
    draws(rtm::kPGBuffer);
    eolive::FrameStep(D.c, 9501);
    const bool done = drain(9501, base + 1);
    eolive::WorkerRun(1e9);
    const bool wrote = eolive::c_dumped.load() == dumped0 + 1;
    printf("  empty oracle dump: job %s, chain written %s, folder %s\n", done ? "evaluated" : "NOT evaluated",
           wrote ? "yes" : "no", root.c_str());
    Check(done && wrote, "empty oracle dump: a complete captured chain is written with every input of the Parse (E8)");
    if (wrote) FixtureTests(D, cs, kSimple, root.c_str());
    eolive::FrameStep(D.c, 9502);
  }
  // EmptyItemsCount (empty_count.h): a chain with its other producers recorded by whole items, counted by the offline tool
  {
    const auto savedOrig = eolive::itemt::g_orig;
    const DWORD savedTid = eolive::itemt::g_rtTid;
    eolive::itemt::g_orig = &FakeItem;
    g_fiCtx = D.c, g_fiDev = D.d, g_fiArgs = argBuf;
    eolive::ReleaseAll();
    eolive::g_on = true, eolive::g_every = 1, eolive::g_chainsLast = 1, eolive::g_samples = 0;
    char cwd[MAX_PATH] = {};
    GetCurrentDirectoryA(MAX_PATH, cwd);
    const char* keep = getenv("QV_EOR_KEEP");  // a folder to keep the recordings in, to run EmptyItemsCount.exe on
    const std::string root = std::string(keep ? keep : cwd) + "\\eo_count_selftest";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    // the write watch (empty_item_guard.h) with no DCS to hook: as if its hooks were in
    eiguard::g_install = []() -> std::string { return eiguard::g_hooked = true, ""; };
    eolive::CountKey(2, std::wstring(root.begin(), root.end()) + L"\\");
    eiguard::g_install = &eiguard::Install;
    eolive::WorkerRun(1e9);
    std::error_code e0;
    const bool waits = std::filesystem::is_empty(root, e0) || e0;  // no folder before the render thread has begun
    // the ground details' list as long as in flight 20261216-2105: 223,091 entries of 32 bytes
    constexpr UINT kLong = 223091;
    std::vector<uint32_t> longList(static_cast<size_t>(kLong) * 8);
    for (size_t i = 0; i < longList.size(); ++i) longList[i] = static_cast<uint32_t>(i * 2654435761u);
    ID3D11Buffer* bLong = D.Structured(32, kLong, longList.data(), false);
    ID3D11ShaderResourceView* const shortList = s125[0];
    s125[0] = D.Srv(bLong, kLong);
    uint64_t nItems = 0;
    for (uint64_t k = 0; k < 4; ++k) {  // the first is as old as the watch, the second in a frame that has not as many chains as it should
      const uint64_t base = eolive::g_total.jobs, f = 9600 + k * 3;
      eolive::g_frameChains = k == 1 ? 2 : 1;
      if (k == 2) eiguard::g_objs.push_back({nullptr, {7, 3, 7}, 3, true, 0, true});  // objects uploaded, their dispatch not seen
      if (k == 3) eiguard::g_objs.erase(std::find_if(eiguard::g_objs.begin(), eiguard::g_objs.end(), [](const eiguard::Objs& o) { return !o.buf; }));
      eolive::FrameStep(D.c, f);
      chain(false, true, true);
      nItems = 0;
      for (UINT i = 0; i < nDraws; i += 3, ++nItems) {
        g_fiLo = i, g_fiHi = (std::min)(i + 3, nDraws);
        eolive::ItemHook(nullptr, nullptr, nullptr, nullptr);
      }
      eolive::FrameStep(D.c, f + 1);
      drain(f + 1, base + 1);
      eolive::FrameStep(D.c, f + 2);
    }
    eolive::g_frameChains = 9;
    if (s125[0]) s125[0]->Release();
    if (bLong) bLong->Release();
    s125[0] = shortList;
    std::string ses;
    for (const auto& e : std::filesystem::directory_iterator(root, ec)) ses = e.path().string();
    eitems::Session S;
    eitems::Chain C, C2, C3;
    const bool open = !ses.empty() && S.Open(ses);
    const bool adopted = eiguard::g_buf[eiguard::kObj] && eiguard::g_buf[eiguard::kLod] && eiguard::g_buf[eiguard::kBlk] && eiguard::g_buf[eiguard::kInst] && eiguard::g_buf[eiguard::kSub] &&
                         eiguard::g_buf[eiguard::kGround];
    Check(waits && adopted && eiguard::Broken().empty() && eolive::g_countFrom.load() == 9600, "empty items guard: it begins with the recordings, and every producer of a recorded chain has passed it");
    if (!adopted || !eiguard::Broken().empty()) printf("   %d %d %s\n", waits, adopted, eiguard::Broken().c_str());
    const std::string w0 = open ? eitems::Load(S, "c0_0", C) : "no session", w1 = open ? eitems::Load(S, "c0_1", C2) : "", w2 = open ? eitems::Load(S, "c0_2", C3) : "";
    eitems::Use up, noGround, all;
    up.around = false, up.aux = false, noGround.ground = false;
    if (w0.empty() && w1.empty()) {
      const eitems::Count a = eitems::CountOf(C, eitems::Prove(S, C, up)), b = eitems::CountOf(C, eitems::Prove(S, C, noGround)),
                          d = eitems::CountOf(C, eitems::Prove(S, C, all));
      const auto& p = a.p[rtm::kPGBuffer];
      const auto& q = b.p[rtm::kPGBuffer];
      printf("  empty items count: items %u (want %llu), empty %u, upper bound %u; around the camera %u; wrong %u (aux %u, child %u); "
             "ground details unread: proven %u\n",
             p.items, (unsigned long long)nItems, p.emptyItems, p.provenItems, q.provenItems, p.wrong, p.wrongAux, p.wrongChild, d.p[0].provenItems);
      Check(eitems::WatchOf(C) && eitems::WatchOf(C) == eiguard::g_gen.load() && C.num("frame") == 9606, "empty items count: a recording names its watch, and none is older than it");
      Check(C.open == std::vector<int32_t>{3, 7} && C2.open.empty(), "empty items count: a recording names the objects whose dispatch was not seen");
      Check(p.items == nItems && p.draws == nDraws && p.emptyDraws == wantEmpty && a.badCount == 0 && p.provenItems > 0 && p.provenItems <= p.emptyItems,
            "empty items count: every item with its draws, counts = records, whole items only");
      Check(C.num("near") >= static_cast<long long>(s.list.size()) && q.provenItems <= p.provenItems,
            "empty items count: the blocks around the camera are recorded and can only weaken the proof");
      Check(p.wrong == 2 && p.wrongAux == 1 && p.wrongChild == 1 && q.wrong >= 1,
            "empty items count: what another producer or a child wrote into a bucket called empty shows as wrong (planted)");
      Check(d.all && !d.p[0].provenDraws && C.aux.size() == 2, "empty items count: a producer whose inputs are not whole proves nothing");
      const bool whole = C.aux.size() == 2 && C.aux[1].stride == 32 && C.aux[1].list.size() == longList.size() * 4 && !memcmp(C.aux[1].list.data(), longList.data(), C.aux[1].list.size());
      Check(whole, "empty items count: a producer's list of 7.1 MB is recorded whole, to the byte");
      Check(!*eitems::Usable(S, C, C2, 25) && w2 == "no meta.txt", "empty items count: the same frame again may use the proof; no more recordings than asked for");
      eitems::Chain m = C2;
      m.cam.lodZero[0] += 26;
      const bool cell = !strcmp(eitems::Usable(S, C, m, 25), "cell");
      m = C2, m.cam.origin[0] += 64;
      const bool orig = !strcmp(eitems::Usable(S, C, m, 25), "origin");
      m = C2, m.cam.factor *= 2;
      Check(cell && orig && !strcmp(eitems::Usable(S, C, m, 25), "zoom"), "empty items count: not used outside the cell, after an origin jump or a zoom");
      m = C2, m.near3.clear();
      Check(!strcmp(eitems::Usable(S, m, C2, 25), "block"), "empty items count: not used when a listed block is unknown to it");
    } else Check(false, ("empty items count: not readable: " + w0 + " / " + w1).c_str());
    // the CPU's list: one object, its level by distance / size, the drawn size of no account
    {
      Obj ob{};
      ob.lodsMaxFar = 1e6f, ob.lodCount = 2, ob.lightIndex = -1;
      Lod ls[2] = {{{0, 0, 100, 100}, 5, 0, 0, 0, 2, 0, 0, 0}, {{100, 100, 1000, 1000}, 6, 0, 0, 0, 2, 1, 0, 0}};
      Tables tb;
      tb.obj = &ob, tb.nObj = 1, tb.lod = ls, tb.nLod = 2;
      eitems::Chain c;
      c.cam.factor = 1, c.cam.origin[0] = 6400, c.cam.ortho = 2;
      auto put = [&](float x, float size) {
        eitems::Aux a;
        a.x = 1, a.stride = 52, a.cb0.assign(16, 0), a.list.assign(52, 0);
        const uint32_t one = 1;
        memcpy(a.cb0.data() + 8, &one, 4);
        memcpy(a.list.data(), &x, 4), memcpy(a.list.data() + 12, &size, 4);
        c.aux.assign(1, a);
        Result r;
        eitems::Use u;
        eitems::FromAux(c, c.cam, tb, u, r);
        return (r.all ? 8 : 0) | (r.Possible(5) ? 1 : 0) | (r.Possible(6) ? 2 : 0);
      };
      const int nearO = put(50, 1), edge = put(80, 1), farO = put(500, 1), little = put(50, 0.2f);
      c.aux[0].list.resize(40);
      Result cut;
      eitems::FromAux(c, c.cam, tb, {}, cut);
      c.aux[0].stride = 20;
      Result shape;
      eitems::FromAux(c, c.cam, tb, {}, shape);
      Check(nearO == 1 && edge == 3 && farO == 2 && little == 2 && cut.all && shape.all,
            "empty items count: an object of the CPU's list fills only the levels its distance / size can reach within 25 m; a cut list or another shape: all");
    }
    {  // the same dispatch seen by two hooks is one; with an upload between them they are two
      const bool on = eolive::g_on.exchange(true);
      D.c->CSSetShader(otherCs, nullptr, 0);
      const uint64_t d0 = eolive::c_dups.load();
      eolive::ObsDispatch(D.c, otherCs, 3, 1, 1), eolive::ObsDispatch(D.c, otherCs, 3, 1, 1);
      const uint64_t d1 = eolive::c_dups.load();
      eiguard::Wrote(eiguard::g_buf[eiguard::kBlk], 0, nullptr, 0);
      eolive::ObsDispatch(D.c, otherCs, 3, 1, 1);
      const uint64_t d2 = eolive::c_dups.load();
      eiguard::WroteCb(eiguard::g_cb10.buf, nullptr, 0);
      eolive::ObsDispatch(D.c, otherCs, 3, 1, 1);
      Check(d1 == d0 + 1 && d2 == d1 && eolive::c_dups.load() == d2, "empty items guard: the same dispatch made again after an upload is looked at again");
      eolive::g_on = on;
    }
    // [D3D] EmptyItemSkip (empty_item_lever.h): the same frames recorded into memory make the chain the files hold, and the same proof
    if (open && w0.empty()) {
      eiguard::g_install = []() -> std::string { return eiguard::g_hooked = true, ""; };
      const std::string why = eolive::LeverRecord(1);
      eiguard::g_install = &eiguard::Install;
      eolive::WorkerRun(1e9);
      ID3D11Buffer* bLong2 = D.Structured(32, kLong, longList.data(), false);
      ID3D11ShaderResourceView* const short2 = s125[0];
      s125[0] = D.Srv(bLong2, kLong);
      for (uint64_t k = 0; k < 4; ++k) {
        const uint64_t base = eolive::g_total.jobs, f = 9700 + k * 3;
        eolive::g_frameChains = k == 1 ? 2 : 1;
        if (k == 2) eiguard::g_objs.push_back({nullptr, {7, 3, 7}, 3, true, 0, true});
        if (k == 3) eiguard::g_objs.erase(std::find_if(eiguard::g_objs.begin(), eiguard::g_objs.end(), [](const eiguard::Objs& o) { return !o.buf; }));
        eolive::FrameStep(D.c, f);
        chain(false, true, true);
        for (UINT i = 0; i < nDraws; i += 3) {
          g_fiLo = i, g_fiHi = (std::min)(i + 3, nDraws);
          eolive::ItemHook(nullptr, nullptr, nullptr, nullptr);
        }
        eolive::FrameStep(D.c, f + 1);
        drain(f + 1, base + 1);
        eolive::FrameStep(D.c, f + 2);
      }
      eolive::g_frameChains = 9;
      if (s125[0]) s125[0]->Release();
      if (bLong2) bLong2->Release();
      s125[0] = short2;
      eolive::LeverRec rec = std::move(eolive::g_leverRec);
      eolive::LeverRecord(0);
      bool same = why.empty() && rec.ch.size() == 1 && rec.ch[0]->open == C.open && rec.ch[0]->draws.size() == C.draws.size() && rec.ch[0]->aux.size() == C.aux.size() &&
                  rec.ch[0]->near3.size() == C.near3.size() && rec.ch[0]->num("frame") == 9706;
      for (const eitems::Use& u : {up, noGround, all}) {
        if (!same) break;
        const eitems::Count x = eitems::CountOf(*rec.ch[0], eitems::Prove(rec.s, *rec.ch[0], u)), y = eitems::CountOf(C, eitems::Prove(S, C, u));
        for (int pi = 0; pi < eitems::kPasses; ++pi)
          same = same && x.p[pi].items == y.p[pi].items && x.p[pi].draws == y.p[pi].draws && x.p[pi].emptyItems == y.p[pi].emptyItems && x.p[pi].provenItems == y.p[pi].provenItems &&
                 x.p[pi].provenDraws == y.p[pi].provenDraws && x.p[pi].wrong == y.p[pi].wrong;
        same = same && x.all == y.all && x.badCount == y.badCount;
      }
      Check(same, "empty items lever: the chain recorded into memory is the one the files hold, and proves the same, count for count");
      if (!same) printf("   why=%s chains=%zu failed=%llu nolayout=%llu\n", why.c_str(), rec.ch.size(), (unsigned long long)rec.failed, (unsigned long long)rec.noLayout);
    }
    eiguard::Begin(0), eiguard::g_hooked = false, eiguard::g_req = 0, eiguard::g_gen = 0;
    eolive::CountKey(0, L"");
    if (!keep) std::filesystem::remove_all(root, ec);
    eolive::itemt::g_orig = savedOrig, eolive::itemt::g_rtTid = savedTid;
    eolive::FrameStep(D.c, 9620);
  }
  // levers audit E3: a block whose instances are not known (no slice, or a slice shorter than its count) proves nothing
  {
    Result r;
    EvalDispatchS(kSimple, t, s.cam, s.list.data(), s.list.size(), static_cast<uint32_t>(s.list.size()), s.blocks.data(),
                  s.blocks.size(), [](uint32_t, uint32_t) -> const uint32_t* { return nullptr; }, r);
    Check(r.all, "empty oracle: a listed block without its instances makes every bucket possible (levers audit E3)");
  }
  // Trace flight 20261206-1259: most Parse-with-blocks dispatches run with t6, u4, u5 unbound. When the object's first
  // dispatch is such a short one it must still be the Parse family (flights 0852 / 1215 cached it "other": chains=0).
  {
    eolive::ReleaseAll();
    eolive::g_on = true;
    eolive::g_every = 1000000;  // no capture: classification and chain counting only
    ID3D11ShaderResourceView* srvShort[10];
    ID3D11UnorderedAccessView* uavShort[7];
    for (int i = 0; i < 10; ++i) srvShort[i] = srv[i];
    for (int i = 0; i < 7; ++i) uavShort[i] = uav[i];
    srvShort[6] = nullptr, uavShort[4] = uavShort[5] = uavShort[6] = nullptr;
    ID3D11UnorderedAccessView* const none7[7] = {};
    D.c->CSSetUnorderedAccessViews(0, 7, none7, nullptr);
    D.c->CSSetShader(cs, nullptr, 0);
    D.c->CSSetShaderResources(0, 10, srvShort);
    D.c->CSSetUnorderedAccessViews(0, 7, uavShort, nullptr);
    D.c->CSSetConstantBuffers(0, 12, cbs);
    eolive::FrameStep(D.c, 90000);
    const uint64_t ch0 = eolive::c_chains.load();
    eolive::ObsDispatch(D.c, cs, (UINT)s.list.size(), 1, 1);
    eolive::ObsOnSet(D.c, cs);  // a later full one: still observed
    D.c->CSSetShaderResources(0, 10, srv);
    D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
    eolive::ObsDispatch(D.c, cs, (UINT)s.list.size(), 1, 1);
    const uint64_t got = eolive::c_chains.load() - ch0;
    printf("  empty oracle live: Parse first seen without t6 / u4 / u5: family %d, chains %llu of 2\n", eolive::g_kind[cs],
           (unsigned long long)got);
    Check(eolive::g_kind[cs] == eolive::kParseFamily && got == 2,
          "empty oracle live: a Parse first dispatched without t6 / u4 / u5 (most of DCS's chains) is the Parse family and "
          "opens a chain every time (flights 0852 / 1215: cached as other, chains=0)");
    eolive::FrameStep(D.c, 90001);
  }
  // DCS-like frames: 9 chains per frame with stale object pointers; chains 0-3 draw in the cascades, chain 4 has no
  // counted draw (HeightMap), 5-8 in the G-buffer; the target rotates by itself. Every targeted chain with draws gives
  // one complete, correct job; the self-check passes.
  {
    eolive::ReleaseAll();
    eolive::g_on = true;
    eolive::g_samples = 0;
    eolive::g_chainsLast = 9;
    eolive::g_every = 3;  // only the chain frames (f = 0 mod 3) are sampled, not the read-back frames f + 1, f + 2
    const int passOf[9] = {rtm::kPC0, rtm::kPC1, rtm::kPC2, rtm::kPC3, -1, rtm::kPGBuffer, rtm::kPGBuffer, rtm::kPGBuffer, rtm::kPGBuffer};
    uint64_t want = 0, bad = 0, starts0 = eolive::c_starts.load(), stale0 = eolive::c_stale.load();
    const int frames = 18;
    for (int fr = 0; fr < frames; ++fr) {
      const uint64_t f = 21000 + static_cast<uint64_t>(fr) * 3;
      eolive::FrameStep(D.c, f);
      const int target = eolive::g_target;
      for (int ch = 0; ch < 9; ++ch) {
        chain(true, true);
        if (passOf[ch] >= 0) draws(passOf[ch]);
      }
      eolive::FrameStep(D.c, f + 1);
      if (target >= 0 && passOf[target] >= 0) {
        ++want;
        if (!drain(f + 1, want)) ++bad;
        else if (!good(window(), passOf[target], 1)) ++bad;
      }
      eolive::FrameStep(D.c, f + 2);
    }
    const uint64_t starts = eolive::c_starts.load() - starts0, stales = eolive::c_stale.load() - stale0;
    std::string line = eolive::Line(1.0, 0, rtm::kPassName);
    const bool selfOk = line.find("instrument=OK") != std::string::npos;
    printf("  empty oracle live replay: %d DCS-like frames (9 chains, stale object pointers, a chain without draws): %llu "
           "jobs, %llu bad, %llu capture starts, %llu stale pointers; %s\n",
           frames, (unsigned long long)want, (unsigned long long)bad,
           (unsigned long long)starts, (unsigned long long)stales, line.substr(line.find("instrument=")).c_str());
    Check(want == 16 && bad == 0 && selfOk,
          "empty oracle live: DCS-like frames: each targeted chain with draws gives one complete, correct job (16 of 18; "
          "the HeightMap-like chain has none), and the self-check says instrument=OK");
    // without addsubobjects the self-check fails (the children cannot be bounded: the run is no evidence)
    eolive::ReleaseAll();
    eolive::g_samples = 0;
    eolive::g_chainsLast = 1;
    for (int fr = 0; fr < 3; ++fr) {
      const uint64_t f = 30000 + static_cast<uint64_t>(fr) * 3;
      eolive::FrameStep(D.c, f);
      chain(false, false);
      draws(rtm::kPGBuffer);
      eolive::FrameStep(D.c, f + 1);
      drain(f + 1, static_cast<uint64_t>(fr) + 1);
      eolive::FrameStep(D.c, f + 2);
    }
    line = eolive::Line(1.0, 0, rtm::kPassName);
    Check(line.find("instrument=FAIL(") != std::string::npos && line.find("no-subobject-table") != std::string::npos &&
              line.find("never-c0") != std::string::npos,
          "empty oracle live: self-check FAILs a run without the sub-object table or without a cascade job");
  }
  // [D3D] EmptyItemSkip in a flying cockpit (round 20261222-0927): 9 chains a frame, the two nearest cascades without a Parse with blocks ("a52 S | a52 S | B503
  // a52 S | ..."). Every recording was thrown away as one of a frame with a chain missing.
  {
    const auto savedOrig = eolive::itemt::g_orig;
    eolive::ReleaseAll();
    eolive::g_on = true, eolive::g_every = 1, eolive::g_chainsLast = 9, eolive::g_samples = 0;
    const auto bare = [&](bool aux) {  // a chain without blocks: another producer, or addsubobjects alone
      const UINT zero4[4] = {0, 0, 0, 0};
      D.c->ClearUnorderedAccessViewUint(uav[0], zero4);
      D.c->CSSetShaderResources(0, 10, srv);
      D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
      D.c->CSSetConstantBuffers(0, 12, cbs);
      if (aux) {
        D.c->CSSetShader(auxCs, nullptr, 0);
        D.c->CSSetShaderResources(7, 1, &aux52);
        eolive::ObsOnSet(D.c, auxCs), eolive::ObsDispatch(D.c, auxCs, 1, 1, 1);
        D.c->Dispatch(1, 1, 1);
      }
      D.c->CSSetShader(asubCs, nullptr, 0);
      D.c->CSSetShaderResources(0, 5, asrv);
      D.c->CSSetUnorderedAccessViews(0, 4, auav, nullptr);
      eolive::ObsOnSet(D.c, asubCs), eolive::ObsDispatch(D.c, asubCs, 469, 128, 1);
      D.c->Dispatch(1, 1, 1);
    };
    // chains: 'b' with blocks, 'a' another producer and no blocks, 's' addsubobjects alone; two dispatches are never the same one (DCS uploads between them)
    const auto fly = [&](const std::vector<const char*>& kinds, int frames, int workerEvery, std::string& recorded) {
      static uint64_t f = 50000;
      eiguard::g_install = []() -> std::string { return eiguard::g_hooked = true, ""; };
      const std::string why = eolive::LeverRecord(1);
      eiguard::g_install = &eiguard::Install;
      int n = 0;
      for (; n < frames; ++n) {
        eolive::FrameStep(D.c, ++f);
        for (const char* p = kinds[n % kinds.size()]; *p; ++p) {
          if (*p == 'b') chain(false, true);
          else bare(*p == 'a');
          eiguard::g_writes.fetch_add(1);
          draws(rtm::kPGBuffer);
        }
        D.c->Flush();
        if (n % workerEvery == 0) eolive::WorkerRun(1e9);
        Sleep(1);
      }
      std::set<int> got;
      for (const auto& c : eolive::g_leverRec.ch) got.insert(c->chain);
      recorded = why;
      for (int c : got) recorded += std::to_string(c);
      return eolive::g_leverRec.ch.size();
    };
    std::string got;
    const size_t n7 = fly({"asbbbbbbb"}, 150, 3, got);
    const bool done = eilever::Complete();
    const std::string says = eolive::LeverSays();
    Check(n7 == 7 && got == "2345678", "empty items lever: in flight the near cascades have no blocks, and every chain that has some is recorded once");
    printf("  empty items lever: flying frames: chains recorded %s\n", got.c_str());
    printf("  empty items lever: %s\n", says.c_str());
    Check(done && says.find("without=0(no blocks),1(no blocks)") != std::string::npos, "empty items lever: ... the others are waited for no longer, and named");
    const size_t turn = fly({"asbbbbbbb", "bbbbbbbbb", "asbbbbbbb", "sbbbbbbbb"}, 200, 3, got);  // it rolls: the ground comes and goes in them
    Check(turn == 9 && got == "012345678", "empty items lever: ... also when blocks come and go in them from frame to frame");
    const size_t busy = fly({"asbbbbbbb"}, 400, 25, got);  // a worker that is late: all slots are taken for most frames
    Check(busy == 7 && got == "2345678", "empty items lever: ... also when no slot is free in most frames");
    const size_t pod = fly({"bbbbbbbbbbb"}, 200, 3, got);  // a view more, as with a mirror or a pod
    Check(pod == 11, "empty items lever: ... also when every frame has more chains than nine");
    const size_t mixed = fly({"bbbbbbbbb", "bbbbbbbbb", "bbbbbbbbb", "bbbbb"}, 1, 1, got);
    Check(mixed == 0 && eolive::g_want.load() != 0, "empty items lever: ... and a chain that has none yet is asked for");
    eolive::LeverRecord(0);
    eiguard::Begin(0), eiguard::g_hooked = false, eiguard::g_req = 0, eiguard::g_gen = 0;
    eolive::itemt::g_orig = savedOrig;
    eolive::ReleaseAll();
  }
  // The real hook path (ShaderFast's Dispatch hook, chain_fast.h's CSSetShader hook, asub_grid.h's setter hooks) on this
  // device, as rt_measure.h installs it for EmptyOracle. Oracle flight 20261206-0852: chains=0, because DCS's bind of
  // its Parse was hidden by d3d11's table toggle (chain_fast.h's pointer still named the previous, "other" kernel) and
  // d3d11 wrote its Dispatch entry back before the setters: the setters asked about the stale pointer and did not
  // re-arm. Reproduced here: bind, stale pointer on an "other" object, d3d11's entry back, setters, dispatch.
  {
    ID3D11Device* saveDev = shadowinst::g_device;
    sfilt::Ctx* saveSf = sfilt::g_ctx.load();
    chainfast::Shutdown();
    shadowinst::g_device = D.d;
    sfilt::g_ctx = nullptr;
    eolive::ReleaseAll();
    eolive::g_on = true;
    eolive::g_every = 1;
    eolive::g_chainsLast = 1;
    eolive::g_samples = 0;
    sfast::g_obsOnSet = &eolive::ObsOnSet;
    sfast::g_obsDispatch = &eolive::ObsDispatch;
    sfast::g_obsLive = true;
    asubg::g_obsWants = &eolive::ObsWants;
    for (int i = 0; i < 5; ++i) sfast::Apply(0);
    const bool installed = sfast::g_live.load() && sfast::g_vt && chainfast::g_ctx == D.c;
    Check(installed, "empty oracle hooks: EmptyOracle alone puts the Dispatch hook path in on the test device");
    if (installed) {
      void** vt = *reinterpret_cast<void***>(D.c);
      // DCS's "other" kernel, dispatched through the hook with only its own binding: classified other
      ID3D11ShaderResourceView* noSrv[10] = {};
      ID3D11UnorderedAccessView* noUav[7] = {};
      D.c->CSSetShaderResources(0, 10, noSrv);
      D.c->CSSetUnorderedAccessViews(0, 7, noUav, nullptr);
      D.c->CSSetShader(otherCs, nullptr, 0);
      D.c->CSSetUnorderedAccessViews(7, 1, &uav[6], nullptr);
      D.c->Dispatch(1, 1, 1);
      const bool otherKnown = eolive::g_kind.count(otherCs) && eolive::g_kind[otherCs] == eolive::kOther;
      int seenFrames = 0;
      const int frames = 6;
      for (int fr = 0; fr < frames; ++fr) {
        const uint64_t f = 40000 + static_cast<uint64_t>(fr) * 3;
        eolive::FrameStep(D.c, f);
        const uint64_t ch0 = eolive::c_chains.load(), as0 = eolive::c_seenAsub.load();
        const UINT zero4[4] = {0, 0, 0, 0};
        D.c->ClearUnorderedAccessViewUint(uav[0], zero4);
        D.c->CSSetShader(otherCs, nullptr, 0);  // the kernel DCS binds before its Parse (S124)
        const uint64_t chO = eolive::c_chains.load();
        D.c->Dispatch(1, 1, 1);
        const uint64_t chOther = eolive::c_chains.load() - chO;
        D.c->CSSetShader(cs, nullptr, 0);
        chainfast::g_curCs = otherCs;                                // the bind hidden from chain_fast.h
        d3ds::WriteTablePointer(&vt[sfast::g_slot], sfast::g_orig);  // d3d11's normal Dispatch entry back
        D.c->CSSetShaderResources(0, 10, srv);
        D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
        D.c->CSSetConstantBuffers(0, 12, cbs);
        const bool armedP = vt[sfast::g_slot] == reinterpret_cast<void*>(&sfast::H_Dispatch);
        const uint64_t chBefore = eolive::c_chains.load();
        D.c->Dispatch((UINT)s.list.size(), 1, 1);
        const uint64_t chParse = eolive::c_chains.load() - chBefore;
        // addsubobjects the same way (the stale pointer now names the Parse)
        D.c->CSSetShader(asubCs, nullptr, 0);
        chainfast::g_curCs = otherCs;
        d3ds::WriteTablePointer(&vt[sfast::g_slot], sfast::g_orig);
        D.c->CSSetShaderResources(0, 5, asrv);
        D.c->CSSetUnorderedAccessViews(0, 4, auav, nullptr);
        D.c->Dispatch(1, 1, 1);
        D.c->CSSetShader(childCs, nullptr, 0);
        D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
        const uint64_t chC = eolive::c_chains.load();
        D.c->Dispatch(1, 1, 1);
        const uint64_t chChild = eolive::c_chains.load() - chC;
        draws(rtm::kPGBuffer);
        if (getenv("QV_EOR_DIAG"))
          printf("    frame %d: other +%llu child +%llu (kinds %d %d) parse dispatch +%llu dups %llu, armed before Parse %d, chains +%llu, asub +%llu, setter rearms %llu, kind %d, setVt %d\n", fr,
                 (unsigned long long)chOther, (unsigned long long)chChild,
                 eolive::g_kind.count(otherCs) ? (int)eolive::g_kind[otherCs] : -1,
                 eolive::g_kind.count(childCs) ? (int)eolive::g_kind[childCs] : -1, (unsigned long long)chParse, (unsigned long long)eolive::c_dups.load(), armedP ? 1 : 0, (unsigned long long)(eolive::c_chains.load() - ch0),
                 (unsigned long long)(eolive::c_seenAsub.load() - as0), (unsigned long long)asubg::c_setterRearms.load(),
                 eolive::g_kind.count(cs) ? (int)eolive::g_kind[cs] : -1, asubg::g_setVt == vt ? 1 : 0);
        if (eolive::c_chains.load() - ch0 == 1 && eolive::c_seenAsub.load() - as0 == 1) ++seenFrames;
        eolive::FrameStep(D.c, f + 1);
        drain(f + 1, static_cast<uint64_t>(fr) + 1);
        eolive::FrameStep(D.c, f + 2);
      }
      eolive::Agg t;
      {
        std::lock_guard<std::mutex> lock(eolive::g_aggMu);
        t = eolive::g_total;
      }
      printf("  empty oracle hooks: %d of %d frames with the Parse and addsubobjects seen through the real hooks after a "
             "hidden bind and d3d11's entry written back; %llu jobs, identified %llu, noSub %llu\n",
             seenFrames, frames, (unsigned long long)t.jobs, (unsigned long long)(t.simple + t.packed),
             (unsigned long long)t.noSub);
      Check(otherKnown && seenFrames == frames && t.jobs == static_cast<uint64_t>(frames) && t.simple == t.jobs && t.noSub == 0,
            "empty oracle hooks: a bind hidden from chain_fast.h (stale pointer on an \"other\" kernel) and d3d11's "
            "Dispatch entry written back: the setters re-arm for the object actually bound; every chain is seen and "
            "evaluated");
      // Real d3d11 table toggles (a Flush; d3d11 then puts its "after flush" entries in and the first call through one of
      // them writes the normal ones back) at every point of DCS's call order, two plausible orders (A: constant uploads,
      // bind, setters, dispatch; B: bind, setters, uploads, dispatch), with chain_fast.h's pointer rotating over stale
      // objects (an "other" kernel, the previous producer, none). 9 chains per point and order. A point where the Parse
      // can still be hidden must show in the self-check (parse coverage), never pass silently.
      {
        const int updSlot = DcsQv_ContextSlot("UpdateSubresource");
        // start from d3d11's normal entries: earlier tests may leave the table toggled (an upload puts it back)
        D.c->UpdateSubresource(c0, 0, nullptr, cb0, 0, 0);
        const void* updNormal = vt[updSlot];
        // the toggle: whichever of ExecuteCommandList and Flush makes d3d11 swap its entries in this device's state
        // (WARP: ExecuteCommandList in one state, Flush in another, R32 4.5 and this test after the reboot of
        // 2026-12-06); picked once here, then used for every toggle below
        ID3D11DeviceContext* dc = nullptr;
        D.d->CreateDeferredContext(0, &dc);
        auto viaEcl = [&]() {
          ID3D11CommandList* cl = nullptr;
          if (dc && SUCCEEDED(dc->FinishCommandList(FALSE, &cl)) && cl) D.c->ExecuteCommandList(cl, TRUE), cl->Release();
        };
        int toggleKind = -1;  // 0 ExecuteCommandList, 1 Flush
        viaEcl();
        if (vt[updSlot] != updNormal) toggleKind = 0;
        else {
          D.c->Flush();
          if (vt[updSlot] != updNormal) toggleKind = 1;
        }
        if (toggleKind >= 0) D.c->UpdateSubresource(c0, 0, nullptr, cb0, 0, 0);  // normal again
        printf("  empty oracle toggles: this device toggles d3d11's table on %s%s",
               toggleKind == 0 ? "ExecuteCommandList" : toggleKind == 1 ? "Flush" : "neither", "\n");
        auto toggleRaw = [&]() {  // a toggle no hook of ours sees (ExecuteCommandList), or a Flush
          if (toggleKind == 1) D.c->Flush();
          else viaEcl();
        };
        // DCS's case: the toggle inside a Map (a waiting map; the chain maps its constant buffer R48 with
        // WRITE_DISCARD): modelled as the raw toggle, then the Map, so the Map's hook runs right after the toggle
        D3D11_BUFFER_DESC dbd{832, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
        ID3D11Buffer* dyn = nullptr;
        D.d->CreateBuffer(&dbd, nullptr, &dyn);
        auto toggle = [&]() {
          toggleRaw();
          D3D11_MAPPED_SUBRESOURCE m{};
          if (dyn && SUCCEEDED(D.c->Map(dyn, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) D.c->Unmap(dyn, 0);
        };
        toggleRaw();
        const bool toggles = vt[updSlot] != updNormal;
        if (toggles) D.c->UpdateSubresource(c0, 0, nullptr, cb0, 0, 0);  // through the toggled entry: normal again
        Check(toggles,
              "empty oracle toggles: on this device an ExecuteCommandList or a Flush toggles d3d11's context table and the next "
              "upload puts it back (the mechanism the replay below uses)");
        if (toggles) {
          ID3D11ComputeShader* staleOf[3] = {otherCs, asubCs, nullptr};
          static const char* kPt[6] = {"none", "before the uploads", "before the bind", "between bind and setters",
                                       "between setters and uploads", "right before the dispatch"};
          int missed[2][6] = {};
          const int chains = 9;
          for (int order = 0; order < 2; ++order)
            for (int pt = 0; pt < 6; ++pt) {
              if (order == 0 && pt == 4) continue;  // order A has no uploads after the setters
              for (int ch = 0; ch < chains; ++ch) {
                const uint64_t ch0 = eolive::c_chains.load();
                D.c->CSSetShader(otherCs, nullptr, 0);  // S124
                D.c->Dispatch(1, 1, 1);
                auto uploads = [&]() {
                  if (pt == 1) toggle();
                  D.c->UpdateSubresource(c11, 0, nullptr, s.cb11, 0, 0);
                  D.c->UpdateSubresource(c0, 0, nullptr, cb0, 0, 0);
                };
                auto bindSet = [&]() {
                  if (pt == 2) toggle();
                  D.c->CSSetShader(cs, nullptr, 0);
                  chainfast::g_curCs = staleOf[ch % 3];  // DCS's bind hidden from chain_fast.h, rotating
                  if (pt == 3) toggle();
                  D.c->CSSetShaderResources(0, 10, srv);
                  D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
                  D.c->CSSetConstantBuffers(0, 12, cbs);
                };
                if (order == 0) uploads(), bindSet();
                else {
                  bindSet();
                  if (pt == 4) toggle();
                  uploads();
                }
                if (pt == 5) toggle();
                D.c->Dispatch((UINT)s.list.size(), 1, 1);
                if (eolive::c_chains.load() - ch0 != 1) ++missed[order][pt];
              }
            }
          int bad = 0;
          for (int order = 0; order < 2; ++order)
            for (int pt = 0; pt < 6; ++pt) {
              if (order == 0 && pt == 4) continue;
              printf("  empty oracle toggles: order %c, toggle %s: Parse missed in %d of %d chains\n", order ? 'B' : 'A',
                     kPt[pt], missed[order][pt], chains);
              if (pt != 5 && missed[order][pt]) ++bad;
            }
          int bad5 = missed[0][5] + missed[1][5];
          printf("  empty oracle toggles: repairs %llu, refused %llu\n", (unsigned long long)asubg::c_tpRepairs.load(),
                 (unsigned long long)asubg::c_tpRefused.load());
          Check(bad == 0 && bad5 == 0, "empty oracle toggles: a real d3d11 table toggle at a Map at any point of "
                                       "DCS's call order, both orders: every Parse dispatch reaches the observer");
          // a toggle no hook of ours sees (ExecuteCommandList, which DCS never runs inside a chain) right before the
          // dispatch hides it: the self-check must say so
          eolive::c_totChains = 0;
          eolive::c_totAsub = 0;
          for (int i = 0; i < 60; ++i) {
            D.c->CSSetShader(cs, nullptr, 0);
            D.c->CSSetShaderResources(0, 10, srv);
            D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
            D.c->CSSetConstantBuffers(0, 12, cbs);
            toggleRaw();
            D.c->Dispatch((UINT)s.list.size(), 1, 1);
            D.c->CSSetShader(asubCs, nullptr, 0);
            D.c->CSSetShaderResources(0, 5, asrv);
            D.c->CSSetUnorderedAccessViews(0, 4, auav, nullptr);
            D.c->Dispatch(1, 1, 1);
          }
          const std::string line = eolive::Line(1.0, 0, rtm::kPassName);
          printf("  empty oracle toggles: Parse hidden every time, addsubobjects seen: %s\n",
                 line.substr(line.find("parseCoverage")).c_str());
          const bool hidden = eolive::c_totChains.load() == 0;  // WARP: hidden; this PC's NVIDIA driver: the raw toggle
                                                                 // leaves the Dispatch entry (seen anyway)
          Check(!hidden || line.find("parse-coverage") != std::string::npos,
                "empty oracle toggles: Parse dispatches the hook cannot see show as instrument=FAIL(parse-coverage)");
          // the rule itself on its counters: too few and too many Parse chains for the addsubobjects seen
          bool rule = true;
          const uint64_t cases[4][2] = {{10, 60}, {70, 60}, {57, 60}, {60, 60}};
          for (int k = 0; k < 4; ++k) {
            eolive::c_totChains = cases[k][0];
            eolive::c_totAsub = cases[k][1];
            const std::string l2 = eolive::Line(1.0, 0, rtm::kPassName);
            const bool fails = l2.find("parse-coverage") != std::string::npos;
            rule = rule && fails == (k < 2);
          }
          Check(rule, "empty oracle toggles: parse coverage rule: 10/60 and 70/60 FAIL, 57/60 and 60/60 pass");
        }
        if (dc) dc->Release();
        if (dyn) dyn->Release();
      }
    }
    sfast::g_obsLive = false;
    sfast::g_obsDispatch = nullptr;
    sfast::g_obsOnSet = nullptr;
    asubg::g_obsWants = nullptr;
    asubg::WithdrawSetters();
    asubg::WithdrawTp();
    sfast::Apply(0);
    sfast::Shutdown();
    chainfast::Shutdown();
    shadowinst::g_device = saveDev;
    sfilt::g_ctx = saveSf;
  }
  eolive::g_on = false;
  eolive::ReleaseAll();
  ID3D11UnorderedAccessView* nu[7] = {};
  D.c->CSSetUnorderedAccessViews(0, 7, nu, nullptr);
  ID3D11ShaderResourceView* ns[10] = {};
  D.c->CSSetShaderResources(0, 10, ns);
  for (auto* x : srv) if (x) x->Release();
  for (auto* x : s125) if (x) x->Release();
  if (aux52) aux52->Release();
  for (auto* x : uav) if (x) x->Release();
  for (ID3D11Buffer* x : {bObj, bLod, bT7, bT8, bT9, bA0, bA2, bL6, bAux52, bL4a, bL4b, uSums, uMain, uPar, uAir, uOmni, uSpot,
                          uLc, c0, c1, c10, c11, argBuf})
    if (x) x->Release();
  if (tex) tex->Release();
  for (auto* x : asrv) if (x) x->Release();
  for (auto* x : auav) if (x) x->Release();
  for (ID3D11Buffer* x : {sa0, sa1, sa3, ua1, ua2, ua3}) if (x) x->Release();
  for (ID3D11ComputeShader* x : {auxCs, childCs, s125Cs, asubCs, otherCs}) if (x) x->Release();
}

// levers audit E8: DCS's own data. QV_EOR_FIXTURES = a folder of chains dumped live ([RtMeasure] EmptyOracleDump=N,
// <payload folder>\empty_oracle_dump\<time>\p<pass>_<n>\). For each chain of this layout: DCS's real Parse kernel run on
// the dumped inputs (the listed blocks packed densely, the list renumbered to match) must write exactly the dumped
// records (as a multiset: append order is the GPU's): the capture holds every input the kernel reads. Then the oracle on
// the same data: every bucket the kernel wrote and every parent it appended must be "possible". Skipped without a dump.
static void FindMetas(const std::string& dir, int depth, std::vector<std::string>& out) {
  WIN32_FIND_DATAA fd{};
  HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    const std::string n = fd.cFileName;
    if (n == "." || n == "..") continue;
    const std::string p = dir + "\\" + n;
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
      if (depth < 3) FindMetas(p, depth + 1, out);
    } else if (n == "meta.txt") out.push_back(dir);
  } while (FindNextFileA(h, &fd));
  FindClose(h);
}
void FixtureTests(Dev& D, ID3D11ComputeShader* cs, Variant v, const char* root) {
  if (!root) {
    QvSkip("empty oracle fixtures: QV_EOR_FIXTURES not set (no live chain dumped yet: [RtMeasure] EmptyOracleDump)\n");
    return;
  }
  std::vector<std::string> dirs;
  FindMetas(root, 0, dirs);
  uint64_t ran = 0, exact = 0, exactProof = 0, recsTotal = 0, falseEmpty = 0, falseParent = 0, incomplete = 0;
  for (const std::string& dir : dirs) {
    auto rd = [&](const char* n) { return ReadAll((dir + "\\" + n).c_str()); };
    const std::vector<uint8_t> meta = rd("meta.txt");
    unsigned x = 0, recs = 0;
    int var = -1, pass = -1;
    if (sscanf_s(std::string(meta.begin(), meta.end()).c_str(), "x=%u variant=%d pass=%d parseRecords=%u", &x, &var, &pass,
                 &recs) != 4 ||
        var != static_cast<int>(v))
      continue;
    const std::vector<uint8_t> t0 = rd("t0.bin"), t1 = rd("t1.bin"), t2 = rd("t2.bin"), t3 = rd("t3.bin"), t4 = rd("t4.bin"),
                               t6 = rd("t6.bin"), t8 = rd("t8.bin"), t9b = rd("t9.bin"), c0b = rd("cb0.bin"),
                               c1b = rd("cb1.bin"), c10b = rd("cb10.bin"), c11b = rd("cb11.bin"), subb = rd("sub.bin"),
                               mainb = rd("main.bin"), blk = rd("blocks.bin");
    if (t3.empty() || t4.empty() || t8.empty() || t9b.size() < x * 4u || c0b.size() < 16 || c10b.empty() || c11b.empty() ||
        mainb.size() < recs * 64u) {
      ++incomplete;
      continue;
    }
    // the listed blocks
    std::unordered_map<uint32_t, std::vector<uint32_t>> blocks;
    for (size_t o = 0; o + 8 <= blk.size();) {
      uint32_t b, n;
      memcpy(&b, &blk[o], 4), memcpy(&n, &blk[o + 4], 4);
      o += 8;
      if (o + n * 4ull > blk.size()) break;
      blocks[b].assign(reinterpret_cast<const uint32_t*>(&blk[o]), reinterpret_cast<const uint32_t*>(&blk[o]) + n);
      o += n * 4ull;
    }
    const auto* t8p = reinterpret_cast<const Block*>(t8.data());
    const size_t n8 = t8.size() / 20;
    const auto* t9p = reinterpret_cast<const uint32_t*>(t9b.data());
    // dense: compact block index = first appearance in the list
    std::unordered_map<uint32_t, uint32_t> ci;
    std::vector<uint32_t> list(x);
    std::vector<Block> t8c;
    std::vector<uint32_t> t7c;
    bool miss = false;
    for (uint32_t g = 0; g < x; ++g) {
      const uint32_t b = t9p[g];
      auto it = ci.find(b);
      if (it == ci.end()) {
        const uint32_t k = static_cast<uint32_t>(t8c.size());
        it = ci.emplace(b, k).first;
        t8c.push_back(b < n8 ? t8p[b] : Block{});
        t7c.resize((k + 1) * 128ull * 8, 0);
        if (b < n8 && t8p[b].count) {
          auto bi = blocks.find(b);
          const size_t need = (std::min)(t8p[b].count, 128u) * 8ull;
          if (bi == blocks.end() || bi->second.size() < need) miss = true;
          else memcpy(&t7c[k * 128ull * 8], bi->second.data(), need * 4);
        }
      }
      list[g] = it->second;
    }
    if (miss) {
      ++incomplete;
      continue;
    }
    // DCS's Parse on the dumped inputs
    uint32_t cb0[4];
    memcpy(cb0, c0b.data(), 16);
    const UINT capRec = (std::max)(recs * 2u + 1024u, 65536u);
    ID3D11Buffer* bT0 = D.Structured(4, (UINT)(std::max<size_t>(t0.size() / 4, 1)), t0.empty() ? nullptr : t0.data(), false);
    ID3D11Buffer* bT1 = D.Structured(4, (UINT)(std::max<size_t>(t1.size() / 4, 1)), t1.empty() ? nullptr : t1.data(), false);
    ID3D11Buffer* bT2 = D.Structured(32, (UINT)(std::max<size_t>(t2.size() / 32, 1)), t2.empty() ? nullptr : t2.data(), false);
    ID3D11Buffer* bT3 = D.Structured(64, (UINT)(t3.size() / 64), t3.data(), false);
    ID3D11Buffer* bT4 = D.Structured(48, (UINT)(t4.size() / 48), t4.data(), false);
    ID3D11Buffer* bT6 = D.Structured(120, (UINT)(std::max<size_t>(t6.size() / 120, 1)), t6.empty() ? nullptr : t6.data(), false);
    ID3D11Buffer* bT7 = D.Structured(32, (UINT)(t7c.size() / 8), t7c.data(), false);
    ID3D11Buffer* bT8 = D.Structured(20, (UINT)t8c.size(), t8c.data(), false);
    ID3D11Buffer* bT9 = D.Structured(4, x, list.data(), false);
    ID3D11Buffer* uSums = D.Typed(8, true);
    ID3D11Buffer* uMain = D.Structured(64, capRec, nullptr, true);
    ID3D11Buffer* uPar = D.Structured(64, capRec, nullptr, true);
    ID3D11Buffer* uAir = D.Structured(32, 65536, nullptr, true);
    ID3D11Buffer* uOmni = D.Structured(48, 65536, nullptr, true);
    ID3D11Buffer* uSpot = D.Structured(80, 65536, nullptr, true);
    ID3D11Buffer* uLc = D.Typed(4, true);
    std::vector<uint8_t> c1v(c1b.empty() ? 816 : c1b.size(), 0);
    if (!c1b.empty()) memcpy(c1v.data(), c1b.data(), c1b.size());
    ID3D11Buffer* c0 = D.Cb(cb0, 16);
    ID3D11Buffer* c1 = D.Cb(c1v.data(), (UINT)c1v.size());
    ID3D11Buffer* c10 = D.Cb(c10b.data(), (UINT)c10b.size());
    ID3D11Buffer* c11 = D.Cb(c11b.data(), (UINT)c11b.size());
    D3D11_TEXTURE2D_DESC td{1, 1, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    float px[4] = {1, 1, 1, 1};
    D3D11_SUBRESOURCE_DATA tsd{px, 16, 16};
    ID3D11Texture2D* tex = nullptr;
    D.d->CreateTexture2D(&td, &tsd, &tex);
    ID3D11ShaderResourceView* tv = nullptr;
    if (tex) D.d->CreateShaderResourceView(tex, nullptr, &tv);
    ID3D11ShaderResourceView* srv[10] = {
        D.Srv(bT0, (UINT)(std::max<size_t>(t0.size() / 4, 1))),   D.Srv(bT1, (UINT)(std::max<size_t>(t1.size() / 4, 1))),
        D.Srv(bT2, (UINT)(std::max<size_t>(t2.size() / 32, 1))),  D.Srv(bT3, (UINT)(t3.size() / 64)),
        D.Srv(bT4, (UINT)(t4.size() / 48)),                        tv,
        D.Srv(bT6, (UINT)(std::max<size_t>(t6.size() / 120, 1))), D.Srv(bT7, (UINT)(t7c.size() / 8)),
        D.Srv(bT8, (UINT)t8c.size()),                              D.Srv(bT9, x)};
    ID3D11UnorderedAccessView* uav[7] = {D.Uav(uSums, 8, DXGI_FORMAT_R32_UINT), D.Uav(uMain, capRec), D.Uav(uPar, capRec),
                                         D.Uav(uAir, 65536), D.Uav(uOmni, 65536), D.Uav(uSpot, 65536),
                                         D.Uav(uLc, 4, DXGI_FORMAT_R32_UINT)};
    ID3D11Buffer* cbs[12] = {c0, c1, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, c10, c11};
    D.c->CSSetShader(cs, nullptr, 0);
    D.c->CSSetShaderResources(0, 10, srv);
    D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
    D.c->CSSetConstantBuffers(0, 12, cbs);
    D.c->Dispatch(x, 1, 1);
    ID3D11UnorderedAccessView* nu[7] = {};
    D.c->CSSetUnorderedAccessViews(0, 7, nu, nullptr);
    const std::vector<uint32_t> sums = D.Read(uSums), mainG = D.Read(uMain);
    // multiset of 16-word records
    auto recsOf = [](const uint32_t* w, size_t n) {
      std::vector<std::array<uint32_t, 16>> r(n);
      for (size_t i = 0; i < n; ++i) memcpy(r[i].data(), w + i * 16, 64);
      std::sort(r.begin(), r.end());
      return r;
    };
    const size_t nG = (std::min<size_t>)(sums.empty() ? 0 : sums[0], capRec);
    const auto rd0 = recsOf(reinterpret_cast<const uint32_t*>(mainb.data()), recs);
    const auto rg = recsOf(mainG.data(), nG);
    ++ran;
    recsTotal += recs;
    // what the proof is about: the bucket (word 0), word 1 and the pivot (words 2-4). The other words come from inputs
    // this replay stands in for (the 1x1 light palette texture t5) or that it renumbers (packed blocks / instances).
    auto proofWords = [](const std::vector<std::array<uint32_t, 16>>& r) {
      std::vector<std::array<uint32_t, 5>> o(r.size());
      for (size_t i = 0; i < r.size(); ++i) memcpy(o[i].data(), r[i].data(), 20);
      std::sort(o.begin(), o.end());
      return o;
    };
    if (proofWords(rd0) == proofWords(rg)) ++exactProof;
    if (rd0 == rg) ++exact;
    else if (getenv("QV_EOR_FIXDIAG")) {
      printf("  empty oracle fixture %s: DCS's Parse wrote %zu records, the dump has %u (inputs incomplete?)\n", dir.c_str(),
             nG, recs);
      // which record words differ (as columns): the packed test layout renumbers blocks and instances
      std::string cols;
      for (int w = 0; w < 16 && rd0.size() == rg.size(); ++w) {
        std::vector<uint32_t> ca(rd0.size()), cb(rg.size());
        for (size_t i = 0; i < rd0.size(); ++i) ca[i] = rd0[i][w], cb[i] = rg[i][w];
        std::sort(ca.begin(), ca.end()), std::sort(cb.begin(), cb.end());
        if (ca != cb) cols += " " + std::to_string(w);
      }
      printf("  empty oracle fixture: record words that differ (as columns):%s\n", cols.c_str());
    }
    // the oracle on the same data
    Tables tb;
    tb.obj = reinterpret_cast<const Obj*>(t3.data()), tb.nObj = t3.size() / 64;
    tb.lod = reinterpret_cast<const Lod*>(t4.data()), tb.nLod = t4.size() / 48;
    tb.sub = reinterpret_cast<const SubObj*>(subb.data()), tb.nSub = subb.size() / 76;
    Cam cam;
    Result r;
    if (CamFrom(c10b.data(), c10b.size(), c11b.data(), c11b.size(), cam)) {
      EvalDispatchS(v, tb, cam, t9p, x, x, t8p, n8,
                    [&](uint32_t b, uint32_t count) -> const uint32_t* {
                      auto it = blocks.find(b);
                      return it == blocks.end() || it->second.size() < (std::min)(count, 128u) * 8ull ? nullptr
                                                                                                    : it->second.data();
                    },
                    r);
      if (!subb.empty()) CloseChildren(tb, r);
    } else r.all = true;
    for (const auto& rec : rd0)
      if (!r.Possible(rec[0] & 0xffffff)) ++falseEmpty;
    (void)falseParent;
    for (ID3D11ShaderResourceView* s2 : srv)
      if (s2) s2->Release();
    for (ID3D11UnorderedAccessView* u2 : uav)
      if (u2) u2->Release();
    for (ID3D11Buffer* b2 : {bT0, bT1, bT2, bT3, bT4, bT6, bT7, bT8, bT9, uSums, uMain, uPar, uAir, uOmni, uSpot, uLc, c0, c1, c10, c11})
      if (b2) b2->Release();
    if (tex) tex->Release();
  }
  printf("  empty oracle fixtures (%s): %zu dumped chains found, %llu run, bucket + pivot words equal %llu, whole records "
         "equal %llu, %llu records, %llu false empty, %llu incomplete\n",
         v == kSimple ? "INSTANCER50" : "INSTANCER52", dirs.size(), (unsigned long long)ran,
         (unsigned long long)exactProof, (unsigned long long)exact, (unsigned long long)recsTotal,
         (unsigned long long)falseEmpty, (unsigned long long)incomplete);
  if (!ran) {
    QvSkip("empty oracle fixtures: no complete dumped chain of this layout under QV_EOR_FIXTURES\n");
    return;
  }
  Check(exactProof == ran, "empty oracle fixtures: DCS's Parse on the dumped live inputs writes exactly the dumped records' "
                           "buckets and pivots, record for record (the capture holds every input the proof is about; "
                           "levers audit E8)");
  Check(falseEmpty == 0, "empty oracle fixtures: on live data every bucket DCS's Parse wrote is possible for the oracle");
}

// [D3D] EmptyItemSkipCascade alone (QV_EICASC_ONLY=1): the pure parts, then DCS's own Parse kernels.
void RunCells() {
  eolt::CellBoxes(), eolt::CellList();
  Dev D;
  if (!D.Make()) return QvSkip("empty items cascade: WARP not available\n");
  for (Variant v : {kSimple, kPacked}) {
    const std::vector<uint8_t> blob = FindParse(v);
    ID3D11ComputeShader* cs = nullptr;
    if (blob.empty() || FAILED(D.d->CreateComputeShader(blob.data(), blob.size(), nullptr, &cs)) || !cs) {
      QvSkip("empty items cascade: DCS's Parse kernel not in this PC's metashaders2 cache\n");
      continue;
    }
    KernelTests(D, cs, v, getenv("QV_EOR_SCENES") ? atoi(getenv("QV_EOR_SCENES")) : 25);
    cs->Release();
  }
}

void Run() {
  eolt::MadeList();
  eolt::ViewCells();
  eolt::ViewList();
  eolt::CellBoxes();
  eolt::CellList();
  eolt::Flight();
  // pure parts
  {
    // A chain's block list whose copy failed (no staging buffer: x > 0, nothing copied) has no block to read again:
    // the recheck's pick was `% min(x, 0)`, an integer divide fault on the payload worker.
    Check(eolive::RecheckSpan(117, 0) == 0 && eolive::RecheckSpan(0, 468) == 0 && eolive::RecheckSpan(117, 468) == 117 &&
              eolive::RecheckSpan(4096, 117) == 117,
          "empty oracle: the recheck picks only among the listed blocks that were copied (none: no recheck)");
    // The fast proof's block summary belongs to one fetch of the block: a block fetched again (possibly into the freed
    // vector's address, same size and count) is summarized again; fetch ids never repeat, in any cache.
    eolive::BlockCache bc;
    const uint64_t f1 = eolive::NextFetchId(), f2 = eolive::NextFetchId();
    bc.fetchId[0x2f41] = f1;
    eolive::Sum s;
    const bool fresh0 = eolive::SumCurrent(s, eolive::FetchIdOf(bc, 0x2f41), 1024, 128, 1);
    s.fetch = f1, s.n = 1024, s.count = 128, s.v = 1;
    const bool same = eolive::SumCurrent(s, eolive::FetchIdOf(bc, 0x2f41), 1024, 128, 1);
    bc.fetchId[0x2f41] = f2;  // fetched again: the same size and count
    const bool refetched = eolive::SumCurrent(s, eolive::FetchIdOf(bc, 0x2f41), 1024, 128, 1);
    const bool unknown = eolive::SumCurrent(s, eolive::FetchIdOf(bc, 0x2f42), 1024, 128, 1);
    Check(f1 != 0 && f2 > f1 && !fresh0 && same && !refetched && !unknown &&
              !eolive::SumCurrent(s, f1, 1016, 128, 1) && !eolive::SumCurrent(s, f1, 1024, 127, 1) &&
              !eolive::SumCurrent(s, f1, 1024, 128, 2),
          "empty oracle: a block summary is reused only for the fetch it was built from (a refetch, another size, "
          "count or kernel variant: built again)");
  }
  {
    uint32_t w[8] = {7, 0, 0, 0, 0x3f800000u, 0, 0x3f000000u, 1};  // type 7, Xaxis (1, 0), seed 0.5, option 1
    const Inst in = Decode(kSimple, w);
    Check(in.type == 7 && std::fabs(in.s - std::sqrt(1.25f)) < 1e-6f && std::fabs(in.zlen - 1.0f) < 1e-6f,
          "empty oracle: simple layout decode (type, |X| with the seed term of option 1, |Z|)");
    uint32_t p[8] = {0, 0, 0, 0xffffu, 0, 0, 0, 0};
    Check(Decode(kPacked, p).type == -1, "empty oracle: packed layout: type 0xffff = no instance");
    Result r;
    r.Mark(static_cast<int32_t>(0xff000005u));
    Check(r.Possible(5) && !r.Possible(4) && !r.Possible(6), "empty oracle: buckets keyed by type & 0xffffff");
  }
  Dev D;
  if (!D.Make()) {
    QvSkip("empty oracle: WARP not available\n");
    return;
  }
  const int perMode = getenv("QV_EOR_SCENES") ? atoi(getenv("QV_EOR_SCENES")) : 25;
  for (Variant v : {kSimple, kPacked}) {
    const std::vector<uint8_t> blob = FindParse(v);
    ID3D11ComputeShader* cs = nullptr;
    if (blob.empty() || FAILED(D.d->CreateComputeShader(blob.data(), blob.size(), nullptr, &cs)) || !cs) {
      QvSkip("empty oracle: DCS's Parse kernel (%s) not in this PC's metashaders2 cache: kernel and live tests\n",
             v == kSimple ? "INSTANCER50" : "INSTANCER52");
      continue;
    }
    KernelTests(D, cs, v, perMode);
    const std::vector<uint8_t> other = FindParse(v == kSimple ? kPacked : kSimple);
    ID3D11ComputeShader* wrong = nullptr;
    if (!other.empty() && SUCCEEDED(D.d->CreateComputeShader(other.data(), other.size(), nullptr, &wrong)) && wrong) {
      WrongKernelTest(D, wrong, v, perMode);
      wrong->Release();
    }
    FixtureTests(D, cs, v, getenv("QV_EOR_FIXTURES"));
    if (v == kSimple) LiveTests(D, cs);
    cs->Release();
  }
  D.c->Release();
  D.d->Release();
}

}  // namespace eotest
