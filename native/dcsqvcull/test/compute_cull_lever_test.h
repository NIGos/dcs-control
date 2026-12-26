// The compute cull's lever (compute_cull_lever.h, [D3D] ComputeCull=2 / 3) as it runs in DCS: whole frames of four views through
// the pass observer on WARP, the synthetic terrain of compute_cull_test.h. The picture against the same calls without it, over
// many cameras; every way a pooled buffer can be written; every refusal, one at a time; planted faults the live check must
// find; the stop. In QV_CCULL_ONLY=1.
#pragma once

namespace clevertest {
using namespace ccull;
using ccoretest::At;
using ccoretest::SDraw;
using Microsoft::WRL::ComPtr;

const char kUavPs[] = "RWBuffer<uint> u : register(u1); float4 main(float4 c : COLOR0, float4 p : SV_Position, float3 n : TEXCOORD0) : SV_Target { u[0] = 1; return 1; }";
const char kTailVs[] = "float4 main(uint i : SV_VertexID) : SV_Position { return float4(i & 1 ? 0.99 : 0.98, i & 2 ? 0.99 : 0.98, 0.5, 1); }";
const char kTailPs[] = "float4 main() : SV_Target { return 0.5; }";

// DCS's buffer objects and the functions that write them, as empty_item_guard.h hooks them in DCS: its own hooks, over writes made here.
ID3D11DeviceContext* g_dcs = nullptr;
bool g_stands = true;
struct DcsBuf {
  uint8_t head[eiguard::kSbBuf] = {};
  ID3D11Buffer* sb = nullptr;
  ID3D11Buffer* cb = nullptr;
  explicit DcsBuf(ID3D11Buffer* b) : sb(b), cb(b) {}
};
static_assert(offsetof(DcsBuf, sb) == eiguard::kSbBuf && offsetof(DcsBuf, cb) == eiguard::kCbBuf);
ID3D11Buffer* Of(const void* o) { return static_cast<const DcsBuf*>(o)->sb; }
void __fastcall DcsCopy(void*, const void* from, const void* to) { g_dcs->CopyResource(Of(to), Of(from)); }
void SetDcs(ID3D11DeviceContext* c) {
  g_dcs = c;
  eiguard::g_sbUpdate = +[](void* o, uint32_t off, const void* p, int32_t n) -> bool {
    const D3D11_BOX x{off, 0, 0, off + UINT(n), 1, 1};
    return g_dcs->UpdateSubresource(Of(o), 0, &x, p, 0, 0), true;
  };
  eiguard::g_copy = eiguard::g_copyCb = &DcsCopy;
  eiguard::g_copyPart = +[](void*, const void* from, const void* to, int, int, int) { g_dcs->CopySubresourceRegion(Of(to), 0, 0, 0, 0, Of(from), 0, nullptr); };
  eiguard::g_countTo = +[](void* from, const void* to, uint32_t) -> bool { return g_dcs->CopyResource(Of(to), Of(from)), true; };
}
void Put(ID3D11Buffer* b, const void* p, size_t n) {
  DcsBuf o(b);
  eiguard::SbUpdate(&o, 0, p, static_cast<int32_t>(n));
}
const Source kTestSource = {[]() -> std::string { return eiguard::g_also = &Wrote, ""; }, [] { return eiguard::g_also = nullptr, true; }, [] { return g_stands; }};

struct Rig : ccoretest::Scene {
  ComPtr<ID3D11Texture2D> rt[4], ds[4], rst, dst, rstF, dstF;
  ComPtr<ID3D11RenderTargetView> rv[4];
  ComPtr<ID3D11DepthStencilView> dv[4];
  ComPtr<ID3D11VertexShader> tailVs, newVs;    // newVs: the surface's, made before the record
  ComPtr<ID3D11PixelShader> tailPs, uavPs, newPs;
  ComPtr<ID3D11Buffer> tailIb;
  ComPtr<ID3D11DeviceContext1> c1;
  ComPtr<ID3D11DeviceContext> other;           // a deferred context, for lists
  ID3D11VertexShader* useVs = nullptr;
  ID3D11PixelShader* usePs = nullptr;
  int at = -1;                                 // in view atView, before this draw: inside()
  int atView = 0;
  size_t focusDraws = 2;                       // how many of the draws the focus views have
  bool all = false;                            // Differ compares all four views, not the periphery alone
  std::function<void()> inside;
  UploadCapture* capture = nullptr;            // the empty items' upload capture, in at every pass begin

  template <class T>
  void Tag(ComPtr<T>& o, ID3DBlob* b) { TagShader(o.Get(), b->GetBufferPointer(), b->GetBufferSize()); }
  bool Make() {
    if (!Device() || !ccoretest::Synthetic(*this) || !Pipeline(nullptr, 0)) return false;
    c.As(&c1);
    ComPtr<ID3DBlob> v = Comp(ccoretest::kSurfVs, "vs_5_0"), p5 = Comp(ccoretest::kSurfPs, "ps_5_0"), i5 = Comp(ccoretest::kIdPs, "ps_5_0"), u5 = Comp(kUavPs, "ps_5_0"), tv = Comp(kTailVs, "vs_5_0"), tp = Comp(kTailPs, "ps_5_0");
    if (!v || !p5 || !i5 || !u5 || !tv || !tp || !c1) return false;
    d->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &newVs);
    d->CreatePixelShader(p5->GetBufferPointer(), p5->GetBufferSize(), nullptr, &newPs);
    d->CreatePixelShader(u5->GetBufferPointer(), u5->GetBufferSize(), nullptr, &uavPs);
    d->CreateVertexShader(tv->GetBufferPointer(), tv->GetBufferSize(), nullptr, &tailVs);
    d->CreatePixelShader(tp->GetBufferPointer(), tp->GetBufferSize(), nullptr, &tailPs);
    Tag(vs, v.Get()), Tag(ps, p5.Get()), Tag(idPs, i5.Get()), Tag(uavPs, u5.Get()), Tag(tailVs, tv.Get());
    memcpy(g_testVs, static_cast<const uint8_t*>(v->GetBufferPointer()) + 4, 16);
    const uint32_t tri[4] = {0, 1, 2, 0};
    tailIb = Buf(16, D3D11_BIND_INDEX_BUFFER, tri, 0, 0, D3D11_USAGE_IMMUTABLE);
    for (int k = 0; k < 4; ++k) {
      const UINT tw = k < 2 ? w : w * 2;
      D3D11_TEXTURE2D_DESC t{tw, h, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE};
      d->CreateTexture2D(&t, nullptr, &rt[k]);
      t.Format = DXGI_FORMAT_R32G8X24_TYPELESS, t.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
      d->CreateTexture2D(&t, nullptr, &ds[k]);
      D3D11_DEPTH_STENCIL_VIEW_DESC z{DXGI_FORMAT_D32_FLOAT_S8X24_UINT, D3D11_DSV_DIMENSION_TEXTURE2D};
      if (!rt[k] || !ds[k] || FAILED(d->CreateRenderTargetView(rt[k].Get(), nullptr, &rv[k])) || FAILED(d->CreateDepthStencilView(ds[k].Get(), &z, &dv[k]))) return false;
    }
    D3D11_TEXTURE2D_DESC t{w, h, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
    d->CreateTexture2D(&t, nullptr, &rst);
    t.Format = DXGI_FORMAT_R32G8X24_TYPELESS;
    d->CreateTexture2D(&t, nullptr, &dst);
    t.Width = w * 2;
    d->CreateTexture2D(&t, nullptr, &dstF);
    t.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d->CreateTexture2D(&t, nullptr, &rstF);
    D3D11_DEPTH_STENCIL_DESC zs{TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_GREATER, TRUE, 0xff, 0xff};  // the stencil counts what passes
    zs.FrontFace = zs.BackFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_INCR, D3D11_COMPARISON_ALWAYS};
    dss.Reset();
    d->CreateDepthStencilState(&zs, &dss);
    useVs = vs.Get(), usePs = ps.Get();
    d->CreateDeferredContext(0, &other);
    return rst && dst && rstF && dstF && dss && other && tailVs && tailPs && tailIb && uavPs && newVs && newPs;
  }
  void One(const SDraw& x) {
    ID3D11ShaderResourceView* s[2] = {p[x.patch].srv.Get(), p[x.next].srv.Get()};
    c->UpdateSubresource(b0.Get(), 0, nullptr, x.cb, 0, 0), c->VSSetShaderResources(0, 2, s), c->IASetIndexBuffer(p[x.patch].ib.Get(), DXGI_FORMAT_R32_UINT, 0);
    c->DrawIndexed(x.count, 0, 0);
  }
  void Pass(int v, bool observed) {
    if (observed && capture) capture->Arm();
    const float zero[4] = {};
    c->ClearRenderTargetView(rv[v].Get(), zero), c->ClearDepthStencilView(dv[v].Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0, 0);
    // the second eye a little to the side
    uint8_t cam[784];
    memcpy(cam, k11[0], 784);
    for (int k = 0; k < 4; ++k) At(cam, 20, k) += (v & 1 ? .015f : 0) * At(cam, 23, k);
    c->UpdateSubresource(b11.Get(), 0, nullptr, cam, 0, 0);
    const D3D11_VIEWPORT vp{0, 0, float(v < 2 ? w : w * 2), float(h), 0, 1};
    c->RSSetViewports(1, &vp), c->RSSetState(rs.Get()), c->OMSetDepthStencilState(dss.Get(), 0), c->OMSetRenderTargets(1, rv[v].GetAddressOf(), dv[v].Get());
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST), c->IASetInputLayout(nullptr), c->VSSetShader(useVs, nullptr, 0), c->PSSetShader(usePs, nullptr, 0);
    c->VSSetConstantBuffers(0, 1, b0.GetAddressOf()), c->VSSetConstantBuffers(10, 1, b10.GetAddressOf()), c->VSSetConstantBuffers(11, 1, b11.GetAddressOf());
    const auto obs = gbpass::g_obs3.load();
    if (observed && obs) obs(nullptr, nullptr, true);
    for (size_t i = 0; i < draws.size(); ++i) {
      if (v == atView && int(i) == at && inside) inside();
      if (v < 2 || i < focusDraws) One(draws[i]);
    }
    c->VSSetShader(tailVs.Get(), nullptr, 0), c->PSSetShader(tailPs.Get(), nullptr, 0), c->IASetIndexBuffer(tailIb.Get(), DXGI_FORMAT_R32_UINT, 0);
    for (int i = 0; i < 6; ++i) c->DrawIndexed(3, 0, 0);
    if (observed && obs) obs(nullptr, nullptr, false);
  }
  std::vector<uint32_t> Read2() {
    std::vector<uint32_t> o;
    for (int v = 0; v < (all ? 4 : 2); ++v)
      for (auto [a, s, z] : {std::tuple{rt[v].Get(), v < 2 ? rst.Get() : rstF.Get(), false}, std::tuple{ds[v].Get(), v < 2 ? dst.Get() : dstF.Get(), true}}) {
        const UINT n = (v < 2 ? w : w * 2) * (z ? 2 : 1);
        c->CopyResource(s, a);
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(c->Map(s, 0, D3D11_MAP_READ, 0, &m))) return {};
        for (UINT y = 0; y < h; ++y) {
          const auto* r = reinterpret_cast<const uint32_t*>(static_cast<const char*>(m.pData) + size_t(y) * m.RowPitch);
          for (UINT x = 0; x < n; ++x) o.push_back(!z ? r[x] : x & 1 ? r[x] & 0xff : r[x]);
        }
        c->Unmap(s, 0);
      }
    return o;
  }
  std::vector<uint32_t> Frame(bool observed = true, bool read = false) {
    if (observed) perfgov::g_frames.fetch_add(1);
    for (int v = 0; v < 4; ++v) {
      Pass(v, observed);
      if (v & 1) Submit();
    }
    return read ? Read2() : std::vector<uint32_t>{};
  }
  // What DCS and its frame do between the passes that makes d3d11 write its table anew (Present does it as well, and needs a window).
  void Submit() {
    if (!c4) {
      ComPtr<ID3D11Device5> d5;
      if (FAILED(d.As(&d5)) || FAILED(c.As(&c4)) || FAILED(d5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return c->Flush();
    }
    c4->Signal(fence.Get(), ++fenceAt);
  }
  ComPtr<ID3D11DeviceContext4> c4;
  ComPtr<ID3D11Fence> fence;
  UINT64 fenceAt = 0;
  void Wait() {  // the GPU is done: the answers the lever polls for are there
    if (!sync) sync = Buf(16, 0, nullptr, 0, 0, D3D11_USAGE_STAGING);
    D3D11_MAPPED_SUBRESOURCE m{};
    c->CopyResource(sync.Get(), tailIb.Get());
    if (SUCCEEDED(c->Map(sync.Get(), 0, D3D11_MAP_READ, 0, &m))) c->Unmap(sync.Get(), 0);
  }
  ComPtr<ID3D11Buffer> sync;
  void Frames(int n) {
    for (int i = 0; i < n; ++i) Frame(), Wait();
  }
  // The same calls with and without the lever: the words that differ. replaced: how many draws it took over.
  size_t Differ(uint64_t* replaced = nullptr) {
    const uint64_t n0 = g_acc.lev.cut;
    const auto a = Frame(true, true);
    if (replaced) *replaced = g_acc.lev.cut - n0;
    const auto hook = inside;
    inside = nullptr;  // what it wrote is there now
    const auto b = Frame(false, true);
    inside = hook;
    return ccoretest::Diff(a, b);
  }
};

// A real driver writes d3d11's table anew inside calls of its choice: an upload of constants can go unseen then, and that draw or view is
// DCS's own in that frame (2026-12-22, RTX 5090: one of 200 frames). WARP does not.
bool OnGpu() { return getenv("QV_CCULL_HW") != nullptr; }
void See(bool ok, const char* what) {
  Check(ok, what);
  if (!ok) printf("  %s\n  status: %s\n  killed: %s\n", LeverLine(g_acc, "test", 3, 1, 1e9).c_str(), LeverStatus(g_acc).c_str(), g_deadWhy);
}
void Clean() { g_acc = Acc{}; }

// How the bytecode reads: what must be refused is refused, also when it cannot be read.
void Tags(Rig& r) {
  const auto flags = [&](const char* s, const char* prof) {
    const auto b = r.Comp(s, prof);
    return b ? FlagsOf(static_cast<const uint8_t*>(b->GetBufferPointer()), b->GetBufferSize()) : ~0u;
  };
  Check(flags(ccoretest::kSurfPs, "ps_5_0") == 0 && flags(ccoretest::kSurfPs, "ps_4_0") == 0 && flags(ccoretest::kSurfVs, "vs_5_0") == 0, "ccull lever tag: plain shaders: nothing against them");
  Check(flags(ccoretest::kIdPs, "ps_5_0") == kTPrimitiveId && flags(ccoretest::kIdPs, "ps_4_0") == kTPrimitiveId, "ccull lever tag: a pixel shader that reads the triangle's number is known");
  Check(flags(kUavPs, "ps_5_0") == kTUav, "ccull lever tag: a typed UAV is known");
  Check(flags("RWByteAddressBuffer u : register(u1); float4 main() : SV_Target { u.Store(0, 1); return 1; }", "ps_5_0") == kTUav &&
            flags("RWStructuredBuffer<uint> u : register(u1); float4 main() : SV_Target { u[0] = 1; return 1; }", "ps_5_0") == kTUav,
        "ccull lever tag: raw and structured UAVs are known");
  Check(flags("static const float4 k[4] = {{1,2,3,4},{5,6,7,8},{2,3,4,5},{6,7,8,9}}; RWBuffer<uint> u : register(u1); float4 main(float4 p : SV_Position) : SV_Target { u[0] = 1; return k[(uint)p.x & 3]; }", "ps_5_0") == kTUav,
        "ccull lever tag: a UAV beside a table of constants is known");
  const auto b = r.Comp(ccoretest::kSurfPs, "ps_5_0");
  std::vector<uint8_t> cut(static_cast<const uint8_t*>(b->GetBufferPointer()), static_cast<const uint8_t*>(b->GetBufferPointer()) + b->GetBufferSize());
  uint32_t o = 0, n = 0;
  bbpk::FindChunk(cut.data(), cut.size(), bbpk::FourCC('S', 'H', 'E', 'X'), &o, &n);
  uint32_t t;
  memcpy(&t, &cut[o + 8], 4), t |= 0x7f000000, memcpy(&cut[o + 8], &t, 4);
  Check((FlagsOf(cut.data(), cut.size()) & kTUnread) && (FlagsOf(cut.data(), 40) & kTUnread), "ccull lever tag: bytecode that does not read to its end is refused");
  {  // what the device's creation hook calls (early_shaders.h H_CreateVs)
    ComPtr<ID3D11VertexShader> made;
    const auto v = r.Comp(ccoretest::kSurfVs, "vs_5_0");
    r.d->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &made);
    ShaderTag x{};
    const bool before = ReadTag(made.Get(), x);
    const auto was = eshd::g_createTag.exchange(&TagShader);
    eshd::NoteCreated(made.Get(), v->GetBufferPointer(), v->GetBufferSize());
    eshd::g_createTag = was;
    Check(!before && ReadTag(made.Get(), x) && !memcmp(x.hash, g_testVs, 16) && !x.flags, "ccull lever tag: the creation record puts it on");
  }
  ShaderTag a{}, none{};
  Check(ReadTag(r.vs.Get(), a) && !memcmp(a.hash, g_testVs, 16) && !ReadTag(r.newVs.Get(), none), "ccull lever tag: on the object it was put on, not on another of the same code");
}

void Start(Rig& r, const char* plant = nullptr) {
  const std::string why = Install(r.d.Get(), false);
  const char* no = why.empty() ? StartLever(48ull << 20, plant) : why.c_str();
  if (no) printf("  %s\n", no);
  Check(!no, "ccull lever: observer and lever start");
}
void Stop() {
  Uninstall();
  StopLever();
}
void Alive() { g_dead = false, g_deadWhy[0] = 0; }

void Images(Rig& r) {
  const std::vector<SDraw> was = r.draws;
  ccoretest::Rand u;
  Clean();
  const int cams = getenv("QV_CCULL_CAMS") ? atoi(getenv("QV_CCULL_CAMS")) : 30;
  int bad = 0;
  uint64_t cut = 0;
  for (int k = 0; k < cams; ++k) {
    ccoretest::Aim(r, u, k, was);
    r.Frames(8);  // a new world's constants are known in the next frame; boxes after a gap a few later
    uint64_t n = 0;
    bad += r.Differ(&n) != 0, cut += n;
  }
  r.draws = was;
  printf("     lever: %d frames, %d differ; %.1f draws a frame replaced\n     %s\n", cams, bad, double(cut) / cams, LeverLine(g_acc, "test", 3, 1, 1e9).c_str());
  See(!bad && !g_dead.load(), "ccull lever: colour, depth and stencil are the same bits as without it, whatever the camera");
  const uint64_t all = uint64_t(cams) * 16;
  See((cut == all || (OnGpu() && cut <= all && cut * 100 >= all * 97)) && g_acc.lev.sampledTris && g_acc.lev.sampledLeft * 2 < g_acc.lev.sampledTris, "ccull lever: in every frame all large draws of both views come from the cull, and most triangles are gone");
}

// The default ini: EmptyItemSkip's upload capture holds the upload entry at every pass begin (flight of 2026-12-23: every window refused).
void Captured(Rig& r) {
  UploadCapture cap(r.c.Get());
  uint64_t seen = 0;
  UploadCapture::see = [&](ID3D11Resource* b, const void*) { seen += b == r.b0.Get(); };
  r.capture = &cap;
  r.Frames(8);
  Clean();
  int bad = 0;
  uint64_t cut = 0;
  for (int i = 0; i < 6; ++i) {
    uint64_t n = 0;
    bad += r.Differ(&n) != 0, cut += n;
  }
  r.capture = nullptr;
  See(!bad && !g_dead.load() && !g_acc.taken && seen && (cut == 6 * 16 || (OnGpu() && cut >= 6 * 16 * 9 / 10)),
      "ccull lever: with the empty items' upload capture in the table every large draw still comes from the cull, same bits");
}

// A list longer than one cull has room for: it is culled in parts, in the draws' order. Same picture, every draw still replaced.
void Batches(Rig& r) {
  const std::vector<SDraw> was = r.draws;
  Stop();
  const std::string why = Install(r.d.Get(), false);
  Check(why.empty() && !StartLever(11ull << 20), "ccull lever parts: a small memory is made");
  const uint32_t one = (r.draws[0].count / 3 + 255) / 256, room = g_core.load() ? g_core.load()->Room().view : 0;
  Check(room >= one && room < one * 8, "ccull lever parts: a view's eight patches do not fit one cull");
  ccoretest::Rand u;
  int bad = 0, part = 0;
  uint64_t cut = 0;
  Clean();
  const int cams = 8;
  for (int k = 0; k < cams; ++k) {
    ccoretest::Aim(r, u, k, was);
    r.Frames(8);
    const LevAcc l = g_acc.lev;
    uint64_t n = 0;
    bad += r.Differ(&n) != 0, cut += n;
    part += g_acc.lev.culls - l.culls == 4 && g_acc.lev.batches - l.batches == 2;
  }
  See(!bad && cut == uint64_t(cams) * 16 && part == cams && !g_acc.lev.coreNo && !g_dead.load(), "ccull lever parts: two culls a view, the same bits, no draw lost");
  // The order changes from one frame to the next: a draw of the first part behind one of the second stays DCS's.
  const std::vector<SDraw> now = r.draws;
  std::swap(r.draws[1], r.draws[7]);
  uint64_t n = 0, m = 0;
  size_t diff = r.Differ(&n);
  See(!diff && n > 0 && n < 16 && g_acc.lev.culls, "ccull lever parts: another order: the same bits, some draws DCS's own");
  diff = r.Differ(&m);
  See(!diff && m == 16, "ccull lever parts: ... and the next frame has the new order");
  // The check compares draws of either part.
  g_checkEvery = 1;
  r.Frames(40);
  g_checkEvery = 0;
  r.Frames(6);
  See(g_acc.lev.checks > 8 && !g_dead.load(), "ccull lever parts: the live check finds no difference");
  r.draws = was;
  Stop(), Start(r);
}

// A pooled vertex buffer written by every call that can, between two draws of a view that is culled already. The picture must
// be the new content's; the patch is DCS's draw then.
void Writes(Rig& r) {
  ccoretest::SPatch& q = r.p[r.draws[5].patch];
  const auto moved = [&](float by) {
    std::vector<ccoretest::Vtx> v = q.v;
    for (auto& x : v) x.P[1] += by * std::sin(x.P[0] * .05f);
    return v;
  };
  const auto src = [&](float by) { return r.Buf(q.v.size() * 36, D3D11_BIND_SHADER_RESOURCE, moved(by).data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 36); };
  const auto bytes = static_cast<UINT>(q.v.size() * 36);
  std::vector<ccoretest::Vtx> content;
  ComPtr<ID3D11Buffer> from;
  struct W {
    const char* name;
    void (*f)(DcsBuf& from, DcsBuf& to, const void* p, int32_t n);
    bool all;  // every box goes
  };
  const W ways[] = {
      {"DCS's update", [](DcsBuf&, DcsBuf& to, const void* p, int32_t n) { eiguard::SbUpdate(&to, 0, p, n); }, false},
      {"DCS's copy", [](DcsBuf& f, DcsBuf& to, const void*, int32_t) { eiguard::Copy(nullptr, &f, &to); }, false},
      {"DCS's copy of a part", [](DcsBuf& f, DcsBuf& to, const void*, int32_t) { eiguard::CopyPart(nullptr, &f, &to, 0, 0, 0); }, false},
      {"DCS's copy of a count", [](DcsBuf& f, DcsBuf& to, const void*, int32_t) { eiguard::CountTo(&f, &to, 0); }, false},
      {"DCS's update on another thread", [](DcsBuf&, DcsBuf& to, const void* p, int32_t n) { std::thread([&] { eiguard::SbUpdate(&to, 0, p, n); }).join(); }, true},
  };
  float by = 30;
  for (const W& x : ways) {
    for (Boxed& b : g_box) b.rewrites = 0;
    r.Frames(8);
    Clean();
    by += 7, content = moved(by), from = src(by);
    r.at = 5;
    uint64_t n = 0;
    const uint64_t ep = g_epoch.load();
    r.inside = [&] {
      DcsBuf f(from.Get()), to(q.vb.Get());
      x.f(f, to, content.data(), static_cast<int32_t>(bytes));
    };
    const size_t diff = r.Differ(&n);
    r.inside = nullptr;
    const bool saw = x.all ? g_epoch.load() != ep : g_acc.lev.writes >= 1 && g_epoch.load() == ep;
    char what[160];
    snprintf(what, sizeof(what), "ccull lever write: %s: seen, the draws behind it are right, %llu still replaced", x.name, static_cast<unsigned long long>(n));
    See(!diff && saw && n >= 5 && n < 16 && !g_dead.load(), what);
    r.Frames(8);
    uint64_t back = 0;
    See(!r.Differ(&back) && back <= 16 && back >= (OnGpu() ? 15u : 16u), "ccull lever write: its boxes are made again from the new content");
  }

  // Between two frames, outside any window.
  for (Boxed& b : g_box) b.rewrites = 0;
  r.Frames(8);
  Clean();
  content = moved(-40);
  Put(q.vb.Get(), content.data(), bytes);
  uint64_t n = 0;
  size_t diff = r.Differ(&n);
  See(!diff && n == 14 && g_acc.lev.writes == 1, "ccull lever write: between the passes: seen as well");

  // The next surface's buffer moves the far vertices too.
  r.Frames(8);
  ccoretest::SPatch& nx = r.p[r.draws[5].next];
  std::vector<ccoretest::Vtx> v2 = nx.v;
  for (auto& v : v2) v.P[1] += 55;
  Clean();
  Put(nx.vb.Get(), v2.data(), v2.size() * 36);
  diff = r.Differ(&n);
  See(!diff && n == 14 && g_acc.lev.writes == 1, "ccull lever write: the next surface's buffer: seen as well");

  // Another thread is still writing: nothing is made from the buffer until it is done.
  Clean();
  std::thread([&] { Wrote(q.vb.Get(), false); }).join();
  r.Frames(8);
  diff = r.Differ(&n);
  const bool held = !diff && n == 14 && g_acc.lev.gaps == 1;
  std::thread([&] { Wrote(q.vb.Get(), true); }).join();
  r.Frames(8);
  See(held && !r.Differ(&n) && n == 16 && g_foreign.empty(), "ccull lever write: another thread writes: that patch is DCS's until it is done, the others come back");

  // A buffer released, and a new one, perhaps at its address.
  r.Frames(8);
  Clean();
  content = moved(60);
  q.srv.Reset(), q.vb.Reset();
  r.c->ClearState(), r.c->Flush();
  q.vb = r.Buf(bytes, D3D11_BIND_SHADER_RESOURCE, content.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 36);
  r.d->CreateShaderResourceView(q.vb.Get(), nullptr, &q.srv);
  diff = r.Differ(&n);
  See(!diff && n == 14, "ccull lever write: released and made anew: not taken for the old one");

  // One DCS keeps rewriting is left to DCS.
  for (int i = 0; i < 6; ++i) {
    r.Frames(6);
    Put(q.vb.Get(), content.data(), bytes);
  }
  r.Frames(6);
  diff = r.Differ(&n);
  See(!diff && n == 14, "ccull lever write: a patch rewritten again and again stays DCS's draw");
  Put(q.vb.Get(), q.v.data(), bytes), Put(nx.vb.Get(), nx.v.data(), nx.v.size() * 36);
  for (Boxed& b : g_box) b.rewrites = 0;
  r.Frames(8);
}

// The observer reads pooled buffers back, one every two seconds, and a changed one ends the lever: only when no write was seen.
void Rereads(Rig& r) {
  ccoretest::SPatch* const q[2] = {&r.p[r.draws[5].patch], &r.p[r.draws[5].next]};  // a re-read takes one of the two
  float by = 0;
  const auto write = [&](auto&& f) {
    ++by;
    for (ccoretest::SPatch* s : q) {
      std::vector<ccoretest::Vtx> v = s->v;
      for (auto& x : v) x.P[1] += by;
      f(s->vb.Get(), v.data(), v.size() * 36);
    }
  };
  // Every pooled buffer is read twice and more.
  const auto reread = [&] {
    const uint64_t to = g_acc.audits + 96;
    for (int i = 0; i < 1200 && g_acc.audits < to; ++i) g_auTick = 0, r.Frame(), r.Wait(), WorkerHash();
    return g_acc.audits >= to;
  };
  const auto lives = [&](bool did, const char* what) {
    See(did && !g_dead.load(), what);
    Alive();
  };
  for (Boxed& b : g_box) b.rewrites = 0;
  r.Frames(8);
  Clean();
  lives(reread() && !g_acc.auditChanged, "ccull lever re-read: nothing written: nothing changed");
  std::thread([&] { write(Put); }).join();
  lives(reread(), "ccull lever re-read: a write on another thread was seen: it goes on");
  bool gone = false;
  for (int i = 0; i < 5 && !(gone = PauseLever()); ++i) r.Frame();
  write(Put);
  lives(gone && reread(), "ccull lever re-read: a write while its memory is given back: no reason to end");
  write(Put);
  const bool again = !StartLever(48ull << 20);
  r.Frames(8);
  lives(again && reread(), "ccull lever re-read: ... nor after its return");
  bool all = true;
  for (int i = 0; i < 6; ++i) {
    write(Put);
    r.Frames(6);
    all = reread() && all;
  }
  uint64_t n = 0;
  const size_t diff = r.Differ(&n);
  lives(all && !diff && n == 14, "ccull lever re-read: a patch rewritten again and again is DCS's draw, the others stay culled");
  // The control: the writes above reach a box, this one is not told to anybody.
  for (Boxed& b : g_box) b.rewrites = 0;
  r.Frames(8);
  const bool before = reread() && !g_dead.load();
  write([&](ID3D11Buffer* b, const void* p, size_t) { r.c->UpdateSubresource(b, 0, nullptr, p, 0, 0); });
  reread();
  See(before && g_dead.load() && strstr(g_deadWhy, "no write was seen"), "ccull lever re-read: a write nobody saw, under a box in use: KILLED");
  r.Frame();
  Alive(), Clean();
  by = -1, write(Put);
  for (Boxed& b : g_box) b.rewrites = 0;
  r.Frames(8);
}

void Refusals(Rig& r) {
  const auto ask = [&](Why w, const char* what) {
    Clean();
    uint64_t n = 0;
    r.Differ(&n);
    See(!n && g_acc.lev.why[w] && !g_dead.load(), what);
  };
  uint64_t n = 0;
  r.useVs = r.newVs.Get();
  ask(kWShaderNew, "ccull lever refuses: a vertex shader made before the record");
  r.useVs = r.vs.Get(), r.usePs = r.newPs.Get();
  ask(kWShaderNew, "ccull lever refuses: a pixel shader made before the record");
  r.usePs = r.idPs.Get();
  ask(kWShaderNo, "ccull lever refuses: a pixel shader that reads the triangle's number");
  r.usePs = r.uavPs.Get();
  ask(kWShaderNo, "ccull lever refuses: a pixel shader with a UAV");
  r.usePs = r.ps.Get();
  uint8_t was[16];
  memcpy(was, g_testVs, 16), memset(g_testVs, 0, 16), DropShaders();
  ask(kWShaderNo, "ccull lever refuses: a vertex shader that is not the terrain surface's");
  memcpy(g_testVs, was, 16), DropShaders();
  r.Frames(8);
  See(!r.Differ(&n) && n == 16, "ccull lever: with the known shaders again it goes on");
  r.Frames(8);

  g_floorTris = 300000;  // the view's list has 262,120
  Clean();
  r.Differ(&n);
  See(!n && g_acc.lev.floor == 2 && !g_acc.lev.culls, "ccull lever: under the floor it steps aside, before any GPU work");
  g_floorTris = 0;

  ComPtr<ID3D11RasterizerState> wire, solid = r.rs;
  D3D11_RASTERIZER_DESC rd{D3D11_FILL_WIREFRAME, D3D11_CULL_NONE};
  rd.DepthClipEnable = TRUE;
  r.d->CreateRasterizerState(&rd, &wire);
  r.rs = wire;
  ask(kWState, "ccull lever refuses: wireframe");
  r.rs = solid;
  // the camera's constants written inside the view
  r.Frames(8);
  Clean();
  r.at = 4;
  uint8_t cam[784];
  r.inside = [&] {
    memcpy(cam, r.k11[0], 784), At(cam, 20, 3) += 3;
    r.c->UpdateSubresource(r.b11.Get(), 0, nullptr, cam, 0, 0);
  };
  const auto a = r.Frame(true, true);
  const uint64_t cut = g_acc.lev.cut;
  g_want = false;
  r.Frames(1);
  const auto b = r.Frame(true, true);
  g_want = true;
  r.inside = nullptr;
  See(!ccoretest::Diff(a, b) && cut == 12 && g_acc.lev.why[kWState], "ccull lever refuses: the camera's constants written after the cull");
  r.Frames(8);

  // ... by DCS's copy, which no entry of the context's table that the observer holds would tell
  Clean();
  ComPtr<ID3D11Buffer> camFrom;
  r.inside = [&] {
    memcpy(cam, r.k11[0], 784), At(cam, 20, 3) += 5;
    camFrom = r.Buf(784, D3D11_BIND_CONSTANT_BUFFER, cam);
    DcsBuf f(camFrom.Get()), to(r.b11.Get());
    eiguard::CopyCb(nullptr, &f, &to);
  };
  const auto a2 = r.Frame(true, true);
  n = g_acc.lev.cut;
  g_want = false;
  r.Frames(1);
  const auto b2 = r.Frame(true, true);
  g_want = true;
  r.inside = nullptr;
  See(!ccoretest::Diff(a2, b2) && n == 12 && g_acc.lev.why[kWState], "ccull lever refuses: the camera's constants copied over after the cull");
  r.Frames(8);

  // Buffers that something else can write.
  D3D11_BUFFER_DESC d{64, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4};
  const auto fixed = [&](auto&& set) {
    D3D11_BUFFER_DESC x = d;
    set(x);
    ComPtr<ID3D11Buffer> o;
    r.d->CreateBuffer(&x, nullptr, &o);
    return o ? int(Fixed(o.Get())) : -1;
  };
  Check(fixed([](auto&) {}) == 1 && fixed([](auto& x) { x.BindFlags |= D3D11_BIND_UNORDERED_ACCESS; }) == 0 &&
            fixed([](auto& x) { x.BindFlags = D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_STREAM_OUTPUT, x.MiscFlags = 0, x.StructureByteStride = 0; }) == 0 &&
            fixed([](auto& x) { x.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, x.MiscFlags = 0, x.StructureByteStride = 0; }) == 0 &&
            fixed([](auto& x) { x.Usage = D3D11_USAGE_DYNAMIC, x.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; }) == 0 && fixed([](auto& x) { x.MiscFlags |= D3D11_RESOURCE_MISC_SHARED; }) <= 0,
        "ccull lever refuses: buffers for UAVs, stream output, targets, the CPU's writes or another process");
}

// The live check: agrees where it must, finds planted faults, and then nothing more is replaced.
void Checks(Rig& r) {
  Clean();
  g_checkEvery = 1;
  size_t bad = 0;
  for (int i = 0; i < 60; ++i) r.Frames(4), bad += r.Differ() != 0;
  See(!bad && g_acc.lev.checks >= 12 && g_acc.lev.controls >= 4 && !g_acc.lev.controlBad && !g_acc.lev.unable && !g_dead.load(),
      "ccull lever check: draws compared, controls between them, none differs, and the picture stays DCS's");
  // written vertices that go unseen
  r.Frames(8);
  g_plantSkip = true;
  for (SDraw& x : r.draws) {
    std::vector<ccoretest::Vtx> t = r.p[x.patch].v;
    for (auto& y : t) y.P[1] += 90;
    Put(r.p[x.patch].vb.Get(), t.data(), t.size() * 36);
  }
  ccoretest::Rand u;
  const std::vector<SDraw> was = r.draws;
  const uint64_t built = g_acc.lev.builds;
  for (int i = 0; i < 40 && !g_dead.load(); ++i) ccoretest::Aim(r, u, i * 3, was), r.Frames(5);
  r.draws = was;
  Check(g_acc.lev.builds == built, "ccull lever check: (the fault is planted: no box was made anew)");
  See(g_dead.load() && strstr(g_deadWhy, "samples differ"), "ccull lever check: boxes older than their vertices: found, KILLED");
  printf("     %s\n", LeverStatus(g_acc).c_str());
  g_plantSkip = false, g_checkEvery = 0;
  Clean();
  uint64_t n = 0;
  r.Frame();
  See(!r.Differ(&n) && !n && g_idle.load(), "ccull lever: killed: DCS's own draws");
  for (SDraw& x : r.draws) Put(r.p[x.patch].vb.Get(), r.p[x.patch].v.data(), r.p[x.patch].v.size() * 36);
  Alive();
}

// [D3D] ComputeCullFocus: the two focus views through the same lever, all four views compared.
void Focus(Rig& r) {
  r.focusDraws = r.draws.size(), r.all = true;
  const std::vector<SDraw> was = r.draws;
  uint64_t n = 0;
  r.Frames(10), Clean();
  size_t diff = r.Differ(&n);
  See(!diff && n == 16 && !g_acc.lev.fWindows && !g_acc.lev.fOffered && FocusLine(g_acc, "test", 1).empty(), "ccull lever focus: the key off: the focus views are DCS's, no window on them");
  g_focusWant = true;
  r.Frames(10);
  ccoretest::Rand u;
  int bad = 0, full = 0;
  uint64_t covered = 0;
  Clean();
  const int cams = 16;
  for (int k = 0; k < cams; ++k) {
    ccoretest::Aim(r, u, k, was);
    r.Frames(8);
    const LevAcc l = g_acc.lev;
    diff = r.Differ(&n);
    bad += diff != 0, full += n == 32 && g_acc.lev.fCut - l.fCut == 16 && g_acc.lev.fCulls - l.fCulls == 2 && g_acc.lev.culls - l.culls == 4;
    r.all = false;
    const size_t half = r.Frame(true, true).size();
    r.all = true;
    const auto p = r.Frame(true, true);
    for (size_t i = half; i < p.size(); ++i) covered += p[i] != 0;
  }
  printf("     focus: %d cameras, %d differ, %d with every large draw of the four views replaced; %llu samples drawn in the focus views\n     %s\n", cams, bad, full, static_cast<unsigned long long>(covered), FocusLine(g_acc, "test", 1).c_str());
  See(!bad && full == cams && covered > 100000 && !g_dead.load(), "ccull lever focus: on: colour, depth and stencil of all four views are the same bits, every large draw from the cull");
  r.draws = was;
  ccoretest::Aim(r, u, 0, was), r.Frames(10);

  bad = 0;
  uint32_t rng = 7;
  for (int i = 0; i < 60; ++i) {
    rng = rng * 1664525 + 1013904223;
    g_focusWant = (rng >> 20) & 1;
    if ((rng >> 24) & 1) r.Frames(1 + (rng >> 26) % 3);
    bad += r.Differ() != 0;
  }
  See(!bad && !g_dead.load(), "ccull lever focus: the key going on and off all the time: the same bits");
  g_focusWant = true;
  r.Frames(70);

  g_focusFloorTris = 300000;  // a view's list has 262,120
  Clean();
  diff = r.Differ(&n);
  See(!diff && n == 16 && g_acc.lev.fFloor == 2 && !g_acc.lev.fCulls && g_acc.lev.culls == 2, "ccull lever focus: under its own floor: the focus views are DCS's, the periphery is culled");
  g_focusFloorTris = 0, g_floorTris = 300000;
  Clean();
  diff = r.Differ(&n);
  See(!diff && n == 16 && g_acc.lev.fCut == 16 && g_acc.lev.floor == 2 && !g_acc.lev.fFloor, "ccull lever focus: the periphery under its floor: only the focus views are culled");
  g_floorTris = 0;

  // A patch written between two draws of a focus view.
  r.Frames(8);
  ccoretest::SPatch& q = r.p[r.draws[5].patch];
  std::vector<ccoretest::Vtx> moved = q.v;
  for (auto& x : moved) x.P[1] += 40 * std::sin(x.P[0] * .05f);
  Clean();
  r.at = 5, r.atView = 2;
  r.inside = [&] { Put(q.vb.Get(), moved.data(), moved.size() * 36); };
  const auto a = r.Frame(true, true);
  n = g_acc.lev.cut;
  Put(q.vb.Get(), q.v.data(), q.v.size() * 36);
  const auto b = r.Frame(false, true);
  r.inside = nullptr;
  See(!ccoretest::Diff(a, b) && n >= 24 && n < 32 && g_acc.lev.writes && !g_dead.load(), "ccull lever focus: a buffer written inside a focus view: the draws behind it are right");
  Put(q.vb.Get(), q.v.data(), q.v.size() * 36);
  for (Boxed& x : g_box) x.rewrites = 0;
  r.Frames(10);

  Clean();
  g_checkEvery = 1;
  bad = 0;
  for (int i = 0; i < 60; ++i) r.Frames(4), bad += r.Differ() != 0;
  g_checkEvery = 0;
  See(!bad && g_acc.lev.checks >= 12 && g_acc.lev.controls >= 4 && !g_acc.lev.controlBad && !g_acc.lev.unable && !g_dead.load(), "ccull lever focus: the live check over targets of both sizes: no difference");
  r.Frames(8);

  // A list in parts, four views.
  Stop();
  const std::string why = Install(r.d.Get(), false);
  Check(why.empty() && !StartLever(11ull << 20), "ccull lever focus: a small memory is made");
  r.Frames(12), Clean();
  diff = r.Differ(&n);
  See(!diff && n == 32 && g_acc.lev.batches == 4 && !g_acc.lev.noRoom, "ccull lever focus: a memory too small for a view: in parts, the same bits, no draw lost");
  Stop(), Start(r);
  r.Frames(10);

  // A fault in the middle of a focus view.
  r.at = 3, r.atView = 2, r.inside = [] { g_tripAt = 1; };
  Clean();
  const auto f = r.Frame(true, true);
  n = g_acc.lev.cut;
  r.inside = nullptr, g_tripAt = 0;
  See(!ccoretest::Diff(f, r.Frame(false, true)) && n >= 19 && n <= 20 && g_dead.load() && strstr(g_deadWhy, "fault"), "ccull lever focus: a fault inside a focus view: DCS's picture, KILLED for every view");
  Alive();

  // A user's default keys: EmptyItemSkip's upload capture holds the upload entry at every pass begin, no fixation depth. HookLean off and on;
  // then d3d11 rewriting its table in the middle of a focus view.
  {
    const uint32_t lean = g_hookLean.load();
    UploadCapture cap(r.c.Get());
    uint64_t seen[2] = {};
    int on = 0;  // 2 after the loop, while the capture still tells
    UploadCapture::see = [&](ID3D11Resource* x, const void*) { seen[on & 1] += x == r.b0.Get(); };
    r.capture = &cap;
    bad = 0, full = 0;
    uint64_t taken = 0, windows = 0;
    for (; on < 2; ++on) {
      SetHookLean(on ? kHlAll : 0);
      r.Frames(10), Clean();
      for (int i = 0; i < 6; ++i) {
        const uint64_t f0 = g_acc.lev.fCut;
        bad += r.Differ(&n) != 0, full += n == 32 && g_acc.lev.fCut - f0 == 16;
      }
      taken += g_acc.taken, windows += g_acc.lev.fWindows;
    }
    printf("     focus, default keys: windows %llu, refused %llu; the capture saw %llu / %llu uploads (HookLean off / on)\n", (unsigned long long)windows, (unsigned long long)taken,
           (unsigned long long)seen[0], (unsigned long long)seen[1]);
    See(!bad && full == 12 && !taken && windows && seen[0] && seen[0] == seen[1] && !g_dead.load(),
        "ccull lever focus: a user's default keys (upload capture in the entry), HookLean off and on: every large draw of the four views from the cull, same bits");
    bad = 0;
    uint64_t some = 0;
    r.at = 4, r.atView = 2, r.inside = [&] { r.c->Flush(); };
    for (int i = 0; i < 12; ++i) SetHookLean(i & 1 ? kHlAll : 0), bad += r.Differ(&n) != 0, some += n;
    r.inside = nullptr, r.capture = nullptr;
    SetHookLean(lean);
    See(!bad && some && !g_dead.load(), "ccull lever focus: ... and with the table rewritten inside a focus view: the same bits");
    r.Frames(10);
  }

  // The stop, with focus windows in use, and the worker's keys.
  r.Frames(10);
  bool gone = false;
  for (int i = 0; i < 5 && !(gone = PauseLever()); ++i) r.Frame();
  Clean();
  diff = r.Differ(&n);
  See(gone && !diff && !n && !g_acc.lev.fWindows && g_views == 2, "ccull lever focus: the lever's memory given back: no window on the focus views either");
  Check(!StartLever(48ull << 20), "ccull lever focus: memory again");
  g_focusWant = false;
  r.atView = 0, r.at = -1, r.focusDraws = 2, r.all = false, r.draws = was;
  r.Frames(10);
}

void Life(Rig& r) {
  uint64_t n = 0;
  r.Frames(10);
  See(!r.Differ(&n) && n == 16, "ccull lever: on again");
  bool gone = false;
  for (int i = 0; i < 5 && !(gone = PauseLever()); ++i) r.Frame();
  See(gone && !g_core.load() && !r.Differ(&n) && !n, "ccull lever: little video memory: everything given back, the observer stays");
  Check(!StartLever(48ull << 20), "ccull lever: memory again: made anew");
  r.Frames(10);
  See(!r.Differ(&n) && n == 16, "ccull lever: ... and it culls");
  // the observer's notes proven wrong once
  ++g_acc.badSrv;
  r.Frame();
  See(!r.Differ(&n) && !n && g_dead.load() && strstr(g_deadWhy, "notes"), "ccull lever: a note that is not what d3d11 has: KILLED");
  Alive(), Clean();
  r.Frames(10);
  // somebody else in the slots of DCS's buffer classes
  g_stands = false;
  r.Frame();
  See(!r.Differ(&n) && !n && g_dead.load() && strstr(g_deadWhy, "buffer classes"), "ccull lever: its writes are not seen any more: KILLED");
  g_stands = true;
  Alive(), Clean();
  r.Frames(10);
  // a fault in the middle of a draw
  r.Frame();
  g_tripAt = 1;
  const size_t diff = r.Differ();
  g_tripAt = 0;
  See(!diff && g_dead.load() && strstr(g_deadWhy, "fault"), "ccull lever: a fault inside: DCS's picture, KILLED");
  Alive();
  Stop();
  void** vt = *reinterpret_cast<void***>(r.c.Get());
  bool clean = true;
  for (int k = 0; k < kSlots; ++k) clean = clean && vt[DcsQv_ContextSlot(kSlotNames[k])] != kHooks[k];
  Check(clean && !g_core.load() && !eiguard::g_also.load() && g_box.empty() && !g_dev, "ccull lever: off: no entry of ours in the table, everything released");
  Check(!r.Differ(&n) && !n, "ccull lever: off: DCS's draws");
  // boxes a tenth too small, from the shader itself
  Start(r, "#define PLANT(e) e*=.9;\n");
  g_checkEvery = 1;
  ccoretest::Rand u;
  const auto was = r.draws;
  for (int i = 0; i < 40 && !g_dead.load(); ++i) {
    ccoretest::Aim(r, u, i * 3, was);
    r.Frames(4);
  }
  r.draws = was;
  g_checkEvery = 0;
  See(g_dead.load(), "ccull lever check: boxes a tenth too small: found, KILLED");
  Stop();
  Alive();
}

void Status() {
  Acc a;
  a.frames = 100;
  const bool unknown = LeverStatus(a).rfind("the views are not told apart (not all four seen yet, ", 0) == 0;
  a.qvFrames = 100;
  Check(unknown && LeverStatus(a) == "no large terrain surface draw in its views", "ccull status: no view known; the views known, but no surface in them");
}

// The worker's side (main/diag.inc CullTick): what takes the lever out, and that it is out then.
void Worker(Rig& r) {
  const Config keep = g_cfg;
  diagw::State& s = diagw::g_s;
  const auto refused = [&](auto&& set) {
    Config c = keep;
    c.rtmEmptySkip2 = c.gapDev = c.d3dMeter = false;
    const bool free = !diagw::CullRefused(c);
    set(c);
    return free && diagw::CullRefused(c);
  };
  Check(refused([](Config& c) { c.rtmEmptySkip2 = true; }), "ccull lever refuses: beside [RtMeasure] EmptySkip2");
  Check(refused([](Config& c) { c.gapDev = true; }), "ccull lever refuses: beside [GapDev]");
  Check(refused([](Config& c) { c.d3dMeter = true; }), "ccull lever refuses: beside [D3D] Meter");
  g_cfg.rtmEmptySkip2 = g_cfg.gapDev = g_cfg.d3dMeter = false;
  const auto running = [&](int mode) {  // as after its start
    Alive();
    Start(r);
    r.Frames(10);
    uint64_t n = 0;
    const bool on = !r.Differ(&n) && n == 16;
    s = diagw::State{};
    s.cull = s.cullLever = s.cullTotals = s.cullRecord = true, s.cullMode = g_cfg.computeCull = mode, s.cullLast = s.cullStart = GetTickCount64();
    s.cullGapSeen = perfmon::g_gapSeq.load(), s.cullMission = perfmon::g_missionEvents.load();
    s.cullGate.on = true;
    return on;
  };
  const auto out = [&] {
    uint64_t n = 0;
    return !s.cull && !g_core.load() && !g_dev && !eiguard::g_also.load() && !r.Differ(&n) && !n;
  };
  bool on = running(2);
  s.cullGate.on = false;
  diagw::CullTick(true);
  Check(on && out(), "ccull lever worker: mode 2 and the GPU does not limit: out, nothing held");
  on = running(3);
  g_cfg.rtmEmptySkip2 = true;
  diagw::CullTick(true);
  g_cfg.rtmEmptySkip2 = false;
  Check(on && out(), "ccull lever worker: a refused key set while it runs: out");
  on = running(3);
  Kill("a test");
  diagw::CullTick(true), diagw::CullTick(true);
  Check(on && out() && s.cullKilled, "ccull lever worker: killed: out, and it stays out");
  on = running(3);
  diagw::CullTick(false);
  Check(on && out(), "ccull lever worker: the key off (or the kill switch): out");
  on = running(3);
  g_cfg.computeCull = 1;
  s.cullRetry = GetTickCount64() + 60000;  // no new start here
  diagw::CullTick(true);
  Check(on && out(), "ccull lever worker: another value: out first");
  static uint64_t freeMb;
  const auto real = diagw::g_cullFree;
  diagw::g_cullFree = +[]() -> uint64_t { return freeMb == ~0ull ? freeMb : freeMb << 20; };
  const auto ticks = [&](uint64_t mb) {  // some of the worker's seconds; is the memory held then
    freeMb = mb;
    for (int i = 0; i < 4; ++i) diagw::CullTick(true), r.Frame();
    return g_core.load() != nullptr;
  };
  on = running(3);
  uint64_t n = 0;
  const bool mid = ticks(1800), low = ticks(1400), still = ticks(1800);
  Check(on && mid && !low && !still && s.cull && s.cullLow && !r.Differ(&n) && !n, "ccull lever worker: under 1.5 GB free its memory is given back, not taken again under 2 GB; the observer stays");
  bool back = ticks(4000);
  r.Frames(8);
  back = back && g_floorTris.load() == 3000000 && !r.Differ(&n) && !n && g_acc.lev.floor;  // this scene is under the default floor
  g_cfg.computeCullFloor = 0;
  back = back && ticks(4000);
  r.Frames(8);
  Check(back && !r.Differ(&n) && n == 16, "ccull lever worker: memory again: it stands aside under the default floor, and culls without one");
  {  // the focus views' key, its floor and its own rest
    r.focusDraws = r.draws.size(), r.all = true;
    g_cfg.computeCullFocus = 1, g_cfg.computeCullFocusFloor = 0;
    ticks(4000), r.Frames(8);
    const bool four = !r.Differ(&n) && n == 32;
    const int logSec = g_cfg.computeCullLogSec;
    g_cfg.computeCullFocusFloor = 2000, g_cfg.computeCullLogSec = 0, g_cfg.computeCull = s.cullMode = 2, s.cullGate.on = true;
    ticks(4000), r.Frames(8), ticks(4000), ticks(4000);
    const bool rests = s.cullFocusRest > GetTickCount64() && s.cullLever && !g_focusWant.load();
    r.Frames(8), Clean();
    const bool two = !r.Differ(&n) && n == 16 && !g_acc.lev.fWindows;
    g_cfg.computeCullLogSec = logSec, g_cfg.computeCullFocus = 0;
    ticks(4000);
    Check(four && rests && two && !s.cullFocusRest && !g_focusWant.load(), "ccull lever worker: ComputeCullFocus: four views; all under their floor: only the focus views rest; the key off: done");
    r.focusDraws = 2, r.all = false, g_cfg.computeCull = s.cullMode = 3;
    r.Frames(8);
  }
  const auto tick = [&](uint64_t mb) { freeMb = mb, diagw::CullTick(true), r.Frame(); };
  tick(1400), tick(1800), tick(1800);
  Check(!g_core.load() && s.cullLow && !s.cullLever, "ccull lever worker: a dip of one second: the pause it began is finished");
  ticks(4000);
  r.Frames(8);
  back = !r.Differ(&n) && n == 16;
  tick(1400), tick(2100), tick(2100);
  r.Frames(10);
  Check(back && !r.Differ(&n) && n == 16, "ccull lever worker: a dip and enough memory the next second: it culls again");
  Check(!ticks(~0ull) && s.cull, "ccull lever worker: free video memory not known: counts as too little");
  diagw::g_cullFree = real;
  diagw::CullTick(false);
  Check(out(), "ccull lever worker: ... and off");
  s = diagw::State{};
  g_cfg = keep;
  Alive();
}

void Run() {
  const DWORD top = ptiming::g_topTid.load();
  ptiming::g_topTid = GetCurrentThreadId();
  {
    Rig r;
    if (!r.Make()) return Check(false, "ccull lever: the scene on this device");
    ccoretest::Rand u;
    const auto was = r.draws;
    Tags(r);
    if (!cculltest::Filter(r.c.Get(), true)) return Check(false, "ccull lever: the split filter hooks the test context");
    Alive();
    Status();
    g_floorTris = 0, g_checkEvery = 0;
    SetDcs(r.c.Get());
    g_source = &kTestSource;
    Start(r);
    ccoretest::Aim(r, u, 0, was);
    r.Frames(12);
    See(g_acc.lev.cut > 0, "ccull lever: draws are replaced");
    Images(r);
    r.draws = was;
    ccoretest::Aim(r, u, 0, was);
    Captured(r);
    r.draws = was;
    Batches(r);
    r.draws = was;
    ccoretest::Aim(r, u, 0, was);
    r.Frames(10);
    Writes(r);
    Rereads(r);
    Refusals(r);
    Checks(r);
    Focus(r);
    Life(r);
    r.draws = was;
    ccoretest::Aim(r, u, 0, was);
    Worker(r);
    g_source = &kSource;
    cculltest::Filter(r.c.Get(), false);
    memset(g_testVs, 0, 16);
  }
  ptiming::g_topTid = top;
}
}  // namespace clevertest
