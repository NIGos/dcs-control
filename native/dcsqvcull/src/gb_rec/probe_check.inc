// Probes: DCS's own draw read back and compared; probe lean
// Part of gb_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Probes: DCS's own draw, read back
// ---------------------------------------------------------------------------
struct Extra {
  ID3D11Buffer* vsCtx[3] = {};             // VS b6-b8 (references)
  ID3D11SamplerState* vsSamp[kSampSlots] = {};
};

void CaptureExtra(ID3D11DeviceContext* c, Extra& x) {
  c->VSGetConstantBuffers(kCtx0, 3, x.vsCtx);
  c->VSGetSamplers(0, kSampSlots, x.vsSamp);
}

void ReleaseExtra(Extra& x) {
  for (auto*& p : x.vsCtx) SafeRel(p);
  for (auto*& p : x.vsSamp) SafeRel(p);
}

// What DCS's draw must have used, from DCS memory and the pass.
struct Facts {
  void* dcsVs = nullptr;                 // the FX pass VS, equal to shadow_inst's map entry's
  ID3D11ShaderResourceView* pageSrv = nullptr;
  shrec::MeshLive mesh;
  const char* meshWhy = nullptr;
  ID3D11Buffer* passCtx[2][3] = {};      // VS/PS b6-b8 at the front entry (identity)
  const ReadsEntry* reads = nullptr;
  // The read records and the views their FX variables hold after the draw.
  int readCount = 0;
  bool readOk = true;
  int32_t readH[kMaxPsTex] = {};
  void* readView[kMaxPsTex] = {};
  // The slots FX Apply sets (shrec::FxStageDeps; not read: every slot counts).
  bool psDepsOk = false, vsDepsOk = false;
  uint32_t psSampDeps = 0xffff, psCbDeps = 0x3fff, vsSampDeps = 0xffff;
};

struct PsMap {
  int count = 0;
  int32_t h[kMaxPsTex] = {};
  UINT slot[kMaxPsTex] = {};
  uint32_t cbMask = 0, ctxMask = 0;
  uint64_t sbMask[2] = {};
  uint32_t sampMask = 0xffff, vsSampMask = 0xffff;  // the sampler slots that count
};

const char* const kInconclusive = "inconclusive";

// nullptr, kInconclusive (publish nothing yet), or why the key's draws are not
// recordable.
const char* CheckKey(const shrec::Capture& c, const Extra& x, const VsStatic& st, const Facts& f, PsMap* ps) {
  *ps = PsMap();
  if (c.classInstances) return "class instances are bound";
  if (!c.vs || c.vs != f.dcsVs) return "the bound VS is not the FX pass's (or not shadow inst's)";
  if (c.gs || c.hs || c.ds) return "a GS, HS or DS is bound";
  if (!c.cb) return "no def_uniforms buffer is bound";
  if (!c.sb || c.sb != f.pageSrv) return "sbPositions is not the page buffer's view at +0x30";
  for (UINT k = 0; k < 3; ++k)
    if ((st.ctxMask >> (kCtx0 + k)) & 1)
      if (!x.vsCtx[k] || x.vsCtx[k] != f.passCtx[0][k]) return "a VS context buffer is not the pass's";
  if (!c.ps) return "no pixel shader is bound";
  if (!f.reads || f.reads->state <= 0) return "the pass's texture reads are not known";
  for (UINT k = 0; k < 3; ++k) {
    ID3D11Buffer* b = c.psCb[kCtx0 + k];
    if (!b) continue;
    if (b != f.passCtx[1][k]) return "a PS context buffer is not the pass's";
    ps->ctxMask |= 1u << (kCtx0 + k);
  }
  if (!f.readOk) return kInconclusive;  // a read record unset or without a view: another draw maps it
  if (f.readCount != static_cast<int>(f.reads->count)) return kInconclusive;
  uint64_t texSlots[2] = {};
  for (int k = 0; k < f.readCount; ++k) {
    if (!f.readView[k]) return kInconclusive;
    int hits = 0;
    UINT slot = 0;
    for (UINT s = 0; s < kSrvSlots; ++s)
      if (c.psSrv[s] == f.readView[k]) ++hits, slot = s;
    if (hits == 0) return "a read texture's view is not bound at any PS slot";
    if (hits > 1) return kInconclusive;  // the same view also at another slot (an earlier draw's)
    for (int q = 0; q < k; ++q)
      if (ps->slot[q] == slot) return kInconclusive;  // two records with the same view
    ps->h[k] = f.readH[k];
    ps->slot[k] = slot;
    texSlots[slot >> 6] |= 1ull << (slot & 63);
  }
  ps->count = f.readCount;
  ps->sampMask = f.psDepsOk ? f.psSampDeps : 0xffff;
  ps->vsSampMask = f.vsDepsOk ? f.vsSampDeps : 0xffff;
  for (UINT s = 0; s < kCbSlots; ++s)
    if (c.psCb[s] && c.psCb[s] == c.cb && (s < kCtx0 || s >= kCtx0 + 3) && (!f.psDepsOk || ((f.psCbDeps >> s) & 1)))
      ps->cbMask |= 1u << s;
  for (UINT s = 0; s < kSrvSlots; ++s)
    if (c.psSrv[s] && c.psSrv[s] == f.pageSrv && !((texSlots[s >> 6] >> (s & 63)) & 1))
      ps->sbMask[s >> 6] |= 1ull << (s & 63);
  return nullptr;
}

// What differs between a key's objects and another probe of it (shadow_rec.h
// kD* bits; 0: same). Samplers count only at the slots FX Apply sets (both
// probes' dependencies; every slot when unknown): other slots hold whatever
// earlier draws left there, which depends on the draw history (the view).
// The context-buffer pattern does not count: lists bind the front entry's.
uint32_t KeyDiff(const GbKey& k, const shrec::Capture& c, const Extra& x, const PsMap& ps, uint32_t* sampSlots) {
  uint32_t d = 0;
  d |= k.vs != c.vs ? shrec::kDVs : 0;
  d |= k.ps != c.ps ? shrec::kDPs : 0;
  d |= k.dss != c.dss ? shrec::kDDepth : 0;
  d |= k.stencilRef != c.stencilRef ? shrec::kDStencilRef : 0;
  d |= k.bs != c.bs ? shrec::kDBlend : 0;
  d |= memcmp(k.blendFactor, c.blendFactor, sizeof(c.blendFactor)) != 0 ? shrec::kDBlendFactor : 0;
  d |= k.sampleMask != c.sampleMask ? shrec::kDSampleMask : 0;
  d |= k.rs != c.rs ? shrec::kDRaster : 0;
  *sampSlots = 0;
  // Pool slots count per execution (each probe checks them against the pool), not per key.
  const uint32_t pm = KeyOwnSamplers(k.psSampDeps & ps.sampMask), vm = KeyOwnSamplers(k.vsSampDeps & ps.vsSampMask);
  uint32_t vsSlots = 0;
  for (UINT q = 0; q < kSampSlots; ++q) {
    if (((pm >> q) & 1) && k.psSamp[q] != c.psSamp[q]) *sampSlots |= 1u << q;
    if (((vm >> q) & 1) && k.vsSamp[q] != x.vsSamp[q]) vsSlots |= 1u << q;
  }
  d |= *sampSlots ? shrec::kDSamplers : 0;
  d |= vsSlots ? shrec::kDVsSamplers : 0;
  *sampSlots |= vsSlots << 16;
  d |= k.psCbMask != ps.cbMask ? shrec::kDCbSlots : 0;
  bool tex = k.psTexCount != ps.count;
  for (int p = 0; p < ps.count && !tex; ++p) {
    int q = 0;
    while (q < k.psTexCount && k.psTexH[q] != ps.h[p]) ++q;
    tex = q == k.psTexCount || k.psTexSlot[q] != ps.slot[p];
  }
  d |= tex ? shrec::kDTexSlots : 0;
  return d;
}

struct ProbeIn {
  uint32_t scope = 0;  // the execution's collection index
  int ordinal = -1;    // its ordinal (log only)
  uint8_t* r = nullptr;
  uint8_t* item = nullptr;
  uint8_t* mat = nullptr;
  uint8_t* shader = nullptr;
  uint64_t tech = 0;
  uint8_t* mesh = nullptr;
  uint32_t page = 0;
  void* effect = nullptr;
  void* techBegin = nullptr;
};

std::atomic<uint32_t> g_logBudget{24};
std::atomic<uint64_t> g_keysOk{0}, g_keysRejected{0}, g_keyDowngrades{0}, g_meshesOk{0}, g_meshesRejected{0},
    g_tableFull{0}, g_probeInconclusive{0}, g_keyRelearnt{0}, g_probePool{0};
std::atomic<uint64_t> g_meshRelearnt{0};  // meshes relearnt because another object took their address
std::atomic<uint32_t> g_diffLogBudget{32};
// Why a wanted item was not probed (10 s line; a stall shows as wants with 0 probes).
enum ProbeSkip : int { kSkNotModel = 0, kSkRejected, kSkCooling, kSkKnown, kSkNoReads, kSkStatic, kSkRenderer,
                       kSkBudget, kSkBackoff, kSkips };
const char* const kSkipName[kSkips] = {"not a pass-1 opaque model draw", "key not recordable", "key cooling down",
                                       "key and mesh known under the pass's scope", "reads not resolved yet",
                                       "published without a probe (static)", "renderer vtable not DCS's",
                                       "pass probe budget used", "key backed off (its probes learnt nothing)"};
std::atomic<uint64_t> g_probeSkip[kSkips] = {};
std::atomic<uint64_t> g_probeWants{0};  // probe requests of the jobs taken by passes

void LogReject(const char* what, const ProbeIn& in, uint32_t flags, const char* why) {
  if (g_logBudget.load() == 0) return;
  g_logBudget.fetch_sub(1);
  Log("gbuffer recorder: %s not recordable: %s (shader %p, technique %llu, flags 0x%x, mesh %p)", what, why, in.shader,
      static_cast<unsigned long long>(in.tech), flags, in.mesh);
}

// Publishes what one probe learned (render thread, or the offline tests).
// Returns false when inconclusive.
bool ProcessProbe(Tables& t, const ProbeIn& in, const VsStatic& st, const Facts& f, const shrec::Capture& c,
                  const Extra& x, uint32_t now = 0) {
  GbKey* k = const_cast<GbKey*>(FindKey(t, in.shader, in.tech, c.flags, in.effect, in.techBegin, in.scope));
  if (!k && KeyCooling(t, in.shader, in.tech, c.flags, in.effect, in.techBegin, in.scope, now, false)) return true;
  PsMap ps;
  const char* why = st.why ? st.why : CheckKey(c, x, st, f, &ps);
  const bool inconclusive = why == kInconclusive;
  if (inconclusive) {
    g_probeInconclusive++;
    if (!k || k->state.load() <= 0) return false;
    why = nullptr;  // a recordable key: the mesh still applies
  }
  if (!k) {
    const bool relearn = KeyCooling(t, in.shader, in.tech, c.flags, in.effect, in.techBegin, in.scope, now, true);
    k = NewKey(t, in.shader, in.tech, c.flags, in.scope);
    if (!k) {
      g_tableFull++;
      return true;
    }
    if (relearn) g_keyRelearnt++;
    k->lastUse.store(now, std::memory_order_relaxed);
    k->tech = in.tech;
    k->flags = c.flags;
    k->scope = in.scope;
    k->effect = in.effect;
    k->techBegin = in.techBegin;
    k->st = st;
    k->why = why;
    if (!why) {
      if ((k->vs = c.vs)) k->vs->AddRef();
      if ((k->ps = c.ps)) k->ps->AddRef();
      if ((k->dss = c.dss)) k->dss->AddRef();
      k->stencilRef = c.stencilRef;
      if ((k->bs = c.bs)) k->bs->AddRef();
      memcpy(k->blendFactor, c.blendFactor, sizeof(c.blendFactor));
      k->sampleMask = c.sampleMask;
      if ((k->rs = c.rs)) k->rs->AddRef();
      for (UINT s = 0; s < kSampSlots; ++s) {
        if ((k->psSamp[s] = c.psSamp[s])) k->psSamp[s]->AddRef();
        if ((k->vsSamp[s] = x.vsSamp[s])) k->vsSamp[s]->AddRef();
      }
      k->psSampDeps = ps.sampMask;
      k->vsSampDeps = ps.vsSampMask;
      k->psCbMask = ps.cbMask;
      k->psCtxMask = ps.ctxMask;
      k->psSbMask[0] = ps.sbMask[0];
      k->psSbMask[1] = ps.sbMask[1];
      k->psTexCount = ps.count;
      for (int p = 0; p < ps.count; ++p) k->psTexH[p] = ps.h[p], k->psTexSlot[p] = ps.slot[p];
    }
    k->state.store(why ? -1 : 1, std::memory_order_relaxed);
    PublishKey(t, *k, in.shader);
    if (why) {
      g_keysRejected++;
      LogReject("key", in, c.flags, why);
    } else {
      g_keysOk++;
    }
  } else if (!inconclusive && k->state.load() > 0) {
    uint32_t slots = 0;
    const uint32_t diff = why ? 0 : KeyDiff(*k, c, x, ps, &slots);
    if (why || diff) {
      // Another draw of a recordable key bound something else: retired (its
      // draws are drawn by DCS), relearnt by a probe after the cooldown.
      k->why = why ? why : "state objects differ between draws of the key";
      k->retiredAt = now + 1;
      k->state.store(kRetired, std::memory_order_release);
      g_keyDowngrades++;
      if (g_diffLogBudget.load() > 0) {
        g_diffLogBudget.fetch_sub(1);
        Log("gbuffer recorder: key retired (relearnt after %u render entries): %s%s (shader %p, technique %llu, flags "
            "0x%x, collection %u, execution #%d; stencil ref %u -> %u; sampler slots that count PS 0x%x / 0x%x, VS 0x%x "
            "/ 0x%x; differing sampler slots PS 0x%x VS 0x%x; FX dependencies read PS %d VS %d)",
            kKeyCooldown, why ? why : "differs: ", why ? "" : shrec::DiffText(diff, slots & 0xffff).c_str(), in.shader,
            static_cast<unsigned long long>(in.tech), c.flags, in.scope, in.ordinal, k->stencilRef, c.stencilRef,
            k->psSampDeps, ps.sampMask, k->vsSampDeps, ps.vsSampMask, slots & 0xffff, slots >> 16, f.psDepsOk ? 1 : 0,
            f.vsDepsOk ? 1 : 0);
      }
      return true;
    }
  }
  if (k->state.load() <= 0) return true;
  shrec::ProbeFacts mf;
  mf.mesh = f.mesh;
  mf.meshWhy = f.meshWhy;
  const char* mwhy = shrec::CheckMesh(c, mf);
  // A new mesh at a reused address supersedes the old entry (shadow_rec.h's rules).
  const int pm = shrec::PublishProbedMesh(t.mesh, in.mesh, in.shader, in.tech, in.effect, in.techBegin, f.mesh,
                                          f.meshWhy, mwhy, c.il, now);
  if (pm == shrec::kPmKnown || pm == shrec::kPmCooling) return true;
  if (pm == shrec::kPmFull) {
    g_tableFull++;
    return true;
  }
  if (pm == shrec::kPmRelearnt) g_meshRelearnt++;
  if (mwhy) {
    g_meshesRejected++;
    LogReject("mesh", in, c.flags, mwhy);
  } else {
    g_meshesOk++;
  }
  return true;
}

// The read records' views as their FX variables hold them after the draw
// (slot 26's SetResource: *[var+8] = view [V dx11backend 0x61ca0]). Plain.
void ReadSetsRaw(const ProbeIn& in, const ReadsEntry& rd, Facts& f) {
  f.readCount = 0;
  f.readOk = true;
  uint64_t seen[kRecWords] = {};
  const uint32_t ntex = ngb::TexN(in.mat);
  const uint8_t* en = ntex ? EntriesOf(in.mat, in.item) : nullptr;
  for (uint32_t k = 0; k < ntex && k < kMaxTex && en; ++k) {
    const int64_t h = ngb::Tex(in.mat)[k];
    if (h < 0 || h >= static_cast<int64_t>(kMaxRecords) || !((rd.mask[h >> 6] >> (h & 63)) & 1)) continue;
    if (!*reinterpret_cast<void* const*>(en + k * 0x18 + 8)) {
      f.readOk = false;  // inherits: not this draw's to map
      return;
    }
    if ((seen[h >> 6] >> (h & 63)) & 1) continue;
    seen[h >> 6] |= 1ull << (h & 63);
    if (f.readCount == kMaxPsTex) {
      f.readOk = false;
      return;
    }
    const uint8_t* var = VarOf(in.shader, h);
    f.readH[f.readCount] = static_cast<int32_t>(h);
    f.readView[f.readCount++] = var ? **reinterpret_cast<void** const*>(var + 8) : nullptr;
  }
}

bool ReadSetsGuarded(const ProbeIn& in, const ReadsEntry& rd, Facts& f) {
  __try {
    ReadSetsRaw(in, rd, f);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    f.readOk = false;
    return false;
  }
}

// ---------------------------------------------------------------------------
// Probe lean (rt-audit 2026-12-05 A_RENDERTHREAD.md lever 1): a key whose probes stay inconclusive (CheckKey: the
// same view at two PS slots, two records with one view, a record without a view; for some cockpit materials for
// good) is never published, so its items stay wanted and were probed again at every execution of every frame, each
// probe redoing StaticFor (a copy of the VS bytecode and D3DReflect) on the render thread: 10.2 % of the render
// thread in the F-14B cockpit (2.2 ms per frame). Two exact changes, each a bit of [D3D] RtLeanOff (live):
//   4 kLeanVsMemo   StaticFor's answer kept per (shadow_inst KeyResult, technique name). A KeyResult is immutable once
//                   published to the map and freed only when shadow_inst unloads, which never re-installs in this
//                   payload (Shutdown: g_state -2), so its address names one (bytecode, cbName) for the payload's life
//                   and cannot alias another compile. A DX11Shader address can (mission reloads reuse them): it is
//                   only the way in (FindEntry checks its fingerprint), never the memo's key. AnalyseGbVs is a pure
//                   function of (bytecode, cbName). Not kept: "D3DReflect failed" (could be an allocation failure).
//   8 kLeanBackoff  a key without a GbKey whose probe learnt nothing (inconclusive, an odd capture, the sampler pool
//                   differing) is probed again at once kBackoffFree times, then after 3, 5, 9, ... 257 render
//                   entries (kBackoffMax); any probe that learns something (a publish) ends it. A probe only observes DCS's own draw
//                   of the item (ProbeCall calls the original), so a skipped probe draws the item exactly as an
//                   unprobed one does; the back-off can only delay when a key that becomes conclusive later is learnt,
//                   and a recorded item's replay equals DCS's draw bit for bit (the device tests).
// The memo and the back-off table are render-thread only (TryProbe; the offline tests on their thread).
// ---------------------------------------------------------------------------
enum : uint32_t { kLeanVsMemo = 4, kLeanBackoff = 8 };
std::atomic<uint32_t> g_probeLeanOff{0};  // [D3D] RtLeanOff, these bits (main/perception_tick.inc)
inline bool ProbeLean(uint32_t bit) { return (g_probeLeanOff.load(std::memory_order_relaxed) & bit) == 0; }
// The 10-s line's counters (render thread writes; zeroed by ResetCounters).
std::atomic<uint64_t> g_vsReflects{0}, g_vsMemoHits{0}, g_backoffSkips{0}, g_probeNoLearn{0};
std::atomic<uint32_t> g_backoffKeys{0};  // keys waiting out a back-off now (a gauge)
inline void RtCount(std::atomic<uint64_t>& c) { c.store(c.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }

struct StaticMemoEntry {
  const void* result = nullptr;  // shadowinst::KeyResult
  char tech[64] = {};
  VsStatic st;
};
constexpr size_t kStaticMemo = 2048;  // power of two; cleared when 3/4 full (only costs a reflection again)
StaticMemoEntry* g_staticMemo = nullptr;
uint32_t g_staticMemoUsed = 0;

inline size_t StaticMemoHash(const void* result, const char* tech) {
  uint64_t h = 1469598103934665603ull;
  for (const char* p = tech; *p; ++p) h = (h ^ static_cast<uint8_t>(*p)) * 1099511628211ull;
  return static_cast<size_t>(Mix(reinterpret_cast<uintptr_t>(result) * 0x9E3779B97F4A7C15ull ^ h)) & (kStaticMemo - 1);
}
const VsStatic* StaticMemoFind(const void* result, const char* tech) {
  if (!g_staticMemo) return nullptr;
  size_t i = StaticMemoHash(result, tech);
  for (size_t p = 0; p < kStaticMemo; ++p, i = (i + 1) & (kStaticMemo - 1)) {
    const StaticMemoEntry& e = g_staticMemo[i];
    if (!e.result) return nullptr;
    if (e.result == result && strcmp(e.tech, tech) == 0) return &e.st;
  }
  return nullptr;
}
void StaticMemoPut(const void* result, const char* tech, const VsStatic& st) {
  if (!g_staticMemo) {
    g_staticMemo = new (std::nothrow) StaticMemoEntry[kStaticMemo];
    if (!g_staticMemo) return;
  }
  if (strlen(tech) >= sizeof(StaticMemoEntry::tech)) return;
  if (g_staticMemoUsed >= kStaticMemo * 3 / 4) {
    for (size_t i = 0; i < kStaticMemo; ++i) g_staticMemo[i] = StaticMemoEntry();
    g_staticMemoUsed = 0;
  }
  size_t i = StaticMemoHash(result, tech);
  for (size_t p = 0; p < kStaticMemo; ++p, i = (i + 1) & (kStaticMemo - 1)) {
    StaticMemoEntry& e = g_staticMemo[i];
    if (e.result == result && strcmp(e.tech, tech) == 0) return;
    if (e.result) continue;
    e.result = result;
    strcpy_s(e.tech, tech);
    e.st = st;
    ++g_staticMemoUsed;
    return;
  }
}

struct BackoffEntry {
  void* shader = nullptr;
  uint64_t tech = 0;
  uint32_t flags = 0, scope = 0;
  void* effect = nullptr;
  void* techBegin = nullptr;
  uint32_t fails = 0;  // probes in a row that learnt nothing (0: learnt since)
  uint32_t until = 0;  // the render entry from which it is probed again
};
constexpr size_t kBackoff = 1024;          // power of two; cleared when 3/4 full (only costs probes again)
constexpr uint32_t kBackoffFree = 2;       // failures in a row probed again at once (transients)
// The waits are 2^n + 1 render entries (3, 5, 9, ... 257): a key conclusive only at some phase of a period P (a
// draw-history pattern) is not missed for ever by waits that stay in step with it, as powers of two would with
// P = 4 or 16; 257 is prime, so at the longest wait every phase of any P < 257 comes round within P probes.
constexpr uint32_t kBackoffMax = 257;      // the longest wait, render entries
BackoffEntry* g_backoff = nullptr;
uint32_t g_backoffUsed = 0;

BackoffEntry* BackoffFind(const ProbeIn& in, uint32_t flags, bool add) {
  if (!g_backoff) {
    if (!add) return nullptr;
    g_backoff = new (std::nothrow) BackoffEntry[kBackoff];
    if (!g_backoff) return nullptr;
  }
  if (add && g_backoffUsed >= kBackoff * 3 / 4) {
    for (size_t i = 0; i < kBackoff; ++i) g_backoff[i] = BackoffEntry();
    g_backoffUsed = 0;
    g_backoffKeys.store(0, std::memory_order_relaxed);
  }
  size_t i = KeyHash(in.shader, in.tech, ScopedFlags(flags, in.scope)) & (kBackoff - 1);
  for (size_t p = 0; p < kBackoff; ++p, i = (i + 1) & (kBackoff - 1)) {
    BackoffEntry& e = g_backoff[i];
    if (!e.shader) {
      if (!add) return nullptr;
      e.shader = in.shader;
      e.tech = in.tech;
      e.flags = flags;
      e.scope = in.scope;
      e.effect = in.effect;
      e.techBegin = in.techBegin;
      ++g_backoffUsed;
      return &e;
    }
    if (e.shader == in.shader && e.tech == in.tech && e.flags == flags && e.scope == in.scope &&
        e.effect == in.effect && e.techBegin == in.techBegin)
      return &e;
  }
  return nullptr;
}
// The key (no GbKey yet) waits out a back-off at render entry `now`.
bool BackoffWaiting(const ProbeIn& in, uint32_t flags, uint32_t now) {
  const BackoffEntry* e = BackoffFind(in, flags, false);
  return e && e->fails > kBackoffFree && static_cast<int32_t>(e->until - now) > 0;
}
// A probe of the key (no GbKey before it) at render entry `now`: learnt something (published) or not.
void BackoffNote(const ProbeIn& in, uint32_t flags, uint32_t now, bool learnt) {
  BackoffEntry* e = BackoffFind(in, flags, !learnt);
  if (!e) return;
  if (learnt) {
    if (e->fails > kBackoffFree) g_backoffKeys.fetch_sub(1, std::memory_order_relaxed);
    e->fails = 0;
    return;
  }
  if (++e->fails <= kBackoffFree) return;
  if (e->fails == kBackoffFree + 1) g_backoffKeys.fetch_add(1, std::memory_order_relaxed);
  const uint32_t step = (std::min)(e->fails - kBackoffFree, 8u);
  e->until = now + (std::min)((1u << step) + 1, kBackoffMax);
}
// Both tables emptied (install, unload, the offline tests between fixtures).
void ResetProbeLean() {
  delete[] g_staticMemo;
  g_staticMemo = nullptr;
  g_staticMemoUsed = 0;
  delete[] g_backoff;
  g_backoff = nullptr;
  g_backoffUsed = 0;
  g_backoffKeys.store(0, std::memory_order_relaxed);
}

// Static facts of (shader, technique): reflection of shadow_inst's (b)
// G-buffer VS of pass 0 (render thread; kept per compile with kLeanVsMemo).
const char* StaticFor(uint8_t* shader, uint64_t tech, VsStatic& st) {
  st = VsStatic();
  const shadowinst::MapEntry* e = shadowinst::FindEntry(shader, tech, 0);
  if (!e || !e->result || e->kind != shadowinst::kKindGb) return st.why = "shadow inst has no G-buffer compile of the key";
  char name[64];
  if (!shrec::TechNameGuarded(shader, tech, name, sizeof(name))) return st.why = "technique name not readable";
  const bool memo = ProbeLean(kLeanVsMemo);
  if (memo)
    if (const VsStatic* m = StaticMemoFind(e->result, name)) {
      RtCount(g_vsMemoHits);
      st = *m;
      return st.why;
    }
  std::vector<uint8_t> code;
  std::string cbName;
  {
    std::lock_guard<std::mutex> lock(shadowinst::g_mutex);
    const shadowinst::KeyResult& r = *e->result;
    for (const shadowinst::TechVs& tv : r.techs) {
      if (tv.name != name || tv.passVs.empty()) continue;
      const int idx = tv.passVs[0];
      if (idx < 0 || static_cast<size_t>(idx) >= r.vs.size()) break;
      code = r.vs[idx].bytecode;
      cbName = r.vs[idx].diff.cbName;
      break;
    }
  }
  if (code.empty()) {
    st.why = "shadow inst has no VS of pass 0";
    if (memo) StaticMemoPut(e->result, name, st);
    return st.why;
  }
  if (cbName.empty()) cbName = "def_uniforms";
  RtCount(g_vsReflects);
  const char* why = AnalyseGbVs(shadowinst::g_compiler.reflect, code.data(), code.size(), cbName.c_str(), st);
  if (memo && !(why && strcmp(why, "D3DReflect failed") == 0)) StaticMemoPut(e->result, name, st);
  return why;
}
