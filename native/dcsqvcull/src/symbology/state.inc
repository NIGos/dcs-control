// The render thread's state, bound state kept and put back, GPU timestamps
// Part of symbology.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Render-thread state
// ---------------------------------------------------------------------------

// Per view, kept across frames: what is learnt (Field: pure, offline replayed) and DCS's HDR target of its overlay pass.
struct Learn : Field {
  ID3D11Resource* tex = nullptr;  // DCS's HDR target (reference)
  ID3D11ShaderResourceView* srv = nullptr;
  UINT sub = 0;
  uint32_t bx = 0, by = 0, bw = 0, bh = 0;
  bool tgtOk = false;
  ID3D11Resource* ldr = nullptr;  // the tone map's target (reference) and its UNORM view (FinalizeE reads it)
  ID3D11ShaderResourceView* ldrSrv = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;  // R99: the RTV the target was learnt through (reference: its pointer is unique)
  // A late helmet's target (OverlayLDRPass): its RTV and resource (references) and a UNORM view of it.
  ID3D11RenderTargetView* lateRtv = nullptr;
  ID3D11Resource* lateTex = nullptr;
  ID3D11ShaderResourceView* lateSrv = nullptr;
  bool boxOk = false;  // the box (bx .. bh) came from that target: no HDR target was learnt
  bool HasBox() const { return tgtOk || boxOk; }
};
Learn g_l[kViews];
inline Wide Wanted(unsigned flags, unsigned views, const Learn* learn, uint32_t normal) {
  Wide w{};
  if (flags & (kWhole | kArmed | kReserve)) {
    for (int v = 2; v < 4; ++v) {
      if (!(views & (1u << v))) continue;
      const uint32_t view = std::max(learn[v].bw, learn[v].bh), side = view > kMaxWide ? kWideCut : view;
      if (side > normal) {
        w.side = std::max(w.side, side);
        w.eyes |= 1u << (v - 2);
      }
    }
  }
  return w;
}
// The side a view's window may have when it is not the whole view: the standard one, or in a focus view too wide for a
// whole window what the atlas gives it (kWideCut once built).
inline uint32_t CutCap(int v, const Learn& l, uint32_t normal, uint32_t cap) {
  return v >= 2 && std::max(l.bw, l.bh) > kMaxWide ? std::max(normal, cap) : normal;
}
// Keep using the previous valid atlas throughout the asynchronous build.
// Pre-warm only for an explicitly bound comparison, retain until mission reset.
bool UpdateWide() {
  if (g_wideFailed) {  // refused: the standard capacity again (EnsureLatePre; a failed build did it itself)
    const bool back = g_wanted.eyes != 0;
    g_wanted = {};
    return back;
  }
  if (!g_wanted.eyes && !(g_frameFlags & (kWhole | kArmed | kReserve))) return false;
  const auto next = Wanted(g_frameFlags, g_helmetViews.load(), g_l, g_capFocus.load());
  if (next == g_wanted) return false;
  g_wanted = next;
  return true;
}
inline bool WholeView(unsigned flags, unsigned views, int v, const Learn& l, uint32_t cap) {
  return v >= 2 && (flags & kWhole) && (views & (1u << v)) && l.bw && l.bh && l.bw <= cap && l.bh <= cap;
}
AlphaHold g_alphaHold;  // render thread: emission_flags::alpha_valid as published
uint32_t g_alphaGen = 0;  // the generation g_alphaHold belongs to (R97: its latch lasts the generation)
csy::FocusLayout g_lastFocus{};  // the last frame's focus layout (a frame without poses publishes it again)
// Per view, this frame.
struct FrameView {
  bool sample = false;
  uint32_t firstRow = 0, rows = 0;
  bool seen = false;       // its OverlayHDRPass began this frame (the record is this frame's)
  bool armed = false;      // its replay's records are reported (window, scan or the target learnt)
  bool win = false, overflow = false, scan = false, learnOnly = false;
  bool hudOnly = false;    // R97: the helmet's runs are not accumulated (the union overflowed, the HUD alone fits)
  bool clip = false;       // #64: the window is the helmet's, cut to the capacity (HelmetClipWindow)
  bool helFirst = false;   // #64 R2 #4: the HUD's runs are not accumulated (HUD + helmet overflowed, the helmet kept)
  uint32_t wx = 0, wy = 0, ww = 0, wh = 0;  // the window (view pixels)
  bool tgtChecked = false, tgtBad = false;
  int cur = 0;             // the open run's type (0: none / COMMON)
  bool accInit = false;    // a type 1 / 2 run was accumulated
  int runs = 0;
  bool untouched = true, overlayEnded = false;
  bool preDlss = false;    // an OverlayHDRPassDLSS after the view's record began, or a late helmet's view with one before it
  bool dlssFirst = false;  // an OverlayHDRPassDLSS before the view's record began: some symbols may be in the DLSS image
  bool written = false;    // the slot's atlas rectangle holds this frame's E
  bool toned = false;      // the tone map evaluated it
  Pose pose;               // the pose the window was chosen with
  uint8_t obsWinL = 0, obsViewL = 0, obsWinR = 0, obsViewR = 0;  // R101: the sides it showed (DecideWindow's)
  bool lateBad = false;    // the OverlayLDRPass: its target is not usable this frame
  bool late = false;       // a late helmet's run was taken: E holds it
  bool empty = false;      // nothing to take out, published all the same (PadSiblings)
  bool lateOnly = false;   // the view had no OverlayHDRPass: its record began at the OverlayLDRPass
  int toneOp = -1;         // R97: the timestamp pair of the tone-map draw with the second evaluation
  bool probe = false;      // scene overlays: the view's helmet runs are judged this frame
  bool dim = false;        // a tint over symbols already accumulated is open (type kVeil)
  int slot = -1;           // the open run's statistics slot
  bool hel = false;        // a helmet run (its elements known as overlays aside)
  bool ran = false;        // its helmet runs were judged as a whole
  uint64_t next = 0;       // searching: the record's element when it is one to judge in this frame, else 0
  uint64_t elem = 0;       // the open helmet run's
  bool fixed = false;      // the open helmet run's symbols stand still on the aircraft or the world (helmet_fixed.h)
  bool fixedNext = false;  // the record's
  int turns = 0;           // helmet runs begun because that changed
};
// The elements that tint the scene (render thread). Helmet runs that tint two rows of a periphery view's 32 x 32 tiles
// or more, over 20 columns (70 of about 110 degrees: no helmet display is that wide), start a search: the helmet's
// symbols stay in the image for a few frames (the HUD's go on) and the elements are judged one by one, 8 a frame, the last
// drawn first in one eye, the first drawn first in the other. What is found stays out of the symbology for good, asked
// again every 300 frames; the rest is taken as ever. The runs are judged on every 8th frame and with the scans, in the
// periphery views (a helmet display's own picture, about 40 x 30 degrees, can fill a focus view, never a periphery one).
// No work per record while nothing is known but one comparison. An AH-64D draws up to 176 helmet elements a view.
constexpr int kVeil = 3;                     // Record's type of such an element: in the image, no symbols
constexpr uint64_t kVeilEvery = 8;           // frames between two probes of the helmet runs
std::atomic<uint64_t> g_veilPause{600};      // frames after a search that found nothing; also for views to show symbols again
constexpr uint64_t kVeilSearchMax = 120;     // frames a search may last (it goes on with the next probe)
std::atomic<uint64_t> g_veilCheck{300};      // frames between two checks of a known element (tests shorten it)
constexpr int kVeilMiss = 3;                 // checks in a row that show symbols and no tint: it is no overlay
constexpr uint32_t kVeilRuns = 64, kVeilRunCols = 20;  // the start: tinted tiles, the columns they span
constexpr uint32_t kVeilOne = 48, kVeilOneCols = 12;   // one element (the F-15E's and M-2000C's visor is two halves)
constexpr uint32_t kVeilFew = 4;             // fewer tinted tiles: no overlay in these runs
std::atomic<uint64_t> g_veilFound{0}, g_veilSearches{0}, g_veilRuns{0}, g_veilDims{0}, g_veilWrong{0};
struct SceneVeil {
  struct Elem {
    uint64_t key = 0, seen = 0, check = 0;
    int miss = 0;
  };
  Elem e[kVeilSlots];
  int n = 0;
  bool search = false, over = false;
  uint64_t since = 0, notBefore = 0;
  int found = 0, asked = 0, out = 0;         // of this search: found, asked, not answered yet
  unsigned done = 0;                         // the views without an element left to ask (bits 0 / 1)
  // Every element asked (open addressing) and the search it was last asked in; kept from one search to the next.
  static constexpr uint32_t kSeen = 1024;
  uint64_t key[kSeen] = {};
  uint32_t in[kSeen] = {}, used = 0, no = 0;
  std::vector<uint64_t> list;                // the searched view's helmet elements this frame, in the order drawn
  uint64_t pick[2][kVeilSlots] = {};         // each view's elements to judge in its next frame
  int nPick[2] = {};
  uint64_t slotKey[kVeilSlots] = {};         // this frame's slots
  int nSlot = 0;
  unsigned recheck = 0;                      // helmet views that held the overlay and have shown no symbols since
  uint64_t recheckFrom = 0, partFrom = 0;
  int Find(uint64_t k) const {
    for (int i = 0; i < n; ++i)
      if (e[i].key == k) return i;
    return -1;
  }
  bool Known(uint64_t k, uint64_t frame) {
    const int i = Find(k);
    if (i >= 0) e[i].seen = frame;
    return i >= 0;
  }
  void Add(uint64_t k, uint64_t frame) {
    if (Find(k) >= 0) return;
    int at = n;
    if (n < kVeilSlots) ++n;
    else for (int i = at = 0; i < kVeilSlots; ++i) if (e[i].seen < e[at].seen) at = i;
    e[at] = {k, frame, frame + g_veilCheck, 0};
    ++found, ++g_veilFound;
  }
  void Drop(int i) { e[i] = e[--n]; }
  uint32_t At(uint64_t k) const {
    uint32_t i = static_cast<uint32_t>(k) & (kSeen - 1);
    while (key[i] && key[i] != k) i = (i + 1) & (kSeen - 1);
    return i;
  }
  void Ask(uint64_t k) {
    const uint32_t i = At(k);
    if (!key[i]) key[i] = k, ++used;
    in[i] = no, ++asked, ++out;
  }
  void Unask(uint64_t k) { in[At(k)] = 0, --asked, --out; }  // (not drawn, or its answer lost: later again)
  bool Picked(int v, uint64_t k) const {
    for (int i = 0; i < nPick[v]; ++i)
      if (pick[v][i] == k) return true;
    return false;
  }
  void Start(uint64_t frame) {
    search = true, over = false;
    since = frame;
    found = asked = out = 0;
    done = 0;
    nPick[0] = nPick[1] = 0;
    ++no;
    if (used > kSeen / 2) memset(key, 0, sizeof(key)), memset(in, 0, sizeof(in)), used = 0;
  }
  // The view's next elements: first those no search has asked yet, then those asked in an earlier one.
  void Pick(int v) {
    nPick[v] = 0;
    for (int pass = 0; pass < 2 && nPick[v] < kVeilSlots; ++pass)
      for (size_t i = 0; i < list.size() && nPick[v] < kVeilSlots; ++i) {
        const uint64_t k = list[v ? i : list.size() - 1 - i];
        const uint32_t a = At(k);
        if (pass ? (!key[a] || in[a] == no) : key[a] != 0) continue;
        if (used >= kSeen - 1 && !key[a]) continue;
        Ask(k);
        pick[v][nPick[v]++] = k;
      }
    if (nPick[v]) done &= ~(1u << v);
    else done |= 1u << v;
  }
};
SceneVeil g_veil;
bool g_testNoVeil = false;  // tests: as before GitHub #79
// Tests: the first version's faults (review of 2eae4f0e): 1 the views forgotten with every search, 2 no window at all while
// searching, 4 a known element never asked again, 8 the alpha latched off by the overlay, 16 the narrower start.
unsigned g_testVeil = 0;
inline uint64_t VeilKey() { return ckipd::ocpu::ElemBase(ckipd::ocpu::g_symObj[0], ckipd::ocpu::g_symObj[1], 2, 0); }
// The verdict on a slot's words: `tiles` of 1024 tinted, and the columns they span of 32.
inline bool VeilTinted(uint32_t tiles, uint32_t cols, uint32_t least, uint32_t span) {
  if (tiles < least || !cols) return false;
  int lo = 0, hi = 31;
  while (!(cols >> lo & 1)) ++lo;
  while (!(cols >> hi & 1)) --hi;
  return static_cast<uint32_t>(hi - lo + 1) >= span;
}
FrameView g_fv[kViews];
// The helmet symbols that stand still, by view, and the runs of them taken.
helfix::View g_fixed[kViews];
constexpr int kFixedTurns = 8;  // runs a view's frame may begin for them (AH-64D: its diamond is one block, 2)
std::atomic<uint64_t> g_fixedRuns{0}, g_fixedFrames{0};
std::atomic<int> g_fixedNow{0};  // the most a view had at once, in the last frame with one
uint64_t g_frameN = 0;     // frames begun with the symbology (render thread)
// The frame's records are all in: learnt from, and whether the next frame's are read.
void EndFixed() {
  int most = 0;
  for (helfix::View& f : g_fixed) {
    f.End(g_frameN);
    most = std::max(most, f.Known());
  }
  if (most) g_fixedNow = most, g_fixedFrames++;
  ckipd::ocpu::g_symWantPlace = g_symHelmetFixed.load(std::memory_order_relaxed);
  ckipd::ocpu::g_symPlace.ok = false;
}
int64_t g_lastDt = 0;      // the last committed paired displayTime
Pose g_lastPose[kViews];   // the last committed submitted pose per view
uint32_t g_lastResetGen = 0;
bool g_posed = false;      // this frame's commit read DCS's submitted poses (g_lastPose is this frame's)
uint32_t g_posedN = 0;     // R115: the views of them (g_lastPose[v] is this frame's for v < g_posedN only)
int g_lateView = -1;       // the view whose OverlayLDRPass is open with its records reported
int g_watch = -1;          // the view whose OverlayHDRPass ended and whose ToneMappingPass has not begun
// R115: the fault latch is ovl_cpu.h's (its SEH handlers set it; R95's was never set): the export stops until the
// next install (NoteInstall clears it); logged once (TickRenderPoint).
std::atomic<bool>& g_fault = ckipd::ocpu::g_symFault;
bool g_faultLogged = false;  // (config thread)
// R97: the cost breakdown. GPU operations by kind (timestamps on every kTimeEvery-th frame only: R96's render thread
// paid two query Ends per operation and their GetData every frame); render-thread time by stage.
enum GpuCat : int { kGCopy, kGAcc, kGScan, kGFinal, kGTone, kGCats };
enum CpuCat : int { kCWin, kCRec, kCTone, kCCommit, kCEnd, kCCats };
constexpr uint64_t kTimeEvery = 8;
bool g_timed = false;       // this frame is timed (render thread)
// Statistics / timing ring (render thread).
struct RingMeta {
  bool pending = false, timed = false;
  uint64_t frame = 0;
  uint32_t epoch = 0;       // R115: the learn epoch (g_learnEpoch) it was queued in
  int ops = 0;
  uint8_t cat[kTsOps] = {};
  bool armed[kViews] = {}, seen[kViews] = {};
  StatMeta sm[kViews];
  // Scene overlays: a frame of the search (its elements in slots 0 .. veilN - 1), or else the helmet runs judged as a
  // whole (veilRan's views, slots 0 / 1) and known elements asked again (slots 2 .. veilN - 1). veilNone: the views
  // without a helmet run; veilHel: a helmet run went into the symbology.
  bool veilSearch = false, veilHel = false;
  int veilN = 0;
  unsigned veilRan = 0, veilNone = 0;
  uint64_t veilKey[kVeilSlots] = {};
};
RingMeta g_ring[kRing];
int g_ringCur = 0;          // this frame's ring entry
uint32_t g_voteWin[kViews][4] = {};  // R97: the windows of the last read-back (the alpha vote's "still")
bool g_voteWinOk = false;
uint32_t g_learnEpoch = 0;  // R115: ResetLearn's count: a read-back queued before the last reset is not learnt

// Statistics (any thread).
std::atomic<uint64_t> g_frames{0}, g_commits{0}, g_viewsPresent{0}, g_viewsWin{0}, g_overflows{0}, g_scans{0},
    g_runs{0}, g_noTarget{0}, g_tgtLearns{0}, g_preSame{0}, g_touched{0}, g_preDlss{0}, g_noTone{0}, g_edges{0},
    g_learnCol{0}, g_learnHel{0}, g_pupilFrames{0}, g_noRenderPoint{0}, g_predicted{0}, g_predictFallback{0},
    g_alphaValid{0}, g_alphaInvalid{0}, g_readbacks{0}, g_resets{0}, g_ringFull{0}, g_focusRepeats{0},
    g_hudOnlyViews{0}, g_alphaVotes[3] = {}, g_cbWrites{0}, g_recentViews{0}, g_staleReadbacks{0}, g_noPoseViews{0},
    g_helClipViews{0}, g_helFirstViews{0},  // #64
    g_fovMoved{0};       // focus views drawn with a FOV DCS did not locate (DrawnPose)
// RC live (REVIEW_R3 #1 could not be shown in a log): each view's last cut-window centre in its pixels and what it was
// centred on (0 none yet, 1 head, 2 gaze, 3 the view's axis), for the cost line (StatsText), no line of its own.
std::atomic<int> g_ctrX[kViews] = {}, g_ctrY[kViews] = {}, g_ctrSrc[kViews] = {};
std::atomic<ULONGLONG> g_lastCommitMs{0};
std::mutex g_statMu;
// under g_statMu: GPU us per timed frame by kind, render-thread us per frame by stage
double g_gpuCat[kGCats] = {}, g_gpuUsMax = 0, g_cpuCat[kCCats] = {}, g_cpuUsMax = 0;
uint64_t g_gpuN = 0, g_cpuN = 0;
double g_frameCpu[kCCats] = {};  // render thread: this frame's QPC sums
bool g_frameWork = false;        // render thread: this frame did symbology work (counted in the averages)

// Config-thread outputs read at the commit.
std::mutex g_qvMu;
csy::QvSettings g_qv{};           // under g_qvMu
std::atomic<uint32_t> g_qvGen{0};  // changes (0: never read)
std::atomic<bool> g_qvOk{false};
std::atomic<const dcsvr_pupil_fov::Block*> g_pupil{nullptr};  // the pupil shift layer's block (read-only view)
HANDLE g_pupilMap = nullptr;
std::wstring g_pupilName;

inline double QpcToUs() {
  static const double k = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return f.QuadPart ? 1e6 / double(f.QuadPart) : 0.0;
  }();
  return k;
}
struct CpuScope {
  LARGE_INTEGER t0{};
  int cat;
  bool on;  // [Log] CostTiming (cost_timing.h): off = no QPC pair, no frame-work mark (the cost line shows 0)
  explicit CpuScope(int c) : cat(c), on(qvcost::On()) {
    if (on) QueryPerformanceCounter(&t0);
  }
  ~CpuScope() {
    if (!on) return;
    LARGE_INTEGER t1;
    QueryPerformanceCounter(&t1);
    g_frameCpu[cat] += (t1.QuadPart - t0.QuadPart) * QpcToUs();
    g_frameWork = true;
  }
};

std::atomic<bool> g_testRenderPoint{false};  // tests: the records are reported by the test (ckipd not installed)
inline bool RenderPoint() {
  return g_testRenderPoint.load(std::memory_order_relaxed) ||
         (ckipd::ocpu::Installed() && ckipd::ocpu::g_slotRender != nullptr);
}
// The frame writes the companion (cockpit_mask.h BeginFrame sets g_f.sym) and its objects exist.
inline bool Ready() {
  return g_f.begun && !g_f.skipped && g_f.slot >= 0 && g_f.sym && g_r.haveSym && g_b.ok &&
         !g_fault.load(std::memory_order_relaxed) && g_s.ctx;
}

// The window of a late helmet's target before its run (RunStart's `pre` is the HDR target's format). Made at the first
// such run, as large as the largest window capacity, so an aircraft without a late helmet never has it.
struct LatePre {
  ID3D11Texture2D* tex = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  uint32_t side = 0;
  uint32_t failed = 0;  // the smallest side without memory: not asked for again until the next mission
};
LatePre g_lp;
std::atomic<uint64_t> g_lateRuns{0}, g_lateBad{0}, g_lateViews{0}, g_lateAfter{0};
// Its runs seen but not taken, by reason (another target: g_lateBad), and the frames with one taken, by view: which eye
// DCS draws a crew menu in, and what frame generation got of it (LateText).
enum LateLeft : int { kLeftNew, kLeftSearch, kLeftLarge, kLeftHud, kLeftMemory, kLeftKinds };
std::atomic<uint64_t> g_lateLeft[kLeftKinds] = {}, g_lateOf[kViews] = {};
std::atomic<int> g_lateNote{0};  // what the target was, logged once: 1 taken, 2 another format or box
std::atomic<uint32_t> g_lateMemTest{~0u};  // tests: a larger side has no memory
bool EnsureLatePre(uint32_t side) {
  if (g_lp.srv && g_lp.side >= side) return true;
  if (!side || (g_lp.failed && side >= g_lp.failed)) return false;
  ID3D11Texture2D* tex = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  D3D11_TEXTURE2D_DESC d{};
  d.Width = d.Height = side;
  d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
  d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  if (g_lateMemTest.load(std::memory_order_relaxed) < side || FAILED(g_r.dev->CreateTexture2D(&d, nullptr, &tex)) ||
      FAILED(g_r.dev->CreateShaderResourceView(tex, nullptr, &srv))) {
    RelP(tex);
    g_lp.failed = side;
    if (g_r.wide.eyes) g_wideFailed = true;  // Best's size: UpdateWide goes back to the standard one at this frame's end
    Log("symbology: no memory for the helmet symbols drawn after the tone map (%u x %u)%s", side, side,
        g_r.wide.eyes ? "; the standard capacity until the next mission" : "");
    return false;
  }
  RelP(g_lp.srv);
  RelP(g_lp.tex);
  g_lp.tex = tex;
  g_lp.srv = srv;
  g_lp.side = side;
  return true;
}

// The release of DCS's targets (the uninstall's HoldRes / ReleaseAll, a device change).
void ReleaseTargets() {
  for (Learn& l : g_l) {
    RelP(l.rtv);  // R99
    RelP(l.srv);
    RelP(l.tex);
    RelP(l.ldrSrv);
    RelP(l.ldr);
    RelP(l.lateRtv);
    RelP(l.lateSrv);
    RelP(l.lateTex);
    l.tgtOk = l.boxOk = false;
  }
  RelP(g_lp.srv);
  RelP(g_lp.tex);
  g_lp.side = 0;
  g_lateView = -1;
  ckipd::ocpu::g_symViews = 0;
}
// Everything learnt dropped (a mission event, the install). R97: the alpha flag's latch stays (it lasts the
// generation); its qualifying run restarts.
void ResetLearn() {
  for (helfix::View& f : g_fixed) f = {};
  g_veil = SceneVeil{};
  g_helmetViews.store(0);
  g_learnResets.fetch_add(1, std::memory_order_release);
  RelP(g_b.diagSrv);
  RelP(g_b.diag);
  g_b.diagW = g_b.diagH = 0;
  RelP(g_lp.srv);  // (the next aircraft may have no late helmet)
  RelP(g_lp.tex);
  g_lp.side = g_lp.failed = 0;
  g_wideFailed = false;
  for (Learn& l : g_l) {
    static_cast<Field&>(l) = Field{};
    RelP(l.lateRtv);
    RelP(l.lateSrv);
    RelP(l.lateTex);
  }
  g_alphaHold.run = 0;
  g_voteWinOk = false;
  ++g_learnEpoch;  // R115: the ring's pending read-backs (up to kRing - 1 frames of the previous aircraft) not learnt
  g_resets++;
}

// ---- GPU timing (one disjoint query per timed frame, a timestamp pair per operation) ----
void TsBegin(int& op, int cat) {
  op = -1;
  if (!g_timed) return;
  RingMeta& m = g_ring[g_ringCur];
  if (m.pending || !g_b.dj[g_ringCur] || g_tsOps >= kTsOps) return;
  if (!g_ringOpen) {
    g_s.ctx->Begin(g_b.dj[g_ringCur]);
    g_ringOpen = true;
  }
  op = g_tsOps++;
  m.cat[op] = static_cast<uint8_t>(cat);
  g_s.ctx->End(g_b.ts[g_ringCur][op][0]);
}
void TsEnd(int op) {
  if (op >= 0) g_s.ctx->End(g_b.ts[g_ringCur][op][1]);
}
