#include "frame_synthesis.hlsl"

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
