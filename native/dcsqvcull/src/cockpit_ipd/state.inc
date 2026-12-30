// The render thread's state, what an upload buffer holds and how it is put back
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Render-thread state
// ---------------------------------------------------------------------------

enum Cls : int { kClsNone = 0, kClsGb = 1, kClsFwd = 2, kClsWatch = 3, kClsLight = 4, kClsOvl = 5, kClsOwn = 6, kClsOwnFwd = 7 };
// Why a view's lighting was not split (EndFrame's lightMiss log).
enum LightWhy : int {
  kLwNone = 0, kLwNoPass = 1, kLwNoDepth = 2, kLwArmFail = 3, kLwNoDraw = 4, kLwUnsplit = 5
};
const char* const kLightWhyNames[6] = {"",
                                       "no GBufferLightingPass armed",
                                       "no depth texture of the cockpit pass",
                                       "the in-pass arm was not obtained",
                                       "the draw went past the hook with DCS's b7 bound",
                                       "draws seen, none split, DCS's b7 bound (skip / no copy / not full-screen)"};

struct Known {
  ID3D11Resource* res = nullptr;  // identity only
  UINT base = 0, size = 0;
  uint64_t lastUse = 0;
};
Known g_known[4];
uint64_t g_useClock = 0;

struct ViewFrame {
  int gbCk = 0;
  bool haveOrig = false, dwReady = false, patched = false, failed = false, done = false, selfFailed = false;
  bool gated = false;  // not patched: the gPrevFrameViewProj check or the store failed
  double C[3] = {}, R[3][3] = {}, dw[3] = {}, dp[3] = {};
  // gPrevFrameViewProj (R6), from CapturePrev at the view's first cockpit upload.
  bool relHave = false, relOk = true;  // checked against the stored previous frame; the verdict
  bool captured = false;               // CapturePrev ran (the first upload was a cockpit G-buffer one)
  bool storeOk = true;                 // dpStore known and equal to the recorded Dw of the previous frame
  double dpStore[3] = {};              // Dp: sent = T(-Dp) * DCS's, previous frame of this view (verified)
  double dpRaw[3] = {};                // the translation as solved from the stored matrices (trace)
  ID3D11Resource* depthTex = nullptr;  // phase 2: the cockpit pass's depth texture (identity)
  double h = 0;                        // the frame's h this view's Dw was computed with (ComputeDw)
  bool lit = false;                    // phase 2: its cockpit pixels were lit with this Dw (split, or the b7 at it)
  int lightWhy = kLwNone;              // phase 2: why not (the last reason seen)
  // Off frame (offNext / offMulti / offView0): only the gPrev tail (Dw 0, Dp from the store) for its cockpit passes.
  bool tailOff = false;
  // Per view-frame counts (the frame dump's CSV): forward / overlay passes patched, effect uploads with an MVP
  // patched, effect uploads left (refused matrices / no restore entry), overlay passes with the arm lost.
  int fwdN = 0, ovlN = 0, mvpN = 0, mvpRejN = 0, ovlLostN = 0;
  // Overlay draws (draw probe), those with a bound effect buffer not uploaded in their pass, Maps of constant
  // buffers in the view's overlay passes.
  int ovlDraws = 0, ovlDrawsUnseen = 0, ovlMaps = 0;
  // The overlay cpu path (ovl_cpu.h) per view-frame, for the frame dump's CSV: the decision of the view's first
  // replay (-1: none), replays, replays moved, records that passed DCS's filter, of them written VP_true / left at
  // DCS's camera, failures of the view (NoteFail), failures that froze one record key.
  int cpuWhy = -1, cpuReplays = 0, cpuMoved = 0, cpuRecs = 0, cpuRecT = 0, cpuRecB = 0, cpuFails = 0, cpuKeyFails = 0;
  // DCS's FOV tangents (left, right, up, down) of the view's cockpit G-buffer camera (the dump's pixel scale).
  bool fovOk = false;
  double fov[4] = {};
  // Helmet models (eye-anchored, drawn with their eye's camera): items switched in this view-frame (G-buffer and
  // forward passes), switches refused (the view then fails: the next frame unpatched).
  int helmetN = 0, helmetRefused = 0;
};
struct Frame {
  bool latched = false, off = false, verified = false, anyPatched = false, anyFailed = false;
  bool observe = false;  // CockpitTrueIpd=2 at the latch: the whole frame observes (a mode change applies next frame)
  bool lighting = false;  // CockpitTrueIpdLighting at the latch (the split and its per-frame check agree)
  double cullSep = 0;  // the frame's eye separation from the culling call (NoteCullSep; 0: no single sample)
  double cullEyes[3] = {};  // the same as a vector; 0: not given
  LinePick line;            // the line between the eyes, with "Fast head-turn compensation" (eye_line.inc)
  // Off (offNext, offMulti, offView0) with the gPrev tail still applied to views not patched in full (TailOff).
  bool offTail = false;
  double h = 0;
  // R77: Depth boost's per-eye shift DCS renders this frame with (the record the latch / measured pick / view 1's
  // verification decided), before the gates that leave the cockpit unmoved (inert, the limit, the pause): h is
  // what the dual camera applied. NaN: not known (no latch, stale / dry, an off frame, an undecided ambiguity).
  double boostH = NAN;
  int path = kPathNone;
  Matcher::LatchOut lo;
  ViewFrame v[4];
  int ckTotal = 0;
  // The gPrevFrameViewProj check: the reference view's d_t, comparisons made, a failure in this frame.
  bool relRefSet = false, relFail = false;
  int relRefView = -1, relCmp = 0;
  double relRef[3] = {};
  // R128 (DormantDecide, at the latch): the frame could be dormant (eligible); it is (dormant); an eligible frame
  // picked to run the full work for the cost line's reference (dormRef).
  bool dormEligible = false, dormant = false, dormRef = false;
};
Frame g_f;
// R128: true from the latch of a dormant frame to its end (render thread).
inline bool Dormant() { return g_f.dormant; }
double g_prevDw[4][3] = {};
// A stored previous-frame shift dropped without a frame that sent its correction (Stop, ResetRender): one motion
// break (g_mvBreaks), so the cockpit motion export flags its next slot reset (perception audit 2026-11-28 item 2).
bool NoteDroppedShift() {
  for (const auto& d : g_prevDw)
    if (d[0] != 0 || d[1] != 0 || d[2] != 0) {
      g_mvBreaks.fetch_add(1, std::memory_order_relaxed);
      return true;
    }
  return false;
}
// Per view, the previous frame's cockpit gViewProj: DCS's and the one we sent
// (DCS's when not patched), DCS's camera (gViewInv row 3) and gOrigin. g_cur
// collects this frame's, committed into g_store at the frame end.
struct PrevStore {
  bool valid = false, patched = false;
  uint64_t tag = 0;  // g_frame + 1 of the frame it describes
  M4 vp{}, sent{};
  double C[3] = {}, o[3] = {};
};
PrevStore g_store[4], g_cur[4];
// gPrevFrameViewProj not the previous camera of its eye in some frame: every
// frame stays unpatched until kRelRecover frames agree again.
constexpr int kRelRecover = 30;
constexpr double kRelTolM = 8e-3;  // d_t agreement (metres); the other eye is ~65 mm away, a centre camera ~33
std::atomic<bool> g_relRefuted{false};  // read by LogStats (config thread)
int g_relGood = 0, g_relLogs = 0, g_gateLogs = 0;
bool g_prevTraced = false;  // CockpitTrueIpdPrevLog: this frame wrote trace lines
bool g_offNext = false;
uint64_t g_frame = 0;
// R77: the per-eye shift limit. Was 40 mm, below the layer's own maximum (Enhanced MaxScale 2 x Ipd up to 90 mm / 2
// = 45 mm): such a frame was left unpatched while the StereoAck stayed active, so the cockpit was drawn at the
// boosted eye distance. Now above that maximum; a frame past it (a record no valid setting makes) also takes the
// ack down for kTooBigHoldFrames, so the layer returns to its own cockpit handling instead of trusting ours.
constexpr double kMaxShiftM = 50e-3;
constexpr int kTooBigHoldFrames = 90;  // (WaitFrames)
int64_t g_tooBigAt = -1;  // g_frame of the last frame past kMaxShiftM (-1: none)
Matcher g_match;
Axis g_axis;
GazeRing g_gaze;
uint64_t g_lastBoostSeq = 0, g_lastGazeSeq = 0;
bool g_inertSelf = false, g_inertAxis = false;
uint64_t g_winAttempts = 0, g_winFails = 0, g_winFrames = 0;
bool g_loggedView[4] = {};
bool g_loggedAxis = false, g_loggedK = false, g_loggedLag = false, g_loggedTag = false;
int g_loggedLagValue = 0;

// The current pass (render thread).
int t_cls = kClsNone;
int t_view = -1;
void* t_pass = nullptr;  // the forward / watched / lighting pass whose end closes the class
uint16_t t_sm = 0;
uint32_t t_tag = 0;
int t_uploads = 0, t_patchedN = 0;
int t_gbDepth = 0;  // gbpass executions open (1 normally)
bool t_gbForeign = false;  // the open execution began inside another class's pass
bool t_fwdArmed = false;   // the forward cockpit pass's upload entries were armed at its begin
bool t_capOnly = false;    // a cockpit G-buffer execution of a frame that is off: its first upload is only recorded
int t_ovlOther = 0;        // the open overlay pass: cPerView uploads of another camera (forwarded, not failures)
int t_mvpPatchedN = 0;     // the open overlay pass: effect-buffer uploads with an MVP patched (or observed)
int t_ovlStaleDraws = 0;   // the open overlay pass (draw probe): draws with a restored, not re-uploaded effect buffer
ID3D11Resource* t_ovlUp[64] = {};  // the open overlay pass: buffers uploaded through our hooks (identity)
int t_ovlUpN = 0;
bool g_dumpActiveFlag = false;   // mirrors g_dumpActive / g_dumpFramesLeft for the draw probe (declared earlier)
int g_dumpFramesLeftFlag = 0;
// Phase 2, the open lighting arm: draws the hooks saw, draws split; cPerView uploads of a known struct, and
// those forwarded at the true eye (restored at the arm's end).
int t_lightDraws = 0, t_lightSplits = 0, t_lightUploads = 0, t_lightFwdN = 0;
// Phase 2: a lighting pass with more than one draw seen (counted); the split draw's vertex count and topology.
bool g_lightMultiSeen = false;
UINT g_lightCount = 0;
D3D11_PRIMITIVE_TOPOLOGY g_lightTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
int g_lightMissLogs = 0;
// Phase 2, the open lighting arm: our own OM / draw calls in progress.
bool t_lightBusy = false;
// Overlay class: its own failure window (> 1 % over 300 frames: overlays off for this load).
uint64_t g_ovlAttempts = 0, g_ovlFails = 0;
std::atomic<bool> g_ovlInert{false};
int g_ovlProbeLeft = 0;  // probe budget (uploads), set at Start
constexpr int kOvlProbeBudget = 20000;
// Overlay draw probe: for the first kOvlDrawProbe overlay passes per load the
// draw entries are armed too (OvlDrawProbe). It answers whether DCS draws in
// an overlay pass with an effect buffer that an earlier overlay pass of the
// same view restored to DCS's (boosted) bytes at its end and that this pass did
// not upload again (DCS's effects upload a constant buffer only when its CPU
// copy changed): such draws would show the boosted eye's symbology.
constexpr int kOvlDrawProbe = 3000;
int g_ovlDrawProbeLeft = 0;
bool t_ovlProbe = false;  // the open overlay pass has the draw entries armed for the probe
// The overlay passes before the tone map: OverlayHDRPass, and OverlayHDRPassDLSS, where DCS draws the cockpit displays
// ahead of DLSS while autoexec.cfg does not set HUD_MFD_after_DLSS (GitHub #114).
inline bool IsHdrOverlayName(const char* n) {
  return strcmp(n, "OverlayHDRPass") == 0 || strcmp(n, "OverlayHDRPassDLSS") == 0;
}
bool t_ovlLdr = false;    // the open overlay pass is OverlayLDRPass / GUIPass (the post-tonemap target)
struct OvlRestored {
  ID3D11Resource* res = nullptr;  // identity
  bool uploaded = false;          // uploaded again in the open overlay pass
};
constexpr int kOvlRestMax = 32;
OvlRestored g_ovlRest[kOvlRestMax];
int g_ovlRestN = 0, g_ovlRestView = -1;
uint64_t g_ovlRestFrame = ~0ull;
// StereoAck: the previous write's active flag.
bool g_ackWasActive = false;
int g_ackDropLogs = 0, g_ambAckLogs = 0;
// R63: evidence that the engine can move the cockpit at all; the ack is active only with it (the layer drops its own
// cockpit steps on an active ack). A D3D11 device learnt (fixation_depth.h's context: in PerceptionOnly
// perception_device.h's, which gives up on a wrapped context), and cockpit passes being intercepted: kAckMissFrames
// frames that drew a cockpit pass, or identified none of their G-buffer executions, without view 0's cockpit upload
// latched clear it until a frame latches one again. Not patches: at scale 1 nothing is patched, and the layer only
// raises the scale on an active ack.
constexpr int kAckMissFrames = 45;  // (WaitFrames)
int g_ackMissRun = 0;
uint64_t g_ackIdExecs = 0, g_ackIdFails = 0;
bool g_ackNoEvidence = false;  // the previous frame end lacked it (one log line per change)
int g_ackEvidenceLogs = 0;
bool g_ackAssumeDevice = false;  // tests: device evidence without fixation_depth.h's D3D11 context
void ResetMvpState();  // below (the overlay MVP path's per-view cache and dump budget)
void DumpEndFrame();   // below ([Perception] CockpitTrueIpdFrameDump)
void DumpCapture(ID3D11Resource* res, const D3D11_VIEWPORT& vp, int view, int src, int binds);  // below
// StereoAck hysteresis: an active ack stays active while BoostOut is not fresh for at most this long (the
// layer's freshness is 200 ms); the in-flight key and health clear it at once. Tests may change it.
std::atomic<int> g_ackHoldMs{150};
struct AckHold {
  bool bad = false;     // BoostOut not fresh since `since`
  int64_t since = 0;
};
AckHold g_ackHold;
// Pure: whether BoostOut counts as fresh for this ack write. boostOk: fresh now; wasActive: the previous
// write was active. A gap is bridged only for an active ack and only while it lasts <= holdTicks.
inline bool AckBoostUsable(AckHold& h, bool boostOk, bool wasActive, int64_t now, int64_t holdTicks, bool* held,
                           bool* bridged) {
  *held = *bridged = false;
  if (boostOk) {
    *bridged = h.bad && wasActive;
    h.bad = false;
    return true;
  }
  if (!wasActive) {  // nothing to hold: inactive until BoostOut is fresh again
    h.bad = false;
    return false;
  }
  if (!h.bad) {
    h.bad = true;
    h.since = now;
  }
  *held = now - h.since <= holdTicks;
  return *held;
}

// DCS's latest bytes of a byte range [lo, lo + len) of a buffer that took a
// patched upload in the current pass, uploaded again at the pass end.
struct Restore {
  ID3D11Resource* res = nullptr;
  UINT sub = 0;
  bool hasBox = false, us1 = false;
  D3D11_BOX box{};
  UINT lo = 0, len = 0;
  uint8_t bytes[kMaxSrc];
};
// cPerView needs one or two; the overlay passes' effect buffers (font, lines, ...) one each.
constexpr int kRestMax = 16;
Restore g_rest[kRestMax];
int g_restN = 0;
alignas(16) uint8_t g_scratch[kMaxSrc];
// Head-attached models (helmet section below): the cPerView upload the open cockpit pass (G-buffer or forward)
// had patched: DCS's bytes and the bytes we sent, its buffer and box, for the camera switch of the models drawn at
// an eye's camera (the switch uploads into the same buffer, the same way).
struct HelmetSrc {
  bool valid = false;
  ID3D11Resource* res = nullptr;  // identity: the buffer that took the patched upload
  UINT at = 0, len = 0;           // the struct's offset in the upload, the upload's size
  bool hasBox = false, us1 = false;
  D3D11_BOX box{};
  uint64_t frame = ~0ull;
  int view = -1;
  uint8_t dcs[kMaxSrc] = {};   // DCS's upload
  uint8_t sent[kMaxSrc] = {};  // ours (the true eye)
};
HelmetSrc t_helmetSrc;
// The ownship: each HMD view's cockpit G-buffer struct of this frame (DCS's bytes and where they went), kept at the
// cockpit pass's end. A world pass that uploads no cPerView of its own draws with that buffer's content (DCS's
// bytes, put back by the cockpit pass's restore); the ownship switch then starts from it.
HelmetSrc g_ownViewSrc[4];
void* g_helmetVtbl[8];  // the helmet section's switch entries' vtable
// The d3d11 upload entry itself (fixation_depth.h, past every hook of ours: the switch's bytes must not be taken
// for DCS's by the restore entries or by far depth's matrices).
void RawUpload(ID3D11Resource* r, const D3D11_BOX* box, const void* src, bool us1);
void NoteDcsEye(int t, const double C[3]);  // (the helmet section)
double g_dcsOrigin[3] = {};  // view 0's gOrigin at its cockpit upload (the world trace)
// (the ownship section) An upload of a known struct in an ownship pass.
const void* OwnUpload(ID3D11Resource* r, const D3D11_BOX* box, const uint8_t* base, UINT at, UINT len, bool us1);

// Phase 2: DCS's last bytes of each known struct (buffer and offset) uploaded in the lighting pass, and whether
// that upload went to the GPU at the true eye (fwdPatched: the bound b7 holds the true eye's camera).
struct LightCopy {
  ID3D11Resource* res = nullptr;
  UINT base = 0, len = 0;
  bool valid = false, fwdPatched = false;
  uint8_t bytes[kMaxSrc];
};
LightCopy g_lightCopy[2];

Known* FindKnown(ID3D11Resource* r, UINT base) {
  for (Known& k : g_known)
    if (k.res == r && r && k.base == base) return &k;
  return nullptr;
}
bool IsKnown(ID3D11Resource* r) {
  for (const Known& k : g_known)
    if (k.res == r && r) return true;
  return false;
}
UINT KnownSize(ID3D11Resource* r) {
  for (const Known& k : g_known)
    if (k.res == r && r) return k.size;
  return 0;
}

// The struct offset b7 binds `r` at right now (VS, else PS); false when b7
// does not bind `r`.
bool BoundBase(ID3D11Resource* r, UINT* base) {
  State& s = g_s;
  if (!s.ctx || !s.ctx1) return false;
  for (int stage = 0; stage < 2; ++stage) {
    ID3D11Buffer* cb = nullptr;
    UINT first = 0, num = 0;
    if (stage == 0)
      s.ctx1->VSGetConstantBuffers1(7, 1, &cb, &first, &num);
    else
      s.ctx1->PSGetConstantBuffers1(7, 1, &cb, &first, &num);
    if (!cb) continue;
    const bool same = static_cast<ID3D11Resource*>(cb) == r;
    cb->Release();
    if (!same) continue;
    *base = first == 0 && (num == 4096 || num == 0) ? 0 : first * 16;
    return true;
  }
  return false;
}

// The known struct an upload of [lo, hi) of `r` carries: the one learned
// struct of `r` the range covers, or, when several do (per-view structs at
// offsets of one buffer), the one b7 binds now; nullptr when that does not
// decide (forwarded as DCS's, counted).
Known* PickKnown(ID3D11Resource* r, UINT lo, UINT hi) {
  Known* k = nullptr;
  int n = 0;
  for (Known& c : g_known)
    if (c.res == r && r && c.base >= lo && c.base + kCbBytes <= hi) {
      k = &c;
      ++n;
    }
  if (n <= 1) return k;
  UINT b = 0;
  if (!BoundBase(r, &b)) return nullptr;
  for (Known& c : g_known)
    if (c.res == r && c.base == b && c.base >= lo && c.base + kCbBytes <= hi) return &c;
  return nullptr;
}

// Keeps the pass-end restore exact: DCS's bytes of every upload of a buffer
// that has a restore entry are merged into it, so the restore re-uploads
// DCS's latest content, never older bytes over newer ones. `bytes` are the
// upload's source, the content of [lo, hi). patched: this upload is forwarded
// patched and needs its own range restored (false: no free entry; the caller
// then forwards DCS's bytes). An entry the upload covers entirely is dropped
// (the buffer holds DCS's bytes there now) or replaced (patched).
bool NoteRestore(ID3D11Resource* r, UINT lo, UINT hi, const D3D11_BOX* box, const uint8_t* bytes, bool us1,
                 bool patched) {
  bool covered = false;
  for (int i = 0; i < g_restN;) {
    Restore& e = g_rest[i];
    if (e.res != r) {
      ++i;
      continue;
    }
    const UINT eHi = e.lo + e.len;
    if (lo <= e.lo && hi >= eHi) {  // covers the entry: drop it
      g_rest[i] = g_rest[g_restN - 1];
      --g_restN;
      continue;
    }
    const UINT a = std::max(lo, e.lo), b = std::min(hi, eHi);
    if (a < b) memcpy(e.bytes + (a - e.lo), bytes + (a - lo), b - a);
    if (e.lo <= lo && eHi >= hi) covered = true;  // the entry already restores this range (merged above)
    ++i;
  }
  if (!patched || covered) return true;
  if (g_restN >= kRestMax || hi - lo > kMaxSrc) return false;
  Restore& e = g_rest[g_restN++];
  e.res = r;
  e.sub = 0;
  e.hasBox = box != nullptr;
  if (box) e.box = *box;
  e.us1 = us1;
  e.lo = lo;
  e.len = hi - lo;
  memcpy(e.bytes, bytes, e.len);
  return true;
}

// An upload forwarded with DCS's own bytes: merged into the restore entries.
void NoteForwarded(ID3D11Resource* r, UINT sub, const D3D11_BOX* box, const void* src) {
  if (!g_restN || !src || sub != 0) return;
  bool any = false;
  for (int i = 0; i < g_restN; ++i) any = any || g_rest[i].res == r;
  if (!any) return;
  UINT lo = 0, hi = 0;
  if (box) {
    lo = box->left;
    hi = box->right;
  } else {
    hi = KnownSize(r);
    if (!hi) {  // no longer known (evicted): its size is unknown; its entries go (never older bytes over newer)
      for (int i = 0; i < g_restN;)
        if (g_rest[i].res == r)
          g_rest[i] = g_rest[--g_restN];
        else
          ++i;
      return;
    }
  }
  if (hi > lo) NoteRestore(r, lo, hi, box, static_cast<const uint8_t*>(src), false, false);
}

// Learns the cPerView bound at VS b7 (else PS b7) with its *SetConstantBuffers1 offset.
void LearnBound() {
  State& s = g_s;
  if (!s.ctx) return;
  ID3D11Buffer* cb = nullptr;
  UINT first = 0, num = 0;
  if (s.ctx1) {
    s.ctx1->VSGetConstantBuffers1(7, 1, &cb, &first, &num);
    if (!cb) s.ctx1->PSGetConstantBuffers1(7, 1, &cb, &first, &num);
  } else {
    s.ctx->VSGetConstantBuffers(7, 1, &cb);
    if (!cb) s.ctx->PSGetConstantBuffers(7, 1, &cb);
    num = 4096;
  }
  if (!cb) return;
  D3D11_BUFFER_DESC d{};
  cb->GetDesc(&d);
  ID3D11Resource* res = cb;
  cb->Release();  // identity only: DCS keeps it bound
  const bool offsets = !(first == 0 && (num == 4096 || num == 0));
  const UINT base = offsets ? first * 16 : 0;
  if (!(d.BindFlags & D3D11_BIND_CONSTANT_BUFFER) || base + kCbBytes > d.ByteWidth ||
      (offsets && num * 16 < kCbBytes)) {
    g_st.badBound++;
    return;
  }
  ++g_useClock;
  for (Known& k : g_known)
    if (k.res == res && k.base == base) {
      k.lastUse = g_useClock;
      k.size = d.ByteWidth;
      return;
    }
  Known* slot = &g_known[0];
  for (Known& k : g_known)
    if (!k.res || k.lastUse < slot->lastUse) slot = &k;
  *slot = Known{res, base, d.ByteWidth, g_useClock};
  if (g_st.learned++ < 4)
    Log("cockpit ipd: cPerView buffer learned (%u bytes, struct at byte %u)", d.ByteWidth, base);
}
