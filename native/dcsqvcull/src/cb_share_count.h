// [Suite] CbShareCount=1 (default 0, live, measure only; notes/cb-share.md, MEASUREMENTS Q62): how many of DCS's constant
// uploads repeat bytes already sent in the same frame, and what one upload costs inside DCS. Default 0: nothing installed.
//
// Seen: the uploads of FX Apply (dx11backend SPassBlock vt[13], found by fx_apply_count.h's resolver lever), render thread:
// a dirty buffer that is not user-managed is one UpdateSubresource of its whole size. In the two CPU captures of 2026-12-14
// that was 89-93 % of the time DCS spends in constant uploads. Not seen: DX11ConstantBuffer::update, maps, our own uploads.
//
// Frames in turn, of 16: two are hashed, one is timed, thirteen pass (one flag and one frame-number test per Apply).
//   hashed  before DCS's Apply the bytes of each buffer it will upload are hashed into a table of this frame: a repeat has
//           the same bytes and size as an earlier upload of the frame, whatever the buffer. "own": equal to the buffer's
//           own last upload seen here. The time this takes is ours and is printed (self_ms).
//   timed   only the clock around each upload: UpdateSubresource's entry in the context's table is a timer for the length
//           of one Apply, then DCS's (or the hook that was there) again. d3d11 can write its own entry back inside the
//           Apply; the upload count then differs from the buffers found dirty and that Apply is left out (lost). Skipped
//           while fixation depth holds the same entry (armed). The clock's own cost is taken off.
// Every call goes to d3d11 unchanged. Our reads of DCS's effect objects are the ones Apply makes next (guarded).
//
// The slot of Apply is taken only when it holds DCS's own function: not with [D3D] FxApplySkip, nor with the terrain
// census ([TerrainHold]), which hooks the same slot on its branch; whoever is second waits.
// Included once from main.cpp (main/features.inc) after fx_skip.h and fixation_depth.h, inside its anonymous namespace.
#pragma once

namespace cbshare {

constexpr int kMaxUp = 64, kTable = 1 << 15, kLast = 1 << 13, kSizes = 6, kBins = 80, kUsSlot = 48;
constexpr double kBinNs = 5.0, kHitNs = 22.0;  // a hit's own cost in tools/cb_share_bench (arm prechk)
const uint32_t kSizeTop[kSizes] = {64, 256, 512, 1024, 4096, ~0u};

enum Kind { kPass, kHash, kTime };
inline Kind KindOf(uint64_t frame) {
  const uint64_t m = frame & 15;
  return m == 3 || m == 11 ? kHash : m == 7 ? kTime : kPass;
}

struct Up {
  void* cb;
  const uint8_t* bytes;
  uint32_t size;
};
struct Acc {
  uint64_t hashFrames = 0, uploads = 0, bytes = 0, repeats = 0, repeatBytes = 0, own = 0, sizes[kSizes] = {}, full = 0;
  uint64_t unread = 0, selfTicks = 0;
  uint64_t timeFrames = 0, timeUploads = 0, timed = 0, ticks = 0, hist[kBins] = {}, lost = 0, armed = 0;
};

inline uint64_t HashBytes(const uint8_t* p, uint32_t n) {
  uint64_t h = 0x9e3779b97f4a7c15ull ^ n;
  auto mix = [&h](uint64_t v) {
    uint64_t hi;
    const uint64_t lo = _umul128(h ^ v, 0xbf58476d1ce4e5b9ull, &hi);
    h = lo ^ hi ^ (v * 0x94d049bb133111ebull);
  };
  uint32_t i = 0;
  for (; i + 8 <= n; i += 8) {
    uint64_t v;
    memcpy(&v, p + i, 8);
    mix(v);
  }
  if (i < n) {
    uint64_t v = 0;
    memcpy(&v, p + i, n - i);
    mix(v);
  }
  return h ? h : 1;
}

// The contents of one frame. True: seen before in this frame. Full: counted, the content is then not known (a lower count).
struct Seen {
  struct E {
    uint64_t h;
    uint32_t gen, size;
  };
  std::vector<E> e;
  uint32_t gen = 0, n = 0;
  void NewFrame() {
    if (e.empty()) e.resize(kTable);
    if (++gen == 0) std::fill(e.begin(), e.end(), E{}), gen = 1;
    n = 0;
  }
  bool Put(uint64_t h, uint32_t size, bool* full) {
    for (uint32_t i = static_cast<uint32_t>(h) & (kTable - 1);; i = (i + 1) & (kTable - 1)) {
      E& x = e[i];
      if (x.gen != gen) {
        if (n >= kTable * 3 / 4) return *full = true, false;
        x = {h, gen, size}, ++n;
        return false;
      }
      if (x.h == h && x.size == size) return true;
    }
  }
};

// The buffers this Apply will upload, as ApplyShaderBlock walks them (layout: fx_apply_count.h). -1: more than kMaxUp.
int ScanRaw(const uint8_t* pass, Up* out) {
  void* seen[kMaxUp];
  int nSeen = 0, n = 0;
  auto add = [&](void* p) {
    for (int i = 0; i < nSeen; ++i)
      if (seen[i] == p) return true;
    if (nSeen == kMaxUp) return false;
    seen[nSeen++] = p;
    const auto* cb = static_cast<const uint8_t*>(p);
    const uint8_t flags = cb[0x5c];
    if ((flags & 1) && !(flags & 0x80))
      out[n++] = {p, *reinterpret_cast<uint8_t* const*>(cb + 0x20), *reinterpret_cast<const uint32_t*>(cb + 0x28)};
    return true;
  };
  for (int s : fxapply::kApplyOrder) {
    const auto* blk = *reinterpret_cast<uint8_t* const*>(pass + fxapply::kStageOff[s]);
    if (!blk) continue;
    const uint32_t deps = *reinterpret_cast<const uint32_t*>(blk + 0x20);
    const auto* dep = *reinterpret_cast<uint8_t* const*>(blk + 0x28);
    for (uint32_t d = 0; d < deps; ++d, dep += 0x20) {
      void** cbs = *reinterpret_cast<void** const*>(dep + 8);
      for (uint32_t i = 0; i < *reinterpret_cast<const uint32_t*>(dep + 4); ++i)
        if (cbs[i] && !add(cbs[i])) return -1;
    }
    void** tb = *reinterpret_cast<void** const*>(blk + 0x78);
    for (uint32_t i = 0; i < *reinterpret_cast<const uint32_t*>(blk + 0x70); ++i)
      if (tb[i] && !add(tb[i])) return -1;
  }
  return n;
}
int Scan(const uint8_t* pass, Up* out) {
  __try {
    return ScanRaw(pass, out);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}
bool HashGuarded(const Up& u, uint64_t* h) {
  __try {
    *h = HashBytes(u.bytes, u.size);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

std::atomic<bool> g_on{false};
std::atomic<int> g_busy{0};
fxapply::Fn g_orig = nullptr;
void** g_slot = nullptr;
DWORD g_rt = 0;
double g_floorTicks = 0;
// render thread
Acc g_acc;
Seen g_seen;
std::unordered_map<void*, uint64_t> g_last;  // buffer -> content of its last upload in a hashed frame
uint64_t g_frame = ~0ull;
Kind g_kind = kPass;
using UsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);
UsFn g_fwd = nullptr;
uint64_t g_t[kMaxUp];
int g_nt = 0;
// worker handshake (as terrain_items.h)
std::atomic<bool> g_swapReq{false}, g_swapDone{false};
Acc g_taken;

void NewFrame(uint64_t fc) {
  if (g_swapReq.load(std::memory_order_acquire) && !g_swapDone.load(std::memory_order_relaxed)) {
    g_taken = g_acc;
    g_acc = Acc{};
    g_swapDone.store(true, std::memory_order_release);
  }
  g_frame = fc;
  g_kind = KindOf(fc);
  if (g_kind == kHash) g_seen.NewFrame(), ++g_acc.hashFrames;
  if (g_kind == kTime) ++g_acc.timeFrames;
}

void CountHash(const uint8_t* pass) {
  const uint64_t t0 = __rdtsc();
  Up up[kMaxUp];
  const int n = Scan(pass, up);
  if (n < 0) ++g_acc.unread;
  for (int i = 0; i < n; ++i) {
    const Up& u = up[i];
    uint64_t h = 0;
    ++g_acc.uploads, g_acc.bytes += u.size;
    int c = 0;
    while (u.size > kSizeTop[c]) ++c;
    ++g_acc.sizes[c];
    if (!u.bytes || !HashGuarded(u, &h)) {
      ++g_acc.unread;
      continue;
    }
    bool full = false;
    if (g_seen.Put(h, u.size, &full)) ++g_acc.repeats, g_acc.repeatBytes += u.size;
    g_acc.full += full;
    if (g_last.size() > kLast) g_last.clear();
    uint64_t& last = g_last[u.cb];
    g_acc.own += last == h;
    last = h;
  }
  g_acc.selfTicks += __rdtsc() - t0;
}

void STDMETHODCALLTYPE Timer(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, const D3D11_BOX* b, const void* p, UINT rp,
                             UINT dp) {
  const UsFn fwd = g_fwd;
  const uint64_t t0 = __rdtsc();
  fwd(c, r, sub, b, p, rp, dp);
  const uint64_t dt = __rdtsc() - t0;
  if (GetCurrentThreadId() != g_rt) return;
  if (g_nt < kMaxUp) g_t[g_nt] = dt;
  ++g_nt;
}

uint64_t TimedApply(uint8_t* pass, uint64_t flags, void* ctx, uint64_t rs, double tscHz) {
  Up up[kMaxUp];
  const int n = Scan(pass, up);
  if (n <= 0 || !ctx) {
    g_acc.unread += n < 0;
    return g_orig(pass, flags, ctx, rs);
  }
  g_acc.timeUploads += static_cast<uint64_t>(n);
  if (fixdepth::g_usArmed) {
    g_acc.armed += static_cast<uint64_t>(n);
    return g_orig(pass, flags, ctx, rs);
  }
  void** slot = *static_cast<void***>(ctx) + kUsSlot;
  g_fwd = reinterpret_cast<UsFn>(*slot);
  g_nt = 0;
  fixdepth::FdWriteSlot(slot, reinterpret_cast<void*>(&Timer));
  const uint64_t r = g_orig(pass, flags, ctx, rs);
  if (*slot == reinterpret_cast<void*>(&Timer)) fixdepth::FdWriteSlot(slot, reinterpret_cast<void*>(g_fwd));
  if (g_nt != n) {
    g_acc.lost += static_cast<uint64_t>(n);
    return r;
  }
  for (int i = 0; i < n; ++i) {
    ++g_acc.timed, g_acc.ticks += g_t[i];
    const double ns = tscHz > 0 ? (static_cast<double>(g_t[i]) - g_floorTicks) * 1e9 / tscHz : 0;
    const int bin = static_cast<int>(ns / kBinNs);
    ++g_acc.hist[bin < 0 ? 0 : bin >= kBins ? kBins - 1 : bin];
  }
  return r;
}

double g_tsc = 0;
uint64_t __fastcall Hook(uint8_t* pass, uint64_t flags, void* ctx, uint64_t rs) {
  if (!g_on.load(std::memory_order_relaxed) || GetCurrentThreadId() != g_rt) return g_orig(pass, flags, ctx, rs);
  const uint64_t fc = perfgov::g_frames.load(std::memory_order_relaxed);
  if (fc == g_frame && g_kind == kPass) return g_orig(pass, flags, ctx, rs);
  g_busy.fetch_add(1);
  if (fc != g_frame) NewFrame(fc);
  uint64_t r;
  if (g_kind == kTime) {
    r = TimedApply(pass, flags, ctx, rs, g_tsc);
  } else {
    if (g_kind == kHash) CountHash(pass);
    r = g_orig(pass, flags, ctx, rs);
  }
  g_busy.fetch_sub(1);
  return r;
}

inline double HistQ(const Acc& a, double q) {  // ns, the middle of the bin holding quantile q
  if (!a.timed) return 0;
  const uint64_t want = static_cast<uint64_t>(q * static_cast<double>(a.timed - 1)) + 1;
  uint64_t run = 0;
  for (int b = 0; b < kBins; ++b)
    if ((run += a.hist[b]) >= want) return (b + 0.5) * kBinNs;
  return kBins * kBinNs;
}
// "cb share: ..." and "cb share time: ...". net_ms = repeats a frame x (mean ns - 22), the figure of Q62's rule.
inline std::vector<std::string> FormatLines(const Acc& a, double sec, double tscHz, double floorTicks) {
  const double f = a.hashFrames ? static_cast<double>(a.hashFrames) : 1, tf = a.timeFrames ? static_cast<double>(a.timeFrames) : 1;
  const double ns = tscHz > 0 ? 1e9 / tscHz : 0;
  const double mean = a.timed ? (static_cast<double>(a.ticks) / static_cast<double>(a.timed) - floorTicks) * ns : 0;
  std::vector<std::string> out;
  char b[640];
  snprintf(b, sizeof(b),
           "cb share: sec=%.1f hash_frames=%llu uploads=%.1f kb=%.1f repeats=%.1f repeat_kb=%.1f own=%.1f "
           "le64=%.1f le256=%.1f le512=%.1f le1024=%.1f le4096=%.1f more=%.1f table_full=%llu unread=%llu self_ms=%.3f",
           sec, static_cast<unsigned long long>(a.hashFrames), a.uploads / f, a.bytes / f / 1024, a.repeats / f,
           a.repeatBytes / f / 1024, a.own / f, a.sizes[0] / f, a.sizes[1] / f, a.sizes[2] / f, a.sizes[3] / f, a.sizes[4] / f,
           a.sizes[5] / f, static_cast<unsigned long long>(a.full), static_cast<unsigned long long>(a.unread),
           a.selfTicks * ns / 1e6 / f);
  out.push_back(b);
  snprintf(b, sizeof(b),
           "cb share time: time_frames=%llu uploads=%.1f timed=%llu lost=%llu armed=%llu ns_mean=%.1f ns_p50=%.1f ns_p90=%.1f "
           "clock_ns=%.1f upload_ms=%.3f net_ms=%.3f",
           static_cast<unsigned long long>(a.timeFrames), a.timeUploads / tf, static_cast<unsigned long long>(a.timed),
           static_cast<unsigned long long>(a.lost), static_cast<unsigned long long>(a.armed), mean, HistQ(a, .5), HistQ(a, .9),
           floorTicks * ns, a.uploads / f * mean / 1e6, a.timed ? a.repeats / f * (mean - kHitNs) / 1e6 : 0.0);
  out.push_back(b);
  return out;
}

std::string Install(double tscHz) {
  auto* dx = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"dx11backend.dll"));
  if (!dx) return "dx11backend.dll not loaded";
  resolve::Grant slot;
  if (const char* why = fxapply::Check(dx, &slot)) return why;
  g_slot = reinterpret_cast<void**>(slot.data());
  if (*g_slot != SlotOriginal(g_slot)) return g_slot = nullptr, "FX Apply is hooked already";
  g_rt = ptiming::g_topTid.load();
  if (!g_rt) return g_slot = nullptr, "render thread not known yet";
  g_orig = reinterpret_cast<fxapply::Fn>(*g_slot);
  g_tsc = tscHz;
  g_floorTicks = titem::TimerFloorTicks();
  g_acc = Acc{};
  g_last.clear();
  g_frame = ~0ull;
  resolve::ledger::Register(slot);
  if (!resolve::ledger::HookSlot(slot, reinterpret_cast<void*>(&Hook), nullptr)) return g_slot = nullptr, "the slot could not be written";
  g_on = true;
  return "";
}
void Uninstall() {
  g_on = false;
  if (!g_slot) return;
  UnhookSlot(g_slot, reinterpret_cast<void*>(g_orig));
  g_slot = nullptr;
  for (int i = 0; i < 500 && g_busy.load(); ++i) Sleep(1);
  Sleep(20);  // a thread between the slot read and g_busy's increment
  g_swapReq = g_swapDone = false;
}

// Worker, once a second.
void Tick(bool want, double tscHz) {
  static ULONGLONG last = 0, retry = 0;
  static std::string said;
  const ULONGLONG now = GetTickCount64();
  if (!want) {
    if (g_slot) Uninstall(), Log("cb share: off");
    said.clear(), retry = 0;
    return;
  }
  if (!g_slot) {
    if (now < retry) return;
    const std::string why = Install(tscHz);
    if (why.empty())
      Log("cb share: on (FX Apply uploads on the render thread; of 16 frames 2 hashed, 1 timed; lines every 10 s)"), last = now;
    else if (why != said)
      Log("cb share: not installed: %s (retried every 10 s)", why.c_str());
    said = why, retry = now + 10000;
    return;
  }
  if (g_swapDone.load(std::memory_order_acquire)) {
    for (const std::string& l : FormatLines(g_taken, (now - last) / 1000.0, g_tsc, g_floorTicks)) Log("%s", l.c_str());
    last = now;
    g_swapReq.store(false, std::memory_order_release);
    g_swapDone.store(false, std::memory_order_release);
  } else if (!g_swapReq.load() && now - last >= 10000) {
    g_swapReq.store(true, std::memory_order_release);
  }
}

}  // namespace cbshare
