// Shared state; the render thread's state and the checks of what DCS bound
// Part of color_pass.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Shared state: the config thread writes, the render thread reads
// ---------------------------------------------------------------------------
inline std::atomic<int> g_mode{0};        // effective mode (ini [Color] Mode, or the hotkey's choice)
inline std::atomic<int> g_timing{0};      // [Color] Timing
inline std::atomic<int> g_fxStockShader{1};  // R57 (dev A/B, tests): 0 = Mode 0 + effects on the full psFx
inline std::atomic<int> g_verifyReq{0};
inline std::atomic<int> g_armRepair{3};   // R47 [Color] ArmRepair (dev A/B): 1 table normalize, 2 toggle points
   // [Color] VerifyProbe: frames to verify (dev)
inline std::mutex g_paramMutex;
inline cgrade::ModeParams g_params[3];    // [1] Fix, [2] Enhanced (index 0 unused)
inline std::atomic<uint32_t> g_paramVer{0};
inline std::atomic<bool> g_sunValid{false};
inline std::atomic<float> g_sunY{0.0f};
inline std::atomic<bool> g_fault{false};  // a fault in our part: off until the payload restarts
// R77: a mission load / slot change / simulation stop (main.cpp OnMissionEvent): the eye-like adaptation state
// belongs to the previous scene; the render thread resets it at its next tone map (as vrfx::g_fxResetGen).
inline std::atomic<uint32_t> g_adaptResetGen{0};
inline void NoteMissionEvent() { g_adaptResetGen.fetch_add(1, std::memory_order_acq_rel); }
// R81: a colour mode switch seen by the config thread (Tick). In Mode 0 without VrFx and timing, fixation depth is
// off and no tone map of ours runs, so the render thread never sees Mode 0 itself: this generation tells it that
// the mode was switched (Enhanced -> Off -> Enhanced resets even within the 1 s gap).
inline std::atomic<uint32_t> g_modeGen{0};
inline std::atomic<int> g_modeFrom{-1};  // R81: the mode before the config thread's last switch (the reset log)
// R81: why the adaptation state is reset (bits; the reset log line names them).
enum ResetWhy : uint32_t { kRsStart = 1, kRsMode = 2, kRsGap = 4, kRsMission = 8, kRsParams = 16 };
// R81: the last logged reset (the log line's values; tests read them).
struct ResetLog {
  uint32_t why = 0;
  int fromMode = -1, toMode = 0;
  double gapSec = 0;
  float before = 0, after = 0, target = 0, dcs = 0, peri = 0, focus = 0;
  uint32_t validBefore = 0, validAfter = 0;
};
inline ResetLog g_resetLog;                      // render thread writes before g_resetLogged++
inline std::atomic<uint32_t> g_resetLogged{0};   // reset log lines written
// R95: the symbology export (cockpit_mask.h's symbology.h) evaluates the tone map a second time in this draw. Its
// query (render thread, ToneDrawPre) gives the view's bindings when the view has E this frame; done reports the draw.
// With it the draw is ours in every mode: [Color] Mode 0 runs the stock replica (psFxStock, R57: DCS's output).
struct SymBind {
  ID3D11Buffer* cb = nullptr;                // PS b10: the window, the atlas origin, the alpha switch
  ID3D11ShaderResourceView* acc = nullptr;   // PS t25: the accumulated HDR change of the symbology draws (window)
  ID3D11UnorderedAccessView* out = nullptr;  // OM UAV 1: the emission atlas of this frame's slot
};
constexpr UINT kPsSymCbSlot = 10, kPsSymSrvSlot = 25, kPsSymUavSlot = 1;
inline std::atomic<bool> g_symWant{false};  // [Perception] SymbologyExport (with the mask export): our pass is wanted
inline std::atomic<int> g_symPsReady{0};    // the QV_SYM shaders exist in g_obj (1; stored after they are made)
inline bool (*g_symQuery)(int v, ID3D11Resource* t0, SymBind* out) = nullptr;  // set once before any draw hook
inline void (*g_symDone)(int v, bool written) = nullptr;
inline void (*g_symDrawBegin)(int v) = nullptr;  // R97: right before the draw with the second evaluation (its GPU time)
inline int64_t g_symBindQpc = 0;  // R97: render thread: QPC ticks binding / restoring our slots this frame (symbology.h)
inline ID3D11UnorderedAccessView* g_symTestC = nullptr;  // tests (QV_SYM_TEST shaders): C's bytes, OM UAV 2
inline std::atomic<uint64_t> g_symDraws{0}, g_symNoPs{0};
inline std::atomic<ID3D11Device*> g_devSeen{nullptr};  // DCS's device as seen on the render thread (AddRef'd)
inline std::atomic<Objects*> g_obj{nullptr};            // ready objects (owned by the config thread)
inline Objects g_objStore;

inline bool Wanted() {
  return (g_mode.load(std::memory_order_relaxed) != 0 || g_timing.load(std::memory_order_relaxed) != 0 || vrfx::Wanted() ||
          g_symWant.load(std::memory_order_relaxed)) &&
         !g_fault.load(std::memory_order_relaxed);
}

// Statistics (render thread adds, config thread reads and clears)
enum Reject { kRjNoObjects, kRjTarget, kRjSize, kRjUnknownSize, kRjHdr, kRjLum, kRjCb, kRjLut, kRjCount };
inline const char* const kRejectNames[kRjCount] = {"objects not ready", "target not R8G8B8A8_UNORM 2D", "size not the view's",
                                                   "view size not learnt yet", "t0 not an RGBA16F 2D texture of that size",
                                                   "t1 not the luminance buffer", "b0 not cbTonemapParams", "3D LUT bound"};
inline std::atomic<uint64_t> g_swaps[4] = {}, g_rejects[kRjCount] = {}, g_timedFrames{0}, g_lostSets{0};
// R46: HMD tone maps left unswapped while a mode was on (per view; [4] = view unknown), any cause (reject, arm
// refused, no draw reached): each one is a stock (grey) image in that view for a frame. Since the last log line /
// since start. And swaps of unknown-view tone maps (first partial frame after fixation depth installs).
inline std::atomic<uint64_t> g_miss[5] = {}, g_missTotal{0}, g_swapUnknown{0};
// R47: why (since the last 10 s line): kMissReject the bound-state check said no (its reason is in "not swapped"),
// kMissArm our draw arm was refused (another module holds the context table), kMissBypass armed but DCS's tone-map
// draw never reached our draw hook (d3d11 put its "after flush" entries into the table after the arm and nothing
// re-armed before the draw). Not a miss: a tone map while our objects are still being created (the first switch to a
// mode after the payload loads; the image changes about a second later, no dropout) -> g_missPending.
enum MissWhy { kMissReject, kMissArm, kMissBypass, kMissWhyCount };
inline std::atomic<uint64_t> g_missWhy[kMissWhyCount] = {}, g_missPending{0};
// R83 D1: the mode in effect for the frame of the latest miss (0: Mode 0 with VrFx), for the MISSED line (cfg.mode at
// log time can already be the next mode).
inline std::atomic<int> g_missMode{0};
inline std::atomic<double> g_gpuUs{0.0}, g_gpuViewUs[4] = {};
inline std::atomic<float> g_rbAdapted{0}, g_rbDcs{0}, g_rbTarget{0}, g_rbPeri{0}, g_rbFocus{0}, g_rbEc{0}, g_rbWaited{0};
inline std::atomic<uint32_t> g_rbValid{0};
// R50: glare / night-vision low-pass runs per eye, skips (periphery too large for the allocation), projection
// copies per view (copied from VS / PS b7, or missing: zeros written, the view gets no glare); the read-back
// projections (P00, P11, ox, oy) and eye stamps for the 10 s log; debug output (dev / tests / preview).
inline std::atomic<uint64_t> g_glareRuns[2] = {}, g_glareTooBig{0}, g_glareWide{0}, g_projCopied[4] = {}, g_projMissing[4] = {};
inline std::atomic<float> g_rbProj[4][4] = {}, g_rbStamp[2] = {};
inline std::atomic<int> g_glareDebug{0};
inline std::atomic<uint64_t> g_glareTexFailed{0};  // C3: the first-use textures could not be made
inline std::atomic<bool> g_rbFresh{false};
inline std::atomic<float> g_rbFxLum{0};  // R51: DCS's adapted luminance copied at view 0 (pupil estimate)
inline std::atomic<bool> g_rbWant{false};
// The head's straight ahead per eye (vrfx::HeadForward; render thread). 0,0, each eye's own axis, until DCS's eye poses
// were read back; the angle between the eyes does not change in flight.
inline float g_headForward[2][2] = {};
// The state buffer holds view 0's pose of this frame beside view 1's of the frame before (render thread).
inline bool g_eyesSplit = true;

// ---------------------------------------------------------------------------
// Render thread
// ---------------------------------------------------------------------------
// R46: the view an armed tone map belongs to when its frame's view count is not trustworthy (the first, partial
// frame after fixation depth installs: hmdOrd counts CopyToHMDPass ends since a frame start it never saw). Such a
// draw is swapped all the same (no grey frame), only the per-view extras (meters, adaptation, EC copy, timing) skip.
inline constexpr int kViewUnknown = 4;
inline constexpr int kMaxSizes = 8;
inline constexpr double kAdaptGapSec = 1.0;  // R77: a longer gap between our tone maps starts the adaptation anew
struct Rt {
  UINT ldrW[4] = {}, ldrH[4] = {};  // learnt from the views' CopyToHMDPass source (per view: for the log only)
  // R46: the HMD image sizes seen at any view's CopyToHMDPass. The tone-map check accepts any of them: a view index
  // that is wrong for a frame (the size flip of the R46 log: view 0 "learnt" a focus size) can no longer reject a
  // genuine HMD tone map. A non-HMD target (mirror) has none of these sizes.
  UINT knownW[kMaxSizes] = {}, knownH[kMaxSizes] = {};
  int knownN = 0, knownNext = 0;
  int learnFrames = 32;             // HMD views left to learn (CopyToHMDPass draw arms; 8 frames of 4 views)
  ULONGLONG lastRelearn = 0;
  int lastView = 99;
  uint32_t frame = 0;
  LARGE_INTEGER lastQpc{};
  bool frameCbDone = false;
  uint32_t paramVer = ~0u;
  cgrade::ModeParams p[3];
  int lastMode = -1;
  bool resetNext = true;
  uint32_t adaptGen = 0;  // R77: g_adaptResetGen at the last reset request
  uint32_t modeGen = 0;   // R81: g_modeGen at the last reset request
  // R81: the pending reset's reasons (with resetNext), and those of this frame's constant buffer (cbReset: built
  // with qReset; the adaptation dispatch at view 0 consumes it)
  uint32_t resetWhy = kRsStart;
  int resetFrom = -1;
  double resetGap = 0;
  bool cbReset = false;
  uint32_t cbWhy = 0;
  int cbFrom = -1;
  double cbGap = 0;
  // R81 reset log: 0 idle, 1 "before" copied at the reset dispatch (the next dispatch copies "after": the snap),
  // 2 both copied, read back (never waiting) a few frames later
  int rsPhase = 0, rsAge = 0, rsTo = 0;
  uint32_t rsWhy = 0;
  int rsFrom = -1;
  double rsGap = 0;
  // the swap in progress
  bool swapped = false;
  ID3D11PixelShader* oldPs = nullptr;
  ID3D11ClassInstance* oldInst[8] = {};
  UINT oldInstN = 0;
  ID3D11Buffer* oldCb = nullptr;
  ID3D11ShaderResourceView* oldSrv = nullptr;
  // R50: PS b12, t17..t21, s15 (ours during the swap)
  ID3D11Buffer* oldViewCb = nullptr;
  ID3D11ShaderResourceView* oldAux[kPsAuxN] = {};
  ID3D11SamplerState* oldSampler = nullptr;
  bool auxOn = false, glareOn = false, streakOn = false, lowOn = false;  // this frame's constant buffer
  bool cbStock = false;  // R57: this frame's constant buffer is vrfx::StockCb (Mode 0 + effects, no debug)
  // R95: the symbology's slots saved around the swapped draw (symView >= 0: bound for that view)
  int symView = -1;
  ID3D11Buffer* oldSymCb = nullptr;
  ID3D11ShaderResourceView* oldSymSrv = nullptr;
  ID3D11UnorderedAccessView* oldSymUav[2] = {};
  // timing
  int qCur = -1;
  uint32_t qFrame = 0;
  // state readback
  int rbSlot = 0, rbPending = -1, rbAge = 0;
  bool rbEyes = false;  // the pending copy holds both eyes' poses of one frame
  // verify probe (dev)
  int verifyLeft = 0;
};
inline Rt g_rt;

inline bool NeedLearn() { return g_rt.learnFrames > 0; }
inline bool SizeKnown(UINT w, UINT h) {
  for (int i = 0; i < g_rt.knownN; ++i)
    if (g_rt.knownW[i] == w && g_rt.knownH[i] == h) return true;
  return false;
}
inline void AddSize(UINT w, UINT h) {
  if (!w || !h || SizeKnown(w, h)) return;
  const int i = g_rt.knownN < kMaxSizes ? g_rt.knownN++ : g_rt.knownNext;
  g_rt.knownNext = (i + 1) % kMaxSizes;
  g_rt.knownW[i] = w, g_rt.knownH[i] = h;
}
inline void NoteLdr(int v, UINT w, UINT h) {
  if (v < 0 || v > 3 || !w || !h) return;
  AddSize(w, h);
  if (g_rt.ldrW[v] != w || g_rt.ldrH[v] != h) {
    g_rt.ldrW[v] = w, g_rt.ldrH[v] = h;
    if (g_log) g_log("colour: HMD view %d image %ux%u (its CopyToHMDPass source)", v, w, h);
  }
}
// At a CopyToHMDPass end (render thread): one learning view less.
inline void HmdEnd(int v) {
  if (v >= 0 && v <= 3 && g_rt.learnFrames > 0) --g_rt.learnFrames;
}
// R46 miss accounting, one HMD ToneMappingPass at a time (render thread): TonePassBegin at its begin (whether or not
// our draw arm took), ToneDrawPre marks it swapped, TonePassEnd counts a miss when a mode was on and it was not.
// R83 D1: when ToneDrawPre is reached it decides again whether the pass was due, from the state it swaps by (the
// frame's FxStep has run, vrfx::Wanted and the mode read once). TonePassBegin's decision uses the previous frame's
// effect state, so it stands only for a pass whose draw never reached the hook (arm refused / bypassed).
struct TonePass {
  bool open = false, modeOn = false, swapped = false;
  bool armed = false, reached = false;  // R47: our draw arm took; ToneDrawPre ran for this pass
  bool image = false;  // its draw was found to be the view's own tone map (whether or not we swapped it)
  int v = -1;
  int mode = 0;  // R83: the mode the decision was made with (logged with a miss)
};
inline TonePass g_tp;
// The open pass was the view's own tone map (ToneDrawPre took its image), or may have been: its draw went past our hook.
// The goggles' pass, next in the same view, is then DCS's in either case.
inline bool ToneOfView(const TonePass& p) { return p.open && (p.image || !p.reached); }
inline bool FxActive();  // R51, below
inline void TonePassBegin(int v) {
  g_tp.open = true;
  g_tp.v = v < 0 || v > kViewUnknown ? kViewUnknown : v;
  g_tp.mode = g_mode.load(std::memory_order_relaxed);
  g_tp.modeOn = (g_tp.mode != 0 || (vrfx::Wanted() && FxActive())) && !g_fault.load(std::memory_order_relaxed);
  g_tp.swapped = false;
  g_tp.armed = g_tp.reached = g_tp.image = false;
}
// R47: whether the pass's draw arm took (ColorBoundary, right after TonePassBegin).
inline void TonePassArmed(bool armed) {
  if (g_tp.open) g_tp.armed = armed;
}
// Returns the miss's MissWhy, -1 when nothing was missed (r2-nodlss5: the caller names the draw entries' owners at a
// bypass).
inline int TonePassEnd() {
  if (!g_tp.open) return -1;
  g_tp.open = false;
  if (g_tp.modeOn && !g_tp.swapped && !g_fault.load(std::memory_order_relaxed)) {
    if (!g_obj.load(std::memory_order_acquire)) {  // the first switch to a mode: objects being created, not a dropout
      g_missPending++;
      return -1;
    }
    g_miss[g_tp.v]++;
    g_missMode = g_tp.mode;  // R83: before the total (the config thread logs when the total changes)
    g_missTotal++;
    const int why = g_tp.reached ? kMissReject : g_tp.armed ? kMissBypass : kMissArm;
    g_missWhy[why]++;
    return why;
  }
  return -1;
}
// The device the render thread sees; the config thread creates our objects for it.
inline void NoteDevice(ID3D11Device* dev) {
  if (!dev || g_devSeen.load(std::memory_order_relaxed) == dev) return;
  dev->AddRef();
  if (ID3D11Device* old = g_devSeen.exchange(dev)) old->Release();
}

struct Bound {
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11ShaderResourceView* srv[16] = {};
  ID3D11Buffer* b0 = nullptr;
  D3D11_TEXTURE2D_DESC rtd{}, t0d{};
  ID3D11Resource* rtRes = nullptr;
  ID3D11Resource* t0Res = nullptr;
  void Release() {
    if (rtv) rtv->Release();
    for (auto& s : srv)
      if (s) s->Release(), s = nullptr;
    if (b0) b0->Release();
    if (rtRes) rtRes->Release();
    if (t0Res) t0Res->Release();
    rtv = nullptr, b0 = nullptr, rtRes = t0Res = nullptr;
  }
};
// The tone-map draw's bound state; kRjCount when it is DCS's HMD tone map of view v. In three steps: the target
// (CheckTarget), its size against the views' learnt sizes (the only part that changes for one set of bound views), the
// inputs (CheckInputs). The first and the last depend only on the bound views and buffers (their descriptions and
// resources never change), which small exact 2's verdict cache keeps (CheckBoundCached, below).
inline int CheckTarget(ID3D11DeviceContext* c, Bound& b) {
  c->OMGetRenderTargets(1, &b.rtv, nullptr);
  if (!b.rtv) return kRjTarget;
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  b.rtv->GetDesc(&rd);
  if (rd.Format != DXGI_FORMAT_R8G8B8A8_UNORM || rd.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D || rd.Texture2D.MipSlice)
    return kRjTarget;
  b.rtv->GetResource(&b.rtRes);
  D3D11_RESOURCE_DIMENSION dim{};
  if (!b.rtRes) return kRjTarget;
  b.rtRes->GetType(&dim);
  if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) return kRjTarget;
  static_cast<ID3D11Texture2D*>(b.rtRes)->GetDesc(&b.rtd);
  if (b.rtd.SampleDesc.Count != 1) return kRjTarget;
  return kRjCount;
}
inline int CheckSize(const Bound& b) {
  if (!g_rt.knownN) return kRjUnknownSize;
  if (!SizeKnown(b.rtd.Width, b.rtd.Height)) return kRjSize;
  return kRjCount;
}
// b.rtd from CheckTarget.
inline int CheckInputs(ID3D11DeviceContext* c, Bound& b) {
  D3D11_RESOURCE_DIMENSION dim{};
  c->PSGetShaderResources(0, 16, b.srv);
  for (int i = 0; i < 16; ++i)
    if (b.srv[i]) {
      D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
      b.srv[i]->GetDesc(&sd);
      if (sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE3D) return kRjLut;
    }
  if (!b.srv[0]) return kRjHdr;
  {
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    b.srv[0]->GetDesc(&sd);
    if (sd.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || sd.Format != DXGI_FORMAT_R16G16B16A16_FLOAT ||
        sd.Texture2D.MostDetailedMip)
      return kRjHdr;
    b.srv[0]->GetResource(&b.t0Res);
    if (!b.t0Res) return kRjHdr;
    b.t0Res->GetType(&dim);
    if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) return kRjHdr;
    static_cast<ID3D11Texture2D*>(b.t0Res)->GetDesc(&b.t0d);
    if (b.t0d.Width != b.rtd.Width || b.t0d.Height != b.rtd.Height || b.t0d.SampleDesc.Count != 1) return kRjHdr;
  }
  if (!b.srv[1]) return kRjLum;
  {
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    b.srv[1]->GetDesc(&sd);
    if (sd.ViewDimension != D3D11_SRV_DIMENSION_BUFFER && sd.ViewDimension != D3D11_SRV_DIMENSION_BUFFEREX) return kRjLum;
    ID3D11Resource* r = nullptr;
    b.srv[1]->GetResource(&r);
    if (!r) return kRjLum;
    D3D11_BUFFER_DESC bd{};
    r->GetType(&dim);
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) static_cast<ID3D11Buffer*>(r)->GetDesc(&bd);
    r->Release();
    if (dim != D3D11_RESOURCE_DIMENSION_BUFFER || bd.StructureByteStride != 8 || bd.ByteWidth < 16) return kRjLum;
  }
  c->PSGetConstantBuffers(0, 1, &b.b0);
  if (!b.b0) return kRjCb;
  D3D11_BUFFER_DESC bd{};
  b.b0->GetDesc(&bd);
  if (bd.ByteWidth < 160) return kRjCb;
  return kRjCount;
}
inline int CheckBound(ID3D11DeviceContext* c, int v, Bound& b) {
  (void)v;
  int r = CheckTarget(c, b);
  if (r == kRjCount) r = CheckSize(b);
  if (r == kRjCount) r = CheckInputs(c, b);
  return r;
}

// Small exact 2, [Color] CheckBoundCache (SMALL_EXACT2.md #11; R126 7: about 35 COM calls per tone-map draw): the
// target and input verdicts (and the descriptions and resources the draw uses afterwards) kept per set of bound views:
// RTV 0, PS SRVs 0-15, PS b0, compared by pointer. The cache holds a reference on each of them, so none can be freed
// and another object made at its address while its entry lives: an entry is the full check's result for those exact
// objects. The size step runs every time (the learnt sizes change). A hit costs the three Get calls the full check
// makes too and no description call. Render thread; the worker drops the entries (CbIdle) once no tone map came for
// 2 s, and the render thread drops an entry unused for kCbAge tone-map frames, so DCS's views are never pinned for long
// (a resolution change, a mission end). Off (the default, or [D3D] SmallExact2Off): CheckBound as before.
constexpr int kCbEntries = 8;
constexpr uint64_t kCbAge = 120;  // tone-map frames (g_rt.frame) without a use
struct CbEntry {
  bool used = false;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11ShaderResourceView* srv[16] = {};
  ID3D11Buffer* b0 = nullptr;
  int target = kRjTarget, inputs = kRjCount;  // CheckTarget's verdict; CheckInputs' (only when the target passed)
  D3D11_TEXTURE2D_DESC rtd{}, t0d{};
  ID3D11Resource* rtRes = nullptr;
  ID3D11Resource* t0Res = nullptr;
  uint64_t lastFrame = 0;
  void Release() {
    if (rtv) rtv->Release();
    for (auto& s : srv)
      if (s) s->Release(), s = nullptr;
    if (b0) b0->Release();
    if (rtRes) rtRes->Release();
    if (t0Res) t0Res->Release();
    rtv = nullptr, b0 = nullptr, rtRes = t0Res = nullptr;
    used = false;
  }
};
inline std::atomic<bool> g_cbOn{false};    // [Color] CheckBoundCache as applied
inline std::atomic<int> g_cbVerify{0};     // [Suite] CheckBoundCacheVerify: every Nth hit also runs the full check
// The render thread's check against the worker's idle drop. Nobody waits for it: a fault in a D3D call below one of our
// __except handlers leaves it taken for good (/EHsc runs no destructor there), and a wait would then stop DCS or the worker.
inline std::mutex g_cbMu;
inline CbEntry g_cbe[kCbEntries];
inline std::atomic<ULONGLONG> g_cbLastUse{0};
inline std::atomic<uint64_t> g_cbHits{0}, g_cbMisses{0}, g_cbDropped{0}, g_cbChecks{0}, g_cbDiffs{0};
inline void CbBump(std::atomic<uint64_t>& a, uint64_t n = 1) {
  a.store(a.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
}
// Drops every entry (caller holds g_cbMu).
inline void CbDropAll() {
  for (auto& e : g_cbe)
    if (e.used) e.Release(), CbBump(g_cbDropped);
}
inline bool CbSameKey(const CbEntry& e, const Bound& b) {
  if (e.rtv != b.rtv || e.b0 != b.b0) return false;
  for (int i = 0; i < 16; ++i)
    if (e.srv[i] != b.srv[i]) return false;
  return true;
}
// The answer from an entry, into b as the full check would leave it (its own references).
inline int CbAnswer(const CbEntry& e, Bound& b) {
  if (e.target != kRjCount) return e.target;
  b.rtd = e.rtd;
  b.rtRes = e.rtRes;
  if (b.rtRes) b.rtRes->AddRef();
  const int s = CheckSize(b);
  if (s != kRjCount) return s;
  b.t0d = e.t0d;
  b.t0Res = e.t0Res;
  if (b.t0Res) b.t0Res->AddRef();
  return e.inputs;
}
// Same contract as CheckBound (same verdict, the same fields of b set for the caller); b starts empty.
inline int CheckBoundCached(ID3D11DeviceContext* c, int v, Bound& b) {
  const std::unique_lock<std::mutex> lock(g_cbMu, std::try_to_lock);
  if (!lock) return CheckBound(c, v, b);
  const uint64_t frame = g_rt.frame;
  g_cbLastUse.store(GetTickCount64(), std::memory_order_relaxed);
  c->OMGetRenderTargets(1, &b.rtv, nullptr);
  if (!b.rtv) return kRjTarget;  // as CheckTarget's first step (no entry: nothing to key on)
  c->PSGetShaderResources(0, 16, b.srv);
  c->PSGetConstantBuffers(0, 1, &b.b0);
  CbEntry* hit = nullptr;
  for (auto& e : g_cbe) {
    if (e.used && frame - e.lastFrame > kCbAge) e.Release(), CbBump(g_cbDropped);  // not seen for a while
    if (e.used && !hit && CbSameKey(e, b)) hit = &e;
  }
  if (hit) {
    CbBump(g_cbHits);
    hit->lastFrame = frame;
    const int r = CbAnswer(*hit, b);
    const int n = g_cbVerify.load(std::memory_order_relaxed);
    if (n > 0 && g_cbHits.load(std::memory_order_relaxed) % n == 0) {  // the full check, compared field by field
      CbBump(g_cbChecks);
      Bound x;
      const int rx = CheckBound(c, v, x);
      bool same = rx == r && x.rtv == b.rtv;
      if (same && rx != kRjTarget)
        same = memcmp(&x.rtd, &b.rtd, sizeof(x.rtd)) == 0 && x.rtRes == b.rtRes;
      if (same && rx != kRjTarget && rx != kRjSize && rx != kRjUnknownSize)
        same = x.t0Res == b.t0Res && (!x.t0Res || memcmp(&x.t0d, &b.t0d, sizeof(x.t0d)) == 0);
      if (!same) CbBump(g_cbDiffs);
      x.Release();
    }
    return r;
  }
  CbBump(g_cbMisses);
  // A miss: the full target and input checks (also when the size would stop the stock check: they only read), kept.
  Bound x;
  CbEntry n;
  n.target = CheckTarget(c, x);
  if (n.target == kRjCount) {
    n.inputs = CheckInputs(c, x);
    n.rtd = x.rtd, n.t0d = x.t0d;
    n.rtRes = x.rtRes, n.t0Res = x.t0Res;  // x's references move into the entry
    x.rtRes = x.t0Res = nullptr;
  }
  x.Release();
  CbEntry* slot = nullptr;
  for (auto& e : g_cbe)
    if (!e.used) {
      slot = &e;
      break;
    }
  if (!slot) {  // full: the least recently used
    slot = &g_cbe[0];
    for (auto& e : g_cbe)
      if (e.lastFrame < slot->lastFrame) slot = &e;
    slot->Release();
    CbBump(g_cbDropped);
  }
  *slot = n;
  slot->used = true;
  slot->lastFrame = frame;
  slot->rtv = b.rtv, slot->b0 = b.b0;
  slot->rtv->AddRef();
  if (slot->b0) slot->b0->AddRef();
  for (int i = 0; i < 16; ++i)
    if ((slot->srv[i] = b.srv[i])) slot->srv[i]->AddRef();
  return CbAnswer(*slot, b);
}
// Worker, each second: [Color] CheckBoundCache applied; every entry dropped when it is off or when no tone map came
// for 2 s (the hooks out, the colour mode off, a menu or a load).
inline void CbTick(bool on, int verify) {
  g_cbVerify.store(verify, std::memory_order_relaxed);
  g_cbOn.store(on, std::memory_order_relaxed);
  const ULONGLONG last = g_cbLastUse.load(std::memory_order_relaxed);
  if (on && last && GetTickCount64() - last < 2000) return;
  const std::unique_lock<std::mutex> lock(g_cbMu, std::try_to_lock);
  if (!lock) return;  // next second
  bool any = false;
  for (auto& e : g_cbe) any = any || e.used;
  if (any) CbDropAll();
}

// The current parameters (render thread copy, refreshed on a version change; the lock is only contended for the
// microseconds a config write takes).
inline const cgrade::ModeParams& CurParams(int mode) {
  const uint32_t v = g_paramVer.load(std::memory_order_acquire);
  if (v != g_rt.paramVer) {
    std::lock_guard<std::mutex> lock(g_paramMutex);
    for (int i = 0; i < 3; ++i) g_rt.p[i] = g_params[i];
    g_rt.paramVer = v;
    g_rt.resetNext = true;
    g_rt.resetWhy |= kRsParams;
  }
  return g_rt.p[mode == 2 ? 2 : 1];
}

inline void Timestamp(ID3D11DeviceContext* c, Objects* o, int v, bool end) {
  if (g_rt.qCur < 0 || v < 0 || v > 3) return;
  QSet& s = o->q[g_rt.qCur];
  if (!s.open) return;
  c->End(s.ts[v * 2 + (end ? 1 : 0)]);
  if (end) s.mask |= 1u << v;
}
