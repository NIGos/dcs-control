// The G-buffer pass: begin, end, the world item traces
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

void GbBegin(void* pass, void* ctx) {
  if (t_gbDepth++ > 0) {  // nested (not expected): the inner execution is left alone
    g_st.nested++;
    return;
  }
  if (t_cls != kClsNone) {  // inside another class's pass (not expected): left alone
    t_gbForeign = true;
    g_st.nested++;
    return;
  }
  t_gbForeign = false;
  t_cls = kClsNone;
  t_view = -1;
  t_capOnly = false;
  t_uploads = t_patchedN = 0;
  t_sm = 0xffff;
  t_tag = 0;
  if (!WantUploads()) return;
  g_st.gbExecs++;
  void** vec = gbpass::ItemVector(pass, ctx);
  gbrec::CollKey key;
  void* rg = nullptr;
  if (!vec || !gbrec::ExecKeyGuarded(vec, ctx, &key, &rg)) {
    g_st.idFail++;
    return;
  }
  t_sm = key.sm;
  t_tag = key.tag;
  if (key.sm != gbrec::kSmCockpit) {
    // The ownship (CockpitTrueIpdOwnship): an HMD view's world G-buffer / decal execution after that view's cockpit
    // execution this frame (MFD sensor views run before view 0's cockpit pass: never).
    const int ot = g_s.hmdOrd;
    const int ownship = g_cfgOwnship.load(std::memory_order_relaxed);
    // In view 0 DCS may still have last frame's right eye. Use a same-frame pair on a moving aircraft.
    if ((key.sm == 0 || key.sm == 3) && g_logLeft.load(std::memory_order_relaxed) > 0)
      WorldTrace(vec, ot, key.tag, key.sm == 0 ? kTraceWorld : kTraceDecal);
    if ((key.sm == 0 || key.sm == 3) && ownship && g_s.lastHmdCount >= 2 &&
        ot >= 0 && ot <= 3 && g_f.v[ot].gbCk > 0) {
      if (key.sm == 0 && ot == 0 && g_ownLockFrame != g_frame) {
        g_ownLockFrame = g_frame;
        OwnConsumeEvents();
        OwnLockStep(vec);
      }
      // Stage 2 with the recorder on: it keeps the execution (gb_rec.h); else stage 1.
      const bool stage2 = ownship == 2 && gbrec::Active();
      if (OwnMoves() && (stage2 ? OwnBegin2(ot) : OwnBegin(vec, ot))) {
        t_cls = kClsOwn;
        t_view = ot;
        if (!stage2) gbrec::t_ownAside = true;  // the recorder steps aside for this execution (its vector is ours)
        g_ownPasses++;
      }
    }
    return;
  }
  g_st.ckExecs++;
  if (key.tag != 600) {
    g_st.tagOther++;
    if (!g_loggedTag) Log("cockpit ipd: cockpit G-buffer execution with viewport tag %u (600 expected); counted", key.tag);
    g_loggedTag = true;
  }
  const State& s = g_s;
  const int t = s.hmdOrd;
  if (s.lastHmdCount < 2 || t > 3 || t >= s.lastHmdCount) {
    g_st.ckNotHmd++;
    return;
  }
  Frame& f = g_f;
  // A frame that is off still records each view's first upload (capture
  // only, forwarded as DCS's): the gPrevFrameViewProj check needs every view
  // of every frame, also to recover after a refuted frame.
  bool cap = f.off;
  if (!cap) {
    ViewFrame& vf = f.v[t];
    ++f.ckTotal;
    if (++vf.gbCk > 1 || f.ckTotal > 4) {  // a second cockpit pass in this view: the rest of the frame as DCS's
      f.off = true;
      f.offTail = true;
      g_st.offMulti++;
      if (f.anyPatched) g_offNext = true;
      cap = true;
    } else if (t > 0 && !f.v[0].done) {  // view 0 was not handled: the whole frame as DCS's
      f.off = true;
      f.offTail = true;
      g_st.offView0++;
      cap = true;
    }
  }
  t_cls = kClsGb;
  t_view = t;
  t_capOnly = cap;
  if (cap) {
    g_st.capOnly++;
    return;
  }
  if (!g_loggedView[t]) {
    g_loggedView[t] = true;
    Log("cockpit ipd: first cockpit G-buffer execution of HMD view %d (tag %u)", t, key.tag);
  }
  // The context's item vectors (the forward passes' too), at the offset GraphicsCore's own code gave the G-buffer pass
  // hook this runs in (gbpass::g_layout, the manifest's gc.gbufferPass.vectors; 0x438 on the analysed build): the one
  // ItemVector read `vec` through above, so a build that moves the field moves this read with it.
  g_itemBase = *reinterpret_cast<uint8_t**>(*static_cast<uint8_t**>(ctx) + gbpass::g_layout.vectors);
  g_itemRg = rg;
  if (g_logLeft.load(std::memory_order_relaxed) > 0 && g_itemDumps < 8) ItemSnap(vec, t);  // (DCS's own vector)
  t_helmetSrc.valid = false;
  HelmetSwap(vec);
}
// Trace: a forward cockpit pass's items (SimplePassData: vector [[ctx]+0x438] + word[[pass+0x68]+0x38] * 24),
// with the base of the frame's G-buffer execution.
void FwdItemTraceRaw(void* pass, int t) {
  if (!g_itemBase || g_fwdItemDumps >= 8) return;
  const uint8_t* node = *reinterpret_cast<uint8_t* const*>(static_cast<uint8_t*>(pass) + 0x68);
  if (!node) return;
  const int16_t idx = *reinterpret_cast<const int16_t*>(node + 0x38);
  if (idx < 0) return;
  ++g_fwdItemDumps;
  ItemSnap(reinterpret_cast<void**>(g_itemBase + static_cast<int64_t>(idx) * 24), t);
  Log("cockpit ipd item trace: the next list is a forward cockpit pass's");
  ItemLog(g_f.v[t]);
}
// A forward cockpit pass's item vector (SimplePassData: [[ctx]+0x438] + word[[pass+0x68]+0x38] *
// 24), with the base of this frame's cockpit G-buffer execution (the same render context); nullptr when unknown.
void** FwdItemVectorRaw(void* pass) {
  if (!g_itemBase || !g_itemRg) return nullptr;
  const uint8_t* node = *reinterpret_cast<uint8_t* const*>(static_cast<uint8_t*>(pass) + 0x68);
  if (!node) return nullptr;
  const int16_t idx = *reinterpret_cast<const int16_t*>(node + 0x38);
  size_t n = 0;
  if (idx < 0 || !gbrec::CollDescs(g_itemRg, &n) || static_cast<size_t>(idx) >= n) return nullptr;
  return reinterpret_cast<void**>(g_itemBase + static_cast<int64_t>(idx) * 24);
}
void** FwdItemVector(void* pass) {
  __try {
    return FwdItemVectorRaw(pass);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return nullptr;
  }
}
void FwdItemTrace(void* pass, int t) {
  __try {
    FwdItemTraceRaw(pass, t);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_itemView = -1;
  }
}

// Trace (CockpitTrueIpdLog, diagnostics for R31 R3 / the AH-64D's second crew member): a world G-buffer execution's
// (sm 0) entries of HMD views 0 / 1, the first kWorldTraceMax per load: the entry classes (NGModel SceneRenderable or
// another vtable, as module+rva), and the SceneRenderable items whose origin lies within kWorldTraceDist of DCS's eye
// midpoint, grouped by model path (count, instances, nearest / farthest, the nearest's offset right / up / forward),
// with the renderable's pass and flag bytes.
void ModRva(const void* p, char* out, size_t n) {
  HMODULE m = nullptr;
  wchar_t w[MAX_PATH] = {};
  if (p && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              static_cast<LPCWSTR>(p), &m) &&
      GetModuleFileNameW(m, w, MAX_PATH)) {
    const wchar_t* b = wcsrchr(w, L'\\');
    snprintf(out, n, "%ls+0x%llx", b ? b + 1 : w,
             static_cast<unsigned long long>(static_cast<const uint8_t*>(p) - reinterpret_cast<const uint8_t*>(m)));
  } else {
    snprintf(out, n, "%p", p);
  }
}
// CockpitTrueIpdLog: the airframe's and the nearby models' scene-graph data from the parse threads (ownattach::Diag):
// class (RTTI or module+RVA), viObjectNode adjustment, the node used, each parent with its vtable, and each parent's
// offset from the airframe's instance (a small one names the airframe's real node layout).
const char* RttiOfVt(const void* vt) {
  __try {
    auto* const* v = static_cast<void* const*>(vt);
    const auto* col = static_cast<const sigscan::Col*>(v[-1]);
    if (!col || col->signature != 1) return nullptr;
    const auto* image = reinterpret_cast<const uint8_t*>(col) - col->self;
    if (!sigscan::InImage(image, col, sizeof(*col))) return nullptr;
    const char* name = reinterpret_cast<const char*>(image + col->typeDescriptor + 16);
    if (!sigscan::InImage(image, name, 8)) return nullptr;
    return name;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return nullptr;
  }
}
std::string DiagText(const ownattach::Diag& d, const void* rootInst) {
  char b[512], vt[96];
  ModRva(d.vt, vt, sizeof(vt));
  const char* rn = d.vt ? RttiOfVt(d.vt) : nullptr;
  snprintf(b, sizeof(b), "inst %p vt %s class %s viObjectNode adj %s%lld node %p chain (%s, %d):", d.inst, vt,
           rn ? rn : "(no RTTI)", d.adj == ownattach::kNoNode ? "none, layout " : "",
           static_cast<long long>(d.adj == ownattach::kNoNode ? -ownattach::kNodeToModel : d.adj), d.node,
           d.chainOk ? "ok" : "fault", d.count);
  std::string s = b;
  for (int i = 0; i < d.count; ++i) {
    char pv[96];
    ModRva(d.parentVt[i], pv, sizeof(pv));
    const char* pn = RttiOfVt(d.parentVt[i]);
    snprintf(b, sizeof(b), " [%p %s %s, airframe inst %+lld]", d.parents[i], pv, pn ? pn : "-",
             static_cast<long long>(static_cast<const uint8_t*>(d.parents[i]) - static_cast<const uint8_t*>(rootInst)));
    s += b;
  }
  return s;
}
void OwnNearDiagLog() {
  ownattach::Diag root, probes[ownattach::kProbes];
  AcquireSRWLockShared(&ownattach::g_diagLock);
  root = ownattach::g_rootDiag;
  for (int i = 0; i < ownattach::kProbes; ++i) probes[i] = ownattach::g_probeOut[i];
  ReleaseSRWLockShared(&ownattach::g_diagLock);
  const std::string rt = DiagText(root, root.inst);
  for (size_t at = 0; at < rt.size(); at += 340)
    TraceLine("ownship graph: airframe key %p%s %s", root.key, at ? " (cont.)" : "", rt.substr(at, 340).c_str());
  for (int i = 0; i < ownattach::kProbes; ++i) {
    if (!probes[i].key) continue;
    const std::string t = DiagText(probes[i], root.inst);
    for (size_t at = 0; at < t.size(); at += 340)
      TraceLine("ownship graph: near key %p%s %s", probes[i].key, at ? " (cont.)" : "", t.substr(at, 340).c_str());
  }
}
// NGModel's fake-light materials (FakeOmniLightsMaterialMT, FakeSpotLightsMaterialMT and their animated forms,
// BaseFakeLightsMaterialMT -> BaseModelMaterialMT by RTTI, DCS 2.9.32): the model's navigation, formation, strobe and
// anti-collision lights and their halos. They are items of the model instance that carries them (its [item+0x18]
// key), so the ownship group's switch moves them with their airframe or store in every pass that moves the group.
bool IsFakeLightMaterial(const uint8_t* mat) {
  const uint8_t* ng = g_srNg.load(std::memory_order_relaxed);
  if (!ng || !mat) return false;
  __try {
    const char* n = sigscan::RttiName(ng, *reinterpret_cast<void* const* const*>(mat));
    return n && strstr(n, "Fake") && strstr(n, "LightsMaterialMT@model@@");
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
void WorldTraceRaw(void** vec, int t, uint32_t tag, WorldTracePass pass) {
  auto** b = static_cast<uint8_t**>(vec[0]);
  auto** e = static_cast<uint8_t**>(vec[1]);
  if (!b || e < b) return;
  const void* srVt = SrVtbl();  // R63 U5: by RTTI, not the raw recorded RVA
  if (!srVt) return;
  double mid[3], ax[3], ipd = 0;
  for (int k = 0; k < 3; ++k) {
    mid[k] = 0.5 * (g_dcsEye[0][k] + g_dcsEye[1][k]);
    ax[k] = g_dcsEye[1][k] - g_dcsEye[0][k];
    ipd += ax[k] * ax[k];
  }
  ipd = std::sqrt(ipd);
  if (!(ipd > 0.03 && ipd < 0.2)) return;
  for (double& a : ax) a /= ipd;
  // The locked airframe and the models mounted on it (traced at any distance, marked "ownship" / "mounted").
  const ownattach::Group group = ownattach::ForRoot(g_own.key);
  // The camera the ownship group gets in this pass: the true eye when it is moved in this view this frame.
  double dwT[3], dpT[3];
  const bool ownTrue = g_cfgOwnship.load(std::memory_order_relaxed) && OwnMoves() && OwnShift(t, dwT, dpT);
  struct Grp {
    std::string path;
    const void* key = nullptr;
    int n = 0, lights = 0;  // lights: items of NGModel's fake-light materials (nav / formation / strobe lights)
    double dmin = 1e9, dmax = 0, rel[3] = {};
    uint32_t pass = 0, flags = 0;
    uint32_t page = 0, elem = 0, stride = 0;
    float el[12] = {};
  };
  std::vector<Grp> grp;
  std::vector<std::pair<std::string, int>> other;
  size_t sr = 0, total = static_cast<size_t>(e - b);
  for (uint8_t** p = b; p < e; ++p) {
    const uint8_t* r = *p;
    if (!r) continue;
    const void* vt = *reinterpret_cast<void* const*>(r);
    if (vt != srVt) {
      char nm[96];
      ModRva(vt, nm, sizeof(nm));
      bool f = false;
      for (auto& o : other)
        if (o.first == nm) ++o.second, f = true;
      if (!f && other.size() < 16) other.emplace_back(nm, 1);
      continue;
    }
    ++sr;
    const uint8_t* item = *reinterpret_cast<const uint8_t* const*>(r + 0x10);
    if (!item) continue;
    double o[3];
    if (!ItemOriginRaw(item, o)) continue;
    double d2 = 0, rel[3] = {};
    for (int k = 0; k < 3; ++k) {
      d2 += (o[k] - mid[k]) * (o[k] - mid[k]);
      rel[0] += (o[k] - mid[k]) * ax[k];
      rel[1] += (o[k] - mid[k]) * g_dcsUp[k];
      rel[2] += (o[k] - mid[k]) * g_dcsFwd[k];
    }
    const double d = std::sqrt(d2);
    const void* key = *reinterpret_cast<void* const*>(item + 0x18);
    if (d > kWorldTraceDist && !group.Contains(key)) continue;
    const uint8_t* mat = *reinterpret_cast<const uint8_t* const*>(item + 0x10);
    char path[128] = "?";
    if (mat) {
      const uint8_t* np = *reinterpret_cast<const uint8_t* const*>(mat + 0x20);
      if (np) {
        memcpy(path, np + 8, sizeof(path) - 1);
        path[sizeof(path) - 1] = 0;
        size_t n = 0;
        while (n < sizeof(path) - 1 && path[n] >= 0x20 && path[n] < 0x7f) ++n;
        path[n] = 0;
      }
    }
    Grp* g = nullptr;
    for (auto& x : grp)
      if (x.key == key && x.path == path) {
        g = &x;
        break;
      }
    if (!g) {
      if (grp.size() >= 192) continue;
      grp.emplace_back();
      g = &grp.back();
      g->path = path;
      g->key = key;
      // (the first item's sbPositions element as read: page, element, stride, floats 0..11)
      const uint8_t* const* gl = gbrec::g_env.globals;
      const uint8_t* gg = gl ? *gl : nullptr;
      const uint8_t* base = gg ? *reinterpret_cast<const uint8_t* const*>(gg + 0x80) : nullptr;
      g->page = *reinterpret_cast<const uint32_t*>(item + 0xd0);
      g->elem = *reinterpret_cast<const uint32_t*>(item + 0xd4);
      if (base) {
        const uint8_t* ps = base + static_cast<size_t>(g->page) * 0x30;
        g->stride = *reinterpret_cast<const uint32_t*>(ps + 4);
        const uint32_t used = *reinterpret_cast<const uint32_t*>(ps + 0x14);
        const uint8_t* data = *reinterpret_cast<const uint8_t* const*>(ps + 0x18);
        if (data && g->stride >= 48 && g->stride <= 256 && (static_cast<uint64_t>(g->elem) + 1) * g->stride <= used)
          memcpy(g->el, data + static_cast<size_t>(g->elem) * g->stride, sizeof(g->el));
      }
    }
    ++g->n;
    if (mat && IsFakeLightMaterial(mat)) ++g->lights;
    if (d < g->dmin) {
      g->dmin = d;
      memcpy(g->rel, rel, sizeof(rel));
      g->pass = *reinterpret_cast<const uint32_t*>(r + 0x60);
      g->flags = *reinterpret_cast<const uint32_t*>(r + 0x64);
    }
    g->dmax = std::max(g->dmax, d);
  }
  std::sort(grp.begin(), grp.end(), [](const Grp& x, const Grp& y) { return x.dmin < y.dmin; });
  std::string oth;
  for (auto& o : other) oth += " " + o.first + " x" + std::to_string(o.second);
  const char* names[] = {"world G-buffer", "world decal", "world transparent", "world transparent decal"};
  Log("cockpit ipd world trace: frame %llu HMD view %d %s (tag %u): %zu entries, %zu NGModel "
      "SceneRenderable, others:%s; eye midpoint %.3f %.3f %.3f (gOrigin %.1f %.1f %.1f); up to %d model instances "
      "within %.1f m or part of the locked airframe:",
      static_cast<unsigned long long>(g_frame), t, names[pass], tag, total, sr, oth.empty() ? " none" : oth.c_str(), mid[0], mid[1],
      mid[2], g_dcsOrigin[0], g_dcsOrigin[1], g_dcsOrigin[2], 48, kWorldTraceDist);
  if (grp.size() > 48) grp.resize(48);
  for (auto& g : grp)
    Log("  %s%s instance %p (%s): %d items (fake lights %d), %.3f..%.3f m (nearest right %+.3f up %+.3f fwd "
        "%+.3f), pass %u flags 0x%08x; first item page %u elem %u stride %u el %.3f %.3f %.3f | %.3f %.3f %.3f | %.3f "
        "%.3f %.3f | %.3f %.3f %.3f",
        g.key == g_own.key ? "ownship " : group.Contains(g.key) ? "mounted " : "", g.path.c_str(), g.key,
        group.Contains(g.key) && ownTrue ? "true eye" : "DCS's camera", g.n, g.lights, g.dmin, g.dmax,
        g.rel[0], g.rel[1], g.rel[2], g.pass, g.flags, g.page, g.elem, g.stride, g.el[0], g.el[1], g.el[2], g.el[3],
        g.el[4], g.el[5], g.el[6], g.el[7], g.el[8], g.el[9], g.el[10], g.el[11]);
}
void WorldTrace(void** vec, int t, uint32_t tag, WorldTracePass pass) {
  if (!vec || t != 1 || g_s.lastHmdCount < 2 || g_f.v[1].gbCk == 0 ||
      g_dcsEyeFrame[0] != g_frame || g_dcsEyeFrame[1] != g_frame ||
      g_worldDumps[pass] >= kWorldTraceMax || g_frame < g_worldTraceNext[pass])
    return;
  ++g_worldDumps[pass];
  g_worldTraceNext[pass] = g_frame + 30;
  __try {
    WorldTraceRaw(vec, t, tag, pass);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    Log("cockpit ipd world trace: fault while reading the item vector (stopped)");
    g_worldDumps[pass] = kWorldTraceMax;
  }
}

void GbEnd() {
  if (t_gbDepth > 0 && --t_gbDepth > 0) return;  // a nested execution's end
  if (t_gbForeign) {
    t_gbForeign = false;
    return;
  }
  int cls = t_cls;
  const int t = t_view;
  // The ownship: this view's cockpit struct, for a world pass without an upload of its own (before
  // HelmetPassEnd clears the source).
  if (t_cls == kClsGb && t_view >= 0 && t_view <= 3 && !t_capOnly && t_helmetSrc.valid &&
      t_helmetSrc.frame == g_frame && t_helmetSrc.view == t_view)
    g_ownViewSrc[t_view] = t_helmetSrc;
  HelmetPassEnd();  // DCS's item vector and b7 back (helmet models' camera switch)
  OwnPassEnd();     // ... and the ownship's
  if (cls == kClsNone && t_sm == 0xffff && !g_restN) {
    if (WantUploads()) LearnBound();
    return;
  }
  t_cls = kClsNone;  // before the restore: it goes through the upload hook unchanged
  t_view = -1;
  const bool capOnly = t_capOnly;
  t_capOnly = false;
  if (WantUploads()) LearnBound();
  int restores = g_restN;
  if (!WantUploads()) cls = kClsNone;  // after a fault: restore only (below), no frame bookkeeping
  if (cls == kClsGb && capOnly) {
    // recorded only (frame off): no frame bookkeeping
  } else if (cls == kClsGb && t >= 0) {
    Frame& f = g_f;
    ViewFrame& vf = f.v[t];
    const bool needed =
        !f.off && (vf.dwReady ? (NonZero(vf.dw) || NonZero(vf.dp)) : (f.h != 0 || NonZero(g_prevDw[t])));
    // Not patched, or some cPerView upload of this execution forwarded as
    // DCS's (partial box, ambiguous offset, self-check): its draws mix eyes.
    if (needed && (!vf.patched || t_patchedN < t_uploads)) {
      if (!vf.selfFailed && !vf.gated && !vf.patched) g_st.failNoUpload++;
      vf.failed = true;
    }
    if (vf.failed) {
      f.anyFailed = true;
      if (t == 0)
        f.off = true;
      else if (f.anyPatched)
        g_offNext = true;
    } else {
      vf.done = true;
    }
    // Stencil cross-check (counted only: the state bound at the end need not be the last draw's). R128: not in a
    // dormant frame (a counter only); nor the depth texture below (read only by a moved view's lighting arm).
    State& s = g_s;
    if (s.ctx && !f.dormant) {
      ID3D11DepthStencilState* dss = nullptr;
      UINT ref = 0;
      s.ctx->OMGetDepthStencilState(&dss, &ref);
      D3D11_DEPTH_STENCIL_DESC d{};
      if (dss) {
        dss->GetDesc(&d);
        dss->Release();
      }
      (dss && d.StencilEnable && ref == 40 ? g_st.stencilOk : g_st.stencilMismatch)++;
    }
    if (!f.dormant) vf.depthTex = PassDepthTexNow();
    if (g_itemView == t) ItemLog(vf);
  } else if (t_sm != 0xffff && g_s.ctx && !g_f.dormant) {
    ID3D11DepthStencilState* dss = nullptr;
    UINT ref = 0;
    g_s.ctx->OMGetDepthStencilState(&dss, &ref);
    if (dss) {
      D3D11_DEPTH_STENCIL_DESC d{};
      dss->GetDesc(&d);
      dss->Release();
      if (d.StencilEnable && ref == 40) g_st.stencilWorld++;
    }
  }
  RestoreAll();
  if (g_logLeft.load(std::memory_order_relaxed) > 0) {
    const ViewFrame* vf = t >= 0 ? &g_f.v[t] : nullptr;
    TraceLine("frame %llu view %d GBufferPass sm %u tag %u: %s, cPerView uploads %d, patched %d, Dw %.2f,%.2f,%.2f "
              "mm Dp %.2f,%.2f,%.2f mm, restores %d",
              static_cast<unsigned long long>(g_frame), t >= 0 ? t : g_s.hmdOrd, t_sm, t_tag,
              cls == kClsGb ? (capOnly ? "cockpit, frame off (recorded)" : "cockpit") : "not patched", t_uploads, t_patchedN, vf ? vf->dw[0] * 1e3 : 0.0,
              vf ? vf->dw[1] * 1e3 : 0.0, vf ? vf->dw[2] * 1e3 : 0.0, vf ? vf->dp[0] * 1e3 : 0.0,
              vf ? vf->dp[1] * 1e3 : 0.0, vf ? vf->dp[2] * 1e3 : 0.0, restores);
  }
  t_sm = 0xffff;
}

// After a fault inside the observer: DCS's bytes back into the buffers this
// execution patched (never left at the true eye), under its own guard.
void RestoreAfterFault() {
  __try {
    RestoreAll();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_restN = 0;
  }
}
void ObserverBody(void* pass, void* ctx, bool begin);
void Observer(void* pass, void* ctx, bool begin) {
  if (GetCurrentThreadId() != ptiming::g_topTid.load(std::memory_order_relaxed)) return;
  CostScope cost(kCostObserver);
  ObserverBody(pass, ctx, begin);
}
void ObserverBody(void* pass, void* ctx, bool begin) {
  g_busy.fetch_add(1);
  __try {
    if (begin)
      GbBegin(pass, ctx);
    else
      GbEnd();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_fault = true;
    t_cls = kClsNone;
    t_capOnly = false;
    t_gbDepth = 0;
    HelmetPassEnd();
    OwnPassEnd();
    RestoreAfterFault();
  }
  g_busy.fetch_sub(1);
}
