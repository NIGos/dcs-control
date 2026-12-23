// Tests for cube_overlap.h ([D3D] CubeOverlap): DCS's order of calls on a cube of the same shape, our own small kernels.
// The run opens the overlap behind its first pass and closes it behind the seventh; whatever does not fit closes it before
// that dispatch runs; it is never left open. The image is the plain dispatches' one. WARP with counted stand-ins for NvAPI's
// calls; QV_CUBE_HW=1: the PC's GPU with the real ones (the waits really gone).
// The one dispatch (cube_merge.h), WARP: DCS's filter as seven shaders of their own, compiled one by one. ED's own bytecode is
// compared by tools/cockpit_cube_bench.
#pragma once

#include <wrl/client.h>

namespace cubetest {

using Microsoft::WRL::ComPtr;
namespace co = cubeov;

int g_openNow = 0, g_begins = 0, g_ends = 0;
int Begin(IUnknown*) { return ++g_begins, ++g_openNow, 0; }
int End(IUnknown*) { return ++g_ends, --g_openNow, 0; }

struct Rig {
  ComPtr<ID3D11Device> d;
  ComPtr<ID3D11DeviceContext> c;
  ComPtr<ID3D11Texture2D> cube, other, st;
  ComPtr<ID3D11ShaderResourceView> mip0, allMips, lateMips, array0;
  ComPtr<ID3D11UnorderedAccessView> uav[8], otherUav2;
  ComPtr<ID3D11ComputeShader> cs[7], fill, foreign;
  ComPtr<ID3D11SamplerState> samp;
  ComPtr<ID3D11Buffer> cb;
  int openAt[8] = {};  // how many overlaps were open when pass i ran

  ComPtr<ID3D11ComputeShader> Cs(const char* src, const char* def) {
    ComPtr<ID3DBlob> b, e;
    const D3D_SHADER_MACRO m[] = {{"PASS", def}, {}};
    ComPtr<ID3D11ComputeShader> s;
    if (FAILED(chainfast::g_compile(src, strlen(src), "cube", m, nullptr, "main", "cs_5_0", 0, 0, &b, &e))) printf("  %s\n", e ? static_cast<const char*>(e->GetBufferPointer()) : "compile");
    else d->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s);
    return s;
  }
  bool Make(bool hw) {
    if (!chainfast::LoadCompiler()) return false;
    if (!d && FAILED(D3D11CreateDevice(nullptr, hw ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c))) return false;
    D3D11_TEXTURE2D_DESC t{256, 256, 8, 6, DXGI_FORMAT_R11G11B10_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_TEXTURECUBE};
    d->CreateTexture2D(&t, nullptr, &cube), d->CreateTexture2D(&t, nullptr, &other);
    t.Usage = D3D11_USAGE_STAGING, t.BindFlags = 0, t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d->CreateTexture2D(&t, nullptr, &st);
    if (!cube || !other || !st) return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC s{t.Format, D3D11_SRV_DIMENSION_TEXTURECUBE};
    s.TextureCube = {0, 1};
    d->CreateShaderResourceView(cube.Get(), &s, &mip0);
    s.TextureCube = {0, 8};
    d->CreateShaderResourceView(cube.Get(), &s, &allMips);
    s.TextureCube = {5, 3};
    d->CreateShaderResourceView(cube.Get(), &s, &lateMips);
    s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY, s.Texture2DArray = {0, 1, 0, 6};
    d->CreateShaderResourceView(cube.Get(), &s, &array0);
    for (UINT m = 0; m < 8; ++m) {
      D3D11_UNORDERED_ACCESS_VIEW_DESC u{t.Format, D3D11_UAV_DIMENSION_TEXTURE2DARRAY};
      u.Texture2DArray = {m, 0, 6};
      d->CreateUnorderedAccessView(cube.Get(), &u, &uav[m]);
      if (m == 2) d->CreateUnorderedAccessView(other.Get(), &u, &otherUav2);
    }
    const char* const k =
        "TextureCube<float4> t : register(t0); SamplerState s : register(s8); RWTexture2DArray<float4> o : register(u0); cbuffer B : register(b0) { uint4 v; }\n"
        "[numthreads(16,16,1)] void main(uint3 id : SV_DispatchThreadID) { uint n, w, h; o.GetDimensions(w, h, n); if (any(id.xy >= uint2(w, h))) return;\n"
        " float3 a = 0; for (uint i = 0; i < 24 + PASS * 8; ++i) a += t.SampleLevel(s, float3(sin(id.x + i * .37 + PASS), cos(id.y * .7 + i), id.z - 2.5 + .1 * i), 0).rgb;\n"
        " o[id] = float4(a / (24 + PASS * 8), 1); }";
    for (int i = 0; i < 7; ++i) cs[i] = Cs(k, std::to_string(i + 1).c_str());
    fill = Cs("RWTexture2DArray<float4> o : register(u0); cbuffer B : register(b0) { uint4 v; }\n"
              "[numthreads(16,16,1)] void main(uint3 id : SV_DispatchThreadID) { uint h = (id.x * 73 + id.y * 179 + id.z * 283 + v.x * 977) * 2654435761u; o[id] = float4(h & 1023, (h >> 10) & 1023, h >> 22, 1) / 1023.0; }", "0");
    foreign = Cs("RWTexture2DArray<float4> o : register(u0); [numthreads(1,1,1)] void main(uint3 id : SV_DispatchThreadID) { o[id] = 0; }", "0");
    D3D11_SAMPLER_DESC sd{D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, 0, 1, D3D11_COMPARISON_NEVER, {}, 0, D3D11_FLOAT32_MAX};
    d->CreateSamplerState(&sd, &samp);
    const D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    d->CreateBuffer(&bd, nullptr, &cb);
    return cs[6] && fill && foreign && samp && cb && allMips && lateMips && array0 && otherUav2;
  }
  static Rig*& Now() {
    static Rig* r = nullptr;
    return r;
  }
  static void STDMETHODCALLTYPE Next(ID3D11DeviceContext* c, UINT x, UINT y, UINT z) {
    if (Now()->ran < 8) Now()->openAt[Now()->ran++] = g_openNow;
    c->Dispatch(x, y, z);
  }
  int ran = 0;
  void Set(ID3D11ComputeShader* s, bool lever) {
    if (lever) co::OnSet(c.Get(), s);
    c->CSSetShader(s, nullptr, 0);
  }
  void Go(ID3D11ComputeShader* s, UINT x, UINT y, UINT z, bool lever) {
    if (!lever || !co::Dispatch(c.Get(), s, x, y, z, &Next)) Next(c.Get(), x, y, z);
  }
  void Fill(UINT seed) {
    ID3D11UnorderedAccessView* no = nullptr;
    ID3D11ShaderResourceView* none = nullptr;
    c->CSSetShaderResources(0, 1, &none);
    const UINT v[4] = {seed};
    c->UpdateSubresource(cb.Get(), 0, nullptr, v, 0, 0);
    c->CSSetConstantBuffers(0, 1, cb.GetAddressOf()), c->CSSetSamplers(8, 1, samp.GetAddressOf());
    const float junk[4] = {9, 9, 9, 9};
    for (int m = 1; m < 8; ++m) c->ClearUnorderedAccessViewFloat(uav[m].Get(), junk);
    c->CSSetShader(fill.Get(), nullptr, 0), c->CSSetUnorderedAccessViews(0, 1, uav[0].GetAddressOf(), nullptr);
    c->Dispatch(16, 16, 6);
    c->CSSetUnorderedAccessViews(0, 1, &no, nullptr);
    c->CSSetShaderResources(0, 1, mip0.GetAddressOf());
  }
  // DCS's seven passes. at: before pass `at` (0-6) something is different.
  void Filter(bool lever, int at = -1, const std::function<void()>& odd = {}, int last = 7) {
    ran = 0;
    for (int i = 0; i < last; ++i) {
      Set(cs[i].Get(), lever);
      c->CSSetUnorderedAccessViews(0, 1, uav[i + 1].GetAddressOf(), nullptr);
      if (i == at) odd();
      const UINT g = co::kGroups[i];
      Go(cs[i].Get(), g, g, 6, lever);
    }
    ID3D11UnorderedAccessView* no = nullptr;
    c->CSSetUnorderedAccessViews(0, 1, &no, nullptr);
  }
  std::vector<uint32_t> Read() {
    std::vector<uint32_t> v;
    c->CopyResource(st.Get(), cube.Get());
    for (UINT f = 0; f < 6; ++f)
      for (UINT m = 0; m < 8; ++m) {
        D3D11_MAPPED_SUBRESOURCE p{};
        if (FAILED(c->Map(st.Get(), m + f * 8, D3D11_MAP_READ, 0, &p))) return {};
        for (UINT y = 0; y < (256u >> m); ++y) {
          const auto* r = reinterpret_cast<const uint32_t*>(static_cast<const char*>(p.pData) + size_t(y) * p.RowPitch);
          v.insert(v.end(), r, r + (256u >> m));
        }
        c->Unmap(st.Get(), m + f * 8);
      }
    return v;
  }
};

void Reset() {
  co::g_way = co::kNvOverlap;
  co::g_dead = false, co::g_why = "", co::g_mode = 1;
  co::g_runs = 0, co::g_overlapped = 0, co::g_broken = 0, co::g_lost = 0, co::g_refused = 0, co::g_step = 0;
  std::fill(std::begin(co::g_stepTex), std::end(co::g_stepTex), nullptr);
  g_begins = g_ends = 0;
}

// The one dispatch. The seven passes as DCS issues them: b0 discarded and written before each, b7 and mip 0 throughout.
struct One {
  Rig& r;
  ComPtr<ID3D11ComputeShader> cs[7], odd;
  ComPtr<ID3D11Buffer> b0, b7;
  explicit One(Rig& x) : r(x) {
    std::string src = cubemerge::kHlsl;
    src = src.substr(0, src.find("[numthreads")) +
          "RWTexture2DArray<float4> o : register(u0);\n"
          "[numthreads(16,16,1)] void main(uint3 id : SV_DispatchThreadID) { float rough = pass_[0].p.y; float2 uv = (float2(id.xy) + 0.5) / pass_[0].p.zw; uv = uv * 2.0 - 1.0;\n"
          " float3 n = axisN[id.z], b = axisB[id.z], tg = cross(n, b); float3 N = normalize(n - uv.y * b - uv.x * tg);\n"
          " float3 lo = pass_[0].ambient.rgb * pass_[0].ambient.a * (max(0.01, dot(view_[101].xyz, N) * 0.7 + 0.01) * rough);\n"
          " o[id] = float4(max(lo, Filter(rough, N, PASS)) TAIL, 1); }";
    const auto two = [&](const char* tail) { std::string t = src; return t.replace(t.find("TAIL"), 4, tail); };
    const char* const n[7] = {"42", "120", "220", "256", "200", "200", "300"};
    for (int i = 0; i < 7; ++i) cs[i] = r.Cs(two("").c_str(), n[i]);
    odd = r.Cs(two("* 1.0000002").c_str(), n[3]);  // two last bits of a 32-bit float
    const D3D11_BUFFER_DESC d{32, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE};
    r.d->CreateBuffer(&d, nullptr, &b0);
    float v[102 * 4] = {};
    v[101 * 4] = 0.6f, v[101 * 4 + 1] = 0.8f;
    const D3D11_BUFFER_DESC e{sizeof(v), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    const D3D11_SUBRESOURCE_DATA i{v};
    r.d->CreateBuffer(&e, &i, &b7);
  }
  void Pass(int i, bool lever, ID3D11ComputeShader* s) {
    const float z = static_cast<float>(128 >> i), v[8] = {0, exp2f((i + 1) / 7.f) - 1, z, z, .1f, .2f, .3f, .5f};
    D3D11_MAPPED_SUBRESOURCE m{};
    r.c->Map(b0.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
    memcpy(m.pData, v, sizeof(v));
    r.c->Unmap(b0.Get(), 0);
    r.c->CSSetConstantBuffers(0, 1, b0.GetAddressOf()), r.c->CSSetConstantBuffers(7, 1, b7.GetAddressOf());
    r.Set(s, lever);
    r.c->CSSetUnorderedAccessViews(0, 1, r.uav[i + 1].GetAddressOf(), nullptr);
    r.Go(s, co::kGroups[i], co::kGroups[i], 6, lever);
  }
  void Filter(bool lever, int last = 7, ID3D11ComputeShader* fourth = nullptr) {
    for (int i = 0; i < last; ++i) Pass(i, lever, i == 3 && fourth ? fourth : cs[i].Get());
  }
  // The same cube both ways; true: the same bytes.
  bool Same(UINT seed, ID3D11ComputeShader* fourth = nullptr) {
    r.Fill(seed), Filter(false, 7, fourth);
    const auto a = r.Read();
    r.Fill(seed), Filter(true, 7, fourth);
    r.c->Flush();
    return !a.empty() && a == r.Read();
  }
  static void Fresh() {
    Reset();
    co::g_way = co::kOneDispatch, co::g_phase = co::kChecking, co::g_checks = 0, co::g_unsound = 0, co::g_differ = 0, co::g_tries = 0;
    for (auto& t : co::g_timed) t.clear();
  }
  // Checks through, then the times as given.
  bool Checked(ID3D11ComputeShader* fourth = nullptr) {
    bool same = true;
    for (int i = 0; i < 40 && co::g_phase == co::kChecking && !co::g_dead; ++i) same = Same(i, fourth) && same;
    return same;
  }
  void Times(float dcs, float one) { co::g_timed[0].assign(co::kTimed, dcs), co::g_timed[1].assign(co::kTimed, one); }
};

void RunOne(Rig& r) {
  One o(r);
  Check(o.cs[6] && o.odd && o.b0 && o.b7 && !co::Decide(r.d.Get(), false) && co::g_way == co::kOneDispatch, "cube one dispatch: a device that is not NVIDIA's gets it");
  if (!cubemerge::g_own.merged) return;
  One::Fresh();
  bool same = o.Checked();
  printf("     cube one dispatch: %llu checks, %llu differ, %llu without an answer\n", static_cast<unsigned long long>(co::g_checks.load()), static_cast<unsigned long long>(co::g_differ.load()), static_cast<unsigned long long>(co::g_unsound.load()));
  Check(same && !co::g_dead && co::g_phase == co::kTiming && co::g_checks == co::kChecksFirst && !co::g_unsound && !co::g_refused, "cube one dispatch: checked bit for bit in 32-bit floats before its first use");
  // timing: in turns; then in use
  const uint64_t before = co::g_overlapped;
  for (int i = 0; i < 4; ++i) same = o.Same(100 + i) && same;
  Check(same && co::g_overlapped == before + 2, "cube one dispatch: timed in turns with DCS's passes, the same bytes");
  o.Times(286, 71);
  r.ran = 0;
  for (int i = 0; i < 4; ++i) same = o.Same(200 + i) && same;
  Check(same && co::g_phase == co::kInUse && co::g_overlapped == before + 6 && !co::g_dead, "cube one dispatch: faster, so in use, the same bytes");
  printf("     %s\n", co::Verdict().c_str());
  Check(co::Verdict().find("passes 286.0 us, one dispatch 71.0 us") != std::string::npos, "cube one dispatch: both GPU times are in the log line");
  // one dispatch, and DCS's bindings back behind it
  r.Fill(9), r.ran = 0, o.Filter(true);
  ComPtr<ID3D11ComputeShader> s;
  ComPtr<ID3D11UnorderedAccessView> u[7];
  ComPtr<ID3D11ShaderResourceView> t;
  ComPtr<ID3D11Buffer> b[2];
  ComPtr<ID3D11SamplerState> p;
  r.c->CSGetShader(&s, nullptr, nullptr), r.c->CSGetShaderResources(0, 1, &t), r.c->CSGetConstantBuffers(0, 1, &b[0]), r.c->CSGetConstantBuffers(7, 1, &b[1]), r.c->CSGetSamplers(8, 1, &p);
  bool back = s == o.cs[6] && t == r.mip0 && b[0] == o.b0 && b[1] == o.b7 && p == r.samp;
  for (int i = 0; i < 7; ++i) r.c->CSGetUnorderedAccessViews(i, 1, &u[i]), back = back && u[i].Get() == (i ? nullptr : r.uav[7].Get());
  Check(r.ran == 1 && back, "cube one dispatch: seven passes are one dispatch, DCS's bindings are back behind it");
  // a run that stops: what came is there before DCS's next pass, the rest is untouched, and a cube bound to be drawn from stays bound
  {
    r.Fill(5), o.Filter(false, 3);
    const auto want = r.Read();
    r.Fill(5), o.Filter(true, 3);
    ID3D11UnorderedAccessView* no = nullptr;
    r.c->CSSetUnorderedAccessViews(0, 1, &no, nullptr);
    r.c->PSSetShaderResources(4, 1, r.allMips.GetAddressOf());
    co::OnPass();
    ComPtr<ID3D11ShaderResourceView> ps;
    r.c->PSGetShaderResources(4, 1, &ps);
    ID3D11ShaderResourceView* none = nullptr;
    r.c->PSSetShaderResources(4, 1, &none);
    Check(want == r.Read() && ps == r.allMips && co::g_lost == 1 && !cubemerge::g_held.n, "cube one dispatch: a run that stops: the passes that came are run before DCS's next pass, nothing else");
    r.Fill(5), o.Filter(true, 3);
    r.c->CSSetUnorderedAccessViews(0, 1, r.otherUav2.GetAddressOf(), nullptr);
    r.Set(r.foreign.Get(), true), r.Go(r.foreign.Get(), 1, 1, 1, true);
    Check(want == r.Read() && co::g_broken == 1 && !cubemerge::g_held.n, "cube one dispatch: another dispatch in the middle: what is held runs before it");
  }
  // the check again while in use
  co::g_tries = co::kRecheck - 1;
  const uint64_t n = co::g_checks;
  same = o.Same(300), same = o.Same(301) && same;
  Check(same && co::g_checks == n + 1 && !co::g_dead, "cube one dispatch: checked again every so often");
  co::g_tries = co::kRecheck - 1;
  o.Same(302, o.odd.Get()), same = o.Same(303, o.odd.Get());
  Check(same && co::g_dead && co::g_differ, "cube one dispatch: another filter of DCS's in mid-session: found at the next check, DCS's passes from there");
  // two last bits in one pass: DCS's cube format hides it from most texels, the check does not
  One::Fresh();
  same = o.Checked(o.odd.Get());
  printf("     %s\n", co::Verdict().c_str());
  Check(same && co::g_dead && !co::g_overlapped && co::g_differ > 6 * 16 * 16 / 2, "cube one dispatch: the last bits differ in one pass: never used");
  One::Fresh();
  o.Checked(), o.Times(70, 71), same = o.Same(1);
  Check(same && co::g_dead && !co::g_overlapped, "cube one dispatch: no faster on this GPU: DCS's passes");
  // not DCS's constants
  One::Fresh();
  co::g_phase = co::kInUse;
  r.Fill(1), r.c->CSSetConstantBuffers(7, 1, r.cb.GetAddressOf()), r.ran = 0, r.Filter(true);
  Check(r.ran == 7 && co::g_refused && !co::g_overlapped && !cubemerge::g_held.n, "cube one dispatch: other constants than DCS's filter: its passes as they come");
  One::Fresh();
  co::g_mode = 0, co::g_way = co::kUndecided;
  r.c->ClearState();
  cubemerge::Release();
}

void Run() {
  const bool hw = getenv("QV_CUBE_HW") != nullptr;
  Rig r;
  if (!r.Make(hw)) return QvSkip("cube overlap: no device\n");
  Rig::Now() = &r;
  if (hw) {
    const char* no = co::LoadNv();
    Check(!no, "cube overlap: NvAPI's overlap calls are there");
    if (no) return;
  } else {
    co::g_begin = &Begin, co::g_end = &End;
  }
  Reset();
  int bad = 0;
  const int rounds = hw ? 300 : 6;
  for (int i = 0; i < rounds; ++i) {
    r.Fill(i), r.Filter(false);
    const auto a = r.Read();
    r.Fill(i), r.Filter(true);
    bad += a.empty() || a != r.Read();
  }
  printf("     cube overlap: %d rounds, %d differ; %llu runs, %llu overlapped\n", rounds, bad, static_cast<unsigned long long>(co::g_runs.load()), static_cast<unsigned long long>(co::g_overlapped.load()));
  Check(!bad && co::g_runs == uint64_t(rounds) && co::g_overlapped == uint64_t(rounds) && !co::g_dead && !co::g_refused, "cube overlap: every run overlapped, the same bytes as DCS's way");
  if (hw) {
    co::g_mode = 0, co::g_begin = nullptr, co::g_end = nullptr;
    return;
  }
  Check(g_begins == rounds && g_ends == rounds && !g_openNow && r.openAt[0] == 0 && r.openAt[1] == 1 && r.openAt[6] == 1, "cube overlap: open from behind the first pass to behind the seventh, once a run");

  // What does not fit: closed before that dispatch, the rest is DCS's.
  const auto odd = [&](const char* what, int at, const std::function<void()>& f, int openThere) {
    Reset();
    r.Fill(77), r.Filter(true, at, f);
    r.c->CSSetShaderResources(0, 1, r.mip0.GetAddressOf());
    ID3D11UnorderedAccessView* no[2] = {};
    r.c->CSSetUnorderedAccessViews(0, 2, no, nullptr);
    char b[200];
    snprintf(b, sizeof(b), "cube overlap: %s: not overlapped from there", what);
    Check(!g_openNow && g_begins == g_ends && r.openAt[at] == openThere && !co::g_runs, b);
  };
  odd("the whole cube bound to read", 0, [&] { r.c->CSSetShaderResources(0, 1, r.allMips.GetAddressOf()); }, 0);
  odd("later mips bound to read in the third pass", 2, [&] { r.c->CSSetShaderResources(5, 1, r.lateMips.GetAddressOf()); }, 0);
  {
    ID3D11ShaderResourceView* no = nullptr;
    r.c->CSSetShaderResources(5, 1, &no);
  }
  odd("mip 0 read as an array", 0, [&] { r.c->CSSetShaderResources(0, 1, r.array0.GetAddressOf()); }, 0);
  odd("another texture's mip", 1, [&] { r.c->CSSetUnorderedAccessViews(0, 1, r.otherUav2.GetAddressOf(), nullptr); }, 0);
  odd("another mip than the next", 3, [&] { r.c->CSSetUnorderedAccessViews(0, 1, r.uav[2].GetAddressOf(), nullptr); }, 0);
  odd("a second UAV", 4, [&] { r.c->CSSetUnorderedAccessViews(1, 1, r.otherUav2.GetAddressOf(), nullptr); }, 0);

  // A dispatch of something else in the middle, and a run that just stops: the binds that follow end it.
  Reset();
  r.Fill(5), r.Filter(true, -1, {}, 3);
  Check(g_openNow == 1, "cube overlap: (three passes in: open)");
  r.c->CSSetUnorderedAccessViews(0, 1, r.otherUav2.GetAddressOf(), nullptr);
  r.Set(r.foreign.Get(), true), r.ran = 0, r.Go(r.foreign.Get(), 1, 1, 1, true);
  Check(!g_openNow && r.openAt[0] == 0 && co::g_broken == 1, "cube overlap: another dispatch in the middle: closed before it runs");
  r.Fill(5), r.Filter(true, -1, {}, 6);
  for (int i = 0; i < 5; ++i) r.Set(r.foreign.Get(), true);
  Check(!g_openNow && co::g_broken == 2 && !co::g_dead, "cube overlap: a run that stops: closed by the binds that follow, no dispatch needed");
  // off in the middle: the run ends itself, the next one is DCS's
  r.Fill(5), r.Filter(true, 4, [&] { co::g_mode = 0; });
  Check(!g_openNow && co::g_runs == 1, "cube overlap: turned off in the middle of a run: that run closes as ever");
  r.Fill(5), r.Filter(true);
  Check(co::g_runs == 1 && !g_openNow, "cube overlap: off: every pass is DCS's");
  co::g_mode = 1;
  r.Fill(5), r.Filter(true, -1, {}, 2), r.Set(r.foreign.Get(), true), r.Go(r.foreign.Get(), 1, 1, 1, true);
  Check(!co::g_dead && co::g_broken == 3, "cube overlap: a few runs that do not finish: it stays on");
  // the hooks gone in the middle (d3d11 rewrote its table): nothing of ours is called any more until DCS's next pass
  r.Fill(5), r.Filter(true, -1, {}, 4);
  Check(g_openNow == 1, "cube overlap: (four passes in, the hooks gone: open)");
  std::thread([] { co::OnPass(); }).join();
  Check(g_openNow == 1, "cube overlap: a pass of another thread: left alone");
  co::OnPass();
  Check(!g_openNow && co::g_lost == 1 && !co::g_run.at, "cube overlap: DCS's next pass ends it");
  co::OnPass();
  r.Fill(5), r.Filter(true);
  Check(co::g_lost == 1 && co::g_broken == 3 && co::g_runs == 2 && !g_openNow, "cube overlap: the run after it is whole");
  for (int i = 0; i < 16; ++i) r.Fill(5), r.Filter(true, -1, {}, 3), co::OnPass();
  const uint64_t n = co::g_runs;
  r.Fill(5), r.Filter(true);
  Check(co::g_dead && co::g_runs == n && !g_openNow, "cube overlap: a quarter of the runs or more do not finish: off for the session");
  // the environment cube: one pass a frame, DCS's next render pass behind each
  Reset();
  for (int i = 0; i < 50; ++i) r.Fill(i), r.Filter(true, -1, {}, 1), co::OnPass();
  Check(!co::g_dead && co::g_step == 1 && g_begins == 1 && !g_openNow && !co::g_lost && !co::g_broken, "cube overlap: a cube filtered one pass a frame: left to DCS from the second time, no unfinished run");
  co::g_relearn = true;
  r.Fill(5), r.Filter(true);
  Check(co::g_runs == 1 && co::g_overlapped == 1, "cube overlap: ... and forgotten when no run was seen for a while");
  // NvAPI says no
  Reset();
  co::g_begin = +[](IUnknown*) { return -1; };
  r.Fill(5), r.Filter(true);
  Check(co::g_dead && !g_openNow && !g_ends && !co::g_overlapped, "cube overlap: the driver refuses: nothing to close, off for the session");
  // the shaders known, the hook is asked for at their binds only
  Reset();
  co::g_begin = &Begin;
  r.Fill(5), r.Filter(true);
  Check(co::OnSet(r.c.Get(), r.cs[0].Get()) && !co::OnSet(r.c.Get(), r.foreign.Get()), "cube overlap: once known, the hook is kept at the seven shaders' binds only");
  co::g_relearn = true;
  Check(co::OnSet(r.c.Get(), r.foreign.Get()), "cube overlap: no run for a while: it looks at every bind again");
  // measuring: every second run, both timed
  Reset();
  co::g_mode = 2;
  for (int i = 0; i < 40; ++i) r.Fill(i), r.Filter(true), r.Read();
  const std::string l = co::Line(2);
  printf("     %s\n", l.c_str());
  Check(co::g_overlapped == 20 && co::g_runs == 40 && l.find("dcs_n=0") == std::string::npos && l.find("overlap_n=0") == std::string::npos, "cube overlap: measuring: half the runs DCS's way, both timed");
  for (co::Clock& k : co::g_clock) {
    for (auto*& x : k.q)
      if (x) x->Release(), x = nullptr;
    k.busy = false;
  }
  if (co::g_freqQ) co::g_freqQ->Release(), co::g_freqQ = nullptr;
  co::g_freqState = 0, co::g_mode = 0, co::g_begin = nullptr, co::g_end = nullptr, co::g_learnt = false;
  RunOne(r);
  for (co::Clock& k : co::g_clock) {
    for (auto*& x : k.q)
      if (x) x->Release(), x = nullptr;
    k.busy = false;
  }
  if (co::g_freqQ) co::g_freqQ->Release(), co::g_freqQ = nullptr;
  co::g_freqState = 0, co::g_learnt = false;
  Reset(), co::g_mode = 0, co::g_way = co::kUndecided;
  Reset(), co::g_mode = 0;
  // the worker's side: DCS's next render pass closes a run that stops, so nothing starts before that hook is in
  const auto exec = ptiming::g_orig;
  co::g_begin = &Begin, co::g_end = &End;
  ptiming::g_orig = nullptr;
  co::Tick(1, 10, GetTickCount64());
  const bool waits = !co::g_mode;
  ptiming::g_orig = +[](void*, uint64_t) {};
  co::Tick(1, 10, GetTickCount64());
  Check(waits && co::g_mode == 1 && !co::g_dead, "cube overlap: it waits for the render pass hook and starts once that is there");
  co::Tick(0, 10, GetTickCount64());
  co::Shutdown();
  ptiming::g_orig = exec;
  co::g_begin = nullptr, co::g_end = nullptr;
  Reset(), co::g_mode = 0;
}

}  // namespace cubetest
