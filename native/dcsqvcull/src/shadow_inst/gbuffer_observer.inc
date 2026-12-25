// The G-buffer observer; the texture counter ([Suite] GBufferTexCount)
// Part of shadow_inst.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// G-buffer observer (R13): NGModel SceneRenderable (vtable 0x59810) vt[1]
// 0x44350, hooked once by gb_count.h, which calls this before the original.
// 0x44350 calls mat->vt[4] = ModelMaterialMT::draw 0x16140(mat, item, &vec,
// pass = [r+0x60], mesh [item+0xc0], mesh2 [item+0xc8], &ctx = r+0x64,
// &size = r+0x6c) [V]. The technique and pass index it then selects are
// mirrored below for the log (and for stage 2's planner) [V, hash-checked]:
//  - pass 4..13: jump table 0x1647c. 4 normal_ir P0, 6 normal_sat P0,
//    7 normal_map P0, 8 flat_shadow (flat_shadow_transparent when
//    props+0x33) with mesh2, pass index = 1.0f > [[item+0x50]+0x18] (FLIR),
//    10 radar (every pass, if mat+0x220 != -1), 11 impostor P0, 13
//    cockpit_cubemap P0 if opaque, 9 and 12 nothing; 5 goes to 0x15e20.
//  - other passes: 0x15e20. Opaque pass 1 = P0 (deferred_ps_c, the G-buffer);
//    otherwise ecx = ctx[1] ? e|1 : e with e = (ctx[0] && ctx[4]&1) ? 2 : 0,
//    and with props+0x12d: ecx = (pass == 3), or -1 outside the cockpit.
//    Cockpit (ctx[0]): normal_cockpit P(ecx+1); else normal P0/P1/P2 for
//    ecx -1/0/1.
// Technique slot i = handle at mat+0x1d8 + 8i (names: NGModel .data 0x70640).
// ---------------------------------------------------------------------------

constexpr uint32_t kSceneRenderable = 0x44350, kSceneRenderableEnd = 0x443dc;
constexpr uint64_t kSceneRenderableHash = 0x48801b542c9549beull;
// [Model] PlainTriangleCounter (alloc_slab.h's tricount) rewrites the LOCK prefix of the counter add at 0x44371,
// inside this range, from F0 to 3E, and it is applied at the ini load, before the G-buffer part installs: the hash
// above then never matched in a flight and the selection mirror stayed off (round-2 log sweep: "failed: SceneRenderable
// code hash" in every flight since the counter went on). The prefix byte is read as the analysed F0 for the check.
constexpr uint32_t kSceneRenderableTriPrefix = 0x44371;
inline ngb::Code SceneRenderableRange(const uint8_t* ng) {
  return ngb::Range(ng, kSceneRenderable, kSceneRenderableEnd, kSceneRenderableHash);
}
inline bool SceneRenderableBytesMatch(uint8_t (&copy)[kSceneRenderableEnd - kSceneRenderable],
                                      const ngb::Code& range) {
  if (range.end32 - range.begin32 != sizeof(copy)) return false;
  uint8_t& prefix = copy[kSceneRenderableTriPrefix - kSceneRenderable];
  if (prefix != 0xF0 && prefix != 0x3E) return false;
  prefix = 0xF0;
  return shadowtex::Fnv(copy, sizeof(copy)) == range.hash32;
}
// SceneRenderable vt[1] by content (update-robust S1, ng_build.h): its vtable by RTTI, the function by its extent and
// masked hash wherever this build has it, the counter add's prefix extracted (F0, or 3E once PlainTriangleCounter
// applied). SceneRenderableBytesMatch above stays the byte-level statement of the same rule on the analysed image.
inline bool SceneRenderableIs(uint8_t* ng) { return ng && ngb::Ready(ng, resolve::gen::kLeverGbCount); }
constexpr uint32_t kModelDraw = 0x16140;  // ModelMaterialMT vt[4]
constexpr uint32_t kSelCode = 0x15fd1, kSelCodeEnd = 0x16134;  // 0x15e20's selection + its jump table
constexpr uint64_t kSelCodeHash = 0x1675bab468ed1984ull;
constexpr uint32_t kDrawDispatch = 0x161e5, kDrawDispatchEnd = 0x16301;  // 0x16140's switch, passes 4, 6, 7, 8
constexpr uint64_t kDrawDispatchHash = 0xeb2115bc10a89889ull;
constexpr uint32_t kDrawTable = 0x1647c, kDrawTableEnd = 0x164a4;
constexpr uint64_t kDrawTableHash = 0x24760084557e75b3ull;
constexpr uint32_t kFlirThreshold = 0x57df8;  // float (1.0)
constexpr int kNoDraw = 13, kWaterMask = 14;  // report indices; keep the original no-draw counter
constexpr int kSelSlots = kWaterMask + 1;
constexpr int kSelPassIdx = 17;               // pass index 0..15, 16 = every pass (radar)
constexpr int kSelModelPasses = 16;
constexpr const char* kTechSlotName[kSelSlots] = {"normal",
                                                  "normal_cockpit",
                                                  "normal_map",
                                                  "normal_sat",
                                                  "normal_ir",
                                                  "flat_shadow",
                                                  "flat_shadow_transparent",
                                                  "lockon_shadows",
                                                  "lockon_shadows_transparent",
                                                  "radar",
                                                  "impostor",
                                                  "cockpit_glass_uv",
                                                  "cockpit_cubemap",
                                                  "(no draw)",
                                                  "water_mask"};

struct Selection {
  int slot, pass;
};
// Pure mirror of the selection (see above).
inline Selection SelectTechPass(uint32_t pass, uint8_t transparent, uint8_t p12d, uint8_t c0, uint8_t c1, uint8_t c4,
                                float flir, float threshold, bool radarValid) {
  switch (pass) {
    case 4: return {4, 0};
    case 6: return {3, 0};
    case 7: return {2, 0};
    case 8: return {transparent ? 6 : 5, threshold > flir ? 1 : 0};
    case 9: case 12: return {13, 0};
    case 10: return radarValid ? Selection{9, 16} : Selection{13, 0};
    case 11: return {10, 0};
    case 13: return transparent ? Selection{13, 0} : Selection{12, 0};
    default: break;
  }
  int ecx = -1;
  if (!(pass == 1 && !transparent)) {
    const int e = c0 && (c4 & 1) ? 2 : 0;
    ecx = c1 ? (e | 1) : e;
    if (p12d) {
      ecx = pass == 3 ? 1 : 0;
      if (!c0) ecx = -1;
    }
  }
  if (c0) {
    const unsigned idx = static_cast<unsigned>(ecx + 1);
    return {1, idx <= 8 ? static_cast<int>(idx) : 0};
  }
  return {0, ecx == 0 ? 1 : ecx == 1 ? 2 : 0};
}

std::atomic<uint32_t> g_sel[kSelModelPasses][kSelSlots][kSelPassIdx];
std::atomic<uint64_t> g_selOther{0};
bool g_selOk = false;  // the mirrored code matched its hashes
float g_flirThreshold = 1.0f;

// Small RT 2, kSr2ObsLane (config.inc): GbObserver runs for every model item DCS draws through SceneRenderable vt[1]
// (thousands per frame on the render thread; recorder and DCS helper threads too). Its in-flight count (Shutdown's
// drain) and its selection counters were two or three locked adds on shared atomics per item. With the bit clear each
// thread counts on a lane of its own (one writer: a plain load and store, no lock prefix). Every count is the same:
// readers sum the shared atomics and the lanes (SelCount, ObsInFlight). The drain stays exact by the asymmetric
// Dekker pattern: a thread stores its lane's enter count, then reads g_stop (a compiler fence keeps that order; the
// CPU may still hold the store in its store buffer); Shutdown stores g_stop (seq_cst), calls FlushProcessWriteBuffers
// (every processor running a thread of the process is interrupted and drains its store buffer: an enter that came
// before a g_stop read that saw false is visible after it; a read after it sees true), then reads the lanes, exits
// before enters (never undercounting). More threads than lanes: the rest take the shared path as before.
constexpr int kObsLanes = 8;
#pragma warning(push)
#pragma warning(disable : 4324)  // padded to a cache line on purpose
struct alignas(64) ObsLane {
  std::atomic<uint64_t> enter{0}, exit{0};  // the in-flight count: enter - exit
  std::atomic<uint64_t> ticks{0}, calls{0};  // [D3D] SmallRt2Timing (TSC ticks inside GbObserver)
  std::atomic<DWORD> tid{0};                 // the owning thread (the report names the render thread's lane)
  std::atomic<uint64_t> selOther{0};
  std::atomic<uint32_t> sel[kSelModelPasses][kSelSlots][kSelPassIdx];
};
#pragma warning(pop)
ObsLane g_obsLanes[kObsLanes];
std::atomic<int> g_obsLaneNext{0};
thread_local int t_obsLane = -1;  // this thread's lane index; -1 not asked yet, -2 none left (shared path)
// The calling thread's lane (assigned at its first call with the bit clear), or null.
inline ObsLane* ObsLaneOfThread() {
  const int ix = t_obsLane;
  if (ix >= 0) return &g_obsLanes[ix];
  if (ix == -2) return nullptr;
  const int k = g_obsLaneNext.fetch_add(1);  // once per thread
  if (k >= kObsLanes) {
    t_obsLane = -2;
    return nullptr;
  }
  g_obsLanes[k].tid.store(GetCurrentThreadId(), std::memory_order_relaxed);
  t_obsLane = k;
  return &g_obsLanes[k];
}
template <class T>
inline void LaneAdd(std::atomic<T>& c, T n = 1) {
  c.store(c.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
}
// Threads inside GbObserver on a lane (Shutdown: after FlushProcessWriteBuffers).
inline uint64_t ObsLanesInFlight() {
  uint64_t e = 0, c = 0;
  for (const ObsLane& l : g_obsLanes) e += l.exit.load(std::memory_order_acquire);
  for (const ObsLane& l : g_obsLanes) c += l.enter.load(std::memory_order_acquire);
  return c > e ? c - e : 0;
}
// The selection counts since the suite's reset: the shared counter plus every lane's, minus the lanes' values at the
// reset (a lane has one writer: no other thread zeroes it).
uint64_t g_selLaneBase[kSelModelPasses][kSelSlots][kSelPassIdx];
uint64_t g_selOtherLaneBase = 0;
inline uint64_t SelLanes(int p, int t, int i) {
  uint64_t n = 0;
  for (const ObsLane& l : g_obsLanes) n += l.sel[p][t][i].load(std::memory_order_relaxed);
  return n;
}
inline uint64_t SelOtherLanes() {
  uint64_t n = 0;
  for (const ObsLane& l : g_obsLanes) n += l.selOther.load(std::memory_order_relaxed);
  return n;
}
inline void SelReset() {
  for (auto& a : g_sel)
    for (auto& b : a)
      for (auto& c : b) c.store(0);
  g_selOther = 0;
  for (int p = 0; p < kSelModelPasses; ++p)
    for (int t = 0; t < kSelSlots; ++t)
      for (int i = 0; i < kSelPassIdx; ++i) g_selLaneBase[p][t][i] = SelLanes(p, t, i);
  g_selOtherLaneBase = SelOtherLanes();
}
inline uint64_t SelCount(int p, int t, int i) {
  return g_sel[p][t][i].load() + SelLanes(p, t, i) - g_selLaneBase[p][t][i];
}
inline uint64_t SelOtherCount() { return g_selOther.load() + SelOtherLanes() - g_selOtherLaneBase; }

Selection SelectionOf(uint8_t* r, uint8_t* item, uint8_t* mat,
                      int build = ngb::g_build.load(std::memory_order_relaxed)) {
  const uint32_t pass = *reinterpret_cast<uint32_t*>(r + 0x60);
  if (pass == 14 && build == ngb::k2932) {
    const int64_t waterMask = *reinterpret_cast<const int64_t*>(mat + 0x240);
    return waterMask == -1 ? Selection{kNoDraw, 0} : Selection{kWaterMask, 16};
  }
  const uint8_t* props = *reinterpret_cast<uint8_t**>(mat + 0x28);
  float flir = 0;
  if (pass == 8) {
    const uint8_t* q = *reinterpret_cast<uint8_t**>(item + 0x50);
    flir = q ? *reinterpret_cast<const float*>(q + 0x18) : 0.0f;
  }
  return SelectTechPass(pass, props[0x33], props[0x12d], r[0x64], r[0x65], r[0x68], flir, g_flirThreshold,
                        *reinterpret_cast<int64_t*>(mat + 0x220) != -1);
}

// lane: the calling thread's (small RT 2, kSr2ObsLane: a plain load and store), or null (the shared locked add).
void NoteSelectionGuarded(uint8_t* r, uint8_t* item, uint8_t* mat, ObsLane* lane) {
  __try {
    const uint32_t pass = *reinterpret_cast<uint32_t*>(r + 0x60);
    const Selection sel = SelectionOf(r, item, mat);
    if (pass < kSelModelPasses) {
      if (lane)
        LaneAdd(lane->sel[pass][sel.slot][sel.pass], 1u);
      else
        g_sel[pass][sel.slot][sel.pass].fetch_add(1, std::memory_order_relaxed);
    } else {
      if (lane)
        LaneAdd<uint64_t>(lane->selOther, 1);
      else
        g_selOther.fetch_add(1, std::memory_order_relaxed);
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

// ---------------------------------------------------------------------------
// R14 lead 3 (G1) counter, measurement only ([Suite] GBufferTexCount).
// Per G-buffer ModelMaterialMT draw (model pass 1, opaque, outside the
// cockpit: technique [mat+0x1d8] P0, the deferred normal* pass [V 0x15e20];
// cross-checked with the selection mirror when it is verified): the
// material's bound texture handles, mat+0x240+8i for i < [mat+0x2d8] with
// handle != -1 (0xcf80 sets each through DX11Shader slot 26 on every slot-4
// call), and how many of them name an effect variable that no stage of that
// technique pass reads in our (a) compile of the shader's key
// (GbPassReadTextures). Live parameter records are matched by name exactly as
// shadow_tex.h's masks (MapRecords: every live record name must be a variable
// of (a); a record is read when a binding NameRefers to it). A draw whose key
// is not compiled/published yet, or whose records do not map, counts its sets
// as unknown. Runs in GbObserver, before the original draw (it reads the
// material and the shader's records only, which that draw does not change).
// One thread counts (the first that calls; the G-buffer items run on the
// render thread); items seen on other threads are only tallied. No DCS state
// is written.
// ---------------------------------------------------------------------------

constexpr uint32_t kTexCountMaxHandles = 64;

struct TexCountMask {
  shadowtex::MaskEntry e;          // read bit per live parameter record; state 1 usable, -1 unknown
  std::vector<std::string> names;  // live record names (copied), for the per-variable counts
  std::string why;                 // state -1: why
};
struct TexCountTotals {
  uint64_t draws = 0, sets = 0, unread = 0, unknownSets = 0, unknownDraws = 0;
  uint64_t cockpit = 0, selMismatch = 0;
};
std::atomic<bool> g_texCountOn{false};
std::atomic<int> g_inTexCount{0};
std::atomic<DWORD> g_texCountThread{0};
std::atomic<uint64_t> g_texCountOtherThread{0};
// Counting thread only while g_texCountOn; the suite phase reads and clears
// them after g_inTexCount dropped to 0.
TexCountTotals g_tc;
std::unordered_map<const MapEntry*, TexCountMask*> g_tcMasks;
std::vector<TexCountMask*> g_tcOldMasks;                            // replaced (records moved); freed with the rest
std::unordered_map<const std::string*, uint64_t> g_tcUnreadByName;  // key: an element of some TexCountMask::names
std::unordered_map<const char*, uint64_t> g_tcUnknownWhy;          // reason (literal or TexCountMask::why) -> sets

struct TexCountDraw {
  uint8_t* shader;
  uint64_t tech;
  uint32_t n, extra;  // handles != -1 kept in h; extra: those past kTexCountMaxHandles
  bool dx;
  int64_t h[kTexCountMaxHandles];
};

// 0: not a G-buffer ModelMaterialMT draw; 1: counted; 2: cockpit; 3: the
// selection mirror disagrees. Plain C: runs under __try.
int ReadTexCountDrawRaw(uint8_t* r, TexCountDraw& d) {
  if (*reinterpret_cast<uint32_t*>(r + 0x60) != 1) return 0;
  uint8_t* item = *reinterpret_cast<uint8_t**>(r + 0x10);
  uint8_t* mat = item ? *reinterpret_cast<uint8_t**>(item + 0x10) : nullptr;
  if (!mat || *reinterpret_cast<void**>(mat) != g_modelVtbl) return 0;
  const uint8_t* props = *reinterpret_cast<uint8_t**>(mat + 0x28);
  if (props[0x33]) return 0;  // transparent: forward passes of normal*
  if (r[0x64]) return 2;      // cockpit: normal_cockpit*
  if (g_selOk) {
    const Selection s = SelectionOf(r, item, mat);
    if (s.slot != 0 || s.pass != 0) return 3;
  }
  d.shader = *reinterpret_cast<uint8_t**>(mat + 0x30);
  d.dx = d.shader && *reinterpret_cast<void**>(d.shader) == g_shaderVtbl;
  d.tech = *reinterpret_cast<uint64_t*>(mat + 0x1d8);
  d.n = d.extra = 0;
  const uint32_t n = ngb::TexN(mat);
  for (uint32_t i = 0; i < n; ++i) {
    const int64_t h = ngb::Tex(mat)[i];
    if (h == -1) continue;
    if (d.n < kTexCountMaxHandles)
      d.h[d.n++] = h;
    else
      ++d.extra;
  }
  return 1;
}

int ReadTexCountDrawGuarded(uint8_t* r, TexCountDraw& d) {
  __try {
    return ReadTexCountDrawRaw(r, d);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

const char* MapTexCountGuarded(shadowtex::MaskEntry& e, const char* const* bound, int nBound, const char* const* vars,
                               int nVars, uint32_t* bad) {
  __try {
    return shadowtex::MapRecords(e, bound, nBound, vars, nVars, bad);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return "access violation while reading the parameter records";
  }
}

// Name of live parameter record i (0x50 bytes, name at +0x30), "" if none.
bool CopyRecordNameGuarded(const uint8_t* recBegin, uint32_t i, char* out, size_t cap) {
  __try {
    const char* n = *reinterpret_cast<const char* const*>(recBegin + static_cast<uint64_t>(i) * 0x50 + 0x30);
    size_t k = 0;
    if (n)
      for (; k + 1 < cap && n[k]; ++k) out[k] = n[k];
    out[k] = 0;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    out[0] = 0;
    return false;
  }
}

// The read mask of (shader, normal* P0) for this map entry: cached, else
// built from GbPassReadTextures. nullptr while the key's read set is pending.
TexCountMask* TexCountMaskFor(const MapEntry* me, uint8_t* shader, uint64_t tech) {
  void* recBegin = *reinterpret_cast<void**>(shader + 0xc8);
  void* recEnd = *reinterpret_cast<void**>(shader + 0xd0);
  auto it = g_tcMasks.find(me);
  if (it != g_tcMasks.end() && it->second->e.recBegin == recBegin && it->second->e.recEnd == recEnd)
    return it->second;
  std::vector<std::string> bound, vars;
  std::string why;
  const int st = GbPassReadTextures(shader, tech, 0, &bound, &vars, &why, nullptr);
  if (st == shadowtex::kReadsPending) return nullptr;
  auto* m = new TexCountMask;
  shadowtex::MaskEntry& e = m->e;
  e.effect = *reinterpret_cast<void**>(shader + 0x50);
  e.recBegin = recBegin;
  e.recEnd = recEnd;
  e.techBegin = *reinterpret_cast<void**>(shader + 0xb0);
  e.techA = e.techB = tech;
  const uint64_t span = static_cast<uint8_t*>(recEnd) - static_cast<uint8_t*>(recBegin);
  e.recCount = recBegin && recEnd > recBegin ? static_cast<uint32_t>(span / 0x50) : 0;
  if (st != shadowtex::kReadsReady) {
    m->why = why.empty() ? "gbuffer inst: read set not usable" : why;
  } else if (!recBegin || recEnd < recBegin || span % 0x50 != 0) {
    m->why = "parameter records at +0xc8 are not plausible";
  } else if (e.recCount > shadowtex::kMaxRecords) {
    m->why = "more than 512 parameter records";
  } else {
    std::vector<const char*> b, v;
    for (const std::string& n : bound) b.push_back(n.c_str());
    for (const std::string& n : vars) v.push_back(n.c_str());  // sorted: std::string order is strcmp order
    uint32_t bad = ~0u;
    if (const char* w = MapTexCountGuarded(e, b.data(), static_cast<int>(b.size()), v.data(),
                                           static_cast<int>(v.size()), &bad))
      m->why = w;
  }
  e.state = m->why.empty() ? 1 : -1;
  if (e.state > 0) {
    m->names.resize(e.recCount);
    char buf[256];
    for (uint32_t i = 0; i < e.recCount; ++i)
      if (CopyRecordNameGuarded(static_cast<const uint8_t*>(recBegin), i, buf, sizeof(buf))) m->names[i] = buf;
  }
  if (it != g_tcMasks.end()) {
    g_tcOldMasks.push_back(it->second);  // its names may be keys of g_tcUnreadByName
    it->second = m;
  } else {
    g_tcMasks[me] = m;
  }
  return m;
}

// One SceneRenderable item on the counting thread.
void TexCountNote(uint8_t* r) {
  TexCountDraw d;
  const int k = ReadTexCountDrawGuarded(r, d);
  if (k == 0) return;
  if (k == 2) {
    ++g_tc.cockpit;
    return;
  }
  if (k == 3) {
    ++g_tc.selMismatch;
    return;
  }
  ++g_tc.draws;
  const uint64_t sets = static_cast<uint64_t>(d.n) + d.extra;
  g_tc.sets += sets;
  if (!sets) return;
  const char* unknown = nullptr;
  TexCountMask* m = nullptr;
  if (!d.dx) {
    unknown = "not a DX11Shader";
  } else if (d.extra) {
    unknown = "more than 64 texture handles";
  } else {
    const MapEntry* me = FindEntry(d.shader, d.tech, 0);
    m = me ? TexCountMaskFor(me, d.shader, d.tech) : nullptr;
    if (!m)
      unknown = "key not compiled yet or failed (no published normal* P0 entry)";
    else if (m->e.state <= 0)
      unknown = m->why.c_str();
  }
  if (unknown) {
    g_tc.unknownSets += sets;
    ++g_tc.unknownDraws;
    g_tcUnknownWhy[unknown] += sets;
    return;
  }
  bool anyUnknown = false;
  for (uint32_t i = 0; i < d.n; ++i) {
    const int64_t h = d.h[i];
    if (h < 0 || static_cast<uint64_t>(h) >= m->e.recCount) {
      ++g_tc.unknownSets;
      ++g_tcUnknownWhy["handle outside the parameter records"];
      anyUnknown = true;
      continue;
    }
    if (shadowtex::Skippable(m->e, h)) {
      ++g_tc.unread;
      ++g_tcUnreadByName[&m->names[static_cast<size_t>(h)]];
    }
  }
  g_tc.unknownDraws += anyUnknown;
}

void TexCountObserve(uint8_t* r) {
  g_inTexCount.fetch_add(1);  // seq_cst: the phase clears g_texCountOn, then waits for 0
  if (g_texCountOn.load()) {
    DWORD expected = 0;
    const DWORD me = GetCurrentThreadId();
    if (g_texCountThread.compare_exchange_strong(expected, me) || expected == me)
      TexCountNote(r);
    else
      g_texCountOtherThread.fetch_add(1, std::memory_order_relaxed);
  }
  g_inTexCount.fetch_sub(1);
}

void TexCountClear() {
  for (auto& kv : g_tcMasks) delete kv.second;
  for (TexCountMask* m : g_tcOldMasks) delete m;
  g_tcMasks.clear();
  g_tcOldMasks.clear();
  g_tcUnreadByName.clear();
  g_tcUnknownWhy.clear();
  g_tc = TexCountTotals();
  g_texCountThread = 0;
  g_texCountOtherThread = 0;
}

// [D3D] PayloadLean kPlObserver: true while SuitePhaseGb measures the technique selections (their only reader).
std::atomic<bool> g_selCounting{false};

// Model passes whose shaders are G-buffer keys: 1 (G-buffer, opaque P0) and
// 2; both reach normal* / normal_cockpit* through 0x15e20.
// kPlObserver: the object's model pass is read first and an item of another pass is left there (nothing below would
// have used it but the selection counts, kept while the suite measures). The in-flight count stays around it all.
void GbObserver(void* self, void*) {
  // Small RT 2 (kSr2ObsLane): the thread's lane (see ObsLane), else the shared in-flight count as before.
  ObsLane* const lane = SmallRt(kSr2ObsLane) ? ObsLaneOfThread() : nullptr;
  const bool timing = srt2::Timing();
  const uint64_t t0 = timing ? __rdtsc() : 0;
  if (lane) {
    LaneAdd<uint64_t>(lane->enter, 1);
    std::atomic_signal_fence(std::memory_order_seq_cst);  // the store stays before g_stop's load (the CPU: Shutdown)
  } else {
    g_inObserver.fetch_add(1, std::memory_order_acquire);
  }
  if (!g_stop.load(std::memory_order_relaxed)) {
    if (g_texCountOn.load(std::memory_order_relaxed)) TexCountObserve(static_cast<uint8_t*>(self));
    if (g_collectGb.load(std::memory_order_relaxed)) {
      auto* r = static_cast<uint8_t*>(self);
      const bool lean = PayloadLean(kPlObserver);
      const bool count = g_selOk && (!lean || g_selCounting.load(std::memory_order_relaxed));
      const uint32_t pass = *reinterpret_cast<uint32_t*>(r + 0x60);
      const bool wanted = pass == 1 || pass == 2;
      uint8_t* item = wanted || count || !lean ? *reinterpret_cast<uint8_t**>(r + 0x10) : nullptr;
      uint8_t* mat = item ? *reinterpret_cast<uint8_t**>(item + 0x10) : nullptr;
      if (mat && *reinterpret_cast<void**>(mat) == g_modelVtbl) {
        if (count) NoteSelectionGuarded(r, item, mat, lane);
        if (wanted) Observe(mat, kKindGb);
        // A cockpit item (ctx byte 0): its shader again from this material when normal_cockpit* is not published
        // for it (the first material of the shader had no cockpit technique).
        if (pass == 1 && r[0x64]) Observe(mat, kKindGb, true);
      }
    }
    if (g_deviceSingleThreaded && g_pendingCount.load(std::memory_order_relaxed)) DrainCreates();
  }
  if (timing) {
    const uint64_t dt = __rdtsc() - t0;
    if (lane) {
      LaneAdd(lane->ticks, dt);
      LaneAdd<uint64_t>(lane->calls, 1);
    } else {
      srt2::g_obsSharedTicks.fetch_add(dt, std::memory_order_relaxed);
      srt2::g_obsSharedCalls.fetch_add(1, std::memory_order_relaxed);
    }
  }
  if (lane)
    lane->exit.store(lane->exit.load(std::memory_order_relaxed) + 1, std::memory_order_release);
  else
    g_inObserver.fetch_sub(1, std::memory_order_release);
}
