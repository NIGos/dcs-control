// Empty indirect draws (rt-audit 2026-12-05 lever L2, step 1): the conservative empty-bucket proof (empty_oracle.h) and
// its read-only live check (empty_live.h, [RtMeasure] EmptyOracle).
// - DCS's own Parse kernels (both variants, from this PC's metashaders2 cache: the file whose key is
//   metashaders/terrain/compute/computemanager.fx with INSTANCER50 / INSTANCER52; SKIP when absent) on WARP over random
//   scenes (perspective and ortho cameras, instances on LOD boundaries, spheres straddling frustum planes): every
//   bucket the kernel writes and every parent type it appends is "possible" for the oracle (0 false empty).
// - The live path end to end on WARP: the observer and the draw hook capture a chain run by DCS's kernel, the worker
//   identifies the layout by output, proves the empty buckets, checks the counts; keys off = nothing installed.
#pragma once

namespace eotest {
using namespace eoracle;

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
  // release
  for (auto* x : srv) if (x) x->Release();
  for (auto* x : uav) if (x) x->Release();
  for (ID3D11Buffer* x : {bObj, bLod, bT7, bT8, bT9, bA0, bA1, bA2, bL6, uSums, uMain, uPar, uAir, uOmni, uSpot, uLc, c0, c1, c10, c11}) if (x) x->Release();
  tex->Release();
  return ok;
}

// The Parse DXBC of a layout from this PC's metashaders2 cache (empty: not found).
std::vector<uint8_t> FindParse(Variant v) {
  wchar_t prof[MAX_PATH];
  const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH);
  if (!n || n >= MAX_PATH) return {};
  const std::wstring dir = std::wstring(prof) + L"\\Saved Games\\DCS\\metashaders2\\";
  WIN32_FIND_DATAW fd{};
  HANDLE h = FindFirstFileW((dir + L"*.meta2").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return {};
  std::vector<uint8_t> out;
  const char* want = v == kSimple ? "INSTANCER50" : "INSTANCER52";
  do {
    const std::wstring f = dir + fd.cFileName;
    std::vector<uint8_t> b;
    if (!pep::ReadFileBytes(f, b, 64ull << 20)) continue;
    const std::string head(reinterpret_cast<const char*>(b.data()), (std::min)(b.size(), size_t(8192)));
    if (head.find("compute/computemanager.fx") == std::string::npos || head.find(want) == std::string::npos) continue;
    out = FirstDxbc(b);
    if (!out.empty()) break;
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  return out;
}

void KernelTests(Dev& D, ID3D11ComputeShader* cs, Variant v, int perMode) {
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
    Check(st.falseEmpty == 0 && st.falseParent == 0 && st.cases == static_cast<uint64_t>(perMode) && st.caught > 0,
          "empty oracle: DCS's Parse kernel on the test device (WARP, or the adapter with QV_EOR_HW=1): every bucket it writes and every parent it appends is possible "
          "(0 false empty), and some empty buckets are proven");
  }
}

// The live path end to end: observer + draw hook + read-back + worker on DCS's kernel.
void LiveTests(Dev& D, ID3D11ComputeShader* cs) {
  std::mt19937 g(77);
  Scene s = Make(g, kSimple, false, 0);
  for (Obj& o : s.obj) o.subCount = 0;  // no parents: the children table is not needed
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
  // on: per iteration one frame, one chain (DCS's Parse, then the addsubobjects stand-in), its draws
  std::vector<uint8_t> nopCode;
  std::string err;
  ID3D11ComputeShader* asubCs = nullptr;
  if (chainfast::Compile("[numthreads(1,1,1)] void main() {}", "qv_eo_asub_standin", nopCode, &err))
    D.d->CreateComputeShader(nopCode.data(), nopCode.size(), nullptr, &asubCs);
  ID3D11Buffer* sa0 = D.Structured(64, 4, nullptr, false);
  ID3D11Buffer* sa1 = D.Structured(76, 4, nullptr, false);
  ID3D11Buffer* sa3 = D.Typed(4, false);
  ID3D11Buffer* ua3 = D.Structured(4, 4, nullptr, true);
  ID3D11Buffer* ua1 = D.Structured(64, 4, nullptr, true);
  ID3D11Buffer* ua2 = D.Structured(64, 4, nullptr, true);
  ID3D11ShaderResourceView* asrv[5] = {D.Srv(sa0, 4), D.Srv(sa1, 4), D.Srv(sa0, 4), D.Srv(sa3, 4, DXGI_FORMAT_R32_FLOAT),
                                       D.Srv(sa3, 4, DXGI_FORMAT_R32_UINT)};
  ID3D11UnorderedAccessView* auav[4] = {D.Uav(uSums, 8, DXGI_FORMAT_R32_UINT), D.Uav(ua1, 4), D.Uav(ua2, 4), D.Uav(ua3, 4)};  // distinct buffers (one buffer in two UAV slots drops the call)
  eolive::g_on = true;
  eolive::g_every = 1;
  ID3D11Buffer* argBuf = nullptr;
  UINT nDraws = 0;
  uint64_t wantEmpty = 0, wantProven = 0;
  bool firstOk = false, captured = false, asubSeen = false;
  uint64_t stagingAfterFirst = 0, soakBad = 0;
  const int iters = getenv("QV_EOR_SOAK") ? atoi(getenv("QV_EOR_SOAK")) : 60;
  for (int it = 0; it < iters; ++it) {
    const uint64_t f = 6000 + static_cast<uint64_t>(it) * 3;
    const UINT zero4[4] = {0, 0, 0, 0};
    D.c->ClearUnorderedAccessViewUint(uav[0], zero4);
    D.c->CSSetShader(cs, nullptr, 0);
    D.c->CSSetShaderResources(0, 10, srv);
    D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
    D.c->CSSetConstantBuffers(0, 12, cbs);
    eolive::g_samples = 0;
    eolive::FrameStep(D.c, f);
    eolive::ObsOnSet(D.c, cs);
    eolive::ObsDispatch(D.c, cs, (UINT)s.list.size(), 1, 1);
    D.c->Dispatch((UINT)s.list.size(), 1, 1);
    if (it == 0) captured = eolive::g_cur >= 0 && eolive::g_kind[cs] == eolive::kParseBlocks;
    if (asubCs) {
      D.c->CSSetShader(asubCs, nullptr, 0);
      D.c->CSSetShaderResources(0, 5, asrv);
      D.c->CSSetUnorderedAccessViews(0, 4, auav, nullptr);
      eolive::ObsOnSet(D.c, asubCs);
      eolive::ObsDispatch(D.c, asubCs, 1, 1, 1);
      D.c->Dispatch(1, 1, 1);
    }
    if (it == 0) {
      asubSeen = asubCs && eolive::g_kind[asubCs] == eolive::kAsub;
      if (!asubSeen) {
        asubg::BindSig b;
        ID3D11ShaderResourceView* sr[5] = {};
        ID3D11UnorderedAccessView* u[4] = {};
        D.c->CSGetShaderResources(0, 5, sr);
        D.c->CSGetUnorderedAccessViews(0, 4, u);
        for (int i = 0; i < 5; ++i) b.srv[i] = asubg::SigOf(sr[i]);
        for (int i = 0; i < 4; ++i) b.uav[i] = asubg::SigOf(u[i]);
        printf("  empty oracle live: stand-in cs %p kind %d err '%s'; srv strides %u %u %u %u/%d %u/%d uav %u/%d %u %u %u\n", (void*)asubCs,
               asubCs ? (int)eolive::g_kind[asubCs] : -1, err.c_str(), b.srv[0].stride, b.srv[1].stride, b.srv[2].stride,
               b.srv[3].stride, (int)b.srv[3].fmt, b.srv[4].stride, (int)b.srv[4].fmt, b.uav[0].stride, (int)b.uav[0].fmt,
               b.uav[1].stride, b.uav[2].stride, b.uav[3].stride);
        for (auto* v : sr) if (v) v->Release();
        for (auto* v : u) if (v) v->Release();
      }
      // the counts DCS's later kernels would give, from the kernel's output
      const std::vector<uint32_t> sums = D.Read(uSums), mainB = D.Read(uMain);
      std::map<uint32_t, uint32_t> cnt;
      for (uint32_t i = 0; i < (std::min)(sums[0], cap); ++i) ++cnt[mainB[i * 16] & 0xffffff];
      Tables t;
      t.obj = s.obj.data(), t.nObj = s.obj.size(), t.lod = s.lod.data(), t.nLod = s.lod.size();
      Result r;
      EvalDispatch(kSimple, t, s.cam, s.list.data(), s.list.size(), (uint32_t)s.list.size(), s.blocks.data(),
                   s.blocks.size(), s.t7.data(), nInst, r);
      std::vector<uint32_t> args;
      for (const Lod& Lr : s.lod) {
        const uint32_t b = static_cast<uint32_t>(Lr.iFragment) & 0xffffff;
        const uint32_t n = cnt.count(b) ? cnt[b] : 0;
        uint32_t e[8] = {36, n, 0, 0, 0, 0, 0, b};
        args.insert(args.end(), e, e + 8);
        if (!n) ++wantEmpty, wantProven += r.Possible(b) ? 0 : 1;
      }
      D3D11_BUFFER_DESC ad{static_cast<UINT>(args.size() * 4), D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
      D3D11_SUBRESOURCE_DATA asd{args.data(), 0, 0};
      D.d->CreateBuffer(&ad, &asd, &argBuf);
      nDraws = static_cast<UINT>(args.size() / 8);
    }
    for (UINT j = 0; j < nDraws; ++j) eolive::OnDraw(D.c, D.d, argBuf, j * 32, rtm::kPGBuffer, 1000);
    {
      std::lock_guard<std::mutex> lock(eolive::g_aggMu);
      eolive::g_agg = eolive::Agg{};
    }
    eolive::FrameStep(D.c, f + 1);  // ends the capture, then maps it once the device is done (no wait)
    for (int i = 0; i < 400; ++i) {
      {
        std::lock_guard<std::mutex> lock(eolive::g_jobMu);
        if (!eolive::g_jobs.empty()) break;
      }
      Sleep(2);
      eolive::FrameStep(D.c, f + 1);
    }
    eolive::WorkerRun(1e9);
    eolive::Agg a;
    {
      std::lock_guard<std::mutex> lock(eolive::g_aggMu);
      a = eolive::g_agg;
    }
    const eolive::PassAgg& p = a.p[rtm::kPGBuffer];
    const bool ok = a.jobs == 1 && a.incomplete == 0 && a.parses == 1 && a.simple == 1 && a.unidentified == 0 &&
                    p.draws == nDraws && p.empty == wantEmpty && p.proven == wantProven && p.falseEmpty == 0 &&
                    a.countOk == nDraws && a.countBad == 0;
    if (it == 0) {
      firstOk = ok && captured && wantProven > 0;
      printf("  empty oracle live: %u draws, %llu empty, %llu proven (want %llu), count check %llu ok %llu bad, layout "
             "simple %llu packed %llu unidentified %llu, incomplete %llu\n",
             nDraws, (unsigned long long)p.empty, (unsigned long long)p.proven, (unsigned long long)wantProven,
             (unsigned long long)a.countOk, (unsigned long long)a.countBad, (unsigned long long)a.simple,
             (unsigned long long)a.packed, (unsigned long long)a.unidentified, (unsigned long long)a.incomplete);
    } else if (!ok) ++soakBad;
    eolive::FrameStep(D.c, f + 2);  // unmap
    if (it == 0) stagingAfterFirst = eolive::g_staging;
    else if (eolive::g_staging != stagingAfterFirst) ++soakBad;
  }
  printf("  empty oracle live: %d captures, staging %.1f MB after the first and %.1f MB after the last, %llu bad\n", iters,
         stagingAfterFirst / 1048576.0, eolive::g_staging / 1048576.0, (unsigned long long)soakBad);
  Check(asubSeen, "empty oracle live: the addsubobjects signature is classified (the chain's completeness needs it)");
  Check(firstOk,
        "empty oracle live: one chain captured through the observer and the draw hook, the layout identified by output, "
        "the proven empty draws as the oracle on the same inputs, every count = the kernel's records of its bucket");
  Check(soakBad == 0 && stagingAfterFirst > 0 && eolive::g_staging == stagingAfterFirst,
        "empty oracle live: repeated captures reuse their staging copies (no growth) and every one is complete and equal");
  // DCS-like frames (flight 20261206-0258 replay): 9 chains per frame, each with many binds (the Parse object bound
  // again and again, an unrelated object bound in between), the dispatch reported with a STALE object pointer (the
  // CSSetShader hook missed the bind), the chain's addsubobjects, then the pass draws; the capture target rotates by
  // itself (no reset of the sample counter). Every frame must give one complete capture.
  {
    std::vector<uint8_t> otherCode;
    ID3D11ComputeShader* otherCs = nullptr;
    if (chainfast::Compile("RWBuffer<uint> o : register(u7); [numthreads(1,1,1)] void main() { o[0] = 1; }", "qv_eo_other", otherCode, &err))
      D.d->CreateComputeShader(otherCode.data(), otherCode.size(), nullptr, &otherCs);
    eolive::g_samples = 0;
    uint64_t caps = 0, bad = 0, starts0 = eolive::c_starts.load(), stale0 = eolive::c_stale.load();
    const int frames = 18;
    for (int fr = 0; fr < frames; ++fr) {
      const uint64_t f = 20000 + static_cast<uint64_t>(fr) * 3;
      {
        std::lock_guard<std::mutex> lock(eolive::g_aggMu);
        eolive::g_agg = eolive::Agg{};
      }
      eolive::FrameStep(D.c, f);
      for (int ch = 0; ch < 9; ++ch) {
        const UINT zero4[4] = {0, 0, 0, 0};
        D.c->ClearUnorderedAccessViewUint(uav[0], zero4);
        for (int b = 0; b < 6; ++b) {  // DCS binds a lot between dispatches
          if (otherCs) eolive::ObsOnSet(D.c, otherCs);
          eolive::ObsOnSet(D.c, cs);
        }
        D.c->CSSetShader(cs, nullptr, 0);
        D.c->CSSetShaderResources(0, 10, srv);
        D.c->CSSetUnorderedAccessViews(0, 7, uav, nullptr);
        D.c->CSSetConstantBuffers(0, 12, cbs);
        eolive::ObsDispatch(D.c, asubCs, (UINT)s.list.size(), 1, 1);  // stale pointer: the asub object
        D.c->Dispatch((UINT)s.list.size(), 1, 1);
        if (asubCs) {
          D.c->CSSetShader(asubCs, nullptr, 0);
          D.c->CSSetShaderResources(0, 5, asrv);
          D.c->CSSetUnorderedAccessViews(0, 4, auav, nullptr);
          eolive::ObsOnSet(D.c, asubCs);
          eolive::ObsDispatch(D.c, cs, 1, 1, 1);  // stale pointer: the Parse object
          D.c->Dispatch(1, 1, 1);
        }
        for (UINT j = 0; j < nDraws; ++j) eolive::OnDraw(D.c, D.d, argBuf, j * 32, rtm::kPGBuffer, 1000);
      }
      eolive::FrameStep(D.c, f + 1);
      for (int i = 0; i < 400; ++i) {
        {
          std::lock_guard<std::mutex> lock(eolive::g_jobMu);
          if (!eolive::g_jobs.empty()) break;
        }
        Sleep(2);
        eolive::FrameStep(D.c, f + 1);
      }
      eolive::WorkerRun(1e9);
      eolive::Agg a;
      {
        std::lock_guard<std::mutex> lock(eolive::g_aggMu);
        a = eolive::g_agg;
      }
      const eolive::PassAgg& p = a.p[rtm::kPGBuffer];
      caps += a.jobs;
      if (!(a.jobs == 1 && a.incomplete == 0 && a.unidentified == 0 && p.proven == wantProven && p.falseEmpty == 0 &&
            a.countBad == 0))
        ++bad;
      eolive::FrameStep(D.c, f + 2);
    }
    printf("  empty oracle live replay: %d DCS-like frames (9 chains, 13 binds per chain, stale object pointers): %llu "
           "captures, %llu bad, %llu capture starts, %llu stale pointers seen\n",
           frames, (unsigned long long)caps, (unsigned long long)bad,
           (unsigned long long)(eolive::c_starts.load() - starts0), (unsigned long long)(eolive::c_stale.load() - stale0));
    Check(caps == static_cast<uint64_t>(frames) && bad == 0 && eolive::g_kind[cs] == eolive::kParseBlocks &&
              (!asubCs || eolive::g_kind[asubCs] == eolive::kAsub),
          "empty oracle live: DCS-like frames (many binds, stale object pointers, rotating target): one complete, correct "
          "capture per frame; both objects keep their right kind");
    if (otherCs) otherCs->Release();
  }
  eolive::g_on = false;
  eolive::ReleaseAll();
  ID3D11UnorderedAccessView* nu[7] = {};
  D.c->CSSetUnorderedAccessViews(0, 7, nu, nullptr);
  for (auto* x : srv) if (x) x->Release();
  for (auto* x : uav) if (x) x->Release();
  for (ID3D11Buffer* x : {bObj, bLod, bT7, bT8, bT9, bA0, bA2, bL6, uSums, uMain, uPar, uAir, uOmni, uSpot, uLc, c0, c1, c10, c11, argBuf})
    if (x) x->Release();
  if (tex) tex->Release();
  for (auto* x : asrv) if (x) x->Release();
  for (auto* x : auav) if (x) x->Release();
  for (ID3D11Buffer* x : {sa0, sa1, sa3, ua1, ua2, ua3}) if (x) x->Release();
  if (asubCs) asubCs->Release();
}

void Run() {
  // pure parts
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
    if (v == kSimple) LiveTests(D, cs);
    cs->Release();
  }
  D.c->Release();
  D.d->Release();
}

}  // namespace eotest
