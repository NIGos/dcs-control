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

// What of the view is drawn. HeadMeshPS keeps a few percent of the pixels, and at every other one it reads the mask 27
// times to find that out: most of the pass's time. So the view is drawn in tiles, and a tile only where HeadMeshPS could
// keep one of its pixels. The same places are looked at here, for a whole tile at once. A tile too many costs time, one
// too few changes the image: whatever is not certain is drawn.
static const uint kHeadTileCells = 4u; // of the mask, a tile's side; head_mesh_pass.cpp counts the tiles by it
static const int kHeadScanCells = 400; // a box of more cells is not read

// The mask's cells that head_state can read for places from `low` to `high`: the first and the last.
int4 head_cells(float2 low, float2 high) {
    float4 rect = PreviousMappings[ViewIndex].TargetRect;
    float cell = float(4u << ((SynthesisFlags >> 6) & 3u));
    return int4(floor(clamp(float4(low, high) - rect.xyxy + 0.5, float4(0.0, 0.0, -cell, -cell), float4(rect.zw + cell, rect.zw)) / cell));
}

bool head_cells_many(int4 cells) {
    int2 count = max(cells.zw - cells.xy + 1, 0);
    return count.x * count.y > kHeadScanCells;
}

// Whether one of them holds geometry, four cells a read.
bool head_cells_hold(int4 cells) {
    float width, height, slices;
    CockpitMask.GetDimensions(width, height, slices);
    bool held = false;
    [loop] for (int y = cells.y; y <= cells.w && !held; y += 2) {
        [loop] for (int x = cells.x; x <= cells.z && !held; x += 2) {
            float3 corner = float3(float2(x + 1, y + 1) / float2(width, height), float(ViewIndex));
            held = any(CockpitMask.GatherBlue(LinearClamp, corner) <= -512.0);
        }
    }
    return held;
}

// A box of too many cells counts as one that holds some. Not with `||`, which reads it all the same: in a fast turn the
// whole mask, for each corner of a tile.
bool head_box_holds(float2 low, float2 high) {
    int4 cells = head_cells(low, high);
    bool held = head_cells_many(cells);
    [branch] if (!held) {
        held = head_cells_hold(cells);
    }
    return held;
}

// A tile by its four corner pixels: they, and HeadMeshPS's `drawn` and `previous` of each. Every place HeadMeshPS looks at
// is a mix of the three, and for a pixel of the tile it lies between those of the corners, but for the bend of the two
// projections. A corner's weight in one differs from its weight in the tile by at most the share by which the corners'
// depths differ, so `slack` holds the bend more than twice over, and a pixel more: for the rounding, and for the cells
// around, which HeadMeshPS looks at too and which begin a pixel beyond the tile.
struct HeadTile {
    float2 pixel[4];
    float2 drawn[4];
    float2 previous[4];
    float2 slack;
};

bool head_tile_holds(HeadTile tile, float3 mix) {
    float2 low = float2(1.0e9, 1.0e9), high = -low;
    [unroll] for (uint corner = 0; corner < 4; ++corner) {
        float2 place = tile.pixel[corner] * mix.x + tile.drawn[corner] * mix.y + tile.previous[corner] * mix.z;
        low = min(low, place);
        high = max(high, place);
    }
    return head_box_holds(low - tile.slack, high + tile.slack);
}

// Whether HeadMeshPS could keep a pixel from `first` to `last`.
bool head_tile_needed(float2 first, float2 last) {
    HeadTile tile;
    tile.pixel[0] = first;
    tile.pixel[1] = float2(last.x, first.y);
    tile.pixel[2] = float2(first.x, last.y);
    tile.pixel[3] = last;
    // All the places in one box, and what the two projections spread over the tile.
    float2 low = first, high = last;
    float4 spread_low = 1.0e9, spread_high = -1.0e9;
    float2 nearest = 1.0e9, furthest = 0.0;
    uint corner;
    [unroll] for (corner = 0; corner < 4; ++corner) {
        float2 pixel = tile.pixel[corner];
        float3 ray = head_ray(pixel);
        float3 display = rotate_by_quaternion(float4(GameMotionScale, GameMotionJitterDelta), ray);
        float3 before = rotate_by_quaternion(float4(-GameMotionRect.xyz, GameMotionRect.w),
            rotate_by_quaternion(PreviousMappings[ViewIndex].TargetToSourceRotation, ray));
        float2 drawn = head_pixel(display), previous = head_pixel(before);
        float2 beyond = (previous - pixel) * (5.0 / 6.0);
        tile.drawn[corner] = drawn;
        tile.previous[corner] = previous;
        low = min(low, min(drawn, min(pixel - beyond, previous + beyond)));
        high = max(high, max(drawn, max(pixel - beyond, previous + beyond)));
        spread_low = min(spread_low, float4(drawn, previous));
        spread_high = max(spread_high, float4(drawn, previous));
        nearest = min(nearest, -float2(display.z, before.z));
        furthest = max(furthest, -float2(display.z, before.z));
    }
    float4 bend = (furthest - nearest).xxyy / nearest.xxyy * (spread_high - spread_low);
    tile.slack = bend.xy + bend.zw + 1.0;
    // Beside or behind the head, or bent beyond measure: not certain.
    bool needed = !(all(nearest > 1.0e-2) && all(tile.slack < 1.0e4));
    [branch] if (!needed) {
        int4 cells = head_cells(low - tile.slack, high + tile.slack);
        [branch] if (!head_cells_many(cells)) {
            needed = head_cells_hold(cells);
        } else { // a fast turn: the places are far apart, each by itself (not with `||`, which reads all four)
            [loop] for (uint part = 0; part < 6 && !needed; ++part) {
                float way = float(part) / 6.0;
                needed = head_tile_holds(tile, float3(way, 1.0 - way, 0.0));
                [branch] if (!needed && part != 0u) {
                    needed = head_tile_holds(tile, float3(0.0, 1.0 - way, way));
                }
                [branch] if (!needed) {
                    needed = head_tile_holds(tile, float3(1.0 + way, 0.0, -way));
                }
                [branch] if (!needed) {
                    needed = head_tile_holds(tile, float3(-way, 0.0, 1.0 + way));
                }
            }
        }
    }
    return needed;
}

// A tile an instance, a strip of two triangles; the corners of one that is left out are all at one point outside the view.
FullscreenVertex HeadMeshTilesVS(uint corner : SV_VertexID, uint index : SV_InstanceID) {
    float4 rect = PreviousMappings[ViewIndex].TargetRect;
    uint side = (4u << ((SynthesisFlags >> 6) & 3u)) * kHeadTileCells;
    uint columns = (uint(rect.z) + side - 1u) / side;
    float2 low = float2(uint2(index % columns, index / columns) * side);
    float2 high = min(low + float(side), rect.zw);
    FullscreenVertex output;
    output.position = float4(2.0, 2.0, 0.0, 1.0);
    [branch] if (head_tile_needed(rect.xy + low, rect.xy + high - 1.0)) {
        float2 at = float2((corner & 1u) != 0u ? high.x : low.x, (corner & 2u) != 0u ? high.y : low.y) / rect.zw;
        output.position = float4(at.x * 2.0 - 1.0, 1.0 - at.y * 2.0, 0.0, 1.0);
    }
    return output;
}
#endif
