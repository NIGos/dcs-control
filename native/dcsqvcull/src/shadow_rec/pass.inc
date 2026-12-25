// The pass: first caster, probe call, run, verified run, taking the job, the wrapper
// Part of shadow_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Render thread: the pass
// ---------------------------------------------------------------------------
enum : int { kPsNone = 0, kPsArmed, kPsExecuted, kPsStock, kPsStockRun };
struct PassCtx {
  int slot = 0;
  Job* job = nullptr;               // a built job whose snapshot is this pass's vector
  ID3D11CommandList* cl[kThreads] = {};  // armed: executed by the exec entry (primary's, then the helpers')
  int state = kPsNone;
  int reason = kPNoJob;
  bool first = false;
  bool captureDepth = false;
  int probesLeft = 0;
  size_t cursor = 0;
  uint32_t flags = 0;               // renderer+0xd4 at the first caster
  ID3D11Buffer* passB7 = nullptr;   // VS b7 at the first caster (identity only)
  void* pool[kSampSlots] = {};      // PS s5-s15 at the first caster (identity only)
  ID3D11Resource* depth = nullptr;  // captureDepth: reference
  uint64_t execNs = 0, replayNs = 0, executeNs = 0;
};
PassCtx* g_pass = nullptr;  // the recorded cascade's pass being drawn (render thread)

// [Model] ShadowRecorderNest: the pass's lists, in order, as one list (render
// thread); nullptr = execute them one by one (the deferred context failed:
// nesting stops for the session).
ID3D11CommandList* NestLists(ID3D11CommandList* const* cl, int n) {
  if (!g_nestCtx) {
    ID3D11Device* dev = nullptr;
    g_ctx->GetDevice(&dev);
    const HRESULT hr = dev ? dev->CreateDeferredContext(0, &g_nestCtx) : E_FAIL;
    SafeRel(dev);
    if (FAILED(hr) || !g_nestCtx) {
      g_nestCtx = nullptr;
      g_nestBroken = true;
      g_nestFails.fetch_add(1, std::memory_order_relaxed);
      Log("shadow recorder: nested lists off for this session (CreateDeferredContext 0x%08lx)",
          static_cast<unsigned long>(hr));
      return nullptr;
    }
  }
  for (int i = 0; i < n; ++i)
    if (cl[i]) g_nestCtx->ExecuteCommandList(cl[i], FALSE);
  ID3D11CommandList* out = nullptr;
  const HRESULT hr = g_nestCtx->FinishCommandList(FALSE, &out);
  if (FAILED(hr) || !out) {
    SafeRel(out);
    g_nestBroken = true;  // its context is not used again
    g_nestFails.fetch_add(1, std::memory_order_relaxed);
    Log("shadow recorder: nested lists off for this session (FinishCommandList 0x%08lx); lists run one by one",
        static_cast<unsigned long>(hr));
    return nullptr;
  }
  return out;
}

// At the first entry of the loop (the exec entry when armed, else the first
// ShadowMapRenderable caster): DCS's frame buffer, clear and binder have run.
void FirstCaster(PassCtx& pc) {
  pc.first = true;
  Casc& cs = g_casc[pc.slot];
  Target t;
  ReadTarget(g_ctx, t);
  pc.flags = t.flags;
  pc.passB7 = t.b7;
  for (UINT q = 0; q < kSampSlots; ++q) pc.pool[q] = t.pool[q];
  LearnTarget(pc.slot, t);
  if (pc.captureDepth && t.dsv) t.dsv->GetResource(&pc.depth);
  if (!t.b7 || !t.rendererOk || (t.dbg & kDbgBits)) pc.probesLeft = 0;
  if (pc.state == kPsArmed) {
    const int64_t t0 = defrec::Qpc();
    int why = CheckTarget(cs, *pc.job, t);
    if (!why && pc.job->vt23Count) {
      uint32_t replays = 0;
      why = ReplayAndCheckGuarded(*pc.job, &replays);
      cs.st.vt23 += replays;
    }
    pc.replayNs = NsSince(t0);
    if (why) {
      pc.state = kPsStock;
      pc.reason = why;
    } else if (uint32_t rt = 0; !ReplayRtGuarded(*pc.job, &rt)) {
      pc.state = kPsStock;  // DCS's own draws replay nothing more: the fault was before any mip generation
      pc.reason = kPTexture;
      g_faults++;
    } else {
      g_rtReplays += rt;
      g_ctx->CopyResource(cs.b7, t.b7);
      const int64_t e0 = defrec::Qpc();
      const int lists = ListCount(pc.cl, kThreads);
      ID3D11CommandList* nested =
          ShouldNest(NestWanted(g_nest.load(std::memory_order_relaxed), g_nestForce.load(std::memory_order_relaxed)),
                     lists, g_nestBroken)
              ? NestLists(pc.cl, kThreads)
              : nullptr;
      if (nested) {
        g_nestNs.fetch_add(NsSince(e0), std::memory_order_relaxed);
        const defrec::OwnedWritesEcl owned;  // the lists write tagged buffers only (deferred_rec.h List writes)
        g_ctx->ExecuteCommandList(nested, TRUE);
        nested->Release();
        g_nestPasses.fetch_add(1, std::memory_order_relaxed);
        g_nestLists.fetch_add(static_cast<uint64_t>(lists), std::memory_order_relaxed);
      } else {
        const defrec::OwnedWritesEcl owned;  // the lists write tagged buffers only (deferred_rec.h List writes)
        for (ID3D11CommandList* l : pc.cl)
          if (l) g_ctx->ExecuteCommandList(l, TRUE);
      }
      sfilt::NotifyEcl(g_ctx);  // d3d11 toggled the context table's draw / update entries (in-pass hooks repair)
      pc.executeNs = NsSince(e0);
      if (sfilt::Live()) sfilt::g_sh.ForgetAll();  // restored exactly, but the filter's shadow is cheap to rebuild
      pc.state = kPsExecuted;
      pc.reason = kPExecuted;
    }
    pc.execNs = NsSince(t0);
  }
  ReleaseTarget(t);
}

uint64_t __fastcall ExecVt1(void* self, void* ctx) {
  PassCtx* pc = g_pass;
  if (!pc || GetCurrentThreadId() != g_renderTid || static_cast<ExecObj*>(self)->slot != pc->slot) return 0;
  if (!pc->first) FirstCaster(*pc);
  if (pc->state != kPsExecuted && pc->job) {
    // The list did not run: DCS draws the recorded casters here, through
    // their own vt[1] (our override passes them on: the pass is stock).
    if (pc->state == kPsArmed) {
      pc->state = kPsStock;
      pc->reason = kPNoCaster;
    }
    // These calls come before the residual casters (exec entry first) but
    // name casters anywhere in the vector: the forward-only cursors (ours and
    // shadow batching's FindSlot) must not move past them, or a residual
    // batching member above the highest recorded index would be skipped
    // while its leader below it drew alone.
    shadowbatch::Plan* bp = (shadowbatch::g_planActive && shadowbatch::g_batching) ? shadowbatch::g_cur : nullptr;
    const size_t bpCursor = bp ? bp->cursor : 0;
    const size_t pcCursor = pc->cursor;
    const Job& j = *pc->job;
    for (uint32_t r = 0; r < j.recCount; ++r) {
      if (!j.recs[r].alive) continue;
      void* c = j.snap[j.recs[r].caster];
      (*reinterpret_cast<Vt1Fn**>(c))[1](c, ctx);
    }
    if (bp && shadowbatch::g_cur == bp) bp->cursor = bpCursor;
    if (g_pass == pc) pc->cursor = pcCursor;
  }
  return 0;
}

int64_t Locate(PassCtx& pc, void* self) {
  const Job& j = *pc.job;
  for (size_t k = pc.cursor; k < j.n; ++k)
    if (j.snap[k] == self) {
      pc.cursor = k + 1;
      return static_cast<int64_t>(k);
    }
  return -1;
}

// ---- Probe call ----
Capture g_cap;            // render thread, during one probe call
const KeyStatic* g_capSt = nullptr;

void DrawAfter(void*, int, void* shader, int prim, int a4, int a5, int instances) {
  Capture& c = g_cap;
  if (c.draws++) return;
  if (shader) ReadStreamsGuarded(static_cast<const uint8_t*>(shader), c);
  c.prim = prim;
  c.a4 = a4;
  c.a5 = a5;
  c.instances = instances;
  c.rendererOk = ReadRenderer(&c.flags, &c.dbg);
  CaptureState(g_ctx, g_capSt->cbSlot, g_capSt->sbSlot, c);
}

bool ReadProbeInRaw(void* self, ProbeIn& in) {
  __try {
    in.item = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(self) + 0x10);
    in.mat = *reinterpret_cast<uint8_t**>(in.item + 0x10);
    in.shader = *reinterpret_cast<uint8_t**>(in.mat + 0x30);
    if (!in.shader) return false;
    in.tech = shadowbatch::TechOf(in.mat);
    in.mesh = *reinterpret_cast<uint8_t**>(in.item + 0xc0);
    in.page = *reinterpret_cast<uint32_t*>(in.item + 0xd0);
    in.effect = *reinterpret_cast<void**>(in.shader + 0x50);
    in.techBegin = *reinterpret_cast<void**>(in.shader + 0xb0);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// The VS of pass 0 of the technique as the FX pass block holds it (what
// Apply binds; LeaderRaw reads the same).
void* FxPassVsGuarded(uint8_t* shader, uint64_t tech) {
  __try {
    auto* techBegin = *reinterpret_cast<uint8_t**>(shader + 0xb0);
    auto* techEnd = *reinterpret_cast<uint8_t**>(shader + 0xb8);
    // Range-checked as in FxStageDepsRaw: an out-of-range technique could
    // read a function pointer from unrelated memory and call it (SEH only
    // catches the cases that fault).
    if (!techBegin || tech < 1 || tech > static_cast<uint64_t>((techEnd - techBegin) / 0x50)) return nullptr;
    auto* techObj = *reinterpret_cast<uint8_t**>(techBegin + (tech - 1) * 0x50 + 0x20);
    using PassFn = uint8_t*(__fastcall*)(void*, uint32_t);
    auto* fxpass = (*reinterpret_cast<PassFn**>(techObj))[7](techObj, 0);
    if (!fxpass) return nullptr;
    auto* vsBlock = *reinterpret_cast<uint8_t**>(fxpass + 0xc0);
    return *reinterpret_cast<void**>(vsBlock + 0x18);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return nullptr;
  }
}

// The slots FX Apply binds for one stage of the technique's pass 0: the
// effect runtime's shader block (dx11backend ApplyShaderBlock 0x68470 [V]):
// +0x18 the D3D shader, +0x20/+0x28 constant-buffer dependencies, +0x30/+0x38
// sampler dependencies, each {u32 first slot, u32 count, FX pointers, D3D
// objects set} with stride 0x20; pass block +0xc0 VS, +0xc8 PS [V
// LeaderRaw, R17]. Checked against the probe: the block's shader is the bound
// one and every sampler dependency's object is the one bound at its slot.
struct FxDeps {
  bool ok = false;
  uint32_t samp = 0, cb = 0;
};
FxDeps FxStageDepsRaw(uint8_t* shader, uint64_t tech, int stage, const void* bound,
                      ID3D11SamplerState* const* boundSamp) {
  FxDeps d;
  auto* techBegin = *reinterpret_cast<uint8_t**>(shader + 0xb0);
  auto* techEnd = *reinterpret_cast<uint8_t**>(shader + 0xb8);
  if (!techBegin || tech < 1 || tech > static_cast<uint64_t>((techEnd - techBegin) / 0x50)) return d;
  auto* techObj = *reinterpret_cast<uint8_t**>(techBegin + (tech - 1) * 0x50 + 0x20);
  using PassFn = uint8_t*(__fastcall*)(void*, uint32_t);
  auto* fxpass = (*reinterpret_cast<PassFn**>(techObj))[7](techObj, 0);
  if (!fxpass) return d;
  const uint8_t* block = *reinterpret_cast<uint8_t* const*>(fxpass + 0xc0 + 8 * stage);
  if (!block || *reinterpret_cast<void* const*>(block + 0x18) != bound) return d;
  const uint32_t cbN = *reinterpret_cast<const uint32_t*>(block + 0x20);
  const uint8_t* cbDeps = *reinterpret_cast<uint8_t* const*>(block + 0x28);
  const uint32_t sN = *reinterpret_cast<const uint32_t*>(block + 0x30);
  const uint8_t* sDeps = *reinterpret_cast<uint8_t* const*>(block + 0x38);
  if (cbN > kCbSlots || sN > kSampSlots || (cbN && !cbDeps) || (sN && !sDeps)) return d;
  for (uint32_t k = 0; k < cbN; ++k) {
    const uint32_t first = *reinterpret_cast<const uint32_t*>(cbDeps + k * 0x20);
    const uint32_t n = *reinterpret_cast<const uint32_t*>(cbDeps + k * 0x20 + 4);
    if (first + n > kCbSlots) return d;
    for (uint32_t q = 0; q < n; ++q) d.cb |= 1u << (first + q);
  }
  for (uint32_t k = 0; k < sN; ++k) {
    const uint32_t first = *reinterpret_cast<const uint32_t*>(sDeps + k * 0x20);
    const uint32_t n = *reinterpret_cast<const uint32_t*>(sDeps + k * 0x20 + 4);
    auto* objs = *reinterpret_cast<ID3D11SamplerState* const* const*>(sDeps + k * 0x20 + 0x10);
    if (first + n > kSampSlots || (n && !objs)) return d;
    for (uint32_t q = 0; q < n; ++q) {
      if (boundSamp && objs[q] != boundSamp[first + q]) return d;
      d.samp |= 1u << (first + q);
    }
  }
  d.ok = true;
  return d;
}

FxDeps FxStageDepsGuarded(uint8_t* shader, uint64_t tech, int stage, const void* bound,
                          ID3D11SamplerState* const* boundSamp) {
  __try {
    return FxStageDepsRaw(shader, tech, stage, bound, boundSamp);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return FxDeps();
  }
}

bool TechNameGuarded(uint8_t* shader, uint64_t tech, char* out, size_t cap) {
  __try {
    const char* n = shadowtex::TechName(shader, tech);
    size_t i = 0;
    for (; i + 1 < cap && n[i]; ++i) out[i] = n[i];
    out[i] = 0;
    return i > 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Static facts of (shader, technique): reflection of shadow_inst's (b) VS of
// pass 0 (render thread, once per key).
const char* StaticForBody(uint8_t* shader, uint64_t tech, KeyStatic& st) {
  st = KeyStatic();
  const shadowinst::MapEntry* e = shadowinst::FindEntry(shader, tech, 0);
  if (!e || !e->result) return st.why = "shadow inst has no compile of the key";
  char name[64];
  if (!TechNameGuarded(shader, tech, name, sizeof(name))) return st.why = "technique name not readable";
  std::vector<uint8_t> code;
  std::string cbName;
  UINT psoOff = 0;
  {
    std::lock_guard<std::mutex> lock(shadowinst::g_mutex);
    const shadowinst::KeyResult& r = *e->result;
    for (const shadowinst::TechVs& tv : r.techs) {
      if (tv.name != name || tv.passVs.empty()) continue;
      const int idx = tv.passVs[0];
      if (idx < 0 || static_cast<size_t>(idx) >= r.vs.size()) break;
      code = r.vs[idx].bytecode;
      cbName = r.vs[idx].diff.cbName;
      psoOff = r.vs[idx].diff.cbOffset;
      break;
    }
  }
  if (code.empty()) return st.why = "shadow inst has no VS of pass 0";
  return AnalyseVs(shadowinst::g_compiler.reflect, code.data(), code.size(), cbName.c_str(), psoOff, st);
}

// Every resource name the technique's passes bind (shadow_inst's (a) RDEF of
// every stage) must be the material's buffer, the per-view buffer,
// sbPositions, one of the material's texture records, or a sampler (DCS's
// samplers11.hlsl names: g...Sampler); else the PS may read something no
// probe can map. Render thread.
bool NameIsMaterialTexture(uint8_t* mat, uint8_t* shader, const char* name) {
  const uint8_t* recs = *reinterpret_cast<uint8_t**>(shader + 0xc8);
  const uint8_t* recEnd = *reinterpret_cast<uint8_t**>(shader + 0xd0);
  const int64_t nrec = recs && recEnd > recs ? (recEnd - recs) / 0x50 : 0;
  const uint32_t n = ngb::TexN(mat);
  for (uint32_t i = 0; i < n && i < 32; ++i) {
    const int64_t h = ngb::Tex(mat)[i];
    if (h < 0 || h >= nrec) continue;
    const char* rn = *reinterpret_cast<const char* const*>(recs + h * 0x50 + 0x30);
    if (rn && shadowtex::NameRefers(rn, name)) return true;
  }
  return false;
}

bool NameIsMaterialTextureGuarded(uint8_t* mat, uint8_t* shader, const char* name) {
  __try {
    return NameIsMaterialTexture(mat, shader, name);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

const char* NamesCheckBody(uint8_t* mat, uint8_t* shader, uint64_t tech, const KeyStatic& st) {
  const shadowinst::MapEntry* e = shadowinst::FindEntry(shader, tech, 0);
  char techName[64];
  if (!e || !e->result || !TechNameGuarded(shader, tech, techName, sizeof(techName)))
    return "the pass's read names are not known";
  std::vector<std::string> names;
  {
    std::lock_guard<std::mutex> lock(shadowinst::g_mutex);
    for (const shadowinst::TechReads& r : e->result->reads)
      if (r.name == techName && r.ok) names = r.bound;
  }
  if (names.empty()) return "the pass's read names are not known";
  for (const std::string& n : names) {
    if (n == "def_uniforms" || n == "sbPositions" || n == "qvInstOffsets" || (st.b7Name[0] && n == st.b7Name)) continue;
    if (n.find("Sampler") != std::string::npos || n.find("sampler") != std::string::npos) continue;
    if (!NameIsMaterialTextureGuarded(mat, shader, n.c_str())) return "the pass reads a resource that is no material texture, CB, sbPositions or sampler";
  }
  return nullptr;
}

// Render-thread entries of the two above: they copy vectors and strings, and
// a std::bad_alloc must not unwind into DCS's caster loop (the probe then
// treats the key as not known, as for any other missing fact).
const char* StaticFor(uint8_t* shader, uint64_t tech, KeyStatic& st) {
  try {
    return StaticForBody(shader, tech, st);
  } catch (...) {
    st = KeyStatic();
    return st.why = "out of memory";
  }
}
const char* NamesCheck(uint8_t* mat, uint8_t* shader, uint64_t tech, const KeyStatic& st) {
  try {
    return NamesCheckBody(mat, shader, tech, st);
  } catch (...) {
    return "out of memory";
  }
}

// DCS's own draw of the caster, read back right after its D3D draw. Every
// change to DCS state is undone in the __finally. Plain (no unwinding objects).
bool ProbeCallRaw(void* self, void* ctx, uint64_t* ret) {
  bool vt = false;
  __try {
    shadowbatch::t_after = &DrawAfter;
    *shadowbatch::g_rendererObj = shadowbatch::g_myVtbl;
    vt = true;
    *ret = instcount::g_orig(self, ctx);
  } __finally {
    if (vt) *shadowbatch::g_rendererObj = shadowbatch::g_rendererVtbl;
    shadowbatch::t_after = nullptr;
  }
  return true;
}

bool ProbeCall(void* self, void* ctx, uint64_t* ret) {
  __try {
    return ProbeCallRaw(self, ctx, ret);
  } __except (shadowbatch::AvFilter(GetExceptionCode())) {
    g_faults++;
    Disable("access violation in a probed caster draw");
    *ret = 0;
    return true;
  }
}

const shadowtex::MaskEntry* MaskForMat(uint8_t* mat);

// Probes the caster when its key or mesh is still unknown: true = drawn here
// (DCS's own draw), false = not probed (the caller draws it as usual).
bool TryProbe(PassCtx& pc, void* self, void* ctx, uint64_t* ret) {
  ProbeIn in;
  if (!ReadProbeInRaw(self, in)) return false;
  const KeyEntry* k = FindKey(g_tab, in.shader, in.tech, pc.flags, in.effect, in.techBegin);
  if (k && k->state.load() <= 0) return false;
  if (!k && KeyCooling(g_tab, in.shader, in.tech, pc.flags, in.effect, in.techBegin, g_entryGen, false)) return false;
  if (k) {
    // Already learned, unless the object at the address is another mesh now
    // (and was not relearnt lately).
    const MeshEntry* m = FindMesh(g_tab, in.mesh, in.shader, in.tech, in.effect, in.techBegin);
    if (m && (LiveMeshSameGuarded(in.mesh, *m) ||
              MeshCooling(g_tab, in.mesh, in.shader, in.tech, in.effect, in.techBegin, g_entryGen)))
      return false;
  }
  const bool textured = instcount::IsTextured(in.mat);
  const shadowtex::MaskEntry* mask = textured ? MaskForMat(in.mat) : nullptr;
  if (textured && !mask) return false;  // its read sets are not known now: probe it later
  KeyStatic st;
  if (k) {
    st = k->st;
  } else if (StaticFor(in.shader, in.tech, st)) {
    // Not recordable whatever the draw binds: published without a probe.
    Capture none;
    none.flags = pc.flags;
    ProcessProbe(g_tab, in, st, ProbeFacts(), none);
    return false;
  }
  ProbeFacts f;
  f.dcsVs = FxPassVsGuarded(in.shader, in.tech);
  const shadowinst::MapEntry* me = shadowinst::FindEntry(in.shader, in.tech, 0);
  if (!me || me->dcsVs != f.dcsVs) f.dcsVs = nullptr;
  f.passB7 = pc.passB7;
  f.pageSrv = PageSrvGuarded(g_env, in.page);
  f.meshWhy = ReadMeshGuarded(in.mesh, f.mesh);
  if (*shadowbatch::g_rendererApi != static_cast<void*>(shadowbatch::g_rendererObj) ||
      *shadowbatch::g_rendererObj != static_cast<void*>(shadowbatch::g_rendererVtbl))
    return false;
  // A batching leader is drawn alone (its group falls back: the members draw
  // themselves, batching's own fallback path); members are never probed.
  shadowbatch::Slot* s = nullptr;
  if (shadowbatch::g_planActive && shadowbatch::g_batching && shadowbatch::g_cur) {
    s = shadowbatch::PeekSlot(*shadowbatch::g_cur, self);
    if (s && s->role == shadowbatch::kMember) return false;
    if (s && s->role != shadowbatch::kLeader) s = nullptr;
  }
  if (s) {
    shadowbatch::g_cur->groupFailed[s->group] = 1;
    g_probeLeaders++;
  }
  g_cap = Capture();
  g_capSt = &st;
  ProbeCall(self, ctx, ret);
  // After the draw (render thread): the read sets' views slot 26 bound, and
  // the pass's read names (keys with a PS).
  if (mask) ReadSetsGuarded(g_env.tex, in, *mask, f);
  if (g_cap.ps) f.namesWhy = NamesCheck(in.mat, in.shader, in.tech, st);
  if (g_cap.ps) {
    const FxDeps d = FxStageDepsGuarded(in.shader, in.tech, 1, g_cap.ps, g_cap.psSamp);
    f.depsOk = d.ok;
    if (d.ok) f.psSampDeps = d.samp, f.psCbDeps = d.cb;
  }
  // The lists bind the pass's pool at s5-s15: a PS draw that sees other
  // samplers there (an FX dependency on a pool slot, or the pool rebound) is
  // not learnt from; probed again later.
  const bool poolOk = !g_cap.ps || (pc.first && PoolSame(reinterpret_cast<void* const*>(g_cap.psSamp), pc.pool));
  if (g_cap.draws != 1 || !g_cap.rendererOk || (g_cap.dbg & kDbgBits)) {
    g_probeOdd++;
  } else if (!poolOk) {
    if (g_probePool++ < 8)
      Log("shadow recorder: probe of shader %p technique 0x%llx: PS sampler pool slots differ from the pass's "
          "(first caster %s); not learnt",
          static_cast<void*>(in.shader), static_cast<unsigned long long>(in.tech), pc.first ? "seen" : "not seen");
  } else if (!g_disabled.load()) {
    ProcessProbe(g_tab, in, st, f, g_cap, g_entryGen);
  }
  ReleaseCapture(g_cap);
  g_capSt = nullptr;
  g_probes++;
  --pc.probesLeft;
  return true;
}

bool Override(void* self, void* ctx, uint64_t* ret) {
  PassCtx* pc = g_pass;
  if (pc && GetCurrentThreadId() == g_renderTid) {
    if (!pc->first) FirstCaster(*pc);
    if (pc->probesLeft > 0 && pc->job) {
      const int64_t k = Locate(*pc, self);
      if (k >= 0 && pc->job->want[k] && TryProbe(*pc, self, ctx, ret)) return true;
    }
  }
  if (instcount::OverrideFn p = g_prevOverride) return p(self, ctx, ret);
  return false;
}

void PrevWrap(void* pass, void* ctx, shadowpass::ExecFn orig) {
  if (shadowpass::WrapFn p = g_prevWrap)
    p(pass, ctx, orig);
  else
    orig(pass, ctx);
}

// S6: DCS's loop runs over [exec entry, residual casters]. The cascade's
// vector descriptor is swapped for the call and restored in the __finally;
// shadow batching planned on the original before this (it calls `orig` after
// its own planning). Plain (no unwinding objects).
struct Swap {
  shadowpass::ExecFn orig;
  void** vec;
  Job* job;
};
Swap g_swap;  // render thread, for the call

void __fastcall SwapOrigRaw(void* pass, void* ctx) {
  void** vec = g_swap.vec;
  void* b0 = vec[0];
  void* e0 = vec[1];
  bool swapped = false;
  __try {
    vec[0] = g_swap.job->swapList;
    vec[1] = g_swap.job->swapList + g_swap.job->swapCount;
    swapped = true;
    g_swap.orig(pass, ctx);
  } __finally {
    if (swapped) {
      vec[0] = b0;
      vec[1] = e0;
    }
  }
}

void RunPass(PassCtx& pc, void* pass, void* ctx, shadowpass::ExecFn orig, void** vec) {
  g_pass = &pc;
  if (pc.state == kPsArmed) {
    g_swap = {orig, vec, pc.job};
    PrevWrap(pass, ctx, &SwapOrigRaw);
  } else {
    PrevWrap(pass, ctx, orig);
  }
  g_pass = nullptr;
  if (pc.state == kPsArmed) {
    pc.state = kPsStock;
    pc.reason = kPNoCaster;
  }
  if (pc.state == kPsExecuted) {
    const int64_t t0 = defrec::Qpc();
    if (!RestoreMatsGuarded(*pc.job)) {
      g_faults++;
      Disable("access violation restoring the materials' posStructOffset");
    }
    g_casc[pc.slot].st.restoreNs += NsSince(t0);
  }
}

// Stock run, then recorded run, same frame; depth compared texel for texel.
void VerifyPass(PassCtx& pc, void* pass, void* ctx, shadowpass::ExecFn orig, void** vec) {
  Stat& st = g_casc[pc.slot].st;
  PassCtx a = pc;
  a.state = kPsStockRun;
  for (auto*& l : a.cl) l = nullptr;  // pc's (released by WrapTarget)
  a.captureDepth = true;
  a.probesLeft = 0;
  RunPass(a, pass, ctx, orig, vec);
  ID3D11Texture2D* sa = a.depth ? shadowbatch::CopyToStaging(a.depth) : nullptr;
  SafeRel(a.depth);
  PassCtx b = pc;
  b.captureDepth = true;
  b.probesLeft = 0;
  RunPass(b, pass, ctx, orig, vec);
  ID3D11Texture2D* sb = b.depth ? shadowbatch::CopyToStaging(b.depth) : nullptr;
  SafeRel(b.depth);
  if (b.state == kPsExecuted && sa && sb) {
    uint64_t texels = 0;
    const int64_t bad = shadowbatch::CompareGuarded(sa, sb, &texels);
    st.verifyPasses++;
    st.verifyTexels += texels;
    if (bad < 0) st.verifyErrors++;
    if (bad > 0) {
      st.verifyMismatch++;
      st.verifyBadTexels += static_cast<uint64_t>(bad);
      Disable("depth differs between the stock and the recorded cascade");
    }
  } else {
    st.verifySkipped++;
  }
  SafeRel(sa);
  SafeRel(sb);
  pc.state = b.state;
  pc.reason = b.reason;
  pc.execNs = b.execNs;
}

int CascadeOfGuarded(void* pass) {
  __try {
    return *reinterpret_cast<int32_t*>(static_cast<uint8_t*>(pass) + 0x60);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}

// The job's texture snapshot, once its keys are final (render thread).
void SnapshotIfReady(int s, bool late) {
  Casc& cs = g_casc[s];
  if (!cs.armed || !cs.job) return;
  Job& j = *cs.job;
  if (j.startState.load(std::memory_order_acquire) != kStartRun || j.snapped ||
      !j.stageA.load(std::memory_order_acquire) || !j.needGo)
    return;
  TakeSnapshot(j);
  (late ? cs.st.snapLate : cs.st.snapEarly)++;
  if (!j.entryGen) cs.st.snapPre++;  // before this RenderGraph's entry (another graph's top-level pass)
  cs.st.snapKeys += j.texKeyCount;
}

// After every top-level render pass (pass_timing.h): the snapshots whose keys
// are ready, ahead of the cascades.
// Before and after every render pass, nested ones too (pass_timing.h): the
// snapshot of a job whose stage A just finished, without waiting for a
// top-level pass to end. One relaxed load when nothing is pending.
void EachPass() {
  if (!g_snapBell.load(std::memory_order_relaxed)) return;
  if (!g_renderTid || GetCurrentThreadId() != g_renderTid) return;
  // Counted before the check (as Wrap does): Shutdown sets g_shutdown and
  // then waits for g_inside == 0, so a call past the check is always waited for.
  g_inside.fetch_add(1);
  if (!Active()) {
    g_inside.fetch_sub(1);
    return;
  }
  uint32_t bits = g_snapBell.exchange(0, std::memory_order_acquire);
  while (bits) {
    unsigned long s;
    _BitScanForward(&s, bits);
    bits &= bits - 1;
    if (s < kSlots) SnapshotIfReady(static_cast<int>(s), false);
  }
  g_inside.fetch_sub(1);
}

bool RearmIfIdle(int s);

void AfterTopPass() {
  if (!g_renderTid || GetCurrentThreadId() != g_renderTid) return;
  ++g_topCount;
  g_inside.fetch_add(1);  // before the check: see EachPass
  if (!Active()) {
    g_inside.fetch_sub(1);
    return;
  }
  TryMaintain();  // the texture table, when no job holds its lock
  for (int s = 0; s < kSlots; ++s) {
    SnapshotIfReady(s, false);
    Casc& cs = g_casc[s];
    // Late for this entry's pass: armed again as soon as its workers finish.
    if (cs.job && cs.armed && cs.passGen == g_entryGen && cs.job->entryGen == g_entryGen && RearmIfIdle(s))
      cs.st.rearmLate++;
  }
  g_inside.fetch_sub(1);
}

// Waits up to `us` for worker w (spin; the budget is short). True when idle.
bool WaitWorkerUs(int w, double us) {
  const int64_t t0 = defrec::Qpc();
  const double k = defrec::QpcToUs();
  while (g_pool.Busy(w) && (defrec::Qpc() - t0) * k < us) _mm_pause();
  return !g_pool.Busy(w);
}

int64_t QpcNs(int64_t a, int64_t b) {
  return a && b ? static_cast<int64_t>((b - a) * defrec::QpcToUs() * 1000.0) : 0;
}

// Waits (within [Model] ShadowRecorderWaitUs) for this render entry's job of
// slot s, its snapshot taken first if still due; decides what the pass does
// with it. Not ready in time: the pass is drawn stock (counted late), the job
// finishes on its workers and is dropped. The helpers whose lists join the
// pass (Job::joined, final once the primary is idle) are waited for too;
// the others hold no list.
void TakeJob(PassCtx& pc, void** vec) {
  Casc& cs = g_casc[pc.slot];
  Stat& st = cs.st;
  Job& j = *cs.job;
  const int64_t t0 = defrec::Qpc();
  const double budget = static_cast<double>(g_waitUs.load());
  const double k = defrec::QpcToUs();
  auto left = [&] {
    const double spent = (defrec::Qpc() - t0) * k;
    return spent >= budget ? 0.0 : budget - spent;
  };
  if (!j.snapped) {  // keys not ready at the last top-level pass: wait for them here
    while (g_pool.Busy(pc.slot) && !j.stageA.load(std::memory_order_acquire) && (defrec::Qpc() - t0) * k < budget)
      _mm_pause();
    SnapshotIfReady(pc.slot, true);
  }
  bool ready = WaitWorkerUs(pc.slot, left());
  const uint32_t joined = ready ? j.joined.load(std::memory_order_acquire) : 0;
  for (int t = 1; ready && t < kThreads; ++t)
    if (((joined >> t) & 1) && !WaitWorkerUs(Wk(pc.slot, t), left())) {
      ready = false;
      st.helperLate++;
    }
  const uint64_t ns = NsSince(t0);
  st.waitNs += ns;
  NoteMax(st.waitMaxNs, ns);
  if (!ready) {
    pc.reason = kPLate;  // abandoned: the workers still own the job
    cs.lateMaint = true;
    cs.lateEntry = g_entryQpc;  // its timeline is read once the workers are idle
    cs.latePassQpc = t0;
    cs.boost = kBoostJobs;  // one more helper for the next jobs
    return;
  }
  ID3D11CommandList* cl[kThreads] = {};
  auto drop = [&] {
    for (auto*& l : cl) SafeRel(l);
  };
  cl[0] = g_pool.TakeList(pc.slot);
  bool lists = cl[0] != nullptr;
  for (int t = 1; t < kThreads; ++t) {
    const int h = Wk(pc.slot, t);
    if ((joined >> t) & 1) {
      cl[t] = g_pool.TakeList(h);
      lists = lists && cl[t] && j.th[t].drew;
    } else if (!g_pool.Busy(h)) {
      if (ID3D11CommandList* l = g_pool.TakeList(h)) l->Release();  // none expected: it took no chunk
    }
  }
  if (j.phase.load(std::memory_order_acquire) != kJobBuilt || j.chunkFail.load(std::memory_order_acquire)) {
    drop();
    pc.reason = kPFailed;
    return;
  }
  if (HeapRecycled(j)) g_recycledAtPass.fetch_add(1, std::memory_order_relaxed);  // diagnostic: expected 0
  st.jobsUsed++;
  st.buildNs += static_cast<uint64_t>(j.buildUs * 1000.0);
  st.commitNs += static_cast<uint64_t>(j.commitUs * 1000.0);
  st.resolveNs += static_cast<uint64_t>(j.resolveUs * 1000.0);
  st.helpersQueued += j.helpers;
  // Recording time proper (the worker's lastRecordUs also holds its waits for the start and the snapshot).
  if (cl[0]) st.recordNs += static_cast<uint64_t>((j.recordUs + g_pool.At(pc.slot).lastFinishUs) * 1000.0);
  for (int t = 1; t < kThreads; ++t)
    if (cl[t]) st.recordNs += static_cast<uint64_t>((j.th[t].recordUs + g_pool.At(Wk(pc.slot, t)).lastFinishUs) * 1000.0);
  st.preHelper += HelperReads(j);
  st.casterReads += j.n;
  // Timeline from the render entry.
  st.tlSamples++;
  st.early += j.startedEarly;
  st.tlPass += QpcNs(g_entryQpc, t0);
  st.tlStart += QpcNs(g_entryQpc, j.tStart);
  st.tlCommit += QpcNs(g_entryQpc, j.tCommit >= j.tStart ? j.tCommit : j.tStageA);
  st.tlStageA += QpcNs(g_entryQpc, j.tStageA);
  st.tlDone += QpcNs(g_entryQpc, j.tDone);
  st.tlP1 += QpcNs(g_entryQpc, j.tP1 >= j.tStart ? j.tP1 : j.tDone);
  st.tlTop += g_topCount;
  if (j.snapped && j.needGo) {
    st.tlSnapSamples++;
    st.tlSnap += QpcNs(g_entryQpc, j.tSnap);
  }
  if (joined) {
    st.tlHelperSamples++;
    st.tlHelper += QpcNs(g_entryQpc, HelpersDone(j));
  }
  // Ready with less than kTightMs to spare: one more helper for the next jobs.
  const int64_t done = HelpersDone(j) > j.tDone ? HelpersDone(j) : j.tDone;
  if (done && (t0 - done) * k < kTightMs * 1000.0) cs.boost = kBoostJobs;
  if (j.vec != vec || j.result != kBuildOk) {
    drop();
    pc.reason = j.result == kBuildOversize ? kPOversize : kPIdentity;
    return;
  }
  const int64_t c0 = defrec::Qpc();
  const int why = CheckJobGuarded(j);
  st.checkNs += NsSince(c0);
  if (why == kPIdentity) {
    drop();
    pc.reason = why;  // the snapshot is not this vector: no probes from it either
    return;
  }
  pc.job = &j;
  st.casters += j.n;
  for (int r = 0; r < kCasterReasons; ++r) st.casterReason[r] += j.reasons[r];
  if (why || !lists || j.chunkFail.load(std::memory_order_acquire)) {
    drop();
    pc.reason = why ? why : j.recorded ? kPFailed : kPNothing;
    return;
  }
  for (int t = 0; t < kThreads; ++t) pc.cl[t] = cl[t];
  pc.state = kPsArmed;
}

void LearnCascade(int s, void** vec, void* ctx) {
  void* rg = nullptr;
  uint32_t idx = 0;
  bool ok = false;
  __try {
    ok = shadowbatch::LearnRaw(vec, ctx, &rg, &idx);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    ok = false;
  }
  Learned& l = g_casc[s].learn;
  if (ok) {
    l.cascade = true;
    l.rg = rg;
    l.idx = idx;
  }
}

bool Arm(int s);

// Slot s's job served this entry's pass (or was late for it): once its
// workers are idle, its leftovers are released and the next frame's job is
// armed, so the sort hook can start it early. Render thread.
// The slot's lists nobody took (a late job's), released (its workers idle).
void DropLists(int s) {
  for (int t = 0; t < kThreads; ++t)
    if (ID3D11CommandList* l = g_pool.TakeList(Wk(s, t))) l->Release();
}

bool RearmIfIdle(int s) {
  Casc& cs = g_casc[s];
  if (SlotBusy(s)) return false;
  DropLists(s);
  ReleaseSnapshot(*cs.job);  // the executed lists hold their own references
  cs.armed = false;
  return Arm(s);
}

// Small RT 2, kSr2ClRelease (config.inc): a recorder pass's lists at its end (render thread; gb_rec.h WrapSlot too).
// With the bit clear they go to deferred_rec.h's retire queue (a pool worker releases them after its next job), else,
// or when the queue refuses them, one Release each here as before. cl is nulled either way and never read again by
// the pass. [D3D] SmallRt2Timing: the loop's TSC ticks, passes and lists (one writer, the render thread).
void ReleasePassLists(ID3D11CommandList** cl, int n) {
  const bool timing = srt2::Timing();
  const uint64_t t0 = timing ? __rdtsc() : 0;
  const int lists = timing ? defrec::CountLists(cl, n) : 0;
  if (!SmallRt(kSr2ClRelease) || !defrec::Retire(cl, n))
    for (int i = 0; i < n; ++i) SafeRel(cl[i]);
  if (timing) {
    srt2::Bump(srt2::g_clTicks, __rdtsc() - t0);
    srt2::Bump(srt2::g_clPasses);
    srt2::Bump(srt2::g_clLists, static_cast<uint64_t>(lists));
  }
}

void WrapTarget(int s, void* pass, void* ctx, shadowpass::ExecFn orig) {
  void** vec = shadowpass::CasterVector(pass, ctx);
  if (!vec) return PrevWrap(pass, ctx, orig);
  Casc& cs = g_casc[s];
  LearnCascade(s, vec, ctx);
  cs.st.passes++;
  PassCtx pc;
  pc.slot = s;
  Job& job = *cs.job;
  const bool mine = cs.armed && job.entryGen && job.entryGen == g_entryGen;
  if (mine) TakeJob(pc, vec);
  pc.probesLeft = pc.job && pc.job->wantCount ? kProbesPerPass : 0;
  if (g_verify.load(std::memory_order_relaxed) && pc.state == kPsArmed)
    VerifyPass(pc, pass, ctx, orig, vec);
  else
    RunPass(pc, pass, ctx, orig, vec);
  ReleasePassLists(pc.cl, kThreads);  // small RT 2 (kSr2ClRelease): handed to a pool worker
  if (pc.state == kPsExecuted) {
    const Job& j = *pc.job;
    cs.st.recorded += j.recorded;
    cs.st.textured += j.texRecorded;
    cs.st.cbBytes += j.cbBytes + HelperCbBytes(j);
    cs.st.draws += j.draws;
    cs.st.drawsHelper += HelperDraws(j);
    cs.st.groups += j.groupCount;
    cs.st.splitJobs += j.joined.load(std::memory_order_relaxed) != 0;
    cs.st.execNs += pc.execNs;
    cs.st.replayNs += pc.replayNs;
    cs.st.executeNs += pc.executeNs;
  }
  cs.st.passReason[pc.state == kPsExecuted ? kPExecuted : pc.reason]++;
  if (pc.state == kPsExecuted) g_workPasses.fetch_add(1, std::memory_order_relaxed);
  if (mine && job.resolved && !SlotBusy(s)) QueueMaint(job);
  TryMaintain();
  // Consumed: arm the next frame's job now, so the sort hook can start it as
  // soon as its vector is final. A late job stays armed (dropped at the next
  // render entry once its workers are idle).
  cs.passGen = g_entryGen;
  g_lastPassQpc = defrec::Qpc();
  if (mine) RearmIfIdle(s);
}

void Wrap(void* pass, void* ctx, shadowpass::ExecFn orig) {
  g_inside.fetch_add(1);
  if (Active() && g_pool.Disabled()) Disable("worker fault (see the deferred rec line above)");
  if (!Active()) {
    PrevWrap(pass, ctx, orig);
  } else {
    if (!g_renderTid) g_renderTid = GetCurrentThreadId();
    const int c = CascadeOfGuarded(pass);
    if (GetCurrentThreadId() != g_renderTid || !InScope(g_scope.load(), c) || !g_casc[c].job)
      PrevWrap(pass, ctx, orig);
    else
      WrapTarget(c, pass, ctx, orig);
  }
  g_inside.fetch_sub(1);
}
