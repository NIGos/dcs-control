// The masks of DCS's transparent draws for the DLSS repair: classes, replay into our target, DCS's state back
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// [DLSS] EdgeRepairLightMask (dlss_masks.h): in each HMD view's TransparentDecalPass / TransparentPass the draw
// entries are armed; a draw whose blend RT0 is additive (dest ONE or SRC1_COLOR: DCS's lights, flares, flames) is drawn
// a second time, right after DCS's, into the view's mask (R16G16_FLOAT, cleared at the view's first such pass of a frame)
// with a pixel shader that writes 1 and the draw's own depth (dmask::kLmPsSrc, blended MAX: the nearest emitter of a
// pixel), DCS's vertex stage, depth-stencil state and DSV (depth tested, never written): the coverage of DCS's additive
// draws (whole sprites, depth-tested), nothing guessed from colours; the shaders count only its lit texels. The DLSS
// hook gives those pixels the motion of the object they sit on, the neighbour nearest the emitter's own depth
// (dlss_repair.h, injection). DCS's own draw and image are untouched.
bool g_mkPass = false;     // a transparent pass of an HMD view is open with the draw arm
extern bool g_szArmOwn;
extern bool g_cpSynced;
// #61: the masks refused under a D3D wrapper (Tick, config thread; read by MaskBoundary on the render thread).
std::atomic<bool> g_masksRefused{false};
bool g_masksRefusedLogged = false;  // config thread
// The masks' draw arm refused: a wrapper found by Tick (module or object) or fixation depth's own context wrapped.
inline bool MaskHooksRefused() { return g_masksRefused.load(std::memory_order_relaxed) || WrappedTableForMasks(); }
bool g_cycleLogged = false;         // config thread (Tick: the hook-cycle line)
bool g_mkArmOwn = false;
int g_mkView = -1;
bool g_mkReplay = false;   // DrawPre: the draw in flight is drawn again into a mask (g_mkKind 1..4)
::dmask::ReplayKind g_mkKind = ::dmask::kRkNone;  // emitter (additive), premultiplied / plain alpha effect, cockpit glass
int g_mkFxCh = 0;          // kinds 2 / 3: the transmittance channel, 0 (red) attached to an aircraft, 1 (green) unknown kind
// After a kind 2 / 3 replay, the draw is issued once more into the same mask's blue channel with dmask::kFxDepthPsSrc
// (the effect's own depth, blended MAX); set by MaskReplayBegin when that replay is ready, cleared by the next Begin.
bool g_mkDepthNext = false;
ID3D11PixelShader* g_fxDepthPs = nullptr;
ID3D11BlendState* g_fxDepthBlend = nullptr;
bool g_fxDepthOff = false;  // its shader or blend could not be made: the effects carry no depth (no effect-depth replay)
bool g_mkDecal = false;    // the open pass is TransparentDecalPass (terrain decals: no alpha effects there)
// One mask's textures and views per HMD view (the emitter, alpha-effect and glass masks are one each).
struct MaskSet {
  ID3D11Texture2D* tex[4] = {};
  ID3D11RenderTargetView* rtv[4] = {};
  ID3D11ShaderResourceView* srv[4] = {};
  void Release(int v) {
    if (srv[v]) srv[v]->Release(), srv[v] = nullptr;
    if (rtv[v]) rtv[v]->Release(), rtv[v] = nullptr;
    if (tex[v]) tex[v]->Release(), tex[v] = nullptr;
  }
  void Release() {
    for (int v = 0; v < 4; ++v) Release(v);
  }
  // Forgets the objects without releasing them (a device that went away: fixation depth's undrained stop).
  void Forget() { *this = MaskSet{}; }
  bool Any() const { return tex[0] || tex[1] || tex[2] || tex[3]; }
};
MaskSet g_pmMask;  // [DLSS] EdgeRepairParticles: the alpha effects' transmittance and depth
// transmittance *= the draw's: [0] premultiplied (dest SRC_ALPHA), [1] alpha (INV); + 2: into green (unknown kind)
ID3D11BlendState* g_pmBlend[4] = {};
// [DLSS] EdgeRepairGlass: the cockpit glass's transmittance (kind 4), red *= the glass's dual-source SRC1 colour.
bool g_mkCockpit = false;  // the open pass is TransparentCockpitPass (only the glass is recorded there)
MaskSet g_gmMask;
ID3D11BlendState* g_gmBlend = nullptr;
// A per-view mask target of the given size and format, cleared to `clear` (per channel) whenever it is (re)created:
// {0 0 0 0} the emitter mask (R16G16_FLOAT); {1 1 0 0} the alpha effects' (R11G11B10_FLOAT: transmittance 1 in red /
// green, no effect depth in blue); {1 1 1 1} the glass's (R8_UNORM). The clear is made here, at
// each creation, not by the caller comparing texture addresses (a texture recreated at the same address skipped it).
bool EnsureMaskTarget(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D*& tex, ID3D11RenderTargetView*& rtv,
                      ID3D11ShaderResourceView*& srv, UINT w, UINT h, const float (&clear)[4], DXGI_FORMAT fmt,
                      bool* created = nullptr) {
  if (created) *created = false;
  D3D11_TEXTURE2D_DESC cd{};
  if (tex) tex->GetDesc(&cd);
  if (tex && rtv && srv && cd.Width == w && cd.Height == h && cd.Format == fmt) return true;
  if (srv) srv->Release(), srv = nullptr;
  if (rtv) rtv->Release(), rtv = nullptr;
  if (tex) tex->Release(), tex = nullptr;
  D3D11_TEXTURE2D_DESC md{};
  md.Width = w, md.Height = h, md.MipLevels = 1, md.ArraySize = 1, md.SampleDesc.Count = 1;
  md.Format = fmt;
  md.Usage = D3D11_USAGE_DEFAULT;
  md.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  if (FAILED(dev->CreateTexture2D(&md, nullptr, &tex)) || FAILED(dev->CreateRenderTargetView(tex, nullptr, &rtv)) ||
      FAILED(dev->CreateShaderResourceView(tex, nullptr, &srv))) {
    if (srv) srv->Release(), srv = nullptr;
    if (rtv) rtv->Release(), rtv = nullptr;
    if (tex) tex->Release(), tex = nullptr;
    return false;
  }
  ctx->ClearRenderTargetView(rtv, clear);
  if (created) *created = true;
  return true;
}
// The same, one clear value for every channel.
bool EnsureMaskTarget(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D*& tex, ID3D11RenderTargetView*& rtv,
                      ID3D11ShaderResourceView*& srv, UINT w, UINT h, float clear, DXGI_FORMAT fmt, bool* created = nullptr) {
  const float c[4] = {clear, clear, clear, clear};
  return EnsureMaskTarget(dev, ctx, tex, rtv, srv, w, h, c, fmt, created);
}
// The alpha-effect mask's clear (also its per-frame clear, MaskBoundary): transmittance 1, no effect depth.
constexpr float kPartMaskClear[4] = {1.f, 1.f, 0.f, 0.f};
// The replays' colour target: DCS's RTV 0, its texture's description and the viewport origin,
// resolved at a pass's first replay and kept to the pass's end (MaskTargetDrop at its boundaries). The RTV is held
// so its address cannot come back as another target inside the pass; res is identity only (the RTV keeps it).
struct MaskTarget {
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11Resource* res = nullptr;
  D3D11_TEXTURE2D_DESC td{};
  bool tex2d = false;
  uint32_t vx = 0, vy = 0;
};
MaskTarget g_mkTarget;
void CensusDrop();  // [Log] MaskReplayCensus (below)
// [DLSS] ReplayLean (below MaskSaved): the kept targets given back; the pass's CSSetUnorderedAccessViews hook in / out.
void MaskKeepDrop();
void MaskKeepArm();
void MaskKeepDisarm();
void MaskTargetDrop() {
  if (g_mkTarget.rtv) g_mkTarget.rtv->Release();
  g_mkTarget = MaskTarget{};
}
// [DLSS] Instrument: the replays' CPU time on the render thread (dlss_masks.h ReplayCost), per pass kind.
int64_t MaskCostStart() {
  if (!::dmask::g_instr.load(std::memory_order_relaxed)) return 0;
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return q.QuadPart;
}
void MaskCostAdd(int64_t t0, bool replay) {
  if (!t0) return;
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  ::dmask::ReplayCost& r = ::dmask::g_rc[::dmask::ReplayPassIndex(g_mkDecal, g_mkCockpit)];
  (replay ? r.replays : r.seen).fetch_add(1, std::memory_order_relaxed);
  (replay ? r.replayTicks : r.seenTicks).fetch_add(static_cast<uint64_t>(q.QuadPart - t0), std::memory_order_relaxed);
  if (replay) {  // audit 2026-12-14 O1: by replay class too (g_mkKind: the draw's, kept through Begin / End)
    ::dmask::ClassCost& k = ::dmask::g_rcClass[::dmask::ReplayClassOf(g_mkKind)];
    k.replays.fetch_add(1, std::memory_order_relaxed);
    k.ticks.fetch_add(static_cast<uint64_t>(q.QuadPart - t0), std::memory_order_relaxed);
  }
}
uint64_t g_mkFrame[4] = {~0ull, ~0ull, ~0ull, ~0ull};
uint64_t g_mkSizeFrame[4] = {~0ull, ~0ull, ~0ull, ~0ull};  // the frame whose replays set the view's mask size
bool g_mkSizeLogged = false;
UINT g_mkFirstW = 0, g_mkFirstH = 0;  // view 0's first replay target of a frame, as logged last
int g_mkFirstLogs = 0;
MaskSet g_lmMask;  // the emitter mask
ID3D11PixelShader* g_lmPs = nullptr;
ID3D11BlendState* g_lmBlend = nullptr;
bool g_mkBroken = false;
// Diagnostics only: why the DLSS masks stopped for the session (g_mkBroken) or a mask texture could
// not be made; the first few lines of a session (render thread).
int g_mkFailLogs = 0;
void MaskFailLog(const char* what) {
  if (g_mkFailLogs >= 6) return;
  ++g_mkFailLogs;
  Log("dlss masks: %s", what);
}
void MaskTexFailLog(const char* which, UINT w, UINT h) {
  if (g_mkFailLogs >= 6) return;
  ++g_mkFailLogs;
  Log("dlss masks: the %s mask (%ux%u) could not be created: no %s mask for that view this frame", which, w, h, which);
}
void MaskDisarm() {
  if (g_mkArmOwn && g_szView >= 0) g_szArmOwn = true;  // [Color] StarSize still uses this arm: its end takes it out
  else if (g_mkArmOwn && !g_trOpen && !g_overlayArm && !g_hdrArmOwn && !g_dumpPass && !g_tpArmOwn && !g_spArmOwn &&
      !g_fgArmOwn && !g_cpArmOwn && !g_cpLearnArmOwn && !g_stArmOwn && !g_etrArmOwn)
    DisarmOm();
  g_mkArmOwn = false;
}
void MaskClsCacheRelease();  // R2 (below MaskDraw's helpers)
void MaskClsCachePrune();
void MaskRelease() {
  AcquireSRWLockExclusive(&::dmask::g_masksLock);  // no DLSS evaluation holds a mask view unreferenced now
  for (auto& vm : ::dmask::g_viewMasks) vm = ::dmask::ViewMasks{};
  g_lmMask.Release(), g_pmMask.Release(), g_gmMask.Release();
  ReleaseSRWLockExclusive(&::dmask::g_masksLock);
  for (auto*& b : g_pmBlend) if (b) b->Release(), b = nullptr;
  if (g_gmBlend) g_gmBlend->Release(), g_gmBlend = nullptr;
  if (g_lmPs) g_lmPs->Release(), g_lmPs = nullptr;
  if (g_lmBlend) g_lmBlend->Release(), g_lmBlend = nullptr;
  if (g_fxDepthPs) g_fxDepthPs->Release(), g_fxDepthPs = nullptr;
  if (g_fxDepthBlend) g_fxDepthBlend->Release(), g_fxDepthBlend = nullptr;
  g_fxDepthOff = false;
  MaskClsCacheRelease();  // R2: the classification cache's references
}
// [DLSS] EdgeRepairParticles / EdgeRepairGlass turned 0 (or the injection stopped, dmask::g_fxOn): the
// part's masks are no longer drawn nor cleared (MaskBoundary) and go here, at a pass boundary outside a mask pass,
// under the registry's exclusive lock (no evaluation holds their views unreferenced). Recreated at the part's next draw.
void MaskPartsDrop() {
  if (g_mkPass || g_mkArmOwn) return;
  const bool pmDrop = g_pmMask.Any() && !::dmask::PartMasksOn();
  const bool gmDrop = g_gmMask.Any() && !::dmask::GlassMasksOn();
  if (!pmDrop && !gmDrop) return;
  AcquireSRWLockExclusive(&::dmask::g_masksLock);
  for (int v = 0; v < 4; ++v) {
    if (pmDrop) ::dmask::g_viewMasks[v].psrv = nullptr, g_pmMask.Release(v);
    if (gmDrop) ::dmask::g_viewMasks[v].gsrv = nullptr, g_gmMask.Release(v);
  }
  ReleaseSRWLockExclusive(&::dmask::g_masksLock);
  namespace P = ::dlssv::life::drep::part;
  Log("dlss repair: %s%s%s mask textures released (the part is off)", pmDrop ? P::Name(P::kWingVapour) : "",
      pmDrop && gmDrop ? " and " : "", gmDrop ? P::Name(P::kCockpitGlass) : "");
}
void MaskBoundary(void* pass, bool begin, int k) {
  State& s = g_s;
  MaskKeepDrop();  // ReplayLean: nothing of DCS's targets is kept across any pass boundary
  if (k != plod::kOther) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  const bool cockpit = strcmp(n, "TransparentCockpitPass") == 0;
  const bool transparent = strcmp(n, "TransparentPass") == 0 || strcmp(n, "TransparentDecalPass") == 0 ||
                           (cockpit && (::dmask::GlassMasksOn() || g_mkPass));
  if (!transparent) return;
  MaskTargetDrop();  // the replays' cached target lives within one pass
  MaskKeepDisarm();
  CensusDrop();      // [Log] MaskReplayCensus: consecutive replays of one pass only
  if (begin) g_mkDecal = strcmp(n, "TransparentDecalPass") == 0, g_mkCockpit = cockpit;
  if (!begin) {
    if (g_mkPass) {
      g_mkPass = false;
      g_mkView = -1;
      MaskDisarm();
    }
    return;
  }
  const int v = s.hmdOrd;
  if (v < 0 || v > 3 || !s.ctx || g_mkBroken || !::dmask::g_masksOn.load(std::memory_order_relaxed)) return;
  if (MaskHooksRefused()) return;  // #61: a D3D wrapper
  if (g_mkFrame[v] != s.frame) {  // the view's first transparent pass of this frame: its mask starts empty
    g_mkFrame[v] = s.frame;
    if (v == 0 && (s.frame & 31) == 0) MaskClsCachePrune();  // R2: objects DCS released leave the cache
    if (g_pmMask.rtv[v] && ::dmask::PartMasksOn())  // a part turned off is not cleared (released at a boundary)
      s.ctx->ClearRenderTargetView(g_pmMask.rtv[v], kPartMaskClear);  // transmittance 1 (nothing drawn), no effect depth
    if (g_gmMask.rtv[v] && ::dmask::GlassMasksOn()) {
      const float one[4] = {1.f, 1.f, 1.f, 1.f};
      s.ctx->ClearRenderTargetView(g_gmMask.rtv[v], one);
    }
    if (g_lmMask.rtv[v]) {
      const float z[4] = {};
      s.ctx->ClearRenderTargetView(g_lmMask.rtv[v], z);
      LARGE_INTEGER q;
      QueryPerformanceCounter(&q);
      ::dmask::g_viewMasks[v].qpc = q.QuadPart;
      ::dmask::g_viewMasks[v].frame = s.frame;
      ::dmask::g_frame.store(s.frame, std::memory_order_relaxed);
      ::dmask::g_lmFrames.fetch_add(1, std::memory_order_relaxed);
    }
  }
  if (g_mkPass) return;
  if (!g_armTable) g_mkArmOwn = ArmOm(true);
  ArmDraws();
  if (!g_drawArmed) {
    MaskDisarm();
    return;
  }
  g_mkPass = true;
  g_mkView = v;
  MaskKeepArm();
  if (::dmask::g_instr.load(std::memory_order_relaxed))
    ::dmask::g_rc[::dmask::ReplayPassIndex(g_mkDecal, g_mkCockpit)].passes.fetch_add(1, std::memory_order_relaxed);
}
// DrawPre, in such a pass: is this draw an emitter (additive blend RT0), or, with [DLSS] EdgeRepairParticles, an alpha
// effect (premultiplied ONE / SRC_ALPHA: Bazar\shaders\ParticleSystem2's clusters such as the overwing vapour; plain
// SRC_ALPHA / INV_SRC_ALPHA: model cards such as the F-4E's wing vapour, LERX vortices)? Or a missile's flame
// (ONE / INV_SRC_ALPHA, an emitter). Smoke, exhaust and contrails share those blends but are world-anchored: classified
// and counted, never replayed (below). A full-screen Draw (3 or 4 vertices on triangles, no GS /
// HS: dmask::IsComposeDraw) is a compose, never an effect of its own; TransparentDecalPass is left out (its
// alpha draws are terrain decals: a fg-particles cockpit trace showed one tinting 100k px of ground). An alpha effect
// is replayed only when attached to an aircraft or of an unknown kind (dmask::ClassifyAlphaDraw, each its own channel).
// R2 (perf-ground 2026-12-03): what MaskDraw reads from D3D11 objects that cannot change (a blend state's RT0 blend,
// a VS t0 view's buffer shape), cached per object on the render thread. Each key holds a reference, so its address
// cannot come back as another object while cached: a hit is the value GetDesc would give. At most kCap entries; an
// entry whose only reference is ours (DCS released the object) goes at the next Prune (every 32 frames, at a full
// cache, and with the masks: MaskRelease); a cache still full after a prune is emptied. Open addressing, 2x slots.
template <class K, class V>
struct ClsCache {
  static constexpr int kCap = 256, kSlots = 512;
  K* key[kSlots] = {};
  V val[kSlots] = {};
  int n = 0;
  static int Slot(const void* k) {
    return static_cast<int>((reinterpret_cast<uintptr_t>(k) >> 4) * 0x9e3779b97f4a7c15ull >> 55);  // 9 bits
  }
  bool Find(const K* k, V* v) const {
    for (int i = Slot(k), probe = 0; probe < kSlots; ++probe, i = (i + 1) & (kSlots - 1)) {
      if (!key[i]) return false;
      if (key[i] == k) return *v = val[i], true;
    }
    return false;
  }
  void Put(K* k, const V& v) {
    if (n >= kCap) Prune();
    if (n >= kCap) Release();
    int i = Slot(k);
    while (key[i] && key[i] != k) i = (i + 1) & (kSlots - 1);
    if (key[i]) return;
    k->AddRef();
    key[i] = k, val[i] = v, ++n;
  }
  // Drops the entries DCS no longer holds (our reference the last public one) and rebuilds the table.
  void Prune() {
    K* keep[kCap];
    V kv[kCap];
    int m = 0;
    for (int i = 0; i < kSlots; ++i) {
      if (!key[i]) continue;
      key[i]->AddRef();
      const ULONG refs = key[i]->Release();
      if (refs <= 1) key[i]->Release();
      else if (m < kCap) keep[m] = key[i], kv[m] = val[i], ++m;
      else key[i]->Release();
      key[i] = nullptr;
    }
    n = 0;
    for (int j = 0; j < m; ++j) {
      int i = Slot(keep[j]);
      while (key[i]) i = (i + 1) & (kSlots - 1);
      key[i] = keep[j], val[i] = kv[j], ++n;
    }
  }
  void Release() {
    for (K*& k : key) if (k) k->Release(), k = nullptr;
    n = 0;
  }
  void Forget() {  // the device went away undrained: dropped without a Release (as the masks)
    for (K*& k : key) k = nullptr;
    n = 0;
  }
};
struct T0Shape {
  bool structured = false;
  uint32_t stride = 0;
};
ClsCache<ID3D11BlendState, ::dmask::RtBlend> g_clsBlend;
ClsCache<ID3D11ShaderResourceView, T0Shape> g_clsT0;
void MaskClsCacheRelease() { g_clsBlend.Release(), g_clsT0.Release(); }
void MaskClsCacheForget() { g_clsBlend.Forget(), g_clsT0.Forget(); }
void MaskClsCachePrune() { g_clsBlend.Prune(), g_clsT0.Prune(); }
// The VS t0 view's buffer shape, as AlphaDrawSigNow always read it (a structured buffer and its stride, else none).
T0Shape T0ShapeOf(ID3D11ShaderResourceView* t0) {
  T0Shape sh;
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  t0->GetDesc(&sd);
  if (sd.ViewDimension == D3D11_SRV_DIMENSION_BUFFER || sd.ViewDimension == D3D11_SRV_DIMENSION_BUFFEREX) {
    ID3D11Resource* r = nullptr;
    t0->GetResource(&r);
    D3D11_RESOURCE_DIMENSION dim{};
    if (r) r->GetType(&dim);
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
      D3D11_BUFFER_DESC bd{};
      static_cast<ID3D11Buffer*>(r)->GetDesc(&bd);
      sh.structured = (bd.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) != 0;
      sh.stride = sh.structured ? bd.StructureByteStride : 0u;
    }
    if (r) r->Release();
  }
  return sh;
}
// The bound pipeline's shape for an alpha-blended draw (render thread, in DrawPre): what ClassifyAlphaDraw reads.
::dmask::AlphaDrawSig AlphaDrawSigNow(int blendKind) {
  ID3D11DeviceContext* c = g_s.ctx;
  ::dmask::AlphaDrawSig sg;
  sg.kind = blendKind;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11HullShader* hs = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer* vb = nullptr;
  UINT stride = 0, off = 0;
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  c->GSGetShader(&gs, nullptr, nullptr);
  c->HSGetShader(&hs, nullptr, nullptr);
  c->IAGetInputLayout(&il);
  c->IAGetVertexBuffers(0, 1, &vb, &stride, &off);
  c->IAGetPrimitiveTopology(&topo);
  sg.gs = gs != nullptr, sg.hs = hs != nullptr, sg.inputLayout = il != nullptr;
  sg.stride0 = vb ? stride : 0u;
  sg.topology = static_cast<int>(topo);
  if (gs) gs->Release();
  if (hs) hs->Release();
  if (il) il->Release();
  if (vb) vb->Release();
  // The VS's t0: a model's sbPositions (no GS / HS), a cluster's sbParticles (GS: its stride tells overwing vapour from
  // the other clusters). Read only where the class can depend on it (the GS + HS shapes never do).
  if (!(sg.gs && sg.hs)) {
    ID3D11ShaderResourceView* t0 = nullptr;
    c->VSGetShaderResources(0, 1, &t0);
    if (t0) {
      T0Shape sh;
      if (::dmask::g_replayLegacy.load(std::memory_order_relaxed)) {
        sh = T0ShapeOf(t0);
      } else if (g_clsT0.Find(t0, &sh)) {
        LeanAdd(::dmask::g_clsHits, kHlLocks);
      } else {
        sh = T0ShapeOf(t0);
        g_clsT0.Put(t0, sh);
        LeanAdd(::dmask::g_clsMisses, kHlLocks);
      }
      sg.vsT0Structured = sh.structured;
      sg.vsT0Stride = sh.stride;
      t0->Release();
    }
  }
  return sg;
}
// The RT0 blend as dmask::BlendKindOf reads it (its constants are D3D11's).
static_assert(::dmask::kBlZero == D3D11_BLEND_ZERO && ::dmask::kBlOne == D3D11_BLEND_ONE &&
                  ::dmask::kBlSrcAlpha == D3D11_BLEND_SRC_ALPHA && ::dmask::kBlInvSrcAlpha == D3D11_BLEND_INV_SRC_ALPHA &&
                  ::dmask::kBlSrc1Color == D3D11_BLEND_SRC1_COLOR && ::dmask::kOpAdd == D3D11_BLEND_OP_ADD,
              "dmask blend constants");
static_assert(::dmask::kTopoPointList == D3D11_PRIMITIVE_TOPOLOGY_POINTLIST &&
                  ::dmask::kTopoTriList == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST &&
                  ::dmask::kTopoTriStrip == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP &&
                  ::dmask::kTopoPatch1 == D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST &&
                  ::dmask::kTopoPatch2 == D3D11_PRIMITIVE_TOPOLOGY_2_CONTROL_POINT_PATCHLIST,
              "dmask topology constants");
static_assert(::dmask::kPartMaskFormat == DXGI_FORMAT_R11G11B10_FLOAT, "dmask alpha-effect mask format");
inline ::dmask::RtBlend RtBlendOf(const D3D11_RENDER_TARGET_BLEND_DESC& r) {
  ::dmask::RtBlend b;
  b.enable = r.BlendEnable != FALSE;
  b.src = r.SrcBlend, b.dst = r.DestBlend, b.op = r.BlendOp, b.srcA = r.SrcBlendAlpha, b.dstA = r.DestBlendAlpha;
  return b;
}
// RtLeanOff 8192 (E2 / E3, MASK_REPLAY.md): the replays reuse what this draw's classification read. Off with the bit
// set and with [DLSS] ReplayLegacy (the replays as before R1-R2).
inline bool MaskReuse() { return SmallRt(kSr3MaskReplay) && !::dmask::g_replayLegacy.load(std::memory_order_relaxed); }
void MaskDrawBody(int kind, UINT count, ID3D11BlendState* bs);
// E2: the blend state MaskDraw read goes to MaskReplayBegin (g_mkCarry, with its reference) when the draw is replayed
// with the reuse on; else it is released here as before. Nothing is bound between this read and Begin's use: the rest of
// DrawPre reads only (or swaps a tone map's shader in the colour pass, never a mask pass), then DCS's own draw.
void MaskDraw(int kind, UINT count) {
  g_mkKind = ::dmask::kRkNone;
  g_mkReplay = false;
  g_mkDepthNext = false;
  if (g_mkCarry.bs) MaskCarryDrop();  // (an earlier draw's, should none be left: never carried over)
  ID3D11BlendState* bs = nullptr;
  float f[4];
  UINT m = 0;
  g_s.ctx->OMGetBlendState(&bs, f, &m);
  if (!bs) return;
  MaskDrawBody(kind, count, bs);
  if (g_mkReplay && MaskReuse()) {
    g_mkCarry.bs = bs;  // the reference OMGetBlendState gave, handed on
    g_mkCarry.bf[0] = f[0], g_mkCarry.bf[1] = f[1], g_mkCarry.bf[2] = f[2], g_mkCarry.bf[3] = f[3];
    g_mkCarry.bm = m;
  } else {
    bs->Release();
  }
}
void MaskDrawBody(int kind, UINT count, ID3D11BlendState* bs) {
  ::dmask::RtBlend rb;  // RT0's blend (R2: from the cache of blend states already read)
  if (::dmask::g_replayLegacy.load(std::memory_order_relaxed) || !g_clsBlend.Find(bs, &rb)) {
    D3D11_BLEND_DESC d{};
    bs->GetDesc(&d);
    rb = RtBlendOf(d.RenderTarget[0]);
    if (!::dmask::g_replayLegacy.load(std::memory_order_relaxed)) {
      g_clsBlend.Put(bs, rb);
      LeanAdd(::dmask::g_clsMisses, kHlLocks);
    }
  } else {
    LeanAdd(::dmask::g_clsHits, kHlLocks);
  }
  // (bs: released or handed on by the caller, MaskDraw)
  if (g_mkCockpit) {  // TransparentCockpitPass: only the glass (dmask::IsGlassBlend)
    if (::dmask::IsGlassBlend(rb) && ::dmask::GlassMasksOn()) g_mkKind = ::dmask::kRkGlass;
    g_mkReplay = g_mkKind != ::dmask::kRkNone;
    return;
  }
  // The blend kind (dmask::BlendKindOf: emitters additive or dest SRC1_COLOR without the ship wakes' foam; premultiplied
  // and plain alpha effects; ONE / INV_SRC_ALPHA "over" draws).
  const int bk = ::dmask::BlendKindOf(rb);
  const bool emOn = ::dmask::g_emOn.load(std::memory_order_relaxed);  // neither the repair nor the lights: not drawn
  if (bk == ::dmask::kBkEmitter) {
    g_mkKind = emOn ? ::dmask::kRkEmitter : ::dmask::kRkNone;
  } else if (bk == ::dmask::kBkOver) {
    // A missile's flame (missileFlame.fx, ONE / INV_SRC_ALPHA in TransparentPass) is an emitter; cbuExplosion.fx's
    // puffs share the blend but not the shape (dmask::IsMissileFlame) and stay out.
    if (emOn && !g_mkDecal && ::dmask::IsMissileFlame(AlphaDrawSigNow(bk))) g_mkKind = ::dmask::kRkEmitter;
  } else if ((bk == ::dmask::kBkPremult || bk == ::dmask::kBkAlpha) && !g_mkDecal && ::dmask::PartMasksOn()) {
    const ::dmask::AlphaDrawSig sg = AlphaDrawSigNow(bk);
    // Only a full-screen compose is left out (a Draw of <= 4 vertices on triangles, no GS / HS): a LERX patch draw
    // or a GS draw of a few vapour points is an effect.
    if (!::dmask::IsComposeDraw(kind == fdexport::kDkDraw, count, sg)) {
      // By the draw's pipeline shape (dmask::ClassifyAlphaDraw): world-anchored effects are not replayed (they keep
      // DCS's camera-only motion), attached ones go into red (full reach), unknown kinds into green (short reach).
      const int cls = ::dmask::ClassifyAlphaDraw(sg);
      ::dmask::g_pmClass[cls].fetch_add(1, std::memory_order_relaxed);
      g_mkKind = ::dmask::ReplayKindOfAlphaBlend(bk, cls);
      g_mkFxCh = cls == ::dmask::kFxUnknown ? 1 : 0;
    }
  }
  g_mkReplay = g_mkKind != ::dmask::kRkNone;
}
// Right after DCS's emitter draw: the mask bound in place of DCS's targets (same DSV), our pixel shader, no blend; the
// caller issues the same draw again; MaskReplayEnd puts DCS's state back.
struct MaskSaved {
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  // DCS's output-merger UAVs (OMSetRenderTargetsAndUnorderedAccessViews): the replay's own bind unbinds them, so they
  // are put back with the targets (dlss_validate_test.h). Every slot the device has: 64 on feature level 11.1
  // (D3D11_1_UAV_SLOT_COUNT), else 8 (D3D11_PS_CS_UAV_REGISTER_COUNT); nUav of them were read.
  ID3D11UnorderedAccessView* uav[D3D11_1_UAV_SLOT_COUNT] = {};
  UINT nUav = 0;
  ID3D11BlendState* bs = nullptr;
  float bf[4] = {};
  UINT bm = 0;
  ID3D11PixelShader* ps = nullptr;
  ID3D11ClassInstance* inst[256] = {};
  UINT nInst = 256;
  // E3 (RtLeanOff 8192): false when the pixel shader was not read (the glass replay keeps DCS's): MaskReplayEnd does
  // not set it again. Every save sets it (MaskSavedReset's short path does not clear the block).
  bool psRead = true;
  // [DLSS] ReplayLean: the targets and DSV above are g_mkKeep's (its references: never released from here).
  bool omKept = false;
  // ReplayLean: these targets may be kept for the next replay; the counters as they were before the getter.
  bool omKeep = false;
  uint64_t omEpoch = 0, omTouch = 0;
};
MaskSaved g_mkSaved;
// [DLSS] ReplayVerify with E3: the glass replay's pixel shader and class instances as Begin read them (the read E3
// leaves out), compared with what End finds bound; released in End (or by MaskSavedDrop).
struct MaskPsCheck {
  ID3D11PixelShader* ps = nullptr;
  ID3D11ClassInstance* inst[256] = {};
  UINT nInst = 0;
  bool held = false;
  void Drop() {
    if (ps) ps->Release();
    for (UINT i = 0; i < nInst && i < 256; ++i) if (inst[i]) inst[i]->Release();
    *this = MaskPsCheck{};
  }
};
MaskPsCheck g_mkPsCheck;
bool g_mkBound = false;  // DCS's targets / blend / PS are swapped for the replay (MaskReplayEnd puts them back)
// Small render-thread round, kSrMaskSave (config.inc): true while g_mkSaved holds no reference and every pointer slot of
// it is null (set only where the code has just released and nulled every slot it filled: the end of MaskReplayEnd,
// MaskReplayBegin's two early returns, MaskSavedDropSeh). A replay's save then sets only the scalars MaskSaved{} sets
// instead of clearing the whole 2.7 KB block (256 class-instance slots, 64 UAV slots): the same bytes either way.
bool g_mkSavedClean = true;
uint64_t g_mkSaveFast = 0, g_mkSaveFull = 0;  // saves that took the short reset / the whole clear (tests, bench)
inline void MaskSavedReset(MaskSaved& sv) {
  if (g_mkSavedClean && SmallRt(kSrMaskSave)) {
    sv.nUav = 0;
    sv.bf[0] = sv.bf[1] = sv.bf[2] = sv.bf[3] = 0.f;
    sv.bm = 0;
    sv.nInst = 256;
    sv.omKept = sv.omKeep = false;
    ++g_mkSaveFast;
  } else {
    sv = MaskSaved{};
    ++g_mkSaveFull;
  }
  g_mkSavedClean = false;
}
// [DLSS] ReplayLean: DCS's targets across the replays of one pass (MASK_REPLAY.md E1, with its proof). What a replay
// read and its End bound again is still bound at the next replay unless something changed the output merger in between;
// then the getter (8 RTVs, the DSV, up to 64 UAV slots), its AddRefs and the Releases are left out. The restore is not:
// DCS's targets are set again after every replay, kept or read.
// What changes the output merger on an immediate context, and how a reuse knows it did not happen:
//  - OMSetRenderTargets, OMSetRenderTargetsAndUnorderedAccessViews: OmHook / OmUavHook count them (g_mkOmEpoch), and so
//    does every arm that puts those hooks in. d3d11 rewriting the table takes them out for the rest of the arm, and the
//    reuse looks at the entries themselves: no hook, no reuse.
//  - CSSetUnorderedAccessViews: d3d11 unbinds an output-merger view of the same resource with no OM call. Hooked for the
//    pass (MkCsUavHook), or asub_grid.h's standing hook there counts it.
//  - ClearState, ExecuteCommandList (either restore flag), SwapDeviceContextState: split_filter.h's context table guard,
//    wanted by fixation depth itself, counts them (d3ds::g_omTouch). Not in the table: no reuse.
//  - Shader resource, vertex, index and constant buffer binds never unbind an output: d3d11 binds null there instead
//    (tested: dlss_validate_test.h). SOSetTargets takes buffers only and the kept targets are textures (checked).
//  - A destroyed view or texture: not while bound, and the kept ones hold references.
//  - Output-merger UAVs bound beside the targets: nothing is kept.
// Any pass boundary drops it (nothing survives into another pass, a resize or a mission change).
// ASSUMED, not proven: no call reaches DCS's immediate context past its table inside a transparent pass (d3d11's own
// entries called by a third party that saved them, a DXGI Present of a flip-model back buffer, Direct2D or video
// interop). [DLSS] ReplayVerify reads the targets again at every reuse, counts a difference and puts the fresh ones back.
struct MaskKeep {
  bool have = false;
  ID3D11RenderTargetView* rtv[8] = {};  // references
  ID3D11DepthStencilView* dsv = nullptr;
  uint64_t epoch = 0, touch = 0;
};
MaskKeep g_mkKeep;
uint64_t g_mkOmEpoch = 0;        // render thread
void** g_mkKeepVt = nullptr;     // the context table watched in this pass (null: nothing is kept)
void* g_mkCsUavWant = nullptr;   // the CSSetUnorderedAccessViews entry that counts in this pass
using CsUavFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, ID3D11UnorderedAccessView* const*, const UINT*);
CsUavFn g_mkCsUavOrig = nullptr;
int g_mkCsUavSlot = -1;
bool g_mkCsUavIn = false;        // MkCsUavHook is in g_mkKeepVt
void STDMETHODCALLTYPE MkCsUavHook(ID3D11DeviceContext* c, UINT s, UINT n, ID3D11UnorderedAccessView* const* u, const UINT* ic) {
  HookBusy busy;
  g_mkCsUavOrig(c, s, n, u, ic);
  if (HookMine(c)) ++g_mkOmEpoch;
}
inline bool ReplayLean() { return MaskReuse() && ::dmask::g_replayLean.load(std::memory_order_relaxed); }
// Every entry that can change the output merger is under a hook that counts it, now and (each is lost for good in this
// pass when d3d11 rewrites the table) since the pass's begin.
inline bool MaskKeepWatched() {
  void** const vt = g_mkKeepVt;
  return vt && *reinterpret_cast<void***>(g_s.ctx) == vt && vt[g_omSlot] == reinterpret_cast<void*>(&OmHook) &&
         vt[g_omUavSlot] == reinterpret_cast<void*>(&OmUavHook) && vt[g_mkCsUavSlot] == g_mkCsUavWant &&
         vt[sfilt::g_slot[sfilt::kHClearState]] == sfilt::kHooks[sfilt::kHClearState] &&
         vt[sfilt::g_slot[sfilt::kHExecuteCommandList]] == sfilt::kHooks[sfilt::kHExecuteCommandList] &&
         vt[sfilt::g_slot[sfilt::kHSwap]] == sfilt::kHooks[sfilt::kHSwap];
}
void MaskKeepDrop() {
  if (!g_mkKeep.have) return;
  for (auto*& r : g_mkKeep.rtv) if (r) r->Release(), r = nullptr;
  if (g_mkKeep.dsv) g_mkKeep.dsv->Release(), g_mkKeep.dsv = nullptr;
  g_mkKeep.have = false;
}
// At a transparent pass's begin, after its arm (MaskBoundary), only with the key.
void MaskKeepArm() {
  if (!ReplayLean() || !g_s.ctx || !g_armTable || !sfilt::GuardActive() || g_fault.Stopped()) return;
  void** const vt = *reinterpret_cast<void***>(g_s.ctx);
  if (vt != g_armTable || vt != sfilt::g_table || g_omSlot < 0 || g_omUavSlot < 0) return;
  if (g_mkCsUavSlot < 0) g_mkCsUavSlot = DcsQv_ContextSlot("CSSetUnorderedAccessViews");
  if (g_mkCsUavSlot < 0) return;
  void* const cur = vt[g_mkCsUavSlot];
  g_mkKeepVt = vt;
  if (cur == d3ds::g_csUavHook) {  // asub_grid.h's, over d3d11's: it counts
    g_mkCsUavWant = cur;
  } else if (InD3d11(cur)) {  // never over another hook (R47 / R48)
    g_mkCsUavOrig = reinterpret_cast<CsUavFn>(cur);
    g_mkCsUavWant = reinterpret_cast<void*>(&MkCsUavHook);
    FdWriteSlot(&vt[g_mkCsUavSlot], g_mkCsUavWant);
    g_mkCsUavIn = true;
  } else {
    g_mkKeepVt = nullptr;
  }
}
// The hook out (d3d11's entry stays when it rewrote the table since) and nothing kept any more.
void MaskKeepUnhook() {
  if (g_mkCsUavIn && g_mkKeepVt[g_mkCsUavSlot] == reinterpret_cast<void*>(&MkCsUavHook))
    FdWriteSlot(&g_mkKeepVt[g_mkCsUavSlot], reinterpret_cast<void*>(g_mkCsUavOrig));
  g_mkCsUavIn = false;
  g_mkKeepVt = nullptr;
}
void MaskKeepDisarm() {
  MaskKeepUnhook();
  MaskKeepDrop();
}
// The uninstall's second step, after StopRearmsAndWait: our entries leave the table, then the calls still inside are
// waited for (one that began before the stop runs our code in full: the mask replays use the kept targets, masks and
// shaders), so nothing they can touch goes before this returns true. A call that read our entry and was held up for
// longer than this comes in later and only forwards (the stop bit). False: one is still inside, or an arm stays in
// (DisarmOm: a cockpit pass still open).
bool EntriesOutAndWait(int ms) {
  MaskKeepUnhook();
  DisarmOm();  // a pass that began before the callback went out (draw entries too)
  Sleep(20);   // a call that read our entry from the table before: most are in and out by now
  return StopRearmsAndWait(ms) && !g_armTable;
}
// FinishUninstall, with nothing inside: an entry of ours that a stalled re-arm or arm wrote after EntriesOutAndWait
// had taken them out (no arm knows it any more) goes back to what it forwards to.
void SweepEntries() {
  if (!g_s.ctx) return;
  void** const vt = *reinterpret_cast<void***>(g_s.ctx);
  auto back = [vt](int slot, void* hook, void* orig) {
    if (slot >= 0 && orig && vt[slot] == hook) FdWriteSlot(&vt[slot], orig);
  };
  back(g_usSlot, reinterpret_cast<void*>(&UsHook), reinterpret_cast<void*>(g_usOrig));
  back(g_us1Slot, reinterpret_cast<void*>(&Us1Hook), reinterpret_cast<void*>(g_us1Orig));
  back(g_omSlot, reinterpret_cast<void*>(&OmHook), reinterpret_cast<void*>(g_omOrig));
  back(g_omUavSlot, reinterpret_cast<void*>(&OmUavHook), reinterpret_cast<void*>(g_omUavOrig));
  back(g_vpSlot, reinterpret_cast<void*>(&VpHook), reinterpret_cast<void*>(g_vpOrig));
  back(g_mkCsUavSlot, reinterpret_cast<void*>(&MkCsUavHook), reinterpret_cast<void*>(g_mkCsUavOrig));
  for (int k = 0; k < fdexport::kDkCount; ++k) back(g_dSlot[k], DrawHookOf(k), g_dOrig[k]);
  for (int k = 0; k < kTpCount; ++k) back(g_tpSlot[k], TogglePointHook(k), g_tpOrig[k]);
}
// The save block forgets targets it only borrowed from g_mkKeep.
inline void MaskSavedUnborrow(MaskSaved& sv) {
  if (!sv.omKept) return;
  for (auto*& r : sv.rtv) r = nullptr;
  sv.dsv = nullptr;
  sv.omKept = false;
}
// Releases what g_mkSaved holds without binding anything (a fault before the swap or during the restore).
void MaskSavedDrop() {
  MaskSaved& sv = g_mkSaved;
  MaskSavedUnborrow(sv);
  MaskKeepDrop();
  for (auto*& r : sv.rtv) if (r) r->Release(), r = nullptr;
  if (sv.dsv) sv.dsv->Release(), sv.dsv = nullptr;
  for (auto*& u : sv.uav) if (u) u->Release(), u = nullptr;
  if (sv.bs) sv.bs->Release(), sv.bs = nullptr;
  if (sv.ps) sv.ps->Release(), sv.ps = nullptr;
  for (UINT i = 0; i < sv.nInst && i < 256; ++i) if (sv.inst[i]) sv.inst[i]->Release(), sv.inst[i] = nullptr;
  sv.nInst = 0;
  if (g_mkPsCheck.held) g_mkPsCheck.Drop();
}
// DCS's output-merger UAVs, kept with its targets for MaskReplayEnd (every slot null when none, the usual case).
inline UINT MaskUavSlots() {
  ID3D11Device* d = g_s.dev;  // the context's device (fixation depth's)
  return d && d->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1 ? D3D11_1_UAV_SLOT_COUNT : D3D11_PS_CS_UAV_REGISTER_COUNT;
}
void MaskSaveUavs(ID3D11DeviceContext* c, MaskSaved& sv) {
  sv.nUav = MaskUavSlots();
  c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, sv.nUav, sv.uav);
}
// E1a (RtLeanOff 8192, with E2 / E3; audit-2026-12-14 F3): DCS's 8 render targets, its DSV and its output-merger UAVs
// in ONE getter instead of OMGetRenderTargets and a second OMGetRenderTargetsAndUnorderedAccessViews (MaskSaveUavs)
// later in the same Begin. Exact: between the two old reads Begin only reads descriptions and the viewport, creates
// our own objects and clears our own new mask (ClearRenderTargetView binds nothing), so DCS's OM bindings are the same
// at both points; the values saved, put back and released are the same. The getter's shape (8 RTVs, UAVs from slot
// 0) is the one deferred_rec.h already uses. A Begin that returns before the swap releases the UAVs it read too
// (MaskSavedReleaseRead). The pass-long snapshot of the targets (E1 proper) is NOT this and stays undone: a compute UAV
// bind unbinds an OM target without any OM call (dlss_validate_test.h 2c), so a snapshot cannot be proven current.
void MaskSaveTargetsAndUavs(ID3D11DeviceContext* c, MaskSaved& sv) {
  sv.nUav = MaskUavSlots();
  c->OMGetRenderTargetsAndUnorderedAccessViews(8, sv.rtv, &sv.dsv, 0, sv.nUav, sv.uav);
}
// ReplayLean, in place of the getter above: DCS's targets from g_mkKeep into the (clean) save block, without a
// reference, when nothing can have changed them since they were read; else false and the getter runs (sv.omKeep: what it
// reads may be kept by this replay's End). cls: the census's replay class (-1: no census).
inline void CensusAdd(int cls, int field);
void MaskKeepVerify(ID3D11DeviceContext* c, MaskSaved& sv);
bool MaskKeepTake(MaskSaved& sv, int cls) {
  MaskKeep& k = g_mkKeep;
  const bool watched = MaskKeepWatched();
  const uint64_t touch = d3ds::OmTouches();
  if (k.have && watched && k.epoch == g_mkOmEpoch && k.touch == touch) {
    for (int i = 0; i < 8; ++i) sv.rtv[i] = k.rtv[i];
    sv.dsv = k.dsv;
    sv.omKept = true;
    if (cls >= 0) CensusAdd(cls, ::dmask::kCfKept);
    if (::dmask::g_replayVerify.load(std::memory_order_relaxed)) MaskKeepVerify(g_s.ctx, sv);
    return true;
  }
  if (cls >= 0 && !watched) CensusAdd(cls, ::dmask::kCfKeptUnwatched);
  else if (cls >= 0 && k.have) CensusAdd(cls, ::dmask::kCfKeptMoved);
  MaskKeepDrop();
  sv.omKeep = watched;
  sv.omEpoch = g_mkOmEpoch, sv.omTouch = touch;
  return false;
}
// [DLSS] ReplayVerify: the getter a reuse left out, compared; on a difference the fresh targets (and UAVs) are the ones
// saved and put back, and nothing stays kept.
void MaskKeepVerify(ID3D11DeviceContext* c, MaskSaved& sv) {
  ID3D11RenderTargetView* r[8] = {};
  ID3D11DepthStencilView* d = nullptr;
  ID3D11UnorderedAccessView* u[D3D11_1_UAV_SLOT_COUNT] = {};
  const UINT nu = MaskUavSlots();
  c->OMGetRenderTargetsAndUnorderedAccessViews(8, r, &d, 0, nu, u);
  bool same = d == sv.dsv;
  for (int i = 0; i < 8; ++i) same = same && r[i] == sv.rtv[i];
  for (UINT i = 0; i < nu; ++i) same = same && !u[i];
  ::dmask::g_rvOm.fetch_add(1, std::memory_order_relaxed);
  if (same) {
    for (auto* p : r) if (p) p->Release();
    if (d) d->Release();
    return;
  }
  ::dmask::g_rvOmDiff.fetch_add(1, std::memory_order_relaxed);
  MaskSavedUnborrow(sv);
  MaskKeepDrop();
  for (int i = 0; i < 8; ++i) sv.rtv[i] = r[i];
  sv.dsv = d;
  for (UINT i = 0; i < nu; ++i) sv.uav[i] = u[i];
  sv.nUav = nu;
}
// At a replay's End, DCS's targets bound again: what the getter read is kept for the next replay of the pass, with its
// references (no UAV was bound; every target is a Texture2D, so no stream-output buffer can be one of them).
void MaskKeepStore(MaskSaved& sv) {
  MaskKeep& k = g_mkKeep;
  if (k.have || !sv.rtv[0] || !g_mkTarget.tex2d || g_mkTarget.rtv != sv.rtv[0]) return;
  for (int i = 1; i < 8; ++i) {
    if (!sv.rtv[i]) continue;
    ID3D11Resource* r = nullptr;
    D3D11_RESOURCE_DIMENSION dim{};
    sv.rtv[i]->GetResource(&r);
    if (r) r->GetType(&dim), r->Release();
    if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) return;
  }
  for (int i = 0; i < 8; ++i) k.rtv[i] = sv.rtv[i], sv.rtv[i] = nullptr;
  k.dsv = sv.dsv, sv.dsv = nullptr;
  k.epoch = sv.omEpoch, k.touch = sv.omTouch;
  k.have = true;
}
// A Begin that stops before the swap: what it read (targets, DSV and, after MaskSaveTargetsAndUavs, the UAVs) released
// and nulled; the save block is clean again.
void MaskSavedReleaseRead(MaskSaved& sv) {
  MaskSavedUnborrow(sv);
  for (auto*& r : sv.rtv) if (r) r->Release(), r = nullptr;
  if (sv.dsv) sv.dsv->Release(), sv.dsv = nullptr;
  const UINT nu = sv.nUav <= D3D11_1_UAV_SLOT_COUNT ? sv.nUav : D3D11_1_UAV_SLOT_COUNT;
  for (UINT i = 0; i < nu; ++i) if (sv.uav[i]) sv.uav[i]->Release(), sv.uav[i] = nullptr;
  g_mkSavedClean = true;
}
// [Log] MaskReplayCensus (dlss_masks.h g_census, measure only): the previous replay's state of DCS by identity only
// (addresses, never dereferenced, no reference held: the census changes no object's lifetime), DCS's OM binds since the
// previous replay's End, and the record. An object freed and another created at its address between two replays of one
// pass would count as "same": a miscount of the measure at worst, never a different command.
struct CensusPrev {
  bool have = false;
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11BlendState* bs = nullptr;
  float bf[4] = {};
  UINT bm = 0;
  ID3D11PixelShader* ps = nullptr;
  bool psRead = false;
  ID3D11RasterizerState* rs = nullptr;
  ID3D11DepthStencilState* dss = nullptr;
  UINT sref = 0;
  UINT nvp = 0;
  D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
};
CensusPrev g_cenPrev;
uint64_t g_cenOmBinds = 0;  // DCS's OM binds through OmHook / OmUavHook while the census is on (render thread)
uint64_t g_cenOmAtEnd = 0;  // their count at the previous replay's End
template <class T>
inline void CenRel(T*& p) {
  if (p) p->Release();  // the Get* reference given back at once: the address is kept as the identity
}
// At a transparent pass boundary (and the drained shutdown): the previous replay forgotten.
void CensusDrop() {
  g_cenPrev = CensusPrev{};
}
inline void CensusAdd(int cls, int field) {
  ::dmask::g_cen[cls][field].fetch_add(1, std::memory_order_relaxed);
}
// A replay about to bind its mask (MaskReplayBegin, DCS's state in sv; only with the key): compared with the previous one.
void CensusRecord(int cls, const MaskSaved& sv) {
  ID3D11DeviceContext* const c = g_s.ctx;
  CensusPrev n;
  n.have = true;
  for (int i = 0; i < 8; ++i) n.rtv[i] = sv.rtv[i];
  n.dsv = sv.dsv, n.bs = sv.bs, n.bm = sv.bm, n.ps = sv.ps, n.psRead = sv.psRead;
  for (int i = 0; i < 4; ++i) n.bf[i] = sv.bf[i];
  c->RSGetState(&n.rs);  // census-only reads (the replay never changes them), their references given back at once
  c->OMGetDepthStencilState(&n.dss, &n.sref);
  CenRel(n.rs), CenRel(n.dss);
  n.nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
  c->RSGetViewports(&n.nvp, n.vp);
  bool uav = false;
  for (UINT i = 0; i < sv.nUav && i < D3D11_1_UAV_SLOT_COUNT; ++i) uav = uav || sv.uav[i] != nullptr;
  CensusAdd(cls, ::dmask::kCfReplays);
  if (uav) CensusAdd(cls, ::dmask::kCfUav);
  const CensusPrev& p = g_cenPrev;
  if (!p.have) {
    CensusAdd(cls, ::dmask::kCfFirst);
  } else {
    bool targets = n.dsv == p.dsv;
    for (int i = 0; i < 8; ++i) targets = targets && n.rtv[i] == p.rtv[i];
    const bool om = g_cenOmBinds == g_cenOmAtEnd;
    const bool blend = n.bs == p.bs && n.bm == p.bm && memcmp(n.bf, p.bf, sizeof n.bf) == 0;
    const bool ps = n.psRead && p.psRead && n.ps == p.ps;
    const bool rs = n.rs == p.rs, dss = n.dss == p.dss && n.sref == p.sref;
    const bool vp = n.nvp == p.nvp && memcmp(n.vp, p.vp, sizeof(D3D11_VIEWPORT) * n.nvp) == 0;
    if (targets) CensusAdd(cls, ::dmask::kCfTargets);
    if (om) CensusAdd(cls, ::dmask::kCfOmQuiet);
    if (blend) CensusAdd(cls, ::dmask::kCfBlend);
    if (ps) CensusAdd(cls, ::dmask::kCfPs);
    if (!n.psRead) CensusAdd(cls, ::dmask::kCfPsNotRead);
    if (rs) CensusAdd(cls, ::dmask::kCfRs);
    if (dss) CensusAdd(cls, ::dmask::kCfDss);
    if (vp) CensusAdd(cls, ::dmask::kCfVp);
    // all the same (the pixel shader as far as it was read: the glass with E3 runs DCS's own, nothing to compare)
    if (targets && om && blend && (ps || !n.psRead) && !uav && rs && dss && vp) CensusAdd(cls, ::dmask::kCfAllSame);
  }
  g_cenPrev = n;  // the new previous (identities; sv keeps and releases its own references)
}
// The second replay of an alpha effect: the same mask, blue only, the effect's own depth (MAX). DCS's targets, blend
// and PS are saved as for the first; MaskReplayEnd puts them back.
bool MaskReplayFxDepthBegin() {
  State& s = g_s;
  const int v = g_mkView;
  if (v < 0 || v > 3 || !s.ctx || !g_omOrig || g_mkBroken || !g_fxDepthPs || !g_fxDepthBlend || !g_pmMask.rtv[v]) return false;
  MaskSaved& sv = g_mkSaved;
  MaskSavedReset(sv);
  sv.psRead = true;
  if (MaskReuse()) {
    MaskSaveTargetsAndUavs(s.ctx, sv);  // E1a: one getter
  } else {
    s.ctx->OMGetRenderTargets(8, sv.rtv, &sv.dsv);
    MaskSaveUavs(s.ctx, sv);
  }
  s.ctx->OMGetBlendState(&sv.bs, sv.bf, &sv.bm);
  s.ctx->PSGetShader(&sv.ps, sv.inst, &sv.nInst);
  ID3D11RenderTargetView* mine = g_pmMask.rtv[v];
  g_mkBound = true;
  OmPast(s.ctx, 1, &mine, sv.dsv);
  s.ctx->OMSetBlendState(g_fxDepthBlend, nullptr, 0xffffffffu);
  s.ctx->PSSetShader(g_fxDepthPs, nullptr, 0);
  LeanAdd(::dmask::g_pmDepthDraws, kHlLocks);
  return true;
}
// R1: the same depth replay inside the first replay's swap. The alpha-effect replay left the mask bound (g_pmMask's RTV
// of the view, DCS's DSV, DCS's UAVs unbound) with DCS's own pixel shader: the blend and shader change, nothing else,
// so the depth draw sees exactly the state MaskReplayFxDepthBegin binds. g_mkSaved still holds DCS's state from the
// first Begin; the caller's MaskReplayEnd puts it back.
bool MaskReplayFxDepthSwitch() {
  g_mkDepthNext = false;
  const int v = g_mkView;
  if (!g_mkBound || v < 0 || v > 3 || !g_s.ctx || g_mkBroken || !g_fxDepthPs || !g_fxDepthBlend || !g_pmMask.rtv[v])
    return false;
  g_s.ctx->OMSetBlendState(g_fxDepthBlend, nullptr, 0xffffffffu);
  g_s.ctx->PSSetShader(g_fxDepthPs, nullptr, 0);
  LeanAdd(::dmask::g_pmDepthDraws, kHlLocks);
  return true;
}
bool MaskReplayBegin() {
  g_mkReplay = false;
  if (g_mkDepthNext) {
    g_mkDepthNext = false;
    return MaskReplayFxDepthBegin();
  }
  State& s = g_s;
  const int v = g_mkView;
  if (v < 0 || v > 3 || !s.ctx || !s.dev || !g_omOrig || g_mkBroken) return false;
  MaskSaved& sv = g_mkSaved;
  MaskSavedReset(sv);
  sv.psRead = true;
  const bool oneRead = MaskReuse();  // E1a: the targets, DSV and UAVs in one getter
  const bool census = ::dmask::g_census.load(std::memory_order_relaxed);  // [Log] MaskReplayCensus (measure only)
  const int cls = ::dmask::ReplayClassOf(g_mkKind);
  if (census) CensusAdd(cls, ::dmask::kCfBegins);
  if (!ReplayLean()) {
    MaskKeepDrop();  // the key turned off inside a pass
    if (oneRead)
      MaskSaveTargetsAndUavs(s.ctx, sv);
    else
      s.ctx->OMGetRenderTargets(8, sv.rtv, &sv.dsv);
  } else if (!MaskKeepTake(sv, census ? cls : -1)) {  // ReplayLean: no getter while the targets are proven unchanged
    MaskSaveTargetsAndUavs(s.ctx, sv);
  }
  if (!sv.rtv[0]) {
    MaskSavedReleaseRead(sv);  // what was read (the UAVs too after the one getter): released and nulled
    if (census) CensusAdd(cls, ::dmask::kCfAborted);
    return false;
  }
  MaskTarget& tg = g_mkTarget;
  if (tg.rtv != sv.rtv[0]) {  // the pass's first replay (or DCS bound another target): resolved once, kept
    MaskTargetDrop();
    ID3D11Resource* r = nullptr;
    sv.rtv[0]->GetResource(&r);
    D3D11_RESOURCE_DIMENSION dim{};
    if (r) r->GetType(&dim);
    tg.tex2d = dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D;
    if (tg.tex2d) static_cast<ID3D11Texture2D*>(r)->GetDesc(&tg.td);
    tg.res = r;
    if (r) r->Release();  // identity only: the held RTV keeps the texture
    D3D11_VIEWPORT vp{};
    UINT nvp = 1;
    s.ctx->RSGetViewports(&nvp, &vp);
    tg.vx = nvp ? static_cast<uint32_t>(vp.TopLeftX) : 0, tg.vy = nvp ? static_cast<uint32_t>(vp.TopLeftY) : 0;
    tg.rtv = sv.rtv[0];
    tg.rtv->AddRef();
  }
  ID3D11Resource* const res = tg.res;
  const D3D11_TEXTURE2D_DESC td = tg.td;
  bool ok = tg.tex2d && td.SampleDesc.Count == 1;
  // The emitter mask's pixel shader: the worker compiles it with the repair's shaders, before the masks can turn on
  // (not there yet: no replay this draw, nothing broken).
  if (ok && !g_lmPs && !::dmask::g_masksPsReady.load(std::memory_order_acquire)) ok = false;
  if (ok && (!g_lmPs || !g_lmBlend)) {
    if (!g_lmPs && FAILED(s.dev->CreatePixelShader(::dmask::g_lmPsBlob.data(), ::dmask::g_lmPsBlob.size(), nullptr, &g_lmPs)))
      g_mkBroken = true;
    // MAX on both channels: coverage stays 1, the depth (reversed Z) of the nearest emitter of the pixel stays.
    D3D11_BLEND_DESC bd{};
    D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
    t.BlendEnable = TRUE;
    t.SrcBlend = t.DestBlend = D3D11_BLEND_ONE, t.BlendOp = D3D11_BLEND_OP_MAX;
    t.SrcBlendAlpha = t.DestBlendAlpha = D3D11_BLEND_ONE, t.BlendOpAlpha = D3D11_BLEND_OP_MAX;
    t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN;
    if (!g_lmBlend && FAILED(s.dev->CreateBlendState(&bd, &g_lmBlend))) g_mkBroken = true;
    ok = !g_mkBroken;
    if (!ok) MaskFailLog("off for the session: the emitter mask's pixel shader or blend state could not be created");
  }
  // A view's replays of one frame go into targets of one size, the first one's. A replay into a target
  // of another size in the same frame (a half-size effects buffer, should DCS draw one) is skipped, not given new mask
  // textures (the three would be recreated, and the view's earlier replays of the frame lost, at each switch).
  if (ok && g_lmMask.tex[v] && g_mkSizeFrame[v] == s.frame && (::dmask::g_viewMasks[v].w != td.Width || ::dmask::g_viewMasks[v].h != td.Height)) {
    if (!g_mkSizeLogged) {
      g_mkSizeLogged = true;
      Log("dlss repair: mask replays of view %d skipped into a %ux%u target (the frame's masks are %ux%u; once)", v, td.Width,
          td.Height, ::dmask::g_viewMasks[v].w, ::dmask::g_viewMasks[v].h);
    }
    ok = false;
  }
  if (ok) {
    ::dmask::ViewMasks& lm = ::dmask::g_viewMasks[v];
    // Whether a camera's picture (a targeting pod's) comes before view 0's and takes its masks: the first target's size, at each change.
    if (v == 0 && g_mkSizeFrame[v] != s.frame && (td.Width != g_mkFirstW || td.Height != g_mkFirstH) && g_mkFirstLogs < 8) {
      ++g_mkFirstLogs;
      Log("dlss repair: view 0's first mask target of the frame is %ux%u (before: %ux%u)", td.Width, td.Height, g_mkFirstW, g_mkFirstH);
      g_mkFirstW = td.Width, g_mkFirstH = td.Height;
    }
    g_mkSizeFrame[v] = s.frame;
    if (!g_lmMask.tex[v] || lm.w != td.Width || lm.h != td.Height) {
      lm.srv = lm.psrv = lm.gsrv = nullptr;  // the alpha / glass masks follow at their next draw, at the new size
      lm.qpc = 0;
      if (!EnsureMaskTarget(s.dev, s.ctx, g_lmMask.tex[v], g_lmMask.rtv[v], g_lmMask.srv[v], td.Width, td.Height, 0.f,
                            DXGI_FORMAT_R16G16_FLOAT)) {
        ok = false;
        MaskTexFailLog("emitter", td.Width, td.Height);
      } else {
        lm.w = td.Width, lm.h = td.Height;
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        lm.qpc = q.QuadPart;
        lm.frame = s.frame;
      }
    }
    if (ok) {
      lm.color = res;
      lm.srv = g_lmMask.srv[v];
      lm.vx = tg.vx, lm.vy = tg.vy;
    }
    // [DLSS] EdgeRepairParticles: the transmittance mask, same size (created at the view's first alpha effect). The
    // alpha effects only (kinds 2 and 3), never the glass (kind 4, its own mask below).
    if (ok && ::dmask::IsAlphaEffectKind(g_mkKind)) {
      if (!g_pmBlend[0] || !g_pmBlend[1] || !g_pmBlend[2] || !g_pmBlend[3]) {
        for (int i = 0; i < 4; ++i) {
          if (g_pmBlend[i]) continue;
          D3D11_BLEND_DESC bd{};
          D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
          t.BlendEnable = TRUE;
          t.SrcBlend = D3D11_BLEND_ZERO, t.DestBlend = (i & 1) == 0 ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_INV_SRC_ALPHA;
          t.BlendOp = D3D11_BLEND_OP_ADD;
          t.SrcBlendAlpha = D3D11_BLEND_ZERO, t.DestBlendAlpha = D3D11_BLEND_ONE, t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
          t.RenderTargetWriteMask = i < 2 ? D3D11_COLOR_WRITE_ENABLE_RED : D3D11_COLOR_WRITE_ENABLE_GREEN;
          if (FAILED(s.dev->CreateBlendState(&bd, &g_pmBlend[i]))) g_mkBroken = true;
        }
        ok = !g_mkBroken;
        if (!ok) MaskFailLog("off for the session: the alpha-effect mask's blend states could not be created");
      }
      // The effect-depth replay's shader and blend (MAX into blue). Optional: without them no depth, nothing broken.
      if (ok && !g_fxDepthOff && (!g_fxDepthPs || !g_fxDepthBlend)) {
        if (!g_fxDepthPs && (::dmask::g_fxDepthPsBlob.empty() ||
                             FAILED(s.dev->CreatePixelShader(::dmask::g_fxDepthPsBlob.data(), ::dmask::g_fxDepthPsBlob.size(),
                                                             nullptr, &g_fxDepthPs))))
          g_fxDepthOff = true;
        if (!g_fxDepthBlend) {
          D3D11_BLEND_DESC bd{};
          D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
          t.BlendEnable = TRUE;
          t.SrcBlend = t.DestBlend = D3D11_BLEND_ONE, t.BlendOp = D3D11_BLEND_OP_MAX;
          t.SrcBlendAlpha = t.DestBlendAlpha = D3D11_BLEND_ONE, t.BlendOpAlpha = D3D11_BLEND_OP_MAX;
          t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_BLUE;
          if (FAILED(s.dev->CreateBlendState(&bd, &g_fxDepthBlend))) g_fxDepthOff = true;
        }
      }
      // R11G11B10_FLOAT: transmittance red / green, the effects' depth blue, cleared 1 1 0 at
      // every creation (by EnsureMaskTarget itself, also when the new texture has the old one's address).
      if (ok && !EnsureMaskTarget(s.dev, s.ctx, g_pmMask.tex[v], g_pmMask.rtv[v], g_pmMask.srv[v], td.Width, td.Height, kPartMaskClear,
                                  static_cast<DXGI_FORMAT>(::dmask::kPartMaskFormat))) {
        ok = false;
        MaskTexFailLog("alpha-effect", td.Width, td.Height);
      }
      lm.psrv = ok ? g_pmMask.srv[v] : nullptr;
      g_mkDepthNext = ok && !g_fxDepthOff && g_fxDepthPs && g_fxDepthBlend;
    }
    // [DLSS] EdgeRepairGlass: the cockpit glass's transmittance, same size.
    if (ok && g_mkKind == ::dmask::kRkGlass) {
      if (!g_gmBlend) {
        D3D11_BLEND_DESC bd{};
        D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
        t.BlendEnable = TRUE;
        t.SrcBlend = D3D11_BLEND_ZERO, t.DestBlend = D3D11_BLEND_SRC1_COLOR, t.BlendOp = D3D11_BLEND_OP_ADD;
        t.SrcBlendAlpha = D3D11_BLEND_ZERO, t.DestBlendAlpha = D3D11_BLEND_ONE, t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED;
        if (FAILED(s.dev->CreateBlendState(&bd, &g_gmBlend))) g_mkBroken = true;
        ok = !g_mkBroken;
        if (!ok) MaskFailLog("off for the session: the glass mask's blend state could not be created");
      }
      if (ok && !EnsureMaskTarget(s.dev, s.ctx, g_gmMask.tex[v], g_gmMask.rtv[v], g_gmMask.srv[v], td.Width, td.Height, 1.f,
                                  DXGI_FORMAT_R8_UNORM)) {
        ok = false;
        MaskTexFailLog("glass", td.Width, td.Height);
      }
      lm.gsrv = ok ? g_gmMask.srv[v] : nullptr;
    }
  }
  if (!ok) {
    MaskSavedReleaseRead(sv);  // what was read: released and nulled
    if (census) CensusAdd(cls, ::dmask::kCfAborted);
    return false;
  }
  if (!oneRead) MaskSaveUavs(s.ctx, sv);
  const bool verify = ::dmask::g_replayVerify.load(std::memory_order_relaxed);
  if (g_mkCarry.bs) {
    // E2 (RtLeanOff 8192): the blend state, factor and sample mask MaskDraw read for this draw, with its reference.
    sv.bs = g_mkCarry.bs;
    for (int i = 0; i < 4; ++i) sv.bf[i] = g_mkCarry.bf[i];
    sv.bm = g_mkCarry.bm;
    g_mkCarry = MaskCarry{};
    if (verify) {  // [DLSS] ReplayVerify: the read E2 leaves out, compared; the fresh one is put back on a difference
      ID3D11BlendState* fb = nullptr;
      float ff[4] = {};
      UINT fm = 0;
      s.ctx->OMGetBlendState(&fb, ff, &fm);
      ::dmask::g_rvBlend.fetch_add(1, std::memory_order_relaxed);
      if (fb != sv.bs || memcmp(ff, sv.bf, sizeof ff) != 0 || fm != sv.bm) {
        ::dmask::g_rvBlendDiff.fetch_add(1, std::memory_order_relaxed);
        if (sv.bs) sv.bs->Release();
        sv.bs = fb;
        for (int i = 0; i < 4; ++i) sv.bf[i] = ff[i];
        sv.bm = fm;
      } else if (fb) {
        fb->Release();
      }
    }
  } else {
    s.ctx->OMGetBlendState(&sv.bs, sv.bf, &sv.bm);
  }
  if (g_mkKind == ::dmask::kRkGlass && MaskReuse()) {
    // E3 (RtLeanOff 8192): the glass replay runs DCS's own pixel shader (below): nothing to save, nothing to put back.
    sv.psRead = false;
    sv.ps = nullptr;
    sv.nInst = 0;
    if (verify) {  // [DLSS] ReplayVerify: DCS's shader as Begin finds it, compared in End with what is bound then
      g_mkPsCheck.nInst = 256;
      s.ctx->PSGetShader(&g_mkPsCheck.ps, g_mkPsCheck.inst, &g_mkPsCheck.nInst);
      g_mkPsCheck.held = true;
    }
  } else {
    s.ctx->PSGetShader(&sv.ps, sv.inst, &sv.nInst);
  }
  if (census) CensusRecord(cls, sv);  // DCS's state as saved, before the mask is bound
  if (g_mkKind == ::dmask::kRkGlass) {
    // The cockpit glass: DCS's own pixel shader again (its second output is the glass's transmittance colour).
    ID3D11RenderTargetView* mine = g_gmMask.rtv[v];
    g_mkBound = true;
    OmPast(s.ctx, 1, &mine, sv.dsv);
    s.ctx->OMSetBlendState(g_gmBlend, nullptr, 0xffffffffu);
    LeanAdd(::dmask::g_gmDraws, kHlLocks);
    return true;
  }
  if (::dmask::IsAlphaEffectKind(g_mkKind)) {
    // An alpha effect: DCS's own pixel shader again (its alpha is the coverage), only the transmittance blend changes.
    ID3D11RenderTargetView* mine = g_pmMask.rtv[v];
    g_mkBound = true;
    OmPast(s.ctx, 1, &mine, sv.dsv);
    s.ctx->OMSetBlendState(g_pmBlend[::dmask::AlphaBlendIndex(g_mkKind, g_mkFxCh)], nullptr, 0xffffffffu);
    LeanAdd(::dmask::g_pmDraws, kHlLocks);
    return true;
  }
  ID3D11RenderTargetView* mine = g_lmMask.rtv[v];
  g_mkBound = true;
  OmPast(s.ctx, 1, &mine, sv.dsv);  // DCS's own entry: not recorded as DCS's bind
  s.ctx->OMSetBlendState(g_lmBlend, nullptr, 0xffffffffu);
  s.ctx->PSSetShader(g_lmPs, nullptr, 0);
  LeanAdd(::dmask::g_lmDraws, kHlLocks);
  return true;
}
void MaskReplayEnd() {
  State& s = g_s;
  MaskSaved& sv = g_mkSaved;
  UINT n = 0;
  for (UINT i = 0; i < 8; ++i) if (sv.rtv[i]) n = i + 1;
  // kSrMaskSave: DCS's UAV slots are almost always all null; one OR over them (vectorized) answers that, and only
  // the saved range is released below (every slot outside [u0, u1) is null: the scan's own finding).
  const bool lean = SmallRt(kSrMaskSave);
  UINT u0 = sv.nUav, u1 = 0;  // DCS's UAV slots [u0, u1) (none: the plain targets restore)
  bool anyUav = true;
  if (lean) {
    uintptr_t any = 0;
    const UINT nu = sv.nUav <= D3D11_1_UAV_SLOT_COUNT ? sv.nUav : D3D11_1_UAV_SLOT_COUNT;
    for (UINT i = 0; i < nu; ++i) any |= reinterpret_cast<uintptr_t>(sv.uav[i]);
    anyUav = any != 0;
  }
  if (anyUav)
    for (UINT i = 0; i < sv.nUav; ++i)
      if (sv.uav[i]) u0 = u0 < i ? u0 : i, u1 = i + 1;
  if (u1) {
    UINT keep[D3D11_1_UAV_SLOT_COUNT];  // append / consume counters left as they are
    for (UINT& k : keep) k = ~0u;
    if (const d3ds::Below below(g_under[kUnOmUav], t_below[kUnOmUav]); g_omUavOrig) g_omUavOrig(s.ctx, n, sv.rtv, sv.dsv, u0, u1 - u0, sv.uav + u0, keep);
    else s.ctx->OMSetRenderTargetsAndUnorderedAccessViews(n, sv.rtv, sv.dsv, u0, u1 - u0, sv.uav + u0, keep);
  } else {
    OmPast(s.ctx, n, sv.rtv, sv.dsv);
  }
  s.ctx->OMSetBlendState(sv.bs, sv.bf, sv.bm);
  if (sv.psRead) {
    s.ctx->PSSetShader(sv.ps, sv.nInst ? sv.inst : nullptr, sv.nInst);
  } else if (g_mkPsCheck.held) {
    // E3 with [DLSS] ReplayVerify: the shader bound now must be the one Begin found (the glass replay set none); on a
    // difference Begin's is put back, as the save / restore would have.
    MaskPsCheck& pc = g_mkPsCheck;
    ID3D11PixelShader* now = nullptr;
    ID3D11ClassInstance* nowInst[256] = {};
    UINT nowN = 256;
    s.ctx->PSGetShader(&now, nowInst, &nowN);
    ::dmask::g_rvPs.fetch_add(1, std::memory_order_relaxed);
    bool same = now == pc.ps && nowN == pc.nInst;
    for (UINT i = 0; same && i < nowN && i < 256; ++i) same = nowInst[i] == pc.inst[i];
    if (!same) {
      ::dmask::g_rvPsDiff.fetch_add(1, std::memory_order_relaxed);
      s.ctx->PSSetShader(pc.ps, pc.nInst ? pc.inst : nullptr, pc.nInst);
    }
    if (now) now->Release();
    for (UINT i = 0; i < nowN && i < 256; ++i) if (nowInst[i]) nowInst[i]->Release();
    pc.Drop();
  }
  if (sv.omKept) MaskSavedUnborrow(sv);             // ReplayLean: the references are g_mkKeep's
  else if (sv.omKeep && !u1) MaskKeepStore(sv);  // and go there from the getter's (bound again above, no UAV)
  for (auto*& r : sv.rtv) if (r) r->Release(), r = nullptr;
  if (sv.dsv) sv.dsv->Release(), sv.dsv = nullptr;
  if (lean) {
    for (UINT i = u0; i < u1; ++i) if (sv.uav[i]) sv.uav[i]->Release(), sv.uav[i] = nullptr;
  } else {
    for (auto*& u : sv.uav) if (u) u->Release(), u = nullptr;
  }
  if (sv.bs) sv.bs->Release(), sv.bs = nullptr;
  if (sv.ps) sv.ps->Release(), sv.ps = nullptr;
  for (UINT i = 0; i < sv.nInst && i < 256; ++i) if (sv.inst[i]) sv.inst[i]->Release(), sv.inst[i] = nullptr;
  sv.nInst = 0;
  sv.psRead = true;
  g_mkBound = false;
  g_mkSavedClean = true;  // every slot filled by the save released and nulled above
  g_cenOmAtEnd = g_cenOmBinds;  // [Log] MaskReplayCensus: DCS's OM binds from here on break "om quiet"
}
void MaskSavedDropSeh() {
  __try {
    MaskSavedDrop();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
  g_mkSaved = MaskSaved{};
  g_mkBound = false;
  g_mkSavedClean = true;
}
void MaskReplayEndSeh() {
  __try {
    MaskReplayEnd();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_mkBroken = true;
    d3ds::OmTouched();  // what is bound now is not known: nothing kept across it
    MaskFailLog("off for the session: a fault while putting DCS's state back after a mask replay");
    MaskSavedDropSeh();  // what the restore did not reach: released, not leaked
  }
}
bool MaskReplayBeginSeh() {
  __try {
    return MaskReplayBegin();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_mkBroken = true;
    MaskFailLog("off for the session: a fault in a mask replay");
  }
  if (g_mkBound) MaskReplayEndSeh();  // DCS's state was swapped: put it back
  else MaskSavedDropSeh();
  return false;
}
// (the caller's MaskReplayEndSeh follows either way: it puts DCS's state back)
bool MaskReplayFxDepthSwitchSeh() {
  __try {
    return MaskReplayFxDepthSwitch();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_mkBroken = true;
    MaskFailLog("off for the session: a fault in a mask replay");
  }
  return false;
}
