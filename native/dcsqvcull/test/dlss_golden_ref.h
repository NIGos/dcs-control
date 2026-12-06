// The DLSS tests' golden hashes (dlss_golden.h): the reference every run is compared with. Output hashes (what the
// repair, the injection and the mask replays leave on WARP) must match; a mismatch fails the run. The compiled
// shaders' hashes (blob.*) are compared only with QV_DLSS_GOLDEN_BLOBS=1: a d3dcompiler update changes them without a
// change of behaviour. A change that is meant to change an output updates its row here, and says so in its commit.
#pragma once
#include <cstdint>

namespace dlssgold {

struct Ref {
  const char* name;
  uint64_t hash, bytes;
};
inline constexpr Ref kRefs[] = {
    {"bench.emittergate", 0x83ae61bfb8ca4a80ull, 614456ull},
    {"bench.inject", 0x47ed6e6941ebabe3ull, 163896ull},
    {"bench.movingbox", 0xd14873375937997aull, 1392776ull},
    {"bench.replay", 0x534ed332953e2453ull, 20496ull},
    {"bench.static", 0x9d5566ada4f55603ull, 2482424ull},
    {"bench.subpixel", 0x9d5566ada4f55603ull, 2482424ull},
    {"blob.age", 0x9589dd7adb903df6ull, 15836ull},
    // blob.blend* (REVIEW_R7 #9): the blend shader's source changed after these rows were first set (c18eb7d) in
    // 8318d2c (blend over the tile lists, indirect: blendList / t6 tiles) and 77b5736 (the indirect grid 2D, within
    // D3D11's 65535 groups a dimension; REVIEW_R1 #1), both with the same output bit for bit (their commits' WARP and
    // GPU checks); neither updated these rows, ce78971 refreshed them. Found by hashing kBlendShader and its DREP_*
    // prefixes at every commit of dlss_repair.h since c18eb7d (git log -S "blendList" / "65535" name the two).
    {"blob.blend", 0x32c47fe60b2a82edull, 38848ull},
    {"blob.blendIn", 0xcafbcaa21c77a334ull, 38784ull},
    {"blob.blendTone", 0x4929a7f866961c7cull, 53640ull},
    {"blob.blendToneIn", 0xe387b378e767c059ull, 53376ull},
    {"blob.fxDepthPs", 0x1c4b0af055758ee4ull, 540ull},
    {"blob.inject", 0xf6ff12771edcb123ull, 26016ull},
    {"blob.lmPs", 0x114f2aab0e1d514full, 532ull},
    {"blob.tone", 0x115d36faa8e6f158ull, 18676ull},
    {"blob.toneIn", 0x08a7483bce43aef7ull, 18696ull},
    {"cost.warp", 0x11bf5d00db16246eull, 1682690ull},
    {"parts.injwarp", 0x0b6197660bbc55caull, 188600ull},
    {"tone.copy.keyoff", 0x92ae88b157ba191cull, 1179712ull},
    {"tone.copy.plain", 0x92ae88b157ba191cull, 1179712ull},
    {"tone.copy.toned", 0x9345b8ba50b7ee43ull, 1179712ull},
    {"tone.inplace.keyoff", 0x92ae88b157ba191cull, 1179712ull},
    {"tone.inplace.plain", 0x92ae88b157ba191cull, 1179712ull},
    {"tone.inplace.toned", 0x9345b8ba50b7ee43ull, 1179712ull},
};

}  // namespace dlssgold
