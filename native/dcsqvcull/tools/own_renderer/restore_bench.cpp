// What it costs to leave DCS's state right after our own draws of kept terrain items (OWN-RENDERER.md, section 4). Standalone, no DCS.
// The trace, the packets and the replay are item_price_bench's, included here and not changed. Some items stay DCS's ("stock"), so ours come in runs.
//
// What DCS's next own draw can read, and what each arm puts back:
//   effect values   per effect: the constant store (and its dirty bit), the texture variables, the variables' stamps (archived terrain_rec.h RestoreRaw)
//   caches          the split filter's shadow and the renderer's view cache must say what the context really holds
//   context         constant slot 0: ours is in the ring, DCS's filter would skip a bind it thinks is there
//   not needed      vertex and index buffers (DCS binds them at every draw), topology and layout (one in this trace)
// Arms, per mix of stock items:
//   N1 N2  nothing put back (wrong on purpose: the base, and the noise)
//   E      after each run: caches, slot 0, and each effect the run used, from its LAST item only
//   L      after each run: caches, slot 0; an effect only when a stock item is about to use it, the rest at the end of the view
//   I      as E, but every item of the run writes its effect values (what the archived recorder did)
//   P      as E, and everything is bound again after each run (item_price_bench's Put): the dear case
//   QV QR QI  N plus the streaming request and the full check of the live view: per texture once a view, once a run, at every item
//   QC     as QV, the check only "is a mip swap due": enough if the swap itself, which DCS does on the render thread, is hooked
// Before any timing every arm is checked: at each stock item and at the end, effect values, caches and context must be what an all-stock view leaves.
// N must fail that check.
//
// Assumed, not recorded: one effect per pair of shaders, one stamp per 16 bytes of constants, the layout of effect and texture objects (offsets from
// the disassembly). DCS's own code between two items, which would push ours out of the caches, is missing: warm figures are lower bounds.
//
//   restore_bench.exe <trace> [rounds 300] [share in % 5] [cold MB 0]      rounds 0: run lengths only
#define main ItemPriceMain
#include "../item_price_bench/item_price_bench.cpp"
#undef main
#include <functional>
#include <set>

namespace {
struct FxCb {
  uint8_t p0[0x20];
  uint8_t* backing;
  uint8_t p1[0x34];
  uint32_t dirty;
  uint8_t p2[0x20];
};
static_assert(offsetof(FxCb, dirty) == 0x5c && sizeof(FxCb) == 0x80);
struct FxEff {
  uint8_t p[0x140];
  uint64_t time;
  uint8_t q[0x38];
};
struct FxVar {
  void* p0;
  void** data;
  uint8_t p1[0x28];
  FxEff* eff;
  uint64_t stamp;
  uint8_t p2[8];
};
static_assert(offsetof(FxVar, eff) == 0x38 && offsetof(FxVar, stamp) == 0x40);
constexpr uint32_t kPassSlot = 64;  // shader resources from here on are the pass's, not the item's
constexpr uint32_t kRes = 48, kNum = 32, kStore = 1024;
struct Effect {
  alignas(64) FxEff eff;
  FxCb cb;
  FxVar res[kRes];
  void* value[kRes];
  FxVar num[kNum];
  alignas(64) uint8_t store[kStore];
};
std::vector<std::unique_ptr<Effect>> g_fx;

// Our record of one item: what it leaves in the effect and in the caches.
struct Res {
  uint8_t stage, slot;
  uint16_t var;
  uint32_t tex;
  void* view;
};
struct Rec {
  Effect* fx;
  const uint8_t* bytes;
  void *vs, *ps, *cb[2][kCbs];
  uint32_t eff, up, nRes, firstRes, nOwn;  // nOwn: the item's own come first
  uint32_t count[2];
};
std::vector<Rec> g_rec;
std::vector<Res> g_res;
std::vector<const uint8_t*> g_at;
std::vector<UINT> g_ringAt;
uint32_t g_count[2];  // the view cache's lengths

struct Tex {  // dx11backend DX11Texture, the lines requestMip 0x49e90 and the live view check touch
  uint8_t b[0x700];
};
std::vector<std::unique_ptr<Tex>> g_tex;
std::vector<std::unique_ptr<Tex>> g_texSide;
template <class T>
T& F(void* p, size_t off) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + off); }
volatile uint64_t g_clock = 1;
__declspec(noinline) uint64_t RequestMip(void* t, uint64_t size) {
  F<uint32_t>(t, 0x180) = 1;
  if (F<uint8_t>(F<void*>(t, 0x188), 0x1b0)) size = 0x100000001ull;
  void* q = F<void*>(t, 0x1d8);
  if (!q || F<int>(F<void*>(t, 0x1d0), 8) <= F<int>(t, 0x1c0)) return 0;
  const float want = static_cast<float>((std::max)(static_cast<uint32_t>(size), static_cast<uint32_t>(size >> 32)));
  F<uint32_t>(q, 0) = static_cast<uint32_t>(F<float>(t, 0x1c4) / (want + 1));
  F<uint64_t>(q, 8) = g_clock;
  return 1;
}
struct TexKept {
  void *vt, *inner, *innerVt, *p678, *v190, *s, *p, *vb, *ve, *tb, *te;
  void* views[8];
  float thr[8];
};
std::vector<TexKept> g_kept;
__forceinline bool LiveView(void* t, const TexKept& k) {
  if (F<void*>(t, 0) != k.vt || F<void*>(t, 0x10) != k.inner || F<void*>(k.inner, 0) != k.innerVt) return false;
  if (F<void*>(t, 0x678) != k.p678 || F<void*>(t, 0x190) != k.v190) return false;
  void* s = F<void*>(t, 0x198);
  if (s != k.s || F<void*>(t, 0x1a0) != k.p || !F<uint8_t>(s, 0x40)) return false;
  if (F<void*>(s, 8) != k.vb || F<void*>(s, 0x10) != k.ve || F<void*>(s, 0x28) != k.tb || F<void*>(s, 0x30) != k.te) return false;
  return !memcmp(k.vb, k.views, sizeof(k.views)) && !memcmp(k.tb, k.thr, sizeof(k.thr));
}
using ReqFn = uint64_t (*)(void*, uint64_t);
ReqFn g_vt[24];
std::vector<uint32_t> g_asked;
uint64_t g_bad = 0;

enum Mode { kN1, kN2, kE, kL, kI, kP, kQC, kQV, kQR, kQI, kModes };
const char* const kModeName[kModes] = {"N1", "N2", "E run", "L on demand", "I every item", "P run, all bound again", "QC once a view, short", "QV once a view", "QR once a run",
                                       "QI every item"};
struct Mix {
  std::string name;
  std::vector<uint8_t> stock;
  std::vector<std::pair<uint32_t, uint32_t>> runs;  // ours: [first, end)
  uint32_t own = 0;
};
std::vector<State> g_after;  // the trace's state after each item

__forceinline void PutEffect(const Rec& r) {
  Effect& e = *r.fx;
  memcpy(e.cb.backing, r.bytes, r.up);
  e.cb.dirty |= 1;
  const Res* q = g_res.data() + r.firstRes;
  for (uint32_t k = 0; k < r.nOwn; ++k) *e.res[q[k].var].data = q[k].view;
  const uint32_t n = (r.up + 15) / 16;
  for (uint32_t k = 0; k < n; ++k) e.num[k].stamp = e.num[k].eff->time;
}
// The caches as DCS's own Apply of the run's last item leaves them, and its constant buffer back in slot 0.
__forceinline void PutCaches(const Rec& r) {
  g_sh.vs = r.vs, g_sh.ps = r.ps;
  memcpy(g_sh.cb, r.cb, sizeof(g_sh.cb));
  for (int s = 0; s < 2; ++s) memset(g_sh.views[s], 0, (std::max)(g_count[s], r.count[s]) * sizeof(void*)), g_count[s] = r.count[s];
  const Res* q = g_res.data() + r.firstRes;
  for (uint32_t k = 0; k < r.nRes; ++k) g_sh.views[q[k].stage][q[k].slot] = q[k].view;
  auto *v = static_cast<ID3D11Buffer*>(r.cb[0][0]), *p = static_cast<ID3D11Buffer*>(r.cb[1][0]);
  g_ctx->VSSetConstantBuffers(0, 1, &v);
  g_ctx->PSSetConstantBuffers(0, 1, &p);
}
__declspec(noinline) void StockOne(const Item& it, const Rec& r, uint32_t& turn) {  // item_price_bench's Stock, one item, and its effect values
  PutEffect(r);
  for (const auto& u : it.ups) {
    memcpy(g_store, g_const + (turn++ & 255) * 16, u.second);
    g_ctx->UpdateSubresource(u.first, 0, nullptr, g_store, 0, 0);
  }
  if (it.vs) g_sh.vs = it.vs, g_ctx->VSSetShader(it.vs, nullptr, 0);
  if (it.ps) g_sh.ps = it.ps, g_ctx->PSSetShader(it.ps, nullptr, 0);
  for (const Set& s : it.cb) {
    g_sh.cb[s.stage][s.slot] = s.p;
    auto* b = static_cast<ID3D11Buffer*>(s.p);
    if (s.stage) g_ctx->PSSetConstantBuffers(s.slot, 1, &b);
    else g_ctx->VSSetConstantBuffers(s.slot, 1, &b);
  }
  for (size_t i = 0; i < it.srv.size();) {
    const int st = it.srv[i].stage;
    const uint32_t lo = it.srv[i].slot;
    uint32_t hi = lo;
    for (; i < it.srv.size() && it.srv[i].stage == st; ++i) hi = it.srv[i].slot, g_sh.views[st][hi] = it.srv[i].p;
    BindViews(g_ctx, st, lo, hi + 1 - lo, g_sh.views[st] + lo);
  }
  g_count[0] = r.count[0], g_count[1] = r.count[1];
}
__forceinline void StockDraw(const Item& it, const State& s) {
  UINT stride[kVbs], off[kVbs] = {};
  for (UINT& x : stride) x = 16;
  g_ctx->IASetVertexBuffers(0, kVbs, reinterpret_cast<ID3D11Buffer* const*>(s.vb), stride, off);
  g_ctx->IASetIndexBuffer(static_cast<ID3D11Buffer*>(s.ib), DXGI_FORMAT_R16_UINT, 0);
  if (it.kind) g_ctx->DrawIndexedInstancedIndirect(g_argBuf, it.args[4]);
  else g_ctx->DrawIndexed(it.args[0], it.args[2], 0);
}
template <bool kAlways, bool kShort = false>
__forceinline void Ask(uint32_t a, uint32_t b, uint32_t mark) {
  for (uint32_t i = a; i < b; ++i) {
    const Rec& r = g_rec[i];
    const Res* q = g_res.data() + r.firstRes;
    for (uint32_t k = 0; k < r.nOwn; ++k) {
      const uint32_t t = q[k].tex;
      if (t == ~0u || (!kAlways && g_asked[t] == mark)) continue;
      g_asked[t] = mark;
      void* x = g_tex[t].get();
      (*static_cast<ReqFn**>(x))[23](x, 0x0000040000000400ull);
      g_bad += kShort ? F<void*>(x, 0x1a0) != nullptr : !LiveView(x, g_kept[t]);
    }
  }
}

uint32_t g_mark = 1;
std::vector<uint32_t> g_lastOf, g_seen, g_touched;
using Probe = std::function<void(uint32_t, bool)>;  // before stock item i (or the end)
template <int kMode, bool kProbe>
__declspec(noinline) void View(const Mix& m, const Probe& probe) {
  memset(&g_sh, 0, sizeof(g_sh));
  g_count[0] = g_count[1] = 0;
  uint32_t turn = 0, i = 0;
  const uint32_t n = static_cast<uint32_t>(g_rec.size()), view = ++g_mark;
  if (kMode == kL) g_touched.clear();
  size_t run = 0;
  while (i < n) {
    if (m.stock[i]) {
      const Rec& r = g_rec[i];
      if (kMode == kL && g_seen[r.eff] == view) PutEffect(g_rec[g_lastOf[r.eff]]), g_seen[r.eff] = 0;
      if (kProbe) probe(i, false);
      StockOne(g_items[i], r, turn);
      StockDraw(g_items[i], g_after[i]);
      ++i;
      continue;
    }
    const uint32_t end = m.runs[run++].second;
    UINT ringAt = g_ringAt[i];
    if (kMode == kQC) Ask<false, true>(i, end, view);
    if (kMode == kQV) Ask<false>(i, end, view);
    if (kMode == kQR) Ask<false>(i, end, ++g_mark);
    if (kMode == kQI) Ask<true>(i, end, 0);
    Replay(g_ctx, g_c1, g_at[i], end - i, true, &ringAt);
    if (kMode == kE || kMode == kP) {
      const uint32_t mark = ++g_mark;
      g_touched.clear();
      const uint8_t* at = g_at[i];
      for (uint32_t k = i; k < end; ++k) {  // the packets are still in the caches
        const Pk& p = *reinterpret_cast<const Pk*>(at);
        g_lastOf[p.pad] = k;
        if (g_seen[p.pad] != mark) g_seen[p.pad] = mark, g_touched.push_back(p.pad);
        at += p.bytes;
      }
      for (uint32_t e : g_touched) PutEffect(g_rec[g_lastOf[e]]);
    }
    if (kMode == kL) {
      const uint8_t* at = g_at[i];
      for (uint32_t k = i; k < end; ++k) {
        const Pk& p = *reinterpret_cast<const Pk*>(at);
        g_lastOf[p.pad] = k;
        if (g_seen[p.pad] != view) g_seen[p.pad] = view, g_touched.push_back(p.pad);
        at += p.bytes;
      }
    }
    if (kMode == kI)
      for (uint32_t k = i; k < end; ++k) PutEffect(g_rec[k]);
    if (kMode == kE || kMode == kL || kMode == kI || kMode == kP) PutCaches(g_rec[end - 1]);
    if (kMode == kP) Put(g_ctx, g_after[end - 1], true);
    i = end;
  }
  if (kMode == kL)
    for (uint32_t e : g_touched)
      if (g_seen[e] == view) PutEffect(g_rec[g_lastOf[e]]), g_seen[e] = 0;
  if (kProbe) probe(n, true);
}
template <bool kProbe>
void Run(int mode, const Mix& m, const Probe& p) {
  switch (mode) {
    case kN1: case kN2: return View<kN1, kProbe>(m, p);
    case kE: return View<kE, kProbe>(m, p);
    case kL: return View<kL, kProbe>(m, p);
    case kI: return View<kI, kProbe>(m, p);
    case kP: return View<kP, kProbe>(m, p);
    case kQC: return View<kQC, kProbe>(m, p);
    case kQV: return View<kQV, kProbe>(m, p);
    case kQR: return View<kQR, kProbe>(m, p);
    case kQI: return View<kQI, kProbe>(m, p);
  }
}

// What an all-stock view has left before item `upto`, against memory and the context.
struct Model {
  std::vector<std::vector<uint8_t>> store;
  std::vector<std::vector<void*>> value;
};
void Wipe() {
  for (auto& e : g_fx) memset(e->store, 0, kStore), memset(e->value, 0, sizeof(e->value)), e->cb.dirty = 0;
}
// Returns how many places differ: effect values, caches, context.
void Check(int mode, const Mix& m, uint64_t bad[3]) {
  Model x;
  x.store.assign(g_fx.size(), std::vector<uint8_t>(kStore)), x.value.assign(g_fx.size(), std::vector<void*>(kRes));
  uint32_t done = 0;
  Wipe();
  Run<true>(mode, m, [&](uint32_t upto, bool end) {
    for (; done < upto; ++done) {
      const Rec& r = g_rec[done];
      memcpy(x.store[r.eff].data(), r.bytes, r.up);
      for (uint32_t k = 0; k < r.nOwn; ++k) x.value[r.eff][g_res[r.firstRes + k].var] = g_res[r.firstRes + k].view;
    }
    for (uint32_t e = 0; e < g_fx.size(); ++e) {
      if (mode == kL && !end && e != g_rec[upto].eff) continue;  // on demand: only the effect about to be used must be right
      bad[0] += memcmp(x.store[e].data(), g_fx[e]->store, kStore) != 0;
      bad[0] += memcmp(x.value[e].data(), g_fx[e]->value, sizeof(g_fx[e]->value)) != 0;
    }
    if (!upto) return;
    const State& s = g_after[upto - 1];
    bad[1] += s.vs != g_sh.vs || s.ps != g_sh.ps || memcmp(s.cb, g_sh.cb, sizeof(s.cb)) || memcmp(s.views, g_sh.views, sizeof(s.views));
    ID3D11Buffer* b[2][kCbs] = {};
    ID3D11ShaderResourceView* v[2][kViews] = {};
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    g_ctx->VSGetConstantBuffers(0, kCbs, b[0]), g_ctx->PSGetConstantBuffers(0, kCbs, b[1]);
    g_ctx->VSGetShaderResources(0, kViews, v[0]), g_ctx->PSGetShaderResources(0, kViews, v[1]);
    g_ctx->VSGetShader(&vs, nullptr, nullptr), g_ctx->PSGetShader(&ps, nullptr, nullptr);
    bad[2] += vs != s.vs || ps != s.ps || memcmp(b, s.cb, sizeof(b)) || memcmp(v, s.views, sizeof(v));
    for (auto& r : b) for (auto* p : r) if (p) p->Release();
    for (auto& r : v) for (auto* p : r) if (p) p->Release();
    if (vs) vs->Release();
    if (ps) ps->Release();
  });
}

void Build() {
  std::map<std::pair<void*, void*>, uint32_t> effs;
  std::vector<std::map<std::pair<int, int>, uint32_t>> vars;
  std::map<void*, uint32_t> texs;
  std::vector<const uint8_t*> lastBytes;
  std::vector<uint32_t> lastUp;
  State s;
  memset(&s, 0, sizeof(s));
  uint8_t* at = g_pk.data();
  UINT ring = 0;
  static const uint8_t zero[kStore] = {};
  for (uint32_t i = 0; i < g_nPk; ++i) {
    Pk& k = *reinterpret_cast<Pk*>(at);
    g_at.push_back(at), g_ringAt.push_back(ring);
    ring += (k.upBytes + 255) & ~255u;
    Follow(s, at);
    g_after.push_back(s);
    const auto key = std::make_pair(s.vs, s.ps);
    if (!effs.count(key)) {
      effs[key] = static_cast<uint32_t>(g_fx.size());
      g_fx.push_back(std::make_unique<Effect>());
      Effect& e = *g_fx.back();
      memset(&e, 0, sizeof(e));
      e.cb.backing = e.store;
      for (uint32_t q = 0; q < kRes; ++q) e.res[q].data = &e.value[q], e.res[q].eff = &e.eff;
      for (uint32_t q = 0; q < kNum; ++q) e.num[q].eff = &e.eff;
      vars.emplace_back(), lastBytes.push_back(zero), lastUp.push_back(0);
    }
    Rec r{};
    r.eff = effs[key], r.fx = g_fx[r.eff].get(), r.vs = s.vs, r.ps = s.ps;
    k.pad = r.eff;
    if (k.upBytes) lastBytes[r.eff] = at + k.bytes - ((k.upBytes + 15) & ~15u), lastUp[r.eff] = (std::min)(k.upBytes, kNum * 16);
    r.bytes = lastBytes[r.eff], r.up = lastUp[r.eff];
    memcpy(r.cb, s.cb, sizeof(r.cb));
    r.firstRes = static_cast<uint32_t>(g_res.size());
    for (int st = 0; st < 2; ++st)
      for (int q = 0; q < kViews; ++q)
        if (s.views[st][q]) r.count[st] = static_cast<uint32_t>(q) + 1;
    for (int pass = 0; pass < 2; ++pass)
      for (int at2 = 0; at2 < 2 * kViews; ++at2) {
        const int st = at2 / kViews, q = at2 % kViews;
        if (!s.views[st][q] || (q >= static_cast<int>(kPassSlot)) != (pass == 1)) continue;
        if (pass) {
          g_res.push_back({static_cast<uint8_t>(st), static_cast<uint8_t>(q), 0, ~0u, s.views[st][q]});
          continue;
        }
        ++r.nOwn;
        auto& v = vars[r.eff];
        const auto id = v.emplace(std::make_pair(st, q), static_cast<uint32_t>(v.size())).first->second;
        if (id >= kRes) printf("FAILED: too many texture variables\n"), exit(2);
        uint32_t t = ~0u;
        if (st == 1 && q < 32) t = texs.emplace(s.views[st][q], static_cast<uint32_t>(texs.size())).first->second;
        g_res.push_back({static_cast<uint8_t>(st), static_cast<uint8_t>(q), static_cast<uint16_t>(id), t, s.views[st][q]});
      }
    r.nRes = static_cast<uint32_t>(g_res.size()) - r.firstRes;
    g_rec.push_back(r);
    at += k.bytes;
  }
  for (auto& f : g_vt) f = RequestMip;
  std::vector<uint32_t> order(texs.size());
  g_kept.resize(texs.size()), g_tex.resize(texs.size()), g_asked.resize(texs.size());
  for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
  std::mt19937 rng(99);
  std::shuffle(order.begin(), order.end(), rng);  // allocation order is not the order of use
  for (uint32_t i : order) {
    g_tex[i] = std::make_unique<Tex>();
    auto side = [&] { g_texSide.push_back(std::make_unique<Tex>()), memset(g_texSide.back()->b, 0, 0x700); return static_cast<void*>(g_texSide.back()->b); };
    void *t = g_tex[i].get(), *in = side(), *set = side(), *q = side();
    memset(t, 0, sizeof(Tex));
    F<void*>(t, 0) = g_vt, F<void*>(t, 0x10) = in, F<void*>(in, 0) = g_vt;
    F<void*>(t, 0x188) = in, F<void*>(t, 0x198) = set, F<void*>(t, 0x1a0) = nullptr, F<void*>(t, 0x1d8) = q, F<void*>(t, 0x1d0) = in;
    F<int>(in, 8) = 12, F<int>(t, 0x1c0) = 3, F<float>(t, 0x1c4) = 2048.f;
    F<uint8_t>(set, 0x40) = 1, F<void*>(set, 8) = static_cast<uint8_t*>(set) + 0x100, F<void*>(set, 0x10) = static_cast<uint8_t*>(set) + 0x140;
    F<void*>(set, 0x28) = static_cast<uint8_t*>(set) + 0x200, F<void*>(set, 0x30) = static_cast<uint8_t*>(set) + 0x220;
    TexKept& k = g_kept[i];
    memset(&k, 0, sizeof(k));
    k.vt = g_vt, k.inner = in, k.innerVt = g_vt, k.s = set, k.vb = F<void*>(set, 8), k.ve = F<void*>(set, 0x10), k.tb = F<void*>(set, 0x28), k.te = F<void*>(set, 0x30);
  }
  g_lastOf.assign(g_fx.size(), 0), g_seen.assign(g_fx.size(), 0);
  double res = 0, tex = 0, up = 0;
  std::set<uint32_t> used;
  for (const Rec& r : g_rec) {
    res += r.nOwn, up += r.up;
    for (uint32_t k = 0; k < r.nOwn; ++k) tex += g_res[r.firstRes + k].tex != ~0u;
  }
  const double n = static_cast<double>(g_rec.size());
  printf("effects %zu; per item: %.1f resources of its own, %.1f of them pixel shader textures, %.0f bytes of constants; distinct textures %zu (%.2f per item)\n", g_fx.size(), res / n,
         tex / n, up / n, texs.size(), static_cast<double>(texs.size()) / n);
}

Mix MakeMix(bool byEffect, double share, uint32_t seed) {
  Mix m;
  m.name = byEffect ? "whole effects" : "scattered";
  const uint32_t n = static_cast<uint32_t>(g_rec.size());
  m.stock.assign(n, 0);
  std::mt19937 rng(seed);
  const uint32_t want = static_cast<uint32_t>(share * n + 0.5);
  std::vector<uint32_t> o(byEffect ? g_fx.size() : n), per(g_fx.size());
  for (uint32_t i = 0; i < o.size(); ++i) o[i] = i;
  for (const Rec& r : g_rec) ++per[r.eff];
  std::shuffle(o.begin(), o.end(), rng);
  uint32_t have = 0;
  for (uint32_t x : o) {
    if (have >= want) break;
    if (!byEffect) {
      m.stock[x] = 1, ++have;
      continue;
    }
    if (have + per[x] > want + want / 4 + 1) continue;
    for (uint32_t i = 0; i < n; ++i) if (g_rec[i].eff == x) m.stock[i] = 1, ++have;
  }
  for (uint32_t i = 0; i < n;) {
    if (m.stock[i]) { ++i; continue; }
    uint32_t e = i;
    while (e < n && !m.stock[e]) ++e;
    m.runs.push_back({i, e}), m.own += e - i, i = e;
  }
  std::vector<uint32_t> len;
  double put = 0;
  for (auto& r : m.runs) {
    len.push_back(r.second - r.first);
    std::set<uint32_t> u;
    for (uint32_t i = r.first; i < r.second; ++i) u.insert(g_rec[i].eff);
    put += static_cast<double>(u.size());
  }
  std::sort(len.begin(), len.end());
  printf("mix %-13s seed %u: stock %u of %u (%.1f %%), runs %zu, ours per run mean %.1f median %u max %u; effects per run %.1f\n", m.name.c_str(), seed, n - m.own, n,
         100.0 * (n - m.own) / n, m.runs.size(), static_cast<double>(m.own) / static_cast<double>(m.runs.size()), len[len.size() / 2], len.back(),
         put / static_cast<double>(m.runs.size()));
  return m;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return printf("restore_bench <trace> [rounds] [share %%] [cold MB]\n"), 2;
  const int rounds = argc > 2 ? atoi(argv[2]) : 300;
  const double share = (argc > 3 ? atof(argv[3]) : 5) / 100;
  const size_t coldMb = argc > 4 ? static_cast<size_t>(atoi(argv[4])) : 0;
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  Ok(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx), "D3D11CreateDevice");
  Ok(g_ctx->QueryInterface(IID_PPV_ARGS(&g_c1)), "ID3D11DeviceContext1");
  Load(argv[1]);
  {
    D3D11_TEXTURE2D_DESC d{64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D* t = nullptr;
    Ok(g_dev->CreateTexture2D(&d, nullptr, &t), "target"), Ok(g_dev->CreateRenderTargetView(t, nullptr, &g_rtv), "target view");
    d.Format = DXGI_FORMAT_D32_FLOAT, d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    Ok(g_dev->CreateTexture2D(&d, nullptr, &t), "depth"), Ok(g_dev->CreateDepthStencilView(t, nullptr, &g_dsv), "depth view");
    uint32_t zero[8] = {3, 1, 0, 0, 0};
    D3D11_BUFFER_DESC b{32, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
    D3D11_SUBRESOURCE_DATA init{zero, 0, 0};
    Ok(g_dev->CreateBuffer(&b, &init, &g_argBuf), "arguments");
    D3D11_BUFFER_DESC r{kRing, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    Ok(g_dev->CreateBuffer(&r, nullptr, &g_ring), "ring");
    const D3D11_QUERY_DESC q{D3D11_QUERY_EVENT, 0};
    Ok(g_dev->CreateQuery(&q, &g_done), "query");
  }
  g_pk.resize(8u << 20), g_refs.reserve(1u << 16);
  std::mt19937 rng(1234);
  for (uint8_t& x : g_const) x = static_cast<uint8_t>(rng() & 0x3f);
  Targets(g_ctx), Stock<1>(), Idle();
  if (!SameStates()) return printf("FAILED: a draw's state from the packets differs from the view's\n"), 3;
  Build();
  std::vector<Mix> mixes;
  if (!rounds) {
    for (double s : {0.05, 0.10, 0.20}) for (int e = 0; e < 2; ++e) for (uint32_t seed = 1; seed <= 5; ++seed) MakeMix(e, s, seed);
    return 0;
  }
  mixes.push_back(MakeMix(false, share, 1)), mixes.push_back(MakeMix(true, share, 1));
  for (const Mix& m : mixes)
    for (int a = 0; a < kModes; ++a) {
      uint64_t bad[3] = {};
      Targets(g_ctx), FillRing(), Check(a, m, bad), Idle();
      const bool right = a >= kE && a <= kP, same = !bad[0] && !bad[1] && !bad[2];
      if (right || a == kN1)
        printf("check %-13s %-24s effect %llu, caches %llu, context %llu wrong%s\n", m.name.c_str(), kModeName[a], static_cast<unsigned long long>(bad[0]),
               static_cast<unsigned long long>(bad[1]), static_cast<unsigned long long>(bad[2]), a == kN1 ? " (must not be 0)" : "");
      if (right != same && (right || a == kN1)) return printf("FAILED: the check\n"), 3;
    }
  if (g_bad) return printf("FAILED: a live view differs from the kept one\n"), 3;
  std::vector<uint64_t> cold(coldMb << 17, 1);
  volatile uint64_t sink = 0;
  LARGE_INTEGER hz;
  QueryPerformanceFrequency(&hz);
  auto now = [&] {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1e6 / static_cast<double>(hz.QuadPart);
  };
  std::vector<std::vector<double>> us(mixes.size() * kModes);
  std::vector<int> order(us.size());
  for (int i = 0; i < static_cast<int>(order.size()); ++i) order[i] = i;
  const Probe none;
  for (int r = -10; r < rounds; ++r) {
    std::shuffle(order.begin(), order.end(), rng);
    for (int a : order) {
      uint64_t s = 0;
      for (size_t i = 0; i < cold.size(); i += 8) s += cold[i];
      sink = sink + s;
      Targets(g_ctx);
      const double t0 = now();
      FillRing();
      Run<false>(a % kModes, mixes[a / kModes], none);
      const double t1 = now();
      Idle();
      if (r >= 0) us[a].push_back(t1 - t0);
    }
  }
  printf("rounds %d, share %.0f %%, cold %zu MB; ns per item of OURS: trimmed mean +- standard error | us per run\n", rounds, share * 100, coldMb);
  for (size_t m = 0; m < mixes.size(); ++m) {
    auto* v = &us[m * kModes];
    for (int a = 0; a < kModes; ++a) {
      std::vector<double> d;
      for (size_t i = 0; i < v[a].size(); ++i) d.push_back(a == kN1 ? v[a][i] : a == kN2 ? v[kN2][i] - v[kN1][i] : v[a][i] - 0.5 * (v[kN1][i] + v[kN2][i]));
      const Stat s = Of(d);
      printf("  %-13s %-24s %8.1f +- %.1f | %7.3f\n", mixes[m].name.c_str(), a == kN1 ? "N1 whole view" : a == kN2 ? "N2 - N1 (noise)" : kModeName[a],
             s.mean * 1000 / mixes[m].own, s.se * 1000 / mixes[m].own, s.mean / static_cast<double>(mixes[m].runs.size()));
    }
  }
  return g_bad ? printf("FAILED: a live view differs from the kept one\n"), 3 : 0;
}
