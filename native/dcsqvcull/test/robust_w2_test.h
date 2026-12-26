// Offline tests for update-robust wave 2: the shipped levers that were left on reloc.h's analysed-stamp fast path,
// now found by content: the cascade shadow pass execute hook (GraphicsCore), the plain triangle counter (NGModel),
// the partition weight targets (Visualizer, animator), shadow batching's DX11Renderer, and the dx11backend code the
// shadow texture skip and shadow instancing rely on.
//
// On private copies of the installed DLLs (rstest::Image; the install is only read), each lever's resolution is
// compared with the manifest's hints (the installed build's places) and the old constants (oracles), then mutated:
//   M0 restamp; M1 the relied-on function moved to a new code section (callers, vtable slot, .pdata follow);
//   M2 one hashed byte (or one byte of an exact leaf) changed; M3 a learnt field changed in every use (learnt),
//   M3b in one use (refused); our own earlier patches in place (still verified); W the grants cover exactly the
//   bytes each lever writes.
// Then the payload path on the loader-mapped modules. Included from part_resolve.cpp after robust_w1b_test.h.
#pragma once

#include <string>

namespace rw2test {

namespace rg = resolve::gen;
using rstest::Image;
using rstest::Unmasked;
using rw1btest::Hint;
using rw1btest::MoveAll;
using rw1btest::SetField;

void Why(const char* why) {
  if (why) printf("     %s\n", why);
}

// ---------------------------------------------------------------------------
// GraphicsCore: the cascade shadow pass execute hook
// ---------------------------------------------------------------------------

const char* Pass(Image& img, shadowpass::Resolved* r) {
  resolve::Engine e(rg::kManifest);
  return shadowpass::ResolveIn(e, img.p, r);
}

void CascadePass() {
  const uint32_t kBody = Hint(rg::GC_cspExec), kThunk = Hint(rg::GC_cspThunk);
  {
    Image img;
    if (!img.Load(L"GraphicsCore.dll")) {
      Check(false, "W2: GraphicsCore.dll mapped");
      return;
    }
    shadowpass::Resolved r;
    const char* why = Pass(img, &r);
    Check(!why && r.vt == rstest::Place{rg::kGraphicsCore, shadowpass::kVtableRva} && r.thunk == kThunk && r.res == 0x48 && r.vectors == 0x438,
          "W2 cascade pass: installed GraphicsCore: the pass vtable by RTTI (analysed 0xd9b68), vt[19] the verified "
          "thunk to the execute body (masked hash), resources +0x48 and caster vectors +0x438 learnt");
    Why(why);
    Check(!why && r.slot.data() == img.p + r.vt + shadowpass::kExecSlot * 8 && r.slot.size() == 8,
          "W2 cascade pass W: the grant is vt[19]'s 8 bytes, nothing else");
  }
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    shadowpass::Resolved r;
    Check(!Pass(img, &r) && r.thunk == kThunk, "W2 cascade pass M0: GraphicsCore restamped: same places, ready");
  }
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    int callers = 0;
    const uint32_t cave = MoveAll(img, kBody, rg::kSig_GC_cspExec, &callers);
    shadowpass::Resolved r;
    const char* why = Pass(img, &r);
    Check(cave && callers >= 1 && !why && r.thunk == kThunk && r.vectors == 0x438,
          "W2 cascade pass M1: the execute body moved (the thunk's jmp follows): verified there, the thunk still "
          "vt[19]");
    Why(why);
  }
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    img.p[kBody + Unmasked(rg::kSig_GC_cspExec, 0x40)] ^= 0x01;
    shadowpass::Resolved r;
    const char* why = Pass(img, &r);
    Check(why != nullptr, "W2 cascade pass M2: a hashed byte of the execute body changed: refused");
    Why(why);
  }
  {
    // vt[19] pointing at the body directly (no longer the thunk that sets up rdx / rcx): refused.
    Image img;
    img.Load(L"GraphicsCore.dll");
    const uint64_t pref = img.Nt()->OptionalHeader.ImageBase + kBody;
    memcpy(img.p + rstest::Place{rg::kGraphicsCore, shadowpass::kVtableRva} + shadowpass::kExecSlot * 8, &pref, 8);
    shadowpass::Resolved r;
    Check(Pass(img, &r) != nullptr, "W2 cascade pass: vt[19] not one of the verified thunks: refused");
  }
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kGraphicsCore, img.p, false);
    const int n = SetField(img, clean, rg::GC_cspVectors, 0x448);
    shadowpass::Resolved r;
    const char* why = Pass(img, &r);
    Check(n >= 1 && !why && r.vectors == 0x448,
          "W2 cascade pass M3: the caster vectors moved to +0x448 in every use of the body: learnt");
    Why(why);
  }
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kGraphicsCore, img.p, false);
    const int n = SetField(img, clean, rg::GC_cspResources, 0x50);
    shadowpass::Resolved r;
    const char* why = Pass(img, &r);
    Check(n == 1 && !why && r.res == 0x50, "W2 cascade pass M3: the thunk's resources offset 0x48 -> 0x50: learnt");
    Why(why);
  }
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kGraphicsCore, img.p, false);
    if (rg::kDeps[rg::GC_cspVectors].useCount >= 2) {
      SetField(img, clean, rg::GC_cspVectors, 0x448, 0);
      shadowpass::Resolved r;
      Check(Pass(img, &r) != nullptr, "W2 cascade pass M3b: the caster vectors moved in one use only: refused");
    }
  }
}

// ---------------------------------------------------------------------------
// NGModel: the plain triangle counter
// ---------------------------------------------------------------------------

const char* Tri(Image& img, uint32_t* rva, resolve::Grant* g) {
  resolve::Engine e(rg::kManifest);
  return tricount::ResolveIn(e, img.p, rva, g);
}

void TriCounter() {
  const uint32_t kRender = Hint(rg::NG_srRender);
  const uint32_t kAt = rg::kUses[rg::kDeps[rg::NG_srLock].useFirst].at;
  {
    Image img;
    if (!img.Load(L"NGModel.dll")) {
      Check(false, "W2: NGModel.dll mapped");
      return;
    }
    uint32_t rva = 0;
    resolve::Grant g;
    const char* why = Tri(img, &rva, &g);
    Check(!why && rva == kRender + kAt && img.p[rva] == 0xF0 && g.data() == img.p + rva && g.size() == 1,
          "W2 triangle counter: installed NGModel: SceneRenderable vt[1] by its masked hash, the `lock` prefix of "
          "its counter add found from the extracted byte; W: the grant is that one byte");
    Why(why);
  }
  {
    Image img;
    img.Load(L"NGModel.dll");
    img.p[kRender + kAt] = 0x3E;  // our own patch (plain add) in place
    uint32_t rva = 0;
    resolve::Grant g;
    Check(!Tri(img, &rva, &g) && rva == kRender + kAt,
          "W2 triangle counter: our earlier plain prefix (3E) in place: still verified");
  }
  {
    Image img;
    img.Load(L"NGModel.dll");
    img.p[kRender + kAt] = 0x90;
    uint32_t rva = 0;
    resolve::Grant g;
    Check(Tri(img, &rva, &g) != nullptr, "W2 triangle counter: the prefix neither F0 nor 3E: refused");
  }
  {
    Image img;
    img.Load(L"NGModel.dll");
    int ptrs = 0;
    const uint32_t cave = MoveAll(img, kRender, rg::kSig_NG_srRender, nullptr, &ptrs);
    uint32_t rva = 0;
    resolve::Grant g;
    const char* why = Tri(img, &rva, &g);
    Check(cave && ptrs >= 1 && !why && rva == cave + kAt && g.data() == img.p + cave + kAt,
          "W2 triangle counter M1: SceneRenderable::render moved (its vtable slot follows): the prefix and grant "
          "with it");
    Why(why);
  }
  {
    Image img;
    img.Load(L"NGModel.dll");
    img.p[kRender + Unmasked(rg::kSig_NG_srRender, 0x10)] ^= 0x01;
    uint32_t rva = 0;
    resolve::Grant g;
    Check(Tri(img, &rva, &g) != nullptr, "W2 triangle counter M2: a hashed byte of render changed: refused");
  }
}

// ---------------------------------------------------------------------------
// Visualizer / animator: the partition weight targets
// ---------------------------------------------------------------------------

const char* Target(Image& img, int i, uint32_t* vt, resolve::Grant* slots) {
  resolve::Engine e(rg::kManifest);
  return partw::TargetIn(e, i, img.p, vt, slots);
}

void Weights() {
  const wchar_t* names[2] = {L"Visualizer.dll", L"animator.dll"};
  const uint16_t vts[2] = {rg::VIS_gsoVtbl, rg::AN_cigrVtbl};
  for (int i = 0; i < 2; ++i) {
    Image img;
    if (!img.Load(names[i])) {
      Check(false, "W2: Visualizer.dll / animator.dll mapped");
      return;
    }
    uint32_t vt = 0;
    resolve::Grant s[2];
    const char* why = Target(img, i, &vt, s);
    Check(!why && vt == Hint(vts[i]) && s[0].data() == img.p + vt + 8 && s[0].size() == 8 &&
              s[1].data() == img.p + vt + 16 && s[1].size() == 8,
          i == 0 ? "W2 partition weights: GraphSceneObject by RTTI, vt[1] the import thunk to graphicsvista's "
                   "collectRenderables, vt[2] the getter's exact bytes; W: the grants are vt[1] and vt[2]"
                 : "W2 partition weights: CharacterInstanceGraphicsReflection by RTTI, vt[1] by its masked hash, vt[2] "
                   "`movss xmm0, [rip+k]; ret`; W: the grants are vt[1] and vt[2]");
    Why(why);
    img.Nt()->FileHeader.TimeDateStamp += 7;
    Check(!Target(img, i, &vt, s) && vt == Hint(vts[i]), "W2 partition weights M0: restamped: ready");
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    img.p[Hint(rg::VIS_gsoWeight) + 3] ^= 0x08;  // the getter reads another field
    uint32_t vt = 0;
    resolve::Grant s[2];
    const char* why = Target(img, 0, &vt, s);
    Check(why != nullptr, "W2 partition weights M2: GraphSceneObject's getter changed (exact bytes): refused");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Visualizer.dll");
    int32_t d;
    memcpy(&d, img.p + Hint(rg::VIS_gsoCollect) + 2, 4);
    d += 8;  // the thunk now jumps through the next import slot
    memcpy(img.p + Hint(rg::VIS_gsoCollect) + 2, &d, 4);
    uint32_t vt = 0;
    resolve::Grant s[2];
    Check(Target(img, 0, &vt, s) != nullptr,
          "W2 partition weights: GraphSceneObject vt[1] jumping through another import than collectRenderables: "
          "refused");
  }
  {
    Image img;
    img.Load(L"animator.dll");
    const uint32_t col = Hint(rg::AN_cigrCollect);
    if (rg::kDeps[rg::AN_cigrCollect].sig.len) {
      int ptrs = 0;
      const uint32_t cave = MoveAll(img, col, rg::kDeps[rg::AN_cigrCollect].sig, nullptr, &ptrs);
      uint32_t vt = 0;
      resolve::Grant s[2];
      resolve::Engine e(rg::kManifest);
      const char* why = partw::TargetIn(e, 1, img.p, &vt, s);
      Check(cave && ptrs >= 1 && !why && e.Dep(rg::AN_cigrCollect).rva == cave,
            "W2 partition weights M1: CharacterInstanceGraphicsReflection::collectRenderables moved (its slot "
            "follows): verified there");
      Why(why);
    }
  }
  {
    Image img;
    img.Load(L"animator.dll");
    img.p[Hint(rg::AN_cigrWeight) + 8] = 0x90;  // no longer `...; ret`
    uint32_t vt = 0;
    resolve::Grant s[2];
    Check(Target(img, 1, &vt, s) != nullptr,
          "W2 partition weights: CharacterInstanceGraphicsReflection vt[2] not `movss xmm0, [rip+k]; ret`: refused");
  }
}

// ---------------------------------------------------------------------------
// dx11backend: DX11Renderer (shadow batching), the shadow texture skip's and shadow instancing's code
// ---------------------------------------------------------------------------

struct Dx {
  resolve::Engine e{rg::kManifest};
  const uint8_t* base;
  explicit Dx(Image& img) : base(img.p) { e.ResolveModule(rg::kdx11backend, img.p, false); }
  bool Ready(uint16_t lever) { return e.Lever(lever).ready; }
  bool ReadyExact(uint16_t lever) { return Ready(lever) && !resolve::LeavesOk(e, base, lever); }
};

const char* Renderer(Image& img, uint32_t* vt, uint32_t* draw) {
  resolve::Engine e(rg::kManifest);
  return shadowbatch::RendererIn(e, img.p, vt, draw);
}

void DxLevers() {
  {
    Image img;
    if (!img.Load(L"dx11backend.dll")) {
      Check(false, "W2: dx11backend.dll mapped");
      return;
    }
    uint32_t vt = 0, draw = 0;
    const char* why = Renderer(img, &vt, &draw);
    Check(!why && vt == shadowbatch::kRendererVtbl && draw == shadowbatch::kDrawRva,
          "W2 shadow batching: DX11Renderer by RTTI with exactly 92 entries (analysed 0xb2a60), draw (export, masked "
          "hash) at vt[35] (analysed 0x14870)");
    Why(why);
    Dx d(img);
    Check(d.ReadyExact(rg::kLeverShadowTextureSkipTex) && d.e.Dep(rg::DX_texGetDesc).rva == shadowtex::kGetDesc &&
              d.e.Dep(rg::DX_texCompatible).rva == shadowtex::kCompat &&
              d.e.Dep(rg::DX_texGetSrv).rva == shadowtex::kGetSrv && d.e.Dep(rg::DX_textureVtbl).rva == shadowtex::kTexVtbl &&
              d.e.Dep(rg::DX_innerFileVtbl).rva == shadowtex::kInnerFile &&
              d.e.Dep(rg::DX_innerArrayVtbl).rva == shadowtex::kInnerArray &&
              d.e.Dep(rg::DX_innerDummyVtbl).rva == shadowtex::kInnerDummy &&
              d.e.Dep(rg::DX_techVtbl).rva == shadowtex::kTechVtbl && d.e.Dep(rg::DX_passVtbl).rva == shadowtex::kPassVtbl &&
              d.e.Dep(rg::DX_texSlot18).rva == 0x120a0 && d.e.Dep(rg::DX_texSlot11).rva == 0x11190 &&
              d.e.Dep(rg::DX_innerSlot4).rva == 0x331f0 && d.e.Dep(rg::DX_dummySlot4).rva == 0x5250 &&
              d.e.Dep(rg::DX_ret0).rva == 0x5010,
          "W2 shadow texture skip: setTexture's three callees by masked hash, DX11Texture vt[18] / vt[11] by exact "
          "bytes, the inner texture classes, STechnique and SPassBlock by RTTI: all at the analysed places");
    Check(d.ReadyExact(rg::kLeverShadowInstDx) && d.e.Dep(rg::DX_effectVtbl).rva == 0xbe700 &&
              d.e.Dep(rg::DX_effectGetDevice).rva == shadowinst::kEffectGetDevice &&
              d.e.Dep(rg::DX_shaderVarVtbl).rva == 0xbd320 &&
              d.e.Dep(rg::DX_getVertexShader).rva == shadowinst::kGetVertexShader &&
              d.e.Dep(rg::DX_shaderCtor).rva + rg::kShaderCtorFieldStores == shadowinst::kCtorFields &&
              d.e.Dep(rg::DX_shaderKeyBuilder).rva == shadowinst::kKeyBuilder &&
              d.e.Dep(rg::DX_shaderMacroBuilder).rva == shadowinst::kMacroBuilder,
          "W2 shadow instancing: CEffect / SShaderGlobalVariable by RTTI, GetDevice (vt[4]) and GetVertexShader "
          "(vt[32]), DX11Shader's constructor (its field stores inside it) and key / macro builders by masked hash: "
          "all at the analysed places");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x3c3c3cu;
    uint32_t vt = 0, draw = 0;
    Dx d(img);
    Check(!Renderer(img, &vt, &draw) && d.ReadyExact(rg::kLeverShadowTextureSkipTex) &&
              d.ReadyExact(rg::kLeverShadowInstDx),
          "W2 dx M0: dx11backend restamped: the three levers ready");
  }
  {
    // M1: draw moved (vt[35] and the export follow).
    Image img;
    img.Load(L"dx11backend.dll");
    int ptrs = 0;
    const uint32_t cave = MoveAll(img, shadowbatch::kDrawRva, rg::kSig_DX_draw, nullptr, &ptrs);
    uint32_t vt = 0, draw = 0;
    const char* why = Renderer(img, &vt, &draw);
    Check(cave && ptrs >= 1 && !why && draw == cave, "W2 shadow batching M1: draw moved: verified at the new place");
    Why(why);
  }
  {
    // vt[35] another function: refused.
    Image img;
    img.Load(L"dx11backend.dll");
    memcpy(img.p + shadowbatch::kRendererVtbl + 35 * 8, img.p + shadowbatch::kRendererVtbl + 34 * 8, 8);
    uint32_t vt = 0, draw = 0;
    Check(Renderer(img, &vt, &draw) != nullptr, "W2 shadow batching: DX11Renderer vt[35] not draw: refused");
  }
  {
    // A 93rd entry (the copy would miss it): refused.
    Image img;
    img.Load(L"dx11backend.dll");
    memcpy(img.p + shadowbatch::kRendererVtbl + 92 * 8, img.p + shadowbatch::kRendererVtbl + 91 * 8, 8);
    uint32_t vt = 0, draw = 0;
    Check(Renderer(img, &vt, &draw) != nullptr,
          "W2 shadow batching: DX11Renderer with 93 entries (the 92-entry copy would miss one): refused");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[0x120a0 + 3] ^= 0x08;  // DX11Texture vt[18]'s thunk reads another field
    Dx d(img);
    const char* bad = d.Ready(rg::kLeverShadowTextureSkipTex) ? resolve::LeavesOk(d.e, img.p, rg::kLeverShadowTextureSkipTex)
                                                               : "not ready";
    Check(bad && std::string(bad) == rg::kDeps[rg::DX_texSlot18].id,
          "W2 shadow texture skip M2: DX11Texture vt[18]'s thunk changed: its exact bytes differ (refused)");
    Why(bad);
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[shadowtex::kGetDesc + Unmasked(rg::kSig_DX_texGetDesc, 0x10)] ^= 0x01;
    Dx d(img);
    Check(!d.Ready(rg::kLeverShadowTextureSkipTex) && d.Ready(rg::kLeverShadowInstDx),
          "W2 shadow texture skip M2: DX11Texture::getDesc changed: refused (shadow instancing unaffected)");
    gbbatch::TexEnv t;
    Check(!tplan::TexFrom(d.e, img.p, &t), "W2 empty terrain items M2: DX11Texture::getDesc changed: the lever does not start");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[shadowtex::kCompat + 1] ^= 0x01;
    Dx d(img);
    gbbatch::TexEnv t;
    Check(!tplan::TexFrom(d.e, img.p, &t), "W2 empty terrain items M2: DX11Texture::compatible changed: the lever does not start");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    int ptrs = 0;
    const uint32_t cave = MoveAll(img, shadowtex::kGetDesc, rg::kSig_DX_texGetDesc, nullptr, &ptrs);
    Dx d(img);
    gbbatch::TexEnv t;
    Check(cave && tplan::TexFrom(d.e, img.p, &t) && reinterpret_cast<uint8_t*>(t.getDesc) == img.p + cave &&
              reinterpret_cast<uint8_t*>(t.compat) == img.p + shadowtex::kCompat && t.texVtbl == img.p + shadowtex::kTexVtbl,
          "W2 empty terrain items M1: getDesc moved: called at the new place, never at the old one");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    int ptrs = 0;
    const uint32_t cave = MoveAll(img, shadowtex::kGetSrv, rg::kSig_DX_texGetSrv, nullptr, &ptrs);
    Dx d(img);
    Check(cave && d.ReadyExact(rg::kLeverShadowTextureSkipTex) && d.e.Dep(rg::DX_texGetSrv).rva == cave,
          "W2 shadow texture skip M1: getSRV moved (setTexture's call follows): verified at the new place");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[shadowinst::kKeyBuilder + Unmasked(rg::kSig_DX_shaderKeyBuilder, 0x30)] ^= 0x01;
    Dx d(img);
    Check(!d.Ready(rg::kLeverShadowInstDx) && d.Ready(rg::kLeverShadowTextureSkipTex),
          "W2 shadow instancing M2: DX11Shader's key builder (re-implemented here) changed: refused");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[shadowinst::kCtorFields + 4] ^= 0x08;  // inside the constructor's field stores
    Dx d(img);
    Check(!d.Ready(rg::kLeverShadowInstDx), "W2 shadow instancing M2: DX11Shader's constructor field stores changed: "
                                            "refused");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    const uint32_t cave = MoveAll(img, shadowinst::kMacroBuilder, rg::kSig_DX_shaderMacroBuilder);
    Dx d(img);
    Check(cave && d.ReadyExact(rg::kLeverShadowInstDx) && d.e.Dep(rg::DX_shaderMacroBuilder).rva == cave,
          "W2 shadow instancing M1: the macro builder moved: found by its head pattern at the new place");
  }
}

// ---------------------------------------------------------------------------
// The payload path on the loader-mapped modules (relocated pointers)
// ---------------------------------------------------------------------------

void Payload() {
  HMODULE gc = dcsinstall::LoadBinary(L"GraphicsCore.dll");
  HMODULE dx = dcsinstall::LoadBinary(L"dx11backend.dll");
  HMODULE ng = dcsinstall::LoadBinary(L"NGModel.dll");
  if (!gc || !dx || !ng) {
    Check(false, "W2: GraphicsCore.dll, dx11backend.dll and NGModel.dll loaded (payload)");
    if (gc) FreeLibrary(gc);
    if (dx) FreeLibrary(dx);
    if (ng) FreeLibrary(ng);
    return;
  }
  shadowpass::Resolved r;
  uint32_t vt = 0, draw = 0, tri = 0;
  resolve::Grant g;
  const char *a = nullptr, *b = nullptr, *c = nullptr, *leaves = nullptr;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    resolve::Engine& e = resolve::payload::Get();
    a = shadowpass::ResolveIn(e, reinterpret_cast<const uint8_t*>(gc), &r);
    b = shadowbatch::RendererIn(e, reinterpret_cast<const uint8_t*>(dx), &vt, &draw);
    c = tricount::ResolveIn(e, reinterpret_cast<const uint8_t*>(ng), &tri, &g);
    leaves = e.Lever(rg::kLeverShadowTextureSkipTex).ready
                 ? resolve::LeavesOk(e, reinterpret_cast<const uint8_t*>(dx), rg::kLeverShadowTextureSkipTex)
                 : "not ready";
  }
  Check(!a && r.thunk == Hint(rg::GC_cspThunk) && !b && vt == shadowbatch::kRendererVtbl && !c &&
            tri == Hint(rg::NG_srRender) + rg::kUses[rg::kDeps[rg::NG_srLock].useFirst].at && !leaves,
        "W2: on the loader-mapped GraphicsCore, dx11backend and NGModel the payload's engine resolves the cascade pass, "
        "DX11Renderer, the triangle counter and the texture leaves (relocated vtables)");
  Why(a);
  Why(b);
  Why(c);
  Why(leaves);
  FreeLibrary(ng);
  FreeLibrary(dx);
  FreeLibrary(gc);
}

void Run() {
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;  // never the user's folder from a test
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("update-robust wave 2 (cascade pass, triangle counter, partition weights, dx levers)");
  } else {
    CascadePass();
    TriCounter();
    Weights();
    DxLevers();
    Payload();
  }
  resolve::cache::g_disabled = saved;
}

}  // namespace rw2test
