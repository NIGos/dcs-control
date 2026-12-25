#pragma once
#include <cstdint>
namespace cheeky::foveated_dlss {
struct CodecConstants {
        std::uint32_t size[2];
        std::uint32_t source_size[2];
        std::uint32_t source_base[2];
        std::uint32_t proxy_size[2];
        float paper_white_scale;
        float transfer_strength;
        float color_strength;
        std::uint32_t hdr_mode;
        std::uint32_t region_base[2];
        std::uint32_t region_size[2];
        float foveation_width;
        float foveation_height;
        float foveation_roundness;
        float foveation_feather;
        std::uint32_t show_alignment_border;
        std::uint32_t mask_count, padding[2];
        float mask_bounds[4][4];
        float exposure_multiplier;  // DCS Control: pre-exposure / exposure scale
        std::uint32_t exposure_flags, exposure_padding[2];  // DCS Control: dcs_nr_exposure.hpp
    };
    static_assert(sizeof(CodecConstants) == 44U * sizeof(std::uint32_t));
inline constexpr char nr_codec_shader[] = R"(
Texture2D<float4> Source0 : register(t0);
Texture2D<float4> Source1 : register(t1);
Texture2D<float4> Source2 : register(t2);
RWTexture2D<float4> Output0 : register(u0);
RWTexture2D<float4> Output1 : register(u1);
// DCS Control: brightness match state (MatchMain writes it, DecodeMain reads it): words 0-2 the gain per channel,
// word 3 = 1 once valid. A new buffer is zero (not valid).
RWByteAddressBuffer MatchState : register(u2);
// DCS Control: the game's exposure (ExposureMain writes it, the others read it): word 0 the factor on paper white,
// word 1 = 1 once valid; byte 512 on the exposure texel as the game wrote it. A new buffer is zero (not valid).
RWByteAddressBuffer ExposureState : register(u3);

cbuffer CodecConstants : register(b0) {
    uint2 Size;
    uint2 SourceSize;
    uint2 SourceBase;
    uint2 ProxySize;
    float PaperWhiteScale;
    float TransferStrength;
    float ColorStrength;
    uint HdrMode;
    uint2 RegionBase;
    uint2 RegionSize;
    float FoveationWidth;
    float FoveationHeight;
    float FoveationRoundness;
    float FoveationFeather;
    uint ShowAlignmentBorder;
    uint MaskCount;
    uint MatchMode;   // DCS Control: 0 off, 1 brightness, 2 brightness per colour channel
    uint MatchFlags;  // DCS Control: bit 0 = NR history reset this frame (the match snaps)
    float4 MaskBounds[4];
    float ExposureMultiplier;  // DCS Control: pre-exposure / exposure scale
    uint ExposureFlags;        // DCS Control: bit 0 use the exposure; ExposureMain: 1 texel copied, 2 16-bit, 3 snap
    uint2 ExposurePadding;
};

float FoveationShapeDistance(float2 pixel) {
    if (MaskCount != 0) {
        const float2 uv = (pixel - float2(RegionBase) + 0.5) / max(float2(RegionSize), 1.0);
        float distance = 1e10;
        [unroll] for (uint i = 0; i < 4; ++i) if (i < MaskCount) {
            const float4 b = MaskBounds[i];
            const float2 p = abs(2.0 * uv - b.xy - b.zw) / max(b.zw - b.xy, 0.0001);
            distance = min(distance, lerp(max(p.x, p.y), length(p), saturate(FoveationRoundness)));
        }
        return distance;
    }
    const float2 centered =
        (pixel - float2(RegionBase) + 0.5) /
        (0.5 * max(float2(RegionSize), 1.0)) - 1.0;
    const float2 scaled = abs(centered);
    return lerp(
        max(scaled.x, scaled.y),
        length(scaled),
        saturate(FoveationRoundness)
    );
}

float Luminance(float3 color) {
    return dot(color, float3(0.2126, 0.7152, 0.0722));
}

float SrgbEncodeChannel(float value) {
    value = saturate(value);
    return value <= 0.0031308
        ? 12.92 * value
        : 1.055 * pow(value, 1.0 / 2.4) - 0.055;
}

float3 SrgbEncode(float3 color) {
    return float3(
        SrgbEncodeChannel(color.r),
        SrgbEncodeChannel(color.g),
        SrgbEncodeChannel(color.b)
    );
}

float SrgbDecodeChannel(float value) {
    value = saturate(value);
    return value <= 0.04045
        ? value / 12.92
        : pow((value + 0.055) / 1.055, 2.4);
}

float3 SrgbDecode(float3 color) {
    return float3(
        SrgbDecodeChannel(color.r),
        SrgbDecodeChannel(color.g),
        SrgbDecodeChannel(color.b)
    );
}

float4 LoadSource0Bilinear(float2 position, uint2 origin, uint2 dimensions) {
    const float2 base = floor(position);
    const float2 fraction = position - base;
    const int2 minimum = int2(origin);
    const int2 maximum = minimum + int2(dimensions) - 1;
    const int2 p00 = clamp(int2(base), minimum, maximum);
    const int2 p10 = clamp(int2(base) + int2(1, 0), minimum, maximum);
    const int2 p01 = clamp(int2(base) + int2(0, 1), minimum, maximum);
    const int2 p11 = clamp(int2(base) + int2(1, 1), minimum, maximum);
    float4 result = Source0.Load(int3(p00, 0));
    [branch] if (any(ProxySize != SourceSize)) {
        result = lerp(
            lerp(result, Source0.Load(int3(p10, 0)), fraction.x),
            lerp(Source0.Load(int3(p01, 0)), Source0.Load(int3(p11, 0)), fraction.x),
            fraction.y
        );
    }
    return result;
}

float4 LoadSource1Bilinear(float2 position, uint2 dimensions) {
    const float2 base = floor(position);
    const float2 fraction = position - base;
    const int2 maximum = int2(dimensions) - 1;
    const int2 p00 = clamp(int2(base), int2(0, 0), maximum);
    const int2 p10 = clamp(int2(base) + int2(1, 0), int2(0, 0), maximum);
    const int2 p01 = clamp(int2(base) + int2(0, 1), int2(0, 0), maximum);
    const int2 p11 = clamp(int2(base) + int2(1, 1), int2(0, 0), maximum);
    float4 result = Source1.Load(int3(p00, 0));
    [branch] if (any(ProxySize != RegionSize)) {
        result = lerp(
            lerp(result, Source1.Load(int3(p10, 0)), fraction.x),
            lerp(Source1.Load(int3(p01, 0)), Source1.Load(int3(p11, 0)), fraction.x),
            fraction.y
        );
    }
    return result;
}

float4 LoadSource2Bilinear(float2 position, uint2 dimensions) {
    const float2 base = floor(position);
    const float2 fraction = position - base;
    const int2 maximum = int2(dimensions) - 1;
    const int2 p00 = clamp(int2(base), int2(0, 0), maximum);
    const int2 p10 = clamp(int2(base) + int2(1, 0), int2(0, 0), maximum);
    const int2 p01 = clamp(int2(base) + int2(0, 1), int2(0, 0), maximum);
    const int2 p11 = clamp(int2(base) + int2(1, 1), int2(0, 0), maximum);
    float4 result = Source2.Load(int3(p00, 0));
    [branch] if (any(ProxySize != RegionSize)) {
        result = lerp(
            lerp(result, Source2.Load(int3(p10, 0)), fraction.x),
            lerp(Source2.Load(int3(p01, 0)), Source2.Load(int3(p11, 0)), fraction.x),
            fraction.y
        );
    }
    return result;
}

// DCS Control: paper white in the units of the game's colour, the same in every pass of a frame.
float DcsPaperWhite() {
    const float white = max(PaperWhiteScale, 0.0001);
    if ((ExposureFlags & 1U) == 0U) return white;
    const uint2 state = ExposureState.Load2(0);
    return state.y == 1U ? white * asfloat(state.x) : white;
}

float3 UpgradeToneMap(float3 original, float3 proxy, float3 neural) {
    // DCS Control: the original with the model's change, per channel, so a colour above paper white keeps its hue.
    const float3 below = neural * (original / max(proxy, 1.0e-20));  // proxy > original >= 0
    const float3 above = neural + (original - proxy);
    return lerp(original, original < proxy ? below : above, TransferStrength);
}

// DCS Control: the decode's processed colour of one pixel before its edge fade (shared with MatchMain, so the match
// measures exactly what the decode writes).
float3 DcsCodecProcessed(float3 original_rgb, float3 proxy_rgb, float3 neural_rgb) {
    if (HdrMode == 0) return lerp(original_rgb, neural_rgb, TransferStrength * ColorStrength);
    const float white = DcsPaperWhite();
    const float3 original = max(original_rgb / white, 0.0);
    const float3 upgraded = UpgradeToneMap(original, SrgbDecode(proxy_rgb), SrgbDecode(neural_rgb));
    return max(lerp(original, upgraded, ColorStrength) * white, 0.0);
}

float3 DcsMatchGain() {
    if (MatchMode == 0U) return float3(1.0, 1.0, 1.0);
    const uint4 state = MatchState.Load4(0);
    return state.w == 1U ? asfloat(state.xyz) : float3(1.0, 1.0, 1.0);
}

// The decode's edge-fade weight (0 outside the region).
float DcsFoveationWeight(float2 pixel) {
    if (any(pixel < float2(RegionBase)) || any(pixel >= float2(RegionBase + RegionSize))) return 0.0;
    const float distance_from_center = FoveationShapeDistance(pixel);
    const float normalized_feather = FoveationFeather /
        max(0.0001, min(FoveationWidth, FoveationHeight));
    return FoveationFeather <= 0.0
        ? (distance_from_center <= 1.0 ? 1.0 : 0.0)
        : 1.0 - smoothstep(max(0.0, 1.0 - normalized_feather), 1.0, distance_from_center);
}

static const uint DcsMatchGrid = 32U;    // samples per axis over the region, 4 per thread
static const float DcsMatchRate = 0.05;  // per evaluation: ~1 s to 90 % at 45 fps
static const float DcsMatchLimit = 0.1;  // the gain stays within 0.9..1.1
groupshared float4 DcsMatchSum[256];
groupshared float DcsMatchLevel[256];

// One group of 16x16 threads. Bound as the decode: t0 original, t1 proxy, t2 neural, u2 the state.
[numthreads(16, 16, 1)]
void MatchMain(uint3 thread_id : SV_GroupThreadID) {
    const float epsilon = 0.002 * (HdrMode != 0 ? DcsPaperWhite() : 1.0);
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);  // xyz: weighted log(input / output), w: weight
    float level = 0.0;                         // weighted input luminance
    [loop] for (uint j = 0U; j < DcsMatchGrid / 16U; ++j) {
        [loop] for (uint i = 0U; i < DcsMatchGrid / 16U; ++i) {
            const uint2 cell = thread_id.xy + uint2(i, j) * 16U;
            const uint2 pixel = min(uint2((float2(cell) + 0.5) * float2(Size) / float(DcsMatchGrid)),
                max(Size, uint2(1U, 1U)) - 1U);
            const float weight = DcsFoveationWeight(float2(pixel));
            if (weight <= 0.0) continue;
            const float4 original_sample = Source0.Load(int3(pixel, 0));
            const float2 proxy_position =
                (float2(pixel - RegionBase) + 0.5) * float2(ProxySize) / float2(RegionSize) - 0.5;
            const float3 output = max(DcsCodecProcessed(original_sample.rgb,
                LoadSource1Bilinear(proxy_position, ProxySize).rgb,
                LoadSource2Bilinear(proxy_position, ProxySize).rgb), 0.0);
            const float3 original = max(original_sample.rgb, 0.0);
            const float3 ratio = MatchMode == 2U
                ? log((original + epsilon) / (output + epsilon))
                : log((Luminance(original) + epsilon) / (Luminance(output) + epsilon)).xxx;
            sum += float4(weight * ratio, weight);
            level += weight * Luminance(original);
        }
    }
    const uint index = thread_id.y * 16U + thread_id.x;
    DcsMatchSum[index] = sum;
    DcsMatchLevel[index] = level;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint stride = 128U; stride > 0U; stride >>= 1U) {
        if (index < stride) {
            DcsMatchSum[index] += DcsMatchSum[index + stride];
            DcsMatchLevel[index] += DcsMatchLevel[index + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (index != 0U) return;
    const float4 total = DcsMatchSum[0];
    const uint4 state = MatchState.Load4(0);
    const bool valid = state.w == 1U;
    // Nothing to measure (no weighted sample, a black frame): keep the gain; a first measurement snaps.
    if (total.w < 1.0 || DcsMatchLevel[0] < epsilon * total.w) return;
    const float3 target = clamp(exp(total.xyz / total.w), 1.0 - DcsMatchLimit, 1.0 + DcsMatchLimit);
    const float3 gain = !valid || (MatchFlags & 1U) != 0U
        ? target : lerp(asfloat(state.xyz), target, DcsMatchRate);
    MatchState.Store4(0, uint4(asuint(gain), 1U));
}

static const float DcsExposureGlide = 1.02;  // the largest change per frame

// One thread, once a frame before the first encode.
[numthreads(1, 1, 1)]
void ExposureMain() {
    const uint2 state = ExposureState.Load2(0);
    const uint texel = ExposureState.Load(512);
    const float exposure = (ExposureFlags & 4U) != 0U ? f16tof32(texel & 0xFFFFU) : asfloat(texel);
    const bool usable = (ExposureFlags & 2U) != 0U && (asuint(exposure) & 0x7F800000U) != 0x7F800000U && exposure > 0.0;
    const bool snap = (ExposureFlags & 8U) != 0U || state.y != 1U;
    if (!usable) {
        if (snap) ExposureState.Store2(0, uint2(0U, 0U));
        return;
    }
    const float target = clamp(ExposureMultiplier / exposure, 1.0 / 1024.0, 1024.0);
    const float last = asfloat(state.x);
    ExposureState.Store2(0, uint2(asuint(snap ? target : clamp(target, last / DcsExposureGlide, last * DcsExposureGlide)), 1U));
}

[numthreads(16, 16, 1)]
void EncodeMain(uint3 dispatch_id : SV_DispatchThreadID) {
    if (all(dispatch_id.xy < Size)) {
        Output0[dispatch_id.xy] = Source0.Load(int3(SourceBase + dispatch_id.xy, 0));
    }
    if (all(dispatch_id.xy < ProxySize)) {
        const float2 source_position =
            float2(SourceBase) +
            (float2(dispatch_id.xy) + 0.5) * float2(SourceSize) /
            float2(ProxySize) - 0.5;
        const float4 proxy_source = LoadSource0Bilinear(
            source_position,
            SourceBase,
            SourceSize
        );
        const float3 linear_color = max(
            proxy_source.rgb / DcsPaperWhite(),
            0.0
        );
        const float3 encoded = HdrMode != 0 ? SrgbEncode(linear_color) : proxy_source.rgb;
        Output1[dispatch_id.xy] = float4(encoded, proxy_source.a);
    }
}

[numthreads(16, 16, 1)]
void BorderMain(uint3 dispatch_id : SV_DispatchThreadID) {
    if (any(dispatch_id.xy >= Size)) return;
    const float distance = FoveationShapeDistance(dispatch_id.xy);
    const float step = max(
        abs(FoveationShapeDistance(float2(dispatch_id.xy) + float2(1, 0)) - distance),
        abs(FoveationShapeDistance(float2(dispatch_id.xy) + float2(0, 1)) - distance));
    if (distance <= 1.0 && distance >= 1.0 - 5.0 * step)
        Output0[SourceBase + dispatch_id.xy] = float4(0, 1, 0, 1);
}

[numthreads(16, 16, 1)]
void DecodeMain(uint3 dispatch_id : SV_DispatchThreadID) {
    if (any(dispatch_id.xy >= Size)) return;
    const float4 original_sample = Source0.Load(int3(dispatch_id.xy, 0));
    const bool inside_region = all(dispatch_id.xy >= RegionBase) &&
        all(dispatch_id.xy < RegionBase + RegionSize);
    const float distance_from_center = FoveationShapeDistance(dispatch_id.xy);
    const float distance_per_pixel = max(
        abs(FoveationShapeDistance(float2(dispatch_id.xy) + float2(1.0, 0.0)) -
            distance_from_center),
        abs(FoveationShapeDistance(float2(dispatch_id.xy) + float2(0.0, 1.0)) -
            distance_from_center)
    );
    const bool alignment_border = ShowAlignmentBorder != 0U &&
        inside_region && distance_from_center <= 1.0 &&
        distance_from_center >= 1.0 - 5.0 * distance_per_pixel;
    if (alignment_border) {
        Output0[SourceBase + dispatch_id.xy] = float4(0.0, 1.0, 0.0, 1.0);
        return;
    }
    const float normalized_feather = FoveationFeather /
        max(0.0001, min(FoveationWidth, FoveationHeight));
    const float foveation_weight = FoveationFeather <= 0.0
        ? (distance_from_center <= 1.0 ? 1.0 : 0.0)
        : 1.0 - smoothstep(
            max(0.0, 1.0 - normalized_feather),
            1.0,
            distance_from_center
        );
    if (!inside_region || foveation_weight <= 0.0) {
        Output0[SourceBase + dispatch_id.xy] = original_sample;
        return;
    }
    const float2 proxy_position =
        (float2(dispatch_id.xy - RegionBase) + 0.5) * float2(ProxySize) /
        float2(RegionSize) - 0.5;
    const float4 proxy_sample = LoadSource1Bilinear(proxy_position, ProxySize);
    const float4 neural_sample = LoadSource2Bilinear(proxy_position, ProxySize);
    // DCS Control: the same arithmetic as before (DcsCodecProcessed), times the brightness match gain (1 when off).
    const float4 processed = float4(DcsCodecProcessed(original_sample.rgb, proxy_sample.rgb, neural_sample.rgb) *
        DcsMatchGain(), original_sample.a);
    Output0[SourceBase + dispatch_id.xy] = lerp(original_sample, processed, foveation_weight);
}
)";
}
