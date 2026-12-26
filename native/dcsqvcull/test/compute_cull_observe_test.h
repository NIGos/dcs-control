// The compute cull's observer (compute_cull_observe.h, [D3D] ComputeCull). Pure: the surface's constants, the pool (notices,
// two frames, cap, eviction), the line's numbers. On WARP: whole quad-view frames through the pass observer with the
// same image as without it, every entry of the context table given back, what each draw is counted as (known, moved,
// next surface, small, mutable indices), other levers' hooks in the entries, a foreign one, a command list inside the
// pass, a destroyed buffer, a rewritten vertex buffer. QV_CCULL_ONLY=1: only these.
#pragma once

namespace cculltest {
using namespace ccull;

void SetMats(uint8_t* cb, float nx, float wx) {
  float f[44] = {};
  for (int r = 0; r < 3; ++r) f[4 + r * 5] = 1, f[28 + r * 5] = 1;
  f[7] = nx, f[11] = 2, f[15] = 3;      // rows 1-3, the next surface's offset
  f[31] = wx, f[35] = 0.1f, f[39] = 0;  // rows 7-9, the world's
  f[0] = 5, f[43] = 1;                  // row 10
  memcpy(cb, f, 176);
}
const void* Ptr(uintptr_t v) { return reinterpret_cast<const void*>(v); }

void Pure() {
  uint8_t cb[176];
  SetMats(cb, 1, 2);
  Mats m;
  Check(TakeMats(cb, m) && m.f[0] == 1 && m.f[1] == 2 && m.f[2] == 3 && m.f[3] == 2 && m.f[4] == 0.1f && m.f[5] == 0, "ccull: the two translations are read from b0");
  // every one of the 24 numbers alone: rotated, scaled, not finite
  int refused = 0, looked = 0;
  for (int at : {4, 28})
    for (int i = 0; i < 12; ++i)
      for (float x : {1e-7f, std::numeric_limits<float>::quiet_NaN(), -std::numeric_limits<float>::infinity()}) {
        if (i % 4 == 3 && x == 1e-7f) continue;  // an offset may have any finite value
        uint8_t b2[176];
        memcpy(b2, cb, 176);
        const float y = i % 5 == 0 && x == 1e-7f ? 1 + 1.2e-7f : x;
        memcpy(b2 + (at + i) * 4, &y, 4);
        Mats z;
        ++looked, refused += !TakeMats(b2, z);
      }
  for (int i : {24, 40, 41, 42, 43}) {  // the vertex offset, the last row
    uint8_t b2[176];
    memcpy(b2, cb, 176);
    const float y = i == 43 ? 1 + 1.2e-7f : 1e-7f;
    memcpy(b2 + i * 4, &y, 4);
    Mats z;
    Check(!TakeMats(b2, z), "ccull: a vertex offset or another last row is not the surface's");
  }
  Check(looked == 66 && refused == 66, "ccull: a rotated, scaled or non-finite matrix is not the surface's, whichever number it is");

  // the pool: an entry per patch, shared objects, notices by generation
  Pool p;
  const Key a{Ptr(16), Ptr(32), Ptr(48)}, b{Ptr(64), Ptr(32), Ptr(80)};
  p.Noticed(a.ib, 1), p.Noticed(a.t0, 2), p.Noticed(a.t1, 3), p.Noticed(b.ib, 4), p.Noticed(b.t1, 5);
  const uint32_t ia = p.Add(a, 2000, m, 1), ib = p.Add(b, 3000, m, 1);
  Check(p.Find(a) == static_cast<int>(ia) && p.Find(b) == static_cast<int>(ib) && !p.NeedsNotice(a.t0) && p.NeedsNotice(Ptr(99)),
        "ccull: patches found by index buffer and both views");
  std::vector<Row> none;
  size_t cur = 0;
  Check(Judge(p, ia, m, 0, 1, none, cur) == kNew, "ccull: a patch's first frame: new");
  p.Fill(1, kCapBytes);
  Check(p.e[ia].state == Entry::kWaiting, "ccull: no boxes after one frame");
  Judge(p, ia, m, 0, 2, none, cur);
  p.Fill(2, kCapBytes);
  Check(p.e[ia].state == Entry::kReady && p.bytes == PoolBytes(2000) && PoolBytes(2000) == 2000 * 8 + 8 * 240,
        "ccull: boxes after two frames, the memory counted");
  Check(Judge(p, ia, m, 0, 3, none, cur) == kOk, "ccull: drawn in this view in the last frame, same constants: could change");
  Mats moved = m;
  moved.f[3] += 1;
  Check(Judge(p, ia, moved, 0, 4, none, cur) == kMoved && Judge(p, ia, moved, 1, 4, none, cur) == kOk,
        "ccull: new constants: lost in the first eye, known in the second");
  Check(Judge(p, ia, moved, 0, 9, none, cur) == kUnexpected, "ccull: back after frames away: not expected");
  Mats next = moved;
  next.f[0] += 1;
  Check(Judge(p, ia, next, 0, 10, none, cur) == kNext && p.bytes == 0 && p.e[ia].state == Entry::kWaiting,
        "ccull: another offset to the next surface: the boxes go");
  p.Died(a.t0, 77);
  Check(p.live == 2, "ccull: a notice of another generation changes nothing");
  p.Died(a.t0, 2);
  Check(p.live == 0 && p.Find(a) < 0 && p.Find(b) < 0 && p.died == 2 && p.NeedsNotice(a.t0) && !p.NeedsNotice(a.ib),
        "ccull: a destroyed shared buffer takes every patch that used it");

  // the cap: refused, then room again after eviction
  Pool c;
  for (uintptr_t i = 1; i <= 3; ++i) {
    const Key k{Ptr(i * 1000), Ptr(i * 1000 + 8), Ptr(i * 1000 + 16)};
    for (const void* o : {k.ib, k.t0, k.t1}) c.Noticed(o, 1);
    const uint32_t e = c.Add(k, 10000, m, 1);
    Judge(c, e, m, 0, 1, none, cur), Judge(c, e, m, 0, 2, none, cur);
  }
  const uint64_t cap = PoolBytes(10000) * 2 + 100;
  c.Fill(2, cap);
  Check(c.filled == 2 && c.refused == 1 && c.bytes <= cap, "ccull: over the cap a patch is refused, the pool stays under it");
  Check(Judge(c, 2, m, 0, 3, none, cur) == kCap, "ccull: a refused patch is counted as such");
  c.Evict(3 + kEvictFrames);
  Check(c.evicted == 2 && c.bytes == 0 && c.live == 1, "ccull: patches not drawn for long leave the pool");
  // the fill budget: 1 M triangles a frame
  Pool f;
  for (uintptr_t i = 1; i <= 3; ++i) {
    const Key k{Ptr(i * 1000), Ptr(i * 1000 + 8), Ptr(i * 1000 + 16)};
    for (const void* o : {k.ib, k.t0, k.t1}) f.Noticed(o, 1);
    const uint32_t e = f.Add(k, 600000, m, 1);
    Judge(f, e, m, 0, 1, none, cur), Judge(f, e, m, 0, 2, none, cur);
  }
  f.Fill(2, kCapBytes);
  const uint64_t f1 = f.filled;
  f.Fill(3, kCapBytes), f.Fill(4, kCapBytes);
  Check(f1 == 1 && f.filled == 3, "ccull: the fill budget spreads the work over frames");

  Acc x, y;
  x.qvFrames = y.qvFrames = 10, x.timedHeavy = 1, y.timedHeavy = 1, x.ticksHeavy = 100, y.ticksHeavy = 300;
  x.v[0].deepTris = 100, x.v[0].deepOk = 90, y.v[1].deepTris = 100, y.v[1].deepOk = 70;
  x.v[0].windows = y.v[0].windows = 1, x.maxBytes = 5, y.maxBytes = 3, y.live = 7;
  Merge(x, y);
  Check(Coverage(x) == 80 && CostMs(x, true, 1e6) == 0.2 && x.qvFrames == 20 && x.maxBytes == 5 && x.live == 7 && x.v[0].windows == 2,
        "ccull: windows add up: coverage by triangles, cost per heavy frame");
  Check(Coverage(Acc{}) == -1 && CostMs(Acc{}, true, 1e6) == -1, "ccull: nothing measured reads -1, not 0");
  const auto lines = Format(x, "total", 10, 1e6);
  Check(lines.size() == 4 && lines[3].find("compute cull total state: reads=0 moved=0 topology=0 ") == 0 && lines[0].find("compute cull total: v=1 ") == 0 && lines[0].find(" cost_heavy_ms=0.2000 ") != std::string::npos &&
            lines[0].find(" coverage_pct=80.00 ") != std::string::npos && lines[1].find("compute cull total view: view=0 ") == 0 &&
            lines[2].find("compute cull total pool: ") == 0,
        "ccull: the lines the reader reads");
}

// The clock's own cost, taken off every timed piece (ccull::TimerFloorTicks, the mean of the pairs).
int g_floorBatch = 0, g_floorBad = 0;  // batches asked; how many of the first are impossible
void Floor() {
  // As read on this PC (RTX 5090 PC, 2026-12-16): steps of 46-47 ticks, a quarter of the pairs inside one step.
  const auto real = [](std::vector<uint64_t>& v) {
    for (size_t i = 0; i < v.size(); ++i) v[i] = i % 100 < 27 ? 1 : i % 100 < 54 ? 46 : i % 100 < 99 ? 47 : 94;
  };
  std::vector<uint64_t> v(kFloorPairs);
  real(v);
  const double m = FloorOf(v);
  Check(m > 34 && m < 36, "timer floor: the mean of a stepping clock, not its smallest pair (1) and not its middle one (46)");
  real(v), v[3] = v[700] = 36000, v[5] = 2000000;
  Check(std::fabs(FloorOf(v) - m) < 0.5, "timer floor: interrupted pairs do not move it");
  for (uint64_t& x : v) x = 40;
  v[0] = 1;
  Check(std::fabs(FloorOf(v) - 40) < 0.1, "timer floor: nor does one freak pair");
  for (uint64_t bad : {0, 1, 5, 5000}) {
    for (uint64_t& x : v) x = bad;
    Check(FloorOf(v) == 0, "timer floor: an impossible reading is refused");
  }
  const auto was = g_floorPairs;
  g_floorPairs = [](std::vector<uint64_t>& b) {
    const bool bad = g_floorBatch++ < g_floorBad;
    for (uint64_t& x : b) x = bad ? 1 : 35;
  };
  g_floorBatch = 0, g_floorBad = 7;
  Check(TimerFloorTicks() == 35 && g_floorBatch == 12, "timer floor: impossible batches are repeated");
  g_floorBatch = 0, g_floorBad = 1 << 30;
  Check(TimerFloorTicks() == 0 && g_floorBatch == 25, "timer floor: it gives up and says so");
  Check(ccull::Install(nullptr, false) == kNoFloor && !ccull::g_on.load() && !ccull::g_dev, "ccull: no floor, no observer");
  g_floorPairs = was;
  const double a = TimerFloorTicks(), b = TimerFloorTicks();
  printf("     timer floor here: %.1f, %.1f ticks\n", a, b);
  Check(a >= kFloorMin && a <= kFloorMax && b >= a / 2 && b <= a * 2, "timer floor: possible on this PC, and twice the same");
}

// Each state alone, against the one the cull is made for.
void PureState() {
  int dummy = 0;
  PipeState good;
  good.topo = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, good.b10 = &dummy, good.b11 = &dummy, good.samples = 1;
  good.w = 624, good.h = 616, good.vp[2] = 624, good.vp[3] = 616;
  Check(StateBits(good, nullptr) == 0 && StateBits(good, &good) == 0, "ccull state: the state the cull is made for");
  const auto alone = [&](int bit, auto&& set, const char* what) {
    PipeState s = good;
    set(s);
    Check(StateBits(s, &good) == 1u << bit && !(s == good), what);
  };
  alone(kSTopology, [](PipeState& s) { s.topo = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP; }, "ccull state: another topology is refused");
  alone(kSHull, [&](PipeState& s) { s.hs = &dummy; }, "ccull state: a hull shader is refused");
  alone(kSDomain, [&](PipeState& s) { s.ds = &dummy; }, "ccull state: a domain shader is refused");
  alone(kSGeometry, [&](PipeState& s) { s.gs = &dummy; }, "ccull state: a geometry shader is refused");
  alone(kSFill, [](PipeState& s) { s.fill = D3D11_FILL_WIREFRAME; }, "ccull state: wireframe is refused");
  alone(kSConservative, [](PipeState& s) { s.conservative = 1; }, "ccull state: conservative raster is refused");
  alone(kSSamples, [](PipeState& s) { s.samples = 4; }, "ccull state: more than one sample is refused");
  alone(kSSamples, [](PipeState& s) { s.forced = 4; }, "ccull state: a forced sample count is refused");
  alone(kSViewport, [](PipeState& s) { s.vp[0] = 1; }, "ccull state: a viewport off the corner is refused");
  alone(kSViewport, [](PipeState& s) { s.vp[3] = 600; }, "ccull state: a viewport smaller than the target is refused");
  alone(kSFrame, [](PipeState& s) { s.b10 = nullptr; }, "ccull state: no camera constants: refused");
  alone(kSFrame, [](PipeState& s) { s.ranged = true; }, "ccull state: camera constants bound from an offset are refused");
  int other = 0;
  alone(kSFrame, [&](PipeState& s) { s.b11 = &other; }, "ccull state: another camera than at the run's first draw is refused");
}

const char kVs[] = R"(
struct V { float3 p; float3 n; float3 u; };
StructuredBuffer<V> a : register(t0); StructuredBuffer<V> b : register(t1);
cbuffer C : register(b0) { float4 r[11]; };
float4 main(uint i : SV_VertexID, out float3 col : C) : SV_Position {
  V v = a[i]; col = v.n + b[i].n * 0.25;
  return float4(v.p.xy + float2(r[7].w, r[8].w), 0.5, 1); })";
const char kVsOther[] = "float4 main(uint i : SV_VertexID, out float3 col : C) : SV_Position { col = 0.5; return float4(i & 1 ? 0.9 : 0.8, i & 2 ? 0.9 : 0.8, 0.1, 1); }";
const char kHs[] = R"(
struct O { float4 p : SV_Position; float3 c : C; }; struct K { float e[3] : SV_TessFactor; float i : SV_InsideTessFactor; };
K kc(InputPatch<O, 3> q) { K k; k.e[0] = k.e[1] = k.e[2] = k.i = 1; return k; }
[domain("tri")][partitioning("integer")][outputtopology("triangle_cw")][outputcontrolpoints(3)][patchconstantfunc("kc")]
O main(InputPatch<O, 3> q, uint i : SV_OutputControlPointID) { return q[i]; })";
const char kDs[] = R"(
struct O { float4 p : SV_Position; float3 c : C; }; struct K { float e[3] : SV_TessFactor; float i : SV_InsideTessFactor; };
[domain("tri")] O main(K k, float3 b : SV_DomainLocation, const OutputPatch<O, 3> q) {
  O o; o.p = q[0].p * b.x + q[1].p * b.y + q[2].p * b.z; o.c = q[0].c; return o; })";
const char kGs[] = R"(
struct O { float4 p : SV_Position; float3 c : C; };
[maxvertexcount(3)] void main(triangle O q[3], inout TriangleStream<O> s) { for (int i = 0; i < 3; ++i) s.Append(q[i]); })";
const char kPs[] = "float4 main(float4 p : SV_Position, float3 c : C) : SV_Target { return float4(frac(c), 1); }";

struct Patch {
  ID3D11Buffer *ib = nullptr, *vb[2] = {};
  Srv* srv[2] = {};
  uint32_t n = 0;
  float nx = 1, wx = 0;
  void Drop() {
    for (IUnknown* p : std::initializer_list<IUnknown*>{ib, srv[0], srv[1], vb[0], vb[1]})
      if (p) p->Release();
    *this = Patch{};
  }
};
int g_foreignDraws = 0;
void STDMETHODCALLTYPE Foreign(Ctx* c, UINT n, UINT s, INT b);
DrawFn g_foreignOrig = nullptr;
void STDMETHODCALLTYPE Foreign(Ctx* c, UINT n, UINT s, INT b) { ++g_foreignDraws, g_foreignOrig(c, n, s, b); }

// On a failed check: the lines, to read what was counted.
void See(bool ok, const Acc& a, const char* what) {
  Check(ok, what);
  if (!ok)
    for (const std::string& l : Format(a, "test", 1, 1e9)) printf("  %s\n", l.c_str());
}

struct Rig {
  ID3D11Device* d = nullptr;
  Ctx* c = nullptr;
  ID3D11DeviceContext1* c1 = nullptr;
  ID3D11VertexShader *vs = nullptr, *vs2 = nullptr, *other = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11Buffer *cb = nullptr, *cb2 = nullptr, *model = nullptr, *plain = nullptr;
  ID3D11RasterizerState *rs = nullptr, *wire = nullptr, *cons = nullptr;
  ID3D11HullShader* hs = nullptr;
  ID3D11DomainShader* ds5 = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11Buffer *frame[2] = {}, *frame2 = nullptr, *dyn = nullptr;  // b10, b11; a mappable b11
  int fault = -1;        // a StateBit: the whole surface is drawn with it
  int mid = -1;          // from this patch on, with no other draw between: 100 wireframe, 101 new camera constants
  UINT samples = 1;
  ID3D11Texture2D *rt[4] = {}, *ds[4] = {}, *st = nullptr;
  ID3D11RenderTargetView* rtv[4] = {};
  ID3D11DepthStencilView* dsv[4] = {};
  std::vector<Patch> patches;
  bool hw = false;       // the PC's GPU (Perf)
  int flushAt = -1;      // a Flush before this patch: d3d11 rewrites its entries
  int flushAgain = -1;   // and before this one
  int cl = 0;            // command lists between the surface and the rest of the pass
  // DCS's frame as flown on 2026-12-15: the cockpit's own execution first; then the world's, where the recorder's lists
  // and / or model draws (b0 of 304 bytes) come before the surface; a second surface shader with a b0 buffer of its own
  // breaks the main one's run once, and draws small patches behind it.
  bool dcs = false;
  int leadLists = 0, lead = 0;
  bool eshdArm = false;  // the billboard spread's setter hooks around the pass
  bool usArm = false;    // fixation depth's upload hook around the pass
  UploadCapture* capture = nullptr;  // the empty items' upload capture, in at the pass begin and left in
  uint64_t uploads = 0;  // of constants, by the draws
  int tail = 6;          // other draws after the surface
  std::vector<Patch> smalls;  // drawn behind patches[i] in the main run, with its shader and b0 (DCS: half of its draws are small)
  int smallMid = -1;     // 110: wireframe set right before smalls[3], no other draw between
  bool tableClean = true;

  Patch Make(uint32_t tris, uint32_t seed, D3D11_USAGE ibUsage = D3D11_USAGE_IMMUTABLE) {
    Patch p;
    p.n = tris * 3;
    std::vector<float> v(64 * 9);
    std::vector<uint32_t> ix(p.n);
    uint32_t x = seed * 7919 + 1;
    const auto rnd = [&] { return x ^= x << 13, x ^= x >> 17, x ^= x << 5, x; };
    for (float& f : v) f = (rnd() % 2000) / 1000.0f - 1;
    for (uint32_t& i : ix) i = rnd() % 64;
    for (int k = 0; k < 2; ++k) {
      D3D11_BUFFER_DESC bd{64 * 36, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 36};
      D3D11_SUBRESOURCE_DATA sd{v.data()};
      d->CreateBuffer(&bd, &sd, &p.vb[k]);
      if (p.vb[k]) d->CreateShaderResourceView(p.vb[k], nullptr, &p.srv[k]);
    }
    D3D11_BUFFER_DESC bd{p.n * 4, ibUsage, D3D11_BIND_INDEX_BUFFER};
    D3D11_SUBRESOURCE_DATA sd{ix.data()};
    d->CreateBuffer(&bd, &sd, &p.ib);
    return p;
  }
  bool Init() {
    const D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};  // conservative raster needs more than 11_0
    if (FAILED(D3D11CreateDevice(nullptr, hw ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr, 0, fl, 4, D3D11_SDK_VERSION, &d, nullptr, &c)) ||
        !chainfast::LoadCompiler())
      return false;
    const auto comp = [&](const char* s, const char* prof) {
      ID3DBlob* b = nullptr;
      chainfast::g_compile(s, strlen(s), "ccull", nullptr, nullptr, "main", prof, 0, 0, &b, nullptr);
      return b;
    };
    ID3DBlob *a = comp(kVs, "vs_5_0"), *o = comp(kVsOther, "vs_5_0"), *p = comp(kPs, "ps_5_0");
    if (!a || !o || !p) return false;
    d->CreateVertexShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &vs);
    d->CreateVertexShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &vs2);
    d->CreateVertexShader(o->GetBufferPointer(), o->GetBufferSize(), nullptr, &other);
    d->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &ps);
    a->Release(), o->Release(), p->Release();
    D3D11_BUFFER_DESC bd{176, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    d->CreateBuffer(&bd, nullptr, &cb);
    d->CreateBuffer(&bd, nullptr, &cb2);
    bd.ByteWidth = 304;
    d->CreateBuffer(&bd, nullptr, &model);
    const uint16_t tri[4] = {0, 1, 2, 0};
    D3D11_BUFFER_DESC pd{8, D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER};
    D3D11_SUBRESOURCE_DATA psd{tri};
    d->CreateBuffer(&pd, &psd, &plain);
    D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID, D3D11_CULL_NONE};
    d->CreateRasterizerState(&rd, &rs);
    rd.FillMode = D3D11_FILL_WIREFRAME;
    d->CreateRasterizerState(&rd, &wire);
    ID3D11Device3* d3 = nullptr;
    if (SUCCEEDED(d->QueryInterface(__uuidof(ID3D11Device3), reinterpret_cast<void**>(&d3)))) {
      D3D11_RASTERIZER_DESC2 r2{D3D11_FILL_SOLID, D3D11_CULL_NONE};
      r2.ConservativeRaster = D3D11_CONSERVATIVE_RASTERIZATION_MODE_ON;
      ID3D11RasterizerState2* c2 = nullptr;
      d3->CreateRasterizerState2(&r2, &c2);
      cons = c2;
      d3->Release();
    }
    ID3DBlob *hb = comp(kHs, "hs_5_0"), *db = comp(kDs, "ds_5_0"), *gb = comp(kGs, "gs_5_0");
    if (!hb || !db || !gb) return false;
    d->CreateHullShader(hb->GetBufferPointer(), hb->GetBufferSize(), nullptr, &hs);
    d->CreateDomainShader(db->GetBufferPointer(), db->GetBufferSize(), nullptr, &ds5);
    d->CreateGeometryShader(gb->GetBufferPointer(), gb->GetBufferSize(), nullptr, &gs);
    hb->Release(), db->Release(), gb->Release();
    bd.ByteWidth = 1280;
    for (ID3D11Buffer** x : {&frame[0], &frame[1], &frame2}) d->CreateBuffer(&bd, nullptr, x);
    bd.Usage = D3D11_USAGE_DYNAMIC, bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    d->CreateBuffer(&bd, nullptr, &dyn);
    c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1));
    if (!Targets()) return false;
    D3D11_TEXTURE2D_DESC td{32, 32, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
    d->CreateTexture2D(&td, nullptr, &st);
    for (uint32_t i = 0; i < 6; ++i) patches.push_back(Make(1200, i + 1)), patches.back().wx = i * 0.05f;
    patches.push_back(Make(100, 9));  // a small one
    return vs && vs2 && other && ps && cb && cb2 && model && plain && rs && wire && hs && ds5 && gs && frame[0] && frame[1] && frame2 && dyn && c1 && st;
  }
  bool Targets() {
    for (int v = 0; v < 4; ++v) {
      for (IUnknown* p : std::initializer_list<IUnknown*>{rtv[v], dsv[v], rt[v], ds[v]})
        if (p) p->Release();
      rtv[v] = nullptr, dsv[v] = nullptr, rt[v] = ds[v] = nullptr;
      const UINT w = v < 2 ? 32 : 64;
      D3D11_TEXTURE2D_DESC td{w, 32, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {samples, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
      d->CreateTexture2D(&td, nullptr, &rt[v]);
      td.Format = DXGI_FORMAT_D32_FLOAT, td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
      d->CreateTexture2D(&td, nullptr, &ds[v]);
      if (!rt[v] || !ds[v]) return false;
      d->CreateRenderTargetView(rt[v], nullptr, &rtv[v]);
      d->CreateDepthStencilView(ds[v], nullptr, &dsv[v]);
    }
    return dsv[3] && rtv[3];
  }
  // DCS binds through the split filter's call sites, which put its hooks back first when d3d11 took them out.
  void SetB0(ID3D11Buffer* b) {
    if (sfilt::Live()) sfilt::Hooked(sfilt::g_live.load(), sfilt::kVSCB);
    c->VSSetConstantBuffers(0, 1, &b);
  }
  // ours: inside the scope in which the recorder says that its lists write tagged buffers only.
  void List(bool ours = true) {
    defrec::t_ownedWritesEcl += ours;
    Ctx* dc = nullptr;
    ID3D11CommandList* l = nullptr;
    d->CreateDeferredContext(0, &dc);
    dc->FinishCommandList(FALSE, &l);
    c->ExecuteCommandList(l, TRUE);  // the split filter's hook tells the listeners when it is in
    sfilt::NotifyEcl(c);             // and the recorder does
    defrec::t_ownedWritesEcl -= ours;
    l->Release(), dc->Release();
  }
  void Models(int n) {
    const uint8_t m[304] = {};
    c->VSSetShader(other, nullptr, 0);
    SetB0(model);
    c->IASetIndexBuffer(plain, DXGI_FORMAT_R16_UINT, 0);
    for (int i = 0; i < n; ++i) ++uploads, c->UpdateSubresource(model, 0, nullptr, m, 0, 0), c->DrawIndexed(3, 0, 0);
    c->VSSetShader(vs, nullptr, 0);
    SetB0(cb);
  }
  void DrawPatch(const Patch& p, ID3D11Buffer* b0 = nullptr) {
    uint8_t m[176];
    SetMats(m, p.nx, p.wx);
    ++uploads, c->UpdateSubresource(b0 ? b0 : cb, 0, nullptr, m, 0, 0);
    c->VSSetShaderResources(0, 2, p.srv);
    c->IASetIndexBuffer(p.ib, DXGI_FORMAT_R32_UINT, 0);
    c->DrawIndexed(p.n, 0, 0);
  }
  void View(int v) {
    const float clear[4] = {};
    c->ClearRenderTargetView(rtv[v], clear);
    c->ClearDepthStencilView(dsv[v], D3D11_CLEAR_DEPTH, 1, 0);
    c->OMSetRenderTargets(1, &rtv[v], dsv[v]);
    D3D11_VIEWPORT vp{0, 0, v < 2 ? 32.f : 64.f, 32, 0, 1};
    c->RSSetViewports(1, &vp);
    c->RSSetState(rs);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    SetB0(cb);
    c->PSSetShader(ps, nullptr, 0);
    c->VSSetConstantBuffers(10, 2, frame);
    switch (fault) {
      case kSTopology: c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); break;
      case kSHull:
      case kSDomain:
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST), c->HSSetShader(hs, nullptr, 0), c->DSSetShader(ds5, nullptr, 0);
        break;
      case kSGeometry: c->GSSetShader(gs, nullptr, 0); break;
      case kSFill: c->RSSetState(wire); break;
      case kSConservative: c->RSSetState(cons); break;
      case kSViewport: vp.Height = 24, c->RSSetViewports(1, &vp); break;
      case 51: c->RSSetState(wire), sfilt::g_sh.rs = rs; break;                         // the filter's note is wrong
      case 52: c->VSSetConstantBuffers(11, 1, &dyn); break;
      default: break;  // samples: Targets; frame: mid
    }
    void* const plainSrv = (*reinterpret_cast<void***>(c))[DcsQv_ContextSlot(kSlotNames[kSrv])];
    void** vt = *reinterpret_cast<void***>(c);
    if (capture) capture->Arm();
    if (eshdArm) eshd::g_ctx = c, eshd::g_vt = vt, eshd::ArmRearmPoints();
    if (usArm) fixdepth::g_s.ctx = c, fixdepth::g_armTable = vt, fixdepth::UsSlots(), fixdepth::ArmUsEntries(vt);
    void* before[kSlots] = {};
    ccull::Settle();
    for (int k = 0; k < kSlots; ++k) before[k] = vt[DcsQv_ContextSlot(kSlotNames[k])];
    if (dcs) {
      if (auto o = gbpass::g_obs3.load()) o(nullptr, nullptr, true);
      Models(10);
      if (auto o = gbpass::g_obs3.load()) o(nullptr, nullptr, false);
    }
    if (auto o = gbpass::g_obs3.load()) o(nullptr, nullptr, true);
    for (int i = 0; i < leadLists; ++i) List();
    if (lead) Models(lead);
    c->VSSetShader(vs, nullptr, 0);
    for (size_t i = 0; i < patches.size(); ++i) {
      if (static_cast<int>(i) == flushAt || static_cast<int>(i) == flushAgain) c->Flush();
      if (mid == 100 && i == 4) c->RSSetState(wire);
      if (mid == 101 && i == 4) {
        const uint8_t z[1280] = {1};
        c->UpdateSubresource(frame[0], 0, nullptr, z, 0, 0);
      }
      if (mid == 102 && i == 4) c->VSSetConstantBuffers(11, 1, &frame2), c->DrawIndexed(0, 0, 0);
      if (i == 4 && (mid == 104 || mid == 105)) {  // the same buffers from an offset: only the range tells
        const UINT first = 16, num = 256;
        ID3D11Buffer* b = mid == 104 ? cb : frame[1];
        c1->VSSetConstantBuffers1(mid == 104 ? 0 : 11, 1, &b, &first, &num);
        if (mid == 105) c->DrawIndexed(0, 0, 0);
      }
      if (i == 4 && mid >= 106 && mid <= 108) List(mid != 106);  // DCS's own list; the recorder's; the recorder's, camera tagged
      if (i == 4 && mid == 109) d3ds::WriteTablePointer(&vt[DcsQv_ContextSlot(kSlotNames[kSrv])], plainSrv);  // the owner's hook gone
      if (dcs && i == 2) c->VSSetShader(vs2, nullptr, 0), SetB0(cb2);
      DrawPatch(patches[i], dcs && i == 2 ? cb2 : cb);
      if (dcs && i == 2) c->VSSetShader(vs, nullptr, 0), SetB0(cb);
      if (i < smalls.size()) {
        if (smallMid == 110 && i == 3) c->RSSetState(wire);
        DrawPatch(smalls[i]);
      }
    }
    if (dcs) {
      c->VSSetShader(vs2, nullptr, 0), SetB0(cb2);
      for (int i = 0; i < 12; ++i) DrawPatch(patches.back(), cb2);
      SetB0(cb);
    }
    for (int i = 0; i < cl; ++i) List();
    if (cl) DrawPatch(patches[0]);  // surface after the list(s)
    c->VSSetShader(other, nullptr, 0);
    c->IASetIndexBuffer(plain, DXGI_FORMAT_R16_UINT, 0);
    for (int i = 0; i < tail; ++i) c->DrawIndexed(3, 0, 0);
    if (auto o = gbpass::g_obs3.load()) o(nullptr, nullptr, false);
    c->HSSetShader(nullptr, nullptr, 0), c->DSSetShader(nullptr, nullptr, 0), c->GSSetShader(nullptr, nullptr, 0);
    // Nothing of ours is ever left; and the entries are the same as before, unless d3d11 (a list, a flush) or the test rewrote them.
    const bool rewritten = cl || leadLists || flushAt >= 0 || mid >= 106;
    for (int k = 0; k < kSlots; ++k) {
      void* const e = vt[DcsQv_ContextSlot(kSlotNames[k])];
      const bool ok = e != kHooks[k] && (rewritten || e == before[k]);
      if (!ok && tableClean) printf("  first entry not given back: %s, view %d, fault %d, mid %d, dcs %d, filter %d, ours %d\n", kSlotNames[k], v, fault, mid, dcs, sfilt::Live(), e == kHooks[k]);
      tableClean = tableClean && ok;
    }
    if (usArm) fixdepth::DisarmUsEntries(vt), fixdepth::g_armTable = nullptr, fixdepth::g_s.ctx = nullptr;
    if (eshdArm) eshd::DisarmRearmPoints(), eshd::g_ctx = nullptr, eshd::g_vt = nullptr;
  }
  std::vector<uint8_t> Frame() {
    perfgov::g_frames.fetch_add(1);
    for (int v = 0; v < 4; ++v) View(v);
    std::vector<uint8_t> out;
    for (int v = 0; v < 2; ++v) {
      c->CopyResource(st, rt[v]);
      D3D11_MAPPED_SUBRESOURCE m{};
      if (FAILED(c->Map(st, 0, D3D11_MAP_READ, 0, &m))) return {};
      for (int y = 0; y < 32; ++y) out.insert(out.end(), static_cast<uint8_t*>(m.pData) + y * m.RowPitch, static_cast<uint8_t*>(m.pData) + y * m.RowPitch + 128);
      c->Unmap(st, 0);
    }
    return out;
  }
  Acc Take() {  // what was counted since the last call (the render thread hands it over at its next frame)
    g_swapReq = true;
    Frame();
    g_swapReq = false, g_swapDone = false;
    return g_taken;
  }
  ~Rig() {
    for (Patch& p : patches) p.Drop();
    for (Patch& p : smalls) p.Drop();
    for (int v = 0; v < 4; ++v)
      for (IUnknown* p : std::initializer_list<IUnknown*>{rtv[v], dsv[v], rt[v], ds[v]})
        if (p) p->Release();
    for (IUnknown* p : std::initializer_list<IUnknown*>{vs, vs2, other, ps, cb, cb2, model, plain, rs, wire, cons, hs, ds5, gs, frame[0], frame[1], frame2, dyn, c1, st}) if (p) p->Release();
    if (c) c->ClearState(), c->Flush(), c->Release();
    if (d) d->Release();
  }
};

// The split filter's hooks in this context's table, as Attach leaves them in DCS (its call sites are DCS's: not here).
bool Filter(Ctx* c, bool on) {
  if (!on) {
    sfilt::g_live = nullptr;
    sfilt::UnhookTable();
    sfilt::g_ctx = nullptr;
    return true;
  }
  if (sfilt::g_ctx.load()) return false;
  for (int i = 0; i < sfilt::kHookCount; ++i) sfilt::g_slot[i] = DcsQv_ContextSlot(sfilt::kSlotNames[i]);  // as its Install
  ccull::Settle();
  sfilt::g_ctx = static_cast<sfilt::Ctx*>(c);  // the same object
  sfilt::g_active = sfilt::g_opMask.load();
  if (!sfilt::HookTable()) return sfilt::g_ctx = nullptr, false;
  sfilt::g_sh.ForgetAll();
  sfilt::g_live = sfilt::g_ctx.load();
  return true;
}

// The small-draw skip (2026-12-21) against the whole reading, on the same frames: DCS's order with the split filter (the skip
// needs its note of the vertex shader), small patches inside the main run. Everything the rule reads must be the same.
void SmallSkip(Rig& r) {
  for (uint32_t i = 0; i < 5; ++i) r.smalls.push_back(r.Make(144, 50 + i)), r.smalls.back().wx = 0.3f + i * 0.05f;
  if (!Filter(r.c, true)) {
    Check(false, "ccull small: the split filter hooks the test context");
    return;
  }
  const bool was = g_smallFast;
  Acc got[2];
  for (int fast = 0; fast < 2; ++fast) {
    g_smallFast = fast != 0;
    for (int i = 0; i < 80; ++i) r.Frame();  // a deep frame: the main shader is known
    r.Take();
    for (int i = 0; i < 128; ++i) r.Frame();  // two deep frames
    got[fast] = r.Take();
  }
  const Acc &a = got[0], &b = got[1];
  bool same = a.v[0].windows == b.v[0].windows && a.v[1].windows == b.v[1].windows && a.deepFrames == b.deepFrames &&
              a.v[0].surfTris == b.v[0].surfTris && a.v[1].surfTris == b.v[1].surfTris && a.heavyFrames == b.heavyFrames &&
              a.deepLost == b.deepLost && a.checks == b.checks &&
              Coverage(a) == Coverage(b) && MainCoverage(a) == MainCoverage(b) && MainShare(a) == MainShare(b) && a.stMoved == b.stMoved &&
              a.lost == b.lost && a.badB0 == b.badB0 && a.badSrv == b.badSrv && a.badIb == b.badIb && a.notView == b.notView;
  for (int v = 0; v < 2; ++v)
    for (int k : {int(kOk), int(kState), int(kNew), int(kMoved), int(kUnexpected), int(kShape)})
      same = same && a.v[v].n[k] == b.v[v].n[k] && a.v[v].tris[k] == b.v[v].tris[k];
  for (int k = 0; k < kStateBits; ++k) same = same && a.stBad[k] == b.stBad[k];
  See(same && a.v[0].n[kOk] == 6 * a.frames && !a.lost && !a.badB0 && !a.badSrv && !a.badIb, b,
      "ccull small: the skip counts what the whole reading counts (ok, state, coverage, main share, shadow, windows)");
  See(!a.v[0].fastMain && b.v[0].fastMain >= 5 * (b.frames - b.deepFrames) - b.checks && b.v[1].fastMain > 0 && !b.smallOdd && !b.smallMiss && b.checks && !b.badVs &&
          b.stReads <= a.stReads, b,
      "ccull small: on normal frames the small draws of the run are not looked up; deep frames find nothing the skip takes wrongly");
  // state moved right before a small draw of the run, no other draw between: the deep frames count it, with the skip as without
  for (int fast = 0; fast < 2; ++fast) {
    g_smallFast = fast != 0;
    for (int i = 0; i < 3; ++i) r.Frame();
    r.smallMid = 110;
    r.Take();
    for (int i = 0; i < 70; ++i) r.Frame();
    const Acc c = r.Take();
    r.smallMid = -1;
    See(c.stMoved > 0 && c.stBad[kSFill] > 0, c,
        fast ? "ccull small: a state change hidden behind a small draw of the run is counted (skip)"
             : "ccull small: a state change hidden behind a small draw of the run is counted (whole reading)");
  }
  // a small draw with the run's shader, b0 and index buffer whose views are not the surface's kind: the deep frames tell
  g_smallFast = true;
  {
    Patch& p = r.smalls[1];
    for (int k = 0; k < 2; ++k) {
      p.srv[k]->Release(), p.vb[k]->Release();
      std::vector<float> z(64 * 9, 0.25f);
      D3D11_BUFFER_DESC bd{64 * 36, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
      D3D11_SUBRESOURCE_DATA sd{z.data()};
      r.d->CreateBuffer(&bd, &sd, &p.vb[k]);
      D3D11_SHADER_RESOURCE_VIEW_DESC vd{DXGI_FORMAT_R32_FLOAT, D3D11_SRV_DIMENSION_BUFFER};
      vd.Buffer.NumElements = 64 * 9;
      r.d->CreateShaderResourceView(p.vb[k], &vd, &p.srv[k]);
    }
    for (int i = 0; i < 3; ++i) r.Frame();
    r.Take();
    for (int i = 0; i < 70; ++i) r.Frame();
    const Acc c = r.Take();
    See(p.srv[0] && p.srv[1] && c.smallOdd > 0 && !c.smallMiss, c, "ccull small: a small draw the skip takes as the run's that is not a surface draw is counted (small_odd)");
  }
  g_smallFast = was;
  Filter(r.c, false);
  for (Patch& p : r.smalls) p.Drop();
  r.smalls.clear();
  for (int i = 0; i < 3; ++i) r.Frame();
}

void Warp() {
  Rig r;
  if (!r.Init()) {
    QvSkip("ccull: WARP or the compiler not available: the observer on real frames\n");
    return;
  }
  const DWORD top = ptiming::g_topTid.load();
  ptiming::g_topTid = GetCurrentThreadId();
  const std::vector<uint8_t> stock = r.Frame();
  const std::string why = Install(r.d, false);
  Check(why.empty() && gbpass::g_obs3.load() == &OnPass, "ccull: installs on a device, as the pass's outermost observer");
  if (!why.empty()) printf("  %s\n", why.c_str());
  bool same = !stock.empty();
  for (int i = 0; i < 6; ++i) same = same && r.Frame() == stock;
  r.Take();
  for (int i = 0; i < 20; ++i) same = same && r.Frame() == stock;
  Acc a = r.Take();
  Check(same, "ccull: the image is the same with the observer");
  Check(r.tableClean, "ccull: every entry of the table is given back after the pass");
  See(a.v[0].windows >= 20 && a.v[0].windows == a.v[1].windows && a.v[0].n[kOk] == a.v[0].windows * 6 && a.v[0].n[kSmall] == a.v[0].windows &&
            a.v[0].surf == a.v[0].windows * 7 && a.v[1].n[kOk] == a.v[1].windows * 6 && a.notView + a.skipped == 2 * a.v[0].windows && a.skipped > a.notView, a,
        "ccull: both periphery views: six patches known, the small one apart, the focus views passed over");
  See(a.v[0].foreign == a.v[0].windows * kForeignClose && !a.lost && !a.taken && !a.stale && a.windows == 2 * a.v[0].windows + a.notView, a,
        "ccull: the window closes after four draws in a row that are not surface");
  See(a.checks >= a.v[0].windows / 64 && !a.badB0 && !a.badSrv && !a.badIb, a,
        "ccull: the shadow equals d3d11's state");
  See(a.live == 7 && a.bytes == 6 * PoolBytes(1200) && a.outBytes == 6 * 1200 * 12, a,
        "ccull: the pool's and the output's bytes");

  // one patch moves (both eyes), another gets a new next surface, a third has indices that can change
  r.patches[1].wx += 0.01f;
  r.Frame();
  a = r.Take();
  See(a.v[0].n[kMoved] == 1 && a.v[1].n[kMoved] == 0, a,
        "ccull: a moved patch is lost for one draw of the first eye");
  r.patches[2].nx += 1;
  for (int i = 0; i < 4; ++i) r.Frame();
  a = r.Take();
  See(a.v[0].n[kNext] == 1 && a.v[1].n[kNext] == 0 && a.v[0].n[kNew] >= 1 && a.v[0].n[kOk] + a.v[0].n[kNext] + a.v[0].n[kNew] == 6 * a.v[0].windows, a,
        "ccull: a new next surface costs the patch two frames");
  r.patches.push_back(r.Make(1200, 20, D3D11_USAGE_DEFAULT));
  r.Take();
  for (int i = 0; i < 4; ++i) r.Frame();
  a = r.Take();
  See(a.v[0].n[kShape] == a.v[0].windows && a.live == 7, a,
        "ccull: indices that can change are never taken");
  r.patches.back().Drop();
  r.patches.pop_back();

  // a buffer goes: its patch goes with it
  r.patches[3].Drop();
  r.patches[3] = r.Make(1300, 30);
  r.c->ClearState(), r.c->Flush();
  for (int i = 0; i < 5; ++i) r.Frame();
  a = r.Take();
  See(a.died == 1 && a.made == 1 && a.live == 7, a,
        "ccull: a destroyed patch leaves the pool, the new one enters it");

  // d3d11 rewrites its entries in the middle of the run: one upload is missed, so one draw is not trusted; no window is lost
  r.flushAt = 3;
  r.Take();
  for (int i = 0; i < 8; ++i) r.Frame();
  a = r.Take();
  r.flushAt = -1;
  See(!a.lost && a.repairs >= a.v[0].windows && a.v[0].n[kShape] == a.v[0].windows && a.v[0].surf == 7 * a.v[0].windows &&
          a.v[0].n[kOk] == 3 * a.v[0].windows && a.v[0].n[kState] == 2 * a.v[0].windows && !a.badB0 && !a.badSrv && !a.badIb,
      a, "ccull: entries d3d11 rewrites are put back; the draw whose upload was missed is not trusted, nor the camera after it");

  // deep windows: to the pass end, through a command list
  const auto untilDeep = [&] {
    for (int i = 0; i < 140 && g_seq % kDeepEvery != kDeepEvery / 2 + 3; ++i) r.Frame();
  };
  r.Take();
  untilDeep();
  a = r.Take();
  const double want = 100.0 * 7300 / 7400;  // five patches of 1200, one of 1300, the small one
  See(a.deepFrames == 2 && !a.deepLost && std::fabs(Coverage(a) - want) < 1e-9 && !a.v[0].afterClose, a,
        "ccull: coverage = triangles that could change over all of the surface's");
  for (int n = 1; n <= 2; ++n) {
    r.cl = n;
    r.Take();
    untilDeep();
    a = r.Take();
    See(a.deepFrames == 2 && !a.deepLost && a.v[0].deepTris == 7400 + 1200 && a.v[0].afterClose == (n == 1 ? 0 : 1200) &&
            a.v[0].deepOk == (n == 1 ? 8500 : 7300) && !a.lost && !a.badB0 && !a.badSrv && !a.badIb &&
            (n == 1 ? !a.byList : a.byList > 0), a,
        n == 1 ? "ccull: one command list behind the surface: the entries are taken again, nothing missed"
               : "ccull: two command lists behind the surface end a normal window");
  }
  r.cl = 0;

  // DCS's own order (key smoke 2026-12-15: no surface draw seen, two wrong b0, no vertex buffer read)
  r.dcs = true;
  for (int n = 0; n < 4; ++n) {
    r.leadLists = n & 1 ? 12 : 0, r.lead = n & 2 ? 9 : 0;
    for (int i = 0; i < 80; ++i) r.Frame();  // at least one deep frame
    r.Take();
    g_auTick = 0;
    for (int i = 0; i < 140; ++i) r.Frame(), WorkerHash();
    a = r.Take();
    // Of the 12 small patches behind the main run four are seen: there the window ends.
    const uint64_t f = a.frames;
    See(f >= 140 && a.v[0].n[kOk] == 6 * f && a.v[1].n[kOk] == 6 * f && a.v[0].surf == 11 * f && a.v[1].surf == 11 * f &&
            a.v[0].afterClose == a.deepFrames / 4 * 800 && !a.badB0 && !a.badSrv && !a.badIb && a.checks && !a.lost && a.audits > 0 &&
            std::fabs(Coverage(a) - 100.0 * 7300 / 8600) < 1e-9 && std::fabs(MainCoverage(a) - 100.0 * 6100 / 6200) < 1e-9, a,
        n == 0 ? "ccull: DCS's order: a cockpit execution first, two surface b0 buffers"
        : n == 1 ? "ccull: DCS's order: command lists before the surface"
        : n == 2 ? "ccull: DCS's order: model draws before the surface"
                 : "ccull: DCS's order: command lists and model draws before the surface");
  }
  // b0 from the split filter's notes, through lists
  r.leadLists = 12, r.lead = 9;
  if (Filter(r.c, true)) {
    for (int i = 0; i < 80; ++i) r.Frame();
    r.Take();
    for (int i = 0; i < 140; ++i) r.Frame();
    a = r.Take();
    Filter(r.c, false);
    See(a.v[0].n[kOk] == 6 * a.frames && a.v[1].n[kOk] == 6 * a.frames && a.checks && !a.badB0 && !a.badSrv && !a.badIb && !a.lost &&
            a.b0Reads < a.v[0].surf && std::fabs(MainCoverage(a) - 100.0 * 6100 / 6200) < 1e-9, a,
        "ccull: DCS's order with the split filter in the table: b0 from its notes");
  } else {
    Check(false, "ccull: the split filter hooks the test context");
  }
  SmallSkip(r);
  // and with the other levers' hooks in; d3d11 takes the owner's upload entry out in the middle: one draw, not the rest
  r.eshdArm = r.usArm = true, r.leadLists = 0, r.flushAt = 3;
  for (int i = 0; i < 8; ++i) r.Frame();
  r.Take();
  for (int i = 0; i < 8; ++i) r.Frame();
  a = r.Take();
  r.eshdArm = r.usArm = false, r.flushAt = -1;
  See(a.owner[kUpd] == a.windows && a.v[0].n[kShape] <= 9 && a.v[0].n[kOk] >= 9 * 3 && a.v[0].n[kOk] + a.v[0].n[kState] >= 9 * 5 && !a.badB0 && !a.badSrv && !a.badIb && !a.lost, a,
        "ccull: the owner's upload hook lost to d3d11 goes back in: one draw not trusted, the rest seen");
  // the surface is gone, then back
  r.dcs = false, r.lead = 0;
  for (int i = 0; i < 3; ++i) r.Frame();
  std::vector<Patch> keep;
  keep.swap(r.patches);
  for (int i = 0; i < 20; ++i) r.Frame();
  a = r.Take();
  keep.swap(r.patches);
  for (int i = 0; i < 12; ++i) r.Frame();
  r.Take();
  for (int i = 0; i < 4; ++i) r.Frame();
  const Acc back = r.Take();
  See(a.skipped > a.windows && back.v[0].n[kOk] == 6 * back.v[0].windows && back.v[0].windows >= 4, back,
        "ccull: without surface the passes are left alone; it is found again when it comes back");

  // the billboard spread and fixation depth hold their entries: the notes come from their hooks
  r.eshdArm = r.usArm = true;
  r.Take();
  for (int i = 0; i < 6; ++i) r.Frame();
  a = r.Take();
  r.eshdArm = false, r.usArm = false;
  See(a.owner[kUpd] == a.windows && a.owner[kSrv] == a.windows && a.owner[kIb] == a.windows && !a.owner[kDraw] && !a.taken && !a.lost &&
            !a.badB0 && !a.badSrv && !a.badIb && a.v[0].n[kOk] == 6 * a.v[0].windows && !ptiming::g_uploadObserver.load() && !eshd::g_noteVsSrv, a,
        "ccull: other levers' hooks keep their entries and report the calls");
  // The default ini: EmptyItemSkip's upload capture in the upload entry at every pass begin, alone, below the billboard
  // spread's hooks, and also below fixation depth's; a table d3d11 rewrites in the middle. Every window opens.
  for (int n = 0; n < 5; ++n) {
    const bool flush = n >= 3;
    UploadCapture cap(r.c);
    uint64_t seen = 0;
    UploadCapture::see = [&](ID3D11Resource* b, const void*) { seen += b == r.cb || b == r.cb2 || b == r.model; };
    r.capture = &cap, r.eshdArm = n != 0, r.usArm = n == 2 || n == 4, r.flushAt = flush ? 3 : -1, r.flushAgain = flush ? 5 : -1;
    for (int i = 0; i < 3; ++i) r.Frame();
    r.Take();
    const uint64_t s0 = seen, u0 = r.uploads;
    for (int i = 0; i < 8; ++i) r.Frame();
    a = r.Take();
    const uint64_t missed = r.uploads - u0 - (seen - s0);
    const bool all = !missed, stays = flush || r.tableClean;
    r.capture = nullptr, r.eshdArm = r.usArm = false, r.flushAt = r.flushAgain = -1;
    const uint64_t w = a.v[0].windows;
    const bool open = w >= 9 && !a.taken && !a.lost && !a.badB0 && !a.badSrv && !a.badIb && a.owner[kUpd] == (n == 2 || n == 4 ? a.windows : 0) &&
                      a.owner[kSrv] == (n ? a.windows : 0) && a.owner[kIb] == a.owner[kSrv];
    if (!flush) See(open && all && stays && a.v[0].n[kOk] == 6 * w && a.v[1].n[kOk] == 6 * a.v[1].windows, a,
                    n == 0 ? "ccull: the empty items' upload capture in the table: every window opens, it sees every upload and is given back"
                    : n == 1 ? "ccull: the default ini's order (upload capture, billboard hooks): every window opens"
                             : "ccull: upload capture, billboard hooks and fixation depth's upload hook together: every window opens");
    // Two rewrites a view. Without a window the capture is out from the first one to the end of the pass: four uploads. With
    // one it goes back below ours each time: the two that ran past every hook, no more.
    else {
      const uint64_t views = 4 * 9, whole = a.windows - a.notView, most = whole * 2 + (views - whole) * 4;  // another pass: closed at once
      printf("     upload capture, two rewrites a view: %llu of %llu uploads missed, at most %llu\n", (unsigned long long)missed, (unsigned long long)(r.uploads - u0), (unsigned long long)most);
      See(open && missed <= most && a.v[0].n[kShape] <= 2 * w && a.v[0].n[kOk] + a.v[0].n[kState] >= 4 * w, a,
          n == 3 ? "ccull: the default ini's order, the table rewritten twice by d3d11: the capture goes back below ours, two draws not trusted"
                 : "ccull: the same with fixation depth's upload hook on top");
    }
  }
  for (int i = 0; i < 3; ++i) r.Frame();
  r.Take();
  // an owner's hook that is gone in the middle: what was drawn since then was not told
  r.eshdArm = true, r.mid = 109;
  for (int i = 0; i < 6; ++i) r.Frame();
  a = r.Take();
  r.eshdArm = false, r.mid = -1;
  See(a.lost + a.deepLost >= 12, a, "ccull: an owner's hook gone from the table counts as a window not seen");
  for (int i = 0; i < 3; ++i) r.Frame();
  // parked billboard hooks: the resource entry stays in while the window is open, and goes out with it
  {
    void** vt = *reinterpret_cast<void***>(r.c);
    eshd::g_ctx = r.c, eshd::g_vt = vt;
    eshd::g_slot[eshd::kDIdxInd] = DcsQv_ContextSlot("DrawIndexedInstancedIndirect");
    eshd::ArmRearmPoints();
    const int s = eshd::g_rpSlot[eshd::kRpVsSrv];
    eshd::SetSetterNotes(&O_Srv, &O_Ib);
    const bool was = vbsp::g_rt.parked;
    vbsp::g_rt.parked = false;
    eshd::ParkIndirect();
    const bool in = vt[s] == eshd::kRpHooks[eshd::kRpVsSrv];
    eshd::SetSetterNotes(nullptr, nullptr);
    const bool out = fixdepth::InD3d11(vt[s]);
    vbsp::g_rt.parked = was, eshd::g_indParked = false;
    eshd::DisarmRearmPoints();
    eshd::g_ctx = nullptr, eshd::g_vt = nullptr;
    Check(in && out, "ccull: the parked billboard hook on the resources stays only while it is listened to");
  }
  // somebody else's hook: the window is refused, the draws go on
  {
    void** vt = *reinterpret_cast<void***>(r.c);
    ccull::Settle();
    const int s = DcsQv_ContextSlot("DrawIndexed");
    g_foreignOrig = reinterpret_cast<DrawFn>(vt[s]);
    g_foreignDraws = 0;
    Check(r.tableClean, "ccull: every entry given back in all the frames so far");
    r.tableClean = true;
    r.Take();
    ccull::Settle();
    d3ds::WriteTablePointer(&vt[s], reinterpret_cast<void*>(&Foreign));
    perfgov::g_frames.fetch_add(1);
    r.View(0);
    const bool kept = vt[s] == reinterpret_cast<void*>(&Foreign);
    ccull::Settle();
    d3ds::WriteTablePointer(&vt[s], reinterpret_cast<void*>(g_foreignOrig));
    a = r.Take();
    See(kept && g_foreignDraws > 0 && a.taken == 1 && a.takenSlot[kDraw] == 1, a,
        "ccull: another module's hook is left alone, the window refused");
    Check(g_takenBy.load() == reinterpret_cast<void*>(&Foreign) && g_takenAt.load() == kDraw && Holder(&Foreign).find("another hook of this module, ") == 0 &&
              Holder(d3ds::g_upCaptureHook).find("EmptyItemSkip") == 0 && Holder(reinterpret_cast<void*>(g_foreignOrig)).find("d3d11") == 0,
          "ccull: the holder of a refused entry is kept and named");
    TakenWatch t;
    const void* const x = &t;
    const bool quiet = !t.Step(1000, 11000, 0, 5, x) && !t.Step(11000, 21000, 1, 5, x) && !t.Step(21000, 31000, 0, 5, x) && !t.Step(31000, 50999, 0, 5, x);
    const bool once = t.Step(50999, 51000, 0, 5, x) && !t.Step(51000, 90000, 0, 5, x);
    Check(quiet && once && !t.Step(90000, 91000, 0, 0, x) && !t.since, "ccull: said once, after 30 s without an open window");
  }

  // a vertex buffer rewritten in place
  for (int i = 0; i < 3; ++i) r.Frame();
  r.Take();
  const auto audit = [&](uint64_t n) {
    uint64_t done = 0, changed = 0;
    for (int i = 0; i < 400 && done < n; ++i) {
      g_auTick = 0;
      r.Frame();
      WorkerHash();
      if (i % 4 == 3) a = r.Take(), done += a.audits, changed += a.auditChanged;
    }
    return changed;
  };
  const uint64_t c0 = audit(32);
  float z[9] = {9, 9, 9, 9, 9, 9, 9, 9, 9};
  const D3D11_BOX box{0, 0, 0, 36, 1, 1};
  for (const Patch& p : r.patches) r.c->UpdateSubresource(p.vb[0], 0, &box, z, 0, 0);
  const uint64_t c1 = audit(32);
  audit(32);
  for (const Patch& p : r.patches) z[0] = 8, r.c->UpdateSubresource(p.vb[1], 0, &box, z, 0, 0);
  const uint64_t c2 = audit(32);
  Check(c2 >= 1, "ccull: and so is one that only the second view of the pair reads");
  Check(!c0 && c1 >= 1, "ccull: a vertex buffer rewritten in place is found, an unchanged one is not");
  // Every patch in use has its turn: whichever buffer is written, it is found within the bound Audit states.
  {
    uint64_t used = 0;
    for (Entry& x : g_pool.e) {
      x.hash[0] = x.hash[1] = 0;
      used += x.state == Entry::kReady && x.seen + 1 >= g_seq;
    }
    g_acc = Acc{};
    const uint64_t bound = 2 * used + 1;  // re-reads; one may be under way at the write
    const auto turns = [&] {  // how many until a change is found
      const uint64_t n0 = g_acc.audits, c = g_acc.auditChanged;
      for (int i = 0; i < 4000 && g_acc.audits < n0 + bound && g_acc.auditChanged == c; ++i) g_auTick = 0, r.Frame(), WorkerHash();
      return g_acc.auditChanged != c ? g_acc.audits - n0 : ~0ull;
    };
    bool quiet = turns() == ~0ull && g_acc.audits >= bound;
    uint64_t worst = 0;
    int written = 0, missed = 0;
    for (const Patch& p : r.patches)
      for (int k = 0; k < 2; ++k) {
        const auto it = std::find_if(g_pool.e.begin(), g_pool.e.end(), [&](const Entry& x) { return x.key == Key{p.ib, p.srv[0], p.srv[1]}; });
        if (it == g_pool.e.end() || it->state != Entry::kReady || it->seen + 1 < g_seq) continue;
        z[0] = static_cast<float>(100 + written++);
        r.c->UpdateSubresource(p.vb[k], 0, &box, z, 0, 0);
        const uint64_t n = turns();
        n == ~0ull ? void(++missed) : void(worst = std::max(worst, n));
      }
    printf("     (%llu patches in use: %d writes, %d not found, the slowest after %llu re-reads of %llu)\n", static_cast<unsigned long long>(used), written, missed,
           static_cast<unsigned long long>(worst), static_cast<unsigned long long>(bound));
    Check(quiet && used >= 2 && written == static_cast<int>(2 * used) && !missed, "ccull: every patch in use has its turn: a write to any of their buffers is found within two rounds");
  }

  Uninstall();
  r.tableClean = true;
  r.Frame();
  Check(!gbpass::g_obs3.load() && !sfilt::g_afterEclProbe.load() && r.tableClean && !g_dev && g_pool.e.empty(),
        "ccull: off: nothing of it in the table or the pass");
  const uint32_t d0 = g_deathN.load();
  r.patches[0].Drop();
  r.patches.erase(r.patches.begin());
  r.c->ClearState(), r.c->Flush();
  Check(g_deathN.load() == d0, "ccull: notices left on buffers stay silent after the stop");
  ptiming::g_topTid = top;
}

// The state the cull takes for granted, each fault planted in real frames; on a rig of its own (a group of its own, qv_shard.h).
void WarpState() {
  Rig r;
  if (!r.Init()) {
    QvSkip("ccull state: WARP or the compiler not available: the state on real frames\n");
    return;
  }
  const DWORD top = ptiming::g_topTid.load();
  ptiming::g_topTid = GetCurrentThreadId();
  if (const std::string why = Install(r.d, false); !why.empty()) printf("  %s\n", why.c_str()), Check(false, "ccull state: the observer installs");
  for (int i = 0; i < 80; ++i) r.Frame();  // the patches are known, and after a deep frame the main shader
  const uint64_t moved0 = r.Take().stMoved;
  for (int i = 0; i < 70; ++i) r.Frame();
  Acc a = r.Take();
  uint64_t bad = moved0 + a.stMoved;
  for (uint64_t x : a.stBad) bad += x;
  See(a.stReads >= 2 * a.v[0].windows && !bad && MainCoverage(a) > 98 && a.st.w == 32 && a.st.vp[2] == 32, a,
        "ccull state: read in every view, nothing to refuse in good frames");
  for (int notes = 0; notes < 2; ++notes) {
  if (notes) {
    Check(Filter(r.c, true), "ccull state: the split filter's notes are there");
    for (int i = 0; i < 12; ++i) r.Frame();
    r.Take();
    for (int i = 0; i < 70; ++i) r.Frame();
    a = r.Take();
    See(a.stReads && !a.stMoved && !a.b0Reads && a.v[0].n[kOk] == 6 * a.v[0].windows && MainCoverage(a) > 98, a, "ccull state: good frames, read from the filter's notes");
  }
  for (int k = 0; k < kStateBits; ++k) {
    if (k == kSFrame) continue;  // below
    if (k == kSConservative && !r.cons) {
      QvSkip("ccull state: no conservative raster on this device\n");
      continue;
    }
    if (k == kSSamples) r.samples = 4, Check(r.Targets(), "ccull state: targets of four samples");
    r.fault = k;
    for (int i = 0; i < 12; ++i) r.Frame();
    r.Take();
    for (int i = 0; i < 70; ++i) r.Frame();
    a = r.Take();
    char what[96];
    snprintf(what, sizeof(what), "ccull state: %s: read live%s, the surface left to DCS", kStateNames[k], notes ? " (notes)" : "");
    See(a.v[0].windows >= 70 && a.v[1].windows >= 70 && a.stBad[k] >= a.v[0].windows + a.v[1].windows && !a.v[0].n[kOk] && !a.v[1].n[kOk] &&
            a.v[0].n[kState] == 6 * a.v[0].windows && MainCoverage(a) == 0 && !a.stMoved, a, what);
    r.fault = -1;
    if (k == kSSamples) r.samples = 1, r.Targets();
  }
  // what a normal window does not ask shows on deep frames. HS and DS under a triangle list: read only, d3d11 has no such draw
  // (WARP dies in it).
  {
    g_w = Window{};
    g_w.vt = *reinterpret_cast<void***>(r.c);
    r.c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    r.c->HSSetShader(r.hs, nullptr, 0), r.c->DSSetShader(r.ds5, nullptr, 0);
    PipeState part, all;
    ReadState(part, false), ReadState(all, true);
    r.c->HSSetShader(nullptr, nullptr, 0), r.c->DSSetShader(nullptr, nullptr, 0);
    Check(!part.hs && !part.ds && all.hs == r.hs && all.ds == r.ds5 && !(part == all) && (StateBits(all, nullptr) & (1u << kSHull | 1u << kSDomain)) == (1u << kSHull | 1u << kSDomain),
          "ccull state: HS and DS left bound under a triangle list: the full read tells");
    g_w = Window{};
  }
  for (int f = 51; f <= 52; ++f) {
    if (f == 51 && !notes) continue;
    r.fault = f;
    for (int i = 0; i < 12; ++i) r.Frame();
    r.Take();
    for (int i = 0; i < 70; ++i) r.Frame();
    a = r.Take();
    r.fault = -1;
    if (f == 51) See(a.stMoved > 0 && a.stBad[kSFill] > 0, a, "ccull state: a wrong note of the split filter's: the deep frames tell");
    if (f == 52) See(a.camMap == a.v[0].windows + a.v[1].windows && a.v[0].n[kOk] == 6 * a.v[0].windows, a, "ccull state: camera constants in a mappable buffer are reported");
  }
  for (int i = 0; i < 12; ++i) r.Frame();
  for (int m = 100; m <= 108; ++m) {
    if (m == 103) continue;
    if (m == 108) defrec::TagListOwned(r.frame[1]);
    for (int i = 0; i < 3; ++i) r.Frame();  // good ones: nothing left over from the case before
    r.mid = m;
    r.Take();
    for (int i = 0; i < 70; ++i) r.Frame();
    a = r.Take();
    r.mid = -1;
    if (m == 108) r.frame[1]->SetPrivateData(defrec::kListOwnedTag, 0, nullptr);
    const uint64_t two = 2 * a.v[0].windows;  // patches 4 and 5
    const bool left = a.v[0].n[kState] == two && a.v[0].n[kOk] == 2 * two && !a.stMoved && a.stBad[kSFrame];
    if (m == 100) See(a.stMoved > 0 && a.stBad[kSFill] > 0, a, "ccull state: a change in the middle of the run, with no other draw between, is counted");
    if (m == 101) See(left, a, "ccull state: camera constants written in the middle of the run: the draws after it left to DCS");
    if (m == 102) See(left, a, "ccull state: another camera bound after another draw: the draws after it left to DCS");
    if (m == 104) See(a.v[0].n[kOk] == 2 * two && a.v[0].n[kShape] >= two && !a.badB0, a, "ccull: b0 bound from an offset: those constants are not trusted");
    if (m == 105) See(left, a, "ccull state: the camera bound from an offset: the draws after it left to DCS");
    if (m == 106) See(left, a, "ccull state: a command list of DCS's in the run may have written the camera: the draws after it left to DCS");
    if (m == 107) See(a.v[0].n[kOk] == 3 * two && !a.stMoved && !a.stBad[kSFrame], a, "ccull state: the recorder's lists write tagged buffers only: nothing lost");
    if (m == 108) See(left, a, "ccull state: the recorder's list with the camera in a tagged buffer: the draws after it left to DCS");
  }
  if (notes) Filter(r.c, false);
  }
  if (!r.tableClean) Check(false, "ccull state: every entry given back in all the frames");
  Uninstall();
  ptiming::g_topTid = top;
}

// What each part costs alone, warm, inside an open window behind a surface draw (nanoseconds a call).
void Parts(Rig& r, double hz) {
  ccull::Settle();
  g_w = Window{};
  g_w.view = 0, g_w.open = Take(), g_w.surf = true, g_w.ask = true;
  if (!g_w.open) return QvSkip("ccull perf: no window for the parts\n");
  r.c->VSSetShader(r.vs, nullptr, 0);
  r.SetB0(r.cb);
  r.DrawPatch(r.patches[0]);
  const auto time = [&](const char* what, auto&& f) {
    uint64_t best = ~0ull;
    for (int rep = 0; rep < 20; ++rep) {
      const uint64_t a = __rdtsc();
      for (int i = 0; i < 2000; ++i) f();
      best = std::min<uint64_t>(best, __rdtsc() - a);
    }
    printf("ccull part: %-44s %7.1f ns\n", what, best / 2000.0 * 1e9 / hz);
  };
  PipeState s;
  time("pipeline state, one read", [&] { ReadState(s, false); });
  time("pipeline state, one read, all of d3d11", [&] { ReadState(s, true); });
  time("pipeline state, judged", [&] { g_w.stKnown = false, JudgeState(false); });
  uint8_t m[176];
  SetMats(m, 1, 0);
  time("upload noted", [&] { NoteUpd(r.cb, 0, nullptr, m); });
  time("views noted", [&] { NoteSrv(0, 2, r.patches[0].srv); });
  time("index buffer noted", [&] { NoteIb(r.patches[0].ib, DXGI_FORMAT_R32_UINT, 0); });
  time("draw noted", [&] { g_rows[0][g_seq & 1].clear(), NoteDraw(r.patches[0].n, 0, 0); });
  if (!r.smalls.empty() && g_mainCb && g_mainVs) {  // 2026-12-21: a small draw of the run, as the whole reading and as the skip
    r.c->VSSetShader(static_cast<ID3D11VertexShader*>(const_cast<void*>(g_mainVs)), nullptr, 0);
    r.SetB0(static_cast<ID3D11Buffer*>(const_cast<void*>(g_mainCb)));
    r.DrawPatch(r.smalls[0], static_cast<ID3D11Buffer*>(const_cast<void*>(g_mainCb)));
    const bool was = g_smallFast;
    for (int fast = 0; fast < 2; ++fast) {
      g_smallFast = fast != 0;
      const uint64_t m0 = g_acc.v[0].fastMain;
      time(fast ? "small draw noted, skipped" : "small draw noted, whole", [&] { g_rows[0][g_seq & 1].clear(), g_w.foreign = 0, NoteDraw(r.smalls[0].n, 0, 0); });
      printf("ccull part: (the skip took it: %s)\n", g_acc.v[0].fastMain > m0 ? "yes" : "no");
    }
    g_smallFast = was;
  }
  time("a note's clock on a timed frame, empty", [&] { g_w.timed = true, Timed([] {}), g_w.timed = false; });
  time("b0 bound (filter's notes or d3d11)", [&] { BoundB0(); });
  time("b0 from d3d11", [&] {
    ID3D11Buffer* b = nullptr;
    r.c->VSGetConstantBuffers(0, 1, &b);
    if (b) b->Release();
  });
  time("noted bindings checked against d3d11", [&] { CheckShadow(); });
  time("a list: are the entries still ours", [&] { Intact(); });
  time("a list that rewrote them: settle and take", [&] { Settle(), Take(true); });
  time("entries kept, at each note", [&] { KeepEntries(true); });
  GiveBack();
  g_w = Window{};
}

// QV_CCULL_PERF=1: the observer's cost on the real GPU's driver with a dense scene's number of draws (140 patches a view,
// 40 other draws after them), and the same in DCS's order: a cockpit execution and 12 of the recorder's command lists before
// the patches, without and with the split filter's hooks in the table (on by default in DCS: b0 is then read from its notes). A timing run: quiet lock, no DCS. The patches are tiny: only the calling thread is read.
// 2026-12-21, the mix DCS drew in the smoke of 2026-12-16 (ramp, a window: 77 patches the lever could change, 81 under 1,024
// triangles, 18 refused by their shape): 77 patches, 81 small ones each behind one of them, 18 with indices that can change
// spread among them; DCS's order, split filter, 9 model draws first; the observer as flown (no small-draw skip) and with it, in
// turns. QV_CCULL_PERF_MIX=1: only the mix. QV_CCULL_PERF_WARP=1: on WARP (the calling thread only; any time, no GPU work).
void Perf() {
  Rig r;
  r.hw = !getenv("QV_CCULL_PERF_WARP");
  if (!r.Init()) return QvSkip("ccull: no hardware device\n");
  for (Patch& p : r.patches) p.Drop();
  r.patches.clear();
  std::vector<Patch> dense, mix, mixSmall;
  for (uint32_t i = 0; i < 140; ++i) dense.push_back(r.Make(1200, i + 1)), dense.back().wx = i * 0.01f;
  for (uint32_t i = 0, k = 0; i < 77; ++i) {
    mix.push_back(r.Make(1200, 200 + i)), mix.back().wx = i * 0.01f;
    if (i % 4 == 2 && k < 18) mix.push_back(r.Make(1500, 300 + k++, D3D11_USAGE_DEFAULT)), mix.back().wx = i * 0.01f + 0.005f;
  }
  for (uint32_t i = 0; i < 81; ++i) mixSmall.push_back(r.Make(144, 400 + i)), mixSmall.back().wx = 0.5f + i * 0.004f;
  r.tail = 40;
  const DWORD top = ptiming::g_topTid.load();
  ptiming::g_topTid = GetCurrentThreadId();
  LARGE_INTEGER f, q0, q1;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&q0);
  const uint64_t t0 = __rdtsc();
  Sleep(200);
  QueryPerformanceCounter(&q1);
  const double hz = static_cast<double>(__rdtsc() - t0) / (static_cast<double>(q1.QuadPart - q0.QuadPart) / f.QuadPart);
  std::vector<uint8_t> junk(64 << 20);  // walked between frames: the caches as cold as another 64 MB of work leaves them
  const bool wasFast = g_smallFast;
  printf("ccull perf: %s\n", r.hw ? "the PC's GPU" : "WARP (calling thread only)");
  for (int shape = getenv("QV_CCULL_PERF_MIX") ? 4 : 0; shape < 5; ++shape)
  for (int cold = 0; cold < (getenv("QV_CCULL_PERF_WARM") ? 1 : 2); ++cold)
    for (int rep = 0; rep < 3; ++rep)
    for (int fast = shape < 4 ? 1 : 0; fast < 2; ++fast) {  // the mix: without and with the skip in turns, the same rep
      const bool isMix = shape >= 4;
      g_smallFast = isMix ? fast != 0 : wasFast;
      r.patches.swap(isMix ? mix : dense);
      if (isMix) r.smalls.swap(mixSmall);
      const bool filter = shape >= 2 && Filter(r.c, true);
      if (shape >= 2 && !filter) return QvSkip("ccull perf: the split filter does not hook this context\n");
      r.dcs = shape > 0, r.leadLists = shape ? 12 : 0, r.lead = shape >= 3 ? 9 : 0;
      Install(r.d, false);
      double on = 0, off = 0;  // the passes' wall time, the observer in every other frame
      int n = 0;
      const auto frame = [&](bool with) {
        gbpass::g_obs3 = with ? &OnPass : nullptr;
        if (cold)
          for (size_t i = 0; i < junk.size(); i += 64) ++junk[i];
        const uint64_t a = __rdtsc();
        perfgov::g_frames.fetch_add(with ? 1 : 0);
        for (int v = 0; v < 4; ++v) r.View(v);
        const uint64_t d = __rdtsc() - a;
        r.c->Flush();
        return static_cast<double>(d);
      };
      for (int i = 0; i < 80; ++i) frame(true);  // a deep frame: the main shader is known
      g_swapReq = true;
      frame(true);
      g_swapReq = g_swapDone = false;
      for (int i = 0; i < (getenv("QV_CCULL_PARTS") ? 100 : getenv("QV_CCULL_PERF_PAIRS") ? atoi(getenv("QV_CCULL_PERF_PAIRS")) : 800); ++i) {
        const double a = frame(true), b = frame(false);
        if (g_seq % kDeepEvery == kDeepEvery / 2 + 3 || g_seq % kTimeEvery == 0) continue;
        on += a, off += b, ++n;
      }
      g_swapReq = true;
      frame(true);
      const Acc& a = g_taken;
      const char* what = isMix ? (fast ? "DCS mix, split filter, 9 model draws first, small-draw skip" : "DCS mix, split filter, 9 model draws first, as flown 12-16")
                         : shape == 3 ? "DCS order, split filter, 9 model draws first" : shape == 2 ? "DCS order, split filter" : shape ? "DCS order" : "surface first";
      printf("ccull perf: %s %s run %d: own clock %.4f ms a frame (worst %.4f, %.0f calls, %llu frames); wall with - without %.4f ms; ok %.1f, small skipped %.1f a view\n",
             what, cold ? "cold" : "warm", rep + 1, CostMs(a, false, hz), a.maxTicks * 1000 / hz, a.timedFrames ? double(a.calls) / a.timedFrames : 0.0,
             static_cast<unsigned long long>(a.timedFrames), n ? (on - off) / n * 1000 / hz : 0.0,
             a.v[0].windows ? double(a.v[0].n[kOk]) / a.v[0].windows : 0.0, a.v[0].windows ? double(a.v[0].fastMain) / a.v[0].windows : 0.0);
      if (!cold && !rep)
        for (const std::string& l : Format(a, "perf", 1, hz)) printf("  %s\n", l.c_str());
      if (!cold && !rep && (shape == 0 || shape == 2 || (isMix && fast))) Parts(r, hz);
      if (getenv("QV_CCULL_PARTS") && isMix && fast) {  // the parts alone (WARP is fine: they are the calling thread's)
        gbpass::g_obs3 = &OnPass;
        Uninstall();
        if (filter) Filter(r.c, false);
        r.patches.swap(mix), r.smalls.swap(mixSmall);
        goto done;
      }
      gbpass::g_obs3 = &OnPass;
      Uninstall();
      if (filter) Filter(r.c, false);
      r.patches.swap(isMix ? mix : dense);
      if (isMix) r.smalls.swap(mixSmall);
    }
done:
  g_smallFast = wasFast;
  for (auto* v : {&dense, &mix, &mixSmall})
    for (Patch& p : *v) p.Drop();
  ptiming::g_topTid = top;
}
void Sources() {
  Config c;
  const std::string cl = invtest::ReadText(invtest::SrcDir() + L"main\\config_load.inc");
  Check(c.computeCull == 0 && c.computeCullLogSec == 10 && cl.find("GetPrivateProfileIntW(L\"D3D\", L\"ComputeCull\", 0,") != std::string::npos,
        "ccull: off by default");
}

void Run() {
  if (getenv("QV_CCULL_NOFAST")) g_smallFast = false;  // the observer as flown on 2026-12-16 (no small-draw skip)
  if (getenv("QV_CCULL_PERF")) return Perf();
  Pure();
  Floor();
  PureState();
  Warp();
  Sources();
}
}  // namespace cculltest
