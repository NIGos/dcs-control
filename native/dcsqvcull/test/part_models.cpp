// DcsQvCullTests, part models: shadow and G-buffer instancing, their recorders.
// The parts and what they share: qv_test.h.
#include "qv_test.h"

// Unnamed: a function of a header this part only borrows from is left out when nothing here uses it.
namespace {
#include "dcs_install.h"  // DCS install lookup (no machine-specific paths)
#include "shadow_inst_test.h"
#include "shadow_tex_test.h"
#include "gb_inst_test.h"
#include "shadow_batch_test.h"
#include "shadow_plan_test.h"
#include "gb_batch_test.h"
#include "deferred_rec_test.h"
#include "reshade_test.h"  // the recorders under the real ReShade, by hand (QV_RESHADE_DLL)
#include "shadow_rec_test.h"
#include "gb_rec_count_test.h"
#include "gb_rec_test.h"
#include "gb_rec_cockpit_test.h"
#include "robustness_test.h"
#include "long_session_test.h"
#include "r59_inst_map_test.h"  // R59: shadow_inst maps reuse destroyed shaders' slots
#include "r133_test.h"       // R133: the recorder's motion vectors (exec-time freshness rig, the verify's bracket, dump)
#include "r144_test.h"  // R144: Live mode phase 2 (AllocSlabs / Diagnostics live, settings.cfg followed live)

// Wall time per group in ms (qv_shard.h: what it is for, how it was measured).
const qvshard::Cost kCosts[] = {
    {"shadow tex pure", 11}, {"gbbtest build", 15}, {"shadow tex ngmodel", 11}, {"sitest 1", 73000}, {"sitest cache", 212000},
    {"sitest prewarm", 125000}, {"sttest", 16000}, {"sbtest", 15}, {"gbbtest", 33}, {"grtex", 13}, {"rbtest", 3500},
    {"r133test", 63}, {"r59map", 290}, {"r144test", 45},
};

// Runs a part of the groups by hand (QV_*_ONLY and the like); true: it ran.
bool Switches() {
  if (const char* dll = getenv("QV_RESHADE_DLL")) {
    reshadetest::Run(dll);
    return true;
  }
  // QV_DEFREC_ONLY=1: only the deferred-recording tests (R15 A1 infrastructure).
  // QV_DEFREC_BENCH=<rounds>: only its render-thread timing benchmark (3 runs).
  if (const char* n = getenv("QV_DEFREC_BENCH")) {
    drtest::Bench(atoi(n) > 2 ? atoi(n) : 15);
    return true;
  }
  if (getenv("QV_DEFREC_ONLY")) {
    drtest::Run();
    drtest::RunEmulated();
    drtest::RunSharedBuffers(false);
    drtest::RunSharedBuffers(true);
    return true;
  }
  if (getenv("QV_R133_ONLY")) {  // R133: only the recorder motion-vector tests (QV_R95_HW=1: the GPU too)
    r133test::Run();
    if (const char* hw = getenv("QV_R95_HW"); hw && atoi(hw) != 0) r133test::Run(true);
    return true;
  }
  // QV_SHREC_ONLY=1: only the shadow recorder tests (R17 S1-S3).
  if (getenv("QV_SHREC_ONLY")) {
    srtest::Run();
    return true;
  }
  // QV_GBREC_ONLY=1: only the G-buffer recorder tests (R18 S1-S3).
  if (getenv("QV_GBREC_ONLY")) {
    grtest::Run();
    gbcktest::Run();
    return true;
  }
  // QV_ROBUST_ONLY=1: only the robustness-round regression tests.
  if (getenv("QV_ROBUST_ONLY")) {
    rbtest::Run();
    return true;
  }
  // QV_LONGSESS_ONLY=1: only the long-session round's tests (reused meshes, table bounds, weights, pages, GPU share).
  if (getenv("QV_LONGSESS_ONLY")) {
    lstest::Run();
    return true;
  }
  return false;
}

void Groups() {

  // Shadow texture skip: pure helpers.
  if (QvGroup("shadow tex pure")) {
    using namespace shadowtex;
    Check(NameRefers("Diffuse", "Diffuse") && NameRefers("Arr", "Arr[1]") && NameRefers("s", "s.tex") &&
              !NameRefers("Diffuse", "DiffuseMap") && !NameRefers("Diffuse", "diffuse") &&
              !NameRefers("NormalMap", "Diffuse") && NameRefers(nullptr, "x"),
          "shadow tex: binding names match variables by base name");
    // DXBC parser against the D3D compiler's own reflection.
    HMODULE dc = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = dc ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dc, "D3DCompile")) : nullptr;
    auto reflect = dc ? reinterpret_cast<decltype(&D3DReflect)>(GetProcAddress(dc, "D3DReflect")) : nullptr;
    if (!compile || !reflect) {
      QvSkip("shadow tex: d3dcompiler_47.dll not available\n");
    } else {
      const char* src =
          "Texture2D Diffuse; Texture2D NormalMap; Texture2D Unused; Texture2D Arr[3]; Texture2D DamageMask;\n"
          "SamplerState S; StructuredBuffer<float4> sbPositions; cbuffer C { float4 k; };\n"
          "float4 ps(float4 p : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
          "  clip(Diffuse.Sample(S, uv).a - 0.5); return Arr[1].Sample(S, uv) * k + DamageMask.Sample(S, uv); }\n"
          "float4 ps_none(float4 p : SV_Position) : SV_Target { return 1; }\n"
          "float4 vs(float4 pos : POSITION) : SV_Position {\n"
          "  return sbPositions[(uint)pos.w] + NormalMap.SampleLevel(S, pos.xy, 0); }\n"
          "struct G { float4 p : SV_Position; };\n"
          "[maxvertexcount(3)] void gs(triangle G i[3], inout TriangleStream<G> o) {\n"
          "  for (int j = 0; j < 3; ++j) o.Append(i[j]); }\n";
      struct Case {
        const char* entry;
        const char* target;
      } cases[] = {{"ps", "ps_5_0"}, {"ps", "ps_5_1"}, {"ps_none", "ps_5_0"}, {"vs", "vs_5_0"},
                   {"vs", "vs_5_1"}, {"gs", "gs_4_0"}};
      bool allMatch = true, truncOk = true, sawUnused = false, sawDiffuse = false;
      for (const Case& c : cases) {
        ID3DBlob* code = nullptr;
        ID3DBlob* err = nullptr;
        if (FAILED(compile(src, strlen(src), "t.hlsl", nullptr, nullptr, c.entry, c.target, 0, 0, &code, &err))) {
          printf("     compile %s %s failed: %s\n", c.entry, c.target,
                 err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
          allMatch = false;
          if (err) err->Release();
          continue;
        }
        const char* names[kMaxBindings];
        const auto* bytes = static_cast<const uint8_t*>(code->GetBufferPointer());
        const size_t size = code->GetBufferSize();
        const int n = ParseDxbcBindings(bytes, size, names, kMaxBindings);
        ID3D11ShaderReflection* r = nullptr;
        bool match = n >= 0 && SUCCEEDED(reflect(bytes, size, __uuidof(ID3D11ShaderReflection),
                                                 reinterpret_cast<void**>(&r)));
        if (match) {
          D3D11_SHADER_DESC sd = {};
          r->GetDesc(&sd);
          match = static_cast<UINT>(n) == sd.BoundResources;
          for (UINT i = 0; match && i < sd.BoundResources; ++i) {
            D3D11_SHADER_INPUT_BIND_DESC bd = {};
            r->GetResourceBindingDesc(i, &bd);
            match = strcmp(bd.Name, names[i]) == 0;
          }
          r->Release();
        }
        std::string list;
        for (int i = 0; i < n; ++i) {
          sawUnused |= strcmp(names[i], "Unused") == 0;
          sawDiffuse |= strcmp(names[i], "Diffuse") == 0;
          list += i ? " " : "";
          list += names[i];
        }
        printf("     %s %s: %d bindings [%s]%s\n", c.entry, c.target, n, list.c_str(),
               match ? "" : "  <-- differs from D3DReflect");
        allMatch &= match;
        // A truncated blob is rejected, never read out of bounds.
        std::vector<uint8_t> copy(bytes, bytes + size);
        for (size_t cut = 0; cut < size; cut += 7) {
          std::vector<uint8_t> t(copy.begin(), copy.begin() + cut);
          if (ParseDxbcBindings(t.data(), t.size(), names, kMaxBindings) >= 0) truncOk = false;
        }
        code->Release();
      }
      Check(allMatch, "shadow tex: RDEF parser lists exactly D3DReflect's bound resources (SM4.0/5.0/5.1)");
      Check(truncOk, "shadow tex: truncated DXBC rejected");
      Check(sawDiffuse && !sawUnused, "shadow tex: unused textures are not listed, used ones are");
      uint8_t junk[64] = {'D', 'X', 'B', 'C'};
      const char* names[4];
      Check(ParseDxbcBindings(junk, sizeof(junk), names, 4) < 0 && ParseDxbcBindings(nullptr, 0, names, 4) < 0,
            "shadow tex: malformed DXBC rejected");
    }
    // Records -> read mask.
    MaskEntry e;
    alignas(16) static uint8_t recs[0x50 * 5];
    const char* recNames[5] = {"Diffuse", "NormalMap", "Arr", nullptr, "Specular"};
    for (int i = 0; i < 5; ++i) *reinterpret_cast<const char**>(recs + i * 0x50 + 0x30) = recNames[i];
    e.recBegin = recs;
    e.recCount = 5;
    e.state = 1;
    const char* bound[] = {"S", "Diffuse", "Arr[1]", "sbPositions"};
    MarkRead(e, bound, 4);
    Check(!Skippable(e, 0) && Skippable(e, 1) && !Skippable(e, 2) && !Skippable(e, 3) && Skippable(e, 4) &&
              !Skippable(e, 5) && !Skippable(e, -1) && !Skippable(e, 1ll << 40),
          "shadow tex: mask keeps read, unnamed and out-of-range parameters");
    e.state = -1;
    Check(!Skippable(e, 1), "shadow tex: a 'keep' entry skips nothing");
    // Cache.
    auto* cache = new MaskCache;
    MaskEntry m;
    m.state = 1;
    m.techA = 7;
    m.techB = 8;
    m.effect = &m;
    uint8_t keys[3];
    bool ok = cache->Insert(&keys[0], m) && cache->Insert(&keys[1], m);
    ok = ok && cache->Find(&keys[0], 7, 8, &m, nullptr, nullptr, nullptr) &&
         !cache->Find(&keys[0], 7, 9, &m, nullptr, nullptr, nullptr) &&     // other technique
         !cache->Find(&keys[0], 7, 8, &keys, nullptr, nullptr, nullptr) &&  // other effect (fingerprint)
         !cache->Find(&keys[2], 7, 8, &m, nullptr, nullptr, nullptr);
    cache->Invalidate(&keys[0]);
    ok = ok && !cache->Find(&keys[0], 7, 8, &m, nullptr, nullptr, nullptr) &&
         cache->Find(&keys[1], 7, 8, &m, nullptr, nullptr, nullptr) && cache->Used() == 1;
    ok = ok && cache->Insert(&keys[0], m) && cache->Find(&keys[0], 7, 8, &m, nullptr, nullptr, nullptr);
    Check(ok, "shadow tex: cache finds by shader + fingerprint, destructor invalidation forgets");
    std::vector<uint8_t> many(MaskCache::kSize + 1);
    size_t stored = 0;
    for (size_t i = 2; i < many.size(); ++i) stored += cache->Insert(&many[i], m) != nullptr;
    Check(stored == MaskCache::kSize - 2 && !cache->Insert(&many[0], m), "shadow tex: full cache refuses inserts");
    delete cache;
  }

  // G-buffer batching build checks, before the next block patches NGModel's image.
  if (QvGroup("gbbtest build")) gbbtest::BuildChecks();

  // Shadow texture skip: the C copy of ModelMaterialMT slot 5 against the real
  // machine code of a supported NGModel.dll (loaded without imports; its IAT
  // entries, globals and the submit are redirected to fakes).
  if (QvGroup("shadow tex ngmodel")) {
    using namespace stx;
    HMODULE ngm = dcsinstall::LoadBinary(L"NGModel.dll");
    HMODULE dxm = dcsinstall::LoadBinary(L"dx11backend.dll");
    if (!dcsinstall::Found()) {
      dcsinstall::Skip("shadow tex");
    } else if (!ngm || !dxm) {
      QvSkip("shadow tex: DCS binaries not found\n");
    } else if (const char* why = VerifyBuild(reinterpret_cast<uint8_t*>(ngm), reinterpret_cast<uint8_t*>(dxm))) {
      Check(false, "shadow tex: installed NGModel/dx11backend passes compatibility checks");
      printf("     %s\n", why);
    } else if (ngb::BuildOf(reinterpret_cast<const uint8_t*>(ngm)) == ngb::kUnknown) {
      QvSkip("shadow tex: execution fixture does not cover this layout\n");
    } else {
      auto* ng = reinterpret_cast<uint8_t*>(ngm);
      const Addrs a = shadowtex::g_at;
      uint8_t savedSubmit[12];
      memcpy(savedSubmit, ng + a.submit, sizeof(savedSubmit));
      uint64_t savedGetTexture, savedValid, savedGlobals;
      memcpy(&savedGetTexture, ng + a.iatGetTexture, sizeof(savedGetTexture));
      memcpy(&savedValid, ng + a.iatValid, sizeof(savedValid));
      memcpy(&savedGlobals, ng + a.globals, sizeof(savedGlobals));
      // Redirect what slot 5 reaches outside itself.
      void* redirect = reinterpret_cast<void*>(&FakeGetTexture);
      WriteCode(ng + a.iatGetTexture, &redirect, 8);
      redirect = reinterpret_cast<void*>(&FakeValid);
      WriteCode(ng + a.iatValid, &redirect, 8);
      redirect = g_globals;
      WriteCode(ng + a.globals, &redirect, 8);
      uint8_t jmp[12] = {0x48, 0xb8};
      const uint64_t target = reinterpret_cast<uint64_t>(&FakeSubmit);
      memcpy(jmp + 2, &target, 8);
      jmp[10] = 0xff;
      jmp[11] = 0xe0;  // mov rax, FakeSubmit; jmp rax
      WriteCode(ng + a.submit, jmp, sizeof(jmp));
      *reinterpret_cast<uint8_t**>(g_globals + 0x80) = g_sbArray;
      for (int i = 0; i < 8; ++i) *reinterpret_cast<uint64_t*>(g_sbArray + 0x20 + i * 0x30) = 0x5b00 + i;
      g_shaderVtbl[26] = reinterpret_cast<void*>(&FakeSetTex);
      g_shaderVtbl[27] = reinterpret_cast<void*>(&FakeSetSb);
      *reinterpret_cast<void**>(g_shader) = g_shaderVtbl;
      *reinterpret_cast<void**>(g_shader + 0xc8) = g_records;
      for (int i = 0; i < 16; ++i) *reinterpret_cast<int32_t*>(g_records + i * 0x50 + 0xc) = (i == 9) ? 0x20 : 7;
      g_texVtbl[23] = reinterpret_cast<void*>(&FakeTex23);
      g_texVtbl[18] = reinterpret_cast<void*>(&FakeTex18);
      *reinterpret_cast<int32_t*>(g_desc + 0x20) = 28;
      // The hook's globals, pointing at the loaded image and the fakes.
      shadowtex::g_ng = ng;
      shadowtex::g_submit = reinterpret_cast<SubmitFn>(ng + a.submit);
      shadowtex::g_getDesc = &FakeGetDesc;
      shadowtex::g_compat = &FakeCompat;
      shadowtex::g_getSrv = &FakeGetSrv;
      shadowtex::g_texVtblPtr = g_texVtbl;
      shadowtex::g_innerFile = g_innerVtbl;
      shadowtex::g_innerArray = g_innerVtbl;
      shadowtex::g_innerDummy = g_innerVtbl;
      auto original = reinterpret_cast<Slot5Fn>(ng + a.slot5);

      const int64_t handles[12] = {0, 1, -1, 2, 3, 4, 5, 6, 7, -1, 9, 10};
      struct Variant {
        int count, props8, transp, base;
        bool v15, v18;
      } variants[] = {{12, 0, 0, 0, true, false}, {12, 0, 1, 2, false, true}, {12, 1, 0, 1, false, false},
                      {12, 0, 0, 0, false, false}, {0, 1, 1, 0, true, true},  {7, 2, 1, 3, true, true},
                      {12, 0, 1, 4, true, false}};
      auto* sc = new Scene;
      bool same = true, skipOk = true, noMaskOk = true;
      int skippedTotal = 0, replayed = 0, nullTex = 0;
      for (const Variant& v : variants) {
        for (bool& f : g_validFlag) f = false;
        g_validFlag[0xf] = v.v15;
        g_validFlag[0x12] = v.v18;
        Build(*sc, v.count, handles, v.props8, v.transp, v.base);
        g_trace.clear();
        const uint64_t r1 = original(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), reinterpret_cast<void*>(0xa4));
        const uint32_t cb1 = *reinterpret_cast<uint32_t*>(sc->mat + 0x18c);
        const std::vector<Call> ref = g_trace;
        // Every parameter read: identical calls, result and CB field.
        MaskEntry all;
        all.state = 1;
        all.recCount = 16;
        all.read[0] = ~0ull;
        Counters cnt;
        Build(*sc, v.count, handles, v.props8, v.transp, v.base);
        g_trace.clear();
        const uint64_t r2 = Draw(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), g_shader, all, cnt);
        same &= r1 == r2 && cb1 == *reinterpret_cast<uint32_t*>(sc->mat + 0x18c) && cb1 == 0xabcd && g_trace == ref;
        // No mask (pending / keep): the copy with every set kept, counted as keptNoMask.
        {
          static const MaskEntry keepAll;
          Counters cnt0;
          Build(*sc, v.count, handles, v.props8, v.transp, v.base);
          g_trace.clear();
          const uint64_t r0 = Draw(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), g_shader, keepAll, cnt0, true);
          uint64_t sets = 0;
          for (const Call& c : ref) sets += c.kind == 2;
          noMaskOk &= r0 == r1 && g_trace == ref && cnt0.keptNoMask == sets && cnt0.kept == 0 && cnt0.skipped == 0;
        }
        // Parameters 1, 3, 4, 6, 9 not read: their sets become the streaming
        // request, plus the slot-26 replay (without SetResource) where a
        // mip-set swap is due (texture 4 with aux -1) or the inner class is
        // unknown (texture 6).
        MaskEntry part = all;
        part.read[0] = ~((1ull << 1) | (1ull << 3) | (1ull << 4) | (1ull << 6) | (1ull << 9));
        std::vector<Call> expect;
        for (const Call& c : ref) {
          const int64_t h = static_cast<int64_t>(c.a ^ U(g_shader));
          if (c.kind != 2 || !Skippable(part, h)) {
            expect.push_back(c);
            continue;
          }
          if (!c.b) continue;  // NULL texture: slot 26 does nothing
          expect.push_back({4, c.b, c.d, 0, 0});
          const int t = static_cast<int>((reinterpret_cast<uint8_t*>(c.b) - &sc->tex[0][0]) / 0x700);
          const bool replay = t == 6 || (t == 4 && c.c == ~0ull);
          if (!replay) continue;
          const uint32_t type = h == 9 ? 0x20 : 7;
          expect.push_back({6, c.b, 0, 0, 0});
          expect.push_back({7, type, 28, 0, 0});
          expect.push_back({5, c.b, 0, 0, 0});
          if (t != 6)
            expect.push_back({8, c.b, c.c, c.d, 0});
          else if (type == 0x20)
            expect.push_back({8, c.b, c.c, 0, 0});
        }
        Build(*sc, v.count, handles, v.props8, v.transp, v.base);
        g_trace.clear();
        Counters cnt2;
        const uint64_t r3 = Draw(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), g_shader, part, cnt2);
        skipOk &= r3 == r1 && g_trace == expect;
        skippedTotal += static_cast<int>(cnt2.skipped + cnt2.skippedReplayed + cnt2.nullTex);
        replayed += static_cast<int>(cnt2.skippedReplayed);
        nullTex += static_cast<int>(cnt2.nullTex);
      }
      // Shadow batching's leaders without the [item+0xd4] swap (shadow_batch.h
      // g_psoDirect): DrawPso makes exactly the calls slot 5 makes with
      // [item+0xd4] == the group base, for every routing of slot 5, and leaves
      // [item+0xd4] alone.
      {
        void* fakeSlot = reinterpret_cast<void*>(original);
        void** const slot0 = shadowtex::g_slot;
        const Slot5Fn orig0 = shadowtex::g_orig;
        const int state0 = shadowtex::g_state.load();
        const bool on0 = shadowtex::g_on.load();
        void* const shVt0 = shadowtex::g_shaderVtblPtr;
        MaskCache* const cache0 = shadowtex::g_cache;
        const shadowcount::Fn next0 = shadowcount::g_modelNext.load();
        shadowtex::g_slot = &fakeSlot;
        shadowtex::g_orig = original;
        shadowtex::g_state = 1;
        shadowtex::g_shaderVtblPtr = g_shaderVtbl;
        shadowtex::g_cache = new MaskCache;
        MaskEntry part;
        part.state = 1;
        part.recCount = 16;
        part.read[0] = ~((1ull << 1) | (1ull << 3) | (1ull << 4) | (1ull << 6) | (1ull << 9));
        part.effect = *reinterpret_cast<void**>(g_shader + 0x50);
        part.recBegin = *reinterpret_cast<void**>(g_shader + 0xc8);
        part.recEnd = *reinterpret_cast<void**>(g_shader + 0xd0);
        part.techBegin = *reinterpret_cast<void**>(g_shader + 0xb0);
        part.techA = 7;
        part.techB = 8;
        shadowtex::g_cache->Insert(g_shader, part);
        bool modes = Slot5Mode() == kPsoCopy;
        fakeSlot = reinterpret_cast<void*>(&Hook);
        modes &= Slot5Mode() == kPsoHook;
        fakeSlot = reinterpret_cast<void*>(&shadowcount::HookModel);
        shadowcount::g_modelNext = nullptr;
        modes &= Slot5Mode() == kPsoCopy;
        shadowcount::g_modelNext = &Hook;
        modes &= Slot5Mode() == kPsoHook;
        fakeSlot = reinterpret_cast<void*>(&FakeSubmit);
        modes &= Slot5Mode() == kPsoNone;
        shadowtex::g_state = 0;
        fakeSlot = reinterpret_cast<void*>(&Hook);
        modes &= Slot5Mode() == kPsoNone;
        shadowtex::g_state = 1;
        Check(modes, "shadow tex: Slot5Mode follows what slot 5 holds (DCS's, the hook, the counter's chain, foreign)");
        bool psoOk = true;
        constexpr uint32_t kBase = 0x5150;
        for (const Variant& v : variants) {
          for (bool& fl : g_validFlag) fl = false;
          g_validFlag[0xf] = v.v15;
          g_validFlag[0x12] = v.v18;
          // DCS's slot 5 with the base in [item+0xd4] (the old swap).
          Build(*sc, v.count, handles, v.props8, v.transp, v.base);
          *reinterpret_cast<uint32_t*>(sc->item + 0xd4) = kBase;
          g_trace.clear();
          const uint64_t r1 = original(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), reinterpret_cast<void*>(0xa4));
          const std::vector<Call> ref = g_trace;
          auto same = [&](uint64_t r, const std::vector<Call>& want, uint64_t rw) {
            return r == rw && g_trace == want && *reinterpret_cast<uint32_t*>(sc->mat + 0x18c) == kBase &&
                   *reinterpret_cast<uint32_t*>(sc->item + 0xd4) == 0xabcd;
          };
          // Slot 5 is DCS's (copy mode), or the hook with the skip off.
          shadowtex::g_on = false;
          for (int mode : {kPsoCopy, kPsoHook}) {
            Build(*sc, v.count, handles, v.props8, v.transp, v.base);
            g_trace.clear();
            const uint64_t r = DrawPso(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), kBase, mode);
            psoOk &= same(r, ref, r1);
          }
          // The hook with the skip on: what the hook makes with the base in [item+0xd4].
          shadowtex::g_on = true;
          Build(*sc, v.count, handles, v.props8, v.transp, v.base);
          *reinterpret_cast<uint32_t*>(sc->item + 0xd4) = kBase;
          g_trace.clear();
          const uint64_t r4 = Hook(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), nullptr);
          const std::vector<Call> ref4 = g_trace;
          Build(*sc, v.count, handles, v.props8, v.transp, v.base);
          g_trace.clear();
          const uint64_t r5 = DrawPso(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), kBase, kPsoHook);
          psoOk &= same(r5, ref4, r4);
        }
        delete shadowtex::g_cache;
        shadowtex::g_cache = cache0;
        shadowtex::g_slot = slot0;
        shadowtex::g_orig = orig0;
        shadowtex::g_state = state0;
        shadowtex::g_on = on0;
        shadowtex::g_shaderVtblPtr = shVt0;
        shadowcount::g_modelNext = next0;
        Check(psoOk, "shadow tex: DrawPso = slot 5 with [item+0xd4] == the group base, [item+0xd4] untouched (copy, "
                     "hook with the skip off and on, 7 variants)");
      }
      delete sc;
      WriteCode(ng + a.submit, savedSubmit, sizeof(savedSubmit));
      WriteCode(ng + a.globals, &savedGlobals, sizeof(savedGlobals));
      WriteCode(ng + a.iatValid, &savedValid, sizeof(savedValid));
      WriteCode(ng + a.iatGetTexture, &savedGetTexture, sizeof(savedGetTexture));
      Check(same, "shadow tex: C copy of slot 5 makes exactly the original's calls (7 variants)");
      Check(noMaskOk, "shadow tex: casters without a mask run the copy with every set kept and counted");
      Check(skipOk && skippedTotal > 0 && replayed > 0,
            "shadow tex: skipped sets keep the streaming request; swaps and unknown textures replay slot 26 "
            "without SetResource");
      printf("     %d texture sets skipped across the variants, %d replayed, %d without texture\n", skippedTotal,
             replayed, nullTex);
    }
  }

  // Shadow instancing stage 1 (shadow_inst.h): FX11 parser, compile pipeline,
  // source edits, runtime path, install/unload. Five groups (the longest of the suite): sections 1-2, 3 (the model
  // sources' compiles, then a hardware device that only creates the resulting shaders), the disk cache and its prewarm
  // (no device), 4-7 (hardware devices).
  if (QvGroup("sitest 1")) sitest::Run(1);
  if (QvSourcesGroup("sitest model")) {
    sitest::Run(4);
  }
  if (QvGroup("sitest cache")) sitest::Run(3);
  if (QvGroup("sitest prewarm")) sitest::Run(5);
  if (QvGpuGroup("sitest 2")) sitest::Run(2);
  // Shadow texture skip masks from shadow_inst's (a) compiles.
  if (QvGroup("sttest")) sttest::Run();
  // G-buffer instancing stage 1 (R13): model_vs variants, checks 1-4, gate.
  if (QvSourcesGroup("gbtest sources")) {
    gbtest::Run(2);
  }
  if (QvGpuGroup("gbtest")) gbtest::Run(1);
  if (QvGroup("sbtest")) sbtest::Run();
  if (QvTimingGroup("sptest")) sptest::Run();
  if (QvGroup("gbbtest")) gbbtest::Run();
  // Deferred-context recording infrastructure (R15 A1): bit-exact cascade, state restore, pool.
  if (QvGpuGroup("drtest")) {
    drtest::Run();
    drtest::RunEmulated();  // [Model] RecordersEmulatedLists: the CB ring on WARP's emulated command lists
    drtest::RunSharedBuffers(false);  // and its small buffers, one stock for both recorders: WARP, then the card
    drtest::RunSharedBuffers(true);
  }
  // Shadow recorder (R17 S1-S3): mesh fields, tables, reflection, probe checks, jobs, device record vs stock.
  if (QvGpuGroup("srtest")) srtest::Run();
  // G-buffer recorder S0 counters (R18): segments, gates, item walk, guard masks, setup probe and Execute(TRUE).
  if (QvGpuGroup("grctest")) grctest::Run();
  // G-buffer recorder (R18 S1-S3): texture table, keys, jobs, restores, device segments vs stock.
  if (QvGroup("grtex")) grtest::RunTexUpkeep();  // both recorders' texture table upkeep (no device)
  if (QvGpuGroup("grtest")) {
    grtest::Run();
    gbcktest::Run();  // cockpit and execution identity (R24)
  }
  // Robustness round (2026-10-11): payload stop ordering, UTF-8 log lines, recorder start race, ...
  if (QvGroup("rbtest")) rbtest::Run();
  if (QvTimingGroup("lstest")) lstest::Run();
  if (QvGroup("r133test")) r133test::Run();  // R133: the recorder's motion vectors (exec-time freshness on WARP, the verify's bracket, dump)
  if (QvGroup("r59map")) r59map::Run();
  if (QvGroup("r144test")) r144test::Run();  // R144: never in one program with "allocator slabs" (part_base.cpp), which reads the global allocate counters
}

}  // namespace

int main(int argc, char** argv) {
  qvmain::Part p;
  p.Costs(kCosts);
  p.switches = &Switches;
  p.groups = &Groups;
  return qvmain::Run(argc, argv, p);
}
