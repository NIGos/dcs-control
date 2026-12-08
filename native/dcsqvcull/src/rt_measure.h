// Render-thread measurement round (rt-audit 2026-12-05, artifacts\rt-audit-2026-12-05\measure): counters for the
// "needs-measure" items of A_RENDERTHREAD.md and B_TREES_TERRAIN.md. Measure only, developer ini only: every key is in
// [RtMeasure], a section DCS Control never writes, and every key's default is 0 = nothing installed, nothing changed.
//
//   [RtMeasure] EmptyIndirect=1    (B L2) every DrawIndexedInstancedIndirect of DCS in the G-buffer, cascade and flat
//                                  shadow passes counted per pass; every EmptyIndirectEvery-th frame (default 8) each
//                                  draw's InstanceCount is copied on the GPU (4 bytes, CopySubresourceRegion into a
//                                  staging buffer) and read back frames later without waiting: how many had zero
//                                  instances, how many were issued inside a terrain render call, the render-thread
//                                  time between consecutive draws of the pass (the item's cost: DCS's binder, FX Apply
//                                  and the previous draw call) for empty and other draws. Rides on vb_spread.h's
//                                  per-pass DrawIndexedInstancedIndirect arm (early_shaders.h): passes the spread does
//                                  not select are armed for the count only, with the spread, its timing and its
//                                  counters untouched. DrawInstancedIndirect (non-indexed) is not counted.
//   [RtMeasure] TerrainRt=1        (A lever 4 / B L5) terrain_count.h's TerrainRenderable::render hook live: calls,
//                                  render-thread ms and LOD passes per (shading model, top-level pass) per frame.
//   [RtMeasure] QuadtreeWalk=1     (A lever 6) the terrain quadtree visit of the collect (edterrainGraphics41 +0x6e050,
//                                  2.9.32): its single root call site, its recursion and its item visitor call are
//                                  sent through our thunks (three 5-byte call rel32 rewrites with every other thread
//                                  suspended; the analysed build only, by the function's bytes): walks, node visits,
//                                  accepted items and walk time per frame; every QuadtreeWalkEvery-th frame (default
//                                  30) each walk's frustum planes, its visitor closure's camera / distance / level
//                                  values and its accepted items are kept, and walks of one frame that differ only in
//                                  the frustum are paired: is the smaller walk's item list exactly the larger walk's
//                                  list filtered by the smaller walk's planes (DCS's own plane test, BoxPasses below)?
//   [RtMeasure] LightDiag=1        (B L1-A) cascade_cache.h's light-view diagnostic (LightDiagTick there).
//   [RtMeasure] EmptyOracle=1      (B L2, step 1) empty_live.h: the read-only check of the conservative empty-bucket
//                                  proof (empty_oracle.h) against DCS's own counts, one culling chain every
//                                  EmptyOracleEvery-th frame (default 30); arms the same per-pass draw hook.
//   [RtMeasure] LogSec (default 10), Block (the runner's block tag, printed in every line; a change starts a window).
//
// Included once from main.cpp (main/features.inc) before vb_spread.h (uses terrcount, pacer::AllocNear, qvpatch, Log,
// g_quadFrame).
#pragma once

// (std headers: main.cpp includes them at global scope before its anonymous namespace; <array> via early_shaders.h's
// users, <algorithm> via profiler.h's.)

#include "empty_live.h"

namespace eshd {
bool CreatedHash(void* obj, std::array<uint8_t, 16>* h);  // early_shaders.h: the VS's DXBC checksum when recorded
}

namespace rtm {

using Ctx = ID3D11DeviceContext;

// The pass index of a top-level pass (pure; the tests' reference): G-buffer passes, the four cascades, the flat shadow
// pass; -1 for every other pass.
enum PassIx : int { kPGBuffer, kPC0, kPC1, kPC2, kPC3, kPFlat, kPassN };
const char* const kPassName[kPassN] = {"gbuffer", "c0", "c1", "c2", "c3", "flat"};
inline int PassOf(const char* label, bool gbuffer, bool cascade) {
  if (gbuffer) return kPGBuffer;
  if (!label) return -1;
  if (strstr(label, "SimpleFlatShadowPass")) return kPFlat;
  if (!cascade) return -1;
  for (const char* p = strstr(label, "CascadeShadowPass"); p; p = strstr(p + 1, "CascadeShadowPass"))
    if (p[17] >= '0' && p[17] <= '3' && p[18] == 0) return kPC0 + (p[17] - '0');
  return -1;
}

std::atomic<int> g_block{0};

// ===========================================================================
// Empty indirect draws (B L2)
// ===========================================================================
namespace indempty {

std::atomic<bool> g_on{false};
std::atomic<int> g_every{8};
inline bool On() { return g_on.load(std::memory_order_relaxed) || eolive::On(); }  // EmptyOracle arms the same hook

// per draw of a sampled frame (render thread)
struct Rec {
  uint8_t pass;
  uint8_t terrain;  // issued inside a TerrainRenderable::render call (terrain_count.h; only with TerrainRt on)
  uint32_t gap;     // TSC ticks of DCS's own time since our previous draw hook of the pass (UINT32_MAX: first draw)
  const void* vs;
  // TSC ticks of the DrawIndexedInstancedIndirect call itself (d3d11 + driver, early_shaders.h E_DrawIdxInd around the
  // original entry; UINT32_MAX: not timed). A skip at the D3D level saves this part only: gap is mostly DCS's binder and
  // FX Apply for the draw, done before the call.
  uint32_t call = UINT32_MAX;
};
constexpr int kRing = 4;
constexpr uint32_t kMaxRec = 16384;
struct Slot {
  ID3D11Buffer* st = nullptr;  // staging, kMaxRec x 4 bytes: draw j's InstanceCount at j x 4
  std::vector<Rec> recs;
  bool open = false, pending = false;
  int waits = 0;
};
Slot g_ring[kRing];
int g_cur = -1;
uint64_t g_frame = ~0ull;
uint64_t g_lastOut = 0;  // TSC when our previous draw hook of the pass returned
bool g_first = true;
int g_lastRec = -1;  // the record OnDraw just added (render thread): OnCall times its call

// all frames (render thread adds, worker takes)
std::atomic<uint64_t> c_frames{0}, c_draws[kPassN]{}, c_passes[kPassN]{}, c_armed{0}, c_refused{0}, c_lost{0},
    c_overflow{0}, c_noArgs{0}, c_stagingFail{0};

// read back (render thread aggregates under g_aggMu; worker takes)
struct PassAgg {
  uint64_t draws = 0, empty = 0, terrDraws = 0, terrEmpty = 0, gapN = 0, gapEmptyN = 0;
  uint64_t gapTicks = 0, gapEmptyTicks = 0;
  uint64_t callN = 0, callEmptyN = 0, callTicks = 0, callEmptyTicks = 0;
};
struct VsAgg {
  uint64_t draws = 0, empty = 0;
};
struct Agg {
  uint64_t sampled = 0;
  PassAgg p[kPassN];
  std::unordered_map<const void*, VsAgg> vs;
};
std::mutex g_aggMu;
Agg g_agg;

// Adds one read-back frame (pure apart from the aggregate; unit-tested).
inline void AddFrame(Agg& a, const std::vector<Rec>& recs, const uint32_t* counts) {
  ++a.sampled;
  for (size_t j = 0; j < recs.size(); ++j) {
    const Rec& r = recs[j];
    if (r.pass >= kPassN) continue;
    PassAgg& p = a.p[r.pass];
    const bool empty = counts[j] == 0;
    ++p.draws;
    if (empty) ++p.empty;
    if (r.terrain) {
      ++p.terrDraws;
      if (empty) ++p.terrEmpty;
    }
    if (r.gap != UINT32_MAX) {
      ++p.gapN, p.gapTicks += r.gap;
      if (empty) ++p.gapEmptyN, p.gapEmptyTicks += r.gap;
    }
    if (r.call != UINT32_MAX) {
      ++p.callN, p.callTicks += r.call;
      if (empty) ++p.callEmptyN, p.callEmptyTicks += r.call;
    }
    VsAgg& v = a.vs[r.vs];
    ++v.draws;
    if (empty) ++v.empty;
  }
}

void Poll(Ctx* c) {
  for (Slot& s : g_ring) {
    if (!s.pending) continue;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(s.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
      if (++s.waits > 240) s.pending = false, c_lost.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    s.pending = false;
    if (FAILED(hr)) {
      c_lost.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    {
      std::lock_guard<std::mutex> lock(g_aggMu);
      AddFrame(g_agg, s.recs, static_cast<const uint32_t*>(m.pData));
    }
    c->Unmap(s.st, 0);
  }
}

// Every top-level pass begin while nothing of ours is armed (vb_spread.h FrameStep): frame bookkeeping, read-back.
void FrameStep(Ctx* c, uint64_t frame) {
  if (frame != g_frame) {
    g_frame = frame;
    if (g_cur >= 0) g_ring[g_cur].open = false, g_ring[g_cur].pending = !g_ring[g_cur].recs.empty();
    g_cur = -1;
    if (On()) {
      c_frames.fetch_add(1, std::memory_order_relaxed);
      const int every = g_every.load(std::memory_order_relaxed);
      if (every > 0 && frame % static_cast<uint64_t>(every) == 0) {
        for (int i = 0; i < kRing; ++i)
          if (!g_ring[i].open && !g_ring[i].pending) {
            g_ring[i].open = true;
            g_ring[i].waits = 0;
            g_ring[i].recs.clear();
            g_cur = i;
            break;
          }
        if (g_cur < 0) c_lost.fetch_add(1, std::memory_order_relaxed);
      }
    }
  }
  Poll(c);
  eolive::FrameStep(c, frame);
}

// A counted pass begins (vb_spread.h PassBegin, render thread).
void PassBegin(int pass) {
  c_passes[pass].fetch_add(1, std::memory_order_relaxed);
  g_first = true;
}
void PassArmed(bool armed) { (armed ? c_armed : c_refused).fetch_add(1, std::memory_order_relaxed); }

// Before DCS's DrawIndexedInstancedIndirect in a counted, armed pass (vb_spread.h DrawPre, render thread, under
// early_shaders.h Pre's SEH frame). Reads DCS's state only; the copy writes our staging buffer only.
void OnDraw(Ctx* c, ID3D11Device* d, ID3D11Buffer* args, UINT off, int pass) {
  const uint64_t tIn = __rdtsc();
  g_lastRec = -1;
  c_draws[pass].fetch_add(1, std::memory_order_relaxed);
  if (eolive::On()) {
    const uint32_t gap = g_first ? UINT32_MAX : static_cast<uint32_t>((std::min)(tIn - g_lastOut, uint64_t(UINT32_MAX - 1)));
    eolive::OnDraw(c, d, args, off, pass, gap);
    if (g_cur < 0) g_first = false, g_lastOut = __rdtsc();
  }
  if (g_cur < 0) return;
  Slot& s = g_ring[g_cur];
  if (!args) {
    c_noArgs.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (s.recs.size() >= kMaxRec) {
    c_overflow.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (!s.st) {
    D3D11_BUFFER_DESC bd{kMaxRec * 4, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    if (!d || FAILED(d->CreateBuffer(&bd, nullptr, &s.st)) || !s.st) {
      s.st = nullptr;
      c_stagingFail.fetch_add(1, std::memory_order_relaxed);
      s.open = false;
      g_cur = -1;
      return;
    }
  }
  Rec r;
  r.pass = static_cast<uint8_t>(pass);
  r.terrain = terrcount::g_depth > 0 ? 1 : 0;
  r.gap = g_first ? UINT32_MAX : static_cast<uint32_t>((std::min)(tIn - g_lastOut, uint64_t(UINT32_MAX - 1)));
  ID3D11VertexShader* vs = nullptr;
  c->VSGetShader(&vs, nullptr, nullptr);
  r.vs = vs;
  if (vs) vs->Release();  // the pointer is a key only
  const D3D11_BOX box{off + 4, 0, 0, off + 8, 1, 1};  // InstanceCount
  c->CopySubresourceRegion(s.st, 0, static_cast<UINT>(s.recs.size() * 4), 0, 0, args, 0, &box);
  s.recs.push_back(r);
  g_lastRec = static_cast<int>(s.recs.size() - 1);
  g_first = false;
  g_lastOut = __rdtsc();
}
// After DCS's DrawIndexedInstancedIndirect (early_shaders.h E_DrawIdxInd): the call's own ticks into the record OnDraw
// added for it on a sampled frame.
inline void OnCall(uint64_t ticks) {
  if (g_lastRec < 0) return;
  if (g_cur >= 0 && static_cast<size_t>(g_lastRec) < g_ring[g_cur].recs.size())
    g_ring[g_cur].recs[static_cast<size_t>(g_lastRec)].call = static_cast<uint32_t>((std::min)(ticks, uint64_t(UINT32_MAX - 1)));
  g_lastRec = -1;
}

void ReleaseAll() {
  for (Slot& s : g_ring) {
    if (s.st) s.st->Release();
    s = Slot{};
  }
  g_cur = -1;
  g_frame = ~0ull;
}

// The window line (worker).
std::string Line(double sec, int block, int every, uint64_t frames, const uint64_t* draws, const uint64_t* passes,
                 uint64_t armed, uint64_t refused, uint64_t lost, uint64_t overflow, const Agg& a, double tscHz) {
  char b[640];
  const double f = frames ? double(frames) : 1.0;
  std::string s;
  snprintf(b, sizeof(b), "empty indirect %.1f s block=%d every=%d: frames=%llu sampled=%llu lost=%llu overflow=%llu "
           "passes armed=%llu refused=%llu",
           sec, block, every, (unsigned long long)frames, (unsigned long long)a.sampled, (unsigned long long)lost,
           (unsigned long long)overflow, (unsigned long long)armed, (unsigned long long)refused);
  s = b;
  double totDraws = 0, totEmpty = 0, totEmptyUs = 0, totEmptyCallUs = 0;
  for (int k = 0; k < kPassN; ++k) {
    const PassAgg& p = a.p[k];
    if (!draws[k] && !p.draws) continue;
    const double dpf = draws[k] / f;
    const double frac = p.draws ? double(p.empty) / p.draws : 0.0;
    const double gapUs = p.gapN && tscHz > 0 ? p.gapTicks / double(p.gapN) / tscHz * 1e6 : 0.0;
    const double gapEUs = p.gapEmptyN && tscHz > 0 ? p.gapEmptyTicks / double(p.gapEmptyN) / tscHz * 1e6 : 0.0;
    const double callUs = p.callN && tscHz > 0 ? p.callTicks / double(p.callN) / tscHz * 1e6 : 0.0;
    const double callEUs = p.callEmptyN && tscHz > 0 ? p.callEmptyTicks / double(p.callEmptyN) / tscHz * 1e6 : 0.0;
    snprintf(b, sizeof(b), " | %s draws/f=%.1f passes/f=%.2f sampled=%llu empty=%llu (%.1f %%) terrain=%llu "
             "(empty %llu) gap_us all=%.3f empty=%.3f call_us all=%.3f empty=%.3f",
             kPassName[k], dpf, passes[k] / f, (unsigned long long)p.draws, (unsigned long long)p.empty, 100.0 * frac,
             (unsigned long long)p.terrDraws, (unsigned long long)p.terrEmpty, gapUs, gapEUs, callUs, callEUs);
    totEmptyCallUs += dpf * frac * callEUs;
    s += b;
    totDraws += dpf;
    totEmpty += dpf * frac;
    totEmptyUs += dpf * frac * gapEUs;
  }
  snprintf(b, sizeof(b), " | total draws/f=%.1f empty/f=%.1f empty_ms/f=%.3f emptyCall_ms/f=%.3f", totDraws, totEmpty,
           totEmptyUs / 1000.0, totEmptyCallUs / 1000.0);
  s += b;
  return s;
}
// The VS families with the most empty draws (worker; hashes when early_shaders.h's creation record saw the VS).
std::string TopVs(const Agg& a, int n) {
  std::vector<std::pair<const void*, VsAgg>> v(a.vs.begin(), a.vs.end());
  std::sort(v.begin(), v.end(), [](const auto& x, const auto& y) { return x.second.empty > y.second.empty; });
  std::string s = "empty indirect top VS by empty draws:";
  char b[160];
  for (int i = 0; i < n && i < static_cast<int>(v.size()); ++i) {
    std::array<uint8_t, 16> h{};
    char hs[12] = "early";
    if (eshd::CreatedHash(const_cast<void*>(v[i].first), &h)) snprintf(hs, sizeof(hs), "%02x%02x%02x%02x", h[0], h[1], h[2], h[3]);
    snprintf(b, sizeof(b), " %p(%s) %llu/%llu", v[i].first, hs, (unsigned long long)v[i].second.empty,
             (unsigned long long)v[i].second.draws);
    s += b;
  }
  return s;
}

}  // namespace indempty

// ===========================================================================
// Terrain render-thread cost live (A lever 4 / B L5): terrain_count.h's hook, per (shading model, pass)
// ===========================================================================
namespace terrlive {

std::atomic<int> g_state{0};  // 0 not tried, 1 installed, -1 not available (logged once)

std::string Lines(const std::map<std::pair<int, int>, terrcount::LiveStat>& m, double frames, double tscHz, double sec,
                  int block) {
  std::string s;
  char b[256];
  double total = 0, calls = 0;
  for (auto& kv : m) total += kv.second.cycles, calls += kv.second.calls;
  const double f = frames > 0 ? frames : 1.0;
  snprintf(b, sizeof(b), "terrain rt %.1f s block=%d: frames=%.0f calls/f=%.1f ms/f=%.3f", sec, block, frames, calls / f,
           tscHz > 0 ? total / tscHz * 1000.0 / f : 0.0);
  s = b;
  for (auto& kv : m) {
    const int pass = kv.first.second;
    snprintf(b, sizeof(b), " | shading %d %s: calls/f=%.2f ms/f=%.3f lod/call=%.2f", kv.first.first,
             pass >= 0 && pass < kPassN ? kPassName[pass] : "other", kv.second.calls / f,
             tscHz > 0 ? kv.second.cycles / tscHz * 1000.0 / f : 0.0,
             kv.second.calls ? double(kv.second.lodPasses) / kv.second.calls : 0.0);
    s += b;
  }
  return s;
}

}  // namespace terrlive

// ===========================================================================
// Terrain quadtree walk (A lever 6)
// ===========================================================================
namespace qtwalk {

// edterrainGraphics41.dll 2.9.32 [V artifacts\rt-audit-2026-12-05\measure\tools\dis.py]: bool walk(tree, frustum,
// visitor closure, node) at +0x6e050: node = tree[+0x90] + node x 0x30 (box at +0, first item +0x18, count +0x1c,
// children +0x20..+0x2c, -1 none); node box against the frustum (+0x1e6a0); each item's box (tree[+0x68] + i x 24:
// lo xyz, hi xyz) against every plane (the loop inlined); a passing item goes to the visitor
// bool visit(closure, &tree[+0x40][i], box) at +0x6eae0, which may stop the walk; then the four children. Frustum:
// planes of 0x28 bytes (a, b, c, d as doubles, then the second and the first corner selector), count at +0x1a8.
constexpr uint32_t kWalkRva = 0x6e050, kWalkLen = 0x220, kVisitRva = 0x6eae0;
constexpr uint32_t kRootSite = 0x7334c, kRecSite = 0x6e22c, kVisitSite = 0x6e1fe;
constexpr uint64_t kWalkFnv = 0x9d53c6c6a2c01fc8ull;
constexpr uint8_t kVisitPro[10] = {0x40, 0x53, 0x55, 0x56, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
constexpr uint32_t kFrCount = 0x1a8;
constexpr int kMaxPlanes = 10;

#pragma pack(push, 1)
struct Plane {
  double a, b, c, d;
  int32_t second, first;  // corner selectors: bit 0 x hi, bit 1 y hi, bit 2 z hi
};
#pragma pack(pop)
static_assert(sizeof(Plane) == 0x28, "DCS's frustum plane");

// DCS's plane distance of one box corner (the same operations in the same order: y b + x a, + z c, + d in double, then
// rounded to float).
inline float PlaneDist(const Plane& p, const float* box, int sel) {
  const double x = (sel & 1) ? box[3] : box[0];
  const double y = (sel & 2) ? box[4] : box[1];
  const double z = (sel & 4) ? box[5] : box[2];
  double s = y * p.b;
  s = s + x * p.a;
  s = s + z * p.c;
  s = s + p.d;
  return static_cast<float>(s);
}
// DCS's item (and node) test: false when, for one plane, the first corner is not in front and the second is behind.
inline bool BoxPasses(const Plane* pl, int n, const float* box) {
  for (int k = 0; k < n; ++k) {
    if (PlaneDist(pl[k], box, pl[k].first) > 0.0f) continue;
    if (0.0f > PlaneDist(pl[k], box, pl[k].second)) return false;
  }
  return true;
}

inline uint64_t Fnv(const uint8_t* p, size_t n) {
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
  return h;
}

// What the visitor's closure holds besides the frustum [G: read from the visitor's code; +0x30 -> camera object with
// the position at +0x20, +0x38 / +0x40 -> distance limits, +0x50 -> level, +0x00 / +0x20 / +0x28 -> flags, +0x08 ->
// clip box when flag +0x00 is set]. Two walks with equal values differ only in the frustum.
struct Sig {
  double cam[3] = {}, dmin = 0, dmax = 0;
  int level = 0;
  uint8_t f0 = 0, f20 = 0, f28 = 0;
  float clip[6] = {};
  bool Same(const Sig& o) const {
    return memcmp(cam, o.cam, sizeof(cam)) == 0 && memcmp(&dmin, &o.dmin, 8) == 0 && memcmp(&dmax, &o.dmax, 8) == 0 &&
           level == o.level && f0 == o.f0 && f20 == o.f20 && f28 == o.f28 && memcmp(clip, o.clip, sizeof(clip)) == 0;
  }
};
bool ReadSig(const void* closure, Sig* s) {
  __try {
    auto at = [&](size_t off) { return *reinterpret_cast<const uint8_t* const*>(static_cast<const uint8_t*>(closure) + off); };
    const uint8_t* cam = *reinterpret_cast<const uint8_t* const*>(at(0x30));
    memcpy(s->cam, cam + 0x20, sizeof(s->cam));
    memcpy(&s->dmin, at(0x38), 8);
    memcpy(&s->dmax, at(0x40), 8);
    memcpy(&s->level, at(0x50), 4);
    s->f0 = *at(0x00), s->f20 = *at(0x20), s->f28 = *at(0x28);
    if (s->f0) memcpy(s->clip, at(0x08), sizeof(s->clip));
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
int ReadPlanes(const void* frustum, Plane* out) {
  __try {
    const int n = *reinterpret_cast<const int32_t*>(static_cast<const uint8_t*>(frustum) + kFrCount);
    if (n < 0 || n > kMaxPlanes) return -1;
    memcpy(out, frustum, sizeof(Plane) * n);
    return n;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}
bool ReadItem(const int* id, const float* box, int* idOut, float* boxOut) {
  __try {
    *idOut = *id;
    memcpy(boxOut, box, 24);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

constexpr size_t kMaxItems = 1u << 16;  // per kept walk; more: the walk is marked truncated (no pair verdict)
struct WalkRec {
  uint64_t frame = 0;
  uint32_t tid = 0;
  const void* tree = nullptr;
  uint32_t visits = 0, accepted = 0;
  uint64_t ticks = 0;
  bool result = true, sigOk = false, truncated = false;
  Sig sig;
  int nPlanes = -1;
  Plane planes[kMaxPlanes] = {};
  std::vector<int> ids;
  std::vector<std::array<float, 6>> boxes;
};

using WalkFn = bool(__fastcall*)(void* tree, void* frustum, void* closure, int node);
using VisitFn = bool(__fastcall*)(void* closure, const int* id, const float* box);
WalkFn g_walk = nullptr;
VisitFn g_visit = nullptr;
std::atomic<bool> g_on{false};
std::atomic<int> g_every{30};
std::atomic<int> g_inflight{0};
std::atomic<int> g_state{0};  // 0 not installed, 1 patched, -1 not the analysed build / failed (logged once)
thread_local WalkRec* t_walk = nullptr;
thread_local bool t_keep = false;
std::atomic<uint64_t> c_walks{0}, c_visits{0}, c_accepted{0}, c_ticks{0}, c_aborted{0}, c_kept{0}, c_dropped{0},
    c_planeFail{0}, c_sigFail{0};
std::mutex g_recMu;
std::vector<WalkRec> g_recs;  // kept walks, under g_recMu (worker takes)
constexpr size_t kMaxRecs = 4096;

bool __fastcall RootWrap(void* tree, void* frustum, void* closure, int node) {
  g_inflight.fetch_add(1, std::memory_order_acq_rel);
  if (!g_on.load(std::memory_order_relaxed)) {
    const bool r = g_walk(tree, frustum, closure, node);
    g_inflight.fetch_sub(1, std::memory_order_acq_rel);
    return r;
  }
  WalkRec w;
  w.frame = g_quadFrame.load(std::memory_order_relaxed);
  const int every = g_every.load(std::memory_order_relaxed);
  const bool keep = every > 0 && w.frame % static_cast<uint64_t>(every) == 0;
  if (keep) {
    w.tid = GetCurrentThreadId();
    w.tree = tree;
    w.nPlanes = ReadPlanes(frustum, w.planes);
    if (w.nPlanes < 0) c_planeFail.fetch_add(1, std::memory_order_relaxed);
    w.sigOk = ReadSig(closure, &w.sig);
    if (!w.sigOk) c_sigFail.fetch_add(1, std::memory_order_relaxed);
  }
  WalkRec* prev = t_walk;
  const bool prevKeep = t_keep;
  t_walk = &w;
  t_keep = keep;
  const uint64_t t0 = __rdtsc();
  const bool r = g_walk(tree, frustum, closure, node);
  w.ticks = __rdtsc() - t0;
  t_walk = prev;
  t_keep = prevKeep;
  w.visits += 1;  // the root node
  w.result = r;
  c_walks.fetch_add(1, std::memory_order_relaxed);
  c_visits.fetch_add(w.visits, std::memory_order_relaxed);
  c_accepted.fetch_add(w.accepted, std::memory_order_relaxed);
  c_ticks.fetch_add(w.ticks, std::memory_order_relaxed);
  if (!r) c_aborted.fetch_add(1, std::memory_order_relaxed);
  if (keep) {
    std::lock_guard<std::mutex> lock(g_recMu);
    if (g_recs.size() < kMaxRecs) {
      g_recs.push_back(std::move(w));
      c_kept.fetch_add(1, std::memory_order_relaxed);
    } else {
      c_dropped.fetch_add(1, std::memory_order_relaxed);
    }
  }
  g_inflight.fetch_sub(1, std::memory_order_acq_rel);
  return r;
}
bool __fastcall RecWrap(void* tree, void* frustum, void* closure, int node) {
  if (WalkRec* w = t_walk) ++w->visits;
  return g_walk(tree, frustum, closure, node);
}
bool __fastcall VisitWrap(void* closure, const int* id, const float* box) {
  if (WalkRec* w = t_walk) {
    ++w->accepted;
    if (t_keep && !w->truncated) {
      int i = 0;
      std::array<float, 6> b{};
      if (w->ids.size() >= kMaxItems || !ReadItem(id, box, &i, b.data())) {
        w->truncated = true;
      } else {
        w->ids.push_back(i);
        w->boxes.push_back(b);
      }
    }
  }
  return g_visit(closure, id, box);
}

// --- patching (worker) ---
uint8_t* g_base = nullptr;
uint8_t* g_page = nullptr;  // our three thunks (never freed: a thread may still be on its way through one)
uint8_t g_orig[3][5] = {}, g_new[3][5] = {};
uint8_t* g_site[3] = {};
bool g_testImage = false;  // the tests patch an image they loaded themselves (not by that module name)

// The analysed build: the walk's 0x220 bytes, its three call sites (E8 to the walk, the walk, the visitor), the
// visitor's prologue. Pure on the image (the tests run it on the installed DLL).
bool Recognize(const uint8_t* base) {
  __try {
    if (Fnv(base + kWalkRva, kWalkLen) != kWalkFnv) return false;
    if (memcmp(base + kVisitRva, kVisitPro, sizeof(kVisitPro)) != 0) return false;
    const uint32_t sites[3] = {kRootSite, kRecSite, kVisitSite}, tgts[3] = {kWalkRva, kWalkRva, kVisitRva};
    for (int i = 0; i < 3; ++i) {
      if (base[sites[i]] != 0xE8) return false;
      int32_t rel;
      memcpy(&rel, base + sites[i] + 1, 4);
      if (static_cast<int64_t>(sites[i]) + 5 + rel != tgts[i]) return false;
    }
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool Patch(uint8_t* base) {
  if (!Recognize(base)) return false;
  if (!g_page || g_base != base) {
    g_page = pacer::AllocNear(base);
    if (!g_page) return false;
    void* const targets[3] = {reinterpret_cast<void*>(&RootWrap), reinterpret_cast<void*>(&RecWrap),
                              reinterpret_cast<void*>(&VisitWrap)};
    for (int i = 0; i < 3; ++i) {
      uint8_t* t = g_page + 16 * i;
      t[0] = 0x48, t[1] = 0xB8;  // mov rax, imm64
      memcpy(t + 2, &targets[i], 8);
      t[10] = 0xFF, t[11] = 0xE0;  // jmp rax
    }
    DWORD old;
    VirtualProtect(g_page, 4096, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), g_page, 64);
    g_base = base;
  }
  g_walk = reinterpret_cast<WalkFn>(base + kWalkRva);
  g_visit = reinterpret_cast<VisitFn>(base + kVisitRva);
  const uint32_t sites[3] = {kRootSite, kRecSite, kVisitSite};
  qvpatch::Site s[3];
  for (int i = 0; i < 3; ++i) {
    g_site[i] = base + sites[i];
    memcpy(g_orig[i], g_site[i], 5);
    const int64_t rel = reinterpret_cast<int64_t>(g_page + 16 * i) - reinterpret_cast<int64_t>(g_site[i] + 5);
    if (rel != static_cast<int32_t>(rel)) return false;
    const int32_t r32 = static_cast<int32_t>(rel);
    g_new[i][0] = 0xE8;
    memcpy(g_new[i] + 1, &r32, 4);
    s[i] = {g_site[i], g_new[i], 5, g_orig[i], g_site[i], 5};
  }
  return qvpatch::WriteSuspended(s, 3);
}
bool Unpatch() {
  if (g_state.load() != 1) return true;
  if (reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll")) != g_base && g_base &&
      !g_testImage) {
    g_state = 0;  // the module went away with our call sites in it: nothing to put back
    return true;
  }
  qvpatch::Site s[3];
  for (int i = 0; i < 3; ++i) s[i] = {g_site[i], g_orig[i], 5, g_new[i], g_site[i], 5};
  if (!qvpatch::WriteSuspended(s, 3)) return false;
  g_state = 0;
  return true;
}

// Pairs of one kept frame (pure; unit-tested): walks of the same tree with the same closure values and a different
// frustum. In each group the walk with the most accepted items is the reference B; every other walk A is checked:
// subset (each of A's items in B's list) and exact (B's list filtered by A's planes, in B's order, equals A's list).
struct PairStats {
  uint64_t frames = 0, walks = 0, visits = 0, accepted = 0, groups = 0, pairs = 0, samePlanes = 0, subset = 0, exact = 0,
           skipped = 0, visitsExact = 0, visitsPairs = 0, extraItems = 0, missingItems = 0;
};
inline bool Filtered(const WalkRec& a, const WalkRec& b, uint64_t* extra, uint64_t* missing) {
  std::vector<int> f;
  f.reserve(a.ids.size());
  for (size_t i = 0; i < b.ids.size(); ++i)
    if (BoxPasses(a.planes, a.nPlanes, b.boxes[i].data())) f.push_back(b.ids[i]);
  std::vector<int> x = a.ids, y = f;
  std::sort(x.begin(), x.end());
  std::sort(y.begin(), y.end());
  size_t i = 0, j = 0;
  while (i < x.size() || j < y.size()) {
    if (j == y.size() || (i < x.size() && x[i] < y[j])) ++*extra, ++i;         // A accepts, the filter does not
    else if (i == x.size() || y[j] < x[i]) ++*missing, ++j;                     // the filter keeps, A did not accept
    else ++i, ++j;
  }
  return f == a.ids;
}
inline void AnalyseFrame(const std::vector<const WalkRec*>& walks, PairStats* st) {
  ++st->frames;
  std::vector<bool> used(walks.size(), false);
  for (size_t i = 0; i < walks.size(); ++i) {
    st->walks++;
    st->visits += walks[i]->visits;
    st->accepted += walks[i]->accepted;
  }
  for (size_t i = 0; i < walks.size(); ++i) {
    if (used[i]) continue;
    std::vector<size_t> g{i};
    used[i] = true;
    const WalkRec& wi = *walks[i];
    for (size_t j = i + 1; j < walks.size(); ++j) {
      const WalkRec& wj = *walks[j];
      if (used[j] || wj.tree != wi.tree || !wi.sigOk || !wj.sigOk || !wi.sig.Same(wj.sig)) continue;
      used[j] = true;
      g.push_back(j);
    }
    if (g.size() < 2) continue;
    ++st->groups;
    size_t bi = g[0];
    for (size_t k : g)
      if (walks[k]->accepted > walks[bi]->accepted) bi = k;
    const WalkRec& b = *walks[bi];
    for (size_t k : g) {
      if (k == bi) continue;
      const WalkRec& a = *walks[k];
      ++st->pairs;
      st->visitsPairs += a.visits;
      if (a.truncated || b.truncated || a.nPlanes < 0 || b.nPlanes < 0 || !a.result || !b.result) {
        ++st->skipped;
        continue;
      }
      if (a.nPlanes == b.nPlanes && memcmp(a.planes, b.planes, sizeof(Plane) * a.nPlanes) == 0) {
        ++st->samePlanes;
        continue;
      }
      std::vector<int> x = a.ids, y = b.ids;
      std::sort(x.begin(), x.end());
      std::sort(y.begin(), y.end());
      if (std::includes(y.begin(), y.end(), x.begin(), x.end())) ++st->subset;
      if (Filtered(a, b, &st->extraItems, &st->missingItems)) {
        ++st->exact;
        st->visitsExact += a.visits;
      }
    }
  }
}

void Shutdown() {
  g_on = false;
  Unpatch();
  for (int i = 0; i < 400 && g_inflight.load() != 0; ++i) Sleep(5);
}

}  // namespace qtwalk

// ===========================================================================
// Worker tick (every second): the keys applied, one line per item every LogSec
// ===========================================================================
struct Keys {
  bool lightDiag = false, emptyIndirect = false, terrainRt = false, quadtreeWalk = false, emptyOracle = false;
  int emptyOracleEvery = 30, emptyEvery = 8, quadtreeEvery = 30, logSec = 10, block = 0;
  int emptyOracleDump = 0;  // [RtMeasure] EmptyOracleDump (levers audit E8)
  bool emptySkip = false;   // [RtMeasure] EmptySkip (empty_skip_live.h): runs the oracle's capture too
  bool emptySkip2 = false;  // [RtMeasure] EmptySkip2 (v2; takes v1's place when both are set)
  // Audit 2026-12-08 I3: the engine kill switch (g_engineOff) or a running benchmark. EmptySkip / EmptySkip2 change what
  // DCS draws (an engine part, parts.inc), so either holds them off whatever their keys say; the oracle (measure only)
  // keeps its own key.
  bool engineOff = false;
};
// The skip's keys as applied: on only with the kill switch off and no benchmark running.
inline bool SkipOn(const Keys& k) { return (k.emptySkip || k.emptySkip2) && !k.engineOff; }
inline bool Skip2On(const Keys& k) { return k.emptySkip2 && !k.engineOff; }

void TickQuadtree(const Keys& k, bool due, double sec, uint64_t frames) {
  using namespace qtwalk;
  if (k.quadtreeWalk && g_state.load() == 0) {
    if (auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"))) {
      if (Patch(base)) {
        g_state = 1;
        Log("quadtree walk: in (edterrainGraphics41 +0x%x root / recursion / visitor call sites through our thunks)",
            kWalkRva);
      } else {
        g_state = -1;
        Log("quadtree walk: edterrainGraphics41.dll is not the analysed build (or the call sites could not be "
            "written); not installed");
      }
    }
  }
  g_every = (std::max)(0, k.quadtreeEvery);
  g_on = k.quadtreeWalk && g_state.load() == 1;
  if (!k.quadtreeWalk && g_state.load() == 1) {
    if (Unpatch()) Log("quadtree walk: out (DCS's call sites back)");
  }
  if (!due) return;
  const uint64_t walks = c_walks.exchange(0), visits = c_visits.exchange(0), acc = c_accepted.exchange(0),
                 ticks = c_ticks.exchange(0), aborted = c_aborted.exchange(0), kept = c_kept.exchange(0),
                 dropped = c_dropped.exchange(0), pf = c_planeFail.exchange(0), sf = c_sigFail.exchange(0);
  std::vector<WalkRec> recs;
  {
    std::lock_guard<std::mutex> lock(g_recMu);
    recs.swap(g_recs);
  }
  if (!k.quadtreeWalk && !walks && recs.empty()) return;
  std::map<uint64_t, std::vector<const WalkRec*>> byFrame;
  for (const WalkRec& w : recs) byFrame[w.frame].push_back(&w);
  PairStats ps;
  for (auto& kv : byFrame) AnalyseFrame(kv.second, &ps);
  const double f = frames ? double(frames) : 1.0;
  Log("quadtree walk %.1f s block=%d every=%d: frames=%llu walks/f=%.2f visits/f=%.1f accepted/f=%.1f walk_ms/f=%.3f "
      "(sum over threads) aborted=%llu | kept frames=%llu walks=%llu (dropped %llu, plane reads failed %llu, closure "
      "reads failed %llu) walks/kept frame=%.2f visits/walk=%.1f | groups=%llu pairs=%llu same-frustum=%llu "
      "skipped=%llu subset=%llu exact=%llu (items A only %llu, filter only %llu) | visits/f in exact pairs=%.1f of "
      "%.1f in pairs",
      sec, k.block, k.quadtreeEvery, (unsigned long long)frames, walks / f, visits / f, acc / f,
      g_tscHz > 0 ? ticks / g_tscHz * 1000.0 / f : 0.0, (unsigned long long)aborted, (unsigned long long)ps.frames,
      (unsigned long long)kept, (unsigned long long)dropped, (unsigned long long)pf, (unsigned long long)sf,
      ps.frames ? double(ps.walks) / ps.frames : 0.0, ps.walks ? double(ps.visits) / ps.walks : 0.0,
      (unsigned long long)ps.groups, (unsigned long long)ps.pairs, (unsigned long long)ps.samePlanes,
      (unsigned long long)ps.skipped, (unsigned long long)ps.subset, (unsigned long long)ps.exact,
      (unsigned long long)ps.extraItems, (unsigned long long)ps.missingItems,
      ps.frames ? double(ps.visitsExact) / ps.frames : 0.0, ps.frames ? double(ps.visitsPairs) / ps.frames : 0.0);
  // The first kept frame of the window, walk by walk (to read the groups by eye).
  static int dumps = 0;
  if (!byFrame.empty() && dumps < 6) {
    ++dumps;
    const auto& v = byFrame.begin()->second;
    for (size_t i = 0; i < v.size() && i < 24; ++i) {
      const WalkRec& w = *v[i];
      Log("quadtree walk sample frame %llu #%zu: tid %u tree %p planes %d (fnv %016llx) visits %u accepted %u ms %.3f "
          "result %d | closure %s level %d cam (%.3f, %.3f, %.3f) d [%.3f, %.3f] flags %u/%u/%u",
          (unsigned long long)w.frame, i, w.tid, w.tree, w.nPlanes,
          (unsigned long long)(w.nPlanes > 0 ? Fnv(reinterpret_cast<const uint8_t*>(w.planes), sizeof(Plane) * w.nPlanes) : 0),
          w.visits, w.accepted, g_tscHz > 0 ? w.ticks / g_tscHz * 1000.0 : 0.0, w.result ? 1 : 0, w.sigOk ? "ok" : "unread",
          w.sig.level, w.sig.cam[0], w.sig.cam[1], w.sig.cam[2], w.sig.dmin, w.sig.dmax, w.sig.f0, w.sig.f20, w.sig.f28);
    }
  }
}

void TickOracle(const Keys& k, bool due, double sec, int block) {
  const bool on = k.emptyOracle || SkipOn(k);  // EmptySkip needs the CPU inputs, the proofs and the verify of the oracle
  if (on) {
    sfast::g_obsOnSet = &eolive::ObsOnSet;
    sfast::g_obsDispatch = &eolive::ObsDispatch;
    sfast::g_obsLive = true;
    asubg::g_obsWants = &eolive::ObsWants;
    asubg::g_obsSetter = &eolive::ObsSetter;
    asubg::g_obsUpload = &eolive::ObsUpload;
    eolive::FastStart();
    eolive::ItemsInstall();  // E9: per-item cost (once; logged)
  } else if (sfast::g_obsLive.load()) {
    asubg::g_obsUpload = nullptr;
    eolive::g_upWithdrawReq = true;  // the render thread takes the upload capture out at its next FrameStep
    eolive::FastStop();
    eolive::ItemsUninstall();
    asubg::WithdrawTp();
    sfast::g_obsLive = false;
    sfast::g_obsDispatch = nullptr;
    sfast::g_obsOnSet = nullptr;
    asubg::g_obsWants = nullptr;
    asubg::g_obsSetter = nullptr;
  }
  eolive::fastp::g_tscHz = g_tscHz;
  {  // E8: a new EmptyOracleDump value (re)starts the dump into <payload folder>\empty_oracle_dump\<time>
    static int lastDump = 0;
    if (k.emptyOracleDump != lastDump) {
      lastDump = k.emptyOracleDump;
      if (lastDump > 0) eolive::DumpRequest(lastDump, g_dir + L"empty_oracle_dump\\");
    }
  }
  eolive::g_every = (std::max)(1, k.emptyOracleEvery);
  eolive::g_on = on;
  eskiplive::Tick(SkipOn(k), Skip2On(k), due);
  eolive::WorkerRun(g_tscHz);
  if (due && (on || eolive::c_caps.exchange(0))) {  // several log lines (each under the log's 2048-character cut)
    const std::string all = eolive::Line(sec, block, kPassName);
    for (size_t a = 0; a < all.size();) {
      const size_t e = all.find('\n', a);
      Log("%s", all.substr(a, e == std::string::npos ? std::string::npos : e - a).c_str());
      if (e == std::string::npos) break;
      a = e + 1;
    }
  }
  if (due) eolive::LogTrace();
}

void TickEmpty(const Keys& k, bool due, double sec, int block) {
  using namespace indempty;
  g_every = (std::max)(0, k.emptyEvery);
  g_on = k.emptyIndirect;
  TickOracle(k, due, sec, block);
  if (!due) return;
  uint64_t draws[kPassN], passes[kPassN];
  for (int i = 0; i < kPassN; ++i) draws[i] = c_draws[i].exchange(0), passes[i] = c_passes[i].exchange(0);
  const uint64_t frames = c_frames.exchange(0), armed = c_armed.exchange(0), refused = c_refused.exchange(0),
                 lost = c_lost.exchange(0), overflow = c_overflow.exchange(0);
  Agg a;
  {
    std::lock_guard<std::mutex> lock(g_aggMu);
    a = std::move(g_agg);
    g_agg = Agg{};
  }
  if (!k.emptyIndirect && !frames && !a.sampled) return;
  Log("%s", Line(sec, block, k.emptyEvery, frames, draws, passes, armed, refused, lost, overflow, a, g_tscHz).c_str());
  if (a.sampled) Log("%s", TopVs(a, 8).c_str());
}

void TickTerrain(const Keys& k, bool due, double sec, uint64_t frames, bool windowStart) {
  if (k.terrainRt && terrlive::g_state.load() == 0) {
    if (GetModuleHandleW(L"edterrainGraphics41.dll")) {
      const bool ok = terrcount::Install();
      terrlive::g_state = ok ? 1 : -1;
      Log("terrain rt: %s", ok ? "TerrainRenderable::render hook in" : "not available (see the line above)");
    }
  }
  const bool on = k.terrainRt && terrlive::g_state.load() == 1;
  if (windowStart || (on && !terrcount::g_liveOn.load())) {
    std::lock_guard<std::mutex> lock(terrcount::g_mutex);
    terrcount::g_live.clear();
  }
  terrcount::g_liveOn = on;
  if (on) terrcount::g_on = true;
  if (!due) return;
  std::map<std::pair<int, int>, terrcount::LiveStat> m;
  {
    std::lock_guard<std::mutex> lock(terrcount::g_mutex);
    m.swap(terrcount::g_live);
    terrcount::g_stats.clear();
  }
  if (!on && m.empty()) return;
  Log("%s", terrlive::Lines(m, double(frames), g_tscHz, sec, k.block).c_str());
}

void Tick(const Keys& k) {
  static ULONGLONG t0 = 0;
  static int lastBlock = 0;
  static uint64_t f0 = 0;
  static bool wasTerrain = false;
  const ULONGLONG now = GetTickCount64();
  const uint64_t frame = g_quadFrame.load();
  g_block = k.block;
  bool windowStart = false;
  if (!t0 || k.block != lastBlock) {
    // a new window: the counters of the old one are dropped (a line never mixes two blocks)
    windowStart = t0 != 0;
    t0 = now, f0 = frame, lastBlock = k.block;
    if (windowStart) {
      for (auto& c : indempty::c_draws) c = 0;
      for (auto& c : indempty::c_passes) c = 0;
      indempty::c_frames = indempty::c_armed = indempty::c_refused = indempty::c_lost = indempty::c_overflow = 0;
      {
        std::lock_guard<std::mutex> lock(indempty::g_aggMu);
        indempty::g_agg = indempty::Agg{};
      }
      qtwalk::c_walks = qtwalk::c_visits = qtwalk::c_accepted = qtwalk::c_ticks = qtwalk::c_aborted = 0;
      qtwalk::c_kept = qtwalk::c_dropped = 0;
      {
        std::lock_guard<std::mutex> lock(qtwalk::g_recMu);
        qtwalk::g_recs.clear();
      }
    }
  }
  const bool due = now - t0 >= static_cast<ULONGLONG>((std::max)(2, k.logSec)) * 1000;
  const double sec = (now - t0) / 1000.0;
  const uint64_t frames = frame - f0;
  cascache::LightDiagTick(k.lightDiag, k.logSec, k.block);
  TickEmpty(k, due, sec, k.block);
  TickTerrain(k, due, sec, frames, windowStart);
  if (wasTerrain && !k.terrainRt) terrcount::g_on = false;  // the live hook back to pass-through (the suite's Measure sets it itself)
  wasTerrain = k.terrainRt;
  TickQuadtree(k, due, sec, frames);
  if (due) t0 = now, f0 = frame;
}

void Shutdown() {
  qtwalk::Shutdown();
  indempty::g_on = false;
  eolive::g_on = false;
  sfast::g_obsLive = false;
  sfast::g_obsDispatch = nullptr;
  sfast::g_obsOnSet = nullptr;
  asubg::g_obsWants = nullptr;
  asubg::g_obsSetter = nullptr;
  asubg::g_obsUpload = nullptr;
  eolive::FastStop();
  eolive::ItemsUninstall();
  terrcount::g_liveOn = false;
}

}  // namespace rtm
