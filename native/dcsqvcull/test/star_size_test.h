// [Color] StarSize (star_size.h, star_size_build.h), on WARP: DCS's star shader and ours drawn at a focus view's and a
// periphery view's density (viewports of the day census), the light and width of a star as angles, over sub-pixel
// positions and off the axis; the source patch's refusals; identity by output; the swap through the draw hooks.
// Runs on a stand-in effect (below, not DCS's text) and on the installed Star.fx when DCS is here. QV_STAR_FX=<file>:
// one more Star.fx (its includes from the install). QV_STAR_OUT=<folder>: our stock builds of
// gsStar, to compare with DCS's shader archive. QV_STAR_ONLY=1 runs only these tests.
#pragma once

namespace startest {
using namespace starsz;
namespace fd = fixdepth;

// The lines the patch looks for, in an effect of our own with the same constants.
const char kFixture[] = R"(cbuffer cPerFrame : register(b6) {
	float gModelTime : packoffset(c0.x); float gEarthRadius : packoffset(c18.x); float gAtmTopRadius : packoffset(c18.y); };
cbuffer cPerView : register(b7) {
	float4x4 gProj : packoffset(c16); float4x4 gViewProj : packoffset(c24);
	float3 gOrigin : packoffset(c97); float3 gCameraPos : packoffset(c98); };
float4x4 matWorld;
float4x4 matWorldInv;
float uScale;
float2 pixelSize;
float milkywayOpacity;
Texture2D sky : register(t125);
SamplerState smp : register(s10);
static const float2 vertexOffset[4] = {{-1, 1}, {1, 1}, {-1, -1}, {1, -1}};
struct vsInput { float3 p : POSITION0; float2 c : COLOR0; };
struct psInput { float4 vPosition : SV_POSITION0; float2 vTexCoord : TEXCOORD0; float4 vColor : COLOR0; };
vsInput vsStar(in const vsInput i) { return i; }
[maxvertexcount(4)]
void gsStar(point vsInput input[1], inout TriangleStream<psInput> s)
{
	float4 worldPos = mul(float4(input[0].p, 1), matWorld);
	float4 screenPos = mul(worldPos, gViewProj);  screenPos /= screenPos.w;
	if (any(abs(screenPos.xy) > 1.02) || gModelTime < 0) return;
	float magnitude = input[0].c.r;
	const float sizeMin = 1, sizeMax = 5, starBrightnessMin = 0.001, starBrightnessMax = 0.04, starSizeMinPx = 2;
	float2 sizeReal = pixelSize * lerp(sizeMin, sizeMax, magnitude*magnitude);
	float2 sizeClamped = max(sizeReal, pixelSize * starSizeMinPx);
	float brightness = starBrightnessMin + (starBrightnessMax-starBrightnessMin) * magnitude * magnitude * min(sizeReal.x / sizeClamped.x, 1.0);
	psInput o;
	float3 air = sky.SampleLevel(smp, float2(gEarthRadius / gAtmTopRadius, 0.5), 0).rgb;
	o.vColor = float4(air * brightness * (gOrigin.y >= 0 && gCameraPos.x < 9), 1);
	for (int ii = 0; ii < 4; ++ii)
	{
		o.vPosition = screenPos;
		o.vPosition.xy += vertexOffset[ii] * sizeClamped;
		o.vTexCoord = vertexOffset[ii];
		s.Append(o);
	}
}
float4 psStar(psInput v): SV_TARGET0
{
	float4 color = v.vColor;
	float g = saturate(1 - dot(v.vTexCoord.xy, v.vTexCoord.xy));
	color.a *= g / uScale;
	return color;
}
)";

struct View {
  float w, h, px, py, ox, oy;
};
const View kFocus{1132, 1120, 3.31f, 3.28f, 0.05f, -0.04f}, kPeriph{624, 616, 1.0f, 0.995f, -0.1f, 0.06f};
constexpr int kN = 96;  // the piece of the view that is drawn, around the star

// A star rig: the effect's stages, a small float target and the constants.
struct Rig {
  ID3D11Device* d = nullptr;
  ID3D11DeviceContext* c = nullptr;
  std::vector<IUnknown*> own;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11Texture2D *rt = nullptr, *st = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11Buffer *vb = nullptr, *b0 = nullptr, *b6 = nullptr, *b7 = nullptr;
  ID3D11Buffer* ref = nullptr;
  Build b;
  template <class T>
  bool Keep(HRESULT hr, T*& p) {  // by reference: read after the call that makes it
    if (p) own.push_back(p);
    return SUCCEEDED(hr) && p;
  }
  ID3D11Buffer* Buf(UINT n, UINT bind) {
    const D3D11_BUFFER_DESC bd{n, D3D11_USAGE_DEFAULT, bind};
    ID3D11Buffer* x = nullptr;
    Keep(d->CreateBuffer(&bd, nullptr, &x), x);
    return x;
  }
  bool Make(const Build& build) {
    b = build;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &d, nullptr, &c))) return false;
    const D3D11_INPUT_ELEMENT_DESC el[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                           {"COLOR", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    D3D11_TEXTURE2D_DESC td{kN, kN, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
    D3D11_TEXTURE2D_DESC sd = td;
    sd.Usage = D3D11_USAGE_STAGING, sd.BindFlags = 0, sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    const float white[4] = {1, 1, 1, 1};
    const D3D11_TEXTURE2D_DESC wd{1, 1, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
    const D3D11_SUBRESOURCE_DATA wi{white, 16, 0};
    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ONE,
                          D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID, D3D11_CULL_NONE};
    rd.DepthClipEnable = TRUE;
    D3D11_SAMPLER_DESC pd{D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP};
    pd.MaxLOD = D3D11_FLOAT32_MAX, pd.ComparisonFunc = D3D11_COMPARISON_NEVER, pd.MaxAnisotropy = 1;
    ID3D11InputLayout* il = nullptr;
    ID3D11Texture2D* wt = nullptr;
    ID3D11ShaderResourceView* wv = nullptr;
    ID3D11BlendState* bs = nullptr;
    ID3D11RasterizerState* rs = nullptr;
    ID3D11SamplerState* ss = nullptr;
    const bool ok = Keep(d->CreateVertexShader(b.vs.data(), b.vs.size(), nullptr, &vs), vs) &&
                    Keep(d->CreatePixelShader(b.ps.data(), b.ps.size(), nullptr, &ps), ps) &&
                    Keep(d->CreateGeometryShader(b.gs.data(), b.gs.size(), nullptr, &gs), gs) &&
                    Keep(d->CreateInputLayout(el, 2, b.vs.data(), b.vs.size(), &il), il) &&
                    Keep(d->CreateTexture2D(&td, nullptr, &rt), rt) && Keep(d->CreateTexture2D(&sd, nullptr, &st), st) &&
                    Keep(d->CreateRenderTargetView(rt, nullptr, &rtv), rtv) && Keep(d->CreateTexture2D(&wd, &wi, &wt), wt) &&
                    Keep(d->CreateShaderResourceView(wt, nullptr, &wv), wv) && Keep(d->CreateBlendState(&bd, &bs), bs) &&
                    Keep(d->CreateRasterizerState(&rd, &rs), rs) && Keep(d->CreateSamplerState(&pd, &ss), ss);
    vb = Buf(sizeof(StarVertex), D3D11_BIND_VERTEX_BUFFER);
    b0 = Buf(b.globals, D3D11_BIND_CONSTANT_BUFFER), b6 = Buf(b.perFrame, D3D11_BIND_CONSTANT_BUFFER);
    b7 = Buf(b.perView, D3D11_BIND_CONSTANT_BUFFER);
    if (!ok || !vb || !b0 || !b6 || !b7) return false;
    const D3D11_BUFFER_DESC ibd{4, D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER};
    const uint16_t first[2] = {};
    const D3D11_SUBRESOURCE_DATA ibi{first};
    ID3D11Buffer* ib = nullptr;
    if (!Keep(d->CreateBuffer(&ibd, &ibi, &ib), ib)) return false;
    c->IASetIndexBuffer(ib, DXGI_FORMAT_R16_UINT, 0);
    const UINT stride = sizeof(StarVertex), off = 0;
    c->IASetInputLayout(il), c->IASetVertexBuffers(0, 1, &vb, &stride, &off);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    c->VSSetShader(vs, nullptr, 0), c->PSSetShader(ps, nullptr, 0), c->GSSetShader(gs, nullptr, 0);
    c->GSSetConstantBuffers(0, 1, &b0), c->GSSetConstantBuffers(6, 1, &b6), c->GSSetConstantBuffers(7, 1, &b7);
    c->PSSetConstantBuffers(0, 1, &b0);
    c->GSSetShaderResources(125, 1, &wv);
    ID3D11SamplerState* all[16];
    for (auto*& s : all) s = ss;
    c->GSSetSamplers(0, 16, all);
    c->OMSetRenderTargets(1, &rtv, nullptr), c->OMSetBlendState(bs, nullptr, 0xffffffffu), c->RSSetState(rs);
    std::vector<uint8_t> f(b.perFrame);
    Put(f, b.off.modelTime, {0.1f}), Put(f, b.off.earthRadius, {6371.0f}), Put(f, b.off.atmTop, {6471.0f});
    c->UpdateSubresource(b6, 0, nullptr, f.data(), 0, 0);
    return true;
  }
  ~Rig() {
    if (c) c->ClearState(), c->Flush();
    for (size_t i = own.size(); i-- > 0;) own[i]->Release();
    if (c) c->Release();
    if (d) d->Release();
  }
  // The view's constants and one star at (tx, ty) on its plane (z = 1), looking at the zenith.
  void Set(const View& v, float tx, float ty, float mag) {
    std::vector<uint8_t> g(b.globals), k(b.perView);
    Put(g, b.off.matWorld, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    Put(g, b.off.uScale, {1.0f, 1.0f / v.w, 1.0f / v.h});
    Put(k, b.off.proj, {v.px, 0, v.ox, 0, 0, v.py, v.oy, 0, 0, 0, 0.5f, 0.1f, 0, 0, 1, 0});
    Put(k, b.off.viewProj, {v.px, v.ox, 0, 0, 0, v.oy, v.py, 0, 0, 0.5f, 0, 0.1f, 0, 1, 0, 0});  // view (x, z, y)
    const StarVertex s{{tx * 100, 100, ty * 100}, mag, 0};
    c->UpdateSubresource(b0, 0, nullptr, g.data(), 0, 0);
    c->UpdateSubresource(b7, 0, nullptr, k.data(), 0, 0);
    c->UpdateSubresource(vb, 0, nullptr, &s, 0, 0);
    // The target shows the kN x kN pixels around the star.
    const float sx = (0.5f + 0.5f * (tx * v.px + v.ox)) * v.w, sy = (0.5f - 0.5f * (ty * v.py + v.oy)) * v.h;
    const D3D11_VIEWPORT vp{kN / 2 - floorf(sx), kN / 2 - floorf(sy), v.w, v.h, 0, 1};
    c->RSSetViewports(1, &vp);
    const float zero[4] = {};
    c->ClearRenderTargetView(rtv, zero);
  }
  std::vector<float> Read() {
    std::vector<float> o(kN * kN);
    c->CopyResource(st, rt);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(c->Map(st, 0, D3D11_MAP_READ, 0, &m))) return o;
    for (int y = 0; y < kN; ++y)
      for (int x = 0; x < kN; ++x) memcpy(&o[y * kN + x], static_cast<const uint8_t*>(m.pData) + y * m.RowPitch + x * 16 + 8, 4);
    c->Unmap(st, 0);
    return o;
  }
  // One star, by the draw call `kind`. DCS uses DrawIndexed.
  void Star(int kind) {
    if (kind == fd::fdexport::kDkIndexed) c->DrawIndexed(1, 0, 0);
    else c->Draw(1, 0);
  }
  // minPx < 0: DCS's shader. Else ours, bound by hand with the focus view's numbers.
  std::vector<float> Draw(const View& v, float tx, float ty, float mag, float minPx) {
    Set(v, tx, ty, mag);
    if (minPx >= 0) {
      D3D11_VIEWPORT vp{};
      UINT n = 1;
      c->RSGetViewports(&n, &vp);
      const StarCb cb{{vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height}, {minPx}};
      c->UpdateSubresource(g_obj.cb[0], 0, nullptr, &cb, 0, 0);
      const float r[20] = {kFocus.px, 0, kFocus.ox, 0, 0, kFocus.py, kFocus.oy, 0, 0, 0, 0.5f, 0.1f, 0, 0, 1, 0,
                           1.0f, 1.0f / kFocus.w, 1.0f / kFocus.h, 0};
      c->UpdateSubresource(g_obj.ref, 0, nullptr, r, 0, 0);
      c->GSSetShader(g_obj.gs, nullptr, 0);
      c->GSSetConstantBuffers(kCbSlot, 1, &g_obj.cb[0]), c->GSSetShaderResources(kSrvSlot, 1, &g_obj.refSrv);
    }
    c->Draw(1, 0);
    c->GSSetShader(gs, nullptr, 0);
    ID3D11Buffer* noCb = nullptr;
    ID3D11ShaderResourceView* noSrv = nullptr;
    c->GSSetConstantBuffers(kCbSlot, 1, &noCb), c->GSSetShaderResources(kSrvSlot, 1, &noSrv);
    return Read();
  }
};

struct Stat {
  double lo = 1e30, hi = 0, sum = 0, peakLo = 1e30, peakHi = 0;
  int n = 0, wide = 0;  // the widest row, pixels
  double Mean() const { return sum / n; }
};
// A star at 8 x 8 sub-pixel positions near (tx, ty). Light on the screen: pixel values squared (DCS's tone curve in the dark, star_size.h) x
// the pixel's area on the plane z = 1.
Stat Measure(Rig& r, const View& v, float tx, float ty, float mag, float minPx) {
  Stat s;
  const float dx = 2 / (v.w * v.px), dy = 2 / (v.h * v.py);
  for (int j = 0; j < 8; ++j)
    for (int i = 0; i < 8; ++i) {
      const std::vector<float> p = r.Draw(v, tx + dx * (i + 0.37f) / 8, ty + dy * (j + 0.41f) / 8, mag, minPx);
      double sum = 0, peak = 0;
      for (int y = 0; y < kN; ++y) {
        int lit = 0;
        for (int x = 0; x < kN; ++x) sum += static_cast<double>(p[y * kN + x]) * p[y * kN + x], peak = (std::max)(peak, static_cast<double>(p[y * kN + x])), lit += p[y * kN + x] > 0;
        s.wide = (std::max)(s.wide, lit);
      }
      sum *= static_cast<double>(dx) * dy;
      s.lo = (std::min)(s.lo, sum), s.hi = (std::max)(s.hi, sum), s.sum += sum, ++s.n;
      s.peakLo = (std::min)(s.peakLo, peak), s.peakHi = (std::max)(s.peakHi, peak);
    }
  return s;
}

std::string Replace(std::string s, const std::string& a, const std::string& b) {
  const size_t p = s.find(a);
  return p == std::string::npos ? s : s.replace(p, a.size(), b);
}

void PatchTests() {
  std::string out, why;
  Check(PatchStarSource(kFixture, &out, &why) && out.find(kStarCall) != std::string::npos, "stars: the source patch takes the expected text");
  const std::string base = kFixture;
  const std::pair<const char*, const char*> bad[] = {
      {"float2 sizeClamped = max(sizeReal, pixelSize * starSizeMinPx);", "float2 sizeClamped = max(sizeReal, pixelSize * 3);"},
      {"lerp(sizeMin, sizeMax, magnitude*magnitude)", "lerp(sizeMin, sizeMax, magnitude)"},
      {"vertexOffset[ii] * sizeClamped;", "vertexOffset[ii] * sizeReal;"},
      {"[maxvertexcount(4)]", "[maxvertexcount(8)]"},
      {"min(sizeReal.x / sizeClamped.x, 1.0);", "1;"},
      {"dot(v.vTexCoord.xy, v.vTexCoord.xy)", "length(v.vTexCoord.xy)"},
      {"\tpsInput o;\n", "\tpsInput o;\n\tfloat2 sizeClamped = max(sizeReal, pixelSize * starSizeMinPx);\n"}};
  int refused = 0;
  for (const auto& [a, b] : bad) {
    const std::string t = Replace(base, a, b);
    std::string o;
    why.clear();
    refused += t != base && !PatchStarSource(t, &o, &why) && o.empty() && !why.empty();
  }
  Check(refused == 7, "stars: a changed line, one missing or one twice refuses the patch with a reason");
  Check(!PatchStarSource("", &out, &why), "stars: an empty file refuses");
  Build b;
  Check(!BuildStar(Replace(base, "[maxvertexcount(4)]", ""), L"", &b) && b.gsAngle.empty() && !b.why.empty(),
        "stars: a refused text builds nothing");
  Build b2;
  Check(!BuildStar(Replace(base, "float uScale;", "float uScale; float4 more;"), L"", &b2) && !b2.why.empty(),
        "stars: another layout of the constants refuses");
}

void Numbers(Rig& r, const char* name) {
  const double unit = (kFocus.w * kFocus.px) / (kPeriph.w * kPeriph.px);
  const double area = unit * (kFocus.h * kFocus.py) / (kPeriph.h * kPeriph.py);
  printf("  %s: a periphery pixel is %.2f focus pixels wide, %.1f in area\n", name, unit, area);
  bool ratioOk = true, equalOk = true, steadyOk = true, sizeOk = true, focusOk = true;
  for (float mag : {0.0f, 0.5f, 0.8f, 1.0f}) {
    const Stat sf = Measure(r, kFocus, 0, 0, mag, -1), sp = Measure(r, kPeriph, 0, 0, mag, -1);
    const Stat of = Measure(r, kFocus, 0, 0, mag, kMinHalfPx), op = Measure(r, kPeriph, 0, 0, mag, kMinHalfPx);
    printf("  %s mag %.1f, light periphery / focus: stock %.2f, ours %.4f; ours / stock in the focus %.4f; widest px stock "
           "%d / %d, ours %d / %d\n", name, mag, sp.Mean() / sf.Mean(), op.Mean() / of.Mean(), of.Mean() / sf.Mean(), sp.wide, sf.wide,
           op.wide, of.wide);
    printf("  %s mag %.1f, max / min over positions: total stock %.3f / %.3f, ours %.4f / %.4f; brightest pixel stock %.2f / "
           "%.2f, ours %.2f / %.2f\n", name, mag, sp.hi / sp.lo, sf.hi / sf.lo, op.hi / op.lo, of.hi / of.lo, sp.peakHi / sp.peakLo,
           sf.peakHi / sf.peakLo, op.peakHi / op.peakLo, of.peakHi / of.peakLo);
    ratioOk = ratioOk && fabs(sp.Mean() / sf.Mean() / area - 1) < 0.05;
    equalOk = equalOk && fabs(op.Mean() / of.Mean() - 1) < 0.03;
    steadyOk = steadyOk && op.hi / op.lo < 1.02 && of.hi / of.lo < 1.05;
    sizeOk = sizeOk && op.wide <= 4 && op.wide >= 3;
    focusOk = focusOk && fabs(of.Mean() / sf.Mean() - 1) < 0.05;
  }
  Check(ratioOk, "stars (a): DCS's shader gives the periphery the area ratio more light (same pixels, wider angle)");
  Check(equalOk, "stars (b): ours gives the periphery the focus view's light within 3 %");
  Check(steadyOk, "stars (b): ours keeps a star's light over sub-pixel positions");
  Check(sizeOk, "stars (b): ours draws the periphery's stars at the smallest size");
  Check(focusOk, "stars (c): the focus view's light as DCS draws it within 5 %");
  // The smallest size: what a moving star does.
  for (float m : {1.0f, 1.25f, 1.5f, 2.0f}) {
    const Stat p = Measure(r, kPeriph, 0, 0, 0.5f, m);
    printf("  %s smallest half size %.2f px: total x %.4f, brightest pixel x %.2f over positions, widest %d px\n", name, m,
           p.hi / p.lo, p.peakHi / p.peakLo, p.wide);
  }
  // (c) how near the focus is, pixel by pixel, on its axis.
  for (float mag : {0.0f, 0.5f, 1.0f}) {
    double worst = 0;
    for (int i = 0; i < 8; ++i) {
      const float tx = 0.0003f * i / 8;
      const std::vector<float> a = r.Draw(kFocus, tx, tx, mag, -1), b = r.Draw(kFocus, tx, tx, mag, kMinHalfPx);
      double peak = 0, diff = 0;
      for (size_t k = 0; k < a.size(); ++k) peak = (std::max)(peak, static_cast<double>(a[k])), diff = (std::max)(diff, fabs(static_cast<double>(a[k]) - b[k]));
      worst = (std::max)(worst, diff / peak);
    }
    printf("  %s focus, mag %.1f: largest pixel difference %.1f %% of the star's brightest pixel\n", name, mag, 100 * worst);
  }
  // Off the axis: the solid angle's light must stay. dOmega = dA cos^3.
  bool offOk = true;
  const Stat c0 = Measure(r, kPeriph, 0, 0, 1, kMinHalfPx), s0 = Measure(r, kPeriph, 0, 0, 1, -1);
  for (float deg : {20.0f, 30.0f, 40.0f}) {
    const float t = tanf(deg * 0.01745329f);
    const double cos3 = pow(cos(deg * 0.01745329), 3);
    const Stat o = Measure(r, kPeriph, t, 0, 1, kMinHalfPx), s = Measure(r, kPeriph, t, 0, 1, -1);
    printf("  %s %.0f deg off the axis, light in solid angle against the centre: ours %.3f, stock %.3f\n", name, deg,
           o.Mean() * cos3 / c0.Mean(), s.Mean() * cos3 / s0.Mean());
    offOk = offOk && fabs(o.Mean() * cos3 / c0.Mean() - 1) < 0.03;
  }
  Check(offOk, "stars: the light stays the same off the axis (the star's own direction is followed)");
}

// A pass object as PassIs reads it: the name's length at +8, the text behind it.
struct Pass {
  uint64_t vt = 0, n = 0;
  char name[40] = {};
  explicit Pass(const char* s) : n(strlen(s)) { memcpy(name, s, n); }
};
struct FdKeep {
  ID3D11Device* dev = fd::g_s.dev;
  ID3D11DeviceContext* ctx = fd::g_s.ctx;
  uint64_t frame = fd::g_s.frame;
  int hmdOrd = fd::g_s.hmdOrd, last = fd::g_s.lastHmdCount;
  bool synced = fd::g_cpSynced;
  DWORD tid = ptiming::g_topTid.exchange(GetCurrentThreadId());  // the render thread is this one
  ~FdKeep() {
    fd::StarClose();
    fd::g_s.dev = dev, fd::g_s.ctx = ctx, fd::g_s.frame = frame, fd::g_s.hmdOrd = hmdOrd, fd::g_s.lastHmdCount = last;
    fd::g_cpSynced = synced, ptiming::g_topTid = tid;
  }
};

void ToggleTests(Rig& r, const char* name);  // below
// Identity by output, then frames of four views through StarBoundary and the armed draw entries.
void HookTests(Rig& r, const char* name) {
  if (fd::g_armTable || fd::g_drawArmed || fd::ForeignTableHooks()) {
    Check(false, "stars: no in-pass arm held when the hook test starts");
    return;
  }
  FdKeep keep;
  g_build = r.b, g_buildState = 1;
  g_jobStep = &JobStep;
  g_ready = true, g_refused = false, g_fault = false;
  fd::g_s.dev = r.d, fd::g_s.ctx = r.c, fd::g_s.lastHmdCount = 4, fd::g_cpSynced = true, fd::g_s.frame = 5000;
  Pass pass("TransparentDecalPass"), other("TransparentPass");
  uint64_t was[4];
  for (int v = 0; v < 4; ++v) was[v] = g_swapped[v].load();
  const uint64_t noRef0 = g_noRef.load();
  // One frame: per view the picture and whether DCS's state came back.
  bool back = true;
  Pass* in = &pass;
  int kind = fd::fdexport::kDkIndexed;
  auto frame = [&](std::vector<std::vector<float>>* pics) {
    ++fd::g_s.frame;
    for (int v = 0; v < 4; ++v) {
      fd::g_s.hmdOrd = v;
      fd::StarBoundary(&other, true, plod::kOther), fd::StarBoundary(&other, false, plod::kOther);
      r.Set(v < 2 ? kPeriph : kFocus, 0.0002f, 0.0003f, 1);
      fd::StarBoundary(in, true, plod::kOther);
      r.Star(kind);
      fd::StarBoundary(in, false, plod::kOther);
      ID3D11GeometryShader* g = nullptr;
      ID3D11Buffer* cb = nullptr;
      ID3D11ShaderResourceView* sv = nullptr;
      r.c->GSGetShader(&g, nullptr, nullptr), r.c->GSGetConstantBuffers(kCbSlot, 1, &cb), r.c->GSGetShaderResources(kSrvSlot, 1, &sv);
      back = back && g == r.gs && !cb && !sv;
      if (g) g->Release();
      if (cb) cb->Release();
      if (sv) sv->Release();
      back = back && fd::g_szView < 0 && !fd::g_drawArmed && !fd::g_armTable;
      if (pics) pics->push_back(r.Read());
    }
  };
  r.c->GSSetConstantBuffers(kCbSlot, 1, std::array<ID3D11Buffer*, 1>{}.data());
  ID3D11ShaderResourceView* none = nullptr;
  r.c->GSSetShaderResources(kSrvSlot, 1, &none);
  Tick(true);
  for (int i = 0; i < 20 && !g_nIdent.load(); ++i) frame(nullptr), gpttest::WaitGpuIdle(r.d, r.c), Tick(true), Sleep(10);
  Check(g_nIdent.load() == 1 && IsStarGs(r.gs), "stars: DCS's geometry shader identified by its output, through the pass hook");
  Check(back, "stars: the shader, our two slots and the context table are DCS's after each pass");
  if (g_nIdent.load() == 1) {
    g_refValid = false;
    std::vector<std::vector<float>> one, two;
    frame(&one), frame(&two);
    const std::vector<float> stockP = r.Draw(kPeriph, 0.0002f, 0.0003f, 1, -1), wantF = r.Draw(kFocus, 0.0002f, 0.0003f, 1, kMinHalfPx);
    const std::vector<float> wantP = r.Draw(kPeriph, 0.0002f, 0.0003f, 1, kMinHalfPx);
    const std::vector<float> stockF = r.Draw(kFocus, 0.0002f, 0.0003f, 1, -1);
    Check(one[0] == stockP && one[1] == stockP && one[2] == stockF && one[3] == stockF, "stars: every view stock in the frame that copies the focus view's size");
    Check(two[0] == wantP && two[1] == wantP && two[2] == wantF && two[3] == wantF && wantP != stockP,
          "stars: from the next frame every view is drawn by angle, with the sizes copied from the focus view's own constants");
    Check(g_noRef.load() >= noRef0 + 4 && g_swapped[0].load() == was[0] + 1 && g_swapped[3].load() == was[3] + 1,
          "stars: the counters per view");
    ToggleTests(r, name);
    fd::g_s.lastHmdCount = 2;
    std::vector<std::vector<float>> plain;
    frame(&plain);
    Check(plain[0] == stockP, "stars: without Quad Views DCS's own draw");
    fd::g_s.lastHmdCount = 4;
    Tick(false);
    std::vector<std::vector<float>> off;
    frame(&off);
    Check(off[0] == stockP, "stars: key off, DCS's own draw at once");
  }
  // Found again from the start, by another draw call and in another pass.
  Pass sky("SkyPass"), gui("GUIPass");
  const auto fresh = [&] {
    for (int i = 0; i < g_nIdent.load(); ++i) g_ident[i]->Release(), g_ident[i] = nullptr;
    g_nIdent = 0;
    for (int i = 0; i < g_nSeen; ++i) g_seen[i]->Release(), g_seen[i] = nullptr;
    g_nSeen = 0, g_kinds = 0, g_nNotes = 0, g_passAlso[0] = 0;
  };
  const auto find = [&](bool search, int rounds) {
    for (int i = 0; i < rounds && !(g_nIdent.load() && g_kinds.load()); ++i) {
      Tick(true), g_search = search;
      frame(nullptr), r.c->Flush(), Sleep(5);
    }
    return g_nIdent.load() == 1 && g_kinds.load() == 1u << kind;
  };
  const auto swapped = [&] {
    std::vector<std::vector<float>> p;
    g_search = false, frame(nullptr), frame(&p);
    return p[0] == r.Draw(kPeriph, 0.0002f, 0.0003f, 1, kMinHalfPx);
  };
  fresh(), kind = fd::fdexport::kDkDraw;
  Check(find(false, 40) && swapped() && !g_passAlso[0], "stars: found and drawn by angle by Draw too");
  fresh(), kind = fd::fdexport::kDkIndexed, in = &sky;
  Check(!find(false, 40) && !g_nNotes, "stars: another pass is left alone while the search is off");
  Check(find(true, 200) && !strcmp(g_passAlso, "SkyPass") && swapped(), "stars: the search finds the star draw in another pass, and that pass is kept");
  const std::string notes = NotesText();
  printf("  %s: geometry shader draws seen: %s\n", name, notes.c_str());
  Check(notes.find("SkyPass DrawIndexed topology 1 b0 " + std::to_string(r.b.globals) + " B x ") != std::string::npos, "stars: the log names the pass and the draw call");
  fresh(), in = &gui;
  Check(!find(true, 40) && !g_nNotes, "stars: a pass our other features arm for themselves is not searched");
  Check(back, "stars: DCS's state is back after every pass of the search");
  Tick(false), g_search = false;
  // A shader that is not gsStar as built: the brightness of another file.
  Build other2;
  if (BuildStar(Replace(kFixture, "starBrightnessMax = 0.04", "starBrightnessMax = 0.05"), L"", &other2)) {
    ID3D11GeometryShader* g = nullptr;
    IdJob j;
    const bool rec = SUCCEEDED(r.d->CreateGeometryShader(other2.gs.data(), other2.gs.size(), nullptr, &g)) && RecordJob(r.d, r.b, g, &j);
    g_job = rec ? &j : nullptr;
    for (int i = 0; i < 500 && rec && j.state.load() < 3; ++i) JobStep(r.c), gpttest::WaitGpuIdle(r.d, r.c);
    g_job = nullptr;
    Check(rec && JobVerdict(j.data) == 0, "stars: a geometry shader with other numbers is not taken");
    j.Release();
    if (g) g->Release();
  } else {
    Check(false, "stars: the other stand-in builds");
  }
  printf("  %s: hook path done\n", name);
}

// Flight 20261224-0835: view 0 lost one of its two star draws a frame. d3d11 submits inside a state call and puts its "after flush" entries
// into the context's table; the next draw through them went past our draw hook. WARP does not submit there, so d3d11's own Flush is called right
// before the state call: the table the hooks find after the call is the same.
void RawFlush(ID3D11DeviceContext* c) {
  using Fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
  void** vt = *reinterpret_cast<void***>(c);
  void* own = fd::g_tpArmed[fd::kTpFlush] ? fd::g_tpOrig[fd::kTpFlush] : vt[DcsQv_ContextSlot("Flush")];
  reinterpret_cast<Fn>(own)(c);
}
// The state calls an effect makes before a draw, each setting what is bound.
struct Apply {
  static constexpr int kCalls = 20;
  static const char* Name(int k) {
    static const char* const n[kCalls] = {"GSSetShader", "GSSetConstantBuffers", "GSSetShaderResources", "GSSetSamplers", "PSSetShader", "VSSetShader", "PSSetConstantBuffers",
                                          "PSSetShaderResources", "VSSetShaderResources", "VSSetConstantBuffers", "IASetVertexBuffers", "IASetIndexBuffer", "IASetInputLayout",
                                          "IASetPrimitiveTopology", "OMSetBlendState", "OMSetDepthStencilState", "RSSetState", "RSSetViewports", "OMSetRenderTargets", "Map"};
    return n[k];
  }
  ID3D11GeometryShader* gs = nullptr;
  ID3D11Buffer *b0 = nullptr, *b6 = nullptr, *b7 = nullptr, *ib = nullptr, *vb = nullptr, *dyn = nullptr;
  ID3D11ShaderResourceView* white = nullptr;
  ID3D11SamplerState* smp = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11BlendState* bs = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  explicit Apply(Rig& r) : gs(r.gs), b0(r.b0), b6(r.b6), b7(r.b7), vb(r.vb), ps(r.ps), vs(r.vs), rtv(r.rtv) {
    DXGI_FORMAT f;
    UINT o;
    r.c->GSGetShaderResources(125, 1, &white), r.c->GSGetSamplers(0, 1, &smp), r.c->IAGetInputLayout(&il), r.c->IAGetIndexBuffer(&ib, &f, &o);
    r.c->OMGetBlendState(&bs, nullptr, nullptr), r.c->RSGetState(&rs);
    const D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE};
    r.d->CreateBuffer(&bd, nullptr, &dyn);
  }
  ~Apply() {
    for (IUnknown* p : std::initializer_list<IUnknown*>{white, smp, il, ib, bs, rs, dyn})
      if (p) p->Release();
  }
  void Call(ID3D11DeviceContext* c, int k, const D3D11_VIEWPORT& vp) {
    const UINT stride = sizeof(StarVertex), off = 0;
    ID3D11Buffer* two[2] = {b6, b7};
    ID3D11Buffer* noB = nullptr;
    ID3D11ShaderResourceView* noV = nullptr;
    D3D11_MAPPED_SUBRESOURCE m{};
    switch (k) {
      case 0: c->GSSetShader(gs, nullptr, 0); break;
      case 1: c->GSSetConstantBuffers(0, 1, &b0), c->GSSetConstantBuffers(6, 2, two); break;
      case 2: c->GSSetShaderResources(125, 1, &white); break;
      case 3: c->GSSetSamplers(0, 1, &smp); break;
      case 4: c->PSSetShader(ps, nullptr, 0); break;
      case 5: c->VSSetShader(vs, nullptr, 0); break;
      case 6: c->PSSetConstantBuffers(0, 1, &b0); break;
      case 7: c->PSSetShaderResources(0, 1, &noV); break;
      case 8: c->VSSetShaderResources(0, 1, &noV); break;
      case 9: c->VSSetConstantBuffers(0, 1, &noB); break;
      case 10: c->IASetVertexBuffers(0, 1, &vb, &stride, &off); break;
      case 11: c->IASetIndexBuffer(ib, DXGI_FORMAT_R16_UINT, 0); break;
      case 12: c->IASetInputLayout(il); break;
      case 13: c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST); break;
      case 14: c->OMSetBlendState(bs, nullptr, 0xffffffffu); break;
      case 15: c->OMSetDepthStencilState(nullptr, 0); break;
      case 16: c->RSSetState(rs); break;
      case 17: c->RSSetViewports(1, &vp); break;
      case 18: c->OMSetRenderTargets(1, &rtv, nullptr); break;
      case 19:
        if (SUCCEEDED(c->Map(dyn, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) c->Unmap(dyn, 0);
        break;
    }
  }
};

// Two star draws per view, d3d11's table toggled in view 0 at one state call before the first or the second. The right eye's view is never touched.
void ToggleTests(Rig& r, const char* name) {
  Apply ap(r);
  Pass pass("TransparentDecalPass");
  bool back = true;
  // how: 0 the whole effect before each draw; 1 before the second draw the one call only; 2 as 0, and $Globals uploaded anew before the draw.
  auto frame = [&](int at, int draw, int how, std::vector<std::vector<float>>* pics) {
    ++fd::g_s.frame;
    for (int v = 0; v < 4; ++v) {
      fd::g_s.hmdOrd = v;
      const View& w = v < 2 ? kPeriph : kFocus;
      r.Set(w, 0.0002f, 0.0003f, 1);
      D3D11_VIEWPORT vp{};
      UINT n = 1;
      r.c->RSGetViewports(&n, &vp);
      const D3D11_VIEWPORT old{0, 0, 64, 64, 0, 1};  // another pass's
      r.c->RSSetViewports(1, &old), r.c->GSSetShader(nullptr, nullptr, 0);
      fd::StarBoundary(&pass, true, plod::kOther);
      for (int d = 0; d < 2; ++d) {
        for (int k = 0; k < Apply::kCalls; ++k) {
          const bool here = v == 0 && d == draw && k == at;
          if (d == 1 && how == 1 && !here) continue;
          if (here) RawFlush(r.c);
          ap.Call(r.c, k, vp);
        }
        if (how == 2) {
          std::vector<uint8_t> g(r.b.globals);
          Put(g, r.b.off.matWorld, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
          Put(g, r.b.off.uScale, {1.0f, 1.0f / w.w, 1.0f / w.h});
          r.c->UpdateSubresource(r.b0, 0, nullptr, g.data(), 0, 0);
        }
        r.c->DrawIndexed(1, 0, 0);
      }
      fd::StarBoundary(&pass, false, plod::kOther);
      ID3D11GeometryShader* g = nullptr;
      ID3D11Buffer* cb = nullptr;
      ID3D11ShaderResourceView* sv = nullptr;
      r.c->GSGetShader(&g, nullptr, nullptr), r.c->GSGetConstantBuffers(kCbSlot, 1, &cb), r.c->GSGetShaderResources(kSrvSlot, 1, &sv);
      back = back && g == r.gs && !cb && !sv && fd::g_szView < 0 && !fd::g_drawArmed && !fd::g_armTable;
      if (g) g->Release();
      if (cb) cb->Release();
      if (sv) sv->Release();
      if (pics) pics->push_back(r.Read());
    }
  };
  std::vector<std::vector<float>> want, stock;
  g_want = false, frame(-1, 0, 0, &stock), g_want = true;
  frame(-1, 0, 0, nullptr), frame(-1, 0, 0, nullptr), frame(-1, 0, 0, &want);
  Check(want[0] == want[1] && want[2] == want[3] && want[0] != stock[0] && want[2] != stock[2], "stars: two draws a view, all by angle");
  int bad = 0, cases = 0;
  std::string where;
  for (int how = 0; how < 3; ++how)
    for (int draw = 0; draw < 2; ++draw)
      for (int at = 0; at < Apply::kCalls; ++at) {
        std::vector<std::vector<float>> p;
        frame(at, draw, how, &p);
        ++cases;
        if (p[0] == want[0] && p[1] == want[0] && p[2] == want[2] && p[3] == want[2]) continue;
        if (++bad <= 12) where += std::string(where.empty() ? "" : ", ") + Apply::Name(at) + " before draw " + std::to_string(draw + 1) + " way " + std::to_string(how);
      }
  printf("  %s: d3d11's table toggled at a state call of view 0's star pass: %d of %d cases with another picture%s%s\n", name, bad, cases, bad ? ": " : "", where.c_str());
  Check(!bad, "stars: no star draw goes past us when d3d11 toggles its table at any state call before either draw: both eyes the same");
  Check(back, "stars: DCS's shader, our slots and the table are DCS's after every such pass");

  // A pass that starts with the star shader bound, DCS binding something of its own in our slots, and another shader after the stars.
  ID3D11Buffer* mine = nullptr;
  const D3D11_BUFFER_DESC md{256, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
  r.d->CreateBuffer(&md, nullptr, &mine);
  bool kept = true, slots = true;
  std::vector<float> pic;
  ++fd::g_s.frame;
  for (int v = 0; v < 4; ++v) {
    fd::g_s.hmdOrd = v;
    r.Set(v < 2 ? kPeriph : kFocus, 0.0002f, 0.0003f, 1);
    r.c->GSSetShader(r.gs, nullptr, 0);
    fd::StarBoundary(&pass, true, plod::kOther);
    r.c->DrawIndexed(1, 0, 0);
    r.c->GSSetConstantBuffers(kCbSlot, 1, &mine), r.c->GSSetShaderResources(kSrvSlot, 1, &ap.white);
    // What another part of ours does round its own draw: reads the shader, takes it out, puts it back.
    ID3D11GeometryShader* g = nullptr;
    r.c->GSGetShader(&g, nullptr, nullptr);
    r.c->GSSetShader(nullptr, nullptr, 0), r.c->GSSetShader(g, nullptr, 0);
    kept = kept && g == g_obj.gs;
    if (g) g->Release();
    RawFlush(r.c), r.c->DrawIndexed(1, 0, 0);  // past the draw hook
    r.c->GSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* cb = nullptr;
    ID3D11ShaderResourceView* sv = nullptr;
    r.c->GSGetShader(&g, nullptr, nullptr), r.c->GSGetConstantBuffers(kCbSlot, 1, &cb), r.c->GSGetShaderResources(kSrvSlot, 1, &sv);
    slots = slots && !g && cb == mine && sv == ap.white;
    if (cb) cb->Release();
    if (sv) sv->Release();
    fd::StarBoundary(&pass, false, plod::kOther);
    ID3D11Buffer* noB = nullptr;
    ID3D11ShaderResourceView* noV = nullptr;
    r.c->GSSetConstantBuffers(kCbSlot, 1, &noB), r.c->GSSetShaderResources(kSrvSlot, 1, &noV), r.c->GSSetShader(r.gs, nullptr, 0);
    pic = r.Read();
    kept = kept && pic == want[v];
  }
  if (mine) mine->Release();
  Check(kept, "stars: a shader bound before the pass, a save and restore of it and DCS's own binds in our slots change nothing");
  Check(slots, "stars: DCS's own binds are back in our slots as soon as it sets another shader");

  // The net: the left periphery's pass never reaches us.
  const auto lame = [&](std::vector<std::vector<float>>* pics) {
    ++fd::g_s.frame;
    for (int v = 0; v < 4; ++v) {
      fd::g_s.hmdOrd = v;
      D3D11_VIEWPORT vp{};
      UINT n = 1;
      r.Set(v < 2 ? kPeriph : kFocus, 0.0002f, 0.0003f, 1), r.c->RSGetViewports(&n, &vp);
      r.c->GSSetShader(nullptr, nullptr, 0);
      if (v != 1) fd::StarBoundary(&pass, true, plod::kOther);
      for (int d = 0; d < 2; ++d) {
        for (int k = 0; k < Apply::kCalls; ++k) ap.Call(r.c, k, vp);
        r.c->DrawIndexed(1, 0, 0);
      }
      if (v != 1) fd::StarBoundary(&pass, false, plod::kOther);
      if (pics) pics->push_back(r.Read());
    }
  };
  frame(-1, 0, 0, nullptr);
  const uint64_t uneven0 = g_net.uneven.load(), holds0 = g_net.holds.load();
  for (int i = 0; i < 3; ++i) lame(nullptr);
  std::vector<std::vector<float>> held, again;
  lame(&held);
  Check(g_net.uneven.load() == uneven0 + 3 && g_net.holds.load() == holds0 + 1 && held[0] == stock[0] && held[1] == stock[0] && held[2] == stock[2] && held[3] == stock[2],
        "stars: three frames with the eyes apart, then DCS's stars in every view");
  for (int i = 0; i < kHoldFrames - 1; ++i) frame(-1, 0, 0, nullptr);
  Check(g_net.hold.load(), "stars: held until the eyes matched for long enough");
  for (int i = 0; i < 3; ++i) frame(-1, 0, 0, nullptr);
  frame(-1, 0, 0, &again);
  Check(!g_net.hold.load() && again[0] == want[0] && again[1] == want[0] && again[2] == want[2] && again[3] == want[2], "stars: by angle again in every view");
  // The key goes off between two views: the frame ends as it began.
  std::vector<std::vector<float>> off;
  ++fd::g_s.frame;
  for (int v = 0; v < 4; ++v) {
    if (v == 1) g_want = false;
    fd::g_s.hmdOrd = v;
    r.Set(v < 2 ? kPeriph : kFocus, 0.0002f, 0.0003f, 1);
    fd::StarBoundary(&pass, true, plod::kOther);
    r.c->DrawIndexed(1, 0, 0), r.c->DrawIndexed(1, 0, 0);
    fd::StarBoundary(&pass, false, plod::kOther);
    off.push_back(r.Read());
  }
  g_want = true;
  Check(off[0] == want[0] && off[1] == want[0] && off[3] == want[2], "stars: a frame begun by angle ends by angle in every view");
}

int g_outs = 0;
void RunOn(const std::string& src, const std::wstring& root, const char* name) {
  Build b;
  const bool built = BuildStar(src, root, &b);
  if (!built) printf("  %s: %s\n", name, b.why.c_str());
  Check(built, "stars: the effect builds, stock and patched, with the expected constants");
  if (!built) return;
  if (const std::wstring dir = dcsinstall::EnvVar(L"QV_STAR_OUT"); !dir.empty()) {
    FILE* f = _wfsopen((dir + L"\\gs_" + std::to_wstring(g_outs++) + L".dxbc").c_str(), L"wb", _SH_DENYNO);
    if (f) fwrite(b.gs.data(), 1, b.gs.size(), f), fclose(f);
  }
  {
    Rig r;
    if (!r.Make(b) || !g_obj.Make(r.d, b.gsAngle, b.globals)) {
      Check(false, "stars: the WARP rig");
    } else {
      Numbers(r, name);
      HookTests(r, name);
    }
    Shutdown();
  }
  g_obj.Release();
}

void Run() {
  printf("-- stars by angle ([Color] StarSize, WARP) --\n");
  PatchTests();
  RunOn(kFixture, L"", "stand-in");
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("stars: DCS's Star.fx");
    return;
  }
  std::string src;
  if (eshd::TreeInclude::ReadAll(dcsinstall::Shaders() + L"Star.fx", &src)) {
    std::string out, why;
    if (PatchStarSource(src, &out, &why)) RunOn(src, dcsinstall::Shaders(), "installed Star.fx");
    else QvSkip("stars: the installed Star.fx is another text (%s): drawn stock\n", why.c_str());
  }
  const std::wstring more = dcsinstall::EnvVar(L"QV_STAR_FX");
  if (!more.empty() && eshd::TreeInclude::ReadAll(more, &src)) RunOn(src, dcsinstall::Shaders(), "QV_STAR_FX");
}
}  // namespace startest
