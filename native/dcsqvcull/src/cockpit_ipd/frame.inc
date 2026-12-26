// A frame's camera latched and checked, the previous frame's matrices
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

void ResetOwnship();  // (the ownship section)
void DormReset();     // R128 (the dormant section)
void ResetFrameStamps();  // (after the dump section): every state that holds a g_frame value
void ResetRender() {
  ResetOwnship();
  DormReset();
  ResetFrameStamps();
  g_f = Frame{};
  NoteDroppedShift();
  memset(g_prevDw, 0, sizeof(g_prevDw));
  g_offNext = false;
  g_frame = 0;
  g_tooBigAt = -1;  // R77
  g_match = Matcher{};
  g_axis = Axis{};
  g_gaze = GazeRing{};
  g_lastBoostSeq = g_lastGazeSeq = 0;
  g_inertSelf = g_inertAxis = false;
  g_winAttempts = g_winFails = g_winFrames = 0;
  for (Known& k : g_known) k = Known{};
  g_useClock = 0;
  for (int t = 0; t < 4; ++t) g_store[t] = PrevStore{}, g_cur[t] = PrevStore{};
  g_relRefuted = false;
  g_relGood = g_relLogs = g_gateLogs = g_selfFailLogs = 0;
  g_prevTraced = false;
  t_capOnly = false;
  for (bool& b : g_loggedView) b = false;
  g_loggedAxis = g_loggedK = g_loggedLag = g_loggedTag = false;
  g_loggedLagValue = 0;
  t_cls = kClsNone;
  t_view = -1;
  t_pass = nullptr;
  t_gbDepth = 0;
  t_gbForeign = false;
  t_fwdArmed = false;
  g_restN = 0;
  for (LightCopy& l : g_lightCopy) l.valid = false, l.res = nullptr, l.base = 0;
  t_lightDraws = t_lightSplits = 0;
  g_lightMultiSeen = false;
  g_lightCount = 0;
  g_lightTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  g_lightMissLogs = 0;
  t_lightBusy = false;
  t_lightUploads = t_lightFwdN = 0;
  g_ovlAttempts = g_ovlFails = 0;
  g_ovlInert = false;
  g_ovlProbeLeft = kOvlProbeBudget;
  g_ovlDrawProbeLeft = kOvlDrawProbe;
  t_ovlProbe = false;
  g_ovlRestN = 0;
  g_ovlRestView = -1;
  g_ovlRestFrame = ~0ull;
  g_ackWasActive = false;
  g_ackDropLogs = g_ambAckLogs = 0;
  g_ackHold = AckHold{};
  g_pauseHold = PauseHold{};
  g_pauseKeepNow = false;
  g_ackMissRun = 0;
  g_ackNoEvidence = false;
  ResetMvpState();
}

// Each top-level pass boundary: new BoostOut and GazeOut records.
void Poll() {
  if (void* v = g_boostView.load(std::memory_order_relaxed)) {
    const uint64_t seq = *static_cast<const volatile uint64_t*>(v);
    if (seq != g_lastBoostSeq) {
      psh::BoostOut b{};
      if (psh::seqlock_read(static_cast<const psh::BoostOut*>(v), b, 3)) {
        g_lastBoostSeq = b.seq;
        g_st.boostReads++;
        g_match.Push(FromBoost(b), g_frame);
      } else if (seq != 0) {
        g_st.boostTorn++;
      }
    }
  }
  if (void* v = g_gazeView.load(std::memory_order_relaxed)) {
    const uint64_t seq = *static_cast<const volatile uint64_t*>(v);
    if (seq != g_lastGazeSeq && !(seq & 1)) {
      GazeOut g{};
      if (SeqRead(v, g, 3)) {
        g_lastGazeSeq = g.seq;
        GazeRec r;
        r.displayTime = g.displayTime;
        for (int k = 0; k < 4; ++k) r.fov[k] = g.fovTan[0][k];
        g_gaze.Push(r);
        g_st.gazeReads++;
      }
    }
  }
}

bool InertNow(const char** why) {
  if (g_match.fault) return *why = "pairFault", true;
  if (g_match.KBad()) return *why = "k out of range", true;
  if (g_inertSelf) return *why = "self-check rate", true;
  if (g_inertAxis) return *why = "eye axis sign", true;
  return false;
}

// The frame's eye separation measured before it renders: main.cpp's culling hook (HookCollect) passes the distance
// between the two peripheral views' frustum apexes (DCS units, the eyes DCS renders this frame with, pupil shift
// included) once per collect call with exactly two peripheral / focus pairs. The latch uses a sample only when
// exactly one arrived since the previous latch (that frame's own; DCS culls a frame's views in one call before
// its passes).
std::atomic<uint64_t> g_cullSeq{0};
std::atomic<double> g_cullSep{0.0};
uint64_t g_cullSeqLatched = 0;
// eyes: the same as a vector, from one of the two apexes to the other, whichever way round.
std::atomic<double> g_cullEyes[3]{};
void NoteCullSep(double sep, const double* eyes = nullptr) {
  if (!(sep > 0) || !std::isfinite(sep)) return;
  g_cullSep.store(sep, std::memory_order_relaxed);
  for (int i = 0; i < 3; ++i) g_cullEyes[i].store(eyes ? eyes[i] : 0.0, std::memory_order_relaxed);
  g_cullSeq.fetch_add(1, std::memory_order_release);
}
// A latch without a new BoostOut record (carried) keeps the last record's h. The layer writes nothing at all once
// Depth boost is switched off in its ini ([DepthBoost] Enabled=0: the scale is 1 from that display time on, no
// final enabled = 0 record), so the carried h would push the cockpit past the true eye by h for up to lag +
// kCarryMax frames while DCS already renders the true eyes. Pure: true when the measured separation (sepM / k,
// less the learned bias) lies nearer the record's base IPD than its rendered IPD, which differ by 1 mm or more.
inline bool CarriedUnboosted(double sepM, double k, double bias, const Rec& rec) {
  if (!(sepM > 0) || !(k > 0) || RecH(rec) == 0) return false;
  const double meas = sepM / k - bias;
  const double base = rec.base, rendered = RecIpd(rec);
  if (!(std::fabs(rendered - base) >= 1e-3)) return false;
  return std::fabs(meas - base) < std::fabs(meas - rendered);
}
std::atomic<uint64_t> g_carriedUnboosted{0}, g_carriedNoSep{0};
std::atomic<uint64_t> g_cullAgree{0}, g_cullDisagree{0};
std::atomic<uint64_t> g_ambByCull{0}, g_ambCullUndecided{0};  // ambiguous latches decided by the measured separation
// The measured separation's precision (against view 1's |C1 - C0| of the same frame, DCS units): an EMA and the
// largest deviation; the per-frame pick below runs only once it is established (kCullPreciseN samples, EMA under
// kCullPreciseM). Picks made, and those that changed the latch's h.
constexpr int kCullPreciseN = 60;
constexpr double kCullPreciseM = 0.01e-3, kPickTol = 0.05e-3, kPickMargin = 0.02e-3;
double g_cullDevEma = 0, g_cullDevMax = 0;
uint64_t g_cullDevN = 0;
std::atomic<uint64_t> g_pickMeas{0}, g_pickChanged{0}, g_pickNone{0};
inline bool CullPrecise() { return g_cullDevN >= static_cast<uint64_t>(kCullPreciseN) && g_cullDevEma < kCullPreciseM; }  // at view 1: the sample vs |C1 - C0| within 0.3 mm
// "Fast head-turn compensation": how far the culling call's line lies from view 1's |C1 - C0| of the same frame (radians, an EMA); it
// names the frame's record only once that is established. And how many records the frame's own is behind the one the
// matcher takes, as view 1 saw it: for frames without a sample.
double g_cullLineEma = 0;
uint64_t g_cullLineN = 0;
int g_lineBehind = 0;
inline bool CullLinePrecise() { return g_cullLineN >= static_cast<uint64_t>(kCullPreciseN) && g_cullLineEma < 1e-3; }
int g_carriedUnboostedLogs = 0;
void DormantDecide();  // R128 (below, after the frame dump's state it reads)

// The frame's one latch (view 0's first cockpit upload, DCS's original bytes).
void LatchFrame(const uint8_t* s0) {
  Frame& f = g_f;
  f.latched = true;
  const uint64_t cullSeq = g_cullSeq.load(std::memory_order_acquire);  // (consumed by every latch)
  const bool oneSample = cullSeq == g_cullSeqLatched + 1;
  g_cullSeqLatched = cullSeq;
  f.cullSep = oneSample ? g_cullSep.load(std::memory_order_relaxed) : 0.0;
  for (int i = 0; i < 3 && oneSample; ++i) f.cullEyes[i] = g_cullEyes[i].load(std::memory_order_relaxed);
  f.observe = Observe();
  f.lighting = g_cfgLighting.load(std::memory_order_relaxed);
  if (ForeignTableHooks()) {
    f.off = true;
    g_st.offForeign++;
    g_offNext = false;
    return;
  }
  if (g_offNext) {
    f.off = true;
    f.offTail = true;
    g_st.offNext++;
    g_offNext = false;
    return;
  }
  if (g_relRefuted) {  // gPrevFrameViewProj not established: today's image until kRelRecover frames agree
    f.off = true;
    g_st.offPrevRel++;
    return;
  }
  double fov[4];
  const bool fovOk = StructFov(s0, fov);
  f.lo = g_match.Latch(g_frame, g_gaze.n ? &g_gaze : nullptr, fovOk ? fov : nullptr);
  f.path = f.lo.path;
  double h = f.lo.stale ? 0.0 : f.lo.h;  // ambiguous: the smallest plausible shift (Matcher::Latch)
  int back = f.lo.pick;  // the record the frame gets, counted from the newest
  {
    if (!f.lo.stale && f.lo.carried && h != 0) {
      if (!oneSample) {
        g_carriedNoSep++;
      } else if (CarriedUnboosted(g_cullSep.load(std::memory_order_relaxed), g_match.K(), g_match.bias, f.lo.rec)) {
        h = 0;  // DCS renders this frame at the true eyes: nothing to move back
        g_carriedUnboosted++;
        if (g_carriedUnboostedLogs < 10) {
          ++g_carriedUnboostedLogs;
          Log("cockpit ipd: frame %llu: no new BoostOut record and the frame's eyes (measured %.2f mm apart) are "
              "unboosted (record: base %.2f, rendered %.2f mm): h 0",
              static_cast<unsigned long long>(g_frame), g_cullSep.load() / g_match.K() * 1e3, f.lo.rec.base * 1e3,
              RecIpd(f.lo.rec) * 1e3);
        }
      }
    }
  }
  // An ambiguous latch (a scale step between the plausible records: Depth boost switched off or on, a stepped
  // return) gave view 0 the smallest plausible shift, which is wrong for view 0 whenever DCS still renders the
  // larger one (live 2026-10-14, AH-64D, Depth boost off: view 0's cockpit at the boosted eye for that frame, views
  // 1-3 right). The frame's own eye separation, measured before it renders, picks the record the way view 1's
  // |C1 - C0| does (VerifiedH), so every view gets it.
  bool ambDecided = false;  // R77: the ambiguity decided by the frame's measured separation
  if (!f.lo.stale && f.lo.ambiguous && f.cullSep > 0 && !g_match.fault) {
    double hv = 0;
    if (g_match.VerifiedH(f.cullSep, f.lo, &hv)) {
      h = hv;
      ambDecided = true;
      g_ambByCull++;
    } else {
      g_ambCullUndecided++;
    }
  }
  // Every latch whose candidate records differ (a ramp, a step): the record the frame's measured separation names
  // (live 2026-10-14, F/A-18, a 5 mm/s dual-camera ramp: the lag path took the record one ahead of the one DCS
  // rendered in alternate frames, the cockpit 0.1 mm off the true eye every other frame: edge shimmer).
  if (!f.lo.stale && f.lo.path != kPathSame && f.cullSep > 0 && !g_match.fault && CullPrecise()) {
    const int b = g_match.MeasuredPick(f.cullSep, kPickTol, kPickMargin);
    if (b >= 0) {
      const double hm = RecH(g_match.At(b));
      if (std::fabs(hm - h) > 5e-6) g_pickChanged++;
      h = hm;
      f.lo.rec = g_match.At(b);
      f.lo.ambiguous = false;  // (views 1-3 keep this h: the frame's own separation decided it)
      back = b;
      g_pickMeas++;
    } else {
      g_pickNone++;
    }
  }
  if (!f.lo.stale) f.line.Take(g_match, back);
  if (f.line.Has()) {
    // "Fast head-turn compensation": which record's line, also while the eye distance is the same in all of them.
    g_st.lineFrames++;
    if (NonZero(f.cullEyes) && CullLinePrecise()) {
      const int b = f.line.Better(f.v[0].R, f.cullEyes, h);
      if (b >= 0) f.line.used = b, g_st.linePicked++;
    } else if (const int b = std::clamp(f.line.used + g_lineBehind, 0, f.line.n - 1); f.line.rec[b].HasLine()) {
      f.line.used = b;
    }
  }
  // R77: the boost DCS renders with, before the gates below (an ambiguity not decided here: views 1-3's
  // verification may decide it, else unknown)
  f.boostH = f.lo.stale || (f.lo.ambiguous && !ambDecided) ? NAN : h;
  g_lastBoostH = f.boostH;
  const bool real = !f.lo.stale && (RecH(f.lo.rec) != 0 || f.lo.ambiguous);
  if (f.lo.stale) (f.lo.dry ? g_st.offDry : g_st.offStale)++;
  else if (!real) g_st.offScale1++;
  if (!f.lo.stale && f.lo.ambiguous) {
    g_st.pairAmb++;
    // The stereo ack promises the layer ramps the scale (no steps): a step while it was active is a contract
    // violation of the layer's, counted and logged (the frame is still handled as an ambiguous step).
    if (g_ackWasActive) {
      g_st.ambAckActive++;
      if (g_ambAckLogs < 5) {
        ++g_ambAckLogs;
        Log("cockpit ipd: frame %llu: a scale step of %.1f mm per eye (h %.2f..%.2f mm) while the stereo ack was "
            "active (the layer should ramp)",
            static_cast<unsigned long long>(g_frame), f.lo.hSpread * 1e3, f.lo.hLo * 1e3, f.lo.hHi * 1e3);
      }
    }
  }
  if (f.lo.carried) (f.lo.late ? g_st.carriedLate : g_st.carried)++;
  const char* why = nullptr;
  if (h != 0 && InertNow(&why)) {
    h = 0;
    g_st.offInert++;
  } else if (real && g_match.fault) {
    g_st.offFault++;
  }
  // An ambiguous frame with a plausible record beyond the limit: view 0 not
  // patched (views 1-3 follow their verified record, with the same limit).
  const double hBig = f.lo.ambiguous ? std::max(std::fabs(f.lo.hLo), std::fabs(f.lo.hHi)) : std::fabs(h);
  if (std::fabs(h) > kMaxShiftM || hBig > kMaxShiftM) {
    if (g_st.tooBig++ == 0)
      Log("cockpit ipd: per-eye shift %.1f mm > %.0f mm ignored", std::max(std::fabs(h), hBig) * 1e3, kMaxShiftM * 1e3);
    g_tooBigAt = static_cast<int64_t>(g_frame);
    h = 0;
  }
  if (std::fabs(h) < 0.05e-3) h = 0;
  g_pauseKeepNow = PauseKeepsShift(g_pauseHold, g_userOff.load(std::memory_order_relaxed), real && h != 0,
                                   g_frame);
  if (g_pauseKeepNow) g_pauseHeldFrames++;
  if (g_userOff.load(std::memory_order_relaxed) && !g_pauseKeepNow) h = 0;
  const double shift = g_cfgShiftMm.load(std::memory_order_relaxed);
  if (!real && shift != 0) {
    h = shift * 1e-3;
    f.path = kPathTest;
  }
  f.h = h;
  g_lastH = h;
  g_lastPath = f.path;
  g_lastScale = real ? f.lo.rec.scale : 1.0;
  DormantDecide();  // R128: the frame's h is final here unless the latch is ambiguous (then not dormant)
}

// View t's Dw / Dp for this frame (at its first cockpit upload).
void ComputeDw(int t) {
  ViewFrame& vf = g_f.v[t];
  if (vf.dwReady) return;
  vf.dwReady = true;
  if (!vf.captured) {  // no store entry read: consistent only when no shift was recorded either
    vf.dpStore[0] = vf.dpStore[1] = vf.dpStore[2] = 0;
    vf.storeOk = !NonZero(g_prevDw[t]);
  }
  // Dp: the translation between DCS's previous gViewProj of this view and the one we sent (the store).
  for (int i = 0; i < 3; ++i) vf.dp[i] = vf.dpStore[i], vf.dw[i] = 0;
  if (g_f.off) {
    vf.dp[0] = vf.dp[1] = vf.dp[2] = 0;
    return;
  }
  if (g_f.h == 0) return;
  vf.h = g_f.h;  // every class of this view uses this Dw (an ambiguous frame's later f.h change is not seen here)
  double u[3] = {vf.R[0][0], vf.R[0][1], vf.R[0][2]};
  if (g_f.line.Has() && g_f.v[0].haveOrig) {
    LineWorld(g_f.line.Used().line, g_f.v[0].R, u);
  } else if (!(g_axis.Learned() && g_f.v[0].haveOrig && g_axis.World(g_f.v[0].R, u))) {
    const double l = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    if (!(l > 0.5)) return;
    for (double& x : u) x /= l;
  }
  const double sg = (t & 1) ? -1.0 : 1.0;
  const double m = sg * g_f.h * g_match.K();
  for (int i = 0; i < 3; ++i) vf.dw[i] = m * u[i];
}

// View 1's first original upload: the measured eye separation.
void VerifyFrame() {
  Frame& f = g_f;
  f.verified = true;
  const ViewFrame& a = f.v[0];
  const ViewFrame& b = f.v[1];
  const double d[3] = {b.C[0] - a.C[0], b.C[1] - a.C[1], b.C[2] - a.C[2]};
  const double sep = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  double u[3] = {a.R[0][0], a.R[0][1], a.R[0][2]};
  if (f.line.Has() || (g_match.count && g_match.At(0).HasLine())) {
    // Nothing to learn: the line stands otherwise in the next frame. Views 1-3 take the record this frame's eyes name,
    // and the next frame starts from there if it has no measurement of its own.
    if (f.line.Has()) {
      if (const int b2 = f.line.Better(a.R, d, f.h); b2 >= 0) {
        g_lineBehind = std::clamp(g_lineBehind + b2 - f.line.used, 1 - LinePick::kN, LinePick::kN - 1);
        f.line.used = b2;
        g_st.lineLate++;
      }
      LineWorld(f.line.Used().line, a.R, u);
    }
    if (const double l = Norm3(f.cullEyes); l > 1e-4 && sep > 1e-4) {
      const double sg = f.cullEyes[0] * d[0] + f.cullEyes[1] * d[1] + f.cullEyes[2] * d[2] < 0 ? -1.0 : 1.0;
      double e[3];
      for (int i = 0; i < 3; ++i) e[i] = sg * f.cullEyes[i] / l - d[i] / sep;
      const double w = 1.0 / static_cast<double>(std::min<uint64_t>(++g_cullLineN, 64));
      g_cullLineEma = g_cullLineEma * (1 - w) + std::min(Norm3(e), 0.1) * w;
    }
  } else {
    g_axis.Add(a.R, d);
  }
  if (!f.line.Has() && g_axis.Learned()) {
    g_axis.World(a.R, u);
    if (!g_loggedAxis) {
      g_loggedAxis = true;
      Log("cockpit ipd: eye axis learned, %.2f deg from the camera's right axis", g_axis.AngleToRightDeg());
    }
  }
  if (sep > 1e-4 && d[0] * u[0] + d[1] * u[1] + d[2] * u[2] <= 0 && !g_inertAxis) {
    g_inertAxis = true;
    Log("cockpit ipd: the right eye is not on the +axis side of the left one; inert");
  }
  // The culling call's separation against this frame's |C1 - C0| (the same eyes when it is this frame's sample).
  if (f.cullSep > 0 && sep > 0) {
    const double dev = std::fabs(f.cullSep - sep);
    (dev <= 0.3e-3 ? g_cullAgree : g_cullDisagree)++;
    const double w = 1.0 / static_cast<double>(std::min<uint64_t>(g_cullDevN + 1, 64));
    g_cullDevEma = g_cullDevEma * (1 - w) + std::min(dev, 1e-3) * w;
    g_cullDevMax = std::max(g_cullDevMax, dev);
    ++g_cullDevN;
  }
  if (!f.off && !f.lo.stale && f.lo.lagOk[0]) {
    // An ambiguous latch (a scale step between plausible records): views 1-3
    // take the record this frame's |C1 - C0| verifies, with the latch's gates;
    // not decisive: they keep view 0's smallest plausible shift.
    if (f.lo.ambiguous) {
      double hv = 0;
      const char* why = nullptr;
      if (!g_match.fault && g_match.VerifiedH(sep, f.lo, &hv)) {
        f.boostH = hv;  // R77: the verified record, before the gates
        g_lastBoostH = hv;
        if (hv != 0 && InertNow(&why)) hv = 0;
        if (std::fabs(hv) > kMaxShiftM) g_tooBigAt = static_cast<int64_t>(g_frame);  // R77
        if (std::fabs(hv) > kMaxShiftM || std::fabs(hv) < 0.05e-3 ||
            (g_userOff.load(std::memory_order_relaxed) && !g_pauseKeepNow))
          hv = 0;
        f.h = hv;
        g_lastH = hv;
        g_st.pairAmbVerified++;
      } else {
        g_st.pairAmbUnverified++;
      }
    }
    const int lagBefore = g_match.lag;
    const bool faultBefore = g_match.fault;
    g_match.Verify(sep, f.lo);
    if (g_match.lag != lagBefore) Log("cockpit ipd: frame pairing lag %d -> %d records", lagBefore, g_match.lag);
    if (g_match.fault != faultBefore)
      Log(g_match.fault ? "cockpit ipd: pairing fault (eye distance off by > 3 mm at every lag for 10 frames; DCS "
                          "overrides the eye distance?); shift 0 until 60 frames agree"
                        : "cockpit ipd: pairing agrees again");
    if (!g_loggedK && g_match.kN >= 30) {
      g_loggedK = true;
      Log("cockpit ipd: k = %.4f DCS units per metre%s", g_match.kEst,
          g_match.KBad() ? " (outside 0.95..1.05: inert)" : std::fabs(g_match.kEst - 1) > 0.01 ? " (warning: used)" : "");
    }
  }
}

// The world translation of the store: sent = T(-dp) * vp, i.e. dp = -(row 3
// of W = sent * vp^-1), W a pure translation (rows 0..2 the identity). False
// when it is not one. 0 when that frame was not patched.
bool StoreShift(const PrevStore& p, double dp[3]) {
  dp[0] = dp[1] = dp[2] = 0;
  if (!p.patched || !memcmp(&p.sent, &p.vp, sizeof(M4))) return true;
  M4 inv;
  if (!Inv4(p.vp, &inv)) return false;
  const M4 w = MulM(p.sent, inv);
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      if (r == 3 && c < 3) continue;
      if (!(std::fabs(w.a[r][c] - (r == c ? 1.0 : 0.0)) <= 1e-4)) return false;
    }
  for (int i = 0; i < 3; ++i) {
    dp[i] = -w.a[3][i];
    if (!std::isfinite(dp[i])) return false;
  }
  return true;
}

// A matrix as 16 compact values, rows separated by '|'.
void FmtM(char* out, size_t n, const M4& m) {
  size_t k = 0;
  out[0] = 0;
  for (int r = 0; r < 4 && k < n; ++r) {
    const int w = snprintf(out + k, n - k, "%s%.6g %.6g %.6g %.6g", r ? "|" : "", m.a[r][0], m.a[r][1], m.a[r][2],
                           m.a[r][3]);
    if (w < 0) break;
    k += static_cast<size_t>(w);
  }
}

// [Perception] CockpitTrueIpdPrevLog: the raw fields and the relations of one view's first cockpit upload.
void TracePrev(int t, const uint8_t* s, const PrevStore& st, bool have, const ViewFrame& vf, const double d[3],
               bool centreOk, double xfRes) {
  const unsigned long long fr = static_cast<unsigned long long>(g_frame);
  char a[300];
  FmtM(a, sizeof(a), LoadM(s, kOffViewProj));
  TraceLine("pv %llu v%d VP %s", fr, t, a);
  const M4 pvp = LoadM(s, kOffPrevVP);
  FmtM(a, sizeof(a), pvp);
  TraceLine("pv %llu v%d PVP %s", fr, t, a);
  FmtM(a, sizeof(a), LoadM(s, kOffProj));
  TraceLine("pv %llu v%d P %s", fr, t, a);
  float o[4], cp[4];
  memcpy(o, s + kOffOrigin, sizeof(o));
  memcpy(cp, s + kOffCamPos, sizeof(cp));
  TraceLine("pv %llu v%d origin %.6g %.6g %.6g %.6g campos %.6g %.6g %.6g vi3 %.6g %.6g %.6g xfres %.2g", fr, t, o[0],
            o[1], o[2], o[3], cp[0], cp[1], cp[2], vf.C[0], vf.C[1], vf.C[2], xfRes);
  if (!have) {
    TraceLine("pv %llu v%d prev none (no stored frame %llu)", fr, t, fr ? fr - 1 : 0ull);
    return;
  }
  FmtM(a, sizeof(a), st.vp);
  TraceLine("pv %llu v%d prevVP %s", fr, t, a);
  if (st.patched) {
    FmtM(a, sizeof(a), st.sent);
    TraceLine("pv %llu v%d prevSent %s", fr, t, a);
  }
  M4 inv;
  if (Inv4(st.vp, &inv)) {
    FmtM(a, sizeof(a), MulM(inv, pvp));
    TraceLine("pv %llu v%d Y=prevVP^-1*PVP %s", fr, t, a);
    FmtM(a, sizeof(a), MulM(pvp, inv));
    TraceLine("pv %llu v%d X=PVP*prevVP^-1 %s", fr, t, a);
  }
  TraceLine("pv %llu v%d rel: d %.3f %.3f %.3f mm (ref v%d %.3f %.3f %.3f) prevC %.6g %.6g %.6g prevO %.6g %.6g %.6g "
            "dp %.3f %.3f %.3f mm (recorded %.3f %.3f %.3f) %s%s%s",
            fr, t, d[0] * 1e3, d[1] * 1e3, d[2] * 1e3, g_f.relRefView, g_f.relRef[0] * 1e3, g_f.relRef[1] * 1e3,
            g_f.relRef[2] * 1e3, st.C[0], st.C[1], st.C[2], st.o[0], st.o[1], st.o[2], vf.dpRaw[0] * 1e3,
            vf.dpRaw[1] * 1e3, vf.dpRaw[2] * 1e3, g_prevDw[t][0] * 1e3, g_prevDw[t][1] * 1e3,
            g_prevDw[t][2] * 1e3, !centreOk ? "NO CENTRE" : vf.relOk ? "ok" : "BAD (not this eye's previous camera)",
            vf.storeOk ? "" : ", STORE MISMATCH", g_f.relRefView == t ? ", reference" : "");
}

// The view's first cockpit G-buffer upload (DCS's bytes): the gPrevFrameViewProj
// check against the previous frame's store, Dp from the store, this frame's
// store entry, the exact-equality statistic and the trace.
void CapturePrev(int t, const uint8_t* s) {
  Frame& f = g_f;
  ViewFrame& vf = f.v[t];
  vf.captured = true;
  const M4 pvp = LoadM(s, kOffPrevVP), vp = LoadM(s, kOffViewProj);
  const PrevStore& st = g_store[t];
  const bool have = st.valid && st.tag == g_frame;  // committed by the previous frame (tag = its g_frame + 1)
  float of[3];
  memcpy(of, s + kOffOrigin, sizeof(of));
  const double o[3] = {of[0], of[1], of[2]};
  // Exact equality with DCS's previous gViewProj (the original R6 statistic).
  if (have) {
    double err = 0, sc = 1;
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c) {
        err = std::max(err, std::fabs(pvp.a[r][c] - st.vp.a[r][c]));
        sc = std::max(sc, std::fabs(pvp.a[r][c]));
      }
    (err <= 1e-5 * sc ? g_st.prevOk : g_st.prevBad)++;  // legacy counters, logged as "legacy prev VP exact-equality"
  }
  // gPrevFrameTransform against gViewProjInv * gPrevFrameViewProj (diagnostic).
  double xfRes = 0;
  {
    const M4 x = LoadM(s, kOffPrevXf), ref = MulM(LoadM(s, kOffViewProjInv), pvp);
    double sc = 1;
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c) {
        xfRes = std::max(xfRes, std::fabs(x.a[r][c] - ref.a[r][c]));
        sc = std::max(sc, std::fabs(ref.a[r][c]));
      }
    xfRes /= sc;
    (xfRes <= 1e-3 ? g_st.xfStd : g_st.xfOther)++;
  }
  // Dp from the store; it must equal the Dw recorded for that view (bookkeeping).
  vf.storeOk = true;
  if (have && !StoreShift(st, vf.dpStore)) vf.storeOk = false;
  if (!have) vf.dpStore[0] = vf.dpStore[1] = vf.dpStore[2] = 0;
  const double tolS = 2e-5 + 2e-6 * Norm3(vf.C);
  for (int i = 0; i < 3; ++i)
    if (!(std::fabs(vf.dpStore[i] - g_prevDw[t][i]) <= tolS)) vf.storeOk = false;
  // Verified: the sent matrix is T(-Dp) * DCS's for the recorded Dp. Dp is
  // then that exact vector (the matrix inverse adds ~1e-17 of noise, which
  // would turn every unpatched frame into a "tail" one).
  for (int i = 0; i < 3; ++i) vf.dpRaw[i] = vf.dpStore[i];
  if (vf.storeOk)
    for (int i = 0; i < 3; ++i) vf.dpStore[i] = g_prevDw[t][i];
  if (!vf.storeOk) {
    g_st.storeMis++;
    f.relFail = true;
  }
  // The camera of gPrevFrameViewProj against DCS's previous camera of this view.
  double d[3] = {};
  bool centreOk = true;
  vf.relHave = have;
  vf.relOk = true;
  if (have) {
    double cp[3];
    centreOk = Centre(pvp, cp);
    if (!centreOk) {
      vf.relOk = false;
      g_st.relNoCentre++;
    } else {
      for (int i = 0; i < 3; ++i) d[i] = cp[i] - st.C[i];
      const double tol = kRelTolM * g_match.K() + 1e-6 * (Norm3(st.C) + Norm3(cp));
      if (!f.relRefSet) {  // the reference: which origin delta (if any) explains it, diagnostic only
        f.relRefSet = true;
        f.relRefView = t;
        for (int i = 0; i < 3; ++i) f.relRef[i] = d[i];
        g_st.relRef++;
        const double tolO = tol + 1e-6 * (Norm3(o) + Norm3(st.o));
        int k = 3;
        const double ks[3] = {0, 1, -1};
        for (int j = 0; j < 3 && k == 3; ++j) {
          double e[3];
          for (int i = 0; i < 3; ++i) e[i] = d[i] - ks[j] * (st.o[i] - o[i]);
          if (Norm3(e) <= tolO) k = j;
        }
        g_st.rebase[k]++;
      } else {
        ++f.relCmp;
        double e[3];
        for (int i = 0; i < 3; ++i) e[i] = d[i] - f.relRef[i];
        vf.relOk = Norm3(e) <= tol;
      }
    }
    if (f.relRefView != t) (vf.relOk ? g_st.relOk : g_st.relBad)++;
    if (!vf.relOk) f.relFail = true;
  } else {
    g_st.relNoStore++;
  }
  // This frame's entry (the sent matrix is set when the upload is patched).
  PrevStore& c = g_cur[t];
  c.valid = true;
  c.tag = g_frame + 1;
  c.vp = vp;
  c.sent = vp;
  c.patched = false;
  for (int i = 0; i < 3; ++i) c.C[i] = vf.C[i], c.o[i] = o[i];
  if (g_prevLogLeft.load(std::memory_order_relaxed) > 0) {
    TracePrev(t, s, st, have, vf, d, centreOk, xfRes);
    g_prevTraced = true;
  }
}
