// Render thread: the job's checks, streaming replay, restores; the texture table's upkeep
// Part of gb_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Render thread: checks, streaming replay, restores
// ---------------------------------------------------------------------------
// The vector is still the job's (identity; the pass compares every pointer).
bool SameVectorRaw(const Job& j, void** vec) {
  auto** b = static_cast<void**>(vec[0]);
  auto** e = static_cast<void**>(vec[1]);
  return vec == j.vec && b == j.begin && e >= b && static_cast<size_t>(e - b) == j.n &&
         memcmp(j.snap, b, j.n * sizeof(void*)) == 0;
}
bool SameVectorGuarded(const Job& j, void** vec) {
  __try {
    return SameVectorRaw(j, vec);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// One streaming request per (texture, size) of the segment (slot 26's vt[23]).
uint32_t ReplayRaw(const Job& j, const Seg& s) {
  for (uint32_t k = s.pairFirst; k < s.pairEnd; ++k) {
    uint8_t* tex = j.segPairs[k].tex;
    (*reinterpret_cast<shrec::Tex23Fn**>(tex))[23](tex, j.segPairs[k].size);
  }
  return s.pairEnd - s.pairFirst;
}

// Segment checks after the replay: textures (every failing entry is marked
// dirty for the rebuild after the pass), material dwords, page views.
// The segment's texture entries [first, end): kSTexture when one was rebuilt or evicted since the job read it or no
// longer describes its live texture (marked dirty), else kSExecuted. kSrTexPrefetch: the entries and textures ahead are
// prefetched (shadow_rec.h TexPfAhead), nothing else changes. Plain (callers hold SEH).
int SegTexCheckRaw(const gbbatch::TexEnv& tenv, const TexEntry* const* ents, const uint32_t* vers, uint32_t first,
                   uint32_t end) {
  int why = kSExecuted;
  const bool pf = SmallRt(kSrTexPrefetch);
  if (pf) TexPfStart(ents, first, end);
  for (uint32_t k = first; k < end; ++k) {
    if (pf) TexPfAhead(ents, k, end);
    const TexEntry& e = *ents[k];
    if (e.version.load(std::memory_order_relaxed) != vers[k] ||
        e.slot.load(std::memory_order_relaxed) != kTeLive) {
      why = kSTexture;  // rebuilt or evicted since the job read it
      continue;
    }
    if (TexCheckRaw(tenv, e)) continue;
    const_cast<TexEntry&>(e).dirty.store(1, std::memory_order_relaxed);
    why = kSTexture;
  }
  return why;
}

// [D3D] PayloadLean kPlPrefetch, for CheckSegmentRaw's material loop: kMatPfRec entries ahead the job's record of
// the material, kMatPfCb ahead the lines of the material the loop reads. The material's address is the record's (our
// memory); nothing of DCS's is loaded ahead. The same for the texture checks and RestoreRaw only cost (bench 12-15).
constexpr uint32_t kMatPfRec = 8, kMatPfCb = 4;
inline void PfAt(const void* p) { _mm_prefetch(static_cast<const char*>(p), _MM_HINT_T0); }
inline void MatPfRecord(const MatRec& m) {
  PfAt(&m.mat);
  PfAt(&m.guard[0]);
}
// The guarded dwords of m, live and recorded, by groups of 16 dwords (64 bytes).
inline void MatPfGuard(const MatRec& m) {
  for (uint32_t g = 0; g * 64 < kCbLen; ++g) {
    const uint32_t bits = static_cast<uint32_t>(m.guard[g / 4] >> (g % 4 * 16)) & 0xffffu;
    if (!bits) continue;
    unsigned long lo, hi;
    _BitScanForward(&lo, bits);
    _BitScanReverse(&hi, bits);
    PfAt(m.mat + kCbOff + g * 64 + lo * 4), PfAt(m.mat + kCbOff + g * 64 + hi * 4);
    PfAt(m.cb + g * 64 + lo * 4), PfAt(m.cb + g * 64 + hi * 4);
  }
}
inline void MatPfAhead(const Job& j, uint32_t k, uint32_t end) {
  if (k + kMatPfRec < end) MatPfRecord(j.mats[j.segMats[k + kMatPfRec]]);
  if (k + kMatPfCb < end) MatPfGuard(j.mats[j.segMats[k + kMatPfCb]]);
}

int CheckSegmentRaw(const Job& j, const Seg& s) {
  int why = SegTexCheckRaw(j.env->tex, j.segEnts, j.segEntVer, s.entFirst, s.entEnd);
  if (why) return why;
  const bool pf = PayloadLean(kPlPrefetch);
  if (pf)
    for (uint32_t k = s.matFirst; k < s.matEnd && k < s.matFirst + kMatPfRec; ++k) MatPfRecord(j.mats[j.segMats[k]]);
  for (uint32_t k = s.matFirst; k < s.matEnd; ++k) {
    if (pf) MatPfAhead(j, k, s.matEnd);
    const MatRec& m = j.mats[j.segMats[k]];
    for (int w = 0; w < 2; ++w)
      for (uint64_t bits = m.guard[w]; bits; bits &= bits - 1) {
        unsigned long d;
        _BitScanForward64(&d, bits);
        const uint32_t off = (static_cast<uint32_t>(w) * 64 + d) * 4;
        if (off + 4 <= kCbLen && memcmp(m.mat + kCbOff + off, m.cb + off, 4) != 0) return kSGuard;
      }
  }
  for (uint32_t k = s.pageFirst; k < s.pageEnd; ++k)
    if (PageSrv(*j.env, j.segPages[k].page) != j.segPages[k].srv) return kSPage;
  return kSExecuted;
}

// After the checks, before the list: slot 26's vt[18] of the segment's
// render-target textures (their one-time mip generation, as their first draw
// in the segment would do it; shadow_rec.h InitInnerRt). Returns the calls.
uint32_t ReplayRtRaw(const Job& j, const Seg& s) {
  uint32_t n = 0;
  for (uint32_t k = s.entFirst; k < s.entEnd; ++k)
    if (j.segEnts[k]->rt) {
      ReplayVt18(j.segEnts[k]->tex);
      ++n;
    }
  return n;
}

bool ReplayRtGuarded(const Job& j, const Seg& s, uint32_t* calls) {
  __try {
    *calls += ReplayRtRaw(j, s);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Cockpit jobs (R24 3.4): segment s's render-target textures (MFD and
// indicator targets): counted, with those DCS drew to since their last mip
// generation (vt[18]'s condition: [inner+0x54] 0 and [[inner+8]+0x44] & 0x10
// [V shadow_rec.h InitInnerRt]); one whose view is a view of a target of the
// pass (a feedback loop D3D would resolve on each context) makes the segment
// stock. Their contents are not recorded: the list samples them when it
// executes, at the stock draws' place, after every earlier writer. Plain.
int RtCheckRaw(const Job& j, const Seg& s, uint32_t* seen, uint32_t* drawn) {
  ID3D11Resource* tgt[kRtv + 1] = {};
  bool haveTgt = false;
  int why = kSExecuted;
  for (uint32_t k = s.entFirst; k < s.entEnd && !why; ++k) {
    const TexEntry* e = j.segEnts[k];
    if (!e->rt) continue;
    ++*seen;
    const uint8_t* inner = *reinterpret_cast<uint8_t* const*>(e->tex + 0x10);
    if (inner && !inner[0x54]) {
      const uint8_t* d = *reinterpret_cast<const uint8_t* const*>(inner + 8);
      if (d && (d[0x44] & 0x10)) ++*drawn;
    }
    if (!haveTgt) {
      for (UINT q = 0; q < kRtv; ++q)
        if (j.rtv[q]) j.rtv[q]->GetResource(&tgt[q]);
      if (j.dsv) j.dsv->GetResource(&tgt[kRtv]);
      haveTgt = true;
    }
    for (int v = -1; v < static_cast<int>(e->nviews) && v < kTexViews && !why; ++v) {
      auto* view = v < 0 ? static_cast<ID3D11ShaderResourceView*>(e->g190) : e->views[v];
      if (!view) continue;
      ID3D11Resource* r = nullptr;
      view->GetResource(&r);
      for (ID3D11Resource* t : tgt)
        if (r && t == r) why = kSRtBound;
      SafeRel(r);
    }
  }
  for (auto*& t : tgt) SafeRel(t);
  return why;
}

int RtCheckGuarded(const Job& j, const Seg& s, uint32_t* seen, uint32_t* drawn) {
  __try {
    return RtCheckRaw(j, s, seen, drawn);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kSFault;
  }
}

int ReplayAndCheckGuarded(const Job& j, const Seg& s, uint32_t* replays) {
  __try {
    *replays += ReplayRaw(j, s);
    return CheckSegmentRaw(j, s);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kSFault;
  }
}

const TexEntry* RedoOf(const Job& j, const TexEntry* e);

// After the pass, for the executed segments: the triangle counter, the
// materials' and the FX variables' end state as DCS's stock loop leaves them.
void RestoreRaw(const Job& j, const uint8_t* executed) {
  uint64_t tris = 0;
  for (uint32_t k = 0; k < j.segCount; ++k)
    if (executed[k]) tris += j.segs[k].tris;
  if (tris && j.env->globals && *j.env->globals)
    _InterlockedExchangeAdd64(reinterpret_cast<volatile long long*>(*j.env->globals + 0x1e8),
                              static_cast<long long>(tris));
  for (uint32_t k = 0; k < j.matRestCount; ++k) {
    const MatRestore& mr = j.matRest[k];
    if (!executed[mr.seg]) continue;
    const MatRec& m = j.mats[mr.mat];
    auto* r = static_cast<uint8_t*>(j.snap[mr.item]);
    auto* item = *reinterpret_cast<uint8_t**>(r + 0x10);
    *reinterpret_cast<uint32_t*>(m.mat + 0x18c) = *reinterpret_cast<uint32_t*>(item + 0xd4);
    if (m.animN && j.env->evalAnim) {
      alignas(16) uint8_t span[16];
      memcpy(span, item, 16);
      j.env->evalAnim(m.mat, span);
    }
    memcpy(m.mat + kCbOff + kMatrixCb, item + 0x60, kMatrixLen);
    memcpy(m.mat + kCbOff + kRatioCb, j.ratio, kRatioLen);
  }
  for (uint32_t k = 0; k < j.varRestCount; ++k) {
    const VarRestore& vr = j.varRest[k];
    if (!executed[vr.seg]) continue;
    void* value = vr.value;
    if (vr.set) {
      const TexEntry* e = vr.set->e;
      if (GBREC_FAULT(2))
        for (const TexEntry* r = RedoOf(j, e); r; r = RedoOf(j, e)) e = r;
      ID3D11ShaderResourceView* v = nullptr;
      if (TexPick(*e, vr.set->size, &v)) value = v;
    }
    (*reinterpret_cast<SetResFn**>(vr.var))[31](vr.var, value);
  }
}

bool RestoreGuarded(const Job& j, const uint8_t* executed) {
  __try {
    RestoreRaw(j, executed);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// ---------------------------------------------------------------------------
// Texture table and reads maintenance (render thread, exclusive)
// ---------------------------------------------------------------------------
std::atomic<uint64_t> g_texBuilt{0}, g_texRefreshed{0}, g_texFull{0}, g_texDeferred{0};
uint64_t g_texWhy[kTwCount] = {};

// An entry the job rebuilt for itself during a pass (not the table's).
inline bool IsRedoEnt(const Job& j, const TexEntry* e) { return e >= j.redoEnt && e < j.redoEnt + kMaxRedoEnts; }

// A job armed again: a start that comes too late for its worker leaves it unbuilt, and the upkeep would take the last
// frame's requests for this one's (their textures may be gone).
inline void ClearRequests(Job& j) {
  if (!GBREC_FAULT(4)) j.readWantCount = j.missCount = j.refreshCount = j.entCount = 0;
}

// Builds the job's misses and rebuilds its unusable and dirty entries.
void MaintainTex(TexTable& t, const gbbatch::TexEnv& env, const Job& j, uint32_t gen) {
  if (t.live + t.tomb >= t.size * 3 / 4) TexWipe(t);  // rare: everything is rebuilt on demand
  for (uint32_t k = 0; k < j.missCount; ++k) {
    const Miss& m = j.misses[k];
    bool fresh = false;
    TexEntry* e = TexInsert(t, m.tex, m.aux, m.type, &fresh);
    if (!e) {
      g_texFull++;
      break;
    }
    if (!fresh && !e->dirty.load(std::memory_order_relaxed)) continue;
    const uint8_t why = TexBuildGuarded(env, *e, &g_census);
    g_texWhy[why < kTwCount ? why : kTwFault]++;
    e->dirty.store(why == kTwOk ? 0 : 1, std::memory_order_relaxed);
    e->lastUse.store(gen, std::memory_order_relaxed);
    g_texBuilt++;
  }
  auto rebuild = [&](const TexEntry* ce, uint32_t id) {
    TexEntry& e = *const_cast<TexEntry*>(ce);
    if (e.slot.load(std::memory_order_relaxed) != kTeLive || !shrec::TexSame(e, id)) return;
    const uint8_t why = TexBuildGuarded(env, e, &g_census);
    g_texWhy[why < kTwCount ? why : kTwFault]++;
    e.dirty.store(why == kTwOk ? 0 : 1, std::memory_order_relaxed);
    g_texRefreshed++;
  };
  for (uint32_t k = 0; k < j.refreshCount; ++k) rebuild(j.refresh[k], j.refreshId[k]);
  for (uint32_t k = 0; k < j.entCount; ++k)
    if (!IsRedoEnt(j, j.segEnts[k]) && j.segEnts[k]->dirty.load(std::memory_order_relaxed)) rebuild(j.segEnts[k], j.segEntId[k]);
}

// The texture records pass 0 of (shader, tech) reads, from shadow_inst's (a)
// RDEF names: every name must be def_uniforms, a context buffer, sbPositions,
// a sampler or one of the shader's records. Returns false while pending.
bool ShaderPrintGuarded(const uint8_t* shader, void** effect, void** techBegin) {
  __try {
    *effect = *reinterpret_cast<void* const*>(shader + 0x50);
    *techBegin = *reinterpret_cast<void* const*>(shader + 0xb0);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool ResolveReads(Tables& t, uint8_t* shader, uint64_t tech, uint32_t now = 0) {
  void* effect = nullptr;
  void* techBegin = nullptr;
  if (!ShaderPrintGuarded(shader, &effect, &techBegin)) return true;
  if (FindReads(t, shader, tech, effect, techBegin)) return true;
  std::vector<std::string> bound;
  std::string why;
  const int st = shadowinst::GbPassReadTextures(shader, tech, 0, &bound, nullptr, &why, nullptr);
  if (st == shadowtex::kReadsPending) return false;
  ReadsEntry* e = NewReads(t, shader, tech);
  if (!e) return true;
  e->tech = tech;
  e->effect = effect;
  e->techBegin = techBegin;
  e->lastUse.store(now, std::memory_order_relaxed);
  e->state = 1;
  e->count = 0;
  memset(e->mask, 0, sizeof(e->mask));
  if (st != shadowtex::kReadsReady) {
    e->state = -1;
    e->why = "the pass's read names are not analysed";
  } else {
    for (const std::string& n : bound) {
      if (gbreccount::NameCatOf(n.c_str()) != gbreccount::kNcOther) continue;
      const int r = gbreccount::RecordOfGuarded(shader, n.c_str());
      if (r < 0 || r >= static_cast<int>(kMaxRecords)) {
        e->state = -1;
        e->why = "the pass binds a resource that is no material texture, context buffer, sbPositions or sampler";
        break;
      }
      if (!(e->mask[r >> 6] & (1ull << (r & 63)))) ++e->count;
      e->mask[r >> 6] |= 1ull << (r & 63);
    }
    if (e->state > 0 && e->count > static_cast<uint32_t>(kMaxPsTex)) {
      e->state = -1;
      e->why = "the pass reads more textures than a key maps";
    }
  }
  PublishReads(t, *e, shader);
  return true;
}
