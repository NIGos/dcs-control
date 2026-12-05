// Instanced-draw census (research, geometry-2026-12-02 hotspots; [D3D] InstancedCensusSec, default 0 = nothing
// installed, nothing changed). Research build only (build_flags.h DCSQV_DEV_RESEARCH): the shipped payload reads the keys
// and logs once that they are not in this build. Measure only: DCS's draws, state and output are untouched.
//
// Question (artifacts\geometry-2026-12-02\hotspots\HOTSPOTS.md): which other draws of DCS have the SpeedTree billboard's
// pathology (K1P: a tiny vertex buffer read by millions of vertex fetches, all inside one or two 1 KB blocks = one or
// two L2 slices / memory partitions; fixed by a strided copy, vb_spread.h). The offline sources (gap / levers captures)
// cover the G-buffer only; this census covers every top-level pass of every frame for N seconds.
//
// For N seconds ([D3D] InstancedCensusSec; a new run starts at every change of [D3D] InstancedCensusRun while N > 0, or
// when N goes from 0 to non-zero), every Draw / DrawIndexed / DrawInstanced / DrawIndexedInstanced / DrawAuto /
// DrawIndexedInstancedIndirect / DrawInstancedIndirect on DCS's immediate context inside a top-level pass is described
// by its IA state and aggregated per class: pass label, draw kind, VS object, topology, IB size / format / offset, VB
// slots 0-3 (size, stride, offset). Per class: draws, instances and vertex invocations (direct calls: from the call;
// indirect calls: from the arguments, sampled about every kSampleEvery-th frame by a GPU copy of their first 8 bytes and
// a read-back without waiting), distinct slot-0 VBs, slot-0 usage, the VS's DXBC checksum when the creation record saw
// it (early_shaders.h; instancer shaders are created before the payload: "early"), and the VS's buffer SRVs at its
// first draw (small structured buffers every instance reads).
//
// Fetch estimate per draw: instances x min(slot-0 vertex count, vertices or indices per instance) = vertex fetches of
// slot 0 (each instance fetches each vertex it uses at least once; the post-transform cache does not cross instances).
// A class is "tiny" when its slot-0 VB is <= kTinyBytes (4 KB): every fetch of the class lands in at most 4 + 1 one-KB
// blocks. The ranking (log lines "inst census: tiny #n ..." and the CSV) is by slot-0 fetches per frame.
//
// Limits: draws recorded into deferred command lists (ExecuteCommandList: our recorders, DCS's own) are not seen through
// the immediate context's table; per-instance VB slots cannot be told from per-vertex ones (the input layouts are created
// before the payload and are opaque): slots 1-3 are listed, not ranked. A slot whose table entry another hook of this
// payload holds is refused (counted; the census line says how many passes were partial).
//
// Hook: early_shaders.h's per-pass draw arm (all draw entries, re-armed at every draw and at the IA / SRV setters like the
// VB spread's re-arm points). One summary line plus the ranked rows in the log; the full table in
// inst_census_<run>.csv next to the log.
//
// Included once from main.cpp (main/features.inc) before early_shaders.h (uses Log).
#pragma once

#include <algorithm>

namespace icen {

// ===========================================================================
// Pure parts (every build; unit-tested)
// ===========================================================================
constexpr UINT kTinyBytes = 4096;
constexpr int kSlots = 4;  // VB slots described per draw
enum DrawKind : int { kKDraw, kKIdx, kKInst, kKIdxInst, kKAuto, kKIdxInd, kKInstInd, kKinds };
inline const char* KindName(int k) {
  static const char* const n[kKinds] = {"Draw", "DrawIndexed", "DrawInstanced", "DrawIndexedInstanced", "DrawAuto",
                                        "DrawIndexedInstancedIndirect", "DrawInstancedIndirect"};
  return k >= 0 && k < kKinds ? n[k] : "?";
}
inline bool Indirect(int k) { return k == kKIdxInd || k == kKInstInd; }
inline bool Indexed(int k) { return k == kKIdx || k == kKIdxInst || k == kKIdxInd; }

// The class key (no buffer pointers: meshes of one class share it; the distinct slot-0 VBs are counted apart).
struct Key {
  int pass = -1;  // interned pass label
  int kind = 0;
  const void* vs = nullptr;
  int topo = 0;
  UINT ibBytes = 0, ibOff = 0;
  int ibFmt = 0;
  UINT vbBytes[kSlots] = {}, vbStride[kSlots] = {}, vbOff[kSlots] = {};
  bool operator==(const Key& o) const { return memcmp(this, &o, sizeof(Key)) == 0; }
};
struct KeyHash {
  size_t operator()(const Key& k) const {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&k);
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < sizeof(Key); ++i) h = (h ^ p[i]) * 1099511628211ull;
    return static_cast<size_t>(h);
  }
};
// The slot-0 vertex count (0 when no VB or no stride).
inline UINT Vb0Verts(const Key& k) {
  return k.vbStride[0] && k.vbBytes[0] > k.vbOff[0] ? (k.vbBytes[0] - k.vbOff[0]) / k.vbStride[0] : 0;
}
// Vertex fetches of slot 0 for one draw: instances x min(slot-0 vertices, vertices or indices per instance).
inline uint64_t Fetches(const Key& k, uint64_t perInst, uint64_t inst) {
  const UINT v = Vb0Verts(k);
  if (!v) return 0;
  return inst * (std::min)(perInst, static_cast<uint64_t>(v));
}

struct Rec {
  Key key;
  uint64_t draws = 0;
  // direct calls
  uint64_t dDraws = 0, dInst = 0, dVerts = 0, dFetch = 0;
  // indirect calls: all of them, and the sampled ones with their arguments
  uint64_t iDraws = 0, sDraws = 0, sInst = 0, sVerts = 0, sFetch = 0, sMaxInst = 0;
  const void* ps = nullptr;
  int vb0Usage = -1;
  uint32_t ibUsage = 0;
  std::vector<const void*> vb0s;  // distinct slot-0 VBs (at most kMaxVb0)
  bool vb0More = false;
  std::string vsHash;  // DXBC checksum or "early"
  std::string vsSrv;   // the VS's buffer SRVs at the first draw
};
constexpr size_t kMaxVb0 = 64;

// Per-frame figures of a class (the worker's ranking; frames = frames of the census).
struct Row {
  const Rec* r = nullptr;
  double drawsPf = 0, instPf = 0, vertsPf = 0, fetchPf = 0, fetchBytesPf = 0;
  bool estimated = false;  // indirect calls without a sampled argument: instances and fetches unknown (0)
  bool tiny = false;
};
inline Row MakeRow(const Rec& r, uint64_t frames) {
  Row w;
  w.r = &r;
  const double f = frames ? double(frames) : 1.0;
  w.drawsPf = double(r.draws) / f;
  double inst = double(r.dInst), verts = double(r.dVerts), fetch = double(r.dFetch);
  if (r.iDraws) {
    if (r.sDraws) {
      const double scale = double(r.iDraws) / double(r.sDraws);
      inst += double(r.sInst) * scale, verts += double(r.sVerts) * scale, fetch += double(r.sFetch) * scale;
    } else {
      w.estimated = true;
    }
  }
  w.instPf = inst / f, w.vertsPf = verts / f, w.fetchPf = fetch / f;
  w.fetchBytesPf = w.fetchPf * double(r.key.vbStride[0]);
  w.tiny = r.key.vbBytes[0] && r.key.vbBytes[0] <= kTinyBytes && r.key.vbStride[0];
  return w;
}
// Ranked by slot-0 fetches per frame (ties: vertices per frame).
inline std::vector<Row> Rank(const std::vector<Rec>& recs, uint64_t frames, bool tinyOnly) {
  std::vector<Row> v;
  for (const Rec& r : recs) {
    Row w = MakeRow(r, frames);
    if (!tinyOnly || w.tiny) v.push_back(w);
  }
  std::sort(v.begin(), v.end(), [](const Row& a, const Row& b) {
    return a.fetchPf != b.fetchPf ? a.fetchPf > b.fetchPf : a.vertsPf > b.vertsPf;
  });
  return v;
}
inline std::string VbText(const Key& k) {
  std::string s;
  char b[64];
  for (int i = 0; i < kSlots; ++i) {
    if (!k.vbBytes[i]) continue;
    snprintf(b, sizeof(b), "%s%d:%u/s%u/o%u", s.empty() ? "" : " ", i, k.vbBytes[i], k.vbStride[i], k.vbOff[i]);
    s += b;
  }
  return s.empty() ? "none" : s;
}
// One ranked row of the log (the summary script reads these words).
inline std::string RowLine(const char* list, int n, const Row& w, const std::vector<std::string>& passes) {
  const Rec& r = *w.r;
  const Key& k = r.key;
  char b[900];
  snprintf(b, sizeof(b),
           "inst census: %s #%d pass=%s kind=%s draws/f=%.1f inst/f=%.0f verts/f=%.0f fetch0/f=%.0f fetch0_MB/f=%.2f%s | "
           "vb=%s vb0_verts=%u distinct_vb0=%zu%s vb0_usage=%d | ib=%u fmt %d off %u | topo=%d | vs=%p %s | vs_srv=%s | "
           "indirect=%llu sampled=%llu max_inst=%llu",
           list, n, k.pass >= 0 && k.pass < static_cast<int>(passes.size()) ? passes[k.pass].c_str() : "?", KindName(k.kind),
           w.drawsPf, w.instPf, w.vertsPf, w.fetchPf, w.fetchBytesPf / 1e6, w.estimated ? " (indirect not sampled)" : "",
           VbText(k).c_str(), Vb0Verts(k), r.vb0s.size(), r.vb0More ? "+" : "", r.vb0Usage, k.ibBytes, k.ibFmt, k.ibOff,
           k.topo, k.vs, r.vsHash.c_str(), r.vsSrv.empty() ? "-" : r.vsSrv.c_str(),
           static_cast<unsigned long long>(r.iDraws), static_cast<unsigned long long>(r.sDraws),
           static_cast<unsigned long long>(r.sMaxInst));
  return b;
}

#if DCSQV_DEV_RESEARCH
constexpr bool kBuilt = true;
// ===========================================================================
// D3D part (research build)
// ===========================================================================
using Ctx = ID3D11DeviceContext;

// --- state (worker writes requests, render thread runs the census) ---
// 0 idle, 1 requested (starts at the next frame), 2 recording, 3 draining (argument read-backs), 4 done (worker writes)
std::atomic<int> g_state{0};
std::atomic<int> g_reqSec{0};
std::atomic<int> g_runId{0};
std::atomic<bool> g_stopReq{false};   // the worker (Shutdown, key 0) or a test: stop now
std::atomic<bool> g_disabled{false};  // latched off (a fault in the hooks)
int g_sampleEvery = 30;               // frames between argument samples (render thread; tests set 1)

// --- render-thread data (the worker reads it only in state 4) ---
std::vector<Rec> g_recs;
std::unordered_map<Key, size_t, KeyHash> g_idx;
std::vector<std::string> g_passNames;
std::unordered_map<std::string, int> g_passIds;
constexpr size_t kMaxRecs = 20000;
uint64_t g_frames = 0, g_passes = 0, g_passesArmed = 0, g_passesRefused = 0, g_capped = 0, g_drawsSeen = 0;
uint64_t g_samples = 0, g_samplesDropped = 0, g_sampleFull = 0, g_argsRead = 0;
uint64_t g_kindDraws[kKinds] = {};
ULONGLONG g_t0 = 0, g_t1 = 0;
uint64_t g_lastFrame = ~0ull;
int g_curPass = -1;
bool g_inPass = false;  // the current top-level pass is recorded and armed
bool g_sampling = false;
uint64_t g_frameInCensus = 0;
// indirect arguments of the call in flight (early_shaders.h E_DrawIdxInd / E_DrawInstInd set them before Pre)
ID3D11Buffer* g_args = nullptr;
UINT g_argsOff = 0;
// argument samples: a DEFAULT pool of 8-byte slots (the first two uints of each call's arguments) and a staging ring
constexpr UINT kPoolSlots = 32768;
struct Pending {
  ID3D11Buffer* st = nullptr;
  std::vector<uint32_t> rec;  // pool slot -> class
  bool busy = false;
  int tries = 0;
};
ID3D11Buffer* g_pool = nullptr;
Pending g_ring[4];
std::vector<uint32_t> g_slotRec;  // this frame's pool slots -> class
std::atomic<int> g_cfgSec{0}, g_cfgRun{0};

void ResetTable() {
  g_recs.clear();
  g_idx.clear();
  g_passNames.clear();
  g_passIds.clear();
  g_frames = g_passes = g_passesArmed = g_passesRefused = g_capped = g_drawsSeen = 0;
  g_samples = g_samplesDropped = g_sampleFull = g_argsRead = 0;
  for (uint64_t& k : g_kindDraws) k = 0;
  g_slotRec.clear();
  g_frameInCensus = 0;
}
void ReleaseGpu() {
  if (g_pool) g_pool->Release(), g_pool = nullptr;
  for (Pending& p : g_ring) {
    if (p.st) p.st->Release(), p.st = nullptr;
    p.rec.clear();
    p.busy = false;
  }
}
// Reads back finished samples without waiting (render thread). Returns how many are still in flight.
int PollSamples(Ctx* c) {
  int busy = 0;
  for (Pending& p : g_ring) {
    if (!p.busy) continue;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(p.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING && ++p.tries < 600) {
      ++busy;
      continue;
    }
    if (SUCCEEDED(hr)) {
      const uint32_t* a = static_cast<const uint32_t*>(m.pData);
      for (size_t i = 0; i < p.rec.size(); ++i) {
        if (p.rec[i] >= g_recs.size()) continue;
        Rec& r = g_recs[p.rec[i]];
        const uint64_t perInst = a[2 * i], inst = a[2 * i + 1];
        ++r.sDraws;
        r.sInst += inst;
        r.sVerts += perInst * inst;
        r.sFetch += Fetches(r.key, perInst, inst);
        r.sMaxInst = (std::max)(r.sMaxInst, inst);
        ++g_argsRead;
      }
      c->Unmap(p.st, 0);
    } else {
      ++g_samplesDropped;
    }
    p.rec.clear();
    p.busy = false;
    p.tries = 0;
  }
  return busy;
}
// The sampled frame's pool goes to a free staging buffer (render thread, at a frame change).
void FlushSamples(Ctx* c, ID3D11Device* d) {
  if (g_slotRec.empty() || !g_pool) return;
  Pending* p = nullptr;
  for (Pending& q : g_ring)
    if (!q.busy) {
      p = &q;
      break;
    }
  if (!p) {
    ++g_samplesDropped;
    g_slotRec.clear();
    return;
  }
  if (!p->st) {
    D3D11_BUFFER_DESC bd{kPoolSlots * 8, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    if (FAILED(d->CreateBuffer(&bd, nullptr, &p->st))) {
      p->st = nullptr;
      ++g_samplesDropped;
      g_slotRec.clear();
      return;
    }
  }
  const D3D11_BOX box{0, 0, 0, static_cast<UINT>(g_slotRec.size() * 8), 1, 1};
  c->CopySubresourceRegion(p->st, 0, 0, 0, 0, g_pool, 0, &box);
  p->rec.swap(g_slotRec);
  g_slotRec.clear();
  p->busy = true;
  p->tries = 0;
  ++g_samples;
}

// Every top-level pass begin while nothing of ours is armed (early_shaders.h OnBoundaryBody): start, frame bookkeeping,
// argument samples, stop and drain.
void FrameStep(Ctx* c, ID3D11Device* d, uint64_t frame) {
  int st = g_state.load(std::memory_order_acquire);
  if (st == 0 || st == 4) return;
  if (st == 1) {
    ResetTable();
    g_t0 = GetTickCount64();
    g_lastFrame = frame;
    g_stopReq = false;
    if (!g_pool && d) {
      D3D11_BUFFER_DESC bd{kPoolSlots * 8, D3D11_USAGE_DEFAULT, 0, 0, 0, 0};
      if (FAILED(d->CreateBuffer(&bd, nullptr, &g_pool))) g_pool = nullptr;
    }
    g_sampling = g_pool != nullptr;
    g_state.store(2, std::memory_order_release);
    return;
  }
  if (frame != g_lastFrame) {
    g_lastFrame = frame;
    if (st == 2) {
      ++g_frames;
      ++g_frameInCensus;
      FlushSamples(c, d);
      g_sampling = g_pool && (g_frameInCensus % static_cast<uint64_t>((std::max)(1, g_sampleEvery))) == 0;
      const int sec = g_reqSec.load(std::memory_order_relaxed);
      if (g_stopReq.load(std::memory_order_relaxed) || GetTickCount64() - g_t0 >= static_cast<ULONGLONG>(sec) * 1000) {
        g_t1 = GetTickCount64();
        g_sampling = false;
        g_inPass = false;
        g_state.store(3, std::memory_order_release);
        st = 3;
      }
    }
  }
  const int busy = PollSamples(c);
  if (st == 3 && (busy == 0 || GetTickCount64() - g_t1 > 3000)) {
    for (Pending& p : g_ring) p.busy = false, p.rec.clear();
    g_state.store(4, std::memory_order_release);
  }
}
// A top-level pass begins (after FrameStep): recorded while the census runs.
bool PassBegin(const char* label) {
  g_inPass = false;
  if (g_disabled.load(std::memory_order_relaxed) || g_state.load(std::memory_order_relaxed) != 2) return false;
  const std::string l = label ? label : "?";
  auto it = g_passIds.find(l);
  if (it == g_passIds.end()) {
    it = g_passIds.emplace(l, static_cast<int>(g_passNames.size())).first;
    g_passNames.push_back(l);
  }
  g_curPass = it->second;
  ++g_passes;
  return true;
}
void PassArmed(bool wanted, bool armed) {
  if (!wanted) return;
  g_inPass = armed;
  ++(armed ? g_passesArmed : g_passesRefused);
}
void PassEnd() { g_inPass = false; }

std::string SrvText(Ctx* c) {
  ID3D11ShaderResourceView* v[16] = {};
  c->VSGetShaderResources(0, 16, v);
  std::string s;
  for (int i = 0; i < 16; ++i) {
    if (!v[i]) continue;
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
    v[i]->GetDesc(&vd);
    ID3D11Resource* r = nullptr;
    v[i]->GetResource(&r);
    if (r) {
      D3D11_RESOURCE_DIMENSION rd;
      r->GetType(&rd);
      if (rd == D3D11_RESOURCE_DIMENSION_BUFFER) {
        D3D11_BUFFER_DESC b{};
        static_cast<ID3D11Buffer*>(r)->GetDesc(&b);
        const UINT first = vd.ViewDimension == D3D11_SRV_DIMENSION_BUFFEREX ? vd.BufferEx.FirstElement : vd.Buffer.FirstElement;
        const UINT n = vd.ViewDimension == D3D11_SRV_DIMENSION_BUFFEREX ? vd.BufferEx.NumElements : vd.Buffer.NumElements;
        char t[96];
        snprintf(t, sizeof(t), "%st%d:%uB/s%u/e%u+%u/u%d", s.empty() ? "" : " ", i, b.ByteWidth, b.StructureByteStride,
                 first, n, static_cast<int>(b.Usage));
        s += t;
      }
      r->Release();
    }
    v[i]->Release();
  }
  return s;
}
std::string (*g_vsHashOf)(const void* vs) = nullptr;  // early_shaders.h: the creation record's checksum, or "early"

// Before one of DCS's draws inside a recorded pass (early_shaders.h PreBody, render thread, under its SEH frame).
void OnDraw(Ctx* c, ID3D11Device* d, int kind, UINT count, UINT inst) {
  if (!g_inPass || kind < 0 || kind >= kKinds) return;
  Key k;
  k.pass = g_curPass;
  k.kind = kind;
  ID3D11VertexShader* vs = nullptr;
  c->VSGetShader(&vs, nullptr, nullptr);
  k.vs = vs;
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  c->IAGetPrimitiveTopology(&topo);
  k.topo = static_cast<int>(topo);
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  UINT ibOff = 0;
  uint32_t ibUsage = 0;
  if (Indexed(kind)) {
    c->IAGetIndexBuffer(&ib, &fmt, &ibOff);
    if (ib) {
      D3D11_BUFFER_DESC bd{};
      ib->GetDesc(&bd);
      k.ibBytes = bd.ByteWidth, k.ibOff = ibOff, k.ibFmt = static_cast<int>(fmt);
      ibUsage = static_cast<uint32_t>(bd.Usage);
      ib->Release();
    }
  }
  ID3D11Buffer* vb[kSlots] = {};
  UINT st[kSlots] = {}, off[kSlots] = {};
  c->IAGetVertexBuffers(0, kSlots, vb, st, off);
  int usage0 = -1;
  for (int i = 0; i < kSlots; ++i) {
    if (!vb[i]) continue;
    D3D11_BUFFER_DESC bd{};
    vb[i]->GetDesc(&bd);
    k.vbBytes[i] = bd.ByteWidth, k.vbStride[i] = st[i], k.vbOff[i] = off[i];
    if (i == 0) usage0 = static_cast<int>(bd.Usage);
  }
  auto it = g_idx.find(k);
  Rec* r = nullptr;
  if (it == g_idx.end()) {
    if (g_recs.size() < kMaxRecs) {
      g_idx.emplace(k, g_recs.size());
      g_recs.emplace_back();
      r = &g_recs.back();
      r->key = k;
      ID3D11PixelShader* ps = nullptr;
      c->PSGetShader(&ps, nullptr, nullptr);
      r->ps = ps;
      if (ps) ps->Release();
      r->vb0Usage = usage0;
      r->ibUsage = ibUsage;
      r->vsSrv = SrvText(c);
      r->vsHash = g_vsHashOf ? g_vsHashOf(vs) : "?";
    } else {
      ++g_capped;
    }
  } else {
    r = &g_recs[it->second];
  }
  if (r) {
    ++r->draws;
    ++g_drawsSeen;
    ++g_kindDraws[kind];
    if (vb[0] && !r->vb0More) {
      if (std::find(r->vb0s.begin(), r->vb0s.end(), vb[0]) == r->vb0s.end()) {
        if (r->vb0s.size() < kMaxVb0) r->vb0s.push_back(vb[0]);
        else r->vb0More = true;
      }
    }
    if (Indirect(kind)) {
      ++r->iDraws;
      if (g_sampling && g_args && g_slotRec.size() < kPoolSlots) {
        const D3D11_BOX box{g_argsOff, 0, 0, g_argsOff + 8, 1, 1};
        c->CopySubresourceRegion(g_pool, 0, static_cast<UINT>(g_slotRec.size() * 8), 0, 0, g_args, 0, &box);
        g_slotRec.push_back(static_cast<uint32_t>(r - g_recs.data()));
      } else if (g_sampling && g_args) {
        ++g_sampleFull;
      }
    } else {
      ++r->dDraws;
      r->dInst += inst;
      r->dVerts += uint64_t(count) * inst;
      r->dFetch += Fetches(k, count, inst);
    }
  }
  for (ID3D11Buffer* b : vb)
    if (b) b->Release();
  if (vs) vs->Release();
  (void)d;
}

// --- worker ---
struct WorkerState {
  int sec = 0, run = 0;
  bool configured = false;
};
WorkerState g_w;
std::wstring g_dir;

// Writes the CSV and the log lines of a finished census (worker, state 4), then frees the table.
void Report(int run) {
  const double sec = (g_t1 > g_t0 ? g_t1 - g_t0 : 0) / 1000.0;
  Log("inst census %d: %.1f s, %llu frames, %llu top-level passes (%llu armed, %llu refused an arm), %llu draws seen "
      "(%.1f/f: Draw %llu, DrawIndexed %llu, DrawInstanced %llu, DrawIndexedInstanced %llu, DrawAuto %llu, "
      "DrawIndexedInstancedIndirect %llu, DrawInstancedIndirect %llu), %zu classes (capped %llu), %zu pass labels; "
      "argument samples %llu (dropped %llu, pool full %llu, arguments read %llu)",
      run, sec, static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(g_passes),
      static_cast<unsigned long long>(g_passesArmed), static_cast<unsigned long long>(g_passesRefused),
      static_cast<unsigned long long>(g_drawsSeen), g_frames ? double(g_drawsSeen) / double(g_frames) : 0.0,
      static_cast<unsigned long long>(g_kindDraws[0]), static_cast<unsigned long long>(g_kindDraws[1]),
      static_cast<unsigned long long>(g_kindDraws[2]), static_cast<unsigned long long>(g_kindDraws[3]),
      static_cast<unsigned long long>(g_kindDraws[4]), static_cast<unsigned long long>(g_kindDraws[5]),
      static_cast<unsigned long long>(g_kindDraws[6]), g_recs.size(), static_cast<unsigned long long>(g_capped),
      g_passNames.size(), static_cast<unsigned long long>(g_samples), static_cast<unsigned long long>(g_samplesDropped),
      static_cast<unsigned long long>(g_sampleFull), static_cast<unsigned long long>(g_argsRead));
  const std::vector<Row> tiny = Rank(g_recs, g_frames, true);
  const std::vector<Row> all = Rank(g_recs, g_frames, false);
  for (size_t i = 0; i < tiny.size() && i < 40; ++i) Log("%s", RowLine("tiny", static_cast<int>(i + 1), tiny[i], g_passNames).c_str());
  for (size_t i = 0; i < all.size() && i < 25; ++i) Log("%s", RowLine("all", static_cast<int>(i + 1), all[i], g_passNames).c_str());
  wchar_t name[64];
  swprintf_s(name, L"inst_census_%d.csv", run);
  const std::wstring path = g_dir + name;
  FILE* f = nullptr;
  if (_wfopen_s(&f, path.c_str(), L"w") == 0 && f) {
    fprintf(f, "pass,kind,draws_pf,inst_pf,verts_pf,fetch0_pf,fetch0_bytes_pf,tiny,indirect_not_sampled,vb,vb0_verts,"
               "distinct_vb0,vb0_usage,ib_bytes,ib_fmt,ib_off,topo,vs,vs_hash,ps,vs_srv,draws,indirect,sampled,max_inst\n");
    for (const Row& w : all) {
      const Rec& r = *w.r;
      const Key& k = r.key;
      fprintf(f, "\"%s\",%s,%.2f,%.1f,%.1f,%.1f,%.1f,%d,%d,\"%s\",%u,%zu%s,%d,%u,%d,%u,%d,%p,%s,%p,\"%s\",%llu,%llu,%llu,%llu\n",
              k.pass >= 0 && k.pass < static_cast<int>(g_passNames.size()) ? g_passNames[k.pass].c_str() : "?",
              KindName(k.kind), w.drawsPf, w.instPf, w.vertsPf, w.fetchPf, w.fetchBytesPf, w.tiny ? 1 : 0,
              w.estimated ? 1 : 0, VbText(k).c_str(), Vb0Verts(k), r.vb0s.size(), r.vb0More ? "+" : "", r.vb0Usage,
              k.ibBytes, k.ibFmt, k.ibOff, k.topo, k.vs, r.vsHash.c_str(), r.ps, r.vsSrv.c_str(),
              static_cast<unsigned long long>(r.draws), static_cast<unsigned long long>(r.iDraws),
              static_cast<unsigned long long>(r.sDraws), static_cast<unsigned long long>(r.sMaxInst));
    }
    fclose(f);
    Log("inst census %d: %zu classes written to %ls", run, all.size(), path.c_str());
  } else {
    Log("inst census %d: %ls not written", run, path.c_str());
  }
  ResetTable();
}

// Every second from the worker (early_shaders.h Tick). sec: [D3D] InstancedCensusSec (0 under the kill switch);
// run: [D3D] InstancedCensusRun. A finished census is reported first; a new (sec, run) with sec > 0 requests the next.
void Configure(int sec, int run, const std::wstring& dir) {
  g_dir = dir;
  if (g_state.load() == 4) {
    Report(g_runId.load());
    g_state = 0;
  }
  sec = (std::max)(0, (std::min)(3600, sec));
  if (g_disabled.load()) sec = 0;
  if (sec == 0) {
    int one = 1;
    if (!g_state.compare_exchange_strong(one, 0) && g_state.load() == 2) g_stopReq = true;  // ends early, reported
    g_w.configured = true, g_w.sec = 0, g_w.run = run;
    return;
  }
  const bool start = !g_w.configured || g_w.sec == 0 || run != g_w.run;
  if (!start) {
    g_w.sec = sec;  // a new length for the same run applies to the next one
    return;
  }
  if (g_state.load() != 0) return;  // one still running or being written: asked again at the next tick
  g_w.configured = true, g_w.sec = sec, g_w.run = run;
  g_reqSec = sec;
  g_runId = run;
  g_stopReq = false;
  g_state = 1;
  Log("inst census %d: armed for %d s (next frame; every top-level pass's draws described and aggregated)", run, sec);
}
inline bool Wanted() { return !g_disabled.load(std::memory_order_relaxed) && g_state.load(std::memory_order_relaxed) != 0; }
// Shutdown (worker, after early_shaders.h took its hooks and callback out).
void ReleaseAll() {
  ReleaseGpu();
  g_slotRec.clear();
  ResetTable();
  g_state = 0;
  g_inPass = false;
}
#else
// Shipped build: the keys are read (config_load.inc) and a set one is logged once; nothing is installed.
constexpr bool kBuilt = false;
inline bool Wanted() { return false; }
std::atomic<bool> g_notBuiltLogged{false};
inline void Configure(int sec, int, const std::wstring&) {
  if (sec && !g_notBuiltLogged.exchange(true))
    Log("inst census: not in this build ([D3D] InstancedCensusSec=%d ignored: research payload only, "
        "scripts\\build-dcsqvcull.ps1 -Research)",
        sec);
}
#endif  // DCSQV_DEV_RESEARCH

}  // namespace icen
