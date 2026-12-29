Texture2DArray<float4> PreviousFrame : register(t0);
Texture2DArray<float4> CurrentFrame : register(t1);
// DCS VR Control (0011): the frames' bilinear samples go through the texture
// unit (one filtered fetch instead of four loads and three lerps); the
// composition took 15 % less GPU time at 5424x5356 and the NVIDIA quality
// fixtures' error against the true intermediate frame was the same or lower.
SamplerState LinearClamp : register(s0);
Texture2D<int2> BackwardFlow : register(t2);
Texture2D<uint> FlowAuxiliary : register(t3);
Texture2D<int2> ForwardFlow : register(t4);
Texture2D<uint> ForwardAuxiliary : register(t5);
Texture2DArray<float2> GameMotionVectors : register(t6);
// DCS VR Control (0008): the runtime's visibility mask for the view being
// drawn, as clip-space positions of a triangle list (see
// D3D12FrameSynthesizer::set_visibility_mask), read by the vertex shader
// when SynthesisFlags bit 1 is set.
StructuredBuffer<float2> MaskVertices : register(t7);
// DCS VR Control (0010): the smooth cursor's templates (smooth_cursor.hlsl
// lays them out) and its state, of which the composition reads only the
// gate's record for this pair (CursorRegionVS, CursorCompositePS).
StructuredBuffer<uint> CursorTemplates : register(t8);
ByteAddressBuffer CursorState : register(t9);
// DCS Control (0031): the cockpit mask of this pair, resampled into the target
// view (cockpit_mask.hlsl): one texel per cell of the view's rectangle, slice
// ViewIndex, 1 where either real frame's mask covers it. Read only when
// SynthesisFlags bit 4 is set; a constant-0 1x1 texture otherwise.
// DCS Control (0034): two channels: x the mask (1 the cockpit the same-pixel
// rule may take, 0.875 the cockpit it may not: head translation), y how much
// the flow's confidence is lowered for the moving focus edge (0: none; a
// one-channel texture reads 0 there).
// DCS Control (0035): with XRFG_COCKPIT_DEPTH=1, four channels for a pair
// that binds the cockpit depth: z and w the current and the previous frame's
// cockpit depth along this view's axis per cell (cockpit_mask.hlsl).
#ifndef XRFG_COCKPIT_DEPTH
#define XRFG_COCKPIT_DEPTH 0
#endif
#if XRFG_COCKPIT_DEPTH
Texture2DArray<float4> CockpitMask : register(t10);
#else
Texture2DArray<float2> CockpitMask : register(t10);
#endif
RWTexture2D<float4> PackedColor : register(u0);
// The NVIDIA pack is compiled twice: once for BGRA8 inputs, and once with
// XRFG_NVIDIA_LUMA_INPUT for R8 inputs, which the engine takes as grayscale
// and which is a quarter of the bytes for the same flow - it matches on
// luma either way. The C++ side picks the pipeline by the format the driver
// accepted at creation.
#ifdef XRFG_NVIDIA_LUMA_INPUT
RWTexture2D<float> NvidiaPreviousColor : register(u1);
RWTexture2D<float> NvidiaCurrentColor : register(u2);
#else
RWTexture2D<float4> NvidiaPreviousColor : register(u1);
RWTexture2D<float4> NvidiaCurrentColor : register(u2);
#endif

struct CameraMapping {
    float4 TargetToSourceRotation;
    float4 SourceTangents;
    float4 TargetTangents;
    float4 SourceRect;
    float4 TargetRect;
};

cbuffer SynthesisParameters : register(b0) {
    uint Width;
    uint Height;
    uint ArraySize;
    uint PackedWidth;
    uint PackedHeight;
    uint PackedEyeStride;
    uint FlowWidth;
    uint FlowHeight;
    uint FlowBlockSize;
    uint ViewIndex;
    uint UseGameMotion;
    uint GameMotionPadding;
    float4 GameMotionRect;
    float2 GameMotionScale;
    float2 GameMotionJitterDelta;
    CameraMapping PreviousMappings[2];
    uint Slice;
    // Bit 0 is the repeated-capture flag. Bits 8-23 carry the synthetic's
    // position between the two captures in 1/65535ths - 0 at the previous
    // capture, 1 at the current. They share a slot because the root signature
    // is full: 62 constants plus two descriptor tables is the whole 64-DWORD
    // budget, leaving no room for a 63rd.
    uint SynthesisFlags;
};

uint repeated_capture_flag() {
    return SynthesisFlags & 1u;
}

// DCS Control (0104): the frame-generation quality options ([ofxr] keys,
// D3D12NvidiaOpticalFlowOptions::fg_quality), UseGameMotion bits 16-23 of the
// NVIDIA compositions (D3D12FrameSynthesizer::quality_bits): bits 16-20; no
// other pass sets them, and with none set every value below is as before.
// kQualityLinearInput is no key: the frames are read through an sRGB view
// (the periphery's or a composed swapchain: values in linear light), where a
// UNORM view (Quad Views' focus layer) reads the encoded values themselves.
static const uint kQualitySkyOcclusion = 1u << 16; // dcs_motion_sky_occlusion
static const uint kQualityLinearInput = 1u << 17;
static const uint kQualityEdgeChoice = 1u << 18;   // nvidia_edge_choice
static const uint kQualityMaskBand = 1u << 19;     // dcs_motion_mask_band
static const uint kQualityHudGuard = 1u << 20;     // dcs_motion_hud_guard
static const uint kQualityCover = 1u << 21;        // dcs_motion_cover (DCS Control 0130)

// DCS Control (0123): the quality options are compiled only into the
// compositions built with XRFG_FG_EXTRAS=1 (the "_extras" variants, which the
// synthesizer binds for a pair that has a quality bit). Without it every one
// of them is compiled out: in one shader their code, even never taken, cost
// 3X's composition about 30 % on hardware (validation round 08, 0.7.0 2073 us
// against 2721 us at 5424 px), so the compositions with every key off are
// again 0.7.0's.
#ifndef XRFG_FG_EXTRAS
#define XRFG_FG_EXTRAS 0
#endif
// DCS Control (0130): the "_cover" twins of the compositions with DCS's MVs
// (XRFG_FG_EXTRAS=1 and XRFG_FG_COVER_ONLY=1): dcs_motion_cover's code alone
// (and the sRGB view's bit it reads with), every other option and the
// diagnosis records compiled out, for a pair whose only quality key is the
// cover (the pilot's profile without the other keys): the full _extras twin
// costs 3X's composition about 0.6 ms at 5424 px even with its keys off.
#ifndef XRFG_FG_COVER_ONLY
#define XRFG_FG_COVER_ONLY 0
#endif

bool quality_option(uint bit) {
#if XRFG_FG_EXTRAS && XRFG_FG_COVER_ONLY
    return (bit == kQualityCover || bit == kQualityLinearInput) && (UseGameMotion & bit) != 0u;
#elif XRFG_FG_EXTRAS
    return (UseGameMotion & bit) != 0u;
#else
    return false;
#endif
}

// The sRGB transfer function, and its inverse.
float3 quality_srgb_encode(float3 value) {
    float3 c = saturate(value);
    float3 high = 1.055 * pow(max(c, 1.0e-7), 1.0 / 2.4) - 0.055;
    return lerp(high, c * 12.92, float3(c <= 0.0031308));
}

float3 quality_srgb_decode(float3 value) {
    float3 c = saturate(value);
    float3 high = pow((c + 0.055) / 1.055, 2.4);
    return lerp(high, c / 12.92, float3(c <= 0.04045));
}

float max3(float3 value) {
    return max(value.x, max(value.y, value.z));
}

// The encoded values, whichever way the image is read.
float3 quality_encoded_rgb(float3 value) {
    return quality_option(kQualityLinearInput) ? quality_srgb_encode(value) : value;
}

// Linear light, whichever way the image is read.
float3 quality_linear_rgb(float3 value) {
    return quality_option(kQualityLinearInput) ? value : quality_srgb_decode(value);
}

// DCS Control (0104): dcs_motion_hud_guard. On the sky (the gather's class,
// not the scatter's), the MV path's colour checks (the two samples' agreement
// and 0057's still-content guard) on encoded values where the image is read
// linear (an sRGB view), as they already are on a UNORM one: in linear light a
// HUD stroke or a dark object over the night sky differs from it by less than
// the 16/255 the checks start at, the MVs take it, and the sky's vector smears
// it. Elsewhere (and on a UNORM view, or with the key off) the same largest
// channel difference as rgb_error: on a surface the linear-light check is the
// one the thin-wire fixture was tuned with.
float quality_mv_check_error(float4 a, float4 b, bool sky) {
    return sky && quality_option(kQualityHudGuard)
        ? max3(abs(quality_encoded_rgb(a.rgb) - quality_encoded_rgb(b.rgb))) : max3(abs(a.rgb - b.rgb));
}

// How much two colours differ relative to the brighter (linear light, the
// largest channel's difference over the largest channel, a floor of 0.004
// for the black end): 1 for something against black, near 0 for one surface.
float quality_relative_error(float4 a, float4 b) {
    float3 la = quality_linear_rgb(a.rgb);
    float3 lb = quality_linear_rgb(b.rgb);
    float3 difference = abs(la - lb);
    float level = max(max(max(la.r, la.g), la.b), max(max(lb.r, lb.g), lb.b));
    return max(difference.r, max(difference.g, difference.b)) / max(level, 0.004);
}

// Foveated layers (`[ofxr] foveated_layers`): SynthesisFlags bit 3. The image
// is one projection layer of two (a periphery layer and a focus layer whose
// alpha is the focus edge's fade). That fade is a fixed function of the
// focus image's own pixels and the synthetic is in the current frame's (B's)
// camera, so its alpha is B's at the very pixel: never the previous frame's
// fade reprojected and blended like scene content. Colour is composed as
// without the flag. Without the flag nothing below changes a value.
bool foveated_alpha_flag() {
    return (SynthesisFlags & 8u) != 0u;
}

// Foveated layers (`[ofxr] foveated_uncovered_alpha`): SynthesisFlags bits
// 24-30, a ramp width in pixels, 0 = off; set only for the focus layer's
// swapchains and only with bit 3. After a gaze move the previous focus image
// (A) does not hold everything the current one (B) shows. A synthetic there
// is B alone: not interpolated, and shown with B's alpha over a periphery
// layer that IS interpolated, so in the fade the eye gets a held frame mixed
// into a moving one. With the width set, the alpha is B's times how well A
// covers the pixel: 0 where A has nothing to give, rising smoothly to 1 this
// many pixels inside A's edge, so the runtime shows the periphery layer
// there. "Covers" is asked twice: of the pixel's own direction (every path),
// and of the place the flow vector reads A at (synthesize_midpoint's `cover`:
// a pixel just inside A's edge whose content came from outside it is B alone
// just the same). Colour is never touched; alpha only where the ramp is
// below 1 (a factor of exactly 1 elsewhere).
uint foveated_uncovered_width() {
    return (SynthesisFlags >> 24) & 0x3fu; // DCS Control (0092): bit 30 is the next flag
}

// DCS Control (0092). SynthesisFlags bit 30: the focus layer's colour is
// premultiplied by its alpha (the layer has SOURCE_ALPHA without
// UNPREMULTIPLIED). foveated_alpha then brings the colour to the alpha it
// sets: the composed colour carries the alpha it was composed with, so it is
// scaled by new / composed alpha (where the composed alpha is about 0, the
// current frame's own pixel scaled the same way), and never left above it.
bool foveated_premultiplied_flag() {
    return (SynthesisFlags & 0x40000000u) != 0u;
}

// Round 6. SynthesisFlags bit 5 (`[ofxr] foveated_uncovered_exact`, with a
// width): the alpha follows the pixel's own cover alone, i.e. the exact
// geometry of the previous image carried through both head poses
// (foveated_cover); the cover of the place the flow vector reads the previous
// frame at is left out. That second cover follows vectors that are noise near
// the previous image's edge once the head has turned (measured in round 5:
// pixels up to 38 px inside the previous image losing alpha).
bool foveated_exact_flag() {
    return (SynthesisFlags & 32u) != 0u;
}

// Round 6. SynthesisFlags bit 31 (`[ofxr] foveated_uncovered_fill`): where
// the previous focus image does not hold what the current one shows, the
// synthetic is the CURRENT frame moved along a flow vector taken from inside
// the previous image (foveated_fill, below): interpolated in time, at the
// focus layer's own resolution, with the current frame's alpha. Set only for
// the focus layer's swapchains and only with bit 3.
bool foveated_fill_flag() {
    return (SynthesisFlags & 0x80000000u) != 0u;
}

// How well the previous frame covers `target_coordinate` (a coordinate of
// this view's image, as sample_previous_target takes it): 0 outside the
// previous image, 1 from the ramp's width inside its edge on.
float foveated_cover(float2 target_coordinate);

// Round 5 (the same key): how much of `pixel` the pair's cockpit mask calls
// cockpit, 0..1 (0 without a mask bound). The cockpit does not move with the
// world: where the previous focus image has nothing to give, the current
// frame alone IS the frame between (exact for a head that only turned), and
// the periphery layer would show the same instrument at a fifth of the
// resolution for the generated frame. So the ramp does not lower the alpha
// there. Bilinear over the mask's cells, so the alpha has no block edge.
// Defined after the cockpit mask's own functions.
float foveated_cockpit_keep(float2 pixel);

// `keep` (round 6): a floor under the ramp's factor, 0 for none: 1 where the
// pixel was filled from the current frame (foveated_fill) and needs no
// periphery layer under it.
float4 foveated_alpha(float2 position, float4 color, float cover, float keep) {
    [branch] if (foveated_alpha_flag()) {
        uint2 at = uint2(position);
        if (at.x < Width && at.y < Height && Slice < ArraySize) {
            float4 current = CurrentFrame.Load(int4(int2(at), int(Slice), 0));
            float composed = saturate(color.a); // DCS Control (0092)
            color.a = current.a;
            [branch] if (foveated_uncovered_width() != 0u) {
                float covered = min(saturate(cover), foveated_cover(float2(at)));
                [branch] if (covered < 1.0) {
                    covered = max(covered, max(saturate(keep), foveated_cockpit_keep(float2(at))));
                }
                color.a *= covered;
            }
            // DCS Control (0092): premultiplied colour follows the alpha.
            [branch] if (foveated_premultiplied_flag()) {
                const float kAlphaFloor = 1.0 / 512.0;
                color.rgb = composed > kAlphaFloor
                    ? color.rgb * (color.a / composed)
                    : (current.a > kAlphaFloor ? current.rgb * (color.a / current.a) : float3(0.0, 0.0, 0.0));
                color.rgb = min(color.rgb, color.aaa);
            }
        }
    }
    return color;
}

float4 foveated_alpha(float2 position, float4 color, float cover) {
    return foveated_alpha(position, color, cover, 0.0);
}

float4 foveated_alpha(float2 position, float4 color) {
    return foveated_alpha(position, color, 1.0);
}

// An unset field decodes to 0.5, which is the fixed midpoint this shader
// used before the layer began deriving it.
// DCS VR Control (0011): the 3X single pass sets the second synthetic's
// instant here before composing it.
static float g_synthesis_fraction = -1.0;

float synthesis_fraction() {
    uint packed = (SynthesisFlags >> 8) & 0xffffu;
    float fraction = packed == 0u ? 0.5 : float(packed) / 65535.0;
    return g_synthesis_fraction >= 0.0 ? g_synthesis_fraction : fraction;
}

float3 rotate_by_quaternion(float4 quaternion, float3 input_vector) {
    return input_vector + 2.0 * cross(
        quaternion.xyz,
        cross(quaternion.xyz, input_vector) + quaternion.w * input_vector);
}

struct MappedCoordinate {
    float2 coordinate;
    float valid;
    float padding;
};

MappedCoordinate map_target_to_source(
    float2 target_coordinate,
    CameraMapping mapping) {
    MappedCoordinate output;
    output.coordinate = float2(0.0, 0.0);
    output.valid = 0.0;
    output.padding = 0.0;
    float2 target_minimum = mapping.TargetRect.xy;
    float2 target_extent = mapping.TargetRect.zw;
    float2 target_maximum = target_minimum + target_extent - 1.0;
    bool target_inside =
        target_coordinate.x >= target_minimum.x &&
        target_coordinate.y >= target_minimum.y &&
        target_coordinate.x <= target_maximum.x &&
        target_coordinate.y <= target_maximum.y;

    float2 target_uv =
        (target_coordinate - target_minimum + 0.5) / target_extent;
    float2 target_tangent = float2(
        lerp(mapping.TargetTangents.x, mapping.TargetTangents.y, target_uv.x),
        lerp(mapping.TargetTangents.z, mapping.TargetTangents.w, target_uv.y));
    float3 target_ray = float3(target_tangent, -1.0);
    float3 source_ray = rotate_by_quaternion(
        mapping.TargetToSourceRotation,
        target_ray);
    bool source_in_front = source_ray.z < -1.0e-5;
    float inverse_depth = 1.0 / max(-source_ray.z, 1.0e-5);
    float2 source_tangent = source_ray.xy * inverse_depth;
    float source_width = mapping.SourceTangents.y - mapping.SourceTangents.x;
    float source_height = mapping.SourceTangents.w - mapping.SourceTangents.z;
    bool valid_fov = source_width > 1.0e-7 && abs(source_height) > 1.0e-7;
    source_width = max(source_width, 1.0e-7);
    source_height = source_height < 0.0
                        ? min(source_height, -1.0e-7)
                        : max(source_height, 1.0e-7);
    float2 source_uv = float2(
        (source_tangent.x - mapping.SourceTangents.x) / source_width,
        (source_tangent.y - mapping.SourceTangents.z) / source_height);
    float2 source_minimum = mapping.SourceRect.xy;
    float2 source_extent = mapping.SourceRect.zw;
    float2 source_maximum = source_minimum + source_extent;
    output.coordinate = source_minimum + source_uv * source_extent - 0.5;
    output.valid = target_inside && source_in_front && valid_fov &&
        output.coordinate.x >= source_minimum.x - 0.5 &&
        output.coordinate.y >= source_minimum.y - 0.5 &&
        output.coordinate.x <= source_maximum.x - 0.5 &&
        output.coordinate.y <= source_maximum.y - 0.5
            ? 1.0
            : 0.0;
    return output;
}

// Foveated layers (foveated_uncovered_alpha), declared above.
float foveated_cover(float2 target_coordinate) {
    CameraMapping mapping = PreviousMappings[ViewIndex];
    MappedCoordinate mapped = map_target_to_source(target_coordinate, mapping);
    float cover = 0.0;
    if (mapped.valid >= 0.5) {
        // Pixels inside the previous image's rectangle, by the same bounds
        // map_target_to_source calls valid.
        float2 low = mapped.coordinate - (mapping.SourceRect.xy - 0.5);
        float2 high = mapping.SourceRect.xy + mapping.SourceRect.zw - 0.5 - mapped.coordinate;
        float inside = min(min(low.x, low.y), min(high.x, high.y));
        cover = smoothstep(0.0, float(max(foveated_uncovered_width(), 1u)), inside);
    }
    return cover;
}

MappedCoordinate map_source_to_target(
    float2 source_coordinate,
    CameraMapping mapping) {
    MappedCoordinate output;
    output.coordinate = float2(0.0, 0.0);
    output.valid = 0.0;
    output.padding = 0.0;
    float2 source_minimum = mapping.SourceRect.xy;
    float2 source_extent = mapping.SourceRect.zw;
    float2 source_maximum = source_minimum + source_extent - 1.0;
    bool source_inside =
        source_coordinate.x >= source_minimum.x &&
        source_coordinate.y >= source_minimum.y &&
        source_coordinate.x <= source_maximum.x &&
        source_coordinate.y <= source_maximum.y;

    float2 source_uv =
        (source_coordinate - source_minimum + 0.5) / source_extent;
    float2 source_tangent = float2(
        lerp(mapping.SourceTangents.x, mapping.SourceTangents.y, source_uv.x),
        lerp(mapping.SourceTangents.z, mapping.SourceTangents.w, source_uv.y));
    float3 source_ray = float3(source_tangent, -1.0);
    float4 source_to_target_rotation = float4(
        -mapping.TargetToSourceRotation.xyz,
        mapping.TargetToSourceRotation.w);
    float3 target_ray = rotate_by_quaternion(
        source_to_target_rotation,
        source_ray);
    bool target_in_front = target_ray.z < -1.0e-5;
    float inverse_depth = 1.0 / max(-target_ray.z, 1.0e-5);
    float2 target_tangent = target_ray.xy * inverse_depth;
    float target_width = mapping.TargetTangents.y - mapping.TargetTangents.x;
    float target_height = mapping.TargetTangents.w - mapping.TargetTangents.z;
    bool valid_fov = target_width > 1.0e-7 && abs(target_height) > 1.0e-7;
    target_width = max(target_width, 1.0e-7);
    target_height = target_height < 0.0
                        ? min(target_height, -1.0e-7)
                        : max(target_height, 1.0e-7);
    float2 target_uv = float2(
        (target_tangent.x - mapping.TargetTangents.x) / target_width,
        (target_tangent.y - mapping.TargetTangents.z) / target_height);
    float2 target_minimum = mapping.TargetRect.xy;
    float2 target_extent = mapping.TargetRect.zw;
    float2 target_maximum = target_minimum + target_extent;
    output.coordinate = target_minimum + target_uv * target_extent - 0.5;
    output.valid = source_inside && target_in_front && valid_fov &&
        output.coordinate.x >= target_minimum.x - 0.5 &&
        output.coordinate.y >= target_minimum.y - 0.5 &&
        output.coordinate.x <= target_maximum.x - 0.5 &&
        output.coordinate.y <= target_maximum.y - 0.5
            ? 1.0
            : 0.0;
    return output;
}

// DCS Control (0141): [ofxr] sharp_composition (foveated layers only; the
// synthesizer's kSharpCompositionBit, UseGameMotion bit 23, set in the
// compositions' constants and never in a pack's): the reads whose colour ends
// in the output (final_previous_target / final_current_target, below) take a
// Catmull-Rom instead of bilinear, so a vector that lands between pixels
// keeps the real frames' fine detail (offline, 133 real triplets: detail
// +6 to +9 points with the quality keys, error -5 % day, -1 % dusk, +1.4 %
// night; numpy model of check 3: +7.5 to +11). Five
// bilinear taps (the 4x4 kernel's corners left out, the weights
// renormalised: about the nine taps' sharpness), then every channel clamped
// to the four texels bilinear would have read (one Gather per channel at
// their shared corner), so no value leaves the source's own range: no halo,
// no ringing, and a premultiplied focus layer keeps colour within alpha.
// Compiled into the twins only (XRFG_FG_EXTRAS: _extras and _cover): the plain
// compositions are the same bytes as before (the branch alone, never taken,
// cost the composed 3X composition about 8 %).
static const uint kSharpComposition = 1u << 23;

float4 catmull_rom_sample(Texture2DArray<float4> image, float2 bounded, float2 size, uint slice) {
    float2 position = bounded + 0.5;
    float2 center = floor(position - 0.5) + 0.5;
    float2 f = position - center;
    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2;
    float2 o12 = w2 / max(w12, 1.0e-6);
    float2 t0 = (center - 1.0) / size;
    float2 t3 = (center + 2.0) / size;
    float2 t12 = (center + o12) / size;
    float s = float(slice);
    float wc = w12.x * w12.y, wl = w0.x * w12.y, wr = w3.x * w12.y, wt = w12.x * w0.y, wb = w12.x * w3.y;
    float4 r = image.SampleLevel(LinearClamp, float3(t12.x, t12.y, s), 0.0) * wc;
    r += image.SampleLevel(LinearClamp, float3(t0.x, t12.y, s), 0.0) * wl;
    r += image.SampleLevel(LinearClamp, float3(t3.x, t12.y, s), 0.0) * wr;
    r += image.SampleLevel(LinearClamp, float3(t12.x, t0.y, s), 0.0) * wt;
    r += image.SampleLevel(LinearClamp, float3(t12.x, t3.y, s), 0.0) * wb;
    r /= wc + wl + wr + wt + wb;
    // The four texels around `bounded` (floor and floor + 1 on each axis):
    // Gather at their shared corner, (floor(bounded) + 1) / size.
    float3 corner = float3((floor(bounded) + 1.0) / size, s);
    float4 red = image.GatherRed(LinearClamp, corner);
    float4 green = image.GatherGreen(LinearClamp, corner);
    float4 blue = image.GatherBlue(LinearClamp, corner);
    float4 alpha = image.GatherAlpha(LinearClamp, corner);
    float4 lo = float4(min(min(red.x, red.y), min(red.z, red.w)), min(min(green.x, green.y), min(green.z, green.w)),
        min(min(blue.x, blue.y), min(blue.z, blue.w)), min(min(alpha.x, alpha.y), min(alpha.z, alpha.w)));
    float4 hi = float4(max(max(red.x, red.y), max(red.z, red.w)), max(max(green.x, green.y), max(green.z, green.w)),
        max(max(blue.x, blue.y), max(blue.z, blue.w)), max(max(alpha.x, alpha.y), max(alpha.z, alpha.w)));
    return clamp(r, lo, hi);
}

float4 bilinear_previous_source(float2 coordinate, uint slice) {
    float2 size = float2(float(Width), float(Height));
    float2 bounded = clamp(coordinate, float2(0.0, 0.0), size - 1.0);
    return PreviousFrame.SampleLevel(LinearClamp, float3((bounded + 0.5) / size, float(slice)), 0.0);
}

float4 bilinear_current_source(float2 coordinate, uint slice) {
    float2 size = float2(float(Width), float(Height));
    float2 bounded = clamp(coordinate, float2(0.0, 0.0), size - 1.0);
    return CurrentFrame.SampleLevel(LinearClamp, float3((bounded + 0.5) / size, float(slice)), 0.0);
}

// The ratio the flow input was packed at, relative to the source image.
// One when the input is full resolution. Derived from the width alone and
// applied to both axes: the scale is uniform, and the packed height carries
// the stacked eyes on the FidelityFX path, so a height ratio would not
// describe it.
float2 flow_input_scale() {
    float ratio = min(
        1.0,
        float(PackedWidth) / max(float(Width), 1.0));
    return float2(ratio, ratio);
}

float2 flow_input_coordinate(float2 full_resolution_coordinate) {
    return (full_resolution_coordinate + 0.5) *
        flow_input_scale() - 0.5;
}

struct CameraSample {
    float4 color;
    float valid;
    float3 padding;
};

CameraSample sample_previous_target(
    float2 target_coordinate,
    uint slice,
    uint view_index) {
    CameraSample output;
    output.color = float4(0.0, 0.0, 0.0, 1.0);
    output.valid = 0.0;
    output.padding = float3(0.0, 0.0, 0.0);
    MappedCoordinate mapped = map_target_to_source(
        target_coordinate,
        PreviousMappings[view_index]);
    if (mapped.valid > 0.5) {
        output.color = bilinear_previous_source(mapped.coordinate, slice);
        output.valid = 1.0;
    }
    return output;
}

CameraSample sample_current_target(
    float2 target_coordinate,
    uint slice,
    uint view_index) {
    CameraSample output;
    output.color = float4(0.0, 0.0, 0.0, 1.0);
    output.valid = 0.0;
    output.padding = float3(0.0, 0.0, 0.0);
    float2 target_minimum = PreviousMappings[view_index].TargetRect.xy;
    float2 target_maximum = target_minimum +
        PreviousMappings[view_index].TargetRect.zw;
    bool valid = target_coordinate.x >= target_minimum.x - 0.5 &&
                 target_coordinate.y >= target_minimum.y - 0.5 &&
                 target_coordinate.x <= target_maximum.x - 0.5 &&
                 target_coordinate.y <= target_maximum.y - 0.5;
    if (valid) {
        output.color = bilinear_current_source(target_coordinate, slice);
        output.valid = 1.0;
    }
    return output;
}

// DCS Control (0141): the reads whose colour ends in the output (the two
// samples a composition cross-fades: along DCS's MV, along the flow, the
// cockpit's, the stable midpoint's previous frame) go through
// final_previous_target / final_current_target, sharp with the key; every
// other read (the still-content guard, the sky and cover checks, the fast
// checks, the foveated fill and periphery flow, the cursor) stays bilinear:
// Catmull-Rom on all of them cost twice as much for the same detail. A read
// at a whole pixel (the current frame at the pixel itself) is one texel
// either way and takes the bilinear tap. Without the twins (no
// XRFG_FG_EXTRAS) these are the bilinear reads themselves, so the plain
// compositions are the same source as before.
#if XRFG_FG_EXTRAS
float4 final_source(Texture2DArray<float4> image, float2 coordinate, uint slice) {
    float2 size = float2(float(Width), float(Height));
    float2 bounded = clamp(coordinate, float2(0.0, 0.0), size - 1.0);
    float4 value;
    [branch] if ((UseGameMotion & kSharpComposition) != 0u && any(bounded != floor(bounded))) {
        value = catmull_rom_sample(image, bounded, size, slice);
    } else {
        value = image.SampleLevel(LinearClamp, float3((bounded + 0.5) / size, float(slice)), 0.0);
    }
    return value;
}

CameraSample final_previous_target(float2 target_coordinate, uint slice, uint view_index) {
    CameraSample output = (CameraSample)0;
    output.color = float4(0.0, 0.0, 0.0, 1.0);
    MappedCoordinate mapped = map_target_to_source(target_coordinate, PreviousMappings[view_index]);
    if (mapped.valid > 0.5) {
        output.color = final_source(PreviousFrame, mapped.coordinate, slice);
        output.valid = 1.0;
    }
    return output;
}

CameraSample final_current_target(float2 target_coordinate, uint slice, uint view_index) {
    CameraSample output = (CameraSample)0;
    output.color = float4(0.0, 0.0, 0.0, 1.0);
    float2 target_minimum = PreviousMappings[view_index].TargetRect.xy;
    float2 target_maximum = target_minimum + PreviousMappings[view_index].TargetRect.zw;
    if (target_coordinate.x >= target_minimum.x - 0.5 && target_coordinate.y >= target_minimum.y - 0.5 &&
        target_coordinate.x <= target_maximum.x - 0.5 && target_coordinate.y <= target_maximum.y - 0.5) {
        output.color = final_source(CurrentFrame, target_coordinate, slice);
        output.valid = 1.0;
    }
    return output;
}
#else
#define final_previous_target sample_previous_target
#define final_current_target sample_current_target
#endif

// DCS Control (0260): UseGameMotion in the packs' own constants (no MVs and no
// quality bits there): what [ofxr] flow_input_fill asks of PackNvidiaFlowInput.
static const uint kPackFillUncovered = 1u;
// DCS Control (0261): and of PackFlowInput ([ofxr] flow_input_srgb), set only
// where the frames are read through an sRGB view: the encoded values, not
// linear light. The FidelityFX flow makes 8-bit luma of what it is given, with
// no perceptual curve of its own on this path, so in linear light a dark scene
// is a handful of codes.
static const uint kPackEncodeSrgb = 2u;

[numthreads(8, 8, 1)]
void PackFlowInput(uint3 thread_id : SV_DispatchThreadID) {
    if (thread_id.x >= PackedWidth || thread_id.y >= PackedHeight) {
        return;
    }

    float4 current_color = float4(0.0, 0.0, 0.0, 1.0);
    uint slice = thread_id.y / PackedEyeStride;
    uint local_y = thread_id.y - slice * PackedEyeStride;
    // A reduced input is resampled rather than point-sampled, so the flow
    // sees a filtered image instead of every fourth pixel.
    float2 input_scale = flow_input_scale();
    if (slice >= ArraySize) {
        PackedColor[thread_id.xy] = saturate(current_color);
        return;
    }
    if (PackedWidth < Width) {
        float2 source_coordinate =
            (float2(float(thread_id.x), float(local_y)) + 0.5) /
                max(input_scale, float2(1.0e-6, 1.0e-6)) - 0.5;
        if (source_coordinate.y < float(Height)) {
            current_color =
                bilinear_current_source(source_coordinate, slice);
        }
    } else if (thread_id.x < Width && local_y < Height) {
        current_color = CurrentFrame.Load(
            int4(int2(thread_id.x, local_y), int(slice), 0));
    }
    if ((UseGameMotion & kPackEncodeSrgb) != 0u) {
        current_color.rgb = quality_srgb_encode(current_color.rgb); // DCS Control (0261)
    }
    PackedColor[thread_id.xy] = saturate(current_color);
}

// The view whose target rectangle holds this pixel, for the pack, which runs
// per slice rather than per view. An array swapchain gives each view its own
// slice with the same rectangle, so among the views that contain the pixel
// the one on this slice wins; a double-wide has disjoint rectangles on one
// slice. 2 when no view claims the pixel.
uint pack_view_for_pixel(float2 target_coordinate, uint slice) {
    uint view = 2u;
    [unroll] for (uint v = 0; v < 2; ++v) {
        float4 rect = PreviousMappings[v].TargetRect;
        float2 minimum = rect.xy - 0.5;
        float2 maximum = rect.xy + rect.zw - 0.5;
        bool inside = rect.z > 0.0 && rect.w > 0.0 &&
            target_coordinate.x >= minimum.x && target_coordinate.y >= minimum.y &&
            target_coordinate.x <= maximum.x && target_coordinate.y <= maximum.y;
        if (inside && (view == 2u || v == slice)) {
            view = v;
        }
    }
    return view;
}

[numthreads(8, 8, 1)]
void PackNvidiaFlowInput(uint3 thread_id : SV_DispatchThreadID) {
    if (thread_id.x >= PackedWidth || thread_id.y >= PackedHeight) {
        return;
    }

    float4 previous_color = float4(0.0, 0.0, 0.0, 1.0);
    float4 current_color = float4(0.0, 0.0, 0.0, 1.0);
    uint slice = Slice;
    bool downscaled = PackedWidth < Width || PackedHeight < Height;
    // The previous frame reaches the engine warped into the current camera
    // through the OpenXR pose delta, so what it estimates is the residual
    // scene motion rather than the head rotation with the scene motion on
    // top. Head turns no longer exceed its search, its cost no longer reads
    // "large displacement" everywhere under rotation, and the previous
    // pair's vectors (temporal hints) stay small and correlated. The
    // composition reads the previous endpoint through the same mapping, so
    // the two agree by construction. Where this camera sees beyond the
    // previous frame the input is black; the composition already treats
    // those pixels as uncovered.
    // DCS Control (0260): or, with kPackFillUncovered, the current frame's
    // own pixel: a black rim is an edge of the image that is not in the world,
    // and the engine's blocks on it, whose vectors the composition reads up to
    // a block inside the covered part, match that edge instead of the scene.
    if (slice < ArraySize) {
        float2 target_coordinate = downscaled
            ? (float2(thread_id.xy) + 0.5) / flow_input_scale() - 0.5
            : float2(thread_id.xy);
        if (target_coordinate.x < float(Width) &&
            target_coordinate.y < float(Height)) {
            uint view_index = pack_view_for_pixel(target_coordinate, slice);
            bool uncovered = false; // DCS Control (0260)
            if (view_index < 2u) {
                CameraSample previous = sample_previous_target(
                    target_coordinate, slice, view_index);
                uncovered = previous.valid < 0.5;
                if (previous.valid >= 0.5) {
                    previous_color = previous.color;
                }
            } else {
                previous_color =
                    bilinear_previous_source(target_coordinate, slice);
            }
            current_color = downscaled
                ? bilinear_current_source(target_coordinate, slice)
                : CurrentFrame.Load(int4(int2(thread_id.xy), int(slice), 0));
            if ((UseGameMotion & kPackFillUncovered) != 0u && uncovered) {
                previous_color = current_color; // DCS Control (0260)
            }
        }
    }
#ifdef XRFG_NVIDIA_LUMA_INPUT
    // Rec. 709 weights on the values as read: the engine matches structure,
    // and one channel of it is a quarter of the bytes of four.
    const float3 luma_weights = float3(0.2126, 0.7152, 0.0722);
    NvidiaPreviousColor[thread_id.xy] = dot(saturate(previous_color).rgb, luma_weights);
    NvidiaCurrentColor[thread_id.xy] = dot(saturate(current_color).rgb, luma_weights);
#else
    NvidiaPreviousColor[thread_id.xy] = saturate(previous_color);
    NvidiaCurrentColor[thread_id.xy] = saturate(current_color);
#endif
}

float2 load_backward_flow_clamped(
    int2 coordinate,
    int2 minimum,
    int2 maximum) {
    return float2(BackwardFlow.Load(int3(clamp(coordinate, minimum, maximum), 0)));
}

float2 load_forward_flow_clamped(
    int2 coordinate,
    int2 minimum,
    int2 maximum) {
    return float2(ForwardFlow.Load(int3(clamp(coordinate, minimum, maximum), 0)));
}

struct FlowGridBounds {
    int2 minimum;
    int2 maximum;
};

FlowGridBounds flow_grid_bounds(
    float4 image_rect,
    uint slice) {
    uint2 image_minimum = uint2(image_rect.xy);
    uint2 image_maximum = image_minimum + uint2(image_rect.zw) - 1U;
    // Always applied: the scale is one when the input is full resolution,
    // so this is the identity on an unscaled path.
    {
        float2 input_scale = flow_input_scale();
        uint2 scaled_minimum = uint2(floor(
            float2(image_minimum) * input_scale));
        uint2 scaled_end = uint2(ceil(
            float2(image_maximum + 1U) * input_scale));
        image_minimum = scaled_minimum;
        image_maximum = max(scaled_minimum, scaled_end - 1U);
    }
    FlowGridBounds bounds;
    bounds.minimum = int2(
        int(image_minimum.x / FlowBlockSize),
        int((slice * PackedEyeStride + image_minimum.y) / FlowBlockSize));
    bounds.maximum = int2(
        int(image_maximum.x / FlowBlockSize),
        int((slice * PackedEyeStride + image_maximum.y) / FlowBlockSize));
    bounds.maximum = min(
        bounds.maximum,
        int2(int(FlowWidth) - 1, int(FlowHeight) - 1));
    return bounds;
}

// DCS Control (0030): flow_for_pixel, plus how far apart the four flow
// vectors it interpolates are (the largest per-axis range, in full-resolution
// pixels): how quickly the field changes here, which says whether following
// the vector to its own endpoint (flow_fixed_point) can move the sample.
float2 flow_for_pixel_spread(
    float2 pixel,
    uint slice,
    uint view_index,
    float value_scale,
    bool use_nvidia_input_scale,
    out float spread) {
    // The stride is zero where the backend packs eyes separately, so this
    // is the scaled coordinate on that path and the scaled coordinate plus
    // the eye offset on the stacked one.
    float2 scaled = flow_input_coordinate(pixel);
    float2 packed_coordinate = float2(
        scaled.x,
        scaled.y + float(slice * PackedEyeStride));
    float2 flow_coordinate =
        (packed_coordinate + 0.5) / float(FlowBlockSize) - 0.5;
    FlowGridBounds bounds = flow_grid_bounds(
        PreviousMappings[view_index].TargetRect,
        slice);
    float2 bounded = clamp(
        flow_coordinate,
        float2(bounds.minimum),
        float2(bounds.maximum));
    int2 top_left = int2(floor(bounded));
    int2 bottom_right = min(top_left + int2(1, 1), bounds.maximum);
    float2 fraction = bounded - float2(top_left);
    float2 top = lerp(
        load_backward_flow_clamped(
            top_left,
            bounds.minimum,
            bounds.maximum),
        load_backward_flow_clamped(
            int2(bottom_right.x, top_left.y),
            bounds.minimum,
            bounds.maximum),
        fraction.x);
    float2 bottom = lerp(
        load_backward_flow_clamped(
            int2(top_left.x, bottom_right.y),
            bounds.minimum,
            bounds.maximum),
        load_backward_flow_clamped(
            bottom_right,
            bounds.minimum,
            bounds.maximum),
        fraction.x);
    float2 result = lerp(top, bottom, fraction.y) * value_scale;
    // Flow measured on a reduced input has proportionally smaller vectors.
    result /= max(flow_input_scale(), float2(1.0e-6, 1.0e-6));
    {
        float2 a = load_backward_flow_clamped(top_left, bounds.minimum, bounds.maximum);
        float2 b = load_backward_flow_clamped(
            int2(bottom_right.x, top_left.y), bounds.minimum, bounds.maximum);
        float2 c = load_backward_flow_clamped(
            int2(top_left.x, bottom_right.y), bounds.minimum, bounds.maximum);
        float2 d = load_backward_flow_clamped(bottom_right, bounds.minimum, bounds.maximum);
        float2 range = (max(max(a, b), max(c, d)) - min(min(a, b), min(c, d))) *
            value_scale / max(flow_input_scale(), float2(1.0e-6, 1.0e-6));
        spread = max(range.x, range.y);
    }
    float magnitude = length(result);
    return magnitude > 512.0 ? result * (512.0 / magnitude) : result;
}

float2 flow_for_pixel(
    float2 pixel,
    uint slice,
    uint view_index,
    float value_scale,
    bool use_nvidia_input_scale) {
    float unused_spread;
    return flow_for_pixel_spread(
        pixel, slice, view_index, value_scale, use_nvidia_input_scale, unused_spread);
}

float2 forward_flow_for_pixel(
    float2 pixel,
    uint slice,
    uint view_index,
    float value_scale,
    // True where the previous input was warped into the current camera in
    // the pack: its pixels then lie in the target rectangle, not the source.
    bool warped_previous) {
    float2 input_scale = flow_input_scale();
    float2 packed_coordinate = flow_input_coordinate(pixel);
    float2 flow_coordinate =
        (packed_coordinate + 0.5) / float(FlowBlockSize) - 0.5;
    FlowGridBounds bounds = flow_grid_bounds(
        warped_previous
            ? PreviousMappings[view_index].TargetRect
            : PreviousMappings[view_index].SourceRect,
        slice);
    float2 bounded = clamp(
        flow_coordinate,
        float2(bounds.minimum),
        float2(bounds.maximum));
    int2 top_left = int2(floor(bounded));
    int2 bottom_right = min(top_left + int2(1, 1), bounds.maximum);
    float2 fraction = bounded - float2(top_left);
    float2 top = lerp(
        load_forward_flow_clamped(
            top_left,
            bounds.minimum,
            bounds.maximum),
        load_forward_flow_clamped(
            int2(bottom_right.x, top_left.y),
            bounds.minimum,
            bounds.maximum),
        fraction.x);
    float2 bottom = lerp(
        load_forward_flow_clamped(
            int2(top_left.x, bottom_right.y),
            bounds.minimum,
            bounds.maximum),
        load_forward_flow_clamped(
            bottom_right,
            bounds.minimum,
            bounds.maximum),
        fraction.x);
    float2 result = lerp(top, bottom, fraction.y) * value_scale /
        max(input_scale, float2(1.0e-6, 1.0e-6));
    float magnitude = length(result);
    return magnitude > 512.0 ? result * (512.0 / magnitude) : result;
}

float2 game_motion_for_pixel(float2 pixel, uint slice, uint view_index) {
    // In the game-motion branch these otherwise-unused optical-flow constants
    // carry the DLSS output rectangle associated with this eye stream.
    float4 output_rect = float4(
        float(FlowWidth), float(FlowHeight),
        float(FlowBlockSize), float(GameMotionPadding));
    float2 uv = (pixel - output_rect.xy + 0.5) /
        max(output_rect.zw, float2(1.0, 1.0));
    float2 coordinate = GameMotionRect.xy + uv * GameMotionRect.zw - 0.5;
    float2 minimum = GameMotionRect.xy;
    float2 maximum = GameMotionRect.xy + GameMotionRect.zw - 1.0;
    float2 bounded = clamp(coordinate, minimum, maximum);
    int2 top_left = int2(floor(bounded));
    int2 bottom_right = min(top_left + int2(1, 1), int2(maximum));
    float2 fraction = bounded - float2(top_left);
    // Each descriptor block owns one eye's independent mono DLSS resource.
    // Rotation produces a spatially varying field, so nearest-neighbour lookup
    // creates an avoidable endpoint error that uniform translation conceals.
    float2 top = lerp(
        GameMotionVectors.Load(int4(top_left, 0, 0)),
        GameMotionVectors.Load(int4(bottom_right.x, top_left.y, 0, 0)),
        fraction.x);
    float2 bottom = lerp(
        GameMotionVectors.Load(int4(top_left.x, bottom_right.y, 0, 0)),
        GameMotionVectors.Load(int4(bottom_right, 0, 0)),
        fraction.x);
    float2 raw = lerp(top, bottom, fraction.y);
    float2 result = raw * GameMotionScale + GameMotionJitterDelta;
    float magnitude = length(result);
    return magnitude > 512.0 ? result * (512.0 / magnitude) : result;
}

float nvidia_cost_for_pixel(float2 pixel, uint slice, uint view_index) {
    float2 packed_coordinate = flow_input_coordinate(pixel);
    int2 coordinate = int2(round(
        (packed_coordinate + 0.5) / float(FlowBlockSize) - 0.5));
    FlowGridBounds bounds = flow_grid_bounds(
        PreviousMappings[view_index].TargetRect,
        slice);
    return float(FlowAuxiliary.Load(int3(clamp(
        coordinate,
        bounds.minimum,
        bounds.maximum), 0)) & 0xffU);
}

float nvidia_forward_cost_for_pixel(
    float2 pixel,
    uint slice,
    uint view_index,
    bool warped_previous) {
    float2 packed_coordinate = flow_input_coordinate(pixel);
    int2 coordinate = int2(round(
        (packed_coordinate + 0.5) / float(FlowBlockSize) - 0.5));
    FlowGridBounds bounds = flow_grid_bounds(
        warped_previous
            ? PreviousMappings[view_index].TargetRect
            : PreviousMappings[view_index].SourceRect,
        slice);
    return float(ForwardAuxiliary.Load(int3(clamp(
        coordinate,
        bounds.minimum,
        bounds.maximum), 0)) & 0xffU);
}

bool coordinate_inside_rect(float2 coordinate, float4 rect) {
    float2 minimum = rect.xy - 0.5;
    float2 maximum = rect.xy + rect.zw - 0.5;
    return coordinate.x >= minimum.x && coordinate.y >= minimum.y &&
        coordinate.x <= maximum.x && coordinate.y <= maximum.y;
}

float rgb_error(float4 a, float4 b) {
    float3 difference = abs(a.rgb - b.rgb);
    return max(difference.r, max(difference.g, difference.b));
}

// Fast can report a plausible low-cost match on a different repeated edge.
// Validate against the ORIGINAL endpoints, not just two already-warped samples:
// those can both hit the same unrelated dark/bright patch and agree perfectly.
float fast_endpoint_confidence(
    float2 pixel, float2 backward, uint slice, bool warped_previous) {
    static const float2 offsets[5] = {
        float2(0, 0), float2(-2, 0), float2(2, 0),
        float2(0, -2), float2(0, 2)
    };
    float error = 0.0;
    bool valid = true;
    [unroll] for (uint i = 0; i < 5; ++i) {
        float2 current = pixel + offsets[i];
        float2 previous = current + backward;
        if (!coordinate_inside_rect(current, PreviousMappings[ViewIndex].TargetRect)) {
            valid = false;
        }
        float4 previous_color;
        if (warped_previous) {
            // The previous endpoint is a target coordinate: read it through
            // the mapping, as the pack did when it built the engine's input.
            CameraSample sample = sample_previous_target(previous, slice, ViewIndex);
            if (sample.valid < 0.5) {
                valid = false;
            }
            previous_color = sample.color;
        } else {
            if (!coordinate_inside_rect(previous, PreviousMappings[ViewIndex].SourceRect)) {
                valid = false;
            }
            previous_color = bilinear_previous_source(previous, slice);
        }
        error = max(error, rgb_error(
            bilinear_current_source(current, slice),
            previous_color));
    }
    return valid ? 1.0 - smoothstep(8.0 / 255.0, 48.0 / 255.0, error) : 0.0;
}

// Preserve a stationary neighbourhood after the existing XR camera mapping.
// Testing only the centre is insufficient (a moving edge can cross flat pixels).
bool fast_stationary_patch(float2 pixel, uint slice, float4 current) {
    CameraSample previous = sample_previous_target(pixel, slice, ViewIndex);
    static const float2 offsets[4] = {
        float2(-2, 0), float2(2, 0), float2(0, -2), float2(0, 2)
    };
    bool stationary = previous.valid >= 0.5 &&
        rgb_error(previous.color, current) <= 1.0 / 255.0;
    [unroll] for (uint i = 0; i < 4; ++i) {
        CameraSample a = sample_previous_target(pixel + offsets[i], slice, ViewIndex);
        CameraSample b = sample_current_target(pixel + offsets[i], slice, ViewIndex);
        if (a.valid < 0.5 || b.valid < 0.5 || rgb_error(a.color, b.color) > 1.0 / 255.0) {
            stationary = false;
        }
    }
    return stationary;
}

// DCS Control (0030): moving edges on the NVIDIA path, SynthesisFlags bit 2
// ([ofxr] nvidia_occlusion_aware=1). The flow is a current-to-previous
// vector attached to the CURRENT pixel, so the pixel c that lands on the
// output pixel p at instant t solves c = p - (1 - t) * flow(c): reading the
// flow at p itself is exact only where the field is constant, and at a moving
// edge it puts halos (1 - t) * |flow| wide around the object.
bool moving_edge_flag() {
    return (SynthesisFlags & 4u) != 0u;
}

// DCS Control (0031): the flow cell under a pixel, without interpolation (a
// neighbour probe), and the cost of that cell.
// DCS Control (0057): bit 3, 0030's occlusion choice, and its flow_point and
// occlusion_aware_midpoint are gone with nvidia_occlusion_aware=2 and 3.
float2 cockpit_flow_point(float2 pixel, float value_scale, out float cost) {
    float2 scaled = flow_input_coordinate(pixel);
    float2 packed_coordinate = float2(scaled.x, scaled.y + float(Slice * PackedEyeStride));
    FlowGridBounds bounds = flow_grid_bounds(PreviousMappings[ViewIndex].TargetRect, Slice);
    int2 grid = clamp(
        int2(round((packed_coordinate + 0.5) / float(FlowBlockSize) - 0.5)),
        bounds.minimum,
        bounds.maximum);
    cost = float(FlowAuxiliary.Load(int3(grid, 0)) & 0xffU);
    return float2(BackwardFlow.Load(int3(grid, 0))) * value_scale /
        max(flow_input_scale(), float2(1.0e-6, 1.0e-6));
}

// How alike two samples are, 1 for the same colour, 0 for unlike or missing.
float sample_match(CameraSample a, CameraSample b) {
    return a.valid >= 0.5 && b.valid >= 0.5
        ? saturate(1.0 - rgb_error(a.color, b.color) * 6.0) : 0.0;
}

// One flow cell in full-resolution pixels.
float flow_cell_pixels() {
    return float(FlowBlockSize) / max(flow_input_scale().x, 1.0e-6);
}

// Two fixed-point steps of c = p - (1 - t) * flow(c), from `start`, as the
// game-motion branch does. residual: how much the last step still moved the
// vector (near zero where it converged; at an occlusion, or where the field is
// noise, it does not, and the caller keeps the vector at the pixel there).
float2 flow_fixed_point(
    float2 pixel,
    float2 start,
    float fraction,
    float value_scale,
    bool use_nvidia_cost,
    out float residual) {
    float2 backward = start;
    residual = 0.0;
    [unroll] for (uint iteration = 0; iteration < 2; ++iteration) {
        float2 next = flow_for_pixel(
            pixel - (1.0 - fraction) * backward, Slice, ViewIndex, value_scale, use_nvidia_cost);
        residual = length(next - backward);
        backward = next;
    }
    return backward;
}

// DCS Control (0031): the cockpit mask (D3D12FrameSynthesizer::set_cockpit_mask).
// Bit 4: bound for this pair. Bits 6-7: its cell, 4 << n pixels.
// DCS Control (0057): bit 5 (nvidia_occlusion_aware=3) is gone.
// Compiled in only for the compositions built with XRFG_COCKPIT_MASK=1, which
// D3D12FrameSynthesizer uses for a pair that binds a mask: the others are the
// compositions as before (the code below folds away).
#ifndef XRFG_COCKPIT_MASK
#define XRFG_COCKPIT_MASK 0
#endif
bool cockpit_mask_bound() {
    return XRFG_COCKPIT_MASK != 0 && (SynthesisFlags & 16u) != 0u;
}

// DCS Control (0034): xrfg::kFocusBandDepth, the confidence left on the
// moving focus edge itself being 1 minus this.
static const float kFocusBandDepth = 0.5;

// The mask at target pixel `pixel` of this view (cockpit_mask.hlsl): 1 the
// cockpit, 0.5 within three mask texels of it, 0 elsewhere (outside the
// view's rectangle as well: a load out of range reads 0).
// DCS Control (0034): both channels of that texel (see CockpitMask).
float2 cockpit_mask_texel(float2 pixel) {
    float cell = float(4u << ((SynthesisFlags >> 6) & 3u));
    float2 relative = pixel - PreviousMappings[ViewIndex].TargetRect.xy + 0.5;
    int2 texel = int2(floor(relative / cell));
    return CockpitMask.Load(int4(texel, int(ViewIndex), 0)).xy;
}

float cockpit_mask_at(float2 pixel) {
    return cockpit_mask_texel(pixel).x;
}

bool cockpit_masked(float2 pixel) {
    return cockpit_mask_at(pixel) >= 0.75;
}

// Foveated layers, round 5 (foveated_uncovered_alpha), declared above: the
// part of `pixel` that is cockpit (the mask's 1 and 0.875, not the 0.5 band
// around it), bilinear between the centres of the four nearest mask cells. A
// load outside the mask reads 0. Without a mask bound for the pair, and in
// the compositions built without XRFG_COCKPIT_MASK, 0.
float foveated_cockpit_keep(float2 pixel) {
    float keep = 0.0;
    if (cockpit_mask_bound()) {
        float cell = float(4u << ((SynthesisFlags >> 6) & 3u));
        float2 at = (pixel - PreviousMappings[ViewIndex].TargetRect.xy + 0.5) / cell - 0.5;
        float2 base = floor(at);
        float2 weight = at - base;
        int2 texel = int2(base);
        int view = int(ViewIndex);
        float k00 = CockpitMask.Load(int4(texel, view, 0)).x >= 0.75 ? 1.0 : 0.0;
        float k10 = CockpitMask.Load(int4(texel + int2(1, 0), view, 0)).x >= 0.75 ? 1.0 : 0.0;
        float k01 = CockpitMask.Load(int4(texel + int2(0, 1), view, 0)).x >= 0.75 ? 1.0 : 0.0;
        float k11 = CockpitMask.Load(int4(texel + int2(1, 1), view, 0)).x >= 0.75 ? 1.0 : 0.0;
        keep = lerp(lerp(k00, k10, weight.x), lerp(k01, k11, weight.x), weight.y);
    }
    return keep;
}

// Foveated layers, round 6 (`[ofxr] foveated_uncovered_fill`): FILL instead
// of fade. After a gaze move the previous focus image (A) does not hold a
// part of what the current one (B) shows. B itself is there, at full
// resolution; what is missing is its motion. The flow measured where A does
// cover B is this pair's own motion at this resolution, so the pixel takes
// the vector of the nearest place far enough inside A for the flow to be
// trusted (its "anchor": the pixel's place in A, clamped `margin` inside A's
// rectangle and carried back into B), and the synthetic is B alone moved
// along it: B sampled at pixel - vector * (1 - t), the current end of an
// ordinary flow sample. One frame instead of two: interpolated in time,
// sharp, nothing blended across. Exact for motion that is uniform between the
// anchor and the pixel (the world sliding past: the common case in the air),
// an extrapolation otherwise.
//  - `margin` is six flow cells: the flow next to A's edge was matched
//    against black (the pack has nothing of A there) and is noise.
//  - Used for every pixel less than `margin` inside A, blended into the
//    ordinary composition between margin / 2 and margin, so the ordinary
//    composition never uses the noisy flow at A's edge either.
//  - The anchor's vector is trusted where both frames agree at its ends
//    (sample_match of at least a half); otherwise the pixel is B unmoved,
//    as without the key, and `confidence` is 0.
//  - Cockpit (the pair's mask): B unmoved, confident: it is still. A world
//    pixel whose moved sample would come from the cockpit: B unmoved.
//  - A moved sample from outside B's image: B unmoved (B's own border, where
//    its alpha is 0).
// Returns the weight of the ordinary composition at the pixel (1: the fill
// has no say); `color` the filled colour, `confidence` 1 where the pixel
// holds a frame at the synthetic's instant (moved, or cockpit) and 0 where
// it is B held.
// Round 7 (`[ofxr] foveated_uncovered_fill=2`): the PERIPHERY layer's flow of
// the same pair, where the layer submitted the periphery swapchain first and
// D3D12FrameSynthesizer bound it for this view: its flow at t4 and its cost
// at t5 (the forward flow's slots, unused without nvidia_bidirectional), and
// in GameMotionScale / GameMotionJitterDelta (unused on this path) the map
// from a pixel of this image to a texel of that flow: texel = pixel * scale +
// offset. Both layers of an eye have one pose, so the map is affine. A scale
// of 0: not bound.
// The periphery layer sees the uncovered directions in both frames: its
// vector is the motion measured AT the pixel (an object moving on its own,
// the border between cockpit and world), where the focus pair's own flow
// (foveated_fill's anchor) is an extrapolation from elsewhere. It is coarse:
// one vector per flow block of the periphery image, bilinear between them.
bool foveated_periphery_flow_bound() {
    return GameMotionScale.x > 0.0 && GameMotionScale.y > 0.0;
}

// The periphery layer's vector at `pixel` of this image, in pixels of this
// image (backward, a residual in this camera, as the pair's own), and
// `trust`: 1 less the cost the flow engine gave the nearest vector.
float2 foveated_periphery_flow(float2 pixel, out float trust) {
    uint flow_width = 1u;
    uint flow_height = 1u;
    ForwardFlow.GetDimensions(flow_width, flow_height);
    float2 last = float2(float(flow_width) - 1.0, float(flow_height) - 1.0);
    float2 texel = clamp(pixel * GameMotionScale + GameMotionJitterDelta, float2(0.0, 0.0), last);
    int2 top_left = int2(floor(texel));
    int2 bottom_right = min(top_left + int2(1, 1), int2(last));
    float2 fraction = texel - float2(top_left);
    float2 a = float2(ForwardFlow.Load(int3(top_left, 0)));
    float2 b = float2(ForwardFlow.Load(int3(bottom_right.x, top_left.y, 0)));
    float2 c = float2(ForwardFlow.Load(int3(top_left.x, bottom_right.y, 0)));
    float2 d = float2(ForwardFlow.Load(int3(bottom_right, 0)));
    float2 raw = lerp(lerp(a, b, fraction.x), lerp(c, d, fraction.x), fraction.y);
    uint cost = ForwardAuxiliary.Load(int3(int2(floor(texel + 0.5)), 0));
    trust = saturate(1.0 - float(cost) / 255.0);
    // S10.5 units of the flow's input, to the periphery image's pixels, to
    // this image's: 1 / 32 over (texels per pixel of this image x the block).
    return raw * (1.0 / 32.0) / (GameMotionScale * float(FlowBlockSize));
}

float foveated_fill(
    float2 pixel,
    float value_scale,
    bool use_nvidia_input_scale,
    float4 current_color,
    out float4 color,
    out float confidence) {
    color = current_color;
    confidence = 0.0;
    CameraMapping mapping = PreviousMappings[ViewIndex];
    MappedCoordinate mapped = map_target_to_source(pixel, mapping);
    float2 low_edge = mapping.SourceRect.xy - 0.5;
    float2 high_edge = mapping.SourceRect.xy + mapping.SourceRect.zw - 0.5;
    float2 low = mapped.coordinate - low_edge;
    float2 high = high_edge - mapped.coordinate;
    float inside = min(min(low.x, low.y), min(high.x, high.y));
    if (mapped.valid < 0.5) {
        inside = min(inside, -1.0);
    }
    float margin = 6.0 * flow_cell_pixels();
    float ordinary = smoothstep(0.5 * margin, margin, inside);
    [branch] if (ordinary < 1.0) {
        bool cockpit = cockpit_mask_bound() && cockpit_masked(pixel);
        // Round 7: the periphery layer's vector at the pixel, followed once to
        // the pixel it belongs to. Taken where the flow engine trusted it and
        // the moved sample is to be had; a moved sample that would come from
        // the cockpit means the world there is hidden in B: B unmoved, no
        // confidence (the ramp, where it is set, hands it to the periphery
        // layer). Untrusted: the anchor's vector below, as with fill = 1.
        bool settled = false;
        [branch] if (!cockpit && foveated_periphery_flow_bound()) {
            float t = synthesis_fraction();
            float trust = 0.0;
            float2 first = foveated_periphery_flow(pixel, trust);
            float2 flow = foveated_periphery_flow(pixel - first * (1.0 - t), trust);
            // Where the vector at the pixel and the vector at the place it
            // points to differ, the pixel is at a border between two motions
            // (an object's edge: what it uncovers is in neither of B's
            // neighbours there, only in the periphery layer's frames): the
            // moved sample is kept, with less confidence, so that the ramp,
            // where it is set, shows the periphery layer in its place.
            float steady = 1.0 - smoothstep(1.0, 4.0, length(flow - first));
            float2 from = pixel - flow * (1.0 - t);
            CameraSample moved = sample_current_target(from, Slice, ViewIndex);
            bool onto_cockpit = cockpit_mask_bound() && cockpit_masked(from);
            if (onto_cockpit) {
                settled = true;
            } else if (trust >= 0.5 && moved.valid >= 0.5) {
                color = saturate(moved.color);
                confidence = steady;
                settled = true;
            }
        }
        [branch] if (cockpit) {
            confidence = 1.0;
        } else if (!settled) {
            float2 centre = 0.5 * (low_edge + high_edge);
            float2 reach = max(0.5 * (high_edge - low_edge) - margin, float2(0.0, 0.0));
            float2 anchor_source = clamp(mapped.coordinate, centre - reach, centre + reach);
            MappedCoordinate anchor = map_source_to_target(anchor_source, mapping);
            [branch] if (anchor.valid >= 0.5) {
                float spread = 0.0;
                float2 flow = flow_for_pixel_spread(
                    anchor.coordinate, Slice, ViewIndex, value_scale, use_nvidia_input_scale, spread);
                float t = synthesis_fraction();
                CameraSample anchor_previous =
                    sample_previous_target(anchor.coordinate + flow * t, Slice, ViewIndex);
                CameraSample anchor_current =
                    sample_current_target(anchor.coordinate - flow * (1.0 - t), Slice, ViewIndex);
                float2 from = pixel - flow * (1.0 - t);
                CameraSample moved = sample_current_target(from, Slice, ViewIndex);
                bool onto_cockpit = cockpit_mask_bound() && cockpit_masked(from);
                if (sample_match(anchor_previous, anchor_current) >= 0.5 &&
                    moved.valid >= 0.5 && !onto_cockpit) {
                    color = saturate(moved.color);
                    confidence = 1.0;
                }
            }
        }
    }
    return ordinary;
}

// Where the flow at a world pixel cannot be trusted next to the cockpit (the
// engine matched a block that holds both, or the vector's ends land in the
// mask), a vector of the world nearby: from cells two and four away in eight
// directions, one measured in the world whose own ends both stay in the
// world, the best matched. False when there is none.
bool cockpit_world_vector(
    float2 pixel, float2 original, float value_scale, out float2 replacement) {
    static const float2 directions[8] = {
        float2(1.0, 0.0), float2(-1.0, 0.0), float2(0.0, 1.0), float2(0.0, -1.0),
        float2(0.7071, 0.7071), float2(-0.7071, 0.7071),
        float2(0.7071, -0.7071), float2(-0.7071, -0.7071)};
    float fraction = synthesis_fraction();
    float cell = float(FlowBlockSize) / max(flow_input_scale().x, 1.0e-6);
    float best_cost = 1.0e9;
    replacement = original;
    bool found = false;
    [unroll] for (uint ring = 0; ring < 2; ++ring) {
        float radius = cell * (ring == 0 ? 2.0 : 4.0);
        [unroll] for (uint i = 0; i < 8; ++i) {
            float2 probe = pixel + directions[i] * radius;
            [branch] if (!cockpit_masked(probe)) {
                float cost;
                float2 candidate = cockpit_flow_point(probe, value_scale, cost);
                bool ends_in_world =
                    !cockpit_masked(pixel + candidate * fraction) &&
                    !cockpit_masked(pixel - candidate * (1.0 - fraction));
                if (ends_in_world && cost < best_cost) {
                    best_cost = cost;
                    replacement = candidate;
                    found = true;
                }
            }
        }
        if (found) {
            break;
        }
    }
    return found;
}

#if XRFG_COCKPIT_DEPTH
// DCS Control (0035): the cockpit depth (R68 Stage 1; xrfg::D3D12CockpitMaskFrame
// depth). The cockpit is rigid and still in tracking space. The synthetic at
// instant t is drawn in the current (B) frame's orientation from the centre
// lerp(A, B, t) of the two frames' cockpit cameras, so B's camera sits at
// (1 - t) * delta from it and A's at -t * delta (A's image is already mapped
// into B's orientation: its samples are taken in rotation-mapped target
// coordinates), delta = B - A in B's frame (GameMotionRect.xyz, per view; w 1
// where the view has depth). A cockpit point at depth z behind a frame's
// tangent s lies at z * (s, -1) + D from the target camera (D the frame's
// offset) and shows at target tangent p when s = p - (D.xy + p * D.z) / z.
// The resample (cockpit_mask.hlsl) solved that fixed point per cell and keeps
// each frame's 1 / z of the solution (z: current frame, w: previous; positive
// on a cockpit surface, negative at its edge, 0 none): 1 / z is affine across
// a plane in the target image, so its bilinear value is the solution at every
// pixel of a flat surface, and the pixel needs no iteration. Both frames'
// samples where both have a solution and agree (0031's test of two samples);
// one frame's alone where only it has one (the other frame shows something
// else there: a part moved, or out of its view); never at a cockpit edge
// (cockpit_inverse_depth): no cockpit stretched into a hole. Elsewhere 0034's
// composition, as before.
bool cockpit_depth_bound() {
    return cockpit_mask_bound() && GameMotionRect.w > 0.5;
}

// A frame's inverse depth at a target pixel from its four cells (`weight`
// its place among them): bilinear where all four hold a cockpit surface's
// solution, else 0. Never the edge: within a mask texel of it the cells may
// hold the cockpit's move for a pixel of the world beside it, which the two
// frames' agreement cannot tell from the cockpit where the world is smooth.
float cockpit_inverse_depth(float4 cells, float2 weight) {
    float4 weights = float4((1.0 - weight.x) * weight.y, weight.x * weight.y,
        weight.x * (1.0 - weight.y), (1.0 - weight.x) * (1.0 - weight.y));
    return all(cells > 0.0) ? dot(cells, weights) : 0.0;
}

// The four cells around target pixel `pixel`: where to gather them, and the
// pixel's place among them.
float3 cockpit_depth_cells(float2 pixel, out float2 weight) {
    float4 rect = PreviousMappings[ViewIndex].TargetRect;
    float cell = float(4u << ((SynthesisFlags >> 6) & 3u));
    float2 cells = max(ceil(rect.zw / cell), float2(2.0, 2.0));
    float2 position = (pixel - rect.xy + 0.5) / cell - 0.5;
    float2 base = floor(position);
    weight = position - base;
    float width, height, slices;
    CockpitMask.GetDimensions(width, height, slices);
    return float3(clamp(base + 1.0, float2(1.0, 1.0), cells - 1.0) / float2(width, height), float(ViewIndex));
}

// The cockpit at `pixel` from both frames' depth (`color`), or false.
bool cockpit_depth_compose(float2 pixel, out float4 color) {
    color = float4(0.0, 0.0, 0.0, 1.0);
    float4 rect = PreviousMappings[ViewIndex].TargetRect;
    float4 tangents = PreviousMappings[ViewIndex].TargetTangents;
    float2 weight;
    float3 at = cockpit_depth_cells(pixel, weight);
    float inverse_current = cockpit_inverse_depth(CockpitMask.GatherBlue(LinearClamp, at), weight);
    float inverse_previous = cockpit_inverse_depth(CockpitMask.GatherAlpha(LinearClamp, at), weight);
    // Pixels per unit of tangent, and this pixel's tangent.
    float2 span = float2(tangents.y - tangents.x, tangents.w - tangents.z);
    float2 scale = rect.zw / span;
    float2 tangent = tangents.xz + (pixel - rect.xy + 0.5) / scale;
    float t = synthesis_fraction();
    // Each frame's displacement in pixels: -(D.xy + p * D.z) / z.
    float2 move = -(GameMotionRect.xy + tangent * GameMotionRect.z) * scale;
    CameraSample current = (CameraSample)0;
    CameraSample previous = (CameraSample)0;
    [branch] if (inverse_current > 0.0) {
        current = final_current_target(pixel + move * ((1.0 - t) * inverse_current), Slice, ViewIndex); // 0141
    }
    [branch] if (inverse_previous > 0.0) {
        previous = final_previous_target(pixel - move * (t * inverse_previous), Slice, ViewIndex);
    }
    bool done = false;
    if (current.valid >= 0.5 && previous.valid >= 0.5) {
        color = lerp(previous.color, current.color, t);
        done = sample_match(previous, current) >= 0.5;
    } else if (current.valid >= 0.5) {
        color = current.color;
        done = true;
    } else if (previous.valid >= 0.5) {
        color = previous.color;
        done = true;
    }
    return done;
}
#endif

// HUD fix: the still mask for HUDs and flat windows over a moving background.
// A port to this tree of the still mask of djules75's OFXR-Bridge as its
// nightly v1365 has it (branch nightly, 35f955d; GPL-3; djules75 and
// tig3rmast3r); what differs from it is said where it does. Compiled only into
// the "_hud" twins of the NVIDIA compositions (XRFG_HUD_FIX=1) and into the
// mask's own passes (XRFG_STILL_MASK=1): without `[ofxr] hud_fix` neither is
// bound, and every other shader of this file is the same bytes as without it.
//
// A translucent HUD (a combiner glass's symbology, a helmet's) changes with
// what is behind it, and a flat window (DCS's frame rate counter) has no
// motion vectors of its own: nothing tells them from the world, and the flow
// and DCS's vectors there describe the world, so a synthetic shows them
// displaced along the world's motion, a copy either side of their place. Their
// edges do not move: a strong edge at the same place, with the same
// orientation and a similar strength, in the previous frame (A) and in the
// current one (B), pair after pair, while the content behind it moves, is
// content that stayed. The mask's passes find those once per pair; the
// composition keeps a masked pixel where it is and refuses a warped sample
// that lands on the mask or that crosses a window's border.
#ifndef XRFG_HUD_FIX
#define XRFG_HUD_FIX 0
#endif
#ifndef XRFG_STILL_MASK
#define XRFG_STILL_MASK 0
#endif
#if XRFG_HUD_FIX || XRFG_STILL_MASK
#if XRFG_STILL_MASK
// Mips 0 (half the image), 3 (a texel for 16x16 pixels) and 4 (32x32).
RWTexture2DArray<uint> StillMaskOut : register(u0);
RWTexture2DArray<uint> StillMaskMip3Out : register(u1);
RWTexture2DArray<uint> StillMaskMip4Out : register(u2);
#else
Texture2DArray<uint> StillMask : register(t13);
#endif

// Six slices per view (per view, not per image slice as the original: two
// views may share one, double-wide stereo). Mip 0: 0 the mask as built, 1 the
// mask grown, 2 and 3 the edges' ages (read from one and written to the other
// by the pair's parity), 4 and 5 the moving strokes' vectors, as found and
// grown. Mip 3, slice 0: what the tile holds. Mip 4: slice 0 the exact tile,
// 1 it and those around it, 2 both and those two tiles away, 3 at (0, 0) the
// whole view's, and beside it how many tiles hold something.
static const uint kStillMaskSlices = 6u;

// A mask byte (mip 0): bit 7 something still is here (no warped sample may
// land on it), bit 6 it stays with the cockpit and not with the head, bit 5
// as found, bit 4 to be held (as found, and a texel around it), bit 3 bright
// (its glow is kept off the generated frames too), bit 2 a window's border (no
// sample may cross it), bit 1 a stroke that moves on its own (a pitch ladder),
// bit 0 (slice 0) an age is still alive here.
static const uint kStillValidBit = 128u;
static const uint kStillCockpitBit = 64u;
static const uint kStillCoreBit = 32u;
static const uint kStillInnerBit = 16u;
static const uint kStillBrightBit = 8u;
static const uint kStillStepBit = 4u;
static const uint kStillMovingBit = 2u;
static const uint kStillAgeAliveBit = 1u;
// The coarse mips' bits: 0 a helmet's stroke, 1 a cockpit's, 2 and 3 their
// borders, 4 an age alive, 5 a moving stroke. In mip 4's slice 2, bits 0-3 of
// the tiles within two, 4 and 5 this tile's bits 0 and 1, 6 and 7 those of
// the tiles around it.
static const uint kStillMaskActiveBits = 15u;

// The mask's tiers. A helmet's (128) stays at its place before the eye
// whatever the head does; a cockpit's (192), a HUD's on its glass, stays at
// its place in the cockpit, which the head pose maps like the cockpit's own
// struts. Both stay put while the world beyond them moves.
static const uint kStillHelmet = 128u;
static const uint kStillCockpit = 192u;

uint still_mask_tier(uint word) {
    return word & 192u;
}

uint2 still_mask_size() {
    return (uint2(Width, Height) + 1u) / 2u;
}

// The mask's texel of an image coordinate. (Rounded to the nearest pixel, which
// the original does not: a coordinate that went through a mapping comes back a
// hair short of its whole pixel.)
int2 still_mask_texel(float2 coordinate) {
    return clamp(int2(floor((coordinate + 0.5) * 0.5)), int2(0, 0), int2(still_mask_size()) - int2(1, 1));
}

float2 unpack_moving_delta(uint packed) {
    return float2(float(int(packed & 15u) - 8), float(int((packed >> 4u) & 15u) - 8));
}

// Whether the two frames look the same way through the same view: the same
// pixel of both is the same direction, before the eye and in the cockpit.
bool still_same_view() {
    CameraMapping m = PreviousMappings[ViewIndex];
    return all(abs(m.SourceTangents - m.TargetTangents) < 1.0e-6) && all(abs(m.SourceRect - m.TargetRect) < 1.0e-4);
}

bool still_same_pose() {
    return still_same_view() && all(abs(PreviousMappings[ViewIndex].TargetToSourceRotation.xyz) < 1.0e-6);
}

// Where the previous frame shows the direction, before the eye, of a pixel of
// the current one, and back. Not in the original, whose two frames always have
// one view: the focus layer's of foveated layers follows the gaze, so what
// stays before the eye is at another pixel of each.
float2 still_image_place(float2 pixel) {
    CameraMapping m = PreviousMappings[ViewIndex];
    float2 place = pixel;
    [branch] if (!still_same_view()) {
        float2 uv = (pixel - m.TargetRect.xy + 0.5) / m.TargetRect.zw;
        float2 tangent = lerp(m.TargetTangents.xz, m.TargetTangents.yw, uv);
        place = m.SourceRect.xy - 0.5 + m.SourceRect.zw * (tangent - m.SourceTangents.xz) /
            (m.SourceTangents.yw - m.SourceTangents.xz);
    }
    return place;
}

float2 still_target_place(float2 source) {
    CameraMapping m = PreviousMappings[ViewIndex];
    float2 place = source;
    [branch] if (!still_same_view()) {
        float2 uv = (source - m.SourceRect.xy + 0.5) / m.SourceRect.zw;
        float2 tangent = lerp(m.SourceTangents.xz, m.SourceTangents.yw, uv);
        place = m.TargetRect.xy - 0.5 + m.TargetRect.zw * (tangent - m.TargetTangents.xz) /
            (m.TargetTangents.yw - m.TargetTangents.xz);
    }
    return place;
}

// The previous frame at one of its own image pixels, with no pose mapping.
CameraSample sample_previous_image(float2 image_coordinate) {
    CameraSample output;
    output.color = float4(0.0, 0.0, 0.0, 1.0);
    output.valid = 0.0;
    output.padding = float3(0.0, 0.0, 0.0);
    float2 source_minimum = PreviousMappings[ViewIndex].SourceRect.xy;
    float2 source_maximum = source_minimum + PreviousMappings[ViewIndex].SourceRect.zw;
    bool valid = image_coordinate.x >= source_minimum.x - 0.5 &&
        image_coordinate.y >= source_minimum.y - 0.5 &&
        image_coordinate.x <= source_maximum.x - 0.5 &&
        image_coordinate.y <= source_maximum.y - 0.5;
    [branch] if (valid) {
        output.color = bilinear_previous_source(image_coordinate, Slice);
        output.valid = 1.0;
    }
    return output;
}
#endif

#if XRFG_HUD_FIX
uint still_mask_word(int2 texel, bool grown) {
    return StillMask.Load(int4(texel, int(kStillMaskSlices * ViewIndex + (grown ? 1u : 0u)), 0));
}

uint still_mask_coarse(int2 tile, uint slice) {
    return StillMask.Load(int4(tile, int(kStillMaskSlices * ViewIndex + slice), 4));
}

uint still_mask_global_bits() {
    return StillMask.Load(int4(0, 0, int(kStillMaskSlices * ViewIndex + 3u), 4)) & kStillMaskActiveBits;
}

// Whether a sample taken at `to` for the pixel `from` lands on something still
// of the tier (0: either), or crossed a window's border of it on the way: a
// translucent window is a tint over the background, and a sample pulled from
// its other side carries the wrong one. `tile` and `near` are the start's own
// tile and its mip 4 slice 2, which rule most paths out without a tap.
bool still_mask_excluded(float2 from, float2 to, uint tier, uint global_bits, int2 tile, uint near) {
    uint tier_bit = tier == 0u ? 3u : (tier == kStillHelmet ? 1u : 2u);
    int2 to_texel = still_mask_texel(to);
    int2 to_tile = to_texel >> 4;
    int away = max(abs(to_tile.x - tile.x), abs(to_tile.y - tile.y));
    bool near_any = away == 0 ? ((near >> 4u) & tier_bit) != 0u
        : away == 1 ? ((near >> 6u) & tier_bit) != 0u
        : away == 2 ? (near & tier_bit) != 0u
        : true;
    bool excluded = false;
    [branch] if (near_any) {
        uint exact = away == 0 ? ((near >> 4u) & 3u) : still_mask_coarse(to_tile, 0u);
        [branch] if ((exact & tier_bit) != 0u) {
            uint word = still_mask_word(to_texel, true);
            excluded = tier == 0u ? (word & kStillValidBit) != 0u : still_mask_tier(word) == tier;
        }
        uint step_bit = tier_bit << 2u;
        [branch] if (!excluded && (global_bits & step_bit) != 0u &&
            (away > 2 || ((near & step_bit) != 0u && (away > 0 || ((near >> 4u) & tier_bit) != 0u)))) {
            uint taps = clamp(uint(ceil(length(to - from) / 4.0)), 1u, 24u);
            [loop] for (uint tap = 1u; tap < taps && !excluded; ++tap) {
                uint word = still_mask_word(still_mask_texel(lerp(from, to, float(tap) / float(taps))), true);
                excluded = (word & kStillStepBit) != 0u &&
                    (tier == 0u ? (word & kStillValidBit) != 0u : still_mask_tier(word) == tier);
            }
        }
    }
    return excluded;
}

// The previous frame at one of its image pixels, read as the pixels a
// composition shows are (sharp with [ofxr] sharp_composition).
CameraSample still_final_image(float2 image_coordinate) {
    CameraSample sample = sample_previous_image(image_coordinate);
#if XRFG_FG_EXTRAS
    [branch] if (sample.valid >= 0.5) {
        sample.color = final_source(PreviousFrame, image_coordinate, Slice);
    }
#endif
    return sample;
}

// A pixel the mask holds: its colour, ahead of the cockpit's depth, the MVs
// and the flow. False everywhere else, which is composed as without the fix
// (hud_fix_refuse besides).
bool hud_fix_hold(float2 position, out float4 color) {
    color = float4(0.0, 0.0, 0.0, 1.0);
    bool held = false;
    uint2 integer_pixel = uint2(position);
    float2 pixel = float2(integer_pixel);
    uint global_bits = 0u;
    [branch] if (repeated_capture_flag() == 0 && integer_pixel.x < Width && integer_pixel.y < Height &&
        Slice < ArraySize) {
        global_bits = still_mask_global_bits();
    }
    [branch] if (global_bits != 0u) {
        float t = synthesis_fraction();
        int2 texel = still_mask_texel(pixel);
        uint near = still_mask_coarse(texel >> 4, 2u);
        uint exact = (near >> 4u) & 3u;
        // Where a helmet's stroke belongs in this synthetic. The frame goes
        // out with B's pose and the compositor warps it to the head at its own
        // display time, so the stroke is placed between A's reprojected place
        // and B's by the fraction - the pose shift of this pixel, scaled - and
        // reads as steady against the head. A cockpit's is not moved: the
        // compositor places the cockpit. So it is looked for at the pixel
        // itself, where no helmet's stroke is.
        float2 source = pixel;
        uint word = 0u;
        bool here = true;
        [branch] if ((global_bits & 1u) != 0u && !still_same_pose()) {
            MappedCoordinate shifted = map_source_to_target(still_image_place(pixel), PreviousMappings[ViewIndex]);
            float2 pose_shift = shifted.valid >= 0.5 ? shifted.coordinate - pixel : float2(0.0, 0.0);
            // The focus layer's view moved and the head did not: a rounding.
            source = length(pose_shift) < 0.02 ? pixel : pixel - (1.0 - t) * pose_shift;
            int2 source_texel = still_mask_texel(source);
            here = all(source_texel == texel);
            [branch] if (!here) {
                [branch] if ((still_mask_coarse(source_texel >> 4, 0u) & 1u) != 0u) {
                    word = still_mask_word(source_texel, true);
                }
                if (still_mask_tier(word) != kStillHelmet || (word & kStillInnerBit) == 0u) {
                    word = 0u;
                }
            }
        }
        [branch] if (word == 0u && exact != 0u) {
            word = still_mask_word(texel, true);
            // (A helmet's word at the pixel itself is not this pixel's: its
            // stroke is elsewhere in this synthetic.)
            if (!here && still_mask_tier(word) != kStillCockpit && (word & kStillMovingBit) == 0u) {
                word = 0u;
            }
        }
        [branch] if ((word & kStillInnerBit) != 0u) {
            CameraSample b = (CameraSample)0;
            CameraSample a = (CameraSample)0;
            [branch] if ((word & kStillMovingBit) != 0u) {
                // A stroke that moves on its own (the pitch ladder): along its
                // own vector, where that lands on the stroke again.
                uint packed = StillMask.Load(int4(texel, int(kStillMaskSlices * ViewIndex + 5u), 0));
                [branch] if (packed != 0u) {
                    float2 delta = unpack_moving_delta(packed);
                    float2 b_coordinate = pixel - delta * (1.0 - t);
                    int2 b_texel = still_mask_texel(b_coordinate);
                    bool on_core = (still_mask_word(b_texel, false) & kStillMovingBit) != 0u;
                    [branch] if (!on_core) {
                        // The inside of a bar three or four pixels thick.
                        int2 limit = int2(still_mask_size()) - int2(1, 1);
                        int2 across = abs(delta.x) >= abs(delta.y) ? int2(1, 0) : int2(0, 1);
                        on_core = (still_mask_word(clamp(b_texel - across, int2(0, 0), limit), false) &
                            still_mask_word(clamp(b_texel + across, int2(0, 0), limit), false) & kStillMovingBit) != 0u;
                    }
                    [branch] if (on_core) {
                        a = final_previous_target(pixel + delta * t, Slice, ViewIndex);
                        b = final_current_target(b_coordinate, Slice, ViewIndex);
                    }
                }
            } else {
                b = final_current_target(source, Slice, ViewIndex);
                [branch] if (still_mask_tier(word) == kStillCockpit) {
                    b = sample_current_target(pixel, Slice, ViewIndex);
                    a = final_previous_target(pixel, Slice, ViewIndex);
                    // The cockpit itself, where the two frames agree at the
                    // pixel: left to the cockpit's own rules, which follow
                    // its parallax.
                    if (cockpit_mask_bound() && cockpit_mask_at(pixel) >= 0.75 && sample_match(a, b) >= 0.5) {
                        a.valid = 0.0;
                    }
                } else {
                    a = still_final_image(still_image_place(source));
                }
            }
            // (The original shows B alone where A has nothing. Here that is
            // the edge of the focus layer, whose own rules fill it.)
            held = a.valid >= 0.5 && b.valid >= 0.5;
            color = foveated_alpha(position, saturate(lerp(a.color, b.color, t)));
        }
    }
    return held;
}

// A pixel composed along a vector: whether a sample of it was taken from
// something still, or from across a window's border, which would paint a copy
// here, and the colour to show instead: the other frame's sample alone, or
// with both the frame nearest in time at the pixel. `previous_coordinate` and
// `current_coordinate`: where the two samples were taken, as target
// coordinates.
bool hud_fix_refuse(float2 pixel, float2 previous_coordinate, float2 current_coordinate,
    CameraSample previous_sample, CameraSample current_sample, out float4 color) {
    color = float4(0.0, 0.0, 0.0, 1.0);
    bool refused = false;
    uint global_bits = 0u;
    [branch] if (repeated_capture_flag() == 0) {
        global_bits = still_mask_global_bits();
    }
    [branch] if (global_bits != 0u) {
        int2 tile = still_mask_texel(pixel) >> 4;
        uint near = still_mask_coarse(tile, 2u);
        bool previous_on_mask = false;
        [branch] if (still_same_pose()) {
            previous_on_mask = still_mask_excluded(pixel, previous_coordinate, 0u, global_bits, tile, near);
        } else {
            [branch] if ((global_bits & 1u) != 0u) {
                // The A sample's own place before the eye, where a helmet's
                // stroke would be, and the path to it from this pixel's.
                MappedCoordinate sampled = map_target_to_source(previous_coordinate, PreviousMappings[ViewIndex]);
                MappedCoordinate start = map_target_to_source(pixel, PreviousMappings[ViewIndex]);
                [branch] if (sampled.valid >= 0.5) {
                    float2 from = start.valid >= 0.5 ? still_target_place(start.coordinate) : pixel;
                    int2 from_tile = still_mask_texel(from) >> 4;
                    previous_on_mask = still_mask_excluded(from, still_target_place(sampled.coordinate), kStillHelmet,
                        global_bits, from_tile, all(from_tile == tile) ? near : still_mask_coarse(from_tile, 2u));
                }
            }
            [branch] if (!previous_on_mask && (global_bits & 2u) != 0u) {
                // A cockpit's stroke sat in A where the pose puts it.
                previous_on_mask = still_mask_excluded(
                    pixel, previous_coordinate, kStillCockpit, global_bits, tile, near);
            }
        }
        bool current_on_mask = still_mask_excluded(pixel, current_coordinate, 0u, global_bits, tile, near);
        [branch] if (previous_on_mask && current_on_mask) {
            refused = true;
            CameraSample at_pixel = sample_current_target(pixel, Slice, ViewIndex);
            [branch] if (synthesis_fraction() < 0.5) {
                CameraSample before = sample_previous_target(pixel, Slice, ViewIndex);
                if (before.valid >= 0.5) {
                    at_pixel = before;
                }
            }
            color = saturate(at_pixel.color);
        } else if (previous_on_mask && current_sample.valid >= 0.5) {
            refused = true;
            color = saturate(current_sample.color);
        } else if (current_on_mask && previous_sample.valid >= 0.5) {
            refused = true;
            color = saturate(previous_sample.color);
        }
    }
    return refused;
}

// In the compositions' entry points: a held pixel is that and nothing more.
// Ahead of the cockpit's depth: a window before the eye may lie over the
// cockpit, whose parallax is not its own.
#define XRFG_HUD_FIX_RETURN(input) \
    { \
        float4 hud_color; \
        [branch] if (hud_fix_hold(input.position.xy, hud_color)) { \
            return hud_color; \
        } \
    }
// Both synthetics of the 3X pass held, or on to the rest (XRFG_HUD_FIX_ASSIGN
// then holds the one that is).
#define XRFG_HUD_FIX_RETURN_TRIPLE(input) \
    { \
        TripleOutputs hud_output; \
        [branch] if (hud_fix_hold(input.position.xy, hud_output.first)) { \
            g_synthesis_fraction = second_synthesis_fraction(); \
            bool hud_second = hud_fix_hold(input.position.xy, hud_output.second); \
            g_synthesis_fraction = -1.0; \
            [branch] if (hud_second) { \
                return hud_output; \
            } \
        } \
    }
#define XRFG_HUD_FIX_ASSIGN(input, target, compose) \
    { \
        float4 hud_color; \
        [branch] if (hud_fix_hold(input.position.xy, hud_color)) { \
            target = hud_color; \
        } else { \
            compose \
        } \
    }
#else
#define XRFG_HUD_FIX_RETURN(input)
#define XRFG_HUD_FIX_RETURN_TRIPLE(input)
#define XRFG_HUD_FIX_ASSIGN(input, target, compose) compose
#endif

// DCS Control (0036): DCS's own motion vectors (R70 Stage 2; dcs_motion.hlsl
// resamples the current frame's into this view). Compiled in only for the
// compositions built with XRFG_DCS_MOTION=1 (always with the mask), which
// D3D12FrameSynthesizer uses for a pair whose current frame carries proven
// MVs pointing at its previous capture: every other pair runs the
// compositions without, byte for byte as before 0036.
//  - t11 the resampled motion: per cell xy the residual motion (the previous
//    frame's position less the cell's, target pixels, after the rotation the
//    composition maps the previous frame with: the vector the NVIDIA flow
//    would give, the head rotation counted once), z the class byte, w flags
//    (1 an MV, 2 one surface: interpolate, 4 a uniform field); slice
//    ViewIndex * 3 the current frame's own, + 1 + output the field at that
//    output's instant, already at its fixed point (dcs_motion.hlsl).
//  - t12 the scatter (slice ViewIndex * 2 + output): what reaches each cell
//    at the output's instant from an edge cell (a key: priority, cell index).
//  - u0 the counters: per bucket of 8 bytes the pixels composed along an MV
//    and those that fell back to the flow, one pixel in 256.
//  - UseGameMotion (read by the game-motion composition alone otherwise):
//    bit 0 bound for this view, bit 1 the sky's MVs used (else its flow),
//    bit 2 a test's MVs without any check, bit 3 count this output, bits 4-5
//    the cell (4 << n pixels), bit 8 the output (two passes).
// A pixel (not the cockpit's: the mask and depth compose those) takes one of
// two candidates: the MV at its fixed point (the current frame's pixel whose
// content is here at the instant; solved per cell by the resample), or the
// scatter's (an edge cell's content arriving here, where it is its own fixed
// point): the latter where it is a model over anything else, or a surface
// over the sky. Its two frames' samples must agree (a stricter test on water,
// foliage and grass, whose look changes without their geometry moving), and a
// pixel the MV field moves uniformly whose two frames agree at the very pixel
// while the MV's samples do not is content the G-buffer does not hold (a HUD,
// a label over the world): the flow there. Where the check fails, the flow
// composition as before; in between, the two blended.
#ifndef XRFG_DCS_MOTION
#define XRFG_DCS_MOTION 0
#endif
#if XRFG_DCS_MOTION
Texture2DArray<float4> DcsMotion : register(t11);
Texture2DArray<uint> DcsMotionScatter : register(t12);
RWByteAddressBuffer DcsMotionCounters : register(u0);
static const uint kDcsMotionScatterIndexBits = 22u;

bool dcs_motion_bound() {
    return (UseGameMotion & 1u) != 0u;
}

float dcs_motion_cell() {
    return float(4u << ((UseGameMotion >> 4) & 3u));
}

// DCS Control (0128): with [ofxr] dcs_motion_focus a pair whose current frame
// has the focus view's MVs is resampled on a fine grid (the cell above, 4 px;
// the periphery's cells duplicated on it, dcs_motion.hlsl): bit 9, and in
// bits 10-11 the periphery's own cell (4 << n). The searches whose reach is
// counted in cells (dcs_motion_sky_occlusion's rings) keep the periphery's
// cell, so they reach as far as without the key. Without bit 9: the cell.
float dcs_motion_reach_cell() {
    return (UseGameMotion & 512u) != 0u ? float(4u << ((UseGameMotion >> 10) & 3u)) : dcs_motion_cell();
}

uint dcs_motion_output() {
    return (UseGameMotion >> 8) & 1u;
}

bool dcs_motion_counting() {
    return (UseGameMotion & 8u) != 0u;
}

// The class's use: 0 none (flow), 1 normal, 2 strict (water, foliage, grass).
uint dcs_motion_class_use(uint klass) {
    uint composition = klass & 7u;
    uint use = composition == 0u || composition == 1u ? 1u : (composition <= 4u ? 2u : 0u);
    return (klass & 0x80u) != 0u ? ((UseGameMotion & 2u) != 0u ? 1u : 0u) : use;
}

// The resampled motion of slice `slice` at target pixel `pixel`:
// interpolated where its cell is one surface, the cell's own at an edge; w
// the flags as integers (0: none).
float4 dcs_motion_field(float2 pixel, uint slice) {
    float2 position = (pixel - PreviousMappings[ViewIndex].TargetRect.xy + 0.5) / dcs_motion_cell();
    float4 value = DcsMotion.Load(int4(int2(floor(position)), int(slice), 0));
    float width, height, slices;
    DcsMotion.GetDimensions(width, height, slices);
    float2 interpolated = DcsMotion.SampleLevel(
        LinearClamp, float3(position / float2(width, height), float(slice)), 0.0).xy;
    uint flags = uint(value.w + 0.5);
    value.xy = (flags & 2u) != 0u ? interpolated : value.xy;
    value.w = float(flags);
    return value;
}

// DCS Control (0057): dcs_motion_moving, which kept 0033's still-tile path off
// where the MVs see motion, is gone with it. The composition's snap: a vector
// over 1/64 px moves the pixel.
static const float kDcsMotionSnap = 1.0 / 64.0;

// DCS Control (0104): dcs_motion_mask_band. The cockpit mask is conservative
// (its blocks, both frames' union, a texel of margin), so the world just
// beside the cockpit is masked and never took DCS's MVs. With the key such a
// masked pixel takes them where DCS's class atlas says world (an MV, a
// G-buffer composition other than the cockpit's) both at the pixel itself in
// the current frame and at both of the vector's ends (the previous end too:
// the cockpit is still, so the current frame's class there is the previous
// frame's cockpit as well); the MVs' colour checks still decide, for these
// pixels the strict ones on encoded values (quality_mask_band_weight). The
// cockpit's own pixels (composition 5, or no MV) keep the mask's rules.
bool quality_mask_band_world_at(float4 field) {
    uint klass = uint(field.z + 0.5);
    return field.w > 0.5 && (klass & 7u) != 5u && dcs_motion_class_use(klass) != 0u;
}

bool quality_mask_band_world(float2 pixel, float4 here) {
    bool world = false;
    [branch] if (quality_option(kQualityMaskBand) && (uint(here.w) & 1u) != 0u) {
        float t = synthesis_fraction();
        world = dcs_motion_class_use(uint(here.z + 0.5)) != 0u &&
            quality_mask_band_world_at(dcs_motion_field(pixel, ViewIndex * 3u)) &&
            quality_mask_band_world_at(dcs_motion_field(pixel - (1.0 - t) * here.xy, ViewIndex * 3u)) &&
            quality_mask_band_world_at(dcs_motion_field(pixel + t * here.xy, ViewIndex * 3u));
    }
    return world;
}

// A band pixel's samples must agree as the strict classes' (water, foliage)
// do, on encoded values: at night linear light passes the cockpit's dark
// colours as the world's.
float quality_mask_band_weight(float4 previous, float4 current) {
    float3 difference = abs(quality_encoded_rgb(previous.rgb) - quality_encoded_rgb(current.rgb));
    return 1.0 - smoothstep(6.0 / 255.0, 20.0 / 255.0, max(difference.r, max(difference.g, difference.b)));
}

// DCS Control (0104): dcs_motion_sky_occlusion. A sky pixel (the gather's
// class) whose two samples along the sky's MV differ is where something
// passed in front of the sky between the two frames: one end shows it, the
// other the sky. Their cross-fade (the MVs' composition) or the flow's
// fallback (the two frames at the pixel cross-faded) leaves a half-bright copy
// of it trailing; at night (a grey aircraft over a near-black sky) the
// linear-light colour check passed the two as alike. Where they differ by more
// than kSkyOcclusionRelative of the brighter (linear light), the frame whose
// end DCS's class atlas calls sky (the current frame's own field at the
// current end) is taken alone: the current sample where that end is sky, the
// previous one otherwise (the object arrives there only later). `color` and
// the weight 1 then; false: as before.
// The gather's class is a cell's: within a cell of the object's edge a pixel
// of the object may read as sky. So first the object's own vector is tried:
// the current frame's field at the current end and around the pixel (eight
// directions, one and three cells out); a vector of a surface m whose fixed
// point holds here (the current frame at c = pixel - (1 - t) m has that
// class and that vector, within a pixel) puts the object at this pixel at the
// instant: the pixel is composed along m (both frames' samples there,
// cross-faded as the MVs' composition does). Only where none does is the sky
// side taken.
// What the G-buffer does not hold is never forced (review, round 2): content
// drawn over the sky after the G-buffer (HUD symbology, labels, smoke and
// contrails) has the sky's class and MV, and the sky's vector does not move
// it. So nothing is forced where the two frames agree at the very pixel
// (content that stays where it is: 0057's guard, asked here in linear light),
// nor where no G-buffer surface (a class other than the sky's, with an MV) is
// found around the pixel at all: then the disagreement is not an occlusion by
// a surface, and the MVs' own colour checks decide as without the key.
static const float kSkyOcclusionRelative = 0.25;
static const float kSkyOcclusionStill = 0.1;

bool quality_object_here(float2 pixel, float4 candidate, inout bool seen, out float4 color) {
    color = float4(0.0, 0.0, 0.0, 1.0);
    bool found = false;
    uint klass = uint(candidate.z + 0.5);
    [branch] if (candidate.w > 0.5 && (klass & 0x80u) == 0u && dcs_motion_class_use(klass) != 0u) {
        seen = true;
        float t = synthesis_fraction();
        float2 m = candidate.xy;
        float4 at = dcs_motion_field(pixel - (1.0 - t) * m, ViewIndex * 3u);
        [branch] if (at.w > 0.5 && uint(at.z + 0.5) == klass && length(at.xy - m) < 1.0) {
            CameraSample before = sample_previous_target(pixel + t * m, Slice, ViewIndex);
            CameraSample after = sample_current_target(pixel - (1.0 - t) * m, Slice, ViewIndex);
            if (before.valid >= 0.5 && after.valid >= 0.5) {
                color = rgb_error(before.color, after.color) <= 24.0 / 255.0
                    ? lerp(before.color, after.color, t) : after.color;
                found = true;
            }
        }
    }
    return found;
}

bool quality_sky_occlusion(float2 pixel, float2 motion, float4 previous, float4 current, out float4 color) {
    color = current;
    bool taken = false;
    CameraSample still_previous = (CameraSample)0;
    CameraSample still_current = (CameraSample)0;
    [branch] if (quality_option(kQualitySkyOcclusion) &&
        quality_relative_error(previous, current) > kSkyOcclusionRelative) {
        still_previous = sample_previous_target(pixel, Slice, ViewIndex);
        still_current = sample_current_target(pixel, Slice, ViewIndex);
    }
    [branch] if (still_previous.valid >= 0.5 && still_current.valid >= 0.5 &&
        quality_relative_error(still_previous.color, still_current.color) > kSkyOcclusionStill) {
        float4 end = dcs_motion_field(pixel - (1.0 - synthesis_fraction()) * motion, ViewIndex * 3u);
        bool seen = false;
        taken = quality_object_here(pixel, end, seen, color);
        static const float2 directions[8] = {
            float2(1.0, 0.0), float2(-1.0, 0.0), float2(0.0, 1.0), float2(0.0, -1.0),
            float2(0.7071, 0.7071), float2(-0.7071, 0.7071), float2(0.7071, -0.7071), float2(-0.7071, -0.7071)};
        // Rings one, three, six and twelve cells out (a surface that moved far
        // left a wide trail: its current place is up to its motion away).
        [loop] for (uint ring = 0u; ring < 4u && !taken; ++ring) {
            float radius = dcs_motion_reach_cell() * (ring == 0u ? 1.0 : (ring == 1u ? 3.0 : (ring == 2u ? 6.0 : 12.0)));
            [loop] for (uint i = 0u; i < 8u && !taken; ++i) {
                taken = quality_object_here(
                    pixel, dcs_motion_field(pixel + directions[i] * radius, ViewIndex * 3u), seen, color);
            }
        }
        [branch] if (!taken && seen) {
            // The current end is sky with half a cell around it (a sample
            // next to the object's edge is filtered with it).
            float2 at = pixel - (1.0 - synthesis_fraction()) * motion;
            float reach = 0.5 * dcs_motion_reach_cell();
            bool current_sky = end.w > 0.5 && (uint(end.z + 0.5) & 0x80u) != 0u;
            [unroll] for (uint i = 0u; i < 4u; ++i) {
                float4 near = dcs_motion_field(at + directions[i] * reach, ViewIndex * 3u);
                current_sky = current_sky && near.w > 0.5 && (uint(near.z + 0.5) & 0x80u) != 0u;
            }
            color = current_sky ? current : previous;
            taken = true;
        }
    }
    return taken;
}

// DCS Control (0130): dcs_motion_cover, the composition's side (lever 2). A
// sky gather with an aircraft within reach (the scatter key's bit 31, set by
// dcs_motion.hlsl's DcsMotionNearCS for a sky cell with a model cell within
// about 16 px) is never accepted as it is when its two samples differ at all
// (encoded, beyond kCoverDiffer): a distant aircraft differs from the sky by
// less than the colour check's 16/255, which then took the sky's vector and
// cross-faded the aircraft's two places. First the aircraft's own vector is
// tried, as dcs_motion_sky_occlusion's search does (the current frame's field
// at the current end and around the pixel, one, two and three cells out: a
// surface whose fixed point holds here is composed along its vector); where
// none holds but a surface was seen, the frame whose end DCS's class map calls
// sky is taken alone (the aircraft has left, or not yet reached, this pixel).
// Content the G-buffer does not hold is left alone as there: nothing is forced
// where the two frames agree at the very pixel (kCoverStill, encoded: the HUD's
// strokes stay where they are), and nothing without a surface around. `used`:
// the vector composed along (the gather's where only one frame was taken).
static const float kCoverDiffer = 2.0 / 255.0;
static const float kCoverStill = 2.0 / 255.0;

// DCS Control (0130, live round 2): the fixed point's class test of
// quality_object_here, near rather than exact. Live (fg-cover runs
// 20261126-0507) 99.97 % of the aircraft candidates' fixed points fell on a
// cell whose class is the sky, 65 % within two cells of a cell of the
// aircraft with the same vector: DCS's class and MVs cover only part of what
// is drawn of a distant aircraft (DLSS spreads its edges), so the current end
// lands on drawn aircraft the G-buffer calls sky. A fixed point within two
// cells of such a cell (the candidate's class, its vector within a pixel)
// counts, but then only where the two frames' samples agree: on the
// aircraft both show it; behind or ahead of it one shows the sky, and the
// one-frame rule below decides as before.
bool quality_cover_object(float2 pixel, float4 candidate, inout bool seen, out float4 color, out float2 used) {
    used = candidate.xy;
    color = float4(0.0, 0.0, 0.0, 1.0);
    bool found = quality_object_here(pixel, candidate, seen, color);
    uint klass = uint(candidate.z + 0.5);
    [branch] if (!found && candidate.w > 0.5 && (klass & 0x80u) == 0u && dcs_motion_class_use(klass) != 0u) {
        float t = synthesis_fraction();
        float2 m = candidate.xy;
        float2 end = pixel - (1.0 - t) * m;
        float reach = dcs_motion_reach_cell();
        bool near = false;
        static const float2 around[8] = {
            float2(1.0, 0.0), float2(-1.0, 0.0), float2(0.0, 1.0), float2(0.0, -1.0),
            float2(1.0, 1.0), float2(-1.0, 1.0), float2(1.0, -1.0), float2(-1.0, -1.0)};
        [loop] for (uint ring = 1u; ring <= 2u && !near; ++ring) {
            [loop] for (uint i = 0u; i < 8u && !near; ++i) {
                float4 at = dcs_motion_field(end + around[i] * reach * float(ring), ViewIndex * 3u);
                near = at.w > 0.5 && uint(at.z + 0.5) == klass && length(at.xy - m) < 1.0;
            }
        }
        [branch] if (near) {
            CameraSample before = sample_previous_target(pixel + t * m, Slice, ViewIndex);
            CameraSample after = sample_current_target(end, Slice, ViewIndex);
            [branch] if (before.valid >= 0.5 && after.valid >= 0.5 &&
                max3(abs(quality_encoded_rgb(before.color.rgb) - quality_encoded_rgb(after.color.rgb))) <= 8.0 / 255.0) {
                color = lerp(before.color, after.color, t);
                found = true;
            }
        }
    }
    return found;
}

bool quality_cover_sky(float2 pixel, float2 motion, float4 previous, float4 current, out float4 color, out float2 used,
    out bool object) {
    color = current;
    used = motion;
    object = false;
    bool taken = false;
    bool differs = max3(abs(quality_encoded_rgb(previous.rgb) - quality_encoded_rgb(current.rgb))) > kCoverDiffer;
    CameraSample still_previous = (CameraSample)0;
    CameraSample still_current = (CameraSample)0;
    [branch] if (differs) {
        still_previous = sample_previous_target(pixel, Slice, ViewIndex);
        still_current = sample_current_target(pixel, Slice, ViewIndex);
    }
    [branch] if (still_previous.valid >= 0.5 && still_current.valid >= 0.5 &&
        max3(abs(quality_encoded_rgb(still_previous.color.rgb) - quality_encoded_rgb(still_current.color.rgb))) >
            kCoverStill) {
        float t = synthesis_fraction();
        float4 end = dcs_motion_field(pixel - (1.0 - t) * motion, ViewIndex * 3u);
        bool seen = false;
        taken = quality_cover_object(pixel, end, seen, color, used);
        static const float2 directions[8] = {
            float2(1.0, 0.0), float2(-1.0, 0.0), float2(0.0, 1.0), float2(0.0, -1.0),
            float2(0.7071, 0.7071), float2(-0.7071, 0.7071), float2(0.7071, -0.7071), float2(-0.7071, -0.7071)};
        [loop] for (uint ring = 1u; ring <= 3u && !taken; ++ring) {
            float radius = dcs_motion_reach_cell() * float(ring);
            [loop] for (uint i = 0u; i < 8u && !taken; ++i) {
                taken = quality_cover_object(
                    pixel, dcs_motion_field(pixel + directions[i] * radius, ViewIndex * 3u), seen, color, used);
            }
        }
        object = taken;
        [branch] if (!taken && seen) {
            float2 at = pixel - (1.0 - t) * motion;
            float reach = 0.5 * dcs_motion_reach_cell();
            bool current_sky = end.w > 0.5 && (uint(end.z + 0.5) & 0x80u) != 0u;
            [unroll] for (uint i = 0u; i < 4u; ++i) {
                float4 near = dcs_motion_field(at + directions[i] * reach, ViewIndex * 3u);
                current_sky = current_sky && near.w > 0.5 && (uint(near.z + 0.5) & 0x80u) != 0u;
            }
            color = current_sky ? current : previous;
            used = motion;
            taken = true;
        }
    }
    return taken;
}

// DCS Control (0129, dev only): the frame-generation diagnosis dump. With
// UseGameMotion bit 28 (set by the synthesizer only for a pair it dumps, and
// only with the _extras twin bound: XRFG_FG_EXTRAS) every pixel of the dump
// rectangle writes what dcs_motion_pixel decided into the u0 buffer (which is
// then the synthesizer's diagnosis buffer, its first 128 bytes the counters):
// at byte 128 the rectangle (x0, y0, width, height in target pixels), at 144
// the magic 'FGDG' and the records' byte offset; one record of two words per
// pixel and output, (output * height + y) * width + x:
//   word 0: bits 0-3 the path (1 cockpit mask, 2 no usable MV (class or
//           none), 3 the samples outside an image, 4 the gather's MV, 5 the
//           scatter's MV; 0 not evaluated), 4-6 the gather's cell flags
//           (1 MV, 2 one surface, 4 uniform field), 7 the mask band, 8-15 the
//           gather's class byte, 16-23 the scatter candidate's class, 24 a
//           scatter key, 25 the candidate consistent, 26 the candidate taken,
//           27 dcs_motion_sky_occlusion forced the colour, 28 the
//           still-content guard lowered the weight, 29 the strict check,
//           30 the gather on the sky, 31 mask_here >= 0.75;
//   word 1: unorm8 x4: the final weight, the colour check's weight (before
//           the guard, the band and the sky rule), the disagreement (0-1),
//           the mask value.
// Without the bit (every pair the synthesizer does not dump, and every
// composition built without the _extras twin) nothing here runs.
// DCS Control (0130): four words a record (16 bytes; the dump's json says
// "recordBytes"): word 2 the vector the composition used (f16 x, y: the
// gather's, the scatter's or dcs_motion_cover's aircraft vector), word 3
// bit 0 dcs_motion_cover composed along an aircraft's vector, bit 1 it took
// one frame alone, bit 2 the scatter key's "aircraft within reach" bit.
#if XRFG_FG_EXTRAS && !XRFG_FG_COVER_ONLY // DCS Control (0130): not in the _cover twins
static const uint kDcsMotionDiagBit = 1u << 28;
static const uint kDcsMotionDiagRecordBytes = 16u;
void dcs_motion_diag_write(uint2 pixel, uint output, uint word0, float weight, float check_weight,
    float disagreement, float mask, float2 used, uint word3) {
    [branch] if ((UseGameMotion & kDcsMotionDiagBit) != 0u) {
        uint4 rect = DcsMotionCounters.Load4(128);
        uint4 info = DcsMotionCounters.Load4(144);
        [branch] if (info.x == 0x47444746u && pixel.x >= rect.x && pixel.y >= rect.y &&
            pixel.x < rect.x + rect.z && pixel.y < rect.y + rect.w && output < 2u) {
            uint index = (output * rect.w + (pixel.y - rect.y)) * rect.z + (pixel.x - rect.x);
            uint packed = uint(round(saturate(weight) * 255.0)) | (uint(round(saturate(check_weight) * 255.0)) << 8) |
                (uint(round(saturate(disagreement) * 255.0)) << 16) | (uint(round(saturate(mask) * 255.0)) << 24);
            uint used_bits = f32tof16(used.x) | (f32tof16(used.y) << 16);
            DcsMotionCounters.Store4(info.y + index * kDcsMotionDiagRecordBytes, uint4(word0, packed, used_bits, word3));
        }
    }
}
#endif

// The MVs' composition of the pixel at `position` at this instant (`color`) and how
// far it holds: 1 it alone, 0 the flow's as before, between the two blended.
float dcs_motion_pixel(float2 position, uint output, bool count, out float4 color) {
    color = float4(0.0, 0.0, 0.0, 1.0);
    float weight = 0.0;
    uint diag_word = 0u;              // DCS Control (0129)
    float diag_check = 0.0;
    float diag_disagreement = 0.0;
    float diag_mask = 0.0;
    float2 diag_used = float2(0.0, 0.0); // DCS Control (0130)
    uint diag_cover = 0u;
#if XRFG_HUD_FIX
    bool hud_refused = false;
    float4 hud_color = float4(0.0, 0.0, 0.0, 1.0);
#endif
    uint2 integer_pixel = uint2(position);
    [branch] if (dcs_motion_bound() && cockpit_mask_bound() && repeated_capture_flag() == 0 &&
        integer_pixel.x < Width && integer_pixel.y < Height && Slice < ArraySize) {
        float2 pixel = float2(integer_pixel);
        float t = synthesis_fraction();
        bool eligible = false;
        // DCS Control (0104): dcs_motion_mask_band, the world in the mask's margin.
        float mask_here = cockpit_mask_at(pixel);
        bool band = false;
        [branch] if (mask_here >= 0.75 && quality_option(kQualityMaskBand)) {
            band = quality_mask_band_world(pixel, dcs_motion_field(pixel, ViewIndex * 3u + 1u + output));
        }
        diag_mask = mask_here; // DCS Control (0129)
        diag_word = 1u | (band ? 0x80u : 0u) | (mask_here >= 0.75 ? 0x80000000u : 0u);
        [branch] if (mask_here < 0.75 || band) {
            // The gather: the MV at its fixed point for this instant.
            float4 here = dcs_motion_field(pixel, ViewIndex * 3u + 1u + output);
            uint here_class = uint(here.z + 0.5);
            uint here_flags = uint(here.w);
            uint use = (here_flags & 1u) != 0u ? dcs_motion_class_use(here_class) : 0u;
            // Below the snap, none (exactly the two frames at the pixel).
            float2 motion = dot(here.xy, here.xy) > kDcsMotionSnap * kDcsMotionSnap ? here.xy : float2(0.0, 0.0);
            bool same_field = (here_flags & 4u) != 0u;
            bool scattered = false; // DCS Control (0104)
            // DCS Control (0129): no usable MV until one is found below.
            diag_word = (diag_word & 0x80000080u) | 2u | ((here_flags & 7u) << 4) | ((here_class & 0xFFu) << 8);
            // The scatter: an edge cell's content arriving here.
            float2 rect_cells = ceil(PreviousMappings[ViewIndex].TargetRect.zw / dcs_motion_cell());
            int2 cell = int2(floor((pixel - PreviousMappings[ViewIndex].TargetRect.xy + 0.5) / dcs_motion_cell()));
            uint key = DcsMotionScatter.Load(int4(cell, int(ViewIndex * 2u + output), 0));
            // DCS Control (0130): bit 31 is dcs_motion_cover's "an aircraft
            // within reach" (never set without the key), not the key's. In the
            // compositions without the quality options (quality_option false)
            // this compiles out: their bytes are as before 0130.
            const bool aircraft_near = quality_option(kQualityCover) && (key & 0x80000000u) != 0u;
            key &= quality_option(kQualityCover) ? 0x7FFFFFFFu : 0xFFFFFFFFu;
            diag_cover = aircraft_near ? 4u : 0u;
            [branch] if (key != 0u) {
                uint index = key & ((1u << kDcsMotionScatterIndexBits) - 1u);
                uint priority = key >> kDcsMotionScatterIndexBits;
                uint grid_width = max(uint(rect_cells.x), 1u);
                float4 source = DcsMotion.Load(
                    int4(int(index % grid_width), int(index / grid_width), int(ViewIndex * 3u), 0));
                uint source_class = uint(source.z + 0.5);
                // Its own fixed point here: the content at the current pixel
                // it comes from moves with it.
                float4 check = dcs_motion_field(pixel - (1.0 - t) * source.xy, ViewIndex * 3u);
                bool consistent = source.w > 0.5 && check.w > 0.5 && uint(check.z + 0.5) == source_class &&
                    length(check.xy - source.xy) < 1.0 && length(source.xy - motion) >= 1.0;
                // In front of the gather's: a model over anything else, a
                // surface over the sky or over nothing usable.
                uint gather_priority = use == 0u || (here_class & 0x80u) != 0u ? 0u
                    : ((here_class & 7u) == 1u ? 2u : 1u);
                diag_word |= ((source_class & 0xFFu) << 16) | (1u << 24) | (consistent ? (1u << 25) : 0u); // 0129
                [branch] if (consistent && priority > gather_priority) {
                    motion = source.xy;
                    use = dcs_motion_class_use(source_class);
                    same_field = false;
                    scattered = true; // DCS Control (0104)
                    diag_word |= 1u << 26; // DCS Control (0129)
                }
            }
            [branch] if (use != 0u) {
                CameraSample previous = final_previous_target(pixel + t * motion, Slice, ViewIndex); // 0141
                CameraSample current = final_current_target(pixel - (1.0 - t) * motion, Slice, ViewIndex);
                diag_word = (diag_word & ~0xFu) | 3u; // DCS Control (0129)
                [branch] if (previous.valid >= 0.5 && current.valid >= 0.5) {
                    eligible = true;
                    diag_word = (diag_word & ~0xFu) | (scattered ? 5u : 4u); // DCS Control (0129)
                    diag_used = motion; // DCS Control (0130)
                    color = saturate(lerp(previous.color, current.color, t));
#if XRFG_HUD_FIX
                    hud_refused = hud_fix_refuse(pixel, pixel + t * motion, pixel - (1.0 - t) * motion,
                        previous, current, hud_color);
#endif
                    if ((UseGameMotion & 4u) != 0u) {
                        weight = 1.0;
                    } else {
                        // DCS Control (0130): a cell dcs_motion_cover gave a model's
                        // vector (flags bit 8) keeps the normal check: the strict
                        // one lowered the textured sky's halo band beside an orbited
                        // aircraft (1.86 -> 1.54) but made smoke trailing an
                        // aircraft worse than without the key (trail 14.2 -> 21.2).
                        bool strict = use == 2u;
                        const bool sky_gather = !scattered && (here_class & 0x80u) != 0u; // 0104
                        float disagreement = quality_mv_check_error(previous.color, current.color, sky_gather);
                        // DCS Control (0104): dcs_motion_sky_occlusion. On the
                        // sky the check compares encoded values, as on a UNORM
                        // image (Quad Views' focus layer): in linear light a
                        // dark HUD stroke or aircraft passes as the night sky.
                        [branch] if (quality_option(kQualitySkyOcclusion) && !scattered &&
                            (here_class & 0x80u) != 0u) {
                            disagreement = max3(abs(quality_encoded_rgb(previous.color.rgb) -
                                quality_encoded_rgb(current.color.rgb)));
                        }
                        weight = 1.0 - smoothstep(strict ? 6.0 / 255.0 : 16.0 / 255.0,
                                           strict ? 20.0 / 255.0 : 48.0 / 255.0, disagreement);
                        // DCS Control (0129)
                        diag_check = weight;
                        diag_disagreement = disagreement;
                        diag_word |= (strict ? (1u << 29) : 0u) | (sky_gather ? (1u << 30) : 0u);
                        const float diag_before_guard = weight;
                        // Content the MVs do not hold over a uniformly moving
                        // surface: the two frames agree at the very pixel,
                        // the MV's samples show something else.
                        [branch] if (weight > 0.0 && same_field && dot(motion, motion) > 1.0) {
                            CameraSample same_previous = sample_previous_target(pixel, Slice, ViewIndex);
                            CameraSample same_current = sample_current_target(pixel, Slice, ViewIndex);
                            if (same_previous.valid >= 0.5 && same_current.valid >= 0.5) {
                                float still = 1.0 - smoothstep(4.0 / 255.0, 10.0 / 255.0,
                                    quality_mv_check_error(same_previous.color, same_current.color, sky_gather)); // 0104
                                float differs = smoothstep(16.0 / 255.0, 40.0 / 255.0,
                                    quality_mv_check_error(color, lerp(same_previous.color, same_current.color, t), sky_gather));
                                weight *= 1.0 - still * differs;
                            }
                        }
                        diag_word |= weight < diag_before_guard - 0.004 ? (1u << 28) : 0u; // DCS Control (0129)
                        // DCS Control (0104): dcs_motion_mask_band's stricter check.
                        [branch] if (band) {
                            weight = min(weight, quality_mask_band_weight(previous.color, current.color));
                        }
                        // DCS Control (0130): dcs_motion_cover's side, first.
                        bool covered = false;
                        [branch] if (quality_option(kQualityCover) && aircraft_near && !scattered &&
                            (here_class & 0x80u) != 0u) {
                            float4 cover_color;
                            float2 cover_used;
                            bool cover_object;
                            [branch] if (quality_cover_sky(pixel, motion, previous.color, current.color, cover_color,
                                    cover_used, cover_object)) {
                                color = saturate(cover_color);
                                weight = 1.0;
                                covered = true;
                                diag_used = cover_used;
                                diag_cover |= cover_object ? 1u : 2u;
                                diag_word |= 1u << 27; // DCS Control (0129)
                            }
                        }
                        // DCS Control (0104): dcs_motion_sky_occlusion.
                        [branch] if (!covered && !scattered && (here_class & 0x80u) != 0u) {
                            float4 sky_color;
                            if (quality_sky_occlusion(pixel, motion, previous.color, current.color, sky_color)) {
                                color = saturate(sky_color);
                                weight = 1.0;
                                diag_word |= 1u << 27; // DCS Control (0129)
                            }
                        }
                    }
                }
            }
        }
#if XRFG_HUD_FIX
        if (hud_refused) {
            color = hud_color;
            weight = 1.0;
        }
#endif
#if XRFG_FG_EXTRAS && !XRFG_FG_COVER_ONLY // DCS Control (0130): not in the _cover twins
        dcs_motion_diag_write(integer_pixel, output, diag_word, weight, diag_check, diag_disagreement, diag_mask,
            diag_used, diag_cover);
#endif
        // One pixel in 256, spread over 16 buckets.
        [branch] if (count && eligible && ((integer_pixel.x | integer_pixel.y) & 15u) == 0u) {
            uint bucket = (((integer_pixel.x >> 4) ^ (integer_pixel.y >> 4)) & 15u) * 8u;
            DcsMotionCounters.InterlockedAdd(bucket + (weight >= 0.5 ? 0u : 4u), 1u);
        }
    }
    return weight;
}
#define XRFG_DCS_MOTION_COMPOSE(input, composed) \
    { \
        float4 motion_color; \
        float motion_weight = dcs_motion_pixel(input.position.xy, dcs_motion_output(), dcs_motion_counting(), motion_color); \
        motion_color = foveated_alpha(input.position.xy, motion_color); \
        [branch] if (motion_weight >= 0.999) { \
            return motion_color; \
        } \
        float4 flow_color = composed; \
        return motion_weight > 0.0 ? saturate(lerp(flow_color, motion_color, motion_weight)) : flow_color; \
    }
#define XRFG_DCS_MOTION_ASSIGN(input, target, output, count, composed) \
    { \
        float4 motion_color; \
        float motion_weight = dcs_motion_pixel(input.position.xy, output, count, motion_color); \
        motion_color = foveated_alpha(input.position.xy, motion_color); \
        [branch] if (motion_weight >= 0.999) { \
            target = motion_color; \
        } else { \
            float4 flow_color = composed; \
            target = motion_weight > 0.0 ? saturate(lerp(flow_color, motion_color, motion_weight)) : flow_color; \
        } \
    }
#else
#define XRFG_DCS_MOTION_COMPOSE(input, composed) return composed;
#define XRFG_DCS_MOTION_ASSIGN(input, target, output, count, composed) target = composed;
#endif

// DCS VR Control (0010): smooth mouse cursor. DCS draws its VR cursor as a
// small view-locked sprite after DLSS. Flow cannot carry a sprite that moves
// further than its own size between two real frames - each generated pixel
// samples the flow at its own position, and no vector there lands on the
// sprite - so it shows faded at both places. With the gate's record for this
// pair (smooth_cursor.hlsl) a second, small draw after the composition
// redoes the pixels around both real frames' cursors: every sample that
// lands on one frame's cursor is taken from the other frame instead, which
// removes both stale copies, and the cursor is drawn once more where it is at
// this synthetic's instant, copied pixel for pixel from the current real
// frame. The composition itself is untouched.
// Positions are template-box top-left corners in each frame's own image;
// view-locked, so the instant's position needs no head-pose mapping, and the
// previous frame's copy is found in the previous frame's own coordinates, so
// the head-rotation warp of that frame moves nothing it should not.
static const uint kCursorTemplateSize = 32;
static const uint kCursorTemplateTexels = 1024;
static const uint kCursorCompositeBase = 160;

struct CursorPlacement {
    float2 position;
    float scale;
    uint template_index;
};

struct CursorComposite {
    CursorPlacement previous;
    CursorPlacement current;
    uint valid;
    // DCS Control (0082): the sprite's colour in the current frame, or zero
    // (see cursor_soft).
    float3 reference;
};

CursorComposite load_cursor_composite(uint view) {
    CursorComposite output = (CursorComposite)0;
    uint record = (kCursorCompositeBase + min(view, 1u) * 16u) * 4u;
    uint4 first = CursorState.Load4(record);
    uint4 second = CursorState.Load4(record + 16u);
    uint last = CursorState.Load(record + 32u);
    output.valid = first.x;
    output.previous.position = asfloat(first.yz);
    output.current.position = float2(asfloat(first.w), asfloat(second.x));
    output.previous.template_index = second.y;
    output.current.template_index = second.z;
    output.previous.scale = max(asfloat(second.w), 0.25);
    output.current.scale = max(asfloat(last), 0.25);
    output.reference = asfloat(CursorState.Load3(record + 36u));
    return output;
}

float cursor_texel_alpha(uint template_index, int2 texel) {
    // A branch, not a select: HLSL evaluates both sides of ?:, and every
    // pixel would then read the buffer.
    float alpha = 0.0;
    [branch] if (all(texel >= int2(0, 0)) &&
        all(texel < int2(int(kCursorTemplateSize), int(kCursorTemplateSize)))) {
        alpha = float(CursorTemplates[min(template_index, 15u) * kCursorTemplateTexels +
            uint(texel.y) * kCursorTemplateSize + uint(texel.x)] >> 24) / 255.0;
    }
    return alpha;
}

int2 cursor_texel(CursorPlacement cursor, float2 coordinate) {
    return int2(floor((coordinate - cursor.position + 0.5) / cursor.scale));
}

// Whether the sprite reaches `coordinate` of its own frame, with a pixel and
// a half to spare for the filtering that spreads it past its texels.
bool cursor_covers(CursorPlacement cursor, float2 coordinate) {
    float2 relative = coordinate - cursor.position;
    float reach = float(kCursorTemplateSize) * cursor.scale;
    float coverage = 0.0;
    if (all(relative >= float2(-2.0, -2.0)) && all(relative <= float2(reach + 2.0, reach + 2.0))) {
        [unroll] for (int dy = -1; dy <= 1; ++dy) {
            [unroll] for (int dx = -1; dx <= 1; ++dx) {
                coverage = max(coverage, cursor_texel_alpha(
                    cursor.template_index,
                    cursor_texel(cursor, coordinate + float2(float(dx), float(dy)) * 1.5)));
            }
        }
    }
    return coverage > 0.0;
}

// DCS Control (0082), `[ofxr] cursor_follow_mouse` (the gate then gives the
// sprite's colour as the current frame holds it; zero without the key, and
// everything below is as before). The game draws the cockpit cursor fatter
// and softer than its image wherever it lies on a near surface or comes from
// a coarser layer: bars of 7 to 8 pixels for the template's 5, with a soft
// rim. Taken out and redrawn by the template's texels alone, the rim stayed
// behind at both real places and the redrawn cursor was a thinner one
// (measured on real frames: 140 wrong pixels a pair for a cursor of 460).
// So, further out than the template's texels (half a texel more), a pixel
// that has the sprite's colour belongs to the sprite, by as much as it has
// it: its chromaticity within 0.12 of the sprite's in full, none from 0.36,
// times its brightness against half the sprite's. The template's own texels
// count as before whatever their colour (the cross's dark end caps).
bool cursor_soft(CursorComposite cursor) {
    return cursor.reference.r + cursor.reference.g + cursor.reference.b > 0.0;
}

// DCS Control (0090): known limits of the cursor's redraw as flown on
// 2026-11-15 and 16. A comment only, nothing is changed.
// - A cross arm lying on a bright green line of the HUD is drawn dark or
//   washed out for one synthetic frame: 3 of 54 synthetic frames with two
//   layers and 2 of 54 composed, per eye, with 37 to 53 % of the arm's
//   yellow gone in that frame. The sprite is told from the scene by how
//   close a pixel's colour is to its own (the test below), and yellow on
//   bright green fails it. A second criterion would bring its own
//   look-alikes; none was tried.
// - Over bright cockpit areas the cursor is redrawn less often, and less
//   with two layers than composed (237 of 450 pairs against 696 of 900 in
//   one stretch low in the cockpit). The game draws it soft and fat there,
//   its match with the template is weak and the pair is refused before
//   this test is reached ("score too low"). A refused pair shows the
//   interpolated cursor, a fainter smeared cross, never a cross in a wrong
//   place.
float cursor_likeness(float3 colour, float3 reference) {
    float3 chroma = colour / max(colour.r + colour.g + colour.b, 1.0e-4);
    float3 wanted = reference / max(reference.r + reference.g + reference.b, 1.0e-4);
    float3 apart = abs(chroma - wanted);
    float hue = saturate(1.0 - (apart.r + apart.g + apart.b - 0.12) / 0.24);
    float level = dot(colour, float3(0.2126, 0.7152, 0.0722)) /
        max(0.5 * dot(reference, float3(0.2126, 0.7152, 0.0722)), 1.0e-4);
    return hue * saturate(level);
}

// As cursor_covers, further out and finer: whether a texel of the template
// lies within the soft reach of `coordinate`, and the way to the nearest one
// (`toward`, pixels; zero on the template itself). The reach is two and a
// half texels: in the periphery part of a composed image the cross's bars are
// 15 pixels wide where the template's are 6 (measured, real frames), and a
// matte half a texel wide left the rest behind at both real places with a
// dark moat between (more wrong pixels than the flow alone left).
static const float kCursorSoftReach = 2.5;

bool cursor_reaches(CursorPlacement cursor, float2 coordinate, out float2 toward) {
    toward = float2(0.0, 0.0);
    float2 relative = coordinate - cursor.position;
    float side = float(kCursorTemplateSize) * cursor.scale;
    float reach = 1.5 + kCursorSoftReach * cursor.scale;
    float nearest = 1.0e9;
    [branch] if (all(relative >= float2(-reach - 0.5, -reach - 0.5)) &&
        all(relative <= float2(side + reach + 0.5, side + reach + 0.5))) {
        [unroll] for (int dy = -3; dy <= 3; ++dy) {
            [unroll] for (int dx = -3; dx <= 3; ++dx) {
                float2 offset = float2(float(dx), float(dy)) * (reach / 3.0);
                float apart = dot(offset, offset);
                if (apart < nearest && cursor_texel_alpha(
                        cursor.template_index, cursor_texel(cursor, coordinate + offset)) > 0.0) {
                    nearest = apart;
                    toward = offset;
                }
            }
        }
    }
    return nearest < 1.0e8;
}

// How much a difference between the two frames at one place is the sprite's
// colour: the sprite's faint rim over a dark panel has the panel's hue, not
// the sprite's, but what it adds to the other frame's pixel has (full from
// 12 % of the sprite's brightness: linear values, a fifth of that is plain
// to see).
float cursor_tint(float3 difference, float3 reference) {
    float3 added = max(difference, float3(0.0, 0.0, 0.0));
    float3 chroma = added / max(added.r + added.g + added.b, 1.0e-5);
    float3 wanted = reference / max(reference.r + reference.g + reference.b, 1.0e-4);
    float3 apart = abs(chroma - wanted);
    float hue = saturate(1.0 - (apart.r + apart.g + apart.b - 0.12) / 0.24);
    float level = dot(added, float3(0.2126, 0.7152, 0.0722)) /
        max(0.12 * dot(reference, float3(0.2126, 0.7152, 0.0722)), 1.0e-5);
    return hue * saturate(level);
}

// How much a pixel beyond the template's texels belongs to the sprite: it has
// the sprite's colour, or has it more than the other frame's pixel there, and
// the pixel half way to the template has it (a thing of the same colour that
// only lies near the cursor does not join it). `other`: the other frame's
// pixel at the place.
float cursor_soft_amount(CursorComposite cursor, CursorPlacement placement, float2 coordinate,
    float3 colour, float3 other, bool previous) {
    float2 toward = float2(0.0, 0.0);
    float amount = max(cursor_likeness(colour, cursor.reference),
        cursor_tint(colour - other, cursor.reference));
    bool hit = false;
    // (Nested: && evaluates both sides, and the probes are the cost.)
    [branch] if (amount > 0.02) {
        [branch] if (cursor_reaches(placement, coordinate, toward)) {
            float2 between = coordinate + 0.5 * toward;
            float3 middle = colour;
            [branch] if (previous) {
                middle = bilinear_previous_source(between, Slice).rgb;
            } else {
                middle = bilinear_current_source(between, Slice).rgb;
            }
            hit = cursor_likeness(middle, cursor.reference) > 0.3;
        }
    }
    return hit ? amount : 0.0;
}

void cursor_pair_hits(
    CursorComposite cursor,
    float2 previous_source,
    float2 current_coordinate,
    float4 previous_colour,
    float4 current_colour,
    out bool previous_hit,
    out bool current_hit) {
    previous_hit = cursor_covers(cursor.previous, previous_source);
    current_hit = cursor_covers(cursor.current, current_coordinate);
    [branch] if (cursor_soft(cursor)) { // DCS Control (0082)
        previous_hit = previous_hit || cursor_soft_amount(cursor, cursor.previous, previous_source,
            previous_colour.rgb, current_colour.rgb, true) > 0.3;
        current_hit = current_hit || cursor_soft_amount(cursor, cursor.current, current_coordinate,
            current_colour.rgb, previous_colour.rgb, false) > 0.3;
    }
}

// A pair of samples with the cursor taken out: where one frame's sample lands
// on that frame's cursor and the other's does not, both use the other's.
// Where both land on a cursor they are left (the redraw covers that overlap:
// it lies between the two positions; with the key, see cursor_fill). The
// previous sample is named in the previous frame's own coordinates. Returns
// whether both landed on a cursor.
bool cursor_clean_pair(
    CursorComposite cursor,
    float2 previous_source,
    float2 current_coordinate,
    inout float4 previous_colour,
    inout float4 current_colour) {
    bool both = false;
    if (cursor.valid != 0u) {
        bool previous_hit = false;
        bool current_hit = false;
        cursor_pair_hits(cursor, previous_source, current_coordinate, previous_colour, current_colour,
            previous_hit, current_hit);
        if (previous_hit && !current_hit) {
            previous_colour = current_colour;
        } else if (current_hit && !previous_hit) {
            current_colour = previous_colour;
        }
        both = previous_hit && current_hit;
    }
    return both;
}

// The pixels the cursor pass redraws: both real frames' template boxes (the
// previous one in the current frame's coordinates, which for a view-locked
// cursor are the same image coordinates) and this margin around them. In it
// the composition keeps to the camera mapping alone, with the cursor taken
// out of both samples: the optical flow, measured on images that contain the
// sprite, follows the sprite there instead of the scene behind it, and the
// scene behind a cockpit cursor is still.
static const float kCursorRegionMargin = 24.0;

// Foveated layers, round 4 (only with SynthesisFlags bit 3): the previous
// frame's cursor position in the current frame's image by its tangent. A
// focus layer's field of view moves with the gaze between the two frames, so
// "the same image coordinates" no longer holds for a view-locked cursor; its
// tangent does (smooth_cursor.hlsl, cursor_tangent / cursor_position). With
// equal fields of view this is the same position.
float2 cursor_previous_by_tangent(CursorComposite cursor) {
    CameraMapping mapping = PreviousMappings[ViewIndex];
    float2 uv = (cursor.previous.position - mapping.SourceRect.xy) /
        max(mapping.SourceRect.zw, float2(1.0, 1.0));
    float2 tangent = float2(
        lerp(mapping.SourceTangents.x, mapping.SourceTangents.y, uv.x),
        lerp(mapping.SourceTangents.z, mapping.SourceTangents.w, uv.y));
    float width = max(mapping.TargetTangents.y - mapping.TargetTangents.x, 1.0e-7);
    float height = mapping.TargetTangents.w - mapping.TargetTangents.z;
    height = height < 0.0 ? min(height, -1.0e-7) : max(height, 1.0e-7);
    float2 target_uv = float2(
        (tangent.x - mapping.TargetTangents.x) / width,
        (tangent.y - mapping.TargetTangents.z) / height);
    return mapping.TargetRect.xy + target_uv * mapping.TargetRect.zw;
}

float4 cursor_region(CursorComposite cursor) {
    float2 previous_in_target = cursor.previous.position -
        PreviousMappings[ViewIndex].SourceRect.xy +
        PreviousMappings[ViewIndex].TargetRect.xy;
    [branch] if (foveated_alpha_flag()) { // foveated layers, round 4
        previous_in_target = cursor_previous_by_tangent(cursor);
    }
    float2 low = min(previous_in_target, cursor.current.position) - kCursorRegionMargin;
    float2 high = max(
        previous_in_target + float(kCursorTemplateSize) * cursor.previous.scale,
        cursor.current.position + float(kCursorTemplateSize) * cursor.current.scale) +
        kCursorRegionMargin;
    return float4(low, high);
}

// The cursor where it is at this synthetic's instant: the current frame's own
// pixels, moved by a whole number of pixels so they stay exactly as drawn.
float4 cursor_draw(CursorComposite cursor, float2 pixel, float4 colour) {
    float4 output = colour;
    if (cursor.valid != 0u) {
        float2 previous_in_target = cursor.previous.position -
            PreviousMappings[ViewIndex].SourceRect.xy +
            PreviousMappings[ViewIndex].TargetRect.xy;
        [branch] if (foveated_alpha_flag()) { // foveated layers, round 4
            previous_in_target = cursor_previous_by_tangent(cursor);
        }
        float2 at = lerp(previous_in_target, cursor.current.position, synthesis_fraction());
        float2 source = pixel - round(at - cursor.current.position);
        float alpha = cursor_texel_alpha(
            cursor.current.template_index, cursor_texel(cursor.current, source));
        bool inside = all(source >= float2(0.0, 0.0)) &&
            source.x < float(Width) && source.y < float(Height);
        // DCS Control (0082): the sprite's soft rim (see cursor_soft).
        // The template's own texels in full, the half-transparent ones too:
        // in the frame the cross's end caps are as solid as its bars.
        [branch] if (cursor_soft(cursor) && inside && alpha < 1.0) {
            if (alpha > 0.0) {
                alpha = 1.0;
            } else if (cursor_covers(cursor.current, source)) {
                // The pixel and a half around the template's texels that is
                // taken out of both frames: the cross's dark outline lies
                // there, and it travels with the cross. Where the previous
                // frame shows the same there without its cursor, there is no
                // outline, and what is behind stays where it is.
                MappedCoordinate earlier = map_target_to_source(source, PreviousMappings[ViewIndex]);
                alpha = 1.0;
                [branch] if (earlier.valid >= 0.5 && !cursor_covers(cursor.previous, earlier.coordinate)) {
                    float3 apart = abs(CurrentFrame.Load(int4(int2(source), int(Slice), 0)).rgb -
                        bilinear_previous_source(earlier.coordinate, Slice).rgb);
                    alpha = saturate((max(apart.r, max(apart.g, apart.b)) - 0.01) / 0.02);
                }
            } else {
                float3 seen = CurrentFrame.Load(int4(int2(source), int(Slice), 0)).rgb;
                // Its faint rim too: the frame's own pixel in full from a
                // quarter of the sprite's share (what lies behind is still;
                // a rim blended a second time came out as a dark line).
                alpha = saturate(4.0 * cursor_soft_amount(cursor, cursor.current, source, seen,
                    sample_previous_target(source, Slice, ViewIndex).color.rgb, false));
            }
        }
        if (alpha > 0.0 && inside) {
            output = saturate(lerp(
                output,
                CurrentFrame.Load(int4(int2(source), int(Slice), 0)),
                alpha));
        }
        // Foveated layers, round 8: a cursor cut by the focus image's border
        // in the current frame (it is leaving the image, or the image moved
        // off it): the pixels the current frame does not hold are taken from
        // the previous frame, where the box lies further inside. The same
        // texel of the sprite, in the previous frame's own pixels.
        [branch] if (alpha > 0.0 && !inside && foveated_alpha_flag()) {
            float2 earlier = source + round(cursor.previous.position - cursor.current.position);
            bool held = all(earlier >= float2(0.0, 0.0)) &&
                earlier.x < float(Width) && earlier.y < float(Height);
            if (held) {
                float4 colour = PreviousFrame.Load(int4(int2(earlier), int(Slice), 0));
                // The alpha is the current frame's (foveated_alpha).
                output = saturate(lerp(output, float4(colour.rgb, output.a), alpha));
            }
        }
    }
    return output;
}

struct FullscreenVertex {
    float4 position : SV_Position;
};

// DCS Control (0016): the vertex buffer holds one region of this many
// vertices per target view (kMaskVerticesPerView in
// d3d12_frame_synthesizer.cpp); the draw starts at vertex 0 and the shader
// adds the region itself, since whether SV_VertexID includes
// StartVertexLocation is not something to rely on.
static const uint kMaskVerticesPerView = 3072u;

FullscreenVertex FullscreenTriangleVS(uint vertex_id : SV_VertexID) {
    FullscreenVertex output;
    // DCS VR Control (0008): only what the lens shows. The pixel shader
    // works from SV_Position alone, so every pixel this covers comes out
    // exactly as under the full-screen triangle.
    if ((SynthesisFlags & 2u) != 0u) {
        output.position = float4(
            MaskVertices[ViewIndex * kMaskVerticesPerView + vertex_id], 0.0, 1.0);
        return output;
    }
    float2 position = vertex_id == 0 ? float2(-1.0, -1.0)
                     : vertex_id == 1 ? float2(-1.0, 3.0)
                                      : float2(3.0, -1.0);
    output.position = float4(position, 0.0, 1.0);
    return output;
}

// DCS Control (0057): 0033's still tiles (`[ofxr] fast_composition`), their
// classification and the compositions' still-tile path are gone.

// DCS Control (0035): the cockpit depth's pixels, ahead of the composition: a
// masked pixel of a view with depth whose 6DoF reprojection holds
// (cockpit_depth_compose) is that and nothing more; every other pixel is
// composed exactly as without depth. Up front, with nothing else live, so the
// composition below keeps its registers. Under the same conditions as the
// composition's cockpit rule: inside the image, a pair that advances (no
// repeated capture, no scene change); where the previous frame does not cover
// the pixel, the current frame's alone (on a cockpit surface).
#if XRFG_COCKPIT_DEPTH
bool cockpit_depth_pixel(FullscreenVertex input, bool check_scene_change, out float4 color) {
    color = float4(0.0, 0.0, 0.0, 1.0);
    bool done = false;
    uint2 integer_pixel = uint2(input.position.xy);
    [branch] if (cockpit_depth_bound() && repeated_capture_flag() == 0 && integer_pixel.x < Width &&
        integer_pixel.y < Height && Slice < ArraySize &&
        !(check_scene_change && (FlowAuxiliary.Load(int3(1, 0, 0)) & 0x0fU) != 0)) {
        float2 pixel = float2(integer_pixel);
        [branch] if (cockpit_mask_at(pixel) >= 0.75) {
            done = cockpit_depth_compose(pixel, color);
            color = foveated_alpha(input.position.xy, saturate(color));
        }
    }
    return done;
}
#define XRFG_COCKPIT_DEPTH_RETURN(input, check_scene_change) \
    { \
        float4 depth_color; \
        [branch] if (cockpit_depth_pixel(input, check_scene_change, depth_color)) { \
            return depth_color; \
        } \
    }
// Both synthetics of the 3X pass from depth, or neither.
#define XRFG_COCKPIT_DEPTH_RETURN_TRIPLE(input) \
    { \
        TripleOutputs depth_output; \
        [branch] if (cockpit_depth_pixel(input, false, depth_output.first)) { \
            g_synthesis_fraction = second_synthesis_fraction(); \
            bool second = cockpit_depth_pixel(input, false, depth_output.second); \
            g_synthesis_fraction = -1.0; \
            [branch] if (second) { \
                return depth_output; \
            } \
        } \
    }
#else
#define XRFG_COCKPIT_DEPTH_RETURN(input, check_scene_change)
#define XRFG_COCKPIT_DEPTH_RETURN_TRIPLE(input)
#endif

// DCS Control (0104): nvidia_edge_choice. At a motion edge (the four flow
// vectors around the pixel spread over more than kEdgeChoiceSpread pixels)
// their bilinear mix is a vector of neither side: the sample takes a smear of
// both. Of the four and the mix, the one whose two ends agree best (rgb_error
// of the previous frame at pixel + v * t and the current at pixel - v (1 - t))
// is taken; the mix stays unless another is better by kEdgeChoiceMargin.
// `chosen`: a grid vector was taken (the caller then skips 0030's fixed point,
// which would mix the field again).
// Not where the two frames agree at the very pixel (review, round 2): content
// that stays where it is (a HUD stroke over a moving sky) is no edge between
// two motions, and a neighbour's vector would carry it off.
static const float kEdgeChoiceSpread = 1.5;
static const float kEdgeChoiceMargin = 2.0 / 255.0;

bool quality_edge_still(float2 pixel) {
    CameraSample still_previous = sample_previous_target(pixel, Slice, ViewIndex);
    CameraSample still_current = sample_current_target(pixel, Slice, ViewIndex);
    return still_previous.valid >= 0.5 && still_current.valid >= 0.5 &&
        max3(abs(quality_encoded_rgb(still_previous.color.rgb) - quality_encoded_rgb(still_current.color.rgb))) <
            4.0 / 255.0;
}

float2 quality_edge_choice(float2 pixel, float2 mixed, float value_scale, out bool chosen) {
    chosen = false;
    float2 scaled = flow_input_coordinate(pixel);
    float2 packed_coordinate = float2(scaled.x, scaled.y + float(Slice * PackedEyeStride));
    float2 flow_coordinate = (packed_coordinate + 0.5) / float(FlowBlockSize) - 0.5;
    FlowGridBounds bounds = flow_grid_bounds(PreviousMappings[ViewIndex].TargetRect, Slice);
    float2 bounded = clamp(flow_coordinate, float2(bounds.minimum), float2(bounds.maximum));
    int2 top_left = int2(floor(bounded));
    int2 bottom_right = min(top_left + int2(1, 1), bounds.maximum);
    float2 to_pixels = value_scale / max(flow_input_scale(), float2(1.0e-6, 1.0e-6));
    float2 candidates[4] = {
        load_backward_flow_clamped(top_left, bounds.minimum, bounds.maximum) * to_pixels,
        load_backward_flow_clamped(int2(bottom_right.x, top_left.y), bounds.minimum, bounds.maximum) * to_pixels,
        load_backward_flow_clamped(int2(top_left.x, bottom_right.y), bounds.minimum, bounds.maximum) * to_pixels,
        load_backward_flow_clamped(bottom_right, bounds.minimum, bounds.maximum) * to_pixels};
    float t = synthesis_fraction();
    float best_error = 1.0e9;
    {
        CameraSample a = sample_previous_target(pixel + mixed * t, Slice, ViewIndex);
        CameraSample b = sample_current_target(pixel - mixed * (1.0 - t), Slice, ViewIndex);
        best_error = a.valid >= 0.5 && b.valid >= 0.5 ? rgb_error(a.color, b.color) - kEdgeChoiceMargin : 1.0e9;
    }
    float2 best = mixed;
    [unroll] for (uint i = 0; i < 4; ++i) {
        float2 v = candidates[i];
        float magnitude = length(v);
        v = magnitude > 512.0 ? v * (512.0 / magnitude) : v;
        CameraSample a = sample_previous_target(pixel + v * t, Slice, ViewIndex);
        CameraSample b = sample_current_target(pixel - v * (1.0 - t), Slice, ViewIndex);
        float error = a.valid >= 0.5 && b.valid >= 0.5 ? rgb_error(a.color, b.color) : 1.0e9;
        if (error < best_error) {
            best_error = error;
            best = v;
            chosen = true;
        }
    }
    return best;
}

float4 synthesize_midpoint(
    FullscreenVertex input,
    float flow_value_scale,
    bool use_nvidia_cost,
    bool use_nvidia_bidirectional,
    bool validate_fast,
    bool use_game_motion_pipeline,
    // The NVIDIA pack warps the previous frame into the current camera, so
    // its flow is the residual already and every previous endpoint is a
    // target coordinate. FidelityFX keeps its own unwarped history, so its
    // flow still carries the pose term and it is subtracted here.
    bool input_pose_compensated) {
    float4 output_color = float4(0.0, 0.0, 0.0, 1.0);
    // Foveated layers (foveated_uncovered_alpha): how well the previous
    // frame covers the place this pixel's vector reads it at; 1 on every
    // path that does not follow a vector. Read by foveated_alpha alone.
    float foveated_endpoint_cover = 1.0;
    // Round 6 (foveated_uncovered_fill): 1 where the pixel was filled and
    // needs no periphery layer under it; a floor under the ramp's factor.
    float foveated_fill_keep = 0.0;
#if XRFG_HUD_FIX
    bool hud_refused = false;
    float4 hud_color = float4(0.0, 0.0, 0.0, 1.0);
#endif
    uint2 integer_pixel = uint2(input.position.xy);
    bool in_bounds = integer_pixel.x < Width && integer_pixel.y < Height &&
        Slice < ArraySize;
    if (in_bounds) {
        float2 pixel = float2(integer_pixel);
        CameraSample current_fallback = sample_current_target(
            pixel,
            Slice,
            ViewIndex);
        output_color = saturate(current_fallback.color);
        MappedCoordinate previous_coverage = map_target_to_source(
            pixel,
            PreviousMappings[ViewIndex]);
        bool scene_changed = repeated_capture_flag() == 0 && !use_game_motion_pipeline &&
            !use_nvidia_cost &&
            (FlowAuxiliary.Load(int3(1, 0, 0)) & 0x0fU) != 0;
        if (previous_coverage.valid >= 0.5 && !scene_changed) {
            bool preserve_stationary = validate_fast && repeated_capture_flag() == 0 &&
                current_fallback.valid >= 0.5 &&
                fast_stationary_patch(pixel, Slice, current_fallback.color);
            // DCS Control (0031): cockpit, which moves with the head: after
            // the rotation that maps the previous frame into this camera it
            // has no motion left, so both frames at this very pixel - where
            // they agree there. The mask is conservative (its blocks, the
            // union of both frames, a texel of margin): a masked pixel whose
            // frames disagree (the world beside the cockpit, a display whose
            // content changes) takes the flow below as without a mask.
            // One read of the mask per pixel; 0 (away from the cockpit, and
            // without a mask) skips everything below that concerns it.
            float2 cockpit_texel = cockpit_mask_bound() && !use_game_motion_pipeline &&
                    repeated_capture_flag() == 0
                ? cockpit_mask_texel(pixel) : float2(0.0, 0.0);
            float cockpit_code = cockpit_texel.x;
            // DCS Control (0034): for an eye whose head translated between
            // the two frames (the resample wrote 0.875, not 1) the cockpit
            // moved on screen, and the two frames at the very pixel are a
            // double image. There a masked pixel the rule takes is composed
            // along its own flow vector instead, where that vector stays in
            // the cockpit (both ends masked: the cockpit's own parallax) and
            // the frames agree at its ends. Where the flow left the cockpit
            // (it took the world's motion: a thin cockpit part against a
            // moving world, where the flow is weakest) or its ends disagree,
            // the frames at the very pixel are still the better answer.
            bool cockpit_translated = cockpit_code >= 0.75 && cockpit_code < 0.9375;
            bool cockpit_pixel = false;
            CameraSample cockpit_previous = (CameraSample)0;
            float4 cockpit_current = current_fallback.color;
            [branch] if (!preserve_stationary && cockpit_code >= 0.75) {
                cockpit_previous = final_previous_target(pixel, Slice, ViewIndex); // DCS Control (0141)
                cockpit_pixel = sample_match(cockpit_previous, current_fallback) >= 0.5;
                [branch] if (cockpit_pixel && cockpit_translated) {
                    float cockpit_spread = 0.0;
                    float2 cockpit_flow = flow_for_pixel_spread(
                        pixel, Slice, ViewIndex, flow_value_scale, use_nvidia_cost, cockpit_spread);
                    if (!input_pose_compensated) {
                        cockpit_flow -= previous_coverage.coordinate - pixel;
                    }
                    float t = synthesis_fraction();
                    float2 previous_end = pixel + cockpit_flow * t;
                    float2 current_end = pixel - cockpit_flow * (1.0 - t);
                    [branch] if (cockpit_masked(previous_end) && cockpit_masked(current_end)) {
                        CameraSample along_previous =
                            final_previous_target(previous_end, Slice, ViewIndex); // DCS Control (0141)
                        CameraSample along_current =
                            final_current_target(current_end, Slice, ViewIndex);
                        // The ends agree with each other and with the
                        // frames at the pixel (which agree: the cockpit is
                        // locally alike there, so a vector that stayed on it
                        // finds the same): never the world behind a thin
                        // part, which the dilated mask can still cover.
                        if (along_previous.valid >= 0.5 && along_current.valid >= 0.5 &&
                            sample_match(along_previous, along_current) >= 0.5 &&
                            sample_match(along_previous, cockpit_previous) >= 0.5 &&
                            sample_match(along_current, current_fallback) >= 0.5) {
                            cockpit_previous = along_previous;
                            cockpit_current = along_current.color;
                        }
                    }
                }
            }
            if (cockpit_pixel) {
                output_color = saturate(lerp(
                    cockpit_previous.color,
                    cockpit_current,
                    synthesis_fraction()));
            } else if (preserve_stationary) {
                output_color = saturate(lerp(
                    final_previous_target(pixel, Slice, ViewIndex).color, // DCS Control (0141)
                    current_fallback.color,
                    synthesis_fraction()));
            } else {
                float2 raw_backward = float2(0.0, 0.0);
                CameraSample previous_sample = (CameraSample)0;
                CameraSample current_sample = (CameraSample)0;
                bool endpoints_valid = true;
                // DCS Control (0030): the NVIDIA flow (pose-compensated) with
                // the moving-edge handling switched on, on an advancing pair.
                bool moving_edge_mode = input_pose_compensated && use_nvidia_cost &&
                    !use_game_motion_pipeline && moving_edge_flag() &&
                    repeated_capture_flag() == 0;
                uint cockpit_side = 0u; // DCS Control (0031)
                bool cockpit_override = false;
                if (use_game_motion_pipeline) {
                    // A B-to-A vector is attached to its B endpoint. Sampling
                    // it once at the desired midpoint is exact only for a
                    // constant translation field. Yaw is spatially varying:
                    // solve cB = midpoint - 0.5 * (cA(cB) - cB), while mapping
                    // cA through the previous OpenXR camera exactly.
                    float2 current_endpoint = pixel;
                    MappedCoordinate previous_endpoint;
                    [unroll] for (uint iteration = 0; iteration < 3; ++iteration) {
                        raw_backward = repeated_capture_flag() != 0
                            ? float2(0.0, 0.0)
                            : game_motion_for_pixel(
                                current_endpoint, Slice, ViewIndex);
                        previous_endpoint = map_source_to_target(
                            current_endpoint + raw_backward,
                            PreviousMappings[ViewIndex]);
                        if (previous_endpoint.valid < 0.5) {
                            endpoints_valid = false;
                            break;
                        }
                        float2 target_displacement =
                            previous_endpoint.coordinate - current_endpoint;
                        current_endpoint =
                            pixel - (1.0 - synthesis_fraction()) * target_displacement;
                    }
                    if (endpoints_valid) {
                        raw_backward = repeated_capture_flag() != 0
                            ? float2(0.0, 0.0)
                            : game_motion_for_pixel(
                                current_endpoint, Slice, ViewIndex);
                        previous_endpoint = map_source_to_target(
                            current_endpoint + raw_backward,
                            PreviousMappings[ViewIndex]);
                        endpoints_valid = previous_endpoint.valid >= 0.5;
                    }
                    if (endpoints_valid) {
                        previous_sample = final_previous_target( // DCS Control (0141)
                            previous_endpoint.coordinate, Slice, ViewIndex);
                        current_sample = final_current_target(
                            current_endpoint, Slice, ViewIndex);
                    }
                } else {
                    float flow_spread = 0.0;
                    raw_backward = repeated_capture_flag() != 0
                        ? float2(0.0, 0.0)
                        : flow_for_pixel_spread(
                            pixel,
                            Slice,
                            ViewIndex,
                            flow_value_scale,
                            use_nvidia_cost,
                            flow_spread);
                    float2 residual_backward = input_pose_compensated
                        ? raw_backward
                        : raw_backward - (previous_coverage.coordinate - pixel);
                    // DCS Control (0030): follow the vector to the pixel it
                    // belongs to where that can move the sample by more than
                    // a quarter of a pixel: (1 - t) * |flow| times how fast the
                    // field changes per pixel. A uniform field skips this and
                    // is composed exactly as before.
                    // DCS Control (0104): nvidia_edge_choice, at a motion edge.
                    bool edge_chosen = false;
                    [branch] if (quality_option(kQualityEdgeChoice) && input_pose_compensated &&
                        use_nvidia_cost && !use_game_motion_pipeline && repeated_capture_flag() == 0 &&
                        flow_spread > kEdgeChoiceSpread) {
                        [branch] if (!quality_edge_still(pixel)) {
                            residual_backward = quality_edge_choice(
                                pixel, residual_backward, flow_value_scale, edge_chosen);
                        }
                    }
                    [branch] if (moving_edge_mode && !edge_chosen &&
                        (1.0 - synthesis_fraction()) * length(residual_backward) * flow_spread >
                            0.25 * flow_cell_pixels()) {
                        float fixed_point_residual;
                        float2 fixed_point = flow_fixed_point(
                            pixel,
                            residual_backward,
                            synthesis_fraction(),
                            flow_value_scale,
                            use_nvidia_cost,
                            fixed_point_residual);
                        // Where it did not converge (an occlusion, or a
                        // field that is noise there) the vector at the
                        // pixel, as before.
                        residual_backward = lerp(
                            fixed_point,
                            residual_backward,
                            smoothstep(0.5, 2.0, fixed_point_residual));
                    }
                    // DCS Control (0031): at a world pixel next to the
                    // cockpit, or whose vector's ends land in it: a world
                    // vector from nearby, or else the frame whose end is in
                    // the world alone (the other end sees cockpit there).
                    [branch] if (cockpit_code >= 0.25 && input_pose_compensated) {
                        float t = synthesis_fraction();
                        float reach = flow_cell_pixels();
                        bool previous_in_mask = cockpit_masked(pixel + residual_backward * t);
                        bool current_in_mask =
                            cockpit_masked(pixel - residual_backward * (1.0 - t));
                        bool beside_mask = cockpit_code >= 0.75 ||
                            cockpit_masked(pixel + float2(reach, 0.0)) ||
                            cockpit_masked(pixel - float2(reach, 0.0)) ||
                            cockpit_masked(pixel + float2(0.0, reach)) ||
                            cockpit_masked(pixel - float2(0.0, reach));
                        // DCS Control (0034): a cockpit vector (a masked pixel
                        // of a translated eye, both ends in the mask) is the
                        // cockpit's own parallax: kept.
                        bool cockpit_vector = cockpit_translated && previous_in_mask && current_in_mask;
                        [branch] if (!cockpit_vector &&
                            (previous_in_mask || current_in_mask || beside_mask)) {
                            float2 replacement;
                            if (cockpit_world_vector(
                                    pixel, residual_backward, flow_value_scale, replacement)) {
                                residual_backward = replacement;
                                cockpit_override = true;
                            } else if (previous_in_mask != current_in_mask) {
                                cockpit_side = previous_in_mask ? 1u : 2u;
                                cockpit_override = true;
                            }
                        }
                    }
                    previous_sample = final_previous_target( // DCS Control (0141)
                        pixel + residual_backward * synthesis_fraction(), Slice, ViewIndex);
                    current_sample = final_current_target(
                        pixel - residual_backward * (1.0 - synthesis_fraction()),
                        Slice,
                        ViewIndex);
                    // Foveated layers: the previous end's cover, unless the
                    // cockpit rule below leaves the previous frame out.
                    [branch] if (foveated_uncovered_width() != 0u && cockpit_side != 1u &&
                        !foveated_exact_flag()) { // round 6: not with the exact mask
                        foveated_endpoint_cover = foveated_cover(
                            pixel + residual_backward * synthesis_fraction());
                    }
                    // 1: the previous end is cockpit, the current frame alone;
                    // 2: the other way round.
                    if (cockpit_side == 1u) {
                        previous_sample = current_sample;
                    } else if (cockpit_side == 2u) {
                        current_sample = previous_sample;
                    }
#if XRFG_HUD_FIX
                    {
                        // Where the two samples were really taken.
                        float2 hud_previous = pixel + residual_backward * synthesis_fraction();
                        float2 hud_current = pixel - residual_backward * (1.0 - synthesis_fraction());
                        hud_refused = hud_fix_refuse(pixel,
                            cockpit_side == 1u ? hud_current : hud_previous,
                            cockpit_side == 2u ? hud_previous : hud_current,
                            previous_sample, current_sample, hud_color);
                    }
#endif
                }
                if (endpoints_valid) {
                    if (previous_sample.valid >= 0.5 && current_sample.valid >= 0.5) {
                    float4 flow_midpoint = lerp(
                        previous_sample.color, current_sample.color, synthesis_fraction());
                    float disagreement = max(
                        abs(previous_sample.color.r - current_sample.color.r),
                        max(
                            abs(previous_sample.color.g - current_sample.color.g),
                            abs(previous_sample.color.b - current_sample.color.b)));
                    float confidence = saturate(1.0 - disagreement * 6.0);
                    // DCS Control (0034): lowered (never to 0) about the
                    // moving focus edge; 0 elsewhere and without its data.
                    confidence *= 1.0 - kFocusBandDepth * cockpit_texel.y;
                    float4 stable_midpoint = lerp(
                        final_previous_target(pixel, Slice, ViewIndex).color, // DCS Control (0141)
                        current_fallback.color,
                        synthesis_fraction());
                    if (use_nvidia_cost) {
                        float consistency_confidence = 1.0;
                        float cost_confidence = 1.0;
                        float fast_confidence = 1.0;
                        // DCS Control (0031): a vector chosen beside the
                        // cockpit is judged by its samples alone; the
                        // checks below measure the vector it replaced.
                        if (repeated_capture_flag() == 0 && !cockpit_override) {
                            if (validate_fast) {
                                fast_confidence = fast_endpoint_confidence(
                                    pixel, raw_backward, Slice, input_pose_compensated);
                                confidence *= fast_confidence;
                            }
                            if (use_nvidia_bidirectional) {
                                float2 previous_coordinate = pixel + raw_backward;
                                if (coordinate_inside_rect(
                                        previous_coordinate,
                                        input_pose_compensated
                                            ? PreviousMappings[ViewIndex].TargetRect
                                            : PreviousMappings[ViewIndex].SourceRect)) {
                                    float2 raw_forward = forward_flow_for_pixel(
                                        previous_coordinate,
                                        Slice,
                                        ViewIndex,
                                        flow_value_scale,
                                        input_pose_compensated);
                                    float cycle_error = length(
                                        raw_backward + raw_forward);
                                    consistency_confidence =
                                        1.0 - smoothstep(2.0, 6.0, cycle_error);
                                    float maximum_cost = max(
                                        nvidia_cost_for_pixel(
                                            pixel,
                                            Slice,
                                            ViewIndex),
                                        nvidia_forward_cost_for_pixel(
                                            previous_coordinate,
                                            Slice,
                                            ViewIndex,
                                            input_pose_compensated));
                                    cost_confidence = saturate(
                                        1.0 - maximum_cost / 255.0);
                                } else {
                                    consistency_confidence = 0.0;
                                    cost_confidence = 0.0;
                                }
                            } else {
                                cost_confidence = saturate(
                                    1.0 - nvidia_cost_for_pixel(
                                        pixel,
                                        Slice,
                                        ViewIndex) / 255.0);
                            }
                        }
                        confidence *= consistency_confidence * cost_confidence;
                        output_color = saturate(lerp(
                            stable_midpoint,
                            flow_midpoint,
                            confidence));
                        // DCS Control (0057): 0030's occlusion choice
                        // (nvidia_occlusion_aware=2, and 0031's level 3) is
                        // gone.
                    } else {
                        output_color = saturate(lerp(
                            stable_midpoint,
                            flow_midpoint,
                            confidence));
                    }
                    }
                }
            }
        }
#if XRFG_HUD_FIX
        if (hud_refused) {
            output_color = hud_color;
        }
#endif
        // Foveated layers, round 6 (foveated_uncovered_fill): where the
        // previous focus image has nothing to give (and next to its edge),
        // the current frame moved along a vector from inside it. On the
        // NVIDIA flow of an advancing pair alone (its vectors are residuals
        // in this camera).
        [branch] if (foveated_fill_flag() && input_pose_compensated && use_nvidia_cost &&
            !use_game_motion_pipeline && repeated_capture_flag() == 0) {
            float4 fill_color;
            float fill_confidence;
            float ordinary = foveated_fill(
                pixel, flow_value_scale, use_nvidia_cost, saturate(current_fallback.color),
                fill_color, fill_confidence);
            [branch] if (ordinary < 1.0) {
                output_color = lerp(fill_color, output_color, ordinary);
                foveated_fill_keep = max(ordinary, fill_confidence);
            }
        }
    }
    return foveated_alpha(
        input.position.xy, output_color, foveated_endpoint_cover, foveated_fill_keep);
}

// DCS VR Control (0010): the cursor pass. Two triangles over cursor_region in
// the view's viewport, or none (all six vertices at one point) when the gate
// did not accept the pair.
FullscreenVertex CursorRegionVS(uint vertex_id : SV_VertexID) {
    FullscreenVertex output;
    CursorComposite cursor = load_cursor_composite(ViewIndex);
    float4 rect = PreviousMappings[ViewIndex].TargetRect;
    float4 region = cursor_region(cursor);
    float2 low = clamp(region.xy, rect.xy, rect.xy + rect.zw);
    float2 high = clamp(region.zw, rect.xy, rect.xy + rect.zw);
    static const float2 corners[6] = {
        float2(0.0, 0.0), float2(1.0, 0.0), float2(0.0, 1.0),
        float2(1.0, 0.0), float2(1.0, 1.0), float2(0.0, 1.0)};
    float2 at = cursor.valid != 0u ? lerp(low, high, corners[min(vertex_id, 5u)]) : low;
    float2 uv = (at - rect.xy) / max(rect.zw, float2(1.0, 1.0));
    output.position = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return output;
}

// DCS Control (0082), with the key only: a pixel both real frames hold the
// cursor at (one frame's upright bar across the other's level one), which the
// redrawn cursor between them does not cover: neither frame shows what is
// behind. Taken from the nearest pixels around that at least one frame shows
// without its cursor: eight directions, further out until one is free, the
// mean of the free ones (measured on real frames: about 15 pixels a pair that
// kept the cursor's colour beside the redrawn cross).
float4 cursor_fill(CursorComposite cursor, float2 pixel, float4 fallback) {
    static const float2 directions[8] = {
        float2(1.0, 0.0), float2(-1.0, 0.0), float2(0.0, 1.0), float2(0.0, -1.0),
        float2(0.7071, 0.7071), float2(-0.7071, -0.7071), float2(0.7071, -0.7071), float2(-0.7071, 0.7071)};
    float stride = 1.0 + cursor.current.scale;
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float found = 0.0;
    [loop] for (uint ring = 1u; ring <= 6u && found == 0.0; ++ring) {
        [loop] for (uint direction = 0u; direction < 8u; ++direction) {
            float2 at = pixel + round(directions[direction] * stride * float(ring));
            MappedCoordinate mapped = map_target_to_source(at, PreviousMappings[ViewIndex]);
            CameraSample current = sample_current_target(at, Slice, ViewIndex);
            [branch] if (mapped.valid >= 0.5 && current.valid >= 0.5) {
                float4 previous_colour = sample_previous_target(at, Slice, ViewIndex).color;
                float4 current_colour = current.color;
                bool previous_hit = false;
                bool current_hit = false;
                cursor_pair_hits(cursor, mapped.coordinate, at, previous_colour, current_colour,
                    previous_hit, current_hit);
                if (!(previous_hit && current_hit)) {
                    sum += previous_hit ? current_colour
                        : (current_hit ? previous_colour
                            : lerp(previous_colour, current_colour, synthesis_fraction()));
                    found += 1.0;
                }
            }
        }
    }
    return found > 0.0 ? saturate(sum / found) : fallback;
}

float4 CursorCompositePS(FullscreenVertex input) : SV_Target {
    uint2 integer_pixel = uint2(input.position.xy);
    float2 pixel = float2(integer_pixel);
    CursorComposite cursor = load_cursor_composite(ViewIndex);
    CameraSample current = sample_current_target(pixel, Slice, ViewIndex);
    float4 output_color = saturate(current.color);
    MappedCoordinate previous_coverage = map_target_to_source(
        pixel, PreviousMappings[ViewIndex]);
    if (previous_coverage.valid >= 0.5) {
        float4 previous_colour = sample_previous_target(pixel, Slice, ViewIndex).color;
        float4 current_colour = current.color;
        bool both = cursor_clean_pair(cursor, previous_coverage.coordinate, pixel,
            previous_colour, current_colour);
        output_color = saturate(lerp(previous_colour, current_colour, synthesis_fraction()));
        [branch] if (both && cursor_soft(cursor)) { // DCS Control (0082)
            output_color = cursor_fill(cursor, pixel, output_color);
        }
    }
    return foveated_alpha(input.position.xy, cursor_draw(cursor, pixel, output_color));
}

float4 SynthesizeMidpointPS(FullscreenVertex input) : SV_Target {
    XRFG_COCKPIT_DEPTH_RETURN(input, true) // DCS Control (0035)
    return synthesize_midpoint(input, 1.0, false, false, false, false, false);
}

float4 SynthesizeGameMotionMidpointPS(FullscreenVertex input) : SV_Target {
    return synthesize_midpoint(input, 1.0, false, false, false, true, false);
}

// The NVIDIA variants read flow in signed S10.5 fixed point, and from a
// previous input the pack warped into the current camera (PackNvidiaFlowInput).
float4 SynthesizeNvidiaMidpointPS(FullscreenVertex input) : SV_Target {
    XRFG_HUD_FIX_RETURN(input)
    XRFG_COCKPIT_DEPTH_RETURN(input, false) // DCS Control (0035)
    XRFG_DCS_MOTION_COMPOSE(input, synthesize_midpoint(input, 1.0 / 32.0, true, false, false, false, true)) // DCS Control (0036)
}

float4 SynthesizeNvidiaBidirectionalMidpointPS(
    FullscreenVertex input) : SV_Target {
    XRFG_HUD_FIX_RETURN(input)
    XRFG_COCKPIT_DEPTH_RETURN(input, false) // DCS Control (0035)
    XRFG_DCS_MOTION_COMPOSE(input, synthesize_midpoint(input, 1.0 / 32.0, true, true, false, false, true)) // DCS Control (0036)
}

float4 SynthesizeNvidiaFastMidpointPS(FullscreenVertex input) : SV_Target {
    XRFG_HUD_FIX_RETURN(input)
    XRFG_COCKPIT_DEPTH_RETURN(input, false) // DCS Control (0035)
    XRFG_DCS_MOTION_COMPOSE(input, synthesize_midpoint(input, 1.0 / 32.0, true, false, true, false, true)) // DCS Control (0036)
}

float4 SynthesizeNvidiaFastBidirectionalMidpointPS(
    FullscreenVertex input) : SV_Target {
    XRFG_HUD_FIX_RETURN(input)
    XRFG_COCKPIT_DEPTH_RETURN(input, false) // DCS Control (0035)
    XRFG_DCS_MOTION_COMPOSE(input, synthesize_midpoint(input, 1.0 / 32.0, true, true, true, false, true)) // DCS Control (0036)
}

// DCS VR Control (0011): 3X in one pass. Both synthetics of a pair are
// composed by the same pixel - the second at the instant the NVIDIA path
// carries in GameMotionPadding's low 16 bits (the game-motion branch is the
// only one that reads that field otherwise) - into two render targets, so
// the fallback sample, the mapping, the flow, the cost and the masks are
// fetched once per pixel with the second composition hitting the cache, and
// the full-screen draw, its rasterization and the mask run once.
struct TripleOutputs {
    float4 first : SV_Target0;
    float4 second : SV_Target1;
};

float second_synthesis_fraction() {
    uint packed = GameMotionPadding & 0xffffu;
    return packed == 0u ? 0.5 : float(packed) / 65535.0;
}

TripleOutputs SynthesizeNvidiaTripleMidpointPS(FullscreenVertex input) {
    XRFG_HUD_FIX_RETURN_TRIPLE(input)
    XRFG_COCKPIT_DEPTH_RETURN_TRIPLE(input) // DCS Control (0035)
    TripleOutputs output;
    // DCS Control (0036): XRFG_DCS_MOTION_ASSIGN is the plain assignment
    // without the MVs compiled in.
    XRFG_HUD_FIX_ASSIGN(input, output.first, XRFG_DCS_MOTION_ASSIGN(input, output.first, 0u, true,
        synthesize_midpoint(input, 1.0 / 32.0, true, false, false, false, true)))
    g_synthesis_fraction = second_synthesis_fraction();
    XRFG_HUD_FIX_ASSIGN(input, output.second, XRFG_DCS_MOTION_ASSIGN(input, output.second, 1u, false,
        synthesize_midpoint(input, 1.0 / 32.0, true, false, false, false, true)))
    return output;
}

TripleOutputs SynthesizeNvidiaTripleBidirectionalMidpointPS(FullscreenVertex input) {
    XRFG_HUD_FIX_RETURN_TRIPLE(input)
    XRFG_COCKPIT_DEPTH_RETURN_TRIPLE(input) // DCS Control (0035)
    TripleOutputs output;
    // DCS Control (0036): XRFG_DCS_MOTION_ASSIGN is the plain assignment
    // without the MVs compiled in.
    XRFG_HUD_FIX_ASSIGN(input, output.first, XRFG_DCS_MOTION_ASSIGN(input, output.first, 0u, true,
        synthesize_midpoint(input, 1.0 / 32.0, true, true, false, false, true)))
    g_synthesis_fraction = second_synthesis_fraction();
    XRFG_HUD_FIX_ASSIGN(input, output.second, XRFG_DCS_MOTION_ASSIGN(input, output.second, 1u, false,
        synthesize_midpoint(input, 1.0 / 32.0, true, true, false, false, true)))
    return output;
}

TripleOutputs SynthesizeNvidiaTripleFastMidpointPS(FullscreenVertex input) {
    XRFG_HUD_FIX_RETURN_TRIPLE(input)
    XRFG_COCKPIT_DEPTH_RETURN_TRIPLE(input) // DCS Control (0035)
    TripleOutputs output;
    // DCS Control (0036): XRFG_DCS_MOTION_ASSIGN is the plain assignment
    // without the MVs compiled in.
    XRFG_HUD_FIX_ASSIGN(input, output.first, XRFG_DCS_MOTION_ASSIGN(input, output.first, 0u, true,
        synthesize_midpoint(input, 1.0 / 32.0, true, false, true, false, true)))
    g_synthesis_fraction = second_synthesis_fraction();
    XRFG_HUD_FIX_ASSIGN(input, output.second, XRFG_DCS_MOTION_ASSIGN(input, output.second, 1u, false,
        synthesize_midpoint(input, 1.0 / 32.0, true, false, true, false, true)))
    return output;
}

TripleOutputs SynthesizeNvidiaTripleFastBidirectionalMidpointPS(FullscreenVertex input) {
    XRFG_HUD_FIX_RETURN_TRIPLE(input)
    XRFG_COCKPIT_DEPTH_RETURN_TRIPLE(input) // DCS Control (0035)
    TripleOutputs output;
    // DCS Control (0036): XRFG_DCS_MOTION_ASSIGN is the plain assignment
    // without the MVs compiled in.
    XRFG_HUD_FIX_ASSIGN(input, output.first, XRFG_DCS_MOTION_ASSIGN(input, output.first, 0u, true,
        synthesize_midpoint(input, 1.0 / 32.0, true, true, true, false, true)))
    g_synthesis_fraction = second_synthesis_fraction();
    XRFG_HUD_FIX_ASSIGN(input, output.second, XRFG_DCS_MOTION_ASSIGN(input, output.second, 1u, false,
        synthesize_midpoint(input, 1.0 / 32.0, true, true, true, false, true)))
    return output;
}

#if XRFG_STILL_MASK
// HUD fix: the still mask's passes, once per pair and view before its
// compositions (the note at XRFG_HUD_FIX says what for and whose they are).
// The compositions' constants, besides: GameMotionPadding bit 0 the pair's
// parity (which of the two age slices is read), bit 1 the ages are the last
// pair's (without it, after a pair that built no mask, they start at 0; the
// original always reads them).
uint still_slice(uint which) {
    return kStillMaskSlices * ViewIndex + which;
}

uint still_age_read_slice() {
    return still_slice(2u + (GameMotionPadding & 1u));
}

uint still_age_write_slice() {
    return still_slice(3u - (GameMotionPadding & 1u));
}

bool still_aged() {
    return (GameMotionPadding & 2u) != 0u;
}

// The edges are measured on encoded values whichever way the image is read
// (an sRGB view reads linear light, where the thresholds, a few of 255 levels,
// miss a dim HUD at night). The original measures what it reads.
float4 still_encoded(float4 color) {
    [branch] if ((UseGameMotion & kQualityLinearInput) != 0u) {
        color.rgb = quality_srgb_encode(color.rgb);
    }
    return color;
}

// Chroma-aware edge channels:
//   x = HDR luma (edge_luma)
//   y = 0.85 * Cg = 0.85 * (G - 0.5*(R + B))  (green/magenta axis: daylight DCS HUDs)
//   z = 0.85 * Co = 0.85 * (0.5*(R - B))      (amber/red vs cyan/blue axis)
// Isoluminant coloured HUD strokes over bright sky or clouds have tiny luma
// deltas after tonemapping but strong Cg/Co edges that stay invariant across
// moving white clouds and blue sky.
float3 edge_channels(float4 color) {
    float3 rgb = max(color.rgb, 0.0);
    float y = max(dot(rgb, float3(0.2126, 0.7152, 0.0722)), 0.6 * max(rgb.r, max(rgb.g, rgb.b)));
    float cg = 0.85 * (rgb.g - 0.5 * (rgb.r + rgb.b));
    float co = 0.85 * (0.5 * (rgb.r - rgb.b));
    return float3(y, cg, co);
}

float select_edge_channel(float3 ch, uint channel) {
    return channel == 1u ? ch.y : (channel == 2u ? ch.z : ch.x);
}

// An edge between a pixel and the next, right and down, in one channel: its
// gradient and strength, whether it is a stroke rather than a step - the
// signal that rose across the pixel falls at least half of that again close
// by, or had fallen so just before. HUD text and lines are strokes; a
// surface's outline, a window's border and a repeating texture's steps are
// steps.
struct StrokeProbe {
    float2 gradient;
    float strength;
    float2 axis;
    bool edge;   // a strong edge, of either kind
    bool stroke;
    // The share of the rise over five pixels along the axis that happens
    // between the two adjacent ones, 0-1.
    float sharpness;
    // The dominant channel: 0 luma, 1 Cg, 2 Co.
    uint channel;
};

// The original's tuning at its defaults (strength 50 %, margin 1, "Balanced"),
// the values its authors settled on in the headset. An edge's threshold; an
// edge whose adjacent pixels carry kStillSharp of its rise (a HUD's line or
// text, not a light's glow) and dimmer than kStillDim is a dim element's,
// judged on its own contrast. Pairs in a row an edge must stay put before it
// is held (a step one more), the age it is given then, and the share of the
// moved reading's error the still reading may have.
static const float kStillEdge = 10.0 / 255.0;
static const float kStillSharp = 0.5;
static const float kStillDim = 24.0 / 255.0;
static const uint kStillAgePairs = 2u;
static const uint kStillAgeBoost = 4u;
static const float kStillMovedRatio = 0.05;
static const float kStillMatchRatio = 0.40;
static const float kStillTapMinimum = 0.04;
static const float kStillTapRatio = 0.25;
static const float kStillTapMargin = 0.012;
static const float kStillStrokeRatio = 0.65;
static const float kStillThinPeak = 0.20;
static const float kStillThinStrength = 0.08;
static const float kStillMovingLuma = 26.0 / 255.0;
static const float kStillMovingChroma = 18.0 / 255.0;

// Which frame a sample is of: B, A at the same place before the eye (a
// helmet's symbology), or A through the head pose (a cockpit's).
static const uint kProbeCurrent = 0u;
static const uint kProbeImage = 1u;
static const uint kProbePose = 2u;

CameraSample probe_sample(float2 pixel, uint frame) {
    CameraSample sample = (CameraSample)0;
    [branch] if (frame == kProbeImage) {
        sample = sample_previous_image(still_image_place(pixel));
    } else if (frame == kProbePose) {
        sample = sample_previous_target(pixel, Slice, ViewIndex);
    } else {
        sample = sample_current_target(pixel, Slice, ViewIndex);
    }
    sample.color = still_encoded(sample.color);
    return sample;
}

// The previous frame at one of its own image coordinates.
CameraSample still_previous(float2 image_coordinate) {
    CameraSample sample = sample_previous_image(image_coordinate);
    sample.color = still_encoded(sample.color);
    return sample;
}

// The same edge in both frames: the same orientation, a similar strength. (Not
// its colour: a translucent stroke's follows what is behind it.) A read between
// pixels (`blurred`) loses 30 to 50 % of a thin stroke's contrast: its own
// floor and share are lower, B's as strict.
bool edges_match(StrokeProbe previous, StrokeProbe current, float match_ratio, bool blurred) {
    float along = dot(previous.gradient, current.gradient) /
        max(previous.strength * current.strength, 1.0e-6);
    return previous.edge && current.edge &&
        current.strength >= kStillEdge &&
        previous.strength >= (blurred ? 0.65 : 1.0) * kStillEdge &&
        along >= (blurred ? 0.82 : 0.85) &&
        previous.strength >= (blurred ? 0.70 : 1.0) * match_ratio * current.strength &&
        current.strength >= match_ratio * previous.strength;
}

// The content's own motion at a pixel of B, B to A beyond the head pose:
// DCS's motion vector of what is behind the HUD where the pair has one (it is
// what the composition moves this pixel along; the original reads the game's
// vectors another way), the flow otherwise.
float2 still_residual(float2 pixel) {
    float2 residual = float2(0.0, 0.0);
    bool found = false;
    [branch] if (dcs_motion_bound()) {
        float4 field = dcs_motion_field(pixel, ViewIndex * 3u);
        uint flags = uint(field.w);
        found = (flags & 1u) != 0u && dcs_motion_class_use(uint(field.z + 0.5)) != 0u;
        residual = field.xy;
    }
    [branch] if (!found) {
        residual = flow_for_pixel(pixel, Slice, ViewIndex, 1.0 / 32.0, true);
    }
    return residual;
}

// One tier's reading of a texel's edges in A: whether one matched, whether a
// matched one is a stroke, and whether the match is a dim element's.
struct StillMatch {
    bool matched;
    bool stroke;
    bool dim;
    float dim_strength;
};

// The age a matched edge has this pair, from the last pair's. Held only where
// holding explains the two frames better than moving: A at the tier's place
// (its own image place for a helmet's stroke, through the pose for a
// cockpit's) against B, and A where the game's vectors say this content came
// from against B, over the three pixels the probe read. A HUD stays still
// while the world moves past; world content, however its edges match by
// chance, is where the motion put it. Where nothing moved the two readings
// are alike and the age is left as it is: a HUD that has earned its age keeps
// it through a still view, and nothing ghosts there anyway.
//
// A cockpit's stroke is judged on its edge: A through the pose is a bilinear
// reading between pixels, which blurs a thin stroke by up to half its
// contrast, and the colour share is never won. It is held where the edge is
// not where the motion says the content came from (`moved_edge` false: no
// matching edge there in A) and the pose reading explains the colours at
// least as well as the moved one. A world edge the motion describes has its
// match at the moved place; one that happens to match at its pose place,
// where the motion is wrong (a light), is world content that stayed - what
// holding shows.
uint judge_age_from_errors(
    bool helmet, StillMatch match, bool moved_edge, bool parallel_to_motion,
    bool judged, float still_error, float moved_error,
    float best_tap_still, float best_tap_moved, uint previous_age) {
    float share = match.dim ? max(kStillMovedRatio, 0.5) : kStillMovedRatio;
    float margin = match.dim ? 3.0 * 0.1 * match.dim_strength : 3.0 * 2.0 / 255.0;
    bool strict_still = still_error + margin <= share * moved_error;
    // On textured moving backgrounds, 1-2 of the 3 L-probe taps lie on the
    // moving world rather than the HUD stroke. When the edge did not move
    // (`!moved_edge`) and the HUD-side tap itself is much steadier in place
    // than along the vector, credit the bright stroke without letting moving
    // textured world edges pass.
    bool stroke_still = !moved_edge && match.stroke &&
        best_tap_moved >= kStillTapMinimum &&
        best_tap_still + kStillTapMargin <= kStillTapRatio * best_tap_moved &&
        still_error <= kStillStrokeRatio * moved_error;
    // Between pixels (the focus layer's view moved with the gaze) a stroke is
    // read blurred before the eye too, and is judged on its edge there, as a
    // cockpit's is. Not in the original (still_image_place).
    bool blurred = helmet && !still_same_view() && !moved_edge &&
        still_error <= kStillStrokeRatio * moved_error;
    bool still_wins = helmet ? judged && (strict_still || stroke_still || blurred)
                             : judged && !moved_edge && still_error <= moved_error;
    // Aperture-problem guard: a confirmed long horizontal HUD line during a
    // pure horizontal yaw turn (or vertical tape during a pitch turn) maps
    // onto itself under `pixel + residual`, making `moved_error` tiny even
    // though the line did not move. Preserve already-confirmed age instead of
    // wiping it to 0; unconfirmed world edges stay at 0.
    bool preserve_parallel = parallel_to_motion && previous_age >= kStillAgePairs;
    bool moved_wins = !preserve_parallel &&
        (helmet ? judged && 2.0 * moved_error + margin <= still_error && !stroke_still && !blurred
                : judged && moved_edge && moved_error <= still_error);
    // Once a HUD edge reaches kStillAgePairs, boost its age so a brief background
    // flash decays without dropping out and re-engages immediately.
    uint next_age = previous_age + 1u;
    if (next_age >= kStillAgePairs && next_age < kStillAgeBoost) {
        next_age = kStillAgeBoost;
    }
    return still_wins ? min(next_age, 15u) : moved_wins ? 0u : previous_age;
}

void measure_still_errors(
    float2 pixel, float2 residual, float pose_shift, uint frame, bool pose_identity,
    out bool judged, out float still_error, out float moved_error,
    out float best_tap_still, out float best_tap_moved) {
    bool helmet = frame == kProbeImage;
    still_error = 0.0;
    moved_error = 0.0;
    best_tap_still = 1.0;
    best_tap_moved = 0.0;
    float best_tap_gain = -1.0;
    float pose_error = 0.0;
    judged = true;
    bool pose_valid = helmet && pose_shift >= 2.0;
    bool flow_valid = true;
    uint still_frame = pose_identity ? kProbeImage : frame;
    [loop] for (uint tap = 0u; tap < 3u; ++tap) {
        float2 at = pixel + float2(tap == 1u ? 1.0 : 0.0, tap == 2u ? 1.0 : 0.0);
        CameraSample b = probe_sample(at, kProbeCurrent);
        CameraSample a_still = probe_sample(at, still_frame);
        CameraSample a_moved = probe_sample(at + residual, pose_identity ? kProbeImage : kProbePose);
        judged = judged && b.valid >= 0.5 && a_still.valid >= 0.5;
        flow_valid = flow_valid && a_moved.valid >= 0.5;
        float ts = rgb_error(a_still.color, b.color);
        float tm = rgb_error(a_moved.color, b.color);
        still_error += ts;
        moved_error += tm;
        float tap_eff_moved = tm;
        [branch] if (pose_valid) {
            CameraSample a_pose = probe_sample(at, kProbePose);
            pose_valid = a_pose.valid >= 0.5;
            float tp = rgb_error(a_pose.color, b.color);
            pose_error += tp;
            tap_eff_moved = flow_valid ? min(tm, tp) : tp;
        }
        float gain = tap_eff_moved - ts;
        if (gain > best_tap_gain) {
            best_tap_gain = gain;
            best_tap_still = ts;
            best_tap_moved = tap_eff_moved;
        }
    }
    judged = judged && (flow_valid || pose_valid);
    moved_error = flow_valid && pose_valid ? min(moved_error, pose_error)
        : pose_valid ? pose_error : moved_error;
}

uint judge_still_age(
    float2 pixel, float2 residual, float pose_shift, uint frame, StillMatch match,
    bool moved_edge, bool parallel_to_motion, uint previous_age, bool pose_identity) {
    bool helmet = frame == kProbeImage;
    uint age = previous_age;
    [branch] if (length(residual) >= 1.0 || (helmet && pose_shift >= 1.0)) {
        bool judged;
        float still_error, moved_error, best_tap_still, best_tap_moved;
        measure_still_errors(pixel, residual, pose_shift, frame, pose_identity,
            judged, still_error, moved_error, best_tap_still, best_tap_moved);
        age = judge_age_from_errors(helmet, match, moved_edge, parallel_to_motion, judged,
            still_error, moved_error, best_tap_still, best_tap_moved, previous_age);
    }
    return age;
}

float3 current_edge_if_valid(int2 p) {
    float2 target_min = PreviousMappings[ViewIndex].TargetRect.xy;
    float2 target_max = target_min + PreviousMappings[ViewIndex].TargetRect.zw;
    float2 fp = float2(p);
    float3 result = float3(-1.0, 0.0, 0.0);
    if (fp.x >= target_min.x - 0.5 && fp.y >= target_min.y - 0.5 &&
        fp.x <= target_max.x - 0.5 && fp.y <= target_max.y - 0.5) {
        int2 clamped = clamp(p, int2(0, 0), int2(int(Width) - 1, int(Height) - 1));
        result = edge_channels(still_encoded(CurrentFrame.Load(int4(clamped, int(Slice), 0))));
    }
    return result;
}

float current_channel_if_valid(int2 p, uint channel, out bool valid) {
    float2 target_min = PreviousMappings[ViewIndex].TargetRect.xy;
    float2 target_max = target_min + PreviousMappings[ViewIndex].TargetRect.zw;
    float2 fp = float2(p);
    valid = fp.x >= target_min.x - 0.5 && fp.y >= target_min.y - 0.5 &&
            fp.x <= target_max.x - 0.5 && fp.y <= target_max.y - 0.5;
    float result = 0.0;
    if (valid) {
        int2 clamped = clamp(p, int2(0, 0), int2(int(Width) - 1, int(Height) - 1));
        result = select_edge_channel(edge_channels(still_encoded(CurrentFrame.Load(int4(clamped, int(Slice), 0)))), channel);
    }
    return result;
}

float previous_channel_if_valid_int(int2 p, uint channel, out bool valid) {
    float2 source_min = PreviousMappings[ViewIndex].SourceRect.xy;
    float2 source_max = source_min + PreviousMappings[ViewIndex].SourceRect.zw;
    float2 fp = float2(p);
    valid = fp.x >= source_min.x - 0.5 && fp.y >= source_min.y - 0.5 &&
            fp.x <= source_max.x - 0.5 && fp.y <= source_max.y - 0.5;
    float result = 0.0;
    if (valid) {
        int2 clamped = clamp(p, int2(0, 0), int2(int(Width) - 1, int(Height) - 1));
        result = select_edge_channel(edge_channels(still_encoded(PreviousFrame.Load(int4(clamped, int(Slice), 0)))), channel);
    }
    return result;
}

// Compute stroke + sharpness lazily for a current-frame edge only after
// edges_match(before, now) succeeds, saving 2 CurrentFrame loads on the
// ~99% of world edges that moved and never match Frame A.
void finish_current_probe(int2 p, float3 ch_c, float3 ch_r, float3 ch_d, inout StrokeProbe probe) {
    float val_c = select_edge_channel(ch_c, probe.channel);
    float val_r = select_edge_channel(ch_r, probe.channel);
    float val_d = select_edge_channel(ch_d, probe.channel);
    probe.axis = abs(probe.gradient.x) >= abs(probe.gradient.y)
        ? float2(sign(probe.gradient.x), 0.0)
        : float2(0.0, sign(probe.gradient.y));
    bool forward = probe.axis.x > 0.0 || probe.axis.y > 0.0;
    float val_next = abs(probe.axis.x) > 0.0 ? val_r : val_d;
    float near_plus = forward ? val_next : val_c;
    float near_minus = forward ? val_c : val_next;
    int2 iaxis = int2(probe.axis);
    int2 plus_at = forward ? abs(iaxis) : int2(0, 0);
    int2 minus_at = forward ? int2(0, 0) : abs(iaxis);
    bool fp_ok = false, fm_ok = false;
    float val_fp = current_channel_if_valid(p + plus_at + 2 * iaxis, probe.channel, fp_ok);
    float val_fm = current_channel_if_valid(p + minus_at - 2 * iaxis, probe.channel, fm_ok);
    float bright_stroke = near_plus - val_fp;
    float dark_stroke = val_fm - near_minus;
    bool far_valid = fp_ok && fm_ok;
    probe.stroke = far_valid && max(bright_stroke, dark_stroke) >= 0.5 * probe.strength;
    float near_rise = near_plus - near_minus;
    float span_rise = val_fp - val_fm;
    probe.sharpness = far_valid
        ? near_rise / max(max(span_rise, near_rise), 1.0e-4)
        : 0.0;
    // A bright thin HUD line with a 2-4 px emissive bloom skirt (or a 3-4 px
    // VR-res stroke) stays elevated at +-2 px (or climbs on its bloom slope
    // toward the peak, giving sharpness < 0.5) and falls back down within
    // +-5..8 px, whereas a wide tinted panel stays flat and sharp. Check only
    // the bright-side fall (`ref_plus - val_fpn`) so dark translucent HUD
    // panel borders with light text 5-8 px inside them keep their step bit.
    [branch] if (!probe.stroke && far_valid) {
        int dist = probe.sharpness < 0.5 ? 8 : 5;
        bool fpn_ok = false;
        float val_fpn = current_channel_if_valid(p + plus_at + dist * iaxis, probe.channel, fpn_ok);
        if (fpn_ok) {
            float ref_plus = max(near_plus, val_fp);
            if (ref_plus - val_fpn >= 0.5 * probe.strength) {
                probe.stroke = true;
            }
        }
    }
}

// Lightweight single-pass lazy edge match: reads only the 3 adjacent taps in
// Frame A on `now.channel` (integer Load where `exact`, bilinear SampleLevel
// elsewhere; `base` is the mapped coordinate), and only fetches the far
// sharpness/stroke taps (in Frame B and Frame A) when edges_match() succeeds.
bool match_one_edge_lazy(
    float2 base, bool mapped_ok, int2 p_curr,
    float3 ch_c, float3 ch_r, float3 ch_d,
    inout StrokeProbe now, inout bool now_finished,
    bool exact, out bool is_dim, out float dim_strength) {
    is_dim = false;
    dim_strength = 1.0;
    bool matched = false;
    [branch] if (mapped_ok) {
        float lc, lr, ld;
        bool valid3;
        if (exact) {
            int2 ip = int2(base);
            bool vc = false, vr = false, vd = false;
            lc = previous_channel_if_valid_int(ip, now.channel, vc);
            lr = previous_channel_if_valid_int(ip + int2(1, 0), now.channel, vr);
            ld = previous_channel_if_valid_int(ip + int2(0, 1), now.channel, vd);
            valid3 = vc && vr && vd;
        } else {
            CameraSample c = still_previous(base);
            CameraSample r = still_previous(base + float2(1.0, 0.0));
            CameraSample d = still_previous(base + float2(0.0, 1.0));
            lc = select_edge_channel(edge_channels(c.color), now.channel);
            lr = select_edge_channel(edge_channels(r.color), now.channel);
            ld = select_edge_channel(edge_channels(d.color), now.channel);
            valid3 = min(c.valid, min(r.valid, d.valid)) >= 0.5;
        }
        StrokeProbe before;
        before.gradient = float2(lr - lc, ld - lc);
        before.strength = length(before.gradient);
        before.axis = float2(1.0, 0.0);
        before.edge = valid3 && before.strength >= (!exact ? 0.65 * kStillEdge : kStillEdge);
        before.stroke = false;
        before.sharpness = 0.0;
        before.channel = now.channel;
        matched = edges_match(before, now, kStillMatchRatio, !exact);
        [branch] if (matched) {
            if (!now_finished) {
                finish_current_probe(p_curr, ch_c, ch_r, ch_d, now);
                now_finished = true;
            }
            float weakest = min(before.strength, now.strength);
            [branch] if (weakest < kStillDim && now.sharpness >= kStillSharp) {
                float2 axis = abs(before.gradient.x) >= abs(before.gradient.y)
                    ? float2(sign(before.gradient.x), 0.0)
                    : float2(0.0, sign(before.gradient.y));
                bool forward = axis.x > 0.0 || axis.y > 0.0;
                float luma_next = abs(axis.x) > 0.0 ? lr : ld;
                float near_plus = forward ? luma_next : lc;
                float near_minus = forward ? lc : luma_next;
                float2 plus_at = forward ? abs(axis) : float2(0.0, 0.0);
                float2 minus_at = forward ? float2(0.0, 0.0) : abs(axis);
                float lfp, lfm;
                bool far_ok;
                if (exact) {
                    int2 ip = int2(base);
                    int2 ia = int2(axis);
                    bool vfp = false, vfm = false;
                    lfp = previous_channel_if_valid_int(ip + int2(plus_at) + 2 * ia, now.channel, vfp);
                    lfm = previous_channel_if_valid_int(ip + int2(minus_at) - 2 * ia, now.channel, vfm);
                    far_ok = vfp && vfm;
                } else {
                    CameraSample fp = still_previous(base + plus_at + 2.0 * axis);
                    CameraSample fm = still_previous(base + minus_at - 2.0 * axis);
                    lfp = select_edge_channel(edge_channels(fp.color), now.channel);
                    lfm = select_edge_channel(edge_channels(fm.color), now.channel);
                    far_ok = fp.valid >= 0.5 && fm.valid >= 0.5;
                }
                float near_rise = near_plus - near_minus;
                float span_rise = lfp - lfm;
                float b_sharp = far_ok ? near_rise / max(max(span_rise, near_rise), 1.0e-4) : 0.0;
                if (b_sharp >= kStillSharp) {
                    is_dim = true;
                    dim_strength = weakest;
                }
            }
        }
    }
    return matched;
}

// Fast gradient-only check for cockpit `moved_edge` (never needs far taps).
bool moved_edge_matches(float2 pixel, StrokeProbe now, bool pose_identity) {
    float2 base = pixel;
    bool mapped_ok = true;
    [branch] if (!pose_identity) {
        MappedCoordinate mapped = map_target_to_source(pixel, PreviousMappings[ViewIndex]);
        base = mapped.coordinate;
        mapped_ok = mapped.valid >= 0.5;
    }
    bool matched = false;
    [branch] if (mapped_ok) {
        CameraSample c = still_previous(base);
        CameraSample r = still_previous(base + float2(1.0, 0.0));
        CameraSample d = still_previous(base + float2(0.0, 1.0));
        float lc = select_edge_channel(edge_channels(c.color), now.channel);
        float lr = select_edge_channel(edge_channels(r.color), now.channel);
        float ld = select_edge_channel(edge_channels(d.color), now.channel);
        StrokeProbe moved;
        moved.gradient = float2(lr - lc, ld - lc);
        moved.strength = length(moved.gradient);
        moved.axis = float2(1.0, 0.0);
        moved.edge = min(c.valid, min(r.valid, d.valid)) >= 0.5 && moved.strength >= kStillEdge;
        moved.stroke = false;
        moved.sharpness = 0.0;
        moved.channel = now.channel;
        matched = edges_match(moved, now, kStillMatchRatio, false);
    }
    return matched;
}

StillMatch match_still_edges_lazy(
    float2 base_even, bool ok_even, int2 p_even,
    float3 c0, float3 r0, float3 d0,
    float2 base_odd, bool ok_odd, int2 p_odd,
    float3 c1, float3 r1, float3 d1,
    inout StrokeProbe now, inout bool now_finished,
    inout StrokeProbe now_odd, inout bool now_odd_finished,
    bool exact) {
    StillMatch match;
    match.matched = false;
    match.stroke = false;
    match.dim = false;
    match.dim_strength = 1.0;
    bool bright = false;
    [branch] if (now.edge) {
        bool dim0 = false; float ds0 = 1.0;
        match.matched = match_one_edge_lazy(
            base_even, ok_even, p_even, c0, r0, d0, now, now_finished, exact, dim0, ds0);
        match.stroke = match.matched && now.stroke;
        if (match.matched && dim0) {
            match.dim = true;
            match.dim_strength = min(match.dim_strength, ds0);
        } else if (match.matched) {
            bright = true;
        }
    }
    [branch] if (now_odd.edge) {
        bool dim1 = false; float ds1 = 1.0;
        bool matched_odd = match_one_edge_lazy(
            base_odd, ok_odd, p_odd, c1, r1, d1,
            now_odd, now_odd_finished, exact, dim1, ds1);
        match.stroke = match.stroke || (matched_odd && now_odd.stroke);
        match.matched = match.matched || matched_odd;
        if (matched_odd && dim1) {
            match.dim = true;
            match.dim_strength = min(match.dim_strength, ds1);
        } else if (matched_odd) {
            bright = true;
        }
    }
    match.dim = match.dim && !bright;
    return match;
}

StrokeProbe init_current_gradient(float3 c, float3 r, float3 d) {
    StrokeProbe probe;
    bool valid = min(c.x, min(r.x, d.x)) >= 0.0;
    float2 gy = float2(r.x - c.x, d.x - c.x);
    float sy = length(gy);
    float2 gcg = float2(r.y - c.y, d.y - c.y);
    float scg = length(gcg);
    float2 gco = float2(r.z - c.z, d.z - c.z);
    float sco = length(gco);
    if (sy >= scg && sy >= sco) {
        probe.gradient = gy;
        probe.strength = sy;
        probe.channel = 0u;
    } else if (scg >= sco) {
        probe.gradient = gcg;
        probe.strength = scg;
        probe.channel = 1u;
    } else {
        probe.gradient = gco;
        probe.strength = sco;
        probe.channel = 2u;
    }
    probe.axis = float2(1.0, 0.0);
    probe.edge = valid && probe.strength >= kStillEdge;
    probe.stroke = false;
    probe.sharpness = 0.0;
    return probe;
}

uint still_mask_pack_flags(bool cockpit, bool bright, bool is_step) {
    return kStillValidBit | kStillCoreBit | kStillInnerBit | (cockpit ? kStillCockpitBit : 0u) |
        (bright ? kStillBrightBit : 0u) | (is_step ? kStillStepBit : 0u);
}

uint pack_moving_delta(int2 d) {
    int2 c = clamp(d, int2(-7, -7), int2(7, 7));
    return uint(c.x + 8) | (uint(c.y + 8) << 4u);
}

// Search Frame A along a sharp thin stroke's normal (+-6 px) when the stroke
// is neither static nor explained by the game's DLSS motion vector (e.g. DCS's
// collimated green pitch ladder/horizon bar moving 1-6 px while clouds behind
// it move 18+ px). Returns packed (dx, dy) B->A delta in [-6..+6], or 0.
uint find_moving_hud_delta(
    float2 pixel, float2 cand_px, int2 cand_p,
    float3 ch_c, float3 ch_r, float3 ch_d,
    inout StrokeProbe cand, inout bool cand_finished,
    bool pose_identity, bool exact, float2 base_a) {
    uint result = 0u;
    float min_str = cand.channel != 0u ? kStillMovingChroma : kStillMovingLuma;
    [branch] if (cand.edge && cand.strength >= min_str) {
        if (!cand_finished) {
            finish_current_probe(cand_p, ch_c, ch_r, ch_d, cand);
            cand_finished = true;
        }
        [branch] if (cand.stroke && (cand.channel != 0u || cand.sharpness >= 0.45)) {
            // Require significant background motion that fails to explain this stroke.
            float2 residual = still_residual(pixel);
            [branch] if (length(residual) >= 3.0 && !moved_edge_matches(cand_px + residual, cand, pose_identity)) {
                // 1D search along the stroke's normal axis (+-6 px) in Frame A: 14 scalar
                // taps along one contiguous line.
                bool horiz_grad = abs(cand.axis.x) > 0.0;
                int2 step_dir = horiz_grad ? int2(1, 0) : int2(0, 1);
                int2 perp_dir = horiz_grad ? int2(0, 1) : int2(1, 0);
                float target_g = horiz_grad ? cand.gradient.x : cand.gradient.y;
                float abs_target = abs(target_g);
                float res_along = dot(residual, float2(step_dir));

                float vals[14];
                bool val_ok[14];
                int2 base_int = int2(base_a);
                [unroll] for (int k = 0; k < 14; ++k) {
                    int off = k - 6;
                    if (exact) {
                        bool ok = false;
                        vals[k] = previous_channel_if_valid_int(base_int + off * step_dir, cand.channel, ok);
                        val_ok[k] = ok;
                    } else {
                        CameraSample cs = still_previous(base_a + float2(off * step_dir));
                        vals[k] = select_edge_channel(edge_channels(cs.color), cand.channel);
                        val_ok[k] = cs.valid >= 0.5;
                    }
                }

                int best_s = 0;
                float best_score = 1.0e9;
                [unroll] for (int m = 0; m < 13; ++m) {
                    int off = m - 6;
                    if (off != 0 && val_ok[m] && val_ok[m + 1] && abs(float(off) - res_along) >= 2.5) {
                        float g1d = vals[m + 1] - vals[m];
                        float abs_g = abs(g1d);
                        if (g1d * target_g > 0.0 && abs_g >= 0.50 * abs_target && abs_target >= 0.50 * abs_g) {
                            float score = abs(float(off)) * 0.05 + abs(abs_g - abs_target) / max(abs_target, 1.0e-4);
                            if (score < best_score) {
                                best_score = score;
                                best_s = off;
                            }
                        }
                    }
                }
                [branch] if (best_s != 0) {
                    // 2D gradient confirmation at best_s (1 extra perpendicular tap) so crossed
                    // edges or noise cannot masquerade as a parallel moving stroke.
                    int bk = best_s + 6;
                    float vc = vals[bk];
                    float v_step = vals[bk + 1];
                    float v_perp = 0.0;
                    bool perp_ok = false;
                    if (exact) {
                        v_perp = previous_channel_if_valid_int(base_int + best_s * step_dir + perp_dir, cand.channel, perp_ok);
                    } else {
                        CameraSample ps = still_previous(base_a + float2(best_s * step_dir + perp_dir));
                        v_perp = select_edge_channel(edge_channels(ps.color), cand.channel);
                        perp_ok = ps.valid >= 0.5;
                    }
                    if (perp_ok) {
                        StrokeProbe before_2d;
                        before_2d.gradient = horiz_grad ? float2(v_step - vc, v_perp - vc) : float2(v_perp - vc, v_step - vc);
                        before_2d.strength = length(before_2d.gradient);
                        before_2d.axis = cand.axis;
                        before_2d.edge = before_2d.strength >= (!exact ? 0.65 * kStillEdge : kStillEdge);
                        before_2d.stroke = false;
                        before_2d.sharpness = 0.0;
                        before_2d.channel = cand.channel;
                        if (edges_match(before_2d, cand, 0.50, !exact)) {
                            result = pack_moving_delta(best_s * step_dir);
                        }
                    }
                }
            }
        }
    }
    return result;
}

// Per texel, whether the stroke at its even pixel or at the odd one
// diagonally next to it stayed in place between the frames (the edge between
// adjacent pixels sits on one of the texel's two columns and one of its two
// rows), or moved along a vector of its own.
groupshared float3 gs_curr_edge[17][17];

[numthreads(8, 8, 1)]
void BuildStillMask(
    uint3 id : SV_DispatchThreadID,
    uint3 gtid : SV_GroupThreadID,
    uint3 gid : SV_GroupID) {
    uint2 size = still_mask_size();
    float4 rect = PreviousMappings[ViewIndex].TargetRect;
    int2 group_base = int2(gid.xy) * 16;
    uint lx = gtid.x * 2u;
    uint ly = gtid.y * 2u;
    int2 p0 = group_base + int2(int(lx), int(ly));
    bool group_interior = float(group_base.x) >= rect.x && float(group_base.y) >= rect.y &&
        float(group_base.x + 16) <= min(rect.x + rect.z - 1.0, float(Width) - 1.0) &&
        float(group_base.y + 16) <= min(rect.y + rect.w - 1.0, float(Height) - 1.0);
    if (group_interior) {
        gs_curr_edge[ly][lx] = edge_channels(still_encoded(CurrentFrame.Load(int4(p0, int(Slice), 0))));
        gs_curr_edge[ly][lx + 1u] = edge_channels(still_encoded(CurrentFrame.Load(int4(p0 + int2(1, 0), int(Slice), 0))));
        gs_curr_edge[ly + 1u][lx] = edge_channels(still_encoded(CurrentFrame.Load(int4(p0 + int2(0, 1), int(Slice), 0))));
        gs_curr_edge[ly + 1u][lx + 1u] = edge_channels(still_encoded(CurrentFrame.Load(int4(p0 + int2(1, 1), int(Slice), 0))));
        if (gtid.x == 7u) {
            gs_curr_edge[ly][16] = edge_channels(still_encoded(CurrentFrame.Load(int4(group_base + int2(16, int(ly)), int(Slice), 0))));
            gs_curr_edge[ly + 1u][16] = edge_channels(still_encoded(CurrentFrame.Load(int4(group_base + int2(16, int(ly + 1u)), int(Slice), 0))));
        }
        if (gtid.y == 7u) {
            gs_curr_edge[16][lx] = edge_channels(still_encoded(CurrentFrame.Load(int4(group_base + int2(int(lx), 16), int(Slice), 0))));
            gs_curr_edge[16][lx + 1u] = edge_channels(still_encoded(CurrentFrame.Load(int4(group_base + int2(int(lx + 1u), 16), int(Slice), 0))));
        }
    } else {
        gs_curr_edge[ly][lx] = current_edge_if_valid(p0);
        gs_curr_edge[ly][lx + 1u] = current_edge_if_valid(p0 + int2(1, 0));
        gs_curr_edge[ly + 1u][lx] = current_edge_if_valid(p0 + int2(0, 1));
        gs_curr_edge[ly + 1u][lx + 1u] = current_edge_if_valid(p0 + int2(1, 1));
        if (gtid.x == 7u) {
            gs_curr_edge[ly][16] = current_edge_if_valid(group_base + int2(16, int(ly)));
            gs_curr_edge[ly + 1u][16] = current_edge_if_valid(group_base + int2(16, int(ly + 1u)));
        }
        if (gtid.y == 7u) {
            gs_curr_edge[16][lx] = current_edge_if_valid(group_base + int2(int(lx), 16));
            gs_curr_edge[16][lx + 1u] = current_edge_if_valid(group_base + int2(int(lx + 1u), 16));
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if (id.x >= size.x || id.y >= size.y) return;
    // The texel's even pixel. A double-wide image's two views each have their
    // own slices: nothing outside this one's half.
    float2 pixel = float2(id.xy) * 2.0;
    if (!coordinate_inside_rect(pixel, rect)) {
        StillMaskOut[uint3(id.xy, still_slice(0u))] = 0u;
        StillMaskOut[uint3(id.xy, still_age_write_slice())] = 0u;
        return;
    }

    // The same place before the eye in the last pair's current frame, which
    // is this one's previous: its ages, where its tile says that one is alive.
    bool exact = still_same_view();
    bool pose_identity = still_same_pose();
    float2 image_place = still_image_place(pixel);
    uint2 previous_texel = uint2(still_mask_texel(image_place));
    uint previous_ages = 0u;
    [branch] if (still_aged() && (StillMaskMip3Out[uint3(previous_texel >> 3u, still_slice(0u))] & 19u) != 0u) {
        previous_ages = StillMaskOut[uint3(previous_texel, still_age_read_slice())];
    }
    // An edge that is gone (a flash behind it) keeps its age for a while.
    uint decayed_helmet = previous_ages & 15u;
    uint decayed_cockpit = previous_ages >> 4u;
    decayed_helmet = decayed_helmet > 1u ? decayed_helmet - 1u : 0u;
    decayed_cockpit = decayed_cockpit > 1u ? decayed_cockpit - 1u : 0u;

    // Check primary parities from LDS; only check the 2 internal 2x2 edges
    // `(1,0)` and `(0,1)` on thin 1-px lines passing the tuned peak/strength
    // gates so textured backgrounds keep the full flat-texel early-out.
    float3 c0 = gs_curr_edge[ly][lx], r0 = gs_curr_edge[ly][lx + 1u], d0 = gs_curr_edge[ly + 1u][lx];
    float3 c1 = gs_curr_edge[ly + 1u][lx + 1u], r1 = gs_curr_edge[ly + 1u][lx + 2u], d1 = gs_curr_edge[ly + 2u][lx + 1u];
    float3 orig_d0 = d0;
    float peak_luma = max(max(c0.x, r0.x), max(d0.x, c1.x));
    int2 p_even = p0;
    float2 px_even = pixel;
    StrokeProbe now = init_current_gradient(c0, r0, d0);
    if (!now.edge && peak_luma >= kStillThinPeak) {
        float3 c_tr_r = gs_curr_edge[ly][lx + 2u];
        StrokeProbe tr = init_current_gradient(r0, c_tr_r, c1);
        if (tr.edge && tr.strength >= kStillThinStrength) {
            now = tr;
            p_even = p0 + int2(1, 0);
            px_even = pixel + float2(1.0, 0.0);
            c0 = r0; r0 = c_tr_r; d0 = c1;
        }
    }
    int2 p_odd = p0 + int2(1, 1);
    float2 px_odd = pixel + float2(1.0, 1.0);
    StrokeProbe now_odd = init_current_gradient(c1, r1, d1);
    if (!now_odd.edge && peak_luma >= kStillThinPeak) {
        float3 c_bl_d = gs_curr_edge[ly + 2u][lx];
        StrokeProbe bl = init_current_gradient(orig_d0, c1, c_bl_d);
        if (bl.edge && bl.strength >= kStillThinStrength) {
            now_odd = bl;
            p_odd = p0 + int2(0, 1);
            px_odd = pixel + float2(0.0, 1.0);
            float3 orig_c1 = c1;
            c1 = orig_d0; r1 = orig_c1; d1 = c_bl_d;
        }
    }

    [branch] if (!now.edge && !now_odd.edge) {
        StillMaskOut[uint3(id.xy, still_slice(0u))] =
            max(decayed_helmet, decayed_cockpit) >= kStillAgePairs ? kStillAgeAliveBit : 0u;
        StillMaskOut[uint3(id.xy, still_age_write_slice())] = decayed_helmet | (decayed_cockpit << 4u);
        return;
    }

    uint word = 0u;
    bool now_finished = false, now_odd_finished = false;
    // The edge at its own place before the eye in A: a helmet's symbology and
    // DCS's flat windows are there whatever the head did. No search around it:
    // a world edge moving a few pixels a pair would match at its offset.
    StillMatch helmet = match_still_edges_lazy(
        image_place + (px_even - pixel), true, p_even, c0, r0, d0, image_place + (px_odd - pixel), true, p_odd,
        c1, r1, d1, now, now_finished, now_odd, now_odd_finished, exact);
    // And at its place in A through the head pose: a cockpit's. Where the head
    // moved it less than half a pixel the two places are one.
    MappedCoordinate pose_mapped = (MappedCoordinate)0;
    float pose_shift = 0.0;
    [branch] if (!pose_identity) {
        pose_mapped = map_target_to_source(pixel, PreviousMappings[ViewIndex]);
        pose_shift = pose_mapped.valid >= 0.5 ? length(pose_mapped.coordinate - image_place) : 0.0;
    }
    StillMatch cockpit = helmet;
    [branch] if (pose_shift >= 0.5) {
        cockpit = match_still_edges_lazy(
            pose_mapped.coordinate + (px_even - pixel), pose_mapped.valid >= 0.5, p_even, c0, r0, d0,
            pose_mapped.coordinate + (px_odd - pixel), pose_mapped.valid >= 0.5, p_odd, c1, r1, d1,
            now, now_finished, now_odd, now_odd_finished, false);
    }
    uint helmet_age = 0u, cockpit_age = 0u;
    uint moving_delta = 0u;
    [branch] if (helmet.matched || cockpit.matched) {
        // The age byte holds a helmet's in bits 0-3 and a cockpit's in bits
        // 4-7: a cockpit's stroke was where the pose put it in A.
        // Read whatever the tile says: an age of one is not marked there.
        uint previous_helmet = 0u;
        uint previous_cockpit = 0u;
        [branch] if (still_aged()) {
            uint own = StillMaskOut[uint3(previous_texel, still_age_read_slice())];
            previous_helmet = own & 15u;
            previous_cockpit = own >> 4u;
            [branch] if (cockpit.matched && !pose_identity) {
                previous_cockpit = pose_mapped.valid >= 0.5 ? StillMaskOut[uint3(
                    uint2(still_mask_texel(pose_mapped.coordinate)), still_age_read_slice())] >> 4u : 0u;
            }
        }
        if (!helmet.matched) {
            helmet_age = decayed_helmet;
        }
        float2 residual = still_residual(pixel);
        float res_len = length(residual);
        bool residual_moved = res_len >= 1.0;
        bool moved_edge = false;
        bool parallel_to_motion = false;
        [branch] if (residual_moved) {
            float2 res_dir = residual / res_len;
            [branch] if (now.edge) {
                moved_edge = moved_edge_matches(px_even + residual, now, pose_identity);
                if (moved_edge) {
                    parallel_to_motion = abs(dot(now.gradient, res_dir)) < 0.35 * now.strength;
                }
            }
            [branch] if (now_odd.edge && !moved_edge) {
                moved_edge = moved_edge_matches(px_odd + residual, now_odd, pose_identity);
                if (moved_edge) {
                    parallel_to_motion = abs(dot(now_odd.gradient, res_dir)) < 0.35 * now_odd.strength;
                }
            }
        }
        [branch] if (pose_identity && helmet.matched && cockpit.matched) {
            if (!residual_moved) {
                helmet_age = previous_helmet;
                cockpit_age = previous_cockpit;
            } else {
                bool shared_judged;
                float shared_still, shared_moved, shared_bt_still, shared_bt_moved;
                measure_still_errors(pixel, residual, 0.0, kProbeImage, true,
                    shared_judged, shared_still, shared_moved, shared_bt_still, shared_bt_moved);
                helmet_age = judge_age_from_errors(true, helmet, moved_edge, parallel_to_motion,
                    shared_judged, shared_still, shared_moved, shared_bt_still, shared_bt_moved,
                    previous_helmet);
                cockpit_age = judge_age_from_errors(false, cockpit, moved_edge, parallel_to_motion,
                    shared_judged, shared_still, shared_moved, shared_bt_still, shared_bt_moved,
                    previous_cockpit);
            }
        } else {
            [branch] if (helmet.matched) {
                helmet_age = judge_still_age(pixel, residual, pose_shift, kProbeImage, helmet,
                    moved_edge, parallel_to_motion, previous_helmet, pose_identity);
            }
            [branch] if (cockpit.matched) {
                if (!residual_moved) {
                    cockpit_age = previous_cockpit;
                } else {
                    cockpit_age = judge_still_age(pixel, residual, pose_shift, kProbePose, cockpit,
                        moved_edge, parallel_to_motion, previous_cockpit, pose_identity);
                }
            }
        }
    } else {
        helmet_age = decayed_helmet;
        cockpit_age = decayed_cockpit;
        float2 candidate_base = pose_shift >= 0.5 ? pose_mapped.coordinate : image_place;
        bool pick_odd = now_odd.edge && (!now.edge || now_odd.strength > now.strength);
        if (pick_odd) {
            moving_delta = find_moving_hud_delta(
                pixel, px_odd, p_odd, c1, r1, d1, now_odd, now_odd_finished,
                pose_identity, exact && pose_shift < 0.5, candidate_base + (px_odd - pixel));
        } else if (now.edge) {
            moving_delta = find_moving_hud_delta(
                pixel, px_even, p_even, c0, r0, d0, now, now_finished,
                pose_identity, exact && pose_shift < 0.5, candidate_base + (px_even - pixel));
        }
    }
    bool helmet_ready = helmet.matched && helmet_age >= kStillAgePairs + (helmet.stroke ? 0u : 1u);
    bool cockpit_ready = cockpit.matched && cockpit_age >= kStillAgePairs + (cockpit.stroke ? 0u : 1u);
    float max_strength = max(now.strength, now_odd.strength);
    float max_sharpness = max(now.sharpness, now_odd.sharpness);
    if (cockpit_ready && (!helmet_ready || (pose_shift >= 1.0 && cockpit_age > helmet_age))) {
        bool bright = !cockpit.dim && peak_luma >= 0.25 && max_strength >= 0.08;
        bool is_step = !cockpit.stroke && max_sharpness >= 0.45;
        word = still_mask_pack_flags(true, bright, is_step);
    } else if (helmet_ready) {
        bool bright = !helmet.dim && peak_luma >= 0.25 && max_strength >= 0.08;
        bool is_step = !helmet.stroke && max_sharpness >= 0.45;
        word = still_mask_pack_flags(false, bright, is_step);
    } else if (moving_delta != 0u) {
        bool bright = peak_luma >= 0.25 && max_strength >= 0.08;
        word = kStillValidBit | kStillCoreBit | kStillInnerBit | kStillCockpitBit | kStillMovingBit |
            (bright ? kStillBrightBit : 0u);
    } else if (helmet_age >= kStillAgePairs || cockpit_age >= kStillAgePairs) {
        word = kStillAgeAliveBit;
    }
    StillMaskOut[uint3(id.xy, still_slice(0u))] = word;
    StillMaskOut[uint3(id.xy, still_age_write_slice())] = helmet_age | (cockpit_age << 4u);
    if (moving_delta != 0u) {
        StillMaskOut[uint3(id.xy, still_slice(4u))] = moving_delta;
    }
}

// The mask grown: a texel around it is held too, a further one around bright
// strokes only refuses samples, and a moving stroke's vector is given to the
// pixels it passes over. And what each 16x16 pixels hold.
groupshared uint gs_still_dilate[14][14];
groupshared uint gs_moving_delta[14][14];
groupshared uint gs_still_tile_any;
groupshared uint gs_still_out_bits;
groupshared uint gs_still_coarse_hint;

[numthreads(8, 8, 1)]
void DilateStillMask(
    uint3 id : SV_DispatchThreadID,
    uint3 gtid : SV_GroupThreadID,
    uint3 gid : SV_GroupID) {
    uint2 size = still_mask_size();
    int2 limit = int2(size) - int2(1, 1);
    int2 group_origin = int2(gid.xy) * 8 - int2(3, 3);
    uint flat_tid = gtid.y * 8u + gtid.x;
    uint slice_base = still_slice(0u);
    if (flat_tid == 0u) {
        uint2 m4_size = (size + 15u) >> 4u;
        uint2 m4_coord = min(gid.xy >> 1u, max(m4_size, uint2(1u, 1u)) - 1u);
        gs_still_coarse_hint = StillMaskMip4Out[uint3(m4_coord, slice_base + 1u)];
        gs_still_tile_any = 0u;
        gs_still_out_bits = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    // Load only the inner 10x10 tile first (centered at [2..11] x [2..11]).
    uint local_any = 0u;
    for (uint idx = flat_tid; idx < 100u; idx += 64u) {
        int2 loc = int2(idx % 10u, idx / 10u) + int2(2, 2);
        int2 texel = clamp(group_origin + loc, int2(0, 0), limit);
        uint v = StillMaskOut[uint3(texel, slice_base)];
        gs_still_dilate[loc.y][loc.x] = v;
        local_any |= v;
    }
    if (local_any != 0u) {
        InterlockedOr(gs_still_tile_any, local_any);
    }
    GroupMemoryBarrierWithGroupSync();
    uint tile_any = gs_still_tile_any;
    // The outer ring, which refuses samples and holds nothing: four pixels, on
    // bright strokes (the original's margin "Balanced"; its wider ones and
    // the tight one are left out).
    bool need_outer4 = (tile_any & kStillBrightBit) != 0u || (gs_still_coarse_hint & 3u) != 0u;
    bool need_moving = ((tile_any & kStillMovingBit) != 0u) || ((gs_still_coarse_hint & 32u) != 0u);
    bool load_outer4 = need_outer4 || need_moving;

    // Load the 44-texel +-4 px perimeter ([1..12] border) only on/near HUD tiles.
    if (load_outer4 && flat_tid < 44u) {
        int2 loc;
        if (flat_tid < 12u) {
            loc = int2(int(flat_tid) + 1, 1);
        } else if (flat_tid < 24u) {
            loc = int2(int(flat_tid - 12u) + 1, 12);
        } else if (flat_tid < 34u) {
            loc = int2(1, int(flat_tid - 24u) + 2);
        } else {
            loc = int2(12, int(flat_tid - 34u) + 2);
        }
        int2 texel = clamp(group_origin + loc, int2(0, 0), limit);
        gs_still_dilate[loc.y][loc.x] = StillMaskOut[uint3(texel, slice_base)];
    }
    // Load the 52-texel +-6 px perimeter ([0..13] border) on moving-HUD tiles.
    if (need_moving && flat_tid < 52u) {
        int2 loc;
        if (flat_tid < 14u) {
            loc = int2(int(flat_tid), 0);
        } else if (flat_tid < 28u) {
            loc = int2(int(flat_tid - 14u), 13);
        } else if (flat_tid < 40u) {
            loc = int2(0, int(flat_tid - 28u) + 1);
        } else {
            loc = int2(13, int(flat_tid - 40u) + 1);
        }
        int2 texel = clamp(group_origin + loc, int2(0, 0), limit);
        gs_still_dilate[loc.y][loc.x] = StillMaskOut[uint3(texel, slice_base)];
    }
    GroupMemoryBarrierWithGroupSync();

    // Load moving-HUD deltas into LDS only on tiles that actually have moving HUD strokes
    // (and only at texels whose raw slice-0 word has kStillMovingBit set).
    if (need_moving) {
        for (uint midx = flat_tid; midx < 196u; midx += 64u) {
            int2 mloc = int2(midx % 14u, midx / 14u);
            uint mv_delta = 0u;
            if ((gs_still_dilate[mloc.y][mloc.x] & kStillMovingBit) != 0u) {
                int2 mtexel = clamp(group_origin + mloc, int2(0, 0), limit);
                mv_delta = StillMaskOut[uint3(mtexel, slice_base + 4u)];
            }
            gs_moving_delta[mloc.y][mloc.x] = mv_delta;
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (id.x < size.x && id.y < size.y) {
        uint grown = 0u;
        uint alive_bit = 0u;
        uint out_delta = 0u;
        [branch] if (tile_any != 0u || load_outer4) {
            uint center = gs_still_dilate[gtid.y + 3u][gtid.x + 3u];
            bool center_moving = (center & kStillMovingBit) != 0u;
            grown = (!center_moving && (center & kStillValidBit) != 0u) ? center : 0u;
            alive_bit = (center & kStillAgeAliveBit) != 0u ? 16u : 0u;
            // Suppress isolated 1-2 texel kStillStepBit vertices at thin-HUD
            // L-corners/T-junctions while keeping continuous translucent panel
            // borders (which always have >= 3 step texels in their 3x3 block).
            uint step_count = 0u;
            if ((tile_any & kStillStepBit) != 0u) {
                [unroll] for (uint dy = 2u; dy <= 4u; ++dy) {
                    [unroll] for (uint dx = 2u; dx <= 4u; ++dx) {
                        if ((gs_still_dilate[gtid.y + dy][gtid.x + dx] & kStillStepBit) != 0u) {
                            ++step_count;
                        }
                    }
                }
                if (step_count < 3u) {
                    grown &= ~kStillStepBit;
                }
            }
            if (grown == 0u && (tile_any & kStillValidBit) != 0u) {
                uint inner = 0u;
                uint inner_flags = 0u;
                [unroll] for (uint dy = 2u; dy <= 4u; ++dy) {
                    [unroll] for (uint dx = 2u; dx <= 4u; ++dx) {
                        uint n = gs_still_dilate[gtid.y + dy][gtid.x + dx];
                        if ((n & kStillValidBit) != 0u && (n & kStillMovingBit) == 0u) {
                            if (inner == 0u) inner = n;
                            inner_flags |= (n & (kStillBrightBit | kStillStepBit));
                        }
                    }
                }
                if (inner != 0u) {
                    if (step_count < 3u) inner_flags &= ~kStillStepBit;
                    grown = (inner & (kStillValidBit | kStillCockpitBit)) | kStillInnerBit | inner_flags;
                }
            }
            if (grown == 0u && need_outer4) {
                uint outer = 0u;
                [unroll] for (uint d = 0u; d <= 4u; ++d) {
                    uint n0 = gs_still_dilate[gtid.y + 1u][gtid.x + 1u + d];
                    uint n1 = gs_still_dilate[gtid.y + 5u][gtid.x + 1u + d];
                    if (outer == 0u && (n0 & kStillBrightBit) != 0u && (n0 & kStillMovingBit) == 0u) outer = n0;
                    if (outer == 0u && (n1 & kStillBrightBit) != 0u && (n1 & kStillMovingBit) == 0u) outer = n1;
                }
                [unroll] for (uint r = 1u; r <= 3u; ++r) {
                    uint n2 = gs_still_dilate[gtid.y + 1u + r][gtid.x + 1u];
                    uint n3 = gs_still_dilate[gtid.y + 1u + r][gtid.x + 5u];
                    if (outer == 0u && (n2 & kStillBrightBit) != 0u && (n2 & kStillMovingBit) == 0u) outer = n2;
                    if (outer == 0u && (n3 & kStillBrightBit) != 0u && (n3 & kStillMovingBit) == 0u) outer = n3;
                }
                if (outer != 0u) {
                    grown = outer & (kStillValidBit | kStillCockpitBit | kStillBrightBit);
                }
            }
            bool static_hold = (grown & kStillInnerBit) != 0u;
            if (need_moving && !static_hold) {
                if (center_moving) {
                    grown = center;
                    out_delta = gs_moving_delta[gtid.y + 3u][gtid.x + 3u];
                } else {
                    uint best_delta = 0u;
                    int best_d2 = 99;
                    bool excl_hit = false;
                    static const int excl_b_d2 = 2;
                    static const float excl_a_r2 = 9.0;
                    [loop] for (int oy = -3; oy <= 3; ++oy) {
                        [loop] for (int ox = -3; ox <= 3; ++ox) {
                            if (ox == 0 && oy == 0) continue;
                            uint n = gs_still_dilate[int(gtid.y) + 3 + oy][int(gtid.x) + 3 + ox];
                            if ((n & kStillMovingBit) == 0u) continue;
                            uint nd = gs_moving_delta[int(gtid.y) + 3 + oy][int(gtid.x) + 3 + ox];
                            if (nd == 0u) continue;
                            float2 d = unpack_moving_delta(nd);
                            float2 px_v = float2(float(-2 * ox), float(-2 * oy));
                            float len2 = max(dot(d, d), 1.0);
                            float t_proj = dot(px_v, d) / len2;
                            float2 perp = px_v - saturate(t_proj) * d;
                            int d2 = ox * ox + oy * oy;
                            if (t_proj >= -0.35 && t_proj <= 1.35 && dot(perp, perp) <= 6.25 && d2 < best_d2) {
                                best_d2 = d2;
                                best_delta = nd;
                            }
                            float2 da = px_v - d;
                            if (d2 <= excl_b_d2 || dot(da, da) <= excl_a_r2) {
                                excl_hit = true;
                            }
                        }
                    }
                    if (best_delta != 0u) {
                        grown |= kStillMovingBit | kStillInnerBit | kStillCockpitBit |
                            (excl_hit ? kStillValidBit : 0u);
                        out_delta = best_delta;
                    } else if (excl_hit) {
                        grown |= kStillValidBit | kStillCockpitBit;
                    }
                }
            }
        }
        StillMaskOut[uint3(id.xy, slice_base + 1u)] = grown;
        if (out_delta != 0u) {
            StillMaskOut[uint3(id.xy, slice_base + 5u)] = out_delta;
        }
        uint tier = still_mask_tier(grown);
        bool is_step = (grown & kStillStepBit) != 0u;
        bool is_moving = (grown & kStillMovingBit) != 0u;
        uint bits = alive_bit |
               (tier == kStillHelmet ? (1u | (is_step ? 4u : 0u)) : 0u) |
               ((tier == kStillCockpit || is_moving) ? (2u | (is_step ? 8u : 0u)) : 0u) |
               (is_moving ? 32u : 0u);
        if (bits != 0u) {
            InterlockedOr(gs_still_out_bits, bits);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (flat_tid == 0u) {
        StillMaskMip3Out[uint3(gid.xy, slice_base)] = gs_still_out_bits;
    }
}

// What each 32x32 pixels hold, and those within one and two such tiles.
groupshared uint gs_still_m4[12][12];

[numthreads(8, 8, 1)]
void CoarseStillMask(
    uint3 id : SV_DispatchThreadID,
    uint3 gtid : SV_GroupThreadID,
    uint3 gid : SV_GroupID) {
    uint2 size = still_mask_size();
    uint2 m3_size = (size + 7u) >> 3u;
    uint2 m4_size = (size + 15u) >> 4u;
    int2 m4_origin = int2(gid.xy) * 8 - int2(2, 2);
    uint flat_tid = gtid.y * 8u + gtid.x;
    uint slice_base = still_slice(0u);
    for (uint idx = flat_tid; idx < 144u; idx += 64u) {
        int2 loc = int2(idx % 12u, idx / 12u);
        int2 c = m4_origin + loc;
        uint v = 0u;
        if (c.x >= 0 && c.y >= 0 && uint(c.x) < m4_size.x && uint(c.y) < m4_size.y) {
            uint2 b = uint2(c) * 2u;
            v = StillMaskMip3Out[uint3(b, slice_base)];
            if (b.x + 1u < m3_size.x) {
                v |= StillMaskMip3Out[uint3(b + uint2(1u, 0u), slice_base)];
            }
            if (b.y + 1u < m3_size.y) {
                v |= StillMaskMip3Out[uint3(b + uint2(0u, 1u), slice_base)];
            }
            if (b.x + 1u < m3_size.x && b.y + 1u < m3_size.y) {
                v |= StillMaskMip3Out[uint3(b + uint2(1u, 1u), slice_base)];
            }
        }
        gs_still_m4[loc.y][loc.x] = v;
    }
    GroupMemoryBarrierWithGroupSync();

    if (id.x >= m4_size.x || id.y >= m4_size.y) return;
    uint exact = gs_still_m4[gtid.y + 2u][gtid.x + 2u];
    uint dil3 = 0u;
    [unroll] for (uint dy = 1u; dy <= 3u; ++dy) {
        [unroll] for (uint dx = 1u; dx <= 3u; ++dx) {
            dil3 |= gs_still_m4[gtid.y + dy][gtid.x + dx];
        }
    }
    uint dil5 = dil3;
    [unroll] for (uint d = 0u; d <= 4u; ++d) {
        dil5 |= gs_still_m4[gtid.y][gtid.x + d];
        dil5 |= gs_still_m4[gtid.y + 4u][gtid.x + d];
    }
    [unroll] for (uint r = 1u; r <= 3u; ++r) {
        dil5 |= gs_still_m4[gtid.y + r][gtid.x];
        dil5 |= gs_still_m4[gtid.y + r][gtid.x + 4u];
    }
    StillMaskMip4Out[uint3(id.xy, slice_base + 0u)] = exact;
    StillMaskMip4Out[uint3(id.xy, slice_base + 1u)] = dil3;
    // Pack exact (bits 4..5) and dil3 +-32 px (bits 6..7) alongside dil5 +-64 px
    // (bits 0..3) so a composition gets all three coarse tiers from ONE load.
    StillMaskMip4Out[uint3(id.xy, slice_base + 2u)] =
        (dil5 & 15u) | ((exact & 3u) << 4u) | ((dil3 & 3u) << 6u);
}

groupshared uint gs_still_global[256];

// Tiles with something still in them, counted (from bit 8) beside their bits.
uint still_merge(uint a, uint b) {
    return (((a >> 8u) + (b >> 8u)) << 8u) | ((a | b) & 255u);
}

// The whole view's bits, and beside them the number of its tiles that hold
// something, in two bytes: what the layer reads back for its log (not in
// the original).
[numthreads(16, 16, 1)]
void ReduceStillMask(uint3 gtid : SV_GroupThreadID) {
    uint2 tiles = (still_mask_size() + 15u) >> 4u;
    uint merged = 0u;
    for (uint y = gtid.y; y < tiles.y; y += 16u) {
        for (uint x = gtid.x; x < tiles.x; x += 16u) {
            uint bits = StillMaskMip4Out[uint3(x, y, still_slice(0u))];
            merged = still_merge(merged, bits | ((bits & 3u) != 0u ? 256u : 0u));
        }
    }
    uint tid = gtid.y * 16u + gtid.x;
    gs_still_global[tid] = merged;
    GroupMemoryBarrierWithGroupSync();
    if (tid < 128u) gs_still_global[tid] = still_merge(gs_still_global[tid], gs_still_global[tid + 128u]);
    GroupMemoryBarrierWithGroupSync();
    if (tid < 64u) gs_still_global[tid] = still_merge(gs_still_global[tid], gs_still_global[tid + 64u]);
    GroupMemoryBarrierWithGroupSync();
    if (tid < 32u) gs_still_global[tid] = still_merge(gs_still_global[tid], gs_still_global[tid + 32u]);
    GroupMemoryBarrierWithGroupSync();
    if (tid < 16u) gs_still_global[tid] = still_merge(gs_still_global[tid], gs_still_global[tid + 16u]);
    GroupMemoryBarrierWithGroupSync();
    if (tid < 8u) gs_still_global[tid] = still_merge(gs_still_global[tid], gs_still_global[tid + 8u]);
    GroupMemoryBarrierWithGroupSync();
    if (tid < 4u) gs_still_global[tid] = still_merge(gs_still_global[tid], gs_still_global[tid + 4u]);
    GroupMemoryBarrierWithGroupSync();
    if (tid < 2u) gs_still_global[tid] = still_merge(gs_still_global[tid], gs_still_global[tid + 2u]);
    GroupMemoryBarrierWithGroupSync();
    if (tid == 0u) {
        uint all = still_merge(gs_still_global[0], gs_still_global[1]);
        StillMaskMip4Out[uint3(0u, 0u, still_slice(3u))] = all & 255u;
        StillMaskMip4Out[uint3(1u, 0u, still_slice(3u))] = (all >> 8u) & 255u;
        StillMaskMip4Out[uint3(2u, 0u, still_slice(3u))] = (all >> 16u) & 255u;
    }
}
#endif

// DCS Control (0282): the head-mesh pass (`[ofxr] cockpit_head_mesh`), after a
// view's composition: geometry that moves with the head (cockpit_mask.hlsl,
// head_cell: the AH-64D's monocle rim). The compositions take the cockpit for
// still in tracking space; in a head turn such geometry then has two places
// (the current frame's, and the previous frame's carried through the head's
// rotation, 100 px and more apart) and came out cross-faded and torn along the
// flow's cells. Its place in a generated image is the helmet symbology's
// (HudRotation::helmet_to_source, 0230/0242/0274): the same tangent of the eye
// at the image's own display time. So here, and only around such geometry:
//  - the geometry itself from the current frame alone, read at that tangent
//    (GameMotionScale, GameMotionJitterDelta: the rotation x y, z w; both
//    unused by this pass otherwise). GameMotionRect: cockpit_mask.hlsl's HeadToPrevious;
//  - what it leaves free: the two frames at the very pixel (the cockpit is
//    still, and the world is after the rotation), each only where it does not
//    show the geometry itself, and the one that has the pixel on the same side
//    of it as this image: the glass inside the monocle's rim darkens what is
//    behind it, and a mix of both sides showed as blocks along the rim.
// Everything else is discarded: the composition's pixel stays.
// How far geometry covers a border texel of its depth the colours tell: at one
// raw tangent the two frames agree on it, and what is behind it agrees between
// the frames at one place of the cockpit instead (head_cover).
#if XRFG_COCKPIT_DEPTH
// 0 none, 1 a border texel, 2 inside; `pixel` outside the view: none.
uint head_state(float2 pixel) {
    float4 rect = PreviousMappings[ViewIndex].TargetRect;
    float2 relative = pixel - rect.xy + 0.5;
    uint state = 0u;
    [branch] if (all(relative >= 0.0) && all(relative <= rect.zw)) {
        float cell = float(4u << ((SynthesisFlags >> 6) & 3u));
        float value = CockpitMask.Load(int4(int2(relative / cell), int(ViewIndex), 0)).z;
        state = value <= -1536.0 ? 2u : (value <= -512.0 ? 1u : 0u);
    }
    return state;
}

// A direction of this view (its ray, not normalised) as a pixel of it.
float2 head_pixel(float3 ray) {
    float4 rect = PreviousMappings[ViewIndex].TargetRect;
    float4 tangents = PreviousMappings[ViewIndex].TargetTangents;
    float2 tangent = ray.xy / max(-ray.z, 1.0e-5);
    return rect.xy + (tangent - tangents.xz) / float2(tangents.y - tangents.x, tangents.w - tangents.z) * rect.zw - 0.5;
}

float3 head_ray(float2 pixel) {
    float4 rect = PreviousMappings[ViewIndex].TargetRect;
    float4 tangents = PreviousMappings[ViewIndex].TargetTangents;
    float2 uv = (pixel - rect.xy + 0.5) / rect.zw;
    return float3(lerp(tangents.x, tangents.y, uv.x), lerp(tangents.z, tangents.w, uv.y), -1.0);
}

// The previous frame where geometry fixed to the head, now at `pixel`, was in it.
CameraSample head_previous(float2 pixel) {
    CameraMapping mapping = PreviousMappings[ViewIndex];
    float3 ray = rotate_by_quaternion(GameMotionRect, head_ray(pixel));
    float2 tangent = ray.xy / max(-ray.z, 1.0e-5);
    float2 uv = (tangent - mapping.SourceTangents.xz) / float2(
        mapping.SourceTangents.y - mapping.SourceTangents.x, mapping.SourceTangents.w - mapping.SourceTangents.z);
    CameraSample output = (CameraSample)0;
    output.color = float4(0.0, 0.0, 0.0, 1.0);
    if (all(uv >= 0.0) && all(uv <= 1.0)) {
        output.color = bilinear_previous_source(mapping.SourceRect.xy + uv * mapping.SourceRect.zw - 0.5, Slice);
        output.valid = 1.0;
    }
    return output;
}

// The largest channel's difference of the encoded values (UseGameMotion bit
// 17: the view reads linear light).
float head_error(float4 a, float4 b) {
    bool linear_view = (UseGameMotion & kQualityLinearInput) != 0u;
    return max3(abs((linear_view ? quality_srgb_encode(a.rgb) : a.rgb) - (linear_view ? quality_srgb_encode(b.rgb) : b.rgb)));
}

// How much of what the current frame shows at `pixel` is head-fixed geometry,
// 0 to 1.
float head_cover(float2 pixel) {
    uint state = head_state(pixel);
    float cover = state == 2u ? 1.0 : 0.0;
    [branch] if (state == 1u) {
        static const float2 taps[5] = {
            float2(0.0, 0.0), float2(1.5, 0.0), float2(-1.5, 0.0), float2(0.0, 1.5), float2(0.0, -1.5)};
        float fixed_error = 0.0, still_error = 0.0, count = 0.0;
        [unroll] for (uint tap = 0; tap < 5; ++tap) {
            CameraSample current = sample_current_target(pixel + taps[tap], Slice, ViewIndex);
            CameraSample at_tangent = head_previous(pixel + taps[tap]);
            CameraSample at_place = sample_previous_target(pixel + taps[tap], Slice, ViewIndex);
            if (current.valid >= 0.5 && at_tangent.valid >= 0.5) {
                float weight = tap == 0u ? 2.0 : 1.0;
                fixed_error += weight * head_error(current.color, at_tangent.color);
                still_error += weight * (at_place.valid >= 0.5 ? head_error(current.color, at_place.color) : 1.0);
                count += weight;
            }
        }
        fixed_error /= max(count, 1.0);
        still_error /= max(count, 1.0);
        cover = count > 0.0
            ? saturate((still_error - fixed_error) / 0.03 + 1.0) * (1.0 - smoothstep(0.10, 0.25, fixed_error)) : 1.0;
    }
    return cover;
}

// The strongest state on the way between two places, their ends left out.
uint head_between(float2 from, float2 to) {
    uint state = 0u;
    [unroll] for (uint part = 1; part < 6; ++part) {
        state = max(state, head_state(lerp(from, to, float(part) / 6.0)));
    }
    return state;
}

// Geometry fixed to the head, at `at` in the current frame's tangents: the pixel that shows it in the previous frame.
float2 head_older_pixel(float2 at) {
    float4 back = PreviousMappings[ViewIndex].TargetToSourceRotation;
    return head_pixel(rotate_by_quaternion(float4(-back.xyz, back.w), rotate_by_quaternion(GameMotionRect, head_ray(at))));
}

// The glass inside the monocle's rim is darker towards the rim: a shade fixed to the head, over a scene that is not. The
// frame that shows the scene at a pixel has it under another part of the glass than this image does. How much light the
// glass leaves at `at` (a place in the current frame's tangents), against the place a head's turn further in: the two
// frames show one piece of the scene through both. `older`: the frame that shows it at `at` is the previous one.
// 0 where the rim is between the two places, or on the other one.
float head_shade(float2 at, bool older) {
    float2 pixel = at, other = at;
    [branch] if (older) {
        pixel = head_older_pixel(at);
        other = pixel;
    } else {
        other = head_pixel(rotate_by_quaternion(float4(-GameMotionRect.xyz, GameMotionRect.w),
            rotate_by_quaternion(PreviousMappings[ViewIndex].TargetToSourceRotation, head_ray(at))));
    }
    float result = 0.0;
    [branch] if (head_state(at) != 2u && head_state(other) == 0u && head_between(at, other) == 0u) {
        static const float2 taps[5] = {
            float2(0.0, 0.0), float2(2.0, 0.0), float2(-2.0, 0.0), float2(0.0, 2.0), float2(0.0, -2.0)};
        float here = 0.0, there = 0.0;
        [unroll] for (uint tap = 0; tap < 5; ++tap) {
            CameraSample current = sample_current_target(pixel + taps[tap], Slice, ViewIndex);
            CameraSample before = sample_previous_target(pixel + taps[tap], Slice, ViewIndex);
            if (current.valid >= 0.5 && before.valid >= 0.5) {
                here += dot(older ? before.color.rgb : current.color.rgb, 1.0);
                there += dot(older ? current.color.rgb : before.color.rgb, 1.0);
            }
        }
        result = there > 1.0e-3 ? (here + 1.0e-3) / (there + 1.0e-3) : 0.0;
    }
    return result;
}

// The shade at `at` by both ways round (x: the previous frame there, y: the current one): near the rim one of them looks
// through the rim.
float2 head_shades(float2 at) {
    return float2(head_shade(at, true), head_shade(at, false));
}

// What takes the shade `had` to the shade `wanted`; 1 where they are not known the same way round. Known both ways: the
// one held against more light, whose other place is further from the rim.
float head_shade_gain(float2 wanted, float2 had) {
    bool first = wanted.x > 0.0 && had.x > 0.0;
    bool second = wanted.y > 0.0 && had.y > 0.0;
    float2 gain = clamp(wanted / max(had, 1.0e-3), 0.25, 4.0);
    return first && (!second || wanted.x + had.x <= wanted.y + had.y) ? gain.x : (second ? gain.y : 1.0);
}

float4 HeadMeshPS(FullscreenVertex input) : SV_Target {
    float2 pixel = float2(uint2(input.position.xy));
    float3 ray = head_ray(pixel);
    float3 display = rotate_by_quaternion(float4(GameMotionScale, GameMotionJitterDelta), ray);
    float3 before = rotate_by_quaternion(float4(-GameMotionRect.xyz, GameMotionRect.w),
        rotate_by_quaternion(PreviousMappings[ViewIndex].TargetToSourceRotation, ray));
    // Where geometry fixed to the head stands in the current frame's own
    // tangents, seen here: in the generated image, and in the previous frame.
    float2 drawn = head_pixel(display);
    float2 previous = head_pixel(before);
    bool usable = display.z < -1.0e-5 && before.z < -1.0e-5;
    // And between its places: a part thinner than the turn passed over.
    uint passed_current = head_between(drawn, pixel);
    uint passed_older = head_between(drawn, previous);
    uint here = max(max(head_state(pixel), max(head_state(drawn), head_state(previous))), max(passed_current, passed_older));
    // And as far again beyond them, and a cell around: the composition mixes the glass's shade of both frames there.
    [branch] if (here == 0u) {
        float2 span = previous - pixel;
        float cell = float(4u << ((SynthesisFlags >> 6) & 3u));
        here = max(head_between(pixel, pixel - span), head_between(previous, previous + span));
        here = max(here, max(max(head_state(pixel + float2(cell, 0.0)), head_state(pixel - float2(cell, 0.0))),
            max(head_state(pixel + float2(0.0, cell)), head_state(pixel - float2(0.0, cell)))));
    }
    if (!usable || here == 0u) {
        discard;
    }
    float t = synthesis_fraction();
    CameraSample geometry = sample_current_target(drawn, Slice, ViewIndex);
    float cover = geometry.valid >= 0.5 ? head_cover(drawn) : 0.0;
    float4 color = geometry.color;
    [branch] if (cover < 1.0) {
        CameraSample current = sample_current_target(pixel, Slice, ViewIndex);
        CameraSample older = sample_previous_target(pixel, Slice, ViewIndex);
        float free_current = 1.0 - head_cover(pixel);
        float free_older = older.valid >= 0.5 ? 1.0 - head_cover(previous) : 0.0;
        float2 shade = head_shades(drawn);
        current.color.rgb *= head_shade_gain(shade, head_shades(pixel));
        older.color.rgb *= head_shade_gain(shade, head_shades(previous));
        // Free in both: their mix where they agree, the nearer frame alone
        // where they do not (what moves by itself: never doubled).
        float agree = saturate(2.0 - head_error(current.color, older.color) * 16.0);
        float fraction = lerp(t >= 0.5 ? 1.0 : 0.0, t, agree);
        if ((passed_current != 0u) != (passed_older != 0u)) {
            fraction = passed_older != 0u ? 1.0 : 0.0;
        }
        float current_weight = max(fraction, 1.0e-3) * free_current;
        float older_weight = max(1.0 - fraction, 1.0e-3) * free_older;
        float sum = current_weight + older_weight;
        float4 behind = sum > 1.0e-5
            ? (current.color * current_weight + older.color * older_weight) / max(sum, 1.0e-5) : current.color;
        color = lerp(behind, geometry.color, cover);
    }
    return foveated_alpha(input.position.xy, saturate(color), 1.0, cover);
}
#endif
