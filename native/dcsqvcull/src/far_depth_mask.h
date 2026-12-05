// DCS Control: Far depth's overlay mask, made by the engine instead of exporting the HDR pair (FarDepthOverlayMask).
//
// Quad Views' coverage pass (native/quadviews/dcsvr_coverage_cs.hlsl, CoverageMain) compares, per output pixel, the
// focus view's colour before the overlay passes with the colour after them and marks the field texels whose pixels
// changed. Exported as an HDR pair, that is one 2w x h RGBA16F texture per view and slot (~60 MB each at 1952x1928).
// MaskMain runs the same per-pixel test in the engine, on DCS's immediate context right after the post copy, and
// writes 1 / 0 into the right half of a 2w x h R8_UNORM texture whose left half stays 0. That texture is pushed as an
// ordinary sRGB-class pair (PRE_POST_OVERLAY, preOverlayFormat R8_UNORM): CoverageMain's sRGB path sees a change of
// 1.0 exactly where the mask is set and 0 elsewhere, so the coverage is the same texel for texel with no change on the
// Quad Views side (tests/depthwarp proves it on every fixture that builds a coverage). The HDR pair itself then lives
// in one scratch texture shared by both eyes (DCS draws them one after the other).
//
// The per-pixel test below must stay the same expression as OverlayChanged's in dcsvr_coverage_cs.hlsl.
// Self-contained: <cstdint> only (the HLSL is a string the engine compiles with D3DCompile, the test with its own).
#ifndef DCSVR_FAR_DEPTH_MASK_H
#define DCSVR_FAR_DEPTH_MASK_H

#include <cstdint>

namespace fdmask {

// b0 of MaskMain.
struct MaskConstants {
  float image[4];  // the post copy's offset x, y in its texture (Post), the compared size w, h (output pixels)
  float misc[4];   // as CoverageConstants::misc: x sRGB threshold, y 1 for HDR, z absolute, w relative part
  float out[4];    // x, y: where pixel (0, 0) lands in the mask texture (w, 0); z, w unused
};
static_assert(sizeof(MaskConstants) == 48, "MaskConstants layout");

// The constants for a pair of w x h copies, post at (postX, postY), the mask written at (w, 0). hdr: the pair is a
// float HDR format (CoverageFormatIsHdr): the relative test with dcsvr::SetCoverageHdr's numbers; else the sRGB test
// with `threshold` (Quad Views' overlayThreshold).
inline MaskConstants MakeMaskConstants(uint32_t w, uint32_t h, uint32_t postX, uint32_t postY, bool hdr, float threshold) {
  MaskConstants k{};
  k.image[0] = static_cast<float>(postX);
  k.image[1] = static_cast<float>(postY);
  k.image[2] = static_cast<float>(w);
  k.image[3] = static_cast<float>(h);
  k.misc[0] = threshold;
  if (hdr) {
    k.misc[1] = 1.f;
    k.misc[2] = 1e-4f;
    k.misc[3] = 0.01f;
  }
  k.out[0] = static_cast<float>(w);
  return k;
}

// Quad Views' default overlayThreshold (dcsvr::DisparitySettings): only used for an sRGB pair; the engine makes masks
// of HDR pairs only, where it plays no part.
constexpr float kSrgbThreshold = 2.f / 255.f;

constexpr const char kMaskHlsl[] = R"HLSL(
cbuffer maskcb : register(b0) {
    float4 mImage;  // post offset x, y; compared size w, h
    float4 mMisc;   // x sRGB threshold; y 1 for HDR; z absolute, w relative part
    float4 mOut;    // x, y: the mask's (0, 0) in the output texture
};
Texture2D<float4> Pre : register(t0);
Texture2D<float4> Post : register(t1);
RWTexture2D<float> MaskOut : register(u0);

float3 DcsvrSrgbEncode(float3 v) {
    v = saturate(v);
    return v <= 0.0031308 ? 12.92 * v : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
}

[numthreads(16, 16, 1)]
void MaskMain(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= uint2(mImage.zw))) return;
    const int2 p = int2(id.xy);
    const float3 a = Pre.Load(int3(p, 0)).rgb;
    const float3 b = Post.Load(int3(p + int2(mImage.xy), 0)).rgb;
    bool changed = false;
    if (mMisc.y > 0.5) {
        const float3 d = abs(a - b);
        const bool3 over = d > mMisc.z + mMisc.w * max(abs(a), abs(b));
        changed = changed || (any(over) && all(d == d) && all(d < 1e30));
    } else {
        const float3 d = abs(DcsvrSrgbEncode(a) - DcsvrSrgbEncode(b));
        changed = changed || max(d.r, max(d.g, d.b)) > mMisc.x;
    }
    MaskOut[p + int2(mOut.xy)] = changed ? 1.0 : 0.0;
}
)HLSL";

}  // namespace fdmask

#endif  // DCSVR_FAR_DEPTH_MASK_H
