// Left + right periphery in one pass, stream S1 (src\lrp_clone.h; artifacts\audit-2026-12-09\lr-periphery\PLAN.md),
// offline on WARP:
//   - the canonical clone: for the census shapes (plain, instanced with a buffer load / shared-flag branch / sincos /
//     loop, the render size in the position, vs_4_0, a clamped surfaceLod row, camera rows in the position), the clone
//     run with the LEFT periphery's TerrainContext at b11 and B13 = the RIGHT periphery's whole TerrainContext + mask:
//     its own outputs = the stock LEFT run, its second position = the stock RIGHT run, the mask output = the word, byte
//     for byte (2 census frames); the injected reads point at the right context's own rows;
//   - the refusals: the documented LOD case (a branch on the camera row), a computed row index, no per-view row, a
//     pixel shader, b13 declared by the stock shader, a clone of a clone; a view-dependent varying is refused at the
//     bind unless the pixel shader selects its view;
//   - the cache: one patch per distinct bytecode (hit / miss), the stock object -> clone map with pointer reuse, the
//     NvAPI gate, pending -> created by Pump (a WARP stand-in for CreateVertexShaderEx), a creation refusal, the
//     refusal list by hash, the device objects released and created again, every counter;
//   - the per-frame b13: layout, the same-frame pair check (a bit outside the L/R rows refuses the frame), the buffer
//     on the immediate context read back byte for byte;
//   - the model family (cPerView at b7, S3's census): a def_material-shaped clone exact against the stock LEFT / RIGHT
//     runs with b13 = the right cPerView (160 rows) + mask; the families tried in order; refused when the position or a
//     branch also reads the other buffer's per-view rows; the other buffer's per-view value in a varying flagged; the
//     cache names the family at the bind; the model b13 buffer.
// QV_LRPC_ONLY=1 runs only these. QV_PEP_ARCHIVE=<copy of metashaders2> / QV_LRPC_FOLDERS=<dir;dir>: also every vertex shader of
// those folders through a cache with both families (reasons, patch time, every clone accepted by CreateVertexShader).
#pragma once

#include "../src/lrp_clone.h"

namespace lrpctest {

using peptest::g_rig;
using peptest::kInst;
using peptest::kVerts;

const char kLrHlsl[] = R"(
cbuffer cPerFrame : register(b6) { float4 gFrame[4]; };
cbuffer TerrainContext : register(b11) { float4 tc[136]; };
cbuffer Own13 : register(b13) { float4 own[2]; };
struct VSIn { float3 pos : POSITION; float2 uv : TEXCOORD0; uint iid : SV_InstanceID; };
struct VSOut { float4 pos : SV_Position; float3 wpos : TEXCOORD0; float2 uv : TEXCOORD1; };
float4 Project(float4 w) { return float4(dot(w, tc[20]), dot(w, tc[21]), dot(w, tc[22]), dot(w, tc[23])); }
VSOut vs_cam(VSIn i) {                 // camera rows (per view between the eyes) inside the position, no branch
  VSOut o;
  float3 p = i.pos + 0.001 * (tc[0].xyz * tc[12].w + tc[13].xyz) + tc[38].xyz * 0.0001;
  o.pos = Project(float4(p, 1));
  o.wpos = i.pos;
  o.uv = i.uv;
  return o;
}
cbuffer cPerView : register(b7) { float4 pv[160]; };
struct VSOutC { float4 pos : SV_Position; float3 wpos : TEXCOORD0; float2 uv : TEXCOORD1; float3 toCam : TEXCOORD2; };
float4 ProjectPv(float4 w) { return float4(dot(w, pv[24]), dot(w, pv[25]), dot(w, pv[26]), dot(w, pv[27])); }
VSOut vs_model(VSIn i) {               // def_material's shape: gViewProj (cPerView rows 24-27), no TerrainContext
  VSOut o;
  float4 w = float4(i.pos * gFrame[0].w + gFrame[0].xyz, 1);
  o.pos = ProjectPv(w);
  o.wpos = w.xyz;
  o.uv = i.uv;
  return o;
}
VSOutC vs_model_cam(VSIn i) {          // ... and the camera position (row 98) handed to the pixel shader
  VSOutC o;
  float4 w = float4(i.pos, 1);
  o.pos = ProjectPv(w);
  o.wpos = w.xyz;
  o.uv = i.uv;
  o.toCam = pv[98].xyz - w.xyz;
  return o;
}
VSOut vs_mixed(VSIn i) {               // the position from both per-view buffers: no single-buffer clone is exact
  VSOut o;
  float4 w = float4(i.pos, 1);
  o.pos = Project(w) + pv[24].x * 0.001;
  o.wpos = w.xyz;
  o.uv = i.uv;
  return o;
}
VSOutC vs_tc_pvcam(VSIn i) {           // terrain position, the model camera in a varying
  VSOutC o;
  float4 w = float4(i.pos, 1);
  o.pos = Project(w);
  o.wpos = w.xyz;
  o.uv = i.uv;
  o.toCam = pv[98].xyz - w.xyz;
  return o;
}
VSOut vs_pvbranch(VSIn i) {            // terrain position, a branch on the model camera
  VSOut o;
  float4 w = float4(i.pos, 1);
  [branch] if (pv[98].y > 100) w.y += 1;
  o.pos = Project(w);
  o.wpos = w.xyz;
  o.uv = i.uv;
  return o;
}
VSOut vs_noview_lr(VSIn i) {          // shared rows only (60, 61: never differ between the eyes)
  VSOut o;
  float4 w = float4(i.pos, 1);
  o.pos = float4(dot(w, gFrame[0]), dot(w, gFrame[1]), dot(w, tc[60]), dot(w, tc[61]));
  o.wpos = i.pos;
  o.uv = i.uv;
  return o;
}
VSOut vs_own13(VSIn i) {               // DCS's own b13: one b13 for every clone is not possible here
  VSOut o;
  o.pos = Project(float4(i.pos + own[0].xyz, 1));
  o.wpos = i.pos;
  o.uv = i.uv;
  return o;
}
)";
std::vector<uint8_t> CompileLr(const char* entry) {
  std::vector<uint8_t> out;
  ID3DBlob *code = nullptr, *err = nullptr;
  if (SUCCEEDED(g_rig.compile(kLrHlsl, sizeof(kLrHlsl) - 1, "lrpc", nullptr, nullptr, entry, "vs_5_0", 0, 0, &code, &err)) && code)
    out.assign(static_cast<const uint8_t*>(code->GetBufferPointer()), static_cast<const uint8_t*>(code->GetBufferPointer()) + code->GetBufferSize());
  else if (err)
    printf("     compile %s: %s\n", entry, static_cast<const char*>(err->GetBufferPointer()));
  if (code) code->Release();
  if (err) err->Release();
  return out;
}

std::vector<uint8_t> B13(const uint8_t* tcR, uint32_t mask = lrpc::kDefaultMask) {
  std::vector<uint8_t> b(lrpc::kB13Bytes);
  lrpc::BuildB13(tcR, mask, b.data());
  return b;
}
// The canonical clone against the stock shader, one frame: 0 = every byte as required, else a step number.
int CloneCheck(const std::vector<uint8_t>& stock, const std::vector<uint8_t>& clone, const uint8_t* tcL, const uint8_t* tcR) {
  std::vector<uint8_t> a, b, c;
  UINT sa = 0, sb = 0, sc = 0;
  if (!peptest::RunVs(stock, tcL, 0, nullptr, a, &sa) || !peptest::RunVs(stock, tcR, 0, nullptr, b, &sb)) return 1;
  const std::vector<uint8_t> inj = B13(tcR);
  if (!peptest::RunVs(clone, tcL, lrpc::kSlot, &inj, c, &sc)) return 2;
  if (sc != sa + 20 || a.size() != static_cast<size_t>(sa) * kVerts * kInst) return 3;
  bool differs = false;
  for (UINT v = 0; v < kVerts * kInst; ++v) {
    const uint8_t* pa = a.data() + static_cast<size_t>(v) * sa;
    const uint8_t* pb = b.data() + static_cast<size_t>(v) * sb;
    const uint8_t* pc = c.data() + static_cast<size_t>(v) * sc;
    if (memcmp(pc, pa, sa) != 0) return 4;          // own outputs = stock LEFT
    if (memcmp(pc + sa, pb, 16) != 0) return 5;     // second position = stock RIGHT
    if (memcmp(pc + sa + 16, &lrpc::kDefaultMask, 4) != 0) return 6;
    differs |= memcmp(pa, pb, 8) != 0;
  }
  return differs ? 0 : 7;
}

// Every operand of the clone that reads b13, as (row) list; false when the walk fails.
bool B13Reads(const std::vector<uint8_t>& blob, std::vector<uint32_t>& rows, uint32_t* declared) {
  std::vector<pep::Chunk> chunks;
  if (!pep::ParseContainer(blob.data(), blob.size(), chunks)) return false;
  for (const pep::Chunk& ch : chunks) {
    if (ch.fourcc != pep::FourCc('S', 'H', 'E', 'X') && ch.fourcc != pep::FourCc('S', 'H', 'D', 'R')) continue;
    pep::Code c;
    if (pep::ReadCode(blob.data() + ch.off, ch.size, c) != pep::kPwOk) return false;
    for (const pep::Ins& i : c.ins) {
      const uint32_t* t = c.tok.data() + i.pos;
      if (i.op == pep::kOpCustomData || (pep::IsDeclaration(i.op) && i.op != pep::kOpDclConstantBuffer)) continue;
      pep::Opnd o;
      for (uint32_t p = i.first; p < i.len; p += o.len) {
        if (!pep::DecodeOperand(t + p, i.len - p, o)) return false;
        if (o.type == pep::kOtConstantBuffer && o.dim == 2 && t[p + o.imm[0]] == lrpc::kSlot) {
          if (i.op == pep::kOpDclConstantBuffer)
            *declared = t[p + o.imm[1]];
          else
            rows.push_back(t[p + o.imm[1]]);
        }
        if (i.op == pep::kOpDclConstantBuffer) break;
      }
    }
    return true;
  }
  return false;
}

void Canonical() {
  if (!peptest::MakeRig()) {
    Check(false, "lrp clone: WARP device and compiler");
    return;
  }
  const std::vector<uint8_t> plain = peptest::Compile("vs_plain", "vs_5_0"), inst = peptest::Compile("vs_inst", "vs_5_0"),
                             size = peptest::Compile("vs_size", "vs_5_0"), plain4 = peptest::Compile("vs_plain", "vs_4_0"),
                             lod = peptest::Compile("vs_lod", "vs_5_0"), cam = CompileLr("vs_cam");
  if (plain.empty() || inst.empty() || size.empty() || plain4.empty() || lod.empty() || cam.empty()) {
    Check(false, "lrp clone: test shaders compile");
    return;
  }
  struct Case {
    const char* name;
    const std::vector<uint8_t>* blob;
  } cases[] = {{"plain", &plain}, {"instanced", &inst}, {"render size", &size}, {"vs_4_0", &plain4}, {"clamped LOD row", &lod},
               {"camera rows in the position", &cam}};
  int failed = 0;
  bool rowsOk = true;
  for (const Case& cs : cases) {
    const lrpc::Prepared p = lrpc::PrepareBlob(cs.blob->data(), cs.blob->size());
    int step = p.why == lrpc::kOk ? 0 : 100 + p.why;
    if (!step && (!pep::ChecksumOk(p.blob.data(), p.blob.size()) || (p.viewVaryings != 0) != (cs.blob == &inst))) step = 90;
    for (int frame = 0; frame < 2 && !step; ++frame) {
      uint8_t tcL[pep::kTcBytes], tcR[pep::kTcBytes];
      peptest::MakeTcLr(frame, false, tcL);
      peptest::MakeTcLr(frame, true, tcR);
      if (lrpc::VerifyPair(tcL, tcR) != 0) step = 91;
      if (!step) step = CloneCheck(*cs.blob, p.blob, tcL, tcR);
    }
    // Every b13 read of the clone is a per-view L/R row (or the mask row), declared as cb13[137].
    if (!step) {
      std::vector<uint32_t> rows;
      uint32_t declared = 0;
      bool ok = B13Reads(p.blob, rows, &declared) && declared == lrpc::kTcRows + 1 && !rows.empty();
      bool mask = false;
      for (uint32_t r : rows) {
        bool listed = r == lrpc::kMaskRow;
        mask |= listed;
        for (const pep::ViewRow& v : pep::kTcViewRowsLr) listed |= v.row == r;
        ok &= listed;
        if (!listed) printf("     lrp clone %s: b13 read of row %u (not an L/R row)\n", cs.name, r);
      }
      if (!ok || !mask) printf("     lrp clone %s: declared %u, %zu reads, mask %d\n", cs.name, declared, rows.size(), mask);
      rowsOk &= ok && mask;
      if (!(ok && mask)) step = 92;
    }
    if (step) {
      printf("     lrp clone %s: step %d (%s, opcode %u)\n", cs.name, step, lrpc::WhyName(p.why), p.badOp);
      ++failed;
    }
  }
  Check(failed == 0,
        "lrp clone: canonical L/R clone (b13 = the RIGHT periphery's whole TerrainContext + mask): own outputs = stock "
        "LEFT run, second position = stock RIGHT run, mask word, byte for byte (WARP, 6 shapes incl. camera rows, 2 "
        "frames, 384 vertices each)");
  Check(rowsOk, "lrp clone: every b13 read of a clone is a per-view L/R row of the right context or the mask row "
                "(cb13[137] declared)");

  // Refusals.
  const std::vector<uint8_t> camlod = peptest::Compile("vs_camlod", "vs_5_0"), dyn = peptest::Compile("vs_dyn", "vs_5_0"),
                             noview = CompileLr("vs_noview_lr"), ps = peptest::Compile("ps_main", "ps_5_0"),
                             vary = peptest::Compile("vs_vary", "vs_5_0"), own = CompileLr("vs_own13");
  const lrpc::Prepared pc = lrpc::PrepareBlob(camlod.data(), camlod.size()), pd = lrpc::PrepareBlob(dyn.data(), dyn.size()),
                       pn = lrpc::PrepareBlob(noview.data(), noview.size()), pp = lrpc::PrepareBlob(ps.data(), ps.size()),
                       po = lrpc::PrepareBlob(own.data(), own.size()), pv = lrpc::PrepareBlob(vary.data(), vary.size());
  const lrpc::Prepared pl = lrpc::PrepareBlob(plain.data(), plain.size());
  const lrpc::Prepared again = lrpc::PrepareBlob(pl.blob.data(), pl.blob.size());
  Check(pc.why == pep::kPwFlow && pd.why == pep::kPwDynamicRow && pn.why == pep::kPwNoViewRows && pp.why == pep::kPwNotVs &&
            po.why == lrpc::kRfSlot && again.why == pep::kPwSignature && pc.blob.empty() && po.blob.empty() &&
            again.blob.empty(),
        "lrp clone: refused (stock path): the LOD branch on the camera row, a computed row index, no per-view row, a "
        "pixel shader, b13 declared by DCS's shader, a clone of a clone");
  if (pc.why != pep::kPwFlow || po.why != lrpc::kRfSlot || pd.why != pep::kPwDynamicRow || pn.why != pep::kPwNoViewRows || again.why != pep::kPwSignature)
    printf("     camlod %s, own b13 %s, dyn %s, noview %s, ps %s, again %s\n", lrpc::WhyName(pc.why), lrpc::WhyName(po.why), lrpc::WhyName(pd.why),
           lrpc::WhyName(pn.why), lrpc::WhyName(pp.why), lrpc::WhyName(again.why));
  // A view-dependent varying: cloned (its position exact), flagged for the pixel-shader side.
  int vstep = pv.why == lrpc::kOk && pv.viewVaryings ? 0 : 1;
  if (!vstep) {
    uint8_t tcL[pep::kTcBytes], tcR[pep::kTcBytes];
    peptest::MakeTcLr(0, false, tcL);
    peptest::MakeTcLr(0, true, tcR);
    vstep = CloneCheck(vary, pv.blob, tcL, tcR);
  }
  Check(vstep == 0, "lrp clone: a view-dependent varying is cloned (own outputs = LEFT, second position = RIGHT) and "
                    "flagged for S7's pixel-shader side");
}

// A CreateVertexShaderEx stand-in: WARP's CreateVertexShader (the NV semantics are names to it); fails on demand.
std::atomic<int> g_fakeFail{0}, g_fakeCalls{0};
int __cdecl FakeCreate(ID3D11Device* dev, const void* code, SIZE_T size, ID3D11ClassLinkage* link, const nvsps::CreateVsEx* args,
                       ID3D11VertexShader** out) {
  ++g_fakeCalls;
  if (!args || args->numCustomSemantics != 2 || args->pCustomSemantics[0].type != nvsps::kSemXyzwRight ||
      strcmp(args->pCustomSemantics[1].name, "NV_VIEWPORT_MASK") != 0)
    return -5;
  if (g_fakeFail.load()) return -1;
  return SUCCEEDED(dev->CreateVertexShader(code, size, link, out)) ? 0 : -2;
}

void CacheTest() {
  if (!peptest::MakeRig()) return;
  ID3D11Device* dev = g_rig.dev;
  const std::vector<uint8_t> plain = peptest::Compile("vs_plain", "vs_5_0"), inst = peptest::Compile("vs_inst", "vs_5_0"),
                             camlod = peptest::Compile("vs_camlod", "vs_5_0"), vary = peptest::Compile("vs_vary", "vs_5_0");
  ID3D11VertexShader *sPlainA = nullptr, *sPlainB = nullptr, *sInst = nullptr, *sCam = nullptr, *sVary = nullptr, *sUnknown = nullptr;
  dev->CreateVertexShader(plain.data(), plain.size(), nullptr, &sPlainA);
  dev->CreateVertexShader(plain.data(), plain.size(), nullptr, &sPlainB);
  dev->CreateVertexShader(inst.data(), inst.size(), nullptr, &sInst);
  dev->CreateVertexShader(camlod.data(), camlod.size(), nullptr, &sCam);
  dev->CreateVertexShader(vary.data(), vary.size(), nullptr, &sVary);
  dev->CreateVertexShader(plain.data(), plain.size(), nullptr, &sUnknown);
  if (!sPlainA || !sPlainB || !sInst || !sCam || !sVary || !sUnknown) {
    Check(false, "lrp clone cache: WARP stock shaders");
    return;
  }
  bool ok = true;
  int step = 0;
  auto fail = [&](int s) {
    if (ok) step = s;
    ok = false;
  };
  {
    lrpc::Cache cache;
    // Registration: two objects of one bytecode = one patch.
    if (!cache.Register(sPlainA, plain.data(), plain.size()) || !cache.Register(sPlainB, plain.data(), plain.size()) ||
        !cache.Register(sInst, inst.data(), inst.size()) || !cache.Register(sCam, camlod.data(), camlod.size()) ||
        !cache.Register(sVary, vary.data(), vary.size()) || cache.Register(sPlainA, "notdxbc", 7))
      fail(1);
    lrpc::Counters c = cache.Snapshot();
    if (c.misses != 4 || c.hits != 1 || c.prepared[lrpc::kOk] != 3 || c.prepared[pep::kPwFlow] != 1) fail(2);
    if (cache.Lookup(sPlainA) != cache.Lookup(sPlainB) || cache.Lookup(sPlainA) == nullptr || cache.Lookup(sUnknown)) fail(3);
    // Before NvAPI is allowed: stock, nothing queued.
    int why = -1;
    if (cache.Bind(sPlainA, false, &why) || why != lrpc::kRfNvapiGate || cache.Snapshot().queued != 0) fail(4);
    if (cache.Pump(dev, &FakeCreate, 8) != 0 || g_fakeCalls.load() != 0) fail(5);
    cache.SetNvapiAllowed(true);
    // First bind: pending (queued once however often bound), Pump creates, the next bind hands the clone out.
    if (cache.Bind(sPlainA, false, &why) || why != lrpc::kRfPending) fail(6);
    if (cache.Bind(sPlainB, false, &why) || why != lrpc::kRfPending || cache.Snapshot().queued != 1) fail(7);
    if (cache.Bind(sCam, false, &why) || why != pep::kPwFlow) fail(8);
    if (cache.Bind(sUnknown, false, &why) || why != lrpc::kRfNotRegistered) fail(9);
    if (cache.Bind(sVary, false, &why) || why != lrpc::kRfVaryings) fail(10);
    if (cache.Bind(sVary, true, &why) || why != lrpc::kRfPending) fail(11);  // the PS selects its view: allowed
    if (cache.Pump(dev, &FakeCreate, 8) != 2) fail(12);
    ID3D11VertexShader* clone = cache.Bind(sPlainB, false, &why);
    if (!clone || why != lrpc::kOk || clone == sPlainB || cache.Bind(sPlainA, false) != clone) fail(13);
    if (!cache.Bind(sVary, true) || cache.Bind(sVary, false)) fail(14);
    // A creation refusal: the inst clone.
    g_fakeFail = 1;
    cache.Bind(sInst, true);  // the instanced clone hands a view-dependent value on (row 38 in its uv)
    if (cache.Pump(dev, &FakeCreate, 8) != 0 || cache.Bind(sInst, true, &why) || why != lrpc::kRfCreate) fail(15);
    g_fakeFail = 0;
    c = cache.Snapshot();
    if (c.created != 2 || c.createFailed != 1 || c.queued != 0) fail(16);
    // The refusal list by hash: the plain clone goes, its object is released; a later bytecode on the list too.
    const uint64_t kPlain = lrpc::BytecodeKey(plain.data(), plain.size());
    cache.Block(kPlain);
    if (cache.Bind(sPlainA, false, &why) || why != lrpc::kRfBlocked || cache.Find(kPlain)->vs.load()) fail(17);
    const std::vector<uint8_t> size = peptest::Compile("vs_size", "vs_5_0");
    cache.Block(lrpc::BytecodeKey(size.data(), size.size()));
    const lrpc::Clone* cs = cache.Prepare(size.data(), size.size());
    if (!cs || cs->why != lrpc::kRfBlocked || !cs->blob.empty()) fail(18);
    // Device objects released (device loss / lever off) and created again on the next binds.
    cache.ReleaseDeviceObjects();
    if (cache.Bind(sVary, true, &why) || why != lrpc::kRfPending || cache.Pump(dev, &FakeCreate, 8) != 1 || !cache.Bind(sVary, true)) fail(19);
    // A reused pointer is mapped again (sCam now stands for the inst bytecode).
    if (!cache.Register(sCam, inst.data(), inst.size()) || cache.Lookup(sCam) != cache.Lookup(sInst)) fail(20);
    // Every bind counted once: handed out + refused by reason = binds.
    c = cache.Snapshot();
    uint64_t sum = c.cloned;
    for (uint64_t r : c.refused) sum += r;
    if (sum != c.binds || c.cloned != 4 || c.refused[lrpc::kRfPending] != 5 || c.refused[lrpc::kRfBlocked] != 1 ||
        c.refused[lrpc::kRfNvapiGate] != 1 || c.refused[lrpc::kRfVaryings] != 2 || c.refused[lrpc::kRfCreate] != 1 ||
        c.prepared[lrpc::kRfBlocked] != 2)
      fail(21);
    if (!ok || step == 21)
      printf("     binds %llu cloned %llu pending %llu blocked %llu gate %llu varyings %llu create %llu; prepared blocked %llu\n",
             (unsigned long long)c.binds, (unsigned long long)c.cloned, (unsigned long long)c.refused[lrpc::kRfPending],
             (unsigned long long)c.refused[lrpc::kRfBlocked], (unsigned long long)c.refused[lrpc::kRfNvapiGate],
             (unsigned long long)c.refused[lrpc::kRfVaryings], (unsigned long long)c.refused[lrpc::kRfCreate],
             (unsigned long long)c.prepared[lrpc::kRfBlocked]);
  }
  // A full pointer table: the extra object draws stock, named.
  {
    lrpc::Cache tiny(1);  // two slots
    ID3D11VertexShader* fakes[3] = {sPlainA, sPlainB, sInst};
    const bool r0 = tiny.Register(fakes[0], plain.data(), plain.size()), r1 = tiny.Register(fakes[1], plain.data(), plain.size()),
               r2 = tiny.Register(fakes[2], inst.data(), inst.size());
    int why = -1;
    tiny.Bind(fakes[2], false, &why);
    if (!r0 || !r1 || r2 || why != lrpc::kRfTableFull) fail(22);
  }
  if (step) printf("     lrp clone cache: step %d\n", step);
  Check(ok, "lrp clone cache: one patch per bytecode (hit / miss), object -> clone map (pointer reuse), NvAPI gate, "
            "pending -> Pump -> clone, creation refusal, refusal list by hash, device objects released and made again, "
            "full table, varyings only with a view-selecting pixel shader, every bind counted once");
  for (ID3D11VertexShader* s : {sPlainA, sPlainB, sInst, sCam, sVary, sUnknown}) s->Release();
}

void B13Test() {
  if (!peptest::MakeRig()) return;
  uint8_t tcL[pep::kTcBytes], tcR[pep::kTcBytes];
  peptest::MakeTcLr(1, false, tcL);
  peptest::MakeTcLr(1, true, tcR);
  std::vector<uint8_t> b = B13(tcR, 0x00030001u);
  uint32_t m = 0, z[3] = {1, 1, 1};
  memcpy(&m, b.data() + 16 * lrpc::kMaskRow, 4);
  memcpy(z, b.data() + 16 * lrpc::kMaskRow + 4, 12);
  Check(b.size() == 2192 && memcmp(b.data(), tcR, pep::kTcBytes) == 0 && m == 0x00030001u && !z[0] && !z[1] && !z[2],
        "lrp clone: b13 = the right periphery's TerrainContext verbatim (136 rows) + the mask in row 136 (2192 bytes)");
  // The pair check: equal outside the L/R list; a bit in an unlisted row (3) or an unlisted component (row 16 x) refuses.
  uint8_t r2[pep::kTcBytes];
  memcpy(r2, tcR, sizeof(r2));
  r2[16 * 3 + 1] ^= 4;
  uint8_t r3[pep::kTcBytes];
  memcpy(r3, tcR, sizeof(r3));
  r3[16 * 16] ^= 1;
  uint8_t r4[pep::kTcBytes];
  memcpy(r4, tcR, sizeof(r4));
  r4[16 * 16 + 8] ^= 1;  // row 16 z: listed (the mirrored centre)
  Check(lrpc::VerifyPair(tcL, tcR) == 0 && lrpc::VerifyPair(tcL, r2) == 4 && lrpc::VerifyPair(tcL, r3) == 17 &&
            lrpc::VerifyPair(tcL, r4) == 0,
        "lrp clone: the L/R pair check accepts the census pair, refuses a bit outside the L/R rows (row 3, row 16 x), "
        "ignores the listed components");
  // The buffer on the immediate context.
  lrpc::B13Buffer buf;
  int step = buf.Create(g_rig.dev) ? 0 : 1;
  if (!step && buf.Update(g_rig.ctx, tcL, r2) != 4) step = 2;
  if (!step && (buf.Update(g_rig.ctx, tcL, tcR) != 0 || buf.Frames() != 1 || buf.RefusedFrames() != 1)) step = 3;
  if (!step) {
    D3D11_BUFFER_DESC d = {lrpc::kB13Bytes, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    ID3D11Buffer* st = nullptr;
    if (FAILED(g_rig.dev->CreateBuffer(&d, nullptr, &st))) step = 4;
    D3D11_MAPPED_SUBRESOURCE mp{};
    if (!step) {
      g_rig.ctx->CopyResource(st, buf.Get());
      if (FAILED(g_rig.ctx->Map(st, 0, D3D11_MAP_READ, 0, &mp))) step = 5;
    }
    if (!step) {
      const std::vector<uint8_t> want = B13(tcR);
      if (memcmp(mp.pData, want.data(), lrpc::kB13Bytes) != 0 || memcmp(buf.Bytes(), want.data(), lrpc::kB13Bytes) != 0) step = 6;
      g_rig.ctx->Unmap(st, 0);
    }
    if (st) st->Release();
  }
  if (step) printf("     b13 buffer: step %d\n", step);
  Check(step == 0, "lrp clone: the b13 buffer refuses a frame whose contexts are not a pair (nothing written) and holds "
                   "the built bytes after an update (WARP read-back)");
}

// ---------------------------------------------------------------------------
// The model family (cPerView at b7; S3's census): clones against b7, the family order, the cross-buffer refusals.
// ---------------------------------------------------------------------------
// A stand-in for S3's lrp::kPvRowsLrMin (its file is on another branch): gViewProj and the camera position.
constexpr pep::ViewRow kPvTestRows[] = {{24, 0xf}, {25, 0xf}, {26, 0xf}, {27, 0xf}, {98, 0x7}};
lrpc::ViewBuffer PvFamily() {
  pep::PatchOpts o;
  o.cb = 7, o.rows = kPvTestRows, o.nRows = sizeof(kPvTestRows) / sizeof(kPvTestRows[0]);
  return lrpc::FromOpts(o, lrpc::kPvRows);
}
// cPerView of the left / right periphery: rows 24-27 a view-projection of the census pair (rows 20-23 of the
// TerrainContext), row 98 the eye position; every other row the same noise in both.
void MakePv(int frame, bool right, float* pv /* 640 floats */) {
  uint8_t tc[pep::kTcBytes];
  peptest::MakeTcLr(frame, right, tc);
  uint32_t seed = 0x777;
  for (int i = 0; i < 640; ++i) {
    seed = seed * 1664525u + 1013904223u;
    pv[i] = static_cast<float>(static_cast<int>(seed >> 8 & 0xffff) - 32768) / 16384.0f;
  }
  memcpy(pv + 24 * 4, tc + 16 * 20, 64);
  const float eye[4] = {1000.0f + (right ? 0.064f : 0.0f), 50.0f, -2000.0f, pv[98 * 4 + 3]};
  memcpy(pv + 98 * 4, eye, 16);
}
// A vertex shader over the rig's vertices with the per-view buffer at `slot` (and the TerrainContext at b11).
bool RunVsAt(const std::vector<uint8_t>& blob, UINT slot, const void* pv, UINT pvBytes, const uint8_t* tc, UINT injectSlot,
             const std::vector<uint8_t>* inject, std::vector<uint8_t>& out, UINT* stride) {
  peptest::SoDecl decl;
  if (!peptest::MakeSoDecl(blob, decl)) return false;
  *stride = decl.stride;
  ID3D11Device* dev = g_rig.dev;
  ID3D11VertexShader* vs = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer *so = nullptr, *stage = nullptr, *cbPv = nullptr, *cbTc = nullptr, *cbInj = nullptr;
  const D3D11_INPUT_ELEMENT_DESC ied[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                          {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  bool ok = SUCCEEDED(dev->CreateVertexShader(blob.data(), blob.size(), nullptr, &vs)) &&
            SUCCEEDED(dev->CreateGeometryShaderWithStreamOutput(blob.data(), blob.size(), decl.e.data(), static_cast<UINT>(decl.e.size()),
                                                                &decl.stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &gs)) &&
            SUCCEEDED(dev->CreateInputLayout(ied, 2, blob.data(), blob.size(), &il));
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = decl.stride * kVerts * kInst, bd.BindFlags = D3D11_BIND_STREAM_OUTPUT;
  ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &so));
  bd.BindFlags = 0, bd.Usage = D3D11_USAGE_STAGING, bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &stage));
  auto cbuf = [&](const void* data, UINT bytes, ID3D11Buffer** b) {
    D3D11_BUFFER_DESC cd{};
    cd.ByteWidth = bytes, cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA sd{data, 0, 0};
    return SUCCEEDED(dev->CreateBuffer(&cd, &sd, b));
  };
  ok = ok && cbuf(pv, pvBytes, &cbPv) && cbuf(tc, pep::kTcBytes, &cbTc);
  if (ok && inject) ok = cbuf(inject->data(), static_cast<UINT>(inject->size()), &cbInj);
  if (ok) {
    ID3D11DeviceContext* c = g_rig.ctx;
    c->ClearState();
    const UINT vstride = 20, off = 0;
    c->IASetInputLayout(il);
    c->IASetVertexBuffers(0, 1, &g_rig.vb, &vstride, &off);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    c->VSSetShader(vs, nullptr, 0);
    c->GSSetShader(gs, nullptr, 0);
    c->VSSetConstantBuffers(6, 1, &g_rig.frame);
    c->VSSetConstantBuffers(11, 1, &cbTc);
    c->VSSetConstantBuffers(slot, 1, &cbPv);
    if (cbInj) c->VSSetConstantBuffers(injectSlot, 1, &cbInj);
    c->VSSetShaderResources(0, 1, &g_rig.instSrv);
    c->SOSetTargets(1, &so, &off);
    c->DrawInstanced(kVerts, kInst, 0, 0);
    c->ClearState();
    c->CopyResource(stage, so);
    D3D11_MAPPED_SUBRESOURCE m{};
    ok = SUCCEEDED(c->Map(stage, 0, D3D11_MAP_READ, 0, &m));
    if (ok) {
      out.assign(static_cast<const uint8_t*>(m.pData), static_cast<const uint8_t*>(m.pData) + bd.ByteWidth);
      c->Unmap(stage, 0);
    }
  }
  for (IUnknown* u : {static_cast<IUnknown*>(vs), static_cast<IUnknown*>(gs), static_cast<IUnknown*>(il), static_cast<IUnknown*>(so),
                      static_cast<IUnknown*>(stage), static_cast<IUnknown*>(cbPv), static_cast<IUnknown*>(cbTc), static_cast<IUnknown*>(cbInj)})
    if (u) u->Release();
  return ok;
}

void ModelFamily() {
  if (!peptest::MakeRig()) return;
  const std::vector<uint8_t> model = CompileLr("vs_model"), modelCam = CompileLr("vs_model_cam"), mixed = CompileLr("vs_mixed"),
                             tcPvCam = CompileLr("vs_tc_pvcam"), pvBranch = CompileLr("vs_pvbranch"),
                             plain = peptest::Compile("vs_plain", "vs_5_0");
  if (model.empty() || modelCam.empty() || mixed.empty() || tcPvCam.empty() || pvBranch.empty()) {
    Check(false, "lrp clone: model-family test shaders compile");
    return;
  }
  const lrpc::ViewBuffer fams[2] = {lrpc::kTcLr, PvFamily()};
  // The model shapes against the model family: own outputs = stock LEFT (left cPerView at b7), second position = stock
  // RIGHT (right cPerView), b13 = the right cPerView (160 rows) + mask (row 160).
  int step = 0;
  for (int k = 0; k < 2 && !step; ++k) {
    const std::vector<uint8_t>& stock = k ? modelCam : model;
    const lrpc::Prepared p = lrpc::PrepareBlob(stock.data(), stock.size(), fams, 2);
    if (p.why != lrpc::kOk || p.family != 1 || (p.viewVaryings != 0) != (k == 1)) {
      printf("     model %d: %s family %d varyings 0x%x\n", k, lrpc::WhyName(p.why), p.family, p.viewVaryings);
      step = 10 + k;
      break;
    }
    for (int frame = 0; frame < 2 && !step; ++frame) {
      float pvL[640], pvR[640];
      uint8_t tc[pep::kTcBytes];
      MakePv(frame, false, pvL);
      MakePv(frame, true, pvR);
      peptest::MakeTcLr(frame, false, tc);
      if (lrpc::VerifyPair(reinterpret_cast<uint8_t*>(pvL), reinterpret_cast<uint8_t*>(pvR), fams[1]) != 0) step = 20;
      std::vector<uint8_t> inj(fams[1].B13Bytes());
      lrpc::BuildB13(reinterpret_cast<uint8_t*>(pvR), fams[1], lrpc::kDefaultMask, inj.data());
      std::vector<uint8_t> a, b, c;
      UINT sa = 0, sb = 0, sc = 0;
      if (!step && (!RunVsAt(stock, 7, pvL, sizeof(pvL), tc, 0, nullptr, a, &sa) || !RunVsAt(stock, 7, pvR, sizeof(pvR), tc, 0, nullptr, b, &sb) ||
                    !RunVsAt(p.blob, 7, pvL, sizeof(pvL), tc, lrpc::kSlot, &inj, c, &sc)))
        step = 21;
      if (!step && sc != sa + 20) step = 22;
      bool differs = false;
      for (UINT v = 0; v < kVerts * kInst && !step; ++v) {
        const uint8_t* pa = a.data() + static_cast<size_t>(v) * sa;
        const uint8_t* pb = b.data() + static_cast<size_t>(v) * sb;
        const uint8_t* pc = c.data() + static_cast<size_t>(v) * sc;
        if (memcmp(pc, pa, sa) != 0) step = 23;
        else if (memcmp(pc + sa, pb, 16) != 0) step = 24;
        else if (memcmp(pc + sa + 16, &lrpc::kDefaultMask, 4) != 0) step = 25;
        differs |= memcmp(pa, pb, 8) != 0;
      }
      if (!step && !differs) step = 26;
    }
  }
  if (step) printf("     model family: step %d\n", step);
  Check(step == 0, "lrp clone: model family (cPerView at b7): own outputs = stock LEFT, second position = stock RIGHT, "
                   "byte for byte with b13 = the right cPerView (160 rows) + mask; the camera in a varying is flagged");
  // Family order and the cross-buffer rules.
  const lrpc::Prepared pt = lrpc::PrepareBlob(plain.data(), plain.size(), fams, 2),
                       pm = lrpc::PrepareBlob(mixed.data(), mixed.size(), fams, 2),
                       pc = lrpc::PrepareBlob(tcPvCam.data(), tcPvCam.size(), fams, 2),
                       pb = lrpc::PrepareBlob(pvBranch.data(), pvBranch.size(), fams, 2),
                       pmTcOnly = lrpc::PrepareBlob(model.data(), model.size());
  int cstep = 0;
  if (pt.why != lrpc::kOk || pt.family != 0 || pt.viewVaryings) cstep = 1;
  else if (pm.why != lrpc::kRfOtherBuffer || !pm.blob.empty()) cstep = 2;
  else if (pc.why != lrpc::kOk || pc.family != 0 || !pc.viewVaryings) cstep = 3;
  else if (pb.why != lrpc::kRfOtherBuffer) cstep = 4;
  else if (pmTcOnly.why != pep::kPwNoViewRows || pmTcOnly.family != -1) cstep = 5;
  if (!cstep) {  // the terrain clone with a model camera varying: its position is still exact
    uint8_t tcL[pep::kTcBytes], tcR[pep::kTcBytes];
    peptest::MakeTcLr(0, false, tcL);
    peptest::MakeTcLr(0, true, tcR);
    float pvL[640];
    MakePv(0, false, pvL);
    const std::vector<uint8_t> inj = B13(tcR);
    std::vector<uint8_t> a, b, c;
    UINT sa = 0, sb = 0, sc = 0;
    if (!RunVsAt(tcPvCam, 7, pvL, sizeof(pvL), tcL, 0, nullptr, a, &sa) || !RunVsAt(tcPvCam, 7, pvL, sizeof(pvL), tcR, 0, nullptr, b, &sb) ||
        !RunVsAt(pc.blob, 7, pvL, sizeof(pvL), tcL, lrpc::kSlot, &inj, c, &sc) || sc != sa + 20)
      cstep = 6;
    for (UINT v = 0; v < kVerts * kInst && !cstep; ++v)
      if (memcmp(c.data() + static_cast<size_t>(v) * sc, a.data() + static_cast<size_t>(v) * sa, sa) != 0 ||
          memcmp(c.data() + static_cast<size_t>(v) * sc + sa, b.data() + static_cast<size_t>(v) * sb, 16) != 0)
        cstep = 7;
  }
  if (cstep)
    printf("     families: step %d (plain %s/%d, mixed %s, tc+pv cam %s/%d/0x%x, pv branch %s, model tc-only %s/%d)\n", cstep,
           lrpc::WhyName(pt.why), pt.family, lrpc::WhyName(pm.why), lrpc::WhyName(pc.why), pc.family, pc.viewVaryings,
           lrpc::WhyName(pb.why), lrpc::WhyName(pmTcOnly.why), pmTcOnly.family);
  Check(cstep == 0, "lrp clone: families in order (terrain first, then model); refused when the position or a branch also "
                    "reads the other buffer's per-view rows; another buffer's per-view value in a varying is flagged; a "
                    "model shader with the TerrainContext family alone is not cloned (no per-view row)");
  // The cache with both families: Bind names the family whose b13 goes to b13.
  ID3D11VertexShader *sModel = nullptr, *sPlain = nullptr;
  g_rig.dev->CreateVertexShader(model.data(), model.size(), nullptr, &sModel);
  g_rig.dev->CreateVertexShader(plain.data(), plain.size(), nullptr, &sPlain);
  int fstep = sModel && sPlain ? 0 : 1;
  if (!fstep) {
    lrpc::Cache cache(10, fams, 2);
    cache.SetNvapiAllowed(true);
    cache.Register(sModel, model.data(), model.size());
    cache.Register(sPlain, plain.data(), plain.size());
    cache.Bind(sModel, false);
    cache.Bind(sPlain, false);
    cache.Pump(g_rig.dev, &FakeCreate, 8);
    int wm = -1, wp = -1, fm = -9, fp = -9;
    if (!cache.Bind(sModel, false, &wm, &fm) || !cache.Bind(sPlain, false, &wp, &fp) || fm != 1 || fp != 0 || cache.Families() != 2 ||
        cache.Family(1).cb != 7)
      fstep = 2;
    lrpc::B13Buffer bm;
    float pvL[640], pvR[640];
    MakePv(1, false, pvL);
    MakePv(1, true, pvR);
    if (!fstep && (!bm.Create(g_rig.dev, fams[1]) || bm.Update(g_rig.ctx, reinterpret_cast<uint8_t*>(pvL), reinterpret_cast<uint8_t*>(pvR)) != 0 ||
                   memcmp(bm.Bytes(), pvR, sizeof(pvR)) != 0 || bm.Family().bufRows != 160))
      fstep = 3;
    pvR[5] += 1.0f;  // row 1: not a model per-view row
    if (!fstep && bm.Update(g_rig.ctx, reinterpret_cast<uint8_t*>(pvL), reinterpret_cast<uint8_t*>(pvR)) != 2) fstep = 4;
  }
  if (sModel) sModel->Release();
  if (sPlain) sPlain->Release();
  if (fstep) printf("     cache families: step %d\n", fstep);
  Check(fstep == 0, "lrp clone cache with both families: Bind names the family (model 1, terrain 0); the model b13 buffer "
                    "(2576 bytes) holds the right cPerView and refuses a pair that differs outside its rows");
}

// QV_PEP_ARCHIVE (a copy of metashaders2) and QV_LRPC_FOLDERS (more folders, ';'-separated, *.meta2 / *.dxbc, e.g. the
// gpu-review shader dumps that hold the model effects): every vertex shader through a cache with both families
// (terrain b11, then model b7 with a copy of S3's min row list): reasons per family, patch time, every canonical clone
// accepted by CreateVertexShader on WARP.
// A copy of S3's lrp::kPvRowsLrMin (lrp_capture.h, another stream's file): the cPerView rows that must differ.
constexpr pep::ViewRow kPvMinCopy[] = {
    {8, 0xf},  {9, 0xf},  {10, 0xf}, {11, 0xf}, {12, 0xf}, {13, 0xf}, {14, 0xf}, {15, 0xf}, {16, 0xf}, {17, 0xf},
    {18, 0xf}, {19, 0xf}, {20, 0xf}, {21, 0xf}, {22, 0xf}, {23, 0xf}, {24, 0xf}, {25, 0xf}, {26, 0xf}, {27, 0xf},
    {28, 0xf}, {29, 0xf}, {30, 0xf}, {31, 0xf}, {36, 0xf}, {37, 0xf}, {38, 0xf}, {39, 0xf}, {92, 0xf}, {93, 0xf},
    {94, 0xf}, {95, 0xf}, {98, 0x7}, {109, 0xf}, {110, 0xf}, {111, 0xf}, {112, 0xf}};
void Archive() {
  std::vector<std::wstring> dirs;
  wchar_t buf[4096] = {};
  DWORD n = GetEnvironmentVariableW(L"QV_PEP_ARCHIVE", buf, 4096);
  if (n > 0 && n < 4096) dirs.emplace_back(buf);
  n = GetEnvironmentVariableW(L"QV_LRPC_FOLDERS", buf, 4096);
  if (n > 0 && n < 4096)
    for (std::wstring s(buf); !s.empty();) {
      const size_t e = s.find(L';');
      if (e) dirs.push_back(s.substr(0, e));
      s = e == std::wstring::npos ? L"" : s.substr(e + 1);
    }
  if (dirs.empty() || !peptest::MakeRig()) return;
  pep::PatchOpts pvo;
  pvo.cb = 7, pvo.rows = kPvMinCopy, pvo.nRows = sizeof(kPvMinCopy) / sizeof(kPvMinCopy[0]);
  const lrpc::ViewBuffer fams[2] = {lrpc::kTcLr, lrpc::FromOpts(pvo, lrpc::kPvRows)};
  lrpc::Cache cache(14, fams, 2);
  uint32_t files = 0, vs = 0, accepted = 0, refusedByWarp = 0;
  uint32_t clones[2] = {}, varying[2] = {}, refusedFam[2] = {};
  double patchMs = 0, worstMs = 0;
  LARGE_INTEGER f, t0, t1;
  QueryPerformanceFrequency(&f);
  std::unordered_set<uint64_t> seen;
  for (const std::wstring& dir : dirs)
    for (const wchar_t* pat : {L"\\*.meta2", L"\\*.dxbc"}) {
      WIN32_FIND_DATAW fd;
      HANDLE h = FindFirstFileW((dir + pat).c_str(), &fd);
      if (h == INVALID_HANDLE_VALUE) continue;
      do {
        std::vector<uint8_t> bytes;
        if (!pep::ReadFileBytes(dir + L"\\" + fd.cFileName, bytes, 256ull << 20)) continue;
        ++files;
        for (size_t i = 0; i + 32 <= bytes.size();) {
          const void* hit = memchr(&bytes[i], 'D', bytes.size() - i - 3);
          if (!hit) break;
          i = static_cast<size_t>(static_cast<const uint8_t*>(hit) - bytes.data());
          const uint32_t size = pep::ContainerSize(&bytes[i], bytes.size() - i);
          if (!size) {
            ++i;
            continue;
          }
          const uint8_t* b = &bytes[i];
          i += size;
          if (!pep::ChecksumOk(b, size) || !seen.insert(lrpc::BytecodeKey(b, size)).second) continue;
          std::vector<pep::Chunk> chunks;
          bool isVs = false;
          if (!pep::ParseContainer(b, size, chunks)) continue;
          pep::DeclaresCb(b, chunks, 11, &isVs);
          if (!isVs) continue;
          ++vs;
          QueryPerformanceCounter(&t0);
          const lrpc::Clone* c = cache.Prepare(b, size);
          QueryPerformanceCounter(&t1);
          const double ms = 1000.0 * static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(f.QuadPart);
          patchMs += ms;
          if (ms > worstMs) worstMs = ms;
          if (c && c->why != lrpc::kOk && c->family >= 0 && c->family < 2) ++refusedFam[c->family];
          if (c && c->why == lrpc::kOk && c->family >= 0 && c->family < 2) {
            ++clones[c->family];
            varying[c->family] += c->viewVaryings != 0;
            ID3D11VertexShader* v = nullptr;
            if (SUCCEEDED(g_rig.dev->CreateVertexShader(c->blob.data(), c->blob.size(), nullptr, &v)) && v)
              ++accepted, v->Release();
            else
              ++refusedByWarp;
          }
        }
      } while (FindNextFileW(h, &fd));
      FindClose(h);
    }
  const lrpc::Counters c = cache.Snapshot();
  printf("     lrp clone archive: %u files, %u distinct vertex shaders; terrain family (b11): %u clones (%u with a "
         "view-dependent varying), %u refused; model family (b7, S3 min rows): %u clones (%u with a varying), %u refused; "
         "accepted by WARP CreateVertexShader %u, refused %u; patch %.3f ms mean, %.2f ms worst\n",
         files, vs, clones[0], varying[0], refusedFam[0], clones[1], varying[1], refusedFam[1], accepted, refusedByWarp,
         vs ? patchMs / vs : 0.0, worstMs);
  for (int w = 0; w < lrpc::kRfCount; ++w)
    if (c.prepared[w] && w != lrpc::kOk) printf("     lrp clone archive: %s %llu\n", lrpc::WhyName(w), (unsigned long long)c.prepared[w]);
  Check(c.prepared[lrpc::kRfRemap] == 0 && refusedByWarp == 0,
        "lrp clone archive: no canonical rewrite refused and every canonical clone (both families) accepted by "
        "CreateVertexShader (WARP)");
}

void Run() {
  printf("-- lrp S1: the L/R vertex-shader clone at bind time (canonical b13, cache, per-frame b13) --\n");
  Canonical();
  CacheTest();
  B13Test();
  ModelFamily();
  Archive();
}

}  // namespace lrpctest
