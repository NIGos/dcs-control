// Billboard VB spread (vb_spread.h, "Faster distant trees"): the draw identification against the c_f1 capture's IA
// states, the stride key, the copy plan and its byte layout, the 1 KB block arithmetic of K1P, the timing sums, the
// summary line's words (the A/B parser reads them), the status line. On WARP: the whole path through early_shaders.h's per-pass arm of
// DCS's table (a GBufferPass stand-in): the rendered image with the spread equals DCS's binding bit for bit (and a
// wrong layout does not, the negative control), DCS's slot-0 binding is back after the draw, the read-back check says
// OK, a non-immutable source is copied again each frame, the GPU timing ring reads frames back, the cache drops.
// QV_VBSP_ONLY=1 runs only these tests.
#pragma once

namespace vbsptest {
using namespace vbsp;

void IdentifyTests() {
  DrawIa bb;
  bb.ib = true, bb.ibFmt = DXGI_FORMAT_R32_UINT, bb.ibOff = 0, bb.ibBytes = 72;
  bb.vb = true, bb.vbStride = 72, bb.vbOff = 0, bb.vbBytes = 720;
  bb.topo = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
  Check(Identify(bb) == kMatch, "vbsp: the billboard IA state (IB R32 72 B, VB 720 B stride 72, offsets 0) matches");
  auto with = [&](auto f) {
    DrawIa d = bb;
    f(d);
    return d;
  };
  Check(Identify(with([](DrawIa& d) { d.ib = false; })) == kNoIb, "vbsp: no index buffer: no match");
  Check(Identify(with([](DrawIa& d) { d.ibFmt = DXGI_FORMAT_R16_UINT; })) == kIbFormat, "vbsp: R16 indices: no match");
  Check(Identify(with([](DrawIa& d) { d.ibBytes = 14712; })) == kIbSize,
        "vbsp: a near tree's IB (c_f1: 14712 B with the same 720 B VB): no match");
  Check(Identify(with([](DrawIa& d) { d.ibOff = 4; })) == kIbOffset, "vbsp: an IB offset: no match");
  Check(Identify(with([](DrawIa& d) { d.vb = false; })) == kNoVb, "vbsp: no VB: no match");
  Check(Identify(with([](DrawIa& d) { d.vbStride = 60; })) == kVbStride && NearMiss(with([](DrawIa& d) { d.vbStride = 60; })),
        "vbsp: the 60-byte meshes of c_f1 (classes 205-209): no match, counted as near miss");
  Check(Identify(with([](DrawIa& d) { d.vbBytes = 576; })) == kVbSize && !NearMiss(with([](DrawIa& d) { d.vbBytes = 576; })),
        "vbsp: c_f1's 8-vertex mesh (VB 576 B, stride 72, IB 72 B): no match");
  Check(Identify(with([](DrawIa& d) { d.vbStride = 20, d.vbBytes = 15360; })) == kVbStride,
        "vbsp: c_f1's stride-20 VB of 15360 B with a 72 B IB: no match");
  Check(Identify(with([](DrawIa& d) { d.vbOff = 72; })) == kVbOffset, "vbsp: a VB offset: no match");
  Check(Identify(with([](DrawIa& d) { d.topo = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP; })) == kTopology,
        "vbsp: a strip: no match");
  Check(strcmp(MatchName(kVbSize), "vertex buffer size") == 0, "vbsp: match names");
  // The IA prefilter (final audit A2): it rejects only states Identify refuses, and with nothing noted it rejects none.
  {
    const Rt saved = g_rt;
    ID3D11Buffer* const fake = reinterpret_cast<ID3D11Buffer*>(uintptr_t(0x1000));  // compared, never dereferenced
    const UINT s72 = 72, s60 = 60, o0 = 0, o4 = 4;
    auto state = [&](bool ib, DXGI_FORMAT f, UINT io, bool vb, UINT st, UINT vo) {
      g_rt.ibKnown = g_rt.vbKnown = false;
      NoteIb(ib ? fake : nullptr, f, io);
      ID3D11Buffer* const b[1] = {vb ? fake : nullptr};
      const UINT stv[1] = {st}, ov[1] = {vo};
      NoteVb(0, 1, b, stv, ov);
      return PrefilterRejects();
    };
    Check(!state(true, DXGI_FORMAT_R32_UINT, 0, true, 72, 0), "vbsp prefilter: the billboard IA state passes");
    Check(state(true, DXGI_FORMAT_R16_UINT, 0, true, 72, 0) && state(true, DXGI_FORMAT_R32_UINT, 4, true, 72, 0) &&
              state(false, DXGI_FORMAT_R32_UINT, 0, true, 72, 0) && state(true, DXGI_FORMAT_R32_UINT, 0, true, 60, 0) &&
              state(true, DXGI_FORMAT_R32_UINT, 0, true, 72, 4) && state(true, DXGI_FORMAT_R32_UINT, 0, false, 72, 0),
          "vbsp prefilter: R16 / IB offset / no IB / stride 60 / VB offset / no VB are rejected (Identify refuses each)");
    g_rt.ibKnown = g_rt.vbKnown = false;
    Check(!PrefilterRejects(), "vbsp prefilter: nothing noted in the pass: no draw rejected");
    ID3D11Buffer* const b2[2] = {fake, fake};
    const UINT st2[2] = {60, 60}, o2[2] = {0, 0};
    (void)state(true, DXGI_FORMAT_R32_UINT, 0, true, 72, 0);
    NoteVb(1, 2, b2, st2, o2);  // slots 1-2 only: slot 0's note stays
    Check(!PrefilterRejects(), "vbsp prefilter: a set of other slots leaves slot 0's note");
    g_prefilterOff = true;
    (void)s72, (void)s60, (void)o0, (void)o4;
    Check(!state(true, DXGI_FORMAT_R16_UINT, 0, true, 72, 0), "vbsp prefilter: bit 2 (old path) rejects nothing");
    g_prefilterOff = false;
    // The size cache (one-way): a noted buffer whose last read size is not the billboard's is rejected; a billboard
    // size, an unknown pointer, an expired entry, a cleared cache or bit 4 reject nothing.
    {
      ClearSizes();
      ID3D11Buffer* const ibp = reinterpret_cast<ID3D11Buffer*>(uintptr_t(0x20000));
      ID3D11Buffer* const vbp = reinterpret_cast<ID3D11Buffer*>(uintptr_t(0x30040));
      auto bb = [&]() {
        g_rt.ibKnown = g_rt.vbKnown = false;
        NoteIb(ibp, DXGI_FORMAT_R32_UINT, 0);
        ID3D11Buffer* const b[1] = {vbp};
        const UINT stv[1] = {72}, ov[1] = {0};
        NoteVb(0, 1, b, stv, ov);
        return PrefilterRejects();
      };
      const uint64_t savedPass = g_sizePass;
      g_sizePass = 1000;
      Check(!bb(), "vbsp size cache: unknown pointers: the billboard form passes");
      NoteSize(ibp, kIndexBytes, 1000), NoteSize(vbp, kSrcBytes, 1000);
      Check(!bb(), "vbsp size cache: billboard sizes pass");
      NoteSize(vbp, 15360, 1000);
      Check(bb(), "vbsp size cache: a VB last read at 15360 B is rejected");
      NoteSize(vbp, kSrcBytes, 1000), NoteSize(ibp, 96, 1000);
      Check(bb(), "vbsp size cache: an IB last read at 96 B is rejected");
      g_sizePass = 1000 + kSizeTtl;
      Check(!bb(), "vbsp size cache: an entry kSizeTtl passes old has expired (read again)");
      g_sizePass = 1001;
      Check(bb(), "vbsp size cache: still valid a pass later");
      g_sizeCacheOff = true;
      Check(!bb(), "vbsp size cache: bit 4 turns it off");
      g_sizeCacheOff = false;
      ClearSizes();
      Check(!bb(), "vbsp size cache: cleared (mission event): nothing rejected");
      Check(KnownSize(nullptr, 1001) == 0, "vbsp size cache: null is never known");
      // Review 3: with BillboardPrefilterCache=0 R2 is inert: no reason is counted (no per-draw call).
      {
        const bool assoc = g_sizeAssoc;
        g_sizeAssoc = false;
        const uint64_t a0 = c_passNoNote.load() + c_passNoSize.load() + c_passMatch.load();
        Check(!bb(), "vbsp R2 key 0: billboard form passes");
        g_rt.ibKnown = g_rt.vbKnown = false;
        Check(!PrefilterRejects(), "vbsp R2 key 0: no notes: passed on");
        Check(c_passNoNote.load() + c_passNoSize.load() + c_passMatch.load() == a0,
              "vbsp R2 key 0: no pass-on reason counted (PassedOn not called)");
        g_sizeAssoc = assoc;
      }
      // R2 reason counters (measure only, key 1): every passed-on draw counted once, under its reason; rejects none.
      const bool assocWas = g_sizeAssoc;
      g_sizeAssoc = true;  // the 4-way table (sizes below are written and read in it)
      const uint64_t nn0 = c_passNoNote.load(), ns0 = c_passNoSize.load(), nm0 = c_passMatch.load();
      Check(!bb(), "vbsp pass-on reasons: sizes unknown: passed on");
      NoteSize(ibp, kIndexBytes, 1001), NoteSize(vbp, kSrcBytes, 1001);
      Check(!bb(), "vbsp pass-on reasons: billboard sizes: passed on");
      NoteSize(vbp, 15360, 1001);
      Check(bb(), "vbsp pass-on reasons: a rejected draw");
      g_rt.ibKnown = g_rt.vbKnown = false;
      Check(!PrefilterRejects(), "vbsp pass-on reasons: no notes: passed on");
      Check(c_passNoSize.load() - ns0 == 1 && c_passMatch.load() - nm0 == 1 && c_passNoNote.load() - nn0 == 1,
            "vbsp pass-on reasons: one draw each under size not cached, billboard shape and size, no note; none for the reject");
      ClearSizes();
      g_sizeAssoc = assocWas;
      // R2 [D3D] BillboardPrefilterCache=1: the 4-way table. Five pointers of one set: four kept, the fifth evicts the
      // way written longest ago; the same one-way answers (reject a non-billboard size, pass a billboard's or an
      // unknown one), the same expiry; a free or expired way is reused before an eviction.
      {
        ClearSizes();
        g_sizeAssoc = true;
        const void* same[5] = {};
        int n = 0;
        const int set0 = AssocSet(reinterpret_cast<const void*>(uintptr_t(0x7f0000100000)));
        for (uintptr_t v = 0x7f0000100000; n < 5 && v < 0x7f0000100000 + (uintptr_t(1) << 32); v += 64)
          if (AssocSet(reinterpret_cast<const void*>(v)) == set0) same[n++] = reinterpret_cast<const void*>(v);
        Check(n == 5, "vbsp assoc cache: five pointers of one set found");
        for (int i = 0; i < 4; ++i) NoteSize(same[i], 1000u + i, 2000 + i);
        bool four = true;
        for (int i = 0; i < 4; ++i) four = four && KnownSize(same[i], 2010) == 1000u + i;
        Check(four && g_sizes[SizeIndex(same[0])].p == nullptr,
              "vbsp assoc cache: four pointers of one set all kept (the direct-mapped table untouched)");
        NoteSize(same[4], 1004u, 2010);
        Check(KnownSize(same[0], 2011) == 0 && KnownSize(same[4], 2011) == 1004u && KnownSize(same[1], 2011) == 1001u,
              "vbsp assoc cache: a fifth evicts the way written longest ago");
        NoteSize(same[1], 1101u, 2012);
        Check(KnownSize(same[1], 2012) == 1101u, "vbsp assoc cache: a known pointer is rewritten in its own way");
        Check(KnownSize(same[2], 2002 + kSizeTtl) == 0 && KnownSize(same[2], 2002 + kSizeTtl - 1) == 1002u,
              "vbsp assoc cache: entries expire after kSizeTtl passes");
        NoteSize(same[0], 1000u, 2003 + kSizeTtl);  // ways 2 (2002) and 3 (2003) are expired by now: reused first
        Check(KnownSize(same[4], 2003 + kSizeTtl) == 1004u && KnownSize(same[1], 2003 + kSizeTtl) == 1101u &&
                  KnownSize(same[0], 2003 + kSizeTtl) == 1000u,
              "vbsp assoc cache: an expired way is reused before a live one is evicted");
        Check(KnownSize(nullptr, 2003) == 0, "vbsp assoc cache: null is never known");
        g_sizePass = 1001;
        NoteSize(ibp, kIndexBytes, 1001), NoteSize(vbp, 15360, 1001);
        Check(bb(), "vbsp assoc cache: a VB last read at 15360 B is rejected");
        NoteSize(vbp, kSrcBytes, 1001);
        Check(!bb(), "vbsp assoc cache: billboard sizes pass");
        ClearSizes();
        Check(!bb() && KnownSize(same[4], 2011) == 0, "vbsp assoc cache: cleared: nothing known, nothing rejected");
        g_sizeAssoc = false;
      }
      ClearSizes();
      g_sizePass = savedPass;
    }
    g_rt = saved;
  }
  // REVIEW_R7 #4 / R8 #1: every pass spreads IMMUTABLE VBs only
  Check(FlatSpreadAllowed(kPairFlat, D3D11_USAGE_IMMUTABLE) && !FlatSpreadAllowed(kPairFlat, D3D11_USAGE_DEFAULT) &&
            !FlatSpreadAllowed(kPairFlat, D3D11_USAGE_DYNAMIC) && !FlatSpreadAllowed(kPairGBuffer, D3D11_USAGE_DEFAULT) &&
            !FlatSpreadAllowed(kPairCascade, D3D11_USAGE_DYNAMIC) && FlatSpreadAllowed(kPairGBuffer, D3D11_USAGE_IMMUTABLE),
        "vbsp: FlatSpreadAllowed: IMMUTABLE only in every pass");
}

void KeyAndLayoutTests() {
  Check(StrideFromKey(0) == 0 && StrideFromKey(256) == 256 && StrideFromKey(1024) == 1024 && StrideFromKey(72) == 72 &&
            StrideFromKey(4096) == 4096,
        "vbsp: stride keys 0 / 72 / 256 / 1024 / 4096 accepted");
  Check(StrideFromKey(70) < 0 && StrideFromKey(258) < 0 && StrideFromKey(4100) < 0 && StrideFromKey(-256) < 0 &&
            StrideFromKey(1) < 0,
        "vbsp: stride keys below 72, not a multiple of 4 or above 4096 refused");
  Check(CopyBytes(720, 256) == 2560 && CopyBytes(720, 1024) == 10240 && CopyBytes(720, 72) == 720,
        "vbsp: copy sizes (10 vertices x stride)");
  const std::vector<Box> p = CopyPlan(720, 256);
  bool plan = p.size() == 10;
  for (size_t k = 0; plan && k < p.size(); ++k)
    plan = p[k].src0 == k * 72 && p[k].src1 == k * 72 + 72 && p[k].dst == k * 256;
  Check(plan, "vbsp: copy plan: 10 boxes of 72 bytes, vertex k to k x 256");
  Check(CopyPlan(720, 64).empty() && CopyPlan(700, 256).empty(), "vbsp: no plan for a stride under 72 or a partial vertex");
  uint8_t src[720];
  for (int i = 0; i < 720; ++i) src[i] = static_cast<uint8_t>(i * 7 + 3);
  std::vector<uint8_t> dst = SpreadOnCpu(src, 720, 256);
  UINT bad = 0;
  Check(dst.size() == 2560 && LayoutEqual(src, 720, dst.data(), 2560, 256, &bad), "vbsp: the spread layout passes the check");
  Check(dst[72] == 0 && dst[255] == 0 && dst[256] == src[72], "vbsp: the gaps are zero, vertex 1 starts at 256");
  dst[3 * 256 + 5] ^= 1;
  Check(!LayoutEqual(src, 720, dst.data(), 2560, 256, &bad) && bad == 3 * 72 + 5, "vbsp: one flipped byte fails the check (its source offset)");
  Check(!LayoutEqual(src, 720, dst.data(), 2000, 256, &bad) && bad == ~0u, "vbsp: a copy too small fails the check");
  // K1P's arithmetic: 720 contiguous bytes sit in one 1 KB block at half the addresses; spread at 256 they span three
  // blocks wherever the driver puts them.
  int oneBlock = 0, minSpread = 99;
  for (uint64_t a = 0; a < 4096; a += 16) {
    if (Blocks1K(a, 720) == 1) ++oneBlock;
    minSpread = (std::min)(minSpread, Blocks1K(a, SpanBytes(10, 256)));
  }
  Check(oneBlock == 80, "vbsp: at 80 of 256 16-byte addresses the stock 720 bytes lie inside one 1 KB block (start mod 1024 <= 304)");
  Check(Blocks1K(0, 720) == 1 && Blocks1K(512, 720) == 2 && SpanBytes(10, 256) == 2376 && minSpread >= 3,
        "vbsp: stride 256 spans at least three 1 KB blocks at every 16-byte address (K1P bit 9)");
}

void SumAndLineTests() {
  const uint64_t ts[6] = {1000, 3000, 1500, 1700, 5000, 4000};
  const uint16_t pairs[3][2] = {{0, 1}, {2, 3}, {4, 5}};
  const uint8_t kinds[3] = {kPairGBuffer, kPairDraw, kPairCascade};
  int bad = 0;
  const FrameGpu f = SumPairs(ts, pairs, kinds, 3, 1000000, &bad);  // 1 MHz: 1 tick = 1 us
  Check(fabs(f.ms[kPairGBuffer] - 2.0) < 1e-9 && fabs(f.ms[kPairDraw] - 0.2) < 1e-9 && f.n[kPairCascade] == 0 && bad == 1,
        "vbsp: timestamp pairs summed per kind; an end before its begin is skipped");
  Window w;
  w.sec = 10, w.stride = 256, w.passes = 1, w.timing = 3, w.frames = 800, w.drawsSeen = 54400, w.drawsSpread = 54400;
  w.gpuFrames = 790, w.gbMs = 790 * 6.25, w.gbN = 790 * 8, w.drawMs = 790 * 1.5, w.drawN = 790 * 68;
  w.sources = 15, w.verifyOk = 15;
  const std::string l = SummaryLine(w);
  Check(l.rfind("vb spread: 10.0 s block=0 stride=256 passes=0x1 timing=3 | frames=800 | draws seen=54400 (68.0/f) spread=54400", 0) == 0,
        "vbsp: summary line head (the parser's words)");
  Check(l.find("gbuffer_ms=6.2500 (8.00 passes/f)") != std::string::npos && l.find("billboard_ms=1.5000 (68.0 draws/f)") != std::string::npos &&
            l.find("verify ok=15 fail=0 pending=0") != std::string::npos && l.find("source VBs=15") != std::string::npos,
        "vbsp: summary line: GPU ms per frame, verify, sources");
  w.indirect = 192800, w.rpFull = 9600, w.rpRearms = 70000;
  Check(SummaryLine(w).find("arms lost=0 | indirect=192800 (241.0/f) rearm points full=9600 partial=0 rearms=70000 held=0") != std::string::npos,
        "vbsp: summary line tail: indirect draws per frame and the re-arm points");
  w.partial = true;
  Check(SummaryLine(w).find("10.0 s (partial: setting changed) block=0 stride=256") != std::string::npos, "vbsp: a partial window is marked");
  Check(SummaryLine(w).find(" | flat ") == std::string::npos, "vbsp: no flat shadow tail in a window without bit 2");
  // the pass selection (spread mask, timing-only mask) and the flat shadow tail
  PassSel a = SelectPass(true, false, false, 1, 0, 0, 256);
  Check(a.kind == kPairGBuffer && a.stride == 256, "vbsp: G-buffer pass with bit 0: spread at 256");
  a = SelectPass(false, true, false, 1, 0, 1, 256);
  Check(a.kind < 0, "vbsp: a cascade pass without bit 1: not selected");
  a = SelectPass(false, true, false, 1, 2, 1, 256);
  Check(a.kind == kPairCascade && a.stride == 0, "vbsp: a cascade pass in the timing-only mask: timed, not spread");
  a = SelectPass(false, true, false, 1, 2, 0, 256);
  Check(a.kind < 0, "vbsp: the timing-only mask needs a timing bit");
  a = SelectPass(true, false, false, 0, 1, 1, 256);
  Check(a.kind == kPairGBuffer && a.stride == 0, "vbsp: G-buffer timed only (spread mask 0): stock binding");
  Check(IsFlatShadowLabel("SimplePassData:SimpleFlatShadowPass") && !IsFlatShadowLabel("GBufferPassData") && !IsFlatShadowLabel(nullptr),
        "vbsp: the flat shadow pass by its label");
  a = SelectPass(false, false, true, 5, 0, 0, 256);
  Check(a.kind == kPairFlat && a.stride == 256, "vbsp: flat shadow pass with bit 2: spread");
  a = SelectPass(false, false, true, 1, 0, 1, 256);
  Check(a.kind < 0, "vbsp: flat shadow pass without bit 2: not selected (the default mask 1)");
  a = SelectPass(false, false, true, 1, 4, 1, 256);
  Check(a.kind == kPairFlat && a.stride == 0, "vbsp: flat shadow pass timed only: stock binding");
  a = SelectPass(false, false, true, 5, 0, 0, 0);
  Check(a.kind < 0 || a.stride == 0, "vbsp: flat shadow pass at stride 0: never spread");
  a = SelectPass(false, false, true, 0xFFu, 0, 0, 256);
  Check(a.kind == kPairFlat && a.stride == 256 && SelectPass(false, false, false, 0xFFu, 0, 0, 256).kind < 0,
        "vbsp: bits above 2 select nothing more");
  Window fw;
  fw.frames = 100, fw.gpuFrames = 100, fw.timePasses = 4, fw.flatPasses = 100, fw.flatSeen = 2600, fw.flatSpread = 2600;
  fw.flatIndirect = 9800, fw.flatMs = 105.0, fw.flatN = 100, fw.flatDrawMs = 40.0, fw.flatDrawN = 2600;
  Check(SummaryLine(fw).find(" | flat time-passes=0x4 passes=100 (1.00/f) draws seen=2600 (26.0/f) spread=2600 stock=0 "
                             "indirect=9800 (98.0/f) flat_ms=1.0500 (1.00 passes/f) flat_billboard_ms=0.4000 (26.0 draws/f)") !=
            std::string::npos,
        "vbsp: the flat shadow tail (a window that times the flat pass)");
  fw.timePasses = 0, fw.passes = 5;
  Check(SummaryLine(fw).find(" | flat time-passes=0x0 passes=100") != std::string::npos,
        "vbsp: the flat shadow tail (a window that spreads in the flat pass)");
}

// --- WARP: the whole path through the table arm ------------------------------------------------------------------
struct FakePass {
  void* vt;
  uint64_t len;
  char name[32];
};
char g_vt[2];

const char kVs[] = R"(
struct VI { float3 p : TEXCOORD0; float3 n : TEXCOORD1; int f : TEXCOORD2; float2 uv : TEXCOORD3; float4 pv : TEXCOORD4;
            float t : TEXCOORD5; float3 tg : TEXCOORD6; int id : TEXCOORD7; uint iid : SV_InstanceID; };
struct VO { float4 pos : SV_Position; nointerpolation uint4 h : H; };
VO main(VI i) {
  VO o;
  o.pos = float4(i.p.xy * 0.9 - 0.05 * i.iid, 0.5, 1);
  o.h = uint4(asuint(i.n.x) ^ (asuint(i.pv.x) * 3u) ^ (asuint(i.tg.x) * 5u) ^ (asuint(i.p.z) * 7u),
              asuint(i.n.y) ^ (asuint(i.pv.y) * 3u) ^ (asuint(i.tg.y) * 5u) ^ (asuint(i.f) * 7u),
              asuint(i.n.z) ^ (asuint(i.pv.z) * 3u) ^ (asuint(i.tg.z) * 5u) ^ (asuint(i.id) * 7u),
              asuint(i.uv.x) ^ (asuint(i.uv.y) * 3u) ^ (asuint(i.pv.w) * 5u) ^ (asuint(i.t) * 7u) ^ i.iid);
  return o;
})";
const char kPs[] = R"(
struct VO { float4 pos : SV_Position; nointerpolation uint4 h : H; };
uint4 main(VO i) : SV_Target { return i.h; })";

struct Rig {
  estest::Warp w;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer *vb = nullptr, *vbDyn = nullptr, *ib = nullptr, *args = nullptr;
  ID3D11Texture2D *rt = nullptr, *st = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  uint8_t data[720] = {};
  bool Make() {
    if (!w.Make() || !chainfast::LoadCompiler()) return false;
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (FAILED(chainfast::g_compile(kVs, strlen(kVs), "vbsp_vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vsb, nullptr)) || !vsb)
      return false;
    if (FAILED(chainfast::g_compile(kPs, strlen(kPs), "vbsp_ps", nullptr, nullptr, "main", "ps_5_0", 0, 0, &psb, nullptr)) || !psb) {
      vsb->Release();
      return false;
    }
    w.d->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    w.d->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    // DCS's billboard layout (bench.cpp, from the speedtree5.1 VS signature): 8 elements packed in [0, 72)
    const D3D11_INPUT_ELEMENT_DESC ied[8] = {
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32_SINT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 3, DXGI_FORMAT_R32G32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 4, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 5, DXGI_FORMAT_R32_FLOAT, 0, 52, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 6, DXGI_FORMAT_R32G32B32_FLOAT, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 7, DXGI_FORMAT_R32_SINT, 0, 68, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    w.d->CreateInputLayout(ied, 8, vsb->GetBufferPointer(), vsb->GetBufferSize(), &il);
    vsb->Release();
    psb->Release();
    // 10 vertices: positions of a card (0-5) and a top quad (6-9); every other byte pseudo-random (no NaN / denormal
    // exponents: only asuint reads them)
    const float pos[10][2] = {{-0.8f, -0.8f}, {-0.8f, 0.8f}, {0.f, 0.8f}, {0.f, -0.8f}, {0.8f, 0.8f},
                              {0.8f, -0.8f}, {-0.4f, -0.4f}, {-0.4f, 0.4f}, {0.4f, 0.4f}, {0.4f, -0.4f}};
    uint32_t x = 0x9e3779b9u;
    for (int v = 0; v < 10; ++v) {
      uint32_t* u = reinterpret_cast<uint32_t*>(data + v * 72);
      for (int k = 0; k < 18; ++k) {
        x ^= x << 13, x ^= x >> 17, x ^= x << 5;
        u[k] = (x & 0x3fffffffu) | 0x00800000u;
      }
      memcpy(data + v * 72, pos[v], 8);
    }
    D3D11_BUFFER_DESC bd{720, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA sd{data, 0, 0};
    w.d->CreateBuffer(&bd, &sd, &vb);
    bd.Usage = D3D11_USAGE_DEFAULT;
    w.d->CreateBuffer(&bd, &sd, &vbDyn);
    static const uint32_t idx[18] = {0, 1, 2, 0, 2, 3, 3, 2, 4, 3, 4, 5, 6, 7, 8, 8, 9, 6};
    bd = {72, D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    sd.pSysMem = idx;
    w.d->CreateBuffer(&bd, &sd, &ib);
    static const uint32_t a[5] = {18, 2, 0, 0, 0};
    bd = {20, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
    sd.pSysMem = a;
    w.d->CreateBuffer(&bd, &sd, &args);
    D3D11_TEXTURE2D_DESC td{64, 64, 1, 1, DXGI_FORMAT_R32G32B32A32_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
    w.d->CreateTexture2D(&td, nullptr, &rt);
    td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    w.d->CreateTexture2D(&td, nullptr, &st);
    if (rt) w.d->CreateRenderTargetView(rt, nullptr, &rtv);
    D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
    w.d->CreateRasterizerState(&rd, &rs);
    return vs && ps && il && vb && vbDyn && ib && args && rt && st && rtv && rs;
  }
  // DCS's state for the draw: its VB (stride 72, offset 0) in slot 0.
  void Bind(ID3D11Buffer* v) {
    ID3D11DeviceContext* c = w.c;
    const float clear[4] = {};
    c->ClearRenderTargetView(rtv, clear);
    c->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp{0, 0, 64, 64, 0, 1};
    c->RSSetViewports(1, &vp);
    c->RSSetState(rs);
    c->IASetInputLayout(il);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const UINT s = 72, o = 0;
    c->IASetVertexBuffers(0, 1, &v, &s, &o);
    c->IASetIndexBuffer(ib, DXGI_FORMAT_R32_UINT, 0);
    c->VSSetShader(vs, nullptr, 0);
    c->PSSetShader(ps, nullptr, 0);
  }
  std::vector<uint8_t> Read() {
    w.c->CopyResource(st, rt);
    D3D11_MAPPED_SUBRESOURCE m{};
    std::vector<uint8_t> out;
    if (SUCCEEDED(w.c->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
      for (int y = 0; y < 64; ++y) {
        const uint8_t* r = static_cast<const uint8_t*>(m.pData) + y * m.RowPitch;
        out.insert(out.end(), r, r + 64 * 16);
      }
      w.c->Unmap(st, 0);
    }
    return out;
  }
  ~Rig() {
    for (IUnknown* p : std::initializer_list<IUnknown*>{vs, ps, il, vb, vbDyn, ib, args, rt, st, rtv, rs})
      if (p) p->Release();
  }
};

// One "frame": a GBufferPass stand-in through early_shaders.h's boundary body, one billboard draw inside it.
std::vector<uint8_t> Frame(Rig& r, void* pass, uint64_t frame, ID3D11Buffer* v, bool* bindingBack) {
  ptiming::g_execFrame = frame;
  r.Bind(v);
  eshd::OnBoundaryBody(pass, true, 0);
  r.w.c->DrawIndexedInstancedIndirect(r.args, 0);
  ID3D11Buffer* now = nullptr;
  UINT s = 0, o = 0;
  r.w.c->IAGetVertexBuffers(0, 1, &now, &s, &o);
  if (bindingBack) *bindingBack = now == v && s == 72 && o == 0;
  if (now) now->Release();
  eshd::OnBoundaryBody(pass, false, 0);
  return r.Read();
}

void WarpPathTests() {
  Rig r;
  if (!r.Make()) {
    QvSkip("vbsp: WARP or the compiler not available: draw path tests\n");
    return;
  }
  ID3D11DeviceContext* const savedCtx = eshd::g_ctx;
  ID3D11Device* const savedDev = eshd::g_dev;
  const DWORD savedTop = ptiming::g_topTid.load();
  const uint64_t savedFrame = ptiming::g_execFrame.load();
  eshd::g_ctx = r.w.c, eshd::g_dev = r.w.d;
  for (int k = 0; k < eshd::kDkCount; ++k) eshd::g_slot[k] = DcsQv_ContextSlot(eshd::kDkNames[k]);
  eshd::g_stopping = false, eshd::g_fault = false;
  ptiming::g_topTid = GetCurrentThreadId();
  FakePass gb{&g_vt[0], 11, "GBufferPass"};
  void* pass = &gb;
  eshd::g_passLabel[pass] = "GBufferPassData:GBufferPass";
  eshd::g_passSsao[pass] = false;
  g_disabled = false;
  g_resetReq = false;
  ReleaseAll();
  const uint64_t ok0 = g_verifyOk.load();

  // stock: nothing wanted, nothing armed
  g_stride = 0, g_timing = 0, g_passes = 1;
  bool back = false;
  const std::vector<uint8_t> stock = Frame(r, pass, 100, r.vb, &back);
  Check(!stock.empty() && !eshd::AnyArmed(), "vbsp: stock frame rendered, nothing armed at stride 0");
  size_t lit = 0;
  for (size_t i = 0; i < stock.size(); i += 16) lit += (stock[i] | stock[i + 1] | stock[i + 2] | stock[i + 3]) != 0;
  Check(lit > 64 * 64 / 4, "vbsp: the rig's draw covers the target (the comparison means something)");

  for (int stride : {256, 1024, 72}) {
    g_stride = stride;
    g_window.fetch_add(1);
    g_resetReq = true;
    const uint64_t sp0 = c_drawsSpread.load(), seen0 = c_drawsSeen.load();
    const std::vector<uint8_t> on = Frame(r, pass, 101 + stride, r.vb, &back);
    char what[160];
    snprintf(what, sizeof(what), "vbsp: stride %d: the draw is spread (seen 1, spread 1) and DCS's VB / stride / offset are bound again after it", stride);
    Check(c_drawsSeen.load() == seen0 + 1 && c_drawsSpread.load() == sp0 + 1 && back, what);
    snprintf(what, sizeof(what), "vbsp: stride %d: the image equals DCS's binding's bit for bit", stride);
    Check(on == stock, what);
    Check(!eshd::AnyArmed() && eshd::g_vt[eshd::g_slot[eshd::kDIdxInd]] != eshd::kHooks[eshd::kDIdxInd],
          "vbsp: the pass end takes the arm out of the table");
  }
  // the read-back check of the copies (stride 72's entry is the live one; the reset dropped the others)
  for (int i = 0; i < 50 && g_verifyPending.load(); ++i) {
    r.w.c->Flush();
    Sleep(2);
    FrameStep(r.w.c, r.w.d, 2000 + i);
  }
  Check(g_verifyOk.load() > ok0 && g_verifyFail.load() == 0 && g_verifyPending.load() == 0, "vbsp: read-back check of the copy: OK");

  // negative control: our 256 copy bound at stride 72 (a wrong layout) changes the picture
  {
    g_stride = 256;
    g_resetReq = true;
    Frame(r, pass, 3000, r.vb, &back);
    ID3D11Buffer* ours = nullptr;
    for (Entry& e : g_cache)
      if (e.src == r.vb && e.stride == 256) ours = e.ours;
    if (ours) {
      g_stride = 0;
      r.Bind(ours);
      ptiming::g_execFrame = 3001;
      r.w.c->DrawIndexedInstancedIndirect(r.args, 0);
      Check(r.Read() != stock, "vbsp: negative control: the spread copy read at stride 72 draws a different picture");
    } else {
      Check(false, "vbsp: negative control: the stride-256 copy exists");
    }
  }

  // a non-immutable source (DEFAULT, changed between frames by UpdateSubresource): left on DCS's binding (R8 #1)
  {
    g_stride = 256;
    g_resetReq = true;
    const uint64_t rc0 = c_recopies.load();
    const std::vector<uint8_t> a = Frame(r, pass, 4000, r.vbDyn, &back);
    uint8_t changed[720];
    memcpy(changed, r.data, 720);
    for (int v = 0; v < 10; ++v) changed[v * 72 + 13] ^= 0x5a;  // a byte of TEXCOORD1 in every vertex
    r.w.c->UpdateSubresource(r.vbDyn, 0, nullptr, changed, 0, 0);
    const std::vector<uint8_t> b = Frame(r, pass, 4001, r.vbDyn, &back);
    g_stride = 0;
    const std::vector<uint8_t> bStock = Frame(r, pass, 4002, r.vbDyn, &back);
    Check(a == stock && b == bStock && b != a && c_recopies.load() == rc0,
          "vbsp: a DEFAULT source changed between frames: never spread (DCS's binding), the image follows DCS's bytes");
    r.w.c->UpdateSubresource(r.vbDyn, 0, nullptr, r.data, 0, 0);
  }

  // GPU timing: pass and draw timestamps read back (WARP supports timestamps; skipped if a frame never comes back)
  {
    g_stride = 256, g_timing = 3;
    g_window.fetch_add(1);
    const uint64_t f0 = c_gpuFrames.load(), d0 = c_drawN.load(), g0 = c_gbN.load();
    for (int i = 0; i < 12; ++i) {
      Frame(r, pass, 5000 + i, r.vb, &back);
      r.w.c->Flush();
      Sleep(2);
    }
    for (int i = 0; i < 40 && c_gpuFrames.load() < f0 + 4; ++i) {
      r.w.c->Flush();
      Sleep(2);
      FrameStep(r.w.c, r.w.d, 6000 + i);
    }
    if (c_gpuFrames.load() == f0 && c_gpuDisjoint.load() > 0)
      QvSkip("vbsp: WARP reported every timing frame disjoint\n");
    else
      Check(c_gpuFrames.load() >= f0 + 4 && c_drawN.load() >= d0 + 4 && c_gbN.load() >= g0 + 4 && c_gbNs.load() > 0,
            "vbsp: GPU timing: frames read back with one G-buffer pass and one billboard draw each");
    g_timing = 0;
  }

  // a draw that is not the billboard (stride 60 VB of 720 bytes): left alone, counted as near miss
  {
    g_stride = 256;
    const uint64_t nm0 = c_nearMiss.load(), seen0 = c_drawsSeen.load();
    ptiming::g_execFrame = 7000;
    r.Bind(r.vb);
    const UINT s60 = 60, o = 0;
    r.w.c->IASetVertexBuffers(0, 1, &r.vb, &s60, &o);
    eshd::OnBoundaryBody(pass, true, 0);
    r.w.c->DrawIndexedInstancedIndirect(r.args, 0);
    ID3D11Buffer* now = nullptr;
    UINT s = 0, oo = 0;
    r.w.c->IAGetVertexBuffers(0, 1, &now, &s, &oo);
    eshd::OnBoundaryBody(pass, false, 0);
    Check(c_nearMiss.load() == nm0 + 1 && c_drawsSeen.load() == seen0 && now == r.vb && s == 60,
          "vbsp: a 720-byte VB at stride 60 is not touched (near miss)");
    if (now) now->Release();
  }

  // a pass that is not selected (cascade with passes = 1): not armed
  {
    FakePass casc{&g_vt[0], 18, "CascadeShadowPass0"};
    eshd::g_passLabel[&casc] = "CascadeShadowPassData:CascadeShadowPass0";
    eshd::g_passSsao[&casc] = false;
    g_passes = 1;
    ptiming::g_execFrame = 7100;
    eshd::OnBoundaryBody(&casc, true, 0);
    const bool armed = eshd::AnyArmed();
    eshd::OnBoundaryBody(&casc, false, 0);
    g_passes = 3;
    ptiming::g_execFrame = 7101;
    eshd::OnBoundaryBody(&casc, true, 0);
    const bool armed2 = eshd::g_armed[eshd::kDIdxInd];
    eshd::OnBoundaryBody(&casc, false, 0);
    Check(!armed && armed2, "vbsp: cascade passes armed only with BillboardVbSpreadPasses bit 1");
    eshd::g_passLabel.erase(&casc), eshd::g_passSsao.erase(&casc);
    g_passes = 1;
  }

  // the flat shadow pass (bit 2; SimplePassData:SimpleFlatShadowPass, picked by its label): not armed at the default
  // mask 1; with bit 2 the same draw is spread there, bit for bit DCS's picture, DCS's IA state and every reference
  // count back; counted on the flat counters only; never packed; time-only (TimePasses bit 2) counts and times it on
  // DCS's own binding.
  {
    FakePass flat{&g_vt[0], 20, "SimpleFlatShadowPass"};
    void* fp = &flat;
    eshd::g_passLabel[fp] = "SimplePassData:SimpleFlatShadowPass";
    eshd::g_passSsao[fp] = false;
    auto refs = [](IUnknown* p) {
      p->AddRef();
      return p->Release();
    };
    g_stride = 256, g_timing = 0, g_timePasses = 0, g_passes = 1;
    g_resetReq = true;
    FrameStep(r.w.c, r.w.d, 7150);  // the cache dropped: the reference counts below start from DCS's own
    const ULONG vbRefs0 = refs(r.vb), ibRefs0 = refs(r.ib), ilRefs0 = refs(r.il), argsRefs0 = refs(r.args);
    const uint64_t seen0 = c_drawsSeen.load(), sp0 = c_drawsSpread.load(), fs0 = c_flatSeen.load(),
                   fsp0 = c_flatSpread.load(), fp0 = c_flatPasses.load(), arm0 = c_passesArmed.load(),
                   ind0 = c_flatIndirect.load();
    bool backOff = false;
    const std::vector<uint8_t> off = Frame(r, fp, 7160, r.vb, &backOff);
    Check(off == stock && backOff && c_passesArmed.load() == arm0 && c_flatSeen.load() == fs0 &&
              c_flatPasses.load() == fp0 && c_flatIndirect.load() == ind0,
          "vbsp: flat shadow pass at BillboardVbSpreadPasses=1: not armed, DCS's picture");

    g_passes = 5;
    back = false;
    const std::vector<uint8_t> on = Frame(r, fp, 7170, r.vb, &back);
    ID3D11Buffer* ibNow = nullptr;
    DXGI_FORMAT ibFmt = DXGI_FORMAT_UNKNOWN;
    UINT ibOff = 1;
    r.w.c->IAGetIndexBuffer(&ibNow, &ibFmt, &ibOff);
    ID3D11InputLayout* ilNow = nullptr;
    r.w.c->IAGetInputLayout(&ilNow);
    D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    r.w.c->IAGetPrimitiveTopology(&topo);
    const bool ia = ibNow == r.ib && ibFmt == DXGI_FORMAT_R32_UINT && ibOff == 0 && ilNow == r.il &&
                    topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    if (ibNow) ibNow->Release();
    if (ilNow) ilNow->Release();
    Check(c_flatSeen.load() == fs0 + 1 && c_flatSpread.load() == fsp0 + 1 && c_flatPasses.load() == fp0 + 1 &&
              c_drawsSeen.load() == seen0 && c_drawsSpread.load() == sp0,
          "vbsp: flat shadow pass with bit 2: the billboard draw is spread, on the flat counters only");
    Check(on == stock, "vbsp: flat shadow pass with bit 2: the image equals DCS's binding's bit for bit");
    Check(back && ia, "vbsp: flat shadow pass with bit 2: DCS's VB / stride / offset, index buffer, layout and topology back");
    Check(!eshd::AnyArmed() && eshd::g_vt[eshd::g_slot[eshd::kDIdxInd]] != eshd::kHooks[eshd::kDIdxInd],
          "vbsp: the flat shadow pass end takes the arm out of the table");
    // reference counts: DCS's VB holds one more (the cache's AddRef, until a reset); nothing else moved
    Check(refs(r.vb) == vbRefs0 + 1 && refs(r.ib) == ibRefs0 && refs(r.il) == ilRefs0 && refs(r.args) == argsRefs0,
          "vbsp: flat shadow pass: reference counts after the draw (DCS's VB +1 for the cached copy only)");
    // the copy's read-back check passes for the flat pass's VB too
    for (int i = 0; i < 50 && g_verifyPending.load(); ++i) {
      r.w.c->Flush();
      Sleep(2);
      FrameStep(r.w.c, r.w.d, 7180 + i);
    }
    Check(g_verifyFail.load() == 0 && g_verifyPending.load() == 0, "vbsp: flat shadow pass: read-back check of the copy OK");
    g_resetReq = true;
    FrameStep(r.w.c, r.w.d, 7240);
    Check(refs(r.vb) == vbRefs0 && g_cache.empty(), "vbsp: flat shadow pass: the reset gives DCS's VB its reference back");

    // packing never rides on the flat pass (G-buffer passes only)
    g_packK = 16;
    ptiming::g_execFrame = 7250;
    const bool want = PassBegin(fp, "SimplePassData:SimpleFlatShadowPass", r.w.c, r.w.d);
    Check(want && g_rt.passKind == kPairFlat && g_rt.stride == 256 && g_rt.packK == 0,
          "vbsp: flat shadow pass: spread at the stride, never packed");
    PassEnd(r.w.c, r.w.d);
    g_rt.inPass = g_rt.passOpen = false;
    g_packK = 0;

    // time-only: TimePasses bit 2 with a timing bit, spread mask 1: armed, counted stock, timed, DCS's picture
    g_passes = 1, g_timePasses = 4, g_timing = 1;
    g_window.fetch_add(1);
    const uint64_t fst1 = c_flatStock.load(), fsp1 = c_flatSpread.load(), fn0 = c_flatN.load(), gf0 = c_gpuFrames.load();
    std::vector<uint8_t> timed;
    bool allBack = true, allStock = true;
    for (int i = 0; i < 12; ++i) {
      timed = Frame(r, fp, 7300 + i, r.vb, &back);
      allBack = allBack && back, allStock = allStock && timed == stock;
      r.w.c->Flush();
      Sleep(2);
    }
    for (int i = 0; i < 40 && c_gpuFrames.load() < gf0 + 4; ++i) {
      r.w.c->Flush();
      Sleep(2);
      FrameStep(r.w.c, r.w.d, 7400 + i);
    }
    Check(allStock && c_flatStock.load() == fst1 + 12 && c_flatSpread.load() == fsp1 && allBack,
          "vbsp: flat shadow pass time-only: counted on DCS's own binding, DCS's picture");
    if (c_gpuFrames.load() == gf0 && c_gpuDisjoint.load() > 0)
      QvSkip("vbsp: WARP reported every flat timing frame disjoint\n");
    else
      Check(c_flatN.load() >= fn0 + 4 && c_flatNs.load() > 0, "vbsp: flat shadow pass time-only: its GPU time read back");
    g_timing = 0, g_timePasses = 0, g_passes = 1;
    g_window.fetch_add(1);

    // REVIEW_R7 #4: a non-IMMUTABLE billboard VB that DCS updates between the G-buffer pass and the flat pass of the same
    // frame. The G-buffer pass makes the frame's copy (old bytes); the flat pass must not draw that stale copy: it
    // leaves the VB on DCS's own binding (counted stock), so its image follows DCS's new bytes exactly.
    {
      g_stride = 256, g_passes = 5, g_timing = 0, g_timePasses = 0;
      g_resetReq = true;
      g_window.fetch_add(1);
      const uint64_t sp0 = c_drawsSpread.load(), fsp0 = c_flatSpread.load(), fst0 = c_flatStock.load(),
                     cp0 = c_copies.load(), rc0 = c_recopies.load(), ds0 = c_drawsStock.load();
      bool b1 = false, b2 = false, b3 = false;
      const std::vector<uint8_t> gbOld = Frame(r, pass, 7600, r.vbDyn, &b1);  // G-buffer pass: copy of the old bytes
      uint8_t changed[720];
      memcpy(changed, r.data, 720);
      for (int v = 0; v < 10; ++v) changed[v * 72 + 13] ^= 0x5a;  // a byte of TEXCOORD1 in every vertex
      r.w.c->UpdateSubresource(r.vbDyn, 0, nullptr, changed, 0, 0);  // DCS updates the VB within the frame
      const std::vector<uint8_t> flatNew = Frame(r, fp, 7600, r.vbDyn, &b2);  // the flat pass of the same frame
      // R8 #1: the G-buffer pass leaves a non-IMMUTABLE VB on DCS's binding too (no copy made), counted stock (R9 #3)
      const bool spreadGb = c_drawsSpread.load() == sp0 && c_drawsStock.load() == ds0 + 1 && c_copies.load() == cp0 &&
                            c_recopies.load() == rc0;
      const bool flatStock = c_flatStock.load() == fst0 + 1 && c_flatSpread.load() == fsp0;
      g_stride = 0;
      const std::vector<uint8_t> stockNew = Frame(r, fp, 7601, r.vbDyn, &b3);  // DCS's picture of the new bytes
      Check(spreadGb && flatStock && b1 && b2 && b3,
            "vbsp: DEFAULT VB: left on DCS's binding in the flat pass (flat stock +1) and in the G-buffer pass (no copy, stock +1)");
      Check(flatNew == stockNew && flatNew != gbOld,
            "vbsp: flat pass, DEFAULT VB updated after the G-buffer pass of the same frame: the image follows DCS's new bytes");
      // the IMMUTABLE billboard VB is still spread in the flat pass at the default mask 5
      g_stride = 256;
      const uint64_t fsp1 = c_flatSpread.load();
      bool b4 = false;
      const std::vector<uint8_t> imm = Frame(r, fp, 7602, r.vb, &b4);
      Check(imm == stock && b4 && c_flatSpread.load() == fsp1 + 1,
            "vbsp: flat pass at mask 5, IMMUTABLE VB: spread, DCS's picture");
      r.w.c->UpdateSubresource(r.vbDyn, 0, nullptr, r.data, 0, 0);
      g_resetReq = true;
      FrameStep(r.w.c, r.w.d, 7610);
      g_passes = 1;
    }
    eshd::g_passLabel.erase(fp), eshd::g_passSsao.erase(fp);
  }

  // live aborted run 1: a d3d11 table toggle inside the pass (Flush here; Map / GetData / ExecuteCommandList live) and
  // the first call through a toggled entry put d3d11's normal entries over our indirect hook; the re-arm points (the
  // setters DCS calls before every instancer draw) must put it back so the billboard draw is still seen.
  {
    g_stride = 256, g_timing = 0;
    ptiming::g_execFrame = 7200;
    r.Bind(r.vb);
    eshd::OnBoundaryBody(pass, true, 0);
    void** vt = eshd::g_vt;
    const int slot = eshd::g_slot[eshd::kDIdxInd];
    bool points = true;
    for (int k = 0; k < eshd::kRpCount; ++k) points = points && eshd::g_rpArmed[k] && vt[eshd::g_rpSlot[k]] == eshd::kRpHooks[k];
    r.w.c->Flush();
    r.w.c->Draw(3, 0);  // a call through a toggled entry: d3d11's normal entries back over every toggled slot
    const bool gone = vt[slot] != eshd::kHooks[eshd::kDIdxInd];
    printf("  vbsp: after Flush + a draw the indirect hook is %s (this driver)\n", gone ? "GONE (the live case)" : "still in");
    d3ds::WriteTablePointer(&vt[slot], eshd::g_orig[eshd::kDIdxInd]);  // the live state, whatever this driver did: d3d11's entry in the slot
    const uint64_t seen0 = c_drawsSeen.load(), sp0 = c_drawsSpread.load(), rr0 = eshd::g_rpRearms.load();
    r.w.c->IASetIndexBuffer(r.ib, DXGI_FORMAT_R32_UINT, 0);  // DCS's setter before its instancer draw: a re-arm point
    const bool back = vt[slot] == eshd::kHooks[eshd::kDIdxInd];
    r.w.c->DrawIndexedInstancedIndirect(r.args, 0);
    const bool seen = c_drawsSeen.load() == seen0 + 1 && c_drawsSpread.load() == sp0 + 1;
    eshd::OnBoundaryBody(pass, false, 0);
    bool out = true;
    for (int k = 0; k < eshd::kRpCount; ++k) out = out && !eshd::g_rpArmed[k] && vt[eshd::g_rpSlot[k]] != eshd::kRpHooks[k];
    Check(points, "vbsp: a spread pass arms the four re-arm points (VS / PS SRVs, IA vertex / index buffers)");
    Check(back && seen && eshd::g_rpRearms.load() == rr0 + 1,
          "vbsp: indirect hook lost to a table toggle is put back by the next setter, and the billboard draw is spread");
    Check(out && !eshd::AnyArmed(), "vbsp: the pass end takes the re-arm points and the indirect arm out");
  }

  // the cache drops on request (mission event / stride change) at the next top-level pass
  g_resetReq = true;
  FrameStep(r.w.c, r.w.d, 8000);
  Check(g_cache.empty() && g_sources.load() == 0, "vbsp: the copy cache is dropped at a reset request");
  eshd::NoteMissionEvent();
  Check(g_resetReq.load(), "vbsp: a mission event asks for the reset");
  eshd::TakeCacheReset();

  g_stride = 0, g_timing = 0;
  ReleaseAll();
  g_resetReq = false;
  if (eshd::g_tiny) eshd::g_tiny->Release(), eshd::g_tiny = nullptr;
  eshd::g_passLabel.erase(pass), eshd::g_passSsao.erase(pass);
  eshd::g_ctx = savedCtx, eshd::g_dev = savedDev;
  ptiming::g_topTid = savedTop;
  ptiming::g_execFrame = savedFrame;
}

// The worker's side: keys applied, a refused stride taken as 0, a block change restarting the window.
void ConfigureTests() {
  const uint32_t w0 = g_window.load();
  Configure(256, 1, 1, 5, 11);
  Check(g_stride.load() == 256 && g_passes.load() == 1 && g_timing.load() == 1 && g_window.load() == w0 + 1 && Wanted(),
        "vbsp: Configure applies stride, passes and timing and starts a window");
  Configure(256, 1, 1, 5, 11);
  Check(g_window.load() == w0 + 1, "vbsp: the same keys again: the window goes on");
  Configure(256, 1, 1, 5, 12);
  Check(g_window.load() == w0 + 2 && g_stride.load() == 256, "vbsp: a new block tag: a new window, same stride");
  Configure(250, 1, 1, 5, 12);
  Check(g_stride.load() == 0 && g_window.load() == w0 + 3, "vbsp: stride 250 refused: taken as 0");
  Configure(0, 1, 0, 10, 0);
  Check(g_stride.load() == 0 && g_timing.load() == 0 && !Wanted(), "vbsp: all keys 0: nothing wanted");
  // the flat shadow bit (4) and the time-only mask: applied live, masked to bits 0-2, each a new window
  const uint32_t w1 = g_window.load();
  Configure(256, 5, 0, 10, 0);
  Check(g_passes.load() == 5 && g_stride.load() == 256 && g_window.load() == w1 + 1, "vbsp: passes 5 (G-buffer + flat shadows) applied");
  Configure(256, 0xFF, 1, 10, 0, 0, 0xFF);
  Check(g_passes.load() == 7 && g_timePasses.load() == 7 && g_window.load() == w1 + 2, "vbsp: passes and time-only passes masked to 0x7");
  Configure(256, 1, 0, 10, 0);
  Check(g_passes.load() == 1 && g_timePasses.load() == 0 && g_window.load() == w1 + 3, "vbsp: back to passes 1, no time-only passes");
  Configure(0, 1, 0, 10, 0);
  // the fault latch: Configure applies nothing while it is set, and nothing is wanted
  g_disabled = true;
  Configure(kAppStride, 1, 0, 10, 0);
  Check(g_stride.load() == 0 && !Wanted(), "vbsp: latched off (a fault): the app's stride is not applied");
  g_disabled = false;
  Configure(kAppStride, 1, 0, 10, 0);
  Check(g_stride.load() == kAppStride && Wanted(), "vbsp: the app's stride (256) applied once the latch is clear");
  // (the kill switch: invariants_test.h KillSwitch, the "billboard VB spread" row of parts.inc)
  Configure(0, 1, 0, 10, 0);
}

// The status line the Engine page reads (EngineOptimizations.StatusParts "billboard spread").
void StatusTests() {
  Check(strcmp(StatusText(0, false, 0), "disabled") == 0 && strcmp(StatusText(256, false, 0), "on") == 0,
        "vbsp: status disabled at stride 0, on at 256");
  Check(strncmp(StatusText(256, true, 0), "off (safety:", 12) == 0 && strncmp(StatusText(0, true, 0), "off (safety:", 12) == 0,
        "vbsp: status off (safety: ...) once latched off");
  Check(strncmp(StatusText(256, false, 1), "partial (", 9) == 0, "vbsp: status partial after a read-back FAIL");
}

// R1: without Quad Views (g_quadFrame 0) the spread / packing frame id moves with the pass structure (a HeightMapPass
// or cascade after a view starts a frame); with Quad Views it is ptiming::g_execFrame as before.
void FrameIdTests() {
  struct FakePass {
    uint8_t b[0x40] = {};
    explicit FakePass(const char* name) {
      const uint64_t n = strlen(name);
      memcpy(b + 8, &n, 8);
      memcpy(b + 0x10, name, n);
    }
  };
  FakePass height("HeightMapPass"), gbuf("GBufferPass"), other("SomethingElse");
  const uint64_t savedQuad = g_quadFrame.load(), savedExec = ptiming::g_execFrame.load();
  const mkit::FrameTrack savedTrack = eshd::g_vbTrack;
  eshd::g_vbTrack = mkit::FrameTrack{};
  g_quadFrame = 0;
  ptiming::g_execFrame = 5;  // the execute's argument: constant live
  const uint64_t a = eshd::VbFrame(height.b);
  const uint64_t b = eshd::VbFrame(gbuf.b);
  const uint64_t c = eshd::VbFrame(other.b);
  const uint64_t d = eshd::VbFrame(height.b);  // after a view: a new frame
  const uint64_t e = eshd::VbFrame(gbuf.b);
  const bool noQv = a == 5 && b == 5 && c == 5 && d == 6 && e == 6;
  g_quadFrame = 40;
  ptiming::g_execFrame = 40;
  const bool qv = eshd::VbFrame(height.b) == 40 && eshd::VbFrame(gbuf.b) == 40 && eshd::VbFrame(height.b) == 40;
  g_quadFrame = savedQuad;
  ptiming::g_execFrame = savedExec;
  eshd::g_vbTrack = savedTrack;
  Check(noQv && qv, "vbsp R1: without Quad Views the billboard frame id advances by pass structure; with it unchanged");
}

void Run() {
  FrameIdTests();
  IdentifyTests();
  KeyAndLayoutTests();
  SumAndLineTests();
  StatusTests();
  ConfigureTests();
  WarpPathTests();
}

}  // namespace vbsptest
