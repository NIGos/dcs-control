// Offline tests for update-robust S7b: the FX pass Apply levers and the forward pass counters, off their fixed RVAs.
//   FxApplyCount     fx_apply_count.h: SPassBlock vt[13] Apply, ApplyPassBlock, ApplyRenderStateBlock,
//                    ApplyShaderBlock by content (fxapply::CheckIn).
//   FxApplySkip      fx_skip.h: the above plus the record evaluators, the leaves (renderer getter, CS UAV setter,
//                    call-table type map), the split filter's state sites, the SRV site, drawIndirect's Apply call
//                    (fxskip::ResolveIn).
//   ForwardPass      fwd_rec_count.h / fwd_split.h: the SimplePassData vtable, slot 19's thunk, the execute body; the
//                    learnt offsets (fwdreccount::ResolvePassIn).
//   ForwardRenderer  fwd_rec_count.h's renderer reads: vt[54] / vt[40] leaves, +0xd4 / +0x2120 (RendererIn).
//
// On private copies of the installed DLLs (rstest::Image; the install is only read):
//   identity     every place the analysed build's (2.9.33 = 2.9.32 code), every learnt value the compiled one;
//   M0 restamp;  M1 a relied-on function moved (callers, vtable slot, .pdata follow): found there; M2 one hashed or
//   leaf byte changed: refused, naming it; M3 a field shifted in every use: learnt, then refused by the compare;
//   W            the grants are exactly the slots written (8 bytes each).
// Then the payload path on the loader-mapped modules. Included from test_main.cpp after robust_s6_test.h.
#pragma once

#include <string>

namespace rs7btest {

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
// dx11backend: the FX Apply levers
// ---------------------------------------------------------------------------

struct Fx {
  const char* count = nullptr;  // FxApplyCount's refusal
  const char* skip = nullptr;   // FxApplySkip's refusal
  std::string countLine, skipLine;
  resolve::Grant countSlot;
  uint32_t countApply = 0;
  fxskip::Resolved r;
};
void RunFx(Image& img, Fx& f) {
  {
    resolve::Engine e(rg::kManifest);
    f.count = fxapply::CheckIn(e, img.p, &f.countSlot, &f.countApply);
    if (f.count) f.count = (f.countLine = f.count).c_str();
  }
  resolve::Engine e(rg::kManifest);
  f.skip = fxskip::ResolveIn(e, img.p, &f.r);
  if (f.skip) f.skip = (f.skipLine = f.skip).c_str();
}
bool AnalysedFx(const fxskip::Resolved& r, uint32_t apply = 0x65850, uint32_t diRet = 0x14f8f) {
  return r.vt == 0xb96b0 && r.apply == apply && r.getter == 0x15da0 && r.diRet == diRet && r.sites[0] == 0x67ff1 &&
         r.sites[1] == 0x68022 && r.sites[2] == 0x6804c && r.sites[3] == 0x688b8;
}

void FxApply() {
  {
    Image img;
    if (!img.Load(L"dx11backend.dll")) {
      Check(false, "S7b: dx11backend.dll mapped");
      return;
    }
    Fx f;
    RunFx(img, f);
    Check(!f.count && f.countApply == 0x65850 && !f.skip && AnalysedFx(f.r),
          "S7b FX Apply: installed dx11backend: SPassBlock by RTTI, Apply = vt[13] (0x65850) by its hash, ApplyPassBlock "
          "/ RenderStateBlock / ShaderBlock / record evaluators by call and hash, the three leaves by their masked "
          "bytes, the state sites 0x67ff1 / 0x68022 / 0x6804c, the SRV site 0x688b8, drawIndirect's Apply return "
          "0x14f8f (= fx_skip.h's former constants)");
    Why(f.count);
    Why(f.skip);
    // W: both levers write SPassBlock vt[13] only: the grant is that slot, 8 bytes.
    Check(f.countSlot.data() == img.p + 0xb96b0 + 13 * 8 && f.countSlot.size() == 8 &&
              f.r.slot.data() == img.p + 0xb96b0 + 13 * 8 && f.r.slot.size() == 8,
          "S7b FX Apply W: the FxApplyCount and FxApplySkip grants are SPassBlock vt[13], 8 bytes, nothing else");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5a5au;
    Fx f;
    RunFx(img, f);
    Check(!f.count && !f.skip && AnalysedFx(f.r), "S7b FX Apply M0: dx11backend restamped: same places");
  }
  // M1: Apply (vt[13] retargeted), ApplyRenderStateBlock (its three calls), the pass record evaluator moved.
  struct MoveCase {
    uint16_t dep;
    const resolve::FnSig& sig;
    const char* what;
  };
  const MoveCase moves[] = {
      {rg::DX_fxApply, rg::kSig_DX_fxApply, "Apply (vt[13] retargeted)"},
      {rg::DX_fxRenderStateBlock, rg::kSig_DX_fxRenderStateBlock, "ApplyRenderStateBlock (its three calls)"},
      {rg::DX_fxPassRecords, rg::kSig_DX_fxPassRecords, "the pass record evaluator"},
  };
  for (const MoveCase& m : moves) {
    Image img;
    img.Load(L"dx11backend.dll");
    const uint32_t cave = MoveAll(img, Hint(m.dep), m.sig);
    Fx f;
    RunFx(img, f);
    const bool where = m.dep != rg::DX_fxApply || (f.countApply == cave && f.r.apply == cave);
    Check(cave && !f.count && !f.skip && where &&
              AnalysedFx(f.r, m.dep == rg::DX_fxApply ? cave : 0x65850),
          (std::string("S7b FX Apply M1: ") + m.what + " moved: found there, both levers ready").c_str());
    Why(f.count);
    Why(f.skip);
  }
  // M2: one hashed byte of a relied-on function: refused, naming it.
  struct ByteCase {
    uint16_t dep;
    const resolve::FnSig& sig;
    bool count;  // FxApplyCount rests on it too
  };
  const ByteCase bytes[] = {
      {rg::DX_fxApply, rg::kSig_DX_fxApply, true},
      {rg::DX_fxRenderStateBlock, rg::kSig_DX_fxRenderStateBlock, true},
      {rg::DX_fxStateRecords, rg::kSig_DX_fxStateRecords, false},
      {rg::DX_drawIndirect, rg::kSig_DX_drawIndirect, false},
  };
  for (const ByteCase& b : bytes) {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[Hint(b.dep) + Unmasked(b.sig, b.sig.len / 2)] ^= 0x01;
    Fx f;
    RunFx(img, f);
    const char* id = rg::kDeps[b.dep].id;
    Check(f.skip && strstr(f.skip, id) && (b.count ? f.count && strstr(f.count, id) : !f.count),
          (std::string("S7b FX Apply M2: a hashed byte of ") + id + ": refused, naming it" +
           (b.count ? " (both levers)" : " (FxApplySkip only)"))
              .c_str());
    Why(f.skip);
  }
  {
    // The leaves: the renderer getter, the UAV setter, the type map (no .pdata: their masked bytes).
    const uint32_t leaves[] = {0x15da0 + 1, 0x1a590 + 4, 0x5e210 + 0};
    int refused = 0;
    for (uint32_t at : leaves) {
      Image img;
      img.Load(L"dx11backend.dll");
      img.p[at] ^= 0x01;
      Fx f;
      RunFx(img, f);
      refused += !f.count && f.skip && strstr(f.skip, "differs") != nullptr;
      if (!f.skip) printf("     leaf 0x%x changed and not refused\n", at);
    }
    Check(refused == 3, "S7b FX Apply M2: one byte of each leaf (getter, UAV setter, type map): FxApplySkip refused, "
                        "FxApplyCount untouched");
  }
  {
    // drawIndirect's switch table: one entry pointing elsewhere (the hash masks it; the relative hash does not).
    Image img;
    img.Load(L"dx11backend.dll");
    const resolve::FnSig& s = rg::kSig_DX_drawIndirect;
    uint32_t at = 0;
    for (uint16_t i = 0; i < s.maskCount; ++i)  // the last image-relative mask: the table's last entry
      if (s.masks[i].kind == 4) at = Hint(rg::DX_drawIndirect) + s.masks[i].at;
    if (at) *reinterpret_cast<uint32_t*>(img.p + at) += 4;
    Fx f;
    RunFx(img, f);
    Check(at && f.skip && strstr(f.skip, "switch"), "S7b FX Apply M2: a drawIndirect switch-table entry moved: refused");
    Why(f.skip);
  }
  {
    // ApplyPassBlock no longer calling the verified ApplyShaderBlock at the first site: refused.
    Image img;
    img.Load(L"dx11backend.dll");
    const uint32_t call = Hint(rg::DX_applyPassBlock) + static_cast<uint32_t>(rg::kDeps[rg::DX_fxApbAsb].at);
    int32_t d;
    memcpy(&d, img.p + call + 1, 4);
    d += 0x10;
    memcpy(img.p + call + 1, &d, 4);
    Fx f;
    RunFx(img, f);
    Check(call && !f.count && f.skip != nullptr,
          "S7b FX Apply: ApplyPassBlock's ApplyShaderBlock call retargeted: FxApplySkip refused");
    Why(f.skip);
  }
}

// ---------------------------------------------------------------------------
// GraphicsCore: the SimplePassData pass
// ---------------------------------------------------------------------------

const char* Pass(Image& img, resolve::Grant* g, uint32_t* thunk, std::string* line) {
  resolve::Engine e(rg::kManifest);
  const char* why = fwdreccount::ResolvePassIn(e, img.p, static_cast<uintptr_t>(img.Nt()->OptionalHeader.ImageBase),
                                               &fwdreccount::RawSlot, g, thunk);
  return why ? (*line = why).c_str() : nullptr;
}

void ForwardPass() {
  {
    Image img;
    if (!img.Load(L"GraphicsCore.dll")) {
      Check(false, "S7b: GraphicsCore.dll mapped");
      return;
    }
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    const char* why = Pass(img, &g, &thunk, &line);
    Check(!why && thunk == 0xa9ec0 && g.data() == img.p + 0xd9fc0 + 19 * 8 && g.size() == 8,
          "S7b forward pass: installed GraphicsCore: SimplePassData vtable by RTTI (0xd9fc0), slot 19 = the verified "
          "thunk 0xa9ec0 (2.9.30's 0xa9ed0 moved: why ForwardRecCount / ForwardSplit did not start), the execute body "
          "by hash; every learnt offset the compiled one; W: the grant is vt[19], 8 bytes");
    Why(why);
  }
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5a5au;
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    Check(!Pass(img, &g, &thunk, &line) && thunk == 0xa9ec0, "S7b forward pass M0: GraphicsCore restamped: same thunk");
  }
  {
    // M1: the execute body moved (the thunk's jmp follows): found there, the slot still the thunk.
    Image img;
    img.Load(L"GraphicsCore.dll");
    int callers = 0;
    const uint32_t cave = MoveAll(img, Hint(rg::GC_simplePassExec), rg::kSig_GC_simplePassExec, &callers);
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    const char* why = Pass(img, &g, &thunk, &line);
    Check(cave && callers >= 1 && !why && thunk == 0xa9ec0,
          "S7b forward pass M1: the execute body moved (thunk retargeted): found there, ready");
    Why(why);
  }
  {
    // The slot pointing at another thunk of the same shape (not the execute body's): refused.
    Image img;
    img.Load(L"GraphicsCore.dll");
    const uint64_t pref = img.Nt()->OptionalHeader.ImageBase;
    uint64_t v;
    memcpy(&v, img.p + 0xd9fc0 + 19 * 8, 8);
    v += 0x10;
    memcpy(img.p + 0xd9fc0 + 19 * 8, &v, 8);
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    const char* why = Pass(img, &g, &thunk, &line);
    Check(why && strstr(why, "not a verified thunk") && pref,
          "S7b forward pass: slot 19 pointing elsewhere: refused (the start-failure check, by content now)");
    Why(why);
  }
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    img.p[Hint(rg::GC_simplePassExec) + Unmasked(rg::kSig_GC_simplePassExec, 0x100)] ^= 0x01;
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    const char* why = Pass(img, &g, &thunk, &line);
    Check(why && strstr(why, "gc.simplePass.execute"), "S7b forward pass M2: a hashed byte of the execute body: refused");
    Why(why);
  }
  struct FieldCase {
    uint16_t dep;
    int32_t value;
    const char* name;
  };
  const FieldCase shifts[] = {
      {rg::GC_spDataOffset, 0x78, "data offset is not 0x70"},
      {rg::GC_spResOffset, 0x50, "resource offset is not 0x48"},
      {rg::GC_spVectors, 0x440, "item vectors are not at 0x438"},
      {rg::GC_spWireframe, 0x5ae, "first toggle is not at 0x5ac"},
      {rg::GC_spNodeIndex, 0x3a, "node index offset is not 0x38"},
  };
  for (const FieldCase& f : shifts) {
    Image img;
    img.Load(L"GraphicsCore.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kGraphicsCore, img.p, false);
    const int n = SetField(img, clean, f.dep, f.value);
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    const char* why = Pass(img, &g, &thunk, &line);
    Check(n >= 1 && why && strstr(why, f.name),
          (std::string("S7b forward pass M3: ") + rg::kDeps[f.dep].id + " shifted in every use: learnt, refused (" +
           f.name + ")")
              .c_str());
    Why(why);
  }
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kGraphicsCore, img.p, false);
    SetField(img, clean, rg::GC_spWireframe, 0x5b0, 1);
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    const char* why = Pass(img, &g, &thunk, &line);
    Check(why && strstr(why, "gc.simplePass.wireframe"), "S7b forward pass M3b: a toggle offset in one use only: refused");
    Why(why);
  }
}

// ---------------------------------------------------------------------------
// dx11backend: the forward counter's renderer reads
// ---------------------------------------------------------------------------

const char* Renderer(Image& img, std::string* line) {
  resolve::Engine e(rg::kManifest);
  const char* why = fwdreccount::RendererIn(e, img.p, nullptr);
  return why ? (*line = why).c_str() : nullptr;
}

void ForwardRenderer() {
  {
    Image img;
    img.Load(L"dx11backend.dll");
    std::string line;
    resolve::Engine e(rg::kManifest);
    const char* why = fwdreccount::RendererIn(e, img.p, reinterpret_cast<void* const*>(img.p + 0xb2a60));
    Check(!why && e.Dep(rg::DX_rendererFbGetter).rva == 0x15d60 && e.Dep(rg::DX_rendererVpGetter).rva == 0x17010,
          "S7b forward renderer: DX11Renderer vt[54] (0x15d60) / vt[40] (0x17010) by their exact bytes, +0xd4 / "
          "+0x2120 learnt from drawIndirect (= the former fixed checks)");
    Why(why);
    const char* other = fwdreccount::RendererIn(e, img.p, reinterpret_cast<void* const*>(img.p + 0xb2a60 + 8));
    Check(other && strstr(other, "not DX11Renderer"), "S7b forward renderer: another vtable than DX11Renderer's: refused");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[0x15d60 + 5] ^= 0x01;  // vt[54]: the +0xc8 read
    std::string line;
    const char* why = Renderer(img, &line);
    Check(why && strstr(why, "dx.renderer.frameBufferGetter"), "S7b forward renderer M2: one byte of vt[54]: refused");
    Why(why);
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kdx11backend, img.p, false);
    const int n = SetField(img, clean, rg::DX_rendererFlags, 0xd8);
    std::string line;
    const char* why = Renderer(img, &line);
    Check(n == 1 && why && strstr(why, "flags are not at 0xd4"),
          "S7b forward renderer M3: drawIndirect's +0xd4 read shifted: learnt, refused");
    Why(why);
  }
}

// ---------------------------------------------------------------------------
// The payload path on the loader-mapped modules
// ---------------------------------------------------------------------------

void Payload() {
  HMODULE dx = dcsinstall::LoadBinary(L"dx11backend.dll");
  HMODULE gc = dcsinstall::LoadBinary(L"GraphicsCore.dll");
  if (dx && gc) {
    auto* d = reinterpret_cast<uint8_t*>(dx);
    resolve::Grant slot;
    uint32_t apply = 0;
    const char* a = fxapply::Check(d, &slot, &apply);
    const std::string as = a ? a : "";
    resolve::Grant g19;
    const char* b = fwdreccount::VerifyBuild(reinterpret_cast<uint8_t*>(gc), &g19);
    const std::string bs = b ? b : "";
    const char* c;
    {
      std::lock_guard<std::mutex> lock(resolve::payload::Mu());
      c = fwdreccount::RendererIn(resolve::payload::Get(), d, nullptr);
    }
    Check(!a && apply == 0x65850 && slot.data() == d + 0xb96b0 + 13 * 8 && !b &&
              g19.data() == reinterpret_cast<uint8_t*>(gc) + 0xd9fc0 + 19 * 8 && !c,
          "S7b: on the loader-mapped dx11backend and GraphicsCore the payload's engine readies FxApplyCount, "
          "ForwardPass (relocated slot 19 = the verified thunk) and ForwardRenderer; the grants are the two slots");
    if (a) Why(as.c_str());
    if (b) Why(bs.c_str());
    Why(c);
  } else {
    Check(false, "S7b: dx11backend and GraphicsCore loaded (payload)");
  }
  if (gc) FreeLibrary(gc);
  if (dx) FreeLibrary(dx);
}

void Run() {
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;  // never the user's folder from a test
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("update-robust S7b (FX Apply levers, forward pass counters)");
  } else {
    FxApply();
    ForwardPass();
    ForwardRenderer();
    Payload();
  }
  resolve::cache::g_disabled = saved;
}

}  // namespace rs7btest
