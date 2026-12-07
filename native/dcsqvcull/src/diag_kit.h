// Field instruments after the Fable audit (2026-12-07, REPORT.md §4: G3 black box, G8b frame marks). Measure only:
// nothing DCS draws or does changes. With every [Diag] key at 0 nothing here is installed; pass_timing.h's hook then
// pays one relaxed load per pass (g_diagBoundary).
//
// dpass   the pass classifier and the render thread's pass stack, fed by pass_timing.h's g_diagBoundary (called first
//         at a pass start and last at its end, so the time of every other per-pass callback counts for the pass) and by
//         gpu_pass_timing.h's xrEndFrame wrapper hook (bucket "xr"). Buckets (Classify): G-buffer, cascades, flat
//         shadows, terrain (culling chains, height map, terrain shadow), forward (opaque models, lighting, SSAO / SSLR,
//         sky, sea, water, reflections), transparent, post (tone mapping, resolve, glare, overlays, HMD copies),
//         DLSS (DCS's DLSSPass, Cheeky's evaluation inside it), other, outside (render thread between passes: culling,
//         the frame-start terrain update, waits) and xr (DCS's xrEndFrame wrapper: Quad Views composition and the
//         runtime / OFXR submit). The innermost pass's bucket owns the time (exclusive).
//         Frames: a new frame at the first top-level pass after perfgov's main-collect counter moved (the frame-block
//         A/B's boundary, frame_ab.h).
// bbox    G3 black box ([Diag] BlackBox, BlackBoxSec, BlackBoxGpuEvery): per frame the render thread's TSC ticks per
//         bucket, the frame interval and the thread's own cycles; every BlackBoxGpuEvery-th frame one D3D11 timestamp
//         at each bucket change on DCS's immediate context (a disjoint query around the frame, read back without
//         waiting, ring of 4), giving GPU ms per bucket. One "blackbox:" line every BlackBoxSec seconds (format:
//         FormatLine; parser: tools\diag_report.py blackbox). The line ends with self_us: the render-thread time of this
//         instrument's own callbacks per frame, measured in place (the cost check for shipping it on).
//         GPU attribution (review 3): stamp i's bucket owns [t_i, t_i+1), so GPU idle time and bubbles between two
//         stamps (the GPU waiting for the CPU, a queue drain, a present) are charged to the bucket of the stamp BEFORE
//         the gap, silently: a bucket's GPU ms is "GPU time from its first command to the next bucket's", not its busy
//         time. The "blackbox: on" line and tools\diag_report.py say so.
//         d3d11 table toggles (review 3, finding confirmed): the read-back is GetData with DONOTFLUSH on DCS's
//         immediate context, and DONOTFLUSH does NOT keep d3d11 from toggling: on WARP the first GetData after
//         recorded work writes d3d11's "after flush" variants into 24 draw / copy / update / clear entries
//         (test/diag_test.h BoxToggle: GetData 24 entries, the Flush after it 0, the next clear 24 back). The poll
//         therefore copies the table first and, when a read-back changed it, puts it back the way d3d11 itself does at
//         DCS's next draw: one getter (re-validation) and one private 16-byte upload through the current entry
//         (as early_shaders.h Normalize / fixation_depth.h NormalizeTable). After that the table equals the copy
//         (counted). Why that is enough: the poll runs in the diag boundary callback, first at a top-level pass
//         start, before any arm of this payload is taken for the pass, and every arm normalizes before writing
//         entries; a hook a toggle overwrote is lost the same way at DCS's own toggle points (its Flush / Map /
//         GetData), which their owners already repair. gtog= counts polls that toggled the table, gtogleft= those
//         after which the table still differed from the copy (expected 0; live check).
//         DCS Control's diagnostic package already takes DcsQvCull.log, so a user's package carries the lines (G12).
// fmark   G8b ([Diag] FrameMarks: 1 ETW events, 2 also frame_marks_<time>.tsv next to the log): frame_marks_provider.h.
//
// Included once from main.cpp (main/features.inc, last) inside its anonymous namespace: uses perfgov, frameab,
// ptiming, gpt, perfmon, shadowinst, g_quadFrame, g_tscHz, g_dir, Log.
#pragma once

namespace diagkit {

// Single-producer single-consumer ring (render thread -> worker), static storage, never blocks the producer.
template <class T, size_t N>
struct Spsc {
  T buf[N];
  std::atomic<uint64_t> head{0}, tail{0}, dropped{0};
  bool Push(const T& v) {
    const uint64_t h = head.load(std::memory_order_relaxed);
    if (h - tail.load(std::memory_order_acquire) >= N) {
      dropped.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    buf[h % N] = v;
    head.store(h + 1, std::memory_order_release);
    return true;
  }
  bool Pop(T* v) {
    const uint64_t t = tail.load(std::memory_order_relaxed);
    if (t == head.load(std::memory_order_acquire)) return false;
    *v = buf[t % N];
    tail.store(t + 1, std::memory_order_release);
    return true;
  }
};

inline double Quant(std::vector<float> v, double q) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  size_t k = static_cast<size_t>(q * static_cast<double>(v.size()));
  if (k >= v.size()) k = v.size() - 1;
  return v[k];
}

// Frame cadence on a display refresh grid (pure): the share of frame intervals at k = 1..4 refresh periods (within
// 0.15 of a period: wider tolerances let 80 Hz claim a 90 Hz stream), the rest "off". The refresh is the common headset rate (gov.h kCapRates) with the most intervals on
// its grid; ties keep the earlier rate.
struct Cadence {
  int hz = 0;
  double pct[5] = {};  // [1..4] k periods, [0] off the grid
};
inline Cadence CadenceOf(const std::vector<float>& ms) {
  Cadence best;
  int bestOn = -1;
  for (int hz : perfgov::kCapRates) {
    int n[5] = {}, total = 0;
    for (float v : ms) {
      if (v <= 0) continue;
      ++total;
      const double slots = v * hz / 1000.0;
      const int k = static_cast<int>(slots + 0.5);
      if (k >= 1 && k <= 4 && std::fabs(slots - k) <= 0.15)
        ++n[k];
      else
        ++n[0];
    }
    const int on = total - n[0];
    if (total && on > bestOn) {
      bestOn = on;
      best.hz = hz;
      for (int k = 0; k < 5; ++k) best.pct[k] = 100.0 * n[k] / total;
    }
  }
  return best;
}

}  // namespace diagkit

namespace fct {  // contract_frame.h (included later): the frame contract's render-thread side
void OnFrame(uint64_t t, uint64_t fc);
void OnPass(void* pass, bool begin, int depth, uint64_t t);
}  // namespace fct

namespace dpass {

enum Bucket : int {
  kOutside, kGBuffer, kCascade, kFlat, kTerrain, kForward, kTransparent, kPost, kDlss, kOther, kXr, kBuckets
};
const char* const kNames[kBuckets] = {"outside", "gbuffer", "cascades", "flat",  "terrain", "forward",
                                      "transparent", "post", "dlss",     "other", "xr"};

inline bool Has(const char* s, const char* w) { return s && *s && strstr(s, w) != nullptr; }
// The bucket of a pass from its RTTI name and its inline pass name (either may be empty). Pure; offline tested on the
// pass kinds of the 2026-11-18 GPU map (artifacts\gpu-review\gap\runs\c_f1\precise\report.txt) and the forward
// pass names of fwd_rec_count.h.
inline int Classify(const char* rtti, const char* inl) {
  auto any = [&](const char* w) { return Has(rtti, w) || Has(inl, w); };
  if (any("DLSS")) return kDlss;
  if (any("Resolver") || any("ForHMD") || any("CopyToHMD")) return kPost;
  if (any("GBufferLighting")) return kForward;
  if (any("GBuffer") || (inl && strcmp(inl, "DepthPass") == 0)) return kGBuffer;
  if (any("CascadeShadow")) return kCascade;
  if (any("FlatShadow")) return kFlat;
  if (any("Transparent") || any("HotAir") || any("Decal")) return kTransparent;
  if (any("TerrainModule") || any("TerrainShadow") || any("HeightMap") || any("Generator")) return kTerrain;
  if (any("ToneMapping") || any("Glare") || any("Overlay") || any("AuxColor") || any("SSSPass") || any("Bloom") ||
      any("Exposure") || any("Lens") || any("Fxaa") || any("Blur"))
    return kPost;
  if (any("Opaque") || any("Lighting") || any("LightsPre") || any("LightsBuffers") || any("LightMap") || any("SSAO") ||
      any("SSLR") || any("Sky") || any("Sea") || any("Water") || any("Rivers") || any("Reflection") ||
      any("Refraction") || any("Mirror") || any("Cloud"))
    return kForward;
  return kOther;
}

// The inline pass name copied by the pass constructor (length at +8, at most 32 chars at +0x10; periph_lod.h KindRaw).
void InlineNameRaw(const void* pass, char* out, size_t cap) {
  out[0] = 0;
  __try {
    const uint8_t* b = static_cast<const uint8_t*>(pass);
    const uint64_t n = *reinterpret_cast<const uint64_t*>(b + 8);
    if (n == 0 || n > 32 || n + 1 > cap) return;
    for (uint64_t i = 0; i < n; ++i)
      if (b[0x10 + i] < 0x20 || b[0x10 + i] > 0x7e) return;
    memcpy(out, b + 0x10, n);
    out[n] = 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    out[0] = 0;
  }
}
// Identity of a pass object for the cache: its vtable and the first 8 bytes of its inline name (a freed pass object's
// address reused by another kind after a mission change classifies again).
bool IdentityRaw(const void* pass, void** vt, uint64_t* name8) {
  __try {
    *vt = *static_cast<void* const*>(pass);
    *name8 = *reinterpret_cast<const uint64_t*>(static_cast<const uint8_t*>(pass) + 0x10);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

struct Entry {
  const void* pass = nullptr;
  void* vt = nullptr;
  uint64_t name8 = 0;
  int bucket = kOther;
};
constexpr uint32_t kSlots = 4096;  // render thread only
Entry g_cache[kSlots];
uint64_t g_classified = 0;  // render thread: cache misses (first sight)

int ClassifyObject(const void* pass) {
  char rtti[512] = {}, inl[40] = {};
  ptiming::RttiRaw(const_cast<void*>(pass), rtti, sizeof(rtti));
  InlineNameRaw(pass, inl, sizeof(inl));
  return Classify(rtti, inl);
}
int BucketOf(const void* pass) {
  void* vt = nullptr;
  uint64_t n8 = 0;
  if (!IdentityRaw(pass, &vt, &n8)) return kOther;
  const uint32_t h = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(pass) >> 4) * 2654435761u) & (kSlots - 1);
  for (uint32_t i = 0; i < 8; ++i) {
    Entry& e = g_cache[(h + i) & (kSlots - 1)];
    if (e.pass == pass && e.vt == vt && e.name8 == n8) return e.bucket;
    if (e.pass == nullptr || e.pass == pass) {
      e = {pass, vt, n8, ClassifyObject(pass)};
      ++g_classified;
      return e.bucket;
    }
  }
  Entry& e = g_cache[h];  // probe run full: the home slot is replaced
  e = {pass, vt, n8, ClassifyObject(pass)};
  ++g_classified;
  return e.bucket;
}

// Consumers (bits of g_users): the boundary callback is in pass_timing.h's chain while any is set.
constexpr uint32_t kUserBox = 1, kUserMarks = 2, kUserItems = 4;
constexpr uint32_t kUserContract = 8;  // contract_frame.h ([Contract] Enable)
std::atomic<uint32_t> g_users{0};

// Render thread state.
std::atomic<DWORD> g_rt{0};
constexpr int kMaxDepth = 64;
int g_stack[kMaxDepth];
int g_sp = 0;
int g_cur = kOutside;           // the bucket the render thread is in now (read by terrain_items.h on that thread)
uint64_t g_lastFrame = ~0ull;   // perfgov::g_frames at the last frame boundary
uint64_t g_frameSeq = 0;        // frame boundaries seen (render thread)

void OnFrame(uint64_t t, uint64_t fc);  // bbox, fmark (below)
void OnTransition(int from, int to, uint64_t t);
uint64_t TakeSelf(uint64_t t0);

inline int Top() { return g_sp > 0 ? g_stack[(g_sp < kMaxDepth ? g_sp : kMaxDepth) - 1] : kOutside; }
bool g_inXr = false;

// pass_timing.h's g_diagBoundary.
void OnBoundary(void* pass, bool begin, int depth) {
  const uint64_t t0 = __rdtsc();
  const DWORD tid = GetCurrentThreadId();
  if (begin && depth == 0) {
    if (tid != g_rt.load(std::memory_order_relaxed)) {  // the render thread (a new one after a mission reload)
      g_rt.store(tid, std::memory_order_relaxed);
      g_cur = kOutside;
      g_inXr = false;
    }
    g_sp = 0;  // a missed end never leaks into the next top-level pass
    const uint64_t fc = perfgov::g_frames.load(std::memory_order_relaxed);
    if (fc != g_lastFrame) {
      g_lastFrame = fc;
      ++g_frameSeq;
      OnFrame(t0, fc);
    }
  } else if (tid != g_rt.load(std::memory_order_relaxed)) {
    return;
  }
  int nb;
  if (begin) {
    nb = BucketOf(pass);
    if (g_sp < kMaxDepth) g_stack[g_sp] = nb;
    ++g_sp;
  } else {
    if (g_sp > 0) --g_sp;
    nb = Top();
  }
  if (nb != g_cur) {
    OnTransition(g_cur, nb, t0);
    g_cur = nb;
  }
  if (g_users.load(std::memory_order_relaxed) & kUserContract) fct::OnPass(pass, begin, depth, t0);
  TakeSelf(t0);
}

// gpu_pass_timing.h's xrEndFrame wrapper hook (installed while the black box runs): the render thread enters / leaves
// DCS's xrEndFrame wrapper.
void OnXr(bool enter, DWORD tid) {
  if (!g_users.load(std::memory_order_relaxed) || tid != g_rt.load(std::memory_order_relaxed)) return;
  const uint64_t t0 = __rdtsc();
  g_inXr = enter;
  const int nb = enter ? kXr : Top();
  if (nb != g_cur) {
    OnTransition(g_cur, nb, t0);
    g_cur = nb;
  }
  TakeSelf(t0);
}

}  // namespace dpass

namespace fmark {

std::atomic<int> g_mode{0};  // render thread reads: 0 off, 1 ETW, 2 ETW + TSV ring
bool g_registered = false;   // worker
int g_prevArm = -1;          // render thread
struct Mark {
  int64_t qpc;
  uint64_t tsc, frame, quad, run, cycle;
  int arm;
  bool counted, block;
};
diagkit::Spsc<Mark, 4096> g_ring;

void OnFrame(uint64_t t, uint64_t fc) {
  const int mode = g_mode.load(std::memory_order_relaxed);
  if (!mode) return;
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  Mark m{q.QuadPart, t, fc, g_quadFrame.load(std::memory_order_relaxed), 0, 0, -1, false, false};
  if (frameab::g_active.load(std::memory_order_relaxed)) {  // the A/B's runner already took this boundary (pass_timing.h)
    m.run = frameab::g_run.load(std::memory_order_relaxed);
    m.arm = frameab::g_lastArm;
    m.cycle = frameab::g_runner.cur.cycle;
    m.counted = frameab::g_runner.cur.counted;
  }
  m.block = m.arm != g_prevArm;
  g_prevArm = m.arm;
  fmarkp::Write(false, m.frame, m.quad, m.qpc, m.tsc, m.run, m.cycle, m.arm, m.counted);
  if (m.block) fmarkp::Write(true, m.frame, m.quad, m.qpc, m.tsc, m.run, m.cycle, m.arm, m.counted);
  if (mode >= 2) g_ring.Push(m);
}

inline std::string TsvHeader() { return "qpc\ttsc\tframe\tquad\trun\tcycle\tarm\tcounted\tblock\n"; }
inline std::string TsvRow(const Mark& m) {
  char b[200];
  snprintf(b, sizeof(b), "%lld\t%llu\t%llu\t%llu\t%llu\t%llu\t%d\t%d\t%d\n", static_cast<long long>(m.qpc),
           static_cast<unsigned long long>(m.tsc), static_cast<unsigned long long>(m.frame),
           static_cast<unsigned long long>(m.quad), static_cast<unsigned long long>(m.run),
           static_cast<unsigned long long>(m.cycle), m.arm, m.counted ? 1 : 0, m.block ? 1 : 0);
  return b;
}

}  // namespace fmark

extern "C" int DcsQv_ContextSlotCount(void);  // d3d_vtbl.c

namespace bbox {

using dpass::kBuckets;
std::atomic<bool> g_on{false};      // render thread: CPU accounting per frame
std::atomic<int> g_gpuEvery{16};    // 0: no GPU stamps
uint64_t g_self = 0;                // render thread: our own ticks since the frame started

struct FrameRec {
  uint64_t frame = 0;
  uint64_t dur = 0;  // TSC ticks from this frame's boundary to the next
  uint64_t cpu[kBuckets] = {};
  uint64_t cyc = 0;  // the render thread's own cycles over the frame (QueryThreadCycleTime)
  uint64_t self = 0;
  uint32_t passes = 0;
};
struct GpuRec {
  uint64_t frame = 0, freq = 0;
  uint64_t ticks[kBuckets] = {};
  uint32_t stamps = 0;
};
diagkit::Spsc<FrameRec, 2048> g_frames;
diagkit::Spsc<GpuRec, 512> g_gpu;

// Render thread
FrameRec g_rec;
bool g_have = false;
uint64_t g_last = 0;
ULONG64 g_cyc0 = 0;

// GPU stamps
constexpr int kRing = 4, kMaxStamps = 384;
struct Slot {
  ID3D11Query* dj = nullptr;
  ID3D11Query* ts[kMaxStamps] = {};
  uint8_t bucket[kMaxStamps] = {};
  int n = 0;
  bool pending = false, truncated = false;
  uint64_t frame = 0;
};
Slot* g_slots = nullptr;
ID3D11Device* g_dev = nullptr;          // AddRef'd by the worker while the black box runs
ID3D11DeviceContext* g_ctx = nullptr;
std::atomic<bool> g_gpuWant{false};     // worker: stamps wanted (device and context set)
std::atomic<bool> g_gpuReady{false};    // queries made (render thread or worker)
std::atomic<bool> g_gpuReleased{true};  // render thread released the queries after g_gpuWant went false
bool g_createOnRt = false;
int g_created = 0;                      // queries made so far (render-thread creation, in steps)
int g_open = -1;
uint64_t g_serial = 0;
std::atomic<uint64_t> g_gpuDropped{0}, g_gpuTrunc{0}, g_gpuDisjoint{0}, g_gpuToggled{0}, g_gpuToggleLeft{0};
ID3D11Buffer* g_tiny = nullptr;  // our 16-byte constant buffer for the normalizing upload (made with the queries)

void ReleaseQueries() {
  if (!g_slots) return;
  for (int s = 0; s < kRing; ++s) {
    Slot& x = g_slots[s];
    if (x.dj) x.dj->Release();
    x.dj = nullptr;
    for (auto*& q : x.ts)
      if (q) q->Release(), q = nullptr;
    x.n = 0;
    x.pending = false;
  }
  if (g_tiny) g_tiny->Release(), g_tiny = nullptr;
  g_created = 0;
  g_open = -1;
  g_gpuReady = false;
}
// Makes up to `budget` queries (all with budget < 0). True when every query exists.
bool CreateQueries(int budget) {
  if (!g_slots) g_slots = new (std::nothrow) Slot[kRing];
  if (!g_slots || !g_dev) return false;
  D3D11_QUERY_DESC dj{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, ts{D3D11_QUERY_TIMESTAMP, 0};
  if (!g_tiny) {
    D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    if (FAILED(g_dev->CreateBuffer(&bd, nullptr, &g_tiny))) return g_tiny = nullptr, false;
  }
  for (int s = 0; s < kRing; ++s) {
    Slot& x = g_slots[s];
    if (!x.dj) {
      if (budget == 0) return false;
      if (FAILED(g_dev->CreateQuery(&dj, &x.dj))) return x.dj = nullptr, false;
      if (budget > 0) --budget;
    }
    for (auto*& q : x.ts)
      if (!q) {
        if (budget == 0) return false;
        if (FAILED(g_dev->CreateQuery(&ts, &q))) return q = nullptr, false;
        ++g_created;
        if (budget > 0) --budget;
      }
  }
  g_gpuReady = true;
  return true;
}

void Stamp(int b) {
  if (g_open < 0) return;
  Slot& x = g_slots[g_open];
  if (x.n >= kMaxStamps) {
    x.truncated = true;
    return;
  }
  g_ctx->End(x.ts[x.n]);
  x.bucket[x.n] = static_cast<uint8_t>(b);
  ++x.n;
}

// GPU ticks per bucket of a read frame (pure; offline tested): stamp i's bucket owns [t_i, t_i+1).
inline void Attribute(const uint64_t* t, const uint8_t* b, int n, uint64_t* out) {
  for (int i = 0; i + 1 < n; ++i)
    if (t[i + 1] > t[i] && b[i] < kBuckets) out[b[i]] += t[i + 1] - t[i];
}

bool TryRead(Slot& x) {
  D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
  if (g_ctx->GetData(x.dj, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return false;
  x.pending = false;
  if (dj.Disjoint || !dj.Frequency) {
    g_gpuDisjoint.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  if (x.truncated) {
    g_gpuTrunc.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  uint64_t t[kMaxStamps];
  for (int i = 0; i < x.n; ++i)
    if (g_ctx->GetData(x.ts[i], &t[i], sizeof(uint64_t), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return true;
  GpuRec r;
  r.frame = x.frame;
  r.freq = dj.Frequency;
  r.stamps = static_cast<uint32_t>(x.n);
  Attribute(t, x.bucket, x.n, r.ticks);
  g_gpu.Push(r);
  return true;
}

// The context table's entries, for gtog: a copy before the read-backs, compared after (a few hundred bytes, once per
// polled frame). Any changed entry counts (d3d11 toggles draw / copy / update / clear entries together).
constexpr int kTableMax = 192;
inline bool TableChanged(void* const* vt, void* const* before, int n) {
  for (int i = 0; i < n; ++i)
    if (vt[i] != before[i]) return true;
  return false;
}

inline int TableCount() {
  return DcsQv_ContextSlotCount() < kTableMax ? DcsQv_ContextSlotCount() : kTableMax;
}
// After a read-back that toggled DCS's table (render thread): d3d11's own way back, a getter (a table left in the
// first-call state) and one private 16-byte upload through the current entry. Counted; true when the table equals
// the copy taken before the read-backs again.
bool RepairToggle(void* const* before, int n) {
  g_gpuToggled.fetch_add(1, std::memory_order_relaxed);
  void** const vt = *reinterpret_cast<void***>(g_ctx);
  D3D11_PRIMITIVE_TOPOLOGY t;
  g_ctx->IAGetPrimitiveTopology(&t);
  if (g_tiny) {
    static const uint32_t zero[4] = {};
    g_ctx->UpdateSubresource(g_tiny, 0, nullptr, zero, 0, 0);
  }
  if (!TableChanged(vt, before, n)) return true;
  g_gpuToggleLeft.fetch_add(1, std::memory_order_relaxed);
  return false;
}

void Poll() {
  void** const vt = *reinterpret_cast<void***>(g_ctx);
  const int n = TableCount();
  void* before[kTableMax];
  for (int i = 0; i < n; ++i) before[i] = vt[i];
  for (uint64_t k = g_serial > kRing ? g_serial - kRing : 0; k < g_serial; ++k) {
    Slot& x = g_slots[k % kRing];
    if (x.pending && !TryRead(x)) break;  // later ones are not done either
  }
  if (TableChanged(vt, before, n)) RepairToggle(before, n);
}

// Render thread, at a frame boundary: the open GPU frame ends, finished ones are read, the next sampled one opens.
void GpuFrame(uint64_t fc) {
  if (!g_gpuWant.load(std::memory_order_relaxed)) {
    if (!g_gpuReleased.load(std::memory_order_relaxed) && g_slots && g_ctx) {
      if (g_open >= 0) {
        Stamp(dpass::kOutside);
        g_ctx->End(g_slots[g_open].dj);
        g_open = -1;
      }
      ReleaseQueries();
      g_gpuReleased = true;
    }
    return;
  }
  g_gpuReleased = false;
  if (!g_gpuReady.load(std::memory_order_relaxed)) {
    if (!g_createOnRt || !CreateQueries(64)) return;  // single-threaded device: made here, 64 a frame
  }
  if (g_open >= 0) {
    Slot& x = g_slots[g_open];
    Stamp(dpass::kOutside);  // the frame's last interval ends at the next frame's boundary
    g_ctx->End(x.dj);
    x.pending = true;
    g_open = -1;
  }
  Poll();
  const int every = g_gpuEvery.load(std::memory_order_relaxed);
  if (every <= 0 || fc % static_cast<uint64_t>(every) != 0) return;
  const int s = static_cast<int>(g_serial % kRing);
  Slot& x = g_slots[s];
  if (x.pending && !TryRead(x)) {
    g_gpuDropped.fetch_add(1, std::memory_order_relaxed);
    x.pending = false;
  }
  x.n = 0;
  x.truncated = false;
  x.frame = fc;
  ++g_serial;
  g_ctx->Begin(x.dj);
  g_open = s;
  Stamp(dpass::g_cur);
}

void OnFrame(uint64_t t, uint64_t fc) {
  if (!g_on.load(std::memory_order_relaxed)) {
    g_have = false;
    if (!g_gpuReleased.load(std::memory_order_relaxed)) GpuFrame(fc);  // releases the queries
    return;
  }
  ULONG64 cyc = 0;
  QueryThreadCycleTime(GetCurrentThread(), &cyc);
  if (g_have) {
    g_rec.cpu[dpass::g_cur] += t - g_last;
    g_rec.dur = t - g_rec.dur;  // g_rec.dur held the frame's start TSC
    g_rec.cyc = cyc - g_cyc0;
    g_rec.self = g_self;
    g_frames.Push(g_rec);
  }
  g_rec = FrameRec{};
  g_rec.frame = fc;
  g_rec.dur = t;  // the start, until the frame ends
  g_last = t;
  g_cyc0 = cyc;
  g_self = 0;
  g_have = true;
  GpuFrame(fc);
}

void OnTransition(int from, int to, uint64_t t) {
  if (!g_have) return;
  g_rec.cpu[from] += t - g_last;
  g_last = t;
  if (to != dpass::kOutside && to != dpass::kXr && from == dpass::kOutside) ++g_rec.passes;
  if (g_open >= 0) Stamp(to);
}

// ---------------------------------------------------------------------------
// Worker: window statistics and the line (pure parts offline tested)
// ---------------------------------------------------------------------------
struct Window {
  uint64_t frames = 0;
  std::vector<float> ftMs;
  double cpuMs[kBuckets] = {};
  double busyMs = 0, selfMs = 0, passes = 0;
  uint64_t gpuFrames = 0;
  double gpuMs[kBuckets] = {};
  uint64_t dropped = 0, gpuDropped = 0, gpuTrunc = 0, gpuDisjoint = 0, gpuToggled = 0, gpuToggleLeft = 0;
  double sec = 0;
};
inline void AddFrame(Window& w, const FrameRec& r, double tscHz) {
  if (tscHz <= 0) return;
  const double ms = 1000.0 / tscHz;
  ++w.frames;
  w.ftMs.push_back(static_cast<float>(r.dur * ms));
  for (int b = 0; b < kBuckets; ++b) w.cpuMs[b] += r.cpu[b] * ms;
  w.busyMs += r.cyc * ms;
  w.selfMs += r.self * ms;
  w.passes += r.passes;
}
inline void AddGpu(Window& w, const GpuRec& r) {
  if (!r.freq) return;
  ++w.gpuFrames;
  for (int b = 0; b < kBuckets; ++b) w.gpuMs[b] += r.ticks[b] * 1000.0 / static_cast<double>(r.freq);
}
// One line: "blackbox: sec=.. frames=.. fps=.. ft_p50=.. ft_p95=.. rt_busy=.. cad_hz=.. cad=k1/k2/k3/k4/off |
// rt <bucket>=ms ... passes=ms | gpu n=.. <bucket>=ms ... sum=ms | self_us=.. drop=.. gdrop=.. gtrunc=.. gdisj=..
// gtog=.. gtogleft=..". GPU bucket ms include the idle gaps after the bucket's last stamp (see the header).
// Every ms figure is per frame (mean over the window's frames; GPU over its sampled frames).
inline std::string FormatLine(const Window& w) {
  std::string s;
  char b[256];
  const double f = w.frames ? static_cast<double>(w.frames) : 1.0;
  const diagkit::Cadence c = diagkit::CadenceOf(w.ftMs);
  snprintf(b, sizeof(b), "blackbox: sec=%.1f frames=%llu fps=%.1f ft_p50=%.2f ft_p95=%.2f rt_busy=%.2f cad_hz=%d "
                         "cad=%.0f/%.0f/%.0f/%.0f/%.0f |",
           w.sec, static_cast<unsigned long long>(w.frames), w.sec > 0 ? w.frames / w.sec : 0.0,
           diagkit::Quant(w.ftMs, 0.5), diagkit::Quant(w.ftMs, 0.95), w.busyMs / f, c.hz, c.pct[1], c.pct[2],
           c.pct[3], c.pct[4], c.pct[0]);
  s += b;
  s += " rt";
  double passes = 0;
  for (int k = 0; k < kBuckets; ++k) {
    snprintf(b, sizeof(b), " %s=%.3f", dpass::kNames[k], w.cpuMs[k] / f);
    s += b;
    if (k != dpass::kOutside && k != dpass::kXr) passes += w.cpuMs[k] / f;
  }
  snprintf(b, sizeof(b), " passes=%.3f | gpu n=%llu", passes, static_cast<unsigned long long>(w.gpuFrames));
  s += b;
  const double g = w.gpuFrames ? static_cast<double>(w.gpuFrames) : 1.0;
  double sum = 0;
  for (int k = 0; k < kBuckets; ++k) {
    snprintf(b, sizeof(b), " %s=%.3f", dpass::kNames[k], w.gpuMs[k] / g);
    s += b;
    sum += w.gpuMs[k] / g;
  }
  snprintf(b, sizeof(b), " sum=%.3f | self_us=%.2f drop=%llu gdrop=%llu gtrunc=%llu gdisj=%llu gtog=%llu gtogleft=%llu", sum,
           1000.0 * w.selfMs / f, static_cast<unsigned long long>(w.dropped),
           static_cast<unsigned long long>(w.gpuDropped), static_cast<unsigned long long>(w.gpuTrunc),
           static_cast<unsigned long long>(w.gpuDisjoint), static_cast<unsigned long long>(w.gpuToggled),
           static_cast<unsigned long long>(w.gpuToggleLeft));
  s += b;
  return s;
}

}  // namespace bbox

namespace dpass {
void OnFrame(uint64_t t, uint64_t fc) {
  bbox::OnFrame(t, fc);
  fmark::OnFrame(t, fc);
  if (g_users.load(std::memory_order_relaxed) & kUserContract) fct::OnFrame(t, fc);
}
void OnTransition(int from, int to, uint64_t t) {
  if (bbox::g_on.load(std::memory_order_relaxed)) bbox::OnTransition(from, to, t);
}
uint64_t TakeSelf(uint64_t t0) {
  const uint64_t t1 = __rdtsc();
  bbox::g_self += t1 - t0;
  return t1;
}
}  // namespace dpass
