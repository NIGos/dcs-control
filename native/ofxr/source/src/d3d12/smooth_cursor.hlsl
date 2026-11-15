// DCS VR Control (0010): smooth mouse cursor - detection.
//
// DCS draws its VR mouse cursor after DLSS as a small view-locked sprite that
// follows the absolute Windows cursor. Optical flow cannot carry it: every
// generated pixel samples the flow at its own position, and a sprite that
// moves further than its own size between two real frames has no flow vector
// that lands on it, so a generated frame shows it faded at both places. The
// synthesis fixes that per pixel (see frame_synthesis.hlsl, cursor_*): it
// removes the cursor from whichever real frame a sample came from and draws
// it again at its position for the generated frame's instant. These passes
// find it, in both real frames of a pair, per view, and decide whether that
// is safe:
//
//   CursorBeginCS   one thread: clears this frame's entry and picks its mode -
//                   tracking (a window around the other frame's position,
//                   moved by the mouse; its tiles are listed for the search)
//                   or acquisition
//   CursorMotionCS  acquisition only (an indirect dispatch Begin sizes): lists
//                   the tiles where the pose-compensated frame difference says
//                   something moved
//   CursorArgumentsCS one thread: sizes the search's indirect dispatch
//   CursorSearchCS  one group per listed 32x32 tile of candidate positions and
//                   template: zero-mean normalised correlation of the
//                   template's opaque pixels only (so the background never
//                   takes part), coarse positions, the tracked scale or all
//                   ten
//   CursorVerifyCS  one group per view: refines the best candidate with every
//                   sample and measures the best look-alike elsewhere in a
//                   window around it (the margin)
//   CursorGateCS    one thread: accepts the pair only when both frames found
//                   it confidently, unambiguously, consistently between the
//                   eyes and without an impossible jump; otherwise the
//                   generated frames are drawn exactly as without the feature
//
// Nothing is read back on the CPU in the frame: the gate writes the record the
// synthesis reads, and the running counters are copied to a readback buffer
// that is read when the work slot is reused.

Texture2DArray<float4> PreviousFrame : register(t0);
Texture2DArray<float4> CurrentFrame : register(t1);
StructuredBuffer<uint> CursorTemplates : register(t2);
RWStructuredBuffer<uint> CursorState : register(u0);
RWStructuredBuffer<uint> CursorCandidates : register(u1);
// Two dispatches' arguments: the motion pass's, then the search's.
RWStructuredBuffer<uint> CursorArguments : register(u2);

struct CameraMapping {
    float4 TargetToSourceRotation;
    float4 SourceTangents;
    float4 TargetTangents;
    float4 SourceRect;
    float4 TargetRect;
};

cbuffer CursorParameters : register(b0) {
    uint Width;
    uint Height;
    // Bit 0: the frames are read through an sRGB view (linear values), so
    // the templates' bytes are linearised to match. Bit 1: this pass detects
    // in the previous frame. Bit 2: the mouse delta is known.
    uint Flags;
    uint TemplateCount;
    uint EntryIndex;
    // The ring entry of the other frame: tracked from by Begin, the previous
    // frame's result in Gate. 2 or more: none.
    uint TrackIndex;
    uint TilesX;
    uint TilesY;
    // The Windows cursor's movement from the other frame to this one, in
    // screen pixels (Gate: from the previous frame to the current).
    float2 MouseDelta;
    // The views (bits 0-7) and each one's array slice (bits 8-15, 16-23).
    uint ViewInfo;
    uint Padding;
    // Target: the current frame's camera. Source: the previous frame's.
    CameraMapping Mappings[2];
};

// Shared layout; d3d12_frame_synthesizer.cpp and frame_synthesis.hlsl
// mirror these values.
static const uint kTemplateSize = 32;
static const uint kTemplateTexels = 1024;
static const uint kMaxTemplates = 16;
static const uint kSamplesPerTemplate = 64;
static const uint kCoarseSamples = 32;
static const uint kSampleBase = kMaxTemplates * kTemplateTexels;
static const uint kInfoBase = kSampleBase + kMaxTemplates * kSamplesPerTemplate;

static const uint kEntryStride = 32;
static const uint kEntryStatus = 0;
static const uint kEntryX = 1;
static const uint kEntryY = 2;
static const uint kEntryTemplate = 3;
static const uint kEntryScale = 4;
static const uint kEntryScore = 5;
static const uint kEntrySecond = 6;
static const uint kEntryKey = 7;
static const uint kEntryHot = 8;
static const uint kEntryMode = 9;
static const uint kEntryWindowX0 = 10;
static const uint kEntryWindowY0 = 11;
static const uint kEntryWindowX1 = 12;
static const uint kEntryWindowY1 = 13;
static const uint kEntryOverflow = 14;

static const uint kStatusNone = 0;
static const uint kStatusFound = 1;
static const uint kStatusBusy = 2;
static const uint kStatusNotSearched = 3;

static const uint kModeOff = 0;
static const uint kModeTrack = 1;
static const uint kModeAcquire = 2;

static const uint kLearnBase = 128;     // per view: gain x, gain y, known, refusals (0042)
static const uint kStereoBase = 144;    // learned vertical offset, known
static const uint kCompositeBase = 160; // per view, 16
// Foveated layers, round 4: per view, 16: the gate's record as tangents
// (written only with Flags bit 3, read only by CursorImportCS).
static const uint kAngularBase = 208;
static const uint kStatsBase = 192;
static const uint kStatPairs = 0;
static const uint kStatDrawn = 1;
static const uint kStatNotFound = 2;
static const uint kStatScore = 3;
static const uint kStatMargin = 4;
static const uint kStatStereo = 5;
static const uint kStatJump = 6;
static const uint kStatBusy = 7;
static const uint kStatAcquired = 8;
static const uint kStatTracked = 9;
// (0011) Why matches were too weak: the sum of the failing detections'
// scores (x1000) and scale steps, and the latest one too weak or too close to
// a look-alike packed (template, scale step, score and look-alike score x255).
static const uint kStatScoreSum = 10;
static const uint kStatScaleSum = 11;
static const uint kStatLastWeak = 12;
// The tiles the search visits: (view << 16) | tile.
static const uint kListCount = 256;
static const uint kListEntries = 260;
static const uint kMaxListEntries = 400;

// The sprite's size in the eye image against the 32x32 cursor image: DCS has
// no size option, but the size in pixels follows the headset's resolution.
// In the cockpit DCS draws the cursor image as a spot 2 degrees across
// (enlight's RayCursor, built with a 1-degree half-angle), about 65 px in a
// Pimax Crystal Super's 5424-px eye image: twice the image or a little more,
// hence the two largest steps (0011).
static const uint kScaleCount = 10;
static const float kScales[10] = {0.4, 0.5, 0.63, 0.794, 1.0, 1.26, 1.587, 2.0, 2.52, 3.17};

static const uint kMaxHotTiles = 24;
static const float kHotDifference = 0.08;
static const uint kHotSamples = 3;
// A detection the gate accepts, and how far ahead of the next best
// look-alike near it. The research emulation matched the true cursor at
// 0.9+ under blur, noise and 0.85-1.25x scale; an identical arrow 30 px away
// matched as well as the cursor itself, which only the margin rejects.
static const float kAcceptScore = 0.72;
static const float kAcceptMargin = 0.15;
static const float kTrackScore = 0.6;
static const float kCandidateScore = 0.3;

#define ViewCount (ViewInfo & 0xffu)

uint view_slice(uint view) {
    return (ViewInfo >> (view == 0u ? 8 : 16)) & 0xffu;
}

uint entry_base(uint ring, uint view) {
    return (ring * 2u + view) * kEntryStride;
}

bool detecting_previous() {
    return (Flags & 2u) != 0u;
}

float4 view_rect(uint view) {
    return detecting_previous() ? Mappings[view].SourceRect : Mappings[view].TargetRect;
}

float3 rotate_by_quaternion(float4 quaternion, float3 input_vector) {
    return input_vector + 2.0 * cross(
        quaternion.xyz,
        cross(quaternion.xyz, input_vector) + quaternion.w * input_vector);
}

// As frame_synthesis.hlsl's map_target_to_source / map_source_to_target,
// nearest pixel and without the validity bookkeeping it does not need here.
// DCS Control (0042): the vertical span is signed (up is the first tangent,
// so it is normally negative); kept away from zero with its sign, as
// frame_synthesis.hlsl does.
float signed_span(float span) {
    return span < 0.0 ? min(span, -1.0e-7) : max(span, 1.0e-7);
}

// Foveated layers, round 4 (`[ofxr] foveated_layers` with two projection
// layers; Flags bit 3, set for the focus layer's detection and never
// otherwise). The focus layer's field of view is a box that follows the gaze,
// so the two frames of a pair have the same pose and different tangents: the
// view-locked cursor keeps its tangent, not its pixel. Wherever a position of
// one frame is needed in the other it goes through its tangent (below), and
// the gate writes its record once more as tangents (kAngularBase) for the
// periphery layer's synthesizer, which has no detection of its own and turns
// those tangents into its own pixels (CursorImportCS). A position here is in
// pixels from the texture's corner, a pixel covering [i, i + 1): a template
// box's top-left corner is one. Mirrored by foveated_cursor_tangent /
// foveated_cursor_position (xrfg/d3d12_frame_synthesizer.hpp).
bool foveated_focus_flag() {
    return (Flags & 8u) != 0u;
}

float2 cursor_tangent(float2 position, float4 rect, float4 tangents) {
    float2 uv = (position - rect.xy) / rect.zw;
    return float2(
        lerp(tangents.x, tangents.y, uv.x),
        lerp(tangents.z, tangents.w, uv.y));
}

float2 cursor_position(float2 tangent, float4 rect, float4 tangents) {
    float2 uv = float2(
        (tangent.x - tangents.x) / max(tangents.y - tangents.x, 1.0e-7),
        (tangent.y - tangents.z) / signed_span(tangents.w - tangents.z));
    return rect.xy + uv * rect.zw;
}

// A view-locked position of the previous frame (the mapping's source) in the
// current frame's image (its target), and back.
float2 view_locked_to_target(float2 position, CameraMapping mapping) {
    return cursor_position(
        cursor_tangent(position, mapping.SourceRect, mapping.SourceTangents),
        mapping.TargetRect, mapping.TargetTangents);
}

float2 view_locked_to_source(float2 position, CameraMapping mapping) {
    return cursor_position(
        cursor_tangent(position, mapping.TargetRect, mapping.TargetTangents),
        mapping.SourceRect, mapping.SourceTangents);
}

float2 target_to_source(float2 target, CameraMapping mapping, out bool valid) {
    float2 uv = (target - mapping.TargetRect.xy + 0.5) / mapping.TargetRect.zw;
    float3 ray = float3(
        lerp(mapping.TargetTangents.x, mapping.TargetTangents.y, uv.x),
        lerp(mapping.TargetTangents.z, mapping.TargetTangents.w, uv.y),
        -1.0);
    float3 source_ray = rotate_by_quaternion(mapping.TargetToSourceRotation, ray);
    valid = source_ray.z < -1.0e-5;
    float2 tangent = source_ray.xy / max(-source_ray.z, 1.0e-5);
    float2 source_uv = float2(
        (tangent.x - mapping.SourceTangents.x) /
            max(mapping.SourceTangents.y - mapping.SourceTangents.x, 1.0e-7),
        (tangent.y - mapping.SourceTangents.z) /
            signed_span(mapping.SourceTangents.w - mapping.SourceTangents.z));
    return mapping.SourceRect.xy + source_uv * mapping.SourceRect.zw - 0.5;
}

float2 source_to_target(float2 source, CameraMapping mapping, out bool valid) {
    float2 uv = (source - mapping.SourceRect.xy + 0.5) / mapping.SourceRect.zw;
    float3 ray = float3(
        lerp(mapping.SourceTangents.x, mapping.SourceTangents.y, uv.x),
        lerp(mapping.SourceTangents.z, mapping.SourceTangents.w, uv.y),
        -1.0);
    float4 inverse = float4(-mapping.TargetToSourceRotation.xyz, mapping.TargetToSourceRotation.w);
    float3 target_ray = rotate_by_quaternion(inverse, ray);
    valid = target_ray.z < -1.0e-5;
    float2 tangent = target_ray.xy / max(-target_ray.z, 1.0e-5);
    float2 target_uv = float2(
        (tangent.x - mapping.TargetTangents.x) /
            max(mapping.TargetTangents.y - mapping.TargetTangents.x, 1.0e-7),
        (tangent.y - mapping.TargetTangents.z) /
            signed_span(mapping.TargetTangents.w - mapping.TargetTangents.z));
    return mapping.TargetRect.xy + target_uv * mapping.TargetRect.zw - 0.5;
}

float luma(float3 colour) {
    return dot(colour, float3(0.2126, 0.7152, 0.0722));
}

float frame_luma(int2 pixel, uint slice) {
    int2 bounded = clamp(pixel, int2(0, 0), int2(int(Width) - 1, int(Height) - 1));
    float4 colour = detecting_previous()
        ? PreviousFrame.Load(int4(bounded, int(slice), 0))
        : CurrentFrame.Load(int4(bounded, int(slice), 0));
    return luma(colour.rgb);
}

// The frame this pass searches against the other one brought into its
// camera (so head rotation does not count as motion; the view-locked cursor
// does, since rotation moves the world past it).
float temporal_difference(int2 pixel, uint view) {
    uint slice = view_slice(view);
    bool valid = false;
    float other = 0.0;
    if (detecting_previous()) {
        float2 target = source_to_target(float2(pixel), Mappings[view], valid);
        int2 at = int2(round(target));
        valid = valid && all(at >= int2(0, 0)) && at.x < int(Width) && at.y < int(Height);
        if (valid) {
            other = luma(CurrentFrame.Load(int4(at, int(slice), 0)).rgb);
        }
    } else {
        float2 source = target_to_source(float2(pixel), Mappings[view], valid);
        int2 at = int2(round(source));
        valid = valid && all(at >= int2(0, 0)) && at.x < int(Width) && at.y < int(Height);
        if (valid) {
            other = luma(PreviousFrame.Load(int4(at, int(slice), 0)).rgb);
        }
    }
    return valid ? abs(frame_luma(pixel, slice) - other) : 0.0;
}

float srgb_to_linear(float value) {
    return value <= 0.04045 ? value / 12.92 : pow((value + 0.055) / 1.055, 2.4);
}

// DCS Control (0016): one template texel's colour, linear where the frames
// are (Flags bit 0), shared by template_luma and shape_colour_match.
float3 template_colour(uint template_index, uint2 texel) {
    uint rgba = CursorTemplates[template_index * kTemplateTexels + texel.y * kTemplateSize + texel.x];
    float3 colour = float3(
        float(rgba & 0xffu),
        float((rgba >> 8) & 0xffu),
        float((rgba >> 16) & 0xffu)) / 255.0;
    if ((Flags & 1u) != 0u) {
        colour = float3(srgb_to_linear(colour.r), srgb_to_linear(colour.g), srgb_to_linear(colour.b));
    }
    return colour;
}

float template_luma(uint template_index, uint2 texel) {
    return luma(template_colour(template_index, texel));
}

// A template is matched one of two ways (the info word's bit 16). One with
// inner contrast - DCS's white arrow with its dark outline - on its own
// opaque pixels' brightness, so the background never takes part. One of a
// single colour - DCS's green and yellow control markers, the outlined set -
// has no inner contrast to match: it is matched on its shape, its opaque
// pixels (weight 255) against a ring of the transparent ones around them
// (weight 0), either way round (a bright marker on a dark panel or a dark
// one on the sky), and its colour is checked in the verification.
uint template_sample_count(uint template_index) {
    return min(CursorTemplates[kInfoBase + template_index] & 0xffffu, kSamplesPerTemplate);
}

bool template_is_shape(uint template_index) {
    return (CursorTemplates[kInfoBase + template_index] & 0x10000u) != 0u;
}

// x, y and the sample's weight (a shape template's mask value).
uint3 template_sample(uint template_index, uint sample_index) {
    uint packed = CursorTemplates[kSampleBase + template_index * kSamplesPerTemplate + sample_index];
    return uint3(packed & 0xffu, (packed >> 8) & 0xffu, (packed >> 16) & 0xffu);
}

int2 sample_offset(uint2 texel, float scale) {
    return int2(floor((float2(texel) + 0.5) * scale));
}

groupshared float gs_luma[64];
groupshared uint gs_texel[64];
groupshared float gs_score[1024];
groupshared uint gs_position[1024];
groupshared uint gs_meta[1024];
groupshared uint gs_flag;
groupshared uint gs_shape;
groupshared uint gs_mode;
groupshared uint gs_view;
groupshared int2 gs_origin;
groupshared int4 gs_window;
groupshared uint gs_scale;

// Loads one template's samples for the whole group and returns how many
// there are. Every thread must call it.
uint load_template(uint template_index, uint thread_index) {
    GroupMemoryBarrierWithGroupSync();
    uint count = template_sample_count(template_index);
    bool shape = template_is_shape(template_index);
    if (thread_index == 0u) {
        gs_shape = shape ? 1u : 0u;
    }
    if (thread_index < count) {
        uint3 texel = template_sample(template_index, thread_index);
        gs_texel[thread_index] = texel.x | (texel.y << 8);
        gs_luma[thread_index] = shape ? float(texel.z) / 255.0 : template_luma(template_index, texel.xy);
    }
    GroupMemoryBarrierWithGroupSync();
    return count;
}

// Zero-mean normalised correlation of the first `count` loaded template
// samples (the first half is the coarse set) against the image at
// `position` (the template box's top-left) and `scale`. A flat image patch
// scores 0.
float correlation(int2 position, float scale, uint slice, uint count,
    float template_mean, float template_spread) {
    float sum = 0.0;
    float sum_squares = 0.0;
    float cross_sum = 0.0;
    for (uint i = 0; i < count; ++i) {
        uint packed = gs_texel[i];
        uint2 texel = uint2(packed & 0xffu, packed >> 8);
        float value = frame_luma(position + sample_offset(texel, scale), slice);
        sum += value;
        sum_squares += value * value;
        cross_sum += value * gs_luma[i];
    }
    float n = float(max(count, 1u));
    float mean = sum / n;
    float spread = sum_squares - n * mean * mean;
    bool structured = spread >= n * 1.0e-4 && template_spread > 0.0;
    float score = structured
        ? (cross_sum - n * mean * template_mean) * rsqrt(max(spread * template_spread, 1.0e-12))
        : 0.0;
    return gs_shape != 0u ? abs(score) : score;
}

// The same correlation on each texel's footprint (0011). From twice the
// image's size up (DCS's cockpit spot) a texel covers 2x2 pixels or more and
// its centre pixel matches a position a pixel off just as well, so the
// refinement takes the footprint's first and last pixel - the footprint the
// composition redraws (cursor_texel) - and only the true position has both
// inside the sprite.
float footprint_correlation(int2 position, float scale, uint slice, uint count,
    float template_mean, float template_spread) {
    float sum = 0.0;
    float sum_squares = 0.0;
    float cross_sum = 0.0;
    for (uint i = 0; i < count; ++i) {
        uint packed = gs_texel[i];
        float2 texel = float2(float(packed & 0xffu), float(packed >> 8));
        // The pixels cursor_texel (floor((pixel + 0.5) / scale)) gives this texel.
        int2 first = position + int2(ceil(texel * scale - 0.5));
        int2 last = max(first, position + int2(ceil((texel + 1.0) * scale - 0.5)) - 1);
        float value = 0.5 * (frame_luma(first, slice) + frame_luma(last, slice));
        sum += value;
        sum_squares += value * value;
        cross_sum += value * gs_luma[i];
    }
    float n = float(max(count, 1u));
    float mean = sum / n;
    float spread = sum_squares - n * mean * mean;
    bool structured = spread >= n * 1.0e-4 && template_spread > 0.0;
    float score = structured
        ? (cross_sum - n * mean * template_mean) * rsqrt(max(spread * template_spread, 1.0e-12))
        : 0.0;
    return gs_shape != 0u ? abs(score) : score;
}

// A shape template's colour against the image's under its opaque samples, as
// chromaticity (so brightness does not count): 1 the same, falling to 0 at a
// clearly different hue. Inner-contrast templates are not checked. In the
// cockpit DCS lights the cursor image with the scene's exposure, mixes it
// into the frame before tone mapping and DLSS, and leaves 30 % of the panel
// behind it showing (enlight/rayCursor.fx): its yellow cross arrives orange,
// its green one paler. A chromaticity distance up to 0.3 (yellow to orange)
// therefore still counts as the same colour; grey (0.67 from yellow, green
// or cyan) and another primary (1.0) do not (0011).
float shape_colour_match(uint template_index, int2 position, float scale, uint slice, uint count) {
    float3 image = float3(0.0, 0.0, 0.0);
    float3 sprite = float3(0.0, 0.0, 0.0);
    for (uint i = 0; i < count; ++i) {
        if (gs_luma[i] > 0.5) {
            uint packed = gs_texel[i];
            uint2 texel = uint2(packed & 0xffu, packed >> 8);
            int2 pixel = clamp(position + sample_offset(texel, scale), int2(0, 0),
                int2(int(Width) - 1, int(Height) - 1));
            float4 colour = detecting_previous()
                ? PreviousFrame.Load(int4(pixel, int(slice), 0))
                : CurrentFrame.Load(int4(pixel, int(slice), 0));
            image += colour.rgb;
            sprite += template_colour(template_index, texel);
        }
    }
    float3 image_chroma = image / max(image.r + image.g + image.b, 1.0e-4);
    float3 sprite_chroma = sprite / max(sprite.r + sprite.g + sprite.b, 1.0e-4);
    float distance = abs(image_chroma.r - sprite_chroma.r) + abs(image_chroma.g - sprite_chroma.g) +
        abs(image_chroma.b - sprite_chroma.b);
    return template_is_shape(template_index) ? saturate(1.0 - max(distance - 0.3, 0.0) * 4.0) : 1.0;
}

void template_statistics(uint count, out float mean, out float spread) {
    float sum = 0.0;
    float sum_squares = 0.0;
    for (uint i = 0; i < count; ++i) {
        sum += gs_luma[i];
        sum_squares += gs_luma[i] * gs_luma[i];
    }
    float n = float(max(count, 1u));
    mean = sum / n;
    spread = count >= 8u ? sum_squares - n * mean * mean : 0.0;
    // Too little structure to match on its own: a plain dot.
    if (spread < n * 4.0e-3) {
        spread = 0.0;
    }
}

void append_tile(uint view, uint tile) {
    uint index = kMaxListEntries;
    InterlockedAdd(CursorState[kListCount], 1u, index);
    if (index < kMaxListEntries) {
        CursorState[kListEntries + index] = (view << 16) | (tile & 0xffffu);
    }
}

[numthreads(1, 1, 1)]
void CursorBeginCS() {
    CursorState[kListCount] = 0u;
    bool acquiring = false;
    for (uint view = 0; view < ViewCount; ++view) {
        uint entry = entry_base(EntryIndex, view);
        CursorState[entry + kEntryStatus] = kStatusNotSearched;
        CursorState[entry + kEntryKey] = 0u;
        CursorState[entry + kEntryHot] = 0u;
        CursorState[entry + kEntryOverflow] = 0u;
        CursorState[entry + kEntryScore] = asuint(0.0);
        CursorState[entry + kEntrySecond] = asuint(0.0);
        uint mode = kModeAcquire;
        float4 rect = view_rect(view);
        int2 rect_min = int2(rect.xy);
        int2 window_min = rect_min;
        int2 window_max = int2(rect.xy + rect.zw);
        if (TrackIndex < 2u) {
            uint other = entry_base(TrackIndex, view);
            if (CursorState[other + kEntryStatus] == kStatusFound &&
                asfloat(CursorState[other + kEntryScore]) >= kTrackScore) {
                mode = kModeTrack;
                float2 centre = float2(
                    float(asint(CursorState[other + kEntryX])),
                    float(asint(CursorState[other + kEntryY])));
                // Only the frames' own image rectangles differ between the
                // two (double-wide views); the cursor is view-locked.
                float4 other_rect = detecting_previous()
                    ? Mappings[view].TargetRect
                    : Mappings[view].SourceRect;
                [branch] if (foveated_focus_flag()) {
                    // Foveated layers, round 4: by the tangents (the field
                    // of view moved with the gaze; see cursor_tangent).
                    if (detecting_previous()) {
                        centre = view_locked_to_source(centre, Mappings[view]);
                    } else {
                        centre = view_locked_to_target(centre, Mappings[view]);
                    }
                } else {
                    centre += rect.xy - other_rect.xy;
                }
                float radius = 72.0;
                uint learn = kLearnBase + view * 8u;
                if ((Flags & 4u) != 0u && CursorState[learn + 2u] != 0u) {
                    float2 predicted = MouseDelta * float2(
                        asfloat(CursorState[learn]), asfloat(CursorState[learn + 1u]));
                    centre += predicted;
                    radius = 24.0 + 0.35 * length(predicted);
                }
                radius = min(radius, 192.0);
                window_min = max(window_min, int2(floor(centre - radius)));
                window_max = min(window_max, int2(ceil(centre + radius)) + 1);
                CursorState[entry + kEntryScale] = CursorState[other + kEntryScale];
                // The tiles of candidate positions the window touches.
                if (all(window_max > window_min)) {
                    uint2 first = uint2(window_min - rect_min) / 32u;
                    uint2 last = uint2(window_max - 1 - rect_min) / 32u;
                    for (uint ty = first.y; ty <= last.y; ++ty) {
                        for (uint tx = first.x; tx <= last.x; ++tx) {
                            append_tile(view, ty * TilesX + tx);
                        }
                    }
                }
            }
        }
        acquiring = acquiring || mode == kModeAcquire;
        CursorState[entry + kEntryMode] = mode;
        CursorState[entry + kEntryWindowX0] = asuint(window_min.x);
        CursorState[entry + kEntryWindowY0] = asuint(window_min.y);
        CursorState[entry + kEntryWindowX1] = asuint(window_max.x);
        CursorState[entry + kEntryWindowY1] = asuint(window_max.y);
        CursorState[kStatsBase + (mode == kModeTrack ? kStatTracked : kStatAcquired)] += 1u;
    }
    // The motion pass runs only when a view acquires.
    CursorArguments[0] = acquiring ? TilesX : 0u;
    CursorArguments[1] = acquiring ? TilesY : 1u;
    CursorArguments[2] = acquiring ? ViewCount : 1u;
}

// Acquisition: one group per 32x32 tile of candidate positions per view,
// listed for the search where the pose-compensated frame difference says
// something moved against the scene (the tile and the template's reach
// beyond it, every fourth pixel). At most kMaxHotTiles per view: past that
// the frame is too busy to search and the view says so.
[numthreads(64, 1, 1)]
void CursorMotionCS(uint3 group_id : SV_GroupID, uint thread_index : SV_GroupIndex) {
    uint view = min(group_id.z, 1u);
    uint entry = entry_base(EntryIndex, view);
    float4 rect = view_rect(view);
    int2 rect_max = int2(rect.xy + rect.zw);
    int2 tile_origin = int2(rect.xy) + int2(group_id.xy) * 32;
    if (thread_index == 0u) {
        bool wanted = group_id.z < ViewCount && all(tile_origin < rect_max) &&
            CursorState[entry + kEntryMode] == kModeAcquire;
        gs_mode = wanted ? kModeAcquire : kModeOff;
        gs_flag = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (gs_mode == kModeOff) {
        return;
    }
    uint local = 0u;
    for (uint i = 0; i < 4u; ++i) {
        uint s = thread_index * 4u + i;
        int2 p = tile_origin + int2(int(s % 16u), int(s / 16u)) * 4;
        if (all(p < rect_max) && temporal_difference(p, view) > kHotDifference) {
            ++local;
        }
    }
    InterlockedAdd(gs_flag, local);
    GroupMemoryBarrierWithGroupSync();
    if (thread_index == 0u && gs_flag >= kHotSamples) {
        uint order = kMaxHotTiles;
        InterlockedAdd(CursorState[entry + kEntryHot], 1u, order);
        if (order < kMaxHotTiles) {
            append_tile(view, group_id.y * TilesX + group_id.x);
        } else {
            CursorState[entry + kEntryOverflow] = 1u;
        }
    }
}

[numthreads(1, 1, 1)]
void CursorArgumentsCS() {
    uint count = min(CursorState[kListCount], kMaxListEntries);
    CursorArguments[3] = count;
    CursorArguments[4] = count != 0u ? max(TemplateCount, 1u) : 1u;
    CursorArguments[5] = 1u;
}

// One group per listed tile and template: every coarse candidate position
// of the tile (every second pixel, one per thread), at the tracked scale or
// all ten (kScaleCount), against the template's coarse samples.
[numthreads(256, 1, 1)]
void CursorSearchCS(uint3 group_id : SV_GroupID, uint thread_index : SV_GroupIndex) {
    uint list_index = group_id.x;
    uint template_index = group_id.y;
    if (thread_index == 0u) {
        uint packed = CursorState[kListEntries + min(list_index, kMaxListEntries - 1u)];
        uint view = min(packed >> 16, 1u);
        uint tile = packed & 0xffffu;
        uint entry = entry_base(EntryIndex, view);
        float4 rect = view_rect(view);
        gs_view = view;
        gs_origin = int2(rect.xy) + int2(int(tile % max(TilesX, 1u)), int(tile / max(TilesX, 1u))) * 32;
        gs_mode = CursorState[entry + kEntryMode];
        gs_window = int4(
            asint(CursorState[entry + kEntryWindowX0]),
            asint(CursorState[entry + kEntryWindowY0]),
            asint(CursorState[entry + kEntryWindowX1]),
            asint(CursorState[entry + kEntryWindowY1]));
        gs_scale = min(CursorState[entry + kEntryScale], kScaleCount - 1u);
    }
    GroupMemoryBarrierWithGroupSync();
    uint view = gs_view;
    uint mode = gs_mode;
    int2 tile_origin = gs_origin;
    int2 window_min = gs_window.xy;
    int2 window_max = gs_window.zw;
    uint scale_first = mode == kModeTrack ? gs_scale : 0u;
    uint scale_last = mode == kModeTrack ? gs_scale : kScaleCount - 1u;
    uint slice = view_slice(view);
    float4 rect = view_rect(view);
    int2 rect_min = int2(rect.xy);
    int2 rect_max = int2(rect.xy + rect.zw);

    uint count = min(load_template(template_index, thread_index), kCoarseSamples);
    float template_mean = 0.0;
    float template_spread = 0.0;
    template_statistics(count, template_mean, template_spread);
    float best = -2.0;
    uint best_position = 0u;
    int2 position = tile_origin + int2(int(thread_index % 16u), int(thread_index / 16u)) * 2;
    bool inside = mode != kModeOff && template_index < TemplateCount && template_spread > 0.0 &&
        all(position >= window_min) && all(position < window_max) && all(position >= rect_min);
    uint best_scale = scale_first;
    if (inside) {
        for (uint scale_index = scale_first; scale_index <= scale_last; ++scale_index) {
            float scale = kScales[scale_index];
            int extent = int(ceil(float(kTemplateSize) * scale));
            if (all(position + extent <= rect_max)) {
                float score = correlation(position, scale, slice, count, template_mean, template_spread);
                if (score > best) {
                    best = score;
                    best_scale = scale_index;
                }
            }
        }
        best_position = uint(position.x) | (uint(position.y) << 16);
    }
    gs_score[thread_index] = best;
    gs_position[thread_index] = best_position;
    gs_meta[thread_index] = template_index | (best_scale << 8);
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 128u; stride > 0u; stride >>= 1) {
        if (thread_index < stride && gs_score[thread_index + stride] > gs_score[thread_index]) {
            gs_score[thread_index] = gs_score[thread_index + stride];
            gs_position[thread_index] = gs_position[thread_index + stride];
            gs_meta[thread_index] = gs_meta[thread_index + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (thread_index == 0u && gs_score[0] > kCandidateScore) {
        uint slot = list_index * kMaxTemplates + min(template_index, kMaxTemplates - 1u);
        CursorCandidates[slot * 2u] = gs_position[0];
        CursorCandidates[slot * 2u + 1u] = gs_meta[0];
        uint quantised = uint(saturate(gs_score[0]) * 65535.0);
        InterlockedMax(CursorState[entry_base(EntryIndex, view) + kEntryKey],
            (quantised << 16) | (slot & 0xffffu));
    }
}

// One group per view: the best candidate refined to the pixel with every
// sample, and the best look-alike within 48 px that is not the cursor itself
// (more than a quarter of the template box away on either axis) - every
// second position on the coarse samples, its best refined with all of them,
// so an identical sprite is found at its full score.
[numthreads(1024, 1, 1)]
void CursorVerifyCS(uint3 group_id : SV_GroupID, uint thread_index : SV_GroupIndex) {
    uint view = min(group_id.z, 1u);
    uint entry = entry_base(EntryIndex, view);
    uint mode = group_id.z < ViewCount ? CursorState[entry + kEntryMode] : kModeOff;
    uint key = CursorState[entry + kEntryKey];
    uint slice = view_slice(view);
    float4 rect = view_rect(view);
    int2 rect_min = int2(rect.xy);
    int2 rect_max = int2(rect.xy + rect.zw);
    bool found = mode != kModeOff && key != 0u;
    uint slot = min(key & 0xffffu, kMaxListEntries * kMaxTemplates - 1u);
    uint packed = found ? CursorCandidates[slot * 2u] : 0u;
    uint meta = found ? CursorCandidates[slot * 2u + 1u] : 0u;
    int2 position = int2(int(packed & 0xffffu), int(packed >> 16));
    uint template_index = min(meta & 0xffu, max(TemplateCount, 1u) - 1u);
    uint scale_index = min((meta >> 8) & 0xffu, kScaleCount - 1u);
    float scale = kScales[scale_index];
    int extent = int(ceil(float(kTemplateSize) * scale));

    uint count = load_template(template_index, thread_index);
    uint coarse = min(count, kCoarseSamples);
    float template_mean = 0.0;
    float template_spread = 0.0;
    template_statistics(count, template_mean, template_spread);
    float coarse_mean = 0.0;
    float coarse_spread = 0.0;
    template_statistics(coarse, coarse_mean, coarse_spread);

    float score = -2.0;
    int2 refined = position;
    if (found && thread_index < 25u) {
        int2 candidate = position + int2(int(thread_index % 5u) - 2, int(thread_index / 5u) - 2);
        if (all(candidate >= rect_min) && all(candidate + extent <= rect_max)) {
            score = scale >= 1.5
                ? footprint_correlation(candidate, scale, slice, count, template_mean, template_spread)
                : correlation(candidate, scale, slice, count, template_mean, template_spread);
            refined = candidate;
        }
    }
    // A shape template must also be the sprite's colour.
    if (found && thread_index < 25u && score > 0.0) {
        score *= shape_colour_match(template_index, refined, scale, slice, count);
    }
    gs_score[thread_index] = score;
    gs_position[thread_index] = uint(refined.x) | (uint(refined.y) << 16);
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 512u; stride > 0u; stride >>= 1) {
        if (thread_index < stride && gs_score[thread_index + stride] > gs_score[thread_index]) {
            gs_score[thread_index] = gs_score[thread_index + stride];
            gs_position[thread_index] = gs_position[thread_index + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    float best = gs_score[0];
    uint best_packed = gs_position[0];
    int2 best_position = int2(int(best_packed & 0xffffu), int(best_packed >> 16));
    GroupMemoryBarrierWithGroupSync();

    int exclusion = max(4, int(ceil(8.0 * scale)));
    float second = 0.0;
    int2 second_position = best_position;
    if (found) {
        for (uint i = thread_index; i < 49u * 49u; i += 1024u) {
            int2 offset = int2(int(i % 49u) * 2 - 48, int(i / 49u) * 2 - 48);
            if (max(abs(offset.x), abs(offset.y)) > exclusion) {
                int2 candidate = best_position + offset;
                if (all(candidate >= rect_min) && all(candidate + extent <= rect_max)) {
                    float value = correlation(candidate, scale, slice, coarse, coarse_mean, coarse_spread);
                    if (value > second) {
                        second = value;
                        second_position = candidate;
                    }
                }
            }
        }
    }
    gs_score[thread_index] = second;
    gs_position[thread_index] = uint(second_position.x) | (uint(second_position.y) << 16);
    GroupMemoryBarrierWithGroupSync();
    for (uint stride2 = 512u; stride2 > 0u; stride2 >>= 1) {
        if (thread_index < stride2 && gs_score[thread_index + stride2] > gs_score[thread_index]) {
            gs_score[thread_index] = gs_score[thread_index + stride2];
            gs_position[thread_index] = gs_position[thread_index + stride2];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    float coarse_second = gs_score[0];
    uint coarse_packed = gs_position[0];
    int2 coarse_position = int2(int(coarse_packed & 0xffffu), int(coarse_packed >> 16));
    GroupMemoryBarrierWithGroupSync();
    float refined_second = 0.0;
    if (found && coarse_second > 0.0 && thread_index < 9u) {
        int2 candidate = coarse_position + int2(int(thread_index % 3u) - 1, int(thread_index / 3u) - 1);
        int2 apart = abs(candidate - best_position);
        if (max(apart.x, apart.y) > exclusion &&
            all(candidate >= rect_min) && all(candidate + extent <= rect_max)) {
            refined_second = correlation(candidate, scale, slice, count, template_mean, template_spread);
        }
    }
    gs_score[thread_index] = refined_second;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride3 = 512u; stride3 > 0u; stride3 >>= 1) {
        if (thread_index < stride3) {
            gs_score[thread_index] = max(gs_score[thread_index], gs_score[thread_index + stride3]);
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (thread_index == 0u && mode != kModeOff) {
        uint status = kStatusNone;
        if (found && best > kCandidateScore) {
            status = kStatusFound;
        } else if (CursorState[entry + kEntryOverflow] != 0u) {
            status = kStatusBusy;
        }
        CursorState[entry + kEntryStatus] = status;
        CursorState[entry + kEntryX] = asuint(best_position.x);
        CursorState[entry + kEntryY] = asuint(best_position.y);
        CursorState[entry + kEntryTemplate] = template_index;
        CursorState[entry + kEntryScale] = scale_index;
        CursorState[entry + kEntryScore] = asuint(found ? best : 0.0);
        // The coarse score alone stands where the refinement found nothing
        // better (it is never above the refined one at the same place).
        CursorState[entry + kEntrySecond] = asuint(max(gs_score[0], coarse_second));
    }
}

// Why a pair was not drawn, in the order the gate tests.
static const uint kReasonNone = 0;
static const uint kReasonBusy = 1;
static const uint kReasonNotFound = 2;
static const uint kReasonScore = 3;
static const uint kReasonMargin = 4;
static const uint kReasonStereo = 5;
static const uint kReasonJump = 6;

struct Detection {
    uint status;
    float2 position;
    uint template_index;
    uint scale_index;
    float score;
    float second;
};

Detection load_detection(uint ring, uint view) {
    uint entry = entry_base(ring, view);
    Detection output;
    output.status = CursorState[entry + kEntryStatus];
    output.position = float2(
        float(asint(CursorState[entry + kEntryX])),
        float(asint(CursorState[entry + kEntryY])));
    output.template_index = CursorState[entry + kEntryTemplate];
    output.scale_index = min(CursorState[entry + kEntryScale], kScaleCount - 1u);
    output.score = asfloat(CursorState[entry + kEntryScore]);
    output.second = asfloat(CursorState[entry + kEntrySecond]);
    return output;
}

uint judge_detection(Detection detection) {
    uint reason = kReasonNone;
    if (detection.status == kStatusBusy) {
        reason = kReasonBusy;
    } else if (detection.status != kStatusFound) {
        reason = kReasonNotFound;
    } else if (detection.score < kAcceptScore) {
        reason = kReasonScore;
    } else if (detection.score - detection.second < kAcceptMargin) {
        reason = kReasonMargin;
    }
    return reason;
}

// EntryIndex: the current frame's entry; TrackIndex: the previous frame's.
[numthreads(1, 1, 1)]
void CursorGateCS() {
    uint reason = kReasonNone;
    Detection previous[2];
    Detection current[2];
    float2 moved[2];
    uint views = min(ViewCount, 2u);
    [unroll] for (uint v = 0; v < 2u; ++v) {
        previous[v] = load_detection(min(TrackIndex, 1u), v);
        current[v] = load_detection(EntryIndex, v);
        // The previous position in the current frame's image rectangle
        // (they differ only for double-wide views).
        moved[v] = current[v].position -
            (previous[v].position - Mappings[v].SourceRect.xy + Mappings[v].TargetRect.xy);
        // Foveated layers, round 4: the previous position in the current
        // frame's image by its tangent (a gaze move is not a cursor move).
        [branch] if (foveated_focus_flag() && v < views) {
            moved[v] = current[v].position - view_locked_to_target(previous[v].position, Mappings[v]);
        }
    }
    Detection weak = current[0];
    for (uint view = 0; view < views && reason == kReasonNone; ++view) {
        uint a = judge_detection(previous[view]);
        uint b = judge_detection(current[view]);
        reason = a != kReasonNone ? a : b;
        if (a != kReasonNone) {
            weak = previous[view];
        } else {
            weak = current[view];
        }
    }
    if (TrackIndex >= 2u) {
        reason = kReasonNotFound;
    }
    float limit = 0.3 * float(Width);
    if (reason == kReasonNone) {
        for (uint view2 = 0; view2 < views; ++view2) {
            float distance = length(moved[view2]);
            // View-locked: it moves only with the mouse. Still mouse, moving
            // match: not the cursor.
            bool still_mouse = (Flags & 4u) != 0u && all(MouseDelta == float2(0.0, 0.0));
            if (distance > limit || (still_mouse && distance > 4.0)) {
                reason = kReasonJump;
            }
            // DCS Control (0042): a moving mouse, a match that does not move
            // with it: a HUD symbol, not the cursor. On an axis whose gain is
            // learned, the match moves MouseDelta x gain, within max(8 px,
            // 35%); before that, the same way as the mouse wherever it moved
            // 3 px or more. A gain that keeps refusing a match that moves the
            // mouse's way (another cursor, another scale) is forgotten after
            // 16 such pairs in a row and learned again.
            if ((Flags & 4u) != 0u) {
                uint learn = kLearnBase + view2 * 8u;
                bool known = CursorState[learn + 2u] != 0u;
                bool gain_refused = false;
                bool direction_refused = false;
                [unroll] for (uint axis = 0; axis < 2u; ++axis) {
                    float mouse = MouseDelta[axis];
                    float image = moved[view2][axis];
                    float gain = asfloat(CursorState[learn + axis]);
                    bool against = abs(mouse) >= 3.0 && image * sign(mouse) <= 0.0;
                    direction_refused = direction_refused || against;
                    if (known && gain > 0.0) {
                        float expected = mouse * gain;
                        gain_refused = gain_refused ||
                            abs(image - expected) > max(8.0, 0.35 * abs(expected));
                    }
                }
                if (direction_refused || gain_refused) {
                    reason = kReasonJump;
                }
                if (gain_refused && !direction_refused) {
                    uint refusals = CursorState[learn + 3u] + 1u;
                    if (refusals >= 16u) {
                        CursorState[learn] = 0u;
                        CursorState[learn + 1u] = 0u;
                        CursorState[learn + 2u] = 0u;
                        refusals = 0u;
                    }
                    CursorState[learn + 3u] = refusals;
                }
            }
        }
    }
    if (reason == kReasonNone && views == 2u) {
        // Both eyes see the same sprite: the same template at about the same
        // size, at a plausible offset, moving by the same amount.
        float dy = current[1].position.y - Mappings[1].TargetRect.y -
            (current[0].position.y - Mappings[0].TargetRect.y);
        float dx = current[1].position.x - Mappings[1].TargetRect.x -
            (current[0].position.x - Mappings[0].TargetRect.x);
        float scale_ratio = kScales[current[1].scale_index] / kScales[current[0].scale_index];
        bool stereo_known = CursorState[kStereoBase + 1u] != 0u;
        float vertical_tolerance = stereo_known
            ? 4.0 + 0.01 * float(Height)
            : 0.06 * float(Height);
        float expected_dy = stereo_known ? asfloat(CursorState[kStereoBase]) : 0.0;
        if (current[0].template_index != current[1].template_index ||
            previous[0].template_index != previous[1].template_index ||
            scale_ratio < 0.75 || scale_ratio > 1.34 ||
            abs(dy - expected_dy) > vertical_tolerance ||
            abs(dx) > 0.3 * float(Width)) {
            reason = kReasonStereo;
        } else {
            float disagreement = length(moved[1] - moved[0]);
            if (disagreement > 3.0 + 0.15 * max(length(moved[0]), length(moved[1]))) {
                reason = kReasonJump;
            }
        }
    }

    CursorState[kStatsBase + kStatPairs] += 1u;
    for (uint view3 = 0; view3 < 2u; ++view3) {
        uint record = kCompositeBase + view3 * 16u;
        bool draw = reason == kReasonNone && view3 < views;
        CursorState[record + 0u] = draw ? 1u : 0u;
        CursorState[record + 1u] = asuint(previous[view3].position.x);
        CursorState[record + 2u] = asuint(previous[view3].position.y);
        CursorState[record + 3u] = asuint(current[view3].position.x);
        CursorState[record + 4u] = asuint(current[view3].position.y);
        CursorState[record + 5u] = min(previous[view3].template_index, kMaxTemplates - 1u);
        CursorState[record + 6u] = min(current[view3].template_index, kMaxTemplates - 1u);
        CursorState[record + 7u] = asuint(kScales[previous[view3].scale_index]);
        CursorState[record + 8u] = asuint(kScales[current[view3].scale_index]);
    }
    // Foveated layers, round 4: the same record as tangents, for the
    // periphery layer (CursorImportCS): each frame's template box by its
    // top-left and bottom-right corners on the z = -1 plane.
    [branch] if (foveated_focus_flag()) {
        for (uint view5 = 0; view5 < 2u; ++view5) {
            uint angular = kAngularBase + view5 * 16u;
            bool draw = reason == kReasonNone && view5 < views;
            float2 previous_low = float2(0.0, 0.0);
            float2 previous_high = float2(0.0, 0.0);
            float2 current_low = float2(0.0, 0.0);
            float2 current_high = float2(0.0, 0.0);
            if (draw) {
                CameraMapping mapping = Mappings[view5];
                float previous_side = float(kTemplateSize) * kScales[previous[view5].scale_index];
                float current_side = float(kTemplateSize) * kScales[current[view5].scale_index];
                previous_low = cursor_tangent(
                    previous[view5].position, mapping.SourceRect, mapping.SourceTangents);
                previous_high = cursor_tangent(
                    previous[view5].position + previous_side, mapping.SourceRect, mapping.SourceTangents);
                current_low = cursor_tangent(
                    current[view5].position, mapping.TargetRect, mapping.TargetTangents);
                current_high = cursor_tangent(
                    current[view5].position + current_side, mapping.TargetRect, mapping.TargetTangents);
            }
            CursorState[angular + 0u] = draw ? 1u : 0u;
            CursorState[angular + 1u] = asuint(previous_low.x);
            CursorState[angular + 2u] = asuint(previous_low.y);
            CursorState[angular + 3u] = asuint(previous_high.x);
            CursorState[angular + 4u] = asuint(previous_high.y);
            CursorState[angular + 5u] = asuint(current_low.x);
            CursorState[angular + 6u] = asuint(current_low.y);
            CursorState[angular + 7u] = asuint(current_high.x);
            CursorState[angular + 8u] = asuint(current_high.y);
            CursorState[angular + 9u] = min(previous[view5].template_index, kMaxTemplates - 1u);
            CursorState[angular + 10u] = min(current[view5].template_index, kMaxTemplates - 1u);
        }
    }
    if (reason == kReasonNone) {
        CursorState[kStatsBase + kStatDrawn] += 1u;
        // Learn the mouse-to-image gain (for the next tracking window) and
        // the eyes' vertical offset (for the stereo test).
        for (uint view4 = 0; view4 < views; ++view4) {
            uint learn = kLearnBase + view4 * 8u;
            bool known = CursorState[learn + 2u] != 0u;
            CursorState[learn + 3u] = 0u; // DCS Control (0042): the gain's refusals in a row
            float2 gain = float2(asfloat(CursorState[learn]), asfloat(CursorState[learn + 1u]));
            if ((Flags & 4u) != 0u) {
                [unroll] for (uint axis = 0; axis < 2u; ++axis) {
                    float mouse = MouseDelta[axis];
                    float image = moved[view4][axis];
                    if (abs(mouse) >= 3.0 && abs(image) >= 2.0 && sign(mouse) == sign(image)) {
                        float sample_gain = clamp(image / mouse, 0.05, 20.0);
                        gain[axis] = known && gain[axis] > 0.0 ? lerp(gain[axis], sample_gain, 0.3) : sample_gain;
                        CursorState[learn + 2u] = 1u;
                    }
                }
            }
            CursorState[learn] = asuint(gain.x);
            CursorState[learn + 1u] = asuint(gain.y);
        }
        if (views == 2u) {
            float dy = current[1].position.y - Mappings[1].TargetRect.y -
                (current[0].position.y - Mappings[0].TargetRect.y);
            bool stereo_known = CursorState[kStereoBase + 1u] != 0u;
            float learned = stereo_known ? lerp(asfloat(CursorState[kStereoBase]), dy, 0.2) : dy;
            CursorState[kStereoBase] = asuint(learned);
            CursorState[kStereoBase + 1u] = 1u;
        }
    } else {
        uint counter = kStatNotFound;
        if (reason == kReasonBusy) {
            counter = kStatBusy;
        } else if (reason == kReasonScore) {
            counter = kStatScore;
            CursorState[kStatsBase + kStatScoreSum] += uint(saturate(weak.score) * 1000.0);
            CursorState[kStatsBase + kStatScaleSum] += weak.scale_index;
            CursorState[kStatsBase + kStatLastWeak] = min(weak.template_index, 255u) |
                (weak.scale_index << 8) | (uint(saturate(weak.score) * 255.0) << 16) |
                (uint(saturate(weak.second) * 255.0) << 24);
        } else if (reason == kReasonMargin) {
            counter = kStatMargin;
            CursorState[kStatsBase + kStatLastWeak] = min(weak.template_index, 255u) |
                (weak.scale_index << 8) | (uint(saturate(weak.score) * 255.0) << 16) |
                (uint(saturate(weak.second) * 255.0) << 24);
        } else if (reason == kReasonStereo) {
            counter = kStatStereo;
        } else if (reason == kReasonJump) {
            counter = kStatJump;
        }
        CursorState[kStatsBase + counter] += 1u;
    }
}

// DCS VR Control (0011): a diagnostic capture of what the detection sees, a
// few times a flight while the mouse moves (D3D12SmoothCursorOptions::
// capture_directory). Written into the buffer bound as CursorCandidates for
// this dispatch alone: a header, then two 384x384 crops of the first view
// around each frame's detection (previous, then current; the other frame's
// place, or the view's centre, where a frame found nothing), then the first
// view of the current frame at an eighth of its size. RGBA8, red in the low
// byte, as the image's bytes (sRGB-encoded again where read linear).
static const uint kCaptureHeaderWords = 64;
static const uint kCaptureCrop = 384;
static const uint kCaptureOverviewMax = 720;
static const uint kCaptureOverviewStep = 8;

float linear_to_srgb(float value) {
    value = saturate(value);
    return value <= 0.0031308 ? value * 12.92 : 1.055 * pow(value, 1.0 / 2.4) - 0.055;
}

uint pack_capture(float4 colour) {
    float3 c = colour.rgb;
    if ((Flags & 1u) != 0u) {
        c = float3(linear_to_srgb(c.r), linear_to_srgb(c.g), linear_to_srgb(c.b));
    }
    uint3 bytes = uint3(saturate(c) * 255.0 + 0.5);
    return bytes.r | (bytes.g << 8) | (bytes.b << 16) | 0xff000000u;
}

// The centre of a frame's detection box in its own image, or false.
bool capture_centre(uint ring, out float2 centre) {
    uint entry = entry_base(ring, 0u);
    uint status = CursorState[entry + kEntryStatus];
    float scale = kScales[min(CursorState[entry + kEntryScale], kScaleCount - 1u)];
    centre = float2(float(asint(CursorState[entry + kEntryX])), float(asint(CursorState[entry + kEntryY]))) +
        0.5 * float(kTemplateSize) * scale;
    return status == kStatusFound;
}

[numthreads(8, 8, 1)]
void CursorCaptureCS(uint3 id : SV_DispatchThreadID) {
    uint slice = view_slice(0u);
    float4 target_rect = Mappings[0].TargetRect;
    float4 source_rect = Mappings[0].SourceRect;
    uint overview_width = min(uint(target_rect.z) / kCaptureOverviewStep, kCaptureOverviewMax);
    uint overview_height = min(uint(target_rect.w) / kCaptureOverviewStep, kCaptureOverviewMax);
    float2 previous_centre;
    float2 current_centre;
    bool previous_found = TrackIndex < 2u && capture_centre(TrackIndex, previous_centre);
    bool current_found = capture_centre(EntryIndex, current_centre);
    if (!previous_found) {
        previous_centre = current_found
            ? current_centre - target_rect.xy + source_rect.xy
            : source_rect.xy + 0.5 * source_rect.zw;
    }
    if (!current_found) {
        current_centre = previous_found
            ? previous_centre - source_rect.xy + target_rect.xy
            : target_rect.xy + 0.5 * target_rect.zw;
    }
    if (all(id == uint3(0, 0, 0))) {
        CursorCandidates[0] = 0x43535243u; // "CRSC"
        CursorCandidates[1] = kCaptureCrop;
        CursorCandidates[2] = overview_width | (overview_height << 16);
        CursorCandidates[3] = kCaptureOverviewStep;
        CursorCandidates[4] = Width | (Height << 16);
        CursorCandidates[5] = Flags;
        CursorCandidates[6] = asuint(MouseDelta.x);
        CursorCandidates[7] = asuint(MouseDelta.y);
        CursorCandidates[8] = asuint(previous_centre.x);
        CursorCandidates[9] = asuint(previous_centre.y);
        CursorCandidates[10] = asuint(current_centre.x);
        CursorCandidates[11] = asuint(current_centre.y);
        // Both frames' first-view entries as the detection left them.
        for (uint word = 0; word < 16u; ++word) {
            CursorCandidates[16u + word] = TrackIndex < 2u ? CursorState[entry_base(TrackIndex, 0u) + word] : 0u;
            CursorCandidates[32u + word] = CursorState[entry_base(EntryIndex, 0u) + word];
        }
        CursorCandidates[48] = asuint(target_rect.x);
        CursorCandidates[49] = asuint(target_rect.y);
        CursorCandidates[50] = asuint(target_rect.z);
        CursorCandidates[51] = asuint(target_rect.w);
    }
    uint base = kCaptureHeaderWords;
    if (id.z < 2u) {
        if (id.x >= kCaptureCrop || id.y >= kCaptureCrop) {
            return;
        }
        bool previous = id.z == 0u;
        float2 centre = previous ? previous_centre : current_centre;
        int2 pixel = int2(floor(centre)) - int2(kCaptureCrop / 2u, kCaptureCrop / 2u) + int2(id.xy);
        bool inside = all(pixel >= int2(0, 0)) && pixel.x < int(Width) && pixel.y < int(Height);
        float4 colour = inside
            ? (previous ? PreviousFrame.Load(int4(pixel, int(slice), 0)) : CurrentFrame.Load(int4(pixel, int(slice), 0)))
            : float4(0.0, 0.0, 0.0, 1.0);
        CursorCandidates[base + id.z * kCaptureCrop * kCaptureCrop + id.y * kCaptureCrop + id.x] = pack_capture(colour);
    } else {
        if (id.x >= overview_width || id.y >= overview_height) {
            return;
        }
        int2 pixel = int2(target_rect.xy) + int2(id.xy) * int(kCaptureOverviewStep);
        float4 colour = CurrentFrame.Load(int4(pixel, int(slice), 0));
        CursorCandidates[base + 2u * kCaptureCrop * kCaptureCrop + id.y * kCaptureOverviewMax + id.x] = pack_capture(colour);
    }
}

// Foveated layers, round 4: the periphery layer's synthesizer runs no
// detection (a 2-degree cursor is about 12 pixels of its image). It runs this
// instead, one thread per view: the focus layer's gate record for the same
// pair, as tangents (kAngularBase of the FOCUS synthesizer's state buffer,
// bound here in the templates' place, t2), turned into this image's pixels by
// this image's own tangents and rectangles and written where the gate writes
// its record (kCompositeBase), which the composition's cursor pass reads. Both
// layers of an eye share one pose, so the conversion is exact: the same
// tangent, hence the same angle, on both layers; and one gate decides for
// both. The scale is the box's width in this image's pixels over the
// template's 32 texels (the two axes agree to a part in a thousand).
// EntryIndex: the view written; TrackIndex: the view of the focus record.
[numthreads(1, 1, 1)]
void CursorImportCS() {
    uint view = min(EntryIndex, 1u);
    uint angular = kAngularBase + min(TrackIndex, 1u) * 16u;
    CameraMapping mapping = Mappings[view];
    bool draw = CursorTemplates[angular] != 0u;
    float2 previous_low = cursor_position(
        float2(asfloat(CursorTemplates[angular + 1u]), asfloat(CursorTemplates[angular + 2u])),
        mapping.SourceRect, mapping.SourceTangents);
    float2 previous_high = cursor_position(
        float2(asfloat(CursorTemplates[angular + 3u]), asfloat(CursorTemplates[angular + 4u])),
        mapping.SourceRect, mapping.SourceTangents);
    float2 current_low = cursor_position(
        float2(asfloat(CursorTemplates[angular + 5u]), asfloat(CursorTemplates[angular + 6u])),
        mapping.TargetRect, mapping.TargetTangents);
    float2 current_high = cursor_position(
        float2(asfloat(CursorTemplates[angular + 7u]), asfloat(CursorTemplates[angular + 8u])),
        mapping.TargetRect, mapping.TargetTangents);
    float previous_scale = (previous_high.x - previous_low.x) / float(kTemplateSize);
    float current_scale = (current_high.x - current_low.x) / float(kTemplateSize);
    // (A comparison with a NaN is false: a record that does not convert is
    // not drawn.)
    draw = draw && previous_scale > 0.0 && previous_scale < 64.0 &&
        current_scale > 0.0 && current_scale < 64.0;
    uint record = kCompositeBase + view * 16u;
    CursorState[record + 0u] = draw ? 1u : 0u;
    CursorState[record + 1u] = draw ? asuint(previous_low.x) : 0u;
    CursorState[record + 2u] = draw ? asuint(previous_low.y) : 0u;
    CursorState[record + 3u] = draw ? asuint(current_low.x) : 0u;
    CursorState[record + 4u] = draw ? asuint(current_low.y) : 0u;
    CursorState[record + 5u] = min(CursorTemplates[angular + 9u], kMaxTemplates - 1u);
    CursorState[record + 6u] = min(CursorTemplates[angular + 10u], kMaxTemplates - 1u);
    CursorState[record + 7u] = draw ? asuint(previous_scale) : 0u;
    CursorState[record + 8u] = draw ? asuint(current_scale) : 0u;
}
