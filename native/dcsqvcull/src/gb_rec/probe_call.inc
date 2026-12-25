// The probe call and the state dump ([Suite] GBufferRecStateDump)
// Part of gb_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---- Probe call ----
shrec::Capture g_cap;  // render thread, during one probe call
Extra g_extra;
const VsStatic* g_capSt = nullptr;

// ---- State dump ([Suite] GBufferRecStateDump=1, for tools/fx_states.py check) ----
// One JSON line per new (DX11Shader, technique, renderer+0xd4) seen by a probe:
// the states DCS's draw bound, by GetDesc, in fx_states.py's dump format.
// Lines are queued on the render thread and appended by the 10 s log to
// gbrec_states.jsonl next to the ini in use.
std::atomic<bool> g_dumpOn{false};
std::mutex g_dumpMutex;
std::string g_dumpBuf;  // complete lines, under g_dumpMutex
std::atomic<uint64_t> g_dumpLines{0}, g_dumpDropped{0};
constexpr size_t kDumpSeen = 8192;  // power of two
constexpr uint64_t kDumpMaxLines = 20000;
struct DumpSeen {
  const void* shader;
  uint64_t tech;
  uint32_t flags;
};
DumpSeen* g_dumpSeen = nullptr;  // render thread
uint32_t g_dumpSeenCount = 0;

void JsonStr(std::string& o, const char* s) {
  o += '"';
  for (; *s; ++s) {
    const unsigned char ch = static_cast<unsigned char>(*s);
    if (ch == '"' || ch == '\\') {
      o += '\\';
      o += static_cast<char>(ch);
    } else if (ch < 0x20) {
      char b[8];
      snprintf(b, sizeof(b), "\\u%04x", ch);
      o += b;
    } else {
      o += static_cast<char>(ch);
    }
  }
  o += '"';
}

void JsonNum(std::string& o, double v) {
  char b[32];
  snprintf(b, sizeof(b), "%.9g", v);
  o += b;
}

void JsonUInt(std::string& o, uint32_t v) {
  char b[16];
  snprintf(b, sizeof(b), "%u", v);
  o += b;
}

// The line for one probe; null state objects are D3D11's defaults (what they
// bind). Pure (offline tested).
std::string StateJson(const char* key, const char* tech, uint32_t pass, uint32_t flags, const D3D11_BLEND_DESC* bd,
                      const float factor[4], UINT mask, const D3D11_DEPTH_STENCIL_DESC* dd, UINT ref,
                      const D3D11_RASTERIZER_DESC* rd) {
  const CD3D11_BLEND_DESC defB{CD3D11_DEFAULT()};
  const CD3D11_DEPTH_STENCIL_DESC defD{CD3D11_DEFAULT()};
  const CD3D11_RASTERIZER_DESC defR{CD3D11_DEFAULT()};
  const D3D11_BLEND_DESC& b = bd ? *bd : defB;
  const D3D11_DEPTH_STENCIL_DESC& d = dd ? *dd : defD;
  const D3D11_RASTERIZER_DESC& r = rd ? *rd : defR;
  std::string o;
  o.reserve(1024);
  o += "{\"key\":";
  JsonStr(o, key);
  o += ",\"tech\":";
  JsonStr(o, tech);
  o += ",\"pass\":";
  JsonUInt(o, pass);
  o += ",\"flags\":";
  JsonUInt(o, flags);
  o += ",\"blend\":{\"a2c\":";
  JsonUInt(o, b.AlphaToCoverageEnable ? 1 : 0);
  o += ",\"ind\":";
  JsonUInt(o, b.IndependentBlendEnable ? 1 : 0);
  o += ",\"rt\":[";
  for (int i = 0; i < 8; ++i) {
    const D3D11_RENDER_TARGET_BLEND_DESC& t = b.RenderTarget[i];
    const uint32_t v[8] = {t.BlendEnable ? 1u : 0u,
                           static_cast<uint32_t>(t.SrcBlend),
                           static_cast<uint32_t>(t.DestBlend),
                           static_cast<uint32_t>(t.BlendOp),
                           static_cast<uint32_t>(t.SrcBlendAlpha),
                           static_cast<uint32_t>(t.DestBlendAlpha),
                           static_cast<uint32_t>(t.BlendOpAlpha),
                           t.RenderTargetWriteMask};
    o += i ? ",[" : "[";
    for (int k = 0; k < 8; ++k) {
      if (k) o += ',';
      JsonUInt(o, v[k]);
    }
    o += ']';
  }
  o += "]},\"factor\":[";
  for (int k = 0; k < 4; ++k) {
    if (k) o += ',';
    JsonNum(o, factor[k]);
  }
  o += "],\"mask\":";
  JsonUInt(o, mask);
  auto face = [&](const D3D11_DEPTH_STENCILOP_DESC& f) {
    o += '[';
    JsonUInt(o, f.StencilFailOp);
    o += ',';
    JsonUInt(o, f.StencilDepthFailOp);
    o += ',';
    JsonUInt(o, f.StencilPassOp);
    o += ',';
    JsonUInt(o, f.StencilFunc);
    o += ']';
  };
  o += ",\"dss\":{\"de\":";
  JsonUInt(o, d.DepthEnable ? 1 : 0);
  o += ",\"dwm\":";
  JsonUInt(o, d.DepthWriteMask);
  o += ",\"df\":";
  JsonUInt(o, d.DepthFunc);
  o += ",\"se\":";
  JsonUInt(o, d.StencilEnable ? 1 : 0);
  o += ",\"srm\":";
  JsonUInt(o, d.StencilReadMask);
  o += ",\"swm\":";
  JsonUInt(o, d.StencilWriteMask);
  o += ",\"ff\":";
  face(d.FrontFace);
  o += ",\"bf\":";
  face(d.BackFace);
  o += "},\"ref\":";
  JsonUInt(o, ref);
  o += ",\"rs\":{\"fill\":";
  JsonUInt(o, r.FillMode);
  o += ",\"cull\":";
  JsonUInt(o, r.CullMode);
  o += ",\"fcc\":";
  JsonUInt(o, r.FrontCounterClockwise ? 1 : 0);
  o += ",\"db\":";
  char db[16];
  snprintf(db, sizeof(db), "%d", r.DepthBias);
  o += db;
  o += ",\"dbc\":";
  JsonNum(o, r.DepthBiasClamp);
  o += ",\"ssdb\":";
  JsonNum(o, r.SlopeScaledDepthBias);
  o += ",\"dce\":";
  JsonUInt(o, r.DepthClipEnable ? 1 : 0);
  o += ",\"se\":";
  JsonUInt(o, r.ScissorEnable ? 1 : 0);
  o += ",\"ms\":";
  JsonUInt(o, r.MultisampleEnable ? 1 : 0);
  o += ",\"aal\":";
  JsonUInt(o, r.AntialiasedLineEnable ? 1 : 0);
  o += "}}\n";
  return o;
}

bool CopyKeyGuarded(const uint8_t* shader, char* out, size_t cap) {
  __try {
    return shadowinst::CopyStdString(shader + 0x78, out, cap);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Render thread, after a probe whose draw was read back: queues the line once
// per (shader, technique, flags).
void DumpState(uint8_t* shader, uint64_t tech, const shrec::Capture& c) {
  if (!g_dumpSeen) {
    g_dumpSeen = static_cast<DumpSeen*>(calloc(kDumpSeen, sizeof(DumpSeen)));
    if (!g_dumpSeen) return;
  }
  if (g_dumpSeenCount >= kDumpSeen / 2) return;
  size_t h = static_cast<size_t>((reinterpret_cast<uintptr_t>(shader) >> 4) * 0x9e3779b97f4a7c15ull ^
                                 tech * 0xff51afd7ed558ccdull ^ c.flags);
  for (;; ++h) {
    DumpSeen& e = g_dumpSeen[h & (kDumpSeen - 1)];
    if (!e.shader) {
      e.shader = shader;
      e.tech = tech;
      e.flags = c.flags;
      ++g_dumpSeenCount;
      break;
    }
    if (e.shader == shader && e.tech == tech && e.flags == c.flags) return;
  }
  char key[1024], name[128];
  if (!CopyKeyGuarded(shader, key, sizeof(key))) snprintf(key, sizeof(key), "?shader %p", static_cast<void*>(shader));
  if (!shrec::TechNameGuarded(shader, tech, name, sizeof(name)))
    snprintf(name, sizeof(name), "?technique 0x%llx", static_cast<unsigned long long>(tech));
  D3D11_BLEND_DESC bd;
  D3D11_DEPTH_STENCIL_DESC dd;
  D3D11_RASTERIZER_DESC rd;
  if (c.bs) c.bs->GetDesc(&bd);
  if (c.dss) c.dss->GetDesc(&dd);
  if (c.rs) c.rs->GetDesc(&rd);
  std::string line = StateJson(key, name, 0, c.flags, c.bs ? &bd : nullptr, c.blendFactor, c.sampleMask,
                               c.dss ? &dd : nullptr, c.stencilRef, c.rs ? &rd : nullptr);
  std::lock_guard<std::mutex> lock(g_dumpMutex);
  if (g_dumpLines.load() >= kDumpMaxLines) {
    g_dumpDropped++;
    return;
  }
  g_dumpBuf += line;
  g_dumpLines++;
}

// The ini in use: the deployed one, or the one its [Dev] IniPath names.
std::wstring DumpIni() {
  std::wstring ini = g_dir + L"DcsQvCull.ini";
  const qvdev::DevPath dev = qvdev::ReadDevPath(L"IniPath", ini);  // R62: as LoadConfig reads it
  if (dev.state == qvdev::kDevOk) ini = dev.path;
  return ini;
}

// Any thread but the render thread: reads the switches, appends the queued lines.
void PollStateDump() {
  const std::wstring ini = DumpIni();
  const bool on = qvini::Bool(L"Suite", L"GBufferRecStateDump", false, ini.c_str());
  // Re-recording of segments whose textures changed, and swaps done ahead (both on unless set to 0).
  const bool redo = qvini::Bool(L"Model", L"GBufferRecorderRedo", true, ini.c_str());
  const bool ahead = qvini::Bool(L"Model", L"GBufferRecorderSwapAhead", true, ini.c_str());
  if (redo != g_redoOn.load() || ahead != g_swapAhead.load()) {
    g_redoOn = redo;
    g_swapAhead = ahead;
    Log("gbuffer recorder: re-recording of segments whose textures changed %s, due swaps done ahead %s",
        redo ? "on" : "off", ahead ? "on" : "off");
  }
  const std::wstring out = ini.substr(0, ini.find_last_of(L"\\/") + 1) + L"gbrec_states.jsonl";
  if (on != g_dumpOn.load()) {
    g_dumpOn = on;
    Log("gbuffer recorder: state dump %s (%ls)", on ? "on, one line per new key and flags" : "off", out.c_str());
  }
  std::string buf;
  {
    std::lock_guard<std::mutex> lock(g_dumpMutex);
    buf.swap(g_dumpBuf);
  }
  if (buf.empty()) return;
  FILE* f = nullptr;
  if (_wfopen_s(&f, out.c_str(), L"ab") != 0 || !f) {
    Log("gbuffer recorder: state dump: cannot append to %ls", out.c_str());
    return;
  }
  fwrite(buf.data(), 1, buf.size(), f);
  fclose(f);
}

void DrawAfter(void*, int, void* shader, int prim, int a4, int a5, int instances) {
  shrec::Capture& c = g_cap;
  if (c.draws++) return;
  if (shader) shrec::ReadStreamsGuarded(static_cast<const uint8_t*>(shader), c);
  c.prim = prim;
  c.a4 = a4;
  c.a5 = a5;
  c.instances = instances;
  c.rendererOk = shrec::ReadRenderer(&c.flags, &c.dbg);
  shrec::CaptureState(g_ctx, g_capSt->cbSlot, g_capSt->sbSlot, c);
  CaptureExtra(g_ctx, g_extra);
}

ID3D11ShaderResourceView* PageSrvGuarded(const Env& env, uint32_t page) {
  __try {
    return PageSrv(env, page);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return nullptr;
  }
}

bool ReadProbeInRaw(void* self, ProbeIn& in, const Env& env) {
  __try {
    in.r = static_cast<uint8_t*>(self);
    if (*reinterpret_cast<void**>(in.r) != env.srVt) return false;
    const bool ck = in.r[0x64] != 0;
    if (*reinterpret_cast<uint32_t*>(in.r + 0x60) != 1 || (ck && !g_cockpit.load(std::memory_order_relaxed)))
      return false;
    in.item = *reinterpret_cast<uint8_t**>(in.r + 0x10);
    in.mat = in.item ? *reinterpret_cast<uint8_t**>(in.item + 0x10) : nullptr;
    if (!in.mat || *reinterpret_cast<void**>(in.mat) != env.modelVt) return false;
    const uint8_t* props = *reinterpret_cast<uint8_t**>(in.mat + 0x28);
    if (!props || props[0x33]) return false;
    in.shader = *reinterpret_cast<uint8_t**>(in.mat + 0x30);
    if (!in.shader || *reinterpret_cast<void**>(in.shader) != env.shaderVt) return false;
    in.tech = *reinterpret_cast<uint64_t*>(in.mat + (ck ? 0x1e0 : 0x1d8));  // normal_cockpit* in the cockpit [V 0x16084]
    in.mesh = *reinterpret_cast<uint8_t**>(in.item + 0xc0);
    in.page = *reinterpret_cast<uint32_t*>(in.item + 0xd0);
    in.effect = *reinterpret_cast<void**>(in.shader + 0x50);
    in.techBegin = *reinterpret_cast<void**>(in.shader + 0xb0);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// DCS's own draw of the item, read back right after its D3D draw. Every
// change to DCS state is undone in the __finally. Plain.
bool ProbeCallRaw(void* self, void* ctx, uint64_t* ret) {
  bool vt = false;
  __try {
    shadowbatch::t_after = &DrawAfter;
    *shadowbatch::g_rendererObj = shadowbatch::g_myVtbl;
    vt = true;
    t_itemDrawn = true;
    *ret = gbcount::g_orig(self, ctx);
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
    Disable("access violation in a probed draw");
    *ret = 0;
    return true;
  }
}

// Probes the item when its key or mesh is still unknown: true = drawn here
// (DCS's own draw), false = not probed (the caller draws it as usual).
bool TryProbe(PassCtx& pc, void* self, void* ctx, uint64_t* ret) {
  ProbeIn in;
  auto skip = [](int why) {
    g_probeSkip[why]++;
    return false;
  };
  if (!ReadProbeInRaw(self, in, g_env)) return skip(kSkNotModel);
  in.scope = pc.job ? pc.job->keyScope : KeyScopeOf(pc.slot);  // the scope the job's keys were looked up in
  in.ordinal = SlotOrdinal(pc.slot);
  const GbKey* k = FindKey(g_tab, in.shader, in.tech, pc.flags, in.effect, in.techBegin, in.scope);
  if (k && k->state.load() <= 0) return skip(kSkRejected);
  if (!k && KeyCooling(g_tab, in.shader, in.tech, pc.flags, in.effect, in.techBegin, in.scope, g_entryGen, false))
    return skip(kSkCooling);
  // Probe lean: a key whose probes learnt nothing lately waits out its back-off (drawn by DCS as usual).
  const bool backoff = !k && ProbeLean(kLeanBackoff);
  if (backoff && BackoffWaiting(in, pc.flags, g_entryGen)) {
    RtCount(g_backoffSkips);
    return skip(kSkBackoff);
  }
  if (k) {
    // Learned, unless another mesh took the address (and was not relearnt lately).
    const shrec::MeshEntry* m = shrec::FindMesh(g_tab.mesh, in.mesh, in.shader, in.tech, in.effect, in.techBegin);
    if (m && (shrec::LiveMeshSameGuarded(in.mesh, *m) ||
              shrec::MeshCooling(g_tab.mesh, in.mesh, in.shader, in.tech, in.effect, in.techBegin, g_entryGen)))
      return skip(kSkKnown);
  }
  const ReadsEntry* rd = FindReads(g_tab, in.shader, in.tech, in.effect, in.techBegin);
  if (!rd) return skip(kSkNoReads);  // resolved after the pass; probed later
  VsStatic st;
  if (k) {
    st = k->st;
  } else if (StaticFor(in.shader, in.tech, st)) {
    // Not recordable whatever the draw binds: published without a probe.
    shrec::Capture none;
    none.flags = pc.flags;
    ProcessProbe(g_tab, in, st, Facts(), none, Extra(), g_entryGen);
    return skip(kSkStatic);
  }
  Facts f;
  f.dcsVs = shrec::FxPassVsGuarded(in.shader, in.tech);
  const shadowinst::MapEntry* me = shadowinst::FindEntry(in.shader, in.tech, 0);
  if (!me || me->dcsVs != f.dcsVs) f.dcsVs = nullptr;
  f.pageSrv = PageSrvGuarded(g_env, in.page);
  f.meshWhy = shrec::ReadMeshGuarded(in.mesh, f.mesh);
  memcpy(f.passCtx, pc.frontCtx, sizeof(f.passCtx));
  f.reads = rd;
  if (*shadowbatch::g_rendererApi != static_cast<void*>(shadowbatch::g_rendererObj) ||
      *shadowbatch::g_rendererObj != static_cast<void*>(shadowbatch::g_rendererVtbl))
    return skip(kSkRenderer);
  g_cap = shrec::Capture();
  g_extra = Extra();
  g_capSt = &st;
  ProbeCall(self, ctx, ret);
  if (rd->state > 0) ReadSetsGuarded(in, *rd, f);
  if (g_cap.ps) {
    const shrec::FxDeps d = shrec::FxStageDepsGuarded(in.shader, in.tech, 1, g_cap.ps, g_cap.psSamp);
    f.psDepsOk = d.ok;
    if (d.ok) f.psSampDeps = d.samp, f.psCbDeps = d.cb;
  }
  if (g_cap.vs) {
    const shrec::FxDeps d = shrec::FxStageDepsGuarded(in.shader, in.tech, 0, g_cap.vs, g_extra.vsSamp);
    f.vsDepsOk = d.ok;
    if (d.ok) f.vsSampDeps = d.samp;
  }
  const bool poolOk = pc.front && PoolSame(reinterpret_cast<void* const*>(g_extra.vsSamp), pc.pool[0]) &&
                      PoolSame(reinterpret_cast<void* const*>(g_cap.psSamp), pc.pool[1]);
  bool learnt = false;  // the probe published something (or the recorder stopped): no back-off
  if (g_cap.draws != 1 || !g_cap.rendererOk || (g_cap.dbg & kDbgBits)) {
    g_probeOdd++;
  } else if (!poolOk) {
    // The lists bind the front entry's pool at s5-s15: a draw that sees other
    // samplers there (an FX dependency on a pool slot, or the pool rebound) is
    // not learnt from; probed again later.
    if (g_probePool++ < 8)
      Log("gbuffer recorder: probe of shader %p technique 0x%llx: sampler pool slots differ from the front "
          "entry's (front entry %s); not learnt",
          static_cast<void*>(in.shader), static_cast<unsigned long long>(in.tech), pc.front ? "seen" : "not seen");
  } else if (!g_disabled.load()) {
    learnt = ProcessProbe(g_tab, in, st, f, g_cap, g_extra, g_entryGen);
  } else {
    learnt = true;
  }
  if (!k) {
    if (!learnt) RtCount(g_probeNoLearn);
    if (backoff) BackoffNote(in, pc.flags, g_entryGen, learnt);
  }
  if (g_cap.draws == 1 && g_cap.rendererOk && g_dumpOn.load(std::memory_order_relaxed))
    DumpState(in.shader, in.tech, g_cap);
  shrec::ReleaseCapture(g_cap);
  ReleaseExtra(g_extra);
  g_capSt = nullptr;
  g_probes++;
  --pc.probesLeft;
  return true;
}

// The 12 bytes DCS's own draw just wrote at mat+0x110 (pass 1 opaque, not
// cockpit; cockpit too with the cockpit on: 0x15e20 writes them before the
// technique choice [V 0x15ff5-0x1600d]), for this execution's inputs. Plain.
bool LearnRatioRaw(void* self, uint8_t out[kRatioLen]) {
  auto* r = static_cast<uint8_t*>(self);
  if (*reinterpret_cast<void**>(r) != g_env.srVt || *reinterpret_cast<uint32_t*>(r + 0x60) != 1 ||
      (r[0x64] && !g_cockpit.load(std::memory_order_relaxed)))
    return false;
  auto* item = *reinterpret_cast<uint8_t**>(r + 0x10);
  auto* mat = item ? *reinterpret_cast<uint8_t**>(item + 0x10) : nullptr;
  if (!mat || *reinterpret_cast<void**>(mat) != g_env.modelVt) return false;
  const uint8_t* props = *reinterpret_cast<uint8_t**>(mat + 0x28);
  if (!props || props[0x33]) return false;
  memcpy(out, mat + kCbOff + kRatioCb, kRatioLen);
  return true;
}

bool LearnRatioGuarded(void* self, uint8_t out[kRatioLen]) {
  __try {
    return LearnRatioRaw(self, out);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

uint64_t CallItem(void* self, void* ctx) {
  uint64_t r = 0;
  t_itemDrawn = true;
  ++t_dcs;
  if (gbcount::OverrideFn p = g_prevOverride) {
    if (!p(self, ctx, &r)) r = gbcount::g_orig(self, ctx);
  } else {
    r = gbcount::g_orig(self, ctx);
  }
  --t_dcs;
  return r;
}

bool OverrideBody(void* self, void* ctx, uint64_t* ret) {
  PassCtx* pc = g_pass;
  if (pc && GetCurrentThreadId() == g_renderTid) {
    if (pc->job && pc->job->wantCount) {
      const int64_t k = Locate(*pc, self);
      if (k >= 0 && pc->job->items[k].want) {
        if (pc->probesLeft <= 0)
          g_probeSkip[kSkBudget]++;
        else if (TryProbe(*pc, self, ctx, ret))
          return true;
      }
    }
    if (!pc->ratioSeen && pc->front && pc->fb) {
      *ret = CallItem(self, ctx);
      uint8_t b[kRatioLen];
      if (LearnRatioGuarded(self, b)) {
        pc->ratioSeen = true;
        Learned& l = g_slot[pc->slot].learn;
        memcpy(l.ratio, b, kRatioLen);
        l.ratioFb = pc->fb;
        l.ratioVp[0] = pc->vpd[0];
        l.ratioVp[1] = pc->vpd[1];
        l.ratioOk = true;
      }
      return true;
    }
  }
  if (gbcount::OverrideFn p = g_prevOverride) return p(self, ctx, ret);
  return false;
}

bool Override(void* self, void* ctx, uint64_t* ret) {
  const int lvl = t_dcs;
  t_itemDrawn = false;
  __try {
    return OverrideBody(self, ctx, ret);
  } __except (GbFilter(GetExceptionCode(), lvl)) {
    Contained("the item override", GetExceptionCode(), lvl);
  }
  if (!t_itemDrawn) *ret = CallItem(self, ctx);  // DCS's own draw of the item (a fault there is DCS's)
  return true;
}

void PrevWrap(void* pass, void* ctx, gbpass::ExecFn orig) {
  t_passRan = true;
  ++t_dcs;
  if (gbpass::WrapFn p = g_prevWrap)
    p(pass, ctx, orig);
  else
    orig(pass, ctx);
  --t_dcs;
}

// DCS's loop runs over our list: {begin, end} of the vector swapped for the
// call, restored in the __finally (read once by 0x88de0 at 0x896e1 [V]).
struct Swap {
  gbpass::ExecFn orig;
  void** vec;
  void** list;
  size_t count;
};
Swap g_swap;
