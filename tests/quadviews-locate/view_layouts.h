// The view layouts the bundled Quad Views is tested with: what a headset's runtime can hand each eye. Tangents of the
// left eye's view edges (left, right, up, down); the right eye is mirrored unless it is given. Sizes follow the tangents.
// Used by qv_locate_test (every layout), qv_frame_test and depthwarp_test (some).
#pragma once
#include <cmath>

namespace layouts {
    struct Tangents {
        double left, right, up, down;
    };
    struct Layout {
        const wchar_t* name;
        const char* what;
        Tangents eye[2];
        double pixels;      // per unit of tangent
        double cant = 0;    // each eye turned outward, degrees
        double ipd = 65.5;  // mm
        bool even = false;  // both eyes mirrored, no cant
    };
    constexpr Tangents Mirrored(Tangents t) { return {-t.right, -t.left, t.up, t.down}; }
    constexpr Tangents Super{-1.5293, 1.0324, 1.2648, -1.2648};
    constexpr Tangents Wide{-2.465, 1.045, 1.643, -1.643};
    constexpr Tangents Canted{-1.2, 1.1, 1.2, -1.2};
    constexpr Tangents Narrow{-0.62, 0.62, 0.55, -0.55};
    constexpr Layout All[] = {
        {L"a", "a headset with even eyes", {Super, Mirrored(Super)}, 2117.4, 0, 65.5, true},
        // The same with the eyes at one place: dcsvr_focus_distance (patch 0049) changes nothing here.
        {L"a-no-ipd", "even eyes at one place", {Super, Mirrored(Super)}, 2117.4, 0, 0, true},
        {L"b", "one eye wider (a lens offset on the left eye, GitHub #78)", {Wide, {-1.045, 2.2189, 1.643, -1.643}}, 1625},
        {L"b-right", "the same with the right eye the wider one", {{-2.2189, 1.045, 1.643, -1.643}, Mirrored(Wide)}, 1625},
        {L"c", "one eye's view moved up, the other's down", {{-1.5293, 1.0324, 1.3148, -1.2148}, {-1.0324, 1.5293, 1.2148, -1.3148}}, 2117.4},
        {L"c-heights", "one eye taller", {{-1.5293, 1.0324, 1.3648, -1.3648}, Mirrored(Super)}, 2117.4},
        {L"d", "one eye wider, and moved up", {{-2.465, 1.045, 1.693, -1.593}, {-1.045, 2.2189, 1.593, -1.693}}, 1625},
        {L"e", "every edge cropped by its own share", {{-1.0705, 0.9292, 0.8854, -1.1383}, {-0.6194, 1.3764, 1.1383, -0.7589}}, 2117.4},
        {L"f", "views turned 5 degrees outward", {Canted, Mirrored(Canted)}, 1800, 5},
        {L"f-uneven", "views turned outward, one eye wider and moved up", {{-1.4, 1.1, 1.25, -1.15}, {-1.1, 1.2, 1.15, -1.25}}, 1800, 5},
        {L"g", "a narrow view", {Narrow, Mirrored(Narrow)}, 2117.4, 0, 65.5, true},
    };
} // namespace layouts
