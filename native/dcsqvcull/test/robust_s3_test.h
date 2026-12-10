// Offline tests for update-robust wave 1, stream S3 (GraphicsCore): the cascade cache, the G-buffer pass hook and
// the collection descriptors, found and verified by content (resolve/manifest_gen.h GC_*; gb_batch.h gbpass,
// cascade_cache.h ParseTarget / LayoutFrom).
//
// On private copies of the installed GraphicsCore.dll (rstest::Image: read from the install, never written there):
//   clean   every lever ready at the analysed places (the old fixed RVAs as oracles), the learnt offsets equal the
//           constants the code used before (cascache::k*, gbpass::Layout, gbpass::CollLayout defaults)
//   M0      restamp: same; IsGraphicsCore2932 (the recorder's collection layout choice) stays true on 2.9.33's code
//   M1      a relied-on function moved to a new code section (callers / vtable slot / .pdata retargeted): found there
//   M2      one byte changed in a relied-on extent: only the levers resting on it are refused, with one line
//   M3      a learnt offset changed in every use: learnt; M3b in one use only: refused (its uses disagree)
//   M5      the G-buffer pass's RTTI twice: ambiguous, refused
//   slot    slot 19 not at the verified thunk: refused; the slot grant covers slot 19 only (W)
// Included from test_main.cpp after resolve_test.h (it reuses rstest::Image).
#pragma once

#include <string>
#include <vector>

namespace s3test {

namespace rg = resolve::gen;
using rstest::Image;

// The analysed build's places (2.9.32 / 2.9.33): the RVAs gb_batch.h / cascade_cache.h / gb_rec.h hard-coded.
constexpr uint32_t kSmVt = 0xd98d0, kParse = 0xa8170, kCtor = 0xa4870, kShParse = 0x6c3a0;
constexpr uint32_t kGbVt = gbpass::kVtableRva, kExec = 0x88de0, kThunk = gbpass::kThunkRva;
constexpr uint32_t kPush = 0x56a60, kCopy = 0x40a20, kDump = 0x50f10;

bool Ready(resolve::Engine& e, uint16_t lever) { return e.Lever(lever).ready; }
bool AllReady(resolve::Engine& e) {
  return Ready(e, rg::kLeverCascadeCache) && Ready(e, rg::kLeverGBufferPass) && Ready(e, rg::kLeverGBufferCollections);
}
bool Has(resolve::Engine& e, uint16_t lever, const char* what) {
  return e.Lever(lever).line.find(what) != std::string::npos;
}

// A resolution of `img` (no cache).
struct Res {
  resolve::Engine e{rg::kManifest};
  explicit Res(const Image& img) { e.ResolveModule(rg::kGraphicsCore, img.p, false); }
};

// gbpass::IsGraphicsCore2932 through the payload's engine on `img`, resolved afresh (a new private mapping may reuse
// an earlier one's address, which the engine would take as the same image).
bool Is2932(const Image& img) {
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    resolve::payload::Get().ResolveModule(rg::kGraphicsCore, img.p, false, true);
  }
  return gbpass::IsGraphicsCore2932(img.p);
}

const char* GbFind(resolve::Engine& e, const Image& img, gbpass::Layout* l = nullptr, resolve::Grant* slot = nullptr) {
  static std::string line;
  void** vt = nullptr;
  return gbpass::FindIn(e, img.p, &vt, slot, l, &line);
}

// Writes `value` into every use of field `dep` (positions from the manifest, places from a clean resolution); `only`
// >= 0: that use only. The count of places written.
int SetField(Image& img, resolve::Engine& clean, uint16_t dep, int32_t value, int only = -1) {
  const resolve::Dep& d = rg::kDeps[dep];
  int n = 0;
  for (uint16_t k = 0; k < d.useCount; ++k) {
    if (only >= 0 && k != only) continue;
    const resolve::Use& u = rg::kUses[d.useFirst + k];
    const resolve::Outcome& p = clean.Dep(u.parent);
    const std::vector<uint32_t> places = p.sites.empty() ? std::vector<uint32_t>{p.rva} : p.sites;
    for (uint32_t at : places) {
      if (u.width == 1) img.p[at + u.at] = static_cast<uint8_t>(static_cast<int8_t>(value));
      else memcpy(img.p + at + u.at, &value, 4);
      ++n;
    }
  }
  return n;
}

// Moves the function at f (its signature sig) to a new code section: outside targets kept, every E8 / E9 to it and
// every pointer to it in the image retargeted, its .pdata entry moved, the old body destroyed. The new RVA, 0 on no room.
uint32_t Move(Image& img, uint32_t f, const resolve::FnSig& sig, int* callers, int* pointers) {
  const uint32_t cave = img.AddCave(0x2000);
  if (!cave) return 0;
  memcpy(img.p + cave, img.p + f, sig.len);
  for (uint16_t i = 0; i < sig.maskCount; ++i) {
    const resolve::Mask& m = sig.masks[i];
    if (m.kind == resolve::kExtract || m.len != 4) continue;
    int32_t d;
    memcpy(&d, img.p + f + m.at, 4);
    const int64_t target = static_cast<int64_t>(f) + m.at + 4 + m.tail + d;
    const int32_t nd = static_cast<int32_t>(target - (static_cast<int64_t>(cave) + m.at + 4 + m.tail));
    memcpy(img.p + cave + m.at, &nd, 4);
  }
  *callers = img.Retarget(f, cave, f, f + sig.len);
  const uint64_t pref = img.Nt()->OptionalHeader.ImageBase, from = pref + f, to = pref + cave;
  *pointers = 0;
  for (const resolve::pe::Section& s : resolve::pe::Sections(img.p)) {
    if (s.chars & IMAGE_SCN_MEM_EXECUTE) continue;
    for (uint32_t r = s.va; r + 8 <= s.va + s.size; r += 8)
      if (memcmp(img.p + r, &from, 8) == 0) memcpy(img.p + r, &to, 8), ++*pointers;
  }
  auto* rf = reinterpret_cast<IMAGE_RUNTIME_FUNCTION_ENTRY*>(
      img.p + img.Nt()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].VirtualAddress);
  const size_t n = img.Nt()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].Size / sizeof(*rf);
  for (size_t i = 0; i < n; ++i)
    if (rf[i].BeginAddress == f) rf[i].BeginAddress = cave, rf[i].EndAddress = cave + sig.len;
  memset(img.p + f, 0xCC, sig.len);
  return cave;
}

void Clean() {
  Image img;
  if (!img.Load(L"GraphicsCore.dll")) {
    Check(false, "s3: GraphicsCore.dll mapped");
    return;
  }
  Res r(img);
  resolve::Engine& e = r.e;
  const bool places = e.Dep(rg::GC_shadowMapSceneRenderVtbl).rva == kSmVt && e.Dep(rg::GC_parseShadowMap).rva == kParse &&
                      e.Dep(rg::GC_shadowMapModuleCtor).rva == kCtor && e.Dep(rg::GC_shadowsParse).rva == kShParse &&
                      e.Dep(rg::GC_gbufferPassVtbl).rva == kGbVt && e.Dep(rg::GC_gbufferPassExec).rva == kExec &&
                      e.Dep(rg::GC_gbufferPassThunk).sites == std::vector<uint32_t>{kThunk} &&
                      e.Dep(rg::GC_collPush).rva == kPush && e.Dep(rg::GC_collCopy).rva == kCopy &&
                      e.Dep(rg::GC_collDump).rva == kDump;
  Check(AllReady(e) && places && e.Run(rg::kGraphicsCore).refused == 0 && e.Run(rg::kGraphicsCore).moved == 0,
        "s3: installed GraphicsCore: cascade cache, g-buffer pass and collection descriptors ready by content at the "
        "analysed places (vtables 0xd98d0 / 0xd8770, parse 0xa8170, ctor 0xa4870, Shadows parse 0x6c3a0, execute "
        "0x88de0 via the one thunk 0x8b9e0, push 0x56a60 / copy 0x40a20 / dump 0x50f10)");
  for (uint16_t lv : {rg::kLeverCascadeCache, rg::kLeverGBufferPass, rg::kLeverGBufferCollections})
    if (!Ready(e, lv)) printf("     %s\n", e.Lever(lv).line.c_str());

  cascache::Layout cl;
  const char* cwhy = cascache::LayoutFrom(e, &cl);
  Check(!cwhy && cl.count == cascache::kModCount && cl.shadows == cascache::kModShadows &&
            cl.implFirst == cascache::kImplFirst && cl.implSize == cascache::kImplSize &&
            cl.implBox == cascache::kImplBox && cl.boxStride == cascache::kBoxStride && cl.implSM == cascache::kImplSM,
        "s3: cascade cache layout learnt from the code equals the analysed constants (count +0x1a74, Shadows +0x1ab0, "
        "first +0x1d4, texel +0x30, box +0x70 stride 0x38, ShadowMatrix +0x244)");
  if (cwhy) printf("     %s\n", cwhy);

  gbpass::Layout gl;
  resolve::Grant slot;
  const char* gwhy = GbFind(e, img, &gl, &slot);
  const gbpass::Layout def;
  auto** vt = reinterpret_cast<void**>(img.p + kGbVt);
  Check(!gwhy && gl.data == def.data && gl.node == def.node && gl.nodeIndex == def.nodeIndex &&
            gl.vectors == def.vectors && slot.Covers(&vt[gbpass::kExecSlot], 8) &&
            !slot.Covers(&vt[gbpass::kExecSlot - 1], 8) && !slot.Covers(&vt[gbpass::kExecSlot + 1], 8),
        "s3: g-buffer pass: slot 19 is the verified thunk, the item vector offsets learnt (+0x48 +0x40, +0x38, "
        "+0x438) equal the analysed ones, the write grant covers slot 19 and nothing else (W)");
  if (gwhy) printf("     %s\n", gwhy);

  gbpass::CollLayout co;
  std::string line;
  const gbpass::CollLayout cdef;
  Check(!gbpass::CollectionsIn(e, &co, &line) && co.descriptors == cdef.descriptors && co.stride == cdef.stride &&
            co.tag == cdef.tag && co.nodeIndex == cdef.nodeIndex && co.vectors == cdef.vectors &&
            co.contextBytes == cdef.contextBytes && co.descriptors == 0x408 && co.stride == 0x6d8 && co.tag == 0x690,
        "s3: collection descriptors learnt from push / copy / dump equal gb_rec.h's (descriptors +0x408, stride 0x6d8, "
        "tag +0x690, node index +0x38, vectors +0x438, 0x588 context bytes)");
  // The payload's path (gb_rec.h's choice of hash set) on this image.
  Check(Is2932(img), "s3: IsGraphicsCore2932 is true on the installed GraphicsCore's code");
}

void M0() {
  Image img;
  img.Load(L"GraphicsCore.dll");
  img.Nt()->FileHeader.TimeDateStamp ^= 0x00a5a5a5u;
  Res r(img);
  Check(AllReady(r.e) && r.e.Dep(rg::GC_gbufferPassExec).rva == kExec && r.e.Dep(rg::GC_parseShadowMap).rva == kParse &&
            !GbFind(r.e, img) && Is2932(img),
        "s3 M0: GraphicsCore with another PE stamp and the same code: every lever ready at the same places; the "
        "recorder's collection layout is still 2.9.32's (no stamp decides)");
}

void M1() {
  struct Case {
    uint32_t f;
    const resolve::FnSig* sig;
    uint16_t dep, lever;
    const char* what;
  };
  const Case cases[] = {
      {kExec, &rg::kSig_GC_gbufferPassExec, rg::GC_gbufferPassExec, rg::kLeverGBufferPass,
       "the G-buffer execute body (its thunk's jump retargeted)"},
      {kParse, &rg::kSig_GC_parseShadowMap, rg::GC_parseShadowMap, rg::kLeverCascadeCache,
       "ShadowMapModule::parseShadowMap (its vtable slot retargeted)"},
      {kCopy, &rg::kSig_GC_collCopy, rg::GC_collCopy, rg::kLeverGBufferCollections,
       "the descriptor copy (the push's call retargeted)"},
      {kCtor, &rg::kSig_GC_shadowMapModuleCtor, rg::GC_shadowMapModuleCtor, rg::kLeverCascadeCache,
       "ShadowMapModule's constructor (found by its signature)"},
  };
  for (const Case& c : cases) {
    Image img;
    img.Load(L"GraphicsCore.dll");
    int callers = 0, pointers = 0;
    const uint32_t cave = Move(img, c.f, *c.sig, &callers, &pointers);
    Res r(img);
    char what[256];
    snprintf(what, sizeof(what), "s3 M1: %s moved to a new code section: found there, its lever ready", c.what);
    bool ok = cave && Ready(r.e, c.lever) && r.e.Dep(c.dep).rva == cave && r.e.Run(rg::kGraphicsCore).moved >= 1;
    if (c.lever == rg::kLeverGBufferPass) ok = ok && !GbFind(r.e, img);
    if (c.lever == rg::kLeverCascadeCache) ok = ok && !cascache::LayoutFrom(r.e, nullptr);
    Check(ok, what);
    printf("     s3 M1: 0x%x -> 0x%x (%d calls, %d pointers retargeted)%s%s\n", c.f, cave, callers, pointers,
           Ready(r.e, c.lever) ? "" : ": ", Ready(r.e, c.lever) ? "" : r.e.Lever(c.lever).line.c_str());
  }
}

void M2() {
  struct Case {
    uint32_t at;  // the byte changed
    uint16_t dep;
    bool cascade, gbuffer, coll;  // ready after the change
    const char* what;
  };
  const Case cases[] = {
      {kExec + rstest::Unmasked(rg::kSig_GC_gbufferPassExec, rg::kSig_GC_gbufferPassExec.len / 2),
       rg::GC_gbufferPassExec, true, false, true, "a byte of the G-buffer execute body"},
      {kThunk + 1, rg::GC_gbufferPassThunk, true, false, true, "the thunk's mov r8, rdx"},
      {kParse + rstest::Unmasked(rg::kSig_GC_parseShadowMap, 0x100), rg::GC_parseShadowMap, false, true, true,
       "a byte of parseShadowMap"},
      {kShParse + rstest::Unmasked(rg::kSig_GC_shadowsParse, 0x200), rg::GC_shadowsParse, false, true, true,
       "a byte of Shadows::parseShadowMap"},
      {kCtor + rstest::Unmasked(rg::kSig_GC_shadowMapModuleCtor, 0x80), rg::GC_shadowMapModuleCtor, false, true, true,
       "a byte of ShadowMapModule's constructor"},
      {kCopy + rstest::Unmasked(rg::kSig_GC_collCopy, 0x40), rg::GC_collCopy, true, true, false,
       "a byte of the descriptor copy"},
      {kDump + rstest::Unmasked(rg::kSig_GC_collDump, 0x120), rg::GC_collDump, true, true, false,
       "a byte of the collection dump"},
  };
  for (const Case& c : cases) {
    Image img;
    img.Load(L"GraphicsCore.dll");
    img.p[c.at] ^= 0x02;
    Res r(img);
    resolve::Engine& e = r.e;
    const uint16_t refused = !c.cascade ? rg::kLeverCascadeCache
                             : !c.gbuffer ? rg::kLeverGBufferPass
                                          : rg::kLeverGBufferCollections;
    char what[256];
    snprintf(what, sizeof(what), "s3 M2: %s changed: that lever refused with one line naming it, the others ready",
             c.what);
    const bool ok = Ready(e, rg::kLeverCascadeCache) == c.cascade && Ready(e, rg::kLeverGBufferPass) == c.gbuffer &&
                    Ready(e, rg::kLeverGBufferCollections) == c.coll && e.Dep(c.dep).state != resolve::State::Verified &&
                    Has(e, refused, rg::kDeps[c.dep].id) && (c.gbuffer == !GbFind(e, img)) &&
                    (c.coll == Is2932(img));
    Check(ok, what);
    printf("     %s\n", e.Lever(refused).line.c_str());
  }
}

void M3() {
  Image cleanImg;
  cleanImg.Load(L"GraphicsCore.dll");
  Res clean(cleanImg);
  // Every use changed: learnt.
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    const int a = SetField(img, clean.e, rg::GC_smCascadeCount, 0x1a7c);
    const int b = SetField(img, clean.e, rg::GC_shShadowMatrix, 0x254);
    const int c = SetField(img, clean.e, rg::GC_gbVectors, 0x440);
    const int d = SetField(img, clean.e, rg::GC_gbDataOffset, 0x50);
    const int f = SetField(img, clean.e, rg::GC_collStride, 0x6e0);
    Res r(img);
    cascache::Layout cl;
    gbpass::Layout gl;
    gbpass::CollLayout co;
    std::string line;
    const bool ok = a == 2 && b == 1 && c == 1 && d == 1 && f == 2 && AllReady(r.e) && !cascache::LayoutFrom(r.e, &cl) &&
                    cl.count == 0x1a7c && cl.implSM == 0x254 && !GbFind(r.e, img, &gl) && gl.vectors == 0x440 &&
                    gl.data == 0x50 && !gbpass::CollectionsIn(r.e, &co, &line) && co.stride == 0x6e0;
    Check(ok,
          "s3 M3: offsets changed in every use (cascade count, ShadowMatrix, item vectors, pass data, descriptor "
          "stride): learnt, every lever ready with the new values");
  }
  // One use only: refused.
  struct Case {
    uint16_t field, lever;
    int32_t value;
    const char* what;
  };
  const Case cases[] = {
      {rg::GC_smCascadeCount, rg::kLeverCascadeCache, 0x1a7c, "the cascade count in parseShadowMap only"},
      {rg::GC_shFirst, rg::kLeverCascadeCache, 0x1d8, "the first cascade in one of its two uses"},
      {rg::GC_collTag, rg::kLeverGBufferCollections, 0x698, "the descriptor tag in the copy's load only"},
      {rg::GC_collDescs, rg::kLeverGBufferCollections, 0x410, "the descriptor vector in the push only"},
  };
  for (const Case& c : cases) {
    Image img;
    img.Load(L"GraphicsCore.dll");
    SetField(img, clean.e, c.field, c.value, 0);
    Res r(img);
    char what[256];
    snprintf(what, sizeof(what), "s3 M3b: %s changed: its uses disagree, the lever refused", c.what);
    Check(!Ready(r.e, c.lever) && r.e.Dep(c.field).state == resolve::State::Changed && Has(r.e, c.lever, "disagree"),
          what);
  }
  // A layout the hook cannot use (the Shadows call reaches another SceneRender slot): learnt, then refused.
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    SetField(img, clean.e, rg::GC_shSceneRenderCall, 0x10);
    Res r(img);
    Check(Ready(r.e, rg::kLeverCascadeCache) && cascache::LayoutFrom(r.e, nullptr) != nullptr,
          "s3 M3: Shadows::parseShadowMap calling SceneRender slot 2 instead of 1: the cascade cache refuses its layout");
  }
}

void M5AndSlot() {
  // The G-buffer pass's RTTI twice: a second pointer to its complete object locator in .rdata.
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    uint64_t col;
    memcpy(&col, img.p + kGbVt - 8, 8);
    uint32_t at = 0;
    for (const resolve::pe::Section& s : resolve::pe::Sections(img.p))
      if (!(s.chars & IMAGE_SCN_MEM_EXECUTE) && !(s.chars & IMAGE_SCN_MEM_WRITE) && s.va < kGbVt && kGbVt < s.va + s.size)
        at = (s.va + s.size - 32) & ~7u;
    if (at) memcpy(img.p + at, &col, 8);
    Res r(img);
    Check(at && !Ready(r.e, rg::kLeverGBufferPass) && r.e.Dep(rg::GC_gbufferPassVtbl).state == resolve::State::Ambiguous &&
              Ready(r.e, rg::kLeverCascadeCache),
          "s3 M5: the G-buffer pass class's RTTI twice: ambiguous, the hook refused (the cascade cache unaffected)");
  }
  // Slot 19 pointing at slot 18's function: the thunk is verified but the slot is not it.
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    auto** vt = reinterpret_cast<void**>(img.p + kGbVt);
    vt[gbpass::kExecSlot] = vt[gbpass::kExecSlot - 1];
    Res r(img);
    const char* why = GbFind(r.e, img);
    Check(Ready(r.e, rg::kLeverGBufferPass) && why && strstr(why, "slot 19"),
          "s3 slot: slot 19 not at the verified thunk: the g-buffer pass hook refused");
  }
  // A second thunk reaching the execute body (another pass type sharing it): the slot's thunk is still found.
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    const uint32_t cave = img.AddCave(0x100);
    if (cave) {
      memcpy(img.p + cave, img.p + kThunk, 19);
      const int32_t d = static_cast<int32_t>(kExec - (cave + 19));
      memcpy(img.p + cave + 15, &d, 4);
    }
    Res r(img);
    Check(cave && Ready(r.e, rg::kLeverGBufferPass) && r.e.Dep(rg::GC_gbufferPassThunk).count == 2 && !GbFind(r.e, img),
          "s3 M4: a second thunk to the execute body: both verified, slot 19's is the one hooked");
  }
}

void Run() {
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("s3 GraphicsCore content resolution (cascade cache, g-buffer pass, collection descriptors)");
    return;
  }
  Clean();
  M0();
  M1();
  M2();
  M3();
  M5AndSlot();
}

}  // namespace s3test
