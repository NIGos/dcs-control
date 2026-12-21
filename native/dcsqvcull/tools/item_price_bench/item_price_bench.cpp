// What it costs to TAKE a terrain item's commands at DCS's draw, and to REPLAY them in a later view ([TerrainHold], the gate before its flight;
// notes/terrain-workers-lifetime.md). Standalone, no DCS, no hook: a real D3D11 device and the commands of one recorded G-buffer view (trace.py).
//
// Arms, in a new random order each round, every one over the whole view:
//   A1 A2   the view as DCS issues it: constants into the effect's store, UpdateSubresource, the changed bindings, the draw. The split filter's shadow
//           (split_filter.h) and the renderer's view cache (dx11backend setShaderResources, srv_tail_trim.h) are written as they are live, in all arms
//   T       the same, and at each draw the item is taken: read from those two shadows and the draw's own arguments, never from a call we listen to.
//           A packet holds what changed since the packet before it, the constants' bytes and the draw's arguments
//   TR      as T, and each object a packet names is AddRef'd and released at the next taking (who else holds them is not proved)
//   RD      the packets drawn on the immediate context, the constants by UpdateSubresource
//   RO      the same, the constants in one dynamic buffer mapped once per view (no overwrite), bound with offsets
//   RL      the packets in command lists of `list` items, recorded in this round on a deferred context (not timed); ExecuteCommandList is timed
//   RS      as RL, and after each list the state its last item left is put back on the immediate context and in the two shadows, as DCS's next own
//           item expects it (DCS's effect bookkeeping is not in it)
// Taking = T - A or TR - A, A = the mean of A1 and A2. A1 - A2 is the noise.
// `cold`: other memory is walked before each arm, so that nothing of it is in the caches.
//
// Cheaper than live, so the prices are lower bounds: DCS's own code between two items (it pushes ours out of the caches), the hook's entry, finding the
// item, the streaming requests (0.064 us, measured live).
// Before any timing: every draw's full state rebuilt from the packets must equal the state the view drew with (exit 3 if not).
//
//   item_price_bench.exe <trace.txt> [rounds 300] [list 64] [cold MB 0]
#define NOMINMAX
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxguid.lib")

namespace {
void Ok(HRESULT h, const char* what) {
  if (SUCCEEDED(h)) return;
  printf("FAILED %s 0x%08lx\n", what, static_cast<unsigned long>(h));
  exit(2);
}

constexpr int kViews = 128, kCbs = 14, kVbs = 7;
struct Set {
  uint8_t stage, slot;
  void* p;
};
struct Item {
  int kind;
  std::vector<std::pair<ID3D11Buffer*, uint32_t>> ups;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  std::vector<Set> cb, srv, vb;
  ID3D11Buffer* ib = nullptr;
  UINT args[5] = {3, 1, 0, 0, 0};
};
std::vector<Item> g_items;

ID3D11Device* g_dev;
ID3D11DeviceContext* g_ctx;
ID3D11DeviceContext1* g_c1;
ID3D11DeviceContext *g_def;
ID3D11DeviceContext1* g_def1;
ID3D11InputLayout* g_il;
ID3D11RenderTargetView* g_rtv;
ID3D11DepthStencilView* g_dsv;
ID3D11Buffer *g_argBuf, *g_ring;
ID3D11Query* g_done;
constexpr UINT kRing = 4u << 20;

// What the split filter and the renderer already keep (the same fields; the ranges are what srv_tail_trim.h's update returns for its own call).
struct Shadow {
  void *vs, *ps, *il;
  void* cb[2][kCbs];
  UINT topo;
  void* views[2][kViews];
  uint32_t lo[2], hi[2];  // slots the last bind changed
};
Shadow g_sh;
struct Ia {  // the draw call's own arguments
  ID3D11Buffer* vb[kVbs];
  UINT stride[kVbs], off[kVbs];
  ID3D11Buffer* ib;
};
Ia g_ia;
alignas(64) uint8_t g_store[65536];  // the effect's constant store
alignas(64) uint8_t g_const[65536];

// A packet: header, then `nCb` buffers, the views of both stages, `nVb` streams, the constants.
struct Pk {
  uint32_t bytes, upBytes;
  uint8_t kind, what, nCb, nVb;  // what: 1 vs, 2 ps, 4 ib
  uint8_t lo[2], n[2];
  void *vs, *ps;
  ID3D11Buffer *ib, *up;
  UINT args[5];
  uint32_t pad;
};
struct PkSet {
  void* p;
  uint32_t stage, slot;
};
std::vector<uint8_t> g_pk;
size_t g_pkEnd = 0;
uint32_t g_nPk = 0;
struct Taken {
  void *vs, *ps;
  void* cb[2][kCbs];
  Ia ia;
} g_last;
std::vector<IUnknown*> g_refs;

template <bool kRef>
__forceinline void* Hold(void* p) {
  if (kRef && p) static_cast<IUnknown*>(p)->AddRef(), g_refs.push_back(static_cast<IUnknown*>(p));
  return p;
}
template <bool kRef>
__declspec(noinline) void Take(int kind, ID3D11Buffer* up, uint32_t upBytes, const UINT* args) {
  uint8_t* at = g_pk.data() + g_pkEnd;
  Pk& k = *reinterpret_cast<Pk*>(at);
  uint8_t* w = at + sizeof(Pk);
  k.kind = static_cast<uint8_t>(kind), k.what = 0, k.nCb = k.nVb = 0;
  if (g_sh.vs != g_last.vs) k.vs = Hold<kRef>(g_last.vs = g_sh.vs), k.what |= 1;
  if (g_sh.ps != g_last.ps) k.ps = Hold<kRef>(g_last.ps = g_sh.ps), k.what |= 2;
  for (uint32_t s = 0; s < 2; ++s)
    for (uint32_t i = 0; i < kCbs; ++i)
      if (g_sh.cb[s][i] != g_last.cb[s][i]) {
        *reinterpret_cast<PkSet*>(w) = {Hold<kRef>(g_last.cb[s][i] = g_sh.cb[s][i]), s, i};
        w += sizeof(PkSet), ++k.nCb;
      }
  for (int s = 0; s < 2; ++s) {
    const uint32_t lo = g_sh.lo[s], hi = g_sh.hi[s];
    k.lo[s] = static_cast<uint8_t>(lo), k.n[s] = static_cast<uint8_t>(hi - lo);
    for (uint32_t i = lo; i < hi; ++i) *reinterpret_cast<void**>(w) = Hold<kRef>(g_sh.views[s][i]), w += 8;
    g_sh.lo[s] = g_sh.hi[s] = 0;
  }
  for (uint32_t i = 0; i < kVbs; ++i)
    if (g_ia.vb[i] != g_last.ia.vb[i] || g_ia.stride[i] != g_last.ia.stride[i] || g_ia.off[i] != g_last.ia.off[i]) {
      g_last.ia.vb[i] = g_ia.vb[i], g_last.ia.stride[i] = g_ia.stride[i], g_last.ia.off[i] = g_ia.off[i];
      *reinterpret_cast<PkSet*>(w) = {Hold<kRef>(g_ia.vb[i]), g_ia.stride[i], i};
      w += sizeof(PkSet), ++k.nVb;
    }
  if (g_ia.ib != g_last.ia.ib) k.ib = static_cast<ID3D11Buffer*>(Hold<kRef>(g_last.ia.ib = g_ia.ib)), k.what |= 4;
  memcpy(k.args, args, sizeof(k.args));
  k.up = up, k.upBytes = upBytes;
  memcpy(w, g_store, upBytes);
  w += (upBytes + 15) & ~15u;
  k.bytes = static_cast<uint32_t>(w - at);
  g_pkEnd += k.bytes, ++g_nPk;
}

__declspec(noinline) void BindViews(ID3D11DeviceContext* c, int stage, uint32_t lo, uint32_t n, void* const* v) {
  auto* p = reinterpret_cast<ID3D11ShaderResourceView* const*>(v);
  if (stage) c->PSSetShaderResources(lo, n, p);
  else c->VSSetShaderResources(lo, n, p);
}

enum Arm { kA1, kA2, kT, kTR, kRD, kRO, kRL, kRS, kArms };
const char* const kArmNames[kArms] = {"A1", "A2", "T", "TR", "RD", "RO", "RL", "RS"};

// The view as DCS issues it. take: 0 no, 1 packets, 2 packets that hold references.
template <int kTake>
__declspec(noinline) void Stock() {
  if (kTake) {
    g_pkEnd = 0, g_nPk = 0;
    memset(&g_last, 0xff, sizeof(g_last));
    if (kTake == 2) {
      for (IUnknown* p : g_refs) p->Release();
      g_refs.clear();
    }
  }
  memset(&g_sh, 0, sizeof(g_sh)), memset(&g_ia, 0, sizeof(g_ia));
  for (UINT& s : g_ia.stride) s = 16;
  uint32_t turn = 0;
  for (const Item& it : g_items) {
    ID3D11Buffer* up = nullptr;
    uint32_t upBytes = 0;
    for (const auto& u : it.ups) {
      memcpy(g_store, g_const + (turn++ & 255) * 16, u.second);
      g_ctx->UpdateSubresource(u.first, 0, nullptr, g_store, 0, 0);
      up = u.first, upBytes = u.second;
    }
    if (it.vs) g_sh.vs = it.vs, g_ctx->VSSetShader(it.vs, nullptr, 0);
    if (it.ps) g_sh.ps = it.ps, g_ctx->PSSetShader(it.ps, nullptr, 0);
    for (const Set& s : it.cb) {
      g_sh.cb[s.stage][s.slot] = s.p;
      auto* b = static_cast<ID3D11Buffer*>(s.p);
      if (s.stage) g_ctx->PSSetConstantBuffers(s.slot, 1, &b);
      else g_ctx->VSSetConstantBuffers(s.slot, 1, &b);
    }
    for (size_t i = 0; i < it.srv.size();) {  // sorted: one stage, then the other; one call from the first to the last slot that changed
      const int st = it.srv[i].stage;
      const uint32_t lo = it.srv[i].slot;
      uint32_t hi = lo;
      for (; i < it.srv.size() && it.srv[i].stage == st; ++i) hi = it.srv[i].slot, g_sh.views[st][hi] = it.srv[i].p;
      g_sh.lo[st] = lo, g_sh.hi[st] = hi + 1;
      BindViews(g_ctx, st, lo, hi + 1 - lo, g_sh.views[st] + lo);
    }
    for (const Set& s : it.vb) g_ia.vb[s.slot] = static_cast<ID3D11Buffer*>(s.p);
    if (it.ib) g_ia.ib = it.ib;
    g_ctx->IASetVertexBuffers(0, kVbs, g_ia.vb, g_ia.stride, g_ia.off);
    g_ctx->IASetIndexBuffer(g_ia.ib, DXGI_FORMAT_R16_UINT, 0);
    if (it.kind) g_ctx->DrawIndexedInstancedIndirect(g_argBuf, it.args[4]);
    else g_ctx->DrawIndexed(it.args[0], it.args[2], 0);
    if (kTake) Take<kTake == 2>(it.kind, up, upBytes, it.args);
  }
}

// Packets [from, from + n) into `c`. ring: the constants' offsets, or null: UpdateSubresource.
__declspec(noinline) const uint8_t* Replay(ID3D11DeviceContext* c, ID3D11DeviceContext1* c1, const uint8_t* at, uint32_t n, bool ring, UINT* ringAt) {
  for (uint32_t q = 0; q < n; ++q) {
    const Pk& k = *reinterpret_cast<const Pk*>(at);
    const uint8_t* r = at + sizeof(Pk);
    if (k.what & 1) c->VSSetShader(static_cast<ID3D11VertexShader*>(k.vs), nullptr, 0);
    if (k.what & 2) c->PSSetShader(static_cast<ID3D11PixelShader*>(k.ps), nullptr, 0);
    const PkSet* cb = reinterpret_cast<const PkSet*>(r);
    for (int i = 0; i < k.nCb; ++i) {
      auto* b = static_cast<ID3D11Buffer*>(cb[i].p);
      if (ring && cb[i].slot == 0) continue;  // the item's own constants: below
      if (cb[i].stage) c->PSSetConstantBuffers(cb[i].slot, 1, &b);
      else c->VSSetConstantBuffers(cb[i].slot, 1, &b);
    }
    r += k.nCb * sizeof(PkSet);
    for (int s = 0; s < 2; ++s)
      if (k.n[s]) BindViews(c, s, k.lo[s], k.n[s], reinterpret_cast<void* const*>(r)), r += k.n[s] * 8;
    const PkSet* vb = reinterpret_cast<const PkSet*>(r);
    for (int i = 0; i < k.nVb; ++i) {
      auto* b = static_cast<ID3D11Buffer*>(vb[i].p);
      const UINT off = 0;
      c->IASetVertexBuffers(vb[i].slot, 1, &b, &vb[i].stage, &off);
    }
    r += k.nVb * sizeof(PkSet);
    if (k.what & 4) c->IASetIndexBuffer(k.ib, DXGI_FORMAT_R16_UINT, 0);
    if (k.upBytes) {
      if (ring) {
        const UINT first = *ringAt / 16, num = ((k.upBytes + 255) & ~255u) / 16;
        c1->VSSetConstantBuffers1(0, 1, &g_ring, &first, &num);
        c1->PSSetConstantBuffers1(0, 1, &g_ring, &first, &num);
        *ringAt += num * 16;
      } else {
        c->UpdateSubresource(k.up, 0, nullptr, r, 0, 0);
      }
    }
    if (k.kind) c->DrawIndexedInstancedIndirect(g_argBuf, k.args[4]);
    else c->DrawIndexed(k.args[0], k.args[2], 0);
    at += k.bytes;
  }
  return at;
}
void FillRing() {
  D3D11_MAPPED_SUBRESOURCE m;
  static bool first = true;
  Ok(g_ctx->Map(g_ring, 0, first ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m), "Map ring");  // the GPU is idle here
  first = false;
  auto* out = static_cast<uint8_t*>(m.pData);
  const uint8_t* at = g_pk.data();
  for (uint32_t q = 0; q < g_nPk; ++q) {
    const Pk& k = *reinterpret_cast<const Pk*>(at);
    if (k.upBytes) memcpy(out, at + k.bytes - ((k.upBytes + 15) & ~15u), k.upBytes), out += (k.upBytes + 255) & ~255u;
    at += k.bytes;
  }
  g_ctx->Unmap(g_ring, 0);
}

void Targets(ID3D11DeviceContext* c) {
  c->ClearState();
  c->OMSetRenderTargets(1, &g_rtv, g_dsv);
  const D3D11_VIEWPORT vp{0, 0, 64, 64, 0, 1};
  c->RSSetViewports(1, &vp);
  c->IASetInputLayout(g_il);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}
void Idle() {
  g_ctx->End(g_done);
  g_ctx->Flush();
  BOOL b = FALSE;
  while (g_ctx->GetData(g_done, &b, sizeof(b), 0) != S_OK) Sleep(0);
}

// ---------------------------------------------------------------------------
struct State {
  void *vs, *ps, *cb[2][kCbs], *views[2][kViews], *vb[kVbs], *ib;
  uint32_t kind, idx, up;
};
// The state after the packet at `at`; returns the next one.
const uint8_t* Follow(State& b, const uint8_t* at) {
  const Pk& k = *reinterpret_cast<const Pk*>(at);
  const uint8_t* r = at + sizeof(Pk);
  if (k.what & 1) b.vs = k.vs;
  if (k.what & 2) b.ps = k.ps;
  if (k.what & 4) b.ib = k.ib;
  for (int i = 0; i < k.nCb; ++i, r += sizeof(PkSet)) {
    auto& s = *reinterpret_cast<const PkSet*>(r);
    b.cb[s.stage][s.slot] = s.p;
  }
  for (int s = 0; s < 2; ++s)
    for (int i = 0; i < k.n[s]; ++i, r += 8) b.views[s][k.lo[s] + i] = *reinterpret_cast<void* const*>(r);
  for (int i = 0; i < k.nVb; ++i, r += sizeof(PkSet)) {
    auto& s = *reinterpret_cast<const PkSet*>(r);
    b.vb[s.slot] = s.p;
  }
  b.kind = k.kind, b.idx = k.args[0], b.up = k.upBytes;
  return at + k.bytes;
}
// Everything bound so far, for a list that starts in the middle.
void Put(ID3D11DeviceContext* c, const State& s, bool own = false) {
  c->VSSetShader(static_cast<ID3D11VertexShader*>(s.vs), nullptr, 0);
  c->PSSetShader(static_cast<ID3D11PixelShader*>(s.ps), nullptr, 0);
  const UINT from = own ? 0 : 1;  // slot 0: the item's own constants, in the ring inside a list
  c->VSSetConstantBuffers(from, kCbs - from, reinterpret_cast<ID3D11Buffer* const*>(s.cb[0] + from));
  c->PSSetConstantBuffers(from, kCbs - from, reinterpret_cast<ID3D11Buffer* const*>(s.cb[1] + from));
  for (int st = 0; st < 2; ++st) BindViews(c, st, 0, kViews, s.views[st]);
  UINT stride[kVbs], off[kVbs] = {};
  for (UINT& x : stride) x = 16;
  c->IASetVertexBuffers(0, kVbs, reinterpret_cast<ID3D11Buffer* const*>(s.vb), stride, off);
  c->IASetIndexBuffer(static_cast<ID3D11Buffer*>(s.ib), DXGI_FORMAT_R16_UINT, 0);
}
// Every draw's state from the trace against the one the packets give.
bool SameStates() {
  State a, b;
  memset(&a, 0, sizeof(a)), memset(&b, 0, sizeof(b));
  const uint8_t* at = g_pk.data();
  for (const Item& it : g_items) {
    if (it.vs) a.vs = it.vs;
    if (it.ps) a.ps = it.ps;
    for (const Set& s : it.cb) a.cb[s.stage][s.slot] = s.p;
    for (const Set& s : it.srv) a.views[s.stage][s.slot] = s.p;
    for (const Set& s : it.vb) a.vb[s.slot] = s.p;
    if (it.ib) a.ib = it.ib;
    a.kind = static_cast<uint32_t>(it.kind), a.idx = it.args[0], a.up = it.ups.empty() ? 0 : it.ups.back().second;
    at = Follow(b, at);
    if (memcmp(&a, &b, sizeof(a))) return false;
  }
  return at == g_pk.data() + g_pkEnd;
}

void Load(const char* path) {
  FILE* f = nullptr;
  (void)fopen_s(&f, path, "r");
  if (!f) printf("no trace %s\n", path), exit(2);
  std::map<int, uint32_t> cbSize;
  struct L {
    char op;
    int a, b, c;
  };
  std::vector<L> ls;
  char line[128];
  while (fgets(line, sizeof(line), f)) {
    L l{line[0], 0, 0, 0};
    sscanf_s(line + 1, "%d %d %d", &l.a, &l.b, &l.c);
    if (l.op == 'U') cbSize[l.a] = (std::max)(cbSize[l.a], static_cast<uint32_t>(l.b));
    ls.push_back(l);
  }
  fclose(f);
  auto buffer = [&](UINT bytes, UINT bind) {
    D3D11_BUFFER_DESC d{bytes, D3D11_USAGE_DEFAULT, bind, 0, 0, 0};
    std::vector<uint8_t> zero(bytes);
    D3D11_SUBRESOURCE_DATA init{zero.data(), 0, 0};
    ID3D11Buffer* b = nullptr;
    Ok(g_dev->CreateBuffer(&d, &init, &b), "CreateBuffer");
    return b;
  };
  std::map<int, ID3D11Buffer*> cbs, geo;
  std::map<int, ID3D11ShaderResourceView*> views;
  std::map<int, ID3D11VertexShader*> vss;
  std::map<int, ID3D11PixelShader*> pss;
  auto cb = [&](int id) {
    auto& b = cbs[id];
    if (!b) b = buffer(cbSize.count(id) ? (cbSize[id] + 15) & ~15u : 4096, D3D11_BIND_CONSTANT_BUFFER);
    return b;
  };
  auto gb = [&](int id) {
    auto& b = geo[id];
    if (!b) b = buffer(256, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER);
    return b;
  };
  auto view = [&](int id) -> ID3D11ShaderResourceView* {
    if (!id) return nullptr;
    auto& v = views[id];
    if (!v) {
      D3D11_TEXTURE2D_DESC d{4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
      uint32_t px[16] = {};
      D3D11_SUBRESOURCE_DATA init{px, 16, 0};
      ID3D11Texture2D* t = nullptr;
      Ok(g_dev->CreateTexture2D(&d, &init, &t), "CreateTexture2D");
      Ok(g_dev->CreateShaderResourceView(t, nullptr, &v), "CreateShaderResourceView");
      t->Release();
    }
    return v;
  };
  auto code = [&](int id, bool ps) {
    const std::string n = std::to_string(id) + ".0";
    const std::string s =
        "cbuffer A:register(b0){float4 a[8];} cbuffer B:register(b7){float4 b[8];} cbuffer C:register(b5){float4 c[8];} Texture2D t[9]:register(t0);"
        "Texture2D u:register(t87);"
        "float4 vs(float4 p:POSITION):SV_Position{return float4(-9,-9,0,1)+p*0+(a[7]+b[1]+c[1]+u.Load(0)+t[0].Load(0)+t[1].Load(0)+t[2].Load(0))*0.0001+" + n + "*1e-9;}"
        "float4 ps():SV_Target{float4 r=a[7]+b[1]+c[1]+u.Load(0)+" + n + ";for(int i=0;i<6;++i)r+=t[i].Load(0);return r;}";
    ID3DBlob *b = nullptr, *e = nullptr;
    const HRESULT h = D3DCompile(s.c_str(), s.size(), nullptr, nullptr, nullptr, ps ? "ps" : "vs", ps ? "ps_5_0" : "vs_5_0", 0, 0, &b, &e);
    if (FAILED(h)) printf("%s\n", e ? static_cast<const char*>(e->GetBufferPointer()) : "?");
    Ok(h, "D3DCompile");
    return b;
  };
  for (const L& l : ls) {
    if (l.op == 'I') {
      g_items.push_back({});
      g_items.back().kind = l.a;
      continue;
    }
    Item& it = g_items.back();
    switch (l.op) {
      case 'U': it.ups.push_back({cb(l.a), static_cast<uint32_t>(l.b)}); break;
      case 'V': {
        auto& v = vss[l.a];
        if (!v) {
          ID3DBlob* b = code(l.a, false);
          Ok(g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &v), "CreateVertexShader");
          const D3D11_INPUT_ELEMENT_DESC e{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
          if (!g_il) Ok(g_dev->CreateInputLayout(&e, 1, b->GetBufferPointer(), b->GetBufferSize(), &g_il), "CreateInputLayout");
          b->Release();
        }
        it.vs = v;
        break;
      }
      case 'P': {
        auto& v = pss[l.a];
        if (!v) {
          ID3DBlob* b = code(l.a, true);
          Ok(g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &v), "CreatePixelShader");
          b->Release();
        }
        it.ps = v;
        break;
      }
      case 'C': it.cb.push_back({static_cast<uint8_t>(l.a), static_cast<uint8_t>(l.b), cb(l.c)}); break;
      case 'T': it.srv.push_back({static_cast<uint8_t>(l.a), static_cast<uint8_t>(l.b), view(l.c)}); break;
      case 'B': it.vb.push_back({0, static_cast<uint8_t>(l.a), gb(l.b)}); break;
      case 'X': it.ib = gb(l.a); break;
    }
  }
  for (Item& it : g_items)
    std::sort(it.srv.begin(), it.srv.end(), [](const Set& a, const Set& b) { return a.stage != b.stage ? a.stage < b.stage : a.slot < b.slot; });
  printf("trace: %zu items; %zu constant buffers, %zu vertex and index buffers, %zu views, %zu vertex and %zu pixel shaders\n", g_items.size(), cbs.size(),
         geo.size(), views.size(), vss.size(), pss.size());
}

struct Stat {
  double med, mad, mean, se;
};
Stat Of(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  Stat s{};
  s.med = v[v.size() / 2];
  const size_t cut = v.size() / 10;
  double sum = 0, sq = 0;
  const size_t n = v.size() - 2 * cut;
  for (size_t i = cut; i < v.size() - cut; ++i) sum += v[i];
  s.mean = sum / static_cast<double>(n);
  for (size_t i = 0; i < v.size(); ++i) {  // winsorised: the standard error of a trimmed mean
    const double x = v[(std::min)((std::max)(i, cut), v.size() - cut - 1)] - s.mean;
    sq += x * x;
  }
  s.se = std::sqrt(sq / static_cast<double>(v.size() - 1)) / (0.8 * std::sqrt(static_cast<double>(v.size())));
  std::vector<double> d;
  for (double x : v) d.push_back(std::fabs(x - s.med));
  std::sort(d.begin(), d.end());
  s.mad = d[d.size() / 2];
  return s;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return printf("item_price_bench <trace.txt> [rounds] [items per list] [cold MB]\n"), 2;
  const int rounds = argc > 2 ? atoi(argv[2]) : 300;
  const uint32_t perList = argc > 3 ? static_cast<uint32_t>(atoi(argv[3])) : 64;
  const size_t coldMb = argc > 4 ? static_cast<size_t>(atoi(argv[4])) : 0;
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  Ok(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx), "D3D11CreateDevice");
  Ok(g_ctx->QueryInterface(IID_PPV_ARGS(&g_c1)), "ID3D11DeviceContext1");
  Ok(g_dev->CreateDeferredContext(0, &g_def), "CreateDeferredContext");
  Ok(g_def->QueryInterface(IID_PPV_ARGS(&g_def1)), "ID3D11DeviceContext1");
  D3D11_FEATURE_DATA_THREADING th{};
  g_dev->CheckFeatureSupport(D3D11_FEATURE_THREADING, &th, sizeof(th));
  {
    IDXGIDevice* x = nullptr;
    IDXGIAdapter* a = nullptr;
    DXGI_ADAPTER_DESC d{};
    if (SUCCEEDED(g_dev->QueryInterface(IID_PPV_ARGS(&x))) && SUCCEEDED(x->GetAdapter(&a))) a->GetDesc(&d);
    printf("device: %ls, driver command lists %d\n", d.Description, th.DriverCommandLists);
  }
  Load(argv[1]);
  {
    D3D11_TEXTURE2D_DESC d{64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D* t = nullptr;
    Ok(g_dev->CreateTexture2D(&d, nullptr, &t), "target");
    Ok(g_dev->CreateRenderTargetView(t, nullptr, &g_rtv), "target view");
    d.Format = DXGI_FORMAT_D32_FLOAT, d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    Ok(g_dev->CreateTexture2D(&d, nullptr, &t), "depth");
    Ok(g_dev->CreateDepthStencilView(t, nullptr, &g_dsv), "depth view");
    const UINT args[5] = {3, 1, 0, 0, 0};
    D3D11_BUFFER_DESC b{32, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
    uint8_t zero[32] = {};
    memcpy(zero, args, sizeof(args));
    D3D11_SUBRESOURCE_DATA init{zero, 0, 0};
    Ok(g_dev->CreateBuffer(&b, &init, &g_argBuf), "arguments");
    D3D11_BUFFER_DESC r{kRing, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    Ok(g_dev->CreateBuffer(&r, nullptr, &g_ring), "ring");
    const D3D11_QUERY_DESC q{D3D11_QUERY_EVENT, 0};
    Ok(g_dev->CreateQuery(&q, &g_done), "query");
  }
  g_pk.resize(8u << 20);
  g_refs.reserve(1u << 16);
  std::mt19937 rng(1234);
  for (uint8_t& x : g_const) x = static_cast<uint8_t>(rng() & 0x3f);
  for (int i = 0; i < 20; ++i) Targets(g_ctx), Stock<1>(), Idle();
  if (!SameStates()) return printf("FAILED: a draw's state from the packets differs from the view's\n"), 3;
  size_t ring = 0;
  for (const uint8_t* at = g_pk.data(); at < g_pk.data() + g_pkEnd; at += reinterpret_cast<const Pk*>(at)->bytes)
    ring += (reinterpret_cast<const Pk*>(at)->upBytes + 255) & ~255u;
  printf("packets: %u, %.0f bytes each; every draw's state rebuilt from them is the view's; constants %zu KB in the ring\n", g_nPk,
         static_cast<double>(g_pkEnd) / g_nPk, ring / 1024);
  if (ring > kRing) return printf("FAILED: the ring is too small\n"), 2;
  std::vector<uint64_t> cold(coldMb << 17, 1);
  volatile uint64_t sink = 0;
  LARGE_INTEGER hz;
  QueryPerformanceFrequency(&hz);
  auto now = [&] {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1e6 / static_cast<double>(hz.QuadPart);
  };
  std::vector<double> us[kArms], rec;
  const double n = static_cast<double>(g_items.size());
  for (int r = -10; r < rounds; ++r) {
    int order[kArms];
    for (int i = 0; i < kArms; ++i) order[i] = i;
    std::shuffle(order, order + kArms, rng);
    for (int a : order) {
      std::vector<ID3D11CommandList*> lists;
      std::vector<State> after;
      double recUs = 0;
      if (a == kRL || a == kRS) {
        FillRing();
        const double t = now();
        const uint8_t* at = g_pk.data();
        UINT ringAt = 0;
        State s;
        memset(&s, 0, sizeof(s));
        for (uint32_t i = 0; i < g_nPk; i += perList) {
          Targets(g_def);
          if (i) Put(g_def, s);
          const uint8_t* p = at;
          at = Replay(g_def, g_def1, at, (std::min)(perList, g_nPk - i), true, &ringAt);
          while (p < at) p = Follow(s, p);
          ID3D11CommandList* l = nullptr;
          Ok(g_def->FinishCommandList(FALSE, &l), "FinishCommandList");
          lists.push_back(l), after.push_back(s);
        }
        recUs = now() - t;
      }
      uint64_t s = 0;
      for (size_t i = 0; i < cold.size(); i += 8) s += cold[i];
      sink = sink + s;
      Targets(g_ctx);
      const double t0 = now();
      switch (a) {
        case kA1:
        case kA2: Stock<0>(); break;
        case kT: Stock<1>(); break;
        case kTR: Stock<2>(); break;
        case kRD: Replay(g_ctx, g_c1, g_pk.data(), g_nPk, false, nullptr); break;
        case kRO: {
          UINT ringAt = 0;
          FillRing();
          Replay(g_ctx, g_c1, g_pk.data(), g_nPk, true, &ringAt);
          break;
        }
        case kRL:
          for (ID3D11CommandList* l : lists) g_ctx->ExecuteCommandList(l, TRUE);
          break;
        case kRS:
          for (size_t i = 0; i < lists.size(); ++i) {
            g_ctx->ExecuteCommandList(lists[i], TRUE);
            const State& q = after[i];
            Put(g_ctx, q, true);
            g_sh.vs = q.vs, g_sh.ps = q.ps;
            memcpy(g_sh.cb, q.cb, sizeof(q.cb)), memcpy(g_sh.views, q.views, sizeof(q.views)), memcpy(g_store, g_const, 256);
          }
          break;
      }
      const double t1 = now();
      Idle();
      for (ID3D11CommandList* l : lists) l->Release();
      if (r < 0) continue;
      us[a].push_back((t1 - t0) / n);
      if (a == kRL) rec.push_back(recUs / n);
    }
  }
  printf("rounds %d, %u items per list, cold %zu MB; us per item: median (median deviation) | trimmed mean +- standard error\n", rounds, perList, coldMb);
  auto line = [](const char* name, const Stat& s) { printf("  %-28s %8.4f (%.4f) | %8.4f +- %.4f\n", name, s.med, s.mad, s.mean, s.se); };
  for (int a = 0; a < kArms; ++a) line(kArmNames[a], Of(us[a]));
  line("recording (another thread's)", Of(rec));
  auto diff = [&](int a, bool ref) {
    std::vector<double> d;
    for (size_t i = 0; i < us[a].size(); ++i) d.push_back(us[a][i] - (ref ? us[kA2][i] : 0.5 * (us[kA1][i] + us[kA2][i])));
    return Of(d);
  };
  line("A1 - A2 (noise)", diff(kA1, true));
  line("taking, T - A", diff(kT, false));
  line("taking with references, TR - A", diff(kTR, false));
  std::vector<double> put;
  for (size_t i = 0; i < us[kRS].size(); ++i) put.push_back((us[kRS][i] - us[kRL][i]) * n / std::ceil(n / perList));
  line("state put back, per LIST", Of(put));
  return 0;
}
