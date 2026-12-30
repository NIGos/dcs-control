// Learning from a read-back frame, the frame's end, the commit
// Part of symbology.h, included there in its place (inside its namespace); not a header of its own.

// The search's end: what the helmet's runs taught with the overlay among them is dropped, and scanned again without it.
// The views keep Best's size and window meanwhile (g_helmetViews, a rebuild of the shared set otherwise): VeilRecheck.
void VeilFinish() {
  SceneVeil& s = g_veil;
  s.search = s.over = false;
  s.nPick[0] = s.nPick[1] = 0;
  s.partFrom = 0;
  const bool all = s.done == 3 && !s.out;
  s.notBefore = s.found || !all ? 0 : g_frameN + g_veilPause;
  if (s.found) {
    if (g_testVeil & 1) g_helmetViews.store(0);
    s.recheck = g_helmetViews.load();
    s.recheckFrom = g_frameN;
    for (Learn& l : g_l) {
      ForgetHelmet(l);
      l.hold = Hold{};
      l.extra = 0, l.emptyScans = 0;
      l.scanReq = true;
    }
    ++g_learnEpoch;  // (the frames in flight still hold it)
  }
  if (g_veilSearches.load() < 32)
    Log("symbology: a helmet indicator tints the view: %d element(s) left in the image, %d asked in %llu frames (GitHub #79)",
        s.found, s.asked, static_cast<unsigned long long>(g_frameN - s.since));
}
// Views that held the overlay and have shown no symbols for g_veilPause frames: no helmet display there.
void VeilRecheck() {
  if (!g_veil.recheck || g_frameN - g_veil.recheckFrom <= g_veilPause) return;
  g_helmetViews.fetch_and(~g_veil.recheck);
  g_veil.recheck = 0;
}
// The frame's end, before older frames are read: what was asked and not drawn (or not read back) is asked again later,
// and the searched view's next elements are chosen.
void VeilNext(bool pushed) {
  SceneVeil& s = g_veil;
  if (!s.search) return;
  const int v = static_cast<int>(g_frameN & 1);
  for (int i = 0; i < s.nPick[v]; ++i) {
    bool drawn = false;
    for (int k = 0; k < s.nSlot; ++k) drawn = drawn || s.slotKey[k] == s.pick[v][i];
    if (!drawn || !pushed) s.Unask(s.pick[v][i]);
  }
  s.nPick[v] = 0;
  if (g_fv[v].seen) s.Pick(v);
}
// The slots of a read-back frame (before its boxes are learnt). What its helmet runs say of an overlay: views (bits 0 / 1
// by eye) whose helmet runs may teach a helmet display, and whether there is surely no overlay in the frame.
struct VeilSays {
  unsigned eyes = 0;
  bool clean = false;
};
VeilSays ProcessVeil(const RingMeta& m, const uint32_t* w) {
  SceneVeil& s = g_veil;
  VeilSays o;
  if (m.veilSearch) {
    if (!s.search || m.frame <= s.since) return o;
    for (int i = 0; i < m.veilN; ++i) {
      --s.out;
      if (VeilTinted(w[i * kVeilU], w[i * kVeilU + 1], kVeilOne, kVeilOneCols)) s.Add(m.veilKey[i], g_frameN);
    }
    s.over = s.over || s.found;  // (another one is found by the next probe)
    return o;
  }
  for (int i = 2; i < m.veilN; ++i) {
    const int k = s.Find(m.veilKey[i]);
    if (k < 0) continue;
    if (w[i * kVeilU]) s.e[k].miss = 0;
    else if (w[i * kVeilU + 2] && ++s.e[k].miss >= kVeilMiss) s.Drop(k), g_veilWrong++;
  }
  bool part = false, wide = false;
  unsigned few = m.veilNone;
  for (int v = 0; v < 2; ++v) {
    if (!(m.veilRan >> v & 1)) continue;
    if (w[v * kVeilU] < kVeilFew) few |= 1u << v;
    else part = true;
    wide = wide || VeilTinted(w[v * kVeilU], w[v * kVeilU + 1], (g_testVeil & 16) ? 256 : kVeilRuns, (g_testVeil & 16) ? 24 : kVeilRunCols);
  }
  if (part && !s.partFrom) s.partFrom = m.frame;
  if (!part && m.veilRan) s.partFrom = 0;
  if (wide && !s.search && m.frame >= s.notBefore) {
    s.Start(g_frameN);
    g_veilSearches++;
    return o;
  }
  // (a dark panel of a real helmet display: taken as one after half a pause of the same; an overlay on its way down is
  // wide by then)
  if (!part) o.eyes = few, o.clean = few != 0;
  else if (!wide && m.frame - s.partFrom > g_veilPause / 2) o.eyes = 3;
  else if (wide && !s.search) o.eyes = 3;  // (searched: none of its elements is an overlay)
  return o;
}
// ---- Learning from a read-back frame ----
void ProcessStats(const RingMeta& m, const uint32_t* w) {
  g_readbacks++;
  if (m.epoch != g_learnEpoch) {  // R115: rendered before the last reset (a mission event): no learning, no vote
    g_staleReadbacks++;
    return;
  }
  const VeilSays veil = ProcessVeil(m, w + kStatVeil);
  bool seen[kViews] = {}, win[kViews] = {}, same[kViews] = {};
  int verdict[kViews] = {};
  for (int v = 0; v < kViews; ++v) {
    seen[v] = m.seen[v];
    const StatMeta& sm = m.sm[v];
    win[v] = m.armed[v] && sm.win;
    same[v] = g_voteWinOk && g_voteWin[v][0] == sm.wx && g_voteWin[v][1] == sm.wy && g_voteWin[v][2] == sm.ww &&
              g_voteWin[v][3] == sm.wh;
    g_voteWin[v][0] = sm.wx, g_voteWin[v][1] = sm.wy, g_voteWin[v][2] = sm.ww, g_voteWin[v][3] = sm.wh;
    if (!m.armed[v]) continue;
    Learn& L = g_l[v];
    if (sm.W != L.bw || sm.H != L.bh) {  // another box since: the pixels mean something else
      win[v] = false;
      continue;
    }
    LearnCount n;
    if (sm.diag) {
      const auto* d = w + v * kStatU + 28;
      Log("helmet sample frame=%llu view=%d flags=%u cut=%u class1=%u outside1=%u class2=%u outside2=%u strip=%u",
          static_cast<unsigned long long>(sm.frame), v, sm.diag, unsigned(sm.clip), d[0], d[1], d[2], d[3], sm.strip);
    }
    if (g_veil.search && !m.veilSearch && !(g_testVeil & 8)) {  // (the overlay is in this frame's helmet boxes: nothing of it is learnt)
      win[v] = false;
      continue;
    }
    verdict[v] = LearnStats(L, sm, w + v * kStatU, n);
    // A type-2 record can be empty, even with no visible helmet display.
    // Wait for changed texels in the ordinary scan/accumulation readback.
    // GitHub #79: and for a frame whose runs are known to hold no scene overlay (Best's size is made for this view).
    if (n.hel) g_veil.recheck &= ~(1u << v);
    if (n.hel && !(g_helmetViews.load() & (1u << v)) && ((veil.eyes >> (v & 1) & 1) || g_testNoVeil || (g_testVeil & 1))) g_helmetViews.fetch_or(1u << v);
    g_learnCol += n.col, g_learnHel += n.hel, g_edges += n.edges;
  }
  g_voteWinOk = true;
  // GitHub #79: no vote while an overlay is looked for; one against, only for good when no overlay can be its cause.
  const int vote = (g_veil.search || m.veilSearch) && !(g_testVeil & 8) ? 0 : AlphaFrameVote(seen, win, verdict, same);
  g_alphaVotes[vote + 1]++;
  AlphaVote(g_alphaHold, vote, g_testNoVeil || (g_testVeil & 8) || !m.veilHel || veil.clean);
}

// The frame end (cockpit_mask.h Commit, every frame, committed or not): the statistics to the ring, older ones read.
void FrameEnd(bool committed) {
  LARGE_INTEGER t0{};
  const bool costOn = qvcost::On();  // [Log] CostTiming: CPU time of the frame end (cost line only)
  if (costOn) QueryPerformanceCounter(&t0);
  ID3D11DeviceContext* c = g_s.ctx;
  ckipd::ocpu::g_symViews = 0;
  g_lateView = -1;
  g_watch = -1;
  // #64 R2 #1: the statistics copy and read-back only for a frame that ran a symbology draw (a view armed for a scan
  // in an aircraft without HUD or helmet records reports nothing: no copy, no clear, no poll entry).
  bool any = false;
  for (const FrameView& f : g_fv) any = any || (f.armed && f.runs > 0);
  any = any || g_veil.nSlot > (g_veil.search ? 0 : 2);  // (a known overlay asked again)
  bool kept = false;  // this frame's statistics will be read
  if (c && g_b.ok && any) {
    RingMeta& m = g_ring[g_ringCur];
    if (!m.pending) {
      const uint8_t* cat = m.cat;  // (written by TsBegin this frame)
      uint8_t keep[kTsOps];
      memcpy(keep, cat, sizeof(keep));
      m = RingMeta{};
      memcpy(m.cat, keep, sizeof(keep));
      m.pending = true;
      m.timed = g_ringOpen;
      m.ops = g_tsOps;
      m.frame = g_frameN;
      m.epoch = g_learnEpoch;
      kept = true;
      m.veilSearch = g_veil.search;
      m.veilN = g_veil.nSlot;
      memcpy(m.veilKey, g_veil.slotKey, sizeof(m.veilKey));
      for (int v = 0; v < kViews; ++v) {
        const FrameView& f = g_fv[v];
        m.veilHel = m.veilHel || (f.hel && AccRun(f, 2));
        if (v < 2 && f.ran) m.veilRan |= 1u << v;
        if (v < 2 && f.armed && !f.tgtBad && !f.learnOnly && !f.hel) m.veilNone |= 1u << v;
      }
      for (int v = 0; v < kViews; ++v) {
        const FrameView& f = g_fv[v];
        StatMeta& s = m.sm[v];
        m.armed[v] = f.armed && !f.tgtBad && !f.learnOnly;
        m.seen[v] = f.seen;
        s.win = f.win, s.scan = f.scan, s.hudOnly = f.hudOnly;
        s.diag = f.sample ? g_frameFlags : 0;
        s.strip = (g_frameN / 4) % 16;
        s.clip = f.clip;  // #64
        s.angOk = f.pose.ok;
        s.yaw = f.pose.ok ? ViewYaw(f.pose.q) : 0;  // (the GPU's pose, WriteConstants)
        s.pose = f.pose;
        memcpy(s.q, f.pose.q, sizeof(s.q));
        s.W = g_l[v].bw, s.H = g_l[v].bh;
        s.frame = g_frameN;
        s.wx = f.win ? f.wx : 0, s.wy = f.win ? f.wy : 0, s.ww = f.win ? f.ww : 0, s.wh = f.win ? f.wh : 0;
        s.obsWinL = f.obsWinL, s.obsViewL = f.obsViewL, s.obsWinR = f.obsWinR, s.obsViewR = f.obsViewR;  // R101
        // The orientation the frame was rendered with: the submitted one (the commit's) when it was read
        if (committed && g_posed && static_cast<uint32_t>(v) < g_posedN && g_lastPose[v].ok && f.seen) {  // R115: < n
          memcpy(s.q, g_lastPose[v].q, sizeof(s.q));
          if (!s.angOk) s.pose = g_lastPose[v];
          else memcpy(s.pose.q, g_lastPose[v].q, sizeof(s.q));
        }
      }
      c->CopyResource(g_b.stage[g_ringCur], g_b.stat);
      if (g_ringOpen) c->End(g_b.dj[g_ringCur]);
      g_ringCur = (g_ringCur + 1) % kRing;
    } else {
      g_ringFull++;
      if (g_ringOpen) c->End(g_b.dj[g_ringCur]);  // (closed; its stamps are lost)
    }
    const UINT zero[4] = {};
    c->ClearUnorderedAccessViewUint(g_b.statUav, zero);
  }
  g_ringOpen = false;
  g_tsOps = 0;
  g_posed = false;
  g_posedN = 0;
  VeilNext(kept);
  const bool pushed = c && g_b.ok && any;
  // Older frames, oldest first, never waiting: their statistics (learning) and timing. R97: the first one not ready
  // ends the poll (the later ones were submitted after it).
  if (c && g_b.ok)
    for (int k = 0; k < kRing; ++k) {
      const int i = (g_ringCur + k) % kRing;  // the oldest entry first; this frame's own is not polled
      RingMeta& m = g_ring[i];
      if (!m.pending || (pushed && i == (g_ringCur + kRing - 1) % kRing)) continue;
      D3D11_MAPPED_SUBRESOURCE mp{};
      const UINT mapFlags = g_waitReadbacks.load(std::memory_order_relaxed) ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT;
      if (c->Map(g_b.stage[i], 0, D3D11_MAP_READ, mapFlags, &mp) != S_OK) break;
      uint32_t w[kStatAll];
      memcpy(w, mp.pData, sizeof(w));
      c->Unmap(g_b.stage[i], 0);
      double us[kGCats] = {};
      bool timed = false;
      if (m.timed) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
        if (c->GetData(g_b.dj[i], &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && !dj.Disjoint && dj.Frequency) {
          timed = true;
          for (int k2 = 0; k2 < m.ops && timed; ++k2) {
            UINT64 a = 0, b = 0;
            if (c->GetData(g_b.ts[i][k2][0], &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
                c->GetData(g_b.ts[i][k2][1], &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
              timed = false;
            else
              us[m.cat[k2] < kGCats ? m.cat[k2] : 0] += (b >= a ? b - a : 0) * 1e6 / static_cast<double>(dj.Frequency);
          }
        }
      }
      if (timed) {
        std::lock_guard<std::mutex> lock(g_statMu);
        double tot = 0;
        for (int k2 = 0; k2 < kGCats; ++k2) g_gpuCat[k2] += us[k2], tot += us[k2];
        g_gpuUsMax = std::max(g_gpuUsMax, tot);
        ++g_gpuN;
      }
      ProcessStats(m, w);
      m.pending = false;
    }
  if (g_veil.search && (g_veil.over || (g_veil.done == 3 && !g_veil.out) || g_frameN - g_veil.since > kVeilSearchMax)) VeilFinish();
  VeilRecheck();
  LARGE_INTEGER t1{};
  if (costOn) QueryPerformanceCounter(&t1);
  // The colour pass's binding of our slots around the draw (color_pass.h, this frame) belongs to the tone stage.
  const int64_t bind = cpass::g_symBindQpc;
  cpass::g_symBindQpc = 0;
  if (costOn && (any || g_frameWork)) {
    g_frameCpu[kCEnd] += (t1.QuadPart - t0.QuadPart) * QpcToUs();
    g_frameCpu[kCTone] += bind * QpcToUs();
    std::lock_guard<std::mutex> lock(g_statMu);
    double tot = 0;
    for (int k = 0; k < kCCats; ++k) g_cpuCat[k] += g_frameCpu[k], tot += g_frameCpu[k];
    g_cpuUsMax = std::max(g_cpuUsMax, tot);
    ++g_cpuN;
  }
  for (double& x : g_frameCpu) x = 0;
  g_frameWork = false;
  for (FrameView& f : g_fv) f = FrameView{};
}

// A consistent copy of the pupil shift layer's block (its seqlock); false: none, or being written.
bool PupilCopy(dcsvr_pupil_fov::Block& out) {
  const dcsvr_pupil_fov::Block* b = g_pupil.load(std::memory_order_acquire);
  if (!b) return false;
  auto& seq = *reinterpret_cast<const std::atomic<uint64_t>*>(&b->seq);
  for (int i = 0; i < 3; ++i) {
    const uint64_t s0 = seq.load(std::memory_order_acquire);
    if (s0 == 0 || (s0 & 1)) continue;
    memcpy(&out, b, sizeof(out));
    std::atomic_thread_fence(std::memory_order_acquire);
    if (seq.load(std::memory_order_relaxed) == s0) return true;
  }
  return false;
}

// Frame generation cleans the two eyes of a Quad Views layer together: a view that loses or gains its symbols between two
// frames leaves both eyes of that pair uncleaned (the HUD leaving the left focus view doubled the A-10C II's helmet
// symbols in the right one, flight 2026-12-20). So a view with nothing to take out beside one that has symbols is
// published too, as a small window cleared to 0. Never where symbols may still be in the image (overflow, a tone map that
// did not evaluate them, a target not usable, a HUD not learnt yet). Before the fence's signal (cockpit_mask.h Commit).
constexpr uint32_t kEmptySide = 8;
std::atomic<uint64_t> g_viewsEmpty{0};
void PadSiblings(int slot) {
  if (!g_sview.load() || !g_r.haveSym || !g_b.ok || slot < 0 || !g_s.ctx1 || !g_r.suav[slot] || !g_r.scuav[slot] ||
      g_symHelmetOnly.load(std::memory_order_relaxed))  // (the helmet alone does not leave its view)
    return;
  const Pack pk = FramePack();
  for (int v = 0; v < kViews; ++v) {
    FrameView& fv = g_fv[v];
    const FrameView& other = g_fv[v ^ 1];
    const Learn& L = g_l[v];
    if (!fv.seen || fv.written || fv.accInit || fv.overflow || fv.tgtBad || fv.lateBad || fv.learnOnly || fv.preDlss ||
        fv.dlssFirst || (fv.win && fv.runs) || !L.HasBox() || !L.col.ok || L.bw < kEmptySide || L.bh < kEmptySide ||
        !(other.seen && other.written && other.win))
      continue;
    const D3D11_RECT at{LONG(pk.x[v]), LONG(pk.y[v]), LONG(pk.x[v] + kEmptySide), LONG(pk.y[v] + kEmptySide)};
    const float zero[4] = {};
    g_s.ctx1->ClearView(g_r.suav[slot], zero, &at, 1);
    g_s.ctx1->ClearView(g_r.scuav[slot], zero, &at, 1);
    fv.empty = true;
    g_viewsEmpty++;
  }
}

// The commit (cockpit_mask.h Commit, before the depth and mask headers): the slot of this frame. True when written.
bool Commit(const Frame& f, uint64_t seq, int64_t displayTime, bool paired, const XrFrameInfo* xr) {
  if (!f.sym || !g_sview.load()) return false;
  CpuScope cpu(kCCommit);
  csy::EmissionSlot& s = g_shdr.slot[f.slot];
  s = csy::EmissionSlot{};
  const Pack pk = FramePack();
  // The FOVs: DCS's submitted (the image's); for composition the pupil shift layer's originals when it has them.
  const bool poses = paired && xr && xr->poses && xr->viewCount > 0;
  const uint32_t nv = poses ? std::min<uint32_t>(xr->viewCount, 4) : 0;
  float pubFov[4][4] = {};
  bool pupil = false;
  if (nv) {
    for (uint32_t v = 0; v < nv; ++v) memcpy(pubFov[v], xr->fov[v], sizeof(pubFov[v]));
    static dcsvr_pupil_fov::Block pb;  // (4.7 KB: not on the stack of DCS's render thread)
    float orig[4][4];
    if (displayTime && PupilCopy(pb) && PupilOriginal(pb, displayTime, xr->fov, nv, orig)) {
      memcpy(pubFov, orig, sizeof(float) * 4 * nv);
      pupil = true;
      g_pupilFrames++;
    }
    for (uint32_t v = 0; v < nv; ++v) g_lastPose[v] = PoseOf(xr->q[v], xr->fov[v]);  // the image's pose and FOV
    g_posed = true;
    g_posedN = nv;
  }
  float pubTan[4][4] = {};
  for (uint32_t v = 0; v < nv; ++v)
    for (int k = 0; k < 4; ++k) pubTan[v][k] = static_cast<float>(std::tan(static_cast<double>(pubFov[v][k])));
  bool partial = false, late = false;
  for (int v = 0; v < kViews; ++v) {
    const FrameView& fv = g_fv[v];
    if (!fv.seen || (fv.lateOnly && !fv.runs)) continue;  // (no overlay of ours in the view: no record, as before)
    const Learn& L = g_l[v];
    csy::EmissionView& m = s.view[v];
    if (fv.late) g_lateViews++, g_lateOf[v]++, late = true;
    m.flags = csy::view_flags::valid | (fv.untouched ? csy::view_flags::untouched_hdr : 0u) |
              (fv.preDlss ? csy::view_flags::pre_dlss_hud : 0u) | (fv.overflow ? csy::view_flags::overflow : 0u);
    m.x = pk.x[v], m.y = pk.y[v], m.capW = m.capH = pk.cap[v];
    m.outW = L.HasBox() ? L.bw : 0, m.outH = L.HasBox() ? L.bh : 0;
    // (Four views after a frame of two: this frame's eyes lie in the focus views' windows; published again from the next.)
    if (fv.written && fv.win && static_cast<uint32_t>(v) < nv && !(g_two && nv > 2)) {
      m.flags |= csy::view_flags::present | (fv.toned ? csy::view_flags::own_tonemap : 0u);
      m.winX = fv.wx, m.winY = fv.wy, m.winW = fv.ww, m.winH = fv.wh;
      g_viewsPresent++;
      if (fv.accInit && !fv.toned) {  // a late helmet's E only: the HUD's was due and the tone map did not evaluate it
        partial = true;
        g_noTone++;
      }
      (L.alpha > 0 ? g_alphaValid : g_alphaInvalid)++;
    } else if (fv.empty && static_cast<uint32_t>(v) < nv && !(g_two && nv > 2)) {
      m.flags |= csy::view_flags::present;
      m.winX = m.winY = 0, m.winW = m.winH = kEmptySide;
    } else if (fv.written && fv.win) {
      partial = true;  // R115: E written but no submitted pose for the view: no fovTan, so not present
      g_noPoseViews++;
    } else if (fv.win && fv.accInit) {
      partial = true;  // E was due and the tone map did not evaluate it
      g_noTone++;
    }
    if (static_cast<uint32_t>(v) < nv) memcpy(m.fovTan, pubTan[v], sizeof(m.fovTan));
    s.viewMask |= 1u << v;
  }
  // The focus layout always (Dev's 0049 skips a slot without one): this frame's, else the last one again.
  if ((nv == 4 && MakeLayout(pubTan, s.focus)) || (nv == 2 && MakeLayout2(pubTan, s.focus))) {
    s.focus.fovSource = pupil ? csy::fov_source_pupil_original : csy::fov_source_dcs_submitted;
    g_lastFocus = s.focus;
  } else if (g_lastFocus.flags & csy::layout_flags::layout_valid) {
    s.focus = g_lastFocus;
    g_focusRepeats++;
  }
  s.seq = seq;
  s.engineFrame = f.engineFrame;
  s.displayTime = paired ? displayTime : 0;
  s.flags = csy::slot_flags::valid | (paired && displayTime ? csy::slot_flags::display_time : 0u) |
            (paired ? 0u : csy::slot_flags::late_commit) | (partial ? csy::slot_flags::partial : 0u);
  g_shdr.newestSeq = seq;
  g_shdr.newestSlot = static_cast<uint32_t>(f.slot);
  g_shdr.fovSource = pupil ? csy::fov_source_pupil_original : csy::fov_source_dcs_submitted;
  // The coverage alpha's validity (header; R97: complete still read-backs only, latched off for the generation).
  if (g_shdr.generation != g_alphaGen) {
    g_alphaGen = g_shdr.generation;
    AlphaReset(g_alphaHold);
  }
  // #64: class_collimated as SymbologyHelmetOnly says (a change of the key within a generation)
  if (g_symHelmetOnly.load(std::memory_order_relaxed))
    g_shdr.emissionFlags &= ~csy::emission_flags::class_collimated;
  else
    g_shdr.emissionFlags |= csy::emission_flags::class_collimated;
  if (g_symAlpha.load(std::memory_order_relaxed) && g_alphaHold.on && !late)  // (a late helmet's E.a is no coverage)
    g_shdr.emissionFlags |= csy::emission_flags::alpha_valid;
  else
    g_shdr.emissionFlags &= ~csy::emission_flags::alpha_valid;
  if (g_qvOk.load(std::memory_order_acquire)) {
    std::lock_guard<std::mutex> lock(g_qvMu);
    g_shdr.qv = g_qv;
    g_shdr.flags |= csy::header_flags::qv_settings;
  } else {  // no file of Quad Views' read: the reader applies its defaults (0.2 / 0)
    g_shdr.qv = csy::QvSettings{};
    g_shdr.flags &= ~csy::header_flags::qv_settings;
  }
  PublishSymHeader();
  if (paired && displayTime) g_lastDt = displayTime;
  g_commits++;
  g_lastCommitMs = GetTickCount64();
  return true;
}
