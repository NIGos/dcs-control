#include "xrfg/implicit_layer.hpp"

#include <windows.h>

#include <array>
#include <cmath>
#include <cwchar>
#include <system_error>
#include <vector>
#include <cstdint>
#include <algorithm>

namespace xrfg::implicit_layer {
namespace {

[[nodiscard]] std::wstring registry_error(
    std::wstring_view action,
    LSTATUS status) {
    std::wstring output(action);
    output += L" failed (" + std::to_wstring(status) + L")";
    wchar_t* message = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        static_cast<DWORD>(status),
        0,
        reinterpret_cast<wchar_t*>(&message),
        0,
        nullptr);
    if (length > 0 && message != nullptr) {
        output += L": ";
        output.append(message, length);
        LocalFree(message);
    }
    return output;
}

[[nodiscard]] std::wstring normalized_path(
    const std::filesystem::path& path) {
    return std::filesystem::absolute(path).lexically_normal().wstring();
}

[[nodiscard]] bool equal_case_insensitive(
    std::wstring_view left,
    std::wstring_view right) noexcept {
    return left.size() == right.size() &&
           _wcsnicmp(left.data(), right.data(), left.size()) == 0;
}

[[nodiscard]] HKEY registry_root(RegistryScope scope) noexcept {
    return scope == RegistryScope::local_machine
        ? HKEY_LOCAL_MACHINE
        : HKEY_CURRENT_USER;
}

} // namespace

RegistryScope registry_scope_for_integrity_rid(
    std::uint32_t integrity_rid) noexcept {
    return integrity_rid >= SECURITY_MANDATORY_HIGH_RID
        ? RegistryScope::local_machine
        : RegistryScope::current_user;
}

RegistryScope preferred_registry_scope() noexcept {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return RegistryScope::current_user;
    }

    DWORD size = 0;
    static_cast<void>(GetTokenInformation(
        token, TokenIntegrityLevel, nullptr, 0, &size));
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) {
        CloseHandle(token);
        return RegistryScope::current_user;
    }

    try {
        std::vector<BYTE> buffer(size);
        if (!GetTokenInformation(
                token,
                TokenIntegrityLevel,
                buffer.data(),
                size,
                &size)) {
            CloseHandle(token);
            return RegistryScope::current_user;
        }
        CloseHandle(token);
        token = nullptr;

        const auto* label =
            reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer.data());
        if (label->Label.Sid == nullptr || !IsValidSid(label->Label.Sid)) {
            return RegistryScope::current_user;
        }
        const auto* count = GetSidSubAuthorityCount(label->Label.Sid);
        if (count == nullptr || *count == 0) {
            return RegistryScope::current_user;
        }
        const auto* rid = GetSidSubAuthority(label->Label.Sid, *count - 1U);
        return rid == nullptr
            ? RegistryScope::current_user
            : registry_scope_for_integrity_rid(*rid);
    } catch (...) {
        if (token != nullptr) CloseHandle(token);
        return RegistryScope::current_user;
    }
}

std::wstring_view registry_scope_name(RegistryScope scope) noexcept {
    return scope == RegistryScope::local_machine ? L"HKLM" : L"HKCU";
}

std::wstring arm_signal_name(const std::filesystem::path& manifest) {
    // Deterministic across tray/DLL versions; no user-controlled event name.
    const auto path = normalized_path(manifest);
    std::uint64_t hash = 14695981039346656037ULL;
    for (wchar_t c : path) {
        if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        hash = (hash ^ static_cast<std::uint16_t>(c)) * 1099511628211ULL;
    }
    return L"Local\\OFXRBridgeArmStop-" + std::to_wstring(hash);
}

void* create_arm_signal(const std::filesystem::path& manifest, std::wstring* error) noexcept {
    try {
        const auto name = arm_signal_name(manifest);
        HANDLE event = CreateEventW(nullptr, TRUE, FALSE, name.c_str());
        const auto status = GetLastError();
        if (event == nullptr || status == ERROR_ALREADY_EXISTS) {
            if (event) CloseHandle(event);
            if (error) *error = registry_error(L"Creating the OFXR arm control", status);
            return nullptr;
        }
        return event;
    } catch (...) {
        if (error) *error = L"Unable to create the OFXR arm control.";
        return nullptr;
    }
}

bool signal_arm_stop(const std::filesystem::path& manifest, std::wstring* error) noexcept {
    try {
        const auto name = arm_signal_name(manifest);
        HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, name.c_str());
        if (!event) {
            const auto status = GetLastError();
            if (status == ERROR_FILE_NOT_FOUND) return true; // Older DLL/no active reader.
            if (error) *error = registry_error(L"Opening the OFXR stop control", status);
            return false;
        }
        const bool result = SetEvent(event) != FALSE;
        const auto status = GetLastError();
        CloseHandle(event);
        if (!result && error) *error = registry_error(L"Stopping the loaded OFXR layer", status);
        return result;
    } catch (...) {
        if (error) *error = L"Unable to signal the loaded OFXR layer.";
        return false;
    }
}

ManualArmControl::ManualArmControl(const std::filesystem::path& module_directory) noexcept {
    try {
        std::array<wchar_t, 128> name{};
        const auto ini = module_directory / L"ofxr_bridge.ini";
        const DWORD count = GetPrivateProfileStringW(L"ofxr", L"control_event", L"",
            name.data(), static_cast<DWORD>(name.size()), ini.c_str());
        managed_ = count != 0;
        const std::wstring_view value(name.data(), count);
        const std::wstring_view prefix = L"Local\\OFXRBridgeArmStop-";
        if (managed_ && count < name.size() - 1 && value.starts_with(prefix) && value.size() > prefix.size()) {
            bool valid = true;
            for (wchar_t c : value.substr(prefix.size())) valid = valid && c >= L'0' && c <= L'9';
            if (valid) event_ = OpenEventW(SYNCHRONIZE, FALSE, name.data());
        }
    } catch (...) { managed_ = true; }
}
ManualArmControl::~ManualArmControl() { if (event_) CloseHandle(event_); }
bool ManualArmControl::stop_requested() const noexcept {
    // Missing/invalid control in a managed session is Off, never fail-open.
    return managed_ && (!event_ || WaitForSingleObject(event_, 0) != WAIT_TIMEOUT);
}

ConfiguredFlowBackend read_flow_backend(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return ConfiguredFlowBackend::fidelity_fx;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        std::array<wchar_t, 32> value{};
        const DWORD length = GetPrivateProfileStringW(
            L"ofxr",
            L"backend",
            L"nvidia",
            value.data(),
            static_cast<DWORD>(value.size()),
            ini_path.c_str());
        if (length > 0 && length < value.size() &&
            (_wcsicmp(value.data(), L"nvidia") == 0 ||
             _wcsicmp(value.data(), L"nvof") == 0)) {
            return ConfiguredFlowBackend::nvidia;
        }
        if (length > 0 && length < value.size() &&
            _wcsicmp(value.data(), L"fidelityfx") == 0) {
            return ConfiguredFlowBackend::fidelity_fx;
        }
    } catch (...) {
    }
    // No key, or an unreadable file: the default, which the layer falls
    // back from on its own where NVIDIA cannot initialise.
    return ConfiguredFlowBackend::nvidia;
}

bool read_deep_pipeline(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return true;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        return GetPrivateProfileIntW(
                   L"ofxr", L"deep_pipeline", 1, ini_path.c_str()) != 0;
    } catch (...) {
        return true;
    }
}

bool read_triple_frame_gen(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return false;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        return GetPrivateProfileIntW(
                   L"ofxr", L"triple_frame_gen", 0, ini_path.c_str()) != 0;
    } catch (...) {
        return false;
    }
}

bool read_adaptive_frame_gen(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return false;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        return GetPrivateProfileIntW(
                   L"ofxr", L"adaptive_frame_gen", 0, ini_path.c_str()) != 0;
    } catch (...) {
        return false;
    }
}

bool read_late_frame_skip(
    const std::filesystem::path& module_directory) noexcept {
    // DCS VR Control (0009): off unless set to 1.
    try {
        if (module_directory.empty()) {
            return false;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        return GetPrivateProfileIntW(
                   L"ofxr", L"late_frame_skip", 0, ini_path.c_str()) != 0;
    } catch (...) {
        return false;
    }
}

namespace {

// DCS VR Control (0007): an [ofxr] switch with a default.
[[nodiscard]] bool read_ofxr_switch(
    const std::filesystem::path& module_directory,
    const wchar_t* key,
    bool fallback) noexcept {
    try {
        if (module_directory.empty()) {
            return fallback;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        return GetPrivateProfileIntW(
                   L"ofxr", key, fallback ? 1 : 0, ini_path.c_str()) != 0;
    } catch (...) {
        return fallback;
    }
}

} // namespace

bool read_adaptive_probe(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"adaptive_probe", true);
}

// DCS Control (0032): off unless set to 1.
bool read_adaptive_cadence(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"adaptive_cadence", false);
}

// DCS Control (0160): off unless set to 1.
bool read_free_cadence(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"free_cadence", false);
}

// DCS Control (0210): off unless set to 1.
bool read_free_cadence_slots(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"free_cadence_slots", false);
}

// DCS Control (0210): `fallback` unless set, within [low, high].
std::int32_t read_free_cadence_slots_us(
    const std::filesystem::path& module_directory,
    const wchar_t* key,
    std::int32_t fallback,
    std::int32_t low,
    std::int32_t high) noexcept {
    try {
        if (module_directory.empty() || key == nullptr) {
            return fallback;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        const INT value = static_cast<INT>(GetPrivateProfileIntW(
            L"ofxr", key, fallback, ini_path.c_str()));
        return value < low ? low : (value > high ? high : static_cast<std::int32_t>(value));
    } catch (...) {
        return fallback;
    }
}

// DCS Control (0190): off unless set to 1.
bool read_frame_contract(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"frame_contract", false);
}

// DCS Control (0160): 0 (no cap) unless set, at most 200.
std::uint32_t read_max_extra_latency_ms(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return 0;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        const INT value = static_cast<INT>(GetPrivateProfileIntW(
            L"ofxr", L"max_extra_latency_ms", 0, ini_path.c_str()));
        return value <= 0 ? 0U : (value > 200 ? 200U : static_cast<std::uint32_t>(value));
    } catch (...) {
        return 0;
    }
}

// DCS Control (0160): 1000 unless set; 0 no guard, at most 5000.
std::uint32_t read_free_cadence_synthesis_us(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return 1000;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        const INT value = static_cast<INT>(GetPrivateProfileIntW(
            L"ofxr", L"free_cadence_synthesis_us", 1000, ini_path.c_str()));
        return value <= 0 ? 0U : (value > 5000 ? 5000U : static_cast<std::uint32_t>(value));
    } catch (...) {
        return 1000;
    }
}

// DCS Control (0070): 0 unless set to 1 or 2.
std::uint32_t read_cadence_preference(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return 0;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        const UINT value = GetPrivateProfileIntW(
            L"ofxr", L"cadence_preference", 0, ini_path.c_str());
        return value <= 2U ? value : 0U;
    } catch (...) {
        return 0;
    }
}

bool read_own_binding_queue(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"own_binding_queue", true);
}

// DCS Control (0078).
bool read_leader_lead(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"leader_lead", true);
}

// DCS Control (0133): off unless set to 1.
bool read_leader_lead_fixed(
    const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"leader_lead_fixed", false);
}

// DCS Control (0292): off unless set to 1.
bool read_compositor_pacing(
    const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"compositor_pacing", false);
}

// DCS Control (0138).
bool read_steady_2x_deadline(
    const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"steady_2x_deadline", true);
}

// DCS Control (0079).
bool read_cadence_accountable(
    const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"cadence_accountable", true);
}

// DCS Control (0098).
bool read_cadence_3x_exit(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"cadence_3x_exit", true);
}

// DCS Control (0081).
bool read_release_offset_guard(
    const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"release_offset_guard", true);
}

// DCS Control (0262).
int read_presenter_priority(const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) return 0;
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        const UINT value = GetPrivateProfileIntW(L"ofxr", L"presenter_priority", 0, ini_path.c_str());
        return value <= 2U ? static_cast<int>(value) : 0;
    } catch (...) {
        return 0;
    }
}

// DCS Control (0237).
bool read_release_offset_unfit(
    const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"release_offset_unfit", false);
}

// DCS Control (0257).
bool read_triple_depth_keep(
    const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"triple_depth_keep", false);
}

// DCS Control (0276).
bool read_flow_fence_per_eye(
    const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"flow_fence_per_eye", false);
}

bool read_diag_vram(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"diag_vram", false);
}

// DCS Control (0030).
std::uint32_t read_nvidia_occlusion_aware(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return 0;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        const UINT value = GetPrivateProfileIntW(
            L"ofxr", L"nvidia_occlusion_aware", 0, ini_path.c_str());
        return value <= 1U ? value : 0U; // DCS Control (0057): levels 2 and 3 are gone
    } catch (...) {
        return 0;
    }
}

// DCS Control (0104).
std::uint32_t read_fg_quality(const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return 0;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        std::uint32_t bits = 0;
        for (const auto& key : kFgQualityKeys) {
            if (GetPrivateProfileIntW(L"ofxr", key.name, static_cast<INT>(key.missing), ini_path.c_str()) != 0) bits |= key.bit;
        }
        return bits;
    } catch (...) {
        return 0;
    }
}

// DCS Control (0031).
bool read_cockpit_mask(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"cockpit_mask", false);
}

// DCS Control (0035).
bool read_cockpit_depth(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"cockpit_depth", false);
}

// DCS Control (0036).
bool read_dcs_motion(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"dcs_motion", false);
}

// DCS Control (0128).
bool read_dcs_motion_focus(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"dcs_motion_focus", false);
}

// DCS Control (0049).
bool read_hud_symbology(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"hud_symbology", false);
}

// DCS Control (0230).
bool read_hud_helmet_head_lock(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"hud_helmet_head_lock", true);
}

// Foveated layers.
bool read_foveated_layers(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"foveated_layers", false);
}

// DCS Control (0099).
bool read_foveated_single_layer(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"foveated_single_layer", true);
}

std::uint32_t read_foveated_single_layer_scale(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return 100;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        const INT value = static_cast<INT>(GetPrivateProfileIntW(
            L"ofxr", L"foveated_single_layer_scale", 100, ini_path.c_str()));
        return value < 25 || value > 100 ? 100U : static_cast<std::uint32_t>(value);
    } catch (...) {
        return 100;
    }
}

std::uint32_t read_foveated_periphery_flow_scale(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return 0;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        const UINT value = GetPrivateProfileIntW(
            L"ofxr", L"foveated_periphery_flow_scale", 0, ini_path.c_str());
        return value == 50U || value == 75U || value == 100U ? value : 0U;
    } catch (...) {
        return 0;
    }
}

std::uint32_t read_foveated_uncovered_alpha(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return 0;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        // A negative value reads as a large unsigned one: off, not 64.
        const INT value = static_cast<INT>(GetPrivateProfileIntW(
            L"ofxr", L"foveated_uncovered_alpha", 0, ini_path.c_str()));
        return value <= 0 ? 0U : (value > 64 ? 64U : static_cast<std::uint32_t>(value));
    } catch (...) {
        return 0;
    }
}

// DCS Control (0038).
std::uint32_t read_parallel_eye_synthesis(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return 0;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        const UINT value = GetPrivateProfileIntW(
            L"ofxr", L"parallel_eye_synthesis", 0, ini_path.c_str());
        return value <= 1U ? value : 0U; // DCS Control (0057): level 2 is gone
    } catch (...) {
        return 0;
    }
}

// DCS Control (0034).
bool read_lazy_synthetic_slot(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"lazy_synthetic_slot", true);
}

float read_cockpit_parallax_limit(const std::filesystem::path& module_directory) noexcept {
    constexpr float kDefault = 0.5F;
    try {
        if (module_directory.empty()) {
            return kDefault;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        std::array<wchar_t, 32> value{};
        const DWORD length = GetPrivateProfileStringW(L"ofxr", L"cockpit_parallax_limit", L"",
            value.data(), static_cast<DWORD>(value.size()), ini_path.c_str());
        if (length == 0 || length >= value.size() - 1) {
            return kDefault;
        }
        wchar_t* end = nullptr;
        const float parsed = std::wcstof(value.data(), &end);
        if (end == value.data() || !std::isfinite(parsed) || parsed < 0.0F || parsed > 10000.0F) {
            return kDefault;
        }
        return parsed;
    } catch (...) {
        return kDefault;
    }
}

// DCS Control (0050).
bool read_pipelined_deep_hold(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"pipelined_deep_hold", false);
}

// DCS Control (0291).
bool read_pipelined_deep_hold_panels(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"pipelined_deep_hold_panels", true);
}

bool read_async_arm(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"async_arm", false);
}

bool read_warm_private_images(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"warm_private_images", false);
}

bool read_foveated_uncovered_exact(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"foveated_uncovered_exact", false);
}

std::uint32_t read_foveated_uncovered_fill(const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return 0;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        const INT value = static_cast<INT>(GetPrivateProfileIntW(
            L"ofxr", L"foveated_uncovered_fill", 0, ini_path.c_str()));
        return value <= 0 ? 0U : (value > 2 ? 2U : static_cast<std::uint32_t>(value));
    } catch (...) {
        return 0;
    }
}

bool read_lazy_runtime_swapchains(
    const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"lazy_runtime_swapchains", true);
}

std::uint32_t read_lazy_runtime_reclaim_ms(
    const std::filesystem::path& module_directory) noexcept {
    constexpr UINT kDefault = 5000;
    try {
        if (module_directory.empty()) {
            return kDefault;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        const UINT value = GetPrivateProfileIntW(
            L"ofxr", L"lazy_runtime_reclaim_ms", kDefault, ini_path.c_str());
        // DCS Control (0016): 0 or a negative value (read as a huge UINT)
        // would reclaim at once or never; out of range means the default.
        // (100, not more: the layer tests reclaim after 200 ms.)
        constexpr UINT kMinimum = 100;
        constexpr UINT kMaximum = 600000;
        return value < kMinimum || value > kMaximum
            ? kDefault
            : static_cast<std::uint32_t>(value);
    } catch (...) {
        return kDefault;
    }
}

bool read_history_in_place(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"history_in_place", true);
}

bool read_private_ring_textures(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"private_ring_textures", false);
}

bool read_composed_ring_textures(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"composed_ring_textures", false);
}

bool read_current_in_place(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"current_in_place", false);
}

bool read_visibility_mask(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"visibility_mask", true);
}

bool read_smooth_cursor(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"smooth_cursor", false);
}

// DCS Control (0082).
bool read_cursor_follow_mouse(const std::filesystem::path& module_directory) noexcept {
    return read_ofxr_switch(module_directory, L"cursor_follow_mouse", false);
}

std::filesystem::path read_cursor_templates(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return {};
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        // DCS Control (0016): a value that fills the buffer comes back
        // truncated (length == size - 1); grow it and read again.
        std::wstring value(1024, L'\0');
        for (;;) {
            const DWORD length = GetPrivateProfileStringW(
                L"ofxr", L"cursor_templates", L"", value.data(),
                static_cast<DWORD>(value.size()), ini_path.c_str());
            if (length + 1 < value.size() || value.size() >= 32768) {
                value.resize(length);
                return std::filesystem::path(value);
            }
            value.assign(value.size() * 2, L'\0');
        }
    } catch (...) {
        return {};
    }
}

bool read_display_time_correction(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return true;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        return GetPrivateProfileIntW(
                   L"ofxr", L"display_time_correction", 1, ini_path.c_str()) != 0;
    } catch (...) {
        return true;
    }
}

namespace {
constexpr wchar_t kFixedFrameMultiplierEvent[] =
    L"Local\\OFXRBridgeFixedFrameMultiplier";
}

FixedFrameMultiplierMarker::~FixedFrameMultiplierMarker() { release(); }

void FixedFrameMultiplierMarker::hold() noexcept {
    if (event_ == nullptr) {
        event_ = CreateEventW(nullptr, TRUE, FALSE, kFixedFrameMultiplierEvent);
    }
}

void FixedFrameMultiplierMarker::release() noexcept {
    if (event_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(event_));
        event_ = nullptr;
    }
}

bool running_session_needs_restart_for_3x() noexcept {
    HANDLE event = OpenEventW(SYNCHRONIZE, FALSE, kFixedFrameMultiplierEvent);
    if (event == nullptr) {
        return false;
    }
    CloseHandle(event);
    return true;
}

bool read_d3d11_bridge(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return false;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        return GetPrivateProfileIntW(
                   L"ofxr", L"d3d11_bridge", 1, ini_path.c_str()) == 1;
    } catch (...) {
        return false;
    }
}

bool read_vulkan_support(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return false;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        return GetPrivateProfileIntW(
                   L"ofxr", L"vulkan_bridge", 1, ini_path.c_str()) != 0;
    } catch (...) {
        return false;
    }
}

ConfiguredNvidiaOptions read_nvidia_options(
    const std::filesystem::path& module_directory) noexcept {
    ConfiguredNvidiaOptions options;
    try {
        if (module_directory.empty()) {
            return options;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        std::array<wchar_t, 32> value{};
        const DWORD length = GetPrivateProfileStringW(
            L"ofxr",
            L"nvidia_preset",
            L"medium",
            value.data(),
            static_cast<DWORD>(value.size()),
            ini_path.c_str());
        if (length > 0 && length < value.size()) {
            if (_wcsicmp(value.data(), L"slow") == 0) {
                options.preset = ConfiguredNvidiaPerformancePreset::slow;
            } else if (_wcsicmp(value.data(), L"fast") == 0) {
                options.preset = ConfiguredNvidiaPerformancePreset::fast;
            }
        }
        const UINT input_scale = GetPrivateProfileIntW(
            L"ofxr",
            L"nvidia_input_scale",
            50,
            ini_path.c_str());
        options.input_scale = input_scale == 75
            ? ConfiguredNvidiaInputScale::three_quarter
            : input_scale == 50
                ? ConfiguredNvidiaInputScale::half
                : ConfiguredNvidiaInputScale::full;
        options.bidirectional = GetPrivateProfileIntW(
            L"ofxr",
            L"nvidia_bidirectional",
            0,
            ini_path.c_str()) != 0;
    } catch (...) {
    }
    return options;
}

// DCS Control (0066).
namespace {

[[nodiscard]] std::wstring_view trim_profile_text(std::wstring_view text) noexcept {
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\t' || text.back() == L'\r'))
        text.remove_suffix(1);
    return text;
}

// As GetPrivateProfileIntW: the leading decimal number, 0 without one or below
// zero, the fallback for a missing key.
[[nodiscard]] UINT profile_int(const std::wstring* value, UINT fallback) noexcept {
    if (value == nullptr) return fallback;
    const wchar_t* text = value->c_str();
    wchar_t* end = nullptr;
    const long parsed = std::wcstol(text, &end, 10);
    return end == text || parsed < 0 ? 0U : static_cast<UINT>(parsed);
}

} // namespace

OfxrSectionValues parse_ofxr_section(std::wstring_view section) {
    OfxrSectionValues values;
    std::vector<std::pair<std::wstring, std::wstring>> pairs;
    while (!section.empty()) {
        const std::size_t nul = section.find(L'\0');
        const std::wstring_view line = trim_profile_text(section.substr(0, nul));
        section.remove_prefix(nul == std::wstring_view::npos ? section.size() : nul + 1);
        if (line.empty() || line.front() == L';' || line.front() == L'#') continue;
        const std::size_t equals = line.find(L'=');
        if (equals == std::wstring_view::npos) continue;
        const std::wstring_view key = trim_profile_text(line.substr(0, equals));
        std::wstring_view value = trim_profile_text(line.substr(equals + 1));
        if (value.size() >= 2 && (value.front() == L'"' || value.front() == L'\'') &&
            value.back() == value.front()) {
            value = value.substr(1, value.size() - 2);
        }
        if (key.empty()) continue;
        values.found = true;
        pairs.emplace_back(std::wstring(key), std::wstring(value));
    }
    const auto find = [&](const wchar_t* name) -> const std::wstring* {
        for (const auto& [key, value] : pairs) {
            if (_wcsicmp(key.c_str(), name) == 0) return &value; // the first, as the API
        }
        return nullptr;
    };
    if (const auto* preset = find(L"nvidia_preset")) {
        if (_wcsicmp(preset->c_str(), L"slow") == 0) {
            values.nvidia.preset = ConfiguredNvidiaPerformancePreset::slow;
        } else if (_wcsicmp(preset->c_str(), L"fast") == 0) {
            values.nvidia.preset = ConfiguredNvidiaPerformancePreset::fast;
        }
    }
    const UINT input_scale = profile_int(find(L"nvidia_input_scale"), 50);
    values.nvidia.input_scale = input_scale == 75
        ? ConfiguredNvidiaInputScale::three_quarter
        : input_scale == 50 ? ConfiguredNvidiaInputScale::half : ConfiguredNvidiaInputScale::full;
    values.nvidia.bidirectional = profile_int(find(L"nvidia_bidirectional"), 0) != 0;
    const UINT occlusion = profile_int(find(L"nvidia_occlusion_aware"), 0);
    values.occlusion_aware = occlusion <= 1U ? occlusion : 0U; // as read_nvidia_occlusion_aware
    for (const auto& key : kFgQualityKeys) { // DCS Control (0104), as read_fg_quality
        if (profile_int(find(key.name), key.missing) != 0) values.fg_quality |= key.bit;
    }
    values.triple_frame_gen = profile_int(find(L"triple_frame_gen"), 0) != 0; // DCS Control (0140)
    values.adaptive_frame_gen = profile_int(find(L"adaptive_frame_gen"), 0) != 0;
    for (std::size_t i = 0; i < kOfxrStartOnlyKeys.size(); ++i) {
        if (const auto* value = find(kOfxrStartOnlyKeys[i])) values.start_only[i] = *value;
    }
    return values;
}

OfxrSectionValues read_ofxr_section(const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) return {};
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        // The API's limit for a section is 32767 characters; DCS Control's is
        // under 4 KB. A buffer it filled (size - 2) may have lost lines: then
        // nothing is taken.
        std::vector<wchar_t> buffer(32767);
        const DWORD length = GetPrivateProfileSectionW(
            L"ofxr", buffer.data(), static_cast<DWORD>(buffer.size()), ini_path.c_str());
        if (length == 0 || length >= buffer.size() - 2) return {};
        return parse_ofxr_section(std::wstring_view(buffer.data(), length));
    } catch (...) {
        return {};
    }
}

bool register_manifest(
    const std::filesystem::path& manifest,
    RegistryScope scope,
    std::wstring* error,
    std::wstring_view registry_subkey) noexcept {
    try {
        const std::wstring subkey(registry_subkey);
        HKEY key = nullptr;
        const LSTATUS create_status = RegCreateKeyExW(
            registry_root(scope),
            subkey.c_str(),
            0,
            nullptr,
            REG_OPTION_NON_VOLATILE,
            KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY,
            nullptr,
            &key,
            nullptr);
        if (create_status != ERROR_SUCCESS) {
            if (error) *error = registry_error(L"Opening the OpenXR layer key", create_status);
            return false;
        }
        const std::wstring value_name = normalized_path(manifest);
        constexpr DWORD enabled = 0;
        LSTATUS set_status = RegSetValueExW(
            key,
            value_name.c_str(),
            0,
            REG_DWORD,
            reinterpret_cast<const BYTE*>(&enabled),
            sizeof(enabled));
        if (set_status == ERROR_SUCCESS) {
            DWORD value = 1, size = sizeof(value), type = 0;
            set_status = RegQueryValueExW(key, value_name.c_str(), nullptr, &type,
                reinterpret_cast<BYTE*>(&value), &size);
            if (set_status == ERROR_SUCCESS &&
                (type != REG_DWORD || size != sizeof(value) || value != 0))
                set_status = ERROR_INVALID_DATA;
        }
        RegCloseKey(key);
        if (set_status != ERROR_SUCCESS) {
            if (error) *error = registry_error(L"Arming the OpenXR layer", set_status);
            return false;
        }
        return true;
    } catch (...) {
        if (error) *error = L"Arming the OpenXR layer failed.";
        return false;
    }
}

bool unregister_manifest(
    const std::filesystem::path& manifest,
    RegistryScope scope,
    std::wstring* error,
    std::wstring_view registry_subkey) noexcept {
    try {
        const std::wstring subkey(registry_subkey);
        HKEY key = nullptr;
        const LSTATUS open_status = RegOpenKeyExW(
            registry_root(scope),
            subkey.c_str(),
            0,
            KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY,
            &key);
        if (open_status == ERROR_FILE_NOT_FOUND || open_status == ERROR_PATH_NOT_FOUND) {
            return true;
        }
        if (open_status != ERROR_SUCCESS) {
            if (error) *error = registry_error(L"Opening the OpenXR layer key", open_status);
            return false;
        }
        const std::wstring value_name = normalized_path(manifest);
        DWORD size = 0;
        auto status = RegQueryValueExW(key, value_name.c_str(), nullptr, nullptr, nullptr, &size);
        if (status == ERROR_SUCCESS) {
            // Disable first: an interrupted cleanup must not leave an enabled
            // registration. Then remove and verify the exact registry value.
            DWORD disabled = 1;
            status = RegSetValueExW(key, value_name.c_str(), 0, REG_DWORD,
                reinterpret_cast<const BYTE*>(&disabled), sizeof(disabled));
            if (status == ERROR_SUCCESS) {
                DWORD actual = 0, type = 0;
                size = sizeof(actual);
                status = RegQueryValueExW(key, value_name.c_str(), nullptr, &type,
                    reinterpret_cast<BYTE*>(&actual), &size);
                if (status == ERROR_SUCCESS &&
                    (type != REG_DWORD || size != sizeof(actual) || actual != 1))
                    status = ERROR_INVALID_DATA;
            }
            if (status == ERROR_SUCCESS) status = RegDeleteValueW(key, value_name.c_str());
        }
        if (status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND) {
            size = 0;
            status = RegQueryValueExW(key, value_name.c_str(), nullptr, nullptr, nullptr, &size);
            if (status == ERROR_SUCCESS) status = ERROR_BUSY;
        }
        RegCloseKey(key);
        if (status == ERROR_FILE_NOT_FOUND) {
            return true;
        }
        if (error) *error = registry_error(L"Disabling/removing OFXR registration", status);
        return false;
    } catch (...) {
        if (error) *error = L"Disarming the OpenXR layer failed.";
        return false;
    }
}

bool manifest_registered(
    const std::filesystem::path& manifest,
    RegistryScope scope,
    std::wstring_view registry_subkey) noexcept {
    try {
        const std::wstring subkey(registry_subkey);
        HKEY key = nullptr;
        if (RegOpenKeyExW(
                registry_root(scope),
                subkey.c_str(),
                0,
                KEY_QUERY_VALUE | KEY_WOW64_64KEY,
                &key) != ERROR_SUCCESS) {
            return false;
        }
        const std::wstring value_name = normalized_path(manifest);
        DWORD type = 0;
        DWORD value = 1;
        DWORD size = sizeof(value);
        const LSTATUS status = RegQueryValueExW(
            key,
            value_name.c_str(),
            nullptr,
            &type,
            reinterpret_cast<BYTE*>(&value),
            &size);
        RegCloseKey(key);
        return status == ERROR_SUCCESS && type == REG_DWORD &&
               size == sizeof(value) && value == 0;
    } catch (...) {
        return false;
    }
}

bool owned_manifest_path(
    const std::filesystem::path& manifest,
    const std::filesystem::path& runtime_directory,
    std::wstring_view prefix) noexcept {
    try {
        const auto normalized_manifest =
            std::filesystem::absolute(manifest).lexically_normal();
        const auto normalized_directory =
            std::filesystem::absolute(runtime_directory).lexically_normal();
        if (!equal_case_insensitive(
                normalized_manifest.parent_path().wstring(),
                normalized_directory.wstring())) {
            return false;
        }
        const std::wstring filename = normalized_manifest.filename().wstring();
        const std::wstring_view suffix(kManifestSuffix);
        return filename.size() > prefix.size() + suffix.size() &&
               equal_case_insensitive(
                   std::wstring_view(filename).substr(0, prefix.size()), prefix) &&
               equal_case_insensitive(
                   std::wstring_view(filename).substr(filename.size() - suffix.size()),
                   suffix);
    } catch (...) {
        return false;
    }
}

bool owned_registration_path(
    const std::filesystem::path& manifest,
    const std::filesystem::path& local_directory,
    std::wstring_view prefix) noexcept {
    try {
        if (!manifest.is_absolute() || !local_directory.is_absolute()) return false;
        for (const auto& part : manifest) {
            if (part == L".." || part == L".") return false;
        }
        const auto root = local_directory.lexically_normal() / L"RuntimeLayer";
        const auto parent = manifest.parent_path().lexically_normal();
        if (!equal_case_insensitive(parent.wstring(), root.wstring())) {
            if (!equal_case_insensitive(parent.parent_path().wstring(), root.wstring()))
                return false;
            const auto version = parent.filename().wstring();
            if (version.size() < 4 || (version.front() != L'v' && version.front() != L'V'))
                return false;
            for (std::size_t i = 1; i < version.size(); ++i)
                if (version[i] < L'0' || version[i] > L'9') return false;
        }
        if (!owned_manifest_path(manifest, parent, prefix)) return false;
        const auto name = manifest.filename().wstring();
        const std::wstring_view suffix(kManifestSuffix);
        const auto id = std::wstring_view(name).substr(
            prefix.size(), name.size() - prefix.size() - suffix.size());
        const auto dash = id.find(L'-');
        if (dash == 0 || dash == id.npos || dash + 1 == id.size()) return false;
        for (std::size_t i = 0; i < id.size(); ++i)
            if (i != dash && (id[i] < L'0' || id[i] > L'9')) return false;
        return true;
    } catch (...) { return false; }
}

bool retire_manifest(
    const std::filesystem::path& manifest,
    RegistryScope scope,
    std::wstring* error,
    std::wstring_view registry_subkey) noexcept {
    try {
        std::wstring signal_error;
        const bool signalled = signal_arm_stop(manifest, &signal_error);
        if (!unregister_manifest(manifest, scope, error, registry_subkey)) return false;
        if (!signalled) {
            if (error) *error = signal_error;
            return false;
        }
        const auto attributes = GetFileAttributesW(manifest.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if (error) *error = L"Refusing to remove a directory masquerading as an OFXR manifest: " + manifest.wstring();
            return false;
        }
        std::error_code removal_error;
        std::filesystem::remove(manifest, removal_error);
        if (removal_error) {
            if (error) *error = L"OFXR registration is disabled, but its manifest could not be removed: " +
                manifest.wstring() + L" (" + std::to_wstring(removal_error.value()) + L")";
            return false;
        }
        return true;
    } catch (...) {
        if (error) *error = L"Unable to retire the OFXR manifest.";
        return false;
    }
}

bool cleanup_owned_registrations(
    const std::filesystem::path& local_directory,
    RegistryScope scope,
    std::wstring* error,
    std::wstring_view registry_subkey,
    std::wstring_view prefix) noexcept {
    try {
        if (error) error->clear();
        bool success = true;
        const auto fail = [&](const std::wstring& message) {
            success = false;
            if (error) {
                if (!error->empty()) *error += L"\r\n";
                *error += message;
            }
        };
        std::vector<std::filesystem::path> manifests;
        HKEY key = nullptr;
        const std::wstring subkey(registry_subkey);
        const auto opened = RegOpenKeyExW(registry_root(scope), subkey.c_str(), 0,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
        if (opened == ERROR_SUCCESS) {
            // Snapshot names before deleting values so enumeration cannot skip.
            std::vector<wchar_t> name(32768);
            for (DWORD index = 0;; ++index) {
                DWORD count = static_cast<DWORD>(name.size());
                const auto status = RegEnumValueW(key, index, name.data(), &count,
                    nullptr, nullptr, nullptr, nullptr);
                if (status == ERROR_NO_MORE_ITEMS) break;
                if (status != ERROR_SUCCESS) {
                    fail(registry_error(L"Enumerating OFXR registrations", status));
                    break;
                }
                const std::filesystem::path path(std::wstring(name.data(), count));
                if (owned_registration_path(path, local_directory, prefix)) manifests.push_back(path);
            }
            RegCloseKey(key);
        } else if (opened != ERROR_FILE_NOT_FOUND && opened != ERROR_PATH_NOT_FOUND) {
            fail(registry_error(L"Reading OFXR registrations", opened));
        }

        // Include orphaned JSONs, but never traverse a junction/symlink or
        // recursively visit unrelated directories. Registry values are still
        // removed when their JSON is missing.
        const auto root = local_directory / L"RuntimeLayer";
        const auto safe_directory = [](const std::filesystem::path& path) {
            const DWORD attributes = GetFileAttributesW(path.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES &&
                (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
                (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
        };
        // Nonthrowing iteration is important here: a locked/inaccessible cache
        // must not abort retirement of registrations already found above.
        const auto scan_directory = [&](const std::filesystem::path& directory, const auto& visit) {
            std::error_code scan_error;
            std::filesystem::directory_iterator cursor(directory, scan_error), end;
            while (!scan_error && cursor != end) {
                visit(cursor->path());
                cursor.increment(scan_error);
            }
            if (scan_error) fail(L"Unable to inspect OFXR manifest cache: " + directory.wstring());
        };
        if (safe_directory(local_directory) && safe_directory(root)) {
            const std::wstring probe = std::wstring(prefix) + L"1-1.json";
            scan_directory(root, [&](const std::filesystem::path& entry) {
                if (owned_registration_path(entry, local_directory, prefix)) {
                    manifests.push_back(entry);
                } else if (safe_directory(entry) &&
                    owned_registration_path(entry / probe, local_directory, prefix)) {
                    scan_directory(entry, [&](const std::filesystem::path& child) {
                        if (owned_registration_path(child, local_directory, prefix))
                            manifests.push_back(child);
                    });
                }
            });
        }
        std::sort(manifests.begin(), manifests.end());
        manifests.erase(std::unique(manifests.begin(), manifests.end()), manifests.end());
        for (const auto& manifest : manifests) {
            // Refuse file removal through reparse-point directories. We still
            // unregister the value, which alone prevents future discovery.
            const bool safe_parent = safe_directory(local_directory) && safe_directory(root) &&
                (equal_case_insensitive(manifest.parent_path().wstring(), root.wstring()) ||
                 safe_directory(manifest.parent_path()));
            std::wstring detail;
            if (!safe_parent) {
                if (!signal_arm_stop(manifest, &detail)) fail(detail);
                if (!unregister_manifest(manifest, scope, &detail, registry_subkey)) fail(detail);
                const auto attributes = GetFileAttributesW(manifest.c_str());
                const auto status = GetLastError();
                if (attributes != INVALID_FILE_ATTRIBUTES ||
                    (status != ERROR_FILE_NOT_FOUND && status != ERROR_PATH_NOT_FOUND))
                    fail(L"OFXR manifest not removed through an unsafe cache directory: " + manifest.wstring());
            } else if (!retire_manifest(manifest, scope, &detail, registry_subkey)) {
                fail(detail);
            }
        }
        // Do not report Off if an owned registration survived or appeared while
        // cleanup was running. Values disabled with DWORD 1 count as leftovers too.
        key = nullptr;
        const auto verified = RegOpenKeyExW(registry_root(scope), subkey.c_str(), 0,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
        if (verified == ERROR_SUCCESS) {
            std::vector<wchar_t> name(32768);
            for (DWORD index = 0;; ++index) {
                DWORD count = static_cast<DWORD>(name.size());
                const auto status = RegEnumValueW(key, index, name.data(), &count,
                    nullptr, nullptr, nullptr, nullptr);
                if (status == ERROR_NO_MORE_ITEMS) break;
                if (status != ERROR_SUCCESS) {
                    fail(registry_error(L"Verifying OFXR cleanup", status));
                    break;
                }
                const std::filesystem::path path(std::wstring(name.data(), count));
                if (owned_registration_path(path, local_directory, prefix))
                    fail(L"OFXR registration remains after cleanup: " + path.wstring());
            }
            RegCloseKey(key);
        } else if (verified != ERROR_FILE_NOT_FOUND && verified != ERROR_PATH_NOT_FOUND) {
            fail(registry_error(L"Verifying OFXR registration removal", verified));
        }
        return success;
    } catch (...) {
        if (error) *error = L"Unable to inspect or clean OFXR registrations.";
        return false;
    }
}

} // namespace xrfg::implicit_layer
