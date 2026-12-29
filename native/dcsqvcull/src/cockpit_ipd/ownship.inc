// The own aircraft's exterior model at the true eye ([Perception] CockpitTrueIpdOwnship)
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Own aircraft's exterior model at the true eye ([Perception] CockpitTrueIpdOwnship, default 0; stage 1)
// ---------------------------------------------------------------------------
// R31 R2 / R3: DCS draws the own aircraft's exterior model in the world passes, so with the cockpit at the true eye
// it stays at the boosted one: the AH-64D's CPG (its body is part of the exterior model AH-64D_bl2, argument 472)
// and the front seat's back float about 34 cm nearer than the cockpit around them at x1.4 (1.0-1.45 m away: 62-90
// arcmin of stereo error), and own wings / nose / probe seams shift at the sill.
// Stage 1: the exterior model instance is locked once (a mission's own aircraft), and every item of that instance
// is drawn from the true eye (the view's cockpit Dw / Dp) in the HMD views' world G-buffer (sm 0), decal (sm 3)
// and transparent (TransparentPass) passes: the reverse of the helmet switch. Everything else keeps DCS's camera.
//  - Lock (view 0's world G-buffer execution, render thread): the NGModel SceneRenderable item origins (sbPositions)
//    nearest DCS's eye midpoint, per model instance ([item+0x18]); models whose path names "cockpit" or "helmet"
//    are not candidates. The instance with the nearest origin within kOwnLockDist, at least kOwnLockMargin nearer
//    than any other instance, the same for kOwnLockFrames consecutive frames, is locked (logged with its path;
//    a refusal is logged too).
//    It stays locked until it has been absent from view 0's world vector for kOwnLostFrames frames (a long time
//    without it in view) or the payload stops: a fixed selection, never toggled per frame. A mission or slot event
//    (main.cpp's OnMissionEvent: simulation stop, mission load, local player slot change) unlocks it at once (0.5.9
//    kept the old aircraft's instance, a pointer DCS frees with its mission, locked for the 900 frames after each
//    load: live 2026-10-14, the new aircraft locked ~10 s late), and after a gap or jump scene cut it must be seen
//    again within kOwnRecheckFrames lock steps (kOwnRecheckWindow), else it is unlocked; a turn cut (a head turn
//    over a frame hitch) changes nothing. Seen again but farther than kOwnLockDist (the pilot jumped into another
//    aircraft beside it), the lock moves to the instance that meets the rule above. Lock steps run only in frames
//    whose view 0 drew its cockpit.
//  - Switch: a pass of a moved view (Dw != 0, or the previous frame's ownship Dp: the tail) hands DCS's loop a list
//    with a switch entry before and after each run of the locked instance's items (as the helmet switch); in: the
//    pass's own cPerView buffer gets DCS's bytes of this pass patched by the view's Dw / Dp (RawUpload, past our
//    hooks), out: DCS's bytes again. The pass's uploads are captured (DCS's bytes, forwarded unchanged); an upload
//    while a switch is in forwards the patched copy. A switch with no captured upload is counted (ownNoSrc; the
//    items keep DCS's camera in that pass) and must stay 0 live.
//  - The G-buffer recorder (gb_rec.h) steps aside for exactly the executions whose vector was swapped
//    (gbrec::t_ownAside: the slot's pass drawn by DCS stock, its slot kept alive), and no recorder job is started
//    while any execution stepped aside within the last kOwnAsideHold frames (gbrec::g_ownAsideHint).
//  - Lighting keeps the world's camera for these pixels (shading positions off by about h).
// 0 off, 1 stage 1 (the recorder steps aside), 2 stage 2 (the recorder keeps the execution: gb_rec.h's g_ownKey).
std::atomic<int> g_cfgOwnship{0};
void SetOwnship(int mode) { g_cfgOwnship = mode; }  // main.cpp each second; the render thread unlocks at a frame end
constexpr double kOwnLockDist = 6.0;     // m from DCS's eye midpoint to the instance's nearest item origin
constexpr double kOwnLockMargin = 1.5;   // m nearer than any other instance
constexpr int kOwnLockFrames = 60;   // (WaitFrames)
constexpr int kOwnLostFrames = 900;  // (WaitFrames)
constexpr int kOwnRecheckFrames = 10;   // after a gap / jump scene cut: absent this many lock steps in a row: unlocked
constexpr int kOwnRecheckWindow = 300;  // lock steps after the cut that apply it (until the instance is seen)
constexpr int kOwnAsideHold = 90;
struct OwnLock {
  const void* key = nullptr;  // the locked instance
  char path[128] = {};
  double dist = 0;
  const void* cand = nullptr;  // the candidate and its consecutive frames
  int candN = 0;
  int absent = 0;  // frames view 0's world vector did not hold the locked instance
};
OwnLock g_own;
std::atomic<bool> g_ownLocked{false};
// Mission / slot events (any thread: main.cpp's OnMissionEvent on the Lua thread), consumed by the render thread.
std::atomic<int> g_ownEventReq{0};
uint64_t g_ownCutsSeen = 0;  // scene_cut.h's gap + jump cuts at the last check (render thread)
int g_ownRecheck = 0;        // lock steps left in which a missing instance is unlocked after kOwnRecheckFrames
std::atomic<uint64_t> g_ownEventUnlocks{0}, g_ownCutUnlocks{0};
inline uint64_t OwnSceneCuts() {
  return scenecut::g_cutsByReason[scenecut::kGap].load(std::memory_order_relaxed) +
         scenecut::g_cutsByReason[scenecut::kJump].load(std::memory_order_relaxed);
}
// main.cpp's OnMissionEvent: the instance is unlocked at the render thread's next lock step or frame end.
inline void OwnOnMissionEvent() { g_ownEventReq.store(1, std::memory_order_release); }
uint64_t g_ownLockFrame = ~0ull;  // the frame whose lock step ran
std::atomic<uint64_t> g_ownFromCockpit{0};
std::atomic<uint64_t> g_ownLocks{0}, g_ownUnlocks{0}, g_ownPasses{0}, g_ownItems{0}, g_ownSwitches{0}, g_ownNoSrc{0},
    g_ownFwdPasses{0}, g_ownReupload{0}, g_ownTail{0};
bool g_ownPrev[4] = {}, g_ownCur[4] = {};  // the view's ownship moved (locked, Dw / Dp) in the previous / this frame
int g_ownAsideAge = 1 << 20;               // frames since an execution last stepped aside
void* g_ownVtbl[8];
LoopEntry g_ownIn, g_ownOut;
constexpr size_t kOwnListMax = 1 << 15;
void* g_ownList[kOwnListMax];
struct OwnSwapState {
  void** vec = nullptr;
  void* b0 = nullptr;
  void* e0 = nullptr;
};
OwnSwapState t_ownSwap;
struct OwnSrc {
  bool valid = false, hasBox = false, us1 = false, bound = false;
  ID3D11Resource* res = nullptr;
  UINT at = 0, len = 0;
  D3D11_BOX box{};
  uint8_t dcs[kMaxSrc] = {};
  uint8_t sent[kMaxSrc] = {};
};
OwnSrc t_ownSrc;
double t_ownDw[3] = {}, t_ownDp[3] = {};  // the open pass's ownship shift
// The open pass moves the ownship (stage 1 or 2): only then do the switch entries switch (a stage-2 job's list may
// carry them in a pass that has nothing to move, e.g. Depth boost at scale 1).
thread_local bool t_ownArmed = false;
// gb_rec.h's verify mask run (stage 2): the ownship's camera moved 10 km aside, so the ownship leaves the view and
// every texel it covers at the true eye differs between that run and A (its texels: the mask).
thread_local bool t_ownAway = false;
uint8_t g_ownAwayBytes[kMaxSrc];
std::atomic<uint64_t> g_own2Passes{0}, g_own2Unused{0}, g_ownSwitchIdle{0}, g_ownSwRetarget{0};

const void* g_ownSrVtOverride = nullptr;  // tests: the fake SceneRenderable vtable (no NGModel.dll)
// R63 U5: the SceneRenderable vtable of the NGModel image at `ng`, by RTTI: the recorded RVA when its locator names
// model::SceneRenderable (the analysed build), else the one vtable with that RTTI (a rebuild that moved .rdata).
// nullptr when neither: ownship matching stays off. *moved: found away from `recorded`.
constexpr char kSrRtti[] = ".?AVSceneRenderable@model@@";
const void* ResolveSrVtbl(const uint8_t* ng, uint32_t recorded, bool* moved) {
  *moved = false;
  if (!ng) return nullptr;
  auto* const* at = reinterpret_cast<void* const*>(ng + recorded);
  if (sigscan::InImage(ng, at, 8)) {
    const char* n = sigscan::RttiName(ng, at);
    if (n && strcmp(n, kSrRtti) == 0) return at;
  }
  void** v = sigscan::FindVtable(ng, kSrRtti);
  *moved = v != nullptr;
  return v;
}
std::atomic<const uint8_t*> g_srNg{nullptr};
std::atomic<const void*> g_srVt{nullptr};
const void* SrVtbl() {
  if (g_ownSrVtOverride) return g_ownSrVtOverride;
  // Efficiency audit P6 (2026-12-07): GetModuleHandleW (loader lock) on every call was 0.11 % of the render thread.
  // Once resolved, the cached vtable is returned and the module is looked up again only every 1024th call (DCS never
  // unloads NGModel; a reload at another address is still caught within 1024 calls, as before by the comparison below).
  thread_local uint32_t t_srCalls = 0;
  if ((++t_srCalls & 1023u) != 0 && g_srNg.load(std::memory_order_acquire)) return g_srVt.load(std::memory_order_relaxed);
  const auto* ng = reinterpret_cast<const uint8_t*>(GetModuleHandleW(L"NGModel.dll"));
  if (!ng) return nullptr;
  if (g_srNg.load(std::memory_order_acquire) == ng) return g_srVt.load(std::memory_order_relaxed);
  bool moved = false;
  const void* vt = ResolveSrVtbl(ng, gbbatch::kSrVtbl, &moved);
  g_srVt.store(vt, std::memory_order_relaxed);
  if (g_srNg.exchange(ng, std::memory_order_acq_rel) != ng) {
    if (!vt)
      Log("cockpit ipd: ownship matching off (SceneRenderable vtable not in this NGModel build)");
    else if (moved)
      Log("cockpit ipd: ownship: SceneRenderable vtable at NGModel+0x%llx (recorded 0x%x; found by RTTI)",
          static_cast<unsigned long long>(static_cast<const uint8_t*>(vt) - ng), gbbatch::kSrVtbl);
  }
  return vt;
}
inline bool OwnPathExcluded(const char* p) {  // (lower case)
  return strstr(p, "cockpit") != nullptr || strstr(p, "helmet") != nullptr;
}
bool ModelPathRaw(const uint8_t* mat, char* out, size_t n) {
  const uint8_t* np = *reinterpret_cast<const uint8_t* const*>(mat + 0x20);
  if (!np || n < 8) return false;
  memcpy(out, np + 8, n - 1);
  out[n - 1] = 0;
  size_t k = 0;
  while (k < n - 1 && out[k] >= 0x20 && out[k] < 0x7f) ++k;
  out[k] = 0;
  for (size_t i = 0; i < k; ++i) out[i] = static_cast<char>(tolower(static_cast<unsigned char>(out[i])));
  return k >= 5;
}
uint64_t __fastcall OwnVt1(void* self, void* data);
bool OwnSwapForRec(void** vec);
void InitOwnVtbl() {
  for (auto*& p : g_ownVtbl) p = reinterpret_cast<void*>(&HelmetNop);
  g_ownVtbl[1] = reinterpret_cast<void*>(&OwnVt1);
  g_ownIn = LoopEntry{g_ownVtbl, 0, 1};
  g_ownOut = LoopEntry{g_ownVtbl, 0, 0};
  gbrec::g_ownInE = &g_ownIn;
  gbrec::g_ownOutE = &g_ownOut;
  gbrec::g_ownSwapFn = &OwnSwapForRec;
  gbrec::g_ownAwayFn = [](bool on) { t_ownAway = on; };
}
inline bool IsSwitchEntry(const uint8_t* r) {
  if (!r) return false;
  void* const vt = *reinterpret_cast<void* const*>(r);
  return vt == static_cast<void*>(g_helmetVtbl) || vt == static_cast<void*>(g_ownVtbl);
}
void RigidReset();
void ResetOwnship() {
  RigidReset();
  g_own = OwnLock{};
  g_ownLocked = false;
  g_ownEventReq = 0;
  g_ownCutsSeen = OwnSceneCuts();
  g_ownRecheck = 0;
  g_ownLockFrame = ~0ull;
  for (int t = 0; t < 4; ++t) g_ownPrev[t] = g_ownCur[t] = false;
  g_ownAsideAge = 1 << 20;
  gbrec::g_ownAsideHint = false;
  gbrec::t_ownAside = false;
  gbrec::g_ownKey = nullptr;
  ownattach::g_watchedRoot = nullptr;
  ownattach::g_watchedNodeRoot = nullptr;
  gbrec::t_own2 = false;
  t_ownArmed = false;
  t_ownSwap = OwnSwapState{};
  t_ownSrc.valid = t_ownSrc.bound = false;
  InitOwnVtbl();
}

void OwnNearDiagLog();  // (after ModRva)
// Other model instances near the eyes in view 0's world vector (locked): whether stores, pylons and pods are models of
// their own (they then join the group through the scene graph) or items of the airframe's instance (then they already
// follow it). Counted from this frame's left eye (view 0's world pass follows its cockpit upload), within kOwnNearDist.
constexpr double kOwnNearDist = 12.0;
std::atomic<uint32_t> g_ownNearLast{0}, g_ownNearMax{0}, g_ownItemsLast{0};
constexpr size_t kOwnNearScanMax = 16384;
constexpr double kOwnNearBudgetUs = 1500;
double g_ownNearBudgetUs = kOwnNearBudgetUs;  // (tests: a scan's time budget they can lift, so two arms compare)
std::atomic<uint64_t> g_ownNearCut{0};  // frames whose scan stopped at the bound
bool g_ownNearCutLogged = false;
size_t g_ownNearScanFrom = 0;  // where a cut scan goes on (render thread)
// Rigid-follow matching (ownattach::RigidTracker): fed from view 0's world vector at each lock step; at most
// kRigidRootObs airframe items and kRigidOtherObs items of other models within its radius limit per frame.
constexpr int kRigidRootObs = 64, kRigidOtherObs = 512;
ownattach::RigidTracker g_rigid;
int g_rigidLogLines = 0;
const void* g_rigidPrev[ownattach::RigidTracker::kKeys] = {};
int g_rigidPrevN = 0;
inline uint64_t ItemId(const uint8_t* item) {
  return reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(item + 0x10)) * 0x9e3779b97f4a7c15ull ^
         reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(item + 0xc0));
}
// OwnNearCount (rigid-follow and the near-model statistics) in a guard of its own (review M4): a fault there turns it
// off and never keeps the lock step from unlocking an absent ownship. Review 2026-11-29 (3): the latch is cleared at the
// next RigidReset (a mission or slot event, a new lock or an unlock: the faulting heap objects are gone), until
// kOwnNearFaultCap faults in the session; then it stays off (logged once).
constexpr uint64_t kOwnNearFaultCap = 3;
std::atomic<bool> g_ownNearOff{false};
std::atomic<uint64_t> g_ownNearFaults{0};
bool g_ownNearCapLogged = false;
void RigidReset() {
  ownattach::ClearMembers();  // a lock, an unlock or an event: the old root's members are no members of the next
  if (g_ownNearOff.load(std::memory_order_relaxed)) {
    if (g_ownNearFaults.load(std::memory_order_relaxed) < kOwnNearFaultCap) {
      g_ownNearOff.store(false, std::memory_order_relaxed);
      Log("cockpit ipd: ownship: store matching on again after a fault (%llu of %llu)",
          static_cast<unsigned long long>(g_ownNearFaults.load(std::memory_order_relaxed)),
          static_cast<unsigned long long>(kOwnNearFaultCap));
    } else if (!g_ownNearCapLogged) {
      g_ownNearCapLogged = true;
      Log("cockpit ipd: ownship: store matching off for this session (%llu faults)",
          static_cast<unsigned long long>(g_ownNearFaults.load(std::memory_order_relaxed)));
    }
  }
  g_rigid.Reset();
  g_rigidPrevN = 0;
  ownattach::PublishRigid(nullptr, nullptr, 0);
}
int g_ownNearTraced = 0;
// The rigid-follow observations of the last scan (OwnNearCount fills them for g_rigid.Frame; tests compare them).
ownattach::RigidObs g_ownRootObs[kRigidRootObs], g_ownOtherObs[kRigidOtherObs];
int g_ownRootN = 0, g_ownOtherN = 0;
// kLeanOwnScan: the scan is bound by dependent cache misses (entry -> renderable -> item -> its sbPositions element,
// ~75 ns per item live on the F-14B ramp). The entries a few places ahead are walked in three stages, each one level
// further down the chain, and their lines prefetched, so the scan's own reads find them in cache. Every read a stage
// makes is one the scan itself makes for that entry (the same tests guard it: renderable class, item, key, page index)
// and only for entries the scan reaches for sure (before its next budget check and within its bounds): the same reads,
// earlier, of memory only the render thread writes. A prefetch never faults.
constexpr size_t kOwnAheadEntry = 16, kOwnAheadItem = 8, kOwnAheadElem = 4;
std::atomic<uint64_t> g_ownLeanScans{0}, g_ownLeanFar{0};  // scans with the prefetch, norm tests skipped (beyond 12 m)
struct OwnAheadGlobals {
  bool read = false;
  const uint8_t* g = nullptr;
  const uint8_t* base = nullptr;
};
inline void OwnScanAhead(uint8_t* const* b, size_t at, size_t stage, const void* srVt, OwnAheadGlobals* gv) {
  const uint8_t* r = b[at];
  if (stage == kOwnAheadEntry) {
    if (r) _mm_prefetch(reinterpret_cast<const char*>(r), _MM_HINT_T0);
    return;
  }
  if (!r || IsSwitchEntry(r) || *reinterpret_cast<void* const*>(r) != srVt) return;
  const uint8_t* item = *reinterpret_cast<const uint8_t* const*>(r + 0x10);
  if (!item) return;
  if (stage == kOwnAheadItem) {
    _mm_prefetch(reinterpret_cast<const char*>(item + 0x10), _MM_HINT_T0);
    _mm_prefetch(reinterpret_cast<const char*>(item + 0xc0), _MM_HINT_T0);
    _mm_prefetch(reinterpret_cast<const char*>(item + 0xd4), _MM_HINT_T0);
    return;
  }
  // kOwnAheadElem: ItemXfRaw's own reads up to the element's address (the scan reads the key first, then the item);
  // its globals read at the first entry that gets that far (the scan's ItemXfRaw reads them for that entry too).
  if (!*reinterpret_cast<void* const*>(item + 0x18)) return;
  if (!gv->read) {
    gv->read = true;
    const uint8_t* const* gl = gbrec::g_env.globals;
    gv->g = gl ? *gl : nullptr;
    gv->base = gv->g ? *reinterpret_cast<const uint8_t* const*>(gv->g + 0x80) : nullptr;
  }
  const uint8_t* const g = gv->g;
  const uint8_t* const base = gv->base;
  if (!base) return;
  const uint32_t page = *reinterpret_cast<const uint32_t*>(item + 0xd0);
  const uint32_t elem = *reinterpret_cast<const uint32_t*>(item + 0xd4);
  if (!PageIndexOk(g, page)) return;
  const uint8_t* ps = base + static_cast<size_t>(page) * 0x30;
  const uint32_t stride = *reinterpret_cast<const uint32_t*>(ps + 4);
  const uint32_t used = *reinterpret_cast<const uint32_t*>(ps + 0x14);
  const uint8_t* data = *reinterpret_cast<const uint8_t* const*>(ps + 0x18);
  if (!data || stride < 48 || stride > 256 || (static_cast<uint64_t>(elem) + 1) * stride > used) return;
  const char* el = reinterpret_cast<const char*>(data + static_cast<size_t>(elem) * stride);
  _mm_prefetch(el, _MM_HINT_T0);
  _mm_prefetch(el + 47, _MM_HINT_T0);
}
void OwnNearCount(uint8_t** b, uint8_t** e, const void* srVt) {
  const double* eye = g_dcsEye[0];
  struct Inst {
    const void* key;
    double d;
    const uint8_t* mat;
  };
  Inst nearInst[32];
  int nn = 0;
  uint32_t own = 0;
  ownattach::RigidObs* const rootObs = g_ownRootObs;
  ownattach::RigidObs* const otherObs = g_ownOtherObs;
  int nRoot = 0, nOther = 0;
  // The render thread's bound (live 2026-11-29 f16confirm round 1 stalled the render thread; cause unproven): at most
  // kOwnNearScanMax entries and kOwnNearBudgetUs per frame, checked every 256 entries. A cut scan starts the next frame
  // where it stopped (every entry of a long vector is seen within a few frames). Counted, logged once.
  LARGE_INTEGER scanT0{};
  QueryPerformanceCounter(&scanT0);
  static const double qpcPerUs = [] {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    return f.QuadPart / 1e6;
  }();
  const size_t total = static_cast<size_t>(e - b);
  if (g_ownNearScanFrom >= total) g_ownNearScanFrom = 0;
  const size_t from = g_ownNearScanFrom;
  size_t scanned = 0;
  bool cut = false;
  const bool oneRead = g_cfgOwnOneRead.load(std::memory_order_relaxed);
  uint64_t nOne = 0, nTwo = 0;
  const bool lean = Lean(kLeanOwnScan);
  OwnAheadGlobals aheadGv;
  const size_t bound = std::min(total, kOwnNearScanMax);
  uint64_t nFar = 0;
  if (lean) g_ownLeanScans.fetch_add(1, std::memory_order_relaxed);
  for (; scanned < total; ++scanned) {
    if (scanned >= kOwnNearScanMax) {
      cut = true;
      break;
    }
    if ((scanned & 255) == 255) {
      LARGE_INTEGER now{};
      QueryPerformanceCounter(&now);
      if (static_cast<double>(now.QuadPart - scanT0.QuadPart) > g_ownNearBudgetUs * qpcPerUs) {
        cut = true;
        break;
      }
    }
    if (lean) {
      // The entries the scan reaches for sure: up to its next budget check (exclusive) and its bounds.
      const size_t check = (scanned & 255) == 255 ? scanned + 256 : (scanned | 255);
      const size_t sure = std::min(check, bound);
      for (const size_t ahead : {kOwnAheadEntry, kOwnAheadItem, kOwnAheadElem}) {
        const size_t s = scanned + ahead;
        if (s >= sure) continue;
        const size_t at = from + s < total ? from + s : from + s - total;
        OwnScanAhead(b, at, ahead, srVt, &aheadGv);
      }
    }
    const size_t i = from + scanned < total ? from + scanned : from + scanned - total;
    const uint8_t* r = b[i];
    if (!r || IsSwitchEntry(r) || *reinterpret_cast<void* const*>(r) != srVt) continue;
    const uint8_t* item = *reinterpret_cast<const uint8_t* const*>(r + 0x10);
    if (!item) continue;
    const void* key = *reinterpret_cast<void* const*>(item + 0x18);
    if (!key) continue;
    ownattach::RigidXf xf;
    const bool haveXf = ItemXfRaw(item, &xf);
    if (key == g_own.key) {
      ++own;
      if (haveXf && nRoot < kRigidRootObs) rootObs[nRoot++] = ownattach::RigidObs{key, ItemId(item), xf};
      continue;
    }
    double dXf2 = 0;  // the position's squared distance from the eye (OriginFromRows' origin is xf.p, bit for bit)
    if (haveXf)
      for (int k = 0; k < 3; ++k) dXf2 += (xf.p[k] - eye[k]) * (xf.p[k] - eye[k]);
    if (haveXf && nOther < kRigidOtherObs) {
      if (dXf2 < 30.0 * 30.0) otherObs[nOther++] = ownattach::RigidObs{key, ItemId(item), xf};
    }
    double o[3];
    // Small exact lever R3: with the transform read (every float finite, the element within its page) the origin is
    // the same element's rows and position, tested by the same function ItemOriginRaw uses; otherwise (key off, or the
    // transform not readable) the item is read again as before.
    if (oneRead && haveXf) {
      ++nOne;
      // kLeanOwnScan: an item beyond kOwnNearDist is dropped below whatever its norm test says (the same d from the
      // same doubles): the test is skipped for it.
      if (lean && std::sqrt(dXf2) > kOwnNearDist) {
        ++nFar;
        continue;
      }
      const double r9[9] = {xf.r[0][0], xf.r[0][1], xf.r[0][2], xf.r[1][0], xf.r[1][1],
                            xf.r[1][2], xf.r[2][0], xf.r[2][1], xf.r[2][2]};
      if (!OriginFromRows(r9, xf.p, o)) continue;
    } else {
      ++nTwo;
      if (!ItemOriginRaw(item, o)) continue;
    }
    double d2 = 0;
    for (int k = 0; k < 3; ++k) d2 += (o[k] - eye[k]) * (o[k] - eye[k]);
    const double d = std::sqrt(d2);
    if (d > kOwnNearDist) continue;
    int f = -1;
    for (int k = 0; k < nn; ++k)
      if (nearInst[k].key == key) f = k;
    if (f < 0 && nn < 32) nearInst[nn++] = Inst{key, d, *reinterpret_cast<const uint8_t* const*>(item + 0x10)};
    else if (f >= 0 && d < nearInst[f].d) nearInst[f].d = d;
  }
  g_ownNearScanFrom = cut ? (from + scanned) % total : 0;
  {  // the scan's own time and the one-read counters (small exact line)
    LARGE_INTEGER scanT1{};
    QueryPerformanceCounter(&scanT1);
    g_ownScanTicks.fetch_add(static_cast<uint64_t>(scanT1.QuadPart - scanT0.QuadPart), std::memory_order_relaxed);
    g_ownScanCalls.fetch_add(1, std::memory_order_relaxed);
    g_ownOneReadItems.fetch_add(nOne, std::memory_order_relaxed);
    g_ownTwoReadItems.fetch_add(nTwo, std::memory_order_relaxed);
    if (nFar) g_ownLeanFar.fetch_add(nFar, std::memory_order_relaxed);
  }
  g_ownRootN = nRoot, g_ownOtherN = nOther;
  if (cut) {
    g_ownNearCut++;
    if (!g_ownNearCutLogged) {
      g_ownNearCutLogged = true;
      Log("cockpit ipd: ownship: store matching scanned %zu of a %zu-entry world vector this frame (bound %zu "
          "entries, %.1f ms); the next frames go on from there", scanned, total, kOwnNearScanMax,
          g_ownNearBudgetUs / 1000.0);
    }
  }
  // Rigid-follow: one frame of observations, then the joined keys published for ForRoot (this frame's passes).
  static LARGE_INTEGER lastQpc{};
  LARGE_INTEGER nowQpc{}, freq{};
  QueryPerformanceCounter(&nowQpc);
  QueryPerformanceFrequency(&freq);
  double dt = lastQpc.QuadPart && freq.QuadPart ? double(nowQpc.QuadPart - lastQpc.QuadPart) / double(freq.QuadPart) : 0;
  lastQpc = nowQpc;
  if (!(dt > 0.002 && dt < 0.25)) dt = 0;  // a pause, a load or no previous frame: the per-frame rule alone
  static double lastOrigin[3] = {};
  const bool originMoved = !std::equal(lastOrigin, lastOrigin + 3, g_dcsOrigin);
  std::copy(g_dcsOrigin, g_dcsOrigin + 3, lastOrigin);
  g_rigid.Frame(g_frame, rootObs, nRoot, otherObs, nOther, dt, originMoved);
  const void* joined[ownattach::RigidTracker::kKeys];
  const int nj = g_rigid.Joined(joined, ownattach::RigidTracker::kKeys);
  ownattach::PublishRigid(g_own.key, joined, nj);
  for (int i = 0; i < nj && g_rigidLogLines < 64; ++i)
    if (std::find(g_rigidPrev, g_rigidPrev + g_rigidPrevN, joined[i]) == g_rigidPrev + g_rigidPrevN) {
      ++g_rigidLogLines;
      if (g_rigid.RecalledAt(joined[i], g_frame))
        Log("cockpit ipd: ownship: model %p joins the group again (back in view at its remembered place)", joined[i]);
      else
        Log("cockpit ipd: ownship: model %p joins the group (rigid with the airframe, radius %.1f m)", joined[i],
            g_rigid.Radius());
    }
  for (int i = 0; i < g_rigidPrevN && g_rigidLogLines < 64; ++i)
    if (std::find(joined, joined + nj, g_rigidPrev[i]) == joined + nj) {
      ++g_rigidLogLines;
      if (g_rigid.Remembers(g_rigidPrev[i]))
        Log("cockpit ipd: ownship: model %p leaves the group (not seen for %d frames: out of view or removed; joins "
            "again at once if it comes back at its place)", g_rigidPrev[i], ownattach::RigidTracker::kForgetFrames);
      else
        Log("cockpit ipd: ownship: model %p leaves the group (no longer rigid with the airframe)", g_rigidPrev[i]);
    }
  std::copy(joined, joined + nj, g_rigidPrev);
  g_rigidPrevN = nj;
  g_ownNearLast.store(static_cast<uint32_t>(nn), std::memory_order_relaxed);
  g_ownItemsLast.store(own, std::memory_order_relaxed);
  if (static_cast<uint32_t>(nn) > g_ownNearMax.load(std::memory_order_relaxed))
    g_ownNearMax.store(static_cast<uint32_t>(nn), std::memory_order_relaxed);
  // The scene-graph diagnostics: the parse threads fill the probes for these keys (logged by OwnNearDiagLog).
  ownattach::g_diagOn.store(g_logLeft.load(std::memory_order_relaxed) > 0, std::memory_order_relaxed);
  for (int k = 0; k < ownattach::kProbes; ++k)
    ownattach::g_probeKeys[k].store(k < nn ? nearInst[k].key : nullptr, std::memory_order_relaxed);
  if (g_logLeft.load(std::memory_order_relaxed) > 0 && g_ownNearTraced < 12) {
    ++g_ownNearTraced;
    if (g_ownNearTraced % 4 == 0) OwnNearDiagLog();
    std::string list;
    for (int k = 0; k < nn && k < 16; ++k) {
      char path[96] = "?";
      if (nearInst[k].mat) ModelPathRaw(nearInst[k].mat, path, sizeof(path));
      char one[160];
      snprintf(one, sizeof(one), " %s %.1f m;", path, nearInst[k].d);
      list += one;
    }
    TraceLine("ownship near: frame %llu view 0: airframe items %u, other model instances within %.0f m: %d%s",
              static_cast<unsigned long long>(g_frame), own, kOwnNearDist, nn, list.c_str());
  }
}
// (the guard's latch: before RigidReset, which clears it)
void OwnNearCountGuarded(uint8_t** b, uint8_t** e, const void* srVt) {
  if (g_ownNearOff.load(std::memory_order_relaxed)) return;
  __try {
    OwnNearCount(b, e, srVt);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_ownNearOff.store(true, std::memory_order_relaxed);
    g_ownNearFaults.fetch_add(1, std::memory_order_relaxed);
    g_rigid.Reset();
    g_rigidPrevN = 0;
    ownattach::PublishRigid(nullptr, nullptr, 0);
  }
}
// The nearest item origin to mid of each instance: the nearest instance and the next (d 1e9: none).
struct OwnNear {
  const void* key = nullptr;
  double d = 1e9;
  const uint8_t* mat = nullptr;
};
void OwnFindNear(uint8_t** b, uint8_t** e, const void* srVt, const double mid[3], OwnNear& best, OwnNear& second) {
  const void* lastMat = nullptr;
  bool lastOk = false;
  for (uint8_t** p = b; p < e; ++p) {
    const uint8_t* r = *p;
    if (!r || IsSwitchEntry(r) || *reinterpret_cast<void* const*>(r) != srVt) continue;
    const uint8_t* item = *reinterpret_cast<const uint8_t* const*>(r + 0x10);
    if (!item) continue;
    const uint8_t* mat = *reinterpret_cast<const uint8_t* const*>(item + 0x10);
    if (!mat) continue;
    if (mat != lastMat) {
      char path[128];
      lastMat = mat;
      lastOk = ModelPathRaw(mat, path, sizeof(path)) && !OwnPathExcluded(path);
    }
    if (!lastOk) continue;
    double o[3];
    if (!ItemOriginRaw(item, o)) continue;
    double d2 = 0;
    for (int k = 0; k < 3; ++k) d2 += (o[k] - mid[k]) * (o[k] - mid[k]);
    const double d = std::sqrt(d2);
    const void* key = *reinterpret_cast<void* const*>(item + 0x18);
    if (!key) continue;
    if (key == best.key) {
      if (d < best.d) best.d = d;
    } else if (d < best.d) {
      if (best.key) second = best;
      best = OwnNear{key, d, mat};
    } else if (key == second.key) {
      if (d < second.d) second.d = d;
    } else if (d < second.d) {
      second = OwnNear{key, d, mat};
    }
  }
}
// The lock rule: this step's candidate (nullptr: none); true once it has been the same for kOwnLockFrames steps.
bool OwnCandidate(const void* key) {
  if (key != g_own.cand) {
    g_own.cand = key;
    g_own.candN = 0;
  }
  return key && ++g_own.candN >= WaitFrames(kOwnLockFrames);
}
// A model near enough to be the airframe, refused because another one is nearly as near: logged about every 10 s.
constexpr int kOwnRefusedLogGap = 450, kOwnRefusedLogMax = 40;
uint64_t g_ownRefusedAt = 0;  // g_frame of the last line
int g_ownRefusedLogs = 0;
void LogOwnRefused(const OwnNear& best, const OwnNear& second) {
  const bool wait = g_ownRefusedLogs && g_frame - g_ownRefusedAt < static_cast<uint64_t>(WaitFrames(kOwnRefusedLogGap));
  if (wait || g_ownRefusedLogs >= kOwnRefusedLogMax) return;
  ++g_ownRefusedLogs;
  g_ownRefusedAt = g_frame;
  char a[96] = "?", b[96] = "?";
  ModelPathRaw(best.mat, a, sizeof(a));
  ModelPathRaw(second.mat, b, sizeof(b));
  Log("cockpit ipd: ownship: lock refused: %s at %.2f m from the eyes, %s at %.2f m (it must be %.1f m farther)", a,
      best.d, b, second.d, kOwnLockMargin);
}
// Lock step (view 0's world G-buffer vector, once per frame). Pure in its inputs except the globals it updates.
void OwnLockStepRaw(void** vec) {
  auto** b = static_cast<uint8_t**>(vec[0]);
  auto** e = static_cast<uint8_t**>(vec[1]);
  if (!b || e < b) return;
  const void* srVt = SrVtbl();
  if (!srVt) return;
  double mid[3];
  for (int k = 0; k < 3; ++k) mid[k] = 0.5 * (g_dcsEye[0][k] + g_dcsEye[1][k]);
  OwnNear best, second;
  bool moved = false;
  if (g_own.key) {  // locked: whether it is still there, then the other model instances near the eyes
    bool seen = false;
    for (uint8_t** p = b; p < e && !seen; ++p) {
      const uint8_t* r = *p;
      if (!r || IsSwitchEntry(r) || *reinterpret_cast<void* const*>(r) != srVt) continue;
      const uint8_t* item = *reinterpret_cast<const uint8_t* const*>(r + 0x10);
      seen = item && *reinterpret_cast<void* const*>(item + 0x18) == g_own.key;
    }
    g_own.absent = seen ? 0 : g_own.absent + 1;
    const bool recheck = g_ownRecheck > 0;
    if (recheck) {
      --g_ownRecheck;
      if (seen) {
        OwnFindNear(b, e, srVt, mid, best, second);
        const bool other = best.key && best.key != g_own.key && best.d <= kOwnLockDist && second.d >= best.d + kOwnLockMargin;
        moved = OwnCandidate(other ? best.key : nullptr);
        // Seen again beside the eyes after the cut: the same aircraft.
        if (!other && ((best.key == g_own.key && best.d <= kOwnLockDist) || (second.key == g_own.key && second.d <= kOwnLockDist)))
          g_ownRecheck = 0;
      }
    }
    const int limit = recheck ? kOwnRecheckFrames : WaitFrames(kOwnLostFrames);
    if (g_own.absent >= limit) {
      Log("cockpit ipd: ownship: instance %p (%s) absent for %d frames%s; unlocked", g_own.key, g_own.path, limit,
          recheck ? " after a scene cut" : "");
      g_own = OwnLock{};
      g_ownLocked = false;
      g_ownRecheck = 0;
      RigidReset();
      g_ownUnlocks++;
      if (recheck) g_ownCutUnlocks++;
    }
    if (!moved) {
      if (g_own.key) OwnNearCountGuarded(b, e, srVt);
      return;
    }
    Log("cockpit ipd: ownship: instance %p (%s) left behind after a scene cut; unlocked", g_own.key, g_own.path);
    g_ownUnlocks++;
    g_ownCutUnlocks++;
    g_ownRecheck = 0;
  } else {
    OwnFindNear(b, e, srVt, mid, best, second);
    const bool inReach = best.key && best.d <= kOwnLockDist, ok = inReach && second.d >= best.d + kOwnLockMargin;
    if (inReach && !ok) LogOwnRefused(best, second);
    if (!OwnCandidate(ok ? best.key : nullptr)) return;
  }
  RigidReset();  // a new airframe: its stores are learned again
  g_own.key = best.key;
  g_own.dist = best.d;
  g_own.absent = 0;
  g_own.path[0] = 0;
  ModelPathRaw(best.mat, g_own.path, sizeof(g_own.path));
  g_ownLocked = true;
  g_ownLocks++;
  static bool pagesLogged = false;
  if (!pagesLogged) {
    pagesLogged = true;
    const uint8_t* const* gl = gbrec::g_env.globals;
    const uint8_t* g = gl ? *gl : nullptr;
    if (g) Log("cockpit ipd: ownship: model page table %u pages%s", PageCountRaw(g),
               PageCountRaw(g) ? "" : " (its end not readable: page index capped at 65536)");
  }
  Log("cockpit ipd: ownship: instance %p locked (%s, nearest item origin %.2f m from the eyes, the next instance's "
      "%.2f m)",
      g_own.key, g_own.path, best.d, second.d < 1e8 ? second.d : -1.0);
}
// Render thread: a pending mission / slot event unlocks at once (the key withdrawn from the recorder's jobs too);
// a new gap or jump scene cut while locked opens the recheck window.
void OwnConsumeEvents() {
  if (g_ownEventReq.exchange(0, std::memory_order_acq_rel)) {
    if (g_own.key) {
      Log("cockpit ipd: ownship: instance %p (%s) unlocked: mission or slot event", g_own.key, g_own.path);
      g_ownUnlocks++;
      g_ownEventUnlocks++;
    }
    g_own = OwnLock{};
    g_ownLocked = false;
    g_ownRecheck = 0;
    RigidReset();  // a mission or slot event: no store of the old aircraft survives
    gbrec::g_ownKey.store(nullptr, std::memory_order_release);
  }
  const uint64_t cuts = OwnSceneCuts();
  if (cuts != g_ownCutsSeen) {
    g_ownCutsSeen = cuts;
    if (g_own.key) g_ownRecheck = kOwnRecheckWindow;
  }
}
// Whether this frame's passes move the locked instance. Stage 2 with the recorder on: only once the key is
// published to the recorder's jobs (OwnEndFrame), so the frame that locks (or a frame whose jobs were started for
// no instance) leaves it at DCS's camera in every view and pass alike instead of making the recorder drop its jobs
// (kOwnFbKey); the published key changes only at a frame end or an event, never between two views of a frame.
inline bool OwnMoves() {
  if (!g_ownLocked.load(std::memory_order_relaxed)) return false;
  const bool stage2 = g_cfgOwnship.load(std::memory_order_relaxed) == 2 && gbrec::Active();
  return !stage2 || (g_own.key && gbrec::g_ownKey.load(std::memory_order_acquire) == g_own.key);
}
void OwnLockStep(void** vec) {
  __try {
    OwnLockStepRaw(vec);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_own.cand = nullptr;
    g_own.candN = 0;
  }
}

// The view's ownship shift this frame: Dw the cockpit's, Dp the cockpit's previous-frame Dw when the ownship was
// moved last frame (else 0). False: nothing to move (DCS's camera is the ownship's).
bool OwnShift(int t, double dw[3], double dp[3]) {
  const Frame& f = g_f;
  if (t < 0 || t > 3 || f.off || f.observe) return false;
  const ViewFrame& vf = f.v[t];
  if (!vf.patched || vf.failed || !vf.dwReady) return false;
  for (int i = 0; i < 3; ++i) {
    dw[i] = vf.dw[i];
    dp[i] = g_ownPrev[t] ? vf.dp[i] : 0.0;
  }
  return NonZero(dw) || NonZero(dp);
}
// The pass's vector handed to DCS's loop with the switch entries around the locked instance's runs. False: no
// item of it here (left as it is).
bool OwnSwapRaw(void** vec) {
  auto** b = static_cast<uint8_t**>(vec[0]);
  auto** e = static_cast<uint8_t**>(vec[1]);
  if (!b || e <= b || static_cast<size_t>(e - b) * 3 > kOwnListMax) return false;
  const void* srVt = SrVtbl();
  const auto group = ownattach::ForRootCached(g_own.key);
  size_t n = 0;
  bool open = false;
  uint64_t items = 0;
  for (uint8_t** p = b; p < e; ++p) {
    const uint8_t* r = *p;
    bool mine = false;
    if (r && *reinterpret_cast<void* const*>(r) == srVt) {
      const uint8_t* item = *reinterpret_cast<const uint8_t* const*>(r + 0x10);
      mine = item && group.Contains(*reinterpret_cast<void* const*>(item + 0x18));
    }
    if (mine != open) {
      g_ownList[n++] = mine ? static_cast<void*>(&g_ownIn) : static_cast<void*>(&g_ownOut);
      open = mine;
    }
    if (mine) ++items;
    g_ownList[n++] = *p;
  }
  if (open) g_ownList[n++] = &g_ownOut;
  if (!items) return false;
  g_ownItems += items;
  t_ownSwap.vec = vec;
  t_ownSwap.b0 = vec[0];
  t_ownSwap.e0 = vec[1];
  vec[0] = g_ownList;
  vec[1] = g_ownList + n;
  return true;
}
bool OwnSwap(void** vec) {
  if (!vec || t_ownSwap.vec) return false;
  __try {
    return OwnSwapRaw(vec);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    t_ownSwap = OwnSwapState{};
    return false;
  }
}
// A pass of class kClsOwn / kClsOwnFwd begins: true when its vector was swapped (then the recorder steps aside).
bool OwnBegin(void** vec, int t) {
  t_ownSrc.valid = t_ownSrc.bound = false;
  if (!OwnShift(t, t_ownDw, t_ownDp)) return false;
  // The ownship of this view counts as moved in this frame whether or not its items are in this vector (an item
  // that appears next frame was not drawn at DCS's camera before: its Dp is the cockpit's).
  g_ownCur[t] = true;
  if (!OwnSwap(vec)) return false;
  if (!NonZero(t_ownDw)) g_ownTail++;
  t_ownArmed = true;
  return true;
}
// Stage 2 (the recorder keeps the execution): the shift and the request (gbrec::t_own2); the recorder brackets the
// ownship's runs with the switch entries in its list, or falls back to stage 1 (OwnSwapForRec) for the execution.
bool OwnBegin2(int t) {
  t_ownSrc.valid = t_ownSrc.bound = false;
  if (!OwnShift(t, t_ownDw, t_ownDp)) return false;
  g_ownCur[t] = true;
  if (!NonZero(t_ownDw)) g_ownTail++;
  t_ownArmed = true;
  gbrec::t_own2 = true;
  g_own2Passes++;
  return true;
}
// The recorder's fallback for a stage-2 execution: stage 1's vector (restored at the pass end).
bool OwnSwapForRec(void** vec) { return OwnSwap(vec); }
// An upload of a known struct in an ownship pass (DCS's bytes): kept; forwarded as DCS's, or patched while a
// switch is in (DCS re-uploaded under it).
const void* OwnUpload(ID3D11Resource* r, const D3D11_BOX* box, const uint8_t* base, UINT at, UINT len, bool us1) {
  OwnSrc& o = t_ownSrc;
  o.valid = true;
  o.res = r;
  o.at = at;
  o.len = len;
  o.hasBox = box != nullptr;
  if (box) o.box = *box;
  o.us1 = us1;
  memcpy(o.dcs, base, len);
  memcpy(o.sent, base, len);
  PatchStruct(o.sent + at, t_ownDw, t_ownDp);
  if (o.bound) {
    g_ownReupload++;
    return o.sent;
  }
  return base;
}
// No upload in this pass: the view's cockpit struct, when the buffer bound at VS b7 (at the struct's offset) is
// the one the cockpit pass uploaded it to.
bool OwnFromCockpit() {
  const int t = t_view;
  if (t < 0 || t > 3 || !g_s.ctx) return false;
  const HelmetSrc& h = g_ownViewSrc[t];
  if (!h.valid || h.frame != g_frame || h.view != t || h.at + kCbBytes > h.len) return false;
  ID3D11DeviceContext1* c1 = nullptr;
  ID3D11Buffer* b = nullptr;
  UINT first = 0, num = 0;
  if (FAILED(g_s.ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) || !c1)
    return false;
  c1->VSGetConstantBuffers1(7, 1, &b, &first, &num);
  c1->Release();
  const UINT structAt = (h.hasBox ? h.box.left : 0) + h.at;  // the struct's byte offset in the buffer
  const bool same = b && static_cast<ID3D11Resource*>(b) == h.res && first * 16 == structAt;
  if (b) b->Release();
  if (!same) return false;
  OwnSrc& o = t_ownSrc;
  o.valid = true;
  o.res = h.res;
  o.at = h.at;
  o.len = h.len;
  o.hasBox = h.hasBox;
  o.box = h.box;
  o.us1 = h.us1;
  memcpy(o.dcs, h.dcs, h.len);
  memcpy(o.sent, h.dcs, h.len);
  PatchStruct(o.sent + o.at, t_ownDw, t_ownDp);
  g_ownFromCockpit++;
  return true;
}
void OwnSwitch(bool in) {
  OwnSrc& o = t_ownSrc;
  if (in && !t_ownArmed) {
    g_ownSwitchIdle++;
    return;
  }
  if (in) {
    if (!o.valid && !OwnFromCockpit()) {
      g_ownNoSrc++;
        return;
    }
    {  // The struct bound at VS b7 now: DCS keeps two cPerView buffers and may bind the other one without an upload
       // (it already holds these bytes: a pass run twice in one frame, the recorder's verify). Then that one is
       // switched (same size, same offset; its DCS bytes are o.dcs, since DCS did not upload).
      ID3D11DeviceContext1* c1 = nullptr;
      if (g_s.ctx && SUCCEEDED(g_s.ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) &&
          c1) {
        ID3D11Buffer* bb = nullptr;
        UINT first = 0, num = 0;
        c1->VSGetConstantBuffers1(7, 1, &bb, &first, &num);
        c1->Release();
        const UINT structAt = (o.hasBox ? o.box.left : 0) + o.at;
        ID3D11Resource* br = bb;
        if (br && (br != o.res || first * 16 != structAt)) {
          gbrec::g_ownSwBoundDiff++;
          if (!o.hasBox && first * 16 == structAt && IsKnown(br) && KnownSize(br) == KnownSize(o.res)) {
            o.res = br;  // (the bound buffer itself; DCS binds it with this pass's camera)
            g_ownSwRetarget++;
          }
        }
        if (bb) bb->Release();
      }
    }
    if (t_ownAway) {
      memcpy(g_ownAwayBytes, o.dcs, o.len);
      const double away[3] = {1e4, 0, 0}, zero[3] = {0, 0, 0};
      PatchStruct(g_ownAwayBytes + o.at, away, zero);
      RawUpload(o.res, o.hasBox ? &o.box : nullptr, g_ownAwayBytes, o.us1);
    } else {
      RawUpload(o.res, o.hasBox ? &o.box : nullptr, o.sent, o.us1);
    }
    o.bound = true;
    g_ownSwitches++;
    gbrec::g_ownSwIn++;
  } else if (o.bound) {
    RawUpload(o.res, o.hasBox ? &o.box : nullptr, o.dcs, o.us1);
    o.bound = false;
  }
}
uint64_t __fastcall OwnVt1(void* self, void* data) {
  (void)data;
  const LoopEntry* le = static_cast<const LoopEntry*>(self);
  g_busy.fetch_add(1);
  __try {
    OwnSwitch(le->in != 0);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_fault = true;
  }
  g_busy.fetch_sub(1);
  return 0;
}
// At the pass end: DCS's bytes back (a backstop for the switch out), DCS's vector back.
void OwnPassEnd() {
  if (t_ownSrc.bound) OwnSwitch(false);
  t_ownSrc.valid = false;
  gbrec::t_ownAside = false;
  if (gbrec::t_own2) g_own2Unused++;  // stage 2 asked, the recorder never ran for it (the ownship at DCS's eye)
  gbrec::t_own2 = false;
  t_ownArmed = false;
  if (t_ownSwap.vec) {
    __try {
      t_ownSwap.vec[0] = t_ownSwap.b0;
      t_ownSwap.vec[1] = t_ownSwap.e0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    t_ownSwap = OwnSwapState{};
  }
}
// Frame end: which views drew their ownship moved (the next frame's Dp), the recorder's job hint.
void OwnEndFrame() {
  OwnConsumeEvents();
  if (!g_cfgOwnship.load(std::memory_order_relaxed) && (g_own.key || g_own.cand)) {  // switched off: unlocked
    if (g_own.key) g_ownUnlocks++;
    g_own = OwnLock{};
    g_ownLocked = false;
  }
  bool any = false;
  for (int t = 0; t < 4; ++t) {
    g_ownPrev[t] = g_ownCur[t];
    any = any || g_ownCur[t];
    g_ownCur[t] = false;
  }
  g_ownAsideAge = any ? 0 : std::min(g_ownAsideAge + 1, 1 << 20);
  const int mode = g_cfgOwnship.load(std::memory_order_relaxed);
  const void* watched = mode && g_ownLocked.load(std::memory_order_relaxed) ? g_own.key : nullptr;
  ownattach::g_sceneVt.store(watched ? SrVtbl() : nullptr, std::memory_order_relaxed);
  ownattach::g_watchedRoot.store(watched, std::memory_order_release);
  gbrec::g_ownAsideHint = mode == 1 && g_ownAsideAge < kOwnAsideHold;
  gbrec::g_ownKey.store(mode == 2 && g_ownLocked.load(std::memory_order_relaxed) ? g_own.key : nullptr,
                        std::memory_order_release);
}

// CockpitTrueIpdLog's world-pass trace (WorldTrace, below): traced executions per load, the radius around the eyes.
constexpr int kWorldTraceMax = 6;
constexpr double kWorldTraceDist = 12.0;
enum WorldTracePass { kTraceWorld, kTraceDecal, kTraceTransparent, kTraceTransparentDecal, kTraceWorldPasses };
int g_worldDumps[kTraceWorldPasses] = {};
uint64_t g_worldTraceNext[kTraceWorldPasses] = {};
void WorldTrace(void** vec, int t, uint32_t tag, WorldTracePass pass);
