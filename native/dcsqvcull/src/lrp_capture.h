// Left + right periphery in one pass (lever "lrp", artifacts/audit-2026-12-09/lr-periphery/PLAN.md), stream S3:
// the vertex-shader bytecode DCS creates, by hash, and the census of DCS's shader cache with the L/R row list.
//
// The hash is the DXBC container checksum (bytes 4-19), the same 16 bytes early_shaders.h's creation record keeps per
// shader object (eshd::CreatedHash) and the gap / instanced censuses print as `vs_id` / `vs_hash` (32 hex digits, byte
// order). One key everywhere: the census row, the draw-count tables, the clone cache of S1 and the refusal list of S4.
//
//  - Capture: hash -> bytecode for every vertex shader DCS creates. Fed from the creation record's observer
//    (eshd::g_createObs) through InstallObserver(); the observer before it keeps being called. Shaders created before
//    the record was installed (the instancer shaders the censuses list as "early") are not seen by the hook:
//    FillFromCache() adds the ones the shader cache (a read-only copy of metashaders2, or the folder itself: reads only)
//    holds. Find() copies a bytecode out under the lock; nothing is ever handed out by pointer.
//  - Census rows: one row per distinct vertex shader of a cache folder, with pep::PatchVsDualPosition's verdict for a
//    row list (kTcViewRowsLr for this lever): cloned exactly, cloned with a view-dependent varying (needs S7's pixel
//    shader side), or refused with its reason (kPwFlow = a per-view branch, the LOD case). WriteCensusCsv() writes the
//    table tools/lrp-census.ps1 joins with per-hash draw counts.
//
// Nothing here touches DCS's draw path: no device object, no NvAPI call. The observer copies bytes under a mutex
// (creation runs on DCS's loader threads, never per draw). Header-only, C++17. Needs per_eye_pass.h (pep) first.
// LRP_CAPTURE_NO_RUNTIME leaves out InstallObserver (no early_shaders.h): the census tool and the tests build without
// the payload. LRP_CENSUS_MAIN adds the census command line program (tools/lrp-census.ps1 compiles it that way).
#pragma once

#ifdef LRP_CENSUS_MAIN
#define LRP_CAPTURE_NO_RUNTIME
#define DCSQV_PEP_NO_RUNTIME
#include <windows.h>

#include <d3dcompiler.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "per_eye_pass.h"
#pragma comment(lib, "d3dcompiler.lib")
#endif

namespace lrp {

using Hash = std::array<uint8_t, 16>;
struct HashHasher {
  size_t operator()(const Hash& h) const {
    uint64_t a;
    memcpy(&a, h.data(), 8);
    return static_cast<size_t>(a);
  }
};
inline std::string HashHex(const Hash& h) {
  char t[33];
  for (int k = 0; k < 16; ++k) snprintf(t + 2 * k, 3, "%02x", h[k]);
  return std::string(t, 32);
}
inline bool HashFromHex(const char* s, Hash* h) {
  if (!s) return false;
  for (int k = 0; k < 16; ++k) {
    unsigned v = 0;
    for (int j = 0; j < 2; ++j) {
      const char c = s[2 * k + j];
      const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
      if (d < 0) return false;
      v = v * 16 + static_cast<unsigned>(d);
    }
    (*h)[k] = static_cast<uint8_t>(v);
  }
  return s[32] == 0;
}
// The program type of a DXBC container: 1 vertex, 0 pixel, ... ; -1 when it has no SHDR / SHEX or is not a container.
inline int ProgramType(const uint8_t* b, size_t n) {
  std::vector<pep::Chunk> ch;
  if (!pep::ParseContainer(b, n, ch)) return -1;
  for (const pep::Chunk& c : ch)
    if ((c.fourcc == pep::FourCc('S', 'H', 'D', 'R') || c.fourcc == pep::FourCc('S', 'H', 'E', 'X')) && c.size >= 8)
      return static_cast<int>(pep::Rd32(b + c.off) >> 16);
  return -1;
}
// Every DXBC container in a buffer (DCS's cache files hold them back to back with their own headers): fn(blob, size).
template <class F>
inline void ForEachContainer(const uint8_t* f, size_t n, F&& fn) {
  for (size_t i = 0; i + 32 <= n;) {
    const void* hit = memchr(f + i, 'D', n - i - 3);
    if (!hit) break;
    i = static_cast<size_t>(static_cast<const uint8_t*>(hit) - f);
    const uint32_t size = pep::ContainerSize(f + i, n - i);
    if (!size) {
      ++i;
      continue;
    }
    fn(f + i, size);
    i += size;
  }
}

// ---------------------------------------------------------------------------
// Capture: hash -> bytecode of every vertex shader DCS creates
// ---------------------------------------------------------------------------
class Capture {
 public:
  static constexpr size_t kMaxBytes = 96u << 20;  // DCS creates ~1-2 thousand VS of 2-40 KB: tens of MB at most
  // One created shader's bytecode. Keeps vertex shaders whose checksum is right; anything else is ignored.
  // Returns true when the bytecode was new and kept.
  bool Note(const void* code, size_t n) {
    if (!code || n < 32 || n > (8u << 20)) return false;
    const uint8_t* b = static_cast<const uint8_t*>(code);
    if (pep::ContainerSize(b, n) != n || ProgramType(b, n) != 1) return false;
    Hash h;
    memcpy(h.data(), b + 4, 16);
    {
      std::lock_guard<std::mutex> lock(m_mu);
      if (m_map.count(h)) {
        ++m_repeats;
        return false;
      }
    }
    if (!pep::ChecksumOk(b, n)) {  // outside the lock: an MD5 of a few KB
      m_badSum.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    std::lock_guard<std::mutex> lock(m_mu);
    if (m_map.count(h)) return false;
    if (m_bytes + n > kMaxBytes) {
      ++m_full;
      return false;
    }
    m_map.emplace(h, std::vector<uint8_t>(b, b + n));
    m_bytes += n;
    return true;
  }
  bool Find(const Hash& h, std::vector<uint8_t>* out) const {
    std::lock_guard<std::mutex> lock(m_mu);
    auto it = m_map.find(h);
    if (it == m_map.end()) return false;
    if (out) *out = it->second;
    return true;
  }
  bool Has(const Hash& h) const { return Find(h, nullptr); }
  size_t Count() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return m_map.size();
  }
  size_t Bytes() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return m_bytes;
  }
  uint64_t Repeats() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return m_repeats;
  }
  uint64_t Full() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return m_full;
  }
  uint64_t BadSum() const { return m_badSum.load(std::memory_order_relaxed); }
  std::vector<Hash> Hashes() const {
    std::lock_guard<std::mutex> lock(m_mu);
    std::vector<Hash> v;
    v.reserve(m_map.size());
    for (const auto& kv : m_map) v.push_back(kv.first);
    return v;
  }
  void Clear() {
    std::lock_guard<std::mutex> lock(m_mu);
    m_map.clear();
    m_bytes = 0, m_repeats = 0, m_full = 0;
  }
  // Adds the vertex shaders of a buffer of back-to-back containers (a cache file's bytes). `want`: only these hashes
  // (nullptr: all). Returns how many were added.
  size_t NoteAll(const uint8_t* f, size_t n, const std::unordered_set<Hash, HashHasher>* want = nullptr) {
    size_t added = 0;
    ForEachContainer(f, n, [&](const uint8_t* b, uint32_t size) {
      if (want) {
        Hash h;
        memcpy(h.data(), b + 4, 16);
        if (!want->count(h)) return;
      }
      added += Note(b, size) ? 1 : 0;
    });
    return added;
  }

 private:
  mutable std::mutex m_mu;
  std::unordered_map<Hash, std::vector<uint8_t>, HashHasher> m_map;
  size_t m_bytes = 0;
  uint64_t m_repeats = 0, m_full = 0;
  std::atomic<uint64_t> m_badSum{0};
};

// The cache files of a folder (*.meta2, *.dxbc), read-only.
template <class F>
inline bool ForEachCacheFile(const std::wstring& dir, F&& fn, uint32_t* unreadable = nullptr) {
  bool any = false;
  for (const wchar_t* pat : {L"\\*.meta2", L"\\*.dxbc"}) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + pat).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) continue;
    do {
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
      any = true;
      std::vector<uint8_t> bytes;
      if (!pep::ReadFileBytes(dir + L"\\" + fd.cFileName, bytes, 256ull << 20)) {
        if (unreadable) ++*unreadable;
        continue;
      }
      fn(fd.cFileName, bytes);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  return any;
}
// Adds the shader cache's vertex shaders that the capture has not seen (the "early" ones). `want` as in NoteAll.
inline size_t FillFromCache(Capture& cap, const std::wstring& dir, const std::unordered_set<Hash, HashHasher>* want = nullptr) {
  size_t added = 0;
  ForEachCacheFile(dir, [&](const wchar_t*, const std::vector<uint8_t>& bytes) { added += cap.NoteAll(bytes.data(), bytes.size(), want); });
  return added;
}

// ---------------------------------------------------------------------------
// Census rows: one per distinct vertex shader, with the patcher's verdict
// ---------------------------------------------------------------------------
enum RowClass : int {
  kRcExact = 0,     // cloned, the clone alone is exact (position only differs per view)
  kRcVaryings,      // cloned, but a view-dependent value goes to the pixel shader: exact only with S7's PS side
  kRcRefused,       // not cloned (why): one draw per eye, the stock path
  kRcNoViewRows,    // the position reads no per-view row: nothing to clone (would not pair as it is)
  kRcNoTc,          // does not declare the per-view buffer (cb11): not a TerrainContext shader
  kRcCount
};
inline const char* RowClassName(int c) {
  static const char* const n[kRcCount] = {"exact", "varyings", "refused", "no-view-rows", "no-tc"};
  return c >= 0 && c < kRcCount ? n[c] : "?";
}
struct VsRow {
  Hash hash{};
  uint32_t size = 0;
  int cls = kRcNoTc;
  int why = pep::kPwContainer;  // the patcher's reason (pep::PatchWhy), kPwOk when cloned
  uint32_t badOp = 0;
  uint32_t viewVaryings = 0;    // output registers (bits) that carry a view-dependent value
  uint32_t ins = 0, twinned = 0, boundedRows = 0;
  std::string source;           // the cache file's first effect path (basename), "" when unknown
  // Model shaders (def_material & co.) read the camera from cPerView (b7), not from the TerrainContext: with the
  // TerrainContext rows they are kRcNoTc. Their verdict with b7 as the per-view buffer, for the two row lists below
  // (pv[0] = kPvRowsLrMin, pv[1] = kPvRowsLrMax); kRcNoTc when the shader does not declare b7 either.
  int pvCls[2] = {kRcNoTc, kRcNoTc}, pvWhy[2] = {pep::kPwNoViewRows, pep::kPwNoViewRows};
  // The outputs that carry a view-dependent value (class varyings; for a model shader: with the b7 min rows).
  std::string varyingNames;
};
// cPerView (b7, model shaders; layout from the model effects' reflection, artifacts gpu-review/src-model). Which rows
// differ between the L and R periphery is not captured yet (S7's live b7 capture decides). Two bounds:
//  - Min: what must differ between two eyes: gView / gViewInv (rows 8-15), gProj / gProjInv (16-23), gViewProj /
//    gViewProjInv (24-31), gPrevFrameViewProj (36-39), gClipCockpit (92-95), gCameraPos (98), gLightTilesMatrix
//    (109-112, screen-space tiles).
//  - Max: every row of the buffer (0-159) per view: any branch or computed index on b7 refuses.
constexpr pep::ViewRow kPvRowsLrMin[] = {
    {8, 0xf},  {9, 0xf},  {10, 0xf}, {11, 0xf}, {12, 0xf}, {13, 0xf}, {14, 0xf}, {15, 0xf}, {16, 0xf}, {17, 0xf},
    {18, 0xf}, {19, 0xf}, {20, 0xf}, {21, 0xf}, {22, 0xf}, {23, 0xf}, {24, 0xf}, {25, 0xf}, {26, 0xf}, {27, 0xf},
    {28, 0xf}, {29, 0xf}, {30, 0xf}, {31, 0xf}, {36, 0xf}, {37, 0xf}, {38, 0xf}, {39, 0xf}, {92, 0xf}, {93, 0xf},
    {94, 0xf}, {95, 0xf}, {98, 0x7}, {109, 0xf}, {110, 0xf}, {111, 0xf}, {112, 0xf}};
constexpr uint32_t kPvRowsMax = 160;
struct PvRowsAll {
  pep::ViewRow r[kPvRowsMax];
  constexpr PvRowsAll() : r() {
    for (uint32_t i = 0; i < kPvRowsMax; ++i) r[i].row = i, r[i].comps = 0xf;
  }
};
inline constexpr PvRowsAll kPvRowsLrMax{};
inline pep::PatchOpts PvOpts(bool max) {
  pep::PatchOpts o;
  o.cb = 7;
  if (max)
    o.rows = kPvRowsLrMax.r, o.nRows = kPvRowsMax;
  else
    o.rows = kPvRowsLrMin, o.nRows = sizeof(kPvRowsLrMin) / sizeof(kPvRowsLrMin[0]);
  return o;
}
// The output signature names of the registers in `mask` ("TEXCOORD3 NORMAL0"), for the varyings S7 has to rebuild.
inline std::string OutputNames(const uint8_t* b, uint32_t size, uint32_t mask) {
  std::vector<pep::Chunk> ch;
  std::string s;
  if (!mask || !pep::ParseContainer(b, size, ch)) return s;
  for (const pep::Chunk& c : ch) {
    if (c.fourcc != pep::FourCc('O', 'S', 'G', 'N') && c.fourcc != pep::FourCc('O', 'S', 'G', '1')) continue;
    const bool v1 = c.fourcc == pep::FourCc('O', 'S', 'G', '1');
    const uint8_t* d = b + c.off;
    const uint32_t stride = v1 ? 32 : 24, nameAt = v1 ? 4 : 0;
    if (c.size < 8) return s;
    const uint32_t n = pep::Rd32(d);
    if (n > 64 || 8ull + static_cast<uint64_t>(stride) * n > c.size) return s;
    for (uint32_t i = 0; i < n; ++i) {
      const uint8_t* e = d + 8 + stride * i;
      const uint32_t name = pep::Rd32(e + nameAt), idx = pep::Rd32(e + nameAt + 4), reg = pep::Rd32(e + nameAt + 16);
      if (reg >= 32 || !(mask >> reg & 1) || name >= c.size) continue;
      std::string nm;
      for (uint32_t k = name; k < c.size && d[k] >= 0x20 && d[k] < 0x7f && nm.size() < 40; ++k) nm += static_cast<char>(d[k]);
      if (!s.empty()) s += ' ';
      s += nm + std::to_string(idx);
    }
    return s;
  }
  return s;
}
inline int ClassOf(const pep::PatchResult& p) {
  if (p.why == pep::kPwOk) return p.viewVaryings ? kRcVaryings : kRcExact;
  return p.why == pep::kPwNoViewRows ? kRcNoViewRows : kRcRefused;
}
inline VsRow ClassifyVs(const uint8_t* b, uint32_t size, const pep::PatchOpts& o) {
  VsRow r;
  memcpy(r.hash.data(), b + 4, 16);
  r.size = size;
  std::vector<pep::Chunk> chunks;
  if (!pep::ParseContainer(b, size, chunks)) {
    r.cls = kRcRefused, r.why = pep::kPwContainer;
    return r;
  }
  bool vs = false;
  if (!pep::DeclaresCb(b, chunks, o.cb, &vs)) {
    r.cls = kRcNoTc, r.why = pep::kPwNoViewRows;
    if (o.cb == 11)
      for (int m = 0; m < 2; ++m) {
        const pep::PatchOpts po = PvOpts(m == 1);
        if (!pep::DeclaresCb(b, chunks, po.cb, &vs)) continue;
        const pep::PatchResult p = pep::PatchVsDualPosition(b, size, po);
        r.pvCls[m] = ClassOf(p), r.pvWhy[m] = p.why;
        if (m == 0) r.varyingNames = OutputNames(b, size, p.viewVaryings);
      }
    return r;
  }
  const pep::PatchResult p = pep::PatchVsDualPosition(b, size, o);
  r.why = p.why, r.badOp = p.badOp, r.viewVaryings = p.viewVaryings;
  r.ins = p.ins, r.twinned = p.twinned, r.boundedRows = p.boundedRows;
  r.cls = ClassOf(p);
  r.varyingNames = OutputNames(b, size, p.viewVaryings);
  return r;
}
// The first "metashaders/....fx" path of a cache file's header, as its basename ("varyhouse5.1.flir.fx").
inline std::string CacheSource(const uint8_t* f, size_t n) {
  const size_t lim = n < 4096 ? n : 4096;
  static const char kTag[] = "metashaders/";
  for (size_t i = 0; i + sizeof(kTag) < lim; ++i) {
    if (memcmp(f + i, kTag, sizeof(kTag) - 1) != 0) continue;
    size_t e = i;
    while (e < lim && f[e] >= 0x20 && f[e] < 0x7f && f[e] != '|') ++e;
    std::string p(reinterpret_cast<const char*>(f + i), e - i);
    const size_t s = p.find_last_of('/');
    return s == std::string::npos ? p : p.substr(s + 1);
  }
  return std::string();
}
struct CensusStats {
  uint32_t files = 0, unreadable = 0, blobs = 0, badSum = 0, duplicates = 0, vs = 0, ps = 0, other = 0;
};
// Every distinct vertex shader of a cache folder, classified with `o`, added to `rows` (a hash already in `seen` is
// a duplicate: several folders fill one table). False: no cache files there.
inline bool CensusRows(const std::wstring& dir, const pep::PatchOpts& o, std::vector<VsRow>& rows, CensusStats& st,
                       std::unordered_set<Hash, HashHasher>& seen, const std::string& origin = std::string()) {
  return ForEachCacheFile(
      dir,
      [&](const wchar_t*, const std::vector<uint8_t>& bytes) {
        ++st.files;
        std::string src = CacheSource(bytes.data(), bytes.size());
        if (src.empty()) src = origin;
        ForEachContainer(bytes.data(), bytes.size(), [&](const uint8_t* b, uint32_t size) {
          ++st.blobs;
          if (!pep::ChecksumOk(b, size)) {
            ++st.badSum;
            return;
          }
          Hash h;
          memcpy(h.data(), b + 4, 16);
          if (!seen.insert(h).second) {
            ++st.duplicates;
            return;
          }
          const int pt = ProgramType(b, size);
          if (pt != 1) {
            pt == 0 ? ++st.ps : ++st.other;
            return;
          }
          ++st.vs;
          VsRow r = ClassifyVs(b, size, o);
          r.source = src;
          rows.push_back(std::move(r));
        });
      },
      &st.unreadable);
}
inline bool CensusRows(const std::wstring& dir, const pep::PatchOpts& o, std::vector<VsRow>& rows, CensusStats& st) {
  std::unordered_set<Hash, HashHasher> seen;
  return CensusRows(dir, o, rows, st, seen);
}
inline pep::PatchOpts LrOpts() {
  pep::PatchOpts o;
  o.rows = pep::kTcViewRowsLr, o.nRows = sizeof(pep::kTcViewRowsLr) / sizeof(pep::kTcViewRowsLr[0]);
  return o;
}
// hash,class,why,why_name,bad_op,view_varyings,ins,twinned,bounded_rows,size,source,pv_min_class,pv_min_why,
// pv_max_class,pv_max_why,varying_names
inline bool WriteCensusCsv(const std::wstring& path, const std::vector<VsRow>& rows) {
  FILE* f = nullptr;
  if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
  fprintf(f,
          "hash,class,why,why_name,bad_op,view_varyings,ins,twinned,bounded_rows,size,source,pv_min_class,pv_min_why,"
          "pv_max_class,pv_max_why,varying_names\n");
  for (const VsRow& r : rows)
    fprintf(f, "%s,%s,%d,\"%s\",%u,0x%x,%u,%u,%u,%u,\"%s\",%s,\"%s\",%s,\"%s\",\"%s\"\n", HashHex(r.hash).c_str(),
            RowClassName(r.cls), r.why, pep::PatchWhyName(r.why), r.badOp, r.viewVaryings, r.ins, r.twinned,
            r.boundedRows, r.size, r.source.c_str(), RowClassName(r.pvCls[0]), pep::PatchWhyName(r.pvWhy[0]),
            RowClassName(r.pvCls[1]), pep::PatchWhyName(r.pvWhy[1]), r.varyingNames.c_str());
  return fclose(f) == 0;
}

// ---------------------------------------------------------------------------
// The live observer (payload only)
// ---------------------------------------------------------------------------
#ifndef LRP_CAPTURE_NO_RUNTIME
inline Capture g_capture;
inline std::atomic<void (*)(const void*, SIZE_T)> g_prevObs{nullptr};
inline void ObsNote(const void* code, SIZE_T n) {
  if (auto f = g_prevObs.load(std::memory_order_relaxed)) f(code, n);
  g_capture.Note(code, n);
}
// Puts the capture on early_shaders.h's creation record (installs the record when needed). The observer that was
// there (shcat_capture.h's, when [Diag] ShaderCatalog is on) keeps being called first. Note: shcat's Stop stores
// nullptr into eshd::g_createObs; the wiring (S9) calls InstallObserver again after it. True when the capture is fed.
inline bool InstallObserver() {
  if (!eshd::InstallCreateRecord()) return false;
  auto cur = eshd::g_createObs.load();
  if (cur == &ObsNote) return true;
  g_prevObs.store(cur);
  eshd::g_createObs.store(&ObsNote);
  return true;
}
inline void UninstallObserver() {
  auto expected = &ObsNote;
  if (eshd::g_createObs.compare_exchange_strong(expected, g_prevObs.load())) g_prevObs.store(nullptr);
}
#endif

}  // namespace lrp

#ifdef LRP_CENSUS_MAIN
// lrp_census --selftest: the capture and the classification on shaders compiled here (fxc via d3dcompiler, as DCS's
// cache holds them). Prints one line per check; exit code = failures.
namespace lrptest {
inline std::vector<uint8_t> Compile(const char* src, const char* entry, const char* target) {
  ID3DBlob* code = nullptr;
  ID3DBlob* err = nullptr;
  std::vector<uint8_t> out;
  if (SUCCEEDED(D3DCompile(src, strlen(src), nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                           &code, &err)) &&
      code) {
    const uint8_t* p = static_cast<const uint8_t*>(code->GetBufferPointer());
    out.assign(p, p + code->GetBufferSize());
  } else if (err) {
    fprintf(stderr, "%s\n", static_cast<const char*>(err->GetBufferPointer()));
  }
  if (code) code->Release();
  if (err) err->Release();
  return out;
}
// TerrainContext at b11: rows 0-2 the camera (per view for L/R), 20-23 the view-projection (per view).
const char kVsExact[] = R"(
cbuffer TerrainContext : register(b11) { float4 tc[136]; };
float4 main(float3 p : POSITION) : SV_Position { return tc[20] * p.x + tc[21] * p.y + tc[22] * p.z + tc[23]; })";
const char kVsVarying[] = R"(
cbuffer TerrainContext : register(b11) { float4 tc[136]; };
struct O { float4 pos : SV_Position; float3 toCam : TEXCOORD3; };
O main(float3 p : POSITION) { O o; o.pos = tc[20] * p.x + tc[21] * p.y + tc[22] * p.z + tc[23]; o.toCam = tc[0].xyz - p; return o; })";
const char kVsLod[] = R"(
cbuffer TerrainContext : register(b11) { float4 tc[136]; };
float4 main(float3 p : POSITION, float4 alt : TEXCOORD0) : SV_Position {
  float4 q = float4(p, 1);
  [branch] if (distance(tc[0].xyz, p) > 1000.0) q.xyz = alt.xyz;
  return tc[20] * q.x + tc[21] * q.y + tc[22] * q.z + tc[23]; })";
// A model shader: camera in cPerView (b7), gViewProj at rows 24-27, no TerrainContext.
const char kVsModel[] = R"(
cbuffer cPerView : register(b7) { float4 pv[160]; };
float4 main(float3 p : POSITION) : SV_Position { return pv[24] * p.x + pv[25] * p.y + pv[26] * p.z + pv[27]; })";
const char kPs[] = R"(float4 main(float4 p : SV_Position) : SV_Target { return p; })";

inline int Run() {
  int fails = 0;
  auto check = [&](bool ok, const char* what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    fails += ok ? 0 : 1;
  };
  const std::vector<uint8_t> exact = Compile(kVsExact, "main", "vs_5_0"), vary = Compile(kVsVarying, "main", "vs_5_0"),
                             lod = Compile(kVsLod, "main", "vs_5_0"), model = Compile(kVsModel, "main", "vs_5_0"),
                             ps = Compile(kPs, "main", "ps_5_0");
  check(!exact.empty() && !vary.empty() && !lod.empty() && !model.empty() && !ps.empty(), "fxc compiled the five shaders");
  if (fails) return fails;
  const pep::PatchOpts lr = lrp::LrOpts();
  const lrp::VsRow re = lrp::ClassifyVs(exact.data(), static_cast<uint32_t>(exact.size()), lr);
  check(re.cls == lrp::kRcExact && re.why == pep::kPwOk && re.varyingNames.empty(), "view-projection only: exact");
  const lrp::VsRow rv = lrp::ClassifyVs(vary.data(), static_cast<uint32_t>(vary.size()), lr);
  check(rv.cls == lrp::kRcVaryings && rv.varyingNames == "TEXCOORD3", "camera vector to the pixel shader: varyings TEXCOORD3");
  const lrp::VsRow rl = lrp::ClassifyVs(lod.data(), static_cast<uint32_t>(lod.size()), lr);
  check(rl.cls == lrp::kRcRefused && rl.why == pep::kPwFlow, "branch on the camera distance: refused, per-view branch (LOD case)");
  pep::PatchOpts focus;  // the focus/periphery rows have no camera row: the same branch is fine there
  const lrp::VsRow rlf = lrp::ClassifyVs(lod.data(), static_cast<uint32_t>(lod.size()), focus);
  check(rlf.cls != lrp::kRcRefused, "the same branch with the focus/periphery rows: not refused");
  const lrp::VsRow rm = lrp::ClassifyVs(model.data(), static_cast<uint32_t>(model.size()), lr);
  check(rm.cls == lrp::kRcNoTc && rm.pvCls[0] == lrp::kRcExact && rm.pvCls[1] == lrp::kRcExact,
        "model shader: no TerrainContext, exact with the b7 rows (min and max)");
  check(lrp::ProgramType(ps.data(), ps.size()) == 0 && lrp::ProgramType(exact.data(), exact.size()) == 1, "program types");
  // Capture
  lrp::Capture cap;
  check(cap.Note(exact.data(), exact.size()), "capture keeps a new vertex shader");
  check(!cap.Note(exact.data(), exact.size()) && cap.Repeats() == 1, "a repeat is counted, not stored twice");
  check(!cap.Note(ps.data(), ps.size()), "a pixel shader is ignored");
  std::vector<uint8_t> bad = vary;
  bad[bad.size() - 1] ^= 0x5a;
  check(!cap.Note(bad.data(), bad.size()) && cap.BadSum() == 1, "a wrong checksum is refused");
  check(!cap.Note(exact.data(), exact.size() - 4), "a short buffer (size != container) is refused");
  lrp::Hash h;
  memcpy(h.data(), exact.data() + 4, 16);
  std::vector<uint8_t> got;
  check(cap.Find(h, &got) && got == exact && cap.Count() == 1 && cap.Bytes() == exact.size(), "Find returns the bytes");
  lrp::Hash h2{};
  check(lrp::HashFromHex(lrp::HashHex(h).c_str(), &h2) && h2 == h && lrp::HashHex(h).size() == 32, "hex round trip");
  // A cache-like buffer: header junk, VS, PS, VS again, the varying VS, trailing junk.
  std::vector<uint8_t> file = {'h', 'D', 'X', 0, 'D', 'X', 'B', 'C', 1, 2, 3};
  for (const auto* v : {&exact, &ps, &exact, &vary, &lod, &model}) file.insert(file.end(), v->begin(), v->end());
  file.insert(file.end(), {'D', 'X', 'B', 'C', 0, 0});
  int n = 0;
  lrp::ForEachContainer(file.data(), file.size(), [&](const uint8_t*, uint32_t) { ++n; });
  check(n == 6, "every container of a cache-like buffer is found (6)");
  lrp::Capture cap2;
  std::unordered_set<lrp::Hash, lrp::HashHasher> want = {h};
  check(cap2.NoteAll(file.data(), file.size(), &want) == 1 && cap2.Count() == 1, "NoteAll with a wanted set keeps only it");
  check(cap2.NoteAll(file.data(), file.size()) == 3 && cap2.Count() == 4, "NoteAll keeps every new vertex shader (4)");
  check(lrp::CacheSource(reinterpret_cast<const uint8_t*>("..metashaders/terrain/5.1/a/b.fx|x"), 34) == "b.fx",
        "the cache file's effect name");
  return fails;
}
}  // namespace lrptest

// lrp_census <out.csv> [--focus] <folder> [<folder> ...]: the per-shader table of every distinct vertex shader in the
// folders (*.meta2 cache files, *.dxbc dumps; a hash in two folders counts once, the first folder names it) with the
// L/R rows (--focus: the focus/periphery rows of PER_EYE_PASS_DESIGN instead), and a summary on stdout. Reads only.
int wmain(int argc, wchar_t** argv) {
  if (argc == 2 && wcscmp(argv[1], L"--selftest") == 0) {
    const int f = lrptest::Run();
    printf("lrp census self-test: %d failure(s)\n", f);
    return f;
  }
  if (argc < 3) {
    fprintf(stderr, "usage: lrp_census <out.csv> [--focus] <folder> [<folder> ...]\n");
    return 2;
  }
  int a = 2;
  const bool focus = wcscmp(argv[a], L"--focus") == 0;
  if (focus) ++a;
  const pep::PatchOpts o = focus ? pep::PatchOpts() : lrp::LrOpts();
  std::vector<lrp::VsRow> rows;
  std::unordered_set<lrp::Hash, lrp::HashHasher> seen;
  lrp::CensusStats st;
  bool any = false;
  for (; a < argc; ++a) {
    std::wstring leaf = argv[a];  // "dump:<parent>/<folder>" names a *.dxbc dump's shaders
    while (!leaf.empty() && (leaf.back() == L'\\' || leaf.back() == L'/')) leaf.pop_back();
    size_t cut = leaf.find_last_of(L"\\/");
    if (cut != std::wstring::npos && cut > 0) cut = leaf.find_last_of(L"\\/", cut - 1);
    leaf = cut == std::wstring::npos ? leaf : leaf.substr(cut + 1);
    char origin[160];
    snprintf(origin, sizeof(origin), "dump:%ls", leaf.c_str());
    for (char* c = origin; *c; ++c)
      if (*c == '\\' || *c == '"') *c = '/';
    const size_t before = rows.size();
    const bool got = lrp::CensusRows(argv[a], o, rows, st, seen, origin);
    printf("folder %ls: %s, %zu new vertex shaders\n", argv[a], got ? "read" : "no cache files", rows.size() - before);
    any = any || got;
  }
  if (!any) {
    fprintf(stderr, "no *.meta2 / *.dxbc files in those folders\n");
    return 3;
  }
  std::sort(rows.begin(), rows.end(), [](const lrp::VsRow& x, const lrp::VsRow& y) { return x.hash < y.hash; });
  if (!lrp::WriteCensusCsv(argv[1], rows)) {
    fprintf(stderr, "cannot write the table\n");
    return 4;
  }
  uint32_t cls[lrp::kRcCount] = {}, why[pep::kPwCount] = {}, pv[2][lrp::kRcCount] = {};
  for (const lrp::VsRow& r : rows) {
    ++cls[r.cls];
    if (r.cls == lrp::kRcRefused) ++why[r.why];
    if (r.cls == lrp::kRcNoTc) ++pv[0][r.pvCls[0]], ++pv[1][r.pvCls[1]];
  }
  printf("rows=%s files=%u unreadable=%u blobs=%u badsum=%u duplicates=%u vs=%u ps=%u other=%u\n", focus ? "focus" : "lr",
         st.files, st.unreadable, st.blobs, st.badSum, st.duplicates, st.vs, st.ps, st.other);
  for (int c = 0; c < lrp::kRcCount; ++c) printf("class %s %u\n", lrp::RowClassName(c), cls[c]);
  for (int w = 0; w < pep::kPwCount; ++w)
    if (why[w]) printf("refused %s %u\n", pep::PatchWhyName(w), why[w]);
  for (int m = 0; m < 2; ++m)
    for (int c = 0; c < lrp::kRcCount; ++c)
      if (pv[m][c]) printf("no-tc with b7 rows %s: %s %u\n", m ? "max" : "min", lrp::RowClassName(c), pv[m][c]);
  return 0;
}
#endif
