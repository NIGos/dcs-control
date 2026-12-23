// [Diag] VertItems=1 (default 0: nothing installed), VertItemsSec (summary period, default 10 s): the third class of DCS's terrain items,
// MetaMaterial_VertInstancer2, measure only. How many item calls a frame, by pass and view; how many of them draw nothing; how long an empty item stays
// empty; what a call costs, an empty one and one that draws apart. In the 2.9.31 frames more than half of its draws were empty, and [D3D] EmptyItemSkip
// leaves this class alone. Beside that lever or without it: the slot is its own (vert_slot.h).
//
// Two frames in 64 are read, 3 apart: at the first item of each run (one pass, one view) the whole argument buffer is copied, read some frames later
// without waiting. DCS fills it once for each culling chain (InstanceManager2 vt[21]: gatherClusters, sumClusters, mergeClusters), so one copy holds for
// the run. A record is 8 words: vertices, instances (0 or 1), 0, 0, 0, three never written. Which records an item draws DCS's own getters say (vt[31]
// loaded, vt[36] the place), called as the item call does. All other frames time the calls; the price goes to "empty" or "filled" by the last read of
// that column, since a frame that is copied is not timed.
// Checked on the way: a record's instances are 1 exactly when it has vertices ("odd" counts the others), and in one run of a read frame whether every
// record whose bucket has count 0 in the chain's count buffer is empty (mgr +0x3c0 record -> bucket, +0x320 the counts): "bucket: against" must stay 0,
// it is what a skip by the existing proof of buckets rests on. The run it is asked of is the next one in each read frame, so that every pass and view
// has its turn (checks= and against= of each column); a record drawn beyond the end of record -> bucket counts as "outside".
//
// Lines (every VertItemsSec): "vert items: ..." and one "vert items <column>: ..." for each column that had items.
// Included once from main.cpp (main/features.inc) after vert_slot.h, inside its anonymous namespace.
#pragma once

namespace vitem {

using tslots::MatFn;
constexpr int kCols = 12;
const char* const kColNames[kCols] = {"periph-L", "periph-R", "focus-L", "focus-R", "gbuffer-x", "cascade0", "cascade1", "cascade2", "cascade3", "cascade-x", "flat", "other"};
inline int ColOf(int bucket, int view, int cascade) {
  if (bucket == dpass::kGBuffer) return view >= 0 && view < 4 ? view : 4;
  if (bucket == dpass::kCascade) return cascade >= 0 && cascade < 4 ? 5 + cascade : 9;
  return bucket == dpass::kFlat ? 10 : 11;
}
constexpr uint64_t kPeriod = 64, kPair = 3;
inline bool Sampled(uint64_t f) { return f % kPeriod == 0 || f % kPeriod == kPair; }
constexpr uint32_t kWords = 8, kMaxRecords = 65536;
enum Kind : int { kIdle, kEmpty, kFilled, kUnknown, kKinds };  // kIdle: DCS draws no level of it
const char* const kKindNames[kKinds] = {"idle", "empty", "filled", "unknown"};

struct Rec {  // one item call of a read run
  uint32_t rec[2];
  int n;
};
struct Col {
  uint64_t items = 0, idle = 0;                               // all frames
  uint64_t n[kKinds] = {}, ticks[kKinds] = {};                // timed frames
  uint64_t reads = 0, readItems = 0, emptyItems = 0, draws = 0, emptyDraws = 0;  // read runs
  uint64_t checks = 0, against = 0;                           // runs whose records were held against their buckets
  uint64_t was[2] = {}, refilled[2] = {};                     // empty at the last read 3 / 61 frames before, and drawn now
};
struct Acc {
  uint64_t frames = 0, readFrames = 0, lost = 0, noCopy = 0, odd = 0, outside = 0, fault = 0;
  uint64_t bothEmpty = 0, bothFilled = 0, against = 0, wider = 0, checks = 0;  // record against its bucket: against: the bucket is empty, the record is not
  Col c[kCols];
};
// What a column's last read said, by record.
struct Known {
  std::vector<uint8_t> v;  // 0 not read, 1 empty, 2 filled
  uint64_t frame = ~0ull;
};

// One read run (pure; offline tested): the args' words, the items in order.
void Read(const uint32_t* w, size_t words, const std::vector<Rec>& items, uint64_t frame, Known& k, Col& c, Acc& a) {
  const uint64_t gap = k.frame == ~0ull ? 0 : frame - k.frame;
  const int g = gap == kPair ? 0 : gap == kPeriod - kPair ? 1 : -1;
  const size_t recs = (std::min)(words / kWords, static_cast<size_t>(kMaxRecords));
  if (k.v.size() != recs) k.v.assign(recs, 0);
  std::vector<uint8_t> now(recs, 0);
  for (const Rec& it : items) {
    if (!it.n) continue;
    bool any = false, before = true, whole = true;
    for (int i = 0; i < it.n; ++i) {
      const uint32_t r = it.rec[i];
      if (r >= recs) {
        ++a.outside, whole = false;
        continue;
      }
      const uint32_t *p = w + static_cast<size_t>(r) * kWords;
      const bool on = p[0] && p[1];
      a.odd += p[1] > 1 || (p[1] != 0) != (p[0] != 0);
      any |= on, before = before && k.v[r] == 1;
      now[r] = on ? 2 : 1;
      ++c.draws, c.emptyDraws += !on;
    }
    if (!whole) continue;
    ++c.readItems, c.emptyItems += !any;
    if (g >= 0 && before) ++c.was[g], c.refilled[g] += any;
  }
  for (size_t r = 0; r < recs; ++r)
    if (now[r]) k.v[r] = now[r];
  k.frame = frame, ++c.reads;
}
// Every record against its bucket's count (pure). bucketOf: record -> bucket, negative: none.
void Against(const uint32_t* args, size_t argWords, const int32_t* bucketOf, size_t nBucketOf, const uint32_t* count, size_t nCount, Acc& a) {
  const size_t recs = (std::min)(argWords / kWords, nBucketOf);
  for (size_t r = 0; r < recs; ++r) {
    const int32_t b = bucketOf[r];
    const bool full = b >= 0 && static_cast<size_t>(b) < nCount && count[b], on = args[r * kWords] && args[r * kWords + 1];
    ++(full ? (on ? a.bothFilled : a.wider) : (on ? a.against : a.bothEmpty));
  }
  for (size_t r = recs; r < argWords / kWords && r < kMaxRecords; ++r) a.outside += args[r * kWords] && args[r * kWords + 1];
  ++a.checks;
}
inline int KindOf(const Rec& it, const Known& k) {
  if (!it.n) return kIdle;
  bool all = true;
  for (int i = 0; i < it.n; ++i) {
    const uint8_t v = it.rec[i] < k.v.size() ? k.v[it.rec[i]] : 0;
    if (v == 2) return kFilled;
    all = all && v == 1;
  }
  return all ? kEmpty : kUnknown;
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
std::atomic<bool> g_on{false}, g_mission{false};
std::atomic<bool> g_swapReq{false}, g_swapDone{false};
Acc g_acc, g_taken;
vslot::Slots g_slots;
void* (*g_dispatch)() = nullptr;  // edterrainGraphics41's exported getter
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
double g_floorTicks = 0;
// render thread
uint64_t g_frame = ~0ull;
bool g_sampled = false, g_checked = false;
int g_cascade = -1;
uint32_t g_pass = 0, g_runPass = 0;  // pass begins and ends seen; at the open run's start
int g_runCol = -1, g_open = -1;     // the open run's column and copy
titem::ViewMap g_map;
const void* g_ftex[8] = {};
uint32_t g_fw[8] = {};
int g_nf = 0;
Known g_known[kCols];

struct Copy {
  ID3D11Buffer* st = nullptr;
  UINT bytes = 0;
  bool pending = false;
  uint64_t frame = 0;
  int col = 0, waits = 0;
  std::vector<Rec> items;
};
constexpr int kCopies = 64, kLostFrames = 240;
Copy g_copy[kCopies];
Copy g_side[3];  // of one run: the arguments, record -> bucket, the counts
int g_runN = 0, g_checkAt = 0;  // runs copied in this frame; which of them is held against its buckets next
uint64_t g_serial = 0, g_order[kCopies] = {};

// Pass begins and ends (diag_kit.h, render thread). A pass inside a cascade belongs to it.
void OnPass(const void* pass, bool begin, int depth) {
  static int8_t in[dpass::kMaxDepth] = {};
  if (!g_on.load(std::memory_order_relaxed) || depth < 0 || depth >= dpass::kMaxDepth) return;
  ++g_pass;
  const int out = depth > 0 ? in[depth - 1] : -1;
  if (!begin) return void(g_cascade = out);
  char name[40];
  dpass::InlineNameRaw(pass, name, sizeof(name));
  const int c = scopec::CascadeOf(name);
  in[depth] = static_cast<int8_t>(c >= 0 ? c : out), g_cascade = in[depth];
}
void NoteMission() {
  if (g_on.load()) g_mission = true;
}

struct Look {
  Rec r{};
  ID3D11Buffer *args = nullptr, *bucketOf = nullptr, *count = nullptr;
};
template <typename T>
inline T Rd(const void* p, size_t off) {
  T v;
  memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(v));
  return v;
}
// What DCS's item call would draw (0xb2970), by its own getters. False: a read failed.
bool LookRaw(const void* mat, const void* item, const void* ctx, Look& k) {
  __try {
    const auto* rc = Rd<const uint8_t*>(ctx, 0x370);
    if (!rc) return true;
    const int tech = reinterpret_cast<int(__fastcall*)(const void*)>(Rd<void*>(Rd<const void*>(rc, 0), 0))(rc);
    if (tech < 0 || Rd<int64_t>(mat, 8 + static_cast<size_t>(tech) * 8) == -1 || !Rd<uint32_t>(item, 0xb8)) return true;
    const void* d = g_dispatch();
    if (!d) return true;
    const void* m = reinterpret_cast<void*(__fastcall*)(const void*)>(Rd<void*>(Rd<const void*>(d, 0), 11 * 8))(d);
    if (!m || Rd<const void*>(m, 0) != g_slots.vtMgr) return false;
    const int number = Rd<int>(item, 0x108);
    using LoadedFn = bool(__fastcall*)(const void*, int, int, int);
    using ArgsFn = void* const*(__fastcall*)(const void*, int, int, uint32_t*, int*, int);
    for (int lod = 0; lod < 2; ++lod) {
      if (!reinterpret_cast<LoadedFn>(const_cast<void*>(g_slots.loaded))(m, number, tech, lod)) continue;
      uint32_t place = 0;
      int type = 0;
      void* const* a = reinterpret_cast<ArgsFn>(const_cast<void*>(g_slots.args))(m, number, tech, &place, &type, lod);
      if (!a || !*a) return false;
      k.args = Rd<ID3D11Buffer*>(*a, 0x20);
      k.r.rec[k.r.n++] = place / kWords;
    }
    if (const void* b = Rd<const void*>(m, 0x3c0)) k.bucketOf = Rd<ID3D11Buffer*>(b, 0x20);
    if (const void* b = Rd<const void*>(m, 0x320)) k.count = Rd<ID3D11Buffer*>(b, 0x20);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

int View() {  // terrain_items.h ViewOfDsv, on this counter's own map
  ID3D11DepthStencilView* d = nullptr;
  g_ctx->OMGetRenderTargets(0, nullptr, &d);
  if (!d) return 4;
  ID3D11Resource* r = nullptr;
  d->GetResource(&r);
  d->Release();
  if (!r) return 4;
  r->Release();
  int i = 0;
  while (i < g_nf && g_ftex[i] != r) ++i;
  if (i == g_nf && g_nf < 8) {
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    r->GetType(&dim);
    D3D11_TEXTURE2D_DESC td{};
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) static_cast<ID3D11Texture2D*>(r)->GetDesc(&td);
    g_ftex[g_nf] = r, g_fw[g_nf] = td.Width, ++g_nf;
  }
  return g_map.Lookup(r);
}
bool CopyTo(Copy& c, ID3D11Buffer* b) {
  D3D11_BUFFER_DESC d{};
  b->GetDesc(&d);
  if (!d.ByteWidth || d.ByteWidth > (16u << 20)) return false;
  if (c.st && c.bytes != d.ByteWidth) c.st->Release(), c.st = nullptr;
  if (!c.st) {
    const D3D11_BUFFER_DESC s{d.ByteWidth, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    if (FAILED(g_dev->CreateBuffer(&s, nullptr, &c.st))) return c.st = nullptr, false;
    c.bytes = d.ByteWidth;
  }
  g_ctx->CopyResource(c.st, b);
  c.pending = true, c.waits = 0, c.items.clear();
  return true;
}
// S_OK: mapped; else not there yet, or given up (pending is off then).
HRESULT MapOf(Copy& c, D3D11_MAPPED_SUBRESOURCE* m) {
  const HRESULT hr = g_ctx->Map(c.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, m);
  if (hr != S_OK && (hr != DXGI_ERROR_WAS_STILL_DRAWING || ++c.waits > kLostFrames)) c.pending = false, ++g_acc.lost;
  return hr;
}
void Poll() {
  for (;;) {  // the oldest first: a read is compared with the one before it
    int at = -1;
    for (int i = 0; i < kCopies; ++i)
      if (g_copy[i].pending && (at < 0 || g_order[i] < g_order[at])) at = i;
    if (at < 0) break;
    Copy& c = g_copy[at];
    D3D11_MAPPED_SUBRESOURCE m{};
    if (MapOf(c, &m) != S_OK) {
      if (c.pending) break;
      continue;
    }
    Read(static_cast<const uint32_t*>(m.pData), c.bytes / 4, c.items, c.frame, g_known[c.col], g_acc.c[c.col], g_acc);
    g_ctx->Unmap(c.st, 0);
    c.pending = false;
  }
  if (!g_side[0].pending || !g_side[1].pending || !g_side[2].pending) {
    for (Copy& c : g_side) c.pending = false;
    return;
  }
  D3D11_MAPPED_SUBRESOURCE m[3] = {};
  int n = 0;
  while (n < 3 && MapOf(g_side[n], &m[n]) == S_OK) ++n;
  if (n == 3) {
    const uint64_t was = g_acc.against;
    Against(static_cast<const uint32_t*>(m[0].pData), g_side[0].bytes / 4, static_cast<const int32_t*>(m[1].pData), g_side[1].bytes / 4, static_cast<const uint32_t*>(m[2].pData), g_side[2].bytes / 4, g_acc);
    Col& c = g_acc.c[g_side[0].col];
    ++c.checks, c.against += g_acc.against - was;
  }
  for (int i = 0; i < n; ++i) g_ctx->Unmap(g_side[i].st, 0);
  if (n == 3)
    for (Copy& c : g_side) c.pending = false;
}
void NewFrame(uint64_t fc) {
  g_map.Learn(g_ftex, g_fw, g_nf);
  if (g_runN && g_checkAt >= g_runN) g_checkAt = 0;  // past the last run of a read frame: from the first again
  g_nf = 0, g_runCol = -1, g_open = -1, g_checked = false, g_runN = 0;
  if (g_mission.exchange(false)) {  // records are of the mission that was
    for (Known& k : g_known) k = Known{};
    for (Copy& c : g_copy) c.pending = false;
    for (Copy& c : g_side) c.pending = false;
    g_map.learnt = false;
  }
  Poll();
  if (!g_swapDone.load(std::memory_order_acquire) && g_swapReq.load(std::memory_order_acquire)) {
    g_taken = g_acc, g_acc = Acc{};
    g_swapDone.store(true, std::memory_order_release);
  }
  g_frame = fc, g_sampled = Sampled(fc);
  ++g_acc.frames, g_acc.readFrames += g_sampled;
}
// A read frame: the run's copy, made at its first item that draws.
void Note(int col, const Look& k) {
  if (col != g_runCol || g_pass != g_runPass) g_runCol = col, g_runPass = g_pass, g_open = -1;
  if (!k.r.n || !k.args || g_open == -2) return;
  if (g_open < 0) {
    g_open = -2;  // no room, or not copied: this run is not read
    for (int i = 0; i < kCopies; ++i)
      if (!g_copy[i].pending) {
        if (CopyTo(g_copy[i], k.args)) g_open = i, g_order[i] = ++g_serial, g_copy[i].frame = g_frame, g_copy[i].col = col;
        break;
      }
    if (g_open < 0) return void(++g_acc.noCopy);
    const int run = g_runN++;
    if (!g_checked && run == g_checkAt && k.bucketOf && k.count && !g_side[0].pending) {
      g_checked = true, ++g_checkAt, g_side[0].col = col;
      ID3D11Buffer* const b[3] = {k.args, k.bucketOf, k.count};
      for (int i = 0; i < 3; ++i)
        if (!CopyTo(g_side[i], b[i])) break;
    }
  }
  g_copy[g_open].items.push_back(k.r);
}
void Tap(MatFn next, void* mat, void* item, void* ctx, void* r) {
  if (!g_on.load(std::memory_order_relaxed) || GetCurrentThreadId() != dpass::g_rt.load(std::memory_order_relaxed)) return next(mat, item, ctx, r);
  const uint64_t fc = perfgov::g_frames.load(std::memory_order_relaxed);
  if (fc != g_frame) NewFrame(fc);
  const int col = ColOf(dpass::g_cur, dpass::g_cur == dpass::kGBuffer ? View() : 0, g_cascade);
  const uint64_t t0 = __rdtsc();
  next(mat, item, ctx, r);
  const uint64_t dt = __rdtsc() - t0;
  Look k;  // behind the call: what it would warm for DCS is not taken off the price
  if (!LookRaw(mat, item, ctx, k)) return void(++g_acc.fault);
  Col& c = g_acc.c[col];
  ++c.items, c.idle += !k.r.n;
  if (g_sampled) return Note(col, k);
  const int kind = KindOf(k.r, g_known[col]);
  ++c.n[kind], c.ticks[kind] += dt;
}

// ---------------------------------------------------------------------------
// Worker
// ---------------------------------------------------------------------------
bool g_leaving = false;
void Free() {
  for (Copy& c : g_copy) {
    if (c.st) c.st->Release();
    c = Copy{};
  }
  for (Copy& c : g_side) {
    if (c.st) c.st->Release();
    c = Copy{};
  }
  for (Known& k : g_known) k = Known{};
  g_runN = g_checkAt = 0;
  g_acc = Acc{}, g_frame = ~0ull, g_map = titem::ViewMap{}, g_nf = 0, g_runCol = g_open = -1, g_cascade = -1, g_mission = false, g_swapReq = g_swapDone = false;
  if (g_ctx) g_ctx->Release(), g_ctx = nullptr;
  if (g_dev) g_dev->Release(), g_dev = nullptr;
}
bool Uninstall(int waitMs = 500) {  // false: a call is still in; asked again
  g_on = false;
  g_leaving = !vslot::Clear(vslot::g_tap, waitMs);
  if (!g_leaving) Free();
  return !g_leaving;
}
std::string Install() {
  if (g_leaving && !Uninstall()) return "a call of the last run is still in";
  auto* etg = GetModuleHandleW(L"edterrainGraphics41.dll");
  if (!etg) return "edterrainGraphics41.dll not loaded";
  g_dispatch = reinterpret_cast<void* (*)()>(GetProcAddress(etg, "?GetITerraDispatchGraphics@edtg41@@YAPEAVITerraDispatchGraphics@1@XZ"));
  if (!g_dispatch) return "the terrain's dispatch getter is missing";
  g_floorTicks = titem::TimerFloorTicks();
  if (!g_floorTicks) return titem::kNoFloor;
  g_dev = perfmon::DcsDevice();
  if (!g_dev) return "no D3D device yet";
  g_dev->GetImmediateContext(&g_ctx);
  const std::string why = vslot::Set(vslot::g_tap, &Tap, &g_slots);
  if (!why.empty()) {
    Uninstall();
    return why;
  }
  g_on = true;
  if (qvexit::g_exiting.load()) g_on = false;
  return "";
}
std::vector<std::string> Lines(const Acc& a, double sec, double tscHz, double floorTicks) {
  std::vector<std::string> out;
  char b[600];
  const double f = a.frames ? static_cast<double>(a.frames) : 1, us = tscHz > 0 ? 1e6 / tscHz : 0;
  const auto U = [](uint64_t x) { return static_cast<unsigned long long>(x); };
  const auto pct = [](uint64_t x, uint64_t n) { return n ? 100.0 * static_cast<double>(x) / static_cast<double>(n) : 0.0; };
  const auto mean = [&](uint64_t t, uint64_t n) { return n ? (std::max)(0.0, (static_cast<double>(t) / static_cast<double>(n) - floorTicks) * us) : 0.0; };
  Col s;
  double all = 0, gain = 0;  // ms a frame: every call; the empty items at the price of an empty one
  const double timed = (std::max)(1.0, static_cast<double>(a.frames - a.readFrames));
  for (int i = 0; i <= kCols; ++i) {
    const Col& c = i < kCols ? a.c[i] : s;
    if (i < kCols) {
      if (!c.items) continue;
      s.checks += c.checks, s.against += c.against;
      s.items += c.items, s.idle += c.idle, s.reads += c.reads, s.readItems += c.readItems, s.emptyItems += c.emptyItems, s.draws += c.draws, s.emptyDraws += c.emptyDraws;
      for (int k = 0; k < kKinds; ++k) s.n[k] += c.n[k], s.ticks[k] += c.ticks[k], all += mean(c.ticks[k], c.n[k]) * static_cast<double>(c.n[k]) / timed / 1000;
      for (int k = 0; k < 2; ++k) s.was[k] += c.was[k], s.refilled[k] += c.refilled[k];
      gain += mean(c.ticks[kEmpty], c.n[kEmpty]) * static_cast<double>(c.n[kEmpty]) / timed / 1000;
    }
    snprintf(b, sizeof(b),
             "vert items %s: items=%.1f idle=%.1f read_items=%llu empty=%.1f%% draws=%llu empty_draws=%.1f%% again_3=%llu refilled_3=%.2f%% again_61=%llu refilled_61=%.2f%% us: empty=%.3f filled=%.3f idle=%.3f unknown=%.3f n=%llu/%llu/%llu/%llu checks=%llu against=%llu",
             i < kCols ? kColNames[i] : "all", static_cast<double>(c.items) / f, static_cast<double>(c.idle) / f, U(c.readItems), pct(c.emptyItems, c.readItems), U(c.draws), pct(c.emptyDraws, c.draws), U(c.was[0]),
             pct(c.refilled[0], c.was[0]), U(c.was[1]), pct(c.refilled[1], c.was[1]), mean(c.ticks[kEmpty], c.n[kEmpty]), mean(c.ticks[kFilled], c.n[kFilled]), mean(c.ticks[kIdle], c.n[kIdle]), mean(c.ticks[kUnknown], c.n[kUnknown]),
             U(c.n[kEmpty]), U(c.n[kFilled]), U(c.n[kIdle]), U(c.n[kUnknown]), U(c.checks), U(c.against));
    out.push_back(b);
  }
  snprintf(b, sizeof(b),
           "vert items: v=1 sec=%.1f frames=%llu read_frames=%llu ms_frame=%.4f empty_ms_frame=%.4f lost=%llu not_copied=%llu odd=%llu outside=%llu faults=%llu bucket: checks=%llu both_empty=%llu both_filled=%llu wider=%llu against=%llu",
           sec, U(a.frames), U(a.readFrames), all, gain, U(a.lost), U(a.noCopy), U(a.odd), U(a.outside), U(a.fault), U(a.checks), U(a.bothEmpty), U(a.bothFilled), U(a.wider), U(a.against));
  out.insert(out.begin(), b);
  return out;
}
void Tick(bool want, int everySec, double tscHz) {  // once a second
  static bool in = false;
  static ULONGLONG last = 0, retry = 0;
  static std::string said;
  const ULONGLONG now = GetTickCount64();
  if (!want) {
    if (in || g_leaving) {
      dpass::g_users.fetch_and(~dpass::kUserVert);
      if (Uninstall()) Log("vert items: off");
    }
    in = false, retry = 0, said.clear();
    return;
  }
  if (!in) {
    if (now < retry) return;
    const std::string why = Install();
    if (!why.empty()) {
      if (why != said) Log("vert items: not installed: %s (retried every 10 s)", why.c_str());
      said = why, retry = now + 10000;
      return;
    }
    dpass::g_users.fetch_or(dpass::kUserVert);
    in = true, last = now, said.clear();
    Log("vert items: on, measure only (every %d s; 2 frames in 64 read; timer floor %.1f ns)", everySec, tscHz > 0 ? g_floorTicks * 1e9 / tscHz : 0.0);
    return;
  }
  if (!vslot::Held()) {
    Log("vert items: the slot was taken by another part, or the terrain is gone: out, tried again");
    dpass::g_users.fetch_and(~dpass::kUserVert);
    Uninstall();
    in = false, retry = now + 10000;
    return;
  }
  if (g_swapDone.load(std::memory_order_acquire)) {
    for (const std::string& l : Lines(g_taken, static_cast<double>(now - last) / 1000.0, tscHz, g_floorTicks)) Log("%s", l.c_str());
    g_swapReq.store(false, std::memory_order_release), g_swapDone.store(false, std::memory_order_release);
    last = now;
  } else if (!g_swapReq.load() && now - last >= static_cast<ULONGLONG>(everySec) * 1000) {
    g_swapReq.store(true, std::memory_order_release);
  }
}

}  // namespace vitem
