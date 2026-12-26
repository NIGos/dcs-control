// The DLSS edge repair's GPU cost and its exactness, pass by pass (age, tone, blend), on a synthetic dusk cockpit:
// thin struts and a panel that move against the world (parallax), world lights and panel lights in the emitter mask,
// Halton jitter, DLSS 5's output stood in by a tone curve of the upsampled input. The passes run as DispatchAfter runs
// them (in place, DLSS 5 on), once shipped (the tile lists: drep::BuildTileLists, indirect tone and blend) and once as
// the reference (the same shader sources built without DREP_TILE_LIST: one group per tile of the whole output, as
// before the lists), on the same frames: the outputs must be the same bytes.
//  - Run(): in the suite, on WARP at small view sizes (several scenes, every frame compared);
//  - Perf() (QV_DLSS_REPAIR_PERF=1, the program returns after it): the GPU, the four Quad Views views at the flown sizes
//    (periphery 624x616 -> 1076x1060, focus 1132x1120 -> 1952x1928), timestamps per pass, and the same comparison.
//    Never with DCS running (a GPU bench).
#pragma once

namespace dlssperf {

namespace drep = dlssv::life::drep;
using dlssrig::Rel;

// The scene: written by kSceneCs at render resolution (colour, depth, motion, emitter mask), DLSS 5's output stand-in
// by kDlssCs at output resolution.
struct SceneCb {
  int32_t size[2];
  float jitter[2];  // the sample's offset (as drep::Params::jitter)
  float camX, strutX;   // the world's and the struts' screen offsets this frame
  float pan, strutPan;  // their motion since the previous frame (render px; the MV, current -> previous)
  int32_t outSize[2];
  float ratio[2];
  uint32_t lights, noStruts;  // world lights on; no struts (a still cockpit-free view)
  float pad[2];
};
static_assert(sizeof(SceneCb) % 16 == 0, "SceneCb");
inline const char kSceneCs[] = R"(
cbuffer S : register(b0) {
  int2 gSize; float2 gJit; float gCamX, gStrutX, gPan, gStrutPan; int2 gOutSize; float2 gRatio; uint gLights, gNoStruts; float2 gPad;
};
RWTexture2D<float4> gColor : register(u0);
RWTexture2D<float> gDepth : register(u1);
RWTexture2D<float2> gMv : register(u2);
RWTexture2D<float> gLight : register(u3);
float Hash(float2 p) { return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453); }
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (id.x >= (uint)gSize.x || id.y >= (uint)gSize.y) return;
  const float2 s = float2(id.xy) + 0.5 + gJit;       // where this texel samples the screen
  const float2 w = float2(s.x + gCamX, s.y);          // the world under it
  // Dusk terrain: dark, low contrast, some texture and a brighter horizon band.
  float3 c = float3(0.05, 0.045, 0.06) * (1.0 + 0.4 * sin(w.x * 0.031) * cos(w.y * 0.047)) + 0.015 * Hash(floor(w / 3.0));
  c += float3(0.08, 0.05, 0.03) * saturate(1.0 - abs(s.y - gSize.y * 0.35) / (gSize.y * 0.05));
  float z = 0.0004 + 0.0002 * Hash(floor(w / 16.0));  // reversed Z: far
  float2 mv = float2(gPan, 0.0);
  float light = 0.0;
  // World lights: one in 900 cells of 6x6 px, 2 px across.
  if (gLights) {
    const float2 cell = floor(w / 6.0);
    if (Hash(cell + 17.0) < 0.012 && all(abs(w - (cell * 6.0 + 3.0)) < 1.0)) { c = float3(6.0, 5.0, 3.0); light = 1.0; }
  }
  if (!gNoStruts) {
    // The cockpit: struts every 180 px (11 px wide), a diagonal bow frame and the panel (lower quarter), moving together.
    const float2 k = float2(s.x + gStrutX, s.y);
    const bool strut = fmod(abs(k.x), 180.0) < 11.0 || abs(k.x - k.y * 0.6 - 140.0) < 7.0 || s.y > gSize.y * 0.75;
    if (strut) {
      z = 0.35 + 0.05 * Hash(floor(k / 32.0));
      c = float3(0.03, 0.03, 0.032) * (1.0 + 0.3 * Hash(floor(k / 4.0)));
      mv = float2(gStrutPan, 0.0);
      light = 0.0;
      // Panel lights (in the emitter mask): a few lit instrument dots.
      if (s.y > gSize.y * 0.75) {
        const float2 cell = floor(k / 10.0);
        if (Hash(cell + 3.0) < 0.05 && all(abs(k - (cell * 10.0 + 5.0)) < 1.0)) { c = float3(0.4, 2.0, 0.4); light = 1.0; }
      }
    }
  }
  gColor[id.xy] = float4(c, 1.0);
  gDepth[id.xy] = z;
  gMv[id.xy] = mv;
  gLight[id.xy] = light;
}
)";
// DLSS 5's output stand-in: the input upsampled (bilinear, at the output pixel's input position) through a tone curve.
inline const char kDlssCs[] = R"(
cbuffer S : register(b0) {
  int2 gSize; float2 gJit; float gCamX, gStrutX, gPan, gStrutPan; int2 gOutSize; float2 gRatio; uint gLights, gNoStruts; float2 gPad;
};
Texture2D<float4> gColor : register(t0);
RWTexture2D<float4> gOut : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (id.x >= (uint)gOutSize.x || id.y >= (uint)gOutSize.y) return;
  const float2 s = (float2(id.xy) + 0.5) * gRatio - gJit - 0.5;
  const int2 b = int2(floor(s));
  const float2 f = s - float2(b);
  float3 t[4];
  [unroll] for (int k = 0; k < 4; ++k) t[k] = gColor.Load(int3(clamp(b + int2(k & 1, k >> 1), int2(0, 0), gSize - 1), 0)).rgb;
  const float3 c = lerp(lerp(t[0], t[1], f.x), lerp(t[2], t[3], f.x), f.y);
  gOut[id.xy] = float4(1.3 * pow(max(c, 0.0), 0.85), 1.0);
}
)";

inline bool CompileDefs(const char* src, size_t n, const D3D_SHADER_MACRO* defs, ID3DBlob** code) {
  using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT,
                                     UINT, ID3DBlob**, ID3DBlob**);
  wchar_t sys[MAX_PATH];
  const UINT len = GetSystemDirectoryW(sys, MAX_PATH);
  HMODULE m = len && len < MAX_PATH ? LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str()) : nullptr;
  auto compile = m ? reinterpret_cast<CompileFn>(GetProcAddress(m, "D3DCompile")) : nullptr;
  if (!compile) return false;
  ID3DBlob* err = nullptr;
  const HRESULT hr = compile(src, n, "perf", defs, nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code, &err);
  if (FAILED(hr) && err) printf("    %.*s\n", static_cast<int>(err->GetBufferSize()), static_cast<const char*>(err->GetBufferPointer()));
  Rel(err);
  return SUCCEEDED(hr);
}

struct Gpu {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
};
inline ID3D11ComputeShader* Cs(ID3D11Device* dev, const void* p, size_t n) {
  ID3D11ComputeShader* cs = nullptr;
  if (FAILED(dev->CreateComputeShader(p, n, nullptr, &cs))) return nullptr;
  return cs;
}
inline ID3D11ComputeShader* CsOf(ID3D11Device* dev, const std::vector<uint8_t>& b) { return b.empty() ? nullptr : Cs(dev, b.data(), b.size()); }
inline ID3D11ComputeShader* CsSrc(ID3D11Device* dev, const char* src, size_t n, const D3D_SHADER_MACRO* defs = nullptr) {
  ID3DBlob* b = nullptr;
  if (!CompileDefs(src, n, defs, &b)) return nullptr;
  ID3D11ComputeShader* cs = Cs(dev, b->GetBufferPointer(), b->GetBufferSize());
  Rel(b);
  return cs;
}

// Stale contents for the repair's own state at creation, different per variant (seed): D3D11 leaves a new resource's
// bytes undefined (WARP hands out recycled heap memory, so they differ from run to run); whatever the passes read
// before they wrote it must never reach the output, so each variant starts from its own noise and the comparison
// catches such a read every run instead of now and then.
inline std::vector<uint16_t> Noise16(size_t n, uint32_t seed, uint16_t lo, uint16_t hi, uint32_t oneIn = 1) {
  std::vector<uint16_t> r(n);
  uint32_t s = seed * 2654435761u + 0x9E3779B9u;
  for (uint16_t& v : r) {
    s = s * 1664525u + 1013904223u;
    v = (s >> 8) % oneIn ? 0 : static_cast<uint16_t>(lo + (s >> 16) % (hi - lo));
  }
  return r;
}

struct Tex {
  ID3D11Texture2D* t = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  bool Make(ID3D11Device* dev, DXGI_FORMAT f, int w, int h, const void* init = nullptr, UINT pitch = 0) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w, d.Height = h, d.MipLevels = 1, d.ArraySize = 1, d.Format = f, d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    const D3D11_SUBRESOURCE_DATA sd{init, pitch, 0};
    return SUCCEEDED(dev->CreateTexture2D(&d, init ? &sd : nullptr, &t)) && SUCCEEDED(dev->CreateShaderResourceView(t, nullptr, &srv)) &&
           SUCCEEDED(dev->CreateUnorderedAccessView(t, nullptr, &uav));
  }
  void Free() { Rel(uav), Rel(srv), Rel(t); }
};
struct Buf {
  ID3D11Buffer* b = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  bool MakeCount(ID3D11Device* dev, uint32_t init) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 4, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_R32_UINT, sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, sv.Buffer.NumElements = 1;
    D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};
    uv.Format = DXGI_FORMAT_R32_UINT, uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, uv.Buffer.NumElements = 1;
    const D3D11_SUBRESOURCE_DATA id{&init, 4, 0};
    return SUCCEEDED(dev->CreateBuffer(&bd, &id, &b)) && SUCCEEDED(dev->CreateShaderResourceView(b, &sv, &srv)) &&
           SUCCEEDED(dev->CreateUnorderedAccessView(b, &uv, &uav));
  }
  bool MakeTone(ID3D11Device* dev, uint32_t n, uint32_t seed) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = drep::kToneTileBytes * n, bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, bd.StructureByteStride = drep::kToneTileBytes;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_UNKNOWN, sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, sd.Buffer.NumElements = n;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = DXGI_FORMAT_UNKNOWN, ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, ud.Buffer.NumElements = n;
    // Stale sums: positive floats from 1 to 128 (the high half of an fp32), per variant.
    std::vector<uint16_t> hi = Noise16(static_cast<size_t>(n) * drep::kToneTileBytes / 4, seed, 0x3F80, 0x4300);
    std::vector<uint32_t> init(hi.size());
    for (size_t i = 0; i < hi.size(); ++i) init[i] = static_cast<uint32_t>(hi[i]) << 16;
    const D3D11_SUBRESOURCE_DATA id{init.data(), bd.ByteWidth, 0};
    return SUCCEEDED(dev->CreateBuffer(&bd, &id, &b)) && SUCCEEDED(dev->CreateShaderResourceView(b, &sd, &srv)) &&
           SUCCEEDED(dev->CreateUnorderedAccessView(b, &ud, &uav));
  }
  void Free() { Rel(uav), Rel(srv), Rel(b); }
};

// One view: its scene inputs and the repair's own state for one variant (shipped / reference).
struct Variant {
  Tex age[2], dz[2], tiles, out;
  Buf cut[2], tone;
  drep::ViewState lv;  // the tile lists (shipped variant): drep::EnsureList's fields only
  drep::TileDispatch td;  // this frame's
  int cur = 0;
  // As DispatchAfter's caller: havePrev (histOk) once a frame ran (dz[prv] holds its depth: the lists, tone and blend
  // run); ageValid one frame later (age[prv] holds ages made against a real previous depth, not dz's stale contents).
  bool havePrev = false, ageValid = false;
};
struct View {
  int w = 0, h = 0, ow = 0, oh = 0;
  Tex color, depth, mv, light;
  Variant var[2];
  bool Make(ID3D11Device* dev, int w_, int h_, int ow_, int oh_) {
    w = w_, h = h_, ow = ow_, oh = oh_;
    bool ok = color.Make(dev, DXGI_FORMAT_R16G16B16A16_FLOAT, w, h) && depth.Make(dev, DXGI_FORMAT_R32_FLOAT, w, h) &&
              mv.Make(dev, DXGI_FORMAT_R16G16_FLOAT, w, h) && light.Make(dev, DXGI_FORMAT_R16_FLOAT, w, h);
    for (int vi = 0; vi < 2 && ok; ++vi) {
      Variant& v = var[vi];
      for (int i = 0; i < 2 && ok; ++i) {
        const uint32_t seed = static_cast<uint32_t>(w * 31 + h) * 8u + static_cast<uint32_t>(vi * 2 + i);
        // dz: one texel in 64 a stored depth of 32 .. 16384, nearer than the far world (the rest 0, far: denser noise
        // would count as a cut, whose history is dropped anyway); ages: any; the count: over CUT_LIMIT or not.
        const std::vector<uint16_t> dz = Noise16(static_cast<size_t>(w) * h, seed, 0x5000, 0x7400, 64);
        const std::vector<uint16_t> age = Noise16(static_cast<size_t>(w) * h, seed + 4u, 0, 0xFFFF);
        ok = v.age[i].Make(dev, DXGI_FORMAT_R16_UINT, w, h, age.data(), w * 2) && v.dz[i].Make(dev, DXGI_FORMAT_R16_FLOAT, w, h, dz.data(), w * 2) &&
             v.cut[i].MakeCount(dev, Noise16(1, seed, 0, 0xFFFF)[0] * 7u);
      }
      ok = ok && v.tiles.Make(dev, DXGI_FORMAT_R8_UINT, static_cast<int>(drep::TileCount(w)), static_cast<int>(drep::TileCount(h))) &&
           v.out.Make(dev, DXGI_FORMAT_R16G16B16A16_FLOAT, ow, oh) &&
           v.tone.MakeTone(dev, drep::TileCount(ow) * drep::TileCount(oh), static_cast<uint32_t>(ow * 7 + oh + vi * 977)) &&
           drep::EnsureList(dev, v.lv, static_cast<uint32_t>(ow), static_cast<uint32_t>(oh));
    }
    return ok;
  }
  void Free() {
    color.Free(), depth.Free(), mv.Free(), light.Free();
    for (Variant& v : var) {
      for (int i = 0; i < 2; ++i) v.age[i].Free(), v.dz[i].Free(), v.cut[i].Free();
      v.tiles.Free(), v.out.Free(), v.tone.Free();
      drep::FreeList(v.lv);
    }
  }
};

struct Shaders {
  // [0] shipped (drep's blobs, over the tile lists), [1] reference (the sources without DREP_TILE_LIST: every tile)
  ID3D11ComputeShader *scene = nullptr, *dlss = nullptr, *age = nullptr, *tone[2] = {}, *blend[2] = {}, *list = nullptr, *listTone = nullptr;
  ID3D11Buffer *cb = nullptr, *scb = nullptr;
  bool Make(ID3D11Device* dev) {
    const D3D_SHADER_MACRO refTone[] = {{"DREP_INPLACE", "1"}, {nullptr, nullptr}};
    const D3D_SHADER_MACRO refBlend[] = {{"DREP_TONE", "1"}, {"DREP_INPLACE", "1"}, {nullptr, nullptr}};
    scene = CsSrc(dev, kSceneCs, sizeof(kSceneCs) - 1);
    dlss = CsSrc(dev, kDlssCs, sizeof(kDlssCs) - 1);
    age = CsOf(dev, drep::g_ageBlob);
    tone[0] = CsOf(dev, drep::g_toneInBlob);
    tone[1] = CsSrc(dev, drep::kToneShader, sizeof(drep::kToneShader) - 1, refTone);
    blend[0] = CsOf(dev, drep::g_blendToneInBlob);
    blend[1] = CsSrc(dev, drep::kBlendShader, sizeof(drep::kBlendShader) - 1, refBlend);
    list = CsOf(dev, drep::g_listBlob);
    listTone = CsOf(dev, drep::g_listToneBlob);
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(drep::Params), bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bool ok = SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &cb));
    bd.ByteWidth = sizeof(SceneCb);
    ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &scb));
    return ok && scene && dlss && age && tone[0] && tone[1] && blend[0] && blend[1] && list && listTone;
  }
  void Free() {
    Rel(scene), Rel(dlss), Rel(age), Rel(tone[0]), Rel(tone[1]), Rel(blend[0]), Rel(blend[1]), Rel(list), Rel(listTone), Rel(cb), Rel(scb);
  }
};

struct SceneOpt {
  float pan = 3.f, strutPan = 1.f;  // render px a frame (head turn: the struts 2 px of parallax against the world)
  bool lights = true, noStruts = false, emitterAges = true;
  float lightRatio = 2.f;  // [DLSS] EdgeRepairLights 200
};

// Timestamps of one frame (all views): start, after the scene, after age, tone, blend of each variant.
struct Stamps {
  ID3D11Query* dj = nullptr;
  ID3D11Query* ts[2][5] = {};  // per variant: start, after age, after the lists, after tone, after blend
  bool Make(ID3D11Device* dev) {
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, qt{D3D11_QUERY_TIMESTAMP, 0};
    bool ok = SUCCEEDED(dev->CreateQuery(&qd, &dj));
    for (auto& a : ts)
      for (auto*& q : a) ok = ok && SUCCEEDED(dev->CreateQuery(&qt, &q));
    return ok;
  }
  void Free() {
    Rel(dj);
    for (auto& a : ts)
      for (auto*& q : a) Rel(q);
  }
};

// One frame of every view: the scene, DLSS 5's stand-in into both variants' outputs, then per variant the age pass, the
// tone pass and the blend of every view (as DispatchAfter, in place). Stamps around each pass group when st is given.
inline void Frame(Gpu& g, Shaders& sh, std::vector<View>& views, int t, const SceneOpt& o, Stamps* st, int order) {
  ID3D11DeviceContext* c = g.c;
  ID3D11ShaderResourceView* none[9] = {};
  ID3D11UnorderedAccessView* noUav[4] = {};
  const float jx = dlssrig::Halton(t % 8 + 1, 2) - 0.5f, jy = dlssrig::Halton(t % 8 + 1, 3) - 0.5f;
  for (View& v : views) {
    SceneCb s{};
    s.size[0] = v.w, s.size[1] = v.h, s.jitter[0] = -jx, s.jitter[1] = -jy;
    s.camX = o.pan * t, s.strutX = o.strutPan * t, s.pan = o.pan, s.strutPan = o.strutPan;
    s.outSize[0] = v.ow, s.outSize[1] = v.oh;
    s.ratio[0] = static_cast<float>(v.w) / v.ow, s.ratio[1] = static_cast<float>(v.h) / v.oh;
    s.lights = o.lights ? 1u : 0u, s.noStruts = o.noStruts ? 1u : 0u;
    c->UpdateSubresource(sh.scb, 0, nullptr, &s, 0, 0);
    c->CSSetConstantBuffers(0, 1, &sh.scb);
    ID3D11UnorderedAccessView* u[4] = {v.color.uav, v.depth.uav, v.mv.uav, v.light.uav};
    c->CSSetShader(sh.scene, nullptr, 0);
    c->CSSetUnorderedAccessViews(0, 4, u, nullptr);
    c->Dispatch((v.w + 7) / 8, (v.h + 7) / 8, 1);
    c->CSSetUnorderedAccessViews(0, 4, noUav, nullptr);
    c->CSSetShader(sh.dlss, nullptr, 0);
    c->CSSetShaderResources(0, 1, &v.color.srv);
    c->CSSetUnorderedAccessViews(0, 1, &v.var[0].out.uav, nullptr);
    c->Dispatch((v.ow + 7) / 8, (v.oh + 7) / 8, 1);
    c->CSSetUnorderedAccessViews(0, 1, noUav, nullptr);
    c->CSSetShaderResources(0, 1, none);
    c->CopyResource(v.var[1].out.t, v.var[0].out.t);
  }
  for (int k = 0; k < 2; ++k) {
    const int vi = order ? 1 - k : k;  // alternate which variant runs first (cache warmth)
    if (st) c->End(st->ts[vi][0]);
    // The constant buffers: one per view, updated before each pass group (UpdateSubresource is ordered).
    auto params = [&](View& v, Variant& var) {
      drep::Params p{};
      p.size[0] = v.w, p.size[1] = v.h, p.mvScale[0] = p.mvScale[1] = 1.f;
      p.flags = (var.ageValid ? drep::flag::kAgeValid : 0u) | (o.emitterAges ? drep::flag::kEmitterAges | drep::flag::kLeaveLitEmitters : 0u);
      p.frames = 6, p.flatFrames = 0, p.strength = 1.f, p.zRatio = 1.5f, p.lightRatio = o.lightRatio;
      p.ratio[0] = static_cast<float>(v.w) / v.ow, p.ratio[1] = static_cast<float>(v.h) / v.oh;
      p.jitter[0] = -jx, p.jitter[1] = -jy;
      p.outSize[0] = v.ow, p.outSize[1] = v.oh;
      c->UpdateSubresource(sh.cb, 0, nullptr, &p, 0, 0);
      c->CSSetConstantBuffers(0, 1, &sh.cb);
    };
    for (View& v : views) {
      Variant& var = v.var[vi];
      params(v, var);
      const int cur = var.cur ^ 1, prv = var.cur;
      const UINT zero[4] = {};
      c->ClearUnorderedAccessViewUint(var.cut[cur].uav, zero);
      ID3D11ShaderResourceView* s1[7] = {v.depth.srv, var.dz[prv].srv, var.age[prv].srv, v.mv.srv, v.light.srv, var.cut[prv].srv, v.color.srv};
      ID3D11UnorderedAccessView* u1[4] = {var.age[cur].uav, var.cut[cur].uav, var.dz[cur].uav, var.tiles.uav};
      c->CSSetShader(sh.age, nullptr, 0);
      c->CSSetUnorderedAccessViews(0, 4, u1, nullptr);
      c->CSSetShaderResources(0, 7, s1);
      c->Dispatch(drep::TileCount(v.w), drep::TileCount(v.h), 1);
      c->CSSetShaderResources(0, 7, none);
      c->CSSetUnorderedAccessViews(0, 4, noUav, nullptr);
    }
    if (st) c->End(st->ts[vi][1]);
    const bool listed = vi == 0;  // shipped: the tile lists and indirect dispatches
    if (listed)
      for (View& v : views) {
        Variant& var = v.var[vi];
        if (!var.havePrev) continue;
        params(v, var);
        var.td = drep::BuildTileLists(c, var.lv, sh.list, sh.listTone, var.tiles.srv, static_cast<uint32_t>(v.ow), static_cast<uint32_t>(v.oh),
                                      o.lightRatio > 0.f && !o.emitterAges);
      }
    if (st) c->End(st->ts[vi][2]);
    for (View& v : views) {
      Variant& var = v.var[vi];
      if (!var.havePrev) continue;
      params(v, var);
      const int cur = var.cur ^ 1;
      ID3D11ShaderResourceView* st3[4] = {nullptr, v.color.srv, var.age[cur].srv, listed ? var.td.counts : nullptr};
      ID3D11UnorderedAccessView* ut[3] = {var.out.uav, var.tone.uav, listed ? var.td.toneList : nullptr};
      c->CSSetShader(sh.tone[vi], nullptr, 0);
      c->CSSetUnorderedAccessViews(0, 3, ut, nullptr);
      c->CSSetShaderResources(0, 4, st3);
      if (listed) c->DispatchIndirect(var.td.args, 12);
      else c->Dispatch((v.ow + 7) / 8, (v.oh + 7) / 8, 1);
      c->CSSetShaderResources(0, 4, none);
      c->CSSetUnorderedAccessViews(0, 3, noUav, nullptr);
    }
    if (st) c->End(st->ts[vi][3]);
    for (View& v : views) {
      Variant& var = v.var[vi];
      if (var.havePrev) {
        params(v, var);
        const int cur = var.cur ^ 1;
        ID3D11ShaderResourceView* s2[9] = {nullptr, v.color.srv, var.age[cur].srv, var.dz[cur].srv, v.light.srv, var.cut[cur].srv,
                                           var.tiles.srv, var.tone.srv, listed ? var.td.counts : nullptr};
        ID3D11UnorderedAccessView* ub[2] = {var.out.uav, listed ? var.td.blendList : nullptr};
        c->CSSetShader(sh.blend[vi], nullptr, 0);
        c->CSSetUnorderedAccessViews(0, 2, ub, nullptr);
        c->CSSetShaderResources(0, 9, s2);
        if (listed) c->DispatchIndirect(var.td.args, 0);
        else c->Dispatch((v.ow + 7) / 8, (v.oh + 7) / 8, 1);
        c->CSSetShaderResources(0, 9, none);
        c->CSSetUnorderedAccessViews(0, 2, noUav, nullptr);
      }
    }
    if (st) c->End(st->ts[vi][4]);
    for (View& v : views) {
      Variant& var = v.var[vi];
      var.cur ^= 1;
      var.ageValid = var.havePrev;  // (DispatchAfter's caller: ageValid = histOk)
      var.havePrev = true;
    }
  }
}

// The shipped variant's tile lists of this frame (all views): the blend's and the tone pass's groups against the
// tiles of the whole outputs (read back from the lists' counts), the largest list, and the indirect arguments checked
// against drep::ListArgs of the counts (each dimension within D3D11's 65535; argsBad counts the mismatches).
inline void ListFractions(Gpu& g, std::vector<View>& views, double* blend, double* tone, uint32_t* maxList = nullptr,
                          uint32_t* argsBad = nullptr) {
  uint64_t nb = 0, nt = 0, all = 0;
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = 24, bd.Usage = D3D11_USAGE_STAGING, bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Buffer *st = nullptr, *sc = nullptr;
  if (FAILED(g.dev->CreateBuffer(&bd, nullptr, &st))) return;
  bd.ByteWidth = 8;
  if (FAILED(g.dev->CreateBuffer(&bd, nullptr, &sc))) {
    Rel(st);
    return;
  }
  for (View& v : views) {
    if (!v.var[0].td.countBuf || !v.var[0].td.args) continue;
    g.c->CopyResource(st, v.var[0].td.args);
    g.c->CopyResource(sc, v.var[0].td.countBuf);
    UINT a[6] = {}, n[2] = {};
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(g.c->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
      memcpy(a, m.pData, sizeof(a));
      g.c->Unmap(st, 0);
    }
    if (SUCCEEDED(g.c->Map(sc, 0, D3D11_MAP_READ, 0, &m))) {
      memcpy(n, m.pData, sizeof(n));
      g.c->Unmap(sc, 0);
    }
    nb += n[0], nt += n[1];
    if (maxList) *maxList = std::max(*maxList, std::max(n[0], n[1]));
    for (int k = 0; k < 2; ++k) {
      uint32_t want[3];
      drep::ListArgs(n[k], want);
      // (an output of up to kListRow tiles has its counts copied as they are: X = count, Y = 1, also an empty list)
      if (static_cast<uint64_t>(drep::TileCount(v.ow)) * drep::TileCount(v.oh) <= drep::kListRow) want[0] = n[k], want[1] = 1;
      if (argsBad && (a[3 * k] != want[0] || a[3 * k + 1] != want[1] || a[3 * k + 2] != want[2] || a[3 * k] > 65535u ||
                      a[3 * k + 1] > 65535u))
        ++*argsBad;
    }
    all += static_cast<uint64_t>(drep::TileCount(v.ow)) * drep::TileCount(v.oh);
  }
  Rel(st), Rel(sc);
  *blend = all ? static_cast<double>(nb) / all : 0, *tone = all ? static_cast<double>(nt) / all : 0;
}
// Both variants' outputs of every view, compared byte for byte. Returns the differing bytes (and adds the outputs to
// the hash).
inline uint64_t CompareOutputs(Gpu& g, std::vector<View>& views, dlssgold::Hash* h, uint64_t* changed) {
  ID3D11DeviceContext* saved = dlssrig::g_rig.c;
  ID3D11Device* savedDev = dlssrig::g_rig.dev;
  dlssrig::g_rig.c = g.c, dlssrig::g_rig.dev = g.dev;
  uint64_t diff = 0;
  for (View& v : views) {
    const std::vector<uint16_t> a = dlssrig::ReadTex<uint16_t>(v.var[0].out.t, v.ow, v.oh, 4);
    const std::vector<uint16_t> b = dlssrig::ReadTex<uint16_t>(v.var[1].out.t, v.ow, v.oh, 4);
    if (a.size() != b.size() || a.empty()) {
      diff += 1;
      continue;
    }
    for (size_t i = 0; i < a.size(); ++i) diff += a[i] != b[i];
    if (h) h->Add(a.data(), a.size() * 2);
    (void)changed;
  }
  dlssrig::g_rig.c = saved, dlssrig::g_rig.dev = savedDev;
  return diff;
}

struct Sizes {
  int w, h, ow, oh;
};
struct Outcome {
  bool ok = false;
  uint64_t diff = 0, frames = 0;
  double us[2][4] = {};  // per variant: age, lists, tone, blend (us per frame, all views)
  double blendList = 0, toneList = 0;  // the shipped lists' groups against all tiles (mean over the measured frames)
  uint32_t maxList = 0, argsBad = 0;   // the largest list seen; indirect arguments not ListArgs of their count
  uint64_t hash = 0;
};
inline Outcome RunScene(Gpu& g, const std::vector<Sizes>& sizes, const SceneOpt& o, int frames, int warm, bool time, bool compare,
                        int listEvery = 8) {
  Outcome r;
  Shaders sh;
  std::vector<View> views(sizes.size());
  Stamps stamps[4];
  bool ok = sh.Make(g.dev);
  for (size_t i = 0; i < sizes.size() && ok; ++i) ok = views[i].Make(g.dev, sizes[i].w, sizes[i].h, sizes[i].ow, sizes[i].oh);
  for (Stamps& s : stamps) ok = ok && (!time || s.Make(g.dev));
  if (!ok) {
    for (View& v : views) v.Free();
    for (Stamps& s : stamps) s.Free();
    sh.Free();
    return r;
  }
  dlssgold::Hash h;
  double sum[2][4] = {};
  int n = 0, usedN = 0;
  double blendSum = 0, toneSum = 0;
  for (int t = 0; t < warm + frames; ++t) {
    const bool measure = t >= warm;
    Stamps* st = time && measure ? &stamps[t & 3] : nullptr;
    if (st) g.c->Begin(st->dj);
    Frame(g, sh, views, t, o, st, t & 1);
    if (st) g.c->End(st->dj);
    if (measure && compare) {
      r.diff += CompareOutputs(g, views, &h, nullptr);
      ++r.frames;
    }
    if (measure && (t % listEvery) == 0) {
      double b = 0, tn = 0;
      ListFractions(g, views, &b, &tn, &r.maxList, &r.argsBad);
      blendSum += b, toneSum += tn, ++usedN;
    }
    // Read the stamps of 3 frames ago (a ring of 4: never stalls on the frame just sent).
    if (time && t >= warm + 3) {
      Stamps& s = stamps[(t - 3) & 3];
      D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
      while (g.c->GetData(s.dj, &dj, sizeof(dj), 0) == S_FALSE) YieldProcessor();
      UINT64 v[2][5] = {};
      for (int a = 0; a < 2; ++a)
        for (int b = 0; b < 5; ++b)
          while (g.c->GetData(s.ts[a][b], &v[a][b], sizeof(UINT64), 0) == S_FALSE) YieldProcessor();
      if (!dj.Disjoint && dj.Frequency) {
        for (int a = 0; a < 2; ++a)
          for (int b = 0; b < 4; ++b) sum[a][b] += static_cast<double>(v[a][b + 1] - v[a][b]) * 1e6 / static_cast<double>(dj.Frequency);
        ++n;
      }
    }
  }
  if (n)
    for (int a = 0; a < 2; ++a)
      for (int b = 0; b < 4; ++b) r.us[a][b] = sum[a][b] / n;
  r.blendList = usedN ? blendSum / usedN : 0, r.toneList = usedN ? toneSum / usedN : 0;
  r.hash = h.h;
  r.ok = true;
  for (View& v : views) v.Free();
  for (Stamps& s : stamps) s.Free();
  sh.Free();
  return r;
}

struct Case {
  const char* name;
  SceneOpt o;
};
inline std::vector<Case> Cases() {
  std::vector<Case> cs;
  SceneOpt turn;  // head turn, struts and lights, the shipped mask config
  cs.push_back({"turn", turn});
  SceneOpt still = turn;
  still.pan = 0.f, still.strutPan = 0.f;  // still head: nothing uncovered, only the lights' tiles
  cs.push_back({"still", still});
  SceneOpt fast = turn;
  fast.pan = 9.f, fast.strutPan = 3.f;  // a fast turn (6 px of parallax)
  cs.push_back({"fastturn", fast});
  SceneOpt noMask = turn;
  noMask.emitterAges = false;  // no emitter mask: the clamp may act everywhere (every tile listed: the worst case)
  cs.push_back({"nomask", noMask});
  SceneOpt noClamp = turn;
  noClamp.lightRatio = 0.f;  // EdgeRepairLights 0: only the uncovered strips
  cs.push_back({"noclamp", noClamp});
  SceneOpt open = turn;
  open.noStruts = true, open.lights = false;  // no cockpit, no lights: nothing to repair
  cs.push_back({"empty", open});
  return cs;
}

// In the suite: WARP, small views (a periphery-like 160x152 -> 276x262 and a focus-like 200x192 -> 344x330), every case,
// every frame compared.
inline void Run() {
  printf("-- DLSS repair cost: the tile lists are exact (shipped vs one group per tile, WARP) --\n");
  if (!dlssrig::OpenWarp()) {
    QvSkip("DLSS repair cost: no WARP device\n");
    return;
  }
  if (!drep::Compile() || drep::g_toneInBlob.empty() || drep::g_blendToneInBlob.empty()) {
    Check(false, "DLSS repair cost: the repair shaders compile");
    dlssrig::CloseWarp();
    return;
  }
  Gpu g{dlssrig::g_rig.dev, dlssrig::g_rig.c};
  const std::vector<Sizes> sizes = {{160, 152, 276, 262}, {200, 192, 344, 330}};
  for (const Case& k : Cases()) {
    const Outcome r = RunScene(g, sizes, k.o, 12, 4, false, true);
    printf("  %-9s %llu frames compared, %llu differing half values; listed tiles: blend %.1f %%, tone %.1f %%\n", k.name,
           static_cast<unsigned long long>(r.frames), static_cast<unsigned long long>(r.diff), 100.0 * r.blendList, 100.0 * r.toneList);
    Check(r.ok && r.frames == 12 && r.diff == 0, (std::string("DLSS repair cost: ") + k.name + ": the tile lists leave the output bit for bit").c_str());
    Check(r.argsBad == 0, (std::string("DLSS repair cost: ") + k.name + ": the indirect arguments are ListArgs of the counts").c_str());
  }
  // Monitor outputs (REVIEW_R1 #1): 3840x2160 (129600 tiles) and 3440x1440 (77400), both over D3D11's 65535 groups a
  // dimension. The lists go through the 2D grid (kListArgsShader; every tile: argsAll), still the reference's bytes.
  const std::vector<Sizes> big = {{2560, 1440, 3840, 2160}, {2293, 960, 3440, 1440}};
  uint32_t bigMax = 0;
  for (const Case& k : Cases()) {
    if (strcmp(k.name, "turn") != 0 && strcmp(k.name, "nomask") != 0 && strcmp(k.name, "fastturn") != 0) continue;
    const Outcome r = RunScene(g, big, k.o, 3, 2, false, true, 1);
    if (strcmp(k.name, "nomask") != 0) bigMax = std::max(bigMax, r.maxList);  // (nomask: every tile, argsAll)
    printf("  monitor %-9s %llu frames compared, %llu differing half values; largest list %u tiles; listed: blend %.1f %%, tone %.1f %%\n",
           k.name, static_cast<unsigned long long>(r.frames), static_cast<unsigned long long>(r.diff), r.maxList, 100.0 * r.blendList,
           100.0 * r.toneList);
    Check(r.ok && r.frames == 3 && r.diff == 0,
          (std::string("DLSS repair cost: monitor outputs (3840x2160, 3440x1440), ") + k.name + ": the tile lists leave the output bit for bit").c_str());
    Check(r.argsBad == 0, (std::string("DLSS repair cost: monitor outputs, ") + k.name +
                           ": the indirect arguments are ListArgs of the counts (each dimension <= 65535)").c_str());
  }
  Check(bigMax > drep::kListRow, "DLSS repair cost: a monitor output's counted list holds more than 65535 tiles (kListArgsShader is exercised)");
  {  // ListArgs itself
    uint32_t a[3];
    drep::ListArgs(0, a);
    bool ok = a[0] == 0 && a[1] == 0;
    drep::ListArgs(65535, a);
    ok = ok && a[0] == 65535 && a[1] == 1;
    drep::ListArgs(65536, a);
    ok = ok && a[0] == 65535 && a[1] == 2;
    drep::ListArgs(129600, a);
    ok = ok && a[0] == 65535 && a[1] == 2 && static_cast<uint64_t>(a[0]) * a[1] >= 129600;
    Check(ok, "DLSS repair cost: ListArgs keeps each dimension within 65535 and covers the list");
  }
  dlssrig::CloseWarp();
}

// QV_DLSS_REPAIR_PERF=1: the GPU at the flown sizes.
inline void Perf() {
  printf("-- DLSS repair cost on the GPU (4 views: 2x 624x616 -> 1076x1060, 2x 1132x1120 -> 1952x1928) --\n");
  Gpu g;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g.dev, nullptr, &g.c))) {
    QvSkip("DLSS repair cost: no hardware device\n");
    return;
  }
  if (!drep::Compile() || drep::g_toneInBlob.empty()) {
    Check(false, "DLSS repair cost: the repair shaders compile");
    Rel(g.c), Rel(g.dev);
    return;
  }
  const std::vector<Sizes> sizes = {{624, 616, 1076, 1060}, {624, 616, 1076, 1060}, {1132, 1120, 1952, 1928}, {1132, 1120, 1952, 1928}};
  const int frames = getenv("QV_DLSS_REPAIR_PERF_FRAMES") ? atoi(getenv("QV_DLSS_REPAIR_PERF_FRAMES")) : 400;
  for (const Case& k : Cases()) {
    const Outcome eq = RunScene(g, sizes, k.o, 24, 8, false, true);
    const Outcome r = RunScene(g, sizes, k.o, frames, 16, true, false);
    const double s0 = r.us[0][0] + r.us[0][1] + r.us[0][2] + r.us[0][3], s1 = r.us[1][0] + r.us[1][1] + r.us[1][2] + r.us[1][3];
    printf("  %-9s us/frame  shipped: age %6.1f lists %5.1f tone %6.1f blend %6.1f = %6.1f | reference: age %6.1f tone %6.1f blend %6.1f"
           " = %6.1f | saved %6.1f (tone+blend %6.1f -> %6.1f) | listed: blend %5.1f %%, tone %5.1f %% | %llu frames compared, %llu "
           "differing, output hash %016llx\n",
           k.name, r.us[0][0], r.us[0][1], r.us[0][2], r.us[0][3], s0, r.us[1][0], r.us[1][2], r.us[1][3], s1, s1 - s0,
           r.us[1][2] + r.us[1][3], r.us[0][1] + r.us[0][2] + r.us[0][3], 100.0 * r.blendList, 100.0 * r.toneList,
           static_cast<unsigned long long>(eq.frames), static_cast<unsigned long long>(eq.diff), static_cast<unsigned long long>(eq.hash));
    Check(eq.ok && r.ok && eq.diff == 0, (std::string("DLSS repair cost (GPU): ") + k.name + ": shipped = reference, bit for bit").c_str());
  }
  Rel(g.c), Rel(g.dev);
}

}  // namespace dlssperf
