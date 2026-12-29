// The other passes: transparent and overlay, the acknowledgement, the frame's end
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Other passes (fixation_depth.h's boundary callback, render thread)
// ---------------------------------------------------------------------------

// A pass begins: true when its upload entries should be armed (forward
// cockpit pass of a patched view, or a watched "Cockpit" pass while tracing).
// The world's forward passes that draw the ownship with the view's own camera (SimplePassData: the binder uploads the
// view's cPerView, R21 2): 1 TransparentPass (SeparateTransparentPass too), 2 TransparentDecalPass (transparent decals
// of the airframe and its stores: was left at DCS's camera); 0 for the cockpit's (moved as the cockpit) and a
// mirror's (MirrorTransparentPass: the mirror's camera, which the view's Dw does not describe; it was moved before).
int OwnForwardPass(const char* n) {
  if (!n || strstr(n, "Cockpit") || strstr(n, "Mirror")) return 0;
  if (strstr(n, "TransparentDecalPass")) return 2;
  if (strstr(n, "TransparentPass")) return 1;
  return 0;
}
// CockpitTrueIpdLog: another item pass of an HMD view (SimplePassData kinds that draw models) holding items of the
// ownship group, which keep DCS's camera there: logged with the count and its fake lights (at most kOwnLeftMax).
constexpr int kOwnLeftMax = 32;
int g_ownLeftLines = 0;
bool OwnLeftCountRaw(void** vec, const ownattach::Group& group, size_t* items, size_t* lights, size_t* total) {
  auto** b = static_cast<uint8_t**>(vec[0]);
  auto** e = static_cast<uint8_t**>(vec[1]);
  if (!b || e < b || e - b > (1 << 20)) return false;
  const void* srVt = SrVtbl();
  *total = static_cast<size_t>(e - b);
  for (uint8_t** p = b; p < e; ++p) {
    const uint8_t* r = *p;
    if (!r || *reinterpret_cast<void* const*>(r) != srVt) continue;
    const uint8_t* item = *reinterpret_cast<const uint8_t* const*>(r + 0x10);
    if (!item || !group.Contains(*reinterpret_cast<void* const*>(item + 0x18))) continue;
    ++*items;
    const uint8_t* mat = *reinterpret_cast<const uint8_t* const*>(item + 0x10);
    if (mat && IsFakeLightMaterial(mat)) ++*lights;
  }
  return true;
}
void OwnLeftTrace(void* pass, const char* n) {
  const int t = g_s.hmdOrd;
  if (t < 0 || t > 3 || !g_own.key || g_ownLeftLines >= kOwnLeftMax) return;
  static const char* const kItemPasses[] = {"OpaquePass", "DepthPass", "HotAirPass", "SimpleFlatShadowPass",
                                            "LightMapPass", "MirrorOpaquePass", "MirrorTransparentPass"};
  bool itemPass = false;
  for (const char* k : kItemPasses) itemPass = itemPass || strstr(n, k) != nullptr;
  if (!itemPass) return;
  void** vec = FwdItemVector(pass);
  if (!vec) return;
  const ownattach::Group group = ownattach::ForRoot(g_own.key);
  size_t items = 0, lights = 0, total = 0;
  bool ok = false;
  __try {
    ok = OwnLeftCountRaw(vec, group, &items, &lights, &total);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    ok = false;
  }
  if (!ok || !items) return;
  ++g_ownLeftLines;
  Log("cockpit ipd ownship trace: frame %llu HMD view %d %s: %zu of %zu entries are the ownship group's (fake lights "
      "%zu), drawn at DCS's camera",
      static_cast<unsigned long long>(g_frame), t, n, items, total, lights);
}
bool PassBegin(void* pass) {
  if (!WantUploads() || t_cls != kClsNone) return false;
  // R128: a dormant frame arms none of these: the ownship and forward branches need a moved view (OwnShift,
  // vf.patched: never at h 0 without a gPrev tail), the watched one a trace (never dormant).
  if (g_f.dormant) return false;
  char n[48];
  PassName(pass, n, sizeof(n));
  const int worldFwd = OwnForwardPass(n);
  if (!worldFwd && !strstr(n, "Cockpit") && g_logLeft.load(std::memory_order_relaxed) > 0) OwnLeftTrace(pass, n);
  if (worldFwd) {  // the world's transparent / transparent decal pass: the ownship
    const int ot = g_s.hmdOrd;
    if (ot == 1 && g_logLeft.load(std::memory_order_relaxed) > 0)
      WorldTrace(FwdItemVector(pass), ot, 0, worldFwd == 2 ? kTraceTransparentDecal : kTraceTransparent);
    if (!g_cfgOwnship.load(std::memory_order_relaxed) || !OwnMoves() || ot < 0 ||
        ot > 3 || g_f.v[ot].gbCk == 0)
      return false;
    t_uploads = t_patchedN = 0;
    t_fwdArmed = false;
    if (!OwnBegin(FwdItemVector(pass), ot)) return false;
    t_cls = kClsOwnFwd;
    t_view = ot;
    t_pass = pass;
    g_ownFwdPasses++;
    return true;
  }
  if (!strstr(n, "Cockpit")) return false;
  const int t = g_s.hmdOrd;
  const bool tc = strstr(n, "TransparentCockpit") != nullptr;
  t_uploads = t_patchedN = 0;
  t_fwdArmed = false;
  if (tc && t >= 0 && t <= 3 && g_logLeft.load(std::memory_order_relaxed) > 0) FwdItemTrace(pass, t);
  if (tc && g_cfgForward.load(std::memory_order_relaxed) && t >= 0 && t <= 3 && (!g_f.off || g_f.v[t].tailOff) &&
      g_f.v[t].patched && !g_f.v[t].failed) {
    t_cls = kClsFwd;
    t_view = t;
    t_pass = pass;
    g_st.fwdPasses++;
    t_helmetSrc.valid = false;
    if (!g_f.off) HelmetSwap(FwdItemVector(pass));
    return true;
  }
  if (g_logLeft.load(std::memory_order_relaxed) > 0) {
    t_cls = kClsWatch;
    t_view = t;
    t_pass = pass;
    return true;
  }
  return false;
}
// The per-HMD-view overlay passes that draw the cockpit's symbology after DLSS
// (HUD_MFD_after_DLSS). Exact names: MFDOverlayPass (the MFD render) is not one.
bool IsOverlayName(const char* n) {
  return strcmp(n, "OverlayHDRPass") == 0 || strcmp(n, "OverlayLDRPass") == 0 || strcmp(n, "GUIPass") == 0;
}
// An overlay pass begins (after far depth's own begin work for it, so a far
// depth arm is already held and ours nests in it): true when its upload
// entries should be armed. Only an HMD view 0-3 whose cockpit G-buffer pass was
// patched this frame with Dw != 0 (same h; an MFD sensor view's or the GUI's
// pass after the last view never qualifies), or watched while tracing.
// The learner's arm at h 0: about one frame in four, picked by a hash of the frame number (a fixed modulus would
// alias with content drawn on a frame cadence, e.g. an MFD page alternating every other frame, never observed).
inline bool OvlLearnFrameH0(uint64_t frame) { return ((frame * 0x9e3779b97f4a7c15ull) >> 62) == 0; }
#include "ipd_learn_sparse.h"  // extended IPD dormancy: LearnFrameH0 ([D3D] CockpitIpdLearnSparse)
bool OvlBegin(void* pass) {
  if (!WantUploads() || t_cls != kClsNone) return false;
  // R128: a dormant frame moves no view (no move arm) and traces nothing (no watch): only the learner's frames
  // can arm.
  const bool trace = symtr::Helmet();
  if (g_f.dormant && !LearnFrameH0(g_frame) && !trace) return false;
  char n[48];
  PassName(pass, n, sizeof(n));
  if (!IsOverlayName(n)) return false;
  const int t = g_s.hmdOrd;
  t_uploads = t_patchedN = t_ovlOther = t_mvpPatchedN = 0;
  t_fwdArmed = false;
  // A moved view's pass; or, on the cpu path, a pass at h 0 (Depth boost at scale 1, CockpitTrueIpd=1): armed for
  // the learner only. Its observer compares each record between the two eyes (cockpit-fixed vs eye-relative),
  // which needs no shift, so the classes are committed before the first boost and its first frame moves the
  // displays (was: about 16 boosted frames at DCS's eye after each mission load). The arm writes nothing on the
  // cpu path; the replay decision keeps every view at DCS's camera at h 0. About one frame in four only:
  // the observer costs ~0.19 ms per frame (live F-16), and a quarter of the frames at scale 1 still commit a class
  // in about 64 frames (0.7 s) after a mission load.
  const bool moveArm = t >= 0 && t <= 3 && g_f.v[t].patched && !g_f.v[t].failed && NonZero(g_f.v[t].dw);
  const bool eligible = PathCpu() && t >= 0 && t <= 3 && !g_f.observe && g_f.h == 0 && !NonZero(g_f.v[t].dw) &&
                        !g_f.v[t].failed;
  const bool learnArm = eligible && LearnFrameH0(g_frame);
  const bool extra = trace && eligible && !learnArm && strcmp(n, "OverlayHDRPass") == 0;
  if (g_cfgOverlays.load(std::memory_order_relaxed) && !g_ovlInert.load(std::memory_order_relaxed) && !g_f.off &&
      (moveArm || learnArm || extra) && (!PathCpu() || ocpu::Installed())) {
    ocpu::t_traceOnly = extra;
    if (learnArm) g_st.ovlLearnPasses++;
    t_cls = kClsOvl;
    t_view = t;
    t_pass = pass;
    t_ovlProbe = false;
    t_ovlStaleDraws = 0;
    t_ovlUpN = 0;
    t_ovlLdr = strcmp(n, "OverlayHDRPass") != 0;
    if (g_ovlRestView != t || g_ovlRestFrame != g_frame) {
      g_ovlRestN = 0;
      g_ovlRestView = t;
      g_ovlRestFrame = g_frame;
    }
    for (int i = 0; i < g_ovlRestN; ++i) g_ovlRest[i].uploaded = false;
    g_st.ovlPasses++;
    return true;
  }
  if (g_logLeft.load(std::memory_order_relaxed) > 0) {
    t_cls = kClsWatch;
    t_view = t;
    t_pass = pass;
    return true;
  }
  return false;
}
void PassArmed(bool ok) {
  t_fwdArmed = ok;
  if (!ok && t_cls == kClsFwd) g_st.fwdNoArm++;
  if (!ok && t_cls == kClsOvl) g_st.ovlNoArm++;
}
// The overlay draw probe (fixation_depth.h's CockpitIpdOverlayBegin / OvlDrawSeh).
bool OvlProbeDraws() { return g_ovlDrawProbeLeft > 0 || (g_dumpActiveFlag && g_dumpFramesLeftFlag > 0); }
void OvlProbePassArmed() {
  if (g_ovlDrawProbeLeft > 0) --g_ovlDrawProbeLeft;
  g_st.ovlProbePasses++;
  t_ovlProbe = true;
}
// A draw of the open overlay pass (render thread, before it is forwarded): a VS constant buffer bound now that
// an earlier overlay pass of this view restored to DCS's bytes and this pass has not uploaded again.
void OvlDrawProbe(ID3D11DeviceContext* c) {
  if (!t_ovlProbe || t_cls != kClsOvl) return;
  g_st.ovlProbeDraws++;
  ID3D11Buffer* cb[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT] = {};
  c->VSGetConstantBuffers(0, D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT, cb);
  bool stale = false, unseen = false;
  for (ID3D11Buffer* b : cb) {
    if (!b) continue;
    ID3D11Resource* r = b;
    for (int i = 0; i < g_ovlRestN && !stale; ++i) stale = g_ovlRest[i].res == r && !g_ovlRest[i].uploaded;
    // An effect buffer (not a learned cPerView) this pass has not uploaded through our hooks.
    if (!IsKnown(r)) {
      bool seen = false;
      for (int i = 0; i < t_ovlUpN && !seen; ++i) seen = t_ovlUp[i] == r;
      unseen = unseen || !seen;
    }
    b->Release();
  }
  if (stale) {
    ++t_ovlStaleDraws;
    g_st.ovlStaleDraws++;
  }
  if (t_view >= 0 && t_view <= 3) {
    ++g_f.v[t_view].ovlDraws;
    if (unseen) {
      ++g_f.v[t_view].ovlDrawsUnseen;
      g_st.ovlDrawsUnseen++;
    }
  }
}
void NoteOvlMidLoss() {
  g_st.ovlMidLoss++;
  if (t_view >= 0 && t_view <= 3) ++g_f.v[t_view].ovlLostN;
}
// A Map of DCS's context inside an open overlay pass (fixation_depth.h's Map hook): a dynamic constant buffer
// written with WRITE_DISCARD is a symbology path the upload hooks cannot see (counted per view).
// The cpu path also observes such a write at its Unmap (OvlNoteUnmap): the bytes DCS wrote, read back from the
// mapping before it is handed to the GPU.
ID3D11Resource* t_mapRes = nullptr;
UINT t_mapSub = 0, t_mapLen = 0;
const void* t_mapData = nullptr;
void OvlNoteMap(ID3D11Resource* r, UINT sub, D3D11_MAP type, const D3D11_MAPPED_SUBRESOURCE* m) {
  if (t_cls != kClsOvl || !r || t_view < 0 || t_view > 3) return;
  D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
  r->GetType(&dim);
  if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) return;
  D3D11_BUFFER_DESC bd{};
  static_cast<ID3D11Buffer*>(r)->GetDesc(&bd);
  if (!(bd.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) return;
  g_st.ovlMapCb++;
  ++g_f.v[t_view].ovlMaps;
  if (PathCpu() && m && m->pData && sub == 0 && type != D3D11_MAP_READ) {
    t_mapRes = r;
    t_mapSub = sub;
    t_mapData = m->pData;
    t_mapLen = bd.ByteWidth;
  }
}
void OvlNoteUnmap(ID3D11Resource* r, UINT sub) {
  if (!r || r != t_mapRes || sub != t_mapSub) return;
  const void* d = t_mapData;
  const UINT len = t_mapLen;
  t_mapRes = nullptr;
  t_mapData = nullptr;
  if (t_cls != kClsOvl || !PathCpu() || !ocpu::Installed() || !Active() || !d) return;
  ocpu::ObserveUpload(r, static_cast<const uint8_t*>(d), std::min<UINT>(len, kMaxSrc));
}
bool PassOwns(void* pass) {
  return t_pass && t_pass == pass &&
         (t_cls == kClsFwd || t_cls == kClsWatch || t_cls == kClsOvl || t_cls == kClsOwnFwd);
}
// A pass of ours (forward, watched, overlay, lighting) is open: its end must
// still be handled after a fault.
bool PassOpen() {
  return t_pass &&
         (t_cls == kClsFwd || t_cls == kClsWatch || t_cls == kClsLight || t_cls == kClsOvl || t_cls == kClsOwnFwd);
}
// armIntact: the upload entries were still ours at the end (fixation_depth.h
// checks). d3d11 also switches them after the binder's upload (seen on WARP),
// so a lost arm counts only when no cPerView upload was seen: then the
// switch may have come before the binder and its upload went past us.
void PassEnd(void* pass, bool armIntact = true) {
  const int cls = t_cls, t = t_view;
  ocpu::t_traceOnly = false;
  HelmetPassEnd();  // DCS's item vector and b7 back (helmet models' camera switch in a forward cockpit pass)
  OwnPassEnd();     // ... and the ownship's in the world's transparent pass
  // Read before the reset below: the failure reason must use the begin's
  // verdict (live 2026-10-13 every failure read "not armed" while the arm
  // never failed: the reason read t_fwdArmed after it was cleared).
  const bool armedAtBegin = t_fwdArmed;
  const bool armed = armedAtBegin && (armIntact || t_uploads > 0);
  t_cls = kClsNone;
  t_view = -1;
  t_pass = nullptr;
  t_fwdArmed = false;
  const bool active = Active();
  if (active) LearnBound();
  const int restores = g_restN;
  if (cls == kClsOvl && t >= 0 && t <= 3 && g_ovlRestView == t && g_ovlRestFrame == g_frame)
    for (int i = 0; i < g_restN; ++i) {  // effect buffers (not a learned cPerView) restored now
      if (IsKnown(g_rest[i].res)) continue;
      bool have = false;
      for (int j = 0; j < g_ovlRestN && !have; ++j) have = g_ovlRest[j].res == g_rest[i].res;
      if (!have && g_ovlRestN < kOvlRestMax) g_ovlRest[g_ovlRestN++] = OvlRestored{g_rest[i].res, false};
    }
  t_ovlProbe = false;
  RestoreAll();
  // A forward cockpit pass of a view whose opaque cockpit was moved must have
  // moved every cPerView upload: not armed, the arm lost to a table switch
  // with no upload seen, or an upload forwarded as DCS's (partial box, ambiguous offset,
  // self-check, no restore entry) drew the transparent cockpit at the boosted
  // eye over the opaque one at the true eye. The pass is drawn; the next frame
  // goes unpatched and the failure counts towards the self-check rate (> 1 %:
  // inert), so a persistent cause does not alternate frames.
  bool failed = false;
  if (active && cls == kClsFwd && t >= 0 && t <= 3) {
    Frame& f = g_f;
    const ViewFrame& vf = f.v[t];
    const bool needed = !f.off && vf.dwReady && (NonZero(vf.dw) || NonZero(vf.dp));
    if (needed && (!armed || t_patchedN < t_uploads)) {
      failed = true;
      g_st.fwdFail++;
      (!armedAtBegin ? g_st.fwdFailNoArm : !armed ? g_st.fwdFailArmLost : g_st.fwdFailUnpatched)++;
      static std::atomic<int> logged{0};
      if (logged.fetch_add(1) < 10) {
        char n[48];
        PassName(pass, n, sizeof(n));
        Log("cockpit ipd: forward pass failed: frame %llu view %d %s: %s, cPerView uploads %d, patched %d",
            static_cast<unsigned long long>(g_frame), t, n,
            !armedAtBegin ? "not armed" : !armed ? "arm lost before any upload" : "upload not patched", t_uploads,
            t_patchedN);
      }
      f.anyFailed = true;
      if (f.anyPatched) g_offNext = true;
      ++g_winAttempts;
      ++g_winFails;
    }
  }
  // An overlay pass of a moved view: not armed, the arm lost before any
  // upload, or an upload of the view's camera forwarded as DCS's drew that
  // symbology at the boosted eye (today's image for that pass). Counted in the
  // overlays' own window only: the cockpit itself is unaffected, so the frame
  // and the next stay patched.
  if (active && cls == kClsOvl && t >= 0 && t <= 3 && PathCpu()) {
    // The cpu path: this arm only observes (the learner's samples). A lost arm costs samples, never an image.
    if (armedAtBegin && !armIntact) g_st.ovlObsLost++;
  } else if (active && cls == kClsOvl && t >= 0 && t <= 3) {
    const int own = t_uploads - t_ovlOther;
    if (own == 0) g_st.ovlNoUpload++;
    // No effect-buffer MVP of the view's camera patched in this pass (nothing drawn with one, or drawn with a
    // buffer the upload hooks did not see, e.g. a mapped one).
    if (g_cfgOvlMvp.load(std::memory_order_relaxed) && t_mvpPatchedN == 0) g_st.mvpPassNone++;
    // The upload entries no longer ours at the end: d3d11 toggled the table after our last re-arm point and
    // nothing of ours put them back (Flush / ExecuteCommandList are repaired at once, fixation_depth.h), so
    // effect uploads after the toggle may have gone out at the boosted eye. Counted as a failure of the pass
    // (the overlays' own window: a persistent cause turns the overlays off rather than flashing them).
    const bool lost = armedAtBegin && !armIntact;
    if (lost) {
      g_st.ovlArmLost++;
      ++g_f.v[t].ovlLostN;
    }
    if (t_ovlStaleDraws > 0) g_st.ovlStalePasses++;
    if (!armed || t_patchedN < own || lost) {
      failed = true;
      g_st.ovlFail++;
      ++g_ovlAttempts;
      ++g_ovlFails;
      static std::atomic<int> logged{0};
      if (logged.fetch_add(1) < 10) {
        char n[48];
        PassName(pass, n, sizeof(n));
        Log("cockpit ipd: overlay pass not moved: frame %llu view %d %s: %s, cPerView uploads %d (other camera %d), "
            "patched %d",
            static_cast<unsigned long long>(g_frame), t, n,
            !armedAtBegin ? "not armed"
            : !armed      ? "arm lost before any upload"
            : lost        ? "upload entries switched by d3d11 inside the pass"
                          : "upload not patched",
            t_uploads, t_ovlOther, t_patchedN);
      }
    }
  }
  if (active && !failed && t >= 0 && t <= 3) {
    if (cls == kClsFwd) ++g_f.v[t].fwdN;
    if (cls == kClsOvl) ++g_f.v[t].ovlN;
  }
  if (g_logLeft.load(std::memory_order_relaxed) > 0) {
    char n[48];
    PassName(pass, n, sizeof(n));
    TraceLine("frame %llu view %d %s: %s, cPerView uploads %d (other camera %d), patched %d, effect MVP uploads "
              "patched %d, restores %d%s",
              static_cast<unsigned long long>(g_frame), t, n,
              cls == kClsFwd ? "forward cockpit" : cls == kClsOvl ? "overlay" : "watched", t_uploads, t_ovlOther,
              t_patchedN, t_mvpPatchedN, restores,
              failed ? (armed ? ", FAILED (upload not patched)" : ", FAILED (not armed)") : "");
  }
  t_ovlOther = t_mvpPatchedN = t_ovlStaleDraws = 0;
}

// The frame's state for DualCameraStatusNow (render thread writes at EndFrame).
std::atomic<bool> g_dcBoostOk{false}, g_dcPatched{false};
// R62: the last frame drew a cockpit pass (view 0 latched, or a cockpit G-buffer pass in any view); frames that did,
// counted for the per-second sample (an external view draws none: nothing to patch, not a failure).
std::atomic<bool> g_dcCockpit{false};
std::atomic<uint64_t> g_dcCockpitFrames{0};
std::atomic<float> g_dcScale{0.0f};  // the newest BoostOut record's scale (1 when not applied); 0 without BoostOut
std::atomic<int64_t> g_dcQpc{0};     // QPC of the last EndFrame

// BoostOut read and fresh: mapped, a record within kStaleFrames, not dry.
bool BoostFresh() {
  return g_boostView.load(std::memory_order_relaxed) && !g_match.Stale(g_frame) && !g_match.Dry();
}

// R63: the frame end's evidence for an active StereoAck (g_ackMissRun above); *why when there is none.
bool AckEvidence(const Frame& f, const char** why) {
  const uint64_t ex = g_st.gbExecs.load(std::memory_order_relaxed), fl = g_st.idFail.load(std::memory_order_relaxed);
  const bool noneIdentified = ex > g_ackIdExecs && fl >= g_ackIdFails && fl - g_ackIdFails == ex - g_ackIdExecs;
  g_ackIdExecs = ex;
  g_ackIdFails = fl;
  if (f.latched || f.anyPatched)
    g_ackMissRun = 0;
  else if (f.ckTotal > 0 || noneIdentified)
    g_ackMissRun = std::min(g_ackMissRun + 1, 1 << 20);
  if (!g_s.ctx && !g_ackAssumeDevice) {
    *why = "no D3D11 device learnt";
    return false;
  }
  if (g_ackMissRun >= WaitFrames(kAckMissFrames)) {
    *why = "cockpit passes drawn but none intercepted";
    return false;
  }
  return true;
}

// EndFrame: the StereoAck write (when the block is open) and the status inputs.
void AckFrame(const Frame& f) {
  const int mode = g_cfgMode.load(std::memory_order_relaxed);
  const bool boostOk = BoostFresh();
  const char* why = nullptr;
  const char* noEvidence = nullptr;
  const bool evidence = AckEvidence(f, &noEvidence);
  // R77: a recent frame past the shift limit was not patched: the engine does not hold the cockpit at the true eye
  const bool tooBig =
      g_tooBigAt >= 0 && g_frame - static_cast<uint64_t>(g_tooBigAt) < static_cast<uint64_t>(WaitFrames(kTooBigHoldFrames));
  // Refused for this DCS version: the cockpit's displays and the HUD would stay at DCS's camera while the cockpit is at
  // the true eye. (Not installed yet, DCS's modules still loading, is no refusal.)
  const bool noSymbols = PathCpu() && g_cfgOverlays.load(std::memory_order_relaxed) && ocpu::g_state.load(std::memory_order_relaxed) < 0;
  const bool healthy = Active() && !InertNow(&why) && !g_relRefuted.load(std::memory_order_relaxed) && evidence &&
                       !tooBig && !noSymbols;
  const int64_t q = QpcNow();
  float scale = 0.0f;
  if (boostOk && g_match.count) {
    const Rec& r = g_match.At(0);
    scale = RecH(r) != 0 ? r.scale : 1.0f;
  }
  g_dcBoostOk.store(boostOk, std::memory_order_relaxed);
  g_dcScale.store(scale, std::memory_order_relaxed);
  g_dcPatched.store(f.anyPatched && !f.observe, std::memory_order_relaxed);
  const bool cockpit = f.latched || f.ckTotal > 0;
  g_dcCockpit.store(cockpit, std::memory_order_relaxed);
  if (cockpit) g_dcCockpitFrames.fetch_add(1, std::memory_order_relaxed);
  LARGE_INTEGER fq;
  QueryPerformanceFrequency(&fq);
  NoteFramePeriod(static_cast<double>(q - g_dcQpc.load(std::memory_order_relaxed)) / static_cast<double>(fq.QuadPart));
  g_dcQpc.store(q, std::memory_order_release);
  if (psh::CockpitStereo* b = g_ackView.load(std::memory_order_relaxed)) {
    const bool paused = g_userOff.load(std::memory_order_relaxed);
    // Hysteresis: a transient BoostOut gap (stale / dry for a frame or a few) keeps an active ack active for
    // up to g_ackHoldMs, so the layer does not leave dual-camera mode (and move the scale) for it. The key
    // pause and health clear it at once (StereoAckCompose / healthy below).
    const int64_t holdTicks = fq.QuadPart * std::max(0, g_ackHoldMs.load(std::memory_order_relaxed)) / 1000;
    bool held = false, bridged = false;
    const bool boostAck =
        AckBoostUsable(g_ackHold, boostOk, g_ackWasActive && mode == 1 && healthy && !paused, q, holdTicks, &held,
                       &bridged);
    const StereoAckFields v = StereoAckCompose(mode == 1 && healthy && boostAck, mode == 2, paused, g_frame, q);
    StereoAckWrite(b, v);
    g_ackWrites.fetch_add(1, std::memory_order_relaxed);
    if (held && (v.flags & kStereoActive)) g_st.ackHeld++;
    if (bridged) g_st.ackBridged++;
    // The layer logs "engine dual camera gone" on such a drop and returns to its usual cockpit-return steps.
    const bool act = (v.flags & kStereoActive) != 0;
    if (g_ackWasActive && !act && mode == 1) {
      g_st.ackDrops++;
      (!healthy ? g_st.ackDropHealth : paused ? g_st.ackDropPause : g_st.ackDropBoost)++;
      if (g_ackDropLogs < 10) {
        ++g_ackDropLogs;
        const char* inert = nullptr;
        const char* reason = !Active()             ? "fault"
                             : InertNow(&inert)    ? inert
                             : g_relRefuted.load() ? "gPrevFrameViewProj refuted"
                             : !evidence           ? noEvidence
                             : tooBig              ? "per-eye shift above the engine's limit"
                             : noSymbols           ? "cockpit display symbols refused for this DCS version"
                             : paused              ? "paused (in-flight key)"
                             : !boostAck           ? "BoostOut not fresh (stale / dry) for longer than the hold"
                                                   : "?";
        Log("cockpit ipd: frame %llu: stereo ack inactive (%s)", static_cast<unsigned long long>(g_frame), reason);
      }
    }
    g_ackWasActive = act;
    if (mode == 1 && !evidence != g_ackNoEvidence) {
      g_ackNoEvidence = !evidence;
      if (g_ackEvidenceLogs < 10) {
        ++g_ackEvidenceLogs;
        if (!evidence)
          Log("cockpit ipd: frame %llu: stereo ack held inactive (%s); the layer keeps its own cockpit steps",
              static_cast<unsigned long long>(g_frame), noEvidence);
        else
          Log("cockpit ipd: frame %llu: stereo ack may be active again (cockpit pass intercepted)",
              static_cast<unsigned long long>(g_frame));
      }
    }
  }
}
void DormEndFrame(const Frame& f);  // R128 (below)
// At fixation_depth.h's frame end.
void EndFrame() {
  Frame& f = g_f;
  const bool obs = f.observe;
  // The camera each view's cockpit was really rendered with (also in a frame
  // turned off after some views were patched); 0 when not patched.
  for (int t = 0; t < 4; ++t)
    for (int i = 0; i < 3; ++i) g_prevDw[t][i] = !obs && f.v[t].patched ? f.v[t].dw[i] : 0.0;
  // The store: this frame's gViewProj per view, DCS's and the one really sent.
  for (int t = 0; t < 4; ++t) {
    PrevStore& c = g_cur[t];
    if (c.valid && c.tag == g_frame + 1) {
      if (obs || !f.v[t].patched) {
        c.sent = c.vp;
        c.patched = false;
      }
      g_store[t] = c;
    } else {
      g_store[t].valid = false;
    }
    c = PrevStore{};
  }
  // gPrevFrameViewProj refuted in this frame: every frame off until kRelRecover frames agree.
  if (f.relFail) {
    if (!g_relRefuted && g_relLogs < 10) {
      ++g_relLogs;
      Log("cockpit ipd: frame %llu: gPrevFrameViewProj is not the previous camera of its eye in some view (or the "
          "store disagrees); cockpit not patched until %d frames agree",
          static_cast<unsigned long long>(g_frame), kRelRecover);
    }
    g_relRefuted = true;
    g_relGood = 0;
  } else if (g_relRefuted && f.relCmp > 0 && ++g_relGood >= kRelRecover) {
    g_relRefuted = false;
    g_relGood = 0;
    if (g_relLogs < 10) {
      ++g_relLogs;
      Log("cockpit ipd: gPrevFrameViewProj agrees again (%d frames)", kRelRecover);
    }
  }
  if (g_prevTraced && g_prevLogLeft.load(std::memory_order_relaxed) > 0) g_prevLogLeft--;  // N frames traced
  g_prevTraced = false;
  if (f.anyPatched && f.anyFailed) g_offNext = true;
  {  // The first frames of a boost after scale 1 (the first-boost check, R32): each view's overlay records at the
     // true eye and at DCS's camera, and the learner's committed keys. Three onsets per session, 3 frames each.
    static double prevH = 0;
    static int onsets = 0, left = 0;
    if (!obs && f.h != 0 && prevH == 0 && onsets < 3) {
      ++onsets;
      left = 3;
    }
    if (left > 0) {
      --left;
      Log("cockpit ipd: boost onset %d, frame %llu (h %.3f mm): overlay records true eye / DCS's per view %d/%d %d/%d "
          "%d/%d %d/%d, replays moved %d %d %d %d",
          onsets, static_cast<unsigned long long>(g_frame), f.h * 1e3, f.v[0].cpuRecT, f.v[0].cpuRecB,
          f.v[1].cpuRecT, f.v[1].cpuRecB, f.v[2].cpuRecT, f.v[2].cpuRecB, f.v[3].cpuRecT, f.v[3].cpuRecB,
          f.v[0].cpuMoved, f.v[1].cpuMoved, f.v[2].cpuMoved, f.v[3].cpuMoved);
    }
    prevH = obs ? 0 : f.h;
  }
  g_st.frames++;
  if (f.anyPatched) g_st.framesPatched++;
  // Phase 2: every view whose G-buffer moved (Dw != 0) had its lighting split with that Dw.
  if (!obs && f.lighting) {
    for (int t = 0; t < 4; ++t) {
      const ViewFrame& v = f.v[t];
      if (!v.patched || v.failed || !NonZero(v.dw) || v.lit) continue;
      g_st.lightMiss++;
      if (g_lightMissLogs < 10) {
        ++g_lightMissLogs;
        Log("cockpit ipd: frame %llu view %d: G-buffer at the true eye, cockpit lit from the boosted eye (%s)",
            static_cast<unsigned long long>(g_frame), t, kLightWhyNames[v.lightWhy ? v.lightWhy : kLwNoPass]);
      }
    }
  }
  // R32: the frame stop's block step, the learner's commits, the pending resets (before the inert verdict). Not
  // at all on the d3d11 overlay path or with the option off (nothing of ovl_cpu.h runs there).
  if (PathCpu() && g_cfgMode.load(std::memory_order_relaxed) != 0 && ocpu::g_state.load() != ocpu::kStateNone)
    ocpu::EndFrame();
  if (++g_winFrames >= 300) {
    if (g_winAttempts >= 30 && g_winFails * 100 > g_winAttempts && !g_inertSelf) {
      g_inertSelf = true;
      Log("cockpit ipd: self-checks failed on %llu of %llu patch attempts in 300 frames; inert until reload",
          static_cast<unsigned long long>(g_winFails), static_cast<unsigned long long>(g_winAttempts));
    }
    if (g_ovlAttempts >= 30 && g_ovlFails * 100 > g_ovlAttempts && !g_ovlInert.load()) {
      g_ovlInert = true;
      Log("cockpit ipd: overlay passes failed on %llu of %llu attempts in 300 frames; overlays at DCS's eye until "
          "reload (the cockpit stays patched)",
          static_cast<unsigned long long>(g_ovlFails), static_cast<unsigned long long>(g_ovlAttempts));
    }
    g_winFrames = g_winAttempts = g_winFails = 0;
    g_ovlAttempts = g_ovlFails = 0;
  }
  if (g_logLeft.load(std::memory_order_relaxed) > 0) {
    TraceLine("frame %llu end: h %.3f mm (%s), scale %.3f, %s%s", static_cast<unsigned long long>(g_frame),
              f.h * 1e3, kPathNames[f.path], f.lo.any ? f.lo.rec.scale : 1.0f, f.off ? "off" : "on",
              f.anyPatched ? ", patched" : "");
    g_logLeft--;
  }
  OwnEndFrame();  // the ownship's moved views (the next frame's Dp), the recorder's job hint
  AckFrame(f);  // after this frame's refutation / inert verdicts
  DumpEndFrame();  // [Perception] CockpitTrueIpdFrameDump
  DormEndFrame(f);  // R128: the frame's cost by kind (last: every scope of the frame has closed)
  g_f = Frame{};
  ++g_frame;
}
