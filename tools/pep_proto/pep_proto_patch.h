// Per-eye pass timing prototype (pep_proto.h): the generic vertex-shader clone, pure (no device, no hook), so the
// offline probe (artifacts\pepproto\offline) tests the very code DCS runs. DEVELOPMENT ONLY.
// Needs per_eye_pass.h (namespace pep) and <vector> / <stdint.h> / <string.h> before it.
#pragma once

namespace pepp {

// ---------------------------------------------------------------------------
// The generic vertex-shader clone: a second position as an affine map of the shader's own clip position
// ---------------------------------------------------------------------------
enum CloneWhy : int { kCwOk, kCwContainer, kCwCode, kCwSig, kCwDest, kCwSlot, kCwNvapi, kCwNoBytes, kCwCount };
inline const char* CloneWhyName(int w) {
  static const char* const n[kCwCount] = {"cloned", "container", "code", "signature", "position dest", "no slot",
                                          "NvAPI create", "no bytes"};
  return w >= 0 && w < kCwCount ? n[w] : "?";
}
// Every instruction that writes o<pos> is repeated on a temp T; before each ret / retc:
//   mul T2.xy, T.wwww, cb<slot>[0].zwzz ; mad o<pos2>.xy, T.xyxx, cb<slot>[0].xyxx, T2.xyxx ; mov o<pos2>.zw, T.zw ;
//   mov o<mask>.x, l(0x00020001)   (view 0 -> viewport 0, view 1 -> viewport 1)
inline int PatchVsAffine(const uint8_t* blob, size_t size, std::vector<uint8_t>& outBlob, uint32_t* slotOut) {
  using namespace pep;
  std::vector<Chunk> chunks;
  if (!ParseContainer(blob, size, chunks)) return kCwContainer;
  int shex = -1, osgn = -1;
  for (size_t i = 0; i < chunks.size(); ++i) {
    if (chunks[i].fourcc == FourCc('S', 'H', 'D', 'R') || chunks[i].fourcc == FourCc('S', 'H', 'E', 'X')) shex = static_cast<int>(i);
    if (chunks[i].fourcc == FourCc('O', 'S', 'G', 'N')) osgn = static_cast<int>(i);
  }
  if (shex < 0) return kCwCode;
  Code c;
  if (ReadCode(blob + chunks[shex].off, chunks[shex].size, c) != kPwOk) return kCwCode;
  if (osgn < 0) return kCwSig;
  PatchOpts opts;
  const Sig sig = ReadOsgn(blob + chunks[osgn].off, chunks[osgn].size, opts);
  if (!sig.ok) return kCwSig;
  const uint32_t maxOut = c.maxOut > sig.maxReg ? c.maxOut : sig.maxReg;
  if (maxOut + 2 > 31) return kCwSlot;
  const uint32_t pos2 = maxOut + 1, mask = maxOut + 2;
  uint32_t slot = 13;
  while (slot <= 13 && (c.cbSlots >> slot & 1)) --slot;  // wraps past 0 when none is free
  if (slot > 13) return kCwSlot;
  const uint32_t T = c.temps, T2 = c.temps + 1, temps = c.temps + 2;
  const uint32_t epi[] = {
      0x08000038, 0x00100032, T2, 0x00100ff6, T, 0x00208ae6, slot, 0,                    // mul T2.xy, T.wwww, cb[0].zwzz
      0x0a000032, 0x00102032, pos2, 0x00100046, T, 0x00208046, slot, 0, 0x00100046, T2,  // mad o2.xy, T.xyxx, cb.xyxx, T2.xyxx
      0x05000036, 0x001020c2, pos2, 0x00100e46, T,                                       // mov o2.zw, T.xyzw
      0x05000036, 0x00102012, mask, 0x00004001, 0x00020001,                              // mov omask.x, l(0x00020001)
  };
  std::vector<uint32_t> out;
  out.reserve(c.tok.size() + 64);
  out.push_back(c.tok[0]);
  out.push_back(0);
  int twins = 0;
  for (size_t k = 0; k < c.ins.size(); ++k) {
    const Ins& i = c.ins[k];
    const uint32_t* t = c.tok.data() + i.pos;
    if (k == c.firstCode) {
      const uint32_t dcl[] = {
          0x04000059, 0x00208e46, slot, 1,  // dcl_constantbuffer cb<slot>[1], immediateIndexed
          0x03000065, 0x001020f2, pos2,     // dcl_output o<pos2>.xyzw
          0x03000065, 0x00102012, mask,     // dcl_output o<mask>.x
      };
      out.insert(out.end(), dcl, dcl + sizeof(dcl) / sizeof(dcl[0]));
      if (c.dclTemps < 0) out.push_back(0x02000068), out.push_back(temps);
    }
    if (k >= c.firstCode && (i.op == kOpRet || i.op == kOpRetc)) out.insert(out.end(), epi, epi + sizeof(epi) / sizeof(epi[0]));
    const size_t at = out.size();
    out.insert(out.end(), c.tok.begin() + i.pos, c.tok.begin() + i.pos + i.len);
    if (static_cast<int>(k) == c.dclTemps) out[at + 1] = temps;
    if (k < c.firstCode) continue;
    const int dests = DestCount(i.op);
    if (dests <= 0) continue;
    Opnd o;
    int idx = 0;
    bool first = false;
    uint32_t firstAt = 0;
    for (uint32_t p = i.first; p < i.len && idx < dests; p += o.len, ++idx) {
      if (!DecodeOperand(t + p, i.len - p, o)) return kCwCode;
      if (o.type == kOtOutput && o.dim == 1 && o.rep[0] == 0 && t[p + o.imm[0]] == sig.posReg) {
        if (idx != 0) return kCwDest;
        first = true, firstAt = p;
      }
    }
    if (!first) continue;
    // The twin: the same instruction writing T (operand type output -> temp, the register index -> T).
    std::vector<uint32_t> tw(t, t + i.len);
    if (!DecodeOperand(tw.data() + firstAt, i.len - firstAt, o)) return kCwCode;
    tw[firstAt] &= ~(0xffu << 12);  // type 0 = temp
    tw[firstAt + o.imm[0]] = T;
    out.insert(out.end(), tw.begin(), tw.end());
    ++twins;
  }
  if (!twins) return kCwDest;
  out[1] = static_cast<uint32_t>(out.size());
  std::vector<ChunkData> cd(chunks.size());
  for (size_t i = 0; i < chunks.size(); ++i) {
    cd[i].fourcc = chunks[i].fourcc;
    if (static_cast<int>(i) == shex) {
      cd[i].data.resize(out.size() * 4);
      memcpy(cd[i].data.data(), out.data(), cd[i].data.size());
    } else if (static_cast<int>(i) == osgn) {
      cd[i].data = AppendOsgn(blob + chunks[i].off, chunks[i].size, sig.count, pos2, mask, opts);
    } else {
      cd[i].data.assign(blob + chunks[i].off, blob + chunks[i].off + chunks[i].size);
    }
  }
  outBlob = BuildContainer(cd);
  if (slotOut) *slotOut = slot;
  return kCwOk;
}

// Per eye: (a.x, a.y, b.x, b.y). Census 2026-11-17 (artifacts\gpu-review\pep\pairs, every scene, both eyes): periphery
// P x = (0.78074, 0, cx, 0), focus (2.60248, 0, cx, 0); y 0.79064 / 2.63548; cx L -0.193 / -0.109, R +0.195 / +0.109.
// a = s_f / s_p, b = c_f - a c_p.
constexpr float kAffine[2][4] = {{3.33333f, 3.33335f, 0.53552f, 0.0016f}, {3.33333f, 3.33335f, -0.53945f, 0.0016f}};

}  // namespace pepp
