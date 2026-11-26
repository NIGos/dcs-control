// DCS Control (0036): DCS's own motion vectors (R70 Stage 2, contract
// xrfg/dcsvr_motion.h revision 2), resampled into the synthetic's own view
// (D3D12FrameSynthesizer, before the composition of a pair whose current frame
// carries them and points at the pair's previous capture).
//
// Input: the current frame's MV rect (R16G16_FLOAT, render texels of DCS's
// view: +x right, +y down, B to A: the previous position is the current one
// plus the MV, ownship and head motion included) and, where shared, its class
// rect on the same grid (R8_UINT: bits 0-2 DCS's stencil composition, bit 7
// no finite distance below 65504 m), the rect's edges the tangents of DCS's
// jittered projection (SourceFov). A raw MV plus Offset is the true motion
// (dcsvr_motion::true_motion: 0 for DCS's jitter-free MVs).
//
// DcsMotionResampleCS, one thread per Cell x Cell pixels of the target view
// (the current frame's camera): the cell's centre is taken to its direction,
// that to its texel of the MV rect by tangent (as the mask), the MV read
// there, and the previous frame's position it gives (in the previous camera,
// by the same tangents: the two frames' unjittered fields of view are the
// same, and jittered tangents with a jitter-free MV leave the jitter out on
// both sides) taken back into the target view through the rotation the
// composition maps the previous frame with. That is the composition's own
// residual motion: the previous frame's position in target pixels less the
// cell's centre (what the NVIDIA flow measures after the pose pre-warp: the
// head rotation counted once). Three slices per view (Slice * 3): the
// current frame's own field (+0), and for each output's instant t (+1, +2)
// the field solved to its fixed point c = p - (1 - t) * motion(c) here, once
// per cell, so the composition reads its vector with no iteration (as 0035's
// depth). Each: xy the residual, z the class byte, w flags: 1 an MV, 2 one
// surface across the cell's neighbourhood (the composition may interpolate),
// 4 the fixed point's vector is the cell's own within a pixel (the field
// moves uniformly here). It also clears the cell in both outputs' slices of
// the scatter target.
//
// DcsMotionScatterCS, after it: every edge cell of a surface (not sky) is
// written at the place its content has at each output's instant into the
// scatter target (InterlockedMax of a key: 2 for DCS's models, 1 for other
// surfaces, above 22 bits of the cell's index), on the four cells there. The
// composition reads it as a second candidate: what crosses a pixel at the
// synthetic's instant though the MV at that very pixel belongs to what is
// behind (a thin wire over the sky, an object's leading edge), which no
// gather from the pixel can find.
//
// Its own descriptor block of the synthesizer's root signature: t0 the MV
// rect, t1 the class rect, t2 the resampled motion (for the scatter), u0 the
// resampled motion, u1 the scatter target; these constants in the 62 at b0.
//
// DCS Control (0128): [ofxr] dcs_motion_focus (contract revision 4). With
// FocusFlags bit 0 the grid is the fine one (Cell 4 px) and every cell is
// either of two kinds:
//  - inside the focus inset (the cell's centre by tangent inside the focus
//    view's MV rect, FocusFov): the focus view's own MVs and class (and its
//    per-pixel linear depth, t3, where bound), resampled at this cell with an
//    edge-aware filter: of the texels around the sample point only those of
//    the nearest texel's surface (its class, its depth within a few per cent,
//    its motion within a pixel of the output) are interpolated; the one-surface
//    test uses the same rules. The cells within one cell of the inset's edge
//    blend toward the periphery's field where the two agree (no step at the
//    border);
//  - outside it: the periphery cell of PeripheryCell pixels this cell lies in,
//    computed exactly as without the key (the same texels, the same tests at
//    the coarse cell's centre), so the periphery's lattice is today's.
// Without bit 0 (key off, no focus MVs in the pair, an older producer) none of
// this runs: the resample below is the one before 0128, line for line.
//
// DCS Control (0130): [ofxr] dcs_motion_cover (Flags bit 2). A distant
// aircraft is smaller than DCS's MV texel: its class lands on a texel centre
// for only part of what is drawn of it (15-46 % at 450-1800 m live), and the
// rest of it reads as the sky with the sky's vector. With the key:
//  - cover (lever 1): a cell whose nearest texel is the sky takes the vector
//    and class of a model texel (DCS's model class) among the eight around it,
//    the one nearest the sample point; in the focus view with its depth plane
//    a farther surface also gives way, to the nearest model texel by depth.
//    The cell is then an edge cell (never interpolated), so the scatter
//    carries it too;
//  - DcsMotionNearCS, after the scatter: a sky cell with a model cell within
//    about 16 output pixels sets bit 31 of both outputs' scatter keys, which
//    the composition reads as "an aircraft within reach" (frame_synthesis.hlsl
//    quality_cover_sky: the aircraft's own vector is tried before the sky's
//    gather is accepted). The scatter's keys never reach bit 31 otherwise.
// Without the bit none of this runs.
// DCS Control (0130): the focus residual maps the previous end with the
// previous frame's focus tangents (FocusPrevFov), where the pair has them
// (DCS's gPrevFrameViewProj of a focus view is that view's previous camera);
// the synthesizer refuses a focus view whose tangents moved by more than a
// quarter texel between the pair's frames, so the two readings of what DCS's
// previous matrix holds differ by less than that.

SamplerState LinearClamp : register(s0);
Texture2D<float2> MotionSource : register(t0);
Texture2D<uint> ClassSource : register(t1);
Texture2DArray<float4> MotionResampled : register(t2);
Texture2D<float> DepthSource : register(t3); // DCS Control (0128)
RWTexture2DArray<float4> MotionTarget : register(u0);
RWTexture2DArray<uint> ScatterTarget : register(u1);

cbuffer DcsMotionParameters : register(b0) {
    uint OutputWidth;
    uint OutputHeight;
    uint Cell;
    uint Slice;
    // Bit 0: the class rect is bound; bit 1: its composition bits are unknown
    // for this view (no stencil: taken as a surface).
    uint Flags;
    // How many outputs the pair composes (1 or 2), for the scatter.
    uint Outputs;
    float Fraction0;
    float Fraction1;
    float4 TargetRect;
    // left, right, up, down tangents of the target view.
    float4 TargetTangents;
    float4 TargetToPrevious;
    // x, y, w, h of the MV rect, and its fovTan.
    float4 SourceRect;
    float4 SourceFov;
    // xy: what a raw MV takes to be the true motion (render pixels).
    float4 Offset;
    // DCS Control (0128): the focus view's MV rect (x, y, w, h in the same
    // atlases) and its fovTan; xy of FocusOffset what its raw MV takes to be
    // the true motion; FocusFlags bit 0 the fine grid (this pass's Cell, the
    // periphery's cells PeripheryCell pixels), bit 1 the focus view's MVs
    // bound, bit 2 its composition bits unknown, bit 3 its depth plane bound.
    float4 FocusRect;
    float4 FocusFov;
    float2 FocusOffset;
    uint FocusFlags;
    uint PeripheryCell;
    // DCS Control (0130): the pair's previous frame's focus fovTan (left
    // below right where unknown: FocusFov is used).
    float4 FocusPrevFov;
};

static const uint kScatterIndexBits = 22u;
// DCS Control (0130): dcs_motion_cover.
static const uint kResampleCover = 4u;
static const uint kScatterNearBit = 0x80000000u;
// DCS Control (0130, live round 2): the cover's reach in MV texels. Live the visible aircraft reached beyond its model
// texels by one to three texels (DLSS spreads it), one texel left most of it on the sky.
static const int kCoverReach = 2;

bool cover_on() {
    return (Flags & kResampleCover) != 0u;
}

// DCS's model class (an aircraft, a vehicle), not the sky.
bool cover_model(uint klass) {
    return (klass & 0x80u) == 0u && (klass & 7u) == 1u;
}

float3 rotate_by_quaternion(float4 quaternion, float3 input_vector) {
    return input_vector + 2.0 * cross(
        quaternion.xyz,
        cross(quaternion.xyz, input_vector) + quaternion.w * input_vector);
}

int2 source_texel(int2 texel) {
    return int2(SourceRect.xy) + clamp(texel, int2(0, 0), int2(SourceRect.zw) - 1);
}

float2 load_motion(int2 texel) {
    return MotionSource.Load(int3(source_texel(texel), 0)) + Offset.xy;
}

uint load_class(int2 texel) {
    uint value = (Flags & 1u) != 0u ? ClassSource.Load(int3(source_texel(texel), 0)) : 0u;
    // Without a stencil plane bits 0-2 say nothing: a surface.
    return (Flags & 2u) != 0u ? (value & 0x80u) : value;
}

bool finite2(float2 value) {
    return all(abs(value) < 1.0e6);
}

// The MV rect's position (texels from its corner, centres at k + 0.5) of
// target pixel `pixel`; false outside it.
bool source_position(float2 pixel, out float2 position) {
    float2 uv = (pixel - TargetRect.xy + 0.5) / max(TargetRect.zw, float2(1.0, 1.0));
    float2 tangent = float2(
        lerp(TargetTangents.x, TargetTangents.y, uv.x),
        lerp(TargetTangents.z, TargetTangents.w, uv.y));
    float left = SourceFov.x, right = SourceFov.y, up = SourceFov.z, down = SourceFov.w;
    bool usable = right > left && up > down && SourceRect.z >= 2.0 && SourceRect.w >= 2.0;
    position = usable
        ? float2((tangent.x - left) / (right - left), (up - tangent.y) / (up - down)) * SourceRect.zw
        : float2(-1.0, -1.0);
    return usable && all(position >= 0.0) && all(position < SourceRect.zw);
}

// The residual motion in target pixels of target pixel `pixel`, whose MV at
// rect position `position` is `motion` (true motion, render pixels); false
// where the previous position is behind the target's front or absurd.
bool target_residual(float2 pixel, float2 position, float2 motion, out float2 residual) {
    residual = float2(0.0, 0.0);
    float left = SourceFov.x, right = SourceFov.y, up = SourceFov.z, down = SourceFov.w;
    float2 previous_position = position + motion;
    float2 previous_tangent = float2(
        left + previous_position.x / SourceRect.z * (right - left),
        up - previous_position.y / SourceRect.w * (up - down));
    float4 previous_to_target = float4(-TargetToPrevious.xyz, TargetToPrevious.w);
    float3 ray = rotate_by_quaternion(previous_to_target, float3(previous_tangent, -1.0));
    bool front = finite2(motion) && ray.z < -1.0e-5;
    float2 span = float2(TargetTangents.y - TargetTangents.x, TargetTangents.w - TargetTangents.z);
    float2 previous_pixel = TargetRect.xy +
        (ray.xy / max(-ray.z, 1.0e-5) - TargetTangents.xz) / span * TargetRect.zw - 0.5;
    residual = front ? previous_pixel - pixel : float2(0.0, 0.0);
    return front && finite2(residual) && length(residual) <= 1024.0;
}

// DCS Control (0130): dcs_motion_cover. The texel whose vector and class the
// sample at rect position `position` takes: its nearest texel, or where that
// is the sky, the model texel among the eight around it nearest the sample
// point (the periphery has no depth plane: only the sky gives way).
int2 periphery_cover_texel(float2 position) {
    int2 nearest = int2(floor(position));
    int2 pick = nearest;
    [branch] if ((load_class(nearest) & 0x80u) != 0u) {
        float best = 1.0e9;
        [unroll] for (int y = -kCoverReach; y <= kCoverReach; ++y) {
            [unroll] for (int x = -kCoverReach; x <= kCoverReach; ++x) {
                int2 texel = nearest + int2(x, y);
                bool inside = all(texel >= 0) && all(texel < int2(SourceRect.zw));
                float2 offset = float2(texel) + 0.5 - position;
                float distance = dot(offset, offset);
                if (inside && (x != 0 || y != 0) && cover_model(load_class(texel)) &&
                    finite2(load_motion(texel)) && distance < best) {
                    best = distance;
                    pick = texel;
                }
            }
        }
    }
    return pick;
}

// The MV at rect position `position`: bilinear where the four texels around
// it are one surface (one class, within half a texel), else the nearest's.
float2 motion_around_plain(float2 position, out uint klass) {
    int2 nearest = int2(floor(position));
    klass = load_class(nearest);
    float2 at = position - 0.5;
    int2 base = int2(floor(at));
    float2 weight = at - float2(base);
    float2 a = load_motion(base), b = load_motion(base + int2(1, 0));
    float2 c = load_motion(base + int2(0, 1)), d = load_motion(base + int2(1, 1));
    float2 low = min(min(a, b), min(c, d)), high = max(max(a, b), max(c, d));
    bool one = load_class(base) == klass && load_class(base + int2(1, 0)) == klass &&
        load_class(base + int2(0, 1)) == klass && load_class(base + int2(1, 1)) == klass &&
        all(high - low <= 0.5);
    return one ? lerp(lerp(a, b, weight.x), lerp(c, d, weight.x), weight.y) : load_motion(nearest);
}

// DCS Control (0130): as motion_around_plain, or with dcs_motion_cover the
// covering model texel's own vector and class where the sample is covered.
float2 motion_around(float2 position, out uint klass) {
    int2 covered = int2(floor(position));
    [branch] if (cover_on()) {
        covered = periphery_cover_texel(position);
    }
    float2 result;
    [branch] if (any(covered != int2(floor(position)))) {
        klass = load_class(covered);
        result = load_motion(covered);
    } else {
        result = motion_around_plain(position, klass);
    }
    return result;
}

// The cell `thread_id` of a grid of `grid` cells of `cell_size` pixels from the
// periphery's MVs: `result` the current frame's own field, `solved` each
// output's fixed point (DCS Control 0128: the body of the resample before it,
// with the grid and the cell as arguments).
void periphery_cell(uint2 thread_id, uint2 grid, uint cell_size, out float4 result, out float4 solved_out[2]) {
    result = float4(0.0, 0.0, 0.0, 0.0);
    float2 pixel = TargetRect.xy + (float2(thread_id.xy) + 0.5) * float(cell_size) - 0.5;
    float2 position;
    uint klass = 0u;
    bool interior = false;
    float covered_flag = 0.0; // DCS Control (0130): flags bit 8, the cell covered
    if (source_position(pixel, position)) {
        int2 nearest = int2(floor(position));
        // DCS Control (0130): dcs_motion_cover; a covered cell is an edge cell.
        bool covered = false;
        [branch] if (cover_on()) {
            int2 cover = periphery_cover_texel(position);
            covered = any(cover != nearest);
            nearest = cover;
        }
        klass = load_class(nearest);
        float2 motion = load_motion(nearest);
        // One surface around: every texel a neighbouring cell's sample can
        // reach (the cell's size in texels, at least one each way) of the
        // same class and within half a texel of this motion, inside the
        // rect, and the cell not on the grid's border.
        float left = SourceFov.x, right = SourceFov.y, up = SourceFov.z, down = SourceFov.w;
        float2 texels_per_pixel = SourceRect.zw /
            max(abs(float2(right - left, up - down)), float2(1.0e-6, 1.0e-6)) *
            abs(float2(TargetTangents.y - TargetTangents.x, TargetTangents.w - TargetTangents.z)) /
            max(TargetRect.zw, float2(1.0, 1.0));
        int reach = int(clamp(ceil(max(texels_per_pixel.x, texels_per_pixel.y) * float(cell_size)), 1.0, 2.0));
        interior = !covered && finite2(motion) && thread_id.x > 0u && thread_id.y > 0u &&
            thread_id.x + 1u < grid.x && thread_id.y + 1u < grid.y &&
            all(nearest - reach >= 0) && all(nearest + reach < int2(SourceRect.zw));
        [loop] for (int y = -reach; y <= reach && interior; ++y) {
            [loop] for (int x = -reach; x <= reach; ++x) {
                int2 texel = nearest + int2(x, y);
                float2 other = load_motion(texel);
                if (load_class(texel) != klass || !finite2(other) || any(abs(other - motion) > 0.5)) {
                    interior = false;
                }
            }
        }
        uint unused;
        if (interior) {
            motion = motion_around(position, unused);
        }
        float2 residual;
        covered_flag = covered ? 8.0 : 0.0;
        if (target_residual(pixel, position, motion, residual)) {
            result = float4(residual, float(klass), (interior ? 7.0 : 5.0) + covered_flag);
        }
    }
    // Each output's instant: the current pixel c whose content is at this
    // cell's centre then, c = p - (1 - t) * motion(c), from the cell's own
    // vector, in at most two steps, staying on its class.
    [unroll] for (uint output = 0u; output < 2u; ++output) {
        float4 solved = float4(0.0, 0.0, 0.0, 0.0);
        float t = output == 0u ? Fraction0 : Fraction1;
        [branch] if (result.w > 0.5) {
            float2 motion = result.xy;
            [unroll] for (uint step = 0u; step < 2u; ++step) {
                float2 at = pixel - (1.0 - t) * motion;
                float2 at_position;
                uint at_class = 0u;
                float2 residual = motion;
                bool same = false;
                if (source_position(at, at_position)) {
                    float2 raw = motion_around(at_position, at_class);
                    same = at_class == klass && target_residual(at, at_position, raw, residual);
                }
                float moved = same ? length(residual - motion) : 0.0;
                motion = same ? residual : motion;
                if (moved <= 0.25) {
                    break;
                }
            }
            bool uniform_field = length(motion - result.xy) < 1.0;
            solved = float4(motion, result.z, 1.0 + (interior && uniform_field ? 2.0 : 0.0) +
                (uniform_field ? 4.0 : 0.0) + covered_flag);
        }
        solved_out[output] = solved;
    }
}

// ---- DCS Control (0128): the focus view's MVs ---------------------------
int2 focus_texel(int2 texel) {
    return int2(FocusRect.xy) + clamp(texel, int2(0, 0), int2(FocusRect.zw) - 1);
}

float2 focus_load_motion(int2 texel) {
    return MotionSource.Load(int3(focus_texel(texel), 0)) + FocusOffset;
}

uint focus_load_class(int2 texel) {
    uint value = (Flags & 1u) != 0u ? ClassSource.Load(int3(focus_texel(texel), 0)) : 0u;
    return (FocusFlags & 4u) != 0u ? (value & 0x80u) : value;
}

// Linear depth along the view axis in metres (65504: the sky and beyond);
// 0 where the focus view's depth plane is not bound.
float focus_load_depth(int2 texel) {
    return (FocusFlags & 8u) != 0u ? DepthSource.Load(int3(focus_texel(texel), 0)) : 0.0;
}

// One surface by depth: within 3 % (and a quarter metre) of each other, the
// sky only with the sky; anything without the plane.
static const float kFocusDepthRelative = 0.03;
static const float kFocusDepthAbsolute = 0.25;
static const float kFocusSkyDepth = 65000.0;
bool focus_same_depth(float a, float b) {
    bool sky_a = a >= kFocusSkyDepth;
    bool sky_b = b >= kFocusSkyDepth;
    return (FocusFlags & 8u) == 0u ||
        (sky_a == sky_b && (sky_a || abs(a - b) <= kFocusDepthRelative * min(a, b) + kFocusDepthAbsolute));
}

// The focus rect's position of target pixel `pixel` (as source_position).
bool focus_position(float2 pixel, out float2 position) {
    float2 uv = (pixel - TargetRect.xy + 0.5) / max(TargetRect.zw, float2(1.0, 1.0));
    float2 tangent = float2(
        lerp(TargetTangents.x, TargetTangents.y, uv.x),
        lerp(TargetTangents.z, TargetTangents.w, uv.y));
    float left = FocusFov.x, right = FocusFov.y, up = FocusFov.z, down = FocusFov.w;
    bool usable = right > left && up > down && FocusRect.z >= 2.0 && FocusRect.w >= 2.0;
    position = usable
        ? float2((tangent.x - left) / (right - left), (up - tangent.y) / (up - down)) * FocusRect.zw
        : float2(-1.0, -1.0);
    return usable && all(position >= 0.0) && all(position < FocusRect.zw);
}

// The residual motion in target pixels of a focus MV (as target_residual).
bool focus_residual(float2 pixel, float2 position, float2 motion, out float2 residual) {
    residual = float2(0.0, 0.0);
    // DCS Control (0130): the previous end in the previous frame's focus
    // tangents where the pair has them.
    float4 previous_fov = FocusPrevFov.y > FocusPrevFov.x && FocusPrevFov.z > FocusPrevFov.w ? FocusPrevFov : FocusFov;
    float left = previous_fov.x, right = previous_fov.y, up = previous_fov.z, down = previous_fov.w;
    float2 previous_position = position + motion;
    float2 previous_tangent = float2(
        left + previous_position.x / FocusRect.z * (right - left),
        up - previous_position.y / FocusRect.w * (up - down));
    float4 previous_to_target = float4(-TargetToPrevious.xyz, TargetToPrevious.w);
    float3 ray = rotate_by_quaternion(previous_to_target, float3(previous_tangent, -1.0));
    bool front = finite2(motion) && ray.z < -1.0e-5;
    float2 span = float2(TargetTangents.y - TargetTangents.x, TargetTangents.w - TargetTangents.z);
    float2 previous_pixel = TargetRect.xy +
        (ray.xy / max(-ray.z, 1.0e-5) - TargetTangents.xz) / span * TargetRect.zw - 0.5;
    residual = front ? previous_pixel - pixel : float2(0.0, 0.0);
    return front && finite2(residual) && length(residual) <= 1024.0;
}

// Focus texels per target pixel (the larger axis).
float focus_texels_per_pixel() {
    float2 texels = FocusRect.zw /
        max(abs(float2(FocusFov.y - FocusFov.x, FocusFov.z - FocusFov.w)), float2(1.0e-6, 1.0e-6)) *
        abs(float2(TargetTangents.y - TargetTangents.x, TargetTangents.w - TargetTangents.z)) /
        max(TargetRect.zw, float2(1.0, 1.0));
    return max(texels.x, texels.y);
}

// The edge-aware MV at focus rect position `position`: the bilinear weights
// of the four texels around it, kept only for those of the nearest texel's
// surface (its class, its depth, its motion within `tolerance`), normalised;
// the nearest texel's own where none is (a one-texel sliver). Across a
// silhouette the two sides are never mixed: each side's cells take their own
// surface's motion at the plane's full resolution.
// DCS Control (0130): dcs_motion_cover in the focus view. Where the nearest
// texel is the sky, or with the depth plane a surface farther than a model
// texel among the eight around it (beyond the one-surface tolerance), the
// model texel that is nearest by depth (with the plane) or to the sample point
// (without) is taken instead.
int2 focus_cover_texel(float2 position) {
    int2 nearest = int2(floor(position));
    int2 pick = nearest;
    uint own_class = focus_load_class(nearest);
    bool depth = (FocusFlags & 8u) != 0u;
    [branch] if (!cover_model(own_class) && (depth || (own_class & 0x80u) != 0u)) {
        float own_depth = depth ? focus_load_depth(nearest) : 65504.0;
        float best_depth = own_depth;
        float best_distance = 1.0e9;
        [unroll] for (int y = -kCoverReach; y <= kCoverReach; ++y) {
            [unroll] for (int x = -kCoverReach; x <= kCoverReach; ++x) {
                int2 texel = nearest + int2(x, y);
                bool inside = all(texel >= 0) && all(texel < int2(FocusRect.zw));
                float d = depth ? focus_load_depth(texel) : 0.0;
                float2 offset = float2(texel) + 0.5 - position;
                float distance = dot(offset, offset);
                bool usable = inside && (x != 0 || y != 0) && cover_model(focus_load_class(texel)) &&
                    finite2(focus_load_motion(texel)) &&
                    (!depth || d < own_depth - (kFocusDepthRelative * d + kFocusDepthAbsolute));
                bool better = depth ? (d < best_depth - 1.0e-3 || (abs(d - best_depth) <= 1.0e-3 && distance < best_distance))
                                    : distance < best_distance;
                if (usable && better) {
                    best_depth = d;
                    best_distance = distance;
                    pick = texel;
                }
            }
        }
    }
    return pick;
}

float2 focus_motion_around_plain(float2 position, float tolerance, out uint klass) {
    int2 nearest = int2(floor(position));
    klass = focus_load_class(nearest);
    float reference_depth = focus_load_depth(nearest);
    float2 reference = focus_load_motion(nearest);
    float2 at = position - 0.5;
    int2 base = int2(floor(at));
    float2 weight = at - float2(base);
    float2 sum = float2(0.0, 0.0);
    float total = 0.0;
    [unroll] for (uint corner = 0u; corner < 4u; ++corner) {
        int2 offset = int2(corner & 1u, corner >> 1);
        int2 texel = base + offset;
        float w = (offset.x != 0 ? weight.x : 1.0 - weight.x) * (offset.y != 0 ? weight.y : 1.0 - weight.y);
        float2 m = focus_load_motion(texel);
        bool same = finite2(m) && focus_load_class(texel) == klass &&
            focus_same_depth(focus_load_depth(texel), reference_depth) && all(abs(m - reference) <= tolerance);
        sum += same ? w * m : float2(0.0, 0.0);
        total += same ? w : 0.0;
    }
    return total > 1.0e-4 ? sum / total : reference;
}

// DCS Control (0130): as focus_motion_around_plain, or with dcs_motion_cover
// the covering model texel's own vector and class where the sample is covered.
float2 focus_motion_around(float2 position, float tolerance, out uint klass) {
    int2 covered = int2(floor(position));
    [branch] if (cover_on()) {
        covered = focus_cover_texel(position);
    }
    float2 result;
    [branch] if (any(covered != int2(floor(position)))) {
        klass = focus_load_class(covered);
        result = focus_load_motion(covered);
    } else {
        result = focus_motion_around_plain(position, tolerance, klass);
    }
    return result;
}

// The fine grid's cell inside the focus inset: as periphery_cell, from the
// focus view's MVs, with the edge-aware filter and the one-surface test by
// class, depth and a tolerance of about one target pixel of motion.
void focus_cell(uint2 index, float2 pixel, float2 position, out float4 result, out float4 solved_out[2]) {
    result = float4(0.0, 0.0, 0.0, 0.0);
    float texels_per_pixel = focus_texels_per_pixel();
    float tolerance = max(0.5, texels_per_pixel);
    int2 nearest = int2(floor(position));
    // DCS Control (0130): dcs_motion_cover; a covered cell is an edge cell.
    bool covered = false;
    [branch] if (cover_on()) {
        int2 cover = focus_cover_texel(position);
        covered = any(cover != nearest);
        nearest = cover;
    }
    uint klass = focus_load_class(nearest);
    float depth = focus_load_depth(nearest);
    float2 motion = focus_load_motion(nearest);
    int reach = int(clamp(ceil(texels_per_pixel * float(Cell)), 1.0, 3.0));
    bool interior = !covered && finite2(motion) && index.x > 0u && index.y > 0u &&
        index.x + 1u < OutputWidth && index.y + 1u < OutputHeight &&
        all(nearest - reach >= 0) && all(nearest + reach < int2(FocusRect.zw));
    [loop] for (int y = -reach; y <= reach && interior; ++y) {
        [loop] for (int x = -reach; x <= reach; ++x) {
            int2 texel = nearest + int2(x, y);
            float2 other = focus_load_motion(texel);
            if (focus_load_class(texel) != klass || !finite2(other) || any(abs(other - motion) > tolerance) ||
                !focus_same_depth(focus_load_depth(texel), depth)) {
                interior = false;
            }
        }
    }
    uint unused;
    motion = finite2(motion) ? focus_motion_around(position, tolerance, unused) : motion;
    float2 residual;
    if (focus_residual(pixel, position, motion, residual)) {
        result = float4(residual, float(klass), (interior ? 7.0 : 5.0) + (covered ? 8.0 : 0.0));
    }
    [unroll] for (uint output = 0u; output < 2u; ++output) {
        float4 solved = float4(0.0, 0.0, 0.0, 0.0);
        float t = output == 0u ? Fraction0 : Fraction1;
        [branch] if (result.w > 0.5) {
            float2 moving = result.xy;
            [unroll] for (uint step = 0u; step < 2u; ++step) {
                float2 at = pixel - (1.0 - t) * moving;
                float2 at_position;
                uint at_class = 0u;
                float2 at_residual = moving;
                bool same = false;
                if (focus_position(at, at_position)) {
                    float2 raw = focus_motion_around(at_position, tolerance, at_class);
                    same = at_class == klass && focus_residual(at, at_position, raw, at_residual);
                }
                float moved = same ? length(at_residual - moving) : 0.0;
                moving = same ? at_residual : moving;
                if (moved <= 0.25) {
                    break;
                }
            }
            bool uniform_field = length(moving - result.xy) < 1.0;
            solved = float4(moving, result.z, 1.0 + (interior && uniform_field ? 2.0 : 0.0) +
                (uniform_field ? 4.0 : 0.0) + (covered ? 8.0 : 0.0));
        }
        solved_out[output] = solved;
    }
}

// The one-cell feather at the inset's edge: the focus cell's value moved
// halfway toward the periphery's where both are a vector of one class within
// two pixels of each other (its surface flags only where both have them);
// the focus cell's own otherwise, the periphery's where the focus has none.
float4 focus_feather(float4 inner, float4 outer) {
    bool both = inner.w > 0.5 && outer.w > 0.5 && uint(inner.z + 0.5) == uint(outer.z + 0.5) &&
        length(inner.xy - outer.xy) < 2.0;
    float4 blended = float4(lerp(outer.xy, inner.xy, 0.5), inner.z, float(uint(inner.w + 0.5) & uint(outer.w + 0.5)));
    return inner.w > 0.5 ? (both ? blended : inner) : outer;
}

// A cell of the fine grid (FocusFlags bit 0).
void fine_cell(uint2 index, out float4 result, out float4 solved_out[2]) {
    float2 pixel = TargetRect.xy + (float2(index) + 0.5) * float(Cell) - 0.5;
    float2 position = float2(-1.0, -1.0);
    bool focus = (FocusFlags & 2u) != 0u && focus_position(pixel, position);
    // Within one cell of the inset's edge (in target pixels).
    float2 edge_texels = min(position, FocusRect.zw - position);
    bool near_edge = focus && min(edge_texels.x, edge_texels.y) <
        float(Cell) * max(focus_texels_per_pixel(), 1.0e-3);
    float4 outer = float4(0.0, 0.0, 0.0, 0.0);
    float4 outer_solved[2] = {outer, outer};
    [branch] if (!focus || near_edge) {
        uint coarse = max(PeripheryCell, Cell);
        uint ratio = max(coarse / max(Cell, 1u), 1u);
        uint2 grid = (uint2(TargetRect.zw) + coarse - 1u) / coarse;
        periphery_cell(index / ratio, grid, coarse, outer, outer_solved);
    }
    result = outer;
    solved_out = outer_solved;
    [branch] if (focus) {
        float4 inner;
        float4 inner_solved[2];
        focus_cell(index, pixel, position, inner, inner_solved);
        result = near_edge ? focus_feather(inner, outer) : inner;
        solved_out[0] = near_edge ? focus_feather(inner_solved[0], outer_solved[0]) : inner_solved[0];
        solved_out[1] = near_edge ? focus_feather(inner_solved[1], outer_solved[1]) : inner_solved[1];
    }
}

[numthreads(8, 8, 1)]
void DcsMotionResampleCS(uint3 thread_id : SV_DispatchThreadID) {
    if (thread_id.x >= OutputWidth || thread_id.y >= OutputHeight) {
        return;
    }
    float4 result;
    float4 solved[2];
    [branch] if ((FocusFlags & 1u) != 0u) {
        fine_cell(thread_id.xy, result, solved);
    } else {
        periphery_cell(thread_id.xy, uint2(OutputWidth, OutputHeight), Cell, result, solved);
    }
    MotionTarget[uint3(thread_id.xy, Slice * 3u)] = result;
    [unroll] for (uint output = 0u; output < 2u; ++output) {
        MotionTarget[uint3(thread_id.xy, Slice * 3u + 1u + output)] = solved[output];
        ScatterTarget[uint3(thread_id.xy, Slice * 2u + output)] = 0u;
    }
}

[numthreads(8, 8, 1)]
void DcsMotionScatterCS(uint3 thread_id : SV_DispatchThreadID) {
    if (thread_id.x >= OutputWidth || thread_id.y >= OutputHeight) {
        return;
    }
    float4 cell = MotionResampled.Load(int4(thread_id.xy, Slice * 3u, 0));
    uint klass = uint(cell.z + 0.5);
    uint flags = uint(cell.w + 0.5);
    // Edge cells of a surface (an MV, not the sky, a G-buffer composition).
    if ((flags & 3u) == 1u && (klass & 0x80u) == 0u && (klass & 7u) <= 4u) {
        uint priority = (klass & 7u) == 1u ? 2u : 1u;
        uint key = (priority << kScatterIndexBits) | (thread_id.y * OutputWidth + thread_id.x);
        float2 pixel = TargetRect.xy + (float2(thread_id.xy) + 0.5) * float(Cell) - 0.5;
        [unroll] for (uint output = 0u; output < 2u; ++output) {
            if (output < Outputs) {
                float t = output == 0u ? Fraction0 : Fraction1;
                // The content of current pixel c is at c + (1 - t) * motion at t.
                float2 at = (pixel + (1.0 - t) * cell.xy - TargetRect.xy + 0.5) / float(Cell) - 0.5;
                int2 base = int2(floor(at));
                [unroll] for (uint corner = 0u; corner < 4u; ++corner) {
                    int2 target = base + int2(corner & 1u, corner >> 1);
                    if (all(target >= 0) && target.x < int(OutputWidth) && target.y < int(OutputHeight)) {
                        InterlockedMax(ScatterTarget[uint3(target, Slice * 2u + output)], key);
                    }
                }
            }
        }
    }
}

// DCS Control (0130): dcs_motion_cover's reach flag, after the scatter (its
// keys final). A sky cell with an MV and a model cell (DCS's model class, an
// MV) within about 16 output pixels of it (two cells each way on the 8 px
// grid; four, every other cell beyond two, on the fine one) sets bit 31 of
// its own key in both outputs' scatter slices. Each thread writes its own
// cell only, after every InterlockedMax of the scatter: the keys' priority
// and index stay as the scatter left them (the composition masks the bit).
[numthreads(8, 8, 1)]
void DcsMotionNearCS(uint3 thread_id : SV_DispatchThreadID) {
    if (thread_id.x >= OutputWidth || thread_id.y >= OutputHeight) {
        return;
    }
    float4 own = MotionResampled.Load(int4(thread_id.xy, Slice * 3u, 0));
    if (own.w < 0.5 || (uint(own.z + 0.5) & 0x80u) == 0u) {
        return;
    }
    int reach = int(clamp((16u + Cell - 1u) / max(Cell, 1u), 1u, 4u));
    bool near = false;
    [loop] for (int y = -reach; y <= reach && !near; ++y) {
        [loop] for (int x = -reach; x <= reach && !near; ++x) {
            if ((abs(x) > 2 && (x & 1) != 0) || (abs(y) > 2 && (y & 1) != 0)) {
                continue;
            }
            int2 cell = int2(thread_id.xy) + int2(x, y);
            if (any(cell < 0) || cell.x >= int(OutputWidth) || cell.y >= int(OutputHeight)) {
                continue;
            }
            float4 other = MotionResampled.Load(int4(cell, Slice * 3u, 0));
            near = other.w > 0.5 && cover_model(uint(other.z + 0.5));
        }
    }
    if (near) {
        [unroll] for (uint output = 0u; output < 2u; ++output) {
            if (output < Outputs) {
                uint unused;
                InterlockedOr(ScatterTarget[uint3(thread_id.xy, Slice * 2u + output)], kScatterNearBit, unused);
            }
        }
    }
}
