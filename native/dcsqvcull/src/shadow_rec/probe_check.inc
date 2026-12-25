// Probes: DCS's own draw read back and compared
// Part of shadow_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Probes: DCS's own draw, read back
// ---------------------------------------------------------------------------
struct Capture {
  int draws = 0;
  int prim = 0, a4 = 0, a5 = 0, instances = 0;  // DX11Renderer::draw arguments
  uint32_t flags = 0, dbg = 0;                   // renderer+0xd4, +0x2120 at the draw
  bool rendererOk = false;
  UINT classInstances = 0;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11HullShader* hs = nullptr;
  ID3D11DomainShader* ds = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer* vb = nullptr;
  UINT stride = 0, vbOffset = 0;
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT ibFormat = DXGI_FORMAT_UNKNOWN;
  UINT ibOffset = 0;
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  ID3D11DepthStencilState* dss = nullptr;
  UINT stencilRef = 0;
  ID3D11BlendState* bs = nullptr;
  float blendFactor[4] = {};
  UINT sampleMask = 0;
  ID3D11RasterizerState* rs = nullptr;
  ID3D11Buffer* b7 = nullptr;
  ID3D11Buffer* cb = nullptr;
  ID3D11ShaderResourceView* sb = nullptr;
  // PS stage (references held).
  ID3D11Buffer* psCb[kCbSlots] = {};
  ID3D11ShaderResourceView* psSrv[kSrvSlots] = {};
  ID3D11SamplerState* psSamp[kSampSlots] = {};
  // The drawing DX11Shader's stream state at the draw (ReadStreams).
  bool streamsOk = false;
  uint64_t streamCount = 0;      // vertex buffer objects bound: IASetVertexBuffers(0, count, ...)
  void* stream0 = nullptr;       // the first one
  uint32_t descCount = 0;        // packed element descriptors the input layout is built from
  bool descSlot0 = false;        // every descriptor: input slot 0, per-vertex data
};

// The stream state of the DX11Shader that DX11Renderer::draw just drew with
// (its argument, = renderer+0xe0) [V dx11backend]: vt[38] 0x1dbc0 appends the
// mesh's vertex buffer object to the vector at +0x1a8 (count +0x1b0) unless
// present, and packs one dword per element at +0x114[i] (count +0x110):
// ((fmtA << 12 | fmtB) << 9 | semantic) | (slot | (a6 == 1 ? 0x8000 : 0)) <<
// 16, slot = the buffer's index in the vector [V 0x1dcf7..0x1dd54]; vt[37]
// 0x1dd90 puts slot and the instance flag at the same bits. The draw's
// setVertexBuffers 0x1ad10 takes the input layout for these descriptors
// (0x43c30) and binds IASetVertexBuffers(0, count, [obj+0x130], [obj+0x150],
// 0). One buffer object and every descriptor at slot 0, per-vertex, so the
// layout reads input slot 0 only, and slot 0 holds the mesh's buffer. The
// submit's vt[6] 0x1e970 zeroes all of it right after the draw [V
// 0x1e985..0x1e99a]: it is read inside the draw (DrawAfter). The first probes
// read it after the caster's call and saw 0 streams [M 2026-10-09].
// Plain (callers hold SEH).
inline void ReadStreams(const uint8_t* sh, Capture& c) {
  c.streamCount = *reinterpret_cast<const uint64_t*>(sh + 0x1b0);
  const auto* list = *reinterpret_cast<void* const* const*>(sh + 0x1a8);
  c.stream0 = c.streamCount && list ? list[0] : nullptr;
  c.descCount = *reinterpret_cast<const uint32_t*>(sh + 0x110);
  c.descSlot0 = c.descCount > 0 && c.descCount <= 32;
  for (uint32_t i = 0; c.descSlot0 && i < c.descCount; ++i) {
    const uint32_t v = *reinterpret_cast<const uint32_t*>(sh + 0x114 + 4 * i);
    if ((v >> 16) & 0x801f) c.descSlot0 = false;  // input slot != 0, or per-instance
  }
  c.streamsOk = true;
}

bool ReadStreamsGuarded(const uint8_t* sh, Capture& c) {
  __try {
    ReadStreams(sh, c);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    c.streamsOk = false;
    return false;
  }
}

template <class S, class Get>
UINT GetShaderInto(Get get, S** out) {
  ID3D11ClassInstance* inst[256] = {};
  UINT n = 256;
  get(out, inst, &n);
  for (UINT i = 0; i < n && i < 256; ++i) SafeRel(inst[i]);
  return n;
}

// Everything DCS's draw bound that a depth-only draw of its shaders depends
// on (references held until ReleaseCapture).
void CaptureState(ID3D11DeviceContext* c, UINT cbSlot, UINT sbSlot, Capture& k) {
  k.classInstances += GetShaderInto(
      [&](ID3D11VertexShader** s, ID3D11ClassInstance** i, UINT* n) { c->VSGetShader(s, i, n); }, &k.vs);
  k.classInstances += GetShaderInto(
      [&](ID3D11PixelShader** s, ID3D11ClassInstance** i, UINT* n) { c->PSGetShader(s, i, n); }, &k.ps);
  GetShaderInto([&](ID3D11GeometryShader** s, ID3D11ClassInstance** i, UINT* n) { c->GSGetShader(s, i, n); }, &k.gs);
  GetShaderInto([&](ID3D11HullShader** s, ID3D11ClassInstance** i, UINT* n) { c->HSGetShader(s, i, n); }, &k.hs);
  GetShaderInto([&](ID3D11DomainShader** s, ID3D11ClassInstance** i, UINT* n) { c->DSGetShader(s, i, n); }, &k.ds);
  c->IAGetInputLayout(&k.il);
  c->IAGetVertexBuffers(0, 1, &k.vb, &k.stride, &k.vbOffset);
  c->IAGetIndexBuffer(&k.ib, &k.ibFormat, &k.ibOffset);
  c->IAGetPrimitiveTopology(&k.topo);
  c->OMGetDepthStencilState(&k.dss, &k.stencilRef);
  c->OMGetBlendState(&k.bs, k.blendFactor, &k.sampleMask);
  c->RSGetState(&k.rs);
  c->VSGetConstantBuffers(kB7, 1, &k.b7);
  if (cbSlot < kCbSlots) c->VSGetConstantBuffers(cbSlot, 1, &k.cb);
  if (sbSlot < kSrvSlots) c->VSGetShaderResources(sbSlot, 1, &k.sb);
  if (k.ps) {
    c->PSGetConstantBuffers(0, kCbSlots, k.psCb);
    c->PSGetShaderResources(0, kSrvSlots, k.psSrv);
    c->PSGetSamplers(0, kSampSlots, k.psSamp);
  }
}

void ReleaseCapture(Capture& k) {
  SafeRel(k.vs), SafeRel(k.ps), SafeRel(k.gs), SafeRel(k.hs), SafeRel(k.ds), SafeRel(k.il), SafeRel(k.vb);
  SafeRel(k.ib), SafeRel(k.dss), SafeRel(k.bs), SafeRel(k.rs), SafeRel(k.b7), SafeRel(k.cb), SafeRel(k.sb);
  for (auto*& p : k.psCb) SafeRel(p);
  for (auto*& p : k.psSrv) SafeRel(p);
  for (auto*& p : k.psSamp) SafeRel(p);
  k = Capture();
}

// What DCS's draw must have used, from DCS memory and the pass.
struct ProbeFacts {
  void* dcsVs = nullptr;  // FX pass 0 VS ([[fxpass+0xc0]+0x18]), equal to shadow_inst's map entry's
  ID3D11Buffer* passB7 = nullptr;  // VS b7 at the pass's first caster (the binder's)
  ID3D11ShaderResourceView* pageSrv = nullptr;
  MeshLive mesh;
  const char* meshWhy = nullptr;
  // The caster's texture sets the shadow pass reads (texture-skip mask), with
  // the views slot 26 just bound (predicted after the draw, render thread).
  int readCount = 0;
  bool readOk = true;  // every read set predictable (else readCount is meaningless)
  int64_t readH[kMaxPsTex] = {};
  void* readView[kMaxPsTex] = {};
  const char* namesWhy = nullptr;  // the pass reads a name that is no material texture, CB, sbPositions or sampler
  // The slots FX Apply sets for the PS (FxStageDeps; not read: every slot counts).
  bool depsOk = false;
  uint32_t psSampDeps = 0xffff, psCbDeps = 0x3fff;
};

// The PS side of a key, from one probe.
struct PsMap {
  int count = 0;
  int64_t h[kMaxPsTex] = {};
  UINT slot[kMaxPsTex] = {};
  uint32_t cbMask = 0;
  uint32_t sampMask = 0xffff;  // the PS sampler slots that count (FX dependencies, else all)
};

const char* const kInconclusive = "a pixel shader is bound but the caster sets no read texture";

// nullptr, kInconclusive (publish nothing yet), or why the key's draws are not
// recordable.
const char* CheckKey(const Capture& c, const ProbeFacts& f, PsMap* ps) {
  if (c.classInstances) return "class instances are bound";
  if (!c.vs || c.vs != f.dcsVs) return "the bound VS is not the FX pass's (or not shadow inst's)";
  if (c.gs || c.hs || c.ds) return "a GS, HS or DS is bound";
  if (!c.b7 || c.b7 != f.passB7) return "VS b7 is not the pass's per-view buffer";
  if (!c.cb) return "no def_uniforms buffer is bound";
  if (!c.sb || c.sb != f.pageSrv) return "sbPositions is not the page buffer's view at +0x30";
  *ps = PsMap();
  if (!f.readOk) return kInconclusive;  // a read texture without a predictable view: another caster may map it
  if (!c.ps) return f.readCount ? "textures are read without a pixel shader" : nullptr;
  if (f.namesWhy) return f.namesWhy;
  if (!f.readCount) return kInconclusive;
  if (f.readCount > kMaxPsTex) return "more read textures than recorded per caster";
  if (c.psCb[kB7] && c.psCb[kB7] != f.passB7) return "PS b7 is not the pass's per-view buffer";
  for (int k = 0; k < f.readCount; ++k) {
    if (!f.readView[k]) return kInconclusive;  // no view (compat): its slot cannot be found from this caster
    int hits = 0;
    UINT slot = 0;
    for (UINT s = 0; s < kSrvSlots; ++s)
      if (c.psSrv[s] == f.readView[k]) ++hits, slot = s;
    if (hits == 0) return "a read texture's view is not bound at any PS slot";
    if (hits > 1) return kInconclusive;  // the same view also at another slot (an earlier draw's)
    for (int q = 0; q < k; ++q)
      if (ps->slot[q] == slot) return "two read textures share a PS slot";
    ps->h[k] = f.readH[k];
    ps->slot[k] = slot;
  }
  ps->count = f.readCount;
  ps->sampMask = f.depsOk ? f.psSampDeps : 0xffff;
  for (UINT s = 0; s < kCbSlots; ++s)
    if (c.psCb[s] && c.psCb[s] == c.cb && (!f.depsOk || ((f.psCbDeps >> s) & 1))) ps->cbMask |= 1u << s;
  return nullptr;
}

// nullptr, or why this mesh's draws (with this key) are not recordable.
const char* CheckMesh(const Capture& c, const ProbeFacts& f) {
  if (f.meshWhy) return f.meshWhy;
  if (c.prim != static_cast<int>(f.mesh.prim) || c.a4 != 0 || static_cast<uint32_t>(c.a5) != f.mesh.count)
    return "draw arguments differ from the mesh fields";
  if (c.instances != 0) return "instanced draw";
  if (c.topo != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST) return "topology is not a triangle list";
  if (c.ib != f.mesh.ib || c.ibFormat != f.mesh.ibFormat || c.ibOffset != 0)
    return "the bound index buffer is not the mesh's";
  if (c.vb != f.mesh.vb || c.stride != f.mesh.stride || c.vbOffset != 0)
    return "the bound vertex buffer is not the mesh's";
  if (!c.streamsOk) return "the drawing shader's stream state is not readable";
  if (c.streamCount == 0) return "no vertex stream in the drawing shader's list";
  if (c.streamCount > 1) return "more than one vertex stream bound";
  if (c.stream0 != f.mesh.vbObj) return "the stream is not the mesh's vertex buffer object";
  if (c.descCount != f.mesh.elems) return "element descriptor count differs from the mesh's";
  if (!c.descSlot0) return "an element reads another input slot or per-instance data";
  if (!c.il) return "no input layout";
  return nullptr;
}

UINT SampCount(ID3D11SamplerState* const* s) {
  UINT n = kSampSlots;
  while (n && !s[n - 1]) --n;
  return n;
}

// What differs between a key's objects and another probe of it (0: same).
// Samplers count only at the slots FX Apply sets for the PS (both probes'
// dependencies; every slot when unknown): other slots hold whatever earlier
// draws left there, which depends on the draw history (the view).
enum : uint32_t {
  kDVs = 1, kDPs = 2, kDDepth = 4, kDStencilRef = 8, kDBlend = 16, kDBlendFactor = 32, kDSampleMask = 64,
  kDRaster = 128, kDSamplers = 256, kDCbSlots = 512, kDTexSlots = 1024, kDVsSamplers = 2048, kDiffBits = 12
};
const char* const kDiffName[kDiffBits] = {"VS", "PS", "depth-stencil state", "stencil ref", "blend state",
                                          "blend factor", "sample mask", "rasterizer state", "PS samplers",
                                          "PS slots of the material CB", "PS texture slots", "VS samplers"};
uint32_t KeyDiff(const KeyEntry& k, const Capture& c, const PsMap& ps, uint32_t* sampSlots) {
  uint32_t d = 0;
  d |= k.vs != c.vs ? kDVs : 0;
  d |= k.ps != c.ps ? kDPs : 0;
  d |= k.dss != c.dss ? kDDepth : 0;
  d |= k.stencilRef != c.stencilRef ? kDStencilRef : 0;
  d |= k.bs != c.bs ? kDBlend : 0;
  d |= memcmp(k.blendFactor, c.blendFactor, sizeof(c.blendFactor)) != 0 ? kDBlendFactor : 0;
  d |= k.sampleMask != c.sampleMask ? kDSampleMask : 0;
  d |= k.rs != c.rs ? kDRaster : 0;
  *sampSlots = 0;
  if (!c.ps || !k.ps) return d;
  // Pool slots count per pass (each probe checks them against the pool), not per key.
  const uint32_t mask = KeyOwnSamplers(k.psSampDeps & ps.sampMask);
  for (UINT q = 0; q < kSampSlots; ++q)
    if (((mask >> q) & 1) && k.psSamp[q] != c.psSamp[q]) *sampSlots |= 1u << q;
  d |= *sampSlots ? kDSamplers : 0;
  d |= k.psCbMask != ps.cbMask ? kDCbSlots : 0;
  bool tex = k.psTexCount != ps.count;
  for (int p = 0; p < ps.count && !tex; ++p) {
    int q = 0;
    while (q < k.psTexCount && k.psTexH[q] != ps.h[p]) ++q;
    tex = q == k.psTexCount || k.psTexSlot[q] != ps.slot[p];
  }
  d |= tex ? kDTexSlots : 0;
  return d;
}

std::string DiffText(uint32_t d, uint32_t sampSlots) {
  std::string out;
  for (uint32_t b = 0; b < kDiffBits; ++b)
    if ((d >> b) & 1) {
      if (!out.empty()) out += ", ";
      out += kDiffName[b];
      if ((1u << b) == kDSamplers || (1u << b) == kDVsSamplers) {
        char buf[24];
        snprintf(buf, sizeof(buf), " (slots 0x%x)", sampSlots);
        out += buf;
      }
    }
  return out;
}

// What the probed caster is.
struct ProbeIn {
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
    g_tableFull{0}, g_probeInconclusive{0}, g_keyRelearnt{0};
// Meshes relearnt because another object took their address (PublishProbedMesh).
std::atomic<uint64_t> g_meshRelearnt{0};
std::atomic<uint32_t> g_diffLogBudget{32};

void LogReject(const char* what, const ProbeIn& in, uint32_t flags, const char* why) {
  if (g_logBudget.load() == 0) return;
  g_logBudget.fetch_sub(1);
  Log("shadow recorder: %s not recordable: %s (shader %p, technique %llu, flags 0x%x, mesh %p)", what, why, in.shader,
      static_cast<unsigned long long>(in.tech), flags, in.mesh);
}

// Publishes what one probe learned (inserting thread: the render thread, or
// the offline tests). The key first: its static facts (st) and the capture;
// the mesh only under a recordable key. Returns false when inconclusive.
bool ProcessProbe(Tables& t, const ProbeIn& in, const KeyStatic& st, const ProbeFacts& f, const Capture& c,
                  uint32_t now = 0) {
  KeyEntry* k = const_cast<KeyEntry*>(FindKey(t, in.shader, in.tech, c.flags, in.effect, in.techBegin));
  if (!k && KeyCooling(t, in.shader, in.tech, c.flags, in.effect, in.techBegin, now, false)) return true;
  PsMap ps;
  const char* why = st.why ? st.why : CheckKey(c, f, &ps);
  const bool inconclusive = why == kInconclusive;
  if (inconclusive) {
    g_probeInconclusive++;
    if (!k || k->state.load() <= 0) return false;
    why = nullptr;  // a recordable key: its PS map came from another caster; the mesh still applies
  }
  if (!k) {
    const bool relearn = KeyCooling(t, in.shader, in.tech, c.flags, in.effect, in.techBegin, now, true);
    k = NewKey(t, in.shader, in.tech, c.flags);
    if (!k) {
      g_tableFull++;
      return true;
    }
    if (relearn) g_keyRelearnt++;
    k->lastUse.store(now, std::memory_order_relaxed);
    k->tech = in.tech;
    k->flags = c.flags;
    k->effect = in.effect;
    k->techBegin = in.techBegin;
    k->st = st;
    k->why = why;
    if (!why) {
      if ((k->vs = c.vs)) k->vs->AddRef();
      if ((k->dss = c.dss)) k->dss->AddRef();
      k->stencilRef = c.stencilRef;
      if ((k->bs = c.bs)) k->bs->AddRef();
      memcpy(k->blendFactor, c.blendFactor, sizeof(c.blendFactor));
      k->sampleMask = c.sampleMask;
      if ((k->rs = c.rs)) k->rs->AddRef();
      if ((k->ps = c.ps)) {
        k->ps->AddRef();
        for (UINT s = 0; s < kSampSlots; ++s)
          if ((k->psSamp[s] = c.psSamp[s])) k->psSamp[s]->AddRef();
        k->psSampCount = SampCount(c.psSamp);
        k->psSampDeps = ps.sampMask;
        k->psCbMask = ps.cbMask;
        k->psTexCount = ps.count;
        for (int p = 0; p < ps.count; ++p) k->psTexH[p] = ps.h[p], k->psTexSlot[p] = ps.slot[p];
      }
      k->guard[0] = st.used[0];
      k->guard[1] = st.used[1];
      if (k->ps) AllCbDwords(k->guard);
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
    uint32_t sampSlots = 0;
    const uint32_t diff = why ? 0 : KeyDiff(*k, c, ps, &sampSlots);
    if (why || diff) {
      // Another draw of a recordable key bound something else: retired (its
      // draws are drawn by DCS), relearnt by a probe after the cooldown.
      k->why = why ? why : "state objects differ between draws of the key";
      k->retiredAt = now + 1;
      k->state.store(kRetired, std::memory_order_release);
      g_keyDowngrades++;
      if (g_diffLogBudget.load() > 0) {
        g_diffLogBudget.fetch_sub(1);
        Log("shadow recorder: key retired (relearnt after %u render entries): %s%s (shader %p, technique %llu, flags "
            "0x%x, stencil ref %u -> %u, PS sampler slots that count 0x%x / 0x%x)",
            kKeyCooldown, why ? why : "differs: ", why ? "" : DiffText(diff, sampSlots).c_str(), in.shader,
            static_cast<unsigned long long>(in.tech), c.flags, k->stencilRef, c.stencilRef, k->psSampDeps,
            ps.sampMask);
      }
      return true;
    }
  }
  if (k->state.load() <= 0) return true;
  const char* mwhy = CheckMesh(c, f);
  const int pm = PublishProbedMesh(t, in.mesh, in.shader, in.tech, in.effect, in.techBegin, f.mesh, f.meshWhy, mwhy,
                                   c.il, now);
  if (pm == kPmKnown || pm == kPmCooling) return true;
  if (pm == kPmFull) {
    g_tableFull++;
    return true;
  }
  if (pm == kPmRelearnt) g_meshRelearnt++;
  if (mwhy) {
    g_meshesRejected++;
    LogReject("mesh", in, c.flags, mwhy);
  } else {
    g_meshesOk++;
  }
  return true;
}

// The caster's texture sets the shadow pass reads, with the views slot 26
// bound (render thread, right after its draw). Plain (callers hold SEH).
void ReadSetsRaw(const gbbatch::TexEnv& env, const ProbeIn& in, const shadowtex::MaskEntry& mask, ProbeFacts& f) {
  f.readCount = 0;
  f.readOk = true;
  auto* props = *reinterpret_cast<uint8_t**>(in.mat + 0x28);
  auto* arr = *reinterpret_cast<uint8_t***>(in.item + 0x18);
  if (!props || !arr || !*arr) return;
  const uint32_t n = ngb::TexN(in.mat);
  const uint8_t* recs = *reinterpret_cast<uint8_t**>(in.shader + 0xc8);
  const uint8_t* recEnd = *reinterpret_cast<uint8_t**>(in.shader + 0xd0);
  const int64_t nrec = recs && recEnd > recs ? (recEnd - recs) / 0x50 : 0;
  const uint8_t* en = *arr + static_cast<size_t>(*reinterpret_cast<uint32_t*>(props + 0x26c)) * 0x18;
  for (uint32_t i = 0; i < n && i < 32; ++i, en += 0x18) {
    const int64_t h = ngb::Tex(in.mat)[i];
    if (h == -1 || shadowtex::Skippable(mask, h)) continue;
    auto* tex = *reinterpret_cast<uint8_t* const*>(en + 8);
    if (!tex || h < 0 || h >= nrec || f.readCount == kMaxPsTex) {
      f.readOk = false;
      return;
    }
    const int32_t type = *reinterpret_cast<const int32_t*>(recs + h * 0x50 + 0xc);
    void* v = nullptr;
    if (gbbatch::PredictView(env, tex, *reinterpret_cast<const int64_t*>(en), type, kTexSize, &v) != gbbatch::kOk) {
      f.readOk = false;
      return;
    }
    f.readH[f.readCount] = h;
    f.readView[f.readCount++] = v;
  }
}

bool ReadSetsGuarded(const gbbatch::TexEnv& env, const ProbeIn& in, const shadowtex::MaskEntry& mask, ProbeFacts& f) {
  __try {
    ReadSetsRaw(env, in, mask, f);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    f.readOk = false;
    return false;
  }
}
