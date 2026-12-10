// Left + right periphery in one pass (lever "lrp", artifacts\audit-2026-12-09\lr-periphery\PLAN.md), stream S7: the
// pixel-shader side of a paired draw.
//
// Single-pass stereo (SPS) gives each view its own clip position (SV_Position / NV_XYZW_RIGHT) and shares every other
// vertex output between the two views. A paired draw runs ONE pixel shader for both views with the LEFT periphery's
// constant buffers bound. Two things the stock pixel shader then gets wrong for the right view, and what is here:
//
//  (a) A vertex output that carries a per-view value (S3: 42-81 % of G-buffer draws; TEXCOORD6/7 = the current and the
//      previous clip position of the model shaders' motion vectors, COLOR0/1 + TEXCOORD0/10 of the TerrainContext
//      family). PatchVsLr is the L/R vertex clone of S1 (pep::PatchVsDualPosition) that ALSO writes the right view's
//      copy of each such output into a spare output register ("LRP_RIGHT", semantic index = 4 * register + first
//      component): every instruction that writes the output is repeated on the twins, exactly as the position's twin.
//      Layout: the stock outputs, then the copies (maxOut + 1 ..), then NV_XYZW_RIGHT, then NV_VIEWPORT_MASK. With no
//      such output it is byte for byte S1's clone. PrepareBlobLr = lrpc::PrepareBlob with this patcher (same families,
//      same canonical b13 via lrpc::RemapCanonical, same return type): the VS cache (S1) must call it instead of
//      lrpc::PrepareBlob for the PS side to be exact (see "For S9" below).
//      LinkOf reads a VS clone's register layout back from its output signature (S1's clones too): where the right
//      copies sit and NV_XYZW_RIGHT's register.
//  (b) PatchPsLr: the pixel-shader clone for one VS link. It reads its view as SV_RenderTargetArrayIndex (probe P1:
//      present in a stereo draw although no stage writes it), declared at NV_XYZW_RIGHT's register (P1's proven
//      layout, never a register a plain output of the VS uses), and
//        - for every input register that has a right copy: one movc at the start picks the copy for view 1, and every
//          read of the input reads that temp instead;
//        - every immediate read of a per-view row of a per-view buffer (cPerView b7, TerrainContext b11: PsLayout)
//          reads the canonical PS b13 instead: row 2 * (base + row) + view (one buffer for every clone of a frame,
//          BuildPsB13 from the left and right copies). Computed rows of those buffers: proven shared (the patcher's
//          imin / imax rule, or the whole range from the base row to the declared size holds no per-view row), else
//          refused.
//      Nothing else changes: for view v the clone runs the stock instructions on view v's values, so its output equals
//      the stock shader's with view v's buffers and vertex outputs (WARP and the GPU in test/lrp_ps_test.h).
//      A pixel shader that needs nothing is used as it is (kPwNoViewRows: Bind returns the stock object).
//
// Refusals (= both eyes drawn stock, never a dropped draw): a buffer whose L/R rows are not known (b10 until the live
// row capture lists it: kRfUnknownCb), a selected input read through an index range, a pull-model evaluation or as a
// system value (kRfInputUse), a register clash with the link (kRfLink), the PS declares b13 (kRfSlot), and the
// patcher's own (computed row, instruction, tokens).
//
// Row lists until the live capture (gen-lrprow.ps1 / readout_lrprow.py, [Suite] PerEyeC5 "pep C5 lr rows:" lines):
// cPerView b7 = S3's lower bound lrp::kPvRowsLrMin PLUS gPrevFrameTransform (rows 32-35), which cockpit_ipd.h moves per
// eye (kOffPrevXf) and S3's list lacks; TerrainContext b11 = pep::kTcViewRowsLr; b10 unknown (refused).
//
// For S9 (the wiring): VS cache = lrpc::Cache whose Prepare calls lrps::PrepareBlobLr (one function pointer in S1's
// Cache, not there yet); per paired draw: Link l = links.Get(clone) (LinkTable, from the clone's blob, once per clone);
// ps = psCache.Bind(stockPs, l, &why): nullptr = draw stock (both eyes), else bind ps (== stockPs when it needs no
// clone) and the PS b13 (PsB13Buffer, built per frame from both eyes' b7 / b11) at PS slot kSlot, restore DCS's PS b13
// for every stock draw. A PS clone is drawn only inside the stereo block with its VS clone (outside it the copies are
// not written).
//
// Threads: Patch* / Prepare / Register / Pump / Snapshot any thread; Bind / LinkTable::Get render thread.
// Needs per_eye_pass.h (pep) and lrp_clone.h (lrpc) before it. Header-only, C++17; no Log, no module globals.
#pragma once

#include <d3d11.h>
#include <stdint.h>
#include <string.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace lrps {

constexpr uint32_t kSlot = 13;                 // the PS stage's injected buffer (the same number as S1's VS slot)
constexpr const char* kCopyName = "LRP_RIGHT";  // the right view's copy of a vertex output
constexpr uint32_t kNone = 0xffffffffu;
constexpr int kMaxBufs = 4;

// cPerView (b7) rows that differ between the left and right periphery, until the live capture: S3's lower bound
// (lrp::kPvRowsLrMin: gView / gViewInv 8-15, gProj / gProjInv 16-23, gViewProj / gViewProjInv 24-31,
// gPrevFrameViewProj 36-39, gClipCockpit 92-95, gCameraPos 98.xyz, gLightTilesMatrix 109-112) plus
// gPrevFrameTransform 32-35 (= gViewProjInv * gPrevFrameViewProj: per eye by construction; cockpit_ipd.h moves it).
constexpr pep::ViewRow kPvRowsLrPs[] = {
    {8, 0xf},  {9, 0xf},  {10, 0xf}, {11, 0xf}, {12, 0xf}, {13, 0xf}, {14, 0xf}, {15, 0xf}, {16, 0xf}, {17, 0xf},
    {18, 0xf}, {19, 0xf}, {20, 0xf}, {21, 0xf}, {22, 0xf}, {23, 0xf}, {24, 0xf}, {25, 0xf}, {26, 0xf}, {27, 0xf},
    {28, 0xf}, {29, 0xf}, {30, 0xf}, {31, 0xf}, {32, 0xf}, {33, 0xf}, {34, 0xf}, {35, 0xf}, {36, 0xf}, {37, 0xf},
    {38, 0xf}, {39, 0xf}, {92, 0xf}, {93, 0xf}, {94, 0xf}, {95, 0xf}, {98, 0x7}, {109, 0xf}, {110, 0xf}, {111, 0xf},
    {112, 0xf}};
constexpr uint32_t kNumPvRowsLrPs = sizeof(kPvRowsLrPs) / sizeof(kPvRowsLrPs[0]);
constexpr uint32_t kPvBufRows = 160;           // cPerView as the model effects declare it (S1: lrpc::kPvRows)
// Every row of a buffer per view (the upper bound; also how an unknown buffer is classed by the census).
struct AllRows {
  pep::ViewRow r[4096];
  constexpr AllRows() : r() {
    for (uint32_t i = 0; i < 4096; ++i) r[i].row = i, r[i].comps = 0xf;
  }
};
inline constexpr AllRows kAllRows{};

// Reasons: 0 .. lrpc::kRfCount - 1 as S1 (pep's patcher reasons, then lrpc's), then this file's.
enum Why : int {
  kOk = pep::kPwOk,
  kRfUnknownCb = lrpc::kRfCount,  // the PS declares a buffer that may hold per-view rows the lists do not know (b10)
  kRfInputUse,                    // an input to select is read through an index range, an evaluation, as a system value
  kRfLink,                        // the PS declares a register the link needs (RTAI at NV_XYZW_RIGHT's, a copy's)
  kRfNoLink,                      // the VS clone's layout could not be read
  kRfPsPending,                   // the PS clone's object is queued for Pump
  kRfPsCreate,                    // CreatePixelShader refused the clone
  kRfPsBlocked,                   // on the PS refusal list (a GPU byte mismatch)
  kRfPsNotRegistered,             // a bound PS object whose bytecode was never registered
  kRfPsTableFull,
  kRfCount
};
inline const char* WhyName(int w) {
  if (w >= 0 && w < lrpc::kRfCount) return lrpc::WhyName(w);
  static const char* const n[kRfCount - lrpc::kRfCount] = {"unknown per-view buffer", "input use", "link register clash",
                                                           "no link", "ps pending", "ps create", "ps blocked",
                                                           "ps not registered", "ps table full"};
  return w >= lrpc::kRfCount && w < kRfCount ? n[w - lrpc::kRfCount] : "?";
}

// ---------------------------------------------------------------------------
// Signature chunks (ISGN / OSGN, 24-byte elements)
// ---------------------------------------------------------------------------
struct SigEl {
  std::string name;
  uint32_t index = 0, sysval = 0, type = 0, reg = 0;
  uint8_t mask = 0, rw = 0;
};
inline bool ReadSig(const uint8_t* d, uint32_t size, std::vector<SigEl>& out) {
  out.clear();
  if (size < 8) return false;
  const uint32_t n = pep::Rd32(d);
  if (n > 64 || 8 + 24ull * n > size) return false;
  for (uint32_t i = 0; i < n; ++i) {
    const uint8_t* e = d + 8 + 24 * i;
    const uint32_t name = pep::Rd32(e);
    if (name >= size || !memchr(d + name, 0, size - name)) return false;
    SigEl s;
    s.name = reinterpret_cast<const char*>(d + name);
    s.index = pep::Rd32(e + 4), s.sysval = pep::Rd32(e + 8), s.type = pep::Rd32(e + 12), s.reg = pep::Rd32(e + 16);
    s.mask = e[20], s.rw = e[21];
    out.push_back(s);
  }
  return true;
}
inline std::vector<uint8_t> WriteSig(const std::vector<SigEl>& els) {
  const uint32_t table = 8 + 24 * static_cast<uint32_t>(els.size());
  std::vector<uint8_t> out(table, 0);
  pep::Wr32(out.data(), static_cast<uint32_t>(els.size()));
  pep::Wr32(out.data() + 4, 8);
  for (size_t i = 0; i < els.size(); ++i) {
    // Names shared by equal strings, in first-use order (as fxc writes them).
    uint32_t at = 0;
    for (size_t j = 0; j < i && !at; ++j)
      if (els[j].name == els[i].name) at = pep::Rd32(out.data() + 8 + 24 * j);
    if (!at) {
      at = static_cast<uint32_t>(out.size());
      out.insert(out.end(), els[i].name.begin(), els[i].name.end());
      out.push_back(0);
    }
    uint8_t* e = out.data() + 8 + 24 * i;
    pep::Wr32(e, at), pep::Wr32(e + 4, els[i].index), pep::Wr32(e + 8, els[i].sysval), pep::Wr32(e + 12, els[i].type);
    pep::Wr32(e + 16, els[i].reg);
    e[20] = els[i].mask, e[21] = els[i].rw, e[22] = 0, e[23] = 0;
  }
  while (out.size() % 4) out.push_back(0xab);
  return out;
}
inline uint32_t FirstComp(uint8_t mask) {
  for (uint32_t k = 0; k < 4; ++k)
    if (mask >> k & 1) return k;
  return 0;
}

// ---------------------------------------------------------------------------
// The link: where a VS clone puts its second position and its right copies
// ---------------------------------------------------------------------------
struct Link {
  bool ok = false;
  uint32_t pos2Reg = kNone, maskReg = kNone;
  uint32_t copyMask = 0;  // stock output registers that have a right copy
  uint8_t copyOf[32];     // copy register of each (0xff: none)
  Link() { memset(copyOf, 0xff, sizeof(copyOf)); }
  uint64_t Key() const {
    uint64_t h = 0xcbf29ce484222325ull ^ pos2Reg;
    for (int k = 0; k < 32; ++k) h = (h ^ copyOf[k]) * 0x100000001b3ull;
    return h ? h : 1;
  }
};
// From a VS clone's output signature (S1's clone or PatchVsLr's): NV_XYZW_RIGHT, NV_VIEWPORT_MASK, LRP_RIGHT elements.
inline Link LinkOf(const uint8_t* blob, size_t size) {
  Link l;
  std::vector<pep::Chunk> ch;
  if (!pep::ParseContainer(blob, size, ch)) return l;
  for (const pep::Chunk& c : ch) {
    if (c.fourcc != pep::FourCc('O', 'S', 'G', 'N')) continue;
    std::vector<SigEl> els;
    if (!ReadSig(blob + c.off, c.size, els)) return l;
    for (const SigEl& e : els) {
      if (e.name == "NV_XYZW_RIGHT") l.pos2Reg = e.reg;
      if (e.name == "NV_VIEWPORT_MASK") l.maskReg = e.reg;
    }
    for (const SigEl& e : els) {
      if (e.name != kCopyName) continue;
      const uint32_t k = e.index / 4;
      if (k >= 32 || e.reg >= 32 || (l.copyOf[k] != 0xff && l.copyOf[k] != e.reg)) return l;
      l.copyOf[k] = static_cast<uint8_t>(e.reg), l.copyMask |= 1u << k;
    }
    l.ok = l.pos2Reg < 32 && l.maskReg < 32;
    return l;
  }
  return l;
}
inline Link LinkOf(const std::vector<uint8_t>& b) { return LinkOf(b.data(), b.size()); }

// ---------------------------------------------------------------------------
// (a) The vertex clone with the right copies
// ---------------------------------------------------------------------------
struct VsResult {
  int why = pep::kPwContainer;
  uint32_t badOp = 0;
  std::vector<uint8_t> blob;
  uint32_t viewVaryings = 0;          // stock output registers with a per-view value (each has a copy when why == kOk)
  uint32_t posReg = 0, pos2Reg = 0, maskReg = 0, slot = 0;
  std::vector<uint32_t> rows;         // injected rows, as pep::PatchResult::rows (row i = the buffer's row rows[i])
  uint32_t copyOf[32];                // copy register per stock output register (kNone: none)
  uint32_t ins = 0, twinned = 0, twinTemps = 0, boundedRows = 0;
  VsResult() {
    for (uint32_t& c : copyOf) c = kNone;
  }
};

namespace detail {
struct Twin2 {
  const pep::Scan* s = nullptr;
  std::vector<uint32_t> twinOf;
  std::vector<uint32_t> rowIndex;
  const uint32_t* copyOf = nullptr;
  uint32_t scratch = 0, slot = 0, pos2Reg = 0;
  uint32_t InjectedRow(uint32_t row) {
    for (size_t i = 0; i + 1 < rowIndex.size(); i += 2)
      if (rowIndex[i] == row) return rowIndex[i + 1];
    rowIndex.push_back(row);
    rowIndex.push_back(static_cast<uint32_t>(rowIndex.size() / 2));
    return rowIndex.back();
  }
};
// pep::TwinOperand, with outputs that have a right copy written to the copy.
inline bool TwinOperand2(Twin2& w, uint32_t* t, const pep::Opnd& o, bool isDest) {
  for (uint32_t d = 0; d < o.dim; ++d)
    if (o.sub[d]) {
      pep::Opnd sub;
      if (!pep::DecodeOperand(t + o.sub[d], 64, sub) || !TwinOperand2(w, t + o.sub[d], sub, false)) return false;
    }
  if (o.type == pep::kOtTemp && o.dim == 1 && o.rep[0] == 0) {
    const uint32_t r = t[o.imm[0]];
    if (r < w.twinOf.size() && w.twinOf[r])
      t[o.imm[0]] = w.twinOf[r];
    else if (isDest)
      t[o.imm[0]] = w.scratch;
    return true;
  }
  if (isDest) {
    if (o.type == pep::kOtNull) return true;
    if (o.type != pep::kOtOutput || o.dim != 1 || o.rep[0] != 0) return false;
    const uint32_t reg = t[o.imm[0]];
    if (reg == w.s->posReg) {
      t[o.imm[0]] = w.pos2Reg;
    } else if (reg < 32 && w.copyOf[reg] != kNone) {
      t[o.imm[0]] = w.copyOf[reg];
    } else {
      t[0] &= ~(0xffu << 12);
      t[o.imm[0]] = w.scratch;
    }
    return true;
  }
  if (o.type == pep::kOtConstantBuffer && o.dim == 2 && o.rep[0] == 0 && o.rep[1] == 0 && t[o.imm[0]] == w.s->o->cb &&
      (w.s->RowComps(t[o.imm[1]]) & pep::SrcComps(o)) != 0) {
    t[o.imm[1]] = w.InjectedRow(t[o.imm[1]]);
    t[o.imm[0]] = w.slot;
  }
  return true;
}
}  // namespace detail

// The clone (see the file's head). why == kPwOk: blob holds it; any doubt: a reason and no blob.
inline VsResult PatchVsLr(const uint8_t* blob, size_t size, const pep::PatchOpts& opts) {
  VsResult r;
  std::vector<pep::Chunk> chunks;
  if (!pep::ParseContainer(blob, size, chunks)) return r;
  int shex = -1, osgn = -1;
  for (size_t i = 0; i < chunks.size(); ++i) {
    if (chunks[i].fourcc == pep::FourCc('S', 'H', 'D', 'R') || chunks[i].fourcc == pep::FourCc('S', 'H', 'E', 'X')) shex = static_cast<int>(i);
    if (chunks[i].fourcc == pep::FourCc('O', 'S', 'G', 'N')) osgn = static_cast<int>(i);
  }
  if (shex < 0) return r.why = pep::kPwNotVs, r;
  pep::Code c;
  r.why = pep::ReadCode(blob + chunks[shex].off, chunks[shex].size, c);
  if (r.why != pep::kPwOk) return r;
  if (osgn < 0) return r.why = pep::kPwSignature, r;
  const pep::Sig sig = pep::ReadOsgn(blob + chunks[osgn].off, chunks[osgn].size, opts);
  if (!sig.ok) return r.why = pep::kPwSignature, r;
  std::vector<SigEl> outs;
  if (!ReadSig(blob + chunks[osgn].off, chunks[osgn].size, outs)) return r.why = pep::kPwSignature, r;
  for (const SigEl& e : outs)
    if (e.name == kCopyName) return r.why = pep::kPwSignature, r;  // a clone of a clone

  pep::Scan s;
  s.o = &opts, s.posReg = sig.posReg;
  s.tainted.assign(c.temps, 0);
  s.state.assign(c.temps, 0);
  pep::Analyze(c, s);
  r.ins = static_cast<uint32_t>(c.ins.size() - c.firstCode);
  r.boundedRows = s.boundedRows;
  if (s.fail != pep::kPwOk) return r.why = s.fail, r.badOp = s.badOp, r;
  r.posReg = sig.posReg;
  if (!(s.outTaint >> sig.posReg & 1)) return r.why = pep::kPwNoViewRows, r;
  r.viewVaryings = s.outTaint & ~(1u << sig.posReg);
  // A per-view system value other than the position (clip / cull distances): single-pass stereo shares it.
  for (const SigEl& e : outs)
    if (e.reg < 32 && (r.viewVaryings >> e.reg & 1) && e.sysval != 0) return r.why = pep::kPwDest, r;

  // The stock declarations of every output register (a packed register has one per element: the copy repeats each).
  uint8_t declMask[32] = {};
  std::vector<size_t> outDcl;  // indexes into c.ins of plain dcl_output of registers with a per-view value
  for (size_t k = 0; k < c.firstCode; ++k) {
    const pep::Ins& i = c.ins[k];
    if (i.op != pep::kOpDclOutput && i.op != pep::kOpDclOutputSgv && i.op != pep::kOpDclOutputSiv) continue;
    pep::Opnd o;
    const uint32_t* t = c.tok.data() + i.pos;
    if (!pep::DecodeOperand(t + i.first, i.len - i.first, o)) return r.why = pep::kPwTokens, r;
    if (o.type != pep::kOtOutput || o.dim != 1 || o.rep[0] != 0) continue;
    const uint32_t reg = t[i.first + o.imm[0]];
    if (reg >= 32) continue;
    declMask[reg] |= static_cast<uint8_t>(o.ncomp == 2 && o.selMode == 0 ? (o.sel & 0xf) : 0xf);
    if (r.viewVaryings >> reg & 1) {
      if (i.op != pep::kOpDclOutput) return r.why = pep::kPwDest, r;  // a system value shares the register
      outDcl.push_back(k);
    }
  }
  const uint32_t maxOut = c.maxOut > sig.maxReg ? c.maxOut : sig.maxReg;
  uint32_t next = maxOut + 1, nCopies = 0;
  for (uint32_t k = 0; k < 32; ++k)
    if (r.viewVaryings >> k & 1) {
      if (!declMask[k]) return r.why = pep::kPwDest, r;  // written but never declared: not fxc's layout
      r.copyOf[k] = next++, ++nCopies;
    }
  if (next + 1 > 31) return r.why = pep::kPwNoSlot, r;
  r.pos2Reg = next, r.maskReg = next + 1;

  detail::Twin2 w;
  w.s = &s, w.copyOf = r.copyOf, w.pos2Reg = r.pos2Reg;
  w.slot = opts.preferSlot;
  if (w.slot > 13 || (c.cbSlots >> w.slot & 1)) {
    for (w.slot = 13; w.slot < 14 && (c.cbSlots >> w.slot & 1); --w.slot) {
    }
    if (w.slot > 13) return r.why = pep::kPwNoSlot, r;
  }
  r.slot = w.slot;
  w.twinOf.assign(c.temps, 0);
  uint32_t tnext = c.temps;
  for (uint32_t i = 0; i < c.temps; ++i)
    if (s.tainted[i]) w.twinOf[i] = tnext++;
  r.twinTemps = tnext - c.temps;
  w.scratch = tnext++;
  if (tnext > 4096) return r.why = pep::kPwNoSlot, r;

  std::vector<std::vector<uint32_t>> twins(c.ins.size());
  for (size_t k = c.firstCode; k < c.ins.size(); ++k) {
    const pep::Ins& i = c.ins[k];
    const uint32_t* t = c.tok.data() + i.pos;
    const int dests = pep::DestCount(i.op);
    bool twin = false;
    pep::Opnd o;
    int idx = 0;
    for (uint32_t p = i.first; p < i.len && idx < dests; p += o.len, ++idx) {
      pep::DecodeOperand(t + p, i.len - p, o);
      if (o.dim != 1 || o.rep[0] != 0) continue;
      const uint32_t reg = t[p + o.imm[0]];
      twin |= (o.type == pep::kOtTemp && reg < s.tainted.size() && s.tainted[reg]) ||
              (o.type == pep::kOtOutput && (reg == sig.posReg || (reg < 32 && r.copyOf[reg] != kNone)));
    }
    if (!twin) continue;
    std::vector<uint32_t>& tw = twins[k];
    tw.assign(t, t + i.len);
    idx = 0;
    for (uint32_t p = i.first; p < i.len; p += o.len, ++idx) {
      if (!pep::DecodeOperand(tw.data() + p, i.len - p, o) || !detail::TwinOperand2(w, tw.data() + p, o, idx < dests))
        return r.why = pep::kPwDest, r;
    }
    ++r.twinned;
  }
  const uint32_t nRows = static_cast<uint32_t>(w.rowIndex.size() / 2);
  r.rows.resize(nRows);
  for (uint32_t i = 0; i < nRows; ++i) r.rows[w.rowIndex[2 * i + 1]] = w.rowIndex[2 * i];

  std::vector<uint32_t> out;
  out.reserve(c.tok.size() * 2 + 32 + 3 * nCopies);
  out.push_back(c.tok[0]);
  out.push_back(0);
  for (size_t k = 0; k < c.ins.size(); ++k) {
    const pep::Ins& i = c.ins[k];
    if (k == c.firstCode) {
      const uint32_t dcl[] = {0x04000059, 0x00208e46, w.slot, nRows + 1};  // dcl_constantbuffer cb<slot>[n + 1], immediateIndexed
      out.insert(out.end(), dcl, dcl + 4);
      for (size_t q : outDcl) {  // dcl_output o<copy>.<mask>, one per stock declaration of the register
        const pep::Ins& di = c.ins[q];
        const uint32_t* t = c.tok.data() + di.pos;
        pep::Opnd o;
        pep::DecodeOperand(t + di.first, di.len - di.first, o);
        const size_t at = out.size();
        out.insert(out.end(), t, t + di.len);
        out[at + di.first + o.imm[0]] = r.copyOf[t[di.first + o.imm[0]]];
      }
      const uint32_t dcl2[] = {0x03000065, 0x001020f2, r.pos2Reg, 0x03000065, 0x00102012, r.maskReg};
      out.insert(out.end(), dcl2, dcl2 + 6);
      if (c.dclTemps < 0) out.push_back(0x02000068), out.push_back(tnext);
      const uint32_t mask[] = {0x06000036, 0x00102012, r.maskReg, 0x0020800a, w.slot, nRows};
      out.insert(out.end(), mask, mask + 6);
    }
    if (!twins[k].empty()) out.insert(out.end(), twins[k].begin(), twins[k].end());
    const size_t at = out.size();
    out.insert(out.end(), c.tok.begin() + i.pos, c.tok.begin() + i.pos + i.len);
    if (static_cast<int>(k) == c.dclTemps) out[at + 1] = tnext;
  }
  out[1] = static_cast<uint32_t>(out.size());

  // The output signature: the stock elements, the copies, NV_XYZW_RIGHT, NV_VIEWPORT_MASK.
  std::vector<SigEl> els = outs;
  for (const SigEl& e : outs)
    if (e.reg < 32 && r.copyOf[e.reg] != kNone) {
      SigEl cpy = e;
      cpy.name = kCopyName, cpy.index = 4 * e.reg + FirstComp(e.mask), cpy.sysval = 0, cpy.reg = r.copyOf[e.reg];
      els.push_back(cpy);
    }
  SigEl p2, mk;
  p2.name = opts.posName, p2.type = 3, p2.reg = r.pos2Reg, p2.mask = 0xf, p2.rw = 0;
  mk.name = opts.maskName, mk.type = 1, mk.reg = r.maskReg, mk.mask = 0x1, mk.rw = 0xe;
  els.push_back(p2), els.push_back(mk);

  std::vector<pep::ChunkData> cd(chunks.size());
  for (size_t i = 0; i < chunks.size(); ++i) {
    cd[i].fourcc = chunks[i].fourcc;
    if (static_cast<int>(i) == shex) {
      cd[i].data.resize(out.size() * 4);
      memcpy(cd[i].data.data(), out.data(), cd[i].data.size());
    } else if (static_cast<int>(i) == osgn) {
      cd[i].data = nCopies ? WriteSig(els) : pep::AppendOsgn(blob + chunks[i].off, chunks[i].size, sig.count, r.pos2Reg, r.maskReg, opts);
    } else {
      cd[i].data.assign(blob + chunks[i].off, blob + chunks[i].off + chunks[i].size);
    }
  }
  r.blob = pep::BuildContainer(cd);
  r.why = pep::kPwOk;
  return r;
}

// lrpc::PrepareBlob with the copies: the same families in the same order, the same canonical b13. A family's clone
// is refused (kRfOtherBuffer) when ANY output (not only the position) also takes a per-view row of another family:
// its right copy would need that family's right rows too. viewVaryings stays set (the caller binds the PS side).
inline lrpc::Prepared PrepareBlobLr(const void* code, size_t size, const lrpc::ViewBuffer* fams, int nFams) {
  lrpc::Prepared p;
  const uint8_t* b = static_cast<const uint8_t*>(code);
  p.why = pep::kPwNoViewRows;
  for (int f = 0; f < nFams && f < lrpc::kMaxFamilies; ++f) {
    VsResult r = PatchVsLr(b, size, fams[f].Opts());
    p.why = r.why, p.badOp = r.badOp, p.ins = r.ins, p.twinned = r.twinned;
    if (r.why == pep::kPwNoViewRows) continue;
    p.family = f;
    if (r.why != pep::kPwOk) return p;
    p.viewVaryings = r.viewVaryings;
    for (int g = 0; g < nFams && g < lrpc::kMaxFamilies; ++g) {
      if (g == f) continue;
      const lrpc::Taint t = lrpc::BufferTaint(b, size, fams[g]);
      if (t.fail != pep::kPwOk || t.outTaint) return p.why = lrpc::kRfOtherBuffer, p;
    }
    p.rows = static_cast<uint32_t>(r.rows.size());
    if (r.slot != lrpc::kSlot) return p.why = lrpc::kRfSlot, p;
    if (!lrpc::RemapCanonical(r.blob, r.slot, r.rows, fams[f].bufRows)) return p.why = lrpc::kRfRemap, p;
    p.blob = std::move(r.blob);
    p.why = lrpc::kOk;
    return p;
  }
  return p;
}
inline lrpc::Prepared PrepareBlobLr(const void* code, size_t size) { return PrepareBlobLr(code, size, &lrpc::kTcLr, 1); }

// ---------------------------------------------------------------------------
// (b) The pixel-shader clone
// ---------------------------------------------------------------------------
// The per-view buffers of the pixel stage and their place in the canonical PS b13: buffer j's row r of view v is
// b13 row 2 * (base[j] + r) + v.
struct PsBuf {
  uint32_t cb = 7;
  const pep::ViewRow* rows = kPvRowsLrPs;
  uint32_t nRows = kNumPvRowsLrPs;
  uint32_t bufRows = kPvBufRows;
};
struct PsLayout {
  PsBuf bufs[kMaxBufs];
  uint32_t base[kMaxBufs] = {};
  int n = 0;
  uint32_t unknownCbs = 0;  // slots (bits) that may hold per-view rows no list knows: a PS declaring one is refused
  bool Add(const PsBuf& b) {
    if (n >= kMaxBufs || b.cb >= 14 || b.cb == kSlot) return false;
    base[n] = n ? base[n - 1] + bufs[n - 1].bufRows : 0;
    bufs[n++] = b;
    return true;
  }
  uint32_t Rows() const { return n ? 2 * (base[n - 1] + bufs[n - 1].bufRows) : 0; }  // of the PS b13
  uint32_t Bytes() const { return 16 * Rows(); }
  int Find(uint32_t cb) const {
    for (int j = 0; j < n; ++j)
      if (bufs[j].cb == cb) return j;
    return -1;
  }
  uint32_t Comps(uint32_t cb, uint32_t row) const {
    const int j = Find(cb);
    if (j < 0) return 0;
    for (uint32_t i = 0; i < bufs[j].nRows; ++i)
      if (bufs[j].rows[i].row == row) return bufs[j].rows[i].comps;
    return 0;
  }
};
// cPerView b7 (kPvRowsLrPs), TerrainContext b11 (pep::kTcViewRowsLr); b10 unknown until the live capture.
inline PsLayout DefaultLayout() {
  PsLayout l;
  l.Add(PsBuf{7, kPvRowsLrPs, kNumPvRowsLrPs, kPvBufRows});
  l.Add(PsBuf{11, pep::kTcViewRowsLr, lrpc::kNumLrRows, lrpc::kTcRows});
  l.unknownCbs = 1u << 10;
  return l;
}

struct PsResult {
  int why = pep::kPwContainer;
  uint32_t badOp = 0;
  std::vector<uint8_t> blob;
  uint32_t indexReg = 0, indexTemp = 0;
  uint32_t selected = 0;       // input registers whose right copy is picked (bits)
  uint32_t ins = 0, rewritten = 0, inputReads = 0, boundedRows = 0, tailReads = 0;
  uint32_t cbSlots = 0;        // the PS's declared constant-buffer slots (census)
};

namespace detail {
// Calls fn(t, o, depth) for an operand and every nested index operand (depth > 0).
template <class F>
inline bool WalkOperand(uint32_t* t, uint32_t avail, F&& fn, int depth = 0) {
  pep::Opnd o;
  if (!pep::DecodeOperand(t, avail, o)) return false;
  for (uint32_t d = 0; d < o.dim; ++d)
    if (o.sub[d] && (o.sub[d] >= avail || !WalkOperand(t + o.sub[d], avail - o.sub[d], fn, depth + 1))) return false;
  return fn(t, o, depth);
}
}  // namespace detail

// The PS clone for the VS clones of one link (see the file's head). kPwNoViewRows: nothing to change, the stock PS
// pairs as it is.
inline PsResult PatchPsLr(const uint8_t* blob, size_t size, const Link& link, const PsLayout& lay) {
  PsResult r;
  std::vector<pep::Chunk> chunks;
  if (!pep::ParseContainer(blob, size, chunks)) return r;
  int shex = -1, isgn = -1;
  for (size_t i = 0; i < chunks.size(); ++i) {
    if (chunks[i].fourcc == pep::FourCc('S', 'H', 'D', 'R') || chunks[i].fourcc == pep::FourCc('S', 'H', 'E', 'X')) shex = static_cast<int>(i);
    if (chunks[i].fourcc == pep::FourCc('I', 'S', 'G', 'N')) isgn = static_cast<int>(i);
  }
  if (shex < 0) return r.why = pep::kPwNotVs, r;
  pep::Code c;
  r.why = pep::ReadCode(blob + chunks[shex].off, chunks[shex].size, c, 0);
  if (r.why != pep::kPwOk) return r;
  r.ins = static_cast<uint32_t>(c.ins.size() - c.firstCode);
  r.cbSlots = c.cbSlots;
  if (isgn < 0) return r.why = pep::kPwSignature, r;
  std::vector<SigEl> ins;
  if (!ReadSig(blob + chunks[isgn].off, chunks[isgn].size, ins)) return r.why = pep::kPwSignature, r;
  for (const SigEl& e : ins)
    if (e.sysval == 4 || e.name == kCopyName) return r.why = pep::kPwSignature, r;  // reads the index already / a clone
  if (!link.ok) return r.why = kRfNoLink, r;
  if (c.cbSlots >> kSlot & 1) return r.why = lrpc::kRfSlot, r;
  if (c.cbSlots & lay.unknownCbs) return r.why = kRfUnknownCb, r;

  // Input declarations: which registers the PS declares, how, and which of them have a right copy.
  uint32_t declared = 0, sel = 0;
  bool indexRange = false;
  std::vector<size_t> selDcl;  // declarations to repeat for the copies
  for (size_t k = 0; k < c.firstCode; ++k) {
    const pep::Ins& i = c.ins[k];
    const uint32_t* t = c.tok.data() + i.pos;
    if (i.op == 91) {  // dcl_index_range
      pep::Opnd o;
      if (pep::DecodeOperand(t + i.first, i.len - i.first, o) && o.type == pep::kOtInput) indexRange = true;
      continue;
    }
    if (i.op < 95 || i.op > 100) continue;
    pep::Opnd o;
    if (!pep::DecodeOperand(t + i.first, i.len - i.first, o)) return r.why = pep::kPwTokens, r;
    if (o.type != pep::kOtInput || o.dim != 1 || o.rep[0] != 0) continue;
    const uint32_t reg = t[i.first + o.imm[0]];
    if (reg >= 32) continue;
    declared |= 1u << reg;
    if (!(link.copyMask >> reg & 1)) continue;
    if (i.op != 98) return r.why = kRfInputUse, r;  // a system value at a copied register
    sel |= 1u << reg;
    selDcl.push_back(k);
  }
  for (const SigEl& e : ins)
    if (e.reg < 32) declared |= 1u << e.reg;
  if (sel && indexRange) return r.why = kRfInputUse, r;
  if (link.pos2Reg >= 32 || (declared >> link.pos2Reg & 1)) return r.why = kRfLink, r;
  for (uint32_t k = 0; k < 32; ++k)
    if ((sel >> k & 1) && (link.copyOf[k] >= 32 || (declared >> link.copyOf[k] & 1) || link.copyOf[k] == link.pos2Reg))
      return r.why = kRfLink, r;
  r.indexReg = link.pos2Reg;

  // Computed rows of a per-view buffer: shared when no per-view row lies between the base row and the declared size
  // (those reads are then hidden from the walker); the walker proves the rest (imin / imax) or refuses.
  uint32_t declRows[32] = {};
  for (size_t k = 0; k < c.firstCode; ++k) {
    const pep::Ins& i = c.ins[k];
    if (i.op != pep::kOpDclConstantBuffer) continue;
    pep::Opnd o;
    const uint32_t* t = c.tok.data() + i.pos;
    if (!pep::DecodeOperand(t + i.first, i.len - i.first, o) || o.dim != 2) return r.why = pep::kPwTokens, r;
    const uint32_t slot = t[i.first + o.imm[0]];
    if (slot < 32) declRows[slot] = t[i.first + o.imm[1]];
  }
  pep::Code cw = c;
  for (size_t k = c.firstCode; k < cw.ins.size(); ++k) {
    const pep::Ins& i = cw.ins[k];
    if (i.op == pep::kOpCustomData) continue;
    uint32_t* t = cw.tok.data() + i.pos;
    pep::Opnd o;
    for (uint32_t p = i.first; p < i.len; p += o.len) {
      if (!pep::DecodeOperand(t + p, i.len - p, o)) return r.why = pep::kPwTokens, r;
      const bool ok = detail::WalkOperand(t + p, i.len - p, [&](uint32_t* q, const pep::Opnd& x, int) {
        if (x.type == pep::kOtInput && (x.dim != 1 || x.rep[0] != 0) && sel) return false;  // an indexed input
        if (x.type != pep::kOtConstantBuffer || x.dim != 2 || x.rep[0] != 0 || x.rep[1] == 0) return true;
        const uint32_t slot = q[x.imm[0]];
        const int j = lay.Find(slot);
        if (j < 0) return true;
        const uint32_t base = x.rep[1] == 3 ? q[x.imm[1]] : 0u, end = slot < 32 && declRows[slot] ? declRows[slot] : lay.bufs[j].bufRows;
        for (uint32_t m = 0; m < lay.bufs[j].nRows; ++m)
          if (lay.bufs[j].rows[m].row >= base && lay.bufs[j].rows[m].row < end) return true;  // the walker decides
        q[x.imm[0]] = 0xffff;  // proven shared: hidden from the walker
        ++r.tailReads;
        return true;
      });
      if (!ok) return r.why = kRfInputUse, r;
    }
  }
  // The walker per declared per-view buffer; with selected inputs at least once (the instruction check: a pull-model
  // evaluation, a memory write or an unknown instruction refuses).
  for (int j = -1; j < lay.n; ++j) {
    bool any = false;
    for (int q = 0; q < lay.n; ++q) any |= (c.cbSlots >> lay.bufs[q].cb & 1) != 0;
    if (j < 0 ? (!sel || any) : !(c.cbSlots >> lay.bufs[j].cb & 1)) continue;
    pep::PatchOpts po;
    if (j < 0)
      po.cb = 0xffff, po.rows = nullptr, po.nRows = 0;
    else
      po.cb = lay.bufs[j].cb, po.rows = lay.bufs[j].rows, po.nRows = lay.bufs[j].nRows;
    pep::Scan s;
    s.o = &po, s.select = true;
    s.tainted.assign(cw.temps, 0);
    s.state.assign(cw.temps, 0);
    pep::Analyze(cw, s);
    if (s.fail != pep::kPwOk) return r.why = s.fail, r.badOp = s.badOp, r;
    r.boundedRows += s.boundedRows;
  }
  if (!sel && !(c.cbSlots & ((lay.n > 0 ? 1u << lay.bufs[0].cb : 0) | (lay.n > 1 ? 1u << lay.bufs[1].cb : 0) |
                             (lay.n > 2 ? 1u << lay.bufs[2].cb : 0) | (lay.n > 3 ? 1u << lay.bufs[3].cb : 0))))
    return r.why = pep::kPwNoViewRows, r;

  r.indexTemp = c.temps;
  uint32_t selTemp[32];
  uint32_t temps = c.temps + 1;
  for (uint32_t k = 0; k < 32; ++k) selTemp[k] = (sel >> k & 1) ? temps++ : kNone;
  if (temps > 4096) return r.why = pep::kPwNoSlot, r;

  // The rewrite: per-view immediate rows -> cb13[r<index>.x + 2 (base + row)], selected inputs -> their temp.
  std::vector<std::vector<uint32_t>> code(c.ins.size());
  for (size_t k = c.firstCode; k < c.ins.size(); ++k) {
    const pep::Ins& i = c.ins[k];
    if (i.op == pep::kOpCustomData) continue;
    const uint32_t* t = c.tok.data() + i.pos;
    std::vector<uint32_t>& out = code[k];
    out.assign(t, t + i.first);
    pep::Opnd o;
    bool changed = false;
    for (uint32_t p = i.first; p < i.len; p += o.len) {
      if (!pep::DecodeOperand(t + p, i.len - p, o)) return r.why = pep::kPwTokens, r;
      const size_t at = out.size();
      out.insert(out.end(), t + p, t + p + o.len);
      // Selected inputs anywhere in the operand (also as an index of another operand).
      if (sel) {
        const bool ok = detail::WalkOperand(out.data() + at, o.len, [&](uint32_t* q, const pep::Opnd& x, int) {
          if (x.type != pep::kOtInput || x.dim != 1 || x.rep[0] != 0) return true;
          const uint32_t reg = q[x.imm[0]];
          if (reg >= 32 || !(sel >> reg & 1)) return true;
          q[0] &= ~(0xffu << 12);  // input -> temp, the same index, swizzle and modifiers
          q[x.imm[0]] = selTemp[reg];
          ++r.inputReads;
          changed = true;
          return true;
        });
        if (!ok) return r.why = pep::kPwTokens, r;
      }
      const bool view = o.type == pep::kOtConstantBuffer && o.dim == 2 && o.rep[0] == 0 && o.rep[1] == 0 &&
                        (lay.Comps(t[p + o.imm[0]], t[p + o.imm[1]]) & pep::SrcComps(o)) != 0;
      if (!view) continue;
      const int j = lay.Find(t[p + o.imm[0]]);
      out[at] = (out[at] & ~(7u << 25)) | (3u << 25);  // second index: immediate + relative
      out[at + o.imm[1]] = 2 * (lay.base[j] + t[p + o.imm[1]]);
      out[at + o.imm[0]] = kSlot;
      out.push_back(0x0010000a);  // r<indexTemp>.x
      out.push_back(r.indexTemp);
      ++r.rewritten;
      changed = true;
    }
    if (!changed) {
      out.clear();
      continue;
    }
    if (out.size() > 127) return r.why = pep::kPwTokens, r;
    out[0] = (out[0] & ~(0x7fu << 24)) | (static_cast<uint32_t>(out.size()) << 24);
  }
  if (!r.rewritten && !r.inputReads) return r.why = pep::kPwNoViewRows, r;
  r.selected = sel;

  std::vector<uint32_t> out;
  out.reserve(c.tok.size() + 4 * r.rewritten + 32 + 16 * 32);
  out.push_back(c.tok[0]);
  out.push_back(0);
  for (size_t k = 0; k < c.ins.size(); ++k) {
    const pep::Ins& i = c.ins[k];
    if (k == c.firstCode) {
      if (r.rewritten) {
        const uint32_t d[] = {0x04000859, 0x00208e46, kSlot, lay.Rows()};  // dcl_constantbuffer cb13[rows], dynamicIndexed
        out.insert(out.end(), d, d + 4);
      }
      const uint32_t d2[] = {0x04000864, 0x00101012, r.indexReg, 4};  // dcl_input_ps_siv constant v<reg>.x, rtai
      out.insert(out.end(), d2, d2 + 4);
      for (size_t q : selDcl) {  // the copies, declared as their stock register (interpolation mode, mask)
        const pep::Ins& di = c.ins[q];
        const uint32_t* t = c.tok.data() + di.pos;
        pep::Opnd o;
        pep::DecodeOperand(t + di.first, di.len - di.first, o);
        const size_t at = out.size();
        out.insert(out.end(), t, t + di.len);
        out[at + di.first + o.imm[0]] = link.copyOf[t[di.first + o.imm[0]]];
      }
      if (c.dclTemps < 0) out.push_back(0x02000068), out.push_back(temps);
      const uint32_t mov[] = {0x05000036, 0x00100012, r.indexTemp, 0x0010100a, r.indexReg};  // mov r<t>.x, v<reg>.x
      out.insert(out.end(), mov, mov + 5);
      uint8_t dmask[32] = {};
      for (size_t q : selDcl) {
        const pep::Ins& di = c.ins[q];
        const uint32_t* t = c.tok.data() + di.pos;
        pep::Opnd o;
        pep::DecodeOperand(t + di.first, di.len - di.first, o);
        dmask[t[di.first + o.imm[0]]] |= static_cast<uint8_t>(o.ncomp == 2 && o.selMode == 0 ? (o.sel & 0xf) : 0xf);
      }
      for (uint32_t q = 0; q < 32; ++q)
        if (sel >> q & 1) {  // movc r<sel>.<mask>, r<index>.xxxx, v<copy>.xyzw, v<q>.xyzw
          const uint32_t mv[] = {0x09000037, 0x00100002u | static_cast<uint32_t>(dmask[q]) << 4, selTemp[q], 0x0010000a, r.indexTemp,
                                 0x00101e46, link.copyOf[q], 0x00101e46, q};
          out.insert(out.end(), mv, mv + 9);
        }
    }
    const size_t at = out.size();
    if (!code[k].empty())
      out.insert(out.end(), code[k].begin(), code[k].end());
    else
      out.insert(out.end(), c.tok.begin() + i.pos, c.tok.begin() + i.pos + i.len);
    if (static_cast<int>(k) == c.dclTemps) out[at + 1] = temps;
  }
  out[1] = static_cast<uint32_t>(out.size());

  // The input signature: the stock elements, the copies of the selected registers, then the index (register order).
  std::vector<SigEl> els = ins;
  for (const SigEl& e : ins)
    if (e.reg < 32 && (sel >> e.reg & 1)) {
      SigEl cpy = e;
      cpy.name = kCopyName, cpy.index = 4 * e.reg + FirstComp(e.mask), cpy.sysval = 0, cpy.reg = link.copyOf[e.reg];
      els.push_back(cpy);
    }
  SigEl rt;
  rt.name = "SV_RenderTargetArrayIndex", rt.sysval = 4, rt.type = 1, rt.reg = r.indexReg, rt.mask = 0x1, rt.rw = 0x1;
  els.push_back(rt);

  std::vector<pep::ChunkData> cd(chunks.size());
  for (size_t i = 0; i < chunks.size(); ++i) {
    cd[i].fourcc = chunks[i].fourcc;
    if (static_cast<int>(i) == shex) {
      cd[i].data.resize(out.size() * 4);
      memcpy(cd[i].data.data(), out.data(), cd[i].data.size());
    } else if (static_cast<int>(i) == isgn) {
      cd[i].data = WriteSig(els);
    } else {
      cd[i].data.assign(blob + chunks[i].off, blob + chunks[i].off + chunks[i].size);
    }
  }
  r.blob = pep::BuildContainer(cd);
  r.why = pep::kPwOk;
  return r;
}

// ---------------------------------------------------------------------------
// The per-frame PS b13
// ---------------------------------------------------------------------------
inline lrpc::ViewBuffer AsViewBuffer(const PsBuf& b) {
  lrpc::ViewBuffer v;
  v.cb = b.cb, v.rows = b.rows, v.nRows = b.nRows, v.bufRows = b.bufRows;
  return v;
}
// l[j] / r[j]: the left / right view's copy of layout buffer j (bufRows rows; nullptr: that buffer is absent this
// frame, its rows stay 0 and no clone may read them: the caller then refuses PS clones that declare it). out:
// lay.Bytes(). Returns 0, or 1 + j of the first buffer whose two copies differ outside its row list (+ 100 * row):
// the frame's PS clones are then not used (draw stock).
inline int BuildPsB13(const PsLayout& lay, const uint8_t* const* l, const uint8_t* const* r, uint8_t* out) {
  memset(out, 0, lay.Bytes());
  for (int j = 0; j < lay.n; ++j) {
    if (!l[j] || !r[j]) continue;
    const int v = lrpc::VerifyPair(l[j], r[j], AsViewBuffer(lay.bufs[j]));
    if (v) return 1 + j + 100 * v;
    for (uint32_t row = 0; row < lay.bufs[j].bufRows; ++row) {
      memcpy(out + 16 * (2 * (lay.base[j] + row) + 0), l[j] + 16 * row, 16);
      memcpy(out + 16 * (2 * (lay.base[j] + row) + 1), r[j] + 16 * row, 16);
    }
  }
  return 0;
}
// The constant buffer (create any thread; Update on the immediate context only).
class PsB13Buffer {
 public:
  ~PsB13Buffer() { Release(); }
  bool Create(ID3D11Device* dev, const PsLayout& lay) {
    if (buf_) return true;
    lay_ = lay;
    bytes_.assign(lay.Bytes(), 0);
    D3D11_BUFFER_DESC d = {lay.Bytes(), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    return dev && lay.Bytes() && lay.Bytes() <= 65536 && SUCCEEDED(dev->CreateBuffer(&d, nullptr, &buf_));
  }
  // 0 = written (bind Get() at PS slot kSlot for this frame's PS clones), else BuildPsB13's code (nothing written).
  int Update(ID3D11DeviceContext* immediate, const uint8_t* const* l, const uint8_t* const* r) {
    if (!buf_ || !immediate) return -1;
    std::vector<uint8_t> tmp(bytes_.size());
    const int v = BuildPsB13(lay_, l, r, tmp.data());
    if (v) {
      ++refused_;
      return v;
    }
    bytes_.swap(tmp);
    immediate->UpdateSubresource(buf_, 0, nullptr, bytes_.data(), 0, 0);
    ++frames_;
    return 0;
  }
  ID3D11Buffer* Get() const { return buf_; }
  const uint8_t* Bytes() const { return bytes_.data(); }
  uint64_t Frames() const { return frames_; }
  uint64_t RefusedFrames() const { return refused_; }
  void Release() {
    if (buf_) buf_->Release();
    buf_ = nullptr;
  }

 private:
  ID3D11Buffer* buf_ = nullptr;
  PsLayout lay_;
  std::vector<uint8_t> bytes_;
  uint64_t frames_ = 0, refused_ = 0;
};

// ---------------------------------------------------------------------------
// The link table (VS clone -> Link) and the PS clone cache
// ---------------------------------------------------------------------------
// One Link per VS clone (keyed by any stable pointer: S1's const lrpc::Clone*), read from its blob at first use. The
// render thread is the only writer; lock-free readers.
class LinkTable {
 public:
  explicit LinkTable(uint32_t bits = 12) : mask_((1u << bits) - 1), keys_(new std::atomic<const void*>[mask_ + 1]), vals_(new Link[mask_ + 1]) {
    for (uint32_t i = 0; i <= mask_; ++i) keys_[i].store(nullptr, std::memory_order_relaxed);
  }
  // nullptr when the table is full (the draw goes stock).
  const Link* Get(const void* clone, const std::vector<uint8_t>& blob) {
    if (!clone) return nullptr;
    const uint64_t h = (reinterpret_cast<uintptr_t>(clone) >> 4) * 0x9e3779b97f4a7c15ull;
    for (uint32_t n = 0, i = static_cast<uint32_t>(h >> 40) & mask_; n <= mask_; ++n, i = (i + 1) & mask_) {
      const void* k = keys_[i].load(std::memory_order_acquire);
      if (k == clone) return &vals_[i];
      if (!k) {
        vals_[i] = LinkOf(blob);
        keys_[i].store(clone, std::memory_order_release);
        return &vals_[i];
      }
    }
    return nullptr;
  }

 private:
  const uint32_t mask_;
  std::unique_ptr<std::atomic<const void*>[]> keys_;
  std::unique_ptr<Link[]> vals_;
};

struct PsClone {
  uint64_t key = 0;           // the pair's key (PS bytecode key, link key)
  uint64_t psKey = 0;         // the PS bytecode's key
  int why = pep::kPwContainer;
  uint32_t selected = 0, rewritten = 0;
  std::vector<uint8_t> blob;  // why == kOk
  std::atomic<int> state{0};  // 0 none, 1 queued, 2 created, 3 refused
  std::atomic<ID3D11PixelShader*> ps{nullptr};
};
struct PsCounters {
  uint64_t misses = 0, hits = 0, prepared[kRfCount] = {};
  uint64_t binds = 0, paired = 0, asIs = 0, refused[kRfCount] = {};
  uint64_t created = 0, createFailed = 0, queued = 0;
};
class PsCache {
 public:
  explicit PsCache(const PsLayout& lay = DefaultLayout(), uint32_t tableBits = 13)
      : lay_(lay), mask_((1u << tableBits) - 1), keys_(new std::atomic<ID3D11PixelShader*>[mask_ + 1]), vals_(new std::atomic<uint64_t>[mask_ + 1]),
        fk_(new std::atomic<uint64_t>[mask_ + 1]), fv_(new std::atomic<PsClone*>[mask_ + 1]) {
    for (uint32_t i = 0; i <= mask_; ++i) {
      keys_[i].store(nullptr, std::memory_order_relaxed), vals_[i].store(0, std::memory_order_relaxed);
      fk_[i].store(0, std::memory_order_relaxed), fv_[i].store(nullptr, std::memory_order_relaxed);
    }
  }
  ~PsCache() {
    for (auto& kv : pairs_)
      if (ID3D11PixelShader* p = kv.second->ps.load()) p->Release();
  }
  PsCache(const PsCache&) = delete;
  PsCache& operator=(const PsCache&) = delete;
  const PsLayout& Layout() const { return lay_; }

  // The stock PS object DCS created from this bytecode (CreatePixelShader hook). Any thread.
  bool Register(ID3D11PixelShader* stock, const void* code, size_t size) {
    const uint64_t key = lrpc::BytecodeKey(code, size);
    if (!stock || !key) return false;
    std::lock_guard<std::mutex> l(mu_);
    if (!code_.count(key)) code_.emplace(key, std::vector<uint8_t>(static_cast<const uint8_t*>(code), static_cast<const uint8_t*>(code) + size));
    for (uint32_t n = 0, i = Slot(stock); n <= mask_; ++n, i = (i + 1) & mask_) {
      ID3D11PixelShader* k = keys_[i].load(std::memory_order_relaxed);
      if (k == stock || !k) {
        vals_[i].store(key, std::memory_order_release);
        if (!k) keys_[i].store(stock, std::memory_order_release);
        return true;
      }
    }
    full_.store(true, std::memory_order_relaxed);
    return false;
  }
  // The clone of (PS bytecode, link), patched once per pair. Any thread.
  const PsClone* Prepare(uint64_t psKey, const Link& link) {
    const uint64_t key = PairKey(psKey, link);
    std::vector<uint8_t> code;
    {
      std::lock_guard<std::mutex> l(mu_);
      auto it = pairs_.find(key);
      if (it != pairs_.end()) {
        ++c_.hits;
        return it->second.get();
      }
      auto ct = code_.find(psKey);
      if (ct == code_.end()) return nullptr;
      code = ct->second;
    }
    PsResult r = PatchPsLr(code.data(), code.size(), link, lay_);
    std::unique_ptr<PsClone> c(new PsClone());
    c->key = key, c->psKey = psKey, c->why = r.why, c->selected = r.selected, c->rewritten = r.rewritten, c->blob = std::move(r.blob);
    std::lock_guard<std::mutex> l(mu_);
    auto it = pairs_.find(key);
    if (it != pairs_.end()) {
      ++c_.hits;
      return it->second.get();
    }
    if (blocked_.count(psKey)) c->why = kRfPsBlocked, c->blob.clear();
    ++c_.misses;
    ++c_.prepared[c->why >= 0 && c->why < kRfCount ? c->why : pep::kPwContainer];
    PsClone* raw = c.get();
    pairs_.emplace(key, std::move(c));
    return raw;
  }
  // At the paired draw, render thread: the PS to bind (the clone, or `stock` itself when it needs none), or nullptr
  // (draw both eyes stock; the reason in *why). The first bind of a pair patches it (once; S9 may call Prepare earlier
  // off the render thread to keep that off the frame).
  ID3D11PixelShader* Bind(ID3D11PixelShader* stock, const Link& link, int* why = nullptr) {
    Bump(binds_);
    int w = kOk;
    ID3D11PixelShader* out = nullptr;
    const uint64_t psKey = Lookup(stock);
    const PsClone* cc = nullptr;
    if (psKey) {
      const uint64_t pk = PairKey(psKey, link);
      cc = Fast(pk);
      if (!cc && (cc = Prepare(psKey, link)) != nullptr) FastPut(pk, const_cast<PsClone*>(cc));
    }
    if (!psKey) {
      w = full_.load(std::memory_order_relaxed) ? kRfPsTableFull : kRfPsNotRegistered;
    } else if (!cc) {
      w = kRfPsNotRegistered;
    } else if (cc->why == pep::kPwNoViewRows) {
      out = stock;
      Bump(asIs_);
    } else if (cc->why != kOk) {
      w = cc->why;
    } else {
      PsClone* c = const_cast<PsClone*>(cc);
      const int st = c->state.load(std::memory_order_acquire);
      if (st == 2) {
        out = c->ps.load(std::memory_order_acquire);
        if (!out) w = kRfPsCreate;
      } else if (st == 3) {
        w = kRfPsCreate;
      } else {
        w = kRfPsPending;
        int expect = 0;
        if (st == 0 && c->state.compare_exchange_strong(expect, 1)) {
          std::lock_guard<std::mutex> l(mu_);
          queue_.push_back(c);
        }
      }
    }
    if (out)
      Bump(paired_);
    else
      Bump(refused_[w >= 0 && w < kRfCount ? w : pep::kPwContainer]);
    if (why) *why = out ? (out == stock ? pep::kPwNoViewRows : kOk) : w;
    return out;
  }
  // Creates up to maxCount queued clones (plain CreatePixelShader; no NvAPI). Any thread.
  int Pump(ID3D11Device* dev, int maxCount) {
    if (!dev) return 0;
    int made = 0;
    for (int n = 0; n < maxCount; ++n) {
      PsClone* c = nullptr;
      {
        std::lock_guard<std::mutex> l(mu_);
        if (queue_.empty()) break;
        c = queue_.front();
        queue_.erase(queue_.begin());
      }
      if (c->state.load(std::memory_order_acquire) != 1) continue;
      ID3D11PixelShader* ps = nullptr;
      if (SUCCEEDED(dev->CreatePixelShader(c->blob.data(), c->blob.size(), nullptr, &ps)) && ps) {
        c->ps.store(ps, std::memory_order_release);
        c->state.store(2, std::memory_order_release);
        ++made;
        std::lock_guard<std::mutex> l(mu_);
        ++c_.created;
      } else {
        c->state.store(3, std::memory_order_release);
        std::lock_guard<std::mutex> l(mu_);
        ++c_.createFailed;
      }
    }
    return made;
  }
  // The refusal list by PS bytecode key (every link of it). Render thread.
  void Block(uint64_t psKey) {
    std::lock_guard<std::mutex> l(mu_);
    blocked_.emplace(psKey, 1);
    for (auto& kv : pairs_) {
      PsClone* c = kv.second.get();
      if (c->why == kRfPsBlocked || c->psKey != psKey) continue;
      if (c->why >= 0 && c->why < kRfCount && c_.prepared[c->why]) --c_.prepared[c->why];
      ++c_.prepared[kRfPsBlocked];
      c->why = kRfPsBlocked;
      c->state.store(0, std::memory_order_release);
      if (ID3D11PixelShader* p = c->ps.exchange(nullptr)) p->Release();
    }
  }
  void ReleaseDeviceObjects() {
    std::lock_guard<std::mutex> l(mu_);
    queue_.clear();
    for (auto& kv : pairs_) {
      kv.second->state.store(0, std::memory_order_release);
      if (ID3D11PixelShader* p = kv.second->ps.exchange(nullptr)) p->Release();
    }
  }
  PsCounters Snapshot() const {
    std::lock_guard<std::mutex> l(mu_);
    PsCounters c = c_;
    c.binds = binds_.load(std::memory_order_relaxed), c.paired = paired_.load(std::memory_order_relaxed);
    c.asIs = asIs_.load(std::memory_order_relaxed);
    for (int i = 0; i < kRfCount; ++i) c.refused[i] = refused_[i].load(std::memory_order_relaxed);
    c.queued = queue_.size();
    return c;
  }
  uint64_t Lookup(ID3D11PixelShader* stock) const {
    if (!stock) return 0;
    for (uint32_t n = 0, i = Slot(stock); n <= mask_; ++n, i = (i + 1) & mask_) {
      ID3D11PixelShader* k = keys_[i].load(std::memory_order_acquire);
      if (k == stock) return vals_[i].load(std::memory_order_acquire);
      if (!k) return 0;
    }
    return 0;
  }
  static uint64_t PairKey(uint64_t psKey, const Link& link) {
    const uint64_t k = psKey ^ (link.Key() * 0x9e3779b97f4a7c15ull);
    return k ? k : 1;
  }

 private:
  uint32_t Slot(const void* p) const {
    const uint64_t h = (reinterpret_cast<uintptr_t>(p) >> 4) * 0x9e3779b97f4a7c15ull;
    return static_cast<uint32_t>(h >> 40) & mask_;
  }
  // The render thread's own map pair key -> clone (one writer: Bind; lock-free). nullptr: not seen by Bind yet.
  PsClone* Fast(uint64_t key) const {
    for (uint32_t n = 0, i = static_cast<uint32_t>(key >> 40) & mask_; n <= mask_; ++n, i = (i + 1) & mask_) {
      const uint64_t k = fk_[i].load(std::memory_order_acquire);
      if (k == key) return fv_[i].load(std::memory_order_acquire);
      if (!k) return nullptr;
    }
    return nullptr;
  }
  void FastPut(uint64_t key, PsClone* c) {
    for (uint32_t n = 0, i = static_cast<uint32_t>(key >> 40) & mask_; n <= mask_; ++n, i = (i + 1) & mask_) {
      const uint64_t k = fk_[i].load(std::memory_order_relaxed);
      if (k == key) return;
      if (!k) {
        fv_[i].store(c, std::memory_order_release);
        fk_[i].store(key, std::memory_order_release);
        return;
      }
    }
  }
  static void Bump(std::atomic<uint64_t>& v) { v.store(v.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }

  PsLayout lay_;
  const uint32_t mask_;
  std::unique_ptr<std::atomic<ID3D11PixelShader*>[]> keys_;
  std::unique_ptr<std::atomic<uint64_t>[]> vals_;
  mutable std::mutex mu_;
  std::unordered_map<uint64_t, std::vector<uint8_t>> code_;
  std::unordered_map<uint64_t, std::unique_ptr<PsClone>> pairs_;
  std::unique_ptr<std::atomic<uint64_t>[]> fk_;
  std::unique_ptr<std::atomic<PsClone*>[]> fv_;
  std::unordered_map<uint64_t, int> blocked_;
  std::vector<PsClone*> queue_;
  std::atomic<bool> full_{false};
  PsCounters c_;
  std::atomic<uint64_t> binds_{0}, paired_{0}, asIs_{0}, refused_[kRfCount] = {};
};

}  // namespace lrps
