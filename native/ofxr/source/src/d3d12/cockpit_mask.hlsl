// DCS Control (0031): the cockpit mask, resampled into the synthetic's own
// view (D3D12FrameSynthesizer, before the composition of a pair).
//
// Input: the two real frames' masks (xrfg::D3D12CockpitMaskFrame, R8, one
// rectangle per eye whose edges are the tangents fovTan of DCS's projection;
// non-zero = cockpit). Output: one texel per Cell x Cell pixels of the target
// view's rectangle: 1 where either frame's mask covers that direction (the
// union) within one mask texel each way; 0.5 where the current frame's mask
// is within three mask texels (the band where the composition checks the
// flow against the mask); 0 elsewhere, where the composition does nothing
// more than read this texel. The current frame is the target camera itself;
// the previous frame is reached through the rotation the composition uses for
// it (target to source).
//
// Cost: the max over a 2 x 2 block is one bilinear sample at the corner the
// four texels share (each weighs 1/4, so it is non-zero exactly when one of
// them is): 4 samples cover the 3 x 3 block around a texel, 16 the 7 x 7.
//
// Same root signature as frame_synthesis.hlsl: t0/t1 and u0 of the slot's
// cockpit-mask descriptor block, and these constants in the 62 at b0.
//
// DCS Control (0034): the output is two channels (R8G8). x is the mask as
// above, except that a cockpit texel is 0.875 instead of 1 for an eye whose
// head translation leaves the cockpit moving on screen (Flags bit 2, judged
// on the CPU: xrfg::cockpit_parallax_pixels): the composition's same-pixel
// rule takes 1 only, everything else takes >= 0.75 as before. y is how much
// the flow's confidence is lowered for the moving focus edge, 0 to 1 (Flags
// bit 3, both frames' focus insets given and moved apart: within FocusBand
// pixels of either frame's inset outline, 1 at the outline itself), and 0
// everywhere without it.

//
// DCS Control (0035): compiled again with XRFG_COCKPIT_DEPTH=1 for a pair
// whose two frames carry the cockpit depth (xrfg::D3D12CockpitMaskFrame's
// depth_texture, R16G16_FLOAT on the mask's grid: x the nearest cockpit depth
// of the texel in metres, 0 none). The output is then four channels
// (R16G16B16A16_FLOAT): x and y as above (y stored as the R8 target would hold
// it), z and w per frame (current, previous; Flags bits 4 and 5, set together
// per eye) the inverse depth, along the TARGET view's axis, of the cockpit
// point that frame shows at this cell's direction at the synthetic's instant:
// the 6DoF reprojection's fixed point, solved here once per cell (see
// solve_cell) so the composition needs no iteration. The cockpit is rigid and
// still in tracking space; the synthetic at instant t is drawn in the current
// frame's orientation from lerp(A, B, t) of the two frames' cockpit cameras,
// so the current camera sits at (1 - t) * delta from it and the previous one
// at -t * delta (DepthDelta: xyz delta = B - A in the current camera's frame,
// w t). A cockpit point at depth z behind tangent s of a frame (in the target
// orientation: the previous frame through the rotation its mask uses; a
// depth d along its own axis is d / -ray.z along the target's) lies at
// z * (s, -1) + D from the target camera, D the frame's offset, and shows at
// tangent (z * s + D.xy) / (z - D.z): the frame's tangent for target tangent
// p is s = p - (D.xy + p * D.z) / z, z its depth at s itself. Positive: on a
// cockpit surface (the four source texels the cockpit at about one depth);
// negative: at its edge (the nearest of them); 0: no cockpit, or no fixed
// point. The source tangents are the mask's own (fovTan, DCS's jittered
// projection): a depth texel is found where the jittered render drew it, so
// DLSS's jitter needs no correction of its own. Counted per cell (u2,
// cumulative): masked cells with both frames' solution on a cockpit surface
// (word 0), masked cells without (word 1). Without the define the shader is
// 0034's.

#ifndef XRFG_COCKPIT_DEPTH
#define XRFG_COCKPIT_DEPTH 0
#endif

SamplerState LinearClamp : register(s0);
Texture2D<float> PreviousMask : register(t0);
Texture2D<float> CurrentMask : register(t1);
#if XRFG_COCKPIT_DEPTH
Texture2D<float2> PreviousDepth : register(t2);
Texture2D<float2> CurrentDepth : register(t3);
RWTexture2DArray<float4> TargetMask : register(u0);
RWByteAddressBuffer DepthCounters : register(u2);
#else
RWTexture2DArray<float2> TargetMask : register(u0);
#endif

cbuffer CockpitMaskParameters : register(b0) {
    uint OutputWidth;
    uint OutputHeight;
    uint Cell;
    // DCS Control (0034): the focus band's half width in target pixels
    // (asfloat), with Flags bit 3.
    uint FocusBandBits;
    uint Slice;
    // Bit 0: the previous frame's mask is bound; bit 1: the current one's.
    // DCS Control (0034): bit 2, the cockpit's same-pixel rule is off for
    // this eye (head translation); bit 3, the focus band (CurrentFocus and
    // PreviousFocus).
    // DCS Control (0035): bits 4 and 5, both frames' cockpit depth (t2 the
    // previous frame's, t3 the current one's; XRFG_COCKPIT_DEPTH only).
    // DCS Control (0282): bit 6, head-fixed geometry looked for: HeadLimitBits
    // (asfloat) the depth in metres under which cockpit geometry counts.
    uint Flags;
    uint HeadLimitBits;
    uint Padding1;
    float4 TargetRect;
    // left, right, up, down tangents of the target view.
    float4 TargetTangents;
    float4 TargetToPrevious;
    // x, y, w, h of each frame's rectangle for this eye, and its fovTan.
    float4 CurrentRect;
    float4 CurrentFov;
    float4 PreviousRect;
    float4 PreviousFov;
    // DCS Control (0034): each frame's focus inset of this eye, its own
    // left, right, up, down tangents.
    float4 CurrentFocus;
    float4 PreviousFocus;
    // DCS Control (0035): xyz the cockpit camera's move from the previous
    // frame to the current one in the current camera's frame (metres), w the
    // synthetic's instant (XRFG_COCKPIT_DEPTH only).
    float4 DepthDelta;
    // DCS Control (0282): a direction of the target view to the one that geometry fixed to the head had in the previous
    // frame's: the same one, unless "Fast head-turn compensation" turned the two frames' views by different angles.
    float4 HeadToPrevious;
};

float3 rotate_by_quaternion(float4 quaternion, float3 input_vector) {
    return input_vector + 2.0 * cross(
        quaternion.xyz,
        cross(quaternion.xyz, input_vector) + quaternion.w * input_vector);
}

// dcsvr_cockpit_mask::tan_to_texel's texel for `tangent`, and from it the
// mask within one texel (x) and within three (y), the 2 x 2 blocks read at
// their shared corners (clamped into the rect, so the other view's rect next
// to it in the atlas is never read). Near only for `near`.
float2 mask_around(Texture2D<float> mask, float4 rect, float4 fov, float2 tangent, bool near) {
    float left = fov.x, right = fov.y, up = fov.z, down = fov.w;
    float2 result = float2(0.0, 0.0);
    bool usable = right > left && up > down && rect.z >= 2.0 && rect.w >= 2.0;
    float2 fraction = usable
        ? float2((tangent.x - left) / (right - left), (up - tangent.y) / (up - down))
        : float2(-1.0, -1.0);
    float2 texel = floor(fraction * rect.zw);
    // Outside the rect by more than the band: nothing.
    if (usable && all(texel >= -3.0) && all(texel < rect.zw + 3.0)) {
        float width, height;
        mask.GetDimensions(width, height);
        float2 inverse_size = 1.0 / float2(width, height);
        float2 low = rect.xy + 1.0, high = rect.xy + rect.zw - 1.0;
        // Corner edges, relative to the texel's own left/top edge.
        static const float inner[2] = {0.0, 1.0};
        static const float outer[4] = {-2.0, 0.0, 1.0, 3.0};
        [unroll] for (uint j = 0; j < 2; ++j) {
            [unroll] for (uint i = 0; i < 2; ++i) {
                float2 corner = clamp(rect.xy + texel + float2(inner[i], inner[j]), low, high);
                result.x = max(result.x, mask.SampleLevel(LinearClamp, corner * inverse_size, 0.0));
            }
        }
        result.y = result.x;
        [branch] if (near && result.x <= 0.0) {
            [unroll] for (uint y = 0; y < 4; ++y) {
                [unroll] for (uint x = 0; x < 4; ++x) {
                    if ((x == 1 || x == 2) && (y == 1 || y == 2)) {
                        continue;
                    }
                    float2 corner = clamp(rect.xy + texel + float2(outer[x], outer[y]), low, high);
                    result.y = max(result.y, mask.SampleLevel(LinearClamp, corner * inverse_size, 0.0));
                }
            }
        }
    }
    return result;
}

// DCS Control (0034): the distance in target pixels from `tangent` to the
// outline of the inset `focus` (left, right, up, down tangents) of the frame
// whose tangents those are, `pixels_per_tangent` apart per axis.
float focus_outline_distance(float2 tangent, float4 focus, float2 pixels_per_tangent) {
    float2 centre = float2(focus.x + focus.y, focus.z + focus.w) * 0.5;
    float2 half_size = abs(float2(focus.y - focus.x, focus.z - focus.w)) * 0.5;
    float2 q = (abs(tangent - centre) - half_size) * pixels_per_tangent;
    // Outside: to the rectangle; inside: to its nearest side.
    return length(max(q, 0.0)) + abs(min(max(q.x, q.y), 0.0));
}

// DCS Control (0034): 1 on either frame's focus outline, down to 0 at
// FocusBandBits pixels from both (a smooth fall-off: no step the eye could
// see in the confidence it lowers).
float focus_band(float2 tangent) {
    float width = asfloat(FocusBandBits);
    float2 pixels_per_tangent = TargetRect.zw /
        max(abs(float2(TargetTangents.y - TargetTangents.x, TargetTangents.z - TargetTangents.w)),
            float2(1.0e-6, 1.0e-6));
    float distance = focus_outline_distance(tangent, CurrentFocus, pixels_per_tangent);
    float3 ray = rotate_by_quaternion(TargetToPrevious, float3(tangent, -1.0));
    if (ray.z < -1.0e-5) {
        distance = min(distance,
            focus_outline_distance(ray.xy / -ray.z, PreviousFocus, pixels_per_tangent));
    }
    return width > 0.0 ? 1.0 - smoothstep(0.0, width, distance) : 0.0;
}

#if XRFG_COCKPIT_DEPTH
// DCS Control (0035): the four depths `z` (Gather order: x (-, +), y (+, +), z (+, -), w (-, -))
// at `weight` within them: bilinear where all four are the cockpit at about
// one depth (positive), else the nearest one that is (negative), else 0.
float blend_depth(float4 z, float2 weight) {
    float4 candidates = float4(
        z.x > 0.0 ? z.x : 1.0e9, z.y > 0.0 ? z.y : 1.0e9, z.z > 0.0 ? z.z : 1.0e9, z.w > 0.0 ? z.w : 1.0e9);
    float nearest = min(min(candidates.x, candidates.y), min(candidates.z, candidates.w));
    float farthest = max(max(z.x, z.y), max(z.z, z.w));
    float4 weights = float4((1.0 - weight.x) * weight.y, weight.x * weight.y,
        weight.x * (1.0 - weight.y), (1.0 - weight.x) * (1.0 - weight.y));
    float result = nearest < 1.0e8 ? -nearest : 0.0;
    if (all(z > 0.0) && farthest <= nearest * 1.1) {
        result = dot(z, weights);
    }
    return result;
}

// DCS Control (0035): the cockpit depth of a frame at `tangent` (see above).
float depth_around(Texture2D<float2> depth, float4 rect, float4 fov, float2 tangent) {
    float left = fov.x, right = fov.y, up = fov.z, down = fov.w;
    float result = 0.0;
    bool usable = right > left && up > down && rect.z >= 2.0 && rect.w >= 2.0;
    float2 fraction = usable
        ? float2((tangent.x - left) / (right - left), (up - tangent.y) / (up - down))
        : float2(-1.0, -1.0);
    // Texel centres at whole numbers, from the rect's corner.
    float2 position = fraction * rect.zw - 0.5;
    if (usable && all(position >= -1.0) && all(position <= rect.zw)) {
        float2 base = floor(position);
        float width, height;
        depth.GetDimensions(width, height);
        // The corner the four texels share, kept inside the rect (never the
        // next view's rect in the atlas).
        float2 corner = clamp(rect.xy + base + 1.0, rect.xy + 1.0, rect.xy + rect.zw - 1.0);
        result = blend_depth(depth.GatherRed(LinearClamp, corner / float2(width, height)), position - base);
    }
    return result;
}

// The fixed point of one frame (`previous_frame`: through the rotation, its
// depth along the target's axis) for target tangent `tangent`, its camera at
// `offset` from the target's: the signed inverse depth (see above), 0 none.
float solve_cell(float2 tangent, float3 offset, bool previous_frame) {
    float2 source = tangent;
    float depth = 0.0;
    float moved = 1.0e9;
    bool settled = true;
    // Half a target pixel, in tangent.
    float tolerance = 0.5 * abs(TargetTangents.y - TargetTangents.x) / max(TargetRect.z, 1.0);
    [unroll] for (uint step = 0; step < 4; ++step) {
        float z = 0.0;
        if (previous_frame) {
            float3 ray = rotate_by_quaternion(TargetToPrevious, float3(source, -1.0));
            z = ray.z < -1.0e-5
                ? depth_around(PreviousDepth, PreviousRect, PreviousFov, ray.xy / -ray.z) / -ray.z
                : 0.0;
        } else {
            z = depth_around(CurrentDepth, CurrentRect, CurrentFov, source);
        }
        settled = settled && z != 0.0;
        depth = z;
        float magnitude = max(abs(z), 1.0e-3);
        float2 next = tangent - (offset.xy + tangent * offset.z) / magnitude;
        moved = length(next - source);
        source = settled ? next : source;
    }
    return settled && moved <= tolerance ? 1.0 / depth : 0.0;
}

// DCS Control (0282): geometry that moves with the head (the AH-64D's monocle,
// a helmet's visor frame). DCS draws it in the cockpit pass, so the mask calls
// it cockpit and the compositions take it for still in tracking space; it is
// not: it stays at the same tangent of the eye in every frame (HeadToPrevious). It is known by
// its depth: DCS's helmet models end about 8 cm in front of the eye, where no
// part of a cockpit is. A cell with such depth in BOTH frames at the same raw
// tangent (not the same place in the cockpit) is written z = w = -1024
// (never a solution of solve_cell: 1 mm), or -2048 where every texel of the
// 4 x 4 around it is such geometry (its inside: the depth texel holds the
// nearest depth of its block, so a border texel is only partly covered). Both
// are negative, so the 6DoF reprojection leaves the cells alone; only the
// head-mesh pass (frame_synthesis.hlsl, HeadMeshPS) reads them. Without such
// depth every texel is what it was.
bool head_depth(float depth) {
    return depth > 0.0 && depth < asfloat(HeadLimitBits);
}

// The four texels around `tangent`, `shift` texels on; 0 outside the view.
float4 head_gather(Texture2D<float2> depth, float4 rect, float4 fov, float2 tangent, float2 shift) {
    float2 span = float2(fov.y - fov.x, fov.z - fov.w);
    float4 result = float4(0.0, 0.0, 0.0, 0.0);
    if (span.x > 0.0 && span.y > 0.0 && rect.z >= 2.0 && rect.w >= 2.0) {
        float2 position = float2(tangent.x - fov.x, fov.z - tangent.y) / span * rect.zw - 0.5;
        if (all(position >= -1.0) && all(position <= rect.zw)) {
            float width, height;
            depth.GetDimensions(width, height);
            float2 corner = clamp(rect.xy + floor(position) + 1.0 + shift, rect.xy + 1.0, rect.xy + rect.zw - 1.0);
            result = depth.GatherRed(LinearClamp, corner / float2(width, height));
        }
    }
    return result;
}

bool4 head_texels(float4 depth) {
    return bool4(head_depth(depth.x), head_depth(depth.y), head_depth(depth.z), head_depth(depth.w));
}

// 0 none, 1 head-fixed geometry in this cell, 2 its inside.
uint head_cell(float2 tangent) {
    uint state = 0u;
    float3 before = rotate_by_quaternion(HeadToPrevious, float3(tangent, -1.0));
    if (any(head_texels(head_gather(CurrentDepth, CurrentRect, CurrentFov, tangent, float2(0.0, 0.0)))) &&
        any(head_texels(head_gather(PreviousDepth, PreviousRect, PreviousFov, before.xy / max(-before.z, 1.0e-5), float2(0.0, 0.0))))) {
        bool inside = true;
        [unroll] for (uint corner = 0; corner < 4; ++corner) {
            float2 shift = float2((corner & 1u) != 0u ? 1.0 : -1.0, (corner & 2u) != 0u ? 1.0 : -1.0);
            inside = inside && all(head_texels(head_gather(CurrentDepth, CurrentRect, CurrentFov, tangent, shift)));
        }
        state = inside ? 2u : 1u;
    }
    return state;
}

groupshared uint g_depth_cells;
groupshared uint g_head_cells;  // DCS Control (0282): head-fixed cells
groupshared uint g_head_beyond; // and cells between the limit and twice it
groupshared uint g_fallback_cells;
#endif

// The resampled mask of the cell `cell` of this view: x the mask, y the focus
// band; `tangent` its direction.
float2 resample_cell(uint2 cell, out float2 tangent) {
    // The centre of the cell, in the target's pixel coordinates (a pixel's
    // own coordinate is its centre, as in frame_synthesis.hlsl).
    float2 pixel = TargetRect.xy + (float2(cell) + 0.5) * float(Cell) - 0.5;
    float2 uv = (pixel - TargetRect.xy + 0.5) / max(TargetRect.zw, float2(1.0, 1.0));
    tangent = float2(
        lerp(TargetTangents.x, TargetTangents.y, uv.x),
        lerp(TargetTangents.z, TargetTangents.w, uv.y));
    float2 value = float2(0.0, 0.0);
    if ((Flags & 2u) != 0u) {
        value = mask_around(CurrentMask, CurrentRect, CurrentFov, tangent, true);
    }
    if ((Flags & 1u) != 0u && value.x <= 0.0) {
        float3 ray = rotate_by_quaternion(TargetToPrevious, float3(tangent, -1.0));
        if (ray.z < -1.0e-5) {
            value.x = mask_around(PreviousMask, PreviousRect, PreviousFov, ray.xy / -ray.z, false).x;
        }
    }
    // DCS Control (0034): a cockpit texel the same-pixel rule may not take.
    float cockpit = (Flags & 4u) != 0u ? 0.875 : 1.0;
    float band = 0.0;
    [branch] if ((Flags & 8u) != 0u) {
        band = focus_band(tangent);
    }
    return float2(value.x > 0.0 ? cockpit : (value.y > 0.0 ? 0.5 : 0.0), band);
}

#if XRFG_COCKPIT_DEPTH
[numthreads(8, 8, 1)]
void CockpitMaskResampleCS(uint3 thread_id : SV_DispatchThreadID, uint group_index : SV_GroupIndex) {
    if (group_index == 0u) {
        g_depth_cells = 0u;
        g_fallback_cells = 0u;
        g_head_cells = 0u;
        g_head_beyond = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (thread_id.x < OutputWidth && thread_id.y < OutputHeight) {
        float2 tangent;
        float2 mask = resample_cell(thread_id.xy, tangent);
        float current_depth = 0.0;
        float previous_depth = 0.0;
        bool depth = (Flags & 48u) == 48u;
        // Only where the composition reads it: the masked cells and the
        // cells next to them (whose texels its bilinear reads reach).
        [branch] if (depth && mask.x > 0.0) {
            float t = DepthDelta.w;
            current_depth = solve_cell(tangent, (1.0 - t) * DepthDelta.xyz, false);
            previous_depth = solve_cell(tangent, -t * DepthDelta.xyz, true);
            [branch] if ((Flags & 64u) != 0u) { // DCS Control (0282)
                uint head = head_cell(tangent);
                if (head != 0u) {
                    current_depth = head == 2u ? -2048.0 : -1024.0;
                    previous_depth = current_depth;
                    InterlockedAdd(g_head_cells, 1u);
                } else {
                    float seen = abs(depth_around(CurrentDepth, CurrentRect, CurrentFov, tangent));
                    float limit = asfloat(HeadLimitBits);
                    if (seen >= limit && seen < 2.0 * limit) {
                        InterlockedAdd(g_head_beyond, 1u);
                    }
                }
            }
        }
        // The band as the R8 target holds it: the same composition as 0034.
        TargetMask[uint3(thread_id.xy, Slice)] = float4(
            mask.x, round(saturate(mask.y) * 255.0) / 255.0, current_depth, previous_depth);
        if (depth && mask.x >= 0.75) {
            if (current_depth > 0.0 && previous_depth > 0.0) {
                InterlockedAdd(g_depth_cells, 1u);
            } else {
                InterlockedAdd(g_fallback_cells, 1u);
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (group_index == 0u) {
        if (g_depth_cells != 0u) {
            DepthCounters.InterlockedAdd(0u, g_depth_cells);
        }
        if (g_fallback_cells != 0u) {
            DepthCounters.InterlockedAdd(4u, g_fallback_cells);
        }
        if (g_head_cells != 0u) { // DCS Control (0282)
            DepthCounters.InterlockedAdd(8u, g_head_cells);
        }
        if (g_head_beyond != 0u) {
            DepthCounters.InterlockedAdd(12u, g_head_beyond);
        }
    }
}
#else
[numthreads(8, 8, 1)]
void CockpitMaskResampleCS(uint3 thread_id : SV_DispatchThreadID) {
    if (thread_id.x >= OutputWidth || thread_id.y >= OutputHeight) {
        return;
    }
    float2 tangent;
    TargetMask[uint3(thread_id.xy, Slice)] = resample_cell(thread_id.xy, tangent);
}
#endif
