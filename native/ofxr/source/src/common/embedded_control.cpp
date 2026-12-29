#include "xrfg/embedded_control.hpp"
#include "xrfg/bridge_flight_logger.hpp"
#include "xrfg/hud_fix_report.hpp" // HUD fix
#include "xrfg/implicit_layer.hpp"
#include <windows.h>
#include <map>
#include <mutex>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <thread>

namespace xrfg::embedded {
namespace {
std::filesystem::path directory() {
    HMODULE module{};
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&directory), &module);
    wchar_t path[32768]{};
    GetModuleFileNameW(module, path, 32768);
    return std::filesystem::path(path).parent_path();
}
const std::filesystem::path& ini() { static auto path = directory() / L"ofxr_bridge.ini"; return path; }
struct Receipt { std::uint64_t revision{}; bool enabled{}; long error{}; };
struct Control {
    std::mutex mutex;
    // DCS Control (0066): held around a request's ini writes and a live read
    // with its adoption, never by a frame thread (snapshot takes only mutex),
    // so a live read never sees a request's writes half done.
    std::mutex io_mutex;
    Settings settings;
    std::uint64_t revision{1}, next_id{1};
    std::int32_t occlusion_aware{-1}; // DCS Control (0066): Snapshot::occlusion_aware
    std::int64_t fg_quality{-1}; // DCS Control (0104): Snapshot::fg_quality
    bool native{}; // DCS Control (0228): Snapshot::native
    FgMode key_override{FgMode::none}; // DCS Control (0228): key_multiplier_override
    std::map<std::uint64_t, Receipt> sessions;
    Control() {
        const auto options = implicit_layer::read_nvidia_options(directory());
        settings.backend = static_cast<int>(implicit_layer::read_flow_backend(directory()));
        settings.preset = static_cast<int>(options.preset);
        settings.scale = static_cast<int>(options.input_scale);
        settings.backward = options.bidirectional;
        settings.enabled = GetPrivateProfileIntW(L"ofxr", L"enabled", 1, ini().c_str()) != 0;
        wchar_t motion[16]{};
        GetPrivateProfileStringW(L"ofxr", L"motion_vectors", L"off", motion, 16, ini().c_str());
        settings.motion_vectors = _wcsicmp(motion, L"dlss") == 0 ? 1 : 0;
        native = GetPrivateProfileIntW(L"ofxr", L"native_frame_gen", 0, ini().c_str()) != 0; // DCS Control (0228)
    }
};
Control& control() { static Control state; return state; }
// DCS Control (0228): Control::native and key_override for the frame thread.
std::atomic<bool> g_native{false};
std::atomic<std::uint32_t> g_key_override{0};
void publish_fg_mode(const Control& c) noexcept {
    g_native.store(c.native, std::memory_order_release);
    g_key_override.store(static_cast<std::uint32_t>(c.key_override), std::memory_order_release);
}
bool write(const wchar_t* section, const wchar_t* key, const wchar_t* value) {
    return WritePrivateProfileStringW(section, key, value, ini().c_str()) != FALSE;
}
constexpr const wchar_t* positions[]{L"off", L"upper_left", L"upper_right", L"lower_left", L"lower_right"};
}
Snapshot snapshot() {
    auto& c = control(); std::scoped_lock lock(c.mutex);
    Snapshot s; s.desired = c.settings; s.revision = c.revision;
    s.occlusion_aware = c.occlusion_aware; // DCS Control (0066)
    s.fg_quality = c.fg_quality; // DCS Control (0104)
    s.native = c.native; // DCS Control (0228)
    s.sessions = static_cast<unsigned>(c.sessions.size());
    for (auto& [id, r] : c.sessions) {
        if (r.revision != c.revision) ++s.pending;
        else if (r.error) { ++s.errors; s.last_error = r.error; }
        else if (r.enabled) ++s.ready;
        else ++s.bypass;
    }
    return s;
}
bool request(Settings s) {
    if (s.backend < 0 || s.backend > 1 || s.preset < 0 || s.preset > 2 ||
        s.scale < 0 || s.scale > 2 || s.motion_vectors < 0 || s.motion_vectors > 1 ||
        s.frame_generation != 0) return false;
    auto& c = control();
    std::scoped_lock io_lock(c.io_mutex); // DCS Control (0066)
    std::scoped_lock lock(c.mutex);
    const auto old = c.settings;
    bool ok = true;
    // Do not rewrite diagnostics, comments, or unrelated configuration.
    if (old.enabled != s.enabled) ok &= write(L"ofxr", L"enabled", s.enabled ? L"1" : L"0");
    if (old.backend != s.backend) ok &= write(L"ofxr", L"backend", s.backend ? L"nvidia" : L"fidelityfx");
    const wchar_t* presets[]{L"slow", L"medium", L"fast"};
    const wchar_t* scales[]{L"100", L"75", L"50"};
    if (old.preset != s.preset) ok &= write(L"ofxr", L"nvidia_preset", presets[s.preset]);
    if (old.scale != s.scale) ok &= write(L"ofxr", L"nvidia_input_scale", scales[s.scale]);
    if (old.backward != s.backward) ok &= write(L"ofxr", L"nvidia_bidirectional", s.backward ? L"1" : L"0");
    if (old.motion_vectors != s.motion_vectors) ok &= write(L"ofxr", L"motion_vectors", s.motion_vectors ? L"dlss" : L"off");
    if (old != s) { c.settings = s; ++c.revision; }
    return ok;
}
// DCS Control (0228).
bool native_requested() noexcept {
    // Before any session read the ini (no Control yet), the ini's value is read once.
    static const bool ready = (publish_fg_mode(control()), true);
    static_cast<void>(ready);
    return g_native.load(std::memory_order_acquire);
}
FgMode key_multiplier_override() noexcept {
    return static_cast<FgMode>(g_key_override.load(std::memory_order_acquire));
}
void request_fg_mode_from_key(FgMode mode) {
    if (mode == FgMode::none) return;
    auto& c = control(); std::scoped_lock lock(c.mutex);
    const bool native = mode == FgMode::native;
    if (!native) c.key_override = mode;
    if (c.native != native) { c.native = native; ++c.revision; }
    publish_fg_mode(c);
}
bool adopt_live_fg_mode(bool native, bool changed_mode) {
    if (!changed_mode) return false;
    auto& c = control(); std::scoped_lock lock(c.mutex);
    c.key_override = FgMode::none;
    const bool revised = c.native != native;
    if (revised) { c.native = native; ++c.revision; }
    publish_fg_mode(c);
    return revised;
}

// HUD fix: see hud_fix_state.
namespace {
constexpr std::uint32_t kHudFixBit = implicit_layer::kFgQualityKeys.back().bit;
static_assert(kHudFixBit == 512U);
std::atomic<int> g_hud_fix_state{-1}; // of the quality keys in force; -1: nothing has read the ini
}
int hud_fix_state() noexcept { return g_hud_fix_state.load(std::memory_order_acquire); }

std::uint64_t attach() { auto& c = control(); std::scoped_lock lock(c.mutex); auto id = c.next_id++; c.sessions.emplace(id, Receipt{}); return id; }
void detach(std::uint64_t id) { auto& c = control(); std::scoped_lock lock(c.mutex); c.sessions.erase(id); }
void applied(std::uint64_t id, std::uint64_t revision, bool enabled, long error) {
    auto& c = control(); std::scoped_lock lock(c.mutex);
    if (auto it = c.sessions.find(id); it != c.sessions.end()) it->second = {revision, enabled, error};
}
bool logging_setting() { return GetPrivateProfileIntW(L"diagnostics", L"logging_enabled", 0, ini().c_str()) != 0; }
bool set_logging_setting(bool enabled) { return write(L"diagnostics", L"logging_enabled", enabled ? L"1" : L"0"); }
int overlay_setting() {
    wchar_t value[32]{}; GetPrivateProfileStringW(L"overlay", L"position", L"upper_right", value, 32, ini().c_str());
    for (int i = 0; i < 5; ++i) if (_wcsicmp(value, positions[i]) == 0) return i;
    return 2;
}
bool set_overlay_setting(int position) { return position >= 0 && position < 5 && write(L"overlay", L"position", positions[position]); }

// DCS Control (0066).
LiveAdoption adopt_live(const LiveFlow& flow, bool first) {
    LiveAdoption result;
    if (flow.preset < 0 || flow.preset > 2 || flow.scale < 0 || flow.scale > 2 || flow.occlusion_aware > 1U)
        return result;
    auto& c = control(); std::scoped_lock lock(c.mutex);
    result.before = {c.settings.preset, c.settings.scale, c.settings.backward,
        c.occlusion_aware >= 0 || !first ? static_cast<std::uint32_t>(std::max(c.occlusion_aware, 0))
                                         : flow.occlusion_aware,
        // DCS Control (0104): as occlusion_aware.
        c.fg_quality >= 0 || !first ? static_cast<std::uint32_t>(std::max<std::int64_t>(c.fg_quality, 0))
                                    : flow.fg_quality};
    result.after = flow;
    if (result.before.preset != flow.preset) result.keys |= kLivePreset;
    if (result.before.scale != flow.scale) result.keys |= kLiveScale;
    if (result.before.backward != flow.backward) result.keys |= kLiveBidirectional;
    if (result.before.occlusion_aware != flow.occlusion_aware) result.keys |= kLiveOcclusion;
    if (result.before.fg_quality != flow.fg_quality) result.keys |= kLiveFgQuality; // DCS Control (0104)
    c.occlusion_aware = static_cast<std::int32_t>(flow.occlusion_aware);
    c.fg_quality = static_cast<std::int64_t>(flow.fg_quality);
    g_hud_fix_state.store((flow.fg_quality & kHudFixBit) != 0 ? 1 : 0, std::memory_order_release); // HUD fix
    if (result.keys != 0) {
        c.settings.preset = flow.preset;
        c.settings.scale = flow.scale;
        c.settings.backward = flow.backward;
        ++c.revision;
    }
    result.revision = c.revision;
    return result;
}

std::uint64_t live_flow_code(const LiveFlow& flow) noexcept {
    constexpr std::uint64_t percent[]{100, 75, 50};
    return static_cast<std::uint64_t>(flow.preset & 0xFF) |
        (flow.scale >= 0 && flow.scale <= 2 ? percent[flow.scale] << 8 : 0ULL) |
        (flow.backward ? 1ULL << 16 : 0ULL) |
        (static_cast<std::uint64_t>(flow.occlusion_aware & 0xFFU) << 24) |
        (static_cast<std::uint64_t>(flow.fg_quality & 0xFFFFU) << 32); // DCS Control (0104)
}

namespace {
LiveFlow live_flow_of(const implicit_layer::OfxrSectionValues& values) noexcept {
    return {static_cast<int>(values.nvidia.preset), static_cast<int>(values.nvidia.input_scale),
        values.nvidia.bidirectional, values.occlusion_aware, values.fg_quality};
}
// DCS Control (0095): diag_vram's place in kOfxrStartOnlyKeys (its bit stays
// in the list, so the live_settings record's bits keep their meaning; it is
// masked out of result=2 and reported by result=3 instead).
constexpr std::size_t diag_vram_index() noexcept {
    for (std::size_t i = 0; i < implicit_layer::kOfxrStartOnlyKeys.size(); ++i) {
        const wchar_t* key = implicit_layer::kOfxrStartOnlyKeys[i];
        const wchar_t* want = L"diag_vram";
        std::size_t k = 0;
        while (key[k] != 0 && key[k] == want[k]) ++k;
        if (key[k] == 0 && want[k] == 0) return i;
    }
    return implicit_layer::kOfxrStartOnlyKeys.size();
}
constexpr std::size_t kDiagVramIndex = diag_vram_index();
static_assert(kDiagVramIndex < implicit_layer::kOfxrStartOnlyKeys.size(), "diag_vram is in kOfxrStartOnlyKeys");
std::atomic<int> g_live_diag_vram{-1};
std::atomic<int> g_live_busy_wait_us{-1}; // DCS Control (0145)
std::atomic<int> g_live_prime_busy_wait_us{-1}; // DCS Control (0256)
std::atomic<int> g_live_cold_busy_wait_us{-1}; // DCS Control (0256)
std::atomic<int> g_live_submission_trace{-1}; // DCS Control (0216)
// DCS Control (0099): foveated_single_layer, the last of kOfxrStartOnlyKeys.
constexpr std::size_t kFoveatedSingleLayerIndex = implicit_layer::kOfxrStartOnlyKeys.size() - 1;
static_assert(implicit_layer::kOfxrStartOnlyKeys[kFoveatedSingleLayerIndex][0] == L'f' &&
                  implicit_layer::kOfxrStartOnlyKeys[kFoveatedSingleLayerIndex][8] == L'_' &&
                  implicit_layer::kOfxrStartOnlyKeys[kFoveatedSingleLayerIndex][9] == L's',
    "foveated_single_layer is the last of kOfxrStartOnlyKeys");
std::atomic<int> g_live_foveated_single_layer{-1};
}

int live_diag_vram() noexcept { return g_live_diag_vram.load(std::memory_order_acquire); }
std::atomic<int> g_live_release_offset_unfit{-1}; // DCS Control (0237)
std::atomic<int> g_live_triple_depth_keep{-1}; // DCS Control (0257)
int live_release_offset_unfit() noexcept { return g_live_release_offset_unfit.load(std::memory_order_acquire); } // 0237
int live_triple_depth_keep() noexcept { return g_live_triple_depth_keep.load(std::memory_order_acquire); } // 0257
int live_busy_wait_us() noexcept { return g_live_busy_wait_us.load(std::memory_order_acquire); } // 0145
int live_prime_busy_wait_us() noexcept { return g_live_prime_busy_wait_us.load(std::memory_order_acquire); } // 0256
int live_cold_busy_wait_us() noexcept { return g_live_cold_busy_wait_us.load(std::memory_order_acquire); } // 0256
int live_submission_trace() noexcept { return g_live_submission_trace.load(std::memory_order_acquire); } // 0216
int live_foveated_single_layer() noexcept { return g_live_foveated_single_layer.load(std::memory_order_acquire); }
// DCS Control (0220): see live_free_cadence.
namespace {
std::atomic<int> g_live_free_cadence{-1};
}
int live_free_cadence() noexcept { return g_live_free_cadence.load(std::memory_order_acquire); }
namespace {
std::atomic<EdgeLeadKeys> g_live_edge_lead{};
static_assert(std::atomic<EdgeLeadKeys>::is_always_lock_free);
}
EdgeLeadKeys read_edge_lead(const std::filesystem::path& ini) noexcept {
    // GetPrivateProfileIntW's result is unsigned, and the light time may be negative.
    const auto number = [&](const wchar_t* key) { return static_cast<int>(GetPrivateProfileIntW(L"ofxr", key, 0, ini.c_str())); };
    const int mode = number(L"edge_lead");
    return {static_cast<std::uint8_t>(mode == 1 || mode == 2 ? mode : 0),
            static_cast<std::uint8_t>(std::clamp(number(L"edge_rim"), 0, 4)),
            static_cast<std::int16_t>(std::clamp(number(L"edge_lead_light_ms"), -30, 60))};
}
EdgeLeadKeys live_edge_lead() noexcept { return g_live_edge_lead.load(std::memory_order_relaxed); }
std::atomic<int> g_live_presenter_priority{-1}; // DCS Control (0262)
int live_presenter_priority() noexcept { return g_live_presenter_priority.load(std::memory_order_acquire); } // 0262

// DCS Control (0149): the overlay's ini values as the newest watcher read them;
// see live_overlay_ini. `watchers` counts the watchers alive: with none left
// the reading is dropped, and an overlay reads the file itself again.
namespace {
struct LiveOverlayIni {
    std::mutex mutex;
    OverlayIniValues values;
    bool known{};
    int watchers{};
};
LiveOverlayIni& live_overlay() { static LiveOverlayIni state; return state; }
// `values` null: no reading.
void publish_live_overlay(const OverlayIniValues* values) noexcept {
    try {
        auto& overlay = live_overlay();
        std::scoped_lock lock(overlay.mutex);
        overlay.known = values != nullptr;
        if (values != nullptr) overlay.values = *values;
    } catch (...) {
    }
}
}

// DCS Control (0157): the frame multiplier's two keys as the newest watcher
// read them; see live_frame_multiplier_ini. Dropped with the overlay's
// reading when the last watcher goes.
namespace {
struct LiveMultiplierIni {
    std::mutex mutex;
    LiveFrameMultiplierIni values;
    bool known{};
};
LiveMultiplierIni& live_multiplier() { static LiveMultiplierIni state; return state; }
void publish_live_multiplier(const LiveFrameMultiplierIni* values) noexcept {
    try {
        auto& multiplier = live_multiplier();
        std::scoped_lock lock(multiplier.mutex);
        multiplier.known = values != nullptr;
        if (values != nullptr) multiplier.values = *values;
    } catch (...) {
    }
}
}

bool live_frame_multiplier_ini(LiveFrameMultiplierIni& values) noexcept {
    try {
        auto& multiplier = live_multiplier();
        std::scoped_lock lock(multiplier.mutex);
        if (!multiplier.known) return false;
        values = multiplier.values;
        return true;
    } catch (...) {
        return false;
    }
}

bool live_overlay_ini(OverlayIniValues& values) noexcept {
    try {
        auto& overlay = live_overlay();
        std::scoped_lock lock(overlay.mutex);
        if (!overlay.known) return false;
        values = overlay.values;
        return true;
    } catch (...) {
        return false;
    }
}

struct LiveIniWatcher::Impl {
    std::filesystem::path directory, ini;
    std::mutex mutex;
    std::condition_variable wake;
    bool stop{};
    std::thread thread;
    // The poll thread's own, after the constructor.
    bool stamped{};
    FILETIME last_write{};
    std::uint64_t last_size{};
    bool baseline_known{};
    std::array<std::wstring, implicit_layer::kOfxrStartOnlyKeys.size()> baseline{};
    std::uint32_t start_only_logged{};
    bool overlay_published{}; // DCS Control (0149)
    bool multiplier_published{}; // DCS Control (0157)
    int fg_mode_bits{-1}; // DCS Control (0228): the three mode keys at the last read
    HudFixTeller hud_fix_teller; // HUD fix: what the frame generation log has been told

    // DCS Control (0149): one more watcher alive; the last one gone drops the
    // overlay's reading.
    Impl() {
        auto& overlay = live_overlay();
        std::scoped_lock lock(overlay.mutex);
        ++overlay.watchers;
    }
    ~Impl() {
        try {
            auto& overlay = live_overlay();
            std::scoped_lock lock(overlay.mutex);
            if (--overlay.watchers <= 0) {
                overlay.watchers = 0;
                overlay.known = false;
                publish_live_multiplier(nullptr); // DCS Control (0157)
                g_live_free_cadence.store(-1, std::memory_order_release); // DCS Control (0220)
                g_live_edge_lead.store({}, std::memory_order_relaxed);
            }
        } catch (...) {
        }
    }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    // DCS Control (0149): the overlay's three values, read as the overlay read
    // them (read_overlay_ini_values), here instead of on its frame thread.
    void publish_overlay() noexcept {
        OverlayIniValues overlay;
        read_overlay_ini_values(ini, overlay, true);
        publish_live_overlay(&overlay);
        overlay_published = true;
    }

    // DCS Control (0157): the frame multiplier's keys from a read of the
    // [ofxr] section (found or not), for apply_live_frame_multiplier.
    void publish_multiplier(const implicit_layer::OfxrSectionValues& values) noexcept {
        LiveFrameMultiplierIni multiplier;
        multiplier.found = values.found;
        multiplier.triple_frame_gen = values.triple_frame_gen;
        multiplier.adaptive_frame_gen = values.adaptive_frame_gen;
        publish_live_multiplier(&multiplier);
        multiplier_published = true;
    }

    // DCS Control (0216): the submission trace's switch (the ini key or the
    // flag file next to the layer), looked at on every poll, whether or not the
    // ini changed (the flag file is not the ini), as the render thread looked
    // at it every two seconds before.
    void publish_submission_trace() noexcept {
        try {
            std::error_code error;
            const bool wanted =
                GetPrivateProfileIntW(L"ofxr", L"dev_submission_trace", 0, ini.c_str()) != 0 ||
                std::filesystem::exists(directory / L"ofxr_submission_trace.flag", error);
            g_live_submission_trace.store(wanted ? 1 : 0, std::memory_order_release);
        } catch (...) {
        }
    }

    // HUD fix: its records in the frame generation log, as the other settings'
    // and only with that log on (HudFixTeller, hud_fix_report.hpp).
    void log_hud_fix() noexcept {
        if (!bridge_flight_logger().enabled()) return;
        hud_fix_teller.tell(hud_fix_report(), hud_fix_state(), GetTickCount64(), [](std::int64_t result, std::uint64_t first, std::uint64_t second, std::uint64_t third) {
                bridge_flight_logger().event(BridgeFlightOperation::live_settings, result, first, second, third);
            });
    }

    void poll(bool first) noexcept {
        publish_submission_trace(); // DCS Control (0216)
        log_hud_fix(); // HUD fix
        try {
            WIN32_FILE_ATTRIBUTE_DATA data{};
            if (!GetFileAttributesExW(ini.c_str(), GetFileExInfoStandard, &data)) {
                // DCS Control (0149): no file, no reading: the overlay reads
                // (its defaults) itself, as it did before.
                publish_live_overlay(nullptr);
                overlay_published = false;
                // DCS Control (0157): and none for the frame multiplier: its
                // poll reads the (missing) file itself, as before.
                publish_live_multiplier(nullptr);
                multiplier_published = false;
                return;
            }
            const std::uint64_t size =
                (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            if (stamped && CompareFileTime(&data.ftLastWriteTime, &last_write) == 0 && size == last_size) {
                // DCS Control (0149): back after a poll that found no file.
                if (!overlay_published) publish_overlay();
                // DCS Control (0157): likewise, with one read of the section.
                if (!multiplier_published) {
                    auto& c = control();
                    std::scoped_lock io_lock(c.io_mutex);
                    publish_multiplier(implicit_layer::read_ofxr_section(directory));
                }
                return;
            }
            auto& c = control();
            implicit_layer::OfxrSectionValues values;
            LiveAdoption adoption;
            {
                std::scoped_lock io_lock(c.io_mutex);
                // DCS Control (0149): whenever the file changed, before the
                // [ofxr] section is looked at (a file without one is read
                // again at the next poll, this included).
                publish_overlay();
                values = implicit_layer::read_ofxr_section(directory);
                // DCS Control (0157): this read is the frame multiplier's too,
                // a read without a section included (its poll skips it).
                publish_multiplier(values);
                // No section (a file being written in place): read again next time.
                if (!values.found) return;
                adoption = adopt_live(live_flow_of(values), first);
            }
            stamped = true;
            last_write = data.ftLastWriteTime;
            last_size = size;
            if (adoption.keys != 0) {
                // live_settings result=1 (bridge_flight_logger.hpp).
                bridge_flight_logger().event(BridgeFlightOperation::live_settings, 1,
                    live_flow_code(adoption.after), live_flow_code(adoption.before),
                    static_cast<std::uint64_t>(adoption.keys) | (adoption.revision << 32));
            }
            // DCS Control (0228): the frame generation mode. native_frame_gen
            // with the multiplier's two keys: when one of the three changed
            // (or a session's first read), native follows the ini and the
            // key's override is dropped (the app's choice wins). live_settings
            // result=228: a= the new bits (1 triple_frame_gen, 2
            // adaptive_frame_gen, 4 native_frame_gen), b= the old, c= 1 when
            // Native changed (a revision); none for the first read.
            {
                const bool native_ini = GetPrivateProfileIntW(L"ofxr", L"native_frame_gen", 0, ini.c_str()) != 0;
                const int bits = (values.triple_frame_gen ? 1 : 0) | (values.adaptive_frame_gen ? 2 : 0) | (native_ini ? 4 : 0);
                const bool changed_mode = first || fg_mode_bits < 0 || bits != fg_mode_bits;
                const bool revised = adopt_live_fg_mode(native_ini, changed_mode);
                if (!first && fg_mode_bits >= 0 && bits != fg_mode_bits) {
                    bridge_flight_logger().event(BridgeFlightOperation::live_settings, 228,
                        static_cast<std::uint64_t>(bits), static_cast<std::uint64_t>(fg_mode_bits), revised ? 1U : 0U);
                }
                fg_mode_bits = bits;
            }
            // DCS Control (0095): diag_vram, read as GetPrivateProfileIntW reads
            // it (a missing key: 0). live_settings result=3: a= the new value,
            // b= the one before (bridge_flight_logger.hpp); none for the first read.
            const int diag_vram = _wtoi(values.start_only[kDiagVramIndex].c_str()) != 0 ? 1 : 0;
            const int diag_vram_before = g_live_diag_vram.exchange(diag_vram, std::memory_order_acq_rel);
            if (diag_vram_before >= 0 && diag_vram_before != diag_vram) {
                bridge_flight_logger().event(BridgeFlightOperation::live_settings, 3,
                    static_cast<std::uint64_t>(diag_vram), static_cast<std::uint64_t>(diag_vram_before), 0);
            }
            // DCS Control (0145): busy_wait_us, read as GetPrivateProfileIntW
            // reads it (a missing key: 0). live_settings result=145: a= the
            // new value, b= the old; none for the first read.
            {
                const int busy_wait = static_cast<int>(
                    GetPrivateProfileIntW(L"ofxr", L"busy_wait_us", 0, ini.c_str()));
                const int busy_wait_before =
                    g_live_busy_wait_us.exchange(busy_wait, std::memory_order_acq_rel);
                if (busy_wait_before >= 0 && busy_wait_before != busy_wait) {
                    bridge_flight_logger().event(BridgeFlightOperation::live_settings, 145,
                        static_cast<std::uint64_t>(busy_wait), static_cast<std::uint64_t>(busy_wait_before), 0);
                }
            }
            // DCS Control (0256): prime_busy_wait_us (live_settings result=256)
            // and cold_busy_wait_us (result=257), read the same way.
            {
                const auto follow = [&](const wchar_t* key, std::atomic<int>& live, std::int64_t record) {
                    const int now = static_cast<int>(GetPrivateProfileIntW(L"ofxr", key, 0, ini.c_str()));
                    const int before = live.exchange(now, std::memory_order_acq_rel);
                    if (before >= 0 && before != now) {
                        bridge_flight_logger().event(BridgeFlightOperation::live_settings, record,
                            static_cast<std::uint64_t>(now), static_cast<std::uint64_t>(before), 0);
                    }
                };
                follow(L"prime_busy_wait_us", g_live_prime_busy_wait_us, 256);
                follow(L"cold_busy_wait_us", g_live_cold_busy_wait_us, 257);
            }
            // DCS Control (0099): foveated_single_layer, 1 unless it reads 0
            // (a missing key: on). live_settings result=4: a= the new value,
            // b= the old; none for the first read.
            const std::wstring& single_text = values.start_only[kFoveatedSingleLayerIndex];
            const int single_layer = single_text.empty() || _wtoi(single_text.c_str()) != 0 ? 1 : 0;
            const int single_layer_before =
                g_live_foveated_single_layer.exchange(single_layer, std::memory_order_acq_rel);
            if (single_layer_before >= 0 && single_layer_before != single_layer) {
                bridge_flight_logger().event(BridgeFlightOperation::live_settings, 4,
                    static_cast<std::uint64_t>(single_layer), static_cast<std::uint64_t>(single_layer_before), 0);
            }
            // DCS Control (0146): reset_prime_private, 1 unless it is missing
            // or reads 0. live_settings result=146: a= the new value, b= the
            // old; none for the first read.
            {
                const int prime_private =
                    GetPrivateProfileIntW(L"ofxr", L"reset_prime_private", 0, ini.c_str()) != 0 ? 1 : 0;
                const int prime_private_before = exchange_live_reset_prime_private(prime_private);
                if (prime_private_before >= 0 && prime_private_before != prime_private) {
                    bridge_flight_logger().event(BridgeFlightOperation::live_settings, 146,
                        static_cast<std::uint64_t>(prime_private),
                        static_cast<std::uint64_t>(prime_private_before), 0);
                }
            }
            // DCS Control (0220): free_cadence (bit 0) and free_cadence_slots
            // (bit 1), each 1 unless it reads 0 or is missing, as the layer's
            // session start reads them. live_settings result=147: a= the new
            // bits, b= the old; none for the first read. The session applies
            // them itself at a frame boundary (apply_live_free_cadence).
            {
                const int free_bits =
                    (GetPrivateProfileIntW(L"ofxr", L"free_cadence", 0, ini.c_str()) != 0 ? 1 : 0) |
                    (GetPrivateProfileIntW(L"ofxr", L"free_cadence_slots", 0, ini.c_str()) != 0 ? 2 : 0);
                const int free_bits_before = g_live_free_cadence.exchange(free_bits, std::memory_order_acq_rel);
                if (free_bits_before >= 0 && free_bits_before != free_bits) {
                    bridge_flight_logger().event(BridgeFlightOperation::live_settings, 147,
                        static_cast<std::uint64_t>(free_bits), static_cast<std::uint64_t>(free_bits_before), 0);
                }
            }
            g_live_edge_lead.store(read_edge_lead(ini), std::memory_order_relaxed); // edge_lead result=1 tells when it is followed
            // DCS Control (0262): presenter_priority. live_settings result=262:
            // a= the new value, b= the old; none for the first read.
            {
                const int priority = implicit_layer::read_presenter_priority(ini.parent_path());
                const int priority_before =
                    g_live_presenter_priority.exchange(priority, std::memory_order_acq_rel);
                if (priority_before >= 0 && priority_before != priority) {
                    bridge_flight_logger().event(BridgeFlightOperation::live_settings, 262,
                        static_cast<std::uint64_t>(priority), static_cast<std::uint64_t>(priority_before), 0);
                }
            }
            // DCS Control (0237): release_offset_unfit, 1 only when it reads so
            // (a missing key: off). live_settings result=237: a= the new value,
            // b= the old; none for the first read. Each session takes it in
            // at its next release (wait_for_presenter_pair).
            {
                const int unfit =
                    GetPrivateProfileIntW(L"ofxr", L"release_offset_unfit", 0, ini.c_str()) != 0 ? 1 : 0;
                const int unfit_before =
                    g_live_release_offset_unfit.exchange(unfit, std::memory_order_acq_rel);
                if (unfit_before >= 0 && unfit_before != unfit) {
                    bridge_flight_logger().event(BridgeFlightOperation::live_settings, 237,
                        static_cast<std::uint64_t>(unfit), static_cast<std::uint64_t>(unfit_before), 0);
                }
            }
            // DCS Control (0257): triple_depth_keep, the same way:
            // live_settings result=1257.
            {
                const int keep =
                    GetPrivateProfileIntW(L"ofxr", L"triple_depth_keep", 0, ini.c_str()) != 0 ? 1 : 0;
                const int keep_before =
                    g_live_triple_depth_keep.exchange(keep, std::memory_order_acq_rel);
                if (keep_before >= 0 && keep_before != keep) {
                    bridge_flight_logger().event(BridgeFlightOperation::live_settings, 1257,
                        static_cast<std::uint64_t>(keep), static_cast<std::uint64_t>(keep_before), 0);
                }
            }
            if (!baseline_known) {
                baseline = values.start_only;
                baseline_known = true;
                return;
            }
            std::uint32_t differing = 0;
            for (std::size_t i = 0; i < baseline.size(); ++i) {
                if (i == kDiagVramIndex) continue; // live since 0095
                if (i == kFoveatedSingleLayerIndex) continue; // live since 0099
                if (_wcsicmp(baseline[i].c_str(), values.start_only[i].c_str()) != 0) differing |= 1U << i;
            }
            if (differing != start_only_logged) {
                // live_settings result=2 (bridge_flight_logger.hpp).
                start_only_logged = differing;
                bridge_flight_logger().event(BridgeFlightOperation::live_settings, 2, 0, 0, differing);
            }
        } catch (...) {
        }
    }

    void run() noexcept {
        std::unique_lock lock(mutex);
        while (!wake.wait_for(lock, std::chrono::milliseconds(250), [this] { return stop; })) {
            lock.unlock();
            poll(false);
            lock.lock();
        }
    }
};

LiveIniWatcher::LiveIniWatcher(std::filesystem::path module_directory) {
    try {
        if (module_directory.empty()) return;
        auto impl = std::make_unique<Impl>();
        impl->directory = std::move(module_directory);
        impl->ini = impl->directory / L"ofxr_bridge.ini";
        // The values as the session starts (and, in a later session of the
        // same process, what changed since the first one).
        impl->poll(true);
        impl->thread = std::thread([raw = impl.get()] { raw->run(); });
        impl_ = std::move(impl);
    } catch (...) {
        impl_.reset(); // no thread: the session keeps its start values
    }
}

LiveIniWatcher::~LiveIniWatcher() {
    if (!impl_) return;
    {
        std::scoped_lock lock(impl_->mutex);
        impl_->stop = true;
    }
    impl_->wake.notify_all();
    if (impl_->thread.joinable()) impl_->thread.join();
}
}

// DCS Control (0146): see live_reset_prime_private.
namespace xrfg::embedded {
namespace {
std::atomic<int> g_live_reset_prime_private{-1};
}
int live_reset_prime_private() noexcept {
    return g_live_reset_prime_private.load(std::memory_order_acquire);
}
int exchange_live_reset_prime_private(int value) noexcept {
    return g_live_reset_prime_private.exchange(value, std::memory_order_acq_rel);
}
}

// DCS Control (0095): private, for the live-ini test: diag_vram as the live
// watcher last read it (-1 before any read); each session follows it on its
// next xrEndFrame.
extern "C" __declspec(dllexport) int OFXR_LiveDiagVramV1() noexcept {
    return xrfg::embedded::live_diag_vram();
}

// DCS Control (0216): private, for the live-ini test: the submission trace's
// switch as the live watcher last published it: -1 none, 0 off, 1 on.
extern "C" __declspec(dllexport) int OFXR_LiveSubmissionTraceV1() noexcept {
    return xrfg::embedded::live_submission_trace();
}

// DCS Control (0262): private, for the live-ini test: presenter_priority as
// the live watcher last read it (-1 none).
extern "C" __declspec(dllexport) int OFXR_LivePresenterPriorityV1() noexcept {
    return xrfg::embedded::live_presenter_priority();
}

// DCS Control (0237): private, for the live-ini test: release_offset_unfit as
// the live watcher last read it (-1 none, 0 off, 1 on).
extern "C" __declspec(dllexport) int OFXR_LiveReleaseOffsetUnfitV1() noexcept {
    return xrfg::embedded::live_release_offset_unfit();
}

// DCS Control (0257): private, for the live-ini test: triple_depth_keep, the
// same way.
extern "C" __declspec(dllexport) int OFXR_LiveTripleDepthKeepV1() noexcept {
    return xrfg::embedded::live_triple_depth_keep();
}

// DCS Control (0220): private, for the live-ini test: the free cadence bits as
// the live watcher last read them (-1 none; bit 0 free_cadence, bit 1
// free_cadence_slots).
extern "C" __declspec(dllexport) int OFXR_LiveFreeCadenceV1() noexcept {
    return xrfg::embedded::live_free_cadence();
}

// DCS Control (0228): private, for the tests and the app: bit 0 Native (paused),
// bits 8-15 the key's override (xrfg::FgMode, 0 none). Its name in the export
// table is what DCS Control looks for (LiveSettings.FgNativeMarker): the layer
// takes `[ofxr] native_frame_gen` live and has the frame generation key.
extern "C" __declspec(dllexport) int OFXR_FgModeV1() noexcept {
    return (xrfg::embedded::native_requested() ? 1 : 0) |
        static_cast<int>(static_cast<std::uint32_t>(xrfg::embedded::key_multiplier_override()) << 8);
}

// DCS Control (0228): private, for the live-ini test: the frame generation key
// pressed with this mode (xrfg::FgMode 1-4). 1 taken, 0 refused.
extern "C" __declspec(dllexport) int OFXR_FgModeKeyV1(int mode) noexcept {
    if (mode < 1 || mode > 4) return 0;
    try { xrfg::embedded::request_fg_mode_from_key(static_cast<xrfg::FgMode>(mode)); return 1; }
    catch (...) { return 0; }
}

// DCS Control (0157): private, for the live-ini test: the frame multiplier's
// reading as the live watcher last published it: -1 none, else found (bit 0),
// triple_frame_gen (bit 1), adaptive_frame_gen (bit 2).
extern "C" __declspec(dllexport) int OFXR_LiveFrameMultiplierV1() noexcept {
    xrfg::embedded::LiveFrameMultiplierIni values;
    if (!xrfg::embedded::live_frame_multiplier_ini(values)) return -1;
    return (values.found ? 1 : 0) | (values.triple_frame_gen ? 2 : 0) | (values.adaptive_frame_gen ? 4 : 0);
}

// DCS Control (0123): the live contract of the generated-frame settings, which
// DCS Control finds in the DLL's bytes (LiveSettings.OfxrReadsFgQuality) to
// know which keys this layer takes in while the game runs. 1 (0104, no
// marker): the quality keys set live, and each change armed swapchains no
// projection layer uses (a stall of the frame thread); 2 (0123): the quality
// keys set live on each synthesizer, no swapchain armed by the change. A later
// change of that contract raises the number; the text before it stays.
extern "C" __declspec(dllexport) const char OFXR_LiveFgContract[] = "DCSC-OFXR-LIVE-FG/2";

// HUD fix: this layer has `[ofxr] hud_fix`, live. DCS Control looks for the
// text in the DLL's bytes (LiveSettings.HudFixInstalled).
extern "C" __declspec(dllexport) const char OFXR_HudFixContract[] = "DCSC-OFXR-HUD-FIX/1";

// HUD fix: private, for the live-ini test: what the sessions run with: 1
// on, 0 off, -1 not read yet.
extern "C" __declspec(dllexport) int OFXR_HudFixV1() noexcept {
    try {
        const auto quality = xrfg::embedded::snapshot().fg_quality;
        return quality < 0 ? -1 : (quality & 512) != 0 ? 1 : 0;
    } catch (...) { return -1; }
}

// Private, versioned POD ABI for the combined-module host regression harness.
extern "C" __declspec(dllexport) int OFXR_EmbeddedRequestV1(int enabled, int backend, int preset, int scale, int backward) noexcept {
    try { return xrfg::embedded::request({enabled != 0, backend, preset, scale, backward != 0, 0, 0}) ? 1 : 0; }
    catch (...) { return 0; }
}
