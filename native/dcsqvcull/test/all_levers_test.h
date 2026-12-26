// Every lever a new 0.8 user gets, at once, on one WARP device: whole frames of four views through the real pass hook, the
// synthetic terrain and forest in the same G-buffer passes, the cockpit cube's filter, the grass and clear kernels, the empty
// terrain items with their view part, the water passes. Events come in random order: camera, mission, another resolution, keys
// off and on, little video memory, TreesByLimit, d3d11's table written anew in the middle of a pass, pooled buffers written.
// Every frame is drawn a second time by the same calls without the levers: the same bits, always. A fixed seed
// (QV_ALL080_SEED, QV_ALL080_FRAMES for longer runs). Then faults are planted that the comparison must see; 48 missions, after which no
// more objects and entries may be held than after 24; creations refused at random (QV_ALL080_TIGHT frames), as with no video memory left;
// and every creation, map and query refused, as with the card lost. First the two GPU gates in a closed loop. Three groups, each on a
// scene of its own from the same seed: the gates and the random frames; the planted faults and the missions; the refusals.
// Of the levers behind 0.8 also: BillboardSmallMeshes (a batch of eight-vertex trees), ComputeCullFocus (the focus views' targets are compared too),
// HookLean, EmptyItemSkipVert and EmptyItemSkipCascade (one list, a view's or a cascade's camera in turn). Not reached here:
// speedtree4.1's own shaders (tree_cull_test.h has them), HookLean's part under fixation depth (kHlChain; its own suite), the third class's slot in
// DCS's module, the keys' way from the ini.
// Not in it: the symbology export with the visor search (visor_test.h), PayloadLean, StreamDedupe's own work, EmptyItemSkip's proof.
#pragma once

namespace alltest {
namespace ei = eiskiptest;
namespace co = cubeov;
namespace ev = eiskiptest::vert;
using Microsoft::WRL::ComPtr;

struct World {
  tculltest::Rig g;
  std::unique_ptr<tculltest::Forest> f;
  clevertest::Rig t;
  cubetest::Rig cube;
  std::unique_ptr<cubetest::One> one;
  shfasttest::GrassInputs grass;
  ID3D11ComputeShader *grassCs = nullptr, *clearCs = nullptr;
  chainfast::TBuf clearBuf;
  std::vector<ccoretest::SDraw> home;
  std::unique_ptr<UploadCapture> cap;
  ccoretest::Rand u;  // the terrain's cameras
  std::mt19937 r{1};

  // the frame that is drawn: the same for both ways
  struct Scene {
    bool wall = true;
    int treeAt[tculltest::kBatches] = {}, tableAt = -1, tableHow = 0, writeAt = -1, itemsAt = 0;
    float eye = .015f;
    bool cube = false, compute = false, submit = false, between = false;
    bool focus = true;  // the focus views draw the whole terrain, and are compared
    int tableView = 0;
    size_t grassCase = 0;
  } s;
  ComPtr<ID3D11Texture2D> frt[6], frs[6], fds;  // the focus views' own targets, 120 wider
  ComPtr<ID3D11RenderTargetView> frtv[6];
  uint64_t eight = 0;  // batches of eight-vertex trees that were packed
  std::function<void()> write;  // before the first draw of a patch: its new content
  bool observed = false, itemsOn = false;
  shfasttest::GrassOut out;
  ID3D11DeviceContext* c = nullptr;
};
World* W = nullptr;
// vtables of passes that are no water: w1test's own tag
w1test::FakePass g_pCompute{&w1test::g_vtTag[0], 0, {}}, g_pParse{&w1test::g_vtTag[0], 0, {}};
int g_view = 0;

void TerrainState(int v) {
  clevertest::Rig& t = W->t;
  ID3D11DeviceContext* c = W->c;
  c->OMSetDepthStencilState(t.dss.Get(), 0);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST), c->IASetInputLayout(nullptr), c->VSSetShader(t.useVs, nullptr, 0), c->PSSetShader(t.usePs, nullptr, 0);
  c->VSSetConstantBuffers(0, 1, t.b0.GetAddressOf()), c->VSSetConstantBuffers(10, 1, t.b10.GetAddressOf()), c->VSSetConstantBuffers(11, 1, t.b11.GetAddressOf());
}
void TableAnew(int how) {
  if (how == 0) return W->c->Flush();
  W->t.Submit();
}
// DCS's terrain items: their own targets and state, and back.
void Items(int v) {
  if (!W->observed || !W->itemsOn) return;
  ID3D11DeviceContext* c = W->c;
  ComPtr<ID3D11DepthStencilView> z;
  ID3D11RenderTargetView* rt[8] = {};
  c->OMGetRenderTargets(8, rt, &z);
  c->OMSetRenderTargets(1, &ei::rig::g.rtv[0], ei::g_dsv);
  ei::Terr();
  c->OMSetRenderTargets(8, rt, z.Get());
  for (auto* x : rt)
    if (x) x->Release();
  const D3D11_VIEWPORT vp{0, 0, static_cast<float>(v < 2 ? W->f->W : W->f->W + 120), static_cast<float>(W->f->H), 0, 1};
  c->RSSetViewports(1, &vp), c->RSSetState(W->t.rs.Get()), c->OMSetBlendState(nullptr, nullptr, ~0u);
}
void Trees(int v, UINT b) {
  tculltest::Forest& f = *W->f;
  ID3D11DeviceContext* c = W->c;
  f.State(v);
  const UINT first = 0, nc = 48, stride = 72, o = 0;
  c->IASetVertexBuffers(0, 1, &f.vb[b], &stride, &o), c->IASetIndexBuffer(f.Ib(b), DXGI_FORMAT_R32_UINT, 0);
  f.c1->VSSetConstantBuffers1(0, 1, &f.cb0[b], &first, &nc);
  const std::vector<uint64_t> was = f.Bound();
  const uint64_t packed = bbpk::c_packed.load();
  c->DrawIndexedInstancedIndirect(f.args[v & 1], b * 20);
  if (f.Nv(b) == 8) W->eight += bbpk::c_packed.load() - packed;
  if (f.Bound() != was) f.stateKept = false;
}
void DrawView(int v) {
  World& w = *W;
  clevertest::Rig& t = w.t;
  tculltest::Forest& f = *w.f;
  ID3D11DeviceContext* c = w.c;
  f.Wall(v);
  if (v >= 2) {
    ID3D11RenderTargetView* rt[6] = {};
    const float zero[4] = {};
    for (int i = 0; i < f.nrt; ++i) rt[i] = w.frtv[i].Get(), c->ClearRenderTargetView(rt[i], zero);
    c->OMSetRenderTargets(f.nrt, rt, f.dsv[v]);
  }
  if (!w.s.wall) c->ClearDepthStencilView(f.dsv[v], D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0, 0xc2);
  uint8_t cam[784];
  memcpy(cam, t.k11[0], 784);
  for (int k = 0; k < 4; ++k) ccoretest::At(cam, 20, k) += (v & 1 ? w.s.eye : 0) * ccoretest::At(cam, 23, k);
  c->UpdateSubresource(t.b11.Get(), 0, nullptr, cam, 0, 0);
  c->RSSetState(t.rs.Get());
  TerrainState(v);
  const auto obs = gbpass::g_obs3.load();
  if (w.observed && obs) obs(nullptr, nullptr, true);
  const int n = static_cast<int>(t.draws.size());
  for (int i = 0; i <= n; ++i) {
    bool other = false;
    for (UINT b = 0; b < f.nb; ++b)
      if (w.s.treeAt[b] == i && (v < 2 || b == f.nb - 1)) Trees(v, b), other = true;
    if (i == w.s.itemsAt && !v) Items(v), other = true;
    if (other) c->RSSetState(t.rs.Get()), TerrainState(v);
    if (i == n) break;
    if (i == w.s.tableAt && v == w.s.tableView) TableAnew(w.s.tableHow & 1);
    if (!v && i == w.s.writeAt && w.observed && w.write) w.write();
    if (v < 2 || i < 2 || w.s.focus) t.One(t.draws[i]);
  }
  c->VSSetShader(t.tailVs.Get(), nullptr, 0), c->PSSetShader(t.tailPs.Get(), nullptr, 0), c->IASetIndexBuffer(t.tailIb.Get(), DXGI_FORMAT_R32_UINT, 0);
  for (int i = 0; i < 6; ++i) c->DrawIndexed(3, 0, 0);
  if (w.observed && obs) obs(nullptr, nullptr, false);
}
void Compute() {
  World& w = *W;
  ID3D11DeviceContext* c = w.c;
  ID3D11UnorderedAccessView* none[8] = {};
  c->CSSetUnorderedAccessViews(0, 8, none, nullptr);  // the forest's
  if (w.s.cube) w.cube.Fill(static_cast<UINT>(w.s.grassCase) + 3), w.one->Filter(false);
  if (!w.s.compute) return;
  shfasttest::BindGrass(c, w.grassCs, w.grass, w.s.grassCase, w.out);
  c->Dispatch(1, 1, 1);
  const UINT junk[4] = {9, 9, 9, 9};
  c->ClearUnorderedAccessViewUint(w.clearBuf.uav, junk);
  ID3D11UnorderedAccessView* uu[3] = {w.clearBuf.uav, nullptr, nullptr};
  c->CSSetShader(w.clearCs, nullptr, 0), c->CSSetUnorderedAccessViews(0, 3, uu, nullptr);
  c->Dispatch(19527, 1, 1);
  uu[0] = nullptr;
  c->CSSetUnorderedAccessViews(0, 3, uu, nullptr), c->CSSetShader(nullptr, nullptr, 0);
}
void __fastcall Exec(void* pass, uint64_t frame) {
  if (pass == &W->f->gb) return DrawView(g_view);
  if (pass == &g_pCompute) return Compute();
  if (pass == &g_pParse) {
    if (W->observed && W->itemsOn) ei::Chain();
    return;
  }
  w1test::FakeExec(pass, frame);
}
// Video memory runs out: while a lever is at work, one creation in g_refuse fails (0: none does).
int g_refuse = 0;
bool g_inLever = false;
uint64_t g_refused = 0;
struct Lever {
  const bool was = g_inLever;
  Lever() { g_inLever = true; }
  ~Lever() { g_inLever = was; }
};
bool Refused() { return g_refuse && g_inLever && W->r() % static_cast<unsigned>(g_refuse) == 0 && ++g_refused; }
template <int kSlot, class... A>
struct Refuse {
  using Fn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, A...);
  static inline Fn orig = nullptr;
  static HRESULT STDMETHODCALLTYPE Hook(ID3D11Device* d, A... a) { return Refused() ? E_OUTOFMEMORY : orig(d, a...); }
  static void Put(ID3D11Device* d, bool in) {
    void** const at = *reinterpret_cast<void***>(d) + kSlot;
    DWORD was = 0;
    VirtualProtect(at, 8, PAGE_READWRITE, &was);
    if (in) orig = reinterpret_cast<Fn>(*at), *at = reinterpret_cast<void*>(&Hook);
    else *at = reinterpret_cast<void*>(orig);
    VirtualProtect(at, 8, was, &was);
  }
};
void Refusing(ID3D11Device* d, bool in) {
  Refuse<3, const D3D11_BUFFER_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Buffer**>::Put(d, in);
  Refuse<5, const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**>::Put(d, in);
  Refuse<7, ID3D11Resource*, const D3D11_SHADER_RESOURCE_VIEW_DESC*, ID3D11ShaderResourceView**>::Put(d, in);
  Refuse<8, ID3D11Resource*, const D3D11_UNORDERED_ACCESS_VIEW_DESC*, ID3D11UnorderedAccessView**>::Put(d, in);
  Refuse<9, ID3D11Resource*, const D3D11_RENDER_TARGET_VIEW_DESC*, ID3D11RenderTargetView**>::Put(d, in);
  Refuse<10, ID3D11Resource*, const D3D11_DEPTH_STENCIL_VIEW_DESC*, ID3D11DepthStencilView**>::Put(d, in);
  Refuse<18, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11ComputeShader**>::Put(d, in);
  Refuse<20, const D3D11_BLEND_DESC*, ID3D11BlendState**>::Put(d, in);
  Refuse<21, const D3D11_DEPTH_STENCIL_DESC*, ID3D11DepthStencilState**>::Put(d, in);
  Refuse<24, const D3D11_QUERY_DESC*, ID3D11Query**>::Put(d, in);
}
// The graphics card is lost: nothing can be made, mapped or asked any more. DCS's own drawing goes on here, to be compared with.
bool g_gone = false;
uint64_t g_goneCalls = 0;
using MapFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
using DataFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Asynchronous*, void*, UINT, UINT);
MapFn g_map = nullptr;
DataFn g_data = nullptr;
HRESULT STDMETHODCALLTYPE GoneMap(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, D3D11_MAP how, UINT flags, D3D11_MAPPED_SUBRESOURCE* m) {
  if (!g_gone || !g_inLever) return g_map(c, r, sub, how, flags, m);
  ++g_goneCalls;
  if (m) *m = {};
  return DXGI_ERROR_DEVICE_REMOVED;
}
HRESULT STDMETHODCALLTYPE GoneData(ID3D11DeviceContext* c, ID3D11Asynchronous* q, void* p, UINT n, UINT flags) {
  if (!g_gone || !g_inLever) return g_data(c, q, p, n, flags);
  ++g_goneCalls;
  return DXGI_ERROR_DEVICE_REMOVED;
}
void Losing(ID3D11DeviceContext* c, bool in) {
  void** const vt = *reinterpret_cast<void***>(c);
  DWORD was = 0;
  VirtualProtect(vt, 30 * 8, PAGE_READWRITE, &was);
  if (in) g_map = reinterpret_cast<MapFn>(vt[14]), g_data = reinterpret_cast<DataFn>(vt[29]), vt[14] = reinterpret_cast<void*>(&GoneMap), vt[29] = reinterpret_cast<void*>(&GoneData);
  else vt[14] = reinterpret_cast<void*>(g_map), vt[29] = reinterpret_cast<void*>(g_data);
  VirtualProtect(vt, 30 * 8, was, &was);
}
void Pass(void* p) {
  if (!W->observed) return Exec(p, 0);
  const Lever lever;
  if (W->cap) W->cap->Arm();
  if (p == &W->f->gb) eshd::TakeCacheReset(), eshd::g_passLabel[p] = "GBufferPassData:GBufferPass", eshd::g_passSsao[p] = false;
  ptiming::Hook(p, 0);
}

// The focus view's targets, depth and stencil, as Forest::Read has the periphery's.
std::vector<uint8_t> ReadFocus(int v) {
  tculltest::Forest& f = *W->f;
  ID3D11DeviceContext* c = W->c;
  std::vector<uint8_t> out;
  for (int k = 0; k <= f.nrt; ++k) {
    const bool color = k < f.nrt;
    ID3D11Texture2D* const s = color ? W->frs[k].Get() : W->fds.Get();
    color ? c->CopySubresourceRegion(s, 0, 0, 0, 0, W->frt[k].Get(), f.slice[k], nullptr) : c->CopyResource(s, f.dt[v]);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(c->Map(s, 0, D3D11_MAP_READ, 0, &m))) return {};
    for (UINT y = 0; y < f.H; ++y) {
      const uint8_t* r = static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch;
      if (color) out.insert(out.end(), r, r + (f.W + 120) * f.px[k]);
      else
        for (UINT x = 0; x < f.W + 120; ++x) out.insert(out.end(), r + x * 8, r + x * 8 + 5);
    }
    c->Unmap(s, 0);
  }
  return out;
}
bool FocusTargets() {
  tculltest::Forest& f = *W->f;
  ID3D11Device* d = W->g.r.w.d;
  bool ok = true;
  const auto wider = [&](ID3D11Texture2D* of, ComPtr<ID3D11Texture2D>& to) {
    D3D11_TEXTURE2D_DESC td{};
    of->GetDesc(&td), td.Width = f.W + 120, td.Height = f.H;
    to.Reset();
    ok = ok && SUCCEEDED(d->CreateTexture2D(&td, nullptr, &to));
  };
  for (int k = 0; k < f.nrt; ++k) {
    W->frtv[k].Reset(), W->frt[k].Reset();
    for (int j = 0; j < k && !W->frt[k]; ++j)
      if (f.rt[j] == f.rt[k]) W->frt[k] = W->frt[j];  // slices of one array, as the periphery's
    if (!W->frt[k]) wider(f.rt[k], W->frt[k]);
    wider(f.rs[k], W->frs[k]);
    D3D11_RENDER_TARGET_VIEW_DESC rd{};
    f.rtv[k]->GetDesc(&rd);
    ok = ok && SUCCEEDED(d->CreateRenderTargetView(W->frt[k].Get(), &rd, &W->frtv[k]));
  }
  wider(f.ds, W->fds);
  return ok;
}

struct Image {
  std::vector<uint8_t> view[4];
  std::vector<uint32_t> cube, g0, g1, clear, water;
};
// One frame. observed: with the levers. The colour targets of the G-buffer are shared by both eyes, so each is read where it was drawn.
Image Frame(bool observed) {
  World& w = *W;
  Image m;
  w.observed = observed;
  const int cubeMode = co::g_mode.load();
  const uint32_t mask = sfast::g_mask.load();
  if (!observed) co::g_mode = 0, sfast::g_mask = 0;
  w.out = shfasttest::GrassBufs(w.g.r.w.d, w.grass.cases[w.s.grassCase].start);
  if (observed) {
    if (w.itemsOn) ei::g_asked.clear(), ei::g_calls.clear(), ev::g_vCalls.clear(), timercache::g_refreshes.fetch_add(1);
    ei::NextFrame();
    ++g_quadFrame;
    w1cam::Cam cams[4];
    for (int v = 0; v < 4; ++v) cams[v] = w1test::MakeCam(0, w1test::g_camPitch, w1test::kSpec1957[v]);
    w1cam::Publish(g_quadFrame.load(), cams);
  }
  Pass(&w1test::g_pTerrain);
  Pass(&g_pCompute);
  Pass(&g_pParse);
  for (int v = 0; v < 4; ++v) {
    g_view = v;
    Pass(&w.f->gb);
    if (v < 2) m.view[v] = w.f->Read(v);
    else if (w.s.focus) m.view[v] = ReadFocus(v);
    if (w.s.submit && (v & 1)) w.t.Submit();
    Pass(&w1test::g_pM), Pass(&w1test::g_pR);
    if (w.s.between && v == 1) Pass(&w1test::g_pOther);
    Pass(&w1test::g_pRiv), Pass(&w1test::g_pSea);
  }
  gpttest::WaitGpuIdle(w.g.r.w.d, w.c);
  if (w.s.cube) m.cube = w.cube.Read();
  if (w.s.compute) shfasttest::Read2(w.g.r.w.d, w.c, w.out, m.g0, m.g1), chainfast::ReadBuf(w.g.r.w.d, w.c, w.clearBuf.b, w.clearBuf.bytes, m.clear);
  m.water = {w1test::ReadTexel(w1test::g_rig.gb), w1test::ReadTexel(w1test::g_rig.ds)};
  w.out.Release();
  if (!observed) co::g_mode = cubeMode, sfast::g_mask = mask;
  return m;
}
// What differs, as bits: 1 left eye, 2 right eye, 4 cube, 8 grass, 16 clear, 32 water, 64 a terrain item that is drawn was left out, 128 left focus view, 256 right focus view.
int Differ(const Image& a, const Image& b) {
  int d = 0;
  for (int v = 0; v < 2; ++v) d |= (a.view[v].empty() || a.view[v] != b.view[v]) << v;
  for (int v = 2; v < 4 && W->s.focus; ++v) d |= (a.view[v].empty() || a.view[v] != b.view[v]) << (v + 5);
  if (W->s.cube) d |= (a.cube.empty() || a.cube != b.cube) << 2;
  if (W->s.compute) {
    d |= (a.g1.size() <= 8 || !sfast::SameGrass(a.g0, a.g1, b.g0, b.g1, W->grass.cases[W->s.grassCase].start)) << 3;
    d |= (a.clear.empty() || a.clear != b.clear) << 4;
  }
  return d | (a.water != b.water) << 5;
}
int ItemsLost() {
  if (!W->itemsOn) return 0;
  for (int i = 0; i < ev::kAll; ++i)
    if (ei::g_inst[i] && !ei::Called(i)) return 64;
  for (int i = 0; i < ev::kV; ++i)
    if (ev::g_vInst[i] && !ev::CalledV(i)) return 64;
  return 0;
}

// Another resolution or Quad Views: new targets and depth of the same formats; everything else is DCS's as before.
bool Retarget(UINT nw, UINT nh) {
  tculltest::Forest& f = *W->f;
  ID3D11Device* d = W->g.r.w.d;
  W->c->OMSetRenderTargets(0, nullptr, nullptr);
  bool ok = true;
  f.W = nw, f.H = nh;
  const auto again = [&](ID3D11Texture2D*& t, UINT w) {
    D3D11_TEXTURE2D_DESC td{};
    t->GetDesc(&td), td.Width = w, td.Height = nh;
    t->Release(), t = nullptr;
    ok = ok && SUCCEEDED(d->CreateTexture2D(&td, nullptr, &t));
  };
  for (int k = 0; k < f.nrt; ++k) {
    D3D11_RENDER_TARGET_VIEW_DESC rd{};
    f.rtv[k]->GetDesc(&rd), f.rtv[k]->Release(), f.rtv[k] = nullptr;
    again(f.rt[k], nw), again(f.rs[k], nw);
    ok = ok && SUCCEEDED(d->CreateRenderTargetView(f.rt[k], &rd, &f.rtv[k]));
  }
  for (int v = 0; v < 4; ++v) {
    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
    f.dsv[v]->GetDesc(&vd), f.dsv[v]->Release(), f.dsv[v] = nullptr;
    again(f.dt[v], v < 2 ? nw : nw + 120);
    ok = ok && SUCCEEDED(d->CreateDepthStencilView(f.dt[v], &vd, &f.dsv[v]));
  }
  again(f.ds, nw);
  W->t.w = nw, W->t.h = nh;
  return ok && FocusTargets();
}

// --- the levers, each switched as the worker does it
struct Keys {
  bool cull = false, tree = false, spread = false, water = false, cube = false, shader = false, items = false;
  bool eight = false, focus = false, hook = false, vert = false, casc = false;
  bool gate = true;
  int treeMode = 3;
} k;
int g_itemsStep = 0;
void CullKey(bool on) {
  if (on == k.cull) return;
  k.cull = on;
  if (on) {
    const std::string why = ccull::Install(W->g.r.w.d, false);
    const Lever lever;
    const char* no = why.empty() ? ccull::StartLever(48ull << 20) : why.c_str();
    if (g_refuse) return;
    if (no) printf("  ComputeCull: %s\n", no);
    Check(!no, "all levers: ComputeCull starts beside the others");
  } else {
    ccull::LetGo(), clevertest::Stop();
  }
}
void TreeKey(int mode) {
  k.tree = mode != 0;
  if (!mode) return tcull::Stop();
  k.treeMode = mode;
  if (const char* no = tcull::Start(mode)) printf("  TreeCull: %s\n", no), Check(false, "all levers: TreeCull starts");
}
void SpreadKey(bool on) { k.spread = on, vbsp::g_stride = on ? 256 : 0, vbsp::g_packK = on ? 16 : 0; }
void WaterKey(bool on) { k.water = on, w1::g_mode = on ? 3 : 0; }
// The keys behind 0.8, each as its worker sets it.
const char* TreeMake(ID3D11Device* d) {  // TreeLeverTick
  const char* const no = tcull::StartLever(d);
  if (!no && vbsp::g_small.load()) tcull::StartLever41(d);
  return no;
}
void SmallKey(bool on) {
  k.eight = on, vbsp::g_small = on;
  const Lever lever;
  if (on && tcull::g_ready.load()) tcull::StartLever41(W->g.r.w.d);
}
void FocusKey(bool on) { k.focus = on, ccull::g_focusWant = on; }
void HookKey(bool on) { k.hook = on, SetHookLean(HookLeanBits(on ? 1 : 0)); }
void VertKey(bool on) {
  if (on) ei::g_vertForget = true;
  k.vert = on, ei::g_vertIn = on;
}
void CascKey(bool on) { k.casc = on, ei::g_cascWanted = on; }
void MoreKeys(bool on) { SmallKey(on), FocusKey(on), HookKey(on), VertKey(on), CascKey(on); }
// Where the empty items' camera looks: a view, or a cascade whose box lies there. DCS draws what its planes keep.
void ItemsLook(double az, double half) {
  if (half > 0) ei::casc::Cam(az, half);
  else ei::ViewCam(az);
  ev::Drawn();
}
void CubeKey(bool on) { k.cube = on, co::g_mode = on ? 1 : 0; }
void ShaderKey(bool on) { k.shader = on, sfast::Apply(on ? 3 : 0); }
// EmptyItemSkip with View, as its worker leads it: types learnt in one frame, a list, its check, in use.
void ItemsKey(bool on) {
  if (on == k.items) return;
  k.items = on;
  if (on) {
    g_itemsStep = 1;
    return;
  }
  ei::g_phase = ei::kLvWait, ei::g_dropReq = true, g_itemsStep = 0;
}
uint64_t g_listId = 50;
void ItemsStep() {  // before a frame
  if (!g_itemsStep) return;
  if (g_itemsStep < 0) return void(g_itemsStep = 1);  // the frame that ends the old list
  if (g_itemsStep == 1) {  // as the recordings begin: the guard anew, every buffer known
    eolive::fastp::g_varOf[ei::Parser()] = 1;  // a mission event forgets DCS's shader objects
    eiguard::Begin(ei::kGen);
    ei::Chain(), ei::Others(), ei::UpObjs({3, 3});
    ei::g_learn = true;
  }
  if (g_itemsStep == 2) ei::g_learn = false, ei::g_next = ev::JointList(++g_listId);
  if (g_itemsStep == 3) {
    ev::CheckedV();
    for (int i = 0; i < ei::g_nSites; ++i) ei::g_site[i].comparedView = true;
    if (ei::g_list.load()) ei::g_phase = ei::kLvRun;
  }
  g_itemsStep = g_itemsStep == 3 ? 0 : g_itemsStep + 1;
}

struct Sum {  // what the levers did, over their restarts
  uint64_t cull = 0, tree = 0, cube = 0, grass = 0, clear = 0, water = 0, items = 0, packed = 0, eight = 0, focus = 0, view = 0, vert = 0, casc = 0, hook = 0;
};
struct Seen : Sum {
  static Sum Now() {
    return {ccull::g_acc.lev.cut, tcull::g_acc.v[0].cut + tcull::g_acc.v[1].cut, co::g_overlapped.load(), sfast::g_subs[0].load(), sfast::g_subs[1].load(), w1test::Sum(w1::g_cSkipped), ei::g_acc.skipped + ei::g_acc.late, bbpk::c_packed.load(),
            W->eight, ccull::g_acc.lev.fCut, ei::g_acc.view, ei::g_acc.vLeft + ei::g_acc.vLate, ei::g_acc.casc, d3ds::g_tableWrites.Sum() - d3ds::g_tableWrites.shared.load()};
  }
  void Add(const Sum& a, const Sum& b) {
    const uint64_t Sum::*const m[] = {&Sum::cull, &Sum::tree, &Sum::cube, &Sum::grass, &Sum::clear, &Sum::water, &Sum::items, &Sum::packed, &Sum::eight, &Sum::focus, &Sum::view, &Sum::vert, &Sum::casc, &Sum::hook};
    for (auto q : m) const_cast<uint64_t&>(this->*q) += b.*q >= a.*q ? b.*q - a.*q : b.*q;
  }
};
// Which lever ended itself, if any.
std::string Ended() {
  std::string s;
  const auto add = [&](const char* who, const char* why) { s += std::string(s.empty() ? "" : "; ") + who + ": " + (why && *why ? why : "?"); };
  if (ccull::g_dead.load()) add("ComputeCull", ccull::g_deadWhy);
  if (ccull::g_fault.load()) add("ComputeCull", "fault");
  if (tcull::g_fault.load()) add("TreeCull", "fault");
  if (tcull::g_latch.load()) add("TreeCull", tcull::g_latch.load());
  if (eshd::g_fault.load() || vbsp::g_disabled) add("the spread's hook", "fault");
  if (co::g_dead.load()) add("CubeOverlap", co::g_why.load());
  if (ei::g_dead.load()) add("EmptyItemSkip", ei::g_lines.empty() ? "" : ei::g_lines.back().c_str());
  if (const std::string b = eiguard::Broken(); !b.empty() && b != "a mission event") add("EmptyItemSkip's guard", b.c_str());
  return s;
}

int Pick(int n) { return static_cast<int>(W->r() % static_cast<unsigned>(n)); }
// Where things stand in the next frames. Water comes into sight only with a turn of the head, as in DCS.
void NewScene(bool cam) {
  World& w = *W;
  if (cam) {
    ccoretest::Aim(w.t, w.u, Pick(1000), w.home);
    w.f->Step(Pick(4) ? 25 + Pick(1000) : Pick(25));
    // always a turn: water that appears before a still camera may be missing for 1-3 frames, the lever's known limit (w1_water.h)
    w1test::g_camPitch = (static_cast<int>(w1test::g_camPitch) + 1 + Pick(59)) % 60;
    w1test::g_rig.waterDepth = Pick(4) ? .3f : .7f;
  }
  const int n = static_cast<int>(w.t.draws.size());
  w.s.wall = Pick(2) != 0, w.s.eye = .005f * static_cast<float>(1 + Pick(6));
  for (int& x : w.s.treeAt) x = Pick(3) ? n : Pick(n + 1);
  w.s.itemsAt = Pick(n + 1), w.s.focus = Pick(4) != 0;
}
void NewFrame() {  // what changes from one frame to the next
  World& w = *W;
  const int n = static_cast<int>(w.t.draws.size());
  w.s.tableAt = Pick(3) ? -1 : Pick(n), w.s.tableHow = Pick(4), w.s.tableView = Pick(w.s.focus ? 4 : 2);
  w.s.cube = Pick(4) == 0, w.s.compute = Pick(3) == 0, w.s.submit = Pick(2) != 0, w.s.between = Pick(8) == 0;
  w.s.grassCase = static_cast<size_t>(Pick(static_cast<int>(w.grass.cases.size())));
  ++w1test::g_rig.tag;
  w.s.writeAt = -1, w.write = {};
  if (Pick(5) == 0) {  // a pooled buffer's new content before its first draw of the frame, now and then from another thread
    const int i = Pick(n);
    ccoretest::SPatch& q = w.t.p[w.t.draws[i].patch];
    auto v = std::make_shared<std::vector<ccoretest::Vtx>>(q.v);
    const float by = static_cast<float>(Pick(60));
    for (auto& x : *v) x.P[1] += by * std::sin(x.P[0] * .05f);
    const bool thread = Pick(4) == 0;
    w.s.writeAt = i;
    w.write = [v, thread, b = q.vb] {
      const auto put = [&] { clevertest::Put(b.Get(), v->data(), v->size() * 36); };
      if (thread) std::thread(put).join();
      else put();
    };
  }
  if (Pick(20) == 0)
    for (ccull::Boxed& b : ccull::g_box) b.rewrites = 0;
  if (w.itemsOn) ItemsLook(Pick(628) * .01, Pick(2) ? 200 << Pick(4) : 0);
}
const char* Event() {
  World& w = *W;
  switch (Pick(26)) {
    case 0: OnMissionEvent(2); if (k.items) g_itemsStep = -1; return "mission";
    case 1: CullKey(!k.cull); return "ComputeCull key";
    case 2: TreeKey(k.tree ? 0 : k.treeMode); return "TreeCull key";
    case 3: tcull::g_gateOpen = !tcull::g_gateOpen.load(), TreeKey(Pick(2) + 2); return "TreeCull mode and gate";
    case 4: SpreadKey(!k.spread); return "TreesByLimit";
    case 5: WaterKey(!k.water); return "water key";
    case 6: CubeKey(!k.cube); return "CubeOverlap key";
    case 7: ShaderKey(!k.shader); return "ShaderFast key";
    case 8: ItemsKey(!k.items); return "EmptyItemSkip key";
    case 20: SmallKey(!k.eight); return "BillboardSmallMeshes key";
    case 21: FocusKey(!k.focus); return "ComputeCullFocus key";
    case 22: HookKey(!k.hook); return "HookLean key";
    case 23: VertKey(!k.vert); return "EmptyItemSkipVert key";
    case 24: CascKey(!k.casc); return "EmptyItemSkipCascade key";
    case 25: return "";  // a removed key's place: the seed's events stay the same ones
    case 9:  // under 1.5 GB of free video memory, and enough again
      if (!k.cull) return "";
      if (ccull::g_core.load()) {
        for (int i = 0; i < 5 && !ccull::PauseLever(); ++i) Frame(true);
        return "ComputeCull memory given back";
      }
      {
        const Lever lever;
        const char* const no = ccull::StartLever(48ull << 20);
        if (!g_refuse) Check(!no, "all levers: ComputeCull: memory again");
      }
      return "ComputeCull memory taken";
    case 10: Check(Retarget(400 + Pick(4) * 56, 360 + Pick(4) * 40), "all levers: targets of another resolution"); NewScene(true); return "resolution";
    case 11:  // the kill switch: everything off at once
      CullKey(false), TreeKey(0), SpreadKey(false), WaterKey(false), CubeKey(false), ShaderKey(false), ItemsKey(false), MoreKeys(false);
      return "kill switch";
    case 12: case 13: case 14:  // ... and everything on, in another order each time
      for (int i = Pick(8), j = 0; j < 8; ++j, i = (i + 1) % 8) {
        if (i == 0) CullKey(true);
        if (i == 1) TreeKey(k.treeMode);
        if (i == 2) SpreadKey(true);
        if (i == 3) WaterKey(true);
        if (i == 4) CubeKey(true);
        if (i == 5) ShaderKey(true);
        if (i == 6) ItemsKey(true);
        if (i == 7) MoreKeys(true);
      }
      return "all keys on";
    default: NewScene(true); return "camera";
  }
}

bool Make() {
  World& w = *W;
  if (!w.g.Make()) return false;
  ID3D11Device* const d = w.g.r.w.d;
  w.c = w.g.r.w.c;
  w.f = std::make_unique<tculltest::Forest>(w.g, false, nullptr);
  w.f->W = 512, w.f->H = 440, w.f->mesh = 3;
  if (!w.f->Make()) return false;
  w.t.d = d, w.t.c = w.c, w.cube.d = d, w.cube.c = w.c;
  if (!w.t.Make() || !w.cube.Make(false) || !FocusTargets()) return false;
  w.t.w = w.f->W, w.t.h = w.f->H;
  w.home = w.t.draws;
  cubetest::Rig::Now() = &w.cube;
  w.one = std::make_unique<cubetest::One>(w.cube);
  d->AddRef(), w.c->AddRef();
  w1test::g_rig.dev = d, w1test::g_rig.ctx = w.c, w1test::g_rig.viaClass = true;
  if (!w1test::Setup()) return false;
  d->AddRef(), w.c->AddRef();
  ei::rig::g.dev = d, ei::rig::g.ctx = w.c;
  if (!ei::rig::Create()) return false;
  w.grass.Make(d);
  w.grassCs = shfasttest::Make(d, shfasttest::kStockGrassHlsl, "stock_grass"), w.clearCs = shfasttest::Make(d, shfasttest::kStockClearHlsl, "stock_clear");
  const std::vector<uint32_t> zero(19527);
  chainfast::MakeBuf(d, 19527, 0, zero.data(), false, true, w.clearBuf);
  return w.grassCs && w.clearCs && w.clearBuf.uav && w.one->cs[6];
}
// The empty items' own targets and buffers (empty_item_skip_test.h Run).
bool MakeItems() {
  ID3D11Device* const d = W->g.r.w.d;
  tholdtest::P(ei::rig::g_renderer.data() + 0x30, W->c);
  const D3D11_BUFFER_DESC bd{ei::kN * 64, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_UNORDERED_ACCESS};
  const D3D11_TEXTURE2D_DESC td{ei::rig::kW, ei::rig::kH, 1, 1, DXGI_FORMAT_R32G8X24_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL};
  D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
  vd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, vd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
  const D3D11_UNORDERED_ACCESS_VIEW_DESC ud{DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_BUFFER, {{0, 64}}};
  if (FAILED(d->CreateBuffer(&bd, nullptr, &ei::g_argsBuf)) || FAILED(d->CreateTexture2D(&td, nullptr, &ei::g_dsTex)) || FAILED(d->CreateDepthStencilView(ei::g_dsTex, &vd, &ei::g_dsv)) ||
      FAILED(d->CreateUnorderedAccessView(ei::g_argsBuf, &ud, &ei::g_argsU)) || !ei::MakeBufs() || !ev::MakeV())
    return false;
  for (int i = 0; i < ei::kN; i += 2) ei::g_ball[i] = ei::Ball{i % 4 ? eiview::kPi : 0.0, 30};
  for (int i = 0; i < ev::kV; i += 2) ev::g_vBall[i] = ei::Ball{i % 4 ? eiview::kPi : 0.0, 30};
  ev::Set();  // LvBuild in it
  ei::g_viewWanted = true;
  ei::g_mid = [] { ei::Others(), ei::Fill(ei::g_argsU), ei::Filled(ev::g_vBuf); };
  // DCS's writes are real ones here: one set of its functions for all levers
  clevertest::SetDcs(W->c);
  eiguard::g_cbUpdate = [](void* self, const void* data, int32_t size) -> bool {
    ID3D11Buffer* const b = eiguard::At(self, eiguard::kCbBuf);
    D3D11_BUFFER_DESC x{};
    b->GetDesc(&x);
    std::vector<uint8_t> v(x.ByteWidth);
    memcpy(v.data(), data, (std::min<size_t>)(v.size(), static_cast<size_t>(size)));
    W->c->UpdateSubresource(b, 0, nullptr, v.data(), 0, 0);
    return true;
  };
  return true;
}

unsigned long long U(uint64_t v) { return static_cast<unsigned long long>(v); }

// Every lever on, as it runs in DCS. False: it could not be, and that is said. checked: whether this start's own check counts
// (every part of the test starts anew; in the others only a failure is a line).
bool Begin(bool checked) {
  World& w = *W;
  ID3D11Device* const d = w.g.r.w.d;
  // the forest and what its levers ride on (tree_cull_test.h Lever)
  eshd::g_ctx = w.c, eshd::g_dev = d;
  for (int i = 0; i < eshd::kDkCount; ++i) eshd::g_slot[i] = DcsQv_ContextSlot(eshd::kDkNames[i]);
  eshd::g_stopping = false, eshd::g_fault = false;
  vbsp::g_disabled = false, vbsp::g_resetReq = false;
  vbsp::ReleaseAll();
  vbsp::g_passes = 1, vbsp::g_timing = 0;
  tcull::g_testVs = tculltest::VsCode(w.f->blob.data(), w.f->blob.size());
  if (!bbpk::InjectCandidates(d, {w.g.r.vsDecoy, w.f->blob}, {16})) return Check(false, "all levers: the packing's shader"), false;
  tcull::g_acc = tcull::Acc{}, tcull::g_frame = ~0ull, tcull::g_seq = 0, tcull::g_pairNeed = 0;
  tcull::g_floorTrees = 4000, tcull::g_drawTrees = 1000;
  // the passes
  ptiming::g_orig = &Exec, ptiming::g_earlyBoundary = &eshd::OnBoundary, ptiming::g_intercept = &w1::Intercept;
  ptiming::g_classStands = [] { return true; };
  sfilt::g_opMask = sfilt::kDefaultOps;
  w1::g_vtKind[w1test::g_pTerrain.vt] = w1::kOther, w1::g_vtKind[w1test::g_pM.vt] = w1::kNone, w1::g_vtKind[w1test::g_pR.vt] = w1::kRefr;
  w1::g_vtKind[w1test::g_pRiv.vt] = w1::kRivers, w1::g_vtKind[w1test::g_pSea.vt] = w1::kSea, w1::g_vtKind[w.f->gb.vt] = w1::kOther;
  w1::g_gapMs = 600000;
  if (!MakeItems()) return Check(false, "all levers: the empty items' buffers"), false;
  // the shader paths, their private device this one; the cube's filter on top
  chainfast::g_privDev = d, d->AddRef(), chainfast::g_privCtx = w.c, w.c->AddRef();
  shadowinst::g_device = d;
  sfast::g_cubeLive = true, sfast::g_cubeDispatch = &co::Dispatch, sfast::g_cubeOnSet = &co::OnSet, ptiming::g_cubeEnd = &co::OnPass;
  if (co::Decide(d, false) || co::g_way != co::kOneDispatch) return Check(false, "all levers: the cube's one dispatch"), false;
  cubetest::One::Fresh();
  w.s.cube = w.s.compute = true;
  for (int i = 0; i < 400 && (sfast::g_found.load() & 3) != 3; ++i) {
    sfast::Apply(3);
    w.s.grassCase = static_cast<size_t>(i) % w.grass.cases.size();
    co::g_mode = 1, w.observed = true, w.out = shfasttest::GrassBufs(d, w.grass.cases[w.s.grassCase].start);
    Compute();
    w.c->Flush(), w.out.Release();
    Sleep(1);
  }
  for (int i = 0; i < 60 && co::g_phase == co::kChecking; ++i) w.s.grassCase = static_cast<size_t>(i) % w.grass.cases.size(), Frame(true);
  const bool known = (sfast::g_found.load() & 3) == 3 && co::g_phase != co::kChecking && !co::g_dead;
  if (checked || !known) Check(known, "all levers: the grass and clear kernels are known, the cube's one dispatch checked");
  co::g_phase = co::kInUse;  // which way is faster is not asked here
  // the terrain
  if (!cculltest::Filter(w.c, true)) return Check(false, "all levers: the split filter hooks the context"), false;
  clevertest::Alive();
  ccull::g_floorTris = ccull::g_focusFloorTris = 0, ccull::g_checkEvery = 4, ccull::g_source = &clevertest::kTestSource;
  tcull::g_checkEvery = 4;
  w.cap = std::make_unique<UploadCapture>(w.c);
  asubg::g_obsUpload = [](ID3D11DeviceContext*, ID3D11Resource* r, const D3D11_BOX* b, const void* p) { eiguard::Direct(r, b, p); };
  w.itemsOn = true;
  NewScene(true);
  SpreadKey(true);
  for (int i = 0; i < 100 && !bbpk::g_ringReady.load(); ++i) Frame(true);
  if (const char* no = TreeMake(d)) printf("  TreeCull: %s\n", no), Check(false, "all levers: TreeCull's shaders");
  CullKey(true), TreeKey(3), WaterKey(true), CubeKey(true), ShaderKey(true), ItemsKey(true), MoreKeys(true);
  return true;
}

// Side by side with nothing happening, then random events; every frame against DCS's plain drawing.
void Together() {
  World& w = *W;
  ID3D11Device* const d = w.g.r.w.d;
  const int frames = getenv("QV_ALL080_FRAMES") ? atoi(getenv("QV_ALL080_FRAMES")) : 300;
  Seen did;
  int bad = 0, seen = 0;
  std::string ended, last[6];
  uint64_t restarts = 0;
  {  // nothing happens: each does beside the others what it does alone
    w1test::g_rig.waterDepth = .3f, w.s.focus = true;  // hidden
    ItemsLook(0, 0);
    for (int i = 0; i < 40; ++i) ItemsStep(), Frame(true);
    // Fewer beside TreeCull: when d3d11 submits work inside one of its calls (1 to 2 % of the batches on WARP), ComputeCull finds
    // the context's table rewritten, cannot rule out a missed upload of the camera and leaves the view's rest to DCS.
    const auto Terrain = [] {  // draws from the cull in 24 frames; how many of a scene's 16 it can take is the scene's matter
      const uint64_t was = Seen::Now().cull;
      for (int i = 0; i < 24; ++i) Frame(true);
      return Seen::Now().cull - was;
    };
    const uint64_t with = Terrain();
    TreeKey(0), WaterKey(false), CubeKey(false), ShaderKey(false), ItemsKey(false), MoreKeys(false), FocusKey(true);
    for (int i = 0; i < 40; ++i) Frame(true);
    const uint64_t alone = Terrain();
    TreeKey(3), WaterKey(true), CubeKey(true), ShaderKey(true), ItemsKey(true), MoreKeys(true);
    for (int i = 0; i < 40; ++i) ItemsStep(), Frame(true);
    printf("     all levers: 24 quiet frames: %llu terrain draws from the cull beside the others, %llu alone\n", static_cast<unsigned long long>(with), static_cast<unsigned long long>(alone));
    int full = 0;
    for (int i = 0; i < 24; ++i) {
      ItemsLook(0, i & 1 ? 400 : 0);  // a view's camera and a cascade's in turn
      const Sum a = Seen::Now();
      Frame(true);
      const Sum b = Seen::Now();
      const bool all = b.cull > a.cull && b.tree - a.tree >= 3 && b.packed - a.packed == 8 && b.water - a.water >= 3 && b.items - a.items >= 9 && b.vert - a.vert >= 5 &&
                       (i & 1 ? b.casc > a.casc : b.view > a.view) && b.eight - a.eight == 2 && b.focus > a.focus && b.hook > a.hook && !ItemsLost();  // a check now and then keeps a view or a batch
      if (!all) printf("  quiet frame %d: terrain %llu, trees %llu, packed %llu, water %llu, items %llu (third class %llu, view %llu, cascade %llu), small trees %llu, focus terrain %llu, table writes without a lock %llu\n", i, b.cull - a.cull, b.tree - a.tree, b.packed - a.packed, b.water - a.water, b.items - a.items,
                       b.vert - a.vert, b.view - a.view, b.casc - a.casc, b.eight - a.eight, b.focus - a.focus, b.hook - a.hook);
      full += all;
    }
    Check(full == 24 && alone && with <= alone && with * 4 >= alone * 3, "all levers: together, nothing happening: at least three quarters of the terrain draws the cull takes alone, the trees, the water views, the empty items of both classes by view and cascade, the small trees and the focus views, in every frame");
    if (full != 24) printf("  %d of 24; %s\n  %s\n", full, ccull::LeverLine(ccull::g_acc, "test", 3, 1, 1e9).c_str(), tcull::LeverLine(tcull::g_acc, "test", 3, 1, 0, 1e9).c_str());
  }
  for (int i = 0, next = 30; i < frames; ++i) {
    if (i == next) {
      const char* e = Event();
      if (*e) std::rotate(std::begin(last), std::begin(last) + 1, std::end(last)), last[5] = std::to_string(i) + " " + e;
      next = i + 1 + Pick(16);
    }
    if (!tcull::g_ready.load()) TreeMake(d), ++restarts;  // the worker's tick
    NewFrame(), ItemsStep();
    const Sum a = Seen::Now();
    const Image on = Frame(true);
    did.Add(a, Seen::Now());
    const int lost = ItemsLost();
    const Image off = Frame(false);
    const int diff = Differ(on, off) | lost;
    const std::string end = Ended();
    ++seen;
    if (diff || (!end.empty() && end != ended)) {
      bad += diff != 0;
      if (bad <= 12 || end != ended) {
        printf("  frame %d: differs 0x%x%s%s; keys cull %d tree %d(%d) spread %d water %d cube %d shader %d items %d; before:", i, diff, end.empty() ? "" : "; ended: ", end.c_str(), k.cull, k.tree, k.treeMode, k.spread, k.water, k.cube, k.shader, k.items);
        for (const std::string& s : last) printf(" [%s]", s.c_str());
        printf("\n");
      }
    }
    ended = end;
  }
  printf("     all levers: %d frames, %d differ; terrain draws from the cull %llu, tree batches %llu (packed %llu), cubes %llu, grass %llu, clears %llu, water views left out %llu, items left out %llu; TreeCull made anew %llu times\n", seen, bad,
         U(did.cull), U(did.tree), U(did.packed), U(did.cube), U(did.grass), U(did.clear), U(did.water), U(did.items), U(restarts));
  printf("     all levers: behind 0.8: packed batches of eight-vertex trees %llu, focus views' terrain draws %llu, items left out: third class %llu, by view %llu, by cascade %llu; table writes without a lock %llu\n", U(did.eight),
         U(did.focus), U(did.vert), U(did.view), U(did.casc), U(did.hook));
  Check(!bad, "all levers: every frame is DCS's plain drawing bit for bit, whatever came before");
  Check(ended.empty(), "all levers: none ended itself, none faulted");
  Check(w.f->stateKept, "all levers: DCS's state is DCS's behind every tree draw");
  const uint64_t n = static_cast<uint64_t>(frames);
  Check(did.cull > n && did.tree > n / 4 && did.packed > n / 2 && did.cube > n / 40 && did.grass > n / 40 && did.clear > n / 40 && did.water > n / 4 && did.items > n, "all levers: each of them really acted");

  Check(did.eight > n / 4 && did.focus > n / 2 && did.vert > n / 4 && did.view > n / 4 && did.casc > n / 10 && did.hook > n, "all levers: ... and so did each of those behind 0.8");
}

// Faults the comparison must see: boxes older than their vertices, visible trees dropped.
void Planted() {
  World& w = *W;
  ID3D11Device* const d = w.g.r.w.d;
  ItemsKey(false), WaterKey(false), SpreadKey(true), CullKey(false), TreeKey(0);
  FocusKey(true), w.s.focus = true;
  ccull::g_checkEvery = tcull::g_checkEvery = 0;
  for (int i = 0; i < 4; ++i) NewFrame(), Frame(true);
  for (ccoretest::SPatch& q : w.t.p) clevertest::Put(q.vb.Get(), q.v.data(), q.v.size() * 36);
  CullKey(true);
  const auto differs = [&](int cams, int bits) {
    int n = 0;
    for (int i = 0; i < cams; ++i) {
      ccoretest::Aim(w.t, w.u, i * 3, w.home), w.f->Step(0);
      for (int j = 0; j < 8; ++j) Frame(true);
      const Image on = Frame(true);
      n += (Differ(on, Frame(false)) & bits) != 0;
    }
    return n;
  };
  w.s.tableAt = w.s.writeAt = -1, w.write = {}, w.s.wall = false, w.s.cube = w.s.compute = false;
  for (int& x : w.s.treeAt) x = static_cast<int>(w.t.draws.size());
  w.s.focus = true;
  const int fine = differs(6, 3 | 384);
  for (ccull::Boxed& b : ccull::g_box) b.rewrites = 0;
  for (ccoretest::SPatch& q : w.t.p) {
    auto v = q.v;
    for (auto& x : v) x.P[1] += 90;
    w.c->UpdateSubresource(q.vb.Get(), 0, nullptr, v.data(), 0, 0);  // told to nobody
  }
  const int stale = differs(12, 3), staleFocus = differs(12, 384);
  for (ccoretest::SPatch& q : w.t.p) clevertest::Put(q.vb.Get(), q.v.data(), q.v.size() * 36);
  CullKey(false);
  clevertest::Alive();
  Check(!fine && stale && staleFocus, "all levers: planted: boxes older than their vertices: the comparison sees it, in the focus views too");
  tcull::ReleaseLever();
  tcull::g_plant = 1, TreeMake(d), TreeKey(3);
  const int dropped = differs(4, 3);
  tcull::g_plant = 0;
  Check(dropped, "all levers: planted: visible trees dropped: the comparison sees it");
}

// Missions, resolutions and keys over and over: what they hold must not grow. The device counts every object made on it.
void Missions() {
  World& w = *W;
  ID3D11Device* const d = w.g.r.w.d;
  CullKey(true), TreeKey(3), SpreadKey(true), WaterKey(true), CubeKey(true), ShaderKey(true), MoreKeys(true);
  tcull::ReleaseLever(), TreeMake(d);
  ULONG held[2] = {};
  size_t tables[2][18] = {};
  for (int i = 0; i < 48; ++i) {
    OnMissionEvent(2), Retarget(400 + i % 2 * 56, 360), NewScene(true);
    if (i % 3 == 0) CullKey(false), CullKey(true);
    if (i % 4 == 0) TreeKey(0), Frame(true), TreeKey(3);
    if (i % 6 == 0) ItemsKey(false), Frame(true), ItemsKey(true);
    else g_itemsStep = 1;
    for (int j = 0; j < 5; ++j) NewFrame(), ItemsStep(), Frame(true);
    ei::FreeRetired();  // the worker does it, once a second
    if (i != 23 && i != 47) continue;
    w.c->ClearState(), gpttest::WaitGpuIdle(d, w.c);
    held[i > 23] = d->AddRef() - 1, d->Release();
    size_t* t = tables[i > 23];
    for (const size_t n : {ccull::g_vbOf.size(), ccull::g_box.size(), ccull::g_tickets.size(), ccull::g_foreign.size(), tcull::g_boxes.size(), tcull::g_recs.size(), vbsp::g_cache.size(), bbpk::g_meshes_.size(), bbpk::g_mirrors.size(), bbpk::g_ps.size(), eiguard::g_marks.size(), eiguard::g_new.size(), ei::g_retired.size(), ei::g_waits.size(), w1::g_dssMap.size(), w1::g_bsMap.size(), eshd::g_rec.size(), eshd::g_passLabel.size()}) *t++ = n;
  }
  bool grew = held[1] > held[0] + 8;
  for (size_t i = 0; i < std::size(tables[0]); ++i)
    if (tables[1][i] > tables[0][i] + 16) grew = true, printf("  table %zu: %zu entries, then %zu\n", i, tables[0][i], tables[1][i]);
  printf("     all levers: objects on the device after 24 missions %lu, after 48 %lu\n", held[0], held[1]);
  Check(!grew, "all levers: 48 missions, resolutions and key changes: neither objects nor tables grow");
}

// Video memory runs out while they start and run, then the card is lost: DCS's picture, whatever could not be made.
void NoMemory() {
  World& w = *W;
  ID3D11Device* const d = w.g.r.w.d;
  tcull::ReleaseLever(), ItemsKey(true), MoreKeys(true);
  ccull::g_checkEvery = tcull::g_checkEvery = 4;
  // They run first, as after a mission's first frames. KNOWN GAP: a refusal while SkipHiddenWater makes its queries is not survived:
  // w1::EnsureDevice (w1_water.h) does not look at what CreateQuery returns, and RunTest then begins a null query.
  const auto Acts = [&] {  // 40 frames with the water hidden: what the levers did, whether every frame was DCS's
    w1test::g_rig.waterDepth = .3f;
    std::pair<Seen, int> r;
    for (int i = 0; i < 40; ++i) {
      if (!tcull::g_ready.load()) TreeMake(d);
      NewFrame(), ItemsStep();
      const Sum a = Seen::Now();
      const Image on = Frame(true);
      r.second += Differ(on, Frame(false)) != 0;
      r.first.Add(a, Seen::Now());
    }
    return r;
  };
  const auto [first, differ] = Acts();
  Check(!differ && first.cull && first.tree && first.packed && first.cube && first.grass && first.clear && first.water && first.items, "all levers: each of them acts before the refusals");
  if (!w1::g_ring[0].r[0].occR) return Check(false, "all levers: SkipHiddenWater has its queries before the refusals");
  Refusing(d, true);
  int wrong = 0;
  const int tight = getenv("QV_ALL080_TIGHT") ? atoi(getenv("QV_ALL080_TIGHT")) : 120;
  std::string stopped;
  for (int i = 0; i < tight; ++i) {
    if (i % 12 == 0) {
      if (const std::string e = Ended(); !e.empty() && stopped.find(e) == stopped.npos) stopped += " [" + e + "]";
      tcull::g_fault = false;  // the lever is off after one refusal, as it should be: anew, for the next one
    }
    g_refuse = i % 12 < 9 ? 1 + Pick(8) : 0;
    if (i % 12 == 0) vbsp::g_resetReq = true, tcull::ReleaseLever(), CullKey(false), CullKey(true), TreeKey(3), SpreadKey(true), WaterKey(true), CubeKey(true), ShaderKey(true);
    if (i % 5 == 4) Event();
    if (!tcull::g_ready.load()) {
      const Lever lever;
      TreeMake(d);
    }
    NewFrame(), ItemsStep();
    const Image on = Frame(true);
    const int lost = ItemsLost(), diff = Differ(on, Frame(false)) | lost;
    if (diff) ++wrong, printf("  frame %d of the refusals: differs 0x%x\n", i, diff);
  }
  g_refuse = 0;
  Refusing(d, false);
  tcull::g_fault = false;
  printf("     all levers: %llu creations refused in %d frames, %d differ; ended themselves:%s\n", U(g_refused), tight, wrong, stopped.c_str());
  Check(!wrong && g_refused > 50, "all levers: video memory runs out while they start and run: DCS's plain drawing bit for bit");
  Sum back;
  {  // memory again: what works once more without a new start
    // Water seen in the refusals' last scenes keeps SkipHiddenWater away for w1::kDryFrames (90) frames: its key anew ends that.
    WaterKey(false), NewFrame(), Frame(true);
    vbsp::g_resetReq = true, tcull::ReleaseLever(), CullKey(false), CullKey(true), TreeKey(3), SpreadKey(true), WaterKey(true), CubeKey(true), ShaderKey(true), ItemsKey(true);
    const auto [acts, bad] = Acts();
    back = acts, wrong += bad;
  }
  printf("     all levers: memory again: terrain %llu, tree batches %llu (packed %llu), cubes %llu, grass %llu, clears %llu, water %llu, items %llu in 40 frames; ended: %s\n", U(back.cull), U(back.tree), U(back.packed), U(back.cube),
         U(back.grass), U(back.clear), U(back.water), U(back.items), Ended().c_str());
  Check(!wrong, "all levers: with the memory back too");
  Check(back.water, "all levers: with the memory back SkipHiddenWater leaves water views out again");

  // The card is lost in the middle of it.
  Refusing(d, true), Losing(w.c, true);
  for (int i = 0; i < 60; ++i) {
    g_gone = i >= 3, g_refuse = g_gone ? 1 : 0;
    if (i % 10 == 9) vbsp::g_resetReq = true, CullKey(false), CullKey(true);
    NewFrame(), ItemsStep();
    w.s.cube = w.s.cube && !g_gone;  // the scene maps a constant buffer of its own for it
    const Image on = Frame(true);
    if (const int diff = Differ(on, Frame(false)) | ItemsLost()) ++wrong, printf("  frame %d with the card lost: differs 0x%x\n", i, diff);
  }
  g_gone = false, g_refuse = 0;
  Losing(w.c, false), Refusing(d, false);
  printf("     all levers: the card lost: %llu calls refused, ended: %s\n", U(g_goneCalls), Ended().c_str());
  Check(!wrong && g_goneCalls > 10, "all levers: the card is lost while they run: none hangs, none faults, DCS's drawing stays its own");
}

// Both culls wait for the same thing: a GPU that limits by 0.85 ms. What they gain is taken from that very number (0.30 ms and 0.05 of the
// render thread, notes/tree-cull.md; 0.31 and 0.06, notes/compute-cull.md): together more than one gate's room of 0.6 ms.
// A lever that takes more than that room off the gap alone shuts its own gate. What each saves is GPU time of a RTX 5090: on a slower card it is more.
// The frame here is the longer of the two threads' work, so what the switching loses is known too.
void Gates() {
  diagw::State& s = diagw::g_s;
  const auto keep = s;
  const int check = g_cfg.treeCullCheck;
  const double gap = perfmon::g_gapMs.load();
  struct Own {
    double gpu, rt;
    double Both() const { return gpu + rt; }
  };
  const struct {
    Own tree, cull;
    int atMost;
    const char* what;
  } cases[] = {{{.30, .05}, {.31, .06}, 4, "RTX 5090, as measured"},
               {{.30, .05}, {.43, .12}, 4, "RTX 5090, ComputeCull with the focus views"},
               {{.45, .05}, {.47, .06}, 4, "a card of 2/3 its speed"},
               {{.60, .05}, {.62, .06}, 8, "a card of half its speed"},
               {{.90, .05}, {.93, .06}, 8, "a card of a third of its speed"},
               {{.90, .05}, {1.29, .12}, 8, "a card of a third of its speed, with the focus views"}};
  for (const auto& x : cases) {
    int most = 0;
    double lo = 0, hi = 0, worst = 0, at = 0, lost = 0;
    int unsteady = 0;
    bool open = true;
    const double enough = tcull::Gate::kOn + x.tree.Both() + x.cull.Both();  // for either, whichever opened first
    for (int b = 0; b <= 80; ++b) {
      const double base = .5 + b * .05;
      s.treeGate = s.cullGate = tcull::Gate{}, s.treeNoLever = true, s.treeLever = false, s.treeMode = 2;
      const auto frame = [&](bool t, bool c) { return (std::max)((t ? x.tree.rt : 0) + (c ? x.cull.rt : 0), base - (t ? x.tree.gpu : 0) - (c ? x.cull.gpu : 0)); };
      int n = 0;
      double sum = 0;
      bool acts[2] = {};  // a second after its gate, as the worker gets to it
      for (int sec = 0; sec < 700; ++sec) {
        const bool was[2] = {s.treeGate.on, s.cullGate.on};
        perfmon::g_gapMs = base - (acts[0] ? x.tree.Both() : 0) - (acts[1] ? x.cull.Both() : 0), perfmon::g_gapSeq.fetch_add(1);
        if (sec >= 100) sum += frame(acts[0], acts[1]) / 600;
        acts[0] = was[0], acts[1] = was[1];
        diagw::TreeLeverTick(), diagw::CullGateTick();  // TickDiag's order
        n += (s.treeGate.on != was[0]) + (s.cullGate.on != was[1]);
      }
      const double loss = sum - (std::min)({frame(false, false), frame(true, false), frame(false, true), frame(true, true)});
      most = (std::max)(most, n);
      if (n > x.atMost) lo = unsteady++ ? lo : base, hi = base, lost += loss;
      if (base >= tcull::Gate::kOn && loss > worst) worst = loss, at = base;
      if (base >= enough) open = open && s.treeGate.on && s.cullGate.on;
    }
    printf("     all levers: gates over 11 minutes at steady loads, %s: at most %d switches", x.what, most);
    if (unsteady) printf("; unsteady with the GPU over by %.2f to %.2f ms, there %.2f ms a frame lost on average", lo, hi, lost / unsteady);
    printf("; most lost %.2f ms (at %.2f)\n", worst, at);
    Check(most <= x.atMost, (std::string("all levers: gates, ") + x.what + ": neither opens and shuts the other's or its own").c_str());
    Check(open, (std::string("all levers: gates, ") + x.what + ": both are open where the GPU limits by enough for both").c_str());
  }
  s = keep, g_cfg.treeCullCheck = check, perfmon::g_gapMs = gap, tcull::g_gateOpen = false;
}

// One part of the test on a scene of its own, everything put back behind it. Each part is a group (qv_shard.h), so that the shards
// can take them side by side. One scene a process: SkipHiddenWater and the cube's clocks keep objects of the first one's device.
void OnScene(void (*part)(), bool checked = false) {
  static bool used = false;
  if (used) return Check(false, "all levers: a second scene in one process (more shards, or --shard only:<group>)");
  used = true;
  const auto orig = ptiming::g_orig;
  const auto stands = ptiming::g_classStands;
  const auto early = ptiming::g_earlyBoundary.load();
  ID3D11Device* const dev = shadowinst::g_device;
  const uint32_t ops = sfilt::g_opMask.load();
  const uint64_t quad = g_quadFrame.load();
  const auto terr = tslots::g_terrOrig;
  const tslots::MatFn mat[2] = {tslots::g_matOrig[0], tslots::g_matOrig[1]};
  const bool dedupe = g_hookFlags.texDedupe.load(), attached = texbind::g_attached.load();
  const auto env = thold::g_env;
  const auto varOf = eolive::fastp::g_varOf;
  const auto gap = w1::g_gapMs;
  const uint32_t hookLean = g_hookLean.load();
  const bool timer = timercache::g_on.exchange(true);  // StreamDedupe's: the cheaper look asks for a texture once a tick
  chainfast::Shutdown();
  {
    tculltest::Keep keep;
    World world;
    W = &world;
    if (const char* s = getenv("QV_ALL080_SEED")) world.r.seed(static_cast<unsigned>(atoi(s))), world.u.r.seed(static_cast<unsigned>(atoi(s)) + 5);
    ptiming::g_topTid = GetCurrentThreadId();
    k = Keys{}, g_itemsStep = 0;
    if (!Make()) Check(false, "all levers: the scene on WARP");
    else if (Begin(checked)) part();
    // everything out, as the payload's shutdown does it
    CullKey(false), TreeKey(0);
    w1::g_mode = 0, w1::Shutdown();
    cculltest::Filter(world.c, false);
    co::g_mode = 0, sfast::g_cubeDispatch = nullptr, sfast::g_cubeOnSet = nullptr, sfast::g_cubeLive = false, ptiming::g_cubeEnd = nullptr;
    sfast::Shutdown(), chainfast::Shutdown(), chainfast::ReleasePrivate();
    cubemerge::Release(), co::g_way = co::kUndecided, co::g_dead = false, co::g_why = "", co::g_phase = co::kChecking;
    world.cap.reset();
    ptiming::g_orig = orig, ptiming::g_classStands = stands, ptiming::g_earlyBoundary = early, ptiming::g_intercept = nullptr;
    w1::g_vtKind.clear(), w1::g_gapMs = gap;
    ei::LvEnd();
    ev::EndV();
    ei::g_viewWanted = ei::g_cascWanted = false, ei::g_mid = {};
    vbsp::g_small = false, ccull::g_focusWant = false, SetHookLean(hookLean), timercache::g_on = timer;
    ei::g_phase = ei::kOff, ei::g_dead = false, ei::g_watch = false, ei::g_quiet = false;
    tslots::g_obs = nullptr;
    ei::ResetState();
    eiguard::Begin(0), eiguard::g_hooked = false, eiguard::g_gen = 0;
    eolive::fastp::g_varOf = varOf;
    ei::FreeBufs(), ev::FreeV();
    for (ID3D11Query*& q : ei::g_ends) tculltest::Rel(q);
    tslots::g_terrOrig = terr, tslots::g_matOrig[0] = mat[0], tslots::g_matOrig[1] = mat[1];
    g_hookFlags.texDedupe = dedupe, texbind::g_attached = attached;
    thold::ResetAll(), thold::g_on = false, thold::g_env = env;
    tculltest::Rel(ei::g_argsU), tculltest::Rel(ei::g_argsBuf), tculltest::Rel(ei::g_dsTex), tculltest::Rel(ei::g_dsv);
    ei::rig::Destroy();
    w1test::Rig& r = w1test::g_rig;
    for (auto* p : {&r.ds, &r.gb, &r.mask, &r.refr}) tculltest::Rel(*p);
    for (auto* p : {&r.gbRtv, &r.maskRtv, &r.refrRtv}) tculltest::Rel(*p);
    for (auto* p : {&r.dssMark, &r.dssOff, &r.dssPlain}) tculltest::Rel(*p);
    tculltest::Rel(r.dsv), tculltest::Rel(r.cbM), tculltest::Rel(r.cbW), tculltest::Rel(r.vs), tculltest::Rel(r.ps), tculltest::Rel(r.ctx), tculltest::Rel(r.dev);
    r = w1test::Rig{}, w1test::g_camPitch = 0;
    ccull::g_source = &ccull::kSource, ccull::g_checkEvery = 0, ccull::g_floorTris = 3000000, memset(ccull::g_testVs, 0, 16);
    clevertest::Alive(), clevertest::Clean();
    world.grass.Release(), world.clearBuf.Release();
    tculltest::Rel(world.grassCs), tculltest::Rel(world.clearCs);
    if (world.f) eshd::g_passLabel.erase(&world.f->gb), eshd::g_passSsao.erase(&world.f->gb);
    vbsp::ReleaseAll();
    W = nullptr;
  }
  shadowinst::g_device = dev, sfilt::g_opMask = ops, g_quadFrame = quad;
}
void Run() { Gates(), OnScene(&Together, true); }
void RunPlanted() { OnScene([] { Planted(), Missions(); }); }
void RunRefused() { OnScene(&NoMemory); }
}  // namespace alltest
