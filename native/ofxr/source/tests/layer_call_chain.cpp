#include <windows.h>
#include <tlhelp32.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

// Before openxr_platform.h, which expects the Vulkan types to exist.
#include <vulkan/vulkan.h>

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>

#include "xrfg/provider_api.hpp" // DCS Control (0288): the control snapshot
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <functional>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;

constexpr char kLayerName[] = "XR_APILAYER_XRFrameBridge_diagnostic";
constexpr XrDuration kFakeDisplayPeriod = 10'000'000;
// DCS Control (0290): XRFG_TEST_RUNTIME_PERIOD=1 with dcs-latency: the period
// the runtime is on (kFakeDisplayPeriod until the test lowers the refresh
// rate), and every so many waits a slot missed: that wait takes and reports
// two periods, as SteamVR does on the wait after a miss (0: none).
std::atomic<XrDuration> g_fake_period{kFakeDisplayPeriod};
std::atomic<int> g_fake_miss_every{0};
constexpr XrDuration kGenerationCooldownDuration = 1'000'000'000;

template <typename Handle>
[[nodiscard]] Handle fake_handle(std::uintptr_t value) {
    return reinterpret_cast<Handle>(value);
}

XrInstance g_instance = fake_handle<XrInstance>(0x101);
XrSession g_session = fake_handle<XrSession>(0x202);
XrSwapchain g_application_swapchain = fake_handle<XrSwapchain>(0x303);
XrSwapchain g_current_swapchain = fake_handle<XrSwapchain>(0x304);
XrSwapchain g_synthetic_swapchain = fake_handle<XrSwapchain>(0x305);
XrSwapchain g_application_swapchain_right = fake_handle<XrSwapchain>(0x306);
// d3d11-bridge: the application's depth swapchain, in the packed
// depth-stencil format D3D11 will not open shared. The layer keeps its depth
// private and must strip the depth information naming it from every
// submission; the fake counts the ones that reach it.
XrSwapchain g_application_depth_swapchain = fake_handle<XrSwapchain>(0x30d);
// d3d11-bridge-fallback (DCS VR Control, 0006): a colour swapchain the
// application creates and enumerates but no frame ever names, as DCS's
// quad-view swapchains behind Quad Views. It must never hold a history.
XrSwapchain g_application_unused_swapchain = fake_handle<XrSwapchain>(0x30e);
std::atomic<std::uint32_t> g_private_depth_submissions{0};
XrSwapchain g_current_swapchain_right = fake_handle<XrSwapchain>(0x307);
XrSwapchain g_synthetic_swapchain_right = fake_handle<XrSwapchain>(0x308);
// The layer alternates its current output between two private swapchains so a
// released frame cannot repoint the previous frame's queued submission, so it
// creates two per application swapchain and this runtime hands out both.
XrSwapchain g_current_swapchain_b = fake_handle<XrSwapchain>(0x309);
XrSwapchain g_current_swapchain_right_b = fake_handle<XrSwapchain>(0x30a);
// The synthetic output alternates across two slots as well, so that the
// application can release the next pair's synthetic while the presenter still
// has the previous one un-retired.
XrSwapchain g_synthetic_swapchain_b = fake_handle<XrSwapchain>(0x30b);
XrSwapchain g_synthetic_swapchain_right_b = fake_handle<XrSwapchain>(0x30c);
XrSpace g_space = fake_handle<XrSpace>(0x404);
std::atomic<XrSpace> g_valid_composition_space{g_space};
std::atomic<bool> g_delay_composition_validation{false};
XrTime g_next_display_time = 100;
bool g_split_eye_mode = false;
// Foveated frame generation: the two-layer shape, "two:<scenario>". Every
// scenario of the main path runs unchanged, with the application submitting
// two projection layers per frame as Quad Views' two-layer mode does: a
// periphery layer (4 x 4, opaque) and a focus layer (8 x 8, blended by its
// unpremultiplied source alpha), each on one swapchain of two array slices,
// the focus layer's field of view moving with every frame. The fake runtime
// then checks every xrEndFrame that reaches it (two_layer_check) and the run
// fails on any violation after the scenario's own verdict. The same scenario
// without the prefix is its composed twin.
bool g_two_layer_mode = false;
// The application's handle of its focus swapchain (0: none).
std::atomic<XrSwapchain> g_two_layer_focus{XR_NULL_HANDLE};
// "two:dcs" alone (no pacing in it): the application writes a per-frame
// alpha into its focus image and the runtime reads the synthetic's back.
bool g_two_layer_alpha = false;
// "two:dcs-cadence-pause" and "-exit": the scenarios that hold 1X. On the
// WARP device the captures and copies of two swapchains take the CPU 8 to
// 10 ms a frame, the whole of the fake runtime's period, so an application
// that waits for its queue before each capture cannot hold 1X at all (a cycle
// of 14.7 ms; the same with the foveated key off). There it does not wait.
bool g_two_layer_light = false;
std::atomic<std::uint32_t> g_two_layer_frames{0};        // runtime frames with projection layers
std::atomic<std::uint32_t> g_two_layer_synthetics{0};    // of them, synthetic
std::atomic<std::uint32_t> g_two_layer_shape_wrong{0};   // not two layers, or flags / order / handles wrong
std::atomic<std::uint32_t> g_two_layer_mixed{0};         // the two layers of a frame are not of one kind and slot
std::atomic<std::uint32_t> g_two_layer_slot_apart{0};    // one kind, the two layers on different private slots
std::atomic<std::uint32_t> g_two_layer_fov_wrong{0};     // the focus FOV is not that of the periphery layer's frame
std::atomic<std::uint32_t> g_two_layer_alpha_checked{0};
std::atomic<std::uint32_t> g_two_layer_alpha_wrong{0};
std::atomic<std::uint32_t> g_two_layer_alpha_released_wrong{0}; // by the release order
std::atomic<std::uint32_t> g_two_layer_alpha_unordered_wrong{0}; // read through the application's queue
std::atomic<std::uint32_t> g_two_layer_alpha_index_apart{0};    // acquired last != released last
// Where the application's own time went (us): waiting for its queue before a
// capture, and handing the focus image over.
std::atomic<long long> g_two_layer_idle_us{0};
std::atomic<long long> g_two_layer_focus_us{0};
std::atomic<long long> g_two_layer_periphery_us{0};
std::atomic<long long> g_two_layer_join_us{0};
std::atomic<long long> g_two_layer_before_begin_us{0};
std::atomic<long long> g_two_layer_pre_end_us{0};
std::atomic<long long> g_two_layer_render_us{0};
std::atomic<long long> g_two_layer_app_frames{0};
// The image index last acquired on the focus layer's synthetic swapchains.
std::array<std::atomic<int>, 2> g_two_layer_synthetic_index{};
// The same, acquired and not yet released (what a layer names is the image
// released last).
std::array<std::atomic<int>, 2> g_two_layer_synthetic_acquired{};
// Bugfix round: a swapchain's images are released in the order they were
// acquired, and a layer names the image released last. The two atomics above
// take "the image acquired last" for it, which is another image whenever the
// layer under test holds two of a swapchain at once (the application's thread
// acquires the next synthetic's image while the presenter has not released
// this one's yet). Here: the images acquired and not released, oldest first,
// the one released last, and the acquires and releases as they came.
struct TwoLayerImageEvent {
    char kind{};          // 'A' acquired, 'R' released
    int index{};
    DWORD thread{};
    long long us{};
};
std::mutex g_two_layer_image_mutex;
std::array<std::deque<int>, 2> g_two_layer_outstanding;
std::array<int, 2> g_two_layer_released{-1, -1};
std::array<std::deque<TwoLayerImageEvent>, 2> g_two_layer_image_events;
[[nodiscard]] long long two_layer_now_us() {
    static const auto origin = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - origin).count();
}
void two_layer_note_image(std::size_t slot, char kind, int index) {
    // The caller holds g_two_layer_image_mutex.
    auto& events = g_two_layer_image_events[slot];
    events.push_back({kind, index, GetCurrentThreadId(), two_layer_now_us()});
    if (events.size() > 8) {
        events.pop_front();
    }
}
// Which private swapchains of each layer are alive (current a, b, synthetic a, b).
std::mutex g_two_layer_route_mutex;
std::array<std::array<bool, 4>, 2> g_two_layer_live{};
// Bugfix round (review finding 3 on 0080): XRFG_TEST_TWO_LAYER_SINGLE=1, with
// XRFG_TEST_SLOW_PRIVATE_CREATE_MS making the runtime slow at creating
// private swapchains. The first frame the application submits while a
// private swapchain is being created (the arming threads still running after
// the frame that started them stopped waiting) names its first swapchain
// alone: one projection layer, as a loading screen does. That frame must not
// arm the swapchain a second time on the frame path: a layer's private
// swapchains are made once, so a fifth one asked for while four are alive is
// counted (g_two_layer_route_overflow), as is one made on the application's
// thread while another thread is making that layer's.
bool g_two_layer_single = false;
// DCS Control (0089): XRFG_TEST_TWO_LAYER_UNFILLED_FOCUS=1, the application's
// first frame carries the focus layer with a field of view that was never
// filled in (wider than the periphery's: 1.4 rad each way), as DCS submits it
// when the runtime's first xrLocateViews has no valid pose and Quad Views
// leaves the focus views alone. The swapchains are armed by that frame; the
// roles they are armed with are in the flight log (foveated_mode result=3)
// and judged by tests/layer_two_layers.cmake (ROLES=1). The fake runtime does
// not judge that frame's focus field of view.
bool g_two_layer_unfilled_focus = false;
constexpr float kTwoLayerUnfilledAngle = 1.4F;
std::atomic<std::uint32_t> g_two_layer_unfilled_submitted{0};
// DCS Control (0094): XRFG_TEST_TWO_LAYER_OPAQUE_FOCUS=1, the focus layer as
// Quad Views' opaque focus submits it: no blend flags, its views cut to the
// centre of the focus image (imageRect 2,2 4x4 of the 8x8 swapchain). With
// ROLES the periphery role must still go to the periphery swapchain (the
// blend flag names no layer: the layer order does); the fake runtime checks
// the flags and the rectangle of every frame.
bool g_two_layer_opaque_focus = false;
// DCS Control (0099): XRFG_TEST_TWO_LAYER_COMPOSED=1, `[ofxr]
// foveated_single_layer=1`: the layer composes each frame's two layers into
// one. The fake runtime makes the composed swapchain (any colour swapchain
// that is neither 4 nor 8 wide, g_composed_swapchain) and checks every frame
// that names it: one projection layer, no blend flags, both views on its two
// slices over the whole image, alpha 255 in the image released last; a frame
// that names it counts as the kind (current or synthetic) of the periphery
// image the layer released last (the one it composed). A frame with the two
// layers on private swapchains once composition has begun is counted
// (g_composed_two_layer_private) and fails the run.
bool g_two_layer_composed = false;
// DCS Control (0258): XRFG_TEST_TWO_LAYER_TINT=1 (with COMPOSED): the
// application fills the focus image of every frame with a red of its own
// (two_layer_focus_alpha, alpha 255), and the red at the middle of the focus
// area of every image that reaches the runtime, composed or not, is kept with
// its frame's pose (two_layer_judge_tint). A slot written again before its
// image was read, a frame missed or an image never written shows there.
// XRFG_TEST_TWO_LAYER_TEXTURES=1: `[ofxr] private_ring_textures=1`: a
// composed frame's private images never pass the runtime, so its kind is told
// by the pose alone (a pair's images carry one pose).
bool g_two_layer_tint = false;
bool g_two_layer_textures = false;
// DCS Control (0277): XRFG_TEST_TWO_LAYER_SHARED=1 (with TINT):
// `[ofxr] composed_ring_textures=1` without foveated_layers: every image of a
// layer, current or synthetic, is shown through one runtime swapchain, so its
// kind is told by the pose; what was alive at once per layer is kept.
bool g_two_layer_shared = false;
std::array<std::uint32_t, 2> g_two_layer_live_most{};
// XRFG_TEST_TWO_LAYER_MODES=1: the frame generation key's modes, one every 150
// application frames: Native, 2X, 3X, 2X, Native, 2X (then as it is).
using FgModeKeyFunction = int (*)(int);
FgModeKeyFunction g_two_layer_mode_key = nullptr;
int g_two_layer_mode_frames = 0;
int g_two_layer_mode_presses = 0;
void two_layer_press_mode() {
    constexpr int kModes[]{1, 3, 4, 3, 1, 3};
    if (g_two_layer_mode_key != nullptr && ++g_two_layer_mode_frames % 150 == 0 &&
        g_two_layer_mode_presses < static_cast<int>(std::size(kModes)) &&
        g_two_layer_mode_key(kModes[g_two_layer_mode_presses]) == 1) {
        ++g_two_layer_mode_presses;
    }
}
// DCS Control (0258): XRFG_TEST_TWO_LAYER_REFUSE=1 (with XRFG_TEST_PRIME_BUSY):
// every 60 application frames one is a prime the GPU is late for; with
// XRFG_TEST_PAIR_BUSY instead, one whose pair is refused as busy.
bool g_two_layer_refuse = false;
bool g_two_layer_refuse_pairs = false;
int g_two_layer_refuse_frames = 0;
void two_layer_press_refuse() {
    if (!g_two_layer_refuse || ++g_two_layer_refuse_frames % 60 != 0) {
        return;
    }
    if (HANDLE busy = CreateEventW(nullptr, TRUE, FALSE,
            ((g_two_layer_refuse_pairs ? L"XRFG_TEST_PAIR_BUSY_" : L"XRFG_TEST_PRIME_BUSY_") +
                std::to_wstring(GetCurrentProcessId())).c_str());
        busy != nullptr) {
        SetEvent(busy);
        CloseHandle(busy);
    }
}
struct TwoLayerTint {
    float pose{};
    int expected{};
    int found{};
};
std::mutex g_two_layer_tint_mutex;
std::vector<TwoLayerTint> g_two_layer_tints;
std::unordered_map<XrSwapchain, std::pair<int, int>> g_two_layer_image_of; // acquired, released
void two_layer_note_handle(XrSwapchain swapchain, int acquired) {
    std::scoped_lock lock(g_two_layer_tint_mutex);
    auto& image = g_two_layer_image_of.try_emplace(swapchain, -1, -1).first->second;
    if (acquired >= 0) {
        image.first = acquired;
    } else {
        image.second = image.first;
    }
}
std::atomic<int> g_two_layer_creating{0};
std::atomic<std::uint32_t> g_two_layer_single_submitted{0};
std::atomic<std::uint32_t> g_two_layer_single_seen{0};
std::atomic<std::uint32_t> g_two_layer_route_overflow{0};
std::atomic<std::uint32_t> g_two_layer_created_beside{0};
std::array<std::atomic<int>, 2> g_two_layer_side_creating{};
// The focus layer of a frame, from the periphery layer's view of it: its
// field of view (a third of the eye's, shifted by the frame's own yaw, so no
// two frames have the same) and the alpha the application writes.
[[nodiscard]] XrFovf two_layer_focus_fov(const XrPosef& pose, const XrFovf& eye) {
    const float shift = 0.5F * pose.orientation.y;
    return XrFovf{eye.angleLeft * 0.34F + shift, eye.angleRight * 0.34F + shift,
        eye.angleUp * 0.34F, eye.angleDown * 0.34F};
}
[[nodiscard]] std::uint8_t two_layer_focus_alpha(const XrPosef& pose) {
    return static_cast<std::uint8_t>(
        48U + static_cast<std::uint32_t>(std::abs(pose.orientation.y) * 8192.0F) % 160U);
}
[[nodiscard]] bool d3d12_image_first_alpha(
    ID3D12Resource* image, std::uint8_t* alpha, bool application_queue = false,
    std::uint32_t x = 0, std::uint32_t y = 0, std::uint8_t* red = nullptr); // 0258
[[nodiscard]] bool d3d12_fill_image(
    ID3D12Resource* image, std::uint8_t alpha, std::uint8_t red = 64);
void two_layer_note_tint(
    ID3D12Resource* image, const XrCompositionLayerProjectionView& eye, bool focus_image, std::uint8_t* alpha);
void two_layer_check(const XrFrameEndInfo* end_info);
// Whether the layer under test runs the deeper pipeline. Read from the same
// ofxr_bridge.ini the layer reads, beside the layer DLL, so the fake runtime
// expects the ring sizes the layer will actually ask for: one synthetic slot
// per application swapchain shallow, two deep.
bool g_deep_pipeline = false;
// DCS Control (0034): the layer makes the synthetic ring's second slot only
// when 3X first needs it (adaptive at the shallow depth, starting in 2X).
bool g_lazy_second_synthetic = false;
// DCS Control (0034): projection layers handed to the runtime that name the
// second synthetic slot, and the synthetic creations when the session first
// handed the application three periods (dcs-adaptive's upshift).
std::atomic<std::uint32_t> g_synthetic_b_end_frames{0};
std::uint32_t g_synthetic_creates_at_upshift = 0;
// Frames the layer hands the runtime per application frame: 3 when the ini
// beside the layer turns "3X Frame Gen" on, and the virtual period the
// application is served follows it.
XrDuration g_frames_per_application_frame = 2;
bool g_cropped_subimage_mode = false;
bool g_double_wide_mode = false;
bool g_uevr_pipelined_display_time_mode = false;
bool g_d3d11_interop_mode = false;
// d3d11-bridge: the application binds a real D3D11 device with the bridge
// on, and the fake runtime is what a D3D12-capable runtime is to it: it
// lists XR_KHR_D3D12_enable, answers the D3D12 requirements call, and expects
// a D3D12 binding at xrCreateSession, on which it creates its images. The
// application then renders into D3D11 textures the layer gave it, and what
// it rendered has to arrive in the runtime's D3D12 images.
bool g_d3d11_bridge_mode = false;
// d3d11-bridge-acquire-ahead: the application keeps one image acquired
// ahead of the one it renders, and the first acquire is outstanding across
// a session restart (Ready or Not's VR mod acquires before xrBeginSession).
bool g_acquire_ahead_mode = false;
// d3d11-bridge-unsubmitted: the application keeps rendering and releasing its
// swapchain through a stretch of frames that submit no layers (as DCS's
// quad-view swapchains never reach the runtime behind Quad Views), then names
// it again. The bridge stops copying, and the layer stops capturing history,
// after kUnsubmittedFramesBeforeSkip such frames; the frame that names it
// again carries the last release, and generation restarts from a prime
// rather than from history older than the gap.
bool g_unsubmitted_mode = false;
// Frames ended with no layers at all (d3d11-bridge-unsubmitted).
bool g_submit_no_layers = false;
std::atomic<bool> g_acquire_ahead_active{false};
std::atomic<std::uint32_t> g_acquire_ahead_calls{0};
std::atomic<bool> g_bridge_session_bound{false};
// DCS VR Control (0006): the bridge leaves the runtime's image alone while
// generation rewrites the application's frames onto private swapchains, and
// must bring it up to date before any submission that names the application's
// swapchain. The fake runtime checks that at every such submission: the image
// the application released last holds what it painted.
std::atomic<int> g_bridge_last_index{-1};
// DCS VR Control (0008): with lazy runtime swapchains (the layer's default)
// the application's handle is the layer's own and the runtime's image that
// holds its last release is the one the layer last released at the runtime,
// recorded here; `g_bridge_lazy` says which the checks use.
bool g_bridge_lazy = false;
std::atomic<int> g_application_last_acquired{-1};
std::atomic<int> g_application_last_released{-1};
std::atomic<std::uint32_t> g_bridge_application_creates{0};
std::atomic<std::uint32_t> g_bridge_application_destroys{0};
[[nodiscard]] int bridge_runtime_index(int application_index) {
    return g_bridge_lazy ? g_application_last_released.load(std::memory_order_acquire)
                         : application_index;
}
std::atomic<int> g_bridge_last_red{-1};
std::atomic<std::uint32_t> g_bridge_named_checks{0};
std::atomic<std::uint32_t> g_bridge_named_stale{0};
// d3d11-bridge-fallback: a frame whose sub-image changes mid-run, so
// generation is quarantined and frames pass through while it lasts.
bool g_bridge_fallback_mode = false;
// DCS Control (0146): d3d11-bridge-busy, the d3d11-bridge run with one pair
// refused as busy (the layer's test switch XRFG_TEST_PAIR_BUSY) after a gap
// past the lazy runtime swapchain's reclaim. With `[ofxr]
// reset_prime_private=1` that frame goes down as a prime on the private
// swapchains (its real frame in a current image, checked below as any
// generated frame's); without it, as the application's own, which makes
// the runtime swapchain again (tests/layer_busy_prime.cmake tells the two
// apart in the flight log).
bool g_bridge_busy_mode = false;
// DCS Control (0255): the same mode with XRFG_TEST_PRIME_BUSY=<us> in the
// environment: that frame is a prime, refused because the GPU really is that
// late with its earlier work (tests/layer_prime_busy.cmake).
bool g_bridge_prime_busy = false;
// DCS Control (0123): an application swapchain no projection layer ever names
// (DCS makes several before its first frame), 6 wide and outside the call
// numbering, as g_application_unused_swapchain in d3d11-bridge-fallback
// (layer_manual_disarm_tests' live-ini mode).
bool g_unused_swapchain_mode = false;
// DCS Control (0289): XRFG_TEST_LIVE_SWAPCHAINS=1, in d3d11-bridge and in
// two:dcs-async-arm: while pairs go out the application makes a swapchain no
// projection layer names (an overlay's), gives it back, and replaces the ones
// it submits.
bool g_live_swapchains = false;
// DCS Control (0291): XRFG_TEST_HOLD_PANEL=quad, cylinder or cube, in
// dcs-deep-hold: that layer on a swapchain of its own beside the projection on
// every frame, its image renewed every third one (g_application_unused_swapchain).
// XRFG_TEST_HOLD_PANEL_GPU=1: a last stretch renews it on every frame, behind
// GPU work that ends after the frame's xrEndFrame. Also in dcs-triple-deep and
// dcs-late-skip, 3X's held slots.
XrStructureType g_hold_panel = XR_TYPE_UNKNOWN;
bool g_hold_panel_gpu = false;
std::atomic<bool> g_hold_panel_destroyed{false};
std::atomic<std::uint64_t> g_hold_panel_released{0};
// Signalled on the application's queue with the number of the release after it.
Microsoft::WRL::ComPtr<ID3D12Fence> g_hold_panel_done;
// 1: the presenter's next repeat with the panel stays in the runtime's
// xrEndFrame for 30 ms; 2 meanwhile; 3 once it has left.
std::atomic<int> g_hold_panel_inside{0};
std::atomic<std::uint32_t> g_hold_panel_checked{0};
std::atomic<std::uint32_t> g_hold_panel_unordered{0};
// DCS Control (0291): XRFG_TEST_HOLD_PANEL_BRIDGE=1: the application is a D3D11
// one on the bridge, as DCS is (here on WARP), and paints its panel anew for
// every release. The runtime's queue reads the panel's newest image at every
// submission of the presenter's that names it (queued frames, repeats), and
// again as a repeat leaves its 30 ms in xrEndFrame. A read is stale if the
// image is not what the application released: the bridge had yet to copy it.
bool g_hold_panel_bridge = false;
// XRFG_TEST_HOLD_PANEL_PASSTHROUGH=1: and a passthrough layer between the
// projection and the panel. A frame that names it must bring the other two, and
// the panel's image must not fall behind the application's (its reds count up).
bool g_hold_panel_passthrough = false;
std::atomic<std::uint32_t> g_hold_panel_old{0};
std::atomic<std::uint32_t> g_passthrough_whole{0};
std::atomic<std::uint32_t> g_passthrough_short{0};
std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 3> g_hold_panel_images;
std::mutex g_hold_panel_mutex;
std::uint32_t g_hold_panel_acquires = 0;
std::deque<std::uint32_t> g_hold_panel_outstanding;
int g_hold_panel_newest = -1;
std::uint8_t g_hold_panel_newest_red = 0;
std::uint8_t g_hold_panel_red = 0; // the application's last release
constexpr std::size_t kPanelQueued = 0;
constexpr std::size_t kPanelRepeat = 1;
constexpr std::size_t kPanelLeaving = 2;
std::array<std::atomic<std::uint32_t>, 3> g_hold_panel_reads{};
std::array<std::atomic<std::uint32_t>, 3> g_hold_panel_stale{};
void hold_panel_read(std::size_t kind);
void hold_panel_harvest(bool wait);
[[nodiscard]] bool d3d12_image_first_red(ID3D12Resource* image, std::uint8_t* red);
[[nodiscard]] bool create_fake_d3d12_images();
// vulkan: the application binds a real Vulkan device, so the layer's Vulkan
// interop runs against the driver rather than a stand-in. Importing the D3D12
// textures and the shared fence is the part no fake can vouch for.
bool g_vulkan_mode = false;
bool g_inverted_vertical_fov = false;
bool g_steamvr_runtime_mode = false;
bool g_steamvr_presenter_mode = false;
// Set while the application is inside xrEndFrame. The layer runs its inline
// second wait/begin/end cycle from that call on this same thread, which is
// exactly what a throttling SteamVR configuration slows down, so this tells
// the two waits apart by what is happening rather than by counting calls.
std::atomic<bool> g_application_in_end_frame{false};
// d3d11-single-threaded: the application's D3D11 device is created
// D3D11_CREATE_DEVICE_SINGLETHREADED, as Unity does by default, and the fake
// SteamVR runtime throttles the inline second cycle the way that promotes a
// presenter thread on any other session. No frame call may reach the runtime
// from a thread other than the application's: the runtime uses that device
// inside them, and D3D11 does no locking of its own on such a device.
bool g_single_threaded_mode = false;
// dcs-d3d11: the dcs shape on a D3D11 device. Such a session never takes a
// presenter (a driver workaround; see presenter_forbidden in the layer), so
// no frame call may reach the runtime from any thread but the application's
// own two: its render thread and its wait thread.
bool g_dcs_d3d11_mode = false;
std::atomic<DWORD> g_application_wait_thread_id{0};
std::atomic<std::uint32_t> g_off_thread_frame_calls{0};
// swapchain-budget: the runtime allows three private swapchains beside the
// application's, one short of the deeper pipeline's four, and refuses the
// fourth with XR_ERROR_LIMIT_REACHED - what SteamVR does at its cap of 16
// for a UEVR title that creates eight of its own. The layer has to fall back
// to the shallow depth and keep generating. Private swapchains are routed by
// how many are alive rather than by call index, so the second attempt lands
// on the same handles the first one gave back.
bool g_swapchain_budget_mode = false;
std::atomic<std::uint32_t> g_budget_live_privates{0};
std::atomic<std::uint32_t> g_budget_refusals{0};
// dcs-arm-refused: two layers and four private swapchains allowed. Generation
// runs on the first layer alone, then the second comes and is refused its own
// while the runtime keeps that frame in xrEndFrame: the layer cannot stop the
// presenter to hand the four back. They must have gone back once the runtime
// answers again, long before the session ends.
bool g_arm_refused_mode = false;
bool g_arm_refused_both = false;

// dcs: DCS World's frame loop on a throttling SteamVR. One thread calls
// xrWaitFrame and keeps two waits in flight - the next is issued before the
// render thread has begun the current frame and returns once it has - and
// the render thread labels each xrEndFrame with the older of the two. Once
// the session has taken the presenter the application's waits are answered
// virtually and nothing marks them as overlapping, so the label lookup alone
// decides whether the frame pairs, and it has to accept the older pending
// frame. The fake runtime behaves exactly as in steamvr-presenter.
bool g_dcs_mode = false;
// dcs-latency (DCS VR Control): the dcs shape for a few hundred frames on a
// fake runtime whose predicted display times advance one display period per
// wait, as a real one's do, so the display time the application is told can
// be checked against the runtime display time its real frame is handed over
// for. The application's submitted pose encodes the time it was told.
bool g_display_latency_mode = false;
// dcs-adaptive (DCS VR Control): dcs-latency with `adaptive_frame_gen=1`,
// starting in 3X. The application is light, so adaptive control has to move
// it to 2X; once there it turns heavy (a simulated render of
// g_simulated_render_ms), so it has to come back to 3X; and then the display
// time it is told must again be its real frame's.
bool g_adaptive_latency_mode = false;
int g_simulated_render_ms = 0;
// dcs-late-skip (DCS VR Control, 0006): dcs-latency's shape in 3X with the
// application light, then heavy enough that every first synthetic misses its
// slot while the second still makes its own (15 ms of a 30 ms cycle at the
// fake's 10 ms period), then light again. The late-frame skip has to engage
// while it is heavy - the first synthetic's slot re-presents the previous
// real frame - and let go once it is light, and nothing may ever be shown
// out of order. With `late_frame_skip=0` in the ini beside the layer, it must
// never engage.
bool g_late_skip_mode = false;
bool g_late_skip_expected = true;
// dcs-triple-deep / dcs-triple-deep-jitter (DCS VR Control, 0007): dcs-latency's
// shape in 3X with the deeper pipeline (deep_pipeline=1 in the ini), the
// application steady at a third of the display rate with a frame that, at the
// shallow depth, finishes close to its first synthetic's slot - and in the
// -jitter case varies by up to 3 ms either way. With the depth no first
// synthetic may go out late and every slot of the steady stretch must show a
// fresh frame (the one re-presented slot that sets the depth comes first);
// the flight log is checked for that by layer_triple_deep.cmake, the order of
// what was shown here.
bool g_triple_deep_mode = false;
int g_triple_deep_jitter_us = 0;
// dcs-triple-deep-quad (DCS VR Control, 0008): dcs-triple-deep with a quad
// layer in every real frame. Such a frame is never kept to re-present (only
// one made of the layer's own projections is), and a pipelined application
// leaves the presenter no other, so the deeper pipeline can never take its
// slot: the display time correction must stay keyed as 3X's own shape (mode
// 2), never as the deeper one (3 or 4) - checked by layer_triple_deep.cmake.
bool g_triple_deep_quad_mode = false;
int g_simulated_render_us = 0;
// dcs-triple-scenes (DCS VR Control, 0009): the live flight of 2026-10-05
// 23:22 in 3X with the deeper pipeline and the late-frame skip at its
// default (off): a light mission (13 ms of render a frame, as
// dcs-triple-deep), a heavy one whose frame takes longer from release to its
// GPU's end than three periods while the application still holds a third of
// the rate - 10 ms of render, then 18 ms of GPU work the CPU does not wait
// for (g_late_gpu_ms), about 30 ms plus synthesis against the 30 ms two
// slots give the first synthetic - then a 1.5 s stall (a mission load: a
// scene change) and the light mission again. Every phase's steady tail must
// show every slot fresh: no slot re-presented, no first synthetic late. With
// 0008's two-slot cap the heavy phase could not be (every first synthetic
// late, the skip on: 60 fresh frames of 90 on the headset).
// dcs-adaptive-scenes (0009): adaptive 2X/3X starting in 2X, light (4 ms),
// the stall, three frames of 120 ms (the new scene's first frames), light
// again. The transient must not send 2X to 3X (0008 did, within half a
// second of every mission start): no switch in the scene's settle.
bool g_scenes_mode = false;
bool g_scenes_adaptive = false;
// dcs-triple-shrink (DCS Control, 0029): dcs-triple-scenes without the
// mission load - the heavy mission's depth is not given back by a scene
// change - and a light stretch long enough for the deeper pipeline to give
// slots back one by one. The light tail must still show every slot fresh
// and nothing out of order; layer_triple_shrink.cmake checks the 404s.
bool g_scenes_shrink = false;
// DCS Control (0136): dcs-triple-scenes' application does not wait for its
// queue, before a capture or after a frame, as DCS does not (0073's light
// application at 1X; the heavy phase never did). On WARP those waits are the
// layer's own work on the queue as well: beside CPU load (and now and then
// idle) they put the light tail's frames past the slot their first synthetic
// needed, at the one depth slot the scene change leaves - first synthetics
// handed over late, which the tail's check counts.
bool g_scenes_triple_light = false;
int g_late_gpu_ms = 0;
// dcs-presenter-stall (DCS Control, 0029): dcs-triple-deep's shape, then the
// runtime's xrWaitFrame on the presenter thread stalls once for
// kPresenterStallMs - a runtime that stops answering. The application's
// frame calls must keep returning within the layer's bound (a frame never
// takes a second), the layer must fail open (the flight log's result=950,
// checked by layer_call_chain_depth.cmake), and once the runtime answers
// again the application's frames must reach it passed through: its own
// swapchain, no synthetic.
// DCS Control (0040): until the latch re-arms in flight (GenerationStall::
// passed_through: a run of frames whose waits held well within the bound,
// and its delay after the trip): then synthetics again, without a second
// trip (result=950 still once).
bool g_presenter_stall_mode = false;
std::atomic<int> g_presenter_stall_ms{0};
// dcs-presenter-stall-end: the same, the stall in the runtime's xrEndFrame of a
// real frame, where the presenter holds what the application's frame needs to
// be handed over.
bool g_presenter_stall_end_mode = false;
std::atomic<int> g_presenter_stall_end_ms{0};
constexpr int kPresenterStallMs = 2500;
// XRFG_TEST_STALL_ONE_FRAME=1 with dcs-deep-hold: the runtime keeps one real
// frame the 2X hold shows again in its xrEndFrame until the application has been
// in its own for 150 ms: past the layer's wait for that frame's private image
// (begin_capture_epoch, 50 ms), far under the stall latch's 500 ms.
std::atomic<bool> g_stall_next_repeat{false};
// dcs-cadence (DCS Control, 0032): dcs-latency's shape under adaptive cadence
// (`adaptive_frame_gen=1`, `adaptive_cadence=1` in the ini beside the layer):
// a frame that holds two periods (9 ms of render), then stretches of one
// that needs three (24 ms) and of the light one again, alternating. The
// session must stay in 2X's shape while every application frame gets the
// synthetics its own interval needs: between two real frames shown, as many
// synthetics as display periods less one between the times they were told,
// one or two, both many times over; real frames shown at the time they were
// told through the changes; nothing re-presented, nothing out of order.
// Then light long enough for 1X - its frames shown alone, no synthetic - and
// heavy until it leaves. layer_adaptive_cadence.cmake checks the flight log.
bool g_cadence_mode = false;
// dcs-free-cadence (DCS Control, 0160): `[ofxr] free_cadence=1` under adaptive
// cadence at the deep pipeline (tests/ofxr_bridge_free_cadence.ini). An
// application at about 2.6 periods a frame (no whole cadence fits it: 3 holds
// it, 2 makes it late), then a heavy stretch past 3 periods (eight frames,
// every one late, short of the fallback: the slots the presenter loses for
// them carried in the told times after it), the 2.6 load again, and a
// quick stretch at about 1.5 periods (cadences of 1 and 2: a frame of 1 shown
// alone, without a synthetic). Through every stretch but the heavy one, real
// frames are shown at their told time and with as many synthetics before them
// as periods between the told times less one; nothing out of order, no slot
// empty; at 2.6 the application runs faster than adaptive cadence's 3 holds it.
// On a fixed display grid (a late frame loses its slot, as on a headset); with
// tests/ofxr_bridge_free_cadence.ini, and with its pipelined_deep_hold=1 copy
// (the app's default: the presenter re-presents a real frame for a synthetic
// too young to go, 406).
bool g_free_cadence_mode = false;
// dcs-free-cadence-slots (DCS Control, 0210): dcs-free-cadence with `[ofxr]
// free_cadence_slots=1` (tests/ofxr_bridge_free_cadence_slots.ini): the same
// stretches and checks, but a frame of 1 is a pair of one slot there (its
// synthetic shown alone, its current image not), so the quick stretch's
// frames shown alone are not asked for. layer_free_cadence.cmake counts the
// pairs the slots placed (record 42 a=1) in the flight log.
bool g_free_slots_mode = false;
// dcs-free-cadence-live (DCS Control, 0220): dcs-free-cadence's load with the
// two keys changed WHILE the session runs (tests/ofxr_bridge_free_cadence_live.ini
// starts with both 0): four stretches at 2.6 periods a frame, each started by
// rewriting the ini - free cadence on, its slots on, slots off again, free
// cadence off - the live ini watcher and the wait thread taking each in at a
// frame boundary. Each stretch is judged as dcs-free-cadence's are (every real
// frame shown at its told time, as many synthetics before it as periods
// between the told times less one, nothing empty, early or out of order), and
// layer_free_cadence.cmake finds the four record 43 and the configuration
// records of the modes in the flight log.
bool g_free_live_mode = false;
std::filesystem::path g_free_live_ini;
// The new file over the old one. The layer's watcher may have that open for its
// read: tried again for a second.
bool replace_live_ini(const std::filesystem::path& temporary) {
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (MoveFileExW(temporary.c_str(), g_free_live_ini.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE) {
            return true;
        }
        Sleep(20);
    }
    return false;
}
// Rewrites the two keys of the ini the layer's live watcher reads (the file
// replaced whole, as the app writes it).
bool set_live_free_keys(bool free, bool slots) {
    // XRFG_TEST_LIVE_CONTROL=1: the control run of the same scenario, the
    // ini rewritten at each stretch as before but never turning free cadence
    // on (adaptive cadence's own hold throughout): the baseline the live
    // stretches are compared with.
    if (const char* control = std::getenv("XRFG_TEST_LIVE_CONTROL"); control != nullptr && control[0] == '1') {
        free = false;
        slots = false;
    }
    std::string text;
    {
        std::ifstream in(g_free_live_ini, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const auto set = [&](const std::string& key, bool value) {
        const std::string needle = "\n" + key + "=";
        const std::size_t at = text.find(needle);
        if (at == std::string::npos) {
            return false;
        }
        text[at + needle.size()] = value ? '1' : '0';
        return true;
    };
    if (!set("free_cadence", free) || !set("free_cadence_slots", slots)) {
        return false;
    }
    const std::filesystem::path temporary = g_free_live_ini.wstring() + L".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << text;
    }
    return replace_live_ini(temporary);
}
// DCS Control (0288): one key's value rewritten in the same way, as the app
// writes the ini while DCS runs.
bool set_live_key(const std::string& key, const std::string& value) {
    std::string text;
    {
        std::ifstream in(g_free_live_ini, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const std::size_t at = text.find("\n" + key + "=");
    if (at == std::string::npos) {
        return false;
    }
    const std::size_t from = at + key.size() + 2;
    text.replace(from, text.find_first_of("\r\n", from) - from, value);
    const std::filesystem::path temporary = g_free_live_ini.wstring() + L".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << text;
    }
    return replace_live_ini(temporary);
}
// dcs-free-cadence-ahead (DCS Control, 0219): dcs-free-cadence-slots with
// DCS's own call order (flight 2026-12-10): the wait for the next frame is
// issued right after the frame before ended (as every overlapping frame here)
// but joined only after this frame's xrEndFrame - the render thread never
// waits for it before rendering, only before its next xrBeginFrame - so the
// layer's hold of the next wait (the planner's, the pending-begin gate) and
// of this xrEndFrame fall inside the next sample's span, as on DCS. Before
// 0219 the samples carried that time and the planner held 2.6 periods at 3
// (33 frames a second, under the check's 35).
bool g_free_ahead_mode = false;
// DCS Control (0219, harness amendment 2026-12-10): which free cadence
// scenarios run at the deep pipeline (pipelined_deep_hold: dcs-free-cadence-
// deep, -slots, -ahead, -light; their checks at 2.6 periods follow the deep
// hold's arithmetic, see the validation), and dcs-free-cadence-light: the
// ahead scenario with a load of 1.6 periods, where 2 fits.
bool g_free_deep_mode = false;
bool g_free_light_mode = false;
// DCS Control (0219): the time the render thread spent in the layer in the
// dcs-free-cadence scenarios (xrBeginFrame, xrEndFrame, the join of the next
// wait), for the steering (g_free_cadence_mode's steered frames).
std::atomic<std::int64_t> g_free_layer_ns{0};
// dcs-cadence-exit (DCS Control, 0059): dcs-cadence's shape under `[ofxr]
// pipelined_deep_hold` as well (DCS's R110 run): light until 1X, two seconds
// in it, then left on missed slots as R110's exits were - two primes held
// 60 ms 150 ms apart (XRFG_TEST_SLOW_PRIME), the load unchanged - and a
// second at 2. Every real frame told at 1X past its first ten (to the held
// primes), and every one told after the exit, must be shown at its told time
// (within 0.75 of a period: two at most are not, one period late each - the
// slot the deeper pipeline takes, once or twice); a synthetic within the first two application frames of 2; at
// most two slots re-presented; no other application xrEndFrame over 50 ms
// from 1X on. Before 0059 the stretch at 1X was shown 3 periods early until
// the display time correction learned it, and the exit 3 periods late until
// it learned 2 again (R110: 43-44 frames).
bool g_cadence_exit_mode = false;
// dcs-cadence-jitter (DCS Control, 0059): the same ini, the fake display on a
// fixed vsync grid (g_fixed_display_grid), and an application paced by its
// own limiter at the display's rate, as R110's DCS at 90 fps: light until 1X,
// then light frames that vary frame to frame, handed over 1.75-2.75 ms after
// their slot's wait returned - past the 2 ms line the 1X miss count had, and
// shown in their slots, as DCS's were. layer_adaptive_cadence_59.cmake reads
// the flight log: no slot missed at 1X and 1X not left on missed slots.
bool g_cadence_jitter_mode = false;
// dcs-cadence-stall (DCS Control, 0059): the same, a second into 1X one prime
// held 150 ms inside the synthesizer (XRFG_TEST_SLOW_PRIME, set below before
// the layer loads; R110 held one 210 ms in the driver): the presenter must
// keep a submission in every slot meanwhile (presenter_transition 407), no
// other application xrEndFrame may take 50 ms.
bool g_cadence_stall_mode = false;
// DCS Control (0135): dcs-cadence-stall_left - dcs-cadence-stall's held prime
// as 1X is left: a second into 1X the work adaptive cadence is given is made
// heavy (XRFG_TEST_CADENCE_WORK_AFTER_US: 12 ms, over 95% of the period at 1X
// and well inside two), and the layer holds the prime that follows the
// decision to leave (XRFG_TEST_SLOW_PRIME_ON_LEAVE): the last 1X frame's, in
// the xrEndFrame that decided, 150 ms. Checked as the stall is: the presenter
// keeps a submission in every slot through the hold. Sets
// g_cadence_stall_mode. (No such scenario at a steady 2X: a frame there is
// synthesized, submit_pair, and no prime is made to hold.)
bool g_cadence_stall_left_mode = false;
// DCS Control (0138): dcs-cadence-stall_two - the stall's shape at a steady 2X:
// adaptive cadence held at 2 by the work it is given (12 ms: too much for 1X,
// light for 3) with `adaptive_cadence=1`, or no cadence at all with a fixed
// 2X ini; a second at 2X, then one pair held 150 ms inside the synthesizer
// (XRFG_TEST_SLOW_PAIR, submit_pair: a driver call held inside synthesis),
// then a second more. Checked as the stall is: the presenter keeps a
// submission in every slot through the hold (presenter_transition 412).
// dcs-cadence-steady_two - the same without the held pair: nothing
// re-presented at its deadline (layer_adaptive_cadence_59.cmake). Both set
// g_cadence_stall_mode.
bool g_cadence_two_mode = false;
bool g_cadence_two_stall_mode = false;
bool g_cadence_jitter_shape = false; // either of the two
// dcs-cadence-slots_two, _one: steady_two's shape, and the stall's at 1X, with
// nothing held: three times half a second apart the runtime predicts one
// refresh twice (a nanosecond on, as Pimax's does), then as often its
// xrEndFrame takes 12 ms and a refresh is skipped. Every real frame but those
// already queued at such a moment must be shown at its told time. Both set
// g_cadence_stall_mode.
bool g_cadence_slots_mode = false;
std::atomic<bool> g_repeat_prediction{false};
std::atomic<int> g_presenter_end_late_ms{0};
// dcs-cadence-kept_two: steady_two's shape; three times a frame comes long after
// its slot's deadline, with a new optical flow setting taken in at the start of
// its xrEndFrame, while the runtime keeps the slot decided at that deadline in
// xrBeginFrame. The slot must still show the last real frame, not nothing.
// Sets g_cadence_stall_mode.
bool g_cadence_kept_mode = false;
std::atomic<std::int64_t> g_begin_held_from_ns{0};
std::atomic<int> g_begins_held{0};
// DCS Control (0073): while these scenarios are at 1X the test application does
// not wait for its queue after each frame, as DCS does not: on WARP that wait
// is 5.8-6.5 ms of the 10 ms period on this machine (since 2026-11-08), which
// put its "light" frames at the period - 1X left on the work before the
// scenario's own exit (dcs-cadence-exit: "held 0"), or a grid point skipped
// by the application itself (dcs-cadence-jitter). The queue is waited for
// again once 1X is left.
bool g_cadence_one_light = false;
// DCS Control (0079): GitHub #23's flights of 2026-11-15 as scenarios, with
// adaptive cadence at the shallow depth (layer_cadence_23.cmake reads the
// flight log; XRFG_TEST_C23_EXPECT is the cadence most of the judged stretch
// must be handed).
//  - dcs-cadence-held: a runtime that keeps xrEndFrame for a frame's first
//    synthetic past its slot, as Pimax's with its own quad views does
//    while it waits for the output: the fake's xrEndFrame for a first
//    synthetic returns 30 ms after the application entered the xrEndFrame
//    of its frame, on a fixed display grid, so the slot after it is lost,
//    at 3 as at 2; the application's work is light (8 ms on the GPU
//    simulator). The output itself is written long before (the layer takes
//    it as handed over unwritten all the same: XRFG_TEST_LEADER_UNWRITTEN),
//    so 0078's lead
//    finds nothing to give and the slots stay lost, which is the state the
//    flight was in when 0079 took the cadence back to 2 (the lead's raise
//    just taken back): 0078's detector arms, and the cadence must be what
//    0078 alone leaves it at - 3, for the run its missed slots double.
//  - dcs-cadence-limit: light until 1X, then 11 ms of the application's own
//    (about 16 ms of work as the layer counts it: 2 fits, 1X does not) and a
//    runtime that is 6 ms late with every sixteenth slot, at 3 as at 2:
//    missed slots that a cadence of 3 does not cure.
//  - dcs-cadence-hitch: light until 1X, then six seconds there with one
//    frame 25 ms long every two seconds.
bool g_c23_held_mode = false;
// DCS Control (0131): the same runtime at a FIXED 2X with adaptive control
// off, the shallow depth (review finding 2 of 2026-11-15; ini
// ofxr_bridge_leader_fixed.ini). No test switch here: the application's GPU
// work really ends after the first synthetic's hand-over (g_late_gpu_ms), so
// the output is unwritten then, and the fake keeps that xrEndFrame until
// g_c23_hold_ns after the application entered the xrEndFrame of its frame -
// a little after the output is written, past the slot; as the lead moves
// the application's release earlier that moment moves with it, as the
// output's does. The detector must
// arm on the frame's own fence (410) and the lead bring the slots back
// (411): few first synthetics held past their slot in the judged stretch,
// and the application's rate near half the display's.
//  - dcs-leader-fixed: that.
//  - dcs-leader-fixed-free: the same application on a runtime that returns
//    at once: nothing may arm.
//  - dcs-leader-fixed-off (0133): dcs-leader-fixed's runtime with an ini
//    without leader_lead_fixed=1 (the default): nothing may arm, as in
//    0.7.2, and the rate and the held slots are not judged (they are lost).
bool g_c23_fixed_mode = false;
bool g_c23_fixed_free_mode = false;
bool g_c23_fixed_off_mode = false;
bool g_c23_limit_mode = false;
bool g_c23_hitch_mode = false;
//  - dcs-cadence-panel (0241, GitHub #79): the Smoothness buffer on
//    (`deep_pipeline=1`, `pipelined_deep_hold=1`) and a panel of another
//    program beside the projection on every frame, as OpenKneeboard's: the
//    buffer's hold has nothing it may re-present. As in the report: light
//    until 1X (its menu), a gap of 2.5 s (its load), then work of most of a
//    period. 1X leaves the release a slot late; without the hold every
//    first synthetic was late from there on and 3 was stayed at.
//    "-limit": dcs-cadence-limit's stretches with the panel (missed slots
//    that 3 does not cure): 2 must be gone back to.
//    "-single": the panel on one frame in a hundred, light work, 2 kept.
bool g_c23_panel_mode = false;
bool g_c23_panel_single_mode = false;
bool g_c23_panel_limit_mode = false;
bool g_c23_mode = false;
std::atomic<std::int64_t> g_c23_hold_ns{0};
std::atomic<int> g_c23_held_calls{0};
std::atomic<int> g_c23_held_long{0}; // held 5 ms or more: the slot after it goes
std::atomic<int> g_c23_skip_every{0};
std::atomic<int> g_c23_skipped{0};
// 0059: the fake display's vsync on a fixed grid: a wait returns at the next
// grid point after it is called, its predicted display time advanced by the
// grid points passed since the last (a slot the runtime skipped).
bool g_fixed_display_grid = false;
std::atomic<std::int64_t> g_grid_origin_ns{0};
// 0059: the application's own limiter: its xrBeginFrame not before this
// (steady_clock, ns; 0 none).
std::atomic<std::int64_t> g_begin_not_before_ns{0};
// 0059: when the presenter's submissions reached the fake (steady_clock).
std::mutex g_presenter_end_mutex;
std::vector<std::chrono::steady_clock::time_point> g_presenter_end_times;
// 0059: the application's longest xrEndFrame while g_cadence_time_ends.
std::atomic<bool> g_cadence_time_ends{false};
double g_cadence_longest_end_ms = 0.0;
// 0059: when the application last entered xrEndFrame (steady_clock, ns).
std::atomic<std::int64_t> g_last_end_entered_ns{0};
// dcs-cadence-idle (DCS Control, 0060): dcs-cadence-jitter's shape, a second
// at 1X, then the application stops submitting for 400 ms (as DCS does while
// it closes, R112: ~240 slots re-presented, 407, in its last 3 s) and the
// session ends. The presenter must submit nothing to the runtime from two
// periods (0061: max(two periods, 150 ms)) plus 3 ms after the application's
// last xrEndFrame returned;
// layer_adaptive_cadence_59.cmake checks the deadline stood down (408).
bool g_cadence_idle_mode = false;
// DCS Control (0061): the same shape, at 1X a second, then:
//   dcs-cadence-reidle  idle 1.2 s (a scene change: 1X left), light frames
//                       until 1X is entered again, a second there, idle
//                       400 ms: layer_adaptive_cadence_59.cmake checks one
//                       408 per idle (0060 re-armed it never: none the
//                       second time, as at R113's session close).
//   dcs-cadence-pause   R113's 95 ms stall outside xrEndFrame, then a
//                       second more: the deadline re-presents every slot
//                       (407, no gap over 25 ms), no 408 for it, 1X kept.
//   dcs-cadence-close   the session ended right after a frame at 1X: 408
//                       (the teardown's, c=2) within 150 ms of it.
// The idle limit is max(two periods, 150 ms) (0061).
bool g_cadence_reidle_mode = false;
bool g_cadence_pause_mode = false;
bool g_cadence_close_mode = false;
bool g_cadence_61_mode = false; // any of the three
// 0060: when the application's xrEndFrame last returned (steady_clock, ns).
std::atomic<std::int64_t> g_last_end_returned_ns{0};
// dcs-throughput-down / dcs-throughput-gpu (DCS VR Control, 0004):
// dcs-adaptive's shape, starting in 3X, with the application's CPU and GPU
// time per frame set apart - CPU by a sleep from the frame's start, GPU by a
// wait on its own queue that a simulated GPU signals g_throughput_gpu_ms
// after the previous frame's GPU work or the submission, whichever is later
// (an application that submits as it records). Neither waits for its queue,
// so the two overlap as they do in a real title. -down: CPU 5 and GPU 6 ms;
// measured with the test's and the layer's own overhead on WARP that is
// 10-13 ms of CPU and 11-15 ms of GPU (the layer's synthesis included),
// under 85% of two of the fake's 10 ms periods (17 ms) - the live case was
// CPU 15, GPU 18 at 90 Hz, where the margin is the same 85%: adaptive
// control must move it to 2X. -gpu: GPU 23 ms, over two periods (the live
// case's 25 ms at 90 Hz): it must stay in 3X. The fake cannot make a
// pipeline latency far beyond the frame's GPU time - the layer's own part of
// it is a few milliseconds on WARP - so the latency-40 case itself is the
// controller's unit test (xrfg_latency_control_tests).
bool g_throughput_mode = false;
// Where each throughput frame's time went on the test's side, in ms: before
// begin, begin, the wait thread's join, the CPU sleep, the swapchain calls,
// xrEndFrame. Printed with the result: a loaded machine shows here.
std::vector<std::array<double, 7>> g_throughput_phases;
bool g_throughput_expect_downshift = false;
int g_throughput_cpu_ms = 0;
int g_throughput_gpu_ms = 0;
std::mutex g_told_mutex;
std::vector<std::pair<float, XrTime>> g_told_by_pose;
// dcs-deep-hold (DCS Control, 0050): dcs-latency's shape at 2X with the
// deeper pipeline and adaptive 2X/3X, and `pipelined_deep_hold` as the ini
// beside the layer says: a steady application (12 ms of render), then the
// same with 10 ms more every 50th frame (a few ms past its slack, as DCS's
// +5 ms are past its ~2 ms), then the space the frames name is
// destroyed right after a frame went in (a hold is then usually pending),
// then the application's swapchain likewise. Nothing may name the space or
// a swapchain once destroyed, no submission may be empty, and a real frame
// the 2X hold re-presents must never name a private swapchain the layer has
// acquired again since that frame first went down (a capture writing it).
// The flight log is checked by layer_pipelined_deep_hold.cmake.
bool g_deep_hold_mode = false;
bool g_deep_hold_expected = false;
// DCS Control (0081): "dcs-release-offset", dcs-deep-hold's session (fixed
// 2X, the deeper pipeline) with an application whose frame changes weight:
// the phases of XRFG_TEST_RELEASE_OFFSET_SHAPE ("render us:frames/..."),
// each one's first display time printed for layer_release_offset.cmake,
// which judges the flight log.
bool g_release_offset_mode = false;
std::atomic<bool> g_deep_hold_destroy_check{false};
// dcs-async-arm (0050): dcs-latency's shape with every private swapchain's
// creation taking g_slow_private_create_ms; with `async_arm=1` in the ini no
// application xrEndFrame may take over 20 ms, and generation must start.
bool g_async_arm_mode = false;
bool g_async_arm_expected = false;
int g_slow_private_create_ms = 0;
double g_longest_end_frame_ms = 0.0;
std::uint32_t g_longest_end_frame_at = 0;
std::uint32_t g_end_frames_timed = 0;
// The application frames timed: the first arming takes four private
// swapchains, 320 ms at 80 ms each, and the frames passing through meanwhile
// end at the application's own pace.
constexpr std::uint32_t kArmingFrames = 60;
// 0050: acquires of each private current swapchain, so a re-presented real
// frame can be told from one whose private image a later capture took.
std::mutex g_current_acquire_count_mutex;
std::vector<std::pair<XrSwapchain, std::uint64_t>> g_current_acquire_counts;
[[nodiscard]] std::uint64_t current_acquires(XrSwapchain swapchain, bool add) {
    std::scoped_lock lock(g_current_acquire_count_mutex);
    for (auto& [handle, count] : g_current_acquire_counts) {
        if (handle == swapchain) {
            return add ? ++count : count;
        }
    }
    g_current_acquire_counts.emplace_back(swapchain, add ? 1U : 0U);
    return add ? 1U : 0U;
}
bool g_flight_simulator_mode = false;
bool g_destroy_pending_swapchain = false;
bool g_destroy_pending_space = false;
std::atomic<bool> g_swapchain_destroyed{false};
std::atomic<unsigned> g_submission_after_destroy{0};
DWORD g_test_application_thread_id{};
void record_frame_call_thread() noexcept {
    const DWORD thread = GetCurrentThreadId();
    if ((g_single_threaded_mode || g_vulkan_mode || g_dcs_d3d11_mode) &&
        thread != g_test_application_thread_id &&
        thread != g_application_wait_thread_id.load(std::memory_order_acquire)) {
        g_off_thread_frame_calls.fetch_add(1, std::memory_order_relaxed);
    }
}
std::atomic<bool> g_concurrent_acquire_mode{false};
std::atomic<int> g_concurrent_acquire_count{0};
std::atomic<bool> g_first_concurrent_acquire_entered{false};
bool g_throw_from_begin_frame = false;
std::atomic<bool> g_fail_next_release{false};
std::atomic<bool> g_fail_next_synthetic_release{false};
std::atomic<bool> g_fail_next_wait_frame{false};
std::atomic<bool> g_next_wait_should_not_render{false};
std::atomic<XrTime> g_delay_end_time{0};
std::atomic<bool> g_block_atomic_end{false};
std::atomic<XrTime> g_block_atomic_end_time{0};
std::atomic<bool> g_atomic_end_entered{false};
std::atomic<bool> g_allow_atomic_end_return{false};
std::atomic<bool> g_wait_begin_handoff_mode{false};
std::atomic<std::uint32_t> g_wait_begin_handoff_calls{0};
std::atomic<bool> g_second_handoff_wait_entered{false};
std::atomic<bool> g_allow_second_handoff_wait_return{false};
std::atomic<std::uint32_t> g_wait_frame_calls{0};
std::atomic<std::uint32_t> g_begin_frame_calls{0};
std::atomic<std::uint32_t> g_end_frame_calls{0};
std::atomic<std::uint32_t> g_locate_views_calls{0};
std::atomic<std::uint32_t> g_create_swapchain_calls{0};
// Split-eye counts the two kinds of creation separately. The layer takes its
// private swapchains when a projection layer first names an application
// swapchain rather than when that swapchain's images are enumerated, so both
// eyes now exist before any private swapchain does and a single call index no
// longer identifies which swapchain is being created.
std::atomic<std::uint32_t> g_split_eye_application_creates{0};
std::atomic<std::uint32_t> g_split_eye_private_creates{0};
std::atomic<std::uint32_t> g_destroy_swapchain_calls{0};
// How many synthetic slots the layer asked for. The count depends on the
// pipeline depth the session runs at - one shallow, two deep - so the
// expectations below are written against it rather than against a literal,
// and hold whichever depth the layer was built or configured for.
std::atomic<std::uint32_t> g_synthetic_private_creates{0};
std::atomic<std::uint32_t> g_application_release_calls{0};
std::atomic<std::uint32_t> g_current_acquire_calls{0};
std::atomic<std::uint32_t> g_current_wait_calls{0};
std::atomic<std::uint32_t> g_current_release_calls{0};
std::atomic<std::uint32_t> g_synthetic_acquire_calls{0};
std::atomic<std::uint32_t> g_synthetic_wait_calls{0};
std::atomic<std::uint32_t> g_synthetic_release_calls{0};
std::atomic<bool> g_current_create_info_valid{false};
std::atomic<bool> g_synthetic_create_info_valid{false};
std::mutex g_frame_loop_mutex;
std::deque<XrTime> g_waited_display_times;
std::optional<XrTime> g_begun_display_time;
// The frame-loop rule: a runtime blocks xrWaitFrame while an earlier waited
// frame has not been begun, and SteamVR hung DCS World on exactly that when
// the layer's presenter issued its first wait over the application's. A
// blocking fake would hang the suite, so the fake fails the call instead
// and counts it; a scenario that provokes one has found a deadlock.
std::atomic<std::uint32_t> g_waits_while_unbegun{0};
// Who waited each queued frame, so a begin can be told apart by thread: the
// application's (its render or wait thread) against the layer's presenter.
// A frame waited by the application and begun by the presenter is one the
// presenter adopted at its start.
std::deque<DWORD> g_waited_by_thread;
std::atomic<std::uint32_t> g_presenter_begun_application_waits{0};

enum class SubmittedTarget {
    none,
    original,
    current,
    synthetic,
    mixed,
};

struct EndFrameRecord {
    XrTime display_time{};
    SubmittedTarget target{SubmittedTarget::none};
    std::uint32_t layer_count{};
    XrSpace space{XR_NULL_HANDLE};
    std::array<XrPosef, 2> poses{};
    std::array<XrFovf, 2> fovs{};
    std::array<XrRect2Di, 2> image_rects{};
    bool passthrough_layer_preserved{};
    std::uint32_t passthrough_layer_index{
        std::numeric_limits<std::uint32_t>::max()};
    std::uint32_t panel_layer_count{}; // DCS Control (0291): any other kind
    std::uint32_t presenter_submission{}; // 0291: its number on the presenter's thread
    std::uint32_t quad_layer_count{};
    std::uint32_t quad_layer_index{
        std::numeric_limits<std::uint32_t>::max()};
    // DCS Control (0050): the private current swapchain the first view
    // names, and how often it had been acquired by then.
    XrSwapchain current_named{XR_NULL_HANDLE};
    std::uint64_t current_named_acquires{};
};

struct LocateViewsRecord {
    XrTime display_time{};
    XrSpace space{XR_NULL_HANDLE};
    XrViewConfigurationType view_configuration_type{};
};

std::mutex g_end_records_mutex;
std::vector<EndFrameRecord> g_end_records;
std::mutex g_locate_records_mutex;
std::vector<LocateViewsRecord> g_locate_records;
std::string g_log_path;
const XrCompositionLayerBaseHeader* g_expected_passthrough_layer = nullptr;
ComPtr<ID3D12Device> g_device;
ComPtr<ID3D12CommandQueue> g_queue;
// Bugfix round: the queue the runtime was given at xrCreateSession. On a
// SteamVR runtime (and on the D3D11 bridge) that is a queue of the layer's
// own, not the application's (SessionState::binding_queue): the layer joins
// THAT queue to a synthetic's synthesis before it releases the image, and a
// runtime reads its images through the queue it was given. The two-layer
// alpha check read through g_queue, the application's queue, which nothing
// orders behind the synthesis: a synthetic handed over within a millisecond
// or two of its synthesis (the presenter's first, always) read back as the
// image's old content, 1 run in 20 to 40 on the WARP device.
ComPtr<ID3D12CommandQueue> g_runtime_queue;
ComPtr<ID3D11Device> g_d3d11_device;
ComPtr<ID3D11DeviceContext> g_d3d11_context;
std::array<ComPtr<ID3D11Texture2D>, 3> g_d3d11_application_swapchain_images;
std::array<VkImage, 3> g_vulkan_application_swapchain_images{};
std::array<VkImage, 3> g_vulkan_current_swapchain_images{};
std::array<VkImage, 3> g_vulkan_current_swapchain_b_images{};
std::array<VkImage, 3> g_vulkan_synthetic_swapchain_images{};
std::array<VkImage, 3> g_vulkan_synthetic_swapchain_b_images{};

// Everything the vulkan mode creates, loaded through vulkan-1.dll the way an
// application does; the test links no Vulkan library either. Nothing is
// destroyed: the layer's own Vulkan objects go with its sessions, and on a
// path that leaves a session behind they go at process exit, which has to
// find the device still there.
struct VulkanTestDevice {
    HMODULE module{};
    PFN_vkGetInstanceProcAddr get_instance_proc_addr{};
    VkInstance instance{};
    VkPhysicalDevice physical_device{};
    VkDevice device{};
    std::uint32_t queue_family{};
    VkQueue queue{};
    VkCommandPool command_pool{};
    PFN_vkQueueWaitIdle queue_wait_idle{};
    PFN_vkAllocateCommandBuffers allocate_command_buffers{};
    PFN_vkBeginCommandBuffer begin_command_buffer{};
    PFN_vkEndCommandBuffer end_command_buffer{};
    PFN_vkCmdPipelineBarrier cmd_pipeline_barrier{};
    PFN_vkCmdClearColorImage cmd_clear_color_image{};
    PFN_vkCmdCopyImageToBuffer cmd_copy_image_to_buffer{};
    PFN_vkQueueSubmit queue_submit{};
    PFN_vkResetCommandPool reset_command_pool{};
    // A host-visible buffer one pixel of every private image is read back
    // through, mapped for the life of the device.
    VkBuffer readback{};
    VkDeviceMemory readback_memory{};
    void* readback_mapped{};
    std::vector<VkImage> images;
    std::vector<VkDeviceMemory> memories;
};
VulkanTestDevice g_vulkan;
std::array<ComPtr<ID3D11Texture2D>, 3> g_d3d11_current_swapchain_images;
std::array<ComPtr<ID3D11Texture2D>, 3> g_d3d11_current_swapchain_b_images;
std::array<ComPtr<ID3D11Texture2D>, 3> g_d3d11_synthetic_swapchain_images;
std::array<ComPtr<ID3D11Texture2D>, 3> g_d3d11_synthetic_swapchain_b_images;
std::array<ComPtr<ID3D12Resource>, 3> g_application_swapchain_images;
std::array<ComPtr<ID3D12Resource>, 3> g_application_depth_images;
std::array<ComPtr<ID3D12Resource>, 3> g_current_swapchain_images;
std::array<ComPtr<ID3D12Resource>, 3> g_current_swapchain_b_images;
std::array<ComPtr<ID3D12Resource>, 3> g_synthetic_swapchain_images;
std::array<ComPtr<ID3D12Resource>, 3> g_synthetic_swapchain_b_images;
std::array<ComPtr<ID3D12Resource>, 3> g_application_swapchain_right_images;
std::array<ComPtr<ID3D12Resource>, 3> g_current_swapchain_right_images;
std::array<ComPtr<ID3D12Resource>, 3> g_current_swapchain_right_b_images;
std::array<ComPtr<ID3D12Resource>, 3> g_synthetic_swapchain_right_images;
std::array<ComPtr<ID3D12Resource>, 3> g_synthetic_swapchain_right_b_images;
// DCS Control (0099): the composed swapchain (g_two_layer_composed).
XrSwapchain g_composed_swapchain = fake_handle<XrSwapchain>(0x31f);
std::array<ComPtr<ID3D12Resource>, 3> g_composed_images;
std::atomic<std::uint32_t> g_composed_creates{0};
std::atomic<std::uint32_t> g_composed_acquires{0};
std::atomic<int> g_composed_acquired{-1};
std::atomic<int> g_composed_released{-1};
std::int32_t g_composed_width = 0;
// XRFG_TEST_COMPOSED_LARGEST=<px>: the runtime recommends views of 16x16 and refuses a composed swapchain wider than this.
std::uint32_t g_composed_largest = 0;
std::int32_t g_composed_height = 0;
// Only with g_composed_largest: without it this runtime names no view size, as before.
XRAPI_ATTR XrResult XRAPI_CALL fake_enumerate_view_configuration_views(
    XrInstance, XrSystemId, XrViewConfigurationType, std::uint32_t capacity, std::uint32_t* count, XrViewConfigurationView* views) {
    *count = 2;
    for (std::uint32_t view = 0; view < std::min(capacity, 2U); ++view) {
        views[view].recommendedImageRectWidth = views[view].recommendedImageRectHeight = 16;
        views[view].maxImageRectWidth = views[view].maxImageRectHeight = 4096;
        views[view].recommendedSwapchainSampleCount = views[view].maxSwapchainSampleCount = 1;
    }
    return XR_SUCCESS;
}

std::uint32_t g_composed_array = 0;
std::atomic<XrSwapchain> g_last_released_periphery{XR_NULL_HANDLE};
std::atomic<std::uint32_t> g_composed_frames{0};
std::atomic<std::uint32_t> g_composed_synthetics{0};
std::atomic<std::uint32_t> g_composed_shape_wrong{0};
std::atomic<std::uint32_t> g_composed_alpha_checked{0};
std::atomic<std::uint32_t> g_composed_alpha_wrong{0};
std::atomic<std::uint32_t> g_composed_two_layer_private{0};
std::atomic<std::uint32_t> g_composed_two_layer_before{0};
// DCS Control (0101): XRFG_TEST_FOVEATED_COMPOSE_REFUSALS=<n> (read by the
// layer too: its compositions 10 to 10 + n - 1 are refused as a timed-out slot
// wait). Those frames go down as their two layers (counted in
// g_composed_two_layer_private, allowed then), and composing must come back
// after them (g_composed_after_two_layer): a refusal that passes no longer
// turns the single layer off for the session.
std::uint32_t g_composed_refusals_expected = 0;
// DCS Control (0279): XRFG_TEST_COMPOSED_WAIT_TIMEOUTS=<n>: the runtime does not
// give the composed image at waits 10 to 10 + n - 1. Until it does, that image
// must not be acquired over or released, and only be asked for (no long wait).
std::uint32_t g_composed_wait_timeouts = 0;
std::atomic<std::uint32_t> g_composed_waits{0};
std::atomic<bool> g_composed_not_given{false};
std::atomic<std::uint32_t> g_composed_wait_misuse{0};
// DCS Control (0286): XRFG_TEST_COMPOSED_LATE_IMAGES=<n>: from the tenth wait on,
// n composed images are each not given at their first wait, and given at the
// next. Those first waits, and how many of them would have taken over 100 ms.
std::uint32_t g_composed_late_images = 0;
std::atomic<std::uint32_t> g_composed_late_waits{0};
std::atomic<std::uint32_t> g_composed_late_long{0};
std::atomic<std::uint32_t> g_composed_after_two_layer{0};

// DCS Control (0281): XRFG_TEST_SECOND_SLOT_SHORT=<n>: the first n second
// synthetic slots come with two images instead of three (per layer: this one).
std::atomic<int> g_second_slots_short{0};
std::array<std::atomic<bool>, 2> g_second_slot_short{};
// XRFG_TEST_CURRENT_SLOT_SHORT=<n>: the same for the second image of a real
// frame, made as the session arms.
std::atomic<int> g_current_slots_short{0};
std::array<std::atomic<bool>, 2> g_current_slot_short{};

// DCS Control (0280): XRFG_TEST_TWO_LAYER_REMAKE_REFUSE_MS=<ms>: once a private
// swapchain has gone back, every creation of one is refused for that long from
// the first; how often the layer asked meanwhile.
std::int64_t g_two_layer_remake_refuse_ms = 0;
std::atomic<bool> g_two_layer_given_back{false};
std::atomic<std::int64_t> g_two_layer_remake_refused_at{0};
std::atomic<std::uint32_t> g_two_layer_remakes_refused{0};

[[nodiscard]] bool is_application_swapchain(XrSwapchain swapchain) {
    return swapchain == g_application_swapchain ||
           swapchain == g_application_swapchain_right;
}

[[nodiscard]] bool is_current_swapchain(XrSwapchain swapchain) {
    return swapchain == g_current_swapchain ||
           swapchain == g_current_swapchain_right ||
           swapchain == g_current_swapchain_b ||
           swapchain == g_current_swapchain_right_b;
}

[[nodiscard]] bool is_synthetic_swapchain(XrSwapchain swapchain) {
    return swapchain == g_synthetic_swapchain ||
           swapchain == g_synthetic_swapchain_b ||
           swapchain == g_synthetic_swapchain_right ||
           swapchain == g_synthetic_swapchain_right_b;
}

[[nodiscard]] XrTime fake_camera_time(XrTime display_time) noexcept {
    // dcs-latency advances a whole period per wait for hundreds of frames;
    // a tenth of the usual step keeps the camera (and its FOV, which widens
    // with it) inside what a projection can be, and every period distinct.
    if (g_display_latency_mode) {
        return (display_time / kFakeDisplayPeriod) * 10;
    }
    if (g_steamvr_presenter_mode || g_flight_simulator_mode) {
        // Bugfix round, "two:dcs": every frame its own yaw, so its own focus
        // alpha (two_layer_focus_alpha), and every synthetic's alpha a
        // comparison. The runtime's times step by 100 a wait within a period
        // here; before, the camera stood still but for the first two frames,
        // and a focus layer one frame behind compared equal.
        if (g_two_layer_alpha) {
            return (display_time / kFakeDisplayPeriod) * 100 +
                ((display_time % kFakeDisplayPeriod) / 100) * 3;
        }
        return (display_time / kFakeDisplayPeriod) * 100;
    }
    return display_time % kGenerationCooldownDuration;
}

[[nodiscard]] XrView fake_view_for_time(XrTime display_time, std::uint32_t index) {
    // The fake runtime advances in compact synthetic ticks, then jumps one
    // second to exercise cooldown expiry. Keep its camera values bounded
    // across that artificial timeline jump.
    const XrTime camera_time = fake_camera_time(display_time);
    const float sample = static_cast<float>(camera_time) / 1000.0F;
    const float half_yaw = sample * 0.35F;

    XrView view{XR_TYPE_VIEW};
    view.pose.orientation.y = std::sin(half_yaw);
    view.pose.orientation.w = std::cos(half_yaw);
    view.pose.position.x = sample + static_cast<float>(index) * 0.01F;
    view.pose.position.y =
        1.6F + sample * 0.02F + static_cast<float>(index) * 0.002F;
    view.pose.position.z = -sample * 0.03F;
    view.fov.angleLeft = -0.8F - sample * 0.01F - static_cast<float>(index) * 0.001F;
    view.fov.angleRight = 0.8F + sample * 0.012F + static_cast<float>(index) * 0.001F;
    view.fov.angleUp = 0.7F + sample * 0.008F;
    view.fov.angleDown = -0.7F - sample * 0.006F;
    if (g_inverted_vertical_fov) std::swap(view.fov.angleUp, view.fov.angleDown);
    return view;
}

[[nodiscard]] XrView fake_submitted_view_for_time(
    XrTime display_time,
    std::uint32_t index) {
    XrView view = fake_view_for_time(display_time, index);
    const XrTime camera_time = fake_camera_time(display_time);
    const float sample = static_cast<float>(camera_time) / 1000.0F;
    const float submitted_half_yaw = sample * 0.35F + 0.075F;
    view.pose.orientation.y = std::sin(submitted_half_yaw);
    view.pose.orientation.w = std::cos(submitted_half_yaw);
    view.pose.position.x += 0.125F;
    view.pose.position.z += 0.05F;
    view.fov.angleLeft -= 0.005F;
    view.fov.angleRight += 0.007F;
    return view;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_destroy_instance(XrInstance) {
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_create_session(
    XrInstance,
    const XrSessionCreateInfo* create_info,
    XrSession* session) {
    if (g_d3d11_bridge_mode) {
        // The bridge hands the runtime a D3D12 binding on the layer's own
        // device. A runtime creates its images on that device; so does the
        // fake, here, since it cannot know the device before this call.
        const XrGraphicsBindingD3D12KHR* binding = nullptr;
        for (auto* next = create_info
                 ? static_cast<const XrBaseInStructure*>(create_info->next)
                 : nullptr;
             next != nullptr; next = next->next) {
            if (next->type == XR_TYPE_GRAPHICS_BINDING_D3D12_KHR) {
                binding = reinterpret_cast<const XrGraphicsBindingD3D12KHR*>(next);
            }
        }
        if (binding == nullptr || binding->device == nullptr ||
            binding->queue == nullptr) {
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        }
        g_device = binding->device;
        g_queue = binding->queue;
        if (!create_fake_d3d12_images()) {
            return XR_ERROR_RUNTIME_FAILURE;
        }
        g_bridge_session_bound.store(true, std::memory_order_release);
    }
    // Bugfix round: the queue this runtime reads its images through.
    for (auto* next = create_info
             ? static_cast<const XrBaseInStructure*>(create_info->next)
             : nullptr;
         next != nullptr; next = next->next) {
        if (next->type == XR_TYPE_GRAPHICS_BINDING_D3D12_KHR) {
            g_runtime_queue =
                reinterpret_cast<const XrGraphicsBindingD3D12KHR*>(next)->queue;
        }
    }
    *session = g_session;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_enumerate_instance_extension_properties(
    const char*,
    std::uint32_t capacity,
    std::uint32_t* count,
    XrExtensionProperties* properties) {
    // D3D12 only in d3d11-bridge mode. With the bridge on by default, every
    // other D3D11 mode then runs the direct D3D11 path - the one a runtime
    // without D3D12 gets, and the one d3d11_bridge=0 selects - so both stay
    // covered.
    // DCS VR Control (0008): and XR_KHR_visibility_mask everywhere, which the
    // layer enables itself for its generated frames' final draw.
    const std::array<const char*, 3> names = g_d3d11_bridge_mode
        ? std::array<const char*, 3>{
              "XR_KHR_D3D11_enable", "XR_KHR_D3D12_enable", "XR_KHR_visibility_mask"}
        : std::array<const char*, 3>{"XR_KHR_D3D11_enable", "XR_KHR_visibility_mask", ""};
    const std::uint32_t listed = g_d3d11_bridge_mode ? 3U : 2U;
    *count = listed;
    if (capacity == 0 || properties == nullptr) {
        return XR_SUCCESS;
    }
    if (capacity < listed) {
        return XR_ERROR_SIZE_INSUFFICIENT;
    }
    for (std::uint32_t index = 0; index < listed; ++index) {
        std::strncpy(properties[index].extensionName, names[index], XR_MAX_EXTENSION_NAME_SIZE - 1);
        properties[index].extensionName[XR_MAX_EXTENSION_NAME_SIZE - 1] = '\0';
        properties[index].extensionVersion = 1;
    }
    return XR_SUCCESS;
}

// DCS VR Control (0008): a visible mesh per view - a fan of 16 triangles
// around the view's centre, radius 0.9 in tangent units (inside the fake's
// field of view, so the corners of each image are left out).
std::atomic<std::uint32_t> g_visibility_mask_calls{0};
XRAPI_ATTR XrResult XRAPI_CALL fake_get_visibility_mask(
    XrSession,
    XrViewConfigurationType configuration,
    std::uint32_t view,
    XrVisibilityMaskTypeKHR type,
    XrVisibilityMaskKHR* mask) {
    if (mask == nullptr || mask->type != XR_TYPE_VISIBILITY_MASK_KHR ||
        configuration != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO || view > 1) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    g_visibility_mask_calls.fetch_add(1, std::memory_order_relaxed);
    if (type != XR_VISIBILITY_MASK_TYPE_VISIBLE_TRIANGLE_MESH_KHR) {
        mask->vertexCountOutput = 0;
        mask->indexCountOutput = 0;
        return XR_SUCCESS;
    }
    constexpr std::uint32_t kSegments = 16;
    mask->vertexCountOutput = kSegments + 1;
    mask->indexCountOutput = kSegments * 3;
    if (mask->vertexCapacityInput == 0 && mask->indexCapacityInput == 0) {
        return XR_SUCCESS;
    }
    if (mask->vertexCapacityInput < kSegments + 1 || mask->indexCapacityInput < kSegments * 3 ||
        mask->vertices == nullptr || mask->indices == nullptr) {
        return XR_ERROR_SIZE_INSUFFICIENT;
    }
    mask->vertices[0] = {0.0F, 0.0F};
    for (std::uint32_t segment = 0; segment < kSegments; ++segment) {
        const float angle = 6.2831853F * static_cast<float>(segment) / kSegments;
        mask->vertices[segment + 1] = {0.9F * std::cos(angle), 0.9F * std::sin(angle)};
        mask->indices[segment * 3] = 0;
        mask->indices[segment * 3 + 1] = segment + 1;
        mask->indices[segment * 3 + 2] = (segment + 1) % kSegments + 1;
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_get_d3d12_graphics_requirements(
    XrInstance,
    XrSystemId,
    XrGraphicsRequirementsD3D12KHR* requirements) {
    if (requirements == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    // The adapter the application's D3D11 device lives on.
    ComPtr<IDXGIDevice> dxgi_device;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC description{};
    if (g_d3d11_device &&
        SUCCEEDED(g_d3d11_device.As(&dxgi_device)) &&
        SUCCEEDED(dxgi_device->GetAdapter(adapter.GetAddressOf())) &&
        SUCCEEDED(adapter->GetDesc(&description))) {
        requirements->adapterLuid = description.AdapterLuid;
    }
    requirements->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_destroy_session(XrSession) {
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_begin_session(XrSession, const XrSessionBeginInfo*) {
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_end_session(XrSession) {
    return XR_SUCCESS;
}

// dcs-latency: blocks like a runtime pacing to its display, to the next tick
// of a kFakeDisplayPeriod grid, so the wall clock and the display times the
// fake hands out advance together and a release delay means what it would on
// a headset. A high-resolution timer: a sleep rounds up to the system tick.
// DCS Control (0059): returns the grid points passed since the last wait (1
// but on g_fixed_display_grid, where a late call skips them).
std::int64_t pace_like_a_display() {
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
    static std::mutex pace_mutex;
    static std::chrono::steady_clock::time_point next_tick{};
    static std::int64_t last_tick_index = 0; // 0059
    static HANDLE timer = [] {
        HANDLE created = CreateWaitableTimerExW(
            nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
            TIMER_ALL_ACCESS);
        return created != nullptr
            ? created
            : CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    }();
    std::chrono::steady_clock::time_point target{};
    std::int64_t advanced = 1;
    {
        std::scoped_lock lock(pace_mutex);
        const auto now = std::chrono::steady_clock::now();
        if (g_fixed_display_grid) {
            // DCS Control (0059): the next grid point after now.
            std::int64_t origin = g_grid_origin_ns.load(std::memory_order_acquire);
            if (origin == 0) {
                origin = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    now.time_since_epoch()).count();
                g_grid_origin_ns.store(origin, std::memory_order_release);
            }
            const std::int64_t since =
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    now.time_since_epoch()).count() - origin;
            const std::int64_t index = since / kFakeDisplayPeriod + 1;
            advanced = last_tick_index != 0 && index > last_tick_index
                ? index - last_tick_index
                : 1;
            last_tick_index = std::max(last_tick_index, index);
            target = std::chrono::steady_clock::time_point(std::chrono::nanoseconds(
                origin + last_tick_index * kFakeDisplayPeriod));
        } else {
            if (next_tick < now) {
                next_tick = now;
            }
            next_tick += std::chrono::nanoseconds(g_fake_period.load()); // 0290
            target = next_tick;
        }
    }
    const auto remaining = target - std::chrono::steady_clock::now();
    if (timer != nullptr && remaining > std::chrono::nanoseconds::zero()) {
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(remaining).count() / 100);
        if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
            WaitForSingleObject(timer, INFINITE);
        }
    }
    return advanced;
}

void precise_sleep(std::chrono::nanoseconds duration);

// DCS Control (0134): this process's threads one step above other background
// work. The scenarios here run in real time against the fake runtime's 10 ms
// period, and their "GPU" is WARP, which renders on threads of this process.
// The build scripts run the tests at BelowNormal; beside CPU-bound work at the
// same class (another build, an agent's suite: 2026-11-29, 14 busy loops)
// every thread here shared the CPUs with it, and the test application's frames
// took 100-150 ms of CPU and 145-210 ms of GPU (1-1.5 ms and 3 ms idle): seven
// frames a second, slots missed throughout, so dcs-cadence-exit / -stall never
// reached 1X and dcs-triple-shrink never had a first synthetic to spare. The
// layer's gates refused rightly: what was measured was the machine.
//
// While the process's class is BelowNormal or Idle, each of its threads is
// raised one step, once, from THREAD_PRIORITY_LOWEST..NORMAL (WARP's workers
// and the layer's threads by a sweep every 50 ms, the threads this file starts
// per frame as they start: lift_current_thread). A normal thread then runs at
// 7: above the 6 of background work at the same class, below the 8 of a
// Normal-class program's, so the user's programs still come first. A thread
// already above normal is left as it is, and the layer's own threads keep
// their order. At Normal or above nothing changes; XRFG_TEST_NO_PRIORITY_LIFT=1
// turns it off (to measure the difference). The test application only: the
// layer is not touched.
std::atomic<bool> g_priority_lift_active{false};
// The threads raised, by id, so that none is raised twice (by the sweep and
// by itself). An id that left the last snapshot is forgotten, so a thread
// that reuses it is raised in turn.
std::mutex g_priority_lift_mutex;
std::vector<DWORD> g_priority_lifted;

void lift_thread_once(DWORD id, HANDLE thread) noexcept {
    try {
        std::scoped_lock lock(g_priority_lift_mutex);
        if (std::find(g_priority_lifted.begin(), g_priority_lifted.end(), id) !=
            g_priority_lifted.end()) {
            return;
        }
        g_priority_lifted.push_back(id);
    } catch (...) {
        return;
    }
    const int priority = GetThreadPriority(thread);
    if (priority >= THREAD_PRIORITY_LOWEST && priority <= THREAD_PRIORITY_NORMAL) {
        SetThreadPriority(thread, priority + 1);
    }
}

void lift_current_thread() noexcept {
    if (g_priority_lift_active.load(std::memory_order_acquire)) {
        lift_thread_once(GetCurrentThreadId(), GetCurrentThread());
    }
}

class BackgroundPriorityLift {
public:
    BackgroundPriorityLift() {
        const DWORD priority_class = GetPriorityClass(GetCurrentProcess());
        if ((priority_class != BELOW_NORMAL_PRIORITY_CLASS &&
             priority_class != IDLE_PRIORITY_CLASS) ||
            GetEnvironmentVariableA("XRFG_TEST_NO_PRIORITY_LIFT", nullptr, 0) != 0) {
            return;
        }
        g_priority_lift_active.store(true, std::memory_order_release);
        sweep(); // the main thread and whatever the loader started
        thread_ = std::thread([this] { loop(); });
    }
    BackgroundPriorityLift(const BackgroundPriorityLift&) = delete;
    BackgroundPriorityLift& operator=(const BackgroundPriorityLift&) = delete;
    ~BackgroundPriorityLift() {
        {
            std::scoped_lock lock(mutex_);
            stop_ = true;
        }
        condition_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

private:
    void loop() {
        std::unique_lock lock(mutex_);
        while (!condition_.wait_for(lock, std::chrono::milliseconds(50), [&] { return stop_; })) {
            lock.unlock();
            sweep();
            lock.lock();
        }
    }
    void sweep() noexcept {
        // The ids recorded before the snapshot: one of those missing from it
        // has ended. One recorded after it (a thread raising itself
        // meanwhile) is kept until the next sweep sees it.
        std::vector<DWORD> before;
        try {
            std::scoped_lock lock(g_priority_lift_mutex);
            before = g_priority_lifted;
        } catch (...) {
            return;
        }
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE) {
            return;
        }
        const DWORD process = GetCurrentProcessId();
        try {
            std::vector<DWORD> present;
            THREADENTRY32 entry{};
            entry.dwSize = sizeof(entry);
            for (BOOL more = Thread32First(snapshot, &entry); more;
                 more = Thread32Next(snapshot, &entry)) {
                if (entry.th32OwnerProcessID == process) {
                    present.push_back(entry.th32ThreadID);
                    if (const HANDLE thread = OpenThread(
                            THREAD_QUERY_LIMITED_INFORMATION | THREAD_SET_LIMITED_INFORMATION,
                            FALSE, entry.th32ThreadID);
                        thread != nullptr) {
                        lift_thread_once(entry.th32ThreadID, thread);
                        CloseHandle(thread);
                    }
                }
                entry.dwSize = sizeof(entry);
            }
            std::scoped_lock lock(g_priority_lift_mutex);
            std::erase_if(g_priority_lifted, [&](DWORD id) {
                return std::find(before.begin(), before.end(), id) != before.end() &&
                    std::find(present.begin(), present.end(), id) == present.end();
            });
        } catch (...) {
        }
        CloseHandle(snapshot);
    }

    std::mutex mutex_;
    std::condition_variable condition_;
    bool stop_{};
    std::thread thread_;
};

// DCS VR Control (0004): the dcs-throughput scenarios' wait thread, made
// once. Run behaves as a std::thread running the job (join() included): on
// this thread when one is given, on a thread of its own otherwise.
class PersistentWaitThread {
public:
    PersistentWaitThread() : thread_([this] { loop(); }) {}
    PersistentWaitThread(const PersistentWaitThread&) = delete;
    PersistentWaitThread& operator=(const PersistentWaitThread&) = delete;
    ~PersistentWaitThread() {
        {
            std::scoped_lock lock(mutex_);
            stop_ = true;
        }
        condition_.notify_all();
        thread_.join();
    }
    class Run {
    public:
        Run(PersistentWaitThread* owner, std::function<void()> job) : owner_(owner) {
            if (owner_ != nullptr) {
                std::scoped_lock lock(owner_->mutex_);
                owner_->job_ = std::move(job);
                owner_->done_ = false;
                owner_->condition_.notify_all();
            } else {
                thread_ = std::thread(std::move(job));
            }
        }
        Run(const Run&) = delete;
        Run& operator=(const Run&) = delete;
        void join() {
            if (owner_ != nullptr) {
                std::unique_lock lock(owner_->mutex_);
                owner_->condition_.wait(lock, [&] { return owner_->done_; });
            } else if (thread_.joinable()) {
                thread_.join();
            }
        }

    private:
        PersistentWaitThread* owner_{};
        std::thread thread_;
    };

private:
    void loop() {
        std::unique_lock lock(mutex_);
        for (;;) {
            condition_.wait(lock, [&] { return stop_ || static_cast<bool>(job_); });
            if (stop_) {
                return;
            }
            auto job = std::move(job_);
            job_ = nullptr;
            lock.unlock();
            job();
            lock.lock();
            done_ = true;
            condition_.notify_all();
        }
    }
    std::mutex mutex_;
    std::condition_variable condition_;
    std::function<void()> job_;
    bool done_{true};
    bool stop_{};
    std::thread thread_;
};
std::unique_ptr<PersistentWaitThread> g_persistent_wait_thread;
bool g_persistent_wait_mode = false; // DCS Control (0134): the scenarios that use it

// DCS VR Control (0004): a GPU that takes a set time per frame, for the
// dcs-throughput scenarios. submit() puts a wait on the application's queue
// for a fence value this thread signals once the work would be done: a set
// time after the later of the submission and the previous frame's work.
class GpuWorkSimulator {
public:
    bool initialize() {
        if (!g_device || !g_queue ||
            FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence_.GetAddressOf())))) {
            return false;
        }
        thread_ = std::thread([this] { run(); });
        return true;
    }
    GpuWorkSimulator() = default;
    GpuWorkSimulator(const GpuWorkSimulator&) = delete;
    GpuWorkSimulator& operator=(const GpuWorkSimulator&) = delete;
    ~GpuWorkSimulator() {
        {
            std::scoped_lock lock(mutex_);
            stop_ = true;
        }
        condition_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
        // Nothing may stay blocked on the queue behind a value never signalled.
        if (fence_) {
            fence_->Signal(next_value_);
        }
    }
    bool submit(std::chrono::nanoseconds work) {
        const auto now = std::chrono::steady_clock::now();
        std::uint64_t value = 0;
        {
            std::scoped_lock lock(mutex_);
            const auto start = std::max(now, last_done_);
            last_done_ = start + work;
            value = next_value_++;
            pending_.emplace_back(value, last_done_);
        }
        condition_.notify_one();
        return SUCCEEDED(g_queue->Wait(fence_.Get(), value));
    }

private:
    void run() {
        for (;;) {
            std::unique_lock lock(mutex_);
            condition_.wait(lock, [&] { return stop_ || !pending_.empty(); });
            if (stop_) {
                return;
            }
            const auto [value, done] = pending_.front();
            const auto now = std::chrono::steady_clock::now();
            if (now < done) {
                lock.unlock();
                precise_sleep(done - now);
                continue;
            }
            pending_.pop_front();
            lock.unlock();
            fence_->Signal(value);
        }
    }
    ComPtr<ID3D12Fence> fence_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable condition_;
    std::deque<std::pair<std::uint64_t, std::chrono::steady_clock::time_point>> pending_;
    std::chrono::steady_clock::time_point last_done_{};
    std::uint64_t next_value_{1};
    bool stop_{};
};
std::unique_ptr<GpuWorkSimulator> g_gpu_simulator;

// A sleep that is not rounded up to the system tick.
void precise_sleep(std::chrono::nanoseconds duration) {
    static thread_local HANDLE timer = [] {
        HANDLE created = CreateWaitableTimerExW(
            nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
            TIMER_ALL_ACCESS);
        return created != nullptr
            ? created
            : CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    }();
    if (timer == nullptr || duration <= std::chrono::nanoseconds::zero()) {
        return;
    }
    LARGE_INTEGER due{};
    due.QuadPart = -static_cast<LONGLONG>(duration.count() / 100);
    if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
        WaitForSingleObject(timer, INFINITE);
    }
}

XRAPI_ATTR XrResult XRAPI_CALL fake_wait_frame(
    XrSession,
    const XrFrameWaitInfo*,
    XrFrameState* frame_state) {
    if (frame_state == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    const std::uint32_t wait_call =
        g_wait_frame_calls.fetch_add(1, std::memory_order_relaxed) + 1;
    record_frame_call_thread();
    // A SteamVR configuration that paces the application: the wait blocks for
    // most of a display period, so the layer's pacing measurement finds
    // nothing to correct and this mode stays on the inline path. The internal
    // second cycle is deliberately not slowed - that is the other quirk, and
    // the steamvr-presenter mode covers it.
    if (g_steamvr_runtime_mode && !g_steamvr_presenter_mode &&
        !g_application_in_end_frame.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(7));
    }
    // The throttled inline cycle, as in steamvr-presenter: on any other
    // session this promotes a presenter thread.
    if (g_single_threaded_mode &&
        g_application_in_end_frame.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(7));
    }
    if (g_steamvr_presenter_mode) {
        if (GetCurrentThreadId() == g_test_application_thread_id &&
            g_application_in_end_frame.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(7));
        } else if (GetCurrentThreadId() != g_test_application_thread_id) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    // DCS Control (0029): dcs-presenter-stall's one stall.
    // DCS Control (0288): and those of XRFG_TEST_LIVE_FLOW.
    if ((g_presenter_stall_mode || g_deep_hold_mode) &&
        GetCurrentThreadId() != g_test_application_thread_id &&
        GetCurrentThreadId() !=
            g_application_wait_thread_id.load(std::memory_order_acquire)) {
        if (const int stall = g_presenter_stall_ms.exchange(0); stall > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(stall));
        }
    }
    std::int64_t grid_points = 1; // DCS Control (0059)
    XrDuration reported_period = g_fake_period.load(); // 0290
    if (g_display_latency_mode &&
        GetCurrentThreadId() != g_test_application_thread_id) {
        grid_points = pace_like_a_display();
        static int waits = 0;
        if (const int every = g_fake_miss_every.load(); every > 0 && ++waits % every == 0) { // 0290
            static_cast<void>(pace_like_a_display());
            g_next_display_time += reported_period;
            reported_period *= 2;
        }
    }
    if (g_flight_simulator_mode &&
        GetCurrentThreadId() != g_test_application_thread_id) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (g_wait_begin_handoff_mode.load(std::memory_order_acquire) &&
        g_wait_begin_handoff_calls.fetch_add(1, std::memory_order_acq_rel) == 1) {
        g_second_handoff_wait_entered.store(true, std::memory_order_release);
        const auto escape_deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
        while (!g_allow_second_handoff_wait_return.load(std::memory_order_acquire) &&
               std::chrono::steady_clock::now() < escape_deadline) {
            std::this_thread::yield();
        }
    }
    if (g_fail_next_wait_frame.exchange(false, std::memory_order_acq_rel)) {
        if (!g_log_path.empty()) {
            std::ofstream stream(g_log_path, std::ios::out | std::ios::app);
            stream << "[XRFG-FAKE] downstream wait frame failed\n";
        }
        return XR_ERROR_RUNTIME_FAILURE;
    }
    // DCS Control (0059): a skipped grid point is a slot the display went
    // past (fixed grid only; 1 otherwise).
    if (g_fixed_display_grid && grid_points > 1) {
        g_next_display_time += kFakeDisplayPeriod * (grid_points - 1);
    }
    static XrTime last_predicted = 0;
    if (GetCurrentThreadId() != g_test_application_thread_id &&
        g_repeat_prediction.exchange(false)) {
        g_next_display_time = last_predicted + 1;
    }
    last_predicted = g_next_display_time;
    frame_state->predictedDisplayTime = g_next_display_time;
    frame_state->predictedDisplayPeriod = reported_period;
    frame_state->shouldRender =
        g_next_wait_should_not_render.exchange(false, std::memory_order_acq_rel)
            ? XR_FALSE
            : XR_TRUE;
    g_next_display_time += g_flight_simulator_mode
        ? kFakeDisplayPeriod * 3
        : g_display_latency_mode ? g_fake_period.load() : 100;
    {
        std::scoped_lock lock(g_frame_loop_mutex);
        if (!g_waited_display_times.empty()) {
            g_waits_while_unbegun.fetch_add(1, std::memory_order_relaxed);
            if (!g_log_path.empty()) {
                std::ofstream stream(g_log_path, std::ios::out | std::ios::app);
                stream << "[XRFG-FAKE] wait frame while a waited frame is "
                          "not begun\n";
            }
            return XR_ERROR_RUNTIME_FAILURE;
        }
        g_waited_display_times.push_back(frame_state->predictedDisplayTime);
        g_waited_by_thread.push_back(GetCurrentThreadId());
    }
    if (!g_log_path.empty()) {
        std::ofstream stream(g_log_path, std::ios::out | std::ios::app);
        stream << "[XRFG-FAKE] downstream wait frame time="
               << frame_state->predictedDisplayTime << '\n';
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_get_instance_properties(
    XrInstance,
    XrInstanceProperties* properties) {
    if (properties == nullptr ||
        properties->type != XR_TYPE_INSTANCE_PROPERTIES) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    properties->runtimeVersion = XR_MAKE_VERSION(1, 0, 0);
    strcpy_s(
        properties->runtimeName,
        g_steamvr_runtime_mode
            ? "SteamVR/OpenXR : XRFG fake lighthouse"
            : "XRFG fake runtime");
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_begin_frame(XrSession, const XrFrameBeginInfo*) {
    g_begin_frame_calls.fetch_add(1, std::memory_order_relaxed);
    record_frame_call_thread();
    if (g_throw_from_begin_frame) {
        throw std::runtime_error("intentional fake-runtime exception");
    }
    // DCS Control (0079): dcs-cadence-limit's slow slot: every so many of
    // the presenter's frames the runtime takes 6 ms over xrBeginFrame, so
    // what that slot shows is handed over 6 ms after its wait - a missed
    // slot whatever the cadence and whichever frame it is.
    if (const int every = g_c23_skip_every.load(std::memory_order_acquire);
        every > 0 && GetCurrentThreadId() != g_test_application_thread_id &&
        GetCurrentThreadId() !=
            g_application_wait_thread_id.load(std::memory_order_acquire)) {
        static std::atomic<int> c23_begins{0};
        if (c23_begins.fetch_add(1, std::memory_order_relaxed) % every == every - 1) {
            g_c23_skipped.fetch_add(1, std::memory_order_relaxed);
            precise_sleep(std::chrono::milliseconds(6));
        }
    }
    if (std::int64_t from = g_begin_held_from_ns.load(std::memory_order_acquire);
        from != 0 && GetCurrentThreadId() != g_test_application_thread_id &&
        std::chrono::steady_clock::now().time_since_epoch() >= std::chrono::nanoseconds(from) &&
        g_begin_held_from_ns.compare_exchange_strong(from, 0)) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
        while (!g_application_in_end_frame.load(std::memory_order_acquire) &&
               std::chrono::steady_clock::now() < until) {
            precise_sleep(std::chrono::microseconds(200));
        }
        precise_sleep(std::chrono::milliseconds(3));
        g_begins_held.fetch_add(1, std::memory_order_relaxed);
    }
    XrTime begun_time = 0;
    {
        std::scoped_lock lock(g_frame_loop_mutex);
        if (g_begun_display_time || g_waited_display_times.empty()) {
            return XR_ERROR_CALL_ORDER_INVALID;
        }
        begun_time = g_waited_display_times.front();
        g_waited_display_times.pop_front();
        g_begun_display_time = begun_time;
        const DWORD waited_by = g_waited_by_thread.front();
        g_waited_by_thread.pop_front();
        const DWORD beginner = GetCurrentThreadId();
        const auto is_application_thread = [](DWORD thread) {
            return thread == g_test_application_thread_id ||
                thread == g_application_wait_thread_id.load(
                              std::memory_order_acquire);
        };
        if (is_application_thread(waited_by) &&
            !is_application_thread(beginner)) {
            g_presenter_begun_application_waits.fetch_add(
                1, std::memory_order_relaxed);
        }
    }
    if (!g_log_path.empty()) {
        std::ofstream stream(g_log_path, std::ios::out | std::ios::app);
        stream << "[XRFG-FAKE] downstream begin frame time=" << begun_time << '\n';
    }
    return XR_SUCCESS;
}

// DCS Control (0291): the runtime takes the image the application released
// last. Its queue may not get here before that release's own GPU work is done.
void hold_panel_check_order() {
    if (!g_hold_panel_gpu || !g_runtime_queue || !g_hold_panel_done) {
        return;
    }
    static ComPtr<ID3D12Fence> reached;
    static std::uint64_t number = 0;
    const std::uint64_t released = g_hold_panel_released.load(std::memory_order_acquire);
    if (g_hold_panel_done->GetCompletedValue() >= released) {
        return;
    }
    if ((!reached && FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(reached.GetAddressOf())))) ||
        FAILED(g_runtime_queue->Signal(reached.Get(), ++number))) {
        return;
    }
    g_hold_panel_checked.fetch_add(1);
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(3);
    while (reached->GetCompletedValue() < number && std::chrono::steady_clock::now() < until) {
        std::this_thread::yield();
    }
    if (reached->GetCompletedValue() >= number && g_hold_panel_done->GetCompletedValue() < released) {
        g_hold_panel_unordered.fetch_add(1);
    }
}

// DCS Control (0263): XRFG_TEST_REFUSE_SUBMISSIONS="n,n,...[,repeat]": the
// runtime refuses these of the presenter's submissions with a projection
// (counted from 1) as an invalid layer, and with `repeat` the first real frame
// submitted a second time after the 400th. The frame is over all the same.
// DCS Control (0291): with `panel` every real frame with a panel submitted a
// second time after the 400th, as a handle that is not valid any more; with
// `panel_seed` every one before (the presenter's first, of the frame it started
// with); with `panel_slot` every one but that first.
[[nodiscard]] bool hold_panel_refused() {
    char text[256]{};
    const DWORD length = GetEnvironmentVariableA("XRFG_TEST_REFUSE_SUBMISSIONS", text, sizeof(text));
    return length != 0 && length < sizeof(text) && std::strstr(text, "panel") != nullptr;
}

[[nodiscard]] bool refuse_submission(EndFrameRecord& record) {
    static const std::string plan = [] {
        char text[256]{};
        const DWORD length = GetEnvironmentVariableA("XRFG_TEST_REFUSE_SUBMISSIONS", text, sizeof(text));
        return length != 0 && length < sizeof(text) ? "," + std::string(text) + "," : std::string();
    }();
    if ((plan.empty() && g_hold_panel == XR_TYPE_UNKNOWN) || record.target == SubmittedTarget::none || // 0291
        GetCurrentThreadId() == g_test_application_thread_id) {
        return false;
    }
    // The presenter's thread alone from here.
    static std::uint32_t count = 0;
    static bool repeat_refused = false;
    static std::optional<float> last_real;
    static XrSwapchain last_named = XR_NULL_HANDLE;
    record.presenter_submission = ++count;
    const bool repeat = record.target == SubmittedTarget::current && last_real == record.poses[0].position.x;
    // DCS Control (0291): and of the same private image: two frames told
    // times a nanosecond apart have one pose, too.
    const bool same_image = repeat && last_named == record.current_named;
    if (record.target == SubmittedTarget::current) {
        last_real = record.poses[0].position.x;
        last_named = record.current_named;
    }
    if (record.panel_layer_count != 0) { // DCS Control (0291)
        hold_panel_read(same_image ? kPanelRepeat : kPanelQueued);
    }
    if (same_image && record.panel_layer_count != 0) { // DCS Control (0291)
        hold_panel_check_order();
        if (int armed = 1; g_hold_panel_inside.compare_exchange_strong(armed, 2)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            if (g_hold_panel_destroyed.load()) {
                ++g_submission_after_destroy;
            } else {
                hold_panel_read(kPanelLeaving);
            }
            g_hold_panel_inside.store(3);
        }
        if (plan.find(count > 400U ? ",panel," : ",panel_seed,") != std::string::npos ||
            (count > 2U && plan.find(",panel_slot,") != std::string::npos)) return true;
    }
    if (plan.find("," + std::to_string(count) + ",") != std::string::npos) return true;
    if (repeat && count > 400U && !repeat_refused && plan.find(",repeat,") != std::string::npos) {
        repeat_refused = true;
        return true;
    }
    return false;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_end_frame(
    XrSession,
    const XrFrameEndInfo* end_info) {
    g_end_frame_calls.fetch_add(1, std::memory_order_relaxed);
    record_frame_call_thread();
    {
        std::scoped_lock lock(g_frame_loop_mutex);
        if (!g_begun_display_time || end_info == nullptr ||
            // dcs-d3d11: after the inline cycle adopts the application's
            // held wait, the application labels its frame with the wait it
            // was given while the runtime begun the replacement; a runtime
            // accepts any displayTime, and so does the fake here.
            (!g_flight_simulator_mode &&
             !g_uevr_pipelined_display_time_mode && !g_dcs_d3d11_mode &&
             end_info->displayTime != *g_begun_display_time)) {
            return XR_ERROR_CALL_ORDER_INVALID;
        }
        g_begun_display_time.reset();
    }
    if (GetCurrentThreadId() != g_test_application_thread_id) {
        if (const int late = g_presenter_end_late_ms.exchange(0); late > 0) {
            precise_sleep(std::chrono::milliseconds(late));
        }
    }
    if (g_two_layer_mode) {
        two_layer_check(end_info);
    }
    EndFrameRecord record{};
    record.display_time = end_info->displayTime;
    record.layer_count = end_info->layerCount;
    bool saw_projection = false;
    bool saw_passthrough = false;
    std::uint32_t recorded_views = 0;
    if (end_info != nullptr && end_info->layers != nullptr) {
        for (std::uint32_t layer_index = 0; layer_index < end_info->layerCount; ++layer_index) {
            const auto* layer = end_info->layers[layer_index];
            if (layer == g_expected_passthrough_layer) {
                record.passthrough_layer_preserved = true;
                record.passthrough_layer_index = layer_index;
            }
            saw_passthrough = saw_passthrough ||
                (layer != nullptr && layer->type == XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB);
            if (layer != nullptr &&
                layer->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
                ++record.quad_layer_count;
                record.quad_layer_index = layer_index;
            }
            // DCS Control (0291): nothing given back, by its swapchain or space.
            if (g_hold_panel != XR_TYPE_UNKNOWN && layer != nullptr && layer->type == g_hold_panel) {
                ++record.panel_layer_count;
                const XrSwapchain named = layer->type == XR_TYPE_COMPOSITION_LAYER_QUAD
                    ? reinterpret_cast<const XrCompositionLayerQuad*>(layer)->subImage.swapchain
                    : layer->type == XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR
                        ? reinterpret_cast<const XrCompositionLayerCylinderKHR*>(layer)->subImage.swapchain
                        : reinterpret_cast<const XrCompositionLayerCubeKHR*>(layer)->swapchain;
                if (named != g_application_unused_swapchain || g_hold_panel_destroyed.load() ||
                    layer->space != g_valid_composition_space.load(std::memory_order_acquire)) {
                    ++g_submission_after_destroy;
                    return XR_ERROR_HANDLE_INVALID;
                }
            }
            if (layer == nullptr || layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
                continue;
            }
            const auto* projection =
                reinterpret_cast<const XrCompositionLayerProjection*>(layer);
            record.space = projection->space;
            if (projection->viewCount == 0 || projection->views == nullptr) {
                record.target = SubmittedTarget::mixed;
                continue;
            }
            for (std::uint32_t view_index = 0; view_index < projection->viewCount; ++view_index) {
                saw_projection = true;
                for (const auto* chained = static_cast<const XrBaseInStructure*>(
                         projection->views[view_index].next);
                     chained != nullptr; chained = chained->next) {
                    if (chained->type == XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR &&
                        reinterpret_cast<const XrCompositionLayerDepthInfoKHR*>(chained)
                                ->subImage.swapchain == g_application_depth_swapchain) {
                        g_private_depth_submissions.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                XrSwapchain handle = projection->views[view_index].subImage.swapchain;
                // DCS Control (0099): a composed frame is of its periphery image's kind.
                if (handle == g_composed_swapchain) {
                    handle = g_last_released_periphery.load(std::memory_order_acquire);
                }
                // DCS Control (0034): the second synthetic slot shown.
                if (handle == g_synthetic_swapchain_b && view_index == 0) {
                    g_synthetic_b_end_frames.fetch_add(1, std::memory_order_relaxed);
                }
                const SubmittedTarget view_target =
                    is_application_swapchain(handle)
                        ? SubmittedTarget::original
                        : is_current_swapchain(handle)
                              ? SubmittedTarget::current
                              : is_synthetic_swapchain(handle)
                                    ? SubmittedTarget::synthetic
                                    : SubmittedTarget::mixed;
                if (record.target == SubmittedTarget::none) {
                    record.target = view_target;
                } else if (record.target != view_target) {
                    record.target = SubmittedTarget::mixed;
                }
                // DCS Control (0050).
                if (view_index == 0 && recorded_views == 0 &&
                    is_current_swapchain(handle)) {
                    record.current_named = handle;
                    record.current_named_acquires = current_acquires(handle, false);
                }
                if (recorded_views < record.poses.size()) {
                    record.poses[recorded_views] = projection->views[view_index].pose;
                    record.fovs[recorded_views] = projection->views[view_index].fov;
                    record.image_rects[recorded_views] =
                        projection->views[view_index].subImage.imageRect;
                    ++recorded_views;
                }
            }
        }
    }
    if (saw_passthrough) {
        ++(saw_projection && record.panel_layer_count != 0 ? g_passthrough_whole : g_passthrough_short);
    }
    if (!saw_projection && end_info->layerCount != 0) {
        record.target = SubmittedTarget::mixed;
    }
    // DCS VR Control (0006): see g_bridge_named_stale.
    if (g_d3d11_bridge_mode && record.target == SubmittedTarget::original) {
        const int index =
            bridge_runtime_index(g_bridge_last_index.load(std::memory_order_acquire));
        const int expected = g_bridge_last_red.load(std::memory_order_acquire);
        if (index >= 0 && expected >= 0 &&
            static_cast<std::size_t>(index) < g_application_swapchain_images.size()) {
            std::uint8_t found = 0;
            g_bridge_named_checks.fetch_add(1, std::memory_order_relaxed);
            if (!d3d12_image_first_red(
                    g_application_swapchain_images[static_cast<std::size_t>(index)].Get(),
                    &found) ||
                found != static_cast<std::uint8_t>(expected)) {
                g_bridge_named_stale.fetch_add(1, std::memory_order_relaxed);
                if (!g_log_path.empty()) {
                    std::ofstream stream(g_log_path, std::ios::out | std::ios::app);
                    stream << "[XRFG-FAKE] application image stale at submission: index="
                           << index << " expected=" << expected
                           << " found=" << static_cast<int>(found) << '\n';
                }
            }
        }
    }
    if (g_flight_simulator_mode &&
        g_delay_composition_validation.exchange(
            false,
            std::memory_order_acq_rel)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (g_destroy_pending_swapchain && saw_projection &&
        g_swapchain_destroyed.load(std::memory_order_acquire)) {
        ++g_submission_after_destroy;
        return XR_ERROR_HANDLE_INVALID;
    }
    if ((g_destroy_pending_space || g_deep_hold_mode) && saw_projection && // 0050
        record.space != g_valid_composition_space.load(std::memory_order_acquire)) {
        ++g_submission_after_destroy;
        return XR_ERROR_HANDLE_INVALID;
    }
    // DCS Control (0050): nothing with a projection after the application's
    // swapchain went (its private swapchains go first).
    if (g_deep_hold_destroy_check.load(std::memory_order_acquire) && saw_projection &&
        g_swapchain_destroyed.load(std::memory_order_acquire)) {
        ++g_submission_after_destroy;
        return XR_ERROR_HANDLE_INVALID;
    }
    if (g_flight_simulator_mode && saw_projection &&
        record.space !=
            g_valid_composition_space.load(std::memory_order_acquire)) {
        return XR_ERROR_HANDLE_INVALID;
    }
    // DCS Control (0079): dcs-cadence-held: the presenter's xrEndFrame for
    // a frame's first synthetic (a synthetic after a real frame) returns
    // only once its output is written, taken as g_c23_hold_ns after the
    // application entered the xrEndFrame of the frame it belongs to.
    if ((g_c23_held_mode || g_c23_fixed_mode) && // 0131
        GetCurrentThreadId() != g_test_application_thread_id &&
        (record.target == SubmittedTarget::synthetic ||
         record.target == SubmittedTarget::current)) {
        static bool last_was_real = true;
        const bool first_synthetic =
            record.target == SubmittedTarget::synthetic && last_was_real;
        last_was_real = record.target == SubmittedTarget::current;
        const std::int64_t hold = g_c23_hold_ns.load(std::memory_order_acquire);
        if (first_synthetic && hold > 0) {
            const std::int64_t until =
                g_last_end_entered_ns.load(std::memory_order_acquire) + hold;
            const std::int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            if (until > now && until - now < 100'000'000) {
                g_c23_held_calls.fetch_add(1, std::memory_order_relaxed);
                if (until - now >= 5'000'000) {
                    g_c23_held_long.fetch_add(1, std::memory_order_relaxed);
                }
                precise_sleep(std::chrono::nanoseconds(until - now));
            }
        }
    }
    if (refuse_submission(record)) { // DCS Control (0263)
        return record.panel_layer_count != 0 ? XR_ERROR_HANDLE_INVALID : XR_ERROR_LAYER_INVALID; // 0291
    }
    bool shown_again = false;
    {
        std::scoped_lock lock(g_end_records_mutex);
        shown_again = record.target == SubmittedTarget::current && !g_end_records.empty() &&
            g_end_records.back().current_named == record.current_named;
        g_end_records.push_back(record);
    }
    if ((record.target == SubmittedTarget::current || g_arm_refused_mode) &&
        GetCurrentThreadId() != g_test_application_thread_id) {
        if (const int stall = g_presenter_stall_end_ms.exchange(0); stall > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(stall));
        }
    }
    if (shown_again && g_stall_next_repeat.exchange(false)) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (std::chrono::steady_clock::now() < until &&
               (!g_application_in_end_frame.load(std::memory_order_acquire) ||
                std::chrono::steady_clock::now().time_since_epoch() -
                        std::chrono::nanoseconds(g_last_end_entered_ns.load(std::memory_order_acquire)) <
                    std::chrono::milliseconds(150))) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    // DCS Control (0059): the presenter's submissions, timed.
    if (g_cadence_jitter_shape && GetCurrentThreadId() != g_test_application_thread_id) {
        std::scoped_lock lock(g_presenter_end_mutex);
        g_presenter_end_times.push_back(std::chrono::steady_clock::now());
    }
    if (end_info->displayTime == g_block_atomic_end_time.load(std::memory_order_acquire) &&
        g_block_atomic_end.exchange(false, std::memory_order_acq_rel)) {
        g_atomic_end_entered.store(true, std::memory_order_release);
        while (!g_allow_atomic_end_return.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
    }
    XrTime delayed_time = end_info->displayTime;
    if (g_delay_end_time.compare_exchange_strong(
            delayed_time, 0, std::memory_order_acq_rel)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    if (!g_log_path.empty()) {
        const char* target =
            record.target == SubmittedTarget::original
                ? "original"
                : record.target == SubmittedTarget::current
                      ? "current"
                      : record.target == SubmittedTarget::synthetic
                            ? "synthetic"
                            : record.target == SubmittedTarget::none ? "none" : "mixed";
        std::ofstream stream(g_log_path, std::ios::out | std::ios::app);
        stream << "[XRFG-FAKE] downstream end frame target=" << target
               << " time=" << end_info->displayTime
               << " layers=" << end_info->layerCount
               << " pose_x=" << record.poses[0].position.x << ','
               << record.poses[1].position.x
               << '\n';
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_locate_views(
    XrSession,
    const XrViewLocateInfo* locate_info,
    XrViewState* view_state,
    std::uint32_t view_capacity_input,
    std::uint32_t* view_count_output,
    XrView* views) {
    if (locate_info == nullptr || view_state == nullptr || view_count_output == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    g_locate_views_calls.fetch_add(1, std::memory_order_relaxed);
    {
        std::scoped_lock lock(g_locate_records_mutex);
        g_locate_records.push_back({
            locate_info->displayTime,
            locate_info->space,
            locate_info->viewConfigurationType,
        });
    }
    if (!g_log_path.empty()) {
        std::ofstream stream(g_log_path, std::ios::out | std::ios::app);
        stream << "[XRFG-FAKE] downstream locate views time="
               << locate_info->displayTime << " space=" << locate_info->space
               << " config=" << locate_info->viewConfigurationType << '\n';
    }
    *view_count_output = 2;
    view_state->viewStateFlags =
        XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
    if (view_capacity_input >= 2 && views != nullptr) {
        for (std::uint32_t index = 0; index < 2; ++index) {
            const XrView sample = fake_view_for_time(locate_info->displayTime, index);
            views[index].pose = sample.pose;
            views[index].fov = sample.fov;
        }
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_create_swapchain(
    XrSession,
    const XrSwapchainCreateInfo* create_info,
    XrSwapchain* swapchain) {
    // DCS Control (0050): dcs-async-arm: a private swapchain (only the layer
    // asks for a transfer destination) takes the runtime this long.
    if (g_slow_private_create_ms > 0 && create_info != nullptr &&
        (create_info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) != 0) {
        // Bugfix round: and who else is making this layer's meanwhile.
        const std::size_t side = create_info->width == 8 ? 1U : 0U;
        if (g_two_layer_mode &&
            g_two_layer_side_creating[side].fetch_add(1, std::memory_order_acq_rel) > 0) {
            g_two_layer_created_beside.fetch_add(1, std::memory_order_relaxed);
        }
        g_two_layer_creating.fetch_add(1, std::memory_order_acq_rel);
        if (g_two_layer_mode && g_two_layer_single) {
            // DCS Control (0096): the single-layer case does not race the run's length. A fixed
            // sleep per swapchain (four per layer) made arming end at 80 + 4 x 250 ms, after a fast
            // PC's last frame (about 870 ms): no synthetic, a failure only some machines saw. Now
            // the creation lasts until the frame that names one layer alone was submitted (so past
            // the first frame's 400 ms wait, bounded at 5 s), and the rest of the swapchains come
            // at once: the run's remaining frames see them armed on every machine.
            const auto started = std::chrono::steady_clock::now();
            while (std::chrono::steady_clock::now() - started < std::chrono::seconds(5) &&
                   g_two_layer_single_submitted.load(std::memory_order_acquire) == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(g_slow_private_create_ms));
        }
        g_two_layer_creating.fetch_sub(1, std::memory_order_acq_rel);
        if (g_two_layer_mode) {
            g_two_layer_side_creating[side].fetch_sub(1, std::memory_order_acq_rel);
        }
    }
    // DCS Control (0099): the composed swapchain, outside every numbering.
    if (g_two_layer_mode && g_two_layer_composed && create_info != nullptr &&
        create_info->width != 4 && create_info->width != 8 && create_info->width != 6 && // 0289
        (create_info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0) {
        if (g_composed_largest != 0 && create_info->width > g_composed_largest) {
            return XR_ERROR_RUNTIME_FAILURE;
        }
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = create_info->width;
        desc.Height = create_info->height;
        desc.DepthOrArraySize = static_cast<UINT16>(create_info->arraySize);
        desc.MipLevels = 1;
        desc.Format = static_cast<DXGI_FORMAT>(create_info->format);
        desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        for (auto& image : g_composed_images) {
            image.Reset();
            if (!g_device || FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                 D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(image.GetAddressOf())))) {
                return XR_ERROR_RUNTIME_FAILURE;
            }
        }
        g_composed_width = static_cast<std::int32_t>(create_info->width);
        g_composed_height = static_cast<std::int32_t>(create_info->height);
        g_composed_array = create_info->arraySize;
        g_composed_creates.fetch_add(1, std::memory_order_relaxed);
        *swapchain = g_composed_swapchain;
        return XR_SUCCESS;
    }
    // The depth swapchain sits outside the call numbering the private slots
    // are routed by.
    if (g_d3d11_bridge_mode && create_info != nullptr &&
        (create_info->usageFlags & XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0) {
        *swapchain = g_application_depth_swapchain;
        return XR_SUCCESS;
    }
    // And so does the never-named one (d3d11-bridge-fallback), told apart by
    // its width.
    if (g_bridge_fallback_mode && create_info != nullptr && create_info->width == 6) {
        *swapchain = g_application_unused_swapchain;
        return XR_SUCCESS;
    }
    if (g_unused_swapchain_mode && create_info != nullptr && create_info->width == 6 && // DCS Control (0123)
        (create_info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) == 0) {
        *swapchain = g_application_unused_swapchain;
        if (g_hold_panel_bridge) { // DCS Control (0291): a lazy one is made again
            std::scoped_lock lock(g_hold_panel_mutex);
            g_hold_panel_destroyed.store(false);
            g_hold_panel_outstanding.clear();
            g_hold_panel_newest = -1;
        }
        return XR_SUCCESS;
    }
    // DCS VR Control (0008): on the bridge the application's colour
    // swapchain may be made more than once - at its creation, to learn the
    // shape of its images, and again whenever a lazy swapchain needs a runtime
    // one - so it is told apart by usage (only the layer asks for a transfer
    // destination) rather than by call number, and the private slots keep
    // their numbering after it.
    if (g_d3d11_bridge_mode && create_info != nullptr &&
        (create_info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) == 0) {
        g_bridge_application_creates.fetch_add(1, std::memory_order_relaxed);
        *swapchain = g_application_swapchain;
        return XR_SUCCESS;
    }
    const std::uint32_t call =
        g_create_swapchain_calls.fetch_add(1, std::memory_order_relaxed) +
        (g_d3d11_bridge_mode ? 1U : 0U);
    // Two layers: the periphery swapchain is 4 wide, the focus swapchain 8,
    // and the layer's private swapchains copy their application swapchain's
    // create info, so the width says whose a private swapchain is whatever
    // order the two are armed in (side by side under foveated_layers). Per
    // layer: the first one not alive of current a, current b, synthetic a,
    // synthetic b (the order the layer makes them in, also after it handed
    // them back, and the second synthetic slot made later).
    if (g_two_layer_mode && create_info != nullptr) {
        const std::size_t side = create_info->width == 8 ? 1U : 0U;
        if ((create_info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) == 0) {
            *swapchain = side == 1U ? g_application_swapchain_right : g_application_swapchain;
            return XR_SUCCESS;
        }
        if (g_arm_refused_mode && g_budget_live_privates.fetch_add(1) >= 4) {
            g_budget_live_privates.fetch_sub(1);
            g_budget_refusals.fetch_add(1);
            return XR_ERROR_LIMIT_REACHED;
        }
        if (g_two_layer_remake_refuse_ms != 0 && g_two_layer_given_back.load()) { // DCS Control (0280)
            const std::int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            std::int64_t first = 0;
            if (g_two_layer_remake_refused_at.compare_exchange_strong(first, now)) first = now;
            if (now - first < g_two_layer_remake_refuse_ms) {
                g_two_layer_remakes_refused.fetch_add(1);
                return XR_ERROR_RUNTIME_FAILURE;
            }
        }
        const std::array<std::array<XrSwapchain, 4>, 2> routes{{
            {g_current_swapchain, g_current_swapchain_b, g_synthetic_swapchain, g_synthetic_swapchain_b},
            {g_current_swapchain_right, g_current_swapchain_right_b, g_synthetic_swapchain_right,
                g_synthetic_swapchain_right_b}}};
        std::scoped_lock lock(g_two_layer_route_mutex);
        for (std::size_t index = 0; index < 4; ++index) {
            if (g_two_layer_live[side][index]) {
                continue;
            }
            g_two_layer_live[side][index] = true;
            g_two_layer_live_most[side] = std::max(g_two_layer_live_most[side], // DCS Control (0277)
                static_cast<std::uint32_t>(std::count(g_two_layer_live[side].begin(), g_two_layer_live[side].end(), true)));
            if (index >= 2U) {
                g_synthetic_create_info_valid.store(true, std::memory_order_release);
                g_synthetic_private_creates.fetch_add(1, std::memory_order_relaxed);
            } else {
                g_current_create_info_valid.store(true, std::memory_order_release);
            }
            if (index == 3U) g_second_slot_short[side].store(g_second_slots_short.fetch_sub(1) > 0); // 0281
            if (index == 1U) g_current_slot_short[side].store(g_current_slots_short.fetch_sub(1) > 0);
            *swapchain = routes[side][index];
            return XR_SUCCESS;
        }
        g_two_layer_route_overflow.fetch_add(1, std::memory_order_relaxed); // bugfix round
        return XR_ERROR_LIMIT_REACHED;
    }
    if (g_split_eye_mode) {
        const bool private_info_valid =
            create_info != nullptr &&
            (create_info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0 &&
            (create_info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) != 0 &&
            create_info->width == 4 && create_info->height == 4 &&
            create_info->arraySize == 1;
        // Per application swapchain the layer creates two current slots and
        // then two synthetic slots, so each eye claims four private calls.
        const auto record_current = [&](bool first) {
            g_current_create_info_valid.store(
                (first ||
                 g_current_create_info_valid.load(std::memory_order_acquire)) &&
                    private_info_valid,
                std::memory_order_release);
        };
        const auto record_synthetic = [&](bool first) {
            g_synthetic_create_info_valid.store(
                (first ||
                 g_synthetic_create_info_valid.load(std::memory_order_acquire)) &&
                    private_info_valid,
                std::memory_order_release);
        };
        // Only the layer asks for a transfer destination, so that bit says
        // which kind of swapchain this is without depending on when it is
        // asked for. The dimension checks stay an assertion about the private
        // create info rather than a condition for routing it.
        const bool layer_owned =
            create_info != nullptr &&
            (create_info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) != 0;
        if (!layer_owned) {
            switch (g_split_eye_application_creates.fetch_add(
                1, std::memory_order_relaxed)) {
                case 0:
                    *swapchain = g_application_swapchain;
                    break;
                case 1:
                    *swapchain = g_application_swapchain_right;
                    break;
                default:
                    return XR_ERROR_LIMIT_REACHED;
            }
            return XR_SUCCESS;
        }
        // Per application swapchain the layer creates every current slot and
        // then every synthetic slot, in the order the projection views are
        // mapped.
        //
        // The routing cannot discover the ring sizes: the eye cannot be
        // inferred from how many application swapchains exist, because the
        // layer defers creating its private swapchains until it arms, and two
        // current slots then one synthetic is indistinguishable from two
        // current then two synthetic until the run is over. So it is told
        // the depth, from the ini the layer reads (g_deep_pipeline).
        // Per eye: every current slot, then every synthetic slot - two
        // current, then one synthetic shallow or two deep.
        struct Route {
            XrSwapchain handle;
            bool synthetic;
        };
        const std::array<Route, 4> left{{
            {g_current_swapchain, false},
            {g_current_swapchain_b, false},
            {g_synthetic_swapchain, true},
            {g_synthetic_swapchain_b, true},
        }};
        const std::array<Route, 4> right{{
            {g_current_swapchain_right, false},
            {g_current_swapchain_right_b, false},
            {g_synthetic_swapchain_right, true},
            {g_synthetic_swapchain_right_b, true},
        }};
        const std::uint32_t per_eye = g_deep_pipeline ? 4U : 3U;
        const std::uint32_t index = g_split_eye_private_creates.fetch_add(
            1, std::memory_order_relaxed);
        if (index >= per_eye * 2U) {
            return XR_ERROR_LIMIT_REACHED;
        }
        const Route& route =
            index < per_eye ? left[index] : right[index - per_eye];
        if (route.synthetic) {
            record_synthetic(index == 2U);
            g_synthetic_private_creates.fetch_add(1, std::memory_order_relaxed);
        } else {
            record_current(index == 0U);
        }
        *swapchain = route.handle;
        return XR_SUCCESS;
    }
    if (g_swapchain_budget_mode && call > 0) {
        const std::uint32_t live =
            g_budget_live_privates.load(std::memory_order_acquire);
        if (live >= 3) {
            g_budget_refusals.fetch_add(1, std::memory_order_relaxed);
            return XR_ERROR_LIMIT_REACHED;
        }
        g_budget_live_privates.store(live + 1, std::memory_order_release);
        if (live == 0) {
            *swapchain = g_current_swapchain;
        } else if (live == 1) {
            *swapchain = g_current_swapchain_b;
        } else {
            g_synthetic_private_creates.fetch_add(1, std::memory_order_relaxed);
            *swapchain = g_synthetic_swapchain;
        }
        return XR_SUCCESS;
    }
    if (call == 0) {
        *swapchain = g_application_swapchain;
    } else if (call == 1) {
        const std::uint32_t expected_width = g_double_wide_mode ? 8U : 4U;
        const std::uint32_t expected_array_size = g_double_wide_mode ? 1U : 2U;
        const bool valid = create_info != nullptr &&
                           (create_info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0 &&
                           (create_info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) != 0 &&
                           create_info->width == expected_width &&
                           create_info->height == 4 &&
                           create_info->arraySize == expected_array_size;
        g_current_create_info_valid.store(valid, std::memory_order_release);
        *swapchain = g_current_swapchain;
    } else if (call == 2) {
        // Second current slot: same create info as the first.
        const std::uint32_t expected_width = g_double_wide_mode ? 8U : 4U;
        const std::uint32_t expected_array_size = g_double_wide_mode ? 1U : 2U;
        const bool valid = create_info != nullptr &&
                           (create_info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0 &&
                           (create_info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) != 0 &&
                           create_info->width == expected_width &&
                           create_info->height == 4 &&
                           create_info->arraySize == expected_array_size;
        g_current_create_info_valid.store(
            g_current_create_info_valid.load(std::memory_order_acquire) && valid,
            std::memory_order_release);
        *swapchain = g_current_swapchain_b;
    } else if (call == 3) {
        const std::uint32_t expected_width = g_double_wide_mode ? 8U : 4U;
        const std::uint32_t expected_array_size = g_double_wide_mode ? 1U : 2U;
        const bool valid = create_info != nullptr &&
                           (create_info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0 &&
                           (create_info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) != 0 &&
                           create_info->width == expected_width &&
                           create_info->height == 4 &&
                           create_info->arraySize == expected_array_size;
        g_synthetic_create_info_valid.store(valid, std::memory_order_release);
        g_synthetic_private_creates.fetch_add(1, std::memory_order_relaxed);
        *swapchain = g_synthetic_swapchain;
    } else if (call == 4) {
        // Second synthetic slot: same create info as the first.
        const std::uint32_t expected_width = g_double_wide_mode ? 8U : 4U;
        const std::uint32_t expected_array_size = g_double_wide_mode ? 1U : 2U;
        const bool valid = create_info != nullptr &&
                           (create_info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) != 0 &&
                           (create_info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) != 0 &&
                           create_info->width == expected_width &&
                           create_info->height == 4 &&
                           create_info->arraySize == expected_array_size;
        g_synthetic_create_info_valid.store(
            g_synthetic_create_info_valid.load(std::memory_order_acquire) && valid,
            std::memory_order_release);
        g_synthetic_private_creates.fetch_add(1, std::memory_order_relaxed);
        *swapchain = g_synthetic_swapchain_b;
    } else {
        return XR_ERROR_LIMIT_REACHED;
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_destroy_space(XrSpace space) {
    if (space != g_valid_composition_space.load(std::memory_order_acquire)) {
        return XR_ERROR_HANDLE_INVALID;
    }
    g_valid_composition_space.store(XR_NULL_HANDLE, std::memory_order_release);
    return XR_SUCCESS;
}

// Delivers one session state transition and then reports the queue empty, so
// the call chain exercises both branches of the layer's pass-through: the
// event it records and the XR_EVENT_UNAVAILABLE it must forward untouched.
std::atomic<std::uint32_t> g_poll_event_calls{0};
constexpr XrSessionState kFakeSessionState = XR_SESSION_STATE_VISIBLE;
constexpr XrTime kFakeSessionStateTime = 4242;

XRAPI_ATTR XrResult XRAPI_CALL fake_poll_event(
    XrInstance,
    XrEventDataBuffer* event_data) {
    if (event_data == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    if (g_poll_event_calls.fetch_add(1, std::memory_order_relaxed) != 0) {
        return XR_EVENT_UNAVAILABLE;
    }
    auto* state_changed =
        reinterpret_cast<XrEventDataSessionStateChanged*>(event_data);
    *state_changed = XrEventDataSessionStateChanged{
        XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED,
        nullptr,
        g_session,
        kFakeSessionState,
        kFakeSessionStateTime};
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_destroy_swapchain(XrSwapchain swapchain) {
    if (g_d3d11_bridge_mode && swapchain == g_application_swapchain) {
        g_bridge_application_destroys.fetch_add(1, std::memory_order_relaxed);
    }
    if (g_two_layer_mode) {
        const std::array<std::array<XrSwapchain, 4>, 2> routes{{
            {g_current_swapchain, g_current_swapchain_b, g_synthetic_swapchain, g_synthetic_swapchain_b},
            {g_current_swapchain_right, g_current_swapchain_right_b, g_synthetic_swapchain_right,
                g_synthetic_swapchain_right_b}}};
        std::scoped_lock lock(g_two_layer_route_mutex);
        for (std::size_t side = 0; side < 2; ++side) {
            for (std::size_t index = 0; index < 4; ++index) {
                if (routes[side][index] == swapchain) {
                    g_two_layer_live[side][index] = false;
                    g_two_layer_given_back.store(true); // 0280
                }
            }
        }
    }
    if (g_hold_panel != XR_TYPE_UNKNOWN && swapchain == g_application_unused_swapchain) { // 0291
        g_hold_panel_destroyed.store(true);
    }
    g_swapchain_destroyed.store(true, std::memory_order_release);
    g_destroy_swapchain_calls.fetch_add(1, std::memory_order_relaxed);
    if ((g_swapchain_budget_mode || g_arm_refused_mode) &&
        (is_current_swapchain(swapchain) || is_synthetic_swapchain(swapchain)) &&
        g_budget_live_privates.load(std::memory_order_acquire) > 0) {
        g_budget_live_privates.fetch_sub(1, std::memory_order_acq_rel);
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_enumerate_swapchain_images(
    XrSwapchain swapchain,
    std::uint32_t image_capacity_input,
    std::uint32_t* image_count_output,
    XrSwapchainImageBaseHeader* images) {
    if (swapchain != g_composed_swapchain && // DCS Control (0099)
        !is_application_swapchain(swapchain) &&
        swapchain != g_application_depth_swapchain &&
        swapchain != g_application_unused_swapchain &&
        !is_current_swapchain(swapchain) &&
        !is_synthetic_swapchain(swapchain)) {
        return XR_ERROR_HANDLE_INVALID;
    }
    const std::uint32_t kImageCount = // DCS Control (0281)
        (swapchain == g_synthetic_swapchain_b && g_second_slot_short[0].load()) ||
            (swapchain == g_synthetic_swapchain_right_b && g_second_slot_short[1].load()) ||
            (swapchain == g_current_swapchain_b && g_current_slot_short[0].load()) ||
            (swapchain == g_current_swapchain_right_b && g_current_slot_short[1].load()) ? 2 : 3;
    *image_count_output = kImageCount;
    if (image_capacity_input == 0 || images == nullptr) {
        return XR_SUCCESS;
    }
    if (image_capacity_input < kImageCount) {
        return XR_ERROR_SIZE_INSUFFICIENT;
    }

    if (g_vulkan_mode) {
        auto* vulkan_images =
            reinterpret_cast<XrSwapchainImageVulkanKHR*>(images);
        const auto* selected_images = &g_vulkan_application_swapchain_images;
        if (swapchain == g_current_swapchain) {
            selected_images = &g_vulkan_current_swapchain_images;
        } else if (swapchain == g_current_swapchain_b) {
            selected_images = &g_vulkan_current_swapchain_b_images;
        } else if (swapchain == g_synthetic_swapchain) {
            selected_images = &g_vulkan_synthetic_swapchain_images;
        } else if (swapchain == g_synthetic_swapchain_b) {
            selected_images = &g_vulkan_synthetic_swapchain_b_images;
        }
        for (std::uint32_t index = 0; index < kImageCount; ++index) {
            if (vulkan_images[index].type !=
                XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR) {
                return XR_ERROR_VALIDATION_FAILURE;
            }
            vulkan_images[index].image = (*selected_images)[index];
        }
        return XR_SUCCESS;
    }

    if (g_d3d11_interop_mode && !g_d3d11_bridge_mode) {
        auto* d3d11_images =
            reinterpret_cast<XrSwapchainImageD3D11KHR*>(images);
        const auto* selected_images = &g_d3d11_application_swapchain_images;
        if (swapchain == g_current_swapchain) {
            selected_images = &g_d3d11_current_swapchain_images;
        } else if (swapchain == g_current_swapchain_b) {
            selected_images = &g_d3d11_current_swapchain_b_images;
        } else if (swapchain == g_synthetic_swapchain) {
            selected_images = &g_d3d11_synthetic_swapchain_images;
        } else if (swapchain == g_synthetic_swapchain_b) {
            selected_images = &g_d3d11_synthetic_swapchain_b_images;
        }
        for (std::uint32_t index = 0; index < kImageCount; ++index) {
            if (d3d11_images[index].type !=
                XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR) {
                return XR_ERROR_VALIDATION_FAILURE;
            }
            d3d11_images[index].texture = (*selected_images)[index].Get();
        }
        return XR_SUCCESS;
    }

    auto* d3d12_images = reinterpret_cast<XrSwapchainImageD3D12KHR*>(images);
    for (std::uint32_t index = 0; index < kImageCount; ++index) {
        if (d3d12_images[index].type != XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR) {
            return XR_ERROR_VALIDATION_FAILURE;
        }
        const auto* selected_images = &g_application_swapchain_images;
        if (swapchain == g_application_depth_swapchain) {
            selected_images = &g_application_depth_images;
        }
        if (swapchain == g_current_swapchain) {
            selected_images = &g_current_swapchain_images;
        } else if (swapchain == g_current_swapchain_b) {
            selected_images = &g_current_swapchain_b_images;
        } else if (swapchain == g_synthetic_swapchain) {
            selected_images = &g_synthetic_swapchain_images;
        } else if (swapchain == g_synthetic_swapchain_b) {
            selected_images = &g_synthetic_swapchain_b_images;
        } else if (swapchain == g_application_swapchain_right) {
            selected_images = &g_application_swapchain_right_images;
        } else if (swapchain == g_current_swapchain_right) {
            selected_images = &g_current_swapchain_right_images;
        } else if (swapchain == g_current_swapchain_right_b) {
            selected_images = &g_current_swapchain_right_b_images;
        } else if (swapchain == g_synthetic_swapchain_right) {
            selected_images = &g_synthetic_swapchain_right_images;
        } else if (swapchain == g_synthetic_swapchain_right_b) {
            selected_images = &g_synthetic_swapchain_right_b_images;
        } else if (swapchain == g_composed_swapchain) { // DCS Control (0099)
            selected_images = &g_composed_images;
        } else if (g_hold_panel_bridge && swapchain == g_application_unused_swapchain) { // 0291
            selected_images = &g_hold_panel_images;
        }
        d3d12_images[index].texture = (*selected_images)[index].Get();
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_acquire_swapchain_image(
    XrSwapchain swapchain,
    const XrSwapchainImageAcquireInfo*,
    std::uint32_t* index) {
    if (swapchain == g_composed_swapchain) { // DCS Control (0099)
        if (g_composed_not_given.load()) g_composed_wait_misuse.fetch_add(1); // 0279
        *index = g_composed_acquires.fetch_add(1, std::memory_order_relaxed) % 3U;
        g_composed_acquired.store(static_cast<int>(*index), std::memory_order_release);
        return XR_SUCCESS;
    }
    if (is_current_swapchain(swapchain)) {
        static_cast<void>(current_acquires(swapchain, true)); // DCS Control (0050)
        const std::uint32_t call =
            g_current_acquire_calls.fetch_add(1, std::memory_order_relaxed);
        *index = call % static_cast<std::uint32_t>(g_current_swapchain_images.size());
        two_layer_note_handle(swapchain, static_cast<int>(*index)); // DCS Control (0258)
        return XR_SUCCESS;
    }
    if (is_synthetic_swapchain(swapchain)) {
        const std::uint32_t call =
            g_synthetic_acquire_calls.fetch_add(1, std::memory_order_relaxed);
        *index = call % static_cast<std::uint32_t>(g_synthetic_swapchain_images.size());
        two_layer_note_handle(swapchain, static_cast<int>(*index)); // DCS Control (0258)
        if (swapchain == g_synthetic_swapchain_right) {
            g_two_layer_synthetic_acquired[0].store(static_cast<int>(*index), std::memory_order_release);
        } else if (swapchain == g_synthetic_swapchain_right_b) {
            g_two_layer_synthetic_acquired[1].store(static_cast<int>(*index), std::memory_order_release);
        }
        if (swapchain == g_synthetic_swapchain_right || swapchain == g_synthetic_swapchain_right_b) {
            const std::size_t slot = swapchain == g_synthetic_swapchain_right ? 0U : 1U;
            std::scoped_lock lock(g_two_layer_image_mutex);
            g_two_layer_outstanding[slot].push_back(static_cast<int>(*index));
            two_layer_note_image(slot, 'A', static_cast<int>(*index));
        }
        return XR_SUCCESS;
    }
    if (g_hold_panel_bridge && swapchain == g_application_unused_swapchain) { // DCS Control (0291)
        std::scoped_lock lock(g_hold_panel_mutex);
        *index = g_hold_panel_acquires++ % 3U;
        g_hold_panel_outstanding.push_back(*index);
        return XR_SUCCESS;
    }
    if (g_concurrent_acquire_mode.load(std::memory_order_acquire)) {
        const int call = g_concurrent_acquire_count.fetch_add(1, std::memory_order_acq_rel);
        *index = static_cast<std::uint32_t>(call);
        if (call == 0) {
            g_first_concurrent_acquire_entered.store(true, std::memory_order_release);
            std::this_thread::sleep_for(std::chrono::milliseconds(75));
        }
        return XR_SUCCESS;
    }
    if (g_acquire_ahead_active.load(std::memory_order_acquire)) {
        // A real ring: the application holds two images at once.
        *index = g_acquire_ahead_calls.fetch_add(1, std::memory_order_relaxed) % 3U;
        g_application_last_acquired.store(
            static_cast<int>(*index), std::memory_order_release);
        return XR_SUCCESS;
    }
    *index = 2;
    g_application_last_acquired.store(2, std::memory_order_release);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_wait_swapchain_image(
    XrSwapchain swapchain,
    const XrSwapchainImageWaitInfo* wait_info) {
    if (swapchain == g_composed_swapchain && g_composed_late_images != 0) { // DCS Control (0286)
        const bool asked_again = g_composed_not_given.load();
        const bool late = !asked_again && g_composed_waits.fetch_add(1) >= 10 &&
            g_composed_late_waits.load() < g_composed_late_images;
        if (late) {
            g_composed_late_waits.fetch_add(1);
            if (wait_info->timeout > 100'000'000) g_composed_late_long.fetch_add(1);
        }
        g_composed_not_given.store(late);
        return late ? XR_TIMEOUT_EXPIRED : XR_SUCCESS;
    }
    if (swapchain == g_composed_swapchain && g_composed_wait_timeouts != 0) { // DCS Control (0279)
        if (g_composed_not_given.load() && wait_info->timeout > 20'000'000) g_composed_wait_misuse.fetch_add(1);
        const std::uint32_t wait = g_composed_waits.fetch_add(1);
        const bool late = wait >= 10 && wait < 10 + g_composed_wait_timeouts;
        g_composed_not_given.store(late);
        return late ? XR_TIMEOUT_EXPIRED : XR_SUCCESS;
    }
    if (is_current_swapchain(swapchain)) {
        g_current_wait_calls.fetch_add(1, std::memory_order_relaxed);
    } else if (is_synthetic_swapchain(swapchain)) {
        g_synthetic_wait_calls.fetch_add(1, std::memory_order_relaxed);
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_release_swapchain_image(
    XrSwapchain swapchain,
    const XrSwapchainImageReleaseInfo*) {
    if (swapchain == g_composed_swapchain) { // DCS Control (0099)
        if (g_composed_not_given.load()) g_composed_wait_misuse.fetch_add(1); // 0279
        g_composed_released.store(g_composed_acquired.load(std::memory_order_acquire), std::memory_order_release);
        return XR_SUCCESS;
    }
    if (is_current_swapchain(swapchain) || is_synthetic_swapchain(swapchain)) {
        const bool synthetic = is_synthetic_swapchain(swapchain);
        two_layer_note_handle(swapchain, -1); // DCS Control (0258)
        // DCS Control (0099): the periphery image released last (4 wide).
        if (swapchain == g_current_swapchain || swapchain == g_current_swapchain_b ||
            swapchain == g_synthetic_swapchain || swapchain == g_synthetic_swapchain_b) {
            g_last_released_periphery.store(swapchain, std::memory_order_release);
        }
        if (swapchain == g_synthetic_swapchain_right) {
            g_two_layer_synthetic_index[0].store(
                g_two_layer_synthetic_acquired[0].load(std::memory_order_acquire), std::memory_order_release);
        } else if (swapchain == g_synthetic_swapchain_right_b) {
            g_two_layer_synthetic_index[1].store(
                g_two_layer_synthetic_acquired[1].load(std::memory_order_acquire), std::memory_order_release);
        }
        if (swapchain == g_synthetic_swapchain_right || swapchain == g_synthetic_swapchain_right_b) {
            const std::size_t slot = swapchain == g_synthetic_swapchain_right ? 0U : 1U;
            std::scoped_lock lock(g_two_layer_image_mutex);
            if (!g_two_layer_outstanding[slot].empty()) {
                g_two_layer_released[slot] = g_two_layer_outstanding[slot].front();
                g_two_layer_outstanding[slot].pop_front();
            }
            two_layer_note_image(slot, 'R', g_two_layer_released[slot]);
        }
        (synthetic ? g_synthetic_release_calls : g_current_release_calls)
            .fetch_add(1, std::memory_order_relaxed);
        if (!g_log_path.empty()) {
            std::ofstream stream(g_log_path, std::ios::out | std::ios::app);
            stream << "[XRFG-FAKE] private release role="
                   << (synthetic ? "synthetic" : "current") << '\n';
        }
        if (synthetic &&
            g_fail_next_synthetic_release.exchange(false, std::memory_order_acq_rel)) {
            return XR_ERROR_RUNTIME_FAILURE;
        }
        return XR_SUCCESS;
    }
    if (g_hold_panel != XR_TYPE_UNKNOWN && swapchain == g_application_unused_swapchain) { // 0291
        g_hold_panel_released.fetch_add(1, std::memory_order_acq_rel);
        if (std::scoped_lock lock(g_hold_panel_mutex); !g_hold_panel_outstanding.empty()) {
            g_hold_panel_newest = static_cast<int>(g_hold_panel_outstanding.front());
            g_hold_panel_newest_red = g_hold_panel_red;
            g_hold_panel_outstanding.pop_front();
        }
        return XR_SUCCESS;
    }
    g_application_release_calls.fetch_add(1, std::memory_order_relaxed);
    g_application_last_released.store(
        g_application_last_acquired.load(std::memory_order_acquire),
        std::memory_order_release);
    if (!g_log_path.empty()) {
        std::ofstream stream(g_log_path, std::ios::out | std::ios::app);
        stream << "[XRFG-FAKE] downstream release entered\n";
    }
    if (g_fail_next_release.exchange(false, std::memory_order_acq_rel)) {
        return XR_ERROR_RUNTIME_FAILURE;
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_get_instance_proc_addr(
    XrInstance,
    const char* name,
    PFN_xrVoidFunction* function);

// The test executable also stands in for the loader: the layer finds the
// loader by the module that exports xrGetInstanceProcAddr and
// xrEnumerateApiLayerProperties without negotiating as a layer or a
// runtime, and takes the global functions from it when a layer above asks
// for them with XR_NULL_HANDLE before any instance exists.
// DCS Control (0124): null-next-fault-noloader hides it, as an application
// that links the loader statically (DCS) does.
bool g_fake_loader_hidden = false;

extern "C" XRAPI_ATTR XrResult XRAPI_CALL fake_loader_get_instance_proc_addr(
    XrInstance instance,
    const char* name,
    PFN_xrVoidFunction* function) {
    if (g_fake_loader_hidden) {
        *function = nullptr;
        return XR_ERROR_FUNCTION_UNSUPPORTED;
    }
    return fake_get_instance_proc_addr(instance, name, function);
}

extern "C" XRAPI_ATTR XrResult XRAPI_CALL fake_loader_enumerate_api_layer_properties(
    std::uint32_t,
    std::uint32_t* count,
    XrApiLayerProperties*) {
    *count = 0;
    return XR_SUCCESS;
}

#pragma comment(linker, "/export:xrGetInstanceProcAddr=fake_loader_get_instance_proc_addr")
#pragma comment(linker, "/export:xrEnumerateApiLayerProperties=fake_loader_enumerate_api_layer_properties")

XRAPI_ATTR XrResult XRAPI_CALL fake_get_instance_proc_addr(
    XrInstance,
    const char* name,
    PFN_xrVoidFunction* function) {
    *function = nullptr;
#define XRFG_FAKE_FUNCTION(openxr_name, implementation)                         \
    if (std::strcmp(name, openxr_name) == 0) {                                  \
        *function = reinterpret_cast<PFN_xrVoidFunction>(implementation);       \
        return XR_SUCCESS;                                                       \
    }
    XRFG_FAKE_FUNCTION("xrDestroyInstance", fake_destroy_instance)
    XRFG_FAKE_FUNCTION("xrGetInstanceProperties", fake_get_instance_properties)
    XRFG_FAKE_FUNCTION("xrCreateSession", fake_create_session)
    XRFG_FAKE_FUNCTION("xrEnumerateInstanceExtensionProperties", fake_enumerate_instance_extension_properties)
    XRFG_FAKE_FUNCTION("xrGetD3D12GraphicsRequirementsKHR", fake_get_d3d12_graphics_requirements)
    XRFG_FAKE_FUNCTION("xrGetVisibilityMaskKHR", fake_get_visibility_mask)
    XRFG_FAKE_FUNCTION("xrDestroySession", fake_destroy_session)
    XRFG_FAKE_FUNCTION("xrBeginSession", fake_begin_session)
    XRFG_FAKE_FUNCTION("xrEndSession", fake_end_session)
    XRFG_FAKE_FUNCTION("xrWaitFrame", fake_wait_frame)
    XRFG_FAKE_FUNCTION("xrBeginFrame", fake_begin_frame)
    XRFG_FAKE_FUNCTION("xrEndFrame", fake_end_frame)
    XRFG_FAKE_FUNCTION("xrLocateViews", fake_locate_views)
    if (g_composed_largest != 0) {
        XRFG_FAKE_FUNCTION("xrEnumerateViewConfigurationViews", fake_enumerate_view_configuration_views)
    }
    XRFG_FAKE_FUNCTION("xrCreateSwapchain", fake_create_swapchain)
    XRFG_FAKE_FUNCTION("xrDestroySwapchain", fake_destroy_swapchain)
    XRFG_FAKE_FUNCTION("xrDestroySpace", fake_destroy_space)
    XRFG_FAKE_FUNCTION("xrPollEvent", fake_poll_event)
    XRFG_FAKE_FUNCTION("xrEnumerateSwapchainImages", fake_enumerate_swapchain_images)
    XRFG_FAKE_FUNCTION("xrAcquireSwapchainImage", fake_acquire_swapchain_image)
    XRFG_FAKE_FUNCTION("xrWaitSwapchainImage", fake_wait_swapchain_image)
    XRFG_FAKE_FUNCTION("xrReleaseSwapchainImage", fake_release_swapchain_image)
#undef XRFG_FAKE_FUNCTION
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}

XRAPI_ATTR XrResult XRAPI_CALL fake_create_api_layer_instance(
    const XrInstanceCreateInfo*,
    const XrApiLayerCreateInfo*,
    XrInstance* instance) {
    *instance = g_instance;
    return XR_SUCCESS;
}

template <typename Function>
[[nodiscard]] Function get_layer_function(
    PFN_xrGetInstanceProcAddr get_instance_proc_addr,
    const char* name) {
    PFN_xrVoidFunction function = nullptr;
    const XrResult result = get_instance_proc_addr(g_instance, name, &function);
    if (XR_FAILED(result) || function == nullptr) {
        return nullptr;
    }
    return reinterpret_cast<Function>(function);
}

[[nodiscard]] std::size_t count_occurrences(
    const std::string& text,
    const std::string& expected) {
    std::size_t count = 0;
    std::size_t position = 0;
    while ((position = text.find(expected, position)) != std::string::npos) {
        ++count;
        position += expected.size();
    }
    return count;
}

[[nodiscard]] bool initialize_d3d12() {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp_adapter;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(factory.GetAddressOf()))) ||
        FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(warp_adapter.GetAddressOf()))) ||
        FAILED(D3D12CreateDevice(
            warp_adapter.Get(),
            D3D_FEATURE_LEVEL_11_0,
            IID_PPV_ARGS(g_device.GetAddressOf())))) {
        std::cerr << "failed to create the D3D12 WARP device\n";
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC queue_description{};
    queue_description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(g_device->CreateCommandQueue(
            &queue_description,
            IID_PPV_ARGS(g_queue.GetAddressOf())))) {
        std::cerr << "failed to create the D3D12 command queue\n";
        return false;
    }

    return create_fake_d3d12_images();
}

// The runtime's images, on whichever device the runtime has: the WARP device
// the fake makes for itself, or, in d3d11-bridge mode, the device the layer
// bound the session with.
[[nodiscard]] bool create_fake_d3d12_images() {
    D3D12_HEAP_PROPERTIES heap_properties{};
    heap_properties.Type = D3D12_HEAP_TYPE_DEFAULT;
    heap_properties.CreationNodeMask = 1;
    heap_properties.VisibleNodeMask = 1;

    D3D12_RESOURCE_DESC texture_description{};
    texture_description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    texture_description.Width = g_double_wide_mode ? 8 : 4;
    texture_description.Height = 4;
    texture_description.DepthOrArraySize =
        (g_split_eye_mode || g_double_wide_mode) ? 1 : 2;
    // d3d11-bridge: mipmapped, as Cyberpunk 2077 asks for, so the bridge's
    // mip_copy path runs end to end - D3D11 will not open a shared texture
    // with more than one mip.
    texture_description.MipLevels = g_d3d11_bridge_mode ? 3 : 1;
    texture_description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    texture_description.SampleDesc.Count = 1;
    texture_description.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    texture_description.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

    for (auto* images : {
             &g_application_swapchain_images,
             &g_current_swapchain_images,
             &g_current_swapchain_b_images,
             &g_synthetic_swapchain_images,
             &g_synthetic_swapchain_b_images,
             &g_application_swapchain_right_images,
             &g_current_swapchain_right_images,
             &g_current_swapchain_right_b_images,
             &g_synthetic_swapchain_right_images,
             &g_synthetic_swapchain_right_b_images}) {
        // Only the game's own images are mipmapped: the layer asks for one
        // mip on a bridged session's private swapchains, and a runtime
        // creates what it is asked for.
        texture_description.MipLevels =
            g_d3d11_bridge_mode &&
                    (images == &g_application_swapchain_images ||
                     images == &g_application_swapchain_right_images)
                ? 3
                : 1;
        // Two layers: the focus layer's swapchains are 8 x 8.
        if (g_two_layer_mode) {
            const bool focus_set = images == &g_application_swapchain_right_images ||
                images == &g_current_swapchain_right_images ||
                images == &g_current_swapchain_right_b_images ||
                images == &g_synthetic_swapchain_right_images ||
                images == &g_synthetic_swapchain_right_b_images;
            texture_description.Width = focus_set ? 8 : 4;
            texture_description.Height = focus_set ? 8 : 4;
        }
        for (auto& image : *images) {
            image.Reset();
            if (FAILED(g_device->CreateCommittedResource(
                    &heap_properties,
                    D3D12_HEAP_FLAG_NONE,
                    &texture_description,
                    D3D12_RESOURCE_STATE_RENDER_TARGET,
                    nullptr,
                    IID_PPV_ARGS(image.GetAddressOf())))) {
                std::cerr << "failed to create a fake runtime swapchain image\n";
                return false;
            }
        }
    }
    if (g_hold_panel_bridge) { // DCS Control (0291)
        D3D12_RESOURCE_DESC panel_description = texture_description;
        panel_description.Width = 6;
        panel_description.Height = 6;
        panel_description.DepthOrArraySize = 1;
        panel_description.MipLevels = 1;
        for (auto& image : g_hold_panel_images) {
            if (FAILED(g_device->CreateCommittedResource(
                    &heap_properties, D3D12_HEAP_FLAG_NONE, &panel_description,
                    D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(image.ReleaseAndGetAddressOf())))) {
                std::cerr << "failed to create a fake runtime panel image\n";
                return false;
            }
        }
    }
    if (g_d3d11_bridge_mode) {
        // The depth swapchain, in the packed format (Ready or Not's).
        D3D12_RESOURCE_DESC depth_description = texture_description;
        depth_description.MipLevels = 1;
        depth_description.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depth_description.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        for (auto& image : g_application_depth_images) {
            image.Reset();
            if (FAILED(g_device->CreateCommittedResource(
                    &heap_properties,
                    D3D12_HEAP_FLAG_NONE,
                    &depth_description,
                    D3D12_RESOURCE_STATE_DEPTH_WRITE,
                    nullptr,
                    IID_PPV_ARGS(image.GetAddressOf())))) {
                std::cerr << "failed to create a fake runtime depth image\n";
                return false;
            }
        }
    }
    return true;
}

[[nodiscard]] bool initialize_d3d11() {
    D3D_FEATURE_LEVEL feature_level{};
    if (FAILED(D3D11CreateDevice(
            nullptr,
            g_hold_panel_bridge ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, // 0291
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT |
                (g_single_threaded_mode ? D3D11_CREATE_DEVICE_SINGLETHREADED : 0U) |
                // XRFG_D3D11_DEBUG=1: the debug layer, whose messages the
                // depth-swapchain check prints when the layer refuses one.
                (std::getenv("XRFG_D3D11_DEBUG") != nullptr ? D3D11_CREATE_DEVICE_DEBUG : 0U),
            nullptr,
            0,
            D3D11_SDK_VERSION,
            g_d3d11_device.GetAddressOf(),
            &feature_level,
            g_d3d11_context.GetAddressOf())) ||
        feature_level < D3D_FEATURE_LEVEL_11_0) {
        std::cerr << "failed to create the D3D11 hardware device\n";
        return false;
    }

    D3D11_TEXTURE2D_DESC description{};
    description.Width = g_double_wide_mode ? 8 : 4;
    description.Height = 4;
    description.MipLevels = 3;
    description.ArraySize = g_double_wide_mode ? 1 : 2;
    description.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_DEFAULT;
    description.BindFlags = D3D11_BIND_RENDER_TARGET |
        D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    description.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    for (auto& image : g_d3d11_application_swapchain_images) {
        if (FAILED(g_d3d11_device->CreateTexture2D(
                &description,
                nullptr,
                image.GetAddressOf()))) {
            std::cerr << "failed to create a fake D3D11 application image\n";
            return false;
        }
    }

    // Real runtimes may expose typed one-mip private images even when the
    // application swapchain uses a compatible typeless multi-mip resource.
    description.MipLevels = 1;
    description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.BindFlags = D3D11_BIND_RENDER_TARGET |
        D3D11_BIND_SHADER_RESOURCE;
    description.MiscFlags = 0;
    for (auto* images : {
             &g_d3d11_current_swapchain_images,
             &g_d3d11_current_swapchain_b_images,
             &g_d3d11_synthetic_swapchain_images,
             &g_d3d11_synthetic_swapchain_b_images}) {
        for (auto& image : *images) {
            if (FAILED(g_d3d11_device->CreateTexture2D(
                    &description,
                    nullptr,
                    image.GetAddressOf()))) {
                std::cerr << "failed to create a fake D3D11 private image\n";
                return false;
            }
        }
    }
    return true;
}

// The device an application on OpenComposite would create from SteamVR's
// extension list plus the semaphore extension the layer appends, and the
// images a Vulkan runtime hands out: in COLOR_ATTACHMENT_OPTIMAL, the layout
// OpenXR requires of a released colour image and the one the layer's copies
// assume.
// A machine with no Vulkan implementation at all - no loader, no driver, no
// device with a graphics queue - cannot run the vulkan scenario, and that is a
// property of the machine, not of the layer. CTest matches this marker
// (SKIP_REGULAR_EXPRESSION on the vulkan tests) and reports the scenario as
// skipped instead of failed, which is what a GPU-less build runner hits.
// Every other way Vulkan setup can fail stays a failure, in particular
// instance creation refusing the queue layer the harness puts in the chain.
[[nodiscard]] bool skip_without_vulkan(const char* reason) {
    std::cerr << "SKIP: no Vulkan implementation on this machine: " << reason << '\n';
    return false;
}

[[nodiscard]] bool initialize_vulkan() {
    g_vulkan.module = LoadLibraryW(L"vulkan-1.dll");
    if (g_vulkan.module == nullptr) {
        return skip_without_vulkan("vulkan-1.dll is not available");
    }
    g_vulkan.get_instance_proc_addr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        GetProcAddress(g_vulkan.module, "vkGetInstanceProcAddr"));
    if (g_vulkan.get_instance_proc_addr == nullptr) {
        return false;
    }
    const auto instance_function = [&](auto& function, const char* name) {
        function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(
            g_vulkan.get_instance_proc_addr(g_vulkan.instance, name));
        return function != nullptr;
    };
    PFN_vkCreateInstance create_instance = nullptr;
    if (!instance_function(create_instance, "vkCreateInstance")) {
        return false;
    }
    VkApplicationInfo application_info{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application_info.pApplicationName = "xrfg_layer_call_chain";
    application_info.apiVersion = VK_API_VERSION_1_2;
    const std::array<const char*, 3> instance_extensions{
        "VK_KHR_get_physical_device_properties2",
        "VK_KHR_external_memory_capabilities",
        "VK_KHR_external_semaphore_capabilities",
    };
    VkInstanceCreateInfo instance_info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instance_info.pApplicationInfo = &application_info;
    instance_info.enabledExtensionCount =
        static_cast<std::uint32_t>(instance_extensions.size());
    instance_info.ppEnabledExtensionNames = instance_extensions.data();
    const VkResult instance_result =
        create_instance(&instance_info, nullptr, &g_vulkan.instance);
    if (instance_result == VK_ERROR_INCOMPATIBLE_DRIVER) {
        return skip_without_vulkan("the loader found no Vulkan driver");
    }
    if (instance_result != VK_SUCCESS) {
        std::cerr << "failed to create the Vulkan instance (" << instance_result << ")\n";
        return false;
    }
    // The test harness puts the bridge's queue-serialising layer in the
    // chain (VK_LAYER_PATH + VK_INSTANCE_LAYERS); instance creation must
    // have loaded it, or the run says nothing about it.
    if (std::getenv("OFXR_TEST_EXPECT_QUEUE_LAYER") != nullptr &&
        GetModuleHandleW(L"OFXR_vulkan_queue_layer.dll") == nullptr) {
        std::cerr << "the OFXR Vulkan queue layer was not loaded\n";
        return false;
    }
    PFN_vkEnumeratePhysicalDevices enumerate_physical_devices = nullptr;
    PFN_vkGetPhysicalDeviceProperties get_physical_device_properties = nullptr;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties get_queue_family_properties = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties get_memory_properties = nullptr;
    PFN_vkCreateDevice create_device = nullptr;
    PFN_vkGetDeviceProcAddr get_device_proc_addr = nullptr;
    if (!instance_function(enumerate_physical_devices, "vkEnumeratePhysicalDevices") ||
        !instance_function(get_physical_device_properties, "vkGetPhysicalDeviceProperties") ||
        !instance_function(get_queue_family_properties, "vkGetPhysicalDeviceQueueFamilyProperties") ||
        !instance_function(get_memory_properties, "vkGetPhysicalDeviceMemoryProperties") ||
        !instance_function(create_device, "vkCreateDevice") ||
        !instance_function(get_device_proc_addr, "vkGetDeviceProcAddr")) {
        return false;
    }
    std::uint32_t physical_device_count = 0;
    if (enumerate_physical_devices(g_vulkan.instance, &physical_device_count, nullptr) != VK_SUCCESS ||
        physical_device_count == 0) {
        return skip_without_vulkan("no Vulkan physical device");
    }
    std::vector<VkPhysicalDevice> physical_devices(physical_device_count);
    if (enumerate_physical_devices(
            g_vulkan.instance, &physical_device_count, physical_devices.data()) < VK_SUCCESS) {
        return false;
    }
    // The first discrete GPU with a graphics queue, as the runtime would pick.
    bool found = false;
    for (int pass = 0; pass < 2 && !found; ++pass) {
        for (VkPhysicalDevice candidate : physical_devices) {
            VkPhysicalDeviceProperties properties{};
            get_physical_device_properties(candidate, &properties);
            if (pass == 0 &&
                properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
                continue;
            }
            std::uint32_t family_count = 0;
            get_queue_family_properties(candidate, &family_count, nullptr);
            std::vector<VkQueueFamilyProperties> families(family_count);
            get_queue_family_properties(candidate, &family_count, families.data());
            for (std::uint32_t family = 0; family < family_count; ++family) {
                if ((families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0) {
                    g_vulkan.physical_device = candidate;
                    g_vulkan.queue_family = family;
                    found = true;
                    break;
                }
            }
            if (found) {
                break;
            }
        }
    }
    if (!found) {
        return skip_without_vulkan("no Vulkan device with a graphics queue");
    }
    const float priority = 1.0F;
    VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue_info.queueFamilyIndex = g_vulkan.queue_family;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;
    const std::array<const char*, 7> device_extensions{
        "VK_KHR_external_memory",
        "VK_KHR_external_memory_win32",
        "VK_KHR_external_semaphore",
        "VK_KHR_external_semaphore_win32",
        "VK_KHR_timeline_semaphore",
        "VK_KHR_dedicated_allocation",
        "VK_KHR_get_memory_requirements2",
    };
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline_features{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    timeline_features.timelineSemaphore = VK_TRUE;
    VkDeviceCreateInfo device_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    device_info.pNext = &timeline_features;
    device_info.queueCreateInfoCount = 1;
    device_info.pQueueCreateInfos = &queue_info;
    device_info.enabledExtensionCount =
        static_cast<std::uint32_t>(device_extensions.size());
    device_info.ppEnabledExtensionNames = device_extensions.data();
    if (create_device(g_vulkan.physical_device, &device_info, nullptr, &g_vulkan.device) != VK_SUCCESS) {
        std::cerr << "failed to create the Vulkan device\n";
        return false;
    }
    const auto device_function = [&](auto& function, const char* name) {
        function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(
            get_device_proc_addr(g_vulkan.device, name));
        return function != nullptr;
    };
    PFN_vkGetDeviceQueue get_device_queue = nullptr;
    PFN_vkCreateImage create_image = nullptr;
    PFN_vkGetImageMemoryRequirements get_image_memory_requirements = nullptr;
    PFN_vkAllocateMemory allocate_memory = nullptr;
    PFN_vkBindImageMemory bind_image_memory = nullptr;
    PFN_vkCreateCommandPool create_command_pool = nullptr;
    PFN_vkCreateBuffer create_buffer = nullptr;
    PFN_vkGetBufferMemoryRequirements get_buffer_memory_requirements = nullptr;
    PFN_vkBindBufferMemory bind_buffer_memory = nullptr;
    PFN_vkMapMemory map_memory = nullptr;
    auto& allocate_command_buffers = g_vulkan.allocate_command_buffers;
    auto& begin_command_buffer = g_vulkan.begin_command_buffer;
    auto& end_command_buffer = g_vulkan.end_command_buffer;
    auto& cmd_pipeline_barrier = g_vulkan.cmd_pipeline_barrier;
    auto& queue_submit = g_vulkan.queue_submit;
    if (!device_function(g_vulkan.queue_wait_idle, "vkQueueWaitIdle") ||
        !device_function(get_device_queue, "vkGetDeviceQueue") ||
        !device_function(create_image, "vkCreateImage") ||
        !device_function(get_image_memory_requirements, "vkGetImageMemoryRequirements") ||
        !device_function(allocate_memory, "vkAllocateMemory") ||
        !device_function(bind_image_memory, "vkBindImageMemory") ||
        !device_function(create_command_pool, "vkCreateCommandPool") ||
        !device_function(allocate_command_buffers, "vkAllocateCommandBuffers") ||
        !device_function(begin_command_buffer, "vkBeginCommandBuffer") ||
        !device_function(end_command_buffer, "vkEndCommandBuffer") ||
        !device_function(cmd_pipeline_barrier, "vkCmdPipelineBarrier") ||
        !device_function(queue_submit, "vkQueueSubmit") ||
        !device_function(g_vulkan.cmd_clear_color_image, "vkCmdClearColorImage") ||
        !device_function(g_vulkan.cmd_copy_image_to_buffer, "vkCmdCopyImageToBuffer") ||
        !device_function(g_vulkan.reset_command_pool, "vkResetCommandPool") ||
        !device_function(create_buffer, "vkCreateBuffer") ||
        !device_function(get_buffer_memory_requirements, "vkGetBufferMemoryRequirements") ||
        !device_function(bind_buffer_memory, "vkBindBufferMemory") ||
        !device_function(map_memory, "vkMapMemory")) {
        return false;
    }
    get_device_queue(g_vulkan.device, g_vulkan.queue_family, 0, &g_vulkan.queue);
    VkPhysicalDeviceMemoryProperties memory_properties{};
    get_memory_properties(g_vulkan.physical_device, &memory_properties);

    const auto make_image = [&](std::uint32_t mip_levels, VkImage* output) {
        VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        image_info.imageType = VK_IMAGE_TYPE_2D;
        image_info.format = VK_FORMAT_R8G8B8A8_UNORM;
        image_info.extent = {4, 4, 1};
        image_info.mipLevels = mip_levels;
        image_info.arrayLayers = 2;
        image_info.samples = VK_SAMPLE_COUNT_1_BIT;
        image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
        image_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage image = VK_NULL_HANDLE;
        if (create_image(g_vulkan.device, &image_info, nullptr, &image) != VK_SUCCESS) {
            return false;
        }
        g_vulkan.images.push_back(image);
        VkMemoryRequirements requirements{};
        get_image_memory_requirements(g_vulkan.device, image, &requirements);
        std::optional<std::uint32_t> type;
        for (std::uint32_t index = 0; index < memory_properties.memoryTypeCount; ++index) {
            if ((requirements.memoryTypeBits & (1U << index)) != 0 &&
                (memory_properties.memoryTypes[index].propertyFlags &
                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0) {
                type = index;
                break;
            }
        }
        if (!type) {
            return false;
        }
        VkMemoryAllocateInfo allocate_info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate_info.allocationSize = requirements.size;
        allocate_info.memoryTypeIndex = *type;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        if (allocate_memory(g_vulkan.device, &allocate_info, nullptr, &memory) != VK_SUCCESS) {
            return false;
        }
        g_vulkan.memories.push_back(memory);
        if (bind_image_memory(g_vulkan.device, image, memory, 0) != VK_SUCCESS) {
            return false;
        }
        *output = image;
        return true;
    };
    for (VkImage& image : g_vulkan_application_swapchain_images) {
        if (!make_image(3, &image)) {
            std::cerr << "failed to create a fake Vulkan application image\n";
            return false;
        }
    }
    // One-mip private images, as a real runtime may hand out.
    for (auto* images : {
             &g_vulkan_current_swapchain_images,
             &g_vulkan_current_swapchain_b_images,
             &g_vulkan_synthetic_swapchain_images,
             &g_vulkan_synthetic_swapchain_b_images}) {
        for (VkImage& image : *images) {
            if (!make_image(1, &image)) {
                std::cerr << "failed to create a fake Vulkan private image\n";
                return false;
            }
        }
    }

    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool_info.queueFamilyIndex = g_vulkan.queue_family;
    if (create_command_pool(g_vulkan.device, &pool_info, nullptr, &g_vulkan.command_pool) != VK_SUCCESS) {
        return false;
    }
    {
        VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        buffer_info.size = 4 * 16;
        buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (create_buffer(g_vulkan.device, &buffer_info, nullptr, &g_vulkan.readback) != VK_SUCCESS) {
            return false;
        }
        VkMemoryRequirements requirements{};
        get_buffer_memory_requirements(g_vulkan.device, g_vulkan.readback, &requirements);
        std::optional<std::uint32_t> type;
        for (std::uint32_t index = 0; index < memory_properties.memoryTypeCount; ++index) {
            const VkMemoryPropertyFlags wanted =
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            if ((requirements.memoryTypeBits & (1U << index)) != 0 &&
                (memory_properties.memoryTypes[index].propertyFlags & wanted) == wanted) {
                type = index;
                break;
            }
        }
        VkMemoryAllocateInfo allocate_info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate_info.allocationSize = requirements.size;
        allocate_info.memoryTypeIndex = type.value_or(0);
        if (!type ||
            allocate_memory(g_vulkan.device, &allocate_info, nullptr, &g_vulkan.readback_memory) != VK_SUCCESS ||
            bind_buffer_memory(g_vulkan.device, g_vulkan.readback, g_vulkan.readback_memory, 0) != VK_SUCCESS ||
            map_memory(g_vulkan.device, g_vulkan.readback_memory, 0, VK_WHOLE_SIZE, 0, &g_vulkan.readback_mapped) != VK_SUCCESS) {
            std::cerr << "failed to create the Vulkan readback buffer\n";
            return false;
        }
    }
    VkCommandBufferAllocateInfo buffer_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    buffer_info.commandPool = g_vulkan.command_pool;
    buffer_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    buffer_info.commandBufferCount = 1;
    VkCommandBuffer buffer = VK_NULL_HANDLE;
    VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (allocate_command_buffers(g_vulkan.device, &buffer_info, &buffer) != VK_SUCCESS ||
        begin_command_buffer(buffer, &begin_info) != VK_SUCCESS) {
        return false;
    }
    std::vector<VkImageMemoryBarrier> barriers;
    for (VkImage image : g_vulkan.images) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {
            VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0,
            VK_REMAINING_ARRAY_LAYERS};
        barriers.push_back(barrier);
    }
    cmd_pipeline_barrier(
        buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0, 0, nullptr, 0, nullptr, static_cast<std::uint32_t>(barriers.size()),
        barriers.data());
    VkSubmitInfo submit_info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &buffer;
    if (end_command_buffer(buffer) != VK_SUCCESS ||
        queue_submit(g_vulkan.queue, 1, &submit_info, VK_NULL_HANDLE) != VK_SUCCESS ||
        g_vulkan.queue_wait_idle(g_vulkan.queue) != VK_SUCCESS) {
        std::cerr << "failed to put the fake Vulkan images in COLOR_ATTACHMENT_OPTIMAL\n";
        return false;
    }
    return true;
}

// Records and runs one command buffer on the application's queue, then
// waits for it. Test-side only; the layer never does this on a frame.
template <typename Record>
[[nodiscard]] bool run_vulkan_commands(Record&& record) {
    if (g_vulkan.queue_wait_idle(g_vulkan.queue) != VK_SUCCESS ||
        g_vulkan.reset_command_pool(g_vulkan.device, g_vulkan.command_pool, 0) != VK_SUCCESS) {
        return false;
    }
    VkCommandBufferAllocateInfo buffer_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    buffer_info.commandPool = g_vulkan.command_pool;
    buffer_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    buffer_info.commandBufferCount = 1;
    VkCommandBuffer buffer = VK_NULL_HANDLE;
    VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (g_vulkan.allocate_command_buffers(g_vulkan.device, &buffer_info, &buffer) != VK_SUCCESS ||
        g_vulkan.begin_command_buffer(buffer, &begin_info) != VK_SUCCESS) {
        return false;
    }
    record(buffer);
    VkSubmitInfo submit_info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &buffer;
    return g_vulkan.end_command_buffer(buffer) == VK_SUCCESS &&
        g_vulkan.queue_submit(g_vulkan.queue, 1, &submit_info, VK_NULL_HANDLE) == VK_SUCCESS &&
        g_vulkan.queue_wait_idle(g_vulkan.queue) == VK_SUCCESS;
}

[[nodiscard]] VkImageMemoryBarrier vulkan_test_barrier(
    VkImage image, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {
        VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    return barrier;
}

// The application "renders" a frame: every pixel of the image one colour,
// and the image back in the layout the runtime expects at release.
[[nodiscard]] bool paint_vulkan_image(VkImage image, std::uint8_t red) {
    return run_vulkan_commands([&](VkCommandBuffer buffer) {
        const VkImageMemoryBarrier to_transfer = vulkan_test_barrier(
            image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        g_vulkan.cmd_pipeline_barrier(
            buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, nullptr, 0, nullptr, 1, &to_transfer);
        VkClearColorValue color{};
        color.float32[0] = static_cast<float>(red) / 255.0F;
        color.float32[1] = 0.25F;
        color.float32[2] = 0.5F;
        color.float32[3] = 1.0F;
        const VkImageSubresourceRange range{
            VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
        g_vulkan.cmd_clear_color_image(
            buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
        const VkImageMemoryBarrier back = vulkan_test_barrier(
            image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        g_vulkan.cmd_pipeline_barrier(
            buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            0, 0, nullptr, 0, nullptr, 1, &back);
    });
}

// The red channel of pixel (0,0), layer 0, of a private image, read the
// way the runtime would read it: from COLOR_ATTACHMENT_OPTIMAL and back.
[[nodiscard]] std::optional<std::uint8_t> read_vulkan_pixel(VkImage image) {
    const bool ran = run_vulkan_commands([&](VkCommandBuffer buffer) {
        const VkImageMemoryBarrier to_transfer = vulkan_test_barrier(
            image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        g_vulkan.cmd_pipeline_barrier(
            buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, nullptr, 0, nullptr, 1, &to_transfer);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {1, 1, 1};
        g_vulkan.cmd_copy_image_to_buffer(
            buffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_vulkan.readback, 1, &region);
        const VkImageMemoryBarrier back = vulkan_test_barrier(
            image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        g_vulkan.cmd_pipeline_barrier(
            buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            0, 0, nullptr, 0, nullptr, 1, &back);
    });
    if (!ran) {
        return std::nullopt;
    }
    return static_cast<const std::uint8_t*>(g_vulkan.readback_mapped)[0];
}

// Whether any current private image holds a frame painted with this red
// value: the pair's "current" output is a copy of the frame just submitted,
// and it reached the runtime through both interop copies and the D3D12
// history in between.
[[nodiscard]] bool vulkan_current_images_contain(std::uint8_t red) {
    for (const auto* images : {&g_vulkan_current_swapchain_images,
                               &g_vulkan_current_swapchain_b_images}) {
        for (VkImage image : *images) {
            const auto pixel = read_vulkan_pixel(image);
            if (pixel && *pixel == red) {
                return true;
            }
        }
    }
    return false;
}

// d3d11-bridge: paint mip 0, slice 0 of a D3D11 texture the layer handed the
// application, on the application's own context.
[[nodiscard]] bool paint_d3d11_image(ID3D11Texture2D* texture, std::uint8_t red) {
    if (texture == nullptr) {
        return false;
    }
    D3D11_TEXTURE2D_DESC description{};
    texture->GetDesc(&description);
    std::vector<std::uint8_t> pixels(
        static_cast<std::size_t>(description.Width) * description.Height * 4, 0);
    for (std::size_t index = 0; index < pixels.size(); index += 4) {
        pixels[index] = red;
        pixels[index + 3] = 255;
    }
    g_d3d11_context->UpdateSubresource(
        texture, 0, nullptr, pixels.data(), description.Width * 4, 0);
    return true;
}

[[nodiscard]] bool d3d12_image_first_red_resident(ID3D12Resource* image, std::uint8_t* red);

// d3d11-bridge: the first byte of mip 0, slice 0 of one of the runtime's
// D3D12 images, read back on the queue the layer bound the session with.
// The runtime holds its images in RENDER_TARGET between frames.
// DCS Control (0181): the reader makes the image resident for its own read
// and gives that back after, as a compositor holds its own residency: the
// layer may have Evicted it (`[ofxr] lazy_runtime_evict_ms`), and residency
// is counted per call on the one device the fake runtime shares with it.
[[nodiscard]] bool d3d12_image_first_red(ID3D12Resource* image, std::uint8_t* red) {
    if (image == nullptr || !g_device) {
        return false;
    }
    ID3D12Pageable* pageable = image;
    if (FAILED(g_device->MakeResident(1, &pageable))) {
        return false;
    }
    const bool read = d3d12_image_first_red_resident(image, red);
    static_cast<void>(g_device->Evict(1, &pageable));
    return read;
}

[[nodiscard]] bool d3d12_image_first_red_resident(ID3D12Resource* image, std::uint8_t* red) {
    if (image == nullptr || !g_device || !g_queue) {
        return false;
    }
    const D3D12_RESOURCE_DESC description = image->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 total = 0;
    g_device->GetCopyableFootprints(&description, 0, 1, 0, &footprint, nullptr, nullptr, &total);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = total;
    buffer.Height = 1;
    buffer.DepthOrArraySize = 1;
    buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    if (FAILED(g_device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr, IID_PPV_ARGS(readback.GetAddressOf()))) ||
        FAILED(g_device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocator.GetAddressOf()))) ||
        FAILED(g_device->CreateCommandList(
            0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
            IID_PPV_ARGS(list.GetAddressOf()))) ||
        FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf())))) {
        return false;
    }
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = image;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = image;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    source.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = readback.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint = footprint;
    list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    list->ResourceBarrier(1, &barrier);
    if (FAILED(list->Close())) {
        return false;
    }
    ID3D12CommandList* const lists[] = {list.Get()};
    g_queue->ExecuteCommandLists(1, lists);
    if (FAILED(g_queue->Signal(fence.Get(), 1))) {
        return false;
    }
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (event == nullptr) {
        return false;
    }
    bool completed = false;
    if (SUCCEEDED(fence->SetEventOnCompletion(1, event))) {
        completed = WaitForSingleObject(event, 60000) == WAIT_OBJECT_0;
    }
    CloseHandle(event);
    if (!completed) {
        return false;
    }
    void* mapped = nullptr;
    const D3D12_RANGE range{0, static_cast<SIZE_T>(total)};
    if (FAILED(readback->Map(0, &range, &mapped))) {
        return false;
    }
    *red = static_cast<const std::uint8_t*>(mapped)[0];
    const D3D12_RANGE none{0, 0};
    readback->Unmap(0, &none);
    return true;
}

// DCS Control (0291): see g_hold_panel_bridge. The runtime's queue copies the
// image's first row out and nobody waits for it; what it found is compared
// once the queue has got there.
struct HoldPanelRead {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Resource> readback;
    std::uint64_t value{};
    std::uint8_t expected{};
    std::size_t kind{};
};
std::mutex g_hold_panel_read_mutex;
std::deque<HoldPanelRead> g_hold_panel_pending;
ComPtr<ID3D12Fence> g_hold_panel_read_fence;
std::uint64_t g_hold_panel_read_value = 0;

void hold_panel_harvest(bool wait) {
    std::scoped_lock lock(g_hold_panel_read_mutex);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(wait ? 5 : 0);
    while (!g_hold_panel_pending.empty()) {
        const HoldPanelRead& read = g_hold_panel_pending.front();
        if (g_hold_panel_read_fence->GetCompletedValue() < read.value) {
            if (std::chrono::steady_clock::now() >= until) {
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        void* mapped = nullptr;
        const D3D12_RANGE range{0, 1};
        const std::uint8_t found = SUCCEEDED(read.readback->Map(0, &range, &mapped))
            ? *static_cast<const std::uint8_t*>(mapped) : std::uint8_t{0};
        g_hold_panel_reads[read.kind].fetch_add(1);
        if (mapped == nullptr || found != read.expected) {
            g_hold_panel_stale[read.kind].fetch_add(1);
            if (!g_log_path.empty()) {
                std::ofstream stream(g_log_path, std::ios::out | std::ios::app);
                stream << "[XRFG-FAKE] panel image stale: kind=" << read.kind << " expected="
                       << static_cast<int>(read.expected) << " found=" << static_cast<int>(found) << '\n';
            }
        }
        g_hold_panel_pending.pop_front();
    }
}

void hold_panel_read(std::size_t kind) {
    if (!g_hold_panel_bridge) {
        return;
    }
    hold_panel_harvest(false);
    ID3D12Resource* image = nullptr;
    HoldPanelRead read{};
    {
        std::scoped_lock lock(g_hold_panel_mutex);
        if (g_hold_panel_newest < 0) {
            return;
        }
        image = g_hold_panel_images[static_cast<std::size_t>(g_hold_panel_newest)].Get();
        read.expected = g_hold_panel_newest_red;
        g_hold_panel_old += (g_hold_panel_red + 250 - g_hold_panel_newest_red) % 250 > 3 ? 1U : 0U;
    }
    read.kind = kind;
    const D3D12_RESOURCE_DESC description = image->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 total = 0;
    g_device->GetCopyableFootprints(&description, 0, 1, 0, &footprint, nullptr, nullptr, &total);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = total;
    buffer.Height = 1;
    buffer.DepthOrArraySize = 1;
    buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(read.readback.GetAddressOf()))) ||
        FAILED(g_device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(read.allocator.GetAddressOf()))) ||
        FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, read.allocator.Get(),
            nullptr, IID_PPV_ARGS(read.list.GetAddressOf())))) {
        return;
    }
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = image;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    read.list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = image;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = read.readback.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint = footprint;
    read.list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
    read.list->ResourceBarrier(1, &barrier);
    std::scoped_lock lock(g_hold_panel_read_mutex);
    if (FAILED(read.list->Close()) ||
        (!g_hold_panel_read_fence && FAILED(g_device->CreateFence(
            0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(g_hold_panel_read_fence.GetAddressOf()))))) {
        return;
    }
    ID3D12CommandList* const lists[] = {read.list.Get()};
    g_runtime_queue->ExecuteCommandLists(1, lists);
    read.value = ++g_hold_panel_read_value;
    if (SUCCEEDED(g_runtime_queue->Signal(g_hold_panel_read_fence.Get(), read.value))) {
        g_hold_panel_pending.push_back(std::move(read));
    }
}

// Two layers: one frame's alpha into every slice of the application's focus
// image (a clear, waited for), and the alpha of an image's first pixel.
[[nodiscard]] bool d3d12_fill_image(ID3D12Resource* image, std::uint8_t alpha, std::uint8_t red) {
    if (image == nullptr || !g_device || !g_queue) {
        return false;
    }
    ComPtr<ID3D12DescriptorHeap> heap;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    D3D12_DESCRIPTOR_HEAP_DESC heap_description{};
    heap_description.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap_description.NumDescriptors = 1;
    if (FAILED(g_device->CreateDescriptorHeap(&heap_description, IID_PPV_ARGS(heap.GetAddressOf()))) ||
        FAILED(g_device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocator.GetAddressOf()))) ||
        FAILED(g_device->CreateCommandList(
            0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
            IID_PPV_ARGS(list.GetAddressOf()))) ||
        FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf())))) {
        return false;
    }
    const D3D12_RESOURCE_DESC description = image->GetDesc();
    D3D12_RENDER_TARGET_VIEW_DESC view{};
    view.Format = description.Format;
    view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
    view.Texture2DArray.ArraySize = description.DepthOrArraySize;
    const D3D12_CPU_DESCRIPTOR_HANDLE target = heap->GetCPUDescriptorHandleForHeapStart();
    g_device->CreateRenderTargetView(image, &view, target);
    const float colour[4]{red == 64 ? 0.25F : static_cast<float>(red) / 255.0F, 0.5F, 0.75F,
        static_cast<float>(alpha) / 255.0F};
    list->ClearRenderTargetView(target, colour, 0, nullptr);
    if (FAILED(list->Close())) {
        return false;
    }
    ID3D12CommandList* const lists[] = {list.Get()};
    g_queue->ExecuteCommandLists(1, lists);
    if (FAILED(g_queue->Signal(fence.Get(), 1))) {
        return false;
    }
    const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (event == nullptr) {
        return false;
    }
    bool completed = false;
    if (SUCCEEDED(fence->SetEventOnCompletion(1, event))) {
        completed = WaitForSingleObject(event, 60000) == WAIT_OBJECT_0;
    }
    CloseHandle(event);
    return completed;
}

// Read as the runtime reads it: through the queue it was given
// (g_runtime_queue), or with `application_queue` through the application's
// own (what the check did before the bugfix round; kept for the diagnostic
// that tells the two apart).
[[nodiscard]] bool d3d12_image_first_alpha(
    ID3D12Resource* image, std::uint8_t* alpha, bool application_queue,
    std::uint32_t x, std::uint32_t y, std::uint8_t* red) {
    if (image == nullptr || alpha == nullptr || !g_device || !g_queue) {
        return false;
    }
    ID3D12CommandQueue* const queue =
        !application_queue && g_runtime_queue ? g_runtime_queue.Get() : g_queue.Get();
    const D3D12_RESOURCE_DESC description = image->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 total = 0;
    g_device->GetCopyableFootprints(&description, 0, 1, 0, &footprint, nullptr, nullptr, &total);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = total;
    buffer.Height = 1;
    buffer.DepthOrArraySize = 1;
    buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    if (FAILED(g_device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr, IID_PPV_ARGS(readback.GetAddressOf()))) ||
        FAILED(g_device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocator.GetAddressOf()))) ||
        FAILED(g_device->CreateCommandList(
            0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
            IID_PPV_ARGS(list.GetAddressOf()))) ||
        FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf())))) {
        return false;
    }
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = image;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = image;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    source.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = readback.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint = footprint;
    list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    list->ResourceBarrier(1, &barrier);
    if (FAILED(list->Close())) {
        return false;
    }
    ID3D12CommandList* const lists[] = {list.Get()};
    queue->ExecuteCommandLists(1, lists);
    if (FAILED(queue->Signal(fence.Get(), 1))) {
        return false;
    }
    const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (event == nullptr) {
        return false;
    }
    bool completed = false;
    if (SUCCEEDED(fence->SetEventOnCompletion(1, event))) {
        completed = WaitForSingleObject(event, 60000) == WAIT_OBJECT_0;
    }
    CloseHandle(event);
    if (!completed) {
        return false;
    }
    void* mapped = nullptr;
    const D3D12_RANGE range{0, static_cast<SIZE_T>(total)};
    if (FAILED(readback->Map(0, &range, &mapped))) {
        return false;
    }
    *alpha = static_cast<const std::uint8_t*>(mapped)[3];
    if (red != nullptr && x < description.Width && y < description.Height) { // DCS Control (0258)
        *red = static_cast<const std::uint8_t*>(mapped)[
            static_cast<std::size_t>(y) * footprint.Footprint.RowPitch + static_cast<std::size_t>(x) * 4U];
    }
    const D3D12_RANGE none{0, 0};
    readback->Unmap(0, &none);
    return true;
}

// DCS Control (0258): the red at the middle of the focus area, of a composed
// image (at the periphery view's field of view) or of a focus image.
void two_layer_note_tint(
    ID3D12Resource* image, const XrCompositionLayerProjectionView& eye, bool focus_image, std::uint8_t* alpha) {
    if (image == nullptr) {
        return;
    }
    const D3D12_RESOURCE_DESC description = image->GetDesc();
    double u = 0.5;
    double v = 0.5;
    if (!focus_image) {
        const XrFovf focus = two_layer_focus_fov(eye.pose, eye.fov);
        const auto part = [](float low, float high, float from, float to) {
            const double middle = 0.5 * (std::tan(from) + std::tan(to));
            return (middle - std::tan(low)) / (std::tan(high) - std::tan(low));
        };
        u = part(eye.fov.angleLeft, eye.fov.angleRight, focus.angleLeft, focus.angleRight);
        v = part(eye.fov.angleUp, eye.fov.angleDown, focus.angleUp, focus.angleDown);
    }
    std::uint8_t red = 0;
    const bool inside = u >= 0.0 && u < 1.0 && v >= 0.0 && v < 1.0;
    if (!d3d12_image_first_alpha(image, alpha, false,
            inside ? static_cast<std::uint32_t>(u * static_cast<double>(description.Width)) : 0U,
            inside ? static_cast<std::uint32_t>(v * description.Height) : 0U, &red) || !inside) {
        return;
    }
    std::scoped_lock lock(g_two_layer_tint_mutex);
    g_two_layer_tints.push_back({eye.pose.orientation.y, two_layer_focus_alpha(eye.pose), red});
}

// DCS Control (0258): the images with one pose are one application frame's:
// the last of two or more is its real image and has its red exactly; every
// other one lies between the red of the frame before and its own.
[[nodiscard]] bool two_layer_judge_tint() {
    std::scoped_lock lock(g_two_layer_tint_mutex);
    std::size_t frames = 0;
    std::size_t pairs = 0;
    std::size_t real_wrong = 0;
    std::size_t between_wrong = 0;
    std::size_t came_back = 0;
    std::vector<float> seen;
    int previous = -1;
    for (std::size_t index = 0; index < g_two_layer_tints.size();) {
        std::size_t end = index + 1;
        while (end < g_two_layer_tints.size() && g_two_layer_tints[end].pose == g_two_layer_tints[index].pose) {
            ++end;
        }
        const int own = g_two_layer_tints[index].expected;
        const int low = previous < 0 ? own : std::min(previous, own);
        const int high = previous < 0 ? own : std::max(previous, own);
        for (std::size_t at = index; at < end; ++at) {
            const int found = g_two_layer_tints[at].found;
            const bool real = at + 1 == end && end - index >= 2;
            const bool wrong = real ? std::abs(found - own) > 1 : found < low - 2 || found > high + 2;
            if (wrong) {
                (real ? real_wrong : between_wrong) += 1;
                if (real_wrong + between_wrong <= 8) {
                    std::cout << "tint: image " << at << " of " << g_two_layer_tints.size() << (real ? " real" : "")
                              << " found " << found << " own " << own << " before " << previous << '\n';
                }
            }
        }
        // A frame shown again after a later one.
        came_back += std::find(seen.begin(), seen.end(), g_two_layer_tints[index].pose) != seen.end() ? 1U : 0U;
        seen.push_back(g_two_layer_tints[index].pose);
        ++frames;
        pairs += end - index >= 2 ? 1U : 0U;
        previous = own;
        index = end;
    }
    std::cout << "two layers, each frame's own colour: " << g_two_layer_tints.size() << " images of " << frames
              << " frames (" << pairs << " shown more than once), the real image wrong " << real_wrong
              << ", another wrong " << between_wrong << ", an older frame shown again " << came_back
              << "; mode key presses " << g_two_layer_mode_presses << '\n';
    return pairs >= 2 && real_wrong == 0 && between_wrong == 0 && came_back == 0 &&
        (g_two_layer_mode_key == nullptr || g_two_layer_mode_presses == 6);
}

// Two layers: what every xrEndFrame that reaches the runtime must be. A
// frame with projection layers has exactly two, in the application's order:
// the periphery layer first with no flags, on the periphery swapchains, then
// the focus layer with the blend flags, on the focus swapchains; both of one
// kind (the application's own images, the layer's current copies, or
// synthetics) and of the same private slot, so both come from one pair; and
// the focus layer's field of view is the one the application gave the frame
// whose pose the periphery layer carries. "two:dcs": the focus synthetic's
// alpha is that frame's.
void two_layer_check(const XrFrameEndInfo* end_info) {
    if (end_info == nullptr || end_info->layers == nullptr) {
        return;
    }
    std::array<const XrCompositionLayerProjection*, 2> layers{};
    std::uint32_t count = 0;
    for (std::uint32_t index = 0; index < end_info->layerCount; ++index) {
        const XrCompositionLayerBaseHeader* const layer = end_info->layers[index];
        if (layer == nullptr || layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            continue;
        }
        if (count < layers.size()) {
            layers[count] = reinterpret_cast<const XrCompositionLayerProjection*>(layer);
        }
        ++count;
    }
    if (count == 0) {
        return;
    }
    g_two_layer_frames.fetch_add(1, std::memory_order_relaxed);
    // DCS Control (0099): a composed frame.
    if (g_two_layer_composed && count == 1 && layers[0]->views != nullptr && layers[0]->viewCount != 0 &&
        layers[0]->views[0].subImage.swapchain == g_composed_swapchain) {
        g_composed_frames.fetch_add(1, std::memory_order_relaxed);
        if (g_composed_two_layer_private.load(std::memory_order_relaxed) != 0) {
            g_composed_after_two_layer.fetch_add(1, std::memory_order_relaxed); // 0101
        }
        bool shape_ok = layers[0]->viewCount == 2 && layers[0]->layerFlags == 0 && g_composed_array == 2;
        for (std::uint32_t view = 0; shape_ok && view < layers[0]->viewCount; ++view) {
            const XrSwapchainSubImage& sub = layers[0]->views[view].subImage;
            shape_ok = sub.swapchain == g_composed_swapchain && sub.imageArrayIndex == view &&
                sub.imageRect.offset.x == 0 && sub.imageRect.offset.y == 0 &&
                sub.imageRect.extent.width == g_composed_width && sub.imageRect.extent.height == g_composed_height;
        }
        if (!shape_ok) {
            g_composed_shape_wrong.fetch_add(1, std::memory_order_relaxed);
            g_two_layer_shape_wrong.fetch_add(1, std::memory_order_relaxed);
        }
        // DCS Control (0258): see g_two_layer_textures.
        static std::atomic<float> composed_pose{1000.0F};
        const float pose = layers[0]->views[0].pose.orientation.y;
        const bool pose_again = composed_pose.exchange(pose) == pose;
        if (g_two_layer_textures ? pose_again
                                 : is_synthetic_swapchain(g_last_released_periphery.load(std::memory_order_acquire))) {
            g_composed_synthetics.fetch_add(1, std::memory_order_relaxed);
            g_two_layer_synthetics.fetch_add(1, std::memory_order_relaxed);
        }
        // No alpha on the submitted layer: the image released last is opaque
        // (through the runtime's queue, which the composition was put on).
        const int index = g_composed_released.load(std::memory_order_acquire);
        std::uint8_t alpha = 0;
        if (g_two_layer_tint && index >= 0 && index < 3 &&
            GetCurrentThreadId() != g_test_application_thread_id) { // DCS Control (0258)
            two_layer_note_tint(
                g_composed_images[static_cast<std::size_t>(index)].Get(), layers[0]->views[0], false, &alpha);
        }
        if (index >= 0 && index < 3 && GetCurrentThreadId() != g_test_application_thread_id &&
            d3d12_image_first_alpha(g_composed_images[static_cast<std::size_t>(index)].Get(), &alpha)) {
            g_composed_alpha_checked.fetch_add(1, std::memory_order_relaxed);
            if (alpha != 255U) {
                g_composed_alpha_wrong.fetch_add(1, std::memory_order_relaxed);
            }
        }
        return;
    }
    // Bugfix round: the frame the application submitted with one layer
    // (g_two_layer_single) passes through as it is.
    if (count == 1 && layers[0]->viewCount == 2 && layers[0]->views != nullptr &&
        layers[0]->views[0].subImage.swapchain == g_application_swapchain &&
        g_two_layer_single_seen.load(std::memory_order_acquire) <
            g_two_layer_single_submitted.load(std::memory_order_acquire)) {
        g_two_layer_single_seen.fetch_add(1, std::memory_order_acq_rel);
        return;
    }
    constexpr XrCompositionLayerFlags kFocusFlags =
        XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT |
        XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
    if (count != 2 || layers[0]->viewCount != 2 || layers[1]->viewCount != 2 ||
        layers[0]->views == nullptr || layers[1]->views == nullptr ||
        layers[0]->layerFlags != 0 ||
        layers[1]->layerFlags != (g_two_layer_opaque_focus ? XrCompositionLayerFlags{0} : kFocusFlags)) {
        g_two_layer_shape_wrong.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    // Kind and slot of a handle: 0 application, 1 current a, 2 current b, 3
    // synthetic a, 4 synthetic b; -1 not of that layer.
    const auto kind = [](XrSwapchain handle, bool focus) {
        const std::array<XrSwapchain, 5> periphery{g_application_swapchain, g_current_swapchain,
            g_current_swapchain_b, g_synthetic_swapchain, g_synthetic_swapchain_b};
        const std::array<XrSwapchain, 5> focus_handles{g_application_swapchain_right, g_current_swapchain_right,
            g_current_swapchain_right_b, g_synthetic_swapchain_right, g_synthetic_swapchain_right_b};
        const auto& set = focus ? focus_handles : periphery;
        for (std::size_t index = 0; index < set.size(); ++index) {
            if (set[index] == handle) return static_cast<int>(index);
        }
        return -1;
    };
    // 0094: the opaque focus layer's rectangle comes through on every frame.
    if (g_two_layer_opaque_focus) {
        for (std::uint32_t view = 0; view < 2; ++view) {
            const XrRect2Di& rect = layers[1]->views[view].subImage.imageRect;
            if (rect.offset.x != 2 || rect.offset.y != 2 || rect.extent.width != 4 || rect.extent.height != 4) {
                g_two_layer_shape_wrong.fetch_add(1, std::memory_order_relaxed);
                return;
            }
        }
    }
    const int periphery_kind = kind(layers[0]->views[0].subImage.swapchain, false);
    const int focus_kind = kind(layers[1]->views[0].subImage.swapchain, true);
    if (periphery_kind < 0 || focus_kind < 0 ||
        kind(layers[0]->views[1].subImage.swapchain, false) != periphery_kind ||
        kind(layers[1]->views[1].subImage.swapchain, true) != focus_kind) {
        g_two_layer_shape_wrong.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    // DCS Control (0258): and the two layers' focus image, on the presenter's thread.
    if (g_two_layer_tint && focus_kind > 0 && GetCurrentThreadId() != g_test_application_thread_id) {
        const std::array<const std::array<ComPtr<ID3D12Resource>, 3>*, 5> images{nullptr,
            &g_current_swapchain_right_images, &g_current_swapchain_right_b_images,
            &g_synthetic_swapchain_right_images, &g_synthetic_swapchain_right_b_images};
        int released = -1;
        {
            std::scoped_lock lock(g_two_layer_tint_mutex);
            const auto found = g_two_layer_image_of.find(layers[1]->views[0].subImage.swapchain);
            released = found == g_two_layer_image_of.end() ? -1 : found->second.second;
        }
        if (released >= 0 && released < 3) {
            std::uint8_t alpha = 0;
            two_layer_note_tint((*images[static_cast<std::size_t>(focus_kind)])[static_cast<std::size_t>(released)].Get(),
                layers[0]->views[0], true, &alpha);
        }
    }
    // DCS Control (0099): the two layers on private swapchains, not composed.
    if (g_two_layer_composed && periphery_kind > 0) {
        (g_composed_frames.load(std::memory_order_relaxed) != 0 ? g_composed_two_layer_private
                                                                : g_composed_two_layer_before)
            .fetch_add(1, std::memory_order_relaxed);
    }
    // One kind for both layers (the application's images, current copies or
    // synthetics): a frame that showed one layer's synthetic beside the other
    // layer's real frame would be two times at once. The private slot (a or b)
    // is each swapchain's own ring: counted where the two differ, not judged.
    const auto family = [](int value) { return value == 0 ? 0 : (value <= 2 ? 1 : 2); };
    if (family(periphery_kind) != family(focus_kind)) {
        g_two_layer_mixed.fetch_add(1, std::memory_order_relaxed);
        if (!g_log_path.empty()) {
            std::ofstream stream(g_log_path, std::ios::out | std::ios::app);
            stream << "[XRFG-FAKE] two layers: periphery kind " << periphery_kind << " focus kind " << focus_kind
                   << " time " << end_info->displayTime << '\n';
        }
    } else if (periphery_kind != focus_kind) {
        g_two_layer_slot_apart.fetch_add(1, std::memory_order_relaxed);
    }
    for (std::uint32_t view = 0; view < 2; ++view) {
        const XrFovf expected =
            two_layer_focus_fov(layers[0]->views[view].pose, layers[0]->views[view].fov);
        const XrFovf& found = layers[1]->views[view].fov;
        if (g_two_layer_unfilled_focus && found.angleRight == kTwoLayerUnfilledAngle &&
            found.angleLeft == -kTwoLayerUnfilledAngle) {
            break; // 0089: the unfilled first frame, passed through as it came
        }
        if (std::abs(found.angleLeft - expected.angleLeft) > 1.0e-5F ||
            std::abs(found.angleRight - expected.angleRight) > 1.0e-5F ||
            std::abs(found.angleUp - expected.angleUp) > 1.0e-5F ||
            std::abs(found.angleDown - expected.angleDown) > 1.0e-5F) {
            g_two_layer_fov_wrong.fetch_add(1, std::memory_order_relaxed);
            break;
        }
    }
    if (g_two_layer_shared) { // DCS Control (0277)
        static std::atomic<float> shared_pose{1000.0F};
        const float pose = layers[0]->views[0].pose.orientation.y;
        if (shared_pose.exchange(pose) == pose) {
            g_two_layer_synthetics.fetch_add(1, std::memory_order_relaxed);
        }
        return;
    }
    if (focus_kind >= 3) {
        g_two_layer_synthetics.fetch_add(1, std::memory_order_relaxed);
        // Not the synthetics handed over on the application's own thread
        // (the inline pairs before the presenter starts): their image reads
        // back unwritten here with the key off and one layer's worth of
        // code as well (the runtime is not made to wait for them through
        // this queue), so they say nothing about the two layers.
        // 0094: not with an opaque focus, whose alpha the runtime ignores (and whose
        // image outside its rectangle, where the first pixel is, is never shown).
        if (g_two_layer_alpha && !g_two_layer_opaque_focus && GetCurrentThreadId() != g_test_application_thread_id) {
            const std::size_t slot = focus_kind == 3 ? 0U : 1U;
            const int index = g_two_layer_synthetic_index[slot].load(std::memory_order_acquire);
            const auto& images = slot == 0U ? g_synthetic_swapchain_right_images
                                            : g_synthetic_swapchain_right_b_images;
            std::uint8_t alpha = 0;
            // Bugfix round: first through the application's queue, as the
            // check read before (unordered: counted, not judged), then
            // through the runtime's.
            std::uint8_t unordered = 0;
            const bool unordered_read = index >= 0 &&
                static_cast<std::size_t>(index) < images.size() && g_runtime_queue &&
                g_runtime_queue != g_queue &&
                d3d12_image_first_alpha(images[static_cast<std::size_t>(index)].Get(), &unordered, true);
            if (index >= 0 && static_cast<std::size_t>(index) < images.size() &&
                d3d12_image_first_alpha(images[static_cast<std::size_t>(index)].Get(), &alpha)) {
                g_two_layer_alpha_checked.fetch_add(1, std::memory_order_relaxed);
                const int expected = two_layer_focus_alpha(layers[0]->views[0].pose);
                const bool wrong = std::abs(static_cast<int>(alpha) - expected) > 1;
                if (wrong) {
                    g_two_layer_alpha_wrong.fetch_add(1, std::memory_order_relaxed);
                }
                const bool unordered_wrong = unordered_read &&
                    std::abs(static_cast<int>(unordered) - expected) > 1;
                if (unordered_wrong) {
                    g_two_layer_alpha_unordered_wrong.fetch_add(1, std::memory_order_relaxed);
                }
                // Bugfix round: every image's alpha, the image by the
                // release order against the one acquired last, and who
                // acquired and released what, when.
                int released = -1;
                std::size_t outstanding = 0;
                std::deque<TwoLayerImageEvent> events;
                {
                    std::scoped_lock lock(g_two_layer_image_mutex);
                    released = g_two_layer_released[slot];
                    outstanding = g_two_layer_outstanding[slot].size();
                    events = g_two_layer_image_events[slot];
                }
                std::array<int, 3> all{-1, -1, -1};
                for (std::size_t image = 0; image < images.size(); ++image) {
                    std::uint8_t value = 0;
                    if (d3d12_image_first_alpha(images[image].Get(), &value)) {
                        all[image] = value;
                    }
                }
                const bool released_wrong = released < 0 || released >= 3 ||
                    std::abs(all[static_cast<std::size_t>(released)] - expected) > 1;
                if (released != index) {
                    g_two_layer_alpha_index_apart.fetch_add(1, std::memory_order_relaxed);
                }
                if (released_wrong) {
                    g_two_layer_alpha_released_wrong.fetch_add(1, std::memory_order_relaxed);
                }
                {
                    std::ostringstream line;
                    line << "[XRFG-FAKE] two layers: focus synthetic alpha " << static_cast<int>(alpha)
                         << " expected " << expected << (wrong ? " WRONG" : "") << " slot " << slot
                         << " image " << index
                         << (unordered_wrong ? " (through the application's queue " : "")
                         << (unordered_wrong ? std::to_string(static_cast<int>(unordered)) + ": not yet written)" : "")
                         << " released-in-order " << released
                         << (released_wrong ? " RELEASED-WRONG" : "") << " held " << outstanding
                         << " images " << all[0] << ',' << all[1] << ',' << all[2]
                         << " thread " << GetCurrentThreadId() << " app-thread " << g_test_application_thread_id
                         << " at " << two_layer_now_us() << " us display " << end_info->displayTime << " events";
                    for (const TwoLayerImageEvent& event : events) {
                        line << ' ' << event.kind << event.index << '@' << event.us << "/t" << event.thread;
                    }
                    line << '\n';
                    if (wrong || released_wrong) {
                        std::cout << line.str();
                    }
                    if (!g_log_path.empty()) {
                        std::ofstream stream(g_log_path, std::ios::out | std::ios::app);
                        stream << line.str();
                    }
                }
            }
        }
    }
}

[[nodiscard]] bool wait_for_queue_idle() {
    if (g_vulkan_mode) {
        return g_vulkan.queue_wait_idle(g_vulkan.queue) == VK_SUCCESS;
    }
    if (g_d3d11_interop_mode) {
        ComPtr<ID3D11Device5> device5;
        ComPtr<ID3D11DeviceContext4> context4;
        ComPtr<ID3D11Fence> fence;
        if (FAILED(g_d3d11_device.As(&device5)) ||
            FAILED(g_d3d11_context.As(&context4)) ||
            FAILED(device5->CreateFence(
                0,
                D3D11_FENCE_FLAG_NONE,
                IID_PPV_ARGS(fence.GetAddressOf()))) ||
            FAILED(context4->Signal(fence.Get(), 1))) {
            return false;
        }
        context4->Flush1(D3D11_CONTEXT_TYPE_ALL, nullptr);
        HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (event == nullptr) {
            return false;
        }
        const HRESULT event_result = fence->SetEventOnCompletion(1, event);
        const DWORD wait_result = SUCCEEDED(event_result)
            ? WaitForSingleObject(event, 60'000)
            : WAIT_FAILED;
        CloseHandle(event);
        return wait_result == WAIT_OBJECT_0 &&
               fence->GetCompletedValue() >= 1;
    }
    ComPtr<ID3D12Fence> fence;
    if (FAILED(g_device->CreateFence(
            0,
            D3D12_FENCE_FLAG_NONE,
            IID_PPV_ARGS(fence.GetAddressOf()))) ||
        FAILED(g_queue->Signal(fence.Get(), 1))) {
        return false;
    }
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (event == nullptr) {
        return false;
    }
    const HRESULT event_result = fence->SetEventOnCompletion(1, event);
    const DWORD wait_result =
        SUCCEEDED(event_result) ? WaitForSingleObject(event, 60'000) : WAIT_FAILED;
    CloseHandle(event);
    return wait_result == WAIT_OBJECT_0 && fence->GetCompletedValue() >= 1;
}

}  // namespace

int call_chain_main(int argc, char** argv);

// DCS Control (0124): the layer below OFXR faults when its
// xrGetInstanceProcAddr is called with XR_NULL_HANDLE (Ultraleap's hand
// tracking did, and DCS crashed at start: GitHub #35). OFXR must still
// create the instance: with a loader to ask (null-next-fault) the next
// layer is never asked; without one (null-next-fault-noloader, as in DCS)
// the fault is caught and the instance is created as the application asked.
std::atomic<int> g_null_next_calls{0};
bool g_null_next_mask_requested = false;

XRAPI_ATTR XrResult XRAPI_CALL faulting_next_get_instance_proc_addr(
    XrInstance instance,
    const char* name,
    PFN_xrVoidFunction* function) {
    if (instance == XR_NULL_HANDLE) {
        g_null_next_calls.fetch_add(1);
        volatile int* const nothing = nullptr;
        *nothing = 1;
    }
    return fake_get_instance_proc_addr(instance, name, function);
}

XRAPI_ATTR XrResult XRAPI_CALL recording_create_api_layer_instance(
    const XrInstanceCreateInfo* create_info,
    const XrApiLayerCreateInfo*,
    XrInstance* instance) {
    for (std::uint32_t index = 0; index < create_info->enabledExtensionCount; ++index) {
        g_null_next_mask_requested = g_null_next_mask_requested ||
            std::strcmp(create_info->enabledExtensionNames[index], "XR_KHR_visibility_mask") == 0;
    }
    *instance = g_instance;
    return XR_SUCCESS;
}

int null_next_fault_main(const char* layer_path, bool loader_available) {
    g_fake_loader_hidden = !loader_available;
    const HMODULE module = LoadLibraryA(layer_path);
    if (module == nullptr) {
        std::cerr << "LoadLibrary failed: " << GetLastError() << '\n';
        return EXIT_FAILURE;
    }
    const auto negotiate = reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(
        GetProcAddress(module, "xrNegotiateLoaderApiLayerInterface"));
    if (negotiate == nullptr) {
        return EXIT_FAILURE;
    }
    XrNegotiateLoaderInfo loader_info{};
    loader_info.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
    loader_info.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
    loader_info.structSize = sizeof(loader_info);
    loader_info.minInterfaceVersion = 1;
    loader_info.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    loader_info.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
    loader_info.maxApiVersion = XR_CURRENT_API_VERSION;
    XrNegotiateApiLayerRequest request{};
    request.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST;
    request.structVersion = XR_API_LAYER_INFO_STRUCT_VERSION;
    request.structSize = sizeof(request);
    if (XR_FAILED(negotiate(&loader_info, kLayerName, &request))) {
        return EXIT_FAILURE;
    }
    XrApiLayerNextInfo next_info{};
    next_info.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO;
    next_info.structVersion = XR_API_LAYER_NEXT_INFO_STRUCT_VERSION;
    next_info.structSize = sizeof(next_info);
    strcpy_s(next_info.layerName, kLayerName);
    next_info.nextGetInstanceProcAddr = faulting_next_get_instance_proc_addr;
    next_info.nextCreateApiLayerInstance = recording_create_api_layer_instance;
    XrApiLayerCreateInfo layer_info{};
    layer_info.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO;
    layer_info.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION;
    layer_info.structSize = sizeof(layer_info);
    layer_info.nextInfo = &next_info;
    XrInstanceCreateInfo instance_info{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(instance_info.applicationInfo.applicationName, "XRFG null next fault test");
    strcpy_s(instance_info.applicationInfo.engineName, "XRFG tests");
    instance_info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    const char* const extensions[] = {"XR_KHR_D3D11_enable"};
    instance_info.enabledExtensionNames = extensions;
    instance_info.enabledExtensionCount = 1;

    XrInstance instance = XR_NULL_HANDLE;
    if (XR_FAILED(request.createApiLayerInstance(&instance_info, &layer_info, &instance)) ||
        instance != g_instance) {
        std::cerr << "instance not created over a layer that faults on XR_NULL_HANDLE\n";
        return EXIT_FAILURE;
    }
    const int null_calls = g_null_next_calls.load();
    if (loader_available && (null_calls != 0 || !g_null_next_mask_requested)) {
        std::cerr << "with a loader the list comes from it (next asked " << null_calls
                  << " times, mask " << g_null_next_mask_requested << ")\n";
        return EXIT_FAILURE;
    }
    if (!loader_available && (null_calls == 0 || g_null_next_mask_requested)) {
        std::cerr << "without a loader the faulting next layer is asked, guarded, and "
                     "nothing is added (asked " << null_calls << " times, mask "
                  << g_null_next_mask_requested << ")\n";
        return EXIT_FAILURE;
    }
    PFN_xrVoidFunction destroy = nullptr;
    if (XR_FAILED(request.getInstanceProcAddr(instance, "xrDestroyInstance", &destroy)) ||
        destroy == nullptr ||
        XR_FAILED(reinterpret_cast<PFN_xrDestroyInstance>(destroy)(instance))) {
        std::cerr << "instance not destroyed\n";
        return EXIT_FAILURE;
    }
    std::cout << "PASS null-instance probe " << (loader_available ? "from the loader" : "guarded")
              << ", next asked " << null_calls << " time(s)\n";
    return EXIT_SUCCESS;
}

// Two layers ("two:<scenario>"): the scenario as it is, then the fake
// runtime's counts of what reached it.
int main(int argc, char** argv) {
    // DCS Control (0134): see BackgroundPriorityLift.
    const BackgroundPriorityLift priority_lift;
    if (argc == 4 && (std::strcmp(argv[3], "null-next-fault") == 0 ||
                      std::strcmp(argv[3], "null-next-fault-noloader") == 0)) {
        return null_next_fault_main(argv[1], std::strcmp(argv[3], "null-next-fault") == 0);
    }
    if (argc == 4 && std::strncmp(argv[3], "two:", 4) == 0) {
        g_two_layer_mode = true;
        argv[3] += 4;
        g_two_layer_alpha = std::strcmp(argv[3], "dcs") == 0;
        g_two_layer_light = std::strcmp(argv[3], "dcs-cadence-pause") == 0 ||
            std::strcmp(argv[3], "dcs-cadence-exit") == 0;
        g_two_layer_single = GetEnvironmentVariableA("XRFG_TEST_TWO_LAYER_SINGLE", nullptr, 0) != 0;
        g_two_layer_unfilled_focus =
            GetEnvironmentVariableA("XRFG_TEST_TWO_LAYER_UNFILLED_FOCUS", nullptr, 0) != 0; // 0089
        g_two_layer_opaque_focus =
            GetEnvironmentVariableA("XRFG_TEST_TWO_LAYER_OPAQUE_FOCUS", nullptr, 0) != 0; // 0094
        g_two_layer_composed =
            GetEnvironmentVariableA("XRFG_TEST_TWO_LAYER_COMPOSED", nullptr, 0) != 0; // 0099
        g_two_layer_tint = GetEnvironmentVariableA("XRFG_TEST_TWO_LAYER_TINT", nullptr, 0) != 0; // 0258
        g_two_layer_textures = GetEnvironmentVariableA("XRFG_TEST_TWO_LAYER_TEXTURES", nullptr, 0) != 0; // 0258
        g_two_layer_shared = GetEnvironmentVariableA("XRFG_TEST_TWO_LAYER_SHARED", nullptr, 0) != 0; // 0277
        g_two_layer_alpha = g_two_layer_alpha && !g_two_layer_tint;
        g_two_layer_refuse = GetEnvironmentVariableA("XRFG_TEST_TWO_LAYER_REFUSE", nullptr, 0) != 0; // 0258
        g_two_layer_refuse_pairs = GetEnvironmentVariableA("XRFG_TEST_PAIR_BUSY", nullptr, 0) != 0;
        {
            char refusals[16]{};
            if (GetEnvironmentVariableA("XRFG_TEST_FOVEATED_COMPOSE_REFUSALS", refusals, sizeof(refusals)) != 0) {
                g_composed_refusals_expected = static_cast<std::uint32_t>(std::max(0, std::atoi(refusals))); // 0101
            }
            if (GetEnvironmentVariableA("XRFG_TEST_COMPOSED_LARGEST", refusals, sizeof(refusals)) != 0) {
                g_composed_largest = static_cast<std::uint32_t>(std::max(0, std::atoi(refusals)));
            }
            if (GetEnvironmentVariableA("XRFG_TEST_SECOND_SLOT_SHORT", refusals, sizeof(refusals)) != 0) { // 0281
                g_second_slots_short = std::max(0, std::atoi(refusals));
            }
            if (GetEnvironmentVariableA("XRFG_TEST_CURRENT_SLOT_SHORT", refusals, sizeof(refusals)) != 0) {
                g_current_slots_short = std::max(0, std::atoi(refusals));
            }
            if (GetEnvironmentVariableA("XRFG_TEST_TWO_LAYER_REMAKE_REFUSE_MS", refusals, sizeof(refusals)) != 0) { // 0280
                g_two_layer_remake_refuse_ms = std::max(0, std::atoi(refusals));
            }
            if (GetEnvironmentVariableA("XRFG_TEST_COMPOSED_WAIT_TIMEOUTS", refusals, sizeof(refusals)) != 0) { // 0279
                g_composed_wait_timeouts = static_cast<std::uint32_t>(std::max(0, std::atoi(refusals)));
                g_composed_refusals_expected += g_composed_wait_timeouts; // two layers, then composed again
            }
            if (GetEnvironmentVariableA("XRFG_TEST_COMPOSED_LATE_IMAGES", refusals, sizeof(refusals)) != 0) { // 0286
                g_composed_late_images = static_cast<std::uint32_t>(std::max(0, std::atoi(refusals)));
            }
        }
    }
    if (argc == 4 && std::strcmp(argv[3], "dcs-arm-refused") == 0) {
        g_two_layer_mode = true;
        return call_chain_main(argc, argv);
    }
    const int result = call_chain_main(argc, argv);
    if (!g_two_layer_mode) {
        return result;
    }
    const std::uint32_t frames = g_two_layer_frames.load();
    const std::uint32_t synthetics = g_two_layer_synthetics.load();
    const std::uint32_t shape = g_two_layer_shape_wrong.load();
    const std::uint32_t mixed = g_two_layer_mixed.load();
    const std::uint32_t fov = g_two_layer_fov_wrong.load();
    const std::uint32_t alpha_checked = g_two_layer_alpha_checked.load();
    const std::uint32_t alpha_wrong = g_two_layer_alpha_wrong.load();
    std::cout << "two layers: " << frames << " runtime frames with projection layers, " << synthetics
              << " synthetic; shape or flags or order wrong " << shape << ", layers of different kinds " << mixed << " (on different private slots "
              << g_two_layer_slot_apart.load() << ")"
              << ", focus field of view not the frame's " << fov << ", focus alpha checked " << alpha_checked
              << " wrong " << alpha_wrong << " (by the image released last: wrong "
              << g_two_layer_alpha_released_wrong.load() << ", not the image acquired last "
              << g_two_layer_alpha_index_apart.load() << "; read through the application's queue instead of the "
              << "runtime's: wrong " << g_two_layer_alpha_unordered_wrong.load() << ")"
              << "; the application waited " << g_two_layer_idle_us.load() / 1000
              << " ms for its queue, " << g_two_layer_periphery_us.load() / 1000
              << " ms handing its first swapchain's images over and " << g_two_layer_focus_us.load() / 1000
              << " ms its focus images; before xrBeginFrame " << g_two_layer_before_begin_us.load() / 1000
              << " ms, joining its xrWaitFrame " << g_two_layer_join_us.load() / 1000
              << " ms, in a frame's submission before xrEndFrame " << g_two_layer_pre_end_us.load() / 1000
              << " ms, in its simulated render " << g_two_layer_render_us.load() / 1000 << " ms, over "
              << g_two_layer_app_frames.load() << " frames\n";
    // Bugfix round (review finding 3 on 0080).
    const std::uint32_t overflow = g_two_layer_route_overflow.load();
    const std::uint32_t beside = g_two_layer_created_beside.load();
    if (g_two_layer_single || overflow != 0 || beside != 0) {
        std::cout << "two layers, one frame with the first layer alone: submitted "
                  << g_two_layer_single_submitted.load() << ", reached the runtime "
                  << g_two_layer_single_seen.load() << "; private swapchains asked for beyond a layer's four "
                  << overflow << ", made while another thread was making that layer's " << beside << '\n';
    }
    if (overflow != 0 || beside != 0) {
        std::cerr << "two layers: a swapchain was armed twice\n";
        return EXIT_FAILURE;
    }
    // DCS Control (0277): judged on the images, as the tint cases are; without the
    // key (off_) the same judge. A layer's runtime swapchains alive at once: the
    // shared one, and the ones the application thread's synthetics needed.
    if (g_two_layer_tint && !g_two_layer_composed) {
        bool alive_now_one = true;
        {
            std::scoped_lock lock(g_two_layer_route_mutex);
            std::cout << "two layers, private runtime swapchains alive at once: " << g_two_layer_live_most[0] << " and "
                      << g_two_layer_live_most[1] << '\n';
            alive_now_one = g_two_layer_live_most[0] <= 3 && g_two_layer_live_most[1] <= 3;
        }
        if (result != EXIT_SUCCESS) {
            std::cout << "two layers: the scenario's own verdict " << result << " (pacing, not judged here)\n";
        }
        const bool tint_right = two_layer_judge_tint(); // told whatever else is wrong
        if (frames == 0 || synthetics == 0 || shape != 0 || mixed != 0 || fov != 0 ||
            (g_two_layer_shared && !alive_now_one) || !tint_right) {
            std::cerr << "two layers, shared swapchain: validation failed\n";
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }
    // DCS Control (0099): the foveated single layer.
    if (g_two_layer_composed) {
        std::cout << "two layers composed into one: " << g_composed_frames.load() << " composed frames ("
                  << g_composed_synthetics.load() << " synthetic), composed swapchain made "
                  << g_composed_creates.load() << " time(s) at " << g_composed_width << 'x' << g_composed_height
                  << " x" << g_composed_array << ", shape wrong " << g_composed_shape_wrong.load()
                  << ", alpha checked " << g_composed_alpha_checked.load() << " not 255 "
                  << g_composed_alpha_wrong.load() << "; two layers on private swapchains before the first "
                  << "composed frame " << g_composed_two_layer_before.load() << ", after it "
                  << g_composed_two_layer_private.load() << "; refusals asked " << g_composed_refusals_expected
                  << ", composed frames after a two-layer one " << g_composed_after_two_layer.load() << '\n';
        // DCS Control (0258): the tint cases are judged on the images alone; the
        // scenario's own verdict is one of pacing.
        if (g_two_layer_tint && result != EXIT_SUCCESS) {
            std::cout << "two layers: the scenario's own verdict " << result << " (pacing, not judged here)\n";
        }
        if (result != EXIT_SUCCESS && !g_two_layer_tint) {
            return result;
        }
        // DCS Control (0101): with refusals, their frames (and repeats of them)
        // go down as two layers, and composing comes back after them.
        const std::uint32_t two_after = g_composed_two_layer_private.load();
        if (g_composed_late_images != 0) { // DCS Control (0286)
            std::cout << "two layers composed: images given late " << g_composed_late_waits.load()
                      << ", of them waited long for " << g_composed_late_long.load() << '\n';
        }
        const bool refusals_ok = g_composed_late_images != 0
            ? two_after != 0 && g_composed_late_long.load() == 1 &&
                g_composed_late_waits.load() == std::min(g_composed_late_images, 10U)
            : g_composed_refusals_expected == 0
            ? two_after == 0
            : two_after >= 1 && two_after <= g_composed_refusals_expected * 4 &&
                g_composed_after_two_layer.load() != 0;
        if (frames == 0 || g_composed_frames.load() == 0 || g_composed_synthetics.load() == 0 ||
            g_composed_creates.load() != 1 || shape != 0 || mixed != 0 || fov != 0 ||
            g_composed_alpha_checked.load() == 0 || g_composed_alpha_wrong.load() != 0 ||
            !refusals_ok || g_composed_wait_misuse.load() != 0) {
            std::cerr << "composed image acquired over, released or waited long for before it was given: "
                      << g_composed_wait_misuse.load() << '\n'; // 0279
            std::cerr << "two layers composed: validation failed\n";
            return EXIT_FAILURE;
        }
        // DCS Control (0280): asked again after 100 ms, doubling: not every frame.
        if (g_two_layer_remake_refuse_ms != 0) {
            const std::uint32_t asked = g_two_layer_remakes_refused.load();
            std::cout << "two layers: private swapchains refused for " << g_two_layer_remake_refuse_ms
                      << " ms, asked for " << asked << " time(s) meanwhile\n";
            if (asked < 1 || asked > 6) {
                std::cerr << "two layers composed: a refused swapchain asked for " << asked << " times (1 to 6)\n";
                return EXIT_FAILURE;
            }
        }
        if (g_two_layer_tint && !two_layer_judge_tint()) { // DCS Control (0258)
            std::cerr << "two layers composed: an image that is not its frame's\n";
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }
    if (g_two_layer_single && g_two_layer_single_submitted.load() == 0) {
        std::cerr << "two layers: NOT ARMED, no frame fell while private swapchains were being made\n";
        return EXIT_FAILURE;
    }
    // That case is judged on the arming and on what reached the runtime: the
    // scenario's own verdict wants a presenter promoted within its first
    // frames, which a runtime this slow at creating swapchains does not give.
    if (g_two_layer_single) {
        if (frames == 0 || synthetics == 0 || shape != 0 || mixed != 0 || fov != 0 || alpha_wrong != 0) {
            std::cerr << "two layers: validation failed\n";
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }
    if (result != EXIT_SUCCESS) {
        return result;
    }
    if (frames == 0 || synthetics == 0 || shape != 0 || mixed != 0 || fov != 0 || alpha_wrong != 0 ||
        (g_two_layer_alpha && !g_two_layer_opaque_focus && alpha_checked == 0)) {
        std::cerr << "two layers: validation failed\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

int call_chain_main(int argc, char** argv) {
    if (argc != 3 && argc != 4) {
        std::cerr <<
            "usage: xrfg_layer_call_chain <layer-dll> <log-path> "
            "[split-eye|cropped-split-eye|double-wide|d3d11-interop|"
            "d3d11-double-wide|steamvr-inline|steamvr-presenter|"
            "flight-simulator|uevr-pipelined-time|inverted-fov|"
            "d3d11-inverted-fov|d3d11-single-threaded|vulkan|swapchain-budget|"
            "dcs|dcs-d3d11|dcs-latency|dcs-adaptive|dcs-throughput-down|"
            "dcs-throughput-gpu|d3d11-bridge|"
            "d3d11-bridge-acquire-ahead|d3d11-bridge-unsubmitted|"
            "d3d11-bridge-fallback|dcs-late-skip|dcs-triple-deep|"
            "dcs-triple-deep-jitter|dcs-triple-deep-quad|dcs-triple-scenes|"
            "dcs-adaptive-scenes|dcs-presenter-stall|dcs-triple-shrink|"
            "dcs-cadence|dcs-deep-hold|dcs-async-arm|dcs-cadence-exit|"
            "dcs-cadence-jitter|dcs-cadence-stall|dcs-cadence-idle|"
            "dcs-cadence-reidle|dcs-cadence-pause|dcs-cadence-close|"
            "dcs-cadence-panel|dcs-cadence-panel-single|dcs-cadence-panel-limit|"
            "dcs-free-cadence|dcs-free-cadence-deep|dcs-free-cadence-slots|"
            "dcs-free-cadence-ahead|dcs-free-cadence-light|dcs-free-cadence-live]\n";
        return EXIT_FAILURE;
    }
    g_dcs_d3d11_mode = argc == 4 && std::strcmp(argv[3], "dcs-d3d11") == 0;
    g_acquire_ahead_mode =
        argc == 4 && std::strcmp(argv[3], "d3d11-bridge-acquire-ahead") == 0;
    g_unsubmitted_mode =
        argc == 4 && std::strcmp(argv[3], "d3d11-bridge-unsubmitted") == 0;
    g_bridge_fallback_mode =
        argc == 4 && std::strcmp(argv[3], "d3d11-bridge-fallback") == 0;
    // DCS Control (0146).
    g_bridge_busy_mode =
        argc == 4 && std::strcmp(argv[3], "d3d11-bridge-busy") == 0;
    if (g_bridge_busy_mode) {
        g_bridge_prime_busy = GetEnvironmentVariableA("XRFG_TEST_PRIME_BUSY", nullptr, 0) != 0; // 0255
        SetEnvironmentVariableA("XRFG_TEST_PAIR_BUSY", "1");
    }
    g_d3d11_bridge_mode = g_acquire_ahead_mode || g_unsubmitted_mode ||
        g_bridge_fallback_mode || g_bridge_busy_mode ||
        (argc == 4 && std::strcmp(argv[3], "d3d11-bridge") == 0);
    g_live_swapchains = GetEnvironmentVariableA("XRFG_TEST_LIVE_SWAPCHAINS", nullptr, 0) != 0; // 0289
    g_unused_swapchain_mode = g_live_swapchains;
    g_adaptive_latency_mode =
        argc == 4 && std::strcmp(argv[3], "dcs-adaptive") == 0;
    g_late_skip_mode = argc == 4 && std::strcmp(argv[3], "dcs-late-skip") == 0;
    {
        const bool steady = argc == 4 && std::strcmp(argv[3], "dcs-triple-deep") == 0;
        const bool jitter = argc == 4 && std::strcmp(argv[3], "dcs-triple-deep-jitter") == 0;
        g_triple_deep_quad_mode =
            argc == 4 && std::strcmp(argv[3], "dcs-triple-deep-quad") == 0;
        g_triple_deep_mode = steady || jitter || g_triple_deep_quad_mode;
        g_triple_deep_jitter_us = jitter ? 3000 : 0;
        // DCS VR Control (0009).
        g_scenes_adaptive =
            argc == 4 && std::strcmp(argv[3], "dcs-adaptive-scenes") == 0;
        g_scenes_shrink =
            argc == 4 && std::strcmp(argv[3], "dcs-triple-shrink") == 0;
        g_scenes_triple_light = // DCS Control (0136)
            argc == 4 && std::strcmp(argv[3], "dcs-triple-scenes") == 0;
        g_scenes_mode = g_scenes_adaptive || g_scenes_shrink ||
            (argc == 4 && std::strcmp(argv[3], "dcs-triple-scenes") == 0);
        // DCS Control (0029).
        g_presenter_stall_end_mode =
            argc == 4 && std::strcmp(argv[3], "dcs-presenter-stall-end") == 0;
        g_presenter_stall_mode = g_presenter_stall_end_mode ||
            (argc == 4 && std::strcmp(argv[3], "dcs-presenter-stall") == 0);
        // DCS Control (0032).
        g_cadence_mode = argc == 4 && std::strcmp(argv[3], "dcs-cadence") == 0;
        // DCS Control (0160).
        g_free_cadence_mode = argc == 4 && std::strcmp(argv[3], "dcs-free-cadence") == 0;
        // DCS Control (0210): the same scenario under free cadence's slots.
        g_free_slots_mode = argc == 4 && std::strcmp(argv[3], "dcs-free-cadence-slots") == 0;
        // DCS Control (0219): and with DCS's one-ahead wait.
        g_free_ahead_mode = argc == 4 && std::strcmp(argv[3], "dcs-free-cadence-ahead") == 0;
        // DCS Control (0219): the deep pipeline named, and the light load.
        g_free_light_mode = argc == 4 && std::strcmp(argv[3], "dcs-free-cadence-light") == 0;
        g_free_ahead_mode = g_free_ahead_mode || g_free_light_mode;
        g_free_slots_mode = g_free_slots_mode || g_free_ahead_mode;
        // DCS Control (0220): and with the keys changed while it runs (the
        // deep pipeline too: tests/ofxr_bridge_free_cadence_live.ini).
        g_free_live_mode = argc == 4 && std::strcmp(argv[3], "dcs-free-cadence-live") == 0;
        g_free_deep_mode = g_free_slots_mode || g_free_live_mode ||
            (argc == 4 && std::strcmp(argv[3], "dcs-free-cadence-deep") == 0);
        g_free_cadence_mode = g_free_cadence_mode || g_free_slots_mode || g_free_deep_mode;
        // DCS Control (0059).
        g_cadence_exit_mode = argc == 4 && std::strcmp(argv[3], "dcs-cadence-exit") == 0;
        g_cadence_jitter_mode =
            argc == 4 && std::strcmp(argv[3], "dcs-cadence-jitter") == 0;
        g_cadence_stall_left_mode = // DCS Control (0135)
            argc == 4 && std::strcmp(argv[3], "dcs-cadence-stall_left") == 0;
        g_cadence_two_stall_mode = // DCS Control (0138)
            argc == 4 && std::strcmp(argv[3], "dcs-cadence-stall_two") == 0;
        const bool slots_two = argc == 4 && std::strcmp(argv[3], "dcs-cadence-slots_two") == 0;
        g_cadence_slots_mode = slots_two ||
            (argc == 4 && std::strcmp(argv[3], "dcs-cadence-slots_one") == 0);
        g_cadence_kept_mode = argc == 4 && std::strcmp(argv[3], "dcs-cadence-kept_two") == 0;
        g_cadence_two_mode = g_cadence_two_stall_mode || slots_two || g_cadence_kept_mode ||
            (argc == 4 && std::strcmp(argv[3], "dcs-cadence-steady_two") == 0);
        g_cadence_stall_mode = g_cadence_stall_left_mode || g_cadence_two_mode ||
            g_cadence_slots_mode ||
            (argc == 4 && std::strcmp(argv[3], "dcs-cadence-stall") == 0);
        // DCS Control (0060).
        g_cadence_idle_mode = argc == 4 && std::strcmp(argv[3], "dcs-cadence-idle") == 0;
        // DCS Control (0061).
        g_cadence_reidle_mode = argc == 4 && std::strcmp(argv[3], "dcs-cadence-reidle") == 0;
        g_cadence_pause_mode = argc == 4 && std::strcmp(argv[3], "dcs-cadence-pause") == 0;
        g_cadence_close_mode = argc == 4 && std::strcmp(argv[3], "dcs-cadence-close") == 0;
        g_cadence_61_mode =
            g_cadence_reidle_mode || g_cadence_pause_mode || g_cadence_close_mode;
        // DCS Control (0079).
        g_c23_held_mode = argc == 4 && std::strcmp(argv[3], "dcs-cadence-held") == 0;
        g_c23_limit_mode = argc == 4 && std::strcmp(argv[3], "dcs-cadence-limit") == 0;
        g_c23_hitch_mode = argc == 4 && std::strcmp(argv[3], "dcs-cadence-hitch") == 0;
        // DCS Control (0241).
        g_c23_panel_single_mode = argc == 4 && std::strcmp(argv[3], "dcs-cadence-panel-single") == 0;
        g_c23_panel_limit_mode = argc == 4 && std::strcmp(argv[3], "dcs-cadence-panel-limit") == 0;
        g_c23_panel_mode = g_c23_panel_single_mode || g_c23_panel_limit_mode ||
            (argc == 4 && std::strcmp(argv[3], "dcs-cadence-panel") == 0);
        if (g_c23_panel_mode) {
            SetEnvironmentVariableA("XRFG_TEST_CADENCE_WORK_US", "10000,9000");
            if (!g_c23_panel_single_mode && !g_c23_panel_limit_mode) {
                SetEnvironmentVariableA("XRFG_TEST_CADENCE_WORK_US", "1500,3500");
                SetEnvironmentVariableA("XRFG_TEST_CADENCE_WORK_AFTER_US", "10000,9000");
            }
        }
        // DCS Control (0131).
        g_c23_fixed_free_mode =
            argc == 4 && std::strcmp(argv[3], "dcs-leader-fixed-free") == 0;
        // DCS Control (0133).
        g_c23_fixed_off_mode =
            argc == 4 && std::strcmp(argv[3], "dcs-leader-fixed-off") == 0;
        g_c23_fixed_mode = g_c23_fixed_free_mode || g_c23_fixed_off_mode ||
            (argc == 4 && std::strcmp(argv[3], "dcs-leader-fixed") == 0);
        g_c23_mode = g_c23_held_mode || g_c23_limit_mode || g_c23_hitch_mode ||
            g_c23_panel_mode || g_c23_fixed_mode;
        if (g_c23_held_mode) {
            // Every first synthetic is one handed over unwritten for 0078's
            // detector (the layer's test switch), as on the headset.
            SetEnvironmentVariableA("XRFG_TEST_LEADER_UNWRITTEN", "1");
        }
        g_fixed_display_grid = g_cadence_jitter_mode || g_cadence_stall_mode ||
            g_cadence_idle_mode || g_cadence_61_mode || g_c23_held_mode ||
            g_c23_fixed_mode || // 0131
            g_c23_panel_mode || // 0241
            g_free_cadence_mode; // 0160: late frames lose slots, as on a headset
        if (g_cadence_stall_mode) {
            SetEnvironmentVariableA("XRFG_TEST_SLOW_PRIME", "150");
        } else if (g_cadence_exit_mode) {
            SetEnvironmentVariableA("XRFG_TEST_SLOW_PRIME", "60");
        }
        // DCS Control (0134): what these two check is what the layer does at
        // 1X and on leaving it - the told times, the slots re-presented at
        // their deadline, the presenter's submissions through a held prime -
        // not whether this machine's WARP is fast enough for 1X. Measured,
        // the test application's work is 1-1.5 ms of CPU and 3-4 ms of GPU
        // a frame on an idle machine and 10-12 ms at 1X beside CPU-bound
        // work (2026-11-29, the threads raised: BackgroundPriorityLift), over
        // 95% of the period: 1X was left on the work after its first second
        // and the scenario never held it. The work cadence is given is the
        // idle machine's (SessionState::test_cadence_cpu in the layer); the
        // missed slots are measured as before, so the exit on the held
        // primes is the layer's own.
        // DCS Control (0135): XRFG_TEST_MEASURED_WORK=1: no work given, the
        // measured work as before 0134 (by hand only; not for _left).
        // DCS Control (0139): and the scenarios that hold 1X for a second
        // before their own stretch (idle, reidle, pause, close): the measured
        // work at 1X left it on the work at the end of its first second
        // (2026-11-29: pause 2 of 10 idle, close 3 of 10 beside CPU load).
        // Beside the load pause still misses slots at 1X (its application
        // waits for its queue before each capture; see 0139's header).
        if (GetEnvironmentVariableA("XRFG_TEST_MEASURED_WORK", nullptr, 0) == 0 &&
            (g_cadence_stall_mode || g_cadence_exit_mode || g_cadence_idle_mode ||
             g_cadence_61_mode)) {
            SetEnvironmentVariableA("XRFG_TEST_CADENCE_WORK_US", "1500,3500");
        }
        if (g_cadence_stall_left_mode) { // DCS Control (0135)
            SetEnvironmentVariableA("XRFG_TEST_CADENCE_WORK_US", "1500,3500");
            SetEnvironmentVariableA("XRFG_TEST_CADENCE_WORK_AFTER_US", "12000,12000");
            SetEnvironmentVariableA("XRFG_TEST_SLOW_PRIME_ON_LEAVE", "1");
        }
        if (g_cadence_two_mode) { // DCS Control (0138)
            SetEnvironmentVariableA("XRFG_TEST_CADENCE_WORK_US", "12000,12000");
            SetEnvironmentVariableA("XRFG_TEST_SLOW_PAIR", "150");
        }
        // dcs-cadence-stall is dcs-cadence-jitter's shape from here on.
        g_cadence_jitter_shape = g_cadence_jitter_mode || g_cadence_stall_mode ||
            g_cadence_idle_mode || g_cadence_61_mode; // 0060, 0061
        // DCS Control (0050).
        g_deep_hold_mode = argc == 4 && std::strcmp(argv[3], "dcs-deep-hold") == 0;
        g_release_offset_mode = // 0081
            argc == 4 && std::strcmp(argv[3], "dcs-release-offset") == 0;
        if (char panel[16]{}; (g_deep_hold_mode || g_triple_deep_mode || g_late_skip_mode) && // 0291
            GetEnvironmentVariableA("XRFG_TEST_HOLD_PANEL", panel, sizeof(panel)) != 0) {
            g_hold_panel = std::strcmp(panel, "quad") == 0 ? XR_TYPE_COMPOSITION_LAYER_QUAD
                : std::strcmp(panel, "cylinder") == 0      ? XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR
                                                           : XR_TYPE_COMPOSITION_LAYER_CUBE_KHR;
            g_hold_panel_gpu = GetEnvironmentVariableA("XRFG_TEST_HOLD_PANEL_GPU", nullptr, 0) != 0;
            g_hold_panel_bridge = GetEnvironmentVariableA("XRFG_TEST_HOLD_PANEL_BRIDGE", nullptr, 0) != 0;
            g_d3d11_bridge_mode = g_d3d11_bridge_mode || g_hold_panel_bridge;
            g_hold_panel_passthrough =
                GetEnvironmentVariableA("XRFG_TEST_HOLD_PANEL_PASSTHROUGH", nullptr, 0) != 0;
            g_unused_swapchain_mode = true;
        }
        g_deep_hold_mode = g_deep_hold_mode || g_release_offset_mode;
        g_arm_refused_mode = argc == 4 && std::strcmp(argv[3], "dcs-arm-refused") == 0;
        g_async_arm_mode = g_arm_refused_mode ||
            (argc == 4 && std::strcmp(argv[3], "dcs-async-arm") == 0);
        g_slow_private_create_ms = g_async_arm_mode ? 80 : 0;
        // Bugfix round: or as the test asks.
        {
            char slow[16]{};
            const DWORD length = GetEnvironmentVariableA(
                "XRFG_TEST_SLOW_PRIVATE_CREATE_MS", slow, sizeof(slow));
            if (length > 0 && length < sizeof(slow)) {
                g_slow_private_create_ms = std::atoi(slow);
            }
        }
    }
    {
        const bool throughput_down =
            argc == 4 && std::strcmp(argv[3], "dcs-throughput-down") == 0;
        const bool throughput_gpu =
            argc == 4 && std::strcmp(argv[3], "dcs-throughput-gpu") == 0;
        g_throughput_mode = throughput_down || throughput_gpu;
        g_throughput_expect_downshift = throughput_down;
        g_throughput_cpu_ms = 5;
        g_throughput_gpu_ms = throughput_down ? 6 : 23;
        g_adaptive_latency_mode = g_adaptive_latency_mode || g_throughput_mode;
    }
    g_display_latency_mode = g_adaptive_latency_mode || g_late_skip_mode ||
        g_triple_deep_mode || g_scenes_mode || g_presenter_stall_mode ||
        g_cadence_mode || g_deep_hold_mode || g_async_arm_mode || // 0050
        g_free_cadence_mode || // 0160
        g_cadence_exit_mode || g_cadence_jitter_shape || // 0059
        g_c23_mode || // 0079
        (argc == 4 && std::strcmp(argv[3], "dcs-latency") == 0);
    g_dcs_mode = g_dcs_d3d11_mode || g_display_latency_mode ||
        (argc == 4 && std::strcmp(argv[3], "dcs") == 0);
    g_cropped_subimage_mode =
        argc == 4 && std::strcmp(argv[3], "cropped-split-eye") == 0;
    const bool d3d11_double_wide_mode =
        argc == 4 && std::strcmp(argv[3], "d3d11-double-wide") == 0;
    g_destroy_pending_space =
        argc == 4 && std::strcmp(argv[3], "steamvr-destroy-space") == 0;
    // dcs-latency and dcs-adaptive run on a runtime that is not SteamVR, as
    // DCS World on Pimax OpenXR does: the presenter comes by the pipelined
    // route and paces on the runtime's own wait.
    g_steamvr_presenter_mode = g_destroy_pending_space ||
        (g_dcs_mode && !g_display_latency_mode) ||
        (argc == 4 && std::strcmp(argv[3], "steamvr-presenter") == 0);
    g_single_threaded_mode =
        argc == 4 && std::strcmp(argv[3], "d3d11-single-threaded") == 0;
    g_vulkan_mode = argc == 4 && std::strcmp(argv[3], "vulkan") == 0;
    g_swapchain_budget_mode =
        argc == 4 && std::strcmp(argv[3], "swapchain-budget") == 0;
    g_steamvr_runtime_mode = g_steamvr_presenter_mode ||
        g_single_threaded_mode ||
        (argc == 4 && std::strcmp(argv[3], "steamvr-inline") == 0);
    g_destroy_pending_swapchain =
        argc == 4 && std::strcmp(argv[3], "flight-destroy-swapchain") == 0;
    g_flight_simulator_mode = g_destroy_pending_swapchain ||
        (argc == 4 && std::strcmp(argv[3], "flight-simulator") == 0);
    g_test_application_thread_id = GetCurrentThreadId();
    g_inverted_vertical_fov = argc == 4 &&
        (std::strcmp(argv[3], "inverted-fov") == 0 ||
         std::strcmp(argv[3], "d3d11-inverted-fov") == 0);
    g_d3d11_interop_mode = argc == 4 &&
        (std::strcmp(argv[3], "d3d11-interop") == 0 ||
         std::strcmp(argv[3], "d3d11-inverted-fov") == 0 ||
         d3d11_double_wide_mode || g_single_threaded_mode ||
         g_dcs_d3d11_mode || g_d3d11_bridge_mode);
    g_uevr_pipelined_display_time_mode =
        argc == 4 && std::strcmp(argv[3], "uevr-pipelined-time") == 0;
    g_double_wide_mode = argc == 4 &&
        (std::strcmp(argv[3], "double-wide") == 0 ||
         d3d11_double_wide_mode || g_uevr_pipelined_display_time_mode);
    g_split_eye_mode = argc == 4 &&
        (std::strcmp(argv[3], "split-eye") == 0 || g_cropped_subimage_mode);
    {
        std::filesystem::path ini = std::filesystem::path(argv[1]).parent_path() /
            L"ofxr_bridge.ini";
        // Same default as the layer: on unless the ini says 0.
        g_free_live_ini = ini; // DCS Control (0220)
        g_deep_pipeline = GetPrivateProfileIntW(
            L"ofxr", L"deep_pipeline", 1, ini.wstring().c_str()) != 0;
        if (GetPrivateProfileIntW(
                L"ofxr", L"triple_frame_gen", 0, ini.wstring().c_str()) != 0) {
            // What the flag stands for in this file is the synthetic ring's
            // two slots, and 3X takes two as well: one per synthetic.
            g_frames_per_application_frame = 3;
            g_deep_pipeline = true;
        }
        // DCS VR Control (0009): off unless the ini says 1, as the layer.
        g_late_skip_expected = GetPrivateProfileIntW(
            L"ofxr", L"late_frame_skip", 0, ini.wstring().c_str()) != 0;
        // DCS Control (0050): off unless the ini says 1, as the layer.
        g_deep_hold_expected = GetPrivateProfileIntW(
            L"ofxr", L"pipelined_deep_hold", 0, ini.wstring().c_str()) != 0 &&
            // DCS Control (0291): with a panel, unless the ini says 0.
            (g_hold_panel == XR_TYPE_UNKNOWN ||
             (g_hold_panel != XR_TYPE_COMPOSITION_LAYER_CUBE_KHR && GetPrivateProfileIntW(
                 L"ofxr", L"pipelined_deep_hold_panels", 1, ini.wstring().c_str()) != 0)) &&
            !hold_panel_refused();
        g_async_arm_expected = GetPrivateProfileIntW(
            L"ofxr", L"async_arm", 0, ini.wstring().c_str()) != 0;
        // Adaptive 2X/3X reserves 3X's ring from the start, on a binding 3X
        // covers - any but a D3D11 session left on the interop.
        // DCS Control (0034): except at the shallow depth starting in 2X on a
        // D3D12 binding (the D3D11 bridge's included), where the second
        // synthetic slot is made only when 3X first needs it
        // (`lazy_synthetic_slot`, on unless the ini says 0): one synthetic
        // slot for a run that stays in 2X.
        if (GetPrivateProfileIntW(
                L"ofxr", L"adaptive_frame_gen", 0, ini.wstring().c_str()) != 0 &&
            !(g_d3d11_interop_mode && !g_d3d11_bridge_mode)) {
            g_lazy_second_synthetic = !g_deep_pipeline && g_frames_per_application_frame == 2 &&
                !g_vulkan_mode &&
                GetPrivateProfileIntW(
                    L"ofxr", L"lazy_synthetic_slot", 1, ini.wstring().c_str()) != 0;
            if (!g_lazy_second_synthetic) {
                g_deep_pipeline = true;
            }
        }
    }
    if (argc == 4 && !g_split_eye_mode && !g_double_wide_mode &&
        !g_d3d11_interop_mode && !g_steamvr_runtime_mode &&
        !g_flight_simulator_mode && !g_uevr_pipelined_display_time_mode &&
        !g_inverted_vertical_fov && !g_vulkan_mode && !g_swapchain_budget_mode &&
        !g_display_latency_mode) {
        std::cerr << "unknown test mode\n";
        return EXIT_FAILURE;
    }

    // Scenarios of one build folder run side by side: everything named here or by
    // the layer carries this process's id or its own folder, except the engine
    // module's blocks (cockpit mask, motion, symbols), which the layer opens by
    // name: with a name of its own a scenario reads none of another program.
    if (GetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", nullptr, 0) == 0) {
        const std::wstring own_blocks = L"_call_chain_" + std::to_wstring(GetCurrentProcessId());
        SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", own_blocks.c_str());
    }
    {
        std::ofstream reset_log(argv[2], std::ios::out | std::ios::trunc);
        if (!reset_log) {
            std::cerr << "failed to truncate the fake-runtime log\n";
            return EXIT_FAILURE;
        }
    }
    g_log_path = argv[2];
    if (g_vulkan_mode ? !initialize_vulkan()
        : g_d3d11_interop_mode ? !initialize_d3d11()
                               : !initialize_d3d12()) {
        return EXIT_FAILURE;
    }

    const HMODULE module = LoadLibraryA(argv[1]);
    if (module == nullptr) {
        std::cerr << "LoadLibrary failed: " << GetLastError() << '\n';
        return EXIT_FAILURE;
    }
    if (GetEnvironmentVariableA("XRFG_TEST_TWO_LAYER_MODES", nullptr, 0) != 0) {
        g_two_layer_mode_key = reinterpret_cast<FgModeKeyFunction>(
            GetProcAddress(module, "OFXR_FgModeKeyV1"));
        if (g_two_layer_mode_key == nullptr) {
            std::cerr << "two layers: the layer has no frame generation key\n";
            return EXIT_FAILURE;
        }
    }

    const auto negotiate = reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(
        GetProcAddress(module, "xrNegotiateLoaderApiLayerInterface"));
    if (negotiate == nullptr) {
        return EXIT_FAILURE;
    }

    XrNegotiateLoaderInfo loader_info{};
    loader_info.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
    loader_info.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
    loader_info.structSize = sizeof(loader_info);
    loader_info.minInterfaceVersion = 1;
    loader_info.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    loader_info.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
    loader_info.maxApiVersion = XR_CURRENT_API_VERSION;

    XrNegotiateApiLayerRequest request{};
    request.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST;
    request.structVersion = XR_API_LAYER_INFO_STRUCT_VERSION;
    request.structSize = sizeof(request);
    if (XR_FAILED(negotiate(&loader_info, kLayerName, &request))) {
        return EXIT_FAILURE;
    }

    XrApiLayerNextInfo next_info{};
    next_info.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO;
    next_info.structVersion = XR_API_LAYER_NEXT_INFO_STRUCT_VERSION;
    next_info.structSize = sizeof(next_info);
    strcpy_s(next_info.layerName, kLayerName);
    next_info.nextGetInstanceProcAddr = fake_get_instance_proc_addr;
    next_info.nextCreateApiLayerInstance = fake_create_api_layer_instance;

    XrApiLayerCreateInfo layer_info{};
    layer_info.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO;
    layer_info.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION;
    layer_info.structSize = sizeof(layer_info);
    layer_info.nextInfo = &next_info;

    XrInstanceCreateInfo instance_info{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(instance_info.applicationInfo.applicationName, "XRFG fake runtime test");
    strcpy_s(instance_info.applicationInfo.engineName, "XRFG tests");
    instance_info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    // A D3D11 application enables the D3D11 extension, and the D3D11 bridge
    // keys on that to add the D3D12 one for the runtime.
    const char* const d3d11_extensions[] = {"XR_KHR_D3D11_enable"};
    if (g_d3d11_interop_mode) {
        instance_info.enabledExtensionNames = d3d11_extensions;
        instance_info.enabledExtensionCount = 1;
    }

    // A layer above this one (Cheeky Foveated DLSS) probes the extension
    // list through this layer's xrGetInstanceProcAddr with XR_NULL_HANDLE
    // before creating the instance, and enables eye tracking only if the
    // answer lists what it needs. The answer has to be the runtime's list.
    {
        PFN_xrVoidFunction probe = nullptr;
        if (XR_FAILED(request.getInstanceProcAddr(
                XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties", &probe)) ||
            probe == nullptr) {
            std::cerr << "null-instance xrEnumerateInstanceExtensionProperties not resolved\n";
            return EXIT_FAILURE;
        }
        std::uint32_t count = 0;
        const auto enumerate = reinterpret_cast<PFN_xrEnumerateInstanceExtensionProperties>(probe);
        if (XR_FAILED(enumerate(nullptr, 0, &count, nullptr)) ||
            count != (g_d3d11_bridge_mode ? 3U : 2U)) { // 0008: + visibility mask
            std::cerr << "null-instance extension enumeration did not reach the runtime\n";
            return EXIT_FAILURE;
        }
        PFN_xrVoidFunction unknown = nullptr;
        if (request.getInstanceProcAddr(XR_NULL_HANDLE, "xrCreateSession", &unknown) !=
                XR_ERROR_FUNCTION_UNSUPPORTED || unknown != nullptr) {
            std::cerr << "null-instance query for an instance function must stay unsupported\n";
            return EXIT_FAILURE;
        }
    }

    XrInstance instance = XR_NULL_HANDLE;
    if (XR_FAILED(request.createApiLayerInstance(&instance_info, &layer_info, &instance)) ||
        instance != g_instance) {
        return EXIT_FAILURE;
    }

    const auto create_session = get_layer_function<PFN_xrCreateSession>(request.getInstanceProcAddr, "xrCreateSession");
    const auto destroy_session = get_layer_function<PFN_xrDestroySession>(request.getInstanceProcAddr, "xrDestroySession");
    const auto begin_session = get_layer_function<PFN_xrBeginSession>(request.getInstanceProcAddr, "xrBeginSession");
    const auto end_session = get_layer_function<PFN_xrEndSession>(request.getInstanceProcAddr, "xrEndSession");
    const auto wait_frame = get_layer_function<PFN_xrWaitFrame>(request.getInstanceProcAddr, "xrWaitFrame");
    const auto begin_frame = get_layer_function<PFN_xrBeginFrame>(request.getInstanceProcAddr, "xrBeginFrame");
    const auto end_frame = get_layer_function<PFN_xrEndFrame>(request.getInstanceProcAddr, "xrEndFrame");
    const auto locate_views = get_layer_function<PFN_xrLocateViews>(request.getInstanceProcAddr, "xrLocateViews");
    const auto create_swapchain = get_layer_function<PFN_xrCreateSwapchain>(request.getInstanceProcAddr, "xrCreateSwapchain");
    const auto destroy_swapchain = get_layer_function<PFN_xrDestroySwapchain>(request.getInstanceProcAddr, "xrDestroySwapchain");
    const auto destroy_space = get_layer_function<PFN_xrDestroySpace>(request.getInstanceProcAddr, "xrDestroySpace");
    const auto poll_event = get_layer_function<PFN_xrPollEvent>(request.getInstanceProcAddr, "xrPollEvent");
    const auto enumerate_images = get_layer_function<PFN_xrEnumerateSwapchainImages>(request.getInstanceProcAddr, "xrEnumerateSwapchainImages");
    const auto acquire_image = get_layer_function<PFN_xrAcquireSwapchainImage>(request.getInstanceProcAddr, "xrAcquireSwapchainImage");
    const auto wait_image = get_layer_function<PFN_xrWaitSwapchainImage>(request.getInstanceProcAddr, "xrWaitSwapchainImage");
    const auto release_image = get_layer_function<PFN_xrReleaseSwapchainImage>(request.getInstanceProcAddr, "xrReleaseSwapchainImage");
    const auto destroy_instance = get_layer_function<PFN_xrDestroyInstance>(request.getInstanceProcAddr, "xrDestroyInstance");

    if (!create_session || !destroy_session || !begin_session || !end_session || !wait_frame ||
        !begin_frame || !end_frame || !locate_views || !create_swapchain || !destroy_swapchain ||
        !enumerate_images || !acquire_image || !wait_image || !release_image || !destroy_instance || !poll_event) {
        return EXIT_FAILURE;
    }

    // The layer forwards events untouched. Both branches: the session state
    // change it records, and the empty-queue answer it must pass through
    // without inventing one.
    XrEventDataBuffer polled{XR_TYPE_EVENT_DATA_BUFFER};
    const XrResult first_poll = poll_event(instance, &polled);
    const auto* polled_state =
        reinterpret_cast<const XrEventDataSessionStateChanged*>(&polled);
    XrEventDataBuffer drained{XR_TYPE_EVENT_DATA_BUFFER};
    const XrResult second_poll = poll_event(instance, &drained);
    if (first_poll != XR_SUCCESS ||
        polled.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED ||
        polled_state->session != g_session ||
        polled_state->state != kFakeSessionState ||
        polled_state->time != kFakeSessionStateTime ||
        second_poll != XR_EVENT_UNAVAILABLE ||
        g_poll_event_calls.load(std::memory_order_relaxed) != 2) {
        return EXIT_FAILURE;
    }

    XrGraphicsBindingD3D12KHR graphics_binding{
        XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
    graphics_binding.device = g_device.Get();
    graphics_binding.queue = g_queue.Get();
    XrGraphicsBindingD3D11KHR d3d11_graphics_binding{
        XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
    d3d11_graphics_binding.device = g_d3d11_device.Get();
    XrGraphicsBindingVulkanKHR vulkan_graphics_binding{
        XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR};
    vulkan_graphics_binding.instance = g_vulkan.instance;
    vulkan_graphics_binding.physicalDevice = g_vulkan.physical_device;
    vulkan_graphics_binding.device = g_vulkan.device;
    vulkan_graphics_binding.queueFamilyIndex = g_vulkan.queue_family;
    vulkan_graphics_binding.queueIndex = 0;
    XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO};
    session_info.next = g_vulkan_mode
        ? static_cast<const void*>(&vulkan_graphics_binding)
        : g_d3d11_interop_mode
            ? static_cast<const void*>(&d3d11_graphics_binding)
            : static_cast<const void*>(&graphics_binding);
    session_info.systemId = 1;
    XrSession session = XR_NULL_HANDLE;
    XrSessionBeginInfo session_begin_info{XR_TYPE_SESSION_BEGIN_INFO};
    session_begin_info.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    if (XR_FAILED(create_session(instance, &session_info, &session)) ||
        XR_FAILED(begin_session(session, &session_begin_info))) {
        return EXIT_FAILURE;
    }

    XrSwapchainCreateInfo swapchain_info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    // A Vulkan application through OpenComposite copies its own texture into
    // the swapchain image and asks for nothing but TRANSFER_DST.
    swapchain_info.usageFlags = g_vulkan_mode
        ? XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT
        : XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    // A Vulkan session's swapchain format is a VkFormat.
    swapchain_info.format = g_vulkan_mode
        ? static_cast<std::int64_t>(VK_FORMAT_R8G8B8A8_UNORM)
        : static_cast<std::int64_t>(DXGI_FORMAT_R8G8B8A8_UNORM);
    swapchain_info.sampleCount = 1;
    swapchain_info.width = g_double_wide_mode ? 8 : 4;
    swapchain_info.height = 4;
    swapchain_info.faceCount = 1;
    swapchain_info.arraySize =
        (g_split_eye_mode || g_double_wide_mode) ? 1 : 2;
    swapchain_info.mipCount = (g_d3d11_interop_mode || g_vulkan_mode) ? 3 : 1;

    if (g_split_eye_mode) {
        XrSwapchain left_swapchain = XR_NULL_HANDLE;
        XrSwapchain right_swapchain = XR_NULL_HANDLE;
        std::array<XrSwapchainImageD3D12KHR, 3> enumerated_images{};
        for (auto& image : enumerated_images) {
            image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR;
        }
        auto enumerate_application_images = [&](XrSwapchain handle) {
            std::uint32_t count = 0;
            return XR_SUCCEEDED(enumerate_images(
                       handle,
                       static_cast<std::uint32_t>(enumerated_images.size()),
                       &count,
                       reinterpret_cast<XrSwapchainImageBaseHeader*>(
                           enumerated_images.data()))) &&
                   count == enumerated_images.size();
        };
        if (XR_FAILED(create_swapchain(
                session,
                &swapchain_info,
                &left_swapchain)) ||
            left_swapchain != g_application_swapchain ||
            !enumerate_application_images(left_swapchain) ||
            XR_FAILED(create_swapchain(
                session,
                &swapchain_info,
                &right_swapchain)) ||
            right_swapchain != g_application_swapchain_right ||
            !enumerate_application_images(right_swapchain)) {
            return EXIT_FAILURE;
        }

        XrSwapchainImageAcquireInfo acquire_info{
            XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        XrSwapchainImageWaitInfo image_wait_info{
            XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        image_wait_info.timeout = XR_INFINITE_DURATION;
        XrSwapchainImageReleaseInfo release_info{
            XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        auto capture_application_image = [&](XrSwapchain handle) {
            std::uint32_t index = 0;
            return XR_SUCCEEDED(acquire_image(handle, &acquire_info, &index)) &&
                   index == 2 &&
                   XR_SUCCEEDED(wait_image(handle, &image_wait_info)) &&
                   XR_SUCCEEDED(release_image(handle, &release_info));
        };

        std::array<XrCompositionLayerProjectionView, 2> projection_views{};
        for (std::uint32_t index = 0; index < projection_views.size(); ++index) {
            auto& view = projection_views[index];
            view.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
            view.pose.orientation.w = 1.0F;
            view.subImage.swapchain =
                index == 0 ? left_swapchain : right_swapchain;
            view.subImage.imageRect.offset =
                g_cropped_subimage_mode ? XrOffset2Di{0, 1}
                                        : XrOffset2Di{0, 0};
            view.subImage.imageRect.extent =
                g_cropped_subimage_mode ? XrExtent2Di{4, 2}
                                        : XrExtent2Di{4, 4};
            view.subImage.imageArrayIndex = 0;
        }
        std::array<XrCompositionLayerProjection, 2> eye_projections{{
            {XR_TYPE_COMPOSITION_LAYER_PROJECTION},
            {XR_TYPE_COMPOSITION_LAYER_PROJECTION},
        }};
        for (std::size_t index = 0; index < eye_projections.size(); ++index) {
            eye_projections[index].space = g_space;
            eye_projections[index].viewCount = 1;
            eye_projections[index].views = &projection_views[index];
        }

        XrCompositionLayerQuad passthrough_quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
        passthrough_quad.space = g_space;
        passthrough_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        passthrough_quad.pose.orientation.w = 1.0F;
        passthrough_quad.size = {1.0F, 1.0F};
        passthrough_quad.subImage.swapchain = left_swapchain;
        passthrough_quad.subImage.imageRect.extent = {4, 4};
        const auto* passthrough_base =
            reinterpret_cast<const XrCompositionLayerBaseHeader*>(
                &passthrough_quad);
        g_expected_passthrough_layer = passthrough_base;
        const XrCompositionLayerBaseHeader* layers[] = {
            reinterpret_cast<const XrCompositionLayerBaseHeader*>(
                &eye_projections[0]),
            reinterpret_cast<const XrCompositionLayerBaseHeader*>(
                &eye_projections[1]),
            passthrough_base,
        };

        auto submit_frame = [&](XrTime display_time) {
            XrViewLocateInfo locate_info{XR_TYPE_VIEW_LOCATE_INFO};
            locate_info.viewConfigurationType =
                XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            locate_info.displayTime = display_time;
            locate_info.space = g_space;
            XrViewState view_state{XR_TYPE_VIEW_STATE};
            std::array<XrView, 2> views{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
            std::uint32_t view_count = 0;
            if (XR_FAILED(locate_views(
                    session,
                    &locate_info,
                    &view_state,
                    static_cast<std::uint32_t>(views.size()),
                    &view_count,
                    views.data())) ||
                view_count != views.size()) {
                return false;
            }
            for (std::uint32_t index = 0; index < projection_views.size(); ++index) {
                const XrView submitted =
                    fake_submitted_view_for_time(display_time, index);
                projection_views[index].pose = submitted.pose;
                projection_views[index].fov = submitted.fov;
            }
            XrFrameEndInfo frame_end_info{XR_TYPE_FRAME_END_INFO};
            frame_end_info.displayTime = display_time;
            frame_end_info.environmentBlendMode =
                XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            frame_end_info.layerCount =
                static_cast<std::uint32_t>(std::size(layers));
            frame_end_info.layers = layers;
            return XR_SUCCEEDED(end_frame(session, &frame_end_info));
        };

        XrFrameWaitInfo frame_wait_info{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameBeginInfo frame_begin_info{XR_TYPE_FRAME_BEGIN_INFO};
        XrFrameState frame_a{XR_TYPE_FRAME_STATE};
        XrFrameState frame_b{XR_TYPE_FRAME_STATE};
        XrFrameState frame_c{XR_TYPE_FRAME_STATE};
        const bool frame_sequence_succeeded =
            XR_SUCCEEDED(wait_frame(session, &frame_wait_info, &frame_a)) &&
            frame_a.predictedDisplayTime == 100 &&
            XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) &&
            capture_application_image(left_swapchain) &&
            capture_application_image(right_swapchain) &&
            submit_frame(frame_a.predictedDisplayTime) &&
            wait_for_queue_idle() &&
            XR_SUCCEEDED(wait_frame(session, &frame_wait_info, &frame_b)) &&
            frame_b.predictedDisplayTime == 200 &&
            XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) &&
            capture_application_image(left_swapchain) &&
            capture_application_image(right_swapchain) &&
            submit_frame(frame_b.predictedDisplayTime) &&
            wait_for_queue_idle() &&
            // The first frame arms generation and passes through, so reaching
            // a generated pair takes one application frame longer than it did
            // when the private swapchains were taken at enumeration.
            XR_SUCCEEDED(wait_frame(session, &frame_wait_info, &frame_c)) &&
            frame_c.predictedDisplayTime == 300 &&
            XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) &&
            capture_application_image(left_swapchain) &&
            capture_application_image(right_swapchain) &&
            submit_frame(frame_c.predictedDisplayTime) &&
            wait_for_queue_idle();

        g_expected_passthrough_layer = nullptr;
        const bool teardown_succeeded =
            XR_SUCCEEDED(end_session(session)) &&
            XR_SUCCEEDED(destroy_swapchain(left_swapchain)) &&
            XR_SUCCEEDED(destroy_swapchain(right_swapchain)) &&
            XR_SUCCEEDED(destroy_session(session)) &&
            XR_SUCCEEDED(destroy_instance(instance));
        FreeLibrary(module);

        std::vector<EndFrameRecord> end_records;
        {
            std::scoped_lock lock(g_end_records_mutex);
            end_records = g_end_records;
        }
        const auto nearly_equal = [](float actual, float expected) {
            return std::fabs(actual - expected) <= 1.0e-5F;
        };
        const auto camera_matches = [&](const EndFrameRecord& record,
                                        XrTime metadata_time) {
            for (std::uint32_t index = 0; index < record.poses.size(); ++index) {
                const XrView expected =
                    fake_submitted_view_for_time(metadata_time, index);
                const XrPosef& pose = record.poses[index];
                const XrFovf& fov = record.fovs[index];
                if (!nearly_equal(pose.orientation.y, expected.pose.orientation.y) ||
                    !nearly_equal(pose.orientation.w, expected.pose.orientation.w) ||
                    !nearly_equal(pose.position.x, expected.pose.position.x) ||
                    !nearly_equal(pose.position.y, expected.pose.position.y) ||
                    !nearly_equal(pose.position.z, expected.pose.position.z) ||
                    !nearly_equal(fov.angleLeft, expected.fov.angleLeft) ||
                    !nearly_equal(fov.angleRight, expected.fov.angleRight) ||
                    !nearly_equal(fov.angleUp, expected.fov.angleUp) ||
                    !nearly_equal(fov.angleDown, expected.fov.angleDown)) {
                    return false;
                }
            }
            return true;
        };
        const auto record_matches = [&](std::size_t index,
                                         XrTime time,
                                         SubmittedTarget target,
                                         XrTime metadata_time,
                                         std::uint32_t layer_count,
                                         bool passthrough_layer_preserved,
                                         std::uint32_t passthrough_layer_index) {
            const XrRect2Di expected_rect = g_cropped_subimage_mode
                ? XrRect2Di{{0, 1}, {4, 2}}
                : XrRect2Di{{0, 0}, {4, 4}};
            const bool rects_match = index < end_records.size() &&
                std::all_of(
                    end_records[index].image_rects.begin(),
                    end_records[index].image_rects.end(),
                    [&](const XrRect2Di& rect) {
                        return rect.offset.x == expected_rect.offset.x &&
                               rect.offset.y == expected_rect.offset.y &&
                               rect.extent.width == expected_rect.extent.width &&
                               rect.extent.height == expected_rect.extent.height;
                    });
            return index < end_records.size() && rects_match &&
                   end_records[index].display_time == time &&
                   end_records[index].target == target &&
                   end_records[index].layer_count == layer_count &&
                   end_records[index].space == g_space &&
                   end_records[index].passthrough_layer_preserved ==
                       passthrough_layer_preserved &&
                   end_records[index].passthrough_layer_index ==
                       passthrough_layer_index &&
                   camera_matches(end_records[index], metadata_time);
        };
        const bool valid =
            frame_sequence_succeeded && teardown_succeeded &&
            end_records.size() == 4 &&
            // The first frame arms and passes through, the second primes, and
            // the pair is the third.
            record_matches(0, 100, SubmittedTarget::original, 100, 3, true, 2) &&
            record_matches(1, 200, SubmittedTarget::current, 200, 3, true, 2) &&
            record_matches(2, 300, SubmittedTarget::synthetic, 300, 3, true, 2) &&
            record_matches(3, 400, SubmittedTarget::current, 300, 3, true, 2) &&
            g_wait_frame_calls.load(std::memory_order_relaxed) == 4 &&
            g_begin_frame_calls.load(std::memory_order_relaxed) == 4 &&
            g_end_frame_calls.load(std::memory_order_relaxed) == 4 &&
            g_locate_views_calls.load(std::memory_order_relaxed) == 3 &&
            // Two application swapchains, each backed by two current slots
            // and however many synthetic slots this depth needs.
            g_synthetic_private_creates.load(std::memory_order_relaxed) ==
                (g_deep_pipeline ? 4U : 2U) &&
            g_create_swapchain_calls.load(std::memory_order_relaxed) ==
                6 + g_synthetic_private_creates.load(std::memory_order_relaxed) &&
            g_destroy_swapchain_calls.load(std::memory_order_relaxed) ==
                g_create_swapchain_calls.load(std::memory_order_relaxed) &&
            g_application_release_calls.load(std::memory_order_relaxed) == 6 &&
            g_current_acquire_calls.load(std::memory_order_relaxed) == 4 &&
            g_current_wait_calls.load(std::memory_order_relaxed) == 4 &&
            g_current_release_calls.load(std::memory_order_relaxed) == 4 &&
            g_synthetic_acquire_calls.load(std::memory_order_relaxed) == 2 &&
            g_synthetic_wait_calls.load(std::memory_order_relaxed) == 2 &&
            g_synthetic_release_calls.load(std::memory_order_relaxed) == 2 &&
            g_current_create_info_valid.load(std::memory_order_acquire) &&
            g_synthetic_create_info_valid.load(std::memory_order_acquire) &&
            g_waited_display_times.empty() && !g_begun_display_time;
        if (!valid) {
            return EXIT_FAILURE;
        }
        std::cout << (g_cropped_subimage_mode
                          ? "OpenXR cropped split-eye fake-runtime call-chain test passed\n"
                          : "OpenXR split-eye fake-runtime call-chain test passed\n");
        return EXIT_SUCCESS;
    }

    XrSwapchain swapchain = XR_NULL_HANDLE;
    if (XR_FAILED(create_swapchain(session, &swapchain_info, &swapchain))) {
        return EXIT_FAILURE;
    }
    // Two layers: the focus layer's swapchain, 8 x 8, two slices.
    XrSwapchain two_layer_focus = XR_NULL_HANDLE;
    if (g_two_layer_mode) {
        XrSwapchainCreateInfo focus_info = swapchain_info;
        focus_info.width = 8;
        focus_info.height = 8;
        if (XR_FAILED(create_swapchain(session, &focus_info, &two_layer_focus))) {
            std::cerr << "two layers: the focus swapchain was refused\n";
            return EXIT_FAILURE;
        }
        g_two_layer_focus.store(two_layer_focus, std::memory_order_release);
        // The application asks for its images, as it does for the first.
        std::array<XrSwapchainImageD3D12KHR, 3> focus_images{};
        for (auto& image : focus_images) {
            image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR;
        }
        std::uint32_t focus_count = 0;
        if (XR_FAILED(enumerate_images(two_layer_focus, 0, &focus_count, nullptr)) || focus_count != 3 ||
            XR_FAILED(enumerate_images(two_layer_focus, 3, &focus_count,
                reinterpret_cast<XrSwapchainImageBaseHeader*>(focus_images.data())))) {
            std::cerr << "two layers: the focus swapchain's images could not be enumerated\n";
            return EXIT_FAILURE;
        }
    }
    // DCS VR Control (0008): see g_bridge_lazy.
    g_bridge_lazy = g_d3d11_bridge_mode && swapchain != g_application_swapchain;
    // d3d11-bridge: a depth swapchain in the packed format, which the
    // bridge cannot share. The creation must succeed, the application must
    // get D3D11 textures it can bind as depth, and the depth information
    // it chains into its views must never reach the runtime.
    XrSwapchain depth_swapchain = XR_NULL_HANDLE;
    std::array<XrSwapchainImageD3D11KHR, 3> d3d11_depth_images{};
    if (g_d3d11_bridge_mode && !g_acquire_ahead_mode) {
        XrSwapchainCreateInfo depth_info = swapchain_info;
        depth_info.usageFlags = XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        depth_info.format = static_cast<std::int64_t>(DXGI_FORMAT_D24_UNORM_S8_UINT);
        for (auto& image : d3d11_depth_images) {
            image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
        }
        std::uint32_t depth_count = 0;
        if (XR_FAILED(create_swapchain(session, &depth_info, &depth_swapchain)) ||
            depth_swapchain != g_application_depth_swapchain ||
            XR_FAILED(enumerate_images(
                depth_swapchain,
                static_cast<std::uint32_t>(d3d11_depth_images.size()),
                &depth_count,
                reinterpret_cast<XrSwapchainImageBaseHeader*>(d3d11_depth_images.data()))) ||
            depth_count != 3) {
            std::cerr << "d3d11-bridge: the packed depth swapchain was refused\n";
            ComPtr<ID3D11InfoQueue> info_queue;
            if (SUCCEEDED(g_d3d11_device.As(&info_queue))) {
                const UINT64 count = info_queue->GetNumStoredMessages();
                for (UINT64 message_index = 0; message_index < count; ++message_index) {
                    SIZE_T length = 0;
                    if (FAILED(info_queue->GetMessage(message_index, nullptr, &length)) || length == 0) {
                        continue;
                    }
                    std::vector<char> bytes(length);
                    auto* message = reinterpret_cast<D3D11_MESSAGE*>(bytes.data());
                    if (SUCCEEDED(info_queue->GetMessage(message_index, message, &length))) {
                        std::cerr << "  D3D11: " << message->pDescription << '\n';
                    }
                }
            }
            return EXIT_FAILURE;
        }
        D3D11_DEPTH_STENCIL_VIEW_DESC view_description{};
        view_description.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        view_description.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        view_description.Texture2DArray.ArraySize = 2;
        ComPtr<ID3D11DepthStencilView> depth_view;
        if (d3d11_depth_images[0].texture == nullptr ||
            FAILED(g_d3d11_device->CreateDepthStencilView(
                d3d11_depth_images[0].texture, &view_description, depth_view.GetAddressOf()))) {
            std::cerr << "d3d11-bridge: the application cannot bind the depth texture\n";
            return EXIT_FAILURE;
        }
    }

    std::uint32_t image_count = 0;
    XrSwapchainImageAcquireInfo acquire_info{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    XrSwapchainImageWaitInfo image_wait_info{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    image_wait_info.timeout = XR_INFINITE_DURATION;
    XrSwapchainImageReleaseInfo release_info{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    std::uint32_t acquired_index = 0;
    std::array<XrSwapchainImageD3D12KHR, 3> swapchain_images{};
    std::array<XrSwapchainImageD3D11KHR, 3> d3d11_swapchain_images{};
    std::array<XrSwapchainImageVulkanKHR, 3> vulkan_swapchain_images{};
    for (auto& image : swapchain_images) {
        image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR;
    }
    for (auto& image : d3d11_swapchain_images) {
        image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
    }
    for (auto& image : vulkan_swapchain_images) {
        image.type = XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR;
    }
    std::array<XrSwapchainImageD3D12KHR, 2> partial_images{};
    std::array<XrSwapchainImageD3D11KHR, 2> d3d11_partial_images{};
    std::array<XrSwapchainImageVulkanKHR, 2> vulkan_partial_images{};
    for (auto& image : partial_images) {
        image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR;
    }
    for (auto& image : d3d11_partial_images) {
        image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
    }
    for (auto& image : vulkan_partial_images) {
        image.type = XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR;
    }
    XrSwapchainImageBaseHeader* const full_image_headers =
        g_vulkan_mode
            ? reinterpret_cast<XrSwapchainImageBaseHeader*>(
                  vulkan_swapchain_images.data())
            : g_d3d11_interop_mode
                ? reinterpret_cast<XrSwapchainImageBaseHeader*>(
                      d3d11_swapchain_images.data())
                : reinterpret_cast<XrSwapchainImageBaseHeader*>(
                      swapchain_images.data());
    XrSwapchainImageBaseHeader* const partial_image_headers =
        g_vulkan_mode
            ? reinterpret_cast<XrSwapchainImageBaseHeader*>(
                  vulkan_partial_images.data())
            : g_d3d11_interop_mode
                ? reinterpret_cast<XrSwapchainImageBaseHeader*>(
                      d3d11_partial_images.data())
                : reinterpret_cast<XrSwapchainImageBaseHeader*>(
                      partial_images.data());
    if (XR_FAILED(enumerate_images(swapchain, 0, &image_count, nullptr)) || image_count != 3 ||
        enumerate_images(
            swapchain,
            static_cast<std::uint32_t>(partial_images.size()),
            &image_count,
            partial_image_headers) !=
            XR_ERROR_SIZE_INSUFFICIENT ||
        XR_FAILED(enumerate_images(
            swapchain,
            static_cast<std::uint32_t>(swapchain_images.size()),
            &image_count,
            full_image_headers)) ||
        image_count != swapchain_images.size() ||
        XR_FAILED(enumerate_images(
            swapchain,
            static_cast<std::uint32_t>(swapchain_images.size()),
            &image_count,
            full_image_headers)) ||
        XR_FAILED(acquire_image(swapchain, &acquire_info, &acquired_index)) ||
        acquired_index != (g_bridge_lazy ? 0U : 2U) ||
        XR_FAILED(wait_image(swapchain, &image_wait_info)) ||
        XR_FAILED(release_image(swapchain, &release_info))) {
        return EXIT_FAILURE;
    }

    // DCS VR Control (0008): a lazy swapchain's acquire, wait and release
    // never reach the runtime; the layer keeps the order itself. The
    // runtime's own cases below (a failing release, concurrent acquires)
    // are the pass-through's and run on every other mode.
    if (g_bridge_lazy) {
        std::array<std::uint32_t, 3> held{};
        const bool lazy_order_valid =
            release_image(swapchain, &release_info) == XR_ERROR_CALL_ORDER_INVALID &&
            wait_image(swapchain, &image_wait_info) == XR_ERROR_CALL_ORDER_INVALID &&
            XR_SUCCEEDED(acquire_image(swapchain, &acquire_info, &held[0])) &&
            XR_SUCCEEDED(acquire_image(swapchain, &acquire_info, &held[1])) &&
            XR_SUCCEEDED(acquire_image(swapchain, &acquire_info, &held[2])) &&
            acquire_image(swapchain, &acquire_info, &acquired_index) ==
                XR_ERROR_CALL_ORDER_INVALID &&
            held[0] == 1 && held[1] == 2 && held[2] == 0 &&
            release_image(swapchain, &release_info) == XR_ERROR_CALL_ORDER_INVALID &&
            XR_SUCCEEDED(wait_image(swapchain, &image_wait_info)) &&
            XR_SUCCEEDED(release_image(swapchain, &release_info)) &&
            XR_SUCCEEDED(wait_image(swapchain, &image_wait_info)) &&
            XR_SUCCEEDED(release_image(swapchain, &release_info)) &&
            XR_SUCCEEDED(wait_image(swapchain, &image_wait_info)) &&
            XR_SUCCEEDED(release_image(swapchain, &release_info)) &&
            wait_for_queue_idle() &&
            // Nothing the application did reached the runtime's swapchain:
            // made once to learn its shape, and gone.
            g_application_release_calls.load(std::memory_order_relaxed) == 0 &&
            g_bridge_application_creates.load(std::memory_order_relaxed) == 1 &&
            g_bridge_application_destroys.load(std::memory_order_relaxed) == 1;
        if (!lazy_order_valid) {
            std::cerr << "d3d11-bridge: the lazy swapchain's acquire order is wrong: "
                      << held[0] << ',' << held[1] << ',' << held[2] << " releases="
                      << g_application_release_calls.load() << " creates="
                      << g_bridge_application_creates.load() << " destroys="
                      << g_bridge_application_destroys.load() << '\n';
            return EXIT_FAILURE;
        }
    }

    if (!g_bridge_lazy) {
    g_fail_next_release.store(true, std::memory_order_release);
    if (XR_FAILED(acquire_image(swapchain, &acquire_info, &acquired_index)) || acquired_index != 2 ||
        XR_FAILED(wait_image(swapchain, &image_wait_info)) ||
        release_image(swapchain, &release_info) != XR_ERROR_RUNTIME_FAILURE ||
        !wait_for_queue_idle() ||
        XR_FAILED(release_image(swapchain, &release_info))) {
        return EXIT_FAILURE;
    }

    g_concurrent_acquire_count.store(0, std::memory_order_release);
    g_first_concurrent_acquire_entered.store(false, std::memory_order_release);
    g_concurrent_acquire_mode.store(true, std::memory_order_release);
    XrResult first_acquire_result = XR_ERROR_RUNTIME_FAILURE;
    XrResult second_acquire_result = XR_ERROR_RUNTIME_FAILURE;
    std::uint32_t first_concurrent_index = 0;
    std::uint32_t second_concurrent_index = 0;
    std::thread first_acquire([&] {
        first_acquire_result = acquire_image(
            swapchain,
            &acquire_info,
            &first_concurrent_index);
    });

    const auto acquire_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!g_first_concurrent_acquire_entered.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < acquire_deadline) {
        std::this_thread::yield();
    }
    if (!g_first_concurrent_acquire_entered.load(std::memory_order_acquire)) {
        first_acquire.join();
        return EXIT_FAILURE;
    }

    std::thread second_acquire([&] {
        second_acquire_result = acquire_image(
            swapchain,
            &acquire_info,
            &second_concurrent_index);
    });
    first_acquire.join();
    second_acquire.join();
    g_concurrent_acquire_mode.store(false, std::memory_order_release);

    if (XR_FAILED(first_acquire_result) || XR_FAILED(second_acquire_result) ||
        first_concurrent_index != 0 || second_concurrent_index != 1 ||
        XR_FAILED(wait_image(swapchain, &image_wait_info)) ||
        XR_FAILED(release_image(swapchain, &release_info)) ||
        !wait_for_queue_idle() ||
        XR_FAILED(wait_image(swapchain, &image_wait_info)) ||
        XR_FAILED(release_image(swapchain, &release_info)) ||
        !wait_for_queue_idle()) {
        return EXIT_FAILURE;
    }
    } // !g_bridge_lazy

    XrFrameWaitInfo frame_wait_info{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameBeginInfo frame_begin_info{XR_TYPE_FRAME_BEGIN_INFO};
    XrFrameState frame_a{XR_TYPE_FRAME_STATE};
    XrFrameState frame_b{XR_TYPE_FRAME_STATE};
    XrFrameState frame_c{XR_TYPE_FRAME_STATE};
    XrFrameState frame_d{XR_TYPE_FRAME_STATE};
    XrFrameState frame_e{XR_TYPE_FRAME_STATE};
    XrFrameState frame_f{XR_TYPE_FRAME_STATE};
    XrFrameState frame_g{XR_TYPE_FRAME_STATE};
    XrFrameState frame_h{XR_TYPE_FRAME_STATE};
    XrFrameState frame_i{XR_TYPE_FRAME_STATE};
    XrFrameState frame_j{XR_TYPE_FRAME_STATE};
    XrFrameState handoff_frame_a{XR_TYPE_FRAME_STATE};
    XrFrameState handoff_frame_b{XR_TYPE_FRAME_STATE};
    if (!g_steamvr_presenter_mode && !g_flight_simulator_mode) {
        g_throw_from_begin_frame = true;
        const XrResult contained_exception_result =
            begin_frame(session, &frame_begin_info);
        g_throw_from_begin_frame = false;
        if (contained_exception_result != XR_ERROR_RUNTIME_FAILURE) {
            return EXIT_FAILURE;
        }
    }

    std::array<XrCompositionLayerProjectionView, 2> projection_views{};
    for (std::uint32_t index = 0; index < projection_views.size(); ++index) {
        auto& projection_view = projection_views[index];
        projection_view.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
        projection_view.pose.orientation.w = 1.0F;
        projection_view.subImage.swapchain = swapchain;
        projection_view.subImage.imageRect.offset =
            g_double_wide_mode
                ? XrOffset2Di{static_cast<std::int32_t>(index * 4U), 0}
                : XrOffset2Di{0, 0};
        projection_view.subImage.imageRect.extent = {4, 4};
        projection_view.subImage.imageArrayIndex =
            g_double_wide_mode ? 0 : index;
    }
    std::array<XrCompositionLayerDepthInfoKHR, 2> depth_infos{};
    if (depth_swapchain != XR_NULL_HANDLE) {
        for (std::uint32_t index = 0; index < depth_infos.size(); ++index) {
            auto& depth = depth_infos[index];
            depth.type = XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR;
            depth.subImage = projection_views[index].subImage;
            depth.subImage.swapchain = depth_swapchain;
            depth.minDepth = 0.0F;
            depth.maxDepth = 1.0F;
            depth.nearZ = 0.1F;
            depth.farZ = 100.0F;
            projection_views[index].next = &depth;
        }
    }
    XrSpace application_space = g_space;
    XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    projection.space = application_space;
    projection.viewCount = static_cast<std::uint32_t>(projection_views.size());
    projection.views = projection_views.data();
    XrCompositionLayerQuad flight_quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    flight_quad.space = application_space;
    flight_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    flight_quad.subImage.swapchain = swapchain;
    flight_quad.subImage.imageRect.extent = {4, 4};
    flight_quad.pose.orientation.w = 1.0F;
    flight_quad.size = {1.0F, 1.0F};
    const XrCompositionLayerBaseHeader* layers[] = {
        reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection),
        reinterpret_cast<const XrCompositionLayerBaseHeader*>(&flight_quad),
        nullptr, // XRFG_TEST_HOLD_PANEL_PASSTHROUGH
    };
    XrCompositionLayerPassthroughFB passthrough{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
    // DCS Control (0291): see g_hold_panel.
    XrSwapchain hold_panel_swapchain = XR_NULL_HANDLE;
    XrCompositionLayerCylinderKHR hold_panel_cylinder{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
    XrCompositionLayerCubeKHR hold_panel_cube{XR_TYPE_COMPOSITION_LAYER_CUBE_KHR};
    std::array<XrSwapchainImageD3D11KHR, 3> hold_panel_d3d11_images{};
    for (auto& image : hold_panel_d3d11_images) {
        image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
    }
    if (g_hold_panel != XR_TYPE_UNKNOWN) {
        XrSwapchainCreateInfo panel_info = swapchain_info;
        panel_info.width = 6;
        panel_info.height = 6;
        if (g_hold_panel_bridge) {
            panel_info.arraySize = 1;
            panel_info.mipCount = 1;
        }
        std::array<XrSwapchainImageD3D12KHR, 3> panel_images{};
        for (auto& image : panel_images) {
            image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR;
        }
        std::uint32_t panel_count = 0;
        if (XR_FAILED(create_swapchain(session, &panel_info, &hold_panel_swapchain)) ||
            XR_FAILED(enumerate_images(hold_panel_swapchain, 3, &panel_count,
                g_hold_panel_bridge
                    ? reinterpret_cast<XrSwapchainImageBaseHeader*>(hold_panel_d3d11_images.data())
                    : reinterpret_cast<XrSwapchainImageBaseHeader*>(panel_images.data()))) ||
            FAILED(g_device->CreateFence(
                0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(g_hold_panel_done.GetAddressOf())))) {
            std::cerr << "hold panel: its swapchain could not be made\n";
            return EXIT_FAILURE;
        }
        flight_quad.subImage.swapchain = hold_panel_swapchain;
        hold_panel_cylinder.space = application_space;
        hold_panel_cylinder.subImage = flight_quad.subImage;
        hold_panel_cylinder.pose = flight_quad.pose;
        hold_panel_cylinder.radius = 1.0F;
        hold_panel_cylinder.centralAngle = 1.0F;
        hold_panel_cylinder.aspectRatio = 1.0F;
        hold_panel_cube.space = application_space;
        hold_panel_cube.swapchain = hold_panel_swapchain;
        hold_panel_cube.orientation.w = 1.0F;
        layers[1] = g_hold_panel == XR_TYPE_COMPOSITION_LAYER_QUAD
            ? reinterpret_cast<const XrCompositionLayerBaseHeader*>(&flight_quad)
            : g_hold_panel == XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR
                ? reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hold_panel_cylinder)
                : reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hold_panel_cube);
        if (g_hold_panel_passthrough) {
            layers[2] = std::exchange(
                layers[1], reinterpret_cast<const XrCompositionLayerBaseHeader*>(&passthrough));
        }
    }
    // Two layers: the focus layer over the periphery layer.
    std::array<XrCompositionLayerProjectionView, 2> two_layer_views{};
    for (std::uint32_t index = 0; index < two_layer_views.size(); ++index) {
        two_layer_views[index].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
        two_layer_views[index].pose.orientation.w = 1.0F;
        two_layer_views[index].subImage.swapchain = two_layer_focus;
        two_layer_views[index].subImage.imageRect.extent = {8, 8};
        two_layer_views[index].subImage.imageArrayIndex = index;
    }
    XrCompositionLayerProjection two_layer_projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    two_layer_projection.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT |
        XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
    if (g_two_layer_opaque_focus) { // 0094: opaque, cut to the centre
        two_layer_projection.layerFlags = 0;
        for (XrCompositionLayerProjectionView& view : two_layer_views) {
            view.subImage.imageRect.offset = {2, 2};
            view.subImage.imageRect.extent = {4, 4};
        }
    }
    two_layer_projection.space = application_space;
    two_layer_projection.viewCount = static_cast<std::uint32_t>(two_layer_views.size());
    two_layer_projection.views = two_layer_views.data();
    const XrCompositionLayerBaseHeader* two_layers[] = {
        reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection),
        reinterpret_cast<const XrCompositionLayerBaseHeader*>(&two_layer_projection),
    };

    // DCS Control (0274): XRFG_TEST_HELMET_VIEWS: an engine that reports
    // helmet symbols in the right eye's views before every frame.
    // DCS Control (0291): on the bridge: the panel painted and released, and
    // whether the next frames show it and renew it (0 every third, 1 each, -1
    // none).
    bool hold_panel_show = true;
    int hold_panel_renew = 0;
    const auto release_hold_panel = [&] {
        static std::uint32_t painted = 0;
        const auto red = static_cast<std::uint8_t>(1U + painted++ % 250U);
        std::uint32_t index = 0;
        if (XR_FAILED(acquire_image(hold_panel_swapchain, &acquire_info, &index)) || index >= 3 ||
            XR_FAILED(wait_image(hold_panel_swapchain, &image_wait_info)) ||
            !paint_d3d11_image(hold_panel_d3d11_images[index].texture, red)) {
            return false;
        }
        {
            std::scoped_lock lock(g_hold_panel_mutex);
            g_hold_panel_red = red;
        }
        return XR_SUCCEEDED(release_image(hold_panel_swapchain, &release_info));
    };
    // A fence the application's D3D11 queue waits for: its work until then.
    ComPtr<ID3D12Fence> hold_panel_gate;
    ComPtr<ID3D11Fence> hold_panel_gate_d3d11;
    ComPtr<ID3D11DeviceContext4> hold_panel_context;
    std::uint64_t hold_panel_gate_value = 0;
    if (g_hold_panel_bridge) {
        ComPtr<ID3D11Device5> device5;
        HANDLE shared = nullptr;
        const bool made = SUCCEEDED(g_device->CreateFence(0, D3D12_FENCE_FLAG_SHARED,
                IID_PPV_ARGS(hold_panel_gate.GetAddressOf()))) &&
            SUCCEEDED(g_device->CreateSharedHandle(hold_panel_gate.Get(), nullptr, GENERIC_ALL, nullptr, &shared)) &&
            SUCCEEDED(g_d3d11_device.As(&device5)) && SUCCEEDED(g_d3d11_context.As(&hold_panel_context)) &&
            SUCCEEDED(device5->OpenSharedFence(shared, IID_PPV_ARGS(hold_panel_gate_d3d11.GetAddressOf())));
        if (shared != nullptr) {
            CloseHandle(shared);
        }
        if (!made) {
            std::cerr << "hold panel: no fence for the D3D11 queue\n";
            return EXIT_FAILURE;
        }
    }
    const auto helmet_control = std::getenv("XRFG_TEST_HELMET_VIEWS") != nullptr
        ? reinterpret_cast<unsigned (*)(unsigned) noexcept>(GetProcAddress(module, "OFXR_HelmetControlV2"))
        : nullptr;
    auto submit_frame = [&](XrTime display_time) {
        if (helmet_control != nullptr) {
            helmet_control(0x4842000AU);
        }
        const auto submit_started = std::chrono::steady_clock::now();
        XrViewLocateInfo locate_info{XR_TYPE_VIEW_LOCATE_INFO};
        locate_info.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locate_info.displayTime = display_time;
        locate_info.space = application_space;
        XrViewState view_state{XR_TYPE_VIEW_STATE};
        std::array<XrView, 2> views{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
        std::uint32_t view_count = 0;
        if (XR_FAILED(locate_views(
                session,
                &locate_info,
                &view_state,
                static_cast<std::uint32_t>(views.size()),
                &view_count,
                views.data())) ||
            view_count != views.size()) {
            return false;
        }
        for (std::size_t index = 0; index < projection_views.size(); ++index) {
            const XrView submitted = fake_submitted_view_for_time(
                display_time,
                static_cast<std::uint32_t>(index));
            projection_views[index].pose = submitted.pose;
            projection_views[index].fov = submitted.fov;
        }
        if (g_display_latency_mode) {
            std::scoped_lock lock(g_told_mutex);
            g_told_by_pose.emplace_back(
                projection_views[0].pose.position.x, display_time);
        }

        XrFrameEndInfo frame_end_info{XR_TYPE_FRAME_END_INFO};
        frame_end_info.displayTime = display_time;
        frame_end_info.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        static std::uint32_t c23_panel_frames = 0; // 0241
        const bool c23_panel = g_c23_panel_mode &&
            (!g_c23_panel_single_mode || ++c23_panel_frames % 100 == 0);
        frame_end_info.layerCount = g_submit_no_layers
            ? 0
            : (g_flight_simulator_mode || g_triple_deep_quad_mode ||
                       hold_panel_swapchain != XR_NULL_HANDLE || // 0291
                       c23_panel ? 2 : 1); // 0241
        frame_end_info.layers = layers;
        if (g_hold_panel_bridge && hold_panel_swapchain != XR_NULL_HANDLE) { // 0291
            static std::uint32_t bridge_frames = 0;
            frame_end_info.layerCount = !hold_panel_show ? 1 : g_hold_panel_passthrough ? 3 : 2;
            if ((hold_panel_renew > 0 || (hold_panel_renew == 0 && bridge_frames++ % 3 == 0)) &&
                !release_hold_panel()) {
                std::cerr << "hold panel: its D3D11 image could not be handed over\n";
                return false;
            }
        } else if (hold_panel_swapchain != XR_NULL_HANDLE) { // 0291
            static std::uint32_t panel_frames = 0;
            std::uint32_t panel_index = 0;
            if (((g_late_gpu_ms > 0 && g_hold_panel_gpu) || panel_frames++ % 3 == 0) &&
                (FAILED(g_queue->Signal(g_hold_panel_done.Get(), g_hold_panel_released.load() + 1)) ||
                 XR_FAILED(acquire_image(hold_panel_swapchain, &acquire_info, &panel_index)) ||
                 XR_FAILED(wait_image(hold_panel_swapchain, &image_wait_info)) ||
                 XR_FAILED(release_image(hold_panel_swapchain, &release_info)))) {
                std::cerr << "hold panel: its image could not be handed over\n";
                return false;
            }
        }
        // Two layers: the frame's focus image (its field of view from this
        // frame's views; in "two:dcs" its alpha written), then both layers.
        // Bugfix round: once, while the runtime is making private
        // swapchains, the first layer alone (see g_two_layer_single).
        const bool two_layer_single_now = (g_arm_refused_mode && !g_arm_refused_both) ||
            (g_two_layer_mode && g_two_layer_single &&
            !g_submit_no_layers && g_two_layer_single_submitted.load(std::memory_order_acquire) == 0 &&
            g_two_layer_creating.load(std::memory_order_acquire) > 0);
        if (two_layer_single_now) {
            g_two_layer_single_submitted.fetch_add(1, std::memory_order_acq_rel);
        }
        if (g_two_layer_mode && !g_submit_no_layers && !two_layer_single_now) {
            two_layer_projection.space = projection.space;
            for (std::size_t index = 0; index < two_layer_views.size(); ++index) {
                two_layer_views[index].pose = projection_views[index].pose;
                two_layer_views[index].fov =
                    two_layer_focus_fov(projection_views[index].pose, projection_views[index].fov);
            }
            // 0089: the first frame's focus views as nobody filled them.
            if (g_two_layer_unfilled_focus &&
                g_two_layer_unfilled_submitted.fetch_add(1, std::memory_order_acq_rel) == 0) {
                for (XrCompositionLayerProjectionView& view : two_layer_views) {
                    view.fov = XrFovf{-kTwoLayerUnfilledAngle, kTwoLayerUnfilledAngle,
                        kTwoLayerUnfilledAngle, -kTwoLayerUnfilledAngle};
                }
            }
            two_layer_press_mode(); // 0258
            two_layer_press_refuse(); // 0258
            std::uint32_t focus_index = 0;
            const auto focus_started = std::chrono::steady_clock::now();
            if (XR_FAILED(acquire_image(two_layer_focus, &acquire_info, &focus_index)) ||
                XR_FAILED(wait_image(two_layer_focus, &image_wait_info)) ||
                (g_two_layer_alpha && focus_index < g_application_swapchain_right_images.size() &&
                    !d3d12_fill_image(g_application_swapchain_right_images[focus_index].Get(),
                        two_layer_focus_alpha(projection_views[0].pose))) ||
                (g_two_layer_tint && focus_index < g_application_swapchain_right_images.size() && // 0258
                    !d3d12_fill_image(g_application_swapchain_right_images[focus_index].Get(), 255,
                        two_layer_focus_alpha(projection_views[0].pose))) ||
                XR_FAILED(release_image(two_layer_focus, &release_info))) {
                std::cerr << "two layers: the focus image could not be handed over\n";
                return false;
            }
            g_two_layer_focus_us.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - focus_started).count(), std::memory_order_relaxed);
            frame_end_info.layerCount = 2;
            frame_end_info.layers = two_layers;
        }
        // SteamVR throttles the *inline* second cycle, not the application's
        // own wait. Mark the window so the fake runtime can tell them apart by
        // what is happening rather than by counting calls: the layer runs its
        // internal wait from this thread while the application is inside
        // xrEndFrame, and a parity rule breaks the moment the schedule shifts
        // by a frame.
        g_application_in_end_frame.store(true, std::memory_order_release);
        const auto end_started = std::chrono::steady_clock::now(); // 0050
        g_two_layer_pre_end_us.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(
            end_started - submit_started).count(), std::memory_order_relaxed);
        g_last_end_entered_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            end_started.time_since_epoch()).count(); // DCS Control (0059)
        const bool ended = XR_SUCCEEDED(end_frame(session, &frame_end_info));
        g_last_end_returned_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count(); // DCS Control (0060)
        if (g_free_cadence_mode) { // DCS Control (0219)
            g_free_layer_ns.fetch_add(g_last_end_returned_ns.load(std::memory_order_relaxed) -
                g_last_end_entered_ns.load(std::memory_order_relaxed), std::memory_order_relaxed);
        }
        g_application_in_end_frame.store(false, std::memory_order_release);
        // DCS Control (0050): dcs-async-arm's bound.
        {
            const double end_ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - end_started).count();
            // The arming and the frames that pass through while it runs:
            // after them the once-per-pair hold, a deliberate wait of up to
            // two periods, is inside xrEndFrame as well.
            if (end_ms > g_longest_end_frame_ms &&
                g_end_frames_timed < kArmingFrames) {
                g_longest_end_frame_ms = end_ms;
                g_longest_end_frame_at = g_end_frames_timed;
            }
            ++g_end_frames_timed;
            // DCS Control (0059): dcs-cadence-exit's and -jitter's bound.
            if (g_cadence_time_ends.load(std::memory_order_relaxed)) {
                g_cadence_longest_end_ms = std::max(g_cadence_longest_end_ms, end_ms);
            }
        }
        return ended;
    };

    auto capture_fresh_application_image = [&] {
        const auto idle_started = std::chrono::steady_clock::now();
        // Two layers at 1X: the application does not wait for its queue
        // before a capture (g_two_layer_light).
        // DCS Control (0134): nor dcs-cadence-exit's light application at
        // 1X (g_cadence_one_light), which 0073 already spared the wait after
        // each frame, as DCS does not wait for its queue either: on WARP this
        // one waits for the layer's own work on the queue as well, and beside
        // CPU-bound work (2026-11-29) it held the frames at 1X to 70 a second
        // - slots missed, 1X left before the scenario's own exit in 5 runs of
        // 10. Without it: 94 a second, none missed.
        const bool idle = g_two_layer_light || g_scenes_triple_light || // 0136
            (g_cadence_exit_mode && g_cadence_one_light) || wait_for_queue_idle();
        g_two_layer_idle_us.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - idle_started).count(), std::memory_order_relaxed);
        const auto own_started = std::chrono::steady_clock::now();
        const bool handed = idle &&
               XR_SUCCEEDED(acquire_image(swapchain, &acquire_info, &acquired_index)) &&
               XR_SUCCEEDED(wait_image(swapchain, &image_wait_info)) &&
               XR_SUCCEEDED(release_image(swapchain, &release_info));
        g_two_layer_periphery_us.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - own_started).count(), std::memory_order_relaxed);
        return handed;
    };

    if (g_uevr_pipelined_display_time_mode) {
        XrFrameState uevr_frame_a{XR_TYPE_FRAME_STATE};
        XrFrameState uevr_frame_b{XR_TYPE_FRAME_STATE};
        XrFrameState uevr_frame_c{XR_TYPE_FRAME_STATE};
        const bool frame_sequence_succeeded =
            XR_SUCCEEDED(wait_frame(session, &frame_wait_info, &uevr_frame_a)) &&
            uevr_frame_a.predictedDisplayTime == 100 &&
            XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) &&
            capture_fresh_application_image() &&
            submit_frame(uevr_frame_a.predictedDisplayTime - 10) &&
            XR_SUCCEEDED(wait_frame(session, &frame_wait_info, &uevr_frame_b)) &&
            uevr_frame_b.predictedDisplayTime == 200 &&
            XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) &&
            capture_fresh_application_image() &&
            submit_frame(uevr_frame_b.predictedDisplayTime - 10) &&
            wait_for_queue_idle() &&
            // The first frame arms generation and passes through, so the pair
            // is the third application frame rather than the second.
            XR_SUCCEEDED(wait_frame(session, &frame_wait_info, &uevr_frame_c)) &&
            XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) &&
            capture_fresh_application_image() &&
            submit_frame(uevr_frame_c.predictedDisplayTime - 10) &&
            wait_for_queue_idle();

        const bool teardown_succeeded =
            XR_SUCCEEDED(end_session(session)) &&
            XR_SUCCEEDED(destroy_swapchain(swapchain)) &&
            XR_SUCCEEDED(destroy_session(session)) &&
            XR_SUCCEEDED(destroy_instance(instance));
        FreeLibrary(module);

        std::vector<EndFrameRecord> end_records;
        {
            std::scoped_lock lock(g_end_records_mutex);
            end_records = g_end_records;
        }
        const bool valid =
            frame_sequence_succeeded && teardown_succeeded &&
            end_records.size() == 4 &&
            // The first frame arms and passes through, the second primes, and
            // the third is the pair. The internal cycle still takes the
            // runtime's own next predicted time rather than the application's.
            end_records[0].display_time == 90 &&
            end_records[0].target == SubmittedTarget::original &&
            end_records[1].display_time == 190 &&
            end_records[1].target == SubmittedTarget::current &&
            end_records[2].display_time == 290 &&
            end_records[2].target == SubmittedTarget::synthetic &&
            end_records[3].display_time == 400 &&
            end_records[3].target == SubmittedTarget::current &&
            g_wait_frame_calls.load(std::memory_order_relaxed) == 4 &&
            // Includes the harness's earlier exception-containment probe.
            g_begin_frame_calls.load(std::memory_order_relaxed) == 5 &&
            g_end_frame_calls.load(std::memory_order_relaxed) == 4 &&
            g_waited_display_times.empty() && !g_begun_display_time;
        if (!valid) {
            return EXIT_FAILURE;
        }
        std::cout <<
            "OpenXR UEVR pipelined display-time call-chain test passed\n";
        return EXIT_SUCCESS;
    }

    if (g_flight_simulator_mode) {
        std::array<XrFrameState, 5> application_frames{{
            {XR_TYPE_FRAME_STATE},
            {XR_TYPE_FRAME_STATE},
            {XR_TYPE_FRAME_STATE},
            {XR_TYPE_FRAME_STATE},
            {XR_TYPE_FRAME_STATE},
        }};
        auto wait_next_while_beginning_current =
            [&](XrFrameState& next_frame) {
                std::atomic<bool> wait_started{false};
                XrResult wait_result = XR_ERROR_RUNTIME_FAILURE;
                std::thread wait_thread([&] {
                    wait_started.store(true, std::memory_order_release);
                    wait_result = wait_frame(
                        session,
                        &frame_wait_info,
                        &next_frame);
                });
                while (!wait_started.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                const XrResult begin_result =
                    begin_frame(session, &frame_begin_info);
                wait_thread.join();
                return XR_SUCCEEDED(begin_result) && XR_SUCCEEDED(wait_result);
            };
        auto submit_flight_frame = [&](const XrFrameState& frame) {
            return capture_fresh_application_image() &&
                submit_frame(
                    frame.predictedDisplayTime + kFakeDisplayPeriod) &&
                wait_for_queue_idle();
        };

        bool sequence_succeeded =
            XR_SUCCEEDED(wait_frame(
                session,
                &frame_wait_info,
                &application_frames[0])) &&
            application_frames[0].predictedDisplayPeriod ==
                kFakeDisplayPeriod &&
            wait_next_while_beginning_current(application_frames[1]) &&
            application_frames[1].predictedDisplayPeriod ==
                kFakeDisplayPeriod &&
            submit_flight_frame(application_frames[0]) &&
            wait_next_while_beginning_current(application_frames[2]) &&
            application_frames[2].predictedDisplayPeriod ==
                kFakeDisplayPeriod * g_frames_per_application_frame;
        const std::uint32_t downstream_waits_before_transition =
            g_wait_frame_calls.load(std::memory_order_acquire);
        sequence_succeeded = sequence_succeeded &&
            downstream_waits_before_transition == 2;
        g_delay_composition_validation.store(true, std::memory_order_release);
        sequence_succeeded = sequence_succeeded &&
            submit_flight_frame(application_frames[1]);
        application_space = fake_handle<XrSpace>(0x405);
        projection.space = application_space;
        flight_quad.space = application_space;
        g_valid_composition_space.store(
            application_space,
            std::memory_order_release);
        sequence_succeeded = sequence_succeeded &&
            wait_next_while_beginning_current(application_frames[3]) &&
            application_frames[3].predictedDisplayPeriod ==
                kFakeDisplayPeriod * g_frames_per_application_frame &&
            submit_flight_frame(application_frames[2]) &&
            // One more application frame than the pairing needs on its own:
            // the frame that arms generation passes through, so reaching the
            // same generation depth takes one frame longer.
            wait_next_while_beginning_current(application_frames[4]) &&
            submit_flight_frame(application_frames[3]) &&
            XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) &&
            submit_flight_frame(application_frames[4]);

        const bool destroyed_before_end_session = g_destroy_pending_swapchain &&
            XR_SUCCEEDED(destroy_swapchain(swapchain));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const bool teardown_succeeded =
            XR_SUCCEEDED(end_session(session)) &&
            (destroyed_before_end_session || XR_SUCCEEDED(destroy_swapchain(swapchain))) &&
            XR_SUCCEEDED(destroy_session(session)) &&
            XR_SUCCEEDED(destroy_instance(instance));
        FreeLibrary(module);

        std::vector<EndFrameRecord> end_records;
        {
            std::scoped_lock lock(g_end_records_mutex);
            end_records = g_end_records;
        }
        constexpr std::array expected_generated_order{
            SubmittedTarget::current,
            SubmittedTarget::synthetic,
            SubmittedTarget::current,
            SubmittedTarget::synthetic,
            SubmittedTarget::current,
        };
        std::size_t matched_targets = 0;
        std::size_t empty_frames = 0;
        bool composition_preserved = true;
        for (const EndFrameRecord& record : end_records) {
            if (matched_targets < expected_generated_order.size() &&
                record.target == expected_generated_order[matched_targets]) {
                ++matched_targets;
            }
            if (record.layer_count == 0) {
                ++empty_frames;
            } else {
                composition_preserved = composition_preserved &&
                    record.layer_count == 2 &&
                    record.quad_layer_count == 1 &&
                    record.quad_layer_index == 1;
            }
        }
        // One empty frame is allowed mid-sequence, on top of the optional one
        // at teardown. The deeper pipeline holds the first synthetic for a
        // display period while it establishes its depth, and in pipelined mode
        // a held slot goes out empty rather than repeating a frame whose
        // application handles may already be gone - the runtime keeps showing
        // the last image. It happens once: a queue that is a slot deeper stays
        // a slot deeper. More than one means the queue ran dry, which is the
        // defect this check exists for.
        const std::size_t trailing_empty =
            (!end_records.empty() && end_records.back().layer_count == 0)
                ? 1U
                : 0U;
        const bool only_optional_teardown_empty =
            empty_frames <= 1U + trailing_empty;
        const std::uint32_t downstream_waits =
            g_wait_frame_calls.load(std::memory_order_relaxed);
        const bool valid = sequence_succeeded && teardown_succeeded &&
            g_submission_after_destroy.load() == 0 &&
            matched_targets == expected_generated_order.size() &&
            composition_preserved && only_optional_teardown_empty &&
            downstream_waits > downstream_waits_before_transition &&
            downstream_waits ==
                g_begin_frame_calls.load(std::memory_order_relaxed) &&
            downstream_waits ==
                g_end_frame_calls.load(std::memory_order_relaxed) &&
            g_waited_display_times.empty() && !g_begun_display_time;
        if (!valid) {
            std::cerr << "pipelined presenter validation failed: sequence="
                      << sequence_succeeded << " teardown="
                      << teardown_succeeded << " matched=" << matched_targets
                      << " after-destroy=" << g_submission_after_destroy.load()
                      << " waits-before=" << downstream_waits_before_transition
                      << " empty=" << empty_frames << " composition="
                      << composition_preserved
                      << " waits=" << downstream_waits << " begins="
                      << g_begin_frame_calls.load() << " ends="
                      << g_end_frame_calls.load() << '\n';
            return EXIT_FAILURE;
        }
        std::cout << "OpenXR pipelined continuous-presenter test passed\n";
        return EXIT_SUCCESS;
    }

    if (g_single_threaded_mode || g_vulkan_mode || g_swapchain_budget_mode ||
        (g_d3d11_bridge_mode && !g_hold_panel_bridge)) { // 0291
        // Every frame from this one thread, as an application with a
        // single-threaded device must and a Vulkan application always does:
        // the runtime submits on the queue the application handed it. In the
        // single-threaded mode the inline second cycle is throttled, which
        // promotes a presenter on any other session; either way the layer has
        // to keep generating inline and make every runtime frame call from
        // this thread. In vulkan mode the generation behind those counts ran
        // through the Vulkan interop on a real device.
        bool frame_sequence_succeeded = true;
        // d3d11-bridge-fallback (0006): a colour swapchain enumerated and
        // never named; see g_application_unused_swapchain.
        XrSwapchain unused_swapchain = XR_NULL_HANDLE;
        if (g_bridge_fallback_mode) {
            XrSwapchainCreateInfo unused_info = swapchain_info;
            unused_info.width = 6;
            std::array<XrSwapchainImageD3D11KHR, 3> unused_images{};
            for (auto& image : unused_images) {
                image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
            }
            std::uint32_t unused_count = 0;
            frame_sequence_succeeded =
                XR_SUCCEEDED(create_swapchain(session, &unused_info, &unused_swapchain)) &&
                (unused_swapchain == g_application_unused_swapchain || g_bridge_lazy) &&
                XR_SUCCEEDED(enumerate_images(
                    unused_swapchain,
                    static_cast<std::uint32_t>(unused_images.size()),
                    &unused_count,
                    reinterpret_cast<XrSwapchainImageBaseHeader*>(unused_images.data()))) &&
                unused_count == 3;
            if (!frame_sequence_succeeded) {
                std::cerr << "d3d11-bridge-fallback: the unused swapchain was refused\n";
            }
        }
        // In vulkan mode every frame is painted a colour of its own before
        // it is released, and once a pair has gone out its current copy has
        // to be found in a private image: the pixels crossed into D3D12 and
        // back, through every wait between the two APIs.
        int pixel_failures = 0;
        XrFrameState application_frame{XR_TYPE_FRAME_STATE};
        // d3d11-bridge-acquire-ahead: one image is acquired before the
        // frames start and stays acquired across a session restart, then
        // every frame waits on the image acquired the frame before, renders
        // it, acquires the next and releases the rendered one. The layer's
        // mirror of the runtime's queue has to survive all of that, because
        // on the bridge it decides which texture reaches the runtime.
        std::uint32_t ahead_index = 0;
        std::uint32_t depth_index = 0;
        if (g_acquire_ahead_mode) {
            g_acquire_ahead_active.store(true, std::memory_order_release);
            if (XR_FAILED(acquire_image(swapchain, &acquire_info, &ahead_index)) ||
                XR_FAILED(end_session(session)) ||
                XR_FAILED(begin_session(session, &session_begin_info))) {
                std::cerr << "acquire-ahead: session restart with an image acquired failed\n";
                return EXIT_FAILURE;
            }
        }
        auto render_application_image = [&](std::uint8_t red) {
            if (g_acquire_ahead_mode) {
                acquired_index = ahead_index;
                return XR_SUCCEEDED(wait_image(swapchain, &image_wait_info)) &&
                       paint_d3d11_image(
                           d3d11_swapchain_images[acquired_index].texture, red) &&
                       XR_SUCCEEDED(acquire_image(swapchain, &acquire_info, &ahead_index)) &&
                       ahead_index != acquired_index;
            }
            return XR_SUCCEEDED(acquire_image(swapchain, &acquire_info, &acquired_index)) &&
                   XR_SUCCEEDED(wait_image(swapchain, &image_wait_info)) &&
                   (!g_vulkan_mode ||
                    paint_vulkan_image(
                        g_vulkan_application_swapchain_images[acquired_index], red)) &&
                   (!g_d3d11_bridge_mode ||
                    paint_d3d11_image(
                        d3d11_swapchain_images[acquired_index].texture, red));
        };
        // DCS VR Control (0006): what the application releases next, for the
        // fake runtime's check at a submission naming its swapchain.
        auto note_bridge_release = [&](std::uint8_t red) {
            if (g_d3d11_bridge_mode) {
                g_bridge_last_index.store(
                    static_cast<int>(acquired_index), std::memory_order_release);
                g_bridge_last_red.store(red, std::memory_order_release);
            }
            return true;
        };
        // d3d11-bridge-unsubmitted: 10 frames as usual, kUnsubmittedGap
        // frames that end with no layers while the swapchain is still
        // rendered and released, then kUnsubmittedAfter frames naming it again.
        constexpr int kUnsubmittedBefore = 10;
        constexpr int kUnsubmittedGap = 35;
        constexpr int kUnsubmittedAfter = 12;
        constexpr int kUnsubmittedSkipFrom = 30; // kUnsubmittedFramesBeforeSkip
        // d3d11-bridge-fallback: frames 0-5 as usual, frame 6 changes its
        // sub-image (generation is quarantined for a second and frames pass
        // through), then after the quarantine generation primes and pairs
        // again.
        constexpr int kFallbackFrame = 6;
        constexpr int kFallbackResume = 9;
        const int frame_count = g_unsubmitted_mode
            ? kUnsubmittedBefore + kUnsubmittedGap + kUnsubmittedAfter
            : g_bridge_fallback_mode ? 16 : g_bridge_busy_mode ? 12 : g_live_swapchains ? 20 : 10;
        // DCS Control (0289): which frames went out as a pair. An overlay's
        // swapchain made before frames 5 and 7 and given back before 6 and 8,
        // the projection's replacement made before 12 and named from 13 on,
        // where the old one goes. Making one costs nothing; giving one back
        // costs the prime after it; a swapchain named for the first time arms
        // with its first frame, primes with the second and pairs from the third.
        // The replacement needs handles of the layer's own (lazy): the fake has
        // one for the application's.
        const std::string live_expected = g_bridge_lazy ? "..PPPP.P.PPPP..PPPPP" : "..PPPP.P.PPPPPPPPPPP";
        std::string live_pairs;
        XrSwapchain live_overlay = XR_NULL_HANDLE;
        XrSwapchain live_replacement = XR_NULL_HANDLE;
        const auto make_live = [&](std::uint32_t width, XrSwapchain& made) {
            XrSwapchainCreateInfo info = swapchain_info;
            info.width = width;
            std::array<XrSwapchainImageD3D11KHR, 3> made_images{};
            for (auto& image : made_images) {
                image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
            }
            std::uint32_t made_count = 0;
            if (XR_FAILED(create_swapchain(session, &info, &made)) ||
                XR_FAILED(enumerate_images(made, 3, &made_count,
                    reinterpret_cast<XrSwapchainImageBaseHeader*>(made_images.data()))) ||
                made_count != 3) {
                return false;
            }
            if (width != 6) {
                d3d11_swapchain_images = made_images;
            }
            return true;
        };
        const auto change_live_swapchains = [&](int index) {
            if (index == 5 || index == 7) {
                return make_live(6, live_overlay);
            }
            if (index == 6 || index == 8) {
                return XR_SUCCEEDED(destroy_swapchain(std::exchange(live_overlay, XR_NULL_HANDLE)));
            }
            if (!g_bridge_lazy) {
                return true;
            }
            const auto old_images = d3d11_swapchain_images;
            static std::array<XrSwapchainImageD3D11KHR, 3> new_images{};
            if (index == 12) {
                const bool made = make_live(swapchain_info.width, live_replacement);
                new_images = std::exchange(d3d11_swapchain_images, old_images);
                return made;
            }
            if (index == 13) {
                const bool gone = XR_SUCCEEDED(destroy_swapchain(swapchain));
                // The private slots went with it; the fake numbers them by call.
                g_create_swapchain_calls.store(0, std::memory_order_relaxed);
                swapchain = std::exchange(live_replacement, XR_NULL_HANDLE);
                d3d11_swapchain_images = new_images;
                for (auto& view : projection_views) {
                    view.subImage.swapchain = swapchain;
                }
                return gone;
            }
            return true;
        };
        std::uint32_t synthetic_at_resume = 0;
        int stale_checks = 0;
        // DCS VR Control (0006): frames generated with the runtime's image
        // left behind (the release copy deferred), and frames that went down
        // as the application's own whose release reached the runtime.
        int deferred_frames = 0;
        int passthrough_frames = 0;
        // DCS VR Control (0008): generated frames whose real frame reached a
        // private current image - copied from the history, which on a lazy
        // swapchain reads the shared texture in place.
        int generated_frames = 0;
        int current_hits = 0;
        for (int index = 0; index < frame_count; ++index) {
            const auto red = static_cast<std::uint8_t>(40 + index * 20);
            const int gap_index = index - kUnsubmittedBefore;
            const bool in_gap = g_unsubmitted_mode && gap_index >= 0 &&
                gap_index < kUnsubmittedGap;
            g_submit_no_layers = in_gap;
            if (g_unsubmitted_mode && gap_index == kUnsubmittedGap) {
                synthetic_at_resume =
                    g_synthetic_acquire_calls.load(std::memory_order_relaxed);
            }
            // DCS Control (0146): d3d11-bridge-busy, frame 8: past the lazy
            // runtime swapchain's reclaim (200 ms in the ini) while
            // generation runs, then its pair refused as busy.
            if (g_bridge_busy_mode && index == 8) {
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
                if (HANDLE busy = CreateEventW(nullptr, TRUE, FALSE,
                        ((g_bridge_prime_busy ? L"XRFG_TEST_PRIME_BUSY_" : L"XRFG_TEST_PAIR_BUSY_") +
                         std::to_wstring(GetCurrentProcessId())).c_str());
                    busy != nullptr) {
                    SetEvent(busy);
                    CloseHandle(busy);
                }
            }
            if (g_bridge_fallback_mode) {
                for (auto& view : projection_views) {
                    view.subImage.imageRect.extent =
                        index == kFallbackFrame ? XrExtent2Di{4, 3}
                                                : XrExtent2Di{4, 4};
                }
                if (index == kFallbackResume) {
                    // Past the structural quarantine.
                    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
                }
                if (index == kFallbackFrame - 1) {
                    // DCS VR Control (0008): past the lazy runtime swapchain's
                    // reclaim (200 ms in this test's ini) while generation
                    // runs, so the fall-back has to make it again.
                    std::this_thread::sleep_for(std::chrono::milliseconds(300));
                }
            }
            std::size_t records_before = 0;
            {
                std::scoped_lock lock(g_end_records_mutex);
                records_before = g_end_records.size();
            }
            const std::uint32_t synthetic_before = // 0289
                g_synthetic_acquire_calls.load(std::memory_order_relaxed);
            frame_sequence_succeeded = frame_sequence_succeeded &&
                (!g_live_swapchains || change_live_swapchains(index)) && // 0289
                XR_SUCCEEDED(wait_frame(
                    session, &frame_wait_info, &application_frame)) &&
                application_frame.predictedDisplayPeriod == kFakeDisplayPeriod &&
                XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) &&
                wait_for_queue_idle() &&
                render_application_image(red) &&
                (depth_swapchain == XR_NULL_HANDLE ||
                 (XR_SUCCEEDED(acquire_image(depth_swapchain, &acquire_info, &depth_index)) &&
                  XR_SUCCEEDED(wait_image(depth_swapchain, &image_wait_info)) &&
                  XR_SUCCEEDED(release_image(depth_swapchain, &release_info)))) &&
                note_bridge_release(red) &&
                XR_SUCCEEDED(release_image(swapchain, &release_info)) &&
                submit_frame(application_frame.predictedDisplayTime) &&
                wait_for_queue_idle();
            live_pairs += g_synthetic_acquire_calls.load(std::memory_order_relaxed) != synthetic_before
                ? 'P' : '.'; // 0289
            // The first frame arms and passes through, the second primes.
            if (g_vulkan_mode && frame_sequence_succeeded && index >= 2 &&
                !vulkan_current_images_contain(red)) {
                ++pixel_failures;
            }
            // d3d11-bridge: what the application painted into the D3D11
            // texture is in the runtime's D3D12 image once its frame has gone
            // down - except, in the unsubmitted mode, once the gap has run
            // long enough for the bridge to stop copying: then the runtime's
            // image must keep older content. The first frame after the gap
            // names the swapchain again and has to find its last release
            // there.
            //
            // DCS VR Control (0006): and except a frame the layer generated:
            // that frame went down on the private swapchains, nothing reads
            // the runtime's image, and the bridge does not copy into it. Any
            // frame that went down as the application's own (or with no
            // layers) has it up to date, whatever the frame before was; the
            // fake runtime checks the same at the submission itself.
            if (g_d3d11_bridge_mode && frame_sequence_succeeded) {
                bool generated = false;
                // DCS VR Control (0008): a submission named the application's
                // swapchain itself.
                bool named_directly = false;
                {
                    std::scoped_lock lock(g_end_records_mutex);
                    for (std::size_t record = records_before;
                         record < g_end_records.size(); ++record) {
                        generated = generated ||
                            g_end_records[record].target == SubmittedTarget::current ||
                            g_end_records[record].target == SubmittedTarget::synthetic;
                        named_directly = named_directly ||
                            g_end_records[record].target == SubmittedTarget::original;
                    }
                }
                std::uint8_t found = 0;
                const bool skipped = in_gap && gap_index >= kUnsubmittedSkipFrom;
                // DCS VR Control (0008): the runtime's image the layer last
                // released (lazy), or the one the application did.
                const int runtime_index =
                    bridge_runtime_index(static_cast<int>(acquired_index));
                // Lazy, and no frame has named it yet: nothing there (0).
                const bool readable = runtime_index < 0 ||
                    d3d12_image_first_red(
                        g_application_swapchain_images[static_cast<std::size_t>(runtime_index)].Get(),
                        &found);
                if (!readable) {
                    ++pixel_failures;
                } else if (skipped) {
                    pixel_failures += found == red ? 1 : 0;
                } else if (generated) {
                    deferred_frames += found != red ? 1 : 0;
                    ++generated_frames;
                    bool hit = false;
                    for (const auto* images :
                         {&g_current_swapchain_images, &g_current_swapchain_b_images}) {
                        for (const auto& image : *images) {
                            std::uint8_t current_red = 0;
                            hit = hit ||
                                (d3d12_image_first_red(image.Get(), &current_red) &&
                                 current_red == red);
                        }
                    }
                    current_hits += hit ? 1 : 0;
                } else if (g_bridge_lazy && !named_directly) {
                    // DCS VR Control (0008): nothing went down naming the
                    // swapchain (a frame with no layers): no runtime image
                    // is wanted, and a lazy swapchain makes none up to date.
                    deferred_frames += found != red ? 1 : 0;
                } else {
                    pixel_failures += found != red ? 1 : 0;
                    ++passthrough_frames;
                }
                stale_checks += skipped ? 1 : 0;
            }
        }
        // DCS Control (0213): XRFG_TEST_IMPLICIT_SWAPCHAIN_DESTROY=1 leaves the
        // named colour swapchain to xrDestroySession (the runtime destroys it
        // with the session), as an application may.
        wchar_t implicit_destroy[4]{};
        const bool keep_swapchain = GetEnvironmentVariableW(
            L"XRFG_TEST_IMPLICIT_SWAPCHAIN_DESTROY", implicit_destroy, 4) != 0 && implicit_destroy[0] == L'1';
        const bool teardown_succeeded =
            XR_SUCCEEDED(end_session(session)) &&
            (keep_swapchain || XR_SUCCEEDED(destroy_swapchain(swapchain))) &&
            (depth_swapchain == XR_NULL_HANDLE ||
             XR_SUCCEEDED(destroy_swapchain(depth_swapchain))) &&
            (unused_swapchain == XR_NULL_HANDLE ||
             XR_SUCCEEDED(destroy_swapchain(unused_swapchain))) &&
            XR_SUCCEEDED(destroy_session(session)) &&
            XR_SUCCEEDED(destroy_instance(instance));
        FreeLibrary(module);
        const std::uint32_t private_depth =
            g_private_depth_submissions.load(std::memory_order_relaxed);
        const std::uint32_t off_thread =
            g_off_thread_frame_calls.load(std::memory_order_relaxed);
        const std::uint32_t synthetic_acquires =
            g_synthetic_acquire_calls.load(std::memory_order_relaxed);
        // d3d11-bridge-unsubmitted: after the gap the first frame has no
        // capture (its release was not captured) and passes through, the
        // next primes, every later one pairs - so at most kUnsubmittedAfter - 2
        // synthetics, and at least one fewer for slack. More would mean a
        // pair built on history from before the gap; none would mean the
        // return was quarantined.
        const std::uint32_t resumed_synthetics = synthetic_acquires - synthetic_at_resume;
        const bool unsubmitted_valid = !g_unsubmitted_mode ||
            (stale_checks == kUnsubmittedGap - kUnsubmittedSkipFrom &&
             resumed_synthetics >= static_cast<std::uint32_t>(kUnsubmittedAfter - 4) &&
             resumed_synthetics <= static_cast<std::uint32_t>(kUnsubmittedAfter - 2));
        // swapchain-budget: exactly one refusal, the deeper attempt's fourth
        // private swapchain, and every swapchain the layer got is given back.
        const std::uint32_t refusals = g_budget_refusals.load(std::memory_order_relaxed);
        const bool budget_valid = !g_swapchain_budget_mode ||
            (refusals == 1 &&
             g_destroy_swapchain_calls.load(std::memory_order_relaxed) ==
                 g_create_swapchain_calls.load(std::memory_order_relaxed) - refusals);
        // The fake runtime never throttles this mode, so vulkan stays
        // inline here; only the single-threaded device forbids a presenter.
        // DCS VR Control (0006): no submission naming the application's
        // swapchain ever found its runtime image behind what was released;
        // generated frames did leave it behind (the copies were skipped);
        // and the fallback run passed frames through after deferring.
        const std::uint32_t named_checks =
            g_bridge_named_checks.load(std::memory_order_relaxed);
        const std::uint32_t named_stale =
            g_bridge_named_stale.load(std::memory_order_relaxed);
        // DCS Control (0213): with XRFG_TEST_LAZY_RESIDENT_FAIL the fall-back's
        // first frame finds its runtime swapchain's make-resident failed and
        // goes down without it; the runtime swapchain is given back and the
        // next frame makes a new one: one pass-through frame fewer, no more
        // (the old code retried and failed every frame).
        wchar_t resident_fail[16]{};
        const int resident_lost = GetEnvironmentVariableW(
            L"XRFG_TEST_LAZY_RESIDENT_FAIL", resident_fail, 16) != 0 ? 1 : 0;
        const int expected_deferred = g_unsubmitted_mode ? 10
            : g_bridge_fallback_mode ? 6
            : 5;
        const bool deferral_valid = !g_d3d11_bridge_mode ||
            (named_stale == 0 && named_checks >= 1 &&
             deferred_frames >= expected_deferred &&
             // DCS VR Control (0008): the real frames came through.
             current_hits + 2 >= generated_frames && current_hits >= 3 &&
             (!g_bridge_fallback_mode ||
              (passthrough_frames + resident_lost >= 4 && static_cast<int>(named_checks) + resident_lost >= 4)));
        if (g_live_swapchains) {
            std::cout << "LIVE_SWAPCHAINS pairs=" << live_pairs << " expected=" << live_expected << '\n';
        }
        const bool valid = frame_sequence_succeeded && teardown_succeeded &&
            (!g_live_swapchains || live_pairs == live_expected) && // 0289
            (off_thread == 0 || g_vulkan_mode) && pixel_failures == 0 &&
            budget_valid && unsubmitted_valid && deferral_valid &&
            (!g_d3d11_bridge_mode ||
             g_bridge_session_bound.load(std::memory_order_acquire)) &&
            // The private depth swapchain's information never reaches the
            // runtime, on any of the layer's submissions.
            private_depth == 0 &&
            // Generation still runs, inline: all but the arming frame and
            // the first frame, which primes, submit a synthetic.
            synthetic_acquires >= 7 &&
            g_waited_display_times.empty() && !g_begun_display_time;
        if (!valid) {
            std::cerr << (g_vulkan_mode ? "Vulkan"
                          : g_acquire_ahead_mode ? "D3D11 bridge, acquire ahead"
                          : g_unsubmitted_mode ? "D3D11 bridge, unsubmitted"
                          : g_bridge_fallback_mode ? "D3D11 bridge, fallback"
                          : g_d3d11_bridge_mode ? "D3D11 bridge"
                                                : "single-threaded D3D11")
                      << " validation failed: sequence="
                      << frame_sequence_succeeded << " teardown="
                      << teardown_succeeded << " off-thread=" << off_thread
                      << " synthetic=" << synthetic_acquires
                      << " stale-pixels=" << pixel_failures
                      << " skipped-checks=" << stale_checks
                      << " resumed-synthetic=" << resumed_synthetics
                      << " deferred=" << deferred_frames
                      << " passthrough=" << passthrough_frames
                      << " generated=" << generated_frames
                      << " current-hits=" << current_hits
                      << " named-checks=" << named_checks
                      << " named-stale=" << named_stale
                      << " private-depth=" << private_depth
                      << " budget-refusals=" << refusals
                      << " creates=" << g_create_swapchain_calls.load()
                      << " destroys=" << g_destroy_swapchain_calls.load() << '\n';
            return EXIT_FAILURE;
        }
        std::cout << (g_vulkan_mode
                          ? "OpenXR Vulkan interop test passed\n"
                          : g_swapchain_budget_mode
                              ? "OpenXR swapchain-budget fallback test passed\n"
                              : g_d3d11_bridge_mode
                                  ? "OpenXR D3D11 bridge test passed\n"
                                  : "OpenXR single-threaded D3D11 test passed\n");
        return EXIT_SUCCESS;
    }

    if (g_dcs_mode) {
        // DCS's shape from the first frame, on the throttling fake SteamVR,
        // so the presenter arrives by the SteamVR route in the middle of it -
        // as it did in the session that hung. Two kinds of frame:
        //
        //   overlapping: the wait thread issues the next wait before the
        //     render thread begins this frame; the layer holds it until that
        //     begin, then forwards it, and the runtime holds the returned
        //     frame un-begun while this frame is ended. Nothing the layer
        //     does inside that xrEndFrame may wait on the runtime again.
        //   plain: the next wait comes after this frame has ended.
        //
        // DCS alternates between them with load, which is why it never
        // reaches the pipelined route's two consecutive overlaps. The pattern
        // here is plain, plain, overlapping: the two plain frames give the
        // throttled inline cycle its pair, and whichever pair requests the
        // promotion, the frame that starts the presenter is an overlapping
        // one with the runtime holding the application's wait. The presenter
        // has to begin that frame instead of waiting for its own.
        bool sequence_succeeded = true;
        bool presenter_seen = false;
        // DCS Control (0059): and dcs-cadence-jitter, whose frames at 1X
        // have no room for a thread made per frame (5 ms of loader lock).
        // Two layers: the same (with two layers' work on the WARP device the
        // loader lock a thread waits for when it starts and ends takes 10 ms
        // of every frame, and no frame at 1X fits its period).
        // DCS Control (0134): and dcs-cadence-exit and dcs-triple-shrink.
        // Beside CPU-bound work at the same priority the loader lock a new
        // thread waits for took the frames at 1X to 38 a second (2026-11-29:
        // 62 application frames in the 1.1 s 1X was held, every slot it
        // missed its own) and gave dcs-triple-shrink's light frames slots
        // re-presented and first synthetics late; with one thread neither.
        // DCS Control (0136): and every dcs-*-scenes scenario, not only
        // the shrink: the same loader lock gave dcs-adaptive-scenes' light
        // 2X missed slots that took it to 3X before its stall, idle as well
        // as beside CPU load (see also g_scenes_triple_light).
        g_persistent_wait_mode = g_throughput_mode || g_cadence_jitter_shape ||
            g_two_layer_mode || g_cadence_exit_mode || g_scenes_mode ||
            g_free_ahead_mode; // 0219: DCS's wait thread is one thread
        if (g_persistent_wait_mode) {
            g_persistent_wait_thread = std::make_unique<PersistentWaitThread>();
        }
        XrFrameState pending{XR_TYPE_FRAME_STATE};
        sequence_succeeded =
            XR_SUCCEEDED(wait_frame(session, &frame_wait_info, &pending));
        // Ends the pending frame, having issued the next wait either before
        // (overlapping) or after (plain) the begin. Leaves the next frame
        // pending.
        bool hold_panel_give_back = false; // DCS Control (0291)
        // On the bridge: done instead of the next frame's render time; and the
        // next frame's GPU work waits for hold_panel_gate.
        std::function<bool()> hold_panel_instead;
        bool hold_panel_gate_closes = false;
        auto run_frame = [&](bool overlapping) {
            XrFrameState next{XR_TYPE_FRAME_STATE};
            XrResult next_wait_result = XR_ERROR_RUNTIME_FAILURE;
            std::atomic<bool> wait_started{false};
            auto wait_next = [&] {
                // DCS Control (0134): a thread of its own per frame in most
                // scenarios, raised as it starts (BackgroundPriorityLift);
                // the persistent one was raised once by the sweep.
                lift_current_thread();
                g_application_wait_thread_id.store(
                    GetCurrentThreadId(), std::memory_order_release);
                wait_started.store(true, std::memory_order_release);
                next_wait_result = wait_frame(session, &frame_wait_info, &next);
            };
            bool ok = true;
            if (overlapping) {
                // dcs-throughput: the frame's GPU work goes in as it starts.
                const auto frame_started = std::chrono::steady_clock::now();
                if (g_throughput_mode && g_gpu_simulator) {
                    ok = g_gpu_simulator->submit(
                        std::chrono::milliseconds(g_throughput_gpu_ms));
                }
                const double submit_ms = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - frame_started).count();
                // dcs-throughput: a thread made once, not one per frame. A new
                // thread waits for the loader lock to attach to every DLL in
                // the process, and with WARP busy that wait alone ran to a p90
                // of 20-100 ms a frame - the test application's own
                // throughput, which these scenarios set.
                PersistentWaitThread::Run wait_thread(
                    g_persistent_wait_mode // 0059, 0134
                        ? g_persistent_wait_thread.get()
                        : nullptr,
                    wait_next);
                while (!wait_started.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
                if (g_cadence_jitter_shape) {
                    // DCS Control (0059): its limiter instead (below).
                } else if (g_display_latency_mode) {
                    precise_sleep(std::chrono::milliseconds(2));
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
                // DCS Control (0059): the application's own limiter, here
                // where DCS's wait thread is parked in the layer's xrWaitFrame
                // (until this xrBeginFrame), so its time is not the frame's
                // work.
                if (const std::int64_t not_before =
                        g_begin_not_before_ns.load(std::memory_order_acquire);
                    not_before != 0) {
                    precise_sleep(std::chrono::steady_clock::time_point(
                                      std::chrono::nanoseconds(not_before)) -
                        std::chrono::steady_clock::now());
                }
                const auto ms_since = [](std::chrono::steady_clock::time_point& mark) {
                    const auto now = std::chrono::steady_clock::now();
                    const double value =
                        std::chrono::duration<double, std::milli>(now - mark).count();
                    mark = now;
                    return value;
                };
                auto mark = frame_started + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double, std::milli>(submit_ms));
                std::array<double, 7> phases{};
                phases[0] = submit_ms;
                phases[1] = ms_since(mark);
                ok = XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) && ok;
                phases[2] = ms_since(mark);
                // DCS Control (0219): dcs-free-cadence-ahead joins it after
                // the frame's xrEndFrame (below), as DCS does.
                if (!g_free_ahead_mode) {
                    wait_thread.join();
                }
                phases[3] = ms_since(mark);
                if (g_free_cadence_mode) { // DCS Control (0219)
                    g_free_layer_ns.fetch_add(
                        static_cast<std::int64_t>((phases[2] + phases[3]) * 1'000'000.0), std::memory_order_relaxed);
                }
                g_two_layer_join_us.fetch_add(static_cast<long long>(phases[3] * 1000.0), std::memory_order_relaxed);
                g_two_layer_before_begin_us.fetch_add(static_cast<long long>((phases[1] + phases[2]) * 1000.0), std::memory_order_relaxed);
                const auto render_started = std::chrono::steady_clock::now();
                if (hold_panel_give_back) { // DCS Control (0291)
                    hold_panel_give_back = false;
                    // A late frame: its missed slot shows the frame before
                    // again, and the panel is destroyed while the runtime's
                    // xrEndFrame has that one (30 ms).
                    g_hold_panel_inside.store(1);
                    for (int waited = 0; g_hold_panel_inside.load() == 1 && waited < 200; ++waited) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    const int before = g_hold_panel_inside.load();
                    ok = XR_SUCCEEDED(destroy_swapchain(std::exchange(hold_panel_swapchain, XR_NULL_HANDLE))) && ok;
                    const int after = g_hold_panel_inside.load();
                    std::cout << "hold panel: destroyed beside its repeat " << before << " -> " << after << '\n';
                    ok = ok && before == 2 && after == 3;
                } else if (hold_panel_instead) { // DCS Control (0291)
                    ok = std::exchange(hold_panel_instead, nullptr)() && ok;
                } else if (g_simulated_render_us > 0) {
                    precise_sleep(std::chrono::microseconds(g_simulated_render_us));
                } else if (g_simulated_render_ms > 0) {
                    precise_sleep(std::chrono::milliseconds(g_simulated_render_ms));
                }
                g_two_layer_render_us.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - render_started).count(), std::memory_order_relaxed);
                g_two_layer_app_frames.fetch_add(1, std::memory_order_relaxed);
                if (g_throughput_mode) {
                    // The CPU's share, from the frame's start; the queue is
                    // never waited for, so the GPU's runs beside it.
                    precise_sleep(frame_started +
                        std::chrono::milliseconds(g_throughput_cpu_ms) -
                        std::chrono::steady_clock::now());
                    phases[4] = ms_since(mark);
                    ok = ok && XR_SUCCEEDED(next_wait_result) &&
                        XR_SUCCEEDED(acquire_image(swapchain, &acquire_info, &acquired_index)) &&
                        XR_SUCCEEDED(wait_image(swapchain, &image_wait_info)) &&
                        XR_SUCCEEDED(release_image(swapchain, &release_info));
                    phases[5] = ms_since(mark);
                    ok = ok && submit_frame(pending.predictedDisplayTime);
                    phases[6] = ms_since(mark);
                    if (g_gpu_simulator) {
                        g_throughput_phases.push_back(phases);
                    }
                } else if (g_hold_panel_bridge) {
                    // DCS Control (0291): as DCS, which does not wait for its
                    // queue. The gate: this frame's work ends when it opens.
                    if (std::exchange(hold_panel_gate_closes, false)) {
                        ok = SUCCEEDED(hold_panel_context->Wait(
                            hold_panel_gate_d3d11.Get(), ++hold_panel_gate_value)) && ok;
                    }
                    ok = ok && XR_SUCCEEDED(next_wait_result) &&
                        XR_SUCCEEDED(acquire_image(swapchain, &acquire_info, &acquired_index)) &&
                        XR_SUCCEEDED(wait_image(swapchain, &image_wait_info)) &&
                        XR_SUCCEEDED(release_image(swapchain, &release_info)) &&
                        submit_frame(pending.predictedDisplayTime);
                } else if (g_late_gpu_ms > 0 && g_gpu_simulator) {
                    // DCS VR Control (0009): dcs-triple-scenes' heavy phase.
                    // The frame's GPU work goes in as its CPU part ends and
                    // is not waited for: the frame is done on the GPU that
                    // long after its xrEndFrame, while the next one renders.
                    ok = ok && XR_SUCCEEDED(next_wait_result) &&
                        g_gpu_simulator->submit(
                            std::chrono::milliseconds(g_late_gpu_ms)) &&
                        XR_SUCCEEDED(acquire_image(swapchain, &acquire_info, &acquired_index)) &&
                        XR_SUCCEEDED(wait_image(swapchain, &image_wait_info)) &&
                        XR_SUCCEEDED(release_image(swapchain, &release_info)) &&
                        submit_frame(pending.predictedDisplayTime);
                } else {
                    // 0219: ahead, the wait is checked once joined (below).
                    ok = ok && (g_free_ahead_mode || XR_SUCCEEDED(next_wait_result)) &&
                        capture_fresh_application_image() &&
                        submit_frame(pending.predictedDisplayTime) &&
                        // Two layers: as the light application (0073). On the WARP
                        // device two layers' captures and copies take the CPU
                        // longer than the fake runtime's 10 ms period, so an
                        // application that waited for them here could not hold
                        // 1X at all (xrEndFrame 20 ms against 12 ms with one).
                        (g_cadence_one_light || g_two_layer_mode || g_scenes_triple_light || // 0073, 0136
                         wait_for_queue_idle());
                    if (g_free_ahead_mode) {
                        const auto join_started = std::chrono::steady_clock::now();
                        wait_thread.join();
                        g_free_layer_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now() - join_started).count(), std::memory_order_relaxed);
                        ok = ok && XR_SUCCEEDED(next_wait_result);
                    }
                }
            } else {
                ok = XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) &&
                    capture_fresh_application_image() &&
                    submit_frame(pending.predictedDisplayTime) &&
                    wait_for_queue_idle();
                std::thread wait_thread(wait_next);
                wait_thread.join();
                ok = ok && XR_SUCCEEDED(next_wait_result);
            }
            presenter_seen = presenter_seen ||
                pending.predictedDisplayPeriod == kFakeDisplayPeriod * g_frames_per_application_frame;
            ok = ok && next.predictedDisplayTime > pending.predictedDisplayTime;
            pending = next;
            return ok;
        };
        constexpr int kPromotionCycles = 8;
        for (int cycle = 0; sequence_succeeded && cycle < kPromotionCycles;
             ++cycle) {
            sequence_succeeded = run_frame(false) && run_frame(false) &&
                run_frame(true);
        }
        const bool promoted_during_pattern = presenter_seen;
        // Under the presenter, every frame overlapping: the label the
        // application ends with is the older of two pending waits, and the
        // lookup has to accept it for the frame to pair.
        std::size_t records_before_overlapping_frames = 0;
        {
            std::scoped_lock lock(g_end_records_mutex);
            records_before_overlapping_frames = g_end_records.size();
        }
        // dcs-latency / dcs-adaptive: the told display time against the
        // runtime display time each real frame was handed over for, matched
        // through the pose the application submitted (it encodes the time it
        // was told).
        const auto collect_told_and_shown = [&] {
            std::vector<std::pair<XrTime, XrTime>> pairs;
            std::scoped_lock lock(g_end_records_mutex);
            std::scoped_lock told_lock(g_told_mutex);
            // DCS VR Control (0006): a real frame the 3X late-frame skip
            // re-presents goes down again a slot later with the same pose;
            // only its first hand-over is where it was shown.
            float previous_current_pose = std::numeric_limits<float>::quiet_NaN();
            for (const EndFrameRecord& record : g_end_records) {
                if (record.target != SubmittedTarget::current) {
                    continue;
                }
                if (record.poses[0].position.x == previous_current_pose) {
                    continue;
                }
                previous_current_pose = record.poses[0].position.x;
                for (const auto& [pose_x, told] : g_told_by_pose) {
                    if (pose_x == record.poses[0].position.x) {
                        pairs.emplace_back(told, record.display_time);
                        break;
                    }
                }
            }
            return pairs;
        };
        // The settled stretch the check is made on: this many real frames
        // in a row told exactly the time they were shown for. Two windows of
        // the correction, so a residual it had not corrected could not hide
        // in it.
        constexpr std::size_t kSettledFrames = 60;
        const auto settled_exact = [&] {
            const auto pairs = collect_told_and_shown();
            if (pairs.size() < kSettledFrames) {
                return false;
            }
            for (std::size_t index = pairs.size() - kSettledFrames;
                 index < pairs.size(); ++index) {
                if (pairs[index].first != pairs[index].second) {
                    return false;
                }
            }
            return true;
        };
        // Runs on until the told time has settled, within a bound. Whatever
        // moves where real frames land - the 3X queue settling a slot deeper,
        // the release delay probing, a switch, a stall of the machine - the
        // correction has to measure it again and then hold; the bound is
        // what says it did so in time. Returns the frames it took.
        const auto run_until_settled = [&](int bound) {
            int extra = 0;
            while (sequence_succeeded && extra < bound && !settled_exact()) {
                for (int step = 0; sequence_succeeded && step < 10; ++step) {
                    sequence_succeeded = run_frame(true);
                    ++extra;
                }
            }
            return extra;
        };
        // dcs-latency: long enough for the correction to settle (two
        // agreeing windows of thirty real frames), and in 3X for the queue
        // to reach its depth first, then until it has.
        const int kOverlappingFrames =
            (g_adaptive_latency_mode || g_late_skip_mode || g_triple_deep_mode ||
             g_scenes_mode || g_presenter_stall_mode || g_cadence_mode ||
             g_free_cadence_mode || // 0160
             g_deep_hold_mode || g_async_arm_mode || // 0050
             g_cadence_exit_mode || g_cadence_jitter_shape || // 0059
             g_c23_mode) ? 0 // 0079
            : g_display_latency_mode
                ? (g_frames_per_application_frame > 2 ? 300 : 160)
                : 8;
        for (int index = 0; sequence_succeeded && index < kOverlappingFrames;
             ++index) {
            sequence_succeeded = run_frame(true);
        }
        constexpr int kSettleBound = 400;
        int settle_frames = 0;
        if (g_display_latency_mode && !g_adaptive_latency_mode &&
            !g_late_skip_mode && !g_triple_deep_mode && !g_scenes_mode &&
            !g_presenter_stall_mode && !g_cadence_mode &&
            !g_free_cadence_mode && // 0160
            !g_deep_hold_mode && !g_async_arm_mode && // 0050
            !g_cadence_exit_mode && !g_cadence_jitter_shape && // 0059
            !g_c23_mode) { // 0079
            settle_frames = run_until_settled(kSettleBound);
            // DCS Control (0290): the period the application is told at fixed
            // 2X or 3X: that many of the display's own while the runtime
            // reports two of them on the wait after a miss, the new one once
            // the refresh rate was lowered (DisplayPeriodRise, 90 waits) and at
            // once when it goes up; and with generation off the runtime's own.
            if (GetEnvironmentVariableA("XRFG_TEST_RUNTIME_PERIOD", nullptr, 0) != 0) {
                const XrDuration told = kFakeDisplayPeriod * g_frames_per_application_frame;
                const XrDuration lowered = kFakeDisplayPeriod + kFakeDisplayPeriod / 4;
                const auto told_other = [&](int frames, XrDuration expected, int* last) {
                    int other = 0;
                    for (int index = 0; sequence_succeeded && index < frames; ++index) {
                        sequence_succeeded = run_frame(true);
                        if (pending.predictedDisplayPeriod != expected) {
                            ++other;
                            if (last != nullptr) *last = index;
                        }
                    }
                    return other;
                };
                const int steady = told_other(60, told, nullptr);
                g_fake_miss_every = 7;
                const int missing = told_other(120, told, nullptr);
                g_fake_miss_every = 0;
                int lowered_at = 0;
                g_fake_period = lowered;
                static_cast<void>(told_other(120, lowered * g_frames_per_application_frame, &lowered_at));
                int raised_at = 0;
                g_fake_period = kFakeDisplayPeriod;
                static_cast<void>(told_other(40, told, &raised_at));
                // Off: one period, two after a miss, as without the layer.
                sequence_succeeded = sequence_succeeded && set_live_key("native_frame_gen", "1");
                for (int index = 0; sequence_succeeded && index < 400 &&
                     pending.predictedDisplayPeriod != kFakeDisplayPeriod; ++index) {
                    sequence_succeeded = run_frame(true);
                }
                g_fake_miss_every = 7;
                int off_one = 0;
                int off_two = 0;
                int off_other = 0;
                for (int index = 0; sequence_succeeded && index < 120; ++index) {
                    sequence_succeeded = run_frame(true);
                    ++(pending.predictedDisplayPeriod == kFakeDisplayPeriod ? off_one
                        : pending.predictedDisplayPeriod == kFakeDisplayPeriod * 2 ? off_two : off_other);
                }
                g_fake_miss_every = 0;
                sequence_succeeded = sequence_succeeded && set_live_key("native_frame_gen", "0");
                for (int index = 0; sequence_succeeded && index < 400 &&
                     pending.predictedDisplayPeriod != told; ++index) {
                    sequence_succeeded = run_frame(true);
                }
                std::cout << "RUNTIME_PERIOD other than " << g_frames_per_application_frame
                          << " periods: steady " << steady << " of 60, with misses " << missing
                          << " of 120; a lower rate told after " << lowered_at << " frames, a higher after "
                          << raised_at << "; off: one " << off_one << ", two " << off_two << ", other "
                          << off_other << '\n';
                if (steady != 0 || missing != 0 ||
                    lowered_at * g_frames_per_application_frame > 90 + 2 * g_frames_per_application_frame ||
                    raised_at > 3 || off_one < 60 || off_two < 5 || off_other != 0) {
                    std::cerr << "runtime period: the application was told another one\n";
                    sequence_succeeded = false;
                }
            }
        }
        // dcs-triple-deep (0007): 14 s of a steady application, the last 8
        // of them the stretch checked here. Its frame takes 13 ms of render
        // on top of the shape's 2 ms and the test's own overhead, varying by
        // up to g_triple_deep_jitter_us either way in a fixed sequence.
        std::size_t triple_deep_steady_from = 0;
        if (g_triple_deep_mode) {
            constexpr int kTripleDeepFrames = 460;
            constexpr int kTripleDeepSteadyFrom = 200;
            for (int index = 0; sequence_succeeded && index < kTripleDeepFrames;
                 ++index) {
                // -1, 0, +1 in thirds of the jitter, spread over the range.
                const int step = static_cast<int>((static_cast<unsigned>(index) * 2654435761U) >> 29) % 7 - 3;
                g_simulated_render_us = 13'000 + g_triple_deep_jitter_us * step / 3;
                sequence_succeeded = run_frame(true);
                if (index == kTripleDeepSteadyFrom) {
                    std::scoped_lock lock(g_end_records_mutex);
                    triple_deep_steady_from = g_end_records.size();
                }
            }
            g_simulated_render_us = 0;
        }
        // dcs-triple-scenes / dcs-adaptive-scenes (0009): where each phase
        // ends in the records: light, heavy (the light one's end again in
        // the adaptive case), the stall, the light one after it.
        std::array<std::size_t, 4> scene_marks{};
        const auto scene_mark = [&] {
            std::scoped_lock lock(g_end_records_mutex);
            return g_end_records.size();
        };
        if (g_scenes_mode) {
            g_gpu_simulator = std::make_unique<GpuWorkSimulator>();
            sequence_succeeded = sequence_succeeded && g_gpu_simulator->initialize();
            const int light_us = g_scenes_adaptive ? 4'000 : 13'000;
            g_simulated_render_us = light_us;
            for (int index = 0; sequence_succeeded && index < (g_scenes_adaptive ? 300 : 300);
                 ++index) {
                sequence_succeeded = run_frame(true);
            }
            scene_marks[0] = scene_mark();
            if (!g_scenes_adaptive) {
                g_simulated_render_us = 20'000;
                g_late_gpu_ms = 26;
                for (int index = 0; sequence_succeeded && index < 420; ++index) {
                    sequence_succeeded = run_frame(true);
                }
                g_late_gpu_ms = 0;
                sequence_succeeded = sequence_succeeded && wait_for_queue_idle();
            }
            scene_marks[1] = scene_mark();
            // The mission load: the application stops calling frame
            // functions for a second and a half.
            // DCS Control (0029): not in dcs-triple-shrink.
            if (!g_scenes_shrink) {
                precise_sleep(std::chrono::milliseconds(1500));
            }
            scene_marks[2] = scene_mark();
            if (g_scenes_adaptive) {
                // The new scene's first frames.
                g_simulated_render_us = 120'000;
                for (int index = 0; sequence_succeeded && index < 3; ++index) {
                    sequence_succeeded = run_frame(true);
                }
            }
            g_simulated_render_us = light_us;
            // The shrink's two slots come back 5 and 8 s into this stretch (18 s);
            // its last three whole seconds are judged.
            for (int index = 0; sequence_succeeded &&
                 index < (g_scenes_shrink ? 540 : 330); ++index) {
                sequence_succeeded = run_frame(true);
            }
            scene_marks[3] = scene_mark();
            g_simulated_render_us = 0;
            g_gpu_simulator.reset();
            sequence_succeeded = sequence_succeeded && wait_for_queue_idle();
        }
        // dcs-presenter-stall (0029): generating, past the session's quiet
        // period; then the runtime stalls the presenter while the
        // application keeps running frames; then the runtime is back.
        std::size_t stall_from = 0;
        std::size_t stall_recovered_from = 0;
        double stall_longest_frame_ms = 0.0;
        int stall_frames = 0;
        std::size_t synthetic_before_stall = 0;
        if (g_presenter_stall_mode) {
            g_simulated_render_us = 13'000;
            for (int index = 0; sequence_succeeded && index < 200; ++index) {
                sequence_succeeded = run_frame(true);
            }
            {
                std::scoped_lock lock(g_end_records_mutex);
                stall_from = g_end_records.size();
                for (const EndFrameRecord& record : g_end_records) {
                    synthetic_before_stall +=
                        record.target == SubmittedTarget::synthetic ? 1U : 0U;
                }
            }
            (g_presenter_stall_end_mode ? g_presenter_stall_end_ms : g_presenter_stall_ms) =
                kPresenterStallMs;
            const auto stall_until = std::chrono::steady_clock::now() +
                std::chrono::milliseconds(kPresenterStallMs + 1000);
            while (sequence_succeeded &&
                   std::chrono::steady_clock::now() < stall_until) {
                const auto frame_started = std::chrono::steady_clock::now();
                sequence_succeeded = run_frame(true);
                stall_longest_frame_ms = std::max(
                    stall_longest_frame_ms,
                    std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - frame_started).count());
                ++stall_frames;
            }
            {
                std::scoped_lock lock(g_end_records_mutex);
                stall_recovered_from = g_end_records.size();
            }
            // DCS Control (0040): long enough for the re-arm in flight and a
            // stretch of generation after it.
            for (int index = 0; sequence_succeeded && index < 360; ++index) {
                sequence_succeeded = run_frame(true);
            }
            g_simulated_render_us = 0;
        }
        // dcs-late-skip (0006): where each phase starts in the records.
        std::size_t late_skip_heavy_from = 0;
        std::size_t late_skip_light_from = 0;
        if (g_late_skip_mode) {
            g_simulated_render_ms = 0;
            for (int index = 0; sequence_succeeded && index < 90; ++index) {
                sequence_succeeded = run_frame(true);
            }
            {
                std::scoped_lock lock(g_end_records_mutex);
                late_skip_heavy_from = g_end_records.size();
            }
            // DCS Control (0291): after a stall of the machine the application runs a
            // slot further ahead and 15 ms make nothing late. The runs with a panel
            // need the skip, not its limit.
            g_simulated_render_ms = g_hold_panel != XR_TYPE_UNKNOWN ? 25 : 15;
            for (int index = 0; sequence_succeeded && index < 150; ++index) {
                sequence_succeeded = run_frame(true);
            }
            {
                std::scoped_lock lock(g_end_records_mutex);
                late_skip_light_from = g_end_records.size();
            }
            g_simulated_render_ms = 0;
            for (int index = 0; sequence_succeeded && index < 240; ++index) {
                sequence_succeeded = run_frame(true);
            }
        }
        // dcs-adaptive: 3X light until adaptive control moves it to 2X, then
        // heavy until it moves it back to 3X, then, still in 3X, a frame
        // that leaves 2X no headroom (so adaptive control has no reason to
        // move again) until the told time has settled on the new shape.
        // Each multiplier change shows in the virtual period.
        bool adaptive_downshift_seen = false;
        bool adaptive_upshift_seen = false;
        bool adaptive_moved_after = false;
        // dcs-throughput: 3X until adaptive control moves it, or for long
        // enough that it would have (dwell 5 s, a 3 s window after a 1 s
        // settle, and room for a loaded machine).
        int throughput_frames = 0;
        if (g_throughput_mode) {
            g_gpu_simulator = std::make_unique<GpuWorkSimulator>();
            sequence_succeeded = sequence_succeeded && g_gpu_simulator->initialize();
            const auto until = std::chrono::steady_clock::now() +
                std::chrono::seconds(g_throughput_expect_downshift ? 30 : 15);
            while (sequence_succeeded && !adaptive_downshift_seen &&
                   std::chrono::steady_clock::now() < until) {
                sequence_succeeded = run_frame(true);
                ++throughput_frames;
                adaptive_downshift_seen =
                    pending.predictedDisplayPeriod == kFakeDisplayPeriod * 2;
            }
            // A few frames in the new shape, then the queue is let go.
            for (int index = 0; sequence_succeeded && index < 10; ++index) {
                sequence_succeeded = run_frame(true);
            }
            g_gpu_simulator.reset();
            sequence_succeeded = sequence_succeeded && wait_for_queue_idle();
            g_persistent_wait_thread.reset();
        } else if (g_adaptive_latency_mode) {
            int phase = 0;
            for (int index = 0; sequence_succeeded && phase < 2 && index < 1500;
                 ++index) {
                g_simulated_render_ms = phase == 1 ? 30 : 0;
                sequence_succeeded = run_frame(true);
                const XrDuration multiplier =
                    pending.predictedDisplayPeriod / kFakeDisplayPeriod;
                if (phase == 0 && multiplier == 2) {
                    adaptive_downshift_seen = true;
                    phase = 1;
                } else if (phase == 1 && multiplier == 3) {
                    adaptive_upshift_seen = true;
                    phase = 2;
                    // DCS Control (0034): what existed when the application
                    // was first handed 3X's period.
                    g_synthetic_creates_at_upshift =
                        g_synthetic_private_creates.load(std::memory_order_relaxed);
                }
            }
            // Over 85% of two periods (17 ms at the fake's 10 ms), well
            // inside three.
            g_simulated_render_ms = 20;
            for (int index = 0; sequence_succeeded && index < 90; ++index) {
                sequence_succeeded = run_frame(true);
            }
            settle_frames = run_until_settled(kSettleBound);
            adaptive_moved_after = pending.predictedDisplayPeriod !=
                kFakeDisplayPeriod * 3;
            g_simulated_render_ms = 0;
        }
        // dcs-cadence (0032): light (two periods), then heavy and light in
        // turn, then light until the told time has settled. Where the
        // alternation starts and ends in the records, and the cadences the
        // application was handed (its predictedDisplayPeriod).
        std::size_t cadence_from = 0;
        std::size_t cadence_to = 0;
        std::array<std::uint32_t, 4> cadence_handed{};
        int cadence_settle_frames = 0;
        bool cadence_one_seen = false;
        bool cadence_one_left = false;
        if (g_cadence_mode) {
            constexpr int kLightUs = 0;
            constexpr int kHeavyUs = 24'000;
            const auto cadence_frame = [&](int render_us) {
                g_simulated_render_us = render_us;
                sequence_succeeded = sequence_succeeded && run_frame(true);
                const XrDuration handed = pending.predictedDisplayPeriod / kFakeDisplayPeriod;
                if (handed >= 1 && handed <= 3) {
                    ++cadence_handed[static_cast<std::size_t>(handed)];
                }
            };
            for (int index = 0; sequence_succeeded && index < 150; ++index) {
                cadence_frame(kLightUs);
            }
            cadence_from = scene_mark();
            for (int stretch = 0; sequence_succeeded && stretch < 6; ++stretch) {
                for (int index = 0; sequence_succeeded && index < 50; ++index) {
                    cadence_frame(stretch % 2 == 0 ? kHeavyUs : kLightUs);
                }
            }
            // 1X: light for its five clean seconds (twenty at most), two
            // seconds in it, then heavy until it leaves.
            // DCS Control (0233): twenty, not twelve. A missed slot starts the
            // five clean seconds again (CadenceController::add_late); on WARP
            // a slot is missed now and then even in a light stretch where the
            // machine is busy (2026-12-13, two_layers_deep_hold_composed_auto
            // in a full build: one at +2.7 s and a 50-65 ms stall at +7.9 s
            // into the light stretch, 1X never entered in twelve). Alone, 1X
            // comes 4.5 s in; twenty leave room for three such restarts.
            const auto one_until =
                std::chrono::steady_clock::now() + std::chrono::seconds(20);
            while (sequence_succeeded &&
                   pending.predictedDisplayPeriod != kFakeDisplayPeriod &&
                   std::chrono::steady_clock::now() < one_until) {
                cadence_frame(kLightUs);
            }
            cadence_one_seen = pending.predictedDisplayPeriod == kFakeDisplayPeriod;
            const auto one_held =
                std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (sequence_succeeded && cadence_one_seen &&
                   std::chrono::steady_clock::now() < one_held) {
                cadence_frame(kLightUs);
            }
            for (int index = 0; sequence_succeeded && cadence_one_seen && index < 300 &&
                 pending.predictedDisplayPeriod == kFakeDisplayPeriod;
                 ++index) {
                cadence_frame(kHeavyUs);
            }
            cadence_one_left = cadence_one_seen &&
                pending.predictedDisplayPeriod != kFakeDisplayPeriod;
            cadence_to = scene_mark();
            g_simulated_render_us = kLightUs;
            cadence_settle_frames = run_until_settled(kSettleBound);
            g_simulated_render_us = 0;
        }
        // dcs-free-cadence (0160): the stretches (see g_free_cadence_mode),
        // where each starts in the records and when it started.
        constexpr std::size_t kFreeStretches = 4;
        std::array<std::size_t, kFreeStretches + 1> free_marks{};
        std::array<std::chrono::steady_clock::time_point, kFreeStretches + 1> free_started{};
        std::array<int, kFreeStretches> free_frames{};
        std::array<std::vector<std::int64_t>, kFreeStretches> free_own_us{}; // 0219
        int free_settle_frames = 0;
        if (g_free_cadence_mode) {
            // The application's frame (its interval, every layer call in it)
            // is steered onto a target by its simulated render time: what the
            // test shape itself takes on WARP varies from 6 to 20 ms with the
            // machine's load, and a fixed render time left the "2.6 periods"
            // anywhere from 2 to 3.4. Targets at the fake's 10 ms period:
            // 2.6 periods, and 1.5; the heavy stretch is the steady render
            // time plus 12 ms, past 3 periods, not steered.
            // DCS Control (0219): the application's own time is steered, not
            // its interval: the time it spent in the layer (xrBeginFrame,
            // xrEndFrame, the join of its next wait: g_free_layer_ns) is not
            // its frame. Steered on the interval, the hold was: at 3 the
            // layer holds the frame 27 ms of its 30 in xrEndFrame, the
            // steering took the render time to nothing (the application's own
            // time 0.4 ms a frame), and a planner that plans on the game's
            // own time (0219) went down, the steering grew the render time
            // back to 30 ms a frame within a second, and the need's 4 s
            // quantile held 3 for four seconds after it: 3 most of the time
            // (34 frames a second) and slots lost at each rise (2026-12-10,
            // record 40 a=7). A game's work does not shrink while the layer
            // holds it: DCS's own time between xrBeginFrame and xrEndFrame
            // was 12.4-12.7 ms (median) on the C arms, held 9.5-10 ms a
            // frame in xrEndFrame, and 12.8-13.4 ms on the B arms, held
            // 18-19 ms (flight 2026-12-10 10:40, C1/C2/B1/B2): +9 ms of hold,
            // under +1 ms of work. Harness amendment, 2026-12-10.
            // dcs-free-cadence-light: 1.6 periods of the application's own.
            const int kSteadyTargetUs = g_free_light_mode ? 16'000 : 26'000;
            constexpr int kQuickTargetUs = 15'000;
            int render_us = 12'000;
            // The application's own time per steered frame, per stretch (for
            // the deep pipeline's arithmetic in the validation; -1: warm-up).
            int own_stretch = -1;
            const auto steered_frame = [&](int target_us) {
                const auto started = std::chrono::steady_clock::now();
                const std::int64_t layer_before = g_free_layer_ns.load(std::memory_order_relaxed);
                g_simulated_render_us = render_us;
                sequence_succeeded = sequence_succeeded && run_frame(true);
                if (target_us > 0) {
                    const auto took = std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - started).count() -
                        (g_free_layer_ns.load(std::memory_order_relaxed) - layer_before) / 1000;
                    if (own_stretch >= 0) {
                        free_own_us[static_cast<std::size_t>(own_stretch)].push_back(took);
                    }
                    render_us = std::clamp<int>(
                        render_us + static_cast<int>(target_us - took) / 8, 0, 60'000);
                }
            };
            // The heavy stretch short of free cadence's fallback (10 late
            // frames within 2 s): its late frames' slots must be carried in
            // the told times after it.
            // DCS Control (0231): light mode (1.6 periods, +16 ms) makes every heavy
            // frame late, and 8 of them left room for only two more late frames
            // at the edges before the fallback: it fell back in about half the
            // runs on any build (0226: 12 of 20 passed). 5 leaves room for five.
            std::array<int, kFreeStretches> count{250, g_free_light_mode ? 5 : 8, 250, 200};
            std::array<int, kFreeStretches> target{
                kSteadyTargetUs, 0, kSteadyTargetUs, kQuickTargetUs};
            // DCS Control (0220): four stretches at 2.6 periods, each starting
            // with the ini's keys rewritten: free cadence, its slots, free
            // cadence alone again, none.
            constexpr std::array<std::array<bool, 2>, kFreeStretches> kLiveKeys{{
                {true, false}, {true, true}, {true, false}, {false, false}}};
            if (g_free_live_mode) {
                count = {450, 300, 300, 300};
                target = {kSteadyTargetUs, kSteadyTargetUs, kSteadyTargetUs, kSteadyTargetUs};
            }
            // Warm-up: adaptive cadence holds the application to its level
            // until free cadence is active (a few dozen frames), so the
            // steering starts after them.
            for (int index = 0; sequence_succeeded && index < 250; ++index) {
                steered_frame(index < 40 ? 0 : kSteadyTargetUs);
            }
            int steady_render_us = render_us;
            for (std::size_t stretch = 0; stretch < kFreeStretches; ++stretch) {
                free_marks[stretch] = scene_mark();
                free_started[stretch] = std::chrono::steady_clock::now();
                if (g_free_live_mode) {
                    sequence_succeeded = sequence_succeeded &&
                        set_live_free_keys(kLiveKeys[stretch][0], kLiveKeys[stretch][1]);
                } else if (stretch == 1) {
                    steady_render_us = render_us;
                    // 0219: past 3 periods at the light load as well (16 + 16 ms).
                    render_us = steady_render_us + (g_free_light_mode ? 16'000 : 12'000);
                } else if (stretch == 2) {
                    render_us = steady_render_us;
                } else if (stretch == 3) {
                    render_us = std::max(0, render_us - 11'000);
                }
                own_stretch = static_cast<int>(stretch);
                for (int index = 0; sequence_succeeded && index < count[stretch]; ++index) {
                    steered_frame(target[stretch]);
                    ++free_frames[stretch];
                }
            }
            free_marks[kFreeStretches] = scene_mark();
            free_started[kFreeStretches] = std::chrono::steady_clock::now();
            g_simulated_render_us = steady_render_us;
            free_settle_frames = run_until_settled(kSettleBound);
            g_simulated_render_us = 0;
        }
        // DCS Control (0079): dcs-cadence-held / -limit / -hitch (see
        // g_c23_held_mode). The cadences handed over each one's judged
        // stretch, and whether 1X was reached where the scenario has one.
        std::array<std::uint32_t, 4> c23_handed{};
        bool c23_one_seen = false;
        int c23_frames = 0;
        int c23_fixed_judged_frames = 0; // 0131
        double c23_fixed_judged_seconds = 0.0;
        int c23_fixed_gpu_ms = 16;
        int c23_fixed_hold_ms = 20;
        int c23_fixed_render_us = 10'000;
        if (g_c23_mode) {
            const auto c23_frame = [&](bool judged) {
                sequence_succeeded = sequence_succeeded && run_frame(true);
                const XrDuration handed =
                    pending.predictedDisplayPeriod / kFakeDisplayPeriod;
                if (judged && handed >= 1 && handed <= 3) {
                    ++c23_handed[static_cast<std::size_t>(handed)];
                }
                ++c23_frames;
            };
            const auto c23_for = [&](int milliseconds, bool judged) {
                const auto until = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(milliseconds);
                while (sequence_succeeded && std::chrono::steady_clock::now() < until) {
                    c23_frame(judged);
                }
            };
            // In 2X's shape first (the session starts inline, at one
            // period), then light until 1X, twelve seconds at most.
            const auto c23_until_one = [&] {
                for (int index = 0; sequence_succeeded && index < 150; ++index) {
                    c23_frame(false);
                }
                const auto until =
                    std::chrono::steady_clock::now() + std::chrono::seconds(12);
                while (sequence_succeeded &&
                       pending.predictedDisplayPeriod != kFakeDisplayPeriod &&
                       std::chrono::steady_clock::now() < until) {
                    c23_frame(false);
                }
                return pending.predictedDisplayPeriod == kFakeDisplayPeriod;
            };
            g_simulated_render_us = 0;
            if (g_c23_fixed_mode) {
                // DCS Control (0131). 10 ms on the CPU, then 16 ms of GPU
                // work that is not waited for: the first synthetic is handed
                // over about 8 ms after the application's xrEndFrame began
                // and written about 10 ms after that (measured on WARP,
                // 2026-11-16: 10.6-11.8 ms late). The runtime's hold ends
                // 20 ms after that xrEndFrame began, 2-3 ms after the
                // output is written, past the next slot. With the lead (a
                // period) the output is 1-2 ms late and the hold ends
                // inside the slot. XRFG_TEST_LEADER_FIXED
                // "gpu ms,hold ms,render us" moves the three, for another
                // machine.
                char fixed_text[32] = {};
                if (GetEnvironmentVariableA("XRFG_TEST_LEADER_FIXED", fixed_text,
                        sizeof(fixed_text)) != 0) {
                    int gpu = 0;
                    int hold = 0;
                    int render = 0;
                    if (std::sscanf(fixed_text, "%d,%d,%d", &gpu, &hold, &render) == 3 &&
                        gpu > 0 && hold > 0 && render > 0) {
                        c23_fixed_gpu_ms = gpu;
                        c23_fixed_hold_ms = hold;
                        c23_fixed_render_us = render;
                    }
                }
                for (int index = 0; sequence_succeeded && index < 150; ++index) {
                    c23_frame(false);
                }
                g_gpu_simulator = std::make_unique<GpuWorkSimulator>();
                sequence_succeeded = sequence_succeeded && g_gpu_simulator->initialize();
                g_simulated_render_us = c23_fixed_render_us;
                g_late_gpu_ms = c23_fixed_gpu_ms;
                g_c23_hold_ns.store(
                    g_c23_fixed_free_mode ? 0 : c23_fixed_hold_ms * 1'000'000LL,
                    std::memory_order_release);
                // Where the detector arms, it has 1.5 s after the load began.
                c23_for(5'000, false);
                g_c23_held_long.store(0, std::memory_order_release);
                const int frames_before = c23_frames;
                const auto judged_from = std::chrono::steady_clock::now();
                c23_for(5'000, true);
                c23_fixed_judged_frames = c23_frames - frames_before;
                c23_fixed_judged_seconds = std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - judged_from).count();
                g_c23_hold_ns.store(0, std::memory_order_release);
                g_late_gpu_ms = 0;
                g_simulated_render_us = 0;
                c23_for(300, false);
                g_gpu_simulator.reset();
            } else if (g_c23_held_mode) {
                for (int index = 0; sequence_succeeded && index < 150; ++index) {
                    c23_frame(false);
                }
                g_gpu_simulator = std::make_unique<GpuWorkSimulator>();
                sequence_succeeded = sequence_succeeded && g_gpu_simulator->initialize();
                g_simulated_render_us = 2'000;
                g_late_gpu_ms = 8;
                g_c23_hold_ns.store(30'000'000, std::memory_order_release);
                c23_for(5'000, false); // the detector arms 1.5 s in
                g_c23_held_long.store(0, std::memory_order_release);
                c23_for(5'000, true);
                g_c23_hold_ns.store(0, std::memory_order_release);
                g_late_gpu_ms = 0;
                g_simulated_render_us = 0;
                c23_for(300, false);
                g_gpu_simulator.reset();
            } else if (g_c23_panel_single_mode) { // DCS Control (0241)
                for (int index = 0; sequence_succeeded && index < 150; ++index) {
                    c23_frame(false);
                }
                g_simulated_render_us = 7'000;
                c23_for(9'000, false);
                c23_for(6'000, true);
                g_simulated_render_us = 0;
                c23_for(300, false);
            } else if (g_c23_panel_mode && !g_c23_panel_limit_mode) { // DCS Control (0241)
                c23_one_seen = c23_until_one();
                g_cadence_one_light = c23_one_seen;
                c23_for(1'000, false);
                g_cadence_one_light = false;
                if (const HANDLE heavier = OpenEventA(EVENT_MODIFY_STATE, FALSE,
                        ("XRFG_TEST_CADENCE_WORK_" +
                            std::to_string(GetCurrentProcessId())).c_str())) {
                    SetEvent(heavier);
                    CloseHandle(heavier);
                }
                g_simulated_render_us = 2'500'000;
                c23_frame(false);
                g_simulated_render_us = 7'000;
                c23_for(6'000, false);
                c23_for(5'000, true);
                g_simulated_render_us = 0;
                c23_for(300, false);
            } else if (g_c23_limit_mode || g_c23_panel_limit_mode) {
                c23_one_seen = c23_until_one();
                g_cadence_one_light = c23_one_seen;
                c23_for(1'000, false);
                g_cadence_one_light = false;
                // Heavier: 1X is left on the work, three seconds at most.
                g_simulated_render_us = 11'000;
                const auto left_by =
                    std::chrono::steady_clock::now() + std::chrono::seconds(3);
                while (sequence_succeeded &&
                       pending.predictedDisplayPeriod == kFakeDisplayPeriod &&
                       std::chrono::steady_clock::now() < left_by) {
                    c23_frame(false);
                }
                g_c23_skip_every.store(16, std::memory_order_release);
                c23_for(7'000, false);
                c23_for(6'000, true);
                g_c23_skip_every.store(0, std::memory_order_release);
                g_simulated_render_us = 0;
                c23_for(500, false);
            } else {
                c23_one_seen = c23_until_one();
                g_cadence_one_light = c23_one_seen;
                for (int round = 0; sequence_succeeded && round < 3; ++round) {
                    c23_for(1'900, true);
                    g_simulated_render_us = 25'000;
                    c23_frame(true);
                    g_simulated_render_us = 0;
                }
                c23_for(1'000, true);
                g_cadence_one_light = false;
            }
        }
        // dcs-cadence-exit / dcs-cadence-jitter (DCS Control, 0059): light
        // until 1X (twelve seconds at most), then the mode's own stretch.
        bool c59_one_seen = false;
        bool c59_one_held = true;
        bool c59_limited_held = false;
        bool c59_left = false;
        XrTime c59_one_told_from = 0;
        XrTime c59_one_told_to = 0;
        XrTime c59_exit_told = 0;
        std::size_t c59_exit_mark = 0;
        int c59_limited_frames = 0;
        int c59_app_skipped = 0; // DCS Control (0073)
        double c59_presenter_gap_ms = 0.0;
        double c59_stall_end_ms = 0.0;
        std::size_t c59_from_mark = 0;
        // dcs-cadence-slots_*: the told times of its two stretches.
        std::array<std::pair<XrTime, XrTime>, 2> slots_told{};
        if (g_cadence_exit_mode || g_cadence_jitter_shape) {
            g_simulated_render_us = 0;
            // In 2X's shape first (the session starts inline, at one period).
            for (int index = 0; sequence_succeeded && index < 150; ++index) {
                sequence_succeeded = run_frame(true);
            }
            // DCS Control (0138): the 2X variants never go to 1X.
            const auto one_until = std::chrono::steady_clock::now() +
                std::chrono::seconds(g_cadence_two_mode ? 0 : 12);
            while (sequence_succeeded &&
                   pending.predictedDisplayPeriod != kFakeDisplayPeriod &&
                   std::chrono::steady_clock::now() < one_until) {
                sequence_succeeded = run_frame(true);
            }
            c59_one_seen = pending.predictedDisplayPeriod == kFakeDisplayPeriod;
            g_cadence_one_light = c59_one_seen; // DCS Control (0073)
            c59_from_mark = scene_mark();
            g_cadence_time_ends = true;
        }
        if (g_cadence_exit_mode && c59_one_seen) {
            // Two seconds at 1X; real frames from its tenth are judged.
            int one_frames = 0;
            const auto one_held =
                std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (sequence_succeeded && std::chrono::steady_clock::now() < one_held) {
                sequence_succeeded = run_frame(true);
                if (++one_frames == 10) {
                    c59_one_told_from = pending.predictedDisplayTime;
                }
                c59_one_held = c59_one_held &&
                    pending.predictedDisplayPeriod == kFakeDisplayPeriod;
            }
            c59_one_told_to = pending.predictedDisplayTime;
            // Left on missed slots, as R110's exits were, the application's
            // load unchanged: two primes held 60 ms (XRFG_TEST_SLOW_PRIME),
            // 150 ms apart - two episodes - until 1X is left; then a second
            // at 2.
            if (HANDLE event = CreateEventW(nullptr, FALSE, FALSE,
                    (L"XRFG_TEST_SLOW_PRIME_" + std::to_wstring(GetCurrentProcessId())).c_str());
                event != nullptr) {
                g_cadence_time_ends = false; // the held primes' own
                for (int index = 0; sequence_succeeded && index < 300 &&
                     pending.predictedDisplayPeriod == kFakeDisplayPeriod;
                     ++index) {
                    if (index == 0 || index == 15) {
                        SetEvent(event);
                    }
                    sequence_succeeded = run_frame(true);
                }
                g_cadence_time_ends = true;
                CloseHandle(event);
            }
            c59_left = pending.predictedDisplayPeriod == kFakeDisplayPeriod * 2;
            g_cadence_one_light = false; // 0073: 2 again, as before
            c59_exit_told = pending.predictedDisplayTime;
            c59_exit_mark = scene_mark();
            for (int index = 0; sequence_succeeded && index < 100; ++index) {
                sequence_succeeded = run_frame(true);
            }
        }
        if (g_cadence_jitter_mode && c59_one_seen) {
            // The application's own limiter at the display's rate, from the
            // moment 1X is entered: each frame's xrEndFrame entered 0.75-1.75
            // ms after a grid point (its hand-over a millisecond later: the
            // layer's capture on WARP), its render 0.5-2 ms, both varying
            // frame to frame; the time it takes between xrBeginFrame and
            // xrEndFrame beyond the render is learned as it goes. For a
            // second and a half: the fake measures the application's GPU by
            // its bracket alone, which runs from one release to the next
            // xrEndFrame and so takes in the limiter's wait - work enough to
            // leave 1X once its first second (nothing judged) is over, which
            // is all this needs.
            std::uint32_t lcg = 0x5EED0059U;
            const auto draw = [&](int low, int high) {
                lcg = lcg * 1664525U + 1013904223U;
                return low + static_cast<int>((lcg >> 8) %
                    static_cast<std::uint32_t>(high - low + 1));
            };
            std::int64_t overhead_ns = 1'000'000;
            std::int64_t last_index = 0;
            const auto limited_until =
                std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
            while (sequence_succeeded && std::chrono::steady_clock::now() < limited_until) {
                const int render_us = draw(500, 2'000);
                const std::int64_t offset_ns = draw(750, 1'750) * 1000LL;
                const std::int64_t origin = g_grid_origin_ns.load(std::memory_order_acquire);
                const std::int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                // The grid point after the last one, as a limiter at the
                // display's rate keeps it; a later one only where the frame
                // cannot be there (a frame the application missed).
                // The first frame comes a grid point later than the hold
                // would have it: the presenter has a slot with nothing
                // queued, as DCS's after a long frame, and from then on every
                // frame reaches its slot after the slot's wait returned.
                const std::int64_t earliest_end = now_ns + render_us * 1000LL - offset_ns;
                const std::int64_t index = std::max(last_index + 1,
                    (earliest_end - origin + kFakeDisplayPeriod - 1) / kFakeDisplayPeriod +
                        (last_index == 0 ? 1 : 0));
                // DCS Control (0073): a grid point the test application
                // itself could not make (its own frame over the period: on
                // WARP its queue wait alone is 5.8-6.5 ms of the 10): the
                // slot is the application's miss, reported so the flight
                // log's count is judged against it.
                if (last_index != 0 && index > last_index + 1) {
                    c59_app_skipped += static_cast<int>(index - last_index - 1);
                }
                last_index = index;
                const std::int64_t end_target = origin + index * kFakeDisplayPeriod + offset_ns;
                g_begin_not_before_ns = end_target - render_us * 1000LL - overhead_ns;
                g_simulated_render_us = render_us;
                sequence_succeeded = sequence_succeeded && run_frame(true);
                const std::int64_t error =
                    g_last_end_entered_ns.load(std::memory_order_acquire) - end_target;
                overhead_ns = std::clamp<std::int64_t>(overhead_ns + error / 2, 0, 4'000'000);
                ++c59_limited_frames;
            }
            g_begin_not_before_ns = 0;
            g_simulated_render_us = 0;
        }
        if (g_cadence_stall_mode && (c59_one_seen || g_cadence_two_mode)) { // 0138
            // A second at 1X, then R110's 210 ms: one prime held 150 ms
            // inside the synthesizer (XRFG_TEST_SLOW_PRIME), then a second
            // more. The presenter's submissions are timed throughout.
            // DCS Control (0135): _left the work made heavy instead, and
            // frames until 1X is left (three seconds at most): the layer
            // holds the prime of the frame that decided.
            const auto one_until =
                std::chrono::steady_clock::now() + std::chrono::seconds(1);
            while (sequence_succeeded && std::chrono::steady_clock::now() < one_until) {
                sequence_succeeded = run_frame(true);
            }
            c59_limited_held = pending.predictedDisplayPeriod ==
                (g_cadence_two_mode ? kFakeDisplayPeriod * 2 : kFakeDisplayPeriod); // 0138
            std::size_t presenter_from = 0;
            {
                std::scoped_lock lock(g_presenter_end_mutex);
                presenter_from = g_presenter_end_times.size();
            }
            for (std::size_t kind = 0; g_cadence_slots_mode && kind < slots_told.size(); ++kind) {
                slots_told[kind].first = pending.predictedDisplayTime;
                for (int index = 0; sequence_succeeded && index < 150; ++index) {
                    if (index % 50 == 5) {
                        g_repeat_prediction = kind == 0;
                        g_presenter_end_late_ms = kind == 0 ? 0 : 12;
                    }
                    sequence_succeeded = run_frame(true);
                }
                slots_told[kind].second = pending.predictedDisplayTime;
            }
            if (g_cadence_kept_mode) {
                const auto request = reinterpret_cast<int (*)(int, int, int, int, int)>(
                    GetProcAddress(module, "OFXR_EmbeddedRequestV1"));
                for (int round = 0; sequence_succeeded && round < 3; ++round) {
                    for (int index = 0; sequence_succeeded && index < 60; ++index) {
                        sequence_succeeded = run_frame(true);
                    }
                    sequence_succeeded = sequence_succeeded && request != nullptr &&
                        request(1, 0, 1, round % 2 == 0 ? 1 : 2, 0) != 0;
                    g_begin_held_from_ns = (std::chrono::steady_clock::now().time_since_epoch() +
                        std::chrono::milliseconds(65)) / std::chrono::nanoseconds(1);
                    g_simulated_render_us = 90'000;
                    sequence_succeeded = sequence_succeeded && run_frame(true);
                    g_simulated_render_us = 0;
                }
            }
            // DCS Control (0138): the 2X variants hold a pair, not a prime.
            if (HANDLE event = g_cadence_slots_mode || g_cadence_kept_mode
                    ? nullptr
                    : CreateEventW(nullptr, FALSE, FALSE,
                    ((g_cadence_two_mode ? L"XRFG_TEST_SLOW_PAIR_" : L"XRFG_TEST_SLOW_PRIME_") +
                     std::to_wstring(GetCurrentProcessId())).c_str());
                event != nullptr) {
                const double longest_before = g_cadence_longest_end_ms;
                g_cadence_longest_end_ms = 0.0;
                if (!g_cadence_stall_left_mode) {
                    if (!g_cadence_two_mode || g_cadence_two_stall_mode) {
                        SetEvent(event);
                    }
                    for (int index = 0; sequence_succeeded && index < 2; ++index) {
                        sequence_succeeded = run_frame(true);
                    }
                } else if (HANDLE heavy = CreateEventW(nullptr, TRUE, FALSE,
                               (L"XRFG_TEST_CADENCE_WORK_" +
                                std::to_wstring(GetCurrentProcessId())).c_str());
                           heavy != nullptr) {
                    SetEvent(heavy);
                    const auto left_until =
                        std::chrono::steady_clock::now() + std::chrono::seconds(3);
                    while (sequence_succeeded &&
                           pending.predictedDisplayPeriod == kFakeDisplayPeriod &&
                           std::chrono::steady_clock::now() < left_until) {
                        sequence_succeeded = run_frame(true);
                    }
                    for (int index = 0; sequence_succeeded && index < 2; ++index) {
                        sequence_succeeded = run_frame(true);
                    }
                    c59_left = pending.predictedDisplayPeriod == kFakeDisplayPeriod * 2;
                    g_cadence_one_light = false; // 2 again, as dcs-cadence-exit
                    CloseHandle(heavy); // the layer keeps its own
                }
                c59_stall_end_ms = g_cadence_longest_end_ms;
                g_cadence_longest_end_ms = longest_before;
                CloseHandle(event);
            }
            const auto after_until =
                std::chrono::steady_clock::now() + std::chrono::seconds(1);
            while (sequence_succeeded && std::chrono::steady_clock::now() < after_until) {
                sequence_succeeded = run_frame(true);
            }
            {
                std::scoped_lock lock(g_presenter_end_mutex);
                for (std::size_t index = presenter_from + 1;
                     index < g_presenter_end_times.size(); ++index) {
                    c59_presenter_gap_ms = std::max(c59_presenter_gap_ms,
                        std::chrono::duration<double, std::milli>(
                            g_presenter_end_times[index] -
                            g_presenter_end_times[index - 1]).count());
                }
            }
        }
        // dcs-cadence-idle (DCS Control, 0060): a second at 1X, then the
        // application idle for 400 ms; the presenter's submissions to the
        // runtime from its last xrEndFrame on are counted.
        bool c60_idle_at_one = false;
        std::size_t c60_after_cutoff = 0;
        std::size_t c60_before_cutoff = 0;
        double c60_last_after_ms = 0.0;
        if (g_cadence_idle_mode && c59_one_seen) {
            const auto one_until =
                std::chrono::steady_clock::now() + std::chrono::seconds(1);
            while (sequence_succeeded && std::chrono::steady_clock::now() < one_until) {
                sequence_succeeded = run_frame(true);
            }
            c60_idle_at_one = pending.predictedDisplayPeriod == kFakeDisplayPeriod;
            const std::int64_t last_return =
                g_last_end_returned_ns.load(std::memory_order_acquire);
            precise_sleep(std::chrono::milliseconds(400));
            // DCS Control (0061): idle past max(two periods, 150 ms).
            const auto cutoff = std::chrono::steady_clock::time_point(
                std::chrono::nanoseconds(last_return +
                    std::max<std::int64_t>(2 * kFakeDisplayPeriod, 150'000'000) + 3'000'000));
            const auto from = std::chrono::steady_clock::time_point(
                std::chrono::nanoseconds(last_return));
            std::scoped_lock lock(g_presenter_end_mutex);
            for (const auto& at : g_presenter_end_times) {
                if (at > cutoff) {
                    ++c60_after_cutoff;
                    c60_last_after_ms = std::chrono::duration<double, std::milli>(at - from).count();
                } else if (at > from) {
                    ++c60_before_cutoff;
                }
            }
        }
        // DCS Control (0061): see g_cadence_61_mode.
        bool c61_at_one = false;
        bool c61_left = false;
        bool c61_reentered = false;
        bool c61_one_kept = false;
        double c61_pause_gap_ms = 0.0;
        std::size_t c61_pause_slots = 0;
        if (g_cadence_61_mode && c59_one_seen) {
            const auto run_for = [&](std::chrono::milliseconds span) {
                const auto until = std::chrono::steady_clock::now() + span;
                while (sequence_succeeded && std::chrono::steady_clock::now() < until) {
                    sequence_succeeded = run_frame(true);
                }
            };
            // The pause two seconds in: past 1X's first second (nothing judged)
            // with its half-second work window full, as a stall in flight is -
            // the stalled frame alone is not its p90 then.
            run_for(std::chrono::seconds(g_cadence_pause_mode ? 2 : 1));
            c61_at_one = pending.predictedDisplayPeriod == kFakeDisplayPeriod;
            if (g_cadence_reidle_mode) {
                // Idle past the scene-change gap: 1X is left at the next frame.
                precise_sleep(std::chrono::milliseconds(1200));
                for (int index = 0; sequence_succeeded && index < 300 &&
                     pending.predictedDisplayPeriod == kFakeDisplayPeriod;
                     ++index) {
                    sequence_succeeded = run_frame(true);
                }
                c61_left = pending.predictedDisplayPeriod == kFakeDisplayPeriod * 2;
                // 1X again: one_spacing (15 s) after it was left, at most.
                const auto one_until =
                    std::chrono::steady_clock::now() + std::chrono::seconds(22);
                while (sequence_succeeded &&
                       pending.predictedDisplayPeriod != kFakeDisplayPeriod &&
                       std::chrono::steady_clock::now() < one_until) {
                    sequence_succeeded = run_frame(true);
                }
                c61_reentered =
                    c61_left && pending.predictedDisplayPeriod == kFakeDisplayPeriod;
                if (c61_reentered) {
                    run_for(std::chrono::seconds(1));
                    precise_sleep(std::chrono::milliseconds(400));
                }
            } else if (g_cadence_pause_mode) {
                // R113's stall: 95 ms with no xrEndFrame in progress.
                std::size_t presenter_from = 0;
                {
                    std::scoped_lock lock(g_presenter_end_mutex);
                    presenter_from = g_presenter_end_times.size();
                }
                const auto pause_from = std::chrono::steady_clock::now();
                precise_sleep(std::chrono::milliseconds(95));
                const auto pause_to = std::chrono::steady_clock::now();
                run_for(std::chrono::seconds(1));
                c61_one_kept = pending.predictedDisplayPeriod == kFakeDisplayPeriod;
                std::scoped_lock lock(g_presenter_end_mutex);
                for (std::size_t index = presenter_from; index < g_presenter_end_times.size();
                     ++index) {
                    const auto at = g_presenter_end_times[index];
                    c61_pause_slots += at > pause_from && at <= pause_to ? 1U : 0U;
                    if (index > presenter_from) {
                        c61_pause_gap_ms = std::max(c61_pause_gap_ms,
                            std::chrono::duration<double, std::milli>(
                                at - g_presenter_end_times[index - 1]).count());
                    }
                }
            }
            // dcs-cadence-close: the session ends from here (below).
        }
        const std::size_t c59_to_mark = scene_mark();
        g_cadence_time_ends = false;
        if (g_cadence_jitter_shape || g_cadence_exit_mode || g_scenes_mode || // 0134, 0136
            (g_two_layer_mode && g_persistent_wait_thread)) {
            sequence_succeeded = sequence_succeeded && wait_for_queue_idle();
            g_persistent_wait_thread.reset();
        }
        // dcs-deep-hold (0050): steady, then 5 ms late every 50th frame,
        // then the space and the swapchain destroyed right after a frame
        // went in. The display times where the phases start go to stdout,
        // for layer_pipelined_deep_hold.cmake to find in the flight log
        // (projection_mapping's a).
        std::size_t deep_hold_destroy_from = 0;
        std::size_t deep_hold_steady_from = 0; // DCS Control (0291)
        std::size_t hold_panel_hidden_from = 0;
        int hold_panel_caught = 0;
        bool deep_hold_swapchain_destroyed = false;
        // dcs-release-offset (0081): see g_release_offset_mode.
        if (g_release_offset_mode) {
            char shape[512]{};
            const DWORD shape_length = GetEnvironmentVariableA(
                "XRFG_TEST_RELEASE_OFFSET_SHAPE", shape, sizeof(shape));
            sequence_succeeded = sequence_succeeded && shape_length > 0 &&
                shape_length < sizeof(shape);
            int phase_index = 0;
            for (const char* cursor = shape; sequence_succeeded && *cursor != 0;) {
                char* after = nullptr;
                const long render_us = std::strtol(cursor, &after, 10);
                if (after == cursor || *after != ':') {
                    sequence_succeeded = false;
                    break;
                }
                cursor = after + 1;
                const long frames = std::strtol(cursor, &after, 10);
                if (after == cursor || frames <= 0 || render_us < 0) {
                    sequence_succeeded = false;
                    break;
                }
                cursor = (*after == ';' || *after == '/') ? after + 1 : after;
                std::cout << "RELEASE_OFFSET_PHASE" << phase_index++ << "_FROM="
                          << pending.predictedDisplayTime << '\n';
                g_simulated_render_us = static_cast<int>(render_us);
                for (long index = 0; sequence_succeeded && index < frames; ++index) {
                    sequence_succeeded = run_frame(true);
                }
            }
            std::cout << "RELEASE_OFFSET_END=" << pending.predictedDisplayTime << '\n';
            g_simulated_render_us = 0;
            // The session's end submits no layers; checked up to here.
            std::scoped_lock lock(g_end_records_mutex);
            deep_hold_destroy_from = g_end_records.size();
        }
        // DCS Control (0288): XRFG_TEST_LIVE_FLOW=1: the flow resolution
        // changed twice in flight, each rebuilding the synthesizer in the
        // xrEndFrame that takes it in. Over the first one the runtime holds
        // the presenter for longer than the application waits for it (500 ms,
        // GenerationStall), so a pair queued before the rebuild goes out
        // behind it. The queue the runtime reads through (the layer's own,
        // XRFG_TEST_OWN_BINDING_QUEUE, as in DCS) has to finish its work all
        // the same.
        if (g_deep_hold_mode && GetEnvironmentVariableA("XRFG_TEST_LIVE_FLOW", nullptr, 0) != 0) {
            const auto snapshot = reinterpret_cast<int (*)(OFXR_ControlSnapshotV1*)>(
                GetProcAddress(module, "OFXR_GetControlSnapshotV1"));
            OFXR_ControlSnapshotV1 before{};
            OFXR_ControlSnapshotV1 now{};
            g_simulated_render_us = 12'000;
            int frames = 0;
            const auto run = [&](int count) {
                for (int index = 0; sequence_succeeded && index < count; ++index, ++frames) {
                    sequence_succeeded = run_frame(true);
                }
            };
            run(200);
            sequence_succeeded = sequence_succeeded && snapshot != nullptr && snapshot(&before) != 0;
            g_presenter_stall_ms = 1500;
            for (const char* scale : {"75", "50"}) {
                sequence_succeeded = sequence_succeeded && set_live_key("nvidia_input_scale", scale);
                run(150);
                ComPtr<ID3D12Fence> drained;
                sequence_succeeded = sequence_succeeded && g_runtime_queue != nullptr &&
                    SUCCEEDED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(drained.GetAddressOf()))) &&
                    SUCCEEDED(g_runtime_queue->Signal(drained.Get(), 1));
                for (int waited = 0; sequence_succeeded && drained->GetCompletedValue() < 1; waited += 5) {
                    if (waited >= 3000) {
                        std::cerr << "live flow: the runtime's queue stands still\n";
                        sequence_succeeded = false;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }
            sequence_succeeded = sequence_succeeded && snapshot(&now) != 0;
            std::cout << "LIVE_FLOW frames=" << frames << " revisions=" << now.revision - before.revision << '\n';
            if (!sequence_succeeded || now.revision != before.revision + 2 || now.pending != 0 || now.errors != 0) {
                std::cerr << "live flow: the application stood still at frame " << frames << " of 500, revisions "
                          << now.revision - before.revision << '\n';
                sequence_succeeded = false;
            }
        }
        // XRFG_TEST_STALL_ONE_FRAME=1 (g_stall_next_repeat): the one frame that
        // waited in vain goes to the runtime as it is, the next one alone, and
        // from then on there are pairs again: no second without generation.
        if (g_deep_hold_mode && GetEnvironmentVariableA("XRFG_TEST_STALL_ONE_FRAME", nullptr, 0) != 0) {
            const auto run = [&](int count, int render_us) {
                g_simulated_render_us = render_us;
                for (int index = 0; sequence_succeeded && index < count; ++index) {
                    sequence_succeeded = run_frame(true);
                }
            };
            run(200, 12'000);
            const std::size_t from = scene_mark();
            g_stall_next_repeat = true;
            // The hold shows a frame again when the next one comes late. An
            // earlier hold leaves a slot to spare, so each try comes later.
            for (int late_us = 22'000; g_stall_next_repeat && late_us <= 62'000; late_us += 5'000) {
                run(1, late_us);
                run(10, 12'000);
            }
            run(60, 12'000);
            std::size_t passed_through = 0;
            std::size_t synthetics = 0;
            {
                // The session's end submits no layers; checked up to here.
                std::scoped_lock lock(g_end_records_mutex);
                deep_hold_destroy_from = g_end_records.size();
                for (std::size_t index = from; index < g_end_records.size(); ++index) {
                    const SubmittedTarget target = g_end_records[index].target;
                    passed_through += target == SubmittedTarget::original ? 1U : 0U;
                    synthetics = target == SubmittedTarget::original ? 0U
                        : synthetics + (target == SubmittedTarget::synthetic ? 1U : 0U);
                }
            }
            std::cout << "STALL_ONE_FRAME passed through " << passed_through << ", then synthetics " << synthetics << '\n';
            if (g_stall_next_repeat || passed_through != 1 || synthetics < 50) {
                std::cerr << "one stalled frame: " << passed_through << " frames passed through, expected 1; then "
                          << synthetics << " synthetics in 60 frames or more\n";
                sequence_succeeded = false;
            }
        } else if (g_deep_hold_mode && !g_release_offset_mode) {
            // The late frames go past the slack the steady ones leave by a
            // few ms, as DCS's +5 ms do past its ~2 ms at 90 Hz. Here the
            // steady frame leaves ~6.5 ms (a steady frame heavy enough to
            // leave 2 ms has the test machine's GPU bracket near two
            // periods, and adaptive control's work rule then moves 2X to 3X
            // by itself), so they are 10 ms late.
            constexpr int kSteadyUs = 12'000;
            constexpr int kLateUs = 10'000;
            g_simulated_render_us = kSteadyUs;
            // 0291: on the bridge the stretch that matters comes after these.
            for (int index = 0; sequence_succeeded && index < (g_hold_panel_bridge ? 160 : 300); ++index) {
                if (index == 150) {
                    std::cout << "DEEP_HOLD_STEADY_FROM=" << pending.predictedDisplayTime << '\n';
                    std::scoped_lock lock(g_end_records_mutex);
                    deep_hold_steady_from = g_end_records.size(); // 0291
                }
                sequence_succeeded = run_frame(true);
            }
            std::cout << "DEEP_HOLD_LATE_FROM=" << pending.predictedDisplayTime << '\n';
            // The cases with every 60th frame refused want four of those: nine
            // in 560 frames.
            const int late_frames = g_hold_panel_bridge ? 150 : g_two_layer_refuse ? 200 : 500;
            for (int index = 0; sequence_succeeded && index < late_frames; ++index) {
                g_simulated_render_us = index % 50 == 25 ? kSteadyUs + kLateUs : kSteadyUs;
                sequence_succeeded = run_frame(true);
            }
            g_simulated_render_us = kSteadyUs;
            std::cout << "DEEP_HOLD_LATE_TO=" << pending.predictedDisplayTime << '\n';
            // DCS Control (0291): on the bridge, a panel the application hides
            // for some frames and goes on painting: its releases are left
            // uncopied (0006) until a frame names it again.
            if (g_hold_panel_bridge) {
                const auto run = [&](int count) {
                    for (int index = 0; sequence_succeeded && index < count; ++index) {
                        sequence_succeeded = run_frame(true);
                    }
                };
                {
                    std::scoped_lock lock(g_end_records_mutex);
                    hold_panel_hidden_from = g_end_records.size();
                }
                for (int cycle = 0; sequence_succeeded && cycle < 13; ++cycle) {
                    hold_panel_show = true;
                    hold_panel_renew = 1;
                    run(2);
                    // Hidden, and its GPU work long: the frame before it, with
                    // the panel, is shown again. The next frame releases the
                    // panel: while the runtime has that repeat, or (every third
                    // cycle) before one is chosen.
                    hold_panel_show = false;
                    hold_panel_renew = -1;
                    hold_panel_gate_closes = true;
                    run(1);
                    hold_panel_instead = [&, before = cycle % 3 == 2] {
                        bool released = !before || release_hold_panel();
                        g_hold_panel_inside.store(1);
                        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(60);
                        while (g_hold_panel_inside.load() == 1 && std::chrono::steady_clock::now() < until) {
                            std::this_thread::sleep_for(std::chrono::microseconds(200));
                        }
                        hold_panel_caught += g_hold_panel_inside.load() == 2 ? 1 : 0;
                        released = (before || release_hold_panel()) && released;
                        int armed = 1;
                        static_cast<void>(g_hold_panel_inside.compare_exchange_strong(armed, 0));
                        return SUCCEEDED(hold_panel_gate->Signal(hold_panel_gate_value)) && released;
                    };
                    run(1);
                    // Painted on while hidden (the last cycle past the 30
                    // frames after which the bridge skips it), then shown
                    // again as it is, one frame late.
                    hold_panel_renew = 1;
                    run(cycle == 12 ? 45 : 4);
                    hold_panel_show = true;
                    hold_panel_renew = -1;
                    run(3);
                    g_simulated_render_us = kSteadyUs + kLateUs;
                    run(1);
                    g_simulated_render_us = kSteadyUs;
                    run(3);
                }
                hold_panel_renew = 0;
            }
            if (g_hold_panel_gpu) { // DCS Control (0291)
                g_gpu_simulator = std::make_unique<GpuWorkSimulator>();
                sequence_succeeded = sequence_succeeded && g_gpu_simulator->initialize();
                // Every tenth frame's GPU work takes 30 ms and the frame after
                // it comes late: its slot is held while the panel's newest
                // image is still being drawn.
                for (int index = 0; sequence_succeeded && index < 200; ++index) {
                    g_late_gpu_ms = index % 10 == 4 ? 30 : 1;
                    g_simulated_render_us = index % 10 == 5 ? kSteadyUs + kLateUs : kSteadyUs;
                    sequence_succeeded = run_frame(true);
                }
                g_simulated_render_us = kSteadyUs;
                g_late_gpu_ms = 0;
                sequence_succeeded = wait_for_queue_idle() && sequence_succeeded;
                g_gpu_simulator.reset();
            }
            {
                std::scoped_lock lock(g_end_records_mutex);
                deep_hold_destroy_from = g_end_records.size();
            }
            // The space: destroyed right after a frame went in, then the
            // application goes on with another.
            sequence_succeeded = sequence_succeeded && destroy_space &&
                XR_SUCCEEDED(destroy_space(application_space));
            application_space = fake_handle<XrSpace>(0x405);
            projection.space = application_space;
            flight_quad.space = application_space; // 0291
            hold_panel_cylinder.space = application_space;
            hold_panel_cube.space = application_space;
            g_valid_composition_space.store(application_space, std::memory_order_release);
            for (int index = 0; sequence_succeeded && index < 60; ++index) {
                sequence_succeeded = run_frame(true);
            }
            // DCS Control (0291): the panel's swapchain: the same, and with
            // the hold while a repeat that names it is in xrEndFrame.
            if (hold_panel_swapchain != XR_NULL_HANDLE) {
                // At 2X, which adaptive control may have left by now.
                hold_panel_give_back = g_deep_hold_expected &&
                    pending.predictedDisplayPeriod == 2 * kFakeDisplayPeriod;
                sequence_succeeded = sequence_succeeded && (hold_panel_give_back ||
                    XR_SUCCEEDED(destroy_swapchain(std::exchange(hold_panel_swapchain, XR_NULL_HANDLE))));
                for (int index = 0; sequence_succeeded && index < 60; ++index) {
                    sequence_succeeded = run_frame(true);
                }
            }
            hold_panel_harvest(true); // DCS Control (0291)
            // The swapchain: the same, and nothing after it.
            g_swapchain_destroyed.store(false, std::memory_order_release);
            g_deep_hold_destroy_check.store(true, std::memory_order_release);
            deep_hold_swapchain_destroyed = sequence_succeeded &&
                XR_SUCCEEDED(destroy_swapchain(swapchain));
            sequence_succeeded = sequence_succeeded && deep_hold_swapchain_destroyed;
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            g_simulated_render_us = 0;
        }
        // DCS Control (0289): XRFG_TEST_LIVE_SWAPCHAINS=1 on two layers: the
        // overlay's swapchain made and given back, then both projection
        // swapchains replaced between two frames, each private one of the new
        // pair taking the runtime 80 ms again.
        if (g_async_arm_mode && g_live_swapchains && g_two_layer_mode) {
            const auto synthetics = [&] {
                std::scoped_lock lock(g_end_records_mutex);
                return std::count_if(g_end_records.begin(), g_end_records.end(), [](const EndFrameRecord& record) {
                    return record.target == SubmittedTarget::synthetic;
                });
            };
            const auto pairs_of = [&](int frames) {
                const auto before = synthetics();
                for (int index = 0; sequence_succeeded && index < frames; ++index) {
                    sequence_succeeded = run_frame(true);
                }
                return synthetics() - before;
            };
            const auto make = [&](std::uint32_t size, XrSwapchain& made) {
                XrSwapchainCreateInfo info = swapchain_info;
                info.width = size;
                info.height = size;
                std::array<XrSwapchainImageD3D12KHR, 3> images{};
                for (auto& image : images) {
                    image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR;
                }
                std::uint32_t count = 0;
                return XR_SUCCEEDED(create_swapchain(session, &info, &made)) &&
                    XR_SUCCEEDED(enumerate_images(made, 3, &count,
                        reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()))) && count == 3;
            };
            g_simulated_render_us = 12'000;
            const auto started = pairs_of(150);
            XrSwapchain overlay = XR_NULL_HANDLE;
            sequence_succeeded = sequence_succeeded && make(6, overlay);
            const auto beside = pairs_of(40);
            sequence_succeeded = sequence_succeeded && XR_SUCCEEDED(destroy_swapchain(overlay));
            const auto without = pairs_of(40);
            sequence_succeeded = sequence_succeeded && XR_SUCCEEDED(destroy_swapchain(swapchain)) &&
                XR_SUCCEEDED(destroy_swapchain(two_layer_focus)) &&
                make(4, swapchain) && make(8, two_layer_focus);
            const auto replaced = std::chrono::steady_clock::now();
            int frames = 0;
            while (sequence_succeeded && frames < 150 && pairs_of(1) == 0) {
                ++frames;
            }
            const auto back_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - replaced).count();
            const auto after = pairs_of(40);
            std::cout << "LIVE_SWAPCHAINS started=" << started << " beside-overlay=" << beside << " after-overlay="
                      << without << " replaced: first pair after " << frames << " frames, " << back_ms
                      << " ms, then " << after << " in 40 frames\n";
            if (started < 60 || beside < 30 || without < 30 || frames >= 150 || back_ms >= 1000 || after < 30) {
                std::cerr << "live swapchains: generation paused\n";
                sequence_succeeded = false;
            }
        }
        std::uint32_t arm_refused_left = 0;
        if (g_arm_refused_mode) {
            for (int index = 0; sequence_succeeded && index < 150; ++index) {
                sequence_succeeded = run_frame(true);
            }
            sequence_succeeded = sequence_succeeded && g_budget_live_privates.load() == 4;
            g_presenter_stall_end_ms = kPresenterStallMs;
            g_arm_refused_both = true;
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            while (sequence_succeeded && std::chrono::steady_clock::now() < until &&
                   (g_budget_refusals.load() == 0 || g_budget_live_privates.load() != 0)) {
                sequence_succeeded = run_frame(true);
            }
            arm_refused_left = g_budget_live_privates.load();
        } else
        // dcs-async-arm (0050): long enough for generation to start after
        // the slow arming, and to run for a while.
        if (g_async_arm_mode) {
            g_simulated_render_us = 12'000;
            for (int index = 0; sequence_succeeded && index < 200; ++index) {
                sequence_succeeded = run_frame(true);
            }
            g_simulated_render_us = 0;
            // The session's end submits no layers; checked up to here.
            std::scoped_lock lock(g_end_records_mutex);
            deep_hold_destroy_from = g_end_records.size();
        }
        if (!deep_hold_swapchain_destroyed) {
            sequence_succeeded = sequence_succeeded &&
                XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) &&
                capture_fresh_application_image() &&
                submit_frame(pending.predictedDisplayTime) &&
                wait_for_queue_idle();
        }

        const bool teardown_succeeded =
            XR_SUCCEEDED(end_session(session)) &&
            (deep_hold_swapchain_destroyed ||
             XR_SUCCEEDED(destroy_swapchain(swapchain))) &&
            // DCS Control (0285): XRFG_TEST_INSTANCE_ENDS_SESSION=1: the instance
            // is destroyed with its session, as OpenXR allows.
            (GetEnvironmentVariableA("XRFG_TEST_INSTANCE_ENDS_SESSION", nullptr, 0) != 0 ||
             XR_SUCCEEDED(destroy_session(session))) &&
            XR_SUCCEEDED(destroy_instance(instance));
        FreeLibrary(module);
        // 0285: no thread of the layer's keeps it in the process.
        if (GetEnvironmentVariableA("XRFG_TEST_LAYER_UNLOADS", nullptr, 0) != 0 &&
            GetModuleHandleA(argv[1]) != nullptr) {
            std::cerr << "the layer is still loaded after its last instance\n";
            return EXIT_FAILURE;
        }

        std::size_t synthetic_after = 0;
        std::size_t current_after = 0;
        {
            std::scoped_lock lock(g_end_records_mutex);
            for (std::size_t index = records_before_overlapping_frames;
                 index < g_end_records.size(); ++index) {
                if (g_end_records[index].target == SubmittedTarget::synthetic) {
                    ++synthetic_after;
                } else if (g_end_records[index].target ==
                           SubmittedTarget::current) {
                    ++current_after;
                }
            }
        }
        std::size_t synthetic_total = 0;
        {
            std::scoped_lock lock(g_end_records_mutex);
            for (const EndFrameRecord& record : g_end_records) {
                if (record.target == SubmittedTarget::synthetic) {
                    ++synthetic_total;
                }
            }
        }
        const std::uint32_t adopted =
            g_presenter_begun_application_waits.load(std::memory_order_relaxed);
        const std::uint32_t violations =
            g_waits_while_unbegun.load(std::memory_order_relaxed);
        const std::uint32_t off_thread =
            g_off_thread_frame_calls.load(std::memory_order_relaxed);
        bool valid = false;
        if (g_throughput_mode) {
            valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                violations == 0 &&
                adaptive_downshift_seen == g_throughput_expect_downshift;
            if (!valid) {
                std::cerr << "DCS throughput validation failed: sequence="
                          << sequence_succeeded << " teardown=" << teardown_succeeded
                          << " promoted=" << presenter_seen << " violations=" << violations
                          << " downshift=" << adaptive_downshift_seen << " expected="
                          << g_throughput_expect_downshift << " frames=" << throughput_frames
                          << " cpu=" << g_throughput_cpu_ms << " gpu=" << g_throughput_gpu_ms
                          << "\n  test-side p50/p90 ms (gpu submit, pre-begin, begin, join, cpu, swapchain, end):";
                for (std::size_t phase = 0; phase < 7; ++phase) {
                    std::vector<double> values;
                    for (const auto& frame : g_throughput_phases) values.push_back(frame[phase]);
                    std::sort(values.begin(), values.end());
                    if (!values.empty()) {
                        std::cerr << ' ' << values[values.size() / 2] << '/'
                               << values[values.size() * 9 / 10];
                    }
                }
                std::cerr << '\n';
                return EXIT_FAILURE;
            }
            {
                std::cout << "  test-side p50/p90 ms (gpu submit, pre-begin, begin, join, cpu, swapchain, end):";
                for (std::size_t phase = 0; phase < 7; ++phase) {
                    std::vector<double> values;
                    for (const auto& frame : g_throughput_phases) values.push_back(frame[phase]);
                    std::sort(values.begin(), values.end());
                    if (!values.empty()) {
                        std::cout << ' ' << values[values.size() / 2] << '/'
                               << values[values.size() * 9 / 10];
                    }
                }
                std::cout << '\n';
            }
            std::cout << "OpenXR DCS throughput test passed: CPU " << g_throughput_cpu_ms
                      << " ms, GPU " << g_throughput_gpu_ms << " ms per frame, "
                      << (adaptive_downshift_seen ? "3X -> 2X" : "held 3X") << " after "
                      << throughput_frames << " frames\n";
            return EXIT_SUCCESS;
        }
        if (g_arm_refused_mode) {
            const std::uint32_t refusals = g_budget_refusals.load();
            valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                violations == 0 && refusals != 0 && arm_refused_left == 0;
            (valid ? std::cout : std::cerr)
                << "OpenXR DCS refused arming test " << (valid ? "passed" : "failed")
                << ": sequence=" << sequence_succeeded << " teardown=" << teardown_succeeded
                << " promoted=" << presenter_seen << " violations=" << violations
                << " refusals=" << refusals << ", private swapchains still held in the session "
                << arm_refused_left << '\n';
            return valid ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if (g_deep_hold_mode || g_async_arm_mode) {
            // DCS Control (0050): from the presenter on, no submission
            // empty (up to the swapchain's destruction, after which the
            // shutdown may end frames with nothing); every real frame shown
            // again in a row (the 2X hold's re-presented slot) still names a
            // private image no capture has taken since.
            std::size_t empty = 0;
            std::size_t repeats = 0;
            std::size_t repeat_overwritten = 0;
            std::size_t panel_repeats = 0; // DCS Control (0291)
            std::size_t panel_lost = 0;
            std::size_t panel_back = 0;
            std::size_t first_empty = 0;
            {
                std::scoped_lock lock(g_end_records_mutex);
                const std::size_t until = deep_hold_destroy_from != 0
                    ? deep_hold_destroy_from
                    : g_end_records.size();
                const EndFrameRecord* previous_current = nullptr;
                for (std::size_t index = records_before_overlapping_frames;
                     index < g_end_records.size(); ++index) {
                    const EndFrameRecord& record = g_end_records[index];
                    if (index < until && record.layer_count == 0) {
                        if (empty == 0) {
                            first_empty = index - records_before_overlapping_frames;
                        }
                        ++empty;
                    }
                    if (record.target != SubmittedTarget::current) {
                        continue;
                    }
                    if (previous_current != nullptr &&
                        previous_current->poses[0].position.x ==
                            record.poses[0].position.x &&
                        previous_current->current_named == record.current_named) {
                        ++repeats;
                        panel_repeats += index >= deep_hold_steady_from && // 0291: not the seed's, nor one before the
                                (!hold_panel_refused() || record.presenter_submission > 400U) && // refusals start
                                record.panel_layer_count != 0 ? 1U : 0U;
                        panel_back += hold_panel_hidden_from != 0 && index >= hold_panel_hidden_from &&
                                record.panel_layer_count != 0 ? 1U : 0U;
                        panel_lost += record.panel_layer_count != previous_current->panel_layer_count ? 1U : 0U;
                        if (previous_current->current_named_acquires !=
                            record.current_named_acquires) {
                            ++repeat_overwritten;
                        }
                    } else {
                        previous_current = &record;
                    }
                }
            }
            const bool arm_bound_kept = !g_async_arm_mode || g_live_swapchains || // 0289: judged above
                (g_async_arm_expected ? g_longest_end_frame_ms <= 20.0
                                      : g_longest_end_frame_ms >= 80.0);
            valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                violations == 0 && g_submission_after_destroy.load() == 0 &&
                empty == 0 && repeat_overwritten == 0 && synthetic_total > 0 &&
                panel_lost == 0 && g_hold_panel_unordered.load() == 0 && // 0291
                (g_hold_panel == XR_TYPE_UNKNOWN || (panel_repeats > 0) == g_deep_hold_expected) &&
                (!g_hold_panel_gpu || !g_deep_hold_expected || g_hold_panel_checked.load() > 0) &&
                g_hold_panel_stale[kPanelRepeat].load() == 0 && g_hold_panel_stale[kPanelLeaving].load() == 0 &&
                (!g_hold_panel_passthrough ||
                 (g_passthrough_short.load() == 0 && g_passthrough_whole.load() >= 100 &&
                  g_hold_panel_old.load() * 10 < g_passthrough_whole.load())) &&
                (!g_hold_panel_bridge || !g_deep_hold_expected ||
                 (hold_panel_caught >= 3 && panel_back >= 10 && g_hold_panel_reads[kPanelLeaving].load() >= 3)) &&
                arm_bound_kept &&
                (!g_deep_hold_mode || !g_deep_hold_expected ||
                 g_release_offset_mode || repeats > 0); // 0081
            std::ostringstream summary;
            summary << "sequence=" << sequence_succeeded << " teardown=" << teardown_succeeded
                    << " promoted=" << presenter_seen << " violations=" << violations
                    << " after-destroy=" << g_submission_after_destroy.load()
                    << " empty=" << empty << " (first " << first_empty << ")"
                    << " repeats=" << repeats
                    << " repeat-overwritten=" << repeat_overwritten
                    << " panel-repeats=" << panel_repeats << " (panel lost " << panel_lost // 0291
                    << ", before its GPU work " << g_hold_panel_unordered.load() << " of "
                    << g_hold_panel_checked.load() << ')';
            if (g_hold_panel_bridge) { // DCS Control (0291)
                summary << " panel images not the application's: queued " << g_hold_panel_stale[kPanelQueued].load()
                        << " of " << g_hold_panel_reads[kPanelQueued].load() << ", repeats "
                        << g_hold_panel_stale[kPanelRepeat].load() << " of " << g_hold_panel_reads[kPanelRepeat].load()
                        << ", released beside a repeat " << g_hold_panel_stale[kPanelLeaving].load() << " of "
                        << g_hold_panel_reads[kPanelLeaving].load() << " (" << hold_panel_caught
                        << " caught); repeats from hiding it on " << panel_back;
            }
            if (g_hold_panel_passthrough) {
                summary << "; frames with passthrough " << g_passthrough_whole.load() << " whole, "
                        << g_passthrough_short.load() << " without the cockpit or the panel, "
                        << g_hold_panel_old.load() << " with an old panel";
            }
            summary << " synthetics=" << synthetic_total
                    << " longest-end-frame-ms=" << g_longest_end_frame_ms
                    << " (frame " << g_longest_end_frame_at << " of "
                    << g_end_frames_timed << ")";
            if (!valid) {
                std::cerr << (g_deep_hold_mode ? "DCS deep hold" : "DCS async arm")
                          << " validation failed: " << summary.str() << '\n';
                return EXIT_FAILURE;
            }
            std::cout << (g_deep_hold_mode ? "OpenXR DCS deep hold test passed: "
                                           : "OpenXR DCS async arm test passed: ")
                      << summary.str() << '\n';
            return EXIT_SUCCESS;
        }
        if (g_cadence_exit_mode || g_cadence_jitter_shape) {
            // DCS Control (0059): see g_cadence_exit_mode,
            // g_cadence_jitter_mode and g_cadence_stall_mode. The flight log
            // is checked by layer_adaptive_cadence_59.cmake.
            std::vector<EndFrameRecord> records;
            {
                std::scoped_lock lock(g_end_records_mutex);
                records = g_end_records;
            }
            std::vector<std::pair<float, XrTime>> told;
            {
                std::scoped_lock lock(g_told_mutex);
                told = g_told_by_pose;
            }
            const auto told_for = [&](float pose_x) -> XrTime {
                for (const auto& [pose, time] : told) {
                    if (pose == pose_x) {
                        return time;
                    }
                }
                return -1;
            };
            std::size_t one_judged = 0;
            std::size_t one_off = 0;
            std::size_t exit_judged = 0;
            std::size_t exit_off = 0;
            std::size_t exit_repeats = 0;
            std::size_t exit_synthetics = 0;
            std::size_t exit_reals = 0;
            std::size_t empty = 0;
            std::array<std::size_t, 2> slots_judged{};
            std::array<std::size_t, 2> slots_off{};
            float previous_pose = std::numeric_limits<float>::quiet_NaN();
            std::ostringstream exit_residuals;
            for (std::size_t index = records_before_overlapping_frames;
                 index < records.size(); ++index) {
                const EndFrameRecord& record = records[index];
                // From 1X on, in the stretches the mode runs.
                empty += record.layer_count == 0 && index >= c59_from_mark &&
                        index < c59_to_mark
                    ? 1U
                    : 0U;
                const bool after_exit = c59_exit_mark != 0 && index >= c59_exit_mark;
                if (record.target == SubmittedTarget::synthetic) {
                    exit_synthetics += after_exit && exit_reals < 2 ? 1U : 0U;
                    continue;
                }
                if (record.target != SubmittedTarget::current) {
                    continue;
                }
                if (record.poses[0].position.x == previous_pose) {
                    exit_repeats += after_exit && index < c59_exit_mark + 40 ? 1U : 0U;
                    continue;
                }
                previous_pose = record.poses[0].position.x;
                const XrTime time = told_for(record.poses[0].position.x);
                if (time < 0) {
                    continue;
                }
                const XrDuration residual = record.display_time - time;
                const bool off = (residual < 0 ? -residual : residual) * 4 >=
                    kFakeDisplayPeriod * 3;
                for (std::size_t kind = 0; kind < slots_told.size(); ++kind) {
                    if (time >= slots_told[kind].first && time < slots_told[kind].second) {
                        ++slots_judged[kind];
                        slots_off[kind] += off ? 1U : 0U;
                    }
                }
                if (c59_one_told_from != 0 && time >= c59_one_told_from &&
                    time < c59_one_told_to) {
                    ++one_judged;
                    one_off += off ? 1U : 0U;
                }
                if (c59_exit_told != 0 && time >= c59_exit_told) {
                    ++exit_judged;
                    exit_off += off ? 1U : 0U;
                    if (++exit_reals <= 12) {
                        exit_residuals << ' ' << residual / 100'000;
                    }
                }
            }
            std::ostringstream summary;
            if (g_cadence_exit_mode) {
                valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                    violations == 0 && empty == 0 && c59_one_seen && c59_one_held &&
                    c59_left && one_judged >= 100 && one_off == 0 &&
                    exit_judged >= 60 && exit_off <= 2 && exit_synthetics >= 1 &&
                    exit_repeats <= 2 && g_cadence_longest_end_ms < 50.0;
                summary << "1X entered " << c59_one_seen << " held " << c59_one_held
                        << " left " << c59_left << "; at 1X " << one_off << " of "
                        << one_judged << " real frames off their told time; after the exit "
                        << exit_off << " of " << exit_judged << " (first residuals, 0.1 ms:"
                        << exit_residuals.str() << "), synthetics before its second real frame "
                        << exit_synthetics << ", re-presented " << exit_repeats
                        << ", empty " << empty << ", longest xrEndFrame from 1X on "
                        << g_cadence_longest_end_ms << " ms";
            } else if (g_cadence_jitter_mode) {
                valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                    violations == 0 && empty == 0 && c59_one_seen &&
                    c59_limited_frames >= 100 && g_cadence_longest_end_ms < 50.0;
                summary << "1X entered " << c59_one_seen << ", " << c59_limited_frames
                        << " frames at the limiter (application skipped " // 0073
                        << c59_app_skipped << "), empty " << empty
                        << ", longest xrEndFrame from 1X on " << g_cadence_longest_end_ms << " ms";
            } else if (g_cadence_kept_mode) {
                valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                    violations == 0 && empty == 0 && c59_limited_held && g_begins_held == 3;
                summary << "held at 2 " << c59_limited_held << "; " << g_begins_held
                        << " slots past their deadline as the flow setting changed, "
                        << empty << " of the submissions empty";
            } else if (g_cadence_slots_mode) {
                valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                    violations == 0 && empty == 0 &&
                    (c59_one_seen || g_cadence_two_mode) && c59_limited_held &&
                    slots_judged[0] >= 100 && slots_judged[1] >= 100 &&
                    // Three to five a time are queued already; 140 when one is lost.
                    slots_off[0] >= 1 && slots_off[0] <= 40 && slots_off[1] <= 40;
                summary << "1X entered " << c59_one_seen << " held " << c59_limited_held
                        << "; real frames off their told time: " << slots_off[0] << " of "
                        << slots_judged[0] << " over three refreshes predicted twice, "
                        << slots_off[1] << " of " << slots_judged[1]
                        << " over three late xrEndFrame, empty " << empty;
            } else if (g_cadence_idle_mode) {
                // DCS Control (0060): see g_cadence_idle_mode.
                valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                    violations == 0 && empty == 0 && c59_one_seen && c60_idle_at_one &&
                    c60_after_cutoff == 0 && g_cadence_longest_end_ms < 50.0;
                summary << "1X entered " << c59_one_seen << " held to the idle "
                        << c60_idle_at_one << "; presenter submissions after the last "
                        << "xrEndFrame: " << c60_before_cutoff << " within the idle limit, " // 0061
                        << c60_after_cutoff << " after (last at " << c60_last_after_ms
                        << " ms), empty " << empty << ", longest xrEndFrame "
                        << g_cadence_longest_end_ms << " ms";
            } else if (g_cadence_61_mode) {
                // DCS Control (0061): see g_cadence_61_mode; the 408 records
                // are checked in layer_adaptive_cadence_59.cmake.
                valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                    violations == 0 && empty == 0 && c59_one_seen && c61_at_one &&
                    g_cadence_longest_end_ms < 50.0 &&
                    (!g_cadence_reidle_mode || c61_reentered) &&
                    (!g_cadence_pause_mode ||
                        (c61_one_kept && c61_pause_gap_ms < 25.0 && c61_pause_slots >= 6));
                summary << "1X entered " << c59_one_seen << " held a second " << c61_at_one;
                if (g_cadence_reidle_mode) {
                    summary << "; left on the long idle " << c61_left << ", entered again "
                            << c61_reentered;
                } else if (g_cadence_pause_mode) {
                    summary << "; over the 95 ms stall " << c61_pause_slots
                            << " slots submitted, longest gap " << c61_pause_gap_ms
                            << " ms, 1X kept " << c61_one_kept;
                }
                summary << ", empty " << empty << ", longest xrEndFrame "
                        << g_cadence_longest_end_ms << " ms";
            } else {
                valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                    violations == 0 && empty == 0 &&
                    (c59_one_seen || g_cadence_two_mode) && c59_limited_held && // 0138
                    (!g_cadence_stall_left_mode || c59_left) && // 0135
                    (c59_stall_end_ms >= 140.0 ||
                     (g_cadence_two_mode && !g_cadence_two_stall_mode)) && // 0138: steady
                    // DCS Control (0138): XRFG_TEST_EXPECT_TWO_GAP (the
                    // kill switch's test, steady_2x_deadline=0): the gap
                    // 0138 closes is there, as before it.
                    (GetEnvironmentVariableA("XRFG_TEST_EXPECT_TWO_GAP", nullptr, 0) != 0
                         ? c59_presenter_gap_ms >= 100.0
                         : c59_presenter_gap_ms < 25.0) &&
                    g_cadence_longest_end_ms < 50.0;
                summary << "1X entered " << c59_one_seen << " held to the stall "
                        << c59_limited_held
                        << (g_cadence_stall_left_mode ? (c59_left ? " left on the work 1" : " left on the work 0") : "")
                        << ", the stalled prime's xrEndFrame "
                        << c59_stall_end_ms << " ms, longest gap between the presenter's "
                        << "submissions from it " << c59_presenter_gap_ms << " ms, empty "
                        << empty << ", longest xrEndFrame otherwise "
                        << g_cadence_longest_end_ms << " ms";
            }
            if (!valid) {
                std::cerr << "DCS cadence (0059) validation failed: sequence="
                          << sequence_succeeded << " teardown=" << teardown_succeeded
                          << " promoted=" << presenter_seen << " violations=" << violations
                          << "; " << summary.str() << '\n';
                return EXIT_FAILURE;
            }
            std::cout << (g_cadence_exit_mode     ? "OpenXR DCS cadence exit test passed: "
                          : g_cadence_jitter_mode ? "OpenXR DCS cadence jitter test passed: "
                          : g_cadence_slots_mode  ? "OpenXR DCS cadence slots test passed: "
                          : g_cadence_kept_mode   ? "OpenXR DCS cadence kept frame test passed: "
                          : g_cadence_idle_mode   ? "OpenXR DCS cadence idle test passed: " // 0060
                          : g_cadence_reidle_mode ? "OpenXR DCS cadence re-idle test passed: " // 0061
                          : g_cadence_pause_mode  ? "OpenXR DCS cadence pause test passed: "
                          : g_cadence_close_mode  ? "OpenXR DCS cadence close test passed: "
                                                  : "OpenXR DCS cadence stall test passed: ")
                      << summary.str() << '\n';
            return EXIT_SUCCESS;
        }
        if (g_c23_mode) {
            // DCS Control (0079): the sequence and the teardown, and the
            // cadence handed over the judged stretch: four frames in five
            // at the one XRFG_TEST_C23_EXPECT names (none named: any).
            char expect_text[8] = {};
            const DWORD expect_length = GetEnvironmentVariableA(
                "XRFG_TEST_C23_EXPECT", expect_text, sizeof(expect_text));
            const int expect = expect_length == 1 ? expect_text[0] - '0' : 0;
            const std::uint32_t judged =
                c23_handed[1] + c23_handed[2] + c23_handed[3];
            const bool share = expect < 1 || expect > 3 ||
                c23_handed[static_cast<std::size_t>(expect)] * 5 >= judged * 4;
            const std::uint32_t held_long = static_cast<std::uint32_t>(
                g_c23_held_long.load(std::memory_order_relaxed));
            valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                violations == 0 && judged >= 100 && share &&
                (g_c23_held_mode || g_c23_fixed_mode || g_c23_panel_single_mode ||
                 g_c23_panel_limit_mode || c23_one_seen) &&
                g_waited_display_times.empty() && !g_begun_display_time;
            // DCS Control (0131): at a fixed 2X the judged stretch runs at
            // half the display's rate (nine tenths of it at least) with at
            // most a tenth of its first synthetics held past their slot.
            const double fixed_fps = c23_fixed_judged_seconds > 0.0
                ? c23_fixed_judged_frames / c23_fixed_judged_seconds
                : 0.0;
            const double fixed_full = 1.0e9 / static_cast<double>(kFakeDisplayPeriod) / 2.0;
            // DCS Control (0133): not without leader_lead_fixed=1, where the
            // detector never arms (its flight log is checked instead).
            if (g_c23_fixed_mode && !g_c23_fixed_off_mode) {
                valid = valid && fixed_fps >= fixed_full * 0.9 &&
                    held_long * 10 <= static_cast<std::uint32_t>(c23_fixed_judged_frames);
            }
            std::ostringstream summary;
            if (g_c23_fixed_mode) {
                summary << "fixed 2X: " << fixed_fps << " fps of " << fixed_full
                        << " in the judged stretch (" << c23_fixed_judged_frames
                        << " frames; render " << c23_fixed_render_us << " us, GPU "
                        << c23_fixed_gpu_ms << " ms, runtime hold "
                        << (g_c23_fixed_free_mode ? 0 : c23_fixed_hold_ms) << " ms); ";
            }
            summary << "judged frames handed 1/2/3 " << c23_handed[1] << '/'
                    << c23_handed[2] << '/' << c23_handed[3] << ", expected "
                    << expect << ", 1X reached " << c23_one_seen
                    << ", first synthetics held "
                    << g_c23_held_calls.load(std::memory_order_relaxed)
                    << " (past their slot in the judged stretch " << held_long
                    << "), slots the runtime was late with "
                    << g_c23_skipped.load(std::memory_order_relaxed)
                    << ", frames " << c23_frames;
            if (!valid) {
                std::cerr << "DCS cadence issue-23 validation failed: sequence="
                          << sequence_succeeded << " teardown=" << teardown_succeeded
                          << " promoted=" << presenter_seen
                          << " violations=" << violations << "; " << summary.str()
                          << '\n';
                return EXIT_FAILURE;
            }
            std::cout << "OpenXR DCS cadence issue-23 test passed: " << summary.str()
                      << '\n';
            return EXIT_SUCCESS;
        }
        if (g_free_cadence_mode) {
            // 0160: per stretch, as dcs-cadence's check: between two real
            // frames shown, as many synthetics as periods between their told
            // times less one; real frames at their told time; the heavy
            // stretch (late frames, repeats) judged only for order.
            std::vector<EndFrameRecord> records;
            {
                std::scoped_lock lock(g_end_records_mutex);
                records = g_end_records;
            }
            std::vector<std::pair<float, XrTime>> told;
            {
                std::scoped_lock lock(g_told_mutex);
                told = g_told_by_pose;
            }
            const auto told_for = [&](float pose_x) -> XrTime {
                for (const auto& [pose, time] : told) {
                    if (pose == pose_x) {
                        return time;
                    }
                }
                return -1;
            };
            std::size_t unordered = 0;
            XrTime last_told = 0;
            for (const EndFrameRecord& record : records) {
                if (record.layer_count == 0 ||
                    (record.target != SubmittedTarget::current &&
                     record.target != SubmittedTarget::synthetic)) {
                    continue;
                }
                const XrTime time = told_for(record.poses[0].position.x);
                if (time >= 0) {
                    unordered += time < last_told ? 1U : 0U;
                    last_told = std::max(last_told, time);
                }
            }
            // DCS Control (0220): real frames after each live switch that are
            // not judged. Measured over four runs alone on the machine (the last
            // real frame off its told time, printed in the summary): into free
            // cadence from the hold it is frame 181-188 (free cadence engages
            // after a few dozen frames and its resync settles: the same
            // reason the other cases warm up 250 frames, 210 of them
            // steered); into the slots: none (0 of 20 in nearly every run); back
            // to free cadence alone: up to a few early frames within the first
            // 60 in one run of eight (4 early, 7 off, then none);
            // free cadence off again: the told times start over from the
            // presenter's estimate; about a third of the first hundred frames
            // are off their told time (the settle window's own count is printed
            // as "settle off"), then the hold's own jitter, to the stretch's end,
            // as with no switch at all (the control below).
            constexpr std::array<std::size_t, 4> kLiveSettleFrames{260, 20, 60, 120};
            struct StretchCount {
                std::size_t pairs{};
                std::size_t mismatched{};
                std::size_t told_off{};
                std::size_t repeats{};
                std::size_t empty{};
                std::array<std::size_t, 4> by_synthetics{};
                double rate{};
                // Where real frames were shown against their told time, in
                // periods (-3 or earlier .. +3 or later).
                std::array<std::size_t, 7> offset{};
                // Shown before the time it was told (never right); and real
                // frames off their told time by the same periods as the two
                // before them: a slot lost and not carried in the told times
                // (a late frame itself is shown late once, which is right).
                std::size_t early{};
                std::size_t stuck{};
                std::size_t last_off{};    // 0220: the last real frame off its told time
                std::size_t real_total{};  // 0220: the stretch's real frames
                std::size_t settle_frames{}; // 0220: real frames in the settle window
                std::size_t settle_off{};    // 0220: of them, off their told time
            };
            std::array<StretchCount, kFreeStretches> counts{};
            std::ostringstream mismatches;
            for (std::size_t stretch = 0; stretch < kFreeStretches; ++stretch) {
                StretchCount& c = counts[stretch];
                XrTime previous_real_told = -1;
                std::uint32_t synthetics = 0;
                XrDuration run_offset = 0;
                std::size_t run_length = 0;
                // DCS Control (0220): in the live mode the first real frames after
                // a switch (the planner starting over) are not counted; every
                // frame after them is judged as strictly as in the other cases.
                std::size_t real_seen = 0;
                const std::size_t end = std::min(free_marks[stretch + 1], records.size());
                for (std::size_t index = free_marks[stretch]; index < end; ++index) {
                    const EndFrameRecord& record = records[index];
                    if (record.layer_count == 0) {
                        ++c.empty;
                        continue;
                    }
                    if (record.target == SubmittedTarget::synthetic) {
                        ++synthetics;
                        continue;
                    }
                    if (record.target != SubmittedTarget::current) {
                        continue;
                    }
                    if (index > 0 && records[index - 1].target == SubmittedTarget::current &&
                        records[index - 1].poses[0].position.x == record.poses[0].position.x) {
                        ++c.repeats;
                        continue;
                    }
                    const XrTime time = told_for(record.poses[0].position.x);
                    if (g_free_live_mode) {
                        // Where the last real frame off its told time is, from the
                        // stretch's first (the end of the switch's transient).
                        if (time >= 0 && time != record.display_time) {
                            c.last_off = real_seen + 1;
                        }
                        c.real_total = real_seen + 1;
                    }
                    if (g_free_live_mode && ++real_seen <= kLiveSettleFrames[stretch]) {
                        ++c.settle_frames;
                        c.settle_off += time >= 0 && time != record.display_time ? 1U : 0U;
                        previous_real_told = time;
                        synthetics = 0;
                        continue;
                    }
                    c.told_off += time != record.display_time ? 1U : 0U;
                    if (time >= 0) {
                        const XrDuration off = record.display_time - time;
                        c.early += off < 0 ? 1U : 0U;
                        run_length = off != 0 && off == run_offset ? run_length + 1 : 1;
                        run_offset = off;
                        c.stuck += off != 0 && run_length >= 3 ? 1U : 0U;
                        const XrDuration rounded = (off >= 0 ? off + kFakeDisplayPeriod / 2
                                                             : off - kFakeDisplayPeriod / 2) /
                            kFakeDisplayPeriod;
                        ++c.offset[static_cast<std::size_t>(std::clamp<XrDuration>(rounded, -3, 3) + 3)];
                    }
                    if (previous_real_told >= 0 && time > previous_real_told) {
                        const XrDuration periods = (time - previous_real_told) / kFakeDisplayPeriod;
                        ++c.pairs;
                        if (periods < 1 || static_cast<XrDuration>(synthetics) != periods - 1) {
                            ++c.mismatched;
                            if (stretch != 1 && c.mismatched <= 6) {
                                mismatches << ' ' << stretch << ':' << periods << '/' << synthetics;
                            }
                        } else {
                            ++c.by_synthetics[std::min<std::size_t>(synthetics, 3)];
                        }
                    }
                    previous_real_told = time;
                    synthetics = 0;
                }
                const double seconds = std::chrono::duration<double>(
                    free_started[stretch + 1] - free_started[stretch]).count();
                c.rate = seconds > 0.0 ? free_frames[stretch] / seconds : 0.0;
            }
            const auto judged = [](const StretchCount& c) {
                return c.pairs >= 100 && c.early == 0 && c.stuck * 20 <= c.pairs &&
                    c.told_off * 5 <= c.pairs && c.mismatched * 5 <= c.pairs &&
                    c.empty == 0;
            };
            const bool settled = settled_exact();
            // DCS Control (0219, harness amendment 2026-12-10): the steady
            // stretches' cadence. The application's own time per frame (its
            // median over the stretch, the steering's measure).
            const auto own_ms = [&](std::size_t stretch) {
                std::vector<std::int64_t> own = free_own_us[stretch];
                if (own.empty()) {
                    return 0.0;
                }
                std::nth_element(own.begin(), own.begin() + static_cast<std::ptrdiff_t>(own.size() / 2), own.end());
                return static_cast<double>(own[own.size() / 2]) / 1000.0;
            };
            const double period_ms = static_cast<double>(kFakeDisplayPeriod) / 1e6;
            const double own0_ms = own_ms(0);
            const double own2_ms = own_ms(2);
            // 2.6 periods: cadences of 2 and 3, faster than 3 holds it (33.3
            // a second) - without the deep pipeline, where the application
            // runs ahead of the presenter.
            const bool mixed = counts[0].by_synthetics[1] >= 20 && counts[0].by_synthetics[2] >= 20 &&
                counts[0].rate > 35.0;
            // At the deep pipeline (pipelined_deep_hold) the presenter
            // releases the application's xrEndFrame of frame k as it takes
            // the slot of frame k-1 (told T(k-1)), and frame k+1 has to be
            // ready before it takes frame k's (T(k) = T(k-1) + N(k)
            // periods): frame k+1 has N(k) periods for its own time, no
            // more (exp5, 2026-12-10: at 3, frame k+1 ready 3.5-4.6 ms before
            // the presenter took T(k), every frame; every frame of 2 at 26 ms
            // came late, ten in two seconds, the fallback). So 2 fits only an
            // application under 2 periods: at 2.6 the cadence is 3, at the
            // rate 3 gives (no slower), and no fallback (the flight log:
            // FORBID record 40 a=2) - late frames under its limit. At 1.6
            // periods (dcs-free-cadence-light) 2 fits, and the planner has to
            // take it: faster than 45 a second in the first steady stretch
            // (2 gives 50; 3, the lock 0160 held on DCS's B arms, 33.3) - the
            // first only, as `mixed`: after the heavy stretch the need's 4 s
            // window holds its frames, and 3 is right until they leave it;
            // the second no slower than 3.
            const auto deep_steady = [&](std::size_t stretch, double own) {
                return own >= 2.0 * period_ms ? counts[stretch].rate >= 32.5
                                              : counts[stretch].rate > 45.0;
            };
            const bool steady_cadence = !g_free_deep_mode
                ? mixed
                : g_free_light_mode
                    ? own0_ms < 2.0 * period_ms && deep_steady(0, own0_ms) &&
                        counts[2].rate >= 32.5
                    : deep_steady(0, own0_ms) && deep_steady(2, own2_ms);
            // DCS Control (0220): the live mode's four stretches (free cadence,
            // its slots, free cadence, none) are all at 2.6 periods on the deep
            // pipeline (tests/ofxr_bridge_free_cadence_live.ini), each judged
            // as strictly as a steady stretch is once its first real frames
            // (the switch's settle window, kLiveSettleFrames) are past. Under
            // free cadence (stretches 0-2) the cadence follows the deep hold's
            // arithmetic above (deep_steady: 3 at 2.6 periods, no slower; the
            // fallback forbidden in the flight log); with it off again
            // (stretch 3) adaptive cadence's hold gives 3 only.
            const bool stretches_ok = g_free_live_mode
                ? judged(counts[0]) && judged(counts[1]) && judged(counts[2]) &&
                    deep_steady(0, own0_ms) && deep_steady(1, own_ms(1)) && deep_steady(2, own2_ms) &&
                    // Free cadence off: adaptive cadence's hold again, no worse
                    // than the same scenario with free cadence never switched on
                    // (XRFG_TEST_LIVE_CONTROL=1, four runs alone, 180 pairs each:
                    // early 0 always; mismatched 7-12; told off 19-33; stuck
                    // 8-22; empty 0). Live after the switch, four runs: early 0;
                    // mismatched 7-11; told off 20-29; stuck 8-13. The limits are
                    // the control's worst, per pair: 12/180, 33/180 (under a
                    // fifth), 22/180.
                    counts[3].pairs >= 100 && counts[3].early == 0 && counts[3].empty == 0 &&
                    counts[3].mismatched * 15 <= counts[3].pairs && counts[3].told_off * 5 <= counts[3].pairs &&
                    counts[3].stuck * 8 <= counts[3].pairs
                : judged(counts[0]) && judged(counts[2]) && judged(counts[3]) &&
                counts[1].empty == 0 &&
                steady_cadence &&
                counts[1].early == 0 &&
                // 1.5 periods: frames of 1, shown alone (where the machine
                // let the application run under 1.8 periods a frame).
                // DCS Control (0210): under the slots a frame of 1 is its
                // synthetic alone, never a real frame shown alone.
                (g_free_slots_mode || counts[3].rate < 1000.0 / 18.0 ||
                    counts[3].by_synthetics[0] >= 10);
            valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                violations == 0 && unordered == 0 && stretches_ok &&
                settled && free_settle_frames < kSettleBound &&
                g_waited_display_times.empty() && !g_begun_display_time;
            std::ostringstream summary;
            static constexpr std::array<const char*, kFreeStretches> kNames{
                "steady", "heavy", "steady", "quick"};
            for (std::size_t stretch = 0; stretch < kFreeStretches; ++stretch) {
                const StretchCount& c = counts[stretch];
                summary << kNames[stretch] << " {pairs " << c.pairs << ", 0/1/2 synthetics "
                        << c.by_synthetics[0] << '/' << c.by_synthetics[1] << '/' << c.by_synthetics[2]
                        << ", mismatched " << c.mismatched << ", told off " << c.told_off
                        << ", repeats " << c.repeats << ", empty " << c.empty
                        << ", early " << c.early << ", stuck " << c.stuck
                        << ", shown-told -3..3 ";
                for (std::size_t k = 0; k < c.offset.size(); ++k) {
                    summary << (k ? "/" : "") << c.offset[k];
                }
                if (g_free_live_mode) {
                    summary << ", last off " << c.last_off << " of " << c.real_total << " real frames, settle off "
                            << c.settle_off << " of " << c.settle_frames;
                }
                summary << ", " << std::fixed << std::setprecision(1) << c.rate << " fps} ";
            }
            summary << "own " << std::fixed << std::setprecision(1) << own0_ms << "/" << own2_ms
                    << " ms (steady stretches), settled after " << free_settle_frames;
            if (!valid) {
                std::cerr << "DCS free cadence validation failed: sequence="
                          << sequence_succeeded << " teardown=" << teardown_succeeded
                          << " promoted=" << presenter_seen
                          << " violations=" << violations
                          << " unordered=" << unordered
                          << " settled=" << settled
                          << " records=" << records.size() << "; "
                          << summary.str() << "; first mismatches (stretch:periods/synthetics):"
                          << mismatches.str() << '\n';
                return EXIT_FAILURE;
            }
            std::cout << "OpenXR DCS free cadence test passed: " << summary.str() << '\n';
            return EXIT_SUCCESS;
        }
        if (g_cadence_mode) {
            // 0032: over the alternation, between every two real frames
            // shown, as many synthetics as display periods less one between
            // the times they were told - one and two, each many times over,
            // changing back and forth - and no real frame re-presented, no
            // slot empty, nothing out of order; the told time exact at the
            // end, and on nearly every real frame through the changes.
            std::vector<EndFrameRecord> records;
            {
                std::scoped_lock lock(g_end_records_mutex);
                records = g_end_records;
            }
            std::vector<std::pair<float, XrTime>> told;
            {
                std::scoped_lock lock(g_told_mutex);
                told = g_told_by_pose;
            }
            const auto told_for = [&](float pose_x) -> XrTime {
                for (const auto& [pose, time] : told) {
                    if (pose == pose_x) {
                        return time;
                    }
                }
                return -1;
            };
            std::size_t unordered = 0;
            XrTime last_told = 0;
            for (const EndFrameRecord& record : records) {
                if (record.layer_count == 0 ||
                    (record.target != SubmittedTarget::current &&
                     record.target != SubmittedTarget::synthetic)) {
                    continue;
                }
                const XrTime time = told_for(record.poses[0].position.x);
                if (time >= 0) {
                    unordered += time < last_told ? 1U : 0U;
                    last_told = std::max(last_told, time);
                }
            }
            std::size_t repeats = 0;
            std::size_t empty = 0;
            std::size_t pairs = 0;
            std::size_t mismatched = 0;
            std::size_t told_off = 0;
            std::array<std::size_t, 4> by_synthetics{};
            std::size_t cadence_changes = 0;
            std::uint32_t previous_synthetics = 0;
            XrTime previous_real_told = -1;
            std::uint32_t synthetics = 0;
            std::ostringstream mismatches;
            const std::size_t end = std::min(cadence_to, records.size());
            for (std::size_t index = cadence_from; index < end; ++index) {
                const EndFrameRecord& record = records[index];
                if (record.layer_count == 0) {
                    ++empty;
                    continue;
                }
                if (record.target == SubmittedTarget::synthetic) {
                    ++synthetics;
                    continue;
                }
                if (record.target != SubmittedTarget::current) {
                    continue;
                }
                if (index > 0 && records[index - 1].target == SubmittedTarget::current &&
                    records[index - 1].poses[0].position.x == record.poses[0].position.x) {
                    ++repeats;
                    continue;
                }
                const XrTime time = told_for(record.poses[0].position.x);
                told_off += time != record.display_time ? 1U : 0U;
                if (previous_real_told >= 0 && time > previous_real_told) {
                    const XrDuration periods = (time - previous_real_told) / kFakeDisplayPeriod;
                    ++pairs;
                    if (periods < 1 || static_cast<XrDuration>(synthetics) != periods - 1) {
                        ++mismatched;
                        if (mismatched <= 8) {
                            mismatches << ' ' << periods << '/' << synthetics;
                        }
                    } else {
                        ++by_synthetics[std::min<std::size_t>(synthetics, 3)];
                        cadence_changes += previous_synthetics != 0 &&
                                previous_synthetics != synthetics
                            ? 1U
                            : 0U;
                        previous_synthetics = synthetics;
                    }
                }
                previous_real_told = time;
                synthetics = 0;
            }
            const XrDuration multiplier =
                pending.predictedDisplayPeriod / kFakeDisplayPeriod;
            const bool settled = settled_exact();
            valid = sequence_succeeded && teardown_succeeded && presenter_seen &&
                violations == 0 && unordered == 0 && repeats == 0 && empty == 0 &&
                pairs >= 150 && mismatched == 0 && by_synthetics[1] >= 40 &&
                by_synthetics[2] >= 40 && cadence_changes >= 5 &&
                // 1X: entered, its frames shown alone, and left again.
                cadence_one_seen && cadence_one_left && by_synthetics[0] >= 30 &&
                cadence_handed[1] >= 30 &&
                told_off * 10 <= pairs && settled &&
                cadence_settle_frames < kSettleBound && multiplier == 2 &&
                cadence_handed[2] >= 40 && cadence_handed[3] >= 40 &&
                g_waited_display_times.empty() && !g_begun_display_time;
            std::ostringstream summary;
            summary << "pairs " << pairs << " with none (1X) " << by_synthetics[0]
                    << ", one synthetic " << by_synthetics[1]
                    << ", two " << by_synthetics[2] << ", changes " << cadence_changes
                    << ", mismatched " << mismatched << ", told off " << told_off
                    << ", repeats " << repeats << ", empty " << empty
                    << ", handed 1/2/3 " << cadence_handed[1] << '/' << cadence_handed[2]
                    << '/' << cadence_handed[3] << ", 1X entered " << cadence_one_seen
                    << " left " << cadence_one_left
                    << ", settled after " << cadence_settle_frames;
            if (!valid) {
                std::cerr << "DCS cadence validation failed: sequence="
                          << sequence_succeeded << " teardown=" << teardown_succeeded
                          << " promoted=" << presenter_seen
                          << " violations=" << violations
                          << " unordered=" << unordered
                          << " settled=" << settled
                          << " multiplier=" << multiplier
                          << " records=" << records.size()
                          << " marks=" << cadence_from << '/' << cadence_to << "; "
                          << summary.str() << "; first mismatches (periods/synthetics):"
                          << mismatches.str() << '\n';
                return EXIT_FAILURE;
            }
            std::cout << "OpenXR DCS adaptive cadence test passed: " << summary.str()
                      << '\n';
            return EXIT_SUCCESS;
        }
        if (g_scenes_mode) {
            // 0009: each phase's steady tail (the last 300 submissions, three
            // seconds at the fake's 100 Hz) shows a fresh frame in every slot
            // - nothing re-presented, nothing empty, two synthetics for each
            // real frame - and nothing over the run goes out of order.
            std::vector<EndFrameRecord> records;
            {
                std::scoped_lock lock(g_end_records_mutex);
                records = g_end_records;
            }
            std::vector<std::pair<float, XrTime>> told;
            {
                std::scoped_lock lock(g_told_mutex);
                told = g_told_by_pose;
            }
            const auto told_for = [&](float pose_x) -> XrTime {
                for (const auto& [pose, time] : told) {
                    if (pose == pose_x) {
                        return time;
                    }
                }
                return -1;
            };
            std::size_t unordered = 0;
            XrTime last_told = 0;
            for (const EndFrameRecord& record : records) {
                if (record.layer_count == 0 ||
                    (record.target != SubmittedTarget::current &&
                     record.target != SubmittedTarget::synthetic)) {
                    continue;
                }
                const XrTime time = told_for(record.poses[0].position.x);
                if (time >= 0) {
                    unordered += time < last_told ? 1U : 0U;
                    last_told = std::max(last_told, time);
                }
            }
            struct Tail {
                std::size_t repeats{};
                std::size_t empty{};
                std::size_t real{};
                std::size_t synthetic{};
            };
            const auto tail = [&](std::size_t end) {
                Tail result{};
                end = std::min(end, records.size());
                const std::size_t from = end > 300 ? end - 300 : 0;
                for (std::size_t index = from; index < end; ++index) {
                    const EndFrameRecord& record = records[index];
                    if (record.layer_count == 0) {
                        ++result.empty;
                        continue;
                    }
                    const bool repeat = index > 0 &&
                        record.target == SubmittedTarget::current &&
                        records[index - 1].target == SubmittedTarget::current &&
                        records[index - 1].poses[0].position.x ==
                            record.poses[0].position.x;
                    if (repeat) {
                        ++result.repeats;
                    } else if (record.target == SubmittedTarget::synthetic) {
                        ++result.synthetic;
                    } else if (record.target == SubmittedTarget::current) {
                        ++result.real;
                    }
                }
                return result;
            };
            std::vector<std::pair<const char*, Tail>> tails;
            if (!g_scenes_adaptive) {
                tails.emplace_back("light", tail(scene_marks[0]));
                tails.emplace_back("heavy", tail(scene_marks[1]));
            }
            // The last few submissions are the teardown's.
            tails.emplace_back("light again", tail(scene_marks[3] > 6 ? scene_marks[3] - 6 : 0));
            bool tails_valid = true;
            std::ostringstream summary;
            for (const auto& [name, value] : tails) {
                summary << ' ' << name << ": real " << value.real << " synthetic "
                        << value.synthetic << " repeat " << value.repeats
                        << " empty " << value.empty << ';';
                if (g_scenes_adaptive) {
                    tails_valid = tails_valid && value.repeats == 0 && value.empty == 0;
                } else {
                    tails_valid = tails_valid && value.repeats == 0 &&
                        value.empty == 0 && value.real >= 90 &&
                        value.synthetic + 2 >= 2 * value.real;
                }
            }
            const XrDuration multiplier =
                pending.predictedDisplayPeriod / kFakeDisplayPeriod;
            const bool shape_valid = g_scenes_adaptive ? multiplier == 2 : multiplier == 3;
            const bool valid = sequence_succeeded && teardown_succeeded &&
                presenter_seen && violations == 0 && unordered == 0 &&
                tails_valid && shape_valid &&
                g_waited_display_times.empty() && !g_begun_display_time;
            if (!valid) {
                std::cerr << "DCS scenes validation failed: sequence="
                          << sequence_succeeded << " teardown=" << teardown_succeeded
                          << " promoted=" << presenter_seen
                          << " violations=" << violations
                          << " unordered=" << unordered
                          << " multiplier=" << multiplier
                          << " records=" << records.size()
                          << " marks=" << scene_marks[0] << '/' << scene_marks[1]
                          << '/' << scene_marks[2] << '/' << scene_marks[3]
                          << summary.str() << '\n';
                return EXIT_FAILURE;
            }
            std::cout << "OpenXR DCS scenes test passed ("
                      << (g_scenes_adaptive ? "adaptive"
                          : g_scenes_shrink ? "3X deep, no load" : "3X deep") << "):"
                      << summary.str() << " final multiplier " << multiplier << '\n';
            return EXIT_SUCCESS;
        }
        if (g_presenter_stall_mode) {
            // 0029: the stall never held a frame call for long; the
            // application kept making frames through it; and after it its
            // frames reached the runtime passed through, its own swapchain
            // and no synthetic (the last few submissions are the teardown's).
            std::vector<EndFrameRecord> records;
            {
                std::scoped_lock lock(g_end_records_mutex);
                records = g_end_records;
            }
            // DCS Control (0040): the frames passed through from the stall
            // to the first synthetic after it (the re-arm in flight), and the
            // synthetics from there on (those still queued at the stall,
            // before the first frame passed through, are the old run's).
            std::size_t original_after = 0;
            std::size_t synthetic_after_stall = 0;
            bool resumed = false;
            for (std::size_t index = stall_from;
                 index + 6 < records.size(); ++index) {
                if (records[index].target == SubmittedTarget::synthetic) {
                    resumed = resumed || original_after != 0;
                    synthetic_after_stall += resumed ? 1U : 0U;
                } else if (!resumed &&
                           records[index].target == SubmittedTarget::original) {
                    ++original_after;
                }
            }
            const bool stall_valid = sequence_succeeded && teardown_succeeded &&
                presenter_seen && violations == 0 &&
                synthetic_before_stall >= 100 &&
                stall_longest_frame_ms < 1500.0 && stall_frames >= 4 &&
                original_after >= 60 && synthetic_after_stall >= 100 &&
                g_waited_display_times.empty() && !g_begun_display_time;
            if (!stall_valid) {
                std::cerr << "DCS presenter stall validation failed: sequence="
                          << sequence_succeeded << " teardown=" << teardown_succeeded
                          << " promoted=" << presenter_seen
                          << " violations=" << violations
                          << " synthetic-before=" << synthetic_before_stall
                          << " longest-frame-ms=" << stall_longest_frame_ms
                          << " stall-frames=" << stall_frames
                          << " original-after=" << original_after
                          << " synthetic-after=" << synthetic_after_stall
                          << " records=" << records.size()
                          << " marks=" << stall_from << '/' << stall_recovered_from
                          << '\n';
                return EXIT_FAILURE;
            }
            std::cout << "OpenXR DCS presenter stall test passed: "
                      << stall_frames << " frames through a " << kPresenterStallMs
                      << " ms runtime stall, longest " << stall_longest_frame_ms
                      << " ms; " << original_after
                      << " passed through after it, then generation re-armed in flight ("
                      << synthetic_after_stall << " synthetics)\n";
            return EXIT_SUCCESS;
        }
        // DCS Control (0291): 3X with a panel (XRFG_TEST_HOLD_PANEL): the
        // slots it re-presents - the deeper pipeline's, the late-frame skip's -
        // show a frame with the panel when the key says so and never without
        // it; a refused one ends that, not the session. Judged on this alone,
        // not on the pacing.
        if (g_hold_panel != XR_TYPE_UNKNOWN && (g_triple_deep_mode || g_late_skip_mode)) {
            hold_panel_harvest(true);
            std::vector<EndFrameRecord> records;
            {
                std::scoped_lock lock(g_end_records_mutex);
                records = g_end_records;
            }
            std::size_t panel_repeats = 0;
            std::size_t panel_lost = 0;
            std::size_t overwritten = 0;
            std::size_t empty_mid = 0;
            std::size_t synthetics = 0;
            const EndFrameRecord* real = nullptr;
            for (std::size_t index = 0; index < records.size(); ++index) {
                const EndFrameRecord& record = records[index];
                empty_mid += record.layer_count == 0 && index + 1 < records.size() ? 1U : 0U;
                synthetics += record.target == SubmittedTarget::synthetic ? 1U : 0U;
                if (record.target != SubmittedTarget::current) {
                    continue;
                }
                if (real != nullptr && real->poses[0].position.x == record.poses[0].position.x &&
                    real->current_named == record.current_named) {
                    // The frame the presenter starts with, shown twice, is no
                    // held slot.
                    panel_repeats += record.presenter_submission > 2U && record.panel_layer_count != 0 ? 1U : 0U;
                    panel_lost += record.panel_layer_count != real->panel_layer_count ? 1U : 0U;
                    overwritten += record.current_named_acquires != real->current_named_acquires ? 1U : 0U;
                }
                real = &record;
            }
            valid = sequence_succeeded && teardown_succeeded && presenter_seen && violations == 0 &&
                g_submission_after_destroy.load() == 0 && empty_mid <= 1 && panel_lost == 0 && overwritten == 0 &&
                synthetics >= 200 && (panel_repeats > 0) == g_deep_hold_expected &&
                g_hold_panel_stale[kPanelRepeat].load() == 0 &&
                g_waited_display_times.empty() && !g_begun_display_time;
            (valid ? std::cout : std::cerr)
                << "3X with a panel " << (valid ? "passed" : "failed") << ": sequence=" << sequence_succeeded
                << " teardown=" << teardown_succeeded << " promoted=" << presenter_seen << " violations="
                << violations << " after-destroy=" << g_submission_after_destroy.load() << " empty-mid=" << empty_mid
                << " panel-repeats=" << panel_repeats << " (expected " << (g_deep_hold_expected ? "some" : "none")
                << ", panel lost " << panel_lost << ") overwritten=" << overwritten << " synthetics=" << synthetics
                << " panel images not the application's: repeats " << g_hold_panel_stale[kPanelRepeat].load()
                << " of " << g_hold_panel_reads[kPanelRepeat].load() << ", queued "
                << g_hold_panel_stale[kPanelQueued].load() << " of " << g_hold_panel_reads[kPanelQueued].load() << '\n';
            return valid ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if (g_triple_deep_mode) {
            // 0007: over the steady stretch, every slot a fresh frame - two
            // synthetics and a real one per application frame, nothing
            // re-presented - and over the whole run nothing out of order.
            std::vector<EndFrameRecord> records;
            {
                std::scoped_lock lock(g_end_records_mutex);
                records = g_end_records;
            }
            std::vector<std::pair<float, XrTime>> told;
            {
                std::scoped_lock lock(g_told_mutex);
                told = g_told_by_pose;
            }
            const auto told_for = [&](float pose_x) -> XrTime {
                for (const auto& [pose, time] : told) {
                    if (pose == pose_x) {
                        return time;
                    }
                }
                return -1;
            };
            std::size_t unordered = 0;
            std::size_t repeats_steady = 0;
            std::size_t repeats_total = 0;
            std::size_t synthetic_steady = 0;
            std::size_t real_steady = 0;
            std::size_t empty_mid = 0;
            XrTime last_told = 0;
            for (std::size_t index = 0; index < records.size(); ++index) {
                const EndFrameRecord& record = records[index];
                if (record.layer_count == 0) {
                    empty_mid += index + 1 < records.size() ? 1U : 0U;
                    continue;
                }
                if (record.target != SubmittedTarget::current &&
                    record.target != SubmittedTarget::synthetic) {
                    continue;
                }
                const XrTime time = told_for(record.poses[0].position.x);
                if (time >= 0) {
                    unordered += time < last_told ? 1U : 0U;
                    last_told = std::max(last_told, time);
                }
                const bool repeat = index > 0 &&
                    record.target == SubmittedTarget::current &&
                    records[index - 1].target == SubmittedTarget::current &&
                    records[index - 1].poses[0].position.x ==
                        record.poses[0].position.x;
                repeats_total += repeat ? 1U : 0U;
                // The last few submissions are the teardown's.
                if (index >= triple_deep_steady_from && index + 6 < records.size()) {
                    repeats_steady += repeat ? 1U : 0U;
                    if (record.target == SubmittedTarget::synthetic) {
                        ++synthetic_steady;
                    } else if (!repeat) {
                        ++real_steady;
                    }
                }
            }
            valid = sequence_succeeded && teardown_succeeded &&
                presenter_seen && violations == 0 && unordered == 0 &&
                empty_mid <= 1 && repeats_steady == 0 && real_steady >= 200 &&
                synthetic_steady + 2 >= 2 * real_steady &&
                g_waited_display_times.empty() && !g_begun_display_time;
            // DCS Control (0257): the told times of the steady real frames
            // step by the frame's three slots, a late release or not. The
            // runtime's own prediction may jitter by less than half a slot.
            std::size_t told_steps = 0;
            std::size_t told_uneven = 0;
            XrTime told_before = -1;
            for (std::size_t index = triple_deep_steady_from;
                 index + 6 < records.size(); ++index) {
                const EndFrameRecord& record = records[index];
                if (record.layer_count == 0 || record.target != SubmittedTarget::current) {
                    continue;
                }
                const XrTime time = told_for(record.poses[0].position.x);
                if (time < 0 || time == told_before) {
                    continue;
                }
                if (told_before >= 0) {
                    const double slots = static_cast<double>(time - told_before) /
                        static_cast<double>(kFakeDisplayPeriod);
                    ++told_steps;
                    told_uneven += std::abs(slots - 3.0) > 0.5 ? 1U : 0U;
                }
                told_before = time;
            }
            std::cout << "told steps " << told_steps << " uneven " << told_uneven << '\n';
            if (GetEnvironmentVariableW(L"XRFG_TEST_HOLD_WAKE_LATE", nullptr, 0) != 0 &&
                GetEnvironmentVariableW(L"XRFG_TEST_TRIPLE_DEEP_REPORT", nullptr, 0) == 0) {
                // Every 40th release is late: each uneven told time would
                // give two uneven steps, one in twenty.
                valid = valid && told_steps >= 200 && told_uneven * 50 <= told_steps;
            }
            if (GetEnvironmentVariableW(L"XRFG_TEST_TRIPLE_DEEP_REPORT", nullptr, 0) != 0) {
                // DCS Control (0257): the depth is lost on purpose; the
                // flight log is what is judged.
                valid = sequence_succeeded && teardown_succeeded &&
                    presenter_seen && violations == 0 && unordered == 0 &&
                    g_waited_display_times.empty() && !g_begun_display_time;
            }
            if (g_triple_deep_quad_mode) {
                // 0008: no depth can be taken, so the shallow pipeline's late
                // first synthetics are expected; what is checked is that it
                // still runs in order and generates (the flight log is
                // checked for the display time and the depth).
                valid = sequence_succeeded && teardown_succeeded &&
                    presenter_seen && violations == 0 && unordered == 0 &&
                    real_steady >= 100 && synthetic_steady >= 100 &&
                    g_waited_display_times.empty() && !g_begun_display_time;
            }
            if (!valid) {
                std::cerr << "DCS 3X deep validation failed: sequence="
                          << sequence_succeeded << " teardown=" << teardown_succeeded
                          << " promoted=" << presenter_seen
                          << " violations=" << violations
                          << " unordered=" << unordered
                          << " empty-mid=" << empty_mid
                          << " repeats-steady=" << repeats_steady
                          << " repeats-total=" << repeats_total
                          << " steady synthetic/real=" << synthetic_steady << '/'
                          << real_steady << " records=" << records.size()
                          << " steady-from=" << triple_deep_steady_from
                          << " jitter-us=" << g_triple_deep_jitter_us << '\n';
                return EXIT_FAILURE;
            }
            std::cout << "OpenXR DCS 3X deep test passed"
                      << (g_triple_deep_quad_mode ? " (quad layer)" : "") << ": " << real_steady
                      << " steady application frames with " << synthetic_steady
                      << " synthetics and no slot re-presented (jitter "
                      << g_triple_deep_jitter_us << " us, " << repeats_total
                      << " re-presented over the run)\n";
            return EXIT_SUCCESS;
        }
        if (g_late_skip_mode) {
            std::vector<EndFrameRecord> records;
            {
                std::scoped_lock lock(g_end_records_mutex);
                records = g_end_records;
            }
            std::vector<std::pair<float, XrTime>> told;
            {
                std::scoped_lock lock(g_told_mutex);
                told = g_told_by_pose;
            }
            const auto told_for = [&](float pose_x) -> XrTime {
                for (const auto& [pose, time] : told) {
                    if (pose == pose_x) {
                        return time;
                    }
                }
                return -1;
            };
            // A re-presented slot: the real frame submitted right before,
            // again. Every frame's submissions carry the pose of the frame
            // they belong to, which encodes the display time it was told, so
            // anything shown out of order shows as that time going back.
            std::size_t repeats_heavy = 0;
            std::size_t repeats_tail = 0;
            std::size_t repeats_total = 0;
            std::size_t empty_mid = 0;
            std::size_t synthetic_tail = 0;
            std::size_t real_tail = 0;
            std::size_t unordered = 0;
            XrTime last_told = 0;
            const std::size_t tail_from =
                records.size() > 90 ? records.size() - 90 : 0;
            for (std::size_t index = 0; index < records.size(); ++index) {
                const EndFrameRecord& record = records[index];
                if (record.layer_count == 0) {
                    empty_mid += index + 1 < records.size() ? 1U : 0U;
                    continue;
                }
                if (record.target != SubmittedTarget::current &&
                    record.target != SubmittedTarget::synthetic) {
                    continue;
                }
                const XrTime time = told_for(record.poses[0].position.x);
                if (time >= 0) {
                    unordered += time < last_told ? 1U : 0U;
                    last_told = std::max(last_told, time);
                }
                const bool repeat = index > 0 &&
                    record.target == SubmittedTarget::current &&
                    records[index - 1].target == SubmittedTarget::current &&
                    records[index - 1].poses[0].position.x ==
                        record.poses[0].position.x;
                repeats_total += repeat ? 1U : 0U;
                if (repeat && index >= late_skip_heavy_from &&
                    index < late_skip_light_from) {
                    ++repeats_heavy;
                }
                if (index >= tail_from) {
                    repeats_tail += repeat ? 1U : 0U;
                    if (record.target == SubmittedTarget::synthetic) {
                        ++synthetic_tail;
                    } else if (!repeat) {
                        ++real_tail;
                    }
                }
            }
            valid = sequence_succeeded && teardown_succeeded &&
                presenter_seen && violations == 0 && unordered == 0 &&
                empty_mid <= 1 && repeats_tail == 0 &&
                (g_late_skip_expected
                     ? repeats_heavy >= 20 && synthetic_tail >= 2 * real_tail - 2 &&
                         real_tail >= 20
                     // (A presenter start may hand its seed frame over twice;
                     // that is before the measured phases.)
                     : repeats_heavy == 0) &&
                g_waited_display_times.empty() && !g_begun_display_time;
            if (!valid) {
                std::cerr << "DCS late-frame skip validation failed: sequence="
                          << sequence_succeeded << " teardown=" << teardown_succeeded
                          << " promoted=" << presenter_seen
                          << " violations=" << violations
                          << " expected=" << g_late_skip_expected
                          << " unordered=" << unordered
                          << " empty-mid=" << empty_mid
                          << " repeats-heavy=" << repeats_heavy
                          << " repeats-tail=" << repeats_tail
                          << " repeats-total=" << repeats_total
                          << " tail synthetic/real=" << synthetic_tail << '/'
                          << real_tail << " records=" << records.size()
                          << " heavy-from=" << late_skip_heavy_from
                          << " light-from=" << late_skip_light_from << '\n';
                return EXIT_FAILURE;
            }
            std::cout << "OpenXR DCS late-frame skip test passed: "
                      << (g_late_skip_expected ? "engaged" : "off by the ini")
                      << ", " << repeats_heavy
                      << " first-synthetic slots re-presented while heavy, "
                         "none out of order\n";
            return EXIT_SUCCESS;
        }
        if (g_display_latency_mode) {
            // Every real frame of the settled stretch went to the runtime
            // for exactly the display time the application was told when it
            // waited for it: told == real presentation time. Without the
            // correction no frame is exact in any shape.
            const auto told_and_shown = collect_told_and_shown();
            // 0290: settled before its stretch, which moves it.
            const bool settled = settled_exact() ||
                GetEnvironmentVariableA("XRFG_TEST_RUNTIME_PERIOD", nullptr, 0) != 0;
            // DCS Control (0034): a session that made the second synthetic
            // slot lazily had made it (one swapchain: two synthetic slots)
            // before the application was first handed 3X's period, and 3X
            // showed it.
            const bool lazy_slot_valid = !g_adaptive_latency_mode || !g_lazy_second_synthetic ||
                (g_synthetic_creates_at_upshift == 2U &&
                    g_synthetic_private_creates.load(std::memory_order_relaxed) == 2U &&
                    g_synthetic_b_end_frames.load(std::memory_order_relaxed) > 0U);
            valid = sequence_succeeded && teardown_succeeded &&
                presenter_seen && violations == 0 && settled &&
                settle_frames < kSettleBound &&
                (!g_adaptive_latency_mode ||
                 (adaptive_downshift_seen && adaptive_upshift_seen &&
                  !adaptive_moved_after)) &&
                lazy_slot_valid &&
                g_waited_display_times.empty() && !g_begun_display_time;
            if (!valid) {
                std::cerr << "DCS display-time validation failed: sequence="
                          << sequence_succeeded << " teardown="
                          << teardown_succeeded << " promoted="
                          << presenter_seen << " lazy-slot=" << lazy_slot_valid
                          << " creates-at-upshift=" << g_synthetic_creates_at_upshift
                          << " creates=" << g_synthetic_private_creates.load()
                          << " second-slot-shown=" << g_synthetic_b_end_frames.load()
                          << " downshift="
                          << adaptive_downshift_seen << " upshift="
                          << adaptive_upshift_seen << " moved-after="
                          << adaptive_moved_after << " real="
                          << told_and_shown.size() << " settled=" << settled
                          << " settle-frames=" << settle_frames
                          << " period=" << kFakeDisplayPeriod
                          << " multiplier=" << g_frames_per_application_frame
                          << "\n  shown-told in periods, in order:";
                for (const auto& [told, shown] : told_and_shown) {
                    std::cerr << ' ' << (shown - told) / kFakeDisplayPeriod;
                }
                std::cerr << '\n';
                return EXIT_FAILURE;
            }
            std::cout << (g_adaptive_latency_mode && g_lazy_second_synthetic
                    ? "OpenXR DCS adaptive 2X/3X test passed (lazy second synthetic slot): "
                      "2X -> 3X with the slot made before 3X's first frame, and real "
                      "frames shown at the time the application was told"
                    : g_adaptive_latency_mode
                    ? "OpenXR DCS adaptive 2X/3X test passed: 3X -> 2X -> 3X, "
                      "and real frames shown at the time the application was "
                      "told"
                    : "OpenXR DCS display-time test passed: real frames shown "
                      "at the time the application was told")
                      << " (settled after " << settle_frames
                      << " extra frames)\n";
            return EXIT_SUCCESS;
        }
        if (g_dcs_d3d11_mode) {
            // The D3D11 shape never takes the presenter: no virtual period,
            // no frame begun by a presenter, nothing to the runtime off the
            // application's two threads. Every frame after the first still
            // generates inline, the overlapping ones by the cycle adopting
            // the held wait: 32 frames in the run, so well over 20 synthetics
            // where passing the overlapping frames through left about 8.
            valid = sequence_succeeded && teardown_succeeded &&
                !promoted_during_pattern && adopted == 0 && off_thread == 0 &&
                violations == 0 && synthetic_total >= 20 &&
                g_waited_display_times.empty() && !g_begun_display_time;
        } else {
            // Every overlapping frame under the presenter but the first has
            // a previous frame to pair with; a run that primes instead
            // submits the current copy alone.
            valid = sequence_succeeded && teardown_succeeded &&
                promoted_during_pattern && adopted >= 1 && violations == 0 &&
                synthetic_after + 2 >=
                    static_cast<std::size_t>(kOverlappingFrames) &&
                g_submission_after_destroy.load() == 0 &&
                g_waited_display_times.empty() && !g_begun_display_time;
        }
        if (!valid) {
            std::cerr << "DCS pipelined-wait validation failed: sequence="
                      << sequence_succeeded << " teardown="
                      << teardown_succeeded << " promoted="
                      << promoted_during_pattern << " adopted=" << adopted
                      << " off-thread=" << off_thread
                      << " violations=" << violations << " synthetic="
                      << synthetic_after << " synthetic-total="
                      << synthetic_total << " current=" << current_after
                      << '\n';
            return EXIT_FAILURE;
        }
        std::cout << (g_dcs_d3d11_mode
                          ? "OpenXR DCS D3D11 inline-only test passed\n"
                          : "OpenXR DCS pipelined-wait pairing test passed\n");
        return EXIT_SUCCESS;
    }

    if (g_steamvr_presenter_mode) {
        // The promotion is requested when the throttled streak completes and
        // takes effect at the next xrEndFrame, so one more application frame
        // runs inline at the real rate before the virtual half-rate loop starts.
        std::array<XrFrameState, 8> application_frames{{
            {XR_TYPE_FRAME_STATE},
            {XR_TYPE_FRAME_STATE},
            {XR_TYPE_FRAME_STATE},
            {XR_TYPE_FRAME_STATE},
            {XR_TYPE_FRAME_STATE},
            {XR_TYPE_FRAME_STATE},
            {XR_TYPE_FRAME_STATE},
            {XR_TYPE_FRAME_STATE},
        }};
        bool frame_sequence_succeeded = true;
        for (std::size_t index = 0; index < 4; ++index) {
            frame_sequence_succeeded = frame_sequence_succeeded &&
                XR_SUCCEEDED(wait_frame(
                    session,
                    &frame_wait_info,
                    &application_frames[index])) &&
                application_frames[index].predictedDisplayPeriod ==
                    kFakeDisplayPeriod &&
                (index == 0 ||
                 application_frames[index].predictedDisplayTime >
                     application_frames[index - 1].predictedDisplayTime) &&
                XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) &&
                capture_fresh_application_image() &&
                submit_frame(application_frames[index].predictedDisplayTime);
        }

        // Two ordinary paired frames. The presenter is promoted earlier now
        // that the layer measures the runtime's pacing directly instead of
        // waiting for three throttled inline cycles, so these stand in for the
        // warm-up frames the old criterion needed to reach the same depth of
        // generated submissions.
        XrFrameState filler_frame{XR_TYPE_FRAME_STATE};
        for (int filler = 0; filler < 2; ++filler) {
            frame_sequence_succeeded = frame_sequence_succeeded &&
                XR_SUCCEEDED(wait_frame(
                    session, &frame_wait_info, &filler_frame)) &&
                XR_SUCCEEDED(begin_frame(session, &frame_begin_info)) &&
                capture_fresh_application_image() &&
                submit_frame(filler_frame.predictedDisplayTime);
        }

        // frameWaitInfo and frameBeginInfo are optional in the registry, and the
        // presenter answers both calls itself rather than forwarding them, so
        // this frame passes null to keep that path accepting what a runtime
        // would. Luke Ross's mods call xrWaitFrame(session, NULL, &state).
        frame_sequence_succeeded = frame_sequence_succeeded &&
            XR_SUCCEEDED(wait_frame(
                session,
                nullptr,
                &application_frames[4])) &&
            application_frames[4].predictedDisplayPeriod ==
                kFakeDisplayPeriod * g_frames_per_application_frame &&
            application_frames[4].predictedDisplayTime >
                application_frames[3].predictedDisplayTime &&
            XR_SUCCEEDED(begin_frame(session, nullptr)) &&
            capture_fresh_application_image() &&
            submit_frame(application_frames[4].predictedDisplayTime);

        if (g_destroy_pending_space) {
            frame_sequence_succeeded = frame_sequence_succeeded && destroy_space &&
                XR_SUCCEEDED(destroy_space(application_space));
            // The presenter must not autonomously repeat a frame naming the
            // destroyed space while the application prepares its next frame.
            std::this_thread::sleep_for(std::chrono::milliseconds(35));
        }

        XrFrameEndInfo empty_end{XR_TYPE_FRAME_END_INFO};
        if (frame_sequence_succeeded) {
            frame_sequence_succeeded =
                XR_SUCCEEDED(wait_frame(
                    session,
                    &frame_wait_info,
                    &application_frames[5])) &&
                application_frames[5].predictedDisplayPeriod ==
                    kFakeDisplayPeriod * g_frames_per_application_frame &&
                application_frames[5].predictedDisplayTime >
                    application_frames[4].predictedDisplayTime &&
                XR_SUCCEEDED(begin_frame(session, &frame_begin_info));
            empty_end.displayTime = application_frames[5].predictedDisplayTime;
            empty_end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            frame_sequence_succeeded = frame_sequence_succeeded &&
                XR_SUCCEEDED(end_frame(session, &empty_end));
        }

        const bool teardown_succeeded =
            XR_SUCCEEDED(end_session(session)) &&
            XR_SUCCEEDED(destroy_swapchain(swapchain)) &&
            XR_SUCCEEDED(destroy_session(session)) &&
            XR_SUCCEEDED(destroy_instance(instance));
        FreeLibrary(module);

        std::vector<EndFrameRecord> end_records;
        {
            std::scoped_lock lock(g_end_records_mutex);
            end_records = g_end_records;
        }
        constexpr std::array<SubmittedTarget, 9> expected_generated_order{
            SubmittedTarget::current,
            SubmittedTarget::synthetic,
            SubmittedTarget::current,
            SubmittedTarget::synthetic,
            SubmittedTarget::current,
            SubmittedTarget::synthetic,
            SubmittedTarget::current,
            SubmittedTarget::synthetic,
            SubmittedTarget::current,
        };
        std::size_t matched_targets = 0;
        for (const EndFrameRecord& record : end_records) {
            if (matched_targets < expected_generated_order.size() &&
                record.target == expected_generated_order[matched_targets]) {
                ++matched_targets;
            }
        }
        const std::uint32_t waits =
            g_wait_frame_calls.load(std::memory_order_relaxed);
        const bool valid = frame_sequence_succeeded && teardown_succeeded &&
            g_submission_after_destroy.load() == 0 &&
            matched_targets == expected_generated_order.size() &&
            waits == g_begin_frame_calls.load(std::memory_order_relaxed) &&
            waits == g_end_frame_calls.load(std::memory_order_relaxed) &&
            waits > application_frames.size() &&
            g_current_acquire_calls.load(std::memory_order_relaxed) >= 5 &&
            g_synthetic_acquire_calls.load(std::memory_order_relaxed) >= 4 &&
            g_waited_display_times.empty() && !g_begun_display_time;
        if (!valid) {
            std::cerr << "SteamVR presenter validation failed: sequence="
                      << frame_sequence_succeeded << " teardown="
                      << teardown_succeeded << " matched=" << matched_targets
                      << " after-destroy=" << g_submission_after_destroy.load()
                      << " waits=" << waits << " begins="
                      << g_begin_frame_calls.load() << " ends="
                      << g_end_frame_calls.load() << '\n';
            return EXIT_FAILURE;
        }
        std::cout << "OpenXR SteamVR continuous-presenter test passed\n";
        return EXIT_SUCCESS;
    }

    // The frame that first names a swapchain as a projection view is the frame
    // that arms generation, and it passes through unchanged: taking the
    // resources between the application's xrEndFrame and the submission that
    // follows would put their creation cost on that frame's deadline. So the
    // first generated submission lands one display period later than the naive
    // schedule, every display time after it moves with it, and the session
    // ends with one generated pair fewer and one more application frame passed
    // through in its place. This holds for every graphics API: the D3D11
    // interop, which also does not exist until that first projection use, is
    // no longer a special case.
    const XrTime arm_shift = -100;
    const std::uint32_t arm_skip = 1U;

    // A is primed while B is already waited, proving that the first generated
    // submission still performs exactly one downstream end.
    if (XR_FAILED(wait_frame(session, &frame_wait_info, &frame_a)) ||
        XR_FAILED(begin_frame(session, &frame_begin_info)) ||
        XR_FAILED(wait_frame(session, &frame_wait_info, &frame_b)) ||
        frame_a.predictedDisplayTime != 100 || frame_b.predictedDisplayTime != 200 ||
        !submit_frame(frame_a.predictedDisplayTime) ||
        !wait_for_queue_idle() ||
        XR_FAILED(begin_frame(session, &frame_begin_info)) ||
        !capture_fresh_application_image() ||
        !submit_frame(frame_b.predictedDisplayTime) ||
        !wait_for_queue_idle()) {
        return EXIT_FAILURE;
    }

    // A failed synthetic release must preserve the original application
    // projection and recover its pending ownership on the following pair.
    if (XR_FAILED(wait_frame(session, &frame_wait_info, &frame_c)) ||
        frame_c.predictedDisplayTime != 400 + arm_shift ||
        XR_FAILED(begin_frame(session, &frame_begin_info)) ||
        !capture_fresh_application_image()) {
        return EXIT_FAILURE;
    }
    g_fail_next_synthetic_release.store(true, std::memory_order_release);
    if (!submit_frame(frame_c.predictedDisplayTime) ||
        !wait_for_queue_idle() ||
        XR_FAILED(wait_frame(session, &frame_wait_info, &frame_d)) ||
        frame_d.predictedDisplayTime != 500 + arm_shift ||
        XR_FAILED(begin_frame(session, &frame_begin_info)) ||
        !capture_fresh_application_image()) {
        return EXIT_FAILURE;
    }

    // The internal current cycle is serialized against a concurrent
    // application wait. shouldRender=false still closes that cycle legally.
    g_next_wait_should_not_render.store(true, std::memory_order_release);
    g_block_atomic_end_time.store(600 + arm_shift, std::memory_order_release);
    g_block_atomic_end.store(true, std::memory_order_release);
    bool frame_d_submit_succeeded = false;
    std::thread frame_d_submit_thread([&] {
        frame_d_submit_succeeded = submit_frame(frame_d.predictedDisplayTime);
    });
    const auto atomic_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!g_atomic_end_entered.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < atomic_deadline) {
        std::this_thread::yield();
    }
    if (!g_atomic_end_entered.load(std::memory_order_acquire)) {
        g_allow_atomic_end_return.store(true, std::memory_order_release);
        frame_d_submit_thread.join();
        return EXIT_FAILURE;
    }

    XrResult frame_e_wait_result = XR_ERROR_RUNTIME_FAILURE;
    const std::uint32_t waits_before_concurrent_application =
        g_wait_frame_calls.load(std::memory_order_acquire);
    std::thread frame_e_wait_thread([&] {
        frame_e_wait_result = wait_frame(session, &frame_wait_info, &frame_e);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const bool internal_sequence_was_atomic =
        g_wait_frame_calls.load(std::memory_order_acquire) ==
        waits_before_concurrent_application;
    g_allow_atomic_end_return.store(true, std::memory_order_release);
    frame_d_submit_thread.join();
    frame_e_wait_thread.join();
    if (!internal_sequence_was_atomic || !frame_d_submit_succeeded ||
        XR_FAILED(frame_e_wait_result) || frame_e.predictedDisplayTime != 700 + arm_shift ||
        !wait_for_queue_idle() ||
        XR_FAILED(begin_frame(session, &frame_begin_info)) ||
        !capture_fresh_application_image()) {
        return EXIT_FAILURE;
    }

    // A failed internal wait occurs only after the synthetic application end.
    // It clears continuity, so the following frame must prime again.
    g_fail_next_wait_frame.store(true, std::memory_order_release);
    if (!submit_frame(frame_e.predictedDisplayTime) ||
        !wait_for_queue_idle() ||
        XR_FAILED(wait_frame(session, &frame_wait_info, &frame_f)) ||
        frame_f.predictedDisplayTime != 800 + arm_shift ||
        XR_FAILED(begin_frame(session, &frame_begin_info)) ||
        !capture_fresh_application_image() ||
        !submit_frame(frame_f.predictedDisplayTime) ||
        !wait_for_queue_idle() ||
        XR_FAILED(wait_frame(session, &frame_wait_info, &frame_g)) ||
        frame_g.predictedDisplayTime != 900 + arm_shift ||
        XR_FAILED(begin_frame(session, &frame_begin_info)) ||
        !capture_fresh_application_image()) {
        return EXIT_FAILURE;
    }

    // FidelityFX must tolerate an occasional slow synthetic downstream end.
    // The NVIDIA-only recoverable cooldown must not suppress its matching
    // internal current-B cycle or clear otherwise valid continuity.
    const std::uint32_t waits_before_slow_pair =
        g_wait_frame_calls.load(std::memory_order_acquire);
    const std::uint32_t begins_before_slow_pair =
        g_begin_frame_calls.load(std::memory_order_acquire);
    const std::uint32_t ends_before_slow_pair =
        g_end_frame_calls.load(std::memory_order_acquire);
    g_delay_end_time.store(frame_g.predictedDisplayTime, std::memory_order_release);
    if (!submit_frame(frame_g.predictedDisplayTime) ||
        !wait_for_queue_idle() ||
        g_wait_frame_calls.load(std::memory_order_acquire) != waits_before_slow_pair + 1 ||
        g_begin_frame_calls.load(std::memory_order_acquire) != begins_before_slow_pair + 1 ||
        g_end_frame_calls.load(std::memory_order_acquire) != ends_before_slow_pair + 2) {
        return EXIT_FAILURE;
    }

    // The following FidelityFX frame remains a pair instead of becoming a
    // three-second original-frame pass-through window.
    if (XR_FAILED(wait_frame(session, &frame_wait_info, &frame_h)) ||
        frame_h.predictedDisplayTime != 1100 + arm_shift ||
        XR_FAILED(begin_frame(session, &frame_begin_info)) ||
        !capture_fresh_application_image() ||
        !submit_frame(frame_h.predictedDisplayTime) ||
        !wait_for_queue_idle()) {
        return EXIT_FAILURE;
    }

    // Continue two more ordinary pairs to prove the slow end did not leave a
    // delayed cooldown or force a fresh-prime discontinuity.
    if (XR_FAILED(wait_frame(session, &frame_wait_info, &frame_i)) ||
        frame_i.predictedDisplayTime != 1300 + arm_shift ||
        XR_FAILED(begin_frame(session, &frame_begin_info)) ||
        !capture_fresh_application_image() ||
        !submit_frame(frame_i.predictedDisplayTime) ||
        !wait_for_queue_idle() ||
        XR_FAILED(wait_frame(session, &frame_wait_info, &frame_j)) ||
        frame_j.predictedDisplayTime != 1500 + arm_shift ||
        XR_FAILED(begin_frame(session, &frame_begin_info)) ||
        !capture_fresh_application_image() ||
        !submit_frame(frame_j.predictedDisplayTime) ||
        !wait_for_queue_idle()) {
        return EXIT_FAILURE;
    }

    // AER+AFW can pipeline a second application wait from another thread just
    // before the first wait's thread calls begin. The second wait must remain
    // outside the runtime until that matching begin has been forwarded.
    g_wait_begin_handoff_calls.store(0, std::memory_order_release);
    g_second_handoff_wait_entered.store(false, std::memory_order_release);
    g_allow_second_handoff_wait_return.store(false, std::memory_order_release);
    g_wait_begin_handoff_mode.store(true, std::memory_order_release);
    if (XR_FAILED(wait_frame(session, &frame_wait_info, &handoff_frame_a)) ||
        handoff_frame_a.predictedDisplayTime != 1700 + arm_shift) {
        g_wait_begin_handoff_mode.store(false, std::memory_order_release);
        return EXIT_FAILURE;
    }

    XrResult second_handoff_wait_result = XR_ERROR_RUNTIME_FAILURE;
    std::thread second_handoff_wait([&] {
        second_handoff_wait_result =
            wait_frame(session, &frame_wait_info, &handoff_frame_b);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const bool second_wait_overtook_begin =
        g_second_handoff_wait_entered.load(std::memory_order_acquire);
    const auto begin_start = std::chrono::steady_clock::now();
    const XrResult first_handoff_begin_result =
        begin_frame(session, &frame_begin_info);
    const auto begin_duration = std::chrono::steady_clock::now() - begin_start;
    g_allow_second_handoff_wait_return.store(true, std::memory_order_release);
    second_handoff_wait.join();
    g_wait_begin_handoff_mode.store(false, std::memory_order_release);

    XrFrameEndInfo handoff_end_info{XR_TYPE_FRAME_END_INFO};
    handoff_end_info.displayTime = handoff_frame_a.predictedDisplayTime;
    handoff_end_info.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    const bool handoff_valid =
        !second_wait_overtook_begin &&
        begin_duration < std::chrono::milliseconds(100) &&
        XR_SUCCEEDED(first_handoff_begin_result) &&
        XR_SUCCEEDED(second_handoff_wait_result) &&
        handoff_frame_b.predictedDisplayTime == 1800 + arm_shift &&
        XR_SUCCEEDED(end_frame(session, &handoff_end_info)) &&
        XR_SUCCEEDED(begin_frame(session, &frame_begin_info));
    handoff_end_info.displayTime = handoff_frame_b.predictedDisplayTime;
    if (!handoff_valid || XR_FAILED(end_frame(session, &handoff_end_info)) ||
        XR_FAILED(end_session(session)) ||
        XR_FAILED(destroy_swapchain(swapchain)) ||
        XR_FAILED(destroy_session(session)) ||
        XR_FAILED(destroy_instance(instance))) {
        return EXIT_FAILURE;
    }

    FreeLibrary(module);
    std::ifstream log_stream(argv[2]);
    std::ostringstream log_text;
    log_text << log_stream.rdbuf();
    const std::string log = log_text.str();
    // Which display time carries the first generated pair is not a property of
    // the layer worth pinning. The private swapchains are taken when a
    // projection layer first names an application swapchain, so the frame that
    // arms is itself a prime and the first pair is the one after it, and the
    // first synthetic in the log is not necessarily one whose internal cycle
    // completes - a failed synthetic release or a failed internal wait leaves
    // one standing alone. Walk the synthetics until one is followed by its own
    // internal current cycle with nothing in between; what the assertions below
    // check is that the cycle follows the synthetic and carries the next
    // display time. Every locate in the session is pinned separately by
    // expected_locate_times, which is what proves the internal cycle locates no
    // views of its own.
    const std::string synthetic_prefix =
        "[XRFG-FAKE] downstream end frame target=synthetic time=";
    const std::string locate_marker = "[XRFG-FAKE] downstream locate views";
    std::size_t first_synthetic_end = std::string::npos;
    std::size_t first_internal_wait = std::string::npos;
    std::size_t first_internal_begin = std::string::npos;
    std::size_t first_current_end = std::string::npos;
    for (std::size_t candidate = log.find(synthetic_prefix);
         candidate != std::string::npos;
         candidate =
             log.find(synthetic_prefix, candidate + synthetic_prefix.size())) {
        const std::size_t value_begin = candidate + synthetic_prefix.size();
        std::size_t value_end = value_begin;
        long long synthetic_time = 0;
        while (value_end < log.size() && log[value_end] >= '0' &&
               log[value_end] <= '9') {
            synthetic_time = synthetic_time * 10 + (log[value_end] - '0');
            ++value_end;
        }
        if (value_end == value_begin) {
            continue;
        }
        const std::string internal_time = std::to_string(synthetic_time + 100);
        const std::size_t current_end = log.find(
            "[XRFG-FAKE] downstream end frame target=current time=" +
                internal_time,
            candidate);
        if (current_end == std::string::npos) {
            continue;
        }
        // An application frame always locates views before it submits, so a
        // locate between the two ends means this current came from the
        // application rather than from the synthetic's internal cycle.
        if (log.find(locate_marker, candidate) < current_end) {
            continue;
        }
        first_synthetic_end = candidate;
        first_current_end = current_end;
        first_internal_wait = log.find(
            "[XRFG-FAKE] downstream wait frame time=" + internal_time,
            candidate);
        first_internal_begin = log.find(
            "[XRFG-FAKE] downstream begin frame time=" + internal_time,
            candidate);
        break;
    }

    std::vector<EndFrameRecord> end_records;
    {
        std::scoped_lock lock(g_end_records_mutex);
        end_records = g_end_records;
    }
    std::vector<LocateViewsRecord> locate_records;
    {
        std::scoped_lock lock(g_locate_records_mutex);
        locate_records = g_locate_records;
    }
    const auto nearly_equal = [](float actual, float expected) {
        return std::fabs(actual - expected) <= 1.0e-5F;
    };
    const auto pose_matches = [&](const XrPosef& actual, const XrPosef& expected) {
        return nearly_equal(actual.orientation.x, expected.orientation.x) &&
               nearly_equal(actual.orientation.y, expected.orientation.y) &&
               nearly_equal(actual.orientation.z, expected.orientation.z) &&
               nearly_equal(actual.orientation.w, expected.orientation.w) &&
               nearly_equal(actual.position.x, expected.position.x) &&
               nearly_equal(actual.position.y, expected.position.y) &&
               nearly_equal(actual.position.z, expected.position.z);
    };
    const auto fov_matches = [&](const XrFovf& actual, const XrFovf& expected) {
        return nearly_equal(actual.angleLeft, expected.angleLeft) &&
               nearly_equal(actual.angleRight, expected.angleRight) &&
               nearly_equal(actual.angleUp, expected.angleUp) &&
               nearly_equal(actual.angleDown, expected.angleDown);
    };
    const XrView located_reference = fake_view_for_time(100, 0);
    const XrView submitted_reference = fake_submitted_view_for_time(100, 0);
    const bool submitted_camera_differs_from_locate =
        !pose_matches(submitted_reference.pose, located_reference.pose) &&
        !fov_matches(submitted_reference.fov, located_reference.fov);
    const auto record_matches = [&](std::size_t index,
                                    XrTime time,
                                    SubmittedTarget target,
                                    std::uint32_t layer_count,
                                    XrTime metadata_time) {
        if (index >= end_records.size() ||
            end_records[index].display_time != time ||
            end_records[index].target != target ||
            end_records[index].layer_count != layer_count) {
            return false;
        }
        if (layer_count == 0) {
            return end_records[index].space == XR_NULL_HANDLE;
        }
        if (end_records[index].space != g_space) {
            return false;
        }
        if (g_double_wide_mode &&
            (end_records[index].image_rects[0].offset.x != 0 ||
             end_records[index].image_rects[0].extent.width != 4 ||
             end_records[index].image_rects[1].offset.x != 4 ||
             end_records[index].image_rects[1].extent.width != 4)) {
            return false;
        }
        for (std::uint32_t view_index = 0; view_index < 2; ++view_index) {
            const XrView expected = fake_submitted_view_for_time(
                metadata_time,
                view_index);
            if (!pose_matches(end_records[index].poses[view_index], expected.pose) ||
                !fov_matches(end_records[index].fovs[view_index], expected.fov)) {
                return false;
            }
        }
        return true;
    };

    struct ExpectedEnd {
        XrTime display_time;
        SubmittedTarget target;
        std::uint32_t layer_count;
        XrTime metadata_time;
    };

    // The first frame arms and passes through, the second one primes, and the
    // pair after that is the first generated one. Every submission from the
    // failed-synthetic-release frame onwards therefore carries arm_shift.
    std::vector<ExpectedEnd> expected_ends{
        {100, SubmittedTarget::original, 1, 100},
        {200, SubmittedTarget::current, 1, 200},
    };
    for (const ExpectedEnd& record : std::initializer_list<ExpectedEnd>{
             {400, SubmittedTarget::original, 1, 400},
             {500, SubmittedTarget::synthetic, 1, 500},
             {600, SubmittedTarget::none, 0, 0},
             {700, SubmittedTarget::synthetic, 1, 700},
             {800, SubmittedTarget::current, 1, 800},
             {900, SubmittedTarget::synthetic, 1, 900},
             {1000, SubmittedTarget::current, 1, 900},
             {1100, SubmittedTarget::synthetic, 1, 1100},
             {1200, SubmittedTarget::current, 1, 1100},
             {1300, SubmittedTarget::synthetic, 1, 1300},
             {1400, SubmittedTarget::current, 1, 1300},
             {1500, SubmittedTarget::synthetic, 1, 1500},
             {1600, SubmittedTarget::current, 1, 1500},
             {1700, SubmittedTarget::none, 0, 0},
             {1800, SubmittedTarget::none, 0, 0},
         }) {
        expected_ends.push_back(ExpectedEnd{
            record.display_time + arm_shift,
            record.target,
            record.layer_count,
            record.metadata_time == 0 ? 0 : record.metadata_time + arm_shift,
        });
    }

    bool frame_outputs_valid = end_records.size() == expected_ends.size();
    for (std::size_t index = 0;
         frame_outputs_valid && index < expected_ends.size();
         ++index) {
        frame_outputs_valid = record_matches(index,
                                             expected_ends[index].display_time,
                                             expected_ends[index].target,
                                             expected_ends[index].layer_count,
                                             expected_ends[index].metadata_time);
    }

    const std::array<XrTime, 10> expected_locate_times{
        100,
        200,
        400 + arm_shift,
        500 + arm_shift,
        700 + arm_shift,
        800 + arm_shift,
        900 + arm_shift,
        1100 + arm_shift,
        1300 + arm_shift,
        1500 + arm_shift,
    };
    bool locate_sequence_valid = locate_records.size() == expected_locate_times.size();
    for (std::size_t index = 0;
         locate_sequence_valid && index < expected_locate_times.size();
         ++index) {
        locate_sequence_valid =
            locate_records[index].display_time == expected_locate_times[index] &&
            locate_records[index].space == g_space &&
            locate_records[index].view_configuration_type ==
                XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    }

    const bool valid =
        frame_outputs_valid &&
        locate_sequence_valid &&
        submitted_camera_differs_from_locate &&
        log.find("[XRFG-V") == std::string::npos &&
        first_synthetic_end != std::string::npos &&
        first_internal_wait != std::string::npos &&
        first_internal_begin != std::string::npos &&
        first_current_end != std::string::npos &&
        first_synthetic_end < first_internal_wait &&
        first_internal_wait < first_internal_begin &&
        first_internal_begin < first_current_end &&
        count_occurrences(log, "[XRFG-FAKE] downstream release entered") == 14 &&
        count_occurrences(log, "[XRFG-FAKE] downstream end frame target=current") == 7 - arm_skip &&
        count_occurrences(log, "[XRFG-FAKE] downstream end frame target=synthetic") == 7 - arm_skip &&
        count_occurrences(log, "[XRFG-FAKE] downstream end frame target=original") == 1 + arm_skip &&
        count_occurrences(log, "[XRFG-FAKE] downstream end frame target=none") == 3 &&
        count_occurrences(log, "[XRFG-FAKE] downstream locate views") == 10 &&
        g_wait_frame_calls.load(std::memory_order_relaxed) == 19 - arm_skip &&
        g_begin_frame_calls.load(std::memory_order_relaxed) == 19 - arm_skip &&
        g_end_frame_calls.load(std::memory_order_relaxed) == 18 - arm_skip &&
        g_locate_views_calls.load(std::memory_order_relaxed) == 10 &&
        // One application swapchain, two current slots, and however many
        // synthetic slots this depth needs. Every private swapchain created is
        // destroyed, which is the part that must hold at either depth.
        g_synthetic_private_creates.load(std::memory_order_relaxed) ==
            (g_deep_pipeline ? 2U : 1U) &&
        g_create_swapchain_calls.load(std::memory_order_relaxed) ==
            3 + g_synthetic_private_creates.load(std::memory_order_relaxed) &&
        g_destroy_swapchain_calls.load(std::memory_order_relaxed) ==
            g_create_swapchain_calls.load(std::memory_order_relaxed) &&
        g_application_release_calls.load(std::memory_order_relaxed) == 14 &&
        g_current_acquire_calls.load(std::memory_order_relaxed) == 10 - arm_skip &&
        g_current_wait_calls.load(std::memory_order_relaxed) == 10 - arm_skip &&
        g_current_release_calls.load(std::memory_order_relaxed) == 10 - arm_skip &&
        g_synthetic_acquire_calls.load(std::memory_order_relaxed) == 8 - arm_skip &&
        g_synthetic_wait_calls.load(std::memory_order_relaxed) == 8 - arm_skip &&
        g_synthetic_release_calls.load(std::memory_order_relaxed) == 9 - arm_skip &&
        g_waited_display_times.empty() &&
        !g_begun_display_time &&
        g_current_create_info_valid.load(std::memory_order_acquire) &&
        g_synthetic_create_info_valid.load(std::memory_order_acquire);
    if (!valid) {
        std::cerr << "call-chain validation failed: outputs="
                  << frame_outputs_valid << " locate=" << locate_sequence_valid
                  << " releases=" << g_application_release_calls.load()
                  << " current=" << g_current_acquire_calls.load() << '/'
                  << g_current_wait_calls.load() << '/'
                  << g_current_release_calls.load()
                  << " synthetic=" << g_synthetic_acquire_calls.load() << '/'
                  << g_synthetic_wait_calls.load() << '/'
                  << g_synthetic_release_calls.load()
                  << " waits=" << g_wait_frame_calls.load()
                  << " begins=" << g_begin_frame_calls.load()
                  << " ends=" << g_end_frame_calls.load()
                  << " locates=" << g_locate_views_calls.load() << '\n';
        return EXIT_FAILURE;
    }

    std::cout << (g_double_wide_mode
                      ? "OpenXR double-wide fake-runtime call-chain test passed\n"
                      : "OpenXR layer fake-runtime call-chain test passed\n");
    return EXIT_SUCCESS;
}
