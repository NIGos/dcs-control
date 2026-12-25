// The render target and viewport hooks; arming and taking out every in-pass entry
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// Far depth pre-overlay (far_depth.h 5): while an overlay-class pass runs, the
// render target bound (identity) waiting for the viewport that follows it.
bool g_overlayArm = false;
bool g_overlayLdr = false;  // the overlay pass is an OverlayLDRPass (else GUIPass)
ID3D11RenderTargetView* g_ovRtv = nullptr;  // no reference: DCS keeps it bound until the viewport
void FarPreOverlaySeh(ID3D11RenderTargetView* rtv, const D3D11_VIEWPORT& vp);  // below
void OverlayBind(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r) {
  if (c != g_s.ctx) return;
  g_ovRtv = n && r ? r[0] : nullptr;
}
// R74b (cockpit_overlay.h, mask v1.1): while an HMD view's OverlayHDRPass is open with the mask's overlay note, the
// pass's first render target 0 (AddRef'd; cockpit_overlay.h takes it at the pass end) and the first viewport after it.
extern bool g_trOpen;
bool g_cmOvlArm = false;
ID3D11RenderTargetView* g_cmOvlRtv = nullptr;  // reference
D3D11_VIEWPORT g_cmOvlVp{};
bool g_cmOvlWantVp = false;
void CmOvlBind(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r) {
  if (c != g_s.ctx || g_cmOvlRtv || !n || !r || !r[0]) return;
  g_cmOvlRtv = r[0];
  g_cmOvlRtv->AddRef();
  g_cmOvlWantVp = true;
}
void CmOvlViewport(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v) {
  if (c != g_s.ctx || !g_cmOvlWantVp || !n || !v) return;
  g_cmOvlVp = v[0];
  g_cmOvlWantVp = false;
}
void OverlayViewport(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v) {
  if (c != g_s.ctx || !g_ovRtv || !n || !v) return;
  ID3D11RenderTargetView* rtv = g_ovRtv;
  g_ovRtv = nullptr;  // the first viewport after the bind only
  FarPreOverlaySeh(rtv, v[0]);
}
ID3D11DepthStencilView* g_passDsv = nullptr;  // reference
std::atomic<uint64_t> g_armMissed{0}, g_passDsvSeen{0};

ID3D11DepthStencilView* g_traceDsv[4] = {};  // trace: the pass's distinct DSVs in bind order (no references)
int g_traceDsvN = 0;
// DSVs bound during the current GBufferPass, in order, consecutive repeats
// merged (no references: DCS holds them while the pass runs).
ID3D11DepthStencilView* g_seq[8] = {};
D3D11_VIEWPORT g_seqVp[8] = {};  // the first viewport DCS set after each bind (Width 0 = none)
int g_seqN = 0;
// R70: the motion-vector render target (the single R16G16_FLOAT / R16G16B16A16_FLOAT RTV) bound with each recorded DSV,
// while the motion export wants it (g_mvWanted, set by cockpit_mask.h's ConfigureMotion); no references, as g_seq.
std::atomic<bool> g_mvWanted{false};
ID3D11RenderTargetView* g_seqMv[8] = {};
ID3D11RenderTargetView* g_passMv = nullptr;  // reference: the MV RTV of g_passDsv's entry (PickPassDsv)
ID3D11RenderTargetView* g_runMv = nullptr;   // reference: the current run's MV RTV (the latest pass that had one)
std::atomic<uint64_t> g_mvAmbiguous{0};      // a bind with more than one 16-bit float RG / RGBA target
// The MV candidate among a bind's render targets: exactly one R16G16_FLOAT or R16G16B16A16_FLOAT view.
ID3D11RenderTargetView* MvOfBind(UINT n, ID3D11RenderTargetView* const* r) {
  if (!r) return nullptr;
  ID3D11RenderTargetView* found = nullptr;
  int count = 0;
  for (UINT k = 0; k < n && k < 8; ++k) {
    if (!r[k]) continue;
    D3D11_RENDER_TARGET_VIEW_DESC d{};
    r[k]->GetDesc(&d);
    if ((d.Format == DXGI_FORMAT_R16G16_FLOAT || d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) &&
        d.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D && d.Texture2D.MipSlice == 0) {
      found = r[k];
      ++count;
    }
  }
  if (count > 1) {
    g_mvAmbiguous++;
    return nullptr;
  }
  return found;
}
// R69: a GBufferPass begin was seen by this install since the last end. The entries above are DCS's views WITHOUT a
// reference, valid only while that pass runs: a pass end whose begin came before an install (a reinstall mid-pass)
// must not use them (live: an AddRef on a released DSV, 0xc0000005 in PickPassDsv after a CockpitDepthExport toggle).
bool g_gbBegun = false;
void KeepDsv(ID3D11DeviceContext* c, ID3D11DepthStencilView* d) {
  if (!d || c != g_s.ctx) return;
  if (g_traceDsvN < 4 && (!g_traceDsvN || g_traceDsv[g_traceDsvN - 1] != d)) g_traceDsv[g_traceDsvN++] = d;
  if (g_seqN && g_seq[g_seqN - 1] == d) return;
  if (g_seqN == 8) {
    memmove(g_seq, g_seq + 1, sizeof(g_seq) - sizeof(g_seq[0]));
    memmove(g_seqVp, g_seqVp + 1, sizeof(g_seqVp) - sizeof(g_seqVp[0]));
    --g_seqN;
  }
  g_seqVp[g_seqN] = D3D11_VIEWPORT{};
  g_seqMv[g_seqN] = nullptr;
  g_seq[g_seqN++] = d;
}
// R70: the MV target bound with the DSV just recorded (the latest bind of that entry that had one wins).
void KeepMv(ID3D11DeviceContext* c, ID3D11DepthStencilView* d, UINT n, ID3D11RenderTargetView* const* r) {
  if (!d || c != g_s.ctx ||
      !g_mvWanted.load(std::memory_order_relaxed) || !g_seqN || g_seq[g_seqN - 1] != d)
    return;
  if (ID3D11RenderTargetView* mv = MvOfBind(n, r)) g_seqMv[g_seqN - 1] = mv;
}
// With DLSS each view renders at its own resolution (measured: periphery
// 476x468, focus 1176x1164) while the default frame buffer is 816x804, so
// the viewport must be the one set inside the pass.
// false while the OM / viewport entries are in only to re-arm the upload
// entries (the forward cockpit pass's arm, ArmUsOnly): no DSV / viewport
// capture, no pre-overlay bind tracking.
bool g_omCapture = true;
// [Perception] CockpitTrueIpdFrameDump: an HMD view's OverlayLDRPass / GUIPass is open while a dump captures it
// (DumpPassBoundary): the OM / viewport hooks report its render target binds to cockpit_ipd.h, whichever feature
// holds the arm (also an uploads-only arm, whose OM entries are re-arm points only). g_dumpArm: the arm is the
// dump's own (taken when no other feature held one; given back at the pass end).
bool g_dumpPass = false, g_dumpArm = false;
extern bool g_geoActive;  // R41 GeoOnlyProbe (defined with the probes below)
extern uint64_t g_geoVps;
void STDMETHODCALLTYPE OmPast(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d) {
  const d3ds::Below below(g_under[kUnOm], t_below[kUnOm]);
  g_omOrig(c, n, r, d);
}
void STDMETHODCALLTYPE VpPast(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v) {
  const d3ds::Below below(g_under[kUnVp], t_below[kUnVp]);
  g_vpOrig(c, n, v);
}
void STDMETHODCALLTYPE VpHook(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v) {
  FD_CAME_BACK(kUnVp, g_vpSlot, VpFn, g_vpOrig, c, , c, n, v)
  HookBusy busy;
  const bool mine = HookMine(c);
  if (g_dumpPass && mine && n && v) ckipd::DumpVpSet(v[0]);
  if (g_omCapture && mine && n && v && g_seqN && g_seqVp[g_seqN - 1].Width == 0) g_seqVp[g_seqN - 1] = v[0];
  // Pre-overlay: copied before DCS's call (the copy reads the target only;
  // the viewport is not needed bound for it).
  if (mine && g_omCapture && g_overlayArm) OverlayViewport(c, n, v);
  if (mine && g_omCapture && g_cmOvlArm) CmOvlViewport(c, n, v);  // R74b
  if (g_geoActive && mine && n && v) {  // R41 [Suite] GeoOnlyProbe: every triangle set up, no pixel written
    D3D11_VIEWPORT off[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    const UINT m = std::min<UINT>(n, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE);
    for (UINT i = 0; i < m; ++i) off[i] = D3D11_VIEWPORT{-64.0f, -64.0f, 16.0f, 16.0f, v[i].MinDepth, v[i].MaxDepth};
    ++g_geoVps;
    VpPast(c, m, off);
  } else {
    VpPast(c, n, v);
  }
  if (starsz::g_held.on && StarHere(c)) starsz::Guarded([&] { starsz::ViewportNow(c, g_szView); });  // [Color] StarSize
  if (mine) InPassRearm(), g_lastCall = 5;
}
D3D11_VIEWPORT g_passVp{};  // the viewport that goes with g_passDsv (Width 0 = unknown)
// The DSV bound when the GBufferPass began: DCS's default frame buffer
// (identity only, no reference).
ID3D11DepthStencilView* g_beginDsv = nullptr;
// At a GBufferPass end: the last DSV the pass bound other than the one bound
// before it (DCS's default frame buffer); if the pass bound none other, the
// one it bound last; if it bound none, the one bound now when it is still
// the one from before the pass (the pass drew into it). AddRef'd into
// g_passDsv with its viewport.
void PickPassDsv() {
  g_passVp = D3D11_VIEWPORT{};
  int at = -1;
  for (int i = g_seqN - 1; i >= 0; --i)
    if (g_seq[i] != g_beginDsv) {
      g_passDsv = g_seq[i];
      g_passVp = g_seqVp[i];
      at = i;
      break;
    }
  if (!g_passDsv && g_seqN) {
    g_passDsv = g_seq[g_seqN - 1];
    g_passVp = g_seqVp[g_seqN - 1];
    at = g_seqN - 1;
  }
  if (g_passMv) g_passMv->Release();  // R70
  g_passMv = (at >= 0 && g_passDsv) ? g_seqMv[at] : nullptr;
  if (g_passMv) g_passMv->AddRef();
  if (g_passDsv) {
    g_passDsv->AddRef();
  } else {
    ID3D11DepthStencilView* cur = nullptr;
    g_s.ctx->OMGetRenderTargets(0, nullptr, &cur);
    if (cur && cur == g_beginDsv && g_lastArmOk)
      g_passDsv = cur;  // keeps the reference (seen: the pass bound nothing else)
    else if (cur)
      cur->Release();
  }
  g_seqN = 0;
}
// Cockpit ipd phase 2: the depth texture the current G-buffer pass rendered
// into (as PickPassDsv: the last DSV bound other than the default frame buffer).
ID3D11Resource* PassDepthTexNow() {
  ID3D11DepthStencilView* d = nullptr;
  for (int i = g_seqN - 1; i >= 0; --i)
    if (g_seq[i] != g_beginDsv) {
      d = g_seq[i];
      break;
    }
  if (!d) return nullptr;
  ID3D11Resource* r = nullptr;
  d->GetResource(&r);
  if (r) r->Release();  // identity only
  return r;
}
extern uint64_t g_cenOmBinds;  // [Log] MaskReplayCensus (defined with the census, below)
extern uint64_t g_mkOmEpoch;   // [DLSS] ReplayLean (MaskKeep, below): every bind on DCS's context seen here, every arm
void STDMETHODCALLTYPE OmHook(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r,
                              ID3D11DepthStencilView* d) {
  FD_CAME_BACK(kUnOm, g_omSlot, OmFn, g_omOrig, c, , c, n, r, d)
  HookBusy busy;
  const bool mine = HookMine(c);
  if (g_dumpPass && mine) ckipd::DumpOmBind(n && r ? r[0] : nullptr);
  if (g_omCapture && mine) {
    KeepDsv(c, d);
    KeepMv(c, d, n, r);  // R70
    if (g_overlayArm) OverlayBind(c, n, r);
    if (g_cmOvlArm) CmOvlBind(c, n, r);  // R74b
  }
  OmPast(c, n, r, d);
  if (mine) ++g_mkOmEpoch;
  if (mine && ::dmask::g_census.load(std::memory_order_relaxed)) ++g_cenOmBinds;  // [Log] MaskReplayCensus
  if (mine) InPassRearm(), g_lastCall = 4;
}
void STDMETHODCALLTYPE OmUavHook(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r,
                                 ID3D11DepthStencilView* d, UINT us, UINT un, ID3D11UnorderedAccessView* const* u,
                                 const UINT* ic) {
  FD_CAME_BACK(kUnOmUav, g_omUavSlot, OmUavFn, g_omUavOrig, c, , c, n, r, d, us, un, u, ic)
  HookBusy busy;
  const bool mine = HookMine(c);
  if (g_dumpPass && mine && n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL)
    ckipd::DumpOmBind(n && r ? r[0] : nullptr);
  if (g_omCapture && mine && n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) {
    KeepDsv(c, d);
    KeepMv(c, d, n, r);  // R70
    if (g_overlayArm) OverlayBind(c, n, r);
    if (g_cmOvlArm) CmOvlBind(c, n, r);  // R74b
  }
  {
    const d3ds::Below below(g_under[kUnOmUav], t_below[kUnOmUav]);
    g_omUavOrig(c, n, r, d, us, un, u, ic);
  }
  if (mine) ++g_mkOmEpoch;
  if (mine && ::dmask::g_census.load(std::memory_order_relaxed)) ++g_cenOmBinds;  // [Log] MaskReplayCensus
  if (mine) InPassRearm();
}

// overlay: an overlay-class pass (pre-overlay copy; no upload hook).
std::atomic<uint64_t> g_omSkipForeign{0};
// The OM / viewport slots (resolved once); false when unknown.
bool OmSlots() {
  if (g_omSlot < 0) {
    g_omSlot = DcsQv_ContextSlot("OMSetRenderTargets");
    g_omUavSlot = DcsQv_ContextSlot("OMSetRenderTargetsAndUnorderedAccessViews");
    g_vpSlot = DcsQv_ContextSlot("RSSetViewports");
    for (int k = 0; k < kTpCount; ++k) g_tpSlot[k] = DcsQv_ContextSlot(kTpNames[k]);
  }
  return g_omSlot >= 0 && g_omUavSlot >= 0 && g_vpSlot >= 0;
}
bool UsSlots() {
  if (g_usSlot < 0) {
    g_usSlot = DcsQv_ContextSlot("UpdateSubresource");
    g_us1Slot = DcsQv_ContextSlot("UpdateSubresource1");
  }
  return g_usSlot >= 0 && g_us1Slot >= 0;
}
// The upload entries into vt (DCS's current ones become the originals);
// false when they are ours already (a stale arm, should not happen).
bool ArmUsEntries(void** vt) {
  if (vt[g_usSlot] == reinterpret_cast<void*>(&UsHook) || vt[g_us1Slot] == reinterpret_cast<void*>(&Us1Hook))
    return false;
  // The table still in d3d11's after-Flush state (a Flush since the last call through it): put back to its normal
  // entries first, else the first draw / copy / clear of the pass would replace our hooks with them.
  if (UsToggled(vt) && GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed)) {
    NormalizeTable(vt);
    ckipd::g_st.tblNormArm++;
  }
  g_under[kUnUs].Take(vt[g_usSlot]), g_under[kUnUs1].Take(vt[g_us1Slot]);
  g_usOrig = reinterpret_cast<UsFn>(vt[g_usSlot]);
  g_us1Orig = reinterpret_cast<Us1Fn>(vt[g_us1Slot]);
  FdWriteSlot(&vt[g_usSlot], reinterpret_cast<void*>(&UsHook));
  FdWriteSlot(&vt[g_us1Slot], reinterpret_cast<void*>(&Us1Hook));
  g_usArmed = true;
  return true;
}
// The upload entries back (ours only: an entry d3d11 switched after our last
// re-arm stays d3d11's). True when both were still ours.
bool DisarmUsEntries(void** vt) {
  bool ok = true;
  if (vt[g_usSlot] == reinterpret_cast<void*>(&UsHook))
    FdWriteSlot(&vt[g_usSlot], reinterpret_cast<void*>(g_usOrig));
  else
    ok = false;
  if (vt[g_us1Slot] == reinterpret_cast<void*>(&Us1Hook))
    FdWriteSlot(&vt[g_us1Slot], reinterpret_cast<void*>(g_us1Orig));
  else
    ok = false;
  g_usOrig = reinterpret_cast<UsFn>(g_under[kUnUs].Rest(reinterpret_cast<void*>(g_usOrig)));
  g_us1Orig = reinterpret_cast<Us1Fn>(g_under[kUnUs1].Rest(reinterpret_cast<void*>(g_us1Orig)));
  if (!ok) fdexport::g_usLost++;  // lost after the last re-arm chance (diagnostic)
  g_usArmed = false;
  return ok;
}
bool InD3d11(const void* p);  // below (R47)
// R48: one rule for every toggle-point arm, counted when it leaves a point out (before, R49's skips were silent and
// the basic points and R32's Unmap point took any pointer). The state-call points (kTpBasic..): d3d11's own entry
// only (R47 / R49: the split filter owns several of these slots). The basic points (Flush, Map, GetData, Unmap): not
// over another hook of this payload (gpu_dedup.h's Map / Unmap hooks re-arm after every call they forward, taking
// whatever is there as d3d11's: the same mutual forwarding); a third-party hook there is chained over as before.
std::atomic<uint64_t> g_tpSkipForeign{0};
inline bool TpSlotFree(void** vt, int k) {
  if (g_tpSlot[k] < 0 || vt[g_tpSlot[k]] == TogglePointHook(k)) return false;
  const void* cur = vt[g_tpSlot[k]];
  if (InD3d11(cur) || (k < kTpBasic && !d3ds::InPayload(cur))) return true;
  g_tpSkipForeign.fetch_add(1, std::memory_order_relaxed);
  return false;
}
// The OM / viewport entries into vt; false when unknown or ours already.
bool ArmOmEntries(void** vt) {
  if (!OmSlots()) return false;
  void* om = vt[g_omSlot];
  void* omu = vt[g_omUavSlot];
  void* vp = vt[g_vpSlot];
  if (om == reinterpret_cast<void*>(&OmHook) || omu == reinterpret_cast<void*>(&OmUavHook) ||
      vp == reinterpret_cast<void*>(&VpHook))
    return false;  // a stale arm (should not happen)
  g_under[kUnOm].Take(om), g_under[kUnOmUav].Take(omu), g_under[kUnVp].Take(vp);
  g_omOrig = reinterpret_cast<OmFn>(om);
  g_omUavOrig = reinterpret_cast<OmUavFn>(omu);
  g_vpOrig = reinterpret_cast<VpFn>(vp);
  FdWriteSlot(&vt[g_omSlot], reinterpret_cast<void*>(&OmHook));
  FdWriteSlot(&vt[g_omUavSlot], reinterpret_cast<void*>(&OmUavHook));
  FdWriteSlot(&vt[g_vpSlot], reinterpret_cast<void*>(&VpHook));
  ++g_mkOmEpoch;  // binds before this arm were not seen
  // The toggle points (Flush, Map, GetData: not among d3d11's toggled entries): a toggle repaired right after it.
  for (int k = 0; k < kTpCount; ++k) {
    g_tpArmed[k] = false;
    if (k >= kTpBasic && !g_tpExtended) continue;
    if (k == kTpUnmap && !g_tpCk) continue;  // R32: cockpit ipd's arms only
    // R49: the state-call points (an overlay pass's own arm, cockpit ipd's d3d11 overlay path) only over d3d11's
    // own entry: never into a slot the split filter owns (mutual forwarding, see InD3d11 below). R48: TpSlotFree.
    if (!TpSlotFree(vt, k)) continue;
    if (k < kTpBasic) g_under[kUnTp + k].Take(vt[g_tpSlot[k]]);
    g_tpOrig[k] = vt[g_tpSlot[k]];
    FdWriteSlot(&vt[g_tpSlot[k]], TogglePointHook(k));
    g_tpArmed[k] = true;
  }
  return true;
}
// The overlay passes' state-call toggle points into an arm held by another feature (a nested overlay pass);
// DisarmTpExtended takes them out again at the overlay pass end (DisarmOmEntries too, when it comes first).
// R49: cockpit ipd's nested d3d11 overlay path uses ArmTpExtendedD3d11Only too (the unguarded variant is gone).
bool g_tpAddedExt = false;
// R47: the colour pass's tone-map arm takes only the state-call points whose entry is d3d11's own. The split
// filter (split_filter.h) hooks VS/PS shader, constant buffer, sampler, layout, topology and raster entries and puts
// its hook back whenever it finds another pointer there, taking that pointer as its original: with ours in such a
// slot (ours forwarding to its hook, its hook forwarding to ours) a call recursed until the stack ran out (live
// 2026-10-16 21:24 / 21:42 / 21:45: DCS gone without a crash report as soon as the tone maps were swapped). The
// points d3d11 was seen submitting in (PSSetShaderResources, VSSetShaderResources, IASetVertexBuffers,
// IASetIndexBuffer, GSSetShader) are not among the split filter's.
bool InD3d11(const void* p) {
  static uintptr_t lo = 0, hi = 0;  // d3d11.dll's image (loaded before any context exists; never unloaded under DCS)
  if (!lo) {
    // r2-nodlss5: the system's by full path (a game folder's d3d11.dll of another program must not stand in for it).
    if (const HMODULE d3d = d3ds::SystemD3d11()) {
      const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(d3d);
      const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const uint8_t*>(d3d) + dos->e_lfanew);
      hi = reinterpret_cast<uintptr_t>(d3d) + nt->OptionalHeader.SizeOfImage;
      lo = reinterpret_cast<uintptr_t>(d3d);
    }
  }
  const uintptr_t a = reinterpret_cast<uintptr_t>(p);
  return lo && a >= lo && a < hi;
}
const bool g_inD3d11Registered = (d3ds::g_inD3d11 = &InD3d11, true);  // F1 (d3dstate.h AdoptableOrig)
void ArmTpExtendedD3d11Only(void** vt) {
  for (int k = kTpBasic; k < kTpCount; ++k) {
    if (g_tpArmed[k] || !TpSlotFree(vt, k)) continue;  // d3d11's own entry only (R48: counted)
    g_tpOrig[k] = vt[g_tpSlot[k]];
    FdWriteSlot(&vt[g_tpSlot[k]], TogglePointHook(k));
    g_tpArmed[k] = true;
    g_tpAddedExt = true;
  }
}
// [Color] StarSize: the geometry stage's setters into the star pass's arm, whoever's it is; out again at the pass end (DisarmOmEntries too,
// when it comes first). True when GSSetShader is our hook's.
uint32_t g_tpAddedGs = 0;  // the points added, bits of TogglePoint
bool ArmTpGs(void** vt) {
  for (int k : {kTpGSSetShader, kTpGSSetCB, kTpGSSetCB1, kTpGSSetSRV}) {
    if (g_tpArmed[k] || !TpSlotFree(vt, k)) continue;
    g_tpOrig[k] = vt[g_tpSlot[k]];
    FdWriteSlot(&vt[g_tpSlot[k]], TogglePointHook(k));
    g_tpArmed[k] = true;
    g_tpAddedGs |= 1u << k;
  }
  return g_tpArmed[kTpGSSetShader];
}
void DisarmTpGs(void** vt) {
  for (int k = 0; k < kTpCount; ++k) {
    if (!(g_tpAddedGs >> k & 1) || !g_tpArmed[k]) continue;
    if (vt && vt[g_tpSlot[k]] == TogglePointHook(k)) FdWriteSlot(&vt[g_tpSlot[k]], g_tpOrig[k]);
    g_tpArmed[k] = false;
  }
  g_tpAddedGs = 0;
}
// R32's Unmap toggle point into another feature's arm while a cockpit pass is nested in it (the cpu path's
// observer reads a mapped effect buffer at its Unmap); out again at the nested pass's end.
void ArmTpUnmap(void** vt) {
  if (!vt || g_tpArmed[kTpUnmap] || !TpSlotFree(vt, kTpUnmap)) return;  // R48: not over a hook of ours
  g_under[kUnTp + kTpUnmap].Take(vt[g_tpSlot[kTpUnmap]]);
  g_tpOrig[kTpUnmap] = vt[g_tpSlot[kTpUnmap]];
  FdWriteSlot(&vt[g_tpSlot[kTpUnmap]], TogglePointHook(kTpUnmap));
  g_tpArmed[kTpUnmap] = true;
  g_tpAddedUnmap = true;
}
void DisarmTpUnmap(void** vt) {
  if (!g_tpAddedUnmap) return;
  g_tpAddedUnmap = false;
  if (g_tpArmed[kTpUnmap] && vt && vt[g_tpSlot[kTpUnmap]] == TogglePointHook(kTpUnmap))
    FdWriteSlot(&vt[g_tpSlot[kTpUnmap]], g_tpOrig[kTpUnmap]);
  if (g_tpArmed[kTpUnmap]) g_tpOrig[kTpUnmap] = g_under[kUnTp + kTpUnmap].Rest(g_tpOrig[kTpUnmap]);
  g_tpArmed[kTpUnmap] = false;
}
void DisarmTpExtended(void** vt) {
  if (!g_tpAddedExt) return;
  g_tpAddedExt = false;
  for (int k = kTpBasic; k < kTpCount; ++k) {
    if (g_tpArmed[k] && vt && vt[g_tpSlot[k]] == TogglePointHook(k)) FdWriteSlot(&vt[g_tpSlot[k]], g_tpOrig[k]);
    g_tpArmed[k] = false;
  }
}
// True when OMSetRenderTargets was still ours (the others are put back when ours).
bool DisarmOmEntries(void** vt) {
  bool missed = false;
  if (vt[g_omSlot] == reinterpret_cast<void*>(&OmHook))
    FdWriteSlot(&vt[g_omSlot], reinterpret_cast<void*>(g_omOrig));
  else
    missed = true;
  if (vt[g_omUavSlot] == reinterpret_cast<void*>(&OmUavHook))
    FdWriteSlot(&vt[g_omUavSlot], reinterpret_cast<void*>(g_omUavOrig));
  if (vt[g_vpSlot] == reinterpret_cast<void*>(&VpHook))
    FdWriteSlot(&vt[g_vpSlot], reinterpret_cast<void*>(g_vpOrig));
  for (int k = 0; k < kTpCount; ++k) {
    if (g_tpArmed[k] && vt[g_tpSlot[k]] == TogglePointHook(k))
      FdWriteSlot(&vt[g_tpSlot[k]], g_tpOrig[k]);
    if (g_tpArmed[k] && k < kTpBasic) g_tpOrig[k] = g_under[kUnTp + k].Rest(g_tpOrig[k]);
    g_tpArmed[k] = false;
  }
  g_omOrig = reinterpret_cast<OmFn>(g_under[kUnOm].Rest(reinterpret_cast<void*>(g_omOrig)));
  g_omUavOrig = reinterpret_cast<OmUavFn>(g_under[kUnOmUav].Rest(reinterpret_cast<void*>(g_omUavOrig)));
  g_vpOrig = reinterpret_cast<VpFn>(g_under[kUnVp].Rest(reinterpret_cast<void*>(g_vpOrig)));
  g_tpAddedExt = false;
  g_tpAddedUnmap = false;
  g_tpAddedGs = 0;
  return !missed;
}

// True when this call armed (false: no context, foreign hooks, unknown slots,
// or an arm is held already, by the caller's own feature or another one).
bool ArmOm(bool overlay = false) {
  State& s = g_s;
  if (!s.ctx || g_armTable || g_fault.Stopped() || g_cycleLatched.load(std::memory_order_relaxed)) return false;
  // The D3D meter re-arms OMSetRenderTargets* itself (ForeignTableHooks; gpu_dedup.h did too until R107):
  // no in-pass arm while it holds the table.
  if (d3ds::g_vtblCount.load(std::memory_order_relaxed) > 0) {
    g_omSkipForeign++;
    return false;
  }
  // r2-nodlss5: a table in d3d11's first-call state is re-validated before any entry of this arm is written.
  if (GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed)) RevalidateTable(s.ctx);
  void** vt = *reinterpret_cast<void***>(s.ctx);
  if (!ArmOmEntries(vt)) return false;
  g_armTable = vt;
  g_omCapture = true;
  // Far depth / cockpit ipd: the cPerView uploads, only while something uses them.
  g_usArmed = false;
  const bool wantUs = !overlay && (fdexport::WantUploads() || ckipd::WantUploads());
  if (wantUs && ForeignTableHooks()) fdexport::g_usSkipForeign++;
  if (wantUs && !ForeignTableHooks() && UsSlots()) ArmUsEntries(vt);
  return true;
}

void DisarmUsOnly();
void DisarmOm() {
  if (g_usOnlyArm) {
    // The forward cockpit pass's own arm: closed at that pass's end
    // (CockpitIpdBoundary), never by another feature's pass end. With no
    // cockpit pass open (uninstall, an end that never came) it goes here.
    if (ckipd::PassOpen()) return;
    return DisarmUsOnly();
  }
  void** vt = g_armTable;
  if (!vt) return;
  if (g_fwdNested && g_usArmed && ckipd::PassOpen()) {
    // The feature whose arm a forward cockpit pass nested in ends first: the
    // arm passes to the forward pass (upload entries kept; OM / viewport kept
    // for the re-arm only; draws out). Its end removes it (DisarmUsOnly).
    DisarmDraws();
    g_ovlAddedDraws = false;
    g_omCapture = false;
    g_usOnlyOm = true;
    g_usOnlyArm = true;
    g_fwdNested = g_fwdAddedUs = false;
    g_ovRtv = nullptr;
    ckipd::g_st.fwdHandover++;
    return;
  }
  g_fwdNested = g_fwdAddedUs = false;
  DisarmDraws();
  const bool missed = !DisarmOmEntries(vt);
  if (missed) fdexport::g_omLost++;
  g_lastUsOk = false;
  if (g_usArmed) g_lastUsOk = DisarmUsEntries(vt);
  if (missed && !g_seqN) g_armMissed++;
  g_lastArmOk = !missed;
  g_armTable = nullptr;
  g_ovRtv = nullptr;
  g_ckLightArm = false;
}

// Cockpit ipd: a pass whose cPerView uploads are wanted without the OM /
// viewport capture (TransparentCockpitPass, watched cockpit passes). Never
// with another module's hooks in the table.
//  - No arm held: its own arm. The upload entries, and the OM / viewport
//    entries only as re-arm points (g_omCapture false: nothing captured).
//    d3d11 switches the update entries after a Flush / ExecuteCommandList
//    (UsRearm); an uploads-only arm with no other entry of ours could only
//    re-arm after an upload it saw, so a switch between the pass begin and
//    the binder's first cPerView upload sent that upload past us (live
//    2026-10-13: 17 of 20776 forward passes, logged "not armed" by a
//    classification slip in PassEnd; the counters showed the arm itself never
//    failed). DCS binds the pass's frame buffer and viewport before its draws,
//    so the OM / viewport hooks put the upload entries back before the upload.
//  - Another feature's in-pass arm held (far depth HDR / overlay arm, the
//    overlay trace, the verify trace; all ArmOm, same table): nested. Its
//    upload entries are shared (or added when it has none, and removed again
//    at the forward pass end); if that feature's pass ends first, the arm
//    passes to the forward pass (DisarmOm), so neither end cuts the other's
//    entries.
// draws: the draw entries too (own arm only; unused today).
bool ArmUsOnly(bool draws = false) {
  State& s = g_s;
  if (!s.ctx || g_usOnlyArm || g_fwdNested || g_fault.Stopped()) return false;
  if (ForeignTableHooks()) {
    fdexport::g_usSkipForeign++;
    return false;
  }
  if (!UsSlots()) return false;
  void** vt = *reinterpret_cast<void***>(s.ctx);
  if (g_armTable) {
    if (draws || g_armTable != vt) return false;
    if (g_usArmed) {
      UsRearm();
    } else {
      if (!ArmUsEntries(vt)) return false;
      g_fwdAddedUs = true;
    }
    ArmTpUnmap(vt);  // R32: the cockpit pass's own toggle point in the shared arm (out again at its end)
    g_fwdNested = true;
    ckipd::g_st.fwdNested++;
    return true;
  }
  if (!ArmUsEntries(vt)) return false;
  g_armTable = vt;
  g_tpExtended = draws;  // an overlay pass's own arm: its state-call toggle points too
  g_tpCk = true;         // cockpit ipd's own arm: R32's Unmap point too
  g_usOnlyOm = ArmOmEntries(vt);
  g_tpExtended = false;
  g_tpCk = false;
  g_omCapture = false;
  if (draws) ArmDraws();  // before g_usOnlyArm: ArmDraws refuses the forward arm to other callers
  g_usOnlyArm = true;
  return true;
}
// The forward cockpit pass's end (and the uninstall through DisarmOm): its own
// arm out, or its share of another feature's arm.
void DisarmUsOnly() {
  if (g_fwdNested) {
    g_fwdNested = false;
    if (g_ovlAddedDraws) DisarmDraws();  // added for a nested overlay pass: the outer arm had none
    g_ovlAddedDraws = false;
    void** vt = g_armTable;
    DisarmTpExtended(vt);
    DisarmTpUnmap(vt);
    if (g_fwdAddedUs && g_usArmed && vt) DisarmUsEntries(vt);  // the outer arm had no upload entries
    g_fwdAddedUs = false;
    return;
  }
  if (!g_usOnlyArm) return;
  g_usOnlyArm = false;
  g_omCapture = true;
  void** vt = g_armTable;
  if (!vt) {
    g_usOnlyOm = false;
    return;
  }
  DisarmDraws();
  if (g_usOnlyOm) DisarmOmEntries(vt);
  g_usOnlyOm = false;
  if (g_usArmed) DisarmUsEntries(vt);
  g_armTable = nullptr;
  g_ovRtv = nullptr;
}
