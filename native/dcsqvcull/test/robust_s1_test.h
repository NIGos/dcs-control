// Update-robust S1 (NGModel): the model hooks' layout found by content (ng_build.h), on private copies of the
// installed NGModel.dll, dx11backend.dll, metaShader.dll and edterrainGraphics41.dll (rstest::Image: mapped by hand
// into a writable buffer, the install only read). Every S1 lever: shadow texture skip (NGModel / DX11Shader), the
// material texture layout, shadow inst, the G-buffer selection mirror, the g-buffer counter, model timing, the shadow
// caster counter, shadow batching (+ its tail jump), the binder and instance-manager counters.
//   oracles  the old per-build tables (ng_build.h kMoved2932, kVt2932, kCode2932, the fixed dx11backend /
//            metaShader / edterrainGraphics41 RVAs) are exactly what the installed 2.9.33 resolves to
//   M0 restamp only                           -> every lever ready, same places, same layout
//   M1 drawShadow moved to a new code section -> found there (submit, slot helper, globals, imports through it);
//      the ShadowMapRenderable tail jump (a leaf: no .pdata) moved -> found there
//   M2 one relied-on byte changed             -> only the levers resting on it refused (drawShadow, the slot helper,
//      draw's jump table (masked in the hash: the table check), ParseMT2, the counter prefix to a foreign byte)
//   M3 the texture fields in every use        -> learnt (the 2.9.31 layout); in one use only -> refused; an offset
//      outside the known layouts -> refused; handles and count from different layouts -> layout unknown
//   M4 the slot helper's / the tail jump's bytes duplicated -> ambiguous, refused
//   M5 ModelMaterialMT's RTTI duplicated      -> ambiguous: every material lever refused, the layout unknown
//   M6 the instance-manager counter (a timed hook in edterrainGraphics41) refused when the zone cannot be located
//   M7 a stale cache vouching for a changed NGModel -> re-scanned, refused, no grant, no write
// Included from part_resolve.cpp after resolve_test.h (rstest::Image, Unmasked, NgBuildPin).
#pragma once

#include <string>
#include <vector>

namespace rs1test {

namespace rg = resolve::gen;
using rstest::Image;
using rstest::Unmasked;

constexpr uint32_t kMat = 0x59300, kDrawShadow = 0x177e0, kDraw = 0x16160, kSbLeaf = 0xc310, kSmr = 0x59838,
                   kSmrRender = 0x44710, kSrRender = 0x44680, kParse = 0x3e360;

bool Ready(resolve::Engine& e, uint16_t lever) { return e.Lever(lever).ready; }
bool LineHas(resolve::Engine& e, uint16_t lever, const char* what) {
  return e.Lever(lever).line.find(what) != std::string::npos;
}
const uint16_t kNgLevers[] = {rg::kLeverNgTextureLayout, rg::kLeverShadowTextureSkipNg, rg::kLeverShadowInstNg,
                              rg::kLeverGbSelection,     rg::kLeverGbCount,              rg::kLeverModelTiming,
                              rg::kLeverShadowBatchNg,   rg::kLeverShadowBatchTailJump};
bool AllNgReady(const uint8_t* ng) {
  bool ok = true;
  for (uint16_t l : kNgLevers) {
    std::string why;
    if (!ngb::Ready(ng, l, &why)) {
      printf("     %s\n", why.c_str());
      ok = false;
    }
  }
  return ok;
}
// The engine's verdict plus ng_build.h's own checks (jump tables, tail jump).
bool NgReady(const uint8_t* ng, uint16_t lever, std::string* why = nullptr) { return ngb::Ready(ng, lever, why); }
void SetSlot(Image& img, uint32_t vt, int slot, uint32_t target) {
  const uint64_t va = img.Nt()->OptionalHeader.ImageBase + target;
  memcpy(img.p + vt + 8 * slot, &va, 8);
}
// Moves function [f, f + sig.len) into a new code section, keeping every rel32 it holds (RIP operands, calls, jumps)
// pointing where it did, its .pdata entry with it, its callers and vtable slots retargeted, the old body int3.
uint32_t MoveFunction(Image& img, uint32_t f, const resolve::FnSig& sig, uint32_t vt, int slot) {
  const uint32_t cave = img.AddCave(0x1000);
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
  img.Retarget(f, cave, f, f + sig.len);
  auto* rf = reinterpret_cast<IMAGE_RUNTIME_FUNCTION_ENTRY*>(
      img.p + img.Nt()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].VirtualAddress);
  const size_t n = img.Nt()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].Size / sizeof(*rf);
  for (size_t i = 0; i < n; ++i)
    if (rf[i].BeginAddress == f) rf[i].BeginAddress = cave, rf[i].EndAddress = cave + sig.len;
  SetSlot(img, vt, slot, cave);
  memset(img.p + f, 0xCC, sig.len);
  return cave;
}

// The old per-build tables are the oracles of the installed 2.9.33 NGModel.dll's resolution.
void Oracles(Image& ng) {
  NgBuildPin pin;
  bool moved = true;
  for (const ngb::Moved& m : ngb::kMoved2932) {
    const uint32_t at = ngb::At(ng.p, m.from);
    if (at != m.to) printf("     At(0x%x) = 0x%x, the 2.9.32 table says 0x%x\n", m.from, at, m.to);
    moved = moved && at == m.to;
  }
  bool vts = true;
  for (size_t i = 0; i < sizeof(ngb::kVt2932) / sizeof(ngb::kVt2932[0]); ++i) {
    const ngb::Vt &v31 = ngb::kVt2931[i], &v32 = ngb::kVt2932[i];
    const uint32_t target = v32.target ? v32.target : kParse;
    const uint32_t found = v31.target ? ngb::At(ng.p, v31.target) : ngb::DepRva(ng.p, rg::NG_parseMT2);
    vts = vts && ngb::At(ng.p, v31.vt) == v32.vt && found == target;
  }
  bool code = true;
  for (const ngb::Code& c : ngb::kCode2932) {
    const ngb::Code r = ngb::Range(ng.p, c.begin, c.end, c.hash);
    const bool ok = ngb::CodeIs(ng.p, c.begin, c.end, c.hash) && r.begin32 == c.begin32 && r.end32 == c.end32 &&
                    ngb::RawIs(ng.p, r.begin32, r.end32, c.hash32);
    if (!ok) printf("     code row 0x%x..0x%x: CodeIs / Range / 2.9.32 hash disagree\n", c.begin, c.end);
    code = code && ok;
  }
  const bool fixed = ngb::At(ng.p, 0x72e50) == 0x72e50 && ngb::At(ng.p, 0x57df8) == 0x57df8 &&
                     ngb::At(ng.p, 0x57238) == 0x57238 && ngb::At(ng.p, 0x57230) == 0x57230 &&
                     ngb::At(ng.p, 0x590d8) == 0x590d8 && ngb::At(ng.p, 0x44371) == ngb::kTriAdd2932;
  float flir = 0;
  memcpy(&flir, ng.p + ngb::At(ng.p, 0x57df8), 4);
  const int build = ngb::BuildOf(ng.p);
  Check(moved && vts && code && fixed && flir == 1.0f && build == ngb::k2932 && AllNgReady(ng.p),
        "robust S1: installed NGModel.dll resolved by content = the old 2.9.32 tables (every moved RVA, the six "
        "vtable rows and slot targets, the eleven code rows with their 2.9.32 hashes, globals / imports / FLIR "
        "threshold / counter add), layout 2.9.32 (+0x248 / +0x2e0), every NGModel lever ready");
}

void OtherModules() {
  Image dx, ms, etg;
  if (!dx.Load(L"dx11backend.dll") || !ms.Load(L"metaShader.dll") || !etg.Load(L"edterrainGraphics41.dll")) {
    Check(false, "robust S1: dx11backend / metaShader / edterrainGraphics41 mapped");
    return;
  }
  Image ng;
  ng.Load(L"NGModel.dll");
  resolve::Engine e(rg::kManifest);
  e.ResolveModule(rg::kNGModel, ng.p, false);
  e.ResolveModule(rg::kdx11backend, dx.p, false);
  e.ResolveModule(rg::kmetaShader, ms.p, false);
  const resolve::ModuleRun& run = e.ResolveModule(rg::kedterrainGraphics41, etg.p, false);
  const bool oracles = e.Dep(rg::DX_shaderVtbl).rva == 0xb43b8 && e.Dep(rg::DX_shaderDtor).rva == 0x1d3c0 &&
                       e.Dep(rg::DX_shaderSetTexture).rva == 0x1fd70 && e.Dep(rg::MS_vtbl).rva == 0xd9cc8 &&
                       e.Dep(rg::MS_setupParams).rva == 0x723a0 && e.Dep(rg::MS_render).rva == 0x71fa0 &&
                       e.Dep(rg::ETG_periphLodVtbl).rva == 0x14f4f8 && e.Dep(rg::ETG_im2Marking).rva == 0x9fbf0;
  const bool ready = Ready(e, rg::kLeverShadowTextureSkipDx) && Ready(e, rg::kLeverShadowCount) &&
                     Ready(e, rg::kLeverBinderCount) && Ready(e, rg::kLeverImCount);
  const bool allowed = resolve::payload::AllowedIn(run, 0x9fbf0, nullptr);
  Check(oracles && ready && allowed,
        "robust S1: DX11Shader (0xb43b8: dtor 0x1d3c0, setTexture 0x1fd70), MetaShaderImpl2 (0xd9cc8: 0x723a0 / "
        "0x71fa0) and InstanceManager2 vt[19] (0x9fbf0, outside the zone check) found by content, as the old fixed "
        "RVAs; shadow texture skip (DX11Shader), shadow caster, binder and instance-manager counters ready");
  // M2 in dx11backend: setTexture changed refuses the two levers that rest on it, not the binder counters.
  {
    Image dx2;
    dx2.Load(L"dx11backend.dll");
    dx2.p[0x1fd70 + Unmasked(rg::kSig_DX_shaderSetTexture, 0x10)] ^= 0x01;
    resolve::Engine e2(rg::kManifest);
    e2.ResolveModule(rg::kNGModel, ng.p, false);
    e2.ResolveModule(rg::kdx11backend, dx2.p, false);
    e2.ResolveModule(rg::kmetaShader, ms.p, false);
    Check(!Ready(e2, rg::kLeverShadowTextureSkipDx) && !Ready(e2, rg::kLeverShadowCount) &&
              Ready(e2, rg::kLeverBinderCount) && Ready(e2, rg::kLeverNgTextureLayout),
          "robust S1 M2: DX11Shader::setTexture changed: shadow texture skip (DX11Shader) and the shadow caster "
          "counter refused, the binder counters and the NGModel layout unaffected");
  }
  // M6: a zone anchor changed: the instance-manager counter's timed hook is refused (every write in the module).
  {
    Image etg2;
    etg2.Load(L"edterrainGraphics41.dll");
    etg2.p[0x61050 + Unmasked(rg::kSig_ETG_zoneDecoder, 0x20)] ^= 0x01;
    resolve::Engine e3(rg::kManifest);
    const resolve::ModuleRun& r3 = e3.ResolveModule(rg::kedterrainGraphics41, etg2.p, false);
    Check(r3.forbid.all && !Ready(e3, rg::kLeverImCount) &&
              e3.Dep(rg::ETG_im2Marking).state == resolve::State::Forbidden,
          "robust S1 M6: the zone check cannot be located: the instance-manager counter (a timed hook) is refused");
  }
  // The grants the S1 hooks write through: exactly the slot, nothing past the vtable.
  const resolve::Grant mat5 = e.GrantFor(rg::NG_matVtbl, 5 * 8, 8), past = e.GrantFor(rg::NG_matVtbl, 7 * 8, 8);
  const resolve::Grant im19 = e.GrantFor(rg::ETG_periphLodVtbl, 19 * 8, 8);
  Check(mat5.data() == ng.p + kMat + 40 && mat5.size() == 8 && !past.ok() && im19.data() == etg.p + 0x14f4f8 + 152,
        "robust S1: ModelMaterialMT vt[5] and InstanceManager2 vt[19] granted at their slots; no grant past a vtable");
}

void Mutations() {
  NgBuildPin pin;
  // M0
  {
    Image ng;
    ng.Load(L"NGModel.dll");
    ng.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5a5au;
    Check(AllNgReady(ng.p) && ngb::BuildOf(ng.p) == ngb::k2932 && ngb::At(ng.p, 0x17750) == kDrawShadow,
          "robust S1 M0: NGModel with another PE stamp: same places, layout 2.9.32, every lever ready");
  }
  // M1: drawShadow moved.
  {
    Image ng;
    ng.Load(L"NGModel.dll");
    const uint32_t cave = MoveFunction(ng, kDrawShadow, rg::kSig_NG_drawShadow, kMat, 5);
    Check(cave && NgReady(ng.p, rg::kLeverShadowTextureSkipNg) && ngb::At(ng.p, 0x17750) == cave &&
              ngb::At(ng.p, 0x131e0) == 0x131f0 && ngb::At(ng.p, 0x72e50) == 0x72e50 &&
              ngb::At(ng.p, 0x57238) == 0x57238 && ngb::BuildOf(ng.p) == ngb::k2932 &&
              ngb::CodeIs(ng.p, 0x17750, 0x17892, 0x49534eb2132118cfull),
          "robust S1 M1: drawShadow moved to a new code section: found there, its submit, slot helper, globals and "
          "imports through it; shadow texture skip ready, layout 2.9.32");
    printf("     robust S1 M1: drawShadow 0x177e0 -> 0x%x\n", cave);
  }
  // M1b: the tail jump moved (a leaf: no .pdata).
  {
    Image ng;
    ng.Load(L"NGModel.dll");
    const uint32_t cave = ng.AddCave(0x1000);
    if (cave) {
      memcpy(ng.p + cave, ng.p + kSmrRender, 22);
      memset(ng.p + kSmrRender, 0xCC, 22);
      SetSlot(ng, kSmr, 1, cave);
    }
    Check(cave && NgReady(ng.p, rg::kLeverShadowBatchTailJump) && ngb::At(ng.p, 0x443e0) == cave,
          "robust S1 M1b: ShadowMapRenderable vt[1] (a leaf tail jump) moved: found at its new place by its bytes");
  }
  // M2: one relied-on byte changed.
  {
    Image ng;
    ng.Load(L"NGModel.dll");
    ng.p[kDrawShadow + Unmasked(rg::kSig_NG_drawShadow, 0x40)] ^= 0x01;
    std::string why;
    const bool refused = !NgReady(ng.p, rg::kLeverNgTextureLayout, &why) && !NgReady(ng.p, rg::kLeverShadowTextureSkipNg);
    const bool others = NgReady(ng.p, rg::kLeverGbCount) && NgReady(ng.p, rg::kLeverModelTiming) &&
                        NgReady(ng.p, rg::kLeverShadowBatchNg);
    const int build = ngb::Use(ng.p);
    alignas(8) uint8_t mat[0x300] = {};
    *reinterpret_cast<uint32_t*>(mat + 0x2e0) = 3;
    const bool noTex = ngb::TexN(mat) == 0 && ngb::Tex(mat)[0] == -1 && !ngb::LayoutKnown();
    Check(refused && others && build == ngb::kUnknown && noTex && why.find("ng.drawShadow changed") != std::string::npos,
          "robust S1 M2: one byte of drawShadow changed: the texture layout and shadow texture skip refused (one "
          "line), layout unknown (no texture handles read), the levers not resting on it still ready");
    printf("     %s\n", why.c_str());
  }
  {
    Image ng;
    ng.Load(L"NGModel.dll");
    ng.p[kSbLeaf + 3] ^= 0x01;
    Check(!NgReady(ng.p, rg::kLeverShadowTextureSkipNg) && NgReady(ng.p, rg::kLeverNgTextureLayout),
          "robust S1 M2: the structured-buffer slot helper changed: shadow texture skip refused, the layout kept");
  }
  {
    Image ng;
    ng.Load(L"NGModel.dll");
    int32_t entry;
    memcpy(&entry, ng.p + kDraw + rg::kNgDrawTableOff + 8, 4);
    entry += 4;  // one case lands elsewhere: masked in draw's hash, caught by the table check
    memcpy(ng.p + kDraw + rg::kNgDrawTableOff + 8, &entry, 4);
    std::string why;
    Check(!NgReady(ng.p, rg::kLeverGbSelection, &why) && why.find("jump table") != std::string::npos &&
              !ngb::CodeIs(ng.p, 0x1647c, 0x164a4, 0x24760084557e75b3ull) && NgReady(ng.p, rg::kLeverGbCount),
          "robust S1 M2: one entry of draw's pass jump table changed: the selection mirror refused (table check), "
          "the g-buffer counter kept");
    printf("     %s\n", why.c_str());
  }
  {
    Image ng;
    ng.Load(L"NGModel.dll");
    ng.p[kSrRender + ngb::kSrLockAt] = 0x3E;  // PlainTriangleCounter applied
    const bool plain = NgReady(ng.p, rg::kLeverGbCount) &&
                       !ngb::CodeIs(ng.p, 0x44350, 0x443dc, 0x48801b542c9549beull) &&
                       ngb::CodeIs(ng.p, 0x44372, 0x443dc, 0xb2afd5dce29e49cfull);
    ng.p[kSrRender + ngb::kSrLockAt] = 0x90;
    const bool foreign = !NgReady(ng.p, rg::kLeverGbCount);
    Check(plain && foreign,
          "robust S1 M2: the counter add's prefix 3E (plain counter applied) keeps the g-buffer counter; a foreign "
          "byte there refuses it; the whole-function row still requires F0");
  }
  {
    Image ng;
    ng.Load(L"NGModel.dll");
    ng.p[kParse + Unmasked(rg::kSig_NG_parseMT2, 0x80)] ^= 0x01;
    Check(!NgReady(ng.p, rg::kLeverModelTiming) && NgReady(ng.p, rg::kLeverShadowTextureSkipNg),
          "robust S1 M2: ParseMT2 changed: model timing refused only");
  }
  // M3: the texture fields.
  auto withFields = [](uint32_t handles, uint32_t count0, uint32_t count1) {
    Image ng;
    ng.Load(L"NGModel.dll");
    memcpy(ng.p + kDrawShadow + 0xd4, &handles, 4);
    memcpy(ng.p + kDrawShadow + 0xc6, &count0, 4);
    memcpy(ng.p + kDrawShadow + 0xfe, &count1, 4);
    std::string why;
    const bool ready = NgReady(ng.p, rg::kLeverNgTextureLayout, &why);
    return std::make_pair(ready ? ngb::BuildOf(ng.p) : -1, why);
  };
  {
    const auto learnt = withFields(0x240, 0x2d8, 0x2d8);
    const auto one = withFields(0x248, 0x2d8, 0x2e0);
    const auto foreign = withFields(0x250, 0x2e8, 0x2e8);
    const auto mixed = withFields(0x240, 0x2e0, 0x2e0);
    Check(learnt.first == ngb::k2931, "robust S1 M3: the texture fields at the 2.9.31 offsets in every use: learnt (2.9.31 layout)");
    Check(one.first == -1 && one.second.find("disagree") != std::string::npos,
          "robust S1 M3b: the texture count changed in one use only: its uses disagree, refused");
    Check(foreign.first == -1, "robust S1 M3c: texture fields outside the known layouts (+0x250 / +0x2e8): refused");
    Check(mixed.first == ngb::kUnknown,
          "robust S1 M3d: handles of one layout and a count of the other (not 0x98 apart): layout unknown");
    printf("     %s\n", one.second.c_str());
  }
  // M4: duplicated bytes.
  {
    Image ng;
    ng.Load(L"NGModel.dll");
    const uint32_t cave = ng.AddCave(0x1000);
    if (cave) memcpy(ng.p + cave + 0x10, ng.p + kSbLeaf, 22), memcpy(ng.p + cave + 0x40, ng.p + kSmrRender, 22);
    std::string why;
    Check(cave && !NgReady(ng.p, rg::kLeverShadowTextureSkipNg, &why) && why.find("ambiguous") != std::string::npos &&
              !NgReady(ng.p, rg::kLeverShadowBatchTailJump) && NgReady(ng.p, rg::kLeverNgTextureLayout),
          "robust S1 M4: the slot helper's and the tail jump's bytes twice: ambiguous, both levers refused");
  }
  // M5: ModelMaterialMT's RTTI twice.
  {
    Image ng;
    ng.Load(L"NGModel.dll");
    uint64_t col;
    memcpy(&col, ng.p + kMat - 8, 8);
    uint32_t at = 0;
    for (const resolve::pe::Section& s : resolve::pe::Sections(ng.p))
      if (!(s.chars & IMAGE_SCN_MEM_EXECUTE) && !(s.chars & IMAGE_SCN_MEM_WRITE) && s.va < kMat && kMat < s.va + s.size)
        at = (s.va + s.size - 32) & ~7u;
    if (at) memcpy(ng.p + at, &col, 8);
    Check(at && !NgReady(ng.p, rg::kLeverShadowInstNg) && !NgReady(ng.p, rg::kLeverShadowBatchNg) &&
              ngb::BuildOf(ng.p) == ngb::kUnknown && ngb::At(ng.p, 0x592f0) == 0 && NgReady(ng.p, rg::kLeverModelTiming),
          "robust S1 M5: ModelMaterialMT's RTTI twice: ambiguous, every material lever refused, layout unknown, "
          "At() 0 (never a guessed place)");
  }
  // Not an image.
  {
    static uint8_t notPe[0x400];
    Check(ngb::BuildOf(nullptr) == ngb::kUnknown && ngb::BuildOf(notPe) == ngb::kUnknown &&
              ngb::At(notPe, 0x592f0) == 0 && !ngb::CodeIs(notPe, 0x17750, 0x17892, 0x49534eb2132118cfull),
          "robust S1: no module / not a PE: layout unknown, no place, no code match");
  }
}

// M7: a stale cache entry vouching for a changed NGModel.
void StaleCache() {
  wchar_t cur[MAX_PATH];
  GetCurrentDirectoryW(MAX_PATH, cur);
  const std::wstring saved = resolve::cache::g_dir;
  const bool disabled = resolve::cache::g_disabled;
  resolve::cache::g_dir = std::wstring(cur) + L"\\resolve_cache_s1";
  resolve::cache::g_disabled = false;
  Image ng, bad;
  ng.Load(L"NGModel.dll");
  bad.Load(L"NGModel.dll");
  bad.p[kDrawShadow + Unmasked(rg::kSig_NG_drawShadow, 0x40)] ^= 0x01;
  resolve::Engine e1(rg::kManifest);
  const resolve::ModuleRun r1 = e1.ResolveModule(rg::kNGModel, ng.p);
  resolve::cache::File f;
  const bool read = resolve::cache::Read(r1.key, rg::kVersion, f);
  f.key = {r1.key.module, resolve::pe::Stamp(bad.p), resolve::pe::SizeOfImage(bad.p), resolve::pe::TextDigest(bad.p)};
  resolve::cache::Write(f);
  resolve::ledger::Reset();
  resolve::ledger::g_on = true;
  resolve::Engine e2(rg::kManifest);
  const resolve::ModuleRun r2 = e2.ResolveModule(rg::kNGModel, bad.p);
  const bool noGrant = !e2.GrantFor(rg::NG_drawShadow, 0, 8).ok();
  resolve::ledger::g_on = false;
  Check(read && r1.cacheWritten && r2.staleCache && !r2.fromCache && !Ready(e2, rg::kLeverNgTextureLayout) &&
            !Ready(e2, rg::kLeverShadowTextureSkipNg) && noGrant && resolve::ledger::g_writes == 0,
        "robust S1 M7: a cache entry vouching for an NGModel whose drawShadow changed: re-scanned, refused, no grant, "
        "no write");
  resolve::cache::g_dir = saved;
  resolve::cache::g_disabled = disabled;
}

void Run() {
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("robust S1 NGModel mutation suite (NGModel, dx11backend, metaShader, edterrainGraphics41)");
    return;
  }
  Image ng;
  if (!ng.Load(L"NGModel.dll")) {
    Check(false, "robust S1: NGModel.dll mapped");
    return;
  }
  const ULONGLONG t0 = GetTickCount64();
  Oracles(ng);
  OtherModules();
  Mutations();
  StaleCache();
  printf("     robust S1: %llu ms\n", static_cast<unsigned long long>(GetTickCount64() - t0));
}

}  // namespace rs1test
