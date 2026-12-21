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
//   [RtMeasure] LightDiag=1        (B L1-A) cascade_cache.h's light-view diagnostic (LightDiagTick there).
//   [RtMeasure] EmptyOracle=1      (B L2, step 1) empty_live.h: the read-only check of the conservative empty-bucket
//                                  proof (empty_oracle.h) against DCS's own counts, one culling chain every
//                                  EmptyOracleEvery-th frame (default 30); arms the same per-pass draw hook.
//   [RtMeasure] LogSec (default 10), Block (the runner's block tag, printed in every line; a change starts a window).
//
// Included once from main.cpp (main/features.inc) before vb_spread.h (uses terrcount, Log, g_quadFrame).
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
// EmptyOracle arms the same hook, but not while EmptyItemsSkip measures: its part of every draw would be a cost that goes with the items left out.
inline bool On() { return g_on.load(std::memory_order_relaxed) || (eolive::On() && !eiskip::g_quiet.load(std::memory_order_relaxed)); }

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
// Worker tick (every second): the keys applied, one line per item every LogSec
// ===========================================================================
struct Keys {
  bool lightDiag = false, emptyIndirect = false, terrainRt = false, emptyOracle = false;
  int emptyOracleEvery = 30, emptyEvery = 8, logSec = 10, block = 0;
  int emptyOracleDump = 0;  // [RtMeasure] EmptyOracleDump (levers audit E8)
  std::wstring emptyItemsCountDir;
  int emptyItemsCount = 0;  // [RtMeasure] EmptyItemsCount (empty_count.h), with EmptyOracle=1
  bool emptySkip = false;   // [RtMeasure] EmptySkip (empty_skip_live.h): runs the oracle's capture too
  bool emptySkip2 = false;  // [RtMeasure] EmptySkip2 (v2; takes v1's place when both are set)
  // [D3D] EmptyItemSkip (empty_item_lever.h): the oracle's hooks and captures serve the lever. Its own lines only; the oracle says nothing,
  // records into memory only while the lever asks (eiskip::g_quiet false), and leaves MetaMaterial_Instancer2's slot to terrain_slots.h.
  bool lever = false;
  // Audit 2026-12-08 I3: the engine kill switch (g_engineOff) or a running benchmark. EmptySkip / EmptySkip2 change what
  // DCS draws (an engine part, parts.inc), so either holds them off whatever their keys say; the oracle (measure only)
  // keeps its own key.
  bool engineOff = false;
};
// The skip's keys as applied: on only with the kill switch off and no benchmark running.
inline bool SkipOn(const Keys& k) { return (k.emptySkip || k.emptySkip2) && !k.engineOff; }
inline bool Skip2On(const Keys& k) { return k.emptySkip2 && !k.engineOff; }

void TickOracle(const Keys& k, bool due, double sec, int block) {
  const bool on = k.emptyOracle || SkipOn(k) || k.lever;  // EmptySkip needs the CPU inputs, the proofs and the verify of the oracle
  const bool talk = k.emptyOracle || SkipOn(k);           // the lever has its own lines
  if (on) {
    sfast::g_obsOnSet = &eolive::ObsOnSet;
    sfast::g_obsDispatch = &eolive::ObsDispatch;
    sfast::g_obsLive = true;
    asubg::g_obsWants = &eolive::ObsWants;
    asubg::g_obsSetter = &eolive::ObsSetter;
    asubg::g_obsUpload = &eolive::ObsUpload;
    eolive::FastStart();
    if (eiskip::g_quiet.load() || eiskip::g_itemsFree.load()) eolive::ItemsUninstall();  // the slot goes to terrain_slots.h for EmptyItemsSkip and the lever
    else eolive::ItemsInstall();  // E9: per-item cost (once; logged)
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
  eolive::g_every = k.lever && !k.emptyOracle ? 1 : (std::max)(1, k.emptyOracleEvery);  // the lever's recordings: one chain a frame, while it asks
  if (!eolive::g_leverCount.load())  // the lever's recordings are its own (empty_count.h LeverRecord)
    eolive::CountKey(k.emptyOracle ? k.emptyItemsCount : 0, k.emptyItemsCountDir.empty() ? g_dir + L"empty_items_count\\" : k.emptyItemsCountDir + L"\\");
  eolive::g_on = on;
  eiguard::Tick();
  if (!k.emptyOracle && !k.lever && eiguard::g_in.load() && !eiskip::g_quiet.load()) eiguard::Uninstall(200);  // else the next tick
  eskiplive::Tick(SkipOn(k), Skip2On(k), due);
  eolive::WorkerRun(g_tscHz);
  if (due && (talk || (!k.lever && eolive::c_caps.exchange(0)))) {  // several log lines (each under the log's 2048-character cut)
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
  if (due) t0 = now, f0 = frame;
}

void Shutdown() {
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
  if (eiguard::g_in.load()) eiguard::Uninstall(2000);
  terrcount::g_liveOn = false;
}

}  // namespace rtm
