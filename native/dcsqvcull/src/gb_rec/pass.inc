// The pass: run, verified run, taking the job, the wrapper of DCS's execution
// Part of gb_rec.h, included there in its place (inside its namespace); not a header of its own.

void __fastcall SwapOrigRaw(void* pass, void* ctx) {
  void** vec = g_swap.vec;
  void* b0 = vec[0];
  void* e0 = vec[1];
  bool swapped = false;
  __try {
    vec[0] = g_swap.list;
    vec[1] = g_swap.list + g_swap.count;
    swapped = true;
    g_swap.orig(pass, ctx);
  } __finally {
    if (swapped) {
      vec[0] = b0;
      vec[1] = e0;
    }
  }
}

// [front, the vector's items] for a pass drawn stock (the front still learns).
bool StockListRaw(Slot& sl, void** vec, size_t* count) {
  auto** b = static_cast<void**>(vec[0]);
  auto** e = static_cast<void**>(vec[1]);
  if (!b || e <= b || static_cast<size_t>(e - b) > kMaxItems) return false;
  const size_t n = static_cast<size_t>(e - b);
  sl.stockList[0] = &sl.front;
  memcpy(sl.stockList + 1, b, n * sizeof(void*));
  *count = n + 1;
  return true;
}
bool StockListGuarded(Slot& sl, void** vec, size_t* count) {
  __try {
    return StockListRaw(sl, vec, count);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void RunPass(PassCtx& pc, void* pass, void* ctx, gbpass::ExecFn orig, void** vec) {
  Slot& sl = g_slot[pc.slot];
  if (t_own2) {
    const void* key = g_ownKey.load(std::memory_order_acquire);
    if (pc.state == kPsArmed && key && pc.job->ownGroup == ownattach::ForRootCached(key)) {
      g_own2Live++;  // the job's list brackets the ownship's runs (none here: nothing to switch)
      g_own2Items += pc.job->ownItems;
      g_own2Runs += pc.job->ownRuns;
      g_own2RecItems += pc.job->ownRecItems;
      t_own2 = false;
    } else {
      if (!key) g_own2NoKey++;
      // Stage 1's vector (the switch entries around the ownship's runs): a ready job dropped only for its key.
      Own2Fallback(vec, pc.state == kPsArmed ? kOwnFbKey : kOwnFbStock);
      if (pc.state == kPsArmed) {  // the job is not used: DCS's loop over that vector
        pc.state = kPsStock;
        pc.reason = kPOwnship;
        g_pass = nullptr;
        PrevWrap(pass, ctx, orig);
        return;
      }
      // A stock run (verify's first run, a learning pass): the stock list below is built from that vector, so the
      // front entry still runs (verify's capture) and the ownship is drawn as in the recorded run.
    }
  }
  g_pass = &pc;
  size_t count = 0;
  if (pc.state == kPsArmed) {
    g_swap = {orig, vec, pc.job->swapList, pc.job->swapCount};
    PrevWrap(pass, ctx, &SwapOrigRaw);
  } else if (sl.stockList && StockListGuarded(sl, vec, &count)) {
    g_swap = {orig, vec, sl.stockList, count};
    PrevWrap(pass, ctx, &SwapOrigRaw);
  } else {
    PrevWrap(pass, ctx, orig);
  }
  g_pass = nullptr;
  if (pc.state == kPsArmed) {  // the front entry did not run: DCS drew nothing of ours
    pc.state = kPsStock;
    pc.reason = kPNoEntry;
  }
  if (pc.state == kPsLive) {
    bool any = false;
    for (uint32_t k = 0; k < pc.job->segCount; ++k) any |= pc.segDone[k] != 0;
    if (any) {
      const int64_t t0 = defrec::Qpc();
      if (!RestoreGuarded(*pc.job, pc.segDone)) {
        g_faults++;
        Disable("access violation restoring the materials' and FX variables' end state");
      }
      sl.st.restoreNs += NsSince(t0);
    }
  }
}

// Stock run, then recorded run (or stock again until kAaPasses consecutive
// stock vs stock compares are equal), same frame, from the same target
// contents; every target compared bit for bit. A stock vs stock difference
// (a view or load transition) is logged and retried, never latched.
// R129: between the stock and the recorded run, a stock control run from the
// same init (not with the ownship mask, which takes that place); a texel where
// the two stock runs differ (in any target) is DCS's own same-frame variation
// and a recorded difference there does not count. The rest is unexplained;
// kLatchRun consecutive compares of one execution with unexplained texels
// latch the recorder off (never with GBufferRecVerifyNoLatch=1). R127's
// germany gate: execution #0 differed stock vs stock as much as stock vs
// recorded (RT5, the motion vectors), and one unexplained single-pixel compare
// latched the shipped recorder off in an unpaused scene.
constexpr uint64_t kAaPasses = 3;
constexpr uint64_t kLatchRun = 3;
// R129: one compare's unexplained texels into the execution's run of consecutive unexplained compares; true when
// the run reaches kLatchRun (the caller latches unless GBufferRecVerifyNoLatch). A compare without any resets it.
inline bool VerifyLatchStep(uint64_t& run, int64_t unexplained) {
  run = unexplained > 0 ? run + 1 : 0;
  return run >= kLatchRun;
}
const char* g_verifyWhy = nullptr;  // why the last capture failed
std::atomic<bool> g_verifyNoLatch{false};  // [Suite] GBufferRecVerifyNoLatch (test only): log differences, stay on
// R133 ([Suite] GBufferRecVerifyDump=N, GBufferRecVerifyDumpAll, test only): the runs of the first N stock vs recorded
// compares with unexplained texels (DumpAll=1: with any difference) as raw files (gbverify::DumpCompare) under
// <log folder>\gbverify_dump\<date-time>_<sequence>_<execution>\, cropped to the differing box plus 16 texels. The
// worker sets the folder and a new N (re)arms the count. Verify mode only; the render thread writes the files (a
// few MB per compare, at most N compares).
std::atomic<int> g_verifyDumpLeft{0};
std::atomic<bool> g_verifyDumpAll{false};
std::wstring g_verifyDumpDir;  // ends with a backslash; written by the worker before arming, read on the render thread
std::mutex g_verifyDumpMutex;
uint32_t g_verifyDumpSeq = 0;
void ArmVerifyDump(int n, bool all, const std::wstring& logDir) {
  static int last = 0;
  g_verifyDumpAll = all;
  if (n == last) return;
  last = n;
  {
    std::lock_guard<std::mutex> lock(g_verifyDumpMutex);
    g_verifyDumpDir = logDir.empty() ? std::wstring() : logDir + L"gbverify_dump\\";
  }
  g_verifyDumpLeft = (std::max)(0, (std::min)(n, 64));
}
bool VerifyDump(const char* name, int64_t total, int64_t counted, const std::string& per, const std::string& cls,
                bool control) {
  if (g_verifyDumpLeft.load(std::memory_order_relaxed) <= 0) return false;
  if (total <= 0 || (counted <= 0 && !g_verifyDumpAll.load(std::memory_order_relaxed))) return false;
  std::wstring base;
  {
    std::lock_guard<std::mutex> lock(g_verifyDumpMutex);
    base = g_verifyDumpDir;
  }
  if (base.empty()) return false;
  g_verifyDumpLeft--;
  SYSTEMTIME t;
  GetLocalTime(&t);
  wchar_t sub[96];
  std::wstring exec;
  for (const char* q = name; *q; ++q) exec += (*q == '#' || *q == ' ' || *q == ':') ? L'_' : static_cast<wchar_t>(*q);
  swprintf(sub, 96, L"%04u%02u%02u_%02u%02u%02u_%03u_%03u_", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
           t.wMilliseconds, ++g_verifyDumpSeq);
  const std::wstring dir = base + sub + exec + L"\\";
  char head[1024];
  snprintf(head, sizeof(head),
           "gbuffer recorder verify dump (R133)\nexecution %s\ndiffering %lld, unexplained %lld\ntargets %s\nclass %s\n"
           "box %d,%d..%d,%d (crop: plus 16 texels)\nruns: A = first stock run, C1 = stock control before the recorded "
           "run, B = recorded run, C2 = stock control after it\n",
           name, static_cast<long long>(total), static_cast<long long>(counted), per.c_str(),
           cls.empty() ? "-" : cls.c_str() + 2, gbverify::g_badBox[0], gbverify::g_badBox[1], gbverify::g_badBox[2],
           gbverify::g_badBox[3]);
  const int box[4] = {gbverify::g_badBox[0] - 16, gbverify::g_badBox[1] - 16, gbverify::g_badBox[2] + 16,
                      gbverify::g_badBox[3] + 16};
  const int files = gbverify::DumpCompare(dir, head, box, control);
  std::string d8;
  for (wchar_t c : dir) d8 += c < 128 ? static_cast<char>(c) : '?';
  Log("gbuffer recorder verify: dump %s: %d files in %s", files > 0 ? "written" : "FAILED", files, d8.c_str());
  return files > 0;
}
void VerifyPass(PassCtx& pc, void* pass, void* ctx, gbpass::ExecFn orig, void** vec) {
  Stat& st = g_slot[pc.slot].st;
  const bool aa = st.aaClean.load() < kAaPasses;
  const bool own2 = t_own2;  // stage 2: every run decides the ownship alike (a stock run consumes the request)
  PassCtx a;
  a.slot = pc.slot;
  a.state = kPsStockRun;
  a.verify = 1;
  RunPass(a, pass, ctx, orig, vec);
  if (!a.captured) {
    st.verifySkipped++;
    if (a.captureWhy) {
      st.verifyErrors++;
      g_verifyWhy = a.captureWhy;
    }
    gbverify::ReleaseViews();
    // The recorded lists were not used: this execution was drawn stock.
    pc.state = kPsStock;
    pc.reason = kPVerifyCapture;
    return;
  }
  gbverify::CopyAll(true, true);    // A
  gbverify::CopyAll(false, false);  // init back into the targets
  // Stage 2 (CockpitTrueIpdOwnship=2): the ownship mask. A third run, stock with the ownship's camera 10 km aside
  // (out of the view), from the same init: a texel that differs from A there is one the ownship covers or shades
  // (an ownship texel). The compare below then counts the stock-vs-recorded differences inside and outside it; only
  // those outside (non-ownship texels, and every MSAA sample: no mask there) latch the recorder off.
  bool masked = false;
  if (own2 && !aa && g_ownAwayFn) {
    PassCtx m;
    m.slot = pc.slot;
    m.state = kPsStockRun;
    m.probesLeft = 0;
    t_own2 = true;
    g_ownAwayFn(true);
    RunPass(m, pass, ctx, orig, vec);
    g_ownAwayFn(false);
    masked = gbverify::CopyAllMask();
    gbverify::CopyAll(false, false);  // init back again
    masked = masked && gbverify::BuildMask();
    g_ownMaskRuns++;
    if (!masked) g_ownMaskFailed++;
  }
  // R129: the same-frame stock control (stock vs recorded compares without the ownship mask). Its mask: the pixels
  // where it differs from A. Unusable (no mask, every difference counts as before) with MSAA targets or when the
  // control run did not draw into the same views.
  // R133: the mask is built after the recorded run and the second control (below), so that no readback stall sits
  // between the runs (R131: B always ran last and after BuildMask's wait for the GPU).
  bool control = false;
  if (!aa && !own2) {
    PassCtx c;
    c.slot = pc.slot;
    c.state = kPsStockRun;
    c.verify = 2;
    c.probesLeft = 0;
    RunPass(c, pass, ctx, orig, vec);
    control = c.sameViews && gbverify::CopyAllMask();
    gbverify::CopyAll(false, false);  // init back again
  }
  PassCtx b;
  if (aa) {
    b.slot = pc.slot;
    b.state = kPsStockRun;
  } else {
    b = pc;
  }
  b.verify = 2;
  b.probesLeft = 0;
  t_own2 = own2;
  RunPass(b, pass, ctx, orig, vec);
  bool executed = false;
  if (!aa && b.state == kPsLive)
    for (uint32_t k = 0; k < b.job->segCount; ++k) executed |= b.segDone[k] != 0;
  // R133: the bracketed control. R131's burst onset: C1 equal to A, B different (RT5 only), and later B equal to C1
  // where C1 differs from A, i.e. B behaved like a stock run made later than C1. A stock run after B (C2, from the
  // same init) tells a later DCS state (B equals C2) from a recorder difference (B equals no stock run).
  bool bracket = false;
  if (b.sameViews && (aa || executed) && control) {
    if (gbverify::CopyAllTo(&gbverify::Target::b)) {  // B
      gbverify::CopyAll(false, false);                 // init back once more
      PassCtx c2;
      c2.slot = pc.slot;
      c2.state = kPsStockRun;
      c2.verify = 2;
      c2.probesLeft = 0;
      RunPass(c2, pass, ctx, orig, vec);  // the targets keep C2's output (a stock run of this execution)
      bracket = c2.sameViews && gbverify::CopyAllTo(&gbverify::Target::c2);
      gbverify::g_bracket = true;  // B is in .b now (C2 compared only when bracket)
      if (!bracket) st.verifyC2Failed++;
    }
    control = gbverify::BuildMask(bracket);
    if (control) {
      uint64_t px = 0;
      for (uint8_t v : gbverify::g_mask) px += v;
      st.verifyCtl++;
      if (px) {
        st.verifyCtlBad++;
        st.verifyCtlPixels += px;
      }
      if (bracket) st.verifyBracket++;
      masked = true;
    }
  }
  if (!b.sameViews || (!aa && !executed)) {
    st.verifySkipped++;
  } else {
    if (!gbverify::g_bracket) gbverify::CopyAll(true, false);  // B (into .init)
    int64_t bad[gbverify::kMaxTargets];
    uint64_t texels = 0;
    gbverify::g_badBox[0] = gbverify::g_badBox[1] = 1 << 30;
    gbverify::g_badBox[2] = gbverify::g_badBox[3] = -1;
    gbverify::g_maskOn = masked;
    gbverify::g_maskControl = control;
    gbverify::g_c2Valid = bracket;
    const int64_t total = gbverify::CompareGuarded(bad, &texels);
    gbverify::g_maskOn = false;
    gbverify::g_maskControl = false;
    // Non-ownship differences: all of them without a mask; with one, the staging texels outside it plus every
    // difference the mask cannot classify (MSAA samples).
    const int64_t inMask = masked ? gbverify::g_badIn : 0;
    // R133: with the stock control, a texel counts when B matches no stock run (A, C1, and C2 when bracketed); the
    // texels inside stock's own variation where B matched neither (R129: not counted) now count too.
    const int64_t counted = total < 0 ? total : control ? gbverify::g_badNoStock : total - inMask;
    if (masked && !control && total >= 0) {
      g_ownMaskIn += static_cast<uint64_t>(inMask);
      g_ownMaskOut += static_cast<uint64_t>(counted);
      g_ownMaskCompares++;
    }
    if (!aa && total > 0) {
      st.verifyAbRaw++;
      st.verifyRawTexels += static_cast<uint64_t>(total);
      if (control) {
        st.verifyInStock += static_cast<uint64_t>(inMask);
        st.verifyNeither += static_cast<uint64_t>(gbverify::g_badNeither);
        st.verifyLater += static_cast<uint64_t>(gbverify::g_badLater);
        if (gbverify::g_badLater == total) st.verifyOnset++;  // R131's onset signature: B equal to C2 alone, all of it
      }
    }
    if (total < 0) {
      st.verifyErrors++;
    } else {
      (aa ? st.verifyAa : st.verifyAb)++;
      st.verifyTexels += texels;
      if (aa) st.aaClean = total > 0 ? 0 : st.aaClean.load() + 1;
      if (total > 0) {
        std::string per;
        char buf[64];
        for (int i = 0; i < gbverify::kMaxTargets; ++i) {
          if (!gbverify::g_t[i].res) continue;
          snprintf(buf, sizeof(buf), "%s%s%d %lld", per.empty() ? "" : ", ", i == 8 ? "DS" : "RT", i == 8 ? 0 : i,
                   static_cast<long long>(bad[i]));
          per += buf;
          // R129: how large: the largest component difference (value units; "?" = format not decoded).
          if (bad[i] > 0) {
            if (gbverify::g_maxDelta[i] < 0.0)
              snprintf(buf, sizeof(buf), " (max ?)");
            else
              snprintf(buf, sizeof(buf), " (max %.3g)", gbverify::g_maxDelta[i]);
            per += buf;
          }
        }
        char name[48];
        SlotName(pc.slot, name, sizeof(name));
        std::string cls;
        if (control)
          cls = "; inside stock's own variation " + std::to_string(inMask) + " (matching neither stock run " +
                std::to_string(gbverify::g_badNeither) + (bracket ? "; equal to the later stock control C2 only " +
                std::to_string(gbverify::g_badLater) : std::string("; no second control")) + "), unexplained " +
                std::to_string(counted);
        else if (masked)
          cls = "; ownship texels " + std::to_string(inMask) + ", other " + std::to_string(counted);
        else if (!aa)
          cls = "; no stock control (MSAA, ownship stage 2 or other views): all unexplained";
        Log("gbuffer recorder verify: %s: %s differs: %lld of %llu texels/samples (%s); box %d,%d..%d,%d%s", name,
            aa ? "stock vs stock" : "stock vs recorded", static_cast<long long>(total),
            static_cast<unsigned long long>(texels), per.c_str(), gbverify::g_badBox[0], gbverify::g_badBox[1],
            gbverify::g_badBox[2], gbverify::g_badBox[3], cls.c_str());
        if (!aa && VerifyDump(name, total, counted, per, cls, control)) st.verifyDumps++;
      }
      if (counted > 0) {
        (aa ? st.verifyAaBad : st.verifyAbBad)++;
        st.verifyBadTexels += static_cast<uint64_t>(counted);
        if (aa)
          Log("gbuffer recorder verify: stock vs stock not reproducible in this frame (a transition?): retried, "
              "%llu consecutive equal compares needed before stock vs recorded",
              static_cast<unsigned long long>(kAaPasses));
      }
      if (!aa) {
        uint64_t run = st.verifyRun.load();
        const bool latch = VerifyLatchStep(run, counted);
        st.verifyRun = run;
        if (run > st.verifyRunMax.load()) st.verifyRunMax = run;
        if (latch && !g_verifyNoLatch.load(std::memory_order_relaxed))
          Disable("G-buffer differs between the stock and the recorded execution beyond stock's own variation, in "
                  "3 consecutive compares");
      }
    }
  }
  if (b.stateBad) {
    st.verifyStateBad++;
    Disable("the immediate context's state differs after ExecuteCommandList(TRUE)");
  }
  if (!aa) st.verifyExecs++;
  gbverify::g_bracket = false;
  gbverify::g_c2Valid = false;
  gbverify::ReleaseViews();
  if (aa) {
    pc.state = kPsStock;
    pc.reason = kPVerifyAa;
    return;
  }
  pc.state = b.state;
  pc.reason = b.reason;
  memcpy(pc.segDone, b.segDone, sizeof(pc.segDone));
  memcpy(pc.segWhy, b.segWhy, sizeof(pc.segWhy));
  pc.frontNs = b.frontNs;
  pc.execNs = b.execNs;
  pc.executeNs = b.executeNs;
  pc.replays = b.replays;
}

// Waits (within [Model] GBufferRecorderWaitUs) for this render entry's job of
// slot s; decides what the pass does with it. Not ready in time: the pass is
// drawn stock (counted late); the job finishes on its worker and is dropped.
void TakeJob(PassCtx& pc, void** vec) {
  Slot& sl = g_slot[pc.slot];
  Stat& st = sl.st;
  Job& j = *sl.job;
  const int64_t t0 = defrec::Qpc();
  const double budget = static_cast<double>(g_waitUs.load());
  const double k = defrec::QpcToUs();
  while (SlotBusy(pc.slot) && (defrec::Qpc() - t0) * k < budget) _mm_pause();
  const uint64_t ns = NsSince(t0);
  st.waitNs += ns;
  NoteMax(st.waitMaxNs, ns);
  if (SlotBusy(pc.slot)) {
    pc.reason = kPLate;
    sl.lateEntry = g_entryQpc;  // its timeline is read once the workers are idle
    sl.latePassQpc = t0;
    return;
  }
  DropPoolLists(pc.slot);
  if (j.phase.load(std::memory_order_acquire) != kJobBuilt || j.result != kBuildOk ||
      j.recFail.load(std::memory_order_acquire)) {
    ReleaseSegLists(j);
    pc.reason = kPFailed;
    return;
  }
  if (HeapRecycled(j)) g_recycledAtPass.fetch_add(1, std::memory_order_relaxed);  // diagnostic: expected 0
  st.jobsUsed++;
  st.buildNs += static_cast<uint64_t>(j.buildUs * 1000.0);
  st.preNs += static_cast<uint64_t>(j.preUs * 1000.0);
  st.commitNs += static_cast<uint64_t>(j.commitUs * 1000.0);
  double recSum = 0, recMax = 0;
  int64_t recDone = 0;
  for (int r = 0; r < kThreads; ++r) {
    recSum += j.recUs[r];
    recMax = (std::max)(recMax, j.recUs[r]);
    recDone = (std::max)(recDone, j.tRecDone[r]);
  }
  st.recordNs += static_cast<uint64_t>(recSum * 1000.0);
  st.recMaxNs += static_cast<uint64_t>(recMax * 1000.0);
  st.recWorkers += j.segCount ? j.recWorkers : 0;
  st.pieces += j.pieceCount;
  st.helpersQueued += j.helpers;
  NoteWork(sl, JobWorkUs(j));
  st.jobItems += j.n;
  st.helperItems += j.n - j.preItems[0];
  st.tlSamples++;
  st.early += j.startedEarly;
  st.tlPass += QpcNs(g_entryQpc, t0);
  st.tlStart += QpcNs(g_entryQpc, j.tStart);
  st.tlPre += QpcNs(g_entryQpc, j.tPreDone ? j.tPreDone : j.tBuilt);
  st.tlBuilt += QpcNs(g_entryQpc, j.tBuilt);
  st.tlRec += QpcNs(g_entryQpc, recDone ? recDone : j.tBuilt);
  st.tlDone += QpcNs(g_entryQpc, (std::max)(j.tDone, recDone));
  NoteSlack(sl, QpcNs((std::max)(j.tDone, recDone), t0) / 1e6);
  if (!SameVectorGuarded(j, vec)) {
    (j.vec != vec ? st.idOtherVec : st.idSameVec)++;
    ReleaseSegLists(j);
    pc.reason = kPIdentity;
    return;
  }
  pc.job = &j;  // its probe requests apply to this vector
  st.items += j.n;
  for (int r = 0; r < kReasons; ++r) st.itemReason[r] += j.reasons[r];
  st.misses += j.missCount;
  st.refreshes += j.refreshCount;
  st.segPlanned += j.segCount;
  if (!j.segCount || !j.pieceCount) {
    ReleaseSegLists(j);
    pc.reason = j.segCount ? kPFailed : kPNothing;
    return;
  }
  for (uint32_t q = 0; q < j.pieceCount; ++q) {
    pc.cl[q] = j.pieces[q].cl;
    j.pieces[q].cl = nullptr;
  }
  for (uint32_t q = 0; q < j.pieceCount; ++q)
    if (!pc.cl[q]) {
      for (auto*& c : pc.cl) SafeRel(c);
      pc.reason = kPFailed;
      return;
    }
  pc.state = kPsArmed;
}

bool Arm(int s);

// Slot s's job served this entry's pass (or was late for it): once its worker
// is idle, its leftovers are released, the texture table is maintained and
// the next frame's job is armed.
bool RearmIfIdle(int s) {
  Slot& sl = g_slot[s];
  if (SlotBusy(s)) return false;
  DropPoolLists(s);
  ReleaseSegLists(*sl.job);
  sl.armed = false;
  return Arm(s);
}

// Texture table and reads table upkeep from this pass's job (render thread).
void Maintain(Slot& sl) {
  if (!sl.job) return;
  const Job& j = *sl.job;
  const int64_t t0 = defrec::Qpc();
  for (uint32_t k = 0; k < j.readWantCount; ++k) ResolveReads(g_tab, j.readWants[k].shader, j.readWants[k].tech, g_entryGen);
  if (TryAcquireSRWLockExclusive(&g_texLock)) {
    MaintainTex(g_tex, g_env.tex, j, g_entryGen);
    TexEvict(g_tex, g_entryGen, kEvictAge, 512);
    ReleaseSRWLockExclusive(&g_texLock);
  } else {
    g_texDeferred++;
  }
  sl.st.maintNs += NsSince(t0);
}

bool LearnVector(Slot& sl, void** vec, void* ctx) {
  void* rg = nullptr;
  uint32_t idx = 0;
  bool ok = false;
  __try {
    ok = shadowbatch::LearnRaw(vec, ctx, &rg, &idx);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    ok = false;
  }
  if (!ok) return false;
  sl.learn.rg = rg;
  sl.learn.idx = idx;
  sl.learn.haveVec = true;
  g_gbRg = rg;
  g_sortRg.store(rg, std::memory_order_release);
  return true;
}

void WrapSlot(int s, void* pass, void* ctx, gbpass::ExecFn orig) {
  void** vec = gbpass::ItemVector(pass, ctx);
  if (!vec) {
    t_own2 = false;
    return PrevWrap(pass, ctx, orig);
  }
  Slot& sl = g_slot[s];
  LearnVector(sl, vec, ctx);
  sl.st.passes++;
  sl.lastPassQpc = defrec::Qpc();
  PassCtx pc;
  pc.slot = s;
  const bool mine = sl.job && sl.armed && sl.job->entryGen && sl.job->entryGen == g_entryGen;
  if (mine) TakeJob(pc, vec);
  pc.probesLeft = pc.job && pc.job->wantCount ? kProbesPerPass : 0;
  if (pc.job) g_probeWants += pc.job->wantCount;
  if (g_verify.load(std::memory_order_relaxed) && pc.state == kPsArmed)
    VerifyPass(pc, pass, ctx, orig, vec);
  else
    RunPass(pc, pass, ctx, orig, vec);
  // Issue #3: the pass is over; a re-record of its segments still on a worker stops before its next read.
  if (mine) sl.job->redoStop.store(1, std::memory_order_release);
  shrec::ReleasePassLists(pc.cl, kMaxPieces);  // small RT 2 (kSr2ClRelease): handed to a pool worker
  Stat& st = sl.st;
  st.frontNs += pc.frontNs;
  st.vt23 += pc.replays;
  if (pc.state == kPsLive) {
    uint32_t done = 0;
    for (uint32_t k = 0; k < pc.job->segCount; ++k) {
      st.segs++;
      st.segReason[pc.segDone[k] ? kSExecuted : pc.segWhy[k]]++;
      done += pc.segDone[k];
    }
    if (done) {
      g_workPasses.fetch_add(1, std::memory_order_relaxed);
      const Job& j = *pc.job;
      st.recorded += j.recorded;
      st.draws += j.draws;
      st.cbBytes += j.cbBytes;
      st.execNs += pc.execNs;
      st.executeNs += pc.executeNs;
    }
    if (done == pc.job->segCount)
      st.passReason[kPExecuted]++;
    else
      st.partial++;
  } else {
    st.passReason[pc.reason == kPExecuted ? kPNoEntry : pc.reason]++;
  }
  sl.passGen = g_entryGen;
  g_lastPassQpc = defrec::Qpc();
  if (mine) {
    if (!SlotBusy(s)) Maintain(sl);
    RearmIfIdle(s);
  } else if (PassMayArm(sl.armed)) {
    // Only in a frame whose render entry ran with the recorder active (issue #3: the recorder turned on mid-frame
    // by the kill switch, the governor or the bench arms at the next entry, not in the rest of a frame it did not
    // see begin: its ordinals, the vectors it learnt and the heap generation belong to that whole frame).
    Arm(s);
  }
}

bool EnsureSlot(int s);

// The identity of the execution whose item vector is vec (render graph rg). Plain.
bool ExecKeyRaw(void** vec, void* ctx, CollKey* k, void** rgOut) {
  void* rg = nullptr;
  uint32_t idx = 0;
  if (!shadowbatch::LearnRaw(vec, ctx, &rg, &idx)) return false;
  size_t n = 0;
  const uint8_t* d = CollDescs(rg, &n);
  if (!CollKeyAt(d, n, idx, k)) return false;
  *rgOut = rg;
  return true;
}
bool ExecKeyGuarded(void** vec, void* ctx, CollKey* k, void** rgOut) {
  __try {
    return ExecKeyRaw(vec, ctx, k, rgOut);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    *k = CollKey();
    return false;
  }
}
int CollFindGuarded(void* rg, const CollKey& k) {
  __try {
    size_t n = 0;
    const uint8_t* d = CollDescs(rg, &n);
    return CollFindIn(d, n, k);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}
int CollFindVolGuarded(void* rg, uint16_t sm, const void* vol, uint16_t vrank) {
  __try {
    size_t n = 0;
    const uint8_t* d = CollDescs(rg, &n);
    return CollFindVolIn(d, n, sm, vol, vrank);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}
// Descriptor idx is the (sm, vol, vrank) collection (cheap fields first). Guarded.
bool CollIsVolGuarded(void* rg, uint32_t idx, uint16_t sm, const void* vol, uint16_t vrank) {
  __try {
    size_t n = 0;
    const uint8_t* d = CollDescs(rg, &n);
    if (!d || idx >= n) return false;
    const uint8_t* e = d + static_cast<size_t>(idx) * kCollStride;
    if (*reinterpret_cast<const uint16_t*>(e) != sm || *reinterpret_cast<const void* const*>(e + 8) != vol) return false;
    return CollFindVolIn(d, n, sm, vol, vrank) == static_cast<int>(idx);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
bool CollIsGuarded(void* rg, uint32_t idx, const CollKey& k) {
  __try {
    size_t n = 0;
    const uint8_t* d = CollDescs(rg, &n);
    return CollIsAt(d, n, idx, k);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// The slot bound to identity k (identity mode), or -1.
int SlotOfKey(const CollKey& k) {
  if (!k.ok) return -1;
  for (int s = 0; s < g_poolSlots; ++s)
    if (g_slot[s].id.ok && SameKey(g_slot[s].id, k)) return s;
  return -1;
}

const char* SmName(uint16_t sm) {
  return sm == kSmGbuffer ? "SM_GBUFFER_PBR" : sm == kSmDecal ? "SM_GBUFFER_PBR_DECAL"
                                         : sm == kSmCockpit ? "SM_GBUFFER_PBR_COCKPIT" : "other";
}

bool DropStale(int s);

// A confirmed base sequence: (re)binds the slots (render thread). A slot
// whose identity changes forgets what it learnt for the old execution.
void Rebind() {
  CollKey want[kSlots];
  BindSlots(g_scope.load(), g_cockpit.load() && g_poolSlots > kScopeSlots, g_bind.base, want);
  for (int s = 0; s < g_poolSlots; ++s) {
    Slot& sl = g_slot[s];
    if (SameKey(sl.id, want[s])) continue;
    if (sl.armed && sl.job && !DropStale(s)) continue;  // its job still runs: next base frame
    if (want[s].ok && !EnsureSlot(s)) continue;
    sl.id = want[s];
    sl.lvol = nullptr;
    sl.boundQpc = defrec::Qpc();
    sl.learn.haveVec = false;
    sl.learn.target = false;
    sl.learn.ratioOk = false;
    g_bindChanges++;
    char name[48];
    SlotName(s, name, sizeof(name));
    if (want[s].ok)
      Log("gbuffer recorder: slot %d (%s) bound to the G-buffer execution with %s, viewport tag 0x%x, rank %u", s,
          name, SmName(want[s].sm), want[s].tag, want[s].rank);
    else
      Log("gbuffer recorder: slot %d (%s) unbound (no such execution in the base frame: %u non-cockpit, %u cockpit)",
          s, name, g_bind.base.n, g_bind.base.nck);
  }
}

// R62: the two fallback lines below keep the recorder running. They avoid the
// app's "turned itself off" vocabulary (EngineOptimizations.cs: "off for this
// session", "disabled for this session", "could not", ...), which made the app
// warn that the multi-threaded G-buffer had turned itself off.
constexpr const char kIdentityDroppedFmt[] =
    "gbuffer recorder: execution identity dropped for this session (%s); the scope bits are plain ordinals again, "
    "the recorder keeps running";
constexpr const char kQuadFilterDroppedLine[] =
    "gbuffer recorder: quad-view filter dropped for this session (30 frames in which no G-buffer execution used a "
    "quad view's volume); every execution counts again, the recorder keeps running";

// Identity binding off for the session: the slots by plain ordinal (render
// thread). Logged once with the reason.
void FallbackToOrdinal(const char* why) {
  if (!g_idMode) return;
  g_idMode = false;
  for (int s = 0; s < kSlots; ++s) {
    Slot& sl = g_slot[s];
    if (sl.armed && sl.job) DropStale(s);  // a job still running is dropped at its next arm
    sl.id = CollKey();
    sl.learn.haveVec = false;
    sl.learn.target = false;
    sl.learn.ratioOk = false;
  }
  g_ordinal = 0;
  Log(kIdentityDroppedFmt, why);
}

// The graph of a G-buffer execution, followed when the old one went stale. Plain.
void* ExecGraphRaw(void* ctx) { return *static_cast<void**>(ctx); }
void* ExecGraphGuarded(void* ctx) {
  __try {
    return ExecGraphRaw(ctx);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return nullptr;
  }
}
constexpr double kGraphStaleMs = 500.0, kStarvedMs = 5000.0;
inline int64_t MsTicks(double ms) { return static_cast<int64_t>(ms / (defrec::QpcToUs() / 1000.0)); }

// The ownship's step aside (t_ownAside): the execution drawn by DCS stock over the vector it was handed, the
// slot's job left unused (dropped as stale at the next render entry), the slot counted as having run (its
// starvation check). False: not stepped aside.
bool AsideRun(int s, void* pass, void* ctx, gbpass::ExecFn orig) {
  if (s < 0 || s >= kSlots || !t_ownAside) return false;
  g_ownAsidePasses++;
  g_slot[s].lastPassQpc = defrec::Qpc();
  g_lastPassQpc = g_slot[s].lastPassQpc;
  PrevWrap(pass, ctx, orig);
  return true;
}

void WrapBody(void* pass, void* ctx, gbpass::ExecFn orig) {
  if (Active() && g_pool.Disabled()) Disable("worker fault (see the deferred rec line above)");
  if (!Active()) {
    if (t_own2) Own2Fallback(gbpass::ItemVector(pass, ctx));
    PrevWrap(pass, ctx, orig);
  } else {
    if (!g_renderTid) g_renderTid = GetCurrentThreadId();
    if (GetCurrentThreadId() != g_renderTid) {
      if (t_own2) Own2Fallback(gbpass::ItemVector(pass, ctx));
      PrevWrap(pass, ctx, orig);
    } else {
      if (FollowGraph(g_gbRg, g_gbRgEntryQpc, ExecGraphGuarded(ctx), defrec::Qpc(), MsTicks(kGraphStaleMs))) {
        g_graphChanges++;
        if (g_graphChanges.load() > 1) g_sceneChangeQpc.store(defrec::Qpc(), std::memory_order_release);
        g_ordinal = 0;
        g_bind.cur = FrameSeq();
        g_bind.prevN = 0;
        g_bind.stable = 0;
        if (g_graphChanges.load() > 1)
          Log("gbuffer recorder: the G-buffer executions moved to render graph %p (the one followed had no render entry "
              "for %.0f ms)", g_gbRg, kGraphStaleMs);
      }
      g_gbExecs++;
      if (g_frameQuadGen != g_entryGen) {  // after this frame's culling, which published the quad views
        g_frameQuadGen = g_entryGen;
        g_frameQuad = g_collOk && g_quadFilterOn ? ReadQuadVolumes(defrec::Qpc(), MsTicks(250.0)) : QuadSet();
      }
      ++g_frameExecs;
      CollKey k;
      void* rg = nullptr;
      if (g_collOk) {
        void** vec = gbpass::ItemVector(pass, ctx);
        if ((!vec || !ExecKeyGuarded(vec, ctx, &k, &rg)) && g_idMode) g_idFail++;
      }
      int s = -1;
      if (CountsAsQuad(g_frameQuad, k)) ++g_frameCounted;
      if (!CountsAsQuad(g_frameQuad, k)) {
        g_nonQuad++;  // another view's execution (R24 12): stock, not counted
      } else if (g_idMode) {
        if (!k.ok || rg == g_gbRg) {
          SeqAdd(g_bind.cur, k);
          s = SlotOfKey(k);
        }
      } else if (g_frameQuad.n && k.ok && k.sm == kSmCockpit) {
        // With the quad views known the ordinals count their non-cockpit executions; a cockpit execution goes to
        // the cockpit slot of the scoped slot that drew its view's world pass (CockpitSlotByVolume).
        g_ckOrdSeen++;
        if (g_cockpit.load(std::memory_order_relaxed) && g_poolSlots > kScopeSlots) {
          const void* lv[kScopeSlots];
          uint16_t ls[kScopeSlots];
          for (int q = 0; q < kScopeSlots; ++q) {
            lv[q] = g_slot[q].lvol;
            ls[q] = g_slot[q].lsm;
          }
          s = CockpitSlotByVolume(g_scope.load(), lv, ls, k.vol);
          if (s >= 0 && g_ckSlotGen[s - kScopeSlots] == g_entryGen) s = -1;  // a second one this frame: stock
          if (s >= 0) {
            g_ckSlotGen[s - kScopeSlots] = g_entryGen;
            g_ckOrdPaired++;
          }
        }
        if (s < 0) g_nonQuad++;
      } else {
        const int ord = g_ordinal++;
        NoteMax(g_ordMax, static_cast<uint64_t>(ord));
        s = SlotOfOrdinal(g_scope.load(), ord);
      }
      if (s >= 0 && k.ok && k.vol) {
        Slot& sl = g_slot[s];
        sl.lvol = k.vol;
        sl.lsm = k.sm;
        sl.lvrank = k.vrank;
      }
      if (AsideRun(s, pass, ctx, orig)) {
        // stepped aside for cockpit_ipd.h's ownship (stock)
      } else if (s < 0 || !EnsureSlot(s)) {
        if (t_own2) Own2Fallback(gbpass::ItemVector(pass, ctx));
        PrevWrap(pass, ctx, orig);
      } else {
        WrapSlot(s, pass, ctx, orig);
      }
    }
  }
}

void Wrap(void* pass, void* ctx, gbpass::ExecFn orig) {
  const int lvl = t_dcs;
  t_passRan = false;
  g_inside.fetch_add(1);
  __try {
    WrapBody(pass, ctx, orig);
  } __except (GbFilter(GetExceptionCode(), lvl)) {
    Contained("the G-buffer pass wrap", GetExceptionCode(), lvl);
    g_pass = nullptr;
    if (!t_passRan) {
      if (t_own2) Own2Fallback(gbpass::ItemVector(pass, ctx));
      PrevWrap(pass, ctx, orig);  // DCS's pass, stock (a fault there is DCS's)
    }
  }
  g_inside.fetch_sub(1);
}
