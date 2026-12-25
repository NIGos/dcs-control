// CAS Sample
//
// Copyright(c) 2019 Advanced Micro Devices, Inc.All rights reserved.
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

cbuffer cb : register(b0) {
    uint4 const0;
    uint4 const1;
    // DCSVR: x the round shape exponent (0: off), y the margin in texels, zw the focus view size.
    float4 dcsvrSkip;
    // DCSVR sharpen taper: x the edge band width in focus radii (0: off), y the shape exponent (0: rectangle).
    float4 dcsvrTaper;
};

Texture2D InputTexture : register(t0);
RWTexture2D<float4> OutputTexture : register(u0);

#define A_GPU 1
#define A_HLSL 1

#if CAS_SAMPLE_FP16

#define A_HALF 1
#define CAS_PACKED_ONLY 1

#endif

#include "ffx_a.h"

#if CAS_SAMPLE_FP16

AH3 CasLoadH(ASW2 p) {
    return InputTexture.Load(ASU3(p, 0)).rgb;
}

// Lets you transform input from the load into a linear color space between 0 and 1. See ffx_cas.h
// In this case, our input is already linear and between 0 and 1
void CasInputH(inout AH2 r, inout AH2 g, inout AH2 b) {
}

#else

AF3 CasLoad(ASU2 p) {
    return InputTexture.Load(int3(p, 0)).rgb;
}

// Lets you transform input from the load into a linear color space between 0 and 1. See ffx_cas.h
// In this case, our input is already linear and between 0 and 1
void CasInput(inout AF1 r, inout AF1 g, inout AF1 b) {
}

#endif

#include "ffx_cas.h"

// DCSVR sharpen taper: inside the edge band the sharpening fades out as the composition fades the focus view out.
float3 DcsvrTaper(float3 c, uint2 gxy) {
    if (dcsvrTaper.x <= 0) {
        return c;
    }
    float2 e = abs((float2(gxy) + 0.5) / dcsvrSkip.zw * 2.0 - 1.0);
    float r = dcsvrTaper.y >= 1 ? pow(pow(e.x, dcsvrTaper.y) + pow(e.y, dcsvrTaper.y), 1.0 / dcsvrTaper.y) : max(e.x, e.y);
    float w = 1 - smoothstep(1 - dcsvrTaper.x, 1, r);
    [branch] if (w >= 1) {
        return c;
    }
    return lerp(InputTexture.Load(int3(gxy, 0)).rgb, c, w);
}

[numthreads(WIDTH, HEIGHT, DEPTH)]
void main(uint3 LocalThreadId : SV_GroupThreadID, uint3 WorkGroupId : SV_GroupID) {
    // Do remapping of local xy in workgroup for a more PS-like swizzle pattern.
    AU2 gxy = ARmp8x8(LocalThreadId.x) + AU2(WorkGroupId.x << 4u, WorkGroupId.y << 4u);
    if (dcsvrSkip.x >= 1) {
        // The tile's texel nearest the centre, in the composition's normalized coordinates.
        float2 size = dcsvrSkip.zw;
        float2 tileMin = float2(WorkGroupId.xy) * 16.0;
        float2 nearest = clamp(size * 0.5, tileMin, tileMin + 16.0);
        float2 e = abs(nearest / size * 2.0 - 1.0);
        float r = pow(pow(e.x, dcsvrSkip.x) + pow(e.y, dcsvrSkip.x), 1.0 / dcsvrSkip.x);
        if (r >= 1.0 + 2.0 * dcsvrSkip.y / min(size.x, size.y)) {
            return;
        }
    }

    bool sharpenOnly;
#if CAS_SAMPLE_SHARPEN_ONLY
    sharpenOnly = true;
#else
    sharpenOnly = false;
#endif

#if CAS_SAMPLE_FP16

    // Filter.
    AH4 c0, c1;
    AH2 cR, cG, cB;

    CasFilterH(cR, cG, cB, gxy, const0, const1, sharpenOnly);
    CasDepack(c0, c1, cR, cG, cB);
    OutputTexture[ASU2(gxy)] = AF4(c0);
    OutputTexture[ASU2(gxy) + ASU2(8, 0)] = AF4(c1);
    gxy.y += 8u;

    CasFilterH(cR, cG, cB, gxy, const0, const1, sharpenOnly);
    CasDepack(c0, c1, cR, cG, cB);
    OutputTexture[ASU2(gxy)] = AF4(c0);
    OutputTexture[ASU2(gxy) + ASU2(8, 0)] = AF4(c1);

#else

    // Filter.
    AF3 c;

    CasFilter(c.r, c.g, c.b, gxy, const0, const1, sharpenOnly);
    OutputTexture[ASU2(gxy)] = AF4(DcsvrTaper(c, gxy), 1);
    gxy.x += 8u;

    CasFilter(c.r, c.g, c.b, gxy, const0, const1, sharpenOnly);
    OutputTexture[ASU2(gxy)] = AF4(DcsvrTaper(c, gxy), 1);
    gxy.y += 8u;

    CasFilter(c.r, c.g, c.b, gxy, const0, const1, sharpenOnly);
    OutputTexture[ASU2(gxy)] = AF4(DcsvrTaper(c, gxy), 1);
    gxy.x -= 8u;

    CasFilter(c.r, c.g, c.b, gxy, const0, const1, sharpenOnly);
    OutputTexture[ASU2(gxy)] = AF4(DcsvrTaper(c, gxy), 1);

#endif
}