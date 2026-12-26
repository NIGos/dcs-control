// A frame committed: motion, depth and mask slots
// Part of cockpit_mask.h, included there in its place (inside its namespace); not a header of its own.

// R70: the motion slot of this frame (render thread, in the commit, before the depth and mask headers). Returns true
// when written.
bool CommitMotion(const Frame& f, uint64_t seq, int64_t displayTime, bool paired, int64_t qpc, const XrFrameInfo* xr) {
  if (!f.motion || !g_mview.load()) return false;
  cmv::MotionSlot& ms = g_mhdr.slot[f.slot];
  ms = cmv::MotionSlot{};
  if (!f.motionMask) {  // nothing copied this frame: the slot describes nothing; the next one starts afresh
    g_mhdr.slotTime[f.slot] = cmv::SlotTime{};  // R74a
    for (auto& fv : g_mhdr.focusView[f.slot]) fv = cmv::MotionView{};  // revision 4
    PublishMotionHeader();
    g_mPrev.valid = false;
    return false;
  }
  const bool poses = paired && xr && xr->poses;
  const uint64_t cuts = scenecut::g_cuts.load(std::memory_order_relaxed);
  // The reset reasons (R70 §9.2).
  bool rPrev = !g_mPrev.valid || !paired || g_mPrev.displayTime == 0;
  const bool rGen = g_mPrev.valid && g_mPrev.gen != g_gen;
  const bool rSeq = g_mPrev.valid && (g_mPrev.seq + 1 != seq || g_mPrev.engineFrame + 1 != f.engineFrame);
  bool rebased = false;
  const uint64_t ckBreaks = ckipd::g_mvBreaks.load(std::memory_order_relaxed);
  const bool rCut = g_mPrev.valid && (g_mPrev.cuts != cuts || g_mPrev.ckBreaks != ckBreaks || CameraCut(g_mPrev, f, &rebased));
  if (rebased && g_mPrev.cuts == cuts) g_mRebaseNoCut++;  // R71
  bool rJit = false;
  float jitCur[4][2] = {};
  bool jitCurOk[4] = {};
  for (auto& fv : g_mhdr.focusView[f.slot]) fv = cmv::MotionView{};  // revision 4: this slot's focus records
  for (int v = 0; v < 4; ++v) {
    if (!(f.motionMask & (1u << v))) continue;
    cmv::MotionView m = f.mview[v];
    jitCur[v][0] = jitCur[v][1] = NAN;
    const ProjNote& pn = f.proj[v];
    if (poses && static_cast<uint32_t>(v) < xr->viewCount && pn.ok &&
        JitterPx(pn.ox, pn.oy, pn.p00, pn.p11, pn.vw, pn.vh, xr->fov[v], jitCur[v]))
      jitCurOk[v] = true;
    m.jitterCurPx[0] = jitCur[v][0];
    m.jitterCurPx[1] = jitCur[v][1];
    if (g_mPrev.valid && g_mPrev.jitOk[v]) {
      m.jitterPrevPx[0] = g_mPrev.jit[v][0];
      m.jitterPrevPx[1] = g_mPrev.jit[v][1];
    }
    if (v >= 2) {  // revision 4: a focus view's unknown jitter does not reset the pair (its own jitter_proven gates it)
      g_mhdr.focusView[f.slot][v - 2] = m;
      continue;
    }
    if (!jitCurOk[v] || !(g_mPrev.valid && g_mPrev.jitOk[v])) rJit = true;
    ms.view[v] = m;
  }
  const uint32_t mvMask = f.motionMask;
  const bool reset = rPrev || rGen || rSeq || rCut || rJit;
  ms.seq = seq;
  ms.engineFrame = f.engineFrame;
  ms.displayTime = paired ? displayTime : 0;
  ms.qpcCommit = qpc;
  ms.prevSeq = g_mPrev.valid ? g_mPrev.seq : 0;
  ms.prevDisplayTime = g_mPrev.valid ? g_mPrev.displayTime : 0;
  ms.viewMask = mvMask;
  const uint32_t want = f.wantMask & 3u;
  // Revision 4: a focus view the mask slot has (this frame's mask views) without MVs here; any view with its depth.
  const bool focusPartial = f.focus && ((f.viewMask | f.motionOnlyMask) & 12u & ~mvMask) != 0;  // MEDIUM-1
  bool planeAny = false;
  for (int v = 0; v < 4; ++v)
    if ((mvMask & (1u << v)) && (f.mview[v].flags & cmv::view_flags::depth_plane)) planeAny = true;
  ms.flags = cmv::slot_flags::valid | (paired && displayTime ? cmv::slot_flags::display_time : 0u) |
             (paired ? 0u : cmv::slot_flags::late_commit) | ((mvMask & want) != want ? cmv::slot_flags::partial : 0u) |
             (reset ? cmv::slot_flags::reset : 0u) | (kMvIncludesJitter ? cmv::slot_flags::includes_jitter : 0u) |
             (kMvJitterFree ? cmv::slot_flags::jitter_free : 0u) | (kMvSkyIsInfinity ? cmv::slot_flags::sky_is_infinity : 0u) |
             (focusPartial ? cmv::slot_flags::focus_partial : 0u) | (planeAny ? cmv::slot_flags::depth_plane : 0u);
  if (focusPartial) g_mFocusPartial++;
  g_mhdr.slotTime[f.slot] = ctime::ToMotion(ctime::g_rec);  // R74a: this frame's content time (seq == this seq)
  g_mhdr.newestSeq = seq;
  g_mhdr.newestSlot = static_cast<uint32_t>(f.slot);
  PublishMotionHeader();
  g_mCommits++;
  if (reset) {
    g_mResets++;
    (rPrev ? g_mResetPrev : rGen ? g_mResetGen : rSeq ? g_mResetSeq : rCut ? g_mResetCut : g_mResetJit)++;
  }
  if ((mvMask & want) != want) g_mPartial++;
  g_lastMotionMs = GetTickCount64();
  DebugCommitMotion(f.slot, ms, xr);
  // This commit is the next one's previous.
  MotionPrev np;
  np.valid = paired && displayTime != 0;
  np.seq = seq;
  np.engineFrame = f.engineFrame;
  np.displayTime = paired ? displayTime : 0;
  np.gen = g_gen;
  np.cuts = cuts;
  np.ckBreaks = ckBreaks;
  np.camOk = f.camOk;
  np.camOOk = f.camOOk;  // R71
  for (int k = 0; k < 3; ++k) np.camC[k] = f.camC[k], np.camF[k] = f.camF[k], np.camO[k] = f.camO[k];
  for (int v = 0; v < 4; ++v) {
    np.jitOk[v] = jitCurOk[v];
    np.jit[v][0] = jitCurOk[v] ? jitCur[v][0] : 0.0f;
    np.jit[v][1] = jitCurOk[v] ? jitCur[v][1] : 0.0f;
    if (v < 2 && poses && static_cast<uint32_t>(v) < xr->viewCount) {
      np.poseOk[v] = true;
      memcpy(np.q[v], xr->q[v], sizeof(np.q[v]));
      memcpy(np.p[v], xr->p[v], sizeof(np.p[v]));
      memcpy(np.fov[v], xr->fov[v], sizeof(np.fov[v]));
    }
  }
  g_mPrev = np;
  return true;
}

// R69: the depth slot of this frame (render thread, in the commit, before the mask header): DCS's submitted pose /
// FOV / space per view and the DLSS jitter from them. Returns true when written.
bool CommitDepth(const Frame& f, uint64_t seq, int64_t displayTime, bool paired, int64_t qpc, const XrFrameInfo* xr) {
  if (!f.depth || !g_dview.load()) return false;
  cdp::DepthSlot& ds = g_dhdr.slot[f.slot];
  ds = cdp::DepthSlot{};
  if (!f.depthMask) {  // nothing written this frame: the slot describes nothing (no stale pairing)
    g_dhdr.slotTime[f.slot] = cdp::SlotTime{};  // R74a
    PublishDepthHeader();
    return false;
  }
  const bool poses = paired && xr && xr->poses;
  ds.seq = seq;
  ds.engineFrame = f.engineFrame;
  ds.displayTime = paired ? displayTime : 0;
  ds.qpcCommit = qpc;
  ds.viewMask = f.depthMask;
  ds.xrSpace = poses ? xr->space : 0;
  bool dual = false;
  for (int v = 0; v < 4; ++v) {
    if (!(f.depthMask & (1u << v))) continue;
    cdp::DepthView dv = f.dview[v];
    if (poses && static_cast<uint32_t>(v) < xr->viewCount) {
      memcpy(dv.poseOrientation, xr->q[v], sizeof(dv.poseOrientation));
      memcpy(dv.posePosition, xr->p[v], sizeof(dv.posePosition));
      memcpy(dv.xrFov, xr->fov[v], sizeof(dv.xrFov));
      dv.flags |= cdp::view_flags::pose;
      const ProjNote& pn = f.proj[v];
      if (pn.ok) {
        if (JitterPx(pn.ox, pn.oy, pn.p00, pn.p11, pn.vw, pn.vh, dv.xrFov, dv.jitterPx)) {
          dv.flags |= cdp::view_flags::jitter;
          g_dJitter++;
        } else {
          g_dJitterBad++;
        }
      }
    }
    if (dv.flags & cdp::view_flags::dual_camera) dual = true;
    ds.view[v] = dv;
  }
  ds.flags = cdp::slot_flags::valid | (paired && displayTime ? cdp::slot_flags::display_time : 0u) |
             (paired ? 0u : cdp::slot_flags::late_commit) |
             ((f.depthMask & f.viewMask) != f.viewMask ? cdp::slot_flags::partial : 0u) |
             (dual ? cdp::slot_flags::dual_camera : 0u) | (poses ? cdp::slot_flags::poses : 0u);
  g_dhdr.slotTime[f.slot] = ctime::g_rec;  // R74a: this frame's content time (seq == this seq)
  g_dhdr.newestSeq = seq;
  g_dhdr.newestSlot = static_cast<uint32_t>(f.slot);
  PublishDepthHeader();
  g_dCommits++;
  if (poses) g_dPoses++;
  g_lastDepthMs = GetTickCount64();
  DebugCommitDepth(f.slot, ds);
  return true;
}

// The frame's commit: the fence signalled after the frame's dispatches, then the header (render thread).
void Commit(int64_t displayTime, bool paired, const XrFrameInfo* xr = nullptr) {
  NoteFlightFrame();  // R88
  if (!g_f.begun) {
    if (g_relayout) Relayout();
    return;
  }
  LARGE_INTEGER t0, t1;
  QueryPerformanceCounter(&t0);
  const Frame f = g_f;
  g_f = Frame{};
  double sigUs = 0;
  bool symCommitted = false;  // R95
  ID3D11DeviceContext* c = g_s.ctx;
  if (f.tsFrame >= 0 && c) {
    c->End(g_r.dj[f.tsFrame]);
    g_r.tsPending[f.tsFrame] = true;
  }
  if (!f.skipped && f.slot >= 0 && f.viewMask && g_r.haveLayout) {
    const uint64_t seq = ++g_seq;
    if (f.depth || f.motion) ctime::Make(seq, displayTime, paired, xr, t0.QuadPart);  // R74a: before both companions
    if (f.sym) sym::PadSiblings(f.slot);  // (GPU work of this slot: before its fence value)
    if (g_r.ctx4 && g_r.fence) {
      LARGE_INTEGER s0{}, s1{};
      const bool sigTimed = qvcost::On();  // [Log] CostTiming: the fence signal's flush time (cost line only)
      if (sigTimed) QueryPerformanceCounter(&s0);
      g_r.ctx4->Signal(g_r.fence, seq);
      if (sigTimed) QueryPerformanceCounter(&s1);
      g_signals++;
      if (sigTimed) sigUs = (s1.QuadPart - s0.QuadPart) * g_qpcToUs;
    }
    sym::Commit(f, seq, displayTime, paired, xr);  // R95: first (before the other companions and the mask header)
    symCommitted = true;
    const bool withMotion = CommitMotion(f, seq, displayTime, paired, t0.QuadPart, xr);  // R70: first
    const bool withDepth = CommitDepth(f, seq, displayTime, paired, t0.QuadPart, xr);  // R69: before the mask header
    cm::MaskSlot& sl = g_hdr.slot[f.slot];
    sl.maskSeq = seq;
    sl.engineFrame = f.engineFrame;
    sl.displayTime = paired ? displayTime : 0;
    sl.qpcCommit = t0.QuadPart;
    sl.flags = cm::slot_flags::valid | (paired && displayTime ? cm::slot_flags::display_time : 0) |
               (paired ? 0 : cm::slot_flags::late_commit) | ((f.viewMask & f.wantMask) != f.wantMask ? cm::slot_flags::partial : 0) |
               (withDepth ? cm::slot_flags::depth : 0u) | (f.ovlMask ? cm::slot_flags::overlay : 0u);
    sl.viewMask = f.viewMask;
    for (int v = 0; v < 4; ++v) sl.view[v] = (f.viewMask & (1u << v)) ? f.view[v] : cm::MaskView{};
    g_hdr.newestMaskSeq = seq;
    g_hdr.newestSlot = static_cast<uint32_t>(f.slot);
    PublishHeader();
    g_commits++;
    (paired && displayTime ? g_paired : g_late)++;
    if ((f.viewMask & f.wantMask) != f.wantMask) g_partial++;
    g_lastCommitMs = GetTickCount64();
    g_lastPaired = paired && displayTime != 0;
    DebugCommit(f.slot, sl);
    FgCommit(f, true, &sl, withDepth, withMotion, xr);  // R71: CockpitFgDump
  } else {
    FgCommit(f, false, nullptr, false, false, xr);  // R71: a frame without a commit (counted as a gap while dumping)
    // R76: a frame skipped because the release fence holds every slot: the header (newestMaskSeq unchanged) still
    // refreshes heartbeatQpc, so the reader finds it fresh, finds no slot for its frame and releases newestMaskSeq.
    if (f.skipped && GetTickCount64() - g_hdrPubMs >= kBusyBeatMs) {
      PublishHeader();
      g_busyBeats++;
    }
  }
  if (f.skipped) g_mPrev.valid = false;  // R70: a frame without a commit breaks the MV chain
  covl::FrameEnd(f);  // R74b
  sym::FrameEnd(symCommitted);  // R95: its statistics ring, the learning from older frames
  if (sym::UpdateWide()) g_relayout = true;
  PollTiming();
  PollDumps();
  PollFg();  // R71
  if (g_relayout) Relayout();
  if (!qvcost::On()) return;  // [Log] CostTiming=0: no CPU time sample (the cost line shows 0)
  QueryPerformanceCounter(&t1);
  const double us = f.cpuUs + (t1.QuadPart - t0.QuadPart) * g_qpcToUs;
  std::lock_guard<std::mutex> lock(g_statMutex);
  g_cpuUsSum += us;
  g_cpuUsMax = std::max(g_cpuUsMax, us);
  g_sigUsSum += sigUs;
  g_sigUsMax = std::max(g_sigUsMax, sigUs);
  ++g_cpuN;
}

// DCS's xrEndFrame (render thread, before the layers): views still pending were not sampled before their
// transparent passes: dropped. Then the commit with the frame's displayTime.
// The FOVs of DCS's last submitted frames of four views (angles), for the FOV check (fixation_depth SubmittedViewHasFov).
struct Submitted {
  int64_t qpc = 0;  // 0: empty
  float fov[4][4] = {};
};
Submitted g_sub[8];
uint32_t g_subN = 0;
SRWLOCK g_subLock = SRWLOCK_INIT;
void NoteSubmitted(const XrFrameInfo& xr) {
  if (!xr.poses || xr.viewCount != 4) return;
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  AcquireSRWLockExclusive(&g_subLock);
  Submitted& s = g_sub[g_subN++ % 8];
  s.qpc = q.QuadPart;
  memcpy(s.fov, xr.fov, sizeof(s.fov));
  ReleaseSRWLockExclusive(&g_subLock);
}

void OnXrEndFrame(int64_t displayTime, const XrFrameInfo* xr = nullptr) {
  if (!Active()) return;
  if (xr) NoteSubmitted(*xr);
  if (symtr::Helmet() && symtr::g_frameNo == g_s.frame && xr && xr->poses && displayTime > 0 &&
      (xr->viewCount == 2 || xr->viewCount == 4)) {
    for (unsigned v = 0; v < xr->viewCount; ++v) {
      const auto& q = xr->q[v];
      const auto& p = xr->p[v];
      const auto& f = xr->fov[v];
      symtr::Line("E %llu %lld %u %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g",
                  static_cast<unsigned long long>(g_s.frame), static_cast<long long>(displayTime), xr->viewCount, v,
                  q[0],q[1],q[2],q[3], p[0],p[1],p[2], f[0],f[1],f[2],f[3]);
    }
  }
  if (g_idle && !g_f.begun && !HasPending()) return;  // R67: no reader; nothing was sampled this frame
  if (HasPending()) {
    g_droppedAtEnd++;
    DropPending();
  }
  if (!g_f.begun) g_xeEmpty++;
  Commit(displayTime, true, xr);
}

// R67: idle <-> active (render thread, at a frame boundary: nothing pending, nothing begun). One header write.
void SetIdle(bool idle) {
  g_idle = idle;
  g_idleA.store(idle, std::memory_order_relaxed);
  fdexport::g_maskUploads = !idle;  // the CPU gProj capture only while masks are made
  fixdepth::g_mvWanted = MvWantedNow();  // R76 (HB-3): the MV note follows the mask's heartbeat too
  (idle ? g_toIdle : g_toActive)++;
  PublishDepthHeader();  // R69: its idle flag follows the mask's too
  PublishMotionHeader();  // R70
  PublishSymHeader();  // R95
  if (idle) g_mPrev.valid = false;
  if (!idle) {
    // R115 (H1): NoteFlightFrame samples only at commits, and an idle reader makes none: g_flightBits' bit 0 / 1 are the
    // last samples before the idle stretch, and the first commit after it would count every quad frame culled meanwhile
    // as this frame's (bit 0). Both stale bits said "flight" -> the gate opened at a resume in the F10 map (a map
    // relayout). The signal starts again here: two fresh samples are needed (the first fresh one's bit 0 may still
    // count the idle stretch's quad frames: g_quadSeen is not moved, because this frame's world, culled before its
    // first pass, is already in g_quadFrame). The closed stretch restarts too: an idle stretch is not a closed-gate
    // hold (it ran g_gateClosedMs past g_mapHoldMaxMs and opened the backstop at once). g_flightNoted is kept: it is a
    // pre-idle engine frame (g_s.frame advances every frame, idle or not), so this frame's first commit samples.
    g_flightBits = 0;
    g_gateClosedMs = 0;
    g_gateTimedOut = false;
  }
  PublishHeader();
}

// R95: the symbology block's reader heartbeat.
void SetSymIdle(bool idle) {
  g_sIdle = idle;
  g_sIdleA.store(idle, std::memory_order_relaxed);
  (idle ? g_sToIdle : g_sToActive)++;
  PublishSymHeader();
}

// R70: the motion block's reader heartbeat.
void SetMotionIdle(bool idle) {
  g_mIdle = idle;
  g_mIdleA.store(idle, std::memory_order_relaxed);
  fixdepth::g_mvWanted = MvWantedNow();  // the OM hooks' MV note only while copying (R76: and the mask active)
  (idle ? g_mToIdle : g_mToActive)++;
  g_mPrev.valid = false;  // the first commit after idle / resume is a reset
  PublishMotionHeader();
}

// R69: the depth block's reader heartbeat (depth is made only while it and the mask's are fresh).
void SetDepthIdle(bool idle) {
  g_dIdle = idle;
  g_dIdleA.store(idle, std::memory_order_relaxed);
  (idle ? g_dToIdle : g_dToActive)++;
  PublishDepthHeader();
}

// R67: the reader's heartbeat, once per frame at its first pass; sets the state for this frame.
void UpdateReader() {
  cm::Header* v = g_view.load(std::memory_order_relaxed);
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  const bool alive = v && cm::reader_alive(v, q.QuadPart, g_qpcFreq);
  if (alive == g_idle) SetIdle(!alive);
  if (g_idle) g_idleFrames++;
  if (cdp::Header* d = g_dview.load(std::memory_order_relaxed)) {  // R69
    const bool dAlive = cdp::reader_alive(d, q.QuadPart, g_qpcFreq);
    if (dAlive == g_dIdle) SetDepthIdle(!dAlive);
  }
  if (cmv::Header* m = g_mview.load(std::memory_order_relaxed)) {  // R70
    const bool mAlive = cmv::reader_alive(m, q.QuadPart, g_qpcFreq);
    if (mAlive == g_mIdle) SetMotionIdle(!mAlive);
  }
  if (csy::Header* sv = g_sview.load(std::memory_order_relaxed)) {  // R95
    const bool sAlive = csy::reader_alive(sv, q.QuadPart, g_qpcFreq) ||
                        g_symPublishAlways.load(std::memory_order_relaxed);  // R97: [Dev] SymbologyPublishAlways
    if (sAlive == g_sIdle) SetSymIdle(!sAlive);
  }
}

// fixation_depth.h's EndFrame (the next frame's first pass): a frame xrEndFrame did not commit is committed late.
// Then the reader heartbeat decides this frame (R67).
void OnEndFrame() {
  if (HasPending()) {
    g_droppedAtEnd++;
    DropPending();
  }
  if (!Active()) return;
  if (g_f.begun || !g_idle) Commit(0, false);
  UpdateReader();
}
