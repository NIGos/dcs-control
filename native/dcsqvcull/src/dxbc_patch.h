// Exact rewrites of stock DCS shader bytecode ([ShaderExact], shader_exact.h). No D3D or Windows dependency:
// the same code runs in the engine module and in the offline equivalence harness (tools/shader_exact).
//
// A rewrite works on the DXBC token stream DCS hands to Create*Shader. It recognises one precise instruction
// pattern, checks by data flow that the rewrite cannot change a value any later instruction or the next stage
// reads, and builds a new container (same chunks, new SHDR/SHEX, new container checksum). A blob that does not
// match the pattern in every detail is left alone: the caller keeps DCS's shader.
//
// Rewrites (docs in shader_exact.h):
//  - kSway       building vertex shaders: the sway/rotation chains of varyhouse5.1 / varyhouselod5.1 run only when
//                the material's sway bits (64, 128) are set; otherwise the vertex position is taken as the stock
//                movc pair takes it. Covers the current and the previous-frame chain.
//  - kProbes     merged-instance building vertex shaders: the unrolled instance search becomes a loop that stops
//                after the first probe that started with hi - lo <= 1 (every later probe repeats that state).
//  - kShadowTex  building cascade-shadow pixel shader: the diffuse alpha sample and its discard run only for
//                primitives whose alpha-test bit (8) is set.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace dxbcp {

// ---------------------------------------------------------------------------
// Container checksum (the DXBC variant of MD5)
// ---------------------------------------------------------------------------
namespace md5 {
inline uint32_t Rol(uint32_t x, int s) { return (x << s) | (x >> (32 - s)); }
inline void Transform(uint32_t st[4], const uint8_t blk[64]) {
  static const uint32_t K[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
  static const int S[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                            14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                            4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
  uint32_t m[16];
  memcpy(m, blk, 64);
  uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
  for (int i = 0; i < 64; ++i) {
    uint32_t f;
    int g;
    if (i < 16) f = (b & c) | (~b & d), g = i;
    else if (i < 32) f = (d & b) | (~d & c), g = (5 * i + 1) & 15;
    else if (i < 48) f = b ^ c ^ d, g = (3 * i + 5) & 15;
    else f = c ^ (b | ~d), g = (7 * i) & 15;
    const uint32_t t = d;
    d = c;
    c = b;
    b = b + Rol(a + f + K[i] + m[g], S[i]);
    a = t;
  }
  st[0] += a, st[1] += b, st[2] += c, st[3] += d;
}
}  // namespace md5

// Checksum over bytes 20..size of a container, as fxc and the D3D11 runtime compute it.
inline void Checksum(const uint8_t* data, size_t size, uint8_t out[16]) {
  uint32_t st[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
  const uint8_t* p = data + 20;
  const size_t n = size - 20;
  const uint32_t bits = static_cast<uint32_t>(n * 8);
  const uint32_t bits2 = (bits >> 2) | 1;
  const size_t full = n / 64, left = n % 64;
  for (size_t i = 0; i < full; ++i) md5::Transform(st, p + i * 64);
  const uint8_t* last = p + full * 64;
  uint8_t blk[64];
  if (left >= 56) {
    memset(blk, 0, 64);
    memcpy(blk, last, left);
    blk[left] = 0x80;
    md5::Transform(st, blk);
    memset(blk, 0, 64);
    memcpy(blk, &bits, 4);
    memcpy(blk + 60, &bits2, 4);
    md5::Transform(st, blk);
  } else {
    memset(blk, 0, 64);
    memcpy(blk, &bits, 4);
    memcpy(blk + 4, last, left);
    blk[4 + left] = 0x80;
    memcpy(blk + 60, &bits2, 4);
    md5::Transform(st, blk);
  }
  memcpy(out, st, 16);
}

// ---------------------------------------------------------------------------
// Token stream
// ---------------------------------------------------------------------------
enum Op : uint32_t {
  kAdd = 0, kAnd = 1, kBreak = 2, kBreakc = 3, kCall = 4, kCallc = 5, kCase = 6, kContinue = 7, kContinuec = 8,
  kDefault = 10, kDiscard = 13, kElse = 18, kEndif = 21, kEndloop = 22, kEndswitch = 23, kIadd = 30, kIf = 31,
  kIeq = 32, kIne = 39, kLabel = 44, kLd = 45, kLoop = 48, kLt = 49, kCustomData = 53, kMov = 54, kMovc = 55,
  kOr = 60, kRet = 62, kRetc = 63, kSample = 69, kSampleB = 74, kSincos = 77, kUdiv = 78, kUlt = 79, kUge = 80,
  kUmul = 81, kImul = 38, kSwitch = 76, kUshr = 85, kDclInputPs = 98, kDclTemps = 104, kHsDecls = 113,
  kHsControlPointPhase = 114, kHsForkPhase = 115, kHsJoinPhase = 116, kUaddc = 132, kUsubb = 133, kSwapc = 142,
  kStoreUavTyped = 164, kStoreRaw = 166, kLdStructured = 167, kStoreStructured = 168,
};
enum OperandType : uint32_t {
  kTemp = 0, kInput = 1, kOutput = 2, kIndexableTemp = 3, kImm32 = 4, kImm64 = 5, kSampler = 6, kResource = 7,
  kConstBuf = 8, kNull = 13,
};

struct Operand {
  uint32_t type = 0;
  int ncomp = 0;        // 0, 1 or 4
  int sel = 0;          // 0 mask, 1 swizzle, 2 select one
  uint32_t mask = 0;    // mask mode: the written/declared components (bits 0..3)
  uint8_t swz[4] = {};  // swizzle / select: the source component of each of the 4 positions
  uint32_t readMask = 0;  // components named by the swizzle / select / mask
  int dim = 0;          // index dimension
  uint32_t idx[3] = {};
  bool rel[3] = {};     // index has a relative (register) part
  uint32_t mod = 0;     // 0 none, 1 neg, 2 abs, 3 abs+neg
  uint32_t imm[4] = {};
  int first = 0, count = 0;  // tokens of this operand, relative to the instruction
  std::vector<Operand> sub;  // relative index operands
};

struct Instr {
  uint32_t op = 0;
  uint32_t ctl = 0;     // bits 11..23 of the opcode token (test nz, saturate, ...)
  bool decl = false;
  std::vector<uint32_t> tok;
  std::vector<Operand> ops;
  bool parsed = true;   // operands decoded (false: custom data or a declaration)
};

inline bool IsDecl(uint32_t op) {
  return (op >= 88 && op <= 107) || (op >= 143 && op <= 162) || op == kHsDecls || op == kHsControlPointPhase ||
         op == kHsForkPhase || op == kHsJoinPhase;
}

inline bool ParseOperand(const uint32_t* t, int n, int& pos, Operand* o) {
  if (pos >= n) return false;
  o->first = pos;
  const uint32_t w = t[pos++];
  const uint32_t nc = w & 3;
  o->ncomp = nc == 0 ? 0 : nc == 1 ? 1 : nc == 2 ? 4 : -1;
  if (o->ncomp < 0) return false;
  o->sel = (w >> 2) & 3;
  o->type = (w >> 12) & 0xff;
  o->dim = (w >> 20) & 3;
  if (o->ncomp == 4) {
    if (o->sel == 0) {
      o->mask = (w >> 4) & 0xf;
      o->readMask = o->mask;
      for (int i = 0; i < 4; ++i) o->swz[i] = static_cast<uint8_t>(i);
    } else if (o->sel == 1) {
      for (int i = 0; i < 4; ++i) {
        o->swz[i] = static_cast<uint8_t>((w >> (4 + 2 * i)) & 3);
        o->readMask |= 1u << o->swz[i];
      }
    } else if (o->sel == 2) {
      const uint8_t c = static_cast<uint8_t>((w >> 4) & 3);
      for (int i = 0; i < 4; ++i) o->swz[i] = c;
      o->readMask = 1u << c;
    } else {
      return false;
    }
  } else if (o->ncomp == 1) {
    o->readMask = 1;
    o->mask = 1;
  }
  bool ext = (w >> 31) != 0;
  while (ext) {
    if (pos >= n) return false;
    const uint32_t e = t[pos++];
    if ((e & 0x3f) == 1) o->mod = (e >> 6) & 0xff;
    ext = (e >> 31) != 0;
  }
  if (o->type == kImm32) {
    const int k = o->ncomp == 4 ? 4 : 1;
    if (pos + k > n) return false;
    for (int i = 0; i < k; ++i) o->imm[i] = t[pos + i];
    pos += k;
  } else if (o->type == kImm64) {
    const int k = o->ncomp == 4 ? 8 : 2;
    if (pos + k > n) return false;
    pos += k;
  }
  for (int d = 0; d < o->dim; ++d) {
    const uint32_t rep = (w >> (22 + 3 * d)) & 7;
    if (rep == 0 || rep == 3) {
      if (pos >= n) return false;
      o->idx[d] = t[pos++];
    } else if (rep == 1 || rep == 4) {
      if (pos + 2 > n) return false;
      o->idx[d] = t[pos];
      pos += 2;
    }
    if (rep >= 2) {
      if (rep > 4) return false;
      o->rel[d] = true;
      Operand s;
      if (!ParseOperand(t, n, pos, &s)) return false;
      o->sub.push_back(s);
    }
  }
  o->count = pos - o->first;
  return true;
}

struct Program {
  uint32_t version = 0;  // the version token (type in bits 16..31)
  std::vector<Instr> ins;
};

// Splits the code chunk into instructions. False when the stream is not well formed.
inline bool ParseProgram(const uint32_t* t, size_t n, Program* p) {
  if (n < 2 || t[1] != n) return false;
  p->version = t[0];
  size_t pos = 2;
  while (pos < n) {
    Instr in;
    const uint32_t w = t[pos];
    in.op = w & 0x7ff;
    in.ctl = (w >> 11) & 0x1fff;
    size_t len;
    if (in.op == kCustomData) {
      if (pos + 2 > n) return false;
      len = t[pos + 1];
      in.parsed = false;
    } else {
      len = (w >> 24) & 0x7f;
    }
    if (len == 0 || pos + len > n) return false;
    in.tok.assign(t + pos, t + pos + len);
    in.decl = IsDecl(in.op);
    if (in.op != kCustomData && !in.decl) {
      int q = 1;
      bool ext = (w >> 31) != 0;
      while (ext) {
        if (q >= static_cast<int>(len)) return false;
        ext = (in.tok[q++] >> 31) != 0;
      }
      while (q < static_cast<int>(len)) {
        Operand o;
        if (!ParseOperand(in.tok.data(), static_cast<int>(len), q, &o)) return false;
        in.ops.push_back(o);
      }
    } else if (in.decl) {
      in.parsed = false;
    }
    p->ins.push_back(std::move(in));
    pos += len;
  }
  return true;
}

// Number of destination operands at the head of the operand list.
inline int DestCount(uint32_t op) {
  switch (op) {
    case kIf: case kBreakc: case kContinuec: case kDiscard: case kRetc: case kCallc: case kSwitch: case kCase:
    case kElse: case kEndif: case kLoop: case kEndloop: case kBreak: case kContinue: case kRet: case kDefault:
    case kEndswitch: case kLabel: case kCall:
      return 0;
    case kSincos: case kUdiv: case kUmul: case kImul: case kSwapc: case kUaddc: case kUsubb:
      return 2;
    default:
      return 1;
  }
}
inline bool IsFlow(uint32_t op) {
  switch (op) {
    case kIf: case kElse: case kEndif: case kLoop: case kEndloop: case kBreak: case kBreakc: case kContinue:
    case kContinuec: case kSwitch: case kCase: case kDefault: case kEndswitch: case kRet: case kRetc: case kCall:
    case kCallc: case kLabel: case kDiscard:
      return true;
    default:
      return false;
  }
}

// A set of temp components: bit (4 * reg + comp).
struct RegSet {
  std::vector<uint32_t> w;
  void Add(uint32_t reg, uint32_t mask) {
    const size_t i = reg / 8;
    if (w.size() <= i) w.resize(i + 1, 0);
    w[i] |= mask << (4 * (reg % 8));
  }
  void Remove(uint32_t reg, uint32_t mask) {
    const size_t i = reg / 8;
    if (i < w.size()) w[i] &= ~(mask << (4 * (reg % 8)));
  }
  uint32_t Get(uint32_t reg) const {
    const size_t i = reg / 8;
    return i < w.size() ? (w[i] >> (4 * (reg % 8))) & 0xf : 0;
  }
  bool Empty() const {
    for (uint32_t x : w)
      if (x) return false;
    return true;
  }
};

inline void OperandTempReads(const Operand& o, bool isDest, RegSet* r) {
  if (!isDest && o.type == kTemp && o.dim == 1 && !o.rel[0]) r->Add(o.idx[0], o.readMask);
  for (const Operand& s : o.sub) OperandTempReads(s, false, r);
}
// Temps an instruction reads (a superset: every component a source swizzle names) and writes (exact).
// False when the instruction touches something the analysis does not model (indexable temps, relative temps).
inline bool TempUse(const Instr& in, RegSet* reads, RegSet* writes) {
  if (!in.parsed) return in.decl;  // declarations touch nothing; custom data (immediate constant buffer) too
  const int nd = DestCount(in.op);
  for (int i = 0; i < static_cast<int>(in.ops.size()); ++i) {
    const Operand& o = in.ops[i];
    if (o.type == kIndexableTemp) return false;
    if (o.type == kTemp && (o.dim != 1 || o.rel[0])) return false;
    const bool dest = i < nd;
    if (dest && o.type == kTemp) {
      if (o.ncomp != 4 || o.sel != 0) return false;
      writes->Add(o.idx[0], o.mask);
    }
    OperandTempReads(o, dest, reads);
  }
  return true;
}

inline bool SameTokens(const Instr& a, const Instr& b) { return a.tok == b.tok; }
inline std::vector<uint32_t> OperandTokens(const Instr& in, const Operand& o) {
  return std::vector<uint32_t>(in.tok.begin() + o.first, in.tok.begin() + o.first + o.count);
}

// --- small assembler -------------------------------------------------------
inline uint32_t OpTok(uint32_t op, size_t len, uint32_t ctl = 0) {
  return op | (ctl << 11) | (static_cast<uint32_t>(len) << 24);
}
constexpr uint32_t kTestNz = 1u << 7;  // bit 18 of the opcode token
inline void PushTempDest(std::vector<uint32_t>& v, uint32_t reg, uint32_t mask) {
  v.push_back(0x00100002u | (mask << 4));
  v.push_back(reg);
}
inline void PushTempSel(std::vector<uint32_t>& v, uint32_t reg, uint32_t comp) {
  v.push_back(0x0010000au | (comp << 4));
  v.push_back(reg);
}
inline void PushImm1(std::vector<uint32_t>& v, uint32_t value) {
  v.push_back(0x00004001u);
  v.push_back(value);
}
inline Instr Make(uint32_t op, uint32_t ctl, const std::vector<uint32_t>& operands) {
  Instr in;
  in.op = op;
  in.ctl = ctl;
  in.tok.push_back(OpTok(op, operands.size() + 1, ctl));
  in.tok.insert(in.tok.end(), operands.begin(), operands.end());
  int q = 1;
  while (q < static_cast<int>(in.tok.size())) {
    Operand o;
    if (!ParseOperand(in.tok.data(), static_cast<int>(in.tok.size()), q, &o)) break;
    in.ops.push_back(o);
  }
  return in;
}

inline bool IsTempMask(const Operand& o) { return o.type == kTemp && o.ncomp == 4 && o.sel == 0 && o.dim == 1 && !o.rel[0]; }
inline bool IsTempSrc(const Operand& o) {
  return o.type == kTemp && o.ncomp == 4 && o.sel != 0 && o.dim == 1 && !o.rel[0] && o.mod == 0;
}
inline bool IsImm(const Operand& o) { return o.type == kImm32; }
// The component a source operand supplies for destination component c.
inline uint32_t SrcComp(const Operand& o, uint32_t c) { return o.swz[c]; }

// Last instruction before `at` (exclusive) that writes temp (reg, comp); -1 if none. `plain` is set false when
// that write (or any write to the component on the way) sits inside flow control relative to depth 0.
inline int LastDef(const Program& p, int at, uint32_t reg, uint32_t comp, const std::vector<int>& depth) {
  for (int i = at - 1; i >= 0; --i) {
    const Instr& in = p.ins[i];
    if (!in.parsed) continue;
    const int nd = DestCount(in.op);
    for (int k = 0; k < nd && k < static_cast<int>(in.ops.size()); ++k) {
      const Operand& o = in.ops[k];
      if (o.type == kTemp && o.dim == 1 && o.idx[0] == reg && (o.mask >> comp) & 1) return depth[i] == 0 ? i : -2;
    }
  }
  return -1;
}
inline std::vector<int> Depths(const Program& p) {
  std::vector<int> d(p.ins.size(), 0);
  int cur = 0;
  for (size_t i = 0; i < p.ins.size(); ++i) {
    const uint32_t op = p.ins[i].op;
    if (op == kEndif || op == kEndloop || op == kEndswitch) --cur;
    d[i] = (op == kElse || op == kCase || op == kDefault) ? cur - 1 : cur;
    if (op == kIf || op == kLoop || op == kSwitch) ++cur;
  }
  return d;
}

// ---------------------------------------------------------------------------
// Rewrites
// ---------------------------------------------------------------------------
enum Fix : uint32_t { kSway = 1, kProbes = 2, kShadowTex = 4 };

struct Result {
  uint32_t applied = 0;       // Fix bits
  int swayChains = 0;         // chains wrapped
  int probesFolded = 0;       // unrolled probes replaced by the loop
  std::string note;           // why a rewrite was not applied (first reason per rewrite)
};

inline int FindTemps(Program& p) {
  for (size_t i = 0; i < p.ins.size(); ++i)
    if (p.ins[i].op == kDclTemps && p.ins[i].tok.size() == 2) return static_cast<int>(i);
  return -1;
}

// Block structure: an if side, an else side, a loop or a switch body is a block; `of[i]` is the block of
// instruction i (the opening and closing instructions belong to the enclosing block).
struct Blocks {
  std::vector<int> of, parent;
  std::vector<char> inLoop;
  bool Dominates(int def, int use) const {  // def earlier in the use's block or in a block around it
    if (def >= use) return false;
    for (int b = of[use]; b >= 0; b = parent[b])
      if (b == of[def]) return true;
    return false;
  }
};
inline Blocks MakeBlocks(const Program& p) {
  Blocks bl;
  bl.of.assign(p.ins.size(), 0);
  bl.parent.push_back(-1);
  bl.inLoop.push_back(0);
  int cur = 0;
  auto open = [&](int par, bool loop) {
    bl.parent.push_back(par);
    bl.inLoop.push_back(static_cast<char>(loop || bl.inLoop[par]));
    return static_cast<int>(bl.parent.size()) - 1;
  };
  for (size_t i = 0; i < p.ins.size(); ++i) {
    const uint32_t op = p.ins[i].op;
    if (op == kEndif || op == kEndloop || op == kEndswitch) cur = bl.parent[cur] < 0 ? 0 : bl.parent[cur];
    if (op == kElse || op == kCase || op == kDefault) {
      const int par = bl.parent[cur] < 0 ? 0 : bl.parent[cur];
      bl.of[i] = par;
      cur = open(par, false);
      continue;
    }
    bl.of[i] = cur;
    if (op == kIf || op == kSwitch) cur = open(cur, false);
    else if (op == kLoop) cur = open(cur, true);
  }
  return bl;
}

// True when temp component (reg, comp) as read at instruction `at` holds a word whose bits `bits` equal those of
// (freg, fcomp) as it stood at instruction `fAt` (the flags word the first chain tested): every definition that
// can reach `at` copies those bits unchanged (mov, movc of two such words, or / and with a literal that leaves
// them alone).
inline bool SameBits(const Program& p, const Blocks& bl, int at, uint32_t reg, uint32_t comp, int fAt, uint32_t freg,
                     uint32_t fcomp, uint32_t bits, int budget = 24) {
  if (budget <= 0 || bl.inLoop[bl.of[at]]) return false;
  for (int i = at - 1; i >= 0; --i) {
    if (reg == freg && comp == fcomp && i < fAt) return true;  // the flags word itself
    const Instr& in = p.ins[i];
    if (!in.parsed) continue;
    const int nd = DestCount(in.op);
    bool writes = false;
    for (int k = 0; k < nd && k < static_cast<int>(in.ops.size()); ++k) {
      const Operand& o = in.ops[k];
      if (o.type == kTemp && o.dim == 1 && o.idx[0] == reg && ((o.mask >> comp) & 1)) writes = true;
    }
    if (!writes) continue;
    if (bl.inLoop[bl.of[i]] || nd != 1 || !IsTempMask(in.ops[0])) return false;
    auto src = [&](const Operand& o) {
      return IsTempSrc(o) && SameBits(p, bl, i, o.idx[0], SrcComp(o, comp), fAt, freg, fcomp, bits, budget - 1);
    };
    auto immAt = [&](const Operand& o) { return o.ncomp == 4 ? o.imm[comp] : o.imm[0]; };
    bool ok = false;
    if (in.op == kMov && in.ops.size() == 2) ok = src(in.ops[1]);
    else if (in.op == kMovc && in.ops.size() == 4) ok = src(in.ops[2]) && src(in.ops[3]);
    else if (in.op == kOr && in.ops.size() == 3) {
      if (IsImm(in.ops[2])) ok = (immAt(in.ops[2]) & bits) == 0 && src(in.ops[1]);
      else if (IsImm(in.ops[1])) ok = (immAt(in.ops[1]) & bits) == 0 && src(in.ops[2]);
    } else if (in.op == kAnd && in.ops.size() == 3) {
      if (IsImm(in.ops[2])) ok = (immAt(in.ops[2]) & bits) == bits && src(in.ops[1]);
      else if (IsImm(in.ops[1])) ok = (immAt(in.ops[1]) & bits) == bits && src(in.ops[2]);
    }
    if (!ok) return false;
    if (bl.Dominates(i, at)) return true;  // earlier definitions cannot reach past this one
  }
  return false;
}

struct SwayChain {
  int s = 0, m1 = 0, m2 = 0;   // region [s, m2]; the two selects
  int andAt = 0;               // the instruction that derived the 64 / 128 tests
  uint32_t freg = 0, fcomp = 0;  // the flags word
  int fAt = 0;
};

// A select pair `movc D, c64, X1, P` ... `movc D, c128, X2, D` and the straight-line region that feeds it.
inline bool MatchSwayChain(const Program& p, const std::vector<int>& depth, int m2, SwayChain* out, std::string* why) {
  const Instr& b = p.ins[m2];
  if (b.op != kMovc || b.ops.size() != 4 || depth[m2] != 0) return false;
  if (!IsTempMask(b.ops[0]) || !IsTempSrc(b.ops[1]) || !IsTempSrc(b.ops[3])) return false;
  // The second select passes the first select's result through when its test is zero; the two may live in
  // different components (the compiler repacks): the second reads components `tneed` of register `treg`.
  const uint32_t dmask = b.ops[0].mask, treg = b.ops[3].idx[0];
  uint32_t tneed = 0;
  for (uint32_t c = 0; c < 4; ++c)
    if ((dmask >> c) & 1) tneed |= 1u << SrcComp(b.ops[3], c);
  // the first select: the nearest earlier movc that writes those components
  int m1 = -1;
  for (int i = m2 - 1; i >= 0 && i > m2 - 40; --i) {
    const Instr& a = p.ins[i];
    if (IsFlow(a.op) || !a.parsed) return false;
    if (a.op == kMovc && a.ops.size() == 4 && IsTempMask(a.ops[0]) && a.ops[0].idx[0] == treg &&
        (a.ops[0].mask & tneed) != 0) {
      if ((a.ops[0].mask & tneed) != tneed) return false;
      m1 = i;
      break;
    }
  }
  if (m1 < 0) return false;
  const Instr& a = p.ins[m1];
  if (!IsTempSrc(a.ops[1]) || !IsTempSrc(a.ops[3])) return false;
  // one test component per select, replicated over the written components
  auto oneComp = [&](const Operand& o, uint32_t over, uint32_t* comp) {
    bool first = true;
    for (uint32_t c = 0; c < 4; ++c) {
      if (!((over >> c) & 1)) continue;
      if (first) *comp = SrcComp(o, c), first = false;
      else if (SrcComp(o, c) != *comp) return false;
    }
    return !first;
  };
  uint32_t c1 = 0, c2 = 0;
  if (!oneComp(a.ops[1], tneed, &c1) || !oneComp(b.ops[1], dmask, &c2)) return false;
  // both tests come from one `and X, flags, l(.. 64 .. 128 ..)` at depth 0
  const int d1 = LastDef(p, m1, a.ops[1].idx[0], c1, depth);
  const int d2 = LastDef(p, m2, b.ops[1].idx[0], c2, depth);
  if (d1 < 0 || d1 != d2) return false;
  const Instr& an = p.ins[d1];
  if (an.op != kAnd || an.ops.size() != 3 || !IsTempMask(an.ops[0]) || an.ops[0].idx[0] != a.ops[1].idx[0] ||
      b.ops[1].idx[0] != a.ops[1].idx[0] || !IsTempSrc(an.ops[1]) || !IsImm(an.ops[2]) || an.ops[2].ncomp != 4)
    return false;
  if (an.ops[2].imm[c1] != 64 || an.ops[2].imm[c2] != 128) return false;
  if (SrcComp(an.ops[1], c1) != SrcComp(an.ops[1], c2)) return false;
  // The region must hold a sincos: this is the sway chain, not some other select pair.
  // Region start: walk back from the first select over plain temp arithmetic, never past the `and`.
  int s = m1;
  bool sincos = false;
  for (int i = m2 - 1; i > d1; --i) {
    const Instr& in = p.ins[i];
    if (IsFlow(in.op) || !in.parsed || depth[i] != 0) break;
    const int nd = DestCount(in.op);
    bool ok = nd >= 1 && static_cast<int>(in.ops.size()) > nd;
    for (int k = 0; ok && k < nd; ++k) ok = IsTempMask(in.ops[k]) || in.ops[k].type == kNull;
    if (!ok) break;
    for (size_t k = nd; ok && k < in.ops.size(); ++k) {
      const uint32_t ty = in.ops[k].type;
      ok = ty == kTemp || ty == kImm32 || ty == kConstBuf;  // no resource reads, no inputs: nothing with an effect
      if (ty == kConstBuf && (in.ops[k].rel[0] || in.ops[k].rel[1])) ok = false;
    }
    if (!ok) break;
    if (in.op == kSincos) sincos = true;
    s = i;
  }
  (void)why;
  if (!sincos || s > m1) return false;
  out->s = s;
  out->m1 = m1;
  out->m2 = m2;
  out->andAt = d1;
  out->freg = an.ops[1].idx[0];
  out->fcomp = SrcComp(an.ops[1], c1);
  out->fAt = d1;
  return true;
}

// Is the region [c.s, c.m2] removable when both tests are zero? `inRegion` marks every wrapped region.
inline bool SwayRegionOk(const Program& p, const std::vector<int>& depth, const SwayChain& c,
                         const std::vector<char>& inRegion, std::string* why) {
  const int n = static_cast<int>(p.ins.size());
  const Instr& a = p.ins[c.m1];
  const Instr& b = p.ins[c.m2];
  const uint32_t treg = a.ops[0].idx[0];
  uint32_t tneed = 0;  // the components of the first select the second one passes through
  for (uint32_t ch = 0; ch < 4; ++ch)
    if ((b.ops[0].mask >> ch) & 1) tneed |= 1u << SrcComp(b.ops[3], ch);
  if (c.andAt >= c.s) return false;
  // The false source of the first select must hold at region start what it holds at the select.
  RegSet w;
  for (int i = c.s; i < c.m1; ++i) {
    RegSet rd;
    if (!TempUse(p.ins[i], &rd, &w)) return *why = "sway: unmodelled operand in the region", false;
  }
  uint32_t pread = 0;
  for (uint32_t ch = 0; ch < 4; ++ch)
    if ((tneed >> ch) & 1) pread |= 1u << SrcComp(a.ops[3], ch);
  if (w.Get(a.ops[3].idx[0]) & pread) return *why = "sway: the unswayed position is rewritten in the region", false;
  // Between the selects nothing else writes the destination (the second select passes it through).
  for (int i = c.m1 + 1; i < c.m2; ++i) {
    RegSet rd, wr;
    if (!TempUse(p.ins[i], &rd, &wr)) return *why = "sway: unmodelled operand in the region", false;
    if (wr.Get(treg) & tneed) return *why = "sway: the position is rewritten between the selects", false;
  }
  // Everything else the region writes must be dead after it, or read only inside a later wrapped region.
  RegSet live;
  for (int i = c.s; i <= c.m2; ++i) {
    RegSet rd;
    if (!TempUse(p.ins[i], &rd, &live)) return *why = "sway: unmodelled operand in the region", false;
  }
  live.Remove(b.ops[0].idx[0], b.ops[0].mask);
  // A write kills for the rest of its own block (and of the blocks nested in it); leaving a block, or passing
  // to its else side, brings back what was live at its entry. Inside a loop nothing is killed.
  std::vector<RegSet> saved;
  std::vector<char> savedLoop;
  int loops = 0;
  for (int i = c.m2 + 1; i < n; ++i) {
    const uint32_t op = p.ins[i].op;
    RegSet rd, wr;
    if (!TempUse(p.ins[i], &rd, &wr)) return *why = "sway: unmodelled operand after the region", false;
    if (inRegion[i]) continue;  // runs under the same tests: sees the stock values; may be skipped: kills nothing
    if (op == kElse || op == kCase || op == kDefault) {
      if (saved.empty()) return *why = "sway: unbalanced flow control", false;
      live = saved.back();
    } else if (op == kEndif || op == kEndswitch || op == kEndloop) {
      if (saved.empty()) return *why = "sway: unbalanced flow control", false;
      live = saved.back();
      if (savedLoop.back()) --loops;
      saved.pop_back();
      savedLoop.pop_back();
    }
    for (size_t wi = 0; wi < rd.w.size() && wi < live.w.size(); ++wi)
      if (rd.w[wi] & live.w[wi]) return *why = "sway: a region temporary is read later", false;
    if (op == kIf || op == kSwitch || op == kLoop) {
      saved.push_back(live);
      savedLoop.push_back(op == kLoop);
      if (op == kLoop) ++loops;
    }
    if (loops == 0)
      for (size_t wi = 0; wi < wr.w.size() && wi < live.w.size(); ++wi) live.w[wi] &= ~wr.w[wi];
  }
  (void)depth;
  return true;
}

inline bool ApplySway(Program& p, Result* r) {
  const std::vector<int> depth = Depths(p);
  const int n = static_cast<int>(p.ins.size());
  std::vector<SwayChain> chains;
  std::string why;
  for (int i = 0; i < n; ++i) {
    SwayChain c;
    if (MatchSwayChain(p, depth, i, &c, &why)) {
      if (!chains.empty() && c.s <= chains.back().m2) {
        r->note += "sway: chains overlap; ";
        return false;
      }
      chains.push_back(c);
    }
  }
  if (chains.empty()) return false;
  if (chains.size() > 4) return false;
  const int tdecl = FindTemps(p);
  if (tdecl < 0) return false;
  const uint32_t nt = p.ins[tdecl].tok[1];
  // Later chains must test the same flag bits as the first one (they read what the first region computed).
  const SwayChain& c0 = chains[0];
  const Blocks blocks = MakeBlocks(p);
  for (size_t k = 1; k < chains.size(); ++k) {
    const SwayChain& c = chains[k];
    if (!SameBits(p, blocks, c.andAt, c.freg, c.fcomp, c0.fAt, c0.freg, c0.fcomp, 0xc0)) {
      r->note += "sway: a later chain's flag bits are not the first chain's; ";
      return false;
    }
  }
  // Regions: as early as the straight-line walk allows; a start that keeps a value someone needs moves forward.
  for (size_t k = 0; k < chains.size(); ++k) {
    bool ok = false;
    for (; chains[k].s <= chains[k].m1; ++chains[k].s) {
      std::vector<char> inRegion(n, 0);
      for (const SwayChain& c : chains)
        for (int i = c.s; i <= c.m2; ++i) inRegion[i] = 1;
      why.clear();
      if (SwayRegionOk(p, depth, chains[k], inRegion, &why)) {
        ok = true;
        break;
      }
    }
    if (!ok) {
      r->note += why + "; ";
      return false;
    }
    bool sincos = false;
    for (int i = chains[k].s; i <= chains[k].m2; ++i) sincos = sincos || p.ins[i].op == kSincos;
    if (!sincos) {
      r->note += "sway: no sincos left in the region; ";
      return false;
    }
  }
  // A later region's final start decides what an earlier check exempted: check all again with the final regions.
  {
    std::vector<char> inRegion(n, 0);
    for (const SwayChain& c : chains)
      for (int i = c.s; i <= c.m2; ++i) inRegion[i] = 1;
    for (const SwayChain& c : chains)
      if (!SwayRegionOk(p, depth, c, inRegion, &why)) {
        r->note += why + "; ";
        return false;
      }
  }
  // Build: per chain  or rN.k, t64, t128 ; if_nz rN.k ; <region> ; else ; mov D, P ; endif
  std::vector<Instr> out;
  out.reserve(p.ins.size() + chains.size() * 5);
  size_t ci = 0;
  for (int i = 0; i < n; ++i) {
    if (ci < chains.size() && i == chains[ci].s) {
      const SwayChain& c = chains[ci];
      std::vector<uint32_t> v;
      PushTempDest(v, nt, 1u << ci);
      const std::vector<uint32_t> t1 = OperandTokens(p.ins[c.m1], p.ins[c.m1].ops[1]);
      const std::vector<uint32_t> t2 = OperandTokens(p.ins[c.m2], p.ins[c.m2].ops[1]);
      v.insert(v.end(), t1.begin(), t1.end());
      v.insert(v.end(), t2.begin(), t2.end());
      out.push_back(Make(kOr, 0, v));
      v.clear();
      PushTempSel(v, nt, static_cast<uint32_t>(ci));
      out.push_back(Make(kIf, kTestNz, v));
    }
    out.push_back(p.ins[i]);
    if (ci < chains.size() && i == chains[ci].m2) {
      const SwayChain& c = chains[ci];
      out.push_back(Make(kElse, 0, {}));
      // mov D2, P with the two selects' swizzles composed: D2[k] = first[swz2[k]] = P[swz1[swz2[k]]]
      const Instr& a = p.ins[c.m1];
      const Instr& b = p.ins[c.m2];
      std::vector<uint32_t> v = OperandTokens(b, b.ops[0]);
      uint32_t sw[4] = {}, fill = 0;
      for (uint32_t k = 0; k < 4; ++k)
        if ((b.ops[0].mask >> k) & 1) fill = sw[k] = SrcComp(a.ops[3], SrcComp(b.ops[3], k));
      for (uint32_t k = 0; k < 4; ++k)
        if (!((b.ops[0].mask >> k) & 1)) sw[k] = fill;
      v.push_back(0x00100006u | ((sw[0] | (sw[1] << 2) | (sw[2] << 4) | (sw[3] << 6)) << 4));
      v.push_back(a.ops[3].idx[0]);
      out.push_back(Make(kMov, 0, v));
      out.push_back(Make(kEndif, 0, {}));
      ++ci;
    }
  }
  p.ins.swap(out);
  p.ins[FindTemps(p)].tok[1] = nt + 1;
  r->swayChains = static_cast<int>(chains.size());
  return true;
}

// The unrolled instance search:  iadd W,-LO,HI ; ushr W,W,1 ; iadd MID,W,LO ; ld_structured V,MID,off,t ;
// ult C,vid,V ; movc (LO,HI), C, (LO,MID), (MID,HI)   repeated K times with identical tokens.
inline bool MatchProbe(const Instr* g, uint32_t* wReg, uint32_t* wComp) {
  if (g[0].op != kIadd || g[1].op != kUshr || g[2].op != kIadd || g[3].op != kLdStructured || g[4].op != kUlt ||
      g[5].op != kMovc)
    return false;
  for (int i = 0; i < 6; ++i)
    if (g[i].ops.size() != (i == 5 || i == 3 ? 4u : 3u)) return false;
  auto one = [](const Operand& o, uint32_t* reg, uint32_t* comp) {
    if (!IsTempMask(o)) return false;
    uint32_t m = o.mask, c = 0;
    if (m == 0 || (m & (m - 1))) return false;
    while (!((m >> c) & 1)) ++c;
    *reg = o.idx[0], *comp = c;
    return true;
  };
  auto src = [](const Operand& o, uint32_t reg, uint32_t comp, uint32_t mod) {
    return o.type == kTemp && o.ncomp == 4 && o.sel == 2 && o.dim == 1 && !o.rel[0] && o.idx[0] == reg &&
           o.swz[0] == comp && o.mod == mod;
  };
  uint32_t wr, wc, mr, mc, vr, vc, cr, cc;
  if (!one(g[0].ops[0], &wr, &wc)) return false;
  const Operand& lo0 = g[0].ops[1];
  const Operand& hi0 = g[0].ops[2];
  if (lo0.type != kTemp || lo0.sel != 2 || lo0.mod != 1 || hi0.type != kTemp || hi0.sel != 2 || hi0.mod != 0)
    return false;
  const uint32_t lr = lo0.idx[0], lc = lo0.swz[0], hr = hi0.idx[0], hc = hi0.swz[0];
  if (lr != hr || lc == hc) return false;
  uint32_t r1, c1;
  if (!one(g[1].ops[0], &r1, &c1) || r1 != wr || c1 != wc || !src(g[1].ops[1], wr, wc, 0) || !IsImm(g[1].ops[2]) ||
      g[1].ops[2].ncomp != 1 || g[1].ops[2].imm[0] != 1)
    return false;
  if (!one(g[2].ops[0], &mr, &mc) || !src(g[2].ops[1], wr, wc, 0) || !src(g[2].ops[2], lr, lc, 0)) return false;
  if ((mr == lr && (mc == lc || mc == hc))) return false;
  if (!one(g[3].ops[0], &vr, &vc) || !src(g[3].ops[1], mr, mc, 0) || !IsImm(g[3].ops[2]) ||
      g[3].ops[3].type != kResource)
    return false;
  if (vr == lr && (vc == lc || vc == hc)) return false;
  if (vr == mr && vc == mc) return false;
  if (!one(g[4].ops[0], &cr, &cc) || g[4].ops[1].type != kInput || !src(g[4].ops[2], vr, vc, 0)) return false;
  if ((cr == lr && (cc == lc || cc == hc)) || (cr == mr && cc == mc)) return false;
  const Operand& d = g[5].ops[0];
  if (!IsTempMask(d) || d.idx[0] != lr || d.mask != ((1u << lc) | (1u << hc))) return false;
  const Operand& cond = g[5].ops[1];
  const Operand& tr = g[5].ops[2];
  const Operand& fa = g[5].ops[3];
  if (!IsTempSrc(cond) || cond.idx[0] != cr || cond.swz[lc] != cc || cond.swz[hc] != cc) return false;
  if (!IsTempSrc(tr) || !IsTempSrc(fa)) return false;
  // true: (LO, HI) = (LO, MID); false: (LO, HI) = (MID, HI)
  if (!(tr.idx[0] == lr && tr.swz[lc] == lc) && !(mr == lr)) return false;
  auto is = [&](const Operand& o, uint32_t at, uint32_t reg, uint32_t comp) {
    return o.idx[0] == reg && o.swz[at] == comp;
  };
  if (mr != lr) return false;  // one operand carries both halves, so MID lives in the LO/HI register
  if (!is(tr, lc, lr, lc) || !is(tr, hc, mr, mc) || !is(fa, lc, mr, mc) || !is(fa, hc, hr, hc)) return false;
  *wReg = wr, *wComp = wc;
  return true;
}

inline bool ApplyProbes(Program& p, Result* r) {
  const std::vector<int> depth = Depths(p);
  const int n = static_cast<int>(p.ins.size());
  int best = -1, bestK = 0;
  for (int i = 0; i + 12 <= n; ++i) {
    if (p.ins[i].op != kIadd || depth[i] != 0) continue;
    int k = 1;
    while (i + 6 * (k + 1) <= n) {
      bool same = true;
      for (int j = 0; j < 6 && same; ++j) same = SameTokens(p.ins[i + j], p.ins[i + 6 * k + j]);
      if (!same) break;
      ++k;
    }
    if (k >= 4 && k > bestK) best = i, bestK = k;
    if (k >= 4) i += 6 * k - 1;
  }
  if (best < 0) return false;
  for (int j = 0; j < 6; ++j)
    if (!p.ins[best + j].parsed || depth[best + j] != 0) return false;
  uint32_t wr = 0, wc = 0;
  if (!MatchProbe(&p.ins[best], &wr, &wc)) {
    r->note += "probes: the repeated group is not the search step; ";
    return false;
  }
  const int tdecl = FindTemps(p);
  if (tdecl < 0) return false;
  const uint32_t nt = p.ins[tdecl].tok[1];
  std::vector<Instr> out(p.ins.begin(), p.ins.begin() + best);
  std::vector<uint32_t> v;
  PushTempDest(v, nt, 1), PushImm1(v, static_cast<uint32_t>(bestK));
  out.push_back(Make(kMov, 0, v));
  out.push_back(Make(kLoop, 0, {}));
  out.push_back(p.ins[best]);
  v.clear();
  PushTempDest(v, nt, 2), PushImm1(v, 1), PushTempSel(v, wr, wc);
  out.push_back(Make(kUge, 0, v));  // settled = (1 >= hi - lo), before the probe
  for (int j = 1; j < 6; ++j) out.push_back(p.ins[best + j]);
  v.clear();
  PushTempDest(v, nt, 1), PushTempSel(v, nt, 0), PushImm1(v, 0xffffffffu);
  out.push_back(Make(kIadd, 0, v));
  v.clear();
  PushTempDest(v, nt, 4), PushTempSel(v, nt, 0), PushImm1(v, 0);
  out.push_back(Make(kIeq, 0, v));
  v.clear();
  PushTempDest(v, nt, 2), PushTempSel(v, nt, 1), PushTempSel(v, nt, 2);
  out.push_back(Make(kOr, 0, v));
  v.clear();
  PushTempSel(v, nt, 1);
  out.push_back(Make(kBreakc, kTestNz, v));
  out.push_back(Make(kEndloop, 0, {}));
  out.insert(out.end(), p.ins.begin() + best + 6 * bestK, p.ins.end());
  p.ins.swap(out);
  p.ins[FindTemps(p)].tok[1] = nt + 1;
  r->probesFolded = bestK;
  return true;
}

// ps: sample_b A,uv,t,s,l(0) ; and B,vF,l(8) ; ine B,B,l(0) ; lt A,A,l(0.5) ; and A,A,B ; discard_nz A ; ret
inline bool ApplyShadowTex(Program& p, Result* r) {
  if ((p.version >> 16) != 0) return false;  // pixel shaders only
  const int n = static_cast<int>(p.ins.size());
  if (n < 8) return false;
  const int i = n - 7;
  const Instr* g = &p.ins[i];
  if (g[0].op != kSampleB || g[1].op != kAnd || g[2].op != kIne || g[3].op != kLt || g[4].op != kAnd ||
      g[5].op != kDiscard || g[6].op != kRet)
    return false;
  const std::vector<int> depth = Depths(p);
  for (int j = 0; j < 7; ++j)
    if (depth[i + j] != 0 || !g[j].parsed) return false;
  auto one = [](const Operand& o, uint32_t* reg, uint32_t* comp) {
    if (!IsTempMask(o)) return false;
    uint32_t m = o.mask, c = 0;
    if (m == 0 || (m & (m - 1))) return false;
    while (!((m >> c) & 1)) ++c;
    *reg = o.idx[0], *comp = c;
    return true;
  };
  auto sel = [](const Operand& o, uint32_t reg, uint32_t comp) {
    return o.type == kTemp && o.ncomp == 4 && o.sel == 2 && o.dim == 1 && o.idx[0] == reg && o.swz[0] == comp &&
           o.mod == 0;
  };
  uint32_t ar, ac, br, bc, x, y;
  if (g[0].ops.size() != 5 || !one(g[0].ops[0], &ar, &ac) || g[0].ops[1].type != kInput) return false;
  if (g[1].ops.size() != 3 || !one(g[1].ops[0], &br, &bc) || g[1].ops[1].type != kInput ||
      g[1].ops[1].sel != 2 || !IsImm(g[1].ops[2]) || g[1].ops[2].ncomp != 1 || g[1].ops[2].imm[0] != 8)
    return false;
  if (ar == br && ac == bc) return false;
  if (g[2].ops.size() != 3 || !one(g[2].ops[0], &x, &y) || x != br || y != bc || !sel(g[2].ops[1], br, bc) ||
      !IsImm(g[2].ops[2]) || g[2].ops[2].imm[0] != 0)
    return false;
  if (g[3].ops.size() != 3 || !one(g[3].ops[0], &x, &y) || x != ar || y != ac || !sel(g[3].ops[1], ar, ac) ||
      !IsImm(g[3].ops[2]) || g[3].ops[2].ncomp != 1)
    return false;
  if (g[4].ops.size() != 3 || !one(g[4].ops[0], &x, &y) || x != ar || y != ac || !sel(g[4].ops[1], ar, ac) ||
      !sel(g[4].ops[2], br, bc))
    return false;
  if (g[5].ops.size() != 1 || !sel(g[5].ops[0], ar, ac) || !(g[5].ctl & kTestNz)) return false;
  // The flag input must be constant over the primitive: every pixel of a 2x2 block then takes the same side of
  // the branch, so the sample's implicit derivatives are the stock ones.
  const uint32_t freg = g[1].ops[1].idx[0];
  bool constant = false;
  for (const Instr& d : p.ins) {
    if (d.op != kDclInputPs || d.tok.size() != 3) continue;
    if (d.tok[2] == freg) constant = ((d.tok[0] >> 11) & 0xf) == 1;  // D3D10_SB_INTERPOLATION_CONSTANT
  }
  if (!constant) {
    r->note += "shadow texture: the flag input is not constant per primitive; ";
    return false;
  }
  std::vector<Instr> out(p.ins.begin(), p.ins.begin() + i);
  out.push_back(g[1]);  // and B, vF, l(8)
  std::vector<uint32_t> v;
  PushTempSel(v, br, bc);
  out.push_back(Make(kIf, kTestNz, v));
  out.push_back(g[0]);  // sample_b
  out.push_back(g[3]);  // lt A, A, l(0.5)
  out.push_back(g[5]);  // discard_nz A
  out.push_back(Make(kEndif, 0, {}));
  out.push_back(g[6]);
  p.ins.swap(out);
  return true;
}

// ---------------------------------------------------------------------------
// Container
// ---------------------------------------------------------------------------
inline uint32_t Rd32(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

struct Container {
  std::vector<std::pair<uint32_t, uint32_t>> chunks;  // offset, data size
  int code = -1;                                      // the SHDR / SHEX chunk
};

// Reads a container's code chunk into a program. False for anything that is not a well-formed DXBC shader.
inline bool Load(const uint8_t* data, size_t size, Program* p, Container* c) {
  if (size < 32 || memcmp(data, "DXBC", 4) != 0 || Rd32(data + 24) != size) return false;
  const uint32_t nch = Rd32(data + 28);
  if (nch == 0 || nch > 64 || 32 + 4ull * nch > size) return false;
  for (uint32_t i = 0; i < nch; ++i) {
    const uint32_t off = Rd32(data + 32 + 4 * i);
    if (off + 8ull > size) return false;
    const uint32_t sz = Rd32(data + off + 4);
    if (off + 8ull + sz > size) return false;
    c->chunks.emplace_back(off, sz);
    if (memcmp(data + off, "SHDR", 4) == 0 || memcmp(data + off, "SHEX", 4) == 0) {
      if (c->code >= 0) return false;
      c->code = static_cast<int>(i);
    }
  }
  if (c->code < 0 || c->chunks[c->code].second % 4 || c->chunks[c->code].second < 8) return false;
  std::vector<uint32_t> tok(c->chunks[c->code].second / 4);
  memcpy(tok.data(), data + c->chunks[c->code].first + 8, c->chunks[c->code].second);
  return ParseProgram(tok.data(), tok.size(), p);
}

// The container with its code chunk replaced by `p`: every other chunk byte for byte, new size, new checksum.
inline void Build(const uint8_t* data, const Container& c, const Program& p, std::vector<uint8_t>* out) {
  std::vector<uint32_t> nt = {p.version, 0};
  for (const Instr& in : p.ins) nt.insert(nt.end(), in.tok.begin(), in.tok.end());
  nt[1] = static_cast<uint32_t>(nt.size());
  const uint32_t nch = static_cast<uint32_t>(c.chunks.size());
  std::vector<uint8_t> o(32 + 4 * nch, 0);
  memcpy(o.data(), data, 32);
  for (uint32_t i = 0; i < nch; ++i) {
    const uint32_t off = static_cast<uint32_t>(o.size());
    memcpy(o.data() + 32 + 4 * i, &off, 4);
    if (static_cast<int>(i) == c.code) {
      const uint32_t sz = static_cast<uint32_t>(nt.size() * 4);
      o.insert(o.end(), data + c.chunks[i].first, data + c.chunks[i].first + 4);
      o.insert(o.end(), reinterpret_cast<const uint8_t*>(&sz), reinterpret_cast<const uint8_t*>(&sz) + 4);
      o.insert(o.end(), reinterpret_cast<const uint8_t*>(nt.data()),
               reinterpret_cast<const uint8_t*>(nt.data()) + sz);
    } else {
      o.insert(o.end(), data + c.chunks[i].first, data + c.chunks[i].first + 8 + c.chunks[i].second);
    }
  }
  const uint32_t total = static_cast<uint32_t>(o.size());
  memcpy(o.data() + 24, &total, 4);
  Checksum(o.data(), o.size(), o.data() + 4);
  out->swap(o);
}

struct SigElement {
  std::string name;
  uint32_t index = 0, sysValue = 0, compType = 0, reg = 0, mask = 0;  // compType 1 uint, 2 int, 3 float
};
// The elements of the input ("ISGN") or output ("OSGN") signature. False when the chunk is absent or not that form.
inline bool Signature(const uint8_t* data, size_t size, const char* fourcc, std::vector<SigElement>* out) {
  if (size < 32 || memcmp(data, "DXBC", 4) != 0 || Rd32(data + 24) != size) return false;
  const uint32_t nch = Rd32(data + 28);
  if (nch > 64 || 32 + 4ull * nch > size) return false;
  for (uint32_t i = 0; i < nch; ++i) {
    const uint32_t off = Rd32(data + 32 + 4 * i);
    if (off + 8ull > size || memcmp(data + off, fourcc, 4) != 0) continue;
    const uint32_t sz = Rd32(data + off + 4);
    const uint8_t* c = data + off + 8;
    if (off + 8ull + sz > size || sz < 8) return false;
    const uint32_t n = Rd32(c);
    if (n > 64 || 8 + 24ull * n > sz) return false;
    for (uint32_t k = 0; k < n; ++k) {
      const uint8_t* e = c + 8 + 24 * k;
      SigElement s;
      const uint32_t no = Rd32(e);
      if (no >= sz) return false;
      const char* nm = reinterpret_cast<const char*>(c + no);
      s.name.assign(nm, strnlen(nm, sz - no));
      s.index = Rd32(e + 4), s.sysValue = Rd32(e + 8), s.compType = Rd32(e + 12), s.reg = Rd32(e + 16);
      s.mask = e[20];
      out->push_back(s);
    }
    return true;
  }
  return false;
}

// Applies the wanted rewrites to a DXBC container. Returns true and fills `out` when at least one applied.
inline bool Rewrite(const uint8_t* data, size_t size, uint32_t want, std::vector<uint8_t>* out, Result* res) {
  *res = Result{};
  Program p;
  Container c;
  if (!Load(data, size, &p, &c)) return false;
  const uint32_t type = p.version >> 16;  // 0 pixel, 1 vertex
  if (type == 1) {
    if ((want & kProbes) && ApplyProbes(p, res)) res->applied |= kProbes;
    if ((want & kSway) && ApplySway(p, res)) res->applied |= kSway;
  } else if (type == 0) {
    if ((want & kShadowTex) && ApplyShadowTex(p, res)) res->applied |= kShadowTex;
  }
  if (!res->applied) return false;
  Build(data, c, p, out);
  return true;
}

// ---------------------------------------------------------------------------
// Ablations ([ShaderExactDev], shader_exact.h): NOT rewrites. They change the picture on purpose, to measure what
// one cost component of a shader family is worth. Never part of a shipped configuration.
//   kAbCull     vertex shader: every output zero (position w = 0: the primitive is clipped). Removes the vertex
//               work, the rasterisation and the pixel work of the draw; what stays is its submission.
//   kAbConstPs  pixel shader: a constant written to every output, no discard. Geometry and coverage as stock.
//   kAbVsPos    vertex shader: only the instructions SV_Position needs are kept (backward liveness over the
//               structured program), every other output is zero. Same positions.
// ---------------------------------------------------------------------------
enum Ablation : int { kAbNone = 0, kAbCull = 1, kAbConstPs = 2, kAbVsPos = 3 };

// Backward liveness over the structured program: which instructions SV_Position (output register `pos`) needs.
// if / else / endif and loops are followed (a loop until its live set settles; break and continue carry the
// loop's exit and entry sets); switch is not handled (false).
struct PosLiveness {
  const Program& p;
  std::vector<char>& keep;
  uint32_t pos;
  struct Loop {
    RegSet out, in;
  };
  std::vector<Loop> loops;
  static void Or(RegSet& a, const RegSet& b) {
    if (a.w.size() < b.w.size()) a.w.resize(b.w.size(), 0);
    for (size_t i = 0; i < b.w.size(); ++i) a.w[i] |= b.w[i];
  }
  static bool Same(const RegSet& a, const RegSet& b) {
    const size_t n = a.w.size() > b.w.size() ? a.w.size() : b.w.size();
    for (size_t i = 0; i < n; ++i)
      if ((i < a.w.size() ? a.w[i] : 0) != (i < b.w.size() ? b.w[i] : 0)) return false;
    return true;
  }
  // The opening instruction of the block that ends at `end` (endif / endloop), and the else between them (-1).
  bool Open(size_t end, size_t lo, size_t* open, long long* mid) const {
    int depth = 0;
    *mid = -1;
    for (size_t i = end; i-- > lo;) {
      const uint32_t op = p.ins[i].op;
      if (op == kEndif || op == kEndloop || op == kEndswitch) ++depth;
      else if (op == kIf || op == kLoop || op == kSwitch) {
        if (depth == 0) return *open = i, true;
        --depth;
      } else if (op == kElse && depth == 0) *mid = static_cast<long long>(i);
    }
    return false;
  }
  // Walks [lo, hi) backwards. `live`: in = live after the range, out = live before it.
  bool Walk(size_t lo, size_t hi, RegSet& live) {
    for (size_t i = hi; i-- > lo;) {
      const Instr& in = p.ins[i];
      const uint32_t op = in.op;
      RegSet rd, wr;
      if (!TempUse(in, &rd, &wr)) return false;
      if (op == kSwitch || op == kEndswitch || op == kCase || op == kDefault || op == kCall || op == kCallc || op == kLabel)
        return false;
      if (op == kEndif) {
        size_t open;
        long long mid;
        if (!Open(i, lo, &open, &mid) || p.ins[open].op != kIf) return false;
        RegSet a = live, b = live;
        if (!Walk(open + 1, mid >= 0 ? static_cast<size_t>(mid) : i, a)) return false;
        if (mid >= 0 && !Walk(static_cast<size_t>(mid) + 1, i, b)) return false;
        live = a;
        Or(live, b);
        RegSet crd, cwr;
        TempUse(p.ins[open], &crd, &cwr);
        Or(live, crd);
        keep[i] = keep[open] = 1;
        if (mid >= 0) keep[static_cast<size_t>(mid)] = 1;
        i = open;
        continue;
      }
      if (op == kEndloop) {
        size_t open;
        long long mid;
        if (!Open(i, lo, &open, &mid) || p.ins[open].op != kLoop) return false;
        loops.push_back({live, live});
        bool settled = false;
        for (int round = 0; round < 12 && !settled; ++round) {
          RegSet body = loops.back().in;  // the back edge: the body's end flows to its start
          Or(body, loops.back().out);
          if (!Walk(open + 1, i, body)) return false;
          settled = Same(body, loops.back().in);
          Or(loops.back().in, body);
        }
        if (!settled) return false;
        live = loops.back().in;
        Or(live, loops.back().out);
        loops.pop_back();
        keep[i] = keep[open] = 1;
        i = open;
        continue;
      }
      if (op == kBreak || op == kBreakc || op == kContinue || op == kContinuec) {
        if (loops.empty()) return false;
        Or(live, op == kBreak || op == kBreakc ? loops.back().out : loops.back().in);
        Or(live, rd);
        keep[i] = 1;
        continue;
      }
      const int nd = DestCount(op);
      if (nd == 0) {  // ret, retc, discard and the like
        Or(live, rd);
        keep[i] = 1;
        continue;
      }
      bool want = false;
      for (int k = 0; k < nd && k < static_cast<int>(in.ops.size()); ++k) {
        const Operand& o = in.ops[k];
        if (o.type == kOutput && o.dim == 1) want = want || o.idx[0] == pos;
        else if (o.type == kTemp) want = want || (live.Get(o.idx[0]) & o.mask) != 0;
        else if (o.type != kNull) return false;
      }
      if (!want) continue;
      keep[i] = 1;
      for (int k = 0; k < nd && k < static_cast<int>(in.ops.size()); ++k)
        if (in.ops[k].type == kTemp) live.Remove(in.ops[k].idx[0], in.ops[k].mask);
      Or(live, rd);
    }
    return true;
  }
};

inline bool Ablate(const uint8_t* data, size_t size, int mode, std::vector<uint8_t>* out, int* keptPercent = nullptr) {
  Program p;
  Container c;
  if (!Load(data, size, &p, &c)) return false;
  const uint32_t type = p.version >> 16;
  if ((mode == kAbConstPs) != (type == 0) || type > 1) return false;
  struct Out {
    std::vector<uint32_t> operand;
    uint32_t reg;
    bool position;
  };
  std::vector<Out> outs;
  size_t body = 0;
  for (size_t i = 0; i < p.ins.size(); ++i) {
    const Instr& in = p.ins[i];
    if (in.decl || in.op == kCustomData) {
      body = i + 1;
      if (in.op >= 101 && in.op <= 103) {
        int q = 1;
        Operand o;
        if (!ParseOperand(in.tok.data(), static_cast<int>(in.tok.size()), q, &o)) return false;
        if (o.type != kOutput || o.ncomp != 4 || o.sel != 0 || o.dim != 1) return false;  // depth and coverage outputs: not handled
        outs.push_back({std::vector<uint32_t>(in.tok.begin() + 1, in.tok.begin() + q), o.idx[0],
                        in.op == 103 && static_cast<int>(in.tok.size()) > q && in.tok[q] == 1});
      }
      continue;
    }
    if (in.tok.size() > 1 && !in.parsed) return false;
  }
  if (outs.empty()) {
    if (mode != kAbConstPs) return false;  // a depth-only pixel shader has nothing to write: it becomes `ret`
  }
  auto zero = [&](const Out& o, uint32_t bits) {
    std::vector<uint32_t> v = o.operand;
    v.push_back(0x00004002u);
    for (int k = 0; k < 4; ++k) v.push_back(bits);
    return Make(kMov, 0, v);
  };
  std::vector<Instr> nw(p.ins.begin(), p.ins.begin() + body);
  if (mode == kAbCull || mode == kAbConstPs) {
    for (const Out& o : outs) nw.push_back(zero(o, mode == kAbConstPs ? 0x3f000000u : 0u));
    nw.push_back(Make(kRet, 0, {}));
    if (keptPercent) *keptPercent = 0;
  } else if (mode == kAbVsPos) {
    int pos = -1;
    for (const Out& o : outs)
      if (o.position) pos = static_cast<int>(o.reg);
    if (pos < 0) return false;
    const size_t n = p.ins.size();
    std::vector<char> keep(n, 0);
    PosLiveness lv{p, keep, static_cast<uint32_t>(pos)};
    RegSet live;
    if (!lv.Walk(body, n, live)) return false;
    for (const Out& o : outs)
      if (!o.position) nw.push_back(zero(o, 0));
    size_t kept = 0;
    for (size_t i = body; i < n; ++i)
      if (keep[i]) nw.push_back(p.ins[i]), ++kept;
    if (keptPercent) *keptPercent = n > body ? static_cast<int>(100 * kept / (n - body)) : 0;
  } else {
    return false;
  }
  p.ins.swap(nw);
  Build(data, c, p, out);
  return true;
}

}  // namespace dxbcp
