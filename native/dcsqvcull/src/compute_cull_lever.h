// The compute cull of the periphery terrain, live ([D3D] ComputeCull=2 or 3, default 0). Design, proofs, what is open:
// notes/compute-cull.md, "The lever, live".
//
// Inside the observer's window (compute_cull_observe.h), one view at a time: at the main run's first large draw the patches
// the last frame had are culled (compute_cull.h), and each of the run's draws that is proven is made from our index buffer
// instead of DCS's. Same pixels: only triangles that touch no sample go, in DCS's order, with DCS's shaders and constants.
//
// A draw is replaced only when all of this holds AT THAT DRAW; else it is DCS's own call, untouched:
//   shaders   the vertex shader is the terrain surface's, bit for bit (kSurfaceVs); the pixel shader reads no SV_PrimitiveID and
//             has no UAV. Both read from a tag put on the object when DCS created it: a shader older than the record has none
//             (the key must be set when DCS starts), a new one at an old address has its own.
//   boxes     made from the buffers as they are: every write of DCS's is seen at its source, the functions of dx11backend's buffer
//             classes (empty_item_guard.h), not in d3d11's table, which Present, Signal, a keyed mutex or a change of the multithread
//             protection write anew (measured 2026-12-22; the first flight lost its table watch that way in 10 s). A write to a pooled
//             buffer drops its boxes, one from another thread drops them all.
//             Buffers the GPU, the CPU or another process could write past those functions are refused by their flags.
//   life      a destroyed object takes its patch out before its address can be used again (the observer's notices).
//   state     topology, stages, rasterizer, viewport, target, camera buffers and constants: as at the cull.
//   order     the patch was culled in this window with the constants this draw has.
// Steps aside: under ComputeCullFloor (thousand triangles in the view's list); mode 2 while the GPU does not limit; little free
// video memory (worker, diag.inc). KILLED for the session: any difference a check finds, a fault.
//
// Check ([D3D] ComputeCullCheck=N): in every Nth frame up to kChecks draws are also made into copies of DCS's targets, culled,
// DCS's own draw goes to DCS's targets, and both are compared bit for bit, colour, depth and stencil, without waiting. Every
// fourth such frame is a control: DCS's draw twice.
#pragma once
#include "compute_cull.h"

namespace ccull {

// The terrain surface's G-buffer vertex shader (its DXBC checksum), the same in every recorded flight on both maps (2.9.33).
// Its position code is instruction for instruction the one the boxes were proven with.
constexpr uint8_t kSurfaceVs[16] = {0x77, 0xc7, 0xe3, 0x7c, 0xbb, 0x2d, 0x33, 0x88, 0x86, 0xf3, 0x80, 0x64, 0x34, 0xc5, 0x87, 0xf2};
uint8_t g_testVs[16] = {};  // tests: one more

constexpr uint32_t kFrameBuild = 1000000;  // triangles whose boxes are made in one frame
constexpr int kChecks = 4;                 // checked draws in a check frame
constexpr uint8_t kMaxRewrites = 3;        // a patch DCS rewrites more often stays its own
constexpr uint64_t kSampleEvery = 61;

// ---------------------------------------------------------------------------
// Shaders: what the bytecode says, written on the object at its creation
// ---------------------------------------------------------------------------
struct ShaderTag {
  uint32_t magic, flags;
  uint8_t hash[16];
};
constexpr uint32_t kTagMagic = 0x31475443;
enum TagFlag : uint32_t { kTPrimitiveId = 1, kTUav = 2, kTUnread = 4 };
// {8a1d3f0e-5c42-4b7e-9d11-6f0b2c7e4a95}: ours only.
constexpr GUID kTagGuid = {0x8a1d3f0e, 0x5c42, 0x4b7e, {0x9d, 0x11, 0x6f, 0x0b, 0x2c, 0x7e, 0x4a, 0x95}};

inline uint32_t FlagsOf(const uint8_t* b, size_t n) {
  std::vector<bbpk::SigElem> in;
  uint32_t o = 0, s = 0, f = 0;
  if (!bbpk::ReadSig(b, n, bbpk::FourCC('I', 'S', 'G', 'N'), in)) return kTUnread;
  for (const bbpk::SigElem& e : in)
    if (e.sysval == 7 || !_stricmp(e.name.c_str(), "SV_PrimitiveID")) f |= kTPrimitiveId;
  if (!bbpk::FindChunk(b, n, bbpk::FourCC('S', 'H', 'E', 'X'), &o, &s) && !bbpk::FindChunk(b, n, bbpk::FourCC('S', 'H', 'D', 'R'), &o, &s)) return kTUnread;
  const uint32_t words = s / 4;
  if (words < 2) return kTUnread;
  const uint32_t len = pep::Rd32(b + o + 4);
  if (len > words || len < 2) return kTUnread;
  for (uint32_t at = 2; at < len;) {
    const uint32_t t = pep::Rd32(b + o + at * 4), op = t & 0x7ff;
    uint32_t step = (t >> 24) & 0x7f;
    if (op == 53) step = at + 1 < len ? pep::Rd32(b + o + at * 4 + 4) : 0;
    if (!step || step > len - at)  // (53: custom data, its length in the next word)
      return f | kTUnread;
    if (op >= 156 && op <= 158) f |= kTUav;  // dcl_unordered_access_view_typed / _raw / _structured
    at += step;
  }
  return f;
}
void TagShader(void* obj, const void* code, SIZE_T n) {
  ShaderTag t{kTagMagic, FlagsOf(static_cast<const uint8_t*>(code), n), {}};
  memcpy(t.hash, static_cast<const uint8_t*>(code) + 4, 16);
  static_cast<ID3D11DeviceChild*>(obj)->SetPrivateData(kTagGuid, sizeof(t), &t);
}
inline bool ReadTag(ID3D11DeviceChild* o, ShaderTag& t) {
  UINT n = sizeof(t);
  return o && SUCCEEDED(o->GetPrivateData(kTagGuid, &n, &t)) && n == sizeof(t) && t.magic == kTagMagic;
}
// Worker: the record goes in, and stays for the session (shaders made while the lever is off are known when it comes back).
bool RecordShaders() {
  eshd::g_createTag.store(&TagShader, std::memory_order_release);
  return eshd::InstallCreateRecord();
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
// Worker -> render thread
std::atomic<Core*> g_core{nullptr};   // ready to use; the worker takes it back only when g_idle says so, or after the stop
std::atomic<bool> g_want{false};      // it may be used
std::atomic<bool> g_idle{true};       // render thread: nothing of it is in use, and none will be until g_want
std::atomic<uint32_t> g_floorTris{0};
std::atomic<uint32_t> g_focusFloorTris{0};  // the same for a focus view's list
std::atomic<int> g_checkEvery{0};
std::atomic<bool> g_dead{false};      // off for this session; g_deadWhy is written before it
char g_deadWhy[240] = "";
std::atomic<bool> g_deadSaid{false};
bool g_plantSkip = false;             // tests: the write notes are thrown away, so that the check must find it

// Render thread
struct Boxed {  // beside the pool's entry of the same place
  uint32_t serial = 0, grp0 = 0, tris = 0;
  int ticket = -1;
  bool held = false, good = false;
  uint8_t rewrites = 0;
  uint64_t epoch = 0;                 // g_epoch at the build
  const void* vb[2] = {};
  uint64_t cut = 0;                   // the cull it is in, its place there and the constants it was culled with
  uint32_t slot = 0;
  Mats m{};
};
std::vector<Boxed> g_box;
std::unordered_map<const void*, std::vector<uint32_t>> g_vbOf;  // vertex buffer -> places in g_box
std::atomic<uint8_t> g_maybe[16384];  // may this resource be a pooled buffer (any thread reads)
struct Ticket {
  int at;
  uint32_t place, serial;
};
std::vector<Ticket> g_tickets;
uint64_t g_cut = 0;                   // numbers the culls
uint64_t g_cutNow = 0;                // the one this window's draws may use, 0: none
bool g_cutTried = false;
uint32_t g_buildLeft = 0;
bool g_evicted = false;
uint64_t g_epochSeen = 0;
std::vector<CullRec> g_list;
uint32_t g_lo = 0, g_hi = 0;          // the part of g_list that is culled now; Boxed::slot counts in g_list
ID3D11VertexShader* g_shVs = nullptr;  // the last pair looked at: references, so an address stays its own
ID3D11PixelShader* g_shPs = nullptr;
Why g_shWhy = kWShaderNew;
void* g_rawDrawInd = nullptr;

struct Check1 {
  tcull::Twin w[9];
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  bool now = false, want = false, waiting = false, control = false, drawn = false;
  int seen = 0, at = 0, done = 0;
  uint64_t n = 0, frame = 0;
} g_chk;
struct CheckGpu {
  ID3D11ComputeShader *cmpF = nullptr, *cmpU = nullptr;
  ID3D11Buffer *bad = nullptr, *badSt = nullptr, *argSt = nullptr;
  ID3D11UnorderedAccessView* uBad = nullptr;
} g_cg;
struct Sample {
  bool asked = false;
  uint64_t frame = 0, tris = 0;
  uint32_t n = 0;
} g_smp;

// Who tells of DCS's writes (worker: start, stop; render thread: stands = every one is still seen). The tests put theirs in.
void Wrote(ID3D11Buffer* b, bool after);
struct Source {
  std::string (*start)();
  bool (*stop)();
  bool (*stands)();
};
constexpr Source kSource = {[]() -> std::string { return eiguard::AlsoStart(&Wrote); }, [] { return eiguard::AlsoStop(1000); }, [] { return eiguard::InSlots(); }};
const Source* g_source = &kSource;
std::atomic<uint64_t> g_epoch{1};  // a new one: boxes made before it say nothing any more
// Buffers another thread is writing to right now. DCS's threads write through the one immediate context (only our recorders record lists,
// and those write their own buffers: Fixed refuses them), so a write that is over lies before all that follows, and what is made then is right.
std::mutex g_foreignMu;
std::vector<const void*> g_foreign;
std::atomic<uint64_t> g_foreignAll{0};  // such writes so far, for the line
bool Foreign(const void* b) {
  std::lock_guard<std::mutex> lock(g_foreignMu);
  return std::find(g_foreign.begin(), g_foreign.end(), b) != g_foreign.end();
}
inline uint32_t MaybeSlot(const void* p) { return static_cast<uint32_t>((reinterpret_cast<uintptr_t>(p) >> 4) * 0x9E3779B97F4A7C15ull >> 50); }

void Kill(const char* f, ...) {
  static std::mutex mu;
  std::lock_guard<std::mutex> lock(mu);
  if (g_dead.load(std::memory_order_relaxed)) return;
  va_list a;
  va_start(a, f);
  vsnprintf(g_deadWhy, sizeof(g_deadWhy), f, a);
  va_end(a);
  g_dead.store(true, std::memory_order_release);
}
// Only under a box made since: every write that was seen has dropped the box or begun a new epoch.
void KillChanged() {
  if (g_plantSkip || g_auEntry >= g_box.size()) return;
  const Boxed& b = g_box[g_auEntry];
  if (b.held && b.serial == g_auSerial && b.epoch == g_epoch.load(std::memory_order_acquire)) Kill("a pooled vertex buffer changed and no write was seen");
}

// ---------------------------------------------------------------------------
// The boxes and what ends them
// ---------------------------------------------------------------------------
void DropBox(uint32_t i) {
  Boxed& b = g_box[i];
  if (b.held) {
    if (Core* const c = g_core.load(std::memory_order_acquire)) c->Give(b.grp0, b.tris);
    for (const void* p : b.vb) {
      auto it = g_vbOf.find(p);
      if (it == g_vbOf.end()) continue;
      auto& u = it->second;
      u.erase(std::remove(u.begin(), u.end(), i), u.end());
      if (u.empty()) g_vbOf.erase(it);
    }
    ++g_acc.lev.dropped;
  }
  const uint32_t serial = b.serial;
  const uint8_t rewrites = b.rewrites;
  b = Boxed{};
  b.serial = serial, b.rewrites = rewrites;
}
void DropAll() {
  for (uint32_t i = 0; i < g_box.size(); ++i) DropBox(i);
  for (auto& x : g_maybe) x.store(0, std::memory_order_relaxed);
  g_cutNow = 0;
}
// empty_item_guard.h: one of DCS's functions writes into b (any thread; before the write, and after it once more).
void Wrote(ID3D11Buffer* r, bool after) {
  if (!r || g_plantSkip) return;
  if (GetCurrentThreadId() != ptiming::g_topTid.load(std::memory_order_relaxed)) {
    {
      std::lock_guard<std::mutex> lock(g_foreignMu);
      if (!after)
        g_foreign.push_back(r), g_foreignAll.fetch_add(1, std::memory_order_relaxed);
      else if (auto it = std::find(g_foreign.begin(), g_foreign.end(), r); it != g_foreign.end())
        g_foreign.erase(it);
    }
    // Behind the note above, as MakeBoxes marks the buffer first and looks for the note then: one of the two sees the other.
    if (g_maybe[MaybeSlot(r)].load()) g_epoch.fetch_add(1, std::memory_order_acq_rel);
    return;
  }
  if (after) return;
  const bool pooled = g_maybe[MaybeSlot(r)].load(std::memory_order_relaxed) != 0;
  ++g_acc.lev.watched;
  if (g_w.open && !g_ours) {  // a Map or a copy; an UpdateSubresource comes past the observer's own note next
    if (g_w.st0Set && (r == g_w.st0.b10 || r == g_w.st0.b11)) g_w.frameWritten = true, g_w.stKnown = false;
    if (Cb* const c = FindCb(r)) c->known = 0;
  }
  if (!pooled) return;
  auto it = g_vbOf.find(r);
  if (it == g_vbOf.end()) return;
  ++g_acc.lev.writes;
  const std::vector<uint32_t> users = it->second;
  for (uint32_t i : users) {
    if (i < g_pool.e.size()) g_pool.e[i].hash[0] = g_pool.e[i].hash[1] = 0;
    if (g_auEntry == i) g_auSerial = 0;  // a re-read under way may hold the old content
    DropBox(i);
    if (g_box[i].rewrites < 255) ++g_box[i].rewrites;
  }
}
// Written only by the functions that are watched: no GPU or CPU access, nothing shared or tiled, not one of our recorders' own.
bool Fixed(ID3D11Buffer* b) {
  D3D11_BUFFER_DESC d{};
  b->GetDesc(&d);
  return (d.Usage == D3D11_USAGE_DEFAULT || d.Usage == D3D11_USAGE_IMMUTABLE) && !d.CPUAccessFlags &&
         !(d.BindFlags & ~static_cast<UINT>(D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER)) &&
         !(d.MiscFlags & ~static_cast<UINT>(D3D11_RESOURCE_MISC_BUFFER_STRUCTURED)) && !defrec::ListOwned(b);
}

// Our own calls: not noted; and what d3d11 rewrote inside them is put back, with nothing missed.
struct Ours {
  Ours() { g_ours = true; }
  ~Ours() {
    g_ours = false;
    KeepEntries(true);
  }
};

// ---------------------------------------------------------------------------
// The check
// ---------------------------------------------------------------------------
void FreeTwins() {
  for (tcull::Twin& w : g_chk.w) tcull::FreeTwin(w);
}
void TargetsTake() {
  g_ctx->OMGetRenderTargets(8, g_chk.rtv, &g_chk.dsv);
  tcull::SetTargets(g_ctx, 0, nullptr, nullptr);
  g_chk.now = true;
}
void TargetsBack() {
  if (!g_chk.now) return;
  tcull::SetTargets(g_ctx, 8, g_chk.rtv, g_chk.dsv);
  for (auto*& x : g_chk.rtv) tcull::Rel(x);
  tcull::Rel(g_chk.dsv);
  g_chk.now = false;
}
void EndTwins() {
  for (tcull::Twin& w : g_chk.w) tcull::Rel(w.dcs), tcull::Rel(w.dcsSt), w.used = false;
  g_chk.drawn = false;
}
bool TargetUavs() {  // a rebind of the targets would lose them
  ID3D11RenderTargetView* r[8] = {};
  ID3D11UnorderedAccessView* u[8] = {};
  g_ctx->OMGetRenderTargets(8, r, nullptr);
  UINT n = 8;
  while (n && !r[n - 1]) --n;
  for (auto* x : r)
    if (x) x->Release();
  if (n < 8) g_ctx->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, n, 8 - n, u);
  bool any = false;
  for (auto* x : u)
    if (x) x->Release(), any = true;
  return any;
}
// DCS's targets copied, this draw made into the copies. False: not possible here.
bool CheckDraw(Core* core, uint32_t slot, UINT n) {
  Check1& k = g_chk;
  if (TargetUavs()) return ++g_acc.lev.unable, false;
  ID3D11Device* const d = g_dev;
  TargetsTake();
  bool ok = k.dsv && tcull::MakeTwin(g_ctx, d, 8, nullptr, k.dsv, &k.w[8], "compute cull");
  for (int i = 0; i < 8 && ok; ++i)
    if (k.rtv[i]) ok = tcull::MakeTwin(g_ctx, d, i, k.rtv[i], nullptr, &k.w[i], "compute cull");
  if (!ok) {
    ++g_acc.lev.unable;
    TargetsBack(), EndTwins();
    return false;
  }
  g_ctx->Flush();  // notes/tree-cull.md: the driver may serve a copy's old contents to the first read after it
  ID3D11RenderTargetView* r[8];
  for (int i = 0; i < 8; ++i) r[i] = k.w[i].used ? k.w[i].rtv : nullptr;
  tcull::SetTargets(g_ctx, 8, r, k.w[8].dsv);
  if (k.control)
    reinterpret_cast<DrawFn>(g_orig[kDraw])(g_ctx, n, 0, 0);
  else
    core->DrawOne(g_ctx, slot, g_w.ib, g_w.fmt, g_w.off);
  TargetsBack();
  return k.drawn = true;
}
void CheckCompare(Core* core) {
  Check1& k = g_chk;
  TargetsTake();
  if (core->Begin(g_ctx)) {
    const auto one = [&](ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b, bool u, const D3D11_TEXTURE2D_DESC& td) {
      ID3D11ShaderResourceView* const s[4] = {a, b};
      ID3D11UnorderedAccessView* const v[6] = {g_cg.uBad};
      ID3D11Buffer* const cb[2] = {};
      Core::Bind(g_ctx, s, v, cb);
      g_ctx->CSSetShader(u ? g_cg.cmpU : g_cg.cmpF, nullptr, 0);
      g_ctx->Dispatch((td.Width + 7) / 8, (td.Height + 7) / 8, 1);
    };
    for (int i = 0; i < 9; ++i) {
      if (!k.w[i].used) continue;
      one(k.w[i].dcs, k.w[i].mine, tcull::Kind(k.w[i].f) == 1, k.w[i].td);
      if (k.w[i].mineSt) one(k.w[i].dcsSt, k.w[i].mineSt, true, k.w[i].td);
    }
    core->End(g_ctx);
    ++k.done;
  }
  TargetsBack(), EndTwins();
}
void CheckRead() {
  Check1& k = g_chk;
  D3D11_MAPPED_SUBRESOURCE m{};
  const HRESULT h = g_ctx->Map(g_cg.badSt, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
  if (h == DXGI_ERROR_WAS_STILL_DRAWING && g_seq < k.frame + 600) return;
  k.waiting = false;
  if (FAILED(h)) return (void)++g_acc.lev.unable;
  uint32_t bad;
  memcpy(&bad, m.pData, 4);
  g_ctx->Unmap(g_cg.badSt, 0);
  (k.control ? g_acc.lev.controls : g_acc.lev.checks) += k.done;
  if (bad && k.control) ++g_acc.lev.controlBad;
  if (bad && !k.control) Kill("%u samples differ between a culled draw and DCS's own", bad);
  ++k.n;
}
// At a frame's start: a finished check frame is read later, a new one opened.
void CheckFrame() {
  Check1& k = g_chk;
  if (k.waiting && g_seq >= k.frame + 3) CheckRead();
  if (k.want && k.done) {
    g_ctx->CopySubresourceRegion(g_cg.badSt, 0, 0, 0, 0, g_cg.bad, 0, nullptr);
    k.want = false, k.waiting = true, k.frame = g_seq;
  }
  const int every = g_checkEvery.load(std::memory_order_relaxed);
  if (every > 0 && !k.want && !k.waiting && g_seq % static_cast<uint64_t>(every) == 0) {
    static const uint32_t zero[4] = {};
    g_ctx->UpdateSubresource(g_cg.bad, 0, nullptr, zero, 0, 0);
    k.want = true, k.done = 0, k.control = k.n % 4 == 3, k.at = static_cast<int>(k.n * 7 % 97);
  }
  if (k.want && k.at && k.at >= k.seen) k.at = k.seen ? k.at % k.seen : 0;  // fewer draws than that
  k.seen = 0;
  if (every <= 0 && k.w[8].t && !k.waiting && !k.want) FreeTwins();
}

// ---------------------------------------------------------------------------
// The draw
// ---------------------------------------------------------------------------
Why ShadersNow() {
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  const bool ask = g_w.draws == g_w.checkAt;  // the window's checked draw: d3d11 itself, against the notes
  const auto noted = [](int op, void* p) { return p != sfilt::kUnknown && Noted(op); };
  const bool nv = noted(sfilt::kVS, sfilt::g_sh.vs), np = noted(sfilt::kPS, sfilt::g_sh.ps);
  if (nv && !ask) vs = static_cast<ID3D11VertexShader*>(sfilt::g_sh.vs), vs ? (void)vs->AddRef() : (void)0;
  else g_ctx->VSGetShader(&vs, nullptr, nullptr);
  if (np && !ask) ps = static_cast<ID3D11PixelShader*>(sfilt::g_sh.ps), ps ? (void)ps->AddRef() : (void)0;
  else g_ctx->PSGetShader(&ps, nullptr, nullptr);
  if (ask && ((nv && vs != sfilt::g_sh.vs) || (np && ps != sfilt::g_sh.ps))) Kill("the noted shaders are not the bound ones");
  if (vs != g_shVs || ps != g_shPs || !vs || !ps) {
    ShaderTag tv{}, tp{};
    const bool kv = ReadTag(vs, tv), kp = ReadTag(ps, tp);
    static const uint8_t none[16] = {};
    const bool surface = kv && (!memcmp(tv.hash, kSurfaceVs, 16) || (memcmp(g_testVs, none, 16) && !memcmp(tv.hash, g_testVs, 16)));
    g_shWhy = !kv || !kp ? kWShaderNew : !surface || tp.flags ? kWShaderNo : kWhys;
    std::swap(vs, g_shVs), std::swap(ps, g_shPs);
  }
  if (vs) vs->Release();
  if (ps) ps->Release();
  return g_shWhy;  // kWhys: good
}
void DropShaders() {
  if (g_shVs) g_shVs->Release(), g_shVs = nullptr;
  if (g_shPs) g_shPs->Release(), g_shPs = nullptr;
  g_shWhy = kWShaderNew;
}
Boxed& BoxOf(uint32_t i) {
  if (g_box.size() <= i) g_box.resize(std::max<size_t>(i + 1, g_pool.e.size()));
  Boxed& b = g_box[i];
  if (b.serial != g_pool.e[i].serial) DropBox(i), b.serial = g_pool.e[i].serial, b.rewrites = 0;
  return b;
}
inline bool Usable(const Boxed& b, const Entry& x) { return b.good && b.serial == x.serial && x.state == Entry::kReady && b.epoch == g_epoch.load(std::memory_order_acquire); }

// This view's list: what it drew in the last frame, with those constants (the draw that comes with its own), and what the
// other eye drew in this one.
void CullView(Core* core) {
  g_list.clear();
  const uint64_t stamp = g_seq + 1;
  uint64_t tris = 0;
  g_lo = g_hi = 0;
  ++g_cut;
  const auto add = [&](const Row& r) {
    if (r.entry >= g_box.size() || g_list.size() >= kMaxDraws) return;
    const Entry& x = g_pool.e[r.entry];
    Boxed& b = g_box[r.entry];
    const bool now = static_cast<int>(r.entry) == g_w.entry;
    if (r.serial != x.serial || !Usable(b, x) || x.tris < kMinTris || b.cut == g_cut || (!now && x.drawn[g_w.view] == stamp)) return;
    b.cut = g_cut, b.slot = static_cast<uint32_t>(g_list.size()), b.m = now ? g_w.m : r.m;
    CullRec c{};
    for (int k = 0; k < 3; ++k) c.N[k] = b.m.f[k], c.T[k] = b.m.f[3 + k];
    c.tris = x.tris, c.grp0 = b.grp0;
    g_list.push_back(c);
    tris += x.tris;
  };
  for (const Row& r : g_rows[g_w.view][(g_seq + 1) & 1]) add(r);
  for (const Row& r : g_rows[g_w.view ^ 1][g_seq & 1]) add(r);
  if (g_list.empty()) return;
  const bool focus = g_w.view >= 2;
  if (tris < (focus ? g_focusFloorTris : g_floorTris).load(std::memory_order_relaxed)) {
    ++g_acc.lev.floor;
    if (focus) ++g_acc.lev.fFloor, g_acc.lev.fFloorTris += tris;
    return;
  }
  g_cutNow = g_cut;
}
// The part of the list that holds `slot`, which lies behind the part culled now: one Cull has room for only so much. DCS draws
// in the last frame's order, so a part is done when the next one begins; a draw that comes back to it stays DCS's.
void CullPart(Core* core, uint32_t slot) {
  const uint32_t all = static_cast<uint32_t>(g_list.size());
  const bool first = !g_hi;
  while (g_hi <= slot) {
    const uint32_t n = core->Fit(g_list.data() + g_hi, all - g_hi);
    if (!n) return g_cutNow = 0, (void)++g_acc.lev.coreNo;
    g_lo = g_hi, g_hi += n;
  }
  if (!core->Cull(g_ctx, g_list.data() + g_lo, g_hi - g_lo, static_cast<ID3D11Buffer*>(const_cast<void*>(g_w.st0.b11)), g_w.st0.w, g_w.st0.h))
    return g_cutNow = 0, (void)++g_acc.lev.coreNo;
  uint64_t tris = 0;
  for (uint32_t i = g_lo; i < g_hi; ++i) tris += g_list[i].tris;
  ++g_acc.lev.culls, g_acc.lev.cullTris += tris;
  if (g_w.view >= 2) ++g_acc.lev.fCulls;
  if (!first) ++g_acc.lev.batches;
  if (!g_smp.asked && g_seq >= g_smp.frame + kSampleEvery) {
    g_smp.n = g_hi - g_lo, g_smp.tris = tris, g_smp.frame = g_seq, g_smp.asked = true;
    const D3D11_BOX box{16, 0, 0, 16 + g_smp.n * 20, 1, 1};
    g_ctx->CopySubresourceRegion(g_cg.argSt, 0, 0, 0, 0, core->Args(), 0, &box);
  }
}
// The boxes of the patch that is bound now, for later frames.
void MakeBoxes(Core* core, uint32_t i, Boxed& b) {
  const Entry& x = g_pool.e[i];
  if (b.held || b.rewrites > kMaxRewrites || x.state != Entry::kReady || x.tris > kMaxPatch || (x.tris > g_buildLeft && g_buildLeft < kFrameBuild)) return;
  ID3D11Buffer* vb[2] = {};
  for (int k = 0; k < 2; ++k) {
    ID3D11Resource* r = nullptr;
    g_w.t[k]->GetResource(&r);
    vb[k] = static_cast<ID3D11Buffer*>(r);
  }
  bool ok = vb[0] && vb[1] && Fixed(vb[0]) && Fixed(vb[1]) && Fixed(g_w.ib);
  if (!ok) b.rewrites = 255;  // never
  if (ok && !core->Take(x.tris, b.grp0)) {
    if (!g_evicted) {
      g_evicted = true;  // once a frame: patches not drawn for a while make room
      for (uint32_t k = 0; k < g_box.size(); ++k)
        if (k != i && g_box[k].held && (k >= g_pool.e.size() || g_pool.e[k].seen + 60 < g_seq)) DropBox(k);
    }
    if (!(ok = core->Take(x.tris, b.grp0))) ++g_acc.lev.noRoom;
  }
  if (ok) {
    b.held = true, b.tris = x.tris, b.epoch = g_epoch.load(std::memory_order_acquire);
    for (int k = 0; k < 2; ++k) {
      b.vb[k] = vb[k];
      auto& u = g_vbOf[vb[k]];
      if (std::find(u.begin(), u.end(), i) == u.end()) u.push_back(i);
      g_maybe[MaybeSlot(vb[k])].store(1);
    }
    const bool now = Foreign(vb[0]) || Foreign(vb[1]);  // being written: another frame
    b.ticket = now ? -1 : core->Build(g_ctx, g_w.ib, x.tris, g_w.t[0], g_w.t[1], g_w.m.f, b.grp0);
    if (b.ticket < 0) {
      DropBox(i);  // no ticket free: another frame
    } else {
      g_tickets.push_back({b.ticket, i, b.serial}), g_buildLeft -= std::min(g_buildLeft, x.tris), ++g_acc.lev.builds, g_acc.lev.buildTris += x.tris;
      g_pool.e[i].hash[0] = g_pool.e[i].hash[1] = 0;  // read before the box: writes in between are none of its own
      if (g_auEntry == i) g_auSerial = 0;
    }
  }
  for (auto* p : vb)
    if (p) p->Release();
}

bool g_issued = false;  // the draw that comes went out from the cull
bool DrawBody(UINT n) {
  g_issued = false;
  LevAcc& a = g_acc.lev;
  if (g_w.entry < 0 || g_w.closed || g_w.view < 0) return false;
  const uint32_t i = static_cast<uint32_t>(g_w.entry);
  const uint32_t tris = n / 3;
  ++a.offered, a.offeredTris += tris;
  if (g_w.view >= 2) ++a.fOffered;
  const auto leave = [&](Why w) { return ++a.why[w], false; };
  if (g_dead.load(std::memory_order_relaxed)) return leave(kWKilled);
  Core* const core = g_core.load(std::memory_order_acquire);
  if (!core || g_idle.load(std::memory_order_relaxed)) return leave(kWNotReady);
  if (g_w.reason != kOk || !g_w.st0Set) return leave(g_w.reason == kState ? kWState : kWVerdict);
  if (const Why w = ShadersNow(); w != kWhys) return leave(w);
  PipeState s;
  ReadState(s, g_w.draws == g_w.checkAt);
  if (StateBits(s, &g_w.st0) || g_w.frameWritten || s.w != g_w.st0.w || s.h != g_w.st0.h) return leave(kWState);
  if (!Intact() || g_w.ask) return leave(kWTable);
  Boxed& b = BoxOf(i);
  if (!Usable(b, g_pool.e[i])) {
    if (b.held && b.ticket < 0) DropBox(i);  // of an older epoch
    if (!b.held) {
      Ours o;
      MakeBoxes(core, i, b);
    }
    return leave(kWBoxes);
  }
  if (!g_cutTried) {
    g_cutTried = true;
    Ours o;
    CullView(core);
  }
  if (!g_cutNow || b.cut != g_cutNow || !(b.m == g_w.m) || b.tris != tris) return leave(kWList);
  if (b.slot >= g_hi) {
    Ours o;
    CullPart(core, b.slot);
  }
  if (!g_cutNow || b.slot < g_lo) return leave(kWList);
  // What our own calls just now may have shown: a table that was not whole.
  if (!Usable(b, g_pool.e[i]) || !Intact()) return leave(kWWatch);
  Check1& k = g_chk;
  if (k.want && k.seen++ >= k.at && k.done < kChecks) {
    Ours o;
    if (CheckDraw(core, b.slot - g_lo, n)) return false;  // DCS's own draw follows, then After compares
  }
  Ours o;
  if (!core->DrawOne(g_ctx, b.slot - g_lo, g_w.ib, g_w.fmt, g_w.off)) return leave(kWList);
  g_issued = true;
  ++a.cut, a.cutTris += tris;
  if (g_w.view >= 2) ++a.fCut, a.fCutTris += tris;
  return true;
}
// A fault in the middle: everything of ours is unbound, DCS's bindings are back, and its own draw follows.
void Undo() {
  __try {
    g_ours = true;
    if (Core* const c = g_core.load()) c->Abort(g_ctx);
    TargetsBack();
    if (g_w.ib) reinterpret_cast<IbFn>(eshd::g_vt && g_w.owner[kIb] ? eshd::g_rpOrig[eshd::kRpIaIb] : g_orig[kIb])(g_ctx, g_w.ib, g_w.fmt, g_w.off);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
  g_ours = false;
}
int g_tripAt = 0;  // tests: a fault planted there
bool LeverDraw(UINT n) {
  bool done = false;
  __try {
    done = DrawBody(n);
    if (g_tripAt == 1) *static_cast<volatile int*>(nullptr) = 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    Undo();
    Kill("a fault in the draw");
    done = g_issued;
  }
  return done;
}
void AfterBody() {
  Core* const core = g_core.load(std::memory_order_acquire);
  if (!g_chk.drawn || !core) return;
  Ours o;
  CheckCompare(core);
}
void LeverAfter() {
  if (!g_chk.drawn) return;
  __try {
    AfterBody();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    Undo();
    Kill("a fault in the check");
  }
}
void LeverClose() {
  g_cutNow = 0, g_cutTried = false;
  if (g_chk.drawn) EndTwins();
}
bool LeverPre() { return false; }
void LeverPost(bool) {}

// A new frame, outside any window.
void Idle() {
  DropAll();
  if (Core* const c = g_core.load(std::memory_order_acquire)) {
    for (const Ticket& t : g_tickets) c->Poll(g_ctx, t.at);
  }
  g_tickets.clear();
  FreeTwins(), EndTwins();
  g_chk = Check1{};
  g_smp = Sample{};
}
void FrameBody() {
  const bool want = g_want.load(std::memory_order_acquire) && !g_dead.load(std::memory_order_acquire);
  if (!want) {
    if (!g_idle.load(std::memory_order_relaxed)) Idle(), g_idle.store(true, std::memory_order_release);
    return;
  }
  Core* const core = g_core.load(std::memory_order_acquire);
  if (!core) return;
  if (!g_source->stands()) return Kill("another hook is over the slots of DCS's buffer classes: its writes are not seen");
  // The observer's checked draws: its notes against d3d11 itself. The lever stands on those notes.
  if (g_acc.badB0 || g_acc.badSrv || g_acc.badIb || g_acc.badVs || g_acc.stMoved) return Kill("the notes and d3d11 differ: b0 %llu, vertex buffers %llu, index buffer %llu, shader %llu, state %llu", static_cast<unsigned long long>(g_acc.badB0),
                                                                              static_cast<unsigned long long>(g_acc.badSrv), static_cast<unsigned long long>(g_acc.badIb), static_cast<unsigned long long>(g_acc.badVs), static_cast<unsigned long long>(g_acc.stMoved));
  g_idle.store(false, std::memory_order_release);
  if (const uint64_t ep = g_epoch.load(std::memory_order_acquire); ep != g_epochSeen) {  // another thread wrote: every box is of another time
    g_epochSeen = ep;
    ++g_acc.lev.gaps;
    DropAll();
  }
  for (uint32_t i = 0; i < g_box.size(); ++i)
    if (g_box[i].held && (i >= g_pool.e.size() || g_pool.e[i].serial != g_box[i].serial || g_pool.e[i].state != Entry::kReady)) DropBox(i);
  size_t keep = 0;
  for (const Ticket& t : g_tickets) {
    const Core::Result r = core->Poll(g_ctx, t.at);
    if (r == Core::kPending) {
      g_tickets[keep++] = t;
      continue;
    }
    Boxed& b = g_box[t.place];
    if (!b.held || b.serial != t.serial || b.ticket != t.at) continue;  // dropped meanwhile
    b.ticket = -1, b.good = r == Core::kGood;
    if (!b.good) ++g_acc.lev.badPatch, DropBox(t.place), g_box[t.place].rewrites = 255;
  }
  g_tickets.resize(keep);
  g_buildLeft = kFrameBuild, g_evicted = false;
  if (g_smp.asked && g_seq >= g_smp.frame + 3) {
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT h = g_ctx->Map(g_cg.argSt, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (SUCCEEDED(h)) {
      uint64_t left = 0;
      for (uint32_t i = 0; i < g_smp.n; ++i) left += static_cast<const uint32_t*>(m.pData)[i * 5] / 3;
      g_ctx->Unmap(g_cg.argSt, 0);
      g_acc.lev.sampledTris += g_smp.tris, g_acc.lev.sampledLeft += left;
    }
    if (h != DXGI_ERROR_WAS_STILL_DRAWING) g_smp.asked = false;
  }
  CheckFrame();
}
void LeverFrame() {
  __try {
    FrameBody();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    Kill("a fault at a frame's start");
  }
}
constexpr LeverOps kLeverOps = {&LeverFrame, &LeverDraw, &LeverAfter, &LeverClose, &LeverPre, &LeverPost};

// ---------------------------------------------------------------------------
// Worker
// ---------------------------------------------------------------------------
constexpr char kSameHlsl[] = R"H(
Texture2DArray<T> a : register(t0);
Texture2DArray<T> b : register(t1);
RWByteAddressBuffer bad : register(u0);
[numthreads(8,8,1)] void csSame(uint3 p:SV_DispatchThreadID) {
  uint w,h,n; a.GetDimensions(w,h,n); if (p.x>=w||p.y>=h) return;
  uint was; if (any(asuint(a.Load(int4(p.xy,0,0)))!=asuint(b.Load(int4(p.xy,0,0))))) bad.InterlockedAdd(0,1,was);
}
)H";
void ReleaseCheckGpu() {
  for (IUnknown** p : std::initializer_list<IUnknown**>{reinterpret_cast<IUnknown**>(&g_cg.cmpF), reinterpret_cast<IUnknown**>(&g_cg.cmpU), reinterpret_cast<IUnknown**>(&g_cg.uBad),
                                                        reinterpret_cast<IUnknown**>(&g_cg.bad), reinterpret_cast<IUnknown**>(&g_cg.badSt), reinterpret_cast<IUnknown**>(&g_cg.argSt)})
    if (*p) (*p)->Release(), *p = nullptr;
}
const char* MakeCheckGpu(ID3D11Device* d) {
  std::string err;
  if (!(g_cg.cmpF = tcull::MakeCs(d, kSameHlsl, "csSame", "T", "float4", &err)) || !(g_cg.cmpU = tcull::MakeCs(d, kSameHlsl, "csSame", "T", "uint4", &err))) return "the check's shaders do not compile";
  D3D11_BUFFER_DESC b{16, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS};
  D3D11_UNORDERED_ACCESS_VIEW_DESC v{DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER};
  v.Buffer.NumElements = 4, v.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
  D3D11_BUFFER_DESC s{16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ}, t{kMaxDraws * 20, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
  return SUCCEEDED(d->CreateBuffer(&b, nullptr, &g_cg.bad)) && SUCCEEDED(d->CreateUnorderedAccessView(g_cg.bad, &v, &g_cg.uBad)) && SUCCEEDED(d->CreateBuffer(&s, nullptr, &g_cg.badSt)) &&
                 SUCCEEDED(d->CreateBuffer(&t, nullptr, &g_cg.argSt))
             ? nullptr
             : "no memory for the check";
}
void STDMETHODCALLTYPE RawIb(ID3D11DeviceContext* c, ID3D11Buffer* b, DXGI_FORMAT f, UINT o) {  // past the notes and the spread
  reinterpret_cast<IbFn>(g_w.owner[kIb] ? eshd::g_rpOrig[eshd::kRpIaIb] : g_orig[kIb])(c, b, f, o);
}
void STDMETHODCALLTYPE RawDrawInd(ID3D11DeviceContext* c, ID3D11Buffer* b, UINT o) { reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, UINT)>(g_rawDrawInd)(c, b, o); }

// The observer is in (Install) or about to be. Makes the GPU side; the render thread takes it at its next frame. Null: done.
const char* StartLever(uint64_t cap = kLeverBytes, const char* plant = nullptr) {
  if (g_dead.load()) return g_deadWhy;
  if (g_core.load()) return g_want = true, nullptr;
  if (!g_dev || !g_ctx) return "no device";
  // DCS's indirect draws may be the spread's: d3d11's own entry, from the slot or from under its hook.
  const int slot = DcsQv_ContextSlot("DrawIndexedInstancedIndirect");
  void* const head = slot < 0 ? nullptr : (*reinterpret_cast<void***>(g_ctx))[slot];
  g_rawDrawInd = head == eshd::kHooks[eshd::kDIdxInd] ? eshd::g_orig[eshd::kDIdxInd] : head;
  if (!g_rawDrawInd || !OwnEntry(g_rawDrawInd)) return "the indirect draw's entry is not d3d11's";
  std::unique_ptr<Core> c(new (std::nothrow) Core);
  if (!c) return "no memory";
  if (const char* why = c->Init(g_dev, SizesFor(cap), plant)) return why;
  if (const char* why = MakeCheckGpu(g_dev)) return ReleaseCheckGpu(), why;
  c->setIb = &RawIb, c->drawInd = &RawDrawInd;
  static std::string srcWhy;  // the worker's
  if (srcWhy = g_source->start(); !srcWhy.empty()) return ReleaseCheckGpu(), srcWhy.c_str();
  g_onChanged = &KillChanged;
  g_core.store(c.release(), std::memory_order_release);
  g_want = true;
  g_ops.store(&kLeverOps, std::memory_order_release);
  return nullptr;
}
// Before a stop: the render thread lets go of everything itself, at its next frame. While DCS draws no frames
// (a loading screen) it does not come, and StopLever does it.
void LetGo() {
  g_want = false;
  if (g_ops.load() && g_core.load())
    for (int i = 0; i < 100 && !g_idle.load(std::memory_order_acquire); ++i) Sleep(5);
}
// The memory given back while the observer stays (little video memory): true once the render thread has let go.
bool PauseLever() {
  g_want = false;
  if (!g_core.load()) return true;
  if (!g_idle.load(std::memory_order_acquire)) return false;
  g_ops.store(nullptr, std::memory_order_release);
  for (int i = 0; i < 200 && (g_busy.load() || g_w.open); ++i) Sleep(1);
  if (g_busy.load() || g_w.open) return false;
  g_source->stop();
  delete g_core.exchange(nullptr);
  ReleaseCheckGpu();
  return true;
}
// Behind Uninstall: no window is open and none will be.
void StopLever() {
  g_want = false;
  g_ops.store(nullptr, std::memory_order_release);
  g_source->stop();
  g_onChanged = nullptr;
  if (!g_drained) {  // a pass is still inside: what it may use is left alone
    g_core = nullptr, g_cg = CheckGpu{};
    g_box.clear(), g_vbOf.clear(), g_tickets.clear();
    g_idle = true;
    return;
  }
  DropAll();
  g_box.clear(), g_vbOf.clear(), g_tickets.clear();
  g_chk.drawn = false;
  EndTwins(), FreeTwins();
  g_chk = Check1{}, g_smp = Sample{};
  DropShaders();
  g_cutNow = 0, g_cutTried = false;
  delete g_core.exchange(nullptr);
  ReleaseCheckGpu();
  g_idle = true;
}

inline std::string LeverLine(const Acc& a, const char* what, int mode, double sec, double tscHz) {
  const LevAcc& l = a.lev;
  char b[1400];
  const auto U = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  const double f = a.qvFrames ? static_cast<double>(a.qvFrames) : 1;
  snprintf(b, sizeof(b),
           "compute cull lever %s: v=1 mode=%d sec=%.1f frames=%llu seen_tris=%.0f offered_tris=%.0f culled_list_tris=%.0f replaced_draws=%.1f replaced_tris=%.0f left_pct=%.1f "
           "cost_ms=%.4f cost_max_ms=%.4f culls=%llu under_floor=%llu core_refused=%llu batches=%llu builds=%llu build_tris=%llu bad_patches=%llu no_room=%llu dropped=%llu "
           "writes=%llu gaps=%llu foreign_writes=%llu watched_calls=%.0f checks=%llu check_bad=%d controls=%llu control_bad=%llu check_unable=%llu left_to_dcs:",
           what, mode, sec, U(a.frames), static_cast<double>(a.v[0].surfTris + a.v[1].surfTris) / f, l.offeredTris / f, l.cullTris / f, l.cut / f, l.cutTris / f,
           l.sampledTris ? 100.0 * static_cast<double>(l.sampledLeft) / static_cast<double>(l.sampledTris) : -1.0, CostMs(a, false, tscHz), a.timedFrames && tscHz > 0 ? a.maxTicks * 1000 / tscHz : -1.0,
           U(l.culls), U(l.floor), U(l.coreNo), U(l.batches), U(l.builds), U(l.buildTris), U(l.badPatch), U(l.noRoom), U(l.dropped), U(l.writes), U(l.gaps), U(g_foreignAll.load()), l.watched / f, U(l.checks),
           g_dead.load() ? 1 : 0, U(l.controls), U(l.controlBad), U(l.unable));
  std::string s = b;
  for (int k = 0; k < kWhys; ++k)
    if (l.why[k]) snprintf(b, sizeof(b), " %s=%llu", kWhyNames[k], U(l.why[k])), s += b;
  return s;
}
// The focus views' own line; "" = none had a window.
inline std::string FocusLine(const Acc& a, const char* what, double sec) {
  const LevAcc& l = a.lev;
  if (!l.fWindows) return "";
  char b[400];
  const auto U = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  const double f = a.qvFrames ? static_cast<double>(a.qvFrames) : 1;
  snprintf(b, sizeof(b), "compute cull focus %s: v=1 sec=%.1f windows=%llu seen_tris=%.0f offered_draws=%.1f focus_replaced_draws=%.1f focus_replaced_tris=%.0f focus_culls=%llu focus_under_floor=%llu floor_list_tris=%.0f",
           what, sec, U(l.fWindows), static_cast<double>(a.v[2].surfTris + a.v[3].surfTris) / f, l.fOffered / f, l.fCut / f, l.fCutTris / f, U(l.fCulls), U(l.fFloor),
           l.fFloor ? static_cast<double>(l.fFloorTris) / static_cast<double>(l.fFloor) : -1.0);
  return b;
}
// What keeps it from acting, in words; "" = it acts.
inline std::string LeverStatus(const Acc& a) {
  const LevAcc& l = a.lev;
  if (g_dead.load(std::memory_order_acquire)) return std::string("KILLED: ") + g_deadWhy;
  if (l.cut) return "";
  if (!l.offered) return a.frames && !a.qvFrames ? "the views are not told apart (no Quad Views, or its focus as wide as its periphery)" : "no large terrain surface draw in its views";
  if (l.floor && !l.culls) return "stands aside: under ComputeCullFloor";
  int w = 0;
  for (int k = 1; k < kWhys; ++k)
    if (l.why[k] > l.why[w]) w = k;
  if (w == kWShaderNew) return "stands aside: the terrain's shaders were made before the record was in (start DCS with ComputeCull=2 or 3 set)";
  if (w == kWShaderNo) return "stands aside: the terrain's shaders are not the known ones";
  return std::string("stands aside: ") + kWhyNames[w];
}
}  // namespace ccull
