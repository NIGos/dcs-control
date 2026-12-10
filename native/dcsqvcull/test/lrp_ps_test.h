// Left + right periphery in one pass, stream S7 (src\lrp_ps.h; artifacts\audit-2026-12-09\lr-periphery\PLAN.md):
//   - the vertex clone with right copies (WARP, stream output): its own outputs = the stock LEFT run, every right copy =
//     the stock RIGHT run's output, the second position = stock RIGHT, the mask word, byte for byte; both families
//     (TerrainContext b11, cPerView b7: TEXCOORD6/7 current / previous clip position, the camera vector), packed
//     registers, branches and two-destination instructions; with no per-view varying the clone is S1's byte for byte;
//     refusals (a per-view clip distance, another family's per-view row in a varying, a clone of a clone);
//   - the pixel-shader clone (WARP): one merged draw (the VS clone, a geometry shader that plays single-pass stereo:
//     view v gets SV_Position = v ? NV_XYZW_RIGHT : SV_Position, every other output shared, SV_RenderTargetArrayIndex =
//     v; the PS clone with the LEFT buffers + the canonical PS b13) = two stock draws (stock VS + PS with each view's
//     buffers), byte for byte in both slices; negative controls: the stock PS and S1's clone without copies are NOT
//     equal in the right slice; refusals (b10, b13 declared, an indexed / evaluated input, a computed per-view row, a
//     link clash); the tail rule (a computed row past every per-view row);
//   - the PS b13 (layout, the pair check, the buffer read back), the link table, the PS cache (patch once per pair, as
//     is, pending -> created by Pump, blocked, counters);
//   - QV_LRPS_HW=1: the merged draw under REAL single-pass stereo on the NVIDIA GPU (NvAPI clone, SetSinglePassStereoMode
//     2 views, RT index offset 1, independent viewport masks) = two stock draws, byte for byte (quiet lock, no DCS);
//   - QV_LRPS_CENSUS=<out dir> with QV_LRPS_FOLDERS=<dir;dir> (copies of DCS's shader cache / dumps) and
//     QV_LRPS_DRAWS=<classes.csv;...>: the pixel-shader census and the paired-draw shares (ps_census_lr.csv,
//     pairs_by_draws.csv, printed summary).
// QV_LRPS_ONLY=1 runs only these.
#pragma once

#ifndef LRP_CAPTURE_NO_RUNTIME
#define LRP_CAPTURE_NO_RUNTIME  // the census helpers only (no creation observer)
#endif
#include "../src/lrp_capture.h"
#include "../src/lrp_ps.h"

#include <map>
#include <string>

namespace lrpstest {

using peptest::g_rig;

const char kHlsl[] = R"(
cbuffer cPerFrame : register(b6) { float4 gFrame[4]; };
cbuffer cPerView : register(b7) { float4 pv[116]; float4 shm[44]; };  // shm = ShadowMatrix[4] + ShadowMatrixInv ... (row 116 on)
cbuffer TerrainContext : register(b11) { float4 tc[136]; };
struct VIn { float3 pos : POSITION; float2 uv : TEXCOORD0; };
float4 Pv(float4 w, int r) { return float4(dot(w, pv[r]), dot(w, pv[r + 1]), dot(w, pv[r + 2]), dot(w, pv[r + 3])); }
float4 Tc(float4 w) { return float4(dot(w, tc[20]), dot(w, tc[21]), dot(w, tc[22]), dot(w, tc[23])); }

// The model family: gViewProj (24-27) position, the current / previous clip position (motion vectors), the camera.
struct VOutM { float4 pos : SV_Position; float4 uv : TEXCOORD0; float4 clip : TEXCOORD6; float4 prev : TEXCOORD7; float4 cam : COLOR0; };
VOutM vs_model(VIn i) {
  VOutM o;
  float4 w = float4(i.pos, 1);
  o.pos = Pv(w, 24);
  o.uv = float4(i.uv, i.pos.z, 1);
  o.clip = o.pos;
  o.prev = Pv(w, 36);
  float3 d = pv[98].xyz - i.pos;
  o.cam = float4(d, length(d));
  return o;
}
struct POut { float4 a : SV_Target0; float4 b : SV_Target1; };
POut ps_model(VOutM i) {
  POut o;
  float2 mv = i.clip.xy / i.clip.w - i.prev.xy / i.prev.w;
  float fog = exp(-0.01 * length(i.cam.xyz)) + pv[98].y * 0.001;
  int c = max((int)(i.uv.x * 3.99), 0);
  float4 sh = shm[c * 4];                                           // ShadowMatrix rows (116 on): past every per-view row
  o.a = float4(mv, fog, i.pos.x * 0.001 + i.pos.y);
  o.b = sh + float4(pv[24].x, pv[30].y, pv[10].z, i.uv.y + i.cam.w);
  return o;
}
// The TerrainContext family: the camera rows (0-2) in a varying, a shared varying, the camera read in the PS.
struct VOutT { float4 pos : SV_Position; float4 uv : TEXCOORD0; float4 toCam : TEXCOORD1; float4 lit : COLOR0; };
VOutT vs_tc(VIn i) {
  VOutT o;
  float4 w = float4(i.pos, 1);
  o.pos = Tc(w);
  o.uv = float4(i.uv, 0.25, 1);
  o.toCam = float4(dot(w, tc[0]), dot(w, tc[1]), dot(w, tc[2]), 1);
  o.lit = float4(i.uv * tc[60].xy, tc[61].z, 1);                    // shared rows only
  return o;
}
POut ps_tc(VOutT i) {
  POut o;
  o.a = float4(i.toCam.xyz * tc[12].x, dot(i.lit, tc[60]));
  o.b = float4(i.pos.xy * 0.01, i.uv.xy) + tc[13] * 0.125;
  return o;
}
// Branches on shared values, sincos (two destinations) into outputs.
VOutT vs_flow(VIn i) {
  VOutT o;
  float4 w = float4(i.pos, 1);
  float4 v = Tc(w);
  o.pos = v;
  o.uv = float4(i.uv, 0, 1);
  [branch] if (i.uv.x > 0.5) o.toCam = v * 2 + tc[0];
  else o.toCam = float4(sin(v.x), cos(v.y), dot(w, tc[1]), 1);
  float s, c;
  sincos(dot(w, tc[2]) + i.uv.y, s, c);
  o.lit = float4(s, c, i.uv.y, 1);
  return o;
}
// Packed registers: a per-view value next to a shared one in the same register.
struct VOutP { float4 pos : SV_Position; float2 uv : TEXCOORD0; float2 cxy : TEXCOORD1; float3 n : NORMAL0; float d : TEXCOORD2; };
VOutP vs_packed(VIn i) {
  VOutP o;
  float4 w = float4(i.pos, 1);
  o.pos = Tc(w);
  o.uv = i.uv;
  o.cxy = float2(dot(w, tc[0]), dot(w, tc[1]));
  o.n = normalize(i.pos + 1);
  o.d = dot(w, tc[2]);
  return o;
}
// Refusals.
struct VOutC { float4 pos : SV_Position; float4 uv : TEXCOORD0; float clipd : SV_ClipDistance0; };
VOutC vs_clipd(VIn i) {
  VOutC o;
  float4 w = float4(i.pos, 1);
  o.pos = Tc(w);
  o.uv = float4(i.uv, 0, 1);
  o.clipd = dot(w, tc[0]);                                            // a per-view clip distance
  return o;
}
VOutT vs_mixed(VIn i) {                                               // TerrainContext position, the model camera in a varying
  VOutT o;
  float4 w = float4(i.pos, 1);
  o.pos = Tc(w);
  o.uv = float4(i.uv, 0, 1);
  o.toCam = float4(pv[98].xyz - i.pos, 1);
  o.lit = float4(1, 1, 1, 1);
  return o;
}
VOutT vs_tcplain(VIn i) {                                             // no per-view varying
  VOutT o;
  float4 w = float4(i.pos, 1);
  o.pos = Tc(w);
  o.uv = float4(i.uv, 0, 1);
  o.toCam = float4(i.pos, 1);
  o.lit = float4(i.uv * tc[60].xy, 0, 1);
  return o;
}
cbuffer cB10 : register(b10) { float4 b10[8]; };
cbuffer cOwn13 : register(b13) { float4 own13[2]; };
POut ps_b10(VOutT i) { POut o; o.a = i.toCam + b10[1]; o.b = i.uv; return o; }
POut ps_b13(VOutT i) { POut o; o.a = i.toCam + own13[1]; o.b = i.uv; return o; }
POut ps_dynview(VOutM i) { POut o; o.a = pv[24 + (int)(i.uv.x * 3)]; o.b = i.clip; return o; }
POut ps_eval(VOutM i) { POut o; o.a = EvaluateAttributeCentroid(i.clip); o.b = i.uv; return o; }
POut ps_plainps(VOutM i) { POut o; o.a = i.uv; o.b = float4(1, 2, 3, 4); return o; }
struct PIdx { float4 pos : SV_Position; float4 uv : TEXCOORD0; float4 cp[2] : TEXCOORD6; };
POut ps_idx(PIdx i) {                                                 // an input array read by a computed index
  POut o;
  o.a = i.cp[(uint)(i.uv.x * 1.99)];
  o.b = i.uv;
  return o;
}
)";

std::vector<uint8_t> Compile(const char* entry, const char* target, const char* src = kHlsl, size_t n = 0) {
  std::vector<uint8_t> out;
  ID3DBlob *code = nullptr, *err = nullptr;
  if (SUCCEEDED(g_rig.compile(src, n ? n : strlen(src), "lrps", nullptr, nullptr, entry, target, 0, 0, &code, &err)) && code)
    out.assign(static_cast<const uint8_t*>(code->GetBufferPointer()), static_cast<const uint8_t*>(code->GetBufferPointer()) + code->GetBufferSize());
  else if (err)
    printf("     compile %s: %s\n", entry, static_cast<const char*>(err->GetBufferPointer()));
  if (code) code->Release();
  if (err) err->Release();
  return out;
}

// QV_LRPS_DEBUG=1: the disassembly of a blob (failures only).
void Dis(const char* what, const std::vector<uint8_t>& b) {
  if (!getenv("QV_LRPS_DEBUG") || b.empty()) return;
  static pD3DDisassemble dis = nullptr;
  if (!dis)
    if (HMODULE m = LoadLibraryW(L"d3dcompiler_47.dll")) dis = reinterpret_cast<pD3DDisassemble>(GetProcAddress(m, "D3DDisassemble"));
  ID3DBlob* t = nullptr;
  if (dis && SUCCEEDED(dis(b.data(), b.size(), 0, nullptr, &t)) && t) {
    printf("---- %s\n%s\n", what, static_cast<const char*>(t->GetBufferPointer()));
    t->Release();
  } else {
    printf("---- %s: not disassembled\n", what);
  }
}

// ---------------------------------------------------------------------------
// Synthetic left / right buffers: equal outside the families' L/R row lists, different in every listed component
// ---------------------------------------------------------------------------
constexpr uint32_t kPvRows = lrps::kPvBufRows;  // 160
void Noise(float* f, size_t n, uint32_t seed) {
  for (size_t i = 0; i < n; ++i) {
    seed = seed * 1664525u + 1013904223u;
    f[i] = static_cast<float>(static_cast<int>(seed >> 8 & 0xffff) - 32768) / 16384.0f;
  }
}
// A clip matrix as four rows (x, y, z, w coefficients of (pos, 1)), with perspective; `off`: the eye's x offset.
void Clip(float* rows, float off, float shift) {
  const float m[16] = {1.0f, 0.05f, 0.1f, off + shift, 0.02f, 1.0f, -0.1f, 0.01f, 0, 0, 0.5f, 0.25f, 0, 0, 0.3f, 1.0f};
  memcpy(rows, m, sizeof(m));
}
void MakePv(int view, float* pv /* kPvRows * 4 */) {
  Noise(pv, kPvRows * 4, 0x1234567);
  if (view)
    for (uint32_t i = 0; i < lrps::kNumPvRowsLrPs; ++i)
      for (int k = 0; k < 4; ++k)
        if (lrps::kPvRowsLrPs[i].comps >> k & 1) pv[lrps::kPvRowsLrPs[i].row * 4 + k] += 0.37f;
  Clip(pv + 24 * 4, view ? 0.03f : -0.03f, 0);
  Clip(pv + 36 * 4, view ? 0.03f : -0.03f, 0.01f);
  const float eye[3] = {view ? 0.032f : -0.032f, 1.7f, -3.0f};
  memcpy(pv + 98 * 4, eye, 12);
}
void MakeTc(int view, uint8_t* tc /* pep::kTcBytes */) {
  float* f = reinterpret_cast<float*>(tc);
  Noise(f, pep::kTcBytes / 4, 0x7654321);
  if (view)
    for (const pep::ViewRow& r : pep::kTcViewRowsLr)
      for (int k = 0; k < 4; ++k)
        if (r.comps >> k & 1) f[r.row * 4 + k] += 0.37f;
  Clip(f + 20 * 4, view ? 0.03f : -0.03f, 0);
}
lrpc::ViewBuffer PvFamily() {
  lrpc::ViewBuffer v;
  v.cb = 7, v.rows = lrps::kPvRowsLrPs, v.nRows = lrps::kNumPvRowsLrPs, v.bufRows = kPvRows;
  return v;
}
const lrpc::ViewBuffer kFams[2] = {lrpc::kTcLr, PvFamily()};

struct Buffers {
  float pv[2][kPvRows * 4];
  uint8_t tc[2][pep::kTcBytes];
  Buffers() {
    for (int v = 0; v < 2; ++v) MakePv(v, pv[v]), MakeTc(v, tc[v]);
  }
  // The VS family's b13 (the right copy + mask), canonical.
  std::vector<uint8_t> VsB13(int family) const {
    const lrpc::ViewBuffer& vb = kFams[family];
    std::vector<uint8_t> b(vb.B13Bytes());
    lrpc::BuildB13(family ? reinterpret_cast<const uint8_t*>(pv[1]) : tc[1], vb, lrpc::kDefaultMask, b.data());
    return b;
  }
  std::vector<uint8_t> PsB13(const lrps::PsLayout& lay, int* code = nullptr) const {
    std::vector<uint8_t> b(lay.Bytes());
    const uint8_t* l[2] = {reinterpret_cast<const uint8_t*>(pv[0]), tc[0]};
    const uint8_t* r[2] = {reinterpret_cast<const uint8_t*>(pv[1]), tc[1]};
    const int c = lrps::BuildPsB13(lay, l, r, b.data());
    if (code) *code = c;
    return b;
  }
};

// ---------------------------------------------------------------------------
// The vertex clone with copies (stream output on WARP)
// ---------------------------------------------------------------------------
struct ElemAt {
  std::vector<lrps::SigEl> els;
  std::vector<uint32_t> off;  // byte offset of each element in the stream-output record
  uint32_t stride = 0;
};
bool Layout(const std::vector<uint8_t>& blob, ElemAt& a) {
  std::vector<pep::Chunk> ch;
  if (!pep::ParseContainer(blob.data(), blob.size(), ch)) return false;
  for (const pep::Chunk& c : ch) {
    if (c.fourcc != pep::FourCc('O', 'S', 'G', 'N')) continue;
    if (!lrps::ReadSig(blob.data() + c.off, c.size, a.els)) return false;
    for (const lrps::SigEl& e : a.els) {
      uint32_t n = 0;
      for (int k = 0; k < 4; ++k) n += e.mask >> k & 1;
      a.off.push_back(a.stride);
      a.stride += 4 * n;
    }
    return true;
  }
  return false;
}
// The clone against the stock shader: 0 = every byte as required, else a step number.
int CopiesCheck(const std::vector<uint8_t>& stock, const lrpc::Prepared& p, int family, const Buffers& b, int* copies) {
  if (p.why != lrpc::kOk) return 100 + p.why;
  ElemAt sa, ca;
  if (!Layout(stock, sa) || !Layout(p.blob, ca)) return 1;
  std::vector<uint8_t> L, R, C;
  UINT stL = 0, stR = 0, stC = 0;
  const UINT pvBytes = kPvRows * 16;
  const std::vector<uint8_t> inj = b.VsB13(family);
  if (!lrpctest::RunVsAt(stock, 7, b.pv[0], pvBytes, b.tc[0], 0, nullptr, L, &stL)) return 2;
  if (!lrpctest::RunVsAt(stock, 7, b.pv[1], pvBytes, b.tc[1], 0, nullptr, R, &stR)) return 10;
  if (!lrpctest::RunVsAt(p.blob, 7, b.pv[0], pvBytes, b.tc[0], lrpc::kSlot, &inj, C, &stC)) return 11;
  if (stL != sa.stride || stC != ca.stride) return 3;
  *copies = 0;
  bool differs = false;
  const UINT n = peptest::kVerts * peptest::kInst;
  for (UINT v = 0; v < n; ++v) {
    const uint8_t* pl = L.data() + static_cast<size_t>(v) * stL;
    const uint8_t* pr = R.data() + static_cast<size_t>(v) * stR;
    const uint8_t* pc = C.data() + static_cast<size_t>(v) * stC;
    if (memcmp(pc, pl, stL) != 0) return 4;  // own outputs = stock LEFT
    for (size_t i = sa.els.size(); i < ca.els.size(); ++i) {
      const lrps::SigEl& e = ca.els[i];
      const uint8_t* got = pc + ca.off[i];
      if (e.name == "NV_XYZW_RIGHT") {
        if (memcmp(got, pr + sa.off[0], 16) != 0) return 5;  // second position = stock RIGHT (SV_Position first)
      } else if (e.name == "NV_VIEWPORT_MASK") {
        if (memcmp(got, &lrpc::kDefaultMask, 4) != 0) return 6;
      } else {
        size_t s = 0;  // the stock element this copies: register index / 4, the same mask
        while (s < sa.els.size() && !(sa.els[s].reg == e.index / 4 && sa.els[s].mask == e.mask)) ++s;
        if (s == sa.els.size()) return 7;
        const uint32_t bytes = (i + 1 < ca.els.size() ? ca.off[i + 1] : ca.stride) - ca.off[i];
        if (memcmp(got, pr + sa.off[s], bytes) != 0) return 8;  // the copy = stock RIGHT's output
        if (v == 0) ++*copies;
        differs |= memcmp(pl + sa.off[s], pr + sa.off[s], bytes) != 0;
      }
    }
  }
  return p.viewVaryings && !differs ? 9 : 0;  // the copies must carry values that differ, or the test proves nothing
}

void VsCopies() {
  if (!peptest::MakeRig()) {
    Check(false, "lrp ps: WARP device and compiler");
    return;
  }
  const Buffers b;
  struct Case {
    const char* entry;
    int family;
    int copies;  // expected copied elements
  } cases[] = {{"vs_model", 1, 3}, {"vs_tc", 0, 1}, {"vs_flow", 0, 2}};  // vs_packed: stream output refuses the STOCK packed shader on WARP (harness limit; open)
  int failed = 0;
  for (const Case& cs : cases) {
    const std::vector<uint8_t> stock = Compile(cs.entry, "vs_5_0");
    const lrpc::Prepared p = lrps::PrepareBlobLr(stock.data(), stock.size(), kFams, 2);
    int copies = -1;
    int step = stock.empty() ? 99 : p.family != cs.family ? 98 : !pep::ChecksumOk(p.blob.data(), p.blob.size()) ? 97 : 0;
    if (!step) step = CopiesCheck(stock, p, cs.family, b, &copies);
    if (!step && copies != cs.copies) step = 96;
    const lrps::Link l = p.why == lrpc::kOk ? lrps::LinkOf(p.blob) : lrps::Link();
    if (!step && (!l.ok || static_cast<uint32_t>(__popcnt(l.copyMask)) != static_cast<uint32_t>(__popcnt(p.viewVaryings)))) step = 95;
    if (step) {
      printf("     lrp ps copies %s: step %d (%s, %d copies)\n", cs.entry, step, lrps::WhyName(p.why), copies);
      Dis(cs.entry, stock), Dis("clone", p.blob);
      ++failed;
    }
  }
  Check(failed == 0,
        "lrp ps: VS clone with right copies: own outputs = stock LEFT, each copy = stock RIGHT's output, second position "
        "= stock RIGHT, mask word, byte for byte (WARP; model family TEXCOORD6/7 + camera, TerrainContext camera, "
        "branches + sincos; 384 vertices each)");

  // No per-view varying: S1's clone, byte for byte.
  int same = 0, total = 0;
  for (const char* e : {"vs_tcplain"}) {
    const std::vector<uint8_t> s = Compile(e, "vs_5_0");
    const lrpc::Prepared a = lrps::PrepareBlobLr(s.data(), s.size(), kFams, 2), c = lrpc::PrepareBlob(s.data(), s.size(), kFams, 2);
    ++total, same += a.why == lrpc::kOk && c.why == lrpc::kOk && a.blob == c.blob && a.viewVaryings == 0;
  }
  for (const char* e : {"vs_plain", "vs_lod", "vs_size"}) {
    const std::vector<uint8_t> s = peptest::Compile(e, "vs_5_0");
    const lrpc::Prepared a = lrps::PrepareBlobLr(s.data(), s.size()), c = lrpc::PrepareBlob(s.data(), s.size());
    ++total, same += a.why == lrpc::kOk && c.why == lrpc::kOk && a.blob == c.blob;
  }
  Check(same == total, "lrp ps: a clone without a per-view varying is S1's clone byte for byte (4 shapes)");

  // Refusals.
  const std::vector<uint8_t> clipd = Compile("vs_clipd", "vs_5_0"), mixed = Compile("vs_mixed", "vs_5_0"),
                             model = Compile("vs_model", "vs_5_0");
  const lrpc::Prepared pc = lrps::PrepareBlobLr(clipd.data(), clipd.size(), kFams, 2), pm = lrps::PrepareBlobLr(mixed.data(), mixed.size(), kFams, 2);
  const lrpc::Prepared s1m = lrpc::PrepareBlob(mixed.data(), mixed.size(), kFams, 2);
  const lrps::VsResult once = lrps::PatchVsLr(model.data(), model.size(), PvFamily().Opts());
  const lrps::VsResult twice = once.why == pep::kPwOk ? lrps::PatchVsLr(once.blob.data(), once.blob.size(), PvFamily().Opts()) : lrps::VsResult();
  Check(pc.why == pep::kPwDest && pc.blob.empty() && pm.why == lrpc::kRfOtherBuffer && pm.blob.empty() && s1m.why == lrpc::kOk &&
            once.why == pep::kPwOk && twice.why == pep::kPwSignature,
        "lrp ps: VS refusals: a per-view clip distance (shared by stereo), the other family's camera in a varying (S1 "
        "clones it and flags it; its right copy would need the other family's right rows), a clone of a clone");
  if (pc.why != pep::kPwDest || pm.why != lrpc::kRfOtherBuffer || twice.why != pep::kPwSignature)
    printf("     clipd %s, mixed %s (S1 %s), twice %s\n", lrps::WhyName(pc.why), lrps::WhyName(pm.why), lrps::WhyName(s1m.why),
           lrps::WhyName(twice.why));
}

// ---------------------------------------------------------------------------
// The merged draw on WARP: VS clone + a stereo-playing GS + PS clone = two stock draws
// ---------------------------------------------------------------------------
// The GS for a VS clone whose outputs are one full float4 per register (+ the uint mask): view v gets the second
// position for v = 1, every other output as it is, and the view as SV_RenderTargetArrayIndex (at NV_XYZW_RIGHT's
// register: the outputs before it keep their registers).
std::string StereoGs(const std::vector<uint8_t>& vsClone) {
  ElemAt a;
  if (!Layout(vsClone, a)) return std::string();
  std::string gi = "struct GI {\n", go = "struct GO {\n", body;
  int pos = -1, pos2 = -1;
  for (size_t i = 0; i < a.els.size(); ++i) {
    const lrps::SigEl& e = a.els[i];
    char line[160];
    const bool mask = e.name == "NV_VIEWPORT_MASK";
    if (!mask && e.mask != 0xf) return std::string();  // the test shapes keep one output per register
    const std::string sem = e.sysval == 1 ? std::string("SV_Position") : e.name + std::to_string(e.index);
    snprintf(line, sizeof(line), "  %s f%zu : %s;\n", mask ? "nointerpolation uint" : "float4", i, sem.c_str());
    gi += line;
    if (e.sysval == 1) pos = static_cast<int>(i);
    if (e.name == "NV_XYZW_RIGHT") pos2 = static_cast<int>(i);
    if (mask || e.name == "NV_XYZW_RIGHT") continue;
    go += line;
    if (e.sysval != 1) {
      snprintf(line, sizeof(line), "      o.f%zu = i[k].f%zu;\n", i, i);
      body += line;
    }
  }
  if (pos < 0 || pos2 < 0) return std::string();
  go += "  uint rt : SV_RenderTargetArrayIndex;\n};\n";
  gi += "};\n";
  char head[256];
  snprintf(head, sizeof(head),
           "[maxvertexcount(6)] void gs(triangle GI i[3], inout TriangleStream<GO> s) {\n  for (uint v = 0; v < 2; ++v) {\n"
           "    for (int k = 0; k < 3; ++k) {\n      GO o;\n      o.f%d = v ? i[k].f%d : i[k].f%d;\n      o.rt = v;\n",
           pos, pos2, pos);
  return gi + go + head + body + "      s.Append(o);\n    }\n    s.RestartStrip();\n  }\n}\n";
}

constexpr UINT kW = 64, kH = 64, kGrid = 16;
struct Raster {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11Buffer *vb = nullptr, *ib = nullptr;
  ID3D11RasterizerState* rs = nullptr;  // no culling (the grid's winding is either way)
  ID3D11Texture2D* tex[2][2] = {};          // [set][target]: set 0 stock, 1 merged; two slices each
  ID3D11RenderTargetView* slice[2][2][2] = {};  // [set][target][slice]
  ID3D11RenderTargetView* all[2][2] = {};       // [set][target]
  UINT indices = 0;
  bool ok = false;
  void Release() {
    for (auto& s : slice)
      for (auto& t : s)
        for (auto*& v : t)
          if (v) v->Release(), v = nullptr;
    for (auto& s : all)
      for (auto*& v : s)
        if (v) v->Release(), v = nullptr;
    for (auto& s : tex)
      for (auto*& t : s)
        if (t) t->Release(), t = nullptr;
    if (vb) vb->Release(), vb = nullptr;
    if (rs) rs->Release(), rs = nullptr;
    if (ib) ib->Release(), ib = nullptr;
  }
  ~Raster() { Release(); }
};
bool MakeRaster(ID3D11Device* dev, ID3D11DeviceContext* ctx, Raster& r) {
  r.dev = dev, r.ctx = ctx;
  std::vector<float> v;
  std::vector<uint16_t> idx;
  for (UINT y = 0; y <= kGrid; ++y)
    for (UINT x = 0; x <= kGrid; ++x) {
      const float u = static_cast<float>(x) / kGrid, w = static_cast<float>(y) / kGrid;
      const float vert[5] = {-0.85f + 1.7f * u, -0.85f + 1.7f * w, 0.2f + 0.6f * static_cast<float>((x * 7 + y * 13) % 11) / 11.0f, u, w};
      v.insert(v.end(), vert, vert + 5);
    }
  for (UINT y = 0; y < kGrid; ++y)
    for (UINT x = 0; x < kGrid; ++x) {
      const uint16_t a = static_cast<uint16_t>(y * (kGrid + 1) + x), b = static_cast<uint16_t>(a + 1),
                     c = static_cast<uint16_t>(a + kGrid + 1), d = static_cast<uint16_t>(c + 1);
      const uint16_t t[6] = {a, b, c, b, d, c};
      idx.insert(idx.end(), t, t + 6);
    }
  r.indices = static_cast<UINT>(idx.size());
  D3D11_RASTERIZER_DESC rsd{};
  rsd.FillMode = D3D11_FILL_SOLID, rsd.CullMode = D3D11_CULL_NONE, rsd.DepthClipEnable = TRUE;
  if (FAILED(dev->CreateRasterizerState(&rsd, &r.rs))) return false;
  D3D11_BUFFER_DESC bd{static_cast<UINT>(v.size() * 4), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
  D3D11_SUBRESOURCE_DATA sd{v.data(), 0, 0};
  if (FAILED(dev->CreateBuffer(&bd, &sd, &r.vb))) return false;
  bd.ByteWidth = static_cast<UINT>(idx.size() * 2), bd.BindFlags = D3D11_BIND_INDEX_BUFFER, sd.pSysMem = idx.data();
  if (FAILED(dev->CreateBuffer(&bd, &sd, &r.ib))) return false;
  D3D11_TEXTURE2D_DESC td{kW, kH, 1, 2, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
  for (int s = 0; s < 2; ++s)
    for (int t = 0; t < 2; ++t) {
      if (FAILED(dev->CreateTexture2D(&td, nullptr, &r.tex[s][t]))) return false;
      D3D11_RENDER_TARGET_VIEW_DESC rd{};
      rd.Format = td.Format, rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
      rd.Texture2DArray.ArraySize = 2;
      if (FAILED(dev->CreateRenderTargetView(r.tex[s][t], &rd, &r.all[s][t]))) return false;
      for (UINT k = 0; k < 2; ++k) {
        rd.Texture2DArray.FirstArraySlice = k, rd.Texture2DArray.ArraySize = 1;
        if (FAILED(dev->CreateRenderTargetView(r.tex[s][t], &rd, &r.slice[s][t][k]))) return false;
      }
    }
  r.ok = true;
  return true;
}
// The bytes of slice `k` of target `t` of set `s`.
bool ReadSlice(Raster& r, int s, int t, UINT k, std::vector<uint8_t>& out) {
  D3D11_TEXTURE2D_DESC td{kW, kH, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
  ID3D11Texture2D* st = nullptr;
  if (FAILED(r.dev->CreateTexture2D(&td, nullptr, &st))) return false;
  r.ctx->CopySubresourceRegion(st, 0, 0, 0, 0, r.tex[s][t], k, nullptr);
  D3D11_MAPPED_SUBRESOURCE m{};
  const bool ok = SUCCEEDED(r.ctx->Map(st, 0, D3D11_MAP_READ, 0, &m));
  if (ok) {
    out.resize(static_cast<size_t>(kW) * kH * 16);
    for (UINT y = 0; y < kH; ++y) memcpy(&out[static_cast<size_t>(y) * kW * 16], static_cast<const uint8_t*>(m.pData) + y * m.RowPitch, kW * 16);
    r.ctx->Unmap(st, 0);
  }
  st->Release();
  return ok;
}
ID3D11Buffer* CBuf(ID3D11Device* dev, const void* data, UINT bytes) {
  D3D11_BUFFER_DESC bd{(bytes + 15) & ~15u, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
  std::vector<uint8_t> padded(bd.ByteWidth, 0);
  memcpy(padded.data(), data, bytes);
  D3D11_SUBRESOURCE_DATA sd{padded.data(), 0, 0};
  ID3D11Buffer* b = nullptr;
  dev->CreateBuffer(&bd, &sd, &b);
  return b;
}
// The stock reference: for each view, stock VS + stock PS with that view's b7 / b11 into slice v of set 0.
bool DrawStock(Raster& r, const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps, const Buffers& b) {
  ID3D11Device* dev = r.dev;
  ID3D11DeviceContext* ctx = r.ctx;
  ID3D11VertexShader* v = nullptr;
  ID3D11PixelShader* p = nullptr;
  ID3D11InputLayout* il = nullptr;
  const D3D11_INPUT_ELEMENT_DESC ied[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                          {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  bool ok = SUCCEEDED(dev->CreateVertexShader(vs.data(), vs.size(), nullptr, &v)) && SUCCEEDED(dev->CreatePixelShader(ps.data(), ps.size(), nullptr, &p)) &&
            SUCCEEDED(dev->CreateInputLayout(ied, 2, vs.data(), vs.size(), &il));
  ID3D11Buffer* cPv[2] = {CBuf(dev, b.pv[0], kPvRows * 16), CBuf(dev, b.pv[1], kPvRows * 16)};
  ID3D11Buffer* cTc[2] = {CBuf(dev, b.tc[0], pep::kTcBytes), CBuf(dev, b.tc[1], pep::kTcBytes)};
  ok = ok && cPv[0] && cPv[1] && cTc[0] && cTc[1];
  if (ok) {
    const float zero[4] = {0, 0, 0, 0};
    const UINT stride = 20, off = 0;
    const D3D11_VIEWPORT vp{0, 0, static_cast<float>(kW), static_cast<float>(kH), 0, 1};
    ctx->ClearState();
    ctx->IASetInputLayout(il);
    ctx->IASetVertexBuffers(0, 1, &r.vb, &stride, &off);
    ctx->IASetIndexBuffer(r.ib, DXGI_FORMAT_R16_UINT, 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(v, nullptr, 0);
    ctx->PSSetShader(p, nullptr, 0);
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(r.rs);
    for (int t = 0; t < 2; ++t) ctx->ClearRenderTargetView(r.all[0][t], zero);
    for (UINT view = 0; view < 2; ++view) {
      ID3D11RenderTargetView* rtv[2] = {r.slice[0][0][view], r.slice[0][1][view]};
      ctx->OMSetRenderTargets(2, rtv, nullptr);
      ID3D11Buffer* vsb[] = {cPv[view]};
      ctx->VSSetConstantBuffers(7, 1, vsb), ctx->PSSetConstantBuffers(7, 1, vsb);
      ctx->VSSetConstantBuffers(11, 1, &cTc[view]), ctx->PSSetConstantBuffers(11, 1, &cTc[view]);
      ctx->DrawIndexed(r.indices, 0, 0);
    }
    ctx->ClearState();
  }
  for (IUnknown* u : {static_cast<IUnknown*>(v), static_cast<IUnknown*>(p), static_cast<IUnknown*>(il), static_cast<IUnknown*>(cPv[0]),
                      static_cast<IUnknown*>(cPv[1]), static_cast<IUnknown*>(cTc[0]), static_cast<IUnknown*>(cTc[1])})
    if (u) u->Release();
  return ok;
}
// The merged draw on WARP: the VS clone (LEFT buffers, b13 = the family's right copy + mask), the stereo GS, the PS
// (clone or not) with the LEFT buffers and the PS b13, into both slices of set 1.
bool DrawMerged(Raster& r, const std::vector<uint8_t>& vsClone, int family, const std::vector<uint8_t>& ps, const Buffers& b,
                const lrps::PsLayout& lay) {
  ID3D11Device* dev = r.dev;
  ID3D11DeviceContext* ctx = r.ctx;
  const std::string gsSrc = StereoGs(vsClone);
  const std::vector<uint8_t> gs = gsSrc.empty() ? std::vector<uint8_t>() : Compile("gs", "gs_5_0", gsSrc.c_str());
  if (gs.empty()) return false;
  ID3D11VertexShader* v = nullptr;
  ID3D11GeometryShader* g = nullptr;
  ID3D11PixelShader* p = nullptr;
  ID3D11InputLayout* il = nullptr;
  const D3D11_INPUT_ELEMENT_DESC ied[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                          {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  bool ok = SUCCEEDED(dev->CreateVertexShader(vsClone.data(), vsClone.size(), nullptr, &v)) &&
            SUCCEEDED(dev->CreateGeometryShader(gs.data(), gs.size(), nullptr, &g)) &&
            SUCCEEDED(dev->CreatePixelShader(ps.data(), ps.size(), nullptr, &p)) &&
            SUCCEEDED(dev->CreateInputLayout(ied, 2, vsClone.data(), vsClone.size(), &il));
  const std::vector<uint8_t> vb13 = b.VsB13(family), pb13 = b.PsB13(lay);
  ID3D11Buffer* cPv = CBuf(dev, b.pv[0], kPvRows * 16);
  ID3D11Buffer* cTc = CBuf(dev, b.tc[0], pep::kTcBytes);
  ID3D11Buffer* cV13 = CBuf(dev, vb13.data(), static_cast<UINT>(vb13.size()));
  ID3D11Buffer* cP13 = CBuf(dev, pb13.data(), static_cast<UINT>(pb13.size()));
  ok = ok && cPv && cTc && cV13 && cP13;
  if (ok) {
    const float zero[4] = {0, 0, 0, 0};
    const UINT stride = 20, off = 0;
    const D3D11_VIEWPORT vp{0, 0, static_cast<float>(kW), static_cast<float>(kH), 0, 1};
    ctx->ClearState();
    ctx->IASetInputLayout(il);
    ctx->IASetVertexBuffers(0, 1, &r.vb, &stride, &off);
    ctx->IASetIndexBuffer(r.ib, DXGI_FORMAT_R16_UINT, 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(v, nullptr, 0);
    ctx->GSSetShader(g, nullptr, 0);
    ctx->PSSetShader(p, nullptr, 0);
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(r.rs);
    for (int t = 0; t < 2; ++t) ctx->ClearRenderTargetView(r.all[1][t], zero);
    ctx->OMSetRenderTargets(2, r.all[1], nullptr);
    ctx->VSSetConstantBuffers(7, 1, &cPv), ctx->PSSetConstantBuffers(7, 1, &cPv);
    ctx->VSSetConstantBuffers(11, 1, &cTc), ctx->PSSetConstantBuffers(11, 1, &cTc);
    ctx->VSSetConstantBuffers(lrpc::kSlot, 1, &cV13);
    ctx->PSSetConstantBuffers(lrps::kSlot, 1, &cP13);
    ctx->DrawIndexed(r.indices, 0, 0);
    ctx->ClearState();
  }
  for (IUnknown* u : {static_cast<IUnknown*>(v), static_cast<IUnknown*>(g), static_cast<IUnknown*>(p), static_cast<IUnknown*>(il),
                      static_cast<IUnknown*>(cPv), static_cast<IUnknown*>(cTc), static_cast<IUnknown*>(cV13), static_cast<IUnknown*>(cP13)})
    if (u) u->Release();
  return ok;
}
// Set 1 against set 0, both slices: 0 equal (and covered, and the views differ), 1 slice 0 differs, 2 slice 1 differs,
// 3 nothing drawn, 4 the views equal (the test proves nothing), 5 read-back.
int CompareSets(Raster& r) {
  bool covered = false, viewsDiffer = false;
  for (UINT k = 0; k < 2; ++k)
    for (int t = 0; t < 2; ++t) {
      std::vector<uint8_t> a, m;
      if (!ReadSlice(r, 0, t, k, a) || !ReadSlice(r, 1, t, k, m)) return 5;
      if (getenv("QV_LRPS_DEBUG")) {
        size_t nz = 0, df = 0;
        const float* fa = reinterpret_cast<const float*>(a.data());
        const float* fm = reinterpret_cast<const float*>(m.data());
        for (size_t q = 0; q < a.size() / 4; ++q) nz += fa[q] != 0, df += memcmp(fa + q, fm + q, 4) != 0;
        printf("       slice %u target %d: %zu nonzero, %zu differ (first px %g %g %g %g | %g %g %g %g)\n", k, t, nz, df, fa[2080], fa[2081],
               fa[2082], fa[2083], fm[2080], fm[2081], fm[2082], fm[2083]);
      }
      if (a != m) return 1 + static_cast<int>(k);
      for (uint8_t x : a) covered |= x != 0;
      if (k == 1) {
        std::vector<uint8_t> a0;
        if (!ReadSlice(r, 0, t, 0, a0)) return 5;
        viewsDiffer |= a0 != a;
      }
    }
  return !covered ? 3 : !viewsDiffer ? 4 : 0;
}

void Merged() {
  if (!peptest::MakeRig()) return;
  Raster ras;
  if (!MakeRaster(g_rig.dev, g_rig.ctx, ras)) {
    Check(false, "lrp ps: WARP raster targets");
    return;
  }
  const Buffers b;
  const lrps::PsLayout lay = lrps::DefaultLayout();
  int layCode = -1;
  b.PsB13(lay, &layCode);
  struct Case {
    const char* vs;
    const char* ps;
    int family;
  } cases[] = {{"vs_model", "ps_model", 1}, {"vs_tc", "ps_tc", 0}, {"vs_flow", "ps_tc", 0}};
  int failed = 0;
  uint32_t selected = 0, rewritten = 0, tail = 0;
  for (const Case& cs : cases) {
    const std::vector<uint8_t> vs = Compile(cs.vs, "vs_5_0"), ps = Compile(cs.ps, "ps_5_0");
    const lrpc::Prepared p = lrps::PrepareBlobLr(vs.data(), vs.size(), kFams, 2);
    const lrps::Link link = p.why == lrpc::kOk ? lrps::LinkOf(p.blob) : lrps::Link();
    const lrps::PsResult pr = lrps::PatchPsLr(ps.data(), ps.size(), link, lay);
    int step = layCode != 0 ? 90 : p.why != lrpc::kOk ? 91 : !link.ok ? 92 : pr.why != pep::kPwOk ? 93 : !pep::ChecksumOk(pr.blob.data(), pr.blob.size()) ? 94 : 0;
    if (!step && (!DrawStock(ras, vs, ps, b) || !DrawMerged(ras, p.blob, cs.family, pr.blob, b, lay))) step = 95;
    if (!step) step = CompareSets(ras);
    selected += __popcnt(pr.selected), rewritten += pr.rewritten, tail += pr.tailReads;
    // Negative controls: the stock PS in the merged draw, and S1's clone (no copies) with the PS clone of its link.
    int negStock = -1, negS1 = -1;
    if (!step) {
      negStock = DrawMerged(ras, p.blob, cs.family, ps, b, lay) ? CompareSets(ras) : -2;
      const lrpc::Prepared s1 = lrpc::PrepareBlob(vs.data(), vs.size(), kFams, 2);
      const lrps::PsResult ps1 = lrps::PatchPsLr(ps.data(), ps.size(), lrps::LinkOf(s1.blob), lay);
      negS1 = s1.why == lrpc::kOk && ps1.why == pep::kPwOk && DrawMerged(ras, s1.blob, cs.family, ps1.blob, b, lay) ? CompareSets(ras) : -2;
      if (negStock != 2 || negS1 != 2) step = 96;
    }
    if (step) {
      printf("     lrp ps merged %s + %s: step %d (vs %s, ps %s, opcode %u; negative controls stock PS %d, S1 clone %d)\n", cs.vs, cs.ps,
             step, lrps::WhyName(p.why), lrps::WhyName(pr.why), pr.badOp, negStock, negS1);
      Dis(cs.ps, ps), Dis("ps clone", pr.blob), Dis("vs clone", p.blob);
      ++failed;
    }
  }
  Check(failed == 0,
        "lrp ps: one merged draw (VS clone with copies + stereo GS + PS clone, LEFT buffers + VS b13 + PS b13) = two stock "
        "draws with each view's buffers, byte for byte in both slices and both targets (WARP, 64 x 64, 512 triangles; "
        "model family motion vectors + camera, TerrainContext camera, branches)");
  Check(failed == 0, "lrp ps: negative controls: the stock PS, and S1's clone without copies, are wrong in the right slice "
                     "(the right copies and the PS select are what makes it exact)");
  if (getenv("QV_LRPS_DEBUG")) {
    const std::vector<uint8_t> psm = Compile("ps_model", "ps_5_0");
    Dis("ps_model", psm);
  }
  printf("     merged: %u input registers selected, %u per-view constant reads rewritten, %u computed reads past every "
         "per-view row (tail rule)\n", selected, rewritten, tail);
}

// ---------------------------------------------------------------------------
// PS refusals, the PS b13, the link table, the cache
// ---------------------------------------------------------------------------
void Refusals() {
  if (!peptest::MakeRig()) return;
  const lrps::PsLayout lay = lrps::DefaultLayout();
  const std::vector<uint8_t> vm = Compile("vs_model", "vs_5_0"), vt = Compile("vs_tc", "vs_5_0");
  const lrpc::Prepared pm = lrps::PrepareBlobLr(vm.data(), vm.size(), kFams, 2), pt = lrps::PrepareBlobLr(vt.data(), vt.size(), kFams, 2);
  const lrps::Link lm = lrps::LinkOf(pm.blob), lt = lrps::LinkOf(pt.blob);
  auto patch = [&](const char* entry, const lrps::Link& l) {
    const std::vector<uint8_t> ps = Compile(entry, "ps_5_0");
    return ps.empty() ? lrps::PsResult() : lrps::PatchPsLr(ps.data(), ps.size(), l, lay);
  };
  const lrps::PsResult r10 = patch("ps_b10", lt), r13 = patch("ps_b13", lt), rdyn = patch("ps_dynview", lm), reval = patch("ps_eval", lm),
                       ridx = patch("ps_idx", lm), rplain = patch("ps_plainps", lm), rnolink = patch("ps_model", lrps::Link());
  // A link whose RTAI register is one the PS reads (an artificial clash).
  lrps::Link clash = lm;
  clash.pos2Reg = 1;
  const lrps::PsResult rclash = patch("ps_model", clash);
  // Without the tail rule's room (b7 declared smaller than its per-view rows would allow) the same read is the walker's.
  lrps::PsLayout maxLay;
  maxLay.Add(lrps::PsBuf{7, lrps::kAllRows.r, kPvRows, kPvRows});
  maxLay.Add(lrps::PsBuf{11, pep::kTcViewRowsLr, lrpc::kNumLrRows, lrpc::kTcRows});
  const std::vector<uint8_t> psm = Compile("ps_model", "ps_5_0");
  const lrps::PsResult rmax = lrps::PatchPsLr(psm.data(), psm.size(), lm, maxLay), rmin = lrps::PatchPsLr(psm.data(), psm.size(), lm, lay);
  const bool ok = r10.why == lrps::kRfUnknownCb && r13.why == lrpc::kRfSlot && rdyn.why == pep::kPwDynamicRow &&
                  (reval.why == pep::kPwOpcode || reval.why == lrps::kRfInputUse) && ridx.why == lrps::kRfInputUse &&
                  rplain.why == pep::kPwNoViewRows && rnolink.why == lrps::kRfNoLink && rclash.why == lrps::kRfLink &&
                  rmax.why == pep::kPwDynamicRow && rmin.why == pep::kPwOk && rmin.tailReads >= 1;
  if (!ok)
    printf("     b10 %s, b13 %s, dyn %s, eval %s, idx %s, plain %s, nolink %s, clash %s, max %s, min %s (tail %u)\n", lrps::WhyName(r10.why),
           lrps::WhyName(r13.why), lrps::WhyName(rdyn.why), lrps::WhyName(reval.why), lrps::WhyName(ridx.why), lrps::WhyName(rplain.why),
           lrps::WhyName(rnolink.why), lrps::WhyName(rclash.why), lrps::WhyName(rmax.why), lrps::WhyName(rmin.why), rmin.tailReads);
  Check(ok,
        "lrp ps: PS refusals: b10 (rows unknown until the live capture), DCS's own b13, a computed per-view row, a "
        "pull-model evaluation, an input read by a computed index, no link, a register clash with the link; a PS that "
        "needs nothing is used as it is; a computed row past every per-view row is shared (tail rule: refused with "
        "every b7 row per view)");

  // The S1 lower bound is inside this file's list (plus gPrevFrameTransform 32-35).
  bool superset = true;
  for (const pep::ViewRow& r : lrp::kPvRowsLrMin) {
    uint32_t c = 0;
    for (const pep::ViewRow& q : lrps::kPvRowsLrPs)
      if (q.row == r.row) c = q.comps;
    superset &= (c & r.comps) == r.comps;
  }
  uint32_t extra = 0;
  for (const pep::ViewRow& q : lrps::kPvRowsLrPs) {
    bool in = false;
    for (const pep::ViewRow& r : lrp::kPvRowsLrMin) in |= r.row == q.row;
    if (!in) extra |= q.row >= 32 && q.row <= 35 ? 1u << (q.row - 32) : 0x80000000u;
  }
  Check(superset && extra == 0xf, "lrp ps: the b7 row list = S3's lower bound (lrp::kPvRowsLrMin) + gPrevFrameTransform rows 32-35");
}

void B13AndCache() {
  if (!peptest::MakeRig()) return;
  const lrps::PsLayout lay = lrps::DefaultLayout();
  Buffers b;
  int code = -1;
  const std::vector<uint8_t> pb = b.PsB13(lay, &code);
  bool layout = code == 0 && lay.Rows() == 2 * (kPvRows + lrpc::kTcRows) && pb.size() == lay.Bytes();
  // Row 2 * (base + r) + v = view v's row r.
  layout &= memcmp(&pb[16 * (2 * (0 + 98) + 1)], &b.pv[1][98 * 4], 16) == 0 && memcmp(&pb[16 * (2 * (0 + 98) + 0)], &b.pv[0][98 * 4], 16) == 0;
  layout &= memcmp(&pb[16 * (2 * (kPvRows + 20) + 1)], b.tc[1] + 16 * 20, 16) == 0;
  // A component outside the list differs: the frame is refused.
  b.pv[1][50 * 4 + 2] += 1.0f;
  int bad = 0;
  b.PsB13(lay, &bad);
  Check(layout && bad == 1 + 0 + 100 * (1 + 50),
        "lrp ps: PS b13: row 2 (base + r) + v holds view v's row r of each buffer (b7 then b11, 592 rows); a left/right "
        "pair that differs outside the row list refuses the frame (buffer and row named)");
  b.pv[1][50 * 4 + 2] -= 1.0f;
  lrps::PsB13Buffer buf;
  const uint8_t* l[2] = {reinterpret_cast<const uint8_t*>(b.pv[0]), b.tc[0]};
  const uint8_t* r[2] = {reinterpret_cast<const uint8_t*>(b.pv[1]), b.tc[1]};
  bool up = buf.Create(g_rig.dev, lay) && buf.Update(g_rig.ctx, l, r) == 0 && buf.Frames() == 1;
  if (up) {
    D3D11_BUFFER_DESC sd{lay.Bytes(), D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    ID3D11Buffer* st = nullptr;
    up = SUCCEEDED(g_rig.dev->CreateBuffer(&sd, nullptr, &st));
    if (up) {
      g_rig.ctx->CopyResource(st, buf.Get());
      D3D11_MAPPED_SUBRESOURCE m{};
      up = SUCCEEDED(g_rig.ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)) && memcmp(m.pData, pb.data(), pb.size()) == 0;
      if (m.pData) g_rig.ctx->Unmap(st, 0);
      st->Release();
    }
  }
  Check(up, "lrp ps: PS b13 buffer updated on the immediate context, read back byte for byte");

  // Link table and PS cache.
  const std::vector<uint8_t> vm = Compile("vs_model", "vs_5_0"), psm = Compile("ps_model", "ps_5_0"), psp = Compile("ps_plainps", "ps_5_0"),
                             ps10 = Compile("ps_b10", "ps_5_0");
  const lrpc::Prepared pm = lrps::PrepareBlobLr(vm.data(), vm.size(), kFams, 2);
  lrps::LinkTable links;
  int dummyA = 0, dummyB = 0;
  const lrps::Link* la = links.Get(&dummyA, pm.blob);
  const lrps::Link* la2 = links.Get(&dummyA, std::vector<uint8_t>());
  const lrpc::Prepared s1 = lrpc::PrepareBlob(vm.data(), vm.size(), kFams, 2);
  const lrps::Link* lb = links.Get(&dummyB, s1.blob);
  Check(la && la == la2 && la->ok && la->copyMask && lb && lb->ok && !lb->copyMask && la->pos2Reg != lb->pos2Reg && la->Key() != lb->Key(),
        "lrp ps: link table: one link per clone read once from its signature (copies + NV_XYZW_RIGHT; S1's clone: none)");

  ID3D11Device* dev = g_rig.dev;
  ID3D11PixelShader *sM = nullptr, *sP = nullptr, *s10 = nullptr, *sU = nullptr;
  dev->CreatePixelShader(psm.data(), psm.size(), nullptr, &sM);
  dev->CreatePixelShader(psp.data(), psp.size(), nullptr, &sP);
  dev->CreatePixelShader(ps10.data(), ps10.size(), nullptr, &s10);
  dev->CreatePixelShader(psp.data(), psp.size(), nullptr, &sU);
  int step = 0;
  {
    lrps::PsCache cache;
    if (!sM || !sP || !s10 || !sU || !cache.Register(sM, psm.data(), psm.size()) || !cache.Register(sP, psp.data(), psp.size()) ||
        !cache.Register(s10, ps10.data(), ps10.size()))
      step = 1;
    int why = -1;
    if (!step && (cache.Bind(sM, *la, &why) || why != lrps::kRfPsPending)) step = 2;
    if (!step && (cache.Bind(sM, *la, &why) || why != lrps::kRfPsPending || cache.Snapshot().queued != 1)) step = 3;
    if (!step && (cache.Bind(sP, *la, &why) != sP || why != pep::kPwNoViewRows)) step = 4;  // as it is
    if (!step && (cache.Bind(s10, *la, &why) || why != lrps::kRfUnknownCb)) step = 5;
    if (!step && (cache.Bind(sU, *la, &why) || why != lrps::kRfPsNotRegistered)) step = 6;
    if (!step && cache.Pump(dev, 8) != 1) step = 7;
    ID3D11PixelShader* clone = step ? nullptr : cache.Bind(sM, *la, &why);
    if (!step && (!clone || clone == sM || why != lrpc::kOk)) step = 8;
    // Another link of the same PS: another clone (S1's link: no copies; the PS still selects its constants).
    ID3D11PixelShader* c2 = step ? nullptr : cache.Bind(sM, *lb, &why);
    if (!step && (c2 || why != lrps::kRfPsPending || cache.Pump(dev, 8) != 1 || !(c2 = cache.Bind(sM, *lb)) || c2 == clone)) step = 9;
    lrps::PsCounters c = cache.Snapshot();
    if (!step && (c.misses != 4 || c.created != 2 || c.prepared[lrpc::kOk] != 2 || c.prepared[pep::kPwNoViewRows] != 1 ||
                  c.prepared[lrps::kRfUnknownCb] != 1 || c.paired < 3 || c.asIs != 1))
      step = 10;
    cache.Block(lrpc::BytecodeKey(psm.data(), psm.size()));
    if (!step && (cache.Bind(sM, *la, &why) || why != lrps::kRfPsBlocked || cache.Bind(sM, *lb, &why) || why != lrps::kRfPsBlocked)) step = 11;
    cache.ReleaseDeviceObjects();
    if (!step && (cache.Bind(sP, *la) != sP)) step = 12;
    if (step) {
      c = cache.Snapshot();
      printf("     ps cache step %d: misses %llu hits %llu created %llu queued %llu paired %llu asIs %llu\n", step,
             static_cast<unsigned long long>(c.misses), static_cast<unsigned long long>(c.hits), static_cast<unsigned long long>(c.created),
             static_cast<unsigned long long>(c.queued), static_cast<unsigned long long>(c.paired), static_cast<unsigned long long>(c.asIs));
    }
  }
  for (ID3D11PixelShader* s : {sM, sP, s10, sU})
    if (s) s->Release();
  Check(step == 0,
        "lrp ps: PS cache: one patch per (PS, link) pair, pending -> created by Pump, a PS that needs nothing bound as it "
        "is, b10 refused, an unregistered object stock, another link another clone, blocked by bytecode (every link), "
        "device objects released, counters");
}

#if DCSQV_DEV_RESEARCH
// The live capture's L/R lines (per_eye_live.h, [Suite] PerEyeC5): what readout_lrprow.py parses.
void LiveLines() {
  pepl::LrRowsAcc a;
  uint8_t l[pep::kTcBytes] = {}, r[pep::kTcBytes] = {};
  r[16 * 3 + 4] = 1;   // row 3 .y
  r[16 * 44 + 12] = 1; // row 44 .w
  pepl::LrTcAdd(a, l, r);
  uint8_t pl[256] = {}, pr[256] = {};
  pr[16 * 8] = 2, pr[16 * 8 + 8] = 2;  // b7 row 8 .x .z
  pepl::PsRowsAdd(a.ps, 0, pl, 256, pr, 256);
  const std::vector<std::string> lines = pepl::LrRowsLines(a);
  const bool ok = lines.size() == 3 &&
                  lines[0] == "pep C5 lr rows: b7, first 256 B, 1 left/right pairs (0 of different sizes): per-view rows 8:5 (row:component mask)" &&
                  lines[1].find("b10") != std::string::npos && lines[1].find("not captured") != std::string::npos &&
                  lines[2] == "pep C5 lr rows: b11, first 2176 B, 1 left/right pairs (0 of different sizes): per-view rows 3:2 44:8 (row:component mask)";
  if (!ok)
    for (const std::string& s : lines) printf("     %s\n", s.c_str());
  Check(ok, "lrp ps: the live capture's \"pep C5 lr rows:\" lines (b7 / b10 / b11, left against right periphery)");
}
#endif

// ---------------------------------------------------------------------------
// The merged draw under real single-pass stereo on the NVIDIA GPU (QV_LRPS_HW=1; quiet lock, no DCS)
// ---------------------------------------------------------------------------
void Gpu() {
  printf("-- lrp ps: merged draw under single-pass stereo on the GPU (QV_LRPS_HW=1) --\n");
  IDXGIFactory1* fac = nullptr;
  IDXGIAdapter1* ad = nullptr;
  if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&fac)))) {
    for (UINT i = 0; fac->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i) {
      DXGI_ADAPTER_DESC1 d = {};
      ad->GetDesc1(&d);
      if (d.VendorId == 0x10de) break;
      ad->Release(), ad = nullptr;
    }
    fac->Release();
  }
  if (!ad) {
    QvSkip("lrp ps: GPU: no NVIDIA adapter\n");
    return;
  }
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  const HRESULT hr = D3D11CreateDevice(ad, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
  ad->Release();
  if (FAILED(hr)) {
    Check(false, "lrp ps: GPU device");
    return;
  }
  char why[256] = {};
  nvsps::Api api;
  if (!lrpguard::BindSps(dev, api, why, sizeof(why))) {
    printf("     %s\n", why);
    Check(false, "lrp ps: GPU: NVIDIA single-pass stereo");
    ctx->Release(), dev->Release();
    return;
  }
  if (!peptest::MakeRig()) return;  // the compiler
  {
    Raster ras;
    const Buffers b;
    const lrps::PsLayout lay = lrps::DefaultLayout();
    bool made = MakeRaster(dev, ctx, ras);
    struct Case {
      const char* vs;
      const char* ps;
      int family;
    } cases[] = {{"vs_model", "ps_model", 1}, {"vs_tc", "ps_tc", 0}, {"vs_flow", "ps_tc", 0}};
    int failed = made ? 0 : 1;
    for (const Case& cs : cases) {
      if (!made) break;
      const std::vector<uint8_t> vs = Compile(cs.vs, "vs_5_0"), ps = Compile(cs.ps, "ps_5_0");
      const lrpc::Prepared p = lrps::PrepareBlobLr(vs.data(), vs.size(), kFams, 2);
      const lrps::PsResult pr = lrps::PatchPsLr(ps.data(), ps.size(), lrps::LinkOf(p.blob), lay);
      int step = p.why != lrpc::kOk || pr.why != pep::kPwOk ? 1 : 0;
      ID3D11VertexShader* vc = nullptr;
      ID3D11PixelShader* pc = nullptr;
      ID3D11PixelShader* pstock = nullptr;
      ID3D11InputLayout* il = nullptr;
      nvsps::CustomSemantic sem[2] = {nvsps::MakeSemantic(nvsps::kSemXyzwRight, "NV_XYZW_RIGHT"),
                                      nvsps::MakeSemantic(nvsps::kSemViewportMask, "NV_VIEWPORT_MASK")};
      nvsps::CreateVsEx args = {nvsps::kCreateVsExVer, 2u, sem, FALSE, FALSE};
      int cs2 = 0;
      if (!step && ((cs2 = api.createVsEx(dev, p.blob.data(), p.blob.size(), nullptr, &args, &vc)) != 0 || !vc)) step = 2;
      if (!step && (FAILED(dev->CreatePixelShader(pr.blob.data(), pr.blob.size(), nullptr, &pc)) ||
                    FAILED(dev->CreatePixelShader(ps.data(), ps.size(), nullptr, &pstock))))
        step = 3;
      const D3D11_INPUT_ELEMENT_DESC ied[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                              {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
      if (!step && FAILED(dev->CreateInputLayout(ied, 2, vs.data(), vs.size(), &il))) step = 4;
      if (!step && !DrawStock(ras, vs, ps, b)) step = 5;
      const std::vector<uint8_t> vb13 = b.VsB13(cs.family), pb13 = b.PsB13(lay);
      ID3D11Buffer* cPv = CBuf(dev, b.pv[0], kPvRows * 16);
      ID3D11Buffer* cTc = CBuf(dev, b.tc[0], pep::kTcBytes);
      ID3D11Buffer* cV13 = CBuf(dev, vb13.data(), static_cast<UINT>(vb13.size()));
      ID3D11Buffer* cP13 = CBuf(dev, pb13.data(), static_cast<UINT>(pb13.size()));
      int negStock = -1;
      for (int pass = 0; pass < 2 && !step; ++pass) {  // 0: the PS clone; 1: the stock PS (negative control)
        const float zero[4] = {0, 0, 0, 0};
        const UINT stride = 20, off = 0;
        const D3D11_VIEWPORT vp[2] = {{0, 0, static_cast<float>(kW), static_cast<float>(kH), 0, 1},
                                      {0, 0, static_cast<float>(kW), static_cast<float>(kH), 0, 1}};
        ctx->ClearState();
        ctx->IASetInputLayout(il);
        ctx->IASetVertexBuffers(0, 1, &ras.vb, &stride, &off);
        ctx->IASetIndexBuffer(ras.ib, DXGI_FORMAT_R16_UINT, 0);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vc, nullptr, 0);
        ctx->PSSetShader(pass ? pstock : pc, nullptr, 0);
        ctx->RSSetViewports(2, vp);
        ctx->RSSetState(ras.rs);
        for (int t = 0; t < 2; ++t) ctx->ClearRenderTargetView(ras.all[1][t], zero);
        ctx->OMSetRenderTargets(2, ras.all[1], nullptr);
        ctx->VSSetConstantBuffers(7, 1, &cPv), ctx->PSSetConstantBuffers(7, 1, &cPv);
        ctx->VSSetConstantBuffers(11, 1, &cTc), ctx->PSSetConstantBuffers(11, 1, &cTc);
        ctx->VSSetConstantBuffers(lrpc::kSlot, 1, &cV13);
        ctx->PSSetConstantBuffers(lrps::kSlot, 1, &cP13);
        api.setMode(ctx, 2, 1, 1);
        ctx->DrawIndexed(ras.indices, 0, 0);
        api.setMode(ctx, 1, 0, 0);
        ctx->ClearState();
        const int cmp = CompareSets(ras);
        if (pass == 0 && cmp) step = 10 + cmp;
        if (pass == 1) negStock = cmp;
      }
      if (!step && negStock != 2) step = 20;
      if (step)
        printf("     lrp ps GPU %s + %s: step %d (CreateVertexShaderEx %d, stock-PS control %d)\n", cs.vs, cs.ps, step, cs2, negStock);
      failed += step ? 1 : 0;
      for (IUnknown* u : {static_cast<IUnknown*>(vc), static_cast<IUnknown*>(pc), static_cast<IUnknown*>(pstock), static_cast<IUnknown*>(il),
                          static_cast<IUnknown*>(cPv), static_cast<IUnknown*>(cTc), static_cast<IUnknown*>(cV13), static_cast<IUnknown*>(cP13)})
        if (u) u->Release();
    }
    Check(failed == 0,
          "lrp ps: GPU, real single-pass stereo: one draw (NvAPI VS clone with right copies, PS clone reading "
          "SV_RenderTargetArrayIndex at NV_XYZW_RIGHT's register) = two stock draws, byte for byte in both slices and "
          "targets; the stock PS is wrong in the right slice (3 shapes)");
  }
  ctx->Release();
  dev->Release();
}

// ---------------------------------------------------------------------------
// The census (QV_LRPS_CENSUS=<out dir>; QV_LRPS_FOLDERS, QV_LRPS_DRAWS)
// ---------------------------------------------------------------------------
std::vector<std::string> SplitList(const char* s) {
  std::vector<std::string> v;
  std::string cur;
  for (const char* p = s ? s : ""; ; ++p) {
    if (!*p || *p == ';') {
      if (!cur.empty()) v.push_back(cur);
      cur.clear();
      if (!*p) break;
    } else {
      cur += *p;
    }
  }
  return v;
}
std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }
struct CsvRow {
  std::vector<std::string> f;
};
bool ReadCsv(const std::string& path, std::vector<std::string>& head, std::vector<CsvRow>& rows) {
  FILE* f = nullptr;
  if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) return false;
  std::string line;
  bool first = true;
  for (int ch = fgetc(f);; ch = fgetc(f)) {
    if (ch == '\n' || ch == EOF) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (!line.empty()) {
        CsvRow r;
        std::string cur;
        bool q = false;
        for (char c : line) {
          if (c == '"') q = !q;
          else if (c == ',' && !q) r.f.push_back(cur), cur.clear();
          else cur += c;
        }
        r.f.push_back(cur);
        if (first) head = r.f, first = false;
        else rows.push_back(r);
      }
      line.clear();
      if (ch == EOF) break;
    } else {
      line += static_cast<char>(ch);
    }
  }
  fclose(f);
  return true;
}
int Col(const std::vector<std::string>& head, const char* name) {
  for (size_t i = 0; i < head.size(); ++i)
    if (head[i] == name) return static_cast<int>(i);
  return -1;
}
const char* Group(const std::string& pass) {
  static const char* const fwd[] = {"SimplePassData:TransparentPass", "SimplePassData:TransparentDecalPass", "SimplePassData:TransparentCockpitPass",
                                    "PassData:WaterWaveMaskPass", "RiversPassData", "SeaPassData", "SimplePassData:DepthPass",
                                    "SimplePassData:HotAirPass", "PassData:SSSPass", "SimplePassData:LightMapPass"};
  if (pass.rfind("GBufferPassData", 0) == 0) return "gbuffer";
  for (const char* f : fwd)
    if (pass.rfind(f, 0) == 0) return "forward";
  return nullptr;
}

void Census() {
  const char* outDir = getenv("QV_LRPS_CENSUS");
  if (!outDir || !*outDir) return;
  printf("-- lrp ps: census (QV_LRPS_FOLDERS, QV_LRPS_DRAWS) --\n");
  std::unordered_map<lrp::Hash, std::vector<uint8_t>, lrp::HashHasher> blobs;
  uint32_t files = 0;
  for (const std::string& d : SplitList(getenv("QV_LRPS_FOLDERS"))) {
    lrp::ForEachCacheFile(Wide(d), [&](const wchar_t*, const std::vector<uint8_t>& bytes) {
      ++files;
      lrp::ForEachContainer(bytes.data(), bytes.size(), [&](const uint8_t* b, uint32_t size) {
        lrp::Hash h;
        memcpy(h.data(), b + 4, 16);
        if (blobs.count(h) || !pep::ChecksumOk(b, size)) return;
        blobs.emplace(h, std::vector<uint8_t>(b, b + size));
      });
    });
  }
  const lrps::PsLayout lay = lrps::DefaultLayout();
  lrps::PsLayout maxLay;
  maxLay.Add(lrps::PsBuf{7, lrps::kAllRows.r, kPvRows, kPvRows});
  maxLay.Add(lrps::PsBuf{11, pep::kTcViewRowsLr, lrpc::kNumLrRows, lrpc::kTcRows});
  maxLay.unknownCbs = 1u << 10;
  // Every distinct pixel shader, against the constants alone (a link without copies).
  lrps::Link noCopies;
  noCopies.ok = true, noCopies.pos2Reg = 31, noCopies.maskReg = 30;  // a register no DCS PS declares (checked: kRfLink otherwise)
  const std::string out = outDir;
  FILE* f = nullptr;
  fopen_s(&f, (out + "\\ps_census_lr.csv").c_str(), "wb");
  if (f) fprintf(f, "hash,why_min,why_max,ins,rewritten_min,tail_reads,bounded_rows,cb_slots,b7,b10,b11,b13,inputs\n");
  uint32_t ps = 0, whyMin[lrps::kRfCount] = {}, whyMax[lrps::kRfCount] = {}, decl10 = 0, decl13 = 0;
  for (const auto& kv : blobs) {
    if (lrp::ProgramType(kv.second.data(), kv.second.size()) != 0) continue;
    ++ps;
    const lrps::PsResult a = lrps::PatchPsLr(kv.second.data(), kv.second.size(), noCopies, lay);
    const lrps::PsResult m = lrps::PatchPsLr(kv.second.data(), kv.second.size(), noCopies, maxLay);
    ++whyMin[a.why >= 0 && a.why < lrps::kRfCount ? a.why : 0], ++whyMax[m.why >= 0 && m.why < lrps::kRfCount ? m.why : 0];
    decl10 += a.cbSlots >> 10 & 1, decl13 += a.cbSlots >> 13 & 1;
    if (f)
      fprintf(f, "%s,\"%s\",\"%s\",%u,%u,%u,%u,0x%x,%u,%u,%u,%u,\n", lrp::HashHex(kv.first).c_str(), lrps::WhyName(a.why), lrps::WhyName(m.why), a.ins,
              a.rewritten, a.tailReads, a.boundedRows, a.cbSlots, a.cbSlots >> 7 & 1, a.cbSlots >> 10 & 1, a.cbSlots >> 11 & 1, a.cbSlots >> 13 & 1);
  }
  if (f) fclose(f), f = nullptr;
  printf("     %u cache files / dumps, %zu distinct blobs, %u pixel shaders (constants only, no copies): \n", files, blobs.size(), ps);
  for (int w = 0; w < lrps::kRfCount; ++w)
    if (whyMin[w] || whyMax[w]) printf("       %-24s min list %5u   every b7 row %5u\n", lrps::WhyName(w), whyMin[w], whyMax[w]);
  printf("       declare b10 %u, declare b13 %u\n", decl10, decl13);

  // The paired draws: VS clone (both families) + its link + the PS clone, per draw-table row.
  std::unordered_map<lrp::Hash, lrpc::Prepared, lrp::HashHasher> vsMemo;
  std::unordered_map<uint64_t, int> psMemo[2];
  fopen_s(&f, (out + "\\pairs_by_draws.csv").c_str(), "wb");
  if (f) fprintf(f, "table,group,list,class,draws_pf,share_pct\n");
  for (const std::string& table : SplitList(getenv("QV_LRPS_DRAWS"))) {
    std::vector<std::string> head;
    std::vector<CsvRow> rows;
    if (!ReadCsv(table, head, rows)) {
      printf("     %s: not readable\n", table.c_str());
      continue;
    }
    const int cKind = Col(head, "kind_name"), cVs = Col(head, "vs_id"), cPs = Col(head, "ps_id"), cDraws = Col(head, "draws_per_frame");
    if (cKind < 0 || cVs < 0 || cPs < 0 || cDraws < 0) {
      printf("     %s: no kind_name / vs_id / ps_id / draws_per_frame columns\n", table.c_str());
      continue;
    }
    for (int list = 0; list < 2; ++list) {
      std::map<std::string, double> agg[2];  // gbuffer, geometry
      double tot[2] = {};
      for (const CsvRow& r : rows) {
        if (r.f.size() <= static_cast<size_t>(std::max(std::max(cKind, cVs), std::max(cPs, cDraws)))) continue;
        const char* g = Group(r.f[cKind]);
        if (!g) continue;
        const double draws = atof(r.f[cDraws].c_str());
        std::string cls;
        lrp::Hash hv, hp;
        const bool haveV = lrp::HashFromHex(r.f[cVs].c_str(), &hv) && blobs.count(hv), haveP = lrp::HashFromHex(r.f[cPs].c_str(), &hp) && blobs.count(hp);
        if (!haveV) {
          cls = "vs-unknown";
        } else {
          auto it = vsMemo.find(hv);
          if (it == vsMemo.end()) {
            const std::vector<uint8_t>& v = blobs[hv];
            it = vsMemo.emplace(hv, lrps::PrepareBlobLr(v.data(), v.size(), kFams, 2)).first;
          }
          const lrpc::Prepared& p = it->second;
          if (p.why == pep::kPwNoViewRows) {
            cls = "vs-no-view-rows";
          } else if (p.why != lrpc::kOk) {
            cls = std::string("vs-refused:") + lrps::WhyName(p.why);
          } else if (!haveP) {
            cls = p.viewVaryings ? "ps-unknown:vs-varyings" : "ps-unknown:vs-exact";
          } else {
            const lrps::Link l = lrps::LinkOf(p.blob);
            uint64_t key = 0;
            memcpy(&key, hp.data(), 8);
            key ^= l.Key() * 0x9e3779b97f4a7c15ull;
            auto pt = psMemo[list].find(key);
            if (pt == psMemo[list].end()) {
              const std::vector<uint8_t>& pb = blobs[hp];
              pt = psMemo[list].emplace(key, lrps::PatchPsLr(pb.data(), pb.size(), l, list ? maxLay : lay).why).first;
            }
            const int w = pt->second;
            const char* vk = p.viewVaryings ? "varyings" : "exact";
            if (w == lrpc::kOk)
              cls = std::string("paired:") + vk + "+ps-clone";
            else if (w == pep::kPwNoViewRows)
              cls = std::string("paired:") + vk + "+ps-as-is";
            else
              cls = std::string("ps-refused:") + lrps::WhyName(w);
          }
        }
        for (int k = 0; k < 2; ++k) {
          if (k == 0 && strcmp(g, "gbuffer") != 0) continue;
          agg[k][cls] += draws, tot[k] += draws;
        }
      }
      const char* listName = list ? "every-b7-row" : "min+32-35";
      for (int k = 0; k < 2; ++k) {
        double paired = 0;
        for (const auto& kv : agg[k]) {
          if (f) fprintf(f, "\"%s\",%s,%s,\"%s\",%.1f,%.2f\n", table.c_str(), k ? "geometry" : "gbuffer", listName, kv.first.c_str(), kv.second,
                         tot[k] > 0 ? 100.0 * kv.second / tot[k] : 0.0);
          if (kv.first.rfind("paired:", 0) == 0) paired += kv.second;
        }
        printf("     %s %s (%s): %.0f draws/f, paired exactly %.1f %%\n", table.c_str(), k ? "geometry" : "gbuffer", listName, tot[k],
               tot[k] > 0 ? 100.0 * paired / tot[k] : 0.0);
      }
    }
  }
  if (f) fclose(f);
}

void Run(bool hw) {
  VsCopies();
  Merged();
  Refusals();
  B13AndCache();
#if DCSQV_DEV_RESEARCH
  LiveLines();
#endif
  if (hw)
    Gpu();
  else
    printf("     (lrp ps: the merged draw under real single-pass stereo runs with QV_LRPS_HW=1: quiet lock, no DCS)\n");
  Census();
}

}  // namespace lrpstest
