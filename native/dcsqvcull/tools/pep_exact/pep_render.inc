// pep_exact render (included by pep_exact.cpp): captured terrain draws, stock two-pass against the merged pass.

namespace render {

constexpr UINT kWP = 624, kHP = 616, kWF = 1132, kHF = 1120;  // DCS's periphery / focus G-buffer sizes (census)
constexpr int kNumGb = 5;                                      // five R8G8_UNORM slices + motion vectors (R16G16_FLOAT)
enum Fam : int { kSurface = 0, kSplat = 1, kFamCount };

struct Family {
  std::string name;
  std::vector<uint8_t> vsB, psB, vsSwap;
  Refl vsR, psR;
  pep::PatchResult vc;
  pep::PsPatchResult pc;
  pept::MvShape mv;
  bool mergeable = false;
  std::string why;
  Ref<ID3D11VertexShader> vs, vsClone, vsCloneSwap;
  Ref<ID3D11PixelShader> ps, psClone;
  Ref<ID3D11InputLayout> il;
  std::vector<Ref<ID3D11Buffer>> vbs;  // splatmap: one buffer per vertex input element
  Bound res, resPs;                     // per stage (DCS binds other resources at the same slots): VS / PS; cb0 is per draw
  Ref<ID3D11Buffer> injVs, injPs;
  uint32_t vertices = 0;
};
struct Draw {
  int fam = 0;
  bool mergeable = true;  // false: drawn as another family would be (never merged)
  bool periphOnly = false, focusOnlyDropFrame3 = false;
  Ref<ID3D11Buffer> ib, cb0;
  UINT count = 0;
  uint32_t ibNo = 0, prims = 0;
  uint64_t id = 0, key = 0;
};
struct ViewSet {  // DCS's targets of one view
  UINT w = 0, h = 0;
  Ref<ID3D11Texture2D> gb, mv, ds;
  Ref<ID3D11RenderTargetView> rtv[kNumGb + 1];
  Ref<ID3D11DepthStencilView> dsv;
  Ref<ID3D11ShaderResourceView> srvDepth, srvStencil;
  ID3D11Resource* tex[kNumGb + 1] = {};
  UINT sub[kNumGb + 1] = {};
};
static bool MakeViewSet(ID3D11Device* d, UINT w, UINT h, ViewSet& v) {
  v.w = w, v.h = h;
  D3D11_TEXTURE2D_DESC td = {w, h, 1, kNumGb, DXGI_FORMAT_R8G8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
                             D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
  if (FAILED(d->CreateTexture2D(&td, nullptr, v.gb.Put()))) return false;
  for (UINT s = 0; s < kNumGb; ++s) {
    D3D11_RENDER_TARGET_VIEW_DESC rv = {};
    rv.Format = DXGI_FORMAT_R8G8_UNORM;
    rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
    rv.Texture2DArray.FirstArraySlice = s, rv.Texture2DArray.ArraySize = 1;
    if (FAILED(d->CreateRenderTargetView(v.gb, &rv, v.rtv[s].Put()))) return false;
    v.tex[s] = v.gb, v.sub[s] = D3D11CalcSubresource(0, s, 1);
  }
  td.ArraySize = 1, td.Format = DXGI_FORMAT_R16G16_FLOAT;
  if (FAILED(d->CreateTexture2D(&td, nullptr, v.mv.Put())) || FAILED(d->CreateRenderTargetView(v.mv, nullptr, v.rtv[kNumGb].Put()))) return false;
  v.tex[kNumGb] = v.mv, v.sub[kNumGb] = 0;
  td.Format = DXGI_FORMAT_R32G8X24_TYPELESS, td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
  if (FAILED(d->CreateTexture2D(&td, nullptr, v.ds.Put()))) return false;
  D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
  dv.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
  if (FAILED(d->CreateDepthStencilView(v.ds, &dv, v.dsv.Put()))) return false;
  D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
  sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, sv.Texture2D.MipLevels = 1;
  sv.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
  if (FAILED(d->CreateShaderResourceView(v.ds, &sv, v.srvDepth.Put()))) return false;
  sv.Format = DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
  return SUCCEEDED(d->CreateShaderResourceView(v.ds, &sv, v.srvStencil.Put()));
}
static void ClearViewSet(ID3D11DeviceContext* c, ViewSet& v) {
  const float z[4] = {0, 0, 0, 0};
  for (auto& r : v.rtv) c->ClearRenderTargetView(r, z);
  c->ClearDepthStencilView(v.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0);
}
// Every texel of a subresource, tightly packed.
static std::vector<uint8_t> Read(Dev& dv, ID3D11Resource* res, UINT sub, UINT w, UINT h, UINT bpp, DXGI_FORMAT fmt) {
  D3D11_TEXTURE2D_DESC td = {w, h, 1, 1, fmt, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
  Ref<ID3D11Texture2D> st;
  std::vector<uint8_t> out(static_cast<size_t>(w) * h * bpp);
  if (FAILED(dv.d->CreateTexture2D(&td, nullptr, st.Put()))) return {};
  dv.c->CopySubresourceRegion(st, 0, 0, 0, 0, res, sub, nullptr);
  D3D11_MAPPED_SUBRESOURCE m;
  if (FAILED(dv.c->Map(st, 0, D3D11_MAP_READ, 0, &m))) return {};
  for (UINT y = 0; y < h; ++y) memcpy(&out[static_cast<size_t>(y) * w * bpp], static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, static_cast<size_t>(w) * bpp);
  dv.c->Unmap(st, 0);
  return out;
}
struct Cmp {
  uint64_t texels = 0, diff = 0, covered = 0;
  uint64_t per[kNumGb + 2] = {};  // differing texels per target (five G-buffer slices, motion vectors, depth/stencil)
  double mvMax = 0;               // the largest motion-vector difference, in pixels
  std::string first;
};
static float Half(uint16_t h) {
  const uint32_t s = (h >> 15) & 1, e = (h >> 10) & 0x1f, m = h & 0x3ff;
  float v = e == 0 ? std::ldexp(static_cast<float>(m), -24) : e == 31 ? (m ? NAN : INFINITY) : std::ldexp(static_cast<float>(m | 0x400), static_cast<int>(e) - 25);
  return s ? -v : v;
}
// Stock against merged, one view: the five G-buffer slices, the motion vectors, depth, stencil.
static Cmp Compare(Dev& dv, ViewSet& a, ViewSet& b) {
  Cmp c;
  for (int t = 0; t < kNumGb + 2; ++t) {
    const bool depth = t == kNumGb + 1;
    const UINT bpp = t < kNumGb ? 2 : t == kNumGb ? 4 : 8;
    const DXGI_FORMAT f = t < kNumGb ? DXGI_FORMAT_R8G8_UNORM : t == kNumGb ? DXGI_FORMAT_R16G16_FLOAT : DXGI_FORMAT_R32G8X24_TYPELESS;
    const std::vector<uint8_t> x = Read(dv, depth ? a.ds.p : a.tex[t], depth ? 0 : a.sub[t], a.w, a.h, bpp, f);
    const std::vector<uint8_t> y = Read(dv, depth ? b.ds.p : b.tex[t], depth ? 0 : b.sub[t], b.w, b.h, bpp, f);
    if (x.empty() || x.size() != y.size()) {
      c.diff = ~0ull, c.first = "readback";
      return c;
    }
    for (size_t i = 0; i < x.size() / bpp; ++i) {
      ++c.texels;
      const size_t n = depth ? 5 : bpp;  // depth: 32 bits + 8 stencil bits (the 24 unused bits are undefined)
      if (depth) {
        uint32_t z;
        memcpy(&z, &x[i * bpp], 4);
        c.covered += z != 0;
      }
      if (memcmp(&x[i * bpp], &y[i * bpp], n)) {
        if (!c.diff) {
          static const char* nm[] = {"gbuffer0", "gbuffer1", "gbuffer2", "gbuffer3", "gbuffer4", "motion vectors", "depth/stencil"};
          char s[160];
          snprintf(s, sizeof(s), "%s at (%zu,%zu)", nm[t], i % a.w, i / a.w);
          c.first = s;
        }
        ++c.diff, ++c.per[t];
        if (t == kNumGb)
          for (int k = 0; k < 2; ++k) {
            uint16_t ha, hb;
            memcpy(&ha, &x[i * bpp + 2 * k], 2), memcpy(&hb, &y[i * bpp + 2 * k], 2);
            const double d = std::fabs(static_cast<double>(Half(ha)) - Half(hb));
            if (d == d && d > c.mvMax) c.mvMax = d;
          }
      }
    }
  }
  return c;
}

// Solves the 3x3 system [r0; r1; r3] . (x, y, z, 1) = (a, b, c) (view-projection rows) in double.
static bool Solve(const float* r0, const float* r1, const float* r3, double a, double b, double c, float out[3]) {
  double m[3][4] = {{r0[0], r0[1], r0[2], a - r0[3]}, {r1[0], r1[1], r1[2], b - r1[3]}, {r3[0], r3[1], r3[2], c - r3[3]}};
  for (int i = 0; i < 3; ++i) {
    int p = i;
    for (int k = i + 1; k < 3; ++k)
      if (std::fabs(m[k][i]) > std::fabs(m[p][i])) p = k;
    if (std::fabs(m[p][i]) < 1e-12) return false;
    for (int k = 0; k < 4; ++k) std::swap(m[i][k], m[p][k]);
    for (int k = 0; k < 3; ++k) {
      if (k == i) continue;
      const double f = m[k][i] / m[i][i];
      for (int j = 0; j < 4; ++j) m[k][j] -= f * m[i][j];
    }
  }
  for (int i = 0; i < 3; ++i) out[i] = static_cast<float>(m[i][3] / m[i][i]);
  return true;
}

struct Scene {
  Dev* dv = nullptr;
  Family fam[kFamCount];
  std::vector<Draw> draws;  // the terrain item, in DCS's order (the periphery's; the focus skips periphOnly)
  std::vector<Draw> models; // drawn before the terrain item (stencil-marking "cockpit" draws among them)
  const Pair* pair = nullptr;
  Ref<ID3D11Buffer> pv[2][pept::kSlots];  // per-view buffers: [0] periphery, [1] focus
  Ref<ID3D11DepthStencilState> dssTerrain, dssModel;
  Ref<ID3D11RasterizerState> rs;
  Ref<ID3D11BlendState> bs;
  Ref<ID3D11Buffer> cbIndex[2];  // WARP emulation: the pixel clone's view index (cb9)
  UINT stencilRefTerrain = 0x83, stencilRefModel = 0x80;
  uint8_t sliceStencil = 0;
  ViewSet stock[2], merged[2];
  pept::EyeTargets eye;
  pept::EyePlan plan;
  pept::RowPlan rows;
  std::vector<uint8_t> predicted[pept::kSlots];
};

static bool LoadFamily(Scene& s, Fam f, const std::string& dir, const char* vsId, const char* psId, const std::vector<pep::ViewRow> pv[3]) {
  Family& m = s.fam[f];
  Dev& dv = *s.dv;
  m.name = f == kSurface ? "surface5.0" : "splatmap5.1";
  m.vsB = ReadAll(dir + "\\" + vsId + ".dxbc");
  m.psB = ReadAll(dir + "\\" + psId + ".dxbc");
  if (m.vsB.empty() || m.psB.empty() || !Reflect(m.vsB, &m.vsR) || !Reflect(m.psB, &m.psR)) return m.why = "blobs", false;
  if (FAILED(dv.d->CreateVertexShader(m.vsB.data(), m.vsB.size(), nullptr, m.vs.Put())) ||
      FAILED(dv.d->CreatePixelShader(m.psB.data(), m.psB.size(), nullptr, m.ps.Put())))
    return m.why = "stock shaders refused", false;
  pep::PatchOpts po;
  po.rows = pv[2].data(), po.nRows = static_cast<uint32_t>(pv[2].size());
  m.vc = pep::PatchVsDualPosition(m.vsB.data(), m.vsB.size(), po);
  const bool mvOk = pept::FindMvShape(m.psB.data(), m.psB.size(), &m.mv);
  pep::PsViewBuffer bufs[3] = {{7, pv[0].data(), static_cast<uint32_t>(pv[0].size())},
                               {10, pv[1].data(), static_cast<uint32_t>(pv[1].size())},
                               {11, pv[2].data(), static_cast<uint32_t>(pv[2].size())}};
  pep::PsPatchOpts pso;
  pso.bufs = bufs, pso.nBufs = 3, pso.indexName = "SV_ViewportArrayIndex", pso.indexSv = 5;
  pso.copyInput = mvOk ? m.mv.input : -1;
  if (dv.warp) pso.indexFromCb = 9;
  m.pc = pep::PatchPsViewSelect(m.psB.data(), m.psB.size(), pso);
  if (m.vc.why != pep::kPwOk) m.why = std::string("vertex clone: ") + pep::PatchWhyName(m.vc.why);
  else if (!mvOk) m.why = "pixel shader: motion vectors of another shape";
  else if (m.pc.why != pep::kPwOk) m.why = std::string("pixel clone: ") + pep::PatchWhyName(m.pc.why);
  m.mergeable = m.why.empty();
  if (m.mergeable) {
    if (dv.warp) {
      if (!SwapOutputs(m.vc.blob, m.vc.posReg, m.vc.pos2Reg, m.vsSwap) ||
          FAILED(dv.d->CreateVertexShader(m.vc.blob.data(), m.vc.blob.size(), nullptr, m.vsClone.Put())) ||
          FAILED(dv.d->CreateVertexShader(m.vsSwap.data(), m.vsSwap.size(), nullptr, m.vsCloneSwap.Put())))
        return m.why = "vertex clone refused", false;
    } else {
      nvsps::CustomSemantic sem[2] = {nvsps::MakeSemantic(nvsps::kSemXyzwRight, "NV_XYZW_RIGHT"),
                                      nvsps::MakeSemantic(nvsps::kSemViewportMask, "NV_VIEWPORT_MASK")};
      nvsps::CreateVsEx args = {nvsps::kCreateVsExVer, 2u, sem, FALSE, FALSE};
      const int st = dv.nv.createVsEx ? dv.nv.createVsEx(dv.d, m.vc.blob.data(), m.vc.blob.size(), nullptr, &args, m.vsClone.Put()) : -1;
      if (st != 0) return m.why = "CreateVertexShaderEx refused the clone (" + std::to_string(st) + ")", false;
    }
    if (FAILED(dv.d->CreatePixelShader(m.pc.blob.data(), m.pc.blob.size(), nullptr, m.psClone.Put())))
      return m.why = "pixel clone refused by CreatePixelShader", false;
  }
  return true;
}

// Family resources: random textures / samplers / cb1 / cb12 (rules), and the geometry: vertex i in front of the
// periphery camera (a grid over its view, depth varying smoothly), so captured index buffers make small triangles.
static bool MakeGeometry(Scene& s, Fam f, uint32_t vertices, uint32_t seed) {
  Family& m = s.fam[f];
  Dev& dv = *s.dv;
  m.vertices = vertices;
  Rng g(seed);
  if (!MakeBound(dv.d, m.vsR, g, std::max(256u, vertices), &m.res) || !MakeBound(dv.d, m.psR, g, 256, &m.resPs)) return false;
  const float* tc = reinterpret_cast<const float*>(s.pair->p[11].data());
  const float *r0 = tc + 4 * 20, *r1 = tc + 4 * 21, *r3 = tc + 4 * 23;
  // A square spiral from the view's centre: low vertex ids (every captured draw starts at 0) sit in the middle, where
  // the focus view looks; consecutive ids are neighbours.
  const double half = std::ceil(std::sqrt(static_cast<double>(vertices))) / 2.0 + 1.0;
  std::vector<uint32_t> geo(static_cast<size_t>(vertices) * 9);
  long sx = 0, sy = 0, dx = 1, dy = 0, legLen = 1, legPos = 0, legs = 0;
  for (uint32_t i = 0; i < vertices; ++i) {
    const double gx = 0.5 + sx / (2.0 * half), gy = 0.5 + sy / (2.0 * half);
    const double x = -0.98 + 1.96 * gx, y = 0.98 - 1.96 * gy;
    sx += dx, sy += dy;
    if (++legPos == legLen) {
      legPos = 0;
      const long t = dx;
      dx = -dy, dy = t;
      if (++legs % 2 == 0) ++legLen;
    }
    const double w = 40.0 + 25.0 * std::sin(gx * 9.0 + f) * std::cos(gy * 7.0) + 0.5 * ((i * 2654435761u) >> 28);
    float p[3] = {0, 0, 0};
    if (!Solve(r0, r1, r3, x * w, y * w, w, p)) return false;
    uint32_t* e = &geo[static_cast<size_t>(i) * 9];
    memcpy(e, p, 12);
    e[3] = i;  // nextIndex: the morph target is the vertex itself (lerp of equal points)
    const float n[3] = {0, 1, 0};
    memcpy(e + 4, n, 12);
    e[7] = FBits(1.0f), e[8] = FBits(0.0f);
  }
  for (const Bind& b : m.vsR.binds) {
    if (b.type != D3D_SIT_STRUCTURED || b.name.find("subgeometry__") == std::string::npos || b.stride != 36) continue;
    if (b.name.find("current") == std::string::npos && b.name.find("next") == std::string::npos) continue;
    m.res.bufs.push_back(MakeBuffer(dv.d, static_cast<UINT>(geo.size() * 4), D3D11_BIND_SHADER_RESOURCE, geo.data(),
                                    D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 36));
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
    vd.Format = DXGI_FORMAT_UNKNOWN, vd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, vd.Buffer.NumElements = vertices;
    m.res.srvs.emplace_back();
    if (FAILED(dv.d->CreateShaderResourceView(m.res.bufs.back(), &vd, m.res.srvs.back().Put()))) return false;
    m.res.srv[b.slot] = m.res.srvs.back();
  }
  // vertex inputs (splatmap): TEXCOORD0.x = the vertex's own index into the geometry, the rest shaped by the rules
  std::vector<D3D11_INPUT_ELEMENT_DESC> il;
  for (const Sig& sg : m.vsR.in) {
    if (sg.sv == D3D_NAME_VERTEX_ID || sg.sv == D3D_NAME_INSTANCE_ID) continue;
    const DXGI_FORMAT fm = sg.type == D3D_REGISTER_COMPONENT_UINT32 ? DXGI_FORMAT_R32G32B32A32_UINT
                         : sg.type == D3D_REGISTER_COMPONENT_SINT32 ? DXGI_FORMAT_R32G32B32A32_SINT
                                                                     : DXGI_FORMAT_R32G32B32A32_FLOAT;
    il.push_back({sg.sem.c_str(), sg.index, fm, static_cast<UINT>(il.size()), 0, D3D11_INPUT_PER_VERTEX_DATA, 0});
    std::vector<uint32_t> w(4ull * vertices);
    Fill('a', sg.sem + std::to_string(sg.index), 4, w, g);
    if (sg.sem == "TEXCOORD" && sg.index == 0)
      for (uint32_t i = 0; i < vertices; ++i) w[4ull * i] = i;
    m.vbs.push_back(MakeBuffer(dv.d, static_cast<UINT>(w.size() * 4), D3D11_BIND_VERTEX_BUFFER, w.data()));
  }
  if (!il.empty() && FAILED(dv.d->CreateInputLayout(il.data(), static_cast<UINT>(il.size()), m.vsB.data(), m.vsB.size(), m.il.Put())))
    return false;
  return true;
}

// cb0 of one draw: random (rules), the transform rows identity so the geometry stays where MakeGeometry put it.
static Ref<ID3D11Buffer> MakeCb0(Scene& s, Fam f, uint32_t seed, std::vector<uint32_t>* words) {
  const Family& m = s.fam[f];
  UINT bytes = 0;
  for (const Bind& b : m.vsR.binds)
    if (b.type == D3D_SIT_CBUFFER && b.slot == 0) bytes = std::max(bytes, b.cbBytes);
  for (const Bind& b : m.psR.binds)
    if (b.type == D3D_SIT_CBUFFER && b.slot == 0) bytes = std::max(bytes, b.cbBytes);
  std::vector<uint32_t> w((bytes + 15) / 16 * 4);
  Rng g(seed);
  Fill('r', "$Globals", 0, w, g);
  auto row = [&](int r, float a, float b, float c, float d) {
    if (4 * r + 3 < static_cast<int>(w.size())) w[4 * r] = FBits(a), w[4 * r + 1] = FBits(b), w[4 * r + 2] = FBits(c), w[4 * r + 3] = FBits(d);
  };
  row(1, 1, 0, 0, 0), row(2, 0, 1, 0, 0), row(3, 0, 0, 1, 0);
  if (f == kSurface) {
    row(7, 1, 0, 0, 0), row(8, 0, 1, 0, 0), row(9, 0, 0, 1, 0), row(10, 0, 0, 0, 1);
    w[24] = 0;  // cb0[6].x: the first vertex
  } else {
    row(6, 1, 0, 0, 0), row(7, 0, 1, 0, 0), row(8, 0, 0, 1, 0), row(9, 0, 0, 0, 1);
  }
  w[0] = FBits(static_cast<float>(seed % 4));  // the LOD
  if (words) *words = w;
  return MakeBuffer(s.dv->d, static_cast<UINT>(w.size() * 4), D3D11_BIND_CONSTANT_BUFFER, w.data());
}

enum Mode { kStock, kSlice0, kWarpView0, kWarpView1, kStereo };
// Binds a draw's state and draws it. view: whose per-view buffers (0 periphery, 1 focus). Mode: stock shaders into
// whatever targets are bound (kStock / kSlice0), the WARP emulation's two halves of a merged draw, or the real
// single-pass stereo draw (kStereo).
static void Issue(Scene& s, const Draw& d, int view, Mode mode, bool model) {
  Dev& dv = *s.dv;
  Family& m = s.fam[d.fam];
  ID3D11DeviceContext* c = dv.c;
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  c->IASetInputLayout(m.il);
  std::vector<ID3D11Buffer*> vb;
  std::vector<UINT> st(m.vbs.size(), 16), of(m.vbs.size(), 0);
  for (auto& b : m.vbs) vb.push_back(b);
  if (!vb.empty()) c->IASetVertexBuffers(0, static_cast<UINT>(vb.size()), vb.data(), st.data(), of.data());
  c->IASetIndexBuffer(d.ib, DXGI_FORMAT_R32_UINT, 0);
  const bool merged = mode == kWarpView0 || mode == kWarpView1 || mode == kStereo;
  ID3D11Buffer* cbs[14];
  ID3D11Buffer* vcbs[14];
  memcpy(cbs, m.resPs.cb, sizeof(cbs));
  memcpy(vcbs, m.res.cb, sizeof(vcbs));
  cbs[0] = vcbs[0] = d.cb0;
  const int pvView = merged ? 0 : view;  // a merged draw binds the periphery's buffers; the clones read the focus's
  for (uint32_t k : {5u, 7u, 10u, 11u})
    if (s.pv[pvView][k].p) cbs[k] = vcbs[k] = s.pv[pvView][k];
  if (merged) vcbs[m.vc.slot] = m.injVs, cbs[m.pc.slot] = m.injPs;
  if (mode == kWarpView0 || mode == kWarpView1) cbs[9] = s.cbIndex[mode == kWarpView1 ? 1 : 0];
  c->VSSetShader(merged ? (mode == kWarpView1 ? m.vsCloneSwap.p : m.vsClone.p) : m.vs.p, nullptr, 0);
  c->PSSetShader(merged ? m.psClone.p : m.ps.p, nullptr, 0);
  c->VSSetConstantBuffers(0, 14, vcbs);
  c->PSSetConstantBuffers(0, 14, cbs);
  c->VSSetShaderResources(0, 128, m.res.srv);
  c->PSSetShaderResources(0, 128, m.resPs.srv);
  c->PSSetSamplers(0, 16, m.resPs.smp);
  c->VSSetSamplers(0, 16, m.res.smp);
  c->OMSetDepthStencilState(model ? s.dssModel.p : s.dssTerrain.p, model ? s.stencilRefModel : s.stencilRefTerrain);
  c->OMSetBlendState(s.bs, nullptr, 0xffffffffu);
  c->RSSetState(s.rs);
  c->DrawIndexed(d.count, 0, 0);
}
static void BindView(Scene& s, ViewSet& v) {
  ID3D11RenderTargetView* r[kNumGb + 1];
  for (int i = 0; i <= kNumGb; ++i) r[i] = v.rtv[i];
  s.dv->c->OMSetRenderTargets(kNumGb + 1, r, v.dsv);
  const D3D11_VIEWPORT vp = {0, 0, static_cast<float>(v.w), static_cast<float>(v.h), 0, 1};
  s.dv->c->RSSetViewports(1, &vp);
}
static void BindSlice(Scene& s, int slice, bool focusViewport) {
  ID3D11RenderTargetView* r[kNumGb + 2];
  for (int i = 0; i <= kNumGb; ++i) r[i] = s.eye.rtvSlice[slice][i];
  r[kNumGb + 1] = s.eye.worldSlice[slice];
  s.dv->c->OMSetRenderTargets(kNumGb + 2, r, s.eye.dsvSlice[slice]);
  const D3D11_VIEWPORT vp = {0, 0, static_cast<float>(focusViewport ? kWF : kWP), static_cast<float>(focusViewport ? kHF : kHP), 0, 1};
  s.dv->c->RSSetViewports(1, &vp);
}
static pept::DrawRef ToRef(const Draw& d) {
  pept::DrawRef r;
  r.id = d.id, r.key = d.key, r.prims = d.prims, r.state = 1;
  return r;
}

// The injected buffers of this frame: vertex clones get the predicted focus rows, pixel clones both views' rows
// (view 1: predicted; the deferred motion-vector rows deliberately the periphery's, the composite must fix them).
static bool BuildInjections(Scene& s) {
  const Pair& p = *s.pair;
  pept::ViewBufs per, last;
  for (uint32_t k : {7u, 10u, 11u}) {
    per.b[k] = p.p[k].data(), per.n[k] = static_cast<uint32_t>(p.p[k].size());
    last.b[k] = p.f[k].data(), last.n[k] = static_cast<uint32_t>(p.f[k].size());
  }
  if (!pept::PredictFocus(s.rows, per, last, pept::CentreBits(p.f[11].data()), s.predicted)) return false;
  for (Family& m : s.fam) {
    if (!m.mergeable) continue;
    std::vector<uint8_t> v((m.vc.rows.size() + 1) * 16, 0);
    for (size_t i = 0; i < m.vc.rows.size(); ++i) memcpy(&v[16 * i], &s.predicted[11][16 * m.vc.rows[i]], 16);
    const uint32_t mask = pep::PackViewportMasks(1, 2);
    memcpy(&v[16 * m.vc.rows.size()], &mask, 4);
    m.injVs = MakeBuffer(s.dv->d, static_cast<UINT>(v.size()), D3D11_BIND_CONSTANT_BUFFER, v.data());
    std::vector<uint8_t> w;
    const bool ok = pep::BuildPsInject(m.pc, [&](int view, uint32_t slot, uint32_t row) -> const uint8_t* {
      const bool deferred = slot < pept::kSlots && row < pept::kMaxRows && s.rows.src[slot][row] == pept::kRowDeferred;
      if (view == 0 || deferred) return slot < pept::kSlots && 16ull * row + 16 <= p.p[slot].size() ? &p.p[slot][16ull * row] : nullptr;
      return slot < pept::kSlots && 16ull * row + 16 <= s.predicted[slot].size() ? &s.predicted[slot][16ull * row] : nullptr;
    }, w);
    if (!ok) return false;
    m.injPs = MakeBuffer(s.dv->d, static_cast<UINT>(w.size()), D3D11_BIND_CONSTANT_BUFFER, w.data());
  }
  return true;
}

struct FrameResult {
  Cmp periph, focus;
  uint32_t merged = 0, composites = 0, replayed = 0, skipped = 0;
};
static FrameResult RunFrame(Scene& s, int frame) {
  Dev& dv = *s.dv;
  ID3D11DeviceContext* c = dv.c;
  FrameResult fr;
  for (int v = 0; v < 2; ++v) ClearViewSet(c, s.stock[v]), ClearViewSet(c, s.merged[v]);
  auto inFocus = [&](const Draw& d) { return !d.periphOnly && !(frame == 3 && d.focusOnlyDropFrame3); };
  // ---- stock: periphery pass, focus pass
  for (int v = 0; v < 2; ++v) {
    c->ClearState();
    BindView(s, s.stock[v]);
    for (const Draw& d : s.models) Issue(s, d, v, kStock, true);
    for (const Draw& d : s.draws)
      if (v == 0 || inFocus(d)) Issue(s, d, v, kStock, false);
  }
  // ---- merged: periphery pass
  c->ClearState();
  BindView(s, s.merged[0]);
  for (const Draw& d : s.models) Issue(s, d, 0, kStock, true);
  s.eye.CopyIn(c, s.merged[0].tex, s.merged[0].sub, s.merged[0].srvDepth, s.merged[0].srvStencil);
  s.eye.ClearFocus(c, s.sliceStencil);
  s.plan.BeginPeriph();
  bool stereo = false;
  const D3D11_VIEWPORT vpP = {0, 0, kWP, kHP, 0, 1}, vpF = {0, 0, kWF, kHF, 0, 1};
  for (const Draw& d : s.draws) {
    const int k = s.plan.PeriphDraw(ToRef(d), d.mergeable && s.fam[d.fam].mergeable);
    if (k) ++fr.merged;
    if (dv.warp) {
      if (k) {
        BindSlice(s, 0, false);
        Issue(s, d, 0, kWarpView0, false);
        BindSlice(s, k, true);
        Issue(s, d, 1, kWarpView1, false);
      } else {
        BindSlice(s, 0, false);
        Issue(s, d, 0, kStock, false);
      }
    } else {
      if (!stereo) s.eye.BindMerged(c, vpP, vpF);
      if (k) stereo = pept::StereoOn(dv.nv, c, k);
      else if (!stereo) stereo = pept::StereoOn(dv.nv, c, 1);
      Issue(s, d, 0, k ? kStereo : kSlice0, false);
    }
  }
  if (stereo) pept::StereoOff(dv.nv, c);
  c->ClearState();
  s.eye.CopyOut(c, s.merged[0].tex, s.merged[0].sub, s.merged[0].dsv);
  // ---- merged: focus pass
  c->ClearState();
  BindView(s, s.merged[1]);
  for (const Draw& d : s.models) Issue(s, d, 1, kStock, true);
  pept::ViewBufs foc;
  for (uint32_t k : {7u, 10u, 11u}) foc.b[k] = s.pair->f[k].data(), foc.n[k] = static_cast<uint32_t>(s.pair->f[k].size());
  s.plan.BeginFocus(pept::VerifyFocus(s.rows, s.predicted, foc) == 0);
  std::vector<const Draw*> deferred;
  auto apply = [&](const pept::FocusAct& a) {
    if (a.replay) {
      BindView(s, s.merged[1]);
      for (uint32_t i = 0; i < a.replay; ++i) Issue(s, *deferred[deferred.size() - a.replay + i], 1, kStock, false);
      fr.replayed += a.replay;
      deferred.resize(deferred.size() - a.replay);
    }
    if (a.composite) {
      ID3D11RenderTargetView* r[kNumGb + 1];
      for (int i = 0; i <= kNumGb; ++i) r[i] = s.merged[1].rtv[i];
      s.eye.Composite(c, a.composite, r, s.merged[1].dsv, vpF, s.dssTerrain, s.stencilRefTerrain, s.bs, nullptr, 0xffffffffu,
                      s.pv[1][7], s.pv[1][11]);
      ++fr.composites;
      fr.skipped += static_cast<uint32_t>(deferred.size());
      deferred.clear();
      BindView(s, s.merged[1]);
    }
  };
  for (const Draw& d : s.draws) {
    if (!inFocus(d)) continue;
    const pept::FocusAct a = s.plan.FocusDraw(ToRef(d), d.mergeable && s.fam[d.fam].mergeable);
    apply(a);
    if (a.defer) deferred.push_back(&d);
    else Issue(s, d, 1, kStock, false);
  }
  apply(s.plan.FocusOther());
  s.plan.EndFocus();
  c->ClearState();
  c->Flush();
  fr.periph = Compare(dv, s.stock[0], s.merged[0]);
  fr.focus = Compare(dv, s.stock[1], s.merged[1]);
  return fr;
}

}  // namespace render

int RunRender(int argc, char** argv) {
  using namespace render;
  if (argc < 6) return 2;
  const std::string run = argv[2], pairsDir = argv[3], shaderDir = argv[4];
  if (!LoadRules(argv[5])) return 2;
  std::string devs = "warp", pairTag = "s2b_low_f2_f0_L";
  int frames = 4, maxSurface = 4, maxSplat = 48;
  for (int i = 6; i + 1 < argc; ++i) {
    if (!strcmp(argv[i], "-dev")) devs = argv[i + 1];
    if (!strcmp(argv[i], "-pair")) pairTag = argv[i + 1];
    if (!strcmp(argv[i], "-frames")) frames = atoi(argv[i + 1]);
    if (!strcmp(argv[i], "-surface")) maxSurface = atoi(argv[i + 1]);
    if (!strcmp(argv[i], "-splat")) maxSplat = atoi(argv[i + 1]);
  }
  const std::vector<Pair> pairs = LoadPairs(pairsDir);
  const Pair* pair = nullptr;
  for (const Pair& p : pairs)
    if (p.tag == pairTag) pair = &p;
  if (!pair) {
    printf("render: no census pair %s in %s\n", pairTag.c_str(), pairsDir.c_str());
    return 2;
  }
  const std::vector<pep::ViewRow> pv[3] = {PerViewRows(pairs, 7), PerViewRows(pairs, 10), PerViewRows(pairs, 11)};
  // the capture: G-buffer draws of the left eye (occ 0 periphery, 4 focus), families by the run's enum groups
  const std::vector<uint8_t> csvB = ReadAll(run + "\\capture\\cap_draws.csv");
  const std::vector<uint8_t> grpB = ReadAll(run + "\\enum\\groups.json");
  if (csvB.empty() || grpB.empty()) {
    printf("render: capture not found under %s\n", run.c_str());
    return 2;
  }
  std::map<int, int> famOf;  // class id -> family
  {
    const std::string g(grpB.begin(), grpB.end());
    for (int f = 0; f < kFamCount; ++f) {
      const std::string key = std::string("\"k1_") + (f == kSurface ? "surface5.0" : "splatmap5.1") + "\"";
      size_t at = g.find(key);
      if (at == std::string::npos) continue;
      at = g.find('[', at);
      const size_t end = g.find(']', at);
      std::istringstream is(g.substr(at + 1, end - at - 1));
      std::string t;
      while (std::getline(is, t, ',')) famOf[atoi(t.c_str() + (t.find('"') != std::string::npos ? t.find('"') + 1 : 0))] = f;
    }
  }
  struct CapDraw {
    int occ, cls, fam;
    uint32_t ibNo, start, count;
    std::string key;
  };
  std::vector<CapDraw> cap;
  {
    std::istringstream is(std::string(csvB.begin(), csvB.end()));
    std::string l;
    std::getline(is, l);
    std::vector<std::string> hdr;
    {
      std::istringstream h(l);
      std::string t;
      while (std::getline(h, t, ',')) hdr.push_back(t);
    }
    auto col = [&](const char* n) { return static_cast<int>(std::find(hdr.begin(), hdr.end(), n) - hdr.begin()); };
    const int cOcc = col("occ"), cCls = col("cls"), cKind = col("kind"), cIb = col("ib_no"), cStart = col("start"), cIdx = col("idx"),
              cCall = col("call"), cIbP = col("ib");
    while (std::getline(is, l)) {
      std::vector<std::string> v;
      std::istringstream ls(l);
      std::string t;
      while (std::getline(ls, t, ',')) v.push_back(t);
      if (static_cast<int>(v.size()) <= std::max({cOcc, cCls, cKind, cIb, cStart, cIdx, cCall})) continue;
      if (v[cKind] != "1" || v[cCall] != "1") continue;  // G-buffer DrawIndexed
      const int cls = atoi(v[cCls].c_str());
      if (!famOf.count(cls)) continue;
      cap.push_back({atoi(v[cOcc].c_str()), cls, famOf[cls], static_cast<uint32_t>(atoi(v[cIb].c_str())),
                     static_cast<uint32_t>(atoi(v[cStart].c_str())), static_cast<uint32_t>(atoi(v[cIdx].c_str())),
                     v[cIbP] + ":" + v[cStart] + ":" + v[cIdx]});
    }
  }
  int bad = 0;
  for (int w = 0; w < 2; ++w) {
    if ((w == 0 && devs == "hw") || (w == 1 && devs == "warp")) continue;
    if (w == 1 && QuietLock()) {
      printf("render hw: skipped, artifacts\\.lane\\quiet.lock exists (a live measurement runs)\n");
      continue;
    }
    Dev dv;
    if (!MakeDevice(w == 0, &dv) || (w == 1 && !dv.nv.ok())) {
      printf("render %s: no device / no single-pass stereo\n", w ? "hw" : "warp");
      continue;
    }
    if (w == 1) {
      nvsps::QuerySps q = {nvsps::kQuerySpsVer, 0};
      if (dv.nv.query(dv.d, &q) != 0 || !(q.bits & nvsps::kSpsXyzwBit)) {
        printf("render hw: single-pass stereo with a second position not supported\n");
        continue;
      }
    }
    Scene s;
    s.dv = &dv;
    s.pair = pair;
    if (!LoadFamily(s, kSurface, shaderDir, "77c7e37cbb2d338886f3806434c587f2", "c0283c78eafc090151c9d00925983af3", pv) ||
        !LoadFamily(s, kSplat, shaderDir, "0e4f877604c73ff503bf46e54ad71815", "740635035d67742944da427cf6b007ea", pv)) {
      printf("render %s: shaders: %s / %s\n", dv.name.c_str(), s.fam[0].why.c_str(), s.fam[1].why.c_str());
      return 2;
    }
    for (Family& m : s.fam)
      printf("render %s: %s: %s (vertex clone %u twinned of %u; pixel clone %u operands, %zu per-view rows, world position v%d -> o%u, "
             "motion vectors o%d)\n",
             dv.name.c_str(), m.name.c_str(), m.mergeable ? "merged" : m.why.c_str(), m.vc.twinned, m.vc.ins, m.pc.rewritten,
             m.pc.rows.size(), m.mv.input, m.pc.copyOutput, m.mv.output);
    // the row plan: what the merged shaders read
    for (Family& m : s.fam)
      for (uint32_t k : {7u, 10u, 11u}) {
        pept::ReadRows(m.vsB.data(), m.vsB.size(), k, s.rows.read[k]);
        pept::ReadRows(m.psB.data(), m.psB.size(), k, s.rows.read[k]);
      }
    std::set<std::pair<uint32_t, uint32_t>> pvSet;
    for (int i = 0; i < 3; ++i)
      for (const auto& r : pv[i]) pvSet.insert({i == 0 ? 7u : i == 1 ? 10u : 11u, r.row});
    for (uint32_t k : {7u, 10u, 11u})
      for (uint32_t r = 0; r < pept::kMaxRows; ++r)
        if (s.rows.read[k][r])
          s.rows.src[k][r] = (k == 7 && (r == 32 || r == 33 || r == 34 || r == 35 || r == 106)) ? pept::kRowDeferred
                             : (k == 11 && (r == 20 || r == 21))                               ? pept::kRowVp
                             : pvSet.count({k, r})                                             ? pept::kRowLast
                                                                                               : pept::kRowShared;
    // per-view buffers
    for (uint32_t k : {5u, 7u, 10u, 11u})
      for (int v = 0; v < 2; ++v) {
        const std::vector<uint8_t>& b = v ? pair->f[k] : pair->p[k];
        if (!b.empty()) s.pv[v][k] = MakeBuffer(dv.d, static_cast<UINT>(b.size()), D3D11_BIND_CONSTANT_BUFFER, b.data());
      }
    const uint32_t zero[4] = {0, 0, 0, 0}, one[4] = {1, 0, 0, 0};
    s.cbIndex[0] = MakeBuffer(dv.d, 16, D3D11_BIND_CONSTANT_BUFFER, zero);
    s.cbIndex[1] = MakeBuffer(dv.d, 16, D3D11_BIND_CONSTANT_BUFFER, one);
    // states: terrain = depth >= with write, stencil "not the cockpit bit" (0x80) test, low bits replaced; models =
    // depth, stencil 0x80 written (a cockpit the terrain must not cover)
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthEnable = TRUE, dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    dd.StencilEnable = TRUE, dd.StencilReadMask = 0x80, dd.StencilWriteMask = 0x0f;
    dd.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_NOT_EQUAL};
    dd.BackFace = dd.FrontFace;
    dv.d->CreateDepthStencilState(&dd, s.dssTerrain.Put());
    const int co = pept::CompositeOk(pept::ToPlan(dd), pept::Blend(), static_cast<uint8_t>(s.stencilRefTerrain), &s.sliceStencil);
    D3D11_DEPTH_STENCIL_DESC dm = dd;
    dm.StencilReadMask = 0xff, dm.StencilWriteMask = 0x80;
    dm.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
    dm.BackFace = dm.FrontFace;
    dv.d->CreateDepthStencilState(&dm, s.dssModel.Put());
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = D3D11_CULL_NONE, rd.DepthClipEnable = TRUE;
    dv.d->CreateRasterizerState(&rd, s.rs.Put());
    D3D11_BLEND_DESC bl = {};
    for (auto& t : bl.RenderTarget) t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dv.d->CreateBlendState(&bl, s.bs.Put());
    printf("render %s: terrain depth-stencil state: composite %s (slice stencil clear 0x%02x)\n", dv.name.c_str(), pept::CompositeWhyName(co), s.sliceStencil);
    // targets
    pept::TargetLayout tl;
    tl.nRt = kNumGb + 1;
    for (int i = 0; i < kNumGb; ++i) tl.rt[i] = DXGI_FORMAT_R8G8_UNORM;
    tl.rt[kNumGb] = DXGI_FORMAT_R16G16_FLOAT;
    tl.wP = kWP, tl.hP = kHP, tl.wF = kWF, tl.hF = kHF, tl.mvRt = kNumGb;
    if (!MakeViewSet(dv.d, kWP, kHP, s.stock[0]) || !MakeViewSet(dv.d, kWF, kHF, s.stock[1]) || !MakeViewSet(dv.d, kWP, kHP, s.merged[0]) ||
        !MakeViewSet(dv.d, kWF, kHF, s.merged[1])) {
      printf("render %s: targets\n", dv.name.c_str());
      return 2;
    }
    pD3DCompile compile = reinterpret_cast<pD3DCompile>(GetProcAddress(LoadLibraryW(L"d3dcompiler_47.dll"), "D3DCompile"));
    if (!s.eye.Create(dv.d, compile, tl)) {
      printf("render %s: eye targets: %s\n", dv.name.c_str(), s.eye.err.c_str());
      return 2;
    }
    // draws: the focus pass's surface / splatmap draws of the left eye that the periphery also drew (the census: all
    // of them), in the periphery's order, plus periphery-only draws; interleaved draws that are never merged (one of
    // them on a merged draw's very geometry: exact depth ties, decided by order)
    std::set<std::string> focusKeys;
    for (const CapDraw& d : cap)
      if (d.occ == 4) focusKeys.insert(d.key);
    std::vector<const CapDraw*> pick[kFamCount], extra[kFamCount];
    for (const CapDraw& d : cap) {
      if (d.occ != 0) continue;
      const int lim = d.fam == kSurface ? maxSurface : maxSplat;
      if (focusKeys.count(d.key) && static_cast<int>(pick[d.fam].size()) < lim) pick[d.fam].push_back(&d);
      else if (!focusKeys.count(d.key) && extra[d.fam].size() < 2) extra[d.fam].push_back(&d);
    }
    uint32_t maxIndex[kFamCount] = {};
    std::map<uint32_t, std::vector<uint32_t>> ibData;
    auto loadIb = [&](const CapDraw* d) -> bool {
      if (ibData.count(d->ibNo)) return true;
      const std::vector<uint8_t> b = ReadAll(run + "\\capture\\cap_ib_" + std::to_string(d->ibNo) + ".bin");
      if (b.size() < 4ull * (d->start + d->count)) return false;
      std::vector<uint32_t>& v = ibData[d->ibNo];
      v.resize(b.size() / 4);
      memcpy(v.data(), b.data(), v.size() * 4);
      return true;
    };
    for (int f = 0; f < kFamCount; ++f)
      for (auto* lst : {&pick[f], &extra[f]})
        for (const CapDraw* d : *lst) {
          if (!loadIb(d)) {
            printf("render: index buffer %u missing\n", d->ibNo);
            return 2;
          }
          const std::vector<uint32_t>& v = ibData[d->ibNo];
          for (uint32_t i = d->start; i < d->start + d->count; ++i) maxIndex[f] = std::max(maxIndex[f], v[i]);
        }
    for (int f = 0; f < kFamCount; ++f)
      if (!MakeGeometry(s, static_cast<Fam>(f), maxIndex[f] + 1, 77u + f)) {
        printf("render %s: geometry\n", dv.name.c_str());
        return 2;
      }
    uint32_t seq = 0;
    auto add = [&](std::vector<Draw>& out, const CapDraw* cd, int fam, bool mergeable, bool periphOnly) {
      Draw d;
      d.fam = fam, d.mergeable = mergeable, d.periphOnly = periphOnly;
      const std::vector<uint32_t>& v = ibData[cd->ibNo];
      d.ib = MakeBuffer(dv.d, cd->count * 4, D3D11_BIND_INDEX_BUFFER, &v[cd->start]);
      d.count = cd->count, d.prims = cd->count / 3, d.ibNo = cd->ibNo;
      std::vector<uint32_t> w;
      d.cb0 = MakeCb0(s, static_cast<Fam>(fam), 1000u + seq++, &w);
      d.id = pept::Mix(pept::Mix(pept::Mix(pept::kHashSeed, static_cast<uint64_t>(fam)), cd->ibNo), (static_cast<uint64_t>(cd->start) << 32) | cd->count);
      d.key = pept::MixBytes(d.id, w.data(), w.size() * 4);
      out.push_back(std::move(d));
    };
    // models: two splatmap-geometry draws drawn stock before the terrain item, the second marks the cockpit stencil bit
    if (!pick[kSplat].empty()) {
      add(s.models, pick[kSplat][0], kSplat, false, false);
      add(s.models, pick[kSplat][pick[kSplat].size() / 2], kSplat, false, false);
    }
    // terrain item: [surface run + a periphery-only surface] [other] [splatmap run A] [other on A's geometry]
    // [splatmap run B + periphery-only splatmaps] [other]
    for (const CapDraw* d : pick[kSurface]) add(s.draws, d, kSurface, true, false);
    for (const CapDraw* d : extra[kSurface]) add(s.draws, d, kSurface, true, true);
    if (!pick[kSplat].empty()) add(s.draws, pick[kSplat].back(), kSplat, false, false);
    const size_t half = pick[kSplat].size() / 2;
    for (size_t i = 0; i < half; ++i) {
      add(s.draws, pick[kSplat][i], kSplat, true, false);
      if (i == 2) s.draws.back().focusOnlyDropFrame3 = true;  // frame 3: this patch left the focus (both runs)
    }
    if (half) add(s.draws, pick[kSplat][half / 2], kSplat, false, false);  // ties with a merged draw of run A
    for (size_t i = half; i < pick[kSplat].size(); ++i) {
      add(s.draws, pick[kSplat][i], kSplat, true, false);
      if (i == half + 2) s.draws.back().focusOnlyDropFrame3 = true;  // frame 3: this patch left the focus
      if (i == half + 4)
        for (const CapDraw* e : extra[kSplat]) add(s.draws, e, kSplat, true, true);
    }
    if (!pick[kSurface].empty()) add(s.draws, pick[kSurface][0], kSurface, false, false);
    uint64_t tris = 0;
    for (const Draw& d : s.draws) tris += d.prims;
    printf("render %s: pair %s, %zu terrain draws (%llu triangles, %zu surface + %zu splatmap from the focus list), %zu model draws\n",
           dv.name.c_str(), pair->tag.c_str(), s.draws.size(), static_cast<unsigned long long>(tris), pick[kSurface].size(),
           pick[kSplat].size(), s.models.size());
    if (!BuildInjections(s)) {
      printf("render %s: focus prediction failed\n", dv.name.c_str());
      return 2;
    }
    pept::ViewBufs foc;
    for (uint32_t k : {7u, 10u, 11u}) foc.b[k] = pair->f[k].data(), foc.n[k] = static_cast<uint32_t>(pair->f[k].size());
    printf("render %s: focus constants predicted = DCS's focus upload for every row read: %s\n", dv.name.c_str(),
           pept::VerifyFocus(s.rows, s.predicted, foc) == 0 ? "yes" : "NO");
    for (int f = 1; f <= frames; ++f) {
      const DWORD t0 = GetTickCount();
      const FrameResult r = RunFrame(s, f);
      const bool ok = r.periph.diff == 0 && r.focus.diff == 0;
      if (!ok) ++bad;
      printf("render %s frame %d: %u periphery draws also drawn for the focus, %u composites, %u focus draws skipped, %u replayed | "
             "periphery %llu texels (%llu covered) %s%s%s | focus %llu texels (%llu covered) %s%s%s | %lu ms\n",
             dv.name.c_str(), f, r.merged, r.composites, r.skipped, r.replayed, static_cast<unsigned long long>(r.periph.texels / 7),
             static_cast<unsigned long long>(r.periph.covered), r.periph.diff ? "DIFFERENT" : "identical",
             r.periph.diff ? " first: " : "", r.periph.first.c_str(), static_cast<unsigned long long>(r.focus.texels / 7),
             static_cast<unsigned long long>(r.focus.covered), r.focus.diff ? "DIFFERENT" : "identical", r.focus.diff ? " first: " : "",
             r.focus.first.c_str(), GetTickCount() - t0);
      if (r.focus.diff)
        printf("    focus differences per target: gbuffer %llu %llu %llu %llu %llu, motion vectors %llu (largest %.3g px), depth/stencil %llu\n",
               static_cast<unsigned long long>(r.focus.per[0]), static_cast<unsigned long long>(r.focus.per[1]),
               static_cast<unsigned long long>(r.focus.per[2]), static_cast<unsigned long long>(r.focus.per[3]),
               static_cast<unsigned long long>(r.focus.per[4]), static_cast<unsigned long long>(r.focus.per[5]), r.focus.mvMax,
               static_cast<unsigned long long>(r.focus.per[6]));
      fflush(stdout);
    }
    const pept::EyeStats& st = s.plan.Stats();
    printf("render %s: plan: runs %llu, composited %llu, skipped draws %llu, replayed %llu, slices wasted %llu; why not:",
           dv.name.c_str(), static_cast<unsigned long long>(st.focusRuns), static_cast<unsigned long long>(st.focusRunsComposited),
           static_cast<unsigned long long>(st.focusDrawsSkipped), static_cast<unsigned long long>(st.replayed),
           static_cast<unsigned long long>(st.slicesWasted));
    for (int k = 1; k < pept::kWhyCount; ++k) printf(" %s %llu", pept::WhyName(k), static_cast<unsigned long long>(st.why[k]));
    printf("\n");
  }
  return bad ? 1 : 0;
}
