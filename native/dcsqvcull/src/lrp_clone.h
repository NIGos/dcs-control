// Left + right periphery in one pass (lever "lrp", artifacts\audit-2026-12-09\lr-periphery\PLAN.md), stream S1: the
// vertex-shader clone at bind time.
//
// What is here (nothing installs a hook; S9 wires it):
//  - Prepare: the clone of one vertex shader's bytecode for the LEFT + RIGHT periphery pair (pep::PatchVsDualPosition)
//    against ONE per-view buffer, its "family" (ViewBuffer: the slot, the rows that differ between the eyes, the
//    buffer's size): the terrain family reads the camera from the TerrainContext (b11, pep::kTcViewRowsLr: kTcLr), the
//    model family (def_material & co., S3's census: 7-57 % of G-buffer draws) from cPerView (b7: S3's
//    lrp::PvOpts / kPvRowsLrMin..Max, through FromOpts). The families are tried in the caller's order; the first one
//    the position depends on is cloned, and the clone is refused (kRfOtherBuffer) when its position also depends on a
//    per-view row of another family (or one branches on it); per-view values of another family that reach other
//    outputs are added to viewVaryings (S7's pixel-shader side).
//    The clone is rewritten to ONE canonical layout per family, so one b13 per family serves every clone of a frame:
//    b13 row r = row r of the RIGHT view's copy of that buffer (verbatim), row <buffer rows> .x = the viewport mask
//    (TerrainContext: rows 0-135, mask row 136, 2192 bytes). The patcher numbers its injected rows per shader (first
//    use); the rewrite maps each clone's cb13[i] to cb13[rows[i]] and its mask read to the mask row, declares the
//    whole buffer and recomputes the checksum. Only operands of the injected slot change (the stock shader never
//    declares it: the patcher picks a free slot, and a stock b13 is refused).
//  - Cache: the clones keyed by the bytecode's DXBC checksum (BytecodeKey; one patch per distinct bytecode however
//    many shader objects share it), the stock shader object -> clone map (Register, from the CreateVertexShader hook
//    or S3's capture), the lookup at VSSetShader (Bind: the clone's shader object or nullptr = draw stock, the reason
//    counted), the NvAPI_D3D11_CreateVertexShaderEx creation of the clones bound so far (Pump: off the bind; the bind
//    never waits for the driver), the refusal list by hash (Block: S4's GPU byte mismatches, S8), counters.
//  - The per-frame b13 of a family: BuildB13 from the right view's copy of its buffer, VerifyPair (the left and right
//    copies are of the same frame: every component outside the family's L/R row list is byte-equal, because a clone
//    reads those from the LEFT copy bound at the family's own slot), and B13Buffer (the constant buffer, updated on the
//    immediate context). A draw's clone needs ITS family's b13 at kSlot (Bind tells the family).
//
// Rules this file keeps (PLAN "Facts"): no NvAPI call before SetNvapiAllowed(true) (S8: after 10 s of steady
// frames); a refusal is always "draw the stock shader" (Bind returns nullptr, never drops a draw); clones whose
// view-dependent varyings need a view-select pixel shader (S7) are refused unless the caller says the bound pixel
// shader selects its view. What the CALLER (S9) must keep: a clone is drawn only inside the stereo block on the
// immediate context (SetSinglePassStereoMode 2, RT index offset 1) with B13Buffer bound at VS slot kSlot; DCS's own
// b13 (stock shaders that declare it) restored for every stock draw.
//
// Threads: Register / Prepare / Pump / counters' snapshot: any thread. Bind, Block, ReleaseDeviceObjects: the render
// thread only (the thread that binds; a released shader object is never handed out again).
//
// Needs per_eye_pass.h (pep::) before it. Header-only, C++17; no Log, no globals of the module.
#pragma once

#include <d3d11.h>
#include <stdint.h>
#include <string.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "nvapi_sps_min.h"

namespace lrpc {

constexpr uint32_t kSlot = 13;                       // the injected buffer's VS slot (patcher's preferSlot)
constexpr uint32_t kTcRows = pep::kTcBytes / 16;     // 136
constexpr uint32_t kMaskRow = kTcRows;               // row 136, .x
constexpr uint32_t kB13Bytes = (kTcRows + 1) * 16;   // 2192
constexpr uint32_t kNumLrRows = sizeof(pep::kTcViewRowsLr) / sizeof(pep::kTcViewRowsLr[0]);
// The probe's proven setting (pep_p1_probe): view 0 -> viewport 0, view 1 -> viewport 1.
constexpr uint32_t kDefaultMask = 0x00020001u;       // pep::PackViewportMasks(1, 2)
constexpr uint32_t kPvRows = 160;                    // cPerView (b7) of the model effects (S3: lrp::kPvRowsMax)

// A family: the per-view buffer its clones read the second view from.
struct ViewBuffer {
  uint32_t cb = 11;                                  // the stock slot of the per-view buffer
  const pep::ViewRow* rows = pep::kTcViewRowsLr;     // the rows / components that differ between the L and R views
  uint32_t nRows = kNumLrRows;
  uint32_t bufRows = kTcRows;                        // the buffer's size in 16-byte rows (b13 = bufRows + 1 rows)
  pep::PatchOpts Opts() const {
    pep::PatchOpts o;
    o.cb = cb, o.rows = rows, o.nRows = nRows, o.preferSlot = kSlot;
    return o;
  }
  uint32_t B13Bytes() const { return (bufRows + 1) * 16; }
};
constexpr ViewBuffer kTcLr{};                        // the TerrainContext family (terrain, forests, instancers)
// The model family from S3's options: FromOpts(lrp::PvOpts(false), kPvRows) (the min row list until S7's live b7
// capture says which rows differ).
inline ViewBuffer FromOpts(const pep::PatchOpts& o, uint32_t bufRows) {
  ViewBuffer v;
  v.cb = o.cb, v.rows = o.rows, v.nRows = o.nRows, v.bufRows = bufRows;
  return v;
}
constexpr int kMaxFamilies = 4;

// Reasons. 0 .. pep::kPwCount - 1 are the patcher's (pep::PatchWhy; pep::kPwOk = 0 = cloned), then this file's.
enum Why : int {
  kOk = pep::kPwOk,
  kRfVaryings = pep::kPwCount,  // cloned, but a view-dependent value goes to the pixel shader: needs S7's PS side
  kRfSlot,                      // the stock shader declares b13 (the patcher would inject elsewhere): one b13 for all
  kRfRemap,                     // the canonical rewrite met an operand it does not expect (never seen; no clone)
  kRfOtherBuffer,               // the position also depends on (or a branch reads) a per-view row of another family
  kRfNotRegistered,             // a bound shader object whose bytecode was never registered
  kRfNvapiGate,                 // NvAPI not allowed yet (S8: 10 s of steady frames) or not bound
  kRfPending,                   // the clone's shader object is queued for Pump, not created yet
  kRfCreate,                    // NvAPI_D3D11_CreateVertexShaderEx refused the clone
  kRfBlocked,                   // on the refusal list by hash (GPU byte mismatch: S4, S8's self-test)
  kRfTableFull,                 // more stock shader objects than the pointer table holds
  kRfCount
};
inline const char* WhyName(int w) {
  if (w >= 0 && w < pep::kPwCount) return pep::PatchWhyName(w);
  static const char* const n[kRfCount - pep::kPwCount] = {
      "view-dependent varying", "b13 declared", "remap", "other per-view buffer", "not registered", "nvapi gate",
      "pending",                "create",       "blocked",      "table full"};
  return w >= pep::kPwCount && w < kRfCount ? n[w - pep::kPwCount] : "?";
}

// The cache key of a bytecode: its DXBC checksum folded to 64 bits (the census's own dedupe key). 0: not a container.
inline uint64_t BytecodeKey(const void* code, size_t size) {
  const uint8_t* b = static_cast<const uint8_t*>(code);
  if (!b || size < 32 || memcmp(b, "DXBC", 4) != 0) return 0;
  uint64_t lo, hi;
  memcpy(&lo, b + 4, 8);
  memcpy(&hi, b + 12, 8);
  const uint64_t k = lo ^ (hi * 0x9e3779b97f4a7c15ull);
  return k ? k : 1;
}

// ---------------------------------------------------------------------------
// The canonical layout
// ---------------------------------------------------------------------------
namespace detail {
// Rewrites every operand (nested index operands too) that reads cb<slot>: index i < n -> rows[i], i == n -> the mask
// row (bufRows).
inline bool RemapOperand(uint32_t* t, uint32_t avail, const pep::Opnd& o, uint32_t slot, const std::vector<uint32_t>& rows,
                         uint32_t bufRows, uint32_t* count) {
  for (uint32_t d = 0; d < o.dim; ++d)
    if (o.sub[d]) {
      pep::Opnd s;
      if (o.sub[d] >= avail || !pep::DecodeOperand(t + o.sub[d], avail - o.sub[d], s) ||
          !RemapOperand(t + o.sub[d], avail - o.sub[d], s, slot, rows, bufRows, count))
        return false;
    }
  if (o.type != pep::kOtConstantBuffer || o.dim != 2 || o.rep[0] != 0 || t[o.imm[0]] != slot) return true;
  if (o.rep[1] != 0) return false;  // the clone only ever reads its rows by an immediate index
  const uint32_t i = t[o.imm[1]];
  if (i < rows.size()) {
    if (rows[i] >= bufRows) return false;
    t[o.imm[1]] = rows[i];
  } else if (i == rows.size()) {
    t[o.imm[1]] = bufRows;
  } else {
    return false;
  }
  ++*count;
  return true;
}
}  // namespace detail

// In place on a clone of PatchVsDualPosition: true when every read of the injected slot now uses the canonical row.
inline bool RemapCanonical(std::vector<uint8_t>& blob, uint32_t slot, const std::vector<uint32_t>& rows, uint32_t bufRows = kTcRows) {
  if (bufRows == 0 || bufRows >= 4096) return false;
  std::vector<pep::Chunk> chunks;
  if (!pep::ParseContainer(blob.data(), blob.size(), chunks)) return false;
  const pep::Chunk* shex = nullptr;
  for (const pep::Chunk& c : chunks)
    if (c.fourcc == pep::FourCc('S', 'H', 'D', 'R') || c.fourcc == pep::FourCc('S', 'H', 'E', 'X')) shex = &c;
  if (!shex || shex->size % 4) return false;
  pep::Code c;
  if (pep::ReadCode(blob.data() + shex->off, shex->size, c) != pep::kPwOk) return false;
  uint32_t decls = 0, reads = 0;
  for (size_t k = 0; k < c.ins.size(); ++k) {
    const pep::Ins& i = c.ins[k];
    uint32_t* t = c.tok.data() + i.pos;
    if (i.op == pep::kOpCustomData) continue;
    pep::Opnd o;
    if (i.op == pep::kOpDclConstantBuffer) {
      if (!pep::DecodeOperand(t + i.first, i.len - i.first, o) || o.dim != 2 || o.rep[0] != 0 || o.rep[1] != 0) return false;
      if (t[i.first + o.imm[0]] != slot) continue;
      if (t[i.first + o.imm[1]] != rows.size() + 1) return false;
      t[i.first + o.imm[1]] = bufRows + 1;
      ++decls;
      continue;
    }
    if (pep::IsDeclaration(i.op)) continue;
    for (uint32_t p = i.first; p < i.len; p += o.len) {
      if (!pep::DecodeOperand(t + p, i.len - p, o) || !detail::RemapOperand(t + p, i.len - p, o, slot, rows, bufRows, &reads)) return false;
    }
  }
  if (decls != 1 || reads == 0) return false;
  memcpy(blob.data() + shex->off, c.tok.data(), c.tok.size() * 4);
  pep::DxbcChecksum(blob.data(), blob.size(), blob.data() + 4);
  return true;
}

// The L/R clone of one bytecode in the canonical layout. why == kOk: blob holds it (viewVaryings may be set: the
// caller decides with the pixel shader); else no blob.
struct Prepared {
  int why = pep::kPwContainer;
  int family = -1;                  // the index of the family cloned (or refused by), -1 when none applies
  uint32_t badOp = 0, viewVaryings = 0, rows = 0, ins = 0, twinned = 0;
  std::vector<uint8_t> blob;
};
inline pep::PatchOpts LrOpts() { return kTcLr.Opts(); }

// The per-view analysis of one family alone (pep::Analyze): which outputs a per-view row of `vb` reaches, or the
// reason it cannot be mirrored (a branch / computed index on it). A shader that does not declare the buffer: nothing.
struct Taint {
  int fail = pep::kPwOk;
  uint32_t outTaint = 0;
};
inline Taint BufferTaint(const uint8_t* b, size_t size, const ViewBuffer& vb) {
  Taint t;
  std::vector<pep::Chunk> chunks;
  if (!pep::ParseContainer(b, size, chunks)) return t.fail = pep::kPwContainer, t;
  for (const pep::Chunk& ch : chunks) {
    if (ch.fourcc != pep::FourCc('S', 'H', 'D', 'R') && ch.fourcc != pep::FourCc('S', 'H', 'E', 'X')) continue;
    pep::Code c;
    const int rc = pep::ReadCode(b + ch.off, ch.size, c);
    if (rc != pep::kPwOk) return t.fail = rc, t;
    if (vb.cb >= 32 || !(c.cbSlots >> vb.cb & 1)) return t;
    const pep::PatchOpts o = vb.Opts();
    pep::Scan s;
    s.o = &o;
    s.tainted.assign(c.temps, 0);
    s.state.assign(c.temps, 0);
    pep::Analyze(c, s);
    t.fail = s.fail, t.outTaint = s.outTaint;
    return t;
  }
  return t.fail = pep::kPwNotVs, t;
}

// The L/R clone of one bytecode against the families in order (see the file's head). why == kOk: blob holds the clone
// in family `family`'s canonical layout (viewVaryings may be set: the caller decides with the pixel shader).
inline Prepared PrepareBlob(const void* code, size_t size, const ViewBuffer* fams, int nFams) {
  Prepared p;
  const uint8_t* b = static_cast<const uint8_t*>(code);
  p.why = pep::kPwNoViewRows;
  for (int f = 0; f < nFams && f < kMaxFamilies; ++f) {
    pep::PatchResult r = pep::PatchVsDualPosition(b, size, fams[f].Opts());
    p.why = r.why, p.badOp = r.badOp, p.ins = r.ins, p.twinned = r.twinned;
    if (r.why == pep::kPwNoViewRows) continue;  // this family's rows do not reach the position: the next family
    p.family = f;
    if (r.why != pep::kPwOk) return p;
    p.viewVaryings = r.viewVaryings;
    for (int g = 0; g < nFams && g < kMaxFamilies; ++g) {
      if (g == f) continue;
      const Taint t = BufferTaint(b, size, fams[g]);
      if (t.fail != pep::kPwOk || (t.outTaint >> r.posReg & 1)) return p.why = kRfOtherBuffer, p;
      p.viewVaryings |= t.outTaint;
    }
    p.rows = static_cast<uint32_t>(r.rows.size());
    if (r.slot != kSlot) return p.why = kRfSlot, p;
    if (!RemapCanonical(r.blob, r.slot, r.rows, fams[f].bufRows)) return p.why = kRfRemap, p;
    p.blob = std::move(r.blob);
    p.why = kOk;
    return p;
  }
  return p;
}
// The TerrainContext family alone.
inline Prepared PrepareBlob(const void* code, size_t size) { return PrepareBlob(code, size, &kTcLr, 1); }

// ---------------------------------------------------------------------------
// The per-frame injected buffer
// ---------------------------------------------------------------------------
// Rows 0 .. bufRows - 1: the right view's copy of the family's buffer; row bufRows: (mask, 0, 0, 0). out: vb.B13Bytes().
inline void BuildB13(const uint8_t* right, const ViewBuffer& vb, uint32_t mask, uint8_t* out) {
  memcpy(out, right, vb.bufRows * 16);
  memset(out + vb.bufRows * 16, 0, 16);
  memcpy(out + vb.bufRows * 16, &mask, 4);
}
inline void BuildB13(const uint8_t* tcRight, uint32_t mask, uint8_t* out /* kB13Bytes */) { BuildB13(tcRight, kTcLr, mask, out); }
// The left and right copies of a family's buffer of ONE frame: every component outside its L/R list byte-equal. 0 = a
// pair, else 1 + the first row that differs (the frame then draws that family stock).
inline int VerifyPair(const uint8_t* l, const uint8_t* r, const ViewBuffer& vb) {
  std::vector<uint8_t> per(vb.bufRows, 0);
  for (uint32_t i = 0; i < vb.nRows; ++i)
    if (vb.rows[i].row < vb.bufRows) per[vb.rows[i].row] |= static_cast<uint8_t>(vb.rows[i].comps);
  for (uint32_t row = 0; row < vb.bufRows; ++row)
    for (uint32_t k = 0; k < 4; ++k)
      if (!(per[row] >> k & 1) && memcmp(l + 16 * row + 4 * k, r + 16 * row + 4 * k, 4) != 0) return 1 + static_cast<int>(row);
  return 0;
}
inline int VerifyPair(const uint8_t* tcL, const uint8_t* tcR) { return VerifyPair(tcL, tcR, kTcLr); }

// The b13 constant buffer. Create on any thread; Update on the immediate context only.
class B13Buffer {
 public:
  ~B13Buffer() { Release(); }
  bool Create(ID3D11Device* dev, const ViewBuffer& vb = kTcLr) {
    if (buf_) return true;
    vb_ = vb;
    bytes_.assign(vb.B13Bytes(), 0);
    D3D11_BUFFER_DESC d = {vb.B13Bytes(), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    return dev && SUCCEEDED(dev->CreateBuffer(&d, nullptr, &buf_));
  }
  // l / r: the left and right view's copies of the family's buffer (vb.bufRows rows each). 0 = updated (bind Get() at
  // VS slot kSlot for this family's clones); else VerifyPair's row (nothing written: this family draws stock).
  int Update(ID3D11DeviceContext* immediate, const uint8_t* l, const uint8_t* r, uint32_t mask = kDefaultMask) {
    if (!buf_ || !immediate || !l || !r) return -1;
    const int v = VerifyPair(l, r, vb_);
    if (v) {
      ++refusedFrames_;
      return v;
    }
    BuildB13(r, vb_, mask, bytes_.data());
    immediate->UpdateSubresource(buf_, 0, nullptr, bytes_.data(), 0, 0);
    ++frames_;
    return 0;
  }
  ID3D11Buffer* Get() const { return buf_; }
  const uint8_t* Bytes() const { return bytes_.data(); }  // the last bytes written
  const ViewBuffer& Family() const { return vb_; }
  uint64_t Frames() const { return frames_; }
  uint64_t RefusedFrames() const { return refusedFrames_; }
  void Release() {
    if (buf_) buf_->Release();
    buf_ = nullptr;
  }

 private:
  ID3D11Buffer* buf_ = nullptr;
  ViewBuffer vb_;
  std::vector<uint8_t> bytes_;
  uint64_t frames_ = 0, refusedFrames_ = 0;
};

// ---------------------------------------------------------------------------
// The clone cache
// ---------------------------------------------------------------------------
struct Clone {
  uint64_t key = 0;
  int why = pep::kPwContainer;      // kOk, a patcher reason, kRfSlot, kRfRemap, kRfOtherBuffer, kRfBlocked
  int family = -1;                  // the family (index in the cache's list) whose b13 the clone reads
  uint32_t viewVaryings = 0, rows = 0, ins = 0, twinned = 0;
  std::vector<uint8_t> blob;        // the canonical clone (why == kOk)
  // Device object: 0 none, 1 queued, 2 created, 3 refused by NvAPI.
  std::atomic<int> state{0};
  std::atomic<ID3D11VertexShader*> vs{nullptr};
  int createStatus = 0;
};

struct Counters {
  // Distinct bytecodes (Prepare): patched (misses), found again (hits), by reason.
  uint64_t misses = 0, hits = 0;
  uint64_t prepared[kRfCount] = {};
  // Binds (render thread): lookups, clones handed out, stock by reason.
  uint64_t binds = 0, cloned = 0;
  uint64_t refused[kRfCount] = {};
  // Device objects: created, refused by NvAPI, queued now.
  uint64_t created = 0, createFailed = 0, queued = 0;
};

// A CreateVertexShaderEx stand-in for tests: same signature as nvsps::CreateVsExFn.
using CreateFn = nvsps::CreateVsExFn;

class Cache {
 public:
  // families: tried in this order (default: the TerrainContext only); at most kMaxFamilies, copied.
  explicit Cache(uint32_t tableBits = 14, const ViewBuffer* families = &kTcLr, int nFamilies = 1)
      : mask_((1u << tableBits) - 1), keys_(new std::atomic<ID3D11VertexShader*>[mask_ + 1]), vals_(new std::atomic<Clone*>[mask_ + 1]) {
    nFam_ = nFamilies < 1 ? 0 : nFamilies > kMaxFamilies ? kMaxFamilies : nFamilies;
    for (int i = 0; i < nFam_; ++i) fam_[i] = families[i];
    for (uint32_t i = 0; i <= mask_; ++i) keys_[i].store(nullptr, std::memory_order_relaxed), vals_[i].store(nullptr, std::memory_order_relaxed);
  }
  ~Cache() {
    for (auto& kv : byKey_)
      if (ID3D11VertexShader* v = kv.second->vs.load()) v->Release();
  }
  Cache(const Cache&) = delete;
  Cache& operator=(const Cache&) = delete;

  // The clone of a bytecode, patched once per key. Any thread. nullptr only for a bytecode that is not a container.
  const Clone* Prepare(const void* code, size_t size) {
    const uint64_t key = BytecodeKey(code, size);
    if (!key) return nullptr;
    {
      std::lock_guard<std::mutex> l(mu_);
      auto it = byKey_.find(key);
      if (it != byKey_.end()) {
        ++c_.hits;
        return it->second.get();
      }
    }
    // Patched outside the lock (another thread may patch the same bytecode; the first one stored wins).
    Prepared p = PrepareBlob(code, size, fam_, nFam_);
    std::unique_ptr<Clone> c(new Clone());
    c->key = key, c->why = p.why, c->family = p.family, c->viewVaryings = p.viewVaryings, c->rows = p.rows, c->ins = p.ins,
    c->twinned = p.twinned;
    c->blob = std::move(p.blob);
    std::lock_guard<std::mutex> l(mu_);
    auto it = byKey_.find(key);
    if (it != byKey_.end()) {
      ++c_.hits;
      return it->second.get();
    }
    if (blocked_.count(key)) c->why = kRfBlocked, c->blob.clear();
    ++c_.misses;
    ++c_.prepared[c->why >= 0 && c->why < kRfCount ? c->why : pep::kPwContainer];
    Clone* raw = c.get();
    byKey_.emplace(key, std::move(c));
    return raw;
  }
  // The stock shader object DCS created from this bytecode (CreateVertexShader hook or S3's capture). Any thread. A
  // reused pointer is mapped again. False: not a container, or the table is full (that object then draws stock).
  bool Register(ID3D11VertexShader* stock, const void* code, size_t size) {
    if (!stock) return false;
    const Clone* c = Prepare(code, size);
    if (!c) return false;
    std::lock_guard<std::mutex> l(mu_);
    for (uint32_t n = 0, i = Slot(stock); n <= mask_; ++n, i = (i + 1) & mask_) {
      ID3D11VertexShader* k = keys_[i].load(std::memory_order_relaxed);
      if (k == stock || !k) {
        vals_[i].store(const_cast<Clone*>(c), std::memory_order_release);
        if (!k) keys_[i].store(stock, std::memory_order_release);
        return true;
      }
    }
    tableFull_.store(true, std::memory_order_relaxed);
    return false;
  }
  // The clone registered for a stock object, or nullptr. Lock-free; any thread.
  const Clone* Lookup(ID3D11VertexShader* stock) const {
    if (!stock) return nullptr;
    for (uint32_t n = 0, i = Slot(stock); n <= mask_; ++n, i = (i + 1) & mask_) {
      ID3D11VertexShader* k = keys_[i].load(std::memory_order_acquire);
      if (k == stock) return vals_[i].load(std::memory_order_acquire);
      if (!k) return nullptr;
    }
    return nullptr;
  }
  // At VSSetShader, render thread: the clone's shader object to bind instead of `stock`, or nullptr (draw stock; the
  // reason in *why). psSelectsView: the pixel shader of this draw picks its view's per-view values (S7's clone), so a
  // clone with view-dependent varyings is exact. *family: the family whose b13 must be bound at kSlot for the clone.
  ID3D11VertexShader* Bind(ID3D11VertexShader* stock, bool psSelectsView, int* why = nullptr, int* family = nullptr) {
    Bump(binds_);
    const Clone* cc = Lookup(stock);
    int w = kOk;
    ID3D11VertexShader* out = nullptr;
    if (!cc) {
      w = tableFull_.load(std::memory_order_relaxed) ? kRfTableFull : kRfNotRegistered;
    } else if (cc->why != kOk) {
      w = cc->why;
    } else if (cc->viewVaryings && !psSelectsView) {
      w = kRfVaryings;
    } else if (!nvapiAllowed_.load(std::memory_order_relaxed)) {
      w = kRfNvapiGate;
    } else {
      Clone* c = const_cast<Clone*>(cc);
      const int st = c->state.load(std::memory_order_acquire);
      if (st == 2) {
        out = c->vs.load(std::memory_order_acquire);
        if (!out) w = kRfCreate;
      } else if (st == 3) {
        w = kRfCreate;
      } else {
        w = kRfPending;
        int expect = 0;
        if (st == 0 && c->state.compare_exchange_strong(expect, 1)) {
          std::lock_guard<std::mutex> l(mu_);
          queue_.push_back(c);
        }
      }
    }
    if (out)
      Bump(cloned_);
    else
      Bump(refused_[w >= 0 && w < kRfCount ? w : pep::kPwContainer]);
    if (why) *why = out ? kOk : w;
    if (family) *family = out ? cc->family : -1;
    return out;
  }
  // Creates up to maxCount queued clones through NvAPI (NV_XYZW_RIGHT + NV_VIEWPORT_MASK). Any thread (the device is
  // free-threaded); nothing while NvAPI is not allowed. Returns the number created.
  int Pump(ID3D11Device* dev, CreateFn create, int maxCount) {
    if (!dev || !create || !nvapiAllowed_.load(std::memory_order_relaxed)) return 0;
    int made = 0;
    for (int n = 0; n < maxCount; ++n) {
      Clone* c = nullptr;
      {
        std::lock_guard<std::mutex> l(mu_);
        if (queue_.empty()) break;
        c = queue_.front();
        queue_.erase(queue_.begin());
      }
      if (c->state.load(std::memory_order_acquire) != 1) continue;  // blocked or released meanwhile
      nvsps::CustomSemantic sem[2] = {nvsps::MakeSemantic(nvsps::kSemXyzwRight, "NV_XYZW_RIGHT"),
                                      nvsps::MakeSemantic(nvsps::kSemViewportMask, "NV_VIEWPORT_MASK")};
      nvsps::CreateVsEx args = {nvsps::kCreateVsExVer, 2u, sem, FALSE, FALSE};
      ID3D11VertexShader* vs = nullptr;
      const int st = create(dev, c->blob.data(), c->blob.size(), nullptr, &args, &vs);
      c->createStatus = st;
      if (st == nvsps::kOk && vs) {
        c->vs.store(vs, std::memory_order_release);
        c->state.store(2, std::memory_order_release);
        ++made;
        std::lock_guard<std::mutex> l(mu_);
        ++c_.created;
      } else {
        if (vs) vs->Release();
        c->state.store(3, std::memory_order_release);
        std::lock_guard<std::mutex> l(mu_);
        ++c_.createFailed;
      }
    }
    return made;
  }
  int Pump(ID3D11Device* dev, const nvsps::Api& api, int maxCount) { return Pump(dev, api.createVsEx, maxCount); }
  // S8: true after 10 s of steady frames with NvAPI bound; false again on any fallback.
  void SetNvapiAllowed(bool on) { nvapiAllowed_.store(on, std::memory_order_relaxed); }
  bool NvapiAllowed() const { return nvapiAllowed_.load(std::memory_order_relaxed); }
  // The refusal list by hash (S4 / S8: a GPU byte mismatch). Render thread. Also blocks a bytecode not seen yet.
  void Block(uint64_t key) {
    std::lock_guard<std::mutex> l(mu_);
    blocked_.emplace(key, 1);
    auto it = byKey_.find(key);
    if (it == byKey_.end()) return;
    Clone* c = it->second.get();
    if (c->why == kRfBlocked) return;
    if (c->why >= 0 && c->why < kRfCount && c_.prepared[c->why]) --c_.prepared[c->why];
    ++c_.prepared[kRfBlocked];
    c->why = kRfBlocked;
    c->state.store(0, std::memory_order_release);
    if (ID3D11VertexShader* v = c->vs.exchange(nullptr)) v->Release();
  }
  // Device loss / shutdown / lever off: every clone's shader object released, the queue emptied; the patched blobs
  // stay (a later Bind queues them again). Render thread.
  void ReleaseDeviceObjects() {
    std::lock_guard<std::mutex> l(mu_);
    queue_.clear();
    for (auto& kv : byKey_) {
      kv.second->state.store(0, std::memory_order_release);
      if (ID3D11VertexShader* v = kv.second->vs.exchange(nullptr)) v->Release();
    }
  }
  Counters Snapshot() const {
    std::lock_guard<std::mutex> l(mu_);
    Counters c = c_;
    c.binds = binds_.load(std::memory_order_relaxed), c.cloned = cloned_.load(std::memory_order_relaxed);
    for (int i = 0; i < kRfCount; ++i) c.refused[i] = refused_[i].load(std::memory_order_relaxed);
    c.queued = queue_.size();
    return c;
  }
  // A distinct bytecode's clone by key (S4 / S8 / tests).
  int Families() const { return nFam_; }
  const ViewBuffer& Family(int i) const { return fam_[i]; }
  const Clone* Find(uint64_t key) const {
    std::lock_guard<std::mutex> l(mu_);
    auto it = byKey_.find(key);
    return it == byKey_.end() ? nullptr : it->second.get();
  }

 private:
  uint32_t Slot(const void* p) const {
    const uint64_t h = (reinterpret_cast<uintptr_t>(p) >> 4) * 0x9e3779b97f4a7c15ull;
    return static_cast<uint32_t>(h >> 40) & mask_;
  }
  // Bind's counters have one writer (the render thread): a relaxed load + store (no locked add), read by Snapshot.
  static void Bump(std::atomic<uint64_t>& v) { v.store(v.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }

  const uint32_t mask_;
  ViewBuffer fam_[kMaxFamilies];
  int nFam_ = 1;
  std::unique_ptr<std::atomic<ID3D11VertexShader*>[]> keys_;
  std::unique_ptr<std::atomic<Clone*>[]> vals_;
  mutable std::mutex mu_;
  std::unordered_map<uint64_t, std::unique_ptr<Clone>> byKey_;
  std::unordered_map<uint64_t, int> blocked_;
  std::vector<Clone*> queue_;
  std::atomic<bool> nvapiAllowed_{false}, tableFull_{false};
  Counters c_;  // Prepare's and Pump's counts (under mu_); Bind's below
  std::atomic<uint64_t> binds_{0}, cloned_{0}, refused_[kRfCount] = {};
};

}  // namespace lrpc
