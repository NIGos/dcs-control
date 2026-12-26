// The built Quad Views DLL between this program and a pretend runtime (no loader, no headset, a WARP device):
// - xrLocateViews for four views, with a valid view pose and without one. The runtime may answer success with neither the
//   position nor the orientation valid (tracking lost); the focus views must then still be filled (patch 0045).
// - Where the focus lies for every view layout of view_layouts.h: fixed, moved by the offsets, following a tracked gaze, a
//   lost one and the head. Both eyes' focus must be of one size, whatever each eye's view, and lie
//   where dcsvr_focus_distance says (patches 0049-0051): at 1 both on the point one metre along the gaze, at 0 on one
//   direction, at -1 outward of it by the eye's place, the same angle in both eyes. Each run starts with one of them (or
//   without the key) and goes to the next in flight. What is expected is worked out here on its own, in tangents, not
//   with the layer's code.
// - The same after the runtime has changed the eyes' views: a session begun with one layout's, then the other's from one
//   frame to the next, or in a new session (patch 0055).
// - A gaze pose the tracker calls valid that is not a pose is a frame without gaze, and a session that begins while
//   nothing is tracked begins (patch 0055).
// Usage: qv_locate_test <layer.dll> <empty folder for the layer's log>    everything, each layout and setting in a
//                                                                         process of its own, eight at a time
//        qv_locate_test <layer.dll> <folder> <layout> <setting> <distance> [flight|session <layout before>]
//                                                                         one of them (dcsvr_focus_distance at its
//                                                                         start; none: without the key)
#include "pretend_runtime.h"
#include "dcsvr_gaze.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <thread>
#include <vector>

namespace {
    bool FovInside(const XrFovf& f, const XrFovf& eye) {
        return std::isfinite(f.angleLeft) && std::isfinite(f.angleRight) && std::isfinite(f.angleUp) && std::isfinite(f.angleDown) &&
               f.angleLeft < f.angleRight && f.angleDown < f.angleUp && f.angleLeft >= eye.angleLeft - 1e-4f &&
               f.angleRight <= eye.angleRight + 1e-4f && f.angleUp <= eye.angleUp + 1e-4f && f.angleDown >= eye.angleDown - 1e-4f;
    }

    // ---- What is expected, in double and in tangents -------------------------------------------------------------
    struct Dir {
        double x, y, z;
    };
    struct Point {
        double x, y;
    };
    struct Box {
        double left, right, down, up;
        Point Centre() const { return {(left + right) / 2, (down + up) / 2}; }
        Point Size() const { return {right - left, up - down}; }
    };
    constexpr double Degrees = 57.29577951308232;
    constexpr double Tolerance = 2e-4;  // of a tangent: 0.01 degrees

    Box ViewOf(const XrFovf& f) {
        return {std::tan(double(f.angleLeft)), std::tan(double(f.angleRight)), std::tan(double(f.angleDown)), std::tan(double(f.angleUp))};
    }
    Dir TurnBy(const XrQuaternionf& r, Dir v) {
        const double x = r.x, y = r.y, z = r.z, w = r.w;
        const Dir t{2 * (y * v.z - z * v.y), 2 * (z * v.x - x * v.z), 2 * (x * v.y - y * v.x)};
        return {v.x + w * t.x + y * t.z - z * t.y, v.y + w * t.y + z * t.x - x * t.z, v.z + w * t.z + x * t.y - y * t.x};
    }
    // A direction in the head's frame, as a point of an eye's view (tangents), and back.
    Point InEye(int eye, Dir d) {
        const XrQuaternionf q = g_eyes.inHead[eye].orientation;
        const Dir v = TurnBy({-q.x, -q.y, -q.z, q.w}, d);
        return {v.x / -v.z, v.y / -v.z};
    }
    Dir InHead(int eye, Point p) { return TurnBy(g_eyes.inHead[eye].orientation, {p.x, p.y, -1}); }
    double Between(Dir a, Dir b) {
        const Dir c{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
        return Degrees * std::atan2(std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z), a.x * b.x + a.y * b.y + a.z * b.z);
    }
    // Degrees to the right and up, each on its own axis (as the tracked gaze and the head's focus are given here).
    Dir Toward(double right, double up) { return {std::tan(right / Degrees), std::tan(up / Degrees), -1}; }

    // Half the mean of the two eyes' views: the one unit of the focus's size and offsets for both.
    Point Unit() {
        const Point l = ViewOf(g_eyes.fov[0]).Size(), r = ViewOf(g_eyes.fov[1]).Size();
        return {(l.x + r.x) / 4, (l.y + r.y) / 4};
    }
    // Cut at the view's edges, and never less than half a percent of the view (Quad Views' own floor: a gaze out of the
    // view leaves a sliver on its edge).
    constexpr double Sliver = 0.005;
    Box Around(int eye, Point centre, Point half) {
        const Box v = ViewOf(g_eyes.fov[eye]);
        const auto cut = [](double c, double h, double low, double high, double& from, double& to) {
            from = std::min(std::max(c - h, low), high);
            to = std::min(std::max(c + h, low), high);
            const double middle = (from + to) / 2, least = std::max(to - from, Sliver * (high - low)) / 2;
            from = middle - least;
            to = middle + least;
        };
        Box b;
        cut(centre.x, half.x, v.left, v.right, b.left, b.right);
        cut(centre.y, half.y, v.down, v.up, b.down, b.up);
        return b;
    }

    // ---- One layout with one setting -----------------------------------------------------------------------------
    struct Setting {
        const wchar_t* name;
        const char* keys;
        bool tracked;
        double fixedX[2], fixedY;  // outward per eye, up
        double focusX[2], focusY;
        double easeMs;
        double headGain;
        bool steady = false;  // the gaze filter is on: one gaze held, and the switch in flight
    };
#define SIZES "focus_multiplier=1.1\nperipheral_multiplier=0.32\nhorizontal_fixed_section=0.4\nvertical_fixed_section=0.36\n" \
              "horizontal_focus_section=0.3\nvertical_focus_section=0.26\nhorizontal_focus_widening_multiplier=0.5\n"         \
              "vertical_focus_widening_multiplier=0.2\nfocus_widening_deadzone=0.15\nturbo_mode=0\ndcsvr_gaze_deadzone=0\n"    \
              "dcsvr_saccade_widening=0\ndcsvr_gaze_glide_ms=0\n"
#define FIXED SIZES "force_no_eye_tracking=1\n"
#define OFFSETS "vertical_fixed_offset=-0.1\nhorizontal_fixed_offset=0.06\nvertical_focus_offset=-0.08\nhorizontal_focus_offset=0.05\n"
#define BOTH(x) "horizontal_fixed_offset=" x "\nhorizontal_focus_offset=" x "\n"
#define UP(y) "vertical_fixed_offset=" y "\nvertical_focus_offset=" y "\n"
    const Setting Settings[] = {
        {L"fixed", FIXED, false, {}, 0, {}, 0, 0, 0},
        {L"fixed-offset", FIXED OFFSETS, false, {0.06, 0.06}, -0.1, {}, 0, 0, 0},
        {L"fixed-right", FIXED OFFSETS "dcsvr_right_horizontal_offset=-0.03\n", false, {0.06, -0.03}, -0.1, {}, 0, 0, 0},
        {L"tracked", SIZES, true, {}, 0, {}, 0, 0, 0},
        {L"tracked-up", SIZES "vertical_focus_offset=-0.08\nvertical_fixed_offset=-0.1\ndcsvr_lost_ease_ms=300\n", true, {}, -0.1, {}, -0.08, 300, 0},
        {L"tracked-offset", SIZES OFFSETS "dcsvr_lost_ease_ms=300\n", true, {0.06, 0.06}, -0.1, {0.05, 0.05}, -0.08, 300, 0},
        {L"tracked-right", SIZES OFFSETS "dcsvr_lost_ease_ms=300\ndcsvr_right_horizontal_offset=-0.2\n", true, {0.06, -0.2}, -0.1, {0.05, -0.2}, -0.08, 300, 0},
        // As the app writes Pimax's focus position (ConfigurationWriters.QuadViews): eye tracked the fixed and the tracked
        // offset alike, a line worth 0 left out, the right eye's key only when it is not the left one's mirror. The key
        // counts by being there: also at 0 (the right eye centred) and without the other two (only the right eye moved).
        {L"fine-fixed", FIXED "horizontal_fixed_offset=-0.23\n", false, {-0.23, -0.23}, 0, {}, 0, 0, 0},
        {L"fine", SIZES BOTH("-0.23") UP("-0.1"), true, {-0.23, -0.23}, -0.1, {-0.23, -0.23}, -0.1, 0, 0},
        {L"right-zero-fixed", FIXED "horizontal_fixed_offset=-0.23\ndcsvr_right_horizontal_offset=0\n", false, {-0.23, 0}, 0, {}, 0, 0, 0},
        {L"right-zero", SIZES BOTH("-0.23") "dcsvr_right_horizontal_offset=0\ndcsvr_lost_ease_ms=300\n", true, {-0.23, 0}, 0, {-0.23, 0}, 0, 300, 0},
        {L"right-only-fixed", FIXED "dcsvr_right_horizontal_offset=0.12\n", false, {0, 0.12}, 0, {}, 0, 0, 0},
        {L"right-only", SIZES "dcsvr_right_horizontal_offset=0.12\ndcsvr_lost_ease_ms=300\n", true, {0, 0.12}, 0, {0, 0.12}, 0, 300, 0},
        {L"most", SIZES BOTH("-0.5") UP("0.5") "dcsvr_right_horizontal_offset=0.5\ndcsvr_lost_ease_ms=300\n", true, {-0.5, 0.5}, 0.5, {-0.5, 0.5}, 0.5, 300, 0},
        // More than the layer takes counts as the most it takes.
        {L"too-much", SIZES BOTH("-0.7") "dcsvr_right_horizontal_offset=0.9\n", true, {-0.5, 0.5}, 0, {-0.5, 0.5}, 0, 0, 0},
        {L"head", FIXED "vertical_fixed_offset=-0.1\ndcsvr_head_focus=1\ndcsvr_head_yaw_gain=0.5\ndcsvr_head_pitch_gain=0.5\n"
                        "dcsvr_head_yaw_deadzone=0\ndcsvr_head_pitch_deadzone=0\n", false, {}, -0.1, {}, 0, 0, 0.5},
        // A deadzone about as wide as the change moves the focus, the glide and the saccade lead.
        {L"filter", SIZES "dcsvr_gaze_deadzone=3\ndcsvr_gaze_glide_ms=100\ndcsvr_saccade_widening=1\n", true, {}, 0, {}, 0, 0, 0, true},
    };
    constexpr const wchar_t* Distances[] = {L"-1", L"0", L"1"};
    constexpr double FixedX = 0.4, FixedY = 0.36, FocusX = 0.3, FocusY = 0.26, WidenX = 0.5, WidenY = 0.2, Deadzone = 0.15, Density = 1.1;
    double Outward(int eye) { return eye ? 1 : -1; }

    void SetHead(double yawDeg, double pitchDeg) {
        const float y = float(std::sin(yawDeg / Degrees / 2)), yw = float(std::cos(yawDeg / Degrees / 2));
        const float p = float(std::sin(pitchDeg / Degrees / 2)), pw = float(std::cos(pitchDeg / Degrees / 2));
        g_head.orientation = Times({0, y, 0, yw}, {p, 0, 0, pw});
    }

    std::string ReadAll(const std::wstring& path) {
        std::ifstream f(path.c_str(), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), {});
    }
    // How many times `along`, from an eye's place, is `distance` metres from the middle of the head.
    double Reach(const XrVector3f& from, Dir along, double distance) {
        const double a = along.x * along.x + along.y * along.y + along.z * along.z, b = from.x * along.x + from.y * along.y + from.z * along.z;
        const double c = double(from.x) * from.x + double(from.y) * from.y + double(from.z) * from.z - distance * distance;
        return (-b + std::sqrt(b * b - a * c)) / a;
    }
    int Count(const std::string& text, const std::string& what) {
        int n = 0;
        for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) n++;
        return n;
    }

    int One(int argc, wchar_t** argv) {
        const layouts::Layout *layout = nullptr, *earlier = nullptr;
        const Setting* setting = nullptr;
        const bool inFlight = argc == 8 && !wcscmp(argv[6], L"flight"), anew = argc == 8 && !inFlight;
        for (const auto& l : layouts::All) {
            if (!wcscmp(l.name, argv[3])) layout = &l;
            if (argc == 8 && !wcscmp(l.name, argv[7])) earlier = &l;
        }
        Need(argc == 6 || earlier, "a known layout before");
        for (const Setting& s : Settings)
            if (!wcscmp(s.name, argv[4])) setting = &s;
        Need(layout && setting, "a known layout and setting");
        const bool bare = !wcscmp(argv[5], L"none");
        double distance = bare ? dcsvr::FocusDistanceDefault : wcstod(argv[5], nullptr);
        const std::wstring settingsFile = std::wstring(argv[2]) + L"\\settings.cfg";
        SetEnvironmentVariableW(L"LOCALAPPDATA", argv[2]);
        SetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", settingsFile.c_str());
        if (earlier) SetEyes(*earlier, earlier->pixels);
        else SetEyes(*layout, layout->pixels);
        g_tracker = setting->tracked;
        g_endFrame = [](XrSession, const XrFrameEndInfo*) -> XrResult { return XR_SUCCESS; };
        const Layer layer = StartLayer(argv[1]);
        GET(xrGetSystem);
        GET(xrEnumerateViewConfigurationViews);
        GET(xrCreateSession);
        GET(xrBeginSession);
        GET(xrLocateViews);
        GET(xrWaitFrame);
        GET(xrBeginFrame);
        GET(xrEndFrame);
        GET(xrDestroySession);
        XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO, nullptr, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
        XrSystemId system = 0;
        Need(xrGetSystem(layer.instance, &systemInfo, &system) == XR_SUCCESS, "xrGetSystem succeeds");
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Need(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, device.GetAddressOf(), nullptr, nullptr)),
             "a WARP device");
        XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR, nullptr, device.Get()};
        XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO, &binding, 0, system};
        XrSession session = XR_NULL_HANDLE;
        const auto beginSession = [&] {
            Need(xrCreateSession(layer.instance, &sessionInfo, &session) == XR_SUCCESS, "the session is created");
            XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO};
            Need(xrBeginSession(session, &begin) == XR_SUCCESS, "the quad views session begins");
        };
        XrTime time = 1'000'000'000;
        XrView located[4];
        const auto locate = [&](int ms) {
            time += ms * 1'000'000ll;
            XrViewLocateInfo info{XR_TYPE_VIEW_LOCATE_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO, time, BaseSpace};
            XrViewState state{XR_TYPE_VIEW_STATE};
            for (XrView& v : located) v = {XR_TYPE_VIEW};
            uint32_t count = 0;
            Need(xrLocateViews(session, &info, &state, 4, &count, located) == XR_SUCCESS && count == 4, "four views located");
            printf("fov");  // to the bit, to compare two builds of the layer
            for (int v = 2; v < 4; v++)
                for (int i = 0; i < 4; i++) {
                    uint32_t bits;
                    memcpy(&bits, reinterpret_cast<const float*>(&located[v].fov) + i, 4);
                    printf(" %08x", bits);
                }
            printf("\n");
        };
        if (earlier) {
            // Some frames of the views before, then the runtime has the others.
            beginSession();
            g_gazeValid = true;
            for (int i = 0; i < 3; i++) locate(11);
            g_gazeValid = false;
            if (anew) Need(xrDestroySession(session) == XR_SUCCESS, "the session is destroyed");
            SetEyes(*layout, layout->pixels);
        }
        const Point unit = Unit();
        // The eyes' places at the session's start. At -1 their metres count as shares of half the view.
        const XrVector3f place[2] = {g_eyes.inHead[0].position, g_eyes.inHead[1].position};
        const auto shift = [&](int eye) { return distance < 0 ? Point{place[eye].x * unit.x, place[eye].y * unit.y} : Point{0, 0}; };
        // Where this eye's focus belongs for a gaze, before the settings' offsets.
        const auto seen = [&](int eye, Dir gaze) {
            if (distance > 0) {
                const double n = std::sqrt(gaze.x * gaze.x + gaze.y * gaze.y + gaze.z * gaze.z) / distance;
                return InEye(eye, {gaze.x / n - place[eye].x, gaze.y / n - place[eye].y, gaze.z / n - place[eye].z});
            }
            const Point p = InEye(eye, gaze), s = shift(eye);
            return Point{p.x + s.x, p.y + s.y};
        };

        uint32_t views = 0;
        XrViewConfigurationView config[4];
        for (auto& v : config) v = {XR_TYPE_VIEW_CONFIGURATION_VIEW};
        Need(xrEnumerateViewConfigurationViews(layer.instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO, 4, &views, config) == XR_SUCCESS &&
                 views == 4, "four views are offered");
        char text[400];
        {
            // The focus images: as many pixels per tangent as the layout has, for the focus's one size.
            const double w = 2 * unit.x * (setting->tracked ? FocusX : FixedX) * Density * layout->pixels;
            const double h = 2 * unit.y * (setting->tracked ? FocusY : FixedY) * Density * layout->pixels;
            snprintf(text, sizeof(text), "the focus images: %ux%u and %ux%u, expected %.0fx%.0f for both", config[2].recommendedImageRectWidth,
                     config[2].recommendedImageRectHeight, config[3].recommendedImageRectWidth, config[3].recommendedImageRectHeight, w, h);
            Check(config[2].recommendedImageRectWidth == config[3].recommendedImageRectWidth &&
                      config[2].recommendedImageRectHeight == config[3].recommendedImageRectHeight &&
                      std::fabs(config[2].recommendedImageRectWidth - w) < 3 && std::fabs(config[2].recommendedImageRectHeight - h) < 3, text);
        }

        if (!inFlight) beginSession();
        const auto shown = [&](int eye) { return ViewOf(located[2 + eye].fov); };
        const auto expect = [&](const std::string& what, const Box (&wanted)[2]) {
            for (int e = 0; e < 2; e++) {
                const Box s = shown(e), w = wanted[e];
                const double off = std::max({std::fabs(s.left - w.left), std::fabs(s.right - w.right), std::fabs(s.down - w.down), std::fabs(s.up - w.up)});
                snprintf(text, sizeof(text), "%s, %s eye: focus %.4f %.4f %.4f %.4f, expected %.4f %.4f %.4f %.4f (left, right, down, up)", what.c_str(),
                         e ? "right" : "left", s.left, s.right, s.down, s.up, w.left, w.right, w.down, w.up);
                const Point whole = ViewOf(g_eyes.fov[e]).Size();
                const bool sliver = w.Size().x < 1.01 * Sliver * whole.x || w.Size().y < 1.01 * Sliver * whole.y;
                Check(off < Tolerance && (sliver || FovInside(located[2 + e].fov, g_eyes.fov[e])), text);
            }
        };
        // Both eyes' focus on one point in space (at 0 and -1: one direction, less the way outward), and of one size (views in
        // one plane). In views turned outward "up"
        // leans a little differently in each: an upward offset puts them up to 0.2 degrees apart.
        const double lean = layout->cant != 0 && setting->fixedY != 0 ? 0.2 : 0.02;
        const auto together = [&](const std::string& what, double degrees) {
            const Box l = shown(0), r = shown(1);
            const Point cl = l.Centre(), cr = r.Centre(), sl = shift(0), sr = shift(1);
            Dir toLeft = InHead(0, {cl.x - sl.x, cl.y - sl.y}), toRight = InHead(1, {cr.x - sr.x, cr.y - sr.y});
            if (distance > 0) {
                // From the right eye to the point the left eye's focus lies on, as far away as the layer was told.
                const double k = Reach(place[0], toLeft, distance);
                toLeft = {place[0].x + toLeft.x * k - place[1].x, place[0].y + toLeft.y * k - place[1].y, place[0].z + toLeft.z * k - place[1].z};
            }
            const double apart = Between(toLeft, toRight);
            snprintf(text, sizeof(text), "%s: the two eyes' focus centres are %.3f degrees apart", what.c_str(), apart);
            // At a distance an upward offset, added after the aim, lifts the crossing of the two lines off that distance.
            Check(apart < (distance > 0 && setting->fixedY != 0 ? 0.3 : degrees), text);
            if (layout->cant == 0) {
                snprintf(text, sizeof(text), "%s: focus sizes %.4f x %.4f and %.4f x %.4f", what.c_str(), l.Size().x, l.Size().y, r.Size().x, r.Size().y);
                // A near point to one side lies at a slightly other angle for each eye, so each widens a little differently.
                const double same = distance > 0 ? 3e-3 : Tolerance;
                Check(std::fabs(l.Size().x - r.Size().x) < same && std::fabs(l.Size().y - r.Size().y) < same, text);
            }
        };

        const Dir ahead{0, 0, -1};
        const auto offsetBy = [&](int eye, Point p, const double (&x)[2], double y) {
            return Point{p.x + Outward(eye) * x[eye] * unit.x, p.y + y * unit.y};
        };
        Box fixed[2];
        const auto placeFixed = [&] {
            for (int e = 0; e < 2; e++) fixed[e] = Around(e, offsetBy(e, seen(e, ahead), setting->fixedX, setting->fixedY), {FixedX * unit.x, FixedY * unit.y});
        };
        placeFixed();
        const bool sideways = setting->fixedX[0] != 0 || setting->fixedX[1] != 0;

        if (!setting->tracked && setting->headGain == 0) {
            locate(11);
            expect("fixed", fixed);
            if (!sideways) together("fixed", lean);
            // The lenses move 1 mm apart in the middle of the session: the focus stays.
            const XrFovf before[2] = {located[2].fov, located[3].fov};
            for (int e = 0; e < 2; e++) g_eyes.inHead[e].position.x += float(Outward(e) * 0.0005);
            locate(11);
            Check(!memcmp(before, &located[2].fov, sizeof(XrFovf)) && !memcmp(&before[1], &located[3].fov, sizeof(XrFovf)), "another eye distance: the same focus");
        }

        // The focus moves by its share of the head's turn, by the same angles across and up in both eyes' views, and stops at
        // the view's edge without shrinking.
        const auto turned = [&](const double (&turn)[2], Box (&wanted)[2]) {
            bool stopped = false;
            for (int e = 0; e < 2; e++) {
                const Box v = ViewOf(g_eyes.fov[e]);
                const Point rest = fixed[e].Centre(), half{fixed[e].Size().x / 2, fixed[e].Size().y / 2};
                const Point c{std::tan(std::atan(rest.x) + setting->headGain * turn[0] / Degrees),
                              std::tan(std::atan(rest.y) + setting->headGain * turn[1] / Degrees)};
                const Point k{std::min(std::max(c.x, v.left + half.x), v.right - half.x), std::min(std::max(c.y, v.down + half.y), v.up - half.y)};
                stopped = stopped || k.x != c.x || k.y != c.y;
                wanted[e] = {k.x - half.x, k.x + half.x, k.y - half.y, k.y + half.y};
            }
            return stopped;
        };
        const double turns[][2] = {{0, 0}, {20, 10}, {-24, -16}, {30, 0}, {0, 20}, {120, 0}, {-120, 60}, {16, -8}};
        if (setting->headGain != 0) {
            for (const auto& turn : turns) {
                SetHead(-turn[0], turn[1]);  // positive yaw is to the left
                locate(11);
                Box wanted[2];
                const bool stopped = turned(turn, wanted);
                snprintf(text, sizeof(text), "head %.0f right %.0f up", turn[0], turn[1]);
                const std::string what = text;
                expect(what, wanted);
                // In views turned outward half a degree apart at a 12 degree move. From two places a way apart (-1 and 1)
                // the same angle is not quite the same direction either: there only the places count.
                if (!stopped && distance == 0) together(what, layout->cant != 0 ? 0.6 : 0.02);
            }
        }

        const auto look = [&](Dir d) {
            // The rotation that turns -Z to the gaze.
            const double n = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), w = std::sqrt((1 - d.z / n) / 2);
            g_gaze.orientation = {float(d.y / n / (2 * w)), float(-d.x / n / (2 * w)), 0.f, float(w)};
        };
        const auto wantedAt = [&](Dir gaze, Box (&wanted)[2]) {
            bool cut = false;
            for (int e = 0; e < 2; e++) {
                const Point p = seen(e, gaze), rest = seen(e, ahead), c = offsetBy(e, p, setting->focusX, setting->focusY);
                // The widening counts the gaze's way across, not the sideways offset; the vertical offset it does count.
                const auto grown = [](double way) { return std::min(std::max(std::fabs(way) - Deadzone, 0.0), 1.0); };
                const Point half{FocusX * unit.x * (1 + WidenX * grown((p.x - rest.x) / unit.x)), FocusY * unit.y * (1 + WidenY * grown((c.y - rest.y) / unit.y))};
                wanted[e] = Around(e, c, half);
                cut = cut || std::fabs(wanted[e].Size().x - 2 * half.x) > 1e-9 || std::fabs(wanted[e].Size().y - 2 * half.y) > 1e-9;
            }
            return cut;
        };
        const Dir last = Toward(6, 5);  // the last gaze, well inside every view
        g_gazeValid = true;
        if (setting->tracked && !setting->steady) {
            using GazeFn = uint32_t (*)(int64_t, float*, float*);
            const auto exported = reinterpret_cast<GazeFn>(GetProcAddress(GetModuleHandleW(argv[1]), "DcsVr_QuadViewsGaze"));
            Need(exported, "the gaze export");
            const auto told = [&](const std::string& what, Dir gaze) {
                float in[2][3]{};
                const uint32_t flags = exported(time, in[0], in[1]);
                for (int e = 0; e < 2; e++) {
                    const double off = Between(TurnBy(g_eyes.inHead[e].orientation, {in[e][0], in[e][1], in[e][2]}), gaze);
                    snprintf(text, sizeof(text), "%s, %s eye: the exported gaze is %.4f degrees off, flags %u", what.c_str(), e ? "right" : "left", off, flags);
                    Check((flags & 3) == 3 && off < 0.01, text);
                }
            };
            const Dir gazes[] = {ahead, Toward(10, 0), Toward(0, -8), Toward(-10, 6), Toward(9, -14), Toward(-35, 5), Toward(35, 25), Toward(0, -32), last};
            for (const Dir& gaze : gazes) {
                look(gaze);
                locate(11);
                snprintf(text, sizeof(text), "gaze at %.2f %.2f", gaze.x, gaze.y);
                const std::string what = text;
                Box wanted[2];
                const bool cut = wantedAt(gaze, wanted);
                expect(what, wanted);
                if (!cut && !sideways) together(what, lean);
                told(what, gaze);
            }
            // Where the tracker says the eyes are: no part of where they look, but at -1 added to it as Quad Views does.
            g_gaze.position = {0.004f, 0.02f, -0.03f};
            locate(11);
            const double n = std::sqrt(last.x * last.x + last.y * last.y + 1);
            const Dir moved = distance >= 0 ? last : Dir{last.x / n - g_gaze.position.x, last.y / n - g_gaze.position.y, last.z / n - g_gaze.position.z};
            Box away[2];
            wantedAt(moved, away);
            expect("a gaze pose away from the head's centre", away);
            told("a gaze pose away from the head's centre", moved);
            const XrFovf before[2] = {located[2].fov, located[3].fov};
            for (int e = 0; e < 2; e++) g_eyes.inHead[e].position.x += float(Outward(e) * 0.0005);
            locate(11);
            Check(!memcmp(before, &located[2].fov, sizeof(XrFovf)) && !memcmp(&before[1], &located[3].fov, sizeof(XrFovf)), "another eye distance: the same focus");
            g_gaze.position = {};
            locate(11);
            // Called valid, but no pose: a frame without gaze, the focus stays where the last gaze was.
            const XrFovf held[2] = {located[2].fov, located[3].fov};
            const XrQuaternionf good = g_gaze.orientation;
            const float nan = std::numeric_limits<float>::quiet_NaN();
            for (const XrQuaternionf& none : {XrQuaternionf{nan, nan, nan, nan}, XrQuaternionf{0.f, 0.f, 0.f, 0.f}}) {
                g_gaze.orientation = none;
                locate(11);
                float in[2][3]{};
                const uint32_t flags = exported(time, in[0], in[1]);
                snprintf(text, sizeof(text), "a gaze pose that is none (%g): the focus of the last gaze, the exported gaze its (flags %u)", none.w, flags);
                Check(!memcmp(held, &located[2].fov, sizeof(XrFovf)) && !memcmp(&held[1], &located[3].fov, sizeof(XrFovf)) && (flags & 3) == 3, text);
            }
            g_gaze.orientation = good;
            // The gaze lost, past Quad Views' own 600 ms: eased to the fixed focus, or there at once.
            locate(11);
            g_gazeValid = false;
            Sleep(650);
            locate(11);
            int since = 0;
            for (const int ms : {0, 100, 100, 150}) {
                if (ms) locate(ms);
                since += ms;
                const double t = setting->easeMs > 0 ? std::min(since / setting->easeMs, 1.0) : 1, k = t * t * (3 - 2 * t);
                Box wanted[2];
                for (int e = 0; e < 2; e++) {
                    if (t >= 1) {
                        wanted[e] = fixed[e];
                        continue;
                    }
                    const Point from = offsetBy(e, seen(e, last), setting->focusX, setting->focusY), to = fixed[e].Centre();
                    const Point c{from.x + (to.x - from.x) * k, from.y + (to.y - from.y) * k}, rest = seen(e, ahead);
                    const auto grown = [](double way) { return std::min(std::max(std::fabs(way) - Deadzone, 0.0), 1.0); };
                    const double acrossX = (c.x - Outward(e) * setting->focusX[e] * unit.x - rest.x) / unit.x;
                    const double hx = FocusX * unit.x * (1 + WidenX * grown(acrossX)), hy = FocusY * unit.y * (1 + WidenY * grown((c.y - rest.y) / unit.y));
                    wanted[e] = Around(e, c, {hx + (FixedX * unit.x - hx) * k, hy + (FixedY * unit.y - hy) * k});
                }
                snprintf(text, sizeof(text), "gaze lost for %d ms", since);
                const std::string what = text;
                expect(what, wanted);
                if (!sideways) together(what, lean);
            }
            g_gazeValid = true;
        }

        // The key changed in flight: settings.cfg written anew, read at the end of a frame. From one frame to the next both
        // eyes' focus is at its other place, all the way, fixed, tracked or moved by the head.
        printf("change\n");
        look(last);
        for (int i = 0; i < 10; i++) locate(11);
        const auto now = [&](const std::string& what) {
            Box wanted[2] = {fixed[0], fixed[1]};
            if (setting->headGain != 0) turned(turns[std::size(turns) - 1], wanted);
            else if (setting->tracked) wantedAt(last, wanted);
            expect(what, wanted);
        };
        now("before the change");
        const double first = distance, next = distance < 0 ? 0 : distance == 0 ? 1 : -1;
        const auto number = [](const char* format, double a, double b) {
            char out[80];
            snprintf(out, sizeof(out), format, a, b);
            return std::string(out);
        };
        std::ofstream(settingsFile.c_str(), std::ios::binary) << setting->keys << number("dcsvr_focus_distance=%g\n# written anew %g\n", next, first);
        const XrFovf before[2] = {located[2].fov, located[3].fov};
        const std::wstring log = std::wstring(argv[2]) + L"\\Quad-Views-Foveated\\Quad-Views-Foveated.log";
        const std::string said = number("dcsvr_focus_distance %g -> %g", first, next);
        const bool moves = layout->ipd != 0;
        bool changed = false;
        for (int i = 0; i < 6000 && !changed; i++) {
            XrFrameState state{XR_TYPE_FRAME_STATE};
            Need(xrWaitFrame(session, nullptr, &state) == XR_SUCCESS && xrBeginFrame(session, nullptr) == XR_SUCCESS, "a frame begins");
            const XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO, nullptr, time, XR_ENVIRONMENT_BLEND_MODE_OPAQUE, 0, nullptr};
            Need(xrEndFrame(session, &end) == XR_SUCCESS, "a frame ends");
            Sleep(5);
            locate(11);
            changed = moves ? memcmp(before, &located[2].fov, sizeof(XrFovf)) != 0 : Count(ReadAll(log), said) != 0;
        }
        Check(changed, "the change is seen");
        distance = next;
        placeFixed();
        now("the frame after the change");
        if (!wcscmp(setting->name, L"tracked-up")) {
            // The fixed focus has moved too: it is where a lost gaze goes.
            g_gazeValid = false;
            Sleep(650);
            locate(11);
            locate(400);
            expect("the gaze lost after the change", fixed);
        }
        const std::string lines = ReadAll(log);
        const int places = earlier ? 2 : 1;  // the views' change too
        Check(Count(lines, "DCSVR focus place: ") == places && Count(lines, number("(dcsvr_focus_distance=%g)", first, 0)) == places && Count(lines, said) == 1,
              "the log names the place at the start and the change, each once");
        Check(Count(lines, "DCSVR eye views: ") == (earlier ? 1 : 0), "the log says once that the views are others, and only then");
        Check(!g_bothSpaces, "no frame's views are asked for in the head's frame too");
        if (!wcscmp(layout->name, L"a")) {
            const char* outward = first < 0 ? "2.4 degrees outward in the left eye, 2.4 in the right" : first > 0 ? "-1.9 degrees outward in the left eye, -1.9 in the right"
                                                                                                                  : "0.0 degrees outward in the left eye, 0.0 in the right";
            Check(Count(lines, outward) == 1, std::string("the log: ") + outward);
        }
        xrDestroySession(session);
        printf("done\n");
        return g_failed ? 1 : 0;
    }

    std::atomic<bool> g_begun{false};
    // ---- With and without a valid view pose (patch 0045), in this process; the session begins without one ----------
    void LostTracking(wchar_t** argv) {
        // The layer's log and user settings: in the test's own folder, never the user's.
        SetEnvironmentVariableW(L"LOCALAPPDATA", argv[2]);
        SetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", nullptr);
        g_waitFrame = [](XrSession, const XrFrameWaitInfo*, XrFrameState* state) -> XrResult {
            Sleep(11);
            return WaitFrame(XR_NULL_HANDLE, nullptr, state);
        };
        const Layer layer = StartLayer(argv[1]);
        const XrInstance instance = layer.instance;
        GET(xrGetSystem);
        GET(xrEnumerateViewConfigurationViews);
        GET(xrCreateSession);
        GET(xrBeginSession);
        GET(xrLocateViews);
        GET(xrDestroySession);
        XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO, nullptr, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
        XrSystemId system = 0;
        Need(xrGetSystem(instance, &systemInfo, &system) == XR_SUCCESS, "xrGetSystem succeeds");

        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Need(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                         device.GetAddressOf(), nullptr, nullptr)), "a WARP device");
        XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR, nullptr, device.Get()};
        XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO, &binding, 0, system};
        XrSession session = XR_NULL_HANDLE;
        Need(xrCreateSession(instance, &sessionInfo, &session) == XR_SUCCESS, "the session is created");
        XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO};
        // Nothing is tracked yet (patch 0055): the session begins all the same, within a minute.
        g_viewState = 0;
        std::thread([] {
            Sleep(60'000);
            if (g_begun) return;
            printf("FAILED: a session that begins while nothing is tracked never begins\n");
            fflush(stdout);
            TerminateProcess(GetCurrentProcess(), 1);
        }).detach();
        Need(xrBeginSession(session, &begin) == XR_SUCCESS, "the quad views session begins");
        g_begun = true;
        Check(true, "a session begins while nothing is tracked");

        XrFovf validFov[2]{};
        for (const bool valid : {true, false}) {
            g_viewState = valid ? XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT : 0;
            const std::string when = valid ? "valid view pose: " : "no valid view pose: ";
            XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO, valid ? 2000 : 3000, BaseSpace};
            XrViewState state{XR_TYPE_VIEW_STATE};
            const float nan = std::numeric_limits<float>::quiet_NaN();
            XrView views[4];
            for (XrView& view : views) view = {XR_TYPE_VIEW, nullptr, {{nan, nan, nan, nan}, {nan, nan, nan}}, {nan, nan, nan, nan}};
            uint32_t count = 0;
            Check(xrLocateViews(session, &locate, &state, 4, &count, views) == XR_SUCCESS && count == 4, when + "four views located");
            Check(state.viewStateFlags == g_viewState, when + "the runtime's state is passed on");
            for (uint32_t eye = 0; eye < 2; eye++) {
                const std::string which = when + (eye ? "right" : "left") + " focus view, ";
                const XrView& focus = views[2 + eye];
                const XrPosef pose = EyePose(eye);
                Check(!memcmp(&focus.pose, &pose, sizeof(XrPosef)), which + "its eye's pose");
                Check(FovInside(focus.fov, g_eyes.fov[eye]), which + "a field of view inside its eye's");
                if (valid) validFov[eye] = focus.fov;
                else Check(!memcmp(&focus.fov, &validFov[eye], sizeof(XrFovf)), which + "the fixed focus area");
            }
        }
        xrDestroySession(session);
    }

    std::string Narrow(const wchar_t* text) {
        char name[64]{};
        WideCharToMultiByte(CP_UTF8, 0, text, -1, name, sizeof(name), nullptr, nullptr);
        return name;
    }
    struct Run {
        std::string name;
        std::wstring output;
        HANDLE process = nullptr;
    };
    Run Start(wchar_t** argv, const layouts::Layout& layout, const Setting& setting, const wchar_t* distance, const wchar_t* change = nullptr,
              const wchar_t* before = nullptr) {
        const std::wstring own = std::wstring(argv[2]) + L"\\" + layout.name + L"-" + setting.name + L"-" + distance +
                                 (change ? std::wstring(L"-") + change + L"-" + before : L"");
        CreateDirectoryW(own.c_str(), nullptr);
        std::ofstream((own + L"\\settings.cfg").c_str(), std::ios::binary) << setting.keys << (*distance == L'n' ? "" : "dcsvr_focus_distance=" + Narrow(distance) + "\n");
        DeleteFileW((own + L"\\Quad-Views-Foveated\\Quad-Views-Foveated.log").c_str());
        Run run{Narrow(layout.name) + " (" + layout.what + "), " + Narrow(setting.name) + ", distance " + Narrow(distance) +
                    (change ? ", in " + std::string(*change == L's' ? "a new session" : "flight") + " after " + Narrow(before) : ""),
                own + L"\\checks.txt"};
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        const HANDLE file = CreateFileW(run.output.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, 0, nullptr);
        Need(file != INVALID_HANDLE_VALUE, "a file for a run's checks");
        wchar_t self[MAX_PATH]{};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::wstring command = L"\"" + std::wstring(self) + L"\" \"" + argv[1] + L"\" \"" + own + L"\" " + layout.name + L" " + setting.name + L" " + distance +
                               (change ? std::wstring(L" ") + change + L" " + before : L"");
        STARTUPINFOW start{sizeof(start)};
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdOutput = start.hStdError = file;
        PROCESS_INFORMATION process{};
        if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process)) {
            CloseHandle(process.hThread);
            run.process = process.hProcess;
        }
        CloseHandle(file);
        return run;
    }
    int g_checks = 0;
    void Finish(Run& run) {
        DWORD code = 1;
        if (run.process) {
            if (WaitForSingleObject(run.process, 120'000) == WAIT_OBJECT_0) GetExitCodeProcess(run.process, &code);
            else TerminateProcess(run.process, 1);
            CloseHandle(run.process);
        }
        const std::string out = ReadAll(run.output);
        int good = 0, bad = 0;
        std::string failures;
        for (size_t at = 0, end; at < out.size(); at = end + 1) {
            end = out.find('\n', at);
            if (end == std::string::npos) end = out.size();
            const std::string line = out.substr(at, end - at);
            good += line.rfind("ok: ", 0) == 0;
            if (line.rfind("FAILED: ", 0) == 0 && ++bad <= 6) failures += "    " + line + "\n";
        }
        g_checks += good + bad;
        Check(code == 0 && bad == 0 && good > 0 && out.find("done") != std::string::npos,
              run.name + ": " + std::to_string(good) + " of " + std::to_string(good + bad) + " checks");
        printf("%s", failures.c_str());
    }
} // namespace

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc == 6 || argc == 8) return One(argc, argv);
    Need(argc == 3, "usage: qv_locate_test <layer.dll> <folder>");
    CreateDirectoryW(argv[2], nullptr);
    std::vector<Run> runs;
    size_t finished = 0;
    constexpr size_t AtOnce = 24;  // most of a run is waiting: Quad Views keeps a lost gaze for 600 ms of the clock
    for (const auto& layout : layouts::All)
        for (const Setting& setting : Settings)
            for (const wchar_t* distance : {L"none", Distances[0], Distances[1], Distances[2]}) {
                // Without the key: what the constant says, once fixed and once tracked in each layout.
                if (*distance == L'n' && wcscmp(setting.name, L"fixed") && wcscmp(setting.name, L"tracked")) continue;
                if (runs.size() - finished == AtOnce) Finish(runs[finished++]);
                runs.push_back(Start(argv, layout, setting, distance));
            }
    // Another layout's views before: every focus as in a session that began with these.
    const auto layoutOf = [](const wchar_t* name) { return *std::find_if(std::begin(layouts::All), std::end(layouts::All), [&](const auto& l) { return !wcscmp(l.name, name); }); };
    for (const auto& [before, after] : {std::pair{L"a", L"b"}, std::pair{L"e", L"f-uneven"}})
        for (const Setting& setting : Settings) {
            if (wcscmp(setting.name, L"fixed-right") && wcscmp(setting.name, L"tracked-offset") && wcscmp(setting.name, L"head") && wcscmp(setting.name, L"filter")) continue;
            for (const wchar_t* distance : Distances)
                for (const wchar_t* change : {L"flight", L"session"}) {
                    if (runs.size() - finished == AtOnce) Finish(runs[finished++]);
                    runs.push_back(Start(argv, layoutOf(after), setting, distance, change, before));
                }
        }
    while (finished < runs.size()) Finish(runs[finished++]);
    LostTracking(argv);
    printf("%zu runs (layouts, settings, focus distances), %d checks in them\n", runs.size(), g_checks);
    printf(g_failed ? "qv_locate_test: %d check(s) failed\n" : "qv_locate_test: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
