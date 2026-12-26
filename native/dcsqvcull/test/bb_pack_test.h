// Billboard packing (bb_pack.h, "Packed distant trees"): the argument rule, the packed IB / VB layout and its read-back
// check, the key, the status line, the stream-output declaration, the instance-id patch (checksum, disassembly,
// refusals; DCS's own speedtree cache blob when this PC has it), the cache scan. On WARP, through early_shaders.h's per-pass arm
// (a GBufferPass stand-in): the VS of the "DCS" draw is identified by output among candidates (a decoy differs in
// one output word), then the packed draw (K = 8 and 16, with a tail: N not a multiple of K, and N = K multiple, N = 0)
// renders BYTE-IDENTICALLY to the stock draw; DCS's VS / IB / VB / arguments are bound again after it; the arguments
// read-back check says OK; a forced wrong identity (the decoy) changes the picture (negative control); a VS no
// candidate reproduces stays unpacked. Release safety: an argument FAIL and an anomaly latch packing off for the
// session (the spread stays), a fault's abort puts DCS's state back, packing needs the spread on, a cache without
// candidates is read again after a mission event. QV_VBSP_ONLY=1 runs these with the VB spread tests.
// k16flat (BillboardPack + 256, FlatTests / FlatScanTests): the key, the flat tail, the flat set read only with the bit,
// a flat-pass VS identified among the flat candidates only, the packed flat draw byte-identical with DCS's state and
// reference counts back, the IMMUTABLE-only rule, a shadow PS reading SV_PrimitiveID refusing the flat set alone.
// DCS's own flat VS / PS: bb_pack_flat_test.h.
#pragma once

namespace bbpktest {
using namespace bbpk;

// The "DCS" billboard VS: SV_VertexID declared at v0 and never read (as in speedtree5.1.fx), SV_InstanceID at v1,
// read twice (the list index and the compare with counts: a tail id collapses the position to w = 0), 8 TEXCOORDs.
// SALT makes the decoy and the "other" shader.
const char kVsFmt[] = R"(
struct VI { uint vid : SV_VertexID; uint iid : SV_InstanceID; float3 p : TEXCOORD0; float3 n : TEXCOORD1; int f : TEXCOORD2;
            float2 uv : TEXCOORD3; float4 pv : TEXCOORD4; float t : TEXCOORD5; float3 tg : TEXCOORD6; int id : TEXCOORD7; };
Buffer<uint> lst : register(t0);
StructuredBuffer<float4> inst : register(t1);
Buffer<uint> instancer2_countsBuffer : register(t2);
struct VO { float4 pos : SV_Position; nointerpolation uint4 h : H; };
VO main(VI i) {
  VO o;
  uint id = i.iid;
  uint k = lst[id];
  float4 d = inst[k];
  o.pos = float4(i.p.xy * d.z + d.xy, 0.5, 1);
  o.h = uint4(asuint(i.n.x) ^ (asuint(i.pv.x) * 3u) ^ k, asuint(i.n.y) ^ asuint(i.tg.y) ^ (asuint(i.f) * 7u),
              asuint(i.uv.x) ^ (asuint(i.id) * 7u) ^ asuint(d.w), (id * 2654435761u) ^ asuint(i.t) ^ SALT);
  if (id >= instancer2_countsBuffer[0]) o.pos = float4(0, 0, 0, 0);
  return o;
})";
const char kPs[] = R"(
struct VO { float4 pos : SV_Position; nointerpolation uint4 h : H; };
uint4 main(VO i) : SV_Target { return i.h; })";
// v3: the live no-match shaders (varyhouse5.1.decomposed: inputs SV_VertexID + SV_InstanceID only, vertices fetched
// from buffers by the vertex id) drawn with a billboard-shaped IA state left bound. Same outputs as the billboard VS.
const char kVsHouse[] = R"(
struct VI { uint vid : SV_VertexID; uint iid : SV_InstanceID; };
Buffer<uint> lst : register(t0);
StructuredBuffer<float4> inst : register(t1);
Buffer<uint> instancer2_countsBuffer : register(t2);
struct VO { float4 pos : SV_Position; nointerpolation uint4 h : H; };
VO main(VI i) {
  VO o;
  float4 d = inst[lst[i.iid] ^ (i.vid & 7u)];
  float2 c = float2((i.vid & 1u) ? 0.1 : -0.1, (i.vid & 2u) ? 0.1 : -0.1);
  o.pos = float4(d.xy + c, 0.5, 1);
  o.h = uint4(i.vid, i.iid, asuint(d.z), 77u);
  if (i.iid >= instancer2_countsBuffer[0]) o.pos = float4(0, 0, 0, 0);
  return o;
})";
// No SV_VertexID in the input: the patch must refuse it.
const char kVsNoVid[] = R"(
struct VI { uint iid : SV_InstanceID; float3 p : TEXCOORD0; };
float4 main(VI i) : SV_Position { return float4(i.p, 1) + i.iid; })";

std::vector<uint8_t> Compile(const char* src, const char* target, const char* salt = nullptr) {
  std::vector<uint8_t> out;
  if (!chainfast::LoadCompiler()) return out;
  const D3D_SHADER_MACRO m[2] = {{"SALT", salt ? salt : "0u"}, {nullptr, nullptr}};
  ID3DBlob *b = nullptr, *e = nullptr;
  if (SUCCEEDED(chainfast::g_compile(src, strlen(src), "bbpk_test", m, nullptr, "main", target, 0, 0, &b, &e)) && b)
    out.assign(static_cast<const uint8_t*>(b->GetBufferPointer()),
               static_cast<const uint8_t*>(b->GetBufferPointer()) + b->GetBufferSize());
  else if (e)
    printf("  bbpk: compile error: %s\n", static_cast<const char*>(e->GetBufferPointer()));
  if (b) b->Release();
  if (e) e->Release();
  return out;
}
std::string Disasm(const std::vector<uint8_t>& blob) {
  static pD3DDisassemble dis = nullptr;
  if (!dis) {
    HMODULE m = LoadLibraryW(L"d3dcompiler_47.dll");
    if (m) dis = reinterpret_cast<pD3DDisassemble>(GetProcAddress(m, "D3DDisassemble"));
  }
  if (!dis) return {};
  ID3DBlob* t = nullptr;
  std::string s;
  if (SUCCEEDED(dis(blob.data(), blob.size(), 0, nullptr, &t)) && t) s.assign(static_cast<const char*>(t->GetBufferPointer()), t->GetBufferSize());
  if (t) t->Release();
  return s;
}

void PureTests() {
  // The VS table's eviction (final audit E13): the entry unused longest, if unused 600 frames, not probing, not the
  // probe's; none -> -1. Entries without a shader (dcs null) so nothing is released.
  {
    const std::vector<VsEntry> savedVs = g_vs;
    const Probe savedProbe = g_probe;
    g_vs.assign(64, VsEntry{});
    for (int i = 0; i < 64; ++i) g_vs[i].lastFrame = 1000 + i, g_vs[i].state = 2;
    g_probe = Probe{};
    Check(EvictVs(1500) == -1, "bbpk evict: every entry used in the last 600 frames: none evicted");
    g_vs[7].lastFrame = 10, g_vs[9].lastFrame = 5, g_vs[9].state = 1;  // 9 is probing
    g_probe.live = true, g_probe.vs = 3, g_vs[3].lastFrame = 1;       // 3 is the probe's
    Check(EvictVs(1500) == 7 && g_vs[7].lastFrame == 0 && g_vs[7].state == 0,
          "bbpk evict: the oldest entry not probing and not the probe's goes, reset");
    g_vs = savedVs;
    g_probe = savedProbe;
  }
  Check(KFromKey(0) == 0 && KFromKey(8) == 8 && KFromKey(16) == 16 && KFromKey(1) == 1 && KFromKey(32) == 32,
        "bbpk: keys 0 / 1 / 8 / 16 / 32 accepted");
  Check(KFromKey(3) < 0 && KFromKey(12) < 0 && KFromKey(64) < 0 && KFromKey(-8) < 0, "bbpk: keys 3 / 12 / 64 / -8 refused");
  bool an = false;
  Check(PackArgs({18, 37, 0, 0, 5}, 16, &an) == Args{288, 3, 0, 0, 5} && !an, "bbpk: args K16, N 37: 288 indices, 3 instances (tail 11)");
  Check(PackArgs({18, 37, 0, 0, 0}, 8) == Args{144, 5, 0, 0, 0}, "bbpk: args K8, N 37: 144 indices, 5 instances");
  Check(PackArgs({18, 32, 0, 0, 0}, 16) == Args{288, 2, 0, 0, 0} && PackArgs({18, 257776, 0, 0, 0}, 16).inst == 16111,
        "bbpk: args: a multiple of K, and c_f1's 257776 periphery instances -> 16111");
  Check(PackArgs({18, 0, 0, 0, 7}, 16, &an) == Args{0, 0, 0, 0, 7} && !an && PackArgs({0, 9, 0, 0, 0}, 16, &an) == Args{} && !an,
        "bbpk: args: an empty DCS draw stays empty (no anomaly)");
  Check(PackArgs({17, 9, 0, 0, 0}, 16, &an) == Args{} && an && PackArgs({18, 9, 3, 0, 0}, 16, &an) == Args{} && an &&
            PackArgs({18, 9, 0, -1, 0}, 16, &an) == Args{} && an,
        "bbpk: args: index count 17, a start index or a base vertex: anomaly, empty draw");
  Check(PackArgs({18, 0xFFFFFFFFu, 0, 0, 0}, 16).inst == 0x10000000u, "bbpk: args: no overflow at N = 2^32 - 1");
  const uint32_t dcs[18] = {0, 1, 2, 0, 2, 3, 3, 2, 4, 3, 4, 5, 6, 7, 8, 8, 9, 6};
  std::vector<uint32_t> pi;
  Check(PackedIndices(dcs, 18, 16, pi) && pi.size() == 288 && pi[0] == 0 && pi[17] == 6 && pi[18] == 10 && pi[287] == 156 &&
            pi[18 * 7 + 4] == 70 + 2,
        "bbpk: packed IB: 18 x 16 indices, copy j offset by 10 j");
  // The smaller far meshes: their own counts, ten places a copy all the same.
  Check(PackArgs({12, 37, 0, 0, 5}, 16, &an, 12) == Args{192, 3, 0, 0, 5} && !an && PackArgs({6, 37, 0, 0, 0}, 16, &an, 6) == Args{96, 3, 0, 0, 0} && !an &&
            PackArgs({18, 37, 0, 0, 0}, 16, &an, 12) == Args{} && an && PackArgs({12, 37, 0, 0, 0}, 16, &an) == Args{} && an,
        "bbpk: args of the smaller meshes: 12 and 6 indices, another count than the mesh's is an anomaly");
  const uint32_t six[12] = {0, 1, 2, 0, 2, 3, 3, 2, 4, 3, 4, 5};
  Check(PackedIndices(six, 12, 16, pi, 6, 12) && pi.size() == 192 && pi[12] == 10 && pi[191] == 155 && !PackedIndices(six, 12, 16, pi, 5, 12) &&
            PackPlan(256, 16, 6).size() == 96 && PackPlan(256, 16, 6)[6].dst == 2560,
        "bbpk: packed IB and VB of six vertices: copy j at 10 j, an index past its vertices refused");
  uint32_t bad[18];
  memcpy(bad, dcs, sizeof(bad));
  bad[5] = 10;
  Check(!PackedIndices(bad, 18, 16, pi) && pi.empty() && !PackedIndices(dcs, 12, 16, pi), "bbpk: packed IB refused for an index >= 10 or not 18 indices");
  const std::vector<bbpk::Box> plan = PackPlan(256, 16);
  Check(plan.size() == 160 && plan[0].dst == 0 && plan[9].src0 == 9 * 72 && plan[9].dst == 9 * 256 && plan[10].src0 == 0 &&
            plan[10].dst == 10 * 256 && plan[159].dst == 159 * 256 && PackedVbBytes(256, 16) == 40960,
        "bbpk: packed VB plan: 160 vertices at stride 256 (40960 bytes)");
  uint8_t src[720];
  for (int i = 0; i < 720; ++i) src[i] = static_cast<uint8_t>(i * 13 + 1);
  std::vector<uint8_t> dst(PackedVbBytes(256, 8), 0);
  for (const bbpk::Box& b : PackPlan(256, 8)) memcpy(dst.data() + b.dst, src + b.src0, 72);
  UINT fb = 0;
  Check(PackedLayoutEqual(src, dst.data(), static_cast<UINT>(dst.size()), 256, 8, &fb), "bbpk: packed VB check passes on the right layout");
  dst[(10 * 5 + 3) * 256 + 70] ^= 0x80;
  Check(!PackedLayoutEqual(src, dst.data(), static_cast<UINT>(dst.size()), 256, 8, &fb) && fb == (10 * 5 + 3) * 256 + 70,
        "bbpk: one flipped byte in copy 5 fails the check (its offset)");
  Check(!PackedLayoutEqual(src, dst.data(), 1000, 256, 8, &fb), "bbpk: a packed VB too small fails the check");
  Check(SpeedtreeGBufferKey("metashaders/speedtree5.1.fx|transform|USE_3D_AO=1;") &&
            !SpeedtreeGBufferKey("metashaders/speedtree5.1.shadows.fx|t|") && !SpeedtreeGBufferKey("metashaders/surface5.0.fx|x"),
        "bbpk: cache key filter: speedtree G-buffer yes, shadows / other no");
  // release: packing only with the spread on; the status line
  Check(vbsp::PackKApplied(16, 256, false) == 16 && vbsp::PackKApplied(16, 0, false) == 0 &&
            vbsp::PackKApplied(16, 256, true) == 0 && vbsp::PackKApplied(12, 256, false) == 0 && vbsp::PackKApplied(0, 256, false) == 0,
        "bbpk: K applied only with the spread on, not latched, a valid key");
  Check(strcmp(StatusText(0, false, kOffNone, true, 79, 0), "disabled") == 0 &&
            strcmp(StatusText(16, false, kOffNone, true, 79, 0), "on") == 0 &&
            strncmp(StatusText(16, false, kOffNone, false, 0, 0), "starting", 8) == 0 &&
            strncmp(StatusText(16, false, kOffNone, true, 0, 0), "inactive (no tree shaders", 25) == 0 &&
            strstr(StatusText(16, false, kOffNone, true, 0, 0), "next mission") == nullptr &&
            strncmp(StatusText(16, false, kOffNone, true, 79, 1), "partial (", 9) == 0,
        "bbpk: status disabled / on / starting / inactive (no promise of a later read) / partial");
  Check(strncmp(StatusText(16, true, kOffNone, true, 79, 0), "off (safety:", 12) == 0 &&
            strncmp(StatusText(16, false, kOffArgs, true, 79, 0), "off (safety:", 12) == 0 &&
            strncmp(StatusText(16, false, kOffAnomaly, true, 79, 0), "off (safety:", 12) == 0 &&
            strncmp(StatusText(16, false, kOffFault, true, 79, 0), "off (safety:", 12) == 0 &&
            strncmp(StatusText(16, false, kOffPrimId, true, 0, 0), "off (unknown build", 18) == 0 &&
            strcmp(StatusText(0, false, kOffArgs, true, 79, 0), "disabled") == 0,
        "bbpk: status off (safety: ...) for a fault, an argument FAIL, an anomaly; off (unknown build ...) for a primitive-id "
        "pixel shader; disabled when the option is off");
}

void PatchTests() {
  const std::vector<uint8_t> vs = Compile(kVsFmt, "vs_5_0", "0x1234u");
  if (vs.empty()) {
    QvSkip("bbpk: compiler not available: patch tests\n");
    return;
  }
  std::vector<SigElem> isg, osg;
  Check(ReadSig(vs.data(), vs.size(), FourCC('I', 'S', 'G', 'N'), isg) && isg.size() == 10 && isg[0].sysval == 6 &&
            isg[0].reg == 0 && isg[1].sysval == 8 && isg[1].reg == 1,
        "bbpk: the test VS's input signature: SV_VertexID at v0, SV_InstanceID at v1 (DCS's speedtree layout)");
  Check(ShaderType(vs.data(), vs.size()) == 1, "bbpk: shader type of a VS");
  std::vector<uint8_t> p;
  std::string why;
  int reads = 0;
  const bool ok = PatchInstanceId(vs, 16, p, why, &reads);
  Check(ok && reads >= 2, ("bbpk: the VS patches (" + why + ", " + std::to_string(reads) + " reads of SV_InstanceID)").c_str());
  Check(ok && pep::ChecksumOk(p.data(), p.size()), "bbpk: the patched container's checksum is valid");
  const std::string d = Disasm(p);
  if (d.empty()) {
    QvSkip("bbpk: D3DDisassemble not available\n");
  } else {
    Check(d.find("dcl_input_sgv v0.x, vertex_id") != std::string::npos && d.find("udiv") != std::string::npos &&
              d.find("imad") != std::string::npos && d.find("l(16)") != std::string::npos,
          "bbpk: disassembly: vertex_id declared, udiv by 10, imad by K = 16");
    const std::string d0 = Disasm(vs);
    Check(d0.find("vertex_id") == std::string::npos, "bbpk: the stock VS does not declare vertex_id (the patch adds it)");
  }
  Check(ReadSig(vs.data(), vs.size(), FourCC('O', 'S', 'G', 'N'), osg), "bbpk: output signature read");
  std::vector<D3D11_SO_DECLARATION_ENTRY> decl;
  UINT stride = 0;
  Check(SoDecl(osg, decl, &stride) && decl.size() == 2 && stride == 32 && strcmp(decl[1].SemanticName, "H") == 0 &&
            decl[1].ComponentCount == 4,
        "bbpk: stream-output declaration: SV_Position + H, 32 bytes per vertex");
  const std::vector<uint8_t> nv = Compile(kVsNoVid, "vs_5_0");
  Check(!nv.empty() && !PatchInstanceId(nv, 16, p, why) && why.find("SV_VertexID") != std::string::npos,
        "bbpk: a VS without SV_VertexID in its input is refused");
  std::vector<uint8_t> junk = vs;
  junk[0] = 'X';
  Check(!PatchInstanceId(junk, 16, p, why), "bbpk: not a container: refused");
  // the cache scan on synthetic file bytes: a key, junk, the VS twice (one duplicate), the PS, the VS without vid
  {
    const std::vector<uint8_t> ps = Compile(kPs, "ps_5_0");
    std::string key = "metashaders/speedtree5.1.fx|transform|USE_3D_AO=1;";
    std::vector<uint8_t> file(4, 0);
    pep::Wr32(file.data(), static_cast<uint32_t>(key.size()));
    file.insert(file.end(), key.begin(), key.end());
    for (const std::vector<uint8_t>* b : {&vs, &vs, &ps, &nv}) {
      file.insert(file.end(), {'D', 'X', 'B', 'Q', 1, 2, 3});
      file.insert(file.end(), b->begin(), b->end());
    }
    std::vector<CandSrc> out;
    std::set<std::array<uint8_t, 16>> seen;
    ScanStats st;
    Check(SpeedtreeGBufferKey(Meta2Key(file.data(), file.size())), "bbpk: meta2 key read from file bytes");
    ScanBytes(file.data(), file.size(), "synthetic", out, seen, st);
    Check(st.blobs == 4 && st.vs == 3 && st.duplicates == 1 && st.patched == 1 && st.refused == 1 && st.ps == 1 &&
              st.psPrimId == 0 && out.size() == 1 && out[0].blob == vs,
          "bbpk: cache scan: 4 blobs, 3 VS (1 duplicate), 1 patchable candidate, 1 refused, 1 PS without SV_PrimitiveID");
  }
  // DCS's own speedtree G-buffer VS (the bench's file; shader_source_test.h says where from), if present
  {
    std::vector<uint8_t> bytes;
    const std::wstring f = shsrc::Find(shsrc::Sources(), [](const std::wstring& p) {
      return p.size() > 38 && p.compare(p.size() - 38, 38, L"9cff895a16104e4cf1c59011cbb40687.meta2") == 0;
    });
    if (f.empty() || !pep::ReadFileBytes(f, bytes, 64ull << 20)) {
      QvSkip("bbpk: DCS's speedtree cache file (9cff895a...meta2) not on this PC: real-blob patch test\n");
    } else {
      std::vector<CandSrc> out;
      std::set<std::array<uint8_t, 16>> seen;
      ScanStats st;
      const bool isTree = SpeedtreeGBufferKey(Meta2Key(bytes.data(), bytes.size()));
      ScanBytes(bytes.data(), bytes.size(), "9cff895a", out, seen, st);
      estest::Warp w;
      const bool warp = w.Make();
      int created = 0, okDis = 0;
      for (const CandSrc& c : out)
        for (uint32_t K : {8u, 16u}) {
          std::vector<uint8_t> q;
          std::string y;
          ID3D11VertexShader* v = nullptr;
          if (PatchInstanceId(c.blob, K, q, y) && w.d && SUCCEEDED(w.d->CreateVertexShader(q.data(), q.size(), nullptr, &v)) && v)
            ++created, v->Release();
          const std::string ds = Disasm(q);
          if (ds.find("dcl_input_sgv v0.x, vertex_id") != std::string::npos && ds.find("imad") != std::string::npos) ++okDis;
        }
      printf("  bbpk: DCS's 9cff895a.meta2: %u blobs, %u VS, %u patchable (%u refused), %u PS (%u read SV_PrimitiveID)\n",
             st.blobs, st.vs, st.patched, st.refused, st.ps, st.psPrimId);
      if (!warp) QvSkip("bbpk: WARP not available: DCS blob creation\n");
      else
        Check(isTree && !out.empty() && created == static_cast<int>(out.size()) * 2 && okDis == created && st.psPrimId == 0,
              "bbpk: DCS's speedtree G-buffer VS blobs patch for K 8 and 16, create on WARP, disassemble with vertex_id + imad; "
              "no PS reads SV_PrimitiveID");
    }
  }
}

// --- WARP: the whole path ------------------------------------------------------------------------------------------
struct Rig {
  estest::Warp w;
  std::vector<uint8_t> vsRight, vsDecoy, vsOther;
  ID3D11VertexShader *right = nullptr, *other = nullptr, *house = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer *vb = nullptr, *ib = nullptr, *args = nullptr, *args3 = nullptr, *lst = nullptr, *inst = nullptr, *counts = nullptr;
  ID3D11ShaderResourceView* srv[3] = {};
  ID3D11Texture2D *rt = nullptr, *st = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  bool Make() {
    if (!w.Make()) return false;
    vsRight = Compile(kVsFmt, "vs_5_0", "0x1234u");
    vsDecoy = Compile(kVsFmt, "vs_5_0", "0x1235u");
    vsOther = Compile(kVsFmt, "vs_5_0", "0x9999u");
    const std::vector<uint8_t> pb = Compile(kPs, "ps_5_0");
    if (vsRight.empty() || vsDecoy.empty() || vsOther.empty() || pb.empty()) return false;
    w.d->CreateVertexShader(vsRight.data(), vsRight.size(), nullptr, &right);
    w.d->CreateVertexShader(vsOther.data(), vsOther.size(), nullptr, &other);
    const std::vector<uint8_t> hb = Compile(kVsHouse, "vs_5_0");
    if (!hb.empty()) w.d->CreateVertexShader(hb.data(), hb.size(), nullptr, &house);
    w.d->CreatePixelShader(pb.data(), pb.size(), nullptr, &ps);
    const D3D11_INPUT_ELEMENT_DESC ied[8] = {
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32_SINT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 3, DXGI_FORMAT_R32G32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 4, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 5, DXGI_FORMAT_R32_FLOAT, 0, 52, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 6, DXGI_FORMAT_R32G32B32_FLOAT, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 7, DXGI_FORMAT_R32_SINT, 0, 68, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    w.d->CreateInputLayout(ied, 8, vsRight.data(), vsRight.size(), &il);
    uint8_t data[720] = {};
    const float pos[10][2] = {{-0.8f, -0.8f}, {-0.8f, 0.8f}, {0.f, 0.8f}, {0.f, -0.8f}, {0.8f, 0.8f},
                              {0.8f, -0.8f}, {-0.4f, -0.4f}, {-0.4f, 0.4f}, {0.4f, 0.4f}, {0.4f, -0.4f}};
    uint32_t x = 0x2545f491u;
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
    static const uint32_t idx[18] = {0, 1, 2, 0, 2, 3, 3, 2, 4, 3, 4, 5, 6, 7, 8, 8, 9, 6};
    bd = {72, D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    sd.pSysMem = idx;
    w.d->CreateBuffer(&bd, &sd, &ib);
    const uint32_t a[5] = {18, 37, 0, 0, 0};
    bd = {20, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
    sd.pSysMem = a;
    w.d->CreateBuffer(&bd, &sd, &args);
    // three argument records in one buffer (offsets 0 / 20 / 40), as InstanceManager2's argument buffer
    const uint32_t a3[15] = {18, 37, 0, 0, 0, 18, 37, 0, 0, 0, 18, 37, 0, 0, 0};
    bd.ByteWidth = 60;
    sd.pSysMem = a3;
    w.d->CreateBuffer(&bd, &sd, &args3);
    // the instance list (128 entries, a permutation: every id has a valid record, so a tail that is not collapsed
    // would draw), the records (offset xy, scale, a word), the count
    uint32_t l[128];
    float rec[128][4];
    for (int i = 0; i < 128; ++i) l[i] = static_cast<uint32_t>((i * 37 + 11) % 128);
    for (int i = 0; i < 128; ++i) {
      x ^= x << 13, x ^= x >> 17, x ^= x << 5;
      rec[i][0] = ((x & 1023) / 1023.f) * 1.4f - 0.7f;
      rec[i][1] = (((x >> 10) & 1023) / 1023.f) * 1.4f - 0.7f;
      rec[i][2] = 0.12f + ((x >> 20) & 255) / 255.f * 0.25f;
      rec[i][3] = static_cast<float>(i) + 0.5f;  // a plain float word
    }
    bd = {sizeof(l), D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0, 0};
    sd.pSysMem = l;
    w.d->CreateBuffer(&bd, &sd, &lst);
    bd = {sizeof(rec), D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16};
    sd.pSysMem = rec;
    w.d->CreateBuffer(&bd, &sd, &inst);
    const uint32_t cnt[4] = {37, 0, 0, 0};
    bd = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0, 0};
    sd.pSysMem = cnt;
    w.d->CreateBuffer(&bd, &sd, &counts);
    if (!lst || !inst || !counts) return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC v{};
    v.Format = DXGI_FORMAT_R32_UINT, v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, v.Buffer.NumElements = 128;
    w.d->CreateShaderResourceView(lst, &v, &srv[0]);
    v.Format = DXGI_FORMAT_UNKNOWN;
    w.d->CreateShaderResourceView(inst, &v, &srv[1]);
    v.Format = DXGI_FORMAT_R32_UINT, v.Buffer.NumElements = 4;
    w.d->CreateShaderResourceView(counts, &v, &srv[2]);
    D3D11_TEXTURE2D_DESC td{64, 64, 1, 1, DXGI_FORMAT_R32G32B32A32_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
    w.d->CreateTexture2D(&td, nullptr, &rt);
    td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    w.d->CreateTexture2D(&td, nullptr, &st);
    if (rt) w.d->CreateRenderTargetView(rt, nullptr, &rtv);
    D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
    w.d->CreateRasterizerState(&rd, &rs);
    return right && other && house && ps && il && vb && ib && args && args3 && srv[0] && srv[1] && srv[2] && rt && st && rtv && rs;
  }
  void SetN(uint32_t n) {
    const uint32_t a[5] = {18, n, 0, 0, 0}, cnt[4] = {n, 0, 0, 0};
    w.c->UpdateSubresource(args, 0, nullptr, a, 0, 0);
    w.c->UpdateSubresource(counts, 0, nullptr, cnt, 0, 0);
  }
  void Bind(ID3D11VertexShader* v) {
    ID3D11DeviceContext* c = w.c;
    const float cf[4] = {};
    c->ClearRenderTargetView(rtv, cf);
    c->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp{0, 0, 64, 64, 0, 1};
    c->RSSetViewports(1, &vp);
    c->RSSetState(rs);
    c->IASetInputLayout(il);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const UINT s = 72, o = 0;
    c->IASetVertexBuffers(0, 1, &vb, &s, &o);
    c->IASetIndexBuffer(ib, DXGI_FORMAT_R32_UINT, 0);
    c->VSSetShader(v, nullptr, 0);
    c->VSSetShaderResources(0, 3, srv);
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
    for (IUnknown* p : std::initializer_list<IUnknown*>{right, other, house, ps, il, vb, ib, args, args3, lst, inst, counts, srv[0], srv[1],
                                                         srv[2], rt, st, rtv, rs})
      if (p) p->Release();
  }
};

struct After {
  bool vs = false, vb = false, ib = false;
};
// One frame: a GBufferPass stand-in through early_shaders.h's boundary body, the billboard draw inside it, then the
// read-backs given a chance (WARP finishes on Flush).
std::vector<uint8_t> Frame(Rig& r, void* pass, uint64_t frame, ID3D11VertexShader* v, After* after) {
  ptiming::g_execFrame = frame;
  r.Bind(v);
  eshd::OnBoundaryBody(pass, true, 0);
  r.w.c->DrawIndexedInstancedIndirect(r.args, 0);
  if (after) {
    ID3D11VertexShader* nv = nullptr;
    r.w.c->VSGetShader(&nv, nullptr, nullptr);
    ID3D11Buffer* b = nullptr;
    UINT s = 0, o = 0;
    r.w.c->IAGetVertexBuffers(0, 1, &b, &s, &o);
    ID3D11Buffer* i = nullptr;
    DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN;
    UINT io = 1;
    r.w.c->IAGetIndexBuffer(&i, &f, &io);
    after->vs = nv == v, after->vb = b == r.vb && s == 72 && o == 0, after->ib = i == r.ib && f == DXGI_FORMAT_R32_UINT && io == 0;
    Rel(nv), Rel(b), Rel(i);
  }
  eshd::OnBoundaryBody(pass, false, 0);
  std::vector<uint8_t> img = r.Read();
  r.w.c->Flush();
  vbsp::FrameStep(r.w.c, r.w.d, frame * 10 + 1);
  return img;
}
int VsState(ID3D11VertexShader* v, int* cand) {
  const int i = FindVs(v);
  if (i < 0) return -1;
  if (cand) *cand = g_vs[i].cand;
  return g_vs[i].state;
}

void WarpTests() {
  Rig r;
  if (!r.Make()) {
    QvSkip("bbpk: WARP or the compiler not available: packed draw tests\n");
    return;
  }
  ID3D11DeviceContext* const savedCtx = eshd::g_ctx;
  ID3D11Device* const savedDev = eshd::g_dev;
  const DWORD savedTop = ptiming::g_topTid.load();
  const uint64_t savedFrame = ptiming::g_execFrame.load();
  // The frame id is ptiming::g_execFrame for the whole test (early_shaders.h VbFrame): with g_quadFrame 0, as when no
  // earlier test of the process counted a Quad Views frame, the id is another one, and setting it midway made the id
  // jump (one frame drawn stock: "bbpk R2" failed whenever this test ran alone).
  const uint64_t savedQuad = g_quadFrame.load();
  g_quadFrame = 1;
  eshd::g_ctx = r.w.c, eshd::g_dev = r.w.d;
  for (int k = 0; k < eshd::kDkCount; ++k) eshd::g_slot[k] = DcsQv_ContextSlot(eshd::kDkNames[k]);
  eshd::g_stopping = false, eshd::g_fault = false;
  ptiming::g_topTid = GetCurrentThreadId();
  vbsptest::FakePass gb{&vbsptest::g_vt[0], 11, "GBufferPass"};
  void* pass = &gb;
  eshd::g_passLabel[pass] = "GBufferPassData:GBufferPass";
  eshd::g_passSsao[pass] = false;
  vbsp::g_disabled = false, vbsp::g_resetReq = false;
  vbsp::ReleaseAll();  // also bbpk::ReleaseAll
  {  // no worker drains the notes here: the ones earlier groups left would fill the queue and drop those read below
    std::lock_guard<std::mutex> lock(vbsp::g_noteMu);
    vbsp::g_notes.clear();
    vbsp::g_notesQueued = 0;
  }
  vbsp::g_passes = 1, vbsp::g_timing = 0;

  // candidates: the decoy first, then the right one (both patched for K 8 and 16, stream-output GS each)
  Check(InjectCandidates(r.w.d, {r.vsDecoy, r.vsRight}, {8, 16}) && g_nCands.load() == 2 && g_kReady[KIndex(8)].load() &&
            g_kReady[KIndex(16)].load() && g_ringReady.load() && g_cs[KIndex(16)].load() &&
            g_cands[0]->vs[KIndex(16)].load() && g_cands[1]->vs[KIndex(8)].load() && g_cands[0]->so,
        "bbpk: candidates injected: patched VS for K 8 / 16, stream-output GS, argument CS and ring built");

  uint64_t frame = 100;
  for (uint32_t n : {37u, 32u, 0u, 64u, 5u}) {
    r.SetN(n);
    vbsp::g_stride = 0, vbsp::g_packK = 0;
    After af;
    const std::vector<uint8_t> stock = Frame(r, pass, frame++, r.right, &af);
    size_t lit = 0;
    for (size_t i = 0; i < stock.size(); i += 16) lit += (stock[i] | stock[i + 4] | stock[i + 8] | stock[i + 12]) != 0;
    if (n == 37) Check(lit > 64 * 64 / 5, "bbpk: the rig's stock draw covers the target (the comparison means something)");
    vbsp::g_stride = 256;
    const std::vector<uint8_t> spread = Frame(r, pass, frame++, r.right, &af);
    Check(spread == stock, "bbpk: VB spread 256 alone equals stock (the OFF arm of the A/B)");
    for (int K : {8, 16}) {
      vbsp::g_packK = K;
      const uint64_t p0 = c_packed.load();
      std::vector<uint8_t> img;
      int tries = 0;
      for (; tries < 40 && c_packed.load() == p0; ++tries) {
        img = Frame(r, pass, frame++, r.right, &af);
        Sleep(1);
      }
      int cand = -2;
      const int stv = VsState(r.right, &cand);
      char what[200];
      snprintf(what, sizeof(what), "bbpk: N %u K %d: DCS's VS identified by output as the right candidate (#1), the draw packed (after %d frames)", n, K, tries);
      Check(c_packed.load() > p0 && stv == 2 && cand == 1, what);
      snprintf(what, sizeof(what), "bbpk: N %u K %d: the packed draw renders byte-identically to the stock draw", n, K);
      Check(img == stock, what);
      snprintf(what, sizeof(what), "bbpk: N %u K %d: DCS's VS, IB and VB (stride 72) are bound again after the packed draw", n, K);
      Check(af.vs && af.vb && af.ib && !vbsp::g_rt.argsOverride, what);
    }
  }
  // the arguments read-back check
  for (int i = 0; i < 20 && !g_argChecks.empty(); ++i) {
    gpttest::WaitGpuIdle(r.w.d, r.w.c);
    vbsp::FrameStep(r.w.c, r.w.d, 9000 + i);
  }
  Check(g_argsOk.load() >= 2 && g_argsFail.load() == 0 && g_argChecks.empty(),
        "bbpk: argument read-back: ours = PackArgs(DCS's) on every checked draw");
  Check(g_meshOk.load() >= 2 && g_meshFail.load() == 0, "bbpk: packed meshes verified against DCS's VB bytes (K 8 and 16)");

  // negative control: the decoy taken as DCS's VS changes the picture
  {
    r.SetN(37);
    vbsp::g_stride = 256, vbsp::g_packK = 0;
    const std::vector<uint8_t> stock = Frame(r, pass, frame++, r.right, nullptr);
    vbsp::g_packK = 16;
    const int i = FindVs(r.right);
    if (i >= 0) g_vs[i].cand = 0;
    const uint64_t p0 = c_packed.load();
    const std::vector<uint8_t> wrong = Frame(r, pass, frame++, r.right, nullptr);
    Check(c_packed.load() == p0 + 1 && wrong != stock, "bbpk: negative control: the decoy's patched VS draws a different picture");
    if (i >= 0) g_vs[i].cand = 1;
  }
  // a VS no candidate reproduces: probed, never packed, its picture stock
  {
    vbsp::g_stride = 0, vbsp::g_packK = 0;
    const std::vector<uint8_t> stock = Frame(r, pass, frame++, r.other, nullptr);
    vbsp::g_stride = 256, vbsp::g_packK = 16;
    const uint64_t p0 = c_packed.load();
    std::vector<uint8_t> img;
    for (int t = 0; t < 12; ++t) img = Frame(r, pass, frame++, r.other, nullptr);
    Check(VsState(r.other, nullptr) == 3 && c_packed.load() == p0 && img == stock && g_vsNoMatch.load() == 1,
          "bbpk: a VS no candidate streams: no match after its batch, never packed, picture stock");
  }
  // v2: several billboard draws in one pass execution: ONE conversion dispatch for all their records, every draw
  // packed (from the second frame on: the first frame records them), each picture equal to stock
  {
    r.SetN(37);
    vbsp::g_stride = 256, vbsp::g_packK = 16;
    auto three = [&](uint64_t f, std::vector<std::vector<uint8_t>>* imgs, bool changeMid) {
      ptiming::g_execFrame = f;
      r.Bind(r.right);
      eshd::OnBoundaryBody(pass, true, 0);
      for (UINT k = 0; k < 3; ++k) {
        if (changeMid && k == 1) {  // DCS's record at offset 20 rewritten after the pass's conversion
          const uint32_t a[5] = {18, 20, 0, 0, 0};
          const D3D11_BOX b{20, 0, 0, 40, 1, 1};
          r.w.c->UpdateSubresource(r.args3, 0, &b, a, 0, 0);
        }
        const float cf[4] = {};
        r.w.c->ClearRenderTargetView(r.rtv, cf);
        // DCS sets the IB before every instancer draw: the re-arm point that brings the indirect hook back after
        // the waiting Map of Read() toggled d3d11's table (vb_spread.h)
        r.w.c->IASetIndexBuffer(r.ib, DXGI_FORMAT_R32_UINT, 0);
        r.w.c->DrawIndexedInstancedIndirect(r.args3, 20 * k);
        if (imgs) imgs->push_back(r.Read());
      }
      eshd::OnBoundaryBody(pass, false, 0);
      r.w.c->Flush();
      vbsp::FrameStep(r.w.c, r.w.d, f * 10 + 1);
    };
    std::vector<std::vector<uint8_t>> warm;
    three(frame++, nullptr, false);  // records
    vbsp::g_packK = 0;
    std::vector<std::vector<uint8_t>> stock;
    three(frame++, &stock, false);
    vbsp::g_packK = 16;
    three(frame++, nullptr, false);  // the pass execution's records again (a pack-off frame cleared nothing)
    const uint64_t cv0 = c_converts.load(), cr0 = c_convRecords.load(), p0 = c_packed.load();
    std::vector<std::vector<uint8_t>> on;
    three(frame++, &on, false);
    printf("  bbpk v2: converts +%llu records +%llu packed +%llu\n", static_cast<unsigned long long>(c_converts.load() - cv0),
           static_cast<unsigned long long>(c_convRecords.load() - cr0), static_cast<unsigned long long>(c_packed.load() - p0));
    Check(c_converts.load() == cv0 + 1 && c_convRecords.load() == cr0 + 3 && c_packed.load() == p0 + 3,
          "bbpk v2: 3 billboard draws in one pass execution: one conversion dispatch for 3 records, 3 packed draws");
    Check(on.size() == 3 && on == stock, "bbpk v2: each of the 3 packed draws renders byte-identically to stock");
    // BillboardFastReject (vb_spread.h): a rejected draw (R16 indices) before each billboard: the same draws packed, the
    // same conversion, the same pictures with the key off and on; with it on the rejected draws never reach the hook.
    {
      auto mixed = [&](bool key, std::vector<std::vector<uint8_t>>* imgs) {
        vbsp::g_fastReject = key;
        ptiming::g_execFrame = frame;
        r.Bind(r.right);
        eshd::OnBoundaryBody(pass, true, 0);
        for (UINT k = 0; k < 3; ++k) {
          r.w.c->IASetIndexBuffer(r.ib, DXGI_FORMAT_R16_UINT, 0);
          r.w.c->DrawIndexedInstancedIndirect(r.args3, 20 * k);
          const float cf[4] = {};
          r.w.c->ClearRenderTargetView(r.rtv, cf);
          r.w.c->IASetIndexBuffer(r.ib, DXGI_FORMAT_R32_UINT, 0);
          r.w.c->DrawIndexedInstancedIndirect(r.args3, 20 * k);
          if (imgs) imgs->push_back(r.Read());
        }
        eshd::OnBoundaryBody(pass, false, 0);
        r.w.c->Flush();
        vbsp::FrameStep(r.w.c, r.w.d, frame * 10 + 1);
        vbsp::g_fastReject = false;
        ++frame;
      };
      do mixed(false, nullptr);  // the records; on to three frames none of which is left unparked (FastSampleFrame)
      while (frame % vbsp::kFastSampleEvery == 0 || frame % vbsp::kFastSampleEvery > vbsp::kFastSampleEvery - 4);
      struct Got {
        std::vector<std::vector<uint8_t>> img;
        uint64_t packed = 0, converts = 0, hooked = 0;
      } got[2];
      for (int key = 0; key < 2; ++key) {
        const uint64_t pk = c_packed.load(), cv = c_converts.load(), pf = vbsp::c_prefiltered.load();
        mixed(key != 0, &got[key].img);
        got[key].packed = c_packed.load() - pk, got[key].converts = c_converts.load() - cv;
        got[key].hooked = vbsp::c_prefiltered.load() - pf;
      }
      printf("  bbpk fast reject: key 0 packed %llu, converts %llu, rejected in the hook %llu; key 1 packed %llu, converts %llu, "
             "rejected in the hook %llu\n",
             (unsigned long long)got[0].packed, (unsigned long long)got[0].converts, (unsigned long long)got[0].hooked,
             (unsigned long long)got[1].packed, (unsigned long long)got[1].converts, (unsigned long long)got[1].hooked);
      Check(got[0].packed == 3 && got[1].packed == 3 && got[0].converts == got[1].converts && got[0].img == stock &&
                got[1].img == stock && got[0].hooked == 3 && got[1].hooked == 0,
            "bbpk fast reject: key 0 and key 1 pack the same 3 draws among rejected ones, each picture stock's; at key 1 no "
            "rejected draw takes the hook");
    }
    // R2: the periodic check (budget spent) rotates over the pass's records: the third record's turn checks the third
    // draw, not the pass's first packed draw again
    {
      const int savedChecked = g_argsChecked[0][KIndex(16)];
      g_argsChecked[0][KIndex(16)] = kArgsChecks;
      g_lastCheckFrame[0] = frame - kArgsCheckEvery;
      g_checkSeq[0] = 2;
      g_lastCheckedRec[0] = -1;
      three(frame++, nullptr, false);
      const bool third = g_lastCheckedRec[0] == 2 && g_checkSeq[0] == 3;
      g_lastCheckFrame[0] = frame - kArgsCheckEvery;
      g_lastCheckedRec[0] = -1;
      three(frame++, nullptr, false);
      const bool wrapped = g_lastCheckedRec[0] == 0 && g_checkSeq[0] == 4;
      for (int k = 0; k < 20 && !g_argChecks.empty(); ++k) {
        gpttest::WaitGpuIdle(r.w.d, r.w.c);
        vbsp::FrameStep(r.w.c, r.w.d, 9400 + k);
      }
      g_argsChecked[0][KIndex(16)] = savedChecked;
      Check(third && wrapped, "bbpk R2: the periodic argument check rotates over the pass's records");
    }
    // DCS rewrites a record after the pass's first billboard draw: the per-draw argument check catches it
    for (int k = 0; k < 20 && !g_argChecks.empty(); ++k) {
      gpttest::WaitGpuIdle(r.w.d, r.w.c);
      vbsp::FrameStep(r.w.c, r.w.d, 9500 + k);
    }
    const uint64_t f0 = g_argsFail.load();
    g_argsChecked[0][KIndex(16)] = 0;
    g_lastCheckFrame[0] = 0;
    three(frame++, nullptr, true);
    for (int k = 0; k < 20 && !g_argChecks.empty(); ++k) {
      gpttest::WaitGpuIdle(r.w.d, r.w.c);
      vbsp::FrameStep(r.w.c, r.w.d, 9600 + k);
    }
    printf("  bbpk v2: args fail +%llu ok %llu\n", static_cast<unsigned long long>(g_argsFail.load() - f0), static_cast<unsigned long long>(g_argsOk.load()));
    Check(g_argsFail.load() == f0 + 1, "bbpk v2: a record rewritten after the pass's conversion: the argument check says FAIL");
    const uint32_t a3[15] = {18, 37, 0, 0, 0, 18, 37, 0, 0, 0, 18, 37, 0, 0, 0};
    r.w.c->UpdateSubresource(r.args3, 0, nullptr, a3, 0, 0);
    // release: the FAIL latches packing off for the session; the next frames are DCS's own draws (spread), stock image
    {
      const uint64_t p1 = c_packed.load(), s1 = vbsp::c_drawsSpread.load();
      std::vector<std::vector<uint8_t>> after;
      three(frame++, &after, false);
      Check(g_off.load() == kOffArgs && c_packed.load() == p1 && vbsp::c_drawsSpread.load() == s1 + 3 && after == stock,
            "bbpk: after an argument FAIL packing is latched off: the next draws are spread only, byte-identical to stock");
      g_off = kOffNone;  // (the rest of the tests pack again)
      vbsp::g_disabled = false;
    }
  }
  // v3: the varyhouse-like VS with the billboard IA state: probed, no match, its draws counted as not-candidate, picture
  // stock, never packed
  {
    r.SetN(37);
    vbsp::g_stride = 0, vbsp::g_packK = 0;
    const std::vector<uint8_t> stock = Frame(r, pass, frame++, r.house, nullptr);
    vbsp::g_stride = 256, vbsp::g_packK = 16;
    const uint64_t p0 = c_packed.load(), nm0 = c_stockNoMatch.load();
    std::vector<uint8_t> img;
    for (int t = 0; t < 12; ++t) img = Frame(r, pass, frame++, r.house, nullptr);
    Check(VsState(r.house, nullptr) == 3 && c_packed.load() == p0 && c_stockNoMatch.load() > nm0 && img == stock,
          "bbpk v3: a varyhouse-like VS (vertex id + instance id only) at a billboard-shaped draw: no match, counted "
          "not-candidate, never packed, picture stock");
  }
  // v3: DCS makes new pass objects over time (live v2: after a view switch every billboard draw of the new view stayed
  // unpacked, the pass table full): 600 one-frame pass objects, then the real pass still converts and packs
  {
    r.SetN(37);
    vbsp::g_stride = 256, vbsp::g_packK = 16;
    std::vector<vbsptest::FakePass> churn(600, vbsptest::FakePass{&vbsptest::g_vt[0], 11, "GBufferPass"});
    for (vbsptest::FakePass& fp : churn) {
      eshd::g_passLabel[&fp] = "GBufferPassData:GBufferPass";
      eshd::g_passSsao[&fp] = false;
      ptiming::g_execFrame = frame++;
      eshd::OnBoundaryBody(&fp, true, 0);
      eshd::OnBoundaryBody(&fp, false, 0);
    }
    const uint64_t p0 = c_packed.load(), full0 = c_psFull.load();
    std::vector<uint8_t> img;
    for (int t = 0; t < 3; ++t) img = Frame(r, pass, frame++, r.right, nullptr);
    vbsp::g_packK = 0;
    const std::vector<uint8_t> stock = Frame(r, pass, frame++, r.right, nullptr);
    Check(c_packed.load() >= p0 + 2 && c_psFull.load() == full0 && g_ps.size() <= kMaxPs && img == stock,
          "bbpk v3: after 600 one-frame pass objects the pass table recycles stale entries; the real pass converts and "
          "packs again (byte-identical)");
    for (vbsptest::FakePass& fp : churn) eshd::g_passLabel.erase(&fp), eshd::g_passSsao.erase(&fp);
    vbsp::g_packK = 16;
  }
  // the no-match diagnostics in the notes
  {
    std::vector<std::string> notes;
    {
      std::lock_guard<std::mutex> lock(vbsp::g_noteMu);
      notes.swap(vbsp::g_notes);
      vbsp::g_notesQueued = 0;
    }
    bool why = false, ctx = false;
    for (const std::string& n : notes) {
      if (n.find(" why: ") != std::string::npos && n.find("closest #") != std::string::npos && n.find("dwords differ") != std::string::npos) why = true;
      if (n.find("bindings at its billboard draw: cb bytes") != std::string::npos && n.find(" t0:") != std::string::npos) ctx = true;
      if (n.find(" why: ") != std::string::npos || n.find("bindings at") != std::string::npos) printf("  %s\n", n.c_str());
    }
    Check(why && ctx, "bbpk v2: a VS without a match logs why (closest candidate, differing dwords, element) and its bindings");
  }
  // release: an argument record the packed draw cannot reproduce (index count 17): the anomaly counter latches packing
  // off for the session within about a second (90 frames); the spread stays
  {
    r.SetN(37);
    vbsp::g_stride = 256, vbsp::g_packK = 16;
    g_off = kOffNone;
    const uint32_t bad[5] = {17, 37, 0, 0, 0};
    for (int t = 0; t < 3; ++t) {  // the pass execution's record known and converted
      ptiming::g_execFrame = frame;
      r.Bind(r.right);
      eshd::OnBoundaryBody(pass, true, 0);
      if (t == 1) r.w.c->UpdateSubresource(r.args, 0, nullptr, bad, 0, 0);
      r.w.c->IASetIndexBuffer(r.ib, DXGI_FORMAT_R32_UINT, 0);
      r.w.c->DrawIndexedInstancedIndirect(r.args, 0);
      eshd::OnBoundaryBody(pass, false, 0);
      r.w.c->Flush();
      vbsp::FrameStep(r.w.c, r.w.d, (frame++) * 10 + 1);
    }
    for (int k = 0; k < 40 && g_off.load() == kOffNone; ++k) {
      gpttest::WaitGpuIdle(r.w.d, r.w.c);
      vbsp::FrameStep(r.w.c, r.w.d, (frame++) * 10 + 1);
    }
    const uint64_t p1 = c_packed.load();
    r.SetN(37);
    vbsp::g_packK = 0;
    const std::vector<uint8_t> stock = Frame(r, pass, frame++, r.right, nullptr);
    vbsp::g_packK = 16;
    const std::vector<uint8_t> img = Frame(r, pass, frame++, r.right, nullptr);
    Check(g_off.load() == kOffAnomaly && g_anomalies.load() > 0 && c_packed.load() == p1 && img == stock,
          "bbpk: an anomaly (index count 17) latches packing off; the next draws are DCS's own (spread), picture stock");
  }
  // release: a fault inside the draw hook during a replay or a packed draw: Abort puts DCS's VS / VB / IB back and
  // latches packing off
  {
    r.Bind(r.other);
    ID3D11Buffer* none = nullptr;
    const UINT z = 0;
    r.w.c->IASetVertexBuffers(0, 1, &none, &z, &z);
    r.w.c->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);
    g_off = kOffNone;
    g_probeRestore = {true, r.right, r.vb, 72, 0, r.ib, DXGI_FORMAT_R32_UINT, 0};
    vbsp::g_rt.argsOverride = r.args3;
    vbsp::DrawAbort(r.w.c);
    ID3D11VertexShader* nv = nullptr;
    r.w.c->VSGetShader(&nv, nullptr, nullptr);
    ID3D11Buffer* b = nullptr;
    UINT st = 0, of = 0;
    r.w.c->IAGetVertexBuffers(0, 1, &b, &st, &of);
    ID3D11Buffer* i = nullptr;
    DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN;
    UINT io = 1;
    r.w.c->IAGetIndexBuffer(&i, &f, &io);
    Check(nv == r.right && b == r.vb && st == 72 && i == r.ib && f == DXGI_FORMAT_R32_UINT && !vbsp::g_rt.argsOverride &&
              !g_probeRestore.active && g_off.load() == kOffFault && !vbsp::g_rt.pending,
          "bbpk: a fault's abort puts DCS's VS, VB and IB back, drops our argument slot, latches packing off");
    Rel(nv), Rel(b), Rel(i);
    g_off = kOffNone;
    // ... and DCS's list count view when the fault hits a replay with the raised count bound in its place
    r.Bind(r.right);
    r.srv[2]->AddRef();  // the reference BindFillCounts holds
    g_probeRestore = {true, r.right, r.vb, 72, 0, r.ib, DXGI_FORMAT_R32_UINT, 0, 2, r.srv[2], true};
    ID3D11ShaderResourceView* swapped = r.srv[0];
    r.w.c->VSSetShaderResources(2, 1, &swapped);
    vbsp::DrawAbort(r.w.c);
    ID3D11ShaderResourceView* sv = nullptr;
    r.w.c->VSGetShaderResources(2, 1, &sv);
    Check(sv == r.srv[2] && g_probeRestore.cntSlot == -1 && !g_probeRestore.cntSrv && g_off.load() == kOffFault,
          "bbpk: a fault's abort during a replay with the raised count puts DCS's count view back");
    Rel(sv);
    g_off = kOffNone;
  }
  // the summary tail
  {
    vbsp::Window w;
    w.frames = 10, w.drawsSeen = 10;
    w.packK = 16;
    TakeWindow(w);
    const std::string t = vbsp::PackTail(w);
    Check(t.find(" | pack K=16 packed=") == 0 && t.find("identified=1 no-match=2") != std::string::npos &&
              vbsp::SummaryLine(w).find(" | pack K=16 packed=") != std::string::npos &&
              t.find("| args-new=") != std::string::npos && t.find("prep_ms=") != std::string::npos &&
              t.find("| instances=") != std::string::npos && t.find("max-N=") != std::string::npos &&
              t.find("| not-candidate=") != std::string::npos && t.find("| pass table live=") != std::string::npos &&
              t.find("candidates=2") != std::string::npos && t.find("args check ok=") != std::string::npos,
          ("bbpk: summary tail: " + t).c_str());
  }
  // mission event: meshes dropped, identities kept
  vbsp::g_resetReq = true;
  vbsp::FrameStep(r.w.c, r.w.d, 99999);
  Check(g_meshes_.empty() && FindVs(r.right) >= 0, "bbpk: a cache reset drops the packed meshes, keeps the VS identities");

  vbsp::g_stride = 0, vbsp::g_packK = 0;
  vbsp::ReleaseAll();
  Check(g_nCands.load() == 0 && g_vs.empty() && !g_ringReady.load(), "bbpk: ReleaseAll frees candidates, identities, ring");
  vbsp::g_resetReq = false;
  if (eshd::g_tiny) eshd::g_tiny->Release(), eshd::g_tiny = nullptr;
  eshd::g_passLabel.erase(pass), eshd::g_passSsao.erase(pass);
  eshd::g_ctx = savedCtx, eshd::g_dev = savedDev;
  ptiming::g_topTid = savedTop;
  ptiming::g_execFrame = savedFrame;
  g_quadFrame = savedQuad;
}
// Candidates that agree on some draws (2026-12-17): until 0.7.6 the first equal one in list order was taken. `twin` is
// the right shader but for the trees whose record is past 100; list `near` has none of them, list `all` does.
void TieTests() {
  Rig r;
  std::string twinSrc = kVsFmt;
  const size_t at = twinSrc.find("^ SALT)");
  // (live instances only, as DCS's variants with and without the sway in the motion vectors: a collapsed instance has
  // no record data in DCS's shader)
  twinSrc.replace(at, 7, "^ SALT ^ (d.w > 100 && id < instancer2_countsBuffer[0] ? 1u : 0u))");
  const std::vector<uint8_t> twin = Compile(twinSrc.c_str(), "vs_5_0", "0x1234u"), old = Compile(kVsFmt, "vs_4_1", "0x1234u");
  if (twin.empty() || !r.Make()) {
    QvSkip("bbpk: WARP or the compiler not available: tie tests\n");
    return;
  }
  Check(!old.empty() && old != r.vsRight && CodeKey(old) == CodeKey(r.vsRight) && !CodeKey(old).empty(),
        "bbpk tie: the vs_4_1 and the vs_5_0 build of one source are the same code");
  Check(CodeKey(r.vsDecoy) != CodeKey(r.vsRight) && CodeKey(twin) != CodeKey(r.vsRight) && CodeKey({1, 2, 3}).empty(),
        "bbpk tie: another constant or another instruction is another code; junk has none");
  {
    uint32_t v[12] = {0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0};
    const bool w0 = AnyTree(v, 12, 4, 0);
    v[3] = v[7] = v[11] = 0x3f800000u;
    const bool there = AnyTree(v, 12, 4, 0);
    v[8] = v[4], v[9] = v[5];
    const bool line = AnyTree(v, 12, 4, 0);
    v[8] = 7, v[9] = 0x7fc00000u;
    Check(!w0 && there && !line && !AnyTree(v, 12, 4, 0) && !AnyTree(v, 12, 4, -1),
          "bbpk tie: a collapsed, a one-point or a NaN triangle is no tree");
  }
  // the right shader with one output more (DCS's: TEXCOORD12 of speedtree5.1, not in other variants)
  std::string moreSrc = kVsFmt;
  moreSrc.replace(moreSrc.find("uint4 h : H; }"), 14, "uint4 h : H; float2 m : M; }");
  moreSrc.replace(moreSrc.find("  return o;"), 11, "  o.m = float2(0, d.z);\n  return o;");
  const std::vector<uint8_t> more = Compile(moreSrc.c_str(), "vs_5_0", "0x1234u");
  {
    std::vector<SigElem> sg;
    const bool read = ReadSig(more.data(), more.size(), FourCC('O', 'S', 'G', 'N'), sg);
    const OutMask m = OutputsOf(sg);
    const uint32_t x[20] = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 5};
    const OutMask seen = OutputsSeen(x, 20, m);
    Check(read && m.count() == 10 && m[9] && seen.count() == 1 && seen[9], "bbpk tie: the outputs written, and those seen to vary");
  }
  ID3D11VertexShader *twinVs = nullptr, *moreVs = nullptr;
  r.w.d->CreateVertexShader(twin.data(), twin.size(), nullptr, &twinVs);
  r.w.d->CreateVertexShader(more.data(), more.size(), nullptr, &moreVs);
  ID3D11DeviceContext* const savedCtx = eshd::g_ctx;
  ID3D11Device* const savedDev = eshd::g_dev;
  const DWORD savedTop = ptiming::g_topTid.load();
  const uint64_t savedFrame = ptiming::g_execFrame.load(), savedQuad = g_quadFrame.load();
  g_quadFrame = 1;
  eshd::g_ctx = r.w.c, eshd::g_dev = r.w.d;
  for (int k = 0; k < eshd::kDkCount; ++k) eshd::g_slot[k] = DcsQv_ContextSlot(eshd::kDkNames[k]);
  eshd::g_stopping = false, eshd::g_fault = false;
  ptiming::g_topTid = GetCurrentThreadId();
  vbsptest::FakePass gb{&vbsptest::g_vt[0], 11, "GBufferPass"};
  void* pass = &gb;
  eshd::g_passLabel[pass] = "GBufferPassData:GBufferPass";
  eshd::g_passSsao[pass] = false;
  uint32_t all[128], near_[128];
  for (int i = 0; i < 128; ++i) all[i] = static_cast<uint32_t>((i * 37 + 11) % 128), near_[i] = static_cast<uint32_t>(i % 64);
  uint64_t frame = 50000;
  // `frames` frames of DCS's shader `vs` over a list: every picture is compared with the stock one; packed draws
  const auto run = [&](ID3D11VertexShader* vs, const uint32_t* list, uint32_t n, int frames, bool* equal) {
    r.SetN(n);
    r.w.c->UpdateSubresource(r.lst, 0, nullptr, list, 0, 0);
    vbsp::g_stride = 0, vbsp::g_packK = 0;
    const std::vector<uint8_t> stock = Frame(r, pass, frame++, vs, nullptr);
    vbsp::g_stride = 256, vbsp::g_packK = 16;
    const uint64_t p0 = c_packed.load();
    for (int i = 0; i < frames; ++i) {
      if (Frame(r, pass, frame++, vs, nullptr) != stock) *equal = false;
      Sleep(1);
    }
    return c_packed.load() - p0;
  };
  const auto reset = [&](const std::vector<std::vector<uint8_t>>& c) {
    vbsp::g_stride = 0, vbsp::g_packK = 0;
    vbsp::g_disabled = false, vbsp::g_resetReq = false;
    vbsp::ReleaseAll();
    vbsp::g_passes = 1, vbsp::g_timing = 0;
    return InjectCandidates(r.w.d, c, {16});
  };
  std::vector<std::vector<uint8_t>> many(34, r.vsDecoy);
  many[0] = twin, many[33] = r.vsRight;  // the right one in the second batch
  struct Case {
    const char* what;
    std::vector<std::vector<uint8_t>> cands;
    ID3D11VertexShader* own;
    int right;
  } cases[] = {{"the wrong one first", {twin, r.vsRight, r.vsDecoy}, r.right, 1},
               {"the wrong one last", {r.vsRight, twin}, r.right, 0},
               {"the other shader DCS's, the wrong one first", {r.vsRight, twin}, twinVs, 1},
               {"the wrong one first, the right one in the next batch", many, r.right, 33}};
  for (Case& k : cases) {
    bool ok = reset(k.cands), equal = true;
    const uint64_t tied = run(k.own, near_, 64, 80, &equal);
    int cand = -2;
    int st = VsState(k.own, &cand);
    Check(ok && equal && !tied && (st == 0 || st == 1) && cand == -1,
          ("bbpk tie: " + std::string(k.what) + ": equal on every tree so far: none taken, DCS draws itself, picture stock").c_str());
    const uint64_t packed = run(k.own, all, 64, 80, &equal);
    st = VsState(k.own, &cand);
    const uint64_t later = run(k.own, near_, 64, 3, &equal);
    if (!(packed && st == 2 && cand == k.right)) printf("  packed %llu state %d cand %d\n", static_cast<unsigned long long>(packed), st, cand);
    Check(packed && later == 3 && st == 2 && cand == k.right && equal,
          ("bbpk tie: " + std::string(k.what) + ": told apart on other trees: DCS's own taken, picture equal").c_str());
  }
  {  // two builds of the same code: not a tie
    bool ok = !old.empty() && reset({old, r.vsRight}), equal = true;
    Check(ok && run(r.right, near_, 64, 40, &equal) && VsState(r.right, nullptr) == 2 && equal,
          "bbpk tie: two builds of the same code are one candidate: packed, picture equal");
  }
  {  // a candidate with fewer outputs than DCS's shader streams the same of those it has
    bool ok = reset({r.vsRight, more}), equal = true;
    const uint64_t n = run(moreVs, near_, 64, 40, &equal);
    int cand = -2;
    Check(ok && n && VsState(moreVs, &cand) == 2 && cand == 1 && equal,
          "bbpk tie: a candidate without an output DCS's shader writes is not taken, though all it has is equal");
    ok = reset({more, r.vsRight}), equal = true;
    const uint64_t k = run(r.right, near_, 64, 40, &equal);
    Check(ok && k && VsState(r.right, &cand) == 2 && cand == 1 && equal, "bbpk tie: ... nor one with an output more than DCS's");
  }
  {  // DCS's own shader not among the candidates: a near one has to hold on several draws
    bool ok = reset({twin}), equal = true;
    const uint64_t none = run(r.right, near_, 64, 12, &equal);
    run(r.right, all, 64, 60, &equal);
    Check(ok && !none && VsState(r.right, nullptr) == 3 && equal, "bbpk tie: the only candidate, equal on one draw, is not taken on it; other trees prove it wrong");
  }
  {  // a candidate without its patched shader may be DCS's
    bool ok = reset({r.vsRight, twin}), equal = true;
    if (ID3D11VertexShader* p = g_cands[0]->vs[KIndex(16)].exchange(nullptr)) p->Release();
    const uint64_t none = run(r.right, near_, 64, 60, &equal);
    Check(ok && !none && VsState(r.right, nullptr) == 3 && equal, "bbpk tie: a candidate that could not be compared: the other one is not taken");
  }
  {  // a draw without trees proves nothing (the raised count off: the plain rounds alone)
    g_fillOn = false;
    bool ok = reset({twin}), equal = true;
    const uint64_t none = run(r.right, near_, 0, 60, &equal);
    const int before = VsState(r.right, nullptr);
    run(r.right, all, 64, 60, &equal);
    g_fillOn = true;
    Check(ok && !none && (before == 0 || before == 1) && VsState(r.right, nullptr) == 3 && equal,
          "bbpk tie: one candidate, draws without trees: not taken on them; the first trees prove it wrong");
  }
  {  // the same with the raised count: proven wrong on DCS's own list while DCS's draws stay empty
    bool ok = reset({twin}), equal = true;
    const uint64_t none = run(r.right, all, 0, 60, &equal);
    const int st = VsState(r.right, nullptr);
    const uint64_t later = run(r.right, all, 64, 20, &equal);
    Check(ok && !none && !later && st == 3 && equal,
          "bbpk tie: one candidate, draws without trees: the raised count proves it wrong before any tree is drawn");
  }
  // Iraq 2026-12-17 (Q82): DCS's grass shader's draws all empty (its count 0) on the ramp, its two variants equal on
  // collapsed instances: 64 rounds without a tree, never settled. Fixture: the twin differs from DCS's on records 100+
  // only, which DCS's list holds; DCS's count 0 on every draw.
  {
    g_fillOn = false;
    bool ok = !old.empty() && reset({twin, r.vsRight, old}), equal = true;
    const uint64_t none = run(r.right, all, 0, 760, &equal);
    const int i = FindVs(r.right);
    const VsEntry v = i >= 0 ? g_vs[i] : VsEntry{};
    g_fillOn = true;
    printf("  bbpk tie (12-17 case, raised count off): state %d, %d rounds, %d proofs, draws %d with instances, %d empty\n",
           v.state, v.rounds, v.proofs, v.liveDraws, v.emptyDraws);
    Check(ok && i >= 0 && !none && v.state != 2 && v.cand == -1 && v.rounds >= kTieRounds && !v.proofs && !v.liveDraws &&
              v.emptyDraws >= kTieRounds && equal,
          "bbpk tie: 12-17 case reproduced: DCS's draws all empty, 64 rounds and more, never settled, DCS draws itself");
  }
  {
    bool ok = !old.empty() && reset({twin, r.vsRight, old}), equal = true;
    const uint64_t none = run(r.right, all, 0, 120, &equal);
    const int i = FindVs(r.right);
    const VsEntry v = i >= 0 ? g_vs[i] : VsEntry{};
    printf("  bbpk tie (12-17 case): state %d, %d rounds, %d proofs, %d raised rounds (%d with trees), draws %d with "
           "instances, %d empty, next round's candidates %zu\n", v.state, v.rounds, v.proofs, v.fillRounds, v.fillProofs,
           v.liveDraws, v.emptyDraws, v.todo.size());
    const bool twinOut = std::find(v.todo.begin(), v.todo.end(), 0) == v.todo.end() && !v.todo.empty();
    Check(ok && i >= 0 && !none && v.state != 2 && v.fillProofs >= 1 && !v.proofs && twinOut && !v.liveDraws && equal,
          "bbpk tie: 12-17 case: the raised count drops the other variant while DCS's draws stay empty; nothing taken on "
          "it (no proof from a raised round)");
    const uint64_t packed = run(r.right, all, 64, 60, &equal);
    int cand = -2;
    const int st1 = VsState(r.right, &cand);
    Check(packed > 0 && st1 == 2 && cand == 1 && equal,
          "bbpk tie: 12-17 case: then trees in DCS's draws: DCS's own taken after three of them, packed, picture equal");
    ok = reset({r.vsRight, twin});
    equal = true;
    const uint64_t none2 = run(twinVs, all, 0, 120, &equal);
    const int st0 = VsState(twinVs, nullptr);
    const uint64_t packed2 = run(twinVs, all, 64, 60, &equal);
    const int st = VsState(twinVs, &cand);
    Check(ok && !none2 && st0 != 2 && st == 2 && cand == 1 && packed2 > 0 && equal,
          "bbpk tie: 12-17 case, the other variant DCS's: that one taken, never the first in the list; picture equal");
  }
  {  // review 2026-12-21: DCS's own shader not among the candidates, a near one equal on every raised round: never taken
     // on them; the first of DCS's draws with trees proves it wrong, picture stock throughout
    bool ok = reset({twin}), equal = true;
    const uint64_t none = run(r.right, near_, 0, 120, &equal);
    const int st0 = VsState(r.right, nullptr);
    const uint64_t later = run(r.right, all, 64, 60, &equal);
    const int st = VsState(r.right, nullptr);
    Check(ok && !none && st0 != 2 && !later && st == 3 && equal,
          "bbpk tie: DCS's own not a candidate, a near one equal on raised rounds: not taken; DCS's trees prove it wrong");
  }
  {  // both variants, raised rounds that never tell them apart (list records 0-63): neither taken
    bool ok = reset({twin, r.vsRight}), equal = true;
    const uint64_t none = run(r.right, near_, 0, 120, &equal);
    int cand = -2;
    const int st = VsState(r.right, &cand);
    Check(ok && !none && st != 2 && cand == -1 && equal, "bbpk tie: both variants equal on every raised round: neither taken");
  }
  {  // the raised count is bound for the replay only: DCS's own count view is back at its slot after each probe
    bool ok = reset({twin, r.vsRight});
    r.SetN(0);
    r.w.c->UpdateSubresource(r.lst, 0, nullptr, all, 0, 0);
    vbsp::g_stride = 256, vbsp::g_packK = 16;
    bool back = true;
    int raised = 0;
    for (int f = 0; f < 40; ++f) {
      ptiming::g_execFrame = frame++;
      r.Bind(r.right);
      eshd::OnBoundaryBody(pass, true, 0);
      r.w.c->DrawIndexedInstancedIndirect(r.args, 0);
      raised += g_probe.live && g_probe.fill;
      ID3D11ShaderResourceView* sr[3] = {};
      r.w.c->VSGetShaderResources(0, 3, sr);
      back = back && sr[0] == r.srv[0] && sr[1] == r.srv[1] && sr[2] == r.srv[2] && g_probeRestore.cntSlot == -1 &&
             !g_probeRestore.cntSrv;
      for (ID3D11ShaderResourceView* x : sr) Rel(x);
      eshd::OnBoundaryBody(pass, false, 0);
      r.Read();
      r.w.c->Flush();
      vbsp::FrameStep(r.w.c, r.w.d, frame * 10 + 1);
    }
    Check(ok && back && raised > 0, "bbpk tie: DCS's count view bound again after each replay with the raised count");
  }
  {  // where DCS's count is: the candidate's resource names
    const std::vector<uint8_t> house = Compile(kVsHouse, "vs_5_0"), noVid = Compile(kVsNoVid, "vs_5_0");
    // another name with "counts", the name on a float buffer, the name on a structured buffer: not DCS's list count
    const char* const others[] = {
        "Buffer<uint> lodCounts : register(t5); Buffer<uint> instanceLimit : register(t7);\n"
        "float4 main(uint i : SV_InstanceID, uint v : SV_VertexID) : SV_Position { return lodCounts[i] + instanceLimit[i] + v; }",
        "Buffer<float> instancer2_countsBuffer : register(t7);\n"
        "float4 main(uint i : SV_InstanceID) : SV_Position { return instancer2_countsBuffer[i]; }",
        "StructuredBuffer<uint> instancer2_countsBuffer : register(t7);\n"
        "float4 main(uint i : SV_InstanceID) : SV_Position { return instancer2_countsBuffer[i]; }"};
    bool refused = true;
    for (const char* src : others) {
      const std::vector<uint8_t> b = Compile(src, "vs_5_0");
      refused = refused && !b.empty() && CountsSlot(b.data(), b.size()) == -1;
    }
    Check(CountsSlot(r.vsRight.data(), r.vsRight.size()) == 2 && CountsSlot(old.data(), old.size()) == 2 &&
              CountsSlot(house.data(), house.size()) == 2 && CountsSlot(noVid.data(), noVid.size()) == -1 &&
              CountsSlot(noVid.data(), 16) == -1 && refused,
          "bbpk tie: DCS's count slot: instancer2_countsBuffer, a Buffer<uint> (vs_4_1 and vs_5_0); another name, type or "
          "dimension, none, or no RDEF: -1");
  }
  {  // the draws to compare on
    VsEntry v;
    const int a = 0, b = 0;
    bool ok = FreshDraw(v, &a, 0, 100) && FreshDraw(v, &a, 0, 100);  // the first round: any draw
    v.rounds = 1;
    ok = ok && !FreshDraw(v, &a, 0, 101) && FreshDraw(v, &a, 20, 101) && FreshDraw(v, &b, 0, 102) && !FreshDraw(v, &b, 0, 103) &&
         FreshDraw(v, &a, 0, 100 + kTieFrames) && !FreshDraw(v, &a, 0, 101 + kTieFrames);
    v.rounds = kTieRounds;
    ok = ok && !FreshDraw(v, &a, 40, 102 + kTieFrames) && FreshDraw(v, &a, 40, 100 + 2 * kTieFrames) &&
         !FreshDraw(v, &a, 60, 99 + 2 * kTieFrames + kTieSlow) && FreshDraw(v, &a, 60, 100 + 2 * kTieFrames + kTieSlow);
    Check(ok, "bbpk tie: another draw each round, the same again after 10 frames; after 64 rounds one per 60 frames");
  }
  vbsp::g_stride = 0, vbsp::g_packK = 0;
  vbsp::ReleaseAll();
  if (twinVs) twinVs->Release();
  if (moreVs) moreVs->Release();
  if (eshd::g_tiny) eshd::g_tiny->Release(), eshd::g_tiny = nullptr;
  eshd::g_passLabel.erase(pass), eshd::g_passSsao.erase(pass);
  eshd::g_ctx = savedCtx, eshd::g_dev = savedDev;
  ptiming::g_topTid = savedTop;
  ptiming::g_execFrame = savedFrame;
  g_quadFrame = savedQuad;
}
// The live build path on DCS's own shader cache (shader_source_test.h: the live one, QV_META2_DIR or the shipped map
// caches): the scan, the stream-output GS of every candidate and the patched VS for K 16, created on WARP (what the
// payload's build thread does on DCS's device).
struct RealScan {
  int cands = 0, patched = 0;
  ULONGLONG ms = 0;
  bool ok = false;
};
RealScan ScanReal(ID3D11Device* d, bool flat) {
  RealScan r;
  const ULONGLONG t0 = GetTickCount64();
  Scan(d, flat);
  BuildK(d, 16);
  r.ms = GetTickCount64() - t0;
  r.cands = NCands(flat);
  for (int i = 0; i < r.cands; ++i) r.patched += Cands(flat)[i]->vs[KIndex(16)].load() != nullptr;
  r.ok = flat ? g_fscan.speedtree > 0 && r.cands > 0 && r.patched == r.cands && g_fkReady[KIndex(16)].load() && g_fscan.psPrimId == 0 &&
                    !g_flatPrimId.load() && g_off.load() == kOffNone
              : g_scan.speedtree > 0 && r.cands > 0 && r.patched == r.cands && g_cs[KIndex(16)].load() && g_ringReady.load() &&
                    g_scan.psPrimId == 0;
  return r;
}
// The folders Scan reads for a source: the shipped caches as the payload reads them, beside the live folder; a folder
// source alone; none: the live folder.
void UseSource(const shsrc::Source* s) {
  const std::wstring live = shsrc::LiveDir();
  g_metaDir = s && !s->shipped ? s->dirs[0] : live.empty() ? L"none" : live;
  g_installRoot = s && s->shipped ? dcsinstall::Root() : std::wstring();
}
void PrintWorkerLines(bool print) {
  std::vector<std::string> lines;
  {
    std::lock_guard<std::mutex> lock(g_logMu);
    lines.swap(g_workerLines);
  }
  if (print)
    for (const std::string& l : lines) printf("  %s\n", l.c_str());
}
// Negative control of RealCacheTest: the same checks on one real DCS file of the wrong kind. The flat shadow file alone
// must fail the G-buffer check and pass the flat one; the G-buffer file alone the other way round.
void RealCacheWrongPick(ID3D11Device* d, const std::vector<shsrc::Source>& from) {
  const std::wstring tree = shsrc::Find(from, shsrc::IsTree), shadow = shsrc::Find(from, shsrc::IsTreeShadow);
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring dir = std::wstring(tmp) + L"qv_bbpk_wrong_" + std::to_wstring(GetCurrentProcessId()), file = dir + L"\\pick.meta2";
  CreateDirectoryW(dir.c_str(), nullptr);
  bool got[2][2] = {}, copied = true;
  for (int i = 0; i < 2; ++i) {
    copied = CopyFileW((i ? shadow : tree).c_str(), file.c_str(), FALSE) && copied;
    for (int flat = 0; flat < 2; ++flat) {
      vbsp::ReleaseAll();
      g_metaDir = dir;
      got[i][flat] = ScanReal(d, flat != 0).ok;
    }
    SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(file.c_str());
  }
  RemoveDirectoryW(dir.c_str());
  PrintWorkerLines(false);
  printf("  bbpk: wrong pick: tree file: G-buffer check %d, flat check %d; tree shadow file: %d, %d\n", got[0][0], got[0][1], got[1][0], got[1][1]);
  Check(copied && got[0][0] && !got[0][1] && !got[1][0] && got[1][1],
        "bbpk: negative control: the real cache checks fail on a DCS file of the wrong kind (a tree shadow file for the "
        "G-buffer set, a G-buffer file for the flat set) and pass on the right one");
}
void RealCacheTest() {
  const std::vector<shsrc::Source> all = shsrc::Sources();
  const shsrc::Source* src = nullptr;  // the first source with both tree sets
  for (const shsrc::Source& s : all)
    if (!src && !shsrc::Find({s}, shsrc::IsTree).empty() && !shsrc::Find({s}, shsrc::IsTreeShadow).empty()) src = &s;
  bool shipped = false;
  for (const shsrc::Source& s : all) shipped = shipped || s.shipped;
  if (!src && !shipped) {  // DCS's own caches have them all: none known there is a fault, a Saved Games cache may lack them
    QvSkip("bbpk: no DCS shader cache with the tree shaders on this PC: real cache build test\n");
    return;
  }
  estest::Warp w;
  if (!w.Make()) {
    QvSkip("bbpk: WARP not available: real cache build test\n");
    return;
  }
  printf("  bbpk: real cache test reads: %s\n", src ? src->name.c_str() : "Saved Games metashaders2 (no source has the tree shaders)");
  vbsp::ReleaseAll();
  UseSource(src);
  const RealScan r = ScanReal(w.d, false);
  PrintWorkerLines(true);
  printf("  bbpk: real cache: %d candidates, %d patched for K16, %llu ms (scan + build on WARP)\n", r.cands, r.patched,
         static_cast<unsigned long long>(r.ms));
  Check(r.ok,
        "bbpk: this PC's DCS cache: speedtree candidates found, every one patched and created for K 16 with its "
        "stream-output GS; no speedtree PS reads SV_PrimitiveID");
  // every candidate: CountsSlot's slot is the buffer its code compares SV_InstanceID with (a load from it, then uge
  // against v1.x); the Iraq grass shader with motion: t7
  int withCount = 0, iraq = -1;
  for (int i = 0; i < r.cands; ++i) {
    const Cand& cd = *g_cands[i];
    const std::string a = Disasm(cd.blob);
    std::vector<std::string> ln;
    for (size_t q = 0, e; q < a.size(); q = e + 1) {
      e = a.find('\n', q);
      if (e == std::string::npos) e = a.size();
      const size_t t = a.find_first_not_of(' ', q);
      ln.push_back(t < e ? a.substr(t, e - t) : std::string());
    }
    const std::string from = ", t" + std::to_string(cd.cntSlot) + ".";
    size_t at = std::string::npos;
    for (size_t k = 0; cd.cntSlot >= 0 && k < ln.size() && at == std::string::npos; ++k) {
      if (ln[k].compare(0, 2, "ld") || ln[k].find(from) == std::string::npos) continue;
      const size_t rp = ln[k].find(" r");
      if (rp == std::string::npos) continue;
      const std::string reg = ln[k].substr(rp + 1, ln[k].find(',', rp) - rp - 1);  // "r1.x"
      for (size_t j = k + 1; j < ln.size() && j <= k + 8; ++j)
        if ((!ln[j].compare(0, 4, "uge ") || !ln[j].compare(0, 4, "ult ")) && ln[j].find("v1.x") != std::string::npos &&
            ln[j].find(reg) != std::string::npos)
          at = k;
    }
    withCount += at != std::string::npos;
    if (cd.where.size() >= 46 && cd.where.compare(cd.where.size() - 46, 46, "8c810fbeb8292b22a9b13c7ac01018b6.meta2 @237995") == 0)
      iraq = cd.cntSlot;
  }
  printf("  bbpk: real cache: %d of %d candidates: the count slot read by name is the buffer compared with SV_InstanceID; "
         "Iraq grass @237995: t%d\n", withCount, r.cands, iraq);
  Check(r.cands > 0 && withCount == r.cands && (iraq == 7 || iraq == -1),
        "bbpk: this PC's DCS cache: every candidate's count slot (CountsSlot) is the list count its code compares the "
        "instance id with; Iraq's grass shader: t7");
  // k16flat: the flat set on the same cache (the speedtree shadow files), as the payload reads it with BillboardPack + 256
  const RealScan f = ScanReal(w.d, true);
  PrintWorkerLines(true);
  printf("  bbpk flat: real cache: %d flat candidates, %d patched for K16, %llu ms\n", f.cands, f.patched,
         static_cast<unsigned long long>(f.ms));
  Check(f.ok,
        "bbpk flat: this PC's DCS cache: speedtree shadow candidates found, every one patched and created for K 16 with "
        "its stream-output GS; no speedtree shadow PS reads SV_PrimitiveID");
  g_installRoot.clear();
  if (src) RealCacheWrongPick(w.d, {*src});
  g_metaDir.clear();
  vbsp::ReleaseAll();
}
// The worker's side: the pack key applied, a refused key taken as 0, a K change a new window.
void ConfigureTests() {
  const uint32_t w0 = vbsp::g_window.load();
  ID3D11Device* const savedDev = eshd::g_dev;
  eshd::g_dev = nullptr;  // no build thread from this test
  vbsp::Configure(256, 1, 1, 5, 21, 16);
  Check(vbsp::g_packK.load() == 16 && vbsp::g_stride.load() == 256 && vbsp::g_window.load() == w0 + 1 && vbsp::Wanted(),
        "bbpk: Configure applies BillboardPack=16 with the spread");
  vbsp::Configure(256, 1, 1, 5, 21, 0);
  Check(vbsp::g_packK.load() == 0 && vbsp::g_window.load() == w0 + 2, "bbpk: BillboardPack 16 -> 0: a new window");
  vbsp::Configure(256, 1, 1, 5, 21, 12);
  Check(vbsp::g_packK.load() == 0, "bbpk: BillboardPack=12 refused: taken as 0");
  StartReportCapture();
  vbsp::Configure(0, 1, 0, 10, 0, 16);
  vbsp::Configure(0, 1, 0, 10, 0, 16);
  const std::string log = StopReportCapture();
  const size_t said = log.find("it needs [D3D] BillboardVbSpread");
  Check(vbsp::g_packK.load() == 0 && !vbsp::Wanted() && said != std::string::npos && log.find("it needs [D3D] BillboardVbSpread", said + 1) == std::string::npos,
        "bbpk: BillboardPack=16 with the spread off: not applied, nothing wanted, said once");
  vbsp::Configure(vbsp::kAppStride, 1, 0, 10, 0, kAppK);
  Check(vbsp::g_packK.load() == kAppK && vbsp::g_stride.load() == vbsp::kAppStride, "bbpk: the app's pair (256, 16) applied");
  vbsp::g_stride = 0, vbsp::g_packK = 0;  // the kill switch off (engine.inc SetEngineOff) and on again within one tick
  vbsp::Configure(vbsp::kAppStride, 1, 0, 10, 0, kAppK);
  Check(vbsp::g_packK.load() == kAppK && vbsp::g_stride.load() == vbsp::kAppStride,
        "bbpk: kill switch off and on within one worker tick: the spread and packing are back on (REVIEW_R1 #11)");
  vbsp::g_disabled = true;
  vbsp::Configure(vbsp::kAppStride, 1, 0, 10, 0, kAppK);
  Check(vbsp::g_packK.load() == 0 && vbsp::g_stride.load() == 0, "bbpk: the spread's fault latch: packing not applied either");
  vbsp::g_disabled = false;
  g_off = kOffArgs;
  vbsp::Configure(vbsp::kAppStride, 1, 0, 10, 0, kAppK);
  Check(vbsp::g_packK.load() == 0 && vbsp::g_stride.load() == vbsp::kAppStride,
        "bbpk: packing latched off (an argument FAIL): not applied; the spread stays");
  g_off = kOffNone;
  vbsp::Configure(0, 1, 0, 10, 0, 0);
  Check(!vbsp::Wanted() && vbsp::g_packK.load() == 0, "bbpk: all keys 0: nothing wanted");
  eshd::g_dev = savedDev;
}
// release: a cache without speedtree shaders (DCS fills it while a mission runs) is read again after a mission event;
// a speedtree PS reading SV_PrimitiveID refuses packing for the session.
void RescanTests() {
  const std::vector<uint8_t> vs = Compile(kVsFmt, "vs_5_0", "0x1234u");
  estest::Warp w;
  if (vs.empty() || !w.Make()) {
    QvSkip("bbpk: compiler or WARP not available: rescan tests\n");
    return;
  }
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring dir = std::wstring(tmp) + L"qv_bbpk_rescan_" + std::to_wstring(GetCurrentProcessId());
  CreateDirectoryW(dir.c_str(), nullptr);
  auto writeFile = [&](const wchar_t* name, const std::vector<uint8_t>& blob) {
    const std::string key = "metashaders/speedtree5.1.fx|transform|USE_3D_AO=1;";
    std::vector<uint8_t> file(4, 0);
    pep::Wr32(file.data(), static_cast<uint32_t>(key.size()));
    file.insert(file.end(), key.begin(), key.end());
    file.insert(file.end(), blob.begin(), blob.end());
    FILE* f = nullptr;
    if (_wfopen_s(&f, (dir + L"\\" + name).c_str(), L"wb") == 0 && f) fwrite(file.data(), 1, file.size(), f), fclose(f);
  };
  auto waitBuilt = [] {
    for (int i = 0; i < 6000 && g_building.load(); ++i) Sleep(10);
  };
  ID3D11Device* const savedDev = eshd::g_dev;
  eshd::g_dev = w.d;
  vbsp::ReleaseAll();
  g_metaDir = dir;
  OnConfigure(16);
  waitBuilt();
  Check(g_scanned.load() && g_nCands.load() == 0 && !g_rescan.load(), "bbpk: an empty cache folder: scanned, no candidate");
  writeFile(L"a.meta2", vs);
  OnConfigure(16);  // no mission event yet: not read again
  waitBuilt();
  Check(g_nCands.load() == 0, "bbpk: no mission event yet: the cache is not read again");
  ReleaseMeshes();  // a mission event
  Check(g_rescan.load(), "bbpk: a mission event after a scan without candidates asks for another read");
  OnConfigure(16);
  waitBuilt();
  Check(g_nCands.load() == 1 && g_kReady[KIndex(16)].load() && g_cands[0]->vs[KIndex(16)].load() && !g_rescan.load(),
        "bbpk: read again after the mission event: the candidate found, patched and built for K 16");
  ReleaseMeshes();  // a mission event with candidates: nothing read again
  Check(!g_rescan.load() && g_nCands.load() == 1, "bbpk: with candidates a mission event reads nothing again");
  // a speedtree PS that reads SV_PrimitiveID in the cache: no candidate, packing latched off (unknown build)
  vbsp::ReleaseAll();
  const std::vector<uint8_t> psPrim = Compile(
      "uint4 main(float4 p : SV_Position, uint id : SV_PrimitiveID) : SV_Target { return uint4(id, 0, 0, 1); }", "ps_5_0");
  if (psPrim.empty() || !PsReadsPrimitiveId(psPrim.data(), psPrim.size())) {
    Check(false, "bbpk: a PS reading SV_PrimitiveID compiles and is recognised");
  } else {
    writeFile(L"b.meta2", psPrim);
    OnConfigure(16);
    waitBuilt();
    WorkerLog();
    Check(g_nCands.load() == 0 && g_off.load() == kOffPrimId && g_scan.psPrimId == 1,
          "bbpk: a speedtree PS reading SV_PrimitiveID: no candidate, packing off for the session (unknown build)");
    ReleaseMeshes();
    Check(!g_rescan.load(), "bbpk: latched off: the cache is not read again");
  }
  vbsp::ReleaseAll();
  g_metaDir.clear();
  DeleteFileW((dir + L"\\a.meta2").c_str());
  DeleteFileW((dir + L"\\b.meta2").c_str());
  RemoveDirectoryW(dir.c_str());
  eshd::g_dev = savedDev;
}

// The cache folders (2026-12-11): DCS loads its terrain shaders, trees included, from the caches each map ships
// (<install>\Mods\terrains\<map>\misc\metacache\base) and writes to Saved Games\DCS\metashaders2 only what it compiles
// itself, so the scan reads both, plus Saved Games\DCS\Mods\terrains' map caches. A temporary tree: shipped only
// (BillboardPackShippedOnly), saved only, all three with the same VS in several folders (dropped by checksum), a key
// past the 16 KB head (read again with 64 KB), the install root from early_shaders.h's ShaderRoot.
void CacheFolderTests() {
  Check(InstallRootFromShaderRoot(L"E:\\Games\\DCSWorld\\Bazar\\shaders\\") == L"E:\\Games\\DCSWorld\\" &&
            InstallRootFromShaderRoot(L"E:\\Games\\DCSWorld\\bazar\\Shaders\\") == L"E:\\Games\\DCSWorld\\" &&
            InstallRootFromShaderRoot(L"").empty() && InstallRootFromShaderRoot(L"Bazar\\shaders\\").empty() &&
            InstallRootFromShaderRoot(L"E:\\Games\\DCSWorld\\Bazar\\").empty(),
        "bbpk cache folders: the install folder is ShaderRoot without Bazar\\shaders\\ (else none)");
  const std::vector<uint8_t> vsA = Compile(kVsFmt, "vs_5_0", "0x1234u"), vsB = Compile(kVsFmt, "vs_5_0", "0x2345u"),
                             vsC = Compile(kVsFmt, "vs_5_0", "0x3456u");
  estest::Warp w;
  if (vsA.empty() || vsB.empty() || vsC.empty() || !w.Make()) {
    QvSkip("bbpk: compiler or WARP not available: cache folder tests\n");
    return;
  }
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring root = std::wstring(tmp) + L"qv_bbpk_dirs_" + std::to_wstring(GetCurrentProcessId());
  const std::wstring saved = root + L"\\saved\\metashaders2", inst = root + L"\\install", savedRoot = root + L"\\saved";
  auto mapDir = [](const std::wstring& r, const wchar_t* map) {
    return r + L"\\Mods\\terrains\\" + map + L"\\misc\\metacache\\base";
  };
  std::vector<std::wstring> dirs = {root, savedRoot, saved, inst, inst + L"\\Mods", inst + L"\\Mods\\terrains"};
  for (const wchar_t* m : {L"MapA", L"MapB", L"NoCache"}) {
    const std::wstring t = inst + L"\\Mods\\terrains\\" + m;
    dirs.push_back(t);
    if (wcscmp(m, L"NoCache")) dirs.push_back(t + L"\\misc"), dirs.push_back(t + L"\\misc\\metacache"), dirs.push_back(mapDir(inst, m));
  }
  for (const wchar_t* d : {L"\\Mods", L"\\Mods\\terrains", L"\\Mods\\terrains\\ModMap", L"\\Mods\\terrains\\ModMap\\misc",
                           L"\\Mods\\terrains\\ModMap\\misc\\metacache"})
    dirs.push_back(savedRoot + d);
  dirs.push_back(mapDir(savedRoot, L"ModMap"));
  for (const std::wstring& d : dirs) CreateDirectoryW(d.c_str(), nullptr);
  std::vector<std::wstring> files;
  // a cache file: [pad zero bytes] key length, key, the blob (the key's offset is 42 in DCS's files; pad moves it)
  auto writeFile = [&](const std::wstring& dir, const wchar_t* name, const std::vector<uint8_t>& blob, size_t pad = 0,
                       const char* fx = "speedtree5.1.fx") {
    const std::string key = std::string("metashaders/terrain/5.1/") + fx + "|transform|USE_3D_AO=1;";
    std::vector<uint8_t> file(pad + 4, 0);
    pep::Wr32(file.data() + pad, static_cast<uint32_t>(key.size()));
    file.insert(file.end(), key.begin(), key.end());
    file.insert(file.end(), blob.begin(), blob.end());
    const std::wstring p = dir + L"\\" + name;
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"wb") == 0 && f) fwrite(file.data(), 1, file.size(), f), fclose(f);
    files.push_back(p);
  };
  // Saved Games: A, and a non-tree file; MapA: A again (a duplicate), and B behind a 20000-byte head; MapB: C and a
  // shadow file (not in the G-buffer set); the Saved Games map mod: C again (a duplicate)
  writeFile(saved, L"s1.meta2", vsA);
  writeFile(saved, L"other.meta2", vsB, 0, "terrain/surface.fx");
  writeFile(mapDir(inst, L"MapA"), L"s1.meta2", vsA);
  writeFile(mapDir(inst, L"MapA"), L"far.meta2", vsB, 20000);
  writeFile(mapDir(inst, L"MapB"), L"c.meta2", vsC);
  writeFile(mapDir(inst, L"MapB"), L"sh.meta2", vsC, 0, "speedtree5.1.shadows.fx");
  writeFile(mapDir(savedRoot, L"ModMap"), L"c.meta2", vsC);
  auto drain = [] {
    std::vector<std::string> lines;
    {
      std::lock_guard<std::mutex> lock(g_logMu);
      lines.swap(g_workerLines);
    }
    return lines;
  };
  auto has = [](const std::vector<std::string>& lines, const char* s) {
    for (const std::string& l : lines)
      if (l.find(s) != std::string::npos) return true;
    return false;
  };
  auto blobs = [] {
    std::vector<std::vector<uint8_t>> v;
    for (int i = 0; i < g_nCands.load(); ++i) v.push_back(g_cands[i]->blob);
    return v;
  };
  vbsp::ReleaseAll();
  drain();
  g_metaDir = saved;

  // saved only (no install folder, as before 2026-12-11): A from Saved Games
  Scan(w.d);
  std::vector<std::string> lines = drain();
  for (const std::string& l : lines) printf("  %s\n", l.c_str());
  Check(g_nCands.load() == 1 && blobs()[0] == vsA && g_scan.srcFolders[kSrcSaved] == 1 && g_scan.srcFolders[kSrcShipped] == 0 &&
            g_scan.srcFiles[kSrcSaved] == 2 && g_scan.srcSpeedtree[kSrcSaved] == 1 && g_scan.srcCands[kSrcSaved] == 1 &&
            has(lines, "no map shader caches found in DCS's install folder") && has(lines, "Saved Games metashaders2: 2 cache files, 1 speedtree G-buffer files, 1 new"),
        "bbpk cache folders: saved only: Saved Games' tree VS the one candidate; no map cache said");
  vbsp::ReleaseAll();

  // all three: Saved Games first, then the maps (MapA, MapB; NoCache has no cache folder), then the map mods; A and C
  // met again are duplicates; B found past the 16 KB head
  g_installRoot = inst, g_savedRoot = savedRoot;
  Scan(w.d);
  lines = drain();
  for (const std::string& l : lines) printf("  %s\n", l.c_str());
  std::vector<std::vector<uint8_t>> b = blobs();
  Check(g_nCands.load() == 3 && b.size() == 3 && b[0] == vsA && b[1] == vsB && b[2] == vsC &&
            g_cands[0]->where.rfind("s1.meta2", 0) == 0 && g_cands[1]->where.rfind("MapA\\far.meta2", 0) == 0 &&
            g_cands[2]->where.rfind("MapB\\c.meta2", 0) == 0,
        "bbpk cache folders: Saved Games, then the maps' caches, then the map mods: A, B, C once each, in that order");
  Check(g_scan.srcFolders[kSrcSaved] == 1 && g_scan.srcFolders[kSrcShipped] == 2 && g_scan.srcFolders[kSrcSavedMods] == 1 &&
            g_scan.srcFiles[kSrcShipped] == 4 && g_scan.srcSpeedtree[kSrcShipped] == 3 && g_scan.srcCands[kSrcSaved] == 1 &&
            g_scan.srcCands[kSrcShipped] == 2 && g_scan.srcCands[kSrcSavedMods] == 0 && g_scan.srcSpeedtree[kSrcSavedMods] == 1 &&
            g_scan.duplicates == 2 && g_scan.longHead == 1 && g_scan.files == 7,
        "bbpk cache folders: per source counts; the same VS in two folders dropped by checksum (2 duplicates); one key "
        "past 16 KB read again");
  Check(has(lines, "cache folder ") && has(lines, "maps' shipped caches: 2 map folders in ") && has(lines, "(MapA, MapB)") &&
            has(lines, "Saved Games map mods: 1 map folders in ") && has(lines, "(ModMap)") &&
            has(lines, "maps' shipped caches: 4 cache files, 3 speedtree G-buffer files, 2 new vertex shader candidates") &&
            !has(lines, "no map shader caches"),
        "bbpk cache folders: the folders and each source's counts logged");
  vbsp::ReleaseAll();
  drain();

  // shipped only ([D3D] BillboardPackShippedOnly=1): Saved Games not read; A comes from MapA now
  g_shippedOnly = true;
  Scan(w.d);
  lines = drain();
  for (const std::string& l : lines) printf("  %s\n", l.c_str());
  b = blobs();
  // (a folder's files in the file system's order: MapA's far.meta2 before s1.meta2)
  Check(g_nCands.load() == 3 && b[0] == vsB && b[1] == vsA && b[2] == vsC && g_cands[1]->where.rfind("MapA\\s1.meta2", 0) == 0 &&
            g_scan.srcFolders[kSrcSaved] == 0 && g_scan.srcFiles[kSrcSaved] == 0 && g_scan.srcCands[kSrcShipped] == 3 &&
            g_scan.duplicates == 1 && has(lines, "BillboardPackShippedOnly=1: Saved Games metashaders2 not read") &&
            !has(lines, "cache folder ") && !has(lines, "Saved Games metashaders2: "),
        "bbpk cache folders: shipped only: Saved Games not read, the maps' caches give every tree VS");
  // the flat set reads the same folders (the shadow file of MapB)
  Scan(w.d, true);
  lines = drain();
  Check(g_nFCands.load() == 1 && g_fcands[0]->blob == vsC && g_fscan.srcSpeedtree[kSrcShipped] == 1 && !has(lines, "map folders in "),
        "bbpk cache folders: the flat set reads the maps' caches too (folders logged once, by the G-buffer scan)");
  g_shippedOnly = false;
  vbsp::ReleaseAll();
  drain();

  // through the worker's path with the shipped files only (no Saved Games file): built and ready for K 16
  ID3D11Device* const savedDev = eshd::g_dev;
  eshd::g_dev = w.d;
  DeleteFileW((saved + L"\\s1.meta2").c_str());
  OnConfigure(16);
  for (int i = 0; i < 6000 && g_building.load(); ++i) Sleep(10);
  WorkerLog();
  Check(g_nCands.load() == 3 && g_kReady[KIndex(16)].load() && g_cands[0]->vs[KIndex(16)].load() &&
            g_scan.srcCands[kSrcSaved] == 0 && g_scan.srcCands[kSrcShipped] == 3,
        "bbpk cache folders: a Saved Games cache without tree shaders (a stock install): the maps' caches give the "
        "candidates, built for K 16 off the render thread");
  vbsp::ReleaseAll();
  eshd::g_dev = savedDev;
  g_metaDir.clear(), g_installRoot.clear(), g_savedRoot.clear();
  for (const std::wstring& f : files) DeleteFileW(f.c_str());
  for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) RemoveDirectoryW(it->c_str());
}

// This PC's DCS install (DCS_BIN, read-only): the maps' shipped caches alone (a stock install's view, as with
// BillboardPackShippedOnly=1) give tree candidates, every one patched for K 16; where this PC also has a Saved Games
// cache, how many of its candidates are shipped ones is printed (2026-12-11: the pilot's 88 live tree VS are shipped).
void RealShippedCacheTest() {
  char bin[MAX_PATH * 2] = {};
  const DWORD bn = GetEnvironmentVariableA("DCS_BIN", bin, sizeof(bin));
  estest::Warp w;
  if (!bn || bn >= sizeof(bin) || !w.Make()) {
    QvSkip("bbpk: no DCS_BIN (or no WARP): real shipped cache test\n");
    return;
  }
  wchar_t wbin[MAX_PATH * 2] = {};
  MultiByteToWideChar(CP_UTF8, 0, bin, -1, wbin, MAX_PATH * 2);
  std::wstring inst(wbin);
  while (!inst.empty() && (inst.back() == L'\\' || inst.back() == L'/')) inst.pop_back();
  inst.resize(inst.find_last_of(L"\\/") == std::wstring::npos ? 0 : inst.find_last_of(L"\\/") + 1);  // ...\bin -> install
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring empty = std::wstring(tmp) + L"qv_bbpk_noSaved_" + std::to_wstring(GetCurrentProcessId());
  CreateDirectoryW(empty.c_str(), nullptr);
  vbsp::ReleaseAll();
  {
    std::lock_guard<std::mutex> lock(g_logMu);
    g_workerLines.clear();
  }
  g_metaDir = empty, g_installRoot = inst;
  g_shippedOnly = true;
  Scan(w.d);
  BuildK(w.d, 16);
  std::vector<std::string> lines;
  {
    std::lock_guard<std::mutex> lock(g_logMu);
    lines.swap(g_workerLines);
  }
  for (const std::string& l : lines) printf("  %s\n", l.c_str());
  std::set<std::vector<uint8_t>> shipped;
  int patched = 0;
  for (int i = 0; i < g_nCands.load(); ++i) shipped.insert(g_cands[i]->blob), patched += g_cands[i]->vs[KIndex(16)].load() != nullptr;
  const bool ok = g_scan.srcFolders[kSrcShipped] > 0 && g_nCands.load() > 0 && patched == g_nCands.load() && g_scan.psPrimId == 0;
  g_shippedOnly = false;
  vbsp::ReleaseAll();
  if (!g_scan.srcFolders[kSrcShipped]) {
    g_metaDir.clear(), g_installRoot.clear();
    RemoveDirectoryW(empty.c_str());
    QvSkip("bbpk: DCS_BIN's install has no Mods\\terrains\\*\\misc\\metacache\\base: real shipped cache test\n");
    return;
  }
  Check(ok, "bbpk: this PC's DCS install, the maps' shipped caches alone: tree candidates found, every one patched for K 16, "
            "no speedtree PS reads SV_PrimitiveID");
  // the Saved Games cache's candidates (if any) are all shipped ones
  wchar_t prof[MAX_PATH];
  const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH);
  const std::wstring saved = std::wstring(n && n < MAX_PATH ? prof : L"") + L"\\Saved Games\\DCS\\metashaders2";
  if (n && GetFileAttributesW(saved.c_str()) != INVALID_FILE_ATTRIBUTES) {
    g_metaDir = saved, g_installRoot.clear();
    Scan(w.d);
    int inShipped = 0;
    for (int i = 0; i < g_nCands.load(); ++i) inShipped += shipped.count(g_cands[i]->blob) ? 1 : 0;
    // reported only: a shader mod's recompiled VS may differ from the shipped ones (identification on DCS's draw decides)
    printf("  bbpk: Saved Games cache: %d candidates, %d of them byte-identical to a shipped one\n", g_nCands.load(), inShipped);
    vbsp::ReleaseAll();
  }
  {
    std::lock_guard<std::mutex> lock(g_logMu);
    g_workerLines.clear();
  }
  g_metaDir.clear(), g_installRoot.clear();
  RemoveDirectoryW(empty.c_str());
}

// --- k16flat: packing in the flat shadow pass (BillboardPack + 256) ---------------------------------------------------
void FlatPureTests() {
  Check(vbsp::PackKFromKey(272) == 16 && vbsp::PackFlatFromKey(272) && vbsp::PackKFromKey(264) == 8 && vbsp::PackFlatFromKey(264) &&
            vbsp::PackKFromKey(16) == 16 && !vbsp::PackFlatFromKey(16) && vbsp::PackKFromKey(256) == -1 &&
            !vbsp::PackFlatFromKey(256) && vbsp::PackKFromKey(268) == -1 && !vbsp::PackFlatFromKey(268) &&
            vbsp::PackKFromKey(512 + 16) == -1 && vbsp::PackKFromKey(0) == 0 && !vbsp::PackFlatFromKey(0),
        "bbpk flat: BillboardPack K + 256 = K in the flat shadow pass too; 256 alone, 268 and other bits refused; 16 alone "
        "not in the flat pass");
  Check(SpeedtreeKind("metashaders/terrain/5.1/speedtree5.1.shadows.fx|metashaders/transformmodifiers/x.hlsl|A=;") == 2 &&
            SpeedtreeKind("metashaders/terrain/5.1/speedtree5.1.fx|t|USE_3D_AO=1;") == 1 &&
            SpeedtreeKind("metashaders/terrain/5.1/SpeedTree5.1.Shadows.fx|t|") == 2 &&
            SpeedtreeKind("metashaders/model/shadows.fx|speedtree|") == 0 && SpeedtreeKind("") == 0 &&
            SpeedtreeShadowKey("metashaders/speedtree5.1.shadows.fx|t|") && !SpeedtreeGBufferKey("metashaders/speedtree5.1.shadows.fx|t|"),
        "bbpk flat: cache file kinds by the fx name (G-buffer speedtree, speedtree shadows, other)");
  vbsp::Window fw;
  fw.frames = 100, fw.gpuFrames = 100, fw.passes = 5, fw.flatPasses = 100, fw.flatSeen = 2600, fw.flatMs = 61.0, fw.flatN = 100;
  fw.flatDrawMs = 30.0, fw.flatDrawN = 2600;
  const std::string off = vbsp::FlatTail(fw);
  fw.packFlat = true, fw.flatPacked = 2500, fw.flatPkStock = 100, fw.flatCands = 41, fw.flatIdent = 1;
  fw.flatArgsOk = 9, fw.flatArgsFail = 0, fw.prepFlatMs = 1.5, fw.prepFlatN = 100, fw.prepMs = 4.0, fw.prepN = 400;
  const std::string on = vbsp::FlatTail(fw);
  Check(off.find(" packed=") == std::string::npos && on.rfind(off, 0) == 0 &&
            on.substr(off.size()) == " packed=2500 (25.0/f) pack-stock=100 flat-candidates=41 flat-identified=1 flat-args ok=9 "
                                     "fail=0 flat_prep_ms=0.0150",
        ("bbpk flat: the flat tail gains its pack fields only with the bit (parse-flat.ps1 reads the same words), with the "
         "flat pass's own argument checks and conversion GPU ms (REVIEW_R10 #1, #5): " + on).c_str());
  const std::string pk = vbsp::PackTail(fw);
  Check(pk.find("prep_ms=0.0400 ") != std::string::npos && pk.find("flat_prep") == std::string::npos,
        ("bbpk flat: prep_ms in the pack tail is the G-buffer passes' conversions only: " + pk).c_str());
  // the flat set's status (REVIEW_R10 #2, #5): refused on a non-NVIDIA adapter, refused for a shadow PS reading
  // SV_PrimitiveID, an empty cache, no flat VS identified; null while it works or is being made
  Check(FlatVendorAllowed(0x10DE) && !FlatVendorAllowed(0x1002) && !FlatVendorAllowed(0x8086) && !FlatVendorAllowed(0x1414) &&
            !FlatVendorAllowed(0),
        "bbpk flat: the flat shadow pass is packed on NVIDIA adapters only (AMD, Intel, WARP, unknown refused)");
  auto starts = [](const char* s, const char* p) { return s && strncmp(s, p, strlen(p)) == 0; };
  Check(starts(FlatStatusText(false, false, true, 2, 1, 0), "on (flat tree shadows not packed: proven on NVIDIA") &&
            starts(FlatStatusText(true, true, true, 0, 0, 0), "on (flat tree shadows not packed: a tree shadow pixel shader") &&
            starts(FlatStatusText(true, false, true, 0, 0, 0), "on (flat tree shadows not packed: no tree shadow shaders") &&
            starts(FlatStatusText(true, false, true, 2, 0, 1), "on (flat tree shadows not packed: DCS's tree shadow shader") &&
            !FlatStatusText(true, false, true, 2, 1, 0) && !FlatStatusText(true, false, false, 0, 0, 0) &&
            !FlatStatusText(true, false, true, 2, 1, 3) && !FlatStatusText(true, false, true, 2, 0, 0),
        "bbpk flat: the status says why the flat set packs nothing (vendor, primitive id, empty cache, no flat VS identified), "
        "nothing while it works or is being made");
}
void FlatConfigureTests() {
  const uint32_t w0 = vbsp::g_window.load();
  ID3D11Device* const savedDev = eshd::g_dev;
  eshd::g_dev = nullptr;  // no build thread from this test
  g_vendor = static_cast<int>(kVendorNvidia);  // the flat pass packs on NVIDIA only (FlatAllowed; no device here)
  vbsp::Configure(256, 5, 1, 5, 21, 16);
  Check(vbsp::g_packK.load() == 16 && !vbsp::g_packFlat.load() && !g_flatWanted.load(), "bbpk flat: BillboardPack=16: G-buffer only");
  vbsp::Configure(256, 5, 1, 5, 21, 272);
  Check(vbsp::g_packK.load() == 16 && vbsp::g_packFlat.load() && g_flatWanted.load() && vbsp::g_window.load() == w0 + 2,
        "bbpk flat: BillboardPack=272: K16 with the flat pass, the flat set wanted, a new window");
  vbsp::Configure(256, 5, 1, 5, 21, 16);
  Check(vbsp::g_packK.load() == 16 && !vbsp::g_packFlat.load() && !g_flatWanted.load() && vbsp::g_window.load() == w0 + 3,
        "bbpk flat: back to 16: the flat pass off, a new window (the A/B's OFF block)");
  vbsp::Configure(256, 5, 1, 5, 21, 256);
  Check(vbsp::g_packK.load() == 0 && !vbsp::g_packFlat.load(), "bbpk flat: BillboardPack=256 (no K) refused: taken as 0");
  vbsp::Configure(0, 5, 0, 10, 0, 272);
  Check(vbsp::g_packK.load() == 0 && !vbsp::g_packFlat.load(), "bbpk flat: 272 with the spread off: nothing applied");
  // REVIEW_R10 #2: another vendor's adapter (AMD here): 272 packs the G-buffer passes only, the flat set never wanted,
  // the status line says why
  g_vendor = 0x1002;
  vbsp::Configure(256, 5, 1, 5, 21, 272);
  Check(vbsp::g_packK.load() == 16 && !vbsp::g_packFlat.load() && !g_flatWanted.load(),
        "bbpk flat: BillboardPack=272 on a non-NVIDIA adapter: K16 in the G-buffer passes, the flat pass not packed");
  g_scanned = true, g_nCands = 3;
  WorkerStatus(16, true);
  Check(g_status.last.rfind("on (flat tree shadows not packed: proven on NVIDIA", 0) == 0,
        ("bbpk flat: the status says the flat shadows are not packed on this adapter: " + g_status.last).c_str());
  g_vendor = static_cast<int>(kVendorNvidia);
  WorkerStatus(16, true);
  Check(g_status.last == "on", ("bbpk flat: on NVIDIA, a flat set still being read: the status stays on: " + g_status.last).c_str());
  WorkerStatus(16, false);
  g_scanned = false, g_nCands = 0;
  vbsp::Configure(0, 1, 0, 10, 0, 0);
  g_vendor = -1;
  eshd::g_dev = savedDev;
}
// The flat set's read and build: only with the bit; a shadow PS reading SV_PrimitiveID refuses the flat set alone.
void FlatScanTests() {
  const std::vector<uint8_t> vs = Compile(kVsFmt, "vs_5_0", "0x1234u"), vsShadow = Compile(kVsFmt, "vs_5_0", "0x5151u");
  const std::vector<uint8_t> psPrim = Compile(
      "uint4 main(float4 p : SV_Position, uint id : SV_PrimitiveID) : SV_Target { return uint4(id, 0, 0, 1); }", "ps_5_0");
  estest::Warp w;
  if (vs.empty() || vsShadow.empty() || psPrim.empty() || !w.Make()) {
    QvSkip("bbpk flat: compiler or WARP not available: flat scan tests\n");
    return;
  }
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring dir = std::wstring(tmp) + L"qv_bbpk_flat_" + std::to_wstring(GetCurrentProcessId());
  CreateDirectoryW(dir.c_str(), nullptr);
  auto writeFile = [&](const wchar_t* name, const char* fx, const std::vector<uint8_t>& blob) {
    const std::string key = std::string("metashaders/terrain/5.1/") + fx + "|transform|USE_3D_AO=1;";
    std::vector<uint8_t> file(4, 0);
    pep::Wr32(file.data(), static_cast<uint32_t>(key.size()));
    file.insert(file.end(), key.begin(), key.end());
    file.insert(file.end(), blob.begin(), blob.end());
    FILE* f = nullptr;
    if (_wfopen_s(&f, (dir + L"\\" + name).c_str(), L"wb") == 0 && f) fwrite(file.data(), 1, file.size(), f), fclose(f);
  };
  auto waitBuilt = [] {
    for (int i = 0; i < 6000 && g_building.load(); ++i) Sleep(10);
  };
  ID3D11Device* const savedDev = eshd::g_dev;
  eshd::g_dev = w.d;
  vbsp::ReleaseAll();
  g_metaDir = dir;
  writeFile(L"g.meta2", "speedtree5.1.fx", vs);
  writeFile(L"s.meta2", "speedtree5.1.shadows.fx", vsShadow);
  OnConfigure(16);
  waitBuilt();
  Check(g_nCands.load() == 1 && g_kReady[KIndex(16)].load() && !g_fscanned.load() && g_nFCands.load() == 0 && g_fcands.empty(),
        "bbpk flat: without the bit only the G-buffer files are read: nothing of the flat set read or created");
  OnConfigure(16, true);
  waitBuilt();
  Check(g_fscanned.load() && g_nFCands.load() == 1 && g_fkReady[KIndex(16)].load() && g_fcands[0]->vs[KIndex(16)].load() &&
            g_fcands[0]->blob == vsShadow && g_nCands.load() == 1 && g_cands[0]->blob == vs && g_kReady[KIndex(16)].load(),
        "bbpk flat: with the bit the shadow files are read into the flat set (patched for K 16); the G-buffer set unchanged");
  OnConfigure(8, true);
  waitBuilt();
  Check(g_fkReady[KIndex(8)].load() && g_fcands[0]->vs[KIndex(8)].load() && g_cands[0]->vs[KIndex(8)].load(),
        "bbpk flat: another K builds both sets");
  // a shadow PS that reads SV_PrimitiveID: the flat set refused, G-buffer packing untouched
  vbsp::ReleaseAll();
  writeFile(L"p.meta2", "speedtree5.1.shadows.fx", psPrim);
  OnConfigure(16, true);
  waitBuilt();
  WorkerLog();
  Check(g_flatPrimId.load() && g_nFCands.load() == 0 && g_off.load() == kOffNone && g_nCands.load() == 1 && g_kReady[KIndex(16)].load(),
        "bbpk flat: a speedtree shadow PS reading SV_PrimitiveID: the flat set refused for the session, G-buffer packing on");
  ReleaseMeshes();
  Check(!g_frescan.load(), "bbpk flat: refused: the shadow files are not read again");
  vbsp::ReleaseAll();
  g_metaDir.clear();
  for (const wchar_t* nm : {L"g.meta2", L"s.meta2", L"p.meta2"}) DeleteFileW((dir + L"\\" + nm).c_str());
  RemoveDirectoryW(dir.c_str());
  eshd::g_dev = savedDev;
}
// The flat pass through the hook (synthetic "DCS" VS; DCS's own: bb_pack_flat_test.h).
void FlatWarpTests() {
  Rig r;
  if (!r.Make()) {
    QvSkip("bbpk flat: WARP or the compiler not available: flat packed draw tests\n");
    return;
  }
  auto refs = [](IUnknown* p) {
    p->AddRef();
    return p->Release();
  };
  r.Bind(r.right);  // the context's own references (DCS's binding) in the baseline too
  const ULONG r0vs = refs(r.right), r0vb = refs(r.vb), r0ib = refs(r.ib), r0args = refs(r.args), r0il = refs(r.il);
  ID3D11DeviceContext* const savedCtx = eshd::g_ctx;
  ID3D11Device* const savedDev = eshd::g_dev;
  const DWORD savedTop = ptiming::g_topTid.load();
  const uint64_t savedFrame = ptiming::g_execFrame.load();
  eshd::g_ctx = r.w.c, eshd::g_dev = r.w.d;
  for (int k = 0; k < eshd::kDkCount; ++k) eshd::g_slot[k] = DcsQv_ContextSlot(eshd::kDkNames[k]);
  eshd::g_stopping = false, eshd::g_fault = false;
  ptiming::g_topTid = GetCurrentThreadId();
  vbsptest::FakePass gb{&vbsptest::g_vt[0], 11, "GBufferPass"}, flat{&vbsptest::g_vt[0], 20, "SimpleFlatShadowPass"};
  void* gp = &gb;
  void* fp = &flat;
  eshd::g_passLabel[gp] = "GBufferPassData:GBufferPass";
  eshd::g_passSsao[gp] = false;
  eshd::g_passLabel[fp] = "SimplePassData:SimpleFlatShadowPass";
  eshd::g_passSsao[fp] = false;
  vbsp::g_disabled = false, vbsp::g_resetReq = false;
  vbsp::ReleaseAll();
  vbsp::g_passes = 5, vbsp::g_timing = 0, vbsp::g_timePasses = 0;
  // the G-buffer set has only the decoy; the flat set the decoy and the right one: the same "DCS" VS object is a
  // billboard VS of the flat pass only
  Check(InjectCandidates(r.w.d, {r.vsDecoy}, {8, 16}) && InjectCandidates(r.w.d, {r.vsDecoy, r.vsRight}, {8, 16}, true) &&
            g_nCands.load() == 1 && g_nFCands.load() == 2 && g_fkReady[KIndex(16)].load() && g_fkReady[KIndex(8)].load() &&
            g_fcands[1]->vs[KIndex(16)].load() && g_fcands[1]->so,
        "bbpk flat: both sets injected and built for K 8 / 16");
  uint64_t frame = 3000;
  // BillboardPack=16 alone: the flat pass is spread, never packed
  {
    r.SetN(37);
    vbsp::g_stride = 0, vbsp::g_packK = 0, vbsp::g_packFlat = false;
    const std::vector<uint8_t> stock = Frame(r, fp, frame++, r.right, nullptr);
    vbsp::g_stride = 256, vbsp::g_packK = 16;
    const uint64_t pf0 = c_packedFlat.load(), sp0 = vbsp::c_flatSpread.load();
    std::vector<uint8_t> img;
    for (int t = 0; t < 4; ++t) img = Frame(r, fp, frame++, r.right, nullptr);
    Check(c_packedFlat.load() == pf0 && vbsp::c_flatSpread.load() == sp0 + 4 && img == stock && FindVs(r.right, true) < 0,
          "bbpk flat: BillboardPack 16 without the bit: the flat pass spread only, never probed or packed, picture stock");
  }
  bool allEq = true, allBack = true, allPacked = true;
  for (uint32_t n : {37u, 32u, 5u, 64u, 0u}) {
    r.SetN(n);
    vbsp::g_stride = 0, vbsp::g_packK = 0, vbsp::g_packFlat = false;
    After af;
    const std::vector<uint8_t> stock = Frame(r, fp, frame++, r.right, &af);
    for (int K : {8, 16}) {
      vbsp::g_stride = 256, vbsp::g_packK = K, vbsp::g_packFlat = true;
      const uint64_t p0 = c_packedFlat.load(), g0 = c_packed.load();
      std::vector<uint8_t> img;
      int tries = 0;
      for (; tries < 40 && c_packedFlat.load() == p0; ++tries) {
        img = Frame(r, fp, frame++, r.right, &af);
        Sleep(1);
      }
      int cand = -2;
      const int vi = FindVs(r.right, true);
      if (vi >= 0) cand = g_vs[vi].cand;
      const bool packed = c_packedFlat.load() > p0 && c_packed.load() == g0 && vi >= 0 && g_vs[vi].state == 2 && cand == 1;
      if (!packed || img != stock) printf("  bbpk flat: N %u K %d: packed %d (state %d cand %d, %d frames), picture %s\n", n, K,
                                          packed, vi >= 0 ? g_vs[vi].state : -1, cand, tries, img == stock ? "equal" : "DIFFERS");
      allPacked = allPacked && packed;
      allEq = allEq && img == stock;
      allBack = allBack && af.vs && af.vb && af.ib && !vbsp::g_rt.argsOverride;
    }
  }
  Check(allPacked, "bbpk flat: the flat-pass VS identified by output as the flat set's right candidate (#1), draws packed on "
                   "the flat counter (the G-buffer counter unchanged)");
  Check(allEq, "bbpk flat: N 37 / 32 / 5 / 64 / 0, K 8 and 16: the packed flat draw renders byte-identically to the stock draw");
  Check(allBack, "bbpk flat: DCS's VS, IB and VB (stride 72) and DCS's arguments are bound again after every packed flat draw");
  // the same VS object in a G-buffer pass: probed against the G-buffer set only (the decoy): no match there, never
  // packed, picture stock; its flat identity untouched
  {
    r.SetN(37);
    vbsp::g_stride = 0, vbsp::g_packK = 0;
    const std::vector<uint8_t> stock = Frame(r, gp, frame++, r.right, nullptr);
    vbsp::g_stride = 256, vbsp::g_packK = 16, vbsp::g_packFlat = true;
    const uint64_t g0 = c_packed.load();
    std::vector<uint8_t> img;
    for (int t = 0; t < 8; ++t) img = Frame(r, gp, frame++, r.right, nullptr);
    const int gi = FindVs(r.right, false), fi = FindVs(r.right, true);
    Check(gi >= 0 && g_vs[gi].state == 3 && fi >= 0 && g_vs[fi].state == 2 && c_packed.load() == g0 && img == stock,
          "bbpk flat: a G-buffer VS is never matched to a shadow candidate (G-buffer set only: no match, stock picture); its "
          "flat-pass identity stays");
  }
  // reference counts: steady across packed flat frames
  {
    r.SetN(37);
    vbsp::g_stride = 256, vbsp::g_packK = 16, vbsp::g_packFlat = true;
    Frame(r, fp, frame++, r.right, nullptr);
    const ULONG a = refs(r.right), b = refs(r.vb), c = refs(r.ib), d = refs(r.args), e = refs(r.il);
    const uint64_t p0 = c_packedFlat.load();
    for (int t = 0; t < 4; ++t) Frame(r, fp, frame++, r.right, nullptr);
    Check(c_packedFlat.load() == p0 + 4 && refs(r.right) == a && refs(r.vb) == b && refs(r.ib) == c && refs(r.args) == d && refs(r.il) == e,
          "bbpk flat: reference counts of DCS's VS, VB, IB, arguments and layout steady across packed flat frames");
  }
  // REVIEW_R10 #1: the flat pass has its own argument-check budget: with the G-buffer passes' budget spent this frame,
  // a packed flat draw is still checked (a flat check, logged with " flat")
  {
    r.SetN(37);
    vbsp::g_stride = 256, vbsp::g_packK = 16, vbsp::g_packFlat = true;
    Frame(r, fp, frame++, r.right, nullptr);
    g_argsChecked[0][KIndex(16)] = kArgsChecks, g_lastCheckFrame[0] = frame;
    g_argsChecked[1][KIndex(16)] = 0, g_lastCheckFrame[1] = 0;
    const uint64_t p0 = c_packedFlat.load();
    Frame(r, fp, frame++, r.right, nullptr);
    Check(c_packedFlat.load() == p0 + 1 && g_argsChecked[1][KIndex(16)] == 1 && g_argsChecked[0][KIndex(16)] == kArgsChecks,
          "bbpk flat: the G-buffer passes' argument-check budget spent, a packed flat draw is still checked (its own budget)");
  }
  // the IMMUTABLE-only rule: a DEFAULT-usage billboard VB in the flat pass stays on DCS's own binding (no spread, no pack)
  {
    ID3D11Buffer* dyn = nullptr;
    D3D11_BUFFER_DESC bd{720, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    if (SUCCEEDED(r.w.d->CreateBuffer(&bd, nullptr, &dyn))) {
      r.w.c->CopyResource(dyn, r.vb);
      ID3D11Buffer* const imm = r.vb;
      r.vb = dyn;
      r.SetN(37);
      vbsp::g_stride = 0, vbsp::g_packK = 0;
      const std::vector<uint8_t> stock = Frame(r, fp, frame++, r.right, nullptr);
      vbsp::g_stride = 256, vbsp::g_packK = 16, vbsp::g_packFlat = true;
      const uint64_t p0 = c_packedFlat.load(), st0 = vbsp::c_flatStock.load();
      After af;
      const std::vector<uint8_t> img = Frame(r, fp, frame++, r.right, &af);
      Check(c_packedFlat.load() == p0 && vbsp::c_flatStock.load() == st0 + 1 && img == stock && af.vb,
            "bbpk flat: a non-IMMUTABLE billboard VB in the flat pass: DCS's own binding (not packed, not spread), picture stock");
      r.vb = imm;
      dyn->Release();
    } else {
      Check(false, "bbpk flat: DEFAULT VB created");
    }
  }
  // a shadow PS reading SV_PrimitiveID (the scan's refusal): flat draws stock from then on, counted on the flat counter
  {
    r.SetN(37);
    vbsp::g_stride = 256, vbsp::g_packK = 16, vbsp::g_packFlat = true;
    g_flatPrimId = true;
    const uint64_t p0 = c_packedFlat.load(), s0 = c_stockFlat.load();
    Frame(r, fp, frame++, r.right, nullptr);
    Check(c_packedFlat.load() == p0 && c_stockFlat.load() == s0 + 1 && g_off.load() == kOffNone,
          "bbpk flat: the flat set refused (a shadow PS reads SV_PrimitiveID): flat draws stock, packing not latched off");
    g_flatPrimId = false;
  }
  // the window: flat packed draws in the flat tail
  {
    vbsp::Window wnd;
    wnd.frames = 10, wnd.passes = 5, wnd.packFlat = true;
    TakeWindow(wnd);
    const std::string t = vbsp::FlatTail(wnd);
    Check(wnd.flatPacked > 0 && wnd.flatCands == 2 && wnd.flatIdent >= 1 && t.find(" packed=") != std::string::npos,
          ("bbpk flat: the window's flat tail counts the packed flat draws: " + t).c_str());
  }
  for (int i = 0; i < 20 && !g_argChecks.empty(); ++i) {
    gpttest::WaitGpuIdle(r.w.d, r.w.c);
    vbsp::FrameStep(r.w.c, r.w.d, 9700 + i);
  }
  Check(g_argsFail.load() == 0 && g_meshFail.load() == 0 && g_off.load() == kOffNone, "bbpk flat: argument and mesh checks clean");
  Check(g_argsOkFlat.load() > 0 && g_argsFailFlat.load() == 0,
        "bbpk flat: the flat draws' argument checks ran on their own counters and all were OK");
  vbsp::g_stride = 0, vbsp::g_packK = 0, vbsp::g_packFlat = false;
  vbsp::ReleaseAll();
  r.Bind(r.right);
  Check(refs(r.right) == r0vs && refs(r.vb) == r0vb && refs(r.ib) == r0ib && refs(r.args) == r0args && refs(r.il) == r0il &&
            g_nFCands.load() == 0 && g_fcands.empty() && !g_fscanned.load(),
        "bbpk flat: after the release every reference count is DCS's own again, the flat set freed");
  if (eshd::g_tiny) eshd::g_tiny->Release(), eshd::g_tiny = nullptr;
  eshd::g_passLabel.erase(gp), eshd::g_passSsao.erase(gp), eshd::g_passLabel.erase(fp), eshd::g_passSsao.erase(fp);
  eshd::g_ctx = savedCtx, eshd::g_dev = savedDev;
  ptiming::g_topTid = savedTop;
  ptiming::g_execFrame = savedFrame;
}

void Run() {
  PureTests();
  PatchTests();
  ConfigureTests();
  WarpTests();
  TieTests();
  RescanTests();
  CacheFolderTests();
  RealCacheTest();
  RealShippedCacheTest();
  FlatPureTests();
  FlatConfigureTests();
  FlatScanTests();
  FlatWarpTests();
}

}  // namespace bbpktest
