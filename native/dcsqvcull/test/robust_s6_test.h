// Offline tests for update-robust S6: the structure offsets and fixed addresses the census found unchecked.
//   SceneLayout  scene_layout.h's CollectionInfo / ClippingVolume offsets, learnt from Scene.dll's code
//                (scene_layout_check.h); the collect hook classifies and patches only when all of them match.
//   OverlayCpu   ovl_cpu.h's sites (the record replay, the two filter lambdas, the render import and return, the
//                current context) and its record / handler / RenderObject offsets, found and learnt by content.
//
// On private copies of the installed DLLs (rstest::Image; the install is only read):
//   identity     every learnt value is the compiled one and every site the analysed build's (2.9.33 = 2.9.32 code);
//   M0 restamp;  M1 a relied-on function moved (callers, export, vtable slot, .pdata follow): found there, same
//   values;      M2 one hashed byte changed: refused; M3 a field shifted in every use: learnt, then refused by the
//   compare (the line names it; never a wrong offset used); M3b in one use: refused (uses disagree);
//   W            the overlay grants are exactly the four 8-byte slots written.
// Then the payload path on the loader-mapped modules. Included from part_resolve.cpp and part_view.cpp after robust_w2_test.h.
#pragma once

#include <string>

namespace rs6test {

namespace rg = resolve::gen;
namespace oc = ::fixdepth::ckipd::ocpu;
using rstest::Image;
using rstest::Unmasked;
using rw1btest::Hint;
using rw1btest::MoveAll;
using rw1btest::SetField;

void Why(const char* why) {
  if (why) printf("     %s\n", why);
}

// ---------------------------------------------------------------------------
// Scene.dll: CollectionInfo / ClippingVolume
// ---------------------------------------------------------------------------

const char* Layout(Image& img, layout::SceneLearnt* l = nullptr) {
  resolve::Engine e(rg::kManifest);
  static std::string line;
  e.ResolveModule(rg::kScene, img.p, false);
  return layout::VerifySceneIn(e, l, &line);
}

bool Compiled(const layout::SceneLearnt& l) {
  using namespace layout;
  return l.stride == 0x6d8 && l.stride == static_cast<int64_t>(kCollectionInfoStride) && l.shading == 0 &&
         l.clipVolume == static_cast<int64_t>(kCiClipVolume) && l.tag == static_cast<int64_t>(kCiViewportTag) &&
         l.aux == static_cast<int64_t>(kCiAuxCallback) && l.auxFunction == 0x698 && l.fnImpl == 0x38 &&
         l.contextAt == 0x10 && l.contextBytes == 0x588 && l.distanceMax == static_cast<int64_t>(kVolDistanceMax) &&
         l.outVectorStride == static_cast<int64_t>(kVectorStride) && l.planeStride == static_cast<int64_t>(kPlaneStride) &&
         l.planeMax == kMaxPlanes && l.planeExtraAt == 0x190 && l.planeCount == static_cast<int64_t>(kPlaneCount) &&
         l.planeExtraCount == static_cast<int64_t>(kPlaneExtraCount) &&
         l.planeBlockSize == static_cast<int64_t>(kPlaneBlockSize) && l.builderBase == -8 && l.builderD == 0x10 &&
         l.builderMaskP == 0x18 && l.builderMaskN == 0x1c && l.exclPtr == static_cast<int64_t>(kVolExclPtr) &&
         l.exclSize == static_cast<int64_t>(kVolExclSize) && l.exclCap == static_cast<int64_t>(kVolExclCap) &&
         l.exclInline == static_cast<int64_t>(kVolExclInline) && l.exclInlineCap == kVolExclInlineCap;
}

void SceneLayout() {
  {
    Image img;
    if (!img.Load(L"Scene.dll")) {
      Check(false, "S6: Scene.dll mapped");
      return;
    }
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kScene, img.p, false);
    bool atHints = true;
    for (uint16_t d : {rg::SC_groupFrustum, rg::SC_calcDistMax, rg::SC_collectLayout, rg::SC_ciCopy,
                       rg::SC_modifyDistMax, rg::SC_volAssign, rg::SC_exclAssign, rg::SC_blockCopy,
                       rg::SC_volFromPlanes, rg::SC_planeBuilder, rg::SC_volCtor})
      atHints = atHints && e.Dep(d).state == resolve::State::Verified && e.Dep(d).rva == Hint(d);
    layout::SceneLearnt l{};
    const char* why = Layout(img, &l);
    Check(!why && atHints && Compiled(l),
          "S6 scene layout: installed Scene.dll: the eleven functions at the analysed places (exports, their callees, "
          "the volume constructor by hash), every CollectionInfo / ClippingVolume value learnt = scene_layout.h's "
          "(stride 0x6d8, volume +8, tag +0x690, aux +0x6d0, distance max +0x1f0, planes 0x28 / 0xa / +0x1a8 / "
          "+0x1ac / 0x1b0, masks +0x20 / +0x24, exclusion +0x2c0..+0x2d8 cap 2, output vectors 0x18)");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    layout::SceneLearnt l{};
    Check(!Layout(img, &l) && Compiled(l), "S6 scene layout M0: Scene restamped: same values, verified");
  }
  // M1: functions found by call, by hash and by export, each moved.
  struct MoveCase {
    uint16_t dep;
    const resolve::FnSig& sig;
    const char* what;
  };
  const MoveCase moves[] = {
      {rg::SC_volCtor, rg::kSig_SC_volCtor, "the ClippingVolume constructor (by hash)"},
      {rg::SC_planeBuilder, rg::kSig_SC_planeBuilder, "the plane builder (by call)"},
      {rg::SC_blockCopy, rg::kSig_SC_blockCopy, "the plane block copy (by call)"},
      {rg::SC_calcDistMax, rg::kSig_SC_calcDistMax, "calcClippingVolumeDistanceMax (by export)"},
  };
  for (const MoveCase& m : moves) {
    Image img;
    img.Load(L"Scene.dll");
    int callers = 0;
    const uint32_t cave = MoveAll(img, Hint(m.dep), m.sig, &callers);
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kScene, img.p, false);
    layout::SceneLearnt l{};
    std::string line;
    const char* why = layout::VerifySceneIn(e, &l, &line);
    Check(cave && !why && Compiled(l) && e.Dep(m.dep).rva == cave,
          (std::string("S6 scene layout M1: ") + m.what + " moved: found at its new place, same values, verified")
              .c_str());
    Why(why);
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    img.p[Hint(rg::SC_planeBuilder) + Unmasked(rg::kSig_SC_planeBuilder, 0x100)] ^= 0x01;
    const char* why = Layout(img);
    Check(why && strstr(why, "scene.planes.builder"),
          "S6 scene layout M2: a hashed byte of the plane builder changed: refused, the line names it");
    Why(why);
  }
  // M3: a field shifted in every use: the resolver learns it, the compare refuses it (never used).
  struct FieldCase {
    uint16_t dep;
    int32_t value;
    const char* name;
  };
  const FieldCase shifts[] = {
      {rg::SC_volDistanceMax, 0x1f8, "ClippingVolume distance max is 0x1f8"},
      {rg::SC_ciStride, 0x6e0, "CollectionInfo stride is 0x6e0"},
      {rg::SC_ciViewportTag, 0x698, "CollectionInfo viewport tag is 0x698"},
      {rg::SC_builderMaskP, 0x14, "plane mask p is 0x1c"},
      {rg::SC_exclCap, 0x2d8, "ClippingVolume exclusion capacity is 0x2d8"},
  };
  for (const FieldCase& f : shifts) {
    Image img;
    img.Load(L"Scene.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kScene, img.p, false);
    const int n = SetField(img, clean, f.dep, f.value);
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kScene, img.p, false);
    std::string line;
    const char* why = layout::VerifySceneIn(e, nullptr, &line);
    Check(n >= 1 && e.Lever(rg::kLeverSceneLayout).ready && e.Dep(f.dep).value == f.value && why &&
              strstr(why, f.name),
          (std::string("S6 scene layout M3: ") + rg::kDeps[f.dep].id + " shifted in every use: learnt, refused (" +
           f.name + ")")
              .c_str());
    Why(why);
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kScene, img.p, false);
    Check(rg::kDeps[rg::SC_ciClipVolume].useCount >= 2, "S6 scene layout: the clip volume has several uses");
    SetField(img, clean, rg::SC_ciClipVolume, 0x10, 1);
    const char* why = Layout(img);
    Check(why && strstr(why, "scene.collectionInfo.clipVolume"),
          "S6 scene layout M3b: the clip volume offset changed in one use only: refused (uses disagree)");
    Why(why);
  }
}

// ---------------------------------------------------------------------------
// CockpitBase / Visualizer / GraphicsCore / GraphicsVista: the overlay camera sites
// ---------------------------------------------------------------------------

struct Ovl {
  Image img[oc::kModCount];
  bool ok = true;
  Ovl() {
    for (int m = 0; m < oc::kModCount; ++m) ok = img[m].Load(oc::kModNames[m]) && ok;
  }
  const char* Verify(oc::Sites* s = nullptr) {
    uint8_t* im[oc::kModCount];
    uintptr_t pref[oc::kModCount];
    for (int m = 0; m < oc::kModCount; ++m) {
      im[m] = img[m].p;
      pref[m] = static_cast<uintptr_t>(img[m].Nt()->OptionalHeader.ImageBase);  // private mapping: unrelocated
    }
    resolve::Engine e(rg::kManifest);
    static std::string line;
    return oc::VerifySitesIn(e, im, pref, &oc::PlainSlot, s, &line);
  }
};

// 2.9.33's places, where the installed build has them.
using rstest::Place;
constexpr Place Cb(uint32_t rva) { return {rg::kCockpitBase, rva}; }
constexpr Place Vis(uint32_t rva) { return {rg::kVisualizer, rva}; }

bool Analysed(const oc::Sites& s) {
  return s.vt[oc::kVtReplay] == Cb(0x55ead0) && s.target[oc::kVtReplay] == Cb(0x4b5890) &&
         s.vt[oc::kVtComp] == Cb(0x55eb58) && s.target[oc::kVtComp] == Cb(0x4b3100) && s.vt[oc::kVtVis] == Vis(0x243ee8) &&
         s.target[oc::kVtVis] == Vis(0x18cf70) && s.renderIat == Cb(0x537530) && s.renderRet == Cb(0x4b538b) &&
         s.curCtx == Place{rg::kGraphicsCore, 0x11d510};
}

void OverlaySites() {
  {
    Ovl o;
    if (!o.ok) {
      Check(false, "S6: CockpitBase, Visualizer, GraphicsCore and GraphicsVista mapped");
      return;
    }
    oc::Sites s;
    const char* why = o.Verify(&s);
    Check(!why && Analysed(s),
          "S6 overlay sites: installed DCS: replay ccMTHandlerImpl vt[3] (0x4b5890), composite vt[2] (0x4b3100), "
          "Visualizer overlay vt[2] (leaf 0x18cf70), render import 0x537530 returning to 0x4b538b, currentContext "
          "0x11d510 (= ovl_cpu.h's former 2.9.32 table and kCurCtxRva), every offset learnt = ovl_cpu.h's");
    Why(why);
  }
  {
    Ovl o;
    o.img[oc::kModCockpit].Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    o.img[oc::kModVis].Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    oc::Sites s;
    Check(!o.Verify(&s) && Analysed(s), "S6 overlay sites M0: CockpitBase and Visualizer restamped: same sites");
  }
  // M1: the replay (vtable slot), the range function (two calls), the record loop and the recorder moved.
  struct MoveCase {
    uint16_t dep;
    const resolve::FnSig& sig;
    const char* what;
  };
  const MoveCase moves[] = {
      {rg::CB_replay, rg::kSig_CB_replay, "the replay (vt[3] retargeted)"},
      {rg::CB_range, rg::kSig_CB_range, "the range function (both calls)"},
      {rg::CB_recordLoop, rg::kSig_CB_recordLoop, "the record loop (render return follows)"},
      {rg::CB_recorder, rg::kSig_CB_recorder, "the recorder (by hash)"},
  };
  for (const MoveCase& m : moves) {
    Ovl o;
    int callers = 0;
    const uint32_t f = Hint(m.dep);
    const uint32_t cave = MoveAll(o.img[oc::kModCockpit], f, m.sig, &callers);
    oc::Sites s;
    const char* why = o.Verify(&s);
    bool where = true;
    if (m.dep == rg::CB_replay) where = s.target[oc::kVtReplay] == cave;
    if (m.dep == rg::CB_recordLoop) where = s.renderRet == Cb(0x4b538b) - f + cave;
    Check(cave && !why && where && s.renderIat == Cb(0x537530) &&
              s.curCtx == Place{rg::kGraphicsCore, 0x11d510},
          (std::string("S6 overlay sites M1: ") + m.what + " moved: found there, the sites follow").c_str());
    Why(why);
  }
  {
    Ovl o;
    o.img[oc::kModCockpit].p[Hint(rg::CB_recorder) + Unmasked(rg::kSig_CB_recorder, 0x40)] ^= 0x01;
    const char* why = o.Verify();
    Check(why && strstr(why, "cockpit.recorder"), "S6 overlay sites M2: a hashed byte of the recorder: refused");
    Why(why);
  }
  {
    Ovl o;
    o.img[oc::kModVis].p[Vis(0x18cf70) + 3] ^= 0x01;  // the overlay lambda's leaf (bt eax, edx: its exact bytes)
    const char* why = o.Verify();
    Check(why && strstr(why, "vis.overlayFilter.call"), "S6 overlay sites M2: one byte of the Visualizer leaf: refused");
    Why(why);
  }
  {
    // The render call through another IAT slot (the destructor's): the loop's hash still matches (RIP masked), the
    // slot is no longer RenderObject::render's import: refused.
    Ovl o;
    uint8_t* p = o.img[oc::kModCockpit].p;
    int32_t d;
    memcpy(&d, p + Cb(0x4b5385) + 2, 4);
    d += static_cast<int32_t>(0x537518) - static_cast<int32_t>(0x537530);
    memcpy(p + Cb(0x4b5385) + 2, &d, 4);
    const char* why = o.Verify();
    Check(why && strstr(why, "render call"), "S6 overlay sites: the render call through another import slot: refused");
    Why(why);
  }
  {
    // GraphicsCore's getter reading another static: no longer the exported currentContext: refused.
    Ovl o;
    uint8_t* p = o.img[oc::kModGc].p;
    int32_t d;
    memcpy(&d, p + Place{rg::kGraphicsCore, 0x1d70} + 3, 4);
    d += 8;
    memcpy(p + Place{rg::kGraphicsCore, 0x1d70} + 3, &d, 4);
    const char* why = o.Verify();
    Check(why != nullptr, "S6 overlay sites: GraphicsCore's getCurrentContext reading another static: refused");
    Why(why);
  }
  struct FieldCase {
    int mod;
    uint16_t dep;
    int32_t value;
    const char* name;
  };
  const FieldCase shifts[] = {
      {oc::kModCockpit, rg::CB_hComposite, 0x4b8, "handler extra filter is 0x4b8"},
      {oc::kModCockpit, rg::CB_recC9, 0xca, "record c9 is 0xca"},
      {oc::kModCockpit, rg::CB_roObj0, -0x20, "RenderObject obj0 is 0x70"},
      {oc::kModCockpit, rg::CB_frameSize, 0x210, "RenderObject record is 0x88"},
      {oc::kModGc, rg::GC_ctxViewProj, 0x1c4, "GraphicsCore context viewProj is 0x1c4"},
      {oc::kModGv, rg::GV_ctxViewProj, 0x1c4, "GraphicsVista context viewProj is 0x1c4"},
  };
  static constexpr uint8_t kResolveMod[oc::kModCount] = {rg::kCockpitBase, rg::kVisualizer, rg::kGraphicsCore,
                                                         rg::kGraphicsVista};
  for (const FieldCase& f : shifts) {
    Ovl o;
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(kResolveMod[f.mod], o.img[f.mod].p, false);
    const int n = SetField(o.img[f.mod], clean, f.dep, f.value);
    const char* why = o.Verify();
    Check(n >= 1 && why && strstr(why, f.name),
          (std::string("S6 overlay sites M3: ") + rg::kDeps[f.dep].id + " shifted in every use: learnt, refused (" +
           f.name + ")")
              .c_str());
    Why(why);
  }
  {
    Ovl o;
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kCockpitBase, o.img[oc::kModCockpit].p, false);
    SetField(o.img[oc::kModCockpit], clean, rg::CB_recSize, 0xe0, 0);
    const char* why = o.Verify();
    Check(why && strstr(why, "cockpit.record.size"), "S6 overlay sites M3b: the record size in one use only: refused");
    Why(why);
  }
}

// ---------------------------------------------------------------------------
// The payload path on the loader-mapped modules (relocated pointers), and the overlay grants (W)
// ---------------------------------------------------------------------------

void Payload() {
  HMODULE m[oc::kModCount] = {};
  HMODULE scene = dcsinstall::LoadBinary(L"Scene.dll");
  bool all = scene != nullptr;
  for (int i = 0; i < oc::kModCount; ++i) all = (m[i] = dcsinstall::LoadBinary(oc::kModNames[i])) != nullptr && all;
  if (all) {
    layout::SceneLearnt l{};
    const char* a = layout::VerifyScene(reinterpret_cast<const uint8_t*>(scene), &l);
    uint8_t* im[oc::kModCount];
    uintptr_t vb[oc::kModCount];
    for (int i = 0; i < oc::kModCount; ++i) {
      im[i] = reinterpret_cast<uint8_t*>(m[i]);
      vb[i] = reinterpret_cast<uintptr_t>(m[i]);
    }
    oc::Sites s;
    const char* b = oc::VerifySites(im, vb, &oc::PlainSlot, &s);
    Check(!a && Compiled(l) && !b && Analysed(s),
          "S6: on the loader-mapped Scene, CockpitBase, Visualizer, GraphicsCore and GraphicsVista the payload's "
          "engine verifies the scene layout and the overlay sites (relocated vtables)");
    Why(a);
    Why(b);
    // W: the four slots ovl_cpu.h writes are exactly its grants (8 bytes each), from verified dependencies.
    const resolve::Grant g[] = {
        resolve::payload::GrantFor(rg::CB_handlerVtbl, 3 * 8, 8),
        resolve::payload::GrantFor(rg::CB_compVtbl, 2 * 8, 8),
        resolve::payload::GrantFor(rg::VIS_ovlFilterVtbl, 2 * 8, 8),
        resolve::payload::GrantFor(rg::CB_imp_render, 0, 8),
    };
    const uint8_t* want[] = {im[oc::kModCockpit] + s.vt[oc::kVtReplay] + 3 * 8,
                             im[oc::kModCockpit] + s.vt[oc::kVtComp] + 2 * 8,
                             im[oc::kModVis] + s.vt[oc::kVtVis] + 2 * 8, im[oc::kModCockpit] + s.renderIat};
    bool exact = !b;
    for (int i = 0; i < 4; ++i) exact = exact && g[i].data() == want[i] && g[i].size() == 8;
    Check(exact, "S6 overlay W: the grants are the replay / composite / overlay vtable slots and the render import "
                 "slot, 8 bytes each");
    // A grant past the vtable's verified extent is empty (no write outside the verified entries).
    Check(!resolve::payload::GrantFor(rg::CB_compVtbl, 6 * 8, 8).ok(),
          "S6 overlay W: no grant past the composite vtable's verified entries");
  } else {
    Check(false, "S6: Scene and the four overlay modules loaded (payload)");
  }
  for (HMODULE h : m)
    if (h) FreeLibrary(h);
  if (scene) FreeLibrary(scene);
}

void Run() {
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;  // never the user's folder from a test
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("update-robust S6 (scene layout, overlay camera sites)");
  } else {
    SceneLayout();
    OverlaySites();
    Payload();
  }
  resolve::cache::g_disabled = saved;
}

}  // namespace rs6test
