// Left + right periphery in one pass (lever "lrp", artifacts\audit-2026-12-09\lr-periphery\PLAN.md), stream S4: the
// exactness harness on DCS's own vertex shaders, GPU bytes (shader-exactness-gpu-bytes: WARP hashes are not enough).
//
// Every vertex shader of the shader folders that S1's clone cache (src/lrp_clone.h, both families: TerrainContext b11
// first, cPerView b7 second) clones is drawn on the PC's NVIDIA GPU three times:
//   - stock LEFT:  the stock shader, the LEFT view's per-view buffers, into slice 0;
//   - stock RIGHT: the stock shader, the RIGHT view's per-view buffers, into slice 1;
//   - merged:      the canonical clone (NvAPI_D3D11_CreateVertexShaderEx, NV_XYZW_RIGHT + NV_VIEWPORT_MASK), the LEFT
//                  buffers at their slots and lrpc::BuildB13 (the RIGHT copy of the clone's family + mask) at b13,
//                  inside a single-pass-stereo block (SetSinglePassStereoMode 2, RT index offset 1, independent masks)
//                  into a two-slice array, one draw.
// The pixel shader is built here from the vertex shader's output signature (DXBC written directly, no fxc packing
// guess): it writes SV_Position (raw bits) to target 0 and each other output register, read with constant
// (provoking-vertex) interpolation as raw bits, to targets 1-7 (more registers: more groups, each drawn again). The
// merged slices are compared with the stock slices byte for byte: every target and the depth buffer. A shader whose
// clone hands a view-dependent value to the pixel shader (the census class "varyings", S7's side) is compared in full
// on slice 0 and on position (target 0) and depth only on slice 1; those are listed separately.
//
// Data: the per-view buffers are DCS's own, from an R123 census capture (gdd_cb.csv + gdd_events.csv of a
// census_engine run): the LEFT / RIGHT periphery TerrainContext pair of one frame (the pair whose rows outside
// pep::kTcViewRowsLr are byte-equal, most draws, eyes told apart by the camera's right axis) and the cPerView (b7) buffers
// bound with them in the same draws. Other constant buffers: the ones DCS bound for the first draw of that very shader
// in the LEFT view of that frame when the capture has it, else synthetic. A slot DCS binds per view (over the capture,
// the first LEFT and first RIGHT draw of a shader differ there; SUMMARY.txt has the table) gets its RIGHT content in the
// stock RIGHT draw and its LEFT content in the merged draw, as live: a per-view buffer outside S1's two families shows
// as a mismatch. Vertex inputs, structured / typed buffers and textures are synthetic (fixed seeds), triangles at
// several scales; then the stock LEFT clip positions are read back by stream output and the vertices inside the frustum
// are joined into extra triangles (the aim), so a shader covers pixels whenever any of its vertices lands in view. A
// shader is "covered" when both slices of the stock draws have pixels. Shaders with a dynamic loop get bounded
// synthetic data (SafeFill) so no draw can run away (no TDR on the user's PC).
//
// Verdicts (one per shader): pass (every byte equal, both slices covered), pass-position (varyings class: slice 0 in
// full, slice 1 position + depth), mismatch (any byte differs: REFUSED), uncovered (no pixel in a slice after every
// attempt: not proven, treat as refused), create (NvAPI refused the clone: refused), crash (the child process died on
// this shader: refused), harness (the harness cannot draw it: unsupported signature / resource; not proven),
// per-view-b<slot> (its position reads a row of a buffer DCS binds per view outside the two families, b5 / b10 in the
// R123 captures: the clone would read the LEFT copy for the right eye; found by lrpc::BufferTaint, not drawn: refused).
//
// Output (--out <dir>):
//   lrp_exact.csv     hash,key64,family,class,verdict,cov0,cov1,diff0,diff1,vdiff1,eyes_differ,pairs,real_cbs,detail
//   lrp_refused.txt   the refusal list S8 / S9 load: '#' comment lines, then one line per shader that must stay
//                     stock: "<hash 32 hex> <key64 16 hex> <verdict> <family>". hash = DXBC checksum bytes 4-19 as S3
//                     prints them (lrp::HashHex); key64 = lrpc::BytecodeKey of that bytecode (pass it to
//                     lrpc::Cache::Block). Every verdict other than pass / pass-position is listed (mismatch, uncovered,
//                     create, crash, harness).
//   lrp_varyings.txt  the shaders compared on position only (class varyings, for S7): same line format.
//   SUMMARY.txt       counts per family and verdict, the pairs used, the b7 row list.
//
// Command line (pep_exact_lr.exe, target DcsQvCullPepExactLr; needs an NVIDIA GPU with single-pass stereo; never run
// by ctest):
//   pep_exact_lr --selftest --gdd <census dir>                  harness self-test (synthetic DCS-shaped shaders: exact
//                                                                ones pass, a wrong b13 is caught, a varying is flagged)
//   pep_exact_lr --list --folders <d;d> --gdd <dir>             the clone set: families, classes, loops, resources
//   pep_exact_lr --run --folders <d;d> --gdd <dir>[;<dir>] --out <dir> [--b7rows min|observed] [--limit n]
//                [--only <hash>] [--attempts n]
//   pep_exact_lr --disasm --only <hash> --folders <d;d> --gdd <dir>   the stock shader and its clone, disassembled
// --folders: the shader folders (*.meta2 of a read-only COPY of metashaders2, *.dxbc dumps), read through S3's
// lrp::FillFromCache. --gdd: census_engine folders (each gives one L/R pair; every shader is drawn with every pair).
// --b7rows: the model family's row list: min = S3's kPvRowsLrMin as S1 uses it (default), observed = min plus every row
// that differs between the loaded b7 pairs. --run spawns itself (--child) so a driver fault on one shader costs only
// that shader. Exit codes: 0 done, 3 no NVIDIA device / NvAPI / single-pass stereo, 2 usage, 4 inputs missing.
// Env: QV_LRPX_VERBOSE=1 prints every comparison. Namespace lrpx (S4).
#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../src/nvapi_sps_min.h"
#define DCSQV_PEP_NO_RUNTIME
#define LRP_CAPTURE_NO_RUNTIME
#include "../src/per_eye_pass.h"
#include "../src/lrp_clone.h"
#include "../src/lrp_capture.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace lrpx {

template <class T>
void Rel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed * 0x9e3779b97f4a7c15ull + 0x632be59bd9b4e019ull) {}
  uint64_t Next() {
    uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  float F(float lo, float hi) { return lo + (hi - lo) * static_cast<float>((Next() >> 40) * (1.0 / 16777216.0)); }
  uint32_t U(uint32_t n) { return n ? static_cast<uint32_t>(Next() % n) : 0; }
};

std::vector<std::string> Split(const std::string& s, char sep) {
  std::vector<std::string> v;
  size_t a = 0;
  for (;;) {
    const size_t b = s.find(sep, a);
    v.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
    if (b == std::string::npos) break;
    a = b + 1;
  }
  return v;
}
std::wstring Wide(const std::string& s) {
  std::wstring w;
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  if (n > 0) {
    w.resize(n - 1);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
  }
  return w;
}
bool ReadText(const std::string& path, std::string& out) {
  std::vector<uint8_t> b;
  if (!pep::ReadFileBytes(Wide(path), b, 1ull << 30)) return false;
  out.assign(reinterpret_cast<const char*>(b.data()), b.size());
  return true;
}
bool HexBytes(const std::string& h, std::vector<uint8_t>& out) {
  out.clear();
  if (h.size() % 2) return false;
  out.reserve(h.size() / 2);
  for (size_t i = 0; i < h.size(); i += 2) {
    int v = 0;
    for (int j = 0; j < 2; ++j) {
      const char c = h[i + j];
      const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
      if (d < 0) return false;
      v = v * 16 + d;
    }
    out.push_back(static_cast<uint8_t>(v));
  }
  return true;
}
lrp::Hash HashOf(const uint8_t* b) {
  lrp::Hash h;
  memcpy(h.data(), b + 4, 16);
  return h;
}

// ---------------------------------------------------------------------------
// The R123 census capture: the L/R pair and DCS's own constant buffers per shader
// ---------------------------------------------------------------------------
struct Pair {
  std::string label;                         // "<dir leaf> f0 L=<cid> R=<cid> b7 L=<cid> R=<cid>"
  std::vector<uint8_t> tcL, tcR, pvL, pvR;   // pvL / pvR empty: no b7 pair in this capture
  uint32_t w = 0, h = 0;                     // render size (TerrainContext row 44 z / w)
  // VS hash -> slot -> bytes: the constant buffers of the first draw of that shader in the LEFT / RIGHT view of the frame.
  std::unordered_map<lrp::Hash, std::map<uint32_t, std::vector<uint8_t>>, lrp::HashHasher> cbs, cbsR;
  // Per slot (0-13), over the shaders drawn in both views: first LEFT draw vs first RIGHT draw, contents equal / not.
  uint32_t same[14] = {}, diff[14] = {};
  // Per slot: the content bound most often in the LEFT / RIGHT view (the other shaders' stand-in for a global buffer).
  std::map<uint32_t, std::vector<uint8_t>> defL, defR;
  bool PerView(uint32_t slot) const { return slot < 14 && diff[slot] > same[slot]; }
};

// Camera position in the buffer's frame from TerrainContext rows 0-2 (the view matrix's rows, translation in .w).
void CameraOf(const uint8_t* tc, double pos[3], double right[3]) {
  float r[12];
  memcpy(r, tc, 48);
  for (int k = 0; k < 3; ++k) {
    pos[k] = -(static_cast<double>(r[k]) * r[3] + static_cast<double>(r[4 + k]) * r[7] + static_cast<double>(r[8 + k]) * r[11]);
    right[k] = r[k];
  }
}

bool LoadGdd(const std::string& dir, Pair& p, std::string& err) {
  std::string cbText, evText, shText;
  if (!ReadText(dir + "\\gdd_cb.csv", cbText) || !ReadText(dir + "\\gdd_events.csv", evText) || !ReadText(dir + "\\gdd_shader.csv", shText)) {
    err = "gdd_cb / gdd_events / gdd_shader .csv missing in " + dir;
    return false;
  }
  std::unordered_map<std::string, std::vector<uint8_t>> cb;
  for (const std::string& line : Split(cbText, '\n')) {
    const std::vector<std::string> f = Split(line, ',');
    if (f.size() < 3 || f[0] == "cid24") continue;
    std::vector<uint8_t> b;
    std::string hx = f[2];
    while (!hx.empty() && (hx.back() == '\r' || hx.back() == ' ')) hx.pop_back();
    if (HexBytes(hx, b) && !b.empty()) cb.emplace(f[0], std::move(b));
  }
  std::unordered_map<std::string, lrp::Hash> vsHash;
  for (const std::string& line : Split(shText, '\n')) {
    const std::vector<std::string> f = Split(line, ',');
    lrp::Hash h;
    if (f.size() >= 4 && f[1] == "V" && lrp::HashFromHex(f[3].c_str(), &h)) vsHash[f[0]] = h;
  }
  // Frame 0's draws: VS id and the VS constant buffers per slot.
  struct Draw {
    std::string vs;
    std::map<uint32_t, std::string> slots;
  };
  std::vector<Draw> draws;
  std::map<std::string, int> tcCount;
  std::map<std::string, std::map<std::string, int>> b7With;
  for (const std::string& line : Split(evText, '\n')) {
    if (line.size() < 2 || line[0] != '0' || line[1] != ',') continue;  // frame 0 (complete cb contents)
    const size_t q = line.find('"');
    if (q == std::string::npos) continue;
    const std::string binds = line.substr(q + 1);
    if (binds.find("VS=S") == std::string::npos) continue;
    Draw d;
    for (const std::string& tok : Split(binds, ' ')) {
      if (tok.rfind("VS=S", 0) == 0) d.vs = tok.substr(4);
      if (tok.rfind("cV", 0) == 0) {
        const size_t eq = tok.find('='), colon = tok.rfind(':');
        if (eq == std::string::npos || colon == std::string::npos) continue;
        d.slots[static_cast<uint32_t>(atoi(tok.substr(2, eq - 2).c_str()))] = tok.substr(colon + 1);
      }
    }
    if (d.vs.empty() || d.vs == "0") continue;
    auto t = d.slots.find(11);
    if (t != d.slots.end()) {
      ++tcCount[t->second];
      auto b = d.slots.find(7);
      if (b != d.slots.end()) ++b7With[t->second][b->second];
    }
    draws.push_back(std::move(d));
  }
  std::vector<std::pair<int, std::string>> top;
  for (const auto& kv : tcCount) {
    auto it = cb.find(kv.first);
    if (it != cb.end() && it->second.size() == static_cast<size_t>(pep::kTcBytes)) top.push_back({kv.second, kv.first});
  }
  std::sort(top.rbegin(), top.rend());
  if (top.size() > 8) top.resize(8);
  int best = -1;
  std::string a, b;
  for (size_t i = 0; i < top.size(); ++i)
    for (size_t j = i + 1; j < top.size(); ++j) {
      const uint8_t* x = cb[top[i].second].data();
      const uint8_t* y = cb[top[j].second].data();
      if (lrpc::VerifyPair(x, y) != 0 || memcmp(x + 16 * 20, y + 16 * 20, 64) == 0) continue;
      const int score = std::min(top[i].first, top[j].first);
      if (score > best) best = score, a = top[i].second, b = top[j].second;
    }
  if (best < 0) {
    err = "no L/R TerrainContext pair in frame 0 of " + dir;
    return false;
  }
  double pa[3], pb[3], ra[3], rb[3];
  CameraOf(cb[a].data(), pa, ra);
  CameraOf(cb[b].data(), pb, rb);
  if ((pb[0] - pa[0]) * ra[0] + (pb[1] - pa[1]) * ra[1] + (pb[2] - pa[2]) * ra[2] < 0) std::swap(a, b);  // b: the right eye
  p.tcL = cb[a], p.tcR = cb[b];
  float sz[4];
  memcpy(sz, p.tcL.data() + 16 * 44, 16);
  p.w = sz[2] >= 16 && sz[2] <= 8192 ? static_cast<uint32_t>(sz[2]) : 640;
  p.h = sz[3] >= 16 && sz[3] <= 8192 ? static_cast<uint32_t>(sz[3]) : 640;
  auto most = [&](const std::string& tc) {
    std::string m;
    int n = 0;
    for (const auto& kv : b7With[tc])
      if (kv.second > n && cb.count(kv.first)) n = kv.second, m = kv.first;
    return m;
  };
  const std::string pa7 = most(a), pb7 = most(b);
  if (!pa7.empty() && !pb7.empty() && pa7 != pb7) p.pvL = cb[pa7], p.pvR = cb[pb7];
  std::string leaf = dir;
  while (!leaf.empty() && (leaf.back() == '\\' || leaf.back() == '/')) leaf.pop_back();
  size_t cut = leaf.find_last_of("\\/");
  if (cut != std::string::npos && cut > 0) cut = leaf.find_last_of("\\/", cut - 1);
  if (cut != std::string::npos) leaf = leaf.substr(cut + 1);
  p.label = leaf + " frame0 tc L=" + a + " R=" + b + " (" + std::to_string(tcCount[a]) + "/" + std::to_string(tcCount[b]) +
            " draws) b7 L=" + (p.pvL.empty() ? "-" : pa7) + " R=" + (p.pvR.empty() ? "-" : pb7) + " size " +
            std::to_string(p.w) + "x" + std::to_string(p.h);
  std::map<std::string, const Draw*> firstL, firstR;  // VS id -> its first draw in each view
  std::map<uint32_t, std::map<std::string, int>> mostL, mostR;
  for (const Draw& d : draws) {
    auto t = d.slots.find(11);
    if (t == d.slots.end() || (t->second != a && t->second != b)) continue;
    const bool left = t->second == a;
    (left ? firstL : firstR).emplace(d.vs, &d);
    for (const auto& s : d.slots)
      if (s.first < 14) ++(left ? mostL : mostR)[s.first][s.second];
    auto h = vsHash.find(d.vs);
    auto& dst = left ? p.cbs : p.cbsR;
    if (h == vsHash.end() || dst.count(h->second)) continue;
    std::map<uint32_t, std::vector<uint8_t>> m;
    for (const auto& s : d.slots) {
      auto c = cb.find(s.second);
      if (c != cb.end()) m[s.first] = c->second;
    }
    dst.emplace(h->second, std::move(m));
  }
  for (const auto& l : firstL) {
    auto r = firstR.find(l.first);
    if (r == firstR.end()) continue;
    for (const auto& s : l.second->slots) {
      auto o = r->second->slots.find(s.first);
      if (s.first >= 14 || o == r->second->slots.end()) continue;
      ++(o->second == s.second ? p.same : p.diff)[s.first];
    }
  }
  for (int side = 0; side < 2; ++side)
    for (const auto& s : side ? mostR : mostL) {
      std::string m;
      int n = 0;
      for (const auto& kv : s.second)
        if (kv.second > n && cb.count(kv.first)) n = kv.second, m = kv.first;
      if (n) (side ? p.defR : p.defL)[s.first] = cb[m];
    }
  return true;
}

// ---------------------------------------------------------------------------
// The vertex shader's signatures and declarations
// ---------------------------------------------------------------------------
struct SigEl {
  std::string name;
  uint32_t idx = 0, sys = 0, comp = 0, reg = 0;
  uint8_t mask = 0, rw = 0;
};
// output: OSGN / OSG1, else ISGN / ISG1. False: malformed. No chunk: empty, true.
bool ReadSignature(const uint8_t* b, size_t n, bool output, std::vector<SigEl>& out) {
  out.clear();
  std::vector<pep::Chunk> ch;
  if (!pep::ParseContainer(b, n, ch)) return false;
  const char k = output ? 'O' : 'I';
  for (const pep::Chunk& c : ch) {
    const bool v0 = c.fourcc == pep::FourCc(k, 'S', 'G', 'N'), v1 = c.fourcc == pep::FourCc(k, 'S', 'G', '1');
    if (!v0 && !v1) continue;
    const uint8_t* d = b + c.off;
    const uint32_t stride = v1 ? 32 : 24, base = v1 ? 4 : 0;
    if (c.size < 8) return false;
    const uint32_t cnt = pep::Rd32(d);
    if (cnt > 64 || 8ull + static_cast<uint64_t>(stride) * cnt > c.size) return false;
    for (uint32_t i = 0; i < cnt; ++i) {
      const uint8_t* e = d + 8 + stride * i + base;
      SigEl s;
      const uint32_t name = pep::Rd32(e);
      s.idx = pep::Rd32(e + 4), s.sys = pep::Rd32(e + 8), s.comp = pep::Rd32(e + 12), s.reg = pep::Rd32(e + 16);
      s.mask = e[20], s.rw = e[21];
      if (name >= c.size) return false;
      for (uint32_t q = name; q < c.size && d[q]; ++q) s.name += static_cast<char>(d[q]);
      out.push_back(s);
    }
    return true;
  }
  return true;
}

struct Res {
  uint32_t slot = 0, kind = 0, dim = 0, ret = 0, stride = 0;  // kind 0 typed, 1 raw, 2 structured
};
struct Decls {
  uint32_t cbRows[16] = {};
  uint32_t cbMask = 0;
  std::vector<Res> res;
  uint32_t samp = 0, sampCmp = 0;
  bool loop = false;
  std::string bad;  // something the harness does not draw
};
bool ReadDecls(const uint8_t* b, size_t n, Decls& d) {
  std::vector<pep::Chunk> ch;
  if (!pep::ParseContainer(b, n, ch)) return d.bad = "container", false;
  for (const pep::Chunk& c : ch) {
    if (c.fourcc != pep::FourCc('S', 'H', 'D', 'R') && c.fourcc != pep::FourCc('S', 'H', 'E', 'X')) continue;
    pep::Code code;
    if (pep::ReadCode(b + c.off, c.size, code) != pep::kPwOk) return d.bad = "tokens", false;
    for (const pep::Ins& i : code.ins) {
      const uint32_t* t = code.tok.data() + i.pos;
      pep::Opnd o;
      const bool hasOp = i.first < i.len && pep::DecodeOperand(t + i.first, i.len - i.first, o);
      switch (i.op) {
        case pep::kOpDclConstantBuffer: {
          if (!hasOp || o.dim != 2) return d.bad = "cb decl", false;
          const uint32_t slot = t[i.first + o.imm[0]], rows = t[i.first + o.imm[1]];
          if (slot >= 14) return d.bad = "cb slot " + std::to_string(slot), false;
          d.cbRows[slot] = rows, d.cbMask |= 1u << slot;
          break;
        }
        case pep::kOpDclResource: {
          if (!hasOp || o.dim != 1 || i.first + o.len >= i.len) return d.bad = "resource decl", false;
          Res r;
          r.slot = t[i.first + o.imm[0]], r.kind = 0, r.dim = (t[0] >> 11) & 0x1f, r.ret = t[i.first + o.len] & 0xf;
          if (r.dim == 4 || r.dim == 9) return d.bad = "multisampled texture", false;
          d.res.push_back(r);
          break;
        }
        case 161:  // dcl_resource_raw
        case pep::kOpDclResourceStructured: {
          if (!hasOp || o.dim != 1) return d.bad = "buffer decl", false;
          Res r;
          r.slot = t[i.first + o.imm[0]], r.kind = i.op == 161 ? 1 : 2;
          if (r.kind == 2) {
            if (i.first + o.len >= i.len) return d.bad = "structured decl", false;
            r.stride = t[i.first + o.len];
            if (!r.stride || r.stride > 2048) return d.bad = "structured stride", false;
          }
          d.res.push_back(r);
          break;
        }
        case 90: {  // dcl_sampler
          if (!hasOp || o.dim != 1) return d.bad = "sampler decl", false;
          const uint32_t slot = t[i.first + o.imm[0]];
          if (slot >= 16) return d.bad = "sampler slot", false;
          d.samp |= 1u << slot;
          if (((t[0] >> 11) & 0xf) == 1) d.sampCmp |= 1u << slot;
          break;
        }
        case pep::kOpLoop:
          d.loop = true;
          break;
        case 156: case 157: case 158: case 159: case 160:
          return d.bad = "UAV / group shared", false;
        default:
          break;
      }
    }
    return true;
  }
  return d.bad = "no shader code", false;
}

// ---------------------------------------------------------------------------
// The pixel shader: target 0 = SV_Position, targets 1.. = output registers of the vertex shader, raw bits
// ---------------------------------------------------------------------------
std::vector<uint8_t> g_osgnTargets[9];  // OSGN chunk of an fxc pixel shader with n uint4 targets
bool InitTargetsOsgn() {
  for (int n = 1; n <= 8; ++n) {
    std::string src = "struct O {";
    for (int k = 0; k < n; ++k) src += " uint4 t" + std::to_string(k) + " : SV_Target" + std::to_string(k) + ";";
    src += " }; O main(float4 p : SV_Position) { O o;";
    for (int k = 0; k < n; ++k) src += " o.t" + std::to_string(k) + " = asuint(p);";
    src += " return o; }";
    ID3DBlob *code = nullptr, *err = nullptr;
    if (FAILED(D3DCompile(src.c_str(), src.size(), "osgn", nullptr, nullptr, "main", "ps_5_0", 0, 0, &code, &err)) || !code) {
      if (err) err->Release();
      return false;
    }
    const uint8_t* b = static_cast<const uint8_t*>(code->GetBufferPointer());
    std::vector<pep::Chunk> ch;
    if (pep::ParseContainer(b, code->GetBufferSize(), ch))
      for (const pep::Chunk& c : ch)
        if (c.fourcc == pep::FourCc('O', 'S', 'G', 'N')) g_osgnTargets[n].assign(b + c.off, b + c.off + c.size);
    code->Release();
    if (g_osgnTargets[n].empty()) return false;
  }
  return true;
}

// The input signature of the pixel shader: the vertex shader's outputs as they are (names, registers, masks), read
// components = the declared mask of the registers this pixel shader reads.
std::vector<uint8_t> BuildIsgn(const std::vector<SigEl>& osgn, const std::set<uint32_t>& readRegs) {
  std::vector<uint8_t> d(8 + 24 * osgn.size(), 0);
  pep::Wr32(d.data(), static_cast<uint32_t>(osgn.size()));
  pep::Wr32(d.data() + 4, 8);
  for (size_t i = 0; i < osgn.size(); ++i) {
    const SigEl& s = osgn[i];
    uint8_t* e = d.data() + 8 + 24 * i;
    pep::Wr32(e, static_cast<uint32_t>(d.size()));
    d.insert(d.end(), s.name.begin(), s.name.end());
    d.push_back(0);
    e = d.data() + 8 + 24 * i;  // insert may move
    pep::Wr32(e + 4, s.idx), pep::Wr32(e + 8, s.sys), pep::Wr32(e + 12, s.comp), pep::Wr32(e + 16, s.reg);
    e[20] = s.mask, e[21] = readRegs.count(s.reg) ? s.mask : 0;
  }
  while (d.size() % 4) d.push_back(0);
  return d;
}

// regs: up to 7 output registers (not the position). Empty: refused (why).
std::vector<uint8_t> BuildPs(const std::vector<SigEl>& osgn, uint32_t posReg, const std::vector<uint32_t>& regs, std::string* why) {
  const uint32_t nT = 1 + static_cast<uint32_t>(regs.size());
  std::vector<uint32_t> tk = {0x50u, 0u};  // ps_5_0, length
  auto inOp = [](uint32_t mask, uint32_t reg) { return std::array<uint32_t, 2>{2u | (mask << 4) | (1u << 12) | (1u << 20), reg}; };
  uint32_t posMask = 0;
  for (const SigEl& s : osgn)
    if (s.reg == posReg) posMask |= s.mask;
  {  // dcl_input_ps_siv linear noperspective v<pos>, position
    const auto o = inOp(posMask, posReg);
    tk.insert(tk.end(), {100u | (4u << 11) | (4u << 24), o[0], o[1], 1u});
  }
  // regMask: the components the vertex shader writes (an output signature's rw byte = components never written); a
  // declared component it never writes is not read (undefined).
  std::vector<uint32_t> regMask(regs.size(), 0);
  for (size_t k = 0; k < regs.size(); ++k) {
    uint32_t sys = 0, mask = 0;
    bool mixed = false;
    for (const SigEl& s : osgn) {
      if (s.reg != regs[k]) continue;
      if (mask && s.sys != sys) mixed = true;
      sys = s.sys, mask |= s.mask;
      regMask[k] |= s.mask & ~s.rw & 0xfu;
    }
    if (mixed || (sys != 0 && sys != 2 && sys != 3)) {
      *why = "output register " + std::to_string(regs[k]) + " system value " + std::to_string(sys);
      return {};
    }
    const auto o = inOp(mask, regs[k]);
    if (sys == 0)
      tk.insert(tk.end(), {98u | (1u << 11) | (3u << 24), o[0], o[1]});  // dcl_input_ps constant
    else
      tk.insert(tk.end(), {100u | (2u << 11) | (4u << 24), o[0], o[1], sys});  // clip / cull distance: linear
  }
  for (uint32_t t = 0; t < nT; ++t) tk.insert(tk.end(), {101u | (3u << 24), 2u | (0xfu << 4) | (2u << 12) | (1u << 20), t});
  auto outOp = [](uint32_t mask, uint32_t t) { return std::array<uint32_t, 2>{2u | (mask << 4) | (2u << 12) | (1u << 20), t}; };
  // Source swizzle: identity on the written components, the first written component elsewhere (no read of an undeclared
  // component, as fxc writes it: v1.xyxx).
  auto srcV = [](uint32_t reg, uint32_t mask) {
    uint32_t first = 0;
    while (first < 3 && !(mask >> first & 1)) ++first;
    uint32_t sw = 0;
    for (uint32_t k = 0; k < 4; ++k) sw |= ((mask >> k & 1) ? k : first) << (2 * k);
    return std::array<uint32_t, 2>{2u | (1u << 2) | (sw << 4) | (1u << 12) | (1u << 20), reg};
  };
  for (uint32_t t = 0; t < nT; ++t) {
    const auto z = outOp(0xf, t);
    tk.insert(tk.end(), {54u | (8u << 24), z[0], z[1], 2u | (4u << 12), 0u, 0u, 0u, 0u});  // mov o.xyzw, l(0)
    const uint32_t mask = t == 0 ? posMask : regMask[t - 1];
    if (!mask) continue;
    const auto d = outOp(mask, t);
    const auto s = srcV(t == 0 ? posReg : regs[t - 1], mask);
    tk.insert(tk.end(), {54u | (5u << 24), d[0], d[1], s[0], s[1]});  // mov o.mask, v.xyzw
  }
  tk.push_back(62u | (1u << 24));  // ret
  tk[1] = static_cast<uint32_t>(tk.size());
  std::set<uint32_t> read(regs.begin(), regs.end());
  read.insert(posReg);
  std::vector<pep::ChunkData> chunks(3);
  chunks[0].fourcc = pep::FourCc('I', 'S', 'G', 'N'), chunks[0].data = BuildIsgn(osgn, read);
  chunks[1].fourcc = pep::FourCc('O', 'S', 'G', 'N'), chunks[1].data = g_osgnTargets[nT];
  chunks[2].fourcc = pep::FourCc('S', 'H', 'E', 'X');
  chunks[2].data.resize(tk.size() * 4);
  memcpy(chunks[2].data.data(), tk.data(), tk.size() * 4);
  return pep::BuildContainer(chunks);
}

// ---------------------------------------------------------------------------
// The GPU
// ---------------------------------------------------------------------------
struct Gpu {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  nvsps::Api api;
  ID3D11SamplerState* samp = nullptr;
  ID3D11SamplerState* sampCmp = nullptr;
  ID3D11DepthStencilState* dss = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  std::string desc;
};
int OpenGpu(Gpu& g) {
  IDXGIFactory1* fac = nullptr;
  if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&fac)))) return 3;
  IDXGIAdapter1* ad = nullptr;
  DXGI_ADAPTER_DESC1 desc = {};
  for (UINT i = 0; fac->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i) {
    ad->GetDesc1(&desc);
    if (desc.VendorId == 0x10de) break;
    Rel(ad);
  }
  Rel(fac);
  if (!ad) return 3;
  LARGE_INTEGER umd = {};
  ad->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd);
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;  // DCS's level
  const HRESULT hr = D3D11CreateDevice(ad, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g.dev, nullptr, &g.ctx);
  Rel(ad);
  if (FAILED(hr)) return 3;
  if (nvsps::Bind(LoadLibraryW(L"nvapi64.dll"), g.api) != 0) return 3;
  nvsps::QuerySps q = {nvsps::kQuerySpsVer, 0};
  if (g.api.query(g.dev, &q) != 0 || (q.bits & 3) != 3) return 3;
  char b[256];
  snprintf(b, sizeof(b), "%ls, driver %u.%u.%u.%u", desc.Description, HIWORD(umd.HighPart), LOWORD(umd.HighPart), HIWORD(umd.LowPart),
           LOWORD(umd.LowPart));
  g.desc = b;
  D3D11_SAMPLER_DESC sd = {};
  sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
  sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
  sd.MaxLOD = D3D11_FLOAT32_MAX;
  sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
  g.dev->CreateSamplerState(&sd, &g.samp);
  sd.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR;
  sd.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
  g.dev->CreateSamplerState(&sd, &g.sampCmp);
  D3D11_DEPTH_STENCIL_DESC dsd = {};
  dsd.DepthEnable = TRUE;
  dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
  dsd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;  // DCS's reversed depth
  g.dev->CreateDepthStencilState(&dsd, &g.dss);
  D3D11_RASTERIZER_DESC rd = {};
  rd.FillMode = D3D11_FILL_SOLID;
  rd.CullMode = D3D11_CULL_NONE;
  rd.DepthClipEnable = TRUE;
  rd.ScissorEnable = TRUE;
  g.dev->CreateRasterizerState(&rd, &g.rs);
  if (!g.samp || !g.sampCmp || !g.dss || !g.rs || !InitTargetsOsgn()) return 3;
  return 0;
}

// Two-slice arrays: 8 uint targets + depth, views per slice and all slices, staging copies.
struct Targets {
  uint32_t w = 0, h = 0;
  ID3D11Texture2D* col[8] = {};
  ID3D11Texture2D* depth = nullptr;
  ID3D11Texture2D* stCol[8] = {};
  ID3D11Texture2D* stDepth = nullptr;
  ID3D11RenderTargetView* rtvAll[8] = {};
  ID3D11RenderTargetView* rtvSlice[2][8] = {};
  ID3D11DepthStencilView* dsvAll = nullptr;
  ID3D11DepthStencilView* dsvSlice[2] = {};
  void Release() {
    for (int c = 0; c < 8; ++c) {
      Rel(col[c]), Rel(stCol[c]), Rel(rtvAll[c]), Rel(rtvSlice[0][c]), Rel(rtvSlice[1][c]);
    }
    Rel(depth), Rel(stDepth), Rel(dsvAll), Rel(dsvSlice[0]), Rel(dsvSlice[1]);
  }
  bool Make(ID3D11Device* dev, uint32_t W, uint32_t H) {
    if (w == W && h == H && depth) return true;
    Release();
    w = W, h = H;
    for (int c = 0; c < 8; ++c) {
      D3D11_TEXTURE2D_DESC d = {W, H, 1, 2, DXGI_FORMAT_R32G32B32A32_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
      if (FAILED(dev->CreateTexture2D(&d, nullptr, &col[c]))) return false;
      d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      if (FAILED(dev->CreateTexture2D(&d, nullptr, &stCol[c]))) return false;
      D3D11_RENDER_TARGET_VIEW_DESC rv = {};
      rv.Format = DXGI_FORMAT_R32G32B32A32_UINT;
      rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
      rv.Texture2DArray.ArraySize = 2;
      if (FAILED(dev->CreateRenderTargetView(col[c], &rv, &rtvAll[c]))) return false;
      for (UINT s = 0; s < 2; ++s) {
        rv.Texture2DArray.FirstArraySlice = s, rv.Texture2DArray.ArraySize = 1;
        if (FAILED(dev->CreateRenderTargetView(col[c], &rv, &rtvSlice[s][c]))) return false;
      }
    }
    D3D11_TEXTURE2D_DESC d = {W, H, 1, 2, DXGI_FORMAT_R32_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &depth))) return false;
    d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &stDepth))) return false;
    D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
    dv.Format = DXGI_FORMAT_D32_FLOAT;
    dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
    dv.Texture2DArray.ArraySize = 2;
    if (FAILED(dev->CreateDepthStencilView(depth, &dv, &dsvAll))) return false;
    for (UINT s = 0; s < 2; ++s) {
      dv.Texture2DArray.FirstArraySlice = s, dv.Texture2DArray.ArraySize = 1;
      if (FAILED(dev->CreateDepthStencilView(depth, &dv, &dsvSlice[s]))) return false;
    }
    return true;
  }
  void Clear(ID3D11DeviceContext* ctx) {
    const UINT zero[4] = {0, 0, 0, 0};
    for (int c = 0; c < 8; ++c) ctx->ClearRenderTargetView(rtvAll[c], reinterpret_cast<const float*>(zero));
    ctx->ClearDepthStencilView(dsvAll, D3D11_CLEAR_DEPTH, 0.0f, 0);
  }
  // slices[s][t]: target t (0..n-1) of slice s, then depth at index n; tightly packed.
  bool Read(ID3D11DeviceContext* ctx, uint32_t n, std::vector<uint8_t> (&out)[2][9]) {
    for (uint32_t t = 0; t <= n; ++t) {
      ID3D11Texture2D* src = t < n ? col[t] : depth;
      ID3D11Texture2D* st = t < n ? stCol[t] : stDepth;
      const uint32_t bpp = t < n ? 16 : 4;
      ctx->CopyResource(st, src);
      for (UINT s = 0; s < 2; ++s) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(st, s, D3D11_MAP_READ, 0, &m))) return false;
        out[s][t].resize(static_cast<size_t>(w) * h * bpp);
        for (UINT y = 0; y < h; ++y)
          memcpy(&out[s][t][static_cast<size_t>(y) * w * bpp], static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch,
                 static_cast<size_t>(w) * bpp);
        ctx->Unmap(st, s);
      }
    }
    return true;
  }
};

ID3D11Buffer* MakeBuffer(ID3D11Device* dev, UINT bytes, UINT bind, const void* data, UINT misc = 0, UINT stride = 0) {
  D3D11_BUFFER_DESC bd = {bytes, D3D11_USAGE_DEFAULT, bind, 0, misc, stride};
  D3D11_SUBRESOURCE_DATA sd = {data, 0, 0};
  ID3D11Buffer* b = nullptr;
  dev->CreateBuffer(&bd, data ? &sd : nullptr, &b);
  return b;
}

// Bounded synthetic words: with a dynamic loop in the shader, a word read as an integer count must stay small. Floats
// of magnitude < 2^-100 would collapse positions, so the safe fill is a mix: the low half of each 16-byte row are
// floats in [-scale, scale], the high half small integers (0..15) whose float reading is a denormal. Without a loop:
// every word a float.
// mixed: buffers DCS indexes through (instance -> matrix -> bone): 3 words in 8 are small integers (a valid index), the
// rest floats, so a fair share of the fetch chains reach data.
void SafeFill(Rng& r, float scale, bool loop, uint8_t* p, size_t bytes, bool mixed = false) {
  for (size_t i = 0; i + 4 <= bytes; i += 4) {
    uint32_t v;
    if ((loop && (i / 4) % 4 >= 2) || (mixed && r.U(8) < 3)) {
      v = r.U(loop ? 16 : 32);
    } else {
      const float f = r.F(-scale, scale);
      memcpy(&v, &f, 4);
    }
    memcpy(p + i, &v, 4);
  }
}

// ---------------------------------------------------------------------------
// One shader on the GPU
// ---------------------------------------------------------------------------
struct Verdict {
  std::string verdict = "harness", detail;
  uint64_t cov[2] = {0, 0};       // stock pixels covered per slice (summed over attempts and groups)
  uint64_t diff[2] = {0, 0};      // compared bytes that differ, pixels (targets + depth), per slice
  uint64_t vdiff1 = 0;            // varyings class: pixels whose varyings differ on slice 1 (not counted)
  uint32_t extraVary = 0;         // outputs fed by a per-view row of a buffer outside the families (class varyings)
  bool eyesDiffer = false;
  int pairs = 0;
  bool realCbs = false;
};

struct Shader {
  std::vector<uint8_t> blob;
  const lrpc::Clone* clone = nullptr;
  lrp::Hash hash{};
};

struct Opts {
  int attempts = 2;
  bool corruptB13 = false;  // self-test: b13 from the LEFT copy (the merged right view must differ)
  bool verbose = false;
};

// extra: the per-view buffers DCS binds outside S1's two families (slots whose LEFT and RIGHT contents differ in the
// capture, with the rows that differ). A clone whose position reads one of their per-view rows (or branches on one)
// cannot be exact (it reads the LEFT copy for the right eye): verdict "per-view-b<slot>" without drawing, by S1's own
// analysis (lrpc::BufferTaint). Such a row reaching another output only: the shader is compared as class varyings.
Verdict TestShader(Gpu& g, const Shader& sh, const lrpc::ViewBuffer& fam, const std::vector<Pair>& pairs, const Opts& op,
                   const std::vector<lrpc::ViewBuffer>& extra = {}) {
  Verdict v;
  const uint8_t* b = sh.blob.data();
  const size_t n = sh.blob.size();
  std::vector<SigEl> isgn, osgn;
  Decls dc;
  if (!ReadSignature(b, n, false, isgn) || !ReadSignature(b, n, true, osgn)) return v.detail = "signature", v;
  if (!ReadDecls(b, n, dc)) return v.detail = dc.bad, v;
  uint32_t posReg = 0xffffffff;
  std::set<uint32_t> regSet;
  for (const SigEl& s : osgn) {
    if (s.sys == 1) posReg = s.reg;
    if (s.reg < 32) regSet.insert(s.reg);
  }
  if (posReg >= 32) return v.detail = "no SV_Position", v;
  for (const lrpc::ViewBuffer& xb : extra) {
    if (xb.cb >= 16 || !(dc.cbMask >> xb.cb & 1)) continue;
    const lrpc::Taint t = lrpc::BufferTaint(b, n, xb);
    if (t.fail != pep::kPwOk || (t.outTaint >> posReg & 1)) {
      v.verdict = "per-view-b" + std::to_string(xb.cb);
      v.detail = std::string("b") + std::to_string(xb.cb) + " (per view in DCS, not a clone family): " +
                 (t.fail != pep::kPwOk ? pep::PatchWhyName(t.fail) : "the position reads a per-view row");
      return v;
    }
    if (t.outTaint) v.extraVary |= t.outTaint, v.detail += (v.detail.empty() ? "" : "; ") + std::string("b") + std::to_string(xb.cb) + " per-view row in a varying";
  }
  regSet.erase(posReg);
  std::vector<std::vector<uint32_t>> groups;
  for (uint32_t r : regSet) {
    if (groups.empty() || groups.back().size() == 7) groups.emplace_back();
    groups.back().push_back(r);
  }
  if (groups.empty()) groups.emplace_back();
  const bool varyings = sh.clone->viewVaryings != 0 || v.extraVary != 0;

  // Shaders.
  std::vector<ID3D11PixelShader*> ps(groups.size(), nullptr);
  ID3D11VertexShader *vsStock = nullptr, *vsClone = nullptr;
  ID3D11InputLayout* il = nullptr;
  struct Cleanup {
    std::vector<ID3D11PixelShader*>* ps;
    ID3D11VertexShader** a;
    ID3D11VertexShader** b;
    ID3D11InputLayout** il;
    ~Cleanup() {
      for (auto*& p : *ps) Rel(p);
      Rel(*a), Rel(*b), Rel(*il);
    }
  } cleanup{&ps, &vsStock, &vsClone, &il};
  for (size_t k = 0; k < groups.size(); ++k) {
    std::string why;
    const std::vector<uint8_t> pb = BuildPs(osgn, posReg, groups[k], &why);
    if (pb.empty()) return v.detail = why, v;
    const HRESULT hr = g.dev->CreatePixelShader(pb.data(), pb.size(), nullptr, &ps[k]);
    if (FAILED(hr)) {
      char t[64];
      snprintf(t, sizeof(t), "pixel shader 0x%08lx", static_cast<unsigned long>(hr));
      return v.detail = t, v;
    }
  }
  if (FAILED(g.dev->CreateVertexShader(b, n, nullptr, &vsStock))) return v.detail = "stock CreateVertexShader", v;
  {
    nvsps::CustomSemantic sem[2] = {nvsps::MakeSemantic(nvsps::kSemXyzwRight, "NV_XYZW_RIGHT"),
                                    nvsps::MakeSemantic(nvsps::kSemViewportMask, "NV_VIEWPORT_MASK")};
    nvsps::CreateVsEx args = {nvsps::kCreateVsExVer, 2u, sem, FALSE, FALSE};
    const int st = g.api.createVsEx(g.dev, sh.clone->blob.data(), sh.clone->blob.size(), nullptr, &args, &vsClone);
    if (st != nvsps::kOk || !vsClone) {
      v.verdict = "create";
      v.detail = "CreateVertexShaderEx status " + std::to_string(st);
      return v;
    }
  }
  // Input layout: every non-system input as 4 x 32 bits of its type, one stream.
  std::vector<D3D11_INPUT_ELEMENT_DESC> ied;
  std::vector<uint32_t> inComp;
  for (const SigEl& s : isgn) {
    if (s.sys != 0) continue;  // SV_VertexID / SV_InstanceID: generated
    D3D11_INPUT_ELEMENT_DESC e = {};
    e.SemanticName = s.name.c_str();
    e.SemanticIndex = s.idx;
    e.Format = s.comp == 1 ? DXGI_FORMAT_R32G32B32A32_UINT : s.comp == 2 ? DXGI_FORMAT_R32G32B32A32_SINT : DXGI_FORMAT_R32G32B32A32_FLOAT;
    e.AlignedByteOffset = 16 * static_cast<UINT>(ied.size());
    e.InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
    ied.push_back(e);
    inComp.push_back(s.comp);
  }
  if (!ied.empty() && FAILED(g.dev->CreateInputLayout(ied.data(), static_cast<UINT>(ied.size()), b, n, &il))) return v.detail = "input layout", v;
  const UINT stride = 16 * static_cast<UINT>(std::max<size_t>(ied.size(), 1));

  Targets tS, tM;
  constexpr uint32_t kTris = 2048, kVerts = 3 * kTris;
  // Stream output of the stock shader's SV_Position (the aim below), created from the vertex shader's own bytecode.
  ID3D11GeometryShader* so = nullptr;
  ID3D11Buffer *soBuf = nullptr, *soSt = nullptr;
  struct HoldSo {
    ID3D11GeometryShader** a;
    ID3D11Buffer** b;
    ID3D11Buffer** c;
    ~HoldSo() { Rel(*a), Rel(*b), Rel(*c); }
  } holdSo{&so, &soBuf, &soSt};
  {
    const D3D11_SO_DECLARATION_ENTRY e = {0, "SV_Position", 0, 0, 4, 0};
    const UINT soStride = 16;
    if (SUCCEEDED(g.dev->CreateGeometryShaderWithStreamOutput(b, n, &e, 1, &soStride, 1, D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &so))) {
      soBuf = MakeBuffer(g.dev, kVerts * 16, D3D11_BIND_STREAM_OUTPUT, nullptr);
      D3D11_BUFFER_DESC sd = {kVerts * 16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
      g.dev->CreateBuffer(&sd, nullptr, &soSt);
      if (!soBuf || !soSt) Rel(so);
    }
  }
  struct Aim {
    uint32_t visible = 0, nan = 0, behind = 0, depthOut = 0, sideOut = 0;
  } diag;
  // Per triangle a scale: around the origin (camera-relative buffers) up to 10^6 (absolute world coordinates: a
  // camera inside the cube sees a share of the points whatever its position).
  const float kScales[8] = {0.5f, 4.0f, 32.0f, 256.0f, 2048.0f, 16384.0f, 131072.0f, 1048576.0f};
  bool anyReal = false;
  for (size_t pi = 0; pi < pairs.size(); ++pi) {
    const Pair& P = pairs[pi];
    const bool famTc = fam.cb == 11;
    if (!famTc && P.pvL.empty()) continue;
    if (!tS.Make(g.dev, P.w, P.h) || !tM.Make(g.dev, P.w, P.h)) return v.detail = "targets", v;
    ++v.pairs;
    auto real = P.cbs.find(sh.hash);
    for (int at = 0; at < op.attempts; ++at) {
      Rng rng(0x5eed0000ull + 1000ull * pi + static_cast<uint64_t>(at));
      // Vertices: per triangle a scale and a centre; the three corners around it.
      std::vector<uint8_t> vb(static_cast<size_t>(kVerts) * stride, 0);
      for (uint32_t t = 0; t < kTris; ++t) {
        const float s = kScales[(t + at) % 8];
        const bool big = (t / 4) % 2 == 1;
        float centre[16];
        for (float& c : centre) c = rng.F(-s, s);
        for (uint32_t c = 0; c < 3; ++c) {
          uint8_t* vtx = vb.data() + static_cast<size_t>(3 * t + c) * stride;
          for (size_t e = 0; e < ied.size(); ++e)
            for (int k = 0; k < 4; ++k) {
              uint32_t w;
              if (inComp[e] == 1) {
                w = rng.U(8);
              } else if (inComp[e] == 2) {
                w = static_cast<uint32_t>(static_cast<int32_t>(rng.U(9)) - 4);
              } else {
                const float f = centre[(e * 4 + k) % 16] + (big ? rng.F(-s, s) : rng.F(-s, s) * 0.1f);
                memcpy(&w, &f, 4);
              }
              memcpy(vtx + 16 * e + 4 * k, &w, 4);
            }
        }
      }
      ID3D11Buffer* vbuf = MakeBuffer(g.dev, static_cast<UINT>(vb.size()), D3D11_BIND_VERTEX_BUFFER, vb.data());
      ID3D11Buffer* ibuf = nullptr;
      UINT nIdx = 0;
      // Constant buffers: per-view slots from the pair, DCS's own for the shader when captured, else synthetic.
      ID3D11Buffer* cbL[14] = {};
      ID3D11Buffer* cbR[14] = {};
      const float sc = kScales[(at + 1) % 4];  // buffers and textures: the small scales (they scale and offset)
      for (uint32_t slot = 0; slot < 14; ++slot) {
        if (!(dc.cbMask >> slot & 1)) continue;
        const uint32_t rows = std::max<uint32_t>(dc.cbRows[slot], 1);
        std::vector<uint8_t> l(16ull * std::max<uint32_t>(rows, 1), 0), r;
        auto put = [&](std::vector<uint8_t>& dst, const std::vector<uint8_t>& src) { memcpy(dst.data(), src.data(), std::min(dst.size(), src.size())); };
        bool perView = false;
        if (slot == 11) {
          put(l, P.tcL), r = l, put(r, P.tcR), perView = true;
        } else if (slot == 7 && !P.pvL.empty()) {
          put(l, P.pvL), r = l, put(r, P.pvR), perView = true;
        } else if (real != P.cbs.end() && real->second.count(slot)) {
          // DCS's own buffers of this shader's first LEFT draw; on a slot DCS binds per view (statistics over the
          // capture: the first LEFT and RIGHT draws of a shader differ there), its first RIGHT draw's for the RIGHT eye,
          // so a per-view buffer outside the two families shows as a mismatch, as it would live. (Only per-view slots:
          // the first draws of a shader in the two views may be different objects.)
          put(l, real->second.at(slot));
          auto rr = P.cbsR.find(sh.hash);
          if (P.PerView(slot) && rr != P.cbsR.end() && rr->second.count(slot) && rr->second.at(slot) != real->second.at(slot))
            r = l, put(r, rr->second.at(slot)), perView = true;
          anyReal = true;
        } else if (P.PerView(slot) && P.defL.count(slot) && P.defR.count(slot)) {
          // A slot DCS binds per view (its LEFT and RIGHT draws differ there): the contents bound most often per view.
          put(l, P.defL.at(slot)), r = l, put(r, P.defR.at(slot)), perView = true;
          anyReal = true;
        } else {
          SafeFill(rng, sc, dc.loop, l.data(), l.size());
        }
        cbL[slot] = MakeBuffer(g.dev, static_cast<UINT>(l.size()), D3D11_BIND_CONSTANT_BUFFER, l.data());
        cbR[slot] = perView ? MakeBuffer(g.dev, static_cast<UINT>(r.size()), D3D11_BIND_CONSTANT_BUFFER, r.data()) : (cbL[slot]->AddRef(), cbL[slot]);
      }
      // b13: the RIGHT copy of the clone's family (its canonical rows), + the mask.
      std::vector<uint8_t> right(fam.bufRows * 16ull, 0), b13(fam.B13Bytes(), 0);
      {
        const std::vector<uint8_t>& src = famTc ? (op.corruptB13 ? P.tcL : P.tcR) : (op.corruptB13 ? P.pvL : P.pvR);
        memcpy(right.data(), src.data(), std::min(right.size(), src.size()));
        lrpc::BuildB13(right.data(), fam, lrpc::kDefaultMask, b13.data());
      }
      ID3D11Buffer* cb13 = MakeBuffer(g.dev, static_cast<UINT>(b13.size()), D3D11_BIND_CONSTANT_BUFFER, b13.data());
      // Shader resources and samplers (synthetic, fixed seed).
      std::vector<ID3D11ShaderResourceView*> srvs;
      std::vector<std::pair<uint32_t, ID3D11ShaderResourceView*>> bindSrv;
      std::vector<IUnknown*> keep;
      bool resOk = true;
      for (const Res& rs : dc.res) {
        ID3D11ShaderResourceView* srv = nullptr;
        D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
        if (rs.kind == 1 || rs.kind == 2 || (rs.kind == 0 && rs.dim == 1)) {
          const UINT bytes = rs.kind == 2 ? std::min<UINT>(8u << 20, rs.stride * 65536u) / rs.stride * rs.stride : (1u << 20);
          std::vector<uint8_t> data(bytes);
          SafeFill(rng, sc, dc.loop, data.data(), data.size(), true);  // with a loop: bounded words (a count may come from here)
          UINT misc = rs.kind == 1 ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS : rs.kind == 2 ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0;
          ID3D11Buffer* buf = MakeBuffer(g.dev, bytes, D3D11_BIND_SHADER_RESOURCE, data.data(), misc, rs.kind == 2 ? rs.stride : 0);
          if (!buf) { resOk = false; break; }
          keep.push_back(buf);
          if (rs.kind == 1) {
            sv.Format = DXGI_FORMAT_R32_TYPELESS, sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
            sv.BufferEx.NumElements = bytes / 4, sv.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
          } else if (rs.kind == 2) {
            sv.Format = DXGI_FORMAT_UNKNOWN, sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, sv.Buffer.NumElements = bytes / rs.stride;
          } else {
            sv.Format = rs.ret == 4 ? DXGI_FORMAT_R32G32B32A32_UINT : rs.ret == 3 ? DXGI_FORMAT_R32G32B32A32_SINT : DXGI_FORMAT_R32G32B32A32_FLOAT;
            sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, sv.Buffer.NumElements = bytes / 16;
          }
          if (FAILED(g.dev->CreateShaderResourceView(buf, &sv, &srv))) { resOk = false; break; }
        } else {
          const DXGI_FORMAT fmt = rs.ret == 4 ? DXGI_FORMAT_R32G32B32A32_UINT : rs.ret == 3 ? DXGI_FORMAT_R32G32B32A32_SINT : DXGI_FORMAT_R32G32B32A32_FLOAT;
          UINT W = 64, H = 64, D = 1, A = 1, misc = 0;
          switch (rs.dim) {
            case 2: W = 256, H = 1; break;
            case 3: break;
            case 5: W = H = D = 16; break;
            case 6: W = H = 32, A = 6, misc = D3D11_RESOURCE_MISC_TEXTURECUBE; break;
            case 7: W = 256, H = 1, A = 4; break;
            case 8: A = 4; break;
            case 10: W = H = 32, A = 12, misc = D3D11_RESOURCE_MISC_TEXTURECUBE; break;
            default: resOk = false; break;
          }
          if (!resOk) break;
          const size_t texels = static_cast<size_t>(W) * H * D * A;
          std::vector<uint8_t> data(texels * 16);
          SafeFill(rng, sc, dc.loop, data.data(), data.size());
          std::vector<D3D11_SUBRESOURCE_DATA> init(A);
          for (UINT a = 0; a < A; ++a) init[a] = {data.data() + static_cast<size_t>(a) * W * H * D * 16, W * 16, W * H * 16};
          ID3D11Resource* tex = nullptr;
          if (rs.dim == 2 || rs.dim == 7) {
            D3D11_TEXTURE1D_DESC d = {W, 1, A, fmt, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
            ID3D11Texture1D* t1 = nullptr;
            if (FAILED(g.dev->CreateTexture1D(&d, init.data(), &t1))) { resOk = false; break; }
            tex = t1;
          } else if (rs.dim == 5) {
            D3D11_TEXTURE3D_DESC d = {W, H, D, 1, fmt, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
            ID3D11Texture3D* t3 = nullptr;
            if (FAILED(g.dev->CreateTexture3D(&d, init.data(), &t3))) { resOk = false; break; }
            tex = t3;
          } else {
            D3D11_TEXTURE2D_DESC d = {W, H, 1, A, fmt, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, misc};
            ID3D11Texture2D* t2 = nullptr;
            if (FAILED(g.dev->CreateTexture2D(&d, init.data(), &t2))) { resOk = false; break; }
            tex = t2;
          }
          keep.push_back(tex);
          sv.Format = fmt;
          switch (rs.dim) {
            case 2: sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE1D, sv.Texture1D.MipLevels = 1; break;
            case 3: sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, sv.Texture2D.MipLevels = 1; break;
            case 5: sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D, sv.Texture3D.MipLevels = 1; break;
            case 6: sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE, sv.TextureCube.MipLevels = 1; break;
            case 7: sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE1DARRAY, sv.Texture1DArray.MipLevels = 1, sv.Texture1DArray.ArraySize = A; break;
            case 8: sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY, sv.Texture2DArray.MipLevels = 1, sv.Texture2DArray.ArraySize = A; break;
            case 10: sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY, sv.TextureCubeArray.MipLevels = 1, sv.TextureCubeArray.NumCubes = 2; break;
            default: break;
          }
          if (FAILED(g.dev->CreateShaderResourceView(tex, &sv, &srv))) { resOk = false; break; }
        }
        srvs.push_back(srv);
        bindSrv.push_back({rs.slot, srv});
      }
      auto releaseAttempt = [&]() {
        Rel(vbuf), Rel(ibuf), Rel(cb13);
        for (int s = 0; s < 14; ++s) Rel(cbL[s]), Rel(cbR[s]);
        for (auto*& s : srvs) Rel(s);
        for (IUnknown* k : keep) k->Release();
        keep.clear();
        ID3D11ShaderResourceView* none[128] = {};
        g.ctx->VSSetShaderResources(0, 128, none);
        ID3D11Buffer* noCb[14] = {};
        g.ctx->VSSetConstantBuffers(0, 14, noCb);
      };
      if (!resOk || !vbuf || !cb13) {
        releaseAttempt();
        return v.detail = "resources", v;
      }

      // Pipeline state common to the three draws.
      ID3D11DeviceContext* c = g.ctx;
      c->ClearState();
      c->IASetInputLayout(il);
      c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      const UINT off = 0;
      c->IASetVertexBuffers(0, 1, &vbuf, &stride, &off);
      for (const auto& s : bindSrv) c->VSSetShaderResources(s.first, 1, &s.second);
      for (uint32_t s = 0; s < 16; ++s)
        if (dc.samp >> s & 1) c->VSSetSamplers(s, 1, (dc.sampCmp >> s & 1) ? &g.sampCmp : &g.samp);
      c->OMSetDepthStencilState(g.dss, 0);
      c->RSSetState(g.rs);
      const D3D11_VIEWPORT vp[2] = {{0, 0, static_cast<float>(P.w), static_cast<float>(P.h), 0, 1},
                                    {0, 0, static_cast<float>(P.w), static_cast<float>(P.h), 0, 1}};
      const D3D11_RECT sr[2] = {{0, 0, static_cast<LONG>(P.w), static_cast<LONG>(P.h)}, {0, 0, static_cast<LONG>(P.w), static_cast<LONG>(P.h)}};
      // Aim: the stock LEFT clip positions of instance 0 through stream output; the vertices inside the frustum are
      // joined into extra triangles (drawn after the random ones), so a shader whose random triangles all miss the view
      // still covers pixels whenever some of its vertices land in it.
      if (so) {
        c->VSSetConstantBuffers(0, 14, cbL);
        c->VSSetShader(vsStock, nullptr, 0);
        c->GSSetShader(so, nullptr, 0);
        const UINT soOff = 0;
        c->SOSetTargets(1, &soBuf, &soOff);
        c->Draw(kVerts, 0);
        ID3D11Buffer* noSo = nullptr;
        c->SOSetTargets(1, &noSo, &soOff);
        c->GSSetShader(nullptr, nullptr, 0);
        c->CopyResource(soSt, soBuf);
        D3D11_MAPPED_SUBRESOURCE mp;
        std::vector<uint32_t> idx(kVerts);
        for (uint32_t i = 0; i < kVerts; ++i) idx[i] = i;
        if (SUCCEEDED(c->Map(soSt, 0, D3D11_MAP_READ, 0, &mp))) {
          const float* q = static_cast<const float*>(mp.pData);
          std::vector<uint32_t> vis;
          for (uint32_t i = 0; i < kVerts; ++i) {
            const float x = q[4 * i], y = q[4 * i + 1], z = q[4 * i + 2], w = q[4 * i + 3];
            if (x != x || y != y || z != z || w != w) {
              ++diag.nan;
            } else if (!(w > 0)) {
              ++diag.behind;
            } else if (fabsf(x) <= w && fabsf(y) <= w && z >= 0 && z <= w) {
              vis.push_back(i);
            } else if (z < 0 || z > w) {
              ++diag.depthOut;
            } else {
              ++diag.sideOut;
            }
          }
          c->Unmap(soSt, 0);
          diag.visible += static_cast<uint32_t>(vis.size());
          for (size_t k = 0; k + 2 < vis.size(); ++k) idx.insert(idx.end(), {vis[k], vis[k + 1], vis[k + 2]});
          for (size_t k = 0; k + 2 < vis.size() && k < 3 * 4096; k += 3) idx.insert(idx.end(), {vis[k], vis[vis.size() - 1 - k], vis[(k * 7) % vis.size()]});
        }
        nIdx = static_cast<UINT>(idx.size());
        ibuf = MakeBuffer(g.dev, nIdx * 4, D3D11_BIND_INDEX_BUFFER, idx.data());
        c->IASetIndexBuffer(ibuf, DXGI_FORMAT_R32_UINT, 0);
      }
      auto draw = [&]() {
        if (ibuf)
          c->DrawIndexedInstanced(nIdx, 2, 0, 0, 0);
        else
          c->DrawInstanced(kVerts, 2, 0, 0);
      };
      for (size_t gi = 0; gi < groups.size(); ++gi) {
        const UINT nT = 1 + static_cast<UINT>(groups[gi].size());
        tS.Clear(c), tM.Clear(c);
        c->PSSetShader(ps[gi], nullptr, 0);
        for (int view = 0; view < 2; ++view) {  // stock: one eye at a time
          c->VSSetConstantBuffers(0, 14, view ? cbR : cbL);
          c->OMSetRenderTargets(nT, tS.rtvSlice[view], tS.dsvSlice[view]);
          c->RSSetViewports(1, &vp[view]);
          c->RSSetScissorRects(1, &sr[view]);
          c->VSSetShader(vsStock, nullptr, 0);
          draw();
        }
        {  // merged: LEFT buffers at their slots, b13 = RIGHT copy of the family + mask, one stereo draw
          c->VSSetConstantBuffers(0, 14, cbL);
          c->VSSetConstantBuffers(lrpc::kSlot, 1, &cb13);
          c->OMSetRenderTargets(nT, tM.rtvAll, tM.dsvAll);
          c->RSSetViewports(2, vp);
          c->RSSetScissorRects(2, sr);
          const int on = g.api.setMode(c, 2, 1, 1);
          c->VSSetShader(vsClone, nullptr, 0);
          draw();
          c->VSSetShader(nullptr, nullptr, 0);  // a clone is never bound outside the stereo block
          const int offS = g.api.setMode(c, 1, 0, 0);
          if (on != 0 || offS != 0) {
            releaseAttempt();
            v.detail = "SetSinglePassStereoMode " + std::to_string(on) + "/" + std::to_string(offS);
            return v;
          }
          ID3D11Buffer* none = nullptr;
          c->VSSetConstantBuffers(lrpc::kSlot, 1, &none);
        }
        c->OMSetRenderTargets(0, nullptr, nullptr);
        std::vector<uint8_t> a[2][9], m[2][9];
        if (!tS.Read(c, nT, a) || !tM.Read(c, nT, m) || g.dev->GetDeviceRemovedReason() != S_OK) {
          printf("FATAL device removed 0x%08lx\n", static_cast<unsigned long>(g.dev->GetDeviceRemovedReason()));
          fflush(stdout);
          ExitProcess(5);
        }
        const size_t px = static_cast<size_t>(P.w) * P.h;
        for (int s = 0; s < 2; ++s) {
          uint64_t cov = 0, d = 0, vd = 0;
          for (size_t i = 0; i < px; ++i) {
            static const uint8_t z16[16] = {};
            cov += memcmp(&a[s][0][i * 16], z16, 16) != 0;
            bool bad = memcmp(&a[s][0][i * 16], &m[s][0][i * 16], 16) != 0 || memcmp(&a[s][nT][i * 4], &m[s][nT][i * 4], 4) != 0;
            bool vbad = false;
            for (UINT t = 1; t < nT; ++t) vbad = vbad || memcmp(&a[s][t][i * 16], &m[s][t][i * 16], 16) != 0;
            if (s == 1 && varyings) {
              vd += vbad;
            } else {
              bad = bad || vbad;
            }
            d += bad;
          }
          v.cov[s] += cov, v.diff[s] += d;
          if (s == 1) v.vdiff1 += vd;
          if (op.verbose)
            printf("  pair %zu attempt %d group %zu slice %d: covered %llu, differ %llu%s\n", pi, at, gi, s,
                   static_cast<unsigned long long>(cov), static_cast<unsigned long long>(d),
                   s == 1 && varyings ? (" (varyings differ " + std::to_string(vd) + ", not counted)").c_str() : "");
        }
        if (a[0][0] != a[1][0]) v.eyesDiffer = true;
      }
      c->ClearState();
      releaseAttempt();
      if (v.diff[0] || v.diff[1]) break;
      if (v.cov[0] >= 2000 && v.cov[1] >= 2000) break;  // covered: the next pair
    }
    if (v.diff[0] || v.diff[1]) break;
  }
  v.realCbs = anyReal;
  if (!v.pairs) return v.detail = "no per-view pair for this family", v;
  if (v.diff[0] || v.diff[1])
    v.verdict = "mismatch";
  else if (!v.cov[0] || !v.cov[1])
    v.verdict = "uncovered";
  else
    v.verdict = varyings ? "pass-position" : "pass";
  char aim[160];
  snprintf(aim, sizeof(aim), "%saim: %s visible %u nan %u behind %u depth-out %u side-out %u", v.detail.empty() ? "" : "; ",
           so ? "stream-out" : "no stream-out", diag.visible, diag.nan, diag.behind, diag.depthOut, diag.sideOut);
  v.detail += aim;
  return v;
}

// ---------------------------------------------------------------------------
// The shader set (S3's capture over the folders, S1's cache with both families)
// ---------------------------------------------------------------------------
struct Set {
  std::unique_ptr<lrpc::Cache> cache;
  std::vector<lrpc::ViewBuffer> fams;
  std::vector<pep::ViewRow> pvRows;  // the b7 list in use
  std::vector<Shader> clones;        // why == kOk, sorted by hash
  uint32_t distinct = 0;
  uint32_t byWhy[lrpc::kRfCount] = {};
  uint32_t byFam[2][2] = {};          // family x (exact, varyings)
  std::string pvRowsText;
  std::vector<std::vector<pep::ViewRow>> extraRows;  // per-view buffers outside the families (see BuildSet)
  std::vector<lrpc::ViewBuffer> extra;
  std::string extraText;
};

bool BuildSet(const std::vector<std::string>& folders, const std::vector<Pair>& pairs, bool observed, Set& S, std::string& err) {
  lrp::Capture cap;
  size_t added = 0;
  for (const std::string& f : folders) added += lrp::FillFromCache(cap, Wide(f));
  if (!added) return err = "no vertex shaders in the folders", false;
  // b7 rows: S3's min list (as S1 uses it), or min + every component that differs in the loaded b7 pairs.
  std::map<uint32_t, uint32_t> rows;
  for (const pep::ViewRow& r : lrp::kPvRowsLrMin) rows[r.row] |= r.comps;
  if (observed)
    for (const Pair& p : pairs) {
      if (p.pvL.empty()) continue;
      for (size_t i = 0; i + 4 <= std::min(p.pvL.size(), p.pvR.size()); i += 4)
        if (memcmp(&p.pvL[i], &p.pvR[i], 4) && i / 16 < lrpc::kPvRows) rows[static_cast<uint32_t>(i / 16)] |= 1u << ((i / 4) % 4);
    }
  for (const auto& kv : rows) {
    pep::ViewRow r;
    r.row = kv.first, r.comps = kv.second;
    S.pvRows.push_back(r);
    char t[24];
    snprintf(t, sizeof(t), "%s%u:%x", S.pvRowsText.empty() ? "" : " ", kv.first, kv.second);
    S.pvRowsText += t;
  }
  pep::PatchOpts po = lrp::PvOpts(false);
  po.rows = S.pvRows.data(), po.nRows = static_cast<uint32_t>(S.pvRows.size());
  S.fams = {lrpc::kTcLr, lrpc::FromOpts(po, lrpc::kPvRows)};
  S.cache.reset(new lrpc::Cache(14, S.fams.data(), 2));
  // Per-view buffers outside the two families (b5, b10 in the R123 captures): the rows whose most-bound LEFT and RIGHT
  // contents differ, over every pair. A clone reading one of them for its position is refused without drawing.
  std::map<uint32_t, std::map<uint32_t, uint32_t>> xr;
  std::map<uint32_t, uint32_t> xsize;
  for (const Pair& p : pairs)
    for (uint32_t k = 0; k < 14; ++k) {
      if (k == 7 || k == 11 || !p.PerView(k) || !p.defL.count(k) || !p.defR.count(k)) continue;
      const auto& l = p.defL.at(k);
      const auto& r = p.defR.at(k);
      xsize[k] = std::max<uint32_t>(xsize[k], static_cast<uint32_t>((std::max(l.size(), r.size()) + 15) / 16));
      for (size_t i = 0; i + 4 <= std::min(l.size(), r.size()); i += 4)
        if (memcmp(&l[i], &r[i], 4)) xr[k][static_cast<uint32_t>(i / 16)] |= 1u << ((i / 4) % 4);
    }
  for (const auto& s : xr) {
    S.extraRows.emplace_back();
    for (const auto& kv : s.second) {
      pep::ViewRow r;
      r.row = kv.first, r.comps = kv.second;
      S.extraRows.back().push_back(r);
    }
    char t[48];
    snprintf(t, sizeof(t), "%sb%u: %zu rows", S.extraText.empty() ? "" : ", ", s.first, s.second.size());
    S.extraText += t;
  }
  {
    size_t i = 0;
    for (const auto& s : xr) {
      lrpc::ViewBuffer vb;
      vb.cb = s.first, vb.rows = S.extraRows[i].data(), vb.nRows = static_cast<uint32_t>(S.extraRows[i].size());
      vb.bufRows = xsize[s.first];
      S.extra.push_back(vb);
      ++i;
    }
  }
  std::vector<lrp::Hash> hashes = cap.Hashes();
  std::sort(hashes.begin(), hashes.end());
  for (const lrp::Hash& h : hashes) {
    Shader s;
    if (!cap.Find(h, &s.blob)) continue;
    const lrpc::Clone* c = S.cache->Prepare(s.blob.data(), s.blob.size());
    if (!c) continue;
    ++S.distinct;
    ++S.byWhy[c->why >= 0 && c->why < lrpc::kRfCount ? c->why : 0];
    if (c->why != lrpc::kOk) continue;
    ++S.byFam[c->family == 1][c->viewVaryings != 0];
    s.clone = c, s.hash = h;
    S.clones.push_back(std::move(s));
  }
  return true;
}

// "VS constant buffers, first LEFT vs first RIGHT draw of the same shader: b0 same 40 differ 0 (shared), ..."
std::string SlotTable(const Pair& p) {
  std::string s = "VS constant buffers, first LEFT vs first RIGHT draw of each shader drawn in both views:";
  for (uint32_t k = 0; k < 14; ++k) {
    if (!p.same[k] && !p.diff[k]) continue;
    char t[64];
    snprintf(t, sizeof(t), " b%u %u/%u%s", k, p.diff[k], p.same[k] + p.diff[k], p.PerView(k) ? " PER-VIEW" : "");
    s += t;
  }
  return s + " (differ / drawn in both)";
}

std::string Key64(const Shader& s) {
  char t[20];
  snprintf(t, sizeof(t), "%016llx", static_cast<unsigned long long>(lrpc::BytecodeKey(s.blob.data(), s.blob.size())));
  return t;
}

// ---------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------
struct Args {
  std::string mode;
  std::vector<std::string> folders, gdd;
  std::string out, only, results, b7rows = "min";
  int limit = 0, from = 0, to = -1, attempts = 2;
  std::vector<std::string> raw;  // for the child
};
bool ParseArgs(int argc, char** argv, Args& a) {
  for (int i = 1; i < argc; ++i) {
    const std::string s = argv[i];
    auto val = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (s == "--selftest" || s == "--list" || s == "--run" || s == "--child" || s == "--disasm") {
      a.mode = s.substr(2);
      continue;
    }
    std::string v;
    if (s == "--folders") v = val(), a.folders = Split(v, ';');
    else if (s == "--gdd") v = val(), a.gdd = Split(v, ';');
    else if (s == "--out") v = val(), a.out = v;
    else if (s == "--only") v = val(), a.only = v;
    else if (s == "--b7rows") v = val(), a.b7rows = v;
    else if (s == "--limit") v = val(), a.limit = atoi(v.c_str());
    else if (s == "--attempts") v = val(), a.attempts = std::max(1, atoi(v.c_str()));
    else if (s == "--from") { a.from = atoi(val().c_str()); continue; }
    else if (s == "--to") { a.to = atoi(val().c_str()); continue; }
    else if (s == "--results") { a.results = val(); continue; }
    else return false;
    a.raw.push_back(s), a.raw.push_back(v);
  }
  return !a.mode.empty();
}

const char* FamName(int f) { return f == 1 ? "b7" : "tc"; }

// --child: shaders [from, to) of the set; one "S <i>" line before and one "R ..." line after each, flushed.
int RunChild(const Args& a, const std::vector<Pair>& pairs, Set& S) {
  Gpu g;
  if (OpenGpu(g) != 0) return 3;
  FILE* f = nullptr;
  if (fopen_s(&f, a.results.c_str(), "ab") != 0 || !f) return 4;
  Opts op;
  op.attempts = a.attempts;
  op.verbose = GetEnvironmentVariableA("QV_LRPX_VERBOSE", nullptr, 0) > 0;
  const int to = a.to < 0 ? static_cast<int>(S.clones.size()) : std::min<int>(a.to, static_cast<int>(S.clones.size()));
  for (int i = a.from; i < to; ++i) {
    const Shader& sh = S.clones[i];
    fprintf(f, "S\t%d\n", i);
    fflush(f);
    const Verdict v = TestShader(g, sh, S.fams[sh.clone->family], pairs, op, S.extra);
    fprintf(f, "R\t%d\t%s\t%s\t%s\t%s\t%s\t%llu\t%llu\t%llu\t%llu\t%llu\t%d\t%d\t%d\t%s\n", i, lrp::HashHex(sh.hash).c_str(), Key64(sh).c_str(),
            FamName(sh.clone->family), sh.clone->viewVaryings || v.extraVary ? "varyings" : "exact", v.verdict.c_str(),
            static_cast<unsigned long long>(v.cov[0]), static_cast<unsigned long long>(v.cov[1]), static_cast<unsigned long long>(v.diff[0]),
            static_cast<unsigned long long>(v.diff[1]), static_cast<unsigned long long>(v.vdiff1), v.eyesDiffer ? 1 : 0, v.pairs,
            v.realCbs ? 1 : 0, v.detail.c_str());
    fflush(f);
    if (op.verbose) printf("%s %s %s\n", lrp::HashHex(sh.hash).c_str(), v.verdict.c_str(), v.detail.c_str());
  }
  fclose(f);
  return 0;
}

int RunParent(int argc, char** argv, const Args& a, const std::vector<Pair>& pairs, Set& S) {
  CreateDirectoryA(a.out.c_str(), nullptr);
  const std::string results = a.out + "\\results.raw";
  DeleteFileA(results.c_str());
  int total = static_cast<int>(S.clones.size());
  if (a.limit > 0) total = std::min(total, a.limit);
  int from = 0;
  if (!a.only.empty()) {
    from = -1;
    for (int i = 0; i < static_cast<int>(S.clones.size()); ++i)
      if (lrp::HashHex(S.clones[i].hash) == a.only) from = i, total = i + 1;
    if (from < 0) {
      printf("--only %s: not among the clones\n", a.only.c_str());
      return 4;
    }
  }
  char exe[MAX_PATH];
  GetModuleFileNameA(nullptr, exe, MAX_PATH);
  std::map<int, std::vector<std::string>> rows;
  std::set<int> crashed;
  const ULONGLONG t0 = GetTickCount64();
  while (from < total) {
    std::string cmd = std::string("\"") + exe + "\" --child";
    for (const std::string& r : a.raw) cmd += " \"" + r + "\"";
    cmd += " --from " + std::to_string(from) + " --to " + std::to_string(total) + " --results \"" + results + "\"";
    STARTUPINFOA si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    std::vector<char> cl(cmd.begin(), cmd.end());
    cl.push_back(0);
    if (!CreateProcessA(nullptr, cl.data(), nullptr, nullptr, TRUE, BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi)) {
      printf("could not start the child\n");
      return 4;
    }
    // Watchdog: no new result line for 120 s = stuck.
    size_t lastSize = 0;
    ULONGLONG lastChange = GetTickCount64();
    for (;;) {
      if (WaitForSingleObject(pi.hProcess, 2000) == WAIT_OBJECT_0) break;
      WIN32_FILE_ATTRIBUTE_DATA fa;
      const size_t sz = GetFileAttributesExA(results.c_str(), GetFileExInfoStandard, &fa) ? fa.nFileSizeLow : 0;
      if (sz != lastSize) lastSize = sz, lastChange = GetTickCount64();
      if (GetTickCount64() - lastChange > 120000) {
        TerminateProcess(pi.hProcess, 98);
        WaitForSingleObject(pi.hProcess, 10000);
        break;
      }
    }
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (code == 3) {
      printf("SKIP no NVIDIA device / NvAPI / single-pass stereo in the child\n");
      return 3;
    }
    std::string text;
    ReadText(results, text);
    int lastStarted = -1;
    for (const std::string& line : Split(text, '\n')) {
      const std::vector<std::string> f = Split(line, '\t');
      if (f.size() >= 2 && f[0] == "S") lastStarted = atoi(f[1].c_str());
      if (f.size() >= 16 && f[0] == "R") rows[atoi(f[1].c_str())] = f;
    }
    int next = from;
    while (next < total && rows.count(next)) ++next;
    if (next >= total) break;
    // The child died on `next` (or on lastStarted): mark it crashed, go on after it.
    const int bad = lastStarted >= next ? lastStarted : next;
    printf("child exit 0x%08lx at shader %d (%s): marked crash, restarting after it\n", code, bad,
           lrp::HashHex(S.clones[bad].hash).c_str());
    fflush(stdout);
    crashed.insert(bad);
    const Shader& sh = S.clones[bad];
    rows[bad] = {"R", std::to_string(bad), lrp::HashHex(sh.hash), Key64(sh), FamName(sh.clone->family),
                 sh.clone->viewVaryings ? "varyings" : "exact", "crash", "0", "0", "0", "0", "0", "0", "0", "0",
                 "child exit " + std::to_string(code)};
    from = bad + 1;
    while (from < total && rows.count(from)) ++from;
  }
  // Outputs.
  const std::string csv = a.out + "\\lrp_exact.csv", ref = a.out + "\\lrp_refused.txt", vary = a.out + "\\lrp_varyings.txt",
                    sum = a.out + "\\SUMMARY.txt";
  FILE *fc = nullptr, *fr = nullptr, *fv = nullptr, *fs = nullptr;
  if (fopen_s(&fc, csv.c_str(), "wb") || fopen_s(&fr, ref.c_str(), "wb") || fopen_s(&fv, vary.c_str(), "wb") || fopen_s(&fs, sum.c_str(), "wb"))
    return 4;
  SYSTEMTIME st;
  GetLocalTime(&st);
  char when[64];
  snprintf(when, sizeof(when), "%04u-%02u-%02u %02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
  Gpu probe;
  const std::string gpu = OpenGpu(probe) == 0 ? probe.desc : "?";
  fprintf(fc, "hash,key64,family,class,verdict,cov0,cov1,diff0,diff1,vdiff1,eyes_differ,pairs,real_cbs,detail\n");
  const char* hdr =
      "# lrp S4 (test/pep_exact_lr.cpp) %s, %s\n"
      "# format: <hash: DXBC checksum bytes 4-19, 32 hex> <key64: lrpc::BytecodeKey, 16 hex> <verdict> <family tc|b7>\n";
  fprintf(fr, hdr, when, gpu.c_str());
  fprintf(fr, "# shaders whose L/R clone must stay stock (lrpc::Cache::Block(key64)); every verdict but pass / pass-position\n");
  fprintf(fv, hdr, when, gpu.c_str());
  fprintf(fv, "# class varyings (a view-dependent value reaches the pixel shader: S7): compared on position + depth on slice 1\n");
  std::map<std::string, std::map<std::string, int>> count;  // "fam/class" -> verdict -> n
  for (const auto& kv : rows) {
    const std::vector<std::string>& f = kv.second;
    std::string detail = f.size() > 15 ? f[15] : "";
    while (!detail.empty() && (detail.back() == '\r' || detail.back() == '\n')) detail.pop_back();
    for (char& ch : detail)
      if (ch == ',' || ch == '"') ch = ';';
    fprintf(fc, "%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,\"%s\"\n", f[2].c_str(), f[3].c_str(), f[4].c_str(), f[5].c_str(), f[6].c_str(),
            f[7].c_str(), f[8].c_str(), f[9].c_str(), f[10].c_str(), f[11].c_str(), f[12].c_str(), f[13].c_str(), f[14].c_str(), detail.c_str());
    ++count[f[4] + "/" + f[5]][f[6]];
    const bool ok = f[6] == "pass" || f[6] == "pass-position";
    if (!ok) fprintf(fr, "%s %s %s %s\n", f[2].c_str(), f[3].c_str(), f[6].c_str(), f[4].c_str());
    if (f[5] == "varyings") fprintf(fv, "%s %s %s %s\n", f[2].c_str(), f[3].c_str(), f[6].c_str(), f[4].c_str());
  }
  fprintf(fs, "lrp S4 exactness on the GPU (test/pep_exact_lr.cpp), %s\nGPU: %s\n", when, gpu.c_str());
  fprintf(fs, "shader folders:\n");
  for (const std::string& f : a.folders) fprintf(fs, "  %s\n", f.c_str());
  fprintf(fs, "pairs (R123 census, DCS's own L/R per-view buffers of one frame):\n");
  for (const Pair& p : pairs) fprintf(fs, "  %s\n    %s\n", p.label.c_str(), SlotTable(p).c_str());
  fprintf(fs, "b7 row list (%s): %s\n", a.b7rows.c_str(), S.pvRowsText.c_str());
  fprintf(fs, "per-view buffers outside the families (a clone whose position reads one: per-view-b<slot>): %s\n", S.extraText.c_str());
  fprintf(fs, "distinct vertex shaders %u; S1 cache verdicts:", S.distinct);
  for (int w = 0; w < lrpc::kRfCount; ++w)
    if (S.byWhy[w]) fprintf(fs, " %s=%u", lrpc::WhyName(w), S.byWhy[w]);
  fprintf(fs, "\nclones: tc exact %u, tc varyings %u, b7 exact %u, b7 varyings %u; tested %zu, crashed %zu, %.1f min\n", S.byFam[0][0],
          S.byFam[0][1], S.byFam[1][0], S.byFam[1][1], rows.size(), crashed.size(), (GetTickCount64() - t0) / 60000.0);
  fprintf(fs, "verdicts per family / class:\n");
  for (const auto& kv : count) {
    fprintf(fs, "  %-14s", kv.first.c_str());
    for (const auto& w : kv.second) fprintf(fs, " %s=%d", w.first.c_str(), w.second);
    fprintf(fs, "\n");
  }
  fclose(fc), fclose(fr), fclose(fv), fclose(fs);
  std::string s;
  ReadText(sum, s);
  printf("%s", s.c_str());
  (void)argc, (void)argv;
  return 0;
}

int List(const std::vector<Pair>& pairs, Set& S) {
  uint32_t loops = 0, withRes = 0, real = 0, bad = 0, structured = 0, textures = 0;
  std::map<std::string, int> bads;
  for (const Shader& sh : S.clones) {
    Decls d;
    const bool ok = ReadDecls(sh.blob.data(), sh.blob.size(), d);
    if (!ok) ++bad, ++bads[d.bad];
    loops += d.loop;
    withRes += !d.res.empty();
    for (const Res& r : d.res) structured += r.kind == 2, textures += r.kind == 0 && r.dim != 1;
    bool inCap = false;
    for (const Pair& p : pairs) inCap = inCap || p.cbs.count(sh.hash);
    real += inCap;
  }
  printf("distinct %u, clones %zu (tc exact %u varyings %u, b7 exact %u varyings %u); dynamic loop %u, with resources %u "
         "(structured %u, textures %u), DCS's own cbs in a capture %u, harness-unsupported %u\n",
         S.distinct, S.clones.size(), S.byFam[0][0], S.byFam[0][1], S.byFam[1][0], S.byFam[1][1], loops, withRes, structured, textures, real, bad);
  for (const auto& kv : bads) printf("  unsupported: %s %d\n", kv.first.c_str(), kv.second);
  printf("b7 rows: %s\n", S.pvRowsText.c_str());
  printf("per-view buffers outside the families: %s\n", S.extraText.c_str());
  for (const Pair& p : pairs) {
    printf("pair: %s, VerifyPair tc %d", p.label.c_str(), lrpc::VerifyPair(p.tcL.data(), p.tcR.data()));
    if (!p.pvL.empty()) {
      std::vector<uint8_t> l(lrpc::kPvRows * 16, 0), r(lrpc::kPvRows * 16, 0);
      memcpy(l.data(), p.pvL.data(), std::min(l.size(), p.pvL.size()));
      memcpy(r.data(), p.pvR.data(), std::min(r.size(), p.pvR.size()));
      printf(", b7 (%zu bytes) VerifyPair with the list in use %d", p.pvL.size(), lrpc::VerifyPair(l.data(), r.data(), S.fams[1]));
    }
    printf("\n  %s\n", SlotTable(p).c_str());
  }
  return 0;
}

// ---------------------------------------------------------------------------
// Self-test: DCS-shaped shaders through the same path (exact ones pass, a wrong b13 is caught, a varying is flagged)
// ---------------------------------------------------------------------------
const char kSelfHlsl[] = R"(
cbuffer cPerFrame : register(b6) { float4 gFrame[4]; };
cbuffer cPerView : register(b7) { float4 pv[151]; };
cbuffer TerrainContext : register(b11) { float4 tc[136]; };
struct VSIn { float3 pos : POSITION; float2 uv : TEXCOORD0; uint iid : SV_InstanceID; };
struct VSOut { float4 pos : SV_Position; float3 wpos : TEXCOORD0; float2 uv : TEXCOORD1; nointerpolation uint id : TEXCOORD2; };
VSOut vs_tc(VSIn i) {           // terrain family: view-projection rows 20-23, a clamped surfaceLod row, instancing
  VSOut o;
  int l = max(min((int)gFrame[3].z, 3), 0);
  float3 p = i.pos + tc[45 + l].xyz * 0.01 * (float)i.iid;
  float4 w = float4(p, 1);
  o.pos = float4(dot(w, tc[20]), dot(w, tc[21]), dot(w, tc[22]), dot(w, tc[23]));
  o.wpos = p * gFrame[0].w;
  o.uv = i.uv;
  o.id = i.iid;
  return o;
}
VSOut vs_tc_vary(VSIn i) {      // terrain family, the camera vector to the pixel shader (class varyings)
  VSOut o = vs_tc(i);
  o.wpos = tc[0].xyz * tc[0].w + tc[1].xyz * tc[1].w - i.pos;
  return o;
}
VSOut vs_pv(VSIn i) {           // model family: gViewProj rows 24-27 of cPerView
  VSOut o;
  float4 w = float4(i.pos, 1);
  o.pos = mul(w, float4x4(pv[24], pv[25], pv[26], pv[27]));
  o.wpos = i.pos * 2;
  o.uv = i.uv;
  o.id = i.iid;
  return o;
}
)";

int SelfTest(const std::vector<Pair>& pairs) {
  Gpu g;
  const int og = OpenGpu(g);
  if (og) {
    printf("SKIP no NVIDIA device / NvAPI / single-pass stereo\n");
    return 3;
  }
  printf("GPU: %s\n", g.desc.c_str());
  int fails = 0;
  auto check = [&](bool ok, const std::string& what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    fails += ok ? 0 : 1;
  };
  std::vector<uint8_t> blob[3];
  const char* entries[3] = {"vs_tc", "vs_tc_vary", "vs_pv"};
  for (int k = 0; k < 3; ++k) {
    ID3DBlob *code = nullptr, *err = nullptr;
    if (SUCCEEDED(D3DCompile(kSelfHlsl, sizeof(kSelfHlsl) - 1, "lrpx", nullptr, nullptr, entries[k], "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                             &code, &err)) && code) {
      const uint8_t* p = static_cast<const uint8_t*>(code->GetBufferPointer());
      blob[k].assign(p, p + code->GetBufferSize());
    } else if (err) {
      printf("%s\n", static_cast<const char*>(err->GetBufferPointer()));
    }
    if (code) code->Release();
    if (err) err->Release();
  }
  check(!blob[0].empty() && !blob[1].empty() && !blob[2].empty(), "fxc compiled the three DCS-shaped shaders");
  if (fails) return fails;
  pep::PatchOpts po = lrp::PvOpts(false);
  const lrpc::ViewBuffer fams[2] = {lrpc::kTcLr, lrpc::FromOpts(po, lrpc::kPvRows)};
  lrpc::Cache cache(10, fams, 2);
  Shader sh[3];
  for (int k = 0; k < 3; ++k) {
    sh[k].blob = blob[k], sh[k].hash = HashOf(blob[k].data());
    sh[k].clone = cache.Prepare(blob[k].data(), blob[k].size());
  }
  check(sh[0].clone && sh[0].clone->why == lrpc::kOk && sh[0].clone->family == 0 && !sh[0].clone->viewVaryings, "vs_tc: cloned, terrain family, exact class");
  check(sh[1].clone && sh[1].clone->why == lrpc::kOk && sh[1].clone->viewVaryings, "vs_tc_vary: cloned with a view-dependent varying");
  check(sh[2].clone && sh[2].clone->why == lrpc::kOk && sh[2].clone->family == 1, "vs_pv: cloned, model family (b7)");
  if (fails) return fails;
  // The PS builder against a signature with packing: an output register shared by two elements.
  {
    std::vector<SigEl> os;
    check(ReadSignature(blob[0].data(), blob[0].size(), true, os) && os.size() == 4, "output signature read (4 elements)");
  }
  Opts op;
  op.verbose = GetEnvironmentVariableA("QV_LRPX_VERBOSE", nullptr, 0) > 0;
  for (const Pair& p : pairs) printf("pair: %s\n", p.label.c_str());
  const Verdict v0 = TestShader(g, sh[0], fams[0], pairs, op);
  check(v0.verdict == "pass" && v0.eyesDiffer, "vs_tc: merged = stock LEFT + stock RIGHT byte for byte (" + v0.verdict + ", covered " +
        std::to_string(v0.cov[0]) + "/" + std::to_string(v0.cov[1]) + ", eyes differ " + (v0.eyesDiffer ? "yes" : "no") + ") " + v0.detail);
  const Verdict v2 = TestShader(g, sh[2], fams[1], pairs, op);
  check(v2.verdict == "pass" && v2.eyesDiffer, "vs_pv: merged = stock LEFT + stock RIGHT with DCS's b7 pair (" + v2.verdict + ", covered " +
        std::to_string(v2.cov[0]) + "/" + std::to_string(v2.cov[1]) + ") " + v2.detail);
  const Verdict v1 = TestShader(g, sh[1], fams[0], pairs, op);
  check(v1.verdict == "pass-position" && v1.vdiff1 > 0, "vs_tc_vary: slice 0 exact, slice 1 position exact, its varyings differ (" + v1.verdict +
        ", varyings differ on " + std::to_string(v1.vdiff1) + " px) " + v1.detail);
  Opts bad = op;
  bad.corruptB13 = true;
  const Verdict n0 = TestShader(g, sh[0], fams[0], pairs, bad);
  check(n0.verdict == "mismatch" && n0.diff[0] == 0 && n0.diff[1] > 0, "negative control: b13 from the LEFT copy -> mismatch on slice 1 only (" +
        n0.verdict + ", " + std::to_string(n0.diff[1]) + " px)");
  const Verdict n2 = TestShader(g, sh[2], fams[1], pairs, bad);
  check(n2.verdict == "mismatch" && n2.diff[1] > 0, "negative control, model family: mismatch (" + n2.verdict + ")");
  printf("lrp S4 exact self-test: %d failure(s)\n", fails);
  return fails;
}

}  // namespace lrpx

int main(int argc, char** argv) {
  using namespace lrpx;
  Args a;
  if (!ParseArgs(argc, argv, a)) {
    printf("usage: pep_exact_lr --selftest|--list|--run|--disasm --gdd <dir>[;<dir>] [--folders <d;d>] [--out <dir>] [--b7rows min|observed] "
           "[--limit n] [--only <hash>] [--attempts n]\n");
    return 2;
  }
  std::vector<Pair> pairs;
  for (const std::string& d : a.gdd) {
    if (d.empty()) continue;
    Pair p;
    std::string err;
    if (!LoadGdd(d, p, err)) {
      printf("gdd: %s\n", err.c_str());
      return 4;
    }
    pairs.push_back(std::move(p));
  }
  if (pairs.empty()) {
    printf("no --gdd capture\n");
    return 4;
  }
  if (a.mode == "selftest") return SelfTest(pairs);
  if (a.folders.empty() || (a.mode == "run" && a.out.empty())) {
    printf("--folders (and --out for --run) needed\n");
    return 2;
  }
  Set S;
  std::string err;
  if (!BuildSet(a.folders, pairs, a.b7rows == "observed", S, err)) {
    printf("%s\n", err.c_str());
    return 4;
  }
  if (a.mode == "list") return List(pairs, S);
  if (a.mode == "disasm") {  // --disasm --only <hash>: the stock shader and its clone as fxc prints them (local analysis only)
    for (const Shader& sh : S.clones) {
      if (lrp::HashHex(sh.hash) != a.only) continue;
      for (int k = 0; k < 2; ++k) {
        const std::vector<uint8_t>& bl = k ? sh.clone->blob : sh.blob;
        ID3DBlob* t = nullptr;
        if (SUCCEEDED(D3DDisassemble(bl.data(), bl.size(), 0, nullptr, &t)) && t) {
          printf("%s\n", static_cast<const char*>(t->GetBufferPointer()));
          t->Release();
        }
      }
      return 0;
    }
    return 4;
  }
  if (a.mode == "child") return RunChild(a, pairs, S);
  return RunParent(argc, argv, a, pairs, S);
}
