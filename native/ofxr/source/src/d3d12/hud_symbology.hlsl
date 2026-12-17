// DCS Control (0049): the HUD / helmet symbology's passes (xrfg/hud_symbology.hpp,
// contract xrfg/dcsvr_symbology.h, R89 v1).
//
// A real frame's symbology is, per HMD view, the linear delta E it added to
// the view (an RGBA16F window of an atlas: rgb E, a its coverage when
// alpha_valid) and the class of each texel (R8_UINT: 1 collimated HUD, 2
// helmet, anything else never touched). The layer sees Quad Views' stereo
// eye images, so an eye pixel's delta is composed as Quad Views composes the
// views (layer order pupil_shift, quad_views, OFXR):
//     D(uv) = a_f * E_focus(focus uv) + (1 - a_f) * E_periphery(uv)
// the periphery 1:1 over the eye image (uv the eye image's own, 0..1), the
// focus view inside FocusRect (normalised eye coordinates), a_f Quad Views'
// edge blend (dcsvr_symbology::focus_weight, ProjectionPS.hlsl). Each view's
// E is read bilinearly at the view pixel the eye pixel maps to (as Quad Views
// samples the view), texels outside the window or of another class as 0.
//
// HudRemovePS: P - D into the clean copy of a real frame (P the frame, read
// through an sRGB view: linear), only where D is not 0 (elsewhere the copy
// keeps the frame's own bytes). HudReaddPS / HudReaddAlphaPS: the nearest
// real frame's D back into the synthetic B, collimated symbology (class 1)
// carried by the head rotation between that frame and the synthetic's camera
// at infinity (TargetToSource, the composition's own mapping), helmet
// symbology (class 2) where it was. Without coverage the delta is added:
// B + D, as two draws (the positive part added, the negative part taken off:
// a UNORM target clamps a negative source), blended in linear by the sRGB
// target. With coverage (alpha_valid): S = D + a * pre (pre the frame's clean
// copy at the symbol's source pixel), out = B * (1 - a) + S, one draw with
// dual-source blending (ONE, INV_SRC1_ALPHA). Never a cross-fade of two frames.
//
// Root signature: t0-t2 (a table), these 48 constants at b0 (DCS Control (0230): 44 before).
//
// DCS Control (0055): the removal in place. HudRemovePS reads P at the pixel
// minus SourceOffset in slice SourceSlice of Image: a window-sized backup of
// the frame's original pixels, while the frame itself is the render target
// (the image's own pixel and slice for 0049's full-size clean copy).

Texture2DArray<float4> Image : register(t0);
Texture2D<float4> Emission : register(t1);
Texture2D<uint> Classes : register(t2);

cbuffer HudParameters : register(b0) {
    // The eye image's rectangle in its texture: x, y, width, height (pixels).
    float4 EyeRect;
    // Each view: atlas x, y, window x, y; window width, height, output
    // width, height (dcsvr_symbology::EmissionView).
    uint4 PeripheryAtlas;
    uint4 PeripheryWindow;
    uint4 FocusAtlas;
    uint4 FocusWindow;
    // u0, v0, u1, v1 of the focus view in the eye image.
    float4 FocusRect;
    // The re-add's rotation: target to source (x y z w), the target's and
    // the source frame's tangents (left, right, up, down).
    float4 TargetToSource;
    float4 TargetTangents;
    float4 SourceTangents;
    float FocusSmoothing;
    float FocusShape;
    // Bit 0 the periphery present, 1 the focus present, 2 rotate class 1,
    // 3 the negative part (HudReaddPS), 4 coverage valid.
    uint Flags;
    uint Slice;
    // DCS Control (0055): where Image holds the image's pixel (0, 0), and its
    // slice (HudRemovePS only).
    int2 SourceOffset;
    uint SourceSlice;
    uint SourcePadding;
    // DCS Control (0230): the helmet symbology's rotation (Flags bit 6): a
    // target ray into the eye's camera at the synthetic's display time, where
    // the runtime's reprojection shows it; the helmet symbology, head-locked,
    // is read there through the source frame's tangents.
    float4 HelmetToSource;
};

struct HudVertex {
    float4 position : SV_Position;
};

HudVertex HudFullscreenVS(uint id : SV_VertexID) {
    HudVertex output;
    const float2 corner = float2((id << 1) & 2, id & 2);
    output.position = float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return output;
}

float hud_smooth_step(float a, float b, float x) {
    const float t = saturate((x - a) / (b - a));
    return t * t * (3.0 - 2.0 * t);
}

float hud_pow_pos(float b, float e) {
    return b <= 0.0 ? 0.0 : pow(b, e);
}

// dcsvr_symbology::focus_weight at focus uv `f`.
float focus_weight(float2 f) {
    const float nx = 2.0 * f.x - 1.0;
    const float ny = 1.0 - 2.0 * f.y;
    const float ax = abs(nx);
    const float ay = abs(ny);
    const float s = FocusSmoothing;
    const float k = FocusShape;
    float weight = 0.0;
    if (ax < 1.0 && ay < 1.0) {
        if (k >= 1.0) {
            const float rr = hud_pow_pos(hud_pow_pos(ax, k) + hud_pow_pos(ay, k), 1.0 / k);
            const float w = clamp(2.0 * s, 0.01, 0.95);
            weight = rr < 1.0 ? 1.0 - hud_smooth_step(1.0 - w, 1.0, rr) : 0.0;
        } else if (s > 0.0) {
            const float tx = hud_smooth_step(0.0, s, f.x) - hud_smooth_step(1.0 - s, 1.0, f.x);
            const float ty = hud_smooth_step(0.0, s, f.y) - hud_smooth_step(1.0 - s, 1.0, f.y);
            weight = max(tx * ty, 0.5);
        } else {
            weight = 1.0;
        }
    }
    return weight;
}

// One view's E at its uv (0..1 over the view's output image), bilinear over
// its window, only texels of a class in `class_bits` (bit c: class c).
float4 view_emission(uint4 atlas, uint4 window, float2 uv, uint class_bits) {
    const float2 position = uv * float2(window.zw) - 0.5;
    const float2 base = floor(position);
    const float2 fraction = position - base;
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    [unroll] for (uint j = 0; j < 2; ++j) {
        [unroll] for (uint i = 0; i < 2; ++i) {
            const int2 local = int2(base) + int2(i, j) - int2(atlas.zw);
            if (all(local >= 0) && all(local < int2(window.xy))) {
                const int3 texel = int3(uint2(local) + atlas.xy, 0);
                const uint value = Classes.Load(texel);
                if (value < 32u && ((class_bits >> value) & 1u) != 0u) {
                    const float weight = (i != 0u ? fraction.x : 1.0 - fraction.x) *
                        (j != 0u ? fraction.y : 1.0 - fraction.y);
                    sum += weight * Emission.Load(texel);
                }
            }
        }
    }
    return sum;
}

// The eye's composed delta at eye uv `uv` (rgb D, a the coverage).
float4 eye_emission(float2 uv, uint class_bits) {
    float4 periphery = float4(0.0, 0.0, 0.0, 0.0);
    if ((Flags & 1u) != 0u) {
        periphery = view_emission(PeripheryAtlas, PeripheryWindow, uv, class_bits);
    }
    const float2 focus_uv = (uv - FocusRect.xy) / (FocusRect.zw - FocusRect.xy);
    const float weight = focus_weight(focus_uv);
    float4 focus = float4(0.0, 0.0, 0.0, 0.0);
    if ((Flags & 2u) != 0u && weight > 0.0) {
        focus = view_emission(FocusAtlas, FocusWindow, focus_uv, class_bits);
    }
    return weight * focus + (1.0 - weight) * periphery;
}

float2 eye_uv(float4 position) {
    return (position.xy - EyeRect.xy) / EyeRect.zw;
}

float3 rotate_by_quaternion(float4 quaternion, float3 input_vector) {
    return input_vector + 2.0 * cross(
        quaternion.xyz,
        cross(quaternion.xyz, input_vector) + quaternion.w * input_vector);
}

// The source frame's eye uv that shows the target uv's direction (the head
// rotation at infinity); false behind the source camera.
// DCS Control (0230): by any rotation (the collimated part's TargetToSource,
// the helmet part's HelmetToSource).
bool rotated_uv_by(float4 rotation, float2 uv, out float2 source) {
    const float2 tangent = float2(
        lerp(TargetTangents.x, TargetTangents.y, uv.x),
        lerp(TargetTangents.z, TargetTangents.w, uv.y));
    const float3 ray = rotate_by_quaternion(rotation, float3(tangent, -1.0));
    const bool ahead = ray.z < -1.0e-5;
    const float2 s = ray.xy / (ahead ? -ray.z : 1.0);
    source = ahead
        ? float2((s.x - SourceTangents.x) / (SourceTangents.y - SourceTangents.x),
              (SourceTangents.z - s.y) / (SourceTangents.z - SourceTangents.w))
        : float2(-1.0, -1.0);
    return ahead;
}

bool rotated_uv(float2 uv, out float2 source) {
    return rotated_uv_by(TargetToSource, uv, source);
}

float4 HudRemovePS(HudVertex input) : SV_Target {
    const float4 delta = eye_emission(eye_uv(input.position), 6u);
    if (all(delta.rgb == 0.0)) {
        discard;
    }
    // DCS Control (0055): from the backup of the window (or the frame itself).
    const float4 frame = Image.Load(int4(int2(input.position.xy) - SourceOffset, int(SourceSlice), 0));
    return float4(saturate(frame.rgb - delta.rgb), frame.a);
}

// Foveated layers, round 4 (Flags bit 5; never set otherwise): the source
// frame's uv whose tangent is the target uv's own, with no rotation. The
// helmet symbology is head-locked: the same tangent in both frames, which is
// the same pixel only while the image's field of view stays where it was. A
// focus layer's field of view moves with the gaze.
float2 same_tangent_uv(float2 uv) {
    const float2 tangent = float2(
        lerp(TargetTangents.x, TargetTangents.y, uv.x),
        lerp(TargetTangents.z, TargetTangents.w, uv.y));
    return float2((tangent.x - SourceTangents.x) / (SourceTangents.y - SourceTangents.x),
        (SourceTangents.z - tangent.y) / (SourceTangents.z - SourceTangents.w));
}

// The collimated part (class 1, at `collimated_uv`) and the helmet part
// (class 2, at `helmet_uv`: the pixel itself, unless Flags bit 5, or bit 6:
// DCS Control (0230), through HelmetToSource; behind the camera, none).
void readd_parts(float2 uv, out float4 collimated, out float2 collimated_uv, out float4 helmet,
    out float2 helmet_uv) {
    collimated = float4(0.0, 0.0, 0.0, 0.0);
    collimated_uv = uv;
    // (HLSL's || evaluates both sides: the rotation only when asked for.)
    bool visible = true;
    [branch] if ((Flags & 4u) != 0u) {
        visible = rotated_uv(uv, collimated_uv);
    }
    if (visible) {
        collimated = eye_emission(collimated_uv, 2u);
    }
    helmet_uv = uv;
    bool helmet_visible = true;
    [branch] if ((Flags & 64u) != 0u) {
        helmet_visible = rotated_uv_by(HelmetToSource, uv, helmet_uv);
    } else if ((Flags & 32u) != 0u) {
        helmet_uv = same_tangent_uv(uv);
    }
    helmet = float4(0.0, 0.0, 0.0, 0.0);
    if (helmet_visible && (Flags & 128u) == 0u) { // 0242: omit class 2 in both additive and coverage paths
        helmet = eye_emission(helmet_uv, 4u);
    }
}

float4 HudReaddPS(HudVertex input) : SV_Target {
    const float2 uv = eye_uv(input.position);
    float4 collimated;
    float2 collimated_uv;
    float4 helmet;
    float2 helmet_uv;
    readd_parts(uv, collimated, collimated_uv, helmet, helmet_uv);
    const float3 delta = collimated.rgb + helmet.rgb;
    const float3 part = (Flags & 8u) != 0u ? max(-delta, 0.0) : max(delta, 0.0);
    if (all(part == 0.0)) {
        discard;
    }
    return float4(part, 0.0);
}

// The clean copy of the frame the symbology came from at its eye uv.
float3 clean_at(float2 uv) {
    const int2 pixel = int2(floor(EyeRect.xy + saturate(uv) * EyeRect.zw));
    const int2 last = int2(EyeRect.xy + EyeRect.zw) - 1;
    return Image.Load(int4(clamp(pixel, int2(EyeRect.xy), last), int(Slice), 0)).rgb;
}

struct HudAlphaOutput {
    float4 colour : SV_Target0;
    float4 coverage : SV_Target1;
};

HudAlphaOutput HudReaddAlphaPS(HudVertex input) {
    const float2 uv = eye_uv(input.position);
    float4 collimated;
    float2 collimated_uv;
    float4 helmet;
    float2 helmet_uv;
    readd_parts(uv, collimated, collimated_uv, helmet, helmet_uv);
    const float collimated_alpha = saturate(collimated.a);
    const float helmet_alpha = saturate(helmet.a);
    const float coverage = saturate(collimated_alpha + helmet_alpha);
    if (coverage <= 0.0 && all(collimated.rgb + helmet.rgb == 0.0)) {
        discard;
    }
    float3 symbol = max(collimated.rgb + collimated_alpha * clean_at(collimated_uv), 0.0);
    symbol += max(helmet.rgb + helmet_alpha * clean_at(helmet_uv), 0.0);
    HudAlphaOutput output;
    output.colour = float4(symbol, 0.0);
    output.coverage = float4(0.0, 0.0, 0.0, coverage);
    return output;
}
